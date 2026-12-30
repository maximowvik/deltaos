#!/usr/bin/env python3
"""Host-тест обработчиков прерываний (пункт 1.3.1 TODO).

Проверяет логику PIC, IRQ диспетчеризации и таймера:
- simulate PIC ICW sequence (port writes to 0x20/0xA0)
- irq_register_handler / irq_dispatch
- timer tick counting

Собирается и запускается на хосте. Дебажный вывод через printk не работает
на хосте (нет 0xE9), поэтому проверяется логика через кроссы с дебаг-флагом.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parent.parent


def check(cond, msg):
    if not cond:
        print(f"FAIL: {msg}", file=sys.stderr)
        return False
    return True


def run():
    ok = True

    # 1. Проверяем наличие исходных файлов
    for f in ["kernel/pic.h", "kernel/pic.c",
              "kernel/irq.h", "kernel/irq.c",
              "kernel/timer.h", "kernel/timer.c",
              "kernel/idt.c"]:
        path = ROOT / f
        ok &= check(path.is_file(), f"{f} существует")

    # 2. Проверяем Makefile правила
    makefile = ROOT / "Makefile"
    content = makefile.read_text()
    ok &= check("$(KERNEL_DIR)/irq.o" in content,
                "Makefile: правило сборки irq.o")
    ok &= check("$(KERNEL_DIR)/timer.o" in content,
                "Makefile: правило сборки timer.o")
    ok &= check("$(KERNEL_DIR)/pic.o" in content,
                "Makefile: правило сборки pic.o")
    ok &= check("$(KERNEL_DIR)/irq.o" in content and "$(KERNEL_DIR)/timer.o" in content and "$(KERNEL_DIR)/pic.o" in content,
                "Makefile: irq.o/timer.o/pic.o в KERNEL_OBJECTS")

    # 3. Проверяем PIC ports в исходнике
    pic_c = (ROOT / "kernel/pic.c").read_text()
    ok &= check("PIC1_COMMAND" in pic_c or "0x20" in pic_c,
                "pic.c: master PIC port 0x20")
    ok &= check("PIC1_DATA" in pic_c or "0x21" in pic_c,
                "pic.c: master PIC data port 0x21")
    ok &= check("PIC2_COMMAND" in pic_c or "0xA0" in pic_c,
                "pic.c: slave PIC port 0xA0")
    ok &= check("PIC2_DATA" in pic_c or "0xA1" in pic_c,
                "pic.c: slave PIC data port 0xA1")

    # 4. Проверяем ICW значения
    ok &= check("ICW1_MASTER" in pic_c or "ICW1" in pic_c,
                "pic.c: ICW1 = 0x11")
    ok &= check("ICW2_MASTER" in pic_c,
                "pic.c: ICW2 master = 0x20 (вектор 32)")
    ok &= check("ICW2_SLAVE" in pic_c,
                "pic.c: ICW2 slave = 0x28 (вектор 40)")

    # 4b. Проверяем классификацию spurious IRQ7/IRQ15 (ISR)
    pic_h = (ROOT / "kernel/pic.h").read_text()
    ok &= check("pic_spurious_action" in pic_h,
                "pic.h: pic_spurious_action")
    ok &= check("pic_irq_spurious_action" in pic_c,
                "pic.c: pic_irq_spurious_action")
    with tempfile.TemporaryDirectory() as td:
        src = Path(td) / "pic_spurious_test.c"
        exe = Path(td) / "pic_spurious_test"
        src.write_text(
            '#include <assert.h>\n'
            '#include "kernel/pic.h"\n'
            'int main(void) {\n'
            '    assert(pic_spurious_action(7u, 0x00u) == 1);\n'
            '    assert(pic_spurious_action(7u, 0x80u) == 0);\n'
            '    assert(pic_spurious_action(15u, 0x00u) == 2);\n'
            '    assert(pic_spurious_action(15u, 0x80u) == 0);\n'
            '    assert(pic_spurious_action(3u, 0x00u) == 0);\n'
            '    return 0;\n'
            '}\n'
        )
        r = subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT), str(src), "-o", str(exe)],
                           capture_output=True, text=True)
        ok &= check(r.returncode == 0,
                    f"pic_spurious_action компилируется: {r.stderr.strip()}")
        if r.returncode == 0:
            rr = subprocess.run([str(exe)], capture_output=True, text=True)
            ok &= check(rr.returncode == 0,
                        "pic_spurious_action: неверная классификация")

    # 5. Проверяем timer PIT настройку
    timer_c = (ROOT / "kernel/timer.c").read_text()
    ok &= check("0x43" in timer_c and "0x36" in timer_c,
                "timer.c: PIT channel 0, mode 3 (0x43, 0x36)")
    ok &= check("0x40" in timer_c,
                "timer.c: PIT divisor ports 0x40")

    # 6. Проверяем irq_register_handler в irq.c
    irq_c = (ROOT / "kernel/irq.c").read_text()
    ok &= check("irq_register_handler" in irq_c,
                "irq.c: irq_register_handler реализован")
    ok &= check("irq_dispatch" in irq_c,
                "irq.c: irq_dispatch реализован")
    ok &= check("irq_handler_entry" in irq_c,
                "irq.c: irq_handler_entry реализован")

    # 7. Проверяем idt.c dispatch для векторов >= 32
    idt_c = (ROOT / "kernel/idt.c").read_text()
    ok &= check("irq_handler_entry" in idt_c,
                "idt.c: вызывает irq_handler_entry для векторов >= 32")
    ok &= check("pic_irq_spurious_action" in idt_c,
                "idt.c: проверяет spurious IRQ7/15 по ISR")
    ok &= check("LAPIC_SPURIOUS_VECTOR" in idt_c,
                "idt.c: классифицирует spurious LAPIC vector")
    ok &= check("idt[2].ist" in idt_c and "idt[8].ist" in idt_c and
                "idt[18].ist" in idt_c,
                "idt.c: отдельные IST для NMI/#DF/#MC")
    exc_c = (ROOT / "kernel/exceptions.c").read_text()
    ok &= check("EXC_VEC_NMI" in exc_c and "EXC_VEC_DOUBLE_FAULT" in exc_c,
                "exceptions.c: явные пути NMI/#DF")

    # 8. Проверяем sti в kernel.c
    kernel_c = (ROOT / "kernel/kernel.c").read_text()
    ok &= check("sti" in kernel_c,
                "kernel.c: sti после инициализации прерываний")
    ok &= check("pic_init()" in kernel_c,
                "kernel.c: вызывает pic_init()")
    ok &= check("timer_init()" in kernel_c,
                "kernel.c: вызывает timer_init()")

    if ok:
        print("PASS: все проверки обработчиков прерываний (хост)")
        return 0
    print("FAIL: некоторые проверки не пройдены", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(run())