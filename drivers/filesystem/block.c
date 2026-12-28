/* Kernel block layer: device registry over the IDE, AHCI, floppy and
 * software-RAID drivers. The filesystem layer sees one flat
 * array of logical drives; this file owns slot assignment and the DOS
 * drive letters (see block.h). */
#include "fatfs/string.h" /* memcpy without libc headers */
#include "drivers/storage/ata.h"
#include "drivers/storage/ahci.h"
#include "drivers/storage/floppy.h"
#include "raid.h"
#include "block.h"
#include "kernel/block_rpc.h"
#include "kernel/ipc.h"
#include "kernel/process.h"
#include "kernel/sched.h"
#include "kernel/timer.h"

struct block_device {
    int present;
    int kind;              /* enum block_kind */
    int ahci_atapi;        /* BLOCK_KIND_ATAPI served by AHCI, not IDE */
    int is_ram;            /* BLOCK_KIND_ATAPI backed by boot ISO in RAM */
    int external;          /* served by an external driver via block_rpc */
    int writable;          /* external disk accepts writes */
    int removable;         /* съёмный носитель / устройство */
    int ejectable;         /* оптический привод: можно извлечь диск */
    int ext_owner;         /* pid of the external driver process */
    uint32_t ram_base;     /* physical/base address of the RAM image */
    unsigned sub;          /* driver-local index */
    uint32_t sectors;
    char model[48];
    char name[8];          /* "sda", "fd0", "md0" */
    char letter;           /* 'A'..'Z' or 0 */
    /* Статистика ввода-вывода (SYS_DISK_STATS для btop). */
    uint64_t read_ops;
    uint64_t write_ops;
    uint64_t read_bytes;
    uint64_t write_bytes;
};

static uint32_t g_block_rpc_seq = 1u;
#define BLOCK_RPC_TIMEOUT_TICKS 3000u
#define BLOCK_RPC_MAX_MSGS 16u

static void block_copy_text(char *dst, unsigned cap, const char *src);
static void ensure_init(void);
static void assign_names(void);
static void assign_letters(void);
static int block_ext_transfer(const struct block_device *dev, int write,
                              uint32_t lba, unsigned count, void *buffer);
static int block_ext_eject(const struct block_device *dev);

static int block_ext_read(const struct block_device *dev, uint32_t lba,
                          void *buffer)
{
    return block_ext_transfer(dev, 0, lba, 1u, buffer);
}

static int block_ext_write(const struct block_device *dev, uint32_t lba,
                           const void *buffer)
{
    return block_ext_transfer(dev, 1, lba, 1u, (void *)buffer);
}

static int block_ext_read4(const struct block_device *dev, uint32_t lba,
                           void *buffer)
{
    return block_ext_transfer(dev, 0, lba, 4u, buffer);
}

static struct block_device devices[BLOCK_DRIVE_COUNT];
static int block_initialized;
static unsigned boot_kind = BLOCK_BOOT_UNKNOWN;
static unsigned boot_number;

static void copy_text(char *dst, unsigned capacity, const char *src)
{
    unsigned i = 0;
    if (!dst || !capacity) return;
    if (!src) src = "";
    while (src[i] && i + 1 < capacity) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

static void block_copy_text(char *dst, unsigned cap, const char *src)
{
    copy_text(dst, cap, src);
}

static int ide_read(unsigned sub, uint32_t lba, void *buffer)
{
    return ata_read_sector(sub, lba, buffer);
}
static int ide_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return ata_write_sector(sub, lba, buffer);
}
static int ahci_read(unsigned sub, uint32_t lba, void *buffer)
{
    return ahci_read_sector(sub, lba, buffer);
}
static int ahci_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return ahci_write_sector(sub, lba, buffer);
}
static int floppy_read(unsigned sub, uint32_t lba, void *buffer)
{
    return floppy_read_sector(sub, lba, buffer);
}
static int floppy_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return floppy_write_sector(sub, lba, buffer);
}
static int raid_read(unsigned sub, uint32_t lba, void *buffer)
{
    return raid_read_sector(sub, lba, buffer);
}
static int raid_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return raid_write_sector(sub, lba, buffer);
}

/* ATAPI units are presented in 512-byte units like every other device:
 * one 2048-byte packet read serves four consecutive 512-byte sectors.
 * Single-threaded kernel, so one shared scratch block is enough. */
static uint8_t atapi_sector_buf[2048];

static int atapi_read512(unsigned sub, uint32_t lba, void *buffer)
{
    uint32_t native = lba >> 2;
    unsigned offset = (lba & 3u) * 512u;
    if (!ata_atapi_read_blocks(sub, native, 1, atapi_sector_buf))
        return 0;
    memcpy(buffer, atapi_sector_buf + offset, 512);
    return 1;
}

