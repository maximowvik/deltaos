#include "libdelta.h"
#include "meteorit_tui.h"

#define MAX_ENTRIES 64
#define MAX_PATH 128
#define VIEW_CAP 32768

typedef struct {
    char name[64];
    uint32_t size;
    uint8_t is_dir;
} entry_t;

typedef struct {
    char path[MAX_PATH];
    entry_t entries[MAX_ENTRIES];
    int count;
    int selected;
    int top;
} panel_t;

static int mc_poll_key(void);
static panel_t panels[2];
static int active_panel;
static int cols, rows;
static int panel_width, left_x, right_x;
static int menu_y, panel_top, panel_bottom, msg_y, bar_y;
static char message[96];
static unsigned last_buttons;
static int mode;
static char view_path[MAX_PATH];
static char *view_buf;
static unsigned view_size;
static int view_top;
static int view_lines;
static int view_truncated;
#define MC_MAX_COLS 160
#define MC_MAX_ROWS 50
static char cell_ch[MC_MAX_ROWS][MC_MAX_COLS];
static unsigned short cell_fg[MC_MAX_ROWS][MC_MAX_COLS];
static unsigned short cell_bg[MC_MAX_ROWS][MC_MAX_COLS];
static char shown_ch[MC_MAX_ROWS][MC_MAX_COLS];
static unsigned short shown_fg[MC_MAX_ROWS][MC_MAX_COLS];
static unsigned short shown_bg[MC_MAX_ROWS][MC_MAX_COLS];

enum { MODE_PANELS, MODE_VIEW, MODE_HELP };

static unsigned slen(const char *s)
{
    unsigned n = 0;
    while (s && s[n]) n++;
    return n;
}

static void scopy(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0;
    if (!dst || cap == 0) return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int schar_eq(char a, char b)
{
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    return a == b;
}

static int scasecmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (!schar_eq(*a, *b))
            return schar_eq(*a, *b) ? 0 : ((unsigned char)*a < (unsigned char)*b ? -1 : 1);
        a++;
        b++;
    }
    if (*a == *b) return 0;
    return *a ? 1 : -1;
}

static void append_text(char *dst, unsigned cap, unsigned *len, const char *src)
{
    if (!dst || !len || cap == 0) return;
    while (src && *src && *len + 1 < cap) {
        dst[(*len)++] = *src++;
    }
    dst[*len] = '\0';
}

static void append_u32(char *dst, unsigned cap, unsigned *len, uint32_t value)
{
    char tmp[16];
    unsigned n = 0;
    if (value == 0) {
        append_text(dst, cap, len, "0");
        return;
    }
    while (value > 0 && n < sizeof(tmp) - 1) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n > 0) {
        char one[2];
        one[0] = tmp[--n];
        one[1] = '\0';
        append_text(dst, cap, len, one);
    }
}

static void serial_log(const char *prefix, const char *text)
{
    char line[224];
    unsigned len = 0;
    line[0] = '\0';
    append_text(line, sizeof(line), &len, prefix);
    append_text(line, sizeof(line), &len, text);
    append_text(line, sizeof(line), &len, "\n");
    serial_print(line);
}

static void put_cell(int x, int y, char ch, unsigned short fg, unsigned short bg)
{
    if (x < 0 || y < 0 || x >= cols || y >= rows) return;
    if (x >= MC_MAX_COLS || y >= MC_MAX_ROWS) return;
    cell_ch[y][x] = ch;
    cell_fg[y][x] = fg;
    cell_bg[y][x] = bg;
}

static void compose_begin(void)
{
    int x, y;
    for (y = 1; y < rows && y < MC_MAX_ROWS; y++) {
        for (x = 0; x < cols && x < MC_MAX_COLS; x++) {
            cell_ch[y][x] = ' ';
            cell_fg[y][x] = VGA_LIGHTGRAY;
            cell_bg[y][x] = VGA_BLACK;
        }
    }
}

static void invalidate_shown(void)
{
    int x, y;
    for (y = 0; y < MC_MAX_ROWS; y++) {
        for (x = 0; x < MC_MAX_COLS; x++) {
            shown_ch[y][x] = 0;
            shown_fg[y][x] = 0xFFFF;
            shown_bg[y][x] = 0xFFFF;
        }
    }
}

