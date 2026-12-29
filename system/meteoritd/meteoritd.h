#ifndef DELTA_METEORITD_H
#define DELTA_METEORITD_H

#include <stdint.h>
#include <stddef.h>
#include "drivers/gpu/delta_fmt.h"
#include "meteorit/memobj.h"
#include "../meteorit2d/include/meteorit2d_region.h"

/* meteoritd — системный композитор DeltaOS (этап 3 Meteorit).
 *
 * Ядро композитинга не зависит от ОС и тестируется на хосте:
 * scene graph поверхностей, z-order, объединение damage rects,
 * double/triple buffering, курсорный слой, маршрутизация ввода с
 * implicit grab и атомарный modeset.
 *
 * Протокол управления/данных между клиентами и демоном описан в
 * meteoritd_ipc.h и переносит сообщения mbus (этап 2) через
 * per-process mailbox DeltaIPC. */

#define MD_MAX_SURFACES     16u
#define MD_MAX_SURFACES_PER_CLIENT 8u
#define MD_MAX_DAMAGE       64u
#define MD_MAX_BUFFERS      3u
#define MD_MAX_PENDING      2u
#define MD_MAX_FENCES       128u
#define MD_MAX_BUFFER_BYTES (32u * 1024u * 1024u)

/* Права на поверхности/память (ACL). Владелец по умолчанию имеет все. */
#define MD_RIGHT_READ       0x0001u
#define MD_RIGHT_WRITE      0x0002u
#define MD_RIGHT_DISPLAY    0x0004u
#define MD_RIGHT_COMPUTE    0x0008u
#define MD_RIGHT_ALL        (MD_RIGHT_READ | MD_RIGHT_WRITE | \
                             MD_RIGHT_DISPLAY | MD_RIGHT_COMPUTE)

#define MD_OK               0
#define MD_ERR_INVALID     -1
#define MD_ERR_NOT_FOUND   -2
#define MD_ERR_NO_RESOURCES -3
#define MD_ERR_STALE_GEN   -4
#define MD_ERR_QUEUE_FULL  -5
#define MD_ERR_UNSUPPORTED -6
#define MD_ERR_BUSY        -7
#define MD_ERR_DENIED      -8

/* Legacy-имена форматов meteoritd (10.1.3): канонические значения —
 * DELTA_FMT_* из drivers/gpu/delta_fmt.h; MC_FMT_* оставлены алиасами. */
#define MD_FMT_RGB          DELTA_FMT_XRGB8888_LE
#define MD_FMT_BGR          DELTA_FMT_XBGR8888_LE
#define MD_FMT_ARGB         DELTA_FMT_ARGB8888_LE

/* Типы ввода совпадают с MBUS_INPUT_*. */
#define MD_INPUT_KEY        1u
#define MD_INPUT_REL        2u
#define MD_INPUT_ABS        3u
#define MD_INPUT_WHEEL      4u
#define MD_INPUT_BUTTON     5u
#define MD_INPUT_TEXT       6u
#define MD_KEY_PRESSED      0x100u
#define MD_KEY_REPEAT       0x200u
#define MD_MOD_CTRL         1u
#define MD_MOD_SHIFT        2u
#define MD_MOD_CAPS         4u
#define MD_MOD_ALT          8u
#define MD_MOD_ALTGR        16u
#define MD_KEY_LAYOUT_US    0u
#define MD_KEY_LAYOUT_RU    1u
#define MD_KEY_LAYOUT_COUNT 2u

/* Флаги поверхности. */
#define MD_SURF_FOCUSABLE   0x0001u
#define MD_SURF_FULLSCREEN  0x0002u
#define MD_SURF_DECORATED   0x0004u
#define MD_SURF_DIALOG      0x0008u
#define MD_SURF_POPUP       0x0010u
#define MD_SURF_MENU        0x0020u
#define MD_SURF_OVERRIDE_REDIRECT 0x0040u
#define MD_SURF_MAXIMIZED   0x0080u
#define MD_SURF_MINIMIZED   0x0100u
#define MD_SURF_TRANSIENT   0x0200u
#define MD_SURF_MODAL       0x0400u /* системно-модальное окно: блокирует ввод
                                     * остальных окон и затемняет фон */
