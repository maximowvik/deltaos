# system/musl — порт musl (kraj/musl, commit 77eea77) для DeltaOS

Исходники upstream лежат в `third_party/musl/` (без `.git`). Слой порта —
в `system/musl/port/`; он накладывается поверх upstream при сборке.

## Состав порта

- `port/arch/x86_64/syscall_arch.h` — `__syscall0..6` вызывают
  `__deltaos_syscall` вместо Linux ABI.
- `port/src/deltaos/deltaos_syscall.c` — трансляция Linux-номеров `SYS_*`
  в `kernel/syscall.h` (read/write/open/close/lseek/mmap/brk/...),
  эмуляция `brk` через `SYS_MMAP`, `getrandom`, подключение futex,
  сигналов, сетевых вызовов и `poll/select/fcntl`; инициализация и
  доставка POSIX-сигналов вокруг каждого syscall.
- `port/src/deltaos/deltaos_extras.c` — raw-syscall, per-thread TP через
  TLS-слот ядра (ключ 15), POSIX-сигналы (sigaction/sigprocmask/pending/
  sigsuspend/sigaltstack/kill/tkill) и polling-futex (wait/wake/requeue,
  WAIT/WAIT_BITSET с таймаутом и `-EINTR`).
- `port/src/deltaos/deltaos_net.c` — UDP/IPv4 поверх `SYS_NET_*`: ARP,
  `socket/bind/connect/sendto/recvfrom/getsockname/getpeername/shutdown`,
  `setsockopt/getsockopt`, `poll/ppoll/select/pselect6`, `fcntl`.
- `port/arch/x86_64/pthread_arch.h` + `port/src/thread/x86_64/__set_thread_area.s`
  — thread pointer хранится в TLS-слоте потока ядра; `__deltaos_tp` —
  fallback для главного потока.
- `port/crt/crt1.c` — DeltaOS CRT: формирует argv/envp/auxv и вызывает
  `__libc_start_main`; поддерживает `delta_main(drive)` и `main(argc,argv)`.
- `port/src/thread/deltaos_clone.c` + `port/src/thread/x86_64/{clone.s,__unmapself.s}`
  — мост `__clone()` на `SYS_THREAD_CREATE`, per-thread TLS/TP и завершение
  потока через `SYS_THREAD_EXIT`; detached-потоки освобождают стек.

## Сборка

`make musl` (или автоматически при сборке целей, которым нужен musl):
`system/musl/build.sh` копирует upstream в `distr/musl/src`, накладывает
`port/`, запускает `configure`/`make` musl и устанавливает заголовки и
статическую `libc.a`/`crt1.o` в `distr/musl/install/`.

## Перенос подсистем на musl

- Все пользовательские программы (`meteorit*`, `deltaInit`, `deltaMediaDecoder`,
  `decoders-*`, `env-desktop`, `cmd`, `meteorit-wmshell` и др.) собираются с
  musl CRT1 и статической `libc.a`.
- Стандартные строковые функции (`memcpy/memset/strlen/...`) для программ
  и драйверов берутся из musl; `programs/common/string.o` остаётся только
  для ядра.
- POSIX-потоки и семафоры предоставляет musl. `libdelta` не экспортирует
  собственные `pthread_*`/`sem_*` при `DELTAOS_USE_MUSL`; заголовки
  `programs/common/pthread.h` и `semaphore.h` являются форвардерами к musl.
- `system/meteorit/src/llvmpipe.c` использует `pthread_t`/`pthread_create`
  из musl (в host-тесте — системный pthread).
- Драйверы `.drv` (`DRIVER_PACKAGE_TEMPLATE` и `compositor.drv`) собираются
  через `crt1.o` + `libc.a` musl, `driver_entry.o`, `libdelta.o`,
  `deltaipc.o` и `program.ld`; `crt0.o`/`string.o` для них больше не
  используются. Для musl CRT в `usrdrv`-sandbox разрешены только
  `SYS_THREAD_SELF`, `SYS_TLS_GET` и `SYS_TLS_SET`, а установка обработчиков
  сигналов (`SYS_SIGNAL`) выполняется лениво только при реальном `sigaction`,
  поэтому старт драйвера не нарушает sandbox.
- Ядро остаётся freestanding и не линкует musl runtime/TLS, но его базовые
  строковые хелперы (`memcpy/memmove/memset/memcmp/strlen/strchr/strchrnul`)
  теперь компилируются из `third_party/musl/src/string` с kernel CFLAGS и
  подключаются в `KERNEL_OBJECTS` как `musl_string_*.o` вместо
  `drivers/filesystem/fatfs/string.c`.

## Ограничения текущего порта

- Реализованы потоки (`clone`/pthread), futex (polling), базовые POSIX-сигналы
  (1–15; 32–64 — только локальный pending) и UDP/IPv4-сеть через `eth0`.
- TCP-сокеты, `listen/accept`, `socketpair` и `sendmsg/recvmsg` возвращают
  `-EPROTONOSUPPORT`/`-EOPNOTSUPP`: в ядре DeltaOS пока нет TCP-стека.
- `stat/fstat`, `uname`, `*at`-варианты stat пока возвращают `-ENOSYS`;
  базовые `open/read/write/lseek`, `mmap/brk`, `malloc`, `stdio`, `string`,
  `time` работают через DeltaOS.
- `clone3` и полноценный `fork` через `SYS_clone` не реализованы; pthread
  создаёт потоки через `SYS_THREAD_CREATE`.
- Для программ DeltaOS, которым нужен `libdelta`, musl-библиотека линкуется
  рядом: `delta_main` поддерживается DeltaOS CRT.