static int update_geometry(void)
{
    int nc = meteorit_tui_active() ? meteorit_tui_cols() : (int)vga_screen_cols();
    int nr = meteorit_tui_active() ? meteorit_tui_rows() : (int)vga_screen_rows();
    int changed;

    if (nc <= 0) nc = 80;
    if (nr <= 0) nr = 25;
    if (nc > MC_MAX_COLS) nc = MC_MAX_COLS;
    if (nr > MC_MAX_ROWS) nr = MC_MAX_ROWS;

    changed = (nc != cols || nr != rows);
    cols = nc;
    rows = nr;

    left_x = 1;
    if (cols >= 15) {
        panel_width = (cols - 3) / 2;
        right_x = left_x + panel_width + 2;
    } else {
        panel_width = (cols - 1) / 2;
        right_x = left_x + panel_width + 1;
    }
    if (panel_width < 2)
        panel_width = 2;
    if (right_x + panel_width > cols)
        right_x = cols - panel_width;
    if (right_x < left_x + panel_width)
        right_x = left_x + panel_width;

    menu_y = 1;
    panel_top = 2;
    panel_bottom = rows - 3;
    if (panel_bottom < panel_top + 1)
        panel_bottom = panel_top + 1;
    msg_y = rows - 2;
    if (msg_y < 0) msg_y = 0;
    bar_y = rows - 1;
    if (bar_y < 0) bar_y = 0;

    if (changed)
        invalidate_shown();
    return changed;
}

static void flush_screen(void)
{
    int x, y;
    int tui = meteorit_tui_active();
    if (tui) {
        const char *title = " DeltaOS mc";
        int i;
        for (x = 0; x < cols; x++)
            meteorit_tui_put_cell(x, 0, ' ', VGA_LIGHTGRAY, VGA_BLUE);
        for (i = 0; title[i] && i < cols; i++)
            meteorit_tui_put_cell(i, 0, title[i], VGA_BRIGHTWHITE, VGA_BLUE);
    }
    for (y = 1; y < rows && y < MC_MAX_ROWS; y++) {
        for (x = 0; x < cols && x < MC_MAX_COLS; x++) {
            if (shown_ch[y][x] != cell_ch[y][x] ||
                shown_fg[y][x] != cell_fg[y][x] ||
                shown_bg[y][x] != cell_bg[y][x]) {
                if (tui)
                    meteorit_tui_put_cell(x, y, cell_ch[y][x],
                                          cell_fg[y][x], cell_bg[y][x]);
                else
                    vga_put_cell(x, y, cell_ch[y][x], cell_fg[y][x],
                                 cell_bg[y][x]);
                shown_ch[y][x] = cell_ch[y][x];
                shown_fg[y][x] = cell_fg[y][x];
                shown_bg[y][x] = cell_bg[y][x];
            }
        }
    }
    if (tui)
        meteorit_tui_present();
}

static void fill_row(int y, int x0, int x1, char ch, unsigned short fg, unsigned short bg)
{
    int x;
    if (y < 0 || y >= rows) return;
    if (x0 < 0) x0 = 0;
    if (x1 > cols) x1 = cols;
    for (x = x0; x < x1; x++)
        put_cell(x, y, ch, fg, bg);
}

static void draw_text(int x, int y, const char *s, int maxw, unsigned short fg, unsigned short bg)
{
    int i = 0;
    if (!s) return;
    while (s[i] && i < maxw) {
        put_cell(x + i, y, s[i], fg, bg);
        i++;
    }
}

static void draw_centered(int y, const char *s, unsigned short fg, unsigned short bg)
{
    int len = (int)slen(s);
    int x = (cols - len) / 2;
    if (x < 0) x = 0;
    draw_text(x, y, s, cols - x, fg, bg);
}

static void set_message(const char *text)
{
    scopy(message, text, sizeof(message));
}

static int join_path(char *out, unsigned cap, const char *dir, const char *name)
{
    char tmp[MAX_PATH];
    unsigned len = 0;
    tmp[0] = '\0';
    append_text(tmp, sizeof(tmp), &len, dir && *dir ? dir : "/");
    if (len == 0 || tmp[len - 1] != '/')
        append_text(tmp, sizeof(tmp), &len, "/");
    append_text(tmp, sizeof(tmp), &len, name && *name ? name : "");
    if (len >= cap) return 0;
    scopy(out, tmp, cap);
    return 1;
}

