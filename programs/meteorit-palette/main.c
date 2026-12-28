/* programs/meteorit-palette/main.c — модуль конвертации палитры.
 * Проверяет преобразование стандартной VGA-палитры в RGB565/BGRA8888 и
 * сообщает форматы в serial. Библиотека meteorit_palette доступна другим
 * программам через system/meteorit-palette. */
#include "libdelta.h"
#include "meteorit_palette.h"

static char *mp_put(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

int delta_main(unsigned drive)
{
    static const uint32_t vga[8] = {
        0x000000u, 0x0000AAu, 0x00AA00u, 0x00AAAAu,
        0xAA0000u, 0xAA00AAu, 0xAA5500u, 0xAAAAAAu
    };
    meteorit_palette_t src, rgb565, rgba;
    char line[192];
    char *p;
    unsigned i;
    (void)drive;

    (void)delta_set_process_name("meteorit-palette.elf");
    src.count = 8u;
    for (i = 0u; i < 8u; i++)
        src.colors[i] = vga[i];
    meteorit_palette_convert(&src, METEORIT_PALETTE_RGB888,
                             METEORIT_PALETTE_RGB565, &rgb565);
    meteorit_palette_convert(&src, METEORIT_PALETTE_RGB888,
                             METEORIT_PALETTE_BGRA8888, &rgba);
    p = line;
    p = mp_put(p, "METEORIT-PALETTE: ready formats=rgb888,bgr888,rgb565,bgr565,rgb332,argb8888,rgba8888,abgr8888,bgra8888 sample_rgb565=");
    /* простая шестнадцатеричная запись */
    {
        uint32_t v = rgb565.colors[1];
        static const char hex[] = "0123456789ABCDEF";
        int sh;
        for (sh = 28; sh >= 0; sh -= 4)
            *p++ = hex[(v >> sh) & 0xFu];
    }
    p = mp_put(p, " sample_bgra=");
    {
        uint32_t v = rgba.colors[1];
        static const char hex[] = "0123456789ABCDEF";
        int sh;
        for (sh = 28; sh >= 0; sh -= 4)
            *p++ = hex[(v >> sh) & 0xFu];
    }
    p = mp_put(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}
