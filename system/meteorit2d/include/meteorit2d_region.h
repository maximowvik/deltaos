#ifndef METEORIT2D_REGION_H
#define METEORIT2D_REGION_H

#include <stdint.h>

/* libmeteorit2d — общий плоский 2D-движок DeltaOS (пункт 5.3).
 *
 * regions — pixman-подобный набор y-полос (bands) с отсортированными
 * непересекающимися x-интервалами. `rects/count` — уплощённый вид полос
 * (каждый прямоугольник несёт y/h своей полосы) для итерации и API.
 * При переполнении регион деградирует до bounding box (супермножество:
 * лишняя перерисовка безопасна). */

#define M2D_REGION_MAX 64u
#define M2D_REGION_MAX_BANDS 32u

typedef struct m2d_rect {
    int32_t x;
    int32_t y;
    uint32_t w;
    uint32_t h;
} m2d_rect_t;

typedef struct m2d_region_band {
    int32_t y;
    uint32_t h;
    uint16_t first;     /* индекс первого x-интервала в rects[] */
    uint16_t count;     /* число x-интервалов в полосе */
} m2d_region_band_t;

typedef struct m2d_region {
    m2d_rect_t rects[M2D_REGION_MAX];
    uint32_t count;
    m2d_region_band_t bands[M2D_REGION_MAX_BANDS];
    uint32_t band_count;
} m2d_region_t;

void m2d_region_reset(m2d_region_t *reg);
void m2d_region_add_rect(m2d_region_t *reg, m2d_rect_t rect);
void m2d_region_subtract_rect(m2d_region_t *reg, m2d_rect_t rect);
void m2d_region_intersect_rect(m2d_region_t *reg, m2d_rect_t clip);
void m2d_region_translate(m2d_region_t *reg, int32_t dx, int32_t dy);
void m2d_region_merge(m2d_region_t *reg);
uint32_t m2d_region_count(const m2d_region_t *reg);
int m2d_region_get(const m2d_region_t *reg, uint32_t index, m2d_rect_t *out);
uint32_t m2d_region_area(const m2d_region_t *reg);
int m2d_region_empty(const m2d_region_t *reg);

#endif /* METEORIT2D_REGION_H */
