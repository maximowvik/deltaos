#include "mouse.h"
#include "drivers/video/vga.h"

/* Minimal PS/2 controller I/O, matching drivers/input/keyboard/ps2.c. */
static inline uint8_t mouse_inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void mouse_outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static void mouse_delay(void)
{
    for (volatile unsigned i = 0; i < 10000; i++)
        __asm__ volatile("nop");
}

static int ps2_wait_input_empty(void)
{
    for (unsigned i = 0; i < 100000; i++) {
        if ((mouse_inb(0x64) & 0x02) == 0)
            return 1;
        mouse_delay();
    }
    return 0;
}

static int ps2_wait_output(void)
{
    for (unsigned i = 0; i < 100000; i++) {
        if (mouse_inb(0x64) & 0x01)
            return 1;
        mouse_delay();
    }
    return 0;
}

static int ps2_controller_command(uint8_t cmd)
{
    if (!ps2_wait_input_empty())
        return 0;
    mouse_outb(0x64, cmd);
    return 1;
}

static int ps2_controller_data(uint8_t data)
{
    if (!ps2_wait_input_empty())
        return 0;
    mouse_outb(0x60, data);
    return 1;
}

/* Write one byte to the auxiliary device and consume its ACK (0xFA). */
static int mouse_write(uint8_t value)
{
    if (!ps2_controller_command(0xD4))
        return 0;
    if (!ps2_controller_data(value))
        return 0;
    for (unsigned i = 0; i < 100000; i++) {
        uint8_t status = mouse_inb(0x64);
        if (status & 0x01) {
            uint8_t byte = mouse_inb(0x60);
            if (status & 0x20) {
                if (byte == 0xFA)
                    return 1;
                if (byte == 0xFE)
                    return 0;
            }
        }
        mouse_delay();
    }
    return 0;
}

static int g_usb_present;
static int g_usb_x, g_usb_y;
int g_present;
static int g_packet_index;
static int g_packet_size = 3;
static int g_has_wheel;
static uint8_t g_packet[4];
static int g_wheel;
static unsigned g_buttons;
static unsigned g_packets;
static int g_x, g_y;
static int g_delta_x, g_delta_y;
static int g_abs_pending;
static int g_abs_x, g_abs_y;

static void mouse_process_packet(void)
{
    uint8_t flags = g_packet[0];
    int dx = g_packet[1];
    int dy = g_packet[2];

    if (flags & 0x10)
        dx -= 0x100;
    if (flags & 0x20)
        dy -= 0x100;
    g_buttons = flags & 0x07u;
    g_packets++;

    if (g_has_wheel && g_packet_size == 4) {
        int w = (int)(g_packet[3] & 0x0Fu);
        if (w >= 8)
            w -= 16;
        g_wheel += w;
    }

    /* Overflow reports are discarded, but button changes still register. */
    if (!(flags & 0x40) && !(flags & 0x80)) {
        g_delta_x += dx;
        g_delta_y += -dy;
        vga_mouse_move(dx, -dy);
    }
    if (vga_mouse_supported())
        vga_mouse_get_pos(&g_x, &g_y);
}

void ps2_mouse_handle_byte(uint8_t byte)
{
    if (!g_present)
        return;
    if (g_packet_index == 0) {
        if ((byte & 0x08) == 0)
            return; /* out of sync; wait for the first byte marker */
        g_packet[0] = byte;
        g_packet_index = 1;
    } else if (g_packet_index < g_packet_size - 1) {
        g_packet[g_packet_index] = byte;
        g_packet_index++;
    } else {
        g_packet[g_packet_index] = byte;
        g_packet_index = 0;
        mouse_process_packet();
    }
}

int mouse_take_wheel(void)
{
    int w = g_wheel;
    g_wheel = 0;
    return w;
}

int mouse_poll(void)
{
    int got = 0;
    if (!g_present)
        return 0;
    for (unsigned n = 0; n < 64; n++) {
        uint8_t status = mouse_inb(0x64);
        if ((status & 0x01) == 0)
            break;
        if ((status & 0x20) == 0)
            break; /* keyboard byte: leave it for ps2_poll_key() */
        uint8_t byte = mouse_inb(0x60);
        ps2_mouse_handle_byte(byte);
        got = 1;
    }
    return got;
}

/* Read one aux-port byte (device response). Returns 1 on success. */
static int mouse_read_byte(uint8_t *out)
{
    for (unsigned i = 0; i < 100000; i++) {
        uint8_t status = mouse_inb(0x64);
        if (status & 0x01) {
            uint8_t byte = mouse_inb(0x60);
            if (status & 0x20) {
                if (out)
                    *out = byte;
                return 1;
            }
        }
        mouse_delay();
    }
    return 0;
}

