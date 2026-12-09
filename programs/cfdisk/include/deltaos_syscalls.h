#ifndef DELTAOS_SYSCALLS_H
#define DELTAOS_SYSCALLS_H

typedef unsigned int u32;
typedef unsigned char u8;
typedef unsigned short u16;

/* Syscall numbers */
#define SYS_WRITE_CHARS 1
#define SYS_PUT_CELL    2
#define SYS_CLEAR_ROW   3
#define SYS_POLL_KEY    4
#define SYS_GET_COLS    5
#define SYS_PARSE_TABLE 6
#define SYS_VERIFY_TABLE 7
#define SYS_WRITE_TABLE 8
#define SYS_UPDATE_CUR 9
#define SYS_FORMAT_SIZE 10
#define SYS_FS_PROBE 11
#define SYS_GET_DRIVE 12
#define SYS_BLOCK_READ 13
#define SYS_BLOCK_WRITE 14
#define SYS_EXIT 127

/* Keyboard keys */
#define KEY_UP     0x100
#define KEY_DOWN   0x101
#define KEY_LEFT   0x102
#define KEY_RIGHT  0x103
#define KEY_HOME   0x104
#define KEY_END    0x105
#define KEY_PGUP   0x106
#define KEY_PGDN   0x107
#define KEY_INS    0x108
#define KEY_DEL    0x109
#define KEY_NONE   0
#define KEY_ESC    0x1B

/* Colors */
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

/* Part entry structure - mirrors kernel part_entry struct */
struct PartEntry {
    u32 start;
    u32 count;
    u8 type;
};

struct PartTable {
    u32 count;
    struct PartEntry entries[128];
};

/* Syscall prototypes - use inline asm */

static inline int syscall_write(const char *s, u32 fg, u32 bg)
{
    int ret;
    __asm__ volatile (
        "int $0x30"
        : "=a"(ret)
        : "a"(SYS_WRITE_CHARS), "b"((u32)s), "c"(fg), "d"(bg)
    );
    return ret;
}

static inline void syscall_put_cell(int x, int y, char c, u32 fg, u32 bg)
{
    __asm__ volatile (
        "int $0x30"
        :
        : "a"(SYS_PUT_CELL), "b"((u32)x), "c"((u32)y), "d"((u32)c)
        : "%esi", "%edi"
    );
    /* fg/bg passed in registers - need proper calling */
    /* Simplified: use separate syscall */
    (void)fg; (void)bg;
}

static inline int syscall_poll_key(void)
{
    int ret;
    __asm__ volatile (
        "int $0x30"
        : "=a"(ret)
        : "a"(SYS_POLL_KEY)
    );
    return ret;
}

static inline int syscall_get_cols(void)
{
    int ret;
    __asm__ volatile (
        "int $0x30"
        : "=a"(ret)
        : "a"(SYS_GET_COLS)
    );
    return ret;
}

static inline int syscall_parse_table(u32 drive, struct PartTable *table)
{
    int ret;
    __asm__ volatile (
        "int $0x30"
        : "=a"(ret)
        : "a"(SYS_PARSE_TABLE), "b"(drive), "c"((u32)table)
    );
    return ret;
}

static inline int syscall_verify_table(u32 drive)
{
    int ret;
    __asm__ volatile (
        "int $0x30"
        : "=a"(ret)
        : "a"(SYS_VERIFY_TABLE), "b"(drive)
    );
    return ret;
}

static inline int syscall_write_table(u32 drive)
{
    int ret;
    __asm__ volatile (
        "int $0x30"
        : "=a"(ret)
        : "a"(SYS_WRITE_TABLE), "b"(drive)
    );
    return ret;
}

static inline void syscall_update_cur(void)
{
    __asm__ volatile (
        "int $0x30"
        :
        : "a"(SYS_UPDATE_CUR)
    );
}

static inline void syscall_format_size(u32 sectors, char *buf, u32 size)
{
    __asm__ volatile (
        "int $0x30"
        :
        : "a"(SYS_FORMAT_SIZE), "b"(sectors), "c"((u32)buf), "d"(size)
    );
}

static inline int syscall_fs_probe(u32 drive, u32 lba)
{
    int ret;
    __asm__ volatile (
        "int $0x30"
        : "=a"(ret)
        : "a"(SYS_FS_PROBE), "b"(drive), "c"(lba)
    );
    return ret;
}

static inline void syscall_exit(void)
{
    __asm__ volatile (
        "int $0x30"
        :
        : "a"(SYS_EXIT)
    );
    for(;;) {}
}

#endif /* DELTAOS_SYSCALLS_H */