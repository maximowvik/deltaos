/* programs/meteorit-audio-decoder/main.c — сервис декодирования медиа.
 *
 * Вынесен из meteorit-audio.elf отдельным процессом; запускается
 * meteorit-audio.elf. Декодирует видео и звук форматов BeepMP/BMPX:
 * MPEG-PS (MPEG-1 video + MP2 audio) через pl_mpeg, плюс отдаёт клиентам
 * PCM-звук. Кадры и звук передаются через разделяемую память. */
#include "libdelta.h"
#include "meteorit_audio_decoder.h"

#define PLM_NO_STDIO
#include <stddef.h>
#include <stdlib.h>

#include "system/meteorit-audio/src/pl_mpeg.h"

#define MAD_MAX_SESSIONS 4
#define MAD_MAX_FILE_BYTES (128u * 1024u * 1024u)
/* Лимит одного shm-сегмента DeltaOS (kernel/ipc.h: IPC_SHM_MAX_BYTES). */
#define MAD_MAX_SHM_BYTES (8u * 1024u * 1024u)
#define MAD_MAX_AUDIO_FRAMES (MAD_MAX_SHM_BYTES / 4u)

typedef struct mad_session {
    int used;
    int handle;
    uint8_t *file_data;
    uint32_t file_size;
    plm_t *plm;
    int width;
    int height;
    int has_video;
    int has_audio;
    int audio_rate;
    int16_t *audio_pcm;
    uint32_t audio_frames;
    uint8_t *first_pixels;
    uint32_t first_bytes;
    uint32_t first_time_ms;
    int first_pending;
    uint32_t next_index;
} mad_session_t;

static mad_session_t g_sessions[MAD_MAX_SESSIONS];
static int g_next_handle = 1;

