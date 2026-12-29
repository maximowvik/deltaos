#include "svga3.h"

#include "libdelta.h"

#define SVGA3_FIFO_SPACE_TIMEOUT_MS 1000u
#define SVGA3_SYNC_TIMEOUT_MS       1000u
#define SVGA3_FIFO_MAP_MAX          (16u * 1024u * 1024u)

typedef struct svga3_state {
    int ready;
    uint32_t io_base;
    volatile uint32_t *fifo;
    uint32_t fifo_map_size;
    uint32_t capabilities;
    uint32_t fifo_caps;
    uint32_t fifo_min;
    uint32_t fifo_max;
    uint32_t fence_seq;
    uint32_t errors;
    svga3_mode_t mode;
} svga3_state_t;

typedef struct svga3_fifo_op {
    uint32_t off;
    int reserve;
} svga3_fifo_op_t;

static svga3_state_t g_svga3;

static void svga3_barrier(void)
{
    __asm__ __volatile__("" ::: "memory");
}

static void svga3_copy_bytes(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;

    for (i = 0u; i < n; i++)
        d[i] = s[i];
}

static uint32_t svga3_reg_read(uint32_t reg)
{
    if (!g_svga3.io_base)
        return 0u;
    (void)delta_drv_io_write(g_svga3.io_base + SVGA3_IO_INDEX_PORT, 4u, reg);
    return (uint32_t)delta_drv_io_read(g_svga3.io_base + SVGA3_IO_VALUE_PORT,
                                       4u);
}

static void svga3_reg_write(uint32_t reg, uint32_t value)
{
    if (!g_svga3.io_base)
        return;
    (void)delta_drv_io_write(g_svga3.io_base + SVGA3_IO_INDEX_PORT, 4u, reg);
    (void)delta_drv_io_write(g_svga3.io_base + SVGA3_IO_VALUE_PORT, 4u,
                             value);
}

static void svga3_fifo_store(uint32_t idx, uint32_t value)
{
    g_svga3.fifo[idx] = value;
    svga3_barrier();
}

static uint32_t svga3_fifo_load(uint32_t idx)
{
    uint32_t value = g_svga3.fifo[idx];
    svga3_barrier();
    return value;
}

static int svga3_fifo_usable(void)
{
    return g_svga3.fifo != 0 && g_svga3.fifo_max > g_svga3.fifo_min;
}

static void svga3_ping_host(uint32_t reason)
{
    if (!svga3_fifo_usable())
        return;
    if (svga3_fifo_load(SVGA3_FIFO_BUSY) == 0u) {
        svga3_fifo_store(SVGA3_FIFO_BUSY, 1u);
        svga3_barrier();
        svga3_reg_write(SVGA3_REG_SYNC, reason);
    }
}

static int svga3_wait_not_busy(uint32_t timeout_ms)
{
    uint32_t start = delta_uptime_ms();

    for (;;) {
        if (svga3_reg_read(SVGA3_REG_BUSY) == 0u)
            return 0;
        if ((uint32_t)(delta_uptime_ms() - start) >= timeout_ms)
            return -1;
        delta_sleep(1u);
    }
}

static uint32_t svga3_fifo_free_bytes(void)
{
    uint32_t min;
    uint32_t max;
    uint32_t next;
    uint32_t stop;

    if (!svga3_fifo_usable())
        return 0u;
    min = g_svga3.fifo_min;
    max = g_svga3.fifo_max;
    next = svga3_fifo_load(SVGA3_FIFO_NEXT_CMD);
    stop = svga3_fifo_load(SVGA3_FIFO_STOP);
    if (next < min || next >= max || stop < min || stop >= max)
        return 0u;
    if (next >= stop)
        return (max - next) + (stop - min);
    return stop - next;
}

static int svga3_wait_space(uint32_t bytes)
{
    uint32_t start = delta_uptime_ms();

    if (bytes == 0u || bytes >= g_svga3.fifo_max - g_svga3.fifo_min)
        return -1;
    for (;;) {
        if (svga3_fifo_free_bytes() > bytes)
            return 0;
        svga3_ping_host(SVGA3_SYNC_FIFOFULL);
        if ((uint32_t)(delta_uptime_ms() - start) >=
            SVGA3_FIFO_SPACE_TIMEOUT_MS) {
            g_svga3.errors++;
            return -1;
        }
        delta_sleep(1u);
    }
}

