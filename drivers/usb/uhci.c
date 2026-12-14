/* Minimal USB 1.1 UHCI host-controller driver for DeltaOS.
 *
 * The implementation follows the Intel UHCI specification and uses the
 * same schedule layout ideas and register definitions as the BSD UHCI
 * driver (BSD-2-Clause, Copyright (c) 1998 The NetBSD Foundation, Inc.).
 * It runs in polled mode, which matches the rest of the kernel: there is
 * no IRQ handler.
 *
 * Supported device class: HID boot-protocol keyboard on a root port.
 */

#include <stdint.h>
#include <stddef.h>

#include "usb.h"
#include "usb_keyboard.h"
#include "drivers/bus/pci.h"
#include "kernel/timer.h"
#include "kernel/printk.h"

/* ------------------------------------------------------------------ */
/* UHCI register definitions (Intel UHCI 1.1 / BSD uhcireg.h)         */
/* ------------------------------------------------------------------ */
#define UHCI_CMD        0x00
#define UHCI_STS        0x02
#define UHCI_INTR       0x04
#define UHCI_FRNUM      0x06
#define UHCI_FLBASEADD  0x08
#define UHCI_SOF        0x0C
#define UHCI_PORTSC1    0x10
#define UHCI_PORTSC2    0x12

#define UHCI_CMD_RS       0x0001
#define UHCI_CMD_HCRESET  0x0002
#define UHCI_CMD_GRESET   0x0004
#define UHCI_CMD_MAXP     0x0080

#define UHCI_STS_ALLINTRS 0x003F
#define UHCI_STS_HCH      0x0020

#define UHCI_PORTSC_CCS   0x0001
#define UHCI_PORTSC_CSC   0x0002
#define UHCI_PORTSC_PE    0x0004
#define UHCI_PORTSC_PEDC  0x0008
#define UHCI_PORTSC_LS    0x0030
#define UHCI_PORTSC_PR    0x0200
#define UHCI_PORTSC_OCI   0x0400
#define UHCI_PORTSC_OCIC  0x0800
#define UHCI_PORTSC_SUSP  0x1000

/* UHCI link-pointer flags */
#define UHCI_PTR_T   0x00000001u
#define UHCI_PTR_TD  0x00000000u
#define UHCI_PTR_QH  0x00000002u

/* Queue head (16-byte aligned) */
struct uhci_qh {
    volatile uint32_t link;
    volatile uint32_t element;
} __attribute__((aligned(16)));

/* Transfer descriptor (16-byte aligned) */
struct uhci_td {
    volatile uint32_t link;
    volatile uint32_t status;
    volatile uint32_t token;
    volatile uint32_t buffer;
} __attribute__((aligned(16)));

#define UHCI_TD_ACTIVE     0x00800000u
#define UHCI_TD_STALLED    0x00400000u
#define UHCI_TD_DBUFFER    0x00200000u
#define UHCI_TD_BABBLE     0x00100000u
#define UHCI_TD_NAK        0x00080000u
#define UHCI_TD_CRCTO      0x00040000u
#define UHCI_TD_BITSTUFF   0x00020000u
#define UHCI_TD_SPD        0x20000000u
#define UHCI_TD_LS         0x04000000u
#define UHCI_TD_ERROR      (UHCI_TD_STALLED | UHCI_TD_DBUFFER | \
                            UHCI_TD_BABBLE | UHCI_TD_CRCTO | UHCI_TD_BITSTUFF)

#define UHCI_TD_PID_IN     0x00000069u
#define UHCI_TD_PID_OUT    0x000000E1u
#define UHCI_TD_PID_SETUP  0x0000002Du

#define UHCI_SET_DEVADDR(a) (((uint32_t)(a) & 0x7Fu) << 8)
#define UHCI_SET_ENDPT(e)   (((uint32_t)(e) & 0x0Fu) << 15)
#define UHCI_SET_DT(t)      (((uint32_t)(t) & 1u) << 19)

/* UHCI encodes (length - 1) in bits 31:21; 0x7FF means a zero-length
 * packet (used for the control status stage). */
static uint32_t uhci_td_len(unsigned len)
{
    return len ? (((uint32_t)(len - 1u)) << 21) : (0x7FFu << 21);
}

static void mem_copy(uint8_t *dst, const uint8_t *src, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        dst[i] = src[i];
}

static inline void outb(uint16_t port, uint8_t v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline void outw(uint16_t port, uint16_t v)
{
    __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(port));
}

static inline void outl(uint16_t port, uint32_t v)
{
    __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(port));
}

