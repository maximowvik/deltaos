/* External USB 1.0/1.1 OHCI host controller driver for DeltaOS.
 *
 * Ported from Linux drivers/usb/host/ohci-hcd.c / ohci-q.c / ohci.h:
 * the controller uses an HCCA, control/bulk ED lists and a periodic
 * schedule. Transfers are synchronous (polled) as required by the
 * DeltaOS external HCD RPC model; enumeration, hubs and the HID boot
 * keyboard decoder come from the shared usb_core. */
#include "driver_entry.h"
#include "libdelta.h"
#include "../usb_core.h"
#include "kernel/usb_rpc.h"
#include "kernel/syscall.h"

#define OHCI_REVISION        0x00
#define OHCI_CONTROL         0x04
#define OHCI_CMD_STATUS      0x08
#define OHCI_INTR_STATUS     0x0c
#define OHCI_INTR_ENABLE     0x10
#define OHCI_INTR_DISABLE    0x14
#define OHCI_HCCA            0x18
#define OHCI_ED_PERIOD_CUR   0x1c
#define OHCI_ED_CTRL_HEAD    0x20
#define OHCI_ED_CTRL_CUR     0x24
#define OHCI_ED_BULK_HEAD    0x28
#define OHCI_ED_BULK_CUR     0x2c
#define OHCI_DONE_HEAD       0x30
#define OHCI_FM_INTERVAL     0x34
#define OHCI_FM_REMAINING    0x38
#define OHCI_FM_NUMBER       0x3c
#define OHCI_PERIODIC_START  0x40
#define OHCI_LS_THRESHOLD    0x44
#define OHCI_RH_DESC_A       0x48
#define OHCI_RH_DESC_B       0x4c
#define OHCI_RH_STATUS       0x50
#define OHCI_RH_PORT(n)      (0x54 + 4 * ((n) - 1))

#define OHCI_CTRL_CBSR       0x00000003u
#define OHCI_CTRL_PLE        0x00000004u
#define OHCI_CTRL_IE         0x00000008u
#define OHCI_CTRL_CLE        0x00000010u
#define OHCI_CTRL_BLE        0x00000020u
#define OHCI_CTRL_HCFS       0x000000c0u
#define OHCI_CTRL_IR         0x00000100u
#define OHCI_CTRL_RWC        0x00000200u
#define OHCI_USB_RESET       0x00000000u
#define OHCI_USB_RESUME      0x00000040u
#define OHCI_USB_OPER        0x00000080u
#define OHCI_USB_SUSPEND     0x000000c0u

#define OHCI_HCR             0x00000001u
#define OHCI_CLF             0x00000002u
#define OHCI_BLF             0x00000004u
#define OHCI_OCR             0x00000008u

#define OHCI_INTR_SO         0x00000001u
#define OHCI_INTR_WDH        0x00000002u
#define OHCI_INTR_SF         0x00000004u
#define OHCI_INTR_UE         0x00000010u
#define OHCI_INTR_RHSC       0x00000040u
#define OHCI_INTR_OC         0x40000000u
#define OHCI_INTR_MIE        0x80000000u

#define RH_PS_CCS            0x00000001u
#define RH_PS_PES            0x00000002u
#define RH_PS_PSS            0x00000004u
#define RH_PS_PRS            0x00000010u
#define RH_PS_PPS            0x00000100u
#define RH_PS_LSDA           0x00000200u
#define RH_PS_CSC            0x00010000u
#define RH_PS_PESC           0x00020000u
#define RH_PS_PRSC           0x00100000u

#define RH_HS_LPSC           0x00010000u
#define RH_A_NDP             0x000000ffu
#define RH_A_NPS             0x00000200u
#define RH_A_OCPM            0x00000800u
#define RH_A_NOCP            0x00001000u
#define RH_A_POTPGT          0xff000000u

#define ED_SKIP              0x00004000u
#define ED_LOWSPEED          0x00002000u
#define ED_ISO               0x00008000u
#define ED_OUT               0x00000800u
#define ED_IN                0x00001000u
#define ED_H                 0x00000001u
#define ED_C                 0x00000002u

#define TD_CC                0xf0000000u
#define TD_T_DATA0           0x02000000u
#define TD_T_DATA1           0x03000000u
#define TD_T_TOGGLE          0x00000000u
#define TD_DP_SETUP          0x00000000u
#define TD_DP_OUT            0x00080000u
#define TD_DP_IN             0x00100000u
#define TD_R                 0x00040000u
#define TD_DI_SET(x)         (((x) & 7u) << 21)
#define TD_ISO               0x00010000u

