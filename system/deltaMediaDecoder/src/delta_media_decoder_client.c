/* delta_media_decoder_client.c — клиентская часть deltaMediaDecoder.
 * Работает поверх DeltaOS mailbox IPC (SYS_DELTA_IPC_SEND/RECV_FROM) и
 * разделяемой памяти (SYS_SHM_ATTACH/DETACH/DESTROY). */
#include "delta_media_decoder.h"

#include "libdelta.h"

static void dmd_client_zero(void *dst, unsigned n)
{
    unsigned char *p = (unsigned char *)dst;
    while (n--)
        *p++ = 0;
}

static void dmd_client_copy(void *dst, const void *src, unsigned n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--)
        *d++ = *s++;
}

static unsigned dmd_client_len(const char *s)
{
    unsigned n = 0;
    while (s && s[n])
        n++;
    return n;
}

static int dmd_client_eq_nocase(const char *s, const char *lit)
{
    unsigned i = 0;
    while (lit[i]) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + 32);
        if (c != lit[i])
            return 0;
        i++;
    }
    return s[i] == '\0';
}

const char *dmd_decoder_name(unsigned kind)
{
    switch (kind) {
    case DMD_KIND_PNG: return "decoders-png.elf";
    case DMD_KIND_ICO: return "decoders-ico.elf";
    case DMD_KIND_SVG: return "decoders-svg.elf";
    case DMD_KIND_JPG: return "decoders-jpg.elf";
    default: return 0;
    }
}

unsigned dmd_kind_from_path(const char *path)
{
    const char *dot = 0;
    unsigned i = 0;
    if (!path)
        return 0;
    while (path[i]) {
        if (path[i] == '.')
            dot = path + i + 1;
        i++;
    }
    if (!dot)
        return 0;
    if (dmd_client_eq_nocase(dot, "png")) return DMD_KIND_PNG;
    if (dmd_client_eq_nocase(dot, "ico")) return DMD_KIND_ICO;
    if (dmd_client_eq_nocase(dot, "svg")) return DMD_KIND_SVG;
    if (dmd_client_eq_nocase(dot, "jpg") ||
        dmd_client_eq_nocase(dot, "jpeg")) return DMD_KIND_JPG;
    return 0;
}

static int dmd_wait_response(dmd_response_t *resp)
{
    unsigned attempt;
    /* Не блокируем UI на 5 секунд, если сервис-декодер не запущен или
     * завис: через ~200 мс res_load_image переходит к локальному кодеку. */
    for (attempt = 0; attempt < 20u; attempt++) {
        int from = 0;
        int n = delta_ipc_recv_from(DMD_IPC_RESP, resp,
                                    (unsigned)sizeof(*resp), &from);
        if (n == (int)sizeof(*resp))
            return 1;
        if (delta_ipc_wait(DMD_IPC_RESP, 10u) <= 0)
            continue;
    }
    return 0;
}

int dmd_decode_file(unsigned kind, const char *path, res_image_t *out)
{
    const char *name = dmd_decoder_name(kind);
    dmd_request_t req;
    dmd_response_t resp;
    unsigned path_len;
    int pid;
    unsigned char *pixels;
    void *shm;
    int shm_id;

    if (!name || !path || !out || !path[0])
        return 0;
    pid = delta_find_process(name);
    if (pid <= 0)
        return 0;

    dmd_client_zero(&req, (unsigned)sizeof(req));
    req.magic = DMD_REQ_MAGIC;
    req.version = (uint16_t)DMD_PROTO_VERSION;
    req.kind = (uint16_t)kind;
    req.op = DMD_OP_FILE;
    path_len = dmd_client_len(path);
    if (path_len >= DMD_PATH_MAX)
        return 0;
    dmd_client_copy(req.path, path, path_len + 1u);

    if (delta_ipc_send(pid, DMD_IPC_REQ, &req, (unsigned)sizeof(req)) != 0)
        return 0;

    dmd_client_zero(&resp, (unsigned)sizeof(resp));
    if (!dmd_wait_response(&resp))
        return 0;
    if (resp.magic != DMD_RESP_MAGIC ||
        resp.status != DMD_STATUS_OK ||
        resp.width <= 0 || resp.height <= 0 ||
        resp.bytes == 0 || resp.bytes > (64u * 1024u * 1024u) ||
        resp.shm_id <= 0)
        return 0;

    if (resp.bytes != (uint32_t)resp.width * (uint32_t)resp.height * 4u)
        return 0;

    shm_id = resp.shm_id;
    shm = delta_shm_attach(shm_id);
    if (!shm) {
        (void)delta_shm_destroy(shm_id);
        return 0;
    }
    pixels = (unsigned char *)delta_alloc(resp.bytes);
    if (!pixels) {
        (void)delta_shm_detach(shm);
        (void)delta_shm_destroy(shm_id);
        return 0;
    }
    dmd_client_copy(pixels, shm, resp.bytes);
    (void)delta_shm_detach(shm);
    (void)delta_shm_destroy(shm_id);

    dmd_client_zero(out, (unsigned)sizeof(*out));
    out->width = (int)resp.width;
    out->height = (int)resp.height;
    out->pixels = (uint32_t *)pixels;
    out->hot_x = (int)resp.hot_x;
    out->hot_y = (int)resp.hot_y;
    out->is_animated = 0;
    out->frame_count = 0;
    out->frame_index = 0;
    out->frame_delay_ms = 0;
    out->frame_last_ms = 0;
    out->anim_pixels = 0;
    return 1;
}
