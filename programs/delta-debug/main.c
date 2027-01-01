/* programs/delta-debug/main.c — отладочный сервис DeltaOS.
 *
 * Запускается deltaInit из /etc/services/delta-debug.link в runlevel
 * sysinit и управляет вводом/выводом по командам:
 *   - DeltaIPC-сервер: принимает текстовые команды с типом
 *     DELTA_DEBUG_IPC_CMD и шлёт ответ DELTA_DEBUG_IPC_RESP отправителю;
 *   - CLI-режим: если программа запущена с аргументами, выполняет одну
 *     команду и печатает результат в VGA и COM1, затем завершается.
 * Ядро shell.c поддерживает алиас `delta-debug <команда>`, который
 * отправляет команду запущенному сервису и печатает ответ. */
#include "libdelta.h"
#include "delta_debug_proto.h"
#include "qmp.h"

#define DBG_RESP_CAP IPC_MSG_MAX
#define DBG_LINE_CAP 512u
#define DBG_INPUT_EV_MAX 64u

static char g_resp[DBG_RESP_CAP];
static unsigned g_resp_len;
static int g_resp_trunc;
static char g_work[DBG_LINE_CAP];
static uint32_t g_snap_store[1024];

/* --- базовые строковые/числовые помощники (без libc) --- */

static unsigned dbg_slen(const char *s)
{
    unsigned n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int dbg_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static char dbg_lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

static int dbg_ieq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b) {
        if (dbg_lower(*a) != dbg_lower(*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* --- накопитель ответа --- */

static void r_reset(void)
{
    g_resp_len = 0;
    g_resp_trunc = 0;
    g_resp[0] = '\0';
}

static void r_putc(char c)
{
    if (g_resp_len + 1u < DBG_RESP_CAP) {
        g_resp[g_resp_len++] = c;
        g_resp[g_resp_len] = '\0';
    } else {
        g_resp_trunc = 1;
    }
}

static void r_str(const char *s)
{
    if (!s)
        return;
    while (*s)
        r_putc(*s++);
}

static void r_u32(unsigned v)
{
    char buf[16];
    unsigned n = 0;
    if (!v) {
        r_putc('0');
        return;
    }
    while (v && n < sizeof(buf)) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n)
        r_putc(buf[--n]);
}

static void r_i32(int v)
{
    if (v < 0) {
        r_putc('-');
        r_u32((unsigned)(-(v + 1)) + 1u);
    } else {
        r_u32((unsigned)v);
    }
}

static void r_hex32(unsigned v)
{
    static const char hex[] = "0123456789abcdef";
    int i;
    for (i = 7; i >= 0; i--)
        r_putc(hex[(v >> (i * 4)) & 0xFu]);
}

/* --- разбор аргументов --- */

static char *next_tok(char **pp)
{
    char *p = *pp;
    char *start;
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p) {
        *pp = p;
        return 0;
    }
    start = p;
    while (*p && *p != ' ' && *p != '\t')
        p++;
    if (*p)
        *p++ = '\0';
    while (*p == ' ' || *p == '\t')
        p++;
    *pp = p;
    return start;
}

static int parse_u32(const char *s, unsigned *out)
{
    unsigned v = 0, base = 10u;
    int any = 0;
    if (!s || !*s)
        return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16u;
        s += 2;
    }
    while (*s) {
        unsigned d;
        if (*s >= '0' && *s <= '9')
            d = (unsigned)(*s - '0');
        else if (base == 16u && *s >= 'a' && *s <= 'f')
            d = (unsigned)(*s - 'a' + 10);
        else if (base == 16u && *s >= 'A' && *s <= 'F')
            d = (unsigned)(*s - 'A' + 10);
        else
            return 0;
        v = v * base + d;
        any = 1;
        s++;
    }
    if (!any)
        return 0;
    if (out)
        *out = v;
    return 1;
}

static int parse_i32(const char *s, int *out)
{
    int neg = 0;
    unsigned v;
    if (!s || !*s)
        return 0;
    if (*s == '-') {
        neg = 1;
        s++;
    } else if (*s == '+') {
        s++;
    }
    if (!parse_u32(s, &v))
        return 0;
    if (out)
        *out = neg ? -(int)v : (int)v;
    return 1;
}

/* Снимает обрамляющие пробелы/переводы строки и парные кавычки. */
static char *trim_text(char *s)
{
    unsigned n;
    if (!s)
        return s;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    n = dbg_slen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') ||
                   (s[0] == '\'' && s[n - 1] == '\''))) {
        s[n - 1] = '\0';
        s++;
    }
    return s;
}

