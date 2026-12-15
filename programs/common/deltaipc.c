/* programs/common/deltaipc.c — DeltaIPC (TODO 1.6.2). */

#include "deltaipc.h"

#ifndef DELTAIPC_HOST_TEST
#include "libdelta.h"
#endif

static void dip_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void dip_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

static uint32_t dip_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

static void dip_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void dip_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t dip_get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t dip_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int dip_type_valid(uint8_t type)
{
    return type >= DIP_MSG_CALL && type <= DIP_MSG_ERROR;
}

int dip_frame_init(dip_frame_t *frame, uint8_t type, uint32_t serial,
                   uint16_t name)
{
    if (!frame || !dip_type_valid(type))
        return -1;
    frame->version = DIP_VERSION;
    frame->type = type;
    frame->flags = 0;
    frame->serial = serial;
    frame->name = name;
    frame->body_len = 0;
    return 0;
}

int dip_encode_header(const dip_frame_t *frame, uint8_t *out, uint32_t cap)
{
    if (!frame || !out || cap < DIP_HEADER_SIZE)
        return -1;
    if (frame->version != DIP_VERSION || !dip_type_valid(frame->type))
        return -1;
    if (frame->flags & ~(DIP_FLAG_SHM | DIP_FLAG_NO_REPLY))
        return -1;
    out[0] = 'D';
    out[1] = 'I';
    out[2] = 'P';
    out[3] = 'C';
    out[4] = frame->version;
    out[5] = frame->type;
    dip_put16(out + 6, frame->flags);
    dip_put32(out + 8, frame->serial);
    dip_put16(out + 12, frame->name);
    dip_put16(out + 14, frame->body_len);
    return 0;
}

int dip_decode_header(const uint8_t *buf, uint32_t len, dip_frame_t *out)
{
    if (!buf || !out || len < DIP_HEADER_SIZE)
        return -1;
    if (buf[0] != 'D' || buf[1] != 'I' || buf[2] != 'P' || buf[3] != 'C')
        return -1;
    if (buf[4] != DIP_VERSION || !dip_type_valid(buf[5]))
        return -1;
    out->version = buf[4];
    out->type = buf[5];
    out->flags = dip_get16(buf + 6);
    if (out->flags & ~(DIP_FLAG_SHM | DIP_FLAG_NO_REPLY))
        return -1;
    out->serial = dip_get32(buf + 8);
    out->name = dip_get16(buf + 12);
    out->body_len = dip_get16(buf + 14);
    return 0;
}

int dip_pack_inline(const dip_frame_t *frame, const void *body,
                    uint32_t body_len, uint8_t *out, uint32_t cap,
                    uint32_t *out_len)
{
    dip_frame_t h;
    uint32_t total;

    if (!frame || !out || !out_len || body_len > DIP_INLINE_MAX)
        return -1;
    if (body_len && !body)
        return -1;
    if (frame->flags & DIP_FLAG_SHM)
        return -1;
    if (frame->body_len != body_len)
        return -1;
    total = DIP_HEADER_SIZE + body_len;
    if (cap < total)
        return -1;
    h = *frame;
    if (dip_encode_header(&h, out, cap) != 0)
        return -1;
    if (body_len)
        dip_copy(out + DIP_HEADER_SIZE, body, body_len);
    *out_len = total;
    return 0;
}

int dip_unpack_inline(const uint8_t *buf, uint32_t len, dip_frame_t *frame,
                      const uint8_t **body, uint32_t *body_len)
{
    dip_frame_t h;

    if (!buf || !frame || len < DIP_HEADER_SIZE)
        return -1;
    if (dip_decode_header(buf, len, &h) != 0)
        return -1;
    if (h.flags & DIP_FLAG_SHM)
        return -1;
    if (h.body_len > DIP_INLINE_MAX ||
        len != (uint32_t)DIP_HEADER_SIZE + (uint32_t)h.body_len)
        return -1;
    *frame = h;
    if (body)
        *body = buf + DIP_HEADER_SIZE;
    if (body_len)
        *body_len = h.body_len;
    return 0;
}