/* Оконно-модальное окно (всплывающий диалог): блокирует ввод и окрашивает
 * серым фильтром только поверхность parent_surface, не всю систему. */
#define MD_SURF_PARENT_MODAL 0x0800u
#define MD_SURF_ALL_FLAGS   (MD_SURF_FOCUSABLE | MD_SURF_FULLSCREEN | \
                             MD_SURF_DECORATED | MD_SURF_DIALOG | \
                             MD_SURF_POPUP | MD_SURF_MENU | \
                             MD_SURF_OVERRIDE_REDIRECT | MD_SURF_MAXIMIZED | \
                             MD_SURF_MINIMIZED | MD_SURF_TRANSIENT | \
                             MD_SURF_MODAL | MD_SURF_PARENT_MODAL)

/* L1.2 / 5.3: типы и API region вынесены в libmeteorit2d
 * (system/meteorit2d); md_* — совместимые имена композитора. */
typedef m2d_rect_t md_rect_t;
typedef m2d_region_band_t md_region_band_t;
typedef m2d_region_t md_region_t;
#define MD_REGION_MAX M2D_REGION_MAX
#define MD_REGION_MAX_BANDS M2D_REGION_MAX_BANDS

typedef struct md_buffer {
    void *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t format;
    uint32_t size;
    uint32_t mem_id;
    uint32_t acquire_fence_id;
    uint32_t release_fence_id;
    uint32_t commit_seq;
    uint32_t in_use;
    uint32_t age;          /* кадров с последнего использования (buffer age) */
} md_buffer_t;

typedef struct md_surface {
    int used;
    uint32_t id;
    int32_t owner_pid;
    uint32_t generation;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t flags;
    uint32_t rights;       /* MD_RIGHT_* ACL владельца/поверхности */
    uint32_t parent_surface; /* MD_SURF_PARENT_MODAL: id вызывающего окна */
    int32_t z;
    int visible;
    int minimized;
    int focus;
    int maximized;
    int overlay;           /* содержимое выведено через DRM overlay plane */
    int32_t saved_x, saved_y;
    uint32_t saved_w, saved_h;
    char title[32];
    char icon[32];
    uint32_t buttons;      /* MD_BUTTON_* */
    uint32_t cursor_shape; /* MD_CURSOR_* для содержимого окна */

    md_buffer_t buffers[MD_MAX_BUFFERS];
    uint32_t buffer_count;
    uint32_t current_buffer;   /* индекс последнего показанного буфера */
    uint32_t display_seq;      /* commit_seq последнего показанного кадра */
    uint32_t last_commit_seq;  /* последний принятый commit_seq */
    uint32_t acquire_fence_id;
    uint32_t release_fence_id;
    uint32_t release_seq;
    uint32_t frames_presented;
    uint32_t frame_callback_count;

    /* Очередь коммитов (double/triple buffering + backpressure). */
    uint32_t pending_buffer[MD_MAX_PENDING];
    uint32_t pending_seq[MD_MAX_PENDING];
    uint32_t pending_count;

    md_region_t pending_damage[MD_MAX_PENDING];

    /* L1.1: retained-поверхность декораций окна (рамка/заголовок/кнопки).
     * Перерисовывается только при смене заголовка/фокуса/темы/геометрии. */
    void *deco_pixels;
    uint32_t deco_w, deco_h, deco_pitch, deco_format;
    uint64_t deco_stamp;
    int deco_valid;
} md_surface_t;

#define MD_BUTTON_MIN   1u
#define MD_BUTTON_MAX   2u
#define MD_BUTTON_CLOSE 4u
#define MD_BUTTON_ALL   7u

typedef struct md_font_ops {
    int (*glyph)(void *ctx, uint32_t cp, int px, unsigned char *rgb,
                 int *w, int *h, int *adv, int *bx, int *by);
    /* Опционально: только метрики/advance без копирования растра. */
    int (*metrics)(void *ctx, uint32_t cp, int px,
                   int *w, int *h, int *adv, int *bx, int *by);
    int (*ascent)(void *ctx, int px);
    int (*descent)(void *ctx, int px);
} md_font_ops_t;
typedef struct md_icon_ops {
    int (*resolve)(void *ctx, const char *name, const uint32_t **pixels,
                   int *w, int *h);
} md_icon_ops_t;

