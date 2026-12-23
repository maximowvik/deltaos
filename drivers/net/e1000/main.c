/* drivers/net/e1000/main.c — внешний сетевой драйвер Intel e1000 для DeltaOS.
 *
 * Адаптация базовой логики Linux drivers/net/ethernet/intel/e1000:
 * инициализация PCI/MMIO, чтение MAC из EEPROM, кольца RX/TX через DMA и
 * polled-обслуживание. Доступ к оборудованию идёт через HAL-мост SYS_DRV_*,
 * а кадры — через netdev-мост SYS_DRV_NET_* (драйвер остаётся постоянным
 * процессом delta-driver.elf и обслуживает интерфейс в delta_driver_service).
 */
#include "driver_entry.h"
#include "libdelta.h"

#define E1000_VENDOR             0x8086u
#define E1000_DEV_82543GC        0x1004u
#define E1000_DEV_82540EM        0x100Eu
#define E1000_DEV_82545EM        0x100Fu

#define E1000_CTRL               0x0000u
#define E1000_STATUS             0x0008u
#define E1000_EERD               0x0014u
#define E1000_ICR                0x00C0u
#define E1000_IMC                0x00D8u
#define E1000_RCTL               0x0100u
#define E1000_TCTL               0x0400u
#define E1000_TIPG               0x0410u
#define E1000_RDBAL              0x2800u
#define E1000_RDBAH              0x2804u
#define E1000_RDLEN              0x2808u
#define E1000_RDH                0x2810u
#define E1000_RDT                0x2818u
#define E1000_TDBAL              0x3800u
#define E1000_TDBAH              0x3804u
#define E1000_TDLEN              0x3808u
#define E1000_TDH                0x3810u
#define E1000_TDT                0x3818u
#define E1000_MTA                0x5200u
#define E1000_RAL0               0x5400u
#define E1000_RAH0               0x5404u

#define E1000_CTRL_RST           0x04000000u
#define E1000_CTRL_SLU           0x00000040u
#define E1000_STATUS_LU          0x00000002u
#define E1000_EERD_START         0x00000001u
#define E1000_EERD_DONE          0x00000010u
#define E1000_RAH_AV             0x80000000u

#define E1000_RCTL_EN            0x00000002u
#define E1000_RCTL_BAM           0x00008000u
#define E1000_RCTL_SECRC         0x04000000u
#define E1000_TCTL_EN            0x00000002u
#define E1000_TCTL_PSP           0x00000008u
#define E1000_TCTL_CT_SHIFT      4u
#define E1000_TCTL_COLD_SHIFT    12u
#define E1000_TIPG_VALUE         (10u | (8u << 10) | (6u << 20))

#define E1000_TXD_CMD_EOP        0x01u
#define E1000_TXD_CMD_IFCS       0x02u
#define E1000_TXD_CMD_RS         0x08u
#define E1000_TXD_STAT_DD        0x01u
#define E1000_RXD_STAT_DD        0x01u
#define E1000_RXD_STAT_EOP       0x02u

#define E1000_RX_RING_COUNT      32u
#define E1000_TX_RING_COUNT      8u
#define E1000_BUF_SIZE           2048u
#define E1000_MAX_FRAME          1536u

#define E1000_RX_DESC_OFF        0u
#define E1000_TX_DESC_OFF        1024u
#define E1000_RX_BUF_OFF         2048u
#define E1000_TX_BUF_OFF         (E1000_RX_BUF_OFF + \
                                  E1000_RX_RING_COUNT * E1000_BUF_SIZE)
#define E1000_DMA_TOTAL          (E1000_TX_BUF_OFF + E1000_BUF_SIZE)

typedef struct __attribute__((packed)) e1000_rx_desc {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
} e1000_rx_desc_t;

typedef struct __attribute__((packed)) e1000_tx_desc {
    uint64_t addr;
    uint16_t length;
    uint8_t cso;
    uint8_t cmd;
    uint8_t status;
    uint8_t css;
    uint16_t special;
} e1000_tx_desc_t;

