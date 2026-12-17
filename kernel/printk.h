#ifndef KERNEL_PRINTK_H
#define KERNEL_PRINTK_H

#include <stddef.h>
#include <stdarg.h>

/* kernel/printk.h — ранний вывод ядра и журнал сообщений (пункт 1.1.4 TODO).
 *
 * Три слоя, все без libc, кучи и зависимости от VGA/IDT:
 *
 *   1. Форматтер: kvsnprintf()/ksnprintf() пишут в буфер с семантикой
 *      snprintf (возврат — длина результата без завершающего NUL, буфер
 *      всегда NUL-терминирован при size > 0, хвост молча усекается).
 *   2. Ранний вывод: kputc()/kputs()/kprintk()/klog_print() пишут
 *      посимвольно в debugcon (порт 0xE9) через заменяемый backend
 *      klog_putchar() и одновременно складывают байты в кольцевой журнал.
 *      Работает до инициализации VGA и в контексте panic()/исключений.
 *   3. Журнал: ранний буфер KLOG_RING_SIZE байт в BSS; после heap_init()
 *      ядро расширяет его через klog_set_storage() (обычно 32 КиБ). Старые
 *      байты при переполнении перезаписываются; просмотр — klog_copy()/
 *      klog_dump() (shell `dmesg`).
 *
 * Поддерживаемые конверсии: %c %s %d %i %u %x %X %p %% с флагами '-' и '0'
 * и десятичной шириной поля (эффективная ширина насыщается на
 * KLOG_MAX_WIDTH), для чисел — модификаторы длины l/ll/z. Точность ('.')
 * и '*' не поддерживаются: неизвестная конверсия выводится буквально
 * (например "%q" -> "%q") и аргумент не потребляет — вызывающий обязан
 * использовать только перечисленные спецификаторы. NULL для %s и %p
 * печатается как "(null)" (для %p — как и в ядре Linux).
 */

/* Уровни строгости (как в Linux): меньше — важнее. Сообщение с уровнем
 * выше текущего порога отбрасывается полностью: не пишется ни в
 * debugcon, ни в журнал. */
#define KLOG_EMERG   0
#define KLOG_ALERT   1
#define KLOG_CRIT    2
#define KLOG_ERR     3
#define KLOG_WARNING 4
#define KLOG_NOTICE  5
#define KLOG_INFO    6
#define KLOG_DEBUG   7

/* Порог по умолчанию и размер кольцевого журнала. */
#define KLOG_DEFAULT_LEVEL KLOG_INFO
#define KLOG_RING_SIZE 1536u
/* Ширина поля больше этого значения обрезается при разборе формата:
 * строка журнала не обязана быть шире консоли. */
#define KLOG_MAX_WIDTH 256u

/* Приёмник символов для kformat_to()/klog_dump(). */
typedef void (*klog_emit_fn)(char c);

/* --- Форматтер -------------------------------------------------------- */

/* Движок форматирования: отдаёт символы по одному в emit, возвращает их
 * число (насыщаясь на INT_MAX). fmt == NULL -> -1, emit не вызывается. */
int kformat_to(klog_emit_fn emit, const char *fmt, va_list ap);

/* snprintf-семантика: возврат — длина результата без NUL (может превышать
 * size). При size>0 буфер NUL-терминируется; buf==NULL допустим только
 * при size==0 (режим подсчёта). fmt==NULL или (buf==NULL && size>0) -> -1. */
int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int ksnprintf(char *buf, size_t size, const char *fmt, ...);

/* --- Backend раннего вывода ------------------------------------------- */

/* Единственная точка записи в debugcon. В ядре это слабый `outb 0xE9`;
 * хост-тесты подменяют её сильной версией, собирающей вывод в буфер.
 * Переопределение обязано оставаться без VGA/кучи/блокировок. */
void klog_putchar(char c);

/* --- Журнал klog ------------------------------------------------------- */

/* Сбросить кольцо, счётчики и порог уровня (= KLOG_DEFAULT_LEVEL).
 * BSS уже обнулена entry.asm, но вызов обязателен как явная инициализация
 * подсистемы (и единственный способ сбросить состояние в тестах). */
void klog_init(void);
void klog_set_min_level(int level); /* вне 0..7 — значения зажимаются */
int klog_get_min_level(void);

/* Число байт, сейчас хранящихся в кольце (<= текущей ёмкости). */
size_t klog_len(void);
/* Скопировать журнал от старых байт к новым в dst (не более cap-1 байт +
 * NUL при cap>0). Возврат — фактически скопировано. dst==NULL -> 0. */
size_t klog_copy(char *dst, size_t cap);
/* Вызвать emit для каждого байта журнала от старых к новым. */
void klog_dump(klog_emit_fn emit);
/* Сколько байт журнала суммарно перезаписано старыми (потеряно). */
size_t klog_dropped(void);

/* --- Вывод ------------------------------------------------------------- */

/* Байт в debugcon и в журнал. '\0' в журнал не пишется (иначе его нельзя
 * было бы скопировать как строку), но в debugcon уходит как есть. */
void kputc(char c);
/* Строка без фильтра по уровню. NULL печатается как "(null)". */
void kputs(const char *s);
/* Форматированный вывод без фильтра по уровню. Возврат — число символов. */
int kprintk(const char *fmt, ...);
/* Форматированный вывод с фильтром уровня (level зажимается в 0..7).
 * Отфильтрованное сообщение возвращает 0 и никуда не пишется. */
int klog_print(int level, const char *fmt, ...);

/* Unfiltered one-call append used for user-program lifecycle logs. */
int klog_write(const char *s);
/* Append text only to the klog ring (no debugcon side effect). */
void klog_append(const char *s);
/* Switch the ring to a larger caller-owned (heap) buffer, migrating the
 * existing log in chronological order. Used once after heap_init(). */
void klog_set_storage(char *buffer, size_t capacity);

#endif /* KERNEL_PRINTK_H */
