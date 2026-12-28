/* kernel/input.c — evdev-подобная подсистема ввода DeltaOS (TODO 4.3.1). */

#include "input.h"

#include <stddef.h>

#include "drivers/input/keyboard/keyboard.h"
#include "drivers/input/keyboard/ps2.h"
#include "drivers/input/mouse/mouse.h"
#include "sched.h"
#include "timer.h"

typedef struct input_device {
    uint8_t used;
    uint8_t type;      /* INPUT_DEV_* */
    uint8_t source;    /* 0 = virtual, 1 = keyboard, 2 = pointer */
    uint8_t reserved;
    uint32_t seat;
    uint32_t caps;
    char name[INPUT_DEV_NAME_MAX];
    char path[INPUT_DEV_PATH_MAX];
    struct sys_input_event ring[INPUT_QUEUE_SIZE];
    uint32_t head, tail, count;
    int32_t last_x, last_y;
    uint32_t last_buttons;
    uint32_t last_packets;
    uint8_t have_last;
    uint8_t mods_state;
    uint8_t reserved2[2];
    uint32_t dropped;
} input_device_t;

static input_device_t g_input_devs[INPUT_MAX_DEVICES];
static unsigned g_input_ready;
static uint32_t g_input_count;

static void in_zero(void *dst, unsigned len)
{
    uint8_t *p = (uint8_t *)dst;

    while (len--)
        *p++ = 0;
}

static void in_copy(char *dst, unsigned cap, const char *src)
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

