#include "usb_core.h"
#include "usb_core.h"
#include "libdelta.h"
#include "kernel/usb_rpc.h"
#include "kernel/syscall.h"

/* Shared USB 1.0-3.2 core logic for external HCD drivers.
 * Portions are adapted from Linux drivers/usb/core (message.c, hub.c)
 * and drivers/usb/usbhid, reduced to synchronous polled transfers used
 * by DeltaOS external drivers. */

#define USB_CORE_MAX_HUBS       4u
#define USB_CORE_MAX_HUB_PORTS  8u
#define USB_CORE_MAX_HUB_DEPTH  2u
#define USB_CORE_MAX_DEVICES    64u

#define CORE_DMA_SIZE 4096u
#define CORE_DATA_OFF 256u
#define CORE_KBD_OFF  2048u
#define CORE_DATA_MAX 1024u

/* HID modifier bits. */
#define HID_MOD_LCTRL  0x01
#define HID_MOD_LSHIFT 0x02
#define HID_MOD_RCTRL  0x10
#define HID_MOD_RSHIFT 0x20

/* Hub class requests / port status bits (USB 2.0 chapter 11). */
#define USB_PORT_STAT_CONNECTION   0x0001u
#define USB_PORT_STAT_ENABLE       0x0002u
#define USB_PORT_STAT_RESET        0x0010u
#define USB_PORT_STAT_POWER        0x0100u
#define USB_PORT_STAT_LOW_SPEED    0x0200u
#define USB_PORT_CHANGE_CONNECTION 0x0001u
#define USB_PORT_CHANGE_RESET      0x0010u
#define USB_PORT_FEAT_ENABLE       1u
#define USB_PORT_FEAT_RESET        4u
#define USB_PORT_FEAT_POWER        8u
#define USB_PORT_FEAT_C_CONNECTION 16u
#define USB_PORT_FEAT_C_RESET      20u

struct usb_core_iface {
    unsigned num;
    unsigned cls;
    unsigned sub;
    unsigned proto;
    unsigned ep_bulk_in, ep_bulk_out;
    unsigned bulk_in_maxp, bulk_out_maxp;
    unsigned ep_intr_in, intr_in_maxp;
    unsigned ep_iso_out, iso_out_maxp;
};

struct usb_core_hub {
    int present;
    unsigned addr;
    unsigned maxp;
    unsigned speed;
    unsigned nports;
    unsigned depth;
    unsigned char port_used[USB_CORE_MAX_HUB_PORTS];
};

struct usb_core_kbd {
    int attached;
    unsigned addr;
    unsigned ep;
    unsigned maxp;
    unsigned speed;
};

static uint8_t *g_dma;
static uint32_t g_phys;
static unsigned g_hcd_id;
static const char *g_name;
static usb_core_xfer_fn g_xfer;
static unsigned g_next_addr = 2;
static uint32_t g_next_hub_poll_tick;
static uint32_t g_next_kbd_poll_tick;
static struct usb_core_hub g_hubs[USB_CORE_MAX_HUBS];
static unsigned g_hub_count;
static struct usb_core_kbd g_kbd;
static uint8_t g_cfg[1024];

/* Keyboard decoder state (same mapping as the built-in usb_keyboard.c and
 * Linux hid-input for the HID boot protocol). */
static const char g_hid_ascii[0x66] = {
    [0x04] = 'a', [0x05] = 'b', [0x06] = 'c', [0x07] = 'd',
    [0x08] = 'e', [0x09] = 'f', [0x0A] = 'g', [0x0B] = 'h',
    [0x0C] = 'i', [0x0D] = 'j', [0x0E] = 'k', [0x0F] = 'l',
    [0x10] = 'm', [0x11] = 'n', [0x12] = 'o', [0x13] = 'p',
    [0x14] = 'q', [0x15] = 'r', [0x16] = 's', [0x17] = 't',
    [0x18] = 'u', [0x19] = 'v', [0x1A] = 'w', [0x1B] = 'x',
    [0x1C] = 'y', [0x1D] = 'z',
    [0x1E] = '1', [0x1F] = '2', [0x20] = '3', [0x21] = '4',
    [0x22] = '5', [0x23] = '6', [0x24] = '7', [0x25] = '8',
    [0x26] = '9', [0x27] = '0',
    [0x28] = '\r', [0x29] = 27, [0x2A] = '\b', [0x2B] = '\t',
    [0x2C] = ' ', [0x2D] = '-', [0x2E] = '=', [0x2F] = '[',
    [0x30] = ']', [0x31] = '\\', [0x33] = ';', [0x34] = '\'',
    [0x35] = '`', [0x36] = ',', [0x37] = '.', [0x38] = '/',
};