int dip_pack_shm(const dip_frame_t *frame, const dip_shm_desc_t *desc,
                 uint8_t *out, uint32_t cap, uint32_t *out_len)
{
    dip_frame_t h;

    if (!frame || !desc || !out || !out_len || cap < DIP_HEADER_SIZE + 12u)
        return -1;
    if (frame->version != DIP_VERSION || !dip_type_valid(frame->type) ||
        desc->id == 0 ||
        desc->offset != 0 || desc->length == 0 ||
        desc->length > DIP_MAX_BODY)
        return -1;
    h = *frame;
    h.flags |= DIP_FLAG_SHM;
    h.body_len = (uint16_t)desc->length;
    if (dip_encode_header(&h, out, cap) != 0)
        return -1;
    dip_put32(out + DIP_HEADER_SIZE, desc->id);
    dip_put32(out + DIP_HEADER_SIZE + 4, desc->offset);
    dip_put32(out + DIP_HEADER_SIZE + 8, desc->length);
    *out_len = DIP_HEADER_SIZE + 12u;
    return 0;
}

int dip_unpack_shm(const uint8_t *buf, uint32_t len, dip_frame_t *frame,
                   dip_shm_desc_t *desc)
{
    dip_frame_t h;
    dip_shm_desc_t d;

    if (!buf || !frame || !desc || len != DIP_HEADER_SIZE + 12u)
        return -1;
    if (dip_decode_header(buf, len, &h) != 0)
        return -1;
    if (!(h.flags & DIP_FLAG_SHM) || h.body_len == 0)
        return -1;
    d.id = dip_get32(buf + DIP_HEADER_SIZE);
    d.offset = dip_get32(buf + DIP_HEADER_SIZE + 4);
    d.length = dip_get32(buf + DIP_HEADER_SIZE + 8);
    if (d.id == 0 || d.offset != 0 || d.length != h.body_len)
        return -1;
    *frame = h;
    *desc = d;
    return 0;
}

/* --- Сериализация ------------------------------------------------------ */

void dip_writer_init(dip_writer_t *w, uint8_t *buf, uint32_t cap)
{
    if (!w)
        return;
    w->buf = buf;
    w->cap = cap;
    w->pos = 0;
    w->error = 0;
}

uint32_t dip_writer_len(const dip_writer_t *w)
{
    return w ? w->pos : 0;
}

int dip_writer_ok(const dip_writer_t *w)
{
    return w && !w->error;
}

static int dip_writer_need(dip_writer_t *w, uint32_t n)
{
    if (!w || w->error || !w->buf)
        return -1;
    if (n > w->cap - w->pos) {
        w->error = 1;
        return -1;
    }
    return 0;
}

int dip_put_u8(dip_writer_t *w, uint8_t v)
{
    if (dip_writer_need(w, 1) != 0)
        return -1;
    w->buf[w->pos++] = v;
    return 0;
}

int dip_put_u16(dip_writer_t *w, uint16_t v)
{
    if (dip_writer_need(w, 2) != 0)
        return -1;
    dip_put16(w->buf + w->pos, v);
    w->pos += 2;
    return 0;
}

int dip_put_u32(dip_writer_t *w, uint32_t v)
{
    if (dip_writer_need(w, 4) != 0)
        return -1;
    dip_put32(w->buf + w->pos, v);
    w->pos += 4;
    return 0;
}

int dip_put_i32(dip_writer_t *w, int32_t v)
{
    return dip_put_u32(w, (uint32_t)v);
}

int dip_put_bool(dip_writer_t *w, int v)
{
    return dip_put_u8(w, v ? 1u : 0u);
}

int dip_put_bytes(dip_writer_t *w, const void *data, uint32_t len)
{
    if (len > 0xFFFFu)
        return -1;
    if (len && !data)
        return -1;
    if (dip_put_u16(w, (uint16_t)len) != 0)
        return -1;
    if (dip_writer_need(w, len) != 0)
        return -1;
    if (len)
        dip_copy(w->buf + w->pos, data, len);
    w->pos += len;
    return 0;
}