static void mad_zero(void *dst, unsigned n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void mad_copy(void *dst, const void *src, unsigned n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

static char *mad_put(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *mad_uint(char *p, uint32_t v)
{
    char tmp[16];
    unsigned n = 0u;
    if (!v) {
        *p++ = '0';
        return p;
    }
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static uint8_t *mad_read_file(const char *path, uint32_t *size_out)
{
    unsigned size = 0;
    int is_dir = 0;
    uint32_t got = 0;
    uint8_t *buf;

    if (!path || !path[0] || !size_out ||
        !fs_stat(path, &size, &is_dir) || is_dir ||
        size < 16u || size > MAD_MAX_FILE_BYTES)
        return 0;
    buf = (uint8_t *)malloc(size);
    if (!buf)
        return 0;
    if (!fs_file_read(path, buf, size, &got) || got != size) {
        free(buf);
        return 0;
    }
    *size_out = size;
    return buf;
}

static int mad_is_mpeg_ps(const uint8_t *buf, uint32_t size)
{
    uint32_t limit = size > 65536u ? 65536u : size;
    uint32_t i;
    for (i = 0u; i + 4u <= limit; i++) {
        if (buf[i] == 0x00u && buf[i + 1u] == 0x00u &&
            buf[i + 2u] == 0x01u && buf[i + 3u] == 0xBAu)
            return 1;
    }
    return 0;
}

static void mad_session_clear(mad_session_t *s)
{
    if (!s)
        return;
    if (s->plm) {
        plm_destroy(s->plm);
        s->plm = 0;
    }
    if (s->file_data) {
        free(s->file_data);
        s->file_data = 0;
    }
    if (s->audio_pcm) {
        free(s->audio_pcm);
        s->audio_pcm = 0;
    }
    if (s->first_pixels) {
        free(s->first_pixels);
        s->first_pixels = 0;
    }
    mad_zero(s, (unsigned)sizeof(*s));
}

static mad_session_t *mad_session_find(int handle)
{
    unsigned i;
    if (handle <= 0)
        return 0;
    for (i = 0u; i < MAD_MAX_SESSIONS; i++)
        if (g_sessions[i].used && g_sessions[i].handle == handle)
            return &g_sessions[i];
    return 0;
}

static mad_session_t *mad_session_new(void)
{
    unsigned i;
    for (i = 0u; i < MAD_MAX_SESSIONS; i++) {
        if (!g_sessions[i].used) {
            mad_session_t *s = &g_sessions[i];
            mad_zero(s, (unsigned)sizeof(*s));
            s->used = 1;
            s->handle = g_next_handle++;
            if (g_next_handle <= 0)
                g_next_handle = 1;
            return s;
        }
    }
    return 0;
}

/* Декодировать звуковую дорожку MPEG-PS в S16LE stereo. */
static void mad_decode_audio_pass(mad_session_t *s)
{
    plm_t *ap;
    int16_t *pcm = 0;
    uint32_t cap = 0u, frames = 0u;
    int rate = 0;

    if (!s->file_data || s->file_size < 16u)
        return;
    ap = plm_create_with_memory(s->file_data, s->file_size, 0);
    if (!ap)
        return;
    plm_set_video_enabled(ap, 0);
    plm_set_audio_enabled(ap, 1);
    (void)plm_probe(ap, 64u * 1024u);
    for (;;) {
        plm_samples_t *sm = plm_decode_audio(ap);
        uint32_t count, i, need;
        if (!sm)
            break;
        count = sm->count;
        if (count == 0u)
            break;
        if (!rate)
            rate = plm_get_samplerate(ap);
        if (rate <= 0)
            rate = 44100;
        if (frames + count > MAD_MAX_AUDIO_FRAMES)
            break;
        need = frames + count;
        if (need > cap) {
            uint32_t ncap = cap ? cap * 2u : 65536u;
            int16_t *np;
            while (ncap < need)
                ncap *= 2u;
            if (ncap > MAD_MAX_AUDIO_FRAMES)
                ncap = MAD_MAX_AUDIO_FRAMES;
            np = (int16_t *)realloc(pcm, ncap * 2u * (uint32_t)sizeof(int16_t));
            if (!np)
                break;
            pcm = np;
            cap = ncap;
        }
        for (i = 0u; i < count; i++) {
            float l = sm->interleaved[i * 2u];
            float r = sm->interleaved[i * 2u + 1u];
            int32_t il, ir;
            if (l > 1.0f)
                l = 1.0f;
            if (l < -1.0f)
                l = -1.0f;
            if (r > 1.0f)
                r = 1.0f;
            if (r < -1.0f)
                r = -1.0f;
            il = (int32_t)(l * 32767.0f);
            ir = (int32_t)(r * 32767.0f);
            pcm[(frames + i) * 2u] = (int16_t)il;
            pcm[(frames + i) * 2u + 1u] = (int16_t)ir;
        }
        frames += count;
    }
    plm_destroy(ap);
    if (frames > 0u && rate > 0) {
        s->has_audio = 1;
        s->audio_rate = rate;
        s->audio_frames = frames;
        s->audio_pcm = pcm;
    } else if (pcm) {
        free(pcm);
    }
}

static int mad_open_session(const mad_request_t *req, mad_response_t *resp)
{
    mad_session_t *s;
    plm_t *plm;
    plm_frame_t *first;
    uint32_t bytes;
    double fps, dur;
    char line[192];
    char *p;

    s = mad_session_new();
    if (!s)
        return 0;
    s->file_data = mad_read_file(req->path, &s->file_size);
    if (!s->file_data || !mad_is_mpeg_ps(s->file_data, s->file_size)) {
        mad_session_clear(s);
        return 0;
    }
    plm = plm_create_with_memory(s->file_data, s->file_size, 0);
    if (!plm) {
        mad_session_clear(s);
        return 0;
    }
    (void)plm_probe(plm, 64u * 1024u);
    plm_set_audio_enabled(plm, 0);
    plm_set_video_enabled(plm, 1);
    first = plm_decode_video(plm);
    if (!first || first->width == 0u || first->height == 0u) {
        plm_destroy(plm);
        mad_session_clear(s);
        return 0;
    }
    s->plm = plm;
    s->width = (int)first->width;
    s->height = (int)first->height;
    s->has_video = 1;
    if (s->width <= 0 || s->height <= 0 ||
        (uint64_t)s->width * (uint64_t)s->height * 4u > MAD_MAX_SHM_BYTES) {
        mad_session_clear(s);
        return 0;
    }
    bytes = (uint32_t)s->width * (uint32_t)s->height * 4u;
    s->first_pixels = (uint8_t *)malloc(bytes);
    if (!s->first_pixels) {
        mad_session_clear(s);
        return 0;
    }
    plm_frame_to_bgra(first, s->first_pixels, s->width * 4);
    s->first_bytes = bytes;
    s->first_time_ms = (uint32_t)(first->time * 1000.0 + 0.5);
    s->first_pending = 1;
    s->next_index = 1u;

    mad_decode_audio_pass(s);

    fps = plm_get_framerate(plm);
    if (fps <= 0.0 || fps > 240.0)
        fps = 25.0;
    dur = plm_get_duration(plm);
    if (dur <= 0.0 && s->has_audio && s->audio_rate > 0)
        dur = (double)s->audio_frames / (double)s->audio_rate;

    resp->handle = s->handle;
    resp->width = s->width;
    resp->height = s->height;
    resp->fps_milli = (uint32_t)(fps * 1000.0 + 0.5);
    resp->duration_ms = dur > 0.0 ? (uint32_t)(dur * 1000.0 + 0.5) : 0u;
    resp->has_video = s->has_video;
    resp->has_audio = s->has_audio;
    resp->audio_rate = s->audio_rate;
    resp->audio_channels = 2;
    resp->audio_frames = s->audio_frames;
    resp->flags = (s->has_video ? MAD_FLAG_VIDEO : 0u) |
                  (s->has_audio ? MAD_FLAG_AUDIO : 0u);

    p = line;
    p = mad_put(p, "METEORIT-AUDIO-DECODER: open handle=");
    p = mad_uint(p, (uint32_t)s->handle);
    p = mad_put(p, " size=");
    p = mad_uint(p, (uint32_t)s->width);
    p = mad_put(p, "x");
    p = mad_uint(p, (uint32_t)s->height);
    p = mad_put(p, " audio=");
    p = mad_uint(p, (uint32_t)s->audio_frames);
    p = mad_put(p, " frames\n");
    *p = '\0';
    delta_serial_print(line);
    return 1;
}

static int mad_send_shm_response(const void *data, uint32_t bytes,
                                 mad_response_t *resp)
{
    int shm_id;
    void *shm;
    if (!data || bytes == 0u)
        return 0;
    shm_id = delta_shm_create(0u, bytes);
    if (shm_id <= 0)
        return 0;
    shm = delta_shm_attach(shm_id);
    if (!shm) {
        (void)delta_shm_destroy(shm_id);
        return 0;
    }
    mad_copy(shm, data, bytes);
    (void)delta_shm_detach(shm);
    resp->shm_id = shm_id;
    resp->bytes = bytes;
    return 1;
}

static int mad_frame_response(mad_session_t *s, mad_response_t *resp)
{
    if (s->first_pending) {
        if (!mad_send_shm_response(s->first_pixels, s->first_bytes, resp))
            return 0;
        resp->width = s->width;
        resp->height = s->height;
        resp->frame_index = 0u;
        resp->frame_time_ms = s->first_time_ms;
        free(s->first_pixels);
        s->first_pixels = 0;
        s->first_pending = 0;
        return 1;
    }
    {
        plm_frame_t *frame = plm_decode_video(s->plm);
        uint32_t bytes;
        int shm_id;
        void *shm;
        if (!frame)
            return -1;
        if (frame->width == 0u || frame->height == 0u ||
            (uint64_t)frame->width * (uint64_t)frame->height * 4u >
                MAD_MAX_SHM_BYTES)
            return 0;
        bytes = (uint32_t)frame->width * (uint32_t)frame->height * 4u;
        shm_id = delta_shm_create(0u, bytes);
        if (shm_id <= 0)
            return 0;
        shm = delta_shm_attach(shm_id);
        if (!shm) {
            (void)delta_shm_destroy(shm_id);
            return 0;
        }
        plm_frame_to_bgra(frame, (uint8_t *)shm, (int)frame->width * 4);
        (void)delta_shm_detach(shm);
        resp->shm_id = shm_id;
        resp->bytes = bytes;
        resp->width = (int)frame->width;
        resp->height = (int)frame->height;
        resp->frame_index = s->next_index++;
        resp->frame_time_ms = (uint32_t)(frame->time * 1000.0 + 0.5);
        return 1;
    }
}

static int mad_seek_session(mad_session_t *s, uint32_t time_ms,
                            mad_response_t *resp)
{
    plm_frame_t *frame;
    uint32_t bytes;
    uint8_t *pixels;

    if (!s->plm)
        return 0;
    if (s->first_pixels) {
        free(s->first_pixels);
        s->first_pixels = 0;
    }
    s->first_pending = 0;
    frame = plm_seek_frame(s->plm, (double)time_ms / 1000.0, 0);
    if (!frame || frame->width == 0u || frame->height == 0u)
        return 0;
    bytes = (uint32_t)frame->width * (uint32_t)frame->height * 4u;
    pixels = (uint8_t *)malloc(bytes);
    if (!pixels)
        return 0;
    plm_frame_to_bgra(frame, pixels, (int)frame->width * 4);
    s->first_pixels = pixels;
    s->first_bytes = bytes;
    s->first_time_ms = (uint32_t)(frame->time * 1000.0 + 0.5);
    s->first_pending = 1;
    resp->width = (int)frame->width;
    resp->height = (int)frame->height;
    resp->frame_time_ms = s->first_time_ms;
    return 1;
}

static void mad_handle_request(const mad_request_t *req, mad_response_t *resp)
{
    mad_zero(resp, (unsigned)sizeof(*resp));
    resp->magic = MAD_RESP_MAGIC;
    resp->status = MAD_STATUS_ERR;
    resp->seq = req->seq;

    switch (req->op) {
    case MAD_OP_OPEN:
        if (mad_open_session(req, resp))
            resp->status = MAD_STATUS_OK;
        break;
    case MAD_OP_FRAME: {
        mad_session_t *s = mad_session_find(req->handle);
        int rc;
        if (!s)
            break;
        rc = mad_frame_response(s, resp);
        if (rc > 0)
            resp->status = MAD_STATUS_OK;
        else if (rc < 0)
            resp->status = MAD_STATUS_EOS;
        break;
    }
    case MAD_OP_AUDIO: {
        mad_session_t *s = mad_session_find(req->handle);
        if (!s || !s->has_audio || !s->audio_pcm ||
            s->audio_frames == 0u)
            break;
        if (s->audio_frames > MAD_MAX_AUDIO_FRAMES ||
            (uint64_t)s->audio_frames * 4u > MAD_MAX_SHM_BYTES)
            break;
        resp->audio_rate = s->audio_rate;
        resp->audio_channels = 2;
        resp->audio_frames = s->audio_frames;
        if (mad_send_shm_response(s->audio_pcm,
                                  s->audio_frames * 4u, resp))
            resp->status = MAD_STATUS_OK;
        break;
    }
    case MAD_OP_SEEK: {
        mad_session_t *s = mad_session_find(req->handle);
        if (s && mad_seek_session(s, req->arg, resp))
            resp->status = MAD_STATUS_OK;
        break;
    }
    case MAD_OP_CLOSE: {
        mad_session_t *s = mad_session_find(req->handle);
        if (s) {
            mad_session_clear(s);
            resp->status = MAD_STATUS_OK;
        }
        break;
    }
    default:
        break;
    }
}

int delta_main(unsigned drive)
{
    (void)drive;
    (void)delta_set_process_name("meteorit-audio-decoder.elf");
    mad_zero(g_sessions, (unsigned)sizeof(g_sessions));
    delta_serial_print("METEORIT-AUDIO-DECODER: ready\n");

    for (;;) {
        mad_request_t req;
        mad_response_t resp;
        int from = 0;
        int n = delta_ipc_recv_from(MAD_IPC_REQ, &req,
                                    (unsigned)sizeof(req), &from);
        if (n <= 0) {
            (void)delta_ipc_wait(MAD_IPC_REQ, 0u);
            continue;
        }
        if (n == (int)sizeof(req) && from > 0 &&
            req.magic == MAD_REQ_MAGIC &&
            req.version == (uint16_t)MAD_PROTO_VERSION) {
            mad_handle_request(&req, &resp);
        } else {
            mad_zero(&resp, (unsigned)sizeof(resp));
            resp.magic = MAD_RESP_MAGIC;
            resp.status = MAD_STATUS_ERR;
            resp.seq = req.seq;
            if (from <= 0)
                continue;
        }
        (void)delta_ipc_send(from, MAD_IPC_RESP, &resp,
                             (unsigned)sizeof(resp));
        if (resp.status != MAD_STATUS_OK && resp.shm_id > 0)
            (void)delta_shm_destroy(resp.shm_id);
    }
    return 0;
}