#define MD_CURSOR_ARROW     0u
#define MD_CURSOR_TEXT      1u
#define MD_CURSOR_HAND      2u
#define MD_CURSOR_WAIT      3u
#define MD_CURSOR_WORKING   4u
#define MD_CURSOR_HELP      5u
#define MD_CURSOR_CROSS     6u
#define MD_CURSOR_SIZE_WE   7u
#define MD_CURSOR_SIZE_NS   8u
#define MD_CURSOR_SIZE_NWSE 9u
#define MD_CURSOR_SIZE_NESW 10u
#define MD_CURSOR_MOVE      11u
#define MD_CURSOR_UNAVAIL   12u
#define MD_CURSOR_COUNT     13u

typedef struct md_cursor {
    int visible;
    int32_t x;
    int32_t y;
    int32_t hot_x;
    int32_t hot_y;
    uint32_t width;
    uint32_t height;
    uint32_t shape;
    uint32_t color;
    uint32_t outline;
    uint8_t bitmap[20][16];
    int has_pixels;
    uint32_t pixels[32 * 32];
    uint32_t content_serial;
} md_cursor_t;

typedef struct md_input_event {
    uint32_t target_surface_id;
    uint32_t type;
    uint32_t code;
    int32_t value;
    int32_t local_x;
    int32_t local_y;
    int32_t screen_x;
    int32_t screen_y;
    uint32_t buttons;
    uint64_t ts_ns;
    int32_t rel_dx;
    int32_t rel_dy;
    int32_t abs_x;
    int32_t abs_y;
    uint32_t mods;
    int32_t pressed;
    uint32_t repeat;
    uint32_t codepoint;
    uint8_t text[4];
    uint32_t text_len;
} md_input_event_t;

/* Оформление WM (загружается из CSS-файлов в /etc). Цвета — 0x00RRGGBB. */
typedef struct md_theme {
    uint32_t desktop_bg;
    uint32_t window_bg;
    uint32_t window_fg;
    uint32_t window_light;
    uint32_t window_shadow;
    uint32_t window_dark;
    uint32_t title_active_bg;
    uint32_t title_active_fg;
    uint32_t title_inactive_bg;
    uint32_t title_inactive_fg;
    uint32_t button_bg;
    uint32_t button_fg;
    uint32_t button_light;
    uint32_t button_shadow;
    uint32_t button_dark;
    uint32_t button_border;
    uint32_t button_hover_bg;
    uint32_t button_hover_fg;
    uint32_t button_hover_border;
    uint32_t button_active_bg;
    uint32_t button_active_fg;
    uint32_t button_active_border;
    uint32_t taskbar_bg;
    uint32_t taskbar_fg;
    uint32_t taskbar_button_bg;
    uint32_t taskbar_button_fg;
    uint32_t taskbar_active_bg;
    uint32_t taskbar_active_fg;
    uint32_t titlebar_h;
    uint32_t title_gap;
    uint32_t border_w;
    uint32_t taskbar_h;
    uint32_t button_w;
    uint32_t button_h;
    uint32_t title_font_px;
    uint32_t button_font_px;
    uint32_t taskbar_font_px;
    uint32_t title_pad;
    uint32_t button_pad;
    uint32_t button_gap;
    uint32_t taskbar_pad;
    uint32_t taskbar_gap;
    uint32_t taskbar_start_w;
    uint32_t start_bg;
    uint32_t start_fg;
    uint32_t start_hover_bg;
    uint32_t start_hover_fg;
    uint32_t start_border;
    uint32_t start_item_h;
    uint32_t start_w;
    uint32_t clock_bg;
    uint32_t clock_fg;
    uint32_t clock_font_px;
    uint32_t clock_w;
    char font_family[56];
} md_theme_t;

