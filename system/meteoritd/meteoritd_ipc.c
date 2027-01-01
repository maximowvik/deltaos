/* meteoritd_ipc.c — кодирование и транспорт компактных сообщений meteoritd. */

#include "meteoritd_ipc.h"

#include <stddef.h>
#include <string.h>

#ifndef METEORITD_HOST_TEST
#include "libdelta.h"
#endif

static uint32_t ipc_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void ipc_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

unsigned md_ipc_encode(const md_ipc_msg_t *m, void *buf, unsigned cap)
{
    uint8_t *p = (uint8_t *)buf;
    unsigned i;
    unsigned need;
    uint32_t dc;
    if (!m || !buf || m->magic != MD_IPC_MAGIC)
        return 0;
    dc = m->damage_count;
    if (dc > MD_IPC_MAX_DAMAGE)
        return 0;
    need = MD_IPC_WIRE_SIZE + dc * MD_IPC_DAMAGE_WIRE;
    if (cap < need)
        return 0;
    ipc_put32(p + 0, m->magic);
    p[4] = (uint8_t)(m->kind & 0xFFu);
    p[5] = (uint8_t)(m->kind >> 8);
    p[6] = (uint8_t)(m->op & 0xFFu);
    p[7] = (uint8_t)(m->op >> 8);
    ipc_put32(p + 8, (uint32_t)m->pid);
    ipc_put32(p + 12, m->seq);
    ipc_put32(p + 16, (uint32_t)m->status);
    ipc_put32(p + 20, m->generation);
    ipc_put32(p + 24, m->flags);
    ipc_put32(p + 28, dc);
    for (i = 0; i < 6u; i++)
        ipc_put32(p + 32u + i * 4u, m->v[i]);
    for (i = 0; i < dc; i++) {
        uint8_t *d = p + MD_IPC_WIRE_SIZE + i * MD_IPC_DAMAGE_WIRE;
        uint16_t ux = (uint16_t)(int16_t)m->damage[i][0];
        uint16_t uy = (uint16_t)(int16_t)m->damage[i][1];
        uint16_t uw = (uint16_t)(m->damage[i][2] & 0xFFFF);
        uint16_t uh = (uint16_t)(m->damage[i][3] & 0xFFFF);
        d[0] = (uint8_t)ux; d[1] = (uint8_t)(ux >> 8);
        d[2] = (uint8_t)uy; d[3] = (uint8_t)(uy >> 8);
        d[4] = (uint8_t)uw; d[5] = (uint8_t)(uw >> 8);
        d[6] = (uint8_t)uh; d[7] = (uint8_t)(uh >> 8);
    }
    return need;
}

int md_ipc_decode(const void *buf, unsigned len, md_ipc_msg_t *out)
{
    const uint8_t *p = (const uint8_t *)buf;
    unsigned i;
    if (!buf || !out || len < MD_IPC_WIRE_SIZE)
        return -1;
    out->magic = ipc_get32(p + 0);
    if (out->magic != MD_IPC_MAGIC)
        return -1;
    out->kind = (uint16_t)p[4] | ((uint16_t)p[5] << 8);
    out->op = (uint16_t)p[6] | ((uint16_t)p[7] << 8);
    if (out->kind < MD_IPC_KIND_REQ || out->kind > MD_IPC_KIND_EVENT)
        return -1;
    out->pid = (int32_t)ipc_get32(p + 8);
    out->seq = ipc_get32(p + 12);
    out->status = (int32_t)ipc_get32(p + 16);
    out->generation = ipc_get32(p + 20);
    out->flags = ipc_get32(p + 24);
    out->damage_count = ipc_get32(p + 28);
    if (out->damage_count > MD_IPC_MAX_DAMAGE ||
        len < MD_IPC_WIRE_SIZE + out->damage_count * MD_IPC_DAMAGE_WIRE)
        return -1;
    for (i = 0; i < 6u; i++)
        out->v[i] = ipc_get32(p + 32u + i * 4u);
    for (i = 0; i < out->damage_count; i++) {
        const uint8_t *d = p + MD_IPC_WIRE_SIZE + i * MD_IPC_DAMAGE_WIRE;
        out->damage[i][0] = (int16_t)((uint16_t)d[0] | ((uint16_t)d[1] << 8));
        out->damage[i][1] = (int16_t)((uint16_t)d[2] | ((uint16_t)d[3] << 8));
        out->damage[i][2] = (uint32_t)d[4] | ((uint32_t)d[5] << 8);
        out->damage[i][3] = (uint32_t)d[6] | ((uint32_t)d[7] << 8);
    }
    out->wire_version = MD_IPC_VERSION;
    return 0;
}

