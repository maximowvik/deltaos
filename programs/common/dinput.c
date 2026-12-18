/* programs/common/dinput.c — key mapping, простой IME, routing и
 * multi-seat для подсистемы ввода DeltaOS (TODO 4.3.2). */

#include "dinput.h"

#include <stddef.h>

static void di_zero(void *dst, unsigned len)
{
    uint8_t *p = (uint8_t *)dst;

    while (len--)
        *p++ = 0;
}

static int di_is_letter_en(uint32_t code, uint32_t *lower)
{
    if (code >= 16u && code <= 25u) {
        *lower = (uint32_t)('q' + (code - 16u));
        return 1;
    }
    if (code >= 30u && code <= 38u) {
        *lower = (uint32_t)('a' + (code - 30u));
        return 1;
    }
    if (code >= 44u && code <= 50u) {
        static const char zrow[] = "zxcvbnm";
        *lower = (uint32_t)(unsigned char)zrow[code - 44u];
        return 1;
    }
    return 0;
}

static uint32_t di_letter_ru(uint32_t code)
{
    static const uint32_t row_q[10] = {
        0x439u, 0x446u, 0x443u, 0x43Au, 0x435u,
        0x43Du, 0x433u, 0x448u, 0x449u, 0x437u
    };
    static const uint32_t row_a[9] = {
        0x444u, 0x44Bu, 0x432u, 0x430u, 0x43Fu,
        0x440u, 0x43Eu, 0x43Bu, 0x434u
    };
    static const uint32_t row_z[7] = {
        0x44Fu, 0x447u, 0x441u, 0x43Cu, 0x438u, 0x442u, 0x44Cu
    };

    if (code >= 16u && code <= 25u)
        return row_q[code - 16u];
    if (code >= 30u && code <= 38u)
        return row_a[code - 30u];
    if (code >= 44u && code <= 50u)
        return row_z[code - 44u];
    return 0;
}

static uint32_t di_ru_special(uint32_t code, int shifted)
{
    switch (code) {
    case 26u: return shifted ? 0x425u : 0x445u; /* Х/х */
    case 27u: return shifted ? 0x42Au : 0x44Au; /* Ъ/ъ */
    case 39u: return shifted ? 0x416u : 0x436u; /* Ж/ж */
    case 40u: return shifted ? 0x42Du : 0x44Du; /* Э/э */
    case 41u: return shifted ? 0x401u : 0x451u; /* Ё/ё */
    case 51u: return shifted ? 0x411u : 0x431u; /* Б/б */
    case 52u: return shifted ? 0x42Eu : 0x44Eu; /* Ю/ю */
    case 53u: return shifted ? ',' : '.';        /* / -> ,/. */
    default:  return 0;
    }
}

static uint32_t di_punct_en(uint32_t code, int shifted)
{
    switch (code) {
    case 12u: return shifted ? '_' : '-';
    case 13u: return shifted ? '+' : '=';
    case 26u: return shifted ? '{' : '[';
    case 27u: return shifted ? '}' : ']';
    case 39u: return shifted ? ':' : ';';
    case 40u: return shifted ? '"' : '\'';
    case 41u: return shifted ? '~' : '`';
    case 43u: return shifted ? '|' : '\\';
    case 51u: return shifted ? '<' : ',';
    case 52u: return shifted ? '>' : '.';
    case 53u: return shifted ? '?' : '/';
    default:  return 0;
    }
}

static uint32_t di_digit(uint32_t code, int shifted)
{
    static const char plain[] = "1234567890";
    static const char shifted_map[] = "!@#$%^&*()";

    if (code < 2u || code > 11u)
        return 0;
    if (shifted)
        return (uint32_t)(unsigned char)shifted_map[code - 2u];
    return (uint32_t)(unsigned char)plain[code - 2u];
}

void dinput_keymap_init(dinput_keymap_t *km)
{
    if (!km)
        return;
    di_zero(km, sizeof(*km));
    km->layout = DINPUT_LAYOUT_EN;
}

void dinput_keymap_set_layout(dinput_keymap_t *km, unsigned layout)
{
    if (!km)
        return;
    km->layout = (uint8_t)(layout % DINPUT_LAYOUT_MAX);
}

static int di_is_modifier(uint32_t code)
{
    return code == INPUT_KEY_LEFTSHIFT || code == INPUT_KEY_RIGHTSHIFT ||
           code == INPUT_KEY_LEFTCTRL || code == INPUT_KEY_RIGHTCTRL ||
           code == INPUT_KEY_LEFTALT || code == INPUT_KEY_RIGHTALT ||
           code == INPUT_KEY_CAPSLOCK;
}

