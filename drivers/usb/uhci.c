/* Minimal USB 1.1 UHCI host-controller driver for DeltaOS.
 *
 * The implementation follows the Intel UHCI specification and uses the
 * same schedule layout ideas and register definitions as the BSD UHCI
 * driver (BSD-2-Clause, Copyright (c) 1998 The NetBSD Foundation, Inc.).
 * It runs in polled mode, which matches the rest of the kernel: there is
 * no IRQ handler.
 *
 * Supported device classes: USB hubs (class 9) and HID boot-protocol
 * keyboards, both on root ports and behind hubs.
 */

#include <stdint.h>
#include <stddef.h>

#include "usb.h"
#include "usb_keyboard.h"
#include "drivers/bus/pci.h"
#include "kernel/timer.h"
#include "kernel/printk.h"
#include "kernel/physmem.h"
#include "kernel/syscall.h"
#include "kernel/usb_rpc.h"
#include "kernel/ipc.h"
#include "kernel/sched.h"
#include "kernel/usrdrv.h"
#include "kernel/process.h"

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

/* USB hub class requests and port status/change bits. */
#define USB_MAX_HUBS       4
#define USB_MAX_HUB_PORTS  8
#define USB_MAX_HUB_DEPTH  2
#define USB_DEV_NONE       0
#define USB_DEV_KEYBOARD   1
#define USB_DEV_HUB        2

#define USB_PORT_STAT_CONNECTION  0x0001u
#define USB_PORT_STAT_ENABLE      0x0002u
#define USB_PORT_STAT_RESET       0x0010u
#define USB_PORT_STAT_POWER       0x0100u
#define USB_PORT_STAT_LOW_SPEED   0x0200u
#define USB_PORT_CHANGE_CONNECTION 0x0001u
#define USB_PORT_CHANGE_RESET      0x0010u

#define USB_PORT_FEAT_ENABLE        1u
#define USB_PORT_FEAT_RESET         4u
#define USB_PORT_FEAT_POWER         8u
#define USB_PORT_FEAT_C_CONNECTION  16u
#define USB_PORT_FEAT_C_RESET       20u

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
    uint64_t flags;
    uint32_t start = timer_get_ticks();
    /* The tick counter is advanced by the timer IRQ. When this is reached
     * from a syscall (e.g. hub polling via SYS_POLL_KEY) interrupts are
     * masked, so briefly allow them while waiting, restoring the caller's
     * IF state afterwards. */
    __asm__ volatile("pushfq\n\tpopq %0" : "=&r"(flags));
    __asm__ volatile("sti" ::: "memory");
    while ((uint32_t)(timer_get_ticks() - start) < ms)
        __asm__ volatile("pause");
    __asm__ volatile("pushq %0\n\tpopfq" : : "r"(flags) : "memory", "cc");
}

/* ------------------------------------------------------------------ */
/* Static DMA memory (identity-mapped physical == virtual)            */
/* ------------------------------------------------------------------ */
/* The frame list is one 4 KiB page allocated from physmem; keeping it
 * off .bss leaves room for the kernel stack below 0x90000. */
static uint32_t *frame_list;
static struct uhci_qh ctl_qh __attribute__((aligned(16)));
static struct uhci_qh kbd_qh __attribute__((aligned(16)));
static struct uhci_td ctl_tds[40] __attribute__((aligned(16)));
static struct uhci_td kbd_td __attribute__((aligned(16)));
static uint8_t kbd_buf[8] __attribute__((aligned(16)));
static uint8_t setup_buf[8] __attribute__((aligned(16)));

static uint16_t g_io;
static int g_usb_initialized;
static int g_controller_count;
static int g_uhci_ready;
static int g_sys_claimed;
static int g_sys_kbd_present;
static unsigned g_sys_reports;
static unsigned g_sys_keystrokes;
static int g_kbd_attached;
static unsigned g_kbd_addr;
static unsigned g_kbd_ep;
static unsigned g_kbd_maxp;
static unsigned g_kbd_toggle;
static unsigned g_kbd_low_speed;