static void parent_path(char *out, unsigned cap, const char *path)
{
    int i;
    scopy(out, path, cap);
    i = (int)slen(out);
    while (i > 1 && out[i - 1] != '/') i--;
    if (i > 1) i--;
    if (i <= 0) i = 1;
    out[i] = '\0';
    if (out[0] != '/') {
        out[0] = '/';
        out[1] = '\0';
    }
}

static int entry_cmp(const entry_t *a, const entry_t *b)
{
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    return scasecmp(a->name, b->name);
}

static void panel_sort(panel_t *p)
{
    int i, j;
    for (i = 1; i < p->count; i++) {
        entry_t key = p->entries[i];
        j = i - 1;
        while (j >= 1 && entry_cmp(&key, &p->entries[j]) < 0) {
            p->entries[j + 1] = p->entries[j];
            j--;
        }
        p->entries[j + 1] = key;
    }
}

static int panel_load(panel_t *p, const char *path)
{
    static struct sys_dirent tmp[MAX_ENTRIES];
    int n, i;
    n = delta_read_dir(path, tmp, MAX_ENTRIES - 1);
    if (n < 0)
        return 0;
    scopy(p->path, path, sizeof(p->path));
    p->count = 0;
    scopy(p->entries[0].name, "..", sizeof(p->entries[0].name));
    p->entries[0].size = 0;
    p->entries[0].is_dir = 1;
    p->count = 1;
    for (i = 0; i < n && p->count < MAX_ENTRIES; i++) {
        scopy(p->entries[p->count].name, tmp[i].name,
              sizeof(p->entries[p->count].name));
        p->entries[p->count].size = tmp[i].size;
        p->entries[p->count].is_dir = tmp[i].is_dir ? 1 : 0;
        p->count++;
    }
    panel_sort(p);
    p->selected = 0;
    p->top = 0;
    return 1;
}

static void panel_ensure_visible(panel_t *p, int list_rows)
{
    if (list_rows <= 0) return;
    if (p->selected < p->top) p->top = p->selected;
    if (p->selected >= p->top + list_rows) p->top = p->selected - list_rows + 1;
    if (p->top < 0) p->top = 0;
}

static void panel_draw(const panel_t *p, int index)
{
    int x = index == 0 ? left_x : right_x;
    int w = panel_width;
    int inner = w - 2;
    int list_top = panel_top + 1;
    int list_rows = panel_bottom - list_top;
    int is_active = index == active_panel;
    unsigned short border_fg = is_active ? VGA_LIGHTCYAN : VGA_CYAN;
    unsigned short panel_bg = VGA_BLUE;
    unsigned short fg = VGA_LIGHTGRAY;
    int row, i;
    char header[MAX_PATH + 8];

    if (w < 2 || x < 0 || x >= cols) return;

    fill_row(panel_top, x, x + w, '-', border_fg, panel_bg);
    put_cell(x, panel_top, '+', border_fg, panel_bg);
    put_cell(x + w - 1, panel_top, '+', border_fg, panel_bg);
    header[0] = ' ';
    scopy(header + 1, p->path, sizeof(header) - 2);
    if (inner > 2)
        draw_text(x + 2, panel_top, header, inner - 2, border_fg, panel_bg);

    for (row = list_top; row < panel_bottom; row++)
        fill_row(row, x, x + w, ' ', fg, panel_bg);

    for (i = 0; i < list_rows; i++) {
        int idx = p->top + i;
        int y = list_top + i;
        const entry_t *e;
        char label[80];
        char size[24];
        unsigned len = 0;
        int size_len = 0;
        int name_w;
        if (idx >= p->count) break;
        e = &p->entries[idx];
        fill_row(y, x + 1, x + w - 1, ' ', fg, panel_bg);
        label[0] = '\0';
        if (e->is_dir && scasecmp(e->name, "..") != 0) {
            append_text(label, sizeof(label), &len, e->name);
            append_text(label, sizeof(label), &len, "/");
        } else {
            append_text(label, sizeof(label), &len, e->name);
        }
        if (!e->is_dir) {
            size[0] = '\0';
            len = 0;
            append_u32(size, sizeof(size), &len, e->size);
            size_len = (int)len;
        }
        name_w = inner;
        if (size_len > 0) {
            int reserved = size_len + 1;
            if (inner - reserved >= 1)
                name_w = inner - reserved;
            else
                size_len = 0;
        }
        if (name_w < 1) name_w = 1;
        if (idx == p->selected) {
            fill_row(y, x + 1, x + w - 1, ' ', VGA_BLACK, VGA_LIGHTCYAN);
            draw_text(x + 1, y, label, name_w, VGA_BLACK, VGA_LIGHTCYAN);
        } else {
            unsigned short nfg = e->is_dir ? VGA_LIGHTGREEN : fg;
            draw_text(x + 1, y, label, name_w, nfg, panel_bg);
        }
        if (size_len > 0) {
            int sx = x + w - 1 - size_len - 1;
            if (sx > x)
                draw_text(sx, y, size, size_len,
                          idx == p->selected ? VGA_BLACK : VGA_CYAN,
                          idx == p->selected ? VGA_LIGHTCYAN : panel_bg);
        }
    }

    for (row = list_top; row < panel_bottom; row++) {
        put_cell(x, row, '|', border_fg, panel_bg);
        put_cell(x + w - 1, row, '|', border_fg, panel_bg);
    }
    fill_row(panel_bottom, x, x + w, '-', border_fg, panel_bg);
    put_cell(x, panel_bottom, '+', border_fg, panel_bg);
    put_cell(x + w - 1, panel_bottom, '+', border_fg, panel_bg);
}

