/* nano — a GNU nano style text editor for DeltaOS user space.
 *
 * A faithful re-implementation of the classic nano text-mode interface
 * (see www.nano-editor.org) for the DeltaOS console: editable buffer,
 * title bar, two shortcut rows (^G ^O ^R ^W ^Y ^V ^K ^U ^C ^X ...),
 * status line and prompt dialogs. Written from scratch to run as a DeltaOS
 * ELF program through libdelta (int 0x80), see Documents/PROGRAMS.md.
 *
 * Files are handled as whole reads/writes via SYS_FILE_READ / SYS_FILE_WRITE
 * (libdelta fs_file_read/fs_file_write) on the shell's current volume, so
 * paths are shell-relative or prefixed "N:/..." / "NpM:/...". Ctrl+letter
 * shortcuts are detected with the keyboard modifier state (SYS_GET_MODS)
 * because the PS/2 driver returns plain ASCII for Ctrl+letter.
 *
 * DeltaOS hands a program only a drive number, so there is no argv: start
 * with an empty buffer, Read File (^R) to open, Write Out (^O) to save,
 * Exit (^X). See the in-editor help (^G).
 */
#include "libdelta.h"

/* ---- document model -----------------------------------------------------
 * The whole document is one flat byte buffer `data[]` (bytes include '\n'
 * separators, exactly like the file on disk). `lstart[k]` caches the offset
 * where line k begins and is recomputed by a scan of `data` after each edit,
 * so a line can grow or shrink in place without breaking other lines. */
#define MAX_TEXT  (56u * 1024u)
#define MAX_LINES 4000
#define PROMPT_CAP 128

static unsigned char data[MAX_TEXT];
static unsigned      dsize;
static unsigned      lstart[MAX_LINES];
static unsigned      nlines;

static unsigned char cutbuf[MAX_TEXT];
static unsigned      cutsize;

/* ---- colours ------------------------------------------------------------ */
#define TITLE_FG VGA_BLACK
#define TITLE_BG VGA_LIGHTCYAN
#define TEXT_FG  VGA_LIGHTGRAY
#define TEXT_BG  VGA_BLUE
#define SHORT_FG VGA_BLACK
#define SHORT_BG VGA_WHITE

/* ---- screen state ------------------------------------------------------- */
static unsigned rows, cols;   /* visible screen */
static unsigned edit_rows;    /* logical rows between title and status */

/* ---- file state --------------------------------------------------------- */
static char filename[PROMPT_CAP]; /* current file, "" = New Buffer */
static int  file_dirty;           /* unsaved changes */
static int  file_exists;          /* file present on disk (not brand-new) */

/* ---- cursor / view ------------------------------------------------------ */
static unsigned cur_line;     /* 0-based logical line */
static unsigned cur_col;      /* 0-based column within the line */
static unsigned top;          /* first visible logical line */
static unsigned scroll;       /* column offset of the current line */

static void rebuild_lines(void)
{
    unsigned n = 0, i;
    lstart[n++] = 0;
    for (i = 0; i < dsize; ++i)
        if (data[i] == '\n' && n < MAX_LINES)
            lstart[n++] = i + 1;
    if (!n) lstart[n++] = 0;
    nlines = n;
}

static unsigned line_len(unsigned l)
{
    unsigned start = lstart[l];
    unsigned end = (l + 1 < nlines) ? lstart[l + 1] : dsize;
    if (end && data[end - 1] == '\n') --end;
    return end - start;
}

static unsigned cursor_off(void)
{
    unsigned start = lstart[cur_line];
    unsigned len = line_len(cur_line);
    unsigned c = cur_col;
    if (c > len) c = len;
    return start + c;
}

/* ---- drawing ------------------------------------------------------------ */

static void cell(unsigned x, unsigned y, char c, unsigned short fg,
                 unsigned short bg)
{
    if (x < cols && y < rows)
        vga_put_cell((int)x, (int)y, c, fg, bg);
}

static void blit(unsigned x, unsigned y, const char *s, unsigned len,
                 unsigned short fg, unsigned short bg)
{
    unsigned i;
    for (i = 0; i < len; ++i) {
        char c = s[i];
        if (c == '\t') c = ' ';
        cell(x + i, y, c, fg, bg);
    }
}