static unsigned parse_devtype(const char *s, int *ok)
{
    unsigned v;
    if (!s) {
        *ok = 0;
        return 0;
    }
    if (parse_u32(s, &v)) {
        *ok = 1;
        return v;
    }
    if (dbg_ieq(s, "keyboard") || dbg_ieq(s, "kbd") || dbg_ieq(s, "key")) {
        *ok = 1;
        return INPUT_DEV_KEYBOARD;
    }
    if (dbg_ieq(s, "pointer") || dbg_ieq(s, "mouse")) {
        *ok = 1;
        return INPUT_DEV_POINTER;
    }
    if (dbg_ieq(s, "touch")) {
        *ok = 1;
        return INPUT_DEV_TOUCH;
    }
    *ok = 0;
    return 0;
}

static unsigned parse_evtype(const char *s, int *ok)
{
    unsigned v;
    if (!s) {
        *ok = 0;
        return 0;
    }
    if (parse_u32(s, &v)) {
        *ok = 1;
        return v;
    }
    if (dbg_ieq(s, "syn"))
        return *ok = 1, INPUT_EV_SYN;
    if (dbg_ieq(s, "key"))
        return *ok = 1, INPUT_EV_KEY;
    if (dbg_ieq(s, "rel"))
        return *ok = 1, INPUT_EV_REL;
    if (dbg_ieq(s, "abs"))
        return *ok = 1, INPUT_EV_ABS;
    *ok = 0;
    return 0;
}

static int key_fname(const char *s, int *out)
{
    unsigned n = 0, v;
    if (!s || (s[0] != 'f' && s[0] != 'F'))
        return 0;
    while (s[n])
        n++;
    if (n < 2 || n > 3)
        return 0;
    if (!parse_u32(s + 1, &v))
        return 0;
    if (v < 1u || v > 12u)
        return 0;
    *out = (int)(KEY_F1 + (v - 1u));
    return 1;
}

static int parse_key(const char *s, int *out)
{
    unsigned v;
    if (!s || !*s)
        return 0;
    if (s[1] == '\0') {
        *out = (unsigned char)s[0];
        return 1;
    }
    if (parse_u32(s, &v)) {
        *out = (int)v;
        return 1;
    }
    if (dbg_ieq(s, "enter") || dbg_ieq(s, "return"))
        return *out = '\n', 1;
    if (dbg_ieq(s, "esc") || dbg_ieq(s, "escape"))
        return *out = 27, 1;
    if (dbg_ieq(s, "tab"))
        return *out = '\t', 1;
    if (dbg_ieq(s, "space"))
        return *out = ' ', 1;
    if (dbg_ieq(s, "backspace") || dbg_ieq(s, "bs"))
        return *out = '\b', 1;
    if (dbg_ieq(s, "up"))
        return *out = KEY_UP, 1;
    if (dbg_ieq(s, "down"))
        return *out = KEY_DOWN, 1;
    if (dbg_ieq(s, "left"))
        return *out = KEY_LEFT, 1;
    if (dbg_ieq(s, "right"))
        return *out = KEY_RIGHT, 1;
    if (dbg_ieq(s, "home"))
        return *out = KEY_HOME, 1;
    if (dbg_ieq(s, "end"))
        return *out = KEY_END, 1;
    if (dbg_ieq(s, "pgup"))
        return *out = KEY_PGUP, 1;
    if (dbg_ieq(s, "pgdn"))
        return *out = KEY_PGDN, 1;
    if (dbg_ieq(s, "ins") || dbg_ieq(s, "insert"))
        return *out = KEY_INS, 1;
    if (dbg_ieq(s, "del") || dbg_ieq(s, "delete"))
        return *out = KEY_DEL, 1;
    return key_fname(s, out);
}

