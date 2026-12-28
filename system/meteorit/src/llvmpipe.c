/* system/meteorit/src/llvmpipe.c — SIMD/многопоточный программный
 * llvmpipe-совместимый бэкенд Meteorit (4.L2.4). */

#include "meteorit/llvmpipe.h"

#include <stddef.h>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

/* Не подключаем pthread.h: в host-сборке <emmintrin.h> подтягивает
 * системные pthread-типы, а в DeltaOS — минимальный pthread.h; оба варианта
 * несовместимы по typedef. Нужные символы объявляем локально. */
#if defined(LLVMPIPE_HOST_TEST)
typedef unsigned long lp_pthread_t;
#else
typedef int lp_pthread_t;
#endif
extern int pthread_create(lp_pthread_t *thread, const void *attr,
                          void *(*start)(void *), void *arg);
extern int pthread_join(lp_pthread_t thread, void **retval);

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

#define LP_AUTO_THREADS       2u
#define LP_THREAD_MIN_PIXELS  32768u

typedef struct lp_fill_work {
    uint32_t *pixels;
    uint32_t stride;
    int32_t left;
    int32_t top;
    uint32_t width;
    uint32_t rows;
    uint32_t color;
} lp_fill_work_t;

typedef struct lp_blit_work {
    uint32_t *dst;
    const uint32_t *src;
    uint32_t dstride;
    uint32_t sstride;
    int32_t dx;
    int32_t dy;
    int32_t sx;
    int32_t sy;
    uint32_t width;
    uint32_t rows;
} lp_blit_work_t;

static int g_lp_initialized;
static uint32_t g_lp_threads = LP_AUTO_THREADS;
static llvmpipe_stats_t g_lp_stats;

static void lp_auto_init(void)
{
    if (!g_lp_initialized)
        (void)llvmpipe_init(0u);
}

static void lp_fill_span(uint32_t *row, int32_t x0, int32_t x1, uint32_t color)
{
    int32_t x = x0;

    if (!row || x0 >= x1)
        return;
    while (x < x1 && (((uintptr_t)(row + x)) & 15u) != 0u)
        row[x++] = color;
#if defined(__SSE2__)
    if (x + 3 < x1) {
        __m128i v = _mm_set1_epi32((int)color);
        for (; x + 3 < x1; x += 4)
            _mm_storeu_si128((__m128i *)(void *)(row + x), v);
    }
#endif
    while (x < x1)
        row[x++] = color;
}

static void lp_fill_rows(const lp_fill_work_t *w)
{
    uint32_t r;

    if (!w || !w->pixels || w->rows == 0u || w->width == 0u)
        return;
    for (r = 0u; r < w->rows; r++) {
        uint32_t *row = w->pixels +
                        (uint64_t)(uint32_t)(w->top + (int32_t)r) * w->stride;
        lp_fill_span(row, w->left, w->left + (int32_t)w->width, w->color);
    }
}

static void *lp_fill_worker(void *arg)
{
    lp_fill_rows((const lp_fill_work_t *)arg);
    return 0;
}

static void lp_blit_row(uint32_t *dst, const uint32_t *src, uint32_t n)
{
    uint32_t i = 0u;

    if (!dst || !src || n == 0u)
        return;
#if defined(__SSE2__)
    while (i + 3u < n) {
        __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(src + i));
        _mm_storeu_si128((__m128i *)(void *)(dst + i), v);
        i += 4u;
    }
#endif
    while (i < n) {
        dst[i] = src[i];
        i++;
    }
}

static void lp_blit_rows(const lp_blit_work_t *w)
{
    uint32_t r, i;

    if (!w || !w->dst || !w->src || w->rows == 0u || w->width == 0u)
        return;
    /* Перекрывающиеся области в одном буфере копируем скалярно и в
     * безопасном направлении; неперекрывающиеся — построчно через SIMD. */
    if (w->dst == (const uint32_t *)(const void *)w->src &&
        w->dx < w->sx + (int32_t)w->width &&
        w->sx < w->dx + (int32_t)w->width &&
        w->dy < w->sy + (int32_t)w->rows &&
        w->sy < w->dy + (int32_t)w->rows) {
        uint32_t row = w->rows;
        int down = (w->dy > w->sy) ||
                   (w->dy == w->sy && w->dx > w->sx);
        while (row > 0u) {
            uint32_t rr = down ? (row - 1u) : (w->rows - row);
            uint32_t *drow = w->dst +
                (uint64_t)(uint32_t)(w->dy + (int32_t)rr) * w->dstride + w->dx;
            const uint32_t *srow = w->src +
                (uint64_t)(uint32_t)(w->sy + (int32_t)rr) * w->sstride + w->sx;
            if (down) {
                for (i = w->width; i > 0u; i--)
                    drow[i - 1u] = srow[i - 1u];
            } else {
                for (i = 0u; i < w->width; i++)
                    drow[i] = srow[i];
            }
            row--;
        }
        return;
    }
    for (r = 0u; r < w->rows; r++) {
        uint32_t *drow = w->dst +
            (uint64_t)(uint32_t)(w->dy + (int32_t)r) * w->dstride + w->dx;
        const uint32_t *srow = w->src +
            (uint64_t)(uint32_t)(w->sy + (int32_t)r) * w->sstride + w->sx;
        lp_blit_row(drow, srow, w->width);
    }
}

