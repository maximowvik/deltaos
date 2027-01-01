/* Host tests for SMP topology parsing (TODO 1.4.3). */

#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "kernel/smp.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static void fix_checksum(uint8_t *buf, uint32_t len, uint32_t off)
{
    uint8_t sum = 0;

    buf[off] = 0;
    for (uint32_t i = 0; i < len; i++)
        sum = (uint8_t)(sum + buf[i]);
    buf[off] = (uint8_t)(0u - sum);
}

static void fix_rsdp_checksums(uint8_t *buf, uint32_t len)
{
    uint8_t sum = 0;

    buf[8] = 0;
    for (uint32_t i = 0; i < 20u; i++)
        sum = (uint8_t)(sum + buf[i]);
    buf[8] = (uint8_t)(0u - sum);
    if (len >= 36u) {
        sum = 0;
        buf[32] = 0;
        for (uint32_t i = 0; i < len; i++)
            sum = (uint8_t)(sum + buf[i]);
        buf[32] = (uint8_t)(0u - sum);
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)(v & 0xFFFFFFFFu));
    put32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t build_madt(uint8_t *buf)
{
    uint32_t off = 44;

    memset(buf, 0, 128);
    memcpy(buf, "APIC", 4);
    buf[8] = 2; /* revision */
    put32(buf + 36, 0xFEE00000u); /* local APIC address */
    put32(buf + 40, 1u);          /* PCAT compatibility */

    /* Enabled CPU 0 (BSP). */
    buf[off + 0] = 0; buf[off + 1] = 8;
    buf[off + 2] = 0; buf[off + 3] = 0;
    put32(buf + off + 4, 1u);
    off += 8;

    /* Enabled CPU 1. */
    buf[off + 0] = 0; buf[off + 1] = 8;
    buf[off + 2] = 1; buf[off + 3] = 1;
    put32(buf + off + 4, 1u);
    off += 8;

    /* Disabled CPU 2: counted in present, not schedulable. */
    buf[off + 0] = 0; buf[off + 1] = 8;
    buf[off + 2] = 2; buf[off + 3] = 2;
    put32(buf + off + 4, 0u);
    off += 8;

    /* LAPIC address override (type 5). */
    buf[off + 0] = 5; buf[off + 1] = 12;
    put64(buf + off + 4, 0xFED00000ULL);
    off += 12;

    /* I/O APIC (type 1): id=0, address=0xFEC00000, gsi_base=0. */
    buf[off + 0] = 1; buf[off + 1] = 12;
    buf[off + 2] = 0; buf[off + 3] = 0;
    put32(buf + off + 4, 0xFEC00000u);
    put32(buf + off + 8, 0u);
    off += 12;

    /* ISA IRQ0 -> GSI2, bus default (edge, active high). */
    buf[off + 0] = 2; buf[off + 1] = 10;
    buf[off + 2] = 0; buf[off + 3] = 0;
    put32(buf + off + 4, 2u);
    buf[off + 8] = 0; buf[off + 9] = 0;
    off += 10;

    /* ACPI SCI IRQ9 -> GSI9, active low, level (flags 0x000A). */
    buf[off + 0] = 2; buf[off + 1] = 10;
    buf[off + 2] = 0; buf[off + 3] = 9;
    put32(buf + off + 4, 9u);
    buf[off + 8] = 0x0Au; buf[off + 9] = 0;
    off += 10;

    put32(buf + 4, off);
    fix_checksum(buf, off, 9);
    return off;
}