/* Части попадания указателя в декорацию окна. */
#define MD_HIT_NONE    0
#define MD_HIT_CONTENT 1
#define MD_HIT_TITLE   2
#define MD_HIT_MIN     3
#define MD_HIT_MAX     4
#define MD_HIT_CLOSE   5
#define MD_HIT_RESIZE_E  6
#define MD_HIT_RESIZE_W  7
#define MD_HIT_RESIZE_S  8
#define MD_HIT_RESIZE_SE 9
#define MD_HIT_RESIZE_SW 10
#define MD_HIT_RESIZE_N  11
#define MD_HIT_RESIZE_NW 12
#define MD_HIT_RESIZE_NE 13
#define MD_TASKBAR_NONE   0
#define MD_TASKBAR_START  1
#define MD_TASKBAR_WINDOW 2

typedef struct md_alloc_ops {
    void *(*alloc)(void *ctx, uint32_t bytes);
    void (*free)(void *ctx, void *ptr);
    void *ctx;
} md_alloc_ops_t;

typedef struct md_compositor {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t format;
    void *fb;
    uint32_t background;
    uint32_t generation;
    uint32_t next_surface_id;
    uint32_t next_fence_id;
    uint32_t signaled_fences[MD_MAX_FENCES];
    uint32_t signaled_fence_count;
    uint32_t frame_seq;

    md_surface_t surfaces[MD_MAX_SURFACES];
    uint32_t order[MD_MAX_SURFACES];
    uint32_t order_count;
    uint32_t focus_surface;
    uint32_t grab_surface;
    uint32_t pointer_grab;
    uint32_t keyboard_grab;
    uint32_t keyboard_layout;
    uint32_t dead_key;      /* активная мёртвая клавиша (0 — нет) */
    uint64_t input_ts_ns;
    uint32_t buttons;
    int32_t pointer_x;
    int32_t pointer_y;

    md_cursor_t cursor;
    md_font_ops_t font;
    void *font_ctx;
    uint32_t font_px;
    md_icon_ops_t icon_ops;
    void *icon_ctx;
    md_region_t damage_region;
    int damage_full;
    uint32_t damage_serial;

    uint32_t dropped_commits;
    uint32_t dropped_events;
    uint32_t evicted_surfaces;
    uint32_t full_frame_fallbacks; /* retained damage → full frame fallback */
    uint32_t composed_frames;
    uint32_t composed_rects;
    uint32_t last_compose_rects;
    uint32_t last_compose_area;

    /* 9.1.2: расширенные счётчики производительности. */
    uint32_t frames_presented;
    uint32_t frames_dropped;
    uint32_t commits;
    uint32_t damage_rects;
    uint32_t damage_area_px;
    uint32_t pixels_cleared;
    uint32_t pixels_blended;
    uint32_t pixels_copied;
    uint32_t bytes_copied_front_back;
    uint32_t ipc_messages;
    uint32_t ipc_roundtrips;
    uint32_t flip_latency_us;
    uint32_t fps_x100;
    uint32_t frame_time_p95_us;
    uint32_t frame_times[32];
    uint32_t frame_time_count;
    uint32_t frame_time_pos;
    uint32_t frame_time_last_us;
    uint32_t direct_scanouts;     /* 9.2.1: fast direct scanout frames */
    uint32_t occlusion_culled;    /* 9.2.3: skipped lower surfaces */

    md_theme_t theme;
    int shell_ui;           /* рисовать декорации/панель задач (режим WM) */
    int external_shell;     /* taskbar/start menu/clock вынесены в meteorit-shell */
    char taskbar_text[48];  /* системная сводка справа на панели задач */
    char taskbar_clock[32]; /* дата/время справа в панели задач */
#define MD_START_MENU_MAX 16u
#define MD_START_MENU_ITEM_MAX 24u
#define MD_START_MENU_TIP_MAX 64u
    int start_menu_open;
    int start_menu_hover;
    uint32_t start_menu_count;
    char start_menu_items[MD_START_MENU_MAX][MD_START_MENU_ITEM_MAX];
    char start_menu_tips[MD_START_MENU_MAX][MD_START_MENU_TIP_MAX];
    char start_menu_icons[MD_START_MENU_MAX][64];
#define MD_START_SUB_MAX 2u
    /* Каскадные подменю «Пуск»: [0] — Programs/Power, [1] — группа Programs.
     * Основное меню при открытии подменю остаётся на экране. */
    int start_submenu_open[MD_START_SUB_MAX];
    int start_submenu_parent[MD_START_SUB_MAX];
    int start_submenu_hover[MD_START_SUB_MAX];
    uint32_t start_submenu_count[MD_START_SUB_MAX];
    char start_submenu_items[MD_START_SUB_MAX][MD_START_MENU_MAX][MD_START_MENU_ITEM_MAX];
    char start_submenu_icons[MD_START_SUB_MAX][MD_START_MENU_MAX][64];
#define MD_POWER_DIALOG_HIT_NONE 0
#define MD_POWER_DIALOG_HIT_SHUTDOWN 1
#define MD_POWER_DIALOG_HIT_RESTART 2
#define MD_POWER_DIALOG_HIT_OK 3
#define MD_POWER_DIALOG_HIT_CANCEL 4
#define MD_POWER_DIALOG_HIT_HELP 5
#define MD_POWER_DIALOG_HIT_CLOSE 6
    int power_dialog_open;
    int power_dialog_choice; /* 0 — Shut down, 1 — Restart */
    int power_dialog_hover;
    /* Рамка предпросмотра перемещения/ресайза (outline drag): окно не
     * перекомпоновывается на каждый пиксель движения мыши. */
    int preview_active;
    int32_t preview_x, preview_y;
    uint32_t preview_w, preview_h;

    /* Подготовленный, но ещё не применённый режим (атомарный modeset). */
    int modeset_pending;
    uint32_t new_width;
    uint32_t new_height;
    uint32_t new_pitch;
    uint32_t new_format;
    void *new_fb;
    /* 9.5.4: курсор вынесен в DRM cursor plane, serial меняется при
     * любом обновлении позиции/формы/видимости. */
    int cursor_plane;
    uint32_t cursor_serial;

    /* L1.1: retained-поверхности UI (кэш панели задач и меню Пуск). */
    md_alloc_ops_t alloc_ops;
    void *taskbar_pixels;
    uint32_t taskbar_w, taskbar_h, taskbar_pitch, taskbar_format;
    uint64_t taskbar_stamp;
    int taskbar_valid;
    void *menu_pixels;
    uint32_t menu_w, menu_h, menu_pitch, menu_format;
    uint64_t menu_stamp;
    int menu_valid;
    int32_t draw_off_x, draw_off_y;       /* сдвиг начала координат кэша */
    uint32_t draw_bounds_w, draw_bounds_h; /* 0 — ширина/высота экрана */
} md_compositor_t;

