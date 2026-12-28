#include "ahci.h"
#include "drivers/bus/pci.h"

/* AHCI driver (polled, no interrupts: the kernel runs with IRQ off).
 *
 * One shared set of DMA structures (command list, one command table,
 * received-FIS area and a bounce sector) is reused by every port: the
 * kernel is single-threaded and each command is polled to completion
 * before the next one starts, so the structures never have two owners.
 * The kernel has no paging (physical == virtual), hence the plain
 * addresses of the static buffers are valid DMA addresses.
 *
 * CAP.ALIGN=0 (1KB) requires 1KB alignment for CLB, FB, and command tables.
 */

#define HBA_CAP   0x00u
#define HBA_GHC   0x04u
#define HBA_IS    0x08u
#define HBA_PI    0x0Cu

#define GHC_AE (1u << 31)
#define GHC_IE (1u << 1)

#define PX_CLB   0x00u
#define PX_CLBU  0x04u
#define PX_FB    0x08u
#define PX_FBU   0x0Cu
#define PX_IS    0x10u
#define PX_IE    0x14u
#define PX_CMD   0x18u
#define PX_TFD   0x20u
#define PX_SIG   0x24u
#define PX_SSTS  0x28u
#define PX_SCTL  0x2Cu
#define PX_SERR  0x30u
#define PX_SACT  0x34u
#define PX_CI    0x38u

#define PXCMD_ST  (1u << 0)
#define PXCMD_SUD (1u << 1)
#define PXCMD_POD (1u << 2)
#define PXCMD_FRE (1u << 4)
#define PXCMD_FR  (1u << 14) /* read-only: FIS receive running */
#define PXCMD_CR  (1u << 15) /* read-only: command list running */

#define TFD_BSY (1u << 7)
#define TFD_DRQ (1u << 3)
#define TFD_ERR (1u << 0)

/* PxIS bits (AHCI 1.3.1). TFES is bit 30, not a standalone register. */
#define PXIS_TFES      (1u << 30)
#define PXIS_HBDS      (1u << 27)
#define PXIS_HBFS      (1u << 28)
#define PXIS_INFS      (1u << 26)
#define PXIS_IFS       (1u << 27)
#define PXIS_ERR_MASK  (PXIS_TFES | (1u << 29) | (1u << 28) | \
                        (1u << 27) | (1u << 26))

#define SIG_ATA   0x00000101u
#define SIG_ATAPI 0xEB140101u

#define ATA_CMD_READ_DMA_EXT  0x25u
#define ATA_CMD_WRITE_DMA_EXT 0x35u
#define ATA_CMD_IDENTIFY      0xECu
#define ATA_CMD_IDENTIFY_PACKET 0xA1u
#define ATA_CMD_PACKET        0xA0u
#define ATA_CMD_FLUSH_EXT     0xEAu

struct ahci_port {
    volatile uint32_t *regs; /* HBA MMIO base + 0x100 + n*0x80 */
    int present;             /* ATA disk identified */
    int atapi;               /* ATAPI packet device identified */
    uint32_t sectors;        /* ATA: 512-byte sectors */
    uint32_t atapi_blocks;   /* ATAPI: native 2048-byte blocks (0 unknown) */
    char model[41];
};

static struct ahci_port ports[AHCI_MAX_PORTS];
static unsigned port_count;

/* Shared DMA structures - 1KB aligned per CAP.ALIGN=0 requirement. */
static unsigned char cmd_list[1024] __attribute__((aligned(1024)));
static unsigned char recv_fis[1024] __attribute__((aligned(1024)));
static unsigned char cmd_table[1024] __attribute__((aligned(1024)));
static unsigned char bounce[2048] __attribute__((aligned(2048)));

/* Command header (AHCI 1.3.1, 5.2): exactly 32 bytes.
 * DW0: byte0 = CFL(4:0) A(5) W(6) P(7), byte1 = R(0) B(1) C(2) RSVD(3)
 * PMP(7:4), PRDTL at bits 31:16 (bytes 2-3).
 * DW1: PRD byte count (initialised to 0 by software, updated by the HBA).
 * DW2/DW3: command table base address (low/high). */
struct cmd_header {
    uint8_t byte0;
    uint8_t byte1;
    uint16_t prdt_length;
    uint32_t prd_byte_count;
    uint32_t table_base;
    uint32_t table_base_upper;
    uint32_t reserved[4];
};

