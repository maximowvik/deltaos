#ifndef DRIVERS_AUDIO_AUDIO_STREAM_H
#define DRIVERS_AUDIO_AUDIO_STREAM_H

/* Общий сервис аудиодрайвера: приём PCM-потока от meteorit-audio через
 * shm-кольцо (воспроизведение) и передача захваченного потока в отдельное
 * shm-кольцо (запись/микрофон). Драйвер владеет только своим аппаратным
 * выходом/входом; микширование и декодирование любых форматов выполняет
 * meteorit-audio. */
#include "driver_entry.h"
#include "libdelta.h"
#include "system/meteorit-audio/include/meteorit_audio_driver.h"

typedef int (*audio_stream_play_fn)(void *ctx, const int16_t *frames,
                                    uint32_t count);
typedef int (*audio_stream_capture_fn)(void *ctx, int16_t *frames,
                                       uint32_t count);

typedef struct audio_stream_sink {
    uint8_t *mem;
    struct audio_stream_ring *ring;
    uint32_t period_frames;
    int shm_id;
    int opened;
    int running;
    /* Канал захвата (device -> server). */
    uint8_t *cap_mem;
    struct audio_stream_ring *cap_ring;
    uint32_t cap_period_frames;
    int cap_shm_id;
    int cap_opened;
    int cap_running;
} audio_stream_sink_t;

/* Буферы периода в BSS каждого драйвера (не на небольшом стеке). */
static int16_t g_audio_stream_period[AUDIO_STREAM_PERIOD_FRAMES * 2u];
static int16_t g_audio_stream_capture_period[AUDIO_STREAM_PERIOD_FRAMES * 2u];

static void audio_stream_sink_zero(audio_stream_sink_t *s)
{
    unsigned i;
    uint8_t *p = (uint8_t *)s;
    if (!s)
        return;
    for (i = 0u; i < (unsigned)sizeof(*s); i++)
        p[i] = 0;
}

static void audio_stream_close_ring(audio_stream_sink_t *s)
{
    if (!s)
        return;
    if (s->ring)
        s->ring->running = 0u;
    s->running = 0;
    s->opened = 0;
    if (s->mem) {
        (void)delta_shm_detach(s->mem);
        s->mem = 0;
    }
    s->ring = 0;
    s->shm_id = 0;
    if (s->cap_ring)
        s->cap_ring->running = 0u;
    s->cap_running = 0;
    s->cap_opened = 0;
    if (s->cap_mem) {
        (void)delta_shm_detach(s->cap_mem);
        s->cap_mem = 0;
    }
    s->cap_ring = 0;
    s->cap_shm_id = 0;
}

static void audio_stream_handle_msg(audio_stream_sink_t *s,
                                    const struct audio_stream_msg *m)
{
    if (!s || !m)
        return;
    if (m->cmd == AUDIO_STREAM_CMD_OPEN) {
        audio_stream_close_ring(s);
        s->mem = (uint8_t *)delta_shm_attach((int)m->shm_id);
        if (!s->mem) {
            delta_serial_print("AUDIO-DRV: shm attach failed\n");
            return;
        }
        s->ring = (struct audio_stream_ring *)(void *)s->mem;
        s->shm_id = (int)m->shm_id;
        s->period_frames = m->period_frames;
        if (s->period_frames < 64u ||
            s->period_frames > AUDIO_STREAM_PERIOD_FRAMES)
            s->period_frames = AUDIO_STREAM_PERIOD_FRAMES;
        s->opened = 1;
        s->running = 0;
        s->ring->read_frames = s->ring->write_frames;
        s->ring->running = 0u;
        if (m->capture_shm_id > 0u && (m->caps & AUDIO_STREAM_CAP_CAPTURE)) {
            s->cap_mem = (uint8_t *)delta_shm_attach((int)m->capture_shm_id);
            if (s->cap_mem) {
                s->cap_ring = (struct audio_stream_ring *)(void *)s->cap_mem;
                s->cap_shm_id = (int)m->capture_shm_id;
                s->cap_period_frames = s->period_frames;
                s->cap_opened = 1;
                s->cap_running = 0;
                s->cap_ring->read_frames = s->cap_ring->write_frames;
                s->cap_ring->running = 0u;
            } else {
                delta_serial_print("AUDIO-DRV: capture shm attach failed\n");
            }
        }
    } else if (m->cmd == AUDIO_STREAM_CMD_START) {
        if (s->opened && s->ring) {
            s->running = 1;
            s->ring->running = 1u;
        }
        if (s->cap_opened && s->cap_ring) {
            if (m->caps & AUDIO_STREAM_CAP_CAPTURE) {
                s->cap_running = 1;
                s->cap_ring->running = 1u;
            } else {
                s->cap_running = 0;
                s->cap_ring->running = 0u;
            }
        }
    } else if (m->cmd == AUDIO_STREAM_CMD_STOP) {
        s->running = 0;
        s->cap_running = 0;
        if (s->ring)
            s->ring->running = 0u;
        if (s->cap_ring)
            s->cap_ring->running = 0u;
    } else if (m->cmd == AUDIO_STREAM_CMD_CLOSE) {
        audio_stream_close_ring(s);
    }
}