static const char g_hid_ascii_shift[0x66] = {
    [0x1E] = '!', [0x1F] = '@', [0x20] = '#', [0x21] = '$',
    [0x22] = '%', [0x23] = '^', [0x24] = '&', [0x25] = '*',
    [0x26] = '(', [0x27] = ')', [0x2D] = '_', [0x2E] = '+',
    [0x2F] = '{', [0x30] = '}', [0x31] = '|', [0x33] = ':',
    [0x34] = '"', [0x35] = '~', [0x36] = '<', [0x37] = '>',
    [0x38] = '?',
};

static unsigned char g_old_keys[6];
static int g_caps_lock;
static int g_num_lock;
static unsigned g_current_mods;
static unsigned g_repeat_usage;
static int g_repeat_active;
static uint32_t g_repeat_next_tick;
static unsigned g_key_polls;

static void core_zero(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static void core_copy(uint8_t *dst, const uint8_t *src, unsigned n)
{
    while (n--)
        *dst++ = *src++;
}

static void core_delay_ms(unsigned ms)
{
    uint32_t start = delta_uptime_ms();
    while ((uint32_t)(delta_uptime_ms() - start) < ms)
        delta_sleep(1);
}

void usb_core_bind(unsigned hcd_id, const char *name, usb_core_xfer_fn xfer)
{
    g_hcd_id = hcd_id;
    g_name = name;
    g_xfer = xfer;
    if (!g_dma) {
        g_dma = (uint8_t *)delta_drv_dma_alloc(CORE_DMA_SIZE, &g_phys);
        if (g_dma)
            core_zero(g_dma, CORE_DMA_SIZE);
    }
    usb_core_reset_devices();
    (void)g_name;
}

void usb_core_reset_devices(void)
{
    unsigned i;

    g_next_addr = 2;
    g_hub_count = 0;
    g_kbd.attached = 0;
    g_kbd.addr = g_kbd.ep = g_kbd.maxp = g_kbd.speed = 0;
    for (i = 0; i < USB_CORE_MAX_HUBS; i++) {
        core_zero(&g_hubs[i], sizeof(g_hubs[i]));
    }
    for (i = 0; i < 6; i++)
        g_old_keys[i] = 0;
    g_caps_lock = 0;
    g_num_lock = 0;
    g_current_mods = 0;
    g_repeat_usage = 0;
    g_repeat_active = 0;
    g_repeat_next_tick = 0;
    g_key_polls = 0;
    g_next_hub_poll_tick = delta_uptime_ms() + 250u;
    g_next_kbd_poll_tick = delta_uptime_ms() + 10u;
}

unsigned usb_core_alloc_addr(void)
{
    unsigned addr = g_next_addr++;
    if (g_next_addr > 127)
        g_next_addr = 2;
    return addr;
}

int usb_core_control(unsigned addr, unsigned maxp, unsigned speed,
                     const uint8_t setup[8], void *data, unsigned len,
                     int data_in)
{
    uint32_t actual = 0;
    uint8_t *buf;
    int rc;

    if (!g_xfer || !g_dma || len > CORE_DATA_MAX)
        return -1;
    buf = g_dma + CORE_DATA_OFF;
    if (len && !data_in)
        core_copy(buf, (const uint8_t *)data, len);
    else if (len)
        core_zero(buf, len);
    rc = g_xfer(addr, 0, maxp ? maxp : 8u, speed, setup,
                USB_RPC_XFER_CONTROL,
                len ? g_phys + CORE_DATA_OFF : 0u, len, data_in,
                1000u, &actual);
    if (rc < 0)
        return -1;
    if (len && data && data_in)
        core_copy((uint8_t *)data, buf, len);
    return (int)actual;
}

static int hub_get_port_status(unsigned addr, unsigned maxp, unsigned speed,
                               unsigned port, uint16_t *status,
                               uint16_t *change)
{
    uint8_t req[8] = { 0xA3, 0x00, 0, 0, 0, 0, 4, 0 };
    uint8_t buf[4];
    int rc;

    if (!port || port > USB_CORE_MAX_HUB_PORTS)
        return -1;
    req[4] = (uint8_t)port;
    rc = usb_core_control(addr, maxp, speed, req, buf, 4, 1);
    if (rc < 4)
        return -1;
    *status = (uint16_t)(buf[0] | ((uint16_t)buf[1] << 8));
    *change = (uint16_t)(buf[2] | ((uint16_t)buf[3] << 8));
    return 0;
}

static int hub_port_feature(unsigned addr, unsigned maxp, unsigned speed,
                            unsigned port, unsigned feature, int set)
{
    uint8_t req[8];

    req[0] = 0x23;
    req[1] = set ? 0x03 : 0x01;
    req[2] = (uint8_t)(feature & 0xFFu);
    req[3] = (uint8_t)(feature >> 8);
    req[4] = (uint8_t)port;
    req[5] = 0;
    req[6] = 0;
    req[7] = 0;
    return usb_core_control(addr, maxp, speed, req, 0, 0, 0);
}

static int hub_get_descriptor(unsigned addr, unsigned maxp, unsigned speed,
                              uint8_t desc[7])
{
    uint8_t req[8] = { 0xA0, 0x06, 0x00, 0x29, 0, 0, 7, 0 };

    return usb_core_control(addr, maxp, speed, req, desc, 7, 1);
}

static int hub_reset_port(unsigned addr, unsigned maxp, unsigned speed,
                          unsigned port, unsigned *child_speed)
{
    uint16_t st = 0, ch = 0;
    int high_parent = speed >= USB_CORE_SPEED_HIGH;

    if (hub_get_port_status(addr, maxp, speed, port, &st, &ch) != 0)
        return 0;
    if (!(st & USB_PORT_STAT_CONNECTION))
        return 0;
    (void)hub_port_feature(addr, maxp, speed, port,
                           USB_PORT_FEAT_C_CONNECTION, 0);
    if (hub_port_feature(addr, maxp, speed, port,
                         USB_PORT_FEAT_RESET, 1) != 0)
        return 0;
    core_delay_ms(50);
    for (unsigned i = 0; i < 100; i++) {
        if (hub_get_port_status(addr, maxp, speed, port, &st, &ch) != 0)
            return 0;
        if ((st & USB_PORT_STAT_ENABLE) && (st & USB_PORT_STAT_CONNECTION))
            break;
        if (!(st & USB_PORT_STAT_CONNECTION))
            return 0;
        core_delay_ms(2);
    }
    if (!(st & USB_PORT_STAT_ENABLE) || !(st & USB_PORT_STAT_CONNECTION))
        return 0;
    (void)hub_port_feature(addr, maxp, speed, port,
                           USB_PORT_FEAT_C_RESET, 0);
    (void)hub_port_feature(addr, maxp, speed, port,
                           USB_PORT_FEAT_C_CONNECTION, 0);
    if (hub_get_port_status(addr, maxp, speed, port, &st, &ch) != 0)
        *child_speed = high_parent ? USB_CORE_SPEED_HIGH : USB_CORE_SPEED_FULL;
    else if (st & USB_PORT_STAT_LOW_SPEED)
        *child_speed = USB_CORE_SPEED_LOW;
    else
        *child_speed = high_parent ? USB_CORE_SPEED_HIGH : USB_CORE_SPEED_FULL;
    return 1;
}

static void publish_interface(const struct usb_core_iface *iface,
                              unsigned addr, unsigned vendor,
                              unsigned product, unsigned maxp0,
                              unsigned speed, unsigned kind,
                              unsigned device_class, unsigned bcd_device)
{
    struct sys_usb_dev_info info;

    core_zero(&info, sizeof(info));
    info.addr = addr;
    info.vendor = vendor;
    info.product = product;
    info.interface_class = iface->cls;
    info.interface_subclass = iface->sub;
    info.interface_protocol = iface->proto;
    info.kind = kind;
    info.low_speed = (speed == USB_CORE_SPEED_LOW) ? 1u : 0u;
    info.device_class = device_class;
    info.bcd_device = bcd_device;
    info.root_hub = 0u;
    info.maxp0 = maxp0;
    info.interface_num = iface->num;
    info.ep_bulk_in = iface->ep_bulk_in;
    info.ep_bulk_out = iface->ep_bulk_out;
    info.bulk_in_maxp = iface->bulk_in_maxp;
    info.bulk_out_maxp = iface->bulk_out_maxp;
    info.ep_intr_in = iface->ep_intr_in;
    info.intr_in_maxp = iface->intr_in_maxp;
    info.ep_iso_out = iface->ep_iso_out;
    info.iso_out_maxp = iface->iso_out_maxp;
    info.reserved[0] = g_hcd_id;
    info.reserved[1] = speed;
    (void)delta_drv_usb_add_device2(&info);
}

int usb_core_enumerate(unsigned addr, unsigned speed,
                       unsigned *hub_nports_out, unsigned *dev_maxp_out)
{
    uint8_t dev[18];
    uint8_t hubdesc[7];
    uint8_t req[8];
    struct usb_core_iface ifs[8];
    unsigned maxp, total, iface_count = 0;
    int kbd_idx = -1, hub_idx = -1, mouse_idx = -1;
    int storage_idx = -1, audio_idx = -1;
    unsigned vendor, product, device_class, bcd_device;
    unsigned i;
    int published = 0;
    int published_iface[8];
    int rc;

    if (hub_nports_out)
        *hub_nports_out = 0;
    if (dev_maxp_out)
        *dev_maxp_out = 8;
    if (!g_xfer || !g_dma)
        return 0;
    core_zero(ifs, sizeof(ifs));
    for (i = 0u; i < 8u; i++)
        published_iface[i] = 0;
    maxp = (speed == USB_CORE_SPEED_LOW || speed == USB_CORE_SPEED_FULL)
               ? 8u : (speed == USB_CORE_SPEED_HIGH ? 64u : 512u);

    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 8; req[7] = 0;
    rc = usb_core_control(0, maxp, speed, req, dev, 8, 1);
    if (rc < 8)
        return 0;
    if (speed == USB_CORE_SPEED_SUPER && dev[7] >= 8 && dev[7] <= 11) {
        maxp = 1u << dev[7];
    } else if (dev[7] == 8 || dev[7] == 16 || dev[7] == 32 || dev[7] == 64) {
        maxp = dev[7];
    }

    req[0] = 0x00; req[1] = 0x05; req[2] = (uint8_t)addr; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (usb_core_control(0, maxp, speed, req, 0, 0, 0) < 0)
        return 0;
    core_delay_ms(10);

    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 18; req[7] = 0;
    if (usb_core_control(addr, maxp, speed, req, dev, 18, 1) < 18)
        return 0;
    vendor = (unsigned)dev[8] | ((unsigned)dev[9] << 8);
    product = (unsigned)dev[10] | ((unsigned)dev[11] << 8);
    device_class = dev[4];
    bcd_device = (unsigned)dev[12] | ((unsigned)dev[13] << 8);

    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x02;
    req[4] = 0; req[5] = 0; req[6] = 9; req[7] = 0;
    if (usb_core_control(addr, maxp, speed, req, g_cfg, 9, 1) < 9)
        return 0;
    total = (unsigned)g_cfg[2] | ((unsigned)g_cfg[3] << 8);
    if (total < 9 || total > sizeof(g_cfg))
        return 0;
    req[6] = (uint8_t)total;
    req[7] = (uint8_t)(total >> 8);
    if (usb_core_control(addr, maxp, speed, req, g_cfg, total, 1) < (int)total)
        return 0;

    for (unsigned off = 0; off + 2 <= total; ) {
        unsigned dlen = g_cfg[off];
        unsigned dtype = g_cfg[off + 1];
        if (dlen < 2 || off + dlen > total)
            break;
        if (dtype == 4 && dlen >= 9) {
            if (iface_count < 8) {
                struct usb_core_iface *it = &ifs[iface_count++];
                it->num = g_cfg[off + 2];
                it->cls = g_cfg[off + 5];
                it->sub = g_cfg[off + 6];
                it->proto = g_cfg[off + 7];
            }
        } else if (dtype == 5 && dlen >= 7 && iface_count > 0) {
            struct usb_core_iface *it = &ifs[iface_count - 1];
            unsigned ep_addr = g_cfg[off + 2];
            unsigned attr = g_cfg[off + 3];
            unsigned etype = attr & 0x03u;
            unsigned mps = (g_cfg[off + 4] |
                            ((unsigned)g_cfg[off + 5] << 8)) & 0x7FFu;
            if (mps == 0)
                mps = 8;
            if (etype == 3 && (ep_addr & 0x80u)) {
                it->ep_intr_in = ep_addr;
                it->intr_in_maxp = mps;
            } else if (etype == 2 && (ep_addr & 0x80u)) {
                it->ep_bulk_in = ep_addr;
                it->bulk_in_maxp = mps;
            } else if (etype == 2 && !(ep_addr & 0x80u)) {
                it->ep_bulk_out = ep_addr;
                it->bulk_out_maxp = mps;
            } else if (etype == 1 && !(ep_addr & 0x80u)) {
                it->ep_iso_out = ep_addr;
                it->iso_out_maxp = mps;
            }
        }
        off += dlen;
    }

    for (i = 0; i < iface_count; i++) {
        struct usb_core_iface *it = &ifs[i];
        if (it->cls == 3 && it->sub == 1 && it->proto == 1 &&
            it->ep_intr_in && kbd_idx < 0)
            kbd_idx = (int)i;
        else if (it->cls == 3 && it->ep_intr_in && mouse_idx < 0)
            mouse_idx = (int)i;
        else if (it->cls == 9 && hub_idx < 0)
            hub_idx = (int)i;
        else if (it->cls == 8 && it->ep_bulk_in && it->ep_bulk_out &&
                 (it->proto == 0x50 || it->proto == 0 || it->sub == 6) &&
                 storage_idx < 0)
            storage_idx = (int)i;
        else if (it->cls == 1 && audio_idx < 0)
            audio_idx = (int)i;
    }
    if (audio_idx >= 0) {
        for (i = 0; i < iface_count; i++) {
            if (ifs[i].cls == 1 && ifs[i].ep_iso_out) {
                audio_idx = (int)i;
                break;
            }
        }
    }
    /* SET_CONFIGURATION обязателен для любого устройства, даже если
     * подходящий классовый драйвер не найден: lsusb должен показывать
     * все перечисленные устройства, как в Linux. */
    req[0] = 0x00; req[1] = 0x09; req[2] = g_cfg[5]; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (usb_core_control(addr, maxp, speed, req, 0, 0, 0) < 0)
        return 0;
    if (dev_maxp_out)
        *dev_maxp_out = maxp;

    if (kbd_idx >= 0) {
        struct usb_core_iface *it = &ifs[kbd_idx];
        req[0] = 0x21; req[1] = 0x0B; req[2] = 0; req[3] = 0;
        req[4] = (uint8_t)it->num; req[5] = 0; req[6] = 0; req[7] = 0;
        (void)usb_core_control(addr, maxp, speed, req, 0, 0, 0);
        g_kbd.addr = addr;
        g_kbd.ep = it->ep_intr_in;
        g_kbd.maxp = it->intr_in_maxp > 8 ? 8 : it->intr_in_maxp;
        if (!g_kbd.maxp)
            g_kbd.maxp = 8;
        g_kbd.speed = speed;
        g_kbd.attached = 1;
        for (i = 0; i < 6; i++)
            g_old_keys[i] = 0;
        g_caps_lock = 0;
        g_num_lock = 0;
        g_current_mods = 0;
        g_repeat_usage = 0;
        g_repeat_active = 0;
        g_repeat_next_tick = 0;
        publish_interface(it, addr, vendor, product, maxp, speed,
                          SYS_USB_KIND_KEYBOARD, device_class, bcd_device);
        published_iface[kbd_idx] = 1;
        published = 1;
    }
    if (mouse_idx >= 0) {
        publish_interface(&ifs[mouse_idx], addr, vendor, product, maxp,
                          speed, SYS_USB_KIND_MOUSE, device_class, bcd_device);
        published_iface[mouse_idx] = 1;
        published = 1;
    }
    if (storage_idx >= 0) {
        /* Mass Storage Bulk-Only Transport: сброс транспорта и запрос
         * max LUN (нужен кардридерам/флешкам перед первым SCSI-запросом). */
        uint8_t lun = 0;
        req[0] = 0x21; req[1] = 0xFF; req[2] = 0; req[3] = 0;
        req[4] = (uint8_t)ifs[storage_idx].num; req[5] = 0;
        req[6] = 0; req[7] = 0;
        (void)usb_core_control(addr, maxp, speed, req, 0, 0, 0);
        req[0] = 0xA1; req[1] = 0xFE; req[2] = 0; req[3] = 0;
        req[4] = (uint8_t)ifs[storage_idx].num; req[5] = 0;
        req[6] = 1; req[7] = 0;
        (void)usb_core_control(addr, maxp, speed, req, &lun, 1, 1);
        publish_interface(&ifs[storage_idx], addr, vendor, product, maxp,
                          speed, SYS_USB_KIND_STORAGE, device_class,
                          bcd_device);
        published_iface[storage_idx] = 1;
        published = 1;
    }
    if (audio_idx >= 0) {
        publish_interface(&ifs[audio_idx], addr, vendor, product, maxp,
                          speed, SYS_USB_KIND_AUDIO, device_class, bcd_device);
        published_iface[audio_idx] = 1;
        published = 1;
    }
    for (i = 0u; i < iface_count; i++) {
        if (!published_iface[i]) {
            publish_interface(&ifs[i], addr, vendor, product, maxp, speed,
                              SYS_USB_KIND_UNKNOWN, device_class, bcd_device);
            published = 1;
        }
    }
    if (iface_count == 0u) {
        struct usb_core_iface generic;
        core_zero(&generic, sizeof(generic));
        generic.cls = device_class;
        generic.sub = dev[5];
        generic.proto = dev[6];
        publish_interface(&generic, addr, vendor, product, maxp, speed,
                          SYS_USB_KIND_UNKNOWN, device_class, bcd_device);
        published = 1;
    }
    if (hub_idx >= 0) {
        unsigned nports = 0;
        unsigned wait_ms;
        req[0] = 0xA0; req[1] = 0x06; req[2] = 0x00; req[3] = 0x29;
        req[4] = 0; req[5] = 0; req[6] = 7; req[7] = 0;
        if (hub_get_descriptor(addr, maxp, speed, hubdesc) < 7)
            return published ? SYS_USB_KIND_DEVICE : 0;
        nports = hubdesc[2];
        if (nports == 0 || nports > USB_CORE_MAX_HUB_PORTS)
            nports = 0;
        else {
            for (unsigned p = 1; p <= nports; p++)
                (void)hub_port_feature(addr, maxp, speed, p,
                                       USB_PORT_FEAT_POWER, 1);
            wait_ms = (unsigned)hubdesc[5] * 2u + 10u;
            if (wait_ms > 500)
                wait_ms = 500;
            core_delay_ms(wait_ms);
        }
        publish_interface(&ifs[hub_idx], addr, vendor, product, maxp,
                          speed, SYS_USB_KIND_HUB, device_class, bcd_device);
        published_iface[hub_idx] = 1;
        if (hub_nports_out)
            *hub_nports_out = nports;
        return SYS_USB_KIND_HUB;
    }
    if (kbd_idx >= 0)
        return SYS_USB_KIND_KEYBOARD;
    if (mouse_idx >= 0)
        return SYS_USB_KIND_MOUSE;
    if (storage_idx >= 0)
        return SYS_USB_KIND_STORAGE;
    if (audio_idx >= 0)
        return SYS_USB_KIND_AUDIO;
    return published ? SYS_USB_KIND_DEVICE : 0;
}

static void hub_scan(struct usb_core_hub *hub, unsigned depth);

void usb_core_add_hub(unsigned addr, unsigned maxp, unsigned speed,
                      unsigned nports, unsigned depth)
{
    struct usb_core_hub *hub;

    if (g_hub_count >= USB_CORE_MAX_HUBS || nports == 0 ||
        nports > USB_CORE_MAX_HUB_PORTS)
        return;
    hub = &g_hubs[g_hub_count++];
    core_zero(hub, sizeof(*hub));
    hub->present = 1;
    hub->addr = addr;
    hub->maxp = maxp;
    hub->speed = speed;
    hub->nports = nports;
    hub->depth = depth;
    hub_scan(hub, depth);
}

static void hub_scan(struct usb_core_hub *hub, unsigned depth)
{
    if (!hub || !hub->present)
        return;
    for (unsigned port = 1; port <= hub->nports; port++) {
        uint16_t st = 0, ch = 0;
        unsigned speed = USB_CORE_SPEED_FULL;
        unsigned addr, nports = 0, maxp = 0;
        int kind;

        if (hub_get_port_status(hub->addr, hub->maxp, hub->speed,
                                port, &st, &ch) != 0)
            continue;
        if (!(st & USB_PORT_STAT_CONNECTION)) {
            hub->port_used[port - 1] = 0;
            continue;
        }
        if (ch & USB_PORT_CHANGE_CONNECTION)
            (void)hub_port_feature(hub->addr, hub->maxp, hub->speed, port,
                                   USB_PORT_FEAT_C_CONNECTION, 0);
        if (hub->port_used[port - 1])
            continue;
        if (!hub_reset_port(hub->addr, hub->maxp, hub->speed,
                            port, &speed))
            continue;
        addr = usb_core_alloc_addr();
        kind = usb_core_enumerate(addr, speed, &nports, &maxp);
        if (!kind)
            continue;
        hub->port_used[port - 1] = 1;
        if (kind == SYS_USB_KIND_HUB && depth < USB_CORE_MAX_HUB_DEPTH)
            usb_core_add_hub(addr, maxp, speed, nports, depth + 1);
    }
}

static void poll_hubs_due(void)
{
    uint32_t now;

    if (!g_hub_count)
        return;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_next_hub_poll_tick) < 0)
        return;
    g_next_hub_poll_tick = now + 250u;
    for (unsigned i = 0; i < g_hub_count; i++)
        if (g_hubs[i].present)
            hub_scan(&g_hubs[i], g_hubs[i].depth);
}

