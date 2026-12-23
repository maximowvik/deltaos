/* Host test for Linux driver-type support (TODO 2.2.2):
 * input, DRM/KMS, ALSA PCM and network netdev adapters. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/lcompat_types.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition, ...) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

/* --- Input mock --------------------------------------------------------- */

typedef struct fake_input {
    int opens;
    int closes;
    int leds;
    uint32_t last_led_code;
    int last_led_value;
    int fail_open;
} fake_input_t;

static int fi_open(void *ctx, int flags)
{
    fake_input_t *f = (fake_input_t *)ctx;

    (void)flags;
    if (!f)
        return -1;
    f->opens++;
    return f->fail_open ? -1 : 0;
}

static void fi_close(void *ctx)
{
    fake_input_t *f = (fake_input_t *)ctx;

    if (f)
        f->closes++;
}

static int fi_set_led(void *ctx, uint32_t code, int value)
{
    fake_input_t *f = (fake_input_t *)ctx;

    if (!f)
        return -1;
    f->leds++;
    f->last_led_code = code;
    f->last_led_value = value;
    return 0;
}

static const linuxk_input_ops_t fi_ops = { fi_open, fi_close, fi_set_led };

static void check_input(void)
{
    fake_input_t fake;
    linuxk_input_desc_t desc;
    linuxk_input_info_t info;
    linuxk_input_event_t ev;

    memset(&fake, 0, sizeof(fake));
    desc.name = "testkbd";
    desc.phys = "isa/serio0";
    desc.ops = &fi_ops;
    desc.ctx = &fake;
    CHECK(linuxk_input_register(NULL) < 0, "input NULL desc");
    desc.ops = NULL;
    CHECK(linuxk_input_register(&desc) < 0, "input missing ops");
    desc.ops = &fi_ops;
    desc.name = "";
    CHECK(linuxk_input_register(&desc) < 0, "input empty name");
    desc.name = "testkbd";
    CHECK(linuxk_input_register(&desc) > 0, "register input device");
    CHECK(linuxk_input_register(&desc) < 0, "duplicate input rejected");
    CHECK(linuxk_input_open("missing", 0) < 0, "open missing input");
    CHECK(linuxk_input_info("testkbd", &info) == 1 &&
          strcmp(info.name, "testkbd") == 0 &&
          strcmp(info.phys, "isa/serio0") == 0 &&
          info.opened == 0 && info.reported == 0,
          "input info after register");
    CHECK(linuxk_input_open("testkbd", 0) == 0 && fake.opens == 1,
          "input open callback");
    CHECK(linuxk_input_open("testkbd", 0) < 0, "double input open rejected");
    CHECK(linuxk_input_report("testkbd", LINUXK_EV_KEY, 30, 1) == 0,
          "input report key down");
    CHECK(linuxk_input_report("testkbd", LINUXK_EV_KEY, 30, 0) == 0,
          "input report key up");
    CHECK(linuxk_input_report("testkbd", LINUXK_EV_REL, 0, 5) == 0,
          "input report rel");
    CHECK(linuxk_input_info("testkbd", &info) == 1 &&
          info.opened == 1 && info.queued == 3 && info.reported == 3,
          "input info queued");
    CHECK(linuxk_input_poll("testkbd", &ev) == 1 &&
          ev.type == LINUXK_EV_KEY && ev.code == 30 && ev.value == 1,
          "input poll first event");
    CHECK(linuxk_input_poll("testkbd", &ev) == 1 &&
          ev.type == LINUXK_EV_KEY && ev.code == 30 && ev.value == 0,
          "input poll second event");
    CHECK(linuxk_input_poll("testkbd", &ev) == 1 &&
          ev.type == LINUXK_EV_REL && ev.code == 0 && ev.value == 5,
          "input poll third event");
    CHECK(linuxk_input_poll("testkbd", &ev) == 0, "input poll empty");
    CHECK(linuxk_input_set_led("testkbd", 3, 1) == 0 &&
          fake.leds == 1 && fake.last_led_code == 3 &&
          fake.last_led_value == 1, "input set_led callback");
    CHECK(linuxk_input_unregister("testkbd") < 0,
          "unregister opened input refused");
    CHECK(linuxk_input_close("testkbd") == 0 && fake.closes == 1,
          "input close callback");
    CHECK(linuxk_input_close("testkbd") < 0, "double input close rejected");
    CHECK(linuxk_input_unregister("testkbd") == 0,
          "unregister input device");
    CHECK(linuxk_input_info("testkbd", &info) == 0,
          "input info after unregister");
    CHECK(linuxk_input_unregister("testkbd") < 0,
          "double input unregister rejected");
}