#define OHCI_DMA_SIZE        8192u
#define OHCI_SETUP_OFF       0x1f00u
#define OHCI_HCCA_OFF        0x000u
#define OHCI_ED_BASE         0x100u
#define OHCI_MAX_ED          24u
#define OHCI_ED_STRIDE       0x20u
#define OHCI_TD_BASE         0x400u
#define OHCI_TD_POOL         8u
#define OHCI_TD_STRIDE       0x20u

#define OHCI_MAX_PORTS       15u

struct ohci_hcca {
    volatile uint32_t int_table[32];
    volatile uint32_t frame_no;
    volatile uint32_t done_head;
    uint8_t reserved[116];
} __attribute__((aligned(256)));

struct ohci_ed_hw {
    volatile uint32_t info;
    volatile uint32_t tail;
    volatile uint32_t head;
    volatile uint32_t next;
} __attribute__((aligned(16)));

struct ohci_td_hw {
    volatile uint32_t info;
    volatile uint32_t cbp;
    volatile uint32_t next;
    volatile uint32_t be;
    volatile uint16_t psw[2];
    uint32_t pad[3];
} __attribute__((aligned(32)));

struct ohci_ed_sw {
    int used;
    int linked;
    int periodic;
    unsigned addr;
    unsigned epnum;
    unsigned is_in;
    unsigned type;
    unsigned maxp;
    unsigned speed;
    unsigned dummy_idx;
    struct ohci_ed_hw *hw;
    uint32_t phys;
};

static volatile uint8_t *g_mmio;
static uint8_t *g_dma;
static uint32_t g_phys;
static struct ohci_hcca *g_hcca;
static struct ohci_ed_sw g_eds[OHCI_MAX_ED];
static unsigned g_ctl_tail = 0, g_bulk_tail = 0, g_per_tail = 0;
static int g_ctl_tail_valid, g_bulk_tail_valid, g_per_tail_valid;
static unsigned g_control_enables;
static unsigned g_hcd_id;
static int g_ready;
static uint32_t g_rh_a;
static unsigned g_root_ports;
static uint8_t g_root_used[OHCI_MAX_PORTS];
static uint32_t g_next_root_poll;

static inline uint32_t mmio_r32(unsigned off)
{
    return *(volatile uint32_t *)(g_mmio + off);
}

static inline void mmio_w32(unsigned off, uint32_t val)
{
    *(volatile uint32_t *)(g_mmio + off) = val;
}

static void barrier(void)
{
    __asm__ volatile("mfence" ::: "memory");
}

static void delay_ms(unsigned ms)
{
    uint32_t start = delta_uptime_ms();
    while ((uint32_t)(delta_uptime_ms() - start) < ms)
        delta_sleep(1);
}

static uint32_t v2p_off(unsigned off)
{
    return g_phys + off;
}

static struct ohci_ed_hw *ed_hw(unsigned idx)
{
    return (struct ohci_ed_hw *)(g_dma + OHCI_ED_BASE + idx * OHCI_ED_STRIDE);
}

static uint32_t ed_phys(unsigned idx)
{
    return v2p_off(OHCI_ED_BASE + idx * OHCI_ED_STRIDE);
}

static struct ohci_td_hw *td_hw(unsigned ed_idx, unsigned td_idx)
{
    return (struct ohci_td_hw *)(g_dma + OHCI_TD_BASE +
        (ed_idx * OHCI_TD_POOL + td_idx) * OHCI_TD_STRIDE);
}

static uint32_t td_phys(unsigned ed_idx, unsigned td_idx)
{
    return v2p_off(OHCI_TD_BASE +
        (ed_idx * OHCI_TD_POOL + td_idx) * OHCI_TD_STRIDE);
}

static void write_ctrl(void)
{
    uint32_t ctl = mmio_r32(OHCI_CONTROL);
    ctl &= OHCI_CTRL_RWC;
    ctl |= OHCI_USB_OPER | OHCI_CTRL_CBSR | g_control_enables;
    mmio_w32(OHCI_CONTROL, ctl);
}

static void enable_enables(unsigned bits)
{
    if ((g_control_enables & bits) == bits)
        return;
    g_control_enables |= bits;
    write_ctrl();
}

