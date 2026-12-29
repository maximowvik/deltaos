#ifndef METEORIT_H
#define METEORIT_H

/* Meteorit — графическая подсистема DeltaOS.
 *
 * Архитектура повторяет Linux DRM/KMS без X.Org и Wayland: ядро владеет
 * режимом экрана и VRAM (kernel/drm.c, kernel/drm_wm.c), а пользовательские
 * приложения рисуют напрямую в DRM-буферы и композитор окон (DRM_WIN_*).
 * Поверх этого слоя Meteorit даёт единый Win32-подобный API: дисплей ->
 * окно -> поверхность -> контекст рисования -> события/презентация.
 * OpenGL-совместимые функции доступны через meteorit/mgl.h (MGL) и
 * заголовки GL/gl.h, GL/glu.h. */

#include <stdint.h>
#include "drivers/gpu/delta_fmt.h"
#include "damage.h"
#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define METEORIT_VERSION_MAJOR 1u
#define METEORIT_VERSION_MINOR 0u
#define METEORIT_VERSION_STRING "Meteorit 1.0"
/* Единый enum ошибок — meteorit_status_t из abi.h; старые имена сохранены
 * как алиасы для совместимости (10.1.1). */
#define METEORIT_ERR_STALE_GEN       METEORIT_STATUS_STALE_GEN
#define METEORIT_ERR_TIMEOUT         METEORIT_STATUS_TIMEOUT
#define METEORIT_ERR_DENIED          METEORIT_STATUS_DENIED
#define METEORIT_ERR_INVALID         METEORIT_STATUS_INVALID
#define METEORIT_ERR_BUSY            METEORIT_STATUS_BUSY
#define METEORIT_ERR_NO_RES          METEORIT_STATUS_NO_RES
#define METEORIT_ERR_BUS             METEORIT_STATUS_BUS
#define METEORIT_ERR_SERVER          METEORIT_STATUS_SERVER
#define METEORIT_ERR_VERSION_MISMATCH METEORIT_STATUS_VERSION_MISMATCH
#define METEORIT_ERR_STALE_HANDLE    METEORIT_STATUS_STALE_HANDLE
#define METEORIT_ERR_UNSUPPORTED     METEORIT_STATUS_UNSUPPORTED
#define METEORIT_ERR_NOT_FOUND       METEORIT_STATUS_NOT_FOUND

/* Разрешение по умолчанию, если графический драйвер не инициализирован.
 * При инициализированном драйвере Meteorit автоматически берёт доступное
 * разрешение из DRM/KMS (card0). */
#define METEORIT_FALLBACK_WIDTH      1368u
#define METEORIT_FALLBACK_HEIGHT     768u
#define METEORIT_FALLBACK_BPP        32u

/* Флаги окна (совместимы с DRM_WIN_F_*). */
#define METEORIT_WINDOW_DECORATED   0x0001u
#define METEORIT_WINDOW_FULLSCREEN  0x0002u
/* Системно-модальное окно: блокирует ввод всех остальных окон, а фон под
 * ним затемняется и переводится в серые оттенки. */
#define METEORIT_WINDOW_MODAL       0x0004u
/* Диалоговое (всплывающее) окно: показывается в панели задач, его можно
 * перемещать и сворачивать, но нельзя изменять размер/разворачивать. */
#define METEORIT_WINDOW_DIALOG      0x0008u
/* Оконно-модальное всплывающее окно: блокирует ввод и окрашивает серым
 * фильтром только окно, которое его вызвало (parent_pid), остальная
 * система продолжает работать. */
#define METEORIT_WINDOW_PARENT_MODAL 0x0010u
#define METEORIT_WINDOW_BUTTON_MIN   1u
#define METEORIT_WINDOW_BUTTON_MAX   2u
#define METEORIT_WINDOW_BUTTON_CLOSE 4u
#define METEORIT_WINDOW_BUTTON_ALL   7u

/* Форма курсора окна (совпадает с MD_CURSOR_*). */
#define METEORIT_CURSOR_ARROW 0u
#define METEORIT_CURSOR_TEXT  1u
#define METEORIT_CURSOR_HAND  2u

/* Флаги контекста. */
#define METEORIT_CONTEXT_DEPTH      0x0001u

/* Типы событий. */
#define METEORIT_EVENT_NONE         0u
#define METEORIT_EVENT_KEY          1u
#define METEORIT_EVENT_MOUSE_MOVE   2u
#define METEORIT_EVENT_MOUSE_BUTTON 3u
#define METEORIT_EVENT_MOUSE_WHEEL  4u
#define METEORIT_EVENT_SURFACE_LOST 5u
#define METEORIT_EVENT_FRAME_DONE   6u
#define METEORIT_EVENT_CLOSE        7u
#define METEORIT_EVENT_CONFIGURE    8u
#define METEORIT_EVENT_FOCUS_IN     9u
#define METEORIT_EVENT_FOCUS_OUT    10u
#define METEORIT_EVENT_POINTER_ENTER 11u
#define METEORIT_EVENT_POINTER_LEAVE 12u
#define METEORIT_EVENT_PROPERTY_NOTIFY 13u
#define METEORIT_EVENT_TEXT         14u

