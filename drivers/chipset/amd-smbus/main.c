/* amd-smbus — внешний драйвер SMBus-контроллера AMD (vendor 0x1022).
 *
 * Поддерживает AMD SB600/700/800 (1022:4385), Hudson (1022:780B) и
 * FCH (1022:790B; в том числе Stoney Ridge). Контроллер PIIX4-совместимого
 * register layout: SMBBA в PCI config 0x90 (бит 0 — enable, база в битах
 * 15:5), Host Status/Control/Command/Address/Data/Block Data по offset
 * 0x00/0x02/0x03/0x04/0x05/0x06/0x07 от I/O базы, SMBHSTCFG в config 0xD2.
 * Драйвер включает I/O/MEM decode и SMBus host config, а также предоставляет
 * примитивы byte/word/block-чтения и block-записи для будущего SMBus API
 * (в init реальные шинные транзакции не выполняются). */

#include "driver_entry.h"
#include "libdelta.h"
#include "chipset/amd_common.h"

#define AMD_SMBUS_HSTSTS   0x00u
#define AMD_SMBUS_HSTCNT   0x02u
#define AMD_SMBUS_HSTCMD   0x03u
#define AMD_SMBUS_HSTADD   0x04u
#define AMD_SMBUS_HSTDAT0  0x05u
#define AMD_SMBUS_HSTDAT1  0x06u
#define AMD_SMBUS_BLKDAT   0x07u
#define AMD_SMBUS_AUXSTS   0x0Cu
#define AMD_SMBUS_AUXCTL   0x0Du
#define AMD_SMBUS_HSTCFG   0x0Eu

#define AMD_SMBUS_STS_BUSY     0x01u
#define AMD_SMBUS_STS_INTR     0x02u
#define AMD_SMBUS_STS_DEV_ERR  0x04u
#define AMD_SMBUS_STS_BUS_ERR  0x08u
#define AMD_SMBUS_STS_FAILED   0x10u
#define AMD_SMBUS_STS_ERR_MASK (AMD_SMBUS_STS_DEV_ERR | \
                                AMD_SMBUS_STS_BUS_ERR | \
                                AMD_SMBUS_STS_FAILED)

#define AMD_SMBUS_CNT_START      0x40u
#define AMD_SMBUS_CNT_LAST_BYTE  0x20u
#define AMD_SMBUS_CNT_PROT_BYTE      0x04u
#define AMD_SMBUS_CNT_PROT_BYTE_DATA 0x08u
#define AMD_SMBUS_CNT_PROT_WORD_DATA 0x0Cu
#define AMD_SMBUS_CNT_PROT_BLOCK     0x14u
#define AMD_SMBUS_BLOCK_MAX          32u

typedef struct amd_smbus_id {
    uint16_t device;
    const char *chip;
} amd_smbus_id_t;

static const amd_smbus_id_t g_smbus[] = {
    { 0x4385u, "sb600-sb800" },
    { 0x780Bu, "hudson" },
    { 0x790Bu, "fch" }
};

static uint8_t amd_smbus_in(unsigned base, unsigned offset)
{
    return (uint8_t)(delta_drv_io_read(base + offset, 1u) & 0xFFu);
}

static void amd_smbus_out(unsigned base, unsigned offset, uint8_t value)
{
    (void)delta_drv_io_write(base + offset, 1u, value);
}

static void amd_smbus_clear(unsigned base)
{
    amd_smbus_out(base, AMD_SMBUS_HSTSTS, 0xFFu);
}

static int amd_smbus_valid_base(unsigned base)
{
    return base >= 0x100u && base <= 0xFFE0u && (base & 0x1Fu) == 0u;
}

static int amd_smbus_valid_addr(uint8_t addr)
{
    return addr <= 0x7Fu;
}

static int amd_smbus_wait_idle(unsigned base)
{
    unsigned i;
    for (i = 0; i < 200000u; i++) {
        if ((amd_smbus_in(base, AMD_SMBUS_HSTSTS) &
             AMD_SMBUS_STS_BUSY) == 0u)
            return 0;
    }
    return -1;
}

