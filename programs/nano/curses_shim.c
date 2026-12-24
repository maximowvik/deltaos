#include "curses.h"
#include "meteorit_tui.h"
/* libdelta API declared manually: including programs/common/libdelta.h
 * would redefine KEY_UP etc. (PS/2 codes 0x101..) conflicting with the
 * ncurses KEY_* values nano expects. */
void vga_put_cell(int x, int y, char c, unsigned short fg, unsigned short bg);
unsigned vga_screen_cols(void);
void delta_set_cursor(int x, int y);
void delta_screen_save(void);
void delta_screen_restore(void);
unsigned vga_screen_rows(void);
void vga_clear_screen(void);
void vga_cursor_set_visibility(int visible);
int keyboard_poll_key(void);
unsigned keyboard_mods(void);
#define VGA_BLACK 0
#define VGA_BLUE 1
#define VGA_GREEN 2
#define VGA_CYAN 3
#define VGA_RED 4
#define VGA_MAGENTA 5
#define VGA_BROWN 6
#define VGA_LIGHTGRAY 7
#define VGA_WHITE 7
#define VGA_DARKGRAY 8
#define VGA_LIGHTBLUE 9
#define VGA_LIGHTGREEN 10
#define VGA_LIGHTCYAN 11
#define VGA_LIGHTRED 12
#define VGA_LIGHTMAGENTA 13
#define VGA_YELLOW 14
#define VGA_BRIGHTWHITE 15
#define DKEY_UP 0x101
#define DKEY_DOWN 0x102
#define DKEY_LEFT 0x103
#define DKEY_RIGHT 0x104
#define DKEY_HOME 0x105
#define DKEY_END 0x106
#define DKEY_PGUP 0x107
#define DKEY_PGDN 0x108
#define DKEY_INS 0x109
#define DKEY_DEL 0x10A
static void delay_ms(int ms) { volatile unsigned long n; long i; for(i=0;i<(long)ms*2000L;i++) n=i; (void)n; }
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>

/* ===== Global State ===== */

WINDOW *stdscr = NULL;
WINDOW *curscr = NULL;
WINDOW *newscr = NULL;
static WINDOW *input_window = NULL;

int LINES = 0;
int COLS = 0;
int COLORS = 0;
int COLOR_PAIRS = 0;

chtype acs_map[128] = {
    ['l'] = ACS_ULCORNER, ['k'] = ACS_URCORNER, ['m'] = ACS_LLCORNER, ['j'] = ACS_LRCORNER,
    ['q'] = ACS_HLINE, ['x'] = ACS_VLINE, ['w'] = ACS_TTEE, ['u'] = ACS_BTEE,
    ['t'] = ACS_LTEE, ['v'] = ACS_RTEE, ['n'] = ACS_PLUS, ['o'] = ACS_BULLET,
};

/* ===== Low-level VGA helpers ===== */

static inline void draw_cell(int x, int y, chtype ch) {
    unsigned short attr = 0;
    unsigned short fg = VGA_LIGHTGRAY;
    unsigned short bg = VGA_BLACK;

    /* Extract color pair from attributes */
    short pair = PAIR_NUMBER(ch);
    if (pair != 0) {
        /* For now, hardcode color pairs - could be extended with init_pair tracking */
        switch (pair) {
            case 1: fg = VGA_BLACK; bg = VGA_WHITE; break;      /* status bars - reverse */
            case 2: fg = VGA_WHITE; bg = VGA_BLUE; break;       /* title bar */
            case 3: fg = VGA_YELLOW; bg = VGA_BLACK; break;     /* shortcuts */
            case 4: fg = VGA_RED; bg = VGA_BLACK; break;        /* error */
            case 5: fg = VGA_GREEN; bg = VGA_BLACK; break;      /* success */
            case 6: fg = VGA_CYAN; bg = VGA_BLACK; break;       /* info */
            case 7: fg = VGA_MAGENTA; bg = VGA_BLACK; break;
            default: fg = VGA_LIGHTGRAY; bg = VGA_BLACK; break;
        }
    }

    /* Handle A_REVERSE */
    if (ch & A_REVERSE) {
        unsigned short tmp = fg;
        fg = bg;
        bg = tmp;
    }

    /* Handle A_BOLD -> bright */
    if (ch & A_BOLD) {
        if (fg < 8) fg += 8;  /* bright variant */
    }

    /* Handle A_DIM */
    if (ch & A_DIM) {
        if (fg >= 8) fg -= 8;
    }

    char c = (char)(ch & A_CHARTEXT);
    if (meteorit_tui_active())
        meteorit_tui_put_cell(x, y, c, (unsigned short)fg,
                              (unsigned short)bg);
    else
        vga_put_cell(x, y, c, fg, bg);
}

