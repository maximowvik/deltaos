/* kernel/sched_asm.S — 64-битная низкоуровневая часть планировщика. */
	.text

	.globl	sched_task_trampoline
sched_task_trampoline:
	andq	$-16, %rsp
	movq	%r13, %rdi		/* arg */
	call	*%r12			/* entry */
	call	sched_exit_current
1:
	cli
	hlt
	jmp	1b

	/* Resume forked user context: RDI points to user_fork_ctx_t. */
	.globl	user_resume_ctx
user_resume_ctx:
	/* RDI = user_fork_ctx_t*, R13 = kernel stack top (patched by sched.c). */
	movq	%rdi, %r11
	movq	%r13, %rsp
	pushq	$0x3B			/* ss: ring3 data (GDT_SEL_USER_SS) */
	pushq	136(%r11)		/* rsp */
	pushq	128(%r11)		/* rflags */
	pushq	$0x43			/* cs: ring3 code (GDT_SEL_USER_CS) */
	pushq	120(%r11)		/* rip */
	movq	0(%r11), %rdi
	movq	8(%r11), %rsi
	movq	16(%r11), %rbp
	movq	24(%r11), %rbx
	movq	32(%r11), %rdx
	movq	40(%r11), %rcx
	movq	48(%r11), %rax
	movq	56(%r11), %r8
	movq	64(%r11), %r9
	movq	72(%r11), %r10
	movq	88(%r11), %r12
	movq	96(%r11), %r13
	movq	104(%r11), %r14
	movq	112(%r11), %r15
	movq	80(%r11), %r11
	cli
	swapgs
	iretq

	.data
	.globl	sched_switch_esp
	.align	8
sched_switch_esp:
	.quad	0
