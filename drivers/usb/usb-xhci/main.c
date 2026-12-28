/* External USB 3.0-3.2 xHCI host controller driver for DeltaOS.
 * Based on Linux drivers/usb/host/xhci.c, xhci-mem.c, xhci-ring.c and
 * xhci.h: command ring, event ring/ERST, Slot/EP contexts, DCBAA, slot
 * enable/address, Configure Endpoint, control/normal transfer TRBs and
 * root-port reset/scanning, with the shared usb_core layer. */
#include "driver_entry.h"
#include "libdelta.h"
#include "../usb_core.h"
#include "kernel/usb_rpc.h"
#include "kernel/syscall.h"

#define XHCI_DMA_SIZE        65536u
#define CMD_RING_OFF         0x0000u
#define CMD_RING_SIZE        256u
#define EVT_RING_OFF         0x1000u
#define EVT_RING_SIZE        256u
#define ERST_OFF             0x2000u
#define DCBAA_OFF            0x2040u
#define SETUP_OFF            0x2300u
#define DEVCTX_OFF           0x2400u
#define DEVCTX_STRIDE        0x0800u
#define INPUT_CTX_OFF        0x6400u
#define EP_RING_OFF          0x6c00u
#define EP_RING_SIZE         32u
#define EP_RING_BYTES        (EP_RING_SIZE * 16u)
#define MAX_SLOTS            8u
#define MAX_DCI              8u

#define XHCI_CMD_RUN         0x00000001u
#define XHCI_CMD_RESET       0x00000002u
#define XHCI_STS_HCH         0x00000001u
#define XHCI_STS_CNR         0x00000800u

#define XHCI_PORT_CCS        0x00000001u
#define XHCI_PORT_PED        0x00000002u
#define XHCI_PORT_PR         0x00000010u
#define XHCI_PORT_PP         0x00000200u
#define XHCI_PORT_SPEED_SHIFT 10
#define XHCI_PORT_SPEED_MASK 0x00003c00u
#define XHCI_PORT_LWS        0x00010000u
#define XHCI_PORT_CSC        0x00020000u
#define XHCI_PORT_PEC        0x00040000u
#define XHCI_PORT_WRC        0x00080000u
#define XHCI_PORT_OCC        0x00100000u
#define XHCI_PORT_PRC        0x00200000u
#define XHCI_PORT_PLC        0x00400000u
#define XHCI_PORT_CEC        0x00800000u
#define XHCI_PORT_CHG        (XHCI_PORT_CSC | XHCI_PORT_PEC | XHCI_PORT_WRC | \
                              XHCI_PORT_OCC | XHCI_PORT_PRC | XHCI_PORT_PLC | \
                              XHCI_PORT_CEC)
#define XHCI_PORT_WPR        0x80000000u

#define TRB_TYPE(p)          ((uint32_t)(p) << 10)
#define TRB_TYPE_SHIFT       10
#define TRB_CYCLE            0x00000001u
#define TRB_TC               0x00000002u
#define TRB_ISP              0x00000004u
#define TRB_CHAIN            0x00000010u
#define TRB_IOC              0x00000020u
#define TRB_IDT              0x00000040u
#define TRB_DIR_IN           0x00010000u
#define TRB_TX_TYPE(p)       ((uint32_t)(p) << 16)
#define TRB_DATA_OUT         2u
#define TRB_DATA_IN          3u

#define TRB_LINK             6u
#define TRB_NORMAL           1u
#define TRB_SETUP            2u
#define TRB_DATA             3u
#define TRB_STATUS           4u
#define TRB_ISOC             5u
#define TRB_ENABLE_SLOT      9u
#define TRB_ADDR_DEV         11u
#define TRB_CONFIG_EP        12u
#define TRB_TRANSFER         32u
#define TRB_COMPLETION       33u
#define TRB_PORT_STATUS      34u

#define COMP_SUCCESS         1u
#define COMP_SHORT_PACKET    13u

#define EP_TYPE_CTRL         4u
#define EP_TYPE_ISOC_OUT     1u
#define EP_TYPE_BULK_OUT     2u
#define EP_TYPE_INT_OUT      3u
#define EP_TYPE_ISOC_IN      5u
#define EP_TYPE_BULK_IN      6u
#define EP_TYPE_INT_IN       7u

