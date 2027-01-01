# Пункт 10.1.1 — стабильный C API libmeteorit

Документ описывает публичный интерфейс библиотеки libmeteorit для
программ: какие заголовки подключать, как устроены контекст и backend, и
что сохранено ради совместимости со старыми программами. **API**
(Application Programming Interface, программный интерфейс) — это набор
функций и типов, которые библиотека предоставляет приложению. **ABI** —
двоичный уровень этого контракта (размеры структур, версии, коды ошибок).

## Заголовки

- `<meteorit/abi.h>` — версии (`METEORIT_ABI_VERSION=1`,
  `METEORIT_WIRE_VERSION=2`, `METEORIT_BACKEND_ABI_VERSION=1`),
  `meteorit_status_t`, права, `meteorit_handle_t`, `meteorit_abi_call_t`.
- `<meteorit/wire.h>` — сообщения и атрибуты wire v2, а также inline-кодек
  (функции кодирования и декодирования, определённые прямо в заголовке).
- `<meteorit/backend.h>` — версионированная таблица бэкендов и контекст.
- `<meteorit/meteorit.h>` — публичный API; старые `METEORIT_ERR_*`
  определены как алиасы `meteorit_status_t`.
- `<GL/dgl.h>` — legacy-обёртки OpenGL (один текущий контекст).

## Контекстный API и backend

**Backend** — конкретная реализация графического вывода; таблица
виртуальных функций (`vtable`) задаёт её методы для библиотеки.

- `meteorit_backend_vtable_t` содержит `abi_version`, `size`, `name`,
  `version`, `capabilities`, `init`, `shutdown`, `present`.
- `meteorit_backend_register/find/default/abi_version` — реестр
  (до `METEORIT_BACKEND_MAX=8`), при регистрации проверяются версия и размер
  таблицы.
- `meteorit_backend_context_t` хранит `backend`, `native`, `status`,
  `display_generation`; функции
  `meteorit_backend_context_init/present/shutdown`
  не используют глобальный текущий контекст — два контекста изолированы
  друг от друга.
- Новые функции дисплея и окна (`meteorit_display_poll_event`,
  `meteorit_window_*`, `meteorit_context_*`) принимают явный указатель;
  `meteorit_display_abi_info` и `meteorit_display_wire_version` сообщают
  версии ABI и wire-протокола.

## Legacy-совместимость

- Глобального `g_dgl_ctx` нет: `dglMakeCurrent`/`dglGetCurrentContext`
  работают через `dgl_current_ctx()` — быстрый однопоточный кэш без syscall
  в горячем пути (hot-path) и таблицу слотов по потокам при появлении
  второго активного контекста. `g_displays` используется только устаревшей
  функцией `meteorit_poll_event`; для многодисплейного кода следует
  использовать `meteorit_backend_context_t` или `MeteoritDisplay *`.
- `MCL_ERR_*` в `meteorit_client.h` — алиасы `meteorit_status_t`;
  `mcl_map_status` возвращает значения того же enum (перечисления).
- Добавлены функции `mcl_v2_make_request/encode/decode` для работы с
  форматом wire v2.

## Тесты

- `make test-abi` запускает `tests/test_abi.c`: проверяются enum и алиасы,
  ABI info и несовпадение версий, handle с generation, права, stale,
  owner/admin, wire v2 с legacy-shim, изоляция контекстов backend.
- `test-meteorit-sdk`, `meteoritd-test`, `test-dgl-host`,
  `test-gpu-contract` — PASS; QEMU TCG `test-meteoritd-qemu` — PASS
  (`glcube_fps_x10=335`, `frame_us_avg=21664`).
