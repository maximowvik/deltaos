/* kernel/lcompat_types.c — поддержка типов Linux-драйверов (TODO 2.2.2). */

#include "lcompat_types.h"

#include <stddef.h>

typedef struct lx_input_slot {
    int used;
    char name[LINUXK_TYPE_NAME_MAX];
    char phys[LINUXK_TYPE_NAME_MAX];
    const linuxk_input_ops_t *ops;
    void *ctx;
    int opened;
    uint32_t reported;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    linuxk_input_event_t queue[LINUXK_INPUT_QUEUE_MAX];
} lx_input_slot_t;

typedef struct lx_drm_slot {
    int used;
    char name[LINUXK_TYPE_NAME_MAX];
    char driver[LINUXK_TYPE_NAME_MAX];
    uint32_t max_width;
    uint32_t max_height;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    int connected;
    int dpms_on;
    const linuxk_drm_ops_t *ops;
    void *ctx;
    uint32_t caps;
    const linuxk_drm_ext_ops_t *ext_ops;
    void *ext_ctx;
    uint32_t brightness;
    uint32_t fence_timeout_ms;
} lx_drm_slot_t;

typedef struct lx_alsa_slot {
    int used;
    char name[LINUXK_TYPE_NAME_MAX];
    char driver[LINUXK_TYPE_NAME_MAX];
    const linuxk_alsa_ops_t *ops;
    void *ctx;
    int opened;
    int running;
    linuxk_alsa_params_t params;
} lx_alsa_slot_t;

typedef struct lx_net_slot {
    int used;
    char name[LINUXK_TYPE_NAME_MAX];
    uint8_t mac[6];
    uint32_t mtu;
    int up;
    const linuxk_netdev_ops_t *ops;
    void *ctx;
    linuxk_netdev_stats_t stats;
} lx_net_slot_t;

#define LX_NET_EXT_QUEUE 2u
typedef struct lx_ext_net_slot {
    int used;
    int owner_pid;
    char name[LINUXK_TYPE_NAME_MAX];
    uint8_t mac[6];
    uint32_t mtu;
    uint32_t tx_head, tx_tail, tx_count;
    uint32_t rx_head, rx_tail, rx_count;
    uint16_t tx_len[LX_NET_EXT_QUEUE];
    uint16_t rx_len[LX_NET_EXT_QUEUE];
    uint8_t tx_data[LX_NET_EXT_QUEUE][LINUXK_NET_MAX_PACKET];
    uint8_t rx_data[LX_NET_EXT_QUEUE][LINUXK_NET_MAX_PACKET];
} lx_ext_net_slot_t;

static lx_input_slot_t g_inputs[LINUXK_TYPE_MAX];
static lx_drm_slot_t g_drm[LINUXK_TYPE_MAX];
static lx_alsa_slot_t g_alsa[LINUXK_TYPE_MAX];
static lx_net_slot_t g_nets[LINUXK_TYPE_MAX];
static lx_ext_net_slot_t g_ext_nets[LINUXK_NET_EXT_MAX];
static int g_types_ready;

static unsigned lx_strlen(const char *s)
{
    unsigned n = 0;

    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int lx_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void lx_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void lx_zero(void *ptr, unsigned len)
{
    unsigned char *p = (unsigned char *)ptr;

    if (!p)
        return;
    while (len--)
        *p++ = 0;
}

static int lx_name_ok(const char *name)
{
    return name && name[0] && lx_strlen(name) < LINUXK_TYPE_NAME_MAX;
}

static int lx_opt_text_ok(const char *text)
{
    return !text || lx_strlen(text) < LINUXK_TYPE_NAME_MAX;
}

/* --- Input -------------------------------------------------------------- */

static lx_input_slot_t *lx_input_find(const char *name)
{
    unsigned i;

    if (!name || !name[0])
        return NULL;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_inputs[i].used && lx_streq(g_inputs[i].name, name))
            return &g_inputs[i];
    }
    return NULL;
}