/* ===== Window allocation ===== */

static WINDOW *win_alloc(int nlines, int ncols, int begy, int begx) {
    WINDOW *win = malloc(sizeof(WINDOW));
    if (!win) return NULL;

    win->maxy = nlines;
    win->maxx = ncols;
    win->begy = begy;
    win->begx = begx;
    win->cury = 0;
    win->curx = 0;
    win->attr = A_NORMAL;
    win->bkgd_ch = ' ' | A_NORMAL;
    win->timeout_ms = -1;
    win->keypad_flag = TRUE;
    win->scroll_flag = FALSE;
    win->clear_flag = FALSE;

    size_t cells = (size_t)nlines * (size_t)ncols;
    win->cells = calloc(cells, sizeof(chtype));
    if (!win->cells) {
        free(win);
        return NULL;
    }

    /* Initialize with background */
    for (size_t i = 0; i < cells; i++) {
        win->cells[i] = win->bkgd_ch;
    }

    return win;
}

static void win_free(WINDOW *win) {
    if (win) {
        free(win->cells);
        free(win);
    }
}

/* ===== ncurses API Implementation ===== */

WINDOW *initscr(void) {
    (void)meteorit_tui_init_terminal("DeltaOS Terminal - nano", 0u, 0u);
    if (meteorit_tui_active()) {
        LINES = meteorit_tui_rows();
        COLS = meteorit_tui_cols();
    } else {
        /* Get screen dimensions from VGA driver via syscalls */
        LINES = (int)vga_screen_rows();
        COLS = (int)vga_screen_cols();
    }

    if (LINES <= 0) LINES = 25;
    if (COLS <= 0) COLS = 80;

    COLORS = 16;
    COLOR_PAIRS = 64;

    stdscr = win_alloc(LINES, COLS, 0, 0);
    input_window = stdscr;
    curscr = win_alloc(LINES, COLS, 0, 0);
    newscr = win_alloc(LINES, COLS, 0, 0);

    if (meteorit_tui_active()) {
        meteorit_tui_clear();
        meteorit_tui_present();
    } else {
        /* Save the shell screen so it can be restored on exit, then clear. */
        delta_screen_save();
        vga_clear_screen();
    }

    return stdscr;
}

int endwin(void) {
    /* Put the shell screen that was visible before initscr() back. */
    if (meteorit_tui_active()) {
        meteorit_tui_set_cursor(0, 0, 0);
        meteorit_tui_present();
    } else {
        delta_screen_restore();
    }
    win_free(stdscr);
    win_free(curscr);
    win_free(newscr);
    stdscr = curscr = newscr = NULL;
    return OK;
}

int isendwin(void) {
    return (stdscr == NULL) ? TRUE : FALSE;
}

int raw(void) {
    /* No-op for DeltaOS - we poll keyboard directly */
    return OK;
}

int noraw(void) { return OK; }
int cbreak(void) { return OK; }
int nocbreak(void) { return OK; }
int noecho(void) { return OK; }
int echo(void) { return OK; }
int nonl(void) { return OK; }
int nl(void) { return OK; }
int intrflush(WINDOW *win, bool bf) { return OK; }

int keypad(WINDOW *win, bool bf) {
    if (win) win->keypad_flag = bf;
    return OK;
}

int meta(WINDOW *win, bool bf) { return OK; }

int nodelay(WINDOW *win, bool bf) {
    if (win) win->timeout_ms = bf ? 0 : -1;
    return OK;
}

int timeout(int delay) {
    if (stdscr) stdscr->timeout_ms = delay;
    return OK;
}

int wtimeout(WINDOW *win, int delay) {
    if (win) win->timeout_ms = delay;
    return OK;
}

int halfdelay(int tenths) {
    if (stdscr) stdscr->timeout_ms = tenths * 100;
    return OK;
}

int typeahead(int fd) { return OK; }

static int cursor_visible = 1;

int curs_set(int visibility) {
    int prev = cursor_visible;
    cursor_visible = (visibility != 0);
    if (meteorit_tui_active()) {
        meteorit_tui_cursor_visibility(cursor_visible);
    } else {
        if (cursor_visible && input_window)
            delta_set_cursor(input_window->begx + input_window->curx,
                             input_window->begy + input_window->cury);
        vga_cursor_set_visibility(visibility != 0);
    }
    return prev;
}