static void *lp_blit_worker(void *arg)
{
    lp_blit_rows((const lp_blit_work_t *)arg);
    return 0;
}

static uint32_t lp_choose_threads(uint64_t pixels, uint32_t rows)
{
    uint32_t n = g_lp_threads ? g_lp_threads : 1u;

    if (n > LLVMPIPE_MAX_THREADS)
        n = LLVMPIPE_MAX_THREADS;
    if (pixels < LP_THREAD_MIN_PIXELS || rows < 2u)
        n = 1u;
    if (n > rows)
        n = rows;
    return n;
}

static uint32_t lp_dispatch_fill(lp_fill_work_t *base, uint32_t rows,
                                 uint32_t threads)
{
    lp_fill_work_t work[LLVMPIPE_MAX_THREADS];
    lp_pthread_t tids[LLVMPIPE_MAX_THREADS];
    int started[LLVMPIPE_MAX_THREADS];
    uint32_t per, i, active = 1u;

    if (threads <= 1u) {
        base->rows = rows;
        lp_fill_rows(base);
        return 1u;
    }
    per = (rows + threads - 1u) / threads;
    if (per == 0u)
        per = 1u;
    for (i = 0u; i < threads; i++) {
        uint32_t off = i * per;
        uint32_t n = (off < rows) ? (rows - off) : 0u;
        if (n > per)
            n = per;
        work[i] = *base;
        work[i].top = base->top + (int32_t)off;
        work[i].rows = n;
        started[i] = 0;
    }
    for (i = 1u; i < threads; i++) {
        if (work[i].rows != 0u &&
            pthread_create(&tids[i], 0, lp_fill_worker, &work[i]) == 0) {
            started[i] = 1;
            active++;
        }
    }
    if (work[0].rows != 0u)
        lp_fill_rows(&work[0]);
    for (i = 1u; i < threads; i++) {
        if (started[i])
            (void)pthread_join(tids[i], 0);
        else if (work[i].rows != 0u)
            lp_fill_rows(&work[i]);
    }
    return active;
}

static uint32_t lp_dispatch_blit(lp_blit_work_t *base, uint32_t rows,
                                 uint32_t threads)
{
    lp_blit_work_t work[LLVMPIPE_MAX_THREADS];
    lp_pthread_t tids[LLVMPIPE_MAX_THREADS];
    int started[LLVMPIPE_MAX_THREADS];
    uint32_t per, i, active = 1u;

    if (threads <= 1u) {
        base->rows = rows;
        lp_blit_rows(base);
        return 1u;
    }
    per = (rows + threads - 1u) / threads;
    if (per == 0u)
        per = 1u;
    for (i = 0u; i < threads; i++) {
        uint32_t off = i * per;
        uint32_t n = (off < rows) ? (rows - off) : 0u;
        if (n > per)
            n = per;
        work[i] = *base;
        work[i].dy = base->dy + (int32_t)off;
        work[i].sy = base->sy + (int32_t)off;
        work[i].rows = n;
        started[i] = 0;
    }
    for (i = 1u; i < threads; i++) {
        if (work[i].rows != 0u &&
            pthread_create(&tids[i], 0, lp_blit_worker, &work[i]) == 0) {
            started[i] = 1;
            active++;
        }
    }
    if (work[0].rows != 0u)
        lp_blit_rows(&work[0]);
    for (i = 1u; i < threads; i++) {
        if (started[i])
            (void)pthread_join(tids[i], 0);
        else if (work[i].rows != 0u)
            lp_blit_rows(&work[i]);
    }
    return active;
}

