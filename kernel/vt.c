/* kernel/vt.c — независимые буферы виртуальных терминалов (по экземпляру cmd). */

#include "vt.h"
#include "syscall.h"
#include "heap.h"
#include "process.h"
#include "drivers/video/vga.h"

#include <stddef.h>

#define VT_MAX          8
#define VT_HIST_LINES   64u
#define VT_MAX_COLS     200u
#define VT_MAX_ROWS     64u
#define VT_DEF_COLS     120u
#define VT_DEF_ROWS     40u
#define VT_TOP          1u   /* строка 0 — статусная, как в VGA-консоли */
#define VT_DEF_FG       15u   /* FB_DEFAULT_FG */
#define VT_DEF_BG       18u   /* FB_DEFAULT_BG */

/* Совпадает по раскладке с struct sys_screen_cell из kernel/syscall.h. */
typedef struct vt_cell {
    uint16_t ch;
    uint8_t fg;
    uint8_t bg;
} vt_cell_t;

typedef struct vt_desc {
    int used;
    int owner_pid;
    unsigned cols;
    unsigned rows;
    vt_cell_t *cells;
    vt_cell_t *hist;
    unsigned hist_start;
    unsigned hist_count;
    int hist_view;
    int cx;
    int cy;
    vt_cell_t *saved;
    int saved_valid;
    int saved_cx;
    int saved_cy;
} vt_desc_t;

static vt_desc_t g_vts[VT_MAX];

static vt_desc_t *vt_find(int id)
{
    if (id <= 0 || id > VT_MAX)
        return NULL;
    if (!g_vts[id - 1].used)
        return NULL;
    return &g_vts[id - 1];
}

static void vt_fill_blank(vt_cell_t *cells, unsigned count)
{
    unsigned i;
    if (!cells)
        return;
    for (i = 0; i < count; i++) {
        cells[i].ch = ' ';
        cells[i].fg = (uint8_t)VT_DEF_FG;
        cells[i].bg = (uint8_t)VT_DEF_BG;
    }
}

static void vt_clamp_size(unsigned *cols, unsigned *rows)
{
    if (!cols || !rows)
        return;
    if (*cols < 20u)
        *cols = 20u;
    if (*cols > VT_MAX_COLS)
        *cols = VT_MAX_COLS;
    if (*rows < 8u)
        *rows = 8u;
    if (*rows > VT_MAX_ROWS)
        *rows = VT_MAX_ROWS;
}

int vt_create(unsigned cols, unsigned rows, int owner_pid)
{
    unsigned i;
    vt_desc_t *v = NULL;

    vt_clamp_size(&cols, &rows);
    for (i = 0; i < VT_MAX; i++) {
        if (!g_vts[i].used) {
            v = &g_vts[i];
            break;
        }
    }
    if (!v)
        return -1;
    v->cells = (vt_cell_t *)kmalloc((uint32_t)(cols * rows * sizeof(vt_cell_t)));
    v->hist = (vt_cell_t *)kmalloc((uint32_t)(VT_HIST_LINES * cols *
                                             sizeof(vt_cell_t)));
    if (!v->cells || !v->hist) {
        if (v->cells)
            kfree(v->cells);
        if (v->hist)
            kfree(v->hist);
        v->cells = NULL;
        v->hist = NULL;
        return -1;
    }
    v->used = 1;
    v->owner_pid = owner_pid;
    v->cols = cols;
    v->rows = rows;
    v->hist_start = 0;
    v->hist_count = 0;
    v->hist_view = 0;
    v->cx = 0;
    v->cy = (int)VT_TOP;
    v->saved = NULL;
    v->saved_valid = 0;
    v->saved_cx = 0;
    v->saved_cy = 0;
    vt_fill_blank(v->cells, cols * rows);
    vt_fill_blank(v->hist, VT_HIST_LINES * cols);
    return (int)(v - g_vts) + 1;
}

void vt_destroy(int id)
{
    vt_desc_t *v = vt_find(id);
    if (!v)
        return;
    if (v->cells)
        kfree(v->cells);
    if (v->hist)
        kfree(v->hist);
    if (v->saved)
        kfree(v->saved);
    v->cells = NULL;
    v->hist = NULL;
    v->saved = NULL;
    v->used = 0;
    v->owner_pid = 0;
    v->cols = 0;
    v->rows = 0;
    proc_clear_vt(id);
}

