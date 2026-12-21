/* meteoritd_ipc.c — кодирование и транспорт компактных сообщений meteoritd. */

#include "meteoritd_ipc.h"

#include <stddef.h>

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
    const unsigned need = 8u + 4u + 4u + 4u + 4u * 6u; /* 44 */
    if (!m || !buf || cap < need || m->magic != MD_IPC_MAGIC)
        return 0;
    ipc_put32(p + 0, m->magic);
    p[4] = (uint8_t)(m->kind & 0xFFu);
    p[5] = (uint8_t)(m->kind >> 8);
    p[6] = (uint8_t)(m->op & 0xFFu);
    p[7] = (uint8_t)(m->op >> 8);
    ipc_put32(p + 8, (uint32_t)m->pid);
    ipc_put32(p + 12, m->seq);
    ipc_put32(p + 16, (uint32_t)m->status);
    for (i = 0; i < 6u; i++)
        ipc_put32(p + 20u + i * 4u, m->v[i]);
    return need;
}

int md_ipc_decode(const void *buf, unsigned len, md_ipc_msg_t *out)
{
    const uint8_t *p = (const uint8_t *)buf;
    unsigned i;
    if (!buf || !out || len < 44u)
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
    for (i = 0; i < 6u; i++)
        out->v[i] = ipc_get32(p + 20u + i * 4u);
    return 0;
}

int md_ipc_init(void)
{
    return 0;
}

int md_ipc_send_msg(int dst_pid, uint32_t type, const md_ipc_msg_t *m)
{
    uint8_t buf[64];
    unsigned len;
    if (dst_pid <= 0 || !m)
        return -1;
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
    uint8_t buf[64];
    if (!m)
        return -1;
#ifndef METEORITD_HOST_TEST
    {
    int n = delta_ipc_recv(type, buf, (unsigned)sizeof(buf));
    if (n < 44)
        return -1;
    if (md_ipc_decode(buf, (unsigned)n, m) != 0)
        return -1;
    return 0;
    }
#else
    (void)type;
    (void)buf;
    return -1;
#endif
}

#ifndef METEORITD_HOST_TEST
int md_ipc_call(int dst_pid, uint16_t op, const uint32_t args[6],
                int32_t *status_out, uint32_t reply[6], uint32_t timeout_ms)
{
    md_ipc_msg_t req, resp;
    uint32_t elapsed = 0;
    unsigned i;
    if (dst_pid <= 0)
        return -1;
    req.magic = MD_IPC_MAGIC;
    req.kind = MD_IPC_KIND_REQ;
    req.op = op;
    req.pid = delta_getpid();
    req.seq = (uint32_t)(delta_getpid() * 16 + (int)op);
    req.status = 0;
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