unsigned md_ipc_encode_v2(const md_ipc_msg_t *m, void *buf, unsigned cap)
{
    meteorit_wire_msg_t w;
    unsigned i;
    if (!m || !buf)
        return 0u;
    meteorit_wire_init(&w, (uint16_t)m->kind, m->op, m->pid, m->seq);
    w.generation = m->generation;
    w.status = m->status;
    w.flags = (uint16_t)(m->flags & 0xFFFFu);
    if (m->op == MD_OP_ABI_INFO && m->kind == MD_IPC_KIND_RESP) {
        if (!meteorit_wire_attr_add(&w, METEORIT_ATTR_ABI_VERSION, 4u, m->v[0], 0u) ||
            !meteorit_wire_attr_add(&w, METEORIT_ATTR_WIRE_VERSION, 4u, m->v[1], 0u) ||
            !meteorit_wire_attr_add(&w, METEORIT_ATTR_BACKEND_VERSION, 4u, m->v[2], 0u) ||
            !meteorit_wire_attr_add(&w, METEORIT_ATTR_FEATURES, 4u, m->v[3], 0u))
            return 0u;
    } else if (m->op == MD_OP_STATS_V2) {
        if (m->kind == MD_IPC_KIND_REQ) {
            if (!meteorit_wire_attr_add(&w, METEORIT_ATTR_STATS_PAGE, 4u, m->v[0], 0u))
                return 0u;
        } else if (m->kind == MD_IPC_KIND_RESP) {
            for (i = 0u; i < 6u; i++)
                if (!meteorit_wire_attr_add(&w, (uint16_t)(METEORIT_ATTR_STAT0 + i),
                                            4u, m->v[i], 0u))
                    return 0u;
        } else return 0u;
    } else {
        return 0u;
    }
    return meteorit_wire_encode(&w, buf, cap);
}

static int md_ipc_v4_op_known(uint16_t op)
{
    if (op >= MD_OP_PING && op <= MD_OP_SET_CURSOR)
        return 1;
    if (op >= MD_OP_WM_ATTACH && op <= MD_OP_SERVICE_REGISTER)
        return 1;
    if (op == MD_OP_HELLO || op == MD_OP_ATTACH || op == MD_OP_DAMAGE)
        return 1;
    if (op == MD_OP_ABI_INFO || op == MD_OP_STATS_V2)
        return 1;
    /* События композитор -> клиент (включая новые BUFFER_RELEASE/INPUT). */
    if (op >= 0x0101u && op <= 0x010Bu)
        return 1;
    if (op >= MD_EVENT_WM_INPUT && op <= MD_EVENT_WM_LAUNCH)
        return 1;
    return 0;
}

/* GFX-012: v4-провод. Заголовок фиксирован (64 байта), содержит version и
 * полный length, за ним — damage_count прямоугольников по 8 байт. */