int vt_exists(int id)
{
    return vt_find(id) != NULL;
}

int vt_resize(int id, unsigned cols, unsigned rows)
{
    vt_desc_t *v = vt_find(id);
    vt_cell_t *ncells;
    vt_cell_t *nhist;
    unsigned i, x, c, r;

    if (!v)
        return -1;
    vt_clamp_size(&cols, &rows);
    if (cols == v->cols && rows == v->rows)
        return 0;
    ncells = (vt_cell_t *)kmalloc((uint32_t)(cols * rows * sizeof(vt_cell_t)));
    nhist = (vt_cell_t *)kmalloc((uint32_t)(VT_HIST_LINES * cols *
                                           sizeof(vt_cell_t)));
    if (!ncells || !nhist) {
        if (ncells)
            kfree(ncells);
        if (nhist)
            kfree(nhist);
        return -1;
    }
    vt_fill_blank(ncells, cols * rows);
    vt_fill_blank(nhist, VT_HIST_LINES * cols);

    /* Сохраняем содержимое живого экрана (верхнее левое пересечение). */
    for (r = 0; r < rows && r < v->rows; r++) {
        for (c = 0; c < cols && c < v->cols; c++)
            ncells[r * cols + c] = v->cells[r * v->cols + c];
    }
    /* Историю переносим построчно, обрезая/дополняя по новой ширине. */
    if (v->hist && v->hist_count) {
        unsigned keep = v->hist_count > VT_HIST_LINES ?
                        VT_HIST_LINES : v->hist_count;
        unsigned start = (v->hist_count - keep);
        if (start >= v->hist_count)
            start = 0;
        for (i = 0; i < keep; i++) {
            unsigned si = (v->hist_start + start + i) % VT_HIST_LINES;
            for (x = 0; x < cols && x < v->cols; x++)
                nhist[i * cols + x] = v->hist[si * v->cols + x];
        }
        v->hist_count = keep;
    } else {
        v->hist_count = 0;
    }
    if (v->cells)
        kfree(v->cells);
    if (v->hist)
        kfree(v->hist);
    v->cells = ncells;
    v->hist = nhist;
    v->hist_start = 0;
    v->hist_view = 0;
    v->cols = cols;
    v->rows = rows;
    if (v->cx < 0)
        v->cx = 0;
    if ((unsigned)v->cx > cols)
        v->cx = (int)cols;
    if (v->cy < (int)VT_TOP)
        v->cy = (int)VT_TOP;
    if ((unsigned)v->cy >= rows)
        v->cy = (int)rows - 1;
    if (v->saved) {
        kfree(v->saved);
        v->saved = NULL;
        v->saved_valid = 0;
    }
    return 0;
}

static void vt_hist_push(vt_desc_t *v)
{
    unsigned idx, x;
    if (!v || !v->hist || !v->cells)
        return;
    if (v->hist_count == VT_HIST_LINES) {
        v->hist_start = (v->hist_start + 1u) % VT_HIST_LINES;
        v->hist_count--;
    }
    idx = (v->hist_start + v->hist_count) % VT_HIST_LINES;
    for (x = 0; x < v->cols; x++)
        v->hist[idx * v->cols + x] = v->cells[VT_TOP * v->cols + x];
    v->hist_count++;
    v->hist_view = 0;
}

static void vt_shift_up(vt_desc_t *v)
{
    unsigned y, x, idx;
    if (!v || !v->cells || !v->rows || !v->cols)
        return;
    vt_hist_push(v);
    for (y = VT_TOP + 1u; y < v->rows; y++) {
        for (x = 0; x < v->cols; x++)
            v->cells[(y - 1u) * v->cols + x] = v->cells[y * v->cols + x];
    }
    for (x = 0; x < v->cols; x++) {
        idx = (v->rows - 1u) * v->cols + x;
        v->cells[idx].ch = ' ';
        v->cells[idx].fg = (uint8_t)VT_DEF_FG;
        v->cells[idx].bg = (uint8_t)VT_DEF_BG;
    }
}

static void vt_newline(vt_desc_t *v)
{
    if (!v)
        return;
    v->cx = 0;
    v->cy++;
    if ((unsigned)v->cy >= v->rows) {
        vt_shift_up(v);
        v->cy = (int)v->rows - 1;
    }
    v->hist_view = 0;
}

