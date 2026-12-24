# Пункт 10.1.1 — стабильный C API libmeteorit

## Заголовки

- `<meteorit/abi.h>` — версии (`METEORIT_ABI_VERSION=1`,
  `METEORIT_WIRE_VERSION=2`, `METEORIT_BACKEND_ABI_VERSION=1`),
  `meteorit_status_t`, права, `meteorit_handle_t`, `meteorit_abi_call_t`.
- `<meteorit/wire.h>` — wire v2 сообщения/атрибуты и inline codec.
- `<meteorit/backend.h>` — версионированная таблица backend'ов и контекст.
- `<meteorit/meteorit.h>` — публичный API; старые `METEORIT_ERR_*`
  определены как алиасы `meteorit_status_t`.
- `<GL/dgl.h>` — legacy OpenGL-обёртки (один текущий контекст).

## Контекстный API и backend

- `meteorit_backend_vtable_t` содержит `abi_version`, `size`, `name`,
  `version`, `capabilities`, `init`, `shutdown`, `present`.
- `meteorit_backend_register/find/default/abi_version` — реестр
  (до `METEORIT_BACKEND_MAX=8`), проверка версии/размера при регистрации.
- `meteorit_backend_context_t` хранит `backend`, `native`, `status`,
  `display_generation`; `meteorit_backend_context_init/present/shutdown`
  не используют глобальный текущий контекст — два контекста изолированы.
- Новые функции дисплея/окна (`meteorit_display_poll_event`,
  `meteorit_window_*`, `meteorit_context_*`) принимают явный указатель;
  `meteorit_display_abi_info`/`meteorit_display_wire_version` сообщают
  версии ABI/wire.

## Legacy-совместимость

- Глобального `g_dgl_ctx` нет: `dglMakeCurrent`/`dglGetCurrentContext`
  работают через `dgl_current_ctx()` — быстрый однопоточный кэш без syscall
  в hot-path и таблицу слотов по потокам при появлении второго активного
  контекста. `g_displays` используется только deprecated
  `meteorit_poll_event`; для многодисплейного кода следует использовать
  `meteorit_backend_context_t`/`MeteoritDisplay *`.
- `MCL_ERR_*` в `meteorit_client.h` — алиасы `meteorit_status_t`;
  `mcl_map_status` возвращает значения того же enum.
- Добавлены `mcl_v2_make_request/encode/decode`.

## Тесты

- `make test-abi` — `tests/test_abi.c`:
  enum/алиасы, ABI info/version mismatch, handle+generation/права/
  stale/owner/admin, wire v2 + legacy shim, backend context isolation.
- `test-meteorit-sdk`, `meteoritd-test`, `test-dgl-host`,
  `test-gpu-contract` — PASS; QEMU TCG `test-meteoritd-qemu` — PASS
  (`glcube_fps_x10=335`, `frame_us_avg=21664`).
