/* programs/meteorit-wm-dialogs/main.c — отдельный модуль диалоговых окон
 * Meteorit. Показывает модальное (или немодальное) окно с текстом, иконкой,
 * полями ввода и кнопками по макету, переданному в аргументах программы либо
 * IPC-запросом. См. programs/common/meteorit_dialogs.h. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"
#include "meteorit_dialogs.h"

#define DLG_MAX_FIELDS  4
#define DLG_MAX_BUTTONS 6

#define DLG_ID_ICON   10
#define DLG_ID_TEXT   11
#define DLG_ID_EDIT0  100
#define DLG_ID_BTN0   1

typedef struct dlg_spec {
    char title[48];
    char icon[160];
    char kind[16];
    char text[512];
    char result[128];
    int width;
    int height;
    int modal;
    int field_count;
    char flabel[DLG_MAX_FIELDS][48];
    char fvalue[DLG_MAX_FIELDS][64];
    int button_count;
    char buttons[DLG_MAX_BUTTONS][32];
} dlg_spec_t;

typedef struct dlg_state {
    MeteoritDisplay *dpy;
    MeteoritWindow *win;
    DGLContext *dgl;
    DGLFont *font;
    mg_theme_t theme;
    mg_canvas_t cv;
    mw_context_t ctx;
    int win_w, win_h;
    int running;
    int result_button;
    unsigned frame;
    int cursor_shape;
} dlg_state_t;

static unsigned dlg_strlen(const char *s)
{
    unsigned n = 0;
    while (s && s[n]) n++;
    return n;
}

static void dlg_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;
    if (!dst || !cap) return;
    while (src && *src && i + 1u < cap) dst[i++] = *src++;
    dst[i] = '\0';
}

static void dlg_append(char *dst, unsigned cap, const char *src)
{
    unsigned p = dlg_strlen(dst);
    if (p + 1u >= cap) return;
    while (src && *src && p + 1u < cap) dst[p++] = *src++;
    dst[p] = '\0';
}

static int dlg_streq(const char *a, const char *b)
{
    while (a && b && *a && *a == *b) { a++; b++; }
    return a && b && *a == '\0' && *b == '\0';
}

static char *dlg_trim(char *s)
{
    unsigned n;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    n = dlg_strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    return s;
}

static void dlg_add_field(dlg_spec_t *sp, const char *val)
{
    unsigned i = 0, j = 0;
    char label[48], def[64];
    if (!sp || sp->field_count >= DLG_MAX_FIELDS) return;
    while (val[i] && val[i] != '|' && j + 1u < sizeof(label)) {
        label[j++] = val[i++];
    }
    label[j] = '\0';
    if (val[i] == '|') {
        i++;
        dlg_copy(def, sizeof(def), val + i);
    } else {
        def[0] = '\0';
    }
    dlg_copy(sp->flabel[sp->field_count], sizeof(sp->flabel[0]),
             dlg_trim(label));
    dlg_copy(sp->fvalue[sp->field_count], sizeof(sp->fvalue[0]), def);
    sp->field_count++;
}

static void dlg_spec_init(dlg_spec_t *sp)
{
    unsigned i;
    char *p = (char *)sp;
    for (i = 0; i < (unsigned)sizeof(*sp); i++) p[i] = '\0';
    dlg_copy(sp->title, sizeof(sp->title), "DeltaOS");
    dlg_copy(sp->kind, sizeof(sp->kind), "info");
    sp->modal = 1;
    sp->width = 440;
    sp->height = 0;
}

static void dlg_parse_layout(const char *layout, dlg_spec_t *sp)
{
    char buf[MD_DIALOG_LAYOUT_MAX + 1];
    unsigned n = dlg_strlen(layout);
    unsigned i;
    char *p;
    if (!sp) return;
    if (n > MD_DIALOG_LAYOUT_MAX) n = MD_DIALOG_LAYOUT_MAX;
    for (i = 0; i < n; i++) buf[i] = layout[i];
    buf[n] = '\0';
    p = buf;
    while (p && *p) {
        char *seg = p;
        char *eq;
        char *key, *val;
        while (*p && *p != ';' && *p != '\n') p++;
        if (*p) *p++ = '\0';
        seg = dlg_trim(seg);
        if (!*seg) continue;
        eq = seg;
        while (*eq && *eq != '=') eq++;
        if (*eq != '=') continue;
        *eq = '\0';
        key = dlg_trim(seg);
        val = dlg_trim(eq + 1);
        if (dlg_streq(key, "title")) {
            dlg_copy(sp->title, sizeof(sp->title), val);
        } else if (dlg_streq(key, "icon")) {
            dlg_copy(sp->icon, sizeof(sp->icon), val);
        } else if (dlg_streq(key, "kind")) {
            dlg_copy(sp->kind, sizeof(sp->kind), val);
        } else if (dlg_streq(key, "text")) {
            if (sp->text[0]) dlg_append(sp->text, sizeof(sp->text), "\n");
            dlg_append(sp->text, sizeof(sp->text), val);
        } else if (dlg_streq(key, "field")) {
            dlg_add_field(sp, val);
        } else if (dlg_streq(key, "button")) {
            if (sp->button_count < DLG_MAX_BUTTONS) {
                dlg_copy(sp->buttons[sp->button_count],
                         sizeof(sp->buttons[0]), val);
                sp->button_count++;
            }
        } else if (dlg_streq(key, "result")) {
            dlg_copy(sp->result, sizeof(sp->result), val);
        } else if (dlg_streq(key, "width") || dlg_streq(key, "w")) {
            int v = 0;
            while (*val >= '0' && *val <= '9') { v = v * 10 + (*val - '0'); val++; }
            if (v >= 160 && v <= 1600) sp->width = v;
        } else if (dlg_streq(key, "height") || dlg_streq(key, "h")) {
            int v = 0;
            while (*val >= '0' && *val <= '9') { v = v * 10 + (*val - '0'); val++; }
            if (v >= 100 && v <= 1200) sp->height = v;
        } else if (dlg_streq(key, "size")) {
            int w = 0, h = 0;
            while (*val >= '0' && *val <= '9') { w = w * 10 + (*val - '0'); val++; }
            if (*val == 'x' || *val == 'X') val++;
            while (*val >= '0' && *val <= '9') { h = h * 10 + (*val - '0'); val++; }
            if (w >= 160 && w <= 1600) sp->width = w;
            if (h >= 100 && h <= 1200) sp->height = h;
        } else if (dlg_streq(key, "modal")) {
            sp->modal = (val[0] == '0' || val[0] == 'n' || val[0] == 'N')
                            ? 0 : 1;
        }
    }
    if (sp->button_count == 0) {
        dlg_copy(sp->buttons[0], sizeof(sp->buttons[0]), "OK");
        sp->button_count = 1;
    }
    if (!sp->icon[0]) {
        if (dlg_streq(sp->kind, "warning")) {
            dlg_copy(sp->icon, sizeof(sp->icon),
                     "/system/resources/icons/w98_msg_warning.ico");
        } else if (dlg_streq(sp->kind, "error")) {
            dlg_copy(sp->icon, sizeof(sp->icon),
                     "/system/resources/icons/w98_msg_error.ico");
        } else if (dlg_streq(sp->kind, "question")) {
            dlg_copy(sp->icon, sizeof(sp->icon),
                     "/system/resources/icons/HelpandSupport.png");
        } else {
            dlg_copy(sp->icon, sizeof(sp->icon),
                     "/system/resources/icons/Information.png");
        }
    } else if (sp->icon[0] != '/') {
        char tmp[160];
        int has_dot = 0;
        unsigned k = 0;
        while (sp->icon[k]) { if (sp->icon[k] == '.') has_dot = 1; k++; }
        dlg_copy(tmp, sizeof(tmp), "/system/resources/icons/");
        dlg_append(tmp, sizeof(tmp), sp->icon);
        if (!has_dot) dlg_append(tmp, sizeof(tmp), ".png");
        dlg_copy(sp->icon, sizeof(sp->icon), tmp);
    }
}

static int dlg_estimate_lines(const char *text, unsigned chars_per_line)
{
    int lines = 1;
    unsigned col = 0;
    if (chars_per_line < 8) chars_per_line = 8;
    while (text && *text) {
        if (*text == '\n') {
            lines++;
            col = 0;
        } else {
            col++;
            if (col >= chars_per_line) {
                lines++;
                col = 0;
            }
        }
        text++;
    }
    return lines;
}

static int dlg_sync_surface(dlg_state_t *st)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    if (!st->win || !st->dgl) return -1;
    s = meteorit_window_surface(st->win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0) return -1;
    if (st->cv.pixels == s->pixels && st->cv.width == s->width &&
        st->cv.height == s->height && st->cv.pitch == s->pitch &&
        st->cv.format == s->format)
        return 0;
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    (void)dglAttachSurface(st->dgl, &ds, 0);
    dglMakeCurrent(st->dgl);
    mg_canvas_set_context(&st->cv, st->dgl, st->font, s->pixels,
                          s->width, s->height, s->pitch, s->format);
    st->win_w = s->width;
    st->win_h = s->height;
    mg_prepare_2d(st->dgl, s->width, s->height);
    return 0;
}

static int dlg_build_ui(dlg_state_t *st, const dlg_spec_t *sp,
                        int *btn_y_out)
{
    mw_widget_t *w;
    int pad = 20;
    int icon_w = 56;
    int text_x = pad + icon_w;
    int text_w = sp->width - text_x - pad;
    int lines, text_h, y;
    unsigned i;
    int btn_w = 104, btn_gap = 10;
    int total_btn;

    if (text_w < 120) text_w = 120;
    mw_ctx_init(&st->ctx, &st->theme);
    mw_ctx_set_metrics(&st->ctx, 12, 24);

    w = mw_add(&st->ctx, MW_IMAGE, DLG_ID_ICON, pad, 22, 48, 48);
    if (w) {
        mw_set_image(w, sp->icon);
        w->style = MW_IMAGE_FIT;
    }

    lines = dlg_estimate_lines(sp->text[0] ? sp->text : sp->title,
                               (unsigned)(text_w / 7));
    text_h = lines * 18 + 4;
    w = mw_add(&st->ctx, MW_STATIC, DLG_ID_TEXT, text_x, 24, text_w,
               text_h < 40 ? 40 : text_h);
    if (w) mw_set_text(w, sp->text);

    y = 24 + (text_h > 48 ? text_h : 48) + 12;
    for (i = 0; i < (unsigned)sp->field_count; i++) {
        if (sp->flabel[i][0]) {
            w = mw_add(&st->ctx, MW_STATIC, DLG_ID_TEXT + 1 + (int)i,
                       pad, y, sp->width - pad * 2, 18);
            if (w) mw_set_text(w, sp->flabel[i]);
            y += 20;
        }
        w = mw_add(&st->ctx, MW_EDIT, DLG_ID_EDIT0 + (int)i,
                   pad, y, sp->width - pad * 2, 28);
        if (w) {
            mw_set_text(w, sp->fvalue[i]);
            w->text_len = (int)dlg_strlen(w->text);
            w->cursor = w->text_len;
        }
        y += 38;
    }

    total_btn = sp->button_count * btn_w +
                (sp->button_count > 1 ? (sp->button_count - 1) * btn_gap : 0);
    if (total_btn > sp->width - pad * 2) {
        btn_w = (sp->width - pad * 2 -
                 (sp->button_count - 1) * btn_gap) / sp->button_count;
        if (btn_w < 48) btn_w = 48;
        total_btn = sp->button_count * btn_w +
                    (sp->button_count - 1) * btn_gap;
    }
    y += 8;
    if (btn_y_out) *btn_y_out = y;
    {
        int bx = sp->width - pad - total_btn;
        if (bx < pad) bx = pad;
        for (i = 0; i < (unsigned)sp->button_count; i++) {
            w = mw_add(&st->ctx, MW_BUTTON, DLG_ID_BTN0 + (int)i,
                       bx + (int)i * (btn_w + btn_gap), y, btn_w, 30);
            if (w) mw_set_text(w, sp->buttons[i]);
        }
    }
    return y + 30 + pad;
}

static void dlg_draw(dlg_state_t *st)
{
    if (dlg_sync_surface(st) != 0) return;
    dglMakeCurrent(st->dgl);
    mg_fill_rect(&st->cv, 0, 0, st->win_w, st->win_h, st->theme.window_bg);
    mw_ctx_draw(&st->ctx, &st->cv);
    (void)meteorit_window_present(st->win, st->frame++);
}

static mw_widget_t *dlg_widget_event(dlg_state_t *st, const MeteoritEvent *ev)
{
    mw_input_t in;
    unsigned i;
    if (!ev) return 0;
    for (i = 0; i < sizeof(in); i++) ((char *)&in)[i] = 0;
    if (ev->type == METEORIT_EVENT_MOUSE_MOVE) {
        in.type = MW_EV_MOVE; in.x = ev->x; in.y = ev->y;
    } else if (ev->type == METEORIT_EVENT_MOUSE_BUTTON) {
        in.type = ev->pressed ? MW_EV_DOWN : MW_EV_UP;
        in.x = ev->x; in.y = ev->y; in.button = ev->button;
    } else if (ev->type == METEORIT_EVENT_KEY) {
        if (!ev->pressed) return 0;
        in.type = MW_EV_KEY; in.key = ev->key; in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint ? ev->codepoint
                                     : (uint32_t)(unsigned char)ev->text[0];
        in.mods = ev->mods;
    } else {
        return 0;
    }
    return mw_ctx_event(&st->ctx, &in);
}

static void dlg_collect_fields(dlg_state_t *st, const dlg_spec_t *sp,
                               md_dialog_response_t *resp)
{
    unsigned i;
    resp->field_count = (uint32_t)sp->field_count;
    for (i = 0; i < (unsigned)sp->field_count && i < MD_DIALOG_FIELDS_MAX; i++) {
        mw_widget_t *w = mw_find(&st->ctx, DLG_ID_EDIT0 + (int)i);
        if (w) dlg_copy(resp->fields[i], sizeof(resp->fields[i]), w->text);
        else dlg_copy(resp->fields[i], sizeof(resp->fields[i]),
                      sp->fvalue[i]);
    }
    for (; i < MD_DIALOG_FIELDS_MAX; i++) resp->fields[i][0] = '\0';
}

static void dlg_write_result(const dlg_spec_t *sp,
                             const md_dialog_response_t *resp)
{
    char out[512];
    char num[16];
    unsigned pos = 0, i;
    if (!sp->result[0]) return;
    /* button=<index> */
    dlg_copy(out, sizeof(out), "button=");
    pos = dlg_strlen(out);
    {
        int v = resp->button;
        unsigned k = 0;
        char tmp[16];
        if (v < 0) {
            out[pos++] = '-';
            v = -v;
        }
        if (v == 0) tmp[k++] = '0';
        while (v > 0 && k < sizeof(tmp)) { tmp[k++] = (char)('0' + v % 10); v /= 10; }
        while (k > 0 && pos + 1u < sizeof(out)) out[pos++] = tmp[--k];
        out[pos++] = '\n';
        out[pos] = '\0';
    }
    (void)num;
    for (i = 0; i < resp->field_count && i < MD_DIALOG_FIELDS_MAX; i++) {
        dlg_append(out, sizeof(out), "field");
        {
            char d[4]; unsigned k = 0; int v = (int)i;
            if (v == 0) d[k++] = '0';
            while (v > 0 && k < sizeof(d)) { d[k++] = (char)('0' + v % 10); v /= 10; }
            while (k > 0 && pos + 1u < sizeof(out)) out[pos++] = d[--k];
        }
        dlg_append(out, sizeof(out), "=");
        dlg_append(out, sizeof(out), resp->fields[i]);
        dlg_append(out, sizeof(out), "\n");
    }
    (void)fs_file_write(sp->result, out, dlg_strlen(out));
}