static void draw_panels(void)
{
    compose_begin();
    fill_row(menu_y, 0, cols, ' ', VGA_BLACK, VGA_LIGHTCYAN);
    draw_text(1, menu_y, " Left   File   Command   Options   Right",
              cols > 2 ? cols - 2 : 0, VGA_BLACK, VGA_LIGHTCYAN);
    if (cols >= 60)
        draw_text(cols - 18, menu_y, "Midnight Commander", 18,
                  VGA_BLACK, VGA_LIGHTCYAN);

    fill_row(bar_y, 0, cols, ' ', VGA_BLACK, VGA_LIGHTCYAN);
    draw_text(0, bar_y,
              "1Help 2Menu 3View 4Edit 5Copy 6Ren 7MkDir 8Del 9Pull 10Quit",
              cols, VGA_BLACK, VGA_LIGHTCYAN);

    fill_row(msg_y, 0, cols, ' ', VGA_BLACK, VGA_LIGHTGRAY);
    if (message[0])
        draw_text(1, msg_y, message, cols > 2 ? cols - 2 : 0,
                  VGA_BLACK, VGA_LIGHTGRAY);
    else
        draw_text(1, msg_y,
                  "Use arrows/Tab, Enter, F3 view, F10 quit; mouse click selects",
                  cols > 2 ? cols - 2 : 0, VGA_BLACK, VGA_LIGHTGRAY);

    panel_draw(&panels[0], 0);
    panel_draw(&panels[1], 1);
    flush_screen();
}

static void show_panel_message(void)
{
    panel_t *p = &panels[active_panel];
    char msg[96];
    unsigned len = 0;
    msg[0] = '\0';
    if (p->selected >= 0 && p->selected < p->count) {
        const entry_t *e = &p->entries[p->selected];
        append_text(msg, sizeof(msg), &len, e->is_dir ? "DIR  " : "FILE ");
        append_text(msg, sizeof(msg), &len, e->name);
        if (!e->is_dir) {
            append_text(msg, sizeof(msg), &len, "  ");
            append_u32(msg, sizeof(msg), &len, e->size);
            append_text(msg, sizeof(msg), &len, " bytes");
        }
    }
    set_message(msg);
}

