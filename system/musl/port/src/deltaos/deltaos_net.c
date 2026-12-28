/* deltaos_net.c — минимальный POSIX-сетевой слой порта musl над
 * сырым Ethernet-интерфейсом DeltaOS (SYS_NET_STATS/OPEN/SEND/RECV).
 *
 * Реализованы AF_INET/SOCK_DGRAM: ARP-разрешение, IPv4/UDP, bind/connect/
 * sendto/recvfrom/getsockname/getpeername/shutdown, poll/ppoll и fcntl.
 * Потоковые сокеты (TCP) в DeltaOS пока отсутствуют на уровне ядра и
 * возвращают -EPROTONOSUPPORT; UDP-вызовы работают через eth0. */
#include <stdint.h>
#include <stddef.h>
#include <errno.h>

#define DN_SYS_GETPID       25
#define DN_SYS_SLEEP_IDLE   214
#define DN_SYS_NET_STATS    213
#define DN_SYS_NET_OPEN     221
#define DN_SYS_NET_SEND     223
#define DN_SYS_NET_RECV     224

#define DN_AF_INET          2
#define DN_SOCK_STREAM      1
#define DN_SOCK_DGRAM       2
#define DN_SOCK_RAW         3

#define DN_MSG_DONTWAIT     0x40
#define DN_POLLIN           0x0001
#define DN_POLLOUT          0x0004
#define DN_POLLERR          0x0008
#define DN_POLLHUP          0x0010
#define DN_POLLNVAL         0x0020

#define D_SOCK_MAX          4
#define D_SOCK_BASE         1000
#define D_UDP_QMAX          4
#define D_UDP_PKTMAX        1400

extern long __deltaos_raw_syscall(long nr, long a1, long a2, long a3,
                                  long a4, long a5, long a6);
extern int __deltaos_signal_pending(void);

static long nraw(long nr, long a1, long a2, long a3, long a4, long a5,
                 long a6)
{
    return __deltaos_raw_syscall(nr, a1, a2, a3, a4, a5, a6);
}

static int n32(long v)
{
    return (int)(int32_t)v;
}

static void cpy8(uint8_t *d, const uint8_t *s, unsigned n)
{
    unsigned i;
    for (i = 0; i < n; i++)
        d[i] = s[i];
}

static void zero8(uint8_t *d, unsigned n)
{
    unsigned i;
    for (i = 0; i < n; i++)
        d[i] = 0;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint16_t csum16(const uint8_t *p, unsigned n)
{
    uint32_t sum = 0;
    while (n > 1) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        n -= 2;
    }
    if (n)
        sum += (uint32_t)p[0] << 8;
    while (sum >> 16)
        sum = (sum & 0xffffu) + (sum >> 16);
    return (uint16_t)(~sum);
}

struct d_net_info {
    uint32_t index;
    uint32_t up;
    uint32_t mtu;
    uint32_t tx_packets;
    uint32_t rx_packets;
    uint32_t tx_errors;
    uint32_t rx_errors;
    uint32_t reserved;
    uint64_t tx_bytes;
    uint64_t rx_bytes;
    uint8_t mac[6];
    uint8_t pad[2];
    char name[32];
};

struct d_pkt {
    uint16_t len;
    uint32_t sip;
    uint16_t sport;
    uint8_t data[D_UDP_PKTMAX];
};

struct d_sock {
    int used;
    int fd;
    int type;
    int bound;
    int connected;
    int shut;
    uint32_t laddr;
    uint16_t lport;
    uint32_t raddr;
    uint16_t rport;
    struct d_pkt q[D_UDP_QMAX];
    int qh, qt, qc;
};

struct d_arp_entry {
    int used;
    uint32_t ip;
    uint8_t mac[6];
};

static int d_net_ready;
static uint8_t d_mac[6];
static uint32_t d_ip = 0x0A00020Fu;   /* 10.0.2.15 */
static uint32_t d_gw = 0x0A000202u;   /* 10.0.2.2 */
static uint32_t d_mask = 0xFFFFFF00u; /* 255.255.255.0 */
static uint32_t d_ip_id = 1;
static uint16_t d_next_port = 40000;

