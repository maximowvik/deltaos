/* kernel/sched_asm.S — низкоуровневая часть планировщика (TODO 1.4.1).
 *
 * sched_switch_esp читается из idt_common_stub после возврата
 * C-обработчика: ненулевое значение заменяет ESP на сохранённый кадр
 * следующей задачи, после чего общий stub продолжает popal/add/iret.
 *
 * sched_task_trampoline — первая инструкция новой задачи. Начальный
 * кадр (sched_build_initial_frame) передаёт entry в EBX и arg в ESI,
 * а EIP указывает сюда; после возврата entry задача завершается.
 */

	.text
	.globl	sched_task_trampoline
sched_task_trampoline:
	andl	$-16, %esp
	pushl	%esi
	call	*%ebx
	call	sched_exit_current
1:
	cli
	hlt
	jmp	1b

	/* Resume a forked user context: EBX points to user_fork_ctx_t in the
	 * child's context page. Restore ESP first, build an iret frame on the
	 * user stack (same privilege), restore GP registers and iret. */
	.globl	user_resume_ctx
user_resume_ctx:
	movl	36(%ebx), %esp		/* ctx->esp */
	movl	32(%ebx), %eax		/* ctx->eflags */
	pushl	%eax
	pushl	$0x08			/* kernel/user code selector */
	pushl	28(%ebx)		/* ctx->eip */
	movl	0(%ebx), %edi
	movl	4(%ebx), %esi
	movl	8(%ebx), %ebp
	movl	16(%ebx), %edx
	movl	20(%ebx), %ecx
	movl	24(%ebx), %eax
	movl	12(%ebx), %ebx
	iret

	.data
	.globl	sched_switch_esp
	.align	4
sched_switch_esp:
	.long	0