struct usb_hub {
    int present;
    unsigned addr;
    unsigned maxp;
    int low_speed;
    unsigned nports;
    unsigned depth;
    unsigned char port_used[USB_MAX_HUB_PORTS];
};

#define USB_MAX_DEVICES 64

static struct usb_device_info g_devices[USB_MAX_DEVICES];
static unsigned g_device_count;

static struct usb_hub g_hubs[USB_MAX_HUBS];
static unsigned g_hub_count;
static unsigned g_next_addr = 2;

static void usb_clear_device_info(struct usb_device_info *info);
static uint32_t g_next_hub_poll_tick;

/* External host controllers: id -> driver pid. Id 0 is built-in UHCI. */
static int g_hcd_pid[USB_RPC_MAX_HCD + 1];
static unsigned g_hcd_count;

static unsigned usb_alloc_addr(void)
{
    unsigned addr = g_next_addr++;
    if (g_next_addr > 127)
        g_next_addr = 2;
    return addr;
}

static void usb_record_device(unsigned addr, int low_speed,
                              const uint8_t dev[18],
                              unsigned interface_class, unsigned kind)
{
    struct usb_device_info *info;

    if (g_device_count >= USB_MAX_DEVICES)
        return;
    info = &g_devices[g_device_count++];
    usb_clear_device_info(info);
    info->addr = addr;
    info->vendor = (unsigned)dev[8] | ((unsigned)dev[9] << 8);
    info->product = (unsigned)dev[10] | ((unsigned)dev[11] << 8);
    info->interface_class = interface_class;
    info->kind = kind;
    info->low_speed = low_speed ? 1u : 0u;
    info->speed = low_speed ? 1u : 2u;
    info->device_class = dev[4];
    info->bcd_device = (unsigned)dev[12] | ((unsigned)dev[13] << 8);
}

/* User-space driver took over a host controller. The first claim stops
 * the built-in polled UHCI and clears its devices; further claims (OHCI,
 * EHCI, xHCI) only register another controller id. */
void usb_claim_external(void)
{
    g_sys_claimed = 1;
    g_uhci_ready = 0;
    g_kbd_attached = 0;
    g_hub_count = 0;
    g_device_count = 0;
    g_sys_kbd_present = 0;
    g_sys_reports = 0;
    g_sys_keystrokes = 0;
    g_controller_count = 0;
    g_hcd_count = 0;
    for (unsigned i = 0; i <= USB_RPC_MAX_HCD; i++)
        g_hcd_pid[i] = 0;
    g_next_addr = 2;
    usb_keyboard_reset();
}

static void usb_append_root_hub(unsigned hcd_id, unsigned kind)
{
    struct usb_device_info *info;

    if (g_device_count >= USB_MAX_DEVICES)
        return;
    info = &g_devices[g_device_count++];
    usb_clear_device_info(info);
    info->addr = 1u;
    info->vendor = 0x1d6bu;
    info->product = kind == 3u ? 0x0003u :
                    (kind == 2u ? 0x0002u : 0x0001u);
    info->interface_class = 9u;
    info->kind = USB_DEVICE_HUB;
    info->root_hub = 1u;
    info->hcd = hcd_id;
    info->speed = kind == 3u ? 4u : (kind == 2u ? 3u : 2u);
    info->low_speed = 0u;
}

static int usb_hcd_for_pid(int pid)
{
    for (unsigned i = 1; i <= g_hcd_count && i <= USB_RPC_MAX_HCD; i++)
        if (g_hcd_pid[i] == pid)
            return (int)i;
    return 0;
}