static struct d_arp_entry d_arp[8];
static struct d_sock d_socks[D_SOCK_MAX];

static int str_eq(const char *a, const char *b)
{
    unsigned i = 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        i++;
    }
    return a[i] == b[i];
}

static int d_net_init(void)
{
    unsigned idx;
    struct d_net_info ni;
    if (d_net_ready)
        return 0;
    for (idx = 0; idx < 32u; idx++) {
        int ok = n32(nraw(DN_SYS_NET_STATS, (long)idx, (long)&ni,
                          0, 0, 0, 0));
        if (ok != 1)
            break;
        if (str_eq(ni.name, "eth0")) {
            cpy8(d_mac, ni.mac, 6);
            (void)nraw(DN_SYS_NET_OPEN, (long)"eth0", 0, 0, 0, 0, 0);
            d_net_ready = 1;
            return 0;
        }
    }
    return -1;
}

static void d_arp_add(uint32_t ip, const uint8_t *mac)
{
    int i, free_i = -1;
    for (i = 0; i < 8; i++) {
        if (d_arp[i].used && d_arp[i].ip == ip) {
            cpy8(d_arp[i].mac, mac, 6);
            return;
        }
        if (!d_arp[i].used && free_i < 0)
            free_i = i;
    }
    if (free_i >= 0) {
        d_arp[free_i].used = 1;
        d_arp[free_i].ip = ip;
        cpy8(d_arp[free_i].mac, mac, 6);
    }
}

static int d_arp_get(uint32_t ip, uint8_t *out)
{
    int i;
    for (i = 0; i < 8; i++) {
        if (d_arp[i].used && d_arp[i].ip == ip) {
            cpy8(out, d_arp[i].mac, 6);
            return 1;
        }
    }
    return 0;
}

static void d_arp_send(uint32_t target, int reply, uint32_t peer_ip,
                       const uint8_t *peer_mac)
{
    uint8_t f[64];
    unsigned p;
    zero8(f, sizeof(f));
    if (reply) {
        cpy8(f, peer_mac, 6);
        cpy8(f + 6, d_mac, 6);
    } else {
        int i;
        for (i = 0; i < 6; i++)
            f[i] = 0xFF;
        cpy8(f + 6, d_mac, 6);
    }
    f[12] = 0x08;
    f[13] = 0x06;
    p = 14;
    put16(f + p, 1); p += 2;
    put16(f + p, 0x0800); p += 2;
    f[p++] = 6;
    f[p++] = 4;
    put16(f + p, reply ? 2 : 1); p += 2;
    cpy8(f + p, d_mac, 6); p += 6;
    put32be(f + p, d_ip); p += 4;
    if (reply) {
        cpy8(f + p, peer_mac, 6);
    } else {
        zero8(f + p, 6);
    }
    p += 6;
    put32be(f + p, reply ? peer_ip : target); p += 4;
    (void)nraw(DN_SYS_NET_SEND, (long)"eth0", (long)f, (long)p,
               0, 0, 0);
}

static void d_udp_enqueue(uint16_t dport, uint32_t sip, uint16_t sport,
                          const uint8_t *data, unsigned len)
{
    int i;
    for (i = 0; i < D_SOCK_MAX; i++) {
        struct d_sock *s = &d_socks[i];
        struct d_pkt *pkt;
        if (!s->used || s->type != DN_SOCK_DGRAM || s->lport != dport)
            continue;
        if (s->connected && (s->raddr != sip || s->rport != sport))
            continue;
        if (s->qc >= D_UDP_QMAX)
            return;
        if (len > D_UDP_PKTMAX)
            len = D_UDP_PKTMAX;
        pkt = &s->q[s->qt];
        pkt->len = (uint16_t)len;
        pkt->sip = sip;
        pkt->sport = sport;
        cpy8(pkt->data, data, len);
        s->qt = (s->qt + 1) % D_UDP_QMAX;
        s->qc++;
        return;
    }
}

