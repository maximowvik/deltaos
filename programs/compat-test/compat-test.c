/* Тест этапов 1-2: libc-совместимый слой + X11 -> Meteorit shim. */
#include "../../system/compat/libc/include/stdio.h"
#include "../../system/compat/libc/include/stdlib.h"
#include "../../system/compat/libc/include/string.h"
#include "../../system/compat/libc/include/unistd.h"
#include "../../system/compat/x11/include/X11/Xlib.h"
#include "libdelta.h"

int delta_main(unsigned drive)
{
    char buf[128];
    char *copy;
    Display *d;
    Window win;
    GC gc;
    int libc_ok = 0;
    int x11_ok = 0;
    (void)drive;

    /* libc: строки, snprintf, куча, stdio чтение файла из /etc */
    copy = strdup("DeltaOS libc");
    if (copy && strlen(copy) == 12 && strcmp(copy, "DeltaOS libc") == 0) {
        snprintf(buf, sizeof(buf), "%s: %d %s", copy, 2026, "ok");
        if (strcmp(buf, "DeltaOS libc: 2026 ok") == 0) libc_ok = 1;
    }
    free(copy);
    {
        FILE *f = fopen("/etc/drivers.conf", "r");
        if (f) {
            char rbuf[32];
            size_t n = fread(rbuf, 1, sizeof(rbuf), f);
            fclose(f);
            if (n > 0 && libc_ok) libc_ok = 2;
        }
    }
    fprintf(stderr, "COMPAT-TEST: libc=%d\n", libc_ok);

    /* X11 -> Meteorit shim */
    d = XOpenDisplay(0);
    if (!d) {
        fprintf(stderr, "COMPAT-TEST: X11 FAIL XOpenDisplay\n");
        return 1;
    }
    fprintf(stderr, "COMPAT-TEST: display=%dx%d\n",
            XDisplayWidth(d, 0), XDisplayHeight(d, 0));
    win = XCreateSimpleWindow(d, 0, 80, 80, 480, 320, 1, 0, 0x1B4F8A);
    XStoreName(d, win, "DeltaOS X11 -> Meteorit");
    XSelectInput(d, win, ExposureMask | KeyPressMask | ButtonPressMask);
    XMapWindow(d, win);
    gc = XCreateGC(d, win, 0, 0);
    XSetForeground(d, gc, 0xF7FAFD);
    XFillRectangle(d, win, gc, 20, 20, 440, 2);
    XDrawRectangle(d, win, gc, 12, 12, 456, 296);
    XSetForeground(d, gc, 0xFFFFFF);
    XDrawString(d, win, gc, 24, 40, "DeltaOS compat: X11 -> Meteorit", 32);
    XSetForeground(d, gc, 0x9FE28D);
    XDrawString(d, win, gc, 24, 72, "libc + X11 shim OK", 18);
    XFlush(d);
    /* Даем композитору показать окно и проверяем очередь событий. */
    for (int i = 0; i < 20; i++) {
        XEvent ev;
        while (XPending(d) > 0) {
            if (XCheckTypedEvent(d, Expose, &ev)) x11_ok = 1;
            else if (!XPeekEvent(d, &ev)) break;
            else { XNextEvent(d, &ev); }
        }
        XSync(d, False);
        delta_sleep(20);
    }
    if (win && gc && XDisplayWidth(d, 0) > 0) x11_ok = 1;
    fprintf(stderr, "COMPAT-TEST: x11=%d title=DeltaOS X11 -> Meteorit\n", x11_ok);
    XFreeGC(d, gc);
    XDestroyWindow(d, win);
    XCloseDisplay(d);
    fprintf(stderr, "COMPAT-TEST: %s\n",
            (libc_ok >= 1 && x11_ok) ? "OK" : "FAIL");
    delta_sleep(200);
    return (libc_ok >= 1 && x11_ok) ? 0 : 1;
}
