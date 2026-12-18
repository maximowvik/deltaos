#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/syscall.h"

static int hub_init(unsigned arg)
{
    struct sys_usb_dev_info dev;
    int count = delta_drv_usb_dev_count();
    unsigned hubs = 0, ports = 0;
    uint32_t phys = 0;
    uint8_t *buf;
    (void)arg;

    buf = (uint8_t *)delta_drv_dma_alloc(64u, &phys);
    for (int i = 0; i < count; i++) {
        if (!delta_drv_usb_dev_info((unsigned)i, &dev))
            continue;
        if (dev.kind != SYS_USB_KIND_HUB && dev.interface_class != 9u)
            continue;
        hubs++;
        if (buf) {
            struct sys_usb_xfer x;
            uint8_t *p = (uint8_t *)&x;
            uint8_t setup[8] = { 0xA0, 0x06, 0x00, 0x29, 0, 0, 7, 0 };
            unsigned k;
            for (k = 0; k < sizeof(x); k++) p[k] = 0;
            for (k = 0; k < 8; k++) x.setup[k] = setup[k];
            x.addr = dev.addr;
            x.ep = 0;
            x.type = SYS_USB_XFER_CONTROL;
            x.maxp = dev.maxp0 ? dev.maxp0 : 8u;
            x.low_speed = dev.low_speed;
            x.data_phys = phys;
            x.data_len = 7;
            x.data_in = 1;
            x.reserved = dev.reserved[0];
            x.timeout_ms = 500;
            if (delta_drv_usb_xfer(&x) >= 4 && buf[2] <= 8u)
                ports += buf[2];
        }
    }
    if (hubs)
        delta_serial_print("USB-HUB ready\n");
    else
        delta_serial_print("USB-HUB: no hubs present\n");
    (void)ports;
    return 0;
}

DELTA_DRIVER_REGISTER("usb-hub", "1.0.0", "generic", hub_init, 0);
