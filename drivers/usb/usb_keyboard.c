/* HID boot-protocol keyboard decoder.
 *
 * A boot keyboard sends a fixed 8-byte report: byte 0 is the modifier
 * bitmap, byte 1 is reserved and bytes 2..7 hold up to six HID usage
 * codes. We diff consecutive reports to obtain press/release edges and
 * translate usages into the same ASCII/KEY_* codes as the PS/2 driver.
 */

#include "usb_keyboard.h"
#include "drivers/input/keyboard/ps2.h"
#include "drivers/input/keyboard/keyboard.h"
#include "kernel/timer.h"

#define USB_KBD_QUEUE_SIZE 64
#define USB_KBD_REPEAT_DELAY_MS 500u
#define USB_KBD_REPEAT_RATE_MS  100u

#define HID_MOD_LCTRL  0x01
#define HID_MOD_LSHIFT 0x02
#define HID_MOD_RCTRL  0x10
#define HID_MOD_RSHIFT 0x20

struct usb_key_event {
    int key;
    unsigned mods;
};

static struct usb_key_event keyq[USB_KBD_QUEUE_SIZE];
static unsigned keyq_head, keyq_tail, keyq_count;
static unsigned char old_keys[6];
static int caps_lock;
static int attached;
static unsigned report_count;
static unsigned keystroke_count;
static unsigned current_mods;
static unsigned repeat_usage;
static int repeat_active;
static uint32_t repeat_next_tick;

/* US QWERTY mapping for HID usage IDs 0x04..0x65. */
static const char hid_ascii[0x66] = {
    [0x04] = 'a', [0x05] = 'b', [0x06] = 'c', [0x07] = 'd',
    [0x08] = 'e', [0x09] = 'f', [0x0A] = 'g', [0x0B] = 'h',
    [0x0C] = 'i', [0x0D] = 'j', [0x0E] = 'k', [0x0F] = 'l',
    [0x10] = 'm', [0x11] = 'n', [0x12] = 'o', [0x13] = 'p',
    [0x14] = 'q', [0x15] = 'r', [0x16] = 's', [0x17] = 't',
    [0x18] = 'u', [0x19] = 'v', [0x1A] = 'w', [0x1B] = 'x',
    [0x1C] = 'y', [0x1D] = 'z',
    [0x1E] = '1', [0x1F] = '2', [0x20] = '3', [0x21] = '4',
    [0x22] = '5', [0x23] = '6', [0x24] = '7', [0x25] = '8',
    [0x26] = '9', [0x27] = '0',
    [0x28] = '\r', [0x29] = 27, [0x2A] = '\b', [0x2B] = '\t',
    [0x2C] = ' ', [0x2D] = '-', [0x2E] = '=', [0x2F] = '[',
    [0x30] = ']', [0x31] = '\\', [0x33] = ';', [0x34] = '\'',
    [0x35] = '`', [0x36] = ',', [0x37] = '.', [0x38] = '/',
};

static const char hid_ascii_shift[0x66] = {
    [0x1E] = '!', [0x1F] = '@', [0x20] = '#', [0x21] = '$',
    [0x22] = '%', [0x23] = '^', [0x24] = '&', [0x25] = '*',
    [0x26] = '(', [0x27] = ')', [0x2D] = '_', [0x2E] = '+',
    [0x2F] = '{', [0x30] = '}', [0x31] = '|', [0x33] = ':',
    [0x34] = '"', [0x35] = '~', [0x36] = '<', [0x37] = '>',
    [0x38] = '?',
};

static void keyq_push(int key, unsigned mods)
{
    if (keyq_count >= USB_KBD_QUEUE_SIZE || key <= 0)
        return;
    keyq[keyq_tail].key = key;
    keyq[keyq_tail].mods = mods;
    keyq_tail = (keyq_tail + 1) % USB_KBD_QUEUE_SIZE;
    keyq_count++;
    keystroke_count++;
}

static int keyq_pop(int *key, unsigned *mods)
{
    if (keyq_count == 0)
        return 0;
    *key = keyq[keyq_head].key;
    *mods = keyq[keyq_head].mods;
    keyq_head = (keyq_head + 1) % USB_KBD_QUEUE_SIZE;
    keyq_count--;
    return 1;
}

void usb_keyboard_reset(void)
{
    keyq_head = keyq_tail = keyq_count = 0;
    for (unsigned i = 0; i < 6; i++)
        old_keys[i] = 0;
    caps_lock = 0;
    attached = 0;
    report_count = 0;
    keystroke_count = 0;
    current_mods = 0;
    repeat_usage = 0;
    repeat_active = 0;
    repeat_next_tick = 0;
}

void usb_keyboard_attach(void)
{
    for (unsigned i = 0; i < 6; i++)
        old_keys[i] = 0;
    caps_lock = 0;
    attached = 1;
    report_count = 0;
    keystroke_count = 0;
    current_mods = 0;
    repeat_usage = 0;
    repeat_active = 0;
    repeat_next_tick = 0;
}

int usb_keyboard_ready(void)
{
    return attached;
}

