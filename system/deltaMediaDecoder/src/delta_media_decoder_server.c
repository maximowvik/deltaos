/* delta_media_decoder_server.c — серверная часть модульного ELF-декодера
 * deltaMediaDecoder. Каждый модуль (png/ico/svg/jpg) линкует только свою
 * точку входа res_decode_* (gc-sections убирает остальные форматы) и
 * обслуживает запросы DMD_IPC_REQ. */
#include "delta_media_decoder.h"

#include "libdelta.h"

static void dmd_server_zero(void *dst, unsigned n)
{
    unsigned char *p = (unsigned char *)dst;
    while (n--)
        *p++ = 0;
}

static void dmd_server_copy(void *dst, const void *src, unsigned n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--)
        *d++ = *s++;
}

static int dmd_read_file(const char *path, unsigned char **data,
                         unsigned *size_out)
{
    unsigned size = 0, got = 0;
    int is_dir = 0;
    unsigned char *buf;
    if (!path || !data || !size_out)
        return 0;
    if (!fs_stat(path, &size, &is_dir) || is_dir || size == 0u ||
        size > (64u * 1024u * 1024u))
        return 0;
    buf = (unsigned char *)delta_alloc(size);
    if (!buf)
        return 0;
    if (!fs_file_read(path, buf, size, &got) || got != size) {
        delta_free(buf);
        return 0;
    }
    *data = buf;
    *size_out = size;
    return 1;
}

static int dmd_local_decode(unsigned kind, const char *path, res_image_t *out)
{
    unsigned char *buf = 0;
    unsigned size = 0;
    int ok = 0;

    if (!out)
        return 0;
    dmd_server_zero(out, (unsigned)sizeof(*out));
    if (!dmd_read_file(path, &buf, &size))
        return 0;

    switch (kind) {
    case DMD_KIND_PNG:
        ok = res_decode_png_mem(buf, size, out);
        break;
    case DMD_KIND_JPG:
        ok = res_decode_jpeg_mem(buf, size, out);
        break;
    case DMD_KIND_ICO:
        ok = res_decode_ico_mem(buf, size, out, 0, 0);
        break;
    case DMD_KIND_SVG:
        ok = res_decode_svg_mem(buf, size, out);
        break;
    default:
        ok = 0;
        break;
    }
    delta_free(buf);
    if (!ok || !out->pixels || out->width <= 0 || out->height <= 0) {
        if (out->pixels)
            res_free_image(out);
        dmd_server_zero(out, (unsigned)sizeof(*out));
        return 0;
    }
    return 1;
}

int dmd_server_run(unsigned kind)
{
    const char *name = dmd_decoder_name(kind);
    if (!name)
        return 1;
    (void)delta_set_process_name(name);

    for (;;) {
        dmd_request_t req;
        dmd_response_t resp;
        int from = 0;
        int n = delta_ipc_recv_from(DMD_IPC_REQ, &req,
                                    (unsigned)sizeof(req), &from);
        if (n <= 0) {
            (void)delta_ipc_wait(DMD_IPC_REQ, 0u);
            continue;
        }
        dmd_server_zero(&resp, (unsigned)sizeof(resp));
        resp.magic = DMD_RESP_MAGIC;
        resp.status = DMD_STATUS_ERR;
        if (n == (int)sizeof(req))
            resp.reserved[0] = req.reserved;
        if (from <= 0 || n != (int)sizeof(req) ||
            req.magic != DMD_REQ_MAGIC ||
            req.version != (uint16_t)DMD_PROTO_VERSION ||
            req.kind != (uint16_t)kind) {
            if (from > 0)
                (void)delta_ipc_send(from, DMD_IPC_RESP, &resp,
                                     (unsigned)sizeof(resp));
            continue;
        }
        if (req.op != DMD_OP_FILE) {
            (void)delta_ipc_send(from, DMD_IPC_RESP, &resp,
                                 (unsigned)sizeof(resp));
            continue;
        }
        {
            char path[DMD_PATH_MAX + 1u];
            unsigned i;
            res_image_t img;
            for (i = 0; i < DMD_PATH_MAX && req.path[i]; i++)
                path[i] = req.path[i];
            path[i] = '\0';
            dmd_server_zero(&img, (unsigned)sizeof(img));
            if (dmd_local_decode(kind, path, &img)) {
                uint32_t bytes = (uint32_t)img.width *
                                 (uint32_t)img.height * 4u;
                int shm_id = delta_shm_create(0u, bytes);
                if (shm_id > 0) {
                    void *shm = delta_shm_attach(shm_id);
                    if (shm) {
                        dmd_server_copy(shm, img.pixels, bytes);
                        (void)delta_shm_detach(shm);
                        resp.status = DMD_STATUS_OK;
                        resp.width = img.width;
                        resp.height = img.height;
                        resp.hot_x = img.hot_x;
                        resp.hot_y = img.hot_y;
                        resp.bytes = bytes;
                        resp.shm_id = shm_id;
                    } else {
                        (void)delta_shm_destroy(shm_id);
                    }
                }
                res_free_image(&img);
            }
        }
        (void)delta_ipc_send(from, DMD_IPC_RESP, &resp,
                             (unsigned)sizeof(resp));
        if (resp.status != DMD_STATUS_OK && resp.shm_id > 0)
            (void)delta_shm_destroy(resp.shm_id);
    }
    return 0;
}