struct prdt_entry {
    uint32_t dba;
    uint32_t dbau;
    uint32_t reserved;
    uint32_t flags; /* bits 21:0 = byte count - 1, bit 31 = interrupt */
};

static uint32_t phys(const void *p)
{
    return (uint32_t)(unsigned long)p;
}

/* Poll until PxTFD is not busy (and not DRQ when asked). 1 ok. */
static int wait_ready(struct ahci_port *port, int with_drq)
{
    unsigned i;
    for (i = 0; i < 1000000u; ++i) {
        uint32_t tfd = port->regs[PX_TFD / 4];
        if (tfd == 0xFFFFFFFFu) return 0;
        if ((tfd & TFD_BSY) == 0 && (!with_drq || (tfd & TFD_DRQ) == 0))
            return 1;
    }
    return 0;
}

/* Wait for command completion (CI bit clears). Returns 1 on success.
 * PxIS is at 0x10; TFES is bit 30 of PxIS (there is no 0x1C register). */
static int wait_cmd(struct ahci_port *port, unsigned slot)
{
    unsigned i;
    uint32_t bit = 1u << slot;
    uint32_t status = 0;
    int completed = 0;

    for (i = 0; i < 1000000u; ++i) {
        uint32_t ci = port->regs[PX_CI / 4];
        status = port->regs[PX_IS / 4];
        if ((ci & bit) == 0) { completed = 1; break; }
        if (status & PXIS_ERR_MASK) break;
    }
    if (!completed) {
        status = port->regs[PX_IS / 4];
        if ((port->regs[PX_CI / 4] & bit) == 0)
            completed = 1;
    }
    if (status & PXIS_ERR_MASK) completed = 0;
    if (completed && (port->regs[PX_TFD / 4] & TFD_ERR))
        completed = 0;
    /* Write-1-to-clear the status bits observed (including error bits). */
    port->regs[PX_IS / 4] = 0xFFFFFFFFu;
    if (!completed) {
        port->regs[PX_SERR / 4] = 0xFFFFFFFFu;
        return 0;
    }
    return 1;
}

/* Issue one DMA command into bounce[] (512 bytes). lba/count only used
 * by READ/WRITE DMA EXT; buffer direction: write=1 -> bounce to device. */
static int ahci_command(struct ahci_port *port, uint8_t command,
                        uint64_t lba, unsigned count, int write)
{
    struct cmd_header *hdr;
    unsigned char *fis;
    struct prdt_entry *prdt;
    unsigned slot, i;
    uint32_t ci;

    if (!port->regs || (!port->present && !port->atapi)) return 0;
    if (!wait_ready(port, 1)) return 0;

    ci = port->regs[PX_CI / 4];
    slot = 0;
    while (slot < 32 && (ci & (1u << slot))) ++slot;
    if (slot >= 32) return 0;

    /* Zero the shared header + table (the table is reused per command). */
    for (i = 0; i < sizeof(struct cmd_header); ++i)
        ((unsigned char *)cmd_list)[slot * 32 + i] = 0;
    for (i = 0; i < sizeof(cmd_table); ++i) cmd_table[i] = 0;

    hdr = (struct cmd_header *)(cmd_list + slot * 32);
    hdr->byte0 = 5;                              /* CFL: 20-byte FIS */
    hdr->byte0 |= write ? (uint8_t)(1u << 6) : 0; /* W */
    hdr->byte1 = (uint8_t)(1u << 2);              /* C: clear busy */
    hdr->prdt_length = 1;
    hdr->prd_byte_count = 0; /* DW1 DBC: software writes 0, HBA accumulates */
    hdr->table_base = phys(cmd_table);
    hdr->table_base_upper = 0;

    fis = cmd_table;            /* CFIS at offset 0 of the table */
    fis[0] = 0x27;              /* FIS type: Register Host to Device */
    fis[1] = 0x80;              /* C = 1 (this is a command) */
    fis[2] = command;
    fis[3] = 0;                 /* features */
    fis[4] = (unsigned char)lba;
    fis[5] = (unsigned char)(lba >> 8);
    fis[6] = (unsigned char)(lba >> 16);
    fis[7] = 0x40;              /* LBA mode, device 0 */
    fis[8] = (unsigned char)(lba >> 24);
    fis[9] = (unsigned char)(lba >> 32);
    fis[10] = (unsigned char)(lba >> 40);
    fis[11] = 0;                /* features (expanded) */
    fis[12] = (unsigned char)count;
    fis[13] = (unsigned char)(count >> 8);
    fis[14] = 0;                /* ICC */
    fis[15] = 0;                /* control */

    prdt = (struct prdt_entry *)(cmd_table + 128);
    prdt->dba = phys(bounce);
    prdt->dbau = 0;
    prdt->reserved = 0;
    prdt->flags = 511;          /* byte count - 1, no IRQ */

    __asm__ volatile("" ::: "memory");
    port->regs[PX_IS / 4] = 0xFFFFFFFFu; /* clear pending status */
    port->regs[PX_CI / 4] = (1u << slot);
    __asm__ volatile("" ::: "memory");
    if (!wait_cmd(port, slot)) return 0;
    return wait_ready(port, 1);
}