static int d_net_poll_once(void)
{
    uint8_t rx[1600];
    int len;
    unsigned et;
    if (d_net_init() != 0)
        return -1;
    len = n32(nraw(DN_SYS_NET_RECV, (long)"eth0", (long)rx,
                   (long)sizeof(rx), 0, 0, 0));
    if (len <= 0)
        return 0;
    if (len < 14)
        return 0;
    et = ((unsigned)rx[12] << 8) | rx[13];
    if (et == 0x0806u) {
        unsigned oper;
        uint32_t spa, tpa;
        if (len < 42)
            return 0;
        oper = get16(rx + 20);
        spa = get32be(rx + 28);
        tpa = get32be(rx + 38);
        d_arp_add(spa, rx + 22);
        if (oper == 1u && tpa == d_ip)
            d_arp_send(spa, 1, spa, rx + 22);
        return 1;
    }
    if (et == 0x0800u) {
        unsigned ihl, frag, ulen, plen, avail;
        uint32_t sip, dip;
        uint16_t sport, dport;
        if (len < 34)
            return 0;
        ihl = (unsigned)(rx[14] & 0x0f) * 4u;
        if (ihl < 20u || 14u + ihl + 8u > (unsigned)len)
            return 0;
        if (rx[14 + 9] != 17u)
            return 0;
        frag = ((unsigned)rx[14 + 6] << 8) | rx[14 + 7];
        if (frag & 0x3fffu)
            return 0;
        sip = get32be(rx + 14 + 12);
        dip = get32be(rx + 14 + 16);
        (void)dip;
        sport = get16(rx + 14 + ihl);
        dport = get16(rx + 14 + ihl + 2);
        ulen = get16(rx + 14 + ihl + 4);
        if (ulen < 8u)
            return 0;
        plen = ulen - 8u;
        avail = (unsigned)len - (14u + ihl + 8u);
        if (plen > avail)
            plen = avail;
        if (plen > D_UDP_PKTMAX)
            plen = D_UDP_PKTMAX;
        d_udp_enqueue(dport, sip, sport, rx + 14 + ihl + 8, plen);
        return 1;
    }
    return 0;
}

static int d_arp_resolve(uint32_t ip, uint8_t *out)
{
    uint32_t target;
    int tries, ms;
    int i;
    if (ip == 0xFFFFFFFFu) {
        for (i = 0; i < 6; i++)
            out[i] = 0xFF;
        return 1;
    }
    if (ip == d_ip) {
        cpy8(out, d_mac, 6);
        return 1;
    }
    if (d_arp_get(ip, out))
        return 1;
    target = ((ip & d_mask) == (d_ip & d_mask)) ? ip : d_gw;
    if (d_arp_get(target, out))
        return 1;
    for (tries = 0; tries < 4; tries++) {
        d_arp_send(target, 0, 0, 0);
        for (ms = 0; ms < 150; ms++) {
            if (d_net_poll_once() > 0 && d_arp_get(target, out))
                return 1;
            (void)nraw(DN_SYS_SLEEP_IDLE, 1, 0, 0, 0, 0, 0);
        }
    }
    return d_arp_get(target, out);
}

