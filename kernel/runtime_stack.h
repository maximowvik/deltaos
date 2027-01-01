/* kernel/runtime_stack.h — runtime-стек boot/idle-нити (task 0 планировщика).
 *
 * Bootstrap-стек (из kernel.ld, .bss) используется на раннем пути main()
 * до включения paging/кучи: entry.asm не может запустить main() без стека.
 * После включения paging/кучи boot/idle-нить переключается на runtime-стек,
 * выделенный alloc_pages() + map_memory() в выделенном VA-окне (как
 * kstack): физический пул страниц маппятся в отдельное 4-МиБ окно в верхней
 * половине адресного пространства, guard-страница ниже стека остаётся
 * unmapped. Переход выполняется asm-trampoline'ом (mov rsp, top; jmp
 * run_main): стек меняется прямо в регистре rsp, после чего выполнение
 * продолжается на runtime-стеке. Если аллокация или переключение не
 * удались, вызывающий остаётся на bootstrap-стеке (legacy-путь).
 *
 * Файлы: runtime_stack.c (аллокация и состояния) + runtime_stack_asm.S
 * (asm-trampoline rt_stack_switch). */

#ifndef KERNEL_RUNTIME_STACK_H
#define KERNEL_RUNTIME_STACK_H

#include <stdint.h>
#include <stdbool.h>

/* Отдельное 1-МиБ VA-окно для runtime-стека (сразу после 8-МиБ
 * kstack-окна, не пересекается с identity-картой и другими VA-окнами). */
#define RT_STACK_VA_BASE    0xFFFF800000800000ULL
#define RT_STACK_WINDOW     0x00100000ULL  /* 1-МиБ окно */
#define RT_STACK_GUARD_PAGES 1u
/* 128 КиБ = 32 страницы. Guard-страница ниже стека остаётся unmapped. */
#define RT_STACK_PAGES      32u
#define RT_STACK_SIZE       (RT_STACK_PAGES * 4096u)

/* Выделить runtime-стек (после vmem/кучи). 0 — успех, -1 — ошибка
 * (fallback на bootstrap-стек). Идемпотентна: повторный вызов не
 * выделяет вторично. */
int rt_stack_init(void);

/* Флаг успешного завершения rt_stack_init(). */
bool rt_stack_ready(void);

/* Верх runtime-стека (16-выровнен), 0 — если не готов. */
uint64_t rt_stack_top(void);

/* Размер runtime-стека в байтах, 0 — если не готов. */
uint64_t rt_stack_size(void);

/* asm-trampoline: переключает стек на new_top и tail-calls cont(arg)
 * через jmp (продолжение загрузки не возвращается в main).
 * RDI = new stack top, RSI = continuation fn, RDX = arg. */
void rt_stack_switch(uint64_t new_top, void (*cont)(void *), void *arg);

#endif /* KERNEL_RUNTIME_STACK_H */
