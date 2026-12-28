#ifndef METEORIT_LLVMPIPE_H
#define METEORIT_LLVMPIPE_H

/* llvmpipe-совместимый программный бэкенд Meteorit (4.L2.4).
 *
 * Узкий C-API без Mesa/LLVM: SIMD-заливка и копирование прямоугольников,
 * многопоточное разбиение строк и плоский треугольный растеризатор.
 * Используется DGL/MGL как быстрый программный путь до появления
 * аппаратных Gallium-драйверов (iris/radeonsi/nouveau). */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LLVMPIPE_ABI_VERSION   1u
#define LLVMPIPE_MAX_THREADS   8u

typedef struct llvmpipe_stats {
    uint64_t fill_calls;
    uint64_t blit_calls;
    uint64_t triangle_calls;
    uint64_t pixels_written;
    uint64_t pixels_copied;
    uint64_t pixels_rasterized;
    uint32_t threads;
    uint32_t last_threads;
    uint32_t simd;
    uint32_t reserved;
} llvmpipe_stats_t;

int llvmpipe_init(uint32_t threads);
void llvmpipe_shutdown(void);
uint32_t llvmpipe_available(void);
uint32_t llvmpipe_threads(void);
uint32_t llvmpipe_simd(void);
const char *llvmpipe_version(void);
void llvmpipe_get_stats(llvmpipe_stats_t *out);
void llvmpipe_reset_stats(void);

/* Заливка прямоугольника в буфер 32-битных пикселей (top-down).
 * stride — шаг строки в пикселях (>= fb_width). Координаты и размеры
 * обрезаются по границам буфера. Возвращает 0 или -1 при ошибке. */
int llvmpipe_fill_rect(uint32_t *pixels, int32_t fb_width, int32_t fb_height,
                       uint32_t stride, int32_t x, int32_t y,
                       uint32_t w, uint32_t h, uint32_t color);

/* Копирование прямоугольника с обрезкой по обоим буферам и поддержкой
 * перекрывающихся областей. stride — в пикселях. */
int llvmpipe_blit_rect(uint32_t *dst, int32_t dw, int32_t dh, uint32_t dstride,
                       int32_t dx, int32_t dy,
                       const uint32_t *src, int32_t sw, int32_t sh,
                       uint32_t sstride, int32_t sx, int32_t sy,
                       uint32_t w, uint32_t h);

/* Плоский одноцветный треугольник (координаты в пикселях, top-down).
 * Использует scanline-заполнение и SIMD-заливку строк. */
int llvmpipe_draw_triangle(uint32_t *pixels, int32_t fb_width,
                           int32_t fb_height, uint32_t stride,
                           float x0, float y0, float x1, float y1,
                           float x2, float y2, uint32_t color);

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_LLVMPIPE_H */
