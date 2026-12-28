#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/block_rpc.h"
#include "kernel/syscall.h"

#define DMA_SIZE 4096u
#define DATA_OFF 64u
#define CSW_OFF  3072u

static struct sys_usb_dev_info g_dev;
static uint8_t *g_dma;
static uint32_t g_phys;
static uint32_t g_sectors;
static uint32_t g_tag = 1;
static int g_ready;
static int g_slot = -1;
static unsigned g_ejected_addr;
static uint32_t g_next_check_ms;
static uint8_t g_iobuf[BLOCK_RPC_MAX_DATA];

static void zero_bytes(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--) *b++ = 0;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static int bulk_xfer(unsigned ep, unsigned maxp, unsigned off, unsigned len,
                     int data_in, uint32_t timeout)
{
    struct sys_usb_xfer x;
    uint8_t *p = (uint8_t *)&x;
    int r;

    if (!g_ready || !g_dma || off + len > DMA_SIZE)
        return -1;
    zero_bytes(&x, sizeof(x));
    x.addr = g_dev.addr;
    x.ep = ep;
    x.type = SYS_USB_XFER_BULK;
    x.maxp = maxp ? maxp : 64u;
    x.low_speed = g_dev.low_speed;
    x.data_phys = g_phys + off;
    x.data_len = len;
    x.data_in = data_in;
    x.reserved = g_dev.reserved[0];
    x.timeout_ms = timeout ? timeout : 2000u;
    r = delta_drv_usb_xfer(&x);
    (void)p;
    return r;
}

static int scsi_cmd(const uint8_t *cdb, unsigned cdb_len,
                    unsigned data_len, int data_in)
{
    uint8_t *cbw = g_dma;
    uint8_t *csw = g_dma + CSW_OFF;
    uint32_t tag = g_tag++;
    int r;

    zero_bytes(cbw, 32);
    put_le32(cbw, 0x43425355u);
    put_le32(cbw + 4, tag);
    put_le32(cbw + 8, data_len);
    cbw[12] = data_in ? 0x80u : 0x00u;
    cbw[13] = 0;
    cbw[14] = (uint8_t)cdb_len;
    for (unsigned i = 0; i < cdb_len && i < 16u; i++)
        cbw[15 + i] = cdb[i];
    r = bulk_xfer(g_dev.ep_bulk_out, g_dev.bulk_out_maxp, 0, 31, 0, 2000);
    if (r < 0)
        return -1;
    if (data_len) {
        r = bulk_xfer(data_in ? g_dev.ep_bulk_in : g_dev.ep_bulk_out,
                      data_in ? g_dev.bulk_in_maxp : g_dev.bulk_out_maxp,
                      DATA_OFF, data_len, data_in, 3000);
        if (r < 0)
            return -1;
    }
    r = bulk_xfer(g_dev.ep_bulk_in, g_dev.bulk_in_maxp, CSW_OFF, 13, 1, 3000);
    if (r < 13 || get_le32(csw) != 0x53425355u || (csw[12] & 1u) != 0)
        return -1;
    return 0;
}

static int read_sectors(uint32_t lba, uint32_t count)
{
    uint8_t cdb[10];
    zero_bytes(cdb, sizeof(cdb));
    cdb[0] = 0x28;
    put_be32(cdb + 2, lba);
    cdb[7] = (uint8_t)(count >> 8);
    cdb[8] = (uint8_t)count;
    return scsi_cmd(cdb, 10, count * 512u, 1);
}

static int write_sectors(uint32_t lba, uint32_t count)
{
    uint8_t cdb[10];
    zero_bytes(cdb, sizeof(cdb));
    cdb[0] = 0x2A;
    put_be32(cdb + 2, lba);
    cdb[7] = (uint8_t)(count >> 8);
    cdb[8] = (uint8_t)count;
    return scsi_cmd(cdb, 10, count * 512u, 0);
}

