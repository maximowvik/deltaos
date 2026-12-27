/* programs/widgets-gallery/main.c — витрина всех виджетов meterorit-widgets.
 *
 * Программа показывает все 33 типа mw_type_t на четырёх вкладках:
 *   «Стандарт»  — базовые элементы user32;
 *   «Common»    — элементы comctl32;
 *   «Панели»    — ReBar/Toolbar/StatusBar/TabControl/Pager/Animation;
 *   «Картинки»  — PNG/JPG/SVG/ICO, кнопки с картинкой, окно, layout и spacer.
 *
 * Вся отрисовка элементов управления идёт только через mw_ctx_draw();
 * приложение рисует лишь фон окна. Каркас окна повторяет notepad/main.c
 * (Meteorit + DGL + mg_*), без libc и без float.
 */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "resources.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"

#define GW_TITLE "Widgets - meterorit-widgets"
#define GW_ICON  "my_computer.ico"
#define GW_MAX_W 980
#define GW_MAX_H 640
#define GW_MIN_W 900
#define GW_MIN_H 560

/* Идентификаторы виджетов (уникальны, < 64). */
#define ID_REBAR        1
#define ID_TOOLBAR      2
#define ID_TAB          3
#define ID_STATUS       4

#define ID_HINT         10
#define ID_ICON         11
#define ID_ICON_TEXT    12
#define ID_LBL_EDIT     13
#define ID_EDIT         14
#define ID_BUTTON       15
#define ID_COUNTER      16
#define ID_CHECK        17
#define ID_GROUP        18
#define ID_RADIO1       19
#define ID_RADIO2       20
#define ID_RADIO3       21
#define ID_LBL_LIST     22
#define ID_LISTBOX      23
#define ID_LBL_COMBO    24
#define ID_COMBO        25
#define ID_LBL_SCROLL   26
#define ID_SCROLL       27
#define ID_SCROLLVAL    28
#define ID_MDI          29

#define ID_LBL_PROG     30
#define ID_TRACK        31
#define ID_PROGRESS     32
#define ID_LBL_TREE     33
#define ID_TREE         34
#define ID_LBL_LV       35
#define ID_HEADER       36
#define ID_LISTVIEW     37
#define ID_LBL_DATE     38
#define ID_DATEPICKER   39
#define ID_MONTHCAL     40
#define ID_LBL_UPDOWN   41
#define ID_EDIT_NUM     42
#define ID_UPDOWN       43
#define ID_LBL_HOTKEY   44
#define ID_HOTKEY       45
#define ID_LBL_IP       46
#define ID_IP           47

#define ID_NOTE         50
#define ID_LBL_PAGER    51
#define ID_PAGER        52
#define ID_PAGER_VAL    53
#define ID_LBL_ANIM     54
#define ID_ANIM         55
#define ID_ANIM_VAL     56
#define ID_FRAME        57
#define ID_FRAME_DESC   58

#define ID_IMG_NOTE     60
#define ID_IMG_PNG      61
#define ID_IMG_JPG      62
#define ID_IMG_SVG      63
#define ID_IMG_ICO      64
#define ID_LBL_PNG      65
#define ID_LBL_JPG      66
#define ID_LBL_SVG      67
#define ID_LBL_ICO      68
#define ID_LBL_IMG_BTN  69
#define ID_ICONBTN1     70
#define ID_ICONBTN2     71
#define ID_TXTBTN1      72
#define ID_TXTBTN2      73
#define ID_WIN          74
#define ID_VLAYOUT      75
#define ID_VLBL         76
#define ID_VBTN1        77
#define ID_VBTN2        78
#define ID_VSPACER      79
#define ID_VBTN3        80
#define ID_HLBL         81
#define ID_HLAYOUT      82
#define ID_HBTN1        83
#define ID_HSPACER      84
#define ID_HBTN2        85
#define ID_IMG_FOOTER   86
#define ID_IMG_FOOTER2  87
#define ID_TOGGLE_MIN   88
#define ID_TOGGLE_MAX   89
#define ID_TOGGLE_ICON  90

static MeteoritWindow *g_win;
static MeteoritDisplay *g_dpy;
static DGLContext *g_dgl;
static DGLFont *g_font;
static mg_canvas_t g_cv;
static mg_theme_t g_theme;
static mw_context_t g_ctx;

static int g_win_w = 880;
static int g_win_h = 600;
static int g_running = 1;
static unsigned g_frame;
static int g_redraw = 1;
static int g_page = 0;
static int g_clicks = 0;
static uint32_t g_last_ms = 0;

/* Указатели на виджеты по id и списки виджетов страниц. */
static mw_widget_t *g_w[128];
static mw_widget_t *g_page_w[4][32];
static int g_page_n[4];

/* Массивы пунктов (принадлежат приложению). */
static mw_item_t g_rebar_items[3];
static mw_item_t g_toolbar_items[6];
static mw_item_t g_tab_items[4];
static mw_item_t g_sb_items[3];
static mw_item_t g_list_items[6];
static mw_item_t g_combo_items[6];
static mw_item_t g_mdi_items[3];
static mw_item_t g_tree_items[7];
static mw_item_t g_lv_items[6];
static mw_item_t g_header_items[2];
static mw_item_t g_pager_items[3];

static const char *const g_lv_name[6] = {
    "Отчёт.docx", "Таблица.xlsx", "Фото.png",
    "Музыка.mp3", "Архив.zip", "readme.txt"
};
static const char *const g_lv_type[6] = {
    "Документ", "Таблица", "Изображение",
    "Аудио", "Архив", "Текст"
};

/* --- строковые/числовые хелперы (freestanding, без snprintf) ------------- */

