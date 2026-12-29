/* programs/meteorit-viewer/main.c — полноценный просмотрщик изображений DeltaOS.
 *
 * Возможности:
 *   - PNG, JPEG, ICO, SVG через менеджер ресурсов/декодеры DeltaOS;
 *   - масштабирование (по окну, 1:1, шаги, колесо мыши), панорамирование
 *     перетаскиванием мышью, поворот на 90° и отражение по горизонтали;
 *   - обзор папки с папками и изображениями, открытие по пути, переход
 *     вверх, переход к предыдущему/следующему изображению;
 *   - слайд-шоу;
 *   - строка информации (размер, масштаб) и строка состояния;
 *   - горячие клавиши: Left/Right, Up/Down, 0, 1, Space, R, F, Enter,
 *     Backspace.
 *
 * Интерфейс построен на системной библиотеке виджетов meterorit-widgets. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"
#include "resources.h"

#include <string.h>

#define VW_TITLE    "Meteorit Viewer"
#define VW_ICON     "MyPictures.png"
#define VW_MIN_W    760
#define VW_MIN_H    540
#define VW_MAX_W    1120
#define VW_MAX_H    680

#define VW_MAX_FILES    128
#define VW_PATH_MAX     240
#define VW_NAME_MAX     72
#define VW_KEY_R        19   /* evdev KEY_R */
#define VW_KEY_F        33   /* evdev KEY_F */

enum {
    ID_TITLE = 1,
    ID_PATH,
    ID_OPEN,
    ID_UP,
    ID_PREV,
    ID_NEXT,
    ID_ZOOMOUT,
    ID_ZOOMIN,
    ID_FIT,
    ID_ONE,
    ID_ROTATE,
    ID_FLIP,
    ID_SLIDESHOW,
    ID_FLBL,
    ID_FILELIST,
    ID_OPEN_SEL,
    ID_INFO,
    ID_STATUS,
    ID_MAX
};

static MeteoritWindow *g_win;
static MeteoritDisplay *g_dpy;
static DGLContext *g_dgl;
static DGLFont *g_font;
static mg_canvas_t g_cv;
static mg_theme_t g_theme;
static mw_context_t g_ctx;
static mw_widget_t *g_w[ID_MAX];

static int g_win_w;
static int g_win_h;
static int g_running = 1;
static unsigned g_frame;
static int g_redraw = 1;

/* --- Текущее изображение ------------------------------------------------ */
static res_image_t g_img;
static int g_has_img;
static char g_path[VW_PATH_MAX];
static uint32_t g_file_size;
static int g_zoom_pct = 100;
static int g_fit_mode = 1;
static int g_rot;
static int g_flip;
static int g_pan_x;
static int g_pan_y;
static int g_drag;
static int g_drag_x;
static int g_drag_y;
static int g_slideshow;
static uint32_t g_slide_next_ms;

/* --- Обзор папки -------------------------------------------------------- */
static struct sys_dirent g_ents[VW_MAX_FILES];
static char g_dir_names[VW_MAX_FILES][VW_NAME_MAX];
static uint8_t g_dir_kind[VW_MAX_FILES];
static uint32_t g_dir_sizes[VW_MAX_FILES];
static mw_item_t g_dir_items[VW_MAX_FILES];
static int g_dir_count;
static int g_sel_file = -1;
static int g_cur_index = -1;
static char g_dir_path[VW_PATH_MAX];

