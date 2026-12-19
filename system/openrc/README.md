# OpenRC-совместимый сервисный слой deltaInit

Официальный OpenRC (https://github.com/OpenRC/openrc) — POSIX/libc-система
с shell-скриптами `/etc/init.d/*`; в freestanding DeltaOS его C-часть и
`openrc-run` напрямую не собираются без libc/POSIX и POSIX-shell. Поэтому
сервисная модель OpenRC (runlevels `sysinit`, `boot`, `default`, статусы
сервисов, команды `rc-status`/`rc-service`) реализована нативно в
`programs/deltainit/deltainit.c`:

- `/system/deltainit.elf` — pid 1 (init), запускается ядром вместо shell;
- проходит runlevels `sysinit` → `boot` → `default`;
- запускает сервисы и сессию: при наличии `/system/xfce4-session.elf`
  запускает её (заменяя shell), иначе `shell.elf`; при ошибке сессии
  возвращается к shell;
- CLI: `deltainit rc-status`, `rc-service <name> ...`, `openrc`.

Официальные исходники OpenRC для справки: <https://github.com/OpenRC/openrc>.
Полный перенос upstream OpenRC требует портирования libc/POSIX и
POSIX-shell, которого в DeltaOS пока нет.
