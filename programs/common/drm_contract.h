#ifndef DELTA_DRM_CONTRACT_H
#define DELTA_DRM_CONTRACT_H

#include <stdint.h>
#include <stddef.h>

#include "drivers/gpu/delta_fmt.h"
#include "drivers/gpu/drm-kms/vram_alloc.h"
#include "kernel/syscall.h"

/* Единый контракт DRM/KMS DeltaOS (целевая архитектура 17.9, GFX-008).
 *
 * Контракт описывает:
 *   - версию API и запрос возможностей (drmc_abi_version / drmc_query_caps);
 *   - коды ошибок (DRMC_ERR_*);
 *   - владельца экрана: в каждый момент один compositor (drmc_screen_claim /
 *     drmc_screen_release);
 *   - буферы: create -> map -> unmap -> destroy с проверками формата, pitch,
 *     размеров, переполнения и прав (drmc_fb_*);
 *   - режим: set mode только для зарегистрированного режима (drmc_mode_add /
 *     drmc_set_mode);
 *   - кадры: commit (page flip) активного scanout-буфера и очередь событий
 *     (DRMC_EVT_MODE_SET, DRMC_EVT_FLIP_COMPLETE, DRMC_EVT_OWNER_SET,
 *     DRMC_EVT_OWNER_RELEASED).
 *
 * Модуль не использует syscall-ов: это software-реализация контракта,
 * собираемая и тестируемая на host (contract tests). Форматы и caps
 * совместимы по значениям с drivers/gpu/delta_fmt.h и kernel/syscall.h
 * (DRM_CAP_*, DRM_FB_*, DRM_MODE_*). */

#define DRMC_ABI_VERSION 1u

/* Коды ошибок контракта. */
#define DRMC_OK            0
#define DRMC_ERR_INVALID  (-1)  /* некорректные аргументы запроса */
#define DRMC_ERR_ABI      (-2)  /* несовместимая версия API */
#define DRMC_ERR_CAP      (-3)  /* требуемая возможность не поддерживается */
#define DRMC_ERR_FORMAT   (-4)  /* формат пикселей не поддерживается */
#define DRMC_ERR_PITCH    (-5)  /* pitch меньше строки или не выровнен */
#define DRMC_ERR_SIZE     (-6)  /* размеры вне границ / переполнение */
#define DRMC_ERR_PERM     (-7)  /* процесс не владелец экрана/буфера */
#define DRMC_ERR_NOENT    (-8)  /* буфер не найден */
#define DRMC_ERR_BUSY     (-9)  /* ресурс занят другим владельцем/используется */
#define DRMC_ERR_NOMEM    (-10) /* исчерпаны таблица буферов или VRAM */
#define DRMC_ERR_MODE     (-11) /* режим не поддерживается */
#define DRMC_ERR_STATE    (-12) /* неверное состояние (нет режима, не замаплен) */

/* Возможности: значения совпадают с DRM_CAP_* из kernel/syscall.h. */
#define DRMC_CAP_MODESET       DRM_CAP_MODESET
#define DRMC_CAP_PAGE_FLIP     DRM_CAP_PAGE_FLIP
#define DRMC_CAP_MAP_FB        DRM_CAP_MAP_FB
#define DRMC_CAP_LEASE         DRM_CAP_LEASE
#define DRMC_CAP_FENCE         DRM_CAP_FENCE
#define DRMC_CAP_CURSOR_PLANE  DRM_CAP_CURSOR_PLANE
#define DRMC_CAP_OVERLAY_PLANE DRM_CAP_OVERLAY_PLANE
#define DRMC_CAP_HW_CURSOR     DRM_CAP_HW_CURSOR
#define DRMC_CAP_VBLANK        DRM_CAP_VBLANK
#define DRMC_CAP_RENDER_NODE   DRM_CAP_RENDER_NODE
#define DRMC_CAP_ALL (DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | \
                      DRMC_CAP_MAP_FB | DRMC_CAP_LEASE | \
                      DRMC_CAP_FENCE | DRMC_CAP_CURSOR_PLANE | \
                      DRMC_CAP_OVERLAY_PLANE | DRMC_CAP_HW_CURSOR | \
                      DRMC_CAP_VBLANK | DRMC_CAP_RENDER_NODE)

/* Поддерживаемые форматы буферов (packed, пригодные для scanout/offscreen):
 * XRGB8888, XBGR8888, ARGB8888, RGB565, RGBA8888. NV12/A8/RGB8 в контракт
 * буферов пока не входят (маска сообщается в drmc_caps_info.formats). */