/* --- Строковые помощники ------------------------------------------------ */
static int vw_len(const char *s)
{
    int n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static void vw_copy(char *dst, int cap, const char *src)
{
    int i = 0;
    if (!dst || cap <= 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void vw_app(char *dst, int cap, int *pos, const char *src)
{
    if (!dst || !pos || !src)
        return;
    while (*src && *pos + 1 < cap)
        dst[(*pos)++] = *src++;
    if (*pos < cap)
        dst[*pos] = '\0';
}

static void vw_app_uint(char *dst, int cap, int *pos, unsigned v)
{
    char tmp[16];
    unsigned n = 0u;
    if (!dst || !pos)
        return;
    if (v == 0u) {
        tmp[n++] = '0';
    } else {
        while (v && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0u) {
        if (*pos + 1 >= cap)
            break;
        dst[(*pos)++] = tmp[--n];
    }
    if (*pos < cap)
        dst[*pos] = '\0';
}

static int vw_same(const char *a, const char *b)
{
    int i = 0;
    if (!a)
        a = "";
    if (!b)
        b = "";
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        i++;
    }
    return a[i] == b[i];
}

static int vw_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void vw_trim(char *s)
{
    int a = 0, b, i;
    if (!s)
        return;
    b = vw_len(s);
    while (a < b && vw_space(s[a]))
        a++;
    while (b > a && vw_space(s[b - 1]))
        b--;
    for (i = 0; i < b - a; i++)
        s[i] = s[a + i];
    s[b - a] = '\0';
}

static char vw_lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

static int vw_starts(const char *s, const char *pref)
{
    int i = 0;
    if (!s || !pref)
        return 0;
    while (pref[i]) {
        if (s[i] != pref[i])
            return 0;
        i++;
    }
    return 1;
}

static int vw_ends_ci(const char *s, const char *suf)
{
    int a = vw_len(s), b = vw_len(suf), i;
    if (b > a)
        return 0;
    for (i = 0; i < b; i++)
        if (vw_lower(s[a - b + i]) != vw_lower(suf[i]))
            return 0;
    return 1;
}

static void vw_basename(const char *path, char *out, int cap)
{
    int i, last = -1;
    if (!out || cap <= 0)
        return;
    if (!path) {
        out[0] = '\0';
        return;
    }
    for (i = 0; path[i]; i++)
        if (path[i] == '/')
            last = i;
    vw_copy(out, cap, path + last + 1);
    if (!out[0])
        vw_copy(out, cap, path);
}

static void vw_dirname(const char *path, char *out, int cap)
{
    int n, i;
    if (!out || cap <= 0)
        return;
    if (!path || !path[0]) {
        vw_copy(out, cap, "/");
        return;
    }
    n = vw_len(path);
    while (n > 1 && path[n - 1] == '/')
        n--;
    i = n - 1;
    while (i >= 0 && path[i] != '/')
        i--;
    if (i < 0) {
        vw_copy(out, cap, ".");
        return;
    }
    if (i == 0) {
        vw_copy(out, cap, "/");
        return;
    }
    if (i >= cap)
        i = cap - 1;
    for (n = 0; n < i; n++)
        out[n] = path[n];
    out[n] = '\0';
}

static void vw_join(const char *dir, const char *name, char *out, int cap)
{
    int pos = 0;
    if (!out || cap <= 0)
        return;
    if (!name || !name[0]) {
        vw_copy(out, cap, dir ? dir : "/");
        return;
    }
    if (name[0] == '/') {
        vw_copy(out, cap, name);
        return;
    }
    if (!dir || !dir[0])
        dir = "/";
    vw_copy(out, cap, dir);
    pos = vw_len(out);
    if (pos > 0 && out[pos - 1] != '/' && pos + 1 < cap) {
        out[pos++] = '/';
        out[pos] = '\0';
    }
    vw_app(out, cap, &pos, name);
}

static void vw_format_size(uint32_t size, char *out, int cap)
{
    int pos = 0;
    if (!out || cap <= 0)
        return;
    out[0] = '\0';
    if (size >= 1024u * 1024u) {
        vw_app_uint(out, cap, &pos, size / (1024u * 1024u));
        vw_app(out, cap, &pos, " МБ");
    } else if (size >= 1024u) {
        vw_app_uint(out, cap, &pos, size / 1024u);
        vw_app(out, cap, &pos, " КБ");
    } else {
        vw_app_uint(out, cap, &pos, size);
        vw_app(out, cap, &pos, " Б");
    }
}

static int vw_is_image_name(const char *name)
{
    return vw_ends_ci(name, ".png") || vw_ends_ci(name, ".jpg") ||
           vw_ends_ci(name, ".jpeg") || vw_ends_ci(name, ".ico") ||
           vw_ends_ci(name, ".svg");
}

static int vw_name_eq(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && b[i]) {
        if (vw_lower(a[i]) != vw_lower(b[i]))
            return 0;
        i++;
    }
    return a[i] == b[i];
}

/* --- Интерфейс ---------------------------------------------------------- */
static mw_widget_t *vw_add(mw_type_t type, int id, int x, int y, int w, int h)
{
    mw_widget_t *p = mw_add(&g_ctx, type, id, x, y, w, h);
    if (id > 0 && id < ID_MAX)
        g_w[id] = p;
    return p;
}

static void vw_set_text_widget(int id, const char *text)
{
    mw_widget_t *w = (id > 0 && id < ID_MAX) ? g_w[id] : 0;
    if (!w)
        return;
    if (vw_same(w->text, text))
        return;
    mw_set_text(w, text ? text : "");
    g_redraw = 1;
}

static void vw_status(const char *text)
{
    vw_set_text_widget(ID_STATUS, text ? text : "");
}

static void vw_set_rect(int id, int x, int y, int w, int h)
{
    mw_widget_t *p = (id > 0 && id < ID_MAX) ? g_w[id] : 0;
    if (!p)
        return;
    p->rect.x = x;
    p->rect.y = y;
    p->rect.w = w;
    p->rect.h = h;
}

static void vw_layout(void)
{
    int w = g_win_w;
    int h = g_win_h;
    int rx, rw, content_bottom;
    if (w < 32)
        w = 32;
    if (h < 32)
        h = 32;
    vw_set_rect(ID_TITLE, 16, 4, w - 32, 22);
    vw_set_rect(ID_PATH, 16, 30, w - 168, 26);
    vw_set_rect(ID_OPEN, w - 146, 30, 72, 26);
    vw_set_rect(ID_UP, w - 68, 30, 52, 26);

    vw_set_rect(ID_PREV, 16, 62, 62, 28);
    vw_set_rect(ID_NEXT, 84, 62, 62, 28);
    vw_set_rect(ID_ZOOMOUT, 152, 62, 36, 28);
    vw_set_rect(ID_ZOOMIN, 194, 62, 36, 28);
    vw_set_rect(ID_FIT, 236, 62, 72, 28);
    vw_set_rect(ID_ONE, 314, 62, 48, 28);
    vw_set_rect(ID_ROTATE, 368, 62, 84, 28);
    vw_set_rect(ID_FLIP, 458, 62, 70, 28);
    vw_set_rect(ID_SLIDESHOW, 534, 62, 104, 28);

    rx = w - 252;
    rw = 236;
    content_bottom = h - 62;
    vw_set_rect(ID_FLBL, rx, 100, rw, 16);
    vw_set_rect(ID_FILELIST, rx, 118, rw, content_bottom - 118 - 32);
    vw_set_rect(ID_OPEN_SEL, rx, content_bottom - 28, rw, 26);
    vw_set_rect(ID_INFO, 16, h - 54, w - 32, 20);
    vw_set_rect(ID_STATUS, 16, h - 30, w - 32, 22);
}

static void vw_viewport(int *x, int *y, int *w, int *h)
{
    int rx = g_win_w - 252;
    int vw = rx - 28;
    int vh = g_win_h - 162;
    if (vw < 32)
        vw = 32;
    if (vh < 32)
        vh = 32;
    *x = 16;
    *y = 100;
    *w = vw;
    *h = vh;
}

static void vw_display_size(int *dw, int *dh)
{
    int sw, sh;
    if (!g_has_img || g_img.width <= 0 || g_img.height <= 0) {
        *dw = 0;
        *dh = 0;
        return;
    }
    sw = (int)((int64_t)g_img.width * g_zoom_pct / 100);
    sh = (int)((int64_t)g_img.height * g_zoom_pct / 100);
    if (sw < 1)
        sw = 1;
    if (sh < 1)
        sh = 1;
    if (g_rot & 1) {
        *dw = sh;
        *dh = sw;
    } else {
        *dw = sw;
        *dh = sh;
    }
}

static void vw_clamp_pan(void)
{
    int vx, vy, vw, vh, dw, dh, max;
    if (!g_has_img) {
        g_pan_x = 0;
        g_pan_y = 0;
        return;
    }
    vw_viewport(&vx, &vy, &vw, &vh);
    vw_display_size(&dw, &dh);
    if (dw <= vw) {
        g_pan_x = 0;
    } else {
        max = (dw - vw) / 2;
        if (max < 0)
            max = 0;
        if (g_pan_x < -max)
            g_pan_x = -max;
        if (g_pan_x > max)
            g_pan_x = max;
    }
    if (dh <= vh) {
        g_pan_y = 0;
    } else {
        max = (dh - vh) / 2;
        if (max < 0)
            max = 0;
        if (g_pan_y < -max)
            g_pan_y = -max;
        if (g_pan_y > max)
            g_pan_y = max;
    }
}

static void vw_compute_fit(void)
{
    int bw, bh, vx, vy, vw, vh, aw, ah, zw, zh, z;
    if (!g_has_img || g_img.width <= 0 || g_img.height <= 0)
        return;
    if (g_rot & 1) {
        bw = g_img.height;
        bh = g_img.width;
    } else {
        bw = g_img.width;
        bh = g_img.height;
    }
    vw_viewport(&vx, &vy, &vw, &vh);
    aw = vw - 16;
    ah = vh - 16;
    if (aw < 16)
        aw = vw > 0 ? vw : 1;
    if (ah < 16)
        ah = vh > 0 ? vh : 1;
    zw = (aw * 100) / (bw > 0 ? bw : 1);
    zh = (ah * 100) / (bh > 0 ? bh : 1);
    z = zw < zh ? zw : zh;
    if (z > 800)
        z = 800;
    if (z < 5)
        z = 5;
    g_zoom_pct = z;
}

static void vw_update_info(void)
{
    char msg[128];
    int pos = 0;
    if (!g_has_img) {
        vw_set_text_widget(ID_INFO, "Нет изображения");
        return;
    }
    msg[0] = '\0';
    {
        char base[56], size[32];
        vw_basename(g_path, base, (int)sizeof(base));
        vw_format_size(g_file_size, size, (int)sizeof(size));
        vw_app(msg, (int)sizeof(msg), &pos, base);
        vw_app(msg, (int)sizeof(msg), &pos, " | ");
        vw_app_uint(msg, (int)sizeof(msg), &pos, (unsigned)g_img.width);
        vw_app(msg, (int)sizeof(msg), &pos, "x");
        vw_app_uint(msg, (int)sizeof(msg), &pos, (unsigned)g_img.height);
        vw_app(msg, (int)sizeof(msg), &pos, " | ");
        vw_app_uint(msg, (int)sizeof(msg), &pos, (unsigned)g_zoom_pct);
        vw_app(msg, (int)sizeof(msg), &pos, "%");
        if (g_fit_mode)
            vw_app(msg, (int)sizeof(msg), &pos, " (окно)");
        if (g_slideshow)
            vw_app(msg, (int)sizeof(msg), &pos, " | слайд-шоу");
        vw_app(msg, (int)sizeof(msg), &pos, " | ");
        vw_app(msg, (int)sizeof(msg), &pos, size);
    }
    vw_set_text_widget(ID_INFO, msg);
}

static void vw_update_slide_btn(void)
{
    vw_set_text_widget(ID_SLIDESHOW, g_slideshow ? "Стоп" : "Слайд-шоу");
}

/* --- Обзор папки -------------------------------------------------------- */
static void vw_dir_items_sync(void)
{
    int i;
    for (i = 0; i < g_dir_count; i++) {
        char label[56], detail[40];
        int pos = 0;
        vw_copy(label, (int)sizeof(label), g_dir_names[i]);
        pos = vw_len(label);
        if (g_dir_kind[i] && pos + 1 < (int)sizeof(label)) {
            label[pos++] = '/';
            label[pos] = '\0';
        }
        if (g_dir_kind[i])
            vw_copy(detail, (int)sizeof(detail), "папка");
        else
            vw_format_size(g_dir_sizes[i], detail, (int)sizeof(detail));
        mw_item_init(&g_dir_items[i], label, detail, 0);
    }
    if (g_w[ID_FILELIST]) {
        mw_set_items(g_w[ID_FILELIST], g_dir_items, g_dir_count, VW_MAX_FILES);
        if (g_sel_file >= 0 && g_sel_file < g_dir_count)
            g_w[ID_FILELIST]->selected = g_sel_file;
        else
            g_w[ID_FILELIST]->selected = -1;
        mw_clear_changed(g_w[ID_FILELIST]);
    }
    g_redraw = 1;
}

static int vw_name_cmp(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && b[i]) {
        char ca = vw_lower(a[i]), cb = vw_lower(b[i]);
        if (ca != cb)
            return (unsigned char)ca < (unsigned char)cb ? -1 : 1;
        i++;
    }
    if (a[i] == b[i])
        return 0;
    return a[i] ? 1 : -1;
}

static void vw_load_dir(const char *path)
{
    char cand[VW_PATH_MAX], alt[VW_PATH_MAX];
    unsigned size = 0;
    int is_dir = 0, n, i, j, count = 0;
    char msg[160];
    int pos = 0;

    vw_copy(cand, (int)sizeof(cand), path ? path : "");
    vw_trim(cand);
    if (!cand[0])
        vw_copy(cand, (int)sizeof(cand), "/");
    if (!fs_stat(cand, &size, &is_dir)) {
        if (cand[0] != '/') {
            vw_join(g_dir_path[0] ? g_dir_path : "/system/resources/icons",
                    cand, alt, (int)sizeof(alt));
            if (fs_stat(alt, &size, &is_dir))
                vw_copy(cand, (int)sizeof(cand), alt);
            else {
                vw_status("Папка не найдена");
                return;
            }
        } else {
            vw_status("Папка не найдена");
            return;
        }
    }
    if (!is_dir) {
        vw_dirname(cand, alt, (int)sizeof(alt));
        vw_copy(cand, (int)sizeof(cand), alt);
    }
    n = delta_read_dir(cand, g_ents, VW_MAX_FILES);
    if (n < 0) {
        vw_status("Не удалось открыть папку");
        return;
    }
    if (n > VW_MAX_FILES)
        n = VW_MAX_FILES;
    for (i = 0; i < n && count < VW_MAX_FILES; i++) {
        const char *nm = g_ents[i].name;
        if (!nm[0] || nm[0] == '.')
            continue;
        if (!g_ents[i].is_dir && !vw_is_image_name(nm))
            continue;
        vw_copy(g_dir_names[count], VW_NAME_MAX, nm);
        g_dir_kind[count] = g_ents[i].is_dir ? 1u : 0u;
        g_dir_sizes[count] = g_ents[i].size;
        count++;
    }
    for (i = 1; i < count; i++) {
        char key[VW_NAME_MAX];
        uint8_t key_dir = g_dir_kind[i];
        uint32_t key_size = g_dir_sizes[i];
        int cmp;
        vw_copy(key, (int)sizeof(key), g_dir_names[i]);
        j = i - 1;
        while (j >= 0) {
            if (g_dir_kind[j] > key_dir)
                cmp = -1;
            else if (g_dir_kind[j] < key_dir)
                cmp = 1;
            else
                cmp = vw_name_cmp(g_dir_names[j], key);
            if (cmp <= 0)
                break;
            vw_copy(g_dir_names[j + 1], VW_NAME_MAX, g_dir_names[j]);
            g_dir_kind[j + 1] = g_dir_kind[j];
            g_dir_sizes[j + 1] = g_dir_sizes[j];
            j--;
        }
        vw_copy(g_dir_names[j + 1], VW_NAME_MAX, key);
        g_dir_kind[j + 1] = key_dir;
        g_dir_sizes[j + 1] = key_size;
    }
    g_dir_count = count;
    g_sel_file = -1;
    g_cur_index = -1;
    vw_copy(g_dir_path, (int)sizeof(g_dir_path), cand);
    if (g_w[ID_PATH]) {
        mw_set_text(g_w[ID_PATH], g_dir_path);
        mw_clear_changed(g_w[ID_PATH]);
    }
    vw_dir_items_sync();
    msg[0] = '\0';
    vw_app(msg, (int)sizeof(msg), &pos, "Папка: ");
    vw_app(msg, (int)sizeof(msg), &pos, g_dir_path);
    vw_status(msg);
}

static int vw_find_entry(const char *base)
{
    int i;
    for (i = 0; i < g_dir_count; i++) {
        if (!g_dir_kind[i] && vw_name_eq(g_dir_names[i], base))
            return i;
    }
    return -1;
}

static int vw_find_demo(void)
{
    int i;
    for (i = 0; i < g_dir_count; i++) {
        if (!g_dir_kind[i] && vw_name_eq(g_dir_names[i], "demo.jpg"))
            return i;
    }
    return -1;
}

static int vw_first_image(void)
{
    int i;
    for (i = 0; i < g_dir_count; i++) {
        if (!g_dir_kind[i])
            return i;
    }
    return -1;
}

static void vw_select_list_index(int idx)
{
    g_sel_file = idx;
    if (g_w[ID_FILELIST]) {
        g_w[ID_FILELIST]->selected = idx;
        mw_clear_changed(g_w[ID_FILELIST]);
    }
    g_redraw = 1;
}

static int vw_load_image(const char *path)
{
    res_image_t tmp;
    unsigned size = 0;
    int is_dir = 0;
    char base[56], msg[128];
    int pos = 0;

    if (!fs_stat(path, &size, &is_dir) || is_dir) {
        vw_status("Файл не найден");
        return 0;
    }
    memset(&tmp, 0, sizeof(tmp));
    if (!res_load_image(path, &tmp) || tmp.width <= 0 ||
        tmp.height <= 0 || !tmp.pixels) {
        res_free_image(&tmp);
        vw_status("Не удалось открыть изображение");
        return 0;
    }
    if (g_has_img)
        res_free_image(&g_img);
    g_img = tmp;
    g_has_img = 1;
    vw_copy(g_path, (int)sizeof(g_path), path);
    g_file_size = size;
    g_rot = 0;
    g_flip = 0;
    g_fit_mode = 1;
    g_pan_x = 0;
    g_pan_y = 0;
    vw_compute_fit();
    vw_update_info();
    vw_basename(path, base, (int)sizeof(base));
    msg[0] = '\0';
    vw_app(msg, (int)sizeof(msg), &pos, "Открыто: ");
    vw_app(msg, (int)sizeof(msg), &pos, base);
    vw_status(msg);
    if (g_slideshow)
        g_slide_next_ms = delta_uptime_ms() + 3000u;
    g_redraw = 1;
    return 1;
}

static int vw_open_entry(int idx)
{
    char path[VW_PATH_MAX];
    if (idx < 0 || idx >= g_dir_count)
        return 0;
    vw_join(g_dir_path, g_dir_names[idx], path, (int)sizeof(path));
    if (g_dir_kind[idx]) {
        vw_load_dir(path);
        return 0;
    }
    if (!vw_load_image(path))
        return 0;
    g_cur_index = idx;
    vw_select_list_index(idx);
    if (g_w[ID_PATH]) {
        mw_set_text(g_w[ID_PATH], g_path);
        mw_clear_changed(g_w[ID_PATH]);
    }
    return 1;
}

static void vw_sync_list_selection(void)
{
    char base[56];
    int idx;
    if (!g_has_img)
        return;
    vw_basename(g_path, base, (int)sizeof(base));
    idx = vw_find_entry(base);
    if (idx >= 0) {
        g_cur_index = idx;
        vw_select_list_index(idx);
    } else {
        g_cur_index = -1;
    }
}

static int vw_handle_path(const char *input, int open_first_dir)
{
    char p[VW_PATH_MAX], cand[VW_PATH_MAX], alt[VW_PATH_MAX];
    unsigned size = 0;
    int is_dir = 0;

    vw_copy(p, (int)sizeof(p), input ? input : "");
    vw_trim(p);
    if (vw_starts(p, "file://"))
        vw_copy(p, (int)sizeof(p), p + 7);
    if (!p[0]) {
        vw_status("Укажите путь");
        return 0;
    }
    vw_copy(cand, (int)sizeof(cand), p);
    if (!fs_stat(cand, &size, &is_dir)) {
        if (cand[0] != '/') {
            vw_join(g_dir_path[0] ? g_dir_path : "/system/resources/icons",
                    cand, alt, (int)sizeof(alt));
            if (fs_stat(alt, &size, &is_dir))
                vw_copy(cand, (int)sizeof(cand), alt);
            else {
                vw_status("Файл или папка не найдены");
                return 0;
            }
        } else {
            vw_status("Файл или папка не найдены");
            return 0;
        }
    }
    if (is_dir) {
        int first;
        vw_load_dir(cand);
        first = vw_first_image();
        if (open_first_dir && first >= 0)
            return vw_open_entry(first);
        return 1;
    }
    {
        char dir[VW_PATH_MAX], base[56];
        int ok, idx;
        vw_dirname(cand, dir, (int)sizeof(dir));
        vw_basename(cand, base, (int)sizeof(base));
        ok = vw_load_image(cand);
        vw_load_dir(dir);
        idx = vw_find_entry(base);
        if (ok) {
            if (idx >= 0) {
                g_cur_index = idx;
                vw_select_list_index(idx);
            }
            if (g_w[ID_PATH]) {
                mw_set_text(g_w[ID_PATH], g_path);
                mw_clear_changed(g_w[ID_PATH]);
            }
            {
                char msg[128];
                int pos = 0;
                msg[0] = '\0';
                vw_app(msg, (int)sizeof(msg), &pos, "Открыто: ");
                vw_app(msg, (int)sizeof(msg), &pos, base);
                vw_status(msg);
            }
        }
        return ok;
    }
}

static void vw_dir_go(void)
{
    char path[VW_PATH_MAX];
    if (!g_w[ID_PATH])
        return;
    vw_copy(path, (int)sizeof(path), g_w[ID_PATH]->text);
    vw_trim(path);
    if (!path[0]) {
        vw_status("Введите путь");
        return;
    }
    (void)vw_handle_path(path, 0);
}

static void vw_dir_up(void)
{
    char parent[VW_PATH_MAX];
    if (!g_dir_path[0] || vw_same(g_dir_path, "/")) {
        vw_status("Корневая папка");
        return;
    }
    vw_dirname(g_dir_path, parent, (int)sizeof(parent));
    vw_load_dir(parent);
}

static void vw_open_selected(void)
{
    if (g_sel_file < 0 || g_sel_file >= g_dir_count) {
        vw_status("Выберите файл или папку");
        return;
    }
    (void)vw_open_entry(g_sel_file);
}

static void vw_nav_step(int dir)
{
    int n = g_dir_count;
    int base = g_cur_index >= 0 ? g_cur_index : g_sel_file;
    int step;
    if (n <= 0) {
        vw_status("Папка пуста");
        return;
    }
    for (step = 1; step <= n; step++) {
        int j;
        if (dir > 0)
            j = base < 0 ? step - 1 : (base + step) % n;
        else
            j = base < 0 ? n - step : (base - step + n * 2) % n;
        if (j >= 0 && j < n && !g_dir_kind[j]) {
            if (vw_open_entry(j))
                return;
            base = j;
        }
    }
    vw_status("В папке нет изображений");
}

static void vw_set_zoom(int z)
{
    int old;
    if (!g_has_img)
        return;
    if (z < 5)
        z = 5;
    if (z > 800)
        z = 800;
    old = g_zoom_pct;
    g_fit_mode = 0;
    g_zoom_pct = z;
    if (old > 0) {
        g_pan_x = (int)((int64_t)g_pan_x * z / old);
        g_pan_y = (int)((int64_t)g_pan_y * z / old);
    }
    vw_clamp_pan();
    vw_update_info();
    g_redraw = 1;
}

static void vw_zoom_step(int dir)
{
    int z;
    if (!g_has_img)
        return;
    if (dir > 0) {
        z = g_zoom_pct * 125 / 100;
        if (z <= g_zoom_pct)
            z = g_zoom_pct + 1;
    } else {
        z = g_zoom_pct * 75 / 100;
        if (z >= g_zoom_pct && g_zoom_pct > 5)
            z = g_zoom_pct - 1;
        if (z < 5)
            z = 5;
    }
    vw_set_zoom(z);
}

static void vw_fit_now(void)
{
    if (!g_has_img)
        return;
    g_fit_mode = 1;
    g_pan_x = 0;
    g_pan_y = 0;
    vw_compute_fit();
    vw_clamp_pan();
    vw_update_info();
    g_redraw = 1;
}

static void vw_rotate(void)
{
    if (!g_has_img)
        return;
    g_rot = (g_rot + 1) & 3;
    g_pan_x = 0;
    g_pan_y = 0;
    if (g_fit_mode)
        vw_compute_fit();
    vw_clamp_pan();
    vw_update_info();
    g_redraw = 1;
}

static void vw_flip(void)
{
    if (!g_has_img)
        return;
    g_flip = !g_flip;
    g_redraw = 1;
}

static void vw_toggle_slideshow(void)
{
    if (g_dir_count <= 0) {
        vw_status("Нет изображений для слайд-шоу");
        return;
    }
    g_slideshow = !g_slideshow;
    if (g_slideshow) {
        g_slide_next_ms = delta_uptime_ms() + 3000u;
        vw_status("Слайд-шоу включено");
    } else {
        vw_status("Слайд-шоу выключено");
    }
    vw_update_slide_btn();
    vw_update_info();
    g_redraw = 1;
}

static void vw_poll_slideshow(void)
{
    uint32_t now;
    if (!g_slideshow)
        return;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_slide_next_ms) < 0)
        return;
    g_slide_next_ms = now + 3000u;
    vw_nav_step(1);
}