int start_color(void) { return OK; }

int init_pair(short pair, short fg, short bg) {
    /* Color pairs are handled at draw time via PAIR_NUMBER extraction */
    return OK;
}

int init_color(short color, short r, short g, short b) { return OK; }
int has_colors(void) { return TRUE; }
int can_change_color(void) { return FALSE; }
int use_default_colors(void) { return OK; }
int assume_default_colors(int fg, int bg) { return OK; }

WINDOW *newwin(int nlines, int ncols, int begin_y, int begin_x) {
    if (nlines == 0) nlines = LINES - begin_y;
    if (ncols == 0) ncols = COLS - begin_x;
    return win_alloc(nlines, ncols, begin_y, begin_x);
}

int delwin(WINDOW *win) {
    if (win && win != stdscr && win != curscr && win != newscr) {
        win_free(win);
    }
    return OK;
}

WINDOW *dupwin(WINDOW *win) {
    if (!win) return NULL;
    WINDOW *newwin = win_alloc(win->maxy, win->maxx, win->begy, win->begx);
    if (!newwin) return NULL;
    memcpy(newwin->cells, win->cells, win->maxy * win->maxx * sizeof(chtype));
    newwin->attr = win->attr;
    newwin->bkgd_ch = win->bkgd_ch;
    newwin->cury = win->cury;
    newwin->curx = win->curx;
    return newwin;
}

int mvwin(WINDOW *win, int y, int x) {
    if (!win) return ERR;
    win->begy = y;
    win->begx = x;
    return OK;
}

int wresize(WINDOW *win, int nlines, int ncols) {
    if (!win || nlines < 1 || ncols < 1) return ERR;
    if (nlines == win->maxy && ncols == win->maxx) return OK;

    size_t new_cells = (size_t)nlines * (size_t)ncols;
    chtype *newbuf = calloc(new_cells, sizeof(chtype));
    if (!newbuf) return ERR;

    int copy_y = win->maxy < nlines ? win->maxy : nlines;
    int copy_x = win->maxx < ncols ? win->maxx : ncols;
    for (int y = 0; y < nlines; y++) {
        for (int x = 0; x < ncols; x++) {
            if (y < copy_y && x < copy_x)
                newbuf[y * ncols + x] = win->cells[y * win->maxx + x];
            else
                newbuf[y * ncols + x] = win->bkgd_ch;
        }
    }

    free(win->cells);
    win->cells = newbuf;
    win->maxy = nlines;
    win->maxx = ncols;
    if (win->cury >= nlines) win->cury = nlines - 1;
    if (win->curx >= ncols) win->curx = ncols - 1;
    return OK;
}

/* ===== Drawing Operations ===== */

static inline void win_flush_cell(WINDOW *win, int y, int x) {
    if (y < 0 || y >= win->maxy || x < 0 || x >= win->maxx) return;
    int phys_y = win->begy + y;
    int phys_x = win->begx + x;
    if (phys_y >= 0 && phys_y < LINES && phys_x >= 0 && phys_x < COLS) {
        draw_cell(phys_x, phys_y, win->cells[y * win->maxx + x]);
    }
}

int werase(WINDOW *win) {
    if (!win) return ERR;
    for (int y = 0; y < win->maxy; y++) {
        for (int x = 0; x < win->maxx; x++) {
            win->cells[y * win->maxx + x] = win->bkgd_ch;
        }
    }
    win->cury = win->curx = 0;
    return OK;
}

int wclear(WINDOW *win) {
    if (!win) return ERR;
    werase(win);
    win->clear_flag = TRUE;
    return OK;
}

int clearok(WINDOW *win, bool bf) {
    if (win) win->clear_flag = bf;
    return OK;
}

int wbkgd(WINDOW *win, const chtype ch) {
    if (!win) return ERR;
    win->bkgd_ch = ch;
    return OK;
}

chtype wbkgdset(WINDOW *win, const chtype ch) {
    if (!win) return 0;
    chtype old = win->bkgd_ch;
    win->bkgd_ch = ch;
    return old;
}

int wclrtobot(WINDOW *win) {
    if (!win) return ERR;
    for (int y = win->cury; y < win->maxy; y++) {
        for (int x = (y == win->cury ? win->curx : 0); x < win->maxx; x++) {
            win->cells[y * win->maxx + x] = win->bkgd_ch;
            win_flush_cell(win, y, x);
        }
    }
    return OK;
}

