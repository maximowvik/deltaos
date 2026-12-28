#include <stdint.h>

typedef enum meteorit_palette_format {
    METEORIT_PALETTE_RGB888 = 0,
    METEORIT_PALETTE_BGR888,
    METEORIT_PALETTE_RGB565,
    METEORIT_PALETTE_BGR565,
    METEORIT_PALETTE_RGB332,
    METEORIT_PALETTE_ARGB8888,
    METEORIT_PALETTE_RGBA8888,
    METEORIT_PALETTE_ABGR8888,
    METEORIT_PALETTE_BGRA8888
} meteorit_palette_format_t;

typedef struct meteorit_palette {
    uint32_t colors[256];
    uint32_t count;
} meteorit_palette_t;

const char *meteorit_palette_format_name(meteorit_palette_format_t fmt);
int meteorit_palette_format_from_name(const char *name,
                                      meteorit_palette_format_t *out);
uint32_t meteorit_palette_convert_color(uint32_t color,
                                        meteorit_palette_format_t in_fmt,
                                        meteorit_palette_format_t out_fmt);
void meteorit_palette_convert(const meteorit_palette_t *in,
                              meteorit_palette_format_t in_fmt,
                              meteorit_palette_format_t out_fmt,
                              meteorit_palette_t *out);
int meteorit_palette_parse_rgb888(const uint8_t *data, uint32_t len,
                                  meteorit_palette_t *out);
