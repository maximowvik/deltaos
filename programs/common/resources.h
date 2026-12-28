#ifndef DELTA_RESOURCES_H
#define DELTA_RESOURCES_H
#include <stdint.h>
#define RES_KIND_ICON  1
#define RES_KIND_CURSOR 2
#define RES_KIND_FONT  3
#define RES_KIND_AUDIO 4
typedef struct res_entry {
    char name[64];
    char path[128];
    unsigned size;
} res_entry_t;
typedef struct res_shape {
    int x, y, w, h;
    uint32_t argb;
} res_shape_t;
#define RES_ANIM_MAX_FRAMES 64

typedef struct res_image {
    int width;
    int height;
    uint32_t *pixels; /* 0xAARRGGBB */
    int hot_x;
    int hot_y;
    /* Анимированные курсоры (.ani): текущий кадр лежит в pixels, а
     * полная последовательность кадров — в anim_pixels. */
    int is_animated;
    int frame_count;
    int frame_index;
    uint32_t frame_delay_ms;
    uint32_t frame_last_ms;
    uint32_t *anim_pixels;
    int frame_hot_x[RES_ANIM_MAX_FRAMES];
    int frame_hot_y[RES_ANIM_MAX_FRAMES];
} res_image_t;
typedef struct res_font res_font_t;
const char *res_dir(unsigned kind);
int res_list(unsigned kind, res_entry_t *out, unsigned max);
int res_path(unsigned kind, const char *name, char *out, unsigned cap);
int res_exists(unsigned kind, const char *name);
int res_parse_svg(const char *path, res_shape_t *out, unsigned max);
/* Image/cursor decoders: PNG, JPG, ICO, CUR, SVG(rasterized rects). */
int res_load_image(const char *path, res_image_t *out);
int res_load_image_mem(const unsigned char *data, unsigned size,
                       const char *hint_name, res_image_t *out);
void res_free_image(res_image_t *img);
int res_load_cursor(const char *path, res_image_t *out);
/* Публичные точки входа форматов для модульных ELF-декодеров
 * подсистемы deltaMediaDecoder (decoders-png/ico/svg/jpg). */
int res_decode_png_mem(const unsigned char *data, unsigned size,
                       res_image_t *out);
int res_decode_jpeg_mem(const unsigned char *data, unsigned size,
                        res_image_t *out);
int res_decode_ico_mem(const unsigned char *data, unsigned size,
                       res_image_t *out, int *hot_x, int *hot_y);
int res_decode_svg_mem(const unsigned char *data, unsigned size,
                       res_image_t *out);
int res_cursor_advance(res_image_t *img, uint32_t now_ms);
/* TrueType/OpenType font decoder and glyph rasterizer. */
res_font_t *res_font_load(const char *path);
res_font_t *res_font_load_mem(const unsigned char *data, unsigned size);
void res_font_free(res_font_t *font);
int res_font_has_glyph(res_font_t *font, uint32_t cp);
int res_font_advance(res_font_t *font, uint32_t cp, int pixel_size);
int res_font_glyph(res_font_t *font, uint32_t cp, int pixel_size,
                   unsigned char *alpha, int *out_w, int *out_h,
                   int *advance, int *bear_x, int *bear_y);
/* ClearType: по 3 субпиксельных alpha-канала (RGB) на пиксель. */
int res_font_glyph_lcd(res_font_t *font, uint32_t cp, int pixel_size,
                       unsigned char *rgb, int *out_w, int *out_h,
                       int *advance, int *bear_x, int *bear_y);
int res_font_ascent(res_font_t *font, int pixel_size);
int res_font_descent(res_font_t *font, int pixel_size);
#endif
