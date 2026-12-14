/* inputtest — проверка ввода из программ через syscall (SYS_READ fd=0 и
 * SYS_WAIT_KEY). Печатает READY, читает 6 байт stdin (включая стрелку
 * как ANSI ESC-последовательность и Ctrl+C как 0x03), затем ждёт одну
 * клавишу блокирующим SYS_WAIT_KEY и печатает её код. */

#include "libdelta.h"

static void say(const char *s)
{
    serial_print(s);
}

static void say_hex32(unsigned v)
{
    static const char hx[] = "0123456789ABCDEF";
    char out[9];
    int i;

    for (i = 0; i < 8; i++)
        out[i] = hx[(v >> (28 - i * 4)) & 0xF];
    out[8] = '\0';
    say(out);
}

int delta_main(unsigned drive)
{
    char buf[6];
    int i;

    (void)drive;
    say("INPUT READY\n");
    for (i = 0; i < 6; i++) {
        int n = fs_read(0, &buf[i], 1);
        if (n != 1) {
            say("READ ERROR\n");
            return 1;
        }
    }
    say("BYTES:");
    for (i = 0; i < 6; i++) {
        if (i)
            say(" ");
        say_hex32((unsigned char)buf[i]);
    }
    say("\nWAIT READY\n");
    say("WAIT:");
    say_hex32((unsigned)keyboard_wait_key());
    say("\n");
    return 0;
}
