# Разработка пользовательских программ для DeltaOS

Документ для тех, кто пишет программу под DeltaOS: минимальный пример,
контракт загрузки, системные вызовы, общая библиотека `libdelta` и
унифицированная сборка через верхний `Makefile`. Читать его удобно по
порядку: сначала §1–§2 (как устроена программа и её запуск), затем §4–§5
(системные вызовы и библиотека) и §6 (сборка).

Короткие пояснения к терминам, которые дальше встречаются постоянно:

- **ELF64** — стандартный формат исполняемых файлов для 64-битных систем;
  загрузчик DeltaOS понимает только 64-битный x86_64-ELF.
- **Системный вызов (syscall)** — способ попросить ядро выполнить действие
  (прочитать файл, выделить память, вывести строку). В DeltaOS вызов идёт
  инструкцией `syscall`, а номер вызова кладётся в регистр `RAX`.
- **`libdelta`** — небольшая библиотека-обёртка над системными вызовами:
  вместо ручного `syscall` программа вызывает обычные C-функции вроде
  `vga_print()`, `fs_open()`, `delta_alloc()`.
- **Ring0/ring3** — уровни привилегий процессора: ring0 — режим ядра,
  ring3 — пользовательский режим, в котором работают программы.
- **VFS** — виртуальная файловая система (единый слой над FAT32, exFAT,
  DeltaFS и устройствами); **IPC** — межпроцессное взаимодействие;
  **TUI** — текстовый интерфейс в окне терминала.

Эталонные программы в репозитории:

- `programs/hello/` — минимальная программа (один файл, без дополнительных
  исходников), на ней удобно проверять сборку и запуск;
- `programs/cfdisk/` — полноэкранный редактор разделов с интерфейсом
  официального util-linux cfdisk (2.42.4): меню, inline-диалоги, справка
  и дамп таблицы в sfdisk-скрипт; переиспользует ядерный парсер
  `drivers/filesystem/part.c` через `extra_sources.txt`. Раскладка
  адаптируется к `vga_screen_cols()`/`vga_screen_rows()`, меню
  переносится на две строки, а справка/список типов прокручиваются на
  небольших экранах; поддерживаются MBR и стандартный GPT (создание,
  удаление и запись с пересчётом CRC primary/backup); при нескольких
  дисках cfdisk открывает выбор диска (пункт `[Disks]`/клавиша `D`),
  также понимает `/dev/sdX` в качестве аргумента. CD/DVD-ROM (ATAPI)
  не редактируются и исключаются из выбора: при загрузке с CD без
  аргумента cfdisk автоматически открывает жёсткий диск;
- `programs/nano/` — текстовый редактор в стиле GNU nano на целых файлах
  (`SYS_FILE_READ`/`SYS_FILE_WRITE`) с Ctrl-хоткеями через `SYS_GET_MODS`;
  имя файла передаётся командной строкой: `./nano.elf /notes.txt`
  (открывает существующий файл или готовит к созданию новый);
- `programs/mc/` — двухпанельный файловый менеджер в стиле Midnight
  Commander: список каталогов (`SYS_READ_DIR`), навигация, просмотр файлов,
  `mkdir`/удаление, мышь через `SYS_MOUSE_STATE`; запускается как
  `./mc.elf` или `/programs/mc.elf`;
- `programs/fastfetch/` — порт fastfetch для DeltaOS на основе официального
  фронтенда `flashfetch` из fastfetch-cli/fastfetch (commit `aeac42e`, MIT):
  ASCII-логотип Linux и строки OS, Host, Kernel, Uptime, Packages, Shell,
  Resolution, Terminal, CPU, GPU, Memory, Colors берутся через новый
  `SYS_SYSINFO` (`delta_sysinfo()`); запуск — `./fastfetch.elf` или
  `/programs/fastfetch.elf`;
- `programs/btop/` — полноэкранный системный монитор в стиле btop++ на C:
  блоки CPU (суммарно и по ядрам, графики загрузки), памяти (RAM/куча),
  дисков (тома ФС, заполнение, скорость I/O), сети (netdev-интерфейсы
  `lcompat`) и процессов (PID, программа, потоки, CPU%, память, состояние;
  сортировка, фильтр, дерево, детали, SIGTERM/SIGKILL); меню (Esc/m),
  помощь (h/?, F1), опции (o/F2), пресеты 0–4 (p/P), темы
  Default/Dracula/Light/Mono, мышь, пауза и блокирующий `SYS_SLEEP_IDLE`.
  Данные берутся syscalls 208–214 через `delta_cpu_stats`/`delta_loadavg`/
  `delta_proc_info`/`delta_mem_stats`/`delta_disk_stats`/`delta_net_stats`/
  `delta_sleep_idle`; рамки/блоки/графики рисуются глифами `symbols.dfnt`.
  Запуск — `./btop.elf` или `/programs/btop.elf`; тест
  `make test-btop-qemu`;
- `programs/glcube/` — демонстрация OpenGL 1.1 (2D-фон + вращающийся
  освещённый текстурированный куб): в клиентском режиме этапа 5 создаёт
  полноэкранное окно Meteorit через `meteorit_init`/`meteorit_window_create`,
  блитит кадр в поверхность окна и отправляет `SURF_COMMIT`
  (`meteorit_window_present`); интерактивный режим читает ввод через
  `meteorit_poll_event` (`INPUT_EVENT`), `Esc` завершает программу.
  Прямой DRM-FB/page_flip из glcube убран; `extra_sources.txt` подключает
  `meteorit.c`, `meteorit_client.c`, `dgl.c`, `glu.c`.
- Тестовые и отладочные программы (`testmenu`, `ringtest`, `memipc`,
  `badvga`, `compat-test`, `fbprobe`, `lxdrv`, `udrv`, `meteorit-*-test`)
  из поставки удалены; `/programs/debug` больше не собирается и не
  упаковывается в образы. Ядро по-прежнему выполняет boot-camotect
  (`[done] load ...`, `[skip] ...`, `[fail] ...`,
  `BOOT SELF-TEST: PASS/FAIL`) до перехода в графический режим.

---

## 1. Модель исполнения: коротко и честно

Программа DeltaOS — это отдельный 64-битный ELF64-файл (`ET_EXEC`, x86_64,
little-endian, `ELFCLASS64`/`ELFDATA2LSB`), который ядро загружает в память
по команде shell и сразу передаёт ему управление (`kernel/elf.c`). Программы **не** линкуются в
ядро и не являются его частью.

Важные ограничения текущей реализации (не баг, а устройство):

- ELF-программы исполняются в ring3 на собственном адресном пространстве
  (собственный PDE index 1, свой CR3) с пользовательским стеком; доступ к
  supervisor-страницам ядра закрыт битом U/S, а указатели в сисколлах
  валидируются в пределах пользовательской области. Ring1/ring2 —
  логические классы `ringpolicy`, ограничения задаются матрицей syscall;
- user-space `fork`/`exec`/`wait` доступны через `delta_fork()`,
  `delta_exec()`, `delta_wait()` и POSIX-обёртки `fork/execv/waitpid/exit`;
  `fork` копирует пользовательские страницы (без CoW, включая mmap);
  `exec` принимает только путь; `pid` shell — 1, у запущенного ELF — `pid >= 2`;
- POSIX-совместимый слой (1.8.1) даёт `open/close/read/write/lseek`,
  `fork/execv/waitpid/exit`, `mmap/munmap` (анонимная память и
  read-only private file mapping) и `ioctl`; подробности и ограничения —
  `Documents/os/1.8.1-posix.md`;
- DeltaOS-вызовы (1.8.2) дают `delta_spawn`/`delta_yield`,
  `delta_ipc_send/recv`, `delta_create_file/directory/device/blockdev` и
  `delta_driver_load/unload` (встроенный реестр драйверов); подробности —
  `Documents/os/1.8.2-deltaos.md`;
- файловый ввод-вывод есть в двух видах: целыми файлами
  (`SYS_FILE_READ`/`SYS_FILE_WRITE`) и через дескрипторы
  (`SYS_OPEN`/`SYS_READ`/`SYS_WRITE`/`SYS_CLOSE`/`SYS_LSEEK`, §5) — файл
  при открытии читается в кучу ядра целиком, изменения сбрасываются на
  диск при `close()`;
- нет libc, `printf`, потоков и привычного `argv`: вывод и разбор строк —
  через `libdelta`; память — статические данные, стек и куча ядра
  (`SYS_MEM_ALLOC`/`SYS_MEM_FREE`/`SYS_MEM_REALLOC`, обёртки `delta_alloc`
  и т. п.); аргументы — одной строкой через `prog_args()`.

Загружаемая область и лимиты загрузчика (`kernel/elf.c`):

| Параметр | Значение |
|---|---|
| Базовый виртуальный адрес образа (`USER_VA_PROG_BASE`/`ELF_PROG_BASE`) | `0x400000` |
| Предел сегментов (`USER_VA_LOAD_LIMIT`/`ELF_LOAD_LIMIT`) | `< 0x1F00000` |
| Верх стека программы (`USER_VA_STACK_TOP`/`ELF_STACK_TOP`) | `0x1F00000` (32 страницы по 4 КиБ, нижняя — guard) |
| Страница контекста fork (`USER_VA_CTX_PAGE`/`ELF_CTX_PAGE`) | `0x1F10000` |
| MMIO/VRAM-okno (`USER_VA_MMIO_BASE..USER_VA_MMIO_LIMIT`) | `0x2000000..0x4000000` |
| Размер страницы | 4 КиБ |
| Буфер файла при загрузке | 2 МиБ (файл программы должен помещаться) |
| Тип ELF | `ELFCLASS64`, `ELFDATA2LSB`, `ET_EXEC`, `EM_X86_64` (62) |
| Сегменты | только `PT_LOAD`, точка входа внутри загруженного сегмента; пустые `PT_LOAD` (программа без `.data`/`.bss`) загрузчик пропускает |

