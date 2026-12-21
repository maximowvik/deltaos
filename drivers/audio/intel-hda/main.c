#include "driver_entry.h"
#include "libdelta.h"
#include "drivers/audio/startup_sound.h"

#define HDA_CLASS_CODE ((0x04u << 16) | (0x03u << 8) | 0x00u)
#define HDA_MAX_CONTROLLERS 8u
#define HDA_MAX_WIDGETS 256u
#define HDA_MAX_PATH 8u
#define HDA_MAX_CONNS 16u
#define HDA_DMA_PAGES 48u
#define HDA_BDL_ENTRIES 47u
#define HDA_PAGE_BYTES 4096u

#define HDA_REG_GCAP        0x00u
#define HDA_REG_GCTL        0x08u
#define HDA_REG_STATESTS    0x0Eu
#define HDA_REG_CORBLBASE   0x40u
#define HDA_REG_CORBUBASE   0x44u
#define HDA_REG_CORBWP      0x48u
#define HDA_REG_CORBRP      0x4Au
#define HDA_REG_CORBCTL     0x4Cu
#define HDA_REG_CORBSIZE    0x4Eu
#define HDA_REG_RIRBLBASE   0x50u
#define HDA_REG_RIRBUBASE   0x54u
#define HDA_REG_RIRBWP      0x58u
#define HDA_REG_RINTCNT     0x5Au
#define HDA_REG_RIRBCTL     0x5Cu
#define HDA_REG_RIRBSIZE    0x5Eu

#define HDA_SD_CTL          0x00u
#define HDA_SD_STS          0x03u
#define HDA_SD_LPIB         0x04u
#define HDA_SD_CBL          0x08u
#define HDA_SD_LVI          0x0Cu
#define HDA_SD_FORMAT       0x12u
#define HDA_SD_BDLPL        0x18u
#define HDA_SD_BDLPU        0x1Cu

#define HDA_GCTL_RESET      0x00000001u
#define HDA_CORBRP_RST      0x8000u
#define HDA_RIRBWP_RST      0x8000u
#define HDA_CORBCTL_RUN     0x02u
#define HDA_RIRBCTL_DMA     0x02u
#define HDA_SD_CTL_RESET    0x01u
#define HDA_SD_CTL_RUN      0x02u
#define HDA_SD_TAG_SHIFT    20u

#define HDA_VERB_PARAMETERS 0x0F00u
#define HDA_VERB_GET_CONN_LIST 0x0F02u
#define HDA_VERB_GET_CONFIG_DEFAULT 0x0F1Cu
#define HDA_VERB_SET_STREAM_FORMAT 0x0200u
#define HDA_VERB_SET_AMP_GAIN_MUTE 0x0300u
#define HDA_VERB_SET_CONNECT_SEL 0x0701u
#define HDA_VERB_SET_POWER_STATE 0x0705u
#define HDA_VERB_SET_CHANNEL_STREAMID 0x0706u
#define HDA_VERB_SET_PIN_WIDGET_CONTROL 0x0707u
#define HDA_VERB_SET_EAPD_BTLENABLE 0x070Cu

#define HDA_PAR_VENDOR_ID   0x00u
#define HDA_PAR_NODE_COUNT  0x04u
#define HDA_PAR_FUNCTION_TYPE 0x05u
#define HDA_PAR_AUDIO_WIDGET_CAP 0x09u
#define HDA_PAR_PIN_CAP     0x0Cu
#define HDA_PAR_CONNLIST_LEN 0x0Eu
#define HDA_PAR_AMP_IN_CAP  0x0Du
#define HDA_PAR_AMP_OUT_CAP 0x12u

#define HDA_WCAP_TYPE_SHIFT 20u
#define HDA_WCAP_TYPE_MASK  0xFu
#define HDA_WCAP_DIGITAL    0x00000200u
#define HDA_WCAP_CONN_LIST  0x00000100u
#define HDA_WCAP_POWER      0x00000400u
#define HDA_WCAP_IN_AMP     0x00000002u
#define HDA_WCAP_OUT_AMP    0x00000004u