static int svga3_op_begin(uint32_t bytes, svga3_fifo_op_t *op)
{
    uint32_t next;

    if (!op || (bytes & 3u) != 0u || bytes == 0u ||
        !svga3_fifo_usable())
        return -1;
    if (svga3_wait_space(bytes) != 0)
        return -1;
    next = svga3_fifo_load(SVGA3_FIFO_NEXT_CMD);
    if (next < g_svga3.fifo_min || next >= g_svga3.fifo_max) {
        g_svga3.errors++;
        return -1;
    }
    op->off = next;
    op->reserve = (g_svga3.fifo_caps & SVGA3_FIFO_CAP_RESERVE) != 0u;
    if (op->reserve) {
        svga3_fifo_store(SVGA3_FIFO_RESERVED, bytes);
        svga3_barrier();
    }
    return 0;
}

static int svga3_op_write(svga3_fifo_op_t *op, const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    if (!op || (len & 3u) != 0u || (len != 0u && !p))
        return -1;
    while (len > 0u) {
        uint32_t first = g_svga3.fifo_max - op->off;
        uint32_t chunk = len < first ? len : first;

        if (chunk == 0u) {
            op->off = g_svga3.fifo_min;
            continue;
        }
        if (op->reserve) {
            volatile uint8_t *dst =
                (volatile uint8_t *)g_svga3.fifo + op->off;
            uint32_t i;
            if (((op->off & 3u) == 0u) && ((chunk & 3u) == 0u)) {
                volatile uint32_t *w = (volatile uint32_t *)(void *)dst;
                uint32_t words = chunk >> 2;
                for (i = 0u; i < words; i++) {
                    uint32_t v = (uint32_t)p[i * 4u] |
                                 ((uint32_t)p[i * 4u + 1u] << 8) |
                                 ((uint32_t)p[i * 4u + 2u] << 16) |
                                 ((uint32_t)p[i * 4u + 3u] << 24);
                    w[i] = v;
                }
            } else {
                for (i = 0u; i < chunk; i++)
                    dst[i] = p[i];
            }
            svga3_barrier();
            op->off += chunk;
            if (op->off >= g_svga3.fifo_max)
                op->off = g_svga3.fifo_min;
        } else {
            uint32_t words = chunk >> 2;
            uint32_t base = op->off >> 2;
            uint32_t i;
            if ((chunk & 3u) != 0u) {
                g_svga3.errors++;
                return -1;
            }
            for (i = 0u; i < words; i++) {
                uint32_t w = (uint32_t)p[0] |
                             ((uint32_t)p[1] << 8) |
                             ((uint32_t)p[2] << 16) |
                             ((uint32_t)p[3] << 24);
                g_svga3.fifo[base + i] = w;
                p += 4;
                len -= 4u;
                op->off += 4u;
                if (op->off >= g_svga3.fifo_max)
                    op->off = g_svga3.fifo_min;
                svga3_barrier();
                svga3_fifo_store(SVGA3_FIFO_NEXT_CMD, op->off);
            }
            continue;
        }
        p += chunk;
        len -= chunk;
    }
    return 0;
}

static int svga3_op_commit(svga3_fifo_op_t *op)
{
    if (!op)
        return -1;
    if (op->reserve) {
        svga3_fifo_store(SVGA3_FIFO_NEXT_CMD, op->off);
        svga3_barrier();
        svga3_fifo_store(SVGA3_FIFO_RESERVED, 0u);
        svga3_barrier();
    }
    svga3_ping_host(SVGA3_SYNC_GENERIC);
    return 0;
}

static int svga3_submit_raw(const void *data, uint32_t len)
{
    svga3_fifo_op_t op;

    if (!g_svga3.ready || !data || len == 0u || (len & 3u) != 0u)
        return -1;
    if (svga3_op_begin(len, &op) != 0)
        return -1;
    if (svga3_op_write(&op, data, len) != 0)
        return -1;
    return svga3_op_commit(&op);
}

