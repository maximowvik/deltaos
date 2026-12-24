#include <stdint.h>
#include "keyboard.h"
#include "ps2.h"
#include "drivers/input/mouse/mouse.h"

/* PS/2 keyboard polling driver.
 * Project runs without an IDT / IRQs, so keys are read by polling
 * the 8042 controller. This mirrors Kernel-C's keyboard driver API
 * but adapted to the polling model of deltaos. */

/* Minimal port I/O */
static inline uint8_t inb(uint16_t port) {
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

/* Scan code -> ASCII (QWERTY set 1). Handles shifts and caps lock. */
static const char sc_ascii[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0,  'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',   0,
    '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,   '*',   0,
    ' ',  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
};

static const char sc_ascii_shift[128] = {
    0,  27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0,  'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',   0,
    '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,   '*',   0,
    ' ',  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
};

/* Set when the previous byte was the 0xE0 extended-key prefix; the
 * next byte is the extended key's own scan code. */
static int ext_prefix;
static int numlock_held;

/* Modifiers captured when the last real key was decoded. SYS_GET_MODS
 * returns this value rather than the live keyboard state: a TUI polls a
 * key and then asks for modifiers, and by that time Ctrl/Shift may
 * already be released (QMP send-key, fast typists). Latching on the key
 * make code makes Ctrl+X independent of the polling delay. */
static unsigned key_mods;

static unsigned current_mods(void)
{
    return (keyboard_is_ctrl_down() ? 1u : 0u) |
           (keyboard_is_shift_down() ? 2u : 0u) |
           (keyboard_is_caps_lock() ? 4u : 0u);
}

#define KEY_RET(value) do { key_mods = current_mods(); return (value); } while (0)

unsigned ps2_key_mods(void)
{
    return key_mods;
}

/* Shared event queue: one syscall or shell poll drains all pending bytes
 * from the 8042, so keys typed between two polls (or by a fast TUI) are
 * not lost. Each event carries the modifiers captured at its make code. */
#define PS2_KEYQ_SIZE 128
typedef struct {
    int key;
    unsigned mods;
} ps2_key_event_t;
static ps2_key_event_t keyq[PS2_KEYQ_SIZE];
static unsigned keyq_head, keyq_tail, keyq_count;

static void keyq_push(int key, unsigned mods)
{
    if (keyq_count >= PS2_KEYQ_SIZE)
        return; /* bounded: drop the newest when the consumer stalls */
    keyq[keyq_tail].key = key;
    keyq[keyq_tail].mods = mods;
    keyq_tail = (keyq_tail + 1) % PS2_KEYQ_SIZE;
    keyq_count++;
}

static int keyq_pop(int *key, unsigned *mods)
{
    if (keyq_count == 0)
        return 0;
    *key = keyq[keyq_head].key;
    *mods = keyq[keyq_head].mods;
    keyq_head = (keyq_head + 1) % PS2_KEYQ_SIZE;
    keyq_count--;
    return 1;
}

/* Decode one byte from the controller; 0 means no complete key yet. */
static int ps2_poll_byte(void)
{
    uint8_t status = inb(0x64);
    if ((status & 0x01) == 0)
        return 0; /* no data */

    uint8_t sc = inb(0x60);
    if (status & 0x20) {
        /* Auxiliary port byte (PS/2 mouse): route it to the mouse decoder
         * instead of treating it as a keyboard scan code. */
        ps2_mouse_handle_byte(sc);
        return 0;
    }

    /* Second byte of an extended (0xE0-prefixed) key: arrows & friends.
     * Break codes (bit 7) just release the key and are ignored. */
    if (ext_prefix) {
        ext_prefix = 0;
        if (sc & 0x80)
            return 0;
        switch (sc) {
        /* Scan code set 1 (what a translated 8042 / QEMU PS/2 sends) */
        case 0x48: KEY_RET(KEY_UP);
        case 0x50: KEY_RET(KEY_DOWN);
        case 0x4B: KEY_RET(KEY_LEFT);
        case 0x4D: KEY_RET(KEY_RIGHT);
        case 0x47: KEY_RET(KEY_HOME);
        case 0x4F: KEY_RET(KEY_END);
        case 0x49: KEY_RET(KEY_PGUP);
        case 0x51: KEY_RET(KEY_PGDN);
        case 0x52: KEY_RET(KEY_INS);
        case 0x53: KEY_RET(KEY_DEL);
        /* Scan code set 2 (raw mode on some real keyboards/controllers
         * without translation): same keys, different codes. */
        case 0x75: KEY_RET(KEY_UP);
        case 0x72: KEY_RET(KEY_DOWN);
        case 0x6B: KEY_RET(KEY_LEFT);
        case 0x74: KEY_RET(KEY_RIGHT);
        case 0x6C: KEY_RET(KEY_HOME);
        case 0x69: KEY_RET(KEY_END);
        case 0x7D: KEY_RET(KEY_PGUP);
        case 0x7A: KEY_RET(KEY_PGDN);
        case 0x70: KEY_RET(KEY_INS);
        case 0x71: KEY_RET(KEY_DEL);
        default:   return 0;
        }
    }
    if (sc == 0xE0) { /* extended-key prefix, key code follows */
        ext_prefix = 1;
        return 0;
    }

    /* Break codes (bit 7 set) only release modifiers */
    if (sc & 0x80) {
        uint8_t mk = sc & 0x7F;
        if (mk == 0x2A || mk == 0x36) /* left/right shift released */
            keyboard_set_modifiers(0, keyboard_is_ctrl_down(), keyboard_is_caps_lock());
        else if (mk == 0x1D)          /* ctrl released */
            keyboard_set_modifiers(keyboard_is_shift_down(), 0, keyboard_is_caps_lock());
        else if (mk == 0x45)          /* num lock released */
            numlock_held = 0;
        return 0;
    }

    /* Modifier make codes */
    if (sc == 0x2A || sc == 0x36) {   /* left/right shift pressed */
        keyboard_set_modifiers(1, keyboard_is_ctrl_down(), keyboard_is_caps_lock());
        return 0;
    }
    if (sc == 0x1D) {                 /* ctrl pressed */
        keyboard_set_modifiers(keyboard_is_shift_down(), 1, keyboard_is_caps_lock());
        return 0;
    }
    if (sc == 0x3A) {                 /* caps lock toggled */
        keyboard_set_modifiers(keyboard_is_shift_down(), keyboard_is_ctrl_down(),
                               !keyboard_is_caps_lock());
        return 0;
    }
    if (sc == 0x45) {                 /* num lock toggled (ignore auto-repeat) */
        if (!numlock_held) {
            numlock_held = 1;
            keyboard_toggle_num_lock();
        }
        return 0;
    }

    /* Numeric keypad: digits when NumLock is on, navigation when off.
     * Extended E0-prefixed arrows are handled above and work either way. */
    switch (sc) {
    case 0x47: KEY_RET(keyboard_is_num_lock() ? '7' : KEY_HOME);
    case 0x48: KEY_RET(keyboard_is_num_lock() ? '8' : KEY_UP);
    case 0x49: KEY_RET(keyboard_is_num_lock() ? '9' : KEY_PGUP);
    case 0x4A: KEY_RET('-');
    case 0x4B: KEY_RET(keyboard_is_num_lock() ? '4' : KEY_LEFT);
    case 0x4C: KEY_RET('5');
    case 0x4D: KEY_RET(keyboard_is_num_lock() ? '6' : KEY_RIGHT);
    case 0x4E: KEY_RET('+');
    case 0x4F: KEY_RET(keyboard_is_num_lock() ? '1' : KEY_END);
    case 0x50: KEY_RET(keyboard_is_num_lock() ? '2' : KEY_DOWN);
    case 0x51: KEY_RET(keyboard_is_num_lock() ? '3' : KEY_PGDN);
    case 0x52: KEY_RET(keyboard_is_num_lock() ? '0' : KEY_INS);
    case 0x53: KEY_RET(keyboard_is_num_lock() ? '.' : KEY_DEL);
    }

    switch (sc) {
    case 0x3B: KEY_RET(KEY_F1);
    case 0x3C: KEY_RET(KEY_F2);
    case 0x3D: KEY_RET(KEY_F3);
    case 0x3E: KEY_RET(KEY_F4);
    case 0x3F: KEY_RET(KEY_F5);
    case 0x40: KEY_RET(KEY_F6);
    case 0x41: KEY_RET(KEY_F7);
    case 0x42: KEY_RET(KEY_F8);
    case 0x43: KEY_RET(KEY_F9);
    case 0x44: KEY_RET(KEY_F10);
    case 0x57: KEY_RET(KEY_F11);
    case 0x58: KEY_RET(KEY_F12);
    }

    char c;
    if (keyboard_is_shift_down())
        c = (sc < 128) ? sc_ascii_shift[sc] : 0;
    else
        c = (sc < 128) ? sc_ascii[sc] : 0;

    /* Caps lock: only affects letters */
    if (keyboard_is_caps_lock() && c >= 'a' && c <= 'z')
        c -= 32;
    else if (keyboard_is_caps_lock() && c >= 'A' && c <= 'Z')
        c += 32;

    KEY_RET((unsigned char)c);
}

/* Read one key event non-blockingly: ASCII char, KEY_* code, or 0. */
int ps2_poll_key(void)
{
    int key;
    unsigned mods;
    int pumped = 0;

    if (keyq_pop(&key, &mods)) {
        key_mods = mods;
        return key;
    }
    while (pumped < PS2_KEYQ_SIZE && (inb(0x64) & 0x01)) {
        int k = ps2_poll_byte();
        pumped++;
        if (k)
            keyq_push(k, key_mods);
    }
    if (keyq_pop(&key, &mods)) {
        key_mods = mods;
        return key;
    }
    return 0;
}

/* Historical entry point used by the shell: same translation, but any
 * produced character is also pushed into the keyboard buffer; extended
 * keys are consumed silently (the shell has no use for them). */
char keyboard_poll_one(void)
{
    int k = ps2_poll_key();
    if (k > 0 && k < 256) {
        keyboard_push_char((char)k);
        return (char)k;
    }
    return 0;
}
