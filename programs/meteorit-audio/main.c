/* programs/meteorit-audio/main.c — единый аудиосервер DeltaOS (PipeWire-style).
 * Единолично владеет аудиовыходом/входом: декодирует любые поддерживаемые
 * форматы, смешивает несколько потоков в канонический S16 stereo 48 кГц и
 * передаёт результат активному аудиодрайверу через общее shm-кольцо. */
#include "libdelta.h"
#include "meteorit_audio.h"
#include "meteorit_audio_driver.h"
#include "system/audio/delta_audio_server.h"
#include <pthread.h>

#define MA_QUEUE_CAP 16u
#define MA_MAX_STREAMS 8u
#define MA_PERIOD_FRAMES AUDIO_STREAM_PERIOD_FRAMES
#define MA_RATE 48000u

static char g_queue[MA_QUEUE_CAP][METEORIT_AUDIO_EVENT_MAX];
static volatile unsigned g_q_head;
static volatile unsigned g_q_tail;

typedef struct ma_stream {
    int active;
    meteorit_audio_sound_t sound;
    uint32_t pos;
    uint32_t total;
} ma_stream_t;

static ma_stream_t g_streams[MA_MAX_STREAMS];
static int16_t g_mix[MA_PERIOD_FRAMES * 2u];
static int16_t g_tmp[MA_PERIOD_FRAMES * 2u];
static float g_mixf[MA_PERIOD_FRAMES * 2u];
static float g_devf[MA_PERIOD_FRAMES * 2u];
static float g_srcf[MA_PERIOD_FRAMES * 2u];

static delta_audio_server_t g_audio_server;
static volatile int g_graph_lock;

typedef struct {
    uint32_t phase_q16;
    int32_t prev_l, prev_r;
    int32_t cur_l, cur_r;
    int have_cur;
} ma_rs_state_t;

static ma_rs_state_t g_rs[MAX_NODES];

static int g_drv_pid = -1;
static int g_drv_shm_id = -1;
static uint8_t *g_drv_mem;
static struct audio_stream_ring *g_drv_ring;
static int g_drv_started;