int llvmpipe_init(uint32_t threads)
{
    if (threads == 0u)
        threads = LP_AUTO_THREADS;
    if (threads > LLVMPIPE_MAX_THREADS)
        threads = LLVMPIPE_MAX_THREADS;
    if (threads == 0u)
        threads = 1u;
    g_lp_threads = threads;
    g_lp_initialized = 1;
    g_lp_stats.threads = threads;
#if defined(__SSE2__)
    g_lp_stats.simd = 1u;
#else
    g_lp_stats.simd = 0u;
#endif
    return 0;
}

void llvmpipe_shutdown(void)
{
    g_lp_initialized = 0;
    g_lp_threads = LP_AUTO_THREADS;
}

uint32_t llvmpipe_available(void)
{
    return 1u;
}

uint32_t llvmpipe_threads(void)
{
    return g_lp_initialized ? g_lp_threads : LP_AUTO_THREADS;
}

uint32_t llvmpipe_simd(void)
{
#if defined(__SSE2__)
    return 1u;
#else
    return 0u;
#endif
}

const char *llvmpipe_version(void)
{
    return "llvmpipe-delta 0.1 (SIMD spans, multithread)";
}

void llvmpipe_get_stats(llvmpipe_stats_t *out)
{
    if (out)
        *out = g_lp_stats;
}

void llvmpipe_reset_stats(void)
{
    uint32_t threads = g_lp_stats.threads;
    uint32_t simd = g_lp_stats.simd;

    g_lp_stats.fill_calls = 0u;
    g_lp_stats.blit_calls = 0u;
    g_lp_stats.triangle_calls = 0u;
    g_lp_stats.pixels_written = 0u;
    g_lp_stats.pixels_copied = 0u;
    g_lp_stats.pixels_rasterized = 0u;
    g_lp_stats.threads = threads;
    g_lp_stats.last_threads = 0u;
    g_lp_stats.simd = simd;
    g_lp_stats.reserved = 0u;
}

int llvmpipe_fill_rect(uint32_t *pixels, int32_t fb_width, int32_t fb_height,
                       uint32_t stride, int32_t x, int32_t y,
                       uint32_t w, uint32_t h, uint32_t color)
{
    int64_t x0, y0, x1, y1;
    uint32_t cw, ch, threads, used;
    lp_fill_work_t base;

    lp_auto_init();
    if (!pixels || fb_width <= 0 || fb_height <= 0 ||
        stride < (uint32_t)fb_width || w == 0u || h == 0u)
        return -1;
    x0 = x;
    y0 = y;
    x1 = x0 + (int64_t)w;
    y1 = y0 + (int64_t)h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)fb_width) x1 = fb_width;
    if (y1 > (int64_t)fb_height) y1 = fb_height;
    if (x0 >= x1 || y0 >= y1)
        return 0;
    cw = (uint32_t)(x1 - x0);
    ch = (uint32_t)(y1 - y0);
    base.pixels = pixels;
    base.stride = stride;
    base.left = (int32_t)x0;
    base.top = (int32_t)y0;
    base.width = cw;
    base.rows = ch;
    base.color = color;
    threads = lp_choose_threads((uint64_t)cw * (uint64_t)ch, ch);
    used = lp_dispatch_fill(&base, ch, threads);
    g_lp_stats.fill_calls++;
    g_lp_stats.pixels_written += (uint64_t)cw * (uint64_t)ch;
    if (used > g_lp_stats.last_threads)
        g_lp_stats.last_threads = used;
    return 0;
}