static void clear_hcca_done(void)
{
    if (!g_hcca)
        return;
    g_hcca->done_head = 0;
    barrier();
}

static int ohci_port_reset(unsigned port, unsigned *speed_out)
{
    uint32_t ps;
    unsigned i;

    if (!port || port > OHCI_MAX_PORTS)
        return 0;
    ps = mmio_r32(OHCI_RH_PORT(port));
    if (!(ps & RH_PS_CCS))
        return 0;
    /* Сброс change-битов без затирания PPS (питание порта): запись только
     * одних CSC/PRSC обнуляла PPS и порт оставался обесточенным. */
    if (ps & (RH_PS_PRSC | RH_PS_CSC | RH_PS_PESC))
        mmio_w32(OHCI_RH_PORT(port),
                 (ps & ~RH_PS_PRS) |
                 (ps & (RH_PS_PRSC | RH_PS_CSC | RH_PS_PESC)));
    /* Keep reset signalling active for at least 50 ms (Linux does
     * repeated 10 ms pulses and polls PRS between them). */
    for (i = 0; i < 5; i++) {
        unsigned spin = 50;
        ps = mmio_r32(OHCI_RH_PORT(port));
        if (!(ps & RH_PS_CCS))
            return 0;
        mmio_w32(OHCI_RH_PORT(port), (ps & ~RH_PS_PRS) | RH_PS_PRS);
        delay_ms(10);
        while (spin--) {
            ps = mmio_r32(OHCI_RH_PORT(port));
            if (!(ps & RH_PS_PRS))
                break;
            delay_ms(1);
        }
    }
    ps = mmio_r32(OHCI_RH_PORT(port));
    if (ps & (RH_PS_PRSC | RH_PS_PESC | RH_PS_CSC))
        mmio_w32(OHCI_RH_PORT(port), ps & ~RH_PS_PRS);
    ps = mmio_r32(OHCI_RH_PORT(port));
    if (!(ps & RH_PS_CCS))
        return 0;
    *speed_out = (ps & RH_PS_LSDA) ? USB_CORE_SPEED_LOW
                                   : USB_CORE_SPEED_FULL;
    return 1;
}

static void scan_root_ports(void)
{
    unsigned port;

    for (port = 1; port <= g_root_ports; port++) {
        uint32_t ps = mmio_r32(OHCI_RH_PORT(port));
        unsigned speed = USB_CORE_SPEED_FULL;
        unsigned addr, nports = 0, maxp = 0;
        int kind;

        if (!(ps & RH_PS_CCS)) {
            g_root_used[port - 1] = 0;
            continue;
        }
        if (g_root_used[port - 1])
            continue;
        if (!ohci_port_reset(port, &speed)) {
            /* Порт не помечаем занятым — повторим сброс/перечисление на
             * следующем опросе (250 мс), когда устройство будет готово. */
            continue;
        }
        addr = usb_core_alloc_addr();
        kind = usb_core_enumerate(addr, speed, &nports, &maxp);
        if (!kind) {
            g_root_used[port - 1] = 0;
            continue;
        }
        g_root_used[port - 1] = 1;
        if (kind == SYS_USB_KIND_HUB && nports)
            usb_core_add_hub(addr, maxp, speed, nports, 0);
    }
}