int usb_external_claim_hcd_kind(unsigned kind)
{
    int pid = proc_current_pid();
    int id;

    if (pid <= 0)
        return -1;
    if (!g_sys_claimed) {
        usb_claim_external();
        g_sys_claimed = 1;
    }
    id = usb_hcd_for_pid(pid);
    if (id > 0)
        return id;
    if (g_hcd_count >= USB_RPC_MAX_HCD)
        return -1;
    id = (int)++g_hcd_count;
    g_hcd_pid[id] = pid;
    g_controller_count++;
    usb_append_root_hub((unsigned)id, kind);
    return id;
}

int usb_external_claim_hcd(void)
{
    return usb_external_claim_hcd_kind(1u);
}

int usb_external_claimed(void)
{
    return g_sys_claimed;
}

static void usb_clear_device_info(struct usb_device_info *info)
{
    unsigned char *p = (unsigned char *)info;
    unsigned i;

    for (i = 0; i < sizeof(*info); i++)
        p[i] = 0;
}

static void usb_note_external_device(const struct usb_device_info *info)
{
    if (!info)
        return;
    if (info->kind == USB_DEVICE_KEYBOARD)
        g_sys_kbd_present = 1;
    if (info->kind == USB_DEVICE_HUB && g_hub_count < USB_MAX_HUBS)
        g_hub_count++;
}

int usb_external_add_device(unsigned addr, unsigned vendor, unsigned product,
                            unsigned interface_class, unsigned kind,
                            unsigned low_speed)
{
    struct usb_device_info *info;

    if (g_device_count >= USB_MAX_DEVICES)
        return 0;
    info = &g_devices[g_device_count++];
    usb_clear_device_info(info);
    info->addr = addr;
    info->vendor = vendor;
    info->product = product;
    info->interface_class = interface_class;
    info->kind = (kind <= USB_DEVICE_AUDIO) ? kind : USB_DEVICE_UNKNOWN;
    info->low_speed = low_speed ? 1u : 0u;
    info->speed = low_speed ? 1u : 2u;
    info->hcd = (unsigned)usb_hcd_for_pid(proc_current_pid());
    usb_note_external_device(info);
    return 1;
}

int usb_external_add_device2(const void *desc_raw)
{
    const struct sys_usb_dev_info *desc =
        (const struct sys_usb_dev_info *)desc_raw;
    struct usb_device_info *info;
    unsigned i;

    unsigned hcd;

    if (!desc)
        return 0;
    hcd = desc->reserved[0] ? desc->reserved[0] :
          (unsigned)usb_hcd_for_pid(proc_current_pid());
    /* Повторное появление того же интерфейса устройства (hot-plug)
     * обновляет запись. Ключ включает HCD и номер интерфейса, чтобы
     * составное устройство (storage+audio, kbd+mouse) не затирало свои
     * интерфейсы и устройства на разных контроллерах не сливались. */
    for (i = 0; i < g_device_count; i++) {
        if (g_devices[i].addr == desc->addr &&
            g_devices[i].hcd == hcd &&
            g_devices[i].interface_num == desc->interface_num &&
            g_devices[i].interface_class == desc->interface_class) {
            info = &g_devices[i];
            goto fill;
        }
    }
    if (g_device_count >= USB_MAX_DEVICES)
        return 0;
    info = &g_devices[g_device_count++];
fill:
    usb_clear_device_info(info);
    info->addr = desc->addr;
    info->vendor = desc->vendor;
    info->product = desc->product;
    info->interface_class = desc->interface_class;
    info->interface_subclass = desc->interface_subclass;
    info->interface_protocol = desc->interface_protocol;
    info->kind = desc->kind <= USB_DEVICE_AUDIO ? desc->kind : USB_DEVICE_UNKNOWN;
    info->low_speed = desc->low_speed ? 1u : 0u;
    info->speed = desc->reserved[1] ? desc->reserved[1] :
                  (desc->low_speed ? 1u : 2u);
    info->device_class = desc->device_class;
    info->bcd_device = desc->bcd_device;
    info->root_hub = desc->root_hub ? 1u : 0u;
    info->maxp0 = desc->maxp0;
    info->interface_num = desc->interface_num;
    info->ep_bulk_in = desc->ep_bulk_in;
    info->ep_bulk_out = desc->ep_bulk_out;
    info->bulk_in_maxp = desc->bulk_in_maxp;
    info->bulk_out_maxp = desc->bulk_out_maxp;
    info->ep_intr_in = desc->ep_intr_in;
    info->intr_in_maxp = desc->intr_in_maxp;
    info->ep_iso_out = desc->ep_iso_out;
    info->iso_out_maxp = desc->iso_out_maxp;
    info->hcd = hcd;
    (void)i;
    usb_note_external_device(info);
    return 1;
}