int linuxk_input_register(const linuxk_input_desc_t *desc)
{
    unsigned i;
    lx_input_slot_t *slot;

    if (!g_types_ready || !desc || !lx_name_ok(desc->name) || !desc->ops)
        return -1;
    if (!lx_opt_text_ok(desc->phys))
        return -1;
    if (lx_input_find(desc->name))
        return -1;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_inputs[i].used)
            continue;
        slot = &g_inputs[i];
        lx_zero(slot, sizeof(*slot));
        slot->used = 1;
        lx_copy(slot->name, sizeof(slot->name), desc->name);
        lx_copy(slot->phys, sizeof(slot->phys),
                desc->phys ? desc->phys : "");
        slot->ops = desc->ops;
        slot->ctx = desc->ctx;
        return (int)i + 1;
    }
    return -1;
}

int linuxk_input_unregister(const char *name)
{
    lx_input_slot_t *slot = lx_input_find(name);

    if (!slot || slot->opened)
        return -1;
    lx_zero(slot, sizeof(*slot));
    return 0;
}

int linuxk_input_open(const char *name, int flags)
{
    lx_input_slot_t *slot = lx_input_find(name);

    if (!slot || slot->opened)
        return -1;
    if (slot->ops && slot->ops->open &&
        slot->ops->open(slot->ctx, flags) < 0)
        return -1;
    slot->opened = 1;
    return 0;
}

int linuxk_input_close(const char *name)
{
    lx_input_slot_t *slot = lx_input_find(name);

    if (!slot || !slot->opened)
        return -1;
    if (slot->ops && slot->ops->close)
        slot->ops->close(slot->ctx);
    slot->opened = 0;
    return 0;
}

int linuxk_input_report(const char *name, uint32_t type, uint32_t code,
                        int32_t value)
{
    lx_input_slot_t *slot = lx_input_find(name);

    if (!slot || slot->count >= LINUXK_INPUT_QUEUE_MAX)
        return -1;
    slot->queue[slot->tail].type = type;
    slot->queue[slot->tail].code = code;
    slot->queue[slot->tail].value = value;
    slot->tail = (slot->tail + 1u) % LINUXK_INPUT_QUEUE_MAX;
    slot->count++;
    slot->reported++;
    return 0;
}

int linuxk_input_poll(const char *name, linuxk_input_event_t *out)
{
    lx_input_slot_t *slot = lx_input_find(name);

    if (!slot || !out)
        return -1;
    if (slot->count == 0)
        return 0;
    *out = slot->queue[slot->head];
    slot->head = (slot->head + 1u) % LINUXK_INPUT_QUEUE_MAX;
    slot->count--;
    return 1;
}

int linuxk_input_set_led(const char *name, uint32_t code, int value)
{
    lx_input_slot_t *slot = lx_input_find(name);

    if (!slot || !slot->ops || !slot->ops->set_led)
        return -1;
    return slot->ops->set_led(slot->ctx, code, value);
}

int linuxk_input_info(const char *name, linuxk_input_info_t *out)
{
    lx_input_slot_t *slot = lx_input_find(name);

    if (!slot || !out)
        return 0;
    lx_zero(out, sizeof(*out));
    lx_copy(out->name, sizeof(out->name), slot->name);
    lx_copy(out->phys, sizeof(out->phys), slot->phys);
    out->opened = slot->opened;
    out->queued = slot->count;
    out->reported = slot->reported;
    return 1;
}

/* --- DRM/KMS ------------------------------------------------------------ */

static lx_drm_slot_t *lx_drm_find(const char *name)
{
    unsigned i;

    if (!name || !name[0])
        return NULL;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_drm[i].used && lx_streq(g_drm[i].name, name))
            return &g_drm[i];
    }
    return NULL;
}

int linuxk_drm_register(const linuxk_drm_desc_t *desc)
{
    unsigned i;
    lx_drm_slot_t *slot;

    if (!g_types_ready || !desc || !lx_name_ok(desc->name) ||
        !lx_opt_text_ok(desc->driver) || !desc->ops ||
        !desc->ops->mode_set)
        return -1;
    if (!desc->max_width || !desc->max_height ||
        !desc->width || !desc->height || !desc->bpp ||
        desc->width > desc->max_width ||
        desc->height > desc->max_height)
        return -1;
    if (lx_drm_find(desc->name))
        return -1;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_drm[i].used)
            continue;
        slot = &g_drm[i];
        lx_zero(slot, sizeof(*slot));
        slot->used = 1;
        lx_copy(slot->name, sizeof(slot->name), desc->name);
        lx_copy(slot->driver, sizeof(slot->driver),
                desc->driver ? desc->driver : "lcompat-drm");
        slot->max_width = desc->max_width;
        slot->max_height = desc->max_height;
        slot->width = desc->width;
        slot->height = desc->height;
        slot->bpp = desc->bpp;
        slot->connected = 1;
        slot->dpms_on = 1;
        slot->ops = desc->ops;
        slot->ctx = desc->ctx;
        return (int)i + 1;
    }
    return -1;
}

