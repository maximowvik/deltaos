#ifndef DELTA_STATUS_H
#define DELTA_STATUS_H

/* Initialize after choosing the video backend and before console output. */
void status_init(void);
/* Poll the PIT; periodically perform a bounded RTC read while shell is idle. */
void status_poll(void);
/* Also refresh after potentially long synchronous commands. */
void status_refresh(void);

#endif
