/* programs/cmd/main.c — DeltaTerminal (терминал DeltaOS).
 *
 * DeltaTerminal запускается deltaInit как session-сервис, владеет консольным UI:
 * баннер (SYS_SHELL_INIT), prompt с путём, построчный редактор, историю,
 * прокрутку и мышиное колесо. deltaos_comand_line_interpretator.elf получает готовые строки через
 * DeltaIPC и выполняет их как обработчик команд.
 * Если запущен meteoritd (WM), DeltaTerminal открывает центрированное окно командной
 * строки с заголовком/кнопками управления; иначе остаётся текстовый fallback.
 */
#include "libdelta.h"
#include "dtty_proto.h"
#include "meteorit_tui.h"

#ifndef DTTY_TAG
#define DTTY_TAG "[cmd]"
#endif

#define DTTY_HISTORY_MAX 10
/* Период фонового обновления экрана при активном shell/TUI-приложении. */
#define DTTY_FRAME_MS 16u

static char cmd_line[DTTY_CMD_MAX];
static int cmd_len;
static int cmd_pos;
static int cmd_overflow;

static char cmd_history[DTTY_HISTORY_MAX][DTTY_CMD_MAX];
static int cmd_history_count;
static int cmd_history_pos = -1;
static char cmd_draft[DTTY_CMD_MAX];

static int cmd_origin_x;
static int cmd_origin_y;
static int cmd_drawn;
static int shell_pid;
static int shell_busy;
static int g_app_pid;
static char g_app_name[32];
static int g_vt_id;
static int g_vt_cols;
static int g_vt_rows;

static void say_serial(const char *s)
{
    delta_serial_print(s);
}

