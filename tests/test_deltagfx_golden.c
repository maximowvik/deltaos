/* tests/test_deltagfx_golden.c — golden-image тесты software renderer и
 * double-buffer swap-chain (GFX-010): точное сравнение пикселей с эталоном,
 * clipping/damage tracking и отсутствие следов старых кадров при flip. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "deltagfx.h"
#include "deltagfx_render.h"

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

/* 4x4 XRGB8888: фон 0x112233, центр 2x2 после clip 0xAABBCC,
 * blit ARGB 0x80FFFFFF в (0,0), blend 50% белого в (3,3). */
static const uint8_t golden_scene[4 * 4 * 4] = {
    0xFF, 0xFF, 0xFF, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0xCC, 0xBB, 0xAA, 0x00,
    0xCC, 0xBB, 0xAA, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0xCC, 0xBB, 0xAA, 0x00,
    0xCC, 0xBB, 0xAA, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x99, 0x90, 0x88, 0x00
};

/* Финальный кадр double-buffer теста: (0,0) красный, (1,0) зелёный,
 * (2,0) жёлтый, остальное — фон 0x112233. */
static const uint8_t golden_flip[4 * 4 * 4] = {
    0x00, 0x00, 0xFF, 0x00,  0x00, 0xFF, 0x00, 0x00,
    0x00, 0xFF, 0xFF, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00,
    0x33, 0x22, 0x11, 0x00,  0x33, 0x22, 0x11, 0x00
};

static int test_golden_scene(void)
{
    uint8_t buf[4 * 4 * 4];
    uint8_t srcb[4];
    dgx_surface_t dst, src;
    dgx_renderer_t r;
    dgx_rect_t full = { 0, 0, 4, 4 };
    dgx_rect_t one = { 0, 0, 1, 1 };
    dgx_rect_t blend_at = { 3, 3, 1, 1 };
    dgx_rect_t clipped;

    memset(buf, 0, sizeof(buf));
    memset(srcb, 0, sizeof(srcb));
    CHECK(dgx_surface_init(&dst, buf, 4, 4, 16, DGX_FMT_XRGB8888, 0)
          == DGX_OK, "dst init");
    CHECK(dgx_surface_init(&src, srcb, 1, 1, 4, DGX_FMT_ARGB8888, 0)
          == DGX_OK, "src init");
    dgx_renderer_init(&r, 0);
    dgx_renderer_set_target(&r, &dst);

    CHECK(dgx_renderer_fill(&r, full, 0x00112233u) == DGX_OK,
          "fill background");
    dgx_renderer_set_clip(&r, 1, 1, 2, 2);
    CHECK(dgx_renderer_fill(&r, full, 0x00AABBCCu) == DGX_OK,
          "clipped fill center");
    CHECK(r.clipped_ops == 1u, "clipped op counted");
    CHECK(dst.clip_enabled == 0, "surface clip restored after renderer op");
    dgx_renderer_reset_clip(&r);

    put_px(&src, 0, 0, 0x80FFFFFFu);
    CHECK(dgx_renderer_blit(&r, &src, one, one) == DGX_OK, "blit 1x1");
    CHECK(dgx_renderer_blend(&r, &src, blend_at, one, 255u) == DGX_OK,
          "blend 50% white");

    CHECK(memcmp(buf, golden_scene, sizeof(golden_scene)) == 0,
          "golden scene bytes match");
    CHECK(px_at(&dst, 0, 0) == 0xFFFFFFFFu, "golden top-left");
    CHECK(px_at(&dst, 1, 1) == 0xFFAABBCCu, "golden center");
    CHECK(px_at(&dst, 3, 3) == 0xFF889099u, "golden blended corner");
    CHECK(r.damage.count == 1u && r.damage.rects[0].x == 0 &&
          r.damage.rects[0].y == 0 && r.damage.rects[0].w == 4u &&
          r.damage.rects[0].h == 4u, "damage merged into full frame");

    /* После очистки damage clip ограничивает и область damage. */
    dgx_renderer_clear_damage(&r);
    dgx_renderer_set_clip(&r, 1, 1, 2, 2);
    CHECK(dgx_renderer_fill(&r, full, 0x00123456u) == DGX_OK,
          "clipped damage fill");
    CHECK(r.damage.count == 1u && r.damage.rects[0].x == 1 &&
          r.damage.rects[0].y == 1 && r.damage.rects[0].w == 2u &&
          r.damage.rects[0].h == 2u, "damage clipped to renderer clip");
    clipped = r.damage.rects[0];
    CHECK(clipped.w == 2u && clipped.h == 2u, "clipped rect valid");
    /* Операция вне clip не вызывает backend и не добавляет damage. */
    dgx_renderer_set_clip(&r, 10, 10, 2, 2);
    dgx_renderer_clear_damage(&r);
    CHECK(dgx_renderer_fill(&r, full, 0xFFFFFFFFu) == DGX_OK,
          "out-of-clip fill is no-op");
    CHECK(r.damage.count == 0u && r.damage.full == 0u &&
          r.damage_full == 0, "out-of-clip adds no damage");
    return 0;
}

