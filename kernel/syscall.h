#ifndef DELTA_SYSCALL_H
#define DELTA_SYSCALL_H

/* System-call interface between the kernel and user ELF programs
 * (the ELF programs in programs/, loaded by kernel/elf.c). Invocation: int $0x80 with
 * the call number in EAX and arguments in EBX, ECX, EDX, ESI, EDI;
 * the result comes back in EAX. The kernel is still a single flat
 * ring-0 image (no paging), so pointers pass straight through.
 *
 * This header is shared: the kernel implements the calls in
 * kernel/syscall.c and user programs include it via the libdelta shim.
 * Keep the numbers in sync here only. */

#define SYS_EXIT                1  /* terminate the program, return to shell */
#define SYS_PUT_CELL            2  /* (x, y, char, fg, bg) */
#define SYS_SCREEN_COLS         3  /* -> visible console columns */
#define SYS_SCREEN_ROWS         4  /* -> visible console rows */
#define SYS_POLL_KEY            5  /* -> key code (ps2.h) or 0 */
#define SYS_CLEAR_SCREEN        6
#define SYS_CURSOR_VISIBILITY   7  /* (visible) */
#define SYS_WRITE_STRING        8  /* (const char *) VGA console output */
#define SYS_WRITE_SERIAL        9  /* (const char *) COM1 output */
#define SYS_BLOCK_READ          10 /* (drive, lba, buffer) -> 1 ok */
#define SYS_BLOCK_WRITE         11 /* (drive, lba, buffer) -> 1 ok */
#define SYS_BLOCK_PRESENT       12 /* (drive) -> 1 present */
#define SYS_BLOCK_SECTOR_COUNT  13 /* (drive) -> sectors, 0 absent */
#define SYS_BLOCK_MODEL         14 /* (drive, buffer, capacity) */
#define SYS_FS_INVALIDATE       15 /* (drive) drop cached FS state */
#define SYS_GET_CUR_DRIVE       16 /* -> shell's current physical drive */
#define SYS_DRIVE_FOR_LETTER    17 /* (letter) -> slot or -1 */
#define SYS_BLOCK_LETTER        18 /* (drive) -> 'A'..'Z' or 0 */
#define SYS_FILE_READ           19 /* (path, buffer, capacity, *out_len) -> 1 ok */
#define SYS_FILE_WRITE          20 /* (path, buffer, length) -> 1 ok */
#define SYS_GET_MODS            21 /* -> keyboard modifier flags (MOD_*) */
#define SYS_GET_ARGS            22 /* (buffer, capacity) -> copies arg string */

#define MOD_CTRL   1
#define MOD_SHIFT  2
#define MOD_CAPS   4

#ifndef __ASSEMBLER__
#include <stdint.h>

/* Saved registers at the int 0x80 entry, in stack order (pushal).
 * syscall_dispatch() reads arguments from arg1..arg5 and writes the
 * result into eax. */
struct syscall_regs {
    uint32_t edi;
    uint32_t esi;
    uint32_t ebp;
    uint32_t esp; /* pushal's saved ESP (unused) */
    uint32_t ebx;
    uint32_t edx;
    uint32_t ecx;
    uint32_t eax;
};

/* Install the (single) IDT gate for int 0x80. Called once from main()
 * before the shell starts; interrupts stay disabled otherwise, the
 * vector is only taken by the explicit int instruction. */
void syscall_init(void);

/* Common handler invoked by the asm stub in kernel/syscall_asm.S. */
void syscall_dispatch(struct syscall_regs *regs);

#endif /* !__ASSEMBLER__ */

#endif /* DELTA_SYSCALL_H */