static int svga3_submit_3d_raw(uint32_t cmd, const void *data, uint32_t len)
{
    svga3_cmd_header_t hdr;
    svga3_fifo_op_t op;
    uint32_t total;

    if ((len & 3u) != 0u || len > 65536u || (len != 0u && !data))
        return -1;
    total = (uint32_t)sizeof(hdr) + len;
    if (total < sizeof(hdr))
        return -1;
    hdr.id = cmd;
    hdr.size = len;
    if (svga3_op_begin(total, &op) != 0)
        return -1;
    if (svga3_op_write(&op, &hdr, (uint32_t)sizeof(hdr)) != 0)
        return -1;
    if (len != 0u && svga3_op_write(&op, data, len) != 0)
        return -1;
    return svga3_op_commit(&op);
}

static int svga3_sync_fence(void)
{
    svga3_fifo_fence_t cmd;
    uint32_t seq;
    uint32_t start;

    seq = g_svga3.fence_seq + 1u;
    if (seq == 0u)
        seq = 1u;
    g_svga3.fence_seq = seq;
    cmd.cmd = SVGA3_CMD_FENCE;
    cmd.fence = seq;
    if (svga3_submit_raw(&cmd, (uint32_t)sizeof(cmd)) != 0)
        return -1;
    start = delta_uptime_ms();
    for (;;) {
        uint32_t f = svga3_fifo_load(SVGA3_FIFO_FENCE);
        if ((int32_t)(f - seq) >= 0)
            return 0;
        if ((uint32_t)(delta_uptime_ms() - start) >= SVGA3_SYNC_TIMEOUT_MS) {
            g_svga3.errors++;
            return -1;
        }
        delta_sleep(1u);
    }
}

static int svga3_sync_internal(void)
{
    if (!svga3_fifo_usable())
        return -1;
    if (g_svga3.fifo_caps & SVGA3_FIFO_CAP_FENCE)
        return svga3_sync_fence();
    svga3_ping_host(SVGA3_SYNC_GENERIC);
    if (svga3_wait_not_busy(SVGA3_SYNC_TIMEOUT_MS) != 0) {
        g_svga3.errors++;
        return -1;
    }
    return 0;
}

static uint32_t svga3_clamp_u32(uint32_t value, uint32_t lo, uint32_t hi)
{
    if (value < lo)
        return lo;
    if (value > hi)
        return hi;
    return value;
}

