/* crt1.c — DeltaOS CRT для musl.
 * Загрузчик DeltaOS передаёт drive в RDI (см. programs/common/crt0.S).
 * Строим минимальный argv/envp/auxv (без Linux-стека) и вызываем
 * musl __libc_start_main с обёрткой, которая вызывает delta_main(drive)
 * либо стандартный main(argc, argv). */
#include <stdint.h>
#include <stddef.h>

extern int __libc_start_main(int (*)(int, char **, char **), int,
                             char **, void (*)(), void (*)(), void (*)());
extern int delta_main(unsigned drive) __attribute__((weak));
extern int main(int argc, char **argv) __attribute__((weak));

static unsigned __delta_drive;
static char __delta_progname[] = "program.elf";
static uintptr_t __delta_rand[2] = { 0x123456789ABCDEF0ULL,
                                     0x0FEDCBA987654321ULL };

/* argv[0], argv[1]=NULL, envp[0]=NULL, затем auxv парами (AT_* из elf.h).
 * __libc_start_main вычисляет envp = argv + argc + 1 и auxv = envp + 1,
 * поэтому все три вектора обязаны быть в одном непрерывном массиве. */
static uintptr_t __delta_stack[32];

static int __delta_wrap_main(int argc, char **argv, char **envp)
{
    (void)envp;
    if (delta_main)
        return delta_main(__delta_drive);
    if (main)
        return main(argc, argv);
    return 0;
}

void __deltaos_crt_start(unsigned drive)
{
    unsigned i = 0;
    __delta_drive = drive;
    __delta_stack[i++] = (uintptr_t)__delta_progname; /* argv[0] */
    __delta_stack[i++] = 0;                           /* argv[1] */
    __delta_stack[i++] = 0;                           /* envp[0] */
    __delta_stack[i++] = 6;                           /* AT_PAGESZ */
    __delta_stack[i++] = 4096;
    __delta_stack[i++] = 16;                          /* AT_HWCAP */
    __delta_stack[i++] = 0;
    __delta_stack[i++] = 23;                          /* AT_SECURE */
    __delta_stack[i++] = 0;
    __delta_stack[i++] = 11;                          /* AT_UID */
    __delta_stack[i++] = 0;
    __delta_stack[i++] = 12;                          /* AT_EUID */
    __delta_stack[i++] = 0;
    __delta_stack[i++] = 13;                          /* AT_GID */
    __delta_stack[i++] = 0;
    __delta_stack[i++] = 14;                          /* AT_EGID */
    __delta_stack[i++] = 0;
    __delta_stack[i++] = 25;                          /* AT_RANDOM */
    __delta_stack[i++] = (uintptr_t)__delta_rand;
    __delta_stack[i++] = 31;                          /* AT_EXECFN */
    __delta_stack[i++] = (uintptr_t)__delta_progname;
    __delta_stack[i++] = 0;
    __delta_stack[i++] = 0;
    __libc_start_main(__delta_wrap_main, 1, (char **)__delta_stack, 0, 0, 0);
    for (;;) { }
}

__asm__(
    ".text\n"
    ".global _start\n"
    ".type _start,@function\n"
    "_start:\n"
    "    andq $-16, %rsp\n"
    "    movl %edi, %edi\n"
    "    call __deltaos_crt_start\n"
    "1:  jmp 1b\n"
    "\n"
    "/* Совместимость с libdelta: поток DeltaOS стартует здесь. */\n"
    ".global __delta_thread_start\n"
    ".type __delta_thread_start,@function\n"
    "__delta_thread_start:\n"
    "    andq $-16, %rsp\n"
    "    call *%r12\n"
    "    movl %eax, %edi\n"
    "    movl $66, %eax\n"          /* SYS_THREAD_EXIT */
    "    syscall\n"
    "2:  jmp 2b\n"
);
