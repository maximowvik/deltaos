/* kernel/syscall_asm.S — 64-битный вход int 0x80 и запуск user ELF. */
	.text

	.globl	syscall_entry
syscall_entry:
	pushq	%r15
	pushq	%r14
	pushq	%r13
	pushq	%r12
	pushq	%r11
	pushq	%r10
	pushq	%r9
	pushq	%r8
	pushq	%rax
	pushq	%rcx
	pushq	%rdx
	pushq	%rbx
	pushq	$0			/* dummy saved rsp */
	pushq	%rbp
	pushq	%rsi
	pushq	%rdi

	movq	%rsp, %rdi		/* struct syscall_regs * */
	call	syscall_dispatch

	cmpq	$0, syscall_redirect_esp(%rip)
	jne	.Lsyscall_redirect
	cmpl	$0, syscall_exit_requested(%rip)
	je	.Lsyscall_return
	movl	$0, syscall_exit_requested(%rip)
	jmp	elf_kernel_resume

.Lsyscall_return:
	popq	%rdi
	popq	%rsi
	popq	%rbp
	addq	$8, %rsp
	popq	%rbx
	popq	%rdx
	popq	%rcx
	popq	%rax
	popq	%r8
	popq	%r9
	popq	%r10
	popq	%r11
	popq	%r12
	popq	%r13
	popq	%r14
	popq	%r15
	iretq

.Lsyscall_redirect:
	movq	syscall_redirect_esp(%rip), %rsp
	movq	syscall_redirect_cr3(%rip), %rax
	movq	%rax, %cr3
	movq	syscall_redirect_space(%rip), %rax
	movq	%rax, vmem_current_ptr(%rip)
	movq	$0, syscall_redirect_esp(%rip)
	movq	$0, syscall_redirect_cr3(%rip)
	movq	$0, syscall_redirect_space(%rip)
	popq	%rdi
	popq	%rsi
	popq	%rbp
	addq	$8, %rsp
	popq	%rbx
	popq	%rdx
	popq	%rcx
	popq	%rax
	popq	%r8
	popq	%r9
	popq	%r10
	popq	%r11
	popq	%r12
	popq	%r13
	popq	%r14
	popq	%r15
	addq	$16, %rsp
	iretq

	.globl	elf_run_entry
elf_run_entry:
	/* rdi=entry, rsi=stack_top, rdx=arg */
	movq	%rsp, elf_saved_esp(%rip)
	movq	%rbp, elf_saved_ebp(%rip)
	movq	%rsi, %rsp
	pushq	$0			/* fake return address */
	movq	%rdx, %rdi
	call	*%rdi
	jmp	elf_kernel_resume

	.globl	elf_kernel_resume
elf_kernel_resume:
	movq	elf_saved_esp(%rip), %rsp
	movq	elf_saved_ebp(%rip), %rbp
	ret

	.globl	elf_enter_user_frame
elf_enter_user_frame:
	/* rdi=frame_esp, rsi=cr3, rdx=vm_space */
	movq	%rsi, %cr3
	movq	%rdx, vmem_current_ptr(%rip)
	movq	%rdi, %rsp
	popq	%rdi
	popq	%rsi
	popq	%rbp
	addq	$8, %rsp
	popq	%rbx
	popq	%rdx
	popq	%rcx
	popq	%rax
	popq	%r8
	popq	%r9
	popq	%r10
	popq	%r11
	popq	%r12
	popq	%r13
	popq	%r14
	popq	%r15
	addq	$16, %rsp
	iretq

	.data
	.globl	elf_saved_esp
elf_saved_esp:	.quad	0
	.globl	elf_saved_ebp
elf_saved_ebp:	.quad	0
