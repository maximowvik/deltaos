/* tests/test_deltagfx.c — host-тест libdeltagfx (целевая архитектура 17.3,
 * GFX-009/GFX-010): валидация поверхностей, clipping, fill/blit/blend,
 * damage-tracking и present (копирование только damage-областей). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "deltagfx.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static uint32_t px_at(const dgx_surface_t *s, uint32_t x, uint32_t y)
{
    const uint8_t *p = s->pixels + (size_t)y * s->stride + (size_t)x * 4u;
    uint32_t a = (s->format == DGX_FMT_ARGB8888) ? (uint32_t)p[3] : 0xFFu;
    return (a << 24) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[1] << 8) | (uint32_t)p[0];
}

static void put_px(dgx_surface_t *s, uint32_t x, uint32_t y, uint32_t c)
{
    uint8_t *p = s->pixels + (size_t)y * s->stride + (size_t)x * 4u;
    p[0] = (uint8_t)(c & 0xFFu);
    p[1] = (uint8_t)((c >> 8) & 0xFFu);
    p[2] = (uint8_t)((c >> 16) & 0xFFu);
    p[3] = (uint8_t)((c >> 24) & 0xFFu);
}

static int test_surface_validation(void)
{
    uint8_t buf[4 * 4 * 4];
    dgx_surface_t s;

    CHECK(dgx_surface_init(&s, buf, 4, 4, 16, DGX_FMT_XRGB8888, 0) == DGX_OK,
          "surface init ok");
    CHECK(dgx_surface_validate(&s) == DGX_OK, "validate ok");
    CHECK(dgx_surface_bytes(&s) == 64, "bytes == 64");
    CHECK(dgx_surface_init(&s, buf, 4, 4, 8, DGX_FMT_XRGB8888, 0) != DGX_OK,
          "stride too small rejected");
    CHECK(dgx_surface_init(&s, buf, 4, 4, 16, 99, 0) != DGX_OK,
          "bad format rejected");
    CHECK(dgx_surface_init(&s, 0, 4, 4, 16, DGX_FMT_XRGB8888, 0) != DGX_OK,
          "null pixels rejected");
    CHECK(dgx_surface_init(&s, buf, 0, 4, 16, DGX_FMT_XRGB8888, 0) != DGX_OK,
          "zero width rejected");
    CHECK(dgx_surface_init(&s, buf, 4, 4, 0xFFFFFFFFu, DGX_FMT_XRGB8888, 0)
          != DGX_OK, "overflow stride*height rejected");
    return 0;
}

static int test_clip(void)
{
    dgx_rect_t r;

    r.x = -2;
    r.y = -1;
    r.w = 6;
    r.h = 4;
    CHECK(dgx_rect_clip(&r, 4, 4) == 1, "clip partially visible");
    CHECK(r.x == 0 && r.y == 0 && r.w == 4 && r.h == 3, "clipped rect");
    r.x = 10;
    r.y = 10;
    r.w = 2;
    r.h = 2;
    CHECK(dgx_rect_clip(&r, 4, 4) == 0, "rect outside");
    CHECK(r.w == 0 && r.h == 0, "outside emptied");

    r.x = 0;
    r.y = 0;
    r.w = 0x7FFFFFFFu;
    r.h = 0x7FFFFFFFu;
    CHECK(dgx_rect_clip(&r, 4, 4) == 1, "huge rect clipped without overflow");
    CHECK(r.w == 4 && r.h == 4, "huge rect = full");
    return 0;
}

static int test_fill(void)
{
    uint8_t buf[4 * 4 * 4];
    dgx_surface_t s;
    dgx_rect_t r;

    memset(buf, 0, sizeof(buf));
    CHECK(dgx_surface_init(&s, buf, 4, 4, 16, DGX_FMT_XRGB8888, 0) == DGX_OK,
          "init");
    r.x = -1;
    r.y = -1;
    r.w = 3;
    r.h = 3;
    dgx_fill(&s, r, 0x00112233u);
    CHECK(px_at(&s, 0, 0) == 0xFF112233u, "filled top-left");
    CHECK(px_at(&s, 1, 1) == 0xFF112233u, "filled 1,1");
    CHECK(px_at(&s, 2, 2) == 0xFF000000u, "outside untouched");
    r.x = 2;
    r.y = 2;
    r.w = 2;
    r.h = 2;
    dgx_fill(&s, r, 0xAA445566u);
    CHECK(px_at(&s, 2, 2) == 0xFF445566u, "XRGB alpha forced");
    CHECK(px_at(&s, 3, 3) == 0xFF445566u, "filled bottom-right");
    return 0;
}

static int test_blit(void)
{
    uint8_t srcb[2 * 2 * 4];
    uint8_t dstb[4 * 4 * 4];
    dgx_surface_t src, dst;
    dgx_rect_t dr, sr;

    memset(srcb, 0, sizeof(srcb));
    memset(dstb, 0, sizeof(dstb));
    CHECK(dgx_surface_init(&src, srcb, 2, 2, 8, DGX_FMT_ARGB8888, 0) == DGX_OK,
          "src init");
    CHECK(dgx_surface_init(&dst, dstb, 4, 4, 16, DGX_FMT_XRGB8888, 0) == DGX_OK,
          "dst init");
    put_px(&src, 0, 0, 0xFF112233u);
    put_px(&src, 1, 0, 0x80112233u);
    put_px(&src, 0, 1, 0xFF445566u);
    put_px(&src, 1, 1, 0xFF778899u);
    dr.x = 2;
    dr.y = 1;
    dr.w = 2;
    dr.h = 2;
    sr.x = 0;
    sr.y = 0;
    sr.w = 2;
    sr.h = 2;
    dgx_blit(&dst, &src, dr, sr);
    CHECK(px_at(&dst, 2, 1) == 0xFF112233u, "blit 0,0");
    CHECK(px_at(&dst, 3, 1) == 0xFF112233u, "blit 1,0 (XRGB ignores src alpha)");
    CHECK(px_at(&dst, 2, 2) == 0xFF445566u, "blit 0,1");
    CHECK(px_at(&dst, 3, 2) == 0xFF778899u, "blit 1,1");
    CHECK(px_at(&dst, 0, 0) == 0xFF000000u, "dst untouched");

    /* Blit с обрезкой: часть за границей экрана не ломает раскладку. */
    dr.x = 3;
    dr.y = 3;
    dr.w = 2;
    dr.h = 2;
    dgx_blit(&dst, &src, dr, sr);
    CHECK(px_at(&dst, 3, 3) == 0xFF112233u, "clipped blit top-left mapped");
    return 0;
}