static struct ohci_ed_sw *get_ed(unsigned addr, unsigned ep, unsigned type,
                                 unsigned maxp, unsigned speed)
{
    unsigned epnum = (type == USB_RPC_XFER_CONTROL) ? 0u : (ep & 0x0fu);
    unsigned is_in = (type == USB_RPC_XFER_CONTROL) ? 0u :
                     ((ep & 0x80u) != 0);
    struct ohci_ed_sw *ed = 0;
    unsigned i;

    for (i = 0; i < OHCI_MAX_ED; i++) {
        struct ohci_ed_sw *e = &g_eds[i];
        if (e->used && e->addr == addr && e->epnum == epnum &&
            e->is_in == is_in && e->type == type &&
            e->maxp == (maxp ? maxp : 8u) && e->speed == speed) {
            ed = e;
            break;
        }
    }
    if (!ed) {
        for (i = 0; i < OHCI_MAX_ED; i++) {
            if (!g_eds[i].used) {
                ed = &g_eds[i];
                break;
            }
        }
        if (!ed)
            return 0;
        ed->used = 1;
        ed->linked = 0;
        ed->periodic = (type == USB_RPC_XFER_INTR ||
                        type == USB_RPC_XFER_ISO);
        ed->addr = addr;
        ed->epnum = epnum;
        ed->is_in = is_in;
        ed->type = type;
        ed->maxp = maxp ? maxp : 8u;
        ed->speed = speed;
        ed->dummy_idx = 0;
        ed->hw = ed_hw((unsigned)(ed - g_eds));
        ed->phys = ed_phys((unsigned)(ed - g_eds));
        {
            uint32_t info = (addr & 0x7fu) | ((epnum & 0x0fu) << 7) |
                            ((maxp & 0x7ffu) << 16);
            struct ohci_td_hw *d;
            if (speed == USB_CORE_SPEED_LOW)
                info |= ED_LOWSPEED;
            if (type == USB_RPC_XFER_ISO)
                info |= ED_ISO;
            if (type != USB_RPC_XFER_CONTROL)
                info |= is_in ? ED_IN : ED_OUT;
            ed->hw->info = info;
            ed->hw->next = 0;
            d = td_hw((unsigned)(ed - g_eds), 0);
            d->info = 0;
            d->cbp = 0;
            d->next = td_phys((unsigned)(ed - g_eds), 0);
            d->be = 0;
            ed->hw->tail = td_phys((unsigned)(ed - g_eds), 0);
            ed->hw->head = ed->hw->tail;
        }
    }
    if (!ed->linked) {
        unsigned idx = (unsigned)(ed - g_eds);
        if (ed->type == USB_RPC_XFER_CONTROL) {
            if (g_ctl_tail_valid)
                ed_hw(g_ctl_tail)->next = ed->phys;
            else
                mmio_w32(OHCI_ED_CTRL_HEAD, ed->phys);
            g_ctl_tail = idx;
            g_ctl_tail_valid = 1;
            enable_enables(OHCI_CTRL_CLE);
        } else if (ed->type == USB_RPC_XFER_BULK) {
            if (g_bulk_tail_valid)
                ed_hw(g_bulk_tail)->next = ed->phys;
            else
                mmio_w32(OHCI_ED_BULK_HEAD, ed->phys);
            g_bulk_tail = idx;
            g_bulk_tail_valid = 1;
            enable_enables(OHCI_CTRL_BLE);
        } else {
            if (g_per_tail_valid)
                ed_hw(g_per_tail)->next = ed->phys;
            else {
                for (i = 0; i < 32; i++)
                    g_hcca->int_table[i] = ed->phys;
            }
            g_per_tail = idx;
            g_per_tail_valid = 1;
            enable_enables(OHCI_CTRL_PLE | OHCI_CTRL_IE);
        }
        ed->linked = 1;
        barrier();
    }
    return ed;
}

struct xfer_td_meta {
    struct ohci_td_hw *td;
    uint32_t data;
    unsigned len;
    int data_phase;
};

static void td_fill(struct ohci_td_hw *td, uint32_t info, uint32_t data,
                    unsigned len)
{
    td->info = info | TD_CC;
    if (len) {
        td->cbp = data;
        td->be = data + len - 1u;
    } else {
        td->cbp = 0;
        td->be = 0;
    }
    td->psw[0] = 0;
    td->psw[1] = 0;
}