static char *ma_put(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *ma_uint(char *p, uint32_t v)
{
    char tmp[16];
    unsigned n = 0u;
    if (!v) {
        *p++ = '0';
        return p;
    }
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static void ma_zero(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static void ma_name_copy(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0u;
    if (!dst || cap == 0u)
        return;
    if (src) {
        while (i + 1u < cap && src[i]) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void ma_graph_lock(void)
{
    while (__sync_lock_test_and_set(&g_graph_lock, 1))
        delta_yield();
}

static void ma_graph_unlock(void)
{
    __sync_lock_release(&g_graph_lock);
}

static audio_node_t *ma_node_find_locked(uint32_t id)
{
    unsigned i;
    if (!id)
        return 0;
    for (i = 0u; i < MAX_NODES; i++)
        if (g_audio_server.nodes[i].id == id)
            return &g_audio_server.nodes[i];
    return 0;
}

static audio_port_t *ma_port_find_locked(uint32_t id)
{
    unsigned i;
    if (!id)
        return 0;
    for (i = 0u; i < MAX_PORTS; i++)
        if (g_audio_server.ports[i].id == id)
            return &g_audio_server.ports[i];
    return 0;
}

static audio_link_t *ma_link_find_locked(uint32_t id)
{
    unsigned i;
    if (!id)
        return 0;
    for (i = 0u; i < MAX_LINKS; i++)
        if (g_audio_server.links[i].id == id)
            return &g_audio_server.links[i];
    return 0;
}

static uint32_t ma_port_create_locked(uint32_t node_id, int is_input,
                                      uint32_t channels)
{
    unsigned i;
    for (i = 0u; i < MAX_PORTS; i++) {
        audio_port_t *p = &g_audio_server.ports[i];
        if (p->id != 0u)
            continue;
        p->id = g_audio_server.next_port_id++;
        if (p->id == 0u)
            p->id = g_audio_server.next_port_id++;
        p->node_id = node_id;
        p->is_input = is_input;
        p->channels = channels ? channels : DELTA_AUDIO_CHANNELS;
        return p->id;
    }
    return 0u;
}

static uint32_t ma_link_create_locked(uint32_t out_port_id,
                                      uint32_t in_port_id, float volume)
{
    audio_port_t *op = ma_port_find_locked(out_port_id);
    audio_port_t *ip = ma_port_find_locked(in_port_id);
    unsigned i;
    if (!op || !ip || op->is_input || !ip->is_input)
        return 0u;
    if (!ma_node_find_locked(op->node_id) || !ma_node_find_locked(ip->node_id))
        return 0u;
    if (volume < 0.0f)
        volume = 0.0f;
    if (volume > 1.0f)
        volume = 1.0f;
    for (i = 0u; i < MAX_LINKS; i++) {
        audio_link_t *l = &g_audio_server.links[i];
        if (l->id != 0u)
            continue;
        l->id = g_audio_server.next_link_id++;
        if (l->id == 0u)
            l->id = g_audio_server.next_link_id++;
        l->output_port_id = out_port_id;
        l->input_port_id = in_port_id;
        l->volume = volume;
        return l->id;
    }
    return 0u;
}

static void ma_server_init(void)
{
    unsigned i;
    audio_node_t *mixer = 0;

    ma_zero(&g_audio_server, (unsigned)sizeof(g_audio_server));
    ma_zero(g_rs, (unsigned)sizeof(g_rs));
    g_audio_server.next_node_id = 1u;
    g_audio_server.next_port_id = 1u;
    g_audio_server.next_link_id = 1u;
    g_audio_server.server_pid = delta_getpid();
    for (i = 0u; i < MAX_NODES; i++) {
        if (g_audio_server.nodes[i].id == 0u) {
            mixer = &g_audio_server.nodes[i];
            break;
        }
    }
    if (!mixer)
        return;
    mixer->id = g_audio_server.next_node_id++;
    mixer->type = NODE_TYPE_MIXER;
    mixer->active = 1;
    mixer->sample_rate = DELTA_AUDIO_RATE;
    mixer->channels = DELTA_AUDIO_CHANNELS;
    mixer->format = DELTA_AUDIO_FMT_S16LE;
    mixer->latency_ms = 20u;
    ma_name_copy(mixer->name, "main-mixer", (unsigned)sizeof(mixer->name));
    g_audio_server.mixer_node_id = mixer->id;
    g_audio_server.mixer_input_port_id =
        ma_port_create_locked(mixer->id, 1, DELTA_AUDIO_CHANNELS);
    g_audio_server.mixer_output_port_id =
        ma_port_create_locked(mixer->id, 0, DELTA_AUDIO_CHANNELS);
}

/* Зарегистрировать открытый аудиодрайвер как DEVICE_SINK и связать
 * выход основного микшера с входом устройства. */
static void ma_device_register_output(const char *name)
{
    unsigned i;
    int node_slot = -1, dev_slot = -1;
    audio_node_t *node;
    audio_device_t *dev;
    uint32_t port_id;

    ma_graph_lock();
    for (i = 0u; i < MAX_DEVICES; i++) {
        if (g_audio_server.devices[i].id == 0u) {
            dev_slot = (int)i;
            break;
        }
    }
    for (i = 0u; i < MAX_NODES; i++) {
        if (g_audio_server.nodes[i].id == 0u) {
            node_slot = (int)i;
            break;
        }
    }
    if (dev_slot < 0 || node_slot < 0) {
        ma_graph_unlock();
        return;
    }
    node = &g_audio_server.nodes[node_slot];
    ma_zero(node, (unsigned)sizeof(*node));
    node->id = g_audio_server.next_node_id++;
    if (node->id == 0u)
        node->id = g_audio_server.next_node_id++;
    node->type = NODE_TYPE_DEVICE_SINK;
    node->active = 1;
    node->sample_rate = DELTA_AUDIO_RATE;
    node->channels = DELTA_AUDIO_CHANNELS;
    node->format = DELTA_AUDIO_FMT_S16LE;
    node->latency_ms = 20u;
    ma_name_copy(node->name, name ? name : "output",
                 (unsigned)sizeof(node->name));
    port_id = ma_port_create_locked(node->id, 1, DELTA_AUDIO_CHANNELS);
    if (!port_id) {
        ma_zero(node, (unsigned)sizeof(*node));
        ma_graph_unlock();
        return;
    }
    dev = &g_audio_server.devices[dev_slot];
    ma_zero(dev, (unsigned)sizeof(*dev));
    dev->id = (uint32_t)(dev_slot + 1);
    dev->type = 0;
    dev->node_id = node->id;
    ma_name_copy(dev->name, name ? name : "output",
                 (unsigned)sizeof(dev->name));
    if (g_audio_server.mixer_output_port_id)
        (void)ma_link_create_locked(g_audio_server.mixer_output_port_id,
                                    port_id, 1.0f);
    ma_graph_unlock();
}

static void ma_fill_resp_counts(struct delta_audio_server_resp *resp)
{
    unsigned i;
    resp->mixer_node_id = g_audio_server.mixer_node_id;
    resp->mixer_input_port_id = g_audio_server.mixer_input_port_id;
    resp->mixer_output_port_id = g_audio_server.mixer_output_port_id;
    resp->sample_rate = DELTA_AUDIO_RATE;
    resp->channels = DELTA_AUDIO_CHANNELS;
    resp->devices = 0u;
    resp->nodes = 0u;
    resp->links = 0u;
    for (i = 0u; i < MAX_DEVICES; i++)
        if (g_audio_server.devices[i].id)
            resp->devices++;
    for (i = 0u; i < MAX_NODES; i++)
        if (g_audio_server.nodes[i].id)
            resp->nodes++;
    for (i = 0u; i < MAX_LINKS; i++)
        if (g_audio_server.links[i].id)
            resp->links++;
}

static void ma_server_handle_msg(const struct delta_audio_server_msg *m,
                                 struct delta_audio_server_resp *resp)
{
    ma_zero(resp, (unsigned)sizeof(*resp));
    resp->status = (uint32_t)-1;
    ma_graph_lock();
    switch (m->type) {
    case AUDIO_MSG_CREATE_NODE: {
        node_type_t nt = (node_type_t)m->node_type;
        int slot = -1;
        unsigned i;
        audio_node_t *node;
        uint32_t port_id = 0u, link_id = 0u;

        if ((int)nt < (int)NODE_TYPE_APP_SOURCE ||
            (int)nt > (int)NODE_TYPE_EFFECT)
            break;
        for (i = 0u; i < MAX_NODES; i++) {
            if (g_audio_server.nodes[i].id == 0u) {
                slot = (int)i;
                break;
            }
        }
        if (slot < 0)
            break;
        node = &g_audio_server.nodes[slot];
        ma_zero(node, (unsigned)sizeof(*node));
        node->id = g_audio_server.next_node_id++;
        if (node->id == 0u)
            node->id = g_audio_server.next_node_id++;
        node->type = nt;
        node->active = 1;
        node->sample_rate = m->sample_rate ? m->sample_rate : DELTA_AUDIO_RATE;
        node->channels = m->channels ? m->channels : DELTA_AUDIO_CHANNELS;
        if (node->channels > 2u)
            node->channels = 2u;
        node->format = m->format ? m->format : DELTA_AUDIO_FMT_S16LE;
        node->shm_id = m->shm_id;
        node->buffer_size = m->buffer_frames ? m->buffer_frames
                                             : DELTA_AUDIO_RING_FRAMES;
        node->latency_ms = 20u;
        ma_name_copy(node->name, m->name, (unsigned)sizeof(node->name));
        if (!node->name[0])
            ma_name_copy(node->name, "node", (unsigned)sizeof(node->name));
        if (m->shm_id > 0u) {
            uint8_t *mem = (uint8_t *)delta_shm_attach((int)m->shm_id);
            if (!mem) {
                ma_zero(node, (unsigned)sizeof(*node));
                break;
            }
            node->shm_mem = mem;
            node->ring = (struct delta_audio_ring *)(void *)mem;
            if (node->ring->capacity_frames == 0u)
                node->ring->capacity_frames =
                    (DELTA_AUDIO_RING_BYTES - DELTA_AUDIO_RING_HEADER) / 4u;
            if (node->ring->sample_rate == 0u)
                node->ring->sample_rate = node->sample_rate;
            if (node->ring->channels == 0u)
                node->ring->channels = node->channels;
        }
        ma_zero(&g_rs[slot], (unsigned)sizeof(g_rs[slot]));
        if (nt == NODE_TYPE_APP_SOURCE || nt == NODE_TYPE_DEVICE_SOURCE)
            port_id = ma_port_create_locked(node->id, 0, node->channels);
        else if (nt == NODE_TYPE_APP_SINK || nt == NODE_TYPE_DEVICE_SINK)
            port_id = ma_port_create_locked(node->id, 1, node->channels);
        else {
            uint32_t ip = ma_port_create_locked(node->id, 1, node->channels);
            uint32_t op = ma_port_create_locked(node->id, 0, node->channels);
            port_id = ip ? ip : op;
        }
        if (!port_id) {
            if (node->shm_mem)
                (void)delta_shm_detach(node->shm_mem);
            ma_zero(node, (unsigned)sizeof(*node));
            break;
        }
        if ((m->flags & AUDIO_NODE_FLAG_AUTOLINK) &&
            (nt == NODE_TYPE_APP_SOURCE || nt == NODE_TYPE_DEVICE_SOURCE) &&
            g_audio_server.mixer_input_port_id) {
            float vol = m->volume > 0.0f ? m->volume : 1.0f;
            if (vol > 1.0f)
                vol = 1.0f;
            link_id = ma_link_create_locked(port_id,
                                            g_audio_server.mixer_input_port_id,
                                            vol);
        }
        resp->status = 0u;
        resp->node_id = node->id;
        resp->port_id = port_id;
        resp->link_id = link_id;
        break;
    }
    case AUDIO_MSG_CREATE_LINK: {
        uint32_t id = ma_link_create_locked(m->output_port_id,
                                            m->input_port_id, m->volume);
        if (id) {
            resp->status = 0u;
            resp->link_id = id;
        }
        break;
    }
    case AUDIO_MSG_SET_LINK_VOLUME: {
        audio_link_t *l = ma_link_find_locked(m->link_id);
        if (l) {
            float v = m->volume;
            if (v < 0.0f)
                v = 0.0f;
            if (v > 1.0f)
                v = 1.0f;
            l->volume = v;
            resp->status = 0u;
        }
        break;
    }
    case AUDIO_MSG_DESTROY_NODE: {
        audio_node_t *node = ma_node_find_locked(m->node_id);
        unsigned i;
        int slot;
        if (!node || node->id == g_audio_server.mixer_node_id)
            break;
        for (i = 0u; i < MAX_LINKS; i++) {
            audio_link_t *l = &g_audio_server.links[i];
            audio_port_t *op, *ip;
            if (!l->id)
                continue;
            op = ma_port_find_locked(l->output_port_id);
            ip = ma_port_find_locked(l->input_port_id);
            if ((op && op->node_id == node->id) ||
                (ip && ip->node_id == node->id))
                ma_zero(l, (unsigned)sizeof(*l));
        }
        for (i = 0u; i < MAX_PORTS; i++) {
            if (g_audio_server.ports[i].id &&
                g_audio_server.ports[i].node_id == node->id)
                ma_zero(&g_audio_server.ports[i],
                        (unsigned)sizeof(g_audio_server.ports[i]));
        }
        for (i = 0u; i < MAX_DEVICES; i++) {
            if (g_audio_server.devices[i].id &&
                g_audio_server.devices[i].node_id == node->id)
                ma_zero(&g_audio_server.devices[i],
                        (unsigned)sizeof(g_audio_server.devices[i]));
        }
        if (node->shm_mem)
            (void)delta_shm_detach(node->shm_mem);
        slot = (int)(node - g_audio_server.nodes);
        if (slot >= 0 && slot < (int)MAX_NODES)
            ma_zero(&g_rs[slot], (unsigned)sizeof(g_rs[slot]));
        ma_zero(node, (unsigned)sizeof(*node));
        resp->status = 0u;
        break;
    }
    case AUDIO_MSG_DESTROY_LINK: {
        audio_link_t *l = ma_link_find_locked(m->link_id);
        if (l) {
            ma_zero(l, (unsigned)sizeof(*l));
            resp->status = 0u;
        }
        break;
    }
    case AUDIO_MSG_QUERY:
        resp->status = 0u;
        break;
    case AUDIO_MSG_SET_DEVICE_ROUTE:
        if (m->output_port_id && m->input_port_id) {
            uint32_t id = ma_link_create_locked(m->output_port_id,
                                                m->input_port_id, m->volume);
            if (id) {
                resp->status = 0u;
                resp->link_id = id;
            }
        } else {
            resp->status = 0u;
        }
        break;
    default:
        break;
    }
    ma_fill_resp_counts(resp);
    ma_graph_unlock();
}

static int ma_graph_has_active(void)
{
    unsigned i;
    int active = 0;
    ma_graph_lock();
    for (i = 0u; i < MAX_NODES; i++) {
        audio_node_t *n = &g_audio_server.nodes[i];
        if (n->id && n->active && n->ring &&
            (n->type == NODE_TYPE_APP_SOURCE ||
             n->type == NODE_TYPE_DEVICE_SOURCE)) {
            active = 1;
            break;
        }
    }
    ma_graph_unlock();
    return active;
}

/* Прочитать один период из shm-кольца клиента в float stereo 48 кГц. */
static void ma_read_source(audio_node_t *n, float *out, uint32_t frames)
{
    struct delta_audio_ring *ring = n->ring;
    uint8_t *base;
    uint32_t cap, rd, wr, avail, i, ch, sr, got, slot;
    ma_rs_state_t *st;

    if (!ring || !n->shm_mem)
        return;
    cap = ring->capacity_frames;
    if (cap == 0u)
        return;
    base = n->shm_mem + DELTA_AUDIO_RING_HEADER;
    ch = n->channels ? n->channels : DELTA_AUDIO_CHANNELS;
    sr = n->sample_rate ? n->sample_rate : DELTA_AUDIO_RATE;
    rd = ring->read_frames;
    wr = ring->write_frames;
    avail = wr - rd;
    if (avail > cap) {
        rd = wr;
        avail = 0u;
    }

    if (sr == DELTA_AUDIO_RATE) {
        got = avail > frames ? frames : avail;
        for (i = 0u; i < got; i++) {
            uint32_t idx = (rd + i) % cap;
            const uint8_t *p = base + idx * 4u;
            int16_t l = (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
            int16_t r = (ch >= 2u)
                            ? (int16_t)((uint16_t)p[2] |
                                        ((uint16_t)p[3] << 8))
                            : l;
            out[i * 2u] = (float)l / 32768.0f;
            out[i * 2u + 1u] = (float)r / 32768.0f;
        }
        ring->read_frames = rd + got;
        return;
    }

    slot = (uint32_t)(n - g_audio_server.nodes);
    if (slot >= MAX_NODES)
        return;
    st = &g_rs[slot];
    {
        uint32_t left = avail;
        uint32_t rpos = rd;
        uint32_t step = (uint32_t)(((uint64_t)sr << 16) /
                                   (uint64_t)DELTA_AUDIO_RATE);
        if (step == 0u)
            step = 1u;
        if (!st->have_cur) {
            if (left > 0u) {
                const uint8_t *p = base + (rpos % cap) * 4u;
                int16_t l = (int16_t)((uint16_t)p[0] |
                                      ((uint16_t)p[1] << 8));
                int16_t r = (ch >= 2u)
                                ? (int16_t)((uint16_t)p[2] |
                                            ((uint16_t)p[3] << 8))
                                : l;
                st->cur_l = l;
                st->cur_r = r;
                rpos++;
                left--;
            } else {
                st->cur_l = 0;
                st->cur_r = 0;
            }
            st->prev_l = st->cur_l;
            st->prev_r = st->cur_r;
            st->phase_q16 = 0u;
            st->have_cur = 1;
        }
        for (i = 0u; i < frames; i++) {
            float frac = (float)(st->phase_q16 & 0xFFFFu) / 65536.0f;
            float l = (float)st->prev_l +
                      ((float)st->cur_l - (float)st->prev_l) * frac;
            float r = (float)st->prev_r +
                      ((float)st->cur_r - (float)st->prev_r) * frac;
            out[i * 2u] = l / 32768.0f;
            out[i * 2u + 1u] = r / 32768.0f;
            st->phase_q16 += step;
            while (st->phase_q16 >= 65536u) {
                st->phase_q16 -= 65536u;
                st->prev_l = st->cur_l;
                st->prev_r = st->cur_r;
                if (left > 0u) {
                    const uint8_t *p = base + (rpos % cap) * 4u;
                    int16_t l16 = (int16_t)((uint16_t)p[0] |
                                            ((uint16_t)p[1] << 8));
                    int16_t r16 = (ch >= 2u)
                                      ? (int16_t)((uint16_t)p[2] |
                                                  ((uint16_t)p[3] << 8))
                                      : l16;
                    st->cur_l = l16;
                    st->cur_r = r16;
                    rpos++;
                    left--;
                } else {
                    st->cur_l = 0;
                    st->cur_r = 0;
                }
            }
        }
        ring->read_frames = rpos;
    }
}

static void ma_log_driver(const char *name, int pid)
{
    char line[160];
    char *p = line;
    p = ma_put(p, "METEORIT-AUDIO: driver=");
    p = ma_put(p, name);
    p = ma_put(p, " pid=");
    p = ma_uint(p, (uint32_t)(pid > 0 ? pid : 0));
    p = ma_put(p, " opened\n");
    *p = '\0';
    delta_serial_print(line);
}

static int ma_try_open_driver(void)
{
    static const char *const names[] = {
        "qemu-ac97.drv", "qemu-ac97",
        "intel-hda.drv", "intel-hda",
        "es1371.drv", "es1371",
        "sb16.drv", "sb16",
        "usb-audio.drv", "usb-audio"
    };
    unsigned i;

    if (g_drv_pid > 0 && g_drv_ring)
        return 1;
    for (i = 0u; i < (unsigned)(sizeof(names) / sizeof(names[0])); i++) {
        int pid = delta_find_process(names[i]);
        int shm;
        uint8_t *mem;
        struct audio_stream_ring *ring;
        struct audio_stream_msg msg;
        if (pid <= 0)
            continue;
        shm = delta_shm_create(0u, AUDIO_STREAM_SHM_BYTES);
        if (shm <= 0)
            continue;
        mem = (uint8_t *)delta_shm_attach(shm);
        if (!mem) {
            (void)delta_shm_destroy(shm);
            continue;
        }
        ma_zero(mem, AUDIO_STREAM_SHM_BYTES);
        ring = (struct audio_stream_ring *)(void *)mem;
        ring->write_frames = 0u;
        ring->read_frames = 0u;
        ring->capacity_frames =
            (AUDIO_STREAM_SHM_BYTES - AUDIO_STREAM_RING_HEADER) / 4u;
        ring->sample_rate = MA_RATE;
        ring->channels = 2u;
        ring->bits = 16u;
        ring->running = 0u;
        ma_zero(&msg, (unsigned)sizeof(msg));
        msg.cmd = AUDIO_STREAM_CMD_OPEN;
        msg.shm_id = (uint32_t)shm;
        msg.rate = MA_RATE;
        msg.channels = 2u;
        msg.bits = 16u;
        msg.format = AUDIO_STREAM_FMT_S16LE;
        msg.ring_frames = ring->capacity_frames;
        msg.period_frames = MA_PERIOD_FRAMES;
        msg.caps = AUDIO_STREAM_CAP_PLAYBACK | AUDIO_STREAM_CAP_CAPTURE;
        if (delta_ipc_send(pid, AUDIO_STREAM_IPC_REQ, &msg,
                           (unsigned)sizeof(msg)) == 0) {
            g_drv_pid = pid;
            g_drv_shm_id = shm;
            g_drv_mem = mem;
            g_drv_ring = ring;
            g_drv_started = 0;
            ma_log_driver(names[i], pid);
            ma_device_register_output(names[i]);
            return 1;
        }
        (void)delta_shm_detach(mem);
        (void)delta_shm_destroy(shm);
    }
    return 0;
}

/* Драйвер запускается только на время реального звука: в простое он
 * блокируется в ожидании IPC и не расходует CPU на пустые периоды. */
static void ma_drv_start(void)
{
    struct audio_stream_msg msg;
    if (!g_drv_ring || g_drv_started)
        return;
    g_drv_ring->write_frames = 0u;
    g_drv_ring->read_frames = 0u;
    g_drv_ring->underruns = 0u;
    ma_zero(&msg, (unsigned)sizeof(msg));
    msg.cmd = AUDIO_STREAM_CMD_START;
    msg.shm_id = (uint32_t)g_drv_shm_id;
    msg.rate = MA_RATE;
    msg.channels = 2u;
    msg.bits = 16u;
    msg.format = AUDIO_STREAM_FMT_S16LE;
    msg.ring_frames = g_drv_ring->capacity_frames;
    msg.period_frames = MA_PERIOD_FRAMES;
    if (g_drv_pid > 0 &&
        delta_ipc_send(g_drv_pid, AUDIO_STREAM_IPC_REQ, &msg,
                       (unsigned)sizeof(msg)) == 0)
        g_drv_started = 1;
}

static void ma_drv_stop(void)
{
    struct audio_stream_msg msg;
    if (!g_drv_ring || !g_drv_started)
        return;
    ma_zero(&msg, (unsigned)sizeof(msg));
    msg.cmd = AUDIO_STREAM_CMD_STOP;
    if (g_drv_pid > 0)
        (void)delta_ipc_send(g_drv_pid, AUDIO_STREAM_IPC_REQ, &msg,
                             (unsigned)sizeof(msg));
    g_drv_started = 0;
}

static void ma_stream_add(const char *event)
{
    int slot = -1;
    unsigned i;
    meteorit_audio_sound_t snd;
    uint32_t total;
    char line[256];
    char *p;

    if (!event || !event[0])
        return;
    if (!meteorit_audio_decode_theme(event, &snd)) {
        p = line;
        p = ma_put(p, "METEORIT-AUDIO: event decode failed event=");
        p = ma_put(p, event);
        p = ma_put(p, "\n");
        *p = '\0';
        delta_serial_print(line);
        return;
    }
    for (i = 0u; i < MA_MAX_STREAMS; i++) {
        if (!g_streams[i].active) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        delta_serial_print("METEORIT-AUDIO: stream limit reached\n");
        meteorit_audio_free(&snd);
        return;
    }
    total = (uint32_t)(((uint64_t)snd.frames * MA_RATE + snd.rate - 1u) /
                       snd.rate);
    g_streams[slot].active = 1;
    g_streams[slot].sound = snd;
    g_streams[slot].pos = 0u;
    g_streams[slot].total = total;
    p = line;
    p = ma_put(p, "METEORIT-AUDIO: event=");
    p = ma_put(p, event);
    p = ma_put(p, " format=");
    p = ma_put(p, meteorit_audio_format_name(snd.format));
    p = ma_put(p, " frames=");
    p = ma_uint(p, total);
    p = ma_put(p, " rate=48000 s16stereo\n");
    *p = '\0';
    delta_serial_print(line);
}

static void ma_enqueue(const char *event)
{
    unsigned idx, i;
    if (!event || !event[0])
        return;
    if (g_q_tail - g_q_head >= MA_QUEUE_CAP) {
        delta_serial_print("METEORIT-AUDIO: queue full, event dropped\n");
        return;
    }
    idx = g_q_tail % MA_QUEUE_CAP;
    for (i = 0u; i + 1u < METEORIT_AUDIO_EVENT_MAX && event[i]; i++)
        g_queue[idx][i] = event[i];
    g_queue[idx][i] = '\0';
    g_q_tail++;
}

static void ma_mix_and_write(void)
{
    unsigned i;
    uint32_t j;
    int any = 0;
    int output_linked = 0;
    float *outf;

    ma_zero(g_mixf, (unsigned)sizeof(g_mixf));
    ma_zero(g_devf, (unsigned)sizeof(g_devf));

    /* Звуки темы (S16 stereo 48 кГц) в float-микшер. */
    for (i = 0u; i < MA_MAX_STREAMS; i++) {
        uint32_t left, chunk, got;
        if (!g_streams[i].active)
            continue;
        left = g_streams[i].total - g_streams[i].pos;
        chunk = left > MA_PERIOD_FRAMES ? MA_PERIOD_FRAMES : left;
        got = meteorit_audio_render_s16_range(&g_streams[i].sound, MA_RATE,
                                              g_streams[i].pos, g_tmp, chunk);
        for (j = 0u; j < got * 2u; j++)
            g_mixf[j] += (float)g_tmp[j] / 32768.0f;
        g_streams[i].pos += got;
        if (g_streams[i].pos >= g_streams[i].total || got == 0u) {
            meteorit_audio_free(&g_streams[i].sound);
            g_streams[i].active = 0;
        }
        any = 1;
    }

    /* Клиентские APP_SOURCE-узлы и связи графа. */
    ma_graph_lock();
    for (i = 0u; i < MAX_NODES; i++) {
        audio_node_t *src = &g_audio_server.nodes[i];
        unsigned li;
        if (!src->id || !src->active || !src->ring || !src->shm_mem)
            continue;
        if (src->type != NODE_TYPE_APP_SOURCE &&
            src->type != NODE_TYPE_DEVICE_SOURCE)
            continue;
        ma_zero(g_srcf, (unsigned)sizeof(g_srcf));
        ma_read_source(src, g_srcf, MA_PERIOD_FRAMES);
        any = 1;
        for (li = 0u; li < MAX_LINKS; li++) {
            audio_link_t *l = &g_audio_server.links[li];
            audio_port_t *op, *ip;
            audio_node_t *dst;
            float vol;
            if (!l->id)
                continue;
            op = ma_port_find_locked(l->output_port_id);
            if (!op || op->node_id != src->id || op->is_input)
                continue;
            ip = ma_port_find_locked(l->input_port_id);
            if (!ip || !ip->is_input)
                continue;
            dst = ma_node_find_locked(ip->node_id);
            if (!dst)
                continue;
            vol = l->volume;
            if (dst->type == NODE_TYPE_MIXER) {
                for (j = 0u; j < MA_PERIOD_FRAMES * 2u; j++)
                    g_mixf[j] += g_srcf[j] * vol;
            } else if (dst->type == NODE_TYPE_DEVICE_SINK) {
                for (j = 0u; j < MA_PERIOD_FRAMES * 2u; j++)
                    g_devf[j] += g_srcf[j] * vol;
                output_linked = 1;
            }
        }
    }
    // Mixer output to device sinks
    for (i = 0u; i < MAX_LINKS; i++) {
        audio_link_t *l = &g_audio_server.links[i];
        audio_port_t *op, *ip;
        audio_node_t *dst;
        if (!l->id)
            continue;
        op = ma_port_find_locked(l->output_port_id);
        ip = ma_port_find_locked(l->input_port_id);
        if (!op || !ip || op->is_input || !ip->is_input)
            continue;
        if (op->node_id != g_audio_server.mixer_node_id)
            continue;
        dst = ma_node_find_locked(ip->node_id);
        if (!dst || dst->type != NODE_TYPE_DEVICE_SINK)
            continue;
        for (j = 0u; j < MA_PERIOD_FRAMES * 2u; j++)
            g_devf[j] += g_mixf[j] * l->volume;
        output_linked = 1;
    }
    ma_graph_unlock();

    if (!any && !g_drv_ring)
        return;
    outf = output_linked ? g_devf : g_mixf;
    for (j = 0u; j < MA_PERIOD_FRAMES * 2u; j++) {
        float v = outf[j];
        if (v > 1.0f)
            v = 1.0f;
        if (v < -1.0f)
            v = -1.0f;
        g_mix[j] = (int16_t)(v * 32767.0f);
    }
    if (g_drv_ring && g_drv_started) {
        uint32_t cap = g_drv_ring->capacity_frames;
        uint32_t wr = g_drv_ring->write_frames;
        uint32_t rd = g_drv_ring->read_frames;
        int wait = 0;
        if (cap == 0u)
            return;
        while (cap - (wr - rd) < MA_PERIOD_FRAMES && wait < 200) {
            delta_sleep(1);
            wait++;
            rd = g_drv_ring->read_frames;
        }
        if (cap - (wr - rd) >= MA_PERIOD_FRAMES) {
            uint8_t *base = g_drv_mem + AUDIO_STREAM_RING_HEADER;
            uint32_t pos = wr % cap;
            uint32_t rem = MA_PERIOD_FRAMES;
            uint32_t out = 0u;
            while (rem > 0u) {
                uint32_t n = cap - pos;
                if (n > rem)
                    n = rem;
                for (j = 0u; j < n * 4u; j++)
                    base[pos * 4u + j] = ((uint8_t *)g_mix)[out * 4u + j];
                pos += n;
                if (pos >= cap)
                    pos = 0u;
                out += n;
                rem -= n;
            }
            g_drv_ring->write_frames = wr + MA_PERIOD_FRAMES;
        } else {
            g_drv_ring->underruns++;
        }
    }
}

static void *ma_worker(void *arg)
{
    uint32_t next_ms = delta_uptime_ms();
    uint32_t last_drv_try = next_ms;
    uint32_t last_active = next_ms;
    (void)arg;
    delta_serial_print("METEORIT-AUDIO: playback thread ready\n");
    for (;;) {
        unsigned i, any = 0;
        while (g_q_head != g_q_tail) {
            char event[METEORIT_AUDIO_EVENT_MAX];
            unsigned idx = g_q_head % MA_QUEUE_CAP;
            for (i = 0u; i + 1u < (unsigned)sizeof(event); i++) {
                event[i] = g_queue[idx][i];
                if (!event[i])
                    break;
            }
            event[i] = '\0';
            g_q_head++;
            ma_stream_add(event);
        }
        for (i = 0u; i < MA_MAX_STREAMS; i++)
            if (g_streams[i].active)
                any = 1;
        if (!any && ma_graph_has_active())
            any = 1;
        if (!g_drv_ring &&
            (int32_t)(delta_uptime_ms() - last_drv_try) >= 1000) {
            last_drv_try = delta_uptime_ms();
            (void)ma_try_open_driver();
        }
        if (any) {
            uint32_t now;
            last_active = delta_uptime_ms();
            ma_drv_start();
            ma_mix_and_write();
            next_ms += 20u;
            now = delta_uptime_ms();
            if ((int32_t)(next_ms - now) > 0)
                delta_sleep(next_ms - now);
            else if ((int32_t)(now - next_ms) > 200)
                next_ms = now;
        } else {
            uint32_t now = delta_uptime_ms();
            if (g_drv_started &&
                (int32_t)(now - last_active) >= 250) {
                ma_drv_stop();
            }
            delta_sleep(25);
            next_ms = delta_uptime_ms();
        }
    }
    return 0;
}

int delta_main(unsigned drive)
{
    char theme[64];
    char line[160];
    char *p;
    pthread_t worker;
    pthread_attr_t attr;
    int thread_rc;
    (void)drive;

    (void)delta_set_process_name("meteorit-audio.elf");
    theme[0] = '\0';
    (void)meteorit_audio_theme_name(theme, (uint32_t)sizeof(theme));
    p = line;
    p = ma_put(p, "METEORIT-AUDIO: subsystem ready theme=");
    p = ma_put(p, theme[0] ? theme : METEORIT_AUDIO_THEME_DEFAULT);
    p = ma_put(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    ma_server_init();
    if (!ma_try_open_driver())
        delta_serial_print("METEORIT-AUDIO: no output driver yet\n");
    pthread_attr_init(&attr);
    (void)pthread_attr_setguardsize(&attr, 0);
    thread_rc = pthread_create(&worker, &attr, ma_worker, 0);
    pthread_attr_destroy(&attr);
    if (thread_rc == 0)
        (void)pthread_detach(worker);
    else
        delta_serial_print("METEORIT-AUDIO: thread create failed\n");

    for (;;) {
        char event[METEORIT_AUDIO_EVENT_MAX];
        struct delta_audio_server_msg amsg;
        int from = 0;
        int n;
        int did = 0;

        while ((n = delta_ipc_recv_from(METEORIT_AUDIO_IPC_REQ, event,
                                        (unsigned)sizeof(event) - 1u,
                                        &from)) > 0) {
            if (n >= (int)sizeof(event))
                n = (int)sizeof(event) - 1;
            event[n] = '\0';
            ma_enqueue(event);
            if (from > 0) {
                char ok = '1';
                (void)delta_ipc_send(from, METEORIT_AUDIO_IPC_RESP, &ok, 1u);
            }
            did = 1;
        }
        ma_zero(&amsg, (unsigned)sizeof(amsg));
        while ((n = delta_ipc_recv_from(DELTA_AUDIO_SERVER_IPC, &amsg,
                                        (unsigned)sizeof(amsg), &from)) > 0) {
            if (n >= (int)sizeof(amsg)) {
                struct delta_audio_server_resp resp;
                ma_server_handle_msg(&amsg, &resp);
                if (from > 0)
                    (void)delta_ipc_send(from, DELTA_AUDIO_SERVER_RESP,
                                         &resp, (unsigned)sizeof(resp));
            }
            did = 1;
        }
        if (!did)
            (void)delta_ipc_wait(0u, 100u);
    }
}
