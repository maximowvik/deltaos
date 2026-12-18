/* evdevtest — проверка подсистемы ввода DeltaOS (TODO 4.3.1/4.3.2) в QEMU:
 * таблица evdev-устройств, инъекция touch-событий, узел /dev/input/eventN,
 * виртуальное устройство seat1 и маршрутизация через dinput (keymap/IME).
 * В конце ждёт реальную клавишу 'a' через событие клавиатуры event0. */

#include "libdelta.h"
#include "dinput.h"

static int ev_fails;

static void ev_say(const char *s)
{
    delta_vga_print(s);
    delta_serial_print(s);
}

static void ev_uint(unsigned v)
{
    char buf[12];
    unsigned n = 0, i;

    if (v == 0) {
        ev_say("0");
        return;
    }
    while (v && n + 1 < sizeof(buf)) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n / 2; i++) {
        char t = buf[i];
        buf[i] = buf[n - 1 - i];
        buf[n - 1 - i] = t;
    }
    buf[n] = '\0';
    ev_say(buf);
}

static int ev_check(int ok, const char *what)
{
    if (!ok) {
        ev_fails++;
        ev_say("FAIL: ");
        ev_say(what);
        ev_say("\n");
    }
    return ok;
}

static unsigned g_sink_events;
static unsigned g_sink_seat1;
static unsigned g_sink_text;
static unsigned g_sink_touch;
static unsigned g_sink_layout;
static uint32_t g_sink_last_text;
static int32_t g_sink_touch_x;

static void ev_sink(void *ctx, const dinput_routed_event_t *ev)
{
    (void)ctx;
    if (!ev)
        return;
    g_sink_events++;
    if (ev->seat == 1u)
        g_sink_seat1++;
    if (ev->kind == DINPUT_ROUTE_TEXT) {
        g_sink_text++;
        g_sink_last_text = ev->codepoint;
    }
    if (ev->kind == DINPUT_ROUTE_TOUCH) {
        g_sink_touch++;
        if (ev->code == INPUT_ABS_X)
            g_sink_touch_x = ev->x;
    }
    if (ev->kind == DINPUT_ROUTE_LAYOUT)
        g_sink_layout++;
}