static int wait_ed_done(struct ohci_ed_sw *ed, unsigned ed_idx,
                        struct xfer_td_meta *meta, unsigned count,
                        unsigned type, uint32_t timeout_ms, uint32_t *actual)
{
    uint32_t start = delta_uptime_ms();
    uint32_t tail = td_phys(ed_idx, ed->dummy_idx);
    unsigned i;
    int error = 0;
    int done = 0;

    for (;;) {
        int all_done = 1;
        int err = 0;

        for (i = 0; i < count; i++) {
            uint32_t info = meta[i].td->info;
            unsigned cc = (info >> 28) & 0x0fu;
            if (type == USB_RPC_XFER_ISO) {
                unsigned pcc = (meta[i].td->psw[0] >> 12) & 0x0fu;
                if (pcc == 0x0eu || pcc == 0x0fu)
                    all_done = 0;
                else if (pcc != 0x00u && pcc != 0x09u)
                    err = 1;
            } else {
                if (cc == 0x0fu) {
                    all_done = 0;
                } else if (cc != 0x00u && cc != 0x09u) {
                    err = 1;
                    all_done = 0;
                }
            }
        }
        if (ed->hw->head & ED_H)
            err = 1;
        if (err) {
            error = 1;
            break;
        }
        if (all_done) {
            uint32_t head = ed->hw->head & ~0x0fu;
            if (head == tail || type == USB_RPC_XFER_ISO) {
                done = 1;
                break;
            }
        }
        if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms) {
            error = 1;
            break;
        }
        delta_yield();
    }
    if (actual)
        *actual = 0;
    if (error || !done) {
        /* Halt/recover the endpoint: suppress it for two frames, then
         * reset its queue to an empty dummy TD (as Linux unlinks an ED
         * before reusing it). */
        uint32_t toggle = ed->hw->head & ED_C;
        ed->hw->info |= ED_SKIP;
        barrier();
        delay_ms(2);
        ed->hw->head = tail | toggle;
        ed->hw->tail = tail;
        ed->hw->info &= ~ED_SKIP;
        barrier();
        clear_hcca_done();
        if (type == USB_RPC_XFER_CONTROL)
            mmio_w32(OHCI_CMD_STATUS, OHCI_CLF);
        else if (type == USB_RPC_XFER_BULK)
            mmio_w32(OHCI_CMD_STATUS, OHCI_BLF);
        return -1;
    }
    if (actual) {
        uint32_t total = 0;
        for (i = 0; i < count; i++) {
            uint32_t len = meta[i].len;
            if (!len || !meta[i].data_phase)
                continue;
            if (type == USB_RPC_XFER_ISO) {
                total += (meta[i].td->psw[0] & 0x03ffu);
            } else {
                uint32_t cbp = meta[i].td->cbp;
                if (cbp == 0)
                    total += len;
                else if (cbp >= meta[i].data &&
                         cbp <= meta[i].data + len)
                    total += cbp - meta[i].data;
            }
        }
        *actual = total;
    }
    clear_hcca_done();
    return 0;
}