unsigned md_ipc_encode_v4(const md_ipc_msg_t *m, void *buf, unsigned cap)
{
    uint8_t *p = (uint8_t *)buf;
    unsigned i;
    unsigned need;
    uint32_t dc;

    if (!m || !buf ||
        (m->magic != MD_IPC_MAGIC && m->magic != MD_IPC_V4_MAGIC))
        return 0u;
    dc = m->damage_count;
    if (dc > MD_IPC_MAX_DAMAGE)
        return 0u;
    need = MD_IPC_V4_WIRE_SIZE + dc * MD_IPC_DAMAGE_WIRE;
    if (need > MD_IPC_MAX_MESSAGE || cap < need)
        return 0u;
    ipc_put32(p + 0, MD_IPC_V4_MAGIC);
    p[4] = (uint8_t)(MD_IPC_V4_VERSION & 0xFFu);
    p[5] = (uint8_t)(MD_IPC_V4_VERSION >> 8);
    p[6] = (uint8_t)(m->kind & 0xFFu);
    p[7] = (uint8_t)(m->kind >> 8);
    p[8] = (uint8_t)(m->op & 0xFFu);
    p[9] = (uint8_t)(m->op >> 8);
    p[10] = 0u;
    p[11] = 0u;
    ipc_put32(p + 12, m->flags);
    ipc_put32(p + 16, need);
    ipc_put32(p + 20, m->seq);
    ipc_put32(p + 24, (uint32_t)m->pid);
    ipc_put32(p + 28, (uint32_t)m->status);
    ipc_put32(p + 32, m->generation);
    ipc_put32(p + 36, dc);
    for (i = 0; i < 6u; i++)
        ipc_put32(p + 40u + i * 4u, m->v[i]);
    for (i = 0; i < dc; i++) {
        uint8_t *d = p + MD_IPC_V4_WIRE_SIZE + i * MD_IPC_DAMAGE_WIRE;
        uint16_t ux = (uint16_t)(int16_t)m->damage[i][0];
        uint16_t uy = (uint16_t)(int16_t)m->damage[i][1];
        uint16_t uw = (uint16_t)(m->damage[i][2] & 0xFFFF);
        uint16_t uh = (uint16_t)(m->damage[i][3] & 0xFFFF);
        d[0] = (uint8_t)ux; d[1] = (uint8_t)(ux >> 8);
        d[2] = (uint8_t)uy; d[3] = (uint8_t)(uy >> 8);
        d[4] = (uint8_t)uw; d[5] = (uint8_t)(uw >> 8);
        d[6] = (uint8_t)uh; d[7] = (uint8_t)(uh >> 8);
    }
    return need;
}

int md_ipc_decode_v4(const void *buf, unsigned len, md_ipc_msg_t *out)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t magic, length, dc;
    uint16_t version, kind, op;
    unsigned i;

    if (!buf || !out || len < MD_IPC_V4_WIRE_SIZE ||
        len > MD_IPC_MAX_MESSAGE)
        return -1;
    magic = ipc_get32(p + 0);
    if (magic != MD_IPC_V4_MAGIC)
        return -1;
    version = (uint16_t)p[4] | ((uint16_t)p[5] << 8);
    if (version != (uint16_t)MD_IPC_V4_VERSION)
        return -1;
    kind = (uint16_t)p[6] | ((uint16_t)p[7] << 8);
    if (kind < MD_IPC_KIND_REQ || kind > MD_IPC_KIND_EVENT)
        return -1;
    op = (uint16_t)p[8] | ((uint16_t)p[9] << 8);
    if (!md_ipc_v4_op_known(op))
        return -1;
    if (p[10] != 0u || p[11] != 0u)
        return -1;
    length = ipc_get32(p + 16);
    dc = ipc_get32(p + 36);
    if (dc > MD_IPC_MAX_DAMAGE)
        return -1;
    if (length != MD_IPC_V4_WIRE_SIZE + dc * MD_IPC_DAMAGE_WIRE ||
        length != len)
        return -1;
    memset(out, 0, sizeof(*out));
    out->magic = MD_IPC_MAGIC;
    out->kind = kind;
    out->op = op;
    out->flags = ipc_get32(p + 12);
    out->seq = ipc_get32(p + 20);
    out->pid = (int32_t)ipc_get32(p + 24);
    out->status = (int32_t)ipc_get32(p + 28);
    out->generation = ipc_get32(p + 32);
    out->damage_count = dc;
    for (i = 0; i < 6u; i++)
        out->v[i] = ipc_get32(p + 40u + i * 4u);
    for (i = 0; i < dc; i++) {
        const uint8_t *d = p + MD_IPC_V4_WIRE_SIZE + i * MD_IPC_DAMAGE_WIRE;
        out->damage[i][0] =
            (int32_t)(int16_t)((uint16_t)d[0] | ((uint16_t)d[1] << 8));
        out->damage[i][1] =
            (int32_t)(int16_t)((uint16_t)d[2] | ((uint16_t)d[3] << 8));
        out->damage[i][2] = (uint32_t)d[4] | ((uint32_t)d[5] << 8);
        out->damage[i][3] = (uint32_t)d[6] | ((uint32_t)d[7] << 8);
    }
    out->wire_version = MD_IPC_V4_VERSION;
    return 0;
}

