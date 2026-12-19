# Mesa (OpenGL) — импорт для Meteorit

Источник: <https://archive.mesa3d.org/> (архив официальных релизов Mesa).
Зафиксированная версия для полного исходного дерева: `mesa-24.3.4`.

В каталоге `mesa/include` лежат публичные заголовки Mesa (`GL/gl.h`,
`GL/glext.h`, `GL/glcorearb.h`, `GL/glu.h`, `KHR/khrplatform.h`), а
`mesa/LICENSE` — текст лицензии Mesa (MIT). Полное дерево Mesa
загружается скриптом `tools/fetch_mesa.sh`:

    tools/fetch_mesa.sh mesa-24.3.4 third_party/mesa

Почему пока не весь Mesa компилируется: DeltaOS — freestanding ОС без
libc/POSIX/pthread/dlopen и без LLVM, тогда как Mesa требует Meson,
libdrm и развитый пользовательский рантайм. Meteorit уже предоставляет
Linux-подобный слой DRM/KMS (без X.Org/Wayland) и совместимый с OpenGL 1.1
интерфейс MGL (`meteorit/mgl.h`, реализация `src/dgl.c`). Вендоренные
заголовки Mesa используются как эталон API и основа для переноса
Gallium/softpipe-драйвера за интерфейс MGL.