static int ohci_transfer_ed(unsigned addr, unsigned ep, unsigned maxp,
                            unsigned speed, const uint8_t setup[8],
                            unsigned type, uint32_t data_phys, unsigned len,
                            int data_in, uint32_t timeout_ms,
                            uint32_t *actual)
{
    struct ohci_ed_sw *ed;
    unsigned ed_idx;
    struct xfer_td_meta meta[8];
    unsigned count = 0;
    unsigned prev_slot, new_dummy;
    uint32_t setup_phys;
    uint32_t start;

    if (actual)
        *actual = 0;
    if (!g_ready || !g_dma || !g_mmio || len > 16384u || count > 8)
        return -1;
    if (timeout_ms == 0)
        timeout_ms = 1000u;
    if (type == USB_RPC_XFER_CONTROL && len > 4096u)
        return -1;
    ed = get_ed(addr, ep, type, maxp, speed);
    if (!ed)
        return -1;
    ed_idx = (unsigned)(ed - g_eds);

    if (type == USB_RPC_XFER_CONTROL) {
        unsigned i;
        for (i = 0; i < 8; i++)
            g_dma[OHCI_SETUP_OFF + i] = setup ? setup[i] : 0;
        barrier();
        setup_phys = v2p_off(OHCI_SETUP_OFF);
    } else {
        setup_phys = 0;
    }

    ed->hw->info &= ~ED_SKIP;
    prev_slot = ed->dummy_idx;
    start = 0;
    (void)start;

    /* Extend the local metadata with slot numbers. */
    {
        struct xfer_meta2 {
            struct ohci_td_hw *td;
            uint32_t data;
            unsigned len;
            int data_phase;
            unsigned slot;
        } m2[8];
        unsigned slot_cur, next_slot;

        slot_cur = ed->dummy_idx;
        if (type == USB_RPC_XFER_CONTROL) {
            /* setup stage */
            m2[0].td = (struct ohci_td_hw *)td_hw(ed_idx, slot_cur);
            m2[0].data = setup_phys;
            m2[0].len = 8;
            m2[0].data_phase = 0;
            m2[0].slot = slot_cur;
            td_fill((struct ohci_td_hw *)m2[0].td,
                    TD_DP_SETUP | TD_T_DATA0, setup_phys, 8);
            count = 1;
            prev_slot = slot_cur;
            if (len && data_phys) {
                next_slot = (prev_slot + 1u) % OHCI_TD_POOL;
                m2[1].td = (struct ohci_td_hw *)td_hw(ed_idx, next_slot);
                m2[1].data = data_phys;
                m2[1].len = len;
                m2[1].data_phase = 1;
                m2[1].slot = next_slot;
                td_fill((struct ohci_td_hw *)m2[1].td,
                        TD_R | TD_T_DATA1 |
                        (data_in ? TD_DP_IN : TD_DP_OUT),
                        data_phys, len);
                m2[0].td->next = td_phys(ed_idx, next_slot);
                count = 2;
                prev_slot = next_slot;
            }
            next_slot = (prev_slot + 1u) % OHCI_TD_POOL;
            m2[count].td = (struct ohci_td_hw *)td_hw(ed_idx, next_slot);
            m2[count].data = 0;
            m2[count].len = 0;
            m2[count].data_phase = 0;
            m2[count].slot = next_slot;
            td_fill((struct ohci_td_hw *)m2[count].td,
                    ((data_in && len) ? TD_DP_OUT : TD_DP_IN) | TD_T_DATA1,
                    0, 0);
            m2[count - 1].td->next = td_phys(ed_idx, next_slot);
            count++;
            prev_slot = next_slot;
        } else if (type == USB_RPC_XFER_ISO) {
            uint32_t frame = (mmio_r32(OHCI_FM_NUMBER) & 0xffffu) + 8u;
            m2[0].td = (struct ohci_td_hw *)td_hw(ed_idx, slot_cur);
            m2[0].data = data_phys;
            m2[0].len = len;
            m2[0].data_phase = 1;
            m2[0].slot = slot_cur;
            m2[0].td->info = TD_CC | TD_ISO | (frame & 0xffffu);
            m2[0].td->cbp = data_phys & 0xfffff000u;
            m2[0].td->be = len ? data_phys + len - 1u : 0;
            m2[0].td->psw[0] = (uint16_t)((data_phys & 0x0fffu) | 0xe000u);
            m2[0].td->psw[1] = 0;
            count = 1;
            prev_slot = slot_cur;
        } else {
            unsigned done = 0;
            while (done < len || (len == 0 && done == 0)) {
                unsigned chunk = len - done;
                unsigned slot2;
                if (chunk > 4096u)
                    chunk = 4096u;
                slot2 = (count == 0) ? slot_cur
                                     : ((prev_slot + 1u) % OHCI_TD_POOL);
                m2[count].td = (struct ohci_td_hw *)td_hw(ed_idx, slot2);
                m2[count].data = data_phys + done;
                m2[count].len = chunk;
                m2[count].data_phase = 1;
                m2[count].slot = slot2;
                td_fill((struct ohci_td_hw *)m2[count].td,
                        TD_T_TOGGLE | TD_R |
                        ((ep & 0x80u) ? TD_DP_IN : TD_DP_OUT),
                        chunk ? data_phys + done : 0, chunk);
                if (count)
                    m2[count - 1].td->next = td_phys(ed_idx, slot2);
                prev_slot = slot2;
                count++;
                done += chunk;
                if (len == 0)
                    break;
            }
        }

        next_slot = (prev_slot + 1u) % OHCI_TD_POOL;
        new_dummy = next_slot;
        {
            struct ohci_td_hw *nd = td_hw(ed_idx, new_dummy);
            nd->info = 0;
            nd->cbp = 0;
            nd->next = td_phys(ed_idx, new_dummy);
            nd->be = 0;
            nd->psw[0] = 0;
            nd->psw[1] = 0;
            m2[count - 1].td->next = td_phys(ed_idx, new_dummy);
        }
        ed->dummy_idx = new_dummy;
        ed->hw->tail = td_phys(ed_idx, new_dummy);
        barrier();
        if (type == USB_RPC_XFER_CONTROL)
            mmio_w32(OHCI_CMD_STATUS, OHCI_CLF);
        else if (type == USB_RPC_XFER_BULK)
            mmio_w32(OHCI_CMD_STATUS, OHCI_BLF);
        barrier();
        for (unsigned k = 0; k < count; k++) {
            meta[k].td = (struct ohci_td_hw *)m2[k].td;
            meta[k].data = m2[k].data;
            meta[k].len = m2[k].len;
            meta[k].data_phase = m2[k].data_phase;
        }
    }
    return wait_ed_done(ed, ed_idx, meta, count, type, timeout_ms, actual);
}

