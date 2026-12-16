/* lxtypetest — проверка типов драйверов 2.2.2 через метаданные модулей:
 * input, DRM/KMS, ALSA и network, их загрузку через lcompat/usrdrv. */

#include "libdelta.h"

static int fails;

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static void check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
}

static void zero_bytes(void *ptr, unsigned len)
{
    unsigned char *p = (unsigned char *)ptr;

    while (len--)
        *p++ = 0;
}

static void copy_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void desc_init(struct sys_lxmod_desc *d, const char *name,
                      const char *path, unsigned arg, unsigned type)
{
    zero_bytes(d, sizeof(*d));
    copy_text(d->name, sizeof(d->name), name);
    copy_text(d->version, sizeof(d->version), "1.0.0");
    copy_text(d->path, sizeof(d->path), path);
    d->arg = arg;
    d->max_restarts = 1;
    d->driver_type = type;
}

static int wait_state(const char *name, int state, unsigned tries)
{
    struct sys_lxmod_info info;

    for (unsigned i = 0; i < tries; i++) {
        if (delta_lxmod_info(name, &info) == 1 && info.state == state)
            return 1;
        delta_sleep(10);
    }
    return 0;
}

int delta_main(unsigned drive)
{
    struct sys_lxmod_desc d;
    struct sys_lxmod_info info;
    struct sys_userdrv_info ui;
    const char *path = "/programs/lxdrv.elf";
    const char *names[4] = { "tinput", "tdrm", "talsa", "tnet" };
    const unsigned types[4] = {
        LCOMPAT_DRV_INPUT, LCOMPAT_DRV_DRM_KMS,
        LCOMPAT_DRV_ALSA, LCOMPAT_DRV_NET
    };
    const unsigned args[4] = { 41, 42, 43, 44 };
    int i;

    (void)drive;

    say("lxtypes: driver type metadata and module loading\n");

    desc_init(&d, "badtype", path, 40, LCOMPAT_DRV_TYPE_MAX + 1u);
    check(delta_lxmod_register(&d) < 0, "invalid driver_type rejected");
    check(delta_lxmod_info("badtype", &info) == 0,
          "invalid type module not registered");

    for (i = 0; i < 4; i++) {
        desc_init(&d, names[i], path, args[i], types[i]);
        check(delta_lxmod_register(&d) > 0, "register typed module");
        check(delta_lxmod_info(names[i], &info) == 1 &&
              info.driver_type == types[i],
              "registered module reports driver_type");
    }

    for (i = 0; i < 4; i++) {
        check(delta_lxmod_load(names[i]) == 0, "load typed module");
        check(delta_lxmod_info(names[i], &info) == 1 &&
              info.state == LCOMPAT_STATE_RUNNING && info.pid > 0 &&
              info.driver_type == types[i],
              "typed module running with stored type");
        check(delta_userdrv_info(names[i], &ui) == 1 &&
              ui.state == USRDRV_STATE_RUNNING && ui.pid == info.pid,
              "typed module usrdrv pid matches");
    }

    for (i = 3; i >= 0; i--) {
        check(delta_lxmod_unload(names[i]) == 0, "unload typed module");
        check(wait_state(names[i], LCOMPAT_STATE_STOPPED, 500),
              "typed module stopped");
        check(delta_lxmod_info(names[i], &info) == 1 &&
              info.driver_type == types[i],
              "driver_type kept after unload");
    }

    if (fails) {
        say("LXTYPES TEST: FAIL\n");
        return 1;
    }
    say("LXTYPES TEST: PASS\n");
    return 0;
}
