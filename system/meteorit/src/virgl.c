/* system/meteorit/src/virgl.c — клиентский virgl-бэкенд DGL/meteoritGL.
 *
 * Кодирует virgl command stream (surface, framebuffer state, viewport,
 * clear, draw_vbo) и доставляет его драйверу virtio-gpu через IPC
 * (kernel/gpu3d_rpc.h). L2.5: рендер-цель и командный буфер размещаются в
 * shm-сегментах клиента; драйвер привязывает их как backing ресурса
 * virtio-gpu (ATTACH_BACKING), поэтому transfer/submit идут без чанков
 * 472 байта (legacy-путь сохранён как fallback). При недоступности HW все
 * функции — no-op, DGL рисует программно как раньше. */
#include "meteorit/virgl.h"
#include "kernel/gpu3d_rpc.h"

#ifdef DGL_HOST_TEST

#include <string.h>

int mt_virgl_init(mt_virgl_backend_t *vb, uint32_t width, uint32_t height,
                  uint32_t format)
{
    (void)width; (void)height; (void)format;
    if (vb) memset(vb, 0, sizeof(*vb));
    return 0;
}
void mt_virgl_destroy(mt_virgl_backend_t *vb) { (void)vb; }
int mt_virgl_flush_stream(mt_virgl_backend_t *vb) { (void)vb; return 0; }
int mt_virgl_clear(mt_virgl_backend_t *vb, uint32_t mask, float r, float g,
                   float b, float a, float depth)
{
    (void)vb; (void)mask; (void)r; (void)g; (void)b; (void)a; (void)depth;
    return 0;
}
int mt_virgl_set_fb(mt_virgl_backend_t *vb) { (void)vb; return 0; }
int mt_virgl_viewport(mt_virgl_backend_t *vb, int32_t x, int32_t y,
                      uint32_t w, uint32_t h)
{
    (void)vb; (void)x; (void)y; (void)w; (void)h;
    return 0;
}
int mt_virgl_draw_vbo(mt_virgl_backend_t *vb, uint32_t mode,
                      uint32_t start, uint32_t count)
{
    (void)vb; (void)mode; (void)start; (void)count;
    return 0;
}
int mt_virgl_upload(mt_virgl_backend_t *vb) { (void)vb; return 0; }
int mt_virgl_readback(mt_virgl_backend_t *vb) { (void)vb; return -1; }
int mt_virgl_wait_fence(mt_virgl_backend_t *vb, uint32_t fence_id)
{
    (void)vb; (void)fence_id;
    return 0;
}
int mt_virgl_present(mt_virgl_backend_t *vb, const void *pixels,
                     uint32_t width, uint32_t height, uint32_t format)
{
    (void)vb; (void)pixels; (void)width; (void)height; (void)format;
    return -1;
}
int mt_virgl_present_damage(mt_virgl_backend_t *vb, const void *pixels,
                            uint32_t width, uint32_t height, int32_t x,
                            int32_t y, uint32_t w, uint32_t h,
                            uint32_t format)
{
    (void)vb; (void)pixels; (void)width; (void)height; (void)x; (void)y;
    (void)w; (void)h; (void)format;
    return -1;
}
uint32_t mt_virgl_virtio_res(const mt_virgl_backend_t *vb)
{
    (void)vb;
    return 0u;
}

#else /* !DGL_HOST_TEST */

#include "libdelta.h"
#include <string.h>

/* virgl_protocol.h (virglrenderer/Mesa): заголовок команды —
 * (cmd) | (obj << 8) | (payload_dwords << 16), затем payload_dwords. */
#define VIRGL_CCMD_NOP                   0u
#define VIRGL_CCMD_CREATE_OBJECT         1u
#define VIRGL_CCMD_BIND_OBJECT           2u
#define VIRGL_CCMD_DESTROY_OBJECT        3u
#define VIRGL_CCMD_SET_VIEWPORT_STATE    4u
#define VIRGL_CCMD_SET_FRAMEBUFFER_STATE 5u
#define VIRGL_CCMD_SET_VERTEX_BUFFERS    6u
#define VIRGL_CCMD_CLEAR                 7u
#define VIRGL_CCMD_DRAW_VBO              8u

