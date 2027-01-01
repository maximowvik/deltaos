#ifndef METERORIT_WIDGETS_H
#define METERORIT_WIDGETS_H

#include <stdint.h>
#include "meteorit_gui.h"

/* libmeterorit-widgets — набор классических Win32-подобных виджетов
 * для DeltaOS/Meteorit (пункт 5.4). Библиотека повторяет документированные
 * элементы user32 (STATIC, EDIT, BUTTON, LISTBOX, COMBOBOX, SCROLLBAR,
 * MDICLIENT) и comctl32 (Progress, Trackbar, TreeView, ListView, TabControl,
 * StatusBar, Toolbar, DatePicker, MonthCalendar, HotKey, UpDown, Header,
 * Rebar, Pager, Animation, IPAddress). Внутренние DirectUI/UWP-элементы
 * сознательно не реализуются: они не документированы.
 *
 * Модель простая и без динамической памяти: приложение создаёт виджеты
 * в своём статическом массиве через mw_add(), передаёт им массивы
 * mw_item_t (если нужны строки/пункты) и вызывает mw_ctx_event() для
 * ввода и mw_ctx_draw() для отрисовки. Состояние виджета открыто в
 * структуре mw_widget_t; об изменении сообщает битовая маска changed.
 *
 * Логика (meterorit_widgets.c) не зависит от DGL и тестируется на host;
 * отрисовка (meterorit_widgets_draw.c) использует libmeteorit-gui. */

#define MW_MAX_WIDGETS   160
#define MW_TEXT_MAX      128
#define MW_MAX_PARTS     8
#define MW_MAX_CHILDREN  16

/* Флаги виджета (mw_widget_t.flags). */
#define MW_F_VISIBLE    0x1u
#define MW_F_DISABLED   0x2u
#define MW_F_READONLY   0x4u

/* Биты mw_widget_t.changed — что изменилось после последнего события. */
#define MW_CH_NONE      0x0000u
#define MW_CH_VALUE     0x0001u  /* value/позиция полосы/прогресса/трекбара */
#define MW_CH_CHECK     0x0002u  /* checkbox/radio */
#define MW_CH_CLICK     0x0004u  /* button/toolbar */
#define MW_CH_TEXT      0x0008u  /* edit/combobox текст */
#define MW_CH_SELECT    0x0010u  /* listbox/listview/tree/header/rebar */
#define MW_CH_TAB       0x0020u  /* tab control */
#define MW_CH_DATE      0x0040u  /* date picker/month calendar */
#define MW_CH_HOTKEY    0x0080u  /* hot key */
#define MW_CH_IP        0x0100u  /* ip address */
#define MW_CH_ANIM      0x0200u  /* animation play/pause */
#define MW_CH_OPEN      0x0400u  /* combobox dropdown */
#define MW_CH_MDI       0x0800u  /* MDI active/close/move */
#define MW_CH_PAGER     0x1000u  /* pager page */
#define MW_CH_SCROLL    0x2000u  /* scrollbar */
#define MW_CH_EDIT      0x4000u  /* текст изменён пользователем (edit/ip) */
#define MW_CH_CLOSE     0x8000u  /* MW_WINDOW: нажата кнопка закрытия */
#define MW_CH_WINDOW    0x10000u /* MW_WINDOW: перемещено/мин/макс/кнопка */
#define MW_CH_HOVER     0x20000u /* наведение указателя изменилось */

typedef enum {
    MW_STATIC = 0,
    MW_EDIT,
    MW_BUTTON,
    MW_CHECKBOX,
    MW_RADIO,
    MW_GROUPBOX,
    MW_LISTBOX,
    MW_COMBOBOX,
    MW_SCROLLBAR,
    MW_MDI_CLIENT,
    MW_PROGRESS,
    MW_TRACKBAR,
    MW_TREEVIEW,
    MW_LISTVIEW,
    MW_TABCONTROL,
    MW_STATUSBAR,
    MW_TOOLBAR,
    MW_DATEPICKER,
    MW_MONTHCAL,
    MW_HOTKEY,
    MW_UPDOWN,
    MW_HEADER,
    MW_REBAR,
    MW_PAGER,
    MW_ANIMATION,
    MW_IPADDRESS,
    /* Расширение для классических Win32-меню и многострочного редактора. */
    MW_MULTIEDIT,
    MW_MENUBAR,
    MW_MENU,
    /* Расширение: изображения, окно, контейнеры и распорка. */
    MW_IMAGE,
    MW_ICONBUTTON,
    MW_ICONTEXTBUTTON,
    MW_WINDOW,
    MW_VLAYOUT,
    MW_HLAYOUT,
    MW_SPACER,
    MW_TYPE_COUNT
} mw_type_t;

