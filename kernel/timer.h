#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

/* Timer configuration for PIT channel 1 (IRQ0) */
void timer_init(void);

/* Enable/disable timer interrupt */
void timer_enable(void);
void timer_disable(void);

/* Get timer tick count */
uint32_t timer_get_ticks(void);

#endif /* TIMER_H */