#ifndef DELTA_AUDIO_CLIENT_H
#define DELTA_AUDIO_CLIENT_H

#include "libdelta.h"
#include "system/audio/delta_audio_server.h"
#include <pthread.h>

/* Клиент DeltaAudio Server: приложение создаёт узел-источник с shm-кольцом
 * и callback-потоком; сервер микширует его с другими потоками и выдаёт на
 * выбранное устройство. */
typedef struct delta_audio_stream {
    uint32_t node_id;
    uint32_t port_id;
    uint32_t link_id;
    uint32_t shm_id;
    uint8_t *mem;
    struct delta_audio_ring *ring;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t format;
    uint32_t frames_per_period;
    float volume;
    volatile int running;
    volatile int thread_exited;
    int thread_started;
    pthread_t thread;
    audio_process_callback_t callback;
    void *user_data;
} delta_audio_stream_t;

static inline int delta_audio_server_pid(void)
{
    int pid = delta_find_process("meteorit-audio.elf");
    if (pid <= 0)
        pid = delta_find_process("delta-audio-server.elf");
    return pid;
}

static inline int delta_audio_ipc_call(struct delta_audio_server_msg *req,
                                       struct delta_audio_server_resp *resp)
{
    int pid = delta_audio_server_pid();
    if (pid <= 0 || !req || !resp)
        return -1;
    for (uint32_t i = 0; i < (uint32_t)sizeof(*resp); i++)
        ((uint8_t *)resp)[i] = 0;
    if (delta_ipc_send(pid, DELTA_AUDIO_SERVER_IPC, req,
                       (unsigned)sizeof(*req)) != 0)
        return -1;
    if (delta_ipc_wait(DELTA_AUDIO_SERVER_RESP, 1500u) <= 0)
        return -1;
    if (delta_ipc_recv(DELTA_AUDIO_SERVER_RESP, resp,
                       (unsigned)sizeof(*resp)) <= 0)
        return -1;
    return resp->status == 0u ? 0 : -1;
}

static inline void *delta_audio_client_thread(void *arg)
{
    delta_audio_stream_t *s = (delta_audio_stream_t *)arg;
    uint32_t frames;
    uint32_t samples;
    float *fbuf;
    if (!s)
        return 0;
    frames = s->frames_per_period;
    samples = frames * s->channels;
    if (!s->callback || frames == 0u || s->channels == 0u) {
        s->thread_exited = 1;
        return 0;
    }
    fbuf = (float *)delta_alloc(samples * (uint32_t)sizeof(float));
    if (!fbuf) {
        s->thread_exited = 1;
        return 0;
    }
    {
        uint32_t rate = s->sample_rate ? s->sample_rate : DELTA_AUDIO_RATE;
        uint32_t ms = (frames * 1000u) / rate;
        uint32_t next_ms;
        if (ms == 0u)
            ms = 1u;
        next_ms = delta_uptime_ms() + ms;
        while (s->running) {
            uint32_t cap, wr, rd, free_frames, i;
            uint8_t *base;
            if (!s->ring)
                break;
            s->callback(fbuf, frames, s->user_data);
            cap = s->ring->capacity_frames;
            if (cap == 0u) {
                delta_sleep(5);
                next_ms = delta_uptime_ms() + ms;
                continue;
            }
            base = s->mem + DELTA_AUDIO_RING_HEADER;
            /* Пишем период целиком, дожидаясь места в кольце одним
             * коротким ожиданием, а не сном на каждый кадр. */
            i = 0u;
            while (i < frames && s->running) {
                uint32_t chunk, j;
                wr = s->ring->write_frames;
                rd = s->ring->read_frames;
                free_frames = cap - (wr - rd);
                if (free_frames == 0u) {
                    delta_sleep(1);
                    continue;
                }
                chunk = frames - i;
                if (chunk > free_frames)
                    chunk = free_frames;
                for (j = 0u; j < chunk; j++, i++, wr++) {
                    uint32_t idx = wr % cap;
                    uint32_t k;
                    for (k = 0u; k < s->channels; k++) {
                        float v = fbuf[i * s->channels + k];
                        int32_t iv;
                        if (v > 1.0f)
                            v = 1.0f;
                        if (v < -1.0f)
                            v = -1.0f;
                        iv = (int32_t)(v * 32767.0f);
                        base[idx * 4u + k * 2u] = (uint8_t)(iv & 0xFF);
                        base[idx * 4u + k * 2u + 1u] =
                            (uint8_t)((iv >> 8) & 0xFF);
                    }
                    if (s->channels == 1u) {
                        base[idx * 4u + 2u] = base[idx * 4u];
                        base[idx * 4u + 3u] = base[idx * 4u + 1u];
                    }
                }
                s->ring->write_frames = wr;
            }
            {
                uint32_t now = delta_uptime_ms();
                if ((int32_t)(next_ms - now) > 0)
                    delta_sleep(next_ms - now);
                else if ((int32_t)(now - next_ms) > 200)
                    next_ms = now;
                next_ms += ms;
            }
        }
    }
    delta_free(fbuf);
    s->thread_exited = 1;
    return 0;
}