int linuxk_drm_unregister(const char *name)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot)
        return -1;
    lx_zero(slot, sizeof(*slot));
    return 0;
}

int linuxk_drm_mode_set(const char *name, uint32_t width, uint32_t height,
                        uint32_t bpp)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || !width || !height || !bpp ||
        width > slot->max_width || height > slot->max_height)
        return -1;
    if (slot->ops->mode_set(slot->ctx, width, height, bpp) < 0)
        return -1;
    slot->width = width;
    slot->height = height;
    slot->bpp = bpp;
    return 0;
}

int linuxk_drm_page_flip(const char *name, uint32_t fb_addr)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || !slot->ops->page_flip || !fb_addr)
        return -1;
    return slot->ops->page_flip(slot->ctx, fb_addr) < 0 ? -1 : 0;
}

int linuxk_drm_dpms(const char *name, int on)
{
    lx_drm_slot_t *slot = lx_drm_find(name);
    int state = on ? 1 : 0;

    if (!slot)
        return -1;
    if (slot->ops->dpms && slot->ops->dpms(slot->ctx, state) < 0)
        return -1;
    slot->dpms_on = state;
    return 0;
}

int linuxk_drm_info(const char *name, linuxk_drm_info_t *out)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || !out)
        return 0;
    lx_zero(out, sizeof(*out));
    lx_copy(out->name, sizeof(out->name), slot->name);
    lx_copy(out->driver, sizeof(out->driver), slot->driver);
    out->width = slot->width;
    out->height = slot->height;
    out->bpp = slot->bpp;
    out->max_width = slot->max_width;
    out->max_height = slot->max_height;
    out->connected = slot->connected;
    out->dpms_on = slot->dpms_on;
    return 1;
}

int linuxk_drm_extend(const char *name, uint32_t caps,
                      const linuxk_drm_ext_ops_t *ops, void *ctx)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || !ops || caps == 0u || (caps & ~LINUXK_DRM_CAP_ALL) != 0u)
        return -1;
    if ((caps & LINUXK_DRM_CAP_FENCE) &&
        !ops->fence_signal && !ops->fence_wait)
        return -1;
    if ((caps & LINUXK_DRM_CAP_ATOMIC) && !ops->atomic_commit)
        return -1;
    slot->caps = caps;
    slot->ext_ops = ops;
    slot->ext_ctx = ctx;
    return 0;
}

uint32_t linuxk_drm_caps(const char *name)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    return slot ? slot->caps : 0u;
}

int linuxk_drm_fence_signal(const char *name, uint32_t fence_id)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || fence_id == 0u || !(slot->caps & LINUXK_DRM_CAP_FENCE) ||
        !slot->ext_ops || !slot->ext_ops->fence_signal)
        return -1;
    return slot->ext_ops->fence_signal(slot->ext_ctx, fence_id) < 0 ? -1 : 0;
}

int linuxk_drm_fence_wait(const char *name, uint32_t fence_id,
                          uint32_t timeout_ms)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || fence_id == 0u || !(slot->caps & LINUXK_DRM_CAP_FENCE) ||
        !slot->ext_ops || !slot->ext_ops->fence_wait)
        return -1;
    return slot->ext_ops->fence_wait(slot->ext_ctx, fence_id, timeout_ms) < 0
               ? -1 : 0;
}

int linuxk_drm_atomic_commit(const char *name, uint32_t fb_addr,
                             uint32_t flags)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || fb_addr == 0u || !(slot->caps & LINUXK_DRM_CAP_ATOMIC) ||
        !slot->ext_ops || !slot->ext_ops->atomic_commit)
        return -1;
    return slot->ext_ops->atomic_commit(slot->ext_ctx, fb_addr, flags) < 0
               ? -1 : 0;
}

