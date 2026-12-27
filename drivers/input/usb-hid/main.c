/* External USB HID boot keyboard/mouse driver package for DeltaOS.
 *
 * Unified HID boot-protocol class driver: it discovers USB HID keyboard
 * and mouse devices by class (kind / interface class), reads the boot
 * reports over INTR transfers and feeds events back into the kernel
 * queues through SYS_DRV_USB_KEY_EVENT and SYS_DRV_USB_MOUSE_EVENT.
 *
 * The HCD (usb-uhci / usb-ohci / usb-ehci / usb-xhci) keeps owning the
 * controller; the kernel's built-in HID decoder (drivers/usb/usb_keyboard.c)
 * remains the untouched fallback. This package mirrors the two external
 * drivers' patterns: keyboard decode is a port of the HCD packages'
 * HID boot-keyboard decoder (usb_keyboard.c), the mouse part is a port
 * of drivers/input/usb-mouse/main.c.
 */
#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/syscall.h"

/* HID modifier bits (US QWERTY boot layout). */
#define HID_MOD_LCTRL  0x01
#define HID_MOD_LSHIFT 0x02
#define HID_MOD_RCTRL  0x10
#define HID_MOD_RSHIFT 0x20

/* US QWERTY mapping for HID usage IDs 0x04..0x38. */
static const char hid_ascii[0x66] = {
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

static const char hid_ascii_shift[0x66] = {
    [0x1E] = '!', [0x1F] = '@', [0x20] = '#', [0x21] = '$',
    [0x22] = '%', [0x23] = '^', [0x24] = '&', [0x25] = '*',
    [0x26] = '(', [0x27] = ')', [0x2D] = '_', [0x2E] = '+',
    [0x2F] = '{', [0x30] = '}', [0x31] = '|', [0x33] = ':',
    [0x34] = '"', [0x35] = '~', [0x36] = '<', [0x37] = '>',
    [0x38] = '?',
};

/* ------------------------------------------------------------------ */
/* Keyboard state                                                      */
/* ------------------------------------------------------------------ */
static struct sys_usb_dev_info g_kbd;
static uint8_t *g_kbd_buf;
static uint32_t g_kbd_phys;
static int g_kbd_attached;
static uint32_t g_kbd_next_poll;

static unsigned char g_old_keys[6];
static int g_caps_lock;
static int g_num_lock;
static unsigned g_current_mods;
static unsigned g_repeat_usage;
static int g_repeat_active;
static uint32_t g_repeat_next_tick;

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

    c = hid_ascii[usage];
    if (shift) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (hid_ascii_shift[usage])
            c = hid_ascii_shift[usage];
    }
    if (g_caps_lock) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    }
    return c ? (unsigned char)c : 0;
}

static void kbd_emit(int key, unsigned mods)
{
    if (key > 0)
        (void)delta_drv_usb_key_event(key, mods);
}

static void usb_keyboard_report(const uint8_t report[8])
{
    unsigned mods = 0;
    unsigned char b0;

    if (!g_kbd_attached)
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

    /* A released auto-repeat key must stop repeating even if another key
     * remains held (the report does not say which one is "last"). */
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
        if (key) {
            kbd_emit(key, mods);
            if (usage != 0x39) { /* Caps Lock is a toggle, not repeatable. */
                g_repeat_usage = usage;
                g_repeat_active = 1;
                g_repeat_next_tick = delta_uptime_ms() + 500u;
            }
        }
    }
    for (unsigned i = 0; i < 6; i++)
        g_old_keys[i] = report[2 + i];
}

static void usb_keyboard_poll_repeat(void)
{
    uint32_t now;
    int key;

    if (!g_kbd_attached || !g_repeat_active)
        return;
    if (g_repeat_usage == 0x39) {
        g_repeat_active = 0;
        return;
    }
    now = delta_uptime_ms();
    if ((int32_t)(now - g_repeat_next_tick) < 0)
        return;

    key = hid_usage_to_key(g_repeat_usage, g_current_mods);
    if (key)
        kbd_emit(key, g_current_mods);
    g_repeat_next_tick = now + 100u;
}

static void kbd_poll(void)
{
    struct sys_usb_xfer x;
    uint8_t *p;
    uint32_t now;
    int actual;

    if (!g_kbd_attached || !g_kbd_buf)
        return;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_kbd_next_poll) < 0)
        return;
    g_kbd_next_poll = now + 10u;

    p = (uint8_t *)&x;
    for (unsigned i = 0; i < sizeof(x); i++) p[i] = 0;
    x.addr = g_kbd.addr;
    x.ep = g_kbd.ep_intr_in;
    x.type = SYS_USB_XFER_INTR;
    x.maxp = g_kbd.intr_in_maxp ? g_kbd.intr_in_maxp : 8u;
    x.low_speed = g_kbd.low_speed;
    x.data_phys = g_kbd_phys;
    x.data_len = 8u;
    x.data_in = 1;
    x.reserved = g_kbd.reserved[0];
    x.timeout_ms = 8;
    actual = delta_drv_usb_xfer(&x);
    if (actual < 4)
        return;

    usb_keyboard_report((const uint8_t *)g_kbd_buf);
}

