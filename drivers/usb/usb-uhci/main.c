/* External USB 1.1 UHCI driver package for DeltaOS.
 *
 * This is the kernel's polled UHCI driver + HID boot-keyboard decoder
 * moved out of the kernel into a user-space driver package, structured
 * like Linux's uhci-hcd/usbhid: it owns the PCI controller through the
 * SYS_DRV_* hardware-access syscalls, builds the frame list and QH/TD
 * schedule in DMA memory, walks the hub tree and decodes HID keyboard
 * reports. Decoded key events are fed back through SYS_DRV_USB_KEY_EVENT
 * into the kernel keyboard queue; enumerated devices are published via
 * SYS_DRV_USB_DEVICE_ADD for `lsusb`.
 */
#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/usb_rpc.h"
#include "kernel/syscall.h"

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

#define USB_MAX_HUBS       4
#define USB_MAX_HUB_PORTS  8
#define USB_MAX_HUB_DEPTH  2
#define USB_DEV_NONE       0
#define USB_DEV_KEYBOARD   1
#define USB_DEV_HUB        2
#define USB_DEV_MOUSE      3
#define USB_DEV_STORAGE    4
#define USB_DEV_AUDIO      5
#define USB_DEV_UNKNOWN    6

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

#define UHCI_PTR_T   0x00000001u
#define UHCI_PTR_TD  0x00000000u
#define UHCI_PTR_QH  0x00000002u

struct uhci_qh {
    volatile uint32_t link;
    volatile uint32_t element;
} __attribute__((aligned(16)));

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

/* Linux HID modifier bits. */
#define HID_MOD_LCTRL  0x01
#define HID_MOD_LSHIFT 0x02
#define HID_MOD_RCTRL  0x10
#define HID_MOD_RSHIFT 0x20

static uint32_t td_len(unsigned len)
{
    return len ? (((uint32_t)(len - 1u)) << 21) : (0x7FFu << 21);
}

static uint32_t td_status_active(int in)
{
    return UHCI_TD_ACTIVE | (3u << 27) | 0x3FFu | (in ? UHCI_TD_SPD : 0);
}

static void mem_copy(uint8_t *dst, const uint8_t *src, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        dst[i] = src[i];
}

static void barrier(void)
{
    __asm__ volatile("mfence" ::: "memory");
}

/* ------------------------------------------------------------------ */
/* Port I/O through the driver syscall bridge                         */
/* ------------------------------------------------------------------ */
static uint16_t g_io;

static void io_w8(uint16_t port, uint8_t v)
{
    (void)delta_drv_io_write(port, 1, v);
}

static void io_w16(uint16_t port, uint16_t v)
{
    (void)delta_drv_io_write(port, 2, v);
}

static void io_w32(uint16_t port, uint32_t v)
{
    (void)delta_drv_io_write(port, 4, v);
}

static uint16_t io_r16(uint16_t port)
{
    return (uint16_t)(delta_drv_io_read(port, 2) & 0xFFFFu);
}

static void drv_delay_ms(unsigned ms)
{
    uint32_t start = delta_uptime_ms();
    while ((uint32_t)(delta_uptime_ms() - start) < ms)
        delta_sleep(1);
}

/* ------------------------------------------------------------------ */
/* DMA schedule (identity-mapped: user virt == physical)              */
/* ------------------------------------------------------------------ */
#define ARENA_CTL_TDS 96

struct usb_arena {
    uint32_t frame_list[1024];
    struct uhci_qh ctl_qh;
    struct uhci_qh kbd_qh;
    struct uhci_td ctl_tds[ARENA_CTL_TDS];
    struct uhci_td kbd_td;
    uint8_t kbd_buf[8];
    uint8_t setup_buf[8];
    uint8_t data_buf[160];
} __attribute__((aligned(16)));

static struct usb_arena *g_arena;
static uint32_t g_dma_phys;
static int g_uhci_ready;
static unsigned g_hcd_id;

/* DMA memory is mapped into the driver's address space at g_arena while
 * the physical page block (contiguous) starts at g_dma_phys; UHCI
 * descriptors must reference physical addresses. */
static uint32_t v2p(const void *p)
{
    return (uint32_t)((uintptr_t)p - (uintptr_t)g_arena + g_dma_phys);
}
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

static struct usb_hub g_hubs[USB_MAX_HUBS];
static unsigned g_hub_count;
static unsigned g_next_addr = 2;
static uint32_t g_next_hub_poll_tick;
static uint32_t g_next_root_poll_tick;
static unsigned char g_root_used[2];

/* HID keyboard state */
static unsigned char g_old_keys[6];
static int g_caps_lock;
static int g_num_lock;
static unsigned g_current_mods;
static unsigned g_repeat_usage;
static int g_repeat_active;
static uint32_t g_repeat_next_tick;

static unsigned usb_alloc_addr(void)
{
    unsigned addr = g_next_addr++;
    if (g_next_addr > 127)
        g_next_addr = 2;
    return addr;
}

static void td_write(struct uhci_td *td, uint32_t link, uint32_t status,
                     uint32_t token, uint32_t buffer)
{
    td->link = link;
    td->status = status;
    td->token = token;
    td->buffer = buffer;
}

/* ------------------------------------------------------------------ */
/* Root-port reset                                                    */
/* ------------------------------------------------------------------ */
static int uhci_reset_port(uint16_t port)
{
    uint16_t v;

    io_w16(port, (uint16_t)(UHCI_PORTSC_CSC | UHCI_PORTSC_PEDC |
                            UHCI_PORTSC_OCIC));
    v = io_r16(port);
    if (!(v & UHCI_PORTSC_CCS))
        return 0;

    io_w16(port, (uint16_t)((v & UHCI_PORTSC_LS) | UHCI_PORTSC_PR));
    drv_delay_ms(50);
    v = io_r16(port);
    io_w16(port, (uint16_t)((v & UHCI_PORTSC_LS) | UHCI_PORTSC_PE |
                            UHCI_PORTSC_CSC | UHCI_PORTSC_PEDC |
                            UHCI_PORTSC_OCIC));
    drv_delay_ms(10);

    for (unsigned i = 0; i < 200; i++) {
        v = io_r16(port);
        if ((v & UHCI_PORTSC_PE) && (v & UHCI_PORTSC_CCS))
            return 1;
        if (!(v & UHCI_PORTSC_CCS))
            return 0;
        drv_delay_ms(1);
    }
    return (io_r16(port) & UHCI_PORTSC_PE) != 0;
}

