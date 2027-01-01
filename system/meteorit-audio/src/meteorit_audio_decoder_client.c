/* meteorit_audio_decoder_client.c — клиент сервиса meteorit-audio-decoder.
 * Работает поверх mailbox IPC DeltaOS и разделяемой памяти (SYS_SHM_*). */
#include "meteorit_audio_decoder.h"
#include "libdelta.h"

static void mad_zero(void *dst, unsigned n)
{
    unsigned char *p = (unsigned char *)dst;
    while (n--)
        *p++ = 0;
}

static void mad_copy(void *dst, const void *src, unsigned n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--)
        *d++ = *s++;
}

static uint32_t g_mad_seq;

int mad_service_pid(void)
{
    int pid = delta_find_process("meteorit-audio-decoder.elf");
    return pid > 0 ? pid : 0;
}

static void mad_discard_response(mad_response_t *resp)
{
    if (!resp)
        return;
    if (resp->magic == MAD_RESP_MAGIC && resp->shm_id > 0)
        (void)delta_shm_destroy(resp->shm_id);
    mad_zero(resp, (unsigned)sizeof(*resp));
}

static void mad_drain(void)
{
    mad_response_t stale;
    for (;;) {
        int from = 0;
        int n;
        mad_zero(&stale, (unsigned)sizeof(stale));
        n = delta_ipc_recv_from(MAD_IPC_RESP, &stale,
                                (unsigned)sizeof(stale), &from);
        if (n != (int)sizeof(stale))
            break;
        mad_discard_response(&stale);
    }
}

static int mad_wait_response(mad_response_t *resp, int pid, uint32_t seq)
{
    unsigned attempt;
    for (attempt = 0u; attempt < 600u; attempt++) {
        int from = 0;
        int n;
        mad_zero(resp, (unsigned)sizeof(*resp));
        n = delta_ipc_recv_from(MAD_IPC_RESP, resp,
                                (unsigned)sizeof(*resp), &from);
        if (n == (int)sizeof(*resp)) {
            if (from == pid && resp->magic == MAD_RESP_MAGIC &&
                resp->seq == seq)
                return 1;
            mad_discard_response(resp);
            continue;
        }
        if (delta_ipc_wait(MAD_IPC_RESP, 10u) <= 0)
            continue;
    }
    return 0;
}

static int mad_call(mad_request_t *req, mad_response_t *resp)
{
    int pid = mad_service_pid();
    if (pid <= 0 || !req || !resp)
        return 0;
    mad_drain();
    req->magic = MAD_REQ_MAGIC;
    req->version = (uint16_t)MAD_PROTO_VERSION;
    req->seq = ++g_mad_seq;
    if (req->seq == 0u)
        req->seq = ++g_mad_seq;
    if (delta_ipc_send(pid, MAD_IPC_REQ, req,
                       (unsigned)sizeof(*req)) != 0)
        return 0;
    if (!mad_wait_response(resp, pid, req->seq))
        return 0;
    return resp->status == MAD_STATUS_OK;
}

int mad_open(const char *path, mad_media_info_t *info)
{
    mad_request_t req;
    mad_response_t resp;
    unsigned n = 0u;

    if (!path || !path[0])
        return 0;
    while (path[n]) {
        if (n + 1u >= MAD_PATH_MAX)
            return 0;
        n++;
    }
    mad_zero(&req, (unsigned)sizeof(req));
    req.op = MAD_OP_OPEN;
    mad_copy(req.path, path, n + 1u);
    if (!mad_call(&req, &resp))
        return 0;
    if (info) {
        info->width = resp.width;
        info->height = resp.height;
        info->fps_milli = resp.fps_milli;
        info->duration_ms = resp.duration_ms;
        info->has_video = resp.has_video;
        info->has_audio = resp.has_audio;
        info->audio_rate = resp.audio_rate;
        info->audio_channels = resp.audio_channels;
        info->audio_frames = resp.audio_frames;
    }
    return resp.handle > 0 ? resp.handle : 0;
}