int md_ipc_decode_v2(const void *buf, unsigned len, md_ipc_msg_t *out)
{
    meteorit_wire_msg_t w;
    md_ipc_msg_t m;
    unsigned i;
    if (!out || !meteorit_wire_decode(buf, len, &w))
        return -1;
    memset(&m, 0, sizeof(m));
    m.magic = MD_IPC_MAGIC;
    m.kind = w.kind;
    m.op = w.op;
    m.pid = w.pid;
    m.seq = w.seq;
    m.status = w.status;
    m.generation = w.generation;
    m.flags = w.flags;
    m.wire_version = METEORIT_WIRE_VERSION;
    if (w.op == MD_OP_ABI_INFO) {
        if (w.kind == MD_IPC_KIND_RESP) {
            const meteorit_wire_attr_t *a;
            a = meteorit_wire_attr_find(&w, METEORIT_ATTR_ABI_VERSION); if (!a) return -1; m.v[0] = a->value;
            a = meteorit_wire_attr_find(&w, METEORIT_ATTR_WIRE_VERSION); if (!a) return -1; m.v[1] = a->value;
            a = meteorit_wire_attr_find(&w, METEORIT_ATTR_BACKEND_VERSION); if (!a) return -1; m.v[2] = a->value;
            a = meteorit_wire_attr_find(&w, METEORIT_ATTR_FEATURES); if (!a) return -1; m.v[3] = a->value;
        }
    } else if (w.op == MD_OP_STATS_V2) {
        if (w.kind == MD_IPC_KIND_REQ) {
            const meteorit_wire_attr_t *a = meteorit_wire_attr_find(&w, METEORIT_ATTR_STATS_PAGE);
            if (!a) return -1;
            m.v[0] = a->value;
        } else if (w.kind == MD_IPC_KIND_RESP) {
            for (i = 0u; i < 6u; i++) {
                const meteorit_wire_attr_t *a = meteorit_wire_attr_find(&w, (uint16_t)(METEORIT_ATTR_STAT0 + i));
                if (!a) return -1;
                m.v[i] = a->value;
            }
        } else return -1;
    } else return -1;
    *out = m;
    return 0;
}

int md_ipc_decode_any(const void *buf, unsigned len, md_ipc_msg_t *out)
{
    if (!buf || !out || len < 4u)
        return -1;
    if (meteorit_wire_get32((const uint8_t *)buf) == MD_IPC_V4_MAGIC)
        return md_ipc_decode_v4(buf, len, out);
    if (meteorit_wire_get32((const uint8_t *)buf) == METEORIT_WIRE_MAGIC)
        return md_ipc_decode_v2(buf, len, out);
    if (md_ipc_decode(buf, len, out) != 0)
        return -1;
    out->wire_version = MD_IPC_VERSION;
    return 0;
}

int md_ipc_init(void)
{
    return 0;
}

int md_ipc_send_msg(int dst_pid, uint32_t type, const md_ipc_msg_t *m)
{
    uint8_t buf[256];
    unsigned len;
    if (dst_pid <= 0 || !m)
        return -1;
    if (m->wire_version == MD_IPC_V4_VERSION)
        len = md_ipc_encode_v4(m, buf, (unsigned)sizeof(buf));
    else if (m->wire_version == METEORIT_WIRE_VERSION)
        len = md_ipc_encode_v2(m, buf, (unsigned)sizeof(buf));
    else
        len = md_ipc_encode(m, buf, (unsigned)sizeof(buf));
    if (len == 0u)
        return -1;
#ifndef METEORITD_HOST_TEST
    return delta_ipc_send(dst_pid, type, buf, len) == 0 ? 0 : -1;
#else
    (void)type;
    (void)buf;
    (void)len;
    return -1;
#endif
}

int md_ipc_recv_msg(uint32_t type, md_ipc_msg_t *m)
{
    return md_ipc_recv_msg_from(type, m, 0);
}

