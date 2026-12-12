/*
 * crt0 for DeltaOS user ELF programs.
 *
 * Entry contract with the kernel ELF loader (kernel/elf.c):
 *   - EBX holds the argument (the physical drive number chosen in the
 *     shell, default: current drive), ESP points at a kernel-provided
 *     return address ("resume in shell") as the first stack slot.
 * _start forwards EBX to cfdisk_main(drive) and then terminates via
 * SYS_EXIT (int 0x80, EAX=1), which unwinds back to the shell.
 */
	.text
	.globl	_start
_start:
	pushl	%ebx			/* drive argument for cfdisk_main */
	call	cfdisk_main
	addl	$4, %esp
	movl	$1, %eax		/* SYS_EXIT (kernel/syscall.h) */
	int	$0x80
1:	hlt
	jmp	1b
