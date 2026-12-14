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

static int g_present;
static int g_packet_index;
static uint8_t g_packet[3];
static unsigned g_buttons;
static unsigned g_packets;
static int g_x, g_y;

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

    /* Overflow reports are discarded, but button changes still register. */
    if (!(flags & 0x40) && !(flags & 0x80))
        vga_mouse_move(dx, -dy);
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
    } else if (g_packet_index == 1) {
        g_packet[1] = byte;
        g_packet_index = 2;
    } else {
        g_packet[2] = byte;
        g_packet_index = 0;
        mouse_process_packet();
    }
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

int mouse_init(void)
{
    uint8_t config;
    g_present = 0;
    g_packet_index = 0;
    g_buttons = 0;
    g_packets = 0;
    g_x = 0;
    g_y = 0;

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
    return g_present;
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
