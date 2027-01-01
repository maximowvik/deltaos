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

#define DELTA_AUDIO_DEVICES_MAX MAX_DEVICES

static ma_stream_t g_streams[MA_MAX_STREAMS];
static int16_t g_mix[MA_PERIOD_FRAMES * 2u];
static int16_t g_tmp[MA_PERIOD_FRAMES * 2u];
static float g_mixf[MA_PERIOD_FRAMES * 2u];
static float g_devf[DELTA_AUDIO_DEVICES_MAX][MA_PERIOD_FRAMES * 2u];
static float g_srcf[MA_PERIOD_FRAMES * 2u];
static int g_dev_has_input[DELTA_AUDIO_DEVICES_MAX];

static delta_audio_server_t g_audio_server;
static pthread_mutex_t g_graph_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    uint32_t phase_q16;
    int32_t prev_l, prev_r;
    int32_t cur_l, cur_r;
    int have_cur;
} ma_rs_state_t;

static ma_rs_state_t g_rs[MAX_NODES];

/* Узлы эффектов/ресемплеров: состояние по слоту узла в g_audio_server. */
#define MA_FX_REVERB_FRAMES 4096u
#define MA_PROF_REV_FRAMES  2400u
typedef struct {
    uint32_t type;
    float p1, p2, p3;
    float *buf;
    uint32_t buf_frames;
    uint32_t pos;
    float lp_l, lp_r, hp_l, hp_r;
    uint32_t resample_have;
    float prev_l, prev_r, cur_l, cur_r;
    uint32_t phase_q16;
} ma_fx_state_t;
static ma_fx_state_t g_fx[MAX_NODES];

static uint32_t g_profile = AUDIO_PROFILE_DEFAULT;
static float g_prof_lp_l, g_prof_lp_r, g_prof_hp_l, g_prof_hp_r;
static float g_prof_rev[MA_PROF_REV_FRAMES * 2u];
static uint32_t g_prof_rev_pos;
static float g_fx_tmp[MA_PERIOD_FRAMES * 2u];
static float g_fxbuf[4u][MA_PERIOD_FRAMES * 2u];

typedef struct ma_dev {
    int used;
    int pid;
    int shm_id;
    uint8_t *mem;
    struct audio_stream_ring *ring;
    int cap_shm_id;
    uint8_t *cap_mem;
    struct audio_stream_ring *cap_ring;
    int started;
    int cap_on;            /* драйвер сейчас пишет кольцо захвата */
    uint32_t node_id;      /* DEVICE_SINK */
    uint32_t cap_node_id;  /* DEVICE_SOURCE (создаётся по требованию) */
    char name[32];
} ma_dev_t;

static ma_dev_t g_devs[DELTA_AUDIO_DEVICES_MAX];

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
    (void)pthread_mutex_lock(&g_graph_lock);
}