static int d_udp_tx(struct d_sock *s, const uint8_t *data, unsigned len,
                    uint32_t dip, uint16_t dport)
{
    uint8_t frame[14 + 20 + 8 + D_UDP_PKTMAX];
    uint8_t dst[6];
    uint32_t target;
    unsigned p;
    int i;
    if (!s)
        return -ENOTSOCK;
    if (len > D_UDP_PKTMAX)
        return -EMSGSIZE;
    if (d_net_init() != 0)
        return -ENETUNREACH;
    if (s->lport == 0) {
        s->lport = d_next_port++;
        if (d_next_port < 40000u)
            d_next_port = 40000u;
        if (s->lport == 0)
            s->lport = 40000;
        s->bound = 1;
    }
    target = ((dip & d_mask) == (d_ip & d_mask)) ? dip : d_gw;
    if (!d_arp_resolve(target, dst))
        return -ENETUNREACH;
    zero8(frame, 14 + 20 + 8 + len);
    cpy8(frame, dst, 6);
    cpy8(frame + 6, d_mac, 6);
    frame[12] = 0x08;
    frame[13] = 0x00;
    p = 14;
    frame[p] = 0x45;
    frame[p + 3] = (uint8_t)(20u + 8u + len);
    put16(frame + p + 2, (uint16_t)(20u + 8u + len));
    d_ip_id++;
    put16(frame + p + 4, (uint16_t)(d_ip_id & 0xffffu));
    put16(frame + p + 6, 0x4000u);
    frame[p + 8] = 64;
    frame[p + 9] = 17;
    put16(frame + p + 10, 0);
    put32be(frame + p + 12, d_ip);
    put32be(frame + p + 16, dip);
    {
        uint16_t cs = csum16(frame + p, 20);
        put16(frame + p + 10, cs);
    }
    p += 20;
    put16(frame + p, s->lport);
    put16(frame + p + 2, dport);
    put16(frame + p + 4, (uint16_t)(8u + len));
    put16(frame + p + 6, 0);
    p += 8;
    cpy8(frame + p, data, len);
    p += len;
    i = n32(nraw(DN_SYS_NET_SEND, (long)"eth0", (long)frame,
                 (long)p, 0, 0, 0));
    return i == 0 ? 0 : -EIO;
}

static struct d_sock *d_sock_get(int fd)
{
    int idx;
    if (fd < D_SOCK_BASE || fd >= D_SOCK_BASE + D_SOCK_MAX)
        return 0;
    idx = fd - D_SOCK_BASE;
    if (!d_socks[idx].used)
        return 0;
    return &d_socks[idx];
}

int __deltaos_is_socket_fd(int fd)
{
    return d_sock_get(fd) != 0;
}

int __deltaos_socket_close(int fd)
{
    struct d_sock *s = d_sock_get(fd);
    if (!s)
        return 0;
    s->used = 0;
    s->qc = 0;
    s->qh = s->qt = 0;
    return 1;
}

