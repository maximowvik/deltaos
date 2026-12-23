/* programs/nettest — проверка внешнего сетевого драйвера e1000 и netdev-моста:
 * находит eth0, отправляет ARP-запрос шлюзу QEMU 10.0.2.2 и ждёт ARP-ответ. */
#include "libdelta.h"

static int name_eq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int find_eth0(struct sys_net_info *out)
{
    unsigned i;

    for (i = 0; i < 16u; i++) {
        struct sys_net_info info;
        if (!delta_net_stats(i, &info))
            break;
        if (name_eq(info.name, "eth0")) {
            if (out)
                *out = info;
            return (int)i;
        }
    }
    return -1;
}

static char *append_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *append_uint(char *p, unsigned v)
{
    char tmp[12];
    unsigned n = 0;

    if (v == 0) {
        *p++ = '0';
        return p;
    }
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *append_hex2(char *p, unsigned v)
{
    static const char d[] = "0123456789ABCDEF";
    *p++ = d[(v >> 4) & 0xFu];
    *p++ = d[v & 0xFu];
    return p;
}

static void build_arp_request(uint8_t *pkt, const uint8_t mac[6])
{
    unsigned i;
    for (i = 0; i < 42u; i++)
        pkt[i] = 0;
    for (i = 0; i < 6u; i++) {
        pkt[i] = 0xFFu;
        pkt[6u + i] = mac[i];
        pkt[22u + i] = mac[i];
    }
    pkt[12] = 0x08; pkt[13] = 0x06;
    pkt[14] = 0x00; pkt[15] = 0x01;
    pkt[16] = 0x08; pkt[17] = 0x00;
    pkt[18] = 6; pkt[19] = 4;
    pkt[20] = 0x00; pkt[21] = 0x01;
    pkt[28] = 10; pkt[29] = 0; pkt[30] = 2; pkt[31] = 15;
    pkt[38] = 10; pkt[39] = 0; pkt[40] = 2; pkt[41] = 2;
}

int delta_main(unsigned drive)
{
    struct sys_net_info info;
    int idx;
    uint8_t pkt[64];
    uint8_t rx[1536];
    uint32_t start;
    int got_reply = 0;
    char line[192];
    char *p;

    (void)drive;
    idx = find_eth0(&info);
    if (idx < 0) {
        delta_serial_print("NETTEST: eth0 missing\n");
        return 1;
    }
    if (!info.up) {
        (void)delta_net_open("eth0");
        if (!delta_net_stats((unsigned)idx, &info) || !info.up) {
            delta_serial_print("NETTEST: eth0 open failed\n");
            return 1;
        }
    }
    p = line;
    p = append_str(p, "NETTEST: eth0 mac=");
    for (unsigned i = 0; i < 6u; i++) {
        if (i) *p++ = ':';
        p = append_hex2(p, info.mac[i]);
    }
    p = append_str(p, " up=");
    p = append_uint(p, info.up);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);

    build_arp_request(pkt, info.mac);
    start = delta_uptime_ms();
    {
        uint32_t next_send = start;
        while ((uint32_t)(delta_uptime_ms() - start) < 8000u) {
            int n;
            uint32_t now = delta_uptime_ms();
            if ((int32_t)(now - next_send) >= 0) {
                (void)delta_net_send("eth0", pkt, 42u);
                next_send = now + 1000u;
            }
            n = delta_net_recv("eth0", rx, sizeof(rx));
            if (n >= 42 && rx[12] == 0x08 && rx[13] == 0x06 &&
                rx[20] == 0x00 && rx[21] == 0x02 &&
                rx[28] == 10 && rx[29] == 0 && rx[30] == 2 && rx[31] == 2) {
                got_reply = 1;
                break;
            }
            delta_yield();
        }
    }
    if (!got_reply) {
        delta_serial_print("NETTEST: ARP timeout\n");
        return 1;
    }
    (void)delta_net_stats((unsigned)idx, &info);
    p = line;
    p = append_str(p, "NETTEST: ARP reply ok tx=");
    p = append_uint(p, info.tx_packets);
    p = append_str(p, " rx=");
    p = append_uint(p, info.rx_packets);
    p = append_str(p, "\nNETTEST: PASS\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}