int usb_external_has_class(unsigned class_code)
{
    unsigned i;

    for (i = 0; i < g_device_count; i++) {
        if (g_devices[i].root_hub)
            continue;
        if (g_devices[i].interface_class == class_code)
            return 1;
    }
    return 0;
}

static uint32_t g_usb_rpc_seq = 1u;

int usb_bridge_xfer(const void *xfer_raw, uint32_t *actual_out)
{
    const struct sys_usb_xfer *x = (const struct sys_usb_xfer *)xfer_raw;
    struct sys_userdrv_info ui;
    usb_rpc_xfer_req_t req;
    usb_rpc_xfer_resp_t resp;
    ipc_msg_t msg;
    uint32_t seq, start;
    int target_pid;
    unsigned i;

    if (!x || !actual_out)
        return -1;
    target_pid = 0;
    if (x->reserved > 0 && x->reserved <= g_hcd_count)
        target_pid = g_hcd_pid[x->reserved];
    if (target_pid <= 0) {
        if (!usrdrv_info(USB_RPC_DRIVER_NAME, &ui) ||
            ui.state != USRDRV_STATE_RUNNING || ui.pid <= 0)
            return -1;
        target_pid = ui.pid;
    }
    for (i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    seq = g_usb_rpc_seq++;
    if (seq == 0)
        seq = g_usb_rpc_seq++;
    req.seq = seq;
    req.pid = (uint32_t)proc_current_pid();
    req.addr = x->addr;
    req.ep = x->ep;
    req.type = x->type;
    req.maxp = x->maxp;
    req.low_speed = x->low_speed;
    req.data_phys = x->data_phys;
    req.data_len = x->data_len;
    req.data_in = x->data_in;
    for (i = 0; i < 8; i++)
        req.setup[i] = x->setup[i];
    req.timeout_ms = x->timeout_ms ? x->timeout_ms : 1000u;
    if (ipc_mail_send(target_pid, USB_RPC_REQ_TYPE, &req, sizeof(req)) != 0)
        return -1;
    start = timer_get_ticks();
    for (;;) {
        if (ipc_mail_recv(proc_current_pid(), USB_RPC_RESP_TYPE, &msg) == 1 &&
            msg.len >= sizeof(resp)) {
            const usb_rpc_xfer_resp_t *r =
                (const usb_rpc_xfer_resp_t *)msg.data;
            if (r->seq == seq) {
                resp = *r;
                break;
            }
        }
        if ((uint32_t)(timer_get_ticks() - start) > 3000u)
            return -1;
        sched_yield();
    }
    if (resp.status < 0)
        return -1;
    *actual_out = resp.actual;
    return 0;
}

void usb_external_note_report(void)
{
    g_sys_reports++;
}

void usb_external_note_key(void)
{
    g_sys_keystrokes++;
}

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
/* USB hub class helpers                                             */
/* ------------------------------------------------------------------ */
static int usb_hub_get_port_status(unsigned addr, unsigned maxp, int low_speed,
                                   unsigned port, uint16_t *status,
                                   uint16_t *change)
{
    uint8_t req[8] = {0xA3, 0x00, 0, 0, 0, 0, 4, 0};
    uint8_t buf[4];

    if (!port || port > USB_MAX_HUB_PORTS)
        return -1;
    req[4] = (uint8_t)port;
    if (uhci_control_transfer(addr, maxp, low_speed, req, buf, 4, 1) != 0)
        return -1;
    *status = (uint16_t)(buf[0] | ((uint16_t)buf[1] << 8));
    *change = (uint16_t)(buf[2] | ((uint16_t)buf[3] << 8));
    return 0;
}

static int usb_hub_port_feature(unsigned addr, unsigned maxp, int low_speed,
                                unsigned port, unsigned feature, int set)
{
    uint8_t req[8];

    req[0] = 0x23; /* OUT, class, other (port) */
    req[1] = set ? 0x03 : 0x01;
    req[2] = (uint8_t)(feature & 0xFFu);
    req[3] = (uint8_t)(feature >> 8);
    req[4] = (uint8_t)port;
    req[5] = 0;
    req[6] = 0;
    req[7] = 0;
    return uhci_control_transfer(addr, maxp, low_speed, req, NULL, 0, 0);
}

static int usb_hub_get_descriptor(unsigned addr, unsigned maxp, int low_speed,
                                  uint8_t desc[7])
{
    uint8_t req[8] = {0xA0, 0x06, 0x00, 0x29, 0, 0, 7, 0};

    return uhci_control_transfer(addr, maxp, low_speed, req, desc, 7, 1);
}

static int usb_hub_reset_port(unsigned addr, unsigned maxp, int low_speed,
                              unsigned port, int *low_speed_out)
{
    uint16_t st = 0, ch = 0;

    if (usb_hub_get_port_status(addr, maxp, low_speed, port, &st, &ch) != 0)
        return 0;
    if (!(st & USB_PORT_STAT_CONNECTION))
        return 0;

    (void)usb_hub_port_feature(addr, maxp, low_speed, port,
                               USB_PORT_FEAT_C_CONNECTION, 0);
    if (usb_hub_port_feature(addr, maxp, low_speed, port,
                             USB_PORT_FEAT_RESET, 1) != 0)
        return 0;

    usb_delay_ms(50);
    for (unsigned i = 0; i < 100; i++) {
        if (usb_hub_get_port_status(addr, maxp, low_speed, port, &st, &ch) != 0)
            return 0;
        if ((st & USB_PORT_STAT_ENABLE) && (st & USB_PORT_STAT_CONNECTION))
            break;
        if (!(st & USB_PORT_STAT_CONNECTION))
            return 0;
        usb_delay_ms(2);
    }
    if (!(st & USB_PORT_STAT_ENABLE) || !(st & USB_PORT_STAT_CONNECTION))
        return 0;

    (void)usb_hub_port_feature(addr, maxp, low_speed, port,
                               USB_PORT_FEAT_C_RESET, 0);
    (void)usb_hub_port_feature(addr, maxp, low_speed, port,
                               USB_PORT_FEAT_C_CONNECTION, 0);
    if (usb_hub_get_port_status(addr, maxp, low_speed, port, &st, &ch) == 0)
        *low_speed_out = (st & USB_PORT_STAT_LOW_SPEED) != 0;
    else
        *low_speed_out = 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Enumerate a device at default address 0; returns USB_DEV_*         */
/* ------------------------------------------------------------------ */
static int usb_enumerate_device(unsigned addr, int low_speed,
                                unsigned *hub_nports_out,
                                unsigned *dev_maxp_out)
{
    uint8_t dev[18];
    uint8_t cfg[128];
    uint8_t hubdesc[7];
    uint8_t req[8];
    unsigned maxp = 8;
    unsigned cfg_len;
    unsigned total;
    unsigned iface = 0;
    unsigned iface_class = 0;
    unsigned ep = 0;
    unsigned ep_maxp = 0;
    int kbd_iface = 0;
    int hub_iface = 0;
    int found_kbd = 0;

    if (hub_nports_out)
        *hub_nports_out = 0;

    /* GET_DESCRIPTOR(Device), first 8 bytes, address 0. */
    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 8; req[7] = 0;
    if (uhci_control_transfer(0, 8, low_speed, req, dev, 8, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get device 8 failed\n");
        return USB_DEV_NONE;
    }
    if (dev[7] == 8 || dev[7] == 16 || dev[7] == 32 || dev[7] == 64)
        maxp = dev[7];

    /* SET_ADDRESS */
    req[0] = 0x00; req[1] = 0x05; req[2] = (uint8_t)addr; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (uhci_control_transfer(0, maxp, low_speed, req, NULL, 0, 0) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: set address failed\n");
        return USB_DEV_NONE;
    }
    usb_delay_ms(10);

    /* Full device descriptor. */
    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 18; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, dev, 18, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get device 18 failed\n");
        return USB_DEV_NONE;
    }

    /* Configuration descriptor header (9 bytes). */
    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x02;
    req[4] = 0; req[5] = 0; req[6] = 9; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, cfg, 9, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get config 9 failed\n");
        return USB_DEV_NONE;
    }
    total = (unsigned)cfg[2] | ((unsigned)cfg[3] << 8);
    if (total < 9 || total > sizeof(cfg)) {
        klog_print(KLOG_INFO, "[usb] enum: bad config length %u\n", total);
        return USB_DEV_NONE;
    }

    /* Read the complete configuration descriptor. */
    req[6] = (uint8_t)total;
    req[7] = (uint8_t)(total >> 8);
    if (uhci_control_transfer(addr, maxp, low_speed, req, cfg, total, 1) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: get config full failed\n");
        return USB_DEV_NONE;
    }
    cfg_len = total;

    for (unsigned off = 0; off + 2 <= cfg_len; ) {
        unsigned dlen = cfg[off];
        unsigned dtype = cfg[off + 1];
        if (dlen < 2 || off + dlen > cfg_len)
            break;
        if (dtype == 4) { /* interface */
            iface = cfg[off + 2];
            iface_class = cfg[off + 5];
            kbd_iface = (cfg[off + 5] == 3 && cfg[off + 6] == 1 &&
                         cfg[off + 7] == 1);
            hub_iface = (cfg[off + 5] == 9);
        } else if (dtype == 5 && kbd_iface) { /* endpoint */
            unsigned ep_addr = cfg[off + 2];
            unsigned attributes = cfg[off + 3];
            if ((ep_addr & 0x80u) != 0 &&
                (attributes & 0x03u) == 0x03u) {
                ep = ep_addr & 0x0Fu;
                ep_maxp = cfg[off + 4] | ((unsigned)cfg[off + 5] << 8);
                ep_maxp &= 0x7FFu;
                found_kbd = 1;
                break;
            }
        }
        off += dlen;
    }

    if (!found_kbd && !hub_iface) {
        klog_print(KLOG_INFO, "[usb] enum: unsupported interface (kbd=%d hub=%d)\n",
                   found_kbd, hub_iface);
        return USB_DEV_NONE;
    }

    /* SET_CONFIGURATION */
    req[0] = 0x00; req[1] = 0x09; req[2] = cfg[5]; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, NULL, 0, 0) != 0) {
        klog_print(KLOG_INFO, "[usb] enum: set config failed\n");
        return USB_DEV_NONE;
    }

    if (found_kbd && ep_maxp) {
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
        kbd_td.status = td_status_active(1) |
                        (low_speed ? UHCI_TD_LS : 0);
        kbd_td.token = UHCI_TD_PID_IN | UHCI_SET_DEVADDR(addr) |
                       UHCI_SET_ENDPT(ep) | UHCI_SET_DT(0) |
                       uhci_td_len(8);
        kbd_td.buffer = (uint32_t)(uintptr_t)kbd_buf;
        barrier();
        kbd_qh.element = (uint32_t)(uintptr_t)&kbd_td;
        barrier();

        usb_keyboard_attach();
        usb_record_device(addr, low_speed, dev, iface_class,
                          USB_DEVICE_KEYBOARD);
        if (dev_maxp_out)
            *dev_maxp_out = maxp;
        return USB_DEV_KEYBOARD;
    }

    if (hub_iface) {
        unsigned nports;
        unsigned wait_ms;

        if (usb_hub_get_descriptor(addr, maxp, low_speed, hubdesc) != 0) {
            klog_print(KLOG_INFO, "[usb] hub: get descriptor failed\n");
            return USB_DEV_NONE;
        }
        nports = hubdesc[2];
        if (nports == 0 || nports > USB_MAX_HUB_PORTS) {
            klog_print(KLOG_INFO, "[usb] hub: invalid port count %u\n", nports);
            return USB_DEV_NONE;
        }
        for (unsigned p = 1; p <= nports; p++)
            (void)usb_hub_port_feature(addr, maxp, low_speed, p,
                                       USB_PORT_FEAT_POWER, 1);
        wait_ms = (unsigned)hubdesc[5] * 2u + 10u;
        if (wait_ms > 500)
            wait_ms = 500;
        usb_delay_ms(wait_ms);

        usb_record_device(addr, low_speed, dev, iface_class, USB_DEVICE_HUB);
        if (dev_maxp_out)
            *dev_maxp_out = maxp;
        if (hub_nports_out)
            *hub_nports_out = nports;
        return USB_DEV_HUB;
    }
    return USB_DEV_NONE;
}

