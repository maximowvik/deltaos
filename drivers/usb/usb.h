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

/* Enumerated USB devices for diagnostics (`lsusb`). */
#define USB_DEVICE_UNKNOWN  0
#define USB_DEVICE_KEYBOARD 1
#define USB_DEVICE_HUB      2

typedef struct usb_device_info {
    unsigned addr;
    unsigned vendor;
    unsigned product;
    unsigned interface_class;
    unsigned kind;       /* USB_DEVICE_* */
    unsigned low_speed;
} usb_device_info_t;

int usb_device_count(void);
int usb_device_get(int index, usb_device_info_t *out);

/* External UHCI driver bridge: a user-space driver package claims the
 * controller (stopping the built-in polled UHCI) and feeds devices,
 * reports and key events back through syscalls. */
void usb_claim_external(void);
int usb_external_claimed(void);
int usb_external_add_device(unsigned addr, unsigned vendor, unsigned product,
                            unsigned interface_class, unsigned kind,
                            unsigned low_speed);
void usb_external_note_report(void);
void usb_external_note_key(void);

#endif /* DRIVERS_USB_USB_H */