static int amd_smbus_wait_done(unsigned base)
{
    unsigned i;
    for (i = 0; i < 200000u; i++) {
        uint8_t sts = amd_smbus_in(base, AMD_SMBUS_HSTSTS);
        if (sts & AMD_SMBUS_STS_ERR_MASK)
            return -1;
        if (sts & AMD_SMBUS_STS_INTR)
            return 0;
    }
    return -1;
}

/* SMBus byte/word/block примитивы (7-bit адрес устройства; PIIX4/AMD
 * совместимый протокол). Возвращают 0 при успехе и -1 при ошибке/таймауте. */
int amd_smbus_read_byte(unsigned base, uint8_t addr, uint8_t cmd,
                        uint8_t *value)
{
    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr) || !value)
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)((addr << 1) | 1u));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_BYTE);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    *value = amd_smbus_in(base, AMD_SMBUS_HSTDAT0);
    amd_smbus_clear(base);
    return 0;
}

int amd_smbus_write_byte(unsigned base, uint8_t addr, uint8_t cmd,
                         uint8_t value)
{
    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr))
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)(addr << 1));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTDAT0, value);
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_BYTE);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    amd_smbus_clear(base);
    return 0;
}

int amd_smbus_read_byte_data(unsigned base, uint8_t addr, uint8_t cmd,
                             uint8_t *value)
{
    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr) || !value)
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)((addr << 1) | 1u));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_BYTE_DATA);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    *value = amd_smbus_in(base, AMD_SMBUS_HSTDAT0);
    amd_smbus_clear(base);
    return 0;
}

int amd_smbus_write_byte_data(unsigned base, uint8_t addr, uint8_t cmd,
                              uint8_t value)
{
    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr))
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)(addr << 1));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTDAT0, value);
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_BYTE_DATA);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    amd_smbus_clear(base);
    return 0;
}

int amd_smbus_read_word_data(unsigned base, uint8_t addr, uint8_t cmd,
                             uint16_t *value)
{
    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr) || !value)
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)((addr << 1) | 1u));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_WORD_DATA);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    *value = (uint16_t)amd_smbus_in(base, AMD_SMBUS_HSTDAT0) |
             ((uint16_t)amd_smbus_in(base, AMD_SMBUS_HSTDAT1) << 8);
    amd_smbus_clear(base);
    return 0;
}

int amd_smbus_write_word_data(unsigned base, uint8_t addr, uint8_t cmd,
                              uint16_t value)
{
    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr))
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)(addr << 1));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTDAT0, (uint8_t)(value & 0xFFu));
    amd_smbus_out(base, AMD_SMBUS_HSTDAT1, (uint8_t)(value >> 8));
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_WORD_DATA);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    amd_smbus_clear(base);
    return 0;
}

int amd_smbus_read_block(unsigned base, uint8_t addr, uint8_t cmd,
                         uint8_t *buf, unsigned capacity, unsigned *length)
{
    unsigned n, i;

    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr) ||
        !buf || !length || capacity == 0u)
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)((addr << 1) | 1u));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_BLOCK);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    n = amd_smbus_in(base, AMD_SMBUS_HSTDAT0);
    if (n > AMD_SMBUS_BLOCK_MAX)
        n = AMD_SMBUS_BLOCK_MAX;
    if (n > capacity)
        n = capacity;
    for (i = 0; i < n; i++)
        buf[i] = amd_smbus_in(base, AMD_SMBUS_BLKDAT);
    *length = n;
    amd_smbus_clear(base);
    return 0;
}