static void usb_hub_add(unsigned addr, unsigned maxp, int low_speed,
                        unsigned nports, unsigned depth);

static void usb_hub_scan(struct usb_hub *hub, unsigned depth)
{
    if (!hub || !hub->present)
        return;
    for (unsigned port = 1; port <= hub->nports; port++) {
        uint16_t st = 0, ch = 0;
        int low_speed = 0;
        unsigned addr, nports = 0, maxp = 0;
        int kind;

        if (usb_hub_get_port_status(hub->addr, hub->maxp, hub->low_speed,
                                    port, &st, &ch) != 0)
            continue;
        if (!(st & USB_PORT_STAT_CONNECTION)) {
            hub->port_used[port - 1] = 0;
            continue;
        }
        if (ch & USB_PORT_CHANGE_CONNECTION)
            (void)usb_hub_port_feature(hub->addr, hub->maxp,
                                       hub->low_speed, port,
                                       USB_PORT_FEAT_C_CONNECTION, 0);
        if (hub->port_used[port - 1])
            continue;

        if (!usb_hub_reset_port(hub->addr, hub->maxp, hub->low_speed,
                                port, &low_speed))
            continue;

        addr = usb_alloc_addr();
        kind = usb_enumerate_device(addr, low_speed, &nports, &maxp);
        if (kind == USB_DEV_NONE)
            continue;
        hub->port_used[port - 1] = 1;
        if (kind == USB_DEV_HUB && depth < USB_MAX_HUB_DEPTH)
            usb_hub_add(addr, maxp, low_speed, nports, depth + 1);
    }
}

