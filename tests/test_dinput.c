/* Host test for programs/common/dinput.c (TODO 4.3.2): key mapping en/ru,
 * modifiers/caps/layout toggle, simple IME, UTF-8 and event routing across
 * multiple seats. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dinput.h"

static int checks, failures;

#define CHECK(cond, what) do { \
    ++checks; \
    if (!(cond)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (what)); \
    } \
} while (0)

typedef struct rec {
    uint32_t seat, kind, code, cp;
    int32_t value, x, y, client;
} rec_t;

static rec_t g_rec[128];
static unsigned g_rec_n;

static void sink(void *ctx, const dinput_routed_event_t *ev)
{
    (void)ctx;
    if (g_rec_n < sizeof(g_rec) / sizeof(g_rec[0])) {
        rec_t *r = &g_rec[g_rec_n++];
        r->seat = ev->seat;
        r->kind = ev->kind;
        r->code = ev->code;
        r->cp = ev->codepoint;
        r->value = ev->value;
        r->x = ev->x;
        r->y = ev->y;
        r->client = ev->client;
    }
}

static int has_kind(uint32_t kind, uint32_t seat, int32_t client)
{
    unsigned i;
    for (i = 0; i < g_rec_n; i++) {
        if (g_rec[i].kind == kind && g_rec[i].seat == seat &&
            g_rec[i].client == client)
            return 1;
    }
    return 0;
}

static int last_kind(uint32_t kind, rec_t *out)
{
    int found = 0;
    unsigned i;
    for (i = 0; i < g_rec_n; i++) {
        if (g_rec[i].kind == kind) {
            if (out)
                *out = g_rec[i];
            found = 1;
        }
    }
    return found;
}

static void test_keymap(void)
{
    dinput_keymap_t km;
    uint32_t ctrl = 0;

    dinput_keymap_init(&km);
    CHECK(km.layout == DINPUT_LAYOUT_EN, "default layout EN");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_A, 1, &ctrl) == 'a', "EN a");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_A, 0, &ctrl) == 0, "release");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 1, &ctrl) == 0,
          "shift press");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_A, 1, &ctrl) == 'A', "EN A");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 0, &ctrl) == 0,
          "shift release");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_CAPSLOCK, 1, &ctrl) == 0,
          "caps press");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_CAPSLOCK, 0, &ctrl) == 0,
          "caps release");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_A, 1, &ctrl) == 'A',
          "caps makes uppercase");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_CAPSLOCK, 1, &ctrl) == 0,
          "caps toggle off");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_A, 2, &ctrl) == 'a',
          "repeat produces lowercase again");

    /* Ctrl+Shift toggles layout to RU. */
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTCTRL, 1, &ctrl) == 0,
          "ctrl press");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 1, &ctrl) == 0,
          "ctrl+shift press");
    CHECK(km.layout == DINPUT_LAYOUT_RU, "layout toggled to RU");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 0, &ctrl) == 0,
          "shift release RU");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTCTRL, 0, &ctrl) == 0,
          "ctrl release RU");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_F, 1, &ctrl) == 0x430u,
          "RU F -> a (U+0430)");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_F, 0, &ctrl) == 0, "RU release");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_Q, 1, &ctrl) == 0x439u,
          "RU Q -> y (U+0439)");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 1, &ctrl) == 0,
          "shift RU press");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_F, 1, &ctrl) == 0x410u,
          "RU Shift+F -> A (U+0410)");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 0, &ctrl) == 0,
          "shift RU release");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_SEMICOLON, 1, &ctrl) == 0x436u,
          "RU ; -> zh (U+0436)");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_SLASH, 1, &ctrl) == '.',
          "RU / -> period");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_1, 1, &ctrl) == '1',
          "RU digit 1");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_SPACE, 1, &ctrl) == ' ',
          "space in RU");

    /* Ctrl+Shift toggles back to EN. */
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTCTRL, 1, &ctrl) == 0, "ctrl2");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 1, &ctrl) == 0, "sh2");
    CHECK(km.layout == DINPUT_LAYOUT_EN, "layout toggled back to EN");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 0, &ctrl) == 0, "sh2 up");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTCTRL, 0, &ctrl) == 0, "ctrl2 up");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_A, 1, &ctrl) == 'a', "EN after toggle");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_A, 0, &ctrl) == 0, "EN release");

    /* Ctrl combos report ctrl_out so router suppresses text. */
    ctrl = 0;
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTCTRL, 1, &ctrl) == 0, "ctrl3");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_C, 1, &ctrl) == 'c' && ctrl == 1,
          "Ctrl+C reports ctrl_out");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTCTRL, 0, &ctrl) == 0, "ctrl3 up");

    /* Digits/symbols. */
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_1, 1, &ctrl) == '1', "1");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_1, 0, &ctrl) == 0, "1 up");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 1, &ctrl) == 0, "s");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_1, 1, &ctrl) == '!', "Shift+1");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_LEFTSHIFT, 0, &ctrl) == 0, "s up");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_MINUS, 1, &ctrl) == '-', "-");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_MINUS, 0, &ctrl) == 0, "- up");
    CHECK(dinput_keymap_feed(&km, INPUT_KEY_SPACE, 1, &ctrl) == ' ', "space");
}