int svga3_init(uint32_t io_base, uint64_t fb_bar_phys, uint64_t fifo_bar_phys,
               uint32_t want_w, uint32_t want_h, svga3_mode_t *out)
{
    uint32_t id;
    uint32_t caps;
    uint32_t max_w;
    uint32_t max_h;
    uint32_t vram;
    uint32_t mem_size;
    uint32_t mem_regs;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t fb_offset;
    uint32_t fb_size;
    uint32_t depth;
    uint32_t bpp;
    uint32_t min;
    uint32_t max;
    uint32_t map_size;
    uint32_t hwversion;
    void *fifo_mem;

    if (g_svga3.ready)
        return 0;
    g_svga3.ready = 0;
    g_svga3.io_base = io_base;
    g_svga3.fifo = 0;
    g_svga3.fifo_map_size = 0u;
    g_svga3.fifo_min = 0u;
    g_svga3.fifo_max = 0u;
    g_svga3.capabilities = 0u;
    g_svga3.fifo_caps = 0u;
    g_svga3.errors = 0u;
    g_svga3.fence_seq = 0u;
    svga3_copy_bytes(&g_svga3.mode, &(svga3_mode_t){0}, sizeof(g_svga3.mode));

    if (!io_base || !fb_bar_phys || !fifo_bar_phys)
        return -1;

    svga3_reg_write(SVGA3_REG_ID, SVGA3_ID_3);
    id = svga3_reg_read(SVGA3_REG_ID);
    if (id != SVGA3_ID_3) {
        svga3_reg_write(SVGA3_REG_ID, SVGA3_ID_2);
        id = svga3_reg_read(SVGA3_REG_ID);
        if (id != SVGA3_ID_2)
            return -1;
    }

    caps = svga3_reg_read(SVGA3_REG_CAPABILITIES);
    max_w = svga3_reg_read(SVGA3_REG_MAX_WIDTH);
    max_h = svga3_reg_read(SVGA3_REG_MAX_HEIGHT);
    vram = svga3_reg_read(SVGA3_REG_VRAM_SIZE);
    mem_size = svga3_reg_read(SVGA3_REG_MEM_SIZE);
    if (max_w < 640u || max_h < 480u ||
        max_w > 8192u || max_h > 4320u ||
        vram < (1u * 1024u * 1024u) ||
        mem_size < (64u * 1024u) || mem_size > SVGA3_FIFO_MAP_MAX)
        return -1;

    if (want_w < 320u || want_w > 8192u)
        want_w = (max_w < 1280u) ? max_w : 1280u;
    if (want_h < 200u || want_h > 4320u)
        want_h = (max_h < 1024u) ? max_h : 1024u;
    want_w = svga3_clamp_u32(want_w, 640u, max_w);
    want_h = svga3_clamp_u32(want_h, 480u, max_h);

    svga3_reg_write(SVGA3_REG_ENABLE, SVGA3_ENABLE_DISABLE);
    svga3_reg_write(SVGA3_REG_WIDTH, want_w);
    svga3_reg_write(SVGA3_REG_HEIGHT, want_h);
    svga3_reg_write(SVGA3_REG_BITS_PER_PIXEL, 32u);
    if (caps & SVGA3_CAP_PITCHLOCK)
        svga3_reg_write(SVGA3_REG_PITCHLOCK, want_w * 4u);
    svga3_reg_write(SVGA3_REG_ENABLE, SVGA3_ENABLE_ENABLE);

    width = svga3_reg_read(SVGA3_REG_WIDTH);
    height = svga3_reg_read(SVGA3_REG_HEIGHT);
    bpp = svga3_reg_read(SVGA3_REG_BITS_PER_PIXEL);
    pitch = svga3_reg_read(SVGA3_REG_BYTES_PER_LINE);
    fb_offset = svga3_reg_read(SVGA3_REG_FB_OFFSET);
    fb_size = svga3_reg_read(SVGA3_REG_FB_SIZE);
    depth = svga3_reg_read(SVGA3_REG_DEPTH);
    (void)depth;
    if (width < 320u || height < 200u || width > max_w || height > max_h)
        return -1;
    if (bpp != 32u)
        return -1;
    if ((fb_offset & 0xFFFu) != 0u || fb_size == 0u || fb_size > vram)
        return -1;
    if (pitch < width * 4u || pitch > 32768u)
        return -1;
    if ((uint64_t)pitch * height > (uint64_t)fb_size)
        return -1;
    if ((uint64_t)pitch * height > (64ull * 1024ull * 1024ull))
        return -1;

    map_size = (mem_size + 0xFFFu) & ~0xFFFu;
    fifo_mem = delta_drv_mmio_map(fifo_bar_phys, map_size);
    if (!fifo_mem)
        fifo_mem = delta_drv_vram_map(fifo_bar_phys, map_size);
    if (!fifo_mem)
        return -1;
    g_svga3.fifo = (volatile uint32_t *)fifo_mem;
    g_svga3.fifo_map_size = map_size;

    mem_regs = (caps & SVGA3_CAP_EXTENDED_FIFO) ?
               svga3_reg_read(SVGA3_REG_MEM_REGS) : 4u;
    if (mem_regs < 4u || mem_regs > 1024u)
        mem_regs = 4u;
    min = mem_regs * 4u;
    if (min < 4096u)
        min = 4096u;
    max = mem_size & ~3u;
    if (max <= min + 64u || max > map_size)
        return -1;
    g_svga3.fifo_min = min;
    g_svga3.fifo_max = max;
    svga3_fifo_store(SVGA3_FIFO_MIN, min);
    svga3_fifo_store(SVGA3_FIFO_MAX, max);
    svga3_barrier();
    svga3_fifo_store(SVGA3_FIFO_NEXT_CMD, min);
    svga3_fifo_store(SVGA3_FIFO_STOP, min);
    svga3_fifo_store(SVGA3_FIFO_BUSY, 0u);
    if (caps & SVGA3_CAP_EXTENDED_FIFO)
        svga3_fifo_store(SVGA3_FIFO_FLAGS, 0u);
    svga3_barrier();
    svga3_reg_write(SVGA3_REG_CONFIG_DONE, 1u);

    {
        uint32_t rd_min = svga3_fifo_load(SVGA3_FIFO_MIN);
        uint32_t rd_max = svga3_fifo_load(SVGA3_FIFO_MAX);
        if (rd_min >= rd_max || rd_max > map_size)
            return -1;
        g_svga3.fifo_min = rd_min;
        g_svga3.fifo_max = rd_max;
        g_svga3.fifo_caps = svga3_fifo_load(SVGA3_FIFO_CAPABILITIES);
        g_svga3.fence_seq = svga3_fifo_load(SVGA3_FIFO_FENCE);
    }

    hwversion = 0u;
    if ((caps & SVGA3_CAP_3D) && (caps & SVGA3_CAP_EXTENDED_FIFO)) {
        uint32_t ver_idx = (g_svga3.fifo_caps &
                            SVGA3_FIFO_CAP_3D_HWVERSION_REVISED) ?
                           SVGA3_FIFO_3D_HWVERSION_REVISED :
                           SVGA3_FIFO_3D_HWVERSION;
        hwversion = svga3_fifo_load(ver_idx);
        if (hwversion != 0u) {
            uint32_t cid = 0u;
            if (svga3_submit_3d_raw(SVGA3_3D_CMD_CONTEXT_DEFINE,
                                    &cid, 4u) == 0 &&
                svga3_sync_internal() == 0)
                g_svga3.mode.has_3d = 1u;
        }
    }

    g_svga3.capabilities = caps;
    g_svga3.mode.id = id;
    g_svga3.mode.capabilities = caps;
    g_svga3.mode.fifo_caps = g_svga3.fifo_caps;
    g_svga3.mode.width = width;
    g_svga3.mode.height = height;
    g_svga3.mode.bpp = 32u;
    g_svga3.mode.pitch = pitch;
    g_svga3.mode.fb_offset = fb_offset;
    g_svga3.mode.fb_size = fb_size;
    g_svga3.mode.vram_size = vram;
    g_svga3.mode.hwversion = hwversion;
    g_svga3.ready = 1;
    if (out)
        *out = g_svga3.mode;
    return 0;
}

