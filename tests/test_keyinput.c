/* tests/test_keyinput.c — host-тест перевода событий клавиатуры в байты
 * stdin (пункт: управление клавиатурой через syscall, SYS_READ fd=0). */

#include <stdio.h>
#include <string.h>

#include "kernel/keyinput.h"
#include "drivers/input/keyboard/ps2.h"

static int checks, failures;
static void check(int cond, const char *what)
{
    checks++;
    if (!cond) { failures++; printf("FAIL: %s\n", what); }
}

static void expect_seq(int key, unsigned mods, const char *seq, unsigned len,
                       const char *what)
{
    char out[8];
    unsigned n = keyinput_to_bytes(key, mods, out);
    check(n == len && (len == 0 || memcmp(out, seq, len) == 0), what);
}

int main(void)
{
    char out[8];
    expect_seq('a', 0, "a", 1, "plain letter");
    expect_seq('7', 0, "7", 1, "plain digit");
    expect_seq('\r', 0, "\n", 1, "CR becomes LF");
    expect_seq('\n', 0, "\n", 1, "LF stays LF");
    expect_seq('\b', 0, "\b", 1, "backspace byte");
    expect_seq(0x7F, 0, "\b", 1, "DEL byte maps to backspace");

    expect_seq('c', 1, "\x03", 1, "Ctrl+C -> 0x03");
    expect_seq('A', 1, "\x01", 1, "Ctrl+Shift+A -> 0x01");
    expect_seq('a', 2, "a", 1, "Shift bit alone does not alter key");
    expect_seq('[', 1, "\x1b", 1, "Ctrl+[ -> ESC");
    expect_seq(' ', 1, "\0", 1, "Ctrl+Space -> NUL byte");

    expect_seq(KEY_UP, 0, "\x1b[A", 3, "Up arrow ANSI");
    expect_seq(KEY_DOWN, 0, "\x1b[B", 3, "Down arrow ANSI");
    expect_seq(KEY_RIGHT, 0, "\x1b[C", 3, "Right arrow ANSI");
    expect_seq(KEY_LEFT, 0, "\x1b[D", 3, "Left arrow ANSI");
    expect_seq(KEY_HOME, 0, "\x1b[H", 3, "Home ANSI");
    expect_seq(KEY_END, 0, "\x1b[F", 3, "End ANSI");
    expect_seq(KEY_PGUP, 0, "\x1b[5~", 4, "PgUp ANSI");
    expect_seq(KEY_PGDN, 0, "\x1b[6~", 4, "PgDn ANSI");
    expect_seq(KEY_INS, 0, "\x1b[2~", 4, "Ins ANSI");
    expect_seq(KEY_DEL, 0, "\x1b[3~", 4, "Del ANSI");

    check(keyinput_to_bytes(0, 0, out) == 0, "zero key ignored");
    check(keyinput_to_bytes(0x1FF, 0, out) == 0, "unknown extended key ignored");
    check(keyinput_to_bytes('a', 0, NULL) == 0, "NULL output tolerated");

    printf("%d checks, %d failure(s)\n", checks, failures);
    if (failures) { printf("KEYINPUT TEST: FAIL\n"); return 1; }
    printf("KEYINPUT TEST: PASS\n");
    return 0;
}
