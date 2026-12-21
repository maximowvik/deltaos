/* meteorit-client-test — QEMU-проверка этапа 5: клиентское окно Meteorit
 * через DeltaIPC, INPUT_EVENT и восстановление после рестарта meteoritd. */
#include "libdelta.h"
#include "meteorit/meteorit.h"

static void say(const char *s)
{
    delta_serial_print(s);
}
static void say_u(unsigned v)
{
    char b[16]; int n = 0; unsigned i;
    if (!v) { say("0"); return; }
    while (v && n < 15) { b[n++] = (char)('0' + v % 10u); v /= 10u; }
    for (i = 0; i < (unsigned)n; i++) { char c[2] = { b[n - 1 - (int)i], 0 }; say(c); }
}
static int read_pid(void)
{
    char buf[32]; unsigned len = 0, i; int pid = 0;
    if (!fs_file_read("/system/services/meteoritd/pid", buf, sizeof(buf) - 1u, &len))
        return 0;
    buf[len] = '\0';
    for (i = 0; i < len; i++) {
        if (buf[i] >= '0' && buf[i] <= '9') pid = pid * 10 + (int)(buf[i] - '0');
        else if (pid) break;
    }
    return pid;
}
static void fill(MeteoritSurface *s)
{
    unsigned y, x;
    if (!s || !s->pixels) return;
    for (y = 0; y < (unsigned)s->height; y++) {
        unsigned *row = (unsigned *)((unsigned char *)s->pixels + y * s->pitch);
        for (x = 0; x < (unsigned)s->width; x++)
            row[x] = ((x / 16u + y / 16u) & 1u) ? 0x0020C080u : 0x00D08030u;
    }
}

int delta_main(unsigned drive)
{
    MeteoritDisplay *dpy = 0;
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritWindow *win = 0;
    MeteoritSurface *s;
    MeteoritEvent ev;
    int oldpid, newpid = 0, got_key = 0, st;
    unsigned i, start;
    (void)drive;
    say("METEORIT CLIENT START\n");
    if (meteorit_init(&dpy) != 0 || !dpy ||
        meteorit_get_display_info(dpy, &di) != 0) {
        say("METEORIT CLIENT: FAIL init\n");
        return 1;
    }
    say("METEORIT CLIENT DRIVER: "); say(di.driver); say("\n");
    for (i = 0; i < sizeof(wd); i++) ((unsigned char *)&wd)[i] = 0;
    wd.width = 200; wd.height = 150;
    wd.title[0] = 'm'; wd.title[1] = 'c'; wd.title[2] = 't';
    wd.title[3] = 'e'; wd.title[4] = 's'; wd.title[5] = 't'; wd.title[6] = '\0';
    if (meteorit_window_create(dpy, &wd, &win) != 0 || !win) {
        say("METEORIT CLIENT: FAIL window\n");
        meteorit_shutdown(dpy);
        return 1;
    }
    s = meteorit_window_surface(win);
    fill(s);
    if (meteorit_window_present(win, 0) != 0) {
        say("METEORIT CLIENT: FAIL present\n");
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    say("METEORIT CLIENT READY\n");
    start = delta_uptime_ms();
    while (delta_uptime_ms() - start < 5000u && !got_key) {
        while (meteorit_poll_event(&ev)) {
            if (ev.type == METEORIT_EVENT_KEY) {
                say("METEORIT CLIENT EVENT: key="); say_u((unsigned)ev.key); say("\n");
                if (ev.key == 'a') got_key = 1;
                break;
            }
        }
        delta_sleep(5);
        delta_yield();
    }
    if (!got_key) {
        say("METEORIT CLIENT INPUT: FAIL\n");
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    say("METEORIT CLIENT INPUT: PASS\n");

    oldpid = read_pid();
    if (oldpid > 0)
        (void)delta_kill(oldpid, 15);
    delta_set_prog_args("serve");
    newpid = delta_spawn("/system/services/meteoritd/meteoritd.elf", 0);
    delta_set_prog_args("");
    if (newpid <= 0) {
        say("METEORIT CLIENT RESTART: FAIL spawn\n");
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    start = delta_uptime_ms();
    while (delta_uptime_ms() - start < 4000u) {
        int pid = read_pid();
        if (pid > 0 && pid != oldpid) break;
        delta_sleep(10);
        delta_yield();
    }
    st = meteorit_window_present(win, 1);
    if (st != 0) {
        say("METEORIT CLIENT RESTART: FAIL present="); say_u((unsigned)(-st)); say("\n");
        if (newpid > 0) (void)delta_kill(newpid, 15);
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    say("METEORIT CLIENT RESTART: PASS\n");

    meteorit_window_destroy(win);
    meteorit_shutdown(dpy);
    if (newpid > 0)
        (void)delta_kill(newpid, 15);
    say("METEORIT CLIENT: PASS\n");
    return 0;
}
