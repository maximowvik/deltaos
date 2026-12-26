/* system/meteorit/src/virgl.c — клиентский virgl-бэкенд DGL/meteoritGL.
 *
 * Кодирует минимальный subset virgl command stream (clear, viewport,
 * framebuffer state, surface object, draw_vbo) и доставляет его драйверу
 * virtio-gpu через IPC (kernel/gpu3d_rpc.h). При недоступности HW все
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
int mt_virgl_present(mt_virgl_backend_t *vb, const void *pixels,
                     uint32_t width, uint32_t height, uint32_t format)
{
    (void)vb; (void)pixels; (void)width; (void)height; (void)format;
    return -1;
}

#else /* !DGL_HOST_TEST */

#include "libdelta.h"
#include <string.h>

/* virgl_protocol.h (Mesa/virglrenderer): заголовок команды —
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

#define VIRGL_CLEAR_SIZE                 8u
#define VIRGL_SET_FB_SIZE                3u
#define VIRGL_SET_VIEWPORT_SIZE          7u
#define VIRGL_DRAW_VBO_SIZE              12u
#define VIRGL_OBJ_SURFACE_SIZE           5u

#define VIRGL_FORMAT_B8G8R8A8_UNORM      1u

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
    if (!vb || vb->stream_len >= MTRY_VIRGL_MAX_STREAM)
        return;
    vb->stream[vb->stream_len++] = word;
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
    if (vb->stream_len + dwords > MTRY_VIRGL_MAX_STREAM) {
        (void)mt_virgl_flush_stream(vb);
        if (vb->stream_len + dwords > MTRY_VIRGL_MAX_STREAM) {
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

/* --------------------------- virgl API ---------------------------------- */

int mt_virgl_init(mt_virgl_backend_t *vb, uint32_t width, uint32_t height,
                  uint32_t format)
{
    gpu3d_rpc_response_t resp;
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    const gpu3d_info_t *info;
    int pid;

    if (!vb)
        return 0;
    memset(vb, 0, sizeof(*vb));
    pid = virgl_find_driver();
    if (pid <= 0)
        return 0;
    vb->present = 1u;
    if (virgl_rpc(pid, GPU3D_RPC_OP_INFO, args, 0, 0, &resp) != 0 ||
        resp.len < sizeof(gpu3d_info_t))
        return 0;
    info = (const gpu3d_info_t *)resp.data;
    if (!info->present || !info->virgl)
        return 0;
    vb->width = width;
    vb->height = height;
    vb->format = format ? format : GPU3D_FMT_B8G8R8A8_UNORM;
    args[0] = width;
    args[1] = height;
    args[2] = vb->format;
    args[3] = GPU3D_BIND_RENDER_TARGET | GPU3D_BIND_SCANOUT;
    if (virgl_rpc(pid, GPU3D_RPC_OP_CREATE, args, 0, 0, &resp) != 0 ||
        resp.value == 0u)
        return 0;
    vb->res_id = resp.value;
    vb->hw = 1u;

    /* Начальное состояние: surface object + framebuffer + viewport. */
    if (!vc_room(vb, 1u + VIRGL_OBJ_SURFACE_SIZE))
        return 0;
    vc_cmd(vb, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE,
           VIRGL_OBJ_SURFACE_SIZE);
    vc_push(vb, 1u);                  /* surface handle */
    vc_push(vb, vb->res_id);          /* resource handle */
    vc_push(vb, VIRGL_FORMAT_B8G8R8A8_UNORM);
    vc_push(vb, 0u);                  /* texture level */
    vc_push(vb, 0u);                  /* texture layers */
    (void)mt_virgl_set_fb(vb);
    (void)mt_virgl_viewport(vb, 0, 0, width, height);
    if (mt_virgl_flush_stream(vb) != 0) {
        vb->hw = 0u;
        return 0;
    }
    return 1;
}

void mt_virgl_destroy(mt_virgl_backend_t *vb)
{
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    gpu3d_rpc_response_t resp;
    int pid;
    if (!vb || !vb->hw)
        return;
    pid = virgl_find_driver();
    if (pid > 0 && vb->res_id) {
        args[0] = vb->res_id;
        (void)virgl_rpc(pid, GPU3D_RPC_OP_DESTROY, args, 0, 0, &resp);
    }
    vb->hw = 0u;
    vb->res_id = 0u;
}

int mt_virgl_flush_stream(mt_virgl_backend_t *vb)
{
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    gpu3d_rpc_response_t resp;
    int pid;

    if (!vb || !vb->hw || vb->stream_len == 0u)
        return 0;
    pid = virgl_find_driver();
    if (pid <= 0) {
        vb->stream_len = 0u;
        vb->dropped++;
        return -1;
    }
    if (virgl_rpc(pid, GPU3D_RPC_OP_SUBMIT, args, vb->stream,
                  vb->stream_len * 4u, &resp) != 0) {
        vb->stream_len = 0u;
        vb->dropped++;
        return -1;
    }
    vb->stream_len = 0u;
    vb->submitted++;
    return 0;
}

int mt_virgl_set_fb(mt_virgl_backend_t *vb)
{
    if (!vc_room(vb, 1u + VIRGL_SET_FB_SIZE))
        return 0;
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

    if (!vc_room(vb, 1u + VIRGL_CLEAR_SIZE))
        return 0;
    if (mask & 0x4000u) /* GL_COLOR_BUFFER_BIT */
        dmask |= 1u;
    if (mask & 0x0100u) /* GL_DEPTH_BUFFER_BIT */
        dmask |= 2u;
    if (mask & 0x0400u) /* GL_STENCIL_BUFFER_BIT */
        dmask |= 4u;
    vc_double_words((double)depth, &dlo, &dhi);
    vc_cmd(vb, VIRGL_CCMD_CLEAR, 0u, VIRGL_CLEAR_SIZE);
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
    if (!vc_room(vb, 1u + VIRGL_SET_VIEWPORT_SIZE))
        return 0;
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
    if (!vc_room(vb, 1u + VIRGL_DRAW_VBO_SIZE))
        return 0;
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

int mt_virgl_present(mt_virgl_backend_t *vb, const void *pixels,
                     uint32_t width, uint32_t height, uint32_t format)
{
    gpu3d_rpc_response_t resp;
    uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
    uint32_t size, off;
    int pid;

    if (!vb || !vb->hw || !pixels)
        return -1;
    pid = virgl_find_driver();
    if (pid <= 0)
        return -1;
    vb->width = width;
    vb->height = height;
    vb->format = format ? format : vb->format;
    (void)mt_virgl_flush_stream(vb);
    size = width * height * 4u;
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

#endif /* DGL_HOST_TEST */