static void view_draw(void)
{
    int y, i;
    int list_top = 2;
    int list_rows = rows - 4;
    int pos = 0;
    if (list_rows < 0) list_rows = 0;
    char header[MAX_PATH + 32];
    unsigned len = 0;
    compose_begin();
    fill_row(1, 0, cols, ' ', VGA_BLACK, VGA_LIGHTCYAN);
    header[0] = '\0';
    append_text(header, sizeof(header), &len, " View: ");
    append_text(header, sizeof(header), &len, view_path);
    if (view_truncated && len + 3 < sizeof(header))
        append_text(header, sizeof(header), &len, " (truncated)");
    draw_text(0, 1, header, cols, VGA_BLACK, VGA_LIGHTCYAN);

    for (y = list_top; y < list_top + list_rows; y++)
        fill_row(y, 0, cols, ' ', VGA_LIGHTGRAY, VGA_BLUE);

    y = list_top;
    i = 0;
    while (pos < (int)view_size && i < list_rows) {
        if (i >= view_top) {
            int x = 1;
            while (pos < (int)view_size && view_buf[pos] != '\n' && x < cols - 1) {
                char ch = view_buf[pos++];
                if (ch == '\t') {
                    int next = (x + 4) & ~3;
                    while (x < next && x < cols - 1) put_cell(x++, y, ' ', VGA_LIGHTGRAY, VGA_BLUE);
                } else {
                    put_cell(x++, y, ch, (ch >= 32 && ch < 127) ? VGA_LIGHTGRAY : '.', VGA_BLUE);
                }
            }
            if (pos < (int)view_size && view_buf[pos] == '\n') pos++;
            y++;
        } else {
            while (pos < (int)view_size && view_buf[pos] != '\n') pos++;
            if (pos < (int)view_size) pos++;
        }
        i++;
    }
    fill_row(rows - 2, 0, cols, ' ', VGA_BLACK, VGA_LIGHTGRAY);
    draw_text(1, rows - 2, "F3/ESC/Q: back   Up/Down/PgUp/PgDn: scroll",
              cols > 2 ? cols - 2 : 0, VGA_BLACK, VGA_LIGHTGRAY);
    fill_row(rows - 1, 0, cols, ' ', VGA_BLACK, VGA_LIGHTCYAN);
    draw_text(1, rows - 1, "Midnight Commander viewer",
              cols > 2 ? cols - 2 : 0, VGA_BLACK, VGA_LIGHTCYAN);
    flush_screen();
}

static int count_view_lines(void);

static int view_file(const char *path)
{
    int fd, n;
    unsigned got = 0;
    if (!view_buf) {
        view_buf = (char *)delta_alloc(VIEW_CAP);
        if (!view_buf) {
            set_message("Out of memory");
            return 0;
        }
    }
    fd = fs_open(path, SYS_O_RDONLY);
    if (fd < 0) {
        set_message("Cannot open file");
        return 0;
    }
    while (got < VIEW_CAP) {
        n = fs_read(fd, view_buf + got, VIEW_CAP - got);
        if (n <= 0) break;
        got += (unsigned)n;
    }
    view_truncated = 0;
    if (got == VIEW_CAP) {
        char probe;
        n = fs_read(fd, &probe, 1);
        if (n > 0) view_truncated = 1;
    }
    fs_close(fd);
    view_size = got;
    view_top = 0;
    view_lines = count_view_lines();
    scopy(view_path, path, sizeof(view_path));
    mode = MODE_VIEW;
    serial_log("MC VIEW ", path);
    view_draw();
    return 1;
}

static void help_draw(void)
{
    int y;
    compose_begin();
    fill_row(1, 0, cols, ' ', VGA_BLACK, VGA_LIGHTCYAN);
    draw_centered(1, " Midnight Commander 4.8.33 (DeltaOS port) ", VGA_BLACK, VGA_LIGHTCYAN);
    for (y = 2; y < rows - 1; y++)
        fill_row(y, 0, cols, ' ', VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 3, "Left/Right/Tab  switch panel",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 4, "Up/Down/PgUp/PgDn/Home/End  move selection",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 5, "Enter  enter directory / view file",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 6, "Backspace  go to parent directory",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 7, "F3  view file",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 8, "F7  create directory",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 9, "F8  delete file / empty directory",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 10, "F10 or ESC  quit",
              cols > 6 ? cols - 6 : 0, VGA_LIGHTGRAY, VGA_BLUE);
    draw_text(3, 12, "Mouse: click a panel row to select it;",
              cols > 6 ? cols - 6 : 0, VGA_YELLOW, VGA_BLUE);
    draw_text(3, 13, "left click activates a panel and selects a row.",
              cols > 6 ? cols - 6 : 0, VGA_YELLOW, VGA_BLUE);
    fill_row(rows - 1, 0, cols, ' ', VGA_BLACK, VGA_LIGHTCYAN);
    draw_centered(rows - 1, " Press any key to return ", VGA_BLACK, VGA_LIGHTCYAN);
    flush_screen();
}

