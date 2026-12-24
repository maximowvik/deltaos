#ifndef DELTA_METEORIT_PERF_H
#define DELTA_METEORIT_PERF_H

#include <stdint.h>

#define METEORIT_PERF_SURF_COMMIT 0
#define METEORIT_PERF_COMPOSE     1
#define METEORIT_PERF_MMIO_COPY   2
#define METEORIT_PERF_PAGE_FLIP   3
#define METEORIT_PERF_CLIENT_DRAW 4
#define METEORIT_PERF_CLIENT_PRESENT 5
#define METEORIT_PERF_IPC_QUEUE_WAIT 6
#define METEORIT_PERF_SERVER_COMMIT 7
#define METEORIT_PERF_APPLY_PENDING 8
#define METEORIT_PERF_CLEAR 9
#define METEORIT_PERF_DRAW_SURFACES 10
#define METEORIT_PERF_CURSOR 11
#define METEORIT_PERF_COPY_BACK 12
#define METEORIT_PERF_FLIP_RPC 13
#define METEORIT_PERF_VBLANK_WAIT 14
#define METEORIT_PERF_FENCE_WAIT 15
#define METEORIT_PERF_INPUT_TO_PRESENT 16
/* 9.6.1: прокрутка TUI shell: count — число прокруток, bytes — площадь
 * damage-строк в байтах (подтверждает, что прокрутка не требует
 * полной перерисовки экрана). */
#define METEORIT_PERF_SCROLL      17
#define METEORIT_PERF_OPS         18

typedef struct meteorit_perf_op {
    uint64_t count;
    uint64_t total_us;
    uint64_t min_us;
    uint64_t max_us;
    uint64_t bytes;
    /* 9.6.3: p95 последних 32 замеров стадии. */
    uint64_t p95_us;
    uint32_t sample_count;
    uint32_t sample_pos;
    uint32_t samples[32];
} meteorit_perf_op_t;

typedef struct meteorit_perf_snapshot {
    meteorit_perf_op_t ops[METEORIT_PERF_OPS];
    uint64_t frames;
    uint64_t frame_us_total;
    uint64_t frame_us_last;
    uint64_t fps_x100;
    uint64_t driver_events;
    uint64_t usrdrv_crashes;
    uint64_t usrdrv_restarts;
} meteorit_perf_snapshot_t;

void meteorit_perf_init(void);
void meteorit_perf_reset(void);
uint64_t meteorit_perf_now_us(void);
void meteorit_perf_record(int op, uint64_t start_us, uint64_t bytes);
void meteorit_perf_record_duration(int op, uint64_t dur_us, uint64_t bytes);
void meteorit_perf_frame(uint64_t start_us);
void meteorit_perf_driver_event(const char *driver, const char *event,
                                int status);
void meteorit_perf_snapshot(meteorit_perf_snapshot_t *out);
void meteorit_perf_report(void);
/* Неблокирующе дописать кольцевой буфер в COM1 (вызывается из таймера). */
void meteorit_perf_poll(void);
const char *meteorit_perf_op_name(int op);

#endif
