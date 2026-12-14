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

	.data
	.globl	sched_switch_esp
	.align	4
sched_switch_esp:
	.long	0
