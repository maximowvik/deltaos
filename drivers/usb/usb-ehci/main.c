/* External USB 2.0 EHCI host controller driver for DeltaOS.
 * Ported from Linux drivers/usb/host/ehci-hcd.c, ehci-q.c and ehci.h:
 * async QH/qTD queue for control and bulk transfers, periodic frame list
 * for high-speed interrupt endpoints, root-hub port reset/power and the
 * shared usb_core enumeration/hub/keyboard layer. */
#include "driver_entry.h"
#include "libdelta.h"
#include "../usb_core.h"
#include "kernel/usb_rpc.h"
#include "kernel/syscall.h"

#define CAP_CAPBASE    0x00
#define CAP_HCSPARAMS  0x04
#define CAP_HCCPARAMS  0x08

#define OP_USBCMD      0x00
#define OP_USBSTS      0x04
#define OP_USBINTR     0x08
#define OP_FRINDEX     0x0c
#define OP_CTRLDSSEG   0x10
#define OP_PERIODIC    0x14
#define OP_ASYNC       0x18
#define OP_CONFIGFLAG  0x40
#define OP_PORTSC(n)   (0x44 + 4 * ((n) - 1))

#define CMD_RUN        0x00000001u
#define CMD_RESET      0x00000002u
#define CMD_ASE        0x00000020u
#define CMD_PSE        0x00000010u
#define STS_HALT       0x00001000u

#define FLAG_CF        0x00000001u

#define PORT_CONNECT   0x00000001u
#define PORT_CSC       0x00000002u
#define PORT_PE        0x00000004u
#define PORT_PEC       0x00000008u
#define PORT_OCC       0x00000020u
#define PORT_RESET     0x00000100u
#define PORT_POWER     0x00001000u
#define PORT_OWNER     0x00002000u
#define PORT_RWC       (PORT_CSC | PORT_PEC | PORT_OCC)

#define Q_TYPE_QH      0x00000002u
#define LIST_END       0x00000001u
#define QH_HEAD        0x00008000u
#define QH_TOGGLE_CTL  0x00004000u
#define QH_HIGH_SPEED  0x00002000u
#define QH_LOW_SPEED   0x00001000u
#define QH_CONTROL_EP  0x08000000u

#define QTD_STS_ACTIVE 0x00000080u
#define QTD_STS_HALT   0x00000040u
#define QTD_STS_DBE    0x00000020u
#define QTD_STS_BABBLE 0x00000010u
#define QTD_STS_XACT   0x00000008u
#define QTD_STS_MMF    0x00000004u
#define QTD_STS_STS    0x00000002u
#define QTD_STS_ERR    (QTD_STS_HALT | QTD_STS_DBE | QTD_STS_BABBLE | \
                        QTD_STS_XACT | QTD_STS_MMF)
#define QTD_TOGGLE     0x80000000u
#define QTD_PID_SHIFT  8
#define PID_OUT        0u
#define PID_IN         1u
#define PID_SETUP      2u

#define DMA_SIZE       16384u
#define ASYNC_HEAD_OFF 0x0000u
#define QH_BASE_OFF    0x0100u
#define QH_STRIDE      0x0080u
#define MAX_QH         16u
#define QTD_BASE_OFF   0x0900u
#define QTD_PER_QH     8u
#define QTD_STRIDE     0x0020u
#define FRAME_LIST_OFF 0x2000u
#define SETUP_OFF      0x3000u

struct ehci_qh_hw {
    volatile uint32_t next;
    volatile uint32_t info1;
    volatile uint32_t info2;
    volatile uint32_t current;
    volatile uint32_t qtd_next;
    volatile uint32_t alt_next;
    volatile uint32_t token;
    volatile uint32_t buf[5];
    uint32_t pad[12];
} __attribute__((aligned(32)));

struct ehci_qtd_hw {
    volatile uint32_t next;
    volatile uint32_t alt_next;
    volatile uint32_t token;
    volatile uint32_t buf[5];
    uint32_t pad[8];
} __attribute__((aligned(32)));

struct ehci_qh_sw {
    int used;
    int linked;
    int periodic;
    unsigned addr;
    unsigned epnum;
    unsigned is_in;
    unsigned type;
    unsigned maxp;
    unsigned speed;
    int pending;            /* interrupt qTD left active after NAK/timeout */
    unsigned pending_len;
    struct ehci_qh_hw *hw;
    uint32_t phys;
};