static unsigned dtty_strlen(const char *s)
{
    unsigned n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static void dtty_strncpy(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0;
    if (!dst || cap == 0)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static void dtty_vga_char(char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    delta_vga_print(buf);
}

static void dtty_serial_char(char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    delta_serial_print(buf);
}

static void dtty_out(const char *s)
{
    delta_vga_print(s);
    delta_serial_print(s);
}

static void dtty_prompt(void)
{
    char locator[160];
    char prompt[200];
    int cols = (int)vga_screen_cols();
    int max_dir, len;
    const char *src;
    const char *suffix = "] deltaos> ";
    unsigned n = 0, i;

    if (cols <= 0)
        cols = 80;
    max_dir = cols - 20;
    if (max_dir < 8)
        max_dir = 8;
    if (max_dir > 72)
        max_dir = 72;
    len = delta_get_cwd_locator(locator, sizeof(locator));
    if (len < 0 || locator[0] == '\0') {
        locator[0] = '/';
        locator[1] = '\0';
        len = 1;
    }
    prompt[n++] = '[';
    if (len > max_dir) {
        int keep = max_dir - 3;
        if (keep < 1)
            keep = 1;
        prompt[n++] = '.';
        prompt[n++] = '.';
        prompt[n++] = '.';
        src = locator + (len - keep);
    } else {
        src = locator;
    }
    while (*src && n + 16 < sizeof(prompt))
        prompt[n++] = *src++;
    for (i = 0; suffix[i] && n + 1 < sizeof(prompt); ++i)
        prompt[n++] = suffix[i];
    prompt[n] = '\0';
    delta_vga_print(prompt);
    delta_serial_print(prompt);
    delta_get_cursor(&cmd_origin_x, &cmd_origin_y);
    cmd_drawn = 0;
}

static void dtty_line_draw(void)
{
    int cols = (int)vga_screen_cols();
    int rows = (int)vga_screen_rows();
    int i, x, y;
    int drawn_chars;
    int scroll = 0;

    if (cols <= 0)
        cols = 80;
    if (rows <= 0)
        rows = 25;

    drawn_chars = cmd_len > cmd_drawn ? cmd_len : cmd_drawn;
    if (drawn_chars > 0) {
        int last_row = cmd_origin_y + (cmd_origin_x + drawn_chars - 1) / cols;
        if (last_row >= rows)
            scroll = last_row - (rows - 1);
    }

    delta_set_cursor(cmd_origin_x, cmd_origin_y);
    for (i = 0; i < cmd_len; i++)
        dtty_vga_char(cmd_line[i]);
    for (i = cmd_len; i < cmd_drawn; i++)
        dtty_vga_char(' ');
    cmd_drawn = cmd_len;

    if (scroll > 0) {
        cmd_origin_y -= scroll;
        if (cmd_origin_y < 0)
            cmd_origin_y = 0;
    }

    x = cmd_origin_x + cmd_pos;
    y = cmd_origin_y + x / cols;
    x %= cols;
    if (y >= rows)
        y = rows - 1;
    delta_set_cursor(x, y);
}

static void dtty_history_add(const char *line)
{
    int i;
    if (!line || !line[0])
        return;
    if (cmd_history_count < DTTY_HISTORY_MAX) {
        dtty_strncpy(cmd_history[cmd_history_count], line, DTTY_CMD_MAX);
        cmd_history_count++;
    } else {
        for (i = 1; i < DTTY_HISTORY_MAX; i++)
            dtty_strncpy(cmd_history[i - 1], cmd_history[i], DTTY_CMD_MAX);
        dtty_strncpy(cmd_history[DTTY_HISTORY_MAX - 1], line, DTTY_CMD_MAX);
    }
}

static void dtty_history_load(int index)
{
    const char *src = (index < 0) ? cmd_draft : cmd_history[index];
    dtty_strncpy(cmd_line, src, DTTY_CMD_MAX);
    cmd_len = (int)dtty_strlen(cmd_line);
    cmd_pos = cmd_len;
    dtty_line_draw();
}

static void dtty_history_up(void)
{
    if (cmd_history_count == 0)
        return;
    if (cmd_history_pos < 0) {
        dtty_strncpy(cmd_draft, cmd_line, DTTY_CMD_MAX);
        cmd_history_pos = cmd_history_count - 1;
    } else if (cmd_history_pos > 0) {
        cmd_history_pos--;
    } else {
        return;
    }
    dtty_history_load(cmd_history_pos);
}

static void dtty_history_down(void)
{
    if (cmd_history_pos < 0)
        return;
    if (cmd_history_pos + 1 < cmd_history_count) {
        cmd_history_pos++;
        dtty_history_load(cmd_history_pos);
    } else {
        cmd_history_pos = -1;
        dtty_history_load(-1);
    }
}

static void dtty_cursor_left(void)
{
    if (cmd_pos > 0) {
        cmd_pos--;
        dtty_line_draw();
    }
}

static void dtty_cursor_right(void)
{
    if (cmd_pos < cmd_len) {
        cmd_pos++;
        dtty_line_draw();
    }
}

static void dtty_backspace(void)
{
    int i;
    if (cmd_pos <= 0)
        return;
    for (i = cmd_pos - 1; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_pos--;
    cmd_line[cmd_len] = '\0';
    dtty_line_draw();
}

static void dtty_delete_char(void)
{
    int i;
    if (cmd_pos >= cmd_len)
        return;
    for (i = cmd_pos; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_line[cmd_len] = '\0';
    dtty_line_draw();
}

static void dtty_insert_char(char c)
{
    int i;
    if (cmd_len >= (int)DTTY_CMD_MAX - 1) {
        cmd_overflow = 1;
        return;
    }
    for (i = cmd_len; i >= cmd_pos; i--)
        cmd_line[i + 1] = cmd_line[i];
    cmd_line[cmd_pos] = c;
    cmd_len++;
    cmd_pos++;
    dtty_line_draw();
    dtty_serial_char(c);
}

/* Интерактивные запуски ELF (track=0), вложенные терминалы и оболочка —
 * дочерние процессы DeltaTerminal; пожинаем их, чтобы не копились зомби. */
static void dtty_reap_children(void)
{
    int status = 0;
    int guard = 0;
    while (guard++ < 16) {
        int pid = delta_try_wait(0, &status);
        if (pid <= 0)
            break;
    }
}

static int dtty_spawn_shell(void)
{
    shell_pid = 0;
    delta_set_prog_args("");
    shell_pid = delta_spawn("/system/bin/deltaos_comand_line_interpretator.elf", 0);
    if (shell_pid <= 0) {
        shell_pid = 0;
        say_serial(DTTY_TAG " deltaos_comand_line_interpretator.elf failed to start\n");
        return -1;
    }
    say_serial(DTTY_TAG " deltaos_comand_line_interpretator.elf started pid=");
    {
        char num[16];
        unsigned v = (unsigned)shell_pid, k = 0, j;
        if (!v)
            num[k++] = '0';
        while (v && k < sizeof(num)) {
            num[k++] = (char)('0' + v % 10u);
            v /= 10u;
        }
        for (j = 0; j < k; j++) {
            char c[2];
            c[0] = num[k - 1u - j];
            c[1] = '\0';
            say_serial(c);
        }
    }
    say_serial("\n");
    return 0;
}

static int dtty_send_line(const char *line)
{
    unsigned len = dtty_strlen(line);
    unsigned off = 0;
    char buf[DTTY_CHUNK_DATA + 1u];
    if (len >= DTTY_CMD_MAX)
        len = DTTY_CMD_MAX - 1u;
    do {
        unsigned n = 0;
        while (off < len && n < DTTY_CHUNK_DATA)
            buf[n++] = line[off++];
        if (off >= len)
            buf[n++] = '\0';
        if (delta_ipc_send(shell_pid, DTTY_IPC_CMD, buf, n) != 0)
            return -1;
    } while (off < len);
    return 0;
}

static int dtty_poll_shell_done(void)
{
    int32_t status = 0;
    int from = 0;
    for (;;) {
        int n = delta_ipc_recv_from(DTTY_IPC_DONE, &status,
                                    (unsigned)sizeof(status), &from);
        if (n < (int)sizeof(status))
            break;
        if (from == shell_pid) {
            shell_busy = 0;
            return 1;
        }
    }
    if (shell_busy && shell_pid > 0 &&
        delta_find_process("deltaos_comand_line_interpretator.elf") <= 0) {
        shell_pid = 0;
        shell_busy = 0;
        return -1;
    }
    return 0;
}

static int dtty_exec_shell(const char *line)
{
    if (shell_pid <= 0 || delta_find_process("deltaos_comand_line_interpretator.elf") <= 0) {
        say_serial(DTTY_TAG " deltaos_comand_line_interpretator.elf absent; respawning\n");
        if (dtty_spawn_shell() != 0)
            return -1;
    }
    if (dtty_send_line(line) != 0)
        return -1;
    shell_busy = 1;
    return 0;
}

/* --- Прямой запуск приложений (без общего deltaos_comand_line_interpretator.elf) ------------------- */

static const char *dtty_base_name(const char *path)
{
    const char *base = path ? path : "";
    const char *p;
    for (p = base; *p; p++)
        if (*p == '/' || *p == ':')
            base = p + 1;
    return base;
}

static int dtty_same_text(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static void dtty_append_text(char *dst, unsigned cap, const char *src)
{
    unsigned n = 0;
    if (!dst || !cap) return;
    while (n + 1u < cap && dst[n]) n++;
    while (src && *src && n + 1u < cap) dst[n++] = *src++;
    dst[n] = '\0';
}

static int dtty_file_exists(const char *path)
{
    unsigned size = 0;
    int is_dir = 0;
    if (!path || !path[0]) return 0;
    return fs_stat(path, &size, &is_dir) && !is_dir;
}

static int dtty_resolve_elf(const char *token, char *out, unsigned cap)
{
    char cand[160];
    const char *base;
    if (!token || !token[0] || !out || cap == 0) return 0;
    if (dtty_file_exists(token)) {
        dtty_strncpy(out, token, cap);
        return 1;
    }
    if (token[0] != '/') {
        cand[0] = '\0';
        dtty_append_text(cand, sizeof(cand), "/programs/");
        dtty_append_text(cand, sizeof(cand), token);
        if (dtty_file_exists(cand)) {
            dtty_strncpy(out, cand, cap);
            return 1;
        }
        if (!dtty_same_text(token + (dtty_strlen(token) >= 4 ?
                                     dtty_strlen(token) - 4 : 0), ".elf")) {
            dtty_append_text(cand, sizeof(cand), ".elf");
            if (dtty_file_exists(cand)) {
                dtty_strncpy(out, cand, cap);
                return 1;
            }
        }
    }
    base = dtty_base_name(token);
    if (base && base[0]) {
        cand[0] = '\0';
        dtty_append_text(cand, sizeof(cand), "/programs/");
        dtty_append_text(cand, sizeof(cand), base);
        if (dtty_file_exists(cand)) {
            dtty_strncpy(out, cand, cap);
            return 1;
        }
    }
    return 0;
}

static int dtty_is_standalone_ui(const char *path)
{
    const char *b = dtty_base_name(path);
    return dtty_same_text(b, "btop.elf") ||
           dtty_same_text(b, "meteorit-files.elf") ||
           dtty_same_text(b, "notepad.elf") ||
           dtty_same_text(b, "windows_gl_cube.elf") ||
           dtty_same_text(b, "env-desktop.elf") ||
           dtty_same_text(b, "meteorit_bench.elf");
}

/* Разобрать "path [args]". Возвращает 1, если это существующий ELF.
 * track=1 — запомнить pid для --exec-режима окна терминала.
 * wrapper_if_console=1 — для обычного консольного приложения открыть
 * отдельное окно терминала (cmd.elf --exec ...), а не использовать
 * текущий shell. */
static int dtty_launch_elf_line(const char *line, int track,
                                int wrapper_if_console)
{
    char token[128];
    char args[128];
    char path[160];
    const char *p = line;
    unsigned n = 0, an = 0;
    int pid;
    if (!line) return 0;
    while (*p == ' ' || *p == '\t') p++;
    while (*p && *p != ' ' && *p != '\t' && n + 1u < sizeof(token))
        token[n++] = *p++;
    token[n] = '\0';
    if (!n) return 0;
    while (*p == ' ' || *p == '\t') p++;
    while (*p && an + 1u < sizeof(args)) args[an++] = *p++;
    args[an] = '\0';
    if (!dtty_resolve_elf(token, path, sizeof(path)))
        return 0;
    if (wrapper_if_console && !dtty_is_standalone_ui(path)) {
        char wrapper[160];
        wrapper[0] = '\0';
        dtty_append_text(wrapper, sizeof(wrapper), "--exec ");
        dtty_append_text(wrapper, sizeof(wrapper), path);
        if (args[0]) {
            dtty_append_text(wrapper, sizeof(wrapper), " ");
            dtty_append_text(wrapper, sizeof(wrapper), args);
        }
        (void)delta_set_prog_args(wrapper);
        pid = delta_spawn("/system/bin/cmd.elf", 0);
        (void)delta_set_prog_args("");
        if (pid <= 0) {
            say_serial(DTTY_TAG " failed to open terminal for app\n");
        }
        return 1;
    }
    (void)delta_set_prog_args(args);
    pid = delta_spawn(path, 0);
    (void)delta_set_prog_args("");
    if (pid <= 0) {
        say_serial(DTTY_TAG " failed to launch app\n");
        return 1;
    }
    if (track) {
        g_app_pid = pid;
        dtty_strncpy(g_app_name, dtty_base_name(path), sizeof(g_app_name));
    }
    return 1;
}

static void dtty_handle_key(int key)
{
    if (key == KEY_PGUP) {
        if (g_vt_id > 0) (void)delta_vt_scroll(3);
        else (void)delta_scroll(3);
        return;
    }
    if (key == KEY_PGDN) {
        if (g_vt_id > 0) (void)delta_vt_scroll(-3);
        else (void)delta_scroll(-3);
        return;
    }
    if (g_vt_id > 0) (void)delta_vt_scroll(0);
    else (void)delta_scroll(0);

    if (key == '\n' || key == '\r') {
        cmd_line[cmd_len] = '\0';
        dtty_vga_char('\n');
        dtty_serial_char('\n');
        if (cmd_overflow) {
            dtty_out("Command too long; not executed.\n");
        } else {
            dtty_history_add(cmd_line);
            if (!dtty_launch_elf_line(cmd_line, 0, 1)) {
                if (dtty_exec_shell(cmd_line) != 0) {
                    dtty_out(DTTY_TAG " shell execution failed\n");
                    shell_busy = 0;
                }
            }
        }
        cmd_len = 0;
        cmd_pos = 0;
        cmd_overflow = 0;
        cmd_history_pos = -1;
        cmd_draft[0] = '\0';
        if (!shell_busy)
            dtty_prompt();
        return;
    }
    if (key == '\b' || key == 0x7F) {
        dtty_backspace();
        return;
    }
    if (key == KEY_DEL) {
        dtty_delete_char();
        return;
    }
    if (key == KEY_LEFT) {
        dtty_cursor_left();
        return;
    }
    if (key == KEY_RIGHT) {
        dtty_cursor_right();
        return;
    }
    if (key == KEY_UP) {
        dtty_history_up();
        return;
    }
    if (key == KEY_DOWN) {
        dtty_history_down();
        return;
    }
    if (key == KEY_HOME) {
        cmd_pos = 0;
        dtty_line_draw();
        return;
    }
    if (key == KEY_END) {
        cmd_pos = cmd_len;
        dtty_line_draw();
        return;
    }
    if (key >= 32 && key < 127)
        dtty_insert_char((char)key);
}


/* --- Графическое окно командной строки (Meteorit/Meteoritd WM) --- */

typedef struct dtty_cfg {
    unsigned width;
    unsigned height;
    int x;
    int y;
    int has_x;
    int has_y;
    char title[48];
} dtty_cfg_t;

static int g_gfx;
static unsigned char *g_snap_buf;
/* 9.6.1: предыдущий снимок консоли для обнаружения прокрутки
 * (сдвиг отображаемых строк) и отправки damage только по строкам. */
static unsigned char *g_prev_snap;
static int g_prev_valid;
static uint32_t g_prev_cols;
static uint32_t g_prev_grid_rows;
static uint32_t g_prev_hist;
static uint32_t g_prev_sbv;
static int g_prev_live;
static int g_prev_nowrap;
static int g_prev_top_log;
static int g_prev_vis_rows;
static int g_close_requested;
static char g_title[48];
static int g_exec_mode;
static char g_exec_cmd[128];

static int dtty_key_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static void dtty_cfg_defaults(dtty_cfg_t *cfg)
{
    cfg->width = 960u;
    cfg->height = 624u;
    cfg->x = 0;
    cfg->y = 0;
    cfg->has_x = 0;
    cfg->has_y = 0;
    dtty_strncpy(cfg->title, "DeltaTerminal", sizeof(cfg->title));
}

static int dtty_parse_int(const char *s, int *out)
{
    int sign = 1, v = 0, any = 0;
    if (!s || !out) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (int)(*s - '0');
        any = 1;
        s++;
    }
    while (*s == ' ' || *s == '\t') s++;
    if (!any || *s) return 0;
    *out = sign * v;
    return 1;
}

static void dtty_cfg_parse_line(dtty_cfg_t *cfg, char *line)
{
    char *eq;
    char *key;
    char *val;
    unsigned i = 0;
    while (line[i]) i++;
    while (i > 0 && (line[i - 1] == '\n' || line[i - 1] == '\r' ||
                     line[i - 1] == ' ' || line[i - 1] == '\t'))
        line[--i] = '\0';
    while (*line == ' ' || *line == '\t') line++;
    if (!*line || *line == '#') return;
    eq = line;
    while (*eq && *eq != '=') eq++;
    if (*eq != '=') return;
    *eq = '\0';
    key = line;
    val = eq + 1;
    while (*val == ' ' || *val == '\t') val++;
    while (eq > key && (eq[-1] == ' ' || eq[-1] == '\t')) *--eq = '\0';
    {
        int iv;
        if (dtty_key_eq(key, "width")) {
            if (dtty_parse_int(val, &iv) && iv > 0) cfg->width = (unsigned)iv;
        } else if (dtty_key_eq(key, "height")) {
            if (dtty_parse_int(val, &iv) && iv > 0) cfg->height = (unsigned)iv;
        } else if (dtty_key_eq(key, "x")) {
            if (dtty_parse_int(val, &iv)) { cfg->x = iv; cfg->has_x = 1; }
        } else if (dtty_key_eq(key, "y")) {
            if (dtty_parse_int(val, &iv)) { cfg->y = iv; cfg->has_y = 1; }
        } else if (dtty_key_eq(key, "title")) {
            dtty_strncpy(cfg->title, val, sizeof(cfg->title));
        }
    }
}

static void dtty_load_config(dtty_cfg_t *cfg)
{
    char buf[512];
    unsigned len = 0, i = 0, start = 0;
    dtty_cfg_defaults(cfg);
    if (!delta_config_read("dtty", 0, buf, sizeof(buf), &len))
        return;
    buf[sizeof(buf) - 1u] = '\0';
    for (i = 0; i <= len; i++) {
        if (buf[i] == '\n' || buf[i] == '\0') {
            if (i > start) {
                char line[512];
                unsigned n = i - start;
                if (n >= sizeof(line)) n = sizeof(line) - 1u;
                for (unsigned k = 0; k < n; k++) line[k] = buf[start + k];
                line[n] = '\0';
                dtty_cfg_parse_line(cfg, line);
            }
            start = i + 1u;
            if (buf[i] == '\0') break;
        }
    }
}

static void dtty_gfx_sync(void)
{
    uint32_t need;
    struct sys_screen_snapshot *hdr;
    struct sys_screen_cell *cells;
    int cols = meteorit_tui_cols();
    int rows = meteorit_tui_rows();
    int term_cols, term_rows, grid_rows, live_rows, r, c;
    uint32_t hist, snap_cols, sb_view, row_base;
    int scrolled;
    int chunks[64];
    int cx, cy, cursor_chunk = 0, cursor_col = 0, cursor_log = 0;
    int total_log = 0, top_log = 0, out_r = 0, logical_pos = 0;
    int nowrap = 1;
    int vis_rows = 0;
    if (!g_snap_buf || cols <= 0 || rows <= 0)
        return;
    if (g_vt_id > 0) {
        unsigned vc = (unsigned)cols;
        unsigned vr = (unsigned)rows + 1u;
        if ((int)vc != g_vt_cols || (int)vr != g_vt_rows) {
            if (delta_vt_resize(vc, vr) == 0) {
                g_vt_cols = (int)vc;
                g_vt_rows = (int)vr;
                g_prev_valid = 0;
            }
        }
        need = delta_vt_snapshot(g_snap_buf, 131072u);
    } else {
        need = delta_screen_snapshot(g_snap_buf, 131072u);
    }
    if (!need || need > 131072u)
        return;
    hdr = (struct sys_screen_snapshot *)g_snap_buf;
    if (hdr->magic != SCREEN_SNAPSHOT_MAGIC ||
        hdr->version != SCREEN_SNAPSHOT_VERSION ||
        hdr->cols == 0u || hdr->rows == 0u ||
        hdr->cell_count > (uint32_t)((131072u - sizeof(*hdr)) /
                                     sizeof(struct sys_screen_cell)))
        return;
    cells = (struct sys_screen_cell *)(hdr + 1);
    term_cols = cols;
    term_rows = rows;
    grid_rows = (int)hdr->rows;
    live_rows = grid_rows > 1 ? grid_rows - 1 : 0;
    if (live_rows > 64)
        live_rows = 64;
    snap_cols = hdr->cols;
    hist = hdr->history_rows;
    sb_view = hdr->sb_view;
    if (sb_view > hist)
        sb_view = hist;
    /* VGA-прокрутка (PageUp/PgDn, колесо) показывает окно из live_rows
     * потоковых строк, сдвинутое вверх на sb_view строк истории. */
    scrolled = (sb_view != 0u);
    row_base = hist - sb_view;
    cx = (int)hdr->cursor_x;
    cy = (int)hdr->cursor_y - 1; /* CONSOLE_TOP = 1 */
    if (cy < 0) cy = 0;
    if (cy >= live_rows) cy = live_rows - 1;
    if (cx < 0) cx = 0;
    if ((uint32_t)cx >= snap_cols) cx = (int)snap_cols - 1;

    /* TUI-приложение внутри DeltaTerminal: рендерим 1:1 в viewport без
     * переноса длинных строк (иначе 2D-раскладка TUI «съезжает»), размер
     * viewport следует за размерами окна. */
    if (g_app_pid > 0) {
        int rows_show = live_rows < term_rows ? live_rows : term_rows;
        int cols_show = (int)snap_cols < term_cols ? (int)snap_cols : term_cols;
        uint32_t lim = snap_cols ? hdr->cell_count / snap_cols : 0u;
        for (r = 0; r < term_rows; r++) {
            uint32_t row_idx = row_base + (uint32_t)r;
            for (c = 0; c < term_cols; c++) {
                if (r < rows_show && c < cols_show &&
                    row_idx < lim) {
                    struct sys_screen_cell *sc =
                        &cells[row_idx * snap_cols + (uint32_t)c];
                    meteorit_tui_put_cell_cp(c, r, sc->ch, sc->fg, sc->bg);
                } else {
                    meteorit_tui_put_cell(c, r, ' ', VGA_LIGHTGRAY, 18u);
                }
            }
        }
        meteorit_tui_cursor_visibility(0);
        meteorit_tui_present();
        g_prev_valid = 0;
        return;
    }

    /* Ширина VGA-сетки (до 96 колонок) может превышать окно TUI (80).
     * Переносим каждую строку снимка по term_cols, чтобы длинные строки
     * shell не обрезались справа. */
    for (int i = 0; i < live_rows; i++) {
        uint32_t row_idx = row_base + (uint32_t)i;
        int content_w = 1;
        int nchunks;
        if (row_idx < hdr->cell_count / snap_cols) {
            for (int cc = (int)snap_cols - 1; cc >= 1; cc--) {
                struct sys_screen_cell *sc =
                    &cells[row_idx * snap_cols + (uint32_t)cc];
                if (sc->ch != ' ' && sc->ch != 0u) {
                    content_w = cc + 1;
                    break;
                }
            }
        }
        nchunks = (content_w + term_cols - 1) / term_cols;
        if (nchunks < 1) nchunks = 1;
        if (!scrolled && i == cy) {
            cursor_chunk = cx / term_cols;
            if (cursor_chunk + 1 > nchunks) nchunks = cursor_chunk + 1;
            cursor_col = cx - cursor_chunk * term_cols;
            cursor_log = total_log + cursor_chunk;
        }
        chunks[i] = nchunks;
        if (nchunks != 1)
            nowrap = 0;
        total_log += nchunks;
    }
    if (live_rows <= 0) {
        g_prev_valid = 0;
        for (r = 0; r < term_rows; r++)
            for (c = 0; c < term_cols; c++)
                meteorit_tui_put_cell(c, r, ' ', VGA_LIGHTGRAY, 18u);
        meteorit_tui_cursor_visibility(0);
        meteorit_tui_present();
        return;
    }
    if (total_log > term_rows) {
        int max_top = total_log - term_rows;
        if (scrolled) {
            /* Показываем нижние term_rows строк сдвинутого окна: прокрутка
             * поднимает видимую область плавно, а не прыгает к её верху. */
            top_log = max_top;
        } else {
            top_log = cursor_log - term_rows + 1;
            if (top_log < 0) top_log = 0;
            if (top_log > max_top) top_log = max_top;
        }
    }
    if (live_rows > top_log)
        vis_rows = live_rows - top_log;
    if (vis_rows > term_rows)
        vis_rows = term_rows;
    /* 9.6.1: если относительно предыдущего снимка видимые строки просто
     * сдвинулись на delta строк (живой вывод shell или PageUp/PageDown),
     * переносим уже отрисованные пиксели TUI и перерисовываем только
     * новые строки; damage ограничивается диапазоном строк. */
    if (nowrap && vis_rows > 0 && g_prev_valid && g_prev_nowrap &&
        g_prev_snap && g_prev_cols == snap_cols &&
        g_prev_live == live_rows &&
        g_prev_grid_rows == (uint32_t)grid_rows &&
        g_prev_top_log == top_log && g_prev_vis_rows == vis_rows) {
        int32_t old_base = (int32_t)g_prev_hist - (int32_t)g_prev_sbv;
        int32_t new_base = (int32_t)hist - (int32_t)sb_view;
        int delta = (int)new_base - (int)old_base;
        int cmp_lo = 0, cmp_hi = 0;
        uint32_t lim = hdr->cell_count / snap_cols;
        if (delta > 0 && delta < vis_rows) {
            cmp_lo = 0;
            cmp_hi = vis_rows - delta;
        } else if (delta < 0 && -delta < vis_rows) {
            cmp_lo = -delta;
            cmp_hi = vis_rows;
        }
        if (cmp_hi > cmp_lo) {
            const struct sys_screen_snapshot *ph =
                (const struct sys_screen_snapshot *)g_prev_snap;
            const struct sys_screen_cell *pcells =
                (const struct sys_screen_cell *)(ph + 1);
            uint32_t plim = ph->cols ? ph->cell_count / ph->cols : 0u;
            int ok = plim > 0u;
            for (int i = cmp_lo; ok && i < cmp_hi; i++) {
                uint32_t nr = row_base + (uint32_t)(top_log + i);
                int32_t pr = old_base + (top_log + i) + delta;
                if (pr < 0 || nr >= lim ||
                    (uint32_t)pr >= plim) {
                    ok = 0;
                    break;
                }
                for (c = 0; c < (int)snap_cols; c++) {
                    const struct sys_screen_cell *a =
                        &cells[nr * snap_cols + (uint32_t)c];
                    const struct sys_screen_cell *b =
                        &pcells[(uint32_t)pr * ph->cols + (uint32_t)c];
                    if (a->ch != b->ch || a->fg != b->fg ||
                        a->bg != b->bg) {
                        ok = 0;
                        break;
                    }
                }
            }
            if (ok)
                meteorit_tui_scroll_content(delta, vis_rows);
        }
    }
    for (int i = 0; i < live_rows && out_r < term_rows; i++) {
        uint32_t row_idx = row_base + (uint32_t)i;
        for (int ch = 0; ch < chunks[i]; ch++, logical_pos++) {
            if (logical_pos < top_log)
                continue;
            if (out_r >= term_rows)
                break;
            for (c = 0; c < term_cols; c++) {
                int src_col = ch * term_cols + c;
                if (row_idx < hdr->cell_count / snap_cols &&
                    src_col < (int)snap_cols) {
                    struct sys_screen_cell *sc =
                        &cells[row_idx * snap_cols + (uint32_t)src_col];
                    meteorit_tui_put_cell_cp(c, out_r, sc->ch,
                                             sc->fg, sc->bg);
                } else {
                    meteorit_tui_put_cell(c, out_r, ' ',
                                          VGA_LIGHTGRAY, 18u);
                }
            }
            out_r++;
        }
    }
    while (out_r < term_rows) {
        for (c = 0; c < term_cols; c++)
            meteorit_tui_put_cell(c, out_r, ' ', VGA_LIGHTGRAY, 18u);
        out_r++;
    }
    {
        int cy_view = cursor_log - top_log;
        if (!scrolled && cursor_col >= 0 && cursor_col < term_cols &&
            cy_view >= 0 && cy_view < term_rows)
            meteorit_tui_set_cursor(cursor_col, cy_view, 1);
        else
            meteorit_tui_cursor_visibility(0);
    }
    meteorit_tui_present();
    if (g_prev_snap && need <= 131072u) {
        for (uint32_t bi = 0; bi < need; bi++)
            g_prev_snap[bi] = g_snap_buf[bi];
        g_prev_valid = 1;
        g_prev_cols = snap_cols;
        g_prev_grid_rows = (uint32_t)grid_rows;
        g_prev_hist = hist;
        g_prev_sbv = sb_view;
        g_prev_live = live_rows;
        g_prev_nowrap = nowrap;
        g_prev_top_log = top_log;
        g_prev_vis_rows = vis_rows;
    } else {
        g_prev_valid = 0;
    }
}

/* Ctrl+C: прервать запущенное приложение или дочерний процесс shell. */
static void dtty_interrupt_current(void)
{
    if (g_app_pid > 0) {
        (void)delta_interrupt_process(g_app_pid, 0);
        return;
    }
    if (shell_busy && shell_pid > 0)
        (void)delta_interrupt_process(shell_pid, 1);
}

static void dtty_gfx_loop(void)
{
    uint32_t last_sync_ms = 0;
    dtty_gfx_sync();
    while (!g_close_requested && !meteorit_tui_close_requested()) {
        int handled = 0;
        int done;
        dtty_reap_children();
        /* 9.6.4: забираем весь всплеск клавиш за один кадр и не спим
         * 8 мс между нажатиями/опросами — иначе ввод ждёт до 8 мс. */
        while (handled < 256) {
            int key = meteorit_tui_poll_key();
            if (!key)
                break;
            handled++;
            if (shell_busy || g_app_pid > 0) {
                unsigned mods = meteorit_tui_mods();
                if (key == 3 ||
                    ((key == 'c' || key == 'C') && (mods & 1u)))
                    dtty_interrupt_current();
                else
                    (void)delta_key_inject(key, mods);
            } else {
                dtty_handle_key(key);
            }
        }
        if (g_app_pid > 0) {
            done = 0;
            if (delta_find_process(g_app_name) <= 0) {
                int st = 0;
                (void)delta_wait(g_app_pid, &st);
                g_app_pid = 0;
                if (g_exec_mode)
                    break;
                dtty_prompt();
                done = 1;
            }
        } else {
            done = dtty_poll_shell_done();
            if (done == 1) {
                if (g_exec_mode)
                    break;
                dtty_prompt();
            } else if (done < 0) {
                dtty_out(DTTY_TAG " shell execution failed\n");
                if (g_exec_mode)
                    break;
                dtty_prompt();
            }
        }
        /* Ввод рендерим сразу; фоновый вывод shell/TUI обновляем только
         * пока идёт команда или запущено приложение. В простое на приглашении
         * снимок экрана не копируем каждые 8 мс — именно это постоянно
         * занимало CPU DeltaTerminal. */
        {
            int view_active = (g_app_pid > 0) || shell_busy;
            uint32_t now_ms = delta_uptime_ms();
            if (handled || done != 0 || !g_prev_valid ||
                (view_active &&
                 (uint32_t)(now_ms - last_sync_ms) >= DTTY_FRAME_MS)) {
                dtty_gfx_sync();
                last_sync_ms = now_ms;
            }
        }
        if (handled || done != 0) {
            delta_yield();
        } else if (g_app_pid > 0 || shell_busy) {
            uint32_t elapsed =
                (uint32_t)(delta_uptime_ms() - last_sync_ms);
            if (elapsed < DTTY_FRAME_MS)
                delta_sleep_idle(DTTY_FRAME_MS - elapsed);
            else
                delta_yield();
        } else {
            /* Приглашение: событие ввода/IPC разбудит poll_key, а этот сон
             * лишь ограничивает частоту холостых циклов. */
            delta_sleep_idle(20u);
        }
    }
    meteorit_tui_shutdown();
    g_gfx = 0;
}

static void dtty_parse_exec_args(void)
{
    char args[160];
    unsigned n;
    char *p;
    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args))
        n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    p = args;
    while (*p == ' ' || *p == '\t')
        p++;
    {
        int matched = 0;
        if (p[0] == '-' && p[1] == '-' && p[2] == 'e' && p[3] == 'x' &&
            p[4] == 'e' && p[5] == 'c') {
            p += 6;
            matched = 1;
        } else if (p[0] == '-' && p[1] == '-' && p[2] == 'o' &&
                   p[3] == 'p' && p[4] == 'e' && p[5] == 'n') {
            p += 6;
            matched = 1;
        }
        if (matched) {
            if (*p == '=')
                p++;
            while (*p == ' ' || *p == '\t')
                p++;
            if (*p) {
                dtty_strncpy(g_exec_cmd, p, sizeof(g_exec_cmd));
                g_exec_mode = 1;
            }
        }
    }
}

/* Заголовок и имя процесса терминала: DeltaTerminal или
 * DeltaTerminal-<программа> для --exec. */
static void dtty_set_exec_identity(void)
{
    char app[24];
    unsigned n = 0u;
    const char *p = g_exec_cmd;
    const char *base;
    if (!g_exec_mode || !g_exec_cmd[0]) {
        dtty_strncpy(g_title, "DeltaTerminal", sizeof(g_title));
        (void)delta_set_process_name(g_title);
        return;
    }
    while (*p == ' ' || *p == '\t') p++;
    base = p;
    while (*p && *p != ' ' && *p != '\t') p++;
    {
        const char *q = base;
        const char *last = base;
        while (q < p) {
            if (*q == '/') last = q + 1;
            q++;
        }
        while (last < p && n + 1u < sizeof(app)) app[n++] = *last++;
    }
    app[n] = '\0';
    if (n > 4u && app[n - 4u] == '.' && app[n - 3u] == 'e' &&
        app[n - 2u] == 'l' && app[n - 1u] == 'f')
        app[n - 4u] = '\0';
    dtty_strncpy(g_title, "DeltaTerminal-", sizeof(g_title));
    dtty_append_text(g_title, sizeof(g_title), app);
    (void)delta_set_process_name(g_title);
}

int delta_main(unsigned drive)
{
    dtty_cfg_t cfg;
    int gx, gy;
    unsigned dw = 0, dh = 0;
    (void)drive;
    say_serial(DTTY_TAG " starting\n");
    dtty_load_config(&cfg);
    dtty_strncpy(g_title, cfg.title, sizeof(g_title));
    dtty_parse_exec_args();
    if (g_exec_mode)
        dtty_set_exec_identity();
    else
        (void)delta_set_process_name(g_title);
    g_gfx = 0;
    if (delta_find_process("meteorit-wm.elf") > 0 ||
        (delta_find_process("meteorit-compositor.elf") > 0 ||
         delta_find_process("meteoritd.elf") > 0)) {
        unsigned ww = cfg.width, hh = cfg.height;
        if (ww < 320u) ww = 320u;
        if (hh < 200u) hh = 200u;
        gx = cfg.has_x ? cfg.x : -1;
        gy = cfg.has_y ? cfg.y : -1;
        if (meteorit_tui_init_window(g_title, gx, gy, ww, hh)) {
            (void)meteorit_tui_set_title(g_title);
            meteorit_tui_display_size(&dw, &dh);
            if ((!cfg.has_x || !cfg.has_y) && dw && dh) {
                int cx = cfg.has_x ? cfg.x : ((int)dw - meteorit_tui_cols() *
                             meteorit_tui_cell_width()) / 2;
                int cy = cfg.has_y ? cfg.y : ((int)dh - meteorit_tui_rows() *
                             meteorit_tui_cell_height()) / 2;
                if (cx < 0) cx = 0;
                if (cy < 0) cy = 0;
                (void)meteorit_tui_set_window_rect(cx, cy,
                        (unsigned)(meteorit_tui_cols() * meteorit_tui_cell_width()),
                        (unsigned)(meteorit_tui_rows() * meteorit_tui_cell_height()));
            }
            g_snap_buf = (unsigned char *)delta_alloc(131072u);
            g_prev_snap = (unsigned char *)delta_alloc(131072u);
            if (g_snap_buf) {
                g_vt_id = delta_vt_create((unsigned)meteorit_tui_cols(),
                                          (unsigned)meteorit_tui_rows() + 1u);
                if (g_vt_id > 0) {
                    if (delta_vt_attach(g_vt_id) == 0) {
                        g_vt_cols = meteorit_tui_cols();
                        g_vt_rows = meteorit_tui_rows() + 1;
                    } else {
                        delta_vt_destroy(g_vt_id);
                        g_vt_id = 0;
                    }
                }
                g_gfx = 1;
                delta_shell_init();
                if (g_exec_mode) {
                    if (!dtty_launch_elf_line(g_exec_cmd, 1, 0)) {
                        dtty_out(DTTY_TAG " exec failed\n");
                        g_close_requested = 1;
                    }
                } else {
                    (void)dtty_spawn_shell();
                    dtty_prompt();
                }
                dtty_gfx_loop();
                if (g_vt_id > 0) {
                    (void)delta_vt_attach(0);
                    delta_vt_destroy(g_vt_id);
                    g_vt_id = 0;
                    g_vt_cols = 0;
                    g_vt_rows = 0;
                }
                if (g_snap_buf) { delta_free(g_snap_buf); g_snap_buf = 0; }
                if (g_prev_snap) {
                    delta_free(g_prev_snap);
                    g_prev_snap = 0;
                }
                return 0;
            }
            say_serial(DTTY_TAG " window create failed; aborting\n");
            meteorit_tui_shutdown();
            return 1;
        }
    }
    delta_shell_init();
    if (g_exec_mode) {
        if (!dtty_launch_elf_line(g_exec_cmd, 1, 0))
            return 1;
    } else {
        (void)dtty_spawn_shell();
        dtty_prompt();
    }

    for (;;) {
        int key;
        int wheel;
        int done;
        dtty_reap_children();
        if (!shell_busy && g_app_pid <= 0) {
            key = keyboard_poll_key();
            if (key)
                dtty_handle_key(key);
        }
        if (g_app_pid > 0) {
            if (delta_find_process(g_app_name) <= 0) {
                int st = 0;
                (void)delta_wait(g_app_pid, &st);
                g_app_pid = 0;
                if (g_exec_mode)
                    return 0;
                dtty_prompt();
            }
            done = 0;
        } else {
            done = dtty_poll_shell_done();
            if (done == 1) {
                if (g_exec_mode)
                    return 0;
                dtty_prompt();
            } else if (done < 0) {
                dtty_out(DTTY_TAG " shell execution failed\n");
                if (g_exec_mode)
                    return 1;
                dtty_prompt();
            }
        }
        wheel = delta_ui_poll();
        if (wheel) {
            if (g_vt_id > 0) (void)delta_vt_scroll(wheel);
            else (void)delta_scroll(wheel);
        }
        delta_sleep_idle(10);
    }
    return 0;
}