static int test_madt_parse(void)
{
    uint8_t madt[128];
    uint32_t len = build_madt(madt);

    smp_reset();
    CHECK(smp_cpu_count() == 0 && smp_present_count() == 0 &&
          smp_online_count() == 0 && smp_hw_count() == 0,
          "reset counters");
    CHECK(smp_parse_madt(madt, len) == 2, "two enabled CPUs added");
    CHECK(smp_madt_found() == 1, "MADT marked found");
    CHECK(smp_cpu_count() == 2, "schedulable CPU count");
    CHECK(smp_present_count() == 3, "present includes disabled CPU");
    CHECK(smp_online_count() == 0, "parser leaves CPUs offline before handshake");
    CHECK(smp_online_mask() == 0, "online mask empty before handshake");
    CHECK(smp_hw_count() == 0, "parser does not claim hardware start");
    CHECK(smp_apic_base() == 0xFED00000u, "LAPIC override applied");

    const smp_cpu_t *c0 = smp_cpu_at(0);
    const smp_cpu_t *c1 = smp_cpu_at(1);
    CHECK(c0 && c1, "cpu descriptors");
    CHECK(c0->cpu_id == 0 && c0->apic_id == 0 && c0->enabled &&
          !c0->online && !c0->hw_started && strcmp(c0->source, "madt") == 0,
          "cpu 0 descriptor");
    CHECK(c1->cpu_id == 1 && c1->apic_id == 1 && c1->enabled &&
          !c1->online && !c1->hw_started, "cpu 1 descriptor");
    CHECK(smp_cpu_at(2) == 0, "out-of-range cpu descriptor");

    CHECK(smp_ioapic_count() == 1, "one IOAPIC parsed");
    const smp_ioapic_t *io = smp_ioapic_at(0);
    CHECK(io && io->id == 0 && io->addr == 0xFEC00000u &&
          io->gsi_base == 0, "IOAPIC descriptor");
    CHECK(smp_iso_count() == 2, "two ISO entries parsed");
    uint16_t flags = 0;
    CHECK(smp_irq_gsi(0, &flags) == 2u && flags == 0u,
          "IRQ0 override to GSI2");
    CHECK(smp_irq_gsi(9, &flags) == 9u && flags == 0x000Au,
          "IRQ9 override flags active low level");
    CHECK(smp_irq_gsi(5, &flags) == 5u && flags == 0u,
          "unmapped IRQ identity mapping");
    return 0;
}

static int test_bsp_and_fallback(void)
{
    uint8_t madt[128];
    uint32_t len = build_madt(madt);

    smp_reset();
    smp_set_bsp_apic(0);
    CHECK(smp_cpu_count() == 1 && smp_hw_count() == 1 &&
          smp_online_count() == 1 && smp_online_mask() == 1 &&
          smp_bsp_apic_id() == 0,
          "BSP descriptor");
    CHECK(smp_cpu_at(0) && strcmp(smp_cpu_at(0)->source, "bsp") == 0 &&
          smp_cpu_at(0)->hw_started == 1, "BSP source/hw flag");
    CHECK(smp_parse_madt(madt, len) == 1, "MADT adds only non-BSP CPU");
    CHECK(smp_cpu_count() == 2, "BSP + one AP");
    CHECK(smp_hw_count() == 1, "only BSP hardware-started");
    CHECK(smp_online_count() == 1 && smp_online_mask() == 1,
          "MADT AP not online before handshake");
    CHECK(smp_cpu_at(0)->apic_id == 0 && smp_cpu_at(1)->apic_id == 1,
          "APIC ids after BSP dedup");
    smp_mark_cpu_started(1);
    CHECK(smp_online_count() == 2 && smp_hw_count() == 2 &&
          smp_online_mask() == 3, "handshake marks AP online");

    smp_reset();
    smp_set_bsp_apic(0);
    CHECK(smp_parse_madt(madt, len) == 1, "MADT adds AP before failure test");
    smp_mark_cpu_failed(1);
    smp_mark_cpu_started(1);
    CHECK(smp_online_count() == 1 && smp_hw_count() == 1 &&
          smp_online_mask() == 1, "failed AP excluded from online mask");
    CHECK(smp_cpu_at(1) && smp_cpu_at(1)->failed &&
          !smp_cpu_at(1)->online && !smp_cpu_at(1)->hw_started,
          "failed AP flagged");

    smp_reset();
    CHECK(smp_parse_madt(madt, 40) == 0 && smp_madt_found() == 0,
          "truncated MADT rejected");
    madt[0] = 'X';
    CHECK(smp_parse_madt(madt, len) == 0 && smp_madt_found() == 0,
          "bad MADT signature rejected");
    return 0;
}