static void test_ime(void)
{
    dinput_ime_t ime;
    uint32_t out[2];

    dinput_ime_init(&ime, 1);
    CHECK(dinput_ime_feed(&ime, 'a', out) == 1 && out[0] == 'a', "plain char");
    CHECK(dinput_ime_feed(&ime, '\'', out) == 0 && ime.pending == 1,
          "acute dead key pending");
    CHECK(dinput_ime_feed(&ime, 'e', out) == 1 && out[0] == 0xE9u,
          "acute + e = e-acute");
    CHECK(!ime.pending, "pending cleared");
    CHECK(dinput_ime_feed(&ime, '~', out) == 0, "tilde pending");
    CHECK(dinput_ime_feed(&ime, 'n', out) == 1 && out[0] == 0xF1u,
          "tilde + n = n-tilde");
    CHECK(dinput_ime_feed(&ime, '"', out) == 0, "diaeresis pending");
    CHECK(dinput_ime_feed(&ime, 'u', out) == 1 && out[0] == 0xFCu,
          "diaeresis + u = u-umlaut");
    CHECK(dinput_ime_feed(&ime, '^', out) == 0, "circumflex pending");
    CHECK(dinput_ime_feed(&ime, 'A', out) == 1 && out[0] == 0xC2u,
          "circumflex + A");
    CHECK(dinput_ime_feed(&ime, '`', out) == 0, "grave pending");
    CHECK(dinput_ime_feed(&ime, 'a', out) == 1 && out[0] == 0xE0u,
          "grave + a = a-grave");
    CHECK(dinput_ime_feed(&ime, '\'', out) == 0, "acute pending 2");
    CHECK(dinput_ime_feed(&ime, 'x', out) == 2 &&
          out[0] == '\'' && out[1] == 'x', "unmatched dead key flushes both");
    dinput_ime_init(&ime, 0);
    CHECK(dinput_ime_feed(&ime, '\'', out) == 1 && out[0] == '\'',
          "disabled IME passes dead key through");
}

static void test_utf8(void)
{
    char u[4];

    CHECK(dinput_utf8_encode('a', u) == 1 && u[0] == 'a', "utf8 ascii");
    CHECK(dinput_utf8_encode(0xE9u, u) == 2 &&
          (unsigned char)u[0] == 0xC3u &&
          (unsigned char)u[1] == 0xA9u, "utf8 e-acute");
    CHECK(dinput_utf8_encode(0x439u, u) == 2 &&
          (unsigned char)u[0] == 0xD0u &&
          (unsigned char)u[1] == 0xB9u, "utf8 cyrillic");
    CHECK(dinput_utf8_encode(0x20ACu, u) == 3 &&
          (unsigned char)u[0] == 0xE2u &&
          (unsigned char)u[1] == 0x82u &&
          (unsigned char)u[2] == 0xACu, "utf8 euro");
    CHECK(dinput_utf8_encode(0x1F600u, u) == 4 &&
          (unsigned char)u[0] == 0xF0u &&
          (unsigned char)u[1] == 0x9Fu &&
          (unsigned char)u[2] == 0x98u &&
          (unsigned char)u[3] == 0x80u, "utf8 emoji");
    CHECK(dinput_utf8_encode(0, u) == 0, "utf8 zero");
}

