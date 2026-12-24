/* system/meteorit/include/meteorit/wire.h — версионированный проводной
 * протокол client<->meteoritd (wire v2, TODO 10.1.1).
 *
 * Явная схема: заголовок с version/size/handle+generation + массив
 * типизированных атрибутов {tag, size, value}. Старый формат v[6]
 * остаётся только как legacy-совместимость на приёме (shim в meteoritd);
 * новые расширяемые данные идут через атрибуты v2. */
#ifndef METEORIT_WIRE_H
#define METEORIT_WIRE_H

#include <stdint.h>
#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define METEORIT_WIRE_MAGIC        0x4D445632u /* "MDV2" */
#define METEORIT_WIRE_VERSION      2u
#define METEORIT_WIRE_HEADER_SIZE  48u
#define METEORIT_WIRE_ATTR_SIZE    12u
#define METEORIT_WIRE_MAX_ATTRS    12u
#define METEORIT_WIRE_MAX_SIZE     (METEORIT_WIRE_HEADER_SIZE + \
                                    METEORIT_WIRE_MAX_ATTRS * METEORIT_WIRE_ATTR_SIZE)

#define METEORIT_WIRE_KIND_REQ     1u
#define METEORIT_WIRE_KIND_RESP    2u
#define METEORIT_WIRE_KIND_EVENT   3u

#define METEORIT_WIRE_OP_ABI_INFO  0x1001u
#define METEORIT_WIRE_OP_STATS     0x1002u

/* Теги атрибутов. Значения стабильны; новые теги добавляются в конец. */
#define METEORIT_ATTR_NONE            0x0000u
#define METEORIT_ATTR_SURFACE_ID      0x0001u
#define METEORIT_ATTR_WIDTH           0x0002u
#define METEORIT_ATTR_HEIGHT          0x0003u
#define METEORIT_ATTR_FORMAT          0x0004u
#define METEORIT_ATTR_GENERATION      0x0005u
#define METEORIT_ATTR_FRAME           0x0006u
#define METEORIT_ATTR_STATS_PAGE      0x0007u
#define METEORIT_ATTR_STAT0           0x0100u
#define METEORIT_ATTR_STAT1           0x0101u
#define METEORIT_ATTR_STAT2           0x0102u
#define METEORIT_ATTR_STAT3           0x0103u
#define METEORIT_ATTR_STAT4           0x0104u
#define METEORIT_ATTR_STAT5           0x0105u
#define METEORIT_ATTR_ABI_VERSION     0x0200u
#define METEORIT_ATTR_WIRE_VERSION    0x0201u
#define METEORIT_ATTR_BACKEND_VERSION 0x0202u
#define METEORIT_ATTR_FEATURES        0x0203u

typedef struct meteorit_wire_attr {
    uint16_t tag;
    uint16_t size;      /* 4 или 8 байт значения */
    uint32_t value;     /* младшие 32 бита */
    uint32_t value_hi;  /* старшие 32 бита для size==8 */
} meteorit_wire_attr_t;

typedef struct meteorit_wire_msg {
    uint16_t version;
    uint16_t kind;
    uint16_t op;
    uint16_t flags;
    uint32_t size;          /* полный размер сообщения в байтах */
    uint32_t seq;
    int32_t  pid;
    int32_t  status;
    uint32_t generation;
    uint32_t handle_id;
    uint32_t handle_gen;
    uint32_t attr_count;
    meteorit_wire_attr_t attrs[METEORIT_WIRE_MAX_ATTRS];
} meteorit_wire_msg_t;

static inline uint32_t meteorit_wire_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void meteorit_wire_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void meteorit_wire_init(meteorit_wire_msg_t *m, uint16_t kind,
                                      uint16_t op, int32_t pid, uint32_t seq)
{
    uint32_t i;
    if (!m)
        return;
    m->version = METEORIT_WIRE_VERSION;
    m->kind = kind;
    m->op = op;
    m->flags = 0u;
    m->size = METEORIT_WIRE_HEADER_SIZE;
    m->seq = seq;
    m->pid = pid;
    m->status = 0;
    m->generation = 0u;
    m->handle_id = 0u;
    m->handle_gen = 0u;
    m->attr_count = 0u;
    for (i = 0u; i < METEORIT_WIRE_MAX_ATTRS; i++) {
        m->attrs[i].tag = 0u;
        m->attrs[i].size = 0u;
        m->attrs[i].value = 0u;
        m->attrs[i].value_hi = 0u;
    }
}