static int hid_usage_to_key(unsigned usage, unsigned mods)
{
    int shift = (mods & (HID_MOD_LSHIFT | HID_MOD_RSHIFT)) != 0;
    char c;

    switch (usage) {
    case 0x39:
        g_caps_lock = !g_caps_lock;
        return 0;
    case 0x53:
        g_num_lock = !g_num_lock;
        return 0;
    case 0x49: return KEY_INS;
    case 0x4A: return KEY_HOME;
    case 0x4B: return KEY_PGUP;
    case 0x4C: return KEY_DEL;
    case 0x4D: return KEY_END;
    case 0x4E: return KEY_PGDN;
    case 0x4F: return KEY_RIGHT;
    case 0x50: return KEY_LEFT;
    case 0x51: return KEY_DOWN;
    case 0x52: return KEY_UP;
    case 0x3A: return KEY_F1;
    case 0x3B: return KEY_F2;
    case 0x3C: return KEY_F3;
    case 0x3D: return KEY_F4;
    case 0x3E: return KEY_F5;
    case 0x3F: return KEY_F6;
    case 0x40: return KEY_F7;
    case 0x41: return KEY_F8;
    case 0x42: return KEY_F9;
    case 0x43: return KEY_F10;
    case 0x44: return KEY_F11;
    case 0x45: return KEY_F12;
    case 0x54: return '/';
    case 0x55: return '*';
    case 0x56: return '-';
    case 0x57: return '+';
    case 0x58: return '\r';
    case 0x59: return g_num_lock ? '1' : KEY_END;
    case 0x5A: return g_num_lock ? '2' : KEY_DOWN;
    case 0x5B: return g_num_lock ? '3' : KEY_PGDN;
    case 0x5C: return g_num_lock ? '4' : KEY_LEFT;
    case 0x5D: return '5';
    case 0x5E: return g_num_lock ? '6' : KEY_RIGHT;
    case 0x5F: return g_num_lock ? '7' : KEY_HOME;
    case 0x60: return g_num_lock ? '8' : KEY_UP;
    case 0x61: return g_num_lock ? '9' : KEY_PGUP;
    case 0x62: return g_num_lock ? '0' : KEY_INS;
    case 0x63: return g_num_lock ? '.' : KEY_DEL;
    default:
        break;
    }
    if (usage >= 0x66)
        return 0;
    c = g_hid_ascii[usage];
    if (shift) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (g_hid_ascii_shift[usage])
            c = g_hid_ascii_shift[usage];
    }
    if (g_caps_lock) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    }
    return c ? (unsigned char)c : 0;
}

