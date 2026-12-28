#ifndef DRIVERS_INPUT_MOUSE_MOUSE_H
#define DRIVERS_INPUT_MOUSE_MOUSE_H

#include <stdint.h>

#define MOUSE_BTN_LEFT   0x01u
#define MOUSE_BTN_RIGHT  0x02u
#define MOUSE_BTN_MIDDLE 0x04u

/* Polled PS/2 auxiliary-port mouse.  mouse_init() enables the aux port and
 * data reporting; mouse_poll() drains pending aux bytes.  Keyboard polling
 * also feeds aux bytes to the same decoder, so movement is not lost when a
 * caller only polls the unified keyboard API. */
int  mouse_init(void);
int  mouse_poll(void);
int  mouse_present(void);
unsigned mouse_packet_count(void);
void mouse_get_state(int *x, int *y, unsigned *buttons);

/* Return and clear accumulated relative movement since the last call.
 * Unlike the absolute position from mouse_get_state(), deltas are not
 * clamped by the legacy VGA framebuffer size, so the compositor can move
 * the pointer across displays larger than the initial VBE mode. */
int  mouse_take_delta(int *dx, int *dy);

/* Return and clear the accumulated wheel delta since the last call.
 * Positive = wheel up (scroll older), negative = wheel down. Requires an
 * IntelliMouse-compatible device (4-byte packets); otherwise always 0. */
int  mouse_take_wheel(void);

/* Called by the 8042 keyboard poller when it sees an AUX byte (status bit 5). */
void ps2_mouse_handle_byte(uint8_t byte);

/* Report from an external USB HID mouse driver. */
void mouse_inject_usb(int dx, int dy, unsigned buttons, int wheel);
/* Absolute report (USB tablet, x/y normalized 0..32767). */
void mouse_inject_usb_abs(int x, int y, unsigned buttons, int wheel);
int  mouse_take_abs(int *x, int *y);

#endif /* DRIVERS_INPUT_MOUSE_MOUSE_H */