/* --- DRM/KMS mock ------------------------------------------------------- */

typedef struct fake_drm {
    int modes;
    int flips;
    int dpms_calls;
    uint32_t last_w, last_h, last_bpp;
    uint32_t last_fb;
    int last_dpms;
    int fail_mode;
} fake_drm_t;

static int fd_mode_set(void *ctx, uint32_t w, uint32_t h, uint32_t bpp)
{
    fake_drm_t *f = (fake_drm_t *)ctx;

    if (!f)
        return -1;
    f->modes++;
    f->last_w = w;
    f->last_h = h;
    f->last_bpp = bpp;
    return f->fail_mode ? -1 : 0;
}

static int fd_page_flip(void *ctx, uint32_t fb_addr)
{
    fake_drm_t *f = (fake_drm_t *)ctx;

    if (!f)
        return -1;
    f->flips++;
    f->last_fb = fb_addr;
    return 0;
}

static int fd_dpms(void *ctx, int on)
{
    fake_drm_t *f = (fake_drm_t *)ctx;

    if (!f)
        return -1;
    f->dpms_calls++;
    f->last_dpms = on;
    return 0;
}

static const linuxk_drm_ops_t fd_ops = { fd_mode_set, fd_page_flip, fd_dpms };

static void check_drm(void)
{
    fake_drm_t fake;
    linuxk_drm_desc_t desc;
    linuxk_drm_info_t info;

    memset(&fake, 0, sizeof(fake));
    desc.name = "card0";
    desc.driver = "test-drm";
    desc.max_width = 1920;
    desc.max_height = 1080;
    desc.width = 1024;
    desc.height = 768;
    desc.bpp = 32;
    desc.ops = &fd_ops;
    desc.ctx = &fake;
    CHECK(linuxk_drm_register(NULL) < 0, "drm NULL desc");
    desc.ops = NULL;
    CHECK(linuxk_drm_register(&desc) < 0, "drm missing ops");
    desc.ops = &fd_ops;
    desc.width = 2000;
    CHECK(linuxk_drm_register(&desc) < 0, "drm preferred above max");
    desc.width = 1024;
    CHECK(linuxk_drm_register(&desc) > 0, "register drm device");
    CHECK(linuxk_drm_register(&desc) < 0, "duplicate drm rejected");
    CHECK(linuxk_drm_info("card0", &info) == 1 &&
          strcmp(info.name, "card0") == 0 &&
          strcmp(info.driver, "test-drm") == 0 &&
          info.width == 1024 && info.height == 768 && info.bpp == 32 &&
          info.connected == 1 && info.dpms_on == 1,
          "drm info after register");
    CHECK(linuxk_drm_mode_set("card0", 1280, 720, 32) == 0 &&
          fake.modes == 1 && fake.last_w == 1280 && fake.last_h == 720 &&
          fake.last_bpp == 32, "drm mode_set callback");
    CHECK(linuxk_drm_info("card0", &info) == 1 &&
          info.width == 1280 && info.height == 720,
          "drm info after mode_set");
    CHECK(linuxk_drm_mode_set("card0", 2048, 720, 32) < 0,
          "drm mode_set above max rejected");
    fake.fail_mode = 1;
    CHECK(linuxk_drm_mode_set("card0", 1024, 768, 32) < 0,
          "drm mode_set callback error propagated");
    fake.fail_mode = 0;
    CHECK(linuxk_drm_page_flip("card0", 0x100000) == 0 &&
          fake.flips == 1 && fake.last_fb == 0x100000,
          "drm page_flip callback");
    CHECK(linuxk_drm_page_flip("card0", 0) < 0,
          "drm page_flip NULL fb rejected");
    CHECK(linuxk_drm_dpms("card0", 0) == 0 && fake.dpms_calls == 1 &&
          fake.last_dpms == 0, "drm dpms off");
    CHECK(linuxk_drm_info("card0", &info) == 1 && info.dpms_on == 0,
          "drm info dpms off");
    CHECK(linuxk_drm_dpms("card0", 1) == 0 && fake.last_dpms == 1,
          "drm dpms on");
    CHECK(linuxk_drm_unregister("card0") == 0, "unregister drm device");
    CHECK(linuxk_drm_info("card0", &info) == 0, "drm info after unregister");
    CHECK(linuxk_drm_unregister("card0") < 0, "double drm unregister");
}