static int prompt_input(const char *prompt, char *out, unsigned cap)
{
    unsigned len = 0;
    int offset = 0;
    int plen;
    out[0] = '\0';
    set_message(prompt);
    for (;;) {
        int base_x, avail;
        update_geometry();
        plen = (int)slen(prompt);
        base_x = 1 + plen;
        avail = cols - base_x;
        if (avail < 1) avail = 1;
        if ((int)len - offset >= avail)
            offset = (int)len - avail + 1;
        if (offset > (int)len) offset = (int)len;
        if (offset < 0) offset = 0;
        fill_row(msg_y, 0, cols, ' ', VGA_BLACK, VGA_LIGHTGRAY);
        if (cols > 2)
            draw_text(1, msg_y, prompt, cols - 2, VGA_BLACK, VGA_LIGHTGRAY);
        if (base_x < cols && (int)len > offset)
            draw_text(base_x, msg_y, out + offset, cols - base_x,
                      VGA_BLACK, VGA_LIGHTGRAY);
        flush_screen();
        while (1) {
            int key = mc_poll_key();
            if (key == 0) {
                if (update_geometry()) break;
                delta_sleep(2);
                continue;
            }
            if (key == '\n' || key == '\r') return 1;
            if (key == 27) return 0;
            if (key == '\b' || key == 0x7F) {
                if (len > 0) {
                    len--;
                    out[len] = '\0';
                    if (offset > (int)len) offset = (int)len;
                }
                break;
            }
            if (key >= 32 && key < 127 && len + 1 < cap) {
                out[len++] = (char)key;
                out[len] = '\0';
            }
            break;
        }
    }
}

static int confirm_dialog(const char *prompt)
{
    set_message(prompt);
    for (;;) {
        update_geometry();
        fill_row(msg_y, 0, cols, ' ', VGA_BLACK, VGA_LIGHTGRAY);
        if (cols > 2)
            draw_text(1, msg_y, prompt, cols - 2, VGA_BLACK, VGA_LIGHTGRAY);
        flush_screen();
        while (1) {
            int key = mc_poll_key();
            if (key == 0) {
                if (update_geometry()) break;
                delta_sleep(2);
                continue;
            }
            if (key == 'y' || key == 'Y') return 1;
            if (key == 'n' || key == 'N' || key == 27) return 0;
        }
    }
}

static void open_selected(void)
{
    panel_t *p = &panels[active_panel];
    const entry_t *e;
    char path[MAX_PATH];
    if (p->selected < 0 || p->selected >= p->count) return;
    e = &p->entries[p->selected];
    if (scasecmp(e->name, "..") == 0) {
        parent_path(path, sizeof(path), p->path);
        if (panel_load(p, path)) {
            serial_log("MC PATH ", p->path);
            show_panel_message();
            draw_panels();
        }
        return;
    }
    join_path(path, sizeof(path), p->path, e->name);
    if (e->is_dir) {
        if (panel_load(p, path)) {
            serial_log("MC PATH ", p->path);
            show_panel_message();
            draw_panels();
        } else {
            set_message("Cannot open directory");
            draw_panels();
        }
    } else {
        view_file(path);
    }
}

static void go_parent(void)
{
    panel_t *p = &panels[active_panel];
    char path[MAX_PATH];
    parent_path(path, sizeof(path), p->path);
    if (panel_load(p, path)) {
        serial_log("MC PATH ", p->path);
        show_panel_message();
        draw_panels();
    }
}

static void mkdir_action(void)
{
    char name[64];
    char path[MAX_PATH];
    panel_t *p = &panels[active_panel];
    if (!prompt_input("Directory name: ", name, sizeof(name))) {
        set_message("Cancelled");
        draw_panels();
        return;
    }
    if (name[0] && join_path(path, sizeof(path), p->path, name) &&
        fs_mkdir(path)) {
        set_message("Directory created");
        panel_load(p, p->path);
    } else {
        set_message("mkdir failed");
    }
    draw_panels();
}

