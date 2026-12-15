#include "acpi.h"
#include "irq.h"
#include "pic.h"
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

static acpi_gas_t g_reset_reg;
static u8  g_reset_value = 0;
static int g_reset_reg_valid = 0;
static u8  g_s5_slp_typ = 5;
static int g_s5_slp_valid = 0;
static int g_irq_installed = 0;

#define ACPI_PM1_PWRBTN_STS 0x0100u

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
static rsdp_t* find_rsdp(void) {
    /* Search in EBDA (first 1KB of 0x0009FC00 - 0x0009FFFF) */
    u16 ebda_seg = 0;
    /* Читаем сегмент EBDA из области данных BIOS (0x040E) напрямую —
     * иначе GCC считает разыменование 0x40E выходом за границы массива. */
    __asm__ volatile("movw 0x40e, %%ax" : "=a"(ebda_seg));
    u32 ebda_base = ebda_seg << 4;

    for (u32 addr = ebda_base; addr < ebda_base + 1024; addr += 16) {
        rsdp_t* rsdp = (rsdp_t*)addr;
        if (memcmp(rsdp->signature, "RSD PTR ", 8) == 0 &&
            checksum(rsdp, sizeof(rsdp_t)) == 0 &&
            rsdp->rsdt_addr != 0) {
            return rsdp;
        }
    }

    /* Search in 0x000E0000 - 0x000FFFFF (BIOS ROM area) */
    for (u32 addr = 0xE0000; addr < 0x100000; addr += 16) {
        rsdp_t* rsdp = (rsdp_t*)addr;
        if (memcmp(rsdp->signature, "RSD PTR ", 8) == 0 &&
            checksum(rsdp, sizeof(rsdp_t)) == 0 &&
            rsdp->rsdt_addr != 0) {
            return rsdp;
        }
    }

    return 0;
}

/* ============================================================================
 * RSDT/XSDT Parsing
 * ============================================================================ */
