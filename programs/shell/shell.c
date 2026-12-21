/* programs/shell/shell.c — interactive DeltaOS shell (user-space program).
 *
 * This ELF is started as the init process (pid 1) at boot by the kernel
 * (see kernel/kernel.c + proc_start_init_elf). It owns the prompt, line
 * editing and 10-entry history; command execution is delegated to the
 * kernel backend through SYS_SHELL_INIT / SYS_SHELL_CMD so every existing
 * command keeps working. The mouse wheel scrolls the console history. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "shell_gl.h"

#define SHELL_CMD_MAX 128
#define SHELL_HISTORY_MAX 10

static char cmd_line[SHELL_CMD_MAX];
static int cmd_len = 0;
static int cmd_pos = 0;
static int cmd_overflow = 0;

static char cmd_history[SHELL_HISTORY_MAX][SHELL_CMD_MAX];
static int cmd_history_count = 0;
static int cmd_history_pos = -1; /* -1: editing current draft */
static char cmd_draft[SHELL_CMD_MAX];

static int cmd_origin_x = 0;
static int cmd_origin_y = 0;
static int cmd_drawn = 0;

static unsigned sh_strlen(const char *s)
{
    unsigned n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static void sh_strncpy(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0;
    if (!dst || cap == 0)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static void sh_vga_char(char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    delta_vga_print(buf);
}

static void sh_serial_char(char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    delta_serial_print(buf);
}

static void sh_out(const char *s)
{
    delta_vga_print(s);
    delta_serial_print(s);
}

static void sh_prompt(void)
{
    char locator[160];
    char prompt[200];
    int cols = (int)vga_screen_cols();
    int max_dir, len;
    const char *src;
    const char *suffix = "] deltaos> ";
    unsigned n = 0, i;

    if (cols <= 0)
        cols = 80;
    max_dir = cols - 20;
    if (max_dir < 8)
        max_dir = 8;
    if (max_dir > 72)
        max_dir = 72;
    len = delta_get_cwd_locator(locator, sizeof(locator));
    if (len < 0 || locator[0] == '\0') {
        locator[0] = '/';
        locator[1] = '\0';
        len = 1;
    }
    prompt[n++] = '[';
    if (len > max_dir) {
        int keep = max_dir - 3;
        if (keep < 1)
            keep = 1;
        prompt[n++] = '.';
        prompt[n++] = '.';
        prompt[n++] = '.';
        src = locator + (len - keep);
    } else {
        src = locator;
    }
    while (*src && n + 16 < sizeof(prompt))
        prompt[n++] = *src++;
    for (i = 0; suffix[i] && n + 1 < sizeof(prompt); ++i)
        prompt[n++] = suffix[i];
    prompt[n] = '\0';
    delta_vga_print(prompt);
    if (shgl_active())
        shgl_redraw_now();
    delta_serial_print(prompt);
    delta_get_cursor(&cmd_origin_x, &cmd_origin_y);
    cmd_drawn = 0;
}

/* Redraw the prompt input from its recorded origin and put the console
 * cursor at cmd_pos; clears characters left over from a longer line. */
static void sh_line_draw(void)
{
    int cols = (int)vga_screen_cols();
    int rows = (int)vga_screen_rows();
    int i, x, y;
    int drawn_chars;
    int scroll = 0;

    if (cols <= 0)
        cols = 80;
    if (rows <= 0)
        rows = 25;

    drawn_chars = cmd_len > cmd_drawn ? cmd_len : cmd_drawn;
    if (drawn_chars > 0) {
        int last_row = cmd_origin_y + (cmd_origin_x + drawn_chars - 1) / cols;
        if (last_row >= rows)
            scroll = last_row - (rows - 1);
    }

    delta_set_cursor(cmd_origin_x, cmd_origin_y);
    for (i = 0; i < cmd_len; i++)
        sh_vga_char(cmd_line[i]);
    for (i = cmd_len; i < cmd_drawn; i++)
        sh_vga_char(' ');
    cmd_drawn = cmd_len;

    if (scroll > 0) {
        cmd_origin_y -= scroll;
        if (cmd_origin_y < 0)
            cmd_origin_y = 0;
    }

    x = cmd_origin_x + cmd_pos;
    y = cmd_origin_y + x / cols;
    x %= cols;
    if (y >= rows)
        y = rows - 1;
    delta_set_cursor(x, y);
}

static void sh_history_add(const char *line)
{
    int i;
    if (!line || !line[0])
        return;
    if (cmd_history_count < SHELL_HISTORY_MAX) {
        sh_strncpy(cmd_history[cmd_history_count], line, SHELL_CMD_MAX);
        cmd_history_count++;
    } else {
        for (i = 1; i < SHELL_HISTORY_MAX; i++)
            sh_strncpy(cmd_history[i - 1], cmd_history[i], SHELL_CMD_MAX);
        sh_strncpy(cmd_history[SHELL_HISTORY_MAX - 1], line, SHELL_CMD_MAX);
    }
}

static void sh_history_load(int index)
{
    const char *src = (index < 0) ? cmd_draft : cmd_history[index];
    sh_strncpy(cmd_line, src, SHELL_CMD_MAX);
    cmd_len = (int)sh_strlen(cmd_line);
    cmd_pos = cmd_len;
    sh_line_draw();
}

static void sh_history_up(void)
{
    if (cmd_history_count == 0)
        return;
    if (cmd_history_pos < 0) {
        sh_strncpy(cmd_draft, cmd_line, SHELL_CMD_MAX);
        cmd_history_pos = cmd_history_count - 1;
    } else if (cmd_history_pos > 0) {
        cmd_history_pos--;
    } else {
        return;
    }
    sh_history_load(cmd_history_pos);
}

static void sh_history_down(void)
{
    if (cmd_history_pos < 0)
        return;
    if (cmd_history_pos + 1 < cmd_history_count) {
        cmd_history_pos++;
        sh_history_load(cmd_history_pos);
    } else {
        cmd_history_pos = -1;
        sh_history_load(-1);
    }
}

static void sh_cursor_left(void)
{
    if (cmd_pos > 0) {
        cmd_pos--;
        sh_line_draw();
    }
}

static void sh_cursor_right(void)
{
    if (cmd_pos < cmd_len) {
        cmd_pos++;
        sh_line_draw();
    }
}

static void sh_backspace(void)
{
    int i;
    if (cmd_pos <= 0)
        return;
    for (i = cmd_pos - 1; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_pos--;
    cmd_line[cmd_len] = '\0';
    sh_line_draw();
}

static void sh_delete_char(void)
{
    int i;
    if (cmd_pos >= cmd_len)
        return;
    for (i = cmd_pos; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_line[cmd_len] = '\0';
    sh_line_draw();
}

static void sh_insert_char(char c)
{
    int i;
    if (cmd_len >= SHELL_CMD_MAX - 1) {
        cmd_overflow = 1;
        return;
    }
    for (i = cmd_len; i >= cmd_pos; i--)
        cmd_line[i + 1] = cmd_line[i];
    cmd_line[cmd_pos] = c;
    cmd_len++;
    cmd_pos++;
    sh_line_draw();
    sh_serial_char(c);
}

static int sh_is_elf_command(const char *cmd)
{
    unsigned n = 0;
    if (!cmd) return 0;
    while (cmd[n] == ' ' || cmd[n] == '\t') ++n;
    if (cmd[n] == '>') return 1;
    {
        const char *p = cmd + n;
        unsigned k = 0;
        while (p[k] && p[k] != ' ' && p[k] != '\t') ++k;
        if (k == 12 && p[0] == 'd' && p[1] == 'e' && p[2] == 'l' &&
            p[3] == 't' && p[4] == 'a' && p[5] == '-' && p[6] == 'd' &&
            p[7] == 'r' && p[8] == 'i' && p[9] == 'v' && p[10] == 'e' &&
            p[11] == 'r')
            return 1;
        if (k == 14 && p[0] == 's' && p[1] == 'e' && p[2] == 't' &&
            p[3] == '-' && p[4] == 'r' && p[5] == 'e' && p[6] == 's' &&
            p[7] == 'o' && p[8] == 'l' && p[9] == 'u' && p[10] == 't' &&
            p[11] == 'i' && p[12] == 'o' && p[13] == 'n')
            return 1;
    }
    n = 0;
    while (cmd[n] && cmd[n] != ' ' && cmd[n] != '\t') ++n;
    if (n >= 2 && cmd[0] == '.' && cmd[1] == '/') return 1;
    return n >= 4 && cmd[n - 4] == '.' && cmd[n - 3] == 'e' &&
           cmd[n - 2] == 'l' && cmd[n - 1] == 'f';
}

static void sh_handle_key(int key)
{
    /* PageUp/PageDown scroll the console history (like the mouse wheel). */
    if (key == KEY_PGUP) {
        if (shgl_active())
            shgl_scroll_add(3);
        else
            (void)delta_scroll(3);
        return;
    }
    if (key == KEY_PGDN) {
        if (shgl_active())
            shgl_scroll_add(-3);
        else
            (void)delta_scroll(-3);
        return;
    }

    /* Any other keystroke returns the console view to live output. */
    if (shgl_active())
        shgl_scroll_reset();
    else
        (void)delta_scroll(0);

    if (key == '\n' || key == '\r') {
        cmd_line[cmd_len] = '\0';
        sh_vga_char('\n');
        sh_serial_char('\n');
        if (cmd_overflow) {
            sh_out("Command too long; not executed.\n");
        } else {
            int gl = shgl_active();
            int external = sh_is_elf_command(cmd_line);
            sh_history_add(cmd_line);
            if (gl && external) shgl_suspend();
            delta_shell_cmd(cmd_line);
            cmd_len = 0;
            cmd_pos = 0;
            cmd_overflow = 0;
            cmd_history_pos = -1;
            cmd_draft[0] = '\0';
            if (gl && external) shgl_resume();
            sh_prompt();
            return;
        }
        cmd_len = 0;
        cmd_pos = 0;
        cmd_overflow = 0;
        cmd_history_pos = -1;
        cmd_draft[0] = '\0';
        sh_prompt();
        return;
    }
    if (key == '\b' || key == 0x7F) {
        sh_backspace();
        return;
    }
    if (key == KEY_DEL) {
        sh_delete_char();
        return;
    }
    if (key == KEY_LEFT) {
        sh_cursor_left();
        return;
    }
    if (key == KEY_RIGHT) {
        sh_cursor_right();
        return;
    }
    if (key == KEY_UP) {
        sh_history_up();
        return;
    }
    if (key == KEY_DOWN) {
        sh_history_down();
        return;
    }
    if (key == KEY_HOME) {
        cmd_pos = 0;
        sh_line_draw();
        return;
    }
    if (key == KEY_END) {
        cmd_pos = cmd_len;
        sh_line_draw();
        return;
    }
    if (key >= 32 && key < 127)
        sh_insert_char((char)key);
}

int delta_main(unsigned drive)
{
    int gl;
    (void)drive;
    delta_shell_init();
    gl = shgl_init();
    sh_prompt();

    for (;;) {
        if (gl) {
            MeteoritEvent ev;
            while (meteorit_poll_event(&ev)) {
                if (ev.type == METEORIT_EVENT_KEY) {
                    sh_handle_key(ev.key);
                    shgl_invalidate();
                } else if (ev.type == METEORIT_EVENT_MOUSE_WHEEL) {
                    if (ev.wheel) shgl_scroll_add(ev.wheel);
                } else if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                           ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                    shgl_mouse_event(ev.x, ev.y);
                }
            }
            shgl_tick();
        } else {
            int key = keyboard_poll_key();
            int wheel;
            if (key)
                sh_handle_key(key);
            wheel = delta_ui_poll();
            if (wheel)
                (void)delta_scroll(wheel);
        }
        delta_yield();
    }
    return 0;
}