int dip_put_str(dip_writer_t *w, const char *s)
{
    uint32_t len;

    if (!s)
        return -1;
    len = dip_strlen(s);
    if (len > 0xFFFFu)
        return -1;
    if (dip_put_u16(w, (uint16_t)len) != 0)
        return -1;
    if (dip_writer_need(w, len) != 0)
        return -1;
    if (len)
        dip_copy(w->buf + w->pos, s, len);
    w->pos += len;
    return 0;
}

void dip_reader_init(dip_reader_t *r, const uint8_t *buf, uint32_t len)
{
    if (!r)
        return;
    r->buf = buf;
    r->len = len;
    r->pos = 0;
    r->error = 0;
}

uint32_t dip_reader_remaining(const dip_reader_t *r)
{
    if (!r || r->pos > r->len)
        return 0;
    return r->len - r->pos;
}

static int dip_reader_need(dip_reader_t *r, uint32_t n)
{
    if (!r || !r->buf || r->error || n > r->len - r->pos) {
        if (r)
            r->error = 1;
        return -1;
    }
    return 0;
}

int dip_get_u8(dip_reader_t *r, uint8_t *v)
{
    if (!v || dip_reader_need(r, 1) != 0)
        return -1;
    *v = r->buf[r->pos++];
    return 0;
}

int dip_get_u16(dip_reader_t *r, uint16_t *v)
{
    if (!v || dip_reader_need(r, 2) != 0)
        return -1;
    *v = dip_get16(r->buf + r->pos);
    r->pos += 2;
    return 0;
}

int dip_get_u32(dip_reader_t *r, uint32_t *v)
{
    if (!v || dip_reader_need(r, 4) != 0)
        return -1;
    *v = dip_get32(r->buf + r->pos);
    r->pos += 4;
    return 0;
}

int dip_get_i32(dip_reader_t *r, int32_t *v)
{
    uint32_t u;

    if (!v || dip_get_u32(r, &u) != 0)
        return -1;
    *v = (int32_t)u;
    return 0;
}

int dip_get_bool(dip_reader_t *r, int *v)
{
    uint8_t b;

    if (!v || dip_get_u8(r, &b) != 0)
        return -1;
    if (b > 1) {
        r->error = 1;
        return -1;
    }
    *v = b ? 1 : 0;
    return 0;
}

int dip_get_slice(dip_reader_t *r, const uint8_t **data, uint32_t *len)
{
    uint16_t n;

    if (!data || !len || dip_get_u16(r, &n) != 0)
        return -1;
    if (dip_reader_need(r, n) != 0)
        return -1;
    *data = r->buf + r->pos;
    *len = n;
    r->pos += n;
    return 0;
}

int dip_get_str(dip_reader_t *r, char *out, uint32_t cap)
{
    const uint8_t *data;
    uint32_t len;

    if (!out || cap == 0 || dip_get_slice(r, &data, &len) != 0)
        return -1;
    if (len + 1u > cap) {
        r->error = 1;
        return -1;
    }
    if (len)
        dip_copy(out, data, len);
    out[len] = '\0';
    return 0;
}

/* --- D-Bus адаптер ----------------------------------------------------- */

void dip_names_init(dip_name_table_t *table)
{
    if (!table)
        return;
    dip_zero(table, sizeof(*table));
    table->next_id = 1;
}

int dip_names_register(dip_name_table_t *table, const char *name)
{
    uint32_t len, i;

    if (!table || !name)
        return -1;
    len = dip_strlen(name);
    if (len == 0 || len >= DIP_NAME_MAX)
        return -1;
    for (i = 0; i < table->count; i++) {
        uint32_t j = 0;
        while (j < len && table->entries[i].name[j] == name[j])
            j++;
        if (j == len && table->entries[i].name[j] == '\0')
            return (int)table->entries[i].id;
    }
    if (table->count >= DIP_NAME_TABLE_MAX || table->next_id == 0)
        return -1;
    i = table->count++;
    table->entries[i].id = table->next_id++;
    dip_copy(table->entries[i].name, name, len + 1u);
    return (int)table->entries[i].id;
}