struct ehci_td_meta {
    struct ehci_qtd_hw *td;
    unsigned len;
    int data_phase;
};

static volatile uint8_t *g_mmio;
static volatile uint8_t *g_op;
static uint8_t *g_dma;
static uint32_t g_phys;
static struct ehci_qh_hw *g_async_head;
static uint32_t g_async_head_phys;
static unsigned g_async_tail_idx;
static int g_async_tail_is_head = 1;
static unsigned g_per_head, g_per_tail;
static int g_per_head_valid, g_per_tail_valid;
static uint32_t *g_frame_list;
static struct ehci_qh_sw g_qhs[MAX_QH];
static unsigned g_hcd_id;
static int g_ready;
static unsigned g_ports;
static unsigned g_used_ports[15];
static unsigned g_ppc;
static uint32_t g_next_poll;

static inline uint32_t mmio_r32(volatile uint8_t *base, unsigned off)
{
    return *(volatile uint32_t *)(base + off);
}

static inline void mmio_w32(volatile uint8_t *base, unsigned off, uint32_t v)
{
    *(volatile uint32_t *)(base + off) = v;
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

static struct ehci_qh_hw *qh_hw(unsigned idx)
{
    return (struct ehci_qh_hw *)(g_dma + QH_BASE_OFF + idx * QH_STRIDE);
}

static uint32_t qh_phys(unsigned idx)
{
    return v2p_off(QH_BASE_OFF + idx * QH_STRIDE);
}

static struct ehci_qtd_hw *qtd_hw(unsigned qh_idx, unsigned td_idx)
{
    return (struct ehci_qtd_hw *)(g_dma + QTD_BASE_OFF +
        (qh_idx * QTD_PER_QH + td_idx) * QTD_STRIDE);
}

static uint32_t qtd_phys(unsigned qh_idx, unsigned td_idx)
{
    return v2p_off(QTD_BASE_OFF +
        (qh_idx * QTD_PER_QH + td_idx) * QTD_STRIDE);
}

static void qtd_init(struct ehci_qtd_hw *td)
{
    unsigned i;
    td->next = LIST_END;
    td->alt_next = LIST_END;
    td->token = QTD_STS_HALT;
    for (i = 0; i < 5; i++) {
        td->buf[i] = 0;
        td->pad[i] = 0;
    }
}

static void qh_link_async(unsigned idx)
{
    struct ehci_qh_sw *q = &g_qhs[idx];
    struct ehci_qh_hw *qw = q->hw;
    uint32_t next = (q->phys) | Q_TYPE_QH;

    if (g_async_tail_is_head)
        g_async_head->next = next;
    else {
        struct ehci_qh_sw *tail = &g_qhs[g_async_tail_idx];
        tail->hw->next = next;
    }
    qw->next = g_async_head_phys | Q_TYPE_QH;
    g_async_tail_idx = idx;
    g_async_tail_is_head = 0;
    q->linked = 1;
    barrier();
}

static void qh_link_periodic(unsigned idx)
{
    struct ehci_qh_sw *q = &g_qhs[idx];
    struct ehci_qh_hw *qw = q->hw;
    unsigned i;

    if (g_per_tail_valid)
        g_qhs[g_per_tail].hw->next = q->phys | Q_TYPE_QH;
    else {
        g_per_head = idx;
        g_per_head_valid = 1;
        for (i = 0; i < 1024; i++)
            g_frame_list[i] = q->phys | Q_TYPE_QH;
    }
    qw->next = LIST_END;
    g_per_tail = idx;
    g_per_tail_valid = 1;
    q->linked = 1;
    barrier();
}

static struct ehci_qh_sw *get_qh(unsigned addr, unsigned ep, unsigned type,
                                 unsigned maxp, unsigned speed)
{
    unsigned epnum = (type == USB_RPC_XFER_CONTROL) ? 0u : (ep & 0x0fu);
    unsigned is_in = (type == USB_RPC_XFER_CONTROL) ? 0u :
                     ((ep & 0x80u) != 0);
    unsigned i;
    struct ehci_qh_sw *q = 0;

    for (i = 0; i < MAX_QH; i++) {
        struct ehci_qh_sw *e = &g_qhs[i];
        if (e->used && e->addr == addr && e->epnum == epnum &&
            e->is_in == is_in && e->type == type &&
            e->maxp == (maxp ? maxp : 8u) && e->speed == speed) {
            q = e;
            break;
        }
    }
    if (!q) {
        for (i = 0; i < MAX_QH; i++) {
            if (!g_qhs[i].used) {
                q = &g_qhs[i];
                break;
            }
        }
        if (!q)
            return 0;
        q->used = 1;
        q->linked = 0;
        q->periodic = (type == USB_RPC_XFER_INTR || type == USB_RPC_XFER_ISO);
        q->addr = addr;
        q->epnum = epnum;
        q->is_in = is_in;
        q->type = type;
        q->maxp = maxp ? maxp : 8u;
        q->speed = speed;
        q->hw = qh_hw(i);
        q->phys = qh_phys(i);
        {
            uint32_t info1 = (addr & 0x7fu) | ((epnum & 0x0fu) << 8);
            uint32_t info2 = 0;
            unsigned k;
            if (speed == USB_CORE_SPEED_HIGH)
                info1 |= QH_HIGH_SPEED;
            else if (speed == USB_CORE_SPEED_LOW)
                info1 |= QH_LOW_SPEED;
            if (type == USB_RPC_XFER_CONTROL) {
                info1 |= QH_TOGGLE_CTL | (4u << 28);
                info1 |= (64u << 16);
                info1 |= QH_CONTROL_EP;
                info2 |= (1u << 30);
            } else if (type == USB_RPC_XFER_BULK) {
                info1 |= (4u << 28);
                info1 |= (q->maxp << 16);
                info2 |= (1u << 30);
            } else {
                info1 |= (q->maxp << 16);
                info2 |= (1u << 30);
                info2 |= 0x01u; /* S-mask: uframe 0 */
            }
            q->hw->next = LIST_END;
            q->hw->info1 = info1;
            q->hw->info2 = info2;
            q->hw->current = 0;
            q->hw->qtd_next = LIST_END;
            q->hw->alt_next = LIST_END;
            q->hw->token = 0;
            for (k = 0; k < 5; k++)
                q->hw->buf[k] = 0;
            for (k = 0; k < 5; k++)
                q->hw->pad[k] = 0;
            for (k = 0; k < QTD_PER_QH; k++)
                qtd_init(qtd_hw(i, k));
        }
        if (q->periodic)
            qh_link_periodic(i);
        else
            qh_link_async(i);
    }
    return q;
}

static unsigned qtd_fill(struct ehci_qtd_hw *td, uint32_t data, unsigned len,
                         uint32_t token, int allow_toggle)
{
    unsigned count;
    unsigned page_left;

    if (len == 0) {
        count = 0;
        td->buf[0] = 0;
    } else {
        page_left = 0x1000u - (data & 0xfffu);
        count = len < page_left ? len : page_left;
        if (count > 4096u)
            count = 4096u;
        td->buf[0] = data;
        td->buf[1] = 0;
        td->buf[2] = 0;
        td->buf[3] = 0;
        td->buf[4] = 0;
    }
    (void)allow_toggle;
    td->token = token | (count << 16);
    td->next = LIST_END;
    td->alt_next = LIST_END;
    return count;
}

static int wait_qtd(struct ehci_qh_sw *q,
                    struct ehci_td_meta *meta, unsigned count,
                    uint32_t timeout_ms, uint32_t *actual)
{
    uint32_t start = delta_uptime_ms();
    unsigned i;

    for (;;) {
        int all_done = 1;
        int error = 0;
        for (i = 0; i < count; i++) {
            uint32_t tok = meta[i].td->token;
            if (tok & QTD_STS_ACTIVE)
                all_done = 0;
            if (tok & QTD_STS_ERR)
                error = 1;
        }
        if (error || all_done)
            break;
        if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms)
            break;
        delta_yield();
    }
    if (actual) {
        uint32_t total = 0;
        for (i = 0; i < count; i++) {
            uint32_t tok = meta[i].td->token;
            if (meta[i].data_phase) {
                unsigned rem = (tok >> 16) & 0x7fffu;
                if (rem <= meta[i].len)
                    total += meta[i].len - rem;
            }
        }
        *actual = total;
    }
    if (q) {
        /* Reset the overlay to the idle/empty state. */
        q->hw->qtd_next = LIST_END;
        q->hw->alt_next = LIST_END;
        if (q->hw->info1 & QH_TOGGLE_CTL)
            q->hw->token = 0;
        else
            q->hw->token &= QTD_TOGGLE;
        barrier();
    }
    for (i = 0; i < count; i++) {
        if (meta[i].td->token & QTD_STS_ERR)
            return -1;
    }
    if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms)
        return -1;
    return 0;
}

