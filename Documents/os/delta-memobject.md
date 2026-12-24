# Пункт 10.1.2 — системный реестр DeltaMemObject

Реестр вынесен в ядро как единственный источник правды о памяти Meteorit:
таблица объектов и маппингов размещается в куче (`kzalloc`), а не в BSS
ядра, поэтому не раздувает `_stack_end <= 0x9F000`. Интерфейс —
`system/meteorit/include/meteorit/memobj.h` и syscall `SYS_DELTA_MEM = 233`
(`kernel/syscall_dmem.c`).

## Объект и handle

`delta_mem_call_t` — значение фиксированного размера без пользовательских
указателей (копируется `copy_from_user`/`copy_to_user`). Каждый объект
реестра (`kernel/delta_mem.c`) содержит:

- глобальный `mem_id` (монотонный, не переиспользуется) и `generation`;
  упакованный handle `DMEM_HANDLE(generation, mem_id)` = `(gen << 32) | id`;
- `owner_pid`, `rights` (владелец имеет `DMEM_RIGHT_ALL`), `share_rights`
  для импорта, `domain_mask` (`CPU`/`GPU`/`DISPLAY`);
- `width`, `height`, `pitch`, `format`, `size`, `placement`
  (`DMEM_PLACE_SYSTEM` / `DMEM_PLACE_VRAM`), `flags`, `map_count`,
  `refcount = 1 + imports + maps`, `fence_id` (метаданные fence в
  info/export), `shm_id`/`shm_pages` для system-backing, `fb_id` для
  KMS BO;
- список импортов `{pid, rights, domain_mask}` и таблицу маппингов
  `{pid, virt, pages, rights, domain, placement, shm_id/fb_id}`.

Операции (`enum delta_mem_op`): `CREATE`, `IMPORT`, `EXPORT`, `DESTROY`,
`ATTACH`, `DETACH`, `MAP`, `UNMAP`, `INFO`, `STATS`, `SET_RIGHTS`,
`BIND_BO`, `SET_FORMAT`, `CHECK`.

- `CREATE` создаёт объект; для system-размещения backing — существующий
  `ipc_shm` (владелец сегмента не привязывается к pid, жизненным циклом
  управляет реестр). Для `VRAM` создаётся метаданный объект, который
  `BIND_BO` привязывает к KMS BO/FB.
- `ATTACH` разрешает импорт только при `DMEM_F_SHARED`, запрошенные права
  должны быть подмножеством `share_rights`, домен — подмножеством
  `domain_mask`; иначе `DMEM_ERR_DENIED`.
- `MAP` проверяет права и домен, затем маппит `ipc_shm` или KMS FB в
  текущий процесс; `UNMAP` снимает маппинг и уменьшает `refcount/map_count`.
- `DESTROY` доступен только владельцу; при `pending_ops != 0` возвращается
  `BUSY`; перед удалением снимаются все маппинги и освобождается
  shm/FB-backing.
- `EXPORT` возвращает полные метаданные и выставляет `DMEM_F_DMABUF`:
  внутренний dmabuf-дескриптор = `handle` + `shm_id`/`fb_id` + геометрия.
  POSIX PRIME-fd в DeltaOS не эмулируется (его в дереве нет); это
  задокументированное ограничение, а не поддельный fd.
- `CHECK` позволяет владельцу DRM lease (meteoritd) проверить права
  другого pid (например, IPC-отправителя) без обхода ACL.
- `SET_RIGHTS`/`SET_FORMAT` доступны владельцу; `SET_FORMAT` проверяет
  выравнивание pitch (256) и достаточность backing-размера.

## Пользователи и экспорт

- `system/meteorit/delta_mem.c` в обычной сборке работает в
  `service_backed`-режиме: локальная таблица manager является только
  кэшем метаданных, все операции идут через `SYS_DELTA_MEM`. Локальный
  режим сохранён для host-тестов (`DELTA_MEM_HOST_TEST`).
- `system/meteorit/delta_mem_os.c` реализует `delta_mem_svc_syscall` и
  service-ветки `dmem_os_create/import/release`.
- `meteorit.c` и `meteoritd` инициализируют менеджер через
  `dmem_manager_init_service`; `meteoritd` при `MD_OP_ATTACH_MEM`
  экспортирует объект и заполняет внутренний `md_buffer_t` через
  `md_buffer_from_mem()`.
- `programs/common/deltaway.{h,c}`: `wl_buffer_res_t` получил поля
  `mem_id`, `mem_generation`, `mem_handle` и helper `wl_buffer_export_mem()`,
  чтобы Wayland-буфер мог ссылаться на системный DeltaMemObject.
- `KMS BO`: `BIND_BO` разрешён только владельцу DRM lease; он вызывает
  `drm_kms_fb_create/destroy/map/unmap` (FRM/KMS BO 8.3.2) и привязывает
  `fb_id` к объекту. Маппинг VRAM-объекта идёт через `drm_kms_fb_map` с
  проверкой прав в реестре.

## Учёт памяти и exit

- `owner_bytes(pid)`/`total_bytes()`/`object_count`/`map_count` считаются
  по реестру; лимит `DMEM_MAX_BYTES_PER_PROC = 64 MiB` проверяется при
  `CREATE`.
- `delta_mem_registry_process_exit(pid)` вызывается из `proc_exit` до
  отзыва DRM lease и очистки VM: уничтожает объекты владельца (снимая
  маппинги всех процессов и освобождая shm/FB), удаляет импорты и
  маппинги умершего pid у чужих объектов. Повторный вызов идемпотентен.

## Ядро и ограничения

- `kernel/delta_mem.c` не зависит от конкретного backend'а: `ipc_shm`,
  `drm_kms_fb_*` и `drm_lease_check` переданы через `delta_mem_backend_t`,
  поэтому реестр полностью тестируется на хосте с mock-backend'ом.
- `kernel/kernel.ld`: ядерный стек уменьшен с 24 до 20 KiB из-за роста
  `.text` реестра; `_stack_end = 0x9F000` сохранён.
- Лимит объектов реестра — 32, импортов на объект — 16, маппингов — 64;
  системный backing ограничен `IPC_SHM_MAX_PAGES` (8 MiB на объект).
- Реестр хранит `fence_id` в метаданных объекта/экспорта; существующий
  userspace API `dmem_fence_*`/`dsync_*`/`cmd_queue` сохранён без
  изменения семантики.

## Проверка

- `make test-meteorit-registry` (`tests/test_delta_mem_registry.c`):
  create/import/export/destroy/attach/map, права и домены, `SET_RIGHTS`,
  generation/stale, handle, refcount, лимит памяти, `process_exit`
  (объекты владельца, чужие импорты/маппинги), VRAM `BIND_BO` и
  lease-проверка — PASS.
- Host: `test-meteorit-memory`, `test-meteorit-compute`, `test-abi`,
  `test-meteorit-sdk`, `meteoritd-test`, `test-gpu-contract`,
  `test-dgl-host`, `test-wayland` — PASS.
- QEMU TCG: `make BUILD_DIR=/tmp/gigatool/s1012-build test-meteoritd-qemu` —
  PASS (`frame_us_avg=22068`, `input p95=294654`, `commit_p95=37`,
  `glcube_fps_x10=384`) при работе `meteorit`/`meteoritd` через
  `SYS_DELTA_MEM`.