void vt_put_codepoint(int id, unsigned int cp,
                      unsigned short fg_color, unsigned short bg_color)
{
    vt_desc_t *v = vt_find(id);
    uint8_t fg, bg;
    unsigned idx;

    if (!v || !v->cells || !v->cols || !v->rows)
        return;
    fg = (fg_color == COLOR_DEFAULT) ? (uint8_t)VT_DEF_FG : (uint8_t)fg_color;
    bg = (bg_color == COLOR_DEFAULT) ? (uint8_t)VT_DEF_BG : (uint8_t)bg_color;
    v->hist_view = 0;

    if (cp == '\n') {
        vt_newline(v);
        return;
    }
    if (cp == '\t') {
        int next = (v->cx + 4) & ~3;
        while (v->cx < next && (unsigned)v->cx < v->cols)
            v->cx++;
        if ((unsigned)v->cx >= v->cols) {
            v->cx = 0;
            vt_newline(v);
        }
        return;
    }
    if ((unsigned)v->cx >= v->cols) {
        v->cx = 0;
        vt_newline(v);
    }
    if ((unsigned)v->cy < VT_TOP)
        v->cy = (int)VT_TOP;
    if ((unsigned)v->cy >= v->rows)
        v->cy = (int)v->rows - 1;
    if (cp > 0xFFFFu)
        cp = 0xFFFDu;
    if (cp == 0u)
        cp = ' ';
    idx = (unsigned)v->cy * v->cols + (unsigned)v->cx;
    v->cells[idx].ch = (uint16_t)cp;
    v->cells[idx].fg = fg;
    v->cells[idx].bg = bg;
    v->cx++;
}

void vt_put_cell_cp(int id, int x, int y, unsigned int cp,
                    unsigned short fg_color, unsigned short bg_color)
{
    vt_desc_t *v = vt_find(id);
    uint8_t fg, bg;
    unsigned idx;

    if (!v || !v->cells || x < 0 || y < 0)
        return;
    if ((unsigned)x >= v->cols || (unsigned)y >= v->rows)
        return;
    fg = (fg_color == COLOR_DEFAULT) ? (uint8_t)VT_DEF_FG : (uint8_t)fg_color;
    bg = (bg_color == COLOR_DEFAULT) ? (uint8_t)VT_DEF_BG : (uint8_t)bg_color;
    if (cp > 0xFFFFu)
        cp = 0xFFFDu;
    if (cp == 0u)
        cp = ' ';
    idx = (unsigned)y * v->cols + (unsigned)x;
    v->cells[idx].ch = (uint16_t)cp;
    v->cells[idx].fg = fg;
    v->cells[idx].bg = bg;
}

void vt_clear(int id)
{
    vt_desc_t *v = vt_find(id);
    if (!v || !v->cells)
        return;
    vt_fill_blank(v->cells, v->cols * v->rows);
    v->cx = 0;
    v->cy = (int)VT_TOP;
    v->hist_view = 0;
}

void vt_scroll(int id)
{
    vt_desc_t *v = vt_find(id);
    if (!v)
        return;
    vt_shift_up(v);
}

void vt_backspace(int id)
{
    vt_desc_t *v = vt_find(id);
    unsigned idx;
    if (!v || !v->cells)
        return;
    if (v->cx > 0) {
        if ((unsigned)v->cy >= v->rows)
            v->cy = (int)v->rows - 1;
        v->cx--;
        idx = (unsigned)v->cy * v->cols + (unsigned)v->cx;
        v->cells[idx].ch = ' ';
        v->cells[idx].fg = (uint8_t)VT_DEF_FG;
        v->cells[idx].bg = (uint8_t)VT_DEF_BG;
    }
}

unsigned vt_cols(int id)
{
    vt_desc_t *v = vt_find(id);
    return v ? v->cols : 0u;
}

unsigned vt_rows(int id)
{
    vt_desc_t *v = vt_find(id);
    return v ? v->rows : 0u;
}

void vt_set_cursor(int id, int x, int y)
{
    vt_desc_t *v = vt_find(id);
    if (!v)
        return;
    if (x < 0)
        x = 0;
    if ((unsigned)x > v->cols)
        x = (int)v->cols;
    if (y < (int)VT_TOP)
        y = (int)VT_TOP;
    if ((unsigned)y >= v->rows)
        y = (int)v->rows - 1;
    v->cx = x;
    v->cy = y;
}

