/* Host-тест libmeteorit2d (пункт 5.3): regions и blitter-примитивы m2d_*. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "meteorit2d.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) { fails++; printf("FAIL: %s\n", what); }
}

static uint32_t pattern(unsigned i)
{
    return 0xFF000000u | ((i * 37u) & 0xFFu) << 16 |
           ((i * 17u) & 0xFFu) << 8 | ((i * 7u) & 0xFFu);
}

static int test_regions(void)
{
    m2d_region_t r;
    m2d_rect_t out, rect;

    /* Пустой регион и добавление одного прямоугольника. */
    m2d_region_reset(&r);
    check(m2d_region_empty(&r), "empty after reset");
    check(m2d_region_area(&r) == 0u, "area 0");
    m2d_region_add_rect(&r, (m2d_rect_t){ 0, 0, 10, 10 });
    check(!m2d_region_empty(&r), "non-empty after add");
    check(m2d_region_count(&r) == 1u, "one rect");
    check(m2d_region_area(&r) == 100u, "area 100");
    check(m2d_region_get(&r, 0u, &out) == 1 &&
          out.x == 0 && out.y == 0 && out.w == 10 && out.h == 10,
          "get first rect");
    check(m2d_region_get(&r, 1u, &out) == 0, "get out of range");

    /* Два непересекающихся прямоугольника остаются двумя полосами. */
    m2d_region_add_rect(&r, (m2d_rect_t){ 20, 0, 10, 10 });
    check(m2d_region_count(&r) == 2u, "two disjoint rects");
    check(m2d_region_area(&r) == 200u, "area 200");

    /* Вычитание центральной полосы из одного прямоугольника. */
    m2d_region_reset(&r);
    m2d_region_add_rect(&r, (m2d_rect_t){ 0, 0, 30, 30 });
    m2d_region_subtract_rect(&r, (m2d_rect_t){ 10, 10, 10, 10 });
    check(m2d_region_area(&r) == 800u, "subtract area 800");
    check(m2d_region_count(&r) >= 1u, "subtract keeps region");

    /* Пересечение обрезает регион до clip. */
    m2d_region_reset(&r);
    m2d_region_add_rect(&r, (m2d_rect_t){ 0, 0, 20, 40 });
    m2d_region_intersect_rect(&r, (m2d_rect_t){ 5, 10, 10, 20 });
    check(m2d_region_area(&r) == 200u, "intersect area 200");
    check(m2d_region_get(&r, 0u, &rect) == 1 &&
          rect.x >= 5 && rect.y >= 10 &&
          rect.x + (int32_t)rect.w <= 15 &&
          rect.y + (int32_t)rect.h <= 30,
          "intersect bounds");

    /* Сдвиг региона. */
    m2d_region_translate(&r, 3, -4);
    check(m2d_region_get(&r, 0u, &out) == 1 &&
          out.x == 8 && out.y == 6 && out.w == 10 && out.h == 20,
          "translate rect");

    /* Нормализация и пустой clip. */
    m2d_region_reset(&r);
    m2d_region_add_rect(&r, (m2d_rect_t){ 0, 0, 10, 10 });
    m2d_region_intersect_rect(&r, (m2d_rect_t){ 100, 100, 5, 5 });
    check(m2d_region_empty(&r), "intersect outside empties");
    m2d_region_add_rect(&r, (m2d_rect_t){ 0, 0, 10, 10 });
    m2d_region_merge(&r);
    check(m2d_region_count(&r) == 1u, "merge keeps one rect");
    return 0;
}

static int test_blitter(void)
{
    uint32_t src[64], dst[64];
    for (unsigned i = 0; i < 64u; i++)
        src[i] = pattern(i);

    for (unsigned off = 0; off < 4u; off++) {
        for (unsigned n = 1u; n <= 20u; n++) {
            for (unsigned i = 0; i < 64u; i++) dst[i] = 0;
            m2d_fill_row(dst, off, off + n, 0x11223344u);
            for (unsigned i = 0; i < off; i++)
                check(dst[i] == 0, "m2d fill left untouched");
            for (unsigned i = off; i < off + n; i++)
                check(dst[i] == 0x11223344u, "m2d fill body");
            for (unsigned i = off + n; i < 64u; i++)
                check(dst[i] == 0, "m2d fill right untouched");

            for (unsigned i = 0; i < 64u; i++) dst[i] = 0;
            m2d_copy_row(dst, off, src, off, n);
            for (unsigned i = 0; i < n; i++)
                check(dst[off + i] == src[off + i], "m2d copy row");

            for (unsigned i = 0; i < 64u; i++) dst[i] = 0;
            m2d_copy_row_or(dst, off, src, off, n, 0xFF000000u);
            for (unsigned i = 0; i < n; i++)
                check(dst[off + i] == (src[off + i] | 0xFF000000u),
                      "m2d copy row alpha");
        }
    }

    dst[0] = 0xFF000000u; dst[1] = 0xFF112233u; dst[2] = 0xFF445566u;
    src[0] = 0x00FFFFFFu; src[1] = 0xFFFF0000u; src[2] = 0x8000FF00u;
    check(m2d_blend_argb_row(dst, src, 3u) == 1u, "m2d blend count");
    check(dst[0] == 0xFF000000u, "m2d blend alpha 0");
    check(dst[1] == 0xFFFF0000u, "m2d blend alpha 255");
    check(dst[2] == 0xFF22AA33u, "m2d blend alpha 128");

    {
        uint32_t s[4] = { 0xFF000001u, 0xFF000002u, 0xFF000003u, 0xFF000004u };
        uint32_t d[8] = { 0 };
        uint32_t acc = 0u;
        m2d_scale_nn_row(d, 0u, s, 8u, 0x8000u, &acc);
        check(d[0] == s[0] && d[1] == s[0] && d[2] == s[1] &&
              d[3] == s[1] && d[6] == s[3] && d[7] == s[3], "m2d scale nn");
    }
    return 0;
}

int main(void)
{
    test_regions();
    test_blitter();
    if (fails) {
        printf("METEORIT2D TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("METEORIT2D TEST: PASS\n");
    return 0;
}