static void audio_stream_write_capture(audio_stream_sink_t *s,
                                       const int16_t *frames, uint32_t got)
{
    uint32_t want, cap, write, read, free_frames, i, pos, rem, out;
    uint8_t *base, *dst;
    const uint8_t *src;

    if (!s || !s->cap_ring || !s->cap_mem || !frames)
        return;
    cap = s->cap_ring->capacity_frames;
    if (cap == 0u)
        return;
    want = s->cap_period_frames ? s->cap_period_frames :
           AUDIO_STREAM_PERIOD_FRAMES;
    if (want > AUDIO_STREAM_PERIOD_FRAMES)
        want = AUDIO_STREAM_PERIOD_FRAMES;
    if (got > want)
        got = want;
    write = s->cap_ring->write_frames;
    read = s->cap_ring->read_frames;
    free_frames = cap - (write - read);
    if (free_frames < got) {
        s->cap_ring->underruns++;
        return; /* сервер не успевает читать: кадр отбрасываем */
    }
    base = s->cap_mem + AUDIO_STREAM_RING_HEADER;
    src = (const uint8_t *)frames;
    pos = write % cap;
    rem = got;
    out = 0u;
    while (rem > 0u) {
        uint32_t chunk = cap - pos;
        if (chunk > rem)
            chunk = rem;
        dst = base + pos * 4u;
        for (i = 0u; i < chunk * 4u; i++)
            dst[i] = src[out * 4u + i];
        out += chunk;
        pos += chunk;
        if (pos >= cap)
            pos = 0u;
        rem -= chunk;
    }
    s->cap_ring->write_frames = write + got;
}

/* Обработать IPC-команды, проиграть период и передать захваченный период. */
static int audio_stream_service_duplex(audio_stream_sink_t *s,
                                       audio_stream_play_fn play,
                                       audio_stream_capture_fn capture,
                                       void *ctx)
{
    struct audio_stream_msg msg;
    int handled = 0;
    uint32_t want, cap, write, read, avail, got, i, pos, rem, out;
    uint8_t *base, *dst;
    const uint8_t *src;

    if (!s)
        return 0;
    while (delta_ipc_recv(AUDIO_STREAM_IPC_REQ, &msg,
                          (unsigned)sizeof(msg)) > 0) {
        handled = 1;
        audio_stream_handle_msg(s, &msg);
    }
    if (s->opened && s->running && s->ring && play) {
        want = s->period_frames ? s->period_frames :
               AUDIO_STREAM_PERIOD_FRAMES;
        if (want > AUDIO_STREAM_PERIOD_FRAMES)
            want = AUDIO_STREAM_PERIOD_FRAMES;
        cap = s->ring->capacity_frames;
        if (cap != 0u) {
            write = s->ring->write_frames;
            read = s->ring->read_frames;
            avail = write - read;
            got = avail >= want ? want : avail;
            base = s->mem + AUDIO_STREAM_RING_HEADER;
            dst = (uint8_t *)g_audio_stream_period;
            pos = read % cap;
            rem = got;
            out = 0u;
            while (rem > 0u) {
                uint32_t chunk = cap - pos;
                if (chunk > rem)
                    chunk = rem;
                src = base + pos * 4u;
                for (i = 0u; i < chunk * 4u; i++)
                    dst[out * 4u + i] = src[i];
                out += chunk;
                pos += chunk;
                if (pos >= cap)
                    pos = 0u;
                rem -= chunk;
            }
            for (i = got * 4u; i < want * 4u; i++)
                dst[i] = 0u;
            if (got < want)
                s->ring->underruns++;
            s->ring->read_frames = read + got;
            (void)play(ctx, g_audio_stream_period, want);
            handled = 1;
        }
    }
    if (s->cap_opened && s->cap_running && s->cap_ring) {
        uint32_t cwant = s->cap_period_frames ? s->cap_period_frames :
                         AUDIO_STREAM_PERIOD_FRAMES;
        if (cwant > AUDIO_STREAM_PERIOD_FRAMES)
            cwant = AUDIO_STREAM_PERIOD_FRAMES;
        for (i = 0u; i < cwant * 2u; i++)
            g_audio_stream_capture_period[i] = 0;
        if (capture)
            (void)capture(ctx, g_audio_stream_capture_period, cwant);
        /* Драйверы без аппаратного входа отдают тишину, чтобы сервер и
         * клиентский APP_SINK не ждали кадры бесконечно. */
        audio_stream_write_capture(s, g_audio_stream_capture_period, cwant);
        handled = 1;
    }
    return handled;
}

static inline int audio_stream_service(audio_stream_sink_t *s,
                                       audio_stream_play_fn play, void *ctx)
{
    return audio_stream_service_duplex(s, play, 0, ctx);
}

static unsigned audio_stream_interval_ms(const audio_stream_sink_t *s)
{
    return (s && ((s->opened && s->running) ||
                  (s->cap_opened && s->cap_running)))
               ? DELTA_DRIVER_SERVICE_CONTINUOUS
               : DELTA_DRIVER_SERVICE_WAIT;
}

#endif /* DRIVERS_AUDIO_AUDIO_STREAM_H */