static int dlg_run(dlg_state_t *st, const dlg_spec_t *sp,
                   md_dialog_response_t *resp)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritSurface *s;
    dgl_surface_t ds;
    int btn_y = 0;
    int need_h, redraw = 1;
    int pad = 20;

    if (!st || !st->dpy || !sp || !resp) return -1;
    if (meteorit_get_display_info(st->dpy, &di) != 0 ||
        di.width == 0u || di.height == 0u || di.bpp != 32u)
        return -1;

    /* Первичный проход для расчёта высоты. */
    {
        MeteoritWindowDesc dummy;
        (void)dummy;
    }
    mw_ctx_init(&st->ctx, &st->theme);
    mw_ctx_set_metrics(&st->ctx, 12, 24);
    {
        int lines = dlg_estimate_lines(sp->text[0] ? sp->text : sp->title,
                                       (unsigned)((sp->width - pad - 76) / 7));
        (void)lines;
    }

    /* Построим окно с предполагаемой высотой, затем уточним. */
    need_h = sp->height;
    if (need_h <= 0) {
        int y = 24 + 48 + 12;
        unsigned i;
        for (i = 0; i < (unsigned)sp->field_count; i++)
            y += (sp->flabel[i][0] ? 20 : 0) + 38;
        need_h = y + 8 + 30 + pad;
        if (need_h < 176) need_h = 176;
    }

    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED | METEORIT_WINDOW_DIALOG;
    if (sp->modal) wd.flags |= METEORIT_WINDOW_MODAL;
    wd.width = (unsigned)sp->width;
    wd.height = (unsigned)need_h;
    wd.x = (int)((di.width > (unsigned)sp->width)
                     ? (di.width - (unsigned)sp->width) / 2u : 0u);
    wd.y = (int)((di.height > (unsigned)need_h)
                     ? (di.height - (unsigned)need_h) / 2u : 0u);
    dlg_copy(wd.title, sizeof(wd.title), sp->title);
    wd.buttons = METEORIT_WINDOW_BUTTON_CLOSE;

    if (meteorit_window_create(st->dpy, &wd, &st->win) != 0 || !st->win) {
        delta_serial_print("METEORIT-DIALOGS: window create failed\n");
        st->win = 0;
        return -1;
    }
    (void)meteorit_window_set_title(st->win, sp->title);

    s = meteorit_window_surface(st->win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0) {
        delta_serial_print("METEORIT-DIALOGS: surface failed\n");
        meteorit_window_destroy(st->win);
        st->win = 0;
        return -1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    st->dgl = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!st->dgl) {
        meteorit_window_destroy(st->win);
        st->win = 0;
        return -1;
    }
    mg_prepare_2d(st->dgl, s->width, s->height);
    st->font = mg_font_create_default();
    if (!st->font) {
        dglDestroyContext(st->dgl); st->dgl = 0;
        meteorit_window_destroy(st->win); st->win = 0;
        return -1;
    }
    (void)dglFontLoadTrueType(st->font,
                              "/system/resources/fonts/OpenSans-Regular.ttf",
                              13);
    mg_canvas_init(&st->cv, st->dgl, st->font, s->pixels, s->width,
                   s->height, s->pitch, s->format);
    st->win_w = s->width;
    st->win_h = s->height;

    {
        int need = dlg_build_ui(st, sp, &btn_y);
        /* Если кнопки/поля не поместились — расширяем окно. */
        if (need > st->win_h && need <= 1200) {
            uint32_t a[6];
            uint32_t rep[6];
            (void)rep;
            (void)a;
            /* Окно уже создано; пересоздадим с нужной высотой. */
            mw_ctx_free_images(&st->ctx);
            dglFontFree(st->font); st->font = 0;
            dglDestroyContext(st->dgl); st->dgl = 0;
            meteorit_window_destroy(st->win); st->win = 0;
            wd.height = (unsigned)need;
            wd.y = (int)((di.height > (unsigned)need)
                             ? (di.height - (unsigned)need) / 2u : 0u);
            if (meteorit_window_create(st->dpy, &wd, &st->win) != 0 ||
                !st->win) {
                delta_serial_print("METEORIT-DIALOGS: window resize failed\n");
                st->win = 0;
                return -1;
            }
            (void)meteorit_window_set_title(st->win, sp->title);
            s = meteorit_window_surface(st->win);
            if (!s || !s->pixels || s->width <= 0 || s->height <= 0) {
                meteorit_window_destroy(st->win); st->win = 0;
                return -1;
            }
            memset(&ds, 0, sizeof(ds));
            ds.pixels = s->pixels;
            ds.width = s->width;
            ds.height = s->height;
            ds.pitch = s->pitch;
            ds.format = s->format;
            st->dgl = dglCreateContextSurface(&ds, 0, 0, 0);
            if (!st->dgl) {
                meteorit_window_destroy(st->win); st->win = 0;
                return -1;
            }
            mg_prepare_2d(st->dgl, s->width, s->height);
            st->font = mg_font_create_default();
            if (!st->font) {
                dglDestroyContext(st->dgl); st->dgl = 0;
                meteorit_window_destroy(st->win); st->win = 0;
                return -1;
            }
            (void)dglFontLoadTrueType(st->font,
                "/system/resources/fonts/OpenSans-Regular.ttf", 13);
            mg_canvas_init(&st->cv, st->dgl, st->font, s->pixels, s->width,
                           s->height, s->pitch, s->format);
            st->win_w = s->width;
            st->win_h = s->height;
            (void)dlg_build_ui(st, sp, &btn_y);
        }
    }
    delta_serial_print("METEORIT-DIALOGS: READY\n");

    st->running = 1;
    st->result_button = -1;
    st->cursor_shape = METEORIT_CURSOR_ARROW;
    while (st->running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(st->win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                st->result_button = -1;
                st->running = 0;
                continue;
            }
            if (ev.type == METEORIT_EVENT_KEY && ev.pressed) {
                if (ev.key == MW_KEY_ESC || ev.key == 1) {
                    st->result_button = -1;
                    st->running = 0;
                    continue;
                }
                if (ev.key == MW_KEY_ENTER || ev.key == 28) {
                    st->result_button = 0;
                    st->running = 0;
                    continue;
                }
            }
            if (ev.type == METEORIT_EVENT_TEXT && ev.codepoint == 27u) {
                st->result_button = -1;
                st->running = 0;
                continue;
            }
            if (ev.type == METEORIT_EVENT_CONFIGURE)
                continue;
            {
                mw_widget_t *ch = dlg_widget_event(st, &ev);
                if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                    ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                    int shape = mw_cursor_at(&st->ctx, ev.x, ev.y);
                    if (shape != st->cursor_shape) {
                        st->cursor_shape = shape;
                        (void)meteorit_window_set_cursor(st->win,
                                                         (unsigned)shape);
                    }
                }
                if (ch && (ch->changed & MW_CH_CLICK) &&
                    ch->id >= DLG_ID_BTN0 &&
                    ch->id < DLG_ID_BTN0 + sp->button_count) {
                    st->result_button = ch->id - DLG_ID_BTN0;
                    st->running = 0;
                }
            }
            redraw = 1;
        }
        if (redraw) {
            dlg_draw(st);
            redraw = 0;
        }
        if (!got)
            delta_sleep_idle(16);
    }

    resp->magic = MD_DIALOG_MAGIC;
    resp->button = st->result_button;
    dlg_collect_fields(st, sp, resp);
    dlg_write_result(sp, resp);
    delta_serial_print("METEORIT-DIALOGS: CLOSED\n");

    mw_ctx_free_images(&st->ctx);
    if (st->font) dglFontFree(st->font);
    if (st->dgl) dglDestroyContext(st->dgl);
    dglMakeCurrent(0);
    st->font = 0;
    st->dgl = 0;
    if (st->win) meteorit_window_destroy(st->win);
    st->win = 0;
    return 0;
}