static void vw_sync_widget(mw_widget_t *w)
{
    if (!w)
        return;
    switch (w->id) {
    case ID_OPEN:
        if (w->changed & MW_CH_CLICK)
            vw_dir_go();
        break;
    case ID_UP:
        if (w->changed & MW_CH_CLICK)
            vw_dir_up();
        break;
    case ID_PREV:
        if (w->changed & MW_CH_CLICK)
            vw_nav_step(-1);
        break;
    case ID_NEXT:
        if (w->changed & MW_CH_CLICK)
            vw_nav_step(1);
        break;
    case ID_ZOOMOUT:
        if (w->changed & MW_CH_CLICK)
            vw_zoom_step(-1);
        break;
    case ID_ZOOMIN:
        if (w->changed & MW_CH_CLICK)
            vw_zoom_step(1);
        break;
    case ID_FIT:
        if (w->changed & MW_CH_CLICK)
            vw_fit_now();
        break;
    case ID_ONE:
        if (w->changed & MW_CH_CLICK)
            vw_set_zoom(100);
        break;
    case ID_ROTATE:
        if (w->changed & MW_CH_CLICK)
            vw_rotate();
        break;
    case ID_FLIP:
        if (w->changed & MW_CH_CLICK)
            vw_flip();
        break;
    case ID_SLIDESHOW:
        if (w->changed & MW_CH_CLICK)
            vw_toggle_slideshow();
        break;
    case ID_FILELIST:
        if (w->changed & MW_CH_SELECT)
            g_sel_file = w->selected;
        break;
    case ID_OPEN_SEL:
        if (w->changed & MW_CH_CLICK)
            vw_open_selected();
        break;
    default:
        break;
    }
    mw_clear_changed(w);
    g_redraw = 1;
}