#define SLOT_FLAG            0x00000001u
#define EP0_FLAG             0x00000002u

struct xhci_ring {
    uint8_t *base;
    uint32_t phys;
    unsigned size;
    unsigned enq;
    unsigned cycle;
};

struct xhci_ep {
    int configured;
    int pending;
    int completed;
    unsigned type;
    unsigned maxp;
    unsigned pending_len;
    unsigned comp_cc;
    unsigned comp_residual;
    struct xhci_ring ring;
};

struct xhci_slot {
    int used;
    int idx;
    unsigned slot_id;
    unsigned addr;       /* USB address assigned by SET_ADDRESS */
    unsigned port;
    unsigned speed_id;
    unsigned speed;
    uint32_t devctx_off;
    uint32_t devctx_phys;
    struct xhci_ep eps[MAX_DCI];
};

static volatile uint8_t *g_mmio;
static volatile uint8_t *g_op;
static volatile uint8_t *g_rt;
static volatile uint8_t *g_db;
static uint8_t *g_dma;
static uint32_t g_phys;
static unsigned g_ctx_size = 32;
static unsigned g_ports;
static struct xhci_ring g_cmd_ring;
static struct xhci_slot g_slots[MAX_SLOTS];
static int g_enum_slot = -1;
static unsigned g_ev_deq;
static unsigned g_ev_cycle = 1;
static int g_cmd_done;
static unsigned g_cmd_cc;
static unsigned g_cmd_slot;
static unsigned g_hcd_id;
static int g_ready;
static unsigned g_used_ports[15];
static uint32_t g_next_scan;

static inline uint32_t mmio_r32(volatile uint8_t *base, unsigned off)
{
    return *(volatile uint32_t *)(base + off);
}

static inline void mmio_w32(volatile uint8_t *base, unsigned off, uint32_t v)
{
    *(volatile uint32_t *)(base + off) = v;
}

static inline uint64_t mmio_r64(volatile uint8_t *base, unsigned off)
{
    return *(volatile uint64_t *)(base + off);
}

static inline void mmio_w64(volatile uint8_t *base, unsigned off, uint64_t v)
{
    *(volatile uint64_t *)(base + off) = v;
}

static void barrier(void)
{
    __asm__ volatile("mfence" ::: "memory");
}

