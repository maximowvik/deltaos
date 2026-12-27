# OpenRC-совместимый сервисный слой deltaInit

Официальный OpenRC (https://github.com/OpenRC/openrc) — POSIX/libc-система
с shell-скриптами `/etc/init.d/*`; в freestanding DeltaOS его C-часть и
`openrc-run` напрямую не собираются без libc/POSIX и POSIX-shell. Поэтому
сервисная модель OpenRC (runlevels `sysinit`, `boot`, `default`, статусы
сервисов, команды `rc-status`/`rc-service`) реализована нативно в
`programs/deltainit/deltainit.c`:

- `/system/bin/deltainit.elf` — pid 1 (init), запускается ядром вместо shell;
- проходит runlevels `sysinit` → `boot` → `default`;
- запускает сервисы и сессию `/system/bin/deltaos_comand_line_interpretator.elf`; при ошибке сессии
  продолжает попытки;
- CLI: `deltainit rc-status`, `rc-service <name> ...`, `openrc`.

Официальные исходники OpenRC для справки: <https://github.com/OpenRC/openrc>.
Полный перенос upstream OpenRC требует портирования libc/POSIX и
POSIX-shell, которого в DeltaOS пока нет.

## Конфигурация сервисов

Список запускаемых сервисов больше не вшит в `deltaInit`: он читается из
`/etc/services/*.link`. Формат `.link`:

```
level=sysinit|boot|default
exec=/system/путь/к/программе.elf
session=1      # для сессии (shell)
builtin=1      # сервис уже предоставлен ядром (drivers, devfs)
```

Файлы `drivers.link`, `devfs.link`, `compositor.link`,
`shell.link` (и при наличии будущие session-сервисы) упаковываются в `/etc/services` на
диске, ESP и ISO. Для простого случая допускается строка с путём к
программе без `exec=`.