Единый источник констант и проверок user VA — `kernel/user_va.h`
(SYS-005); `ELF_*` — совместимые алиасы.

---

## 2. Минимальная программа

Вся программа — каталог `programs/<имя>/` с исходниками и одна точка входа:

```c
#include "libdelta.h"

int delta_main(unsigned drive)   /* drive — аргумент от shell, см. §3 */
{
    vga_print("Hello!\n");
    serial_print("hello\n");
    return 0;                    /* возврат = выход в shell (SYS_EXIT) */
}
```

Полный рабочий пример с выводом номера диска, размера экрана и ожиданием
клавиши — `programs/hello/hello.c`. Никаких дополнительных файлов ему не
нужно: сборка описана в §6.

Правила точки входа:

- программа **обязана** определить `int delta_main(unsigned drive);`
  (объявлена в `programs/common/libdelta.h`, вызывается из общего
  `programs/common/crt0.S`);
- возвращаемое значение игнорируется: возврат из `delta_main` превращается
  в `SYS_EXIT`. Для немедленного выхода из глубины кода есть `delta_exit();`
- `main()` не используется — загрузчик прыгает на `_start` из `crt0.S`,
  который передаёт аргумент из регистра RDI в `delta_main` (вызов по
  контракту long mode, см. `programs/common/crt0.S`).

---

## 3. Контракт загрузки и аргумент

`elf_load_and_run(path, arg)` (`kernel/elf.h`, `kernel/elf.c`):

- читает файл целиком (до 2 МиБ), копирует каждый `PT_LOAD` по его
  `p_vaddr`, обнуляет хвост BSS (`p_memsz > p_filesz`) и прыгает на
  `e_entry` на отдельном стеке программы (верх `ELF_STACK_TOP` —
  `0x1F00000`, 32 страницы по 4 КиБ ниже верха);
- в RDI передаёт `arg` (длинный режим x86_64), первым слотом на стеке лежит
  «resume-адрес» в shell — этого достаточно, чтобы `crt0.S` мог вызвать
  `delta_main`.

Что такое `arg` сегодня: **физический номер диска** (0..15, см. §5),
разобранный shell из необязательного аргумента программы. Если аргумент не
задан, передаётся текущий диск shell (`fs_get_cur_drive()`).

Разбор аргумента в shell (`kernel/shell.c`, `parse_drive_arg`):

- первый аргумент после имени программы, если это каноническое имя
  диска (`./hello.elf sda`, `./cfdisk.elf sdb`, `/dev/sda`), трактуется как диск;
- **весь остальной хвост** командной строки shell кладёт в статический
  буфер, доступный программе через `SYS_GET_ARGS` (обёртка `prog_args()`).
  Это позволяет передать имя файла: `./nano.elf /notes.txt`;
- несуществующее устройство → `exec: no such device`;
- не являющийся именем диска аргумент (например, имя файла) не вызывает
  `usage`: он интерпретируется как аргумент программы;
- запуск возможен только для команд вида `./имя`, `имя.elf` или
  `/путь/имя.elf` (функция `is_elf_command`): голое `hello` без `./` и без
  суффикса `.elf` shell не запустит — `PATH` в DeltaOS нет;
- если файл не найден по указанному пути, shell ищет `<диск>:/programs/<базовое имя>`
  сначала на загрузочном томе (например `sr0:`), затем на остальных присутствующих
  томах, а также `/programs/<базовое имя>` на текущем томе; проверка существования
  выполняется без лишних сообщений, поэтому `./nano.elf` можно запускать, находясь
  на другом диске (`sda1`).

Запуск внутри DeltaOS:

```
deltaos> cd programs
deltaos> ./hello.elf
deltaos> ./cfdisk.elf sdb
deltaos> ./cfdisk.elf /dev/sdd
deltaos> /programs/cfdisk.elf C
deltaos> ./nano.elf /notes.txt
```

> Команды `cfdisk` без пути/суффикса в shell нет специально: программа
> запускается только как ELF из каталога программ, как и любая другая.

---

## 4. Системные вызовы (`syscall`/`sysret`)

Источник истины по номерам — `kernel/syscall.h`, реализация —
`kernel/syscall.c` (+ `kernel/syscall_asm.S`). Вызов:
`syscall`, номер в RAX, аргументы RDI, RSI, RDX, R10, R8, результат в
RAX; инструкция затирает RCX и R11 (в них CPU сохраняет RIP/RFLAGS на входе →
SYSRETQ). Кроме RAX/RCX/R11 все GP-регистры, пользовательский RSP и RFLAGS
(включая IF и DF) восстанавливаются; неканонические RIP/RSP уходят в fallback
`iretq`. Некорректные пользовательские указатели и длины отклоняются на
границе syscall с контрактным `-1`/`0`, не вызывая `#PF` в ядре; неизвестный
номер возвращает `-1`. Номера только добавляются в конец, старые не
переиспользуются. Регрессионный тест ABI — `programs/syscall_abi_test` и
`make test-syscall-qemu`.

