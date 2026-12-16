/* lxmodtest — проверка Linux Driver Compatibility Layer (TODO 2.2.1):
 * регистрация модулей, разрешение зависимостей, проверка импортов,
 * загрузка через usrdrv, выгрузка и повторная загрузка. */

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

static int str_eq(const char *a, const char *b)
{
    if (!a || !b)
        return a == b;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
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
                      const char *path, unsigned arg, unsigned max_restarts)
{
    zero_bytes(d, sizeof(*d));
    copy_text(d->name, sizeof(d->name), name);
    copy_text(d->version, sizeof(d->version), "1.0.0");
    copy_text(d->path, sizeof(d->path), path);
    d->arg = arg;
    d->max_restarts = max_restarts;
}

static void desc_dep(struct sys_lxmod_desc *d, const char *name)
{
    copy_text(d->deps[d->dep_count], sizeof(d->deps[d->dep_count]), name);
    d->dep_count++;
}

static void desc_import(struct sys_lxmod_desc *d, const char *name)
{
    copy_text(d->imports[d->import_count],
              sizeof(d->imports[d->import_count]), name);
    d->import_count++;
}

static void desc_export(struct sys_lxmod_desc *d, const char *name)
{
    copy_text(d->exports[d->export_count],
              sizeof(d->exports[d->export_count]), name);
    d->export_count++;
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
    struct sys_lxmod_info bi, mi, ti;
    struct sys_userdrv_info ui;
    const char *path = "/programs/lxdrv.elf";

    (void)drive;

    say("lxcompat: loading user-space modules with dependencies\n");

    check(delta_lxmod_info("unknown", &bi) == 0,
          "info unknown module returns 0");

    desc_init(&d, "lxbase", path, 11, 1);
    desc_export(&d, "lx_base_api");
    check(delta_lxmod_register(&d) > 0, "register lxbase");
    check(delta_lxmod_register(&d) < 0, "duplicate module rejected");
    check(delta_userdrv_info("lxbase", &ui) == 1 &&
          ui.state == USRDRV_STATE_STOPPED,
          "lcompat registered module in usrdrv");

    desc_init(&d, "lxmid", path, 21, 1);
    desc_dep(&d, "lxbase");
    desc_import(&d, "lx_base_api");
    desc_export(&d, "lx_mid_api");
    check(delta_lxmod_register(&d) > 0, "register lxmid");

    desc_init(&d, "lxtop", path, 31, 1);
    desc_dep(&d, "lxmid");
    desc_import(&d, "lx_mid_api");
    desc_import(&d, "linuxk_open");
    desc_export(&d, "lx_top_api");
    check(delta_lxmod_register(&d) > 0, "register lxtop");

    desc_init(&d, "lxmissing", path, 40, 0);
    desc_dep(&d, "absent_mod");
    check(delta_lxmod_register(&d) > 0, "register module with missing dep");

    desc_init(&d, "lxcycle_a", path, 50, 0);
    desc_dep(&d, "lxcycle_b");
    check(delta_lxmod_register(&d) > 0, "register cycle module a");

    desc_init(&d, "lxcycle_b", path, 51, 0);
    desc_dep(&d, "lxcycle_a");
    check(delta_lxmod_register(&d) > 0, "register cycle module b");

    desc_init(&d, "lximp", path, 60, 0);
    desc_dep(&d, "lxbase");
    desc_import(&d, "missing_symbol");
    check(delta_lxmod_register(&d) > 0, "register module with missing import");

    check(delta_lxmod_load("unknown") < 0, "load unknown module fails");
    check(delta_lxmod_load("lxmissing") < 0,
          "load with missing dependency fails");
    check(delta_lxmod_load("lxcycle_a") < 0,
          "load with dependency cycle fails");
    check(delta_lxmod_load("lximp") < 0,
          "load with unresolved import fails");
    check(delta_userdrv_info("lxbase", &ui) == 1 &&
          ui.state == USRDRV_STATE_STOPPED,
          "failed import prevalidation does not start dependency");

    check(delta_lxmod_load("lxtop") == 0,
          "load lxtop with dependencies");
    check(delta_lxmod_info("lxbase", &bi) == 1 &&
          bi.state == LCOMPAT_STATE_RUNNING && bi.pid > 0,
          "lxbase running");
    check(delta_lxmod_info("lxmid", &mi) == 1 &&
          mi.state == LCOMPAT_STATE_RUNNING && mi.pid > 0 &&
          mi.deps_loaded == 1,
          "lxmid running with base loaded");
    check(delta_lxmod_info("lxtop", &ti) == 1 &&
          ti.state == LCOMPAT_STATE_RUNNING && ti.pid > 0 &&
          ti.dep_count == 1 && ti.deps_loaded == 1 &&
          ti.import_count == 2 && ti.export_count == 1,
          "lxtop info");
    check(bi.load_seq > 0 && mi.load_seq > bi.load_seq &&
          ti.load_seq > mi.load_seq,
          "load order base -> mid -> top");
    check(delta_userdrv_info("lxtop", &ui) == 1 &&
          ui.state == USRDRV_STATE_RUNNING && ui.pid == ti.pid,
          "lxtop usrdrv pid matches");
    check(delta_lxmod_load("lxtop") == 0,
          "second load is no-op");
    check(delta_lxmod_unload("lxmid") < 0,
          "unload dependency in use refused");

    check(delta_lxmod_unload("lxtop") == 0, "unload lxtop");
    check(wait_state("lxtop", LCOMPAT_STATE_STOPPED, 500),
          "lxtop stopped");
    check(delta_lxmod_unload("lxmid") == 0, "unload lxmid");
    check(wait_state("lxmid", LCOMPAT_STATE_STOPPED, 500),
          "lxmid stopped");
    check(delta_lxmod_unload("lxbase") == 0, "unload lxbase");
    check(wait_state("lxbase", LCOMPAT_STATE_STOPPED, 500),
          "lxbase stopped");

    check(delta_lxmod_load("lxtop") == 0, "reload lxtop after unload");
    check(delta_lxmod_info("lxtop", &ti) == 1 &&
          ti.state == LCOMPAT_STATE_RUNNING,
          "lxtop reloaded");
    check(delta_lxmod_unload("lxtop") == 0, "unload reloaded lxtop");
    check(wait_state("lxtop", LCOMPAT_STATE_STOPPED, 500),
          "reloaded lxtop stopped");
    check(delta_lxmod_unload("lxmid") == 0, "unload reloaded lxmid");
    check(wait_state("lxmid", LCOMPAT_STATE_STOPPED, 500),
          "reloaded lxmid stopped");
    check(delta_lxmod_unload("lxbase") == 0, "unload reloaded lxbase");
    check(wait_state("lxbase", LCOMPAT_STATE_STOPPED, 500),
          "reloaded lxbase stopped");

    if (fails) {
        say("LXCOMPAT TEST: FAIL\n");
        return 1;
    }
    say("LXCOMPAT TEST: PASS\n");
    return 0;
}