int linuxk_drm_set_property(const char *name, uint32_t prop, uint32_t value)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot)
        return -1;
    if (prop == LINUXK_DRM_PROP_DPMS)
        return linuxk_drm_dpms(name, value ? 1 : 0);
    if (prop == LINUXK_DRM_PROP_BRIGHTNESS) {
        if ((slot->caps & LINUXK_DRM_CAP_PROPERTY) &&
            slot->ext_ops && slot->ext_ops->set_property &&
            slot->ext_ops->set_property(slot->ext_ctx, prop, value) < 0)
            return -1;
        slot->brightness = value;
        return 0;
    }
    if (prop == LINUXK_DRM_PROP_FENCE_TIMEOUT) {
        if (slot->ext_ops && slot->ext_ops->set_property &&
            slot->ext_ops->set_property(slot->ext_ctx, prop, value) < 0)
            return -1;
        slot->fence_timeout_ms = value;
        return 0;
    }
    return -1;
}

int linuxk_drm_get_property(const char *name, uint32_t prop, uint32_t *value)
{
    lx_drm_slot_t *slot = lx_drm_find(name);

    if (!slot || !value)
        return -1;
    if (prop == LINUXK_DRM_PROP_DPMS) {
        *value = (uint32_t)(slot->dpms_on ? 1 : 0);
        return 0;
    }
    if (prop == LINUXK_DRM_PROP_BRIGHTNESS) {
        if ((slot->caps & LINUXK_DRM_CAP_PROPERTY) &&
            slot->ext_ops && slot->ext_ops->get_property)
            return slot->ext_ops->get_property(slot->ext_ctx, prop, value) < 0
                       ? -1 : 0;
        *value = slot->brightness;
        return 0;
    }
    if (prop == LINUXK_DRM_PROP_FENCE_TIMEOUT) {
        *value = slot->fence_timeout_ms;
        return 0;
    }
    return -1;
}

/* --- ALSA --------------------------------------------------------------- */

static lx_alsa_slot_t *lx_alsa_find(const char *name)
{
    unsigned i;

    if (!name || !name[0])
        return NULL;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_alsa[i].used && lx_streq(g_alsa[i].name, name))
            return &g_alsa[i];
    }
    return NULL;
}

int linuxk_alsa_register(const linuxk_alsa_desc_t *desc)
{
    unsigned i;
    lx_alsa_slot_t *slot;

    if (!g_types_ready || !desc || !lx_name_ok(desc->name) ||
        !lx_opt_text_ok(desc->driver) || !desc->ops)
        return -1;
    if (lx_alsa_find(desc->name))
        return -1;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_alsa[i].used)
            continue;
        slot = &g_alsa[i];
        lx_zero(slot, sizeof(*slot));
        slot->used = 1;
        lx_copy(slot->name, sizeof(slot->name), desc->name);
        lx_copy(slot->driver, sizeof(slot->driver),
                desc->driver ? desc->driver : "lcompat-alsa");
        slot->ops = desc->ops;
        slot->ctx = desc->ctx;
        return (int)i + 1;
    }
    return -1;
}

int linuxk_alsa_unregister(const char *name)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);

    if (!slot || slot->opened)
        return -1;
    lx_zero(slot, sizeof(*slot));
    return 0;
}

int linuxk_alsa_open(const char *name, int flags)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);

    if (!slot || slot->opened)
        return -1;
    if (slot->ops->open && slot->ops->open(slot->ctx, flags) < 0)
        return -1;
    slot->opened = 1;
    slot->running = 0;
    return 0;
}

int linuxk_alsa_close(const char *name)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);

    if (!slot || !slot->opened)
        return -1;
    if (slot->ops->close)
        (void)slot->ops->close(slot->ctx);
    slot->opened = 0;
    slot->running = 0;
    return 0;
}

int linuxk_alsa_set_params(const char *name,
                           const linuxk_alsa_params_t *params)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);

    if (!slot || !params || params->rate < 8000u ||
        params->rate > 192000u || params->channels < 1u ||
        params->channels > 8u || params->format != LINUXK_ALSA_FMT_S16_LE ||
        params->period_bytes == 0 ||
        params->buffer_bytes < params->period_bytes)
        return -1;
    if (slot->ops->set_params &&
        slot->ops->set_params(slot->ctx, params) < 0)
        return -1;
    slot->params = *params;
    return 0;
}