#define DRMC_FORMAT_MASK \
    ((1u << DELTA_FMT_XRGB8888_LE) | (1u << DELTA_FMT_XBGR8888_LE) | \
     (1u << DELTA_FMT_ARGB8888_LE) | (1u << DELTA_FMT_RGB565_LE) | \
     (1u << DELTA_FMT_RGBA8888_LE))

/* Границы контракта. */
#define DRMC_MAX_DIM     16384u
#define DRMC_MAX_PITCH   (DRMC_MAX_DIM * 4u)
#define DRMC_MAX_FBS     16u
#define DRMC_MAX_MODES   16u
#define DRMC_MAX_EVENTS  32u
#define DRMC_FB_ALIGN    64u
#define DRMC_CURSOR_SIZE 64u

/* Типы событий. */
#define DRMC_EVT_NONE           0u
#define DRMC_EVT_MODE_SET       1u
#define DRMC_EVT_FLIP_COMPLETE  2u
#define DRMC_EVT_OWNER_SET      3u
#define DRMC_EVT_OWNER_RELEASED 4u

typedef struct drmc_mode {
    uint32_t width;
    uint32_t height;
    uint32_t bpp;      /* 16, 24 или 32 */
    uint32_t pitch;    /* байт в строке; 0 = width * bpp / 8 */
    uint32_t refresh;  /* Гц (информативно) */
    uint32_t flags;    /* DRM_MODE_PREFERRED */
} drmc_mode_t;

typedef struct drmc_caps_req {
    uint32_t abi_version; /* DRMC_ABI_VERSION */
    uint32_t required;    /* обязательные DRMC_CAP_* */
    uint32_t optional;    /* желательные DRMC_CAP_* (не влияют на отказ) */
} drmc_caps_req_t;

typedef struct drmc_caps_info {
    uint32_t abi_version;
    uint32_t caps;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t vram_size;
    uint32_t formats;    /* битовая маска DELTA_FMT_* */
    uint32_t mode_count;
} drmc_caps_info_t;

typedef struct drmc_fb_req {
    uint32_t width;
    uint32_t height;
    uint32_t bpp;     /* 0 = из формата; иначе должен совпадать */
    uint32_t format;  /* DELTA_FMT_* */
    uint32_t pitch;   /* байт в строке; 0 = авто (выровнен до 4) */
    uint32_t flags;   /* DRM_FB_*; DRM_FB_ACTIVE клиентом не задаётся */
} drmc_fb_req_t;

typedef struct drmc_fb_info {
    uint32_t id;
    int32_t owner_pid;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t format;
    uint32_t flags;   /* включает DRM_FB_ACTIVE для активного scanout */
    uint32_t offset;  /* смещение в VRAM */
    uint32_t size;    /* pitch * height */
    void *ptr;        /* адрес в VRAM, NULL если не замаплен */
} drmc_fb_info_t;

typedef struct drmc_event {
    uint32_t type;    /* DRMC_EVT_* */
    uint32_t seq;     /* монотонный номер события */
    uint32_t fb_id;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    int32_t pid;
    int32_t status;
} drmc_event_t;

/* Внутренние слоты software-реализации (публичны для размещения на стеке/в
 * статической памяти без динамического выделения). */
typedef struct drmc_fb_slot {
    uint32_t in_use;
    uint32_t id;
    int32_t owner_pid;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t format;
    uint32_t flags;
    uint32_t offset;
    uint32_t size;
    uint32_t mapped;
} drmc_fb_slot_t;

typedef struct drmc_dev {
    uint8_t *vram;
    uint32_t vram_size;
    delta_vram_alloc_t alloc;
    uint32_t caps;
    uint32_t max_width;
    uint32_t max_height;
    int32_t screen_owner;
    char owner_name[DRM_LEASE_OWNER_MAX];
    drmc_mode_t modes[DRMC_MAX_MODES];
    uint32_t mode_count;
    uint32_t mode_set;
    uint32_t cur_width;
    uint32_t cur_height;
    uint32_t cur_bpp;
    uint32_t cur_pitch;
    uint32_t cur_fb;
    uint32_t next_fb_id;
    uint32_t page_flips;
    uint32_t mode_sets;
    drmc_fb_slot_t fbs[DRMC_MAX_FBS];
    drmc_event_t events[DRMC_MAX_EVENTS];
    uint32_t ev_head;
    uint32_t ev_tail;
    uint32_t ev_count;
    uint32_t events_dropped;
    uint32_t ev_seq;
} drmc_dev_t;

/* Версия API контракта (= DRMC_ABI_VERSION). */
uint32_t drmc_abi_version(void);