int wclrtoeol(WINDOW *win) {
    if (!win) return ERR;
    for (int x = win->curx; x < win->maxx; x++) {
        win->cells[win->cury * win->maxx + x] = win->bkgd_ch;
        /* nano updates lines incrementally without a full refresh, so a
         * cleared cell must be redrawn immediately (backspace/delete). */
        win_flush_cell(win, win->cury, x);
    }
    return OK;
}

int wmove(WINDOW *win, int y, int x) {
    if (!win) return ERR;
    if (y < 0 || y >= win->maxy || x < 0 || x >= win->maxx) return ERR;
    win->cury = y;
    win->curx = x;
    /* nano positions the hardware cursor with wmove() before reading a
     * key (place_the_cursor); the kernel cursor must follow it. */
    if (meteorit_tui_active()) {
        meteorit_tui_set_cursor(win->begx + x, win->begy + y,
                                cursor_visible);
    } else if (win == input_window && cursor_visible) {
        delta_set_cursor(win->begx + x, win->begy + y);
    }
    return OK;
}

int wscrl(WINDOW *win, int n) {
    if (!win || n == 0) return OK;
    if (n > 0) {
        /* Scroll up */
        for (int y = 0; y < win->maxy - n; y++) {
            memcpy(&win->cells[y * win->maxx], &win->cells[(y + n) * win->maxx], win->maxx * sizeof(chtype));
        }
        for (int y = win->maxy - n; y < win->maxy; y++) {
            for (int x = 0; x < win->maxx; x++) {
                win->cells[y * win->maxx + x] = win->bkgd_ch;
            }
        }
    } else {
        /* Scroll down */
        n = -n;
        for (int y = win->maxy - 1; y >= n; y--) {
            memcpy(&win->cells[y * win->maxx], &win->cells[(y - n) * win->maxx], win->maxx * sizeof(chtype));
        }
        for (int y = 0; y < n; y++) {
            for (int x = 0; x < win->maxx; x++) {
                win->cells[y * win->maxx + x] = win->bkgd_ch;
            }
        }
    }
    return OK;
}

int scroll(WINDOW *win) {
    return wscrl(win, 1);
}

int scrollok(WINDOW *win, bool bf) {
    if (win) win->scroll_flag = bf;
    return OK;
}

int idlok(WINDOW *win, bool bf) { return OK; }
int immedok(WINDOW *win, bool bf) { return OK; }
int leaveok(WINDOW *win, bool bf) { return OK; }
int syncok(WINDOW *win, bool bf) { return OK; }

/* ===== Output Operations ===== */

int waddch(WINDOW *win, const chtype ch) {
    if (!win) return ERR;
    if ((ch & A_CHARTEXT) == '\n') { win->curx = 0; win->cury++; return OK; }
    if ((ch & A_CHARTEXT) == '\r') { win->curx = 0; return OK; }
    if ((ch & A_CHARTEXT) == '\b') { if (win->curx > 0) win->curx--; return OK; }
    if ((ch & A_CHARTEXT) == '\t') { win->curx = (win->curx + 8) & ~7; return OK; }
    if (win->cury >= win->maxy) {
        if (win->scroll_flag) {
            wscrl(win, 1);
            win->cury = win->maxy - 1;
        } else {
            return ERR;
        }
    }
    if (win->curx >= win->maxx) {
        win->curx = 0;
        win->cury++;
        if (win->cury >= win->maxy) {
            if (win->scroll_flag) {
                wscrl(win, 1);
                win->cury = win->maxy - 1;
            } else {
                return ERR;
            }
        }
    }
    chtype full_ch = (ch & A_CHARTEXT) | (win->attr & ~A_CHARTEXT);
    win->cells[win->cury * win->maxx + win->curx] = full_ch;
    win_flush_cell(win, win->cury, win->curx);
    win->curx++;
    return OK;
}

int waddstr(WINDOW *win, const char *str) {
    if (!win || !str) return ERR;
    while (*str) {
        waddch(win, (chtype)*str);
        str++;
    }
    return OK;
}

int waddnstr(WINDOW *win, const char *str, int n) {
    if (!win || !str) return ERR;
    for (int i = 0; i < n && str[i]; i++) {
        waddch(win, (chtype)str[i]);
    }
    return OK;
}

int wprintw(WINDOW *win, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return waddnstr(win, buf, len);
}