uint32_t dinput_keymap_feed(dinput_keymap_t *km, uint32_t code,
                            int32_t value, uint32_t *ctrl_out)
{
    uint32_t cp = 0;
    int shifted;
    int ctrl;

    if (ctrl_out)
        *ctrl_out = 0;
    if (!km)
        return 0;
    if (di_is_modifier(code)) {
        if (value == 0) {
            if (code == INPUT_KEY_LEFTSHIFT ||
                code == INPUT_KEY_RIGHTSHIFT)
                km->mods &= (uint8_t)~DINPUT_KM_SHIFT;
            else if (code == INPUT_KEY_LEFTCTRL ||
                     code == INPUT_KEY_RIGHTCTRL)
                km->mods &= (uint8_t)~DINPUT_KM_CTRL;
            else if (code == INPUT_KEY_LEFTALT ||
                     code == INPUT_KEY_RIGHTALT)
                km->mods &= (uint8_t)~DINPUT_KM_ALT;
        } else {
            if (code == INPUT_KEY_LEFTSHIFT ||
                code == INPUT_KEY_RIGHTSHIFT)
                km->mods |= DINPUT_KM_SHIFT;
            else if (code == INPUT_KEY_LEFTCTRL ||
                     code == INPUT_KEY_RIGHTCTRL)
                km->mods |= DINPUT_KM_CTRL;
            else if (code == INPUT_KEY_LEFTALT ||
                     code == INPUT_KEY_RIGHTALT)
                km->mods |= DINPUT_KM_ALT;
            else if (code == INPUT_KEY_CAPSLOCK && value == 1)
                km->mods ^= DINPUT_KM_CAPS;
        }
        ctrl = (km->mods & DINPUT_KM_CTRL) != 0;
        if ((km->mods & DINPUT_KM_CTRL) &&
            (km->mods & DINPUT_KM_SHIFT)) {
            if (!km->toggle_armed && value != 0) {
                km->layout = (uint8_t)((km->layout + 1u) % DINPUT_LAYOUT_MAX);
                km->toggle_armed = 1;
            }
        } else {
            km->toggle_armed = 0;
        }
        (void)ctrl;
        return 0;
    }

    if (value != 1 && value != 2)
        return 0;

    shifted = ((km->mods & DINPUT_KM_SHIFT) != 0) ^
              ((km->mods & DINPUT_KM_CAPS) != 0);
    if (km->mods & DINPUT_KM_CTRL) {
        if (ctrl_out)
            *ctrl_out = 1;
    }

    if (code == INPUT_KEY_SPACE)
        return ' ';

    if (km->layout == DINPUT_LAYOUT_RU) {
        if (code >= 16u && code <= 25u) {
            uint32_t lower = di_letter_ru(code);
            cp = shifted ? lower - 0x20u : lower;
            return cp;
        }
        if (code >= 30u && code <= 38u) {
            uint32_t lower = di_letter_ru(code);
            cp = shifted ? lower - 0x20u : lower;
            return cp;
        }
        if (code >= 44u && code <= 50u) {
            uint32_t lower = di_letter_ru(code);
            cp = shifted ? lower - 0x20u : lower;
            return cp;
        }
        cp = di_ru_special(code, shifted);
        if (cp)
            return cp;
        if (code >= 2u && code <= 11u)
            return di_digit(code, shifted);
        cp = di_punct_en(code, shifted);
        if (cp)
            return cp;
        return 0;
    }

    {
        uint32_t lower = 0;
        if (di_is_letter_en(code, &lower)) {
            cp = shifted ? lower - 0x20u : lower;
            return cp;
        }
    }
    if (code >= 2u && code <= 11u)
        return di_digit(code, shifted);
    return di_punct_en(code, shifted);
}

/* --- IME: dead-key compose --------------------------------------------- */

typedef struct di_compose {
    uint32_t dead;
    uint32_t base;
    uint32_t out;
} di_compose_t;