/* Человекочитаемое имя кода ошибки ("OK", "PERM", ... | "?") . */
const char *drmc_error_name(int code);

/* Инициализация software-устройства поверх переданного VRAM-буфера.
 * Проверяет аргументы и маску caps (неизвестные биты отвергаются). */
int drmc_init(drmc_dev_t *dev, uint8_t *vram, uint32_t vram_size,
              uint32_t caps, uint32_t max_width, uint32_t max_height);

/* Запрос возможностей и проверка ABI:
 *   DRMC_OK         — версия совместима и все required caps поддерживаются;
 *   DRMC_ERR_ABI    — несовместимая версия API;
 *   DRMC_ERR_CAP    — не хватает обязательной возможности;
 *   DRMC_ERR_INVALID — NULL-аргументы. */
int drmc_query_caps(const drmc_dev_t *dev, const drmc_caps_req_t *req,
                    drmc_caps_info_t *out);

/* Зарегистрировать поддерживаемый режим (не более DRMC_MAX_MODES).
 * Проверяет размеры, bpp (16/24/32), pitch и флаги. */
int drmc_mode_add(drmc_dev_t *dev, const drmc_mode_t *m);

/* Установить режим. Только владелец экрана; режим должен быть зарегистрирован
 * (bpp==0 подбирает любой bpp с указанными width/height). При смене геометрии
 * активный scanout-буфер сбрасывается до следующего commit. При ошибке
 * состояние устройства не меняется. */
int drmc_set_mode(drmc_dev_t *dev, int32_t pid, uint32_t width,
                  uint32_t height, uint32_t bpp);

/* Владелец экрана: одновременно только один compositor.
 * claim: DRMC_OK; DRMC_ERR_BUSY — экран уже занят другим pid; повторный claim
 * тем же pid идемпотентен (без нового события). release: только владелец
 * (иначе DRMC_ERR_PERM), освобождает его буферы и активный scanout. */
int drmc_screen_claim(drmc_dev_t *dev, int32_t pid, const char *name);
int drmc_screen_release(drmc_dev_t *dev, int32_t pid);
int32_t drmc_screen_owner(const drmc_dev_t *dev);

/* Создать буфер. Требует прав владельца экрана. Проверяет формат, bpp, размеры
 * (в пределах max_width/max_height и DRMC_MAX_DIM), pitch (0 = авто),
 * переполнение pitch*height, флаги и наличие свободного места в таблице/VRAM. */
int drmc_fb_create(drmc_dev_t *dev, int32_t pid, const drmc_fb_req_t *req,
                   uint32_t *id_out);

/* Уничтожить буфер. Только его владелец; активный scanout-буфер и замапленный
 * буфер удалить нельзя (DRMC_ERR_BUSY). */
int drmc_fb_destroy(drmc_dev_t *dev, int32_t pid, uint32_t id);

/* Замапить/размапить буфер в адресное пространство процесса. Требуется
 * возможность DRMC_CAP_MAP_FB; map разрешён только владельцу буфера. */
int drmc_fb_map(drmc_dev_t *dev, int32_t pid, uint32_t id,
                void **ptr_out, uint32_t *size_out);
int drmc_fb_unmap(drmc_dev_t *dev, int32_t pid, uint32_t id);

/* Информация о буфере (владельцу буфера или владельцу экрана). */
int drmc_fb_info(drmc_dev_t *dev, int32_t pid, uint32_t id,
                 drmc_fb_info_t *out);

/* Атомарный commit (page flip) scanout-буфера. Требует DRMC_CAP_PAGE_FLIP,
 * прав владельца экрана, установленного режима; буфер должен иметь флаг
 * DRM_FB_SCANOUT и совпадать с текущим режимом по width/height/bpp. */
int drmc_commit(drmc_dev_t *dev, int32_t pid, uint32_t fb_id);

/* Опрос событий: 1 — событие записано в *out; 0 — очередь пуста;
 * DRMC_ERR_INVALID — некорректные аргументы. Очередь конечна: при переполнении
 * новые события отбрасываются и учитываются в drmc_events_dropped(). */
int drmc_event_poll(drmc_dev_t *dev, drmc_event_t *out);
uint32_t drmc_event_pending(const drmc_dev_t *dev);
uint32_t drmc_events_dropped(const drmc_dev_t *dev);

/* Вспомогательные запросы состояния. */
uint32_t drmc_vram_used(const drmc_dev_t *dev);
uint32_t drmc_active_fb(const drmc_dev_t *dev);

#endif /* DELTA_DRM_CONTRACT_H */
