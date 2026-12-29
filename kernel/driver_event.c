/* kernel/driver_event.c — очередь DriverEvent (этап 1 Meteorit). */

#include "driver_event.h"

#include <stddef.h>

#include "drm_lease.h"
#include "meteorit_perf.h"
#include "timer.h"
#include "spinlock.h"

static spinlock_t g_event_lock = SPINLOCK_INIT;
static inline void event_guard_release(uint32_t *flags)
{
    spin_unlock_irqrestore(&g_event_lock, *flags);
}
#define EVENT_GUARD() \
    uint32_t __ev_flags __attribute__((cleanup(event_guard_release))) = \
        spin_lock_irqsave(&g_event_lock); \
    (void)__ev_flags

typedef struct driver_event_ring {
    struct sys_driver_event items[DRIVER_EVENT_QUEUE_MAX];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t dropped;
} driver_event_ring_t;

static driver_event_ring_t g_events;

static void event_copy_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

const char *driver_event_type_name(uint32_t type)
{
    switch (type) {
    case DRIVER_EVENT_LOAD:       return "load";
    case DRIVER_EVENT_CRASH:      return "crash";
    case DRIVER_EVENT_RESTART:    return "restart";
    case DRIVER_EVENT_FAILED:     return "failed";
    case DRIVER_EVENT_UNLOAD:     return "unload";
    case DRIVER_EVENT_LEASE:      return "lease";
    case DRIVER_EVENT_LEASE_REVOKE: return "lease_revoke";
    case DRIVER_EVENT_FRAME_DONE: return "frame_done";
    case DRIVER_EVENT_FALLBACK:   return "fallback";
    case DRIVER_EVENT_DISPLAY_CHANGE: return "display_change";
    default:                      return "event";
    }
}

void driver_event_init(void)
{
    EVENT_GUARD();
    unsigned i;

    for (i = 0; i < DRIVER_EVENT_QUEUE_MAX; i++) {
        g_events.items[i].type = 0;
        g_events.items[i].state = 0;
        g_events.items[i].generation = 0;
        g_events.items[i].status = 0;
        g_events.items[i].ts_ms = 0;
        event_copy_text(g_events.items[i].driver, DRIVER_EVENT_NAME_MAX, "");
    }
    g_events.head = 0;
    g_events.tail = 0;
    g_events.count = 0;
    g_events.dropped = 0;
}

void driver_event_emit(const char *driver, uint32_t type, uint32_t state,
                       int status)
{
    EVENT_GUARD();
    struct sys_driver_event *ev;

    meteorit_perf_driver_event(driver ? driver : "unknown",
                               driver_event_type_name(type), status);
    if (g_events.count >= DRIVER_EVENT_QUEUE_MAX) {
        g_events.dropped++;
        return;
    }
    ev = &g_events.items[g_events.tail];
    ev->type = type;
    ev->state = state;
    ev->generation = drm_lease_generation();
    ev->status = status;
    ev->ts_ms = timer_get_ticks();
    event_copy_text(ev->driver, DRIVER_EVENT_NAME_MAX, driver ? driver : "");
    g_events.tail = (g_events.tail + 1u) % DRIVER_EVENT_QUEUE_MAX;
    g_events.count++;
}

int driver_event_poll(struct sys_driver_event *out)
{
    EVENT_GUARD();
    if (!out || g_events.count == 0u)
        return 0;
    *out = g_events.items[g_events.head];
    g_events.head = (g_events.head + 1u) % DRIVER_EVENT_QUEUE_MAX;
    g_events.count--;
    return 1;
}