static const di_compose_t g_compose[] = {
    { '\'', 'a', 0xE1u }, { '\'', 'e', 0xE9u }, { '\'', 'i', 0xEDu },
    { '\'', 'o', 0xF3u }, { '\'', 'u', 0xFAu }, { '\'', 'y', 0xFDu },
    { '\'', 'A', 0xC1u }, { '\'', 'E', 0xC9u }, { '\'', 'I', 0xCDu },
    { '\'', 'O', 0xD3u }, { '\'', 'U', 0xDAu }, { '\'', 'Y', 0xDDu },
    { '`',  'a', 0xE0u }, { '`',  'e', 0xE8u }, { '`',  'i', 0xECu },
    { '`',  'o', 0xF2u }, { '`',  'u', 0xF9u },
    { '`',  'A', 0xC0u }, { '`',  'E', 0xC8u }, { '`',  'I', 0xCCu },
    { '`',  'O', 0xD2u }, { '`',  'U', 0xD9u },
    { '^',  'a', 0xE2u }, { '^',  'e', 0xEAu }, { '^',  'i', 0xEEu },
    { '^',  'o', 0xF4u }, { '^',  'u', 0xFBu },
    { '^',  'A', 0xC2u }, { '^',  'E', 0xCAu }, { '^',  'I', 0xCEu },
    { '^',  'O', 0xD4u }, { '^',  'U', 0xDBu },
    { '"',  'a', 0xE4u }, { '"',  'e', 0xEBu }, { '"',  'i', 0xEFu },
    { '"',  'o', 0xF6u }, { '"',  'u', 0xFCu }, { '"',  'y', 0xFFu },
    { '"',  'A', 0xC4u }, { '"',  'E', 0xCBu }, { '"',  'I', 0xCFu },
    { '"',  'O', 0xD6u }, { '"',  'U', 0xDCu },
    { '~',  'a', 0xE3u }, { '~',  'n', 0xF1u }, { '~',  'o', 0xF5u },
    { '~',  'A', 0xC3u }, { '~',  'N', 0xD1u }, { '~',  'O', 0xD5u }
};

static int di_is_dead_key(uint32_t cp)
{
    return cp == '\'' || cp == '`' || cp == '^' || cp == '"' || cp == '~';
}

void dinput_ime_init(dinput_ime_t *ime, int enabled)
{
    if (!ime)
        return;
    di_zero(ime, sizeof(*ime));
    ime->enabled = enabled ? 1 : 0;
}

unsigned dinput_ime_feed(dinput_ime_t *ime, uint32_t cp, uint32_t out[2])
{
    unsigned i;

    if (!out || cp == 0)
        return 0;
    if (!ime || !ime->enabled) {
        out[0] = cp;
        return 1;
    }
    if (ime->pending) {
        for (i = 0; i < sizeof(g_compose) / sizeof(g_compose[0]); i++) {
            if (g_compose[i].dead == ime->dead &&
                g_compose[i].base == cp) {
                ime->pending = 0;
                ime->dead = 0;
                out[0] = g_compose[i].out;
                return 1;
            }
        }
        out[0] = ime->dead;
        out[1] = cp;
        ime->pending = 0;
        ime->dead = 0;
        return 2;
    }
    if (di_is_dead_key(cp)) {
        ime->pending = 1;
        ime->dead = cp;
        return 0;
    }
    out[0] = cp;
    return 1;
}

unsigned dinput_utf8_encode(uint32_t cp, char out[4])
{
    if (!out || cp == 0)
        return 0;
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4;
    }
    return 0;
}

/* --- Routing / multi-seat ---------------------------------------------- */

static dinput_seat_t *di_seat_by_id(dinput_router_t *r, uint32_t seat_id)
{
    unsigned i;

    for (i = 0; i < r->seat_count; i++) {
        if (r->seats[i].used && r->seats[i].seat_id == seat_id)
            return &r->seats[i];
    }
    return 0;
}

static void di_emit(dinput_router_t *r, const dinput_seat_t *seat,
                    const dinput_routed_event_t *base)
{
    dinput_routed_event_t ev = *base;

    if (!r->sink)
        return;
    ev.seat = seat->seat_id;
    ev.client = seat->focus_client;
    r->sink(r->sink_ctx, &ev);
}

int dinput_router_add_seat(dinput_router_t *r, uint32_t seat_id)
{
    dinput_seat_t *s;

    if (!r)
        return -1;
    if (di_seat_by_id(r, seat_id))
        return 0;
    if (r->seat_count >= DINPUT_MAX_SEATS)
        return -1;
    s = &r->seats[r->seat_count];
    di_zero(s, sizeof(*s));
    s->used = 1;
    s->seat_id = seat_id;
    s->focus_client = -1;
    dinput_keymap_init(&s->keymap);
    dinput_ime_init(&s->ime, 1);
    r->seat_count++;
    return 0;
}

void dinput_router_init(dinput_router_t *r, dinput_sink_fn sink, void *ctx)
{
    unsigned i;

    if (!r)
        return;
    di_zero(r, sizeof(*r));
    for (i = 0; i < DINPUT_MAX_DEVICES; i++)
        r->dev_seat[i] = -1;
    r->sink = sink;
    r->sink_ctx = ctx;
    (void)dinput_router_add_seat(r, 0u);
}