/* Стили MW_IMAGE (масштабирование внутри rect). */
#define MW_IMAGE_CENTER   0  /* натуральный размер по центру */
#define MW_IMAGE_FIT      1  /* вписать с сохранением пропорций */
#define MW_IMAGE_STRETCH  2  /* растянуть на весь rect */

/* Кнопки MW_WINDOW (битовая маска в field style).
 * MW_WIN_MIN / MW_WIN_MAX показывают или скрывают свернуть/развернуть;
 * кнопка закрытия видна всегда (MW_WIN_CLOSE оставлен для совместимости). */
#define MW_WIN_CLOSE      0x1
#define MW_WIN_MIN        0x2
#define MW_WIN_MAX        0x4
#define MW_WIN_ALL        (MW_WIN_CLOSE | MW_WIN_MIN | MW_WIN_MAX)
/* Коды нажатой кнопки окна (mw_widget_t.selected после MW_CH_WINDOW). */
#define MW_WINDOW_BTN_MIN   1
#define MW_WINDOW_BTN_MAX   2
#define MW_WINDOW_BTN_CLOSE 3

/* Стили контейнеров: рамка/подсветка для наглядности. */
#define MW_LAYOUT_FRAME   0x1
#define MW_SPACER_VISIBLE 0x1

/* Стили MW_STATIC. */
#define MW_STATIC_TEXT   0
#define MW_STATIC_ICON   1  /* value: 0=info, 1=check, 2=warning */
#define MW_STATIC_FRAME  2  /* утопленная рамка-панель */
#define MW_STATIC_BANNER 3  /* вертикальная панель классического меню */
#define MW_STATIC_EXPLORER 4 /* левая панель проводника Windows 98 */
#define MW_STATIC_SEP    5  /* вертикальный/горизонтальный разделитель */
#define MW_STATIC_DISPLAY 6 /* тёмный дисплей медиаплеера (чёрный фон, белый текст) */

/* Стиль MW_BUTTON / MW_ICONTEXTBUTTON: плоский пункт меню вместо кнопки. */
#define MW_BUTTON_MENU   0x10
/* Стиль MW_ICONTEXTBUTTON: крупная иконка с подписью в сетке файлов. */
#define MW_BUTTON_GRID   0x20
/* Стиль меню: справа рисуется треугольная стрелка подменю. */
#define MW_BUTTON_SUBMENU 0x40
/* Стиль кнопки панели инструментов: иконка сверху, подпись снизу. */
#define MW_BUTTON_TOOLBAR 0x80

/* Стиль адресной строки проводника: иконка слева в COMBOBOX. */
#define MW_COMBO_ADDRESS 0x01

/* Желаемая форма курсора при наведении на виджет (совпадает с MD_CURSOR_*). */
#define MW_CURSOR_ARROW 0
#define MW_CURSOR_TEXT  1
#define MW_CURSOR_HAND  2

/* Стили MW_SCROLLBAR (ориентация задаётся vertical). */
#define MW_SCROLL_HORZ   0
#define MW_SCROLL_VERT   1

#define MW_ITEM_HIDDEN   0x1  /* пункт скрыт (MDI-окно закрыто) */
#define MW_ITEM_SEPARATOR 0x2 /* MW_MENU: разделитель пунктов */
#define MW_ITEM_DISABLED  0x4 /* MW_MENU: недоступный пункт */
#define MW_ITEM_CHECKED   0x8 /* MW_MENU: отметка слева от пункта */

/* Один пункт списка/дерева/таблицы/вкладок/панели. */
typedef struct mw_item {
    char label[56];
    char detail[40];
    int level;      /* TreeView: глубина 0.., ListView: не используется */
    int expanded;   /* TreeView: узел раскрыт */
    int width;      /* Header/Rebar: ширина колонки/банда, 0 — авто */
    int x, y, w, h; /* MDI: геометрия дочернего окна внутри клиента */
    int flags;      /* MW_ITEM_HIDDEN */
} mw_item_t;