/* ATAPI PACKET command over AHCI: CDB goes to the ACMD field at command
 * table offset 64, data moves through the PRDT into bounce[]. */
static int ahci_packet(struct ahci_port *port, const uint8_t cdb[12],
                       unsigned data_len, int write)
{
    struct cmd_header *hdr;
    unsigned char *fis;
    struct prdt_entry *prdt;
    unsigned slot, i;
    uint32_t ci;

    if (!port->regs || !port->atapi) return 0;
    if (data_len > sizeof(bounce)) return 0;
    if (!wait_ready(port, 1)) return 0;

    ci = port->regs[PX_CI / 4];
    slot = 0;
    while (slot < 32 && (ci & (1u << slot))) ++slot;
    if (slot >= 32) return 0;

    for (i = 0; i < sizeof(struct cmd_header); ++i)
        ((unsigned char *)cmd_list)[slot * 32 + i] = 0;
    for (i = 0; i < sizeof(cmd_table); ++i) cmd_table[i] = 0;

    hdr = (struct cmd_header *)(cmd_list + slot * 32);
    hdr->byte0 = 5;                              /* CFL: 20-byte FIS */
    hdr->byte0 |= (uint8_t)(1u << 5);             /* A: ATAPI packet */
    if (write) hdr->byte0 |= (uint8_t)(1u << 6);  /* W */
    hdr->byte1 = (uint8_t)(1u << 2);              /* C: clear busy */
    hdr->prdt_length = data_len ? 1 : 0;
    hdr->prd_byte_count = 0;
    hdr->table_base = phys(cmd_table);
    hdr->table_base_upper = 0;

    fis = cmd_table;
    fis[0] = 0x27;              /* Register H2D FIS */
    fis[1] = 0x80;              /* C = 1 */
    fis[2] = ATA_CMD_PACKET;
    fis[3] = 0;                 /* features */
    fis[4] = 0;                 /* LBA low */
    fis[5] = (unsigned char)data_len;       /* byte count limit low */
    fis[6] = (unsigned char)(data_len >> 8); /* byte count limit high */
    fis[7] = 0;                 /* device */
    fis[8] = 0; fis[9] = 0; fis[10] = 0; fis[11] = 0;
    fis[12] = 0; fis[13] = 0;   /* count */
    fis[14] = 0; fis[15] = 0;   /* ICC, control */

    for (i = 0; i < 12; ++i)
        cmd_table[64 + i] = cdb[i];

    if (data_len) {
        prdt = (struct prdt_entry *)(cmd_table + 128);
        prdt->dba = phys(bounce);
        prdt->dbau = 0;
        prdt->reserved = 0;
        prdt->flags = data_len - 1u; /* byte count - 1, no IRQ */
    }

    __asm__ volatile("" ::: "memory");
    port->regs[PX_IS / 4] = 0xFFFFFFFFu;
    port->regs[PX_CI / 4] = (1u << slot);
    __asm__ volatile("" ::: "memory");
    if (!wait_cmd(port, slot)) return 0;
    return wait_ready(port, 1);
}

/* IDENTIFY via PIO (Register H2D FIS with PRDT=0, data comes via D2H Register FIS).
 * Simpler and more widely supported than DMA IDENTIFY. */