static int ehci_submit(unsigned addr, unsigned ep, unsigned maxp,
                       unsigned speed, const uint8_t setup[8], unsigned type,
                       uint32_t data_phys, unsigned len, int data_in,
                       uint32_t timeout_ms, uint32_t *actual)
{
    struct ehci_qh_sw *q;
    unsigned qh_idx, td_idx = 0, count = 0;
    struct ehci_td_meta meta[QTD_PER_QH];
    uint32_t tok;
    uint32_t data = data_phys;
    unsigned left = len;
    int is_control = (type == USB_RPC_XFER_CONTROL);
    int is_in = (type != USB_RPC_XFER_CONTROL) ? ((ep & 0x80u) != 0) : data_in;
    uint32_t qh_toggle;

    if (actual)
        *actual = 0;
    if (!g_ready || !g_op || !g_dma || type == USB_RPC_XFER_ISO)
        return -1;
    if (timeout_ms == 0)
        timeout_ms = 1000u;
    if (is_control && len > 4096u)
        return -1;
    q = get_qh(addr, ep, type, maxp, speed);
    if (!q)
        return -1;
    qh_idx = (unsigned)(q - g_qhs);
    qh_toggle = q->hw->token & QTD_TOGGLE;

    if (type == USB_RPC_XFER_INTR) {
        struct ehci_qtd_hw *td = qtd_hw(qh_idx, 0);
        uint32_t tok;
        uint32_t start;
        unsigned packets;

        if (q->pending) {
            /* Wait for the already-armed interrupt qTD to complete; if
             * it is still NAKing, leave it active for the next poll. */
            start = delta_uptime_ms();
            for (;;) {
                tok = td->token;
                if (!(tok & QTD_STS_ACTIVE) || (tok & QTD_STS_ERR))
                    break;
                if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms)
                    return -1;
                delta_yield();
            }
            if (tok & QTD_STS_ERR) {
                q->pending = 0;
                q->hw->qtd_next = LIST_END;
                q->hw->alt_next = LIST_END;
                q->hw->token = (q->hw->info1 & QH_TOGGLE_CTL) ? 0
                              : (q->hw->token & QTD_TOGGLE);
                barrier();
                return -1;
            }
            if (actual) {
                unsigned rem = (tok >> 16) & 0x7fffu;
                *actual = (rem <= q->pending_len) ?
                          (q->pending_len - rem) : 0;
            }
            q->pending = 0;
            q->hw->qtd_next = LIST_END;
            q->hw->alt_next = LIST_END;
            if (q->hw->info1 & QH_TOGGLE_CTL)
                q->hw->token = 0;
            else
                q->hw->token &= QTD_TOGGLE;
            barrier();
            return 0;
        }

        /* Arm a fresh interrupt qTD and leave the QH untouched if the
         * endpoint NAKs (device has no report yet). */
        tok = QTD_STS_ACTIVE | (3u << 10) |
              ((is_in ? PID_IN : PID_OUT) << QTD_PID_SHIFT);
        if (q->hw->info1 & QH_TOGGLE_CTL)
            tok |= qh_toggle;
        qtd_init(td);
        qtd_fill(td, len ? data_phys : 0, len, tok, 0);
        td->next = LIST_END;
        td->alt_next = LIST_END;
        barrier();
        q->hw->qtd_next = qtd_phys(qh_idx, 0);
        q->hw->alt_next = LIST_END;
        q->hw->token = (q->hw->info1 & QH_TOGGLE_CTL) ? 0 : qh_toggle;
        barrier();
        q->pending = 1;
        q->pending_len = len;
        start = delta_uptime_ms();
        for (;;) {
            tok = td->token;
            if (!(tok & QTD_STS_ACTIVE) || (tok & QTD_STS_ERR))
                break;
            if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms) {
                static unsigned nak_cnt;
                if (++nak_cnt <= 8u)
                return -1; /* keep qTD armed; next poll collects it */
            }
            delta_yield();
        }
        q->pending = 0;
        if (actual) {
            unsigned rem = (tok >> 16) & 0x7fffu;
            *actual = (tok & QTD_STS_ERR) ? 0 :
                      ((rem <= len) ? (len - rem) : 0);
        }
        q->hw->qtd_next = LIST_END;
        q->hw->alt_next = LIST_END;
        if (q->hw->info1 & QH_TOGGLE_CTL)
            q->hw->token = 0;
        else
            q->hw->token &= QTD_TOGGLE;
        barrier();
        (void)packets;
        return (tok & QTD_STS_ERR) ? -1 : 0;
    }

    /* Reduce QH overlay token to the idle form before arming qTDs. */
    q->hw->token = (q->hw->info1 & QH_TOGGLE_CTL) ? 0 : qh_toggle;
    q->hw->qtd_next = LIST_END;
    q->hw->alt_next = LIST_END;
    barrier();

    if (is_control) {
        unsigned i;
        for (i = 0; i < 8; i++)
            g_dma[SETUP_OFF + i] = setup ? setup[i] : 0;
        barrier();
        tok = QTD_STS_ACTIVE | (3u << 10) | (PID_SETUP << QTD_PID_SHIFT);
        meta[count].td = qtd_hw(qh_idx, td_idx);
        qtd_init(meta[count].td);
        qtd_fill(meta[count].td, v2p_off(SETUP_OFF), 8, tok, 0);
        meta[count].len = 8;
        meta[count].data_phase = 0;
        td_idx++;
        count++;
        if (left > 0) {
            uint32_t tog = QTD_TOGGLE;
            uint32_t pid = data_in ? PID_IN : PID_OUT;
            while (left > 0 && count < QTD_PER_QH - 1) {
                unsigned chunk;
                unsigned page_left = 0x1000u - (data & 0xfffu);
                chunk = left < page_left ? left : page_left;
                if (chunk > 4096u)
                    chunk = 4096u;
                meta[count].td = qtd_hw(qh_idx, td_idx);
                qtd_init(meta[count].td);
                qtd_fill(meta[count].td, data, chunk,
                         QTD_STS_ACTIVE | (3u << 10) | (pid << QTD_PID_SHIFT) | tog, 0);
                meta[count].len = chunk;
                meta[count].data_phase = 1;
                if (count)
                    meta[count - 1].td->next = qtd_phys(qh_idx, td_idx);
                if (count)
                    meta[count - 1].td->alt_next = qtd_phys(qh_idx, td_idx);
                data += chunk;
                left -= chunk;
                td_idx++;
                count++;
                if (chunk < (maxp ? maxp : 8u))
                    break;
                {
                    unsigned mp = maxp ? maxp : 8u;
                    if (mp && chunk % mp)
                        break;
                }
            }
        }
        /* Status stage always DATA1, direction opposite to data stage. */
        if (count < QTD_PER_QH) {
            uint32_t pid = (data_in && len > 0) ? PID_OUT : PID_IN;
            meta[count].td = qtd_hw(qh_idx, td_idx);
            qtd_init(meta[count].td);
            qtd_fill(meta[count].td, 0, 0,
                     QTD_STS_ACTIVE | (3u << 10) | (pid << QTD_PID_SHIFT) | QTD_TOGGLE, 0);
            meta[count].len = 0;
            meta[count].data_phase = 0;
            if (count) {
                meta[count - 1].td->next = qtd_phys(qh_idx, td_idx);
                meta[count - 1].td->alt_next = qtd_phys(qh_idx, td_idx);
            }
            count++;
        }
    } else {
        uint32_t pid = is_in ? PID_IN : PID_OUT;
        uint32_t toggle = qh_toggle;
        unsigned maxpkt = maxp ? maxp : 8u;
        if (maxpkt > 1024u)
            maxpkt = 1024u;
        while (count < QTD_PER_QH) {
            unsigned chunk;
            unsigned page_left = 0x1000u - (data & 0xfffu);
            if (left == 0) {
                if (len == 0 && count == 0) {
                    chunk = 0;
                } else {
                    break;
                }
            } else {
                chunk = left < page_left ? left : page_left;
                if (chunk > 4096u)
                    chunk = 4096u;
                if (left > chunk && chunk > maxpkt) {
                    chunk -= chunk % maxpkt;
                    if (chunk == 0)
                        chunk = maxpkt;
                }
            }
            tok = QTD_STS_ACTIVE | (3u << 10) | (pid << QTD_PID_SHIFT);
            if (q->hw->info1 & QH_TOGGLE_CTL)
                tok |= toggle;
            meta[count].td = qtd_hw(qh_idx, td_idx);
            qtd_init(meta[count].td);
            qtd_fill(meta[count].td, chunk ? data : 0, chunk, tok, 0);
            meta[count].len = chunk;
            meta[count].data_phase = 1;
            if (count) {
                meta[count - 1].td->next = qtd_phys(qh_idx, td_idx);
                meta[count - 1].td->alt_next = qtd_phys(qh_idx, td_idx);
            }
            data += chunk;
            left -= chunk;
            td_idx++;
            count++;
            if (len == 0)
                break;
            if (chunk == 0 || chunk < maxpkt)
                break;
        }
    }
    if (count == 0 || count >= QTD_PER_QH)
        return -1;
    meta[count - 1].td->next = LIST_END;
    meta[count - 1].td->alt_next = LIST_END;
    barrier();

    q->hw->qtd_next = qtd_phys(qh_idx, 0);
    q->hw->alt_next = LIST_END;
    if (q->hw->info1 & QH_TOGGLE_CTL)
        q->hw->token = 0;
    else
        q->hw->token = qh_toggle;
    barrier();
    {
        int rc = wait_qtd(q, meta, count, timeout_ms, actual);
        if (rc == 0 && !(q->hw->info1 & QH_TOGGLE_CTL)) {
            /* Hardware updated the overlay token toggle; keep it. */
            q->hw->qtd_next = LIST_END;
            q->hw->alt_next = LIST_END;
            barrier();
        }
        return rc;
    }
}

