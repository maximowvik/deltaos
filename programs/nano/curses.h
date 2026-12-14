#ifndef DELTA_NANO_CURSES_H
#define DELTA_NANO_CURSES_H
/* Minimal ncurses-compatible API for DeltaOS: windows are cell buffers
 * flushed to the VGA text screen (libdelta SYS_PUT_CELL); input comes
 * from the PS/2 keyboard poll plus SYS_GET_MODS for Ctrl+letter. */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h> /* ncurses.h pulls in stdio.h upstream; nano relies on FILE via this */

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#define OK 0
#define ERR (-1)

typedef uint32_t chtype;
typedef uint32_t attr_t;

#define A_NORMAL      0u
#define A_STANDOUT    (1u << 16)
#define A_UNDERLINE   (1u << 17)
#define A_REVERSE     (1u << 18)
#define A_BLINK       (1u << 19)
#define A_DIM         (1u << 20)
#define A_BOLD        (1u << 21)
#define A_ALTCHARSET  (1u << 22)
#define A_ITALIC      (1u << 23)
#define A_CHARTEXT    0xffu
#define COLOR_PAIR(n) ((chtype)(((n) & 0xffu) << 8))
#define PAIR_NUMBER(a) (int)(((a) >> 8) & 0xffu)

#define COLOR_BLACK   0
#define COLOR_RED     1
#define COLOR_GREEN   2
#define COLOR_YELLOW  3
#define COLOR_BLUE    4
#define COLOR_MAGENTA 5
#define COLOR_CYAN    6
#define COLOR_WHITE   7

typedef struct WINDOW {
    int maxy, maxx;          /* rows, cols */
    int begy, begx;          /* origin on the physical screen */
    int cury, curx;          /* cursor inside the window */
    chtype *cells;           /* maxy*maxx cells (char | attr) */
    chtype attr;             /* current writing attributes */
    chtype bkgd_ch;          /* background cell (space | attr) */
    int timeout_ms;          /* -1 blocking, 0 nodelay, >0 timed */
    int keypad_flag;
    int scroll_flag;
    int clear_flag;
} WINDOW;

extern WINDOW *stdscr;
extern WINDOW *curscr;
extern WINDOW *newscr;
extern int LINES, COLS, COLORS, COLOR_PAIRS;

#define KEY_CODE_YES 0400
#define KEY_MIN      0401
#define KEY_BREAK    0401
#define KEY_SRESET   0530
#define KEY_DOWN     0402
#define KEY_UP       0403
#define KEY_LEFT     0404
#define KEY_RIGHT    0405
#define KEY_HOME     0406
#define KEY_BACKSPACE 0407
#define KEY_F0       0410
#define KEY_F(n)     (KEY_F0 + (n))
#define KEY_DL       0510
#define KEY_IL       0511
#define KEY_DC       0512
#define KEY_IC       0513
#define KEY_EIC      0514
#define KEY_EOS      0516
#define KEY_EOL      0516
#define KEY_SF       0520
#define KEY_SR       0521
#define KEY_NPAGE    0522
#define KEY_PPAGE    0523
#define KEY_STAB     0524
#define KEY_CTAB     0525
#define KEY_CATAB    0526
#define KEY_ENTER    0527
#define KEY_PRINT    0532
#define KEY_LL       0533
#define KEY_A1       0534
#define KEY_A3       0535
#define KEY_B2       0536
#define KEY_C1       0537
#define KEY_C3       0540
#define KEY_BTAB     0541
#define KEY_BEG      0542
#define KEY_CANCEL   0543
#define KEY_CLOSE    0544
#define KEY_COMMAND  0545
#define KEY_COPY     0546
#define KEY_CREATE   0547
#define KEY_END      0550
#define KEY_EXIT     0551
#define KEY_FIND     0552
#define KEY_HELP     0553
#define KEY_MARK     0554
#define KEY_MESSAGE  0555
#define KEY_MOVE     0556
#define KEY_NEXT     0557
#define KEY_OPEN     0560
#define KEY_OPTIONS  0561
#define KEY_PREVIOUS 0562
#define KEY_REDO     0563
#define KEY_REFERENCE 0564
#define KEY_REFRESH  0565
#define KEY_REPLACE  0566
#define KEY_RESTART  0567
#define KEY_RESUME   0570
#define KEY_SAVE     0571
#define KEY_SBEG     0572
#define KEY_SCANCEL  0573
#define KEY_SCOMMAND 0574
#define KEY_SCOPY    0575
#define KEY_SCREATE  0576
#define KEY_SDC      0577
#define KEY_SDL      0600
#define KEY_SELECT   0601
#define KEY_SEND     0602
#define KEY_SEOL     0603
#define KEY_SEXIT    0604
#define KEY_SFIND    0605
#define KEY_SHELP    0606
#define KEY_SHOME    0607
#define KEY_SIC      0610
#define KEY_SLEFT    0611
#define KEY_SMESSAGE 0612
#define KEY_SMOVE    0613
#define KEY_SNEXT    0614
#define KEY_SOPTIONS 0615
#define KEY_SPREVIOUS 0616
#define KEY_SPRINT   0617
#define KEY_SREDO    0620
#define KEY_SREPLACE 0621
#define KEY_SRIGHT   0622
#define KEY_SRSUME   0623
#define KEY_SSAVE    0624
#define KEY_SSUSPEND 0625
#define KEY_SUNDO    0626
#define KEY_SUSPEND  0627
#define KEY_UNDO     0630
#define KEY_MOUSE    0631
#define KEY_RESIZE   0632
#define KEY_MAX      0777