int mad_next_frame(int handle, mad_frame_t *out, int *eos)
{
    mad_request_t req;
    mad_response_t resp;
    void *shm;
    uint32_t *pixels;

    if (eos)
        *eos = 0;
    if (!out || handle <= 0)
        return 0;
    mad_zero(out, (unsigned)sizeof(*out));
    mad_zero(&req, (unsigned)sizeof(req));
    req.op = MAD_OP_FRAME;
    req.handle = handle;
    if (!mad_call(&req, &resp)) {
        if (resp.magic == MAD_RESP_MAGIC &&
            resp.status == MAD_STATUS_EOS) {
            if (eos)
                *eos = 1;
        }
        return 0;
    }
    if (resp.width <= 0 || resp.height <= 0 || resp.bytes == 0u ||
        resp.bytes > (8u * 1024u * 1024u) || resp.shm_id <= 0) {
        if (resp.shm_id > 0)
            (void)delta_shm_destroy(resp.shm_id);
        return 0;
    }
    if (resp.bytes != (uint32_t)resp.width * (uint32_t)resp.height * 4u) {
        if (resp.shm_id > 0)
            (void)delta_shm_destroy(resp.shm_id);
        return 0;
    }
    shm = delta_shm_attach(resp.shm_id);
    if (!shm) {
        (void)delta_shm_destroy(resp.shm_id);
        return 0;
    }
    pixels = (uint32_t *)delta_alloc(resp.bytes);
    if (!pixels) {
        (void)delta_shm_detach(shm);
        (void)delta_shm_destroy(resp.shm_id);
        return 0;
    }
    mad_copy(pixels, shm, resp.bytes);
    (void)delta_shm_detach(shm);
    (void)delta_shm_destroy(resp.shm_id);
    out->width = resp.width;
    out->height = resp.height;
    out->pixels = pixels;
    out->time_ms = resp.frame_time_ms;
    out->index = resp.frame_index;
    return 1;
}

int mad_fetch_audio(int handle, int16_t **pcm_out, uint32_t *frames_out,
                    uint32_t *rate_out, uint32_t *channels_out)
{
    mad_request_t req;
    mad_response_t resp;
    void *shm;
    int16_t *pcm;

    if (!pcm_out || handle <= 0)
        return 0;
    *pcm_out = 0;
    if (frames_out)
        *frames_out = 0u;
    if (rate_out)
        *rate_out = 0u;
    if (channels_out)
        *channels_out = 0u;
    mad_zero(&req, (unsigned)sizeof(req));
    req.op = MAD_OP_AUDIO;
    req.handle = handle;
    if (!mad_call(&req, &resp))
        return 0;
    if (resp.bytes == 0u || resp.bytes > (8u * 1024u * 1024u) ||
        resp.shm_id <= 0) {
        if (resp.shm_id > 0)
            (void)delta_shm_destroy(resp.shm_id);
        return 0;
    }
    shm = delta_shm_attach(resp.shm_id);
    if (!shm) {
        (void)delta_shm_destroy(resp.shm_id);
        return 0;
    }
    pcm = (int16_t *)delta_alloc(resp.bytes);
    if (!pcm) {
        (void)delta_shm_detach(shm);
        (void)delta_shm_destroy(resp.shm_id);
        return 0;
    }
    mad_copy(pcm, shm, resp.bytes);
    (void)delta_shm_detach(shm);
    (void)delta_shm_destroy(resp.shm_id);
    *pcm_out = pcm;
    if (frames_out)
        *frames_out = resp.audio_frames;
    if (rate_out)
        *rate_out = (uint32_t)resp.audio_rate;
    if (channels_out)
        *channels_out = (uint32_t)resp.audio_channels;
    return 1;
}

int mad_seek(int handle, uint32_t time_ms)
{
    mad_request_t req;
    mad_response_t resp;
    if (handle <= 0)
        return 0;
    mad_zero(&req, (unsigned)sizeof(req));
    req.op = MAD_OP_SEEK;
    req.handle = handle;
    req.arg = time_ms;
    return mad_call(&req, &resp) ? 1 : 0;
}

void mad_close(int handle)
{
    mad_request_t req;
    mad_response_t resp;
    if (handle <= 0)
        return;
    mad_zero(&req, (unsigned)sizeof(req));
    req.op = MAD_OP_CLOSE;
    req.handle = handle;
    (void)mad_call(&req, &resp);
}

static int mad_ci_ends(const char *s, const char *suf)
{
    unsigned a, b, i;
    if (!s || !suf)
        return 0;
    a = 0u;
    while (s[a])
        a++;
    b = 0u;
    while (suf[b])
        b++;
    if (b > a)
        return 0;
    for (i = 0u; i < b; i++) {
        char c = s[a - b + i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + 32);
        if (c != suf[i])
            return 0;
    }
    return 1;
}

int mad_is_video_path(const char *path)
{
    return mad_ci_ends(path, ".mpg") || mad_ci_ends(path, ".mpeg") ||
           mad_ci_ends(path, ".mpe");
}
