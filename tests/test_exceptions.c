/* tests/test_exceptions.c — host-тест обработчиков исключений (1.3.2).
 *
 * Собирается (`make test-exceptions`) с НАСТОЯЩИМИ kernel/exceptions.c и
 * kernel/printk.c; подменяются только точки железа:
 *   - klog_putchar()       — собирает вывод в буфер (аналог debugcon);
 *   - exc_halt()           — сильная версия вместо слабого cli/hlt;
 *   - vmem_current_space()/vm_handle_page_fault() — фейковый CoW-доступ.
 *
 * Проверяет: имена векторов; декодирование кодов #PF и #GP-семейства;
 * границы стека/guard/canary; exc_dispatch для CoW-#PF (возврат),
 * фатальных #PF (not-present, guard page), #DE, #GP, #SS, ESP вне стека
 * и NULL-кадра.
 */

#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "kernel/exceptions.h"
#include "kernel/printk.h"
#include "kernel/vmem.h"

static char capture[8192];
static size_t capture_len;
static int halt_called;
static int cow_ok;
static int cow_calls;
static vm_space_t fake_space;

void klog_putchar(char c)
{
    if (capture_len < sizeof(capture) - 1) {
        capture[capture_len++] = c;
        capture[capture_len] = '\0';
    }
}

void exc_halt(void)
{
    halt_called = 1;
}

vm_space_t *vmem_current_space(void)
{
    return &fake_space;
}

bool vm_handle_page_fault(vm_space_t *space, uintptr_t addr, uint32_t err_code)
{
    (void)space;
    (void)addr;
    (void)err_code;
    cow_calls++;
    return cow_ok != 0;
}

/* Фейковый стек (< 4 GiB через MAP_32BIT): [guard 4 KiB][stack 64 KiB]. */
static uint8_t *stack_map;
static uint32_t stack_low;
static uint32_t stack_high;
static uint32_t guard_low;
static uint32_t guard_high;