typedef struct fake_drm_ext {
    int signals;
    int waits;
    int commits;
    int set_props;
    int get_props;
    uint32_t last_fence;
    uint32_t last_flags;
    uint32_t last_prop;
    uint32_t last_value;
    uint32_t last_timeout;
    uint32_t brightness;
} fake_drm_ext_t;

static int fde_fence_signal(void *ctx, uint32_t fence_id)
{
    fake_drm_ext_t *f = (fake_drm_ext_t *)ctx;
    if (!f || fence_id == 0u)
        return -1;
    f->signals++;
    f->last_fence = fence_id;
    return 0;
}

static int fde_fence_wait(void *ctx, uint32_t fence_id, uint32_t timeout_ms)
{
    fake_drm_ext_t *f = (fake_drm_ext_t *)ctx;
    if (!f || fence_id == 0u)
        return -1;
    f->waits++;
    f->last_fence = fence_id;
    f->last_timeout = timeout_ms;
    return 0;
}

static int fde_atomic_commit(void *ctx, uint32_t fb_addr, uint32_t flags)
{
    fake_drm_ext_t *f = (fake_drm_ext_t *)ctx;
    if (!f || fb_addr == 0u)
        return -1;
    f->commits++;
    f->last_flags = flags;
    return 0;
}

static int fde_set_property(void *ctx, uint32_t prop, uint32_t value)
{
    fake_drm_ext_t *f = (fake_drm_ext_t *)ctx;
    if (!f)
        return -1;
    f->set_props++;
    f->last_prop = prop;
    f->last_value = value;
    if (prop == LINUXK_DRM_PROP_BRIGHTNESS)
        f->brightness = value;
    return 0;
}

static int fde_get_property(void *ctx, uint32_t prop, uint32_t *value)
{
    fake_drm_ext_t *f = (fake_drm_ext_t *)ctx;
    if (!f || !value)
        return -1;
    f->get_props++;
    f->last_prop = prop;
    if (prop == LINUXK_DRM_PROP_BRIGHTNESS)
        *value = f->brightness;
    return 0;
}

static const linuxk_drm_ext_ops_t fde_ops = {
    fde_fence_signal, fde_fence_wait, fde_atomic_commit,
    fde_set_property, fde_get_property
};

