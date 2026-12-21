/* meteorit-lifecycle-test — QEMU-проверка 8.1.3: убийство клиента во
 * время серии COMMIT освобождает поверхности, а новый клиент занимает
 * те же слоты. */
#include "libdelta.h"
#include "meteorit/meteorit.h"

#define LC_WINDOWS 4u

static void say(const char *s)
{
    delta_serial_print(s);
}

static void sleep_yield(unsigned ms)
{
    while (ms) {
        unsigned chunk = ms > 10u ? 10u : ms;
        delta_sleep(chunk);
        delta_yield();
        ms -= chunk;
    }
}

static void say_u(unsigned v)
{
    char b[16];
    int n = 0;
    unsigned i;
    if (!v) {
        say("0");
        return;
    }
    while (v && n < 15) {
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    for (i = 0; i < (unsigned)n; i++) {
        char c[2];
        c[0] = b[n - 1 - (int)i];
        c[1] = 0;
        say(c);
    }
}

static int has_arg(const char *args, const char *needle)
{
    unsigned i, j;
    if (!args || !needle || !needle[0])
        return 0;
    for (i = 0; args[i]; i++) {
        for (j = 0; needle[j] && args[i + j] == needle[j]; j++)
            ;
        if (!needle[j])
            return 1;
    }
    return 0;
}

static void fill(MeteoritSurface *s)
{
    unsigned y, x;
    uint32_t *row;
    if (!s || !s->pixels)
        return;
    for (y = 0; y < (unsigned)s->height; y++) {
        row = (uint32_t *)((unsigned char *)s->pixels + (uint64_t)y * s->pitch);
        for (x = 0; x < (unsigned)s->width; x++)
            row[x] = ((x / 8u + y / 8u) & 1u) ? 0x0020A0C0u : 0x00D0A020u;
    }
}

static int open_windows(MeteoritDisplay *dpy, MeteoritWindow *wins[LC_WINDOWS])
{
    unsigned i;
    for (i = 0; i < LC_WINDOWS; i++) {
        MeteoritWindowDesc wd;
        unsigned k;
        for (k = 0; k < sizeof(wd); k++)
            ((unsigned char *)&wd)[k] = 0;
        wd.x = (int)(i * 64u);
        wd.y = (int)((i & 1u) * 64u);
        wd.width = 64u;
        wd.height = 64u;
        wd.title[0] = 'l'; wd.title[1] = 'c';
        wd.title[2] = (char)('0' + (i % 10u)); wd.title[3] = '\0';
        if (meteorit_window_create(dpy, &wd, &wins[i]) != 0 || !wins[i]) {
            say("METEORIT LIFECYCLE: FAIL create surface ");
            say_u(i);
            say("\n");
            return -1;
        }
        fill(meteorit_window_surface(wins[i]));
    }
    return 0;
}

static void close_windows(MeteoritWindow *wins[LC_WINDOWS])
{
    unsigned i;
    for (i = 0; i < LC_WINDOWS; i++) {
        if (wins[i])
            meteorit_window_destroy(wins[i]);
        wins[i] = 0;
    }
}

static int child_main(void)
{
    MeteoritDisplay *dpy = 0;
    MeteoritWindow *wins[LC_WINDOWS];
    unsigned i, frame = 1u, start;
    for (i = 0; i < LC_WINDOWS; i++)
        wins[i] = 0;
    if (meteorit_init(&dpy) != 0 || !dpy) {
        say("METEORIT LIFECYCLE CHILD: FAIL init\n");
        return 1;
    }
    if (open_windows(dpy, wins) != 0) {
        close_windows(wins);
        meteorit_shutdown(dpy);
        return 1;
    }
    say("METEORIT LIFECYCLE CHILD READY\n");
    start = delta_uptime_ms();
    while (delta_uptime_ms() - start < 10000u) {
        for (i = 0; i < LC_WINDOWS; i++) {
            (void)meteorit_window_present(wins[i], frame++);
            delta_yield();
        }
    }
    close_windows(wins);
    meteorit_shutdown(dpy);
    say("METEORIT LIFECYCLE CHILD: TIMEOUT\n");
    return 1;
}

static int check_main(void)
{
    MeteoritDisplay *dpy = 0;
    MeteoritWindow *wins[LC_WINDOWS];
    unsigned i;
    for (i = 0; i < LC_WINDOWS; i++)
        wins[i] = 0;
    if (meteorit_init(&dpy) != 0 || !dpy) {
        say("METEORIT LIFECYCLE CHECK: FAIL init\n");
        return 1;
    }
    if (open_windows(dpy, wins) != 0) {
        close_windows(wins);
        meteorit_shutdown(dpy);
        return 1;
    }
    for (i = 0; i < LC_WINDOWS; i++) {
        if (meteorit_window_present(wins[i], 1u) != 0) {
            say("METEORIT LIFECYCLE CHECK: FAIL present ");
            say_u(i);
            say("\n");
            close_windows(wins);
            meteorit_shutdown(dpy);
            return 1;
        }
    }
    close_windows(wins);
    meteorit_shutdown(dpy);
    say("METEORIT LIFECYCLE CHECK: PASS\n");
    return 0;
}

static int parent_main(void)
{
    MeteoritDisplay *dpy = 0;
    MeteoritWindow *wins[LC_WINDOWS];
    int child, checker, status = 0;
    unsigned i;
    for (i = 0; i < LC_WINDOWS; i++)
        wins[i] = 0;
    say("METEORIT LIFECYCLE: START\n");
    if (meteorit_init(&dpy) != 0 || !dpy) {
        say("METEORIT LIFECYCLE: FAIL parent init\n");
        return 1;
    }
    if (open_windows(dpy, wins) != 0) {
        close_windows(wins);
        meteorit_shutdown(dpy);
        return 1;
    }
    say("METEORIT LIFECYCLE PARENT READY\n");
    delta_set_prog_args("child");
    child = delta_spawn("/programs/meteorit-lifecycle-test.elf", 0);
    delta_set_prog_args("");
    if (child <= 0) {
        say("METEORIT LIFECYCLE: FAIL spawn child\n");
        close_windows(wins);
        meteorit_shutdown(dpy);
        return 1;
    }
    sleep_yield(1500);
    (void)delta_kill(child, 15);
    if (delta_wait(child, &status) != child) {
        say("METEORIT LIFECYCLE: FAIL wait child\n");
        close_windows(wins);
        meteorit_shutdown(dpy);
        return 1;
    }
    say("METEORIT LIFECYCLE KILLED status=");
    say_u((unsigned)status);
    say("\n");
    {
        MeteoritEvent ev;
        unsigned lost = 0, tries = 0;
        while (tries < 200u && lost < LC_WINDOWS) {
            while (meteorit_poll_event(&ev)) {
                if (ev.type == METEORIT_EVENT_SURFACE_LOST &&
                    ev.owner_pid == child)
                    lost++;
            }
            sleep_yield(5);
            tries++;
        }
        if (lost != LC_WINDOWS) {
            say("METEORIT LIFECYCLE: FAIL surface_lost count=");
            say_u(lost);
            say("\n");
            close_windows(wins);
            meteorit_shutdown(dpy);
            return 1;
        }
        say("METEORIT LIFECYCLE SURFACE_LOST ok\n");
    }
    sleep_yield(300);
    delta_set_prog_args("check");
    checker = delta_spawn("/programs/meteorit-lifecycle-test.elf", 0);
    delta_set_prog_args("");
    if (checker <= 0) {
        say("METEORIT LIFECYCLE: FAIL spawn checker\n");
        close_windows(wins);
        meteorit_shutdown(dpy);
        return 1;
    }
    if (delta_wait(checker, &status) != checker || status != 0) {
        say("METEORIT LIFECYCLE: FAIL checker status=");
        say_u((unsigned)status);
        say("\n");
        close_windows(wins);
        meteorit_shutdown(dpy);
        return 1;
    }
    close_windows(wins);
    meteorit_shutdown(dpy);
    say("METEORIT LIFECYCLE: PASS\n");
    return 0;
}

int delta_main(unsigned drive)
{
    char args[64];
    (void)drive;
    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));
    if (has_arg(args, "child"))
        return child_main();
    if (has_arg(args, "check"))
        return check_main();
    return parent_main();
}