| № | Имя | Аргументы → результат | Смысл |
|---|---|---|---|
| 1 | `SYS_EXIT` | (status) → не возвращается | Завершить программу с кодом status (фиксируется в `last_exit`), вернуться в shell |
| 2 | `SYS_PUT_CELL` | (x, y, char, fg, bg) | Написать одну текстовую ячейку VGA |
| 3 | `SYS_SCREEN_COLS` | — → cols | Видимая ширина консоли в ячейках |
| 4 | `SYS_SCREEN_ROWS` | — → rows | Высота консоли в ячейках |
| 5 | `SYS_POLL_KEY` | — → key/0 | Код клавиши PS/2 или 0, если клавиши нет |
| 6 | `SYS_CLEAR_SCREEN` | — | Очистить экран |
| 7 | `SYS_CURSOR_VISIBILITY` | (visible) | Показать/спрятать курсор |
| 8 | `SYS_WRITE_STRING` | (const char *) | Строка на VGA-консоль |
| 9 | `SYS_WRITE_SERIAL` | (const char *) | Строка в COM1 (serial) |
| 10 | `SYS_BLOCK_READ` | (drive, lba, buffer) → 1/0 | Читать сектор (512 байт) |
| 11 | `SYS_BLOCK_WRITE` | (drive, lba, buffer) → 1/0 | Писать сектор |
| 12 | `SYS_BLOCK_PRESENT` | (drive) → 1/0 | Диск присутствует |
| 13 | `SYS_BLOCK_SECTOR_COUNT` | (drive) → sectors | Секторов на диске (0, если нет) |
| 14 | `SYS_BLOCK_MODEL` | (drive, buffer, capacity) | Модель устройства в строку |
| 15 | `SYS_FS_INVALIDATE` | (drive) | Сбросить кэш FS/таблиц диска |
| 16 | `SYS_GET_CUR_DRIVE` | — → drive | Текущий физический диск shell |
| 17 | `SYS_DRIVE_FOR_LETTER` | (letter) → slot/-1 | Буква `C` → номер диска |
| 18 | `SYS_BLOCK_LETTER` | (drive) → 'A'.. или 0 | Номер диска → буква |
| 19 | `SYS_FILE_READ` | (path, buffer, capacity, *out_len) → 1/0 | Прочитать целый файл (до capacity байт); число байт — в *out_len |
| 20 | `SYS_FILE_WRITE` | (path, buffer, length) → 1/0 | Записать/пересоздать файл целиком |
| 21 | `SYS_GET_MODS` | — → flags | Состояние клавиш-модификаторов (`MOD_CTRL`/`MOD_SHIFT`/`MOD_CAPS`): PS/2 не кодирует Ctrl в ASCII, нужно для Ctrl-xotkeev |
| 22 | `SYS_GET_ARGS` | (buffer, capacity) → len | Строка-хвост командной строки после `<program.elf> [device]`, напр. имя файла для nano |
| 23 | `SYS_GET_TIME` | — → seconds | Unix-время по локальным часам RTC (0 при ошибке) |
| 24 | `SYS_GET_DATETIME` | (`struct sys_datetime *`) → 1/0 | Календарная дата/время и день недели (0=вс) |
| 25 | `SYS_GETPID` | — → pid | Идентификатор текущего процесса (shell/init — 1, дочерние ELF — ≥ 2) |
| 26 | `SYS_SLEEP` | (milliseconds) → 0 | Блокирующий сон: `wait_idle` задачи, тики уходят в простой CPU (как `SYS_SLEEP_IDLE`) |
| 27 | `SYS_YIELD` | — → 0 | Уступить процессор другой READY-задаче (кооперативный yield, `int 0x81`) |
| 28 | `SYS_MEM_ALLOC` | (size) → ptr/0 | Выделить память из кучи ядра |
| 29 | `SYS_MEM_FREE` | (ptr) | Освободить память кучи (`NULL` — no-op) |
| 30 | `SYS_MEM_REALLOC` | (ptr, size) → ptr/0 | Изменить размер выделения |
| 31 | `SYS_OPEN` | (path, flags) → fd≥3/-1 | Открыть/создать файл; флаги `SYS_O_*` |
| 32 | `SYS_READ` | (fd, buffer, count) → bytes/-1 | Чтение: fd 0 — клавиатура (блокирующе, байты/ANSI), ≥3 — файл |
| 33 | `SYS_WRITE` | (fd, buffer, count) → bytes/-1 | Запись: 1=VGA, 2=serial, ≥3 — файл |
| 34 | `SYS_CLOSE` | (fd) → 0/-1 | Закрыть; изменённый файл пишется на диск |
| 35 | `SYS_LSEEK` | (fd, offset, whence) → pos/-1 | Позиционирование (`SYS_SEEK_*`) |
| 36 | `SYS_STAT` | (path, *size, *is_dir) → 1/0 | Метаданные пути без открытия |
| 37 | `SYS_UNLINK` | (path) → 1/0 | Удалить файл или пустой каталог (FAT) |
| 38 | `SYS_MKDIR` | (path) → 1/0 | Создать каталог (FAT) |
| 39 | `SYS_RENAME` | (old, new) → 1/0 | Переименовать в пределах тома (FAT) |
| 40 | `SYS_SET_CURSOR` | (x, y) | Переместить курсор консоли (в fb — жёлтое подчёркивание) |
| 41 | `SYS_SCREEN_SAVE` | — | Сохранить экран и позицию курсора (TUI) |
| 42 | `SYS_SCREEN_RESTORE` | — | Вернуть сохранённый экран и курсор |
| 43 | `SYS_WAIT_KEY` | — → key | Блокирующее ожидание клавиши (код `ps2.h`, модификаторы — `SYS_GET_MODS`) |
| 44 | `SYS_READ_DIR` | (path, struct sys_dirent *, max_entries) → count/-1 | Перечислить каталог (имя/размер/is_dir) |
| 45 | `SYS_MOUSE_STATE` | (struct sys_mouse_info *) → 1/0 | Позиция, кнопки и счётчик пакетов PS/2-мыши |
| 46 | `SYS_GET_CWD` | (buffer, capacity) → len | Текущий каталог shell (абсолютный путь на томе) |
| 47 | `SYS_GETPPID` | — → ppid | PID родителя текущего процесса (0 для init) |
| 48 | `SYS_SETPGID` | (pid, pgid) → 0/-1 | Сменить группу процессов (pid 0 = текущий, pgid 0 = pid) |
| 49 | `SYS_GETPGID` | (pid) → pgid/-1 | Группа процесса (pid 0 = текущий) |
| 50 | `SYS_FORK` | — → pid/0/-1 | Создать процесс-потомок (0 в потомке) |
| 51 | `SYS_EXEC` | (path) → -1 при ошибке | Заменить образ текущего ELF (успех не возвращается) |
| 52 | `SYS_WAIT` | (pid, *status) → pid/-1 | Дождаться и пожинать потомка |
| 65 | `SYS_THREAD_CREATE` | (start, arg, trampoline) → tid/-1 | Создать user-поток в текущем процессе |
| 66 | `SYS_THREAD_EXIT` | (status) | Завершить текущий поток |
| 67 | `SYS_THREAD_JOIN` | (tid, *status) → 0/-1 | Дождаться и пожинать поток |
| 68 | `SYS_THREAD_SELF` | — → tid | Id текущего потока |
| 69 | `SYS_THREAD_DETACH` | (tid) → 0/-1 | Отсоединить поток |
| 70 | `SYS_TLS_GET` | (key) → value | TLS-значение текущего потока (ключи 0..15) |
| 71 | `SYS_TLS_SET` | (key, value) → 0/-1 | Установить TLS-значение текущего потока |
| 72 | `SYS_MUTEX_CREATE` | — → handle/-1 | Создать kernel-mytekc для pthread |
| 73 | `SYS_MUTEX_LOCK` | (handle) → 0/-1 | Захватить мутекс (блокирующий yield) |
| 74 | `SYS_MUTEX_TRYLOCK` | (handle) → 0/-1 | Попытаться захватить мутекс |
| 75 | `SYS_MUTEX_UNLOCK` | (handle) → 0/-1 | Освободить мутекс |
| 76 | `SYS_MUTEX_DESTROY` | (handle) → 0/-1 | Уничтожить handle мутекса |
| 77 | `SYS_SEM_CREATE` | (initial) → handle/-1 | Создать семафор |
| 78 | `SYS_SEM_WAIT` | (handle) → 0/-1 | Уменьшить счётчик (блокирующий yield) |
| 79 | `SYS_SEM_TRYWAIT` | (handle) → 0/-1 | Неблокирующее уменьшение счётчика |
| 80 | `SYS_SEM_POST` | (handle) → 0/-1 | Увеличить счётчик семафора |
| 81 | `SYS_SEM_DESTROY` | (handle) → 0/-1 | Уничтожить handle семафора |
| 82 | `SYS_PIPE` | `(int fds[2]) → 0/-1` | Создать pipe (read/write fd) |
| 83 | `SYS_SIGNAL` | (sig, handler) → 0/-1 | Установить обработчик сигнала |
| 84 | `SYS_KILL` | (pid, sig) → 0/-1 | Послать сигнал (pid 0 = текущий) |
| 85 | `SYS_SHM_CREATE` | (key, size) → shmid/-1 | Создать/найти shared memory |
| 86 | `SYS_SHM_ATTACH` | (shmid) → virt/0 | Замапить сегмент в процесс |
| 87 | `SYS_SHM_DETACH` | (addr) → 0/-1 | Снять маппинг сегмента |
| 88 | `SYS_SHM_DESTROY` | (shmid) → 0/-1 | Удалить сегмент |
| 89 | `SYS_MQ_CREATE` | (key) → mqid/-1 | Создать очередь сообщений |
| 90 | `SYS_MQ_SEND` | (mqid, type, buf, len) → 0/-1 | Отправить сообщение |
| 91 | `SYS_MQ_RECV` | (mqid, type, buf, cap) → len/-1 | Принять сообщение (type 0 = любой) |
| 92 | `SYS_MQ_DESTROY` | (mqid) → 0/-1 | Удалить очередь |
| 93 | `SYS_GET_CURSOR` | — → packed (x \\| y<<16) | Текущая позиция текстового курсора консоли |
| 94 | `SYS_SHELL_INIT` | — → 0 | Напечатать сводку/баннер shell и инициализировать writer ФС (ACPI уже инициализирован в kernel main) |
| 95 | `SYS_SHELL_CMD` | (const char *line) → 0 | Выполнить строку команды kernel-бэкендом shell |
| 96 | `SYS_UI_POLL` | — → wheel delta | Опросить мышь/статус-бар; вернуть и сбросить накопленное колесо мыши |
| 97 | `SYS_SCROLL` | (lines) → 1/0 | Прокрутить историю консоли (framebuffer); 0 — вернуть «живой» вид |
| 98 | `SYS_DELTA_STAT` | `(const char *path, object_info_t *out) → 1/0` | Метаданные VFS-объекта |
| 99 | `SYS_DELTA_GET_TYPE` | `(const char *path) → object_type_t` | Тип VFS-объекта (0 = `UNKNOWN`) |
| 115 | `SYS_MMAP` | `(const struct sys_mmap_args *) → addr/0` | Анонимный или read-only private file mapping (1.8.1) |
| 116 | `SYS_MUNMAP` | `(addr, length) → 0/-1` | Снять mmap-диапазон (в т.ч. частично) |
| 117 | `SYS_IOCTL` | `(fd, request, arg) → 0/-1` | TIOCGWINSZ (0–2), FIONREAD (файл), device/blockdev ioctl |
| 118 | `SYS_DELTA_SPAWN` | `(path, drive) → pid/-1` | Запустить дочерний ELF (ppid = вызывающий процесс) |
| 119 | `SYS_DELTA_IPC_SEND` | `(pid, type, data, len) → 0/-1` | Отправить сообщение в почтовый ящик процесса |
| 120 | `SYS_DELTA_IPC_RECV` | `(type, data, capacity) → len/-1` | Неблокирующе принять сообщение из своего ящика |
| 121 | `SYS_DELTA_CREATE_FILE` | `(path, mode) → 0/-1` | Создать пустой файл (существующий — ошибка) |
| 122 | `SYS_DELTA_CREATE_DIRECTORY` | `(path, mode) → 0/-1` | Создать каталог |
| 123 | `SYS_DELTA_CREATE_DEVICE` | `(path, dev, mode) → 0/-1` | Создать динамический `/dev/<name>` узел |
| 124 | `SYS_DELTA_CREATE_BLOCKDEV` | `(path, dev, mode) → 0/-1` | Создать `/disks/<name>` RAM-блочное устройство |
| 125 | `SYS_DELTA_DRIVER_LOAD` | `(path_or_name) → id/-1` | Активировать встроенный драйвер и его узлы |
| 126 | `SYS_DELTA_DRIVER_UNLOAD` | `(id) → 0/-1` | Выгрузить драйвер (если узлы не открыты) |
| 127 | `SYS_BSOD` | `(uint32_t code) → не возвращается` | Показать информативный BSOD с кодом и остановить CPU; из программы — `delta_bsod(code)` |
| 128 | `SYS_SELFTEST` | `(selftest id) → 0/1/2/-1` | Запустить kernel self-test: 0 PASS, 1 FAIL, 2 SKIP; из программы — `delta_selftest(id)` |
| 129 | `SYS_SET_PROG_ARGS` | `(const char *args) → 0/-1` | Задать аргументы для следующего self-spawn/exec (`delta_set_prog_args`) |
| 130–133 | `SYS_USERDRV_*` | — | user-space драйверы: регистрация, загрузка, выгрузка, информация |
| 134–137 | `SYS_LXMOD_*` | — | Linux-совместимые модули (lcompat) |
| 154 | `SYS_SHELL_INFO` | `(const char *cmd) → 1/0` | Диагностика/отладка ядра: `sched`, `smp`, `proc`, `vmem`, `heap`, `exc`, `dmesg`, `fonts`, `fonttest`, `drivers`, `usb`, `mouse`, `refresh [hz]`, `fault div0|gp|pf` |
| 155 | `SYS_DRM_INFO` | `(card, struct sys_drm_info *) → 1/0` | Информация о card0 (RPC к внешнему `drm-kms`) и возможностях (`delta_drm_info`) |
| 156 | `SYS_DRM_MODE_GET` | `(card, index, struct sys_drm_mode *) → 1/0` | Список режимов DRM/KMS (`delta_drm_mode_get`) |
| 157 | `SYS_DRM_SET_MODE` | `(card, const struct sys_drm_mode_req *) → 0/-1` | Mode setting через внешний `drm-kms` (Bochs VBE) (`delta_drm_set_mode`) |
| 158 | `SYS_DRM_FB_CREATE` | `(card, const struct sys_drm_fb_req *) → id/-1` | Выделить scanout-буфер в VRAM (`delta_drm_fb_create`) |
| 159 | `SYS_DRM_FB_DESTROY` | `(card, id) → 0/-1` | Освободить буфер (`delta_drm_fb_destroy`) |
| 160 | `SYS_DRM_FB_INFO` | `(card, id, struct sys_drm_fb_info *) → 1/0` | Геометрия, offset, phys и флаги буфера (`delta_drm_fb_info`) |
| 161 | `SYS_DRM_FB_MAP` | `(card, id) → user virt / 0` | Отобразить VRAM-буфер в процесс — direct GPU access (`delta_drm_fb_map`) |
| 162 | `SYS_DRM_FB_UNMAP` | `(card, id, addr) → 0/-1` | Снять отображение буфера (`delta_drm_fb_unmap`) |
| 163 | `SYS_DRM_FLIP` | `(card, id, flags) → 0/-1` | Page flip через VBE `Y_OFFSET` (`delta_drm_flip`) |
| 168 | `SYS_GET_UPTIME_MS` | `() → ms` | Миллисекунды с загрузки (`delta_uptime_ms`) |
| 177 | `SYS_INPUT_DEV_COUNT` | `() → count` | Число evdev-устройств (`delta_input_dev_count`) |
| 178 | `SYS_INPUT_DEV_INFO` | `(index, struct sys_input_dev_info *) → 1/0` | Тип/seat/caps/имя/путь устройства (`delta_input_dev_info`) |
| 179 | `SYS_INPUT_READ` | `(index, struct sys_input_event *, max) → count/-1` | Чтение evdev-событий (`delta_input_read`) |
| 180 | `SYS_INPUT_INJECT` | `(index, type, code, value) → 0/-1` | Инъекция события в виртуальное устройство (`delta_input_inject`) |
| 181 | `SYS_INPUT_DEV_CREATE` | `(name, type, seat) → index/-1` | Создать виртуальное устройство ввода (`delta_input_dev_create`) |
| 182 | `SYS_INPUT_DEV_DESTROY` | `(index) → 0/-1` | Удалить виртуальное устройство (`delta_input_dev_destroy`) |
| 205 | `SYS_DELTA_IPC_RECV_FROM` | `(type, data, capacity, *sender) → len/-1` | Неблокирующе принять сообщение и узнать отправителя (`delta_ipc_recv_from`) |
| 206 | `SYS_DELTA_IPC_WATCH_EXIT` | `(enable) → 0/-1` | Получать `IPC_MAIL_TYPE_PROC_EXIT` о завершении процессов (`delta_ipc_watch_exit`) |
| 207 | `SYS_SYSINFO` | `(struct sys_system_info *) → 1/0` | Сводка OS/CPU/RAM/диска/дисплея для fastfetch (`delta_sysinfo`) |
| 208 | `SYS_CPU_STATS` | `(index, struct sys_cpu_stat *) → 1/0` | Per-CPU тики busy/idle, switches/preempts, current_task, ready (`delta_cpu_stats`) |
| 209 | `SYS_LOADAVG` | `(struct sys_load_avg *) → 1/0` | Средние загрузки 1/5/15 (сотые доли) и running (`delta_loadavg`) |
| 210 | `SYS_PROC_INFO` | `(index, struct sys_proc_info *) → 1/0` | Слот процесса: pid/ppid/pgid/state/priority/ring/threads/cpu_ticks/mem_bytes/name (`delta_proc_info`) |
| 211 | `SYS_MEM_STATS` | `(struct sys_mem_stats *) → 1/0` | Память: total/used/free/available/cached/heap/swap, процессы/потоки (`delta_mem_stats`) |
| 212 | `SYS_DISK_STATS` | `(index, struct sys_disk_info *) → 1/0` | Присутствующий диск: имя/модель/объём/ФС/метка/заполнение/І-О-статистика (`delta_disk_stats`) |
| 213 | `SYS_NET_STATS` | `(index, struct sys_net_info *) → 1/0` | Netdev: имя/MAC/MTU/up/rx/tx байты/пакеты/ошибки (`delta_net_stats`) |
| 214 | `SYS_SLEEP_IDLE` | `(milliseconds) → 0` | Блокирующий сон: `wait_idle` задачи, тики уходят в простой CPU (`delta_sleep_idle`) |
| 215 | `SYS_DELTA_IPC_WAIT` | `(type, timeout_ms) → 1/0` | Блокирующее ожидание сообщения в своём ящике без опроса: `type=0` — любое, `timeout_ms=0` — без таймаута (`delta_ipc_wait`) |

