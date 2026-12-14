#ifndef DRIVERS_USB_USB_KEYBOARD_H
#define DRIVERS_USB_USB_KEYBOARD_H

#include <stdint.h>

void usb_keyboard_reset(void);
void usb_keyboard_attach(void);
int usb_keyboard_ready(void);
void usb_keyboard_report(const uint8_t report[8]);
void usb_keyboard_poll_repeat(void);
int usb_keyboard_get_key(int *key, unsigned *mods);
unsigned usb_keyboard_report_count(void);
unsigned usb_keyboard_keystroke_count(void);

#endif /* DRIVERS_USB_USB_KEYBOARD_H */
