/* programs/dtty/main.c — текстовый терминал DeltaOS (tty / консольный хост).
 *
 * dtty запускается deltaInit как session-сервис, владеет консольным UI:
 * баннер (SYS_SHELL_INIT), prompt с путём, построчный редактор, историю,
 * прокрутку и мышиное колесо. shell.elf получает готовые строки через
 * DeltaIPC и выполняет их как обработчик команд.
 * Графическая подсистема (композитор/meteoritd) на этом этапе не стартует. */
#include "libdelta.h"
#include "dtty_proto.h"

#define DTTY_HISTORY_MAX 10

static char cmd_line[DTTY_CMD_MAX];
static int cmd_len;
static int cmd_pos;
static int cmd_overflow;

static char cmd_history[DTTY_HISTORY_MAX][DTTY_CMD_MAX];
static int cmd_history_count;
static int cmd_history_pos = -1;
static char cmd_draft[DTTY_CMD_MAX];

static int cmd_origin_x;
static int cmd_origin_y;
static int cmd_drawn;
static int shell_pid;

static void say_serial(const char *s)
{
    delta_serial_print(s);
}

static unsigned dtty_strlen(const char *s)
{
    unsigned n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static void dtty_strncpy(char *dst, const char *src, unsigned cap)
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

static void dtty_vga_char(char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    delta_vga_print(buf);
}

static void dtty_serial_char(char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    delta_serial_print(buf);
}

static void dtty_out(const char *s)
{
    delta_vga_print(s);
    delta_serial_print(s);
}

static void dtty_prompt(void)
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
    delta_serial_print(prompt);
    delta_get_cursor(&cmd_origin_x, &cmd_origin_y);
    cmd_drawn = 0;
}

static void dtty_line_draw(void)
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
        dtty_vga_char(cmd_line[i]);
    for (i = cmd_len; i < cmd_drawn; i++)
        dtty_vga_char(' ');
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

static void dtty_history_add(const char *line)
{
    int i;
    if (!line || !line[0])
        return;
    if (cmd_history_count < DTTY_HISTORY_MAX) {
        dtty_strncpy(cmd_history[cmd_history_count], line, DTTY_CMD_MAX);
        cmd_history_count++;
    } else {
        for (i = 1; i < DTTY_HISTORY_MAX; i++)
            dtty_strncpy(cmd_history[i - 1], cmd_history[i], DTTY_CMD_MAX);
        dtty_strncpy(cmd_history[DTTY_HISTORY_MAX - 1], line, DTTY_CMD_MAX);
    }
}

static void dtty_history_load(int index)
{
    const char *src = (index < 0) ? cmd_draft : cmd_history[index];
    dtty_strncpy(cmd_line, src, DTTY_CMD_MAX);
    cmd_len = (int)dtty_strlen(cmd_line);
    cmd_pos = cmd_len;
    dtty_line_draw();
}

static void dtty_history_up(void)
{
    if (cmd_history_count == 0)
        return;
    if (cmd_history_pos < 0) {
        dtty_strncpy(cmd_draft, cmd_line, DTTY_CMD_MAX);
        cmd_history_pos = cmd_history_count - 1;
    } else if (cmd_history_pos > 0) {
        cmd_history_pos--;
    } else {
        return;
    }
    dtty_history_load(cmd_history_pos);
}

static void dtty_history_down(void)
{
    if (cmd_history_pos < 0)
        return;
    if (cmd_history_pos + 1 < cmd_history_count) {
        cmd_history_pos++;
        dtty_history_load(cmd_history_pos);
    } else {
        cmd_history_pos = -1;
        dtty_history_load(-1);
    }
}

static void dtty_cursor_left(void)
{
    if (cmd_pos > 0) {
        cmd_pos--;
        dtty_line_draw();
    }
}

static void dtty_cursor_right(void)
{
    if (cmd_pos < cmd_len) {
        cmd_pos++;
        dtty_line_draw();
    }
}