static int test_madt_x2apic(void)
{
    uint8_t madt[128];
    uint32_t off = 44;

    memset(madt, 0, sizeof(madt));
    memcpy(madt, "APIC", 4);
    put32(madt + 36, 0xFEE00000u);
    /* Type 9 (Processor Local x2APIC), enabled, APIC ID 0x1234 (> 8-bit). */
    madt[off + 0] = 9;
    madt[off + 1] = 16;
    put32(madt + off + 4, 0x1234u);
    put32(madt + off + 8, 1u);
    put32(madt + off + 12, 0u);
    off += 16;
    put32(madt + 4, off);
    fix_checksum(madt, off, 9);

    smp_reset();
    CHECK(smp_parse_madt(madt, off) == 1, "x2APIC MADT entry added");
    CHECK(smp_cpu_count() == 1 && smp_present_count() == 1, "x2APIC count");
    CHECK(smp_cpu_at(0) && smp_cpu_at(0)->apic_id == 0x1234u &&
          smp_cpu_at(0)->enabled, "x2APIC 32-bit id parsed");
    return 0;
}

static void build_rsdp(uint8_t *buf, uint8_t rev,
                       uint32_t rsdt_addr, uint64_t xsdt_addr)
{
    memset(buf, 0, 36u);
    memcpy(buf, "RSD PTR ", 8);
    buf[15] = rev;
    put32(buf + 16, rsdt_addr);
    put32(buf + 20, 36u);
    put64(buf + 24, xsdt_addr);
    fix_rsdp_checksums(buf, rev >= 2 ? 36u : 20u);
}

static uint32_t build_sdt(uint8_t *buf, const char *sig,
                          const uint64_t *entries, uint32_t count, int xsdt)
{
    uint32_t esz = xsdt ? 8u : 4u;
    uint32_t len = 36u + count * esz;

    memset(buf, 0, len);
    memcpy(buf, sig, 4);
    buf[8] = 1; /* revision */
    put32(buf + 4, len);
    memcpy(buf + 16, "TEST", 4);
    for (uint32_t i = 0; i < count; i++) {
        if (xsdt)
            put64(buf + 36 + i * esz, entries[i]);
        else
            put32(buf + 36 + i * esz, (uint32_t)entries[i]);
    }
    fix_checksum(buf, len, 9);
    return len;
}

static int test_rsdp_validation(void)
{
    uint8_t madt[128], sdt[128], rsdp[4096];
    uint64_t entries[1];

    build_madt(madt);
    entries[0] = (uint64_t)(uintptr_t)madt;
    build_sdt(sdt, "XSDT", entries, 1, 1);

    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)sdt);
    CHECK(smp_rsdp_find_madt(rsdp) == (uint64_t)(uintptr_t)madt,
          "valid rev2 RSDP with XSDT accepted");

    rsdp[32] ^= 0x5A;
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "broken extended checksum rejected");

    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)sdt);
    rsdp[8] ^= 0x01;
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "broken first 20-byte checksum rejected");

    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)sdt);
    rsdp[0] = 'X';
    CHECK(smp_rsdp_find_madt(rsdp) == 0, "bad RSDP signature rejected");

    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)sdt);
    put32(rsdp + 20, 20u);
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "rev2 RSDP length below 36 rejected");

    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)sdt);
    put32(rsdp + 20, 8192u);
    fix_rsdp_checksums(rsdp, 36u);
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "rev2 RSDP length above limit rejected");

    CHECK(smp_rsdp_find_madt(0) == 0, "NULL RSDP rejected");

    /* RSDT addresses are 32-bit: keep tables below 4GiB in host tests. */
    uint8_t *low = mmap(0, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(low != MAP_FAILED, "map low memory for RSDT");
    CHECK((uintptr_t)low + 4096u <= 0x100000000ULL, "low mapping below 4GiB");
    {
        uint8_t *low_madt = low;
        uint8_t *low_sdt = low + 256;

        build_madt(low_madt);
        entries[0] = (uint64_t)(uintptr_t)low_madt;
        build_sdt(low_sdt, "RSDT", entries, 1, 0);
        build_rsdp(rsdp, 0, (uint32_t)(uintptr_t)low_sdt,
                   0xFFFFFFFFFFFFFFFFULL);
        CHECK(smp_rsdp_find_madt(rsdp) == (uint64_t)(uintptr_t)low_madt,
              "rev0 RSDP uses RSDT and ignores XSDT field");
    }
    munmap(low, 4096);
    return 0;
}