static int ohci_core_xfer(unsigned addr, unsigned ep, unsigned maxp,
                          unsigned speed, const uint8_t setup[8],
                          unsigned type, uint32_t data_phys, unsigned len,
                          int data_in, uint32_t timeout_ms, uint32_t *actual)
{
    return ohci_transfer_ed(addr, ep, maxp, speed, setup, type, data_phys,
                            len, data_in, timeout_ms, actual);
}

static void ohci_rpc_service(void)
{
    unsigned i;
    for (i = 0; i < 4u; i++) {
        uint8_t buf[64];
        int n = delta_ipc_recv(USB_RPC_REQ_TYPE, buf, sizeof(buf));
        usb_rpc_xfer_req_t *req;
        usb_rpc_xfer_resp_t resp;
        uint32_t actual = 0;
        int rc;
        if (n < (int)sizeof(usb_rpc_xfer_req_t))
            break;
        req = (usb_rpc_xfer_req_t *)buf;
        rc = ohci_transfer_ed(req->addr, req->ep, req->maxp,
                              req->low_speed ? USB_CORE_SPEED_LOW
                                             : USB_CORE_SPEED_FULL,
                              req->setup, req->type, req->data_phys,
                              req->data_len, req->data_in, req->timeout_ms,
                              &actual);
        resp.seq = req->seq;
        resp.status = rc;
        resp.actual = actual;
        resp.reserved = 0;
        for (unsigned tries = 0; tries < 2000u; tries++) {
            if (delta_ipc_send((int)req->pid, USB_RPC_RESP_TYPE,
                               &resp, sizeof(resp)) == 0)
                break;
            delta_yield();
        }
    }
}

