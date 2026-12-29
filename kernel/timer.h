#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

/* Частота системного тика. timer_get_ticks() возвращает миллисекунды
 * (с шагом TIMER_MS_PER_TICK), чтобы не менять контракт всех вызывающих. */
#define TIMER_HZ 250u
#define TIMER_MS_PER_TICK (1000u / TIMER_HZ)

/* Timer configuration for PIT channel 1 (IRQ0) */
void timer_init(void);

/* Enable/disable timer interrupt */
void timer_enable(void);
void timer_disable(void);

/* Get timer tick count */
uint32_t timer_get_ticks(void);

#endif /* TIMER_H */