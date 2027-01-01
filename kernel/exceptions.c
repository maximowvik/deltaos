/* kernel/exceptions.c — обработка CPU-исключений (TODO 1.3.2).
 *
 * Переносимое ядро (без asm): классификация PF/GP по кодам ошибок,
 * проверка границ стека и canary, статистика, дамп регистров в klog,
 * точка входа exc_dispatch() для idt.c. Собирается на хосте в
 * tests/test_exceptions.c (подменяются exc_halt и vmem-доступ к CoW).
 *
 * Железная ветка (`__i386__`): границы стека из линкерных символов,
 * снятие guard-страницы под стеком с карты и периодическая проверка
 * стека из timer tick. Кадр из idt_common_stub: regs[0..7] — pushal
 * (EDI,ESI,EBP,ESP,EBX,EDX,ECX,EAX), regs[8]=vector, regs[9]=errcode,
 * regs[10]=eip, regs[11]=cs, regs[12]=eflags. */

#include "exceptions.h"
#include "runtime_stack.h"
#include "printk.h"
#include "vmem.h"

#if defined(__x86_64__) && !defined(EXC_HOST_TEST)
#include "percpu.h"
#endif

#if defined(__x86_64__) && !defined(EXC_HOST_TEST)
extern void bsod_fatal(uint32_t code, const char *detail,
                       const uint64_t *frame, uint64_t cr2)
    __attribute__((weak));
#endif

#define EXC_STACK_CANARY 0x5A3CC0DEu
#define EXC_PAGE_SIZE    4096u

static exc_stats_t g_stats;

/* Границы текущего kernel-стека, guard-область и признак проверки —
 * per-CPU: на AP планировщик переключает задачи и обновляет границы
 * только своего CPU, не ломая проверку стека на BSP. */
#define EXC_MAX_CPUS 8u
typedef struct __attribute__((packed)) exc_cpu_stack {
    uint64_t stack_low;
    uint64_t stack_high;
    uint64_t guard_low;
    uint64_t guard_high;
    uint8_t flags; /* bit0 guard_active, bit1 check_enabled */
} exc_cpu_stack_t;

static exc_cpu_stack_t g_exc_stacks[EXC_MAX_CPUS];

static unsigned exc_current_cpu(void)
{
#if defined(__x86_64__) && !defined(EXC_HOST_TEST)
    uint32_t cpu = delta_cpu_id();
    return cpu < EXC_MAX_CPUS ? (unsigned)cpu : 0u;
#else
    return 0u;
#endif
}

static bool exc_uses_ist(uint32_t vector)
{
    return vector == EXC_VEC_NMI || vector == EXC_VEC_DOUBLE_FAULT ||
           vector == EXC_VEC_MACHINE_CHECK;
}

#define g_stack_low    (g_exc_stacks[exc_current_cpu()].stack_low)
#define g_stack_high   (g_exc_stacks[exc_current_cpu()].stack_high)
#define g_guard_low    (g_exc_stacks[exc_current_cpu()].guard_low)
#define g_guard_high   (g_exc_stacks[exc_current_cpu()].guard_high)
#define g_stack_flags  (g_exc_stacks[exc_current_cpu()].flags)

