/*
 * boot/efi/pm32.S — передача управления 64-битному ядру DeltaOS из UEFI.
 *
 * UEFI уже работает в long mode с paging. Мы строим собственные
 * 4-уровневые identity-таблицы (0x100000..0x105FFF, первые 4 ГиБ
 * 2-МиБ страницами), кладём GDT64 в 0x106000, переключаем CR3 и
 * прыгаем в kernel/entry.asm (BITS 64, физический адрес 0x10000).
 *
 * Имя uefi_enter_pm32 сохранено для совместимости с boot/efi/main.c,
 * хотя теперь функция не сбрасывает long mode, а остаётся в нём.
 */

	.text
	.code64

	.globl	uefi_enter_pm32
uefi_enter_pm32:
	cli

	/* Обнулить 6 страниц: PML4 0x100000, PDPT 0x101000, PD0..3 0x102000..0x105000. */
	movl	$0x100000, %edi
	xorl	%eax, %eax
	movl	$((6 * 4096) / 4), %ecx
	rep stosl

	/* PML4[0] -> PDPT 0x101000: present | writable. */
	movl	$0x101003, 0x100000
	movl	$0, 0x100004

	/* PDPT[0..3] -> PD0..PD3: P|RW. */
	movl	$0x102003, 0x101000
	movl	$0, 0x101004
	movl	$0x103003, 0x101008
	movl	$0, 0x10100c
	movl	$0x104003, 0x101010
	movl	$0, 0x101014
	movl	$0x105003, 0x101018
	movl	$0, 0x10101c

	/* 2048 записей PD: identity 2-МиБ страницы 0..0xFFE00000, P|RW|PS. */
	movl	$0x102000, %edi
	movl	$0x00000083, %eax
	movl	$2048, %ecx
1:
	movl	%eax, (%rdi)
	movl	$0, 4(%rdi)
	addl	$0x00200000, %eax
	addq	$8, %rdi
	loop	1b

	/* GDT64 в 0x106000: null, 0x08 64-bit code, 0x10 flat data. */
	xorl	%eax, %eax
	movq	%rax, 0x106000
	movabsq	$0x00AF9A000000FFFF, %rax
	movq	%rax, 0x106008
	movabsq	$0x00CF92000000FFFF, %rax
	movq	%rax, 0x106010

	lgdt	gdt64_descriptor(%rip)

	/* Сегменты данных — из новой GDT (старые UEFI-селекторы в ней отсутствуют). */
	movw	$0x10, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %fs
	movw	%ax, %gs
	movw	%ax, %ss
	movq	$0x8f000, %rsp

	/* CR4: PAE + OSFXSR + OSXMMEXCPT (SSE для пользовательских ELF). */
	movq	%cr4, %rax
	orq	$((1 << 5) | (1 << 9) | (1 << 10)), %rax
	movq	%rax, %cr4

	/* EFER.LME (в UEFI уже установлен, но гарантируем). */
	movl	$0xC0000080, %ecx
	rdmsr
	orl	$(1 << 8), %eax
	wrmsr

	/* CR0: EM=0, MP=1, PE=1, PG=1 (без знакового расширения imm32). */
	movq	%cr0, %rax
	andq	$~4, %rax
	orq	$2, %rax
	btsq	$0, %rax
	btsq	$31, %rax
	movq	%rax, %cr0

	/* Отладочная метка 'P' (как в BIOS-пути). */
	movw	$0xE9, %dx
	movb	$'P', %al
	outb	%al, %dx

	/* Скопировать короткий переходник в низкую память 0x107000: после
	 * переключения CR3 на identity-карту первых 4 ГиБ код BOOTX64.EFI
	 * может оказаться выше 4 ГиБ и стать недоступным для выборки. */
	cld
	leaq	low_tramp(%rip), %rsi
	movq	$0x107000, %rdi
	movl	$(low_tramp_end - low_tramp), %ecx
	rep movsb

	/* Прыжок в низкую копию, пока активны таблицы UEFI. */
	movq	$0x107000, %rax
	jmp	*%rax

low_tramp:
	cli
	movq	$0x100000, %rax
	movq	%rax, %cr3
	pushq	$0x08
	movq	$0x10000, %rax
	pushq	%rax
	lretq
low_tramp_end:

	.code64
.Lhang:
	cli
	hlt
	jmp	.Lhang

	.section .data
	.balign 8
gdt64_descriptor:
	.word	23
	.quad	0x106000