static void vw_handle_input(const mw_input_t *in)
{
    mw_widget_t *ch;
    if (!in)
        return;
    if (in->type == MW_EV_KEY) {
        int focus_edit = (g_ctx.focus && g_ctx.focus->type == MW_EDIT);
        int focus_list = (g_ctx.focus &&
                          (g_ctx.focus->type == MW_LISTBOX ||
                           g_ctx.focus->type == MW_LISTVIEW ||
                           g_ctx.focus->type == MW_TREEVIEW));
        if (focus_edit && g_ctx.focus->id == ID_PATH &&
            in->key == MW_KEY_ENTER) {
            vw_dir_go();
            return;
        }
        if (!focus_edit) {
            if (in->key == MW_KEY_LEFT) {
                vw_nav_step(-1);
                return;
            }
            if (in->key == MW_KEY_RIGHT) {
                vw_nav_step(1);
                return;
            }
            if (!focus_list && in->key == MW_KEY_UP) {
                vw_zoom_step(1);
                return;
            }
            if (!focus_list && in->key == MW_KEY_DOWN) {
                vw_zoom_step(-1);
                return;
            }
            if (in->key == MW_KEY_SPACE) {
                vw_toggle_slideshow();
                return;
            }
            if (in->key == MW_KEY_0) {
                vw_fit_now();
                return;
            }
            if (in->key == MW_KEY_1) {
                vw_set_zoom(100);
                return;
            }
            if (in->key == VW_KEY_R) {
                vw_rotate();
                return;
            }
            if (in->key == VW_KEY_F) {
                vw_flip();
                return;
            }
            if (!focus_list && in->key == MW_KEY_BACKSPACE) {
                vw_dir_up();
                return;
            }
            if (in->key == MW_KEY_ENTER && focus_list &&
                g_ctx.focus->id == ID_FILELIST) {
                vw_open_selected();
                return;
            }
        }
    }
    ch = mw_ctx_event(&g_ctx, in);
    if (ch)
        vw_sync_widget(ch);
    g_redraw = 1;
}

