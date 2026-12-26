#ifndef METEORIT_ACCEL_H
#define METEORIT_ACCEL_H

/* Совместимый фасад: реализация 2D-примитивов вынесена в libmeteorit2d
 * (system/meteorit2d, пункт 5.3). Новый код должен включать
 * "meteorit2d.h" напрямую. */
#include "../../../meteorit2d/include/meteorit2d.h"

#define METEORIT_ACCEL_CAP_FILL   M2D_CAP_FILL
#define METEORIT_ACCEL_CAP_BLIT   M2D_CAP_BLIT
#define METEORIT_ACCEL_CAP_SSE2   M2D_CAP_SSE2
#define METEORIT_ACCEL_CAP_SWAP   M2D_CAP_SWAP
#define METEORIT_ACCEL_CAP_BLEND  M2D_CAP_BLEND

typedef m2d_v4u meteorit_v4u;

static inline unsigned meteorit_accel_caps(void)
{
    return m2d_caps();
}

static inline uint32_t meteorit_accel_pack(uint32_t rgb, unsigned format)
{
    return m2d_pack(rgb, format);
}

static inline void meteorit_accel_fill_row(uint32_t *row, unsigned x0,
                                           unsigned x1, uint32_t raw)
{
    m2d_fill_row(row, x0, x1, raw);
}

static inline void meteorit_accel_copy_row(uint32_t *dst, unsigned dx,
                                           const uint32_t *src, unsigned sx,
                                           unsigned count)
{
    m2d_copy_row(dst, dx, src, sx, count);
}

static inline void meteorit_accel_copy_row_or(uint32_t *dst, unsigned dx,
                                              const uint32_t *src,
                                              unsigned sx, unsigned count,
                                              uint32_t or_mask)
{
    m2d_copy_row_or(dst, dx, src, sx, count, or_mask);
}

static inline uint32_t meteorit_accel_swap_rb_scalar(uint32_t v)
{
    return m2d_swap_rb_scalar(v);
}

static inline void meteorit_accel_swap_rb_row(uint32_t *dst, unsigned dx,
                                              const uint32_t *src,
                                              unsigned sx, unsigned count)
{
    m2d_swap_rb_row(dst, dx, src, sx, count);
}

static inline void meteorit_accel_swap_rb_or_row(uint32_t *dst, unsigned dx,
                                                 const uint32_t *src,
                                                 unsigned sx, unsigned count,
                                                 uint32_t or_mask)
{
    m2d_swap_rb_or_row(dst, dx, src, sx, count, or_mask);
}

static inline uint32_t meteorit_accel_div255(uint32_t v)
{
    return m2d_div255(v);
}

static inline unsigned meteorit_accel_blend_argb_row(uint32_t *dst,
                                                     const uint32_t *src,
                                                     unsigned count)
{
    return m2d_blend_argb_row(dst, src, count);
}

static inline void meteorit_accel_scale_nn_row_mask(uint32_t *dst, unsigned dx,
                                                    const uint32_t *src,
                                                    unsigned count,
                                                    uint32_t step_x_q16,
                                                    uint32_t *sx_acc,
                                                    uint32_t or_mask)
{
    m2d_scale_nn_row_mask(dst, dx, src, count, step_x_q16, sx_acc, or_mask);
}

static inline void meteorit_accel_scale_nn_row(uint32_t *dst, unsigned dx,
                                               const uint32_t *src,
                                               unsigned count,
                                               uint32_t step_x_q16,
                                               uint32_t *sx_acc)
{
    m2d_scale_nn_row(dst, dx, src, count, step_x_q16, sx_acc);
}

static inline unsigned meteorit_accel_blend_mask_row(uint32_t *dst,
                                                     const uint8_t *mask,
                                                     unsigned count,
                                                     uint32_t fg)
{
    return m2d_blend_mask_row(dst, mask, count, fg);
}

#endif /* METEORIT_ACCEL_H */