static int test_blend(void)
{
    uint8_t srcb[1 * 1 * 4];
    uint8_t dstb[1 * 1 * 4];
    dgx_surface_t src, dst;
    dgx_rect_t r;

    memset(srcb, 0, sizeof(srcb));
    memset(dstb, 0, sizeof(dstb));
    CHECK(dgx_surface_init(&src, srcb, 1, 1, 4, DGX_FMT_ARGB8888, 0) == DGX_OK,
          "src init");
    CHECK(dgx_surface_init(&dst, dstb, 1, 1, 4, DGX_FMT_ARGB8888, 0) == DGX_OK,
          "dst init");
    put_px(&src, 0, 0, 0x80FFFFFFu); /* alpha 128 */
    put_px(&dst, 0, 0, 0xFF000000u); /* opaque black */
    r.x = 0; r.y = 0; r.w = 1; r.h = 1;
    dgx_blend(&dst, &src, r, r, 255);
    /* a = 128; (255*128)/255 = 128 */
    CHECK(px_at(&dst, 0, 0) == 0xFF808080u, "blend 50% white over black");
    put_px(&dst, 0, 0, 0xFF000000u);
    dgx_blend(&dst, &src, r, r, 0);
    CHECK(px_at(&dst, 0, 0) == 0xFF000000u, "blend alpha=0 keeps dst");
    put_px(&dst, 0, 0, 0xFF000000u);
    put_px(&src, 0, 0, 0xFFFFFFFFu); /* opaque white */
    dgx_blend(&dst, &src, r, r, 128);
    /* a = 255*128/255 = 128 -> 128 */
    CHECK(px_at(&dst, 0, 0) == 0xFF808080u, "blend opaque src with global alpha");
    return 0;
}

