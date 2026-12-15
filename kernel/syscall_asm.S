/*
 * Low-level glue for int 0x80 system calls and for running user ELF
 * programs on their own stack (see kernel/elf.c, kernel/syscall.c).
 *
 * syscall_entry: pushal saves every GP register; the C dispatcher
 * (syscall_dispatch) sees them as struct syscall_regs on the stack and
 * writes the result into the saved EAX slot. SYS_EXIT is special: the
 * dispatcher sets syscall_exit_requested, and after popal we abandon
 * the user stack/interrupt frame and resume the kernel where the ELF
 * loader trampoline saved it.
 *
 * elf_run_entry(entry, stack_top, arg): saves the kernel ESP/EBP,
 * switches to the program stack, puts arg (drive number) in EBX and
 * jumps to the program entry. A safety return address (elf_kernel_resume)
 * is left on the program stack; programs normally leave via SYS_EXIT.
 */

	.text

	.globl	syscall_entry
syscall_entry:
	pushal
	movl	%esp, %eax		/* struct syscall_regs * */
	pushl	%eax
	call	syscall_dispatch
	addl	$4, %esp
	cmpl	$0, syscall_redirect_esp
	jne	.Lsyscall_redirect
	popal
	cmpl	$0, syscall_exit_requested
	je	1f
	movl	$0, syscall_exit_requested
	jmp	elf_kernel_resume	/* discards the int frame + user stack */
1:	iret

	/* SYS_EXEC: syscall_dispatch prepared a 13-dword iret/pushal frame in
	 * the new address space. Load its CR3, switch to that frame, then
	 * update vmem_current_space and return straight into the new image. */
.Lsyscall_redirect:
	movl	syscall_redirect_esp, %edx
	movl	$0, syscall_redirect_esp
	movl	syscall_redirect_cr3, %eax
	movl	%eax, %cr3
	movl	%edx, %esp
	movl	syscall_redirect_space, %eax
	movl	%eax, vmem_current_ptr
	popal
	addl	$8, %esp
	iret

	.globl	elf_run_entry
elf_run_entry:
	movl	%esp, elf_saved_esp
	movl	%ebp, elf_saved_ebp
	movl	4(%esp), %eax		/* entry point */
	movl	12(%esp), %ebx		/* argument (drive number) */
	movl	8(%esp), %esp		/* program stack top */
	xorl	%ebp, %ebp
	pushl	$elf_kernel_resume	/* safety return address */
	jmp	*%eax

	.globl	elf_kernel_resume
elf_kernel_resume:
	movl	elf_saved_esp, %esp
	movl	elf_saved_ebp, %ebp
	ret

	/* Enter an isolated user image directly from kernel boot code
	 * (used to start the shell as pid 1). frame_esp points to a
	 * 13-dword pushal+vector+errcode+iret frame in the new address
	 * space, cr3 is its page directory and space is its vm_space_t. */
	.globl	elf_enter_user_frame
elf_enter_user_frame:
	movl	4(%esp), %edx		/* frame_esp */
	movl	8(%esp), %eax		/* cr3 */
	movl	12(%esp), %ecx		/* vm_space */
	movl	%eax, %cr3
	movl	%ecx, vmem_current_ptr
	movl	%edx, %esp
	popal
	addl	$8, %esp
	iret

	.data
	.globl	elf_saved_esp
elf_saved_esp:	.long 0
	.globl	elf_saved_ebp
elf_saved_ebp:	.long 0
