#ifndef DELTA_DELTAGFX_H
#define DELTA_DELTAGFX_H

#include <stdint.h>
#include <stddef.h>

/* libdeltagfx — независимый Graphics API DeltaOS (целевая архитектура 17.3).
 *
 * Слой между приложением/композитором и backend-ом:
 *   - surfaces (RAM/back buffer): ширина, высота, stride, формат, флаги;
 *   - операции fill / blit / blend (src-over) / blend_add (насыщающее
 *     сложение) с clipping и damage-tracking;
 *   - present: копирование только damage-областей в scanout-поверхность;
 *   - backend-контракт (dgx_backend_t/ops): software-реализация по умолчанию
 *     и подключаемые backend-ы (например, VRAM/GPU). Прямое обращение к
 *     памяти scanout допускается только внутри backend-а.
 *
 * Базовый модуль не использует syscall-ов (host-тестируем). Интеграция с
 * буферами/DRM/KMS выполняется отдельным backend-слоем.
 *
 * Форматы совместимы по значениям с drivers/gpu/delta_fmt.h:
 *   DGX_FMT_XRGB8888 — bytes B,G,R,X; word 0x00RRGGBB; alpha игнорируется;
 *   DGX_FMT_ARGB8888 — bytes B,G,R,A; word 0xAARRGGBB; alpha straight;
 *   DGX_FMT_XBGR8888 — bytes R,G,B,X; word 0x00BBGGRR; alpha игнорируется;
 *   DGX_FMT_ABGR8888 — bytes R,G,B,A; word 0xAABBGGRR; alpha straight.
 */

#define DGX_ABI_VERSION 2u

#define DGX_FMT_XRGB8888 0u
#define DGX_FMT_ARGB8888 1u
#define DGX_FMT_XBGR8888 2u
#define DGX_FMT_ABGR8888 3u
#define DGX_FMT_COUNT    4u

/* Флаги поверхности. */
#define DGX_SURFACE_SCANOUT 0x1u
#define DGX_SURFACE_SHARED  0x2u
#define DGX_SURFACE_PREMULT 0x4u

/* Коды ошибок. */
#define DGX_OK               0
#define DGX_ERR_INVALID     -1
#define DGX_ERR_FORMAT      -2
#define DGX_ERR_BOUNDS      -3
#define DGX_ERR_OVERFLOW    -4

/* Максимальный линейный размер и число пикселей (защита от переполнений). */
#define DGX_MAX_DIM 16384u

#define DGX_MAX_DAMAGE 8u

typedef struct dgx_rect {
    int32_t x;
    int32_t y;
    uint32_t w;
    uint32_t h;
} dgx_rect_t;

typedef struct dgx_surface {
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t stride;   /* байт в строке (pitch) */
    uint32_t format;   /* DGX_FMT_* */
    uint32_t flags;    /* DGX_SURFACE_* */
    dgx_rect_t clip;   /* активная область вывода в координатах поверхности */
    int clip_enabled;  /* 0 — весь surface, 1 — ограничить область clip */
} dgx_surface_t;

typedef struct dgx_damage {
    dgx_rect_t rects[DGX_MAX_DAMAGE];
    uint32_t count;
    uint32_t full; /* 1 — повреждён весь кадр, rects не используются */
} dgx_damage_t;

/* Backend-контракт: единственное место, где допустимы специфичные для
 * устройства операции (в т.ч. запись в VRAM/scanout). Операции получают
 * уже провалидированные dgx_surface_t; при ops == NULL используется
 * программная реализация. */
typedef struct dgx_backend_ops {
    const char *name;
    int (*fill)(void *ctx, dgx_surface_t *dst, dgx_rect_t r, uint32_t color);
    int (*blit)(void *ctx, dgx_surface_t *dst, const dgx_surface_t *src,
                dgx_rect_t dr, dgx_rect_t sr);
    int (*blend)(void *ctx, dgx_surface_t *dst, const dgx_surface_t *src,
                 dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha);
    int (*blend_add)(void *ctx, dgx_surface_t *dst, const dgx_surface_t *src,
                     dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha);
    int (*present)(void *ctx, dgx_surface_t *dst, const dgx_surface_t *src,
                   const dgx_damage_t *dmg);
    void (*flush)(void *ctx);
} dgx_backend_ops_t;

typedef struct dgx_backend {
    const char *name;
    const dgx_backend_ops_t *ops;
    void *ctx;
} dgx_backend_t;

extern const dgx_backend_ops_t dgx_sw_ops;

/* Инициализация backend-а на программной реализации. */
void dgx_backend_init_sw(dgx_backend_t *b);