/* ------------------------------------------------------------------ */
/* Control transfer                                                   */
/* ------------------------------------------------------------------ */
static int uhci_control_transfer(unsigned addr, unsigned maxp, int low_speed,
                                 const uint8_t setup[8], uint8_t *data,
                                 unsigned len, int data_in)
{
    struct usb_arena *a = g_arena;
    unsigned count = 0;
    unsigned max_packet = maxp ? maxp : 8;
    unsigned toggle;
    int status_in;

    if (!g_uhci_ready || !a)
        return -1;
    if (len > sizeof(a->data_buf))
        return -1;

    mem_copy(a->setup_buf, setup, 8);
    if (len && data && !data_in)
        mem_copy(a->data_buf, data, len);

    td_write(&a->ctl_tds[count], 0,
             td_status_active(0) | (low_speed ? UHCI_TD_LS : 0),
             UHCI_TD_PID_SETUP | UHCI_SET_DEVADDR(addr) |
             UHCI_SET_ENDPT(0) | UHCI_SET_DT(0) | td_len(8),
             v2p(a->setup_buf));
    count++;

    toggle = 1;
    if (len && data) {
        unsigned offset = 0;
        while (offset < len && count < 38) {
            unsigned chunk = len - offset;
            uint32_t pid;
            uint32_t st;
            if (chunk > max_packet)
                chunk = max_packet;
            pid = data_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT;
            st = td_status_active(data_in);
            if (low_speed)
                st |= UHCI_TD_LS;
            td_write(&a->ctl_tds[count], 0, st,
                     pid | UHCI_SET_DEVADDR(addr) |
                     UHCI_SET_ENDPT(0) | UHCI_SET_DT(toggle) |
                     td_len(chunk),
                     v2p(a->data_buf + offset));
            count++;
            offset += chunk;
            toggle ^= 1u;
        }
    }

    status_in = (len && data) ? !data_in : 1;
    if (count >= ARENA_CTL_TDS)
        return -1;
    {
        uint32_t pid = status_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT;
        uint32_t st = td_status_active(status_in);
        if (low_speed)
            st |= UHCI_TD_LS;
        td_write(&a->ctl_tds[count], UHCI_PTR_T, st,
                 pid | UHCI_SET_DEVADDR(addr) | UHCI_SET_ENDPT(0) |
                 UHCI_SET_DT(1) | td_len(0), 0);
        count++;
    }

    for (unsigned i = 0; i + 1 < count; i++)
        a->ctl_tds[i].link = v2p(&a->ctl_tds[i + 1]);
    a->ctl_tds[count - 1].link = UHCI_PTR_T;
    barrier();

    a->ctl_qh.element = v2p(&a->ctl_tds[0]);
    barrier();

    {
        uint32_t start = delta_uptime_ms();
        unsigned spin = 0;
        for (;;) {
            int all_done = 1;
            int error = 0;
            for (unsigned i = 0; i < count; i++) {
                uint32_t st = a->ctl_tds[i].status;
                if (st & UHCI_TD_ACTIVE)
                    all_done = 0;
                if (st & UHCI_TD_ERROR)
                    error = 1;
            }
            if (error || all_done)
                break;
            if ((++spin & 0x3FFu) == 0 &&
                (uint32_t)(delta_uptime_ms() - start) > 500) {
                a->ctl_qh.element = UHCI_PTR_T;
                barrier();
                return -1;
            }
            __asm__ volatile("pause");
        }
    }

    a->ctl_qh.element = UHCI_PTR_T;
    barrier();

    for (unsigned i = 0; i < count; i++)
        if (a->ctl_tds[i].status & UHCI_TD_ERROR)
            return -1;
    if (len && data && data_in)
        mem_copy(data, a->data_buf, len);
    return 0;
}

/* Generic synchronous transfer for class drivers through USB RPC.
 * Data buffers belong to the caller and are addressed by physical DMA
 * address, so no copy is needed; control setup packets live in the arena. */