**DeltaTerminal (cmd.elf), окно WM и shell-обработчик команд.** Цепочка запуска:
`boot -> kernel -> deltaInit -> meteoritd (WM) -> DeltaTerminal (cmd.elf) -> deltaos_comand_line_interpretator.elf`.
`deltaInit` проходит `sysinit -> boot -> graphics -> default`; на уровне
`graphics` автоматически стартует `meteoritd` (`etc/services/meteoritd.link`,
`level=graphics`), а старый `compositor.link` переведён в `level=manual`.
Сессией является `/system/bin/cmd.elf` (`etc/services/cmd.link`, `session=1`).

- `programs/cmd/main.c` (`/system/bin/cmd.elf`) — DeltaTerminal, системное графическое
  приложение командной строки (сессия `cmd.link`). При доступном `meteoritd` создаёт через
  `meteorit_tui` окно Meteorit (по умолчанию 960×624, по центру экрана).
  Оформление окна — Windows 98
  (рамка, заголовок, кнопки `_`/`[]`/`X`, перетаскивание, сворачивание и
  разворачивание) — рисует и обрабатывает сам `meteoritd`; тема задаётся
  CSS-файлом `/etc/wm.css`. Содержимое командной строки и вывод shell
  отображаются из теневой VGA-сетки
  (`SYS_VGA_SHADOW_MODE`/`SYS_SCREEN_SNAPSHOT`) в ячейки TUI. Ввод идёт
  через события Meteorit (`METEORIT_EVENT_KEY`/`MOUSE_*`/`CONFIGURE`/
  `CLOSE`); курсор ввода и указатель мыши рисует только WM, TUI/shell их не
  отрисовывают. Запуск команды из shell не блокирует цикл окна: cmd
  продолжает обновлять VGA-снимок, поэтому консольные приложения
  (`btop.elf`, `mc.elf`, `nano.elf`) отображаются, а ввод пробрасывается
  в их консольную очередь (syscall `SYS_KEY_INJECT`). Смена размера окна
  и update CONFIGURE перерисовывают содержимое без белого фона. Если
  `meteoritd`
  недоступен, остаётся legacy-текстовый режим через VGA/PS2.
  Он вызывает `SYS_SHELL_INIT` (очистка экрана, сводка CPU/RAM/диска,
  баннер и подключение FS-output), владеет prompt'om `[sda:/] deltaos> `
  (обновляется по `delta_get_cwd_locator`), построчным редактором,
  историей (10 записей), PgUp/PgDn и прокруткой колесом мыши, затем
  запускает `/system/bin/deltaos_comand_line_interpretator.elf` через `delta_spawn`.
- Настройки окна DeltaTerminal по умолчанию читаются из системного
  `/etc/dtty.conf` (`width`, `height`, опционально `x`, `y`, `title`;
  без `x`/`y` окно центрируется). Стиль WM хранится в `/etc/wm.css`
  (CSS custom properties: `--desktop-bg`, `--window-bg`, `--title-active-bg`,
  `--taskbar-h`, `--border-w` и др.; значения — `#RRGGBB`, `rgb(r,g,b)`,
  числовые `px`). `delta_config_read()` в
  `programs/common/libdelta.c` также поддерживает пользовательский путь
  `/user/<name>/config/<program>.conf` (ищется раньше системного); пока
  роли/пользователи не реализованы, используется системный файл в `/etc`.