/* Диспетчеры backend-а: при отсутствии backend-а/операции вызывают
 * программную реализацию. Возвращают DGX_OK или код ошибки backend-а. */
int dgx_backend_fill(dgx_backend_t *b, dgx_surface_t *dst,
                     dgx_rect_t r, uint32_t color);
int dgx_backend_blit(dgx_backend_t *b, dgx_surface_t *dst,
                     const dgx_surface_t *src, dgx_rect_t dr, dgx_rect_t sr);
int dgx_backend_blend(dgx_backend_t *b, dgx_surface_t *dst,
                      const dgx_surface_t *src, dgx_rect_t dr, dgx_rect_t sr,
                      uint32_t alpha);
int dgx_backend_blend_add(dgx_backend_t *b, dgx_surface_t *dst,
                          const dgx_surface_t *src, dgx_rect_t dr,
                          dgx_rect_t sr, uint32_t alpha);
int dgx_backend_present(dgx_backend_t *b, dgx_surface_t *dst,
                        const dgx_surface_t *src,
                        const dgx_damage_t *dmg);
void dgx_backend_flush(dgx_backend_t *b);

/* Инициализация поверхности (без выделения памяти: pixels даёт вызывающий).
 * Проверяет параметры. Возвращает DGX_OK или код ошибки. */
int dgx_surface_init(dgx_surface_t *s, uint8_t *pixels,
                     uint32_t width, uint32_t height,
                     uint32_t stride, uint32_t format, uint32_t flags);

/* Проверка поверхности: формат, размеры, stride, переполнение stride*height. */
int dgx_surface_validate(const dgx_surface_t *s);

/* Полный размер в байтах (stride * height) или 0 при ошибке. */
uint64_t dgx_surface_bytes(const dgx_surface_t *s);

/* Ограничить область вывода поверхности прямоугольником (в её координатах).
 * Операции clip далее действуют только внутри [x,x+w) x [y,y+h). */
void dgx_surface_set_clip(dgx_surface_t *s, int32_t x, int32_t y,
                          uint32_t w, uint32_t h);
/*Снять ограничение области вывода. */
void dgx_surface_reset_clip(dgx_surface_t *s);

/* Обрезка прямоугольника по границам (0..w, 0..h). Возвращает 1, если
 * после обрезки прямоугольник не пуст, 0 — если целиком вне границ. */
int dgx_rect_clip(dgx_rect_t *r, uint32_t bound_w, uint32_t bound_h);

/* Обрезка прямоугольника по границам поверхности и её активной области clip.
 * Возвращает 1 и обновляет r, если видимая часть не пуста. */
int dgx_surface_clip_rect(const dgx_surface_t *s, dgx_rect_t *r);

/* Заливка прямоугольника цветом (0xAARRGGBB; для XRGB8888 alpha=0xFF). */
void dgx_fill(dgx_surface_t *dst, dgx_rect_t r, uint32_t color);

/* Копирование (без альфа-смешивания) региона src в dst (nearest-neighbour
 * масштабирование при разных размерах dr/sr). */
void dgx_blit(dgx_surface_t *dst, const dgx_surface_t *src,
              dgx_rect_t dr, dgx_rect_t sr);

/* Альфа-смешивание src-over с постоянной альфой alpha (0..255) и
 * попиксельной альфой источника (для ARGB8888). */
void dgx_blend(dgx_surface_t *dst, const dgx_surface_t *src,
               dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha);

/* Насыщающее сложение: dst = clamp(dst + src*alpha/255). */
void dgx_blend_add(dgx_surface_t *dst, const dgx_surface_t *src,
                   dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha);

/* Damage-tracking. Прямоугольники пересекающихся/касающихся областей
 * объединяются; при переполнении списка выставляется full=1. */
void dgx_damage_init(dgx_damage_t *d);
int dgx_damage_add(dgx_damage_t *d, dgx_rect_t r); /* 1 добавлено/объединено, 0 нет места/full */
void dgx_damage_clear(dgx_damage_t *d);

/* Present: копирует в scanout dst только области damage из src (back buffer).
 * Если dmg == NULL, dmg->full или dmg->count == 0 — копирует весь кадр. */
void dgx_present(dgx_surface_t *dst, const dgx_surface_t *src,
                 const dgx_damage_t *dmg);

/* Простейший тест backend: возвращает 1, если обе поверхности совместимы
 * по формату/размеру для present. */
int dgx_present_compatible(const dgx_surface_t *dst, const dgx_surface_t *src);

#endif /* DELTA_DELTAGFX_H */
