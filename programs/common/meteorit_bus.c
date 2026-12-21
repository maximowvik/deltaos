/* programs/common/meteorit_bus.c — этап 2: шина D-Bus/DeltaIPC,
 * сервисный реестр, ACL, control/data-plane и эмулятор без композитора. */

#include "meteorit_bus.h"

static void mb_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void mb_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

static uint32_t mb_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

static int mb_streq(const char *a, const char *b)
{
    if (!a || !b)
        return a == b;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int mb_copy_text(char *dst, uint32_t cap, const char *src)
{
    uint32_t len;

    if (!dst || !src || cap == 0)
        return -1;
    len = mb_strlen(src);
    if (len + 1u > cap)
        return -1;
    mb_copy(dst, src, len + 1u);
    return 0;
}

/* --- Envelope ---------------------------------------------------------- */

int dip_envelope_init(dip_envelope_t *env, uint16_t msg_type,
                      int32_t sender_pid, uint32_t seq)
{
    if (!env)
        return -1;
    if (msg_type < DIP_ENV_TYPE_CONTROL || msg_type > DIP_ENV_TYPE_SIGNAL)
        return -1;
    mb_zero(env, sizeof(*env));
    env->magic = DIP_ENV_MAGIC;
    env->version = DIP_ENV_VERSION;
    env->msg_type = msg_type;
    env->sender_pid = sender_pid;
    env->seq = seq;
    return 0;
}

int dip_envelope_encode(const dip_envelope_t *env, const void *payload,
                        uint8_t *out, uint32_t cap, uint32_t *out_len)
{
    dip_writer_t w;

    if (!env || !out || !out_len || env->version != DIP_ENV_VERSION ||
        env->magic != DIP_ENV_MAGIC ||
        env->msg_type < DIP_ENV_TYPE_CONTROL ||
        env->msg_type > DIP_ENV_TYPE_SIGNAL ||
        env->payload_len > DIP_ENV_MAX_PAYLOAD ||
        (env->flags & ~(DIP_ENV_FLAG_NO_REPLY | DIP_ENV_FLAG_SIGNAL)))
        return -1;
    if (env->payload_len && !payload)
        return -1;
    if (cap < DIP_ENV_HEADER_SIZE + env->payload_len)
        return -1;
    dip_writer_init(&w, out, cap);
    if (dip_put_u32(&w, env->magic) != 0 ||
        dip_put_u16(&w, env->version) != 0 ||
        dip_put_u16(&w, env->msg_type) != 0 ||
        dip_put_u32(&w, env->flags) != 0 ||
        dip_put_i32(&w, env->sender_pid) != 0 ||
        dip_put_u32(&w, env->seq) != 0 ||
        dip_put_u32(&w, env->payload_len) != 0)
        return -1;
    if (env->payload_len) {
        if (dip_writer_len(&w) != DIP_ENV_HEADER_SIZE)
            return -1;
        mb_copy(out + DIP_ENV_HEADER_SIZE, payload, env->payload_len);
    }
    *out_len = DIP_ENV_HEADER_SIZE + env->payload_len;
    return 0;
}

int dip_envelope_decode(const uint8_t *buf, uint32_t len,
                        dip_envelope_t *env, const uint8_t **payload,
                        uint32_t *payload_len)
{
    dip_reader_t r;
    dip_envelope_t h;

    if (!buf || !env || len < DIP_ENV_HEADER_SIZE)
        return -1;
    dip_reader_init(&r, buf, len);
    if (dip_get_u32(&r, &h.magic) != 0 ||
        dip_get_u16(&r, &h.version) != 0 ||
        dip_get_u16(&r, &h.msg_type) != 0 ||
        dip_get_u32(&r, &h.flags) != 0 ||
        dip_get_i32(&r, &h.sender_pid) != 0 ||
        dip_get_u32(&r, &h.seq) != 0 ||
        dip_get_u32(&r, &h.payload_len) != 0)
        return -1;
    if (h.magic != DIP_ENV_MAGIC || h.version != DIP_ENV_VERSION ||
        h.msg_type < DIP_ENV_TYPE_CONTROL ||
        h.msg_type > DIP_ENV_TYPE_SIGNAL ||
        (h.flags & ~(DIP_ENV_FLAG_NO_REPLY | DIP_ENV_FLAG_SIGNAL)) ||
        h.payload_len > DIP_ENV_MAX_PAYLOAD ||
        h.payload_len != len - DIP_ENV_HEADER_SIZE)
        return -1;
    *env = h;
    if (payload)
        *payload = buf + DIP_ENV_HEADER_SIZE;
    if (payload_len)
        *payload_len = h.payload_len;
    return 0;
}

/* --- Fast-path сериализация -------------------------------------------- */

static void mb_put_u64(dip_writer_t *w, uint64_t v)
{
    (void)dip_put_u32(w, (uint32_t)(v & 0xFFFFFFFFu));
    (void)dip_put_u32(w, (uint32_t)(v >> 32));
}

static int mb_get_u64(dip_reader_t *r, uint64_t *v)
{
    uint32_t lo, hi;

    if (!v || dip_get_u32(r, &lo) != 0 || dip_get_u32(r, &hi) != 0)
        return -1;
    *v = (uint64_t)lo | ((uint64_t)hi << 32);
    return 0;
}

int mbus_encode_mem_attach(const mbus_mem_attach_t *m,
                           uint8_t *out, uint32_t cap, uint32_t *len_out)
{
    dip_writer_t w;

    if (!m || !out || !len_out)
        return -1;
    dip_writer_init(&w, out, cap);
    if (dip_put_u32(&w, m->mem_id) != 0 ||
        dip_put_u32(&w, m->size) != 0 ||
        dip_put_u32(&w, m->pitch) != 0 ||
        dip_put_u32(&w, m->format) != 0 ||
        dip_put_u32(&w, m->domain_mask) != 0 ||
        dip_put_u32(&w, m->surface_id) != 0)
        return -1;
    *len_out = dip_writer_len(&w);
    return 0;
}

int mbus_decode_mem_attach(const uint8_t *buf, uint32_t len,
                           mbus_mem_attach_t *m)
{
    dip_reader_t r;

    if (!buf || !m)
        return -1;
    dip_reader_init(&r, buf, len);
    if (dip_get_u32(&r, &m->mem_id) != 0 ||
        dip_get_u32(&r, &m->size) != 0 ||
        dip_get_u32(&r, &m->pitch) != 0 ||
        dip_get_u32(&r, &m->format) != 0 ||
        dip_get_u32(&r, &m->domain_mask) != 0 ||
        dip_get_u32(&r, &m->surface_id) != 0 ||
        dip_reader_remaining(&r) != 0)
        return -1;
    if (m->mem_id == 0 || m->size == 0 || m->pitch == 0)
        return -1;
    return 0;
}

int mbus_encode_surf_commit(const mbus_surf_commit_t *c,
                            uint8_t *out, uint32_t cap, uint32_t *len_out)
{
    dip_writer_t w;
    uint32_t i;

    if (!c || !out || !len_out || c->damage_count > MBUS_MAX_DAMAGE)
        return -1;
    dip_writer_init(&w, out, cap);
    if (dip_put_u32(&w, c->surface_id) != 0 ||
        dip_put_u32(&w, c->commit_seq) != 0 ||
        dip_put_u32(&w, c->acquire_fence_id) != 0 ||
        dip_put_u32(&w, c->damage_count) != 0)
        return -1;
    for (i = 0; i < c->damage_count; i++) {
        if (dip_put_i32(&w, c->damage[i].x) != 0 ||
            dip_put_i32(&w, c->damage[i].y) != 0 ||
            dip_put_u32(&w, c->damage[i].w) != 0 ||
            dip_put_u32(&w, c->damage[i].h) != 0)
            return -1;
    }
    *len_out = dip_writer_len(&w);
    return 0;
}

int mbus_decode_surf_commit(const uint8_t *buf, uint32_t len,
                            mbus_surf_commit_t *c)
{
    dip_reader_t r;
    uint32_t i, n;

    if (!buf || !c)
        return -1;
    mb_zero(c, sizeof(*c));
    dip_reader_init(&r, buf, len);
    if (dip_get_u32(&r, &c->surface_id) != 0 ||
        dip_get_u32(&r, &c->commit_seq) != 0 ||
        dip_get_u32(&r, &c->acquire_fence_id) != 0 ||
        dip_get_u32(&r, &n) != 0 || n > MBUS_MAX_DAMAGE)
        return -1;
    c->damage_count = n;
    for (i = 0; i < n; i++) {
        if (dip_get_i32(&r, &c->damage[i].x) != 0 ||
            dip_get_i32(&r, &c->damage[i].y) != 0 ||
            dip_get_u32(&r, &c->damage[i].w) != 0 ||
            dip_get_u32(&r, &c->damage[i].h) != 0)
            return -1;
    }
    if (dip_reader_remaining(&r) != 0)
        return -1;
    return 0;
}

int mbus_encode_frame_done(const mbus_frame_done_t *f,
                           uint8_t *out, uint32_t cap, uint32_t *len_out)
{
    dip_writer_t w;

    if (!f || !out || !len_out)
        return -1;
    dip_writer_init(&w, out, cap);
    if (dip_put_u32(&w, f->surface_id) != 0 ||
        dip_put_u32(&w, f->commit_seq) != 0 ||
        dip_put_u32(&w, f->release_fence_id) != 0 ||
        dip_put_u32(&w, f->reserved) != 0)
        return -1;
    mb_put_u64(&w, f->present_ts_ns);
    if (!dip_writer_ok(&w))
        return -1;
    *len_out = dip_writer_len(&w);
    return 0;
}

int mbus_decode_frame_done(const uint8_t *buf, uint32_t len,
                           mbus_frame_done_t *f)
{
    dip_reader_t r;

    if (!buf || !f)
        return -1;
    dip_reader_init(&r, buf, len);
    if (dip_get_u32(&r, &f->surface_id) != 0 ||
        dip_get_u32(&r, &f->commit_seq) != 0 ||
        dip_get_u32(&r, &f->release_fence_id) != 0 ||
        dip_get_u32(&r, &f->reserved) != 0 ||
        mb_get_u64(&r, &f->present_ts_ns) != 0 ||
        dip_reader_remaining(&r) != 0)
        return -1;
    return 0;
}

int mbus_encode_input_event(const mbus_input_event_t *e,
                            uint8_t *out, uint32_t cap, uint32_t *len_out)
{
    dip_writer_t w;

    if (!e || !out || !len_out || e->type < MBUS_INPUT_KEY ||
        e->type > MBUS_INPUT_WHEEL)
        return -1;
    dip_writer_init(&w, out, cap);
    if (dip_put_u32(&w, e->target_surface_id) != 0 ||
        dip_put_u32(&w, e->type) != 0 ||
        dip_put_u32(&w, e->code) != 0 ||
        dip_put_i32(&w, e->value) != 0 ||
        dip_put_i32(&w, e->local_x) != 0 ||
        dip_put_i32(&w, e->local_y) != 0)
        return -1;
    mb_put_u64(&w, e->ts_ns);
    if (!dip_writer_ok(&w))
        return -1;
    *len_out = dip_writer_len(&w);
    return 0;
}

int mbus_decode_input_event(const uint8_t *buf, uint32_t len,
                            mbus_input_event_t *e)
{
    dip_reader_t r;

    if (!buf || !e)
        return -1;
    dip_reader_init(&r, buf, len);
    if (dip_get_u32(&r, &e->target_surface_id) != 0 ||
        dip_get_u32(&r, &e->type) != 0 ||
        dip_get_u32(&r, &e->code) != 0 ||
        dip_get_i32(&r, &e->value) != 0 ||
        dip_get_i32(&r, &e->local_x) != 0 ||
        dip_get_i32(&r, &e->local_y) != 0 ||
        mb_get_u64(&r, &e->ts_ns) != 0 ||
        dip_reader_remaining(&r) != 0)
        return -1;
    if (e->type < MBUS_INPUT_KEY || e->type > MBUS_INPUT_WHEEL)
        return -1;
    return 0;
}

int mbus_encode_compute_submit(const mbus_compute_submit_t *c,
                               uint8_t *out, uint32_t cap,
                               uint32_t *len_out)
{
    dip_writer_t w;

    if (!c || !out || !len_out || c->mem_id == 0u || c->fence_id == 0u ||
        c->op < MBUS_COMPUTE_OP_DISPATCH || c->op > MBUS_COMPUTE_OP_FILL)
        return -1;
    dip_writer_init(&w, out, cap);
    if (dip_put_u32(&w, c->mem_id) != 0 ||
        dip_put_u32(&w, c->fence_id) != 0 ||
        dip_put_u32(&w, c->op) != 0 ||
        dip_put_u32(&w, c->arg0) != 0 ||
        dip_put_u32(&w, c->arg1) != 0 ||
        dip_put_u32(&w, c->arg2) != 0 ||
        dip_put_u32(&w, c->seq) != 0)
        return -1;
    *len_out = dip_writer_len(&w);
    return 0;
}

int mbus_decode_compute_submit(const uint8_t *buf, uint32_t len,
                               mbus_compute_submit_t *c)
{
    dip_reader_t r;

    if (!buf || !c)
        return -1;
    dip_reader_init(&r, buf, len);
    if (dip_get_u32(&r, &c->mem_id) != 0 ||
        dip_get_u32(&r, &c->fence_id) != 0 ||
        dip_get_u32(&r, &c->op) != 0 ||
        dip_get_u32(&r, &c->arg0) != 0 ||
        dip_get_u32(&r, &c->arg1) != 0 ||
        dip_get_u32(&r, &c->arg2) != 0 ||
        dip_get_u32(&r, &c->seq) != 0 ||
        dip_reader_remaining(&r) != 0)
        return -1;
    if (c->mem_id == 0u || c->fence_id == 0u ||
        c->op < MBUS_COMPUTE_OP_DISPATCH || c->op > MBUS_COMPUTE_OP_FILL)
        return -1;
    return 0;
}

int mbus_encode_compute_done(const mbus_compute_done_t *d,
                             uint8_t *out, uint32_t cap,
                             uint32_t *len_out)
{
    dip_writer_t w;

    if (!d || !out || !len_out)
        return -1;
    dip_writer_init(&w, out, cap);
    if (dip_put_u32(&w, d->mem_id) != 0 ||
        dip_put_u32(&w, d->fence_id) != 0 ||
        dip_put_u32(&w, d->seq) != 0 ||
        dip_put_u32(&w, d->status) != 0)
        return -1;
    *len_out = dip_writer_len(&w);
    return 0;
}

int mbus_decode_compute_done(const uint8_t *buf, uint32_t len,
                             mbus_compute_done_t *d)
{
    dip_reader_t r;

    if (!buf || !d)
        return -1;
    dip_reader_init(&r, buf, len);
    if (dip_get_u32(&r, &d->mem_id) != 0 ||
        dip_get_u32(&r, &d->fence_id) != 0 ||
        dip_get_u32(&r, &d->seq) != 0 ||
        dip_get_u32(&r, &d->status) != 0 ||
        dip_reader_remaining(&r) != 0)
        return -1;
    return 0;
}

/* --- Реестр сервисов и ACL --------------------------------------------- */

static mbus_service_t *mb_service_find(mbus_bus_t *bus, const char *name)
{
    uint32_t i;

    if (!bus || !name)
        return 0;
    for (i = 0; i < MBUS_MAX_SERVICES; i++) {
        if (bus->services[i].used && mb_streq(bus->services[i].name, name))
            return &bus->services[i];
    }
    return 0;
}

int mbus_register_service(mbus_bus_t *bus, const char *name, int owner_pid)
{
    mbus_service_t *svc;

    if (!bus || !name || !name[0])
        return -1;
    if (mb_strlen(name) >= DIP_NAME_MAX)
        return -1;
    svc = mb_service_find(bus, name);
    if (!svc) {
        uint32_t i;
        for (i = 0; i < MBUS_MAX_SERVICES; i++) {
            if (!bus->services[i].used) {
                svc = &bus->services[i];
                break;
            }
        }
        if (!svc)
            return -1;
        mb_zero(svc, sizeof(*svc));
        svc->used = 1;
        (void)mb_copy_text(svc->name, sizeof(svc->name), name);
    }
    if (dip_names_register(&bus->names, name) <= 0)
        return -1;
    svc->owner_pid = owner_pid;
    svc->generation = bus->generation;
    return 0;
}

static void mb_service_path(const char *name, char *path, uint32_t cap)
{
    if (mb_streq(name, MBUS_SERVICE_KERNEL))
        (void)mb_copy_text(path, cap, MBUS_PATH_KERNEL);
    else if (mb_streq(name, MBUS_SERVICE_DISPLAY))
        (void)mb_copy_text(path, cap, MBUS_PATH_DISPLAY);
    else if (mb_streq(name, MBUS_SERVICE_METEORIT))
        (void)mb_copy_text(path, cap, MBUS_PATH_METEORIT);
    else if (mb_streq(name, MBUS_SERVICE_COMPUTE))
        (void)mb_copy_text(path, cap, MBUS_PATH_COMPUTE);
    else
        (void)mb_copy_text(path, cap, "/org/deltaos/Service");
}

void mbus_init(mbus_bus_t *bus)
{
    if (!bus)
        return;
    mb_zero(bus, sizeof(*bus));
    dip_names_init(&bus->names);
    bus->generation = 1u;
    bus->next_surface_id = 1u;
    bus->next_mem_id = 1u;
    bus->next_signal_seq = 1u;
    bus->mode_id = 1u;
    bus->output_width = 1280u;
    bus->output_height = 1024u;
    bus->output_pitch = 1280u * 4u;
    bus->output_format = 1u;
    bus->output_refresh = 60u;
    bus->dpms_on = 1;
    bus->damage_revision = 1u;
    (void)mbus_register_service(bus, MBUS_SERVICE_KERNEL, 0);
    (void)mbus_register_service(bus, MBUS_SERVICE_DISPLAY, 0);
    (void)mbus_register_service(bus, MBUS_SERVICE_METEORIT, 0);
    (void)mbus_register_service(bus, MBUS_SERVICE_COMPUTE, 0);
}

int mbus_set_service_owner(mbus_bus_t *bus, const char *name, int owner_pid)
{
    mbus_service_t *svc = mb_service_find(bus, name);

    if (!svc)
        return -1;
    svc->owner_pid = owner_pid;
    svc->generation = bus->generation;
    return 0;
}

int mbus_service_owner(const mbus_bus_t *bus, const char *name)
{
    const mbus_service_t *svc;
    uint32_t i;

    if (!bus || !name)
        return -1;
    for (i = 0; i < MBUS_MAX_SERVICES; i++) {
        svc = &bus->services[i];
        if (svc->used && mb_streq(svc->name, name))
            return svc->owner_pid;
    }
    return -1;
}

uint32_t mbus_service_generation(const mbus_bus_t *bus, const char *name)
{
    uint32_t i;

    if (!bus || !name)
        return 0;
    for (i = 0; i < MBUS_MAX_SERVICES; i++) {
        if (bus->services[i].used &&
            mb_streq(bus->services[i].name, name))
            return bus->services[i].generation;
    }
    return 0;
}

int mbus_acl_grant(mbus_bus_t *bus, const char *service, int pid,
                   uint32_t rights)
{
    mbus_service_t *svc = mb_service_find(bus, service);
    uint32_t i;

    if (!svc || pid <= 0 || rights == 0)
        return -1;
    for (i = 0; i < svc->acl_count; i++) {
        if (svc->acl[i].used && svc->acl[i].pid == pid) {
            svc->acl[i].rights |= rights;
            return 0;
        }
    }
    if (svc->acl_count >= MBUS_MAX_ACL)
        return -1;
    svc->acl[svc->acl_count].used = 1;
    svc->acl[svc->acl_count].pid = pid;
    svc->acl[svc->acl_count].rights = rights;
    svc->acl_count++;
    return 0;
}

int mbus_acl_revoke(mbus_bus_t *bus, const char *service, int pid)
{
    mbus_service_t *svc = mb_service_find(bus, service);
    uint32_t i;

    if (!svc)
        return -1;
    for (i = 0; i < svc->acl_count; i++) {
        if (svc->acl[i].used && svc->acl[i].pid == pid) {
            svc->acl[i].used = 0;
            svc->acl[i].pid = 0;
            svc->acl[i].rights = 0;
            return 0;
        }
    }
    return -1;
}

int mbus_acl_check(const mbus_bus_t *bus, const char *service, int pid,
                   uint32_t rights)
{
    const mbus_service_t *svc = 0;
    uint32_t i;

    if (!bus || !service || pid <= 0)
        return MBUS_ERR_DENIED;
    for (i = 0; i < MBUS_MAX_SERVICES; i++) {
        if (bus->services[i].used &&
            mb_streq(bus->services[i].name, service)) {
            svc = &bus->services[i];
            break;
        }
    }
    if (!svc)
        return MBUS_ERR_NOT_FOUND;
    if (svc->owner_pid == pid)
        return MBUS_OK;
    for (i = 0; i < svc->acl_count; i++) {
        if (svc->acl[i].used && svc->acl[i].pid == pid &&
            (svc->acl[i].rights & rights) == rights)
            return MBUS_OK;
    }
    return MBUS_ERR_DENIED;
}

uint32_t mbus_generation(const mbus_bus_t *bus)
{
    return bus ? bus->generation : 0;
}

void mbus_advance_generation(mbus_bus_t *bus)
{
    uint32_t i;

    if (!bus)
        return;
    bus->generation++;
    if (bus->generation == 0u)
        bus->generation = 1u;
    for (i = 0; i < MBUS_MAX_SERVICES; i++)
        if (bus->services[i].used)
            bus->services[i].generation = bus->generation;
    bus->focus_surface = 0;
    bus->commits.head = 0;
    bus->commits.tail = 0;
    bus->commits.count = 0;
    bus->damage_revision++;
}

/* --- Поверхности и права ----------------------------------------------- */

static mbus_surface_t *mb_surface_find(mbus_bus_t *bus, uint32_t id)
{
    uint32_t i;

    if (!bus || id == 0u)
        return 0;
    for (i = 0; i < MBUS_MAX_SURFACES; i++) {
        if (bus->surfaces[i].used && bus->surfaces[i].id == id)
            return &bus->surfaces[i];
    }
    return 0;
}

static int mb_surface_pid_allowed(const mbus_bus_t *bus, const mbus_surface_t *s,
                                  int pid, uint32_t rights)
{
    uint32_t i;
    int mowner = mbus_service_owner(bus, MBUS_SERVICE_METEORIT);

    if (!s || pid <= 0)
        return 0;
    if (s->owner_pid == pid || (mowner > 0 && mowner == pid))
        return 1;
    for (i = 0; i < s->acl_count; i++) {
        if (s->acl[i].used && s->acl[i].pid == pid &&
            (s->acl[i].rights & rights) == rights)
            return 1;
    }
    return 0;
}

int mbus_surface_check(const mbus_bus_t *bus, uint32_t surface_id, int pid,
                       uint32_t rights, uint32_t *generation_out)
{
    const mbus_surface_t *s;

    if (!bus)
        return MBUS_ERR_INVALID;
    if (generation_out)
        *generation_out = 0;
    for (uint32_t i = 0; i < MBUS_MAX_SURFACES; i++) {
        if (bus->surfaces[i].used && bus->surfaces[i].id == surface_id) {
            s = &bus->surfaces[i];
            if (s->generation != bus->generation)
                return MBUS_ERR_STALE_GEN;
            if (!mb_surface_pid_allowed(bus, s, pid, rights))
                return MBUS_ERR_DENIED;
            if (generation_out)
                *generation_out = s->generation;
            return MBUS_OK;
        }
    }
    return MBUS_ERR_NOT_FOUND;
}

int mbus_surface_grant(mbus_bus_t *bus, uint32_t surface_id, int pid,
                       uint32_t rights)
{
    mbus_surface_t *s = mb_surface_find(bus, surface_id);
    uint32_t i;

    if (!s || pid <= 0 || rights == 0)
        return -1;
    for (i = 0; i < s->acl_count; i++) {
        if (s->acl[i].used && s->acl[i].pid == pid) {
            s->acl[i].rights |= rights;
            return 0;
        }
    }
    if (s->acl_count >= 4u)
        return -1;
    s->acl[s->acl_count].used = 1;
    s->acl[s->acl_count].pid = pid;
    s->acl[s->acl_count].rights = rights;
    s->acl_count++;
    return 0;
}

int mbus_surface_info(const mbus_bus_t *bus, uint32_t surface_id,
                      mbus_surface_t *out)
{
    uint32_t i;

    if (!bus || !out)
        return 0;
    for (i = 0; i < MBUS_MAX_SURFACES; i++) {
        if (bus->surfaces[i].used && bus->surfaces[i].id == surface_id) {
            *out = bus->surfaces[i];
            return 1;
        }
    }
    return 0;
}

/* --- Очередь коммитов -------------------------------------------------- */

int mbus_commit_queue_count(const mbus_bus_t *bus)
{
    return bus ? (int)bus->commits.count : 0;
}

uint32_t mbus_commit_queue_dropped(const mbus_bus_t *bus)
{
    return bus ? bus->commits.dropped : 0;
}

static void mb_commit_drop_surface(mbus_bus_t *bus, uint32_t surface_id)
{
    uint32_t i, j = 0;
    mbus_surf_commit_t tmp[MBUS_COMMIT_QUEUE_MAX];

    for (i = 0; i < bus->commits.count; i++) {
        uint32_t idx = (bus->commits.head + i) % MBUS_COMMIT_QUEUE_MAX;
        if (bus->commits.items[idx].surface_id != surface_id)
            tmp[j++] = bus->commits.items[idx];
    }
    bus->commits.head = 0;
    bus->commits.tail = j % MBUS_COMMIT_QUEUE_MAX;
    bus->commits.count = j;
    for (i = 0; i < j; i++)
        bus->commits.items[i] = tmp[i];
}

int mbus_surface_commit(mbus_bus_t *bus, int sender_pid,
                        const mbus_surf_commit_t *commit, int32_t *status_out)
{
    mbus_surface_t *s;
    uint32_t gen = 0;
    int st;

    if (!bus || !commit) {
        if (status_out)
            *status_out = MBUS_ERR_INVALID;
        return -1;
    }
    st = mbus_surface_check(bus, commit->surface_id, sender_pid,
                            MBUS_SURF_RIGHT_COMMIT, &gen);
    if (st != MBUS_OK) {
        if (status_out)
            *status_out = st;
        return st;
    }
    if (commit->damage_count > MBUS_MAX_DAMAGE ||
        commit->commit_seq == 0u) {
        if (status_out)
            *status_out = MBUS_ERR_INVALID;
        return MBUS_ERR_INVALID;
    }
    s = mb_surface_find(bus, commit->surface_id);
    if (s && commit->commit_seq <= s->last_commit_seq) {
        if (status_out)
            *status_out = MBUS_ERR_INVALID;
        return MBUS_ERR_INVALID;
    }
    if (bus->commits.count >= MBUS_COMMIT_QUEUE_MAX) {
        bus->commits.head = (bus->commits.head + 1u) % MBUS_COMMIT_QUEUE_MAX;
        bus->commits.count--;
        bus->commits.dropped++;
    }
    bus->commits.items[bus->commits.tail] = *commit;
    bus->commits.tail = (bus->commits.tail + 1u) % MBUS_COMMIT_QUEUE_MAX;
    bus->commits.count++;
    if (s)
        s->last_commit_seq = commit->commit_seq;
    bus->damage_revision++;
    if (status_out)
        *status_out = MBUS_OK;
    return MBUS_OK;
}

/* --- Сигналы и SurfaceLost --------------------------------------------- */

static int mb_emit_signal(mbus_bus_t *bus, const char *interface,
                          const char *member, const uint8_t *args,
                          uint32_t args_len)
{
    uint32_t i;
    mbus_signal_t *sig = 0;

    if (!bus || !interface || !member || args_len > MBUS_SIGNAL_ARGS_MAX ||
        (args_len && !args))
        return -1;
    for (i = 0; i < MBUS_MAX_SIGNALS; i++) {
        if (!bus->signals[i].used) {
            sig = &bus->signals[i];
            break;
        }
    }
    if (!sig)
        return -1;
    mb_zero(sig, sizeof(*sig));
    sig->used = 1;
    mb_service_path(interface, sig->path, sizeof(sig->path));
    (void)mb_copy_text(sig->interface, sizeof(sig->interface), interface);
    (void)mb_copy_text(sig->member, sizeof(sig->member), member);
    if (args_len)
        mb_copy(sig->args, args, args_len);
    sig->args_len = args_len;
    sig->serial = bus->next_signal_seq++;
    if (bus->next_signal_seq == 0u)
        bus->next_signal_seq = 1u;
    return 0;
}

int mbus_pop_signal(mbus_bus_t *bus, dip_dbus_message_t *msg_out,
                    uint8_t *args_out, uint32_t args_cap,
                    uint32_t *args_len_out)
{
    uint32_t i;

    if (!bus || !msg_out)
        return 0;
    for (i = 0; i < MBUS_MAX_SIGNALS; i++) {
        mbus_signal_t *sig = &bus->signals[i];
        if (!sig->used)
            continue;
        if (sig->args_len > args_cap || (sig->args_len && !args_out))
            return -1;
        if (dip_dbus_message_init(msg_out, DIP_MSG_SIGNAL, 0, sig->serial,
                                  sig->path, sig->interface,
                                  sig->member) != 0)
            return -1;
        if (sig->args_len)
            mb_copy(args_out, sig->args, sig->args_len);
        if (args_len_out)
            *args_len_out = sig->args_len;
        msg_out->args = args_out;
        msg_out->args_len = sig->args_len;
        sig->used = 0;
        return 1;
    }
    return 0;
}

int mbus_process_exit(mbus_bus_t *bus, int pid)
{
    uint32_t i;
    int removed = 0;

    if (!bus || pid <= 0)
        return 0;
    for (i = 0; i < MBUS_MAX_SURFACES; i++) {
        mbus_surface_t *s = &bus->surfaces[i];
        uint8_t args[12];
        dip_writer_t w;

        if (!s->used || s->owner_pid != pid)
            continue;
        mb_commit_drop_surface(bus, s->id);
        dip_writer_init(&w, args, sizeof(args));
        (void)dip_put_u32(&w, s->id);
        (void)dip_put_u32(&w, (uint32_t)pid);
        (void)dip_put_u32(&w, s->generation);
        (void)mb_emit_signal(bus, MBUS_SERVICE_METEORIT, "SurfaceLost",
                             args, dip_writer_len(&w));
        if (bus->focus_surface == s->id)
            bus->focus_surface = 0;
        s->lost = 1;
        s->used = 0;
        removed++;
        bus->damage_revision++;
    }
    if (removed)
        bus->damage_revision++;
    return removed;
}

/* --- Control-plane ----------------------------------------------------- */

static void mb_reply_init(mbus_reply_t *reply, int32_t status)
{
    dip_writer_t w;

    if (!reply)
        return;
    mb_zero(reply, sizeof(*reply));
    reply->status = status;
    dip_writer_init(&w, reply->args, sizeof(reply->args));
    (void)dip_put_i32(&w, status);
    reply->args_len = dip_writer_len(&w);
}

static void mb_reply_append_u32(mbus_reply_t *reply, uint32_t v)
{
    dip_writer_t w;

    if (!reply)
        return;
    dip_writer_init(&w, reply->args, sizeof(reply->args));
    w.pos = reply->args_len;
    if (dip_put_u32(&w, v) == 0)
        reply->args_len = dip_writer_len(&w);
}

static void mb_reply_append_str(mbus_reply_t *reply, const char *s)
{
    dip_writer_t w;

    if (!reply || !s)
        return;
    dip_writer_init(&w, reply->args, sizeof(reply->args));
    w.pos = reply->args_len;
    if (dip_put_str(&w, s) == 0)
        reply->args_len = dip_writer_len(&w);
}

static mbus_surface_t *mb_surface_alloc(mbus_bus_t *bus, int owner_pid,
                                        uint32_t width, uint32_t height,
                                        uint32_t format)
{
    uint32_t i;

    if (!bus || owner_pid <= 0 || width == 0 || height == 0 ||
        width > 4096u || height > 2160u)
        return 0;
    for (i = 0; i < MBUS_MAX_SURFACES; i++) {
        if (!bus->surfaces[i].used) {
            mbus_surface_t *s = &bus->surfaces[i];
            mb_zero(s, sizeof(*s));
            s->used = 1;
            s->id = bus->next_surface_id++;
            s->owner_pid = owner_pid;
            s->generation = bus->generation;
            s->mem_id = bus->next_mem_id++;
            s->width = width;
            s->height = height;
            s->pitch = width * 4u;
            s->size = s->pitch * height;
            s->format = format ? format : 1u;
            return s;
        }
    }
    return 0;
}

static int mb_handle_display(mbus_bus_t *bus, int sender_pid,
                             const char *member, const uint8_t *args,
                             uint32_t args_len, mbus_reply_t *reply)
{
    dip_reader_t r;

    if (mb_streq(member, "SetResolution")) {
        uint32_t w = 0, h = 0, refresh = 0, flags = 0;
        int st = mbus_acl_check(bus, MBUS_SERVICE_DISPLAY, sender_pid,
                                MBUS_RIGHT_CONTROL);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (!args) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        dip_reader_init(&r, args, args_len);
        if (dip_get_u32(&r, &w) != 0 || dip_get_u32(&r, &h) != 0 ||
            dip_get_u32(&r, &refresh) != 0 || dip_get_u32(&r, &flags) != 0 ||
            dip_reader_remaining(&r) != 0) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        (void)flags;
        if (w < 320u || h < 200u || w > 4096u || h > 2160u) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        bus->output_width = w;
        bus->output_height = h;
        bus->output_pitch = w * 4u;
        bus->output_refresh = refresh ? refresh : 60u;
        bus->mode_id++;
        mb_reply_init(reply, MBUS_OK);
        mb_reply_append_u32(reply, bus->mode_id);
        {
            uint8_t sargs[16];
            dip_writer_t ww;
            dip_writer_init(&ww, sargs, sizeof(sargs));
            (void)dip_put_u32(&ww, w);
            (void)dip_put_u32(&ww, h);
            (void)dip_put_u32(&ww, bus->output_refresh);
            (void)dip_put_u32(&ww, bus->output_format);
            (void)mb_emit_signal(bus, MBUS_SERVICE_DISPLAY, "OutputChanged",
                                 sargs, dip_writer_len(&ww));
        }
        return 0;
    }
    if (mb_streq(member, "GetOutputs")) {
        int st = mbus_acl_check(bus, MBUS_SERVICE_DISPLAY, sender_pid,
                                MBUS_RIGHT_READ);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        mb_reply_init(reply, MBUS_OK);
        mb_reply_append_u32(reply, 1u);
        mb_reply_append_str(reply, "card0");
        mb_reply_append_u32(reply, bus->output_width);
        mb_reply_append_u32(reply, bus->output_height);
        mb_reply_append_u32(reply, bus->output_pitch);
        mb_reply_append_u32(reply, bus->output_format);
        return 0;
    }
    if (mb_streq(member, "Dpms")) {
        uint32_t on = 0;
        int st = mbus_acl_check(bus, MBUS_SERVICE_DISPLAY, sender_pid,
                                MBUS_RIGHT_CONTROL);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (!args) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        dip_reader_init(&r, args, args_len);
        if (dip_get_u32(&r, &on) != 0 || dip_reader_remaining(&r) != 0 ||
            on > 1u) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        bus->dpms_on = (int)on;
        mb_reply_init(reply, MBUS_OK);
        return 0;
    }
    mb_reply_init(reply, MBUS_ERR_INVALID);
    return 0;
}

static int mb_handle_meteorit(mbus_bus_t *bus, int sender_pid,
                              const char *member, const uint8_t *args,
                              uint32_t args_len, mbus_reply_t *reply)
{
    dip_reader_t r;

    if (mb_streq(member, "CreateSurface")) {
        uint32_t w = 0, h = 0, fmt = 0;
        mbus_surface_t *s;
        int st = mbus_acl_check(bus, MBUS_SERVICE_METEORIT, sender_pid,
                                MBUS_RIGHT_WRITE);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (!args) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        dip_reader_init(&r, args, args_len);
        if (dip_get_u32(&r, &w) != 0 || dip_get_u32(&r, &h) != 0 ||
            dip_get_u32(&r, &fmt) != 0 || dip_reader_remaining(&r) != 0) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        s = mb_surface_alloc(bus, sender_pid, w, h, fmt);
        if (!s) {
            mb_reply_init(reply, MBUS_ERR_NO_RESOURCES);
            return 0;
        }
        mb_reply_init(reply, MBUS_OK);
        mb_reply_append_u32(reply, s->id);
        mb_reply_append_u32(reply, s->generation);
        mb_reply_append_u32(reply, s->id);
        return 0;
    }
    if (mb_streq(member, "DestroySurface")) {
        uint32_t id = 0, gen = 0;
        mbus_surface_t *s;
        int st = mbus_acl_check(bus, MBUS_SERVICE_METEORIT, sender_pid,
                                MBUS_RIGHT_WRITE);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (!args) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        dip_reader_init(&r, args, args_len);
        if (dip_get_u32(&r, &id) != 0 || dip_reader_remaining(&r) != 0) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        st = mbus_surface_check(bus, id, sender_pid, 0, &gen);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        s = mb_surface_find(bus, id);
        if (!s) {
            mb_reply_init(reply, MBUS_ERR_NOT_FOUND);
            return 0;
        }
        mb_commit_drop_surface(bus, id);
        if (bus->focus_surface == id)
            bus->focus_surface = 0;
        s->used = 0;
        bus->damage_revision++;
        mb_reply_init(reply, MBUS_OK);
        return 0;
    }
    if (mb_streq(member, "RequestFocus")) {
        uint32_t id = 0, gen = 0, i;
        int st = mbus_acl_check(bus, MBUS_SERVICE_METEORIT, sender_pid,
                                MBUS_RIGHT_WRITE);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (!args) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        dip_reader_init(&r, args, args_len);
        if (dip_get_u32(&r, &id) != 0 || dip_reader_remaining(&r) != 0) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        st = mbus_surface_check(bus, id, sender_pid,
                                MBUS_SURF_RIGHT_FOCUS, &gen);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        for (i = 0; i < MBUS_MAX_SURFACES; i++)
            bus->surfaces[i].focus = 0;
        bus->focus_surface = id;
        {
            mbus_surface_t *s = mb_surface_find(bus, id);
            if (s)
                s->focus = 1;
        }
        mb_reply_init(reply, MBUS_OK);
        return 0;
    }
    (void)bus;
    (void)sender_pid;
    mb_reply_init(reply, MBUS_ERR_INVALID);
    return 0;
}

static int mb_handle_compute(mbus_bus_t *bus, int sender_pid,
                             const char *member, const uint8_t *args,
                             uint32_t args_len, mbus_reply_t *reply)
{
    dip_reader_t r;

    if (mb_streq(member, "Submit")) {
        uint32_t mem_id = 0, fence_id = 0, op = 0, a0 = 0, a1 = 0, a2 = 0;
        int st = mbus_acl_check(bus, MBUS_SERVICE_COMPUTE, sender_pid,
                                MBUS_RIGHT_WRITE);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (!args) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        dip_reader_init(&r, args, args_len);
        if (dip_get_u32(&r, &mem_id) != 0 ||
            dip_get_u32(&r, &fence_id) != 0 ||
            dip_get_u32(&r, &op) != 0 ||
            dip_get_u32(&r, &a0) != 0 ||
            dip_get_u32(&r, &a1) != 0 ||
            dip_get_u32(&r, &a2) != 0 ||
            dip_reader_remaining(&r) != 0)
            st = MBUS_ERR_INVALID;
        else if (mem_id == 0u || fence_id == 0u ||
                 op < MBUS_COMPUTE_OP_DISPATCH ||
                 op > MBUS_COMPUTE_OP_FILL)
            st = MBUS_ERR_INVALID;
        else
            st = MBUS_OK;
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        bus->compute_submits++;
        bus->compute_seq++;
        bus->last_compute_mem_id = mem_id;
        bus->last_compute_fence_id = fence_id;
        mb_reply_init(reply, MBUS_OK);
        mb_reply_append_u32(reply, bus->compute_seq);
        mb_reply_append_u32(reply, mem_id);
        mb_reply_append_u32(reply, fence_id);
        return 0;
    }
    if (mb_streq(member, "WaitFence")) {
        uint32_t fence_id = 0, timeout_ms = 0;
        int st = mbus_acl_check(bus, MBUS_SERVICE_COMPUTE, sender_pid,
                                MBUS_RIGHT_READ);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (!args) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        dip_reader_init(&r, args, args_len);
        if (dip_get_u32(&r, &fence_id) != 0 ||
            dip_get_u32(&r, &timeout_ms) != 0 ||
            dip_reader_remaining(&r) != 0 || fence_id == 0u) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        (void)timeout_ms;
        if (fence_id != bus->last_compute_fence_id) {
            mb_reply_init(reply, MBUS_ERR_NOT_FOUND);
            return 0;
        }
        mb_reply_init(reply, MBUS_OK);
        mb_reply_append_u32(reply, bus->compute_seq);
        mb_reply_append_u32(reply, bus->last_compute_mem_id);
        return 0;
    }
    if (mb_streq(member, "GetInfo")) {
        int st = mbus_acl_check(bus, MBUS_SERVICE_COMPUTE, sender_pid,
                                MBUS_RIGHT_READ);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        mb_reply_init(reply, MBUS_OK);
        mb_reply_append_u32(reply, bus->compute_submits);
        mb_reply_append_u32(reply, bus->compute_seq);
        mb_reply_append_u32(reply, bus->last_compute_mem_id);
        mb_reply_append_u32(reply, bus->last_compute_fence_id);
        return 0;
    }
    mb_reply_init(reply, MBUS_ERR_INVALID);
    return 0;
}

int mbus_handle_control(mbus_bus_t *bus, int sender_pid,
                        const dip_dbus_message_t *msg, mbus_reply_t *reply)
{
    int id;
    int st;

    if (!bus || !msg || !reply)
        return -1;
    if (!bus->services[0].used) {
        mb_reply_init(reply, MBUS_ERR_INVALID);
        return 0;
    }
    id = dip_names_lookup(&bus->names, msg->interface);
    if (id <= 0) {
        mb_reply_init(reply, MBUS_ERR_NOT_FOUND);
        return 0;
    }
    if (msg->destination != 0 && msg->destination != (uint16_t)id) {
        mb_reply_init(reply, MBUS_ERR_NOT_FOUND);
        return 0;
    }
    if (msg->destination == 0) {
        mb_reply_init(reply, MBUS_ERR_NOT_FOUND);
        return 0;
    }
    if (mb_streq(msg->interface, MBUS_SERVICE_DISPLAY))
        return mb_handle_display(bus, sender_pid, msg->member, msg->args,
                                 msg->args_len, reply);
    if (mb_streq(msg->interface, MBUS_SERVICE_METEORIT))
        return mb_handle_meteorit(bus, sender_pid, msg->member, msg->args,
                                  msg->args_len, reply);
    if (mb_streq(msg->interface, MBUS_SERVICE_COMPUTE))
        return mb_handle_compute(bus, sender_pid, msg->member, msg->args,
                                 msg->args_len, reply);
    if (mb_streq(msg->interface, MBUS_SERVICE_KERNEL)) {
        st = mbus_acl_check(bus, MBUS_SERVICE_KERNEL, sender_pid,
                            MBUS_RIGHT_WRITE);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        if (mb_streq(msg->member, "DriverEvent")) {
            dip_reader_t r;
            char driver[32];
            uint32_t state = 0, gen = 0;
            uint8_t sargs[64];
            dip_writer_t w;
            if (!msg->args) {
                mb_reply_init(reply, MBUS_ERR_INVALID);
                return 0;
            }
            dip_reader_init(&r, msg->args, msg->args_len);
            if (dip_get_str(&r, driver, sizeof(driver)) != 0 ||
                dip_get_u32(&r, &state) != 0 ||
                dip_get_u32(&r, &gen) != 0 ||
                dip_reader_remaining(&r) != 0 || !driver[0]) {
                mb_reply_init(reply, MBUS_ERR_INVALID);
                return 0;
            }
            dip_writer_init(&w, sargs, sizeof(sargs));
            (void)dip_put_str(&w, driver);
            (void)dip_put_u32(&w, state);
            (void)dip_put_u32(&w, gen);
            (void)mb_emit_signal(bus, MBUS_SERVICE_KERNEL, "DriverEvent",
                                 sargs, dip_writer_len(&w));
            mb_reply_init(reply, MBUS_OK);
            return 0;
        }
        mb_reply_init(reply, MBUS_ERR_INVALID);
        return 0;
    }
    mb_reply_init(reply, MBUS_ERR_NOT_FOUND);
    return 0;
}

int mbus_handle_fast(mbus_bus_t *bus, int sender_pid, uint16_t msg_type,
                     const uint8_t *payload, uint32_t payload_len,
                     mbus_reply_t *reply)
{
    if (!bus || !reply)
        return -1;
    if (msg_type == MBUS_MSG_MEM_ATTACH) {
        mbus_mem_attach_t m;
        mbus_surface_t *s;
        uint32_t gen = 0;
        int st;
        if (mbus_decode_mem_attach(payload, payload_len, &m) != 0) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        st = mbus_surface_check(bus, m.surface_id, sender_pid,
                                MBUS_SURF_RIGHT_COMMIT, &gen);
        if (st != MBUS_OK) {
            mb_reply_init(reply, st);
            return 0;
        }
        s = mb_surface_find(bus, m.surface_id);
        if (!s) {
            mb_reply_init(reply, MBUS_ERR_NOT_FOUND);
            return 0;
        }
        s->mem_id = m.mem_id;
        s->size = m.size;
        s->pitch = m.pitch;
        s->format = m.format;
        s->domain_mask = m.domain_mask;
        mb_reply_init(reply, MBUS_OK);
        return 0;
    }
    if (msg_type == MBUS_MSG_SURF_COMMIT) {
        mbus_surf_commit_t c;
        int32_t st = MBUS_ERR_INVALID;
        if (mbus_decode_surf_commit(payload, payload_len, &c) != 0) {
            mb_reply_init(reply, MBUS_ERR_INVALID);
            return 0;
        }
        st = mbus_surface_commit(bus, sender_pid, &c, &st);
        mb_reply_init(reply, st);
        return 0;
    }
    mb_reply_init(reply, MBUS_ERR_INVALID);
    return 0;
}

int mbus_client_call(mbus_bus_t *bus, int sender_pid, const char *interface,
                     const char *member, const uint8_t *args,
                     uint32_t args_len, mbus_reply_t *reply)
{
    dip_dbus_message_t msg;
    int id;
    char path[DIP_DBUS_PATH_MAX];

    if (!bus || !interface || !member || !reply)
        return -1;
    id = dip_names_lookup(&bus->names, interface);
    if (id <= 0)
        return -1;
    mb_service_path(interface, path, sizeof(path));
    if (dip_dbus_message_init(&msg, DIP_MSG_CALL, (uint16_t)id,
                              bus->next_signal_seq++, path, interface,
                              member) != 0)
        return -1;
    msg.args = args;
    msg.args_len = args_len;
    return mbus_handle_control(bus, sender_pid, &msg, reply);
}