/* Try to switch the device into IntelliMouse mode (4-byte packets with a
 * wheel byte) using the standard sample-rate knock. Falls back to the
 * classic 3-byte packet when the device does not acknowledge. */
static void mouse_detect_wheel(void)
{
    uint8_t id = 0;

    g_has_wheel = 0;
    g_packet_size = 3;
    if (!mouse_write(0xF3) || !mouse_write(200))
        return;
    if (!mouse_write(0xF3) || !mouse_write(100))
        return;
    if (!mouse_write(0xF3) || !mouse_write(80))
        return;
    if (!mouse_write(0xF2)) /* get device id */
        return;
    if (!mouse_read_byte(&id))
        return;
    if (id == 3 || id == 4) {
        g_has_wheel = 1;
        g_packet_size = 4;
    }
}

int mouse_init(void)
{
    uint8_t config;
    g_present = 0;
    g_packet_index = 0;
    g_packet_size = 3;
    g_has_wheel = 0;
    g_wheel = 0;
    g_buttons = 0;
    g_packets = 0;
    g_x = 0;
    g_y = 0;
    g_delta_x = 0;
    g_delta_y = 0;

    if (!ps2_controller_command(0xA8)) /* enable auxiliary port */
        return 0;

    /* Read the controller command byte, enable the aux clock and keep
     * IRQ12 masked in the 8042: this driver is polled like the keyboard. */
    if (!ps2_controller_command(0x20))
        return 0;
    if (!ps2_wait_output())
        return 0;
    config = mouse_inb(0x60);
    config &= (uint8_t)~(0x20u | 0x02u);
    if (!ps2_controller_command(0x60))
        return 0;
    if (!ps2_controller_data(config))
        return 0;

    /* Enable the wheel extension if the device supports it, then restore
     * a normal sample rate. */
    mouse_detect_wheel();
    (void)mouse_write(0xF3);
    (void)mouse_write(100);

    /* Enable data reporting (0xF4); ACK proves a mouse is present. */
    if (!mouse_write(0xF4))
        return 0;

    g_present = 1;
    if (vga_mouse_supported())
        vga_mouse_center();
    return 1;
}

int mouse_present(void)
{
    return g_present || g_usb_present;
}

void mouse_inject_usb(int dx, int dy, unsigned buttons, int wheel)
{
    g_usb_present = 1;
    g_buttons = buttons & 0x07u;
    g_wheel += wheel;
    g_packets++;
    if (!(dx == 0 && dy == 0)) {
        g_delta_x += dx;
        g_delta_y += dy;
        vga_mouse_move(dx, dy);
    }
    if (vga_mouse_supported()) {
        int px, py;
        vga_mouse_get_pos(&px, &py);
        g_usb_x = px;
        g_usb_y = py;
        g_x = px;
        g_y = py;
    } else {
        g_usb_x += dx;
        g_usb_y += dy;
        g_x = g_usb_x;
        g_y = g_usb_y;
    }
}

int mouse_take_abs(int *x, int *y)
{
    if (!g_abs_pending)
        return 0;
    g_abs_pending = 0;
    if (x) *x = g_abs_x;
    if (y) *y = g_abs_y;
    return 1;
}

void mouse_inject_usb_abs(int x, int y, unsigned buttons, int wheel)
{
    int sw = 0, sh = 0;

    g_usb_present = 1;
    g_buttons = buttons & 0x07u;
    g_wheel += wheel;
    g_packets++;
    if (x < 0) x = 0;
    if (x > 32767) x = 32767;
    if (y < 0) y = 0;
    if (y > 32767) y = 32767;
    vga_mouse_get_size(&sw, &sh);
    if (sw > 0 && sh > 0) {
        g_abs_x = (x * (sw - 1)) / 32767;
        g_abs_y = (y * (sh - 1)) / 32767;
    } else {
        g_abs_x = x;
        g_abs_y = y;
    }
    g_abs_pending = 1;
    if (vga_mouse_supported())
        vga_mouse_set_pos(g_abs_x, g_abs_y);
    g_usb_x = g_abs_x;
    g_usb_y = g_abs_y;
    g_x = g_abs_x;
    g_y = g_abs_y;
}

unsigned mouse_packet_count(void)
{
    return g_packets;
}

void mouse_get_state(int *x, int *y, unsigned *buttons)
{
    if (vga_mouse_supported()) {
        int px, py;
        vga_mouse_get_pos(&px, &py);
        g_x = px;
        g_y = py;
    }
    if (x) *x = g_x;
    if (y) *y = g_y;
    if (buttons) *buttons = g_buttons;
}

int mouse_take_delta(int *dx, int *dy)
{
    int x = g_delta_x;
    int y = g_delta_y;
    g_delta_x = 0;
    g_delta_y = 0;
    if (dx) *dx = x;
    if (dy) *dy = y;
    return (x != 0 || y != 0) ? 1 : 0;
}