static inline uint16_t inw(uint16_t port)
{
    uint16_t v;
    __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void barrier(void)
{
    __asm__ volatile("mfence" ::: "memory");
}

static void usb_delay_ms(unsigned ms)
{
    uint32_t start = timer_get_ticks();
    while ((uint32_t)(timer_get_ticks() - start) < ms)
        __asm__ volatile("pause");
}

/* ------------------------------------------------------------------ */
/* Static DMA memory (identity-mapped physical == virtual)            */
/* ------------------------------------------------------------------ */
static uint32_t frame_list[1024] __attribute__((aligned(4096)));
static struct uhci_qh ctl_qh __attribute__((aligned(16)));
static struct uhci_qh kbd_qh __attribute__((aligned(16)));
static struct uhci_td ctl_tds[40] __attribute__((aligned(16)));
static struct uhci_td kbd_td __attribute__((aligned(16)));
static uint8_t kbd_buf[8] __attribute__((aligned(16)));
static uint8_t setup_buf[8] __attribute__((aligned(16)));

static uint16_t g_io;
static int g_controller_count;
static int g_uhci_ready;
static int g_kbd_attached;
static unsigned g_kbd_addr;
static unsigned g_kbd_ep;
static unsigned g_kbd_maxp;
static unsigned g_kbd_toggle;
static unsigned g_kbd_low_speed;

static uint32_t td_status_active(int in)
{
    return UHCI_TD_ACTIVE | (3u << 27) | 0x3FFu | (in ? UHCI_TD_SPD : 0);
}

static void uhci_write_td(struct uhci_td *td, uint32_t link, uint32_t status,
                          uint32_t token, uint32_t buffer)
{
    td->link = link;
    td->status = status;
    td->token = token;
    td->buffer = buffer;
}

/* ------------------------------------------------------------------ */
/* PCI discovery                                                      */
/* ------------------------------------------------------------------ */
static void uhci_pci_found(unsigned bus, unsigned device, unsigned function,
                           void *context)
{
    uint32_t bar0;
    uint16_t cmd;

    (void)context;
    if (g_uhci_ready)
        return;
    /* Base class 0C (serial bus), subclass 03 (USB), prog-if 00 (UHCI). */
    if (pci_config_read8(bus, device, function, 0x0B) != 0x0C ||
        pci_config_read8(bus, device, function, 0x0A) != 0x03 ||
        pci_config_read8(bus, device, function, 0x09) != 0x00)
        return;

    g_controller_count++;
    cmd = pci_config_read16(bus, device, function, 0x04);
    pci_config_write16(bus, device, function, 0x04,
                       (uint16_t)(cmd | 0x0005u)); /* I/O space + bus master */
    bar0 = pci_config_read32(bus, device, function, 0x20);
    if ((bar0 & 1u) == 0)
        return;
    g_io = (uint16_t)(bar0 & ~0x1Fu);
    if (!g_io)
        return;
    g_uhci_ready = 1;
}

/* ------------------------------------------------------------------ */
/* Root-port reset                                                    */
/* ------------------------------------------------------------------ */
static int uhci_reset_port(uint16_t port)
{
    uint16_t v;

    outw(port, UHCI_PORTSC_CSC | UHCI_PORTSC_PEDC | UHCI_PORTSC_OCIC);
    v = inw(port);
    if (!(v & UHCI_PORTSC_CCS))
        return 0;

    /* Start port reset and hold it for 50 ms. */
    outw(port, (uint16_t)((v & UHCI_PORTSC_LS) | UHCI_PORTSC_PR));
    usb_delay_ms(50);
    v = inw(port);
    /* Clear reset, enable the port and acknowledge change bits. Real
     * UHCI controllers set PE after reset, while QEMU (and some
     * hardware) require software to write PE explicitly. */
    outw(port, (uint16_t)((v & UHCI_PORTSC_LS) | UHCI_PORTSC_PE |
                          UHCI_PORTSC_CSC | UHCI_PORTSC_PEDC |
                          UHCI_PORTSC_OCIC));
    usb_delay_ms(10);

    for (unsigned i = 0; i < 200; i++) {
        v = inw(port);
        if ((v & UHCI_PORTSC_PE) && (v & UHCI_PORTSC_CCS))
            return 1;
        if (!(v & UHCI_PORTSC_CCS))
            return 0;
        usb_delay_ms(1);
    }
    return (inw(port) & UHCI_PORTSC_PE) != 0;
}

/* ------------------------------------------------------------------ */
/* Control transfer                                                   */
/* ------------------------------------------------------------------ */
static int uhci_control_transfer(unsigned addr, unsigned maxp, int low_speed,
                                 const uint8_t setup[8], uint8_t *data,
                                 unsigned len, int data_in)
{
    unsigned count = 0;
    unsigned max_packet = maxp ? maxp : 8;
    unsigned toggle;
    int status_in;

    if (!g_uhci_ready || count >= 40)
        return -1;

    mem_copy(setup_buf, setup, 8);

    /* SETUP stage: DATA0, 8 bytes. */
    uhci_write_td(&ctl_tds[count], 0,
                  td_status_active(0) | (low_speed ? UHCI_TD_LS : 0),
                  UHCI_TD_PID_SETUP | UHCI_SET_DEVADDR(addr) |
                  UHCI_SET_ENDPT(0) | UHCI_SET_DT(0) | uhci_td_len(8),
                  (uint32_t)(uintptr_t)setup_buf);
    count++;

    /* DATA stage: DATA1, alternating DATA0/DATA1 for each packet. */
    toggle = 1;
    if (len && data) {
        unsigned offset = 0;
        while (offset < len && count < 38) {
            unsigned chunk = len - offset;
            if (chunk > max_packet)
                chunk = max_packet;
            uint32_t pid = data_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT;
            uint32_t st = td_status_active(data_in);
            if (low_speed)
                st |= UHCI_TD_LS;
            uhci_write_td(&ctl_tds[count], 0, st,
                          pid | UHCI_SET_DEVADDR(addr) |
                          UHCI_SET_ENDPT(0) | UHCI_SET_DT(toggle) |
                          uhci_td_len(chunk),
                          (uint32_t)(uintptr_t)(data + offset));
            count++;
            offset += chunk;
            toggle ^= 1u;
        }
    }

    /* STATUS stage: opposite direction to the data stage, DATA1, zero
     * length. If there was no data stage, use IN. */
    status_in = (len && data) ? !data_in : 1;
    if (count >= 40)
        return -1;
    {
        uint32_t pid = status_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT;
        uint32_t st = td_status_active(status_in);
        if (low_speed)
            st |= UHCI_TD_LS;
        uhci_write_td(&ctl_tds[count], UHCI_PTR_T, st,
                      pid | UHCI_SET_DEVADDR(addr) | UHCI_SET_ENDPT(0) |
                      UHCI_SET_DT(1) | uhci_td_len(0), 0);
        count++;
    }

    /* Link all TDs; the last one is terminating. */
    for (unsigned i = 0; i + 1 < count; i++)
        ctl_tds[i].link = (uint32_t)(uintptr_t)&ctl_tds[i + 1];
    ctl_tds[count - 1].link = UHCI_PTR_T;
    barrier();

    ctl_qh.element = (uint32_t)(uintptr_t)&ctl_tds[0];
    barrier();

    {
        uint32_t start = timer_get_ticks();
        for (;;) {
            int all_done = 1;
            int error = 0;
            for (unsigned i = 0; i < count; i++) {
                uint32_t st = ctl_tds[i].status;
                if (st & UHCI_TD_ACTIVE)
                    all_done = 0;
                if (st & UHCI_TD_ERROR)
                    error = 1;
            }
            if (error || all_done)
                break;
            if ((uint32_t)(timer_get_ticks() - start) > 500) {
                ctl_qh.element = UHCI_PTR_T;
                barrier();
                return -1;
            }
            __asm__ volatile("pause");
        }
    }

    ctl_qh.element = UHCI_PTR_T;
    barrier();

    for (unsigned i = 0; i < count; i++)
        if (ctl_tds[i].status & UHCI_TD_ERROR)
            return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Enumerate one root-port device; return 1 if a boot keyboard found  */
/* ------------------------------------------------------------------ */
static int uhci_enumerate_port(uint16_t port, unsigned addr)
{
    uint8_t dev[18];
    uint8_t cfg[128];
    uint8_t req[8];
    unsigned maxp = 8;
    unsigned cfg_len;
    unsigned total;
    unsigned iface = 0;
    unsigned ep = 0;
    unsigned ep_maxp = 0;
    unsigned interval = 0;
    int kbd_iface = 0;
    int found = 0;
    int low_speed;

    low_speed = (inw(port) & UHCI_PORTSC_LS) == 0x10u;

    /* GET_DESCRIPTOR(Device), first 8 bytes, address 0. */
    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 8; req[7] = 0;
    if (uhci_control_transfer(0, 8, low_speed, req, dev, 8, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get device 8 failed\n");
        return 0;
    }
    if (dev[7] == 8 || dev[7] == 16 || dev[7] == 32 || dev[7] == 64)
        maxp = dev[7];

    /* SET_ADDRESS */
    req[0] = 0x00; req[1] = 0x05; req[2] = (uint8_t)addr; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (uhci_control_transfer(0, maxp, low_speed, req, NULL, 0, 0) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: set address failed\n");
        return 0;
    }
    usb_delay_ms(10);

    /* Full device descriptor. */
    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 18; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, dev, 18, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get device 18 failed\n");
        return 0;
    }

    /* Configuration descriptor header (9 bytes). */
    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x02;
    req[4] = 0; req[5] = 0; req[6] = 9; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, cfg, 9, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get config 9 failed\n");
        return 0;
    }
    total = (unsigned)cfg[2] | ((unsigned)cfg[3] << 8);
    if (total < 9 || total > sizeof(cfg)) {
        klog_print(KLOG_INFO, "[usb] enum: bad config length %u\n", total);
        return 0;
    }

    /* Read the complete configuration descriptor. */
    req[6] = (uint8_t)total;
    req[7] = (uint8_t)(total >> 8);
    if (uhci_control_transfer(addr, maxp, low_speed, req, cfg, total, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get config full failed\n");
        return 0;
    }
    cfg_len = total;

    for (unsigned off = 0; off + 2 <= cfg_len; ) {
        unsigned dlen = cfg[off];
        unsigned dtype = cfg[off + 1];
        if (dlen < 2 || off + dlen > cfg_len)
            break;
        if (dtype == 4) { /* interface */
            iface = cfg[off + 2];
            kbd_iface = (cfg[off + 5] == 3 && cfg[off + 6] == 1 &&
                         cfg[off + 7] == 1);
        } else if (dtype == 5 && kbd_iface) { /* endpoint */
            unsigned ep_addr = cfg[off + 2];
            unsigned attributes = cfg[off + 3];
            if ((ep_addr & 0x80u) != 0 &&
                (attributes & 0x03u) == 0x03u) {
                ep = ep_addr & 0x0Fu;
                ep_maxp = cfg[off + 4] | ((unsigned)cfg[off + 5] << 8);
                ep_maxp &= 0x7FFu;
                interval = cfg[off + 6];
                found = 1;
                (void)interval;
                break;
            }
        }
        off += dlen;
    }
    if (!found || !ep_maxp) {
        klog_print(KLOG_INFO, "[usb] enum: no HID boot keyboard iface (found=%d)\n",
                   found);
        return 0;
    }

    /* SET_CONFIGURATION */
    req[0] = 0x00; req[1] = 0x09; req[2] = cfg[5]; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, NULL, 0, 0) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: set config failed\n");
        return 0;
    }

    /* HID SET_PROTOCOL(boot) on the keyboard interface. */
    req[0] = 0x21; req[1] = 0x0B; req[2] = 0; req[3] = 0;
    req[4] = (uint8_t)iface; req[5] = 0; req[6] = 0; req[7] = 0;
    (void)uhci_control_transfer(addr, maxp, low_speed, req, NULL, 0, 0);

    g_kbd_addr = addr;
    g_kbd_ep = ep;
    g_kbd_maxp = ep_maxp > 8 ? 8 : ep_maxp;
    g_kbd_low_speed = (unsigned)low_speed;
    g_kbd_toggle = 0;
    g_kbd_attached = 1;

    for (unsigned i = 0; i < 8; i++)
        kbd_buf[i] = 0;
    kbd_td.link = UHCI_PTR_T;
    kbd_td.status = td_status_active(1) | (low_speed ? UHCI_TD_LS : 0);
    kbd_td.token = UHCI_TD_PID_IN | UHCI_SET_DEVADDR(addr) |
                   UHCI_SET_ENDPT(ep) | UHCI_SET_DT(0) |
                   uhci_td_len(8);
    kbd_td.buffer = (uint32_t)(uintptr_t)kbd_buf;
    barrier();
    kbd_qh.element = (uint32_t)(uintptr_t)&kbd_td;
    barrier();

    usb_keyboard_attach();
    return 1;
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */
void usb_init(void)
{
    uint16_t cmd;
    int found_kbd = 0;

    usb_keyboard_reset();
    g_controller_count = 0;
    g_uhci_ready = 0;
    g_kbd_attached = 0;
    g_kbd_addr = g_kbd_ep = g_kbd_maxp = 0;

    pci_enumerate(uhci_pci_found, NULL);
    if (!g_uhci_ready)
        return;

    /* Stop and reset the controller. */
    outw(g_io + UHCI_CMD, 0);
    usb_delay_ms(2);
    outw(g_io + UHCI_CMD, UHCI_CMD_GRESET);
    usb_delay_ms(10);
    outw(g_io + UHCI_CMD, 0);
    outw(g_io + UHCI_CMD, UHCI_CMD_HCRESET);
    for (unsigned i = 0; i < 1000; i++) {
        if (!(inw(g_io + UHCI_CMD) & UHCI_CMD_HCRESET))
            break;
        usb_delay_ms(1);
    }
    outw(g_io + UHCI_INTR, 0);
    outw(g_io + UHCI_STS, UHCI_STS_ALLINTRS);
    outw(g_io + UHCI_FRNUM, 0);
    outb(g_io + UHCI_SOF, 0x40);

    /* Idle schedule: frame list -> control QH -> keyboard QH -> T. */
    ctl_qh.link = ((uint32_t)(uintptr_t)&kbd_qh) | UHCI_PTR_QH;
    ctl_qh.element = UHCI_PTR_T;
    kbd_qh.link = UHCI_PTR_T;
    kbd_qh.element = UHCI_PTR_T;
    for (unsigned i = 0; i < 1024; i++)
        frame_list[i] = ((uint32_t)(uintptr_t)&ctl_qh) | UHCI_PTR_QH;
    barrier();

    outl(g_io + UHCI_FLBASEADD, (uint32_t)(uintptr_t)frame_list);
    outw(g_io + UHCI_CMD, UHCI_CMD_MAXP | UHCI_CMD_RS);
    usb_delay_ms(10);
    if (inw(g_io + UHCI_STS) & UHCI_STS_HCH)
        return;

    for (unsigned port = 0; port < 2; port++) {
        uint16_t portreg = (uint16_t)(g_io + (port ? UHCI_PORTSC2 : UHCI_PORTSC1));
        uint16_t ps = inw(portreg);
        if (!(ps & UHCI_PORTSC_CCS))
            continue;
        if (!uhci_reset_port(portreg)) {
            klog_print(KLOG_INFO, "[usb] port%d reset failed (sc=0x%x)\n",
                       port + 1, inw(portreg));
            continue;
        }
        if (!found_kbd && uhci_enumerate_port(portreg, port + 1))
            found_kbd = 1;
    }

    if (found_kbd) {
        klog_print(KLOG_INFO, "[usb] UHCI keyboard attached\n");
    } else {
        klog_print(KLOG_INFO, "[usb] UHCI controller ready, no boot keyboard\n");
    }
}

void usb_poll(void)
{
    uint32_t status, actual;
    uint8_t report[8];

    if (!g_uhci_ready || !g_kbd_attached)
        return;

    status = kbd_td.status;
    if (status & UHCI_TD_ACTIVE)
        return;

    if (!(status & UHCI_TD_ERROR)) {
        actual = ((status + 1u) & 0x3FFu);
        if (actual > 8)
            actual = 8;
        for (unsigned i = 0; i < 8; i++)
            report[i] = (i < actual) ? kbd_buf[i] : 0;
        usb_keyboard_report(report);
    }

    /* Re-arm the interrupt TD with the next data toggle. */
    for (unsigned i = 0; i < 8; i++)
        kbd_buf[i] = 0;
    g_kbd_toggle ^= 1u;
    kbd_td.status = td_status_active(1) |
                    (g_kbd_low_speed ? UHCI_TD_LS : 0);
    kbd_td.token = UHCI_TD_PID_IN | UHCI_SET_DEVADDR(g_kbd_addr) |
                   UHCI_SET_ENDPT(g_kbd_ep) |
                   UHCI_SET_DT(g_kbd_toggle) | uhci_td_len(8);
    kbd_td.link = UHCI_PTR_T;
    kbd_td.buffer = (uint32_t)(uintptr_t)kbd_buf;
    barrier();
    kbd_qh.element = (uint32_t)(uintptr_t)&kbd_td;
    barrier();
}

int usb_controller_count(void)
{
    return g_controller_count;
}

int usb_keyboard_present(void)
{
    return usb_keyboard_ready();
}

int usb_keyboard_poll_key(int *key, unsigned *mods)
{
    usb_poll();
    return usb_keyboard_get_key(key, mods);
}

unsigned usb_keyboard_reports(void)
{
    return usb_keyboard_report_count();
}

unsigned usb_keyboard_keystrokes(void)
{
    return usb_keyboard_keystroke_count();
}