/* Alternate character set corners etc. (only ASCII fallbacks needed). */
#define ACS_ULCORNER  ((chtype)'+' | A_ALTCHARSET)
#define ACS_URCORNER  ((chtype)'+' | A_ALTCHARSET)
#define ACS_LLCORNER  ((chtype)'+' | A_ALTCHARSET)
#define ACS_LRCORNER  ((chtype)'+' | A_ALTCHARSET)
#define ACS_HLINE     ((chtype)'-' | A_ALTCHARSET)
#define ACS_VLINE     ((chtype)'|' | A_ALTCHARSET)
#define ACS_TTEE      ((chtype)'+' | A_ALTCHARSET)
#define ACS_BTEE      ((chtype)'+' | A_ALTCHARSET)
#define ACS_LTEE      ((chtype)'+' | A_ALTCHARSET)
#define ACS_RTEE      ((chtype)'+' | A_ALTCHARSET)
#define ACS_PLUS      ((chtype)'+' | A_ALTCHARSET)
#define ACS_BULLET    ((chtype)'*' | A_ALTCHARSET)
#define ACS_BLOCK     ((chtype)'#' | A_ALTCHARSET)
#define ACS_S1        ((chtype)'-' | A_ALTCHARSET)
#define ACS_S3        ((chtype)'-' | A_ALTCHARSET)
#define ACS_S7        ((chtype)'-' | A_ALTCHARSET)
#define ACS_S9        ((chtype)'-' | A_ALTCHARSET)
#define ACS_LARROW    ((chtype)'<' | A_ALTCHARSET)
#define ACS_RARROW    ((chtype)'>' | A_ALTCHARSET)
#define ACS_UARROW    ((chtype)'^' | A_ALTCHARSET)
#define ACS_DARROW    ((chtype)'v' | A_ALTCHARSET)
#define ACS_DEGREE    ((chtype)'o' | A_ALTCHARSET)
#define ACS_BOARD     ((chtype)'#' | A_ALTCHARSET)
#define ACS_CKBOARD   ((chtype)'#' | A_ALTCHARSET)
#define ACS_DIAMOND   ((chtype)'*' | A_ALTCHARSET)
#define ACS_EQ        ((chtype)'=' | A_ALTCHARSET)
#define ACS_GE        ((chtype)'>' | A_ALTCHARSET)
#define ACS_LE        ((chtype)'<' | A_ALTCHARSET)
#define ACS_NE        ((chtype)'#' | A_ALTCHARSET)
#define ACS_PI        ((chtype)'*' | A_ALTCHARSET)
#define ACS_PLMINUS   ((chtype)'-' | A_ALTCHARSET)
#define ACS_STERLING  ((chtype)'L' | A_ALTCHARSET)
extern chtype acs_map[128];

WINDOW *initscr(void);
int endwin(void);
int isendwin(void);
int raw(void);
int noraw(void);
int cbreak(void);
int nocbreak(void);
int noecho(void);
int echo(void);
int nonl(void);
int nl(void);
int intrflush(WINDOW *win, bool bf);
int keypad(WINDOW *win, bool bf);
int meta(WINDOW *win, bool bf);
int nodelay(WINDOW *win, bool bf);
int timeout(int delay);
int wtimeout(WINDOW *win, int delay);
int halfdelay(int tenths);
int typeahead(int fd);

int curs_set(int visibility);
int start_color(void);
int init_pair(short pair, short fg, short bg);
int init_color(short color, short r, short g, short b);
int has_colors(void);
int can_change_color(void);
int use_default_colors(void);
int assume_default_colors(int fg, int bg);

WINDOW *newwin(int nlines, int ncols, int begin_y, int begin_x);
int delwin(WINDOW *win);
WINDOW *dupwin(WINDOW *win);
int mvwin(WINDOW *win, int y, int x);
int wresize(WINDOW *win, int nlines, int ncols);