void md_zero(void *dst, uint32_t n);
void md_init(md_compositor_t *c, uint32_t width, uint32_t height,
             uint32_t pitch, uint32_t format, void *fb);
void md_set_background(md_compositor_t *c, uint32_t color);
/* L1.1: внешний аллокатор для кэш-поверхностей (WM задаёт delta_alloc). */
void md_set_allocator(md_compositor_t *c, const md_alloc_ops_t *ops);
void md_theme_init(md_theme_t *t);
void md_set_theme(md_compositor_t *c, const md_theme_t *t);
void md_set_shell_ui(md_compositor_t *c, int enabled);
void md_set_external_shell(md_compositor_t *c, int enabled);
void md_set_taskbar_text(md_compositor_t *c, const char *text);
void md_set_taskbar_clock(md_compositor_t *c, const char *text);
void md_set_start_menu_items(md_compositor_t *c, const char *const *items,
                             uint32_t count);
void md_set_start_menu_tips(md_compositor_t *c, const char *const *tips,
                            uint32_t count);
void md_set_start_menu_icons(md_compositor_t *c, const char *const *icons,
                             uint32_t count);
void md_set_start_menu_open(md_compositor_t *c, int open);
int md_start_menu_open(const md_compositor_t *c);
int md_start_menu_rect(const md_compositor_t *c, md_rect_t *out);
int md_start_menu_hit(const md_compositor_t *c, int32_t x, int32_t y,
                      uint32_t *index_out);
