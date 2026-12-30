# Графические драйверы (`drivers/gpu/`)

Канонический каталог GPU-драйверов (DRM/KMS-класс): Intel, AMD, NVIDIA и другие
графические адаптеры.

Текущий VGA/framebuffer-бэкенд и шрифт пока находятся в legacy-каталоге
`drivers/video/` (`vga.c`, `vga.h`, `fbfont.h`, `mouse_cursor.h`). Его перенос
в `drivers/gpu/` выполняется отдельно с обновлением Makefile и путей include.
Новые GPU-драйверы следует размещать в этом каталоге.

Внешние пакеты:

- `drivers/gpu/qemu-vga/` — QEMU std VGA (`1234:1111`), Bochs VBE:
  выставляет режим 1280x1024x32 (descriptor max 1920x1200), передаёт framebuffer ядру через
  `SYS_DRV_FB_SET`, проверяет MMIO-запись; VBE-хелпер общий (`gpu_vbe.h`).
  Реализует `fill/copy/blit_locked`, software `cursor_set` и `vblank_wait`
  по отображённому LFB (`ACCEL2D | CURSOR_PLANE` только после map).
  Документация: `Documents/os/2.3.3-qemu-drivers.md`.
- `drivers/gpu/amd-gpu/` — AMD/ATI GPU (vendor `1002`, политика
  `pci-vendor:1002`): обнаружение display-устройств классов
  `030000`/`030200`, чтение BAR0/BAR2/BAR5, работа с активным firmware
  framebuffer, software 2D/cursor/vblank и общий `gpu_driver_ops_t`;
  аппаратный modeset/3D не выполняются. Документация:
  `Documents/os/2.3.10-amd-drivers.md`.
- `drivers/gpu/amd-stoney/` — каркас кастомного KMD Stoney Ridge
  (`1002:98E4`, A9-9420): `entry.c` (`DELTA_DRIVER_REGISTER`), `reg.c`
  (прямой MMIO и заготовка `MM_INDEX/MM_DATA`), `amd_stoney.h`;
  безопасный probe BAR0 без записи в DCE/MC, TODO на milestone 1.
  Политика `pci:1002:98e4 manual`. Документация:
  `Documents/os/2.3.10-amd-drivers.md`.
- `drivers/gpu/vboxvideo/` — Oracle VirtualBox VBoxVideo (`80EE:BEEF`,
  VBoxVGA/VBoxSVGA) и VMware SVGA II (`15AD:0405`, VMSVGA):
  VBE-режим 1280x1024x32 (descriptor max 1920x1200), framebuffer из BAR0/BAR1 через `SYS_DRV_FB_SET`,
  опрос VMMDev каждые 250 мс; host-resize публикуется событием `DRIVER_EVENT_DISPLAY_CHANGE`.
  2D `fill/copy/blit_locked`, software `cursor_set` и `vblank_wait` по
  отображённому framebuffer (`ACCEL2D | CURSOR_PLANE`); VBVA/VBoxVideo
  host-команды в VBE-режиме недоступны. Для VMSVGA добавлен SVGA3 FIFO
  (`svga3.{h,c}`): BAR0/BAR1/BAR2, SVGA2/3 ID, FIFO кольцо с reserve/slow
  commit, `UPDATE`/`RECT_COPY` (2D blit) и SVGA3D API:
  `svga3_3d_context_define/destroy`, `svga3_3d_surface_define[_v2]/destroy`,
  `svga3_3d_clear`, `svga3_3d_present`, `svga3_3d_blit_to_screen`,
  `svga3_3d_surface_dma`, raw `svga3_submit_3d`; `ACCEL3D` выставляется
  только при готовом 3D-контексте. Драйвер обслуживает GPU3D-RPC
  (`GPU3D_RPC_OP_SVGA3_INFO/SUBMIT/SYNC/PRESENT_SHM`) и используется
  клиентским DGL как SVGA3-fallback (shm-кадр клиента → VRAM → SVGA3
  `UPDATE`) при отсутствии virtio-gpu/virgl.
  Документация: `Documents/os/2.3.4-vbox-drivers.md`,
  `Documents/os/4.5-meteorit-gpu.md`.
- `drivers/gpu/drm-kms/` — внешний DRM/KMS-сервис `drm-kms` (Bochs VBE
  modeset/page flip, пул VRAM-буферов, IPC-RPC с `kernel/drm_rpc.h`,
  planes primary/cursor, cursor BO 64x64 ARGB, 2D fill/copy/blit по
  отображённому VRAM и vblank-пейсер). Документация:
  `Documents/os/4.1.1-drm-kms.md`, `Documents/os/4.5-meteorit-memory.md`.
- `drivers/gpu/stdvga/` — стандартный fallback-драйвер видеоадаптера:
  используется при исчерпании перезапусков `qemu-vga`/`vboxvideo`
  (Bochs VBE/активный framebuffer, `SYS_DRV_FB_SET`, descriptor max 1920x1200,
  2D/cursor/vblank по отображённому LFB). Документация:
  `Documents/os/4.5-meteorit-lock.md`.
- `drivers/gpu/virtio-gpu/` — драйвер VirtIO GPU (`1AF4:1050`),
  общий контракт `drm_kms`, безопасный пропуск при отсутствии устройства;
  `fill/copy/blit_locked`, `cursor_set` (`UPDATE_CURSOR`), опциональное
  согласование `VIRTIO_GPU_F_VIRGL` (capset, контекст virgl, raw
  `submit_3d` command stream, `ACCEL3D` только при готовом контексте) и
  честный 2D software fallback. Документация: `Documents/os/4.5-meteorit-gpu.md`.

Общий контракт драйверов — `drivers/gpu/gpu_driver.h` (ABI 1,
`gpu_driver_desc_t`, caps modeset/page_flip/map_fb/lease/fence/hotplug/MMIO/
VBE/VirtIO, а также `gpu_driver_ops_t` vtable для DRM/KMS-операций).
Его используют `qemu-vga`, `vboxvideo`, `stdvga`, `drm-kms` и
`virtio-gpu`. Общие VBE-операции — `drivers/gpu/gpu_vbe.h`, software
2D и cursor plane — `drivers/gpu/gpu_plane.h`, канонические форматы и
конверсии — `drivers/gpu/delta_fmt.h`, VRAM-аллокатор — `drivers/gpu/drm-kms/vram_alloc.h`.
Все GPU-драйверы (`qemu-vga`, `amd-gpu`, `vboxvideo`, `stdvga`,
`drm-kms`, `virtio-gpu`) публикуют `ops`-таблицу `gpu_driver_ops_t` в
`gpu_driver_desc_t` (проверяется `gpu_driver_desc_valid`); `drm-kms`
дополнительно использует общее shm-кольцо запросов/ответов
(`kernel/drm_ring.h`) с приоритетами и батч-операциями
`FB_INFO_BATCH`/`FLIP_BATCH`.

## 8.5 Совместимость клиентов

Клиентский SDK Meteorit использует DeltaMemObject для буферов окон и per-window очереди событий; см. `Documents/os/4.5-meteorit-clients.md`.