int linuxk_alsa_write(const char *name, const void *buf, uint32_t len)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);

    if (!slot || !slot->opened || (!buf && len) || !slot->ops->write)
        return -1;
    return slot->ops->write(slot->ctx, buf, len);
}

int linuxk_alsa_read(const char *name, void *buf, uint32_t len)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);

    if (!slot || !slot->opened || (!buf && len) || !slot->ops->read)
        return -1;
    return slot->ops->read(slot->ctx, buf, len);
}

int linuxk_alsa_trigger(const char *name, int start)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);
    int state = start ? 1 : 0;

    if (!slot || !slot->opened)
        return -1;
    if (slot->ops->trigger && slot->ops->trigger(slot->ctx, state) < 0)
        return -1;
    slot->running = state;
    return 0;
}

int linuxk_alsa_info(const char *name, linuxk_alsa_info_t *out)
{
    lx_alsa_slot_t *slot = lx_alsa_find(name);

    if (!slot || !out)
        return 0;
    lx_zero(out, sizeof(*out));
    lx_copy(out->name, sizeof(out->name), slot->name);
    lx_copy(out->driver, sizeof(out->driver), slot->driver);
    out->opened = slot->opened;
    out->running = slot->running;
    out->params = slot->params;
    return 1;
}

/* --- Network ------------------------------------------------------------ */

static lx_net_slot_t *lx_net_find(const char *name)
{
    unsigned i;

    if (!name || !name[0])
        return NULL;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_nets[i].used && lx_streq(g_nets[i].name, name))
            return &g_nets[i];
    }
    return NULL;
}

int linuxk_netdev_register(const linuxk_netdev_desc_t *desc)
{
    unsigned i, j;
    lx_net_slot_t *slot;
    uint32_t mtu;

    if (!g_types_ready || !desc || !lx_name_ok(desc->name) ||
        !desc->mac || !desc->ops || !desc->ops->start_xmit)
        return -1;
    mtu = desc->mtu ? desc->mtu : 1500u;
    if (mtu < 68u || mtu > 9000u)
        return -1;
    if (lx_net_find(desc->name))
        return -1;
    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        if (g_nets[i].used)
            continue;
        slot = &g_nets[i];
        lx_zero(slot, sizeof(*slot));
        slot->used = 1;
        lx_copy(slot->name, sizeof(slot->name), desc->name);
        for (j = 0; j < 6u; j++)
            slot->mac[j] = desc->mac[j];
        slot->mtu = mtu;
        slot->ops = desc->ops;
        slot->ctx = desc->ctx;
        return (int)i + 1;
    }
    return -1;
}

int linuxk_netdev_unregister(const char *name)
{
    lx_net_slot_t *slot = lx_net_find(name);

    if (!slot || slot->up)
        return -1;
    lx_zero(slot, sizeof(*slot));
    return 0;
}

int linuxk_netdev_open(const char *name)
{
    lx_net_slot_t *slot = lx_net_find(name);

    if (!slot || slot->up)
        return -1;
    if (slot->ops->open && slot->ops->open(slot->ctx) < 0)
        return -1;
    slot->up = 1;
    return 0;
}

int linuxk_netdev_stop(const char *name)
{
    lx_net_slot_t *slot = lx_net_find(name);

    if (!slot || !slot->up)
        return -1;
    if (slot->ops->stop)
        slot->ops->stop(slot->ctx);
    slot->up = 0;
    return 0;
}

int linuxk_netdev_send(const char *name, const void *data, uint32_t len)
{
    lx_net_slot_t *slot = lx_net_find(name);

    if (!slot || !slot->up || !data || len == 0 ||
        len > LINUXK_NET_MAX_PACKET)
        return -1;
    if (slot->ops->start_xmit(slot->ctx, data, len) < 0) {
        slot->stats.tx_errors++;
        return -1;
    }
    slot->stats.tx_packets++;
    slot->stats.tx_bytes += len;
    return 0;
}

int linuxk_netdev_receive(const char *name, void *buf, uint32_t capacity)
{
    lx_net_slot_t *slot = lx_net_find(name);
    int n;

    if (!slot || !slot->up || !slot->ops->poll_rx ||
        (!buf && capacity))
        return -1;
    n = slot->ops->poll_rx(slot->ctx, buf, capacity);
    if (n < 0) {
        slot->stats.rx_errors++;
        return -1;
    }
    if ((uint32_t)n > capacity)
        n = (int)capacity;
    if (n > 0) {
        slot->stats.rx_packets++;
        slot->stats.rx_bytes += (uint32_t)n;
    }
    return n;
}