static void delete_action(void)
{
    panel_t *p = &panels[active_panel];
    const entry_t *e;
    char path[MAX_PATH];
    char prompt[128];
    unsigned len = 0;
    if (p->selected <= 0 || p->selected >= p->count) {
        set_message("Select a file or empty directory");
        draw_panels();
        return;
    }
    e = &p->entries[p->selected];
    join_path(path, sizeof(path), p->path, e->name);
    prompt[0] = '\0';
    append_text(prompt, sizeof(prompt), &len, "Delete ");
    append_text(prompt, sizeof(prompt), &len, e->name);
    append_text(prompt, sizeof(prompt), &len, "? (y/n)");
    if (!confirm_dialog(prompt)) {
        set_message("Cancelled");
        draw_panels();
        return;
    }
    if (fs_unlink(path)) {
        set_message("Deleted");
        panel_load(p, p->path);
    } else {
        set_message("Delete failed (non-empty directory?)");
    }
    draw_panels();
}

static int mc_mouse_state(struct sys_mouse_info *mi)
{
    if (meteorit_tui_active()) {
        int x = 0, y = 0;
        unsigned buttons = 0;
        if (!meteorit_tui_mouse_state(&x, &y, &buttons))
            return 0;
        mi->x = x;
        mi->y = y;
        mi->buttons = buttons;
        mi->packets = 0;
        return 1;
    }
    return delta_mouse_state(mi);
}

static int mc_poll_key(void)
{
    if (meteorit_tui_active())
        return meteorit_tui_poll_key();
    return keyboard_poll_key();
}

static void handle_mouse_click(void)
{
    struct sys_mouse_info mi;
    unsigned left;
    int pressed;
    int col, row, pi, list_top, list_rows, idx;
    const char *selected_name = 0;
    panel_t *p;

    if (!mc_mouse_state(&mi)) return;
    left = mi.buttons & 1u;
    pressed = (left != 0) && ((last_buttons & 1u) == 0);
    last_buttons = mi.buttons;
    if (!pressed) return;
    if (mode == MODE_HELP) {
        mode = MODE_PANELS;
        show_panel_message();
        draw_panels();
        return;
    }
    if (mode != MODE_PANELS) return;

    col = mi.x / 12;
    row = mi.y / 24;
    pi = -1;
    if (col >= left_x && col < left_x + panel_width) pi = 0;
    else if (col >= right_x && col < right_x + panel_width) pi = 1;
    if (pi < 0) return;

    active_panel = pi;
    p = &panels[pi];
    list_top = panel_top + 1;
    list_rows = panel_bottom - list_top;
    if (row >= list_top && row < list_top + list_rows) {
        idx = p->top + (row - list_top);
        if (idx >= 0 && idx < p->count) {
            p->selected = idx;
            selected_name = p->entries[idx].name;
        }
    }
    show_panel_message();
    draw_panels();
    if (selected_name)
        serial_log("MC SELECT ", selected_name);
}

static int handle_panel_key(int key)
{
    panel_t *p = &panels[active_panel];
    int list_rows = panel_bottom - panel_top - 1;
    if (key == KEY_UP) {
        if (p->selected > 0) p->selected--;
    } else if (key == KEY_DOWN) {
        if (p->selected + 1 < p->count) p->selected++;
    } else if (key == KEY_PGUP) {
        p->selected -= list_rows;
        if (p->selected < 0) p->selected = 0;
    } else if (key == KEY_PGDN) {
        p->selected += list_rows;
        if (p->selected >= p->count) p->selected = p->count - 1;
    } else if (key == KEY_HOME) {
        p->selected = 0;
    } else if (key == KEY_END) {
        p->selected = p->count - 1;
    } else if (key == 9 || key == KEY_LEFT || key == KEY_RIGHT) {
        active_panel = 1 - active_panel;
    } else if (key == '\n' || key == '\r') {
        open_selected();
        return 1;
    } else if (key == '\b' || key == 0x7F) {
        go_parent();
    } else if (key == KEY_F3) {
        if (p->selected >= 0 && p->selected < p->count &&
            !p->entries[p->selected].is_dir &&
            scasecmp(p->entries[p->selected].name, "..") != 0) {
            char path[MAX_PATH];
            join_path(path, sizeof(path), p->path, p->entries[p->selected].name);
            view_file(path);
        } else {
            set_message("Select a file to view");
        }
    } else if (key == KEY_F7) {
        mkdir_action();
        return 1;
    } else if (key == KEY_F8) {
        delete_action();
        return 1;
    } else if (key == KEY_F1) {
        mode = MODE_HELP;
        help_draw();
        return 1;
    } else if (key == KEY_F10 || key == 27) {
        return -1;
    } else if (key == KEY_F2 || key == KEY_F4 || key == KEY_F5 ||
               key == KEY_F6 || key == KEY_F9) {
        set_message("Function is not available in DeltaOS port");
    } else if (key >= 32 && key < 127) {
        int i;
        for (i = 0; i < p->count; i++) {
            if (schar_eq(p->entries[i].name[0], (char)key)) {
                p->selected = i;
                break;
            }
        }
    } else {
        return 0;
    }
    panel_ensure_visible(p, list_rows);
    show_panel_message();
    draw_panels();
    return 1;
}