#define HDA_WID_AUD_OUT     0u
#define HDA_WID_AUD_MIX     2u
#define HDA_WID_AUD_SEL     3u
#define HDA_WID_PIN         4u

#define HDA_PINCAP_HP_DRV   0x00000008u
#define HDA_PINCAP_OUT      0x00000010u
#define HDA_PINCAP_EAPD     0x00010000u
#define HDA_PINCAP_HDMI     0x00000080u

#define HDA_PINCTL_OUT_EN   0x40u
#define HDA_PINCTL_HP_EN    0x80u

#define HDA_AMP_SET_INDEX_SHIFT 8u
#define HDA_AMP_SET_RIGHT   0x1000u
#define HDA_AMP_SET_LEFT    0x2000u
#define HDA_AMP_SET_INPUT   0x4000u
#define HDA_AMP_SET_OUTPUT  0x8000u

#define HDA_STREAM_FORMAT_48K_16_STEREO 0x0911u
#define HDA_STREAM_TAG      1u

struct hda_widget {
    uint32_t wcaps;
    uint32_t pin_caps;
    uint32_t config;
    uint8_t type;
    uint8_t present;
};

struct hda_path {
    uint8_t nodes[HDA_MAX_PATH];
    uint8_t conn[HDA_MAX_PATH];
    unsigned len;
};

static volatile uint8_t *hda_mmio;
static volatile uint32_t *hda_corb;
static volatile uint32_t *hda_rirb;
static uint32_t hda_corb_phys;
static uint32_t hda_rirb_phys;
static unsigned hda_corb_wp;
static unsigned hda_rirb_wp;
static unsigned hda_codec;
static unsigned hda_afg;
static struct hda_widget hda_widgets[HDA_MAX_WIDGETS];
static uint8_t g_startup_buf[AUDIO_STARTUP_MAX_WAV];
static audio_startup_wav_t g_startup;

static void put_le32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static void put_le64(unsigned char *p, uint64_t v)
{
    put_le32(p, (uint32_t)v);
    put_le32(p + 4, (uint32_t)(v >> 32));
}

static void zero_mem(void *ptr, unsigned len)
{
    unsigned char *p = (unsigned char *)ptr;
    while (len--)
        *p++ = 0;
}