static int ahci_atapi_read512(unsigned sub, uint32_t lba, void *buffer)
{
    uint32_t native = lba >> 2;
    unsigned offset = (lba & 3u) * 512u;
    if (!ahci_atapi_read_blocks(sub, native, 1, atapi_sector_buf))
        return 0;
    memcpy(buffer, atapi_sector_buf + offset, 512);
    return 1;
}

/* Boot ISO loaded in RAM (Ventoy/firmware): the whole image is linear
 * memory, so a 512-byte sector is a plain copy. */
static int ram_atapi_read512(const struct block_device *dev, uint32_t lba,
                             void *buffer)
{
    const uint8_t *src;
    if (!dev || !dev->ram_base || !dev->present ||
        (uint64_t)lba + 1u > (uint64_t)dev->sectors)
        return 0;
    src = (const uint8_t *)(uintptr_t)(uint64_t)dev->ram_base +
          (uint64_t)lba * 512u;
    memcpy(buffer, src, 512);
    return 1;
}

static int dispatch_read(const struct block_device *dev, uint32_t lba,
                         void *buffer)
{
    if (dev->external)
        return block_ext_read(dev, lba, buffer);
    switch (dev->kind) {
    case BLOCK_KIND_IDE:    return ide_read(dev->sub, lba, buffer);
    case BLOCK_KIND_SATA:   return ahci_read(dev->sub, lba, buffer);
    case BLOCK_KIND_FLOPPY: return floppy_read(dev->sub, lba, buffer);
    case BLOCK_KIND_RAID:   return raid_read(dev->sub, lba, buffer);
    case BLOCK_KIND_ATAPI:
        if (dev->is_ram)
            return ram_atapi_read512(dev, lba, buffer);
        return dev->ahci_atapi ? ahci_atapi_read512(dev->sub, lba, buffer)
                               : atapi_read512(dev->sub, lba, buffer);
    default:                return 0;
    }
}

static int dispatch_write(const struct block_device *dev, uint32_t lba,
                          const void *buffer)
{
    if (dev->external)
        return dev->writable ? block_ext_write(dev, lba, buffer) : 0;
    switch (dev->kind) {
    case BLOCK_KIND_IDE:    return ide_write(dev->sub, lba, buffer);
    case BLOCK_KIND_SATA:   return ahci_write(dev->sub, lba, buffer);
    case BLOCK_KIND_FLOPPY: return floppy_write(dev->sub, lba, buffer);
    case BLOCK_KIND_RAID:   return raid_write(dev->sub, lba, buffer);
    default:                return 0;
    }
}

static void set_name_sdx(char *dst, unsigned letter_index)
{
    /* sd + letter: index 0 -> sda, 1 -> sdb, ... (wraps after 'z'). */
    dst[0] = 's';
    dst[1] = 'd';
    dst[2] = (char)('a' + (letter_index % 26));
    if (letter_index >= 26) dst[2] = (char)('a' + letter_index / 26 - 1);
    dst[3] = '\0';
    if (letter_index >= 26) { /* sdaa-style two-letter suffixes */
        dst[2] = (char)('a' + (letter_index / 26) - 1);
        dst[3] = (char)('a' + (letter_index % 26));
        dst[4] = '\0';
    }
}

static void name_with_index(char *dst, const char *prefix, unsigned index)
{
    unsigned i = 0;
    char digits[8];
    unsigned n = 0;
    while (prefix[i] && i < 5) { dst[i] = prefix[i]; ++i; }
    if (!index) digits[n++] = '0';
    while (index) { digits[n++] = (char)('0' + index % 10); index /= 10; }
    while (n) dst[i++] = digits[--n];
    dst[i] = '\0';
}

static void assign_names(void)
{
    unsigned drive, sd_index = 0, sr_index = 0;
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        if (!dev->present) continue;
        if (dev->kind == BLOCK_KIND_IDE || dev->kind == BLOCK_KIND_SATA) {
            set_name_sdx(dev->name, sd_index++);
        } else if (dev->kind == BLOCK_KIND_ATAPI) {
            if (!dev->is_ram || !dev->name[0])
                name_with_index(dev->name, "sr", sr_index++);
            else
                sr_index++;
        } else if (dev->kind == BLOCK_KIND_FLOPPY) {
            name_with_index(dev->name, "fd", dev->sub);
        } else if (dev->kind == BLOCK_KIND_RAID) {
            if (!dev->name[0])
                name_with_index(dev->name, "md",
                                drive - BLOCK_RAID_BASE);
        }
    }
}