/* Виджет. Поля общие для всех типов; неиспользуемые игнорируются.
 * Инициализируйте через mw_add()/mw_widget_init(), затем заполняйте
 * нужные поля (text, items, value, checked, ...). */
typedef struct mw_widget {
    mw_type_t type;
    int id;                 /* идентификатор для приложения */
    mg_rect_t rect;         /* прямоугольник в координатах окна */
    unsigned flags;         /* MW_F_* */
    unsigned changed;       /* MW_CH_* (накапливается до mw_clear_changed) */
    int focused;            /* 1 — виджет в фокусе ввода */
    int hover;              /* 1 — указатель наведён на виджет */

    char text[MW_TEXT_MAX]; /* подпись/буфер EDIT/поле COMBOBOX/др. */
    char subtext[MW_TEXT_MAX]; /* вторая строка/описание (STATIC_EXPLORER) */
    int text_len;           /* длина буфера в байтах (EDIT/COMBOBOX) */
    int cursor;             /* позиция курсора в байтах (EDIT/IP: сегмент) */

    int value, minv, maxv;  /* значение и диапазон (trackbar/progress/scrollbar/
                             * pager/updown/animation icon static) */
    int page;               /* размер видимой страницы (scrollbar) */
    int checked;            /* checkbox/radio */
    int group;              /* группа радиокнопок (одинаковый group) */
    int pressed;            /* нажато/раскрыто (кнопка, combobox, анимация) */
    int selected;           /* выбранный пункт/колонка/таб/банда/MDI-окно */
    int top;                /* первый видимый пункт списка */
    int count;              /* число пунктов в items */
    mw_item_t *items;       /* массив пунктов (принадлежит приложению) */
    int item_cap;           /* ёмкость массива items */
    int vertical;           /* ориентация (scrollbar/trackbar/progress) */
    int password;           /* EDIT: показывать '*' */
    int style;              /* MW_STATIC_* или запасной стиль */
    int playing;            /* ANIMATION: воспроизведение */
    int frame;              /* ANIMATION: текущий кадр */
    int tick_ms;            /* ANIMATION: накопленное время кадра */
    unsigned mods;          /* HOTKEY: METEORIT_MOD_* */
    int key;                /* HOTKEY: код клавиши */
    int year, month, day;   /* DATEPICKER/MONTHCAL: выбранная дата */
    int sel_part;           /* DATEPICKER: 0=день,1=месяц,2=год; IP: октет */
    int edit_len;           /* IP: число введённых цифр в октете */
    int ip[4];              /* IPADDRESS: четыре октета 0..255 */
    int sort_dir;           /* HEADER: 0=по возрастанию, 1=по убыванию */
    int buddy_id;           /* UPDOWN: id связанного EDIT (или -1) */
    int part_w[MW_MAX_PARTS]; /* STATUSBAR: ширины частей (0 — авто) */

    /* MW_MULTIEDIT: внешний UTF-8 буфер, выделение и прокрутка.
     * buf == NULL — используется встроенный text[] (для небольших полей).
     * vscroll_id/hscroll_id — связанные MW_SCROLLBAR (или -1). */
    char *buf;
    int buf_cap;
    int sel_active;
    int sel_anchor;
    int scroll_x, scroll_y;  /* прокрутка в видимых колонках/строках */
    int vscroll_id, hscroll_id;
    int goal_col;            /* желаемая колонка при движении вверх/вниз */

    /* Изображение: MW_IMAGE, MW_ICONBUTTON, MW_ICONTEXTBUTTON, MW_WINDOW.
     * Путь к файлу (png/jpg/svg/ico), кэш декодера и режим масштабирования
     * (style для MW_IMAGE: MW_IMAGE_*). */
    char image_path[256];
    void *image_data;       /* внутренний кэш mw_bitmap_t */
    int image_w, image_h;
    int image_state;        /* 0 — не загружено, 1 — загружено, -1 — ошибка */

    /* Контейнеры: MW_VLAYOUT, MW_HLAYOUT и MW_WINDOW.
     * child_ids — дочерние виджеты (по id), pad/gap — отступы layout. */
    int child_ids[MW_MAX_CHILDREN];
    int child_count;
    int pad, gap;

    /* Внутреннее состояние drag/наведения. Приложение не трогает. */
    int drag_active;
    int drag_x, drag_y;
    int drag_index;
} mw_widget_t;