static int uhci_xfer_phys(unsigned addr, unsigned ep, unsigned maxp,
                          int low_speed, const uint8_t setup[8],
                          unsigned type, uint32_t data_phys, unsigned len,
                          int data_in, uint32_t timeout_ms, uint32_t *actual)
{
    struct usb_arena *a = g_arena;
    unsigned count = 0;
    unsigned chunk_max;
    unsigned offset = 0;
    unsigned toggle = 0;
    uint32_t pid;
    uint32_t start;
    unsigned i;
    int status_in;

    if (actual)
        *actual = 0;
    if (!g_uhci_ready || !a || len > 4096u)
        return -1;
    chunk_max = maxp ? maxp : 8u;
    if (chunk_max > 1023u)
        chunk_max = 1023u;
    if (timeout_ms == 0)
        timeout_ms = 1000u;

    if (type == USB_RPC_XFER_CONTROL) {
        for (i = 0; i < 8; i++)
            a->setup_buf[i] = setup ? setup[i] : 0;
        if (count >= ARENA_CTL_TDS)
            return -1;
        td_write(&a->ctl_tds[count++], 0,
                 td_status_active(0) | (low_speed ? UHCI_TD_LS : 0),
                 UHCI_TD_PID_SETUP | UHCI_SET_DEVADDR(addr) |
                 UHCI_SET_ENDPT(0) | UHCI_SET_DT(0) | td_len(8),
                 v2p(a->setup_buf));
        toggle = 1;
        while (offset < len && data_phys && count + 2 < ARENA_CTL_TDS) {
            unsigned chunk = len - offset;
            uint32_t st;
            if (chunk > chunk_max)
                chunk = chunk_max;
            pid = data_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT;
            st = td_status_active(data_in);
            if (low_speed)
                st |= UHCI_TD_LS;
            td_write(&a->ctl_tds[count++], 0, st,
                     pid | UHCI_SET_DEVADDR(addr) | UHCI_SET_ENDPT(0) |
                     UHCI_SET_DT(toggle) | td_len(chunk),
                     data_phys + offset);
            offset += chunk;
            toggle ^= 1u;
        }
        status_in = (len && data_phys) ? !data_in : 1;
        pid = status_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT;
        {
            uint32_t st = td_status_active(status_in);
            if (low_speed)
                st |= UHCI_TD_LS;
            if (count >= ARENA_CTL_TDS)
                return -1;
            td_write(&a->ctl_tds[count++], UHCI_PTR_T, st,
                     pid | UHCI_SET_DEVADDR(addr) | UHCI_SET_ENDPT(0) |
                     UHCI_SET_DT(1) | td_len(0), 0);
        }
    } else {
        /* Bulk, interrupt and isochronous share the TD layout; for an
         * interrupt endpoint a timeout means "no data" (NAK). */
        pid = (ep & 0x80u) ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT;
        offset = 0;
        while ((offset < len || len == 0) && count < ARENA_CTL_TDS - 1) {
            unsigned chunk = len - offset;
            uint32_t st;
            if (chunk > chunk_max)
                chunk = chunk_max;
            st = td_status_active((ep & 0x80u) != 0);
            if (low_speed)
                st |= UHCI_TD_LS;
            td_write(&a->ctl_tds[count++], 0, st,
                     pid | UHCI_SET_DEVADDR(addr) |
                     UHCI_SET_ENDPT(ep & 0x0Fu) |
                     UHCI_SET_DT(toggle) |
                     td_len(chunk ? chunk : 0),
                     chunk && data_phys ? data_phys + offset : 0);
            toggle ^= 1u;
            offset += chunk;
            if (len == 0)
                break;
        }
        if (count)
            a->ctl_tds[count - 1].link = UHCI_PTR_T;
        else
            return -1;
    }

    for (i = 0; i + 1 < count; i++)
        a->ctl_tds[i].link = v2p(&a->ctl_tds[i + 1]);
    if (type == USB_RPC_XFER_CONTROL)
        a->ctl_tds[count - 1].link = UHCI_PTR_T;
    barrier();
    a->ctl_qh.element = v2p(&a->ctl_tds[0]);
    barrier();

    start = delta_uptime_ms();
    for (;;) {
        int done = 1;
        int error = 0;
        for (i = 0; i < count; i++) {
            uint32_t st = a->ctl_tds[i].status;
            if (st & UHCI_TD_ACTIVE)
                done = 0;
            if (st & (UHCI_TD_STALLED | UHCI_TD_DBUFFER |
                      UHCI_TD_BABBLE | UHCI_TD_CRCTO | UHCI_TD_BITSTUFF))
                error = 1;
        }
        if (error)
            break;
        if (done)
            break;
        if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms) {
            a->ctl_qh.element = UHCI_PTR_T;
            barrier();
            return (type == USB_RPC_XFER_INTR) ? 0 : -1;
        }
        __asm__ volatile("pause");
    }
    {
        uint32_t st = a->ctl_tds[0].status;
        if (type != USB_RPC_XFER_CONTROL && (st & UHCI_TD_NAK)) {
            a->ctl_qh.element = UHCI_PTR_T;
            barrier();
            return 0;
        }
        if (st & (UHCI_TD_STALLED | UHCI_TD_DBUFFER |
                  UHCI_TD_BABBLE | UHCI_TD_CRCTO | UHCI_TD_BITSTUFF)) {
            a->ctl_qh.element = UHCI_PTR_T;
            barrier();
            return -1;
        }
    }
    a->ctl_qh.element = UHCI_PTR_T;
    barrier();
    if (actual && count) {
        uint32_t st = a->ctl_tds[count - 1].status;
        if (type == USB_RPC_XFER_CONTROL && len && data_phys) {
            /* Sum completed payload TDs (skip setup and status). */
            uint32_t total = 0;
            for (i = 1; i + 1 < count; i++) {
                if (!(a->ctl_tds[i].status & UHCI_TD_ACTIVE))
                    total += ((a->ctl_tds[i].status + 1u) & 0x3FFu);
            }
            *actual = total;
        } else if (type == USB_RPC_XFER_BULK ||
                   type == USB_RPC_XFER_INTR ||
                   type == USB_RPC_XFER_ISO) {
            uint32_t total = 0;
            for (i = 0; i < count; i++) {
                if (!(a->ctl_tds[i].status & UHCI_TD_ACTIVE))
                    total += ((a->ctl_tds[i].status + 1u) & 0x3FFu);
            }
            *actual = total > len ? len : total;
        } else if (type == USB_RPC_XFER_CONTROL) {
            (void)st;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* HID boot-keyboard decoder (port of drivers/usb/usb_keyboard.c)     */
/* ------------------------------------------------------------------ */
static const char hid_ascii[0x66] = {
    [0x04] = 'a', [0x05] = 'b', [0x06] = 'c', [0x07] = 'd',
    [0x08] = 'e', [0x09] = 'f', [0x0A] = 'g', [0x0B] = 'h',
    [0x0C] = 'i', [0x0D] = 'j', [0x0E] = 'k', [0x0F] = 'l',
    [0x10] = 'm', [0x11] = 'n', [0x12] = 'o', [0x13] = 'p',
    [0x14] = 'q', [0x15] = 'r', [0x16] = 's', [0x17] = 't',
    [0x18] = 'u', [0x19] = 'v', [0x1A] = 'w', [0x1B] = 'x',
    [0x1C] = 'y', [0x1D] = 'z',
    [0x1E] = '1', [0x1F] = '2', [0x20] = '3', [0x21] = '4',
    [0x22] = '5', [0x23] = '6', [0x24] = '7', [0x25] = '8',
    [0x26] = '9', [0x27] = '0',
    [0x28] = '\r', [0x29] = 27, [0x2A] = '\b', [0x2B] = '\t',
    [0x2C] = ' ', [0x2D] = '-', [0x2E] = '=', [0x2F] = '[',
    [0x30] = ']', [0x31] = '\\', [0x33] = ';', [0x34] = '\'',
    [0x35] = '`', [0x36] = ',', [0x37] = '.', [0x38] = '/',
};

static const char hid_ascii_shift[0x66] = {
    [0x1E] = '!', [0x1F] = '@', [0x20] = '#', [0x21] = '$',
    [0x22] = '%', [0x23] = '^', [0x24] = '&', [0x25] = '*',
    [0x26] = '(', [0x27] = ')', [0x2D] = '_', [0x2E] = '+',
    [0x2F] = '{', [0x30] = '}', [0x31] = '|', [0x33] = ':',
    [0x34] = '"', [0x35] = '~', [0x36] = '<', [0x37] = '>',
    [0x38] = '?',
};

static int hid_usage_to_key(unsigned usage, unsigned mods)
{
    int shift = (mods & (HID_MOD_LSHIFT | HID_MOD_RSHIFT)) != 0;
    char c;

    switch (usage) {
    case 0x39:
        g_caps_lock = !g_caps_lock;
        return 0;
    case 0x53:
        g_num_lock = !g_num_lock;
        return 0;
    case 0x49: return KEY_INS;
    case 0x4A: return KEY_HOME;
    case 0x4B: return KEY_PGUP;
    case 0x4C: return KEY_DEL;
    case 0x4D: return KEY_END;
    case 0x4E: return KEY_PGDN;
    case 0x4F: return KEY_RIGHT;
    case 0x50: return KEY_LEFT;
    case 0x51: return KEY_DOWN;
    case 0x52: return KEY_UP;
    case 0x3A: return KEY_F1;
    case 0x3B: return KEY_F2;
    case 0x3C: return KEY_F3;
    case 0x3D: return KEY_F4;
    case 0x3E: return KEY_F5;
    case 0x3F: return KEY_F6;
    case 0x40: return KEY_F7;
    case 0x41: return KEY_F8;
    case 0x42: return KEY_F9;
    case 0x43: return KEY_F10;
    case 0x44: return KEY_F11;
    case 0x45: return KEY_F12;
    case 0x54: return '/';
    case 0x55: return '*';
    case 0x56: return '-';
    case 0x57: return '+';
    case 0x58: return '\r';
    case 0x59: return g_num_lock ? '1' : KEY_END;
    case 0x5A: return g_num_lock ? '2' : KEY_DOWN;
    case 0x5B: return g_num_lock ? '3' : KEY_PGDN;
    case 0x5C: return g_num_lock ? '4' : KEY_LEFT;
    case 0x5D: return '5';
    case 0x5E: return g_num_lock ? '6' : KEY_RIGHT;
    case 0x5F: return g_num_lock ? '7' : KEY_HOME;
    case 0x60: return g_num_lock ? '8' : KEY_UP;
    case 0x61: return g_num_lock ? '9' : KEY_PGUP;
    case 0x62: return g_num_lock ? '0' : KEY_INS;
    case 0x63: return g_num_lock ? '.' : KEY_DEL;
    default:
        break;
    }
    if (usage >= 0x66)
        return 0;

    c = hid_ascii[usage];
    if (shift) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (hid_ascii_shift[usage])
            c = hid_ascii_shift[usage];
    }
    if (g_caps_lock) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    }
    return c ? (unsigned char)c : 0;
}