static int usb_ohci_init(unsigned arg)
{
    int pci;
    uint32_t bar0, cmd, val, fi, fsmp;
    struct ohci_hcca *hcca;
    uint32_t phys = 0;
    unsigned i;
    (void)arg;

    pci = delta_drv_pci_find_class(0x0c0310u, 0);
    if (pci < 0) {
        delta_serial_print("USB-OHCI: no OHCI controller, idle\n");
        return 0;
    }
    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 0x0006u);
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10u) & ~0x0fu;
    if (!bar0) {
        delta_serial_print("USB-OHCI: invalid BAR0\n");
        return 0;
    }
    g_mmio = (volatile uint8_t *)delta_drv_mmio_map(bar0, 0x1000u);
    if (!g_mmio) {
        delta_serial_print("USB-OHCI: MMIO map failed\n");
        return 0;
    }
    g_hcd_id = (unsigned)delta_drv_usb_claim_kind(1u);
    if (!g_hcd_id || (int)g_hcd_id < 0) {
        delta_serial_print("USB-OHCI: claim failed\n");
        return 0;
    }
    usb_core_bind(g_hcd_id, "usb-ohci", ohci_core_xfer);

    g_dma = (uint8_t *)delta_drv_dma_alloc(OHCI_DMA_SIZE, &phys);
    if (!g_dma || (((uintptr_t)g_dma) & 0xfffu) != 0) {
        delta_serial_print("USB-OHCI: DMA allocation failed\n");
        return 1;
    }
    g_phys = phys;
    for (i = 0; i < OHCI_DMA_SIZE; i++)
        g_dma[i] = 0;
    hcca = (struct ohci_hcca *)(g_dma + OHCI_HCCA_OFF);
    g_hcca = hcca;
    for (i = 0; i < OHCI_MAX_ED; i++) {
        unsigned k;
        uint8_t *p = (uint8_t *)&g_eds[i];
        for (k = 0; k < sizeof(g_eds[i]); k++)
            p[k] = 0;
    }
    g_ctl_tail_valid = g_bulk_tail_valid = g_per_tail_valid = 0;
    g_control_enables = 0;
    g_root_ports = 0;
    for (i = 0; i < OHCI_MAX_PORTS; i++)
        g_root_used[i] = 0;
    g_ready = 0;

    /* Disable interrupts and take the controller away from SMM/BIOS. */
    mmio_w32(OHCI_INTR_DISABLE, OHCI_INTR_MIE | OHCI_INTR_OC);
    val = mmio_r32(OHCI_CONTROL);
    if (val & OHCI_CTRL_IR) {
        mmio_w32(OHCI_INTR_ENABLE, OHCI_INTR_OC);
        mmio_w32(OHCI_CMD_STATUS, OHCI_OCR);
        for (i = 0; i < 200u; i++) {
            if (!(mmio_r32(OHCI_CONTROL) & OHCI_CTRL_IR))
                break;
            delay_ms(5);
        }
    }
    if (mmio_r32(OHCI_CONTROL) & OHCI_CTRL_IR) {
        delta_serial_print("USB-OHCI: SMM ownership takeover failed\n");
        return 0;
    }
    mmio_w32(OHCI_INTR_DISABLE, OHCI_INTR_MIE);
    mmio_w32(OHCI_CMD_STATUS, OHCI_HCR);
    for (i = 0; i < 1000u; i++) {
        if (!(mmio_r32(OHCI_CMD_STATUS) & OHCI_HCR))
            break;
        delay_ms(1);
    }
    mmio_w32(OHCI_INTR_STATUS, 0xffffffffu);
    /* Reset then operational state. */
    val = mmio_r32(OHCI_CONTROL) & OHCI_CTRL_RWC;
    mmio_w32(OHCI_CONTROL, val | OHCI_USB_RESET);
    delay_ms(50);
    for (i = 0; i < OHCI_DMA_SIZE; i++)
        g_dma[i] = 0;
    mmio_w32(OHCI_HCCA, v2p_off(OHCI_HCCA_OFF));
    mmio_w32(OHCI_ED_CTRL_HEAD, 0);
    mmio_w32(OHCI_ED_BULK_HEAD, 0);

    fi = mmio_r32(OHCI_FM_INTERVAL) & 0x3fffu;
    if (fi < 0x400u)
        fi = 0x2edfu;
    fsmp = 0x7fffu & ((6u * (fi - 210u)) / 7u);
    mmio_w32(OHCI_FM_INTERVAL, (fsmp << 16) | fi);
    mmio_w32(OHCI_PERIODIC_START, (9u * fi) / 10u);
    mmio_w32(OHCI_LS_THRESHOLD, 0x0628u);
    barrier();

    val = mmio_r32(OHCI_RH_DESC_A);
    g_rh_a = val;
    g_root_ports = val & RH_A_NDP;
    if (g_root_ports > OHCI_MAX_PORTS)
        g_root_ports = OHCI_MAX_PORTS;
    val &= ~RH_A_NOCP;
    val |= RH_A_OCPM;
    mmio_w32(OHCI_RH_DESC_A, val);
    mmio_w32(OHCI_RH_STATUS, RH_HS_LPSC);
    mmio_w32(OHCI_RH_DESC_B, (val & RH_A_NPS) ? 0 : 0xffff0000u);
    for (i = 1; i <= g_root_ports; i++) {
        uint32_t ps = mmio_r32(OHCI_RH_PORT(i));
        mmio_w32(OHCI_RH_PORT(i), (ps & ~RH_PS_PRS) | RH_PS_PPS);
    }
    delay_ms(((val >> 23) & 0x1feu) > 50u ? 50u : ((val >> 23) & 0x1feu));
    for (i = 1; i <= g_root_ports; i++) {
        uint32_t ps = mmio_r32(OHCI_RH_PORT(i));
        if (ps & (RH_PS_CSC | RH_PS_PESC | RH_PS_PRSC))
            mmio_w32(OHCI_RH_PORT(i), ps & ~RH_PS_PRS);
    }

    mmio_w32(OHCI_INTR_STATUS, 0xffffffffu);
    write_ctrl();
    delay_ms(10);
    g_ready = 1;
    g_next_root_poll = delta_uptime_ms() + 250u;
    scan_root_ports();
    if (usb_core_keyboard_attached())
        delta_serial_print("USB-OHCI: keyboard attached (external driver)\n");
    else
        delta_serial_print("USB-OHCI: controller ready\n");
    return 0;
}

static void usb_ohci_exit(void)
{
    if (!g_ready || !g_mmio)
        return;
    mmio_w32(OHCI_CONTROL, OHCI_USB_SUSPEND);
    g_ready = 0;
}

int delta_driver_service(void)
{
    if (!g_ready)
        return 0;
    ohci_rpc_service();
    if ((int32_t)(delta_uptime_ms() - g_next_root_poll) >= 0) {
        g_next_root_poll = delta_uptime_ms() + 250u;
        scan_root_ports();
    }
    usb_core_service();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return g_ready ? 10u : 0u;
}

DELTA_DRIVER_REGISTER("usb-ohci", "1.0.0", "input",
                      usb_ohci_init, usb_ohci_exit);