static void keyboard_report(const uint8_t report[8])
{
    unsigned mods = 0;
    unsigned char b0;

    if (!g_kbd.attached)
        return;
    (void)delta_drv_usb_report();
    b0 = report[0];
    if (b0 & (HID_MOD_LCTRL | HID_MOD_RCTRL))
        mods |= 1u;
    if (b0 & (HID_MOD_LSHIFT | HID_MOD_RSHIFT))
        mods |= 2u;
    if (g_caps_lock)
        mods |= 4u;
    g_current_mods = mods;

    for (unsigned i = 0; i < 6; i++) {
        unsigned old_usage = g_old_keys[i];
        int still_down = 0;
        if (old_usage < 4)
            continue;
        for (unsigned j = 0; j < 6; j++)
            if (report[2 + j] == old_usage)
                still_down = 1;
        if (!still_down && old_usage == g_repeat_usage)
            g_repeat_active = 0;
    }
    for (unsigned i = 0; i < 6; i++) {
        unsigned usage = report[2 + i];
        int was_down = 0;
        int key;
        if (usage < 4)
            continue;
        for (unsigned j = 0; j < 6; j++)
            if (g_old_keys[j] == usage)
                was_down = 1;
        if (was_down)
            continue;
        key = hid_usage_to_key(usage, mods);
        if (key > 0) {
            (void)delta_drv_usb_key_event(key, mods);
            if (usage != 0x39) {
                g_repeat_usage = usage;
                g_repeat_active = 1;
                g_repeat_next_tick = delta_uptime_ms() + 500u;
            }
        }
    }
    for (unsigned i = 0; i < 6; i++)
        g_old_keys[i] = report[2 + i];
}