static void kbd_emit(int key, unsigned mods)
{
    if (key > 0)
        (void)delta_drv_usb_key_event(key, mods);
}

static void usb_keyboard_report(const uint8_t report[8])
{
    unsigned mods = 0;
    unsigned char b0;

    if (!g_kbd_attached)
        return;
    (void)delta_drv_usb_report();

    b0 = report[0];
    if (b0 & (HID_MOD_LCTRL | HID_MOD_RCTRL))
        mods |= 1u;
    if (b0 & (HID_MOD_LSHIFT | HID_MOD_RSHIFT))
        mods |= 2u;
    if (g_caps_lock)
        mods |= 4u;
    g_current_mods = mods;

    for (unsigned i = 0; i < 6; i++) {
        unsigned old_usage = g_old_keys[i];
        int still_down = 0;
        if (old_usage < 4)
            continue;
        for (unsigned j = 0; j < 6; j++)
            if (report[2 + j] == old_usage)
                still_down = 1;
        if (!still_down && old_usage == g_repeat_usage)
            g_repeat_active = 0;
    }

    for (unsigned i = 0; i < 6; i++) {
        unsigned usage = report[2 + i];
        int was_down = 0;
        int key;
        if (usage < 4)
            continue;
        for (unsigned j = 0; j < 6; j++)
            if (g_old_keys[j] == usage)
                was_down = 1;
        if (was_down)
            continue;
        key = hid_usage_to_key(usage, mods);
        if (key) {
            kbd_emit(key, mods);
            if (usage != 0x39) {
                g_repeat_usage = usage;
                g_repeat_active = 1;
                g_repeat_next_tick = delta_uptime_ms() + 500u;
            }
        }
    }
    for (unsigned i = 0; i < 6; i++)
        g_old_keys[i] = report[2 + i];
}

static void usb_keyboard_poll_repeat(void)
{
    uint32_t now;
    int key;

    if (!g_kbd_attached || !g_repeat_active)
        return;
    if (g_repeat_usage == 0x39) {
        g_repeat_active = 0;
        return;
    }
    now = delta_uptime_ms();
    if ((int32_t)(now - g_repeat_next_tick) < 0)
        return;

    key = hid_usage_to_key(g_repeat_usage, g_current_mods);
    if (key)
        kbd_emit(key, g_current_mods);
    g_repeat_next_tick = now + 100u;
}

