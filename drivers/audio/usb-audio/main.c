#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/syscall.h"
#include "drivers/audio/audio_stream.h"

static struct sys_usb_dev_info g_dev;
static uint8_t *g_dma;
static uint32_t g_phys;
static int g_ready;
static unsigned g_packets;
static audio_stream_sink_t g_usb_sink;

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
    g_ready = 0;
    g_packets = 0;
    audio_stream_sink_zero(&g_usb_sink);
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
    }
    g_ready = 1;
    delta_serial_print("USB-AUDIO ready stream=shm\n");
    return 0;
}

static int usb_play_period(void *ctx, const int16_t *frames, uint32_t count)
{
    unsigned maxp, chunk_frames, off = 0;
    (void)ctx;
    if (!g_ready || !g_dma || !g_dev.ep_iso_out || !frames || count == 0u)
        return -1;
    maxp = g_dev.iso_out_maxp ? g_dev.iso_out_maxp : 192u;
    if (maxp > 1024u)
        maxp = 1024u;
    if (maxp < 64u)
        maxp = 64u;
    chunk_frames = maxp / 4u;
    if (chunk_frames == 0u)
        chunk_frames = 1u;
    while (off < count) {
        struct sys_usb_xfer x;
        uint32_t n = count - off;
        uint32_t bytes, i;
        if (n > chunk_frames)
            n = chunk_frames;
        bytes = n * 4u;
        for (i = 0u; i < bytes; i++)
            g_dma[64u + i] = ((const uint8_t *)frames)[off * 4u + i];
        zero_bytes(&x, sizeof(x));
        x.addr = g_dev.addr;
        x.ep = g_dev.ep_iso_out;
        x.type = SYS_USB_XFER_ISO;
        x.maxp = bytes;
        x.low_speed = g_dev.low_speed;
        x.data_phys = g_phys + 64u;
        x.data_len = bytes;
        x.data_in = 0;
        x.reserved = g_dev.reserved[0];
        x.timeout_ms = 10;
        if (delta_drv_usb_xfer(&x) >= 0)
            g_packets++;
        delta_sleep(1u);
        off += n;
    }
    return 0;
}

int delta_driver_service(void)
{
    return audio_stream_service(&g_usb_sink, usb_play_period, 0);
}

unsigned delta_driver_service_interval_ms(void)
{
    return audio_stream_interval_ms(&g_usb_sink);
}

DELTA_DRIVER_REGISTER("usb-audio", "1.0.0", "alsa", audio_init, 0);