int svga3_ready(void)
{
    return g_svga3.ready;
}

int svga3_has_3d(void)
{
    return g_svga3.ready && g_svga3.mode.has_3d;
}

const svga3_mode_t *svga3_mode(void)
{
    return g_svga3.ready ? &g_svga3.mode : 0;
}

int svga3_present(int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    svga3_fifo_update_t cmd;
    int64_t x0;
    int64_t y0;
    int64_t x1;
    int64_t y1;

    if (!g_svga3.ready || w == 0u || h == 0u)
        return -1;
    x0 = x;
    y0 = y;
    x1 = x0 + (int64_t)w;
    y1 = y0 + (int64_t)h;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int64_t)g_svga3.mode.width)
        x1 = (int64_t)g_svga3.mode.width;
    if (y1 > (int64_t)g_svga3.mode.height)
        y1 = (int64_t)g_svga3.mode.height;
    if (x0 >= x1 || y0 >= y1)
        return 0;
    cmd.cmd = SVGA3_CMD_UPDATE;
    cmd.x = (uint32_t)x0;
    cmd.y = (uint32_t)y0;
    cmd.width = (uint32_t)(x1 - x0);
    cmd.height = (uint32_t)(y1 - y0);
    return svga3_submit_raw(&cmd, (uint32_t)sizeof(cmd));
}

int svga3_rect_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy,
                    uint32_t w, uint32_t h)
{
    svga3_fifo_rect_copy_t cmd;
    uint32_t width;
    uint32_t height;

    if (!g_svga3.ready || !(g_svga3.capabilities & SVGA3_CAP_RECT_COPY))
        return -1;
    if (w == 0u || h == 0u)
        return 0;
    width = g_svga3.mode.width;
    height = g_svga3.mode.height;
    if (sx >= width || sy >= height || dx >= width || dy >= height ||
        w > width - sx || w > width - dx ||
        h > height - sy || h > height - dy)
        return -1;
    if (sx < dx + w && dx < sx + w &&
        sy < dy + h && dy < sy + h)
        return -1;
    cmd.cmd = SVGA3_CMD_RECT_COPY;
    cmd.srcX = sx;
    cmd.srcY = sy;
    cmd.destX = dx;
    cmd.destY = dy;
    cmd.width = w;
    cmd.height = h;
    return svga3_submit_raw(&cmd, (uint32_t)sizeof(cmd));
}

int svga3_submit_3d(uint32_t cmd, const void *data, uint32_t len)
{
    if (!g_svga3.ready || !g_svga3.mode.has_3d)
        return -1;
    if (!svga3_3d_cmd_valid(cmd, len, data))
        return -1;
    return svga3_submit_3d_raw(cmd, data, len);
}