static inline delta_audio_stream_t *delta_audio_stream_create(
    uint32_t sample_rate, uint32_t channels,
    audio_process_callback_t callback, void *user_data)
{
    delta_audio_stream_t *s;
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    int rc;

    if (channels == 0u || channels > 2u)
        return 0;
    if (sample_rate == 0u)
        sample_rate = DELTA_AUDIO_RATE;
    s = (delta_audio_stream_t *)delta_alloc(
        (unsigned)sizeof(delta_audio_stream_t));
    if (!s)
        return 0;
    {
        uint8_t *p = (uint8_t *)s;
        uint32_t i;
        for (i = 0u; i < (uint32_t)sizeof(*s); i++)
            p[i] = 0u;
    }
    s->sample_rate = sample_rate;
    s->channels = channels;
    s->format = DELTA_AUDIO_FMT_S16LE;
    s->frames_per_period = sample_rate / 50u; /* 20 ms */
    if (s->frames_per_period == 0u)
        s->frames_per_period = 1u;
    s->volume = 1.0f;
    s->callback = callback;
    s->user_data = user_data;
    s->shm_id = (uint32_t)delta_shm_create(0u, DELTA_AUDIO_RING_BYTES);
    if ((int)s->shm_id <= 0) {
        delta_free(s);
        return 0;
    }
    s->mem = (uint8_t *)delta_shm_attach((int)s->shm_id);
    if (!s->mem) {
        (void)delta_shm_destroy((int)s->shm_id);
        delta_free(s);
        return 0;
    }
    {
        uint32_t i;
        for (i = 0u; i < DELTA_AUDIO_RING_BYTES; i++)
            s->mem[i] = 0u;
    }
    s->ring = (struct delta_audio_ring *)(void *)s->mem;
    s->ring->capacity_frames =
        (DELTA_AUDIO_RING_BYTES - DELTA_AUDIO_RING_HEADER) / 4u;
    s->ring->sample_rate = sample_rate;
    s->ring->channels = channels;
    s->ring->format = DELTA_AUDIO_FMT_S16LE;
    s->ring->running = 1u;

    for (uint32_t i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_CREATE_NODE;
    req.node_type = NODE_TYPE_APP_SOURCE;
    req.flags = AUDIO_NODE_FLAG_AUTOLINK;
    req.shm_id = s->shm_id;
    req.sample_rate = sample_rate;
    req.channels = channels;
    req.format = DELTA_AUDIO_FMT_S16LE;
    req.buffer_frames = s->ring->capacity_frames;
    req.volume = s->volume;
    {
        const char *nm = "app-stream";
        uint32_t i;
        for (i = 0u; i < 31u && nm[i]; i++)
            req.name[i] = nm[i];
    }
    rc = delta_audio_ipc_call(&req, &resp);
    if (rc != 0 || resp.status != 0u) {
        (void)delta_shm_detach(s->mem);
        (void)delta_shm_destroy((int)s->shm_id);
        delta_free(s);
        return 0;
    }
    s->node_id = resp.node_id;
    s->port_id = resp.port_id;
    s->link_id = resp.link_id;
    if (callback) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        (void)pthread_attr_setguardsize(&attr, 0);
        s->running = 1;
        s->thread_exited = 0;
        if (pthread_create(&s->thread, &attr, delta_audio_client_thread,
                           s) == 0) {
            s->thread_started = 1;
            (void)pthread_detach(s->thread);
        } else {
            s->running = 0;
            s->thread_exited = 1;
        }
        pthread_attr_destroy(&attr);
    } else {
        s->thread_exited = 1;
    }
    return s;
}

