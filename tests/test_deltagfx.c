/* tests/test_deltagfx.c — host-тест libdeltagfx (целевая архитектура 17.3,
 * GFX-009/GFX-010): валидация поверхностей, clipping, fill/blit/blend/
 * blend_add, форматы BGR/RGB, damage-tracking, present и backend-контракт. */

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
    uint32_t r, g, b, a;

    if (s->format == DGX_FMT_XBGR8888 || s->format == DGX_FMT_ABGR8888) {
        r = p[0];
        g = p[1];
        b = p[2];
        a = (s->format == DGX_FMT_ABGR8888) ? (uint32_t)p[3] : 0xFFu;
    } else {
        b = p[0];
        g = p[1];
        r = p[2];
        a = (s->format == DGX_FMT_ARGB8888) ? (uint32_t)p[3] : 0xFFu;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void put_px(dgx_surface_t *s, uint32_t x, uint32_t y, uint32_t c)
{
    uint8_t *p = s->pixels + (size_t)y * s->stride + (size_t)x * 4u;
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    uint32_t a = (c >> 24) & 0xFFu;

    if (s->format == DGX_FMT_XBGR8888 || s->format == DGX_FMT_ABGR8888) {
        p[0] = (uint8_t)r;
        p[1] = (uint8_t)g;
        p[2] = (uint8_t)b;
        p[3] = (s->format == DGX_FMT_ABGR8888) ? (uint8_t)a : 0u;
    } else {
        p[0] = (uint8_t)b;
        p[1] = (uint8_t)g;
        p[2] = (uint8_t)r;
        p[3] = (s->format == DGX_FMT_ARGB8888) ? (uint8_t)a : 0u;
    }
}

static int test_surface_validation(void)
{
    uint8_t buf[4 * 4 * 4];
    dgx_surface_t s;

    CHECK(dgx_surface_init(&s, buf, 4, 4, 16, DGX_FMT_XRGB8888, 0) == DGX_OK,
          "surface init ok");
    CHECK(dgx_surface_validate(&s) == DGX_OK, "validate ok");
    CHECK(dgx_surface_bytes(&s) == 64, "bytes == 64");
    CHECK(dgx_surface_init(&s, buf, 4, 4, 16, DGX_FMT_XBGR8888, 0) == DGX_OK,
          "XBGR surface init ok");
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

    /* XBGR8888: байты в памяти R,G,B,X (word 0x00BBGGRR). */
    memset(buf, 0, sizeof(buf));
    CHECK(dgx_surface_init(&s, buf, 4, 4, 16, DGX_FMT_XBGR8888, 0) == DGX_OK,
          "XBGR init");
    r.x = 0;
    r.y = 0;
    r.w = 1;
    r.h = 1;
    dgx_fill(&s, r, 0xFF112233u);
    CHECK(buf[0] == 0x11 && buf[1] == 0x22 && buf[2] == 0x33 && buf[3] == 0,
          "XBGR bytes R,G,B,X");
    CHECK(px_at(&s, 0, 0) == 0xFF112233u, "XBGR pixel value");

    /* ABGR8888: bytes R,G,B,A; alpha сохраняется. */
    memset(buf, 0, sizeof(buf));
    CHECK(dgx_surface_init(&s, buf, 2, 2, 8, DGX_FMT_ABGR8888, 0) == DGX_OK,
          "ABGR init");
    r.x = 0; r.y = 0; r.w = 1; r.h = 1;
    dgx_fill(&s, r, 0x80112233u);
    CHECK(buf[0] == 0x11 && buf[1] == 0x22 && buf[2] == 0x33 &&
          buf[3] == 0x80, "ABGR bytes R,G,B,A preserve alpha");
    CHECK(px_at(&s, 0, 0) == 0x80112233u, "ABGR pixel value");

    /* Clip поверхности ограничивает вывод. */
    CHECK(dgx_surface_init(&s, buf, 4, 4, 16, DGX_FMT_XBGR8888, 0) == DGX_OK,
          "XBGR init for clip");
    dgx_fill(&s, (dgx_rect_t){ 0, 0, 4, 4 }, 0xFF112233u);
    dgx_surface_set_clip(&s, 1, 1, 2, 2);
    r.x = 0;
    r.y = 0;
    r.w = 4;
    r.h = 4;
    dgx_fill(&s, r, 0xFF000000u);
    CHECK(px_at(&s, 0, 0) == 0xFF112233u, "clip keeps outside untouched");
    CHECK(px_at(&s, 2, 2) == 0xFF000000u, "clip area filled");
    dgx_surface_reset_clip(&s);
    CHECK(s.clip_enabled == 0, "clip reset");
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

    /* Blit ARGB -> XBGR конвертирует каналы (R,G,B,X). */
    {
        uint8_t xb[4];
        dgx_surface_t xdst;
        memset(xb, 0, sizeof(xb));
        CHECK(dgx_surface_init(&xdst, xb, 1, 1, 4, DGX_FMT_XBGR8888, 0)
              == DGX_OK, "XBGR dst init");
        dr.x = 0; dr.y = 0; dr.w = 1; dr.h = 1;
        sr.x = 0; sr.y = 0; sr.w = 1; sr.h = 1;
        put_px(&src, 0, 0, 0xFF112233u);
        dgx_blit(&xdst, &src, dr, sr);
        CHECK(xb[0] == 0x11 && xb[1] == 0x22 && xb[2] == 0x33,
              "ARGB->XBGR channels");
    }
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

    /* Насыщающее сложение (DRM_WIN_BLEND_ADD): dst + src*alpha/255. */
    put_px(&dst, 0, 0, 0xFF102030u);
    put_px(&src, 0, 0, 0xFFFFFFFFu);
    dgx_blend_add(&dst, &src, r, r, 128);
    /* r=0x10+255*128/255=0x90, g=0x20+128=0xA0, b=0x30+128=0xB0 */
    CHECK(px_at(&dst, 0, 0) == 0xFF90A0B0u, "blend_add 50% white");
    put_px(&dst, 0, 0, 0xFFF0F0F0u);
    dgx_blend_add(&dst, &src, r, r, 128);
    CHECK(px_at(&dst, 0, 0) == 0xFFFFFFFFu, "blend_add saturates");
    put_px(&dst, 0, 0, 0xFF102030u);
    dgx_blend_add(&dst, &src, r, r, 0);
    CHECK(px_at(&dst, 0, 0) == 0xFF102030u, "blend_add alpha=0 keeps dst");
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

    /* Повреждение только (0,0)-(1,1): (3,3) должен остаться старым. */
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

    /* Объединение пересекающихся/касающихся damage-областей. */
    dgx_damage_init(&dmg);
    {
        dgx_rect_t a = { 0, 0, 2, 2 };
        dgx_rect_t b = { 2, 0, 1, 2 };
        CHECK(dgx_damage_add(&dmg, a) == 1, "damage add first");
        CHECK(dgx_damage_add(&dmg, b) == 1, "damage add adjacent merges");
        CHECK(dmg.count == 1 && dmg.rects[0].x == 0 &&
              dmg.rects[0].y == 0 && dmg.rects[0].w == 3 &&
              dmg.rects[0].h == 2, "damage union merged");
    }

    /* Переполнение списка damage: 8 раздельных + 9-й -> full. */
    dgx_damage_init(&dmg);
    for (unsigned i = 0; i < DGX_MAX_DAMAGE; i++) {
        dgx_rect_t one;
        one.x = (int32_t)((i % 4u) * 2u);
        one.y = (int32_t)((i / 4u) * 2u);
        one.w = 1u;
        one.h = 1u;
        CHECK(dgx_damage_add(&dmg, one) == 1, "damage add within capacity");
    }
    {
        dgx_rect_t extra = { 8, 0, 1, 1 };
        CHECK(dgx_damage_add(&dmg, extra) == 0, "damage overflow rejected");
        CHECK(dmg.full == 1u && dmg.count == 0u,
              "damage overflow marks full frame");
    }
    /* full damage заставляет present скопировать весь кадр. */
    {
        uint8_t sb[4 * 4 * 4];
        uint8_t db[4 * 4 * 4];
        dgx_surface_t ss, dd;
        memset(sb, 0, sizeof(sb));
        memset(db, 0, sizeof(db));
        CHECK(dgx_surface_init(&ss, sb, 4, 4, 16, DGX_FMT_XRGB8888, 0)
              == DGX_OK, "full damage src init");
        CHECK(dgx_surface_init(&dd, db, 4, 4, 16, DGX_FMT_XRGB8888, 0)
              == DGX_OK, "full damage dst init");
        put_px(&ss, 3, 3, 0x00112233u);
        dgx_present(&dd, &ss, &dmg);
        CHECK(px_at(&dd, 3, 3) == 0xFF112233u, "full damage present copies all");
    }
    return 0;
}

static int g_be_fill_calls;
static int g_be_blend_calls;

static int be_fill(void *ctx, dgx_surface_t *dst, dgx_rect_t r,
                   uint32_t color)
{
    int *counter = (int *)ctx;
    if (counter)
        (*counter)++;
    dgx_fill(dst, r, color);
    return DGX_OK;
}

static int be_blend(void *ctx, dgx_surface_t *dst, const dgx_surface_t *src,
                    dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    int *counter = (int *)ctx;
    if (counter)
        (*counter)++;
    dgx_blend(dst, src, dr, sr, alpha);
    return DGX_OK;
}

static int test_backend(void)
{
    static const dgx_backend_ops_t ops = {
        .name = "test",
        .fill = be_fill,
        .blend = be_blend,
    };
    dgx_backend_t be;
    uint8_t dstb[4 * 4 * 4];
    uint8_t srcb[1 * 1 * 4];
    dgx_surface_t dst, src;
    dgx_rect_t r;

    memset(dstb, 0, sizeof(dstb));
    memset(srcb, 0, sizeof(srcb));
    CHECK(dgx_surface_init(&dst, dstb, 4, 4, 16, DGX_FMT_XRGB8888, 0)
          == DGX_OK, "dst init");
    CHECK(dgx_surface_init(&src, srcb, 1, 1, 4, DGX_FMT_ARGB8888, 0)
          == DGX_OK, "src init");
    put_px(&src, 0, 0, 0xFFFFFFFFu);

    be.name = "test";
    be.ops = &ops;
    be.ctx = &g_be_fill_calls;
    r.x = 0; r.y = 0; r.w = 2; r.h = 2;
    CHECK(dgx_backend_fill(&be, &dst, r, 0xFF000000u) == DGX_OK,
          "backend fill ok");
    CHECK(g_be_fill_calls == 1, "backend fill op invoked");
    CHECK(px_at(&dst, 0, 0) == 0xFF000000u, "backend fill applied");

    be.ctx = &g_be_blend_calls;
    r.x = 0; r.y = 0; r.w = 1; r.h = 1;
    CHECK(dgx_backend_blend(&be, &dst, &src, r, r, 128) == DGX_OK,
          "backend blend ok");
    CHECK(g_be_blend_calls == 1, "backend blend op invoked");

    /* Операция, отсутствующая в ops, уходит в программный fallback. */
    {
        dgx_rect_t dr = { 1, 1, 1, 1 };
        dgx_rect_t sr = { 0, 0, 1, 1 };
        CHECK(dgx_backend_blit(&be, &dst, &src, dr, sr) == DGX_OK,
              "backend blit fallback ok");
        CHECK(px_at(&dst, 1, 1) == 0xFFFFFFFFu, "backend blit fallback applied");
    }

    /* NULL backend -> программная реализация. */
    r.x = 0; r.y = 0; r.w = 2; r.h = 2;
    CHECK(dgx_backend_fill(0, &dst, r, 0x00123456u) == DGX_OK,
          "null backend fill ok");
    CHECK(px_at(&dst, 1, 1) == 0xFF123456u, "null backend fill applied");
    CHECK(px_at(&dst, 3, 3) == 0xFF000000u, "null backend fill clipped");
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
    if (test_backend() != 0)
        return 1;
    printf("test_deltagfx: OK\n");
    return 0;
}