static inline int meteorit_wire_attr_add(meteorit_wire_msg_t *m,
                                         uint16_t tag, uint16_t size,
                                         uint32_t value, uint32_t value_hi)
{
    meteorit_wire_attr_t *a;
    if (!m || m->attr_count >= METEORIT_WIRE_MAX_ATTRS)
        return 0;
    if (size != 4u && size != 8u)
        return 0;
    a = &m->attrs[m->attr_count++];
    a->tag = tag;
    a->size = size;
    a->value = value;
    a->value_hi = size == 8u ? value_hi : 0u;
    return 1;
}

static inline const meteorit_wire_attr_t *
meteorit_wire_attr_find(const meteorit_wire_msg_t *m, uint16_t tag)
{
    uint32_t i;
    if (!m)
        return 0;
    for (i = 0u; i < m->attr_count && i < METEORIT_WIRE_MAX_ATTRS; i++)
        if (m->attrs[i].tag == tag)
            return &m->attrs[i];
    return 0;
}

/* Явная схема допустимых атрибутов для каждого v2-op. Неизвестный тег или
 * лишний/недостающий атрибут — ошибка, а не молчаливое игнорирование. */
static inline int meteorit_wire_schema_valid(const meteorit_wire_msg_t *m)
{
    uint32_t i;
    if (!m || m->version != METEORIT_WIRE_VERSION)
        return 0;
    if (m->op == METEORIT_WIRE_OP_ABI_INFO) {
        if (m->kind == METEORIT_WIRE_KIND_REQ)
            return m->attr_count == 0u;
        if (m->kind != METEORIT_WIRE_KIND_RESP || m->attr_count != 4u)
            return 0;
        for (i = 0u; i < 4u; i++) {
            uint16_t want = (uint16_t)(METEORIT_ATTR_ABI_VERSION + i);
            if (m->attrs[i].tag != want || m->attrs[i].size != 4u)
                return 0;
        }
        return 1;
    }
    if (m->op == METEORIT_WIRE_OP_STATS) {
        if (m->kind == METEORIT_WIRE_KIND_REQ)
            return m->attr_count == 1u && m->attrs[0].tag == METEORIT_ATTR_STATS_PAGE &&
                   m->attrs[0].size == 4u;
        if (m->kind != METEORIT_WIRE_KIND_RESP || m->attr_count != 6u)
            return 0;
        for (i = 0u; i < 6u; i++) {
            if (m->attrs[i].tag != (uint16_t)(METEORIT_ATTR_STAT0 + i) ||
                m->attrs[i].size != 4u)
                return 0;
        }
        return 1;
    }
    return 0;
}