static int vw_in_viewport(int x, int y)
{
    int vx, vy, vw, vh;
    vw_viewport(&vx, &vy, &vw, &vh);
    return mg_rect_contains(vx, vy, vw, vh, x, y);
}

static void vw_event(const MeteoritEvent *ev)
{
    mw_input_t in;
    if (!ev)
        return;
    memset(&in, 0, sizeof(in));
    if (ev->type == METEORIT_EVENT_MOUSE_MOVE) {
        if (g_drag) {
            g_pan_x += ev->x - g_drag_x;
            g_pan_y += ev->y - g_drag_y;
            g_drag_x = ev->x;
            g_drag_y = ev->y;
            vw_clamp_pan();
            g_redraw = 1;
            return;
        }
        in.type = MW_EV_MOVE;
        in.x = ev->x;
        in.y = ev->y;
    } else if (ev->type == METEORIT_EVENT_MOUSE_BUTTON) {
        if (ev->button != 0 && ev->button != 1)
            return;
        if (ev->pressed && vw_in_viewport(ev->x, ev->y)) {
            g_drag = 1;
            g_drag_x = ev->x;
            g_drag_y = ev->y;
            return;
        }
        if (!ev->pressed && g_drag) {
            g_drag = 0;
            g_redraw = 1;
            return;
        }
        if (g_drag)
            return;
        in.type = ev->pressed ? MW_EV_DOWN : MW_EV_UP;
        in.x = ev->x;
        in.y = ev->y;
        in.button = ev->button;
    } else if (ev->type == METEORIT_EVENT_MOUSE_WHEEL) {
        if (vw_in_viewport(ev->x, ev->y)) {
            vw_zoom_step(ev->wheel > 0 ? 1 : -1);
            return;
        }
        in.type = MW_EV_WHEEL;
        in.x = ev->x;
        in.y = ev->y;
        in.wheel = ev->wheel > 0 ? 1 : -1;
    } else if (ev->type == METEORIT_EVENT_KEY) {
        if (!ev->pressed)
            return;
        in.type = MW_EV_KEY;
        in.key = ev->key;
        in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint ? ev->codepoint
                                     : (uint32_t)(unsigned char)ev->text[0];
        in.mods = ev->mods;
    } else {
        return;
    }
    vw_handle_input(&in);
}