void md_set_start_menu_hover(md_compositor_t *c, int hover);
void md_set_start_submenu(md_compositor_t *c, int level, int open,
                          int parent, const char *const *items, uint32_t count);
void md_set_start_submenu_icons(md_compositor_t *c, int level,
                                 const char *const *icons, uint32_t count);
void md_set_start_submenu_hover(md_compositor_t *c, int level, int hover);
int md_start_submenu_rect(const md_compositor_t *c, int level, md_rect_t *out);
int md_start_submenu_hit(const md_compositor_t *c, int level,
                         int32_t x, int32_t y, uint32_t *index_out);
void md_set_power_dialog(md_compositor_t *c, int open, int choice);
void md_set_power_dialog_hover(md_compositor_t *c, int hover);
int md_power_dialog_rect(const md_compositor_t *c, md_rect_t *out);
int md_power_dialog_hit(const md_compositor_t *c, int32_t x, int32_t y,
                        int *part_out);
void md_set_move_preview(md_compositor_t *c, int active,
                         int32_t x, int32_t y, uint32_t w, uint32_t h);
void md_set_font(md_compositor_t *c, const md_font_ops_t *ops,
                 void *ctx, uint32_t px);
void md_set_icon_ops(md_compositor_t *c, const md_icon_ops_t *ops, void *ctx);
void md_surface_outer_rect(const md_compositor_t *c, const md_surface_t *s,
                           md_rect_t *out);
int md_window_hit(const md_compositor_t *c, int32_t x, int32_t y,
                  uint32_t *surface_id, int *part);
int md_taskbar_hit(const md_compositor_t *c, int32_t x, int32_t y,
                   uint32_t *surface_id, int *kind);
int md_surface_toggle_maximize(md_compositor_t *c, uint32_t id);
void md_set_output(md_compositor_t *c, uint32_t width, uint32_t height,
                   uint32_t pitch, uint32_t format, void *fb);
/* Переключить только целевой буфер композитинга (double buffering) без
 * сброса damage и геометрии. */
void md_set_target(md_compositor_t *c, void *fb, uint32_t pitch,
                   uint32_t format);
uint32_t md_generation(const md_compositor_t *c);
void md_advance_generation(md_compositor_t *c);
void md_set_generation(md_compositor_t *c, uint32_t generation);

/* --- Scene graph / z-order / focus ------------------------------------ */

int md_surface_create(md_compositor_t *c, int32_t owner_pid,
                      uint32_t width, uint32_t height, uint32_t flags,
                      uint32_t format, uint32_t *id_out);
int md_surface_destroy(md_compositor_t *c, uint32_t id);
int md_surface_exists(const md_compositor_t *c, uint32_t id);
md_surface_t *md_surface_get(md_compositor_t *c, uint32_t id);
const md_surface_t *md_surface_get_const(const md_compositor_t *c, uint32_t id);
uint32_t md_surface_at(const md_compositor_t *c, int32_t x, int32_t y);

int md_surface_move(md_compositor_t *c, uint32_t id, int32_t x, int32_t y);
int md_surface_resize(md_compositor_t *c, uint32_t id, uint32_t w, uint32_t h);
/* Изменить геометрию, сохранив старые буферы для масштабирования при
 * интерактивном ресайзе (клиент перевыделит их после CONFIGURE). */
int md_surface_resize_keep_buffers(md_compositor_t *c, uint32_t id,
                                   uint32_t w, uint32_t h);