static int test_sdt_selection(void)
{
    uint8_t *low = mmap(0, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    uint8_t *madt_a, *madt_b, *bad_madt, *xsdt, *rsdt, *rsdp;
    uint64_t ent_a[1], ent_b[1], ent_bad[1];

    CHECK(low != MAP_FAILED, "map low memory for SDT selection");
    CHECK((uintptr_t)low + 4096u <= 0x100000000ULL, "low mapping below 4GiB");
    madt_a = low;
    madt_b = low + 128;
    bad_madt = low + 256;
    xsdt = low + 384;
    rsdt = low + 512;
    rsdp = low + 1024;

    build_madt(madt_a);
    build_madt(madt_b);
    build_madt(bad_madt);
    bad_madt[9] ^= 0x01; /* break MADT checksum */

    ent_a[0] = (uint64_t)(uintptr_t)madt_a;
    ent_b[0] = (uint64_t)(uintptr_t)madt_b;
    ent_bad[0] = (uint64_t)(uintptr_t)bad_madt;

    build_sdt(xsdt, "XSDT", ent_b, 1, 1);
    build_sdt(rsdt, "RSDT", ent_a, 1, 0);
    build_rsdp(rsdp, 2, (uint32_t)(uintptr_t)rsdt,
               (uint64_t)(uintptr_t)xsdt);
    CHECK(smp_rsdp_find_madt(rsdp) == (uint64_t)(uintptr_t)madt_b,
          "XSDT preferred over RSDT");

    build_sdt(xsdt, "XSDT", 0, 0, 1); /* valid, empty */
    build_rsdp(rsdp, 2, (uint32_t)(uintptr_t)rsdt,
               (uint64_t)(uintptr_t)xsdt);
    CHECK(smp_rsdp_find_madt(rsdp) == (uint64_t)(uintptr_t)madt_a,
          "empty XSDT falls back to RSDT");

    build_sdt(xsdt, "XSDT", ent_b, 1, 1);
    xsdt[9] ^= 0x01; /* break XSDT checksum */
    build_rsdp(rsdp, 2, (uint32_t)(uintptr_t)rsdt,
               (uint64_t)(uintptr_t)xsdt);
    CHECK(smp_rsdp_find_madt(rsdp) == (uint64_t)(uintptr_t)madt_a,
          "broken XSDT checksum falls back to RSDT");

    build_sdt(xsdt, "XSDT", ent_bad, 1, 1);
    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)xsdt);
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "MADT with bad checksum not selected");

    build_sdt(xsdt, "XSDT", ent_a, 1, 1);
    xsdt[9] ^= 0x01;
    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)xsdt);
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "SDT with bad checksum rejected");

    build_sdt(xsdt, "XSDT", ent_a, 1, 1);
    memcpy(xsdt, "ABCD", 4);
    fix_checksum(xsdt, 44, 9);
    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)xsdt);
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "non-RSDT/XSDT SDT signature rejected");

    build_sdt(xsdt, "XSDT", ent_a, 1, 1);
    put32(xsdt + 4, 20u);
    fix_checksum(xsdt, 20, 9);
    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)xsdt);
    CHECK(smp_rsdp_find_madt(rsdp) == 0,
          "SDT length below header size rejected");
    return 0;
}

