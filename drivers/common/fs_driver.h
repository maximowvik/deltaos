#ifndef DELTA_FS_DRIVER_H
#define DELTA_FS_DRIVER_H

#include <stdint.h>
#include "libdelta.h"
#include "kernel/fs_rpc.h"

/* Generic RPC server loop shared by external filesystem drivers. */
struct fs_drv_ops {
    int (*op)(uint32_t op, uint32_t drive, uint32_t start, uint32_t count,
              const char *path, const char *path2, uint32_t offset,
              const uint8_t *data, uint32_t data_len,
              uint8_t *out, uint32_t out_cap, uint32_t *out_len);
};

static int fs_drv_send(uint32_t pid, uint32_t seq, int32_t status,
                       const uint8_t *data, uint32_t total)
{
    uint8_t msg[FS_RPC_MSG_MAX];
    fs_rpc_chunk_t *h = (fs_rpc_chunk_t *)msg;
    uint32_t off = 0;

    if (status != 0 || !data || total == 0) {
        for (uint32_t i = 0; i < FS_RPC_CHUNK_HDR; i++) msg[i] = 0;
        h->seq = seq; h->status = status; h->offset = 0; h->total = 0;
        for (unsigned t = 0; t < 5000u; t++) {
            if (delta_ipc_send((int)pid, FS_RPC_RESP_TYPE, msg,
                               FS_RPC_CHUNK_HDR) == 0) return 0;
            delta_yield();
        }
        return -1;
    }
    while (off < total) {
        uint32_t chunk = total - off;
        if (chunk > FS_RPC_CHUNK_DATA) chunk = FS_RPC_CHUNK_DATA;
        h->seq = seq; h->status = 0; h->offset = off; h->total = total;
        for (uint32_t i = 0; i < chunk; i++)
            msg[FS_RPC_CHUNK_HDR + i] = data[off + i];
        for (unsigned t = 0; t < 5000u; t++) {
            if (delta_ipc_send((int)pid, FS_RPC_RESP_TYPE, msg,
                               FS_RPC_CHUNK_HDR + chunk) == 0) break;
            delta_yield();
        }
        off += chunk;
    }
    return 0;
}

static int fs_drv_collect(uint32_t type, uint32_t seq, uint8_t *buf,
                          uint32_t total, uint32_t timeout_ms)
{
    uint32_t got = 0, start = delta_uptime_ms();
    uint8_t msg[FS_RPC_MSG_MAX];
    while (got < total) {
        int n = delta_ipc_recv(type, msg, sizeof(msg));
        if (n >= (int)FS_RPC_CHUNK_HDR) {
            fs_rpc_chunk_t *h = (fs_rpc_chunk_t *)msg;
            uint32_t chunk = (uint32_t)n - FS_RPC_CHUNK_HDR;
            if (h->seq == seq && h->offset == got && chunk <= total - got) {
                for (uint32_t i = 0; i < chunk; i++)
                    buf[got + i] = msg[FS_RPC_CHUNK_HDR + i];
                got += chunk;
                continue;
            }
        }
        if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms)
            return -1;
        delta_yield();
    }
    return 0;
}

static void fs_drv_handle(const struct fs_drv_ops *ops,
                          const fs_rpc_request_t *req)
{
    uint8_t pbuf[2u * FS_RPC_MAX_PATH + 2u];
    uint8_t dbuf[FS_RPC_MAX_DATA];
    uint8_t outbuf[FS_RPC_MAX_RESP];
    char path[FS_RPC_MAX_PATH + 1u];
    char path2[FS_RPC_MAX_PATH + 1u];
    uint32_t out_len = 0;
    int rc;
    uint32_t plen1 = req->path_len;
    uint32_t plen2 = req->path2_len;
    uint32_t plen;
    if (plen1 > FS_RPC_MAX_PATH) plen1 = FS_RPC_MAX_PATH;
    if (plen2 > FS_RPC_MAX_PATH) plen2 = FS_RPC_MAX_PATH;
    plen = plen1 + plen2;

    if (req->path_len + req->path2_len > sizeof(pbuf) ||
        req->data_len > sizeof(dbuf)) {
        fs_drv_send(req->pid, req->seq, -1, 0, 0);
        return;
    }
    if (plen && fs_drv_collect(FS_RPC_PATH_TYPE, req->seq, pbuf, plen, 4000) != 0) {
        fs_drv_send(req->pid, req->seq, -1, 0, 0);
        return;
    }
    if (req->data_len &&
        fs_drv_collect(FS_RPC_DATA_TYPE, req->seq, dbuf, req->data_len, 4000) != 0) {
        fs_drv_send(req->pid, req->seq, -1, 0, 0);
        return;
    }
    for (uint32_t i = 0; i < plen1; i++) path[i] = (char)pbuf[i];
    path[plen1] = '\0';
    for (uint32_t i = 0; i < plen2; i++)
        path2[i] = (char)pbuf[plen1 + i];
    path2[plen2] = '\0';
    rc = ops->op(req->op, req->drive, req->start, req->count,
                 path, path2, req->offset, dbuf, req->data_len,
                 outbuf, sizeof(outbuf), &out_len);
    fs_drv_send(req->pid, req->seq, rc, outbuf, out_len);
}

static void fs_drv_service(const struct fs_drv_ops *ops)
{
    for (unsigned i = 0; i < 8u; i++) {
        uint8_t msg[FS_RPC_MSG_MAX];
        int n = delta_ipc_recv(FS_RPC_REQ_TYPE, msg, sizeof(msg));
        if (n < (int)sizeof(fs_rpc_request_t)) break;
        {
            fs_rpc_request_t req;
            uint8_t *src = msg, *dst = (uint8_t *)&req;
            for (unsigned k = 0; k < sizeof(req); k++) dst[k] = src[k];
            fs_drv_handle(ops, &req);
        }
    }
}

#endif
