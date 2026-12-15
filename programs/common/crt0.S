/*
 * crt0 for DeltaOS user ELF programs (shared by all programs in
 * programs/; a program may override it with its own crt0.S).
 *
 * Entry contract with the kernel ELF loader (kernel/elf.c):
 *   - EBX holds the argument (currently the physical drive number
 *     parsed by the shell, or the shell's current drive by default),
 *     ESP points at a kernel-provided return address ("resume in
 *     shell") in the first stack slot.
 * _start forwards EBX to delta_main(drive) and then terminates via
 * SYS_EXIT (int 0x80, EAX=1), which unwinds back to the shell.
 * Programs must define:  int delta_main(unsigned drive);
 * A program may also finish early with delta_exit() from libdelta.
 */
	.text
	.globl	_start
_start:
	pushl	%ebx			/* drive argument for delta_main */
	call	delta_main
	addl	$4, %esp
	movl	%eax, %ebx		/* exit status -> SYS_EXIT arg1 */
	movl	$1, %eax		/* SYS_EXIT (kernel/syscall.h) */
	int	$0x80
1:	hlt
	jmp	1b

	/* User-thread entry: kernel builds the initial frame with EBX =
	 * start_routine, ESI = arg, EIP = __delta_thread_start. */
	.globl	__delta_thread_start
__delta_thread_start:
	pushl	%esi
	call	*%ebx
	addl	$4, %esp
	movl	%eax, %ebx		/* retval -> SYS_THREAD_EXIT arg1 */
	movl	$66, %eax		/* SYS_THREAD_EXIT (kernel/syscall.h) */
	int	$0x80
1:	hlt
	jmp	1b