#define VIRGL_OBJECT_SURFACE             8u

#define VIRGL_OBJ_CLEAR_SIZE             8u
#define VIRGL_SET_FB_SIZE                3u
#define VIRGL_SET_VIEWPORT_SIZE          7u
#define VIRGL_DRAW_VBO_SIZE              12u
#define VIRGL_OBJ_SURFACE_SIZE           5u

#define VIRGL_FORMAT_B8G8R8A8_UNORM      1u

static uint32_t *vc_buf(mt_virgl_backend_t *vb)
{
    return vb->cmd ? vb->cmd : vb->stream;
}

static uint32_t vc_cap(const mt_virgl_backend_t *vb)
{
    return vb->cmd ? vb->cmd_cap : MTRY_VIRGL_MAX_STREAM;
}

static uint32_t vc_float_bits(float f)
{
    uint32_t u = 0u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static void vc_double_words(double d, uint32_t *lo, uint32_t *hi)
{
    uint64_t u = 0u;
    memcpy(&u, &d, sizeof(u));
    *lo = (uint32_t)u;
    *hi = (uint32_t)(u >> 32);
}

static void vc_push(mt_virgl_backend_t *vb, uint32_t word)
{
    if (!vb || vb->stream_len >= vc_cap(vb))
        return;
    vc_buf(vb)[vb->stream_len++] = word;
}

static void vc_cmd(mt_virgl_backend_t *vb, uint32_t cmd, uint32_t obj,
                   uint32_t payload_dwords)
{
    uint32_t hdr = (cmd & 0xFFu) | ((obj & 0xFFu) << 8) |
                   ((payload_dwords & 0xFFFFu) << 16);
    vc_push(vb, hdr);
}

static int vc_room(mt_virgl_backend_t *vb, uint32_t dwords)
{
    if (!vb || !vb->hw)
        return 0;
    if (vb->stream_len + dwords > vc_cap(vb)) {
        (void)mt_virgl_flush_stream(vb);
        if (vb->stream_len + dwords > vc_cap(vb)) {
            vb->dropped++;
            return 0;
        }
    }
    return 1;
}

/* ------------------------------- RPC ----------------------------------- */

static int virgl_find_driver(void)
{
    int pid = delta_find_process(GPU3D_RPC_DRIVER_NAME);
    if (pid <= 0)
        pid = delta_find_process(GPU3D_RPC_DRIVER_ALT);
    return pid;
}

static int virgl_rpc(int pid, uint32_t op, const uint32_t args[6],
                     const void *payload, uint32_t plen,
                     gpu3d_rpc_response_t *resp)
{
    gpu3d_rpc_request_t req;
    uint32_t seq;
    unsigned i;
    uint8_t buf[GPU3D_RPC_MSG_MAX];
    int n;
    const gpu3d_rpc_response_t *r;

    if (pid <= 0)
        return -1;
    if (plen > GPU3D_RPC_DATA_MAX)
        plen = GPU3D_RPC_DATA_MAX;
    memset(&req, 0, sizeof(req));
    seq = (uint32_t)delta_uptime_ms();
    if (seq == 0u)
        seq = 1u;
    req.seq = seq;
    req.op = op;
    req.pid = 0u;
    for (i = 0u; i < 6u; i++)
        req.args[i] = args ? args[i] : 0u;
    req.len = plen;
    if (plen && payload)
        memcpy(req.data, payload, plen);
    if (delta_ipc_send(pid, GPU3D_RPC_REQ_TYPE, &req, sizeof(req)) != 0)
        return -1;
    if (!resp)
        return 0;
    if (delta_ipc_wait(GPU3D_RPC_RESP_TYPE, 2000) <= 0)
        return -1;
    n = delta_ipc_recv(GPU3D_RPC_RESP_TYPE, buf, sizeof(buf));
    if (n < (int)sizeof(gpu3d_rpc_response_t))
        return -1;
    r = (const gpu3d_rpc_response_t *)buf;
    if (r->seq != seq)
        return -1;
    *resp = *r;
    return r->status == 0 ? 0 : -1;
}

static uint32_t virgl_resp_u32(const gpu3d_rpc_response_t *r)
{
    if (!r || r->len < 4u)
        return 0u;
    return (uint32_t)r->data[0] | ((uint32_t)r->data[1] << 8) |
           ((uint32_t)r->data[2] << 16) | ((uint32_t)r->data[3] << 24);
}

static int svga3_find_driver(void)
{
    int pid = delta_find_process("vboxvideo.drv");
    if (pid <= 0)
        pid = delta_find_process("vboxvideo");
    return pid;
}

static int mt_svga3_try_init(mt_virgl_backend_t *vb, uint32_t width,
                             uint32_t height, uint32_t format)
{
    gpu3d_rpc_response_t resp;
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    uint32_t bytes;
    int pid, sid;
    uint8_t *virt;

    if (!vb || width == 0u || height == 0u)
        return 0;
    pid = svga3_find_driver();
    if (pid <= 0)
        return 0;
    if (virgl_rpc(pid, GPU3D_RPC_OP_SVGA3_INFO, args, 0, 0, &resp) != 0 ||
        resp.value == 0u || resp.len < 8u)
        return 0;
    bytes = width * height * 4u;
    sid = (int)delta_shm_create(0u, bytes);
    if (sid <= 0)
        return 0;
    virt = (uint8_t *)delta_shm_attach(sid);
    if (!virt) {
        (void)delta_shm_destroy(sid);
        return 0;
    }
    memset(virt, 0, bytes);
    vb->present = 1u;
    vb->hw = 1u;
    vb->svga3 = 1u;
    vb->width = width;
    vb->height = height;
    vb->format = format ? format : GPU3D_FMT_B8G8R8A8_UNORM;
    vb->svga3_shm_id = (uint32_t)sid;
    vb->svga3_shm_virt = virt;
    vb->svga3_shm_size = bytes;
    return 1;
}

static void virgl_cleanup(mt_virgl_backend_t *vb)
{
    if (!vb)
        return;
    if (vb->svga3_shm_virt) {
        (void)delta_shm_detach(vb->svga3_shm_virt);
        vb->svga3_shm_virt = 0;
    }
    if (vb->svga3_shm_id) {
        (void)delta_shm_destroy((int)vb->svga3_shm_id);
        vb->svga3_shm_id = 0u;
    }
    vb->svga3 = 0u;
    if (vb->cmd_virt) {
        (void)delta_shm_detach(vb->cmd_virt);
        vb->cmd_virt = 0;
    }
    if (vb->cmd_shm_id) {
        (void)delta_shm_destroy((int)vb->cmd_shm_id);
        vb->cmd_shm_id = 0u;
    }
    vb->cmd = 0;
    vb->cmd_cap = 0u;
    if (vb->shm_virt) {
        (void)delta_shm_detach(vb->shm_virt);
        vb->shm_virt = 0;
    }
    if (vb->shm_id) {
        (void)delta_shm_destroy((int)vb->shm_id);
        vb->shm_id = 0u;
    }
    vb->stream_len = 0u;
    vb->hw = 0u;
    vb->res_id = 0u;
    vb->virtio_res_id = 0u;
}

/* --------------------------- virgl API ---------------------------------- */

int mt_virgl_init(mt_virgl_backend_t *vb, uint32_t width, uint32_t height,
                  uint32_t format)
{
    gpu3d_rpc_response_t resp;
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    const gpu3d_info_t *info;
    int pid;
    uint32_t bytes;

    if (!vb || width == 0u || height == 0u || width > 4096u ||
        height > 2160u)
        return 0;
    memset(vb, 0, sizeof(*vb));
    pid = virgl_find_driver();
    if (pid <= 0) {
        if (mt_svga3_try_init(vb, width, height, format))
            return 1;
        return 0;
    }
    vb->present = 1u;
    if (virgl_rpc(pid, GPU3D_RPC_OP_INFO, args, 0, 0, &resp) != 0 ||
        resp.len < sizeof(gpu3d_info_t)) {
        vb->present = 0u;
        if (mt_svga3_try_init(vb, width, height, format))
            return 1;
        return 0;
    }
    info = (const gpu3d_info_t *)resp.data;
    if (!info->present || !info->virgl) {
        vb->present = 0u;
        if (mt_svga3_try_init(vb, width, height, format))
            return 1;
        return 0;
    }
    vb->width = width;
    vb->height = height;
    vb->format = format ? format : GPU3D_FMT_B8G8R8A8_UNORM;
    bytes = width * height * 4u;
    /* 1. shm-рендер-цель (zero-copy backing в virtio-gpu). */
    if (info->shm && bytes <= (uint32_t)(info->max_shm_pages * 4096u)) {
        int sid = (int)delta_shm_create(0u, bytes);
        if (sid > 0) {
            uint8_t *virt = (uint8_t *)delta_shm_attach(sid);
            if (virt) {
                memset(virt, 0, bytes);
                args[0] = (uint32_t)sid;
                args[1] = 0u;
                args[2] = bytes;
                args[3] = width;
                args[4] = height;
                args[5] = GPU3D_SHM_MODE_3D;
                if (virgl_rpc(pid, GPU3D_RPC_OP_CREATE_SHM, args, 0, 0,
                              &resp) == 0 && resp.value != 0u) {
                    vb->res_id = resp.value;
                    vb->virtio_res_id = virgl_resp_u32(&resp);
                    vb->shm_id = (uint32_t)sid;
                    vb->shm_virt = virt;
                    vb->shm_size = bytes;
                    vb->hw = 1u;
                } else {
                    (void)delta_shm_detach(virt);
                    (void)delta_shm_destroy(sid);
                }
            } else {
                (void)delta_shm_destroy(sid);
            }
        }
    }
    /* 2. Legacy 3D-ресурс в DMA-памяти драйвера. */
    if (!vb->hw) {
        args[0] = width;
        args[1] = height;
        args[2] = vb->format;
        args[3] = GPU3D_BIND_RENDER_TARGET | GPU3D_BIND_SCANOUT;
        if (virgl_rpc(pid, GPU3D_RPC_OP_CREATE, args, 0, 0, &resp) != 0 ||
            resp.value == 0u) {
            vb->present = 0u;
            if (mt_svga3_try_init(vb, width, height, format))
                return 1;
            return 0;
        }
        vb->res_id = resp.value;
        vb->virtio_res_id = virgl_resp_u32(&resp);
        if (!vb->virtio_res_id)
            vb->virtio_res_id = vb->res_id;
        vb->hw = 1u;
    }
    /* 3. Командный буфер в shm (больше 472 байт IPC). */
    {
        int cid = (int)delta_shm_create(0u, MTRY_VIRGL_CMD_BYTES);
        if (cid > 0) {
            uint8_t *cv = (uint8_t *)delta_shm_attach(cid);
            if (cv) {
                vb->cmd_shm_id = (uint32_t)cid;
                vb->cmd_virt = cv;
                vb->cmd = (uint32_t *)cv;
                vb->cmd_cap = MTRY_VIRGL_CMD_BYTES / 4u;
            } else {
                (void)delta_shm_destroy(cid);
            }
        }
    }
    vb->stream_len = 0u;
    /* Начальное состояние: surface (handle 1) + framebuffer + viewport. */
    if (!vc_room(vb, 1u + VIRGL_OBJ_SURFACE_SIZE))
        goto fail;
    vc_cmd(vb, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE,
           VIRGL_OBJ_SURFACE_SIZE);
    vc_push(vb, 1u);                      /* surface handle */
    vc_push(vb, vb->virtio_res_id);       /* host resource handle */
    vc_push(vb, VIRGL_FORMAT_B8G8R8A8_UNORM);
    vc_push(vb, 0u);                      /* texture level */
    vc_push(vb, 0u);                      /* texture layers */
    if (mt_virgl_set_fb(vb) != 0)
        goto fail;
    if (mt_virgl_viewport(vb, 0, 0, width, height) != 0)
        goto fail;
    if (mt_virgl_flush_stream(vb) != 0)
        goto fail;
    return 1;
fail:
    if (vb->res_id) {
        args[0] = vb->res_id;
        args[1] = 0u; args[2] = 0u; args[3] = 0u; args[4] = 0u; args[5] = 0u;
        (void)virgl_rpc(pid, GPU3D_RPC_OP_DESTROY, args, 0, 0, 0);
    }
    virgl_cleanup(vb);
    return 0;
}

void mt_virgl_destroy(mt_virgl_backend_t *vb)
{
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    gpu3d_rpc_response_t resp;
    int pid;
    if (!vb)
        return;
    if (vb->svga3) {
        virgl_cleanup(vb);
        return;
    }
    pid = virgl_find_driver();
    if (pid > 0 && vb->res_id) {
        args[0] = vb->res_id;
        (void)virgl_rpc(pid, GPU3D_RPC_OP_DESTROY, args, 0, 0, &resp);
    }
    virgl_cleanup(vb);
}

int mt_virgl_flush_stream(mt_virgl_backend_t *vb)
{
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    gpu3d_rpc_response_t resp;
    int pid;
    uint32_t len, fence;

    if (!vb || !vb->hw || vb->stream_len == 0u)
        return 0;
    if (vb->svga3) {
        vb->stream_len = 0u;
        return 0;
    }
    pid = virgl_find_driver();
    if (pid <= 0) {
        vb->stream_len = 0u;
        vb->dropped++;
        return -1;
    }
    len = vb->stream_len * 4u;
    fence = ++vb->fence_seq;
    if (vb->cmd_shm_id && vb->cmd_virt) {
        args[0] = vb->cmd_shm_id;
        args[1] = 0u;
        args[2] = len;
        args[3] = GPU3D_CTX_VIRGL;
        args[4] = fence;
        if (virgl_rpc(pid, GPU3D_RPC_OP_SUBMIT_SHM, args, 0, 0,
                      &resp) == 0) {
            vb->last_fence = resp.value ? resp.value : fence;
            vb->stream_len = 0u;
            vb->submitted++;
            return 0;
        }
        /* Fallback: старый SUBMIT с чанком до 472 байт. */
        if (len <= GPU3D_RPC_DATA_MAX) {
            uint32_t largs[6] = { GPU3D_CTX_VIRGL, fence, 0u, 0u, 0u, 0u };
            if (virgl_rpc(pid, GPU3D_RPC_OP_SUBMIT, largs, vb->cmd, len,
                          &resp) == 0) {
                vb->last_fence = resp.value ? resp.value : fence;
                vb->stream_len = 0u;
                vb->submitted++;
                return 0;
            }
        }
    } else {
        if (len > GPU3D_RPC_DATA_MAX) {
            vb->stream_len = 0u;
            vb->dropped++;
            return -1;
        }
        args[0] = GPU3D_CTX_VIRGL;
        args[1] = fence;
        if (virgl_rpc(pid, GPU3D_RPC_OP_SUBMIT, args, vb->stream, len,
                      &resp) == 0) {
            vb->last_fence = resp.value ? resp.value : fence;
            vb->stream_len = 0u;
            vb->submitted++;
            return 0;
        }
    }
    vb->stream_len = 0u;
    vb->dropped++;
    return -1;
}

int mt_virgl_set_fb(mt_virgl_backend_t *vb)
{
    if (vb && vb->svga3)
        return 0;
    if (!vc_room(vb, 1u + VIRGL_SET_FB_SIZE))
        return -1;
    vc_cmd(vb, VIRGL_CCMD_SET_FRAMEBUFFER_STATE, 0u, VIRGL_SET_FB_SIZE);
    vc_push(vb, 1u); /* nr_cbufs */
    vc_push(vb, 0u); /* nr_zsuf */
    vc_push(vb, 1u); /* cbuf[0] = surface handle */
    return 0;
}

int mt_virgl_clear(mt_virgl_backend_t *vb, uint32_t mask, float r, float g,
                   float b, float a, float depth)
{
    uint32_t dmask = 0u;
    uint32_t dlo = 0u, dhi = 0u;

    if (vb && vb->svga3)
        return 0;
    if (!vc_room(vb, 1u + VIRGL_OBJ_CLEAR_SIZE))
        return -1;
    if (mask & 0x4000u) /* GL_COLOR_BUFFER_BIT */
        dmask |= 1u;
    if (mask & 0x0100u) /* GL_DEPTH_BUFFER_BIT */
        dmask |= 2u;
    if (mask & 0x0400u) /* GL_STENCIL_BUFFER_BIT */
        dmask |= 4u;
    vc_double_words((double)depth, &dlo, &dhi);
    vc_cmd(vb, VIRGL_CCMD_CLEAR, 0u, VIRGL_OBJ_CLEAR_SIZE);
    vc_push(vb, dmask);
    vc_push(vb, vc_float_bits(r));
    vc_push(vb, vc_float_bits(g));
    vc_push(vb, vc_float_bits(b));
    vc_push(vb, vc_float_bits(a));
    vc_push(vb, dlo);
    vc_push(vb, dhi);
    vc_push(vb, 0u); /* stencil */
    return 0;
}

int mt_virgl_viewport(mt_virgl_backend_t *vb, int32_t x, int32_t y,
                      uint32_t w, uint32_t h)
{
    float fw = (float)w, fh = (float)h;
    if (vb && vb->svga3)
        return 0;
    if (!vc_room(vb, 1u + VIRGL_SET_VIEWPORT_SIZE))
        return -1;
    vc_cmd(vb, VIRGL_CCMD_SET_VIEWPORT_STATE, 0u, VIRGL_SET_VIEWPORT_SIZE);
    vc_push(vb, 0u); /* start slot */
    vc_push(vb, vc_float_bits(fw * 0.5f));
    vc_push(vb, vc_float_bits(fh * 0.5f));
    vc_push(vb, vc_float_bits(0.5f));
    vc_push(vb, vc_float_bits((float)x + fw * 0.5f));
    vc_push(vb, vc_float_bits((float)y + fh * 0.5f));
    vc_push(vb, vc_float_bits(0.5f));
    return 0;
}

int mt_virgl_draw_vbo(mt_virgl_backend_t *vb, uint32_t mode,
                      uint32_t start, uint32_t count)
{
    if (vb && vb->svga3)
        return 0;
    if (!vc_room(vb, 1u + VIRGL_DRAW_VBO_SIZE))
        return -1;
    vc_cmd(vb, VIRGL_CCMD_DRAW_VBO, 0u, VIRGL_DRAW_VBO_SIZE);
    vc_push(vb, start);
    vc_push(vb, count);
    vc_push(vb, mode);
    vc_push(vb, 0u); /* indexed */
    vc_push(vb, 1u); /* instance_count */
    vc_push(vb, 0u); /* index_bias */
    vc_push(vb, 0u); /* start_instance */
    vc_push(vb, 0u); /* primitive_restart */
    vc_push(vb, 0u); /* restart_index */
    vc_push(vb, 0u); /* min_index */
    vc_push(vb, 0u); /* max_index */
    vc_push(vb, 0u); /* count_from_so */
    return 0;
}

int mt_virgl_upload(mt_virgl_backend_t *vb)
{
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    gpu3d_rpc_response_t resp;
    int pid;

    if (!vb || !vb->hw)
        return -1;
    if (vb->svga3)
        return 0;
    pid = virgl_find_driver();
    if (pid <= 0)
        return -1;
    if (mt_virgl_flush_stream(vb) != 0)
        return -1;
    args[0] = vb->res_id;
    if (virgl_rpc(pid, GPU3D_RPC_OP_FLUSH, args, 0, 0, &resp) != 0) {
        delta_serial_print("VIRGL: upload flush failed\n");
        return -1;
    }
    return 0;
}

int mt_virgl_readback(mt_virgl_backend_t *vb)
{
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    gpu3d_rpc_response_t resp;
    int pid;

    if (!vb || !vb->hw || !vb->shm_virt)
        return -1;
    if (vb->svga3)
        return 0;
    pid = virgl_find_driver();
    if (pid <= 0)
        return -1;
    if (mt_virgl_flush_stream(vb) != 0)
        return -1;
    args[0] = vb->res_id;
    args[1] = 0u; /* from_host */
    if (virgl_rpc(pid, GPU3D_RPC_OP_TRANSFER, args, 0, 0, &resp) != 0) {
        delta_serial_print("VIRGL: readback transfer failed\n");
        return -1;
    }
    vb->readbacks++;
    return 0;
}

int mt_virgl_wait_fence(mt_virgl_backend_t *vb, uint32_t fence_id)
{
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    gpu3d_rpc_response_t resp;
    int pid;
    uint32_t want;

    if (!vb || !vb->hw)
        return -1;
    if (vb->svga3)
        return 0;
    want = fence_id ? fence_id : vb->last_fence;
    if (!want)
        return 0;
    pid = virgl_find_driver();
    if (pid <= 0)
        return -1;
    args[0] = want;
    args[1] = 1000u;
    return virgl_rpc(pid, GPU3D_RPC_OP_FENCE_WAIT, args, 0, 0, &resp);
}

int mt_virgl_present(mt_virgl_backend_t *vb, const void *pixels,
                     uint32_t width, uint32_t height, uint32_t format)
{
    gpu3d_rpc_response_t resp;
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    uint32_t size, off;
    int pid;

    if (!vb || !vb->hw || !pixels || width == 0u || height == 0u)
        return -1;
    if (vb->svga3) {
        pid = svga3_find_driver();
        if (pid <= 0 || !vb->svga3_shm_virt)
            return -1;
        size = width * height * 4u;
        if (vb->svga3_shm_size < size)
            return -1;
        if (pixels != (const void *)vb->svga3_shm_virt)
            memcpy(vb->svga3_shm_virt, pixels, size);
        vb->width = width;
        vb->height = height;
        vb->format = format ? format : vb->format;
        args[0] = vb->svga3_shm_id;
        args[1] = 0u;
        args[2] = width;
        args[3] = height;
        args[4] = 0u;
        args[5] = 0u;
        if (virgl_rpc(pid, GPU3D_RPC_OP_SVGA3_PRESENT_SHM, args, 0, 0,
                      &resp) != 0) {
            delta_serial_print("SVGA3: present failed\n");
            return -1;
        }
        return 0;
    }
    pid = virgl_find_driver();
    if (pid <= 0)
        return -1;
    vb->width = width;
    vb->height = height;
    vb->format = format ? format : vb->format;
    (void)mt_virgl_flush_stream(vb);
    size = width * height * 4u;
    if (vb->shm_virt && vb->shm_size >= size) {
        if (pixels != (const void *)vb->shm_virt)
            memcpy(vb->shm_virt, pixels, size);
        args[0] = vb->res_id;
        if (virgl_rpc(pid, GPU3D_RPC_OP_FLUSH, args, 0, 0, &resp) != 0) {
            delta_serial_print("VIRGL: present flush failed\n");
            return -1;
        }
        args[0] = vb->res_id;
        args[1] = width;
        args[2] = height;
        if (virgl_rpc(pid, GPU3D_RPC_OP_SCANOUT, args, 0, 0, &resp) != 0) {
            delta_serial_print("VIRGL: present scanout failed\n");
            return -1;
        }
        return 0;
    }
    /* Legacy: чанки по 472 байта в DMA-ресурс драйвера. */
    off = 0u;
    while (off < size) {
        uint32_t chunk = size - off;
        if (chunk > GPU3D_RPC_DATA_MAX)
            chunk = GPU3D_RPC_DATA_MAX;
        args[0] = vb->res_id;
        args[1] = off;
        if (virgl_rpc(pid, GPU3D_RPC_OP_WRITE, args,
                      (const uint8_t *)pixels + off, chunk, &resp) != 0) {
            delta_serial_print("VIRGL: present write failed\n");
            return -1;
        }
        off += chunk;
    }
    args[0] = vb->res_id;
    if (virgl_rpc(pid, GPU3D_RPC_OP_FLUSH, args, 0, 0, &resp) != 0) {
        delta_serial_print("VIRGL: present flush failed\n");
        return -1;
    }
    args[0] = vb->res_id;
    args[1] = width;
    args[2] = height;
    if (virgl_rpc(pid, GPU3D_RPC_OP_SCANOUT, args, 0, 0, &resp) != 0) {
        delta_serial_print("VIRGL: present scanout failed\n");
        return -1;
    }
    return 0;
}

int mt_virgl_present_damage(mt_virgl_backend_t *vb, const void *pixels,
                            uint32_t width, uint32_t height, int32_t x,
                            int32_t y, uint32_t w, uint32_t h,
                            uint32_t format)
{
    gpu3d_rpc_response_t resp;
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    uint32_t row, pitch;
    int pid;

    if (!vb || !vb->hw || !pixels || width == 0u || height == 0u)
        return -1;
    if (!vb->svga3)
        return mt_virgl_present(vb, pixels, width, height, format);
    if (x < 0) {
        w += (uint32_t)(-x);
        x = 0;
    }
    if (y < 0) {
        h += (uint32_t)(-y);
        y = 0;
    }
    if ((uint32_t)x >= width || (uint32_t)y >= height)
        return 0;
    if (w > width - (uint32_t)x)
        w = width - (uint32_t)x;
    if (h > height - (uint32_t)y)
        h = height - (uint32_t)y;
    if (w == 0u || h == 0u)
        return 0;
    if ((uint64_t)width * height * 4u > vb->svga3_shm_size)
        return -1;
    pid = svga3_find_driver();
    if (pid <= 0 || !vb->svga3_shm_virt)
        return -1;
    pitch = width * 4u;
    for (row = 0u; row < h; row++) {
        uint32_t off = (uint32_t)(y + (int32_t)row) * pitch +
                       (uint32_t)x * 4u;
        memcpy(vb->svga3_shm_virt + off,
               (const uint8_t *)pixels + off, w * 4u);
    }
    vb->width = width;
    vb->height = height;
    vb->format = format ? format : vb->format;
    args[0] = vb->svga3_shm_id;
    args[1] = 0u;
    args[2] = ((uint32_t)x & 0xFFFFu) | (((uint32_t)y & 0xFFFFu) << 16);
    args[3] = (w & 0xFFFFu) | ((h & 0xFFFFu) << 16);
    args[4] = pitch;
    args[5] = 0u;
    if (virgl_rpc(pid, GPU3D_RPC_OP_SVGA3_PRESENT_RECT, args, 0, 0,
                  &resp) != 0) {
        delta_serial_print("SVGA3: damage present failed\n");
        return -1;
    }
    return 0;
}

uint32_t mt_virgl_virtio_res(const mt_virgl_backend_t *vb)
{
    return vb ? vb->virtio_res_id : 0u;
}

#endif /* DGL_HOST_TEST */
