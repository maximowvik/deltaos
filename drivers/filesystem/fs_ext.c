/* drivers/filesystem/fs_ext.c — RPC-клиент внешних драйверов ФС. */
#include "fs_ext.h"
#include "part.h"
#include "fs_rpc.h"
#include <stddef.h>
#include <stdint.h>
#include "kernel/ipc.h"
#include "kernel/process.h"
#include "kernel/sched.h"
#include "kernel/timer.h"
#include "kernel/usrdrv.h"

#define FS_EXT_TIMEOUT_TICKS 4000u
#define FS_EXT_MAX_MSGS 16u

static const char *fs_ext_name(int kind)
{
    if (kind == FSK_EXFAT) return "exfat";
    if (kind == FSK_NTFS) return "ntfs";
    if (kind == FSK_EXT2 || kind == FSK_EXT3 || kind == FSK_EXT4)
        return "ext";
    return 0;
}

int fs_ext_available(int kind)
{
    const char *name = fs_ext_name(kind);
    struct sys_userdrv_info info;

    if (!name)
        return 0;
    if (!usrdrv_info(name, &info))
        return 0;
    return info.state == USRDRV_STATE_RUNNING && info.pid > 0;
}

static int fs_ext_send_chunks(uint32_t pid, uint32_t type, uint32_t seq,
                              const uint8_t *data, uint32_t total)
{
    uint8_t msg[FS_RPC_MSG_MAX];
    fs_rpc_chunk_t *h = (fs_rpc_chunk_t *)msg;
    uint32_t start = timer_get_ticks();
    uint32_t off = 0;

    while (off < total) {
        uint32_t chunk = total - off;
        if (chunk > FS_RPC_CHUNK_DATA)
            chunk = FS_RPC_CHUNK_DATA;
        h->seq = seq;
        h->status = 0;
        h->offset = off;
        h->total = total;
        for (uint32_t i = 0; i < chunk; i++)
            msg[FS_RPC_CHUNK_HDR + i] = data[off + i];
        while (ipc_mail_send((int)pid, type, msg,
                             FS_RPC_CHUNK_HDR + chunk) != 0) {
            if ((uint32_t)(timer_get_ticks() - start) >= FS_EXT_TIMEOUT_TICKS)
                return -1;
            sched_yield();
        }
        off += chunk;
    }
    return 0;
}