int mvprintw(int y, int x, const char *fmt, ...) {
    if (move(y, x) == ERR) return ERR;
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    int len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return waddnstr(stdscr, buf, len);
}

int mvwprintw(WINDOW *win, int y, int x, const char *fmt, ...) {
    if (wmove(win, y, x) == ERR) return ERR;
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    int len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return waddnstr(win, buf, len);
}

int printw(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    int len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return waddnstr(stdscr, buf, len);
}

/* ===== Input Operations ===== */

static int delta_key_to_ncurses(int key, unsigned mods) {
    int ctrl = (mods & 1u) != 0; /* MOD_CTRL */
    if (ctrl) {
        if ((key >= 'a' && key <= 'z') || (key >= 'A' && key <= 'Z')) {
            int lk = key | 32;
            return lk - 'a' + 1;
        }
        if (key == '[') return 27;       /* Ctrl-[ = ESC */
        if (key == '\\') return 28;      /* Ctrl-\ */
        if (key == ']') return 29;       /* Ctrl-] */
        if (key == '^') return 30;       /* Ctrl-^ */
        if (key == '_') return 31;       /* Ctrl-_ */
        if (key == ' ') return 0;        /* Ctrl-Space */
    }
    switch (key) {
        case 0x08: return KEY_BACKSPACE;
        case 0x09: return '\t';
        case 0x0A: return KEY_ENTER; /* prompts and editing both bind Enter */
        case 0x0D: return KEY_ENTER;
        case 0x1B: return 27;
        case 0x7F: return KEY_BACKSPACE;
        case DKEY_UP: return KEY_UP;
        case DKEY_DOWN: return KEY_DOWN;
        case DKEY_LEFT: return KEY_LEFT;
        case DKEY_RIGHT: return KEY_RIGHT;
        case DKEY_HOME: return KEY_HOME;
        case DKEY_END: return KEY_END;
        case DKEY_PGUP: return KEY_PPAGE;
        case DKEY_PGDN: return KEY_NPAGE;
        case DKEY_INS: return KEY_IC;
        case DKEY_DEL: return KEY_DC;
    }
    if (key >= 32 && key <= 126) return key;
    return ERR;
}

int wgetch(WINDOW *win) {
    if (!win) win = stdscr;
    if (!win) return ERR;
    input_window = win;

    while (1) {
        int keycode = meteorit_tui_active() ? meteorit_tui_poll_key()
                                             : keyboard_poll_key();
        int mods = meteorit_tui_active() ? (int)meteorit_tui_mods()
                                         : (int)keyboard_mods();

        if (keycode != 0) {
            int nc_key = delta_key_to_ncurses(keycode, mods);
            if (nc_key != ERR) {
                return nc_key;
            }
        }

        /* Handle timeout */
        if (win->timeout_ms == 0) {
            return ERR;  /* Non-blocking */
        } else if (win->timeout_ms > 0) {
            /* Timed wait - simplify by polling with small delay */
            delay_ms(win->timeout_ms > 50 ? 50 : win->timeout_ms);
            /* timed mode: one poll then ERR approximates a timeout */
            return ERR;
        }
        /* Blocking: wait for key */
        delay_ms(5);
    }
}

int getch(void) { return wgetch(stdscr); }

int ungetch(int ch) {
    /* Not implemented - nano doesn't seem to use it heavily in tiny mode */
    return ERR;
}

int wgetnstr(WINDOW *win, char *str, int n) {
    if (!win || !str || n <= 0) return ERR;
    int i = 0;
    while (i < n - 1) {
        int ch = wgetch(win);
        if (ch == ERR || ch == '\n' || ch == KEY_ENTER) break;
        if (ch == KEY_BACKSPACE || ch == 0x08 || ch == 0x7F) {
            if (i > 0) {
                i--;
                /* Visual feedback */
                wmove(win, win->cury, win->curx - 1);
                waddch(win, ' ');
                wmove(win, win->cury, win->curx - 1);
            }
        } else if (ch >= 32 && ch <= 126) {
            str[i++] = (char)ch;
            waddch(win, ch);
        }
    }
    str[i] = '\0';
    return i > 0 ? OK : ERR;
}

int getnstr(char *str, int n) { return wgetnstr(stdscr, str, n); }

int wgetstr(WINDOW *win, char *str) {
    return wgetnstr(win, str, 1024);
}

/* ===== Refresh Operations ===== */