typedef struct mw_context {
    mg_theme_t theme;
    mw_widget_t widgets[MW_MAX_WIDGETS];
    int count;
    int cell_w, cell_h;     /* метрики шрифта (по умолчанию 12x24) */
    int px, py;             /* последняя позиция курсора */
    int mouse_down;
    mw_widget_t *active;    /* виджет, захвативший мышь */
    mw_widget_t *focus;     /* виджет с клавиатурным фокусом */
    int hover_id;           /* id/индекс наведения (внутреннее) */
} mw_context_t;

/* Типы входа mw_input_t. */
#define MW_EV_MOVE   1
#define MW_EV_DOWN   2
#define MW_EV_UP     3
#define MW_EV_WHEEL  4
#define MW_EV_KEY    5  /* только нажатие клавиши (оставим авто-повтор) */
#define MW_EV_TEXT   6  /* Unicode codepoint */
#define MW_EV_TICK   7  /* dt_ms — для анимации */

typedef struct mw_input {
    int type;
    int x, y;               /* координаты мыши (локальные окну) */
    int button;             /* 1 — левая кнопка */
    int key;                /* код клавиши evdev (см. MW_KEY_*) */
    unsigned mods;          /* METEORIT_MOD_CTRL/SHIFT/ALT */
    uint32_t codepoint;     /* MW_EV_TEXT: печатный символ */
    int wheel;              /* MW_EV_WHEEL: +1 вверх, -1 вниз */
    int dt_ms;              /* MW_EV_TICK: прошедшие миллисекунды */
} mw_input_t;

/* Коды клавиш (evdev, как в MeteoritEvent.key). */
#define MW_KEY_ESC       1
#define MW_KEY_1         2
#define MW_KEY_0         11
#define MW_KEY_BACKSPACE 14
#define MW_KEY_TAB       15
#define MW_KEY_Q         16
#define MW_KEY_A         30
#define MW_KEY_ENTER     28
#define MW_KEY_CTRL      29
#define MW_KEY_SHIFT     42
#define MW_KEY_Z         44
#define MW_KEY_ALT       56
#define MW_KEY_SPACE     57
#define MW_KEY_F1        59
#define MW_KEY_F10       68
#define MW_KEY_F11       87
#define MW_KEY_F12       88
#define MW_KEY_HOME      102
#define MW_KEY_UP        103
#define MW_KEY_PAGEUP    104
#define MW_KEY_LEFT      105
#define MW_KEY_RIGHT     106
#define MW_KEY_END       107
#define MW_KEY_DOWN      108
#define MW_KEY_PAGEDOWN  109
#define MW_KEY_DELETE    111

/* --- Инициализация и наполнение ------------------------------------------ */

void mw_ctx_init(mw_context_t *ctx, const mg_theme_t *theme);
void mw_ctx_set_metrics(mw_context_t *ctx, int cell_w, int cell_h);
mw_widget_t *mw_add(mw_context_t *ctx, mw_type_t type, int id,
                    int x, int y, int wd, int ht);
mw_widget_t *mw_find(mw_context_t *ctx, int id);
void mw_widget_init(mw_widget_t *w, mw_type_t type, int id,
                    int x, int y, int wd, int ht);
void mw_set_text(mw_widget_t *w, const char *text);
void mw_set_subtext(mw_widget_t *w, const char *text);
void mw_item_init(mw_item_t *item, const char *label,
                  const char *detail, int level);
void mw_set_items(mw_widget_t *w, mw_item_t *items, int count, int cap);
void mw_set_visible(mw_widget_t *w, int visible);
void mw_set_enabled(mw_widget_t *w, int enabled);
void mw_set_readonly(mw_widget_t *w, int readonly);
void mw_clear_changed(mw_widget_t *w);
void mw_set_range(mw_widget_t *w, int minv, int maxv, int value);
void mw_set_focus(mw_context_t *ctx, int id);

