/* programs/syscall_abi_test/probe.S — raw syscall probe for SYS-003.
 *
 * Sets sentinel values in every user GP register except RAX/RCX/R11,
 * executes SYS_GETPID through the raw SYSCALL instruction, stores the
 * post-syscall register/RSP/RFLAGS state into globals for the C test.
 * The test checks that the kernel preserves the user register set,
 * user RSP, IF, and the user DF value (DF is set before the call and
 * must be restored by the kernel return path; cld clears it before
 * returning to C).
 */
	.text
	.globl	syscall_probe_regs
syscall_probe_regs:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15

	movq	%rsp, g_syscall_probe_sp_before(%rip)
	pushfq
	popq	%rax
	movq	%rax, g_syscall_probe_rflags_before(%rip)
	std

	movq	$0x1111111111111111, %rdi
	movq	$0x2222222222222222, %rsi
	movq	$0x3333333333333333, %rdx
	movq	$0x4444444444444444, %r10
	movq	$0x5555555555555555, %r8
	movq	$0x6666666666666666, %r9
	movq	$0x7777777777777777, %rbx
	movq	$0x8888888888888888, %rbp
	movq	$0x9999999999999999, %r12
	movq	$0xAAAAAAAAAAAAAAAA, %r13
	movq	$0xBBBBBBBBBBBBBBBB, %r14
	movq	$0xCCCCCCCCCCCCCCCC, %r15
	movq	$25, %rax		/* SYS_GETPID */
	syscall

	movq	%rdi, g_syscall_probe_regs+0(%rip)
	movq	%rsi, g_syscall_probe_regs+8(%rip)
	movq	%rdx, g_syscall_probe_regs+16(%rip)
	movq	%r10, g_syscall_probe_regs+24(%rip)
	movq	%r8,  g_syscall_probe_regs+32(%rip)
	movq	%r9,  g_syscall_probe_regs+40(%rip)
	movq	%rbx, g_syscall_probe_regs+48(%rip)
	movq	%rbp, g_syscall_probe_regs+56(%rip)
	movq	%r12, g_syscall_probe_regs+64(%rip)
	movq	%r13, g_syscall_probe_regs+72(%rip)
	movq	%r14, g_syscall_probe_regs+80(%rip)
	movq	%r15, g_syscall_probe_regs+88(%rip)
	movq	%rax, g_syscall_probe_regs+96(%rip)
	movq	%rcx, g_syscall_probe_regs+104(%rip)
	movq	%r11, g_syscall_probe_regs+112(%rip)
	movq	%rsp, g_syscall_probe_sp_after(%rip)
	pushfq
	popq	%rax
	movq	%rax, g_syscall_probe_rflags_after(%rip)
	cld

	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret

	.bss
	.align	8
	.globl	g_syscall_probe_regs
g_syscall_probe_regs:
	.zero	128
	.globl	g_syscall_probe_sp_before
g_syscall_probe_sp_before:
	.zero	8
	.globl	g_syscall_probe_sp_after
g_syscall_probe_sp_after:
	.zero	8
	.globl	g_syscall_probe_rflags_before
g_syscall_probe_rflags_before:
	.zero	8
	.globl	g_syscall_probe_rflags_after
g_syscall_probe_rflags_after:
	.zero	8
