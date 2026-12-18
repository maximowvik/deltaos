/*
 * crt0 for DeltaOS user ELF64 programs (x86_64 long mode).
 *
 * Entry contract with kernel/elf.c + process.c:
 *   - RDI holds the argument (drive number parsed by the shell, or 0).
 *   - RSP points at the kernel-prepared iret frame area; stack grows down.
 * _start forwards RDI to delta_main(drive) and then exits via SYS_EXIT
 * (int 0x80, EAX=1, arg1=EBX), which unwinds back to the shell.
 * Programs must define:  int delta_main(unsigned drive);
 */
	.text
	.globl	_start
_start:
	andq	$-16, %rsp		/* call delta_main with RSP % 16 == 0 */
	call	delta_main
	movl	%eax, %ebx		/* exit status -> SYS_EXIT arg1 */
	movl	$1, %eax		/* SYS_EXIT (kernel/syscall.h) */
	int	$0x80
1:	jmp	1b			/* ring3: hlt запрещён (GP) */

	/* User-thread entry: kernel builds frame[0]=arg -> RDI,
	 * frame[12]=start_routine -> R12, RIP=__delta_thread_start. */
	.globl	__delta_thread_start
__delta_thread_start:
	andq	$-16, %rsp
	call	*%r12
	movl	%eax, %ebx		/* retval -> SYS_THREAD_EXIT arg1 */
	movl	$66, %eax		/* SYS_THREAD_EXIT (kernel/syscall.h) */
	int	$0x80
1:	jmp	1b			/* ring3: hlt запрещён (GP) */