int werase(WINDOW *win);
int wclear(WINDOW *win);
int clearok(WINDOW *win, bool bf);
int wbkgd(WINDOW *win, const chtype ch);
chtype wbkgdset(WINDOW *win, const chtype ch);
int wclrtobot(WINDOW *win);
int wclrtoeol(WINDOW *win);
int wmove(WINDOW *win, int y, int x);
int wscrl(WINDOW *win, int n);
int scroll(WINDOW *win);
int scrollok(WINDOW *win, bool bf);
int idlok(WINDOW *win, bool bf);
int immedok(WINDOW *win, bool bf);
int leaveok(WINDOW *win, bool bf);
int syncok(WINDOW *win, bool bf);

int waddch(WINDOW *win, const chtype ch);
int waddstr(WINDOW *win, const char *str);
int waddnstr(WINDOW *win, const char *str, int n);
int wprintw(WINDOW *win, const char *fmt, ...);
int mvprintw(int y, int x, const char *fmt, ...);
int mvwprintw(WINDOW *win, int y, int x, const char *fmt, ...);
int printw(const char *fmt, ...);

int wgetch(WINDOW *win);
int getch(void);
int ungetch(int ch);
int wgetnstr(WINDOW *win, char *str, int n);
int getnstr(char *str, int n);

int wnoutrefresh(WINDOW *win);
int wrefresh(WINDOW *win);
int refresh(void);
int doupdate(void);
int wredrawln(WINDOW *win, int beg_line, int num_lines);
int redrawln(int beg_line, int num_lines);
int wtouchln(WINDOW *win, int y, int n, int changed);
int touchline(WINDOW *win, int y, int n);
int untouchwin(WINDOW *win);
bool istouched(WINDOW *win);
bool iswintouched(WINDOW *win);
int touched(WINDOW *win);

int wattron(WINDOW *win, attr_t attrs);
int wattroff(WINDOW *win, attr_t attrs);
int wattrset(WINDOW *win, attr_t attrs);
int wstandout(WINDOW *win);
int wstandend(WINDOW *win);
int wattr_get(WINDOW *win, attr_t *attrs, short *pair, void *opts);
int wattr_on(WINDOW *win, attr_t attrs, void *opts);
int wattr_off(WINDOW *win, attr_t attrs, void *opts);

int beep(void);
int flash(void);
int napms(int ms);
const char *keyname(int key);
int set_escdelay(int ms);
int define_key(const char *str, int keycode);
bool key_defined(const char *str);
int resizeterm(int lines, int cols);

#define getmaxyx(win, y, x) do { (y) = (win)->maxy; (x) = (win)->maxx; } while (0)
#define getbegyx(win, y, x) do { (y) = (win)->begy; (x) = (win)->begx; } while (0)
#define getparyx(win, y, x) getbegyx(win, y, x)
#define getyx(win, y, x) do { (y) = (win)->cury; (x) = (win)->curx; } while (0)
#define getmaxy(win) ((win)->maxy)
#define getmaxx(win) ((win)->maxx)
#define getbkgd(win) ((win)->bkgd_ch)

#define move(y, x) wmove(stdscr, y, x)
#define clear() wclear(stdscr)
#define erase() werase(stdscr)
#define clrtoeol() wclrtoeol(stdscr)
#define clrtobot() wclrtobot(stdscr)
#define addch(ch) waddch(stdscr, ch)
#define addstr(str) waddstr(stdscr, str)
#define addnstr(str, n) waddnstr(stdscr, str, n)
#define mvaddch(y, x, ch) (move(y, x) == ERR ? ERR : waddch(stdscr, ch))
#define mvwaddch(win, y, x, ch) (wmove(win, y, x) == ERR ? ERR : waddch(win, ch))
#define mvaddstr(y, x, str) (move(y, x) == ERR ? ERR : waddstr(stdscr, str))
#define mvwaddstr(win, y, x, str) (wmove(win, y, x) == ERR ? ERR : waddstr(win, str))
#define mvaddnstr(y, x, str, n) (move(y, x) == ERR ? ERR : waddnstr(stdscr, str, n))
#define mvwaddnstr(win, y, x, str, n) (wmove(win, y, x) == ERR ? ERR : waddnstr(win, str, n))
#define attron(a) wattron(stdscr, a)
#define attroff(a) wattroff(stdscr, a)
#define attrset(a) wattrset(stdscr, a)
#define standout() wstandout(stdscr)
#define standend() wstandend(stdscr)
int wgetstr(WINDOW *win, char *str);
#define getstr(str) wgetstr(stdscr, str)
#define mvgetstr(y, x, str) (move(y, x) == ERR ? ERR : wgetstr(stdscr, str))
#define mvwgetstr(win, y, x, str) (wmove(win, y, x) == ERR ? ERR : wgetstr(win, str))
#endif