int svga3_3d_context_define(uint32_t cid)
{
    svga3_cmd_define_context_t cmd;
    cmd.cid = cid;
    return svga3_submit_3d(SVGA3_3D_CMD_CONTEXT_DEFINE, &cmd,
                           (uint32_t)sizeof(cmd));
}

int svga3_3d_context_destroy(uint32_t cid)
{
    svga3_cmd_destroy_context_t cmd;
    cmd.cid = cid;
    return svga3_submit_3d(SVGA3_3D_CMD_CONTEXT_DESTROY, &cmd,
                           (uint32_t)sizeof(cmd));
}

int svga3_3d_surface_define(uint32_t sid, uint32_t format, uint32_t flags,
                            const uint32_t num_mip_levels[SVGA3_3D_MAX_SURFACE_FACES])
{
    svga3_cmd_define_surface_t cmd;
    uint32_t i;

    cmd.sid = sid;
    cmd.flags = flags;
    cmd.format = format;
    for (i = 0u; i < SVGA3_3D_MAX_SURFACE_FACES; i++)
        cmd.face[i].numMipLevels =
            num_mip_levels ? num_mip_levels[i] : 0u;
    return svga3_submit_3d(SVGA3_3D_CMD_SURFACE_DEFINE, &cmd,
                           (uint32_t)sizeof(cmd));
}

int svga3_3d_surface_define_v2(uint32_t sid, uint32_t format, uint32_t flags,
                               const uint32_t num_mip_levels[SVGA3_3D_MAX_SURFACE_FACES],
                               uint32_t multisample_count,
                               uint32_t autogen_filter)
{
    svga3_cmd_define_surface_v2_t cmd;
    uint32_t i;

    cmd.sid = sid;
    cmd.flags = flags;
    cmd.format = format;
    for (i = 0u; i < SVGA3_3D_MAX_SURFACE_FACES; i++)
        cmd.face[i].numMipLevels =
            num_mip_levels ? num_mip_levels[i] : 0u;
    cmd.multisampleCount = multisample_count;
    cmd.autogenFilter = autogen_filter;
    return svga3_submit_3d(SVGA3_3D_CMD_SURFACE_DEFINE_V2, &cmd,
                           (uint32_t)sizeof(cmd));
}

int svga3_3d_surface_destroy(uint32_t sid)
{
    svga3_cmd_destroy_surface_t cmd;
    cmd.sid = sid;
    return svga3_submit_3d(SVGA3_3D_CMD_SURFACE_DESTROY, &cmd,
                           (uint32_t)sizeof(cmd));
}

int svga3_3d_clear(uint32_t cid, uint32_t clear_flag, uint32_t color,
                   float depth, uint32_t stencil)
{
    svga3_cmd_clear_t cmd;

    cmd.cid = cid;
    cmd.clearFlag = clear_flag;
    cmd.color = color;
    cmd.depth = depth;
    cmd.stencil = stencil;
    return svga3_submit_3d(SVGA3_3D_CMD_CLEAR, &cmd, (uint32_t)sizeof(cmd));
}

int svga3_3d_present(uint32_t sid)
{
    svga3_cmd_present_t cmd;
    cmd.sid = sid;
    return svga3_submit_3d(SVGA3_3D_CMD_PRESENT, &cmd, (uint32_t)sizeof(cmd));
}

int svga3_3d_blit_to_screen(uint32_t sid, uint32_t face, uint32_t mipmap,
                            int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1,
                            uint32_t dest_screen_id,
                            int32_t dx0, int32_t dy0, int32_t dx1, int32_t dy1)
{
    svga3_cmd_blit_surface_to_screen_t cmd;

    if (sx1 <= sx0 || sy1 <= sy0 || dx1 <= dx0 || dy1 <= dy0)
        return -1;
    cmd.srcImage.sid = sid;
    cmd.srcImage.face = face;
    cmd.srcImage.mipmap = mipmap;
    cmd.srcRect.left = sx0;
    cmd.srcRect.top = sy0;
    cmd.srcRect.right = sx1;
    cmd.srcRect.bottom = sy1;
    cmd.destScreenId = dest_screen_id;
    cmd.destRect.left = dx0;
    cmd.destRect.top = dy0;
    cmd.destRect.right = dx1;
    cmd.destRect.bottom = dy1;
    return svga3_submit_3d(SVGA3_3D_CMD_BLIT_SURFACE_TO_SCREEN, &cmd,
                           (uint32_t)sizeof(cmd));
}

