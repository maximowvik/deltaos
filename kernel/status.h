#ifndef DELTA_STATUS_H
#define DELTA_STATUS_H

#include <stdint.h>

/* Частота кадрового обновления статуса/UI по умолчанию (Гц). */
#define STATUS_REFRESH_HZ 60u

/* Initialize after choosing the video backend and before console output. */
void status_init(void);
/* Poll the 1000 Hz PIT tick; performs a status frame at configured Hz. */
void status_poll(void);
/* Force a status refresh (after commands / mode changes). */
void status_refresh(void);
/* Display refresh configuration and counters (24..144 Hz). */
unsigned status_refresh_hz(void);
unsigned status_set_refresh_hz(unsigned hz);
uint32_t status_frame_count(void);

#endif
