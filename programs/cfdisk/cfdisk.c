/* cfdisk for DeltaOS — user-space partition editor
 * Ported from kernel/cfdisk.c (native re-implementation of util-linux cfdisk)
 * Uses syscall interface to kernel for: VGA, keyboard, block I/O, FS probe */

#include <stdint.h>
#include <stddef.h>

/* Syscall numbers (int 0x80) */
#define SYS_WRITE      1
#define SYS_PUT_CELL   2
#define SYS_CLEAR_ROW  3
#define SYS_POLL_KEY   4
#define SYS_GET_COLS   5
#define SYS_PARSE_TABLE 6
#define SYS_VERIFY_TABLE 7
#define SYS_WRITE_TABLE 8
#define SYS_UPDATE_CUR 9
#define SYS_FORMAT_SIZE 10
#define SYS_FS_PROBE   11
#define SYS_GET_DRIVE  12
#define SYS_BLOCK_READ 13
#define SYS_BLOCK_WRITE 14
#define SYS_EXIT       127

/* VGA colors */
#define VGA_BLACK 0
#define VGA_BLUE 1
#define VGA_GREEN 2
#define VGA_CYAN 3
#define VGA_RED 4
#define VGA_MAGENTA 5
#define VGA_BROWN 6
#define VGA_LIGHTGRAY 7
#define VGA_DARKGRAY 8
#define VGA_LIGHTBLUE 9
#define VGA_LIGHTGREEN 10
#define VGA_LIGHTCYAN 11
#define VGA_LIGHTRED 12
#define VGA_LIGHTMAGENTA 13
#define VGA_YELLOW 14
#define VGA_WHITE 15

#define FG VGA_LIGHTGRAY
#define BG VGA_BLUE

/* Keys */
#define KEY_UP    0x100
#define KEY_DOWN  0x101
#define KEY_LEFT  0x102
#define KEY_RIGHT 0x103
#define KEY_HOME  0x104
#define KEY_END   0x105
#define KEY_PGUP  0x106
#define KEY_PGDN  0x107
#define KEY_INS   0x108
#define KEY_DEL   0x109
#define KEY_TAB   0x09
#define KEY_ENTER 0x0D
#define KEY_ESC   0x1B
#define KEY_NONE  0

/* Screen constants */
#define SCR_ROWS 25
#define SCR_COLS 80

/* Shadow framebuffer */
static char scr_ch[SCR_ROWS][SCR_COLS];
static uint16_t scr_fg[SCR_ROWS][SCR_COLS];
static uint16_t scr_bg[SCR_ROWS][SCR_COLS];
static char shown_ch[SCR_ROWS][SCR_COLS];
static uint16_t shown_fg[SCR_ROWS][SCR_COLS];
static uint16_t shown_bg[SCR_ROWS][SCR_COLS];
static int shown_valid = 0;
static int scr_cols = 80;

/* Syscall wrappers */
static inline int sys_write(const char *s, int fg, int bg)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_WRITE), "b"((uint32_t)s), "c"(fg), "d"(bg)
    );
    return ret;
}

static inline int sys_put_cell(int x, int y, char c, int fg, int bg)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_PUT_CELL), "b"((uint32_t)x), "c"((uint32_t)y),
          "d"((uint32_t)c), "S"(fg), "D"(bg)
    );
    return ret;
}

static inline int sys_poll_key(void)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_POLL_KEY)
    );
    return ret;
}

static inline int sys_get_cols(void)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_GET_COLS)
    );
    return ret;
}

static inline int sys_parse_table(uint32_t drive, void *table)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_PARSE_TABLE), "b"(drive), "c"((uint32_t)table)
    );
    return ret;
}

static inline int sys_verify_table(uint32_t drive)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_VERIFY_TABLE), "b"(drive)
    );
    return ret;
}

static inline int sys_write_table(uint32_t drive)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_WRITE_TABLE), "b"(drive)
    );
    return ret;
}

static inline void sys_update_cur(void)
{
    __asm__ volatile (
        "int $0x80"
        :
        : "a"(SYS_UPDATE_CUR)
    );
}

static inline void sys_format_size(uint32_t sectors, char *buf, uint32_t size)
{
    __asm__ volatile (
        "int $0x80"
        :
        : "a"(SYS_FORMAT_SIZE), "b"(sectors), "c"((uint32_t)buf), "d"(size)
    );
}

static inline int sys_fs_probe(uint32_t drive, uint32_t lba)
{
    int ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(SYS_FS_PROBE), "b"(drive), "c"(lba)
    );
    return ret;
}

static inline void sys_exit(void)
{
    __asm__ volatile (
        "int $0x80"
        :
        : "a"(SYS_EXIT)
    );
    for(;;) {}
}

/* String utilities */
static size_t str_len(const char *s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void str_cpy(char *dst, const char *src) {
    while ((*dst++ = *src++) != '\0') {}
}

static void str_cat(char *dst, const char *src) {
    while (*dst) ++dst;
    str_cpy(dst, src);
}

static int str_cmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (unsigned char)*a - (unsigned char)*b;
}

static void append_uint(char *buf, size_t sz, size_t *len, uint32_t v)
{
    char tmp[16];
    size_t n = 0;
    if (v == 0) tmp[n++] = '0';
    else {
        while (v) { tmp[n++] = '0' + (v % 10); v /= 10; }
    }
    while (n && *len + 1 < sz) { buf[(*len)++] = tmp[--n]; }
    buf[*len] = '\0';
}

/* Shadow framebuffer helpers */
static void put_text(int x, int y, const char *text, uint16_t fg, uint16_t bg)
{
    int i;
    if (y < 0 || y >= SCR_ROWS) return;
    for (i = 0; text[i] && x + i >= 0 && x + i < scr_cols; ++i) {
        scr_ch[y][x + i] = text[i];
        scr_fg[y][x + i] = fg;
        scr_bg[y][x + i] = bg;
    }
}

static void clear_row(int y)
{
    int x;
    if (y < 0 || y >= SCR_ROWS) return;
    for (x = 0; x < scr_cols; ++x) {
        scr_ch[y][x] = ' ';
        scr_fg[y][x] = FG;
        scr_bg[y][x] = BG;
    }
}

static void fill_screen(void)
{
    int y;
    for (y = 1; y < SCR_ROWS; ++y) clear_row(y);
}

static void screen_present(void)
{
    int x, y;
    for (y = 1; y < SCR_ROWS; ++y) {
        for (x = 0; x < scr_cols; ++x) {
            if (!shown_valid ||
                scr_ch[y][x] != shown_ch[y][x] ||
                scr_fg[y][x] != shown_fg[y][x] ||
                scr_bg[y][x] != shown_bg[y][x]) {
                sys_put_cell(x, y, scr_ch[y][x], scr_fg[y][x], scr_bg[y][x]);
                shown_ch[y][x] = scr_ch[y][x];
                shown_fg[y][x] = scr_fg[y][x];
                shown_bg[y][x] = scr_bg[y][x];
            }
        }
    }
    shown_valid = 1;
}

/* Program entry point */
int main(int argc, char *argv[])
{
    /* For now, just display a placeholder */
    scr_cols = sys_get_cols();
    if (scr_cols <= 0) scr_cols = 80;

    fill_screen();
    put_text(2, 1, "DeltaOS cfdisk (user-space)", FG, BG);
    put_text(2, 3, "This is a placeholder. Full cdfisk TUI will be ported here.", FG, BG);
    put_text(2, 5, "Press any key to exit...", FG, BG);
    screen_present();

    while (sys_poll_key() == KEY_NONE) {}

    sys_exit();
    return 0;
}