void vt_get_cursor(int id, int *x, int *y)
{
    vt_desc_t *v = vt_find(id);
    if (x)
        *x = v ? v->cx : 0;
    if (y)
        *y = v ? v->cy : 0;
}

int vt_scrollback(int id, int lines)
{
    vt_desc_t *v = vt_find(id);
    int nv;
    if (!v)
        return 0;
    if (lines == 0) {
        if (v->hist_view == 0)
            return 0;
        v->hist_view = 0;
        return 1;
    }
    nv = v->hist_view + lines;
    if (nv < 0)
        nv = 0;
    if (nv > (int)v->hist_count)
        nv = (int)v->hist_count;
    if (nv == v->hist_view)
        return 0;
    v->hist_view = nv;
    return 1;
}

uint32_t vt_snapshot(int id, void *out, uint32_t capacity)
{
    vt_desc_t *v = vt_find(id);
    struct sys_screen_snapshot *hdr;
    struct sys_screen_cell *cells;
    uint32_t hist, live, stream, count, need, i, x;

    if (!v || !v->cells)
        return 0;
    hist = v->hist_count;
    live = v->rows > VT_TOP ? v->rows - VT_TOP : 0u;
    stream = hist + live;
    count = (stream + 1u) * v->cols;
    need = (uint32_t)sizeof(*hdr) +
           count * (uint32_t)sizeof(*cells);
    if (!out || capacity < need)
        return need;

    hdr = (struct sys_screen_snapshot *)out;
    hdr->magic = SCREEN_SNAPSHOT_MAGIC;
    hdr->version = SCREEN_SNAPSHOT_VERSION;
    hdr->cols = v->cols;
    hdr->rows = v->rows;
    hdr->history_rows = hist;
    hdr->stream_rows = stream;
    hdr->cursor_x = (uint32_t)v->cx;
    hdr->cursor_y = (uint32_t)v->cy; /* CONSOLE_TOP = 1 */
    hdr->sb_view = (uint32_t)(v->hist_view < 0 ? 0 : v->hist_view);
    hdr->cell_count = count;

    cells = (struct sys_screen_cell *)(hdr + 1);
    for (i = 0; i < hist; i++) {
        unsigned idx = (v->hist_start + i) % VT_HIST_LINES;
        for (x = 0; x < v->cols; x++) {
            vt_cell_t *sc = &v->hist[idx * v->cols + x];
            struct sys_screen_cell *dc = &cells[i * v->cols + x];
            dc->ch = sc->ch;
            dc->fg = sc->fg;
            dc->bg = sc->bg;
        }
    }
    for (i = 0; i < live; i++) {
        for (x = 0; x < v->cols; x++) {
            vt_cell_t *sc = &v->cells[(i + VT_TOP) * v->cols + x];
            struct sys_screen_cell *dc =
                &cells[(hist + i) * v->cols + x];
            dc->ch = sc->ch;
            dc->fg = sc->fg;
            dc->bg = sc->bg;
        }
    }
    for (x = 0; x < v->cols; x++) {
        vt_cell_t *sc = &v->cells[x];
        struct sys_screen_cell *dc = &cells[stream * v->cols + x];
        dc->ch = sc->ch;
        dc->fg = sc->fg;
        dc->bg = sc->bg;
    }
    return need;
}

void vt_screen_save(int id)
{
    vt_desc_t *v = vt_find(id);
    unsigned i, n;
    if (!v || !v->cells)
        return;
    n = v->cols * v->rows;
    if (!v->saved)
        v->saved = (vt_cell_t *)kmalloc((uint32_t)(n * sizeof(vt_cell_t)));
    if (!v->saved)
        return;
    for (i = 0; i < n; i++)
        v->saved[i] = v->cells[i];
    v->saved_valid = 1;
    v->saved_cx = v->cx;
    v->saved_cy = v->cy;
}

void vt_screen_restore(int id)
{
    vt_desc_t *v = vt_find(id);
    unsigned i, n;
    if (!v || !v->cells || !v->saved || !v->saved_valid)
        return;
    n = v->cols * v->rows;
    for (i = 0; i < n; i++)
        v->cells[i] = v->saved[i];
    v->cx = v->saved_cx;
    v->cy = v->saved_cy;
    v->hist_view = 0;
}