int linuxk_netdev_info(const char *name, linuxk_netdev_info_t *out)
{
    lx_net_slot_t *slot = lx_net_find(name);
    unsigned i;

    if (!slot || !out)
        return 0;
    lx_zero(out, sizeof(*out));
    lx_copy(out->name, sizeof(out->name), slot->name);
    for (i = 0; i < 6u; i++)
        out->mac[i] = slot->mac[i];
    out->mtu = slot->mtu;
    out->up = slot->up;
    return 1;
}

int linuxk_netdev_stats(const char *name, linuxk_netdev_stats_t *out)
{
    lx_net_slot_t *slot = lx_net_find(name);

    if (!slot || !out)
        return 0;
    *out = slot->stats;
    return 1;
}

int linuxk_netdev_count(void)
{
    unsigned i;
    int n = 0;

    for (i = 0; i < LINUXK_TYPE_MAX; i++)
        if (g_nets[i].used)
            n++;
    return n;
}

int linuxk_netdev_get(unsigned index, linuxk_netdev_info_t *info,
                      linuxk_netdev_stats_t *stats)
{
    unsigned i, j;
    unsigned seen = 0;

    for (i = 0; i < LINUXK_TYPE_MAX; i++) {
        lx_net_slot_t *slot = &g_nets[i];
        if (!slot->used)
            continue;
        if (seen != index) {
            seen++;
            continue;
        }
        if (info) {
            lx_zero(info, sizeof(*info));
            lx_copy(info->name, sizeof(info->name), slot->name);
            for (j = 0; j < 6u; j++)
                info->mac[j] = slot->mac[j];
            info->mtu = slot->mtu;
            info->up = slot->up;
        }
        if (stats)
            *stats = slot->stats;
        return 1;
    }
    return 0;
}

/* --- Внешний сетевой мост ----------------------------------------------- */

static lx_ext_net_slot_t *lx_ext_net_find(int slot, int owner_pid)
{
    if (slot < 0 || slot >= (int)LINUXK_NET_EXT_MAX)
        return NULL;
    if (!g_ext_nets[slot].used || g_ext_nets[slot].owner_pid != owner_pid)
        return NULL;
    return &g_ext_nets[slot];
}

static void lx_ext_net_reset_queues(lx_ext_net_slot_t *slot)
{
    if (!slot)
        return;
    slot->tx_head = slot->tx_tail = slot->tx_count = 0;
    slot->rx_head = slot->rx_tail = slot->rx_count = 0;
}

static int lx_ext_net_open(void *ctx)
{
    lx_ext_net_slot_t *slot = (lx_ext_net_slot_t *)ctx;
    if (!slot)
        return -1;
    lx_ext_net_reset_queues(slot);
    return 0;
}

static void lx_ext_net_stop(void *ctx)
{
    lx_ext_net_reset_queues((lx_ext_net_slot_t *)ctx);
}

static int lx_ext_net_xmit(void *ctx, const void *data, uint32_t len)
{
    lx_ext_net_slot_t *slot = (lx_ext_net_slot_t *)ctx;
    uint32_t i;
    uint32_t q;

    if (!slot || !data || len == 0 || len > LINUXK_NET_MAX_PACKET ||
        slot->tx_count >= LX_NET_EXT_QUEUE)
        return -1;
    q = slot->tx_tail;
    for (i = 0; i < len; i++)
        slot->tx_data[q][i] = ((const uint8_t *)data)[i];
    slot->tx_len[q] = (uint16_t)len;
    slot->tx_tail = (slot->tx_tail + 1u) % LX_NET_EXT_QUEUE;
    slot->tx_count++;
    return 0;
}

static int lx_ext_net_poll(void *ctx, void *buf, uint32_t capacity)
{
    lx_ext_net_slot_t *slot = (lx_ext_net_slot_t *)ctx;
    uint32_t i;
    uint32_t q;
    uint32_t len;

    if (!slot || (!buf && capacity))
        return -1;
    if (slot->rx_count == 0)
        return 0;
    q = slot->rx_head;
    len = slot->rx_len[q];
    if (capacity < len)
        return -1;
    for (i = 0; i < len; i++)
        ((uint8_t *)buf)[i] = slot->rx_data[q][i];
    slot->rx_head = (slot->rx_head + 1u) % LX_NET_EXT_QUEUE;
    slot->rx_count--;
    return (int)len;
}

