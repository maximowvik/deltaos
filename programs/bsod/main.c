/* bsod — debug-программа вызова синего экрана смерти (BSOD).
 * Запуск: cd /programs/debug && ./bsod.elf [error_code]
 * Код можно задать как 0x1234 или десятичный; по умолчанию 0x00000003. */

#include "libdelta.h"

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static int parse_code(const char *s, uint32_t *out)
{
    uint32_t value = 0;
    uint32_t base = 10;
    unsigned digits = 0;

    while (*s == ' ' || *s == '\t')
        s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    for (;;) {
        unsigned d;
        char c = *s++;
        if (c >= '0' && c <= '9')
            d = (unsigned)(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f')
            d = (unsigned)(c - 'a' + 10);
        else if (base == 16 && c >= 'A' && c <= 'F')
            d = (unsigned)(c - 'A' + 10);
        else if (c == '\0' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
            break;
        else
            return 0;
        if (d >= base)
            return 0;
        if (value > (0xFFFFFFFFu - d) / base)
            return 0;
        value = value * base + d;
        digits++;
        if (digits > 10)
            return 0;
    }
    if (!digits)
        return 0;
    *out = value;
    return 1;
}

int delta_main(unsigned drive)
{
    char args[64];
    uint32_t code = 0x00000003u;
    unsigned len = delta_prog_args(args, sizeof(args));
    (void)drive;

    if (len > 0 && !parse_code(args, &code)) {
        say("usage: testmenu.elf bsod [error_code] (hex 0x... or decimal)\n");
        return 2;
    }
    delta_bsod(code);
    return 0;
}