static int handle_view_key(int key)
{
    int list_rows = rows - 4;
    int max_top;
    if (list_rows < 1) list_rows = 1;
    if (key == 27 || key == KEY_F3 || key == 'q' || key == 'Q') {
        mode = MODE_PANELS;
        show_panel_message();
        draw_panels();
        return 1;
    }
    if (key == KEY_UP) view_top--;
    else if (key == KEY_DOWN) view_top++;
    else if (key == KEY_PGUP) view_top -= list_rows;
    else if (key == KEY_PGDN) view_top += list_rows;
    else if (key == KEY_HOME) view_top = 0;
    else if (key == KEY_END) view_top = view_lines > list_rows ? view_lines - list_rows : 0;
    else return 0;
    max_top = view_lines > list_rows ? view_lines - list_rows : 0;
    if (view_top < 0) view_top = 0;
    if (view_top > max_top) view_top = max_top;
    view_draw();
    return 1;
}

static int count_view_lines(void)
{
    int lines = 1;
    unsigned i;
    for (i = 0; i < view_size; i++)
        if (view_buf[i] == '\n') lines++;
    return lines;
}

int delta_main(unsigned drive)
{
    char cwd[MAX_PATH];
    struct sys_mouse_info mi;
    int running = 1;
    (void)drive;

    (void)meteorit_tui_init_terminal("DeltaOS Terminal - mc", 0u, 0u);
    update_geometry();
    if (panel_bottom <= panel_top + 2) {
        if (meteorit_tui_active()) meteorit_tui_shutdown();
        return 0;
    }

    if (delta_get_cwd(cwd, sizeof(cwd)) < 0 || cwd[0] != '/')
        scopy(cwd, "/", sizeof(cwd));

    if (!panel_load(&panels[0], cwd) || !panel_load(&panels[1], cwd)) {
        serial_print("MC ERROR cannot read directory\n");
        return 1;
    }
    active_panel = 0;
    mode = MODE_PANELS;
    show_panel_message();
    if (!meteorit_tui_active()) {
        delta_screen_save();
        vga_cursor_set_visibility(0);
    }
    draw_panels();
    serial_log("MC READY ", cwd);
    mi.buttons = 0;
    (void)mc_mouse_state(&mi);
    last_buttons = mi.buttons;

    while (running) {
        int key;
        if (update_geometry()) {
            if (mode == MODE_VIEW)
                view_draw();
            else if (mode == MODE_HELP)
                help_draw();
            else
                draw_panels();
        }
        key = mc_poll_key();
        handle_mouse_click();
        if (!key) {
            delta_yield();
            continue;
        }
        if (mode == MODE_HELP) {
            mode = MODE_PANELS;
            show_panel_message();
            draw_panels();
        } else if (mode == MODE_VIEW) {
            if (key == KEY_DOWN || key == KEY_PGDN)
                view_lines = count_view_lines();
            handle_view_key(key);
        } else {
            int r = handle_panel_key(key);
            if (r < 0) running = 0;
        }
    }

    serial_print("MC QUIT\n");
    if (meteorit_tui_active()) {
        meteorit_tui_shutdown();
    } else {
        vga_cursor_set_visibility(1);
        delta_screen_restore();
    }
    return 0;
}
