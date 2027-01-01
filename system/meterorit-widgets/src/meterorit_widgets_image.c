/* meterorit_widgets_image.c — ленивая загрузка картинок виджетов
 * (PNG/JPG/SVG/ICO) через менеджер ресурсов DeltaOS. */
#include "mw_internal.h"
#include "resources.h"
#include "libdelta.h"

static void mw_img_zero(void *p, unsigned n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--)
        *b++ = 0;
}

mw_bitmap_t *mw_image_ensure(mw_widget_t *w)
{
    res_image_t img;
    mw_bitmap_t *bm;

    if (!w) return 0;
    if (w->image_data) return (mw_bitmap_t *)w->image_data;
    if (w->image_state < 0) return 0;
    if (!w->image_path[0]) {
        w->image_state = -1;
        return 0;
    }
    mw_img_zero(&img, (unsigned)sizeof(img));
    if (!res_load_image(w->image_path, &img) ||
        img.width <= 0 || img.height <= 0 || !img.pixels) {
        w->image_state = -1;
        return 0;
    }
    /* Пиксели декодера уже выделены через delta_alloc — забираем владение
     * без второй копии, чтобы не тратить лишний блок кучи процесса. */
    if (img.is_animated || img.anim_pixels) {
        res_free_image(&img);
        w->image_state = -1;
        return 0;
    }
    bm = (mw_bitmap_t *)delta_alloc((unsigned)sizeof(mw_bitmap_t));
    if (!bm) {
        res_free_image(&img);
        w->image_state = -1;
        return 0;
    }
    bm->w = img.width;
    bm->h = img.height;
    bm->pixels = img.pixels;
    img.pixels = 0;
    res_free_image(&img);
    w->image_w = bm->w;
    w->image_h = bm->h;
    w->image_data = bm;
    w->image_state = 1;
    return bm;
}

void mw_image_release(mw_widget_t *w)
{
    mw_bitmap_t *bm;
    if (!w || !w->image_data) return;
    bm = (mw_bitmap_t *)w->image_data;
    if (bm->pixels) delta_free(bm->pixels);
    delta_free(bm);
    w->image_data = 0;
    w->image_w = 0;
    w->image_h = 0;
    w->image_state = 0;
}

void mw_set_image_pixels(mw_widget_t *w, int width, int height,
                         uint32_t *pixels)
{
    mw_bitmap_t *bm;
    if (!w) {
        if (pixels)
            delta_free(pixels);
        return;
    }
    mw_image_release(w);
    w->image_path[0] = '\0';
    if (!pixels || width <= 0 || height <= 0) {
        w->image_state = -1;
        return;
    }
    bm = (mw_bitmap_t *)delta_alloc((unsigned)sizeof(mw_bitmap_t));
    if (!bm) {
        delta_free(pixels);
        w->image_state = -1;
        return;
    }
    bm->w = width;
    bm->h = height;
    bm->pixels = pixels;
    w->image_w = width;
    w->image_h = height;
    w->image_data = bm;
    w->image_state = 1;
}

void mw_ctx_free_images(mw_context_t *ctx)
{
    int i;
    if (!ctx) return;
    for (i = 0; i < ctx->count && i < MW_MAX_WIDGETS; i++)
        mw_image_release(&ctx->widgets[i]);
}