/* --- Поверхность окна ---------------------------------------------------- */
static int vw_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    if (!g_win || !g_dgl)
        return -1;
    s = meteorit_window_surface(g_win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    if (g_cv.pixels == s->pixels && g_cv.width == s->width &&
        g_cv.height == s->height && g_cv.pitch == s->pitch &&
        g_cv.format == s->format)
        return 0;
    memset(&ds, 0, sizeof(ds));
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    (void)dglAttachSurface(g_dgl, &ds, 0);
    dglMakeCurrent(g_dgl);
    mg_canvas_set_context(&g_cv, g_dgl, g_font, s->pixels,
                          s->width, s->height, s->pitch, s->format);
    g_win_w = s->width;
    g_win_h = s->height;
    mg_prepare_2d(g_dgl, s->width, s->height);
    return 0;
}

/* --- Отрисовка изображения ---------------------------------------------- */
static void vw_put_pixel(int x, int y, uint32_t rgb)
{
    uint32_t *row;
    if (!g_cv.pixels || x < 0 || y < 0 || x >= g_cv.width || y >= g_cv.height)
        return;
    row = (uint32_t *)((unsigned char *)g_cv.pixels +
                       (uint64_t)(unsigned)y * g_cv.pitch);
    row[x] = mg_pack_rgb(g_cv.format, rgb & 0x00FFFFFFu);
}