- `programs/deltaos_comand_line_interpretator/deltaos_comand_line_interpretator.c` (`/system/bin/deltaos_comand_line_interpretator.elf`) — стандартный
  обработчик команд, аналог `sh`/`cmd`: не работает с клавиатурой, экраном,
  prompt'om и историей. Он принимает готовые строки от `DeltaTerminal` по DeltaIPC
  (`programs/common/dtty_proto.h`: `DTTY_IPC_CMD` фрагментами до 64 байт с
  NUL-терминатором, ответ `DTTY_IPC_DONE`), выполняет строку через
  `SYS_SHELL_CMD` и возвращает статус. Встроенные команды и запуск
  ELF-программ по-прежнему реализует kernel-бэкенд `kernel/shell.c`
  (`shell_boot`/`shell_run_command`); диагностика ядра доступна через
  `SYS_SHELL_INFO`.
- Окно командной строки DeltaTerminal рисует общий
  `meteorit_tui` (в т.ч. блочный курсор TUI и прокрутку PgUp/PgDn/колесом).
  Если `deltaInit`/`cmd.elf` отсутствуют (например, CD-only
  медиа без системных ELF), ядро откатывается на встроенный цикл `shell_main`.
- Если `DeltaTerminal` (`cmd.elf`) не находит `deltaos_comand_line_interpretator.elf` или обработчик завершился, он
  пересоздаёт его и продолжает обслуживать консоль.
- Тест цепочки: `make test-dtty-qemu` (`tests/test_dtty_qemu.py`) —
  проверяет автозапуск `meteoritd`, Win98-pamky/заголовок/панель задач,
  `/etc/wm.css`, курсор WM и отсутствие курсора shell, обновление prompt'a,
  историю (Up+Enter), команды `ls`/`cd`/`pwd`/`help`; `make test-meteoritd-qemu`
  проверяет демон WM, pid-файл, page flip, сводку системы/приложений на
  панели задач и окно на экране.

Писать `syscall` руками не нужно: используйте обёртки из `libdelta` (§5).
Kernel-API процессов (`proc_fork`/`proc_exec`/`proc_start`/`proc_wait`/
`proc_exit`, `proc_spawn_elf`/`proc_user_fork_current`/`proc_user_exec_current`,
`proc_user_thread_create`) находится в `kernel/process.h`; пользовательские
ELF работают в изолированных адресных пространствах с `pid >= 2` и
общаются с ядром через `syscall`/`sysret` (см. `Documents/os/1.5.1-processes.md`).
Потоки, TLS и синхронизация: `programs/common/pthread.h` и
`programs/common/semaphore.h` (`pthread_create/join/detach`, `pthread_mutex_*`,
`pthread_getspecific/setspecific`, `sem_*`), kernel-API —
`Documents/os/1.5.2-threads.md`.
IPC: `programs/common/libdelta.h` (`delta_pipe`, `delta_signal`, `delta_kill`,
`delta_shm_*`, `delta_mq_*`), kernel-API — `kernel/ipc.h` и
`Documents/os/1.6.1-ipc.md`.
DeltaIPC: `programs/common/deltaipc.h` (протокол `DIPC`, `dip_writer_t`/
`dip_reader_t`, `dip_dbus_*`, `dip_send`/`dip_recv`) — см.
`Documents/os/1.6.2-deltaipc.md`.
Wayland: `programs/common/deltaway.h` (wire-кодек, `wl_server_t`/
`wl_client_state_t`, backend ops), `deltaway.c` (протокол) и
`deltaway_drm.c` (интеграция DRM WM, SHM→FB и ввод) — см.
`Documents/os/4.2.1-wayland-core.md` и
`Documents/os/4.2.2-wayland-extensions.md`.
Meteorit SDK (`/system/include/meteorit/{meteorit,mgl}.h`,
`system/meteorit/src/{meteorit.c,meteorit_client.c,mgl.c}`): клиентский
режим этапа 5 через DeltaIPC — `meteorit_init` находит PID в
`/system/services/meteoritd/pid`, `window_create` выделяет kernel shm и отправляет
`ACQUIRE_DISPLAY`/`CREATE_SURFACE`/`ATTACH_MEM`/`FOCUS`, `window_present` —
`COMMIT`/`FRAME_DONE`; `window_fence`/`window_wait_fence` опрашивают
`FENCE_WAIT` (`OK/BUSY/TIMEOUT/STALE_GEN`), `poll_event` принимает
`INPUT_EVENT`, при рестарте `meteoritd` выполняется пересоздание surface.
MGL: `mglCreateContextWindow`/`mglAttachWindow`, `mglSwapBuffers` отправляет
`SURF_COMMIT`; заголовки `GL/*.h` и `mesa/` сохранены как эталон API.
Подробности — `Documents/os/4.5-meteorit-sdk.md`; тесты —
`make test-meteorit-sdk`, `make test-meteorit-client-qemu`,
`make test-meteorit-lifecycle-qemu`, `make test-meteorit-swapchain-qemu`,
`make test-gl-qemu`.
Input: `kernel/input.h` (`input_device_*`, `input_read`, `input_inject`),
`programs/common/dinput.h` (keymap EN/RU, IME, `dinput_router_t` и
multi-seat), `programs/common/libdelta.h` (`delta_input_*`), syscall
177–182, `/dev/input/eventN` — см. `Documents/os/4.3.1-input-devices.md` и
`Documents/os/4.3.2-input-processing.md`.
Композитор: `/system/services/compositor/compositor.elf` (`programs/compositor/main.c`),
`compositor.drv` (`drivers/system/services/compositor/main.c`) и его манифест
`compositor.dsys` (парсер `programs/common/dsys.{h,c}`) — см.
`Documents/os/4.3-compositor.md`.
VFS: `programs/common/libdelta.h` и `drivers/filesystem/vfs.h`
(`object_type_t`, `object_info_t`, `delta_stat`, `delta_get_type`,
`delta_is_*`) — см. `Documents/os/1.7.1-vfs.md`.
DeltaFS: `drivers/filesystem/deltafs.h` (формат, inode table, CoW,
транзакции и журнал; 1.7.3 — файловый API, ACL, xattr; 1.7.4 — API
директорий, cwd и рекурсивные операции), `deltafs_vfs.h` и `deltafs_crypt.h`
(AES-256-XTS) — см. `Documents/os/1.7.2-deltafs.md`,
`Documents/os/1.7.3-files.md` и `Documents/os/1.7.4-dirs.md`.
Устройства: `drivers/filesystem/devfs.h` и `drivers/filesystem/block.h`
(`blockdev_info_t`, `delta_device_*`, `delta_blockdev_*`, `/disks`, `/dev`),
syscall 100–110 — см. `Documents/os/1.7.5-devices.md`.
POSIX-слой: `programs/common/posix.h` (`open/close/read/write/lseek`,
`fork/execv/waitpid/exit`, `mmap/munmap`, `ioctl`), обёртки
`delta_posix_*`/`delta_mmap`/`delta_munmap`/`delta_ioctl` в `libdelta`,
syscall 115–117 — см. `Documents/os/1.8.1-posix.md`.
DeltaOS-вызовы: `delta_spawn`, `delta_yield`, `delta_ipc_send/recv`,
`delta_create_file/directory/device/blockdev`, `delta_driver_load/unload`,
syscall 118–126, реестр `kernel/driver.{h,c}` и динамические узлы
`devfs` — см. `Documents/os/1.8.2-deltaos.md`.
Если добавляешь новый сисколл в ядро — см. §9.

---

## 5. Библиотека `libdelta` (общая для всех программ)

`programs/common/libdelta.{h,c}` линкуется в каждую программу автоматически
(подробности — §6) и предоставляет те же имена, что использует код ядра:

```c
#include "libdelta.h"
```

### Консоль и клавиатура

```c
void vga_put_cell(int x, int y, char c, unsigned short fg, unsigned short bg);
unsigned vga_screen_cols(void);   /* 80 в текстовом режиме, 85 в графическом 1024x768 */
unsigned vga_screen_rows(void);   /* 25 в текстовом режиме, 32 в графическом 1024x768 */
void vga_clear_screen(void);
void vga_cursor_set_visibility(int visible);
vga_print(s);                     /* только VGA */
serial_print(s);                  /* только COM1 */
int keyboard_poll_key(void);      /* 0 — нет клавиши (ASCII или KEY_*) */
int keyboard_wait_key(void);      /* блокирующе ждёт клавишу (ASCII или KEY_*) */
int delta_read_dir(const char *path, struct sys_dirent *entries,
                   unsigned max_entries); /* count или -1 */
int delta_mouse_state(struct sys_mouse_info *out); /* позиция/кнопки PS/2-мыши */
int delta_get_cwd(char *buffer, unsigned capacity); /* текущий каталог */
```

Примечания:

- `vga_put_cell`: координаты в ячейках; строка 0 — статус-бар shell,
  полноэкранные программы её не трогают (см. `cfdisk`);
- `vga_print`/`serial_print` пишут в разные места — для отладки вызывай обе;
- коды клавиш: ASCII для обычных символов, `KEY_UP`…`KEY_DEL` (`0x101`…`0x10A`)
  и `KEY_F1`…`KEY_F12` (`0x10B`…`0x116`), объявлены в `libdelta.h`, для
  расширенных; Enter — `'\n'`/`'\r'`, ESC — `27`;