/* ------------------------------------------------------------------ */
/* USB hub class helpers                                              */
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

    req[0] = 0x23;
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

    drv_delay_ms(50);
    for (unsigned i = 0; i < 100; i++) {
        if (usb_hub_get_port_status(addr, maxp, low_speed, port, &st, &ch) != 0)
            return 0;
        if ((st & USB_PORT_STAT_ENABLE) && (st & USB_PORT_STAT_CONNECTION))
            break;
        if (!(st & USB_PORT_STAT_CONNECTION))
            return 0;
        drv_delay_ms(2);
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
struct usb_iface_info {
    unsigned num;
    unsigned cls;
    unsigned sub;
    unsigned proto;
    unsigned ep_bulk_in, ep_bulk_out;
    unsigned bulk_in_maxp, bulk_out_maxp;
    unsigned ep_intr_in, intr_in_maxp;
    unsigned ep_iso_out, iso_out_maxp;
};

static void usb_publish_interface(const struct usb_iface_info *iface,
                                  unsigned addr, unsigned vendor,
                                  unsigned product, unsigned maxp0,
                                  int low_speed, unsigned kind,
                                  unsigned device_class, unsigned bcd_device)
{
    struct sys_usb_dev_info info;
    unsigned char *p = (unsigned char *)&info;
    unsigned i;

    for (i = 0; i < sizeof(info); i++)
        p[i] = 0;
    info.addr = addr;
    info.vendor = vendor;
    info.product = product;
    info.interface_class = iface->cls;
    info.interface_subclass = iface->sub;
    info.interface_protocol = iface->proto;
    info.kind = kind;
    info.low_speed = low_speed ? 1u : 0u;
    info.device_class = device_class;
    info.bcd_device = bcd_device;
    info.root_hub = 0u;
    info.maxp0 = maxp0;
    info.interface_num = iface->num;
    info.ep_bulk_in = iface->ep_bulk_in;
    info.ep_bulk_out = iface->ep_bulk_out;
    info.bulk_in_maxp = iface->bulk_in_maxp;
    info.bulk_out_maxp = iface->bulk_out_maxp;
    info.ep_intr_in = iface->ep_intr_in;
    info.intr_in_maxp = iface->intr_in_maxp;
    info.ep_iso_out = iface->ep_iso_out;
    info.iso_out_maxp = iface->iso_out_maxp;
    info.reserved[0] = g_hcd_id;
    info.reserved[1] = low_speed ? 1u : 2u;
    (void)delta_drv_usb_add_device2(&info);
}

static int usb_enumerate_device(unsigned addr, int low_speed,
                                unsigned *hub_nports_out,
                                unsigned *dev_maxp_out)
{
    struct usb_arena *a = g_arena;
    uint8_t dev[18];
    uint8_t cfg[160];
    uint8_t hubdesc[7];
    uint8_t req[8];
    struct usb_iface_info ifs[8];
    unsigned maxp = 8, total, iface_count = 0;
    int kbd_idx = -1, hub_idx = -1, mouse_idx = -1;
    int storage_idx = -1, audio_idx = -1;
    unsigned vendor, product, device_class, bcd_device;
    unsigned i;
    int published = 0;
    int published_iface[8];

    if (hub_nports_out)
        *hub_nports_out = 0;
    if (dev_maxp_out)
        *dev_maxp_out = 8;
    if (!a)
        return USB_DEV_NONE;
    for (i = 0; i < 8; i++) {
        uint8_t *q = (uint8_t *)&ifs[i];
        unsigned k;
        for (k = 0; k < sizeof(ifs[i]); k++)
            q[k] = 0;
        published_iface[i] = 0;
    }

    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 8; req[7] = 0;
    if (uhci_control_transfer(0, 8, low_speed, req, dev, 8, 1) != 0)
        return USB_DEV_NONE;
    if (dev[7] == 8 || dev[7] == 16 || dev[7] == 32 || dev[7] == 64)
        maxp = dev[7];

    req[0] = 0x00; req[1] = 0x05; req[2] = (uint8_t)addr; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (uhci_control_transfer(0, maxp, low_speed, req, NULL, 0, 0) != 0)
        return USB_DEV_NONE;
    drv_delay_ms(10);

    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x01;
    req[4] = 0; req[5] = 0; req[6] = 18; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, dev, 18, 1) != 0)
        return USB_DEV_NONE;
    vendor = (unsigned)dev[8] | ((unsigned)dev[9] << 8);
    product = (unsigned)dev[10] | ((unsigned)dev[11] << 8);
    device_class = dev[4];
    bcd_device = (unsigned)dev[12] | ((unsigned)dev[13] << 8);

    req[0] = 0x80; req[1] = 0x06; req[2] = 0x00; req[3] = 0x02;
    req[4] = 0; req[5] = 0; req[6] = 9; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, cfg, 9, 1) != 0)
        return USB_DEV_NONE;
    total = (unsigned)cfg[2] | ((unsigned)cfg[3] << 8);
    if (total < 9 || total > sizeof(cfg))
        return USB_DEV_NONE;
    req[6] = (uint8_t)total;
    req[7] = (uint8_t)(total >> 8);
    if (uhci_control_transfer(addr, maxp, low_speed, req, cfg, total, 1) != 0)
        return USB_DEV_NONE;

    for (unsigned off = 0; off + 2 <= total; ) {
        unsigned dlen = cfg[off];
        unsigned dtype = cfg[off + 1];
        if (dlen < 2 || off + dlen > total)
            break;
        if (dtype == 4 && dlen >= 9) {
            if (iface_count < 8) {
                struct usb_iface_info *it = &ifs[iface_count++];
                it->num = cfg[off + 2];
                it->cls = cfg[off + 5];
                it->sub = cfg[off + 6];
                it->proto = cfg[off + 7];
            }
        } else if (dtype == 5 && dlen >= 7 && iface_count > 0) {
            struct usb_iface_info *it = &ifs[iface_count - 1];
            unsigned ep_addr = cfg[off + 2];
            unsigned attr = cfg[off + 3];
            unsigned etype = attr & 0x03u;
            unsigned mps = (cfg[off + 4] | ((unsigned)cfg[off + 5] << 8)) & 0x7FFu;
            if (etype == 3 && (ep_addr & 0x80u)) {
                it->ep_intr_in = ep_addr;
                it->intr_in_maxp = mps;
            } else if (etype == 2 && (ep_addr & 0x80u)) {
                it->ep_bulk_in = ep_addr;
                it->bulk_in_maxp = mps;
            } else if (etype == 2 && !(ep_addr & 0x80u)) {
                it->ep_bulk_out = ep_addr;
                it->bulk_out_maxp = mps;
            } else if (etype == 1 && !(ep_addr & 0x80u)) {
                it->ep_iso_out = ep_addr;
                it->iso_out_maxp = mps;
            }
        }
        off += dlen;
    }

    for (i = 0; i < iface_count; i++) {
        struct usb_iface_info *it = &ifs[i];
        if (it->cls == 3 && it->sub == 1 && it->proto == 1 &&
            it->ep_intr_in && kbd_idx < 0)
            kbd_idx = (int)i;
        else if (it->cls == 3 && it->ep_intr_in && mouse_idx < 0)
            mouse_idx = (int)i;
        else if (it->cls == 9 && hub_idx < 0)
            hub_idx = (int)i;
        else if (it->cls == 8 && it->ep_bulk_in && it->ep_bulk_out &&
                 (it->proto == 0x50 || it->proto == 0 || it->sub == 6) &&
                 storage_idx < 0)
            storage_idx = (int)i;
        else if (it->cls == 1 && audio_idx < 0)
            audio_idx = (int)i;
    }
    if (audio_idx >= 0) {
        for (i = 0; i < iface_count; i++) {
            if (ifs[i].cls == 1 && ifs[i].ep_iso_out) {
                audio_idx = (int)i;
                break;
            }
        }
    }
    /* SET_CONFIGURATION выполняем всегда, чтобы устройство без
     * известного драйвера всё равно было видно в lsusb. */
    req[0] = 0x00; req[1] = 0x09; req[2] = cfg[5]; req[3] = 0;
    req[4] = 0; req[5] = 0; req[6] = 0; req[7] = 0;
    if (uhci_control_transfer(addr, maxp, low_speed, req, NULL, 0, 0) != 0)
        return USB_DEV_NONE;
    if (dev_maxp_out)
        *dev_maxp_out = maxp;

    if (kbd_idx >= 0) {
        struct usb_iface_info *it = &ifs[kbd_idx];
        unsigned ep = it->ep_intr_in & 0x0Fu;
        unsigned ep_maxp = it->intr_in_maxp;
        req[0] = 0x21; req[1] = 0x0B; req[2] = 0; req[3] = 0;
        req[4] = (uint8_t)it->num; req[5] = 0; req[6] = 0; req[7] = 0;
        (void)uhci_control_transfer(addr, maxp, low_speed, req, NULL, 0, 0);
        g_kbd_addr = addr;
        g_kbd_ep = ep;
        g_kbd_maxp = ep_maxp > 8 ? 8 : ep_maxp;
        g_kbd_low_speed = (unsigned)low_speed;
        g_kbd_toggle = 0;
        g_old_keys[0] = g_old_keys[1] = g_old_keys[2] = 0;
        g_old_keys[3] = g_old_keys[4] = g_old_keys[5] = 0;
        g_caps_lock = 0;
        g_num_lock = 0;
        g_current_mods = 0;
        g_repeat_usage = 0;
        g_repeat_active = 0;
        g_repeat_next_tick = 0;
        g_kbd_attached = 1;
        for (i = 0; i < 8; i++)
            a->kbd_buf[i] = 0;
        a->kbd_td.link = UHCI_PTR_T;
        a->kbd_td.status = td_status_active(1) |
                           (low_speed ? UHCI_TD_LS : 0);
        a->kbd_td.token = UHCI_TD_PID_IN | UHCI_SET_DEVADDR(addr) |
                          UHCI_SET_ENDPT(ep) | UHCI_SET_DT(0) |
                          td_len(8);
        a->kbd_td.buffer = v2p(a->kbd_buf);
        barrier();
        a->kbd_qh.element = v2p(&a->kbd_td);
        barrier();
        usb_publish_interface(it, addr, vendor, product, maxp, low_speed,
                              USB_DEV_KEYBOARD, device_class, bcd_device);
        published_iface[kbd_idx] = 1;
        published = 1;
    }
    if (mouse_idx >= 0) {
        usb_publish_interface(&ifs[mouse_idx], addr, vendor, product, maxp,
                              low_speed, USB_DEV_MOUSE, device_class,
                              bcd_device);
        published_iface[mouse_idx] = 1;
        published = 1;
    }
    if (storage_idx >= 0) {
        usb_publish_interface(&ifs[storage_idx], addr, vendor, product, maxp,
                              low_speed, USB_DEV_STORAGE, device_class,
                              bcd_device);
        published_iface[storage_idx] = 1;
        published = 1;
    }
    if (audio_idx >= 0) {
        usb_publish_interface(&ifs[audio_idx], addr, vendor, product, maxp,
                              low_speed, USB_DEV_AUDIO, device_class,
                              bcd_device);
        published_iface[audio_idx] = 1;
        published = 1;
    }
    for (i = 0u; i < iface_count; i++) {
        if (!published_iface[i]) {
            usb_publish_interface(&ifs[i], addr, vendor, product, maxp,
                                  low_speed, USB_DEV_UNKNOWN, device_class,
                                  bcd_device);
            published = 1;
        }
    }
    if (iface_count == 0u) {
        struct usb_iface_info generic;
        unsigned char *gq = (unsigned char *)&generic;
        unsigned k;
        for (k = 0; k < sizeof(generic); k++)
            gq[k] = 0;
        generic.cls = device_class;
        generic.sub = dev[5];
        generic.proto = dev[6];
        usb_publish_interface(&generic, addr, vendor, product, maxp,
                              low_speed, USB_DEV_UNKNOWN, device_class,
                              bcd_device);
        published = 1;
    }
    if (hub_idx >= 0) {
        unsigned nports;
        unsigned wait_ms;
        req[0] = 0xA0; req[1] = 0x06; req[2] = 0x00; req[3] = 0x29;
        req[4] = 0; req[5] = 0; req[6] = 7; req[7] = 0;
        if (uhci_control_transfer(addr, maxp, low_speed, req, hubdesc, 7, 1) != 0)
            return published ? USB_DEV_UNKNOWN : USB_DEV_NONE;
        nports = hubdesc[2];
        if (nports == 0 || nports > USB_MAX_HUB_PORTS)
            nports = 0;
        else {
            for (unsigned p = 1; p <= nports; p++)
                (void)usb_hub_port_feature(addr, maxp, low_speed, p,
                                           USB_PORT_FEAT_POWER, 1);
            wait_ms = (unsigned)hubdesc[5] * 2u + 10u;
            if (wait_ms > 500)
                wait_ms = 500;
            drv_delay_ms(wait_ms);
        }
        usb_publish_interface(&ifs[hub_idx], addr, vendor, product, maxp,
                              low_speed, USB_DEV_HUB, device_class, bcd_device);
        published_iface[hub_idx] = 1;
        if (hub_nports_out)
            *hub_nports_out = nports;
        return USB_DEV_HUB;
    }
    if (kbd_idx >= 0)
        return USB_DEV_KEYBOARD;
    if (mouse_idx >= 0)
        return USB_DEV_MOUSE;
    if (storage_idx >= 0)
        return USB_DEV_STORAGE;
    if (audio_idx >= 0)
        return USB_DEV_AUDIO;
    return published ? USB_DEV_UNKNOWN : USB_DEV_NONE;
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
    usb_hub_scan(hub, depth);
}