static void vw_draw_viewport(void)
{
    int vx, vy, vw, vh;
    int dw, dh, sw, sh, ix, iy, x0, y0, x1, y1, x, y;
    if (!g_cv.pixels || g_win_w <= 0 || g_win_h <= 0)
        return;
    vw_viewport(&vx, &vy, &vw, &vh);
    mg_fill_rect(&g_cv, vx - 1, vy - 1, vw + 2, vh + 2, 0xFF808080u);
    mg_fill_rect(&g_cv, vx, vy, vw, vh, 0xFF1E1E1Eu);
    if (!g_has_img || !g_img.pixels || g_img.width <= 0 ||
        g_img.height <= 0) {
        (void)mg_draw_text(&g_cv, vx + 12, vy + 12,
                           "Нет изображения — выберите файл в списке справа",
                           0xFFE0E0E0u, 0xFF1E1E1Eu, 64);
        return;
    }
    vw_display_size(&dw, &dh);
    sw = (int)((int64_t)g_img.width * g_zoom_pct / 100);
    sh = (int)((int64_t)g_img.height * g_zoom_pct / 100);
    if (sw < 1)
        sw = 1;
    if (sh < 1)
        sh = 1;
    ix = vx + (vw - dw) / 2 + g_pan_x;
    iy = vy + (vh - dh) / 2 + g_pan_y;
    x0 = ix < vx ? vx : ix;
    y0 = iy < vy ? vy : iy;
    x1 = ix + dw > vx + vw ? vx + vw : ix + dw;
    y1 = iy + dh > vy + vh ? vy + vh : iy + dh;
    if (x1 <= x0 || y1 <= y0) {
        mg_fill_rect(&g_cv, vx, vy, vw, vh, 0xFF1E1E1Eu);
        return;
    }
    for (y = y0; y < y1; y++) {
        int ry = y - iy;
        for (x = x0; x < x1; x++) {
            int rx = x - ix;
            int ux, uy, sx, sy;
            uint32_t src, sa, sr, sg, sb, br, bg, bb, rgb;
            switch (g_rot & 3) {
            case 0:
                ux = rx;
                uy = ry;
                break;
            case 1:
                ux = ry;
                uy = sh - 1 - rx;
                break;
            case 2:
                ux = sw - 1 - rx;
                uy = sh - 1 - ry;
                break;
            default:
                ux = sw - 1 - ry;
                uy = rx;
                break;
            }
            if (g_flip)
                ux = sw - 1 - ux;
            if (ux < 0)
                ux = 0;
            else if (ux >= sw)
                ux = sw - 1;
            if (uy < 0)
                uy = 0;
            else if (uy >= sh)
                uy = sh - 1;
            sx = (int)((int64_t)ux * g_img.width / sw);
            sy = (int)((int64_t)uy * g_img.height / sh);
            if (sx < 0)
                sx = 0;
            else if (sx >= g_img.width)
                sx = g_img.width - 1;
            if (sy < 0)
                sy = 0;
            else if (sy >= g_img.height)
                sy = g_img.height - 1;
            if (((x / 16) + (y / 16)) & 1) {
                br = 0x2Au;
                bg = 0x2Au;
                bb = 0x2Au;
            } else {
                br = 0x3Au;
                bg = 0x3Au;
                bb = 0x3Au;
            }
            rgb = ((uint32_t)br << 16) | ((uint32_t)bg << 8) | bb;
            src = g_img.pixels[(unsigned)sy * (unsigned)g_img.width +
                               (unsigned)sx];
            sa = (src >> 24) & 255u;
            if (sa == 255u) {
                rgb = src & 0x00FFFFFFu;
            } else if (sa != 0u) {
                unsigned ia = 255u - sa;
                sr = (src >> 16) & 255u;
                sg = (src >> 8) & 255u;
                sb = src & 255u;
                br = (sr * sa + br * ia) / 255u;
                bg = (sg * sa + bg * ia) / 255u;
                bb = (sb * sa + bb * ia) / 255u;
                rgb = (br << 16) | (bg << 8) | bb;
            }
            vw_put_pixel(x, y, rgb);
        }
    }
}

/* --- Создание интерфейса и разбор аргументов ----------------------------- */
static void vw_create_ui(void)
{
    mw_widget_t *p;

    p = vw_add(MW_STATIC, ID_TITLE, 16, 4, 700, 22);
    mw_set_text(p, "Meteorit Viewer — просмотр изображений");

    p = vw_add(MW_EDIT, ID_PATH, 16, 30, 500, 26);
    mw_set_text(p, "/system/resources/icons");
    mw_clear_changed(p);
    p = vw_add(MW_BUTTON, ID_OPEN, 0, 30, 72, 26);
    mw_set_text(p, "Открыть");
    p = vw_add(MW_BUTTON, ID_UP, 0, 30, 52, 26);
    mw_set_text(p, "Вверх");

    p = vw_add(MW_BUTTON, ID_PREV, 0, 62, 62, 28);
    mw_set_text(p, "Назад");
    p = vw_add(MW_BUTTON, ID_NEXT, 0, 62, 62, 28);
    mw_set_text(p, "Вперёд");
    p = vw_add(MW_BUTTON, ID_ZOOMOUT, 0, 62, 36, 28);
    mw_set_text(p, "-");
    p = vw_add(MW_BUTTON, ID_ZOOMIN, 0, 62, 36, 28);
    mw_set_text(p, "+");
    p = vw_add(MW_BUTTON, ID_FIT, 0, 62, 72, 28);
    mw_set_text(p, "По окну");
    p = vw_add(MW_BUTTON, ID_ONE, 0, 62, 48, 28);
    mw_set_text(p, "1:1");
    p = vw_add(MW_BUTTON, ID_ROTATE, 0, 62, 84, 28);
    mw_set_text(p, "Повернуть");
    p = vw_add(MW_BUTTON, ID_FLIP, 0, 62, 70, 28);
    mw_set_text(p, "Отразить");
    p = vw_add(MW_BUTTON, ID_SLIDESHOW, 0, 62, 104, 28);
    mw_set_text(p, "Слайд-шоу");

    p = vw_add(MW_STATIC, ID_FLBL, 0, 100, 236, 16);
    mw_set_text(p, "Файлы:");
    p = vw_add(MW_LISTBOX, ID_FILELIST, 0, 118, 236, 300);
    mw_set_items(p, g_dir_items, 0, VW_MAX_FILES);
    mw_clear_changed(p);
    p = vw_add(MW_BUTTON, ID_OPEN_SEL, 0, 0, 236, 26);
    mw_set_text(p, "Открыть выбранное");

    p = vw_add(MW_STATIC, ID_INFO, 16, 0, 700, 20);
    mw_set_text(p, "Нет изображения");
    p = vw_add(MW_STATIC, ID_STATUS, 16, 0, 700, 22);
    mw_set_text(p, "Готово");

    {
        int i;
        for (i = 0; i < g_ctx.count && i < MW_MAX_WIDGETS; i++)
            mw_clear_changed(&g_ctx.widgets[i]);
    }
}