static void ma_graph_unlock(void)
{
    (void)pthread_mutex_unlock(&g_graph_lock);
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

static void ma_ensure_decoder(void)
{
    if (delta_find_process("meteorit-audio-decoder.elf") <= 0)
        (void)delta_spawn("/system/bin/meteorit/meteorit-audio-decoder.elf", 0u);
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

static uint32_t ma_node_port_locked(uint32_t node_id, int is_input)
{
    unsigned i;
    if (!node_id)
        return 0u;
    for (i = 0u; i < MAX_PORTS; i++) {
        audio_port_t *p = &g_audio_server.ports[i];
        if (p->id && p->node_id == node_id && p->is_input == is_input)
            return p->id;
    }
    return 0u;
}

static int ma_dev_index_for_node_locked(uint32_t node_id)
{
    unsigned i;
    if (!node_id)
        return -1;
    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++) {
        if (g_devs[i].used &&
            (g_devs[i].node_id == node_id ||
             g_devs[i].cap_node_id == node_id))
            return (int)i;
    }
    return -1;
}

static void ma_fx_free(ma_fx_state_t *f)
{
    if (!f)
        return;
    if (f->buf) {
        delta_free(f->buf);
        f->buf = 0;
    }
    ma_zero(f, (unsigned)sizeof(*f));
}

static void ma_fx_config(ma_fx_state_t *f, uint32_t type,
                         float p1, float p2, float p3)
{
    uint32_t frames = 0u;
    uint32_t i;
    if (!f)
        return;
    if (f->buf) {
        delta_free(f->buf);
        f->buf = 0;
    }
    f->buf_frames = 0u;
    f->type = type;
    f->p1 = p1;
    f->p2 = p2;
    f->p3 = p3;
    f->pos = 0u;
    f->lp_l = f->lp_r = f->hp_l = f->hp_r = 0.0f;
    f->resample_have = 0u;
    f->prev_l = f->prev_r = f->cur_l = f->cur_r = 0.0f;
    f->phase_q16 = 0u;
    if (type == AUDIO_EFFECT_ECHO) {
        uint32_t ms = p1 > 0.0f ? (uint32_t)p1 : 250u;
        if (ms < 1u)
            ms = 1u;
        if (ms > 500u)
            ms = 500u;
        frames = ms * (DELTA_AUDIO_RATE / 1000u);
    } else if (type == AUDIO_EFFECT_REVERB) {
        frames = MA_FX_REVERB_FRAMES;
    }
    if (frames) {
        f->buf = (float *)delta_alloc(frames * 2u *
                                      (unsigned)sizeof(float));
        if (f->buf) {
            for (i = 0u; i < frames * 2u; i++)
                f->buf[i] = 0.0f;
            f->buf_frames = frames;
        }
    }
}

static void ma_apply_effect_node(audio_node_t *node, float *buf,
                                 uint32_t frames)
{
    unsigned slot;
    ma_fx_state_t *f;
    uint32_t i;
    if (!node || !buf || !frames)
        return;
    slot = (unsigned)(node - g_audio_server.nodes);
    if (slot >= MAX_NODES)
        return;
    f = &g_fx[slot];
    if (node->type == NODE_TYPE_EFFECT && f->type == AUDIO_EFFECT_EQ) {
        float gl = f->p1 > 0.0f ? f->p1 : 1.0f;
        float gm = f->p2 > 0.0f ? f->p2 : 1.0f;
        float gh = f->p3 > 0.0f ? f->p3 : 1.0f;
        for (i = 0u; i < frames; i++) {
            float xl = buf[i * 2u], xr = buf[i * 2u + 1u];
            float ll, lr, hl, hr, ml, mr;
            f->lp_l += 0.05f * (xl - f->lp_l);
            f->lp_r += 0.05f * (xr - f->lp_r);
            f->hp_l += 0.35f * (xl - f->hp_l);
            f->hp_r += 0.35f * (xr - f->hp_r);
            ll = f->lp_l; lr = f->lp_r;
            hl = xl - f->hp_l; hr = xr - f->hp_r;
            ml = xl - ll - hl; mr = xr - lr - hr;
            buf[i * 2u] = ll * gl + ml * gm + hl * gh;
            buf[i * 2u + 1u] = lr * gl + mr * gm + hr * gh;
        }
        return;
    }
    if (node->type == NODE_TYPE_EFFECT && f->type == AUDIO_EFFECT_ECHO &&
        f->buf && f->buf_frames > 0u) {
        uint32_t d = f->buf_frames;
        float fb = f->p2, mix = f->p3;
        if (fb < 0.0f) fb = 0.0f;
        if (fb > 0.95f) fb = 0.95f;
        if (mix < 0.0f) mix = 0.0f;
        if (mix > 1.0f) mix = 1.0f;
        for (i = 0u; i < frames; i++) {
            uint32_t p = (f->pos + i) % d;
            float dl = f->buf[p * 2u], dr = f->buf[p * 2u + 1u];
            float xl = buf[i * 2u], xr = buf[i * 2u + 1u];
            f->buf[p * 2u] = xl + dl * fb;
            f->buf[p * 2u + 1u] = xr + dr * fb;
            buf[i * 2u] = xl * (1.0f - mix) + dl * mix;
            buf[i * 2u + 1u] = xr * (1.0f - mix) + dr * mix;
        }
        f->pos = (f->pos + frames) % d;
        return;
    }
    if (node->type == NODE_TYPE_EFFECT && f->type == AUDIO_EFFECT_REVERB &&
        f->buf && f->buf_frames >= 1700u) {
        uint32_t n = f->buf_frames;
        float fb = f->p1 > 0.0f ? f->p1 : 0.6f;
        float mix = f->p2 > 0.0f ? f->p2 : 0.3f;
        if (fb > 0.95f) fb = 0.95f;
        if (mix < 0.0f) mix = 0.0f;
        if (mix > 1.0f) mix = 1.0f;
        for (i = 0u; i < frames; i++) {
            uint32_t p = (f->pos + i) % n;
            float wl, wr, xl, xr;
            wl = (f->buf[((p + n - 1557u) % n) * 2u] +
                  f->buf[((p + n - 1617u) % n) * 2u] +
                  f->buf[((p + n - 1491u) % n) * 2u] +
                  f->buf[((p + n - 1422u) % n) * 2u]) * 0.25f;
            wr = (f->buf[((p + n - 1557u) % n) * 2u + 1u] +
                  f->buf[((p + n - 1617u) % n) * 2u + 1u] +
                  f->buf[((p + n - 1491u) % n) * 2u + 1u] +
                  f->buf[((p + n - 1422u) % n) * 2u + 1u]) * 0.25f;
            xl = buf[i * 2u];
            xr = buf[i * 2u + 1u];
            f->buf[p * 2u] = xl + wl * fb;
            f->buf[p * 2u + 1u] = xr + wr * fb;
            buf[i * 2u] = xl * (1.0f - mix) + wl * mix;
            buf[i * 2u + 1u] = xr * (1.0f - mix) + wr * mix;
        }
        f->pos = (f->pos + frames) % n;
        return;
    }
    if (node->type == NODE_TYPE_RESAMPLER) {
        uint32_t sr = node->sample_rate ? node->sample_rate : DELTA_AUDIO_RATE;
        if (sr != DELTA_AUDIO_RATE && sr > 0u && frames >= 2u) {
            for (i = 0u; i < frames; i++) {
                uint64_t num = (uint64_t)i * sr;
                uint32_t pos = (uint32_t)(num / DELTA_AUDIO_RATE);
                uint32_t rem = (uint32_t)(num % DELTA_AUDIO_RATE);
                float fl = (float)rem / (float)DELTA_AUDIO_RATE;
                if (pos + 1u >= frames)
                    pos = frames - 2u;
                g_fx_tmp[i * 2u] = buf[pos * 2u] +
                    (buf[(pos + 1u) * 2u] - buf[pos * 2u]) * fl;
                g_fx_tmp[i * 2u + 1u] = buf[pos * 2u + 1u] +
                    (buf[(pos + 1u) * 2u + 1u] - buf[pos * 2u + 1u]) * fl;
            }
            for (i = 0u; i < frames * 2u; i++)
                buf[i] = g_fx_tmp[i];
        }
    }
}

static void ma_profile_apply(float *buf, uint32_t frames)
{
    uint32_t i;
    float gl = 1.0f, gm = 1.0f, gh = 1.0f;
    if (g_profile == AUDIO_PROFILE_DEFAULT)
        return;
    if (g_profile == AUDIO_PROFILE_GAMES) {
        gl = 1.0f; gm = 1.1f; gh = 1.2f;
    } else if (g_profile == AUDIO_PROFILE_MUSIC) {
        gl = 1.2f; gm = 1.0f; gh = 1.1f;
    } else if (g_profile == AUDIO_PROFILE_VIDEO) {
        gl = 0.9f; gm = 1.3f; gh = 1.0f;
    }
    for (i = 0u; i < frames; i++) {
        float xl = buf[i * 2u], xr = buf[i * 2u + 1u];
        float ll, lr, hl, hr, ml, mr;
        g_prof_lp_l += 0.05f * (xl - g_prof_lp_l);
        g_prof_lp_r += 0.05f * (xr - g_prof_lp_r);
        g_prof_hp_l += 0.35f * (xl - g_prof_hp_l);
        g_prof_hp_r += 0.35f * (xr - g_prof_hp_r);
        ll = g_prof_lp_l; lr = g_prof_lp_r;
        hl = xl - g_prof_hp_l; hr = xr - g_prof_hp_r;
        ml = xl - ll - hl; mr = xr - lr - hr;
        buf[i * 2u] = ll * gl + ml * gm + hl * gh;
        buf[i * 2u + 1u] = lr * gl + mr * gm + hr * gh;
    }
    if (g_profile == AUDIO_PROFILE_MUSIC) {
        float fb = 0.35f, mix = 0.12f;
        for (i = 0u; i < frames; i++) {
            uint32_t p = (g_prof_rev_pos + i) % MA_PROF_REV_FRAMES;
            float dl = g_prof_rev[p * 2u], dr = g_prof_rev[p * 2u + 1u];
            float xl = buf[i * 2u], xr = buf[i * 2u + 1u];
            g_prof_rev[p * 2u] = xl + dl * fb;
            g_prof_rev[p * 2u + 1u] = xr + dr * fb;
            buf[i * 2u] = xl * (1.0f - mix) + dl * mix;
            buf[i * 2u + 1u] = xr * (1.0f - mix) + dr * mix;
        }
        g_prof_rev_pos = (g_prof_rev_pos + frames) % MA_PROF_REV_FRAMES;
    }
}

/* Зарегистрировать открытый аудиодрайвер (g_devs[dev_idx]) как
 * DEVICE_SINK и связать выход основного микшера с входом устройства. */
static void ma_device_register_output(int dev_idx, const char *name)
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
    if (dev_idx >= 0 && dev_idx < (int)DELTA_AUDIO_DEVICES_MAX)
        g_devs[dev_idx].node_id = node->id;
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

/* Создать DEVICE_SOURCE (микрофонный вход) для устройства по требованию. */
static uint32_t ma_ensure_capture_source_locked(int dev_idx)
{
    ma_dev_t *d;
    unsigned i;
    int node_slot = -1, dev_slot = -1;
    audio_node_t *node;
    audio_device_t *dev;
    uint32_t port_id;
    if (dev_idx < 0 || dev_idx >= (int)DELTA_AUDIO_DEVICES_MAX)
        return 0u;
    d = &g_devs[dev_idx];
    if (!d->used || !d->cap_ring || !d->cap_mem)
        return 0u;
    if (d->cap_node_id) {
        audio_node_t *n = ma_node_find_locked(d->cap_node_id);
        if (n)
            return n->id;
        d->cap_node_id = 0u;
    }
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
    if (dev_slot < 0 || node_slot < 0)
        return 0u;
    node = &g_audio_server.nodes[node_slot];
    ma_zero(node, (unsigned)sizeof(*node));
    node->id = g_audio_server.next_node_id++;
    if (node->id == 0u)
        node->id = g_audio_server.next_node_id++;
    node->type = NODE_TYPE_DEVICE_SOURCE;
    node->active = 1;
    node->sample_rate = DELTA_AUDIO_RATE;
    node->channels = DELTA_AUDIO_CHANNELS;
    node->format = DELTA_AUDIO_FMT_S16LE;
    node->latency_ms = 20u;
    ma_name_copy(node->name, d->name[0] ? d->name : "capture",
                 (unsigned)sizeof(node->name));
    node->shm_mem = d->cap_mem;
    node->ring = (struct delta_audio_ring *)(void *)d->cap_ring;
    port_id = ma_port_create_locked(node->id, 0, DELTA_AUDIO_CHANNELS);
    if (!port_id) {
        ma_zero(node, (unsigned)sizeof(*node));
        return 0u;
    }
    ma_zero(&g_rs[node_slot], (unsigned)sizeof(g_rs[node_slot]));
    dev = &g_audio_server.devices[dev_slot];
    ma_zero(dev, (unsigned)sizeof(*dev));
    dev->id = (uint32_t)(dev_slot + 1);
    dev->type = 1;
    dev->node_id = node->id;
    ma_name_copy(dev->name, d->name, (unsigned)sizeof(dev->name));
    d->cap_node_id = node->id;
    return node->id;
}

static void ma_write_sink_node(audio_node_t *n, const float *in,
                               uint32_t frames, float vol)
{
    struct delta_audio_ring *ring = n ? n->ring : 0;
    uint8_t *base;
    uint32_t cap, wr, rd, space, got, i, ch;
    if (!n || !ring || !n->shm_mem)
        return;
    cap = ring->capacity_frames;
    if (cap == 0u)
        return;
    ch = n->channels ? n->channels : DELTA_AUDIO_CHANNELS;
    if (ch > 2u)
        ch = 2u;
    wr = ring->write_frames;
    rd = ring->read_frames;
    space = cap - (wr - rd);
    if (space == 0u) {
        ring->underruns++;
        return;
    }
    got = frames < space ? frames : space;
    base = n->shm_mem + DELTA_AUDIO_RING_HEADER;
    {
    uint32_t idx = wr % cap;
    for (i = 0u; i < got; i++) {
        uint8_t *p = base + idx * 4u;
        float l = in[i * 2u] * vol;
        float r = in[i * 2u + 1u] * vol;
        int32_t il, ir;
        if (l > 1.0f) l = 1.0f;
        if (l < -1.0f) l = -1.0f;
        if (r > 1.0f) r = 1.0f;
        if (r < -1.0f) r = -1.0f;
        il = (int32_t)(l * 32767.0f);
        ir = (int32_t)(r * 32767.0f);
        if (ch == 1u) {
            int32_t m = (il + ir) / 2;
            p[0] = (uint8_t)(m & 0xFF);
            p[1] = (uint8_t)((m >> 8) & 0xFF);
            p[2] = p[0];
            p[3] = p[1];
        } else {
            p[0] = (uint8_t)(il & 0xFF);
            p[1] = (uint8_t)((il >> 8) & 0xFF);
            p[2] = (uint8_t)(ir & 0xFF);
            p[3] = (uint8_t)((ir >> 8) & 0xFF);
        }
        idx++;
        if (idx >= cap)
            idx = 0u;
    }
    }
    ring->write_frames = wr + got;
}

static void ma_route_output(audio_node_t *src, const float *buf,
                            uint32_t frames, int depth);

static void ma_route_to_dst(audio_node_t *dst, const float *buf,
                            uint32_t frames, float vol, int depth)
{
    uint32_t j;
    if (!dst)
        return;
    if (dst->type == NODE_TYPE_MIXER) {
        for (j = 0u; j < frames * 2u; j++)
            g_mixf[j] += buf[j] * vol;
    } else if (dst->type == NODE_TYPE_DEVICE_SINK) {
        int di = ma_dev_index_for_node_locked(dst->id);
        if (di >= 0) {
            for (j = 0u; j < frames * 2u; j++)
                g_devf[di][j] += buf[j] * vol;
            g_dev_has_input[di] = 1;
        }
    } else if (dst->type == NODE_TYPE_APP_SINK) {
        ma_write_sink_node(dst, buf, frames, vol);
    } else if (dst->type == NODE_TYPE_EFFECT ||
               dst->type == NODE_TYPE_RESAMPLER) {
        if (depth < 4) {
            for (j = 0u; j < frames * 2u; j++)
                g_fxbuf[depth][j] = buf[j] * vol;
            ma_apply_effect_node(dst, g_fxbuf[depth], frames);
            ma_route_output(dst, g_fxbuf[depth], frames, depth + 1);
        }
    }
}

static void ma_route_output(audio_node_t *src, const float *buf,
                            uint32_t frames, int depth)
{
    unsigned li;
    if (!src || !buf || depth > 4)
        return;
    for (li = 0u; li < MAX_LINKS; li++) {
        audio_link_t *l = &g_audio_server.links[li];
        audio_port_t *op, *ip;
        audio_node_t *dst;
        if (!l->id)
            continue;
        op = ma_port_find_locked(l->output_port_id);
        if (!op || op->is_input || op->node_id != src->id)
            continue;
        ip = ma_port_find_locked(l->input_port_id);
        if (!ip || !ip->is_input)
            continue;
        dst = ma_node_find_locked(ip->node_id);
        if (!dst)
            continue;
        ma_route_to_dst(dst, buf, frames, l->volume, depth);
    }
}

static int ma_node_has_out_link_locked(uint32_t node_id)
{
    unsigned i;
    if (!node_id)
        return 0;
    for (i = 0u; i < MAX_LINKS; i++) {
        audio_link_t *l = &g_audio_server.links[i];
        audio_port_t *op;
        if (!l->id)
            continue;
        op = ma_port_find_locked(l->output_port_id);
        if (op && op->node_id == node_id && !op->is_input)
            return 1;
    }
    return 0;
}

static void ma_fill_resp_counts(struct delta_audio_server_resp *resp)
{
    unsigned i, k = 0u;
    resp->mixer_node_id = g_audio_server.mixer_node_id;
    resp->mixer_input_port_id = g_audio_server.mixer_input_port_id;
    resp->mixer_output_port_id = g_audio_server.mixer_output_port_id;
    resp->sample_rate = DELTA_AUDIO_RATE;
    resp->channels = DELTA_AUDIO_CHANNELS;
    resp->profile = g_profile;
    resp->devices = 0u;
    resp->nodes = 0u;
    resp->links = 0u;
    for (i = 0u; i < MAX_DEVICES; i++) {
        audio_device_t *d = &g_audio_server.devices[i];
        if (!d->id)
            continue;
        resp->devices++;
        if (k < MAX_DEVICES) {
            resp->device_node_ids[k] = d->node_id;
            resp->device_kinds[k] = (uint32_t)d->type;
            ma_name_copy(resp->device_names[k], d->name,
                         (unsigned)sizeof(resp->device_names[k]));
            k++;
        }
    }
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
        uint32_t port_id = 0u, link_id = 0u, out_port = 0u;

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
        ma_fx_free(&g_fx[slot]);
        ma_zero(&g_rs[slot], (unsigned)sizeof(g_rs[slot]));
        if (nt == NODE_TYPE_APP_SOURCE || nt == NODE_TYPE_DEVICE_SOURCE) {
            port_id = ma_port_create_locked(node->id, 0, node->channels);
            out_port = port_id;
        } else if (nt == NODE_TYPE_APP_SINK || nt == NODE_TYPE_DEVICE_SINK) {
            port_id = ma_port_create_locked(node->id, 1, node->channels);
        } else {
            uint32_t ip = ma_port_create_locked(node->id, 1, node->channels);
            uint32_t op = ma_port_create_locked(node->id, 0, node->channels);
            port_id = ip ? ip : op;
            out_port = op;
        }
        if (!port_id) {
            if (node->shm_mem)
                (void)delta_shm_detach(node->shm_mem);
            ma_zero(node, (unsigned)sizeof(*node));
            break;
        }
        if (nt == NODE_TYPE_EFFECT) {
            ma_fx_config(&g_fx[slot],
                         m->effect_type ? m->effect_type
                                        : AUDIO_EFFECT_REVERB,
                         m->effect_param1, m->effect_param2,
                         m->effect_param3);
        } else if (nt == NODE_TYPE_RESAMPLER) {
            ma_fx_config(&g_fx[slot], 0u, 0.0f, 0.0f, 0.0f);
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
        if (nt == NODE_TYPE_APP_SINK) {
            int di = -1;
            for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++) {
                if (g_devs[i].used && g_devs[i].cap_ring &&
                    g_devs[i].cap_mem) {
                    di = (int)i;
                    break;
                }
            }
            if (di >= 0) {
                uint32_t cap_id = ma_ensure_capture_source_locked(di);
                audio_node_t *capn = ma_node_find_locked(cap_id);
                if (capn) {
                    uint32_t cap_out = ma_node_port_locked(capn->id, 0);
                    if ((m->flags & AUDIO_NODE_FLAG_AUTOLINK) && cap_out) {
                        float vol = m->volume > 0.0f ? m->volume : 1.0f;
                        if (vol > 1.0f)
                            vol = 1.0f;
                        link_id = ma_link_create_locked(cap_out, port_id,
                                                        vol);
                    }
                }
            }
        }
        resp->status = 0u;
        resp->node_id = node->id;
        resp->port_id = port_id;
        resp->out_port_id = out_port;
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
        if (!node || node->id == g_audio_server.mixer_node_id ||
            node->type == NODE_TYPE_DEVICE_SINK ||
            node->type == NODE_TYPE_DEVICE_SOURCE)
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
        if (slot >= 0 && slot < (int)MAX_NODES) {
            ma_fx_free(&g_fx[slot]);
            ma_zero(&g_rs[slot], (unsigned)sizeof(g_rs[slot]));
        }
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
    case AUDIO_MSG_SET_DEVICE_ROUTE: {
        if (m->output_port_id && m->input_port_id) {
            uint32_t id = ma_link_create_locked(m->output_port_id,
                                                m->input_port_id, m->volume);
            if (id) {
                resp->status = 0u;
                resp->link_id = id;
            }
        } else if (m->node_id) {
            audio_node_t *node = ma_node_find_locked(m->node_id);
            float vol = m->volume;
            unsigned i;
            if (vol < 0.0f)
                vol = 0.0f;
            if (vol > 1.0f)
                vol = 1.0f;
            if (node && node->type == NODE_TYPE_DEVICE_SINK) {
                uint32_t in_port = ma_node_port_locked(node->id, 1);
                uint32_t mixer_out = g_audio_server.mixer_output_port_id;
                audio_link_t *found = 0;
                for (i = 0u; i < MAX_LINKS; i++) {
                    audio_link_t *l = &g_audio_server.links[i];
                    if (l->id && l->output_port_id == mixer_out &&
                        l->input_port_id == in_port) {
                        found = l;
                        break;
                    }
                }
                if (found) {
                    found->volume = vol;
                    resp->status = 0u;
                    resp->link_id = found->id;
                } else if (vol > 0.0f && mixer_out && in_port) {
                    uint32_t lid = ma_link_create_locked(mixer_out, in_port,
                                                         vol);
                    if (lid) {
                        resp->status = 0u;
                        resp->link_id = lid;
                    }
                } else {
                    resp->status = 0u;
                }
            } else if (node && node->type == NODE_TYPE_DEVICE_SOURCE) {
                uint32_t out_port = ma_node_port_locked(node->id, 0);
                for (i = 0u; i < MAX_LINKS; i++) {
                    audio_link_t *l = &g_audio_server.links[i];
                    if (l->id && l->output_port_id == out_port)
                        l->volume = vol;
                }
                resp->status = 0u;
            } else {
                resp->status = 0u;
            }
        } else {
            resp->status = 0u;
        }
        break;
    }
    case AUDIO_MSG_SET_EFFECT: {
        audio_node_t *node = ma_node_find_locked(m->node_id);
        if (node) {
            int slot = (int)(node - g_audio_server.nodes);
            if (slot >= 0 && slot < (int)MAX_NODES) {
                ma_fx_config(&g_fx[slot],
                             m->effect_type ? m->effect_type
                                            : AUDIO_EFFECT_REVERB,
                             m->effect_param1, m->effect_param2,
                             m->effect_param3);
                resp->status = 0u;
            }
        }
        break;
    }
    case AUDIO_MSG_SET_PROFILE: {
        uint32_t pr = m->profile;
        if (pr > AUDIO_PROFILE_VIDEO)
            pr = AUDIO_PROFILE_DEFAULT;
        g_profile = pr;
        g_prof_lp_l = g_prof_lp_r = 0.0f;
        g_prof_hp_l = g_prof_hp_r = 0.0f;
        ma_zero(g_prof_rev, (unsigned)sizeof(g_prof_rev));
        g_prof_rev_pos = 0u;
        resp->status = 0u;
        resp->profile = g_profile;
        break;
    }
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
        if (n->id && n->active && n->ring && n->shm_mem &&
            (n->type == NODE_TYPE_APP_SOURCE ||
             n->type == NODE_TYPE_DEVICE_SOURCE) &&
            ma_node_has_out_link_locked(n->id)) {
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
        uint32_t idx = rd % cap;
        got = avail > frames ? frames : avail;
        for (i = 0u; i < got; i++) {
            const uint8_t *p = base + idx * 4u;
            int16_t l = (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
            int16_t r = (ch >= 2u)
                            ? (int16_t)((uint16_t)p[2] |
                                        ((uint16_t)p[3] << 8))
                            : l;
            out[i * 2u] = (float)l * (1.0f / 32768.0f);
            out[i * 2u + 1u] = (float)r * (1.0f / 32768.0f);
            idx++;
            if (idx >= cap)
                idx = 0u;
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
        uint32_t ridx = rd % cap;
        uint32_t step = (uint32_t)(((uint64_t)sr << 16) /
                                   (uint64_t)DELTA_AUDIO_RATE);
        if (step == 0u)
            step = 1u;
        if (!st->have_cur) {
            if (left > 0u) {
                const uint8_t *p = base + ridx * 4u;
                int16_t l = (int16_t)((uint16_t)p[0] |
                                      ((uint16_t)p[1] << 8));
                int16_t r = (ch >= 2u)
                                ? (int16_t)((uint16_t)p[2] |
                                            ((uint16_t)p[3] << 8))
                                : l;
                st->cur_l = l;
                st->cur_r = r;
                rpos++;
                ridx++;
                if (ridx >= cap)
                    ridx = 0u;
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
            float frac = (float)(st->phase_q16 & 0xFFFFu) * (1.0f / 65536.0f);
            float l = (float)st->prev_l +
                      ((float)st->cur_l - (float)st->prev_l) * frac;
            float r = (float)st->prev_r +
                      ((float)st->cur_r - (float)st->prev_r) * frac;
            out[i * 2u] = l * (1.0f / 32768.0f);
            out[i * 2u + 1u] = r * (1.0f / 32768.0f);
            st->phase_q16 += step;
            while (st->phase_q16 >= 65536u) {
                st->phase_q16 -= 65536u;
                st->prev_l = st->cur_l;
                st->prev_r = st->cur_r;
                if (left > 0u) {
                    const uint8_t *p = base + ridx * 4u;
                    int16_t l16 = (int16_t)((uint16_t)p[0] |
                                            ((uint16_t)p[1] << 8));
                    int16_t r16 = (ch >= 2u)
                                      ? (int16_t)((uint16_t)p[2] |
                                                  ((uint16_t)p[3] << 8))
                                      : l16;
                    st->cur_l = l16;
                    st->cur_r = r16;
                    rpos++;
                    ridx++;
                    if (ridx >= cap)
                        ridx = 0u;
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

static int ma_dev_pid_active(int pid)
{
    unsigned i;
    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++)
        if (g_devs[i].used && g_devs[i].pid == pid)
            return 1;
    return 0;
}

static int ma_any_driver_open(void)
{
    unsigned i;
    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++)
        if (g_devs[i].used && g_devs[i].ring)
            return 1;
    return 0;
}

static int ma_any_driver_started(void);
static int ma_capture_needed(void);

/* Открыть все доступные выходные драйверы (одновременный вывод на
 * несколько физических устройств). */
static int ma_try_open_drivers(void)
{
    static const char *const names[] = {
        "qemu-ac97.drv", "qemu-ac97",
        "intel-hda.drv", "intel-hda",
        "es1371.drv", "es1371",
        "sb16.drv", "sb16",
        "usb-audio.drv", "usb-audio"
    };
    unsigned i;
    int opened = 0;

    for (i = 0u; i < (unsigned)(sizeof(names) / sizeof(names[0])); i++) {
        int pid = delta_find_process(names[i]);
        int slot = -1;
        int shm, cap_shm;
        uint8_t *mem, *cap_mem;
        struct audio_stream_ring *ring, *cap_ring;
        struct audio_stream_msg msg;
        unsigned k;
        if (pid <= 0 || ma_dev_pid_active(pid))
            continue;
        for (k = 0u; k < DELTA_AUDIO_DEVICES_MAX; k++) {
            if (!g_devs[k].used) {
                slot = (int)k;
                break;
            }
        }
        if (slot < 0)
            break;
        shm = delta_shm_create(0u, AUDIO_STREAM_SHM_BYTES);
        if (shm <= 0)
            continue;
        mem = (uint8_t *)delta_shm_attach(shm);
        if (!mem) {
            (void)delta_shm_destroy(shm);
            continue;
        }
        cap_shm = delta_shm_create(0u, AUDIO_STREAM_SHM_BYTES);
        cap_mem = 0;
        if (cap_shm > 0) {
            cap_mem = (uint8_t *)delta_shm_attach(cap_shm);
            if (!cap_mem) {
                (void)delta_shm_destroy(cap_shm);
                cap_shm = 0;
            }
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
        cap_ring = 0;
        if (cap_mem) {
            ma_zero(cap_mem, AUDIO_STREAM_SHM_BYTES);
            cap_ring = (struct audio_stream_ring *)(void *)cap_mem;
            cap_ring->write_frames = 0u;
            cap_ring->read_frames = 0u;
            cap_ring->capacity_frames =
                (AUDIO_STREAM_SHM_BYTES - AUDIO_STREAM_RING_HEADER) / 4u;
            cap_ring->sample_rate = MA_RATE;
            cap_ring->channels = 2u;
            cap_ring->bits = 16u;
            cap_ring->running = 0u;
        }
        ma_zero(&msg, (unsigned)sizeof(msg));
        msg.cmd = AUDIO_STREAM_CMD_OPEN;
        msg.shm_id = (uint32_t)shm;
        msg.capture_shm_id = (uint32_t)cap_shm;
        msg.rate = MA_RATE;
        msg.channels = 2u;
        msg.bits = 16u;
        msg.format = AUDIO_STREAM_FMT_S16LE;
        msg.ring_frames = ring->capacity_frames;
        msg.period_frames = MA_PERIOD_FRAMES;
        msg.caps = AUDIO_STREAM_CAP_PLAYBACK |
                   (cap_shm > 0 ? AUDIO_STREAM_CAP_CAPTURE : 0u);
        if (delta_ipc_send(pid, AUDIO_STREAM_IPC_REQ, &msg,
                           (unsigned)sizeof(msg)) == 0) {
            ma_dev_t *d = &g_devs[slot];
            ma_zero(d, (unsigned)sizeof(*d));
            d->used = 1;
            d->pid = pid;
            d->shm_id = shm;
            d->mem = mem;
            d->ring = ring;
            d->cap_shm_id = cap_shm;
            d->cap_mem = cap_mem;
            d->cap_ring = cap_ring;
            d->started = 0;
            ma_name_copy(d->name, names[i], (unsigned)sizeof(d->name));
            ma_log_driver(names[i], pid);
            ma_device_register_output(slot, names[i]);
            opened++;
            continue;
        }
        (void)delta_shm_detach(mem);
        (void)delta_shm_destroy(shm);
        if (cap_mem) {
            (void)delta_shm_detach(cap_mem);
            (void)delta_shm_destroy(cap_shm);
        }
    }
    return opened;
}

/* Драйверы запускаются только на время реального звука: в простое они
 * блокируются в ожидании IPC и не расходуют CPU на пустые периоды. */
static void ma_drv_start_all(int capture_needed)
{
    unsigned i;
    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++) {
        ma_dev_t *d = &g_devs[i];
        struct audio_stream_msg msg;
        int want_cap;
        if (!d->used || !d->ring)
            continue;
        want_cap = capture_needed && d->cap_shm_id > 0;
        if (d->started && d->cap_on == want_cap)
            continue;
        if (!d->started) {
            d->ring->write_frames = 0u;
            d->ring->read_frames = 0u;
            d->ring->underruns = 0u;
            if (d->cap_ring) {
                d->cap_ring->write_frames = 0u;
                d->cap_ring->read_frames = 0u;
                d->cap_ring->underruns = 0u;
            }
        } else if (d->cap_ring && want_cap) {
            /* Включили захват: сбрасываем старое кольцо, чтобы не читать
             * накопленные ранее кадры. */
            d->cap_ring->write_frames = 0u;
            d->cap_ring->read_frames = 0u;
            d->cap_ring->underruns = 0u;
        }
        ma_zero(&msg, (unsigned)sizeof(msg));
        msg.cmd = AUDIO_STREAM_CMD_START;
        msg.shm_id = (uint32_t)d->shm_id;
        msg.capture_shm_id = (uint32_t)d->cap_shm_id;
        msg.rate = MA_RATE;
        msg.channels = 2u;
        msg.bits = 16u;
        msg.format = AUDIO_STREAM_FMT_S16LE;
        msg.ring_frames = d->ring->capacity_frames;
        msg.period_frames = MA_PERIOD_FRAMES;
        msg.caps = AUDIO_STREAM_CAP_PLAYBACK |
                   (want_cap ? AUDIO_STREAM_CAP_CAPTURE : 0u);
        if (d->pid > 0 &&
            delta_ipc_send(d->pid, AUDIO_STREAM_IPC_REQ, &msg,
                           (unsigned)sizeof(msg)) == 0) {
            d->started = 1;
            d->cap_on = want_cap ? 1 : 0;
        }
    }
}

static void ma_drv_stop_all(void)
{
    unsigned i;
    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++) {
        ma_dev_t *d = &g_devs[i];
        struct audio_stream_msg msg;
        if (!d->used || !d->ring || !d->started)
            continue;
        ma_zero(&msg, (unsigned)sizeof(msg));
        msg.cmd = AUDIO_STREAM_CMD_STOP;
        if (d->pid > 0)
            (void)delta_ipc_send(d->pid, AUDIO_STREAM_IPC_REQ, &msg,
                                 (unsigned)sizeof(msg));
        d->started = 0;
        d->cap_on = 0;
    }
}

static int ma_any_driver_started(void)
{
    unsigned i;
    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++)
        if (g_devs[i].used && g_devs[i].started)
            return 1;
    return 0;
}

/* Захват нужен, только если какой-то клиент (APP_SINK) связан с
 * устройственным источником. Иначе драйвер не запускает запись и не
 * тратит второй 20-мс период на пустое кольцо захвата. */
static int ma_capture_needed(void)
{
    unsigned i;
    int need = 0;
    ma_graph_lock();
    for (i = 0u; i < MAX_LINKS; i++) {
        audio_link_t *l = &g_audio_server.links[i];
        audio_port_t *op;
        audio_node_t *src;
        if (!l->id)
            continue;
        op = ma_port_find_locked(l->output_port_id);
        if (!op || op->is_input)
            continue;
        src = ma_node_find_locked(op->node_id);
        if (src && src->type == NODE_TYPE_DEVICE_SOURCE) {
            need = 1;
            break;
        }
    }
    ma_graph_unlock();
    return need;
}

static void ma_write_dev_ring(ma_dev_t *d, const int16_t *pcm,
                              uint32_t frames)
{
    uint32_t cap, wr, rd, avail;
    uint8_t *base;
    uint32_t j, pos, rem, out;
    if (!d || !d->ring || !d->mem || !d->started)
        return;
    cap = d->ring->capacity_frames;
    if (cap == 0u)
        return;
    wr = d->ring->write_frames;
    rd = d->ring->read_frames;
    avail = cap - (wr - rd);
    if (avail < frames) {
        /* Без блокирующих sleep-циклов: пишем столько, сколько есть места
         * (watermark), недостающие кадры учитываем как underrun. Полный
         * период не выбрасывается, если в кольце есть хотя бы часть места. */
        d->ring->underruns++;
        if (avail == 0u)
            return;
        frames = avail;
    }
    base = d->mem + AUDIO_STREAM_RING_HEADER;
    pos = wr % cap;
    rem = frames;
    out = 0u;
    while (rem > 0u) {
        uint32_t n = cap - pos;
        if (n > rem)
            n = rem;
        for (j = 0u; j < n * 4u; j++)
            base[pos * 4u + j] = ((const uint8_t *)pcm)[out * 4u + j];
        pos += n;
        if (pos >= cap)
            pos = 0u;
        out += n;
        rem -= n;
    }
    d->ring->write_frames = wr + frames;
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

    ma_zero(g_mixf, (unsigned)sizeof(g_mixf));
    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++) {
        ma_zero(g_devf[i], (unsigned)sizeof(g_devf[i]));
        g_dev_has_input[i] = 0;
    }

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
    }

    /* Клиентские/устройственные источники и граф эффектов. */
    ma_graph_lock();
    for (i = 0u; i < MAX_NODES; i++) {
        audio_node_t *src = &g_audio_server.nodes[i];
        if (!src->id || !src->active || !src->ring || !src->shm_mem)
            continue;
        if (src->type != NODE_TYPE_APP_SOURCE &&
            src->type != NODE_TYPE_DEVICE_SOURCE)
            continue;
        if (!ma_node_has_out_link_locked(src->id))
            continue;
        ma_zero(g_srcf, (unsigned)sizeof(g_srcf));
        ma_read_source(src, g_srcf, MA_PERIOD_FRAMES);
        ma_route_output(src, g_srcf, MA_PERIOD_FRAMES, 0);
    }
    /* Мастер-обработка профиля и маршрутизация микшера. */
    ma_profile_apply(g_mixf, MA_PERIOD_FRAMES);
    {
        audio_node_t *mixer =
            ma_node_find_locked(g_audio_server.mixer_node_id);
        if (mixer)
            ma_route_output(mixer, g_mixf, MA_PERIOD_FRAMES, 0);
    }
    ma_graph_unlock();

    for (i = 0u; i < DELTA_AUDIO_DEVICES_MAX; i++) {
        ma_dev_t *d = &g_devs[i];
        float *outf;
        if (!d->used || !d->started || !d->ring)
            continue;
        outf = g_dev_has_input[i] ? g_devf[i] : g_mixf;
        for (j = 0u; j < MA_PERIOD_FRAMES * 2u; j++) {
            float v = outf[j];
            if (v > 1.0f)
                v = 1.0f;
            if (v < -1.0f)
                v = -1.0f;
            g_mix[j] = (int16_t)(v * 32767.0f);
        }
        ma_write_dev_ring(d, g_mix, MA_PERIOD_FRAMES);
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
        if ((int32_t)(delta_uptime_ms() - last_drv_try) >= 1000) {
            last_drv_try = delta_uptime_ms();
            ma_ensure_decoder();
            (void)ma_try_open_drivers();
        }
        if (any) {
            uint32_t t0 = delta_uptime_ms();
            uint32_t now;
            last_active = t0;
            ma_drv_start_all(ma_capture_needed());
            ma_mix_and_write();
            /* Привязка к началу периода без накопления и без «догона»:
             * работа над периодом не растягивает сам период. */
            next_ms = t0 + 20u;
            now = delta_uptime_ms();
            if ((int32_t)(next_ms - now) > 0)
                delta_sleep(next_ms - now);
        } else {
            uint32_t now = delta_uptime_ms();
            if (ma_any_driver_started() &&
                (int32_t)(now - last_active) >= 250) {
                ma_drv_stop_all();
            }
            delta_sleep(10);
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
    ma_ensure_decoder();
    if (!ma_try_open_drivers() && !ma_any_driver_open())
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
            /* Aудио-события — fire-and-forget: клиент не ждёт ответа.
             * Ответ оставался бы в mailbox отправителя и будил его
             * delta_ipc_wait(0u, ...) в бесконечном busy-loop. */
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