static int test_renderer_present(void)
{
    uint8_t buf[4 * 4 * 4];
    uint8_t outb[4 * 4 * 4];
    dgx_surface_t dst, out;
    dgx_renderer_t r;
    dgx_rect_t one = { 2, 2, 1, 1 };
    uint64_t before;

    memset(buf, 0, sizeof(buf));
    memset(outb, 0x5A, sizeof(outb));
    CHECK(dgx_surface_init(&dst, buf, 4, 4, 16, DGX_FMT_XRGB8888, 0)
          == DGX_OK, "dst init");
    CHECK(dgx_surface_init(&out, outb, 4, 4, 16, DGX_FMT_XRGB8888, 0)
          == DGX_OK, "out init");
    dgx_renderer_init(&r, 0);
    dgx_renderer_set_target(&r, &dst);
    CHECK(dgx_renderer_present(&r, &out) == DGX_OK,
          "empty present without invalidate is no-op");
    CHECK(px_at(&out, 0, 0) == 0xFF5A5A5Au, "empty present left scanout");

    CHECK(dgx_renderer_fill(&r, one, 0x00123456u) == DGX_OK, "fill one pixel");
    before = r.presented_pixels;
    CHECK(dgx_renderer_present(&r, &out) == DGX_OK, "partial present");
    CHECK(r.presented_pixels - before == 1u &&
          r.presented_bytes >= 4u, "present stats count one pixel");
    CHECK(px_at(&out, 2, 2) == 0xFF123456u, "damaged pixel presented");
    CHECK(px_at(&out, 0, 0) == 0xFF5A5A5Au, "undamaged pixel untouched");
    CHECK(r.damage.count == 0u, "present clears damage");

    dgx_renderer_invalidate(&r);
    CHECK(dgx_renderer_present(&r, &out) == DGX_OK, "full present");
    CHECK(px_at(&out, 0, 0) == 0xFF000000u, "full present copies target");
    return 0;
}