static int vw_open_args(void)
{
    char args[512], tok[VW_PATH_MAX];
    unsigned n;
    char *p;
    int handled = 0;

    args[0] = '\0';
    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args))
        n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    p = args;
    while (*p) {
        int ti = 0;
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        if (*p == '"' || *p == '\'') {
            char q = *p++;
            while (*p && *p != q && ti < VW_PATH_MAX - 1)
                tok[ti++] = *p++;
            if (*p == q)
                p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && ti < VW_PATH_MAX - 1)
                tok[ti++] = *p++;
        }
        tok[ti] = '\0';
        vw_trim(tok);
        if (!tok[0])
            continue;
        if (tok[0] == '-') {
            char *val = 0;
            if (vw_starts(tok, "--open="))
                val = tok + 7;
            else if (vw_starts(tok, "--exec="))
                val = tok + 7;
            else
                continue;
            if (!val || !val[0])
                continue;
            vw_copy(tok, (int)sizeof(tok), val);
        }
        if (vw_handle_path(tok, 1))
            handled = 1;
    }
    return handled;
}

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    int want_w, want_h;

    (void)drive;
    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        delta_serial_print("METEORIT-VIEWER: FAIL no Meteorit display\n");
        if (g_dpy)
            meteorit_shutdown(g_dpy);
        return 1;
    }

    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    want_w = (int)di.width - 80;
    want_h = (int)di.height - 100;
    if (want_w > VW_MAX_W)
        want_w = VW_MAX_W;
    if (want_h > VW_MAX_H)
        want_h = VW_MAX_H;
    if (want_w < VW_MIN_W)
        want_w = VW_MIN_W;
    if (want_h < VW_MIN_H)
        want_h = VW_MIN_H;
    if ((unsigned)want_w > di.width)
        want_w = (int)di.width;
    if ((unsigned)want_h > di.height)
        want_h = (int)di.height;
    if (want_w < 320)
        want_w = 320;
    if (want_h < 240)
        want_h = 240;
    wd.x = ((int)di.width - want_w) / 2;
    wd.y = ((int)di.height - want_h) / 2;
    if (wd.x < 0)
        wd.x = 0;
    if (wd.y < 0)
        wd.y = 0;
    wd.width = (unsigned)want_w;
    wd.height = (unsigned)want_h;
    vw_copy(wd.title, (int)sizeof(wd.title), VW_TITLE);
    vw_copy(wd.icon, (int)sizeof(wd.icon), VW_ICON);
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("METEORIT-VIEWER: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, VW_TITLE);
    (void)meteorit_window_set_icon(g_win, VW_ICON);
    (void)meteorit_window_set_buttons(g_win, wd.buttons);

    ws = meteorit_window_surface(g_win);
    if (!ws || !ws->pixels || ws->width <= 0 || ws->height <= 0) {
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    g_dgl = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!g_dgl) {
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    mg_prepare_2d(g_dgl, ws->width, ws->height);
    g_font = mg_font_create_default();
    if (!g_font) {
        delta_serial_print("METEORIT-VIEWER: FAIL font\n");
        dglDestroyContext(g_dgl);
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    mg_theme_init_default(&g_theme);
    mg_canvas_init(&g_cv, g_dgl, g_font, ws->pixels, ws->width, ws->height,
                   ws->pitch, ws->format);
    g_win_w = ws->width;
    g_win_h = ws->height;
    mw_ctx_init(&g_ctx, &g_theme);
    vw_create_ui();
    vw_layout();
    g_redraw = 1;

    if (!vw_open_args()) {
        int idx;
        vw_load_dir("/system/resources/icons");
        idx = vw_find_demo();
        if (idx < 0)
            idx = vw_first_image();
        if (idx >= 0)
            (void)vw_open_entry(idx);
        else
            vw_status("Выберите изображение");
    }
    vw_update_info();
    vw_update_slide_btn();
    delta_serial_print("METEORIT-VIEWER READY\n");

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                g_running = 0;
            } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
                unsigned nw = ev.width, nh = ev.height;
                if (nw < (unsigned)VW_MIN_W)
                    nw = (unsigned)VW_MIN_W;
                if (nh < (unsigned)VW_MIN_H)
                    nh = (unsigned)VW_MIN_H;
                if (ev.width > 0u && ev.height > 0u)
                    (void)meteorit_window_set_rect(g_win, ev.x, ev.y, nw, nh);
                (void)vw_sync_surface();
                vw_layout();
                if (g_fit_mode)
                    vw_compute_fit();
                vw_clamp_pan();
                vw_update_info();
                g_redraw = 1;
            } else {
                vw_event(&ev);
            }
        }
        vw_poll_slideshow();
        if (g_redraw) {
            (void)vw_sync_surface();
            vw_layout();
            mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, g_theme.window_bg);
            mw_ctx_draw(&g_ctx, &g_cv);
            vw_draw_viewport();
            (void)meteorit_window_present(g_win, g_frame++);
            g_redraw = 0;
        }
        if (!got)
            delta_sleep_idle(16);
    }

    if (g_has_img)
        res_free_image(&g_img);
    mw_ctx_free_images(&g_ctx);
    if (g_font)
        dglFontFree(g_font);
    dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    delta_serial_print("METEORIT-VIEWER: QUIT\n");
    return 0;
}