static int identify_pio(struct ahci_port *port)
{
    struct cmd_header *hdr;
    unsigned char *fis;
    unsigned slot, i;
    uint32_t ci;

    if (!port->present) return 0;
    if (!wait_ready(port, 1)) return 0;

    ci = port->regs[PX_CI / 4];
    slot = 0;
    while (slot < 32 && (ci & (1u << slot))) ++slot;
    if (slot >= 32) return 0;

    for (i = 0; i < sizeof(struct cmd_header); ++i)
        ((unsigned char *)cmd_list)[slot * 32 + i] = 0;
    for (i = 0; i < sizeof(cmd_table); ++i) cmd_table[i] = 0;

    hdr = (struct cmd_header *)(cmd_list + slot * 32);
    hdr->byte0 = 5;               /* CFL: 20-byte FIS */
    hdr->byte1 = (uint8_t)(1u << 2); /* C: clear busy */
    hdr->prdt_length = 0;         /* PIO: no PRDT */
    hdr->prd_byte_count = 0;
    hdr->table_base = phys(cmd_table);
    hdr->table_base_upper = 0;

    fis = cmd_table;
    fis[0] = 0x27;                /* Register H2D FIS */
    fis[1] = 0x80;                /* C = 1 */
    fis[2] = ATA_CMD_IDENTIFY;    /* IDENTIFY command */
    fis[3] = 0;                   /* features */
    fis[4] = 0; fis[5] = 0; fis[6] = 0; fis[7] = 0x40; /* LBA=0, dev=0 */
    fis[8] = 0; fis[9] = 0; fis[10] = 0; fis[11] = 0;
    fis[12] = 0; fis[13] = 0;     /* count = 0 */
    fis[14] = 0; fis[15] = 0;     /* ICC, control */

    port->regs[PX_IS / 4] = 0xFFFFFFFFu;
    port->regs[PX_CI / 4] = (1u << slot);

    /* Wait for command to complete (CI clears). */
    if (!wait_cmd(port, slot)) return 0;

    /* For PIO IDENTIFY, data arrives via D2H Register FIS in the received FIS area.
     * The received FIS area layout: offset 0 = D2H Register FIS (20 bytes),
     * followed by data FISes. But since we only requested 1 sector (512 bytes)
     * and it's a single Register FIS with data, the data is in the D2H FIS payload?
     * Actually, IDENTIFY PIO returns a single Register Device to Host FIS with
     * the status, then one or more Data FISes (type 0x46) containing the 512 bytes.
     * The received FIS area stores these FISes sequentially.
     *
     * Simpler approach: the data FIS payload starts at offset 4 of the Data FIS.
     * The received FIS area at FB receives FISes. The first FIS is typically
     * the Register D2H FIS (20 bytes), then Data FIS(es).
     *
     * Since we don't parse FISes here, use a simpler method: read the sector
     * via READ DMA after IDENTIFY? No, we need IDENTIFY data first.
     *
     * Alternative: use DMA IDENTIFY but with proper setup. The TFES=0x50 error
     * (IDNF+UNC) suggests the device rejected the command. This often happens
     * when the device isn't ready or the FIS is malformed.
     *
     * For now, fall back to DMA IDENTIFY but with more careful setup. */
    return 0; /* Not implemented yet, fall back to DMA identify below */
}

static void parse_model(const uint16_t words[256], char *out)
{
    unsigned len = 0, i;
    for (i = 27; i <= 46; ++i) {
        out[len++] = (char)(words[i] >> 8);
        out[len++] = (char)(words[i] & 0xFF);
    }
    out[len] = '\0';
    while (len && (out[len - 1] == ' ' || out[len - 1] == '\0'))
        out[--len] = '\0';
    if (out[0] == ' ') {
        unsigned j = 0;
        i = 0;
        while (out[i] == ' ') ++i;
        while (out[i]) out[j++] = out[i++];
        out[j] = '\0';
    }
}

static int identify(struct ahci_port *port)
{
    uint16_t words[256];
    unsigned i;
    if (!ahci_command(port, ATA_CMD_IDENTIFY, 0, 0, 0)) return 0;
    for (i = 0; i < 256; ++i)
        words[i] = (uint16_t)(bounce[i * 2] | (bounce[i * 2 + 1] << 8));
    /* Logical sector size: word 106 bit 14 says words 117-118 are valid.
     * Only 512-byte devices fit the block layer's sector size. A zero
     * size means the device did not fill the field (QEMU reports
     * w106=0x6000 with w117=w118=0); treat that as the legacy 512 bytes. */
    if ((words[106] & 0x4000u) && !(words[106] & 0x8000u)) {
        uint32_t ssize = ((uint32_t)words[118] << 16) | words[117];
        if (ssize != 0 && ssize != 1) return 0; /* words: 1 word == 512B */
    }
    if (words[83] & (1u << 10)) { /* LBA48 */
        uint64_t n = (uint64_t)words[100] | ((uint64_t)words[101] << 16) |
                     ((uint64_t)words[102] << 32) | ((uint64_t)words[103] << 48);
        port->sectors = n > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)n;
    } else {
        port->sectors = (uint32_t)words[60] | ((uint32_t)words[61] << 16);
    }
    if (!port->sectors) return 0;
    parse_model(words, port->model);
    return 1;
}