int md_surface_minimize(md_compositor_t *c, uint32_t id, int minimized);
int md_surface_set_visible(md_compositor_t *c, uint32_t id, int visible);
int md_surface_set_flags(md_compositor_t *c, uint32_t id, uint32_t flags);
int md_surface_set_title(md_compositor_t *c, uint32_t id, const char *title);
int md_surface_set_icon(md_compositor_t *c, uint32_t id, const char *icon);
int md_surface_set_buttons(md_compositor_t *c, uint32_t id, uint32_t buttons);
const char *md_surface_title(const md_compositor_t *c, uint32_t id);
int md_surface_raise(md_compositor_t *c, uint32_t id);
int md_surface_lower(md_compositor_t *c, uint32_t id);
int md_surface_raise_to_top(md_compositor_t *c, uint32_t id);
int md_surface_lower_to_bottom(md_compositor_t *c, uint32_t id);
int md_surface_place_above(md_compositor_t *c, uint32_t id, uint32_t ref);
int md_surface_place_below(md_compositor_t *c, uint32_t id, uint32_t ref);
int md_focus(md_compositor_t *c, uint32_t id);
uint32_t md_focused(const md_compositor_t *c);
/* Системно-модальное окно (MD_SURF_MODAL): верхняя видимая модальная
 * поверхность или 0. Пока оно активно, ввод идёт только ему, а композитор
 * затемняет и обесцвечивает всё, что находится под ним. */
uint32_t md_modal_surface_id(const md_compositor_t *c);
int md_has_modal(const md_compositor_t *c);
/* Оконная модальность: диалог (MD_SURF_PARENT_MODAL) блокирует и затемняет
 * только parent_surface. Возвращает id диалога-блокировщика для sid или 0. */
uint32_t md_parent_modal_blocker(const md_compositor_t *c, uint32_t sid);
int md_surface_set_parent(md_compositor_t *c, uint32_t id, uint32_t parent_id);
/* Верхняя видимая поверхность указанного владельца (для поиска родителя
 * всплывающего окна по pid вызвавшего процесса). 0 — не найдено. */
uint32_t md_surface_top_by_owner(const md_compositor_t *c, int32_t owner_pid,
                                 uint32_t exclude_id);
uint32_t md_surface_z(const md_compositor_t *c, uint32_t id);

/* --- Буферы, коммиты, fence и backpressure ----------------------------- */

/* 10.1.2: экспорт системного DeltaMemObject в внутренний md_buffer_t. */
int md_buffer_from_mem(md_buffer_t *out, const delta_mem_call_t *info,
                       void *pixels);
int md_surface_attach_buffer(md_compositor_t *c, uint32_t id,
                             const md_buffer_t *buf);
int md_surface_commit(md_compositor_t *c, uint32_t id, uint32_t commit_seq,
                      uint32_t acquire_fence_id, uint32_t buffer_index,
                      const md_rect_t *damage, uint32_t damage_count);
int md_frame_done(md_compositor_t *c, uint32_t id, uint32_t commit_seq,
                  uint32_t *release_fence_out);
uint32_t md_next_fence_id(md_compositor_t *c);
void md_fence_signal(md_compositor_t *c, uint32_t fence_id);
int md_fence_signaled(const md_compositor_t *c, uint32_t fence_id);
int md_surface_request_frame(md_compositor_t *c, uint32_t id);
uint32_t md_buffer_age(const md_compositor_t *c, uint32_t id,
                       uint32_t buffer_index);
uint32_t md_dropped_commits(const md_compositor_t *c);
int md_can_direct_scanout(const md_compositor_t *c, uint32_t *surface_id_out);
int md_compose_direct(md_compositor_t *c);
void md_note_frame_time(md_compositor_t *c, uint32_t us);
void md_note_flip_latency(md_compositor_t *c, uint32_t us);
void md_note_present(md_compositor_t *c);
uint32_t md_dropped_events(const md_compositor_t *c);
uint32_t md_evicted_surfaces(const md_compositor_t *c);
uint32_t md_full_frame_fallbacks(const md_compositor_t *c);
int md_process_exit(md_compositor_t *c, int32_t pid);
int md_process_exit_ex(md_compositor_t *c, int32_t pid, uint32_t *lost_ids,
                       uint32_t max_lost, uint32_t *lost_count);

/* --- Damage rects ------------------------------------------------------ */

void md_damage_reset(md_compositor_t *c);
int md_damage_add(md_compositor_t *c, md_rect_t rect);
uint32_t md_damage_count(const md_compositor_t *c);
int md_damage_full(const md_compositor_t *c);
int md_damage_get(const md_compositor_t *c, uint32_t index, md_rect_t *out);
int md_damage_union(md_compositor_t *c);