#if defined(__x86_64__) && !defined(EXC_HOST_TEST)
/* В ядре остановка не возвращается: cli + бесконечный hlt. */
__attribute__((weak)) void exc_halt(void)
{
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
#else
/* Хост: слабая версия ничего не делает; тест переопределит сильной. */
__attribute__((weak)) void exc_halt(void)
{
}
#endif

void exc_init(void)
{
    uint32_t i;

    for (i = 0; i < EXC_VECTOR_COUNT; i++)
        g_stats.per_vector[i] = 0;
    g_stats.total = 0;
    g_stats.fatal = 0;
    g_stats.cow_resolved = 0;
    g_stats.stack_faults = 0;
    g_stats.last_vector = 0;
    g_stats.last_err = 0;
    g_stats.last_cr2 = 0;
    g_stats.last_eip = 0;
    for (unsigned cpu = 0; cpu < EXC_MAX_CPUS; cpu++) {
        g_exc_stacks[cpu].flags = 2u; /* check_enabled=true, guard=false */
    }
}

void exc_set_stack_check_enabled(int enabled)
{
    if (enabled)
        g_stack_flags |= 2u;
    else
        g_stack_flags &= (uint8_t)~2u;
}

static void exc_write_stack_bounds(uint64_t low, uint64_t high,
                                   uint64_t guard_low, uint64_t guard_high)
{
    g_stack_low = low;
    g_stack_high = high;
    g_guard_low = guard_low;
    g_guard_high = guard_high;
    if (low != 0) {
        volatile uint32_t *canary = (volatile uint32_t *)(uintptr_t)low;
        *canary = EXC_STACK_CANARY;
    }
}

void exc_set_stack_bounds(uint64_t low, uint64_t high,
                          uint64_t guard_low, uint64_t guard_high)
{
    exc_write_stack_bounds(low, high, guard_low, guard_high);
    g_stack_flags &= (uint8_t)~1u;
}

void exc_set_task_stack_bounds(uint64_t low, uint64_t high,
                               uint64_t guard_low, uint64_t guard_high)
{
    exc_write_stack_bounds(low, high, guard_low, guard_high);
}

const char *exception_name(uint32_t vector)
{
    switch (vector) {
    case 0:  return "divide-error";
    case 1:  return "debug";
    case 2:  return "non-maskable-interrupt";
    case 3:  return "breakpoint";
    case 4:  return "overflow";
    case 5:  return "bound-range-exceeded";
    case 6:  return "invalid-opcode";
    case 7:  return "device-not-available";
    case 8:  return "double-fault";
    case 9:  return "coprocessor-segment-overrun";
    case 10: return "invalid-tss";
    case 11: return "segment-not-present";
    case 12: return "stack-segment-fault";
    case 13: return "general-protection";
    case 14: return "page-fault";
    case 15: return "reserved";
    case 16: return "x87-floating-point-error";
    case 17: return "alignment-check";
    case 18: return "machine-check";
    case 19: return "simd-floating-point-exception";
    case 20: return "virtualization-exception";
    case 21: return "control-protection-exception";
    case 22: return "hv-injection-exception";
    case 23: return "vmm-communication-exception";
    case 24: return "security-exception";
    default: return vector < EXC_VECTOR_COUNT ? "reserved" : "unknown";
    }
}

void exc_decode_page_fault(uint32_t err_code, exc_pf_info_t *out)
{
    if (!out)
        return;
    out->present = (err_code & 0x01u) != 0;
    out->write = (err_code & 0x02u) != 0;
    out->user = (err_code & 0x04u) != 0;
    out->reserved = (err_code & 0x08u) != 0;
    out->instruction_fetch = (err_code & 0x10u) != 0;
    out->protection_key = (err_code & 0x20u) != 0;
    out->shadow_stack = (err_code & 0x40u) != 0;
}

void exc_decode_segment_error(uint32_t err_code, exc_segment_error_t *out)
{
    if (!out)
        return;
    out->selector = err_code;
    out->index = (err_code >> 3) & 0x1FFFu;
    out->ti = (err_code & 0x04u) != 0;
    out->external = (err_code & 0x01u) != 0;
    out->idt = (err_code & 0x02u) != 0;
}

bool exc_stack_pointer_overflowed(uint64_t esp)
{
    if (g_stack_low == 0 || g_stack_high <= g_stack_low)
        return false;
    return esp < g_stack_low || esp >= g_stack_high;
}

bool exc_stack_pointer_critical(uint64_t esp)
{
    if (g_stack_low == 0 || g_stack_high <= g_stack_low)
        return false;
    return esp < g_stack_low + EXC_STACK_CRITICAL_MARGIN;
}

bool exc_is_stack_overflow_pf(uint64_t cr2)
{
    if (g_guard_high > g_guard_low)
        return cr2 >= g_guard_low && cr2 < g_guard_high;
    if (g_stack_low >= EXC_PAGE_SIZE)
        return cr2 >= g_stack_low - EXC_PAGE_SIZE && cr2 < g_stack_low;
    return false;
}

bool exc_stack_canary_intact(void)
{
    if (g_stack_low == 0)
        return true;
    return *(volatile uint32_t *)(uintptr_t)g_stack_low == EXC_STACK_CANARY;
}

bool exc_guard_page_active(void)
{
    return (g_stack_flags & 1u) != 0u;
}

uint64_t exc_stack_guard_address(void)
{
    return g_guard_low;
}

uint64_t exc_stack_low(void)
{
    return g_stack_low;
}

uint64_t exc_stack_high(void)
{
    return g_stack_high;
}

void exc_get_stats(exc_stats_t *out)
{
    if (out)
        *out = g_stats;
}

static void exc_dump_regs(const uint64_t *frame)
{
    uint64_t v[23];
    uint32_t i;

    for (i = 0; i < 23u; i++)
        v[i] = frame ? frame[i] : 0;

    {
        uint32_t cs = (uint32_t)v[19];
        uint64_t rsp = ((cs & 3u) == 3u) ? v[21] : v[3];
        klog_print(KLOG_EMERG,
                   "![exc] regs rip=0x%llx cs=0x%llx rflags=0x%llx rsp=0x%llx rbp=0x%llx\n",
                   (unsigned long long)v[18], (unsigned long long)v[19],
                   (unsigned long long)v[20], (unsigned long long)rsp,
                   (unsigned long long)v[2]);
    }
    klog_print(KLOG_EMERG,
               "![exc] rax=0x%llx rbx=0x%llx rcx=0x%llx rdx=0x%llx rsi=0x%llx rdi=0x%llx\n",
               (unsigned long long)v[7], (unsigned long long)v[4],
               (unsigned long long)v[6], (unsigned long long)v[5],
               (unsigned long long)v[1], (unsigned long long)v[0]);
}

static exc_result_t exc_fatal(const uint64_t *frame)
{
    exc_dump_regs(frame);
    g_stats.fatal++;
#if defined(__x86_64__) && !defined(EXC_HOST_TEST)
    if (bsod_fatal) {
        uint32_t vector = g_stats.last_vector & 0x1Fu;
        bsod_fatal(0x00000100u | vector, exception_name(vector),
                   frame, g_stats.last_cr2);
    }
#endif
    exc_halt();
    return EXC_FATAL; /* на железе недостижимо: halt не возвращается */
}

static void exc_log_segment_error(const char *tag, uint32_t vector, uint32_t err)
{
    exc_segment_error_t seg;

    exc_decode_segment_error(err, &seg);
    klog_print(KLOG_EMERG,
               "![exc] %s vector=%u err=0x%x selector=0x%x index=%u ti=%d idt=%d ext=%d\n",
               tag, vector, err, seg.selector, seg.index,
               seg.ti ? 1 : 0, seg.idt ? 1 : 0, seg.external ? 1 : 0);
}

exc_result_t exc_dispatch(uint32_t vector, uint32_t err_code,
                          const uint64_t *frame, uint64_t cr2)
{
    exc_pf_info_t pf;
    bool from_user = frame && ((frame[19] & 3u) == 3u);
    uint64_t esp = frame ? (from_user ? frame[21] : frame[3]) : 0;
    bool stack_counted = false;

    g_stats.total++;
    if (vector < EXC_VECTOR_COUNT)
        g_stats.per_vector[vector]++;
    g_stats.last_vector = vector;
    g_stats.last_err = err_code;
    g_stats.last_cr2 = (uint32_t)cr2;
    g_stats.last_eip = frame ? (uint32_t)frame[18] : 0;

    /* NMI и #DF приходят на IST-стек и всегда фатальны для ядра: не
     * классифицируем их как user-fault и не проверяем RSP task-стека. */
    if (vector == EXC_VEC_NMI) {
        klog_print(KLOG_EMERG,
                   "![exc] NMI vector=%u (%s) err=0x%x rip=0x%llx cs=0x%llx\n",
                   vector, exception_name(vector), err_code,
                   (unsigned long long)(frame ? frame[18] : 0),
                   (unsigned long long)(frame ? frame[19] : 0));
        return exc_fatal(frame);
    }
    if (vector == EXC_VEC_DOUBLE_FAULT) {
        klog_print(KLOG_EMERG,
                   "![exc] double-fault vector=%u err=0x%x (IST stack/frame suspect)\n",
                   vector, err_code);
        return exc_fatal(frame);
    }

    /* Переполнение kernel-стека видно и до разбора вектора: кадр уже не
     * умещается. Для ring3 RSP пользовательский — границы kernel-стека к
     * нему неприменимы (проверка идёт по CR2 guard-страницы ниже). */
    if (frame && !from_user && !exc_uses_ist(vector) && esp != 0 &&
        exc_stack_pointer_overflowed(esp)) {
        g_stats.stack_faults++;
        stack_counted = true;
        klog_print(KLOG_EMERG,
                   "![exc] stack-overflow: esp=0x%llx outside stack [0x%llx,0x%llx)\n",
                   (unsigned long long)esp,
                   (unsigned long long)g_stack_low,
                   (unsigned long long)g_stack_high);
    }
    if (!exc_stack_canary_intact()) {
        if (!stack_counted) {
            g_stats.stack_faults++;
            stack_counted = true;
        }
        klog_print(KLOG_EMERG,
                   "![exc] stack-overflow: stack canary smashed at 0x%llx\n",
                   (unsigned long long)g_stack_low);
    }

    if (vector == EXC_VEC_PAGE_FAULT) {
        exc_decode_page_fault(err_code, &pf);
        /* Детали PF печатаем только на фатальном пути: разрешённый CoW
         * (штатная проба vmem при загрузке) не должен шуметь в EMERG. */
        if (exc_is_stack_overflow_pf(cr2) && !from_user) {
            klog_print(KLOG_EMERG,
                       "![exc] page-fault vector=14 err=0x%x cr2=0x%llx present=%d write=%d user=%d instr=%d reserved=%d\n",
                       err_code, (unsigned long long)cr2, pf.present ? 1 : 0, pf.write ? 1 : 0,
                       pf.user ? 1 : 0, pf.instruction_fetch ? 1 : 0,
                       pf.reserved ? 1 : 0);
            if (!stack_counted)
                g_stats.stack_faults++;
            klog_print(KLOG_EMERG,
                       "![exc] stack-overflow: cr2=0x%llx in kernel stack guard page\n",
                       (unsigned long long)cr2);
            return exc_fatal(frame);
        }
        /* CoW (1.2.2): запись в общую read-only страницу разрешается
         * копированием/возвратом writable — iret повторит инструкцию. */
        {
            vm_space_t *space = vmem_current_space();

            if (space && vm_handle_page_fault(space, cr2, err_code)) {
                g_stats.cow_resolved++;
                return EXC_RESUMED;
            }
        }
        if (from_user) {
            klog_print(KLOG_WARNING,
                       "![exc] user-fault vector=%u (%s) err=0x%x cr2=0x%llx rip=0x%llx cs=0x%llx\n",
                       vector, exception_name(vector), err_code,
                       (unsigned long long)cr2,
                       (unsigned long long)frame[18],
                       (unsigned long long)frame[19]);
            return EXC_USER_FAULT;
        }
        klog_print(KLOG_EMERG,
                   "![exc] page-fault vector=14 err=0x%x cr2=0x%llx present=%d write=%d user=%d instr=%d reserved=%d\n",
                   err_code, (unsigned long long)cr2, pf.present ? 1 : 0, pf.write ? 1 : 0,
                   pf.user ? 1 : 0, pf.instruction_fetch ? 1 : 0,
                   pf.reserved ? 1 : 0);
        klog_print(KLOG_EMERG, "![exc] page-fault reason=%s\n",
                   pf.reserved ? "reserved-bit" :
                   !pf.present ? "not-present" :
                   pf.instruction_fetch ? "instruction-fetch-protection" :
                   "protection-violation");
        return exc_fatal(frame);
    }

    if (from_user) {
        klog_print(KLOG_WARNING,
                   "![exc] user-fault vector=%u (%s) err=0x%x rip=0x%llx cs=0x%llx\n",
                   vector, exception_name(vector), err_code,
                   (unsigned long long)frame[18],
                   (unsigned long long)frame[19]);
        return EXC_USER_FAULT;
    }

    switch (vector) {
    case EXC_VEC_DIVIDE_ERROR:
        klog_print(KLOG_EMERG,
                   "![exc] divide-error vector=0 err=0x%x (fatal in kernel)\n",
                   err_code);
        return exc_fatal(frame);
    case EXC_VEC_GENERAL_PROT:
        exc_log_segment_error("general-protection", vector, err_code);
        return exc_fatal(frame);
    case EXC_VEC_STACK_FAULT:
        if (!stack_counted)
            g_stats.stack_faults++;
        exc_log_segment_error("stack-segment-fault", vector, err_code);
        klog_print(KLOG_EMERG,
                   "![exc] stack-overflow: stack-segment fault (esp=0x%llx)\n", (unsigned long long)esp);
        return exc_fatal(frame);
    case EXC_VEC_SEG_NOT_PRESENT:
        exc_log_segment_error("segment-not-present", vector, err_code);
        return exc_fatal(frame);
    case EXC_VEC_INVALID_TSS:
        exc_log_segment_error("invalid-tss", vector, err_code);
        return exc_fatal(frame);
    default:
        klog_print(KLOG_EMERG, "![exc] FATAL vector=%u (%s) err=0x%x\n",
                   vector, exception_name(vector), err_code);
        return exc_fatal(frame);
    }
}

#if defined(__x86_64__) && !defined(EXC_HOST_TEST)

extern char _bootstrap_stack_end;

uint64_t exc_current_esp(void)
{
    uint64_t esp;

    __asm__ volatile("mov %%rsp, %0" : "=r"(esp));
    return esp;
}

void exc_init_kernel_stack(void)
{
    uint64_t high = rt_stack_ready() ? rt_stack_top()
                                      : (uint64_t)(uintptr_t)&_bootstrap_stack_end;
    uint64_t size = rt_stack_ready() ? rt_stack_size()
                                     : 0x4000ULL; /* 16 KiB из 24-KiB bootstrap */
    uint64_t low = high - size;
    uint64_t guard_low = low;
    uint64_t guard_high = low;
    vm_space_t *space = vmem_current_space();
    bool guard_ok = false;

    /* Guard-страница: у runtime-стека страница непосредственно под стеком
     * (RT_STACK_VA_BASE) не отображена rt_stack_init() — рост стека в неё
     * даст #PF, который exc_dispatch распознает как stack-overflow по CR2.
     * Без paging снимать нечего — останутся canary/ESP-проверки. */
    if (rt_stack_ready() && low >= EXC_PAGE_SIZE && space &&
        vmem_paging_enabled()) {
        uint64_t g = low - EXC_PAGE_SIZE;
        if (!vm_translate(space, (uintptr_t)g, 0, 0)) {
            guard_low = g;
            guard_high = low;
            guard_ok = true;
        }
    }

    exc_set_stack_bounds(low, high, guard_low, guard_high);
    if (guard_ok)
        g_stack_flags |= 1u;
    else
        g_stack_flags &= (uint8_t)~1u;

    klog_print(KLOG_INFO,
               "[exc] stack 0x%llx-0x%llx guard=0x%llx(%s) canary=ok\n",
               (unsigned long long)low, (unsigned long long)high,
               (unsigned long long)guard_low,
               (g_stack_flags & 1u) ? "on" : "off");
}

bool exc_stack_check_now(void)
{
    uint64_t esp;

    if (!(g_stack_flags & 2u) || g_stack_low == 0)
        return true;
    esp = exc_current_esp();
    if (exc_stack_pointer_critical(esp) || !exc_stack_canary_intact()) {
        g_stats.stack_faults++;
        g_stats.last_vector = EXC_VEC_STACK_FAULT;
        g_stats.last_eip = 0;
        klog_print(KLOG_EMERG,
                   "![exc] stack-overflow: esp=0x%llx low=0x%llx canary=%s (timer check)\n",
                   (unsigned long long)esp,
                   (unsigned long long)g_stack_low,
                   exc_stack_canary_intact() ? "intact" : "smashed");
        exc_halt();
        return false; /* на железе недостижимо */
    }
    return true;
}

#endif /* __i386__ */