static void clear_rows(unsigned y0, unsigned count, unsigned short fg,
                       unsigned short bg)
{
    unsigned x, y;
    for (y = y0; y < y0 + count && y < rows; ++y)
        for (x = 0; x < cols; ++x)
            cell(x, y, ' ', fg, bg);
}

static const char *u2s(unsigned v)
{
    static char b[12];
    unsigned n = 0, i, j;
    if (!v) { b[0] = '0'; b[1] = 0; return b; }
    while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
    b[n] = 0;
    for (i = 0, j = n - 1; i < j; ++i, --j) { char t = b[i]; b[i] = b[j]; b[j] = t; }
    return b;
}

/* Ensure the cursor is inside the editable region and its column is visible. */
static void upkeep(void)
{
    unsigned len = line_len(cur_line);
    if (cur_col > len) cur_col = len;
    if (cur_line < top) top = cur_line;
    else if (cur_line >= top + edit_rows) top = cur_line - edit_rows + 1;
    if (cur_col < scroll) scroll = cur_col;
    else if (cur_col >= scroll + cols) scroll = cur_col - cols + 1;
    if (scroll > cur_col) scroll = cur_col;
}

static void draw_title(void)
{
    char db[80];
    unsigned n = 0, i;
    static const char *ver = "GNU nano 9.3";
    /* title bar: "GNU nano 9.3" on the left, filename centred, like nano */
    for (i = 0; ver[i] && n + 1 < sizeof(db); ++i) db[n++] = ver[i];
    while (n < cols) db[n++] = ' ';
    {
        /* centre the filename */
        const char *name = filename[0] ? filename : "New Buffer";
        unsigned ln = 0;
        while (name[ln]) ++ln;
        if (ln < cols) {
            unsigned start = (cols - ln) / 2;
            for (i = 0; i < ln && start + i < cols; ++i)
                db[start + i] = name[i];
        }
    }
    clear_rows(0, 1, TITLE_FG, TITLE_BG);
    blit(0, 0, db, n < cols ? n : cols, TITLE_FG, TITLE_BG);
}

/* Refresh just the title bar (after the filename changes). */
static void redraw_title(void) { draw_title(); }

static void draw_edit(void)
{
    unsigned r;
    for (r = 0; r < edit_rows; ++r) {
        unsigned li = top + r, x;
        if (li >= nlines) { clear_rows(1 + r, 1, TEXT_FG, TEXT_BG); continue; }
        for (x = 0; x < cols; ++x) {
            unsigned idx = scroll + x;
            unsigned char ch = (idx < line_len(li)) ? data[lstart[li] + idx] : ' ';
            cell(x, 1 + r, (char)ch, TEXT_FG, TEXT_BG);
        }
    }
}

/* Shortcut bar, flowing "KEY label" entries across the two bottom rows,
 * like GNU nano wraps its shortcut list. Entries are standard ASCII only
 * (the DeltaOS VGA font has no Cyrillic; labels stay English). */
struct sc { const char *k; const char *l; };

static const struct sc sc_list[] = {
    { "^G", "Get Help" },     { "^X", "Exit" },
    { "^O", "WriteOut" },     { "^R", "Read File" },
    { "^W", "Where Is" },     { "^Y", "Replace" },
    { "^K", "Cut Text" },     { "^U", "Uncut Text" },
    { "^T", "To Spell" },     { "^J", "Justify" },
    { "^C", "Cur Pos" },      { "^_", "To Line" },
    { 0, 0 }
};