static void zero_bytes(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static void copy_bytes(void *dst, const void *src, unsigned n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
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

static void port_write_keep(unsigned port, uint32_t val)
{
    mmio_w32(g_op, 0x400u + (port - 1u) * 0x10u, val);
}

static uint32_t port_read(unsigned port)
{
    return mmio_r32(g_op, 0x400u + (port - 1u) * 0x10u);
}

static void port_clear_changes(unsigned port, uint32_t ps)
{
    /* PORTSC PED is RW1CS: writing back a set PED bit disables the port.
     * Preserve only read-only/power bits and write 1 to change flags. */
    uint32_t val = ps & ~(XHCI_PORT_PR | XHCI_PORT_WPR | XHCI_PORT_LWS |
                          XHCI_PORT_PED | XHCI_PORT_CHG);
    port_write_keep(port, val | XHCI_PORT_CHG | XHCI_PORT_PP);
}

static void ring_init(struct xhci_ring *r, unsigned off, unsigned size)
{
    uint32_t *link;
    r->base = g_dma + off;
    r->phys = v2p_off(off);
    r->size = size;
    r->enq = 0;
    r->cycle = 1;
    link = (uint32_t *)(r->base + (size - 1u) * 16u);
    link[0] = r->phys;
    link[1] = 0;
    link[2] = 0;
    link[3] = TRB_TYPE(TRB_LINK) | TRB_TC | r->cycle;
    barrier();
}

static void ring_push(struct xhci_ring *r, uint32_t f0, uint32_t f1,
                      uint32_t f2, uint32_t f3)
{
    uint32_t *link;
    uint32_t *trb;

    if (r->enq >= r->size - 1u) {
        link = (uint32_t *)(r->base + (r->size - 1u) * 16u);
        link[0] = r->phys;
        link[1] = 0;
        link[2] = 0;
        link[3] = TRB_TYPE(TRB_LINK) | TRB_TC | r->cycle;
        barrier();
        r->cycle ^= 1u;
        r->enq = 0;
    }
    trb = (uint32_t *)(r->base + r->enq * 16u);
    trb[0] = f0;
    trb[1] = f1;
    trb[2] = f2;
    trb[3] = f3 | r->cycle;
    barrier();
    r->enq++;
}

static void update_erdp(void)
{
    uint64_t p = (uint64_t)v2p_off(EVT_RING_OFF + g_ev_deq * 16u);
    /* Runtime interrupter 0 starts at runtime+0x20, ERDP at +0x18. */
    mmio_w32(g_rt, 0x38u, (uint32_t)p | 8u);
    mmio_w32(g_rt, 0x3cu, (uint32_t)(p >> 32));
    barrier();
}

static void event_pump(void)
{
    unsigned n = 0;

    for (;;) {
        uint32_t *trb = (uint32_t *)(g_dma + EVT_RING_OFF + g_ev_deq * 16u);
        uint32_t f2, f3;
        unsigned type;

        if ((trb[3] & TRB_CYCLE) != g_ev_cycle)
            break;
        f2 = trb[2];
        f3 = trb[3];
        type = (f3 >> TRB_TYPE_SHIFT) & 0x3fu;
        if (type == TRB_TRANSFER) {
            unsigned sid = (f3 >> 24) & 0xffu;
            unsigned dci = (f3 >> 16) & 0x1fu;
            if (sid >= 1u && sid <= MAX_SLOTS && dci >= 1u && dci <= MAX_DCI) {
                struct xhci_slot *s = &g_slots[sid - 1u];
                struct xhci_ep *ep = &s->eps[dci - 1u];
                if (s->used && ep->pending) {
                    ep->pending = 0;
                    ep->completed = 1;
                    ep->comp_cc = (f2 >> 24) & 0xffu;
                    ep->comp_residual = f2 & 0xffffffu;
                }
            }
        } else if (type == TRB_COMPLETION) {
            g_cmd_done = 1;
            g_cmd_cc = (f2 >> 24) & 0xffu;
            g_cmd_slot = (f3 >> 24) & 0xffu;
        }
        g_ev_deq++;
        if (g_ev_deq >= EVT_RING_SIZE) {
            g_ev_deq = 0;
            g_ev_cycle ^= 1u;
        }
        if (++n > EVT_RING_SIZE)
            break;
    }
    if (n)
        update_erdp();
}

static int wait_command(uint32_t timeout_ms)
{
    uint32_t start = delta_uptime_ms();

    for (;;) {
        event_pump();
        if (g_cmd_done) {
            unsigned cc = g_cmd_cc;
            g_cmd_done = 0;
            return cc == COMP_SUCCESS ? 0 : -1;
        }
        if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms)
            return -1;
        delta_yield();
    }
}

static int send_command(uint32_t f0, uint32_t f1, uint32_t f2, uint32_t f3)
{
    int rc;
    g_cmd_done = 0;
    ring_push(&g_cmd_ring, f0, f1, f2, f3);
    barrier();
    mmio_w32(g_db, 0, 0);
    barrier();
    rc = wait_command(1000u);
    if (rc != 0)
        delta_serial_print("USB-XHCI: command failed\n");
    return rc;
}

static unsigned speed_from_xhci(unsigned id)
{
    if (id == 1u)
        return USB_CORE_SPEED_FULL;
    if (id == 2u)
        return USB_CORE_SPEED_LOW;
    if (id == 3u)
        return USB_CORE_SPEED_HIGH;
    if (id >= 4u)
        return USB_CORE_SPEED_SUPER;
    return 0;
}

static struct xhci_slot *slot_for_addr(unsigned addr)
{
    unsigned i;
    if (addr == 0) {
        if (g_enum_slot >= 0 && g_enum_slot < (int)MAX_SLOTS &&
            g_slots[g_enum_slot].used)
            return &g_slots[g_enum_slot];
        return 0;
    }
    for (i = 0; i < MAX_SLOTS; i++) {
        if (g_slots[i].used && g_slots[i].addr == addr)
            return &g_slots[i];
    }
    return 0;
}

static int consume_ep_result(struct xhci_ep *ep, uint32_t *actual)
{
    unsigned cc = ep->comp_cc;
    unsigned rem = ep->comp_residual;
    if (actual) {
        unsigned len = ep->pending_len;
        *actual = rem <= len ? len - rem : 0u;
    }
    ep->completed = 0;
    ep->pending_len = 0;
    return (cc == COMP_SUCCESS || cc == COMP_SHORT_PACKET) ? 0 : -1;
}

static int wait_ep_result(struct xhci_slot *slot, unsigned dci,
                          uint32_t timeout_ms, uint32_t *actual)
{
    struct xhci_ep *ep = &slot->eps[dci - 1u];
    uint32_t start = delta_uptime_ms();

    for (;;) {
        event_pump();
        if (ep->completed)
            return consume_ep_result(ep, actual);
        if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms)
            return -1; /* keep qTRB active; next call waits for it */
        delta_yield();
    }
}