static void in_path(char *dst, unsigned cap, unsigned index)
{
    static const char prefix[] = "/dev/input/event";
    unsigned n = 0, i = 0;
    char digits[10];
    unsigned dn = 0;

    while (prefix[n] && n + 1 < cap) {
        dst[n] = prefix[n];
        n++;
    }
    if (index == 0) {
        digits[dn++] = '0';
    } else {
        uint32_t v = index;
        while (v && dn < sizeof(digits)) {
            digits[dn++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (dn > 0 && n + 1 < cap)
        dst[n++] = digits[--dn];
    dst[n] = '\0';
    (void)i;
}

static void in_push(input_device_t *d, uint32_t type, uint32_t code,
                    int32_t value)
{
    struct sys_input_event *e;

    if (!d || !d->used)
        return;
    if (d->count >= INPUT_QUEUE_SIZE) {
        d->dropped++;
        return;
    }
    e = &d->ring[d->tail];
    e->time_ms = timer_get_ticks();
    e->type = type;
    e->code = code;
    e->value = value;
    d->tail = (d->tail + 1u) % INPUT_QUEUE_SIZE;
    d->count++;
    sched_wake_input();
}

static void in_register_static(unsigned index, const char *name,
                               uint32_t type, uint32_t seat, uint32_t caps,
                               uint8_t source, uint8_t virtual_dev)
{
    input_device_t *d;

    if (index >= INPUT_MAX_DEVICES)
        return;
    d = &g_input_devs[index];
    in_zero(d, sizeof(*d));
    d->used = 1;
    d->type = (uint8_t)type;
    d->source = source;
    d->seat = seat;
    d->caps = caps;
    in_copy(d->name, sizeof(d->name), name);
    in_path(d->path, sizeof(d->path), index);
    (void)virtual_dev;
}

void input_init(void)
{
    in_zero(g_input_devs, sizeof(g_input_devs));
    g_input_ready = 1;
    in_register_static(0, "AT Keyboard", INPUT_DEV_KEYBOARD, 0u,
                       INPUT_CAP_KEY, 1u, 0u);
    in_register_static(1, "PS/2 Mouse", INPUT_DEV_POINTER, 0u,
                       INPUT_CAP_KEY | INPUT_CAP_REL, 2u, 0u);
    in_register_static(2, "Virtual Touch", INPUT_DEV_TOUCH, 0u,
                       INPUT_CAP_KEY | INPUT_CAP_ABS, 0u, 1u);
    g_input_count = 3u;
}

void input_usb_mouse_event(int dx, int dy, unsigned buttons, int wheel)
{
    mouse_inject_usb(dx, dy, buttons, wheel);
}

void input_usb_mouse_abs_event(int x, int y, unsigned buttons, int wheel)
{
    mouse_inject_usb_abs(x, y, buttons, wheel);
}

uint32_t input_keycode_from_delta(int key)
{
    if (key <= 0)
        return 0;
    if (key >= 'a' && key <= 'z')
        key = key - 'a' + 'A';
    if (key >= 'A' && key <= 'Z') {
        static const uint8_t letter_codes[26] = {
            30u, 48u, 46u, 32u, 18u, 33u, 34u, 35u, 23u, 36u, 37u, 38u, 50u,
            49u, 24u, 25u, 16u, 19u, 31u, 20u, 22u, 47u, 17u, 45u, 21u, 44u
        };
        return letter_codes[key - 'A'];
    }
    if (key >= '1' && key <= '9')
        return INPUT_KEY_1 + (uint32_t)(key - '1');
    if (key == '0')
        return INPUT_KEY_0;
    switch (key) {
    case ' ':  return INPUT_KEY_SPACE;
    case '\n':
    case '\r': return INPUT_KEY_ENTER;
    case '\b':
    case 0x7F: return INPUT_KEY_BACKSPACE;
    case '\t': return INPUT_KEY_TAB;
    case 27:   return INPUT_KEY_ESC;
    case '-':  return INPUT_KEY_MINUS;
    case '_':  return INPUT_KEY_MINUS;
    case '=':  return INPUT_KEY_EQUAL;
    case '+':  return INPUT_KEY_EQUAL;
    case '[':  return INPUT_KEY_LEFTBRACE;
    case '{':  return INPUT_KEY_LEFTBRACE;
    case ']':  return INPUT_KEY_RIGHTBRACE;
    case '}':  return INPUT_KEY_RIGHTBRACE;
    case ';':  return INPUT_KEY_SEMICOLON;
    case ':':  return INPUT_KEY_SEMICOLON;
    case '\'': return INPUT_KEY_APOSTROPHE;
    case '"':  return INPUT_KEY_APOSTROPHE;
    case '`':  return INPUT_KEY_GRAVE;
    case '~':  return INPUT_KEY_GRAVE;
    case '\\': return INPUT_KEY_BACKSLASH;
    case '|':  return INPUT_KEY_BACKSLASH;
    case ',':  return INPUT_KEY_COMMA;
    case '<':  return INPUT_KEY_COMMA;
    case '.':  return INPUT_KEY_DOT;
    case '>':  return INPUT_KEY_DOT;
    case '/':  return INPUT_KEY_SLASH;
    case '?':  return INPUT_KEY_SLASH;
    case '!':  return INPUT_KEY_1;
    case '@':  return INPUT_KEY_1 + 1u;
    case '#':  return INPUT_KEY_1 + 2u;
    case '$':  return INPUT_KEY_1 + 3u;
    case '%':  return INPUT_KEY_1 + 4u;
    case '^':  return INPUT_KEY_1 + 5u;
    case '&':  return INPUT_KEY_1 + 6u;
    case '*':  return INPUT_KEY_1 + 7u;
    case '(':  return INPUT_KEY_1 + 8u;
    case ')':  return INPUT_KEY_0;
    case KEY_UP:    return INPUT_KEY_UP;
    case KEY_DOWN:  return INPUT_KEY_DOWN;
    case KEY_LEFT:  return INPUT_KEY_LEFT;
    case KEY_RIGHT: return INPUT_KEY_RIGHT;
    case KEY_HOME:  return INPUT_KEY_HOME;
    case KEY_END:   return INPUT_KEY_END;
    case KEY_PGUP:  return INPUT_KEY_PGUP;
    case KEY_PGDN:  return INPUT_KEY_PGDN;
    case KEY_INS:   return INPUT_KEY_INSERT;
    case KEY_DEL:   return INPUT_KEY_DELETE;
    case KEY_F1:    return INPUT_KEY_F1;
    case KEY_F2:    return INPUT_KEY_F1 + 1u;
    case KEY_F3:    return INPUT_KEY_F1 + 2u;
    case KEY_F4:    return INPUT_KEY_F1 + 3u;
    case KEY_F5:    return INPUT_KEY_F1 + 4u;
    case KEY_F6:    return INPUT_KEY_F1 + 5u;
    case KEY_F7:    return INPUT_KEY_F1 + 6u;
    case KEY_F8:    return INPUT_KEY_F1 + 7u;
    case KEY_F9:    return INPUT_KEY_F1 + 8u;
    case KEY_F10:   return INPUT_KEY_F10;
    case KEY_F11:   return INPUT_KEY_F11;
    case KEY_F12:   return INPUT_KEY_F12;
    default:
        return 0;
    }
}

static void in_sync_mods(input_device_t *d, unsigned mods)
{
    unsigned old = d->mods_state;
    unsigned diff = old ^ mods;

    if (diff & MOD_SHIFT) {
        int down = (mods & MOD_SHIFT) != 0;
        in_push(d, INPUT_EV_KEY, INPUT_KEY_LEFTSHIFT, down ? 1 : 0);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
    }
    if (diff & MOD_CTRL) {
        int down = (mods & MOD_CTRL) != 0;
        in_push(d, INPUT_EV_KEY, INPUT_KEY_LEFTCTRL, down ? 1 : 0);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
    }
    if (diff & MOD_CAPS) {
        /* MOD_CAPS — состояние блокировки, поэтому press+release на каждое
         * изменение (настоящее нажатие CapsLock переключает состояние). */
        in_push(d, INPUT_EV_KEY, INPUT_KEY_CAPSLOCK, 1);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        in_push(d, INPUT_EV_KEY, INPUT_KEY_CAPSLOCK, 0);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
    }
    d->mods_state = (uint8_t)(mods & 7u);
}

static void in_poll_keyboard(input_device_t *d)
{
    int key;
    unsigned guard = 0;

    while (guard++ < 128u && (key = keyboard_poll_key()) != 0) {
        uint32_t code;

        in_sync_mods(d, keyboard_key_mods());
        code = input_keycode_from_delta(key);
        if (code == 0)
            continue;
        in_push(d, INPUT_EV_KEY, code, 1);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        in_push(d, INPUT_EV_KEY, code, 0);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
    }
}

static void in_poll_pointer(input_device_t *d)
{
    int mx = 0, my = 0;
    unsigned buttons = 0;
    uint32_t packets;
    int dx = 0, dy = 0, wheel;
    int ax = 0, ay = 0, has_abs;
    uint32_t changed;

    (void)mouse_poll();
    mouse_get_state(&mx, &my, &buttons);
    packets = mouse_packet_count();
    (void)mouse_take_delta(&dx, &dy);
    has_abs = mouse_take_abs(&ax, &ay);
    if (!d->have_last) {
        d->last_x = mx;
        d->last_y = my;
        d->last_buttons = buttons;
        d->last_packets = packets;
        d->have_last = 1;
        dx = 0;
        dy = 0;
    }
    if (has_abs) {
        in_push(d, INPUT_EV_ABS, 0u, ax);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        in_push(d, INPUT_EV_ABS, 1u, ay);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        d->last_x = ax;
        d->last_y = ay;
    } else if (dx != 0 || dy != 0) {
        if (dx != 0) {
            in_push(d, INPUT_EV_REL, INPUT_REL_X, dx);
            in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        }
        if (dy != 0) {
            in_push(d, INPUT_EV_REL, INPUT_REL_Y, dy);
            in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        }
        d->last_x = mx;
        d->last_y = my;
    }
    changed = d->last_buttons ^ buttons;
    if (changed != 0u) {
        if (changed & MOUSE_BTN_LEFT) {
            in_push(d, INPUT_EV_KEY, INPUT_BTN_LEFT,
                    (buttons & MOUSE_BTN_LEFT) ? 1 : 0);
            in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        }
        if (changed & MOUSE_BTN_RIGHT) {
            in_push(d, INPUT_EV_KEY, INPUT_BTN_RIGHT,
                    (buttons & MOUSE_BTN_RIGHT) ? 1 : 0);
            in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        }
        if (changed & MOUSE_BTN_MIDDLE) {
            in_push(d, INPUT_EV_KEY, INPUT_BTN_MIDDLE,
                    (buttons & MOUSE_BTN_MIDDLE) ? 1 : 0);
            in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
        }
        d->last_buttons = buttons;
    }
    wheel = mouse_take_wheel();
    if (wheel != 0) {
        in_push(d, INPUT_EV_REL, INPUT_REL_WHEEL, wheel);
        in_push(d, INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
    }
    d->last_packets = packets;
}

static int in_valid(unsigned index)
{
    return index < INPUT_MAX_DEVICES && g_input_devs[index].used;
}

int input_device_count(void)
{
    return (int)g_input_count;
}

int input_device_info(unsigned index, struct sys_input_dev_info *out)
{
    input_device_t *d;

    if (!out || !in_valid(index))
        return 0;
    d = &g_input_devs[index];
    in_zero(out, sizeof(*out));
    out->index = index;
    out->type = d->type;
    out->seat = d->seat;
    out->capabilities = d->caps;
    out->event_count = d->count;
    out->dropped_events = d->dropped;
    in_copy(out->name, sizeof(out->name), d->name);
    in_copy(out->path, sizeof(out->path), d->path);
    return 1;
}

int input_poll_devices(void)
{
    unsigned i;
    int any = 0;

    if (!g_input_ready)
        return 0;
    for (i = 0; i < INPUT_MAX_DEVICES && i < g_input_count; i++) {
        input_device_t *d = &g_input_devs[i];
        if (!d->used)
            continue;
        if (d->source == 1u)
            in_poll_keyboard(d);
        else if (d->source == 2u)
            in_poll_pointer(d);
        if (d->count > 0u)
            any = 1;
    }
    return any;
}

int input_has_pending(void)
{
    return input_poll_devices();
}

int input_read(unsigned index, struct sys_input_event *buf, unsigned max_events)
{
    input_device_t *d;
    unsigned n = 0;

    if (!g_input_ready || !buf || max_events == 0 || !in_valid(index))
        return -1;
    d = &g_input_devs[index];
    if (d->source == 1u)
        in_poll_keyboard(d);
    else if (d->source == 2u)
        in_poll_pointer(d);
    while (n < max_events && d->count > 0) {
        buf[n++] = d->ring[d->head];
        d->head = (d->head + 1u) % INPUT_QUEUE_SIZE;
        d->count--;
    }
    return (int)n;
}

int input_inject(unsigned index, uint32_t type, uint32_t code, int32_t value)
{
    input_device_t *d;

    if (!in_valid(index))
        return -1;
    d = &g_input_devs[index];
    if (d->source != 0u)
        return -1; /* hardware devices are read-only */
    if (d->count >= INPUT_QUEUE_SIZE) {
        d->dropped++;
        return -1;
    }
    in_push(d, type, code, value);
    return 0;
}

int input_device_create(const char *name, uint32_t type, uint32_t seat)
{
    unsigned i;
    input_device_t *d;
    uint32_t caps;

    if (type != INPUT_DEV_KEYBOARD && type != INPUT_DEV_POINTER &&
        type != INPUT_DEV_TOUCH)
        return -1;
    for (i = 3u; i < INPUT_MAX_DEVICES; i++) {
        if (!g_input_devs[i].used)
            break;
    }
    if (i >= INPUT_MAX_DEVICES)
        return -1;
    caps = INPUT_CAP_KEY;
    if (type == INPUT_DEV_POINTER)
        caps |= INPUT_CAP_REL;
    if (type == INPUT_DEV_TOUCH)
        caps |= INPUT_CAP_ABS;
    d = &g_input_devs[i];
    in_zero(d, sizeof(*d));
    d->used = 1;
    d->type = (uint8_t)type;
    d->source = 0;
    d->seat = seat;
    d->caps = caps;
    in_copy(d->name, sizeof(d->name), name && name[0] ? name :
            (type == INPUT_DEV_KEYBOARD ? "Virtual Keyboard" :
             type == INPUT_DEV_POINTER ? "Virtual Pointer" :
                                         "Virtual Touch"));
    in_path(d->path, sizeof(d->path), i);
    if (i + 1u > g_input_count)
        g_input_count = i + 1u;
    return (int)i;
}

int input_device_destroy(unsigned index)
{
    input_device_t *d;

    if (index < 3u || !in_valid(index))
        return -1;
    d = &g_input_devs[index];
    if (d->source != 0u)
        return -1;
    in_zero(d, sizeof(*d));
    while (g_input_count > 3u && !g_input_devs[g_input_count - 1u].used)
        g_input_count--;
    return 0;
}
