# Пункт 10.1.1 — границы слоёв и ABI-версии

Документ фиксирует фактические контракты между слоями DeltaOS Meteorit.

## 1. Kernel ↔ userspace

### Версии и структура вызова

Канонический заголовок: `system/meteorit/include/meteorit/abi.h`
(включается ядром через `kernel/meteorit_abi.h`).

- `METEORIT_ABI_VERSION = 1`, `METEORIT_ABI_MIN_VERSION = 1`.
- `METEORIT_WIRE_VERSION = 2` (клиент ↔ meteoritd), `METEORIT_BACKEND_ABI_VERSION = 1`.
- `meteorit_status_t` — единый enum ошибок (`OK=0`, старые коды `-2..-9`
  сохранены, новые `VERSION_MISMATCH=-10`, `STALE_HANDLE=-11`,
  `UNSUPPORTED=-12`, `NOT_FOUND=-13`, `PERM_DENIED` — алиас `DENIED`).
- `meteorit_abi_call_t` — версионированный ABI-вызов:
  `version`, `size`, `op`, `flags`, `rights`, `object_type`,
  `handle_id`, `handle_gen`, `status`, версии, `value`, `features`,
  `reserved[4]`. **Указателей в структуре нет**; всё общение идёт
  через значение фиксированного размера и `copy_from_user`/`copy_to_user`.
- `meteorit_handle_t {id, generation}` — безопасная ссылка; generation
  монотонно растёт при каждом создании, старый handle после destroy/переиспользования
  слота отвергается как `METEORIT_STATUS_STALE_HANDLE`.
- Права: `METEORIT_RIGHT_READ/WRITE/DISPLAY/COMPUTE/ADMIN`, маска `ALL`.

### Syscall `SYS_METEORIT_ABI = 232`

Реализация: `kernel/syscall_drm.c` (`case SYS_METEORIT_ABI`) и
`kernel/meteorit_abi.c` (`meteorit_abi_dispatch`).

- Ядро читает `version`/`size` первыми 8 байтами, проверяет
  `8 <= size <= sizeof(meteorit_abi_call_t)`, копирует запрос в локальную
  структуру (`copy_from_user`), вызывает диспетчер, копирует ответ обратно
  (`copy_to_user`); при `size < METEORIT_ABI_CALL_MIN_SIZE` возвращает
  `METEORIT_STATUS_INVALID`.
- `METEORIT_ABI_OP_INFO` возвращает версии и `features`.
- `HANDLE_CREATE/QUERY/ACCESS/DESTROY` проверяют `owner_pid`, маску `rights`
  и пару `(id, generation)` до выдачи данных. Реестр — 64 записи, в ядре
  размещается в куче (`kmalloc`) чтобы не раздувать BSS за лимит `0x9F000`.
- `libdelta` предоставляет `delta_meteorit_abi(void *call)`; `meteorit_init`
  вызывает `OP_INFO` и сохраняет `abi_version` (0 при недоступности).
- DRM-syscall-структуры в `kernel/syscall_drm.c` (`sys_drm_info/mode/fb/plane/win`)
  переведены на локальные копии: драйверные функции ядра больше не получают
  сырые пользовательские указатели.

## 2. Клиент ↔ meteoritd

См. отдельный `Documents/os/wire-protocol.md`. Кратко: новые расширяемые
данные идут через wire v2 с явными атрибутами `{tag,size,value}`, а старый
`v[6]` принимается только legacy-shim'ом для существующих клиентов.

## 3. libmeteorit ↔ backend

- Заголовок `system/meteorit/include/meteorit/backend.h`,
  реализация `system/meteorit/src/backend.c`:
  `METEORIT_BACKEND_ABI_VERSION=1`, `meteorit_backend_vtable_t`
  (`abi_version`, `size`, `name`, `version`, `capabilities`, `init/shutdown/present`),
  реестр до 8 backend'ов, `meteorit_backend_context_t` — контекст с явным
  `native`-указателем, `status` и `display_generation`.
- Новый API (`meteorit_backend_context_init/present/shutdown`,
  `meteorit_display_*`, `meteorit_window_*`, `meteorit_context_*`) передаёт
  контекст/дисплей явно и не читает глобальный текущий контекст.
- `meteorit.h` использует единый `meteorit_status_t` (старые `METEORIT_ERR_*`
  — алиасы); `meteorit_client.h` — алиасы `MCL_ERR_*`, `mcl_map_status`.
- Текущий контекст legacy-обёрток OpenGL хранится без глобального
  `g_dgl_ctx`: в однопоточном случае используется быстрый кэш
  (`dgl_current_ctx()`, без syscall в горячем пути), при появлении второго
  активного потока/контекста включается таблица слотов по потокам
  (`g_dgl_state_slots`). `meteorit_poll_event` (`g_displays`) оставлен только
  как deprecated-обёртка; новый API работает с явным `MeteoritDisplay *`.

## Проверка

- Host: `make BUILD_DIR=/tmp/gigatool/s1011-build test-abi test-meteorit-sdk meteoritd-test test-dgl-host test-gpu-contract` — PASS.
- QEMU TCG: `make BUILD_DIR=/tmp/gigatool/s1011-build test-meteoritd-qemu` — PASS
  (`frame_us_avg=21664`, `input p95=288779` мкс, `commit_p95=33`,
  `glcube_fps_x10=335`). Это подтверждает, что сборка с новым ABI/wire v2 и
  потокобезопасным текущим DGL-контекстом проходит гостевой perf-гейт; сами
  ABI_INFO/handle-сценарии проверяются host-тестом `test-abi`.
- Ядерный стек уменьшен с 28 до 24 КБ (`kernel/kernel.ld`) из-за роста
  `.text/.bss`; лимит `_stack_end <= 0x9F000` сохранён.