static void check_drm_ext(void)
{
    fake_drm_t fake;
    fake_drm_ext_t ex;
    linuxk_drm_desc_t desc;
    uint32_t value = 0;

    memset(&fake, 0, sizeof(fake));
    memset(&ex, 0, sizeof(ex));
    desc.name = "card0";
    desc.driver = "ext-drm";
    desc.max_width = 1920;
    desc.max_height = 1080;
    desc.width = 1024;
    desc.height = 768;
    desc.bpp = 32;
    desc.ops = &fd_ops;
    desc.ctx = &fake;
    CHECK(linuxk_drm_register(&desc) > 0, "register ext drm device");
    CHECK(linuxk_drm_caps("card0") == 0u, "drm caps zero before extend");
    CHECK(linuxk_drm_fence_signal("card0", 1) < 0,
          "fence signal rejected without extension");
    CHECK(linuxk_drm_extend("card0", LINUXK_DRM_CAP_ALL, &fde_ops, &ex) == 0,
          "extend drm device");
    CHECK(linuxk_drm_caps("card0") == LINUXK_DRM_CAP_ALL,
          "drm caps after extend");
    CHECK(linuxk_drm_extend("missing", LINUXK_DRM_CAP_FENCE, &fde_ops, &ex) < 0,
          "extend missing drm rejected");
    CHECK(linuxk_drm_fence_signal("card0", 7) == 0 && ex.signals == 1 &&
          ex.last_fence == 7u, "drm fence_signal extension");
    CHECK(linuxk_drm_fence_wait("card0", 8, 500) == 0 && ex.waits == 1 &&
          ex.last_fence == 8u && ex.last_timeout == 500u,
          "drm fence_wait extension");
    CHECK(linuxk_drm_fence_signal("card0", 0) < 0,
          "drm fence id zero rejected");
    CHECK(linuxk_drm_atomic_commit("card0", 0x200000, 3) == 0 &&
          ex.commits == 1 && ex.last_flags == 3u,
          "drm atomic_commit extension");
    CHECK(linuxk_drm_atomic_commit("card0", 0, 0) < 0,
          "drm atomic_commit null fb rejected");
    CHECK(linuxk_drm_set_property("card0", LINUXK_DRM_PROP_DPMS, 0) == 0 &&
          linuxk_drm_get_property("card0", LINUXK_DRM_PROP_DPMS, &value) == 0 &&
          value == 0u, "drm property DPMS");
    CHECK(linuxk_drm_set_property("card0", LINUXK_DRM_PROP_BRIGHTNESS, 77) == 0 &&
          ex.set_props == 1 && ex.last_prop == LINUXK_DRM_PROP_BRIGHTNESS &&
          ex.last_value == 77u, "drm property brightness set");
    CHECK(linuxk_drm_get_property("card0", LINUXK_DRM_PROP_BRIGHTNESS, &value) == 0 &&
          value == 77u && ex.get_props == 1,
          "drm property brightness get");
    CHECK(linuxk_drm_set_property("card0", LINUXK_DRM_PROP_FENCE_TIMEOUT, 250) == 0 &&
          linuxk_drm_get_property("card0", LINUXK_DRM_PROP_FENCE_TIMEOUT, &value) == 0 &&
          value == 250u, "drm property fence timeout");
    CHECK(linuxk_drm_set_property("card0", 99, 1) < 0,
          "drm unknown property rejected");
    CHECK(linuxk_drm_unregister("card0") == 0 &&
          linuxk_drm_caps("card0") == 0u,
          "unregister extended drm device clears caps");
}

/* --- ALSA mock ---------------------------------------------------------- */

typedef struct fake_alsa {
    int opens;
    int closes;
    int params;
    int writes;
    int reads;
    int triggers;
    uint32_t last_len;
    int last_start;
    int fail_params;
} fake_alsa_t;

static int fa_open(void *ctx, int flags)
{
    fake_alsa_t *f = (fake_alsa_t *)ctx;

    (void)flags;
    if (!f)
        return -1;
    f->opens++;
    return 0;
}

static int fa_close(void *ctx)
{
    fake_alsa_t *f = (fake_alsa_t *)ctx;

    if (!f)
        return -1;
    f->closes++;
    return 0;
}

static int fa_params(void *ctx, const linuxk_alsa_params_t *p)
{
    fake_alsa_t *f = (fake_alsa_t *)ctx;

    if (!f || !p)
        return -1;
    f->params++;
    return f->fail_params ? -1 : 0;
}

static int fa_write(void *ctx, const void *buf, uint32_t len)
{
    fake_alsa_t *f = (fake_alsa_t *)ctx;

    if (!f || (!buf && len))
        return -1;
    f->writes++;
    f->last_len = len;
    return (int)len;
}

static int fa_read(void *ctx, void *buf, uint32_t len)
{
    fake_alsa_t *f = (fake_alsa_t *)ctx;

    if (!f || (!buf && len))
        return -1;
    f->reads++;
    f->last_len = len;
    if (buf)
        memset(buf, 0x7E, len);
    return (int)len;
}

