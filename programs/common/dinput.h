#ifndef DELTA_DINPUT_H
#define DELTA_DINPUT_H

#include <stdint.h>

#include "kernel/syscall.h"

/* programs/common/dinput.h — пользовательская обработка ввода DeltaOS
 * (TODO 4.3.2): key mapping (раскладки en/ru, модификаторы, переключение
 * Ctrl+Shift), простой IME (dead-key compose), маршрутизация событий
 * evdev по seat-ам и multi-seat. Чистый C без libc — собирается и на
 * хосте (tests/test_dinput.c), и в user ELF композитора. */

#define DINPUT_LAYOUT_EN   0u
#define DINPUT_LAYOUT_RU   1u
#define DINPUT_LAYOUT_MAX  2u

#define DINPUT_MAX_SEATS   4u
#define DINPUT_MAX_DEVICES 16u

#define DINPUT_KM_SHIFT    1u
#define DINPUT_KM_CTRL     2u
#define DINPUT_KM_ALT      4u
#define DINPUT_KM_CAPS     8u
#define DINPUT_KM_RU       0x10u

typedef struct dinput_keymap {
    uint8_t layout;
    uint8_t mods;
    uint8_t toggle_armed;
    uint8_t reserved;
} dinput_keymap_t;

typedef struct dinput_ime {
    uint8_t enabled;
    uint8_t pending;
    uint8_t reserved[2];
    uint32_t dead;
} dinput_ime_t;

typedef enum dinput_route_kind {
    DINPUT_ROUTE_KEY = 0,     /* raw evdev key event */
    DINPUT_ROUTE_TEXT = 1,    /* translated Unicode codepoint (after IME) */
    DINPUT_ROUTE_POINTER = 2, /* relative motion / buttons / wheel */
    DINPUT_ROUTE_TOUCH = 3,   /* absolute touch coordinates / BTN_TOUCH */
    DINPUT_ROUTE_LAYOUT = 4   /* keyboard layout changed (value = layout) */
} dinput_route_kind_t;

typedef struct dinput_routed_event {
    uint32_t seat;
    uint32_t kind;
    uint32_t code;
    int32_t value;
    uint32_t codepoint;
    int32_t x;
    int32_t y;
    int32_t client; /* focused client of the seat, -1 if none */
} dinput_routed_event_t;

typedef void (*dinput_sink_fn)(void *ctx, const dinput_routed_event_t *ev);

typedef struct dinput_seat {
    uint8_t used;
    uint8_t touch_down;
    uint8_t reserved[2];
    uint32_t seat_id;
    dinput_keymap_t keymap;
    dinput_ime_t ime;
    int32_t ptr_x;
    int32_t ptr_y;
    uint32_t buttons;
    int32_t touch_x;
    int32_t touch_y;
    int32_t focus_client;
} dinput_seat_t;

typedef struct dinput_router {
    dinput_seat_t seats[DINPUT_MAX_SEATS];
    unsigned seat_count;
    int8_t dev_seat[DINPUT_MAX_DEVICES];
    dinput_sink_fn sink;
    void *sink_ctx;
} dinput_router_t;

/* Key mapping. `value` follows evdev: 1 press, 2 repeat, 0 release.
 * Returns the translated Unicode codepoint (0 for modifiers/releases). */
void dinput_keymap_init(dinput_keymap_t *km);
void dinput_keymap_set_layout(dinput_keymap_t *km, unsigned layout);
uint32_t dinput_keymap_feed(dinput_keymap_t *km, uint32_t code,
                            int32_t value, uint32_t *ctrl_out);

/* Minimal IME: dead-key compose. Returns number of codepoints written to
 * out[2] (0 when a dead key was remembered, 1 for the composed or plain
 * character, 2 when a previous dead key did not combine). */
void dinput_ime_init(dinput_ime_t *ime, int enabled);
unsigned dinput_ime_feed(dinput_ime_t *ime, uint32_t cp,
                         uint32_t out[2]);

unsigned dinput_utf8_encode(uint32_t cp, char out[4]);

/* Routing and multi-seat. The router starts with seat0; devices are
 * assigned to seats explicitly (default seat0). The sink gets every
 * routed event. */
void dinput_router_init(dinput_router_t *r, dinput_sink_fn sink, void *ctx);
int dinput_router_add_seat(dinput_router_t *r, uint32_t seat_id);
int dinput_router_assign(dinput_router_t *r, unsigned dev, uint32_t seat_id);
dinput_seat_t *dinput_router_seat(dinput_router_t *r, uint32_t seat_id);
int dinput_router_set_focus(dinput_router_t *r, uint32_t seat_id, int client);
int dinput_router_event(dinput_router_t *r, unsigned dev,
                        const struct sys_input_event *ev);

#endif /* DELTA_DINPUT_H */