static char *append_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *append_uint(char *p, unsigned value)
{
    char tmp[12];
    unsigned n = 0;

    if (value == 0) {
        *p++ = '0';
        return p;
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *append_hex32(char *p, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;

    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static void hda_log_hex(const char *tag, uint32_t value)
{
    char line[128];
    char *p = line;

    p = append_str(p, tag);
    p = append_str(p, "=0x");
    p = append_hex32(p, value);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
}

static uint16_t hda_r16(unsigned off)
{
    volatile uint16_t *p = (volatile uint16_t *)(hda_mmio + off);
    return *p;
}

static uint32_t hda_r32(unsigned off)
{
    volatile uint32_t *p = (volatile uint32_t *)(hda_mmio + off);
    return *p;
}

static void hda_w8(unsigned off, uint8_t value)
{
    hda_mmio[off] = value;
}

static void hda_w16(unsigned off, uint16_t value)
{
    volatile uint16_t *p = (volatile uint16_t *)(hda_mmio + off);
    *p = value;
}

static void hda_w32(unsigned off, uint32_t value)
{
    volatile uint32_t *p = (volatile uint32_t *)(hda_mmio + off);
    *p = value;
}

static int hda_controller_reset(void)
{
    unsigned i;

    hda_w32(HDA_REG_GCTL, 0);
    for (i = 0; i < 200000u; i++) {
        if ((hda_r32(HDA_REG_GCTL) & HDA_GCTL_RESET) == 0)
            break;
    }
    hda_w32(HDA_REG_GCTL, HDA_GCTL_RESET);
    for (i = 0; i < 200000u; i++) {
        if ((hda_r32(HDA_REG_GCTL) & HDA_GCTL_RESET) != 0)
            return 0;
    }
    return -1;
}

static int hda_corb_init(void)
{
    unsigned char *dma;
    uint32_t phys = 0;
    unsigned i;

    dma = delta_drv_dma_alloc(HDA_PAGE_BYTES, &phys);
    if (!dma || !phys)
        return -1;
    hda_corb = (volatile uint32_t *)(void *)dma;
    hda_rirb = (volatile uint32_t *)(void *)(dma + 1024u);
    hda_corb_phys = phys;
    hda_rirb_phys = phys + 1024u;

    hda_w8(HDA_REG_CORBSIZE, 0);
    hda_w8(HDA_REG_RIRBSIZE, 0);
    hda_w32(HDA_REG_CORBLBASE, hda_corb_phys);
    hda_w32(HDA_REG_CORBUBASE, 0);
    hda_w32(HDA_REG_RIRBLBASE, hda_rirb_phys);
    hda_w32(HDA_REG_RIRBUBASE, 0);

    hda_w16(HDA_REG_CORBRP, HDA_CORBRP_RST);
    for (i = 0; i < 100000u; i++) {
        if ((hda_r16(HDA_REG_CORBRP) & HDA_CORBRP_RST) == 0)
            break;
    }
    hda_w16(HDA_REG_CORBWP, 0);
    hda_w16(HDA_REG_RIRBWP, HDA_RIRBWP_RST);
    hda_w16(HDA_REG_RINTCNT, 0xFF);
    hda_w8(HDA_REG_CORBCTL, HDA_CORBCTL_RUN);
    hda_w8(HDA_REG_RIRBCTL, HDA_RIRBCTL_DMA);
    hda_corb_wp = 0;
    hda_rirb_wp = 0;
    delta_sleep(1);
    return 0;
}

static int hda_verb(unsigned codec, unsigned node, unsigned verb,
                    uint16_t payload, uint32_t *resp)
{
    uint32_t cmd;
    unsigned next;
    unsigned i;

    cmd = ((uint32_t)(codec & 0xFu) << 28) |
          ((uint32_t)(node & 0xFFu) << 20) |
          ((uint32_t)(verb & 0xFFFu) << 8) |
          (uint32_t)payload;
    next = (hda_corb_wp + 1u) & 0xFFu;
    hda_corb[next] = cmd;
    hda_corb_wp = next;
    hda_w16(HDA_REG_CORBWP, (uint16_t)next);

    for (i = 0; i < 200000u; i++) {
        uint16_t wp = hda_r16(HDA_REG_RIRBWP);
        unsigned idx = (unsigned)wp & 0xFFu;

        if (idx != (hda_rirb_wp & 0xFFu)) {
            hda_rirb_wp = idx;
            if (resp)
                *resp = hda_rirb[idx * 2u];
            return 0;
        }
        if ((i & 0x3FFFu) == 0x3FFFu)
            delta_sleep(1);
    }
    hda_log_hex("INTEL-HDA: verb timeout cmd", cmd);
    hda_log_hex("INTEL-HDA: corbwp", hda_r16(HDA_REG_CORBWP));
    hda_log_hex("INTEL-HDA: rirbwp", hda_r16(HDA_REG_RIRBWP));
    hda_log_hex("INTEL-HDA: rirb0", hda_rirb[0]);
    hda_log_hex("INTEL-HDA: rirb1", hda_rirb[2]);
    hda_log_hex("INTEL-HDA: rirb2", hda_rirb[4]);
    hda_log_hex("INTEL-HDA: rirb3", hda_rirb[6]);
    return -1;
}

static uint32_t hda_param(unsigned codec, unsigned node, unsigned param)
{
    uint32_t r = 0xFFFFFFFFu;

    if (hda_verb(codec, node, HDA_VERB_PARAMETERS, (uint16_t)param, &r) != 0)
        return 0xFFFFFFFFu;
    return r;
}

static uint32_t hda_get_config(unsigned codec, unsigned node)
{
    uint32_t r = 0;

    if (hda_verb(codec, node, HDA_VERB_GET_CONFIG_DEFAULT, 0, &r) != 0)
        return 0;
    return r;
}

static int hda_get_conns(unsigned codec, unsigned node,
                         uint8_t *out, unsigned max)
{
    uint32_t lenr = hda_param(codec, node, HDA_PAR_CONNLIST_LEN);
    unsigned count, i = 0, pos = 0;
    int long_conn;

    if (lenr == 0xFFFFFFFFu)
        return 0;
    count = lenr & 0x7Fu;
    long_conn = (int)((lenr >> 7) & 1u);
    if (count > 64u)
        count = 64u;
    while (i < count && pos < max) {
        uint32_t r = 0;
        unsigned batch = long_conn ? 2u : 4u;
        unsigned j;

        if (hda_verb(codec, node, HDA_VERB_GET_CONN_LIST,
                     (uint16_t)i, &r) != 0)
            break;
        for (j = 0; j < batch && i + j < count && pos < max; j++) {
            unsigned entry = long_conn ?
                ((r >> (16u * j)) & 0xFFFFu) :
                ((r >> (8u * j)) & 0xFFu);
            unsigned nid = entry & 0xFFu;
            if (nid != 0)
                out[pos++] = (uint8_t)nid;
        }
        i += batch;
    }
    return (int)pos;
}

static int hda_scan_afg(void)
{
    uint32_t r = hda_param(hda_codec, 0, HDA_PAR_NODE_COUNT);
    unsigned start, count, i;

    if (r == 0xFFFFFFFFu) {
        delta_serial_print("INTEL-HDA: root node-count verb failed\n");
        return -1;
    }
    start = (r >> 16) & 0xFFu;
    count = r & 0xFFu;
    if (count == 0) {
        hda_log_hex("INTEL-HDA: AFG node-count bad", r);
        return -1;
    }
    if (start + count > HDA_MAX_WIDGETS)
        count = HDA_MAX_WIDGETS - start;
    for (i = 0; i < count; i++) {
        unsigned nid = start + i;
        uint32_t ft = hda_param(hda_codec, nid, HDA_PAR_FUNCTION_TYPE);
        if (ft != 0xFFFFFFFFu && (ft & 0xFFu) == 1u) {
            hda_afg = nid;
            return 0;
        }
    }
    delta_serial_print("INTEL-HDA: AFG not found\n");
    return -1;
}

static int hda_scan_widgets(void)
{
    uint32_t r = hda_param(hda_codec, hda_afg, HDA_PAR_NODE_COUNT);
    unsigned start, count, i;

    if (r == 0xFFFFFFFFu) {
        delta_serial_print("INTEL-HDA: root node-count verb failed\n");
        return -1;
    }
    start = (r >> 16) & 0xFFu;
    count = r & 0xFFu;
    if (count == 0) {
        hda_log_hex("INTEL-HDA: AFG node-count bad", r);
        return -1;
    }
    if (start + count > HDA_MAX_WIDGETS)
        count = HDA_MAX_WIDGETS - start;
    zero_mem(hda_widgets, sizeof(hda_widgets));
    for (i = 0; i < count; i++) {
        unsigned nid = start + i;
        uint32_t wcaps = hda_param(hda_codec, nid, HDA_PAR_AUDIO_WIDGET_CAP);
        struct hda_widget *w = &hda_widgets[nid];

        if (wcaps == 0xFFFFFFFFu)
            continue;
        w->present = 1;
        w->wcaps = wcaps;
        w->type = (uint8_t)((wcaps >> HDA_WCAP_TYPE_SHIFT) &
                            HDA_WCAP_TYPE_MASK);
        if (w->type == HDA_WID_PIN) {
            w->pin_caps = hda_param(hda_codec, nid, HDA_PAR_PIN_CAP);
            w->config = hda_get_config(hda_codec, nid);
        }
    }
    return 0;
}

static int hda_find_source(unsigned node, unsigned depth, unsigned char *vis,
                           struct hda_path *out)
{
    struct hda_widget *w;
    uint8_t conns[HDA_MAX_CONNS];
    int n, i;

    if (node == 0 || node >= HDA_MAX_WIDGETS || depth >= HDA_MAX_PATH ||
        vis[node])
        return 0;
    w = &hda_widgets[node];
    if (!w->present)
        return 0;
    if (w->type != HDA_WID_AUD_OUT && w->type != HDA_WID_AUD_MIX &&
        w->type != HDA_WID_AUD_SEL && w->type != HDA_WID_PIN)
        return 0;
    if (depth > 0 && w->type == HDA_WID_PIN)
        return 0;
    if (w->wcaps & HDA_WCAP_DIGITAL)
        return 0;
    vis[node] = 1;
    if (w->type == HDA_WID_AUD_OUT) {
        out->nodes[0] = (uint8_t)node;
        out->conn[0] = 0;
        out->len = 1;
        vis[node] = 0;
        return 1;
    }
    if ((w->wcaps & HDA_WCAP_CONN_LIST) == 0) {
        vis[node] = 0;
        return 0;
    }
    n = hda_get_conns(hda_codec, node, conns, HDA_MAX_CONNS);
    for (i = 0; i < n; i++) {
        struct hda_path sub;
        unsigned child = conns[i];

        if (child == 0 || vis[child])
            continue;
        zero_mem(&sub, sizeof(sub));
        if (hda_find_source(child, depth + 1u, vis, &sub)) {
            if (sub.len < HDA_MAX_PATH - 1u) {
                out->len = sub.len;
                {
                    unsigned j;
                    for (j = 0; j < sub.len; j++) {
                        out->nodes[j] = sub.nodes[j];
                        out->conn[j] = sub.conn[j];
                    }
                }
                out->nodes[out->len] = (uint8_t)node;
                out->conn[out->len] = (uint8_t)i;
                out->len++;
                vis[node] = 0;
                return 1;
            }
        }
    }
    vis[node] = 0;
    return 0;
}

static int hda_pin_score(unsigned nid)
{
    struct hda_widget *w = &hda_widgets[nid];
    unsigned dev;

    if (!w->present || w->type != HDA_WID_PIN)
        return -1;
    if ((w->wcaps & HDA_WCAP_DIGITAL) != 0 ||
        (w->pin_caps & HDA_PINCAP_OUT) == 0 ||
        (w->pin_caps & HDA_PINCAP_HDMI) != 0)
        return -1;
    dev = (w->config >> 20) & 0xFu;
    if (dev == 0xFu)
        return -1;
    if (dev == 1u)
        return 4;
    if (dev == 0u)
        return 3;
    if (dev == 2u)
        return 2;
    return 1;
}

static int hda_choose_path(struct hda_path *path)
{
    int score;
    unsigned nid;

    for (score = 4; score >= 1; score--) {
        for (nid = 1; nid < HDA_MAX_WIDGETS; nid++) {
            unsigned char vis[HDA_MAX_WIDGETS];
            struct hda_path p;

            if (hda_pin_score(nid) != score)
                continue;
            zero_mem(vis, sizeof(vis));
            zero_mem(&p, sizeof(p));
            if (hda_find_source(nid, 0, vis, &p)) {
                *path = p;
                return 0;
            }
        }
    }
    return -1;
}

static void hda_amp_unmute(unsigned node, int output, unsigned index)
{
    uint32_t caps = hda_param(hda_codec, node,
                              output ? HDA_PAR_AMP_OUT_CAP :
                                       HDA_PAR_AMP_IN_CAP);
    unsigned gain = (caps == 0xFFFFFFFFu) ? 0u :
                    ((caps >> 8) & 0x7Fu);
    uint16_t payload;

    if (gain == 0)
        gain = 0x4Au;
    payload = (uint16_t)((output ? HDA_AMP_SET_OUTPUT : HDA_AMP_SET_INPUT) |
                         HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT |
                         ((index & 0xFu) << HDA_AMP_SET_INDEX_SHIFT) |
                         (gain & 0x7Fu));
    (void)hda_verb(hda_codec, node, HDA_VERB_SET_AMP_GAIN_MUTE, payload, 0);
}

static void hda_power_d0(unsigned node)
{
    (void)hda_verb(hda_codec, node, HDA_VERB_SET_POWER_STATE, 0, 0);
}

static void hda_config_codec(const struct hda_path *path)
{
    unsigned i;

    hda_power_d0(hda_afg);
    for (i = 0; i < path->len; i++) {
        unsigned node = path->nodes[i];
        struct hda_widget *w = &hda_widgets[node];

        if (w->wcaps & HDA_WCAP_POWER)
            hda_power_d0(node);
    }
    delta_sleep(1);

    for (i = 0; i < path->len; i++) {
        unsigned node = path->nodes[i];
        struct hda_widget *w = &hda_widgets[node];

        if ((w->type == HDA_WID_AUD_SEL || w->type == HDA_WID_PIN) &&
            path->conn[i] != 0) {
            (void)hda_verb(hda_codec, node, HDA_VERB_SET_CONNECT_SEL,
                           path->conn[i], 0);
        }
        if (w->type == HDA_WID_PIN &&
            (w->pin_caps & HDA_PINCAP_EAPD) != 0) {
            (void)hda_verb(hda_codec, node, HDA_VERB_SET_EAPD_BTLENABLE,
                           0x02, 0);
        }
        if (w->wcaps & HDA_WCAP_OUT_AMP)
            hda_amp_unmute(node, 1, 0);
        if ((w->wcaps & HDA_WCAP_IN_AMP) &&
            (w->type == HDA_WID_AUD_MIX || w->type == HDA_WID_AUD_SEL))
            hda_amp_unmute(node, 0, path->conn[i]);
    }

    {
        unsigned pin = path->nodes[path->len - 1u];
        struct hda_widget *pw = &hda_widgets[pin];
        unsigned dev = (pw->config >> 20) & 0xFu;
        uint16_t ctl = HDA_PINCTL_OUT_EN;

        if ((pw->pin_caps & HDA_PINCAP_HP_DRV) != 0 && dev == 2u)
            ctl |= HDA_PINCTL_HP_EN;
        (void)hda_verb(hda_codec, pin, HDA_VERB_SET_PIN_WIDGET_CONTROL,
                       ctl, 0);
    }

    {
        unsigned dac = path->nodes[0];
        (void)hda_verb(hda_codec, dac, HDA_VERB_SET_CHANNEL_STREAMID,
                       (uint16_t)(HDA_STREAM_TAG << 4), 0);
        (void)hda_verb(hda_codec, dac, HDA_VERB_SET_STREAM_FORMAT,
                       HDA_STREAM_FORMAT_48K_16_STEREO, 0);
    }
}

static int hda_setup_stream(unsigned *pos_out)
{
    unsigned char *dma;
    uint32_t dma_phys = 0;
    uint32_t pcm_phys, total, tag_ctl;
    unsigned gcap, iss, sd;
    unsigned entries = HDA_BDL_ENTRIES;
    unsigned i, frames;
    int16_t *pcm;

    dma = delta_drv_dma_alloc(HDA_DMA_PAGES * HDA_PAGE_BYTES, &dma_phys);
    if (!dma || !dma_phys)
        return -1;
    zero_mem(dma, HDA_DMA_PAGES * HDA_PAGE_BYTES);
    total = entries * HDA_PAGE_BYTES;
    pcm_phys = dma_phys + HDA_PAGE_BYTES;

    for (i = 0; i < entries; i++) {
        unsigned char *e = dma + i * 16u;
        put_le64(e, (uint64_t)pcm_phys + (uint64_t)i * HDA_PAGE_BYTES);
        put_le32(e + 8, HDA_PAGE_BYTES);
        put_le32(e + 12, (i + 1u == entries) ? 1u : 0u);
    }
    pcm = (int16_t *)(void *)(dma + HDA_PAGE_BYTES);
    frames = entries * (HDA_PAGE_BYTES / 4u);

    gcap = hda_r16(HDA_REG_GCAP);
    iss = (gcap >> 8) & 0xFu;
    sd = 0x80u + iss * 0x20u;
    if (sd + 0x20u > 0x200u)
        return -1;
    tag_ctl = (HDA_STREAM_TAG << HDA_SD_TAG_SHIFT) | HDA_SD_CTL_RUN;

    {
        int have_sound = audio_startup_load(&g_startup, g_startup_buf,
                                            sizeof(g_startup_buf));
        audio_startup_log("intel-hda", have_sound);
        if (have_sound) {
            unsigned audio_total = audio_startup_total_frames(&g_startup,
                                                              48000u);
            unsigned start = 0, last_pos = 0;
            while (start < audio_total) {
                unsigned chunk = audio_total - start;
                unsigned j;
                if (chunk > frames)
                    chunk = frames;
                audio_startup_render(&g_startup, start, chunk, 48000u, pcm);
                for (j = chunk; j < frames; j++) {
                    pcm[j * 2u] = 0;
                    pcm[j * 2u + 1u] = 0;
                }
                hda_w32(sd + HDA_SD_CTL, HDA_SD_CTL_RESET);
                for (i = 0; i < 100000u; i++) {
                    if ((hda_r32(sd + HDA_SD_CTL) & HDA_SD_CTL_RESET) == 0)
                        break;
                }
                hda_w32(sd + HDA_SD_CBL, total);
                hda_w16(sd + HDA_SD_LVI, (uint16_t)(entries - 1u));
                hda_w16(sd + HDA_SD_FORMAT, HDA_STREAM_FORMAT_48K_16_STEREO);
                hda_w32(sd + HDA_SD_BDLPL, dma_phys);
                hda_w32(sd + HDA_SD_BDLPU, 0);
                hda_w32(sd + HDA_SD_CTL, tag_ctl);
                delta_sleep((chunk * 1000u) / 48000u + 10u);
                if ((hda_r32(sd + HDA_SD_CTL) & HDA_SD_CTL_RUN) == 0)
                    return -1;
                last_pos = hda_r32(sd + HDA_SD_LPIB);
                hda_w32(sd + HDA_SD_CTL, 0);
                start += chunk;
            }
            *pos_out = last_pos;
            return 0;
        }

        /* Нет системного звука — стандартный beep-тон. */
        for (i = 0; i < frames; i++) {
            int16_t sample = (((i / 54u) & 1u) != 0) ? 10000 : -10000;
            pcm[i * 2u] = sample;
            pcm[i * 2u + 1u] = sample;
        }
        hda_w32(sd + HDA_SD_CTL, HDA_SD_CTL_RESET);
        for (i = 0; i < 100000u; i++) {
            if ((hda_r32(sd + HDA_SD_CTL) & HDA_SD_CTL_RESET) == 0)
                break;
        }
        hda_w32(sd + HDA_SD_CBL, total);
        hda_w16(sd + HDA_SD_LVI, (uint16_t)(entries - 1u));
        hda_w16(sd + HDA_SD_FORMAT, HDA_STREAM_FORMAT_48K_16_STEREO);
        hda_w32(sd + HDA_SD_BDLPL, dma_phys);
        hda_w32(sd + HDA_SD_BDLPU, 0);
        hda_w32(sd + HDA_SD_CTL, tag_ctl);
        delta_sleep(20);
        if ((hda_r32(sd + HDA_SD_CTL) & HDA_SD_CTL_RUN) == 0)
            return -1;
        *pos_out = hda_r32(sd + HDA_SD_LPIB);
        return 0;
    }
}

static int hda_try_controller(unsigned pci, unsigned *codec_out,
                              uint32_t *vendor_out, struct hda_path *path_out,
                              unsigned *pos_out, char *err, unsigned err_cap)
{
    uint32_t bar0, command;
    uint64_t phys;
    void *mmio;
    uint16_t states;
    unsigned i, codec = 0;
    uint32_t vendor;
    struct hda_path path;

    (void)err;
    (void)err_cap;
    bar0 = delta_drv_pci_read(pci, 0x10);
    command = delta_drv_pci_read(pci, 0x04);
    (void)delta_drv_pci_write(pci, 0x04, (command & 0xFFFFu) | 0x0007u);
    if ((bar0 & 1u) != 0) {
        hda_log_hex("INTEL-HDA: bad BAR0", bar0);
        return -1;
    }
    phys = (uint64_t)(bar0 & ~0xFu);
    if ((bar0 & 0x6u) == 0x4u)
        phys |= (uint64_t)delta_drv_pci_read(pci, 0x14) << 32;
    if (phys == 0 || (phys & 0xFFFu) != 0) {
        hda_log_hex("INTEL-HDA: bad BAR0 phys", bar0);
        return -1;
    }
    mmio = delta_drv_mmio_map(phys, 0x4000u);
    if (!mmio) {
        delta_serial_print("INTEL-HDA: MMIO map failed\n");
        return -1;
    }
    hda_mmio = (volatile uint8_t *)mmio;

    if (hda_controller_reset() != 0) {
        delta_serial_print("INTEL-HDA: controller reset failed\n");
        return -1;
    }
    states = 0;
    for (i = 0; i < 50u; i++) {
        states = hda_r16(HDA_REG_STATESTS);
        if (states != 0)
            break;
        delta_sleep(1);
    }
    if (states == 0) {
        delta_serial_print("INTEL-HDA: no codec states\n");
        return -1;
    }
    hda_w16(HDA_REG_STATESTS, states);
    for (i = 0; i < 16u; i++) {
        if (states & (uint16_t)(1u << i)) {
            codec = i;
            break;
        }
    }
    if (hda_corb_init() != 0) {
        delta_serial_print("INTEL-HDA: CORB init failed\n");
        return -1;
    }
    hda_codec = codec;
    vendor = hda_param(codec, 0, HDA_PAR_VENDOR_ID);
    if (vendor == 0xFFFFFFFFu) {
        delta_serial_print("INTEL-HDA: vendor verb failed\n");
        return -1;
    }
    if (hda_scan_afg() != 0)
        return -1;
    if (hda_scan_widgets() != 0)
        return -1;
    if (hda_choose_path(&path) != 0) {
        delta_serial_print("INTEL-HDA: no playback path\n");
        return -1;
    }
    hda_config_codec(&path);
    if (hda_setup_stream(pos_out) != 0) {
        delta_serial_print("INTEL-HDA: stream setup failed\n");
        return -1;
    }

    *codec_out = codec;
    *vendor_out = vendor;
    *path_out = path;
    return 0;
}

static int intel_hda_init(unsigned arg)
{
    unsigned idx;
    int found = 0;

    (void)arg;
    for (idx = 0; idx < HDA_MAX_CONTROLLERS; idx++) {
        int pci = delta_drv_pci_find_class(HDA_CLASS_CODE, idx);
        unsigned codec = 0, pos = 0;
        uint32_t vendor = 0;
        struct hda_path path;
        char line[224];
        char *p;

        if (pci < 0)
            break;
        found = 1;
        zero_mem(&path, sizeof(path));
        if (hda_try_controller((unsigned)pci, &codec, &vendor, &path,
                               &pos, 0, 0) != 0) {
            delta_serial_print("INTEL-HDA: controller probe failed\n");
            continue;
        }
        p = line;
        p = append_str(p, "INTEL-HDA ready codec=");
        p = append_uint(p, codec);
        p = append_str(p, " vendor=0x");
        p = append_hex32(p, vendor);
        p = append_str(p, " dac=");
        p = append_uint(p, path.nodes[0]);
        p = append_str(p, " pin=");
        p = append_uint(p, path.nodes[path.len - 1u]);
        p = append_str(p, " path=");
        p = append_uint(p, path.len);
        p = append_str(p, " fmt=0x");
        p = append_hex32(p, HDA_STREAM_FORMAT_48K_16_STEREO);
        p = append_str(p, " pos=");
        p = append_uint(p, pos);
        p = append_str(p, "\n");
        *p = '\0';
        delta_serial_print(line);
        return 0;
    }
    if (!found)
        delta_serial_print("INTEL-HDA: device not present\n");
    else
        delta_serial_print("INTEL-HDA: codec-init-failed\n");
    return 0;
}

DELTA_DRIVER_REGISTER("intel-hda", "1.0.0", "alsa", intel_hda_init, 0);
