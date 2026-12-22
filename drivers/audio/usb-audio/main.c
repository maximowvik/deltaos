#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/syscall.h"
#include "drivers/audio/startup_sound.h"

static struct sys_usb_dev_info g_dev;
static uint8_t *g_dma;
static uint32_t g_phys;
static int g_ready;
static int g_stream;
static uint32_t g_next_tick;
static unsigned g_packets;
static uint8_t g_startup_buf[AUDIO_STARTUP_MAX_WAV];
static audio_startup_wav_t g_startup;
static int g_startup_loaded;
static uint32_t g_startup_frame;
static uint32_t g_stream_sent;
static uint32_t g_stream_total;

static void zero_bytes(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--) *b++ = 0;
}

static int ctrl_out(const uint8_t setup[8], unsigned data_len)
{
    struct sys_usb_xfer x;
    zero_bytes(&x, sizeof(x));
    x.addr = g_dev.addr;
    x.ep = 0;
    x.type = SYS_USB_XFER_CONTROL;
    x.maxp = g_dev.maxp0 ? g_dev.maxp0 : 8u;
    x.low_speed = g_dev.low_speed;
    for (unsigned i = 0; i < 8; i++)
        x.setup[i] = setup[i];
    x.data_phys = g_phys;
    x.data_len = data_len;
    x.data_in = 0;
    x.reserved = g_dev.reserved[0];
    x.timeout_ms = 1000;
    return delta_drv_usb_xfer(&x);
}

static int audio_init(unsigned arg)
{
    int count = delta_drv_usb_dev_count();
    int found = 0;
    (void)arg;

    zero_bytes(&g_dev, sizeof(g_dev));
    g_ready = 0; g_stream = 0; g_packets = 0;
    for (int i = 0; i < count; i++) {
        struct sys_usb_dev_info d;
        if (!delta_drv_usb_dev_info((unsigned)i, &d))
            continue;
        if (d.kind != SYS_USB_KIND_AUDIO && d.interface_class != 1u)
            continue;
        if (!found || (d.ep_iso_out && !g_dev.ep_iso_out)) {
            g_dev = d;
            found = 1;
        }
    }
    if (!found) {
        delta_serial_print("USB-AUDIO: device not present\n");
        return 0;
    }
    g_dma = (uint8_t *)delta_drv_dma_alloc(4096u, &g_phys);
    if (!g_dma) {
        delta_serial_print("USB-AUDIO: dma alloc failed\n");
        return 0;
    }
    zero_bytes(g_dma, 4096u);
    g_ready = 1;
    if (g_dev.ep_iso_out) {
        uint8_t setup[8] = { 0x01, 0x0B, 0x01, 0x00,
                             (uint8_t)g_dev.interface_num, 0, 0, 0 };
        (void)ctrl_out(setup, 0);
        g_dma[0] = 0x80; g_dma[1] = 0xBB; g_dma[2] = 0x00;
        setup[0] = 0x22; setup[1] = 0x01;
        setup[2] = 0x00; setup[3] = 0x01;
        setup[4] = (uint8_t)g_dev.ep_iso_out;
        setup[5] = (uint8_t)g_dev.interface_num;
        setup[6] = 3; setup[7] = 0;
        (void)ctrl_out(setup, 3);
        g_startup_loaded = audio_startup_load(&g_startup, g_startup_buf,
                                              sizeof(g_startup_buf));
        audio_startup_log("usb-audio", g_startup_loaded);
        g_startup_frame = 0;
        if (!g_startup_loaded) {
            /* Нет системного звука — стандартный beep-тон. */
            for (unsigned i = 0; i < 2048u; i += 4u) {
                int16_t s = ((i / 4u) & 32u) ? 8000 : -8000;
                g_dma[64u + i] = (uint8_t)(uint16_t)s;
                g_dma[64u + i + 1u] = (uint8_t)((uint16_t)s >> 8);
                g_dma[64u + i + 2u] = (uint8_t)(uint16_t)s;
                g_dma[64u + i + 3u] = (uint8_t)((uint16_t)s >> 8);
            }
        } else {
            for (unsigned i = 0; i < 2048u; i++)
                g_dma[64u + i] = 0;
        }
        g_stream_sent = 0;
        g_stream_total = 512u;
        if (g_startup_loaded) {
            uint32_t total = audio_startup_total_frames(&g_startup, 48000u);
            if (total != 0u)
                g_stream_total = total;
        }
        g_stream = 1;
        g_next_tick = delta_uptime_ms() + 5u;
    }
    delta_serial_print("USB-AUDIO ready\n");
    return 0;
}

int delta_driver_service(void)
{
    if (!g_ready || !g_stream)
        return 0;
    {
        uint32_t now = delta_uptime_ms();
        struct sys_usb_xfer x;
        unsigned len = g_dev.iso_out_maxp ? g_dev.iso_out_maxp : 192u;
        if ((int32_t)(now - g_next_tick) < 0)
            return 0;
        g_next_tick = now + 1u;
        if (len > 1024u) len = 1024u;
        if (len < 64u) len = 64u;
        if (g_startup_loaded) {
            unsigned frames = len / 4u;
            audio_startup_render(&g_startup, g_startup_frame, frames,
                                 48000u, (int16_t *)(void *)(g_dma + 64u));
            g_startup_frame += frames;
        }
        zero_bytes(&x, sizeof(x));
        x.addr = g_dev.addr;
        x.ep = g_dev.ep_iso_out;
        x.type = SYS_USB_XFER_ISO;
        x.maxp = len;
        x.low_speed = g_dev.low_speed;
        x.data_phys = g_phys + 64u;
        x.data_len = len;
        x.data_in = 0;
        x.reserved = g_dev.reserved[0];
        x.timeout_ms = 10;
        if (delta_drv_usb_xfer(&x) >= 0)
            g_packets++;
        g_stream_sent += len / 4u;
        if (g_stream_sent >= g_stream_total)
            g_stream = 0;
    }
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return (g_ready && g_stream) ? 1u : 0u;
}

DELTA_DRIVER_REGISTER("usb-audio", "1.0.0", "alsa", audio_init, 0);