static int configure_endpoint(struct xhci_slot *slot, unsigned dci,
                              unsigned type, unsigned ep, unsigned maxp)
{
    struct xhci_ep *eps = &slot->eps[dci - 1u];
    unsigned ring_off;
    uint32_t input_phys = v2p_off(INPUT_CTX_OFF);
    uint32_t *ic;
    uint32_t *sc;
    uint32_t *epc;
    unsigned is_in, ep_type, maxpkt, interval, err, tx;
    unsigned last;

    if (eps->configured)
        return 1;
    if (dci < 2u || dci > MAX_DCI)
        return 0;
    ring_off = EP_RING_OFF + (slot->idx * MAX_DCI + (dci - 1u)) * EP_RING_BYTES;
    zero_bytes(g_dma + ring_off, EP_RING_BYTES);
    ring_init(&eps->ring, ring_off, EP_RING_SIZE);
    eps->type = type;
    eps->maxp = maxp ? maxp : 8u;

    zero_bytes(g_dma + INPUT_CTX_OFF, 2048u);
    ic = (uint32_t *)(g_dma + INPUT_CTX_OFF);
    ic[0] = 0;
    ic[1] = SLOT_FLAG | (1u << dci);
    copy_bytes(g_dma + INPUT_CTX_OFF + g_ctx_size,
               g_dma + slot->devctx_off, g_ctx_size);
    sc = (uint32_t *)(g_dma + INPUT_CTX_OFF + g_ctx_size);
    sc[3] = 0; /* dev_state must be zero in input context */
    last = (sc[0] >> 27) & 0x1fu;
    if (dci > last)
        last = dci;
    sc[0] = (sc[0] & ~(0x1fu << 27)) | (last << 27);

    epc = (uint32_t *)(g_dma + INPUT_CTX_OFF + g_ctx_size * (1u + dci));
    is_in = (ep & 0x80u) != 0;
    if (type == USB_RPC_XFER_BULK)
        ep_type = is_in ? EP_TYPE_BULK_IN : EP_TYPE_BULK_OUT;
    else if (type == USB_RPC_XFER_INTR)
        ep_type = is_in ? EP_TYPE_INT_IN : EP_TYPE_INT_OUT;
    else if (type == USB_RPC_XFER_ISO)
        ep_type = is_in ? EP_TYPE_ISOC_IN : EP_TYPE_ISOC_OUT;
    else
        ep_type = EP_TYPE_CTRL;
    maxpkt = eps->maxp;
    if (maxpkt > 1024u)
        maxpkt = 1024u;
    if (maxpkt == 0)
        maxpkt = 8u;
    interval = (type == USB_RPC_XFER_INTR || type == USB_RPC_XFER_ISO) ? 3u : 0u;
    err = (type == USB_RPC_XFER_ISO) ? 0u : 3u;
    epc[0] = (interval & 0xffu) << 16;
    epc[1] = (ep_type << 3) | (err << 1) | (maxpkt << 16);
    epc[2] = eps->ring.phys | eps->ring.cycle;
    epc[3] = 0;
    if (type == USB_RPC_XFER_CONTROL)
        tx = 8u;
    else if (type == USB_RPC_XFER_INTR || type == USB_RPC_XFER_ISO)
        tx = maxpkt | (maxpkt << 16);
    else
        tx = maxpkt;
    epc[4] = tx;
    epc[5] = epc[6] = epc[7] = 0;
    barrier();

    if (send_command(input_phys, 0u, 0u,
                     TRB_TYPE(TRB_CONFIG_EP) | (slot->slot_id << 24)) != 0) {
        delta_serial_print("USB-XHCI: configure endpoint failed\n");
        return 0;
    }
    eps->configured = 1;
    return 1;
}