int md_ipc_recv_msg_from_ex(uint32_t type, md_ipc_msg_t *m,
                            int32_t *sender_out)
{
    uint8_t buf[MD_IPC_MAX_MESSAGE + 16u];
    if (sender_out)
        *sender_out = 0;
    if (!m)
        return MD_IPC_RECV_INVALID;
#ifndef METEORITD_HOST_TEST
    {
        int sender = 0;
        int n = delta_ipc_recv_from(type, buf, (unsigned)sizeof(buf), &sender);
        if (sender_out)
            *sender_out = sender;
        if (n <= 0)
            return MD_IPC_RECV_NONE;
        if (n > (int)sizeof(buf))
            return MD_IPC_RECV_INVALID;
        if (md_ipc_decode_any(buf, (unsigned)n, m) != 0)
            return MD_IPC_RECV_INVALID;
        return MD_IPC_RECV_OK;
    }
#else
    (void)type;
    (void)buf;
    return MD_IPC_RECV_NONE;
#endif
}

int md_ipc_recv_msg_from(uint32_t type, md_ipc_msg_t *m, int32_t *sender_out)
{
    return md_ipc_recv_msg_from_ex(type, m, sender_out) == MD_IPC_RECV_OK
               ? 0 : -1;
}

void md_ipc_rate_reset(md_ipc_rate_t *r)
{
    if (!r)
        return;
    r->window_ms = 0u;
    r->count = 0u;
    r->dropped = 0u;
}

int md_ipc_rate_allow(md_ipc_rate_t *r, uint32_t now_ms, uint32_t cost)
{
    if (!r)
        return 0;
    if (cost == 0u)
        cost = 1u;
    if (r->window_ms == 0u || now_ms < r->window_ms ||
        (int32_t)(now_ms - r->window_ms) >=
            (int32_t)MD_IPC_RATE_WINDOW_MS) {
        r->window_ms = now_ms;
        r->count = 0u;
    }
    if (r->count > MD_IPC_RATE_BURST - cost) {
        r->dropped += cost;
        return 0;
    }
    r->count += cost;
    return 1;
}

int md_ipc_recv_exit(int32_t *pid_out, int32_t *status_out)
{
#ifndef METEORITD_HOST_TEST
    int32_t payload[2];
    int n = delta_ipc_recv(MD_IPC_PROC_EXIT_TYPE, payload,
                           (unsigned)sizeof(payload));
    if (n < (int)sizeof(payload))
        return -1;
    if (pid_out)
        *pid_out = payload[0];
    if (status_out)
        *status_out = payload[1];
    return 0;
#else
    (void)pid_out;
    (void)status_out;
    return -1;
#endif
}

#ifndef METEORITD_HOST_TEST
int md_ipc_call(int dst_pid, uint16_t op, const uint32_t args[6],
                int32_t *status_out, uint32_t reply[6], uint32_t timeout_ms)
{
    static uint32_t s_call_seq;
    md_ipc_msg_t req, resp;
    uint32_t elapsed = 0;
    unsigned i;
    if (dst_pid <= 0)
        return -1;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.magic = MD_IPC_MAGIC;
    req.kind = MD_IPC_KIND_REQ;
    req.op = op;
    req.pid = delta_getpid();
    req.seq = (uint32_t)(delta_getpid() * 16777216u + (++s_call_seq));
    req.status = 0;
    req.generation = 0u;
    req.flags = 0u;
    req.damage_count = 0u;
    req.wire_version = 0u;
    for (i = 0; i < 6u; i++)
        req.v[i] = args ? args[i] : 0u;
    if (md_ipc_send_msg(dst_pid, MD_IPC_REQ_TYPE, &req) != 0)
        return -1;
    while (elapsed < (timeout_ms ? timeout_ms : 1000u)) {
        if (md_ipc_recv_msg(MD_IPC_RESP_TYPE, &resp) == 0 &&
            resp.seq == req.seq) {
            if (status_out)
                *status_out = resp.status;
            if (reply) {
                for (i = 0; i < 6u; i++)
                    reply[i] = resp.v[i];
            }
            return 0;
        }
        delta_sleep(5);
        elapsed += 5;
        delta_yield();
    }
    return -1;
}
#else
int md_ipc_call(int dst_pid, uint16_t op, const uint32_t args[6],
                int32_t *status_out, uint32_t reply[6], uint32_t timeout_ms)
{
    (void)dst_pid; (void)op; (void)args; (void)status_out; (void)reply;
    (void)timeout_ms;
    return -1;
}
#endif