static int test_madt_malformed_and_flags(void)
{
    uint8_t madt[128], bad[64], f[128];
    uint32_t len = build_madt(madt);

    smp_reset();
    madt[9] ^= 0x55;
    CHECK(smp_parse_madt(madt, len) == 0 && smp_madt_found() == 0,
          "MADT with bad checksum rejected");

    build_madt(madt);
    CHECK(smp_parse_madt(madt, len - 1) == 0 && smp_madt_found() == 0,
          "MADT declared length beyond buffer rejected");

    /* Entry with elen == 0. */
    memset(bad, 0, sizeof(bad));
    memcpy(bad, "APIC", 4);
    bad[8] = 2;
    put32(bad + 36, 0xFEE00000u);
    put32(bad + 4, 46u);
    bad[44] = 0;
    bad[45] = 0;
    fix_checksum(bad, 46, 9);
    smp_reset();
    CHECK(smp_parse_madt(bad, 46) == 0 && smp_madt_found() == 0,
          "zero-length MADT entry rejected");

    /* Entry overruns the declared MADT length. */
    memset(bad, 0, sizeof(bad));
    memcpy(bad, "APIC", 4);
    bad[8] = 2;
    put32(bad + 36, 0xFEE00000u);
    put32(bad + 4, 48u);
    bad[44] = 0;
    bad[45] = 8;
    fix_checksum(bad, 48, 9);
    smp_reset();
    CHECK(smp_parse_madt(bad, 48) == 0 && smp_madt_found() == 0,
          "overrunning MADT entry rejected");

    /* Flags: CPU0 enabled, CPU1 online-capable only, CPU2 enabled+capable. */
    {
        uint32_t off = 44;
        uint32_t flags[3] = { 1u, 2u, 3u };

        memset(f, 0, sizeof(f));
        memcpy(f, "APIC", 4);
        f[8] = 2;
        put32(f + 36, 0xFEE00000u);
        for (uint32_t i = 0; i < 3; i++) {
            f[off + 0] = 0;
            f[off + 1] = 8;
            f[off + 2] = (uint8_t)i;
            f[off + 3] = (uint8_t)i;
            put32(f + off + 4, flags[i]);
            off += 8;
        }
        put32(f + 4, off);
        fix_checksum(f, off, 9);
    }
    smp_reset();
    CHECK(smp_parse_madt(f, 68) == 2,
          "enabled and enabled+online-capable CPUs added");
    CHECK(smp_present_count() == 3,
          "online-capable-only CPU counted present");
    CHECK(smp_cpu_count() == 2,
          "online-capable-only CPU not schedulable");
    CHECK(smp_cpu_at(0) && smp_cpu_at(0)->apic_id == 0 &&
          smp_cpu_at(1) && smp_cpu_at(1)->apic_id == 2,
          "online-capable-only CPU skipped in descriptors");
    return 0;
}

static void *map_above_4gib(void)
{
    static const uint64_t hints[] = {
        0x200000000ULL, 0x400000000ULL, 0x800000000ULL,
        0x1000000000ULL, 0x2000000000ULL
    };
    void *p;
    unsigned i;

    /* Обычный mmap на x86_64 возвращает адрес в верхней части адресного
     * пространства (> 4 GiB). Под ASan фиксированные области выше 4 GiB
     * могут быть заняты, поэтому не требуем конкретный адрес. */
    p = mmap(0, 4096, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p != MAP_FAILED) {
        if ((uintptr_t)p > 0xFFFFFFFFULL)
            return p;
        munmap(p, 4096);
    }
    for (i = 0; i < sizeof(hints) / sizeof(hints[0]); i++) {
        p = mmap((void *)(uintptr_t)hints[i], 4096,
                 PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED) {
            if ((uintptr_t)p > 0xFFFFFFFFULL)
                return p;
            munmap(p, 4096);
        }
    }
    return MAP_FAILED;
}

static int test_xsdt_high_address(void)
{
    void *high = map_above_4gib();
    uint8_t *madt;
    uint8_t xsdt[128], rsdp[4096];
    uint64_t ent[1];
    uint64_t found;

    CHECK(high != MAP_FAILED, "map test page above 4GiB");

    madt = (uint8_t *)high;
    build_madt(madt);
    ent[0] = (uint64_t)(uintptr_t)madt;
    build_sdt(xsdt, "XSDT", ent, 1, 1);
    build_rsdp(rsdp, 2, 0, (uint64_t)(uintptr_t)xsdt);

    found = smp_rsdp_find_madt(rsdp);
    CHECK(found == (uint64_t)(uintptr_t)madt,
          "XSDT 64-bit MADT address above 4GiB found");
    smp_reset();
    CHECK(smp_parse_madt((const void *)(uintptr_t)found, 128u) == 2,
          "MADT parsed via 64-bit address");
    munmap(high, 4096);
    return 0;
}

int main(void)
{
    if (test_madt_parse() != 0)
        return 1;
    if (test_bsp_and_fallback() != 0)
        return 1;
    if (test_madt_x2apic() != 0)
        return 1;
    if (test_rsdp_validation() != 0)
        return 1;
    if (test_sdt_selection() != 0)
        return 1;
    if (test_madt_malformed_and_flags() != 0)
        return 1;
    if (test_xsdt_high_address() != 0)
        return 1;
    printf("PASS: SMP topology parsing (MADT, BSP, disabled CPU, x2APIC, "
           "LAPIC override, RSDP/XSDT/RSDT, malformed tables, flags)\n");
    return 0;
}