static int ehci_core_xfer(unsigned addr, unsigned ep, unsigned maxp,
                          unsigned speed, const uint8_t setup[8],
                          unsigned type, uint32_t data_phys, unsigned len,
                          int data_in, uint32_t timeout_ms, uint32_t *actual)
{
    return ehci_submit(addr, ep, maxp, speed, setup, type, data_phys, len,
                       data_in, timeout_ms, actual);
}

static void port_write_keep(unsigned port, uint32_t val)
{
    /* EHCI PORTSC writes are absolute for non-read-only bits; preserve
     * CONNECT/POWER/PE/OWNER and only change the requested bits. */
    mmio_w32(g_op, OP_PORTSC(port), val);
}

static int ehci_port_reset(unsigned port, unsigned *speed_out)
{
    uint32_t ps;
    unsigned i;

    ps = mmio_r32(g_op, OP_PORTSC(port));
    if (!(ps & PORT_CONNECT) || (ps & PORT_OWNER))
        return 0;
    /* Clear change bits while preserving port state. */
    port_write_keep(port, ps);
    ps = mmio_r32(g_op, OP_PORTSC(port));
    port_write_keep(port, ps | PORT_RESET);
    delay_ms(50);
    ps = mmio_r32(g_op, OP_PORTSC(port));
    port_write_keep(port, ps & ~PORT_RESET);
    for (i = 0; i < 100u; i++) {
        ps = mmio_r32(g_op, OP_PORTSC(port));
        if (!(ps & PORT_RESET) && (ps & PORT_PE))
            break;
        delay_ms(1);
    }
    ps = mmio_r32(g_op, OP_PORTSC(port));
    port_write_keep(port, ps);
    ps = mmio_r32(g_op, OP_PORTSC(port));
    if (!(ps & PORT_PE) || !(ps & PORT_CONNECT))
        return 0;
    {
        unsigned sp = (ps >> 26) & 3u;
        /* EHCI root ports normally only keep high-speed devices; a
         * low/full-speed device is owned by a companion controller. */
        if (sp == 2u)
            *speed_out = USB_CORE_SPEED_HIGH;
        else if (sp == 1u)
            *speed_out = USB_CORE_SPEED_LOW;
        else
            *speed_out = USB_CORE_SPEED_HIGH;
    }
    return 1;
}