/* --- Regions (L1.2, вынесены в libmeteorit2d, пункт 5.3) -------------- */
#define md_region_reset        m2d_region_reset
#define md_region_add_rect     m2d_region_add_rect
#define md_region_subtract_rect m2d_region_subtract_rect
#define md_region_intersect_rect m2d_region_intersect_rect
#define md_region_translate    m2d_region_translate
#define md_region_merge        m2d_region_merge
#define md_region_count        m2d_region_count
#define md_region_get          m2d_region_get
#define md_region_area         m2d_region_area
#define md_region_empty        m2d_region_empty

/* --- Курсор ------------------------------------------------------------ */

void md_cursor_init(md_cursor_t *cur);
void md_cursor_set_visible(md_compositor_t *c, int visible);
void md_cursor_set_position(md_compositor_t *c, int32_t x, int32_t y);
void md_cursor_set_shape(md_compositor_t *c, uint32_t shape);
void md_cursor_set_bitmap(md_compositor_t *c, const uint32_t *pixels,
                          uint32_t w, uint32_t h, int32_t hot_x, int32_t hot_y);
void md_cursor_rect(const md_cursor_t *cur, md_rect_t *out);
void md_set_cursor_plane(md_compositor_t *c, int enabled);
void md_set_default_cursor_plane(int enabled);

/* --- Композитинг и атомарный modeset ---------------------------------- */

int md_apply_pending_commits(md_compositor_t *c);
int md_compose(md_compositor_t *c);
int md_compose_rect(md_compositor_t *c, md_rect_t rect);
int md_modeset_prepare(md_compositor_t *c, uint32_t width, uint32_t height,
                       uint32_t pitch, uint32_t format, void *fb);
int md_modeset_commit(md_compositor_t *c);
void md_modeset_release(md_compositor_t *c);
int md_modeset_pending(const md_compositor_t *c);

/* --- Маршрутизация ввода и implicit grab ------------------------------ */

int md_pointer_move(md_compositor_t *c, int32_t x, int32_t y,
                    uint32_t buttons, md_input_event_t *ev);
int md_pointer_move2(md_compositor_t *c, int32_t x, int32_t y,
                     uint32_t buttons, md_input_event_t *ev_x,
                     md_input_event_t *ev_y);
int md_pointer_move_abs(md_compositor_t *c, int32_t x, int32_t y,
                        uint32_t buttons, md_input_event_t *ev);
int md_button_damage_at(md_compositor_t *c, int32_t x, int32_t y);
int md_pointer_button(md_compositor_t *c, uint32_t button, int pressed,
                      md_input_event_t *ev);
int md_pointer_wheel(md_compositor_t *c, int32_t delta,
                     md_input_event_t *ev);
int md_key_event(md_compositor_t *c, uint32_t key, uint32_t mods,
                 md_input_event_t *ev);
int md_key_event_ex(md_compositor_t *c, uint32_t key, uint32_t mods,
                    int pressed, int repeat, md_input_event_t *ev_key,
                    md_input_event_t *ev_text);
int md_keymap_translate(uint32_t key, uint32_t mods, uint32_t layout,
                        uint32_t *codepoint_out, uint32_t *mods_out);
void md_set_keyboard_layout(md_compositor_t *c, uint32_t layout);
void md_set_input_time(md_compositor_t *c, uint64_t ts_ns);
int md_grab_keyboard(md_compositor_t *c, uint32_t id);
void md_ungrab_keyboard(md_compositor_t *c);
uint32_t md_keyboard_grab(const md_compositor_t *c);
int md_grab_pointer(md_compositor_t *c, uint32_t id);
void md_ungrab_pointer(md_compositor_t *c);
uint32_t md_pointer_grab(const md_compositor_t *c);
uint32_t md_grab_surface(const md_compositor_t *c);

/* Встроенный self-test ядра композитора; 0 — успех. */
int md_selftest(void *scratch, uint32_t scratch_size);

#endif /* DELTA_METEORITD_H */