int wnoutrefresh(WINDOW *win) {
    if (!win) return ERR;

    /* Flush all cells in window to physical screen */
    for (int y = 0; y < win->maxy; y++) {
        for (int x = 0; x < win->maxx; x++) {
            win_flush_cell(win, y, x);
        }
    }

    return OK;
}

int wrefresh(WINDOW *win) {
    wnoutrefresh(win);
    if (meteorit_tui_active())
        meteorit_tui_present();
    return OK;
}

int refresh(void) { return wrefresh(stdscr); }

int doupdate(void) {
    if (meteorit_tui_active())
        meteorit_tui_present();
    return OK;
}

int wredrawln(WINDOW *win, int beg_line, int num_lines) {
    if (!win) return ERR;
    for (int y = beg_line; y < beg_line + num_lines && y < win->maxy; y++) {
        for (int x = 0; x < win->maxx; x++) {
            win_flush_cell(win, y, x);
        }
    }
    if (meteorit_tui_active())
        meteorit_tui_present();
    return OK;
}

int redrawln(int beg_line, int num_lines) {
    return wredrawln(stdscr, beg_line, num_lines);
}

int wtouchln(WINDOW *win, int y, int n, int changed) { return OK; }
int touchline(WINDOW *win, int y, int n) { return OK; }
int untouchwin(WINDOW *win) { return OK; }
bool istouched(WINDOW *win) { return FALSE; }
bool iswintouched(WINDOW *win) { return FALSE; }
int touched(WINDOW *win) { return 0; }

/* ===== Attribute Operations ===== */

int wattron(WINDOW *win, attr_t attrs) {
    if (!win) return ERR;
    win->attr |= attrs;
    return OK;
}

int wattroff(WINDOW *win, attr_t attrs) {
    if (!win) return ERR;
    win->attr &= ~attrs;
    return OK;
}

int wattrset(WINDOW *win, attr_t attrs) {
    if (!win) return ERR;
    win->attr = attrs;
    return OK;
}

int wstandout(WINDOW *win) { return wattron(win, A_STANDOUT); }
int wstandend(WINDOW *win) { return wattroff(win, A_STANDOUT); }

int wattr_get(WINDOW *win, attr_t *attrs, short *pair, void *opts) {
    if (win && attrs) *attrs = win->attr;
    if (pair) *pair = PAIR_NUMBER(win->attr);
    return OK;
}

int wattr_on(WINDOW *win, attr_t attrs, void *opts) { return wattron(win, attrs); }
int wattr_off(WINDOW *win, attr_t attrs, void *opts) { return wattroff(win, attrs); }

/* ===== Misc ===== */

int beep(void) { return OK; }
int flash(void) { return OK; }

int napms(int ms) {
    if (ms > 0) delay_ms(ms);
    return OK;
}

const char *keyname(int key) {
    static char buf[32];
    if (key >= 32 && key <= 126) {
        buf[0] = (char)key;
        buf[1] = '\0';
        return buf;
    }
    switch (key) {
        case KEY_UP: return "KEY_UP";
        case KEY_DOWN: return "KEY_DOWN";
        case KEY_LEFT: return "KEY_LEFT";
        case KEY_RIGHT: return "KEY_RIGHT";
        case KEY_HOME: return "KEY_HOME";
        case KEY_END: return "KEY_END";
        case KEY_PPAGE: return "KEY_PPAGE";
        case KEY_NPAGE: return "KEY_NPAGE";
        case KEY_IC: return "KEY_IC";
        case KEY_DC: return "KEY_DC";
        case KEY_BACKSPACE: return "KEY_BACKSPACE";
        case KEY_ENTER: return "KEY_ENTER";
        case 27: return "^[";
        default:
            snprintf(buf, sizeof(buf), "0x%02X", key);
            return buf;
    }
}

int set_escdelay(int ms) { return OK; }
int define_key(const char *str, int keycode) { return OK; }
bool key_defined(const char *str) { return FALSE; }
int resizeterm(int lines, int cols) {
    if (lines < 1 || cols < 1) return ERR;
    if (lines == LINES && cols == COLS) return OK;
    if (!stdscr || !curscr || !newscr) {
        LINES = lines;
        COLS = cols;
        return OK;
    }
    if (wresize(stdscr, lines, cols) == ERR) return ERR;
    if (wresize(curscr, lines, cols) == ERR) return ERR;
    if (wresize(newscr, lines, cols) == ERR) return ERR;
    LINES = lines;
    COLS = cols;
    return OK;
}