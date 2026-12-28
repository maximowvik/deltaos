#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/block_rpc.h"
#include "kernel/syscall.h"

#define NATIVE 2048u

struct ide_ch { uint16_t base, ctrl; };
static const struct ide_ch g_ch[2] = { { 0x1F0, 0x3F6 }, { 0x170, 0x376 } };

static int g_ch_idx = -1;
static int g_slave;
static int g_ready;
static int g_slot = -1;
static uint32_t g_blocks;
static char g_model[48];
static uint8_t g_sector[NATIVE];
static uint32_t g_cache_lba;
static int g_cache_valid;
static uint8_t g_resp[NATIVE];

static uint8_t r8(uint16_t p) { return (uint8_t)delta_drv_io_read(p, 1); }
static void w8(uint16_t p, uint8_t v) { (void)delta_drv_io_write(p, 1, v); }
static uint16_t r16(uint16_t p) { return (uint16_t)delta_drv_io_read(p, 2); }
static void w16(uint16_t p, uint16_t v) { (void)delta_drv_io_write(p, 2, v); }
static void zero_bytes(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--) *b++ = 0;
}

static void ide_delay(unsigned ch)
{
    for (int i = 0; i < 4; i++) (void)r8(g_ch[ch].ctrl);
}

static int ide_wait(unsigned ch, uint8_t mask, uint8_t expect, int err)
{
    for (unsigned i = 0; i < 200000u; i++) {
        uint8_t st = r8(g_ch[ch].base + 7);
        if (st == 0xFF || st == 0)
            return 0;
        if (st & 0x80) continue;
        if (err && (st & 0x21)) return 0;
        if ((st & mask) == expect) return 1;
    }
    return 0;
}

static void ide_select(unsigned ch, int slave)
{
    w8(g_ch[ch].base + 6, (uint8_t)(0xA0 | (slave ? 0x10 : 0)));
    ide_delay(ch);
}

static void model_from_words(const uint16_t *w, char *out, unsigned cap)
{
    unsigned n = 0;
    for (unsigned i = 27; i <= 46 && n + 2 < cap; i++) {
        out[n++] = (char)(w[i] >> 8);
        out[n++] = (char)(w[i] & 0xFF);
    }
    out[n] = '\0';
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\0')) out[--n] = '\0';
}

static int atapi_probe(unsigned ch, int slave, char *model, unsigned mcap)
{
    uint16_t words[256];
    w8(g_ch[ch].ctrl, 2);
    ide_select(ch, slave);
    if (!ide_wait(ch, 8, 0, 0)) return 0;
    for (int i = 2; i <= 5; i++) w8(g_ch[ch].base + i, 0);
    w8(g_ch[ch].base + 7, 0xA1);
    ide_delay(ch);
    if (!ide_wait(ch, 8, 8, 1)) return 0;
    for (unsigned i = 0; i < 256; i++) words[i] = r16(g_ch[ch].base);
    if (!(words[0] & 0x8000) && (words[0] & 0x1F) != 5) return 0;
    model_from_words(words, model, mcap);
    return 1;
}

static int atapi_packet(const uint8_t cdb[12], uint8_t *data, unsigned len)
{
    uint16_t base, ctrl;
    if (g_ch_idx < 0) return 0;
    base = g_ch[g_ch_idx].base; ctrl = g_ch[g_ch_idx].ctrl;
    ide_select(g_ch_idx, g_slave);
    if (!ide_wait(g_ch_idx, 0x48, 0x40, 0)) return 0;
    w8(base + 1, 0); w8(base + 2, 0); w8(base + 3, 0);
    w8(base + 4, (uint8_t)(len & 0xFF));
    w8(base + 5, (uint8_t)(len >> 8));
    w8(base + 7, 0xA0);
    ide_delay(g_ch_idx);
    if (!ide_wait(g_ch_idx, 0x08, 0x08, 1)) return 0;
    for (int i = 0; i < 12; i += 2)
        w16(base, (uint16_t)(cdb[i] | (cdb[i + 1] << 8)));
    ide_delay(g_ch_idx);
    if (len) {
        if (!ide_wait(g_ch_idx, 0x08, 0x08, 1)) return 0;
        for (unsigned i = 0; i < len; i += 2) {
            uint16_t v = r16(base);
            data[i] = (uint8_t)v;
            if (i + 1 < len) data[i + 1] = (uint8_t)(v >> 8);
        }
    }
    (void)ctrl;
    return ide_wait(g_ch_idx, 0x80, 0, 1);
}

