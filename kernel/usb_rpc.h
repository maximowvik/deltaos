#ifndef DELTA_USB_RPC_H
#define DELTA_USB_RPC_H

#include <stdint.h>

/* kernel/usb_rpc.h — RPC между ядром и внешними USB HCD (usb-uhci,
 * usb-ohci, usb-ehci, usb-xhci). Классовые драйверы (usb-mouse,
 * usb-storage, usb-audio, usb-hub) выполняют control/bulk/interrupt/
 * isochronous-передачи через SYS_DRV_USB_XFER; ядро пересылает запрос
 * тому HCD, которому принадлежит устройство (sys_usb_xfer.reserved и
 * sys_usb_dev_info.reserved[0] — id контроллера). */

#define USB_RPC_REQ_TYPE        0x55534201u
#define USB_RPC_RESP_TYPE       0x55534202u

#define USB_RPC_DRIVER_NAME     "usb-uhci" /* legacy fallback */
#define USB_RPC_MAX_HCD         8u

#define USB_RPC_XFER_CONTROL    0u
#define USB_RPC_XFER_BULK       1u
#define USB_RPC_XFER_INTR       2u
#define USB_RPC_XFER_ISO        3u

#define USB_RPC_MAX_MSGS        8u

typedef struct usb_rpc_xfer_req {
    uint32_t seq;
    uint32_t pid;
    uint32_t addr;
    uint32_t ep;
    uint32_t type;
    uint32_t maxp;
    uint32_t low_speed;
    uint32_t data_phys;
    uint32_t data_len;
    int32_t  data_in;
    uint8_t  setup[8];
    uint32_t timeout_ms;
} usb_rpc_xfer_req_t;

typedef struct usb_rpc_xfer_resp {
    uint32_t seq;
    int32_t  status;
    uint32_t actual;
    uint32_t reserved;
} usb_rpc_xfer_resp_t;

#endif /* DELTA_USB_RPC_H */