/* Render the shortcut list, wrapping onto `row` and `row`+1. */
static void draw_shortcuts(unsigned row)
{
    char a[80], b[80];
    unsigned na = 0, nb = 0, i;
    int second = 0;
    a[na++] = ' ';
    for (i = 0; sc_list[i].k; ++i) {
        const char *k = sc_list[i].k, *l = sc_list[i].l;
        char tmp[80];
        unsigned tn = 0;
        while (*k && tn + 1 < sizeof(tmp)) tmp[tn++] = *k++;
        tmp[tn++] = ' ';
        while (*l && tn + 1 < sizeof(tmp)) {
            char c = *l;
            tmp[tn++] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
            ++l;
        }
        if (tn < sizeof(tmp)) tmp[tn++] = ' ';
        /* does it fit on the current line? */
        if (!second && na + tn <= cols) {
            unsigned j;
            for (j = 0; j < tn && na < sizeof(a); ++j) a[na++] = tmp[j];
        } else {
            second = 1;
            if (nb + tn > cols) break;        /* drop overflow entries */
            {
                unsigned j;
                for (j = 0; j < tn && nb < sizeof(b); ++j) b[nb++] = tmp[j];
            }
        }
    }
    while (na < cols) a[na++] = ' ';
    a[na] = 0;
    clear_rows(row, 1, SHORT_FG, SHORT_BG);
    blit(0, row, a, na < cols ? na : cols, SHORT_FG, SHORT_BG);
    while (nb < cols) b[nb++] = ' ';
    b[nb] = 0;
    clear_rows(row + 1, 1, SHORT_FG, SHORT_BG);
    blit(0, row + 1, b, nb < cols ? nb : cols, SHORT_FG, SHORT_BG);
}

static void draw_status(const char *msg)
{
    char line[96];
    unsigned n = 0, i;
    if (msg && *msg) {
        for (i = 0; msg[i] && n + 1 < sizeof(line) && n < cols; ++i)
            line[n++] = msg[i];
    }
    /* otherwise the status row stays blank (like real nano between
     * messages); the version/filename live in the title bar. */
    while (n < cols) line[n++] = ' ';
    clear_rows(rows - 3, 1, SHORT_FG, SHORT_BG);
    blit(0, rows - 3, line, n < cols ? n : cols, SHORT_FG, SHORT_BG);
}

static void screen(void)
{
    draw_title();
    draw_edit();
    draw_status(0);
    draw_shortcuts(rows - 2);      /* renders rows-2 and rows-1 */

    upkeep();
    /* soft cursor: bright cell at the cursor */
    {
        unsigned cx = cur_col - scroll;
        unsigned cy = 1 + (cur_line - top);
        unsigned char ch = (cx < line_len(cur_line))
            ? data[lstart[cur_line] + cx] : ' ';
        if (cx < cols && cy < edit_rows)
            cell(cx, cy, (char)ch, VGA_LIGHTCYAN, TEXT_BG);
    }
}

/* ---- editing ------------------------------------------------------------ */

static int insert_bytes(unsigned pos, const unsigned char *src, unsigned len)
{
    if (dsize + len > MAX_TEXT) return 0;
    if (pos > dsize) pos = dsize;
    memmove(data + pos + len, data + pos, dsize - pos);
    memcpy(data + pos, src, len);
    dsize += len;
    file_dirty = 1;
    rebuild_lines();
    return 1;
}

static void delete_bytes(unsigned pos, unsigned len)
{
    if (pos + len > dsize) len = dsize - pos;
    if (!len) return;
    memmove(data + pos, data + pos + len, dsize - (pos + len));
    dsize -= len;
    file_dirty = 1;
    rebuild_lines();
}

static void move_to_eol(void) { cur_col = line_len(cur_line); }

static void insert_char(char c)
{
    unsigned pos = cursor_off();
    unsigned char b = (unsigned char)c;
    if (c == '\n') {
        if (!insert_bytes(pos, &b, 1)) return;
        if (++cur_line >= nlines) cur_line = nlines ? nlines - 1 : 0;
        cur_col = 0;
    } else {
        if (!insert_bytes(pos, &b, 1)) return;
        ++cur_col;
    }
}

static void do_backspace(void)
{
    unsigned pos = cursor_off();
    if (!pos) return;
    delete_bytes(pos - 1, 1);
    if (cur_col > 0) {
        --cur_col;
    } else if (cur_line > 0) {
        --cur_line;
        move_to_eol();
    }
}

static void do_delete(void)
{
    unsigned pos = cursor_off();
    if (pos >= dsize) return;
    delete_bytes(pos, 1);
}