static struct {
    volatile uint32_t *mmio;
    uint8_t *dma;
    uint32_t dma_phys;
    int pci;
    int net_slot;
    int registered;
    int ready;
    int link;
    int tx_busy;
    uint32_t tx_next;
    uint32_t tx_pending;
    uint32_t rx_next;
    uint8_t mac[6];
    uint8_t tx_pkt[E1000_MAX_FRAME];
    uint32_t tx_packets;
    uint32_t rx_packets;
    uint32_t rx_drops;
} g_e1000;

static void e1000_barrier(void)
{
    __asm__ volatile("mfence" ::: "memory");
}

static uint32_t e1000_read(unsigned reg)
{
    return g_e1000.mmio[reg >> 2];
}

static void e1000_write(unsigned reg, uint32_t value)
{
    e1000_barrier();
    g_e1000.mmio[reg >> 2] = value;
    e1000_barrier();
}

static char *e_append_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *e_append_uint(char *p, unsigned value)
{
    char tmp[12];
    unsigned n = 0;

    if (value == 0) {
        *p++ = '0';
        return p;
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *e_append_hex2(char *p, unsigned value)
{
    static const char digits[] = "0123456789ABCDEF";
    *p++ = digits[(value >> 4) & 0xFu];
    *p++ = digits[value & 0xFu];
    return p;
}

static int e1000_eeprom_read(unsigned addr, uint16_t *out)
{
    unsigned i;

    if (!out || addr > 0xFFu)
        return -1;
    e1000_write(E1000_EERD, E1000_EERD_START | (addr << 8));
    for (i = 0; i < 20000u; i++) {
        uint32_t v = e1000_read(E1000_EERD);
        if (v & E1000_EERD_DONE) {
            *out = (uint16_t)((v >> 16) & 0xFFFFu);
            return 0;
        }
        if ((i & 0x3FFu) == 0x3FFu)
            delta_yield();
    }
    return -1;
}

static int e1000_mac_valid(const uint8_t mac[6])
{
    int all_zero = 1, all_ff = 1;
    unsigned i;

    for (i = 0; i < 6u; i++) {
        if (mac[i] != 0x00u)
            all_zero = 0;
        if (mac[i] != 0xFFu)
            all_ff = 0;
    }
    return !all_zero && !all_ff;
}

static void e1000_read_mac(void)
{
    uint16_t w0 = 0, w1 = 0, w2 = 0;

    if (e1000_eeprom_read(0, &w0) == 0 &&
        e1000_eeprom_read(1, &w1) == 0 &&
        e1000_eeprom_read(2, &w2) == 0) {
        g_e1000.mac[0] = (uint8_t)(w0 & 0xFFu);
        g_e1000.mac[1] = (uint8_t)((w0 >> 8) & 0xFFu);
        g_e1000.mac[2] = (uint8_t)(w1 & 0xFFu);
        g_e1000.mac[3] = (uint8_t)((w1 >> 8) & 0xFFu);
        g_e1000.mac[4] = (uint8_t)(w2 & 0xFFu);
        g_e1000.mac[5] = (uint8_t)((w2 >> 8) & 0xFFu);
        if (e1000_mac_valid(g_e1000.mac))
            return;
    }
    {
        uint32_t ral = e1000_read(E1000_RAL0);
        uint32_t rah = e1000_read(E1000_RAH0);
        g_e1000.mac[0] = (uint8_t)(ral & 0xFFu);
        g_e1000.mac[1] = (uint8_t)((ral >> 8) & 0xFFu);
        g_e1000.mac[2] = (uint8_t)((ral >> 16) & 0xFFu);
        g_e1000.mac[3] = (uint8_t)((ral >> 24) & 0xFFu);
        g_e1000.mac[4] = (uint8_t)(rah & 0xFFu);
        g_e1000.mac[5] = (uint8_t)((rah >> 8) & 0xFFu);
    }
}

static int e1000_reset(void)
{
    unsigned i;

    e1000_write(E1000_CTRL, e1000_read(E1000_CTRL) | E1000_CTRL_RST);
    delta_sleep(1);
    for (i = 0; i < 100u; i++) {
        if (!(e1000_read(E1000_CTRL) & E1000_CTRL_RST))
            break;
        delta_sleep(1);
    }
    if (e1000_read(E1000_CTRL) & E1000_CTRL_RST)
        return -1;
    e1000_write(E1000_IMC, 0xFFFFFFFFu);
    (void)e1000_read(E1000_ICR);
    e1000_write(E1000_CTRL, e1000_read(E1000_CTRL) | E1000_CTRL_SLU);
    return 0;
}

static void e1000_clear_mta(void)
{
    unsigned i;

    for (i = 0; i < 128u; i++)
        e1000_write(E1000_MTA + i * 4u, 0);
}

static void e1000_setup_rings(void)
{
    volatile e1000_rx_desc_t *rx;
    volatile e1000_tx_desc_t *tx;
    unsigned i;

    rx = (volatile e1000_rx_desc_t *)(void *)
         (g_e1000.dma + E1000_RX_DESC_OFF);
    tx = (volatile e1000_tx_desc_t *)(void *)
         (g_e1000.dma + E1000_TX_DESC_OFF);
    for (i = 0; i < E1000_RX_RING_COUNT; i++) {
        rx[i].addr = (uint64_t)(g_e1000.dma_phys + E1000_RX_BUF_OFF +
                                i * E1000_BUF_SIZE);
        rx[i].length = 0;
        rx[i].checksum = 0;
        rx[i].status = 0;
        rx[i].errors = 0;
        rx[i].special = 0;
    }
    for (i = 0; i < E1000_TX_RING_COUNT; i++) {
        tx[i].addr = 0;
        tx[i].length = 0;
        tx[i].cso = 0;
        tx[i].cmd = 0;
        tx[i].status = 0;
        tx[i].css = 0;
        tx[i].special = 0;
    }
    e1000_barrier();

    e1000_write(E1000_RDBAL,
                (uint32_t)(g_e1000.dma_phys + E1000_RX_DESC_OFF));
    e1000_write(E1000_RDBAH, 0);
    e1000_write(E1000_RDLEN, E1000_RX_RING_COUNT * 16u);
    e1000_write(E1000_RDH, 0);
    e1000_write(E1000_RDT, E1000_RX_RING_COUNT - 1u);

    e1000_write(E1000_TDBAL,
                (uint32_t)(g_e1000.dma_phys + E1000_TX_DESC_OFF));
    e1000_write(E1000_TDBAH, 0);
    e1000_write(E1000_TDLEN, E1000_TX_RING_COUNT * 16u);
    e1000_write(E1000_TDH, 0);
    e1000_write(E1000_TDT, 0);
}

static void e1000_start(void)
{
    e1000_write(E1000_RCTL,
                E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SECRC);
    e1000_write(E1000_TCTL,
                E1000_TCTL_EN | E1000_TCTL_PSP |
                (0x10u << E1000_TCTL_CT_SHIFT) |
                (0x40u << E1000_TCTL_COLD_SHIFT));
    e1000_write(E1000_TIPG, E1000_TIPG_VALUE);
}

static void e1000_cleanup_net(void)
{
    if (g_e1000.registered) {
        (void)delta_drv_net_unregister(g_e1000.net_slot);
        g_e1000.registered = 0;
    }
}

static int e1000_link_status(void)
{
    return (e1000_read(E1000_STATUS) & E1000_STATUS_LU) ? 1 : 0;
}

static void e1000_update_link(void)
{
    int link = e1000_link_status();

    if (link == g_e1000.link)
        return;
    g_e1000.link = link;
    {
        char line[40];
        char *p = line;
        p = e_append_str(p, "E1000 link=");
        p = e_append_str(p, link ? "up\n" : "down\n");
        *p = '\0';
        delta_serial_print(line);
    }
}

static int e1000_init(unsigned arg)
{
    static const uint16_t ids[] = {
        E1000_DEV_82540EM, E1000_DEV_82545EM, E1000_DEV_82543GC
    };
    unsigned i;
    int pci = -1;
    uint32_t bar0, command;
    uint64_t phys;
    int slot;
    char line[160];
    char *p;

    (void)arg;
    for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        pci = delta_drv_pci_find(E1000_VENDOR, ids[i]);
        if (pci >= 0)
            break;
    }
    if (pci < 0) {
        delta_serial_print("E1000: device not present\n");
        return 0;
    }

    g_e1000.pci = pci;
    g_e1000.net_slot = -1;
    g_e1000.registered = 0;
    g_e1000.ready = 0;
    g_e1000.tx_busy = 0;
    g_e1000.tx_next = 0;
    g_e1000.tx_pending = 0;
    g_e1000.rx_next = 0;
    g_e1000.tx_packets = 0;
    g_e1000.rx_packets = 0;
    g_e1000.rx_drops = 0;

    command = delta_drv_pci_read((unsigned)pci, 0x04u);
    (void)delta_drv_pci_write((unsigned)pci, 0x04u, command | 0x0006u);
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10u);
    if ((bar0 & 1u) || (bar0 & ~0xFu) == 0u) {
        delta_serial_print("E1000 ERROR: invalid MMIO BAR0\n");
        return 1;
    }
    phys = (uint64_t)(bar0 & ~0xFu);
    if ((bar0 & 0x6u) == 0x4u)
        phys |= (uint64_t)delta_drv_pci_read((unsigned)pci, 0x14u) << 32;
    g_e1000.mmio = (volatile uint32_t *)delta_drv_mmio_map(phys, 0x20000u);
    if (!g_e1000.mmio) {
        delta_serial_print("E1000 ERROR: MMIO map failed\n");
        return 1;
    }
    g_e1000.dma = (uint8_t *)delta_drv_dma_alloc(E1000_DMA_TOTAL,
                                                  &g_e1000.dma_phys);
    if (!g_e1000.dma || !g_e1000.dma_phys) {
        delta_serial_print("E1000 ERROR: DMA allocation failed\n");
        return 1;
    }

    if (e1000_reset() != 0) {
        delta_serial_print("E1000 ERROR: reset timeout\n");
        return 1;
    }
    e1000_read_mac();
    if (!e1000_mac_valid(g_e1000.mac)) {
        delta_serial_print("E1000 ERROR: invalid MAC address\n");
        return 1;
    }
    e1000_write(E1000_RAL0,
                (uint32_t)g_e1000.mac[0] |
                ((uint32_t)g_e1000.mac[1] << 8) |
                ((uint32_t)g_e1000.mac[2] << 16) |
                ((uint32_t)g_e1000.mac[3] << 24));
    e1000_write(E1000_RAH0,
                (uint32_t)g_e1000.mac[4] |
                ((uint32_t)g_e1000.mac[5] << 8) | E1000_RAH_AV);
    e1000_clear_mta();
    e1000_setup_rings();
    e1000_start();
    delta_sleep(2);
    g_e1000.link = e1000_link_status();

    slot = delta_drv_net_register("eth0", g_e1000.mac, 1500u);
    if (slot < 0) {
        delta_serial_print("E1000 ERROR: netdev register failed\n");
        return 1;
    }
    g_e1000.net_slot = slot;
    g_e1000.registered = 1;
    g_e1000.ready = 1;

    p = line;
    p = e_append_str(p, "E1000 ready mac=");
    for (i = 0; i < 6u; i++) {
        if (i)
            *p++ = ':';
        p = e_append_hex2(p, g_e1000.mac[i]);
    }
    p = e_append_str(p, g_e1000.link ? " link=up" : " link=down");
    p = e_append_str(p, " net=eth0 slot=");
    p = e_append_uint(p, (unsigned)slot);
    p = e_append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

static void e1000_service_tx(void)
{
    volatile e1000_tx_desc_t *tx;
    int n;

    tx = (volatile e1000_tx_desc_t *)(void *)
         (g_e1000.dma + E1000_TX_DESC_OFF);
    if (g_e1000.tx_busy) {
        e1000_barrier();
        if (!(tx[g_e1000.tx_pending].status & E1000_TXD_STAT_DD))
            return;
        tx[g_e1000.tx_pending].status = 0;
        g_e1000.tx_busy = 0;
    }
    /* В VirtualBox E1000 поднимает link с задержкой (LinkUpDelay ~3 с).
     * Пакет остаётся в очереди netdev-моста, пока линк не станет up. */
    if (!g_e1000.link)
        return;
    n = delta_drv_net_tx_pop(g_e1000.net_slot, g_e1000.tx_pkt,
                             sizeof(g_e1000.tx_pkt));
    if (n <= 0)
        return;
    if ((unsigned)n > E1000_MAX_FRAME)
        n = (int)E1000_MAX_FRAME;
    {
        uint8_t *dst = g_e1000.dma + E1000_TX_BUF_OFF;
        unsigned i;
        for (i = 0; i < (unsigned)n; i++)
            dst[i] = g_e1000.tx_pkt[i];
    }
    e1000_barrier();
    tx[g_e1000.tx_next].addr =
        (uint64_t)(g_e1000.dma_phys + E1000_TX_BUF_OFF);
    tx[g_e1000.tx_next].length = (uint16_t)n;
    tx[g_e1000.tx_next].cso = 0;
    tx[g_e1000.tx_next].cmd =
        E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;
    tx[g_e1000.tx_next].status = 0;
    tx[g_e1000.tx_next].css = 0;
    tx[g_e1000.tx_next].special = 0;
    e1000_barrier();
    g_e1000.tx_pending = g_e1000.tx_next;
    g_e1000.tx_next = (g_e1000.tx_next + 1u) % E1000_TX_RING_COUNT;
    e1000_write(E1000_TDT, g_e1000.tx_next);
    g_e1000.tx_busy = 1;
    g_e1000.tx_packets++;
}

static void e1000_service_rx(void)
{
    volatile e1000_rx_desc_t *rx;
    unsigned processed;

    rx = (volatile e1000_rx_desc_t *)(void *)
         (g_e1000.dma + E1000_RX_DESC_OFF);
    for (processed = 0; processed < E1000_RX_RING_COUNT; processed++) {
        uint32_t idx = g_e1000.rx_next;
        uint32_t status, errors, len;
        uint8_t *buf;

        e1000_barrier();
        status = rx[idx].status;
        if (!(status & E1000_RXD_STAT_DD))
            break;
        errors = rx[idx].errors;
        len = rx[idx].length;
        buf = g_e1000.dma + E1000_RX_BUF_OFF + idx * E1000_BUF_SIZE;
        if ((status & E1000_RXD_STAT_EOP) && errors == 0 &&
            len > 0 && len <= E1000_MAX_FRAME) {
            if (delta_drv_net_rx_push(g_e1000.net_slot, buf, len) == 0)
                g_e1000.rx_packets++;
            else
                g_e1000.rx_drops++;
        } else {
            g_e1000.rx_drops++;
        }
        rx[idx].status = 0;
        rx[idx].errors = 0;
        rx[idx].length = 0;
        rx[idx].checksum = 0;
        rx[idx].special = 0;
        e1000_barrier();
        e1000_write(E1000_RDT, idx);
        g_e1000.rx_next = (idx + 1u) % E1000_RX_RING_COUNT;
    }
}

int delta_driver_service(void)
{
    if (!g_e1000.ready)
        return 0;
    e1000_update_link();
    e1000_service_tx();
    e1000_service_rx();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return g_e1000.ready ? 1u : 0u;
}

static void e1000_exit(void)
{
    if (!g_e1000.ready)
        return;
    e1000_cleanup_net();
    if (g_e1000.mmio) {
        e1000_write(E1000_IMC, 0xFFFFFFFFu);
        e1000_write(E1000_RCTL, 0);
        e1000_write(E1000_TCTL, 0);
    }
    g_e1000.ready = 0;
}

DELTA_DRIVER_REGISTER("e1000", "1.0.0", "net", e1000_init, e1000_exit);
