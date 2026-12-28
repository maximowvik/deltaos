#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/syscall.h"

static struct sys_usb_dev_info g_mouse;
static uint8_t *g_buf;
static uint32_t g_phys;
static int g_attached;
static uint32_t g_next_poll;
static unsigned g_reports;

static void mouse_init_struct(void)
{
    uint8_t *p = (uint8_t *)&g_mouse;
    for (unsigned i = 0; i < sizeof(g_mouse); i++)
        p[i] = 0;
}

static uint32_t g_next_scan;

static int mouse_try_attach(void)
{
    int count = delta_drv_usb_dev_count();

    for (int i = 0; i < count; i++) {
        struct sys_usb_dev_info d;
        if (!delta_drv_usb_dev_info((unsigned)i, &d))
            continue;
        if ((d.kind == SYS_USB_KIND_MOUSE ||
             (d.interface_class == 3u && d.interface_subclass == 1u &&
              d.interface_protocol == 2u)) && d.ep_intr_in) {
            g_mouse = d;
            g_attached = 1;
            break;
        }
    }
    if (!g_attached)
        return 0;
    if (!g_buf) {
        g_buf = (uint8_t *)delta_drv_dma_alloc(64u, &g_phys);
        if (!g_buf) {
            delta_serial_print("USB-MOUSE: dma alloc failed\n");
            g_attached = 0;
            return 0;
        }
    }
    {
        struct sys_usb_xfer x;
        uint8_t *p = (uint8_t *)&x;
        for (unsigned i = 0; i < sizeof(x); i++) p[i] = 0;
        x.addr = g_mouse.addr;
        x.ep = 0;
        x.type = SYS_USB_XFER_CONTROL;
        x.maxp = g_mouse.maxp0 ? g_mouse.maxp0 : 8u;
        x.low_speed = g_mouse.low_speed;
        x.setup[0] = 0x21; x.setup[1] = 0x0A; x.setup[2] = 0;
        x.setup[3] = 0; x.setup[4] = (uint8_t)g_mouse.interface_num;
        x.reserved = g_mouse.reserved[0];
        x.timeout_ms = 500;
        (void)delta_drv_usb_xfer(&x);
    }
    g_next_poll = delta_uptime_ms() + 10u;
    delta_serial_print("USB-MOUSE ready\n");
    return 1;
}

static int mouse_init(unsigned arg)
{
    (void)arg;

    mouse_init_struct();
    g_attached = 0;
    g_buf = 0;
    g_phys = 0;
    if (!mouse_try_attach()) {
        delta_serial_print("USB-MOUSE: device not present\n");
        g_next_scan = delta_uptime_ms() + 500u;
    }
    return 0;
}

static void mouse_poll(void)
{
    struct sys_usb_xfer x;
    uint8_t *p;
    uint32_t now = delta_uptime_ms();
    int actual;

    if (!g_attached || !g_buf || (int32_t)(now - g_next_poll) < 0)
        return;
    g_next_poll = now + 10u;
    p = (uint8_t *)&x;
    for (unsigned i = 0; i < sizeof(x); i++) p[i] = 0;
    x.addr = g_mouse.addr;
    x.ep = g_mouse.ep_intr_in;
    x.type = SYS_USB_XFER_INTR;
    x.maxp = g_mouse.intr_in_maxp ? g_mouse.intr_in_maxp : 8u;
    x.low_speed = g_mouse.low_speed;
    x.data_phys = g_phys;
    x.data_len = 8;
    x.data_in = 1;
    x.reserved = g_mouse.reserved[0];
    x.timeout_ms = 8;
    actual = delta_drv_usb_xfer(&x);
    if (actual < 3)
        return;
    if (actual >= 5) {
        /* USB Tablet (VirtualBox/QEMU): [buttons, x_lo, x_hi, y_lo, y_hi,
         * wheel]. Абсолютные координаты 0..32767. */
        unsigned x = (unsigned)g_buf[1] | ((unsigned)g_buf[2] << 8);
        unsigned y = (unsigned)g_buf[3] | ((unsigned)g_buf[4] << 8);
        unsigned buttons = (unsigned)(g_buf[0] & 0x07u);
        int wheel = actual >= 6 ? (int8_t)g_buf[5] : 0;
        (void)delta_drv_usb_mouse_abs_event((int)(x & 0x7FFFu),
                                            (int)(y & 0x7FFFu),
                                            buttons, wheel);
        g_reports++;
    } else {
        int dx = (int8_t)g_buf[1];
        int dy = (int8_t)g_buf[2];
        unsigned buttons = (unsigned)(g_buf[0] & 0x07u);
        int wheel = actual >= 4 ? (int8_t)g_buf[3] : 0;
        (void)delta_drv_usb_mouse_event(dx, dy, buttons, wheel);
        g_reports++;
    }
}

int delta_driver_service(void)
{
    if (!g_attached) {
        uint32_t now = delta_uptime_ms();
        if ((int32_t)(now - g_next_scan) >= 0) {
            g_next_scan = now + 500u;
            mouse_init_struct();
            (void)mouse_try_attach();
        }
        return 0;
    }
    mouse_poll();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return g_attached ? 10u : 200u;
}

DELTA_DRIVER_REGISTER("usb-mouse", "1.0.0", "input", mouse_init, 0);