static inline int delta_audio_stream_write(delta_audio_stream_t *s,
                                           const int16_t *frames,
                                           uint32_t count)
{
    uint32_t i, cap, wr, rd;
    uint32_t waited_ms = 0u;
    uint8_t *base;
    if (!s || !frames || !s->ring)
        return -1;
    cap = s->ring->capacity_frames;
    if (cap == 0u)
        return -1;
    base = s->mem + DELTA_AUDIO_RING_HEADER;
    for (i = 0u; i < count; i++) {
        for (;;) {
            if (!s->running)
                return -1;
            wr = s->ring->write_frames;
            rd = s->ring->read_frames;
            if (cap - (wr - rd) >= 1u)
                break;
            if (waited_ms >= 2000u)
                return -1;
            delta_sleep(1);
            waited_ms++;
        }
        {
            uint32_t idx = wr % cap;
            uint32_t j;
            for (j = 0u; j < s->channels; j++) {
                int16_t v = frames[i * s->channels + j];
                base[idx * 4u + j * 2u] = (uint8_t)((uint16_t)v & 0xFFu);
                base[idx * 4u + j * 2u + 1u] =
                    (uint8_t)((uint16_t)v >> 8);
            }
            s->ring->write_frames = wr + 1u;
        }
    }
    return 0;
}

static inline int delta_audio_stream_set_volume(delta_audio_stream_t *s,
                                                float volume)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    if (!s)
        return -1;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_SET_LINK_VOLUME;
    req.link_id = s->link_id;
    req.volume = volume;
    if (delta_audio_ipc_call(&req, &resp) != 0 || resp.status != 0u)
        return -1;
    s->volume = volume;
    return 0;
}

static inline void delta_audio_stream_destroy(delta_audio_stream_t *s)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    if (!s)
        return;
    s->running = 0;
    if (s->ring)
        s->ring->running = 0u;
    if (s->thread_started) {
        uint32_t wait_ms = 0u;
        while (!s->thread_exited && wait_ms < 2000u) {
            delta_sleep(1);
            wait_ms++;
        }
        s->thread_started = 0;
    }
    for (uint32_t i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_DESTROY_NODE;
    req.node_id = s->node_id;
    (void)delta_audio_ipc_call(&req, &resp);
    if (s->mem)
        (void)delta_shm_detach(s->mem);
    if (s->shm_id > 0u)
        (void)delta_shm_destroy((int)s->shm_id);
    delta_free(s);
}

/* --- Захват звука (APP_SINK) ---------------------------------------------
 * Клиент создаёт узел-приёмник с shm-кольцом; сервер связывает его с
 * DEVICE_SOURCE (микрофоном/входом драйвера) и пишет кадры в кольцо.
 * Клиент читает их через delta_audio_capture_read(). */
