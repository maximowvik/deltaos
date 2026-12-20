/* Тестовый user-space драйвер этапа 1: проверяет, что после закрытия
 * boot-доступа не-владелец DRM-lease получает отказ FB_GET/FB_SET. */
#include "libdelta.h"

static void say(const char *s)
{
    serial_print(s);
}

static void say_i(int v)
{
    char b[16];
    int n = 0;
    if (v < 0) { say("-"); v = -v; }
    if (v == 0) { say("0"); return; }
    while (v && n < 15) { b[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) { char c[2] = { b[--n], 0 }; say(c); }
}

int delta_main(unsigned drive)
{
    struct sys_drv_fb_info fi;
    struct sys_drv_fb_info req;
    int get_rc;
    int set_rc;
    (void)drive;

    for (unsigned i = 0; i < sizeof(fi); i++)
        ((unsigned char *)&fi)[i] = 0;
    for (unsigned i = 0; i < sizeof(req); i++)
        ((unsigned char *)&req)[i] = 0;
    req.width = 640u;
    req.height = 480u;
    req.bpp = 32u;
    req.pitch = 640u * 4u;
    req.format = 1u;
    req.addr_lo = 0x100000u;

    get_rc = delta_drv_fb_get(&fi);
    set_rc = delta_drv_fb_set(&req);

    say("FBPROBE: get=");
    say_i(get_rc);
    say(" set=");
    say_i(set_rc);
    say("\n");
    delta_sleep(50);
    return 0;
}
