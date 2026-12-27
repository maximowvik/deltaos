/* Host test for kernel/gdt.c and kernel/tss.c (stage 1 ring model). */
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>

#include "gdt.h"
#include "tss.h"

static int checks;
static int fails;

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

int main(void)
{
    const uint64_t base = 0x0000000123456780ULL;
    const uint32_t limit = 0x67u;
    uint64_t lo, hi, decoded_base;
    uint32_t decoded_limit;

    check(sizeof(tss64_t) == 104, "TSS64 size 104");
    check(offsetof(tss64_t, rsp0) == 4, "TSS rsp0 offset");
    check(offsetof(tss64_t, rsp1) == 12, "TSS rsp1 offset");
    check(offsetof(tss64_t, rsp2) == 20, "TSS rsp2 offset");
    check(offsetof(tss64_t, ist) == 36, "TSS ist offset");
    check(offsetof(tss64_t, iomap_base) == 102, "TSS iomap offset");

    gdt_init();
    check(gdt_host_limit() == (uint16_t)(GDT_ENTRY_COUNT * 8u - 1u),
          "GDT limit covers all entries");
    check(gdt_host_entry(0) == 0, "GDT null descriptor");
    check(gdt_host_entry(1) == 0x00AF9A000000FFFFULL, "ring0 code descriptor");
    check(gdt_host_entry(2) == 0x00CF92000000FFFFULL, "ring0 data descriptor");
    check(gdt_host_entry(3) == 0x00AFBA000000FFFFULL, "ring1 code descriptor");
    check(gdt_host_entry(4) == 0x00CFB2000000FFFFULL, "ring1 data descriptor");
    check(gdt_host_entry(5) == 0x00AFDA000000FFFFULL, "ring2 code descriptor");
    check(gdt_host_entry(6) == 0x00CFD2000000FFFFULL, "ring2 data descriptor");
    check(gdt_host_entry(7) == 0x00CFF2000000FFFFULL, "ring3 data descriptor (SYSRET SS)");
    check(gdt_host_entry(8) == 0x00AFFA000000FFFFULL, "ring3 code descriptor (SYSRET CS)");
    check(GDT_SEL_RING3_DATA == 0x38u && GDT_SEL_RING3_CODE == 0x40u,
          "ring3 selectors match STAR/SYSRET order");
    check(GDT_SEL_USER_SS == (GDT_SEL_RING3_DATA | 3u) &&
          GDT_SEL_USER_CS == (GDT_SEL_RING3_CODE | 3u),
          "user CS/SS include RPL3");
    check((GDT_STAR_USER_BASE & 3u) == 3u &&
          GDT_STAR_USER_BASE + 8u == GDT_SEL_USER_SS &&
          GDT_STAR_USER_BASE + 16u == GDT_SEL_USER_CS &&
          GDT_STAR_KERNEL_BASE == GDT_SEL_RING0_CODE,
          "STAR bases match GDT layout");

    check(gdt_tss_selector(0) == 0x48u, "TSS selector CPU0");
    check(gdt_tss_selector(1) == 0x58u, "TSS selector CPU1");
    check(gdt_tss_selector(GDT_TSS_MAX) == 0, "TSS selector out of range");

    gdt_set_tss_descriptor(0, base, limit);
    lo = gdt_host_entry(GDT_TSSABLE_INDEX);
    hi = gdt_host_entry(GDT_TSSABLE_INDEX + 1u);
    decoded_limit = (uint32_t)(lo & 0xFFFFu) |
                    (uint32_t)(((lo >> 48) & 0x0Fu) << 16);
    decoded_base = (lo >> 16 & 0xFFFFFFULL) |
                   ((lo >> 56) & 0xFFULL) << 24 |
                   (hi & 0xFFFFFFFFULL) << 32;
    check(decoded_limit == limit, "TSS descriptor limit decode");
    check(decoded_base == base, "TSS descriptor base decode");
    check(((lo >> 40) & 0xFFu) == 0x89u, "TSS descriptor access byte");

    tss_init_cpu(0, 0x0000000000123450ULL);
    check(tss_at(0) != 0, "TSS CPU0 exists");
    check(tss_get_rsp0(0) == 0x0000000000123450ULL, "TSS rsp0 initial");
    check(tss_at(0)->iomap_base == 104u, "TSS iomap_base disables bitmap");
    check(tss_set_rsp0(0, 0x0000000000456780ULL) == 0, "TSS set rsp0");
    check(tss_get_rsp0(0) == 0x0000000000456780ULL, "TSS rsp0 updated");
    check(tss_set_rsp0(TSS_MAX_CPUS, 1) == -1, "TSS set rsp0 bad cpu");
    check(tss_at(TSS_MAX_CPUS) == 0, "TSS bad cpu");

    if (fails) {
        printf("GDT/TSS TEST: FAIL (%d/%d)\n", fails, checks);
        return 1;
    }
    printf("PASS: %d checks (GDT/TSS descriptors)\n", checks);
    return 0;
}