static int fa_trigger(void *ctx, int start)
{
    fake_alsa_t *f = (fake_alsa_t *)ctx;

    if (!f)
        return -1;
    f->triggers++;
    f->last_start = start;
    return 0;
}

static const linuxk_alsa_ops_t fa_ops = {
    fa_open, fa_close, fa_params, fa_write, fa_read, fa_trigger
};

static void check_alsa(void)
{
    fake_alsa_t fake;
    linuxk_alsa_desc_t desc;
    linuxk_alsa_info_t info;
    linuxk_alsa_params_t params;
    char buf[4];

    memset(&fake, 0, sizeof(fake));
    CHECK(linuxk_alsa_info("sndnull", &info) == 1 &&
          strcmp(info.name, "sndnull") == 0 &&
          strcmp(info.driver, "lcompat-null") == 0,
          "builtin sndnull info");
    params.rate = 48000;
    params.channels = 2;
    params.format = LINUXK_ALSA_FMT_S16_LE;
    params.period_bytes = 1024;
    params.buffer_bytes = 4096;
    CHECK(linuxk_alsa_open("sndnull", 2) == 0,
          "builtin sndnull open");
    CHECK(linuxk_alsa_set_params("sndnull", &params) == 0,
          "builtin sndnull set_params");
    CHECK(linuxk_alsa_trigger("sndnull", 1) == 0,
          "builtin sndnull trigger");
    CHECK(linuxk_alsa_write("sndnull", "abcd", 4) == 4,
          "builtin sndnull write");
    memset(buf, 0x11, sizeof(buf));
    CHECK(linuxk_alsa_read("sndnull", buf, 4) == 4 &&
          buf[0] == 0 && buf[3] == 0, "builtin sndnull read");
    CHECK(linuxk_alsa_close("sndnull") == 0,
          "builtin sndnull close");

    desc.name = "testpcm";
    desc.driver = "test-alsa";
    desc.ops = &fa_ops;
    desc.ctx = &fake;
    CHECK(linuxk_alsa_register(NULL) < 0, "alsa NULL desc");
    desc.ops = NULL;
    CHECK(linuxk_alsa_register(&desc) < 0, "alsa missing ops");
    desc.ops = &fa_ops;
    CHECK(linuxk_alsa_register(&desc) > 0, "register alsa pcm");
    CHECK(linuxk_alsa_register(&desc) < 0, "duplicate alsa rejected");
    CHECK(linuxk_alsa_info("testpcm", &info) == 1 &&
          strcmp(info.name, "testpcm") == 0 &&
          strcmp(info.driver, "test-alsa") == 0 &&
          info.opened == 0 && info.running == 0,
          "alsa info after register");
    CHECK(linuxk_alsa_open("testpcm", 2) == 0 && fake.opens == 1,
          "alsa open callback");
    CHECK(linuxk_alsa_open("testpcm", 2) < 0, "double alsa open rejected");
    CHECK(linuxk_alsa_set_params("testpcm", &params) == 0 &&
          fake.params == 1, "alsa set_params callback");
    params.rate = 4000;
    CHECK(linuxk_alsa_set_params("testpcm", &params) < 0,
          "alsa low rate rejected");
    params.rate = 48000;
    params.channels = 9;
    CHECK(linuxk_alsa_set_params("testpcm", &params) < 0,
          "alsa too many channels rejected");
    params.channels = 2;
    params.format = 1;
    CHECK(linuxk_alsa_set_params("testpcm", &params) < 0,
          "alsa wrong format rejected");
    params.format = LINUXK_ALSA_FMT_S16_LE;
    params.period_bytes = 0;
    CHECK(linuxk_alsa_set_params("testpcm", &params) < 0,
          "alsa zero period rejected");
    params.period_bytes = 1024;
    params.buffer_bytes = 512;
    CHECK(linuxk_alsa_set_params("testpcm", &params) < 0,
          "alsa buffer smaller than period rejected");
    params.buffer_bytes = 4096;
    fake.fail_params = 1;
    CHECK(linuxk_alsa_set_params("testpcm", &params) < 0,
          "alsa set_params callback error");
    fake.fail_params = 0;
    CHECK(linuxk_alsa_write("testpcm", "abc", 3) == 3 &&
          fake.writes == 1 && fake.last_len == 3, "alsa write callback");
    CHECK(linuxk_alsa_read("testpcm", buf, 4) == 4 &&
          fake.reads == 1 && fake.last_len == 4 &&
          buf[0] == 0x7E, "alsa read callback");
    CHECK(linuxk_alsa_trigger("testpcm", 1) == 0 &&
          fake.triggers == 1 && fake.last_start == 1,
          "alsa trigger start");
    CHECK(linuxk_alsa_info("testpcm", &info) == 1 &&
          info.opened == 1 && info.running == 1 &&
          info.params.rate == 48000 && info.params.channels == 2,
          "alsa info running");
    CHECK(linuxk_alsa_trigger("testpcm", 0) == 0 &&
          fake.last_start == 0, "alsa trigger stop");
    CHECK(linuxk_alsa_unregister("testpcm") < 0,
          "unregister opened alsa refused");
    CHECK(linuxk_alsa_close("testpcm") == 0 && fake.closes == 1,
          "alsa close callback");
    CHECK(linuxk_alsa_close("testpcm") < 0, "double alsa close rejected");
    CHECK(linuxk_alsa_info("testpcm", &info) == 1 &&
          info.opened == 0 && info.running == 0,
          "alsa info after close");
    CHECK(linuxk_alsa_unregister("testpcm") == 0,
          "unregister alsa pcm");
    CHECK(linuxk_alsa_info("testpcm", &info) == 0,
          "alsa info after unregister");
    CHECK(linuxk_alsa_unregister("testpcm") < 0,
          "double alsa unregister rejected");
}