- полноэкранные программы не должны хардкодить 80×25: `cfdisk` пересчитывает
  заголовок/таблицу/меню/подсказки от `vga_screen_cols()/rows()`, `mc`
  пересчитывает геометрию (`update_geometry()`, буфер 160×50) при старте и
  изменении размера, `btop` строит сетку 96×42 из `vga_put_cell_cp` и
  перерисовывает только изменившиеся ячейки, `nano` берёт `LINES`/`COLS` из VGA и поддерживает
  `wresize`/`resizeterm`, а shell корректирует перенос строки ввода при
  прокрутке консоли; строка 0 остаётся статус-баром shell.

### Блочные устройства

Внутренние слоты (`drivers/filesystem/block.h`): 0–3 IDE, 4–11 AHCI,
12–13 флоппи, 14–15 программные RAID; размер сектора всегда 512 байт.
Пользовательские имена везде канонические: `sda`, `sdb`, … для жёстких
дисков, `sda1`, `sdb2` для разделов, `sr0` для CD/DVD, `fd0`, `md0`;
для имён с цифрой на конце разделитель `p` (`nvme0n1p1`, `md0p1`).

```c
int      block_present(unsigned drive);
uint32_t block_sector_count(unsigned drive);
void     block_model(unsigned drive, char *buf, unsigned cap);
int      block_read(unsigned drive, uint32_t lba, void *buf);
int      block_write(unsigned drive, uint32_t lba, const void *buf);
int      block_kind(unsigned drive);              /* enum block_kind */
void     block_name(unsigned drive, char *buf, unsigned cap); /* "sda", "sr0", "md0" */
void     block_part_name(unsigned drive, unsigned part, char *buf, unsigned cap); /* "sda1", "nvme0n1p1" */
int      block_resolve_name(const char *name, unsigned *drive, unsigned *part); /* "sda1" -> слот/раздел */
unsigned fs_get_cur_drive(void);                  /* текущий диск shell */
void     fs_invalidate_drive(unsigned drive);     /* после ручной правки таблиц! */
```

`fs_invalidate_drive` обязателен после записи новой таблицы разделов с диска:
иначе shell и FS продолжат работать со старым кэшем (так делает `cfdisk`).

### Файлы

С версии с сисколлами 19/20 программа может читать и писать **целые файлы**
на текущем томе shell (FAT32/exFAT/DeltaFS). Пути — как в shell: относительно
текущей директории, либо с префиксом `sda:/...` / `sda1:/...` (или `/dev/sda1:...`). NTFS доступна
только на чтение (запись вернёт 0).

```c
int fs_file_read(const char *path, void *buffer, unsigned capacity,
                 unsigned *out_len);   /* *out_len — факт. число байт; можно NULL */
int fs_file_write(const char *path, const void *buffer, unsigned length);
```

- `fs_file_read` копирует до `capacity` байт и кладёт реальный размер в
  `*out_len`; файл больше буфера или является директорией — вернёт 0;
- `fs_file_write` создаёт файл (или перезаписывает/усекает существующий)
  заданным содержимым целиком; NTFS — только чтение.

### Дескрипторы файлов, память и время

Потоковый интерфейс поверх тех же файлов (файл читается в кучу ядра при
`fs_open`, изменения сбрасываются на диск при `fs_close`):

```c
int fs_open(const char *path, int flags);   /* fd ≥ 3 или -1; SYS_O_* */
int fs_read(int fd, void *buffer, unsigned count);   /* байт или -1 */
int fs_write(int fd, const void *buffer, unsigned count);
int fs_close(int fd);                        /* 0/-1; пишет изменённый файл */
int fs_seek(int fd, int offset, int whence); /* новая позиция или -1 */
int fs_stat(const char *path, unsigned *size, int *is_dir); /* 1/0 */
int fs_unlink(const char *path);             /* файл или пустой каталог */
int fs_mkdir(const char *path);
int fs_rename(const char *old_path, const char *new_path);

/* POSIX-совместимые обёртки (1.8.1): стандартные имена open/read/write/
 * fork/execv/waitpid/exit/mmap/munmap/ioctl подключаются через
 * programs/common/posix.h; доступны и delta_posix_*/delta_mmap/delta_ioctl. */
#include "posix.h"

void delta_set_cursor(int x, int y);   /* позиция курсора консоли */
void delta_screen_save(void);           /* TUI: снимок экрана shell */
void delta_screen_restore(void);        /* TUI: вернуть снимок */
```

`fs_write(1, buf, n)` пишет прямо на VGA, `fs_write(2, ...)` — в COM1.
`fs_read(0, buf, n)` читает клавиатуру (блокирующе): возвращает байты
следующего события, расширенные клавиши приходят ANSI-последовательностями
(`ESC [ A/B/C/D` для стрелок, `ESC [ 3~` для Del и т. п.), Ctrl+буква —
кодом 1..26; хвост последовательности переносится в следующий `read`.
Сырой код клавиши без преобразования дают `keyboard_poll_key()` /
`keyboard_wait_key()`. Открытый файл ограничен 4 MiB.

```c
void *delta_alloc(unsigned size);   /* куча ядра, NULL при нехватке */
void  delta_free(void *ptr);
void *delta_realloc(void *ptr, unsigned size);

uint32_t delta_time(void);          /* Unix-время по RTC, 0 при ошибке */
int delta_datetime(struct sys_datetime *out);  /* weekday: 0=вс */
int delta_getpid(void);             /* PID текущего процесса */
int delta_getppid(void);            /* PID родителя (0 у init) */
int delta_setpgid(int pid, int pgid); /* сменить группу процессов */
int delta_getpgid(int pid);         /* группа процесса */
void delta_sleep(unsigned milliseconds);
void delta_yield(void);
```

### IPC (1.6.1)

```c
int delta_pipe(int fds[2]);                 /* read fd, write fd или -1 */
int delta_signal(int sig, void (*handler)(int)); /* IPC_SIGUSR1/SIGUSR2/SIGTERM */
int delta_kill(int pid, int sig);           /* pid 0 = текущий */
int delta_shm_create(unsigned key, unsigned size); /* shmid или -1 */
void *delta_shm_attach(int id);             /* адрес или NULL */
int delta_shm_detach(void *addr);
int delta_shm_destroy(int id);
int delta_mq_create(unsigned key);          /* mqid или -1 */
int delta_mq_send(int id, unsigned type, const void *data, unsigned len);
int delta_mq_recv(int id, unsigned type, void *data, unsigned capacity);
int delta_mq_destroy(int id);
```

### DeltaOS-специфичные вызовы (1.8.2)

```c
int delta_spawn(const char *path, unsigned drive);
int delta_ipc_send(int pid, unsigned type, const void *data, unsigned len);
int delta_ipc_recv(unsigned type, void *data, unsigned capacity);
int delta_create_file(const char *path, unsigned mode);
int delta_create_directory(const char *path, unsigned mode);
int delta_create_device(const char *path, unsigned dev, unsigned mode);
int delta_create_blockdev(const char *path, unsigned dev, unsigned mode);
int delta_driver_load(const char *path_or_name);
int delta_driver_unload(int id);
void delta_bsod(uint32_t code);
```

`delta_yield()` уже доступен (см. выше). `delta_create_device` принимает
`DELTA_DEV_NULL`/`DELTA_DEV_ZERO`; `delta_create_blockdev` — размер
RAM-диска в 512-байтных секторах (0 = 8, максимум 16). Встроенные
драйверы: `ramdisk` (`/disks/ram0`) и `nullchar` (`/dev/drvnull`);
повторная загрузка/выгрузка занятого драйвера возвращают -1.
Подробности — `Documents/os/1.8.2-deltaos.md`.

Концы pipe читаются/пишутся через `fs_read()`/`fs_write()`/`fs_close()`.
`delta_mq_recv` с `type == 0` принимает сообщение любого типа; при пустой
очереди возвращает `-1`. Сигналы доставляются синхронно на возврате
syscall; `SIG_DFL`/`SIG_IGN` (`0`/`1`) не вызывают пользовательский
обработчик. Подробности и лимиты — `Documents/os/1.6.1-ipc.md`.

### DeltaIPC (1.6.2)

`programs/common/deltaipc.{h,c}` линкуется в программы автоматически и
даёт бинарный протокол поверх message queues и shared memory:

```c
#include "deltaipc.h"

int dip_send(int mqid, const dip_frame_t *frame, const void *body,
             uint32_t body_len);
int dip_recv(int mqid, dip_frame_t *frame, void *body, uint32_t body_cap,
             uint32_t *body_len_out);

dip_writer_t w; dip_writer_init(&w, buf, cap);
dip_put_u32(&w, 42); dip_put_str(&w, "text");
/* чтение: dip_reader_t, dip_get_u32/dip_get_str/dip_get_slice */

dip_dbus_message_t msg;
dip_dbus_message_init(&msg, DIP_MSG_CALL, name_id, serial,
                      "/path", "iface", "Member");
dip_dbus_encode(&msg, &frame, body, sizeof(body), &body_len);
dip_dbus_decode(&frame, body, body_len, &out);
```

