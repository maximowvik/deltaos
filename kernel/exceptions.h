#ifndef KERNEL_EXCEPTIONS_H
#define KERNEL_EXCEPTIONS_H

/* kernel/exceptions.h — обработка CPU-исключений (TODO 1.3.2).
 *
 * Слой без железа (ядро логики, host-тестируемо в tests/test_exceptions.c):
 *   - имена векторов 0..31 и декодирование кодов ошибок #PF/#GP-семейства;
 *   - классификация stack-overflow page fault'ов по CR2 и проверок ESP/canary;
 *   - счётчики и последнее исключение (для shell-команды `exc`);
 *   - exc_dispatch() — точка входа из idt.c: возвращает EXC_RESUMED только
 *     для разрешимого CoW page fault'а (1.2.2), всё остальное — дамп в klog
 *     и остановка через слабую exc_halt() (хост-тесты подменяют её сильной).
 *
 * Железо (линкерные границы стека, guard-страница, текущий ESP) —
 * только в секции `#if defined(__x86_64__)` в exceptions.c; на хосте
 * границы задаются через exc_set_stack_bounds().
 */

#include <stdint.h>
#include <stdbool.h>

/* Векторы x86 (только используемые/именованные здесь). */
#define EXC_VEC_DIVIDE_ERROR     0u  /* #DE */
#define EXC_VEC_DEBUG            1u  /* #DB */
#define EXC_VEC_NMI              2u  /* NMI */
#define EXC_VEC_BREAKPOINT       3u  /* #BP */
#define EXC_VEC_INVALID_OPCODE   6u  /* #UD */
#define EXC_VEC_DOUBLE_FAULT     8u  /* #DF */
#define EXC_VEC_INVALID_TSS      10u /* #TS */
#define EXC_VEC_SEG_NOT_PRESENT  11u /* #NP */
#define EXC_VEC_STACK_FAULT      12u /* #SS */
#define EXC_VEC_GENERAL_PROT     13u /* #GP */
#define EXC_VEC_PAGE_FAULT       14u /* #PF */
#define EXC_VEC_ALIGNMENT_CHECK  17u /* #AC */
#define EXC_VEC_MACHINE_CHECK    18u /* #MC */

#define EXC_VECTOR_COUNT 32u

/* 64-битный кадр idt_common_stub (23 qword из ring3 / 21 из ring0):
 * [0..15] GP-регистры (rdi первым), [16]=vector, [17]=errcode,
 * [18]=rip, [19]=cs, [20]=rflags, [21]=rsp, [22]=ss. */
typedef struct exc_regs {
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
    uint32_t vector, err_code, eip, cs, eflags;
} exc_regs_t;

/* Результат диспетчеризации исключения. */
typedef enum exc_result {
    EXC_RESUMED = 0,    /* разрешимо: iret повторит инструкцию (только CoW-#PF) */
    EXC_FATAL   = 1,    /* фатально: exc_halt() уже вызван (на железе не возвращается) */
    EXC_USER_FAULT = 2  /* исключение из ring3: завершить процесс, не BSOD */
} exc_result_t;

/* Декодированный код ошибки #PF (вектора 14). */
typedef struct exc_pf_info {
    bool present;            /* бит 0: страница присутствует (protection), иначе not-present */
    bool write;              /* бит 1: запись (иначе чтение/выборка) */
    bool user;               /* бит 2: нарушение из кольца 3 */
    bool reserved;           /* бит 3: reserved bit в PTE/PDE равен 1 */
    bool instruction_fetch;  /* бит 4: выборка инструкции */
    bool protection_key;     /* бит 5: PKU (на этой платформе обычно 0) */
    bool shadow_stack;       /* бит 6: shadow-stack (на этой платформе обычно 0) */
} exc_pf_info_t;

/* Декодированный код ошибки селекторного исключения (#GP/#NP/#SS/#TS):
 * сам селектор сегмента или индекс IDT-записи. */
typedef struct exc_segment_error {
    uint32_t selector; /* исходный код ошибки целиком */
    uint32_t index;    /* биты 15:3 — индекс дескриптора */
    bool ti;           /* бит 2: 1 = LDT, 0 = GDT */
    bool external;     /* бит 0 (EXT): ошибка пришла извне (NMI/IRQ) */
    bool idt;          /* бит 1 (IDT): источник — IDT, а не сегмент */
} exc_segment_error_t;

/* Статистика исключений (shell `exc`). */
typedef struct exc_stats {
    uint32_t total;          /* всего векторов 0..31 */
    uint32_t fatal;          /* фатальных (дошло до exc_halt) */
    uint32_t cow_resolved;   /* CoW-#PF, разрешённых возвратом в iret */
    uint32_t stack_faults;   /* #PF по guard-странице / #SS / порча canary / критический ESP */
    uint32_t per_vector[EXC_VECTOR_COUNT];
    uint32_t last_vector;
    uint32_t last_err;
    uint32_t last_cr2;
    uint32_t last_eip;
} exc_stats_t;