static int identify_packet(struct ahci_port *port)
{
    uint16_t words[256];
    unsigned i;
    if (!ahci_command(port, ATA_CMD_IDENTIFY_PACKET, 0, 0, 0)) return 0;
    for (i = 0; i < 256; ++i)
        words[i] = (uint16_t)(bounce[i * 2] | (bounce[i * 2 + 1] << 8));
    parse_model(words, port->model);
    return 1;
}

static void init_port(struct ahci_port *port, volatile uint32_t *regs)
{
    uint32_t sig, cmd;
    unsigned i;
    int det, atapi_sig;

    port->regs = regs;
    port->present = 0;
    port->atapi = 0;
    port->sectors = 0;
    port->atapi_blocks = 0;
    port->model[0] = '\0';

    /* Spin the port up (SUD+POD in PxCMD). */
    regs[PX_CMD / 4] |= PXCMD_SUD | PXCMD_POD;
    for (i = 0; i < 200000u; ++i) { }

    /* Clear any pending error status. */
    regs[PX_SERR / 4] = 0xFFFFFFFFu;

    sig = regs[PX_SIG / 4];
    if (sig == 0) {
        /* No device signature: issue COMRESET (DET=1 then DET=0). */
        volatile uint16_t *sctl =
            (volatile uint16_t *)((unsigned char *)regs + PX_SCTL);
        uint16_t value = *sctl;
        *sctl = (uint16_t)((value & ~0xFu) | 1u); /* DET=1: COMRESET */
        for (i = 0; i < 100000u; ++i) { }
        *sctl = (uint16_t)(value & ~0xFu);        /* DET=0: no action */
        for (i = 0; i < 1000000u; ++i) {
            sig = regs[PX_SIG / 4];
            det = (int)(regs[PX_SSTS / 4] & 0xFu);
            if (sig != 0 || det == 3) break;
        }
        sig = regs[PX_SIG / 4];
        if (sig == 0 && det != 3) return; /* empty port */
    }
    /* Empty port: no link (PxSSTS.DET != 3). A nonzero signature alone
     * does not prove a device (QEMU leaves 0xFFFF0101 on unconnected
     * ports); wait briefly for the link, then skip without IDENTIFY. */
    for (i = 0; i < 1000000u; ++i) {
        if ((regs[PX_SSTS / 4] & 0xFu) == 3u) break;
    }
    if ((regs[PX_SSTS / 4] & 0xFu) != 3u) return;
    sig = regs[PX_SIG / 4];
    atapi_sig = (sig == SIG_ATAPI);
    /* The spec ATA signature is 0x101, but QEMU's ich9-ahci reports
     * 0x113; any non-ATAPI nonzero signature gets an IDENTIFY attempt. */
    (void)SIG_ATA;

    /* Stop the port DMA engine, assign the shared structures. */
    cmd = regs[PX_CMD / 4];
    cmd &= ~PXCMD_ST;
    regs[PX_CMD / 4] = cmd;
    for (i = 0; i < 1000000u; ++i)
        if ((regs[PX_CMD / 4] & PXCMD_CR) == 0) break;
    cmd = regs[PX_CMD / 4];
    cmd &= ~PXCMD_FRE;
    regs[PX_CMD / 4] = cmd;
    for (i = 0; i < 1000000u; ++i)
        if ((regs[PX_CMD / 4] & PXCMD_FR) == 0) break;

    regs[PX_CLB / 4] = phys(cmd_list);
    regs[PX_CLBU / 4] = 0;
    regs[PX_FB / 4] = phys(recv_fis);
    regs[PX_FBU / 4] = 0;
    regs[PX_IS / 4] = 0xFFFFFFFFu;
    regs[PX_SERR / 4] = 0xFFFFFFFFu; /* clear SERR before enabling FRE */
    regs[PX_IE / 4] = 0; /* polling only */

    /* Start FIS receive first, wait for FR, then start command list (CR). */
    cmd = regs[PX_CMD / 4];
    cmd |= PXCMD_FRE | PXCMD_SUD | PXCMD_POD;
    regs[PX_CMD / 4] = cmd;
    for (i = 0; i < 1000000u; ++i)
        if (regs[PX_CMD / 4] & PXCMD_FR) break;
    cmd = regs[PX_CMD / 4];
    cmd |= PXCMD_ST;
    regs[PX_CMD / 4] = cmd;
    for (i = 0; i < 1000000u; ++i)
        if (regs[PX_CMD / 4] & PXCMD_CR) break;

    if (atapi_sig) {
        port->atapi = 1;
        port->present = 0;
        (void)identify_packet(port);
        return;
    }

    port->present = 1; /* temporary: commands require it */
    if (!identify(port)) {
        port->present = 0;
        port->sectors = 0;
        return;
    }
}