static int parse_mods(const char *s, unsigned *out)
{
    unsigned v, mods = 0;
    const char *p = s;
    if (!s || !*s)
        return 0;
    if (parse_u32(s, &v)) {
        *out = v;
        return 1;
    }
    while (*p) {
        const char *start = p;
        unsigned len;
        while (*p && *p != '+' && *p != ',')
            p++;
        len = (unsigned)(p - start);
        if (len == 4u && dbg_lower(start[0]) == 'c' &&
            dbg_lower(start[1]) == 't' && dbg_lower(start[2]) == 'r' &&
            dbg_lower(start[3]) == 'l') {
            mods |= MOD_CTRL;
        } else if (len == 5u && dbg_lower(start[0]) == 's' &&
                   dbg_lower(start[1]) == 'h' && dbg_lower(start[2]) == 'i' &&
                   dbg_lower(start[3]) == 'f' && dbg_lower(start[4]) == 't') {
            mods |= MOD_SHIFT;
        } else if (len == 4u && dbg_lower(start[0]) == 'c' &&
                   dbg_lower(start[1]) == 'a' && dbg_lower(start[2]) == 'p' &&
                   dbg_lower(start[3]) == 's') {
            mods |= MOD_CAPS;
        } else {
            return 0;
        }
        if (*p == '+' || *p == ',')
            p++;
    }
    *out = mods;
    return 1;
}

static unsigned parse_codepoint(const char *s, int *ok)
{
    unsigned v;
    if (!s || !*s) {
        *ok = 0;
        return 0;
    }
    if (s[1] == '\0') {
        *ok = 1;
        return (unsigned char)s[0];
    }
    if (parse_u32(s, &v)) {
        *ok = 1;
        return v;
    }
    *ok = 0;
    return 0;
}

/* --- команды ввода --- */

static void input_list(void)
{
    int count = delta_input_dev_count();
    int i;
    if (count < 0) {
        r_str("input: count failed\n");
        return;
    }
    r_str("input devices: ");
    r_i32(count);
    r_putc('\n');
    for (i = 0; i < count; i++) {
        struct sys_input_dev_info d;
        if (delta_input_dev_info((unsigned)i, &d) != 1)
            continue;
        r_putc('[');
        r_u32(d.index);
        r_str("] type=");
        r_u32(d.type);
        r_str(" seat=");
        r_u32(d.seat);
        r_str(" caps=0x");
        r_hex32(d.capabilities);
        r_str(" events=");
        r_u32(d.event_count);
        r_str(" dropped=");
        r_u32(d.dropped_events);
        r_str(" name=\"");
        r_str(d.name);
        r_str("\" path=");
        r_str(d.path);
        r_putc('\n');
    }
}

static void input_info(char *p)
{
    char *tok = next_tok(&p);
    unsigned idx;
    struct sys_input_dev_info d;
    if (!tok || !parse_u32(tok, &idx) ||
        delta_input_dev_info(idx, &d) != 1) {
        r_str("input info: invalid index\n");
        return;
    }
    r_str("index=");
    r_u32(d.index);
    r_str("\nname=");
    r_str(d.name);
    r_str("\npath=");
    r_str(d.path);
    r_str("\ntype=");
    r_u32(d.type);
    r_str(" seat=");
    r_u32(d.seat);
    r_str(" caps=0x");
    r_hex32(d.capabilities);
    r_str(" events=");
    r_u32(d.event_count);
    r_str(" dropped=");
    r_u32(d.dropped_events);
    r_putc('\n');
}

static void input_read(char *p)
{
    static struct sys_input_event ev[DBG_INPUT_EV_MAX];
    char *tok = next_tok(&p);
    char *mtok;
    unsigned idx, max = 16u;
    int n, i;
    if (!tok || !parse_u32(tok, &idx)) {
        r_str("input read: invalid index\n");
        return;
    }
    mtok = next_tok(&p);
    if (mtok) {
        if (!parse_u32(mtok, &max) || max == 0u) {
            r_str("input read: invalid max\n");
            return;
        }
    }
    if (max > DBG_INPUT_EV_MAX)
        max = DBG_INPUT_EV_MAX;
    n = delta_input_read(idx, ev, max);
    if (n < 0) {
        r_str("input read: failed\n");
        return;
    }
    r_str("events: ");
    r_i32(n);
    r_putc('\n');
    for (i = 0; i < n; i++) {
        r_putc('[');
        r_i32(i);
        r_str("] t=");
        r_u32(ev[i].time_ms);
        r_str(" type=");
        r_u32(ev[i].type);
        r_str(" code=");
        r_u32(ev[i].code);
        r_str(" value=");
        r_i32(ev[i].value);
        r_putc('\n');
    }
}

