#ifndef KERNEL_IDT_H
#define KERNEL_IDT_H

#include <stdint.h>

/* Установить полную IDT: исключения 0..31 — в стабы idt_asm.S,
 * IRQ/прочие векторы — туда же (обработчик логирует и делает iret).
 * Системные вызовы выполняются через syscall/sysret (MSR_LSTAR), а не
 * через IDT-вектор 0x80. Вызывать самой первой в main(), до включения
 * прерываний где-либо. */
void idt_init(void);
/* Загрузить уже построенную IDT на конкретном CPU (AP entry). */
void idt_load(void);

/* Включить IST-стеки для #DF (IST1), NMI (IST2), #MC (IST3) после того,
 * как TSS.IST настроены (kstack_ist_top). */
void idt_configure_ist(void);

/* Вызывается из 64-битного idt_common_stub: regs — 21-qword кадр:
 * rdi..rax, r8..r15, vector, errcode, rip, cs, rflags. */
void idt_exception_handler(uint32_t vector, uint32_t err_code, uint64_t *regs);

#endif