static void scan_ports(void)
{
    unsigned port;

    for (port = 1; port <= g_ports; port++) {
        uint32_t ps = mmio_r32(g_op, OP_PORTSC(port));
        unsigned speed = USB_CORE_SPEED_HIGH;
        unsigned addr, nports = 0, maxp = 0;
        int kind;

        if (ps & PORT_OWNER) {
            g_used_ports[port - 1] = 0;
            continue;
        }
        if (!(ps & PORT_CONNECT)) {
            g_used_ports[port - 1] = 0;
            if (ps & PORT_CSC)
                port_write_keep(port, ps);
            continue;
        }
        if (g_used_ports[port - 1])
            continue;
        if (ps & (PORT_CSC | PORT_PEC | PORT_OCC))
            port_write_keep(port, ps);
        if (!ehci_port_reset(port, &speed)) {
            /* Не помечаем порт занятым: VirtualBox может быть ещё не
             * готов к сбросу сразу после init, повторим на следующем
             * опросе через 250 мс. */
            continue;
        }
        if (speed != USB_CORE_SPEED_HIGH) {
            /* Low/full speed devices are routed to EHCI's companion HCs. */
            g_used_ports[port - 1] = 0;
            continue;
        }
        addr = usb_core_alloc_addr();
        kind = usb_core_enumerate(addr, speed, &nports, &maxp);
        if (!kind) {
            g_used_ports[port - 1] = 0;
            continue;
        }
        g_used_ports[port - 1] = 1;
        if (kind == SYS_USB_KIND_HUB && nports)
            usb_core_add_hub(addr, maxp, speed, nports, 0);
    }
}