static void usb_hub_add(unsigned addr, unsigned maxp, int low_speed,
                        unsigned nports, unsigned depth)
{
    struct usb_hub *hub;

    if (g_hub_count >= USB_MAX_HUBS || nports == 0 ||
        nports > USB_MAX_HUB_PORTS)
        return;
    hub = &g_hubs[g_hub_count++];
    hub->present = 1;
    hub->addr = addr;
    hub->maxp = maxp;
    hub->low_speed = low_speed;
    hub->nports = nports;
    hub->depth = depth;
    for (unsigned i = 0; i < USB_MAX_HUB_PORTS; i++)
        hub->port_used[i] = 0;
    klog_print(KLOG_INFO, "[usb] hub addr=%u ports=%u\n", addr, nports);
    usb_hub_scan(hub, depth);
}

static void usb_hubs_poll_due(void)
{
    uint32_t now;

    if (!g_hub_count)
        return;
    now = timer_get_ticks();
    if ((int32_t)(now - g_next_hub_poll_tick) < 0)
        return;
    g_next_hub_poll_tick = now + 250u;
    for (unsigned i = 0; i < g_hub_count; i++)
        if (g_hubs[i].present)
            usb_hub_scan(&g_hubs[i], g_hubs[i].depth);
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */
void usb_init(void)
{
    usb_keyboard_reset();
    g_usb_initialized = 0;
    g_controller_count = 0;
    g_uhci_ready = 0;
    g_kbd_attached = 0;
    g_kbd_addr = g_kbd_ep = g_kbd_maxp = 0;
    g_hub_count = 0;
    g_device_count = 0;
    for (unsigned i = 0; i < USB_MAX_DEVICES; i++) {
        g_devices[i].addr = 0;
        g_devices[i].vendor = 0;
        g_devices[i].product = 0;
        g_devices[i].interface_class = 0;
        g_devices[i].kind = USB_DEVICE_UNKNOWN;
        g_devices[i].low_speed = 0;
    }
    g_next_addr = 2;
    g_next_hub_poll_tick = timer_get_ticks() + 250u;

    if (!frame_list) {
        uint32_t page = alloc_pages(1);
        if (!page)
            return;
        frame_list = (uint32_t *)(uintptr_t)page;
    }
    g_usb_initialized = 1;

    pci_enumerate(uhci_pci_found, NULL);
    if (!g_uhci_ready)
        return;
    usb_append_root_hub(0u, 1u);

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
        int low_speed;
        unsigned addr, nports = 0, maxp = 0;
        int kind;

        if (!(ps & UHCI_PORTSC_CCS))
            continue;
        if (!uhci_reset_port(portreg)) {
            klog_print(KLOG_INFO, "[usb] port%d reset failed (sc=0x%x)\n",
                       port + 1, inw(portreg));
            continue;
        }
        low_speed = (inw(portreg) & UHCI_PORTSC_LS) == 0x10u;
        addr = usb_alloc_addr();
        kind = usb_enumerate_device(addr, low_speed, &nports, &maxp);
        if (kind == USB_DEV_HUB && nports)
            usb_hub_add(addr, maxp, low_speed, nports, 0);
    }

    if (usb_keyboard_ready()) {
        klog_print(KLOG_INFO, "[usb] UHCI keyboard attached\n");
    } else {
        klog_print(KLOG_INFO, "[usb] UHCI controller ready, no boot keyboard\n");
    }
}