static int gw_slen(const char *s)
{
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static void gw_copy(char *dst, int cap, const char *src)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void gw_append(char *dst, int cap, int *pos, const char *src)
{
    if (!dst || cap <= 0 || !pos) return;
    if (*pos < 0) *pos = 0;
    if (*pos >= cap) return;
    while (src && *src && *pos + 1 < cap) dst[(*pos)++] = *src++;
    dst[*pos < cap ? *pos : cap - 1] = '\0';
}

static void gw_append_int(char *dst, int cap, int *pos, int v)
{
    char tmp[16];
    char one[2];
    int n = 0;
    int neg = 0;
    unsigned uv;
    if (v < 0) {
        neg = 1;
        uv = (unsigned)(-(v + 1)) + 1u;
    } else {
        uv = (unsigned)v;
    }
    if (uv == 0u) tmp[n++] = '0';
    while (uv > 0u) {
        tmp[n++] = (char)('0' + (int)(uv % 10u));
        uv /= 10u;
    }
    if (neg) gw_append(dst, cap, pos, "-");
    one[1] = '\0';
    while (n > 0) {
        one[0] = tmp[--n];
        gw_append(dst, cap, pos, one);
    }
}

static void gw_fmt_int(char *dst, int cap, const char *prefix, int v)
{
    int pos = 0;
    if (!dst || cap <= 0) return;
    dst[0] = '\0';
    gw_append(dst, cap, &pos, prefix ? prefix : "");
    gw_append_int(dst, cap, &pos, v);
}

static void gw_append_pad2(char *dst, int cap, int *pos, int v)
{
    char two[3];
    if (v < 0) v = 0;
    if (v > 99) v = v % 100;
    two[0] = (char)('0' + v / 10);
    two[1] = (char)('0' + v % 10);
    two[2] = '\0';
    gw_append(dst, cap, pos, two);
}

static void gw_fmt_date(char *dst, int cap, const char *prefix,
                        int y, int m, int d)
{
    int pos = 0;
    if (!dst || cap <= 0) return;
    dst[0] = '\0';
    gw_append(dst, cap, &pos, prefix ? prefix : "");
    gw_append_int(dst, cap, &pos, y);
    gw_append(dst, cap, &pos, "-");
    gw_append_pad2(dst, cap, &pos, m);
    gw_append(dst, cap, &pos, "-");
    gw_append_pad2(dst, cap, &pos, d);
}

static void gw_fmt_ip(char *dst, int cap, const char *prefix,
                      int a, int b, int c, int d)
{
    int pos = 0;
    if (!dst || cap <= 0) return;
    dst[0] = '\0';
    gw_append(dst, cap, &pos, prefix ? prefix : "");
    gw_append_int(dst, cap, &pos, a);
    gw_append(dst, cap, &pos, ".");
    gw_append_int(dst, cap, &pos, b);
    gw_append(dst, cap, &pos, ".");
    gw_append_int(dst, cap, &pos, c);
    gw_append(dst, cap, &pos, ".");
    gw_append_int(dst, cap, &pos, d);
}

static void gw_fmt_pair(char *dst, int cap, const char *prefix,
                        const char *s1, const char *sep, const char *s2)
{
    int pos = 0;
    if (!dst || cap <= 0) return;
    dst[0] = '\0';
    gw_append(dst, cap, &pos, prefix ? prefix : "");
    gw_append(dst, cap, &pos, s1 ? s1 : "");
    if (sep) gw_append(dst, cap, &pos, sep);
    if (s2) gw_append(dst, cap, &pos, s2);
}

static int gw_strcmp(const char *a, const char *b)
{
    if (!a) a = "";
    if (!b) b = "";
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

/* --- служебные функции витрины ------------------------------------------ */

static void sb_set(int part, const char *text)
{
    if (g_w[ID_STATUS] && part >= 0 && part < MW_MAX_PARTS)
        mw_statusbar_set(g_w[ID_STATUS], part, text);
}

static mw_widget_t *mk(int page, mw_type_t type, int id,
                       int x, int y, int w, int h)
{
    mw_widget_t *wd = mw_add(&g_ctx, type, id, x, y, w, h);
    if (!wd) return 0;
    if (id >= 0 && id < 128) g_w[id] = wd;
    mw_set_visible(wd, 1);
    if (page >= 0 && page < 4 && g_page_n[page] < 32)
        g_page_w[page][g_page_n[page]++] = wd;
    return wd;
}

static void setr(int id, int x, int y, int w, int h)
{
    mw_widget_t *v;
    if (id < 0 || id >= 128) return;
    v = g_w[id];
    if (!v) return;
    v->rect.x = x;
    v->rect.y = y;
    v->rect.w = w;
    v->rect.h = h;
}

/* --- статические массивы пунктов ---------------------------------------- */

static void gallery_init_items(void)
{
    int i;

    mw_item_init(&g_rebar_items[0], "Главная", "", 0);
    g_rebar_items[0].width = 100;
    mw_item_init(&g_rebar_items[1], "Виджеты", "", 0);
    g_rebar_items[1].width = 120;
    mw_item_init(&g_rebar_items[2], "Справка", "", 0);
    g_rebar_items[2].width = 100;

    mw_item_init(&g_toolbar_items[0], "Новое", "", 0);
    mw_item_init(&g_toolbar_items[1], "Открыть", "", 0);
    mw_item_init(&g_toolbar_items[2], "Сохранить", "", 0);
    mw_item_init(&g_toolbar_items[3], "|", "", 1); /* разделитель */
    mw_item_init(&g_toolbar_items[4], "Правка", "", 0);
    mw_item_init(&g_toolbar_items[5], "Справка", "", 0);

    mw_item_init(&g_tab_items[0], "Стандарт", "", 0);
    mw_item_init(&g_tab_items[1], "Common", "", 0);
    mw_item_init(&g_tab_items[2], "Панели", "", 0);
    mw_item_init(&g_tab_items[3], "Картинки", "", 0);

    mw_item_init(&g_sb_items[0], "Готово", "", 0);
    mw_item_init(&g_sb_items[1], "-", "", 0);
    mw_item_init(&g_sb_items[2], "meterorit-widgets", "", 0);

    mw_item_init(&g_list_items[0], "Первый пункт", "", 0);
    mw_item_init(&g_list_items[1], "Второй пункт", "", 0);
    mw_item_init(&g_list_items[2], "Третий пункт", "", 0);
    mw_item_init(&g_list_items[3], "Четвёртый пункт", "", 0);
    mw_item_init(&g_list_items[4], "Пятый пункт", "", 0);
    mw_item_init(&g_list_items[5], "Шестой пункт", "", 0);

    mw_item_init(&g_combo_items[0], "Строка 1", "", 0);
    mw_item_init(&g_combo_items[1], "Строка 2", "", 0);
    mw_item_init(&g_combo_items[2], "Строка 3", "", 0);
    mw_item_init(&g_combo_items[3], "Строка 4", "", 0);
    mw_item_init(&g_combo_items[4], "Строка 5", "", 0);
    mw_item_init(&g_combo_items[5], "Строка 6", "", 0);

    mw_item_init(&g_mdi_items[0], "Окно 1", "Привет из MDI!", 0);
    g_mdi_items[0].x = 10;  g_mdi_items[0].y = 4;
    g_mdi_items[0].w = 210; g_mdi_items[0].h = 78;
    mw_item_init(&g_mdi_items[1], "Окно 2", "Перетащите мышью", 0);
    g_mdi_items[1].x = 236; g_mdi_items[1].y = 12;
    g_mdi_items[1].w = 200; g_mdi_items[1].h = 76;
    mw_item_init(&g_mdi_items[2], "Окно 3", "Крестик закрывает", 0);
    g_mdi_items[2].x = 452; g_mdi_items[2].y = 2;
    g_mdi_items[2].w = 180; g_mdi_items[2].h = 82;

    mw_item_init(&g_tree_items[0], "Рабочий стол", "", 0);
    g_tree_items[0].expanded = 1;
    mw_item_init(&g_tree_items[1], "Документы", "", 1);
    g_tree_items[1].expanded = 1;
    mw_item_init(&g_tree_items[2], "Отчёт.docx", "", 2);
    mw_item_init(&g_tree_items[3], "Таблица.xlsx", "", 2);
    mw_item_init(&g_tree_items[4], "Изображения", "", 1);
    g_tree_items[4].expanded = 0;
    mw_item_init(&g_tree_items[5], "Фото.png", "", 2);
    mw_item_init(&g_tree_items[6], "Загрузки", "", 0);
    g_tree_items[6].expanded = 0;

    for (i = 0; i < 6; i++)
        mw_item_init(&g_lv_items[i], g_lv_name[i], g_lv_type[i], 0);

    mw_item_init(&g_header_items[0], "Имя", "", 0);
    g_header_items[0].width = 180;
    mw_item_init(&g_header_items[1], "Тип", "", 0);
    g_header_items[1].width = 0; /* авто */

    mw_item_init(&g_pager_items[0], "Страница 1", "", 0);
    mw_item_init(&g_pager_items[1], "Страница 2", "", 0);
    mw_item_init(&g_pager_items[2], "Страница 3", "", 0);
}

/* --- создание виджетов --------------------------------------------------- */

static void gallery_create(void)
{
    mw_widget_t *w;

    /* Общие полосы окна. */
    w = mk(-1, MW_REBAR, ID_REBAR, 0, 0, 10, 26);
    if (w) {
        mw_set_items(w, g_rebar_items, 3, 3);
        w->selected = 0;
    }
    w = mk(-1, MW_TOOLBAR, ID_TOOLBAR, 0, 26, 10, 32);
    if (w) {
        mw_set_items(w, g_toolbar_items, 6, 6);
        w->selected = 0;
    }
    w = mk(-1, MW_TABCONTROL, ID_TAB, 8, 62, 10, 26);
    if (w) {
        mw_set_items(w, g_tab_items, 4, 4);
        w->selected = 0;
    }
    w = mk(-1, MW_STATUSBAR, ID_STATUS, 0, 0, 10, 24);
    if (w) {
        mw_set_items(w, g_sb_items, 3, 3);
        w->part_w[0] = 0;
        w->part_w[1] = 140;
        w->part_w[2] = 180;
        mw_statusbar_set(w, 0, "Готово");
        mw_statusbar_set(w, 1, "-");
        mw_statusbar_set(w, 2, "meterorit-widgets");
    }

    /* --- Вкладка 0: Win32 Standard --- */
    w = mk(0, MW_STATIC, ID_HINT, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Витрина виджетов: Win32 Standard"); }

    w = mk(0, MW_STATIC, ID_ICON, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_ICON; w->value = 0; }

    w = mk(0, MW_STATIC, ID_ICON_TEXT, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Статический значок и текст (Static)"); }

    w = mk(0, MW_STATIC, ID_LBL_EDIT, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Поле ввода (Edit):"); }

    w = mk(0, MW_EDIT, ID_EDIT, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "Введите текст...");
        w->text_len = gw_slen(w->text);
    }

    w = mk(0, MW_BUTTON, ID_BUTTON, 0, 0, 10, 10);
    if (w) mw_set_text(w, "Нажмите меня");

    w = mk(0, MW_STATIC, ID_COUNTER, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Нажатий: 0"); }

    w = mk(0, MW_CHECKBOX, ID_CHECK, 0, 0, 10, 10);
    if (w) { mw_set_text(w, "Флажок (CheckBox)"); w->checked = 1; }

    w = mk(0, MW_GROUPBOX, ID_GROUP, 0, 0, 10, 10);
    if (w) mw_set_text(w, "Группа (GroupBox):");

    w = mk(0, MW_RADIO, ID_RADIO1, 0, 0, 10, 10);
    if (w) { mw_set_text(w, "Вариант 1"); w->group = 1; w->checked = 1; }
    w = mk(0, MW_RADIO, ID_RADIO2, 0, 0, 10, 10);
    if (w) { mw_set_text(w, "Вариант 2"); w->group = 1; }
    w = mk(0, MW_RADIO, ID_RADIO3, 0, 0, 10, 10);
    if (w) { mw_set_text(w, "Вариант 3"); w->group = 1; }

    w = mk(0, MW_STATIC, ID_LBL_LIST, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Список (ListBox):"); }

    w = mk(0, MW_LISTBOX, ID_LISTBOX, 0, 0, 10, 10);
    if (w) {
        mw_set_items(w, g_list_items, 6, 6);
        w->selected = 0;
        w->top = 0;
    }

    w = mk(0, MW_STATIC, ID_LBL_SCROLL, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Полоса прокрутки (ScrollBar):"); }

    w = mk(0, MW_SCROLLBAR, ID_SCROLL, 0, 0, 10, 10);
    if (w) {
        w->vertical = 1;
        w->style = MW_SCROLL_VERT;
        mw_set_range(w, 0, 100, 50);
        w->page = 20;
    }

    w = mk(0, MW_STATIC, ID_SCROLLVAL, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Значение: 50"); }

    w = mk(0, MW_MDI_CLIENT, ID_MDI, 0, 0, 10, 10);
    if (w) {
        mw_set_items(w, g_mdi_items, 3, 3);
        w->selected = 0;
    }

    w = mk(0, MW_STATIC, ID_LBL_COMBO, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Выпадающий список (ComboBox):"); }

    /* ComboBox создаём последним на странице, чтобы раскрытый список
     * рисовался поверх соседних виджетов. */
    w = mk(0, MW_COMBOBOX, ID_COMBO, 0, 0, 10, 10);
    if (w) {
        mw_set_items(w, g_combo_items, 6, 6);
        w->selected = 0;
        mw_set_text(w, "Строка 1");
        w->text_len = gw_slen(w->text);
    }

    /* --- Вкладка 1: Common Controls --- */
    w = mk(1, MW_STATIC, ID_LBL_PROG, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Ползунок (TrackBar) и Прогресс:");
    }

    w = mk(1, MW_TRACKBAR, ID_TRACK, 0, 0, 10, 10);
    if (w) {
        w->vertical = 0;
        mw_set_range(w, 0, 100, 30);
    }

    w = mk(1, MW_PROGRESS, ID_PROGRESS, 0, 0, 10, 10);
    if (w) {
        w->vertical = 0;
        mw_set_range(w, 0, 100, 30);
    }

    w = mk(1, MW_STATIC, ID_LBL_TREE, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Дерево (TreeView):"); }

    w = mk(1, MW_TREEVIEW, ID_TREE, 0, 0, 10, 10);
    if (w) {
        mw_set_items(w, g_tree_items, 7, 7);
        w->selected = 0;
        w->top = 0;
    }

    w = mk(1, MW_STATIC, ID_LBL_LV, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Таблица (ListView) и заголовок:");
    }

    w = mk(1, MW_HEADER, ID_HEADER, 0, 0, 10, 10);
    if (w) {
        mw_set_items(w, g_header_items, 2, 2);
        w->selected = 0;
        w->sort_dir = 0;
    }

    w = mk(1, MW_LISTVIEW, ID_LISTVIEW, 0, 0, 10, 10);
    if (w) {
        mw_set_items(w, g_lv_items, 6, 6);
        w->selected = 0;
        w->top = 0;
    }

    w = mk(1, MW_STATIC, ID_LBL_DATE, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Дата (DatePicker) и календарь:");
    }

    w = mk(1, MW_DATEPICKER, ID_DATEPICKER, 0, 0, 10, 10);
    if (w) {
        mw_date_set(w, 2026, 1, 15);
        w->sel_part = 0;
    }

    w = mk(1, MW_MONTHCAL, ID_MONTHCAL, 0, 0, 10, 10);
    if (w) mw_date_set(w, 2026, 1, 15);

    w = mk(1, MW_STATIC, ID_LBL_UPDOWN, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Счётчик (UpDown) и поле (Edit):"); }

    w = mk(1, MW_EDIT, ID_EDIT_NUM, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "25");
        w->text_len = gw_slen(w->text);
    }

    w = mk(1, MW_UPDOWN, ID_UPDOWN, 0, 0, 10, 10);
    if (w) {
        mw_set_range(w, 0, 100, 25);
        w->buddy_id = ID_EDIT_NUM;
    }

    w = mk(1, MW_STATIC, ID_LBL_HOTKEY, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Горячая клавиша (HotKey):"); }

    w = mk(1, MW_HOTKEY, ID_HOTKEY, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "Нажмите...");
        w->text_len = gw_slen(w->text);
        w->mods = 0u;
        w->key = 0;
    }

    w = mk(1, MW_STATIC, ID_LBL_IP, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "IP-адрес (IPAddress):"); }

    w = mk(1, MW_IPADDRESS, ID_IP, 0, 0, 10, 10);
    if (w) mw_ip_set(w, 192, 168, 0, 1);

    /* --- Вкладка 2: Panels & Animation --- */
    w = mk(2, MW_STATIC, ID_NOTE, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Panels & Animation: ReBar, Toolbar, StatusBar, TabControl.");
    }

    w = mk(2, MW_STATIC, ID_LBL_PAGER, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Пейджер (Pager), 3 страницы:"); }

    w = mk(2, MW_PAGER, ID_PAGER, 0, 0, 10, 10);
    if (w) {
        mw_set_items(w, g_pager_items, 3, 3);
        w->minv = 0;
        w->maxv = 2;
        w->value = 0;
        w->selected = 0;
        w->vertical = 0;
    }

    w = mk(2, MW_STATIC, ID_PAGER_VAL, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Страница: 1 из 3"); }

    w = mk(2, MW_STATIC, ID_LBL_ANIM, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Анимация (Animation): пауза");
    }

    w = mk(2, MW_ANIMATION, ID_ANIM, 0, 0, 10, 10);
    if (w) {
        w->playing = 1;
        w->frame = 0;
        w->tick_ms = 0;
        w->minv = 0;
        w->maxv = 8;
        w->value = 8;
        mw_set_text(w, "Анимация");
    }

    w = mk(2, MW_STATIC, ID_ANIM_VAL, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Анимация: играет"); }

    w = mk(2, MW_STATIC, ID_FRAME, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_FRAME; w->value = 0; }

    w = mk(2, MW_STATIC, ID_FRAME_DESC, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "ReBar 3, Toolbar 5, Status 3");
    }

    /* --- Вкладка 3: картинки, кнопки с картинкой, окно, layout, spacer --- */
    w = mk(3, MW_STATIC, ID_IMG_NOTE, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Картинки PNG/JPG/SVG/ICO, кнопки, окно, Layout и Spacer");
    }

    w = mk(3, MW_IMAGE, ID_IMG_PNG, 0, 0, 10, 10);
    if (w) { w->style = MW_IMAGE_FIT; mw_set_image(w, "/system/resources/icons/demo.png"); }
    w = mk(3, MW_IMAGE, ID_IMG_JPG, 0, 0, 10, 10);
    if (w) { w->style = MW_IMAGE_FIT; mw_set_image(w, "/system/resources/icons/demo.jpg"); }
    w = mk(3, MW_IMAGE, ID_IMG_SVG, 0, 0, 10, 10);
    if (w) { w->style = MW_IMAGE_FIT; mw_set_image(w, "/system/resources/icons/my_computer.svg"); }
    w = mk(3, MW_IMAGE, ID_IMG_ICO, 0, 0, 10, 10);
    if (w) { w->style = MW_IMAGE_FIT; mw_set_image(w, "/system/resources/icons/demo.ico"); }

    w = mk(3, MW_STATIC, ID_LBL_PNG, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "PNG"); }
    w = mk(3, MW_STATIC, ID_LBL_JPG, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "JPG"); }
    w = mk(3, MW_STATIC, ID_LBL_SVG, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "SVG"); }
    w = mk(3, MW_STATIC, ID_LBL_ICO, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "ICO"); }

    w = mk(3, MW_STATIC, ID_LBL_IMG_BTN, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Кнопки с картинкой (без текста и с текстом):");
    }
    w = mk(3, MW_ICONBUTTON, ID_ICONBTN1, 0, 0, 10, 10);
    if (w) mw_set_image(w, "/system/resources/icons/folder.ico");
    w = mk(3, MW_ICONBUTTON, ID_ICONBTN2, 0, 0, 10, 10);
    if (w) mw_set_image(w, "/system/resources/icons/help.ico");
    w = mk(3, MW_ICONTEXTBUTTON, ID_TXTBTN1, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "Открыть");
        mw_set_image(w, "/system/resources/icons/notepad.ico");
    }
    w = mk(3, MW_ICONTEXTBUTTON, ID_TXTBTN2, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "Настройки");
        mw_set_image(w, "/system/resources/icons/settings.ico");
    }

    w = mk(3, MW_WINDOW, ID_WIN, 0, 0, 10, 10);
    if (w) {
        w->style = MW_WIN_ALL;
        mw_set_text(w, "Окно (Window)");
    }
    w = mk(3, MW_VLAYOUT, ID_VLAYOUT, 0, 0, 10, 10);
    if (w) { w->pad = 6; w->gap = 6; w->style = MW_LAYOUT_FRAME; }
    w = mk(3, MW_STATIC, ID_VLBL, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Вертикальный Layout:");
    }
    w = mk(3, MW_BUTTON, ID_VBTN1, 0, 0, 10, 10);
    if (w) mw_set_text(w, "Кнопка V1");
    w = mk(3, MW_BUTTON, ID_VBTN2, 0, 0, 10, 10);
    if (w) mw_set_text(w, "Кнопка V2");
    w = mk(3, MW_SPACER, ID_VSPACER, 0, 0, 10, 10);
    if (w) { w->value = 1; w->style = MW_SPACER_VISIBLE; }
    w = mk(3, MW_BUTTON, ID_VBTN3, 0, 0, 10, 10);
    if (w) mw_set_text(w, "Кнопка V3");

    w = mk(3, MW_STATIC, ID_HLBL, 0, 0, 10, 10);
    if (w) {
        w->style = MW_STATIC_TEXT;
        mw_set_text(w, "Горизонтальный Layout:");
    }
    w = mk(3, MW_HLAYOUT, ID_HLAYOUT, 0, 0, 10, 10);
    if (w) { w->pad = 6; w->gap = 6; w->style = MW_LAYOUT_FRAME; }
    w = mk(3, MW_BUTTON, ID_HBTN1, 0, 0, 10, 10);
    if (w) mw_set_text(w, "Кнопка H1");
    w = mk(3, MW_SPACER, ID_HSPACER, 0, 0, 10, 10);
    if (w) { w->value = 1; w->style = MW_SPACER_VISIBLE; }
    w = mk(3, MW_BUTTON, ID_HBTN2, 0, 0, 10, 10);
    if (w) mw_set_text(w, "Кнопка H2");

    w = mk(3, MW_STATIC, ID_IMG_FOOTER, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Spacer раздвигает кнопки"); }
    w = mk(3, MW_STATIC, ID_IMG_FOOTER2, 0, 0, 10, 10);
    if (w) { w->style = MW_STATIC_TEXT; mw_set_text(w, "Окно тащат за заголовок"); }
    w = mk(3, MW_CHECKBOX, ID_TOGGLE_MIN, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "Свернуть");
        w->checked = 1;
    }
    w = mk(3, MW_CHECKBOX, ID_TOGGLE_MAX, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "Развернуть");
        w->checked = 1;
    }
    w = mk(3, MW_CHECKBOX, ID_TOGGLE_ICON, 0, 0, 10, 10);
    if (w) {
        mw_set_text(w, "Иконка");
        w->checked = 0;
    }

    if (g_w[ID_VLAYOUT]) {
        mw_layout_add(g_w[ID_VLAYOUT], ID_VLBL);
        mw_layout_add(g_w[ID_VLAYOUT], ID_VBTN1);
        mw_layout_add(g_w[ID_VLAYOUT], ID_VBTN2);
        mw_layout_add(g_w[ID_VLAYOUT], ID_VSPACER);
        mw_layout_add(g_w[ID_VLAYOUT], ID_VBTN3);
    }
    if (g_w[ID_WIN] && g_w[ID_VLAYOUT])
        mw_layout_add(g_w[ID_WIN], ID_VLAYOUT);
    if (g_w[ID_HLAYOUT]) {
        mw_layout_add(g_w[ID_HLAYOUT], ID_HBTN1);
        mw_layout_add(g_w[ID_HLAYOUT], ID_HSPACER);
        mw_layout_add(g_w[ID_HLAYOUT], ID_HBTN2);
    }
    mw_set_focus(&g_ctx, ID_WIN);
}

/* --- разметка: размеры по содержимому, без наложений --------------------- */

static int gw_pref_w(int id)
{
    mw_widget_t *w = (id >= 0 && id < 128) ? g_w[id] : 0;
    int pw = 0, ph = 0;
    if (!w) return 0;
    mw_widget_preferred_size(&g_ctx, w, &pw, &ph);
    return pw;
}

static int gw_pref_h(int id)
{
    mw_widget_t *w = (id >= 0 && id < 128) ? g_w[id] : 0;
    int pw = 0, ph = 0;
    if (!w) return 0;
    mw_widget_preferred_size(&g_ctx, w, &pw, &ph);
    return ph;
}

/* Подпись/флажок получает размер по своему содержимому и отодвигает
 * следующие элементы; если w <= 0 или меньше природной ширины,
 * берётся природная ширина текста. */
static int gw_put_label(int id, int x, int y, int w)
{
    int h = gw_pref_h(id);
    int pw = gw_pref_w(id);
    if (h < 24) h = 24;
    if (w <= 0) w = pw;
    if (w < pw) w = pw;
    if (w < 1) w = 1;
    setr(id, x, y, w, h);
    return y + h;
}

/* Ширины двух колонок по содержимому: колонка не уже самой широкой
 * своей подписи/кнопки; если места хватает, остаток делится поровну. */
static void gw_columns(int W, int left, int gap, int need_l, int need_r,
                       int *col_l, int *col_r)
{
    int avail = W - left * 2;
    int l = need_l, r = need_r;
    if (l < 200) l = 200;
    if (r < 200) r = 200;
    if (l + gap + r <= avail) {
        int extra = avail - gap - l - r;
        l += extra / 2;
        r += extra - extra / 2;
    } else {
        r = avail - gap - l;
        if (r < 200) {
            r = 200;
            l = avail - gap - r;
            if (l < 200) l = 200;
        }
    }
    *col_l = l;
    *col_r = r;
}

static void gallery_layout(void)
{
    int W = g_win_w;
    int H = g_win_h;
    int left = 12;
    int gap = 12;
    int cl = 300, cr = 300, col2;
    int top = 58;
    int tab_y;
    int page_y;
    int sb_h = 24;
    int bottom;
    int y, yl, yr, h, px;

    tab_y = top + 4;
    page_y = tab_y + 26 + 4;
    bottom = H - sb_h - 4;

    setr(ID_REBAR, 0, 0, W, 26);
    setr(ID_TOOLBAR, 0, 26, W, 32);
    setr(ID_TAB, 8, tab_y, W - 16, 26);
    setr(ID_STATUS, 0, H - sb_h, W, sb_h);
    if (g_w[ID_STATUS]) {
        mw_widget_t *sb = g_w[ID_STATUS];
        sb->part_w[2] = 220;
        sb->part_w[1] = 110;
        sb->part_w[0] = W - sb->part_w[1] - sb->part_w[2];
        if (sb->part_w[0] < 80) sb->part_w[0] = 80;
    }

    /* Вкладка 0: Win32 Standard. Колонки — по ширине своих подписей. */
    {
        int nl = gw_pref_w(ID_LBL_EDIT), nr;
        px = gw_pref_w(ID_BUTTON) + 8 + gw_pref_w(ID_COUNTER);
        if (px > nl) nl = px;
        px = gw_pref_w(ID_CHECK); if (px > nl) nl = px;
        px = gw_pref_w(ID_GROUP); if (px > nl) nl = px;
        px = 32 + gw_pref_w(ID_ICON_TEXT); if (px > nl) nl = px;
        nr = gw_pref_w(ID_LBL_LIST);
        px = gw_pref_w(ID_LBL_COMBO); if (px > nr) nr = px;
        px = gw_pref_w(ID_LBL_SCROLL); if (px > nr) nr = px;
        px = 26 + gw_pref_w(ID_SCROLLVAL); if (px > nr) nr = px;
        gw_columns(W, left, gap, nl, nr, &cl, &cr);
    }
    col2 = left + cl + gap;

    gw_put_label(ID_HINT, left, page_y, 0);
    y = page_y + 28;
    setr(ID_ICON, left, y, 24, 24);
    gw_put_label(ID_ICON_TEXT, left + 32, y, cl - 32);
    y += 28;

    yl = y;
    yl = gw_put_label(ID_LBL_EDIT, left, yl, cl) + 2;
    h = gw_pref_h(ID_EDIT);
    if (h < 24) h = 24;
    setr(ID_EDIT, left, yl, cl, h);
    yl += h + 6;
    {
        int bw = gw_pref_w(ID_BUTTON);
        int bh = gw_pref_h(ID_BUTTON);
        if (bw < 120) bw = 120;
        if (bh < 24) bh = 24;
        setr(ID_BUTTON, left, yl, bw, bh);
        gw_put_label(ID_COUNTER, left + bw + 8, yl, cl - (bw + 8));
        yl += bh + 6;
    }
    yl = gw_put_label(ID_CHECK, left, yl, cl) + 6;
    {
        int gy = yl, i;
        int gyh = 120;
        setr(ID_GROUP, left, gy, cl, gyh);
        for (i = 0; i < 3; i++)
            gw_put_label(ID_RADIO1 + i, left + 14, gy + 24 + i * 26,
                         cl - 28);
        yl = gy + gyh + 8;
    }

    yr = page_y;
    yr = gw_put_label(ID_LBL_LIST, col2, yr, cr) + 2;
    setr(ID_LISTBOX, col2, yr, cr, 124);
    yr += 124 + 6;
    yr = gw_put_label(ID_LBL_COMBO, col2, yr, cr) + 2;
    setr(ID_COMBO, col2, yr, cr, 24);
    yr += 24 + 6;
    yr = gw_put_label(ID_LBL_SCROLL, col2, yr, cr) + 2;
    setr(ID_SCROLL, col2, yr, 18, 64);
    gw_put_label(ID_SCROLLVAL, col2 + 26, yr, cr - 26);
    yr += 64 + 8;

    y = (yl > yr ? yl : yr) + 6;
    setr(ID_MDI, left, y, W - left * 2, bottom - y);
    if (g_w[ID_MDI] && g_w[ID_MDI]->rect.h < 100)
        g_w[ID_MDI]->rect.h = 100;

    /* Вкладка 1: Common Controls. */
    {
        int nl = gw_pref_w(ID_LBL_PROG), nr = gw_pref_w(ID_LBL_DATE);
        px = gw_pref_w(ID_LBL_TREE); if (px > nl) nl = px;
        px = gw_pref_w(ID_LBL_LV); if (px > nl) nl = px;
        px = gw_pref_w(ID_LBL_UPDOWN); if (px > nr) nr = px;
        px = gw_pref_w(ID_LBL_HOTKEY); if (px > nr) nr = px;
        px = gw_pref_w(ID_LBL_IP); if (px > nr) nr = px;
        if (nl < 260) nl = 260;
        if (nr < 260) nr = 260;
        gw_columns(W, left, gap, nl, nr, &cl, &cr);
    }
    col2 = left + cl + gap;

    yl = page_y;
    yl = gw_put_label(ID_LBL_PROG, left, yl, cl) + 4;
    setr(ID_TRACK, left, yl, cl, 24);
    yl += 24 + 4;
    setr(ID_PROGRESS, left, yl, cl, 24);
    yl += 24 + 6;
    yl = gw_put_label(ID_LBL_TREE, left, yl, cl) + 4;
    setr(ID_TREE, left, yl, cl, 124);
    yl += 124 + 6;
    yl = gw_put_label(ID_LBL_LV, left, yl, cl) + 4;
    setr(ID_HEADER, left, yl, cl, 24);
    yl += 24 + 4;
    g_header_items[0].width = cl * 3 / 5;
    g_header_items[1].width = 0;
    setr(ID_LISTVIEW, left, yl, cl, bottom - yl);
    if (g_w[ID_LISTVIEW] && g_w[ID_LISTVIEW]->rect.h < 80)
        g_w[ID_LISTVIEW]->rect.h = 80;

    yr = page_y;
    yr = gw_put_label(ID_LBL_DATE, col2, yr, cr) + 4;
    setr(ID_DATEPICKER, col2, yr, cr, 24);
    yr += 24 + 4;
    setr(ID_MONTHCAL, col2, yr, cr, 192);
    yr += 192 + 8;
    yr = gw_put_label(ID_LBL_UPDOWN, col2, yr, cr) + 4;
    setr(ID_EDIT_NUM, col2, yr, 130, 24);
    setr(ID_UPDOWN, col2 + 130, yr, 20, 24);
    yr += 24 + 6;
    yr = gw_put_label(ID_LBL_HOTKEY, col2, yr, cr) + 4;
    setr(ID_HOTKEY, col2, yr, cr, 24);
    yr += 24 + 6;
    yr = gw_put_label(ID_LBL_IP, col2, yr, cr) + 4;
    {
        int ipw = gw_pref_w(ID_IP);
        if (ipw < 190) ipw = 190;
        setr(ID_IP, col2, yr, ipw, 24);
    }

    /* Вкладка 2: Panels & Animation. */
    {
        int nl = gw_pref_w(ID_LBL_PAGER), nr;
        px = gw_pref_w(ID_PAGER_VAL); if (px > nl) nl = px;
        px = gw_pref_w(ID_LBL_ANIM); if (px > nl) nl = px;
        px = 132 + gw_pref_w(ID_ANIM_VAL); if (px > nl) nl = px;
        nr = gw_pref_w(ID_FRAME_DESC) + 24;
        if (nl < 260) nl = 260;
        if (nr < 240) nr = 240;
        gw_columns(W, left, gap, nl, nr, &cl, &cr);
    }
    col2 = left + cl + gap;

    y = gw_put_label(ID_NOTE, left, page_y, W - left * 2) + 4;
    yl = y;
    yl = gw_put_label(ID_LBL_PAGER, left, yl, cl) + 4;
    setr(ID_PAGER, left, yl, cl, 96);
    yl += 96 + 6;
    yl = gw_put_label(ID_PAGER_VAL, left, yl, cl) + 6;
    yl = gw_put_label(ID_LBL_ANIM, left, yl, cl) + 4;
    setr(ID_ANIM, left, yl, 120, 80);
    gw_put_label(ID_ANIM_VAL, left + 132, yl, cl - 132);
    yl += 80;
    yr = y + 26;
    setr(ID_FRAME, col2, yr, cr, 200);
    {
        int fh = gw_pref_h(ID_FRAME_DESC);
        if (fh < 24) fh = 24;
        setr(ID_FRAME_DESC, col2 + 12, yr + 14, cr - 24, fh);
    }

    /* Вкладка 3: картинки, кнопки с картинкой, окно, layout и spacer. */
    {
        int nl = 340, nr = gw_pref_w(ID_HLBL);
        px = gw_pref_w(ID_IMG_FOOTER); if (px > nr) nr = px;
        px = gw_pref_w(ID_IMG_FOOTER2); if (px > nr) nr = px;
        px = gw_pref_w(ID_TOGGLE_MIN); if (px > nr) nr = px;
        px = gw_pref_w(ID_TOGGLE_MAX); if (px > nr) nr = px;
        px = gw_pref_w(ID_TOGGLE_ICON); if (px > nr) nr = px;
        if (nr < 300) nr = 300;
        gw_columns(W, left, gap, nl, nr, &cl, &cr);
    }
    col2 = left + cl + gap;

    y = gw_put_label(ID_IMG_NOTE, left, page_y, W - left * 2) + 8;
    {
        int img_w = 104, img_h = 72, gap_img = 16;
        int row_w = 4 * img_w + 3 * gap_img;
        int x0 = left + (W - left * 2 - row_w) / 2;
        int i;
        if (x0 < left) x0 = left;
        for (i = 0; i < 4; i++)
            setr(ID_IMG_PNG + i, x0 + i * (img_w + gap_img), y,
                 img_w, img_h);
        y += img_h + 4;
        for (i = 0; i < 4; i++)
            gw_put_label(ID_LBL_PNG + i,
                         x0 + i * (img_w + gap_img), y, img_w);
        y += 24 + 8;
    }
    y = gw_put_label(ID_LBL_IMG_BTN, left, y, W - left * 2) + 4;
    {
        int bw = 48, bh = 40, tx;
        int x = left;
        setr(ID_ICONBTN1, x, y, bw, bh);
        x += bw + 8;
        setr(ID_ICONBTN2, x, y, bw, bh);
        x += bw + 12;
        tx = gw_pref_w(ID_TXTBTN1);
        if (tx < 120) tx = 120;
        setr(ID_TXTBTN1, x, y, tx, bh);
        x += tx + 10;
        tx = gw_pref_w(ID_TXTBTN2);
        if (tx < 120) tx = 120;
        setr(ID_TXTBTN2, x, y, tx, bh);
        y += bh + 18;
    }
    yl = y;
    setr(ID_WIN, left, yl, cl, bottom - yl);
    if (g_w[ID_WIN] && g_w[ID_WIN]->rect.h < 190)
        g_w[ID_WIN]->rect.h = 190;
    if (g_w[ID_WIN] && g_w[ID_VLAYOUT]) {
        mg_rect_t crc;
        mw_window_client_rect(g_w[ID_WIN], &crc);
        setr(ID_VLAYOUT, crc.x, crc.y, crc.w, crc.h);
    }
    setr(ID_VLBL, 0, 0, 10, 24);
    setr(ID_VBTN1, 0, 0, 10, 28);
    setr(ID_VBTN2, 0, 0, 10, 28);
    setr(ID_VSPACER, 0, 0, 10, 12);
    setr(ID_VBTN3, 0, 0, 10, 28);
    mw_layout_apply(&g_ctx, ID_VLAYOUT);

    yr = y;
    yr = gw_put_label(ID_HLBL, col2, yr, cr) + 6;
    setr(ID_HLAYOUT, col2, yr, cr, 56);
    yr += 56 + 8;
    yr = gw_put_label(ID_IMG_FOOTER, col2, yr, cr) + 4;
    yr = gw_put_label(ID_IMG_FOOTER2, col2, yr, cr) + 8;
    {
        int tx = col2;
        int tw;
        tw = gw_pref_w(ID_TOGGLE_MIN);
        gw_put_label(ID_TOGGLE_MIN, tx, yr, tw);
        tx += tw + 10;
        tw = gw_pref_w(ID_TOGGLE_MAX);
        gw_put_label(ID_TOGGLE_MAX, tx, yr, tw);
        tx += tw + 10;
        tw = gw_pref_w(ID_TOGGLE_ICON);
        gw_put_label(ID_TOGGLE_ICON, tx, yr, tw);
    }
    setr(ID_HBTN1, 0, 0, 125, 32);
    setr(ID_HSPACER, 0, 0, 12, 24);
    setr(ID_HBTN2, 0, 0, 125, 32);
    mw_layout_apply(&g_ctx, ID_HLAYOUT);
}

static void gallery_apply_page(void)
{
    int p, i;
    for (p = 0; p < 4; p++)
        for (i = 0; i < g_page_n[p]; i++)
            mw_set_visible(g_page_w[p][i], p == g_page ? 1 : 0);
    if (g_w[ID_TAB]) {
        g_w[ID_TAB]->selected = g_page;
        mw_clear_changed(g_w[ID_TAB]);
    }
}

/* --- сортировка ListView по клику на Header ------------------------------ */

static void gallery_sort_listview(mw_widget_t *hdr)
{
    mw_widget_t *lv = g_w[ID_LISTVIEW];
    int col, dir;
    int order[6];
    int i, j, n = 6;
    if (!hdr || !lv) return;
    col = hdr->selected;
    if (col < 0 || col > 1) col = 0;
    dir = hdr->sort_dir ? 1 : 0;
    for (i = 0; i < n; i++) order[i] = i;
    for (i = 1; i < n; i++) {
        int k = order[i];
        j = i - 1;
        while (j >= 0) {
            const char *a = col == 0 ? g_lv_name[order[j]] : g_lv_type[order[j]];
            const char *b = col == 0 ? g_lv_name[k] : g_lv_type[k];
            int c = gw_strcmp(a, b);
            if (!dir) { if (c <= 0) break; }
            else { if (c >= 0) break; }
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = k;
    }
    for (i = 0; i < n; i++) {
        int src = order[i];
        mw_item_init(&g_lv_items[i], g_lv_name[src], g_lv_type[src], 0);
    }
    lv->top = 0;
    mw_clear_changed(lv);
}

/* --- синхронизация связанных виджетов после события ---------------------- */

static void gallery_sync(mw_widget_t *w)
{
    unsigned m;
    char buf[160];
    int i;

    if (!w) return;
    m = w->changed;

    switch (w->type) {
    case MW_TRACKBAR:
        if (g_w[ID_PROGRESS]) {
            mw_widget_t *pr = g_w[ID_PROGRESS];
            pr->minv = w->minv;
            pr->maxv = w->maxv;
            pr->value = w->value;
            mw_clear_changed(pr);
        }
        gw_fmt_int(buf, (int)sizeof(buf), "Значение: ", w->value);
        sb_set(1, buf);
        break;

    case MW_EDIT:
        if (w->id == ID_EDIT_NUM) {
            mw_widget_t *ud = g_w[ID_UPDOWN];
            const char *p = w->text;
            int v = 0, neg = 0, have = 0;
            if (*p == '-') { neg = 1; p++; }
            while (*p >= '0' && *p <= '9') {
                v = v * 10 + (*p - '0');
                have = 1;
                p++;
            }
            if (have && ud) {
                if (neg) v = -v;
                if (v < ud->minv) v = ud->minv;
                if (v > ud->maxv) v = ud->maxv;
                ud->value = v;
                mw_clear_changed(ud);
            }
        }
        break;

    case MW_BUTTON:
        if (m & MW_CH_CLICK) {
            g_clicks++;
            if (g_w[ID_COUNTER]) {
                gw_fmt_int(buf, (int)sizeof(buf), "Нажатий: ", g_clicks);
                mw_set_text(g_w[ID_COUNTER], buf);
                mw_clear_changed(g_w[ID_COUNTER]);
            }
            gw_fmt_int(buf, (int)sizeof(buf), "Кнопка нажата (раз): ", g_clicks);
            sb_set(0, buf);
        }
        break;

    case MW_ICONBUTTON:
        if (m & MW_CH_CLICK) {
            g_clicks++;
            sb_set(0, "Кнопка с картинкой (без текста) нажата");
            gw_fmt_int(buf, (int)sizeof(buf), "Нажатий с картинкой: ", g_clicks);
            sb_set(1, buf);
        }
        break;

    case MW_ICONTEXTBUTTON:
        if (m & MW_CH_CLICK) {
            g_clicks++;
            gw_fmt_pair(buf, (int)sizeof(buf), "Кнопка с картинкой: ",
                        w->text, 0, 0);
            sb_set(0, buf);
            gw_fmt_int(buf, (int)sizeof(buf), "Нажатий с картинкой: ", g_clicks);
            sb_set(1, buf);
        }
        break;

    case MW_WINDOW:
        if (m & MW_CH_CLOSE) {
            sb_set(0, "Window: нажата кнопка закрытия");
        } else if (m & MW_CH_WINDOW) {
            if (w->selected == MW_WINDOW_BTN_MIN)
                sb_set(0, "Window: свернуть");
            else if (w->selected == MW_WINDOW_BTN_MAX)
                sb_set(0, "Window: развернуть");
            else
                sb_set(0, "Window: перемещено");
        }
        break;

    case MW_CHECKBOX:
        if (w->id == ID_TOGGLE_ICON) {
            mw_widget_t *win = g_w[ID_WIN];
            if (win) {
                if (w->checked)
                    mw_set_image(win, "/system/resources/icons/folder.ico");
                else
                    mw_set_image(win, "");
                mw_clear_changed(win);
            }
            sb_set(0, w->checked ? "Иконка окна показана"
                                 : "Иконка окна скрыта");
            break;
        }
        if (w->id == ID_TOGGLE_MIN || w->id == ID_TOGGLE_MAX) {
            mw_widget_t *win = g_w[ID_WIN];
            if (win) {
                if (g_w[ID_TOGGLE_MIN] && g_w[ID_TOGGLE_MIN]->checked)
                    win->style |= MW_WIN_MIN;
                else
                    win->style &= ~MW_WIN_MIN;
                if (g_w[ID_TOGGLE_MAX] && g_w[ID_TOGGLE_MAX]->checked)
                    win->style |= MW_WIN_MAX;
                else
                    win->style &= ~MW_WIN_MAX;
                mw_clear_changed(win);
            }
            sb_set(0, w->checked ? "Кнопка окна показана"
                                 : "Кнопка окна скрыта");
            break;
        }
        if (g_w[ID_CHECK]) {
            sb_set(0, g_w[ID_CHECK]->checked ? "Флажок: включён"
                                            : "Флажок: выключен");
        }
        break;

    case MW_RADIO:
        for (i = 0; i < 3; i++) {
            mw_widget_t *r = g_w[ID_RADIO1 + i];
            if (r && r->checked) {
                gw_fmt_pair(buf, (int)sizeof(buf), "Выбрано: ", r->text, 0, 0);
                sb_set(0, buf);
                break;
            }
        }
        break;

    case MW_LISTBOX:
        if (w->items && w->selected >= 0 && w->selected < w->count) {
            gw_fmt_pair(buf, (int)sizeof(buf), "ListBox: ",
                        w->items[w->selected].label, 0, 0);
            sb_set(1, buf);
        }
        break;

    case MW_COMBOBOX:
        /* Текст уже обновлён библиотекой при выборе пункта; при ручном
         * вводе не перезаписываем его выбранным пунктом. */
        if (m & MW_CH_SELECT) {
            if (w->items && w->selected >= 0 && w->selected < w->count) {
                mw_set_text(w, w->items[w->selected].label);
                w->text_len = gw_slen(w->text);
            }
        }
        gw_fmt_pair(buf, (int)sizeof(buf), "ComboBox: ", w->text, 0, 0);
        sb_set(1, buf);
        break;

    case MW_SCROLLBAR:
        gw_fmt_int(buf, (int)sizeof(buf), "Значение: ", w->value);
        if (g_w[ID_SCROLLVAL]) {
            mw_set_text(g_w[ID_SCROLLVAL], buf);
            mw_clear_changed(g_w[ID_SCROLLVAL]);
        }
        sb_set(1, buf);
        break;

    case MW_MDI_CLIENT:
        if (m & MW_CH_MDI) {
            int sel = w->selected;
            if (w->items && sel >= 0 && sel < w->count) {
                if (w->items[sel].flags & MW_ITEM_HIDDEN)
                    sb_set(0, "MDI: окно закрыто");
                else {
                    gw_fmt_pair(buf, (int)sizeof(buf), "MDI: ",
                                w->items[sel].label, 0, 0);
                    sb_set(0, buf);
                }
            } else {
                sb_set(0, "MDI: нет активного окна");
            }
        }
        break;

    case MW_TREEVIEW:
        if (w->items && w->selected >= 0 && w->selected < w->count) {
            gw_fmt_pair(buf, (int)sizeof(buf), "TreeView: ",
                        w->items[w->selected].label, 0, 0);
            sb_set(1, buf);
        }
        break;

    case MW_LISTVIEW:
        if (w->items && w->selected >= 0 && w->selected < w->count) {
            gw_fmt_pair(buf, (int)sizeof(buf), "ListView: ",
                        w->items[w->selected].label, " — ",
                        w->items[w->selected].detail);
            sb_set(1, buf);
        }
        break;

    case MW_HEADER:
        gallery_sort_listview(w);
        {
            int col = w->selected;
            if (col < 0 || col >= w->count) col = 0;
            gw_copy(buf, (int)sizeof(buf), "Сортировка: ");
            if (w->items && col < w->count) {
                int pos = gw_slen(buf);
                gw_append(buf, (int)sizeof(buf), &pos, w->items[col].label);
            }
            sb_set(1, buf);
            gw_copy(buf, (int)sizeof(buf), w->sort_dir ? "по убыванию"
                                                       : "по возрастанию");
            sb_set(0, buf);
        }
        break;

    case MW_DATEPICKER:
        if (g_w[ID_MONTHCAL]) {
            mw_date_set(g_w[ID_MONTHCAL], w->year, w->month, w->day);
            mw_clear_changed(g_w[ID_MONTHCAL]);
        }
        gw_fmt_date(buf, (int)sizeof(buf), "Дата: ",
                    w->year, w->month, w->day);
        sb_set(1, buf);
        break;

    case MW_MONTHCAL:
        if (g_w[ID_DATEPICKER]) {
            mw_date_set(g_w[ID_DATEPICKER], w->year, w->month, w->day);
            mw_clear_changed(g_w[ID_DATEPICKER]);
        }
        gw_fmt_date(buf, (int)sizeof(buf), "Дата: ",
                    w->year, w->month, w->day);
        sb_set(1, buf);
        break;

    case MW_UPDOWN: {
        int v = w->value;
        mw_widget_t *ed = g_w[ID_EDIT_NUM];
        if (v < w->minv) v = w->minv;
        if (v > w->maxv) v = w->maxv;
        gw_fmt_int(buf, (int)sizeof(buf), "", v);
        if (ed) {
            mw_set_text(ed, buf);
            ed->text_len = gw_slen(ed->text);
            mw_clear_changed(ed);
        }
        gw_fmt_int(buf, (int)sizeof(buf), "Счётчик: ", v);
        sb_set(1, buf);
        break;
    }

    case MW_HOTKEY:
        if (m & MW_CH_HOTKEY) {
            if (w->key) {
                char kb[64];
                kb[0] = '\0';
                mw_hotkey_format(w->mods, w->key, kb, (int)sizeof(kb));
                mw_set_text(w, kb);
                w->text_len = gw_slen(w->text);
                gw_fmt_pair(buf, (int)sizeof(buf), "Горячая клавиша: ",
                            kb, 0, 0);
                sb_set(1, buf);
            } else {
                mw_set_text(w, "Нажмите...");
                w->text_len = gw_slen(w->text);
                sb_set(1, "Горячая клавиша не задана");
            }
        }
        break;

    case MW_IPADDRESS:
        if (m & (MW_CH_IP | MW_CH_EDIT)) {
            gw_fmt_ip(buf, (int)sizeof(buf), "IP: ",
                      w->ip[0], w->ip[1], w->ip[2], w->ip[3]);
            sb_set(1, buf);
        }
        break;

    case MW_PAGER:
        if (m & MW_CH_PAGER) {
            int pg = w->value;
            if (pg < 0) pg = 0;
            if (pg > 2) pg = 2;
            gw_copy(buf, (int)sizeof(buf), "Страница: ");
            {
                int pos = gw_slen(buf);
                gw_append_int(buf, (int)sizeof(buf), &pos, pg + 1);
                gw_append(buf, (int)sizeof(buf), &pos, " из 3");
            }
            if (g_w[ID_PAGER_VAL]) {
                mw_set_text(g_w[ID_PAGER_VAL], buf);
                mw_clear_changed(g_w[ID_PAGER_VAL]);
            }
            sb_set(1, buf);
        }
        break;

    case MW_ANIMATION:
        if (m & MW_CH_ANIM) {
            if (g_w[ID_ANIM_VAL]) {
                mw_set_text(g_w[ID_ANIM_VAL],
                            w->playing ? "Анимация: играет"
                                       : "Анимация: пауза");
                mw_clear_changed(g_w[ID_ANIM_VAL]);
            }
            sb_set(1, w->playing ? "Анимация: воспроизведение"
                                 : "Анимация: пауза");
        }
        break;

    case MW_REBAR:
        if (m & MW_CH_SELECT) {
            int idx = w->selected;
            if (w->items && idx >= 0 && idx < w->count) {
                gw_fmt_pair(buf, (int)sizeof(buf), "ReBar: ",
                            w->items[idx].label, 0, 0);
                sb_set(0, buf);
                gw_fmt_int(buf, (int)sizeof(buf), "Банд: ", idx + 1);
                sb_set(1, buf);
            }
        }
        break;

    case MW_TOOLBAR:
        if (m & MW_CH_CLICK) {
            int idx = w->selected;
            if (idx < 0 || idx >= w->count) idx = w->value;
            if (w->items && idx >= 0 && idx < w->count) {
                const char *lbl = w->items[idx].label;
                if (w->items[idx].level == 1 ||
                    (lbl[0] == '|' && lbl[1] == '\0')) {
                    sb_set(0, "Toolbar: разделитель");
                } else {
                    gw_fmt_pair(buf, (int)sizeof(buf), "Инструмент: ",
                                lbl, 0, 0);
                    sb_set(0, buf);
                }
            }
        }
        break;

    case MW_TABCONTROL:
        if (m & MW_CH_TAB) {
            int sel = w->selected;
            if (sel < 0) sel = 0;
            if (sel > 3) sel = 3;
            g_page = sel;
            gallery_apply_page();
            if (w->items && sel < w->count) {
                gw_fmt_pair(buf, (int)sizeof(buf), "Вкладка: ",
                            w->items[sel].label, 0, 0);
                sb_set(0, buf);
            }
        }
        break;

    default:
        break;
    }

    mw_clear_changed(w);
}

/* --- ввод ----------------------------------------------------------------- */

static void gallery_process_input(const mw_input_t *in)
{
    mw_widget_t *ch = mw_ctx_event(&g_ctx, in);
    if (ch) gallery_sync(ch);
    g_redraw = 1;
}

static void gallery_event(const MeteoritEvent *ev)
{
    mw_input_t in;

    if (!ev) return;
    memset(&in, 0, sizeof(in));

    if (ev->type == METEORIT_EVENT_MOUSE_MOVE) {
        in.type = MW_EV_MOVE;
        in.x = ev->x;
        in.y = ev->y;
    } else if (ev->type == METEORIT_EVENT_MOUSE_BUTTON) {
        if (ev->button != 0 && ev->button != 1) return;
        in.type = ev->pressed ? MW_EV_DOWN : MW_EV_UP;
        in.x = ev->x;
        in.y = ev->y;
        in.button = ev->button;
    } else if (ev->type == METEORIT_EVENT_MOUSE_WHEEL) {
        in.type = MW_EV_WHEEL;
        in.x = ev->x;
        in.y = ev->y;
        in.wheel = ev->wheel > 0 ? 1 : -1;
    } else if (ev->type == METEORIT_EVENT_KEY) {
        if (!ev->pressed) return;
        in.type = MW_EV_KEY;
        in.key = ev->key;
        in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint
                           ? ev->codepoint
                           : (uint32_t)(unsigned char)ev->text[0];
        in.mods = ev->mods;
    } else {
        return;
    }

    gallery_process_input(&in);
}

/* --- синхронизация поверхности окна -------------------------------------- */

/* Meteorit меняет back-буфер после present(); DGL-контекст и mg_canvas
 * должны указывать на актуальный буфер, иначе следующий кадр рисуется в
 * уже отправленный буфер, а на экран попадает чёрный/старый. */
static int gallery_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    int resized;

    if (!g_win || !g_dgl) return -1;
    s = meteorit_window_surface(g_win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    if (g_cv.pixels == s->pixels && g_cv.width == s->width &&
        g_cv.height == s->height && g_cv.pitch == s->pitch &&
        g_cv.format == s->format)
        return 0;
    resized = (g_win_w != s->width || g_win_h != s->height);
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
    if (resized)
        gallery_layout();
    return 0;
}

/* --- основной цикл -------------------------------------------------------- */

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    int want_w, want_h;
    int i;
    (void)drive;

    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        delta_serial_print("WIDGETS GALLERY: FAIL no Meteorit display\n");
        if (g_dpy) meteorit_shutdown(g_dpy);
        return 1;
    }

    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    want_w = (int)di.width - 120;
    want_h = (int)di.height - 140;
    if (want_w > GW_MAX_W) want_w = GW_MAX_W;
    if (want_h > GW_MAX_H) want_h = GW_MAX_H;
    if (want_w < GW_MIN_W) want_w = GW_MIN_W;
    if (want_h < GW_MIN_H) want_h = GW_MIN_H;
    wd.x = ((int)di.width - want_w) / 2;
    wd.y = ((int)di.height - want_h) / 2;
    if (wd.x < 0) wd.x = 0;
    if (wd.y < 0) wd.y = 0;
    wd.width = (unsigned)want_w;
    wd.height = (unsigned)want_h;
    gw_copy(wd.title, (int)sizeof(wd.title), GW_TITLE);
    gw_copy(wd.icon, (int)sizeof(wd.icon), GW_ICON);
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("WIDGETS GALLERY: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, GW_TITLE);
    (void)meteorit_window_set_icon(g_win, GW_ICON);
    (void)meteorit_window_set_buttons(g_win, METEORIT_WINDOW_BUTTON_MIN |
                                      METEORIT_WINDOW_BUTTON_MAX |
                                      METEORIT_WINDOW_BUTTON_CLOSE);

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
        delta_serial_print("WIDGETS GALLERY: FAIL font\n");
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

    gallery_init_items();
    mw_ctx_init(&g_ctx, 0);
    gallery_create();
    gallery_layout();
    gallery_apply_page();
    for (i = 0; i < g_ctx.count && i < MW_MAX_WIDGETS; i++)
        mw_clear_changed(&g_ctx.widgets[i]);
    g_last_ms = delta_uptime_ms();
    g_redraw = 1;
    delta_serial_print("WIDGETS GALLERY READY\n");

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                g_running = 0;
            } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
                unsigned nw = ev.width, nh = ev.height;
                if (nw < (unsigned)GW_MIN_W) nw = (unsigned)GW_MIN_W;
                if (nh < (unsigned)GW_MIN_H) nh = (unsigned)GW_MIN_H;
                if (ev.width > 0u && ev.height > 0u)
                    (void)meteorit_window_set_rect(g_win, ev.x, ev.y,
                                                   nw, nh);
                (void)gallery_sync_surface();
                g_redraw = 1;
            } else {
                gallery_event(&ev);
            }
        }

        if (mw_ctx_is_animating(&g_ctx)) {
            uint32_t now = delta_uptime_ms();
            int dt = (int)(now - g_last_ms);
            if (dt < 0) dt = 0;
            if (dt > 100) dt = 100;
            g_last_ms = now;
            if (dt <= 0) dt = 16;
            mw_ctx_tick(&g_ctx, dt);
            g_redraw = 1;
        } else {
            g_last_ms = delta_uptime_ms();
        }

        if (g_redraw) {
            (void)gallery_sync_surface();
            mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, g_theme.window_bg);
            mw_ctx_draw(&g_ctx, &g_cv);
            (void)meteorit_window_present(g_win, g_frame++);
            g_redraw = 0;
        }

        if (!got) delta_sleep_idle(16);
    }

    delta_serial_print("WIDGETS GALLERY: QUIT\n");
    mw_ctx_free_images(&g_ctx);
    if (g_font) dglFontFree(g_font);
    if (g_dgl) dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    return 0;
}