Заголовок `DIPC` — 16 байт; тела до 48 байт едут inline в MQ (лимит 64
байта), больше 48 — через SHM-дескриптор. D-Bus адаптер семантический
(CALL/RETURN/SIGNAL/ERROR + path/interface/member/destination/args) и не
является wire-совместимым с libdbus. Подробности, лимиты и тесты —
`Documents/os/1.6.2-deltaipc.md`.

### VFS и типизированные объекты (1.7.1)

```c
#include "libdelta.h"

object_info_t info;
int ok = delta_stat_into("/path", &info); /* 1/0 */
object_info_t *p = delta_stat("/path");   /* статический буфер или NULL */
object_type_t t = delta_get_type("/path"); /* OBJ_TYPE_* */
if (delta_is_file("/path")) { /* ... */ }
if (delta_is_directory("/path")) { /* ... */ }
```

`object_info_t` — POD-ctpyktypa (`type`, `flags`, `size`, `permissions`,
`owner_uid/gid`, `created/modified/accessed`, `reserved`, `name[64]`),
передаваемая через syscall 98; `delta_stat()` возвращает указатель на
внутренний буфер программы (перезаписывается следующим вызовом).
`delta_get_type()` возвращает `OBJ_TYPE_UNKNOWN` для отсутствующего пути.
Типы: `FILE`, `DIRECTORY`, `VOLUME`, `DEVICE`, `BLOCKDEV`, `SOCKET`,
`PIPE`. Подробности — `Documents/os/1.7.1-vfs.md`.

### Клавиши-модификаторы

```c
unsigned keyboard_mods(void);   /* MOD_CTRL | MOD_SHIFT | MOD_CAPS */

#define MOD_CTRL   1
#define MOD_SHIFT  2
#define MOD_CAPS   4
```

PS/2-драйвер отдаёт для Ctrl+буква **обычный ASCII** (без кодирования Ctrl),
поэтому полноэкранной программе, где нужны Ctrl-хоткеи (nano: `^O`, `^X`, `^G`),
следует читать модификатор отдельно: `keyboard_mods()` + `keyboard_poll_key()`
(см. `programs/nano/nano.c`). Ввод доступен всем программам через syscall
(`SYS_POLL_KEY`/`SYS_WAIT_KEY`/`SYS_READ(0)`); события буферизуются в
ограниченной очереди PS/2-драйвера, а в один момент времени программу
обслуживает только она (shell ждёт её завершения). Системных привилегий
между процессами пока нет, поэтому защита «один владелец клавиатуры»
опирается на модель исполнения, а не на права доступа.

### Аргумент командной строки

```c
unsigned prog_args(char *buffer, unsigned capacity);
```

Копирует хвост командной строки (всё после `<программа.elf> [device]`) в
`buffer`. Например, `./nano.elf /notes.txt` кладёт сюда `/notes.txt`. Это
удобный способ передать имя файла, адрес, режим и т.п., не трогая ядро.

### Строковые функции

В каждую программу автоматически линкуется `drivers/filesystem/fatfs/string.c`:
`memcpy`, `memmove`, `memset`, `memcmp`, `strlen`, `strchr`
(заголовок — через `libdelta.h`). Плюс `libgcc` (целочисленная арифметика).
Больше библиотек нет: `printf`/`malloc` придётся написать самим
(арифметику чисел — см. `print_u32` в `programs/hello/hello.c`).

---

## 6. Унифицированная сборка (Makefile сам всё находит)

Верхний `Makefile` устроен так, что **для простой программы править его
не нужно**:

### 6.1 Раскладка каталогов

```
programs/
├── common/                 # общее для всех программ, программой НЕ является
│   ├── crt0.S              # _start -> delta_main(drive) -> SYS_EXIT
│   ├── program.ld          # 64-битный линкер-скрипт (addr 0x400000, text/data)
│   ├── libdelta.h/.c       # обёртки над syscall/sysret (§5)
│   ├── deltaipc.h/.c       # DeltaIPC: протокол, сериализация, D-Bus (§5)
│   ├── deltaway.h/.c       # Wayland-протокол: wire, wl_display/registry/surface/shm/xdg_shell
│   ├── deltaway_drm.c      # Wayland backend: DRM WM, SHM→FB, клавиатура/мышь
│   ├── dinput.h/.c         # input: keymap EN/RU, IME, routing, multi-seat
│   ├── dsys.h/.c           # разбор системного манифеста *.dsys
│   └── (string.c берётся из drivers/filesystem/fatfs/string.c)
├── hello/
│   └── hello.c             # ← программа: все *.c/*.S/*.s в корне этого каталога
├── cfdisk/
│   ├── cfdisk.c
│   └── extra_sources.txt   # ← доп. исходники (см. ниже)
├── fastfetch/
│   ├── fastfetch_port.c    # DeltaOS-порт официального flashfetch
│   ├── vendor/fastfetch/   # официальный источник, лицензия и логотип
│   └── extra_sources.txt
├── compositor/
│   └── main.c              # /system/services/compositor/compositor.elf (Wayland/DRM/input)
└── *.elf                   # собранные программы ИЛИ готовые ELF вручную
```

### 6.2 Из исходников (автоматически)

1. Создай каталог `programs/<имя>/` с именем из `[a-z0-9_-]`.
2. Положи в корень каталога все файлы `*.c`/`*.S`/`*.s` программы
   (подкаталоги автоматически не подхватываются) и, если нужно, заголовки —
   каталог своей программы добавляется в `-I` автоматически.
3. Определи `int delta_main(unsigned drive)`.
4. Собери: `make programs` (только программы) или `make` / `make -j4`
   (ядро + программы + образ диска).

Makefile сам: найдёт каталог, скомпилирует каждый исходник в
`distr/programs/<имя>/<базовое имя>.o` (флаги `PROG_CFLAGS`: `-m64
-ffreestanding -nostdlib -Os -msse -msse2 -mno-mmx -mno-red-zone
-msoft-float -fno-pie -fno-pic -fcf-protection=none -ffunction-sections
-fdata-sections`; `.S`/`.s` — `gcc -m64 -fno-pie -fno-pic`), прилинкует
`ld -m elf_x86_64 -T programs/common/program.ld --gc-sections` общие
`crt0.o`/`libdelta.o`/`string.o` из `programs/common/` и 64-битный `libgcc`
(`$(CC) -m64 -print-libgcc-file-name`), положит результат в
**`programs/<имя>.elf`**. При следующей сборке образа диска
(`make`) этот файл автоматически попадёт на FAT32-диск в
`/programs/<имя>.elf`; отдельного каталога `/programs/debug` нет.

> Базовые имена исходников внутри одной программы должны быть уникальны:
> объект называется по базе файла (`foo.c` и `sub/foo.c` из `extra_sources`
> столкнутся в `foo.o`).

### 6.3 Дополнительные исходники: `extra_sources.txt`

Если программе нужен код вне её каталога (например, переиспользовать
существующий freestanding-модуль ядра, который работает только через
`block_*`/`libdelta`), создай `programs/<имя>/extra_sources.txt`:

```
# комментарии начинаются с #, пустые строки игнорируются
drivers/filesystem/part.c
```

- один путь от корня репозитория на строку;
- исходник компилируется теми же флагами в `distr/programs/<имя>/<база>.o`
  и линкуется в программу;
- ограничение: такой код не должен зависеть от внутренностей ядра
  (прямых вызовов драйверов и т.п.), иначе в программе он просто не
  слинкуется. Пример — `programs/cfdisk/extra_sources.txt`: парсер таблиц
  разделов полностью работает поверх `block_read`/`block_write` из §5.

### 6.4 Замены по умолчанию

Каталог программы может переопределить общие файлы, положив рядом свои:

| Файл в `programs/<имя>/` | Что заменяет |
|---|---|
| `program.ld` | общий `programs/common/program.ld` |
| `crt0.S` | общий `programs/common/crt0.S` (точка входа `_start`) |
| `libdelta.c` | общий `libdelta.o` (свой набор обёрток) |
| `string.c` | общий `string.o` (свои строковые функции) |

Остальные общие объекты при этом подбираются как обычно. Нужна такая замена
редко; для обычной программы достаточно §6.2.

### 6.5 Готовая (prebuilt) программа

Если ELF уже собран (вручную своей командой `ld`/`gcc`, или взят из другого
места), просто положи его в `programs/<имя>.elf`. При сборке образа диска
Makefile скопирует его в `/programs/<имя>.elf` **без пересборки** — так же,
как и собранные из исходников программы.

Требования к готовому ELF — те же, что к собранному (§1): ELF64 LE
(`ELFCLASS64`, `ELFDATA2LSB`), `ET_EXEC`, `EM_X86_64` (62), сегменты
`PT_LOAD` в пределах `0x400000`..`0x1F00000` (4-КиБ страницы), точка входа
`_start`, программа определяет `delta_main(unsigned)`.

Пример ручной сборки (64-битный линкер-скрипт `programs/common/program.ld`;
адрес `0x400000` — базовый виртуальный адрес пользовательского образа
x86_64):

```bash
gcc -m64 -ffreestanding -nostdlib -Os -fno-pie -fno-pic \
    -Iprograms/common -I. -Ikernel -Idrivers -Idrivers/filesystem \
    -c programs/hello/hello.c -o hello.o
gcc -m64 -fno-pie -fno-pic -c programs/common/crt0.S -o crt0.o
ld -m elf_x86_64 -T programs/common/program.ld --gc-sections \
    hello.o crt0.o distr/programs/common/libdelta.o \
    distr/programs/common/string.o `gcc -m64 -print-libgcc-file-name` \
    -o programs/hello.elf
```