static void assign_letters(void)
{
    unsigned drive;
    char next_hdd = 'C';
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        dev->letter = 0;
        if (!dev->present) continue;
        if (dev->kind == BLOCK_KIND_FLOPPY) {
            dev->letter = (char)('A' + dev->sub);
        } else if (dev->kind != BLOCK_KIND_ATAPI && next_hdd <= 'Z') {
            /* Compatibility helper only; user-visible addressing uses
             * the canonical block_name() names. */
            dev->letter = next_hdd++;
        }
    }
}

static int block_ext_transfer(const struct block_device *dev, int write,
                              uint32_t lba, unsigned count, void *buffer)
{
    block_rpc_request_t req;
    uint8_t msg[BLOCK_RPC_MSG_MAX];
    uint8_t *out = (uint8_t *)buffer;
    uint32_t total, data_total, got = 0;
    uint32_t seq, start;
    int saw_total = 0;
    int32_t status = -1;
    unsigned i, k;

    if (!dev || !dev->external || !dev->present || !out ||
        dev->ext_owner <= 0 || count == 0 || count > 4u ||
        (write && !dev->writable))
        return 0;
    data_total = count * BLOCK_SECTOR_SIZE;
    total = write ? 0u : data_total;
    if (data_total > BLOCK_RPC_MAX_DATA)
        return 0;
    if ((uint64_t)lba + count > (uint64_t)dev->sectors)
        return 0;
    seq = g_block_rpc_seq++;
    if (seq == 0)
        seq = g_block_rpc_seq++;
    for (i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    req.seq = seq;
    req.op = write ? BLOCK_RPC_OP_WRITE : BLOCK_RPC_OP_READ;
    req.pid = (uint32_t)proc_current_pid();
    req.slot = (uint32_t)dev->sub;
    req.lba = lba;
    req.count = count;
    if (ipc_mail_send(dev->ext_owner, BLOCK_RPC_REQ_TYPE, &req,
                      sizeof(req)) != 0)
        return 0;

    if (write) {
        uint32_t offset = 0;
        start = timer_get_ticks();
        while (offset < data_total) {
            block_rpc_data_hdr_t *h = (block_rpc_data_hdr_t *)msg;
            uint32_t chunk = data_total - offset;
            if (chunk > BLOCK_RPC_CHUNK_DATA_MAX)
                chunk = BLOCK_RPC_CHUNK_DATA_MAX;
            h->seq = seq;
            h->offset = offset;
            h->total = data_total;
            h->len = chunk;
            for (k = 0; k < chunk; k++)
                msg[BLOCK_RPC_CHUNK_HDR_SIZE + k] = out[offset + k];
            while (ipc_mail_send(dev->ext_owner, BLOCK_RPC_DATA_TYPE, msg,
                                 BLOCK_RPC_CHUNK_HDR_SIZE + chunk) != 0) {
                if ((uint32_t)(timer_get_ticks() - start) >=
                    BLOCK_RPC_TIMEOUT_TICKS)
                    return 0;
                sched_yield();
            }
            offset += chunk;
        }
    }

    start = timer_get_ticks();
    while (!saw_total || got < total) {
        /* For writes the reply carries total=0 and only confirms status. */
        for (i = 0; i < BLOCK_RPC_MAX_MSGS; i++) {
            ipc_msg_t imsg;
            const block_rpc_chunk_t *h;
            uint32_t chunk;

            if (ipc_mail_recv(proc_current_pid(), BLOCK_RPC_RESP_TYPE,
                              &imsg) != 1)
                break;
            if (imsg.len < BLOCK_RPC_CHUNK_HDR_SIZE)
                continue;
            h = (const block_rpc_chunk_t *)imsg.data;
            if (h->seq != seq)
                continue;
            status = h->status;
            total = h->total;
            saw_total = 1;
            if (h->offset != got)
                continue;
            chunk = imsg.len - BLOCK_RPC_CHUNK_HDR_SIZE;
            if (chunk > total - got)
                chunk = total - got;
            if (!write && chunk && got + chunk <= count * BLOCK_SECTOR_SIZE) {
                for (k = 0; k < chunk; k++)
                    out[got + k] =
                        imsg.data[BLOCK_RPC_CHUNK_HDR_SIZE + k];
            }
            got += chunk;
        }
        if (saw_total && got >= total)
            break;
        if ((uint32_t)(timer_get_ticks() - start) >=
            BLOCK_RPC_TIMEOUT_TICKS)
            return 0;
        sched_yield();
    }
    if (status != 0)
        return 0;
    return write || got == data_total;
}

static int block_ext_eject(const struct block_device *dev)
{
    block_rpc_request_t req;
    uint8_t msg[BLOCK_RPC_MSG_MAX];
    uint32_t seq, start;
    unsigned i;

    if (!dev || !dev->external || !dev->present || dev->ext_owner <= 0)
        return -1;
    for (i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    seq = g_block_rpc_seq++;
    if (seq == 0)
        seq = g_block_rpc_seq++;
    req.seq = seq;
    req.op = BLOCK_RPC_OP_EJECT;
    req.pid = (uint32_t)proc_current_pid();
    req.slot = (uint32_t)dev->sub;
    if (ipc_mail_send(dev->ext_owner, BLOCK_RPC_REQ_TYPE, &req,
                      sizeof(req)) != 0)
        return -1;
    start = timer_get_ticks();
    for (;;) {
        for (i = 0; i < BLOCK_RPC_MAX_MSGS; i++) {
            ipc_msg_t imsg;
            const block_rpc_chunk_t *h;
            if (ipc_mail_recv(proc_current_pid(), BLOCK_RPC_RESP_TYPE,
                              &imsg) != 1)
                break;
            if (imsg.len < BLOCK_RPC_CHUNK_HDR_SIZE)
                continue;
            h = (const block_rpc_chunk_t *)imsg.data;
            if (h->seq != seq)
                continue;
            return h->status == 0 ? 0 : -1;
        }
        if ((uint32_t)(timer_get_ticks() - start) >=
            BLOCK_RPC_TIMEOUT_TICKS)
            return -1;
        sched_yield();
    }
}

int block_register_external(int owner_pid, int kind, uint32_t sectors,
                            const char *model, int writable)
{
    struct block_device *dev = 0;
    int slot = -1;
    unsigned d;

    ensure_init();
    if (owner_pid <= 0 || sectors == 0 ||
        (kind != BLOCK_KIND_ATAPI && kind != BLOCK_KIND_SATA))
        return -1;
    if (kind == BLOCK_KIND_ATAPI) {
        for (d = 0; d < BLOCK_EXT_BASE; ++d) {
            if (devices[d].present && devices[d].kind == BLOCK_KIND_ATAPI &&
                !devices[d].is_ram && !devices[d].external) {
                slot = (int)d;
                dev = &devices[d];
                break;
            }
        }
    }
    if (!dev) {
        for (d = BLOCK_EXT_BASE; d < BLOCK_DRIVE_COUNT; ++d) {
            if (!devices[d].present) {
                slot = (int)d;
                dev = &devices[d];
                break;
            }
        }
    }
    if (!dev)
        return -1;
    dev->present = 1;
    dev->kind = kind;
    dev->ahci_atapi = 0;
    dev->is_ram = 0;
    dev->external = 1;
    dev->removable = 1;
    dev->ejectable = kind == BLOCK_KIND_ATAPI ? 1 : 0;
    dev->writable = kind == BLOCK_KIND_ATAPI ? 0 : (writable ? 1 : 0);
    dev->ext_owner = owner_pid;
    dev->ram_base = 0;
    dev->sub = (unsigned)slot;
    dev->sectors = sectors;
    block_copy_text(dev->model, sizeof(dev->model), model ? model : "External");
    dev->name[0] = '\0';
    dev->letter = 0;
    assign_names();
    assign_letters();
    return slot;
}

int block_unregister_external(int slot)
{
    struct block_device *dev;

    if (slot < BLOCK_EXT_BASE || slot >= BLOCK_DRIVE_COUNT)
        return -1;
    ensure_init();
    dev = &devices[slot];
    if (!dev->present || !dev->external)
        return -1;
    block_copy_text(dev->model, sizeof(dev->model), "");
    dev->present = 0;
    dev->external = 0;
    dev->removable = 0;
    dev->ejectable = 0;
    dev->writable = 0;
    dev->ext_owner = 0;
    dev->sectors = 0;
    dev->name[0] = '\0';
    dev->letter = 0;
    assign_names();
    assign_letters();
    return 0;
}

int block_set_external_media(int slot, uint32_t sectors)
{
    struct block_device *dev;

    ensure_init();
    if (slot < BLOCK_EXT_BASE || slot >= BLOCK_DRIVE_COUNT)
        return -1;
    dev = &devices[slot];
    if (!dev->external)
        return -1;
    if (sectors == 0) {
        dev->present = 0;
        dev->sectors = 0;
    } else {
        dev->present = 1;
        dev->sectors = sectors;
    }
    assign_names();
    assign_letters();
    return 0;
}

int block_removable(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present)
        return 0;
    return devices[drive].removable ? 1 : 0;
}

int block_ejectable(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present)
        return 0;
    return devices[drive].ejectable ? 1 : 0;
}