/* MW_MULTIEDIT: привязать внешний буфер и работать с выделением/прокруткой. */
void mw_multiedit_bind(mw_widget_t *w, char *buf, int cap, int len);
void mw_multiedit_set_length(mw_widget_t *w, int len);
void mw_multiedit_select_all(mw_widget_t *w);
int  mw_multiedit_selection(const mw_widget_t *w, int *lo, int *hi);
int  mw_multiedit_delete_selection(mw_widget_t *w);
int  mw_multiedit_insert(mw_widget_t *w, const char *data, int len);
int  mw_multiedit_copy(const mw_widget_t *w, char *out, int cap);
int  mw_multiedit_line_count(const mw_widget_t *w);
void mw_multiedit_ensure_visible(mw_context_t *ctx, mw_widget_t *w);
void mw_multiedit_sync_scroll(mw_context_t *ctx, mw_widget_t *w);
void mw_statusbar_set(mw_widget_t *w, int part, const char *text);
void mw_date_set(mw_widget_t *w, int year, int month, int day);
void mw_ip_set(mw_widget_t *w, int a, int b, int c, int d);

/* Изображение: путь к файлу .png/.jpg/.svg/.ico; декодирование выполняется
 * лениво при первой отрисовке (meterorit_widgets_image.c). Освобождение
 * кэша — mw_ctx_free_images() при завершении программы. */
void mw_set_image(mw_widget_t *w, const char *path);
/* Установить готовые пиксели 0xAARRGGBB (владение pixels переходит
 * виджету; освобождается через delta_free). pixels == 0 — очистить. */
void mw_set_image_pixels(mw_widget_t *w, int width, int height,
                         uint32_t *pixels);
void mw_ctx_free_images(mw_context_t *ctx);

/* Контейнеры и layout:
 *   mw_layout_add(container, child_id) — добавить дочерний виджет по id
 *     в layout (MW_VLAYOUT/MW_HLAYOUT) или в MW_WINDOW;
 *   mw_layout_apply(ctx, layout_id) — пересчитать геометрию детей layout;
 *   mw_layout_apply_widget(ctx, w) — то же по указателю;
 *   mw_window_client_rect(w, out) — клиентская область окна (без рамки и
 *     заголовка), куда размещают содержимое.
 * У layout pad/gap задаются в полях pad/gap; MW_SPACER растягивается,
 * если value > 0 (вес), иначе занимает свой rect.w/rect.h. */
int mw_layout_add(mw_widget_t *container, int child_id);
void mw_layout_apply(mw_context_t *ctx, int layout_id);
/* Природный размер виджета по его содержимому: текст кнопки/подписи,
 * картинка/иконка, суммарный размер вложенного layout и т.д. Layout
 * использует его при раскладке, поэтому подпись или кнопка сами
 * отодвигают следующие элементы. */
void mw_widget_preferred_size(const mw_context_t *ctx, const mw_widget_t *w,
                              int *out_w, int *out_h);
void mw_layout_apply_widget(mw_context_t *ctx, mw_widget_t *layout);
void mw_window_client_rect(const mw_widget_t *w, mg_rect_t *out);

/* --- Даты и горячие клавиши (общие утилиты) ------------------------------ */

int mw_date_days_in_month(int year, int month);
int mw_date_weekday(int year, int month, int day); /* 0=Пн .. 6=Вс */
void mw_date_add_days(int *year, int *month, int *day, int delta);
void mw_date_add_months(int *year, int *month, int *day, int delta);
void mw_hotkey_format(unsigned mods, int key, char *out, int cap);
void mw_key_name(int key, char *out, int cap);

/* --- Ввод и отрисовка ---------------------------------------------------- */

/* Обработать одно событие. Возвращает виджет, состояние которого
 * изменилось (или NULL). Биты changed выставлены на этом виджете. */
mw_widget_t *mw_ctx_event(mw_context_t *ctx, const mw_input_t *in);
/* Форма курсора в точке (x,y): рука над кнопками/ссылками/пунктами,
 * текстовый курсор над полями ввода, иначе стрелка. */
int mw_cursor_at(const mw_context_t *ctx, int x, int y);
void mw_ctx_tick(mw_context_t *ctx, int dt_ms);
int mw_ctx_is_animating(const mw_context_t *ctx);

void mw_ctx_draw(mw_context_t *ctx, mg_canvas_t *cv);
void mw_widget_draw(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w);

#endif /* METERORIT_WIDGETS_H */