static fadt_t* find_fadt(rsdp_t* rsdp) {
    u32 table_addr = rsdp->rsdt_addr;
    if (table_addr == 0) return 0;

    /* Identify the table type by signature (RSDT or XSDT) */
    if (memcmp((const void*)table_addr, "RSDT", 4) != 0 &&
        memcmp((const void*)table_addr, "XSDT", 4) != 0) {
        return 0;
    }

    /* Validate the table and determine entry size */
    u32 length;
    const u8* entries;
    u32 entry_size;
    u32 entry_count;

    if (memcmp((const void*)table_addr, "RSDT", 4) == 0) {
        /* RSDT: entries are 4-byte pointers */
        rsdt_t* sdt = (rsdt_t*)table_addr;
        length = sdt->header.length;
        entries = (const u8*)sdt->entries;
        entry_size = 4;
    } else {
        /* XSDT: entries are 8-byte pointers */
        xsdt_t* sdt = (xsdt_t*)table_addr;
        length = sdt->header.length;
        entries = (const u8*)sdt->entries;
        entry_size = 8;
    }

    if (checksum((const void*)table_addr, length) != 0) return 0;

    /* Record the XSDT address when the table is an XSDT */
    if (memcmp((const void*)table_addr, "XSDT", 4) == 0) {
        g_xsdt_addr = (u64)table_addr;
    }

    entry_count = (length - sizeof(acpi_sdt_header_t)) / entry_size;

    for (u32 i = 0; i < entry_count; i++) {
        const u8* entry_bytes = entries + i * entry_size;
        acpi_sdt_header_t* table;
        if (entry_size == 4) {
            u32 entry = *(const u32*)entry_bytes;
            table = (acpi_sdt_header_t*)(u32)entry;
        } else {
            u64 entry = *(const u64*)entry_bytes;
            table = (acpi_sdt_header_t*)(u32)entry;
        }
        if (strncmp4(table->signature, "FACP") == 0) {
            /* Validate FADT */
            if (checksum(table, table->length) == 0) {
                return (fadt_t*)table;
            }
        }
    }

    return 0;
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

static int parse_s5_from_dsdt(u32 dsdt_addr) {
    if (!dsdt_addr) return 0;
    const acpi_sdt_header_t *hdr = (const acpi_sdt_header_t *)(uintptr_t)dsdt_addr;
    if (memcmp(hdr->signature, "DSDT", 4) != 0) return 0;
    u32 len = hdr->length;
    if (len < 40 || len > 16u * 1024u * 1024u) return 0;
    const u8 *b = (const u8 *)(uintptr_t)dsdt_addr;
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
    if (g_sci_int == 0 || g_sci_int >= IRQ_COUNT)
        return;
    if (irq_register_handler(g_sci_int, acpi_sci_handler) != 0)
        return;
    pic_enable_irq(g_sci_int);
    g_irq_installed = 1;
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
    g_reset_reg_valid = 0;
    g_reset_value = 0;
    g_s5_slp_typ = 5;
    g_s5_slp_valid = 0;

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

    if (fadt->header.length >= 129) {
        g_reset_reg = fadt->reset_reg;
        g_reset_value = fadt->reset_value;
        if (g_reset_reg.address != 0 && g_reset_reg.address_space_id <= 1 &&
            (g_reset_reg.register_bit_width == 8 ||
             g_reset_reg.register_bit_width == 16 ||
             g_reset_reg.register_bit_width == 32))
            g_reset_reg_valid = 1;
    }
    (void)parse_s5_from_dsdt(fadt->dsdt);

    /* ACPI spec: PM1a_CNT_BLK should be at least 2 bytes (16-bit register) */
    if (g_pm1a_cnt_blk == 0 || g_pm1a_cnt_len < 2) {
        return 0;
    }

    /* Enable the power-button event (PM1a_EN at PM1a_EVT + 2) and clear
     * stale status bits. Without PWRBTN_EN the chipset does not assert
     * SCI and QEMU/VirtualBox "send shutdown signal" is ignored. */
    if (g_pm1a_evt_blk != 0 && g_pm1_evt_len >= 4) {
        outw(g_pm1a_evt_blk, inw(g_pm1a_evt_blk)); /* clear stale PM1_STS */
        u16 en = inw((u16)(g_pm1a_evt_blk + 2));
        en |= ACPI_PM1_PWRBTN_STS;
        outw((u16)(g_pm1a_evt_blk + 2), en);
    }
    if (g_pm1b_evt_blk != 0 && g_pm1_evt_len >= 4) {
        outw(g_pm1b_evt_blk, inw(g_pm1b_evt_blk));
        u16 en = inw((u16)(g_pm1b_evt_blk + 2));
        en |= ACPI_PM1_PWRBTN_STS;
        outw((u16)(g_pm1b_evt_blk + 2), en);
    }

    g_acpi_available = 1;
    return 1;
}

void acpi_poweroff(void) {
    if (!g_acpi_available) return;

    if (g_s5_slp_valid) {
        u16 val = (u16)(((u16)g_s5_slp_typ << 10) | (1u << 13));
        outw(g_pm1a_cnt_blk, val);
        if (g_pm1b_cnt_blk)
            outw(g_pm1b_cnt_blk, val);
        return;
    }

    /* Fallback for firmware without a parseable DSDT _S5: common types. */
    u16 val = (5 << 10) | (1 << 13);
    outw(g_pm1a_cnt_blk, val);
    if (g_pm1b_cnt_blk)
        outw(g_pm1b_cnt_blk, val);

    /* Some chipsets expect SLP_TYP 0 for S5 (e.g. QEMU PIIX4). */
    val = (0 << 10) | (1 << 13);
    outw(g_pm1a_cnt_blk, val);
    if (g_pm1b_cnt_blk)
        outw(g_pm1b_cnt_blk, val);
}

void acpi_sleep(void) {
    if (!g_acpi_available) return;

    /* SLP_TYP = 3 (S3 - suspend to RAM), SLP_EN = 1 */
    u16 val = (3 << 10) | (1 << 13);
    outw(g_pm1a_cnt_blk, val);
    if (g_pm1b_cnt_blk)
        outw(g_pm1b_cnt_blk, val);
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

void acpi_reboot(void) {
    /* 1. FADT ACPI reset register (RESET_REG / RESET_VALUE), if valid. */
    if (g_reset_reg_valid) {
        u64 addr = g_reset_reg.address;
        u8 val = g_reset_value;
        if (g_reset_reg.address_space_id == 1) {
            if (g_reset_reg.register_bit_width == 8)
                outb((u16)addr, val);
            else if (g_reset_reg.register_bit_width == 16)
                outw((u16)addr, (u16)val);
            else
                outl((u16)addr, (u32)val);
        } else if (addr < 0x100000000ull) {
            if (g_reset_reg.register_bit_width == 8)
                *(volatile u8 *)(uintptr_t)addr = val;
            else if (g_reset_reg.register_bit_width == 16)
                *(volatile u16 *)(uintptr_t)addr = (u16)val;
            else
                *(volatile u32 *)(uintptr_t)addr = (u32)val;
        }
    }

    /* 2. Common chipset reset control port 0xCF9. */
    outb(0xCF9, 0x02);
    outb(0xCF9, 0x06);
    outb(0xCF9, 0x0E);

    /* 3. Keyboard controller pulse reset. */
    kbc_pulse_reset();
}

int acpi_available(void) {
    return g_acpi_available;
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
    u32 port = g_fadt_smi_cmd != 0 ? g_fadt_smi_cmd : 0xB2;
    outb(port, 0x01);
}

void acpi_disable(void) {
    if (!g_acpi_available) return;
    u32 port = g_fadt_smi_cmd != 0 ? g_fadt_smi_cmd : 0xB2;
    outb(port, 0x00);
}

int acpi_reset(void) {
    if (!g_acpi_available || !g_reset_reg_valid) return 0;
    u64 addr = g_reset_reg.address;
    if (g_reset_reg.address_space_id == 1) {
        if (g_reset_reg.register_bit_width == 8)
            outb((u16)addr, g_reset_value);
        else if (g_reset_reg.register_bit_width == 16)
            outw((u16)addr, g_reset_value);
        else
            outl((u16)addr, g_reset_value);
    } else if (addr < 0x100000000ull) {
        if (g_reset_reg.register_bit_width == 8)
            *(volatile u8 *)(uintptr_t)addr = g_reset_value;
        else if (g_reset_reg.register_bit_width == 16)
            *(volatile u16 *)(uintptr_t)addr = g_reset_value;
        else
            *(volatile u32 *)(uintptr_t)addr = g_reset_value;
    } else {
        return 0;
    }
    return 1;
}