int block_register_virtual(int kind, unsigned sub_index, uint32_t sectors,
                           const char *model, const char *name)
{
    unsigned drive;
    if (kind != BLOCK_KIND_RAID) return -1;
    for (drive = BLOCK_RAID_BASE; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        if (dev->present) continue;
        dev->present = 1;
        dev->kind = kind;
        dev->removable = 0;
        dev->ejectable = 0;
        dev->sub = sub_index;
        dev->sectors = sectors;
        copy_text(dev->model, sizeof(dev->model), model);
        copy_text(dev->name, sizeof(dev->name), name);
        return (int)drive;
    }
    return -1;
}

static void ensure_init(void);
static void assign_names(void);
static void assign_letters(void);

int block_register_ramdisk(uint64_t base, uint64_t size)
{
    struct block_device *dev;
    uint64_t sectors;

    ensure_init();
    if (base == 0 || size < 2048u || (base & 0x1FFu) != 0)
        return 0;
    if (base > 0xFFFFFFFFULL)
        return 0; /* kernel identity map covers the low 4 GiB only */
    sectors = size / 512u;
    if (sectors == 0 || sectors > 0xFFFFFFFFULL)
        return 0;
    dev = &devices[BLOCK_RAM_BASE];
    dev->present = 1;
    dev->kind = BLOCK_KIND_ATAPI;
    dev->ahci_atapi = 0;
    dev->is_ram = 1;
    dev->removable = 0;
    dev->ejectable = 0;
    dev->ram_base = (uint32_t)base;
    dev->sub = 0;
    dev->sectors = (uint32_t)sectors;
    copy_text(dev->model, sizeof(dev->model), "DeltaOS ISO RAM disk");
    dev->name[0] = '\0';
    dev->letter = 0;
    assign_names();
    assign_letters();
    return 1;
}