/* ------------------------------------------------------------------ */
/* Mouse state                                                        */
/* ------------------------------------------------------------------ */
static struct sys_usb_dev_info g_mouse;
static uint8_t *g_mouse_buf;
static uint32_t g_mouse_phys;
static int g_mouse_attached;
static uint32_t g_mouse_next_poll;
static unsigned g_reports;

static void mouse_poll(void)
{
    struct sys_usb_xfer x;
    uint8_t *p;
    uint32_t now;
    int actual;

    if (!g_mouse_attached || !g_mouse_buf)
        return;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_mouse_next_poll) < 0)
        return;
    g_mouse_next_poll = now + 10u;

    p = (uint8_t *)&x;
    for (unsigned i = 0; i < sizeof(x); i++) p[i] = 0;
    x.addr = g_mouse.addr;
    x.ep = g_mouse.ep_intr_in;
    x.type = SYS_USB_XFER_INTR;
    x.maxp = g_mouse.intr_in_maxp ? g_mouse.intr_in_maxp : 8u;
    x.low_speed = g_mouse.low_speed;
    x.data_phys = g_mouse_phys;
    x.data_len = 8;
    x.data_in = 1;
    x.reserved = g_mouse.reserved[0];
    x.timeout_ms = 8;
    actual = delta_drv_usb_xfer(&x);
    if (actual < 3)
        return;
    {
        int dx = (int8_t)g_mouse_buf[1];
        int dy = (int8_t)g_mouse_buf[2];
        unsigned buttons = (unsigned)(g_mouse_buf[0] & 0x07u);
        int wheel = actual >= 4 ? (int8_t)g_mouse_buf[3] : 0;
        (void)delta_drv_usb_mouse_event(dx, dy, buttons, wheel);
        g_reports++;
    }
}

/* ------------------------------------------------------------------ */
/* Init / service                                                     */
/* ------------------------------------------------------------------ */
static int hid_init(unsigned arg)
{
    int count;
    (void)arg;

    g_kbd_attached = 0;
    g_mouse_attached = 0;
    g_kbd_next_poll = 0;
    g_mouse_next_poll = 0;
    g_current_mods = 0;
    g_repeat_usage = 0;
    g_repeat_active = 0;
    g_repeat_next_tick = 0;
    g_caps_lock = 0;
    g_num_lock = 0;
    for (unsigned i = 0; i < 6; i++)
        g_old_keys[i] = 0;
    g_reports = 0;

    count = delta_drv_usb_dev_count();
    for (int i = 0; i < count; i++) {
        struct sys_usb_dev_info d;
        if (!delta_drv_usb_dev_info((unsigned)i, &d))
            continue;

        if (!g_kbd_attached &&
            (d.kind == SYS_USB_KIND_KEYBOARD ||
             (d.interface_class == 3u && d.interface_subclass == 1u &&
              d.interface_protocol == 1u)) && d.ep_intr_in) {
            g_kbd = d;
            g_kbd_attached = 1;
            continue;
        }
        if (!g_mouse_attached &&
            (d.kind == SYS_USB_KIND_MOUSE ||
             (d.interface_class == 3u && d.interface_subclass == 1u &&
              d.interface_protocol == 2u)) && d.ep_intr_in) {
            g_mouse = d;
            g_mouse_attached = 1;
        }
    }

    if (g_kbd_attached) {
        g_kbd_buf = (uint8_t *)delta_drv_dma_alloc(64u, &g_kbd_phys);
        if (!g_kbd_buf) {
            delta_serial_print("USB-HID: keyboard DMA alloc failed\n");
            g_kbd_attached = 0;
        } else {
            struct sys_usb_xfer x;
            uint8_t *p = (uint8_t *)&x;
            for (unsigned i = 0; i < sizeof(x); i++) p[i] = 0;
            x.addr = g_kbd.addr;
            x.ep = 0;
            x.type = SYS_USB_XFER_CONTROL;
            x.maxp = g_kbd.maxp0 ? g_kbd.maxp0 : 8u;
            x.low_speed = g_kbd.low_speed;
            x.setup[0] = 0x21; x.setup[1] = 0x0B; x.setup[2] = 0;
            x.setup[3] = 0; x.setup[4] = (uint8_t)g_kbd.interface_num;
            x.reserved = g_kbd.reserved[0];
            x.timeout_ms = 500;
            (void)delta_drv_usb_xfer(&x);
        }
    }
    if (g_mouse_attached) {
        g_mouse_buf = (uint8_t *)delta_drv_dma_alloc(64u, &g_mouse_phys);
        if (!g_mouse_buf) {
            delta_serial_print("USB-HID: mouse DMA alloc failed\n");
            g_mouse_attached = 0;
        } else {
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
    }

    g_kbd_next_poll = delta_uptime_ms();
    g_mouse_next_poll = g_kbd_next_poll;

    if (g_kbd_attached || g_mouse_attached) {
        delta_serial_print("USB-HID ready\n");
        return 0;
    }
    delta_serial_print("USB-HID: no boot keyboard/mouse device\n");
    return 0;
}

int delta_driver_service(void)
{
    kbd_poll();
    mouse_poll();
    usb_keyboard_poll_repeat();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    if (g_kbd_attached || g_mouse_attached)
        return 10u;
    return 0u;
}

DELTA_DRIVER_REGISTER("usb-hid", "1.0.0", "input", hid_init, 0);