static void ehci_rpc_service(void)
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
        rc = ehci_submit(req->addr, req->ep, req->maxp,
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

static int usb_ehci_init(unsigned arg)
{
    int pci;
    uint32_t bar0, cmd, hc_capbase, cap_len, hcs, hcc, cmdreg, status;
    uint32_t phys = 0;
    unsigned i;
    (void)arg;

    pci = delta_drv_pci_find_class(0x0c0320u, 0);
    if (pci < 0) {
        delta_serial_print("USB-EHCI: no EHCI controller, idle\n");
        return 0;
    }
    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 0x0006u);
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10u) & ~0x0fu;
    if (!bar0) {
        delta_serial_print("USB-EHCI: invalid BAR0\n");
        return 0;
    }
    g_mmio = (volatile uint8_t *)delta_drv_mmio_map(bar0, 0x1000u);
    if (!g_mmio) {
        delta_serial_print("USB-EHCI: MMIO map failed\n");
        return 0;
    }
    hc_capbase = mmio_r32(g_mmio, CAP_CAPBASE);
    cap_len = hc_capbase & 0xffu;
    if (cap_len < 0x10u || cap_len > 0x100u)
        cap_len = 0x10u;
    g_op = g_mmio + cap_len;
    hcs = mmio_r32(g_mmio, CAP_HCSPARAMS);
    hcc = mmio_r32(g_mmio, CAP_HCCPARAMS);
    g_ports = hcs & 0x0fu;
    if (g_ports > 15u)
        g_ports = 15u;
    g_ppc = (hcs >> 4) & 1u;

    g_hcd_id = (unsigned)delta_drv_usb_claim_kind(2u);
    if (!g_hcd_id || (int)g_hcd_id < 0) {
        delta_serial_print("USB-EHCI: claim failed\n");
        return 0;
    }
    usb_core_bind(g_hcd_id, "usb-ehci", ehci_core_xfer);

    g_dma = (uint8_t *)delta_drv_dma_alloc(DMA_SIZE, &phys);
    if (!g_dma || (((uintptr_t)g_dma) & 0xfffu) != 0) {
        delta_serial_print("USB-EHCI: DMA allocation failed\n");
        return 1;
    }
    g_phys = phys;
    for (i = 0; i < DMA_SIZE; i++)
        g_dma[i] = 0;
    g_async_head = (struct ehci_qh_hw *)(g_dma + ASYNC_HEAD_OFF);
    g_async_head_phys = v2p_off(ASYNC_HEAD_OFF);
    g_frame_list = (uint32_t *)(g_dma + FRAME_LIST_OFF);
    for (i = 0; i < 1024u; i++)
        g_frame_list[i] = LIST_END;
    for (i = 0; i < MAX_QH; i++) {
        unsigned k;
        uint8_t *p = (uint8_t *)&g_qhs[i];
        for (k = 0; k < sizeof(g_qhs[i]); k++)
            p[k] = 0;
    }
    g_async_head->next = g_async_head_phys | Q_TYPE_QH;
    g_async_head->info1 = QH_HEAD;
    g_async_head->qtd_next = LIST_END;
    g_async_head->alt_next = LIST_END;
    g_async_head->token = 0;
    g_async_tail_idx = 0;
    g_async_tail_is_head = 1;
    g_per_head_valid = g_per_tail_valid = 0;
    for (i = 0; i < 15; i++)
        g_used_ports[i] = 0;
    g_ready = 0;

    /* Stop and reset controller. */
    mmio_w32(g_op, OP_USBINTR, 0);
    cmdreg = mmio_r32(g_op, OP_USBCMD);
    cmdreg &= ~CMD_RUN;
    mmio_w32(g_op, OP_USBCMD, cmdreg);
    for (i = 0; i < 100u; i++) {
        if (mmio_r32(g_op, OP_USBSTS) & STS_HALT)
            break;
        delay_ms(1);
    }
    mmio_w32(g_op, OP_USBCMD, cmdreg | CMD_RESET);
    for (i = 0; i < 250u; i++) {
        if (!(mmio_r32(g_op, OP_USBCMD) & CMD_RESET))
            break;
        delay_ms(1);
    }
    mmio_w32(g_op, OP_CTRLDSSEG, 0);
    mmio_w32(g_op, OP_PERIODIC, v2p_off(FRAME_LIST_OFF));
    mmio_w32(g_op, OP_ASYNC, g_async_head_phys);
    if (hcc & 1u)
        mmio_w32(g_op, OP_CTRLDSSEG, 0);
    cmdreg = CMD_RUN | (1u << 16) | CMD_ASE | CMD_PSE;
    mmio_w32(g_op, OP_USBCMD, cmdreg);
    mmio_w32(g_op, OP_CONFIGFLAG, FLAG_CF);
    (void)mmio_r32(g_op, OP_USBCMD);
    delay_ms(5);
    status = mmio_r32(g_op, OP_USBSTS);
    if (status & STS_HALT) {
        delta_serial_print("USB-EHCI: controller halted\n");
        return 0;
    }
    mmio_w32(g_op, OP_USBINTR, 0);
    for (i = 1; i <= g_ports; i++) {
        uint32_t ps = mmio_r32(g_op, OP_PORTSC(i));
        if (ps & PORT_OWNER)
            continue;
        if (g_ppc && !(ps & PORT_POWER)) {
            ps = mmio_r32(g_op, OP_PORTSC(i));
            port_write_keep(i, ps | PORT_POWER);
        }
        ps = mmio_r32(g_op, OP_PORTSC(i));
        if (ps & PORT_RWC)
            port_write_keep(i, ps);
    }
    delay_ms(20);
    if (g_ports)
    g_ready = 1;
    g_next_poll = delta_uptime_ms() + 250u;
    scan_ports();
    if (usb_core_keyboard_attached())
        delta_serial_print("USB-EHCI: keyboard attached (external driver)\n");
    else
        delta_serial_print("USB-EHCI: controller ready\n");
    return 0;
}

static void usb_ehci_exit(void)
{
    if (!g_ready || !g_op)
        return;
    mmio_w32(g_op, OP_USBCMD, 0);
    g_ready = 0;
}

int delta_driver_service(void)
{
    if (!g_ready)
        return 0;
    ehci_rpc_service();
    if ((int32_t)(delta_uptime_ms() - g_next_poll) >= 0) {
        g_next_poll = delta_uptime_ms() + 250u;
        scan_ports();
    }
    usb_core_service();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return g_ready ? 10u : 0u;
}

DELTA_DRIVER_REGISTER("usb-ehci", "1.0.0", "input",
                      usb_ehci_init, usb_ehci_exit);