typedef struct delta_audio_capture_stream {
    uint32_t node_id;
    uint32_t port_id;
    uint32_t link_id;
    uint32_t shm_id;
    uint8_t *mem;
    struct delta_audio_ring *ring;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t format;
    float volume;
} delta_audio_capture_stream_t;

static inline delta_audio_capture_stream_t *delta_audio_capture_create(
    uint32_t channels, float volume)
{
    delta_audio_capture_stream_t *s;
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    uint32_t i;

    if (channels == 0u || channels > 2u)
        return 0;
    s = (delta_audio_capture_stream_t *)delta_alloc(
        (unsigned)sizeof(delta_audio_capture_stream_t));
    if (!s)
        return 0;
    for (i = 0u; i < (uint32_t)sizeof(*s); i++)
        ((uint8_t *)s)[i] = 0u;
    s->sample_rate = DELTA_AUDIO_RATE;
    s->channels = channels;
    s->format = DELTA_AUDIO_FMT_S16LE;
    s->volume = volume > 0.0f ? volume : 1.0f;
    s->shm_id = (uint32_t)delta_shm_create(0u, DELTA_AUDIO_RING_BYTES);
    if ((int)s->shm_id <= 0) {
        delta_free(s);
        return 0;
    }
    s->mem = (uint8_t *)delta_shm_attach((int)s->shm_id);
    if (!s->mem) {
        (void)delta_shm_destroy((int)s->shm_id);
        delta_free(s);
        return 0;
    }
    for (i = 0u; i < DELTA_AUDIO_RING_BYTES; i++)
        s->mem[i] = 0u;
    s->ring = (struct delta_audio_ring *)(void *)s->mem;
    s->ring->capacity_frames =
        (DELTA_AUDIO_RING_BYTES - DELTA_AUDIO_RING_HEADER) / 4u;
    s->ring->sample_rate = s->sample_rate;
    s->ring->channels = s->channels;
    s->ring->format = s->format;
    s->ring->running = 1u;

    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_CREATE_NODE;
    req.node_type = NODE_TYPE_APP_SINK;
    req.flags = AUDIO_NODE_FLAG_AUTOLINK;
    req.shm_id = s->shm_id;
    req.sample_rate = s->sample_rate;
    req.channels = s->channels;
    req.format = s->format;
    req.buffer_frames = s->ring->capacity_frames;
    req.volume = s->volume;
    {
        const char *nm = "app-capture";
        for (i = 0u; i < 31u && nm[i]; i++)
            req.name[i] = nm[i];
    }
    if (delta_audio_ipc_call(&req, &resp) != 0 || resp.status != 0u) {
        (void)delta_shm_detach(s->mem);
        (void)delta_shm_destroy((int)s->shm_id);
        delta_free(s);
        return 0;
    }
    s->node_id = resp.node_id;
    s->port_id = resp.port_id;
    s->link_id = resp.link_id;
    return s;
}

static inline int delta_audio_capture_read(delta_audio_capture_stream_t *s,
                                           int16_t *out, uint32_t max_frames)
{
    uint32_t cap, rd, wr, avail, got, i, j, ch;
    uint8_t *base;
    if (!s || !s->ring || !s->mem || !out || max_frames == 0u)
        return -1;
    cap = s->ring->capacity_frames;
    if (cap == 0u)
        return -1;
    rd = s->ring->read_frames;
    wr = s->ring->write_frames;
    avail = wr - rd;
    if (avail > cap) {
        rd = wr;
        avail = 0u;
    }
    got = avail > max_frames ? max_frames : avail;
    if (got == 0u)
        return 0;
    ch = s->channels ? s->channels : 1u;
    base = s->mem + DELTA_AUDIO_RING_HEADER;
    for (i = 0u; i < got; i++) {
        uint32_t idx = (rd + i) % cap;
        const uint8_t *p = base + idx * 4u;
        for (j = 0u; j < ch; j++) {
            out[i * ch + j] = (int16_t)((uint16_t)p[j * 2u] |
                                        ((uint16_t)p[j * 2u + 1u] << 8));
        }
    }
    s->ring->read_frames = rd + got;
    return (int)got;
}

