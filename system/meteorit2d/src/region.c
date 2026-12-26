/* libmeteorit2d: platform-independent region primitives (пункт 5.3). */
#include "../include/meteorit2d_region.h"

static int32_t m2d_min_i32(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t m2d_max_i32(int32_t a, int32_t b) { return a > b ? a : b; }

static int m2d_rect_empty(const m2d_rect_t *r)
{
    return !r || r->w == 0u || r->h == 0u;
}

static int m2d_rect_intersect(const m2d_rect_t *a, const m2d_rect_t *b,
                              m2d_rect_t *out)
{
    int32_t x0, y0, x1, y1;
    if (!a || !b || !out || m2d_rect_empty(a) || m2d_rect_empty(b))
        return 0;
    x0 = m2d_max_i32(a->x, b->x);
    y0 = m2d_max_i32(a->y, b->y);
    x1 = m2d_min_i32(a->x + (int32_t)a->w, b->x + (int32_t)b->w);
    y1 = m2d_min_i32(a->y + (int32_t)a->h, b->y + (int32_t)b->h);
    if (x1 <= x0 || y1 <= y0)
        return 0;
    out->x = x0;
    out->y = y0;
    out->w = (uint32_t)(x1 - x0);
    out->h = (uint32_t)(y1 - y0);
    return 1;
}

static void m2d_rect_union(const m2d_rect_t *a, const m2d_rect_t *b,
                           m2d_rect_t *out)
{
    int32_t x0 = m2d_min_i32(a->x, b->x);
    int32_t y0 = m2d_min_i32(a->y, b->y);
    int32_t x1 = m2d_max_i32(a->x + (int32_t)a->w, b->x + (int32_t)b->w);
    int32_t y1 = m2d_max_i32(a->y + (int32_t)a->h, b->y + (int32_t)b->h);
    out->x = x0;
    out->y = y0;
    out->w = (uint32_t)(x1 - x0);
    out->h = (uint32_t)(y1 - y0);
}

static int m2d_rect_overlap(const m2d_rect_t *a, const m2d_rect_t *b)
{
    if (!a || !b || m2d_rect_empty(a) || m2d_rect_empty(b))
        return 0;
    return !(a->x + (int32_t)a->w <= b->x ||
             b->x + (int32_t)b->w <= a->x ||
             a->y + (int32_t)a->h <= b->y ||
             b->y + (int32_t)b->h <= a->y);
}

/* Выгодно ли объединять в bounding box (рост площади <= 20%). */
static int m2d_rect_merge_profitable(const m2d_rect_t *a, const m2d_rect_t *b)
{
    m2d_rect_t u;
    uint64_t area_u, area_s;
    m2d_rect_union(a, b, &u);
    area_u = (uint64_t)u.w * (uint64_t)u.h;
    area_s = (uint64_t)a->w * (uint64_t)a->h +
             (uint64_t)b->w * (uint64_t)b->h;
    return area_u * 5u <= area_s * 6u;
}

static int m2d_region_rect_valid(const m2d_rect_t *r)
{
    return r && r->w > 0u && r->h > 0u;
}

static void m2d_region_set_single(m2d_region_t *reg, m2d_rect_t rect)
{
    if (!reg)
        return;
    reg->count = 0u;
    reg->band_count = 0u;
    if (!m2d_region_rect_valid(&rect))
        return;
    reg->rects[0] = rect;
    reg->count = 1u;
    reg->bands[0].y = rect.y;
    reg->bands[0].h = rect.h;
    reg->bands[0].first = 0u;
    reg->bands[0].count = 1u;
    reg->band_count = 1u;
}

void m2d_region_reset(m2d_region_t *reg)
{
    if (!reg)
        return;
    reg->count = 0u;
    reg->band_count = 0u;
}

uint32_t m2d_region_count(const m2d_region_t *reg)
{
    return reg ? reg->count : 0u;
}

int m2d_region_empty(const m2d_region_t *reg)
{
    return !reg || reg->count == 0u;
}

int m2d_region_get(const m2d_region_t *reg, uint32_t index, m2d_rect_t *out)
{
    if (!reg || !out || index >= reg->count)
        return 0;
    *out = reg->rects[index];
    return 1;
}

uint32_t m2d_region_area(const m2d_region_t *reg)
{
    uint32_t i, area = 0u;
    if (!reg)
        return 0u;
    for (i = 0u; i < reg->count; i++)
        area += reg->rects[i].w * reg->rects[i].h;
    return area;
}

static void m2d_region_bounds(const m2d_region_t *reg, m2d_rect_t *out)
{
    int32_t x0, y0, x1, y1;
    uint32_t i;
    if (!out)
        return;
    out->x = 0; out->y = 0; out->w = 0; out->h = 0;
    if (!reg || reg->count == 0u)
        return;
    x0 = reg->rects[0].x;
    y0 = reg->rects[0].y;
    x1 = x0 + (int32_t)reg->rects[0].w;
    y1 = y0 + (int32_t)reg->rects[0].h;
    for (i = 1u; i < reg->count; i++) {
        const m2d_rect_t *r = &reg->rects[i];
        if (r->x < x0) x0 = r->x;
        if (r->y < y0) y0 = r->y;
        if (r->x + (int32_t)r->w > x1) x1 = r->x + (int32_t)r->w;
        if (r->y + (int32_t)r->h > y1) y1 = r->y + (int32_t)r->h;
    }
    out->x = x0;
    out->y = y0;
    out->w = (uint32_t)(x1 - x0);
    out->h = (uint32_t)(y1 - y0);
}

/* Переполнение региона: заменяем bounding box (супермножество). */
static void m2d_region_collapse(m2d_region_t *reg)
{
    m2d_rect_t bb;
    if (!reg || reg->count == 0u)
        return;
    m2d_region_bounds(reg, &bb);
    m2d_region_set_single(reg, bb);
}

/* Слияние x-интервалов полосы: сортировка по x и объединение смежных. */
static uint32_t m2d_region_merge_xruns(m2d_rect_t *xr, uint32_t n)
{
    uint32_t i, j, out_n = 0u;
    if (!xr || n <= 1u)
        return n;
    for (i = 1u; i < n; i++) {
        m2d_rect_t key = xr[i];
        j = i;
        while (j > 0u && xr[j - 1u].x > key.x) {
            xr[j] = xr[j - 1u];
            j--;
        }
        xr[j] = key;
    }
    for (i = 0u; i < n; i++) {
        m2d_rect_t r = xr[i];
        if (out_n > 0u) {
            m2d_rect_t *prev = &xr[out_n - 1u];
            int32_t prev_end = prev->x + (int32_t)prev->w;
            int32_t r_end = r.x + (int32_t)r.w;
            if (r.x <= prev_end) {
                if (r_end > prev_end)
                    prev->w = (uint32_t)(r_end - prev->x);
                continue;
            }
        }
        xr[out_n++] = r;
    }
    return out_n;
}

/* Добавить полосу в регион. Соседние полосы с одинаковыми x-интервалами
 * коалесцируются по y. Возвращает 0 при переполнении ёмкости. */
static int m2d_region_append_band(m2d_region_t *out, int32_t y, uint32_t h,
                                  const m2d_rect_t *xr, uint32_t n)
{
    uint32_t i;
    if (!out || n == 0u || h == 0u)
        return 1;
    if (out->band_count > 0u) {
        m2d_region_band_t *pb = &out->bands[out->band_count - 1u];
        if (pb->y + (int32_t)pb->h == y && pb->count == n) {
            int same = 1;
            for (i = 0u; i < n; i++) {
                m2d_rect_t *pr = &out->rects[pb->first + i];
                if (pr->x != xr[i].x || pr->w != xr[i].w) {
                    same = 0;
                    break;
                }
            }
            if (same) {
                pb->h += h;
                for (i = 0u; i < n; i++)
                    out->rects[pb->first + i].h = pb->h;
                return 1;
            }
        }
    }
    if (out->band_count >= M2D_REGION_MAX_BANDS ||
        out->count + n > M2D_REGION_MAX)
        return 0;
    {
        uint32_t first = out->count;
        for (i = 0u; i < n; i++) {
            out->rects[out->count] = xr[i];
            out->rects[out->count].y = y;
            out->rects[out->count].h = h;
            out->count++;
        }
        out->bands[out->band_count].y = y;
        out->bands[out->band_count].h = h;
        out->bands[out->band_count].first = (uint16_t)first;
        out->bands[out->band_count].count = (uint16_t)n;
        out->band_count++;
    }
    return 1;
}

/* 1D-вычитание x-интервала [cx, cx+cw) из отсортированных полос. */
static int m2d_region_x_subtract(const m2d_rect_t *in, uint32_t n,
                                 int32_t cx, uint32_t cw,
                                 m2d_rect_t *out, uint32_t *out_n)
{
    uint32_t i, k = 0u;
    int64_t c0 = (int64_t)cx;
    int64_t c1 = c0 + (int64_t)cw;
    if (!in || !out || !out_n)
        return 0;
    for (i = 0u; i < n; i++) {
        int64_t x0 = in[i].x;
        int64_t x1 = x0 + (int64_t)in[i].w;
        if (c1 <= x0 || c0 >= x1) {
            if (k >= M2D_REGION_MAX)
                return 0;
            out[k++] = in[i];
            continue;
        }
        if (c0 > x0) {
            if (k >= M2D_REGION_MAX)
                return 0;
            out[k] = in[i];
            out[k].w = (uint32_t)((c0 < x1 ? c0 : x1) - x0);
            k++;
        }
        if (c1 < x1) {
            int64_t nx0 = c1 > x0 ? c1 : x0;
            if (k >= M2D_REGION_MAX)
                return 0;
            out[k] = in[i];
            out[k].x = (int32_t)nx0;
            out[k].w = (uint32_t)(x1 - nx0);
            k++;
        }
    }
    *out_n = k;
    return 1;
}

static void m2d_region_band_x(const m2d_region_t *reg,
                              const m2d_region_band_t *b, m2d_rect_t *xr)
{
    uint32_t i;
    for (i = 0u; i < b->count; i++)
        xr[i] = reg->rects[b->first + i];
}

/* Нормализация: соседние полосы с одинаковыми x-интервалами объединяются. */
void m2d_region_merge(m2d_region_t *reg)
{
    if (!reg || reg->band_count <= 1u)
        return;
    {
        m2d_region_t tmp = *reg;
        uint32_t b;
        m2d_region_reset(reg);
        for (b = 0u; b < tmp.band_count; b++) {
            m2d_rect_t xr[M2D_REGION_MAX];
            const m2d_region_band_t *pb = &tmp.bands[b];
            uint32_t n = pb->count;
            if (n > M2D_REGION_MAX)
                n = M2D_REGION_MAX;
            m2d_region_band_x(&tmp, pb, xr);
            if (!m2d_region_append_band(reg, pb->y, pb->h, xr, n)) {
                m2d_rect_t bb;
                m2d_region_bounds(&tmp, &bb);
                m2d_region_set_single(reg, bb);
                return;
            }
        }
    }
}

void m2d_region_subtract_rect(m2d_region_t *reg, m2d_rect_t cut)
{
    m2d_region_t out;
    uint32_t b;
    int overflow = 0;
    if (!reg || !m2d_region_rect_valid(&cut) || reg->count == 0u)
        return;
    m2d_region_reset(&out);
    {
        int32_t cy0 = cut.y;
        int32_t cy1 = cut.y + (int32_t)cut.h;
        for (b = 0u; b < reg->band_count && !overflow; b++) {
            const m2d_region_band_t *band = &reg->bands[b];
            m2d_rect_t xr[M2D_REGION_MAX];
            int32_t by0 = band->y;
            int32_t by1 = by0 + (int32_t)band->h;
            uint32_t n = band->count;
            if (n > M2D_REGION_MAX)
                n = M2D_REGION_MAX;
            m2d_region_band_x(reg, band, xr);
            if (by1 <= cy0 || by0 >= cy1) {
                if (!m2d_region_append_band(&out, by0, band->h, xr, n))
                    overflow = 1;
                continue;
            }
            if (cy0 > by0) {
                if (!m2d_region_append_band(&out, by0,
                                            (uint32_t)(cy0 - by0), xr, n))
                    overflow = 1;
            }
            if (!overflow) {
                int32_t my0 = by0 > cy0 ? by0 : cy0;
                int32_t my1 = by1 < cy1 ? by1 : cy1;
                if (my1 > my0) {
                    m2d_rect_t outx[M2D_REGION_MAX];
                    uint32_t on = 0u;
                    if (!m2d_region_x_subtract(xr, n, cut.x, cut.w,
                                               outx, &on)) {
                        overflow = 1;
                    } else if (!m2d_region_append_band(
                                   &out, my0, (uint32_t)(my1 - my0),
                                   outx, on)) {
                        overflow = 1;
                    }
                }
            }
            if (!overflow && by1 > cy1) {
                if (!m2d_region_append_band(&out, cy1,
                                            (uint32_t)(by1 - cy1), xr, n))
                    overflow = 1;
            }
        }
    }
    if (overflow) {
        m2d_region_collapse(reg);
        return;
    }
    *reg = out;
}

void m2d_region_add_rect(m2d_region_t *reg, m2d_rect_t rect)
{
    uint32_t b, i;
    int32_t ys[2u * M2D_REGION_MAX_BANDS + 2u];
    uint32_t ny = 0u;
    m2d_region_t out;
    int overflow = 0;

    if (!reg || !m2d_region_rect_valid(&rect))
        return;
    if (reg->count == 0u) {
        m2d_region_set_single(reg, rect);
        return;
    }
    /* Сохраняем эвристику L0.4: одиночный прямоугольник, перекрытый новым
     * и выгодный по площади, объединяется в bounding box (damage-семантика
     * допускает супермножество). */
    if (reg->band_count == 1u && reg->count == 1u &&
        m2d_rect_overlap(&reg->rects[0], &rect) &&
        m2d_rect_merge_profitable(&reg->rects[0], &rect)) {
        m2d_rect_t u;
        m2d_rect_union(&reg->rects[0], &rect, &u);
        m2d_region_set_single(reg, u);
        return;
    }
    for (b = 0u; b < reg->band_count; b++) {
        ys[ny++] = reg->bands[b].y;
        ys[ny++] = reg->bands[b].y + (int32_t)reg->bands[b].h;
    }
    ys[ny++] = rect.y;
    ys[ny++] = rect.y + (int32_t)rect.h;
    for (i = 1u; i < ny; i++) {
        int32_t key = ys[i];
        uint32_t j = i;
        while (j > 0u && ys[j - 1u] > key) {
            ys[j] = ys[j - 1u];
            j--;
        }
        ys[j] = key;
    }
    {
        uint32_t un = 1u;
        for (i = 1u; i < ny; i++)
            if (ys[i] != ys[un - 1u])
                ys[un++] = ys[i];
        ny = un;
    }
    m2d_region_reset(&out);
    for (i = 0u; i + 1u < ny && !overflow; i++) {
        int32_t y0 = ys[i];
        int32_t y1 = ys[i + 1u];
        m2d_rect_t xr[M2D_REGION_MAX];
        uint32_t xn = 0u;
        if (y1 <= y0)
            continue;
        for (b = 0u; b < reg->band_count; b++) {
            const m2d_region_band_t *band = &reg->bands[b];
            int32_t by0 = band->y;
            int32_t by1 = by0 + (int32_t)band->h;
            uint32_t k;
            if (by0 > y0 || by1 < y1)
                continue;
            for (k = 0u; k < band->count; k++) {
                if (xn >= M2D_REGION_MAX) {
                    overflow = 1;
                    break;
                }
                xr[xn++] = reg->rects[band->first + k];
            }
            if (overflow)
                break;
        }
        if (overflow)
            break;
        if (rect.y <= y0 && rect.y + (int32_t)rect.h >= y1) {
            if (xn >= M2D_REGION_MAX) {
                overflow = 1;
                break;
            }
            xr[xn] = rect;
            xn++;
        }
        xn = m2d_region_merge_xruns(xr, xn);
        if (!m2d_region_append_band(&out, y0, (uint32_t)(y1 - y0), xr, xn)) {
            overflow = 1;
            break;
        }
    }
    if (overflow) {
        m2d_rect_t bb;
        m2d_region_bounds(reg, &bb);
        m2d_rect_union(&bb, &rect, &bb);
        m2d_region_set_single(reg, bb);
        return;
    }
    *reg = out;
}

void m2d_region_intersect_rect(m2d_region_t *reg, m2d_rect_t clip)
{
    m2d_region_t out;
    uint32_t b;
    int overflow = 0;
    if (!reg)
        return;
    if (!m2d_region_rect_valid(&clip) || reg->count == 0u) {
        m2d_region_reset(reg);
        return;
    }
    m2d_region_reset(&out);
    {
        int32_t cx0 = clip.x;
        int32_t cx1 = clip.x + (int32_t)clip.w;
        int32_t cy0 = clip.y;
        int32_t cy1 = clip.y + (int32_t)clip.h;
        for (b = 0u; b < reg->band_count && !overflow; b++) {
            const m2d_region_band_t *band = &reg->bands[b];
            int32_t by0 = band->y;
            int32_t by1 = by0 + (int32_t)band->h;
            int32_t iy0 = by0 > cy0 ? by0 : cy0;
            int32_t iy1 = by1 < cy1 ? by1 : cy1;
            m2d_rect_t xr[M2D_REGION_MAX];
            uint32_t xn = 0u, k;
            if (iy1 <= iy0)
                continue;
            for (k = 0u; k < band->count; k++) {
                const m2d_rect_t *r = &reg->rects[band->first + k];
                int32_t x0 = r->x > cx0 ? r->x : cx0;
                int32_t x1 = r->x + (int32_t)r->w < cx1 ?
                             r->x + (int32_t)r->w : cx1;
                if (x1 <= x0)
                    continue;
                if (xn >= M2D_REGION_MAX) {
                    overflow = 1;
                    break;
                }
                xr[xn++] = *r;
                xr[xn - 1u].x = x0;
                xr[xn - 1u].w = (uint32_t)(x1 - x0);
            }
            if (overflow)
                break;
            xn = m2d_region_merge_xruns(xr, xn);
            if (!m2d_region_append_band(&out, iy0, (uint32_t)(iy1 - iy0),
                                        xr, xn)) {
                overflow = 1;
                break;
            }
        }
    }
    if (overflow) {
        m2d_rect_t bb;
        m2d_region_bounds(reg, &bb);
        if (m2d_rect_intersect(&bb, &clip, &bb))
            m2d_region_set_single(reg, bb);
        else
            m2d_region_reset(reg);
        return;
    }
    *reg = out;
}

void m2d_region_translate(m2d_region_t *reg, int32_t dx, int32_t dy)
{
    uint32_t b, i;
    if (!reg)
        return;
    for (b = 0u; b < reg->band_count; b++) {
        m2d_region_band_t *band = &reg->bands[b];
        band->y += dy;
        for (i = 0u; i < band->count; i++) {
            reg->rects[band->first + i].x += dx;
            reg->rects[band->first + i].y = band->y;
        }
    }
}