static inline unsigned meteorit_wire_encode(const meteorit_wire_msg_t *m,
                                             void *buf, unsigned cap)
{
    uint8_t *p = (uint8_t *)buf;
    unsigned need, i;
    if (!m || !buf || !meteorit_wire_schema_valid(m))
        return 0u;
    need = METEORIT_WIRE_HEADER_SIZE +
           m->attr_count * METEORIT_WIRE_ATTR_SIZE;
    if (need > METEORIT_WIRE_MAX_SIZE || cap < need)
        return 0u;
    meteorit_wire_put32(p + 0, METEORIT_WIRE_MAGIC);
    p[4] = (uint8_t)(m->version & 0xFFu);
    p[5] = (uint8_t)(m->version >> 8);
    p[6] = (uint8_t)(m->kind & 0xFFu);
    p[7] = (uint8_t)(m->kind >> 8);
    p[8] = (uint8_t)(m->op & 0xFFu);
    p[9] = (uint8_t)(m->op >> 8);
    p[10] = (uint8_t)(m->flags & 0xFFu);
    p[11] = (uint8_t)(m->flags >> 8);
    meteorit_wire_put32(p + 12, need);
    meteorit_wire_put32(p + 16, m->seq);
    meteorit_wire_put32(p + 20, (uint32_t)m->pid);
    meteorit_wire_put32(p + 24, (uint32_t)m->status);
    meteorit_wire_put32(p + 28, m->generation);
    meteorit_wire_put32(p + 32, m->handle_id);
    meteorit_wire_put32(p + 36, m->handle_gen);
    p[40] = (uint8_t)(m->attr_count & 0xFFu);
    p[41] = (uint8_t)(m->attr_count >> 8);
    p[42] = 0u;
    p[43] = 0u;
    meteorit_wire_put32(p + 44, 0u);
    for (i = 0u; i < m->attr_count; i++) {
        const meteorit_wire_attr_t *a = &m->attrs[i];
        uint8_t *q = p + METEORIT_WIRE_HEADER_SIZE + i * METEORIT_WIRE_ATTR_SIZE;
        q[0] = (uint8_t)(a->tag & 0xFFu);
        q[1] = (uint8_t)(a->tag >> 8);
        q[2] = (uint8_t)(a->size & 0xFFu);
        q[3] = (uint8_t)(a->size >> 8);
        meteorit_wire_put32(q + 4, a->value);
        meteorit_wire_put32(q + 8, a->size == 8u ? a->value_hi : 0u);
    }
    return need;
}

static inline int meteorit_wire_decode(const void *buf, unsigned len,
                                       meteorit_wire_msg_t *out)
{
    const uint8_t *p = (const uint8_t *)buf;
    unsigned i, need;
    meteorit_wire_msg_t m;
    if (!buf || !out || len < METEORIT_WIRE_HEADER_SIZE ||
        meteorit_wire_get32(p + 0) != METEORIT_WIRE_MAGIC)
        return 0;
    m.version = (uint16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8));
    m.kind = (uint16_t)((uint16_t)p[6] | ((uint16_t)p[7] << 8));
    m.op = (uint16_t)((uint16_t)p[8] | ((uint16_t)p[9] << 8));
    m.flags = (uint16_t)((uint16_t)p[10] | ((uint16_t)p[11] << 8));
    m.size = meteorit_wire_get32(p + 12);
    m.seq = meteorit_wire_get32(p + 16);
    m.pid = (int32_t)meteorit_wire_get32(p + 20);
    m.status = (int32_t)meteorit_wire_get32(p + 24);
    m.generation = meteorit_wire_get32(p + 28);
    m.handle_id = meteorit_wire_get32(p + 32);
    m.handle_gen = meteorit_wire_get32(p + 36);
    m.attr_count = (uint32_t)((uint32_t)p[40] | ((uint32_t)p[41] << 8));
    if (m.version != METEORIT_WIRE_VERSION ||
        m.attr_count > METEORIT_WIRE_MAX_ATTRS)
        return 0;
    need = METEORIT_WIRE_HEADER_SIZE +
           m.attr_count * METEORIT_WIRE_ATTR_SIZE;
    if (m.size != need || len != need || need > METEORIT_WIRE_MAX_SIZE)
        return 0;
    for (i = 0u; i < m.attr_count; i++) {
        const uint8_t *q = p + METEORIT_WIRE_HEADER_SIZE + i * METEORIT_WIRE_ATTR_SIZE;
        meteorit_wire_attr_t *a = &m.attrs[i];
        a->tag = (uint16_t)((uint16_t)q[0] | ((uint16_t)q[1] << 8));
        a->size = (uint16_t)((uint16_t)q[2] | ((uint16_t)q[3] << 8));
        a->value = meteorit_wire_get32(q + 4);
        a->value_hi = meteorit_wire_get32(q + 8);
        if (a->size != 4u && a->size != 8u)
            return 0;
    }
    while (i < METEORIT_WIRE_MAX_ATTRS) {
        m.attrs[i].tag = 0u;
        m.attrs[i].size = 0u;
        m.attrs[i].value = 0u;
        m.attrs[i].value_hi = 0u;
        i++;
    }
    if (!meteorit_wire_schema_valid(&m))
        return 0;
    *out = m;
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_WIRE_H */
