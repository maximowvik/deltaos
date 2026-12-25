/* kernel/runtime_stack_asm.S — asm-trampoline для перехода на runtime-стек.
 *
 * rt_stack_switch(new_top, cont, arg):
 *   RDI = new stack top (16-выровненный)
 *   RSI = continuation fn (void (*)(void *))
 *   RDX = arg (void *)
 *
 * Меняет стек прямо в rsp и tail-calls continuation через jmp: выполнение
 * продолжается на runtime-стеке и не возвращается в main (продолжение —
 * остаток загрузки, завершается shell_main(), который не возвращается). */
	.text

	.globl rt_stack_switch
rt_stack_switch:
	movq	%rsi, %r12		/* cont fn */
	movq	%rdx, %r11		/* arg */
	movq	%rdi, %rsp		/* switch stack */
	andq	$-16, %rsp		/* align */
	movq	%r11, %rdi		/* arg -> rdi */
	jmp	*%r12		/* continuation — не возвращается */