void block_init(unsigned kind_in, unsigned number_in)
{
    static const unsigned char ide_sd_index[BLOCK_IDE_COUNT] = {
        0, 2, 1, 3 /* sda, sdc, sdb, sdd: historical order */
    };
    unsigned drive, port;

    if (block_initialized) return;
    block_initialized = 1;
    boot_kind = kind_in;
    boot_number = number_in;
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        devices[drive].is_ram = 0;
        devices[drive].ram_base = 0;
        devices[drive].removable = 0;
        devices[drive].ejectable = 0;
    }

    for (drive = 0; drive < BLOCK_IDE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        dev->kind = BLOCK_KIND_IDE;
        dev->removable = 0;
        dev->ejectable = 0;
        dev->sub = drive;
        if (ata_present(drive)) {
            dev->present = 1;
            dev->sectors = ata_sector_count(drive);
            ata_model(drive, dev->model, sizeof(dev->model));
            set_name_sdx(dev->name, ide_sd_index[drive]);
        } else if (ata_is_atapi(drive)) {
            uint32_t blocks = ata_atapi_block_count(drive);
            if (blocks) {
                dev->present = 1;
                dev->kind = BLOCK_KIND_ATAPI;
                dev->removable = 1;
                dev->ejectable = 1;
                /* 512-byte units, like every other device. */
                dev->sectors = blocks * 4u;
                ata_model(drive, dev->model, sizeof(dev->model));
                dev->name[0] = 's'; dev->name[1] = 'r';
                dev->name[2] = (char)('0' + drive); dev->name[3] = '\0';
            }
        }
    }

    ahci_init();
    for (port = 0; port < ahci_count() &&
                  port < BLOCK_AHCI_COUNT; ++port) {
        struct block_device *dev = &devices[BLOCK_AHCI_BASE + port];
        dev->kind = BLOCK_KIND_SATA;
        dev->removable = 0;
        dev->ejectable = 0;
        dev->sub = port;
        if (ahci_present(port)) {
            dev->present = 1;
            dev->sectors = ahci_sector_count(port);
            ahci_model(port, dev->model, sizeof(dev->model));
            set_name_sdx(dev->name, 4 + port); /* after IDE sda..sdd */
        } else if (ahci_is_atapi(port)) {
            uint32_t blocks = ahci_atapi_block_count(port);
            if (blocks) {
                unsigned drive_no = BLOCK_AHCI_BASE + port;
                dev->present = 1;
                dev->kind = BLOCK_KIND_ATAPI;
                dev->ahci_atapi = 1;
                dev->removable = 1;
                dev->ejectable = 1;
                dev->sectors = blocks * 4u; /* present in 512-byte units */
                ahci_model(port, dev->model, sizeof(dev->model));
                dev->name[0] = 's';
                dev->name[1] = 'r';
                if (drive_no < 10) {
                    dev->name[2] = (char)('0' + drive_no);
                    dev->name[3] = '\0';
                } else {
                    dev->name[2] = (char)('0' + drive_no / 10);
                    dev->name[3] = (char)('0' + drive_no % 10);
                    dev->name[4] = '\0';
                }
            }
        }
    }

    for (drive = 0; drive < BLOCK_FLOPPY_COUNT; ++drive) {
        struct block_device *dev = &devices[BLOCK_FLOPPY_BASE + drive];
        dev->kind = BLOCK_KIND_FLOPPY;
        dev->removable = 1;
        dev->ejectable = 0;
        dev->sub = drive;
        if (floppy_present(drive)) {
            dev->present = 1;
            dev->sectors = floppy_sector_count(drive);
            floppy_model(drive, dev->model, sizeof(dev->model));
            dev->name[0] = 'f'; dev->name[1] = 'd';
            dev->name[2] = (char)('0' + drive); dev->name[3] = '\0';
        }
    }

    raid_init(); /* registers virtual arrays into the RAID slots */

    assign_names();
    assign_letters();
}

