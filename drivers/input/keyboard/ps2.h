#ifndef PS2_H
#define PS2_H

/* Poll the PS/2 controller for one scan code. Pushes any produced
 * character into the keyboard buffer and returns it (0 if none). */
char keyboard_poll_one(void);

/* Extended keys (arrows etc.) as codes above the ASCII range, returned
 * by ps2_poll_key() and the unified keyboard_poll_key(). Ordinary keys
 * come back as their ASCII char; 0 means "no complete key yet" (no data,
 * a break code, a modifier, or the first byte of an extended sequence).
 * Unlike keyboard_poll_one(), ps2_poll_key() does not push into the
 * character buffer: the caller consumes the returned key code itself. */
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
#define KEY_F1    0x10B
#define KEY_F2    0x10C
#define KEY_F3    0x10D
#define KEY_F4    0x10E
#define KEY_F5    0x10F
#define KEY_F6    0x110
#define KEY_F7    0x111
#define KEY_F8    0x112
#define KEY_F9    0x113
#define KEY_F10   0x114
#define KEY_F11   0x115
#define KEY_F12   0x116
int ps2_poll_key(void);

/* Modifiers captured when ps2_poll_key() last returned a real key
 * (bit 0 Ctrl, bit 1 Shift, bit 2 Caps). Use this right after polling a
 * key in TUI programs: the live state may have changed by then. */
unsigned ps2_key_mods(void);

#endif /* PS2_H */