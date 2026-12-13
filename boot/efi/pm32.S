/*
 * boot/efi/pm32.S — переход из UEFI (x86-64 long mode, paging on)
 * в 32-битный protected mode, ровно в то состояние, которого ждёт
 * kernel/entry.asm на BIOS-пути:
 *
 *   - CS = 0x08 (flat 32-bit code, base 0, limit 4 GiB), DS/ES/SS = 0x10
 *   - GDT/IDT загружены наши (GDT идентична boot/gdt.asm по селекторам)
 *   - paging выключен, A20 открыт, прерывания выключены (cli)
 *   - ESP ставим в 0x90000 (стек ядра; entry.asm потом сделает так же)
 *   - дальний переход на ядро по физическому адресу 0x10000
 *
 * UEFI грузит образ ниже 4 GiB (в QEMU/OVMF с 256 МиБ RAM — в районе
 * 0x7E000000), поэтому 32-битный EIP после выключения paging остаётся
 * валидным физическим адресом этого кода.
 */

	.text

	.globl	uefi_enter_pm32
uefi_enter_pm32:
	cli

	/* Заполнить 256 записей PM IDT адресом hang-заглушки. */
	lea	idt_hang(%rip), %eax
	lea	idt_pm(%rip), %rdi
	movl	%eax, %edx
	shrl	$16, %edx
	movl	$256, %ecx
1:
	movl	%eax, (%rdi)		/* offset 0..15 — ниже поправим */
	movw	%ax, (%rdi)
	movw	$8, 2(%rdi)		/* selector 0x08 */
	movb	$0, 4(%rdi)
	movb	$0x8E, 5(%rdi)		/* present, ring 0, 32-bit interrupt gate */
	movw	%dx, 6(%rdi)		/* offset 16..31 */
	add	$8, %rdi
	dec	%ecx
	jnz	1b

	/* Подставить реальные базы в дескрипторы и выполнить lgdt/lidt. */
	lea	gdt(%rip), %rax
	movq	%rax, gdtr+2
	lgdt	gdtr
	lea	idt_pm(%rip), %rax
	movq	%rax, idtr_pm+2
	lidt	idtr_pm

	/* Дальний возврат на 32-битный селектор кода: остаёмся ещё в
	 * long mode, но попадаем в compatibility mode с 32-битным CS. */
	lea	pm32_entry(%rip), %rax
	pushq	$8
	pushq	%rax
	lretq

	.code32
pm32_entry:
	/* Сегменты данных и стек — сначала, пока не трогаем CR0. */
	movl	$0x10, %eax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movl	$0x90000, %esp

	/* Отладочная метка 'P' (protected mode) в debugcon, как в BIOS. */
	movw	$0xE9, %dx
	movb	$'P', %al
	outb	%al, %dx

	/* A20 через порт 0x92 (как в boot/bootloader.asm). */
	inb	$0x92, %al
	orb	$2, %al
	outb	%al, $0x92

	/* Выключить paging (PG=0), PE остаётся установленным: с этого
	 * момента CPU в protected mode, линейный адрес = физический,
	 * а текущий EIP (адрес этого кода < 4 GiB) остаётся валидным. */
	movl	%cr0, %eax
	andl	$0x7fffffff, %eax
	orl	$1, %eax
	movl	%eax, %cr0

	/* Сбросить наследие UEFI long mode: CR4.PAE и EFER.LME. Иначе
	 * ядро в vmem_init включит paging при PAE=1, CPU прочитает CR3
	 * как PAE PDPT и упадёт на первом fetch после CR0.PG
	 * (на BIOS-пути PAE/LME всегда 0). Paging уже выключен, поэтому
	 * менять CR4/EFER здесь безопасно. */
	movl	%cr4, %eax
	andl	$0xffffffdf, %eax	/* PAE (bit 5) = 0 */
	movl	%eax, %cr4
	movl	$0xC0000080, %ecx
	rdmsr
	andl	$0xfffffeff, %eax	/* LME (bit 8) = 0 */
	wrmsr

	/* Финальный дальний переход в ядро по 0x10000 (селектор 8). */
	pushl	$8
	pushl	$0x10000
	lretl

idt_hang:
	movw	$0xE9, %dx
	movb	$'!', %al
	outb	%al, %dx
	cli
1:	hlt
	jmp	1b

	.data
	.balign 8
gdt:
	.quad 0					/* null */
	.word 0xFFFF
	.word 0
	.byte 0
	.byte 0x9A				/* code: present, ring 0, exec/read */
	.byte 0xCF				/* flat 4 GiB, 32-bit (D/B=1) */
	.byte 0
	.word 0xFFFF
	.word 0
	.byte 0
	.byte 0x92				/* data: present, ring 0, read/write */
	.byte 0xCF
	.byte 0
gdtr:
	.word 23				/* sizeof(gdt) - 1 */
	.quad 0					/* base patched at runtime */

	.balign 8
idt_pm:
	.space 256 * 8, 0
idtr_pm:
	.word 256 * 8 - 1
	.quad 0					/* base patched at runtime */
