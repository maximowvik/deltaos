# Meteorit — графическая подсистема DeltaOS (`/system/src/meteorit`)

Meteorit — это графическая подсистема DeltaOS. Для новичка: она отвечает
за то, чтобы приложение могло создать окно, нарисовать в нём картинку и
показать эту картинку на экране. **DRM/KMS** (Direct Rendering Manager /
Kernel Mode Setting) — подсистема ядра Linux и DeltaOS, которая управляет
графическим устройством и режимом экрана. **MGL** — упрощённый
OpenGL-совместимый слой DeltaOS; **DGL** — 2D/3D-графическая библиотека
DeltaOS; **GLU** — набор вспомогательных функций OpenGL.

Meteorit повторяет архитектуру Linux DRM/KMS без X.Org и Wayland: ядро
управляет режимом экрана, видеопамятью (VRAM) и композитингом окон, а
приложения получают единый API по образцу Windows (дисплей → окно →
поверхность → контекст → презентация) и OpenGL 1.1-совместимый слой MGL.
Вся подсистема устанавливается в `/system/src/meteorit`.

```
/system/
  bin/deltaos_comand_line_interpretator.elf, bin/deltainit.elf, bin/delta-driver.elf
  services/compositor/{compositor.elf,compositor.drv,compositor.dsys}
  services/meteoritd/meteoritd.elf
  lib/libmeteorit.dlib, lib/libGL.dlib
  include/meteorit/{meteorit,mgl}.h — единый API и MGL
  include/GL/{gl,glu,dgl}.h         — OpenGL 1.1/GLU/DGL
  src/meteorit/{meteorit,mgl,dgl,glu,compute}.c — реализации
  src/meteorit/mesa/...             — заголовки Mesa, лицензия, README
  src/meteorit/README.md            — это руководство
  resources/audio/, drivers/, boot/, fonts/
```

## Единый API Meteorit

```c
#include "meteorit/meteorit.h"
#include "meteorit/mgl.h"

MeteoritDisplay *dpy;
MeteoritWindow *win;
MeteoritWindowDesc desc = {0};
if (meteorit_init(&dpy) != 0)
    return -1;
desc.width = 640;
desc.height = 480;
desc.title[0] = 'D'; desc.title[1] = 'e'; desc.title[2] = 'm'; desc.title[3] = 'o';
if (meteorit_window_create(dpy, &desc, &win) != 0)
    return -1;
MeteoritContext *ctx = meteorit_context_create(
    meteorit_window_surface(win), METEORIT_CONTEXT_DEPTH);
meteorit_make_current(ctx);
meteorit_clear(ctx, 0xFF102030u);
meteorit_fill_rect(ctx, 40, 40, 200, 120, 0xFFE0A040u);
meteorit_context_swap(ctx);
meteorit_window_present(win, 0);
```

* Дисплей: `meteorit_init`, `meteorit_shutdown`,
  `meteorit_get_display_info`, `meteorit_set_mode`.
* Окна: `meteorit_window_create`/`destroy`, `set_rect`, `set_title`,
  `surface`, `present`/`present_rect`. Показ кадра устроен через swapchain
  (цепочку из 2–3 буферов): `COMMIT` с damage (областью изменений) и
  acquire-fence (ожиданием готовности буфера), release-fence и frame
  callback через `METEORIT_EVENT_FRAME_DONE`; есть также `request_frame`,
  `buffer_age`, `set_acquire_fence`/`signal_fence`, `wait_fence` и счётчики
  композитора — `meteorit_get_compositor_stats`.
* Контекст: `meteorit_context_create`/`destroy`, `make_current`, `swap`,
  `native`; 2D-примитивы `clear`, `fill_rect`, `gradient_rect`, `line`.
* События: `meteorit_poll_event` (клавиатура, мышь, колесо,
  `METEORIT_EVENT_SURFACE_LOST`, `METEORIT_EVENT_FRAME_DONE`).
* OpenGL/MGL: `#include "meteorit/mgl.h"` (или `GL/gl.h`),
  `mglCreateContext`, `mglCreateContextSurface`, `mglMakeCurrent`,
  `mglSwapBuffers`, `mglAttachSurface`, `mglGetStats`, `mglVersion`.
  `MGLContext` — алиас `DGLContext`, поэтому существующие программы на
  `dgl.h` и `GL/gl.h` работают без изменений.

## Разрешение экрана и set-resolution

Meteorit при `meteorit_init()` автоматически берёт текущее доступное
разрешение из DRM/KMS (`card0`), если графический драйвер инициализирован.
Если драйвер недоступен, подсистема остаётся в разрешении по умолчанию
**1368x768** (`METEORIT_FALLBACK_WIDTH`/`METEORIT_FALLBACK_HEIGHT`), а окна
создаются как программные поверхности в памяти.

Сменить режим экрана через драйвер можно из shell или через сервер
`delta-driver`:

```
set-resolution 800x600
set-resolution 1280 1024
delta-driver set-resolution 800x600
```

Команда вызывает `SYS_DRM_SET_MODE` / `meteorit_set_mode()` и печатает
`SET-RESOLUTION: ok WxH bpp=32` либо сообщение об ошибке, если драйвер не
инициализирован или режим не поддерживается. GL-shell при смене режима
освобождает старый DRM-FB (framebuffer, кадровый буфер), заново захватывает
буфер нового размера и перерисовывает интерфейс; при внешнем modeset
(смене режима извне) `shgl_tick()` также обнаруживает новое разрешение и
восстанавливает вывод без чёрного экрана. В VirtualBox `vboxvideo`
сообщает VMMDev (виртуальному устройству VirtualBox) гостевую информацию и
графические возможности, запрашивает `VMMDevReq_GetDisplayChangeRequest2`
при старте и в сервисном цикле, а затем применяет `setvideomodehint` через
`delta_drm_set_mode_auto()`.