static void dtty_backspace(void)
{
    int i;
    if (cmd_pos <= 0)
        return;
    for (i = cmd_pos - 1; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_pos--;
    cmd_line[cmd_len] = '\0';
    dtty_line_draw();
}

static void dtty_delete_char(void)
{
    int i;
    if (cmd_pos >= cmd_len)
        return;
    for (i = cmd_pos; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_line[cmd_len] = '\0';
    dtty_line_draw();
}

static void dtty_insert_char(char c)
{
    int i;
    if (cmd_len >= (int)DTTY_CMD_MAX - 1) {
        cmd_overflow = 1;
        return;
    }
    for (i = cmd_len; i >= cmd_pos; i--)
        cmd_line[i + 1] = cmd_line[i];
    cmd_line[cmd_pos] = c;
    cmd_len++;
    cmd_pos++;
    dtty_line_draw();
    dtty_serial_char(c);
}

static int dtty_spawn_shell(void)
{
    shell_pid = 0;
    delta_set_prog_args("");
    shell_pid = delta_spawn("/system/bin/shell.elf", 0);
    if (shell_pid <= 0) {
        shell_pid = 0;
        say_serial("[dtty] shell.elf failed to start\n");
        return -1;
    }
    say_serial("[dtty] shell.elf started pid=");
    {
        char num[16];
        unsigned v = (unsigned)shell_pid, k = 0, j;
        if (!v)
            num[k++] = '0';
        while (v && k < sizeof(num)) {
            num[k++] = (char)('0' + v % 10u);
            v /= 10u;
        }
        for (j = 0; j < k; j++) {
            char c[2];
            c[0] = num[k - 1u - j];
            c[1] = '\0';
            say_serial(c);
        }
    }
    say_serial("\n");
    return 0;
}

static int dtty_send_line(const char *line)
{
    unsigned len = dtty_strlen(line);
    unsigned off = 0;
    char buf[DTTY_CHUNK_DATA + 1u];
    if (len >= DTTY_CMD_MAX)
        len = DTTY_CMD_MAX - 1u;
    do {
        unsigned n = 0;
        while (off < len && n < DTTY_CHUNK_DATA)
            buf[n++] = line[off++];
        if (off >= len)
            buf[n++] = '\0';
        if (delta_ipc_send(shell_pid, DTTY_IPC_CMD, buf, n) != 0)
            return -1;
    } while (off < len);
    return 0;
}

static int dtty_wait_done(void)
{
    for (;;) {
        int32_t status = 0;
        int from = 0;
        int n = delta_ipc_recv_from(DTTY_IPC_DONE, &status,
                                    (unsigned)sizeof(status), &from);
        if (n >= (int)sizeof(status)) {
            if (from == shell_pid)
                return 0;
            continue;
        }
        if (delta_find_process("shell.elf") <= 0) {
            shell_pid = 0;
            return -1;
        }
        (void)delta_ipc_wait(DTTY_IPC_DONE, 100u);
    }
}

static int dtty_exec_shell(const char *line)
{
    if (shell_pid <= 0 || delta_find_process("shell.elf") <= 0) {
        say_serial("[dtty] shell.elf absent; respawning\n");
        if (dtty_spawn_shell() != 0)
            return -1;
    }
    if (dtty_send_line(line) != 0)
        return -1;
    return dtty_wait_done();
}

static void dtty_handle_key(int key)
{
    if (key == KEY_PGUP) {
        (void)delta_scroll(3);
        return;
    }
    if (key == KEY_PGDN) {
        (void)delta_scroll(-3);
        return;
    }
    (void)delta_scroll(0);

    if (key == '\n' || key == '\r') {
        cmd_line[cmd_len] = '\0';
        dtty_vga_char('\n');
        dtty_serial_char('\n');
        if (cmd_overflow) {
            dtty_out("Command too long; not executed.\n");
        } else {
            dtty_history_add(cmd_line);
            if (dtty_exec_shell(cmd_line) != 0)
                dtty_out("[dtty] shell execution failed\n");
        }
        cmd_len = 0;
        cmd_pos = 0;
        cmd_overflow = 0;
        cmd_history_pos = -1;
        cmd_draft[0] = '\0';
        dtty_prompt();
        return;
    }
    if (key == '\b' || key == 0x7F) {
        dtty_backspace();
        return;
    }
    if (key == KEY_DEL) {
        dtty_delete_char();
        return;
    }
    if (key == KEY_LEFT) {
        dtty_cursor_left();
        return;
    }
    if (key == KEY_RIGHT) {
        dtty_cursor_right();
        return;
    }
    if (key == KEY_UP) {
        dtty_history_up();
        return;
    }
    if (key == KEY_DOWN) {
        dtty_history_down();
        return;
    }
    if (key == KEY_HOME) {
        cmd_pos = 0;
        dtty_line_draw();
        return;
    }
    if (key == KEY_END) {
        cmd_pos = cmd_len;
        dtty_line_draw();
        return;
    }
    if (key >= 32 && key < 127)
        dtty_insert_char((char)key);
}

int delta_main(unsigned drive)
{
    (void)drive;
    say_serial("[dtty] starting\n");
    delta_shell_init();
    (void)dtty_spawn_shell();
    dtty_prompt();

    for (;;) {
        int key = keyboard_poll_key();
        int wheel;
        if (key)
            dtty_handle_key(key);
        wheel = delta_ui_poll();
        if (wheel)
            (void)delta_scroll(wheel);
        delta_sleep_idle(10);
    }
    return 0;
}