static int atapi_ready(void)
{
    static const uint8_t tur[12] = { 0 };
    const uint8_t start[12] = { 0x1B, 0, 0, 0, 1, 0 };
    if (atapi_packet(tur, 0, 0)) return 1;
    (void)atapi_packet(start, 0, 0);
    for (int i = 0; i < 20; i++)
        if (atapi_packet(tur, 0, 0)) return 1;
    return 0;
}

static int read_native(uint32_t lba)
{
    uint8_t cdb[12];
    if (g_cache_valid && g_cache_lba == lba)
        return 1;
    zero_bytes(cdb, sizeof(cdb));
    cdb[0] = 0x28;
    cdb[2] = (uint8_t)(lba >> 24); cdb[3] = (uint8_t)(lba >> 16);
    cdb[4] = (uint8_t)(lba >> 8); cdb[5] = (uint8_t)lba;
    cdb[8] = 1;
    if (!atapi_packet(cdb, g_sector, NATIVE)) return 0;
    g_cache_lba = lba; g_cache_valid = 1;
    return 1;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void send_reply(uint32_t pid, uint32_t seq, int32_t status,
                       const uint8_t *data, uint32_t total)
{
    uint8_t msg[BLOCK_RPC_MSG_MAX];
    block_rpc_chunk_t *h = (block_rpc_chunk_t *)msg;
    if (status != 0 || !data || total == 0) {
        zero_bytes(msg, BLOCK_RPC_CHUNK_HDR_SIZE);
        h->seq = seq; h->status = status; h->offset = 0; h->total = 0;
        for (unsigned t = 0; t < 5000u; t++) {
            if (delta_ipc_send((int)pid, BLOCK_RPC_RESP_TYPE, msg,
                               BLOCK_RPC_CHUNK_HDR_SIZE) == 0) break;
            delta_yield();
        }
        return;
    }
    for (uint32_t off = 0; off < total; ) {
        uint32_t chunk = total - off;
        if (chunk > BLOCK_RPC_CHUNK_DATA_MAX) chunk = BLOCK_RPC_CHUNK_DATA_MAX;
        h->seq = seq; h->status = 0; h->offset = off; h->total = total;
        for (uint32_t i = 0; i < chunk; i++)
            msg[BLOCK_RPC_CHUNK_HDR_SIZE + i] = data[off + i];
        for (unsigned t = 0; t < 5000u; t++) {
            if (delta_ipc_send((int)pid, BLOCK_RPC_RESP_TYPE, msg,
                               BLOCK_RPC_CHUNK_HDR_SIZE + chunk) == 0) break;
            delta_yield();
        }
        off += chunk;
    }
}

static int cd_eject_media(void)
{
    static const uint8_t eject[12] = {
        0x1b, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0 /* START STOP UNIT, LoEj */
    };
    int ok = 0;

    if (g_ch_idx >= 0)
        ok = atapi_packet(eject, 0, 0);
    g_ready = 0;
    g_blocks = 0;
    g_cache_valid = 0;
    if (g_slot >= 0)
        (void)delta_drv_block_media(g_slot, 0);
    return ok ? 0 : -1;
}

static void handle_req(const block_rpc_request_t *req)
{
    uint32_t total = req->count * 512u;
    if (req->op == BLOCK_RPC_OP_EJECT) {
        int rc = cd_eject_media();
        send_reply(req->pid, req->seq, rc, 0, 0);
        return;
    }
    if (req->op != BLOCK_RPC_OP_READ || total == 0 ||
        total > BLOCK_RPC_MAX_DATA || req->lba + req->count > g_blocks * 4u) {
        send_reply(req->pid, req->seq, -1, 0, 0);
        return;
    }
    for (uint32_t i = 0; i < req->count; i++) {
        uint32_t lba = req->lba + i;
        uint32_t native = lba >> 2;
        uint32_t off = (lba & 3u) * 512u;
        if (!read_native(native)) {
            send_reply(req->pid, req->seq, -1, 0, 0);
            return;
        }
        for (uint32_t k = 0; k < 512u; k++)
            g_resp[i * 512u + k] = g_sector[off + k];
    }
    send_reply(req->pid, req->seq, 0, g_resp, total);
}

static void cd_poll_media(void)
{
    uint8_t data[8];
    uint8_t cdb[12];
    uint32_t blocks;

    if (g_ch_idx < 0) {
        int found = 0;
        for (unsigned c = 0; c < 2u && !found; c++) {
            for (int s = 0; s < 2; s++) {
                if (atapi_probe(c, s, g_model, sizeof(g_model))) {
                    g_ch_idx = (int)c;
                    g_slave = s;
                    found = 1;
                    break;
                }
            }
        }
        if (!found)
            return;
    }
    if (!g_ready) {
        if (!atapi_ready())
            return;
        zero_bytes(cdb, sizeof(cdb));
        cdb[0] = 0x25;
        zero_bytes(data, sizeof(data));
        if (!atapi_packet(cdb, data, 8) || be32(data + 4) != NATIVE)
            return;
        blocks = be32(data) + 1u;
        if (!blocks)
            return;
        if (g_slot >= 0) {
            if (delta_drv_block_media(g_slot, blocks * 4u) != 0) {
                g_slot = delta_drv_block_register(0, blocks * 4u, g_model, 0);
                if (g_slot < 0)
                    return;
            }
        } else {
            g_slot = delta_drv_block_register(0, blocks * 4u, g_model, 0);
            if (g_slot < 0)
                return;
        }
        g_blocks = blocks;
        g_ready = 1;
        g_cache_valid = 0;
        delta_serial_print("CD-DVD ready\n");
        return;
    }
    zero_bytes(cdb, sizeof(cdb));
    cdb[0] = 0x25;
    zero_bytes(data, sizeof(data));
    if (!atapi_packet(cdb, data, 8) || be32(data + 4) != NATIVE) {
        g_ready = 0;
        g_blocks = 0;
        g_cache_valid = 0;
        if (g_slot >= 0)
            (void)delta_drv_block_media(g_slot, 0);
        return;
    }
    blocks = be32(data) + 1u;
    if (!blocks) {
        g_ready = 0;
        g_blocks = 0;
        g_cache_valid = 0;
        if (g_slot >= 0)
            (void)delta_drv_block_media(g_slot, 0);
        return;
    }
    if (blocks != g_blocks) {
        g_blocks = blocks;
        g_cache_valid = 0;
        if (g_slot >= 0)
            (void)delta_drv_block_media(g_slot, blocks * 4u);
    }
}

int delta_driver_service(void)
{
    for (unsigned i = 0; i < 8u; i++) {
        uint8_t msg[BLOCK_RPC_MSG_MAX];
        int n = delta_ipc_recv(BLOCK_RPC_REQ_TYPE, msg, sizeof(msg));
        if (n < (int)sizeof(block_rpc_request_t)) break;
        handle_req((const block_rpc_request_t *)msg);
    }
    cd_poll_media();
    return 0;
}

static int cd_init(unsigned arg)
{
    int found = 0;
    (void)arg;

    g_ready = 0; g_slot = -1; g_blocks = 0; g_cache_valid = 0;
    g_ch_idx = -1;
    g_model[0] = '\0';
    for (unsigned c = 0; c < 2u && !found; c++) {
        for (int s = 0; s < 2; s++) {
            if (atapi_probe(c, s, g_model, sizeof(g_model))) {
                g_ch_idx = (int)c; g_slave = s; found = 1;
                break;
            }
        }
    }
    if (!found) {
        delta_serial_print("CD-DVD: device not present\n");
        return 0;
    }
    cd_poll_media();
    if (!g_ready)
        delta_serial_print("CD-DVD: no media\n");
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return 500u;
}

DELTA_DRIVER_REGISTER("cd-dvd", "1.0.0", "generic", cd_init, 0);