static struct xhci_slot *probe_slot(unsigned port, unsigned speed_id,
                                    unsigned speed)
{
    struct xhci_slot *slot;
    uint32_t input_phys = v2p_off(INPUT_CTX_OFF);
    uint32_t *ic, *sc, *epc;
    uint32_t devctx_phys;
    unsigned slot_id, i, maxp0;
    uint32_t *dcba;

    if (send_command(0, 0, 0, TRB_TYPE(TRB_ENABLE_SLOT)) != 0)
        return 0;
    slot_id = g_cmd_slot;
    if (slot_id < 1u || slot_id > MAX_SLOTS)
        return 0;
    slot = &g_slots[slot_id - 1u];
    zero_bytes(slot, sizeof(*slot));
    slot->used = 0;
    slot->idx = slot_id - 1u;
    slot->slot_id = slot_id;
    slot->port = port;
    slot->speed_id = speed_id;
    slot->speed = speed;
    slot->addr = 0;
    slot->devctx_off = DEVCTX_OFF + (slot_id - 1u) * DEVCTX_STRIDE;
    slot->devctx_phys = v2p_off(slot->devctx_off);
    devctx_phys = slot->devctx_phys;
    zero_bytes(g_dma + slot->devctx_off, DEVCTX_STRIDE);

    dcba = (uint32_t *)(g_dma + DCBAA_OFF);
    dcba[slot_id * 2u] = devctx_phys;
    dcba[slot_id * 2u + 1u] = 0;
    barrier();
    (void)devctx_phys;

    zero_bytes(g_dma + EP_RING_OFF + slot->idx * MAX_DCI * EP_RING_BYTES,
               MAX_DCI * EP_RING_BYTES);
    ring_init(&slot->eps[0].ring,
              EP_RING_OFF + slot->idx * MAX_DCI * EP_RING_BYTES,
              EP_RING_SIZE);
    slot->eps[0].configured = 1;
    slot->eps[0].type = USB_RPC_XFER_CONTROL;
    slot->eps[0].maxp = speed_id >= 4u ? 512u : (speed_id == 3u ? 64u : 8u);

    zero_bytes(g_dma + INPUT_CTX_OFF, 2048u);
    ic = (uint32_t *)(g_dma + INPUT_CTX_OFF);
    ic[0] = 0;
    ic[1] = SLOT_FLAG | EP0_FLAG;
    sc = (uint32_t *)(g_dma + INPUT_CTX_OFF + g_ctx_size);
    sc[0] = (1u << 27) | ((speed_id & 0x0fu) << 20);
    sc[1] = ((port & 0xffu) << 16);
    sc[2] = 0;
    sc[3] = 0;
    for (i = 4; i < 8; i++)
        sc[i] = 0;

    epc = (uint32_t *)(g_dma + INPUT_CTX_OFF + g_ctx_size * 2u);
    maxp0 = slot->eps[0].maxp;
    epc[0] = 0;
    epc[1] = (EP_TYPE_CTRL << 3) | (3u << 1) | (maxp0 << 16);
    epc[2] = slot->eps[0].ring.phys | slot->eps[0].ring.cycle;
    epc[3] = 0;
    epc[4] = 8u;
    for (i = 5; i < 8; i++)
        epc[i] = 0;
    barrier();

    if (send_command(input_phys, 0u, 0u,
                     TRB_TYPE(TRB_ADDR_DEV) | (slot_id << 24)) != 0) {
        slot->used = 0;
        return 0;
    }
    slot->used = 1;
    g_enum_slot = (int)slot->idx;
    return slot;
}