static void setup_stack(void)
{
    uintptr_t base;

    if (stack_map)
        return;
    stack_map = (uint8_t *)mmap(NULL, 4096 + 65536, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(stack_map != MAP_FAILED);
    base = (uintptr_t)stack_map;
    guard_low = (uint32_t)base;
    guard_high = guard_low + 4096u;
    stack_low = guard_high;
    stack_high = stack_low + 65536u;
}

static void reset_all(void)
{
    capture_len = 0;
    capture[0] = '\0';
    halt_called = 0;
    cow_ok = 0;
    cow_calls = 0;
    memset(&fake_space, 0, sizeof(fake_space));
    fake_space.ready = true;
    klog_init();
    exc_init();
    exc_set_stack_bounds(stack_low, stack_high, guard_low, guard_high);
}

static void make_frame(uint64_t frame[23], uint64_t esp)
{
    memset(frame, 0, 23 * sizeof(uint64_t));
    frame[0] = 0x11111111ULL; /* rdi */
    frame[1] = 0x22222222ULL; /* rsi */
    frame[2] = stack_high - 256u; /* rbp */
    frame[3] = esp;           /* rsp slot */
    frame[4] = 0x44444444ULL; /* rbx */
    frame[5] = 0x55555555ULL; /* rdx */
    frame[6] = 0x66666666ULL; /* rcx */
    frame[7] = 0x77777777ULL; /* rax */
    frame[18] = 0x1234ULL;    /* rip */
    frame[19] = 0x08ULL;      /* cs */
    frame[20] = 0x202ULL;     /* rflags */
    frame[21] = esp;          /* rsp */
    frame[22] = 0x10ULL;      /* ss */
}

static void test_names_and_decode(void)
{
    exc_pf_info_t pf;
    exc_segment_error_t seg;
    uint32_t v;

    assert(strcmp(exception_name(0), "divide-error") == 0);
    assert(strcmp(exception_name(2), "non-maskable-interrupt") == 0);
    assert(strcmp(exception_name(8), "double-fault") == 0);
    assert(strcmp(exception_name(12), "stack-segment-fault") == 0);
    assert(strcmp(exception_name(13), "general-protection") == 0);
    assert(strcmp(exception_name(14), "page-fault") == 0);
    assert(strcmp(exception_name(32), "unknown") == 0);
    for (v = 0; v < 32u; v++)
        assert(exception_name(v) != NULL);

    exc_decode_page_fault(0x0u, &pf);
    assert(!pf.present && !pf.write && !pf.user && !pf.reserved &&
           !pf.instruction_fetch);
    exc_decode_page_fault(0x7u, &pf); /* present|write|user */
    assert(pf.present && pf.write && pf.user && !pf.reserved);
    exc_decode_page_fault(0x15u, &pf); /* present|user|instr-fetch */
    assert(pf.present && pf.user && pf.instruction_fetch && !pf.write);
    exc_decode_page_fault(0x8u, &pf); /* reserved */
    assert(pf.reserved && !pf.present);
    exc_decode_page_fault(0x3u, NULL); /* NULL-выход не падает */

    exc_decode_segment_error(0xFFFFu, &seg);
    assert(seg.selector == 0xFFFFu && seg.index == 0x1FFFu && seg.ti &&
           seg.idt && seg.external);
    exc_decode_segment_error(0x28u, &seg); /* селектор 0x28: индекс 5, GDT */
    assert(seg.selector == 0x28u && seg.index == 5u && !seg.ti && !seg.idt &&
           !seg.external);
    exc_decode_segment_error(0x2Bu, &seg); /* EXT|IDT, индекс 5 */
    assert(seg.index == 5u && seg.idt && seg.external && !seg.ti);

    puts("names/decode: OK");
}

static void test_stack_bounds(void)
{
    reset_all();

    assert(exc_stack_canary_intact());
    assert(!exc_stack_pointer_overflowed(stack_low));
    assert(!exc_stack_pointer_overflowed(stack_high - 1u));
    assert(exc_stack_pointer_overflowed(stack_low - 1u));
    assert(exc_stack_pointer_overflowed(stack_high));
    assert(exc_stack_pointer_critical(stack_low + EXC_STACK_CRITICAL_MARGIN - 1u));
    assert(!exc_stack_pointer_critical(stack_low + EXC_STACK_CRITICAL_MARGIN));
    assert(exc_is_stack_overflow_pf(guard_low));
    assert(exc_is_stack_overflow_pf(guard_high - 1u));
    assert(!exc_is_stack_overflow_pf(guard_high));
    assert(!exc_is_stack_overflow_pf(stack_high));
    assert(exc_stack_guard_address() == guard_low);
    assert(!exc_guard_page_active()); /* на хосте guard не снимается */

    /* Порча canary обнаруживается; перестановка границ её чинит. */
    *(volatile uint32_t *)(uintptr_t)stack_low = 0xBADu;
    assert(!exc_stack_canary_intact());
    exc_set_stack_bounds(stack_low, stack_high, guard_low, guard_high);
    assert(exc_stack_canary_intact());

    puts("stack bounds/canary: OK");
}

static void test_cow_page_fault_resumed(void)
{
    uint64_t frame[23];
    exc_stats_t st;
    exc_result_t r;

    reset_all();
    cow_ok = 1;
    make_frame(frame, stack_high - 512u);
    frame[8] = 14;
    frame[9] = 0x3u; /* present|write */

    r = exc_dispatch(14, 0x3u, frame, 0x70000000u);
    assert(r == EXC_RESUMED);
    assert(!halt_called);
    assert(cow_calls == 1);
    exc_get_stats(&st);
    assert(st.total == 1u && st.cow_resolved == 1u && st.fatal == 0u);
    assert(st.per_vector[14] == 1u && st.last_cr2 == 0x70000000u);
    assert(st.last_eip == 0x1234u);

    puts("cow page fault resumed: OK");
}

static void test_fatal_page_fault(void)
{
    uint64_t frame[23];
    exc_stats_t st;

    reset_all();
    make_frame(frame, stack_high - 512u);

    assert(exc_dispatch(14, 0x0u, frame, 0xDEAD0000u) == EXC_FATAL);
    assert(halt_called);
    assert(strstr(capture, "page-fault") != NULL);
    assert(strstr(capture, "reason=not-present") != NULL);
    assert(strstr(capture, "rip=0x1234") != NULL);
    exc_get_stats(&st);
    assert(st.fatal == 1u && st.cow_resolved == 0u && st.stack_faults == 0u);

    puts("fatal page fault: OK");
}

static void test_stack_guard_page_fault(void)
{
    uint64_t frame[23];
    exc_stats_t st;

    reset_all();
    cow_ok = 1; /* даже готовый CoW не спасает guard-страницу */
    make_frame(frame, stack_high - 512u);

    assert(exc_dispatch(14, 0x0u, frame, guard_low + 16u) == EXC_FATAL);
    assert(halt_called);
    assert(strstr(capture, "stack-overflow") != NULL);
    assert(strstr(capture, "guard page") != NULL);
    exc_get_stats(&st);
    assert(st.stack_faults >= 1u && st.cow_resolved == 0u);

    puts("stack guard page fault: OK");
}

static void test_divide_and_gp(void)
{
    uint64_t frame[23];
    exc_stats_t st;

    reset_all();
    make_frame(frame, stack_high - 512u);
    assert(exc_dispatch(0, 0, frame, 0) == EXC_FATAL);
    assert(halt_called);
    assert(strstr(capture, "divide-error") != NULL);
    exc_get_stats(&st);
    assert(st.per_vector[0] == 1u && st.fatal == 1u);

    reset_all();
    make_frame(frame, stack_high - 512u);
    assert(exc_dispatch(13, 0xFFFFu, frame, 0) == EXC_FATAL);
    assert(strstr(capture, "general-protection") != NULL);
    assert(strstr(capture, "selector=0xffff") != NULL);
    assert(strstr(capture, "index=8191") != NULL);
    exc_get_stats(&st);
    assert(st.per_vector[13] == 1u);

    puts("divide-error/general-protection: OK");
}

static void test_stack_segment_and_esp(void)
{
    uint64_t frame[23];
    exc_stats_t st;

    reset_all();
    make_frame(frame, stack_high - 512u);
    assert(exc_dispatch(12, 0x28u, frame, 0) == EXC_FATAL);
    assert(strstr(capture, "stack-segment-fault") != NULL);
    assert(strstr(capture, "stack-overflow") != NULL);
    exc_get_stats(&st);
    assert(st.stack_faults >= 1u);

    /* ESP вне стека в кадре любого исключения — тоже stack-overflow. */
    reset_all();
    make_frame(frame, stack_low - 16u);
    assert(exc_dispatch(6, 0, frame, 0) == EXC_FATAL);
    assert(strstr(capture, "stack-overflow: esp=") != NULL);
    exc_get_stats(&st);
    assert(st.stack_faults >= 1u);

    /* Порванный canary: следующий диспатч это замечает. */
    reset_all();
    *(volatile uint32_t *)(uintptr_t)stack_low = 0xBADu;
    make_frame(frame, stack_high - 512u);
    assert(exc_dispatch(3, 0, frame, 0) == EXC_FATAL);
    assert(strstr(capture, "canary") != NULL);

    puts("stack-segment/esp/canary dispatch: OK");
}

static void test_null_frame(void)
{
    reset_all();

    assert(exc_dispatch(13, 0x28u, NULL, 0) == EXC_FATAL);
    assert(halt_called);
    assert(strstr(capture, "rip=0x0") != NULL);
    assert(strstr(capture, "selector=0x28") != NULL);

    puts("null frame: OK");
}

static void test_nmi_and_double_fault(void)
{
    uint64_t frame[23];
    exc_stats_t st;

    reset_all();
    make_frame(frame, stack_high - 512u);
    assert(exc_dispatch(2, 0, frame, 0) == EXC_FATAL);
    assert(halt_called);
    assert(strstr(capture, "NMI vector=2") != NULL);
    assert(strstr(capture, "non-maskable-interrupt") != NULL);
    exc_get_stats(&st);
    assert(st.per_vector[2] == 1u && st.fatal == 1u);

    /* NMI из ring3 тоже фатален, а не завершает процесс как user-fault. */
    reset_all();
    make_frame(frame, stack_high - 512u);
    frame[19] = 0x23ULL; /* CS RPL=3 */
    assert(exc_dispatch(2, 0, frame, 0) == EXC_FATAL);
    assert(halt_called);
    assert(strstr(capture, "NMI vector=2") != NULL);
    assert(strstr(capture, "user-fault") == NULL);

    /* #DF на IST-стеке: RSP вне task-стека не должен давать stack-overflow. */
    reset_all();
    make_frame(frame, 0xFFFF800000480000ULL);
    assert(exc_dispatch(8, 0, frame, 0) == EXC_FATAL);
    assert(halt_called);
    assert(strstr(capture, "double-fault") != NULL);
    assert(strstr(capture, "stack-overflow: esp=") == NULL);
    exc_get_stats(&st);
    assert(st.per_vector[8] == 1u && st.fatal == 1u &&
           st.stack_faults == 0u);

    puts("NMI/double-fault paths: OK");
}

int main(void)
{
    setup_stack();
    test_names_and_decode();
    test_stack_bounds();
    test_cow_page_fault_resumed();
    test_fatal_page_fault();
    test_stack_guard_page_fault();
    test_divide_and_gp();
    test_stack_segment_and_esp();
    test_null_frame();
    test_nmi_and_double_fault();
    puts("Exceptions tests passed (1.3.2)");
    return 0;
}