static void input_inject(char *p)
{
    char *itok = next_tok(&p);
    char *ttok = next_tok(&p);
    char *ctok = next_tok(&p);
    char *vtok = next_tok(&p);
    unsigned idx, type, code;
    int value, ok = 0;
    if (!itok || !ttok || !ctok || !vtok ||
        !parse_u32(itok, &idx) || !parse_u32(ctok, &code) ||
        !parse_i32(vtok, &value)) {
        r_str("input inject: usage: input inject <idx> <type> <code> <value>\n");
        return;
    }
    type = parse_evtype(ttok, &ok);
    if (!ok || delta_input_inject(idx, type, code, value) != 0) {
        r_str("input inject: failed\n");
        return;
    }
    r_str("ok\n");
}

static void input_create(char *p)
{
    char *ntok = next_tok(&p);
    char *ttok = next_tok(&p);
    char *stok = next_tok(&p);
    unsigned type, seat = 0u;
    int ok = 0, idx;
    if (!ntok || !ttok) {
        r_str("input create: usage: input create <name> <type> [seat]\n");
        return;
    }
    type = parse_devtype(ttok, &ok);
    if (!ok) {
        r_str("input create: invalid type\n");
        return;
    }
    if (stok && !parse_u32(stok, &seat)) {
        r_str("input create: invalid seat\n");
        return;
    }
    idx = delta_input_dev_create(ntok, type, seat);
    if (idx < 0) {
        r_str("input create: failed\n");
        return;
    }
    r_str("index=");
    r_i32(idx);
    r_putc('\n');
}

static void input_destroy(char *p)
{
    char *tok = next_tok(&p);
    unsigned idx;
    if (!tok || !parse_u32(tok, &idx) ||
        delta_input_dev_destroy(idx) != 0) {
        r_str("input destroy: failed\n");
        return;
    }
    r_str("ok\n");
}

static void input_watch(char *p)
{
    char *tok = next_tok(&p);
    unsigned v;
    if (!tok || !parse_u32(tok, &v) || delta_input_watch(v ? 1 : 0) != 0) {
        r_str("input watch: usage: input watch <0|1>\n");
        return;
    }
    r_str("ok\n");
}

static void cmd_input(char *p)
{
    char *sub = next_tok(&p);
    if (!sub || dbg_ieq(sub, "list")) {
        input_list();
    } else if (dbg_ieq(sub, "info")) {
        input_info(p);
    } else if (dbg_ieq(sub, "read")) {
        input_read(p);
    } else if (dbg_ieq(sub, "inject")) {
        input_inject(p);
    } else if (dbg_ieq(sub, "create")) {
        input_create(p);
    } else if (dbg_ieq(sub, "destroy")) {
        input_destroy(p);
    } else if (dbg_ieq(sub, "watch")) {
        input_watch(p);
    } else {
        r_str("input: unknown subcommand (list|info|read|inject|create|destroy|watch)\n");
    }
}

/* --- команды ввода клавиш/мыши --- */

static void cmd_key(char *p)
{
    char *ktok = next_tok(&p);
    char *mtok = next_tok(&p);
    int key = 0;
    unsigned mods = 0u;
    if (!ktok || !parse_key(ktok, &key)) {
        r_str("key: usage: key <key> [mods]\n");
        return;
    }
    if (mtok && !parse_mods(mtok, &mods)) {
        r_str("key: invalid mods\n");
        return;
    }
    if (delta_key_inject(key, mods) != 0) {
        r_str("key: failed\n");
        return;
    }
    r_str("ok\n");
}

static void cmd_type(char *p)
{
    char *text = trim_text(p);
    unsigned i, n = 0;
    if (!text || !*text) {
        r_str("type: usage: type <text>\n");
        return;
    }
    for (i = 0; text[i]; i++) {
        if (delta_key_inject((unsigned char)text[i], 0u) == 0)
            n++;
    }
    r_str("typed ");
    r_u32(n);
    r_putc('\n');
}

#define DBG_MOUSE_DEV_NAME "delta-debug-pointer"
static int g_dbg_mouse_dev = -1;

static int dbg_mouse_dev(void)
{
    int count, i;
    if (g_dbg_mouse_dev >= 0)
        return g_dbg_mouse_dev;
    count = delta_input_dev_count();
    for (i = 0; i < count; i++) {
        struct sys_input_dev_info info;
        if (delta_input_dev_info((unsigned)i, &info) == 1 &&
            info.type == INPUT_DEV_POINTER &&
            dbg_eq(info.name, DBG_MOUSE_DEV_NAME)) {
            g_dbg_mouse_dev = i;
            return g_dbg_mouse_dev;
        }
    }
    g_dbg_mouse_dev = delta_input_dev_create(DBG_MOUSE_DEV_NAME,
                                             INPUT_DEV_POINTER, 0u);
    return g_dbg_mouse_dev;
}

