/* btop для DeltaOS — полноэкранный системный монитор в стиле btop++.
 *
 * Использует syscalls мониторинга ядра (SYS_CPU_STATS, SYS_LOADAVG,
 * SYS_PROC_INFO, SYS_MEM_STATS, SYS_DISK_STATS, SYS_NET_STATS,
 * SYS_SLEEP_IDLE), рисует в 256-цветной текстовой сетке VGA/фреймбуфера
 * (vga_put_cell_cp) с глифами рамок/блоков из /system/fonts/symbols.dfnt.
 * Управление: стрелки/Enter/PgUp/PgDn/Home/End, Tab, 1..5, p/P, f//,
 * e, r, s, k/K, h/?, o/F2, Esc/m, q; мышь — выбор процесса и фокус. */
#include "libdelta.h"
#include "meteorit_tui.h"

#define MAX_COLS 96
#define MAX_ROWS 42
#define HIST_LEN 256
#define MAX_CPUS 8
#define MAX_PROCS 32
#define MAX_DISKS 21
#define MAX_IFACES 8

/* Цветовые слоты темы (индексы палитры 256 цветов; в текстовом режиме
 * приводятся к ближайшим 16 VGA-цветам). */
enum {
    TC_BG, TC_PANEL, TC_FG, TC_BRIGHT, TC_GRAY, TC_DIM, TC_BORDER,
    TC_TITLE, TC_TITLE_BG, TC_HDR_BG, TC_HDR_FG, TC_ACCENT, TC_GREEN,
    TC_YELLOW, TC_ORANGE, TC_RED, TC_BLUE, TC_MAGENTA, TC_CYAN,
    TC_SEL_BG, TC_SEL_FG, TC_METER_BG, TC_COUNT
};

typedef struct {
    const char *name;
    uint8_t c[TC_COUNT];
} theme_def_t;

static const theme_def_t g_themes[] = {
    { "Default",
      { 234, 235, 250, 255, 244, 240, 240, 81, 235, 24, 255, 81,
        78, 221, 215, 203, 69, 213, 81, 31, 255, 238 } },
    { "Dracula",
      { 235, 236, 252, 255, 245, 241, 61, 141, 236, 61, 255, 141,
        84, 222, 215, 204, 75, 213, 117, 61, 255, 238 } },
    { "Light",
      { 255, 254, 234, 232, 242, 248, 248, 25, 254, 31, 255, 25,
        28, 130, 166, 124, 25, 90, 31, 153, 232, 250 } },
    { "Mono",
      { 232, 234, 250, 255, 245, 240, 244, 255, 234, 238, 255, 252,
        250, 252, 250, 255, 250, 250, 252, 250, 232, 238 } }
};
#define THEME_COUNT ((int)(sizeof(g_themes) / sizeof(g_themes[0])))
static uint8_t tc[TC_COUNT];
static int theme_idx;
static int text_mode;

static const uint32_t g_intervals[] = { 250, 500, 1000, 2000, 5000 };
#define INTERVAL_COUNT ((int)(sizeof(g_intervals) / sizeof(g_intervals[0])))
static int interval_idx = 2;
static uint32_t update_ms;

static int cols, rows;
static int show_cpu = 1, show_mem = 1, show_disks = 1, show_net = 1, show_proc = 1;
static int preset_cur = 0;
static int tree_mode, reverse_sort = 1, show_cores = 1;
static int paused;
static int running = 1;
static int need_redraw = 1;

/* --- палитра / перевод в 16 VGA-цветов ---------------------------------- */

static const uint8_t vga16_rgb[16][3] = {
    {0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},
    {170,85,0},{170,170,170},{85,85,85},{85,85,255},{85,255,85},{85,255,255},
    {255,85,85},{255,85,255},{255,255,85},{255,255,255}
};

static void xterm_rgb(unsigned idx, int *r, int *g, int *b)
{
    static const int lv[6] = { 0, 95, 135, 175, 215, 255 };
    if (idx < 16) {
        *r = vga16_rgb[idx][0];
        *g = vga16_rgb[idx][1];
        *b = vga16_rgb[idx][2];
    } else if (idx < 232) {
        unsigned v = idx - 16;
        *r = lv[v / 36];
        *g = lv[(v / 6) % 6];
        *b = lv[v % 6];
    } else {
        int gv = 8 + 10 * (int)(idx - 232);
        if (gv > 255) gv = 255;
        *r = *g = *b = gv;
    }
}

static uint8_t to_vga16(uint8_t idx)
{
    int r, g, b, i, best = 0, best_d = 0x7FFFFFFF;
    xterm_rgb(idx, &r, &g, &b);
    for (i = 0; i < 16; i++) {
        int dr = r - vga16_rgb[i][0];
        int dg = g - vga16_rgb[i][1];
        int db = b - vga16_rgb[i][2];
        int d = dr * dr + dg * dg + db * db;
        if (d < best_d) { best_d = d; best = i; }
    }
    return (uint8_t)best;
}

static void set_theme(int idx)
{
    int i;
    if (idx < 0 || idx >= THEME_COUNT) idx = 0;
    theme_idx = idx;
    for (i = 0; i < TC_COUNT; i++)
        tc[i] = text_mode ? to_vga16(g_themes[idx].c[i]) : g_themes[idx].c[i];
}

/* --- строковые/числовые помощники --------------------------------------- */