int dip_names_lookup(const dip_name_table_t *table, const char *name)
{
    uint32_t len, i;

    if (!table || !name)
        return -1;
    len = dip_strlen(name);
    for (i = 0; i < table->count; i++) {
        uint32_t j = 0;
        while (j < len && table->entries[i].name[j] == name[j])
            j++;
        if (j == len && table->entries[i].name[j] == '\0')
            return (int)table->entries[i].id;
    }
    return -1;
}

const char *dip_names_name(const dip_name_table_t *table, uint16_t id)
{
    uint32_t i;

    if (!table || id == 0)
        return 0;
    for (i = 0; i < table->count; i++)
        if (table->entries[i].id == id)
            return table->entries[i].name;
    return 0;
}

static int dip_copy_field(char *dst, uint32_t cap, const char *src)
{
    uint32_t len;

    if (!dst || !src || cap == 0)
        return -1;
    len = dip_strlen(src);
    if (len >= cap)
        return -1;
    dip_copy(dst, src, len + 1u);
    return 0;
}

int dip_dbus_message_init(dip_dbus_message_t *msg, uint8_t type,
                          uint16_t destination, uint32_t serial,
                          const char *path, const char *iface,
                          const char *member)
{
    if (!msg || !dip_type_valid(type))
        return -1;
    dip_zero(msg, sizeof(*msg));
    msg->type = type;
    msg->destination = destination;
    msg->serial = serial;
    if (dip_copy_field(msg->path, sizeof(msg->path), path) != 0)
        return -1;
    if (dip_copy_field(msg->interface, sizeof(msg->interface), iface) != 0)
        return -1;
    if (dip_copy_field(msg->member, sizeof(msg->member), member) != 0)
        return -1;
    return 0;
}

int dip_dbus_encode(const dip_dbus_message_t *msg, dip_frame_t *frame,
                    uint8_t *body, uint32_t body_cap,
                    uint32_t *body_len_out)
{
    dip_writer_t w;
    uint32_t len;

    if (!msg || !frame || !body || !body_len_out || !dip_type_valid(msg->type))
        return -1;
    if (msg->flags & ~(DIP_FLAG_SHM | DIP_FLAG_NO_REPLY))
        return -1;
    dip_writer_init(&w, body, body_cap);
    if (dip_put_str(&w, msg->path) != 0 ||
        dip_put_str(&w, msg->interface) != 0 ||
        dip_put_str(&w, msg->member) != 0 ||
        dip_put_bytes(&w, msg->args, msg->args_len) != 0)
        return -1;
    len = dip_writer_len(&w);
    if (len > DIP_MAX_BODY)
        return -1;
    if (dip_frame_init(frame, msg->type, msg->serial, msg->destination) != 0)
        return -1;
    frame->flags = msg->flags & ~DIP_FLAG_SHM;
    frame->body_len = (uint16_t)len;
    *body_len_out = len;
    return 0;
}

int dip_dbus_decode(const dip_frame_t *frame, const uint8_t *body,
                    uint32_t body_len, dip_dbus_message_t *out)
{
    dip_reader_t r;

    if (!frame || !body || !out || frame->version != DIP_VERSION ||
        !dip_type_valid(frame->type) || frame->body_len != body_len)
        return -1;
    dip_zero(out, sizeof(*out));
    dip_reader_init(&r, body, body_len);
    if (dip_get_str(&r, out->path, sizeof(out->path)) != 0 ||
        dip_get_str(&r, out->interface, sizeof(out->interface)) != 0 ||
        dip_get_str(&r, out->member, sizeof(out->member)) != 0 ||
        dip_get_slice(&r, &out->args, &out->args_len) != 0)
        return -1;
    if (dip_reader_remaining(&r) != 0)
        return -1;
    out->type = frame->type;
    out->flags = frame->flags;
    out->serial = frame->serial;
    out->destination = frame->name;
    return 0;
}

