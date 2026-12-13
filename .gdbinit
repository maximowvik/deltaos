# .gdbinit — настройка GDB для отладки ядра DeltaOS (пункт 1.1.1 TODO).
#
# Использование: `make run-debug` — QEMU стартует с gdbstub (-s -S)
# и ждёт подключения; этот файл подключается к :1234, загружает символы
# ядра (distr/kernel/kernel.elf) и останавливается до команды continue.
# Вручную то же самое: qemu-system-i386 ... -s -S &  затем  gdb -x .gdbinit
set architecture i386
symbol-file distr/kernel/kernel.elf
target remote :1234
echo \nDeltaOS: подключено к QEMU, символы ядра загружены. continue — запуск.\n
echo DeltaOS: точка входа — _start (break _start — остановка на входе).\n