void usb_poll(void)
{
    uint32_t status, actual;
    uint8_t report[8];

    if (g_sys_claimed || !g_uhci_ready)
        return;
    usb_hubs_poll_due();
    if (!g_kbd_attached)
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

int usb_ready(void)
{
    return g_usb_initialized;
}

int usb_controller_count(void)
{
    return g_controller_count;
}

int usb_keyboard_present(void)
{
    if (g_sys_claimed)
        return g_sys_kbd_present;
    return usb_keyboard_ready();
}

int usb_keyboard_poll_key(int *key, unsigned *mods)
{
    if (g_sys_claimed)
        return 0;
    usb_poll();
    usb_keyboard_poll_repeat();
    return usb_keyboard_get_key(key, mods);
}

unsigned usb_hub_count(void)
{
    return (unsigned)g_hub_count;
}

unsigned usb_keyboard_reports(void)
{
    if (g_sys_claimed)
        return g_sys_reports;
    return usb_keyboard_report_count();
}

unsigned usb_keyboard_keystrokes(void)
{
    if (g_sys_claimed)
        return g_sys_keystrokes;
    return usb_keyboard_keystroke_count();
}

int usb_device_count(void)
{
    return (int)g_device_count;
}

int usb_device_get(int index, usb_device_info_t *out)
{
    if (!out || index < 0 || (unsigned)index >= g_device_count)
        return 0;
    *out = g_devices[index];
    return 1;
}
