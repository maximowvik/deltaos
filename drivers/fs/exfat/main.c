#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/syscall.h"
#include "kernel/fs_rpc.h"
#include "fs_driver.h"
#include "ff.h"
#include "diskio.h"

#define EXFAT_BLOCK_SIZE 512u

static FATFS g_fs;
static unsigned g_drive;
static uint32_t g_start, g_count;
static int g_mounted;
static int g_have_vol;
static int g_printed_ready;

static FIL g_rd_file;
static char g_rd_path[FS_RPC_MAX_PATH + 8];
static uint32_t g_rd_off;
static int g_rd_open;

static void exfat_rd_close(void)
{
    if (g_rd_open) {
        (void)f_close(&g_rd_file);
        g_rd_open = 0;
    }
    g_rd_path[0] = '\0';
    g_rd_off = 0;
}

static int exfat_path_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

static int chk_sector(uint32_t sector, uint32_t count)
{
    if (!g_have_vol || sector >= g_count || count > g_count - sector)
        return 0;
    return 1;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    (void)pdrv;
    return g_have_vol ? 0 : STA_NOINIT;
}

DSTATUS disk_status(BYTE pdrv)
{
    (void)pdrv;
    return g_have_vol ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    (void)pdrv;
    if (!buff || !count) return RES_PARERR;
    if (!chk_sector((uint32_t)sector, count)) return RES_PARERR;
    for (UINT i = 0; i < count; i++) {
        if (!delta_drv_block_read(g_drive, g_start + (uint32_t)sector + i,
                                  buff + (uint32_t)i * EXFAT_BLOCK_SIZE))
            return RES_ERROR;
    }
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    (void)pdrv;
    if (!buff || !count) return RES_PARERR;
    if (!chk_sector((uint32_t)sector, count)) return RES_PARERR;
    for (UINT i = 0; i < count; i++) {
        if (!delta_drv_block_write(g_drive, g_start + (uint32_t)sector + i,
                                   buff + (uint32_t)i * EXFAT_BLOCK_SIZE))
            return RES_ERROR;
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    (void)pdrv;
    if (!g_have_vol) return RES_NOTRDY;
    if (cmd == CTRL_SYNC) return RES_OK;
    if (cmd == GET_SECTOR_COUNT && buff) {
        *(LBA_t *)buff = (LBA_t)g_count;
        return RES_OK;
    }
    if (cmd == GET_SECTOR_SIZE && buff) {
        *(WORD *)buff = EXFAT_BLOCK_SIZE;
        return RES_OK;
    }
    if (cmd == GET_BLOCK_SIZE && buff) {
        *(DWORD *)buff = 1;
        return RES_OK;
    }
    return RES_PARERR;
}

DWORD get_fattime(void)
{
    return ((DWORD)(2026 - 1980) << 25) | ((DWORD)1 << 21) |
           ((DWORD)1 << 16);
}

static void make_path(char *dst, unsigned cap, const char *path)
{
    unsigned n = 0;
    dst[n++] = '0';
    dst[n++] = ':';
    if (!path || !path[0] || path[0] != '/') {
        if (n + 1 < cap) dst[n++] = '/';
    }
    if (path) {
        for (unsigned i = 0; path[i] && n + 1 < cap; i++)
            dst[n++] = path[i];
    }
    dst[n] = '\0';
}

static int exfat_ensure(uint32_t drive, uint32_t start, uint32_t count)
{
    uint32_t old_drive = g_drive;
    if (g_have_vol && drive == g_drive && start == g_start &&
        count == g_count && g_mounted)
        return 0;
    if (g_mounted) {
        exfat_rd_close();
        f_mount(0, 0, 0);
        g_mounted = 0;
    }
    g_drive = drive;
    g_start = start;
    g_count = count;
    g_have_vol = 1;
    if (f_mount(&g_fs, "0:", 1) != FR_OK) {
        g_have_vol = 0;
        return -1;
    }
    g_mounted = 1;
    if (!g_printed_ready || old_drive != drive) {
        delta_serial_print("EXFAT-FS ready\n");
        g_printed_ready = 1;
    }
    return 0;
}

struct list_ctx {
    uint8_t *out;
    uint32_t cap;
    uint32_t pos;
};

static int list_cb(const char *name, uint32_t size, int is_dir, void *vctx)
{
    struct list_ctx *c = (struct list_ctx *)vctx;
    uint32_t nlen = 0;
    fs_rpc_entry_t e;
    if (!name || !name[0] || (name[0] == '.' && !name[1]) ||
        (name[0] == '.' && name[1] == '.' && !name[2]))
        return 0;
    while (name[nlen] && nlen < 63) nlen++;
    if (c->pos + sizeof(e) + nlen > c->cap) return 1;
    e.name_len = (uint16_t)nlen;
    e.is_dir = is_dir ? 1 : 0;
    e.reserved = 0;
    e.size = size;
    {
        uint8_t *p = (uint8_t *)&e;
        for (unsigned i = 0; i < sizeof(e); i++) c->out[c->pos + i] = p[i];
    }
    c->pos += sizeof(e);
    for (uint32_t i = 0; i < nlen; i++) c->out[c->pos + i] = (uint8_t)name[i];
    c->pos += nlen;
    return 0;
}

static int exfat_op(uint32_t op, uint32_t drive, uint32_t start,
                    uint32_t count, const char *path, const char *path2,
                    uint32_t offset, const uint8_t *data, uint32_t data_len,
                    uint8_t *out, uint32_t out_cap, uint32_t *out_len)
{
    char p1[FS_RPC_MAX_PATH + 4];
    char p2[FS_RPC_MAX_PATH + 4];
    FRESULT r;
    (void)count;
    *out_len = 0;
    if (exfat_ensure(drive, start, count) != 0)
        return -1;
    if (op != FS_RPC_OP_READ)
        exfat_rd_close();
    make_path(p1, sizeof(p1), path ? path : "/");
    make_path(p2, sizeof(p2), path2 ? path2 : "/");
    switch (op) {
    case FS_RPC_OP_MOUNT:
        return 0;
    case FS_RPC_OP_STAT: {
        FILINFO info;
        fs_rpc_stat_t st;
        if (!path || !path[0] || (path[0] == '/' && path[1] == '\0')) {
            info.fsize = 0;
            info.fattrib = AM_DIR;
        } else {
            r = f_stat(p1, &info);
            if (r != FR_OK) return -1;
        }
        st.size = (uint64_t)info.fsize;
        st.attrib = (uint32_t)info.fattrib;
        st.mtime = 0;
        st.is_dir = (info.fattrib & AM_DIR) ? 1u : 0u;
        st.reserved = 0;
        if (out_cap < sizeof(st)) return -1;
        {
            uint8_t *s = (uint8_t *)&st;
            for (unsigned i = 0; i < sizeof(st); i++) out[i] = s[i];
        }
        *out_len = sizeof(st);
        return 0;
    }
    case FS_RPC_OP_LIST: {
        DIR dir;
        FILINFO info;
        struct list_ctx c;
        c.out = out; c.cap = out_cap; c.pos = 0;
        r = f_opendir(&dir, p1);
        if (r != FR_OK) return -1;
        while ((r = f_readdir(&dir, &info)) == FR_OK && info.fname[0]) {
            if (list_cb(info.fname, (uint32_t)info.fsize,
                        (info.fattrib & AM_DIR) ? 1 : 0, &c))
                break;
        }
        (void)f_closedir(&dir);
        *out_len = c.pos;
        return 0;
    }
    case FS_RPC_OP_READ: {
        UINT n = 0;
        if (!g_rd_open || !exfat_path_eq(g_rd_path, p1)) {
            exfat_rd_close();
            r = f_open(&g_rd_file, p1, FA_READ);
            if (r != FR_OK) return -1;
            g_rd_open = 1;
            {
                unsigned i = 0;
                while (p1[i] && i + 1 < sizeof(g_rd_path)) {
                    g_rd_path[i] = p1[i];
                    i++;
                }
                g_rd_path[i] = '\0';
            }
            g_rd_off = 0;
        }
        if (offset != g_rd_off) {
            r = f_lseek(&g_rd_file, offset);
            if (r != FR_OK) {
                exfat_rd_close();
                return -1;
            }
            g_rd_off = offset;
        }
        r = f_read(&g_rd_file, out, out_cap, &n);
        if (r != FR_OK) {
            exfat_rd_close();
            return -1;
        }
        g_rd_off += (uint32_t)n;
        *out_len = (uint32_t)n;
        return 0;
    }
    case FS_RPC_OP_WRITE: {
        FIL file;
        UINT n = 0;
        BYTE mode = FA_WRITE | (offset == 0 ? FA_CREATE_ALWAYS : FA_OPEN_ALWAYS);
        r = f_open(&file, p1, mode);
        if (r != FR_OK) return -1;
        if (offset) r = f_lseek(&file, offset);
        if (r == FR_OK && data_len)
            r = f_write(&file, data, data_len, &n);
        (void)f_close(&file);
        if (r != FR_OK || n != data_len) return -1;
        return 0;
    }
    case FS_RPC_OP_MKDIR:
        return f_mkdir(p1) == FR_OK ? 0 : -1;
    case FS_RPC_OP_UNLINK:
        return f_unlink(p1) == FR_OK ? 0 : -1;
    case FS_RPC_OP_RENAME:
        return f_rename(p1, p2) == FR_OK ? 0 : -1;
    case FS_RPC_OP_LABEL:
        return 0;
    default:
        return -1;
    }
}

static const struct fs_drv_ops g_ops = { exfat_op };

int delta_driver_service(void)
{
    fs_drv_service(&g_ops);
    return 0;
}

static int exfat_init(unsigned arg)
{
    (void)arg;
    g_mounted = 0;
    g_have_vol = 0;
    g_printed_ready = 0;
    delta_serial_print("EXFAT-FS loaded\n");
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return DELTA_DRIVER_SERVICE_WAIT;
}

DELTA_DRIVER_REGISTER("exfat", "1.0.0", "generic", exfat_init, 0);