static void cut_line(void)
{
    unsigned start = lstart[cur_line];
    unsigned len;
    if (cur_line + 1 < nlines) len = lstart[cur_line + 1] - start;
    else len = dsize - start;
    cutsize = len;
    if (cutsize > sizeof(cutbuf)) cutsize = sizeof(cutbuf);
    memcpy(cutbuf, data + start, cutsize);
    delete_bytes(start, cutsize);
    if (cur_line >= nlines && nlines) cur_line = nlines - 1;
    cur_col = 0;
}

static void uncut(void)
{
    unsigned pos = lstart[cur_line], l;
    if (!cutsize) return;
    if (!insert_bytes(pos, cutbuf, cutsize)) return;
    pos += cutsize;
    for (l = 0; l + 1 < nlines && lstart[l + 1] <= pos; ++l) { }
    cur_line = l;
    cur_col = pos - lstart[l];
}

static int find_str(const char *needle, unsigned start_off)
{
    unsigned n = 0;
    char first;
    unsigned i;
    while (needle[n]) ++n;
    if (!n) return -1;
    first = needle[0];
    for (i = start_off; i + n <= dsize; ++i) {
        unsigned k;
        if (data[i] != (unsigned char)first) continue;
        for (k = 1; k < n; ++k)
            if (data[i + k] != (unsigned char)needle[k]) break;
        if (k == n) return (int)i;
    }
    return -1;
}

/* ---- prompt input ------------------------------------------------------- */

static int prompt(const char *label, const char *deflt, char *out,
                  unsigned cap)
{
    char buf[PROMPT_CAP];
    unsigned len = 0, i;
    if (deflt)
        for (; deflt[len] && len + 1 < sizeof(buf); ++len) buf[len] = deflt[len];
    buf[len] = 0;
    for (;;) {
        char line[PROMPT_CAP + 24];
        unsigned n = 0;
        for (i = 0; label[i] && n + 2 < sizeof(line) && n < cols; ++i)
            line[n++] = label[i];
        for (i = 0; buf[i] && n + 2 < sizeof(line) && n < cols; ++i)
            line[n++] = buf[i];
        if (n < cols) line[n++] = '_';
        for (; n < cols; ++n) line[n] = ' ';
        clear_rows(rows - 3, 1, SHORT_FG, SHORT_BG);
        blit(0, rows - 3, line, n < cols ? n : cols, SHORT_FG, SHORT_BG);

        {
            int key = keyboard_poll_key();
            if (!key) continue;
            if (key == 27) return 0;
            if (key == '\n' || key == '\r') {
                if (!buf[0] && deflt)
                    for (i = 0; deflt[i] && i + 1 < cap; ++i) out[i] = deflt[i], out[i + 1] = 0;
                else
                    for (i = 0; buf[i] && i + 1 < cap; ++i) out[i] = buf[i], out[i + 1] = 0;
                return 1;
            }
            if (key == '\b' || key == 127 || key == KEY_DEL) {
                if (len) buf[--len] = 0;
            } else if (key >= 32 && key < 127 && len + 1 < sizeof(buf)) {
                buf[len++] = (char)key;
                buf[len] = 0;
            }
        }
    }
}

/* ---- file ops ----------------------------------------------------------- */

static int load_doc(const char *path)
{
    unsigned raw_len = 0;
    unsigned i;
    dsize = 0;
    file_dirty = 0;
    if (!path || !*path) {
        filename[0] = '\0';
        file_exists = 0;
        rebuild_lines();
        return 1;
    }
    for (i = 0; path[i]; ++i)
        if (i + 1 < sizeof(filename)) filename[i] = path[i];
    filename[i < sizeof(filename) ? i : sizeof(filename) - 1] = '\0';
    if (!fs_file_read(path, data, sizeof(data), &raw_len)) {
        /* file not present: start an empty new buffer for it */
        file_exists = 0;
        rebuild_lines();
        return 1;
    }
    dsize = raw_len;
    file_exists = 1;
    rebuild_lines();
    return 1;
}