static int fs_ext_call_locked(int kind, unsigned drive, uint32_t start,
                              uint32_t count, uint32_t op, const char *path,
                              const char *path2, uint32_t offset,
                              const void *data, uint32_t data_len, void *out,
                              uint32_t outcap, uint32_t *out_len)
{
    const char *name = fs_ext_name(kind);
    struct sys_userdrv_info ui;
    fs_rpc_request_t req;
    uint8_t msg[FS_RPC_MSG_MAX];
    uint8_t pbuf[2u * FS_RPC_MAX_PATH + 2u];
    uint32_t plen = 0, p2len = 0, seq, got = 0;
    uint32_t reply_total = 0;
    int saw = 0;
    int32_t status = -1;
    uint32_t t0;

    if (out_len) *out_len = 0;
    if (!name || !usrdrv_info(name, &ui) ||
        ui.state != USRDRV_STATE_RUNNING || ui.pid <= 0)
        return -1;
    if (path) {
        while (path[plen] && plen < FS_RPC_MAX_PATH) {
            pbuf[plen] = (uint8_t)path[plen];
            plen++;
        }
    }
    if (path2) {
        while (path2[p2len] && p2len < FS_RPC_MAX_PATH &&
               plen + p2len < sizeof(pbuf)) {
            pbuf[plen + p2len] = (uint8_t)path2[p2len];
            p2len++;
        }
    }
    if (data_len > FS_RPC_MAX_DATA)
        return -1;
    seq = (uint32_t)proc_current_pid() * 131u + op + offset + (uint32_t)timer_get_ticks();
    if (seq == 0) seq = 1;
    for (unsigned i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    req.seq = seq;
    req.op = op;
    req.pid = (uint32_t)proc_current_pid();
    req.drive = drive;
    req.start = start;
    req.count = count;
    req.path_len = plen;
    req.path2_len = p2len;
    req.data_len = data_len;
    req.offset = offset;
    req.arg0 = (op == FS_RPC_OP_WRITE && offset == 0) ? 1u : 0u;
    if (ipc_mail_send(ui.pid, FS_RPC_REQ_TYPE, &req, sizeof(req)) != 0)
        return -1;
    if (plen + p2len &&
        fs_ext_send_chunks((uint32_t)ui.pid, FS_RPC_PATH_TYPE, seq,
                           pbuf, plen + p2len) != 0)
        return -1;
    if (data_len &&
        fs_ext_send_chunks((uint32_t)ui.pid, FS_RPC_DATA_TYPE, seq,
                           (const uint8_t *)data, data_len) != 0)
        return -1;

    t0 = timer_get_ticks();
    while (!saw || got < reply_total) {
        for (unsigned i = 0; i < FS_EXT_MAX_MSGS; i++) {
            ipc_msg_t imsg;
            const fs_rpc_chunk_t *h;
            uint32_t chunk;
            if (ipc_mail_recv(proc_current_pid(), FS_RPC_RESP_TYPE,
                              &imsg) != 1)
                break;
            if (imsg.len < FS_RPC_CHUNK_HDR)
                continue;
            h = (const fs_rpc_chunk_t *)imsg.data;
            if (h->seq != seq)
                continue;
            status = h->status;
            reply_total = h->total;
            saw = 1;
            chunk = imsg.len - FS_RPC_CHUNK_HDR;
            if (h->offset != got || chunk > reply_total - got)
                continue;
            if (out && chunk && got < outcap) {
                uint32_t room = outcap - got;
                uint32_t n = chunk < room ? chunk : room;
                for (uint32_t k = 0; k < n; k++)
                    ((uint8_t *)out)[got + k] =
                        imsg.data[FS_RPC_CHUNK_HDR + k];
            }
            got += chunk;
        }
        if (saw && got >= reply_total)
            break;
        if ((uint32_t)(timer_get_ticks() - t0) >= FS_EXT_TIMEOUT_TICKS)
            return -1;
        sched_yield();
    }
    if (out_len) *out_len = got < outcap ? got : outcap;
    if (status < 0)
        return -1;
    (void)msg;
    return 0;
}

/* Внешний FS-драйвер собирает path/data-чанки одного seq; параллельные
 * вызовы из ядра перемешивают их, поэтому RPC сериализуется целиком. */
static volatile int g_fs_ext_lock;

int fs_ext_call(int kind, unsigned drive, uint32_t start, uint32_t count,
                uint32_t op, const char *path, const char *path2,
                uint32_t offset, const void *data, uint32_t data_len,
                void *out, uint32_t outcap, uint32_t *out_len)
{
    int rc;
    while (__sync_lock_test_and_set(&g_fs_ext_lock, 1) != 0)
        sched_yield();
    rc = fs_ext_call_locked(kind, drive, start, count, op, path, path2,
                            offset, data, data_len, out, outcap, out_len);
    __sync_lock_release(&g_fs_ext_lock);
    return rc;
}

int fs_ext_mount(int kind, unsigned drive, uint32_t start, uint32_t count)
{
    return fs_ext_call(kind, drive, start, count, FS_RPC_OP_MOUNT,
                       "/", 0, 0, 0, 0, 0, 0, 0);
}

int fs_ext_stat(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, uint64_t *size, int *is_dir,
                uint32_t *attrib, uint32_t *mtime)
{
    fs_rpc_stat_t st;
    uint32_t got = 0;
    if (fs_ext_call(kind, drive, start, count, FS_RPC_OP_STAT, path, 0, 0,
                    0, 0, &st, sizeof(st), &got) != 0 ||
        got < sizeof(st))
        return 0;
    if (size) *size = st.size;
    if (is_dir) *is_dir = st.is_dir ? 1 : 0;
    if (attrib) *attrib = st.attrib;
    if (mtime) *mtime = st.mtime;
    return 1;
}

int fs_ext_list(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, fs_ext_list_cb cb, void *ctx)
{
    uint8_t buf[FS_RPC_MAX_RESP];
    uint32_t got = 0, pos = 0;
    if (fs_ext_call(kind, drive, start, count, FS_RPC_OP_LIST, path, 0, 0,
                    0, 0, buf, sizeof(buf), &got) != 0)
        return 0;
    while (pos + sizeof(fs_rpc_entry_t) <= got) {
        const fs_rpc_entry_t *e = (const fs_rpc_entry_t *)(buf + pos);
        uint32_t nlen = e->name_len;
        if (pos + sizeof(*e) + nlen > got || nlen >= 64u)
            break;
        {
            char name[64];
            for (uint32_t i = 0; i < nlen; i++)
                name[i] = (char)buf[pos + sizeof(*e) + i];
            name[nlen] = '\0';
            if (cb)
                cb(name, e->size, e->is_dir, ctx);
        }
        pos += (uint32_t)sizeof(*e) + nlen;
    }
    return 1;
}

int fs_ext_read(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, uint32_t offset, void *buf, uint32_t cap,
                uint32_t *got)
{
    return fs_ext_call(kind, drive, start, count, FS_RPC_OP_READ, path, 0,
                       offset, 0, 0, buf, cap, got);
}

int fs_ext_write(int kind, unsigned drive, uint32_t start, uint32_t count,
                 const char *path, uint32_t offset, const void *buf,
                 uint32_t len, int truncate)
{
    uint32_t got = 0;
    (void)truncate;
    return fs_ext_call(kind, drive, start, count, FS_RPC_OP_WRITE, path, 0,
                       offset, buf, len, 0, 0, &got);
}

int fs_ext_mkdir(int kind, unsigned drive, uint32_t start, uint32_t count,
                 const char *path)
{
    return fs_ext_call(kind, drive, start, count, FS_RPC_OP_MKDIR, path, 0,
                       0, 0, 0, 0, 0, 0);
}

int fs_ext_unlink(int kind, unsigned drive, uint32_t start, uint32_t count,
                  const char *path)
{
    return fs_ext_call(kind, drive, start, count, FS_RPC_OP_UNLINK, path, 0,
                       0, 0, 0, 0, 0, 0);
}

int fs_ext_rename(int kind, unsigned drive, uint32_t start, uint32_t count,
                  const char *old_path, const char *new_path)
{
    return fs_ext_call(kind, drive, start, count, FS_RPC_OP_RENAME,
                       old_path, new_path, 0, 0, 0, 0, 0, 0);
}

int fs_ext_label(int kind, unsigned drive, uint32_t start, uint32_t count,
                 char *buf, unsigned cap)
{
    uint32_t got = 0;
    if (!buf || cap == 0)
        return 0;
    buf[0] = '\0';
    if (fs_ext_call(kind, drive, start, count, FS_RPC_OP_LABEL, "/", 0,
                    0, 0, 0, buf, cap - 1u, &got) != 0)
        return 0;
    if (got >= cap) got = cap - 1u;
    buf[got] = '\0';
    return got > 0;
}