static void scan_ports(void)
{
    unsigned port;

    for (port = 1; port <= g_ports; port++) {
        uint32_t ps = port_read(port);
        unsigned speed, speed_id, nports = 0, maxp = 0, addr;
        struct xhci_slot *slot;
        int kind;

        if (!(ps & XHCI_PORT_CCS)) {
            g_used_ports[port - 1u] = 0;
            if (ps & XHCI_PORT_CHG)
                port_clear_changes(port, ps);
            continue;
        }
        if (g_used_ports[port - 1u])
            continue;
        g_used_ports[port - 1u] = 1;
        port_clear_changes(port, ps);
        ps = port_read(port);
        if (!(ps & XHCI_PORT_PED)) {
            port_clear_changes(port, ps);
            ps = port_read(port);
            port_write_keep(port,
                            (ps & ~(XHCI_PORT_LWS | XHCI_PORT_WPR |
                                    XHCI_PORT_PED | XHCI_PORT_CHG)) |
                            XHCI_PORT_PR | XHCI_PORT_PP);
            delay_ms(20);
            ps = port_read(port);
            port_clear_changes(port, ps);
            ps = port_read(port);
        }
        if (!(ps & XHCI_PORT_CCS) || !(ps & XHCI_PORT_PED)) {
            g_used_ports[port - 1u] = 0;
            continue;
        }
        speed_id = (ps >> XHCI_PORT_SPEED_SHIFT) & 0x0fu;
        speed = speed_from_xhci(speed_id);
        if (!speed) {
            g_used_ports[port - 1u] = 0;
            continue;
        }
        slot = probe_slot(port, speed_id, speed);
        if (!slot) {
            g_used_ports[port - 1u] = 0;
            continue;
        }
        addr = usb_core_alloc_addr();
        kind = usb_core_enumerate(addr, speed, &nports, &maxp);
        if (!kind) {
            delta_serial_print("USB-XHCI: enumeration failed\n");
            slot->used = 0;
            if (g_enum_slot == (int)slot->idx)
                g_enum_slot = -1;
            g_used_ports[port - 1u] = 0;
            continue;
        }
        if (kind == SYS_USB_KIND_HUB && nports)
            usb_core_add_hub(addr, maxp, speed, nports, 0);
    }
}

static int xhci_submit(unsigned addr, unsigned ep, unsigned maxp,
                       unsigned speed, const uint8_t setup[8], unsigned type,
                       uint32_t data_phys, unsigned len, int data_in,
                       uint32_t timeout_ms, uint32_t *actual)
{
    struct xhci_slot *slot;
    struct xhci_ep *epst;
    struct xhci_ring *r;
    unsigned dci, epnum, is_in;
    uint32_t f0, f1, f2, f3, wait_ms;
    (void)speed;

    if (actual)
        *actual = 0;
    if (!g_ready || !g_op)
        return -1;
    if (timeout_ms == 0)
        timeout_ms = 1000u;
    if (type == USB_RPC_XFER_CONTROL && setup &&
        setup[0] == 0x00u && setup[1] == 0x05u) {
        /* xHCI Address Device already assigned the bus address; keep the
         * host mapping and report success without changing the device. */
        slot = slot_for_addr(addr);
        if (!slot)
            return -1;
        if (setup[2]) {
            slot->addr = setup[2];
            if (g_enum_slot == (int)slot->idx)
                g_enum_slot = -1;
        }
        return 0;
    }
    slot = slot_for_addr(addr);
    if (!slot)
        return -1;
    if (type == USB_RPC_XFER_CONTROL) {
        dci = 1;
    } else {
        epnum = ep & 0x0fu;
        is_in = (ep & 0x80u) != 0;
        if (epnum == 0)
            return -1;
        dci = epnum * 2u + (is_in ? 1u : 0u);
        if (dci < 2u || dci > MAX_DCI)
            return -1;
    }
    epst = &slot->eps[dci - 1u];
    if (epst->completed)
        return consume_ep_result(epst, actual);
    /* Прерывания опрашиваются без долгого ожидания: иначе каждый NAK
     * съедает до 8 мс в цикле драйвера и мышь/клавиатура «тормозят». */
    wait_ms = timeout_ms;
    if (type == USB_RPC_XFER_INTR && wait_ms > 2u)
        wait_ms = 2u;
    if (epst->pending) {
        if (epst->type == USB_RPC_XFER_INTR) {
            mmio_w32(g_db, slot->slot_id * 4u, dci);
            barrier();
        }
        return wait_ep_result(slot, dci, wait_ms, actual);
    }
    if (type != USB_RPC_XFER_CONTROL) {
        if (type == USB_RPC_XFER_ISO)
            return -1;
        if (!epst->configured) {
            if (!configure_endpoint(slot, dci, type, ep, maxp))
                return -1;
        }
    }
    r = &epst->ring;
    if (type == USB_RPC_XFER_CONTROL) {
        f0 = (uint32_t)setup[0] | ((uint32_t)setup[1] << 8) |
             ((uint32_t)setup[2] << 16) | ((uint32_t)setup[3] << 24);
        f1 = (uint32_t)setup[4] | ((uint32_t)setup[5] << 8) |
             ((uint32_t)setup[6] << 16) | ((uint32_t)setup[7] << 24);
        f2 = 8u;
        f3 = TRB_TYPE(TRB_SETUP) | TRB_IDT | TRB_CHAIN;
        if (len > 0u)
            f3 |= TRB_TX_TYPE(data_in ? TRB_DATA_IN : TRB_DATA_OUT);
        ring_push(r, f0, f1, f2, f3);
        if (len > 0u) {
            f2 = (len & 0x1ffffu);
            f3 = TRB_TYPE(TRB_DATA) | TRB_CHAIN |
                 (data_in ? (TRB_DIR_IN | TRB_ISP) : 0u);
            ring_push(r, data_phys, 0, f2, f3);
        }
        f3 = TRB_TYPE(TRB_STATUS) | TRB_IOC |
             ((len > 0u && data_in) ? 0u : TRB_DIR_IN);
        ring_push(r, 0, 0, 0, f3);
    } else {
        f2 = len & 0x1ffffu;
        f3 = TRB_TYPE(TRB_NORMAL) | TRB_IOC;
        ring_push(r, len ? data_phys : 0u, 0, f2, f3);
    }
    epst->pending = 1;
    epst->completed = 0;
    epst->pending_len = len;
    barrier();
    mmio_w32(g_db, slot->slot_id * 4u, dci);
    barrier();
    return wait_ep_result(slot, dci, wait_ms, actual);
}

