#ifndef PS2_H
#define PS2_H

/* Poll the PS/2 controller for one scan code. Pushes any produced
 * character into the keyboard buffer and returns it (0 if none). */
char keyboard_poll_one(void);

/* Extended keys (arrows etc.) as codes above the ASCII range, returned
 * by keyboard_poll_key(). Ordinary keys come back as their ASCII char;
 * 0 means "no complete key yet" (no data, a break code, a modifier, or
 * the first byte of an extended sequence). Unlike keyboard_poll_one(),
 * keyboard_poll_key() does not push into the character buffer: the
 * caller consumes the returned key code itself (used by TUI programs). */
#define KEY_UP    0x101
#define KEY_DOWN  0x102
#define KEY_LEFT  0x103
#define KEY_RIGHT 0x104
#define KEY_HOME  0x105
#define KEY_END   0x106
#define KEY_PGUP  0x107
#define KEY_PGDN  0x108
#define KEY_INS   0x109
#define KEY_DEL   0x10A
int keyboard_poll_key(void);

/* Modifiers captured when keyboard_poll_key() last returned a real key
 * (bit 0 Ctrl, bit 1 Shift, bit 2 Caps). Use this right after polling a
 * key in TUI programs: the live state may have changed by then. */
unsigned keyboard_key_mods(void);

#endif /* PS2_H */