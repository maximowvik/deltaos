/* Host-тест libmeteorit-gui (пункт 5.4): UTF-8, упаковка пикселей,
 * геометрия виджетов. */
#include <stdint.h>
#include <stdio.h>
#include "meteorit_gui.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) { fails++; printf("FAIL: %s\n", what); }
}

int main(void)
{
    const char *p = "A\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82!";
    uint32_t cp;

    cp = mg_utf8_next(&p);
    check(cp == 'A', "utf8 ascii");
    cp = mg_utf8_next(&p);
    check(cp == 0x041Fu, "utf8 cyrillic P");
    cp = mg_utf8_next(&p);
    check(cp == 0x0440u, "utf8 cyrillic r");
    while ((cp = mg_utf8_next(&p)) != 0u)
        ;
    check(mg_utf8_next(&p) == 0u, "utf8 end");

    check(mg_pack_rgb(DELTA_FMT_XRGB8888_LE, 0x00123456u) == 0x00123456u,
          "pack xrgb");
    check(mg_pack_rgb(DELTA_FMT_XBGR8888_LE, 0x00123456u) == 0x00563412u,
          "pack xbgr");
    check(mg_argb(0x00123456u) == 0xFF123456u, "argb");
    check(mg_rect_contains(10, 20, 30, 40, 10, 20), "rect top-left");
    check(mg_rect_contains(10, 20, 30, 40, 39, 59), "rect bottom-right");
    check(!mg_rect_contains(10, 20, 30, 40, 40, 20), "rect outside");
    check(!mg_rect_contains(10, 20, 0, 40, 10, 20), "rect empty");

    if (fails) {
        printf("METEORIT GUI TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("METEORIT GUI TEST: PASS\n");
    return 0;
}