static int save_doc(const char *path)
{
    unsigned i;
    if (!path || !*path) return 0;
    if (!fs_file_write(path, data, dsize)) return 0;
    for (i = 0; path[i]; ++i)
        if (i + 1 < sizeof(filename)) filename[i] = path[i];
    filename[i < sizeof(filename) ? i : sizeof(filename) - 1] = '\0';
    file_exists = 1;
    file_dirty = 0;
    return 1;
}

/* ---- help --------------------------------------------------------------- */

static void show_help(void)
{
    static const char *const hl[] = {
        "  GNU nano 8.2  (DeltaOS port)",
        "",
        "  Cursor movement              Editing",
        "   ^B  Backward char   ^P  Prev line    ^F  Forward char   ^N  Next line",
        "   ^A  Start of line   ^E  End of line",
        "   ^Y  Previous page   ^V  Next page",
        "",
        "  Shortcut bar",
        "   ^G  Get Help    ^O  WriteOut    ^R  Read File    ^W  Where Is",
        "   ^Y  Prev Page   ^V  Next Page   ^K  Cut Text    ^U  Uncut Text",
        "   ^C  Cur Pos     ^X  Exit        ^\\ Replace     ^T  To Spell",
        "",
        "  This DeltaOS port holds the whole file in memory.",
        "  Read File (^R) opens by name, Write Out (^O) saves.",
        "",
        "  Paths are shell-relative or prefixed N:/ (drive/partition).",
        "  Ctrl shortcuts need the modifier state (SYS_GET_MODS /",
        "  libdelta keyboard_mods), because the PS/2 driver returns",
        "  plain ASCII for Ctrl+letter.",
        "",
        "",
        "                Press Enter to return to the editor."
    };
    const unsigned n = sizeof(hl) / sizeof(hl[0]);
    unsigned i;
    vga_clear_screen();
    for (i = 0; i < n && i < rows; ++i) {
        const char *s = hl[i];
        unsigned l = 0;
        while (s[l] && l < cols) ++l;
        blit(0, i, s, l, TEXT_FG, TEXT_BG);
    }
    for (;;) {
        int k = keyboard_poll_key();
        if (k == '\n' || k == '\r' || k == 27) break;
    }
    screen();
}

static void cur_pos(void)
{
    char db[40];
    unsigned n = 0, i;
    static const char *p = "line ";
    const char *cs = u2s(cur_line + 1);
    const char *cc = u2s(cur_col + 1);
    for (i = 0; p[i]; ++i) db[n++] = p[i];
    for (i = 0; cs[i]; ++i) db[n++] = cs[i];
    db[n++] = '/'; db[n++] = ' ';
    db[n++] = 'c'; db[n++] = 'o'; db[n++] = 'l'; db[n++] = ' ';
    for (i = 0; cc[i]; ++i) db[n++] = cc[i];
    db[n] = 0;
    draw_status(db);
}

/* ---- editor main -------------------------------------------------------- */