static void usb_hubs_poll_due(void)
{
    uint32_t now;

    if (!g_hub_count)
        return;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_next_hub_poll_tick) < 0)
        return;
    g_next_hub_poll_tick = now + 250u;
    for (unsigned i = 0; i < g_hub_count; i++)
        if (g_hubs[i].present)
            usb_hub_scan(&g_hubs[i], g_hubs[i].depth);
}

/* ------------------------------------------------------------------ */
/* Interrupt-endpoint poll                                            */
/* ------------------------------------------------------------------ */
static void usb_kbd_poll(void)
{
    struct usb_arena *a = g_arena;
    uint32_t status, actual;
    uint8_t report[8];

    if (!a || !g_kbd_attached)
        return;

    status = a->kbd_td.status;
    if (status & UHCI_TD_ACTIVE)
        return;

    if (!(status & UHCI_TD_ERROR)) {
        actual = ((status + 1u) & 0x3FFu);
        if (actual > 8)
            actual = 8;
        for (unsigned i = 0; i < 8; i++)
            report[i] = (i < actual) ? a->kbd_buf[i] : 0;
        usb_keyboard_report(report);
    }

    for (unsigned i = 0; i < 8; i++)
        a->kbd_buf[i] = 0;
    g_kbd_toggle ^= 1u;
    a->kbd_td.status = td_status_active(1) |
                       (g_kbd_low_speed ? UHCI_TD_LS : 0);
    a->kbd_td.token = UHCI_TD_PID_IN | UHCI_SET_DEVADDR(g_kbd_addr) |
                      UHCI_SET_ENDPT(g_kbd_ep) |
                      UHCI_SET_DT(g_kbd_toggle) | td_len(8);
    a->kbd_td.link = UHCI_PTR_T;
    a->kbd_td.buffer = v2p(a->kbd_buf);
    barrier();
    a->kbd_qh.element = v2p(&a->kbd_td);
    barrier();
}

