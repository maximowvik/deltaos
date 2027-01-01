# Mesa (OpenGL) — импорт для Meteorit

Mesa — открытая реализация OpenGL; её публичные заголовки нужны Meteorit
как эталон интерфейса. Для новичка: заголовок (header) объявляет функции и
типы, но не содержит их реализации, поэтому его можно использовать как
описание стандартного API.

Источник: <https://archive.mesa3d.org/> (архив официальных релизов Mesa).
Зафиксированная версия для полного исходного дерева: `mesa-24.3.4`.

В каталоге `mesa/include` лежат публичные заголовки Mesa (`GL/gl.h`,
`GL/glext.h`, `GL/glcorearb.h`, `GL/glu.h`, `KHR/khrplatform.h`), а
`mesa/LICENSE` — текст лицензии Mesa (MIT). Полное дерево Mesa
загружается скриптом `tools/fetch_mesa.sh`:

    tools/fetch_mesa.sh mesa-24.3.4 third_party/mesa

Почему пока не весь Mesa компилируется: DeltaOS — freestanding ОС (без
стандартной библиотеки ОС) без libc/POSIX/pthread/dlopen и без LLVM, тогда
как Mesa требует Meson, libdrm и развитый пользовательский рантайм. Meteorit
уже предоставляет Linux-подобный слой DRM/KMS (без X.Org/Wayland) и
совместимый с OpenGL 1.1 интерфейс MGL (`meteorit/mgl.h`, реализация
`src/dgl.c`). Включённые в репозиторий заголовки Mesa используются как
эталон API и основа для переноса драйвера Gallium/softpipe за интерфейс MGL.

Для 4.L2.4 реализован минимальный **llvmpipe-совместимый слой**:
`include/meteorit/llvmpipe.h` и `src/llvmpipe.c` — SIMD-заливка и blit
(копирование участков изображения) с SSE2, многопоточное разбиение строк,
scanline-растеризатор треугольников и статистика; `dgl.c` использует его
для `glClear`/`dgl2dClear`. Полноценный Gallium/llvmpipe из дерева Mesa и
драйверы iris/radeonsi/nouveau остаются следующими шагами после появления
libdrm и DRM render-node submit API (интерфейса отправки заданий рендер-узлу).