int llvmpipe_blit_rect(uint32_t *dst, int32_t dw, int32_t dh, uint32_t dstride,
                       int32_t dx, int32_t dy,
                       const uint32_t *src, int32_t sw, int32_t sh,
                       uint32_t sstride, int32_t sx, int32_t sy,
                       uint32_t w, uint32_t h)
{
    int64_t dx0, dy0, sx0, sy0, cw, ch;
    lp_blit_work_t base;
    uint32_t threads, used;

    lp_auto_init();
    if (!dst || !src || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0 ||
        dstride < (uint32_t)dw || sstride < (uint32_t)sw ||
        w == 0u || h == 0u)
        return -1;
    dx0 = dx;
    dy0 = dy;
    sx0 = sx;
    sy0 = sy;
    cw = (int64_t)w;
    ch = (int64_t)h;
    if (dx0 < 0) { sx0 -= dx0; cw += dx0; dx0 = 0; }
    if (sx0 < 0) { dx0 -= sx0; cw += sx0; sx0 = 0; }
    if (dy0 < 0) { sy0 -= dy0; ch += dy0; dy0 = 0; }
    if (sy0 < 0) { dy0 -= sy0; ch += sy0; sy0 = 0; }
    if (dx0 + cw > (int64_t)dw) cw = (int64_t)dw - dx0;
    if (sx0 + cw > (int64_t)sw) cw = (int64_t)sw - sx0;
    if (dy0 + ch > (int64_t)dh) ch = (int64_t)dh - dy0;
    if (sy0 + ch > (int64_t)sh) ch = (int64_t)sh - sy0;
    if (cw <= 0 || ch <= 0)
        return 0;
    base.dst = dst;
    base.src = src;
    base.dstride = dstride;
    base.sstride = sstride;
    base.dx = (int32_t)dx0;
    base.dy = (int32_t)dy0;
    base.sx = (int32_t)sx0;
    base.sy = (int32_t)sy0;
    base.width = (uint32_t)cw;
    base.rows = (uint32_t)ch;
    threads = lp_choose_threads((uint64_t)cw * (uint64_t)ch, (uint32_t)ch);
    used = lp_dispatch_blit(&base, (uint32_t)ch, threads);
    g_lp_stats.blit_calls++;
    g_lp_stats.pixels_copied += (uint64_t)cw * (uint64_t)ch;
    if (used > g_lp_stats.last_threads)
        g_lp_stats.last_threads = used;
    return 0;
}

static int lp_floor_f(float v)
{
    int i = (int)v;
    if ((float)i > v)
        i--;
    return i;
}

static int lp_ceil_f(float v)
{
    int i = (int)v;
    if ((float)i < v)
        i++;
    return i;
}

static void lp_edge_x(float ax, float ay, float bx, float by, float py,
                      float *min_x, float *max_x)
{
    float x;

    if (ay == by)
        return;
    if ((ay <= py && py < by) || (by <= py && py < ay)) {
        x = ax + (py - ay) * (bx - ax) / (by - ay);
        if (x < *min_x) *min_x = x;
        if (x > *max_x) *max_x = x;
    }
}

int llvmpipe_draw_triangle(uint32_t *pixels, int32_t fb_width,
                           int32_t fb_height, uint32_t stride,
                           float x0, float y0, float x1, float y1,
                           float x2, float y2, uint32_t color)
{
    float area, tmp;
    int32_t minx, maxx, miny, maxy, y;
    uint64_t pixels_n = 0u;

    lp_auto_init();
    if (!pixels || fb_width <= 0 || fb_height <= 0 ||
        stride < (uint32_t)fb_width)
        return -1;
    if (!(x0 == x0) || !(y0 == y0) || !(x1 == x1) || !(y1 == y1) ||
        !(x2 == x2) || !(y2 == y2))
        return 0;
    area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area > -0.0001f && area < 0.0001f)
        return 0;
    if (area < 0.0f) {
        tmp = x1; x1 = x2; x2 = tmp;
        tmp = y1; y1 = y2; y2 = tmp;
    }
    minx = lp_floor_f(x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2));
    maxx = lp_ceil_f(x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2));
    miny = lp_floor_f(y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2));
    maxy = lp_ceil_f(y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2));
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > fb_width - 1) maxx = fb_width - 1;
    if (maxy > fb_height - 1) maxy = fb_height - 1;
    if (minx > maxx || miny > maxy)
        return 0;
    for (y = miny; y <= maxy; y++) {
        float py = (float)y + 0.5f;
        float min_x = 1.0e30f;
        float max_x = -1.0e30f;
        int xs, xe;
        lp_edge_x(x0, y0, x1, y1, py, &min_x, &max_x);
        lp_edge_x(x1, y1, x2, y2, py, &min_x, &max_x);
        lp_edge_x(x2, y2, x0, y0, py, &min_x, &max_x);
        if (min_x > max_x)
            continue;
        xs = lp_ceil_f(min_x - 0.5f);
        xe = lp_floor_f(max_x - 0.5f);
        if (xs < 0) xs = 0;
        if (xe > fb_width - 1) xe = fb_width - 1;
        if (xs > xe)
            continue;
        lp_fill_span(pixels + (uint64_t)(uint32_t)y * stride,
                     xs, xe + 1, color);
        pixels_n += (uint64_t)(xe - xs + 1);
    }
    g_lp_stats.triangle_calls++;
    g_lp_stats.pixels_rasterized += pixels_n;
    g_lp_stats.pixels_written += pixels_n;
    return 0;
}