Нюансы:

- если одновременно есть каталог `programs/<имя>/` с исходниками **и**
  `programs/<имя>.elf`, побеждает сборка из исходников: файл будет
  пересобран при изменениях исходников (готовый ELF с тем же именем не
  нужен — источник истины в этом случае каталог);
- `make clean` удаляет только собранные из исходников `programs/*.elf`
  и каталог `distr/`; готовые ELF, положенные вручную без каталога
  исходников, очистка не трогает;
- в образ `distr/simple_disk.img` (цель `make`, запуск `make run`), ISO
  (`make iso`) и UEFI-образ (`make uefi`) попадают **все**
  `programs/*.elf` в `/programs/`; `/programs/debug` не создаётся, а
  тестовые программы в `programs/` не входят.

### 6.6 Цели Makefile

| Команда | Что делает |
|---|---|
| `make programs` | Собрать все программы из `programs/` в `programs/*.elf` |
| `make` (`all`/`build`/`image`) | Ядро + программы + образ FAT32-диска: приложения в `/programs/` |
| `make run` / `make run-headless` | Собрать и запустить образ в QEMU |

Сборка работает из любого каталога: `make -f /path/to/deltaos/Makefile programs`.

---

## 7. Запуск и отладка

```
make -j4            # собрать ядро, программы и образ
make run            # QEMU с окном
make run-headless   # без окна; вывод в debugcon — в stdio
```

Программа из shell — см. §3. Для отладки:

- ранний вывод до очистки экрана: продублируй сообщение в serial
  (`serial_print`), он не затрётся перерисовкой VGA. Чтобы видеть COM1
  в терминале при headless-запуске, добавь перенаправление serial,
  например: `make run-headless QEMU_FLAGS_EXTRA="-serial stdio"`;
- диагностика ELF на хосте: `file programs/<имя>.elf`,
  `readelf -h -l programs/<имя>.elf` (проверь `ELF64`, `x86-64`,
  `EXEC`, `Entry point` в районе `0x400000`, сегменты `LOAD` в пределах
  `0x400000`..`0x1F00000`), `nm`/`objdump -d` — обычным хостовым `binutils`,
  файл не stripped по умолчанию;
- на xoct-Linux программа не запускается: она говорит с ядром DeltaOS
  через `syscall`/`sysret` с нашими номерами сисколлов, а не с Linux;
- краш программы выглядит как зависание системы (ring 0, §1): сужай
  проблему ранними serial-сообщениями и проверяй указатели/границы
  на совесть, особенно в `block_read`/`block_write`.

- тестовые программы в поставку не входят; для проверки BSOD из shell
  используйте команду `fault` или системный `SYS_BSOD` (`delta_bsod(code)`).
  BSOD рисует полноэкранный отчёт, дублирует его в COM1 маркером
  `DELTAOS_BSOD: code=... name=...` и ждёт Ctrl+Alt+Del (перезагрузка) или
  АСРІ-сигнал кнопки питания (выключение); подробности —
  `Documents/os/bsod-debug.md`.

---

## 8. Частые ошибки

| Симптом | Причина |
|---|---|
| `undefined reference to 'delta_main'` | Нет функции `int delta_main(unsigned)` (или она `static`) |
| `cannot run ...` в shell | Файл не в `/programs/` образа или имя без `.elf`/`./` (§3, §6.5) |
| `no such device` | Аргумент не число 0..15 и не буква диска (§3) |
| Дубли `memcpy`/`memset` при линковке | Своя `string.c` (или своя копия в `extra_sources.txt`): убери дубль — общий `string.o` подмешивается сам (§6.4) |
| Старая таблица разделов после записи | Забыт `fs_invalidate_drive(drive)` после правки секторов (§5) |
| Обрезается правый край на графическом экране | Ширина 85 ячеек в 1024×768, а не 80: спрашивай `vga_screen_cols()`/`vga_screen_rows()` и пересчитывай раскладку (§5) |
| Программа не пересобирается после правки ELF вручную | Есть каталог исходников с тем же именем: он главнее готового ELF (§6.5) |
| `elf: not a 64-bit little-endian ELF file` | Файл не ELF64 LE (собран не под x86_64 или повреждён); пересобери с `gcc -m64`/`ld -m elf_x86_64` (§6.5) |
| `elf: unsupported ELF type or machine` | Не `ET_EXEC` или `e_machine` не `EM_X86_64` (62) — загрузчик принимает только 64-битный x86_64 исполняемый ELF (§1) |
| `elf: segment outside the program load area` | Сегмент `PT_LOAD` вне `0x400000`..`0x1F00000` — проверь линкер-скрипт `programs/common/program.ld` (§1) |

---

## 9. Если программе не хватает сисколла

Добавление системного вызова — это изменение ядра, делается в четыре шага:

1. `kernel/syscall.h`: новый номер в конец списка (`SYS_...`), старые номера
   не трогать и не переиспользовать;
2. `kernel/syscall.c`: ветка в `syscall_dispatch` (аргументы уже лежат в
   `a1..a5` из регистров, результат кладётся в `regs->eax`);
3. `programs/common/libdelta.{h,c}`: обёртка с удобным именем для программ;
4. обновить таблицу в §4 этого документа (и при необходимости — тесты).

`kernel/syscall_asm.S` при этом не меняется: он generic и передаёт все
регистры как есть.

---

## 10. Чек-лист новой программы

1. Создан `programs/<имя>/`, в корне лежат `*.c`/`*.S`, определена
   `int delta_main(unsigned drive)`.
2. Для внешних freestanding-источников добавлен `extra_sources.txt`;
   замены `program.ld`/`crt0.S`/`libdelta.c` — только при необходимости.
3. `make programs` собирает `programs/<имя>.elf`; `make` кладёт приложение
   в `/programs/<имя>.elf` образа
   (проверить: `mdir -i distr/simple_disk.img@@1048576 ::programs`).
4. В QEMU запускается `./<имя>.elf` (и при желании `./<имя>.elf <диск>`);
   выход по Enter/возврату в shell, курсор восстановлен, статус-бар (строка 0)
   не затёрт.
5. После ручной записи секторов таблицы разделов сделан
   `fs_invalidate_drive(drive)`; вывод дублируется в serial на время отладки.

См. также: [README.md](../README.md) (сборка и запуск ОС целиком),
`kernel/syscall.h` (номера сисколлов), `programs/common/libdelta.h` (API).

## Meteorit: оконные консольные клиенты (этап 6)

`mc`, `nano`, `DeltaTerminal` (`cmd.elf`) используют общий TUI-рантайм
`programs/common/meteorit_tui.{h,c}`: окно Meteorit, посимвольная сетка,
построчный dirty-рендер, клавиатура и мышь через `METEORIT_EVENT_*`,
курсор ввода в виде инвертированной ячейки; указатель мыши рисует WM. При
недоступности `meteoritd` программы возвращаются на legacy VGA/PS2-путь.
`deltaos_comand_line_interpretator.elf` — только обработчик команд. Аварийный fallback-вывод ядра при
недоступном DRM направляется в COM1; локальная VGA/framebuffer-консоль
включается только rescue-флагом (`rescue` / `delta.rescue` в boot
cmdline). Подробности и результаты тестов — в
`Documents/os/4.5-meteorit-clients.md`.


## WM, видео-ускорение, шрифты и пример desktop

- Композитор вынесен в `/system/services/meteorit-compositor/meteorit-compositor.elf`
  (`programs/meteorit-compositor/`), совместимый алиас — `meteoritd.elf` в
  `/system/services/meteoritd/`; сервис `/etc/services/meteoritd.link`
  запускает `meteorit-compositor.elf`.
- Оконный менеджер `meteorit-wm` — отдельный бинарник `/system/bin/meteorit-wm.elf`
  (`programs/meteorit-wm/`): получает события композитора и управляет фокусом,
  стеком, move/resize/maximize/minimize/close и taskbar через `MD_OP_WM_*`.
- 2D-видео-ускорение Meteorit: заголовок `system/meteorit/include/meteorit/accel.h`
  (SSE2 128-bit fill/copy строк 32bpp) используется в DGL (`dgl2dFillRect`,
  `dgl2dBlit`) и композиторе (`md_fill_clip`); GPU-драйверы объявляют
  `GPU_DRIVER_CAP_ACCEL2D`.
- Шрифты в `/system/fonts`: `latin.dfnt`, `cyrillic.dfnt`, `symbols.dfnt`
  (символы/спецсимволы) и `emoji.dfnt` (ВМР-пиктограммы и U+1F600..1F64F,
  генератор `tools/make_emoji_font.py`). Загружаются ядром, `meteorit_tui`
  и GUI-приложениями (DGL-атлас расширен до 1024 глифов, codepoint до 0x1F700).
- Пример графического рабочего стола: `/system/bin/env-desktop.elf`
  (`programs/env-desktop/`) — окно Meteorit GUI/DGL с обоями, значками,
  панелью задач и надписями, ESC/CLOSE завершает.


## 8.5 Клиенты Meteorit

`meteorit.c` использует per-window очереди событий и DeltaMemObject-буферы; `glcube` рисует напрямую в окно, `mc`/`nano`/`dtty` — через `meteorit_tui`, Х11-шим — через `meteorit_display_poll_event`. Подробности: `Documents/os/4.5-meteorit-clients.md`.
