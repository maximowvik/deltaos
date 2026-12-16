#ifndef DRIVERS_USB_USB_H
#define DRIVERS_USB_USB_H

#include <stdint.h>

/* Minimal USB 1.1 UHCI host driver with HID boot-keyboard support.
 * The driver is polled (no interrupts required) and feeds the same
 * key/modifier events as the PS/2 keyboard. */

void usb_init(void);
void usb_poll(void);
int usb_ready(void);
int usb_controller_count(void);
unsigned usb_hub_count(void);
int usb_keyboard_present(void);
int usb_keyboard_poll_key(int *key, unsigned *mods);
unsigned usb_keyboard_reports(void);
unsigned usb_keyboard_keystrokes(void);

#endif /* DRIVERS_USB_USB_H */
