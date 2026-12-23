#ifndef KERNEL_DRIVER_EVENT_H
#define KERNEL_DRIVER_EVENT_H

#include <stdint.h>

#include "syscall.h"

/* Очередь событий DriverEvent(driver_name, state, generation) для
 * пользовательских наблюдателей (этап 1 Meteorit). */

#define DRIVER_EVENT_QUEUE_MAX 64u

void driver_event_init(void);
void driver_event_emit(const char *driver, uint32_t type, uint32_t state,
                       int status);
int driver_event_poll(struct sys_driver_event *out);
const char *driver_event_type_name(uint32_t type);

#endif /* KERNEL_DRIVER_EVENT_H */
