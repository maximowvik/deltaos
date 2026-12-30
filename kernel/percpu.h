#ifndef KERNEL_PERCPU_H
#define KERNEL_PERCPU_H

#include <stddef.h>
#include <stdint.h>

#include "smp.h"

/* kernel/percpu.h — per-CPU state, доступный через GS.base в ring0.
 *
 * В ring0 GS.base указывает на g_cpu_local[cpu]; при входе из ring3
 * выполняется swapgs (KERNEL_GS_BASE = 0 у пользователя). Смещения полей
 * продублированы в kernel/syscall_asm.S и kernel/idt_asm.S — менять
 * структуру можно только вместе с ними (см. проверки ниже). */
typedef struct cpu_local {
    uint32_t cpu_id;                 /* offset 0  — быстрый self-id через %gs:0 */
    uint32_t apic_id;                /* offset 4 */
    volatile uint64_t syscall_saved_user_rsp; /* offset 8 */
    volatile uint64_t syscall_kernel_rsp0;    /* offset 16 */
    volatile uint64_t redirect_esp;           /* offset 24 */
    volatile uint64_t redirect_cr3;           /* offset 32 */
    volatile void *redirect_space;            /* offset 40 */
    uint64_t kernel_stack_top;                /* offset 48 */
    volatile uint64_t switch_esp;             /* offset 56 */
    volatile uint64_t switch_cr3;             /* offset 64 */
    volatile void *switch_space;              /* offset 72 */
    volatile uint64_t irq_frame;              /* offset 80 */
    uint32_t online;                          /* offset 88 */
    uint32_t reserved;                        /* offset 92 */
} cpu_local_t;

#define PERCPU_OFF_CPU_ID            0u
#define PERCPU_OFF_APIC_ID           4u
#define PERCPU_OFF_SAVED_USER_RSP    8u
#define PERCPU_OFF_KERNEL_RSP0       16u
#define PERCPU_OFF_REDIRECT_ESP      24u
#define PERCPU_OFF_REDIRECT_CR3      32u
#define PERCPU_OFF_REDIRECT_SPACE    40u
#define PERCPU_OFF_KERNEL_STACK_TOP  48u
#define PERCPU_OFF_SWITCH_ESP        56u
#define PERCPU_OFF_SWITCH_CR3        64u
#define PERCPU_OFF_SWITCH_SPACE      72u
#define PERCPU_OFF_IRQ_FRAME         80u
#define PERCPU_OFF_ONLINE            88u

/* SYS-002: asm-входы syscall/idt используют жёстко заданные смещения;
 * компилятор должен остановить сборку при любом расхождении структуры. */
typedef char percpu_size_check[sizeof(cpu_local_t) == 96u ? 1 : -1];
typedef char percpu_off_cpu_id_check[
    (offsetof(cpu_local_t, cpu_id) == PERCPU_OFF_CPU_ID) ? 1 : -1];
typedef char percpu_off_apic_id_check[
    (offsetof(cpu_local_t, apic_id) == PERCPU_OFF_APIC_ID) ? 1 : -1];
typedef char percpu_off_saved_user_rsp_check[
    (offsetof(cpu_local_t, syscall_saved_user_rsp) ==
     PERCPU_OFF_SAVED_USER_RSP) ? 1 : -1];
typedef char percpu_off_kernel_rsp0_check[
    (offsetof(cpu_local_t, syscall_kernel_rsp0) ==
     PERCPU_OFF_KERNEL_RSP0) ? 1 : -1];
typedef char percpu_off_redirect_esp_check[
    (offsetof(cpu_local_t, redirect_esp) == PERCPU_OFF_REDIRECT_ESP) ? 1 : -1];
typedef char percpu_off_redirect_cr3_check[
    (offsetof(cpu_local_t, redirect_cr3) == PERCPU_OFF_REDIRECT_CR3) ? 1 : -1];
typedef char percpu_off_redirect_space_check[
    (offsetof(cpu_local_t, redirect_space) == PERCPU_OFF_REDIRECT_SPACE) ? 1 : -1];
typedef char percpu_off_kernel_stack_top_check[
    (offsetof(cpu_local_t, kernel_stack_top) ==
     PERCPU_OFF_KERNEL_STACK_TOP) ? 1 : -1];
typedef char percpu_off_switch_esp_check[
    (offsetof(cpu_local_t, switch_esp) == PERCPU_OFF_SWITCH_ESP) ? 1 : -1];
typedef char percpu_off_switch_cr3_check[
    (offsetof(cpu_local_t, switch_cr3) == PERCPU_OFF_SWITCH_CR3) ? 1 : -1];
typedef char percpu_off_switch_space_check[
    (offsetof(cpu_local_t, switch_space) == PERCPU_OFF_SWITCH_SPACE) ? 1 : -1];
typedef char percpu_off_irq_frame_check[
    (offsetof(cpu_local_t, irq_frame) == PERCPU_OFF_IRQ_FRAME) ? 1 : -1];
typedef char percpu_off_online_check[
    (offsetof(cpu_local_t, online) == PERCPU_OFF_ONLINE) ? 1 : -1];

extern cpu_local_t g_cpu_local[SMP_MAX_CPUS];

/* Инициализация GS.base для BSP (CPU0) и конкретного AP. */
void percpu_init_bsp(void);
void percpu_init_cpu(uint32_t cpu, uint32_t apic_id);

/* Быстрый id текущего CPU для C и lock-кода (до init возвращает 0). */
uint32_t delta_cpu_id(void);

#ifdef SMP_HOST_TEST
/* Host-тесты эмулируют исполнение на выбранном CPU. */
void percpu_host_set_cpu(uint32_t cpu);
#endif

static inline cpu_local_t *percpu_this(void)
{
    return &g_cpu_local[delta_cpu_id()];
}

static inline uint64_t percpu_kernel_rsp0(void)
{
    return percpu_this()->syscall_kernel_rsp0;
}

#endif /* KERNEL_PERCPU_H */