static const linuxk_netdev_ops_t g_ext_net_ops = {
    lx_ext_net_open,
    lx_ext_net_stop,
    lx_ext_net_xmit,
    lx_ext_net_poll
};

int linuxk_netdev_external_register(const char *name, const uint8_t mac[6],
                                    uint32_t mtu, int owner_pid)
{
    lx_ext_net_slot_t *slot;
    linuxk_netdev_desc_t desc;
    unsigned i, j;

    if (!g_types_ready || !name || !mac || owner_pid <= 0 ||
        !lx_name_ok(name) || lx_net_find(name))
        return -1;
    for (i = 0; i < LINUXK_NET_EXT_MAX; i++) {
        if (!g_ext_nets[i].used)
            break;
    }
    if (i == LINUXK_NET_EXT_MAX)
        return -1;
    slot = &g_ext_nets[i];
    lx_zero(slot, sizeof(*slot));
    slot->used = 1;
    slot->owner_pid = owner_pid;
    lx_copy(slot->name, sizeof(slot->name), name);
    for (j = 0; j < 6u; j++)
        slot->mac[j] = mac[j];
    slot->mtu = mtu ? mtu : 1500u;

    desc.name = slot->name;
    desc.mac = slot->mac;
    desc.mtu = slot->mtu;
    desc.ops = &g_ext_net_ops;
    desc.ctx = slot;
    if (linuxk_netdev_register(&desc) < 0) {
        lx_zero(slot, sizeof(*slot));
        return -1;
    }
    /* Аппаратный драйвер зарегистрировал готовый интерфейс: поднимаем
     * netdev сразу, чтобы сетевой стек/программы могли работать с ним. */
    if (linuxk_netdev_open(slot->name) < 0) {
        (void)linuxk_netdev_unregister(slot->name);
        lx_zero(slot, sizeof(*slot));
        return -1;
    }
    return (int)i;
}

int linuxk_netdev_external_unregister(int slot_id, int owner_pid)
{
    lx_ext_net_slot_t *slot = lx_ext_net_find(slot_id, owner_pid);
    lx_net_slot_t *net;

    if (!slot)
        return -1;
    net = lx_net_find(slot->name);
    if (net) {
        if (net->up)
            (void)linuxk_netdev_stop(slot->name);
        (void)linuxk_netdev_unregister(slot->name);
    }
    lx_zero(slot, sizeof(*slot));
    return 0;
}

int linuxk_netdev_external_tx_pop(int slot_id, int owner_pid,
                                  void *buf, uint32_t capacity)
{
    lx_ext_net_slot_t *slot = lx_ext_net_find(slot_id, owner_pid);
    uint32_t q, len, i;

    if (!slot || !buf)
        return -1;
    if (slot->tx_count == 0)
        return 0;
    q = slot->tx_head;
    len = slot->tx_len[q];
    if (capacity < len)
        return -1;
    for (i = 0; i < len; i++)
        ((uint8_t *)buf)[i] = slot->tx_data[q][i];
    slot->tx_head = (slot->tx_head + 1u) % LX_NET_EXT_QUEUE;
    slot->tx_count--;
    return (int)len;
}

int linuxk_netdev_external_rx_push(int slot_id, int owner_pid,
                                   const void *data, uint32_t len)
{
    lx_ext_net_slot_t *slot = lx_ext_net_find(slot_id, owner_pid);
    uint32_t q, i;

    if (!slot || !data || len == 0 || len > LINUXK_NET_MAX_PACKET ||
        slot->rx_count >= LX_NET_EXT_QUEUE)
        return -1;
    q = slot->rx_tail;
    for (i = 0; i < len; i++)
        slot->rx_data[q][i] = ((const uint8_t *)data)[i];
    slot->rx_len[q] = (uint16_t)len;
    slot->rx_tail = (slot->rx_tail + 1u) % LX_NET_EXT_QUEUE;
    slot->rx_count++;
    return 0;
}