static int dbg_mouse_emit(unsigned type, unsigned code, int value)
{
    int idx = dbg_mouse_dev();
    if (idx < 0)
        return -1;
    return delta_input_inject((unsigned)idx, type, code, value) == 0 ? 0 : -1;
}

static int dbg_mouse_sync(void)
{
    return dbg_mouse_emit(INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
}

static int dbg_mouse_button_code(const char *s, unsigned *code)
{
    if (!code)
        return 0;
    if (!s || dbg_ieq(s, "left") || dbg_ieq(s, "l") || dbg_eq(s, "1")) {
        *code = INPUT_BTN_LEFT;
        return 1;
    }
    if (dbg_ieq(s, "right") || dbg_ieq(s, "r") || dbg_eq(s, "2")) {
        *code = INPUT_BTN_RIGHT;
        return 1;
    }
    if (dbg_ieq(s, "middle") || dbg_ieq(s, "mid") || dbg_ieq(s, "m") ||
        dbg_eq(s, "3")) {
        *code = INPUT_BTN_MIDDLE;
        return 1;
    }
    return 0;
}

static void dbg_mouse_state_report(void)
{
    struct sys_mouse_info m;
    if (delta_mouse_state(&m) != 1) {
        r_str("mouse: failed\n");
        return;
    }
    r_str("x=");
    r_i32(m.x);
    r_str(" y=");
    r_i32(m.y);
    r_str(" buttons=0x");
    r_hex32(m.buttons);
    r_str(" packets=");
    r_u32(m.packets);
    r_putc('\n');
}

static void dbg_mouse_move(char *p)
{
    char *xtok = next_tok(&p);
    char *ytok = next_tok(&p);
    int dx, dy;
    if (!xtok || !ytok || !parse_i32(xtok, &dx) || !parse_i32(ytok, &dy)) {
        r_str("mouse move: usage: mouse move <dx> <dy>\n");
        return;
    }
    if ((dx && dbg_mouse_emit(INPUT_EV_REL, INPUT_REL_X, dx) != 0) ||
        (dy && dbg_mouse_emit(INPUT_EV_REL, INPUT_REL_Y, dy) != 0) ||
        dbg_mouse_sync() != 0) {
        r_str("mouse move: failed\n");
        return;
    }
    r_str("ok\n");
}

static void dbg_mouse_to(char *p)
{
    char *xtok = next_tok(&p);
    char *ytok = next_tok(&p);
    int x, y;
    if (!xtok || !ytok || !parse_i32(xtok, &x) || !parse_i32(ytok, &y)) {
        r_str("mouse to: usage: mouse to <x> <y>\n");
        return;
    }
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (dbg_mouse_emit(INPUT_EV_ABS, 0u, x) != 0 ||
        dbg_mouse_emit(INPUT_EV_ABS, 1u, y) != 0 ||
        dbg_mouse_sync() != 0) {
        r_str("mouse to: failed\n");
        return;
    }
    r_str("ok\n");
}

static void dbg_mouse_button(const char *btn_tok, int down)
{
    unsigned code;
    if (!dbg_mouse_button_code(btn_tok, &code)) {
        r_str("mouse: invalid button (left|right|middle)\n");
        return;
    }
    if (dbg_mouse_emit(INPUT_EV_KEY, code, down ? 1 : 0) != 0 ||
        dbg_mouse_sync() != 0) {
        r_str("mouse: failed\n");
        return;
    }
    r_str("ok\n");
}

static void dbg_mouse_click(char *p)
{
    char *btok = next_tok(&p);
    unsigned code;
    if (!dbg_mouse_button_code(btok, &code)) {
        r_str("mouse click: usage: mouse click [left|right|middle]\n");
        return;
    }
    if (dbg_mouse_emit(INPUT_EV_KEY, code, 1) != 0 ||
        dbg_mouse_sync() != 0 ||
        dbg_mouse_emit(INPUT_EV_KEY, code, 0) != 0 ||
        dbg_mouse_sync() != 0) {
        r_str("mouse click: failed\n");
        return;
    }
    r_str("ok\n");
}

static void cmd_mouse(char *p)
{
    char *sub = next_tok(&p);
    if (!sub || dbg_ieq(sub, "state") || dbg_ieq(sub, "info")) {
        dbg_mouse_state_report();
    } else if (dbg_ieq(sub, "move") || dbg_ieq(sub, "rel")) {
        dbg_mouse_move(p);
    } else if (dbg_ieq(sub, "to") || dbg_ieq(sub, "set") ||
               dbg_ieq(sub, "abs")) {
        dbg_mouse_to(p);
    } else if (dbg_ieq(sub, "click")) {
        dbg_mouse_click(p);
    } else if (dbg_ieq(sub, "down")) {
        dbg_mouse_button(next_tok(&p), 1);
    } else if (dbg_ieq(sub, "up")) {
        dbg_mouse_button(next_tok(&p), 0);
    } else {
        r_str("mouse: unknown subcommand (state|move|to|click|down|up)\n");
    }
}

/* --- команды вывода --- */

static void cmd_vga(char *p)
{
    char *text = trim_text(p);
    delta_vga_print(text ? text : "");
    if (!text || !text[0] || text[dbg_slen(text) - 1u] != '\n')
        delta_vga_print("\n");
}

static void cmd_serial(char *p)
{
    char *text = trim_text(p);
    delta_serial_print(text ? text : "");
    if (!text || !text[0] || text[dbg_slen(text) - 1u] != '\n')
        delta_serial_print("\n");
}

static void cmd_echo(char *p)
{
    char *text = trim_text(p);
    delta_vga_print(text ? text : "");
    delta_serial_print(text ? text : "");
    if (!text || !text[0] || text[dbg_slen(text) - 1u] != '\n') {
        delta_vga_print("\n");
        delta_serial_print("\n");
    }
}

static void cmd_cursor(char *p)
{
    char *xtok = next_tok(&p);
    char *ytok = next_tok(&p);
    int x, y;
    if (!xtok || !ytok || !parse_i32(xtok, &x) || !parse_i32(ytok, &y)) {
        r_str("cursor: usage: cursor <x> <y>\n");
        return;
    }
    delta_set_cursor(x, y);
    r_str("ok\n");
}

static void cmd_cursorvis(char *p)
{
    char *tok = next_tok(&p);
    unsigned v;
    if (!tok || !parse_u32(tok, &v)) {
        r_str("cursorvis: usage: cursorvis <0|1>\n");
        return;
    }
    vga_cursor_set_visibility(v ? 1 : 0);
    r_str("ok\n");
}

static void cmd_cell(char *p)
{
    char *xtok = next_tok(&p);
    char *ytok = next_tok(&p);
    char *cptok = next_tok(&p);
    char *fgtok = next_tok(&p);
    char *bgtok = next_tok(&p);
    int x, y, ok = 0;
    unsigned cp, fg, bg;
    if (!xtok || !ytok || !cptok || !fgtok || !bgtok ||
        !parse_i32(xtok, &x) || !parse_i32(ytok, &y) ||
        !parse_u32(fgtok, &fg) || !parse_u32(bgtok, &bg)) {
        r_str("cell: usage: cell <x> <y> <cp> <fg> <bg>\n");
        return;
    }
    cp = parse_codepoint(cptok, &ok);
    if (!ok) {
        r_str("cell: invalid codepoint\n");
        return;
    }
    vga_put_cell_cp(x, y, cp, (unsigned short)fg, (unsigned short)bg);
    r_str("ok\n");
}

static void cmd_shadow(char *p)
{
    char *tok = next_tok(&p);
    unsigned v;
    if (!tok || !parse_u32(tok, &v)) {
        r_str("shadow: usage: shadow <0|1>\n");
        return;
    }
    delta_vga_shadow_mode(v ? 1 : 0);
    r_str("ok\n");
}

static void cmd_snapshot(void)
{
    uint32_t need = delta_screen_snapshot(g_snap_store,
                                          (uint32_t)sizeof(g_snap_store));
    const struct sys_screen_snapshot *h;
    if (need == 0u) {
        r_str("snapshot: unavailable\n");
        return;
    }
    if (need > (uint32_t)sizeof(g_snap_store)) {
        r_str("snapshot: need=");
        r_u32((unsigned)need);
        r_str(" buffer=");
        r_u32((unsigned)sizeof(g_snap_store));
        r_putc('\n');
        return;
    }
    h = (const struct sys_screen_snapshot *)g_snap_store;
    r_str("magic=0x");
    r_hex32(h->magic);
    r_str(" version=");
    r_u32(h->version);
    r_str(" cols=");
    r_u32(h->cols);
    r_str(" rows=");
    r_u32(h->rows);
    r_str(" history=");
    r_u32(h->history_rows);
    r_str(" stream=");
    r_u32(h->stream_rows);
    r_str(" cursor=");
    r_u32(h->cursor_x);
    r_putc(',');
    r_u32(h->cursor_y);
    r_str(" sb_view=");
    r_u32(h->sb_view);
    r_str(" cells=");
    r_u32(h->cell_count);
    r_putc('\n');
}

/* --- прочие отладочные команды --- */

static void cmd_help(void)
{
    r_str("delta-debug commands:\n"
          " input list|info <i>|read <i> [n]|inject <i> <type> <code> <val>\n"
          " input create <name> <type> <seat>|destroy <i>|watch <0|1>\n"
          " key <key> [mods]|type <text>|mouse [state]\n"
          " mouse move <dx> <dy>|mouse to <x> <y>|mouse click [left|right|middle]\n"
          " mouse down|up [left|right|middle]\n"
          " mousemove <dx> <dy>|mouseto <x> <y>|mouseclick [left|right|middle]\n"
          " vga|print <text>|serial <text>|echo <text>|clear\n"
          " cursor <x> <y>|cursorvis <0|1>|cell <x> <y> <cp> <fg> <bg>\n"
          " shadow <0|1>|snapshot|screen|log <text>|diag <cmd>\n"
          " sleep <ms>|pid|uptime|help\n");
}

static void cmd_screen(void)
{
    int x = 0, y = 0;
    delta_get_cursor(&x, &y);
    r_str("cols=");
    r_u32(vga_screen_cols());
    r_str(" rows=");
    r_u32(vga_screen_rows());
    r_str(" cursor=");
    r_i32(x);
    r_putc(',');
    r_i32(y);
    r_putc('\n');
}

static void cmd_log(char *p)
{
    char *text = trim_text(p);
    if (!text || !*text) {
        r_str("log: usage: log <text>\n");
        return;
    }
    if (delta_log_send("delta-debug", text) != 0)
        r_str("log: send failed\n");
    else
        r_str("ok\n");
}

static void cmd_diag(char *p)
{
    char *text = trim_text(p);
    if (!text || !*text) {
        r_str("diag: usage: diag <cmd>\n");
        return;
    }
    if (delta_shell_info(text) == 1)
        r_str("ok\n");
    else
        r_str("diag: unknown command\n");
}

static void cmd_sleep(char *p)
{
    char *tok = next_tok(&p);
    unsigned ms;
    if (!tok || !parse_u32(tok, &ms)) {
        r_str("sleep: usage: sleep <ms>\n");
        return;
    }
    delta_sleep_idle(ms);
    r_str("ok\n");
}

/* --- разбор одной команды --- */

static int execute_line(const char *input)
{
    char *p;
    char *cmd;
    unsigned n = 0;

    if (!input)
        input = "";
    while (*input && n + 1u < sizeof(g_work))
        g_work[n++] = *input++;
    g_work[n] = '\0';
    while (n > 0 && (g_work[n - 1u] == '\n' || g_work[n - 1u] == '\r' ||
                     g_work[n - 1u] == ' ' || g_work[n - 1u] == '\t'))
        g_work[--n] = '\0';

    r_reset();
    p = g_work;
    cmd = next_tok(&p);
    if (!cmd || !*cmd) {
        r_str("error: empty command (try help)\n");
        return -1;
    }

    if (dbg_ieq(cmd, "help") || dbg_eq(cmd, "?")) {
        cmd_help();
    } else if (dbg_ieq(cmd, "ping")) {
        r_str("pong\n");
    } else if (dbg_ieq(cmd, "info") || dbg_ieq(cmd, "screen") ||
               dbg_ieq(cmd, "size")) {
        cmd_screen();
    } else if (dbg_ieq(cmd, "pid")) {
        r_str("pid=");
        r_i32(delta_getpid());
        r_putc('\n');
    } else if (dbg_ieq(cmd, "uptime")) {
        r_str("uptime_ms=");
        r_u32((unsigned)delta_uptime_ms());
        r_putc('\n');
    } else if (dbg_ieq(cmd, "sleep")) {
        cmd_sleep(p);
    } else if (dbg_ieq(cmd, "input") || dbg_ieq(cmd, "in")) {
        cmd_input(p);
    } else if (dbg_ieq(cmd, "key")) {
        cmd_key(p);
    } else if (dbg_ieq(cmd, "type") || dbg_ieq(cmd, "keys")) {
        cmd_type(p);
    } else if (dbg_ieq(cmd, "mouse")) {
        cmd_mouse(p);
    } else if (dbg_ieq(cmd, "mousemove")) {
        dbg_mouse_move(p);
    } else if (dbg_ieq(cmd, "mouseto")) {
        dbg_mouse_to(p);
    } else if (dbg_ieq(cmd, "mouseclick")) {
        dbg_mouse_click(p);
    } else if (dbg_ieq(cmd, "vga") || dbg_ieq(cmd, "print")) {
        cmd_vga(p);
    } else if (dbg_ieq(cmd, "serial")) {
        cmd_serial(p);
    } else if (dbg_ieq(cmd, "echo")) {
        cmd_echo(p);
    } else if (dbg_ieq(cmd, "clear")) {
        vga_clear_screen();
    } else if (dbg_ieq(cmd, "cursor")) {
        cmd_cursor(p);
    } else if (dbg_ieq(cmd, "cursorvis")) {
        cmd_cursorvis(p);
    } else if (dbg_ieq(cmd, "cell")) {
        cmd_cell(p);
    } else if (dbg_ieq(cmd, "shadow")) {
        cmd_shadow(p);
    } else if (dbg_ieq(cmd, "snapshot")) {
        cmd_snapshot();
    } else if (dbg_ieq(cmd, "log")) {
        cmd_log(p);
    } else if (dbg_ieq(cmd, "diag") || dbg_ieq(cmd, "info-cmd")) {
        cmd_diag(p);
    } else if (dbg_ieq(cmd, "out") || dbg_ieq(cmd, "output")) {
        char *sub = next_tok(&p);
        if (!sub || dbg_ieq(sub, "vga") || dbg_ieq(sub, "print"))
            cmd_vga(p);
        else if (dbg_ieq(sub, "serial"))
            cmd_serial(p);
        else if (dbg_ieq(sub, "both") || dbg_ieq(sub, "echo"))
            cmd_echo(p);
        else if (dbg_ieq(sub, "clear"))
            vga_clear_screen();
        else
            r_str("out: unknown subcommand (vga|serial|both|clear)\n");
    } else {
        r_str("error: unknown command (try help)\n");
        return -1;
    }

    /* Служебная защита от переполнения: помечаем усечение. */
    if (g_resp_trunc && g_resp_len >= 4u) {
        g_resp[g_resp_len - 1u] = '\n';
    }
    return 0;
}

static void service_loop(void)
{
    static char cmd[DBG_LINE_CAP];
    delta_serial_print("[delta-debug] ready\n");
    for (;;) {
        int from = 0;
        int n = delta_ipc_recv_from(DELTA_DEBUG_IPC_CMD, cmd,
                                    (unsigned)sizeof(cmd) - 1u, &from);
        if (n <= 0) {
            (void)delta_ipc_wait(DELTA_DEBUG_IPC_CMD, 0u);
            continue;
        }
        if (n > (int)sizeof(cmd) - 1)
            n = (int)sizeof(cmd) - 1;
        cmd[n] = '\0';
        (void)execute_line(cmd);
        if (from > 0) {
            const char *data = g_resp_len ? g_resp : "ok\n";
            unsigned len = g_resp_len ? g_resp_len : 3u;
            (void)delta_ipc_send(from, DELTA_DEBUG_IPC_RESP, data, len);
        }
    }
}

int delta_main(unsigned drive)
{
    char args[DBG_LINE_CAP];
    unsigned n;
    (void)drive;

    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args))
        n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    if (n > 0u) {
        char *p = args;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p) {
            /* QMP transport: delta-debug qmp -> QMP-цикл поверх serial */
            if (dbg_ieq(p, "qmp")) {
                qmp_service_loop();
                return 0;
            }
            (void)execute_line(args);
            if (g_resp_len > 0u) {
                delta_vga_print(g_resp);
                delta_serial_print(g_resp);
            }
            return 0;
        }
    }
    service_loop();
    return 0;
}

/* --- dbg_qmp_* exports (вызываются из qmp.c) --- */

/* Выполняет одну CLI-команду через execute_line(); 0 при успехе, -1 при ошибке. */
int dbg_qmp_execute(const char *line)
{
    return execute_line(line);
}

const char *dbg_qmp_resp(void)
{
    return g_resp;
}

unsigned dbg_qmp_resp_len(void)
{
    return g_resp_len;
}