static void ensure_init(void)
{
    if (!block_initialized)
        block_init(BLOCK_BOOT_UNKNOWN, 0);
}

uint32_t block_sector_count(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present) return 0;
    return devices[drive].sectors;
}

int block_present(unsigned drive)
{
    ensure_init();
    return drive < BLOCK_DRIVE_COUNT && devices[drive].present;
}

void block_model(unsigned drive, char *buffer, unsigned capacity)
{
    ensure_init();
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (drive < BLOCK_DRIVE_COUNT && devices[drive].present)
        copy_text(buffer, capacity, devices[drive].model);
}

int block_read(unsigned drive, uint32_t lba, void *buffer)
{
    int ok;
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (lba >= devices[drive].sectors) return 0;
    ok = dispatch_read(&devices[drive], lba, buffer);
    if (ok) {
        devices[drive].read_ops++;
        devices[drive].read_bytes += 512u;
    }
    return ok;
}

int block_write(unsigned drive, uint32_t lba, const void *buffer)
{
    int ok;
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (lba >= devices[drive].sectors) return 0;
    ok = dispatch_write(&devices[drive], lba, buffer);
    if (ok) {
        devices[drive].write_ops++;
        devices[drive].write_bytes += 512u;
    }
    return ok;
}

int block_phys_read(unsigned drive, uint32_t lba, void *buffer)
{
    int ok;
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (devices[drive].kind == BLOCK_KIND_RAID) return 0;
    if (lba >= devices[drive].sectors) return 0;
    ok = dispatch_read(&devices[drive], lba, buffer);
    if (ok) {
        devices[drive].read_ops++;
        devices[drive].read_bytes += 512u;
    }
    return ok;
}

int block_phys_write(unsigned drive, uint32_t lba, const void *buffer)
{
    int ok;
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (devices[drive].kind == BLOCK_KIND_RAID) return 0;
    if (lba >= devices[drive].sectors) return 0;
    ok = dispatch_write(&devices[drive], lba, buffer);
    if (ok) {
        devices[drive].write_ops++;
        devices[drive].write_bytes += 512u;
    }
    return ok;
}

int block_kind(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT) return BLOCK_KIND_NONE;
    return devices[drive].present ? devices[drive].kind : BLOCK_KIND_NONE;
}

void block_io_stats(unsigned drive, uint64_t *read_ops, uint64_t *write_ops,
                    uint64_t *read_bytes, uint64_t *write_bytes)
{
    ensure_init();
    if (read_ops) *read_ops = 0;
    if (write_ops) *write_ops = 0;
    if (read_bytes) *read_bytes = 0;
    if (write_bytes) *write_bytes = 0;
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present)
        return;
    if (read_ops) *read_ops = devices[drive].read_ops;
    if (write_ops) *write_ops = devices[drive].write_ops;
    if (read_bytes) *read_bytes = devices[drive].read_bytes;
    if (write_bytes) *write_bytes = devices[drive].write_bytes;
}

void block_name(unsigned drive, char *buffer, unsigned capacity)
{
    ensure_init();
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (drive < BLOCK_DRIVE_COUNT && devices[drive].present)
        copy_text(buffer, capacity, devices[drive].name);
}

static int name_suffix_uint(const char *p, unsigned *out)
{
    unsigned value = 0, digits = 0;
    if (!p || !*p) return 0;
    while (*p) {
        if (*p < '0' || *p > '9') return 0;
        value = value * 10u + (unsigned)(*p - '0');
        if (value > 4095u) return 0;
        ++digits;
        ++p;
    }
    if (!digits || value == 0) return 0;
    *out = value;
    return 1;
}

