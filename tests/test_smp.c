/* Host tests for SMP topology parsing (TODO 1.4.3). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/smp.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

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

    put32(buf + 4, off);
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
    CHECK(smp_online_count() == 2, "online CPU count");
    CHECK(smp_hw_count() == 0, "parser does not claim hardware start");
    CHECK(smp_apic_base() == 0xFED00000u, "LAPIC override applied");

    const smp_cpu_t *c0 = smp_cpu_at(0);
    const smp_cpu_t *c1 = smp_cpu_at(1);
    CHECK(c0 && c1, "cpu descriptors");
    CHECK(c0->cpu_id == 0 && c0->apic_id == 0 && c0->enabled &&
          c0->online && strcmp(c0->source, "madt") == 0,
          "cpu 0 descriptor");
    CHECK(c1->cpu_id == 1 && c1->apic_id == 1 && c1->enabled &&
          c1->online, "cpu 1 descriptor");
    CHECK(smp_cpu_at(2) == 0, "out-of-range cpu descriptor");
    return 0;
}

static int test_bsp_and_fallback(void)
{
    uint8_t madt[128];
    uint32_t len = build_madt(madt);

    smp_reset();
    smp_set_bsp_apic(0);
    CHECK(smp_cpu_count() == 1 && smp_hw_count() == 1 &&
          smp_online_count() == 1 && smp_bsp_apic_id() == 0,
          "BSP descriptor");
    CHECK(smp_cpu_at(0) && strcmp(smp_cpu_at(0)->source, "bsp") == 0 &&
          smp_cpu_at(0)->hw_started == 1, "BSP source/hw flag");
    CHECK(smp_parse_madt(madt, len) == 1, "MADT adds only non-BSP CPU");
    CHECK(smp_cpu_count() == 2, "BSP + one AP");
    CHECK(smp_hw_count() == 1, "only BSP hardware-started");
    CHECK(smp_cpu_at(0)->apic_id == 0 && smp_cpu_at(1)->apic_id == 1,
          "APIC ids after BSP dedup");

    smp_reset();
    CHECK(smp_parse_madt(madt, 40) == 0 && smp_madt_found() == 0,
          "truncated MADT rejected");
    madt[0] = 'X';
    CHECK(smp_parse_madt(madt, len) == 0 && smp_madt_found() == 0,
          "bad MADT signature rejected");
    return 0;
}

int main(void)
{
    if (test_madt_parse() != 0)
        return 1;
    if (test_bsp_and_fallback() != 0)
        return 1;
    printf("PASS: SMP topology parsing (MADT, BSP, disabled CPU, LAPIC override)\n");
    return 0;
}
