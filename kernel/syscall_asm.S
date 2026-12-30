/* kernel/syscall_asm.S — 64-битный вход syscall/sysret и запуск user ELF.
 *
 * SYSCALL (x86-64): RAX=номер, RDI=arg1, RSI=arg2, RDX=arg3,
 * R10=arg4, R8=arg5. CPU сохраняет RIP в RCX, RFLAGS в R11 и НЕ
 * переключает стек, поэтому syscall_entry берёт верх kernel-стека из
 * per-CPU поля syscall_kernel_rsp0 (GS.base -> cpu_local, SYS-002) и
 * строит кадр, совместимый с syscall_dispatch()/fork. Возврат — SYSRETQ
 * (с fallback на IRETQ).
 */
	.text

	.equ	PC_SAVED_USER_RSP, 8
	.equ	PC_KERNEL_RSP0,    16
	.equ	PC_REDIRECT_ESP,   24
	.equ	PC_REDIRECT_CR3,   32
	.equ	PC_REDIRECT_SPACE, 40
	.equ	PC_SWITCH_SPACE,   72

	.equ	SC_RDI,     0
	.equ	SC_RSI,     8
	.equ	SC_RBP,     16
	.equ	SC_RBX,     32
	.equ	SC_RDX,     40
	.equ	SC_RCX,     48
	.equ	SC_RAX,     56
	.equ	SC_R8,      64
	.equ	SC_R9,      72
	.equ	SC_R10,     80
	.equ	SC_R11,     88
	.equ	SC_R12,     96
	.equ	SC_R13,     104
	.equ	SC_R14,     112
	.equ	SC_R15,     120
	.equ	SC_RIP,     128
	.equ	SC_CS,      136
	.equ	SC_RFLAGS,  144
	.equ	SC_RSP,     152
	.equ	SC_SS,      160

	.globl	syscall_entry
syscall_entry:
	/* SYS-002: SYSCALL не меняет GS; переключаемся на per-CPU блок
	 * (GS.base = cpu_local), а user GS сохраняется в KERNEL_GS_BASE.
	 * FMASK снимает IF/TF/DF/AC/IOPL/NT, поэтому #DB/строковые и IRQ не
	 * входят до swapgs; NMI/#DF/#MC идут на IST-стеки и не пишут поля
	 * syscall (offsets 8..40). cli дополнительно страхует окно swapgs. */
	cli
	swapgs
	/* RCX = user RIP, R11 = user RFLAGS (IF уже снят IA32_FMASK). */
	movq	%rsp, %gs:PC_SAVED_USER_RSP
	movq	%gs:PC_KERNEL_RSP0, %rsp

	/* Синтетический iret-кадр: SS, RSP, RFLAGS, CS, RIP
	 * (в памяти — от RIP к SS, как после аппаратного входа). */
	pushq	$0x3B			/* GDT_SEL_USER_SS */
	pushq	%gs:PC_SAVED_USER_RSP
	pushq	%r11			/* user RFLAGS */
	pushq	$0x43			/* GDT_SEL_USER_CS */
	pushq	%rcx			/* user RIP */

	/* Общий регистровый кадр: rdi..r15 в порядке struct syscall_regs. */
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
	pushq	%gs:PC_SAVED_USER_RSP /* dummy saved RSP (реальный user RSP) */
	pushq	%rbp
	pushq	%rsi
	pushq	%rdi

	movq	%rsp, %rdi		/* struct syscall_regs * */
	/* Выровнять стек под SysV ABI перед вызовом C (кадр уже 8 mod 16
	 * из-за нечётного числа pushq). */
	subq	$8, %rsp
	call	syscall_dispatch
	addq	$8, %rsp

	cmpq	$0, %gs:PC_REDIRECT_ESP
	jne	.Lsyscall_redirect

.Lsyscall_return:
	/* SYSRETQ безопасен только для канонического lower-half адреса
	 * возврата и стека; иначе — IRETQ по исходному кадру. */
	movq	SC_RIP(%rsp), %rax
	testq	%rax, %rax
	js	.Lsyscall_iret
	movq	%rax, %rdx
	shlq	$16, %rdx
	sarq	$16, %rdx
	cmpq	%rdx, %rax
	jne	.Lsyscall_iret
	movq	SC_RSP(%rsp), %rax
	testq	%rax, %rax
	js	.Lsyscall_iret
	movq	%rax, %rdx
	shlq	$16, %rdx
	sarq	$16, %rdx
	cmpq	%rdx, %rax
	jne	.Lsyscall_iret
	cmpq	$0x43, SC_CS(%rsp)
	jne	.Lsyscall_iret
	cmpq	$0x3B, SC_SS(%rsp)
	jne	.Lsyscall_iret

	/* Восстановить пользовательские регистры; RCX/R11 нужны SYSRET. */
	movq	SC_RDI(%rsp), %rdi
	movq	SC_RSI(%rsp), %rsi
	movq	SC_RBP(%rsp), %rbp
	movq	SC_RBX(%rsp), %rbx
	movq	SC_RDX(%rsp), %rdx
	movq	SC_RAX(%rsp), %rax
	movq	SC_R8(%rsp), %r8
	movq	SC_R9(%rsp), %r9
	movq	SC_R10(%rsp), %r10
	movq	SC_R12(%rsp), %r12
	movq	SC_R13(%rsp), %r13
	movq	SC_R14(%rsp), %r14
	movq	SC_R15(%rsp), %r15
	movq	SC_RIP(%rsp), %rcx
	movq	SC_RFLAGS(%rsp), %r11
	movq	SC_RSP(%rsp), %rsp
	cli
	swapgs
	sysretq

.Lsyscall_iret:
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
	cli
	swapgs
	iretq

.Lsyscall_redirect:
	movq	%gs:PC_REDIRECT_ESP, %rsp
	movq	%gs:PC_REDIRECT_CR3, %rax
	movq	%rax, %cr3
	movq	%gs:PC_REDIRECT_SPACE, %rax
	movq	%rax, %gs:PC_SWITCH_SPACE
	movq	$0, %gs:PC_REDIRECT_ESP
	movq	$0, %gs:PC_REDIRECT_CR3
	movq	$0, %gs:PC_REDIRECT_SPACE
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
	cli
	swapgs
	iretq

	.globl	elf_enter_user_frame
elf_enter_user_frame:
	/* rdi=frame_esp, rsi=cr3, rdx=vm_space */
	movq	%rsi, %cr3
	movq	%rdx, %gs:PC_SWITCH_SPACE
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
	cli
	swapgs
	iretq
