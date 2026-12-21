#include "meteorit_perf.h"

#include <stddef.h>

#include "printk.h"
#include "timer.h"

static inline uint8_t perf_inb(uint16_t port)
{
    uint8_t v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void perf_outb(uint16_t port, uint8_t v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static void perf_serial_putc(char c)
{
    while (!(perf_inb(0x3F8 + 5u) & 0x20u)) { }
    perf_outb(0x3F8, (uint8_t)c);
}

static void perf_serial_puts(const char *s)
{
    if (!s) return;
    while (*s)
        perf_serial_putc(*s++);
}

static inline uint64_t perf_rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static int g_perf_ready;
static uint64_t g_cycles_per_us;
static meteorit_perf_op_t g_ops[METEORIT_PERF_OPS];
static uint64_t g_frames;
static uint64_t g_frame_us_total;
static uint64_t g_frame_us_last;
static uint64_t g_first_frame_us;
static uint64_t g_last_frame_us;
static uint64_t g_fps_x100;
static uint64_t g_driver_events;
static uint64_t g_usrdrv_crashes;
static uint64_t g_usrdrv_restarts;
static int g_initial_frame_log;

static const char *g_op_names[METEORIT_PERF_OPS] = {
    "surf_commit", "compose", "mmio_copy", "page_flip"
};

const char *meteorit_perf_op_name(int op)
{
    if (op < 0 || op >= METEORIT_PERF_OPS)
        return "unknown";
    return g_op_names[op];
}

void meteorit_perf_reset(void)
{
    for (int i = 0; i < METEORIT_PERF_OPS; i++) {
        g_ops[i].count = 0;
        g_ops[i].total_us = 0;
        g_ops[i].min_us = 0;
        g_ops[i].max_us = 0;
        g_ops[i].bytes = 0;
    }
    g_frames = 0;
    g_frame_us_total = 0;
    g_frame_us_last = 0;
    g_first_frame_us = 0;
    g_last_frame_us = 0;
    g_fps_x100 = 0;
    g_driver_events = 0;
    g_usrdrv_crashes = 0;
    g_usrdrv_restarts = 0;
    g_initial_frame_log = 0;
}

void meteorit_perf_init(void)
{
    if (g_perf_ready)
        return;
    g_cycles_per_us = 0;
    {
        uint32_t t0 = timer_get_ticks();
        uint64_t c0 = perf_rdtsc();
        uint32_t t1 = t0;
        uint32_t guard = 0;
        while ((uint32_t)(t1 - t0) < 2u && guard < 8000000u) {
            t1 = timer_get_ticks();
            guard++;
        }
        uint64_t c1 = perf_rdtsc();
        uint32_t dt = (uint32_t)(t1 - t0);
        uint64_t dc = c1 - c0;
        if (dt > 0 && dc > 0) {
            g_cycles_per_us = dc / ((uint64_t)dt * 1000ull);
            if (g_cycles_per_us == 0)
                g_cycles_per_us = 1;
        }
    }
    meteorit_perf_reset();
    g_perf_ready = 1;
    {
        char line[192];
        ksnprintf(line, sizeof(line),
                  "METEORIT_PERF op=init driver=kernel ticks_hz=1000 "
                  "cycles_per_us=%llu\n",
                  (unsigned long long)g_cycles_per_us);
        perf_serial_puts(line);
    }
}

uint64_t meteorit_perf_now_us(void)
{
    if (g_cycles_per_us)
        return perf_rdtsc() / g_cycles_per_us;
    return (uint64_t)timer_get_ticks() * 1000ull;
}

static void perf_emit_event(int op, uint64_t dur_us, uint64_t bytes,
                            uint64_t count)
{
    char line[224];
    ksnprintf(line, sizeof(line),
              "METEORIT_PERF op=%s seq=%llu us=%llu bytes=%llu\n",
              g_op_names[op], (unsigned long long)count,
              (unsigned long long)dur_us, (unsigned long long)bytes);
    perf_serial_puts(line);
}

void meteorit_perf_record(int op, uint64_t start_us, uint64_t bytes)
{
    uint64_t now, dur;
    meteorit_perf_op_t *s;

    if (op < 0 || op >= METEORIT_PERF_OPS)
        return;
    now = meteorit_perf_now_us();
    dur = now >= start_us ? now - start_us : 0;
    s = &g_ops[op];
    s->count++;
    s->total_us += dur;
    if (s->count == 1 || dur < s->min_us)
        s->min_us = dur;
    if (dur > s->max_us)
        s->max_us = dur;
    s->bytes += bytes;
    if (s->count <= 8ull)
        perf_emit_event(op, dur, bytes, s->count);
}

void meteorit_perf_frame(uint64_t start_us)
{
    uint64_t now = meteorit_perf_now_us();
    uint64_t dur = now >= start_us ? now - start_us : 0;
    char line[200];

    g_frames++;
    g_frame_us_last = dur;
    g_frame_us_total += dur;
    if (g_first_frame_us == 0)
        g_first_frame_us = now;
    if (now > g_first_frame_us && g_frames > 1ull) {
        uint64_t span = now - g_first_frame_us;
        g_fps_x100 = ((g_frames - 1ull) * 1000000ull * 100ull) / span;
    }
    g_last_frame_us = now;
    if (g_frames <= 4ull) {
        ksnprintf(line, sizeof(line),
                  "METEORIT_PERF op=frame seq=%llu frame_us=%llu "
                  "fps_x100=%llu\n",
                  (unsigned long long)g_frames, (unsigned long long)dur,
                  (unsigned long long)g_fps_x100);
        perf_serial_puts(line);
    }
    (void)g_initial_frame_log;
}

void meteorit_perf_driver_event(const char *driver, const char *event,
                                int status)
{
    char line[240];
    const char *d = driver ? driver : "unknown";
    const char *e = event ? event : "event";

    static int frame_done_logs;

    g_driver_events++;
    if (e[0] == 'r' && e[1] == 'e' && e[2] == 's' && e[3] == 't' &&
        e[4] == 'a' && e[5] == 'r' && e[6] == 't' && e[7] == '\0')
        g_usrdrv_restarts++;
    if (e[0] == 'c' && e[1] == 'r' && e[2] == 'a' && e[3] == 's' &&
        e[4] == 'h' && e[5] == '\0')
        g_usrdrv_crashes++;
    /* frame_done приходит на каждый page flip; COM1-печать в этот момент
     * блокирует композитор и вызывает задержки кадров/ввода. Логируем
     * только первые несколько событий, для остальных работает счётчик. */
    if (e[0] == 'f' && e[1] == 'r' && e[2] == 'a' && e[3] == 'm' &&
        e[4] == 'e' && e[5] == '_' && e[6] == 'd' && e[7] == 'o' &&
        e[8] == 'n' && e[9] == 'e' && e[10] == '\0') {
        if (frame_done_logs >= 4)
            return;
        frame_done_logs++;
    }
    ksnprintf(line, sizeof(line),
              "METEORIT_PERF op=driver_event driver=%s event=%s status=%d "
              "crashes=%llu restarts=%llu\n",
              d, e, status, (unsigned long long)g_usrdrv_crashes,
              (unsigned long long)g_usrdrv_restarts);
    perf_serial_puts(line);
}

void meteorit_perf_snapshot(meteorit_perf_snapshot_t *out)
{
    if (!out)
        return;
    for (int i = 0; i < METEORIT_PERF_OPS; i++)
        out->ops[i] = g_ops[i];
    out->frames = g_frames;
    out->frame_us_total = g_frame_us_total;
    out->frame_us_last = g_frame_us_last;
    out->fps_x100 = g_fps_x100;
    out->driver_events = g_driver_events;
    out->usrdrv_crashes = g_usrdrv_crashes;
    out->usrdrv_restarts = g_usrdrv_restarts;
    if (g_frames && g_last_frame_us > g_first_frame_us) {
        uint64_t span = g_last_frame_us - g_first_frame_us;
        out->fps_x100 = ((g_frames - 1ull) * 1000000ull * 100ull) / span;
    }
}

void meteorit_perf_report(void)
{
    char line[256];
    uint64_t frame_avg = g_frames ? g_frame_us_total / g_frames : 0;
    uint64_t fps = g_fps_x100;

    if (g_frames && g_last_frame_us > g_first_frame_us) {
        uint64_t span = g_last_frame_us - g_first_frame_us;
        fps = ((g_frames - 1ull) * 1000000ull * 100ull) / span;
    }
    ksnprintf(line, sizeof(line),
              "METEORIT_PERF op=summary frames=%llu fps_x100=%llu "
              "frame_us_avg=%llu frame_us_last=%llu driver_events=%llu "
              "usrdrv_crashes=%llu usrdrv_restarts=%llu\n",
              (unsigned long long)g_frames, (unsigned long long)fps,
              (unsigned long long)frame_avg,
              (unsigned long long)g_frame_us_last,
              (unsigned long long)g_driver_events,
              (unsigned long long)g_usrdrv_crashes,
              (unsigned long long)g_usrdrv_restarts);
    perf_serial_puts(line);
    for (int i = 0; i < METEORIT_PERF_OPS; i++) {
        uint64_t avg = g_ops[i].count ? g_ops[i].total_us / g_ops[i].count : 0;
        ksnprintf(line, sizeof(line),
                  "METEORIT_PERF op=%s count=%llu total_us=%llu avg_us=%llu "
                  "min_us=%llu max_us=%llu bytes=%llu\n",
                  g_op_names[i], (unsigned long long)g_ops[i].count,
                  (unsigned long long)g_ops[i].total_us,
                  (unsigned long long)avg, (unsigned long long)g_ops[i].min_us,
                  (unsigned long long)g_ops[i].max_us,
                  (unsigned long long)g_ops[i].bytes);
        perf_serial_puts(line);
    }
    ksnprintf(line, sizeof(line),
              "METEORIT_PERF op=report ticks=%llu\n",
              (unsigned long long)timer_get_ticks());
    perf_serial_puts(line);
}
