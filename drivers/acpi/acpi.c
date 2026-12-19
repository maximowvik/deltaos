#include "acpi.h"
#include "irq.h"
#include "pic.h"
#include "printk.h"
#include <stdint.h>

/* ============================================================================
 * Minimal I/O
 * ============================================================================ */
static inline void outb(u16 port, u8 val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void outw(u16 port, u16 val) {
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

static inline u16 inw(u16 port) {
    u16 val;
    __asm__ volatile("inw %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void outl(u16 port, u32 val) {
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

/* ============================================================================
 * Global ACPI State
 * ============================================================================ */
static u16 g_pm1a_cnt_blk = 0;
static u16 g_pm1b_cnt_blk = 0;
static u16 g_pm1a_cnt_len = 0;
static u16 g_pm1a_evt_blk = 0;
static u16 g_pm1b_evt_blk = 0;
static u8  g_pm1_evt_len = 0;
static u8  g_sci_int = 0;
static int g_acpi_available = 0;
static u64 g_xsdt_addr = 0;
static u32 g_fadt_smi_cmd = 0;
static u8  g_fadt_acpi_enable = 0;
static u8  g_fadt_acpi_disable = 0;
static u32 g_acpi_tables[32];
static int g_acpi_table_count = 0;

static acpi_gas_t g_reset_reg;
static u8  g_reset_value = 0;
static int g_reset_reg_valid = 0;
static u8  g_s5_slp_typ = 5;
static int g_s5_slp_valid = 0;
static int g_irq_installed = 0;

/* State claimed by the external user-space ACPI driver. */
static struct sys_acpi_state g_ext_acpi;
static int g_ext_acpi_valid = 0;

#define ACPI_SCI_EN              0x0001u
#define ACPI_PM1_PWRBTN_STS      0x0100u
#define ACPI_PM1_PWRBTN_EN       0x0100u
#define ACPI_SLP_TYP_SHIFT       10
#define ACPI_SLP_TYP_MASK        7u
#define ACPI_SLP_EN              0x2000u
#define ACPI_MAX_SDT_LEN         (16u * 1024u * 1024u)
#define ACPI_MAX_TABLES          32

/* ============================================================================
 * Minimal COM1 output for test markers (the BSOD uses its own copy too).
 * ============================================================================ */
static void acpi_serial_char(char c) {
    while (!(inb(0x3F8 + 5) & 0x20)) { }
    outb(0x3F8, (u8)c);
}

static void acpi_serial_line(const char *s) {
    while (s && *s)
        acpi_serial_char(*s++);
    acpi_serial_char('\r');
    acpi_serial_char('\n');
}

/* ============================================================================
 * Utility Functions
 * ============================================================================ */
static u8 checksum(const void* data, u32 len) {
    const u8* p = (const u8*)data;
    u8 sum = 0;
    for (u32 i = 0; i < len; i++) sum += p[i];
    return sum;
}

static int memcmp(const void* a, const void* b, u32 n) {
    const u8* pa = (const u8*)a;
    const u8* pb = (const u8*)b;
    for (u32 i = 0; i < n; i++) {
        if (pa[i] != pb[i]) return pa[i] - pb[i];
    }
    return 0;
}

static int strncmp4(const void* a, const char* b) {
    const u8* pa = (const u8*)a;
    for (int i = 0; i < 4; i++) {
        if (pa[i] != b[i]) return pa[i] - b[i];
    }
    return 0;
}

/* ============================================================================
 * RSDP Search
 * ============================================================================ */
static int rsdp_is_valid(const rsdp_t* rsdp) {
    if (memcmp(rsdp->signature, "RSD PTR ", 8) != 0) return 0;
    if (checksum(rsdp, sizeof(rsdp_t)) != 0) return 0;
    if (rsdp->revision >= 2) {
        const rsdp20_t* r2 = (const rsdp20_t*)rsdp;
        if (r2->length < sizeof(rsdp20_t) || r2->length > 4096) return 0;
        if (checksum(r2, r2->length) != 0) return 0;
    }
    if (rsdp->rsdt_addr != 0) return 1;
    if (rsdp->revision >= 2) {
        const rsdp20_t* r2 = (const rsdp20_t*)rsdp;
        if (r2->xsdt_addr != 0 && r2->xsdt_addr <= 0xFFFFFFFFULL)
            return 1;
    }
    return 0;
}

static rsdp_t* scan_rsdp(u32 start, u32 end) {
    for (u32 addr = start; addr + sizeof(rsdp_t) <= end; addr += 16) {
        rsdp_t* rsdp = (rsdp_t*)(uintptr_t)addr;
        if (rsdp_is_valid(rsdp))
            return rsdp;
    }
    return 0;
}

static rsdp_t* find_rsdp(void) {
    u16 ebda_seg = 0;
    /* Читаем сегмент EBDA из области данных BIOS (0x040E) напрямую —
     * иначе GCC считает разыменование 0x40E выходом за границы массива. */
    ebda_seg = *(volatile u16 *)(uintptr_t)0x40e;
    u32 ebda_base = (u32)ebda_seg << 4;

    if (ebda_base >= 0x80000 && ebda_base < 0xA0000) {
        rsdp_t* rsdp = scan_rsdp(ebda_base, ebda_base + 1024);
        if (rsdp)
            return rsdp;
    }

    /* Search in 0x000E0000 - 0x000FFFFF (BIOS ROM area) */
    return scan_rsdp(0xE0000, 0x100000);
}

/* ============================================================================
 * RSDT/XSDT Parsing
 * ============================================================================ */
static fadt_t* scan_sdt(u64 sdt_addr) {
    if (sdt_addr == 0 || sdt_addr > 0xFFFFFFFFULL)
        return 0;

    u32 table_addr = (u32)sdt_addr;
    const acpi_sdt_header_t* sdt =
        (const acpi_sdt_header_t*)(uintptr_t)table_addr;

    int is_xsdt;
    if (memcmp(sdt->signature, "XSDT", 4) == 0) {
        is_xsdt = 1;
    } else if (memcmp(sdt->signature, "RSDT", 4) == 0) {
        is_xsdt = 0;
    } else {
        return 0;
    }

    u32 length = sdt->length;
    if (length < sizeof(acpi_sdt_header_t) || length > ACPI_MAX_SDT_LEN)
        return 0;
    if (checksum(sdt, length) != 0)
        return 0;

    u32 entry_size = is_xsdt ? 8u : 4u;
    u32 entry_count = (length - sizeof(acpi_sdt_header_t)) / entry_size;
    const u8* entries = (const u8*)sdt + sizeof(acpi_sdt_header_t);
    fadt_t* fadt = 0;

    for (u32 i = 0; i < entry_count; i++) {
        const u8* entry_bytes = entries + i * entry_size;
        u64 raw;
        if (entry_size == 4) {
            raw = (u64)(*(const u32*)entry_bytes);
        } else {
            raw = *(const u64*)entry_bytes;
        }
        if (raw == 0 || raw > 0xFFFFFFFFULL)
            continue;

        u32 entry_addr = (u32)raw;
        const acpi_sdt_header_t* table =
            (const acpi_sdt_header_t*)(uintptr_t)entry_addr;
        if (table->length < sizeof(acpi_sdt_header_t) ||
            table->length > ACPI_MAX_SDT_LEN)
            continue;

        if (strncmp4(table->signature, "FACP") == 0 &&
            checksum(table, table->length) == 0) {
            fadt = (fadt_t*)table;
        }
        if (g_acpi_table_count < ACPI_MAX_TABLES)
            g_acpi_tables[g_acpi_table_count++] = entry_addr;
    }

    if (fadt) {
        if (is_xsdt)
            g_xsdt_addr = (u64)table_addr;
        return fadt;
    }
    return 0;
}

static fadt_t* find_fadt(rsdp_t* rsdp) {
    fadt_t* fadt = 0;

    g_xsdt_addr = 0;
    g_acpi_table_count = 0;

    if (rsdp->revision >= 2) {
        const rsdp20_t* r2 = (const rsdp20_t*)rsdp;
        if (r2->length >= sizeof(rsdp20_t) && r2->xsdt_addr != 0)
            fadt = scan_sdt(r2->xsdt_addr);
    }

    if (!fadt && rsdp->rsdt_addr != 0) {
        g_xsdt_addr = 0;
        g_acpi_table_count = 0;
        fadt = scan_sdt((u64)rsdp->rsdt_addr);
    }

    return fadt;
}

/* ============================================================================
 * Minimal AML _S5 parser: S5 SLP_TYP comes from DSDT, not FADT.
 * ============================================================================ */
static int aml_skip_pkglength(const u8 *p, u32 len, u32 *pos) {
    if (*pos >= len) return 0;
    u8 lead = p[(*pos)++];
    unsigned extra = (unsigned)(lead >> 6);
    if (*pos + extra > len) return 0;
    *pos += extra;
    return 1;
}

static int aml_read_int(const u8 *p, u32 len, u32 *pos, u32 *out) {
    if (*pos >= len) return 0;
    u8 op = p[(*pos)++];
    if (op == 0x00) { *out = 0; return 1; }
    if (op == 0x01) { *out = 1; return 1; }
    if (op == 0x0A) {
        if (*pos + 1 > len) return 0;
        *out = p[(*pos)++];
        return 1;
    }
    if (op == 0x0B) {
        if (*pos + 2 > len) return 0;
        *out = (u32)p[*pos] | ((u32)p[*pos + 1] << 8);
        *pos += 2;
        return 1;
    }
    if (op == 0x0C) {
        if (*pos + 4 > len) return 0;
        *out = (u32)p[*pos] | ((u32)p[*pos + 1] << 8) |
               ((u32)p[*pos + 2] << 16) | ((u32)p[*pos + 3] << 24);
        *pos += 4;
        return 1;
    }
    return 0;
}

static int parse_s5_table(u32 table_addr) {
    if (!table_addr) return 0;
    const acpi_sdt_header_t *hdr =
        (const acpi_sdt_header_t *)(uintptr_t)table_addr;
    if (memcmp(hdr->signature, "DSDT", 4) != 0 &&
        memcmp(hdr->signature, "SSDT", 4) != 0)
        return 0;
    u32 len = hdr->length;
    if (len < 40 || len > ACPI_MAX_SDT_LEN) return 0;
    const u8 *b = (const u8 *)(uintptr_t)table_addr;
    for (u32 i = sizeof(acpi_sdt_header_t); i + 7 < len; i++) {
        if (b[i] != 0x08 || b[i + 1] != '_' || b[i + 2] != 'S' ||
            b[i + 3] != '5' || b[i + 4] != '_')
            continue;
        u32 pos = i + 5;
        if (pos >= len || b[pos] != 0x12) continue;
        pos++;
        if (!aml_skip_pkglength(b, len, &pos)) continue;
        if (pos >= len) continue;
        pos++; /* NumElements */
        u32 val = 0;
        if (aml_read_int(b, len, &pos, &val)) {
            g_s5_slp_typ = (u8)(val & 7u);
            g_s5_slp_valid = 1;
            return 1;
        }
    }
    return 0;
}

static int parse_s5_from_tables(u32 dsdt_addr) {
    if (parse_s5_table(dsdt_addr))
        return 1;
    for (int i = 0; i < g_acpi_table_count; i++) {
        if (g_acpi_tables[i] == dsdt_addr)
            continue;
        if (parse_s5_table(g_acpi_tables[i]))
            return 1;
    }
    return 0;
}

/* ============================================================================
 * Power button / SCI handling
 * ============================================================================ */
int acpi_poll_power_button(void) {
    int pressed = 0;
    if (!g_acpi_available || g_pm1a_evt_blk == 0 || g_pm1_evt_len < 2)
        return 0;
    u16 sts = inw(g_pm1a_evt_blk);
    if (sts) {
        if (sts & ACPI_PM1_PWRBTN_STS)
            pressed = 1;
        outw(g_pm1a_evt_blk, sts); /* W1C: clear all pending PM1 status bits */
    }
    if (g_pm1b_evt_blk) {
        u16 stsb = inw(g_pm1b_evt_blk);
        if (stsb) {
            if (stsb & ACPI_PM1_PWRBTN_STS)
                pressed = 1;
            outw(g_pm1b_evt_blk, stsb);
        }
    }
    return pressed;
}

static void acpi_sci_handler(uint8_t irq) {
    int power = acpi_poll_power_button();
    pic_send_eoi(irq);
    if (power) {
        acpi_serial_line("DELTAOS_ACPI: power button -> poweroff");
        acpi_poweroff();
    }
}

/* Register/enable the ACPI SCI IRQ (usually IRQ9). Must be called after
 * pic_init(); timer_init() may run before or after. Idempotent. */
void acpi_install_irq(void) {
    if (g_irq_installed || !g_acpi_available || g_pm1a_evt_blk == 0)
        return;
    if (g_sci_int == 0 || g_sci_int >= IRQ_COUNT) {
        klog_print(KLOG_WARNING, "[acpi] invalid SCI IRQ %u\n",
                   (unsigned)g_sci_int);
        return;
    }
    if (irq_register_handler(g_sci_int, acpi_sci_handler) != 0)
        return;
    pic_set_irq_trigger(g_sci_int, 1);
    pic_enable_irq(g_sci_int);
    klog_print(KLOG_INFO, "[acpi] SCI installed on IRQ%u\n",
               (unsigned)g_sci_int);
    g_irq_installed = 1;
}

static int acpi_mode_enabled(void) {
    if (g_pm1a_cnt_blk == 0 || g_pm1a_cnt_len < 2)
        return 0;
    return (inw(g_pm1a_cnt_blk) & ACPI_SCI_EN) != 0;
}

static int acpi_set_mode(int enable) {
    if (g_pm1a_cnt_blk == 0 || g_pm1a_cnt_len < 2)
        return 0;
    if (enable ? acpi_mode_enabled() : !acpi_mode_enabled())
        return 1;

    if (g_fadt_smi_cmd == 0 || g_fadt_smi_cmd > 0xFFFFu ||
        (g_fadt_acpi_enable == 0 && g_fadt_acpi_disable == 0))
        return 0;

    u8 cmd = enable ? g_fadt_acpi_enable : g_fadt_acpi_disable;
    outb((u16)g_fadt_smi_cmd, cmd);

    for (u32 i = 0; i < 1000000u; i++) {
        if (enable ? acpi_mode_enabled() : !acpi_mode_enabled())
            return 1;
        if ((i & 0xFFu) == 0)
            __asm__ volatile("pause");
    }
    return 0;
}

/* ============================================================================
 * Public API
 * ============================================================================ */
int acpi_init(void) {
    g_acpi_available = 0;
    g_pm1a_cnt_blk = 0;
    g_pm1b_cnt_blk = 0;
    g_pm1a_cnt_len = 0;
    g_pm1a_evt_blk = 0;
    g_pm1b_evt_blk = 0;
    g_pm1_evt_len = 0;
    g_sci_int = 0;
    g_fadt_smi_cmd = 0;
    g_fadt_acpi_enable = 0;
    g_fadt_acpi_disable = 0;
    g_acpi_table_count = 0;
    g_xsdt_addr = 0;
    g_reset_reg_valid = 0;
    g_reset_value = 0;
    g_s5_slp_typ = 5;
    g_s5_slp_valid = 0;
    g_irq_installed = 0;
    g_ext_acpi_valid = 0;

    rsdp_t* rsdp = find_rsdp();
    if (!rsdp) {
        return 0;
    }

    fadt_t* fadt = find_fadt(rsdp);
    if (!fadt) {
        return 0;
    }

    /* Extract PM1a control/event blocks, SCI IRQ and optional reset reg. */
    g_pm1a_cnt_blk = (u16)fadt->pm1a_cnt_blk;
    g_pm1b_cnt_blk = (u16)fadt->pm1b_cnt_blk;
    g_pm1a_cnt_len = fadt->pm1_cnt_len;
    g_pm1a_evt_blk = (u16)fadt->pm1a_evt_blk;
    g_pm1b_evt_blk = (u16)fadt->pm1b_evt_blk;
    g_pm1_evt_len = fadt->pm1_evt_len;
    g_sci_int = (u8)fadt->sci_int;
    g_fadt_smi_cmd = fadt->smi_cmd;
    g_fadt_acpi_enable = fadt->acpi_enable;
    g_fadt_acpi_disable = fadt->acpi_disable;

    klog_print(KLOG_INFO,
               "[acpi] FADT: PM1a_EVT=0x%x PM1a_CNT=0x%x SCI=IRQ%u "
               "SMI=0x%x EN=0x%x\n",
               (unsigned)g_pm1a_evt_blk, (unsigned)g_pm1a_cnt_blk,
               (unsigned)g_sci_int, (unsigned)g_fadt_smi_cmd,
               (unsigned)g_fadt_acpi_enable);

    if (fadt->header.length >= 129) {
        g_reset_reg = fadt->reset_reg;
        g_reset_value = fadt->reset_value;
        if (g_reset_reg.address != 0 && g_reset_reg.address_space_id <= 1 &&
            (g_reset_reg.register_bit_width == 8 ||
             g_reset_reg.register_bit_width == 16 ||
             g_reset_reg.register_bit_width == 32))
            g_reset_reg_valid = 1;
    }
    if (parse_s5_from_tables(fadt->dsdt)) {
        klog_print(KLOG_INFO, "[acpi] S5 SLP_TYP=%u\n",
                   (unsigned)g_s5_slp_typ);
    }

    /* ACPI spec: PM1a_CNT_BLK should be at least 2 bytes (16-bit register) */
    if (g_pm1a_cnt_blk == 0 || g_pm1a_cnt_len < 2) {
        return 0;
    }

    /* Enter ACPI mode before unmasking SCI: OSPM writes FADT.ACPI_ENABLE
     * to FADT.SMI_CMD and waits for PM1a_CNT.SCI_EN. VirtualBox refuses to
     * deliver PWRBTN until SCI_EN is set. */
    if (acpi_set_mode(1)) {
        klog_print(KLOG_INFO, "[acpi] ACPI mode enabled (SCI_EN=1)\n");
    } else if (acpi_mode_enabled()) {
        klog_print(KLOG_INFO, "[acpi] ACPI mode already enabled (SCI_EN=1)\n");
    } else {
        klog_print(KLOG_WARNING,
                   "[acpi] failed to enable ACPI mode (SCI_EN=0)\n");
    }

    /* Enable the power-button event (PM1a_EN at PM1a_EVT + 2) and clear
     * stale status bits. Without PWRBTN_EN the chipset does not assert
     * SCI and QEMU/VirtualBox "send shutdown signal" is ignored. */
    if (g_pm1a_evt_blk != 0 && g_pm1_evt_len >= 4) {
        outw(g_pm1a_evt_blk, inw(g_pm1a_evt_blk)); /* clear stale PM1_STS */
        u16 en = inw((u16)(g_pm1a_evt_blk + 2));
        en |= ACPI_PM1_PWRBTN_EN;
        outw((u16)(g_pm1a_evt_blk + 2), en);
    }
    if (g_pm1b_evt_blk != 0 && g_pm1_evt_len >= 4) {
        outw(g_pm1b_evt_blk, inw(g_pm1b_evt_blk));
        u16 en = inw((u16)(g_pm1b_evt_blk + 2));
        en |= ACPI_PM1_PWRBTN_EN;
        outw((u16)(g_pm1b_evt_blk + 2), en);
    }

    g_acpi_available = 1;
    return 1;
}

static void acpi_write_pm1_cnt_types(int sleep_typa, int sleep_typb,
                                     int enable_sleep) {
    u16 mask = (u16)((ACPI_SLP_TYP_MASK << ACPI_SLP_TYP_SHIFT) |
                     ACPI_SLP_EN);
    u16 val = (u16)(inw(g_pm1a_cnt_blk) & ~mask);
    val |= (u16)(((u16)sleep_typa & ACPI_SLP_TYP_MASK) << ACPI_SLP_TYP_SHIFT);
    if (enable_sleep)
        val |= ACPI_SLP_EN;
    outw(g_pm1a_cnt_blk, val);

    if (g_pm1b_cnt_blk) {
        u16 valb = (u16)(inw(g_pm1b_cnt_blk) & ~mask);
        valb |= (u16)(((u16)sleep_typb & ACPI_SLP_TYP_MASK) <<
                      ACPI_SLP_TYP_SHIFT);
        if (enable_sleep)
            valb |= ACPI_SLP_EN;
        outw(g_pm1b_cnt_blk, valb);
    }
}

static void acpi_enter_sleep_types(int sleep_typa, int sleep_typb) {
    /* Linux/ACPI: program SLP_TYP without SLP_EN first, then assert SLP_EN. */
    acpi_write_pm1_cnt_types(sleep_typa, sleep_typb, 0);
    for (u32 i = 0; i < 10000u; i++)
        __asm__ volatile("pause");
    acpi_write_pm1_cnt_types(sleep_typa, sleep_typb, 1);
    for (u32 i = 0; i < 100000u; i++)
        __asm__ volatile("pause");
}

static void acpi_enter_sleep(int sleep_typ) {
    acpi_enter_sleep_types(sleep_typ, sleep_typ);
}

void acpi_poweroff(void) {
    if (!g_acpi_available && !g_ext_acpi_valid) return;

    if (g_ext_acpi_valid && g_ext_acpi.s5_valid) {
        acpi_enter_sleep_types((int)g_ext_acpi.s5_slp_typa,
                               (int)g_ext_acpi.s5_slp_typb);
        return;
    }
    if (g_s5_slp_valid) {
        acpi_enter_sleep(g_s5_slp_typ);
        return;
    }

    /* Fallback for firmware without a parseable DSDT/SSDT _S5: common types. */
    acpi_enter_sleep(5);
    /* Some chipsets expect SLP_TYP 0 for S5 (e.g. QEMU PIIX4). */
    acpi_enter_sleep(0);
}

void acpi_sleep(void) {
    if (!g_acpi_available && !g_ext_acpi_valid) return;

    if (g_ext_acpi_valid && g_ext_acpi.s3_valid) {
        acpi_enter_sleep_types((int)g_ext_acpi.s3_slp_typa,
                               (int)g_ext_acpi.s3_slp_typb);
        return;
    }

    /* SLP_TYP = 3 (S3 - suspend to RAM), SLP_EN = 1 */
    acpi_enter_sleep(3);
}

static void kbc_pulse_reset(void) {
    int i;
    for (i = 0; i < 200000; i++) {
        if ((inb(0x64) & 0x02) == 0)
            break;
    }
    outb(0x64, 0xFE);
    for (i = 0; i < 200000; i++)
        __asm__ volatile("pause");
}

static int acpi_write_reset_reg(u8 space, u8 width, u64 addr, u8 val) {
    if (space == 1) {
        if (addr > 0xFFFFu) return 0;
        if (width == 8)
            outb((u16)addr, val);
        else if (width == 16)
            outw((u16)addr, (u16)val);
        else if (width == 32)
            outl((u16)addr, (u32)val);
        else
            return 0;
        return 1;
    }
    if (space == 0 && addr < 0x100000000ull) {
        if (width == 8)
            *(volatile u8 *)(uintptr_t)addr = val;
        else if (width == 16)
            *(volatile u16 *)(uintptr_t)addr = (u16)val;
        else if (width == 32)
            *(volatile u32 *)(uintptr_t)addr = (u32)val;
        else
            return 0;
        return 1;
    }
    return 0;
}

void acpi_reboot(void) {
    /* 1. FADT ACPI reset register (RESET_REG / RESET_VALUE), if valid. */
    if (g_ext_acpi_valid && g_ext_acpi.reset_valid) {
        u64 addr = (u64)g_ext_acpi.reset_addr_lo |
                   ((u64)g_ext_acpi.reset_addr_hi << 32);
        (void)acpi_write_reset_reg((u8)g_ext_acpi.reset_space,
                                   (u8)g_ext_acpi.reset_width,
                                   addr, (u8)g_ext_acpi.reset_value);
    } else if (g_reset_reg_valid) {
        (void)acpi_write_reset_reg(g_reset_reg.address_space_id,
                                   g_reset_reg.register_bit_width,
                                   g_reset_reg.address, g_reset_value);
    }

    /* 2. Common chipset reset control port 0xCF9. */
    outb(0xCF9, 0x02);
    outb(0xCF9, 0x06);
    outb(0xCF9, 0x0E);

    /* 3. Keyboard controller pulse reset. */
    kbc_pulse_reset();
}

int acpi_available(void) {
    return g_acpi_available || g_ext_acpi_valid;
}

unsigned short acpi_pm1a_cnt_port(void) {
    return g_pm1a_cnt_blk;
}

rsdp_t* acpi_find_rsdp(void) {
    return find_rsdp();
}

u8 acpi_checksum(const void* data, u32 len) {
    return checksum(data, len);
}

/* ============================================================================
 * Extended API (modern x86/x86_64 hardware compatibility)
 * ============================================================================ */

u64 acpi_xsdt_addr(void) {
    return g_xsdt_addr;
}

void acpi_enable(void) {
    if (!g_acpi_available) return;
    (void)acpi_set_mode(1);
}

void acpi_disable(void) {
    if (!g_acpi_available) return;
    (void)acpi_set_mode(0);
}

int acpi_reset(void) {
    if (g_ext_acpi_valid && g_ext_acpi.reset_valid) {
        u64 addr = (u64)g_ext_acpi.reset_addr_lo |
                   ((u64)g_ext_acpi.reset_addr_hi << 32);
        return acpi_write_reset_reg((u8)g_ext_acpi.reset_space,
                                    (u8)g_ext_acpi.reset_width,
                                    addr, (u8)g_ext_acpi.reset_value);
    }
    if (!g_acpi_available || !g_reset_reg_valid) return 0;
    return acpi_write_reset_reg(g_reset_reg.address_space_id,
                                g_reset_reg.register_bit_width,
                                g_reset_reg.address, g_reset_value);
}

int acpi_external_claim(const struct sys_acpi_state *state) {
    if (!state || state->magic != SYS_ACPI_STATE_MAGIC || !state->available)
        return -1;
    if (state->pm1a_cnt_blk == 0 || state->pm1_cnt_len < 2)
        return -1;
    g_ext_acpi = *state;
    g_ext_acpi_valid = 1;
    g_acpi_available = 1;
    if (state->pm1a_evt_blk) g_pm1a_evt_blk = (u16)state->pm1a_evt_blk;
    if (state->pm1b_evt_blk) g_pm1b_evt_blk = (u16)state->pm1b_evt_blk;
    if (state->pm1a_cnt_blk) g_pm1a_cnt_blk = (u16)state->pm1a_cnt_blk;
    if (state->pm1b_cnt_blk) g_pm1b_cnt_blk = (u16)state->pm1b_cnt_blk;
    if (state->pm1_evt_len) g_pm1_evt_len = (u8)state->pm1_evt_len;
    if (state->pm1_cnt_len) g_pm1a_cnt_len = (u16)state->pm1_cnt_len;
    if (state->sci_int) g_sci_int = (u8)state->sci_int;
    if (state->smi_cmd) g_fadt_smi_cmd = state->smi_cmd;
    if (state->acpi_enable) g_fadt_acpi_enable = (u8)state->acpi_enable;
    if (state->acpi_disable) g_fadt_acpi_disable = (u8)state->acpi_disable;
    if (state->s5_valid) {
        g_s5_slp_typ = (u8)(state->s5_slp_typa & 7u);
        g_s5_slp_valid = 1;
    }
    if (state->reset_valid && state->reset_space <= 1 &&
        (state->reset_width == 8 || state->reset_width == 16 ||
         state->reset_width == 32)) {
        g_reset_reg.address_space_id = (u8)state->reset_space;
        g_reset_reg.register_bit_width = (u8)state->reset_width;
        g_reset_reg.address = (u64)state->reset_addr_lo |
                              ((u64)state->reset_addr_hi << 32);
        g_reset_value = (u8)state->reset_value;
        g_reset_reg_valid = 1;
    }
    acpi_install_irq();
    klog_print(KLOG_INFO,
               "[acpi] external driver claimed: tables=%u aml=%u "
               "objects=%u methods=%u S5=%u/%u\n",
               (unsigned)state->table_count, (unsigned)state->aml_valid,
               (unsigned)state->aml_objects, (unsigned)state->aml_methods,
               (unsigned)state->s5_slp_typa, (unsigned)state->s5_slp_typb);
    return 0;
}

int acpi_external_notify(unsigned event, uint32_t value0, uint32_t value1) {
    if (!g_ext_acpi_valid)
        return -1;
    klog_print(KLOG_INFO, "[acpi] event=%u data=0x%x,0x%x\n",
               event, value0, value1);
    return 0;
}