struct ahci_search {
    unsigned controllers;
};

static void ahci_found(unsigned bus, unsigned device, unsigned function,
                       void *context)
{
    struct ahci_search *search = context;
    uint32_t bar5_lo;
    uint64_t abar64;
    volatile uint32_t *hba;
    uint32_t pi, cap;
    unsigned n, implemented;

    if (port_count >= AHCI_MAX_PORTS) return;
    /* Class 01 (mass storage), subclass 06 (SATA), prog-if 01 (AHCI). */
    if (pci_config_read8(bus, device, function, 0x0B) != 0x01) return;
    if (pci_config_read8(bus, device, function, 0x0A) != 0x06) return;
    if (pci_config_read8(bus, device, function, 0x09) != 0x01) return;
    ++search->controllers;

    /* Enable memory space access + bus mastering. */
    {
        uint16_t cmd = pci_config_read16(bus, device, function, 0x04);
        pci_config_write16(bus, device, function, 0x04,
                           (uint16_t)(cmd | 0x0006u));
    }
    bar5_lo = pci_config_read32(bus, device, function, 0x24);
    abar64 = bar5_lo & 0xFFFFFFF0u;
    if ((bar5_lo & 0x6u) == 0x4u) {
        abar64 |= (uint64_t)pci_config_read32(bus, device, function, 0x28) << 32;
    }
    /* The 32-bit kernel identity-maps only [0, 4 GiB). */
    if (!abar64 || abar64 > 0xFFFFFFFFull) return;
    hba = (volatile uint32_t *)(unsigned long)(uint32_t)abar64;

    /* Polled driver: enable AHCI but keep global/port interrupts off. */
    hba[HBA_GHC / 4] = (hba[HBA_GHC / 4] & ~GHC_IE) | GHC_AE;

    pi = hba[HBA_PI / 4];
    cap = hba[HBA_CAP / 4];
    implemented = (cap & 0x1Fu) + 1;
    if (implemented > 32) implemented = 32;
    for (n = 0; n < implemented && port_count < AHCI_MAX_PORTS; ++n) {
        /* QEMU's ich9-ahci reports PI=0 despite CAP.NP saying 6 ports;
         * fall back to probing every CAP port and let DET/SIG decide. */
        if (pi != 0 && (pi & (1u << n)) == 0) continue;
        ports[port_count].present = 0;
        ports[port_count].atapi = 0;
        ports[port_count].sectors = 0;
        ports[port_count].atapi_blocks = 0;
        ports[port_count].model[0] = '\0';
        init_port(&ports[port_count], hba + (0x100u + n * 0x80u) / 4);
        ++port_count;
    }
}

void ahci_init(void)
{
    struct ahci_search search;
    search.controllers = 0;
    if (port_count) return;
    pci_enumerate(ahci_found, &search);
    (void)search;
}

unsigned ahci_count(void)
{
    return port_count;
}

int ahci_present(unsigned port)
{
    return port < port_count && ports[port].present;
}

int ahci_is_atapi(unsigned port)
{
    return port < port_count && ports[port].atapi;
}

uint32_t ahci_sector_count(unsigned port)
{
    return ahci_present(port) ? ports[port].sectors : 0;
}