/* ------------------------------------------------------------------ */
/* Root-port hot-plug scan                                            */
/* ------------------------------------------------------------------ */
static void usb_uhci_scan_root(void)
{
    for (unsigned port = 0; port < 2; port++) {
        uint16_t portreg = (uint16_t)(g_io + (port ? UHCI_PORTSC2 : UHCI_PORTSC1));
        uint16_t ps = io_r16(portreg);
        unsigned addr, nports = 0, maxp = 0;
        int low_speed, kind;

        if (!(ps & UHCI_PORTSC_CCS)) {
            g_root_used[port] = 0;
            continue;
        }
        if (g_root_used[port])
            continue;
        if (!uhci_reset_port(portreg))
            continue;
        low_speed = (io_r16(portreg) & UHCI_PORTSC_LS) == 0x10u;
        addr = usb_alloc_addr();
        kind = usb_enumerate_device(addr, low_speed, &nports, &maxp);
        if (kind == USB_DEV_NONE)
            continue;
        g_root_used[port] = 1;
        if (kind == USB_DEV_HUB && nports)
            usb_hub_add(addr, maxp, low_speed, nports, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Driver entry                                                       */
/* ------------------------------------------------------------------ */
static int usb_uhci_init(unsigned arg)
{
    int pci;
    uint32_t bar0, cmd, phys = 0;
    struct usb_arena *ma;
    uint32_t *fl;

    (void)arg;

    /* Base class 0C (serial bus), subclass 03 (USB), prog-if 00 (UHCI). */
    pci = delta_drv_pci_find_class(0x0C0300u, 0);
    if (pci < 0) {
        delta_serial_print("USB-UHCI: no UHCI controller, idle\n");
        return 0;
    }

    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 0x0005u);
    bar0 = delta_drv_pci_read((unsigned)pci, 0x20u);
    if ((bar0 & 1u) == 0) {
        delta_serial_print("USB-UHCI: invalid BAR0\n");
        return 0;
    }
    g_io = (uint16_t)(bar0 & ~0x1Fu);
    if (!g_io) {
        delta_serial_print("USB-UHCI: zero I/O base\n");
        return 0;
    }

    /* Stop the kernel's built-in polled UHCI and take ownership. */
    g_hcd_id = (unsigned)delta_drv_usb_claim_kind(1u);
    if (!g_hcd_id || (int)g_hcd_id < 0) {
        delta_serial_print("USB-UHCI: claim failed\n");
        return 0;
    }

    ma = (struct usb_arena *)delta_drv_dma_alloc(8192u, &phys);
    if (!ma || (((uintptr_t)ma) & 0xFFFu) != 0) {
        delta_serial_print("USB-UHCI: DMA arena allocation failed\n");
        return 1;
    }
    g_arena = ma;
    g_dma_phys = phys;
    for (unsigned i = 0; i < 1024; i++)
        g_arena->frame_list[i] = 0;
    g_arena->ctl_qh.link = 0;
    g_arena->ctl_qh.element = UHCI_PTR_T;
    g_arena->kbd_qh.link = UHCI_PTR_T;
    g_arena->kbd_qh.element = UHCI_PTR_T;

    g_hub_count = 0;
    g_kbd_attached = 0;
    g_kbd_addr = g_kbd_ep = g_kbd_maxp = g_kbd_toggle = 0;
    g_next_addr = 2;
    g_next_hub_poll_tick = delta_uptime_ms() + 250u;
    g_next_root_poll_tick = delta_uptime_ms() + 250u;
    g_root_used[0] = 0;
    g_root_used[1] = 0;

    /* Stop and reset the controller (same sequence as Linux uhci-hcd). */
    io_w16(g_io + UHCI_CMD, 0);
    drv_delay_ms(2);
    io_w16(g_io + UHCI_CMD, UHCI_CMD_GRESET);
    drv_delay_ms(10);
    io_w16(g_io + UHCI_CMD, 0);
    io_w16(g_io + UHCI_CMD, UHCI_CMD_HCRESET);
    for (unsigned i = 0; i < 1000; i++) {
        if (!(io_r16(g_io + UHCI_CMD) & UHCI_CMD_HCRESET))
            break;
        drv_delay_ms(1);
    }
    io_w16(g_io + UHCI_INTR, 0);
    io_w16(g_io + UHCI_STS, UHCI_STS_ALLINTRS);
    io_w16(g_io + UHCI_FRNUM, 0);
    io_w8(g_io + UHCI_SOF, 0x40);

    /* Idle schedule: frame list -> control QH -> keyboard QH -> T. */
    g_arena->ctl_qh.link = v2p(&g_arena->kbd_qh) | UHCI_PTR_QH;
    g_arena->ctl_qh.element = UHCI_PTR_T;
    g_arena->kbd_qh.link = UHCI_PTR_T;
    g_arena->kbd_qh.element = UHCI_PTR_T;
    fl = g_arena->frame_list;
    for (unsigned i = 0; i < 1024; i++)
        fl[i] = v2p(&g_arena->ctl_qh) | UHCI_PTR_QH;
    barrier();

    io_w32(g_io + UHCI_FLBASEADD, v2p(fl));
    io_w16(g_io + UHCI_CMD, UHCI_CMD_MAXP | UHCI_CMD_RS);
    drv_delay_ms(10);
    if (io_r16(g_io + UHCI_STS) & UHCI_STS_HCH) {
        delta_serial_print("USB-UHCI: controller halted\n");
        return 0;
    }
    g_uhci_ready = 1;

    usb_uhci_scan_root();

    if (g_kbd_attached)
        delta_serial_print("USB-UHCI: keyboard attached (external driver)\n");
    else
        delta_serial_print("USB-UHCI: controller ready, no boot keyboard\n");
    return 0;
}

static void usb_uhci_exit(void)
{
    if (g_uhci_ready && g_io) {
        io_w16(g_io + UHCI_CMD, 0);
        g_uhci_ready = 0;
    }
}

static void uhci_handle_rpc(const usb_rpc_xfer_req_t *req)
{
    usb_rpc_xfer_resp_t resp;
    uint32_t actual = 0;
    int rc = uhci_xfer_phys(req->addr, req->ep, req->maxp,
                            req->low_speed ? 1 : 0, req->setup, req->type,
                            req->data_phys, req->data_len, req->data_in,
                            req->timeout_ms, &actual);
    resp.seq = req->seq;
    resp.status = rc;
    resp.actual = actual;
    resp.reserved = 0;
    for (unsigned tries = 0; tries < 2000u; tries++) {
        if (delta_ipc_send((int)req->pid, USB_RPC_RESP_TYPE, &resp,
                           sizeof(resp)) == 0)
            break;
        delta_yield();
    }
}

static void uhci_rpc_service(void)
{
    for (unsigned i = 0; i < 4u; i++) {
        uint8_t buf[64];
        int n = delta_ipc_recv(USB_RPC_REQ_TYPE, buf, sizeof(buf));
        if (n < (int)sizeof(usb_rpc_xfer_req_t))
            break;
        uhci_handle_rpc((const usb_rpc_xfer_req_t *)buf);
    }
}

int delta_driver_service(void)
{
    uhci_rpc_service();
    if (!g_uhci_ready)
        return 0;
    if ((int32_t)(delta_uptime_ms() - g_next_root_poll_tick) >= 0) {
        g_next_root_poll_tick = delta_uptime_ms() + 250u;
        usb_uhci_scan_root();
    }
    usb_hubs_poll_due();
    usb_kbd_poll();
    usb_keyboard_poll_repeat();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return g_uhci_ready ? 10u : 0u;
}

DELTA_DRIVER_REGISTER("usb-uhci", "1.0.0", "input",
                      usb_uhci_init, usb_uhci_exit);