static int xhci_core_xfer(unsigned addr, unsigned ep, unsigned maxp,
                          unsigned speed, const uint8_t setup[8],
                          unsigned type, uint32_t data_phys, unsigned len,
                          int data_in, uint32_t timeout_ms, uint32_t *actual)
{
    return xhci_submit(addr, ep, maxp, speed, setup, type, data_phys, len,
                       data_in, timeout_ms, actual);
}

static void xhci_rpc_service(void)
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
        rc = xhci_submit(req->addr, req->ep, req->maxp,
                         req->low_speed ? USB_CORE_SPEED_LOW
                                        : USB_CORE_SPEED_HIGH,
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

static int usb_xhci_init(unsigned arg)
{
    int pci;
    uint32_t bar0, bar1, cmd, hcs1, hcc, hciver, caplen, db_off, rt_off;
    uint32_t max_slots, max_ports, phys = 0;
    uint32_t *erst;
    uint32_t *dcba;
    unsigned i;
    (void)arg;

    pci = delta_drv_pci_find_class(0x0c0330u, 0);
    if (pci < 0) {
        delta_serial_print("USB-XHCI: no xHCI controller, idle\n");
        return 0;
    }
    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 0x0006u);
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10u);
    bar1 = delta_drv_pci_read((unsigned)pci, 0x14u);
    {
        uint64_t bar = (uint64_t)(bar0 & ~0x0fu);
        if ((bar0 & 0x6u) == 0x4u)
            bar |= (uint64_t)bar1 << 32;
        g_mmio = (volatile uint8_t *)delta_drv_mmio_map(bar, 0x10000u);
    }
    if (!g_mmio) {
        delta_serial_print("USB-XHCI: MMIO map failed\n");
        return 0;
    }
    hciver = mmio_r32(g_mmio, 0x00);
    caplen = hciver & 0xffu;
    hcs1 = mmio_r32(g_mmio, 0x04u);
    hcc = mmio_r32(g_mmio, 0x10u);
    db_off = mmio_r32(g_mmio, 0x14u);
    rt_off = mmio_r32(g_mmio, 0x18u);
    max_slots = hcs1 & 0xffu;
    max_ports = (hcs1 >> 24) & 0xffu;
    g_ports = max_ports > 15u ? 15u : max_ports;
    g_ctx_size = (hcc & 0x4u) ? 64u : 32u;
    g_op = g_mmio + caplen;
    g_rt = g_mmio + rt_off;
    g_db = g_mmio + db_off;

    g_hcd_id = (unsigned)delta_drv_usb_claim_kind(3u);
    if (!g_hcd_id || (int)g_hcd_id < 0) {
        delta_serial_print("USB-XHCI: claim failed\n");
        return 0;
    }
    usb_core_bind(g_hcd_id, "usb-xhci", xhci_core_xfer);

    g_dma = (uint8_t *)delta_drv_dma_alloc(XHCI_DMA_SIZE, &phys);
    if (!g_dma || (((uintptr_t)g_dma) & 0xfffu) != 0) {
        delta_serial_print("USB-XHCI: DMA allocation failed\n");
        return 1;
    }
    g_phys = phys;
    zero_bytes(g_dma, XHCI_DMA_SIZE);
    zero_bytes(g_slots, sizeof(g_slots));
    g_enum_slot = -1;
    g_ev_deq = 0;
    g_ev_cycle = 1;
    g_cmd_done = 0;
    for (i = 0; i < 15u; i++)
        g_used_ports[i] = 0;

    /* Reset controller. */
    mmio_w32(g_op, 0x00u, 0);
    delay_ms(5);
    mmio_w32(g_op, 0x00u, XHCI_CMD_RESET);
    for (i = 0; i < 1000u; i++) {
        uint32_t st = mmio_r32(g_op, 0x04u);
        if (!(mmio_r32(g_op, 0x00u) & XHCI_CMD_RESET) &&
            !(st & XHCI_STS_CNR))
            break;
        delay_ms(1);
    }
    mmio_w32(g_op, 0x38u, max_slots > MAX_SLOTS ? MAX_SLOTS : max_slots);
    mmio_w32(g_op, 0x30u, v2p_off(DCBAA_OFF & 0xffffffffu));
    mmio_w32(g_op, 0x34u, 0);
    mmio_w32(g_op, 0x18u, v2p_off(CMD_RING_OFF) | 1u);
    mmio_w32(g_op, 0x1cu, 0);

    /* ERST entry + interrupter 0. */
    erst = (uint32_t *)(g_dma + ERST_OFF);
    erst[0] = v2p_off(EVT_RING_OFF);
    erst[1] = 0;
    erst[2] = EVT_RING_SIZE & 0xffffu;
    erst[3] = 0;
    barrier();
    mmio_w32(g_rt, 0x28u, 1u); /* ERSTSZ */
    mmio_w32(g_rt, 0x30u, v2p_off(ERST_OFF));
    mmio_w32(g_rt, 0x34u, 0);
    mmio_w32(g_rt, 0x38u, v2p_off(EVT_RING_OFF));
    mmio_w32(g_rt, 0x3cu, 0);
    mmio_w32(g_rt, 0x20u, 0); /* IMAN: polling, interrupts disabled */

    ring_init(&g_cmd_ring, CMD_RING_OFF, CMD_RING_SIZE);
    dcba = (uint32_t *)(g_dma + DCBAA_OFF);
    (void)dcba;
    zero_bytes(g_dma + DCBAA_OFF, 512u);

    mmio_w32(g_op, 0x00u, XHCI_CMD_RUN);
    for (i = 0; i < 200u; i++) {
        uint32_t st = mmio_r32(g_op, 0x04u);
        if (!(st & XHCI_STS_HCH) && !(st & XHCI_STS_CNR))
            break;
        delay_ms(1);
    }
    for (i = 1; i <= g_ports; i++) {
        uint32_t ps = port_read(i);
        port_clear_changes(i, ps);
    }
    delay_ms(20);
    g_ready = 1;
    g_next_scan = delta_uptime_ms() + 250u;
    scan_ports();
    if (usb_core_keyboard_attached())
        delta_serial_print("USB-XHCI: keyboard attached (external driver)\n");
    else
        delta_serial_print("USB-XHCI: controller ready\n");
    return 0;
}

static void usb_xhci_exit(void)
{
    if (!g_ready || !g_op)
        return;
    mmio_w32(g_op, 0x00u, 0);
    g_ready = 0;
}

int delta_driver_service(void)
{
    if (!g_ready)
        return 0;
    xhci_rpc_service();
    if ((int32_t)(delta_uptime_ms() - g_next_scan) >= 0) {
        g_next_scan = delta_uptime_ms() + 250u;
        scan_ports();
    }
    usb_core_service();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return g_ready ? 10u : 0u;
}

DELTA_DRIVER_REGISTER("usb-xhci", "1.0.0", "input",
                      usb_xhci_init, usb_xhci_exit);