/* --- Network mock ------------------------------------------------------- */

typedef struct fake_net {
    int opens;
    int stops;
    int xmits;
    int polls;
    uint32_t last_tx_len;
    uint8_t last_tx[32];
    uint8_t rx[32];
    uint32_t rx_len;
    int fail_xmit;
} fake_net_t;

static int fn_open(void *ctx)
{
    fake_net_t *f = (fake_net_t *)ctx;

    if (!f)
        return -1;
    f->opens++;
    return 0;
}

static void fn_stop(void *ctx)
{
    fake_net_t *f = (fake_net_t *)ctx;

    if (f)
        f->stops++;
}

static int fn_xmit(void *ctx, const void *data, uint32_t len)
{
    fake_net_t *f = (fake_net_t *)ctx;
    const uint8_t *p = (const uint8_t *)data;

    if (!f || (!p && len))
        return -1;
    f->xmits++;
    f->last_tx_len = len;
    if (len > sizeof(f->last_tx))
        len = sizeof(f->last_tx);
    memcpy(f->last_tx, p, len);
    return f->fail_xmit ? -1 : 0;
}

static int fn_poll(void *ctx, void *buf, uint32_t capacity)
{
    fake_net_t *f = (fake_net_t *)ctx;
    uint8_t *p = (uint8_t *)buf;

    if (!f)
        return -1;
    f->polls++;
    if (f->rx_len == 0)
        return 0;
    if (!p || capacity < f->rx_len)
        return -1;
    memcpy(p, f->rx, f->rx_len);
    {
        uint32_t n = f->rx_len;
        f->rx_len = 0;
        return (int)n;
    }
}

static const linuxk_netdev_ops_t fn_ops = {
    fn_open, fn_stop, fn_xmit, fn_poll
};