dinput_seat_t *dinput_router_seat(dinput_router_t *r, uint32_t seat_id)
{
    if (!r)
        return 0;
    return di_seat_by_id(r, seat_id);
}

int dinput_router_assign(dinput_router_t *r, unsigned dev, uint32_t seat_id)
{
    dinput_seat_t *s;

    if (!r || dev >= DINPUT_MAX_DEVICES)
        return -1;
    s = di_seat_by_id(r, seat_id);
    if (!s)
        return -1;
    r->dev_seat[dev] = (int8_t)(s - r->seats);
    return 0;
}

int dinput_router_set_focus(dinput_router_t *r, uint32_t seat_id, int client)
{
    dinput_seat_t *s = di_seat_by_id(r, seat_id);

    if (!s)
        return -1;
    s->focus_client = client;
    return 0;
}

int dinput_router_event(dinput_router_t *r, unsigned dev,
                        const struct sys_input_event *ev)
{
    dinput_seat_t *seat;
    dinput_routed_event_t re;

    if (!r || !ev)
        return -1;
    if (dev < DINPUT_MAX_DEVICES && r->dev_seat[dev] >= 0 &&
        (unsigned)r->dev_seat[dev] < r->seat_count)
        seat = &r->seats[(unsigned)r->dev_seat[dev]];
    else
        seat = r->seat_count ? &r->seats[0] : 0;
    if (!seat || !seat->used)
        return -1;
    if (ev->type == INPUT_EV_SYN)
        return 1;

    di_zero(&re, sizeof(re));
    re.seat = seat->seat_id;
    re.client = seat->focus_client;

    if (ev->type == INPUT_EV_KEY) {
        if (ev->code >= INPUT_BTN_LEFT) {
            re.code = ev->code;
            re.value = ev->value;
            if (ev->code == INPUT_BTN_TOUCH) {
                seat->touch_down = ev->value ? 1 : 0;
                re.kind = DINPUT_ROUTE_TOUCH;
                re.x = seat->touch_x;
                re.y = seat->touch_y;
            } else {
                if (ev->value)
                    seat->buttons |= (uint32_t)ev->code;
                else
                    seat->buttons &= ~(uint32_t)ev->code;
                re.kind = DINPUT_ROUTE_POINTER;
                re.x = seat->ptr_x;
                re.y = seat->ptr_y;
            }
            di_emit(r, seat, &re);
            return 1;
        }
        {
            uint32_t ctrl = 0;
            uint32_t cp;
            uint8_t old_layout = seat->keymap.layout;
            dinput_routed_event_t raw = re;

            raw.kind = DINPUT_ROUTE_KEY;
            raw.code = ev->code;
            raw.value = ev->value;
            di_emit(r, seat, &raw);

            cp = dinput_keymap_feed(&seat->keymap, ev->code, ev->value,
                                    &ctrl);
            if (seat->keymap.layout != old_layout) {
                dinput_routed_event_t lay = re;

                lay.kind = DINPUT_ROUTE_LAYOUT;
                lay.value = (int32_t)seat->keymap.layout;
                di_emit(r, seat, &lay);
            }
            if (cp != 0 && !ctrl) {
                uint32_t out[2];
                unsigned n = dinput_ime_feed(&seat->ime, cp, out);
                unsigned k;

                for (k = 0; k < n; k++) {
                    dinput_routed_event_t te = re;

                    te.kind = DINPUT_ROUTE_TEXT;
                    te.codepoint = out[k];
                    di_emit(r, seat, &te);
                }
            }
        }
        return 1;
    }

    if (ev->type == INPUT_EV_REL) {
        if (ev->code == INPUT_REL_X)
            seat->ptr_x += ev->value;
        else if (ev->code == INPUT_REL_Y)
            seat->ptr_y += ev->value;
        re.kind = DINPUT_ROUTE_POINTER;
        re.code = ev->code;
        re.value = ev->value;
        re.x = seat->ptr_x;
        re.y = seat->ptr_y;
        di_emit(r, seat, &re);
        return 1;
    }

    if (ev->type == INPUT_EV_ABS) {
        if (ev->code == INPUT_ABS_X)
            seat->touch_x = ev->value;
        else if (ev->code == INPUT_ABS_Y)
            seat->touch_y = ev->value;
        re.kind = DINPUT_ROUTE_TOUCH;
        re.code = ev->code;
        re.value = ev->value;
        re.x = seat->touch_x;
        re.y = seat->touch_y;
        di_emit(r, seat, &re);
        return 1;
    }

    return 0;
}