static int test_damage_present(void)
{
    uint8_t srcb[4 * 4 * 4];
    uint8_t dstb[4 * 4 * 4];
    dgx_surface_t src, dst;
    dgx_damage_t dmg;
    dgx_rect_t r;

    memset(srcb, 0, sizeof(srcb));
    memset(dstb, 0, sizeof(dstb));
    CHECK(dgx_surface_init(&src, srcb, 4, 4, 16, DGX_FMT_ARGB8888, 0) == DGX_OK,
          "src init");
    CHECK(dgx_surface_init(&dst, dstb, 4, 4, 16, DGX_FMT_XRGB8888, 0) == DGX_OK,
          "dst init");
    CHECK(dgx_present_compatible(&dst, &src) == 1, "present compatible");
    {
        uint8_t smallb[2 * 2 * 4];
        dgx_surface_t small;
        CHECK(dgx_surface_init(&small, smallb, 2, 2, 8, DGX_FMT_XRGB8888, 0)
              == DGX_OK, "small init");
        CHECK(dgx_present_compatible(&dst, &small) == 0,
              "size mismatch not compatible");
    }

    dgx_damage_init(&dmg);
    CHECK(dmg.count == 0, "damage init");
    r.x = 0; r.y = 0; r.w = 4; r.h = 4;
    put_px(&src, 0, 0, 0xFF111111u);
    put_px(&src, 3, 3, 0xFF222222u);
    put_px(&dst, 0, 0, 0xFFAAAAAAu);
    put_px(&dst, 3, 3, 0xFFBBBBBBu);

    /* Поврeждение только (0,0)-(1,1): (3,3) должен остаться старым. */
    r.x = 0; r.y = 0; r.w = 1; r.h = 1;
    CHECK(dgx_damage_add(&dmg, r) == 1, "damage add");
    dgx_present(&dst, &src, &dmg);
    CHECK(px_at(&dst, 0, 0) == 0xFF111111u, "damaged pixel updated");
    CHECK(px_at(&dst, 3, 3) == 0xFFBBBBBBu, "non-damaged pixel untouched");

    /* Пустой damage -> копируется весь кадр. */
    dgx_damage_clear(&dmg);
    dgx_present(&dst, &src, &dmg);
    CHECK(px_at(&dst, 3, 3) == 0xFF222222u, "full present when damage empty");

    /* NULL damage -> весь кадр. */
    put_px(&dst, 3, 3, 0xFFBBBBBBu);
    dgx_present(&dst, &src, 0);
    CHECK(px_at(&dst, 3, 3) == 0xFF222222u, "full present when damage NULL");

    /* Переполнение списка damage. */
    dgx_damage_init(&dmg);
    for (unsigned i = 0; i < DGX_MAX_DAMAGE; i++)
        CHECK(dgx_damage_add(&dmg, r) == 1, "damage add within capacity");
    CHECK(dgx_damage_add(&dmg, r) == 0, "damage overflow rejected");
    return 0;
}

int main(void)
{
    if (test_surface_validation() != 0)
        return 1;
    if (test_clip() != 0)
        return 1;
    if (test_fill() != 0)
        return 1;
    if (test_blit() != 0)
        return 1;
    if (test_blend() != 0)
        return 1;
    if (test_damage_present() != 0)
        return 1;
    printf("test_deltagfx: OK\n");
    return 0;
}