static void send_reply(uint32_t pid, uint32_t seq, int32_t status,
                       const uint8_t *data, uint32_t total)
{
    uint8_t msg[BLOCK_RPC_MSG_MAX];
    block_rpc_chunk_t *h = (block_rpc_chunk_t *)msg;

    if (status != 0 || !data || total == 0) {
        zero_bytes(msg, BLOCK_RPC_CHUNK_HDR_SIZE);
        h->seq = seq; h->status = status; h->offset = 0; h->total = 0;
        for (unsigned tries = 0; tries < 5000u; tries++) {
            if (delta_ipc_send((int)pid, BLOCK_RPC_RESP_TYPE, msg,
                               BLOCK_RPC_CHUNK_HDR_SIZE) == 0)
                break;
            delta_yield();
        }
        return;
    }
    for (uint32_t off = 0; off < total; ) {
        uint32_t chunk = total - off;
        if (chunk > BLOCK_RPC_CHUNK_DATA_MAX)
            chunk = BLOCK_RPC_CHUNK_DATA_MAX;
        h->seq = seq; h->status = 0; h->offset = off; h->total = total;
        for (uint32_t i = 0; i < chunk; i++)
            msg[BLOCK_RPC_CHUNK_HDR_SIZE + i] = data[off + i];
        for (unsigned tries = 0; tries < 5000u; tries++) {
            if (delta_ipc_send((int)pid, BLOCK_RPC_RESP_TYPE, msg,
                               BLOCK_RPC_CHUNK_HDR_SIZE + chunk) == 0)
                break;
            delta_yield();
        }
        off += chunk;
    }
}

static int recv_write_data(uint32_t seq, uint32_t total)
{
    uint32_t got = 0, start = delta_uptime_ms();
    uint8_t msg[BLOCK_RPC_MSG_MAX];

    while (got < total) {
        int n = delta_ipc_recv(BLOCK_RPC_DATA_TYPE, msg, sizeof(msg));
        if (n >= (int)BLOCK_RPC_CHUNK_HDR_SIZE) {
            block_rpc_data_hdr_t *h = (block_rpc_data_hdr_t *)msg;
            uint32_t chunk = (uint32_t)n - BLOCK_RPC_CHUNK_HDR_SIZE;
            if (h->seq == seq && h->offset == got &&
                chunk <= total - got && got + chunk <= sizeof(g_iobuf)) {
                for (uint32_t i = 0; i < chunk; i++)
                    g_iobuf[got + i] = msg[BLOCK_RPC_CHUNK_HDR_SIZE + i];
                got += chunk;
                continue;
            }
        }
        if ((uint32_t)(delta_uptime_ms() - start) > 3000u)
            return -1;
        delta_yield();
    }
    return 0;
}

static void storage_release_media(int ejected)
{
    if (ejected && g_dev.addr)
        g_ejected_addr = g_dev.addr;
    if (g_slot >= 0)
        (void)delta_drv_block_media(g_slot, 0);
    g_ready = 0;
    g_sectors = 0;
    if (!ejected)
        zero_bytes(&g_dev, sizeof(g_dev));
}

static void handle_block_request(const block_rpc_request_t *req)
{
    uint32_t total = req->count * 512u;

    if (req->op == BLOCK_RPC_OP_EJECT) {
        storage_release_media(1);
        send_reply(req->pid, req->seq, 0, 0, 0);
        return;
    }
    if (!g_ready || total == 0 || total > BLOCK_RPC_MAX_DATA ||
        req->lba + req->count > g_sectors ||
        req->lba + req->count < req->lba) {
        send_reply(req->pid, req->seq, -1, 0, 0);
        return;
    }
    if (req->op == BLOCK_RPC_OP_READ) {
        if (read_sectors(req->lba, req->count) != 0) {
            send_reply(req->pid, req->seq, -1, 0, 0);
            return;
        }
        send_reply(req->pid, req->seq, 0, g_dma + DATA_OFF, total);
    } else if (req->op == BLOCK_RPC_OP_WRITE) {
        if (recv_write_data(req->seq, total) == 0) {
            for (uint32_t i = 0; i < total; i++)
                g_dma[DATA_OFF + i] = g_iobuf[i];
            if (write_sectors(req->lba, req->count) == 0) {
                send_reply(req->pid, req->seq, 0, 0, 0);
                return;
            }
        }
        send_reply(req->pid, req->seq, -1, 0, 0);
    } else {
        send_reply(req->pid, req->seq, -1, 0, 0);
    }
}

static int usb_is_storage(const struct sys_usb_dev_info *d)
{
    return d && (d->kind == SYS_USB_KIND_STORAGE ||
                 (d->interface_class == 8u &&
                  d->interface_subclass == 6u &&
                  d->interface_protocol == 0x50u)) &&
           d->ep_bulk_in && d->ep_bulk_out;
}