int svga3_3d_surface_dma(const svga3_cmd_surface_dma_t *dma)
{
    if (!dma)
        return -1;
    return svga3_submit_3d(SVGA3_3D_CMD_SURFACE_DMA, dma,
                           (uint32_t)sizeof(*dma));
}

int svga3_3d_flush(void)
{
    return svga3_sync_internal();
}

int svga3_sync(void)
{
    if (!g_svga3.ready)
        return -1;
    return svga3_sync_internal();
}

/* --- Аппаратный alpha-курсор VMSVGA (SVGA_CMD_DEFINE_ALPHA_CURSOR) --- */
#define SVGA3_CURSOR_MAX 64u
static uint32_t g_cur_cache[SVGA3_CURSOR_MAX * SVGA3_CURSOR_MAX];
static uint32_t g_cur_w, g_cur_h, g_cur_hot_x, g_cur_hot_y;
static int g_cur_defined, g_cur_visible;

int svga3_has_alpha_cursor(void)
{
    return g_svga3.ready &&
           (g_svga3.capabilities & SVGA3_CAP_ALPHA_CURSOR) != 0u;
}

int svga3_cursor_define(uint32_t hot_x, uint32_t hot_y, uint32_t w,
                        uint32_t h, const uint32_t *pixels,
                        uint32_t pitch_pixels)
{
    svga3_fifo_op_t op;
    uint32_t hdr[6];
    uint32_t x, y, total;

    if (!svga3_has_alpha_cursor() || !pixels || w == 0u || h == 0u ||
        w > SVGA3_CURSOR_MAX || h > SVGA3_CURSOR_MAX ||
        pitch_pixels < w)
        return -1;
    if (g_cur_defined && g_cur_w == w && g_cur_h == h &&
        g_cur_hot_x == hot_x && g_cur_hot_y == hot_y) {
        int same = 1;
        for (y = 0u; y < h && same; y++)
            for (x = 0u; x < w; x++)
                if (g_cur_cache[y * w + x] != pixels[y * pitch_pixels + x]) {
                    same = 0;
                    break;
                }
        if (same)
            return 0;
    }
    total = 6u * 4u + w * h * 4u;
    if (total < 24u || svga3_op_begin(total, &op) != 0)
        return -1;
    hdr[0] = SVGA3_CMD_DEFINE_ALPHA_CURSOR;
    hdr[1] = 0u; /* id */
    hdr[2] = hot_x;
    hdr[3] = hot_y;
    hdr[4] = w;
    hdr[5] = h;
    for (y = 0u; y < h; y++)
        for (x = 0u; x < w; x++)
            g_cur_cache[y * w + x] = pixels[y * pitch_pixels + x];
    if (svga3_op_write(&op, hdr, 24u) != 0 ||
        svga3_op_write(&op, g_cur_cache, w * h * 4u) != 0 ||
        svga3_op_commit(&op) != 0)
        return -1;
    g_cur_w = w;
    g_cur_h = h;
    g_cur_hot_x = hot_x;
    g_cur_hot_y = hot_y;
    g_cur_defined = 1;
    return 0;
}

int svga3_cursor_move(int32_t x, int32_t y)
{
    int32_t dx, dy;

    if (!svga3_has_alpha_cursor())
        return -1;
    if (!g_cur_defined)
        return 0;
    dx = x - (int32_t)g_cur_hot_x;
    dy = y - (int32_t)g_cur_hot_y;
    svga3_reg_write(SVGA3_REG_CURSOR_ID, 0u);
    svga3_reg_write(SVGA3_REG_CURSOR_X, (uint32_t)dx);
    svga3_reg_write(SVGA3_REG_CURSOR_Y, (uint32_t)dy);
    if (!g_cur_visible) {
        svga3_reg_write(SVGA3_REG_CURSOR_ON, SVGA3_CURSOR_ON_SHOW);
        g_cur_visible = 1;
    }
    return 0;
}

int svga3_cursor_hide(void)
{
    if (!g_svga3.ready)
        return -1;
    svga3_reg_write(SVGA3_REG_CURSOR_ON, SVGA3_CURSOR_ON_HIDE);
    g_cur_visible = 0;
    return 0;
}