static void keyboard_poll(void)
{
    uint32_t now, actual = 0;
    uint8_t *buf;
    int rc;

    if (!g_kbd.attached || !g_dma || !g_xfer)
        return;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_next_kbd_poll_tick) < 0)
        return;
    g_next_kbd_poll_tick = now + 10u;
    buf = g_dma + CORE_KBD_OFF;
    rc = g_xfer(g_kbd.addr, g_kbd.ep, g_kbd.maxp, g_kbd.speed, 0,
                USB_RPC_XFER_INTR, g_phys + CORE_KBD_OFF, 8, 1, 8u,
                &actual);
    if (rc >= 0 && actual >= 3) {
        uint8_t report[8];
        core_zero(report, sizeof(report));
        core_copy(report, buf, actual > 8 ? 8 : actual);
        keyboard_report(report);
        g_key_polls++;
    }
}

static void keyboard_repeat(void)
{
    uint32_t now;
    int key;

    if (!g_kbd.attached || !g_repeat_active)
        return;
    if (g_repeat_usage == 0x39) {
        g_repeat_active = 0;
        return;
    }
    now = delta_uptime_ms();
    if ((int32_t)(now - g_repeat_next_tick) < 0)
        return;
    key = hid_usage_to_key(g_repeat_usage, g_current_mods);
    if (key > 0)
        (void)delta_drv_usb_key_event(key, g_current_mods);
    g_repeat_next_tick = now + 100u;
}

void usb_core_service(void)
{
    poll_hubs_due();
    keyboard_poll();
    keyboard_repeat();
}

int usb_core_keyboard_attached(void)
{
    return g_kbd.attached;
}

unsigned usb_core_keyboard_polls(void)
{
    return g_key_polls;
}