void linuxk_netdev_external_cleanup_pid(int owner_pid)
{
    unsigned i;
    if (owner_pid <= 0)
        return;
    for (i = 0; i < LINUXK_NET_EXT_MAX; i++) {
        if (g_ext_nets[i].used && g_ext_nets[i].owner_pid == owner_pid)
            (void)linuxk_netdev_external_unregister((int)i, owner_pid);
    }
}

/* --- Встроенные виртуальные драйверы ----------------------------------- */

static int lx_snd_open(void *ctx, int flags)
{
    (void)ctx;
    (void)flags;
    return 0;
}

static int lx_snd_close(void *ctx)
{
    (void)ctx;
    return 0;
}

static int lx_snd_set_params(void *ctx, const linuxk_alsa_params_t *params)
{
    (void)ctx;
    (void)params;
    return 0;
}

static int lx_snd_write(void *ctx, const void *buf, uint32_t len)
{
    (void)ctx;
    (void)buf;
    return (int)len;
}

static int lx_snd_trigger(void *ctx, int start)
{
    (void)ctx;
    (void)start;
    return 0;
}

static int lx_snd_read_fixed(void *ctx, void *buf, uint32_t len)
{
    unsigned char *p = (unsigned char *)buf;
    uint32_t i;

    (void)ctx;
    if (!p && len)
        return -1;
    for (i = 0; i < len; i++)
        p[i] = 0;
    return (int)len;
}

static const linuxk_alsa_ops_t g_sndnull_ops = {
    lx_snd_open,
    lx_snd_close,
    lx_snd_set_params,
    lx_snd_write,
    lx_snd_read_fixed,
    lx_snd_trigger
};

static uint8_t g_lo_packet[LINUXK_NET_MAX_PACKET];
static uint32_t g_lo_len;

static int lx_lo_open(void *ctx)
{
    (void)ctx;
    g_lo_len = 0;
    return 0;
}

static void lx_lo_stop(void *ctx)
{
    (void)ctx;
    g_lo_len = 0;
}

static int lx_lo_xmit(void *ctx, const void *data, uint32_t len)
{
    const uint8_t *src = (const uint8_t *)data;
    uint32_t i;

    (void)ctx;
    if (!src || len == 0 || len > LINUXK_NET_MAX_PACKET)
        return -1;
    for (i = 0; i < len; i++)
        g_lo_packet[i] = src[i];
    g_lo_len = len;
    return 0;
}

static int lx_lo_poll(void *ctx, void *buf, uint32_t capacity)
{
    uint8_t *dst = (uint8_t *)buf;
    uint32_t i;

    (void)ctx;
    if (!dst && capacity)
        return -1;
    if (g_lo_len == 0)
        return 0;
    if (capacity < g_lo_len)
        return -1;
    for (i = 0; i < g_lo_len; i++)
        dst[i] = g_lo_packet[i];
    i = g_lo_len;
    g_lo_len = 0;
    return (int)i;
}

static const linuxk_netdev_ops_t g_lo_ops = {
    lx_lo_open,
    lx_lo_stop,
    lx_lo_xmit,
    lx_lo_poll
};

static const uint8_t g_lo_mac[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };

void lcompat_types_init(void)
{
    linuxk_alsa_desc_t alsa_desc;
    linuxk_netdev_desc_t net_desc;

    g_types_ready = 0;
    lx_zero(g_inputs, sizeof(g_inputs));
    lx_zero(g_drm, sizeof(g_drm));
    lx_zero(g_alsa, sizeof(g_alsa));
    lx_zero(g_nets, sizeof(g_nets));
    lx_zero(g_ext_nets, sizeof(g_ext_nets));
    g_lo_len = 0;
    g_types_ready = 1;

    alsa_desc.name = "sndnull";
    alsa_desc.driver = "lcompat-null";
    alsa_desc.ops = &g_sndnull_ops;
    alsa_desc.ctx = NULL;
    (void)linuxk_alsa_register(&alsa_desc);

    net_desc.name = "lo";
    net_desc.mac = g_lo_mac;
    net_desc.mtu = 1500u;
    net_desc.ops = &g_lo_ops;
    net_desc.ctx = NULL;
    (void)linuxk_netdev_register(&net_desc);
}

int lcompat_types_ready(void)
{
    return g_types_ready;
}