## Возможности OpenGL/MGL

* Матрицы и стеки, immediate mode и vertex arrays, клиппинг, текстуры,
  освещение до 8 источников, материалы, z-буфер, culling (отсечение
  невидимых граней), scissor (ограничение области вывода), alpha
  test/blending, display lists, `glReadPixels`/`glDrawPixels`.
* GLU: `gluPerspective`, `gluOrtho2D`, `gluLookAt`, `gluSphere`,
  `gluCylinder`, `gluDisk`, `gluProject`, `gluUnProject`.
* Растеризация целочисленная (Q16.16 + барицентрические аккумуляторы),
  вершинный конвейер использует SSE (SIMD-расширения процессора x86); 2D-операции
  пишут парами пикселей 64-битными словами. В QEMU TCG (режиме программной
  эмуляции процессора) рендер программный, без аппаратного 3D GPU; `glcube`
  рисует напрямую в DRM framebuffer и переключает scanout page flip.
* Ограничения: OpenGL 1.1 fixed-function, без GLSL/FBO/VBO/3D-текстур и
  мипмапов (mipmap); fog (туман) и polygon mode упрощены.

## Mesa (archive.mesa3d.org)

В `mesa/` включены публичные заголовки Mesa (`GL/gl.h`, `glext.h`,
`glcorearb.h`, `glu.h`, `KHR/khrplatform.h`) и текст лицензии MIT. Mesa —
эталонная свободная реализация OpenGL; заголовки служат эталоном API и
основой для будущего переноса Gallium/softpipe за интерфейс MGL. Полное
дерево Mesa 24.3.4 загружается скриптом:

```
tools/fetch_mesa.sh mesa-24.3.4 third_party/mesa
```

Полноценная сборка Mesa на текущей платформе не ведётся: DeltaOS —
freestanding ОС (самостоятельная система без стандартной библиотеки
операционной системы) без libc/POSIX/pthread/dlopen и без LLVM, тогда как
Mesa требует Meson и развитый пользовательский рантайм.

## Сборка и установка

* `make meteorit` (синоним `make graphics`) собирает
  `distr/system/lib/libmeteorit.dlib` и `distr/system/lib/libGL.dlib`.
* `make all`/`make iso` копируют дерево `/system/src/meteorit` в FAT32-образ,
  ESP (EFI System Partition) и ISO через `tools/install_meteorit.sh` и
  `--meteorit-dir` в `tools/make_iso.py`.
* Приложения подключают исходники через `extra_sources.txt`
  (`system/meteorit/src/dgl.c`, `glu.c`, при необходимости `meteorit.c`,
  `mgl.c`); include-путь `system/meteorit/include` добавлен в `PROG_CFLAGS`.

## Проверка

* `make test-gl-qemu` — `testmenu.elf gltest` (матрицы, треугольники,
  z-буфер, текстуры, освещение, vertex arrays, display lists, GLU,
  `glReadPixels`, 2D) и `glcube` с проверкой цветного кадра через QEMU
  `screendump`.
* `make test-shell-gl-qemu` — OpenGL-рендер shell через Meteorit/DRM.
* `make test-iso-qemu` — наличие и доступность `/system/src/meteorit` в ISO.

## Compute-каркасы (этап 7)

- `include/meteorit/delta_compute.h`, `include/meteorit/vulkan.h`,
  `include/meteorit/opencl.h`, `src/compute.c` — DeltaCompute поверх
  `DeltaMemObject` (общего реестра памяти): буферы, очередь `cmd_queue`,
  fences; каркасы Vulkan и OpenCL используют единые объекты памяти.
- Шина `programs/common/meteorit_bus.*` содержит fast-path (быстрый путь)
  `MBUS_MSG_COMPUTE_SUBMIT/DONE` и control-plane (плоскость управления)
  `org.deltaos.Compute` (`Submit`, `WaitFence`, `GetInfo`).
- Host-тест: `make test-meteorit-compute`.

## 8.5 Контракт клиента

- События привязаны к окну: `meteorit_window_poll_event(win, &ev)` и
  `meteorit_window_wait_frame(win, timeout_ms, &ev)`;
  `meteorit_display_poll_event` и старый `meteorit_poll_event` оставлены
  для одного окна и совместимости.
- Буферы окон создаются через системный реестр `DeltaMemObject`
  (`SYS_DELTA_MEM`, `dmem_manager_init_service`/`dmem_os_create`);
  `meteoritd` получает глобальный `mem_id`/handle и маппит backing через
  реестр (`dmem_svc_export` → `md_buffer_from_mem`).
- Публичные ошибки: `METEORIT_ERR_STALE_GEN/TIMEOUT/DENIED/INVALID/BUSY/NO_RES/BUS/SERVER`.
- TUI: `meteorit_tui_put_utf8`, поддержка UTF-8 и кириллицы, per-window
  события, resize без пересоздания окна. `glcube` рисует в поверхность окна
  напрямую.

### Форматы пикселей (10.1.3)

Канонические форматы и правила конверсии и альфы описаны в
`drivers/gpu/delta_fmt.h`; `DMEM_FMT_RGB/BGR/ARGB` и `MD_FMT_RGB/BGR/ARGB`
оставлены совместимыми алиасами `DELTA_FMT_*`.