int amd_smbus_write_block(unsigned base, uint8_t addr, uint8_t cmd,
                          const uint8_t *buf, unsigned length)
{
    unsigned i;

    if (!amd_smbus_valid_base(base) || !amd_smbus_valid_addr(addr) ||
        !buf || length == 0u || length > AMD_SMBUS_BLOCK_MAX)
        return -1;
    if (amd_smbus_wait_idle(base) != 0)
        return -1;
    amd_smbus_clear(base);
    amd_smbus_out(base, AMD_SMBUS_HSTADD, (uint8_t)(addr << 1));
    amd_smbus_out(base, AMD_SMBUS_HSTCMD, cmd);
    amd_smbus_out(base, AMD_SMBUS_HSTDAT0, (uint8_t)length);
    for (i = 0; i < length; i++)
        amd_smbus_out(base, AMD_SMBUS_BLKDAT, buf[i]);
    amd_smbus_out(base, AMD_SMBUS_HSTCNT,
                  AMD_SMBUS_CNT_START | AMD_SMBUS_CNT_PROT_BLOCK);
    if (amd_smbus_wait_done(base) != 0) {
        amd_smbus_clear(base);
        return -1;
    }
    amd_smbus_clear(base);
    return 0;
}

static int amd_smbus_init(unsigned arg)
{
    const amd_smbus_id_t *found = 0;
    int pci = -1;
    uint32_t smbba, cfg, cmd;
    unsigned base, ioen, status, rev, hstcfg, hstcnt;
    unsigned i;
    char line[224];
    char *p;

    (void)arg;
    for (i = 0; i < sizeof(g_smbus) / sizeof(g_smbus[0]); i++) {
        pci = delta_drv_pci_find(AMD_CHIPSET_VENDOR, g_smbus[i].device);
        if (pci >= 0) {
            found = &g_smbus[i];
            break;
        }
    }
    if (pci < 0) {
        /* Fallback: SMBus controller class 0c:05:00 AMD. */
        for (i = 0; i < 16u; i++) {
            int cand = delta_drv_pci_find_class(0x0C0500u, i);
            uint32_t cid;
            if (cand < 0)
                break;
            cid = delta_drv_pci_read((unsigned)cand, 0x00u);
            if ((cid & 0xFFFFu) == AMD_CHIPSET_VENDOR) {
                pci = cand;
                break;
            }
        }
    }
    if (pci < 0) {
        delta_serial_print("AMD-SMBUS: device not present\n");
        return 0;
    }

    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    if ((cmd & 0x3u) != 0x3u) {
        (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 0x3u);
        cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    }
    smbba = delta_drv_pci_read((unsigned)pci, 0x90u);
    base = (unsigned)(smbba & 0xFFE0u);
    ioen = (unsigned)(smbba & 1u);
    if (!amd_smbus_valid_base(base)) {
        delta_serial_print("AMD-SMBUS: invalid SMBBA, disabled\n");
        return 0;
    }

    cfg = delta_drv_pci_read((unsigned)pci, 0xD0u);
    if ((cfg & 0x00010000u) == 0u) {
        (void)delta_drv_pci_write((unsigned)pci, 0xD0u,
                                  cfg | 0x00010000u);
        cfg = delta_drv_pci_read((unsigned)pci, 0xD0u);
    }
    rev = (cfg >> 24) & 0xFFu;
    hstcfg = (cfg >> 16) & 0xFFu;
    status = (unsigned)amd_smbus_in(base, AMD_SMBUS_HSTSTS);
    hstcnt = (unsigned)amd_smbus_in(base, AMD_SMBUS_HSTCNT);

    p = line;
    p = amd_str(p, "AMD-SMBUS ready chip=");
    p = amd_str(p, found ? found->chip : "amd-smbus");
    p = amd_str(p, " pci=");
    p = amd_pci_bdf(p, (unsigned)pci);
    p = amd_str(p, " base=0x");
    p = amd_hex32(p, base);
    p = amd_str(p, " ioen=");
    p = amd_uint(p, ioen);
    p = amd_str(p, " cfg=0x");
    p = amd_hex32(p, hstcfg);
    p = amd_str(p, " rev=0x");
    p = amd_hex32(p, rev);
    p = amd_str(p, " status=0x");
    p = amd_hex32(p, status);
    p = amd_str(p, " cnt=0x");
    p = amd_hex32(p, hstcnt);
    p = amd_str(p, " cmd=0x");
    p = amd_hex32(p, cmd & 0xFFFFu);
    p = amd_str(p, " tx=byte/word/block\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("amd-smbus", "1.0.0", "generic",
                      amd_smbus_init, 0);