static inline void delta_audio_capture_destroy(
    delta_audio_capture_stream_t *s)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    uint32_t i;
    if (!s)
        return;
    if (s->ring)
        s->ring->running = 0u;
    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_DESTROY_NODE;
    req.node_id = s->node_id;
    (void)delta_audio_ipc_call(&req, &resp);
    if (s->mem)
        (void)delta_shm_detach(s->mem);
    if (s->shm_id > 0u)
        (void)delta_shm_destroy((int)s->shm_id);
    delta_free(s);
}

/* --- Эффекты, профили, маршруты ----------------------------------------- */

static inline uint32_t delta_audio_effect_create(uint32_t effect_type,
                                                 float p1, float p2, float p3,
                                                 uint32_t *in_port_out,
                                                 uint32_t *out_port_out)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    uint32_t i;
    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_CREATE_NODE;
    req.node_type = NODE_TYPE_EFFECT;
    req.sample_rate = DELTA_AUDIO_RATE;
    req.channels = DELTA_AUDIO_CHANNELS;
    req.format = DELTA_AUDIO_FMT_S16LE;
    req.effect_type = effect_type;
    req.effect_param1 = p1;
    req.effect_param2 = p2;
    req.effect_param3 = p3;
    {
        const char *nm = "effect";
        for (i = 0u; i < 31u && nm[i]; i++)
            req.name[i] = nm[i];
    }
    if (delta_audio_ipc_call(&req, &resp) != 0 || resp.status != 0u)
        return 0u;
    if (in_port_out)
        *in_port_out = resp.port_id;
    if (out_port_out)
        *out_port_out = resp.out_port_id;
    return resp.node_id;
}

static inline int delta_audio_effect_set(uint32_t node_id,
                                         uint32_t effect_type,
                                         float p1, float p2, float p3)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    uint32_t i;
    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_SET_EFFECT;
    req.node_id = node_id;
    req.effect_type = effect_type;
    req.effect_param1 = p1;
    req.effect_param2 = p2;
    req.effect_param3 = p3;
    if (delta_audio_ipc_call(&req, &resp) != 0 || resp.status != 0u)
        return -1;
    return 0;
}

static inline uint32_t delta_audio_link_create(uint32_t out_port,
                                               uint32_t in_port,
                                               float volume)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    uint32_t i;
    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_CREATE_LINK;
    req.output_port_id = out_port;
    req.input_port_id = in_port;
    req.volume = volume;
    if (delta_audio_ipc_call(&req, &resp) != 0 || resp.status != 0u)
        return 0u;
    return resp.link_id;
}

static inline int delta_audio_set_profile(uint32_t profile)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    uint32_t i;
    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_SET_PROFILE;
    req.profile = profile;
    if (delta_audio_ipc_call(&req, &resp) != 0 || resp.status != 0u)
        return -1;
    return 0;
}

static inline int delta_audio_set_device_route(uint32_t node_id, float volume)
{
    struct delta_audio_server_msg req;
    struct delta_audio_server_resp resp;
    uint32_t i;
    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_SET_DEVICE_ROUTE;
    req.node_id = node_id;
    req.volume = volume;
    if (delta_audio_ipc_call(&req, &resp) != 0 || resp.status != 0u)
        return -1;
    return 0;
}

static inline int delta_audio_query(struct delta_audio_server_resp *resp)
{
    struct delta_audio_server_msg req;
    uint32_t i;
    if (!resp)
        return -1;
    for (i = 0u; i < (uint32_t)sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0u;
    req.type = AUDIO_MSG_QUERY;
    if (delta_audio_ipc_call(&req, resp) != 0 || resp->status != 0u)
        return -1;
    return 0;
}

#endif /* DELTA_AUDIO_CLIENT_H */
