# Сервисный слой deltaInit

`deltaInit` — нативный менеджер сервисов DeltaOS. Он запускается как PID 1,
загружает описания из `/etc/services/*.link` и проходит уровни
`sysinit -> boot -> graphics -> default`.

Возможности:

- уровни запуска сервисов и их однократный/фоновый запуск;
- единый журнал действий через `log_system.elf` и UART/COM1;
- CLI-управление состоянием сервисов.

CLI:

- `deltainit status` — показать состояние сервисов;
- `deltainit service <name>` — запросить информацию о сервисе;
- `deltainit runlevel <name>` — операция с уровнем запуска.