static int d_parse_addr(const void *addr, unsigned len, uint32_t *ip,
                        uint16_t *port)
{
    const uint8_t *p = (const uint8_t *)addr;
    uint16_t fam;
    if (!addr || len < 8u)
        return -EINVAL;
    fam = (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
    if (fam != DN_AF_INET)
        return -EAFNOSUPPORT;
    *port = get16(p + 2);
    *ip = get32be(p + 4);
    return 0;
}

static void d_fill_addr(void *addr, void *lenp, uint32_t ip, uint16_t port)
{
    uint8_t *p = (uint8_t *)addr;
    unsigned al = 16;
    if (addr && lenp) {
        al = *(unsigned *)lenp;
        if (al > 16u)
            al = 16u;
        if (al >= 8u) {
            p[0] = DN_AF_INET;
            p[1] = 0;
            put16(p + 2, port);
            put32be(p + 4, ip);
            if (al > 8u)
                zero8(p + 8, al - 8u);
        }
    }
    if (lenp)
        *(unsigned *)lenp = 16u;
}

long __deltaos_socket(int domain, int type, int protocol)
{
    int i, base = type & 0xff;
    if (domain != DN_AF_INET)
        return -EAFNOSUPPORT;
    if (base != DN_SOCK_DGRAM)
        return -EPROTONOSUPPORT;
    if (protocol != 0 && protocol != 17)
        return -EPROTONOSUPPORT;
    for (i = 0; i < D_SOCK_MAX; i++) {
        struct d_sock *s = &d_socks[i];
        if (s->used)
            continue;
        zero8((uint8_t *)s, (unsigned)sizeof(*s));
        s->used = 1;
        s->fd = D_SOCK_BASE + i;
        s->type = DN_SOCK_DGRAM;
        return s->fd;
    }
    return -ENOMEM;
}

long __deltaos_socketpair(int domain, int type, int protocol, int *sv)
{
    (void)domain; (void)type; (void)protocol; (void)sv;
    return -EOPNOTSUPP;
}

long __deltaos_bind(int fd, const void *addr, unsigned len)
{
    struct d_sock *s = d_sock_get(fd);
    uint32_t ip;
    uint16_t port;
    int r;
    if (!s)
        return -ENOTSOCK;
    r = d_parse_addr(addr, len, &ip, &port);
    if (r != 0)
        return r;
    s->laddr = ip;
    if (port == 0) {
        port = d_next_port++;
        if (d_next_port < 40000u)
            d_next_port = 40000u;
        if (port == 0)
            port = 40000;
    }
    s->lport = port;
    s->bound = 1;
    return 0;
}

long __deltaos_connect(int fd, const void *addr, unsigned len)
{
    struct d_sock *s = d_sock_get(fd);
    uint32_t ip;
    uint16_t port;
    int r;
    if (!s)
        return -ENOTSOCK;
    r = d_parse_addr(addr, len, &ip, &port);
    if (r != 0)
        return r;
    s->raddr = ip;
    s->rport = port;
    s->connected = 1;
    if (!s->bound) {
        s->lport = d_next_port++;
        if (d_next_port < 40000u)
            d_next_port = 40000u;
        if (s->lport == 0)
            s->lport = 40000;
        s->bound = 1;
    }
    return 0;
}

long __deltaos_listen(int fd, int backlog)
{
    struct d_sock *s = d_sock_get(fd);
    (void)backlog;
    if (!s)
        return -ENOTSOCK;
    return -EOPNOTSUPP;
}

long __deltaos_accept4(int fd, void *addr, void *lenp, int flags)
{
    (void)addr; (void)lenp; (void)flags;
    if (!d_sock_get(fd))
        return -ENOTSOCK;
    return -EOPNOTSUPP;
}

long __deltaos_sendto(int fd, const void *buf, unsigned len, int flags,
                      const void *addr, unsigned alen)
{
    struct d_sock *s = d_sock_get(fd);
    uint32_t ip;
    uint16_t port;
    int r;
    (void)flags;
    if (!s)
        return -ENOTSOCK;
    if (s->shut)
        return -EPIPE;
    if (addr) {
        r = d_parse_addr(addr, alen, &ip, &port);
        if (r != 0)
            return r;
    } else if (s->connected) {
        ip = s->raddr;
        port = s->rport;
    } else {
        return -EDESTADDRREQ;
    }
    r = d_udp_tx(s, (const uint8_t *)buf, len, ip, port);
    return r == 0 ? (long)len : r;
}

long __deltaos_recvfrom(int fd, void *buf, unsigned len, int flags,
                        void *addr, void *alenp)
{
    struct d_sock *s = d_sock_get(fd);
    if (!s)
        return -ENOTSOCK;
    if (s->shut && s->qc == 0)
        return 0;
    for (;;) {
        if (s->qc > 0) {
            struct d_pkt *pkt = &s->q[s->qh];
            unsigned n = pkt->len < len ? pkt->len : len;
            cpy8((uint8_t *)buf, pkt->data, n);
            if (addr && alenp)
                d_fill_addr(addr, alenp, pkt->sip, pkt->sport);
            s->qh = (s->qh + 1) % D_UDP_QMAX;
            s->qc--;
            return (long)n;
        }
        if (flags & DN_MSG_DONTWAIT)
            return -EAGAIN;
        if (__deltaos_signal_pending())
            return -EINTR;
        (void)d_net_poll_once();
        if (s->qc > 0)
            continue;
        (void)nraw(DN_SYS_SLEEP_IDLE, 1, 0, 0, 0, 0, 0);
    }
}

long __deltaos_shutdown(int fd, int how)
{
    struct d_sock *s = d_sock_get(fd);
    (void)how;
    if (!s)
        return -ENOTSOCK;
    s->shut = 1;
    return 0;
}

long __deltaos_setsockopt(int fd, int level, int opt, const void *val,
                          unsigned len)
{
    (void)level; (void)opt; (void)val; (void)len;
    if (!d_sock_get(fd))
        return -ENOTSOCK;
    return 0;
}

long __deltaos_getsockopt(int fd, int level, int opt, void *val,
                          void *lenp)
{
    (void)level; (void)opt;
    if (!d_sock_get(fd))
        return -ENOTSOCK;
    if (val && lenp) {
        unsigned al = *(unsigned *)lenp;
        if (al >= sizeof(int)) {
            *(int *)val = 0;
            *(unsigned *)lenp = (unsigned)sizeof(int);
        }
    }
    return 0;
}

long __deltaos_getsockname(int fd, void *addr, void *lenp)
{
    struct d_sock *s = d_sock_get(fd);
    if (!s)
        return -ENOTSOCK;
    d_fill_addr(addr, lenp, s->laddr ? s->laddr : d_ip, s->lport);
    return 0;
}

long __deltaos_getpeername(int fd, void *addr, void *lenp)
{
    struct d_sock *s = d_sock_get(fd);
    if (!s)
        return -ENOTSOCK;
    if (!s->connected)
        return -ENOTCONN;
    d_fill_addr(addr, lenp, s->raddr, s->rport);
    return 0;
}

struct d_pollfd {
    int fd;
    short events;
    short revents;
};

static short d_sock_poll_events(struct d_sock *s, short events)
{
    short rev = 0;
    if (!s)
        return 0;
    if ((events & DN_POLLIN) && s->qc > 0)
        rev |= DN_POLLIN;
    if ((events & DN_POLLOUT) && !s->shut)
        rev |= DN_POLLOUT;
    if (s->shut)
        rev |= DN_POLLHUP;
    return rev;
}

long __deltaos_poll(void *fds, unsigned nfds, int timeout_ms)
{
    struct d_pollfd *pf = (struct d_pollfd *)fds;
    uint32_t start_ms = 0;
    unsigned i;
    if (!pf && nfds)
        return -EFAULT;
    if (timeout_ms > 0)
        start_ms = (uint32_t)nraw(DN_SYS_SLEEP_IDLE, 0, 0, 0, 0, 0, 0);
    /* SYS_SLEEP_IDLE(0) не генерирует uptime; используем raw time. */
    if (timeout_ms > 0)
        start_ms = (uint32_t)nraw(168, 0, 0, 0, 0, 0, 0);
    for (;;) {
        int ready = 0;
        (void)d_net_poll_once();
        for (i = 0; i < nfds; i++) {
            struct d_sock *s;
            pf[i].revents = 0;
            if (pf[i].fd < 0)
                continue;
            s = d_sock_get(pf[i].fd);
            if (!s)
                continue;
            pf[i].revents = d_sock_poll_events(s, pf[i].events);
            if (pf[i].revents)
                ready++;
        }
        if (ready || timeout_ms == 0)
            return ready;
        if (__deltaos_signal_pending())
            return -EINTR;
        if (timeout_ms > 0) {
            uint32_t now = (uint32_t)nraw(168, 0, 0, 0, 0, 0, 0);
            if ((uint32_t)(now - start_ms) >= (uint32_t)timeout_ms)
                return 0;
        }
        (void)nraw(DN_SYS_SLEEP_IDLE, 1, 0, 0, 0, 0, 0);
    }
}

long __deltaos_ppoll(void *fds, unsigned nfds, const void *ts,
                     const void *sigmask, unsigned sigsz)
{
    int timeout = -1;
    (void)sigmask;
    (void)sigsz;
    if (ts) {
        const long *t = (const long *)ts;
        long ms;
        if (t[0] < 0 || t[1] < 0)
            return -EINVAL;
        ms = t[0] * 1000L + (t[1] + 999999L) / 1000000L;
        if (ms > 0x7fffffffL)
            ms = 0x7fffffffL;
        timeout = (int)ms;
    }
    return __deltaos_poll(fds, nfds, timeout);
}

static int d_fdset_isset(const uint8_t *set, int fd)
{
    unsigned word = (unsigned)fd / 64u;
    unsigned bit = (unsigned)fd % 64u;
    const uint64_t *p = (const uint64_t *)set;
    return (p[word] & (1ULL << bit)) != 0;
}

static void d_fdset_clear(uint8_t *set, int fd)
{
    unsigned word = (unsigned)fd / 64u;
    unsigned bit = (unsigned)fd % 64u;
    uint64_t *p = (uint64_t *)set;
    p[word] &= ~(1ULL << bit);
}

static long d_select_common(int nfds, void *rfds, void *wfds, void *efds,
                            int timeout_ms)
{
    uint32_t start_ms = 0;
    int i;
    if (nfds < 0)
        return -EINVAL;
    if (nfds > 1024)
        nfds = 1024;
    if (timeout_ms > 0)
        start_ms = (uint32_t)nraw(168, 0, 0, 0, 0, 0, 0);
    for (;;) {
        int ready = 0;
        (void)d_net_poll_once();
        for (i = 0; i < nfds; i++) {
            int wr = rfds && d_fdset_isset((const uint8_t *)rfds, i);
            int ww = wfds && d_fdset_isset((const uint8_t *)wfds, i);
            int we = efds && d_fdset_isset((const uint8_t *)efds, i);
            struct d_sock *s;
            short ev = 0;
            int ok = 0;
            if (!wr && !ww && !we)
                continue;
            if (wr)
                ev |= DN_POLLIN;
            if (ww)
                ev |= DN_POLLOUT;
            s = d_sock_get(i);
            if (s) {
                short rev = d_sock_poll_events(s, ev);
                int r_ok = wr && (rev & DN_POLLIN);
                int w_ok = ww && (rev & DN_POLLOUT);
                int e_ok = we && (rev & (DN_POLLHUP | DN_POLLERR));
                if (r_ok || w_ok || e_ok)
                    ok = 1;
                if (!r_ok)
                    ready = ready; /* ниже очищаем бит */
                if (!w_ok && ww)
                    d_fdset_clear((uint8_t *)wfds, i);
                if (!r_ok && wr)
                    d_fdset_clear((uint8_t *)rfds, i);
                if (!e_ok && we)
                    d_fdset_clear((uint8_t *)efds, i);
                if (ok)
                    ready++;
            } else {
                if (wr)
                    d_fdset_clear((uint8_t *)rfds, i);
                if (ww)
                    d_fdset_clear((uint8_t *)wfds, i);
                if (we)
                    d_fdset_clear((uint8_t *)efds, i);
            }
        }
        if (ready || timeout_ms == 0)
            return ready;
        if (__deltaos_signal_pending())
            return -EINTR;
        if (timeout_ms > 0) {
            uint32_t now = (uint32_t)nraw(168, 0, 0, 0, 0, 0, 0);
            if ((uint32_t)(now - start_ms) >= (uint32_t)timeout_ms)
                return 0;
        }
        (void)nraw(DN_SYS_SLEEP_IDLE, 1, 0, 0, 0, 0, 0);
    }
}

long __deltaos_select(int nfds, void *rfds, void *wfds, void *efds,
                      const void *timeout)
{
    int ms = -1;
    if (timeout) {
        const long *tv = (const long *)timeout;
        long v;
        if (tv[0] < 0 || tv[1] < 0)
            return -EINVAL;
        v = tv[0] * 1000L + (tv[1] + 999L) / 1000L;
        if (v > 0x7fffffffL)
            v = 0x7fffffffL;
        ms = (int)v;
    }
    return d_select_common(nfds, rfds, wfds, efds, ms);
}

long __deltaos_pselect6(int nfds, void *rfds, void *wfds, void *efds,
                        const void *ts, const void *sigmask)
{
    int ms = -1;
    (void)sigmask;
    if (ts) {
        const long *t = (const long *)ts;
        long v;
        if (t[0] < 0 || t[1] < 0)
            return -EINVAL;
        v = t[0] * 1000L + (t[1] + 999999L) / 1000000L;
        if (v > 0x7fffffffL)
            v = 0x7fffffffL;
        ms = (int)v;
    }
    return d_select_common(nfds, rfds, wfds, efds, ms);
}

long __deltaos_fcntl(int fd, int cmd, long arg)
{
    (void)arg;
    if (__deltaos_is_socket_fd(fd))
        return 0;
    if (cmd == 1 || cmd == 2 || cmd == 3 || cmd == 4)
        return 0; /* F_GETFD/F_SETFD/F_GETFL/F_SETFL */
    return -EINVAL;
}