static void dlg_trim_args(char *s)
{
    char *t = dlg_trim(s);
    unsigned n = dlg_strlen(t);
    unsigned i;
    if (t != s) {
        for (i = 0; i <= n; i++) s[i] = t[i];
    }
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') ||
                   (s[0] == '\'' && s[n - 1] == '\''))) {
        for (i = 0; i < n - 2; i++) s[i] = s[i + 1];
        s[n - 2] = '\0';
    }
}

int delta_main(unsigned drive)
{
    dlg_state_t st;
    char args[MD_DIALOG_LAYOUT_MAX + 64];
    unsigned n;
    (void)drive;

    for (n = 0; n < sizeof(st); n++) ((char *)&st)[n] = 0;
    mg_theme_init_default(&st.theme);
    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args)) n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    dlg_trim_args(args);

    if (meteorit_init(&st.dpy) != 0 || !st.dpy) {
        delta_serial_print("METEORIT-DIALOGS: FAIL init\n");
        return 1;
    }

    if (args[0] && !dlg_streq(args, "serve") && !dlg_streq(args, "--serve")) {
        dlg_spec_t sp;
        md_dialog_response_t resp;
        unsigned i;
        for (i = 0; i < sizeof(resp); i++) ((char *)&resp)[i] = 0;
        dlg_spec_init(&sp);
        dlg_parse_layout(args, &sp);
        if (dlg_run(&st, &sp, &resp) == 0) {
            delta_serial_print("METEORIT-DIALOGS: result button=");
            {
                char b[4];
                int v = resp.button;
                if (v < 0) delta_serial_print("-1\n");
                else {
                    b[0] = (char)('0' + (v % 10 >= 0 ? v % 10 : 0));
                    b[1] = '\n'; b[2] = '\0';
                    delta_serial_print(b);
                }
            }
        }
        meteorit_shutdown(st.dpy);
        return 0;
    }

    delta_serial_print("METEORIT-DIALOGS: SERVING\n");
    for (;;) {
        md_dialog_request_t req;
        md_dialog_response_t resp;
        int from = 0;
        int rn = delta_ipc_recv_from(MD_DIALOG_IPC_REQ, &req,
                                     (unsigned)sizeof(req), &from);
        if (rn == (int)sizeof(req) && req.magic == MD_DIALOG_MAGIC) {
            dlg_spec_t sp;
            char layout[MD_DIALOG_LAYOUT_MAX + 1];
            unsigned i;
            for (i = 0; i < MD_DIALOG_LAYOUT_MAX && req.layout[i]; i++)
                layout[i] = req.layout[i];
            layout[i] = '\0';
            for (i = 0; i < sizeof(resp); i++) ((char *)&resp)[i] = 0;
            dlg_spec_init(&sp);
            dlg_parse_layout(layout, &sp);
            if (dlg_run(&st, &sp, &resp) != 0)
                resp.button = -1;
            resp.magic = MD_DIALOG_MAGIC;
            resp.seq = req.seq;
            {
                int to = req.reply_pid > 0 ? req.reply_pid : from;
                if (to > 0)
                    (void)delta_ipc_send(to, MD_DIALOG_IPC_RESP, &resp,
                                         (unsigned)sizeof(resp));
            }
        } else {
            (void)delta_ipc_wait(MD_DIALOG_IPC_REQ, 100u);
        }
    }
    return 0;
}
