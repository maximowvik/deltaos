/* kernel/keyinput.c — событие клавиатуры -> байты для read(0). */

#include <stddef.h>

#include "keyinput.h"
#include "drivers/input/keyboard/ps2.h"

static unsigned put_seq(char out[8], const char *seq, unsigned len)
{
    unsigned i;
    for (i = 0; i < len; i++)
        out[i] = seq[i];
    return len;
}

unsigned keyinput_to_bytes(int key, unsigned mods, char out[8])
{
    if (!out || key <= 0)
        return 0;

    if (key & 0x100) {
        switch (key) {
        case KEY_UP:    return put_seq(out, "\x1b[A", 3);
        case KEY_DOWN:  return put_seq(out, "\x1b[B", 3);
        case KEY_RIGHT: return put_seq(out, "\x1b[C", 3);
        case KEY_LEFT:  return put_seq(out, "\x1b[D", 3);
        case KEY_HOME:  return put_seq(out, "\x1b[H", 3);
        case KEY_END:   return put_seq(out, "\x1b[F", 3);
        case KEY_PGUP:  return put_seq(out, "\x1b[5~", 4);
        case KEY_PGDN:  return put_seq(out, "\x1b[6~", 4);
        case KEY_INS:   return put_seq(out, "\x1b[2~", 4);
        case KEY_DEL:   return put_seq(out, "\x1b[3~", 4);
        default:        return 0;
        }
    }

    if ((mods & 1u) && key < 128) {
        if (key >= 'a' && key <= 'z') {
            out[0] = (char)(key - 'a' + 1);
            return 1;
        }
        if (key >= 'A' && key <= 'Z') {
            out[0] = (char)(key - 'A' + 1);
            return 1;
        }
        switch (key) {
        case '[': out[0] = 27; return 1;
        case '\\': out[0] = 28; return 1;
        case ']': out[0] = 29; return 1;
        case '^': out[0] = 30; return 1;
        case '_': out[0] = 31; return 1;
        case ' ': out[0] = 0; return 1;
        default: break;
        }
    }

    if (key == '\r') out[0] = '\n';
    else if (key == 0x7F) out[0] = '\b';
    else if (key < 256) out[0] = (char)key;
    else return 0;
    return 1;
}