/* Модификаторы клавиатуры (совпадают с внутренними MD_MOD_*). */
#define METEORIT_MOD_CTRL   1u
#define METEORIT_MOD_SHIFT  2u
#define METEORIT_MOD_CAPS   4u
#define METEORIT_MOD_ALT    8u
#define METEORIT_MOD_ALTGR  16u

typedef struct meteorit_display MeteoritDisplay;
typedef struct meteorit_window MeteoritWindow;
typedef struct meteorit_context MeteoritContext;

/* Публичное описание поверхности 32-битного пиксельного буфера. */
typedef struct meteorit_surface {
    void *pixels;          /* указатель на буфер (DRM map/память) */
    int width;
    int height;
    unsigned pitch;        /* байт на строку */
    unsigned format;       /* канонический DELTA_FMT_* (drivers/gpu/delta_fmt.h):
                            * 0=XRGB8888_LE, 1=XBGR8888_LE, 2=ARGB8888_LE;
                            * остальные форматы см. таблицу delta_fmt.h */
} MeteoritSurface;

typedef struct meteorit_display_info {
    unsigned width;
    unsigned height;
    unsigned bpp;
    unsigned pitch;
    unsigned format;
    unsigned max_width;
    unsigned max_height;
    unsigned vram_size;
    unsigned vram_used;
    unsigned fb_count;
    unsigned refresh_hz;
    unsigned mode_sets;
    unsigned page_flips;
    char driver[16];
    char name[16];
} MeteoritDisplayInfo;

typedef struct meteorit_window_desc {
    int x;
    int y;
    unsigned width;        /* 0 — вся ширина дисплея */
    unsigned height;       /* 0 — вся высота дисплея */
    unsigned flags;        /* METEORIT_WINDOW_* */
    uint32_t background;   /* 0xAARRGGBB (0 — не заполнять) */
    char title[32];
    char icon[32];         /* имя/путь иконки в /system/resources/icons */
    unsigned buttons;      /* METEORIT_WINDOW_BUTTON_* (0 — все кнопки) */
    int parent_pid;        /* PARENT_MODAL: pid вызвавшего окна; 0 — свой */
} MeteoritWindowDesc;

typedef struct meteorit_event {
    unsigned type;
    int key;               /* METEORIT_EVENT_KEY: аппаратный код клавиши (evdev) */
    unsigned mods;         /* METEORIT_MOD_* для KEY/TEXT */
    int x, y;              /* MOUSE_*: локальные координаты; CONFIGURE: origin */
    unsigned width, height;/* METEORIT_EVENT_CONFIGURE size */
    unsigned buttons;
    int wheel;             /* METEORIT_EVENT_MOUSE_WHEEL */
    unsigned surface_id;   /* SURFACE_LOST / FRAME_DONE */
    int owner_pid;         /* METEORIT_EVENT_SURFACE_LOST */
    uint32_t commit_seq;   /* METEORIT_EVENT_FRAME_DONE */
    uint32_t present_ms;   /* METEORIT_EVENT_FRAME_DONE */
    uint64_t present_ts_ns;/* METEORIT_EVENT_FRAME_DONE */
    uint32_t refresh_period_ns; /* METEORIT_EVENT_FRAME_DONE */
    uint32_t fence;        /* METEORIT_EVENT_FRAME_DONE */
    /* 8.4: расширенный ввод/фокус/свойства. */
    unsigned pressed;      /* KEY/BUTTON: 1 нажатие, 0 отпускание */
    unsigned repeat;       /* KEY: автоповтор */
    int button;            /* MOUSE_BUTTON: номер кнопки (1..) */
    int rel_dx, rel_dy;    /* MOUSE_MOVE: относительная дельта */
    uint32_t codepoint;    /* TEXT: Unicode codepoint */
    unsigned text_len;     /* TEXT: длина UTF-8 в text[] */
    char text[4];          /* TEXT: UTF-8 (без завершающего нуля) */
    uint32_t property;     /* PROPERTY_NOTIFY: код свойства */
    uint64_t ts_ns;        /* мононотонная метка времени события */
} MeteoritEvent;

typedef struct MeteoritCompositorStats {
    uint32_t composed_frames;
    uint32_t composed_rects;
    uint32_t last_compose_rects;
    uint32_t last_compose_area;
    uint32_t full_frame_fallbacks;
    uint32_t dropped_commits;
    /* 9.1.2: расширенные счётчики (GET_STATS_EXT, страницы 0..2). */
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
} MeteoritCompositorStats;

const char *meteorit_version(void);

