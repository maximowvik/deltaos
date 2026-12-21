# Meteorit — графическая подсистема DeltaOS (`/system/meteorit`)

Meteorit повторяет архитектуру Linux DRM/KMS без X.Org и Wayland: ядро
управляет режимом экрана, VRAM и композитингом окон, а приложения получают
единый API по образцу Windows (дисплей → окно → поверхность → контекст →
презентация) и OpenGL 1.1-совместимый слой MGL. Вся подсистема
устанавливается в `/system/meteorit`.

```
/system/meteorit/
  include/meteorit/meteorit.h — единый API подсистемы (дисплей, окна, события)
  include/meteorit/mgl.h      — MGL: OpenGL-совместимый контекст/поверхность
  include/GL/gl.h             — публичный OpenGL 1.1 API
  include/GL/glu.h            — GLU: проекции, камера, примитивы, project/unproject
  include/GL/dgl.h            — платформенный слой DGL (DRM/framebuffer, 2D)
  src/meteorit.c              — реализация Meteorit API поверх DRM/KMS и DRM-WM
  src/mgl.c                   — обёртка MGL над DGL («mgl*»)
  src/dgl.c                   — программный OpenGL 1.1 и 2D-ускоритель
  src/glu.c                   — реализация GLU
  lib/libmeteorit.a           — Meteorit + MGL + DGL (собирается Makefile)
  lib/libGL.a                 — только GLU + DGL для существующих программ
  mesa/include/...            — публичные заголовки Mesa (GL/*.h, KHR/*.h)
  mesa/LICENSE                — лицензия Mesa (MIT)
  mesa/README.md              — происхождение и способ загрузки полного Mesa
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
  `surface`, `present` (композитинг DRM-WM).
* Контекст: `meteorit_context_create`/`destroy`, `make_current`, `swap`,
  `native`; 2D-примитивы `clear`, `fill_rect`, `gradient_rect`, `line`.
* События: `meteorit_poll_event` (клавиатура, мышь, колесо).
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
освобождает старый DRM-FB, заново захватывает буфер нового размера и
перерисовывает интерфейс; при внешнем modeset `shgl_tick()` также
обнаруживает новое разрешение и восстанавливает вывод без чёрного экрана.
В VirtualBox `vboxvideo` сообщает VMMDev гостевую информацию/графические
возможности, запрашивает `VMMDevReq_GetDisplayChangeRequest2` при старте и
в сервисном цикле, а затем применяет `setvideomodehint` через
`delta_drm_set_mode_auto()`

## Возможности OpenGL/MGL

* Матрицы и стеки, immediate mode и vertex arrays, клиппинг, текстуры,
  освещение до 8 источников, материалы, z-буфер, culling, scissor,
  alpha test/blending, display lists, `glReadPixels`/`glDrawPixels`.
* GLU: `gluPerspective`, `gluOrtho2D`, `gluLookAt`, `gluSphere`,
  `gluCylinder`, `gluDisk`, `gluProject`, `gluUnProject`.
* Растеризация целочисленная (Q16.16 + барицентрические аккумуляторы),
  вершинный конвейер использует SSE; 2D-операции пишут парами пикселей
  64-битными словами. В QEMU TCG рендер программный (без аппаратного 3D GPU);
  `glcube` рисует напрямую в DRM framebuffer и переключает scanout page flip.
* Ограничения: OpenGL 1.1 fixed-function, без GLSL/FBO/VBO/3D-текстур и
  мипмапов; fog/polygon mode упрощены.

## Mesa (archive.mesa3d.org)

В `mesa/` вендорены публичные заголовки Mesa (`GL/gl.h`, `glext.h`,
`glcorearb.h`, `glu.h`, `KHR/khrplatform.h`) и текст лицензии MIT. Они
служат эталоном API и основой для будущего переноса Gallium/softpipe за
интерфейс MGL. Полное дерево Mesa 24.3.4 загружается скриптом:

```
tools/fetch_mesa.sh mesa-24.3.4 third_party/mesa
```

Полноценная сборка Mesa на текущей платформе не ведётся: DeltaOS —
freestanding ОС без libc/POSIX/pthread/dlopen и без LLVM, тогда как Mesa
требует Meson и развитый пользовательский рантайм.

## Сборка и установка

* `make meteorit` (синоним `make graphics`) собирает
  `distr/system/meteorit/lib/libmeteorit.a` и `libGL.a`.
* `make all`/`make iso` копируют дерево `/system/meteorit` в FAT32-образ,
  ESP и ISO через `tools/install_meteorit.sh` и `--meteorit-dir` в
  `tools/make_iso.py`.
* Приложения подключают исходники через `extra_sources.txt`
  (`system/meteorit/src/dgl.c`, `glu.c`, при необходимости `meteorit.c`,
  `mgl.c`); include-путь `system/meteorit/include` добавлен в `PROG_CFLAGS`.

## Проверка

* `make test-gl-qemu` — `testmenu.elf gltest` (матрицы, треугольники,
  z-буфер, текстуры, освещение, vertex arrays, display lists, GLU,
  `glReadPixels`, 2D) и `glcube` с проверкой цветного кадра через QEMU
  `screendump`.
* `make test-shell-gl-qemu` — OpenGL-рендер shell через Meteorit/DRM.
* `make test-iso-qemu` — наличие и доступность `/system/meteorit` в ISO.

## Compute-каркасы (этап 7)

- `include/meteorit/delta_compute.h`, `include/meteorit/vulkan.h`,
  `include/meteorit/opencl.h`, `src/compute.c` — DeltaCompute поверх
  `DeltaMemObject`: буферы, очередь `cmd_queue`, fences; Vulkan и OpenCL
  каркасы используют единые объекты памяти.
- Шина `programs/common/meteorit_bus.*` содержит fast-path
  `MBUS_MSG_COMPUTE_SUBMIT/DONE` и control-plane `org.deltaos.Compute`
  (`Submit`, `WaitFence`, `GetInfo`).
- Host-тест: `make test-meteorit-compute`.