void ahci_model(unsigned port, char *buffer, unsigned capacity)
{
    const char *model = "";
    unsigned i = 0;
    if (!buffer || !capacity) return;
    if (port < port_count && (ports[port].present || ports[port].atapi))
        model = ports[port].model;
    while (model[i] && i + 1 < capacity) { buffer[i] = model[i]; ++i; }
    buffer[i] = '\0';
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int ahci_atapi_ready(struct ahci_port *port)
{
    static const uint8_t tur[12] = {0};
    static const uint8_t start[12] = {0x1b, 0, 0, 0, 1, 0};
    unsigned i;
    if (ahci_packet(port, tur, 0, 0)) return 1;
    (void)ahci_packet(port, start, 0, 0);
    for (i = 0; i < 20; ++i) {
        if (ahci_packet(port, tur, 0, 0)) return 1;
    }
    return 0;
}

uint32_t ahci_atapi_block_count(unsigned port)
{
    struct ahci_port *p;
    uint8_t cdb[12] = {0x25}; /* READ CAPACITY */
    uint32_t blocks;
    if (port >= port_count || !ports[port].atapi) return 0;
    p = &ports[port];
    if (p->atapi_blocks) return p->atapi_blocks;
    if (!ahci_atapi_ready(p)) return 0;
    if (!ahci_packet(p, cdb, 8, 0)) return 0;
    if (be32(bounce + 4) != 2048u) return 0;
    blocks = be32(bounce) + 1u; /* last LBA + 1 */
    if (!blocks) return 0;
    p->atapi_blocks = blocks;
    return blocks;
}

uint32_t ahci_atapi_refresh(unsigned port)
{
    if (port >= port_count || !ports[port].atapi) return 0;
    ports[port].atapi_blocks = 0;
    return ahci_atapi_block_count(port);
}

int ahci_atapi_eject(unsigned port)
{
    static const uint8_t eject_cdb[12] = {
        0x1b, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0
    };
    struct ahci_port *p;

    if (port >= port_count || !ports[port].atapi) return 0;
    p = &ports[port];
    p->atapi_blocks = 0;
    return ahci_packet(p, eject_cdb, 0, 0);
}

int ahci_atapi_read_blocks(unsigned port, uint32_t lba, unsigned count,
                           void *buffer)
{
    struct ahci_port *p;
    uint32_t total;
    unsigned b, i;
    uint8_t *bytes = (uint8_t *)buffer;

    if (!buffer || !count || port >= port_count || !ports[port].atapi)
        return 0;
    p = &ports[port];
    total = p->atapi_blocks;
    if (!total) total = ahci_atapi_block_count(port);
    if (!total || lba >= total || count > total - lba) return 0;
    if (!ahci_atapi_ready(p)) return 0;
    for (b = 0; b < count; ++b) {
        uint32_t blk = lba + b;
        uint8_t cdb[12] = {
            0x28, 0,
            (uint8_t)(blk >> 24), (uint8_t)(blk >> 16),
            (uint8_t)(blk >> 8), (uint8_t)blk,
            0, 0, 1, 0, 0, 0
        };
        if (!ahci_packet(p, cdb, 2048, 0)) return 0;
        for (i = 0; i < 2048; ++i)
            bytes[b * 2048u + i] = bounce[i];
    }
    return 1;
}

static int ahci_rw(unsigned port, uint32_t lba, void *buffer, int write)
{
    unsigned i;
    if (!buffer || port >= port_count || !ports[port].present) return 0;
    if (lba >= ports[port].sectors) return 0;
    if (write) {
        for (i = 0; i < 512; ++i) bounce[i] = ((const unsigned char *)buffer)[i];
        if (!ahci_command(&ports[port], ATA_CMD_WRITE_DMA_EXT, lba, 1, 1))
            return 0;
        /* FLUSH CACHE EXT (0xEA) so the write is durable. */
        (void)ahci_command(&ports[port], ATA_CMD_FLUSH_EXT, 0, 0, 0);
        return 1;
    }
    if (!ahci_command(&ports[port], ATA_CMD_READ_DMA_EXT, lba, 1, 0))
        return 0;
    for (i = 0; i < 512; ++i) ((unsigned char *)buffer)[i] = bounce[i];
    return 1;
}

int ahci_read_sector(unsigned port, uint32_t lba, void *buffer)
{
    return ahci_rw(port, lba, buffer, 0);
}

int ahci_write_sector(unsigned port, uint32_t lba, const void *buffer)
{
    return ahci_rw(port, lba, (void *)buffer, 1);
}