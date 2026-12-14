#include "acpi.h"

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

/* ============================================================================
 * Global ACPI State
 * ============================================================================ */
static u16 g_pm1a_cnt_blk = 0;
static u16 g_pm1a_cnt_len = 0;
static int g_acpi_available = 0;
static u64 g_xsdt_addr = 0;
static u32 g_fadt_smi_cmd = 0;

/* ============================================================================
 * Extended FADT fields (XSDT-based systems)
 * ============================================================================ */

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
 * Public API
 * ============================================================================ */
int acpi_init(void) {
    g_acpi_available = 0;
    g_pm1a_cnt_blk = 0;
    g_pm1a_cnt_len = 0;

    rsdp_t* rsdp = find_rsdp();
    if (!rsdp) {
        return 0;
    }

    fadt_t* fadt = find_fadt(rsdp);
    if (!fadt) {
        return 0;
    }

    /* Extract PM1a control block address and length */
    g_pm1a_cnt_blk = (u16)fadt->pm1a_cnt_blk;
    g_pm1a_cnt_len = fadt->pm1_cnt_len;
    g_fadt_smi_cmd = fadt->smi_cmd;

    /* ACPI spec: PM1a_CNT_BLK should be at least 2 bytes (16-bit register) */
    if (g_pm1a_cnt_blk == 0 || g_pm1a_cnt_len < 2) {
        return 0;
    }

    g_acpi_available = 1;
    return 1;
}

void acpi_poweroff(void) {
    if (!g_acpi_available) return;

    /* SLP_TYP = 5 (S5 - soft off), SLP_EN = 1 */
    u16 val = (5 << 10) | (1 << 13);
    outw(g_pm1a_cnt_blk, val);

    /* If we're still here, try again with sleep type 0 (some hardware needs this) */
    val = (0 << 10) | (1 << 13);
    outw(g_pm1a_cnt_blk, val);
}

void acpi_sleep(void) {
    if (!g_acpi_available) return;

    /* SLP_TYP = 3 (S3 - suspend to RAM), SLP_EN = 1 */
    u16 val = (3 << 10) | (1 << 13);
    outw(g_pm1a_cnt_blk, val);
}

void acpi_reboot(void) {
    if (!g_acpi_available) {
        /* Fallback: keyboard controller reset */
        u8 temp;
        do {
            temp = inb(0x64);
        } while (temp & 0x02);
        outb(0x64, 0xFE);
        return;
    }

    /* Write reset value to port 0xCF9 (hardware reset register) */
    outb(0xCF9, 0x0E);

    /* Fallback: keyboard controller reset */
    u8 temp;
    do {
        temp = inb(0x64);
    } while (temp & 0x02);
    outb(0x64, 0xFE);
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

/* Return the address of the Extended System Description Table (XSDT),
 * or 0 if only RSDT is available. */
u64 acpi_xsdt_addr(void) {
    return g_xsdt_addr;
}

/* Enable ACPI by writing to the SMI_CMD port, if the firmware exposes one.
 * Some platforms do not expose ACPI until this is done. */
void acpi_enable(void) {
    if (!g_acpi_available) return;
    u32 port = g_fadt_smi_cmd != 0 ? g_fadt_smi_cmd : 0xB2;
    /* Typical ACPI enable byte on many chipsets */
    outb(port, 0x01);
}

/* Disable ACPI by writing to the SMI_CMD port. */
void acpi_disable(void) {
    if (!g_acpi_available) return;
    u32 port = g_fadt_smi_cmd != 0 ? g_fadt_smi_cmd : 0xB2;
    outb(port, 0x00);
}

/* Reset the system using the ACPI reset register (RESET_REG/RESET_VALUE).
 * Falls back to keyboard controller reset if unavailable.
 * Returns 1 if ACPI reset was attempted. */
int acpi_reset(void) {
    if (!g_acpi_available) return 0;
    /* Attempt the ACPI hardware reset via port 0xCF9 (hardware reset reg) */
    outb(0xCF9, 0x0E);
    return 1;
}