static int hid_usage_to_key(unsigned usage, unsigned mods)
{
    int shift = (mods & (HID_MOD_LSHIFT | HID_MOD_RSHIFT)) != 0;
    char c;

    switch (usage) {
    case 0x39: /* Caps Lock is a state change, not a character. */
        caps_lock = !caps_lock;
        return 0;
    case 0x53: /* Num Lock toggles between keypad digits and navigation. */
        keyboard_toggle_num_lock();
        return 0;
    case 0x49: return KEY_INS;
    case 0x4A: return KEY_HOME;
    case 0x4B: return KEY_PGUP;
    case 0x4C: return KEY_DEL;
    case 0x4D: return KEY_END;
    case 0x4E: return KEY_PGDN;
    case 0x4F: return KEY_RIGHT;
    case 0x50: return KEY_LEFT;
    case 0x51: return KEY_DOWN;
    case 0x52: return KEY_UP;
    case 0x3A: return KEY_F1;
    case 0x3B: return KEY_F2;
    case 0x3C: return KEY_F3;
    case 0x3D: return KEY_F4;
    case 0x3E: return KEY_F5;
    case 0x3F: return KEY_F6;
    case 0x40: return KEY_F7;
    case 0x41: return KEY_F8;
    case 0x42: return KEY_F9;
    case 0x43: return KEY_F10;
    case 0x44: return KEY_F11;
    case 0x45: return KEY_F12;
    /* Numeric keypad operators and Enter work regardless of NumLock. */
    case 0x54: return '/';
    case 0x55: return '*';
    case 0x56: return '-';
    case 0x57: return '+';
    case 0x58: return '\r';
    /* Keypad digits / navigation, selected by NumLock state. */
    case 0x59: return keyboard_is_num_lock() ? '1' : KEY_END;
    case 0x5A: return keyboard_is_num_lock() ? '2' : KEY_DOWN;
    case 0x5B: return keyboard_is_num_lock() ? '3' : KEY_PGDN;
    case 0x5C: return keyboard_is_num_lock() ? '4' : KEY_LEFT;
    case 0x5D: return '5';
    case 0x5E: return keyboard_is_num_lock() ? '6' : KEY_RIGHT;
    case 0x5F: return keyboard_is_num_lock() ? '7' : KEY_HOME;
    case 0x60: return keyboard_is_num_lock() ? '8' : KEY_UP;
    case 0x61: return keyboard_is_num_lock() ? '9' : KEY_PGUP;
    case 0x62: return keyboard_is_num_lock() ? '0' : KEY_INS;
    case 0x63: return keyboard_is_num_lock() ? '.' : KEY_DEL;
    default:
        break;
    }
    if (usage >= 0x66)
        return 0;

    c = hid_ascii[usage];
    if (shift) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (hid_ascii_shift[usage])
            c = hid_ascii_shift[usage];
    }
    if (caps_lock) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    }
    return c ? (unsigned char)c : 0;
}

static int handle_press(unsigned usage, unsigned mods)
{
    /* HID usage 0x01 is ErrorRollOver; 0x00 is "no key". */
    if (usage < 4)
        return 0;
    return hid_usage_to_key(usage, mods);
}

void usb_keyboard_report(const uint8_t report[8])
{
    unsigned mods = 0;
    unsigned char b0;

    if (!attached || !report)
        return;
    report_count++;

    b0 = report[0];
    if (b0 & (HID_MOD_LCTRL | HID_MOD_RCTRL))
        mods |= 1u;
    if (b0 & (HID_MOD_LSHIFT | HID_MOD_RSHIFT))
        mods |= 2u;
    if (caps_lock)
        mods |= 4u;
    current_mods = mods;

    /* A released auto-repeat key must stop repeating even if another key
     * remains held (the report does not say which one is "last"). */
    for (unsigned i = 0; i < 6; i++) {
        unsigned old_usage = old_keys[i];
        int still_down = 0;
        if (old_usage < 4)
            continue;
        for (unsigned j = 0; j < 6; j++)
            if (report[2 + j] == old_usage)
                still_down = 1;
        if (!still_down && old_usage == repeat_usage)
            repeat_active = 0;
    }

    for (unsigned i = 0; i < 6; i++) {
        unsigned usage = report[2 + i];
        int was_down = 0;
        int key;
        if (usage < 4)
            continue;
        for (unsigned j = 0; j < 6; j++)
            if (old_keys[j] == usage)
                was_down = 1;
        if (was_down)
            continue;
        key = handle_press(usage, mods);
        if (key) {
            keyq_push(key, mods);
            if (usage != 0x39) { /* Caps Lock is a toggle, not repeatable. */
                repeat_usage = usage;
                repeat_active = 1;
                repeat_next_tick = timer_get_ticks() + USB_KBD_REPEAT_DELAY_MS;
            }
        }
    }
    for (unsigned i = 0; i < 6; i++)
        old_keys[i] = report[2 + i];
}

void usb_keyboard_poll_repeat(void)
{
    uint32_t now;
    int key;

    if (!attached || !repeat_active)
        return;
    if (repeat_usage == 0x39) {
        repeat_active = 0;
        return;
    }
    now = timer_get_ticks();
    if ((int32_t)(now - repeat_next_tick) < 0)
        return;

    key = hid_usage_to_key(repeat_usage, current_mods);
    if (key)
        keyq_push(key, current_mods);
    repeat_next_tick = now + USB_KBD_REPEAT_RATE_MS;
}

int usb_keyboard_get_key(int *key, unsigned *mods)
{
    int k;
    unsigned m;

    if (!keyq_pop(&k, &m))
        return 0;
    if (key)
        *key = k;
    if (mods)
        *mods = m;
    return 1;
}

unsigned usb_keyboard_report_count(void)
{
    return report_count;
}

unsigned usb_keyboard_keystroke_count(void)
{
    return keystroke_count;
}
