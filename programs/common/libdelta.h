#ifndef DELTA_LIBDELTA_H
#define DELTA_LIBDELTA_H

/* User-space shim for DeltaOS programs (shared programs/common/,
 * linked into every program built by the top-level Makefile unless
 * the program provides its own libdelta.c): exposes VGA, keyboard,
 * block-device and shell-state services on top of the int 0x80
 * syscall interface (kernel/syscall.h). The authoritative list of
 * syscall numbers is kernel/syscall.h; see Documents/PROGRAMS.md.
 * Implementations live in libdelta.c. */

#include <stdint.h>
#include <stddef.h>

#include "kernel/syscall.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/part.h"
#include "drivers/filesystem/fatfs/string.h"

/* Entry point a program must define (called by crt0.S with the
 * drive argument in EBX; return value is ignored, returning from
 * delta_main() exits via SYS_EXIT). */
int delta_main(unsigned drive);

/* Terminate the program immediately (SYS_EXIT); does not return. */
void delta_exit(void);

/* VGA colours (same values as drivers/vga.h). */
#define VGA_BLACK        0
#define VGA_BLUE         1
#define VGA_GREEN        2
#define VGA_CYAN         3
#define VGA_RED          4
#define VGA_MAGENTA      5
#define VGA_BROWN        6
#define VGA_LIGHTGRAY    7
#define VGA_WHITE        7
#define VGA_DARKGRAY     8
#define VGA_LIGHTBLUE    9
#define VGA_LIGHTGREEN   10
#define VGA_LIGHTCYAN    11
#define VGA_LIGHTRED     12
#define VGA_LIGHTMAGENTA 13
#define VGA_YELLOW       14
#define VGA_BRIGHTWHITE  15

/* Keyboard extended keys — must match drivers/input/keyboard/ps2.h. */
#define KEY_UP    0x101
#define KEY_DOWN  0x102
#define KEY_LEFT  0x103
#define KEY_RIGHT 0x104
#define KEY_HOME  0x105
#define KEY_END   0x106
#define KEY_PGUP  0x107
#define KEY_PGDN  0x108
#define KEY_INS   0x109
#define KEY_DEL   0x10A

/* Console (syscalls). vga_print/serial_print keep the kernel names. */
void vga_put_cell(int x, int y, char c, unsigned short fg_color,
                  unsigned short bg_color);
unsigned vga_screen_cols(void);
unsigned vga_screen_rows(void);
void vga_cursor_set_visibility(int visible);
void vga_clear_screen(void);
void delta_vga_print(const char *s);
void delta_serial_print(const char *s);
#define vga_print(s)    delta_vga_print(s)
#define serial_print(s) delta_serial_print(s)

/* Keyboard (syscall). Returns a ps2.h key code (ASCII for a plain
 * character, KEY_* (0x101..) for extended keys) or 0 when no key. */
int keyboard_poll_key(void);

/* Block devices and FS cache control are declared in block.h / fs.h;
 * the implementations here forward to syscalls, so binaries do not
 * link the kernel drivers. fs_invalidate_drive() is declared in
 * drivers/filesystem/fs.h in the kernel; declare it here to avoid
 * pulling kernel-only headers into the user build. */
void fs_invalidate_drive(unsigned drive);
unsigned fs_get_cur_drive(void);

/* Whole-file I/O on the shell's current volume (paths relative to the
 * shell's cwd, or "N:/..." / "NpM:/..." with an explicit prefix; see
 * Documents/PROGRAMS.md §5). fs_file_read copies up to capacity bytes
 * into buffer and stores the actual byte count in *out_len (may be NULL);
 * fs_file_write creates/truncates the file. Both return 1 on success.
 * NTFS targets are read-only and write fails. */
int fs_file_read(const char *path, void *buffer, unsigned capacity,
                 unsigned *out_len);
int fs_file_write(const char *path, const void *buffer, unsigned length);

/* Keyboard modifiers (SYS_GET_MODS). The PS/2 driver returns plain ASCII
 * for Ctrl+letter, so TUI programs read the modifier state separately to
 * implement Ctrl shortcuts (like nano's ^O/^X/^G). */
#define MOD_CTRL   1
#define MOD_SHIFT  2
#define MOD_CAPS   4
unsigned keyboard_mods(void);

/* The command-line tail passed to the program (everything after
 * "<program.elf> [device]"), e.g. "./nano.elf /notes.txt" leaves
 * "/notes.txt" here. Returned as the number of bytes written (not
 * including the NUL). */
unsigned delta_prog_args(char *buffer, unsigned capacity);
#define prog_args(buf, cap) delta_prog_args(buf, cap)

#endif /* DELTA_LIBDELTA_H */
