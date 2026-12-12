/* hello — minimal DeltaOS user program and build example.
 *
 * Shows the whole contract a program needs (see Documents/PROGRAMS.md):
 * define delta_main(), use the libdelta shim from programs/common/,
 * return from delta_main() (or call delta_exit()) to go back to the
 * shell. No extra_sources.txt is needed: the top-level Makefile
 * discovers the C sources in programs/hello/, links the common crt0/libdelta/
 * string objects and puts the result in programs/hello.elf, which
 * is then copied to /programs/hello.elf on the FAT32 disk image.
 *
 * Run in DeltaOS:  cd programs  then  ./hello.elf [drive|letter]
 * (e.g. ./hello.elf 1 or ./hello.elf C). Press Enter or ESC to exit.
 */
#include "libdelta.h"

/* Tiny unsigned-to-decimal helper (there is no printf in DeltaOS). */
static void print_u32(unsigned v)
{
    char buf[16];
    unsigned n = 0;
    if (!v) { vga_print("0"); return; }
    while (v) { buf[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) { char c = buf[--n]; char s[2] = { c, '\0' }; vga_print(s); }
}

int delta_main(unsigned drive)
{
    char model[48];
    unsigned cols = vga_screen_cols();
    unsigned rows = vga_screen_rows();

    vga_print("Hello from DeltaOS user space!\n");
    vga_print("drive argument = ");
    print_u32(drive);
    if (block_present(drive)) {
        block_model(drive, model, sizeof(model));
        vga_print(" (");
        vga_print(model);
        vga_print(", ");
        print_u32(block_sector_count(drive));
        vga_print(" sectors)");
    } else {
        vga_print(" (no such drive)");
    }
    vga_print("\nscreen = ");
    print_u32(cols);
    vga_print("x");
    print_u32(rows);
    vga_print("\npress Enter or ESC to exit...\n");
    serial_print("hello: exiting on key press\n");

    for (;;) {
        int key = keyboard_poll_key();
        if (key == '\n' || key == '\r' || key == 27 /* ESC */)
            break;
    }
    return 0; /* crt0 turns this into SYS_EXIT */
}
