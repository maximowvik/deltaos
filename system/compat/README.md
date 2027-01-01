# system/compat — совместимость libc/POSIX и X11→Meteorit

> Legacy-слой (устаревший слой совместимости) этапа 1–2 переноса
> Xfce4/GTK4. Пользовательские программы, драйверы и подсистемы DeltaOS
> переведены на musl (стандартную C-библиотеку); `compat/libc` в текущей
> сборке не используется и оставлен только для истории и будущих
> X11-экспериментов.

## libc (`libc/`)

**libc** — стандартная библиотека языка C; **POSIX** — набор стандартов
интерфейсов Unix-подобных систем. Заголовки (`include/`) и реализация
(`src/libc.c`, `src/string.c`) работают поверх `libdelta` и системных
вызовов DeltaOS: malloc/calloc/realloc/free, stdio (FILE,
fopen/fread/fwrite/fgets/printf/vsnprintf), string/strings, ctype, errno,
stdlib (atoi/strtol/qsort/rand), unistd и POSIX-обёртки (open/read/write/close/
lseek/fork/exec/waitpid/mmap/stat/unlink/mkdir/access/getcwd/time).
Это минимальный переносимый слой для последующей сборки GLib/GTK4; сейчас
он покрывает базовые потребности компонентов Xfce4 и тестов.

## X11 → Meteorit (`x11/`)

**X11** — оконная система Unix; **Xlib** — её клиентская библиотека.
Заголовки `include/X11/Xlib.h`, `Xutil.h` и реализация
`src/x11_meteorit.c`. Вызовы Xlib транслируются в Meteorit API
(`meteorit_init`, `meteorit_window_create`, `meteorit_context_create`,
`meteorit_fill_rect`, `meteorit_line`, DGL-шрифты, `meteorit_window_present`)
и события (`meteorit_poll_event` → XEvent). X11/XCB/Wayland в стеке нет;
**shim** здесь — слой-посредник, который переводит вызовы Xlib в Meteorit.

## Тест

`programs/compat-test/compat-test.c` проверяет libc (строки, snprintf, кучу,
чтение `/etc/drivers.conf`) и X11 shim (создание окна, отрисовка, Expose).
Сборка: `make all`; исполняемый файл — `/programs/compat-test.elf`.