static int test_golden_flip(void)
{
    uint8_t b0[4 * 4 * 4], b1[4 * 4 * 4], outb[4 * 4 * 4];
    dgx_surface_t s0, s1, out;
    dgx_swapchain_t sc;
    dgx_renderer_t r;
    dgx_damage_t redraw, newdmg;
    dgx_rect_t full = { 0, 0, 4, 4 };
    dgx_rect_t red = { 0, 0, 1, 1 };
    dgx_rect_t green = { 1, 0, 1, 1 };
    dgx_rect_t yellow = { 2, 0, 1, 1 };
    uint64_t before, before_pixels;
    uint32_t before_rects;

    memset(b0, 0, sizeof(b0));
    memset(b1, 0, sizeof(b1));
    memset(outb, 0x5A, sizeof(outb));
    CHECK(dgx_surface_init(&s0, b0, 4, 4, 16, DGX_FMT_XRGB8888, 0)
          == DGX_OK, "b0 init");
    CHECK(dgx_surface_init(&s1, b1, 4, 4, 16, DGX_FMT_XRGB8888, 0)
          == DGX_OK, "b1 init");
    CHECK(dgx_surface_init(&out, outb, 4, 4, 16, DGX_FMT_XRGB8888, 0)
          == DGX_OK, "out init");
    CHECK(dgx_swapchain_init(&sc, &s0, &s1) == DGX_OK, "swapchain init");
    dgx_renderer_init(&r, 0);

    /* Кадр 0: первый буфер невалиден — полная перерисовка и full present. */
    CHECK(dgx_swapchain_begin_frame(&sc, &r, &redraw) == DGX_OK,
          "frame 0 begin");
    CHECK(redraw.full == 1u, "frame 0 requires full redraw");
    CHECK(dgx_renderer_fill(&r, full, 0x00112233u) == DGX_OK,
          "frame 0 background");
    before = sc.bytes_copied;
    CHECK(dgx_swapchain_flip(&sc, &r, &out, 0, 1) == DGX_OK,
          "frame 0 flip");
    CHECK(sc.bytes_copied - before == 64u, "frame 0 copies full frame");
    CHECK(sc.flip_count == 1u && sc.front == 0u && sc.back == 1u,
          "frame 0 front/back");
    CHECK(sc.valid[0] == 1 && sc.valid[1] == 0, "frame 0 validity");
    CHECK(px_at(&out, 0, 0) == 0xFF112233u &&
          px_at(&out, 3, 3) == 0xFF112233u, "frame 0 scanout");

    /* Кадр 1: второй буфер ещё невалиден, но new_damage — только (0,0). */
    CHECK(dgx_swapchain_begin_frame(&sc, &r, &redraw) == DGX_OK,
          "frame 1 begin");
    CHECK(redraw.full == 1u, "frame 1 invalid back full redraw");
    CHECK(dgx_renderer_fill(&r, full, 0x00112233u) == DGX_OK,
          "frame 1 background");
    CHECK(dgx_renderer_fill(&r, red, 0x00FF0000u) == DGX_OK,
          "frame 1 red pixel");
    dgx_damage_init(&newdmg);
    CHECK(dgx_damage_add(&newdmg, red) == 1, "frame 1 new damage");
    before = sc.bytes_copied;
    CHECK(dgx_swapchain_flip(&sc, &r, &out, &newdmg, 0) == DGX_OK,
          "frame 1 flip");
    CHECK(sc.bytes_copied - before == 64u, "frame 1 full copy");
    CHECK(sc.front == 1u && sc.back == 0u &&
          sc.valid[0] && sc.valid[1], "frame 1 front/back/valid");
    CHECK(sc.retained[0].full == 0u && sc.retained[0].count == 1u &&
          sc.retained[0].rects[0].x == 0 && sc.retained[0].rects[0].y == 0 &&
          sc.retained[0].rects[0].w == 1 && sc.retained[0].rects[0].h == 1,
          "frame 1 history propagated only new damage");
    CHECK(px_at(&out, 0, 0) == 0xFFFF0000u, "frame 1 red on scanout");
    CHECK(px_at(&out, 1, 0) == 0xFF112233u, "frame 1 rest background");

    /* Кадр 2: back-буфер должен перерисовать только retained (0,0) + new (1,0). */
    CHECK(dgx_swapchain_begin_frame(&sc, &r, &redraw) == DGX_OK,
          "frame 2 begin");
    CHECK(redraw.full == 0u && redraw.count == 1u &&
          redraw.rects[0].x == 0 && redraw.rects[0].y == 0 &&
          redraw.rects[0].w == 1 && redraw.rects[0].h == 1,
          "frame 2 retained redraw");
    CHECK(dgx_renderer_fill(&r, red, 0x00FF0000u) == DGX_OK,
          "frame 2 redraw stale pixel");
    CHECK(dgx_renderer_fill(&r, green, 0x0000FF00u) == DGX_OK,
          "frame 2 new green pixel");
    dgx_damage_init(&newdmg);
    CHECK(dgx_damage_add(&newdmg, green) == 1, "frame 2 new damage");
    before = sc.bytes_copied;
    before_pixels = sc.pixels_copied;
    before_rects = sc.present_rects;
    CHECK(dgx_swapchain_flip(&sc, &r, &out, &newdmg, 0) == DGX_OK,
          "frame 2 flip");
    CHECK(sc.bytes_copied - before == 8u, "frame 2 copies only merged 2x1");
    CHECK(sc.pixels_copied - before_pixels == 2u &&
          sc.present_rects - before_rects == 1u,
          "frame 2 present stats");
    CHECK(px_at(&out, 0, 0) == 0xFFFF0000u, "frame 2 red stays");
    CHECK(px_at(&out, 1, 0) == 0xFF00FF00u, "frame 2 green");
    CHECK(px_at(&out, 2, 0) == 0xFF112233u, "frame 2 background untouched");
    CHECK(sc.front == 0u && sc.back == 1u, "frame 2 flipped");
    CHECK(sc.retained[1].count == 1u &&
          sc.retained[1].rects[0].x == 1 &&
          sc.retained[1].rects[0].w == 1,
          "frame 2 history for other buffer is only new green");

    /* Кадр 3: история второго буфера (1,0) + новое (2,0). */
    CHECK(dgx_swapchain_begin_frame(&sc, &r, &redraw) == DGX_OK,
          "frame 3 begin");
    CHECK(redraw.full == 0u && redraw.count == 1u &&
          redraw.rects[0].x == 1 && redraw.rects[0].y == 0 &&
          redraw.rects[0].w == 1 && redraw.rects[0].h == 1,
          "frame 3 retained redraw for second buffer");
    CHECK(dgx_renderer_fill(&r, green, 0x0000FF00u) == DGX_OK,
          "frame 3 redraw green");
    CHECK(dgx_renderer_fill(&r, yellow, 0x00FFFF00u) == DGX_OK,
          "frame 3 new yellow");
    dgx_damage_init(&newdmg);
    CHECK(dgx_damage_add(&newdmg, yellow) == 1, "frame 3 new damage");
    before = sc.bytes_copied;
    CHECK(dgx_swapchain_flip(&sc, &r, &out, &newdmg, 0) == DGX_OK,
          "frame 3 flip");
    CHECK(sc.bytes_copied - before == 8u, "frame 3 copies only merged 2x1");
    CHECK(memcmp(out.pixels, golden_flip, sizeof(golden_flip)) == 0,
          "final scanout matches golden flip image");
    CHECK(px_at(&out, 3, 0) == 0xFF112233u, "no stale pixels remain");
    CHECK(sc.flip_count == 4u, "flip count");
    return 0;
}

int main(void)
{
    if (test_golden_scene() != 0)
        return 1;
    if (test_renderer_present() != 0)
        return 1;
    if (test_golden_flip() != 0)
        return 1;
    printf("test_deltagfx_golden: OK\n");
    return 0;
}
