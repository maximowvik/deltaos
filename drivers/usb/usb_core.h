#ifndef DRIVERS_USB_USB_CORE_H
#define DRIVERS_USB_USB_CORE_H

#include <stdint.h>

#include "kernel/syscall.h"

/* Shared user-space USB core for external HCD packages (OHCI/EHCI/xHCI).
 * It performs standard control enumeration, hub tree scanning and HID
 * boot-keyboard decoding on top of a synchronous HCD transfer callback.
 * The layout mirrors Linux drivers/usb/core (message.c/hub.c/usbhid). */

#define USB_CORE_SPEED_LOW     1u
#define USB_CORE_SPEED_FULL    2u
#define USB_CORE_SPEED_HIGH    3u
#define USB_CORE_SPEED_SUPER   4u

typedef int (*usb_core_xfer_fn)(unsigned addr, unsigned ep, unsigned maxp,
                                unsigned speed, const uint8_t setup[8],
                                unsigned type, uint32_t data_phys,
                                unsigned len, int data_in,
                                uint32_t timeout_ms, uint32_t *actual);

void usb_core_bind(unsigned hcd_id, const char *name, usb_core_xfer_fn xfer);
void usb_core_reset_devices(void);
void usb_core_service(void);

unsigned usb_core_alloc_addr(void);
int usb_core_control(unsigned addr, unsigned maxp, unsigned speed,
                     const uint8_t setup[8], void *data, unsigned len,
                     int data_in);
int usb_core_enumerate(unsigned addr, unsigned speed,
                       unsigned *hub_nports_out, unsigned *dev_maxp_out);
void usb_core_add_hub(unsigned addr, unsigned maxp, unsigned speed,
                      unsigned nports, unsigned depth);

int usb_core_keyboard_attached(void);
unsigned usb_core_keyboard_polls(void);

#endif /* DRIVERS_USB_USB_CORE_H */