/* Инициализация/завершение подсистемы. Дисплей — card0 DRM/KMS. */
int meteorit_init(MeteoritDisplay **out);
void meteorit_shutdown(MeteoritDisplay *display);
int meteorit_get_display_info(MeteoritDisplay *display,
                              MeteoritDisplayInfo *out);
int meteorit_set_mode(MeteoritDisplay *display, unsigned width,
                      unsigned height, unsigned bpp);
int meteorit_get_compositor_stats(MeteoritDisplay *display,
                                  MeteoritCompositorStats *out);
/* 10.1.1: версия ABI/wire/backend и согласованный wire-протокол дисплея. */
int meteorit_display_abi_info(MeteoritDisplay *display,
                              meteorit_abi_info_t *out);
uint32_t meteorit_display_wire_version(MeteoritDisplay *display);

/* Окно: полноэкранный DRM-FB + окно композитора DRM/WM. */
int meteorit_window_create(MeteoritDisplay *display,
                           const MeteoritWindowDesc *desc,
                           MeteoritWindow **out);
void meteorit_window_destroy(MeteoritWindow *window);
int meteorit_window_set_rect(MeteoritWindow *window, int x, int y,
                             unsigned width, unsigned height);
int meteorit_window_set_title(MeteoritWindow *window, const char *title);
int meteorit_window_set_icon(MeteoritWindow *window, const char *icon);
int meteorit_window_set_buttons(MeteoritWindow *window, unsigned buttons);
int meteorit_window_set_cursor(MeteoritWindow *window, unsigned shape);
MeteoritSurface *meteorit_window_surface(MeteoritWindow *window);
int meteorit_window_present(MeteoritWindow *window, unsigned frame);
/* Present only a damaged rectangle (local window coordinates). */
int meteorit_window_present_rect(MeteoritWindow *window, unsigned frame,
                                 int x, int y, unsigned width, unsigned height);
/* Present с несколькими damage-прямоугольниками за один COMMIT (до 4). */
int meteorit_window_present_damage(MeteoritWindow *window, unsigned frame,
                                   const MeteoritRect *rects, unsigned count);
/* Запросить frame callback и узнать возраст текущего back-буфера. */
int meteorit_window_request_frame(MeteoritWindow *window);
/* Дождаться FRAME_DONE именно этого окна; событие копируется в out (если
 * задан). Возвращает 0, METEORIT_ERR_TIMEOUT или отрицательный код ошибки. */
int meteorit_window_wait_frame(MeteoritWindow *window, unsigned timeout_ms,
                               MeteoritEvent *out);
int meteorit_window_buffer_age(MeteoritWindow *window);
/* Acquire-fence для следующего COMMIT (0 — уже signaled, CPU-клиент). */
int meteorit_window_set_acquire_fence(MeteoritWindow *window, uint32_t fence_id);
int meteorit_window_signal_fence(MeteoritWindow *window, uint32_t fence_id);
/* Последний release-fence и ожидание его завершения (явный опрос). */
uint32_t meteorit_window_fence(MeteoritWindow *window);
int meteorit_window_wait_fence(MeteoritWindow *window, unsigned timeout_ms);
/* L1.4: per-buffer release fence (индекс клиентского буфера 0..buffer_count-1). */
uint32_t meteorit_window_buffer_fence(MeteoritWindow *window, unsigned index);
int meteorit_window_wait_buffer_fence(MeteoritWindow *window, unsigned index,
                                      unsigned timeout_ms);

/* Контекст 2D/3D над поверхностью окна или пользовательским буфером. */
MeteoritContext *meteorit_context_create(MeteoritSurface *surface,
                                         unsigned flags);
void meteorit_context_destroy(MeteoritContext *context);
void meteorit_make_current(MeteoritContext *context);
void meteorit_context_swap(MeteoritContext *context);
void *meteorit_context_native(MeteoritContext *context); /* DGLContext* */

/* Единый 2D-API (цвета 0xAARRGGBB). */
void meteorit_clear(MeteoritContext *context, uint32_t argb);
void meteorit_fill_rect(MeteoritContext *context, int x, int y,
                        int width, int height, uint32_t argb);
void meteorit_gradient_rect(MeteoritContext *context, int x, int y,
                            int width, int height, uint32_t top,
                            uint32_t bottom, int vertical);
void meteorit_line(MeteoritContext *context, int x0, int y0,
                   int x1, int y1, uint32_t argb);

/* Очередь событий клавиатуры/мыши (неблокирующий опрос).
 * Для нескольких окон используйте meteorit_window_poll_event; старый
 * meteorit_poll_event оставлен для совместимости и агрегирует окна
 * первого зарегистрированного дисплея. */
int meteorit_poll_event(MeteoritEvent *event);
int meteorit_window_poll_event(MeteoritWindow *window, MeteoritEvent *event);
int meteorit_display_poll_event(MeteoritDisplay *display,
                                MeteoritEvent *event);

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_H */