/* --- Транспорт --------------------------------------------------------- */

#ifndef DELTAIPC_HOST_TEST

int dip_send(int mqid, const dip_frame_t *frame, const void *body,
             uint32_t body_len)
{
    dip_frame_t f;
    uint8_t payload[DIP_MQ_PAYLOAD_MAX];
    uint32_t plen = 0;
    int use_shm;

    if (!frame || frame->version != DIP_VERSION ||
        body_len > DIP_MAX_BODY || (body_len && !body))
        return -1;
    f = *frame;
    if (!dip_type_valid(f.type))
        return -1;
    use_shm = body_len > DIP_INLINE_MAX || (f.flags & DIP_FLAG_SHM);
    if (!use_shm) {
        f.flags &= ~DIP_FLAG_SHM;
        f.body_len = (uint16_t)body_len;
        if (dip_pack_inline(&f, body, body_len, payload, sizeof(payload),
                            &plen) != 0)
            return -1;
        return delta_mq_send(mqid, DIP_MQ_TYPE, payload, plen) == 0 ? 0 : -1;
    }

    if (body_len == 0)
        return -1;
    {
        int shmid = delta_shm_create(0, body_len);
        void *p;
        dip_shm_desc_t desc;
        int rc;

        if (shmid <= 0)
            return -1;
        p = delta_shm_attach(shmid);
        if (!p) {
            (void)delta_shm_destroy(shmid);
            return -1;
        }
        dip_copy(p, body, body_len);
        (void)delta_shm_detach(p);
        desc.id = (uint32_t)shmid;
        desc.offset = 0;
        desc.length = body_len;
        if (dip_pack_shm(&f, &desc, payload, sizeof(payload), &plen) != 0) {
            (void)delta_shm_destroy(shmid);
            return -1;
        }
        rc = delta_mq_send(mqid, DIP_MQ_TYPE, payload, plen);
        if (rc != 0) {
            (void)delta_shm_destroy(shmid);
            return -1;
        }
    }
    return 0;
}

int dip_recv(int mqid, dip_frame_t *frame, void *body, uint32_t body_cap,
             uint32_t *body_len_out)
{
    uint8_t payload[DIP_MQ_PAYLOAD_MAX];
    dip_frame_t f;
    int n;

    n = delta_mq_recv(mqid, 0, payload, sizeof(payload));
    if (n < DIP_HEADER_SIZE)
        return -1;
    if (dip_decode_header(payload, (uint32_t)n, &f) != 0)
        return -1;
    if (f.flags & DIP_FLAG_SHM) {
        dip_shm_desc_t desc;
        void *p;

        if (dip_unpack_shm(payload, (uint32_t)n, &f, &desc) != 0)
            return -1;
        if (desc.length > body_cap || (desc.length && !body) ||
            desc.length != f.body_len) {
            (void)delta_shm_destroy((int)desc.id);
            return -1;
        }
        p = delta_shm_attach((int)desc.id);
        if (!p) {
            (void)delta_shm_destroy((int)desc.id);
            return -1;
        }
        dip_copy(body, p, desc.length);
        (void)delta_shm_detach(p);
        (void)delta_shm_destroy((int)desc.id);
        if (frame)
            *frame = f;
        if (body_len_out)
            *body_len_out = desc.length;
        return 0;
    } else {
        const uint8_t *ib;
        uint32_t il;

        if (dip_unpack_inline(payload, (uint32_t)n, &f, &ib, &il) != 0)
            return -1;
        if (il > body_cap || (il && !body))
            return -1;
        if (il)
            dip_copy(body, ib, il);
        if (frame)
            *frame = f;
        if (body_len_out)
            *body_len_out = il;
        return 0;
    }
}

#endif /* DELTAIPC_HOST_TEST */
