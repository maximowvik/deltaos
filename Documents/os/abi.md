# Пункт 10.1.1 — границы слоёв и ABI-версии

Документ фиксирует фактические контракты между слоями DeltaOS Meteorit.
Для новичка: **ABI** (Application Binary Interface, двоичный интерфейс
приложения) — это набор правил о том, как программа и операционная система
вызывают друг друга: какие структуры передаются, какого они размера и какие
коды ошибок возвращаются. Пока ABI не меняется, уже собранные программы
продолжают работать с новым ядром и библиотеками.

## 1. Kernel ↔ userspace

Здесь идёт речь о границе между ядром (kernel) и пользовательскими
программами (userspace).

### Версии и структура вызова

Канонический заголовок: `system/meteorit/include/meteorit/abi.h`
(включается ядром через `kernel/meteorit_abi.h`).

- `METEORIT_ABI_VERSION = 1`, `METEORIT_ABI_MIN_VERSION = 1`.
- `METEORIT_WIRE_VERSION = 2` — версия протокола обмена между клиентом и
  сервером meteoritd; `METEORIT_BACKEND_ABI_VERSION = 1` — версия ABI
  графического backend-а.
- `meteorit_status_t` — единый enum (перечисление) кодов ошибок
  (`OK=0`, старые коды `-2..-9` сохранены, новые
  `VERSION_MISMATCH=-10`, `STALE_HANDLE=-11`, `UNSUPPORTED=-12`,
  `NOT_FOUND=-13`, `PERM_DENIED` — алиас `DENIED`).
- `meteorit_abi_call_t` — версионированный ABI-вызов: поля
  `version`, `size`, `op`, `flags`, `rights`, `object_type`,
  `handle_id`, `handle_gen`, `status`, версии, `value`, `features`,
  `reserved[4]`. **Указателей в структуре нет**: всё общение идёт через
  значение фиксированного размера и функции `copy_from_user`/
  `copy_to_user`, которые безопасно копируют данные между ядром и
  памятью пользовательского процесса.
- `meteorit_handle_t {id, generation}` — безопасная ссылка на объект.
  Номер `generation` монотонно растёт при каждом создании, поэтому старый
  handle после destroy или переиспользования слота отвергается как
  `METEORIT_STATUS_STALE_HANDLE`.
- Права: `METEORIT_RIGHT_READ/WRITE/DISPLAY/COMPUTE/ADMIN`, маска `ALL`.

### Syscall `SYS_METEORIT_ABI = 232`

**Syscall** (системный вызов) — инструкция, которой программа просит ядро
выполнить привилегированную операцию. Реализация:
`kernel/syscall_drm.c` (`case SYS_METEORIT_ABI`) и `kernel/meteorit_abi.c`
(`meteorit_abi_dispatch`).

- Ядро читает `version`/`size` первыми 8 байтами, проверяет
  `8 <= size <= sizeof(meteorit_abi_call_t)`, копирует запрос в локальную
  структуру (`copy_from_user`), вызывает диспетчер, копирует ответ обратно
  (`copy_to_user`); при `size < METEORIT_ABI_CALL_MIN_SIZE` возвращает
  `METEORIT_STATUS_INVALID`.
- `METEORIT_ABI_OP_INFO` возвращает версии и `features`.
- Операции `HANDLE_CREATE/QUERY/ACCESS/DESTROY` проверяют `owner_pid`,
  маску `rights` и пару `(id, generation)` до выдачи данных. Реестр
  рассчитан на 64 записи и в ядре размещается в куче (`kmalloc`), чтобы не
  раздувать BSS (сегмент неинициализированных статических данных) за лимит
  `0x9F000`.
- `libdelta` предоставляет функцию `delta_meteorit_abi(void *call)`;
  `meteorit_init` вызывает `OP_INFO` и сохраняет `abi_version` (0 при
  недоступности ABI).
- DRM-syscall-структуры в `kernel/syscall_drm.c` (`sys_drm_info/mode/fb/plane/win`)
  переведены на локальные копии: драйверные функции ядра больше не получают
  сырые пользовательские указатели.

## 2. Клиент ↔ meteoritd

Подробности вынесены в отдельный документ `Documents/os/wire-protocol.md`.
Кратко: новые расширяемые данные идут через wire v2 с явными атрибутами
`{tag,size,value}`, а старый формат `v[6]` принимается только
legacy-shim (прослойкой совместимости) для существующих клиентов.

## 3. libmeteorit ↔ backend

**Backend** — конкретная реализация графического вывода (например, DRM/KMS
или программный растеризатор), к которой библиотека libmeteorit обращается
через общий интерфейс.

- Заголовок `system/meteorit/include/meteorit/backend.h`,
  реализация `system/meteorit/src/backend.c`:
  `METEORIT_BACKEND_ABI_VERSION=1`, `meteorit_backend_vtable_t`
  (таблица функций: `abi_version`, `size`, `name`, `version`,
  `capabilities`, `init/shutdown/present`), реестр до 8 бэкендов,
  `meteorit_backend_context_t` — контекст с явным `native`-указателем,
  `status` и `display_generation`.
- Новый API (`meteorit_backend_context_init/present/shutdown`,
  `meteorit_display_*`, `meteorit_window_*`, `meteorit_context_*`) передаёт
  контекст и дисплей явно и не читает глобальный текущий контекст.
- `meteorit.h` использует единый `meteorit_status_t` (старые `METEORIT_ERR_*`
  — алиасы); `meteorit_client.h` — алиасы `MCL_ERR_*` и `mcl_map_status`.
- Текущий контекст legacy-обёрток OpenGL хранится без глобального
  `g_dgl_ctx`: в однопоточном случае используется быстрый кэш
  (`dgl_current_ctx()`, без syscall в горячем пути), а при появлении второго
  активного потока или контекста включается таблица слотов по потокам
  (`g_dgl_state_slots`). `meteorit_poll_event` (`g_displays`) оставлен только
  как deprecated-обёртка (устаревший вызов); новый API работает с явным
  `MeteoritDisplay *`.

## Проверка

- Тесты на хост-системе: `make BUILD_DIR=/tmp/gigatool/s1011-build test-abi test-meteorit-sdk meteoritd-test test-dgl-host test-gpu-contract` — PASS.
- QEMU TCG (режим программной эмуляции процессора): `make BUILD_DIR=/tmp/gigatool/s1011-build test-meteoritd-qemu` — PASS
  (`frame_us_avg=21664`, `input p95=288779` мкс, `commit_p95=33`,
  `glcube_fps_x10=335`). Это подтверждает, что сборка с новым ABI/wire v2 и
  потокобезопасным текущим DGL-контекстом проходит гостевой perf-гейт;
  сами ABI_INFO/handle-сценарии проверяются host-тестом `test-abi`.
- Ядерный стек уменьшен с 28 до 24 КБ (`kernel/kernel.ld`) из-за роста
  `.text/.bss`; лимит `_stack_end <= 0x9F000` сохранён.