void block_part_name(unsigned drive, unsigned part, char *buffer,
                     unsigned capacity)
{
    char base[16];
    unsigned i, len = 0;
    ensure_init();
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (!block_present(drive)) return;
    block_name(drive, base, sizeof(base));
    if (!base[0]) return;
    for (i = 0; base[i] && len + 1 < capacity; ++i) buffer[len++] = base[i];
    if (part) {
        unsigned last = i ? (unsigned char)base[i - 1] : 0;
        char digits[12];
        unsigned n = 0;
        if (last >= '0' && last <= '9') {
            if (len + 1 < capacity) buffer[len++] = 'p';
        }
        while (part) { digits[n++] = (char)('0' + part % 10); part /= 10; }
        while (n && len + 1 < capacity) buffer[len++] = digits[--n];
    }
    buffer[len] = '\0';
}

int block_resolve_name(const char *name, unsigned *drive_out,
                       unsigned *part_out)
{
    unsigned drive, best_drive = BLOCK_DRIVE_COUNT, best_len = 0;
    unsigned best_part = 0;
    const char *spec = name;
    if (!name || !*name) return 0;
    if (spec[0] == '/' && spec[1] == 'd' && spec[2] == 'e' &&
        spec[3] == 'v' && spec[4] == '/')
        spec += 5;
    if (!*spec) return 0;
    ensure_init();
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        char nm[16];
        unsigned i, len = 0;
        const char *rest;
        unsigned part = 0;
        int ok = 0;
        if (!devices[drive].present) continue;
        block_name(drive, nm, sizeof(nm));
        while (nm[len]) ++len;
        if (!len) continue;
        for (i = 0; i < len; ++i)
            if (spec[i] != nm[i]) break;
        if (i != len) continue;
        rest = spec + len;
        if (!*rest) {
            ok = 1;
            part = 0;
        } else if (nm[len - 1] >= '0' && nm[len - 1] <= '9') {
            if ((*rest == 'p' || *rest == 'P') &&
                name_suffix_uint(rest + 1, &part))
                ok = 1;
        } else {
            if (name_suffix_uint(rest, &part)) ok = 1;
        }
        if (ok && len > best_len) {
            best_len = len;
            best_drive = drive;
            best_part = part;
        }
    }
    if (best_drive >= BLOCK_DRIVE_COUNT) return 0;
    if (drive_out) *drive_out = best_drive;
    if (part_out) *part_out = best_part;
    return 1;
}

char block_letter(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present) return 0;
    return devices[drive].letter;
}

int block_drive_for_letter(char letter)
{
    unsigned drive;
    ensure_init();
    if (letter >= 'a' && letter <= 'z') letter = (char)(letter - 'a' + 'A');
    if (letter < 'A' || letter > 'Z') return -1;
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        if (devices[drive].present && devices[drive].letter == letter)
            return (int)drive;
    }
    return -1;
}

unsigned block_boot_slot(void)
{
    unsigned drive;
    ensure_init();
    if (boot_kind == BLOCK_BOOT_FLOPPY) {
        unsigned idx = boot_number & 1u;
        struct block_device *dev = &devices[BLOCK_FLOPPY_BASE + idx];
        if (dev->present) return BLOCK_FLOPPY_BASE + idx;
        for (drive = 0; drive < BLOCK_FLOPPY_COUNT; ++drive) {
            if (devices[BLOCK_FLOPPY_BASE + drive].present)
                return BLOCK_FLOPPY_BASE + drive;
        }
        return BLOCK_FLOPPY_BASE;
    }
    if (boot_kind == BLOCK_BOOT_CD) {
        /* Booted from CD/DVD: prefer the ATAPI medium even when an HDD
         * (e.g. an empty VDI/VMDK) is attached as drive 0. A boot ISO
         * loaded in RAM (Ventoy/firmware) takes priority over hardware. */
        struct block_device *ramdev = &devices[BLOCK_RAM_BASE];
        if (ramdev->present && ramdev->is_ram)
            return BLOCK_RAM_BASE;
        for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
            struct block_device *dev = &devices[drive];
            if (dev->present && dev->kind == BLOCK_KIND_ATAPI)
                return drive;
        }
    }
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        if (dev->present && dev->kind != BLOCK_KIND_FLOPPY &&
            dev->kind != BLOCK_KIND_ATAPI)
            return drive;
    }
    /* Booted from a CD with no hard disk attached (or an unknown boot
     * medium): the CD is the boot (and therefore default) volume. */
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        if (dev->present && dev->kind == BLOCK_KIND_ATAPI)
            return drive;
    }
    return 0;
}

