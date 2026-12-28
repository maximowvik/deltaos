# system/compat — совместимость libc/POSIX и X11→Meteorit

> Legacy-слой этапа 1–2 портирования Xfce4/GTK4. Пользовательские программы,
> драйверы и подсистемы DeltaOS переведены на musl; `compat/libc` в текущей
> сборке не используется и оставлен только для истории/будущих X11-экспериментов.

## libc (`libc/`)
Заголовки (`include/`) и реализация (`src/libc.c`, `src/string.c`) поверх
`libdelta`/syscall DeltaOS: malloc/calloc/realloc/free, stdio (FILE,
fopen/fread/fwrite/fgets/printf/vsnprintf), string/strings, ctype, errno,
stdlib (atoi/strtol/qsort/rand), unistd/POSIX-обёртки (open/read/write/close/
lseek/fork/exec/waitpid/mmap/stat/unlink/mkdir/access/getcwd/time).
Это минимальный переносимый слой для последующей сборки GLib/GTK4; сейчас
он покрывает базовые потребности Xfce4-компонентов и тестов.

## X11 → Meteorit (`x11/`)
Заголовки `include/X11/Xlib.h`, `Xutil.h` и реализация
`src/x11_meteorit.c`. Вызовы Xlib транслируются в Meteorit API
(`meteorit_init`, `meteorit_window_create`, `meteorit_context_create`,
`meteorit_fill_rect`, `meteorit_line`, DGL-шрифты, `meteorit_window_present`)
и события (`meteorit_poll_event` → XEvent). X11/XCB/Wayland в стеке нет.

## Тест
`programs/compat-test/compat-test.c` проверяет libc (строки, snprintf, кучу,
чтение `/etc/drivers.conf`) и X11 shim (создание окна, отрисовка, Expose).
Сборка: `make all`; бинарник `/programs/compat-test.elf`.