int delta_main(unsigned drive)
{
    int n, i, touch_idx = -1, kb_idx = -1;
    char touch_path[INPUT_DEV_PATH_MAX];
    struct sys_input_event ev[16];
    dinput_router_t router;
    (void)drive;

    touch_path[0] = '\0';
    ev_say("EVDEV READY\n");
    n = delta_input_dev_count();
    ev_say("EVDEV COUNT:");
    ev_uint((unsigned)(n < 0 ? 0 : n));
    ev_say("\n");
    ev_check(n >= 3, "at least 3 input devices");
    {
        object_info_t info;
        ev_check(delta_stat_into("/dev/input", &info) == 1 &&
                 info.type == OBJ_TYPE_DIRECTORY,
                 "/dev/input is a VFS directory");
    }
    for (i = 0; i < n; i++) {
        struct sys_input_dev_info di;
        object_info_t info;
        if (!delta_input_dev_info((unsigned)i, &di))
            continue;
        ev_check(delta_stat_into(di.path, &info) == 1 &&
                 info.type == OBJ_TYPE_DEVICE,
                 "device node visible in VFS");
        ev_say("EVDEV DEV ");
        ev_uint((unsigned)i);
        ev_say(" type=");
        ev_uint(di.type);
        ev_say(" seat=");
        ev_uint(di.seat);
        ev_say(" caps=");
        ev_uint(di.capabilities);
        ev_say(" path=");
        ev_say(di.path);
        ev_say("\n");
        if (di.type == INPUT_DEV_TOUCH && touch_idx < 0) {
            touch_idx = i;
            for (unsigned k = 0; k < INPUT_DEV_PATH_MAX; k++)
                touch_path[k] = di.path[k];
        }
        if (di.type == INPUT_DEV_KEYBOARD && di.seat == 0u && kb_idx < 0)
            kb_idx = i;
    }
    ev_say("EVDEV VFS: ok\n");
    ev_check(touch_idx >= 0, "virtual touch device present");
    ev_check(kb_idx >= 0, "keyboard device present");

    if (touch_idx >= 0) {
        int got;
        ev_check(delta_input_inject((unsigned)touch_idx, INPUT_EV_ABS,
                                     INPUT_ABS_X, 320) == 0, "inject ABS_X");
        ev_check(delta_input_inject((unsigned)touch_idx, INPUT_EV_SYN,
                                     INPUT_SYN_REPORT, 0) == 0, "inject SYN");
        ev_check(delta_input_inject((unsigned)touch_idx, INPUT_EV_ABS,
                                     INPUT_ABS_Y, 240) == 0, "inject ABS_Y");
        ev_check(delta_input_inject((unsigned)touch_idx, INPUT_EV_SYN,
                                     INPUT_SYN_REPORT, 0) == 0, "inject SYN2");
        ev_check(delta_input_inject((unsigned)touch_idx, INPUT_EV_KEY,
                                     INPUT_BTN_TOUCH, 1) == 0,
                 "inject BTN_TOUCH");
        ev_check(delta_input_inject((unsigned)touch_idx, INPUT_EV_SYN,
                                     INPUT_SYN_REPORT, 0) == 0, "inject SYN3");
        got = delta_input_read((unsigned)touch_idx, ev, 16);
        ev_check(got == 6, "six touch events read");
        if (got == 6) {
            ev_check(ev[0].type == INPUT_EV_ABS &&
                     ev[0].code == INPUT_ABS_X && ev[0].value == 320,
                     "ABS_X=320");
            ev_check(ev[2].type == INPUT_EV_ABS &&
                     ev[2].code == INPUT_ABS_Y && ev[2].value == 240,
                     "ABS_Y=240");
            ev_check(ev[4].type == INPUT_EV_KEY &&
                     ev[4].code == INPUT_BTN_TOUCH && ev[4].value == 1,
                     "BTN_TOUCH=1");
        }
        ev_say("EVDEV TOUCH: ok\n");

        if (touch_path[0]) {
            int fd = delta_device_open(touch_path, 0);
            ev_check(fd >= 0, "open /dev/input touch node");
            if (fd >= 0) {
                struct sys_input_event dev_ev[4];
                int bytes;
                (void)delta_input_inject((unsigned)touch_idx, INPUT_EV_ABS,
                                         INPUT_ABS_X, 100);
                (void)delta_input_inject((unsigned)touch_idx, INPUT_EV_SYN,
                                         INPUT_SYN_REPORT, 0);
                bytes = delta_device_read(fd, dev_ev, sizeof(dev_ev));
                ev_check(bytes == 2 * (int)sizeof(struct sys_input_event),
                         "two events from /dev/input node");
                ev_check(dev_ev[0].type == INPUT_EV_ABS &&
                         dev_ev[0].code == INPUT_ABS_X &&
                         dev_ev[0].value == 100, "ABS_X=100 via devfs");
                (void)delta_device_close(fd);
            }
            ev_say("EVDEV DEVFS: ok\n");
        }
    }

    {
        int v = delta_input_dev_create("Seat1 Keyboard",
                                       INPUT_DEV_KEYBOARD, 1u);
        struct sys_input_dev_info di;
        ev_check(v >= 3, "virtual seat1 device created");
        if (v >= 0) {
            int got;
            ev_check(delta_input_dev_info((unsigned)v, &di) &&
                     di.seat == 1u && di.type == INPUT_DEV_KEYBOARD &&
                     di.path[0] != '\0', "seat1 device info");
            dinput_router_init(&router, ev_sink, 0);
            ev_check(dinput_router_add_seat(&router, 1u) == 0,
                     "router add seat1");
            ev_check(dinput_router_assign(&router, (unsigned)v, 1u) == 0,
                     "assign dev to seat1");
            ev_check(dinput_router_set_focus(&router, 1u, 7) == 0,
                     "focus seat1");
            (void)delta_input_inject((unsigned)v, INPUT_EV_KEY,
                                     INPUT_KEY_A, 1);
            (void)delta_input_inject((unsigned)v, INPUT_EV_SYN,
                                     INPUT_SYN_REPORT, 0);
            (void)delta_input_inject((unsigned)v, INPUT_EV_KEY,
                                     INPUT_KEY_A, 0);
            (void)delta_input_inject((unsigned)v, INPUT_EV_SYN,
                                     INPUT_SYN_REPORT, 0);
            got = delta_input_read((unsigned)v, ev, 16);
            for (i = 0; i < got; i++)
                (void)dinput_router_event(&router, (unsigned)v, &ev[i]);
            ev_check(g_sink_seat1 > 0 && g_sink_text > 0, "sink saw seat1 key+text");
            ev_check(g_sink_last_text == 'a', "keymap produced 'a'");
            /* touch через seat1: ABS_X маршрутизируется в TOUCH */
            (void)delta_input_inject((unsigned)v, INPUT_EV_ABS,
                                     INPUT_ABS_X, 77);
            got = delta_input_read((unsigned)v, ev, 16);
            for (i = 0; i < got; i++)
                (void)dinput_router_event(&router, (unsigned)v, &ev[i]);
            ev_check(g_sink_touch > 0 && g_sink_touch_x == 77,
                     "touch routed with x=77");
            ev_check(delta_input_dev_destroy((unsigned)v) == 0,
                     "virtual device destroyed");
        }
    }

    ev_say("EVDEV KEY READY\n");
    if (kb_idx >= 0) {
        int got = 0;
        for (unsigned tries = 0; tries < 8000u && got <= 0; tries++) {
            got = delta_input_read((unsigned)kb_idx, ev, 16);
            if (got <= 0)
                delta_sleep(1);
        }
        ev_check(got > 0, "keyboard event received");
        if (got > 0) {
            ev_say("EVDEV KEY:");
            ev_uint((unsigned)ev[0].type);
            ev_say(":");
            ev_uint((unsigned)ev[0].code);
            ev_say(":");
            ev_uint((unsigned)ev[0].value);
            ev_say("\n");
            ev_check(ev[0].type == INPUT_EV_KEY &&
                     ev[0].code == INPUT_KEY_A && ev[0].value == 1,
                     "keyboard 'a' press");
        }
    }

    if (ev_fails == 0)
        ev_say("EVDEV TEST: PASS\n");
    else
        ev_say("EVDEV TEST: FAIL\n");
    return ev_fails ? 1 : 0;
}