static void check_netdev_external(void)
{
    const uint8_t mac[6] = { 0x02, 0x52, 0x54, 0x00, 0x12, 0x34 };
    const uint8_t tx[4] = { 'p', 'i', 'n', 'g' };
    const uint8_t rx[4] = { 'p', 'o', 'n', 'g' };
    linuxk_netdev_info_t info;
    linuxk_netdev_stats_t stats;
    uint8_t buf[8];
    int slot;

    CHECK(linuxk_netdev_external_register("eth1", mac, 1500, 0) < 0,
          "external netdev rejects invalid owner");
    slot = linuxk_netdev_external_register("eth1", mac, 1500, 12345);
    CHECK(slot >= 0, "external netdev register");
    CHECK(linuxk_netdev_info("eth1", &info) == 1 &&
          strcmp(info.name, "eth1") == 0 && info.up == 1 &&
          info.mtu == 1500 && info.mac[0] == 0x02 &&
          info.mac[5] == 0x34, "external netdev auto-open info");
    CHECK(linuxk_netdev_send("eth1", tx, sizeof(tx)) == 0,
          "external netdev send queues tx");
    CHECK(linuxk_netdev_external_tx_pop(slot, 999, buf, sizeof(buf)) < 0,
          "external netdev tx_pop rejects foreign owner");
    memset(buf, 0, sizeof(buf));
    CHECK(linuxk_netdev_external_tx_pop(slot, 12345, buf, sizeof(buf)) == 4 &&
          memcmp(buf, tx, 4) == 0, "external netdev tx_pop returns packet");
    CHECK(linuxk_netdev_external_tx_pop(slot, 12345, buf, sizeof(buf)) == 0,
          "external netdev tx queue empty");
    CHECK(linuxk_netdev_external_rx_push(slot, 12345, rx, sizeof(rx)) == 0,
          "external netdev rx_push");
    memset(buf, 0, sizeof(buf));
    CHECK(linuxk_netdev_receive("eth1", buf, sizeof(buf)) == 4 &&
          memcmp(buf, rx, 4) == 0, "external netdev rx into netdev");
    CHECK(linuxk_netdev_stats("eth1", &stats) == 1 &&
          stats.tx_packets == 1 && stats.rx_packets == 1,
          "external netdev stats");
    linuxk_netdev_external_cleanup_pid(12345);
    CHECK(linuxk_netdev_info("eth1", &info) == 0,
          "external netdev cleanup on process exit");
    slot = linuxk_netdev_external_register("eth1", mac, 1500, 12345);
    CHECK(slot >= 0, "external netdev register after cleanup");
    CHECK(linuxk_netdev_external_unregister(slot, 12345) == 0,
          "external netdev can be removed");
    CHECK(linuxk_netdev_info("eth1", &info) == 0,
          "external netdev removed after unregister");
}