static void test_router(void)
{
    dinput_router_t r;
    struct sys_input_event ev;
    rec_t last;
    unsigned i, seat0_n = 0, seat1_n = 0;

    dinput_router_init(&r, sink, 0);
    CHECK(r.seat_count == 1, "seat0 auto-created");
    CHECK(dinput_router_seat(&r, 0u) != 0, "seat0 lookup");
    CHECK(dinput_router_add_seat(&r, 1u) == 0 && r.seat_count == 2,
          "add seat1");
    CHECK(dinput_router_add_seat(&r, 1u) == 0 && r.seat_count == 2,
          "duplicate seat1 ignored");
    CHECK(dinput_router_add_seat(&r, 2u) == 0, "add seat2");
    CHECK(dinput_router_add_seat(&r, 3u) == 0, "add seat3");
    CHECK(dinput_router_add_seat(&r, 4u) < 0, "seat limit enforced");
    CHECK(dinput_router_assign(&r, 2u, 1u) == 0, "assign dev2 to seat1");
    CHECK(dinput_router_assign(&r, 1u, 0u) == 0, "assign dev1 to seat0");
    CHECK(dinput_router_assign(&r, 1u, 9u) < 0, "assign unknown seat fails");
    CHECK(dinput_router_set_focus(&r, 0u, 11) == 0, "focus seat0");
    CHECK(dinput_router_set_focus(&r, 1u, 22) == 0, "focus seat1");
    CHECK(dinput_router_set_focus(&r, 9u, 1) < 0, "focus unknown seat fails");

    g_rec_n = 0;
    ev.time_ms = 1;
    ev.type = INPUT_EV_KEY;
    ev.code = INPUT_KEY_A;
    ev.value = 1;
    CHECK(dinput_router_event(&r, 2u, &ev) == 1, "route dev2 key");
    CHECK(has_kind(DINPUT_ROUTE_KEY, 1u, 22), "raw key on seat1 client 22");
    CHECK(has_kind(DINPUT_ROUTE_TEXT, 1u, 22), "text on seat1 client 22");
    CHECK(last_kind(DINPUT_ROUTE_TEXT, &last) && last.cp == 'a',
          "seat1 text is 'a'");

    /* Layout toggle on seat1 only. */
    ev.code = INPUT_KEY_LEFTCTRL;
    ev.value = 1;
    (void)dinput_router_event(&r, 2u, &ev);
    ev.code = INPUT_KEY_LEFTSHIFT;
    ev.value = 1;
    (void)dinput_router_event(&r, 2u, &ev);
    CHECK(last_kind(DINPUT_ROUTE_LAYOUT, &last) && last.value == 1,
          "layout event RU on seat1");
    ev.code = INPUT_KEY_LEFTSHIFT;
    ev.value = 0;
    (void)dinput_router_event(&r, 2u, &ev);
    ev.code = INPUT_KEY_LEFTCTRL;
    ev.value = 0;
    (void)dinput_router_event(&r, 2u, &ev);
    ev.code = INPUT_KEY_F;
    ev.value = 1;
    (void)dinput_router_event(&r, 2u, &ev);
    CHECK(last_kind(DINPUT_ROUTE_TEXT, &last) && last.cp == 0x430u,
          "RU text routed on seat1");
    /* seat0 still EN. */
    ev.code = INPUT_KEY_A;
    ev.value = 1;
    (void)dinput_router_event(&r, 1u, &ev);
    CHECK(last_kind(DINPUT_ROUTE_TEXT, &last) && last.cp == 'a',
          "seat0 layout independent");
    ev.code = INPUT_KEY_A;
    ev.value = 0;
    (void)dinput_router_event(&r, 1u, &ev);

    /* Touch on seat1. */
    ev.type = INPUT_EV_ABS;
    ev.code = INPUT_ABS_X;
    ev.value = 123;
    (void)dinput_router_event(&r, 2u, &ev);
    ev.code = INPUT_ABS_Y;
    ev.value = 45;
    (void)dinput_router_event(&r, 2u, &ev);
    ev.type = INPUT_EV_KEY;
    ev.code = INPUT_BTN_TOUCH;
    ev.value = 1;
    (void)dinput_router_event(&r, 2u, &ev);
    CHECK(last_kind(DINPUT_ROUTE_TOUCH, &last) &&
          last.x == 123 && last.y == 45 && last.code == INPUT_BTN_TOUCH &&
          last.value == 1, "touch routed with coordinates");

    /* Pointer on seat0. */
    ev.type = INPUT_EV_REL;
    ev.code = INPUT_REL_X;
    ev.value = 5;
    (void)dinput_router_event(&r, 1u, &ev);
    ev.code = INPUT_REL_Y;
    ev.value = -3;
    (void)dinput_router_event(&r, 1u, &ev);
    ev.type = INPUT_EV_KEY;
    ev.code = INPUT_BTN_LEFT;
    ev.value = 1;
    (void)dinput_router_event(&r, 1u, &ev);
    CHECK(last_kind(DINPUT_ROUTE_POINTER, &last) &&
          last.code == INPUT_BTN_LEFT && last.value == 1 &&
          last.x == 5 && last.y == -3, "pointer button routed");

    /* SYN is ignored and does not emit. */
    {
        unsigned before = g_rec_n;
        ev.type = INPUT_EV_SYN;
        ev.code = INPUT_SYN_REPORT;
        ev.value = 0;
        CHECK(dinput_router_event(&r, 1u, &ev) == 1 && g_rec_n == before,
              "SYN ignored");
    }
    /* Unassigned device falls back to seat0. */
    ev.type = INPUT_EV_REL;
    ev.code = INPUT_REL_X;
    ev.value = 1;
    (void)dinput_router_event(&r, 7u, &ev);
    CHECK(last_kind(DINPUT_ROUTE_POINTER, &last) && last.seat == 0u &&
          last.client == 11, "unassigned device routes to seat0");

    for (i = 0; i < g_rec_n; i++) {
        if (g_rec[i].seat == 0u)
            seat0_n++;
        else if (g_rec[i].seat == 1u)
            seat1_n++;
    }
    CHECK(seat0_n > 0 && seat1_n > 0, "both seats received events");
    CHECK(seat0_n + seat1_n == g_rec_n, "no events on other seats");
}

int main(void)
{
    test_keymap();
    test_ime();
    test_utf8();
    test_router();
    if (failures) {
        printf("FAIL: dinput host test: %d failures (%d checks)\n", failures,
               checks);
        return 1;
    }
    printf("PASS: dinput keymap/IME/routing/multi-seat (%d checks)\n", checks);
    return 0;
}