static int storage_probe_device(const struct sys_usb_dev_info *d)
{
    uint8_t cdb[16];
    uint32_t last_lba = 0, block_size = 512;

    if (!d || !g_dma)
        return -1;
    g_dev = *d;
    zero_bytes(g_dma, DMA_SIZE);
    g_ready = 1;
    g_tag = 1;
    zero_bytes(cdb, sizeof(cdb));
    cdb[0] = 0x12; cdb[4] = 36; /* INQUIRY */
    if (scsi_cmd(cdb, 6, 36, 1) != 0) {
        delta_serial_print("USB-STORAGE: INQUIRY failed\n");
        g_ready = 0;
        zero_bytes(&g_dev, sizeof(g_dev));
        return -1;
    }
    zero_bytes(cdb, sizeof(cdb));
    cdb[0] = 0x25; /* READ CAPACITY */
    if (scsi_cmd(cdb, 10, 8, 1) != 0) {
        delta_serial_print("USB-STORAGE: READ CAPACITY failed\n");
        g_ready = 0;
        zero_bytes(&g_dev, sizeof(g_dev));
        return -1;
    }
    last_lba = get_be32(g_dma + DATA_OFF);
    block_size = get_be32(g_dma + DATA_OFF + 4);
    if (block_size != 512u) {
        delta_serial_print("USB-STORAGE: unsupported block size\n");
        g_ready = 0;
        zero_bytes(&g_dev, sizeof(g_dev));
        return -1;
    }
    g_sectors = last_lba + 1u;
    if (!g_sectors) {
        g_ready = 0;
        zero_bytes(&g_dev, sizeof(g_dev));
        return -1;
    }
    if (g_slot >= 0) {
        if (delta_drv_block_media(g_slot, g_sectors) != 0)
            g_slot = -1;
    }
    if (g_slot < 0)
        g_slot = delta_drv_block_register(1, g_sectors,
                                          "USB Mass Storage", 1);
    if (g_slot < 0) {
        delta_serial_print("USB-STORAGE: block register failed\n");
        g_ready = 0;
        zero_bytes(&g_dev, sizeof(g_dev));
        return -1;
    }
    delta_serial_print("USB-STORAGE ready\n");
    return 0;
}

static void storage_scan(void)
{
    uint32_t now = delta_uptime_ms();
    int count, i;

    if ((int32_t)(now - g_next_check_ms) < 0)
        return;
    g_next_check_ms = now + 500u;

    if (g_ready) {
        uint8_t cdb[6];
        zero_bytes(cdb, sizeof(cdb));
        cdb[0] = 0x00; /* TEST UNIT READY */
        if (scsi_cmd(cdb, 6, 0, 0) != 0) {
            delta_serial_print("USB-STORAGE: device removed\n");
            storage_release_media(0);
        }
        return;
    }
    count = delta_drv_usb_dev_count();
    /* Если извлечённый накопитель всё ещё в списке, не переинициализируем
     * его; новый адрес означает повторное подключение. */
    for (i = 0; i < count; i++) {
        struct sys_usb_dev_info d;
        if (!delta_drv_usb_dev_info((unsigned)i, &d))
            continue;
        if (!usb_is_storage(&d))
            continue;
        if (g_ejected_addr && d.addr == g_ejected_addr)
            continue;
        if (g_ejected_addr)
            g_ejected_addr = 0;
        if (storage_probe_device(&d) == 0)
            return;
    }
}

int delta_driver_service(void)
{
    for (unsigned i = 0; i < 8u; i++) {
        uint8_t msg[BLOCK_RPC_MSG_MAX];
        int n = delta_ipc_recv(BLOCK_RPC_REQ_TYPE, msg, sizeof(msg));
        if (n < (int)sizeof(block_rpc_request_t))
            break;
        handle_block_request((const block_rpc_request_t *)msg);
    }
    storage_scan();
    return 0;
}

static int storage_init(unsigned arg)
{
    (void)arg;

    g_ready = 0; g_slot = -1; g_sectors = 0;
    g_ejected_addr = 0;
    g_next_check_ms = 0;
    zero_bytes(&g_dev, sizeof(g_dev));
    g_dma = (uint8_t *)delta_drv_dma_alloc(DMA_SIZE, &g_phys);
    if (!g_dma) {
        delta_serial_print("USB-STORAGE: dma alloc failed\n");
        return 0;
    }
    storage_scan();
    if (!g_ready)
        delta_serial_print("USB-STORAGE: device not present\n");
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return 500u;
}

DELTA_DRIVER_REGISTER("usb-storage", "1.0.0", "generic", storage_init, 0);