static void check_netdev(void)
{
    fake_net_t fake;
    linuxk_netdev_desc_t desc;
    linuxk_netdev_info_t info;
    linuxk_netdev_stats_t stats;
    const uint8_t mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    const uint8_t test_rx[5] = { 'w', 'o', 'r', 'l', 'd' };
    uint8_t buf[8];

    memset(&fake, 0, sizeof(fake));
    memcpy(fake.rx, test_rx, sizeof(test_rx));
    fake.rx_len = sizeof(test_rx);
    desc.name = "eth0";
    desc.mac = mac;
    desc.mtu = 1500;
    desc.ops = &fn_ops;
    desc.ctx = &fake;
    CHECK(linuxk_netdev_register(NULL) < 0, "netdev NULL desc");
    desc.mac = NULL;
    CHECK(linuxk_netdev_register(&desc) < 0, "netdev missing mac");
    desc.mac = mac;
    desc.mtu = 10;
    CHECK(linuxk_netdev_register(&desc) < 0, "netdev small mtu rejected");
    desc.mtu = 1500;
    desc.ops = NULL;
    CHECK(linuxk_netdev_register(&desc) < 0, "netdev missing ops");
    desc.ops = &fn_ops;
    CHECK(linuxk_netdev_register(&desc) > 0, "register netdev");
    CHECK(linuxk_netdev_register(&desc) < 0, "duplicate netdev rejected");
    CHECK(linuxk_netdev_info("eth0", &info) == 1 &&
          strcmp(info.name, "eth0") == 0 &&
          info.mac[0] == 0x02 && info.mac[5] == 0x55 &&
          info.mtu == 1500 && info.up == 0, "netdev info after register");
    CHECK(linuxk_netdev_send("eth0", "hi", 2) < 0,
          "netdev send down rejected");
    CHECK(linuxk_netdev_open("eth0") == 0 && fake.opens == 1,
          "netdev open callback");
    CHECK(linuxk_netdev_open("eth0") < 0, "double netdev open rejected");
    CHECK(linuxk_netdev_unregister("eth0") < 0,
          "unregister up netdev refused");
    CHECK(linuxk_netdev_send("eth0", "hello", 5) == 0 &&
          fake.xmits == 1 && fake.last_tx_len == 5 &&
          fake.last_tx[0] == 'h' && fake.last_tx[4] == 'o',
          "netdev start_xmit callback");
    CHECK(linuxk_netdev_send("eth0", NULL, 1) < 0,
          "netdev send NULL rejected");
    CHECK(linuxk_netdev_stats("eth0", &stats) == 1 &&
          stats.tx_packets == 1 && stats.tx_bytes == 5 &&
          stats.tx_errors == 0, "netdev tx stats");
    memset(buf, 0, sizeof(buf));
    CHECK(linuxk_netdev_receive("eth0", buf, sizeof(buf)) == 5 &&
          memcmp(buf, test_rx, 5) == 0 && fake.polls == 1,
          "netdev poll_rx callback");
    CHECK(linuxk_netdev_receive("eth0", buf, sizeof(buf)) == 0,
          "netdev empty receive");
    fake.rx_len = 4;
    fake.rx[0] = 'x';
    CHECK(linuxk_netdev_receive("eth0", buf, 2) < 0,
          "netdev small rx buffer rejected");
    CHECK(linuxk_netdev_stats("eth0", &stats) == 1 &&
          stats.rx_packets == 1 && stats.rx_bytes == 5 &&
          stats.rx_errors == 1, "netdev rx stats");
    fake.rx_len = 0;
    fake.fail_xmit = 1;
    CHECK(linuxk_netdev_send("eth0", "x", 1) < 0,
          "netdev xmit callback error");
    fake.fail_xmit = 0;
    CHECK(linuxk_netdev_stats("eth0", &stats) == 1 &&
          stats.tx_errors == 1, "netdev tx error stats");
    CHECK(linuxk_netdev_stop("eth0") == 0 && fake.stops == 1,
          "netdev stop callback");
    CHECK(linuxk_netdev_stop("eth0") < 0, "double netdev stop rejected");
    CHECK(linuxk_netdev_unregister("eth0") == 0,
          "unregister netdev");
    CHECK(linuxk_netdev_info("eth0", &info) == 0,
          "netdev info after unregister");

    CHECK(linuxk_netdev_info("lo", &info) == 1 &&
          strcmp(info.name, "lo") == 0 &&
          info.mac[0] == 0x02 && info.mtu == 1500,
          "builtin loopback info");
    CHECK(linuxk_netdev_open("lo") == 0, "builtin loopback open");
    CHECK(linuxk_netdev_send("lo", "ping", 4) == 0,
          "builtin loopback send");
    memset(buf, 0, sizeof(buf));
    CHECK(linuxk_netdev_receive("lo", buf, sizeof(buf)) == 4 &&
          memcmp(buf, "ping", 4) == 0, "builtin loopback receive");
    CHECK(linuxk_netdev_receive("lo", buf, sizeof(buf)) == 0,
          "builtin loopback empty");
    CHECK(linuxk_netdev_stats("lo", &stats) == 1 &&
          stats.tx_packets >= 1 && stats.rx_packets >= 1,
          "builtin loopback stats");
    CHECK(linuxk_netdev_stop("lo") == 0, "builtin loopback stop");
}

int main(void)
{
    lcompat_types_init();
    CHECK(lcompat_types_ready() == 1, "lcompat_types_ready");
    check_input();
    check_drm();
    check_drm_ext();
    check_alsa();
    check_netdev_external();
    check_netdev();

    if (failures) {
        fprintf(stderr, "FAIL: lcompat types host test (%u failures)\n",
                failures);
        return 1;
    }
    printf("PASS: Linux driver types input, DRM/KMS, ALSA and netdev "
           "(%u checks)\n", checks);
    return 0;
}