int block_read2048(unsigned drive, uint32_t lba, void *buffer)
{
    uint8_t *bytes = buffer;
    unsigned i;
    int ok = 0;
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !bytes)
        return 0;
    if (devices[drive].external) {
        ok = block_ext_read4(&devices[drive], lba * 4u, bytes);
    } else if (devices[drive].kind == BLOCK_KIND_ATAPI && !devices[drive].is_ram) {
        if (lba >= devices[drive].sectors / 4u) return 0;
        if (devices[drive].ahci_atapi)
            ok = ahci_atapi_read_blocks(devices[drive].sub, lba, 1, bytes);
        else
            ok = ata_atapi_read_blocks(devices[drive].sub, lba, 1, bytes);
    } else {
        ok = 1;
        for (i = 0; i < 4; ++i) {
            uint32_t sector = lba * 4u + i;
            if (sector >= devices[drive].sectors ||
                !dispatch_read(&devices[drive], sector, bytes + (size_t)i * 512u)) {
                ok = 0;
                break;
            }
        }
    }
    if (ok) {
        devices[drive].read_ops++;
        devices[drive].read_bytes += 2048u;
    }
    return ok;
}

static int block_atapi_update(unsigned drive, uint32_t blocks,
                              const char *model, int ahci_atapi)
{
    struct block_device *dev = &devices[drive];
    int changed = 0;
    uint32_t sectors = blocks ? blocks * 4u : 0u;

    if (blocks) {
        if (!dev->present || dev->kind != BLOCK_KIND_ATAPI ||
            dev->sectors != sectors)
            changed = 1;
        dev->present = 1;
        dev->kind = BLOCK_KIND_ATAPI;
        dev->ahci_atapi = ahci_atapi;
        dev->is_ram = 0;
        dev->external = 0;
        dev->removable = 1;
        dev->ejectable = 1;
        dev->sectors = sectors;
        if (model)
            block_copy_text(dev->model, sizeof(dev->model), model);
    } else if (dev->present) {
        dev->present = 0;
        dev->sectors = 0;
        dev->name[0] = '\0';
        changed = 1;
    }
    return changed;
}

uint32_t block_rescan_media(void)
{
    uint32_t mask = 0u;
    unsigned drive, port;
    char model[48];

    ensure_init();
    for (drive = 0; drive < BLOCK_IDE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        uint32_t blocks;
        if (dev->external)
            continue; /* устройством управляет внешний драйвер */
        if (!ata_is_atapi(drive)) {
            if (dev->present && dev->kind == BLOCK_KIND_ATAPI &&
                !dev->is_ram) {
                dev->present = 0;
                dev->sectors = 0;
                dev->name[0] = '\0';
                mask |= 1u << drive;
            }
            continue;
        }
        blocks = ata_atapi_refresh(drive);
        ata_model(drive, model, sizeof(model));
        if (block_atapi_update(drive, blocks, model, 0))
            mask |= 1u << drive;
    }
    for (port = 0; port < ahci_count() && port < BLOCK_AHCI_COUNT; ++port) {
        unsigned slot = BLOCK_AHCI_BASE + port;
        struct block_device *dev = &devices[slot];
        uint32_t blocks;
        if (dev->external)
            continue;
        if (!ahci_is_atapi(port)) {
            if (dev->present && dev->kind == BLOCK_KIND_ATAPI) {
                dev->present = 0;
                dev->sectors = 0;
                dev->name[0] = '\0';
                mask |= 1u << slot;
            }
            continue;
        }
        blocks = ahci_atapi_refresh(port);
        ahci_model(port, model, sizeof(model));
        if (block_atapi_update(slot, blocks, model, 1))
            mask |= 1u << slot;
    }
    if (mask) {
        assign_names();
        assign_letters();
    }
    return mask;
}

int block_eject(unsigned drive)
{
    struct block_device *dev;
    int ok = 0;

    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present)
        return -1;
    dev = &devices[drive];
    if (dev->ejectable) {
        if (dev->is_ram)
            return -1;
        if (dev->external) {
            ok = block_ext_eject(dev) == 0;
        } else if (dev->kind == BLOCK_KIND_ATAPI) {
            ok = dev->ahci_atapi ? ahci_atapi_eject(dev->sub)
                                 : ata_atapi_eject(dev->sub);
        }
    } else if (dev->removable) {
        if (dev->external)
            ok = block_ext_eject(dev) == 0;
        else if (dev->kind == BLOCK_KIND_FLOPPY)
            ok = 1;
    } else {
        return -1;
    }
    if (!ok)
        return -1;
    dev->present = 0;
    dev->sectors = 0;
    dev->name[0] = '\0';
    assign_names();
    assign_letters();
    return 0;
}
