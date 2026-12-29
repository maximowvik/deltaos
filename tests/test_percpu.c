/* Host test for per-CPU storage layout and initialization (SYS-002). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/percpu.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

int main(void)
{
    cpu_local_t *pc;

    memset(g_cpu_local, 0, sizeof(g_cpu_local));
    percpu_init_cpu(0, 7u);
    percpu_init_cpu(1, 9u);

    pc = &g_cpu_local[0];
    CHECK(pc->cpu_id == 0 && pc->apic_id == 7u && pc->online == 1u,
          "cpu0 init");
    pc = &g_cpu_local[1];
    CHECK(pc->cpu_id == 1 && pc->apic_id == 9u && pc->online == 1u,
          "cpu1 init");

    g_cpu_local[0].syscall_kernel_rsp0 = 0x11110000ULL;
    g_cpu_local[1].syscall_kernel_rsp0 = 0x22220000ULL;
    CHECK(g_cpu_local[0].syscall_kernel_rsp0 == 0x11110000ULL &&
          g_cpu_local[1].syscall_kernel_rsp0 == 0x22220000ULL,
          "per-CPU syscall kernel rsp0 isolation");

    g_cpu_local[0].redirect_esp = 0xAAAAULL;
    g_cpu_local[1].redirect_esp = 0xBBBBULL;
    CHECK(g_cpu_local[0].redirect_esp != g_cpu_local[1].redirect_esp,
          "per-CPU redirect fields are distinct");

    CHECK(PERCPU_OFF_CPU_ID == 0u &&
          PERCPU_OFF_APIC_ID == 4u &&
          PERCPU_OFF_SAVED_USER_RSP == 8u &&
          PERCPU_OFF_KERNEL_RSP0 == 16u &&
          PERCPU_OFF_REDIRECT_ESP == 24u &&
          PERCPU_OFF_REDIRECT_CR3 == 32u &&
          PERCPU_OFF_REDIRECT_SPACE == 40u &&
          PERCPU_OFF_SWITCH_ESP == 56u &&
          PERCPU_OFF_SWITCH_CR3 == 64u &&
          PERCPU_OFF_SWITCH_SPACE == 72u,
          "assembly offsets match structure");

    printf("PASS: per-CPU storage layout and initialization\n");
    return 0;
}