static void nano(void)
{
    char arg[PROMPT_CAP];
    unsigned an, i;
    cur_line = 0; cur_col = 0; top = 0; scroll = 0;
    dsize = 0; file_dirty = 0; filename[0] = 0; file_exists = 0;
    rebuild_lines();

    rows = vga_screen_rows();
    cols = vga_screen_cols();
    if (rows < 6) rows = 6;
    if (cols > 80) cols = 80;
    if (cols < 20) cols = 20;
    edit_rows = rows - 4;   /* rows minus title (1) + status (1) + 2 shortcut rows */

    /* Open the file named on the command line, if any. */
    an = prog_args(arg, sizeof(arg));
    (void)an;
    for (i = 0; arg[i] && arg[i] != ' ' && arg[i] != '\t'; ++i) /* first word */ ;
    arg[i] = 0;
    if (arg[0])
        load_doc(arg);   /* opens existing file, or starts a new buffer for it */

    vga_cursor_set_visibility(0);
    screen();

    for (;;) {
        int key;
        unsigned mods;
        int ctrl;

        key = keyboard_poll_key();
        if (!key) { vga_cursor_set_visibility(0); continue; }
        mods = keyboard_mods();
        ctrl = (mods & MOD_CTRL) != 0;

        if (ctrl && (key == 'g' || key == 'G')) {
            show_help();
        } else if (ctrl && (key == 'x' || key == 'X')) {
            break;
        } else if (ctrl && (key == 'c' || key == 'C')) {
            cur_pos();
        } else if (ctrl && (key == 'l' || key == 'L')) {
            screen();
        } else if (ctrl && (key == 'w' || key == 'W')) {
            char q[PROMPT_CAP] = "";
            if (prompt("Search: ", 0, q, sizeof(q))) {
                int off = find_str(q, cursor_off());
                if (off >= 0) {
                    unsigned l;
                    for (l = 0; l + 1 < nlines && lstart[l + 1] <= (unsigned)off; ++l) { }
                    cur_line = l;
                    cur_col = (unsigned)off - lstart[l];
                    screen();
                } else {
                    draw_status("Not found");
                }
            } else {
                screen();
            }
        } else if (ctrl && (key == 'o' || key == 'O')) {
            char name[PROMPT_CAP];
            unsigned i;
            for (i = 0; filename[i] && i + 1 < sizeof(name); ++i) name[i] = filename[i];
            name[i] = 0;
            if (prompt("Write File: ", name, name, sizeof(name))) {
                draw_status(save_doc(name) ? "Saved" : "Write failed");
                redraw_title();
            } else {
                screen();
            }
        } else if (ctrl && (key == 'r' || key == 'R')) {
            char name[PROMPT_CAP] = "";
            if (prompt("Read File: ", name, name, sizeof(name))) {
                if (load_doc(name)) { cur_line = 0; cur_col = 0; redraw_title(); screen(); }
                else draw_status("Can't read file");
            } else {
                screen();
            }
        } else if (ctrl && (key == 'k' || key == 'K')) {
            cut_line();
        } else if (ctrl && (key == 'u' || key == 'U')) {
            uncut();
        } else if (ctrl && (key == 'y' || key == 'Y')) {
            cur_line = (cur_line > edit_rows) ? cur_line - edit_rows : 0;
        } else if (ctrl && (key == 'v' || key == 'V')) {
            cur_line += edit_rows;
            if (cur_line >= nlines) cur_line = nlines ? nlines - 1 : 0;
        } else if (ctrl && (key == 'a' || key == 'A')) {
            cur_col = 0;
        } else if (ctrl && (key == 'e' || key == 'E')) {
            move_to_eol();
        } else if (key == '\b' || key == 127) {
            do_backspace();
        } else if (key == KEY_DEL) {
            do_delete();
        } else if (key == KEY_UP || (ctrl && (key == 'p' || key == 'P'))) {
            if (cur_line) --cur_line;
        } else if (key == KEY_DOWN || (ctrl && (key == 'n' || key == 'N'))) {
            if (cur_line + 1 < nlines) ++cur_line;
        } else if (key == KEY_LEFT || (ctrl && (key == 'b' || key == 'B'))) {
            if (cur_col) --cur_col;
            else if (cur_line) { --cur_line; move_to_eol(); }
        } else if (key == KEY_RIGHT || (ctrl && (key == 'f' || key == 'F'))) {
            if (cur_col < line_len(cur_line)) ++cur_col;
            else if (cur_line + 1 < nlines) { ++cur_line; cur_col = 0; }
        } else if (key == KEY_HOME) {
            cur_col = 0;
        } else if (key == KEY_END) {
            move_to_eol();
        } else if (key == KEY_PGUP) {
            cur_line = (cur_line > edit_rows) ? cur_line - edit_rows : 0;
        } else if (key == KEY_PGDN) {
            cur_line += edit_rows;
            if (cur_line >= nlines) cur_line = nlines ? nlines - 1 : 0;
        } else if (key == '\n' || key == '\r') {
            insert_char('\n');
        } else if (key >= 32 && key < 127) {
            insert_char((char)key);
        }
        upkeep();
        draw_edit();
    }

    vga_cursor_set_visibility(1);
    vga_clear_screen();
    blit(0, 0, "Edited with GNU nano (DeltaOS port).", 38, TEXT_FG, TEXT_BG);
}

int delta_main(unsigned drive)
{
    (void)drive;
    nano();
    return 0;
}