static unsigned slen(const char *s)
{
    unsigned n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static void scopy(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0;
    if (!dst || cap == 0) return;
    while (src && src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int sci_eq(char a, char b)
{
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    return a == b;
}

static int sci_contains(const char *hay, const char *needle)
{
    unsigned nl = slen(needle), hl = slen(hay), i, j;
    if (nl == 0) return 1;
    if (nl > hl) return 0;
    for (i = 0; i + nl <= hl; i++) {
        for (j = 0; j < nl; j++)
            if (!sci_eq(hay[i + j], needle[j])) break;
        if (j == nl) return 1;
    }
    return 0;
}

static void sapp(char *dst, unsigned cap, unsigned *len, const char *src)
{
    if (!dst || !len) return;
    while (src && *src && *len + 1 < cap)
        dst[(*len)++] = *src++;
    dst[*len] = '\0';
}

static void sapp_ch(char *dst, unsigned cap, unsigned *len, char c)
{
    char one[2];
    one[0] = c; one[1] = '\0';
    sapp(dst, cap, len, one);
}

static void sapp_u64(char *dst, unsigned cap, unsigned *len, uint64_t v)
{
    char tmp[24];
    unsigned n = 0;
    if (v == 0) { sapp_ch(dst, cap, len, '0'); return; }
    while (v > 0 && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0) sapp_ch(dst, cap, len, tmp[--n]);
}

static void sapp_uint_pad(char *dst, unsigned cap, unsigned *len, uint32_t v,
                          int width)
{
    char tmp[16];
    unsigned n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v > 0 && n < sizeof(tmp)) { tmp[n++] = (char)('0' + v % 10u); v /= 10u; }
    while ((int)n < width) tmp[n++] = '0';
    while (n > 0) sapp_ch(dst, cap, len, tmp[--n]);
}

static void fmt_size(char *dst, unsigned cap, uint64_t bytes)
{
    static const char *units[] = { "B", "KiB", "MiB", "GiB", "TiB" };
    unsigned len = 0, u = 0;
    uint64_t div = 1;
    dst[0] = '\0';
    if (bytes < 1024u) {
        sapp_u64(dst, cap, &len, bytes);
        sapp(dst, cap, &len, " B");
        return;
    }
    while (u < 4u && bytes / (div * 1024u) > 0) { div *= 1024u; u++; }
    {
        uint64_t whole = bytes / div;
        uint64_t tenths = ((bytes % div) * 10u + div / 2u) / div;
        if (tenths >= 10u) { whole++; tenths = 0; }
        sapp_u64(dst, cap, &len, whole);
        sapp_ch(dst, cap, &len, '.');
        sapp_ch(dst, cap, &len, (char)('0' + tenths));
        sapp_ch(dst, cap, &len, ' ');
        sapp(dst, cap, &len, units[u]);
    }
}

static void fmt_rate(char *dst, unsigned cap, uint64_t bytes_per_sec)
{
    unsigned len = 0;
    fmt_size(dst, cap, bytes_per_sec);
    len = slen(dst);
    sapp(dst, cap, &len, "/s");
}

static void fmt_pct(char *dst, unsigned cap, uint32_t permille)
{
    unsigned len = 0;
    dst[0] = '\0';
    sapp_u64(dst, cap, &len, permille / 10u);
    sapp_ch(dst, cap, &len, '.');
    sapp_ch(dst, cap, &len, (char)('0' + (permille % 10u)));
    sapp_ch(dst, cap, &len, '%');
}

static void fmt_proccpu(char *dst, unsigned cap, uint32_t deci)
{
    unsigned len = 0;
    dst[0] = '\0';
    sapp_u64(dst, cap, &len, deci / 10u);
    sapp_ch(dst, cap, &len, '.');
    sapp_ch(dst, cap, &len, (char)('0' + (deci % 10u)));
    sapp_ch(dst, cap, &len, '%');
}

static void fmt_uptime(char *dst, unsigned cap, uint32_t ms)
{
    unsigned len = 0;
    uint32_t sec = ms / 1000u;
    uint32_t h = sec / 3600u, m = (sec / 60u) % 60u, s = sec % 60u;
    dst[0] = '\0';
    sapp_uint_pad(dst, cap, &len, h, 2);
    sapp_ch(dst, cap, &len, ':');
    sapp_uint_pad(dst, cap, &len, m, 2);
    sapp_ch(dst, cap, &len, ':');
    sapp_uint_pad(dst, cap, &len, s, 2);
}

static void fmt_load(char *dst, unsigned cap, uint32_t hundredths)
{
    unsigned len = 0;
    dst[0] = '\0';
    sapp_u64(dst, cap, &len, hundredths / 100u);
    sapp_ch(dst, cap, &len, '.');
    sapp_uint_pad(dst, cap, &len, hundredths % 100u, 2);
}

/* --- сетка ячеек и отрисовка -------------------------------------------- */

static uint16_t cell_ch[MAX_ROWS][MAX_COLS];
static uint8_t cell_fg[MAX_ROWS][MAX_COLS];
static uint8_t cell_bg[MAX_ROWS][MAX_COLS];
static uint16_t shown_ch[MAX_ROWS][MAX_COLS];
static uint8_t shown_fg[MAX_ROWS][MAX_COLS];
static uint8_t shown_bg[MAX_ROWS][MAX_COLS];

static const uint32_t CP_HLINE = 0x2500;
static const uint32_t CP_VLINE = 0x2502;
static const uint32_t CP_TL = 0x256D, CP_TR = 0x256E, CP_BL = 0x2570, CP_BR = 0x256F;
static const uint32_t CP_FULL = 0x2588;
static const uint32_t CP_UP = 0x25B2, CP_DOWN = 0x25BC;

static void put_cp(int x, int y, uint32_t cp, uint8_t fg, uint8_t bg)
{
    if (x < 0 || y < 0 || x >= cols || y >= rows) return;
    if (y == 0) return;
    cell_ch[y][x] = (uint16_t)cp;
    cell_fg[y][x] = fg;
    cell_bg[y][x] = bg;
}

static void fill_rect(int x, int y, int w, int h, uint32_t cp, uint8_t fg,
                      uint8_t bg)
{
    int i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            put_cp(x + i, y + j, cp, fg, bg);
}

static unsigned utf8_decode_cp(const char *s, unsigned *adv)
{
    const unsigned char *p = (const unsigned char *)s;
    if (adv) *adv = 1;
    if (!p[0]) return 0;
    if (p[0] < 0x80u) return p[0];
    if (p[0] >= 0xC2u && p[0] <= 0xDFu && p[1]) {
        if (adv) *adv = 2;
        return ((unsigned)(p[0] & 0x1Fu) << 6) | (unsigned)(p[1] & 0x3Fu);
    }
    if (p[0] >= 0xE0u && p[0] <= 0xEFu && p[1] && p[2]) {
        if (adv) *adv = 3;
        return ((unsigned)(p[0] & 0x0Fu) << 12) |
               ((unsigned)(p[1] & 0x3Fu) << 6) | (unsigned)(p[2] & 0x3Fu);
    }
    return '?';
}

static void draw_str(int x, int y, const char *s, int maxw, uint8_t fg,
                     uint8_t bg)
{
    int col = 0;
    if (!s || maxw <= 0) return;
    while (*s && col < maxw) {
        unsigned adv, cp = utf8_decode_cp(s, &adv);
        if (!cp) break;
        if (!text_mode && cp < 0x20u) { s += adv; continue; }
        put_cp(x + col, y, cp, fg, bg);
        s += adv;
        col++;
    }
}

static void draw_str_r(int x_right, int y, const char *s, int maxw, uint8_t fg,
                       uint8_t bg)
{
    int len = (int)slen(s);
    int x0 = x_right - len + 1;
    if (len > maxw) { x0 = x_right - maxw + 1; s += (len - maxw); }
    draw_str(x0, y, s, maxw, fg, bg);
}

static void invalidate_shown(void)
{
    int x, y;
    for (y = 0; y < MAX_ROWS; y++)
        for (x = 0; x < MAX_COLS; x++) {
            shown_ch[y][x] = 0xFFFFu;
            shown_fg[y][x] = 0xFFu;
            shown_bg[y][x] = 0xFFu;
        }
}

static void clear_cells(void)
{
    int x, y;
    for (y = 1; y < rows; y++)
        for (x = 0; x < cols; x++) {
            cell_ch[y][x] = ' ';
            cell_fg[y][x] = tc[TC_FG];
            cell_bg[y][x] = tc[TC_BG];
        }
}

static void flush_screen(void)
{
    int x, y;
    int tui = meteorit_tui_active();
    for (y = 1; y < rows; y++) {
        for (x = 0; x < cols; x++) {
            if (shown_ch[y][x] == cell_ch[y][x] &&
                shown_fg[y][x] == cell_fg[y][x] &&
                shown_bg[y][x] == cell_bg[y][x])
                continue;
            if (tui)
                meteorit_tui_put_cell_cp(x, y, cell_ch[y][x],
                                         cell_fg[y][x], cell_bg[y][x]);
            else
                vga_put_cell_cp(x, y, cell_ch[y][x], cell_fg[y][x],
                                cell_bg[y][x]);
            shown_ch[y][x] = cell_ch[y][x];
            shown_fg[y][x] = cell_fg[y][x];
            shown_bg[y][x] = cell_bg[y][x];
        }
    }
    if (tui)
        meteorit_tui_present();
}

static int update_geometry(void)
{
    int tui = meteorit_tui_active();
    int nc = tui ? meteorit_tui_cols() : (int)vga_screen_cols();
    int nr = tui ? meteorit_tui_rows() : (int)vga_screen_rows();
    int old_text = text_mode;
    int changed;
    if (nc > MAX_COLS) nc = MAX_COLS;
    if (nr > MAX_ROWS) nr = MAX_ROWS;
    if (nc < 20) nc = 20;
    if (nr < 8) nr = 8;
    changed = (nc != cols || nr != rows);
    cols = nc;
    rows = nr;
    text_mode = !tui && cols <= 80 && rows <= 25;
    if (text_mode != old_text || changed) {
        set_theme(theme_idx);
        invalidate_shown();
    }
    return changed;
}

/* --- состояние мониторинга ---------------------------------------------- */

static struct sys_system_info g_sys;
static int g_sys_ok;
static int have_sample;
static uint32_t last_sample_ms;

static int seq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

static void hist_push(uint32_t *h, int *len, int *pos, uint32_t v)
{
    h[*pos] = v;
    *pos = (*pos + 1) % HIST_LEN;
    if (*len < HIST_LEN) (*len)++;
}

/* Значение образца d (0 = самый свежий) из кольцевой истории. */
static uint32_t hist_get(const uint32_t *h, int len, int pos, int d)
{
    int idx;
    if (d < 0 || d >= len) return 0;
    idx = (pos - 1 - d) % HIST_LEN;
    if (idx < 0) idx += HIST_LEN;
    return h[idx];
}

typedef struct {
    uint32_t prev_total[MAX_CPUS];
    uint32_t prev_busy[MAX_CPUS];
    uint32_t core[MAX_CPUS];
    int ncpu;
    uint32_t total;          /* промилле 0..1000 */
    uint32_t switches;
    uint32_t ready;
    uint32_t cur_tasks;
    uint32_t hist[HIST_LEN];
    int hist_len, hist_pos;
} cpu_state_t;
static cpu_state_t g_cpud;

static uint32_t g_load1, g_load5, g_load15, g_running;

typedef struct {
    uint64_t total, used, free, available, cached, heap_total, heap_used;
    uint64_t swap_total, swap_used;
    uint32_t processes, threads;
    uint32_t hist[HIST_LEN];
    int hist_len, hist_pos;
} mem_state_t;
static mem_state_t g_memd;

typedef struct {
    int ok;
    uint32_t active;
    uint32_t frames;
    uint32_t fps_x100;
    uint32_t frame_us_last;
    uint32_t frame_us_avg;
    uint32_t compose_us_avg;
    uint32_t compose_us_p95;
    uint32_t copy_back_us_avg;
    uint32_t draw_us_avg;
    uint32_t cursor_us_avg;
    uint32_t load_pm;
    uint32_t prev_frames;
    uint32_t prev_ms;
    int have_prev;
    uint32_t hist[HIST_LEN];
    int hist_len, hist_pos;
} gpu_state_t;
static gpu_state_t g_gpud;

typedef struct {
    struct sys_disk_info info;
    uint64_t prev_r, prev_w;
    int have_prev;
    uint64_t r_rate, w_rate;
} disk_row_t;
static disk_row_t g_disks[MAX_DISKS];
static disk_row_t g_tmp_disks[MAX_DISKS];
static int g_disk_count;

typedef struct {
    struct sys_net_info info;
    uint64_t prev_rx, prev_tx;
    int have_prev;
    uint64_t rx_rate, tx_rate;
    uint32_t rx_hist[HIST_LEN];
    uint32_t tx_hist[HIST_LEN];
    int hist_len, hist_pos;
} net_iface_t;
static net_iface_t g_nets[MAX_IFACES];
static net_iface_t g_tmp_nets[MAX_IFACES];
static int g_net_count;

typedef struct {
    struct sys_proc_info p;
    uint32_t cpu_deci;       /* десятые доли процента (1000 = 100%) */
} proc_item_t;
static proc_item_t g_raw[MAX_PROCS];
static int g_raw_count;
typedef struct {
    struct sys_proc_info p;
    uint32_t cpu_deci;
    int depth;
} proc_row_t;
static proc_row_t g_proc_rows[MAX_PROCS];
static int g_proc_count;
static int g_proc_sel, g_proc_top;

typedef struct { int32_t pid; uint64_t ticks; } prev_proc_t;
static prev_proc_t g_prev_procs[MAX_PROCS];
static int g_prev_count;

static void rebuild_proc_rows(void);

/* --- последовательный порт (маркеры для QEMU-теста) --------------------- */

static void serial_line(const char *s)
{
    delta_serial_print(s);
}

static void serial_kv(const char *key, const char *val)
{
    char buf[192];
    unsigned len = 0;
    buf[0] = '\0';
    sapp(buf, sizeof(buf), &len, key);
    sapp(buf, sizeof(buf), &len, val);
    sapp(buf, sizeof(buf), &len, "\n");
    delta_serial_print(buf);
}

static void serial_kv_u64(const char *key, uint64_t v)
{
    char buf[192];
    unsigned len = 0;
    buf[0] = '\0';
    sapp(buf, sizeof(buf), &len, key);
    sapp_u64(buf, sizeof(buf), &len, v);
    sapp(buf, sizeof(buf), &len, "\n");
    delta_serial_print(buf);
}

/* --- выборка данных ------------------------------------------------------ */

static void sample_cpu(void)
{
    int nc = g_sys_ok ? (int)g_sys.cpu_count : 1;
    int i;
    uint64_t sum_db = 0, sum_dt = 0;
    uint32_t sw = 0, rdy = 0, cur = 0;

    if (nc < 1) nc = 1;
    if (nc > MAX_CPUS) nc = MAX_CPUS;
    g_cpud.ncpu = nc;
    for (i = 0; i < MAX_CPUS; i++) {
        if (i >= nc) { g_cpud.core[i] = 0; continue; }
        {
            struct sys_cpu_stat st;
            if (!delta_cpu_stats((unsigned)i, &st)) {
                g_cpud.core[i] = 0;
                continue;
            }
            if (have_sample) {
                uint32_t dt = st.total_ticks - g_cpud.prev_total[i];
                uint32_t db = st.busy_ticks - g_cpud.prev_busy[i];
                if (dt == 0 || st.total_ticks < g_cpud.prev_total[i]) {
                    g_cpud.core[i] = 0;
                } else {
                    if (db > dt) db = dt;
                    g_cpud.core[i] = (uint32_t)(((uint64_t)db * 1000u) / dt);
                    sum_db += db;
                    sum_dt += dt;
                }
            } else {
                g_cpud.core[i] = 0;
            }
            g_cpud.prev_total[i] = st.total_ticks;
            g_cpud.prev_busy[i] = st.busy_ticks;
            sw += st.switches;
            rdy += st.ready;
            if (st.current_task > 0) cur++;
        }
    }
    g_cpud.total = (have_sample && sum_dt > 0)
                       ? (uint32_t)((sum_db * 1000u) / sum_dt) : 0;
    if (g_cpud.total > 1000u) g_cpud.total = 1000u;
    g_cpud.switches = sw;
    g_cpud.ready = rdy;
    g_cpud.cur_tasks = cur;
    hist_push(g_cpud.hist, &g_cpud.hist_len, &g_cpud.hist_pos, g_cpud.total);
}

static void sample_load(void)
{
    struct sys_load_avg la;
    if (delta_loadavg(&la)) {
        g_load1 = la.load1;
        g_load5 = la.load5;
        g_load15 = la.load15;
        g_running = la.running;
    } else {
        g_load1 = g_load5 = g_load15 = g_running = 0;
    }
}

static void sample_mem(void)
{
    struct sys_mem_stats m;
    uint32_t pct = 0;
    if (!delta_mem_stats(&m)) return;
    g_memd.total = m.total_bytes;
    g_memd.used = m.used_bytes;
    g_memd.free = m.free_bytes;
    g_memd.available = m.available_bytes;
    g_memd.cached = m.cached_bytes;
    g_memd.heap_total = m.heap_total_bytes;
    g_memd.heap_used = m.heap_used_bytes;
    g_memd.swap_total = m.swap_total_bytes;
    g_memd.swap_used = m.swap_used_bytes;
    g_memd.processes = m.processes;
    g_memd.threads = m.threads;
    if (m.total_bytes > 0)
        pct = (uint32_t)((m.used_bytes * 1000u) / m.total_bytes);
    if (pct > 1000u) pct = 1000u;
    hist_push(g_memd.hist, &g_memd.hist_len, &g_memd.hist_pos, pct);
}

static void sample_gpu(void)
{
    struct sys_gpu_stats g;
    uint32_t now_ms = delta_uptime_ms();
    if (!delta_gpu_stats(&g)) {
        g_gpud.ok = 0;
        g_gpud.load_pm = 0;
        g_gpud.fps_x100 = 0;
        g_gpud.have_prev = 0;
        hist_push(g_gpud.hist, &g_gpud.hist_len, &g_gpud.hist_pos, 0u);
        return;
    }
    g_gpud.ok = 1;
    g_gpud.active = g.active;
    g_gpud.frames = g.frames;
    {
        uint32_t df = 0u, dt = 0u;
        if (g_gpud.have_prev && now_ms > g_gpud.prev_ms &&
            g.frames >= g_gpud.prev_frames) {
            df = g.frames - g_gpud.prev_frames;
            dt = now_ms - g_gpud.prev_ms;
            g_gpud.fps_x100 = (uint32_t)(((uint64_t)df * 100000ull) / dt);
        } else if (!g_gpud.have_prev) {
            g_gpud.fps_x100 = 0;
        }
        g_gpud.prev_frames = g.frames;
        g_gpud.prev_ms = now_ms;
        g_gpud.have_prev = 1;
        if (df > 0u && dt > 0u) {
            uint64_t busy = (uint64_t)df * (uint64_t)g.compose_us_avg;
            /* busy — мкс композитинга за интервал dt мс; доля в промилле
             * = busy / dt (мс) (т.к. busy_us / (dt_ms*1000) * 1000). */
            busy /= dt;
            if (busy > 1000u) busy = 1000u;
            g_gpud.load_pm = (uint32_t)busy;
            g_gpud.frame_us_last = g.frame_us_last;
            g_gpud.frame_us_avg = g.frame_us_avg;
            g_gpud.compose_us_avg = g.compose_us_avg;
            g_gpud.compose_us_p95 = g.compose_us_p95;
            g_gpud.copy_back_us_avg = g.copy_back_us_avg;
            g_gpud.draw_us_avg = g.draw_us_avg;
            g_gpud.cursor_us_avg = g.cursor_us_avg;
        } else {
            /* За интервал не было кадров — графика простаивает. */
            g_gpud.load_pm = 0u;
            g_gpud.frame_us_last = 0u;
            g_gpud.compose_us_avg = 0u;
            g_gpud.compose_us_p95 = 0u;
            g_gpud.copy_back_us_avg = 0u;
            g_gpud.draw_us_avg = 0u;
            g_gpud.cursor_us_avg = 0u;
        }
    }
    hist_push(g_gpud.hist, &g_gpud.hist_len, &g_gpud.hist_pos,
              g_gpud.load_pm);
}

static void sample_disks(uint32_t elapsed_ms)
{
    int idx, nn = 0;
    for (idx = 0; idx < MAX_DISKS; idx++) {
        struct sys_disk_info di;
        int i, found = -1;
        if (!delta_disk_stats((unsigned)idx, &di)) break;
        if (nn >= MAX_DISKS) break;
        for (i = 0; i < g_disk_count; i++)
            if (seq(g_disks[i].info.name, di.name)) { found = i; break; }
        g_tmp_disks[nn].info = di;
        g_tmp_disks[nn].r_rate = 0;
        g_tmp_disks[nn].w_rate = 0;
        g_tmp_disks[nn].have_prev = 1;
        g_tmp_disks[nn].prev_r = di.read_bytes;
        g_tmp_disks[nn].prev_w = di.write_bytes;
        if (found >= 0 && g_disks[found].have_prev && have_sample &&
            elapsed_ms > 0) {
            uint64_t dr = di.read_bytes >= g_disks[found].prev_r
                              ? di.read_bytes - g_disks[found].prev_r : 0;
            uint64_t dw = di.write_bytes >= g_disks[found].prev_w
                              ? di.write_bytes - g_disks[found].prev_w : 0;
            g_tmp_disks[nn].r_rate = dr * 1000u / elapsed_ms;
            g_tmp_disks[nn].w_rate = dw * 1000u / elapsed_ms;
        }
        nn++;
    }
    for (idx = 0; idx < nn; idx++)
        g_disks[idx] = g_tmp_disks[idx];
    g_disk_count = nn;
}

static void sample_nets(uint32_t elapsed_ms)
{
    int idx, nn = 0;
    for (idx = 0; idx < MAX_IFACES; idx++) {
        struct sys_net_info ni;
        int i, found = -1;
        net_iface_t *dst;
        if (!delta_net_stats((unsigned)idx, &ni)) break;
        if (nn >= MAX_IFACES) break;
        for (i = 0; i < g_net_count; i++)
            if (seq(g_nets[i].info.name, ni.name)) { found = i; break; }
        dst = &g_tmp_nets[nn];
        if (found >= 0) {
            *dst = g_nets[found];
        } else {
            uint32_t j;
            uint8_t *p = (uint8_t *)dst;
            for (j = 0; j < sizeof(*dst); j++) p[j] = 0;
        }
        dst->rx_rate = 0;
        dst->tx_rate = 0;
        if (found >= 0 && g_nets[found].have_prev && have_sample &&
            elapsed_ms > 0) {
            uint64_t dr = ni.rx_bytes >= g_nets[found].prev_rx
                              ? ni.rx_bytes - g_nets[found].prev_rx : 0;
            uint64_t dt = ni.tx_bytes >= g_nets[found].prev_tx
                              ? ni.tx_bytes - g_nets[found].prev_tx : 0;
            dst->rx_rate = dr * 1000u / elapsed_ms;
            dst->tx_rate = dt * 1000u / elapsed_ms;
        }
        dst->info = ni;
        dst->prev_rx = ni.rx_bytes;
        dst->prev_tx = ni.tx_bytes;
        dst->have_prev = 1;
        if (dst->rx_rate > 0xFFFFFFFFu) dst->rx_rate = 0xFFFFFFFFu;
        if (dst->tx_rate > 0xFFFFFFFFu) dst->tx_rate = 0xFFFFFFFFu;
        hist_push(dst->rx_hist, &dst->hist_len, &dst->hist_pos,
                  (uint32_t)dst->rx_rate);
        hist_push(dst->tx_hist, &dst->hist_len, &dst->hist_pos,
                  (uint32_t)dst->tx_rate);
        nn++;
    }
    for (idx = 0; idx < nn; idx++)
        g_nets[idx] = g_tmp_nets[idx];
    g_net_count = nn;
}

static void sample_procs(uint32_t elapsed_ms)
{
    int slot, n = 0;
    prev_proc_t next_prev[MAX_PROCS];
    for (slot = 0; slot < (int)SYS_PROC_MAX; slot++) {
        struct sys_proc_info pi;
        uint32_t cpu = 0;
        int i;
        if (!delta_proc_info((unsigned)slot, &pi)) continue;
        if (n >= MAX_PROCS) break;
        if (have_sample && elapsed_ms > 0) {
            for (i = 0; i < g_prev_count; i++) {
                if (g_prev_procs[i].pid == pi.pid) {
                    uint64_t prev = g_prev_procs[i].ticks;
                    uint64_t delta = pi.cpu_ticks >= prev
                                         ? pi.cpu_ticks - prev : 0;
                    uint64_t d = delta * 1000u / elapsed_ms;
                    if (d > 99999u) d = 99999u;
                    cpu = (uint32_t)d;
                    break;
                }
            }
        }
        g_raw[n].p = pi;
        g_raw[n].cpu_deci = cpu;
        next_prev[n].pid = pi.pid;
        next_prev[n].ticks = pi.cpu_ticks;
        n++;
    }
    g_raw_count = n;
    g_prev_count = n;
    for (slot = 0; slot < n; slot++)
        g_prev_procs[slot] = next_prev[slot];
    rebuild_proc_rows();
}

static void sample_all(void)
{
    uint32_t now = delta_uptime_ms();
    uint32_t elapsed = have_sample ? (uint32_t)(now - last_sample_ms) : 0;
    if (have_sample && elapsed == 0) elapsed = 1;
    sample_cpu();
    sample_load();
    sample_mem();
    sample_gpu();
    sample_disks(elapsed);
    sample_nets(elapsed);
    sample_procs(elapsed);
    have_sample = 1;
    last_sample_ms = now;
}

/* --- процессы: фильтр, сортировка, дерево ------------------------------- */

enum { SORT_CPU, SORT_MEM, SORT_PID, SORT_NAME, SORT_THREADS };
static int sort_field = SORT_CPU;
static char filter_text[32];
static char filter_old[32];
static int filtering;
static int focus_box = 5; /* 1 cpu, 2 mem, 3 disks, 4 net, 5 proc */

enum { MODE_MAIN, MODE_MENU, MODE_HELP, MODE_OPTIONS, MODE_PRESETS,
       MODE_DETAIL, MODE_FILTER, MODE_KILL };
static int mode = MODE_MAIN;
static int menu_sel, opt_sel = 0, preset_sel = 0;
static int pending_kill_pid, pending_kill_sig;
static proc_row_t detail_row;
static int detail_ok;
static char msg_text[96];
static uint32_t msg_until;

static const char *sort_name(void)
{
    switch (sort_field) {
    case SORT_CPU: return "cpu";
    case SORT_MEM: return "mem";
    case SORT_PID: return "pid";
    case SORT_NAME: return "prog";
    case SORT_THREADS: return "thr";
    default: return "?";
    }
}

static const char *proc_state_letter(uint32_t st)
{
    switch (st) {
    case 1: return "S"; /* ready */
    case 2: return "R"; /* running */
    case 3: return "Z"; /* zombie */
    default: return "?";
    }
}

static int proc_filter_match(const struct sys_proc_info *p)
{
    char pidbuf[16];
    unsigned len = 0;
    if (!filter_text[0]) return 1;
    if (sci_contains(p->name, filter_text)) return 1;
    pidbuf[0] = '\0';
    sapp_u64(pidbuf, sizeof(pidbuf), &len,
             p->pid > 0 ? (uint64_t)p->pid : (uint64_t)(-p->pid));
    return sci_contains(pidbuf, filter_text);
}

static int proc_cmp(const proc_item_t *a, const proc_item_t *b)
{
    int c = 0;
    switch (sort_field) {
    case SORT_CPU:
        c = a->cpu_deci < b->cpu_deci ? -1 : (a->cpu_deci > b->cpu_deci ? 1 : 0);
        break;
    case SORT_MEM:
        c = a->p.mem_bytes < b->p.mem_bytes ? -1 :
            (a->p.mem_bytes > b->p.mem_bytes ? 1 : 0);
        break;
    case SORT_PID:
        c = a->p.pid < b->p.pid ? -1 : (a->p.pid > b->p.pid ? 1 : 0);
        break;
    case SORT_NAME: {
        const char *sa = a->p.name, *sb = b->p.name;
        while (*sa && *sb) {
            char ca = *sa, cb = *sb;
            if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
            if (ca != cb) { c = (unsigned char)ca < (unsigned char)cb ? -1 : 1; break; }
            sa++; sb++;
        }
        if (c == 0 && *sa != *sb) c = *sa ? 1 : -1;
        break;
    }
    case SORT_THREADS:
        c = a->p.threads < b->p.threads ? -1 :
            (a->p.threads > b->p.threads ? 1 : 0);
        break;
    default: break;
    }
    if (c == 0)
        c = a->p.pid < b->p.pid ? -1 : (a->p.pid > b->p.pid ? 1 : 0);
    return reverse_sort ? -c : c;
}

static void tree_emit(int j, int depth, const int *idx, const int *parent, int m,
                      uint8_t *visited)
{
    int k;
    if (visited[j] || depth > 12 || g_proc_count >= MAX_PROCS) return;
    visited[j] = 1;
    g_proc_rows[g_proc_count].p = g_raw[idx[j]].p;
    g_proc_rows[g_proc_count].cpu_deci = g_raw[idx[j]].cpu_deci;
    g_proc_rows[g_proc_count].depth = depth;
    g_proc_count++;
    for (k = 0; k < m; k++)
        if (!visited[k] && parent[k] == j)
            tree_emit(k, depth + 1, idx, parent, m, visited);
}

static void rebuild_proc_rows(void)
{
    int idx[MAX_PROCS];
    int m = 0, i, j;
    int32_t sel_pid = -1;
    int new_sel = 0;

    if (g_proc_count > 0 && g_proc_sel >= 0 && g_proc_sel < g_proc_count)
        sel_pid = g_proc_rows[g_proc_sel].p.pid;
    for (i = 0; i < g_raw_count; i++) {
        if (proc_filter_match(&g_raw[i].p))
            idx[m++] = i;
    }
    /* сортировка вставками по выбранному полю */
    for (i = 1; i < m; i++) {
        int key = idx[i], p = i - 1;
        while (p >= 0 && proc_cmp(&g_raw[idx[p]], &g_raw[key]) > 0) {
            idx[p + 1] = idx[p];
            p--;
        }
        idx[p + 1] = key;
    }
    g_proc_count = 0;
    if (tree_mode && m > 0) {
        int parent[MAX_PROCS];
        uint8_t visited[MAX_PROCS];
        for (i = 0; i < m; i++) {
            parent[i] = -1;
            visited[i] = 0;
            if (g_raw[idx[i]].p.ppid > 0 &&
                g_raw[idx[i]].p.ppid != g_raw[idx[i]].p.pid) {
                for (j = 0; j < m; j++) {
                    if (j != i &&
                        g_raw[idx[j]].p.pid == g_raw[idx[i]].p.ppid) {
                        parent[i] = j;
                        break;
                    }
                }
            }
        }
        for (i = 0; i < m; i++)
            if (parent[i] < 0)
                tree_emit(i, 0, idx, parent, m, visited);
        for (i = 0; i < m; i++)
            if (!visited[i])
                tree_emit(i, 0, idx, parent, m, visited);
    } else {
        for (i = 0; i < m; i++) {
            g_proc_rows[g_proc_count].p = g_raw[idx[i]].p;
            g_proc_rows[g_proc_count].cpu_deci = g_raw[idx[i]].cpu_deci;
            g_proc_rows[g_proc_count].depth = 0;
            g_proc_count++;
        }
    }
    if (sel_pid > 0) {
        for (i = 0; i < g_proc_count; i++)
            if (g_proc_rows[i].p.pid == sel_pid) { new_sel = i; break; }
    }
    if (g_proc_count <= 0) {
        g_proc_sel = 0;
        g_proc_top = 0;
    } else {
        if (new_sel < 0) new_sel = 0;
        if (new_sel >= g_proc_count) new_sel = g_proc_count - 1;
        g_proc_sel = new_sel;
    }
}

/* --- геометрия блоков --------------------------------------------------- */

typedef struct { int x, y, w, h, shown; } box_t;
static box_t bx_cpu, bx_mem, bx_disks, bx_net, bx_gpu, bx_proc;

static void layout_boxes(void)
{
    int top = 2;
    int ah = rows - top;
    int right_n = show_mem + show_disks + show_net + 1;
    int i;

    bx_cpu.shown = bx_mem.shown = bx_disks.shown = bx_net.shown =
        bx_gpu.shown = bx_proc.shown = 0;
    if (ah < 4) return;

    if (show_proc && right_n > 0) {
        int lw = cols * 56 / 100;
        int cpu_h = 0, ry, rem_w;
        if (lw < 24) lw = cols / 2;
        rem_w = cols - lw;
        if (show_cpu) {
            int share = ah * 30 / 100;
            if (share < 6) share = 6;
            if (share > 13) share = 13;
            if (share > ah - 6) share = ah / 2;
            cpu_h = share;
            bx_cpu.x = 0; bx_cpu.y = top; bx_cpu.w = lw; bx_cpu.h = cpu_h;
            bx_cpu.shown = 1;
        }
        bx_proc.x = 0; bx_proc.y = top + cpu_h; bx_proc.w = lw;
        bx_proc.h = ah - cpu_h; bx_proc.shown = bx_proc.h >= 4;
        ry = top;
        {
            int wsum = 0, used_h = 0;
            int heights[4] = { 0, 0, 0, 0 };
            int flags[4];
            flags[0] = show_mem; flags[1] = show_disks;
            flags[2] = show_net; flags[3] = 1;
            if (flags[0]) wsum += 3;
            if (flags[1]) wsum += 3;
            if (flags[2]) wsum += 4;
            if (flags[3]) wsum += 3;
            for (i = 0; i < 4; i++) {
                if (!flags[i]) continue;
                {
                    int wgt = (i == 1 || i == 3) ? 3 :
                              (i == 2 ? 4 : 3);
                    heights[i] = ah * wgt / (wsum ? wsum : 1);
                    if (heights[i] < 4) heights[i] = 4;
                    used_h += heights[i];
                }
            }
            if (used_h != ah && wsum > 0) {
                for (i = 3; i >= 0; i--)
                    if (flags[i]) { heights[i] += ah - used_h; break; }
            }
            if (flags[0]) {
                bx_mem.x = lw; bx_mem.y = ry; bx_mem.w = rem_w;
                bx_mem.h = heights[0]; bx_mem.shown = bx_mem.h >= 3;
                ry += heights[0];
            }
            if (flags[1]) {
                bx_disks.x = lw; bx_disks.y = ry; bx_disks.w = rem_w;
                bx_disks.h = heights[1]; bx_disks.shown = bx_disks.h >= 3;
                ry += heights[1];
            }
            if (flags[2]) {
                bx_net.x = lw; bx_net.y = ry; bx_net.w = rem_w;
                bx_net.h = heights[2]; bx_net.shown = bx_net.h >= 3;
                ry += heights[2];
            }
            if (flags[3]) {
                bx_gpu.x = lw; bx_gpu.y = ry; bx_gpu.w = rem_w;
                bx_gpu.h = heights[3]; bx_gpu.shown = bx_gpu.h >= 3;
            }
        }
    } else if (show_proc && right_n == 0) {
        bx_proc.x = 0; bx_proc.y = top; bx_proc.w = cols; bx_proc.h = ah;
        bx_proc.shown = 1;
    } else if (!show_proc) {
        int flags[5], wsum = 0, used_h = 0, height[5] = { 0, 0, 0, 0, 0 };
        int y = top;
        int wgt[5] = { 4, 3, 3, 4, 3 };
        flags[0] = show_cpu; flags[1] = show_mem;
        flags[2] = show_disks; flags[3] = show_net; flags[4] = 1;
        for (i = 0; i < 5; i++) {
            if (!flags[i]) continue;
            wsum += wgt[i];
            height[i] = ah * wgt[i] / (wsum ? wsum : 1);
            if (height[i] < 4) height[i] = 4;
            used_h += height[i];
        }
        if (used_h != ah && wsum > 0) {
            for (i = 4; i >= 0; i--)
                if (flags[i]) { height[i] += ah - used_h; break; }
        }
        if (flags[0]) { bx_cpu = (box_t){0, y, cols, height[0], 1}; y += height[0]; }
        if (flags[1]) { bx_mem = (box_t){0, y, cols, height[1], 1}; y += height[1]; }
        if (flags[2]) { bx_disks = (box_t){0, y, cols, height[2], 1}; y += height[2]; }
        if (flags[3]) { bx_net = (box_t){0, y, cols, height[3], 1}; y += height[3]; }
        if (flags[4]) { bx_gpu = (box_t){0, y, cols, height[4], 1}; }
    } else {
        /* show_proc, right_n=0 уже обработан выше */
    }
}

/* --- примитивы отрисовки блоков ----------------------------------------- */

static void draw_box(const box_t *b, const char *title, const char *rtitle,
                     int focused)
{
    int x = b->x, y = b->y, w = b->w, h = b->h;
    uint8_t bf = focused ? tc[TC_TITLE] : tc[TC_BORDER];
    uint8_t bg = tc[TC_PANEL];
    uint32_t hline = text_mode ? '-' : CP_HLINE;
    uint32_t vline = text_mode ? '|' : CP_VLINE;
    uint32_t tl = text_mode ? '+' : CP_TL;
    uint32_t tr = text_mode ? '+' : CP_TR;
    uint32_t bl = text_mode ? '+' : CP_BL;
    uint32_t br = text_mode ? '+' : CP_BR;
    int i, j;

    if (!b->shown || w < 3 || h < 2) return;
    fill_rect(x, y, w, h, ' ', tc[TC_FG], bg);
    for (i = 0; i < w; i++) {
        put_cp(x + i, y, hline, bf, bg);
        put_cp(x + i, y + h - 1, hline, bf, bg);
    }
    for (j = 1; j < h - 1; j++) {
        put_cp(x, y + j, vline, bf, bg);
        put_cp(x + w - 1, y + j, vline, bf, bg);
    }
    put_cp(x, y, tl, bf, bg);
    put_cp(x + w - 1, y, tr, bf, bg);
    put_cp(x, y + h - 1, bl, bf, bg);
    put_cp(x + w - 1, y + h - 1, br, bf, bg);

    if (title && title[0]) {
        char tbuf[64];
        unsigned len = 0;
        tbuf[0] = '\0';
        sapp_ch(tbuf, sizeof(tbuf), &len, ' ');
        sapp(tbuf, sizeof(tbuf), &len, title);
        sapp_ch(tbuf, sizeof(tbuf), &len, ' ');
        draw_str(x + 2, y, tbuf, w - 4, tc[TC_TITLE], bg);
    }
    if (rtitle && rtitle[0] && w > 16) {
        int maxw = w - 14;
        int len = (int)slen(rtitle);
        if (len > maxw) len = maxw;
        draw_str(x + w - 2 - len, y, rtitle, len, tc[TC_GRAY], bg);
    }
}

static void draw_meter(int x, int y, int w, uint32_t permille, uint8_t fg)
{
    int i;
    uint64_t e8;
    if (w <= 0) return;
    if (permille > 1000u) permille = 1000u;
    if (text_mode) {
        int filled = (int)((permille * (uint32_t)w + 500u) / 1000u);
        for (i = 0; i < w; i++)
            put_cp(x + i, y, i < filled ? '#' : ' ', fg, tc[TC_METER_BG]);
        return;
    }
    e8 = (uint64_t)permille * (uint64_t)w * 8u / 1000u;
    for (i = 0; i < w; i++) {
        uint64_t cell8 = e8 > (uint64_t)i * 8u ? e8 - (uint64_t)i * 8u : 0;
        if (cell8 >= 8u) {
            put_cp(x + i, y, CP_FULL, fg, tc[TC_METER_BG]);
        } else if (cell8 > 0u) {
            put_cp(x + i, y, (uint32_t)(0x2580u + cell8), fg, tc[TC_METER_BG]);
        } else {
            put_cp(x + i, y, ' ', fg, tc[TC_METER_BG]);
        }
    }
}

static uint8_t graph_color(int row_from_bottom, int h, uint8_t low,
                           uint8_t mid, uint8_t high)
{
    int pct = h > 0 ? row_from_bottom * 100 / h : 0;
    if (pct < 50) return low;
    if (pct < 80) return mid;
    return high;
}

static void draw_graph(int x, int y, int w, int h, const uint32_t *hist,
                       int hist_len, int hist_pos, uint32_t max_scale,
                       uint8_t low, uint8_t mid, uint8_t high)
{
    int c, r;
    if (w <= 0 || h <= 0) return;
    if (max_scale == 0) max_scale = 1;
    fill_rect(x, y, w, h, ' ', tc[TC_FG], tc[TC_PANEL]);
    for (c = 0; c < w; c++) {
        int d = w - 1 - c;
        uint32_t val = hist_get(hist, hist_len, hist_pos, d);
        uint64_t e8 = (uint64_t)val * (uint64_t)h * 8u / max_scale;
        if (e8 > (uint64_t)h * 8u) e8 = (uint64_t)h * 8u;
        for (r = 0; r < h; r++) {
            int yy = y + h - 1 - r;
            uint64_t cell8;
            uint8_t cc = graph_color(r, h, low, mid, high);
            if (e8 <= (uint64_t)r * 8u) continue;
            cell8 = e8 - (uint64_t)r * 8u;
            if (text_mode) {
                put_cp(x + c, yy, '#', cc, tc[TC_PANEL]);
            } else if (cell8 >= 8u) {
                put_cp(x + c, yy, CP_FULL, cc, tc[TC_PANEL]);
            } else {
                put_cp(x + c, yy, (uint32_t)(0x2580u + cell8), cc, tc[TC_PANEL]);
            }
        }
    }
}

/* --- заголовок и флагманские блоки -------------------------------------- */

static void draw_header(void)
{
    char left[192], right[64];
    unsigned len = 0;
    int y = 1;
    int right_w;
    uint8_t bg = tc[TC_HDR_BG], fg = tc[TC_HDR_FG];

    fill_rect(0, y, cols, 1, ' ', fg, bg);
    /* правая часть: время и пресет */
    right[0] = '\0';
    len = 0;
    sapp(right, sizeof(right), &len, "preset ");
    if (preset_cur >= 0) sapp_u64(right, sizeof(right), &len, (uint64_t)preset_cur);
    else sapp_ch(right, sizeof(right), &len, '-');
    sapp(right, sizeof(right), &len, "  ");
    {
        struct sys_datetime dt;
        if (delta_datetime(&dt)) {
            sapp_uint_pad(right, sizeof(right), &len, dt.hour, 2);
            sapp_ch(right, sizeof(right), &len, ':');
            sapp_uint_pad(right, sizeof(right), &len, dt.minute, 2);
            sapp_ch(right, sizeof(right), &len, ':');
            sapp_uint_pad(right, sizeof(right), &len, dt.second, 2);
        } else {
            sapp(right, sizeof(right), &len, "--:--:--");
        }
    }
    right_w = (int)len;
    draw_str(cols - 1 - right_w, y, right, right_w, fg, bg);

    /* левая/средняя часть */
    left[0] = '\0';
    len = 0;
    sapp(left, sizeof(left), &len, " btop++ ");
    sapp(left, sizeof(left), &len, "DeltaOS");
    sapp(left, sizeof(left), &len, "  uptime ");
    {
        char up[16];
        fmt_uptime(up, sizeof(up), delta_uptime_ms());
        sapp(left, sizeof(left), &len, up);
    }
    sapp(left, sizeof(left), &len, "  load ");
    {
        char ld[16];
        fmt_load(ld, sizeof(ld), g_load1);
        sapp(left, sizeof(left), &len, ld);
        sapp_ch(left, sizeof(left), &len, ' ');
        fmt_load(ld, sizeof(ld), g_load5);
        sapp(left, sizeof(left), &len, ld);
        sapp_ch(left, sizeof(left), &len, ' ');
        fmt_load(ld, sizeof(ld), g_load15);
        sapp(left, sizeof(left), &len, ld);
    }
    sapp(left, sizeof(left), &len, "  cpu ");
    {
        char pct[16];
        fmt_pct(pct, sizeof(pct), g_cpud.total);
        sapp(left, sizeof(left), &len, pct);
    }
    sapp(left, sizeof(left), &len, "  mem ");
    {
        char pct[16];
        uint32_t mp = g_memd.total ?
            (uint32_t)((g_memd.used * 1000u) / g_memd.total) : 0;
        if (mp > 1000u) mp = 1000u;
        fmt_pct(pct, sizeof(pct), mp);
        sapp(left, sizeof(left), &len, pct);
    }
    sapp(left, sizeof(left), &len, "  int ");
    {
        char ib[16];
        unsigned il = 0;
        ib[0] = '\0';
        sapp_u64(ib, sizeof(ib), &il, update_ms);
        sapp(ib, sizeof(ib), &il, "ms");
        sapp(left, sizeof(left), &len, ib);
    }
    if (msg_text[0] && (int32_t)(msg_until - delta_uptime_ms()) > 0) {
        sapp(left, sizeof(left), &len, "  | ");
        sapp(left, sizeof(left), &len, msg_text);
    }
    if (paused) sapp(left, sizeof(left), &len, "  [PAUSED]");
    draw_str(0, y, left, cols - right_w - 2, fg, bg);
}

static void draw_cpu_box(void)
{
    const box_t *b = &bx_cpu;
    int ix, iy, iw, ih;
    char pct[16], model[64];
    uint8_t fg = tc[TC_FG], bg = tc[TC_PANEL];
    int meter_w, per_row, chunk, core_rows, gy, gh, i;

    if (!b->shown) return;
    scopy(model, g_sys_ok && g_sys.cpu_name[0] ? g_sys.cpu_name : "CPU",
          sizeof(model));
    draw_box(b, "cpu", model, focus_box == 1);
    ix = b->x + 1; iy = b->y + 1; iw = b->w - 2; ih = b->h - 2;
    if (iw < 8 || ih < 1) return;
    (void)fg;

    draw_str(ix, iy, "Cpu", 3, tc[TC_TITLE], bg);
    fmt_pct(pct, sizeof(pct), g_cpud.total);
    meter_w = iw - 4 - (int)slen(pct) - 1;
    if (meter_w < 4) meter_w = 4;
    {
        uint8_t mc = g_cpud.total < 500 ? tc[TC_GREEN] :
                     (g_cpud.total < 800 ? tc[TC_YELLOW] : tc[TC_RED]);
        draw_meter(ix + 4, iy, meter_w, g_cpud.total, mc);
        draw_str(ix + 4 + meter_w + 1, iy, pct,
                 iw - 4 - meter_w - 1, tc[TC_BRIGHT], bg);
    }

    core_rows = 0;
    chunk = 18;
    per_row = iw / chunk;
    if (per_row < 1) { per_row = 1; chunk = iw; }
    if (show_cores && ih >= 3 && g_cpud.ncpu > 1) {
        int rows_needed = (g_cpud.ncpu + per_row - 1) / per_row;
        int max_rows = ih - 1 - 1; /* оставить минимум 1 строку графику */
        if (max_rows < 0) max_rows = 0;
        core_rows = rows_needed < max_rows ? rows_needed : max_rows;
        for (i = 0; i < g_cpud.ncpu && i < core_rows * per_row; i++) {
            int row = i / per_row, col = i % per_row;
            int cx = ix + col * chunk;
            int cy = iy + 1 + row;
            char lbl[8], cp[16];
            unsigned ll = 0;
            int mw;
            lbl[0] = '\0';
            sapp_ch(lbl, sizeof(lbl), &ll, 'c');
            sapp_u64(lbl, sizeof(lbl), &ll, (uint64_t)i);
            sapp_ch(lbl, sizeof(lbl), &ll, ' ');
            draw_str(cx, cy, lbl, 3, tc[TC_GRAY], bg);
            fmt_pct(cp, sizeof(cp), g_cpud.core[i]);
            mw = chunk - 3 - (int)slen(cp) - 1;
            if (mw < 3) mw = 3;
            if (cx + chunk > ix + iw) mw = ix + iw - (cx + 3) - (int)slen(cp) - 1;
            if (mw < 1) mw = 1;
            {
                uint8_t mc = g_cpud.core[i] < 500 ? tc[TC_GREEN] :
                             (g_cpud.core[i] < 800 ? tc[TC_YELLOW] : tc[TC_RED]);
                draw_meter(cx + 3, cy, mw, g_cpud.core[i], mc);
            }
            draw_str(cx + 3 + mw + 1, cy, cp,
                     chunk - 3 - mw - 1, tc[TC_BRIGHT], bg);
        }
    }
    gy = iy + 1 + core_rows;
    gh = ih - 1 - core_rows;
    if (gh > 0)
        draw_graph(ix, gy, iw, gh, g_cpud.hist, g_cpud.hist_len,
                   g_cpud.hist_pos, 1000u, tc[TC_GREEN], tc[TC_YELLOW],
                   tc[TC_RED]);
}

static void draw_mem_box(void)
{
    const box_t *b = &bx_mem;
    int ix, iy, iw, ih, meter_w, info_lines, gh;
    char pct[16], s[128];
    unsigned len;
    uint8_t fg = tc[TC_FG], bg = tc[TC_PANEL];
    uint32_t mp;

    if (!b->shown) return;
    draw_box(b, "mem", 0, focus_box == 2);
    ix = b->x + 1; iy = b->y + 1; iw = b->w - 2; ih = b->h - 2;
    if (iw < 8 || ih < 1) return;
    mp = g_memd.total ? (uint32_t)((g_memd.used * 1000u) / g_memd.total) : 0;
    if (mp > 1000u) mp = 1000u;
    fmt_pct(pct, sizeof(pct), mp);
    draw_str(ix, iy, "Mem", 3, tc[TC_TITLE], bg);
    meter_w = iw - 4 - (int)slen(pct) - 1;
    if (meter_w < 4) meter_w = 4;
    {
        uint8_t mc = mp < 600 ? tc[TC_BLUE] :
                     (mp < 850 ? tc[TC_MAGENTA] : tc[TC_RED]);
        draw_meter(ix + 4, iy, meter_w, mp, mc);
        draw_str(ix + 4 + meter_w + 1, iy, pct,
                 iw - 4 - meter_w - 1, tc[TC_BRIGHT], bg);
    }
    info_lines = ih - 1;
    if (info_lines > 3) info_lines = 3;
    if (info_lines < 0) info_lines = 0;
    gh = ih - 1 - info_lines;
    if (gh < 0) gh = 0;

    if (info_lines >= 1) {
        char used[24], avail[24];
        fmt_size(used, sizeof(used), g_memd.used);
        fmt_size(avail, sizeof(avail), g_memd.available);
        len = 0; s[0] = '\0';
        sapp(s, sizeof(s), &len, "Used ");
        sapp(s, sizeof(s), &len, used);
        sapp(s, sizeof(s), &len, "  Avail ");
        sapp(s, sizeof(s), &len, avail);
        draw_str(ix, iy + 1, s, iw, fg, bg);
    }
    if (info_lines >= 2) {
        char freeb[24], cacheb[24];
        fmt_size(freeb, sizeof(freeb), g_memd.free);
        fmt_size(cacheb, sizeof(cacheb), g_memd.cached);
        len = 0; s[0] = '\0';
        sapp(s, sizeof(s), &len, "Free ");
        sapp(s, sizeof(s), &len, freeb);
        sapp(s, sizeof(s), &len, "  Cache ");
        sapp(s, sizeof(s), &len, cacheb);
        draw_str(ix, iy + 2, s, iw, tc[TC_GRAY], bg);
    }
    if (info_lines >= 3) {
        char ht[24], hu[24];
        fmt_size(ht, sizeof(ht), g_memd.heap_total);
        fmt_size(hu, sizeof(hu), g_memd.heap_used);
        len = 0; s[0] = '\0';
        sapp(s, sizeof(s), &len, "Heap ");
        sapp(s, sizeof(s), &len, hu);
        sapp_ch(s, sizeof(s), &len, '/');
        sapp(s, sizeof(s), &len, ht);
        sapp(s, sizeof(s), &len, "  Procs ");
        sapp_u64(s, sizeof(s), &len, g_memd.processes);
        sapp(s, sizeof(s), &len, " Thr ");
        sapp_u64(s, sizeof(s), &len, g_memd.threads);
        draw_str(ix, iy + 3, s, iw, tc[TC_GRAY], bg);
    }
    if (gh > 0)
        draw_graph(ix, iy + 1 + info_lines, iw, gh, g_memd.hist,
                   g_memd.hist_len, g_memd.hist_pos, 1000u, tc[TC_BLUE],
                   tc[TC_MAGENTA], tc[TC_RED]);
}

static void draw_gpu_box(void)
{
    const box_t *b = &bx_gpu;
    int ix, iy, iw, ih, meter_w, gh;
    char pct[16], s[160];
    unsigned len;
    uint8_t fg = tc[TC_FG], bg = tc[TC_PANEL];
    uint32_t lp;

    if (!b->shown) return;
    draw_box(b, "gpu", "Meteorit", 0);
    ix = b->x + 1; iy = b->y + 1; iw = b->w - 2; ih = b->h - 2;
    if (iw < 8 || ih < 1) return;
    lp = g_gpud.ok ? g_gpud.load_pm : 0u;
    if (lp > 1000u) lp = 1000u;
    fmt_pct(pct, sizeof(pct), lp);
    draw_str(ix, iy, "GPU", 3, tc[TC_TITLE], bg);
    meter_w = iw - 4 - (int)slen(pct) - 1;
    if (meter_w < 4) meter_w = 4;
    {
        uint8_t mc = lp < 600 ? tc[TC_CYAN] :
                     (lp < 850 ? tc[TC_YELLOW] : tc[TC_RED]);
        draw_meter(ix + 4, iy, meter_w, lp, mc);
        draw_str(ix + 4 + meter_w + 1, iy, pct,
                 iw - 4 - meter_w - 1, tc[TC_BRIGHT], bg);
    }
    gh = ih - 1 - 2;
    if (gh < 0) gh = 0;
    if (ih >= 2) {
        len = 0; s[0] = '\0';
        if (!g_gpud.ok) {
            sapp(s, sizeof(s), &len, "no perf data");
        } else {
            sapp(s, sizeof(s), &len, "FPS ");
            sapp_u64(s, sizeof(s), &len, g_gpud.fps_x100 / 100u);
            sapp_ch(s, sizeof(s), &len, '.');
            sapp_u64(s, sizeof(s), &len, (g_gpud.fps_x100 / 10u) % 10u);
            sapp(s, sizeof(s), &len, "  Compose ");
            sapp_u64(s, sizeof(s), &len, g_gpud.compose_us_avg / 1000u);
            sapp_ch(s, sizeof(s), &len, '.');
            sapp_u64(s, sizeof(s), &len, (g_gpud.compose_us_avg / 100u) % 10u);
            sapp(s, sizeof(s), &len, "ms");
        }
        draw_str(ix, iy + 1, s, iw, fg, bg);
    }
    if (ih >= 3) {
        len = 0; s[0] = '\0';
        if (g_gpud.ok) {
            sapp(s, sizeof(s), &len, "p95 ");
            sapp_u64(s, sizeof(s), &len, g_gpud.compose_us_p95 / 1000u);
            sapp_ch(s, sizeof(s), &len, '.');
            sapp_u64(s, sizeof(s), &len,
                     (g_gpud.compose_us_p95 / 100u) % 10u);
            sapp(s, sizeof(s), &len, "ms  Present ");
            sapp_u64(s, sizeof(s), &len, g_gpud.frame_us_last / 1000u);
            sapp_ch(s, sizeof(s), &len, '.');
            sapp_u64(s, sizeof(s), &len,
                     (g_gpud.frame_us_last / 100u) % 10u);
            sapp(s, sizeof(s), &len, "ms");
        }
        draw_str(ix, iy + 2, s, iw, tc[TC_GRAY], bg);
    }
    if (gh > 0)
        draw_graph(ix, iy + 3, iw, gh, g_gpud.hist, g_gpud.hist_len,
                   g_gpud.hist_pos, 1000u, tc[TC_CYAN], tc[TC_YELLOW],
                   tc[TC_RED]);
}

static void draw_disks_box(void)
{
    const box_t *b = &bx_disks;
    int ix, iy, iw, ih, i, row = 0, lines_per;
    uint8_t fg = tc[TC_FG], bg = tc[TC_PANEL];

    if (!b->shown) return;
    draw_box(b, "disks", 0, focus_box == 3);
    ix = b->x + 1; iy = b->y + 1; iw = b->w - 2; ih = b->h - 2;
    if (iw < 8 || ih < 1) return;
    if (g_disk_count == 0) {
        draw_str(ix, iy, "No disks", iw, tc[TC_GRAY], bg);
        return;
    }
    lines_per = (ih >= g_disk_count * 2) ? 2 : 1;
    for (i = 0; i < g_disk_count && row < ih; i++) {
        const disk_row_t *d = &g_disks[i];
        uint64_t total = d->info.used_bytes + d->info.free_bytes;
        uint32_t pct = total ? (uint32_t)((d->info.used_bytes * 1000u) / total) : 0;
        int mw, name_w = 6;
        char pct_s[16], size_s[64], s[128];
        unsigned len = 0;
        if (pct > 1000u) pct = 1000u;
        draw_str(ix, iy + row, d->info.name[0] ? d->info.name : "?",
                 name_w, tc[TC_TITLE], bg);
        mw = iw - name_w - 2 - 6 - (int)slen("00.0/00.0 " + 0);
        mw = iw / 5;
        if (mw < 4) mw = 4;
        if (mw > 8) mw = 8;
        if (name_w + 1 + mw + 1 + 5 >= iw) mw = 4;
        draw_meter(ix + name_w + 1, iy + row, mw, pct,
                   pct < 800 ? tc[TC_GREEN] : tc[TC_RED]);
        fmt_pct(pct_s, sizeof(pct_s), pct);
        draw_str(ix + name_w + 1 + mw + 1, iy + row, pct_s, 6,
                 tc[TC_BRIGHT], bg);
        {
            char us[24], ts[24];
            fmt_size(us, sizeof(us), d->info.used_bytes);
            fmt_size(ts, sizeof(ts), total);
            len = 0; size_s[0] = '\0';
            sapp(size_s, sizeof(size_s), &len, us);
            sapp_ch(size_s, sizeof(size_s), &len, '/');
            sapp(size_s, sizeof(size_s), &len, ts);
        }
        draw_str(ix + name_w + 1 + mw + 1 + 6, iy + row, size_s,
                 iw - (name_w + 1 + mw + 1 + 6), fg, bg);
        row++;
        if (lines_per == 2 && row < ih) {
            char rr[24], wr[24];
            fmt_rate(rr, sizeof(rr), d->r_rate);
            fmt_rate(wr, sizeof(wr), d->w_rate);
            len = 0; s[0] = '\0';
            sapp(s, sizeof(s), &len, "  R ");
            sapp(s, sizeof(s), &len, rr);
            sapp(s, sizeof(s), &len, "  W ");
            sapp(s, sizeof(s), &len, wr);
            if (d->info.fs_name[0]) {
                sapp(s, sizeof(s), &len, "  ");
                sapp(s, sizeof(s), &len, d->info.fs_name);
            }
            if (d->info.label[0]) {
                sapp_ch(s, sizeof(s), &len, ' ');
                sapp(s, sizeof(s), &len, d->info.label);
            }
            if (d->info.readonly) sapp(s, sizeof(s), &len, " ro");
            draw_str(ix, iy + row, s, iw, tc[TC_GRAY], bg);
            row++;
        }
    }
    if (i < g_disk_count && row < ih) {
        char more[32];
        unsigned len = 0;
        more[0] = '\0';
        sapp_ch(more, sizeof(more), &len, '+');
        sapp_u64(more, sizeof(more), &len, (uint64_t)(g_disk_count - i));
        sapp(more, sizeof(more), &len, " more");
        draw_str(ix, iy + row, more, iw, tc[TC_GRAY], bg);
    }
}

static uint32_t net_hist_max(const net_iface_t *n)
{
    uint32_t mx = 1;
    int i;
    for (i = 0; i < n->hist_len; i++) {
        if (n->rx_hist[i] > mx) mx = n->rx_hist[i];
        if (n->tx_hist[i] > mx) mx = n->tx_hist[i];
    }
    return mx;
}

static void draw_net_graph(int x, int y, int w, int h, const net_iface_t *n,
                           uint32_t max_scale)
{
    int c, r;
    if (w <= 0 || h <= 0) return;
    if (max_scale == 0) max_scale = 1;
    fill_rect(x, y, w, h, ' ', tc[TC_FG], tc[TC_PANEL]);
    for (c = 0; c < w; c++) {
        int d = w - 1 - c;
        uint32_t rx = hist_get(n->rx_hist, n->hist_len, n->hist_pos, d);
        uint32_t tx = hist_get(n->tx_hist, n->hist_len, n->hist_pos, d);
        uint32_t val = rx >= tx ? rx : tx;
        uint8_t cc = rx >= tx ? tc[TC_CYAN] : tc[TC_MAGENTA];
        uint64_t e8 = (uint64_t)val * (uint64_t)h * 8u / max_scale;
        if (e8 > (uint64_t)h * 8u) e8 = (uint64_t)h * 8u;
        for (r = 0; r < h; r++) {
            int yy = y + h - 1 - r;
            uint64_t cell8;
            if (e8 <= (uint64_t)r * 8u) continue;
            cell8 = e8 - (uint64_t)r * 8u;
            if (text_mode)
                put_cp(x + c, yy, '#', cc, tc[TC_PANEL]);
            else if (cell8 >= 8u)
                put_cp(x + c, yy, CP_FULL, cc, tc[TC_PANEL]);
            else
                put_cp(x + c, yy, (uint32_t)(0x2580u + cell8), cc, tc[TC_PANEL]);
        }
    }
}

static void draw_net_box(void)
{
    const box_t *b = &bx_net;
    int ix, iy, iw, ih, i, block_h, y;
    uint8_t fg = tc[TC_FG], bg = tc[TC_PANEL];

    if (!b->shown) return;
    draw_box(b, "net", 0, focus_box == 4);
    ix = b->x + 1; iy = b->y + 1; iw = b->w - 2; ih = b->h - 2;
    if (iw < 8 || ih < 1) return;
    if (g_net_count == 0) {
        draw_str(ix, iy, "No network interfaces", iw, tc[TC_GRAY], bg);
        return;
    }
    block_h = ih / g_net_count;
    if (block_h < 1) block_h = 1;
    y = iy;
    for (i = 0; i < g_net_count && y < iy + ih; i++) {
        const net_iface_t *n = &g_nets[i];
        int bh = block_h;
        char rr[24], tr[24], s[128];
        unsigned len = 0;
        if (iy + ih - y < bh) bh = iy + ih - y;
        if (bh < 1) break;
        fmt_rate(rr, sizeof(rr), n->rx_rate);
        fmt_rate(tr, sizeof(tr), n->tx_rate);
        s[0] = '\0';
        sapp(s, sizeof(s), &len, n->info.name[0] ? n->info.name : "?");
        sapp_ch(s, sizeof(s), &len, ' ');
        sapp(s, sizeof(s), &len, n->info.up ? "UP" : "DOWN");
        sapp(s, sizeof(s), &len, " rx ");
        sapp(s, sizeof(s), &len, rr);
        sapp(s, sizeof(s), &len, " tx ");
        sapp(s, sizeof(s), &len, tr);
        draw_str(ix, y, s, iw, fg, bg);
        y++;
        if (bh >= 2 && y < iy + ih) {
            char rxsz[24], txsz[24];
            len = 0; s[0] = '\0';
            fmt_size(rxsz, sizeof(rxsz), n->info.rx_bytes);
            fmt_size(txsz, sizeof(txsz), n->info.tx_bytes);
            sapp(s, sizeof(s), &len, "tot rx ");
            sapp(s, sizeof(s), &len, rxsz);
            sapp(s, sizeof(s), &len, " tx ");
            sapp(s, sizeof(s), &len, txsz);
            draw_str(ix, y, s, iw, tc[TC_GRAY], bg);
            y++;
        }
        if (bh >= 3 && y < iy + ih) {
            int gh = bh - (bh >= 2 ? 2 : 1);
            if (y + gh > iy + ih) gh = iy + ih - y;
            if (gh > 0) {
                draw_net_graph(ix, y, iw, gh, n, net_hist_max(n));
                y += gh;
            }
        }
    }
}

static int proc_visible_rows(int ih, int filter_line)
{
    int r = ih - 1 - filter_line;
    return r > 0 ? r : 0;
}

static void draw_proc_box(void)
{
    const box_t *b = &bx_proc;
    int ix, iy, iw, ih, filter_line, vis, i, y;
    int pid_w = 5, thr_w = 3, cpu_w = 6, mem_w = 9, state_w = 1;
    int prog_w;
    int x_pid, x_prog, x_thr, x_cpu, x_mem, x_state;
    uint8_t fg = tc[TC_FG], bg = tc[TC_PANEL];
    char title_r[64];

    if (!b->shown) return;
    {
        unsigned tl = 0;
        title_r[0] = '\0';
        sapp_u64(title_r, sizeof(title_r), &tl, (uint64_t)g_proc_count);
        sapp(title_r, sizeof(title_r), &tl, " procs");
    }
    draw_box(b, "proc", title_r, focus_box == 5);
    ix = b->x + 1; iy = b->y + 1; iw = b->w - 2; ih = b->h - 2;
    if (iw < 12 || ih < 1) return;
    prog_w = iw - (pid_w + thr_w + cpu_w + mem_w + state_w + 5);
    if (prog_w < 6) { mem_w = 7; prog_w = iw - (pid_w + thr_w + cpu_w + mem_w + state_w + 5); }
    if (prog_w < 4) prog_w = 4;
    x_pid = ix;
    x_prog = x_pid + pid_w + 1;
    x_thr = x_prog + prog_w + 1;
    x_cpu = x_thr + thr_w + 1;
    x_mem = x_cpu + cpu_w + 1;
    x_state = x_mem + mem_w + 1;

    /* шапка таблицы */
    {
        char arrow[2];
        uint32_t acp = reverse_sort ? CP_DOWN : CP_UP;
        draw_str(x_pid, iy, "PID", pid_w, tc[TC_GRAY], bg);
        draw_str(x_prog, iy, "PROGRAM", prog_w, tc[TC_GRAY], bg);
        draw_str_r(x_thr + thr_w - 1, iy, "THR", thr_w, tc[TC_GRAY], bg);
        draw_str(x_cpu, iy, "CPU%",
                 cpu_w - (sort_field == SORT_CPU ? 1 : 0), tc[TC_GRAY], bg);
        draw_str_r(x_mem + mem_w - 1, iy, "MEM",
                   mem_w - (sort_field == SORT_MEM ? 1 : 0), tc[TC_GRAY], bg);
        draw_str(x_state, iy, "S", state_w, tc[TC_GRAY], bg);
        arrow[0] = text_mode ? (reverse_sort ? 'v' : '^') : 0;
        arrow[1] = '\0';
        if (sort_field == SORT_CPU) {
            if (text_mode) draw_str(x_cpu + cpu_w - 1, iy, arrow, 1, tc[TC_ACCENT], bg);
            else put_cp(x_cpu + cpu_w - 1, iy, acp, tc[TC_ACCENT], bg);
        } else if (sort_field == SORT_MEM) {
            if (text_mode) draw_str(x_mem + mem_w - 1, iy, arrow, 1, tc[TC_ACCENT], bg);
            else put_cp(x_mem + mem_w - 1, iy, acp, tc[TC_ACCENT], bg);
        } else if (sort_field == SORT_PID) {
            if (text_mode) draw_str(x_pid + pid_w - 1, iy, arrow, 1, tc[TC_ACCENT], bg);
            else put_cp(x_pid + pid_w - 1, iy, acp, tc[TC_ACCENT], bg);
        } else if (sort_field == SORT_NAME) {
            if (text_mode) draw_str(x_prog + prog_w - 1, iy, arrow, 1, tc[TC_ACCENT], bg);
            else put_cp(x_prog + prog_w - 1, iy, acp, tc[TC_ACCENT], bg);
        } else if (sort_field == SORT_THREADS) {
            if (text_mode) draw_str(x_thr + thr_w - 1, iy, arrow, 1, tc[TC_ACCENT], bg);
            else put_cp(x_thr + thr_w - 1, iy, acp, tc[TC_ACCENT], bg);
        }
    }

    filter_line = (filtering || filter_text[0]) ? 1 : 0;
    vis = proc_visible_rows(ih, filter_line);
    if (vis < 0) vis = 0;
    if (g_proc_sel < 0) g_proc_sel = 0;
    if (g_proc_sel >= g_proc_count) g_proc_sel = g_proc_count > 0 ? g_proc_count - 1 : 0;
    if (g_proc_sel < g_proc_top) g_proc_top = g_proc_sel;
    if (g_proc_sel >= g_proc_top + vis)
        g_proc_top = g_proc_sel - vis + 1;
    if (g_proc_top < 0) g_proc_top = 0;
    if (g_proc_count <= vis) g_proc_top = 0;
    else if (g_proc_top > g_proc_count - vis) g_proc_top = g_proc_count - vis;

    for (i = 0; i < vis; i++) {
        int idx = g_proc_top + i;
        const proc_row_t *r;
        uint8_t rfg, rbg;
        char num[24], prog[80];
        unsigned pl = 0;
        int k;
        y = iy + 1 + i;
        if (idx >= g_proc_count) break;
        r = &g_proc_rows[idx];
        if (idx == g_proc_sel && focus_box == 5) {
            rfg = tc[TC_SEL_FG]; rbg = tc[TC_SEL_BG];
        } else {
            rfg = r->p.state == 3 ? tc[TC_RED] :
                  (r->p.state == 2 ? tc[TC_BRIGHT] : fg);
            rbg = bg;
        }
        if (idx == g_proc_sel)
            fill_rect(ix, y, iw, 1, ' ', rfg, rbg);
        /* PID */
        {
            unsigned nl = 0;
            num[0] = '\0';
            sapp_u64(num, sizeof(num), &nl,
                     r->p.pid > 0 ? (uint64_t)r->p.pid : (uint64_t)(-r->p.pid));
            draw_str(x_pid, y, num, pid_w, rfg, rbg);
        }
        /* PROGRAM с отступом дерева */
        prog[0] = '\0';
        for (k = 0; k < r->depth && pl + 2 < sizeof(prog); k++) {
            sapp_ch(prog, sizeof(prog), &pl, ' ');
            sapp_ch(prog, sizeof(prog), &pl, ' ');
        }
        sapp(prog, sizeof(prog), &pl, r->p.name[0] ? r->p.name : "?");
        draw_str(x_prog, y, prog, prog_w, rfg, rbg);
        /* THREADS */
        {
            unsigned nl = 0;
            num[0] = '\0';
            sapp_u64(num, sizeof(num), &nl, r->p.threads);
            draw_str_r(x_thr + thr_w - 1, y, num, thr_w, rfg, rbg);
        }
        /* CPU% */
        fmt_proccpu(num, sizeof(num), r->cpu_deci);
        draw_str_r(x_cpu + cpu_w - 1, y, num, cpu_w, rfg, rbg);
        /* MEM */
        fmt_size(num, sizeof(num), r->p.mem_bytes);
        draw_str_r(x_mem + mem_w - 1, y, num, mem_w, rfg, rbg);
        /* STATE */
        draw_str(x_state, y, proc_state_letter(r->p.state), state_w, rfg, rbg);
    }
    if (g_proc_count == 0 && vis > 0)
        draw_str(ix, iy + 1, filter_text[0] ? "No matching processes" : "No processes",
                 iw, tc[TC_GRAY], bg);
    if (filter_line && ih >= 2) {
        char fl[64];
        unsigned flen = 0;
        fl[0] = '\0';
        sapp(fl, sizeof(fl), &flen, "Filter: ");
        sapp(fl, sizeof(fl), &flen, filter_text);
        if (filtering) sapp_ch(fl, sizeof(fl), &flen, '_');
        draw_str(ix, iy + ih - 1, fl, iw,
                 filtering ? tc[TC_YELLOW] : tc[TC_GRAY], bg);
    }
}

static void msg_set(const char *text)
{
    scopy(msg_text, text, sizeof(msg_text));
    msg_until = delta_uptime_ms() + 3000u;
}

static box_t overlay_box(int w, int h, const char *title)
{
    box_t b;
    int x, y;
    if (w > cols - 2) w = cols - 2;
    if (h > rows - 3) h = rows - 3;
    if (w < 16) w = 16;
    if (h < 4) h = 4;
    x = (cols - w) / 2;
    y = (rows - h) / 2;
    if (x < 0) x = 0;
    if (y < 1) y = 1;
    b.x = x; b.y = y; b.w = w; b.h = h; b.shown = 1;
    draw_box(&b, title, 0, 1);
    return b;
}

static const char *menu_items[] = { "Options", "Help", "Presets", "Quit" };
#define MENU_ITEMS ((int)(sizeof(menu_items) / sizeof(menu_items[0])))

static const char *opt_items[] = {
    "Update interval", "Theme", "CPU box", "Memory box", "Disks box",
    "Network box", "Process box", "Tree view", "Reverse sort"
};
#define OPT_ITEMS ((int)(sizeof(opt_items) / sizeof(opt_items[0])))

static const char *opt_value(int i, char *buf, unsigned cap)
{
    unsigned len = 0;
    buf[0] = '\0';
    switch (i) {
    case 0:
        sapp_u64(buf, cap, &len, update_ms);
        sapp(buf, cap, &len, " ms");
        break;
    case 1: sapp(buf, cap, &len, g_themes[theme_idx].name); break;
    case 2: sapp(buf, cap, &len, show_cpu ? "on" : "off"); break;
    case 3: sapp(buf, cap, &len, show_mem ? "on" : "off"); break;
    case 4: sapp(buf, cap, &len, show_disks ? "on" : "off"); break;
    case 5: sapp(buf, cap, &len, show_net ? "on" : "off"); break;
    case 6: sapp(buf, cap, &len, show_proc ? "on" : "off"); break;
    case 7: sapp(buf, cap, &len, tree_mode ? "on" : "off"); break;
    case 8: sapp(buf, cap, &len, reverse_sort ? "on" : "off"); break;
    default: break;
    }
    return buf;
}

static const char *preset_desc[5] = {
    "Default: CPU, Mem, Disks, Net, Proc",
    "CPU + Processes",
    "CPU + Mem + Processes",
    "System: CPU, Mem, Disks, Net",
    "Processes only"
};

static const char *help_lines[] = {
    "btop++ for DeltaOS - key bindings",
    "",
    "q            Quit",
    "Esc, m       Main menu",
    "h, ?, F1     This help",
    "o, F2        Options",
    "1..5         Toggle boxes (CPU, Mem, Disks, Net, Proc)",
    "p / P        Next / previous preset",
    "Tab          Focus next box",
    "Up / Down    Select process",
    "PgUp / PgDn  Scroll process list",
    "Home / End   First / last process",
    "Left / Right Change process sorting field",
    "s            Cycle sorting field",
    "r            Reverse sorting",
    "f / /        Filter processes",
    "e            Toggle process tree",
    "c            Toggle per-core CPU meters",
    "k            Kill selected process (SIGTERM)",
    "K            Kill selected process (SIGKILL)",
    "Enter        Process details",
    "+ / -        Faster / slower update interval",
    "Space        Pause / resume sampling",
    "Ctrl+R       Force immediate refresh",
    "Mouse click  Select process / focus box",
    "",
    "Boxes: CPU, Memory, Disks, Network, Processes.",
    "Press any key to close help."
};
#define HELP_LINES ((int)(sizeof(help_lines) / sizeof(help_lines[0])))

static void draw_selected_line(const box_t *ob, int x, int y, int w,
                               const char *left, const char *right, int sel)
{
    uint8_t fg = tc[TC_FG], bg = tc[TC_PANEL];
    if (sel) {
        fill_rect(x, y, w, 1, ' ', tc[TC_SEL_FG], tc[TC_SEL_BG]);
        fg = tc[TC_SEL_FG];
        bg = tc[TC_SEL_BG];
        draw_str(x, y, "> ", 2, tc[TC_ACCENT], bg);
    } else {
        draw_str(x, y, "  ", 2, tc[TC_GRAY], bg);
    }
    draw_str(x + 2, y, left, w - 2 - (right ? (int)slen(right) + 1 : 0),
             fg, bg);
    if (right)
        draw_str_r(x + w - 1, y, right, w / 2, fg, bg);
    (void)ob;
}

static void draw_menu_overlay(void)
{
    box_t ob;
    int i, x, y, w;
    w = 44;
    ob = overlay_box(w, MENU_ITEMS + 4, "menu");
    x = ob.x + 2; y = ob.y + 2;
    for (i = 0; i < MENU_ITEMS; i++) {
        int sel = (i == menu_sel);
        draw_selected_line(&ob, x, y + i, ob.w - 4, menu_items[i], 0, sel);
    }
    draw_str(x, ob.y + ob.h - 2, "Up/Down, Enter, Esc", ob.w - 4,
             tc[TC_GRAY], tc[TC_PANEL]);
}

static void draw_options_overlay(void)
{
    box_t ob;
    int i, x, y;
    char val[32];
    ob = overlay_box(58, OPT_ITEMS + 4, "options");
    x = ob.x + 2; y = ob.y + 2;
    for (i = 0; i < OPT_ITEMS; i++) {
        int sel = (i == opt_sel);
        draw_selected_line(&ob, x, y + i, ob.w - 4, opt_items[i],
                           opt_value(i, val, sizeof(val)), sel);
    }
    draw_str(x, ob.y + ob.h - 2, "Left/Right/Enter change, Esc close",
             ob.w - 4, tc[TC_GRAY], tc[TC_PANEL]);
}

static void draw_presets_overlay(void)
{
    box_t ob;
    int i, x, y;
    char lbl[96];
    unsigned len;
    ob = overlay_box(64, 5 + 4, "presets");
    x = ob.x + 2; y = ob.y + 2;
    for (i = 0; i < 5; i++) {
        len = 0; lbl[0] = '\0';
        sapp(lbl, sizeof(lbl), &len, "Preset ");
        sapp_u64(lbl, sizeof(lbl), &len, (uint64_t)i);
        sapp(lbl, sizeof(lbl), &len, ": ");
        sapp(lbl, sizeof(lbl), &len, preset_desc[i]);
        draw_selected_line(&ob, x, y + i, ob.w - 4, lbl, 0, i == preset_sel);
    }
    draw_str(x, ob.y + ob.h - 2, "Up/Down, Enter apply, Esc close",
             ob.w - 4, tc[TC_GRAY], tc[TC_PANEL]);
}

static void draw_help_overlay(void)
{
    int w = 78, h = HELP_LINES + 4;
    box_t ob;
    int i, maxlines, y;
    if (h > rows - 2) h = rows - 2;
    ob = overlay_box(w, h, "help");
    maxlines = ob.h - 4;
    y = ob.y + 2;
    for (i = 0; i < HELP_LINES && i < maxlines; i++)
        draw_str(ob.x + 2, y + i, help_lines[i], ob.w - 4,
                 i == 0 ? tc[TC_TITLE] : tc[TC_FG], tc[TC_PANEL]);
}

static void draw_detail_overlay(void)
{
    box_t ob;
    int x, y, i;
    char s[160];
    unsigned len;
    const proc_row_t *r = &detail_row;
    ob = overlay_box(58, 18, "process details");
    x = ob.x + 2; y = ob.y + 2;
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "PID:      "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.pid);
    draw_str(x, y, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Program:  "); sapp(s, sizeof(s), &len, r->p.name);
    draw_str(x, y + 1, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "PPID:     "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.ppid);
    draw_str(x, y + 2, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "PGID:     "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.pgid);
    draw_str(x, y + 3, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "State:    ");
    sapp(s, sizeof(s), &len, r->p.state == 1 ? "ready" :
         r->p.state == 2 ? "running" : r->p.state == 3 ? "zombie" : "?");
    draw_str(x, y + 4, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Priority: "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.priority);
    draw_str(x, y + 5, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Ring:     "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.ring);
    sapp(s, sizeof(s), &len, r->p.is_user ? " (user)" : " (kernel)");
    draw_str(x, y + 6, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Threads:  "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.threads);
    draw_str(x, y + 7, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "CPU:      "); fmt_proccpu(s + len, sizeof(s) - len, r->cpu_deci);
    draw_str(x, y + 8, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Memory:   "); fmt_size(s + len, sizeof(s) - len, r->p.mem_bytes);
    draw_str(x, y + 9, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Ticks:    "); sapp_u64(s, sizeof(s), &len, r->p.cpu_ticks);
    draw_str(x, y + 10, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Task id:  "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.task_id);
    draw_str(x, y + 11, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    len = 0; s[0] = '\0';
    sapp(s, sizeof(s), &len, "Driver:   "); sapp_u64(s, sizeof(s), &len, (uint64_t)r->p.driver_id);
    draw_str(x, y + 12, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    (void)i;
    draw_str(x, y + 14, "Esc/Enter close", ob.w - 4, tc[TC_GRAY], tc[TC_PANEL]);
}

static void draw_kill_overlay(void)
{
    box_t ob;
    char s[160];
    unsigned len = 0;
    const char *nm = "?";
    int i;
    for (i = 0; i < g_proc_count; i++)
        if (g_proc_rows[i].p.pid == pending_kill_pid) { nm = g_proc_rows[i].p.name; break; }
    ob = overlay_box(56, 6, "kill process");
    s[0] = '\0';
    sapp(s, sizeof(s), &len, "Send ");
    sapp(s, sizeof(s), &len, pending_kill_sig == 9 ? "SIGKILL" : "SIGTERM");
    sapp(s, sizeof(s), &len, " to PID ");
    sapp_u64(s, sizeof(s), &len, (uint64_t)pending_kill_pid);
    sapp(s, sizeof(s), &len, " (");
    sapp(s, sizeof(s), &len, nm);
    sapp(s, sizeof(s), &len, ")?");
    draw_str(ob.x + 2, ob.y + 2, s, ob.w - 4, tc[TC_FG], tc[TC_PANEL]);
    draw_str(ob.x + 2, ob.y + 3, "y = confirm, n / Esc = cancel",
             ob.w - 4, tc[TC_GRAY], tc[TC_PANEL]);
}

static void draw_all(void)
{
    clear_cells();
    layout_boxes();
    draw_header();
    draw_cpu_box();
    draw_mem_box();
    draw_gpu_box();
    draw_disks_box();
    draw_net_box();
    draw_proc_box();
    switch (mode) {
    case MODE_MENU: draw_menu_overlay(); break;
    case MODE_HELP: draw_help_overlay(); break;
    case MODE_OPTIONS: draw_options_overlay(); break;
    case MODE_PRESETS: draw_presets_overlay(); break;
    case MODE_DETAIL: draw_detail_overlay(); break;
    case MODE_KILL: draw_kill_overlay(); break;
    default: break;
    }
    flush_screen();
}

/* --- действия и обработка ввода ----------------------------------------- */

static unsigned last_mouse_buttons;
static int force_sample;

static void apply_preset(int p)
{
    if (p < 0) p = 4;
    if (p > 4) p = 0;
    preset_cur = p;
    switch (p) {
    case 0: show_cpu = show_mem = show_disks = show_net = show_proc = 1; break;
    case 1: show_cpu = 1; show_proc = 1; show_mem = show_disks = show_net = 0; break;
    case 2: show_cpu = 1; show_mem = 1; show_proc = 1; show_disks = show_net = 0; break;
    case 3: show_cpu = 1; show_mem = 1; show_disks = 1; show_net = 1; show_proc = 0; break;
    case 4: show_proc = 1; show_cpu = show_mem = show_disks = show_net = 0; break;
    default: break;
    }
}

static void log_sort(void)
{
    char val[48];
    unsigned len = 0;
    val[0] = '\0';
    sapp(val, sizeof(val), &len, sort_name());
    sapp(val, sizeof(val), &len, reverse_sort ? " desc" : " asc");
    serial_kv("BTOP SORT ", val);
}

static void cycle_sort(int dir)
{
    sort_field += dir;
    if (sort_field < SORT_CPU) sort_field = SORT_THREADS;
    if (sort_field > SORT_THREADS) sort_field = SORT_CPU;
    reverse_sort = (sort_field == SORT_CPU || sort_field == SORT_MEM ||
                    sort_field == SORT_THREADS) ? 1 : 0;
    rebuild_proc_rows();
    log_sort();
}

static void set_interval(int idx)
{
    while (idx < 0) idx += INTERVAL_COUNT;
    while (idx >= INTERVAL_COUNT) idx -= INTERVAL_COUNT;
    interval_idx = idx;
    update_ms = g_intervals[idx];
    serial_kv_u64("BTOP INTERVAL ", update_ms);
}

static void toggle_box(int which)
{
    const char *name = "CPU";
    int on = 0;
    preset_cur = -1;
    switch (which) {
    case 1: show_cpu = !show_cpu; name = "CPU"; on = show_cpu; break;
    case 2: show_mem = !show_mem; name = "MEM"; on = show_mem; break;
    case 3: show_disks = !show_disks; name = "DISKS"; on = show_disks; break;
    case 4: show_net = !show_net; name = "NET"; on = show_net; break;
    case 5: show_proc = !show_proc; name = "PROC"; on = show_proc; break;
    default: return;
    }
    {
        char val[48];
        unsigned len = 0;
        val[0] = '\0';
        sapp(val, sizeof(val), &len, name);
        sapp(val, sizeof(val), &len, on ? " ON" : " OFF");
        serial_kv("BTOP BOX ", val);
    }
}

static void focus_boxes(void)
{
    int order[5] = { 1, 2, 3, 4, 5 };
    int n = 0, i, cur = -1;
    if (show_cpu) order[n++] = 1;
    if (show_mem) order[n++] = 2;
    if (show_disks) order[n++] = 3;
    if (show_net) order[n++] = 4;
    if (show_proc) order[n++] = 5;
    if (n == 0) return;
    for (i = 0; i < n; i++)
        if (order[i] == focus_box) cur = i;
    if (cur < 0) cur = 0;
    else cur = (cur + 1) % n;
    focus_box = order[cur];
}

static void apply_option(int i, int dir)
{
    char val[64];
    unsigned len = 0;
    switch (i) {
    case 0:
        set_interval(interval_idx + (dir < 0 ? -1 : 1));
        break;
    case 1: {
        int n = theme_idx + (dir < 0 ? -1 : 1);
        if (n < 0) n = THEME_COUNT - 1;
        if (n >= THEME_COUNT) n = 0;
        set_theme(n);
        invalidate_shown();
        serial_kv("BTOP THEME ", g_themes[n].name);
        break;
    }
    case 2: show_cpu = !show_cpu; preset_cur = -1; break;
    case 3: show_mem = !show_mem; preset_cur = -1; break;
    case 4: show_disks = !show_disks; preset_cur = -1; break;
    case 5: show_net = !show_net; preset_cur = -1; break;
    case 6: show_proc = !show_proc; preset_cur = -1; break;
    case 7:
        tree_mode = !tree_mode;
        rebuild_proc_rows();
        serial_kv("BTOP TREE ", tree_mode ? "ON" : "OFF");
        break;
    case 8:
        reverse_sort = !reverse_sort;
        rebuild_proc_rows();
        log_sort();
        break;
    default: break;
    }
    if (i >= 2 && i <= 6) {
        int on = i == 2 ? show_cpu : i == 3 ? show_mem : i == 4 ? show_disks :
                 i == 5 ? show_net : show_proc;
        const char *nm = i == 2 ? "CPU" : i == 3 ? "MEM" : i == 4 ? "DISKS" :
                         i == 5 ? "NET" : "PROC";
        len = 0; val[0] = '\0';
        sapp(val, sizeof(val), &len, nm);
        sapp(val, sizeof(val), &len, on ? " ON" : " OFF");
        serial_kv("BTOP BOX ", val);
    }
}

static void start_filter(void)
{
    scopy(filter_old, filter_text, sizeof(filter_old));
    filtering = 1;
    mode = MODE_FILTER;
}

static void finish_filter(int apply)
{
    if (!apply)
        scopy(filter_text, filter_old, sizeof(filter_text));
    filtering = 0;
    mode = MODE_MAIN;
    rebuild_proc_rows();
    serial_kv("BTOP FILTER ", filter_text[0] ? filter_text : "(none)");
}

static void start_kill(int sig)
{
    int pid;
    if (g_proc_count <= 0 || g_proc_sel < 0 || g_proc_sel >= g_proc_count)
        return;
    pid = g_proc_rows[g_proc_sel].p.pid;
    pending_kill_pid = pid;
    pending_kill_sig = sig;
    mode = MODE_KILL;
    serial_kv_u64("BTOP KILL PROMPT ", (uint64_t)pid);
}

static int can_nav_proc(void)
{
    return show_proc && g_proc_count > 0;
}

static void nav_proc(int key)
{
    int vis;
    if (!can_nav_proc()) return;
    vis = bx_proc.shown ? proc_visible_rows(bx_proc.h - 2,
            (filter_text[0] || filtering) ? 1 : 0) : 10;
    if (vis < 1) vis = 1;
    if (key == KEY_UP) {
        if (g_proc_sel > 0) g_proc_sel--;
    } else if (key == KEY_DOWN) {
        if (g_proc_sel + 1 < g_proc_count) g_proc_sel++;
    } else if (key == KEY_PGUP) {
        g_proc_sel -= vis;
        if (g_proc_sel < 0) g_proc_sel = 0;
    } else if (key == KEY_PGDN) {
        g_proc_sel += vis;
        if (g_proc_sel >= g_proc_count) g_proc_sel = g_proc_count - 1;
    } else if (key == KEY_HOME) {
        g_proc_sel = 0;
    } else if (key == KEY_END) {
        g_proc_sel = g_proc_count - 1;
    }
}

static void handle_main_key(int key, unsigned mods)
{
    if ((mods & MOD_CTRL) && (key == 'r' || key == 'R' || key == 0x12)) {
        force_sample = 1;
        return;
    }
    if (key == 'q' || key == 3) {
        running = 0;
        return;
    }
    if (key == 27 || key == 'm') {
        mode = MODE_MENU;
        menu_sel = 0;
        serial_line("BTOP MENU\n");
        return;
    }
    if (key == KEY_F1 || key == '?' || key == 'h') {
        mode = MODE_HELP;
        serial_line("BTOP HELP\n");
        return;
    }
    if (key == KEY_F2 || key == 'o') {
        mode = MODE_OPTIONS;
        opt_sel = 0;
        serial_line("BTOP OPTIONS\n");
        return;
    }
    if (key >= '1' && key <= '5') {
        toggle_box(key - '0');
        return;
    }
    if (key == 'p' || key == 'P') {
        int p = preset_cur;
        if (p < 0) p = (key == 'p') ? 0 : 4;
        else p += (key == 'p') ? 1 : -1;
        if (p > 4) p = 0;
        if (p < 0) p = 4;
        apply_preset(p);
        serial_kv_u64("BTOP PRESET ", (uint64_t)p);
        return;
    }
    if (key == '\t') {
        focus_boxes();
        return;
    }
    if (key == ' ') {
        paused = !paused;
        serial_kv("BTOP PAUSE ", paused ? "ON" : "OFF");
        if (!paused) force_sample = 1;
        return;
    }
    if (key == '+' || key == '=') { set_interval(interval_idx - 1); return; }
    if (key == '-' || key == '_') { set_interval(interval_idx + 1); return; }
    if (key == KEY_LEFT && show_proc) { cycle_sort(-1); return; }
    if (key == KEY_RIGHT && show_proc) { cycle_sort(1); return; }
    if (key == 's' && show_proc) { cycle_sort(1); return; }
    if (key == 'r' && show_proc) {
        reverse_sort = !reverse_sort;
        rebuild_proc_rows();
        log_sort();
        return;
    }
    if (key == 'e' && show_proc) {
        tree_mode = !tree_mode;
        rebuild_proc_rows();
        serial_kv("BTOP TREE ", tree_mode ? "ON" : "OFF");
        return;
    }
    if (key == 'c') {
        show_cores = !show_cores;
        serial_kv("BTOP CORES ", show_cores ? "ON" : "OFF");
        return;
    }
    if ((key == 'f' || key == '/') && show_proc) {
        start_filter();
        rebuild_proc_rows();
        return;
    }
    if (key == 'k' && show_proc) { start_kill(15); return; }
    if (key == 'K' && show_proc) { start_kill(9); return; }
    if ((key == '\n' || key == '\r') && show_proc) {
        if (g_proc_count > 0 && g_proc_sel >= 0 && g_proc_sel < g_proc_count) {
            detail_row = g_proc_rows[g_proc_sel];
            detail_ok = 1;
            mode = MODE_DETAIL;
            serial_kv_u64("BTOP DETAIL ", (uint64_t)detail_row.p.pid);
        }
        return;
    }
    if (key == KEY_UP || key == KEY_DOWN || key == KEY_PGUP ||
        key == KEY_PGDN || key == KEY_HOME || key == KEY_END)
        nav_proc(key);
}

static void handle_key(int key, unsigned mods)
{
    if (key == 0) return;
    if (msg_text[0] && (int32_t)(msg_until - delta_uptime_ms()) <= 0)
        msg_text[0] = '\0';
    switch (mode) {
    case MODE_FILTER: {
        unsigned len = slen(filter_text);
        if (key == '\n' || key == '\r') {
            finish_filter(1);
        } else if (key == 27) {
            finish_filter(0);
        } else if (key == 8 || key == 127) {
            if (len > 0) { filter_text[len - 1] = '\0'; rebuild_proc_rows(); }
        } else if (key == KEY_DEL) {
            filter_text[0] = '\0';
            rebuild_proc_rows();
        } else if (key >= 32 && key < 127 && len + 1 < sizeof(filter_text)) {
            filter_text[len] = (char)key;
            filter_text[len + 1] = '\0';
            rebuild_proc_rows();
        }
        break;
    }
    case MODE_KILL:
        if (key == 'y' || key == 'Y') {
            int rc;
            if (pending_kill_pid <= 1 ||
                pending_kill_pid == delta_getpid()) {
                serial_line("BTOP KILL DENIED\n");
                msg_set("Cannot kill this process");
                mode = MODE_MAIN;
                break;
            }
            rc = delta_kill(pending_kill_pid, pending_kill_sig);
            if (rc == 0) {
                char val[48];
                unsigned len = 0;
                val[0] = '\0';
                sapp_u64(val, sizeof(val), &len, (uint64_t)pending_kill_pid);
                sapp_ch(val, sizeof(val), &len, ' ');
                sapp_u64(val, sizeof(val), &len, (uint64_t)pending_kill_sig);
                serial_kv("BTOP KILL ", val);
            } else {
                serial_line("BTOP KILL FAILED\n");
                msg_set("Kill failed");
            }
            mode = MODE_MAIN;
            force_sample = 1;
        } else if (key == 'n' || key == 'N' || key == 27) {
            mode = MODE_MAIN;
        }
        break;
    case MODE_DETAIL:
        if (key == 27 || key == '\n' || key == '\r' || key == 'q' ||
            key == 'm' || key == 0x1B)
            mode = MODE_MAIN;
        break;
    case MODE_HELP:
        mode = MODE_MAIN;
        break;
    case MODE_MENU:
        if (key == 27 || key == 'm') {
            mode = MODE_MAIN;
        } else if (key == KEY_UP) {
            menu_sel = (menu_sel + MENU_ITEMS - 1) % MENU_ITEMS;
        } else if (key == KEY_DOWN) {
            menu_sel = (menu_sel + 1) % MENU_ITEMS;
        } else if (key == '\n' || key == '\r') {
            if (menu_sel == 0) {
                mode = MODE_OPTIONS;
                opt_sel = 0;
                serial_line("BTOP OPTIONS\n");
            } else if (menu_sel == 1) {
                mode = MODE_HELP;
                serial_line("BTOP HELP\n");
            } else if (menu_sel == 2) {
                mode = MODE_PRESETS;
                preset_sel = preset_cur >= 0 ? preset_cur : 0;
                serial_line("BTOP PRESETS\n");
            } else {
                running = 0;
            }
        }
        break;
    case MODE_OPTIONS:
        if (key == 27) {
            mode = MODE_MAIN;
        } else if (key == KEY_UP) {
            opt_sel = (opt_sel + OPT_ITEMS - 1) % OPT_ITEMS;
        } else if (key == KEY_DOWN) {
            opt_sel = (opt_sel + 1) % OPT_ITEMS;
        } else if (key == KEY_LEFT) {
            apply_option(opt_sel, -1);
        } else if (key == KEY_RIGHT || key == '\n' || key == '\r') {
            apply_option(opt_sel, 1);
        }
        break;
    case MODE_PRESETS:
        if (key == 27) {
            mode = MODE_MAIN;
        } else if (key == KEY_UP) {
            preset_sel = (preset_sel + 4) % 5;
        } else if (key == KEY_DOWN) {
            preset_sel = (preset_sel + 1) % 5;
        } else if (key == '\n' || key == '\r') {
            apply_preset(preset_sel);
            serial_kv_u64("BTOP PRESET ", (uint64_t)preset_sel);
            mode = MODE_MAIN;
        }
        break;
    case MODE_MAIN:
    default:
        handle_main_key(key, mods);
        break;
    }
}

static void handle_mouse(void)
{
    struct sys_mouse_info mi;
    unsigned buttons;
    unsigned left;
    int pressed, mx, my, px = 0, py = 0;
    if (meteorit_tui_active()) {
        if (!meteorit_tui_mouse_state(&px, &py, &buttons)) return;
        left = buttons & 1u;
        pressed = (left != 0) && ((last_mouse_buttons & 1u) == 0);
        last_mouse_buttons = buttons;
        if (!pressed || mode != MODE_MAIN) return;
        mx = px / meteorit_tui_cell_width();
        my = py / meteorit_tui_cell_height();
    } else {
        if (!delta_mouse_state(&mi)) return;
        left = mi.buttons & 1u;
        pressed = (left != 0) && ((last_mouse_buttons & 1u) == 0);
        last_mouse_buttons = mi.buttons;
        if (!pressed || mode != MODE_MAIN) return;
        mx = mi.x / 12;
        my = mi.y / 24;
    }
    if (bx_proc.shown && mx >= bx_proc.x && mx < bx_proc.x + bx_proc.w &&
        my >= bx_proc.y && my < bx_proc.y + bx_proc.h) {
        int fl = (filtering || filter_text[0]) ? 1 : 0;
        int vis = proc_visible_rows(bx_proc.h - 2, fl);
        int row = my - (bx_proc.y + 2);
        focus_box = 5;
        if (row >= 0 && row < vis) {
            int idx = g_proc_top + row;
            if (idx >= 0 && idx < g_proc_count) {
                g_proc_sel = idx;
                serial_kv_u64("BTOP SELECT ", (uint64_t)g_proc_rows[idx].p.pid);
            }
        }
    } else if (bx_cpu.shown && mx >= bx_cpu.x && mx < bx_cpu.x + bx_cpu.w &&
               my >= bx_cpu.y && my < bx_cpu.y + bx_cpu.h) {
        focus_box = 1;
    } else if (bx_mem.shown && mx >= bx_mem.x && mx < bx_mem.x + bx_mem.w &&
               my >= bx_mem.y && my < bx_mem.y + bx_mem.h) {
        focus_box = 2;
    } else if (bx_disks.shown && mx >= bx_disks.x && mx < bx_disks.x + bx_disks.w &&
               my >= bx_disks.y && my < bx_disks.y + bx_disks.h) {
        focus_box = 3;
    } else if (bx_net.shown && mx >= bx_net.x && mx < bx_net.x + bx_net.w &&
               my >= bx_net.y && my < bx_net.y + bx_net.h) {
        focus_box = 4;
    }
}

int delta_main(unsigned drive)
{
    uint32_t last_tick;
    char ready[64];
    unsigned len = 0;
    int tui;
    (void)drive;

    (void)meteorit_tui_init_terminal("DeltaOS Terminal - btop", 960u, 624u);
    tui = meteorit_tui_active();
    g_sys_ok = delta_sysinfo(&g_sys);
    update_geometry();
    set_theme(0);
    update_ms = g_intervals[interval_idx];
    if (tui) {
        meteorit_tui_clear();
    } else {
        delta_screen_save();
        vga_cursor_set_visibility(0);
    }
    last_mouse_buttons = 0;
    sample_all();
    draw_all();

    ready[0] = '\0';
    sapp(ready, sizeof(ready), &len, "BTOP READY ");
    sapp_u64(ready, sizeof(ready), &len, (uint64_t)cols);
    sapp_ch(ready, sizeof(ready), &len, 'x');
    sapp_u64(ready, sizeof(ready), &len, (uint64_t)rows);
    sapp_ch(ready, sizeof(ready), &len, '\n');
    delta_serial_print(ready);

    last_tick = delta_uptime_ms();
    while (running) {
        int key;
        unsigned mods = 0;
        if (tui && meteorit_tui_close_requested())
            break;
        update_geometry();
        if (tui)
            key = meteorit_tui_poll_key();
        else
            key = keyboard_poll_key();
        if (key) {
            mods = tui ? meteorit_tui_mods() : keyboard_mods();
            handle_key(key, mods);
            need_redraw = 1;
        }
        handle_mouse();
        if (force_sample) {
            sample_all();
            last_tick = delta_uptime_ms();
            force_sample = 0;
            need_redraw = 1;
        }
        {
            uint32_t now = delta_uptime_ms();
            if (!paused && (uint32_t)(now - last_tick) >= update_ms) {
                sample_all();
                last_tick = now;
                need_redraw = 1;
            }
        }
        if (need_redraw) {
            draw_all();
            need_redraw = 0;
        }
        if (!key) {
            delta_sleep_idle(tui ? 5 : 5);
        }
    }
    serial_line("BTOP QUIT\n");
    if (tui)
        meteorit_tui_shutdown();
    else {
        vga_cursor_set_visibility(1);
        delta_screen_restore();
    }
    return 0;
}