/* Запаса стека от дна, при котором периодическая проверка (timer tick)
 * считает ситуацию критической: на обработку вглубь (дамп + printk)
 * этого заведомо хватает, а штатная глубина ядра много меньше. */
#define EXC_STACK_CRITICAL_MARGIN 8192u

/* --- Инициализация и границы стека -------------------------------------- */

/* Сбросить статистику/счётчики. Вызывать рано (до первых возможных
 * исключений), на хосте — перед каждым кейсом теста. Границы стека
 * НЕ трогает. */
void exc_init(void);

/* Задать границы ядра стека [low, high) и guard-область [guard_low,
 * guard_high) (guard может быть 0/0, если не настроена) и записать
 * canary-слово по адресу low. На железе зовётся из
 * exc_init_kernel_stack(); хост-тесты зовут напрямую с фейковыми границами. */
void exc_set_stack_bounds(uint64_t low, uint64_t high,
                          uint64_t guard_low, uint64_t guard_high);
/* То же, но не сбрасывает g_guard_active (используется планировщиком при
 * переключении задач, чтобы сохранить состояние guard-страниц). */
void exc_set_task_stack_bounds(uint64_t low, uint64_t high,
                               uint64_t guard_low, uint64_t guard_high);

/* --- Чистые классификаторы (хост-тестируемо) ----------------------------- */

/* Имя вектора 0..31 для логов; для >= 32 — "unknown". Никогда не NULL. */
const char *exception_name(uint32_t vector);

/* Разобрать код ошибки #PF / селекторный код ошибки. NULL-выход допустим. */
void exc_decode_page_fault(uint32_t err_code, exc_pf_info_t *out);
void exc_decode_segment_error(uint32_t err_code, exc_segment_error_t *out);

/* RSP вне [low, high) (граница не задана — false). */
bool exc_stack_pointer_overflowed(uint64_t esp);
/* RSP ниже low + EXC_STACK_CRITICAL_MARGIN (граница не задана — false). */
bool exc_stack_pointer_critical(uint64_t esp);
/* CR2 попал в guard-область стека (или, без явной guard-области, в страницу
 * непосредственно ниже низа стека): page fault от переполнения стека. */
bool exc_is_stack_overflow_pf(uint64_t cr2);
/* Canary-слово по низу стека цело. Граница не задана — true (проверять нечего). */
bool exc_stack_canary_intact(void);
/* Guard-страница реально снята с карты (только железная ветка). */
bool exc_guard_page_active(void);
uint64_t exc_stack_guard_address(void); /* guard_low или 0 */
uint64_t exc_stack_low(void);           /* 0, если границы не заданы */
uint64_t exc_stack_high(void);

/* --- Диспетчеризация ----------------------------------------------------- */

/* Точка входа из idt_exception_handler для векторов 0..31.
 * frame — кадр pushal из idt_common_stub (может быть NULL: тогда дамп
 * регистров пропускается, eip=0). cr2 читает вызывающий для #PF
 * (для прочих векторов игнорируется). Возврат EXC_RESUMED — только
 * разрешённый CoW-#PF; EXC_USER_FAULT — исключение из ring3 (CS.RPL=3),
 * вызывающий завершает процесс; в остальных случаях после дампа
 * вызывается exc_halt() и возвращается EXC_FATAL. */
exc_result_t exc_dispatch(uint32_t vector, uint32_t err_code,
                          const uint64_t *frame, uint64_t cr2);

/* Снимок статистики (NULL допустим — просто no-op не нужен, лучше не звать). */
void exc_get_stats(exc_stats_t *out);

/* Слабая точка остановки (аналог delta_panic_halt): в ядре — cli/hlt,
 * в хост-тесте — сильная версия со своим флагом. */
void exc_halt(void);

/* --- Железная ветка (только 64-битное ядро; в хост-тесте нет) - */

/* Границы из линкерных символов (_stack_start/_stack_end/_stack_guard_start),
 * canary, снятие guard-страницы с карты (если включён paging), лог-строка.
 * Вызывать один раз из main() после vmem_init(). */
void exc_init_kernel_stack(void);

/* Периодическая проверка из timer tick: критический ESP или порванный
 * canary -> лог stack-overflow и halt. Возвращает false только в
 * хост-подмене halt (на железе не возвращается при провале).
 * Границы не заданы (до exc_init_kernel_stack) — true без проверки. */
bool exc_stack_check_now(void);

/* Разрешить/запретить периодическую проверку стека. Планировщик
 * отключает её для задач с собственными стеками (у них нет guard-страницы
 * и canary главного kernel-стека), а при возврате к task 0 включает. */
void exc_set_stack_check_enabled(int enabled);

/* Текущий RSP (для shell `exc` и отладки). Только железная ветка. */
uint64_t exc_current_esp(void);

#endif /* KERNEL_EXCEPTIONS_H */
