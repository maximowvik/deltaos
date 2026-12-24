/* system/meteorit/src/meteorit_client.c — сериализация клиентских
 * сообщений meteoritd и преобразование статусов/событий (этап 5). */

#include "meteorit_client.h"

static uint32_t mcl_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void mcl_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

int mcl_make_request_gen(mcl_msg_t *m, uint16_t op, int32_t pid,
                         uint32_t seq, uint32_t generation,
                         const uint32_t args[6])
{
    unsigned i;
    if (!m)
        return -1;
    m->magic = MCL_IPC_MAGIC;
    m->kind = MCL_KIND_REQ;
    m->op = op;
    m->pid = pid;
    m->seq = seq;
    m->status = 0;
    m->generation = generation;
    m->flags = 0u;
    m->damage_count = 0u;
    for (i = 0; i < 6u; i++)
        m->v[i] = args ? args[i] : 0u;
    return 0;
}

int mcl_make_request(mcl_msg_t *m, uint16_t op, int32_t pid,
                     uint32_t seq, const uint32_t args[6])
{
    return mcl_make_request_gen(m, op, pid, seq, 0u, args);
}

unsigned mcl_encode(const mcl_msg_t *m, void *buf, unsigned cap)
{
    uint8_t *p = (uint8_t *)buf;
    unsigned i, need;
    uint32_t dc;
    if (!m || !buf || m->magic != MCL_IPC_MAGIC)
        return 0;
    dc = m->damage_count;
    if (dc > MCL_IPC_MAX_DAMAGE)
        return 0;
    need = MCL_IPC_WIRE_SIZE + dc * MCL_IPC_DAMAGE_WIRE;
    if (cap < need)
        return 0;
    mcl_put32(p + 0, m->magic);
    p[4] = (uint8_t)(m->kind & 0xFFu);
    p[5] = (uint8_t)(m->kind >> 8);
    p[6] = (uint8_t)(m->op & 0xFFu);
    p[7] = (uint8_t)(m->op >> 8);
    mcl_put32(p + 8, (uint32_t)m->pid);
    mcl_put32(p + 12, m->seq);
    mcl_put32(p + 16, (uint32_t)m->status);
    mcl_put32(p + 20, m->generation);
    mcl_put32(p + 24, m->flags);
    mcl_put32(p + 28, dc);
    for (i = 0; i < 6u; i++)
        mcl_put32(p + 32u + i * 4u, m->v[i]);
    for (i = 0; i < dc; i++) {
        uint8_t *d = p + MCL_IPC_WIRE_SIZE + i * MCL_IPC_DAMAGE_WIRE;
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

int mcl_decode(const void *buf, unsigned len, mcl_msg_t *out)
{
    const uint8_t *p = (const uint8_t *)buf;
    unsigned i;
    if (!buf || !out || len < MCL_IPC_WIRE_SIZE)
        return -1;
    if (mcl_get32(p + 0) != MCL_IPC_MAGIC)
        return -1;
    out->magic = MCL_IPC_MAGIC;
    out->kind = (uint16_t)p[4] | ((uint16_t)p[5] << 8);
    out->op = (uint16_t)p[6] | ((uint16_t)p[7] << 8);
    if (out->kind < MCL_KIND_REQ || out->kind > MCL_KIND_EVENT)
        return -1;
    out->pid = (int32_t)mcl_get32(p + 8);
    out->seq = mcl_get32(p + 12);
    out->status = (int32_t)mcl_get32(p + 16);
    out->generation = mcl_get32(p + 20);
    out->flags = mcl_get32(p + 24);
    out->damage_count = mcl_get32(p + 28);
    if (out->damage_count > MCL_IPC_MAX_DAMAGE ||
        len < MCL_IPC_WIRE_SIZE + out->damage_count * MCL_IPC_DAMAGE_WIRE)
        return -1;
    for (i = 0; i < 6u; i++)
        out->v[i] = mcl_get32(p + 32u + i * 4u);
    for (i = 0; i < out->damage_count; i++) {
        const uint8_t *d = p + MCL_IPC_WIRE_SIZE + i * MCL_IPC_DAMAGE_WIRE;
        out->damage[i][0] = (int16_t)((uint16_t)d[0] | ((uint16_t)d[1] << 8));
        out->damage[i][1] = (int16_t)((uint16_t)d[2] | ((uint16_t)d[3] << 8));
        out->damage[i][2] = (uint32_t)d[4] | ((uint32_t)d[5] << 8);
        out->damage[i][3] = (uint32_t)d[6] | ((uint32_t)d[7] << 8);
    }
    return 0;
}

int mcl_is_response(const mcl_msg_t *m, uint32_t seq)
{
    return m && m->magic == MCL_IPC_MAGIC && m->kind == MCL_KIND_RESP &&
           m->seq == seq;
}

int mcl_v2_make_request(meteorit_wire_msg_t *m, uint16_t op, int32_t pid,
                        uint32_t seq, uint32_t generation)
{
    if (!m)
        return -1;
    meteorit_wire_init(m, METEORIT_WIRE_KIND_REQ, op, pid, seq);
    m->generation = generation;
    return 0;
}

unsigned mcl_v2_encode(const meteorit_wire_msg_t *m, void *buf, unsigned cap)
{
    return meteorit_wire_encode(m, buf, cap);
}

int mcl_v2_decode(const void *buf, unsigned len, meteorit_wire_msg_t *out)
{
    return meteorit_wire_decode(buf, len, out);
}

int mcl_map_status(int32_t status)
{
    if (status == 0)
        return MCL_OK;
    if (status == -4 || status == -2) /* STALE_GEN / surface lost */
        return MCL_ERR_STALE_GEN;
    if (status == -5 || status == -7) /* QUEUE_FULL / BUSY */
        return MCL_ERR_BUSY;
    if (status == -8) /* MD_ERR_DENIED */
        return MCL_ERR_DENIED;
    return MCL_ERR_SERVER;
}

int mcl_wait_fence(unsigned timeout_ms, unsigned poll_ms,
                   mcl_fence_poll_fn poll, mcl_sleep_fn sleep, void *ctx)
{
    unsigned elapsed = 0, step = poll_ms ? poll_ms : 1u;
    if (!poll)
        return MCL_ERR_BUS;
    if (timeout_ms == 0u)
        timeout_ms = 1u;
    for (;;) {
        int st = poll(ctx);
        if (st == MCL_OK)
            return MCL_OK;
        if (st != MCL_ERR_BUSY)
            return st;
        if (elapsed + step > timeout_ms)
            return MCL_ERR_TIMEOUT;
        if (sleep)
            sleep(ctx, step);
        elapsed += step;
    }
}

int mcl_decode_event(const mcl_msg_t *m, mcl_event_t *out)
{
    if (!m || !out || m->magic != MCL_IPC_MAGIC ||
        m->kind != MCL_KIND_EVENT)
        return -1;
    out->target_surface = m->v[0];
    out->type = m->op;
    out->fence = 0u;
    out->present_ts_ns = 0u;
    out->refresh_period_ns = 0u;
    out->ts_ns = ((uint64_t)m->flags << 32) | (uint64_t)m->seq;
    if (m->op == MCL_EVENT_FRAME_DONE) {
        out->code = m->v[1];
        out->value = (int32_t)m->v[2];
        out->fence = m->v[2];
        out->present_ts_ns = (uint64_t)m->v[3] |
                             ((uint64_t)m->v[4] << 32);
        out->refresh_period_ns = m->v[5];
        out->local_x = 0;
        out->local_y = 0;
        out->buttons = 0u;
        return 0;
    }
    out->code = m->v[1];
    out->value = (int32_t)m->v[2];
    out->local_x = (int32_t)m->v[3];
    out->local_y = (int32_t)m->v[4];
    out->buttons = m->v[5];
    return 0;
}
