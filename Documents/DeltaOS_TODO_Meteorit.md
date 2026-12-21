# 📋 DeltaOS ТОDO Lіѕt — графическая подсистема Meteorit

**Версия:** 1.0
**Дата:** 20 декабря 2026
**Автор:** Виктор Максимов
**Статус:** план переработки и оптимизации (`Meteorit` + `D-Bus / DeltaIPC`)

---

## Целевая архитектура

Переход от библиотечного подхода (`libmeteorit.dlib` / `libGL.dlib` с прямым
доступом к framebuffer и разрозненными путями вывода) к изолированной
графической подсистеме:

```text
Ядро (DRM/KMS, HAL, usrdrv, lcompat, эксклюзивный lease)
        ↓
D-Bus / DeltaIPC (control-plane + быстрый бинарный data-plane, shm, fence)
        ↓
Meteorit (meteoritd: compositor/WM, DGL/MGL OpenGL 1.1, каркас Vulkan/OpenCL)
        ↓
Системные и пользовательские программы (shell, mc, nano, testmenu.elf)
```

### Ключевые принципы

- **Единственный владелец экрана:** только системный сервис `meteoritd`
  владеет DRM/KMS-выходом и scanout/VRAM. Прямой `FB_GET/SET` и
  `page_flip` из обычных user-space процессов запрещены.
- **Никакой обратной совместимости с `fb-direct` в штатном режиме:**
  программы переписываются под клиентский SDK `libmeteorit`, который
  работает через `DeltaIPC`, `shm` и `fence`. Аварийный вывод остаётся
  только в `COM1` / rescue-режиме.
- **Разделение control-plane и data-plane:**
  - **Control / RPC plane (D-Bus поверх DeltaIPC):** регистрация окон,
    `set-resolution`, hotplug, фокус, права, перезапуск драйверов,
    системные события.
  - **Fast / Data plane (бинарный DeltaIPC + `shm` + `fence`):**
    `COMMIT`, `FRAME_DONE`, ввод (`EV_KEY/REL/ABS/WHEEL`), передача
    графических и compute-буферов без копирования пикселей.
- **Единый объект памяти (`DeltaMemObject`):** один дескриптор
  буфера/изображения (`mem_id`, размер, `pitch`, формат, домен
  кэширования, `fence`) для `Compositor`, `MGL/OpenGL`, будущих
  `Vulkan` и `OpenCL`.
- **Устранение мерцания:** единый владелец кадра, атомарный
  `set-resolution`, `damage rects`, double/triple buffering, вынесенный
  слой курсора и синхронизация по `fence` / `commit_seq`.

---

## Текущее состояние (по README и репозиторию)

### Уже реализовано

- [x] **M.1** Ядро и драйверы: HAL/devfs (`kernel/hal.{h,c}`),
  user-space драйверы (`kernel/usrdrv.{h,c}`, sandbox, crash recovery),
  совместимость с Linux (`kernel/lcompat*.{h,c}`: DRM/KMS
  `mode_set/page_flip/dpms`, `input EV_KEY/REL/ABS`).
- [x] **M.2** Видеодрайверы: `qemu-vga` (Bochs VBE `1024x768x32`,
  `SYS_DRV_FB_GET/SET`), `vboxvideo` (PCI `80EE:BEEF`,
  `VMMDevReq_GetDisplayChangeRequest2`, `delta_drm_set_mode_auto()`).
- [x] **M.3** Meteorit (`/system/src/meteorit`):
  `include/meteorit/meteorit.h`, `mgl.h`, `GL/gl.h`, `glu.h`, `dgl.h`;
  `src/meteorit.c`, `mgl.c`, `dgl.c` (целочисленная растеризация
  `Q16.16`, вершинный конвейер на `SSE`, 2D-запись 64-битными парами
  пикселей), `glu.c`.
- [x] **M.4** Сборка `libmeteorit.dlib` и `libGL.dlib`, автоподхват
  разрешения из `card0` с fallback `1368x768`, заголовки `mesa/`
  (эталон API без сборки полного Mesa 24.3.4 в freestanding-окружении).
- [x] **M.5** Ввод и IPC: PS/2 и USB HID клавиатура, PS/2 мышь с
  колесом, `DeltaIPC` (бинарный протокол, `shm`, D-Bus адаптер),
  `mmap/munmap`.
- [x] **M.6** Клиенты и тесты: `shell`, `mc`, `nano`, `testmenu.elf`
  (`gltest`, `glcube`), цели `make test-gl-qemu`,
  `make test-shell-gl-qemu`, `make test-iso-qemu`.

### Основные проблемы и причины мерцания

1. **Конфликт владельцев буфера:** смешение прямого scanout/`page_flip`
   (например, в `glcube`), оконного пути (`meteorit_context_swap` →
   `meteorit_window_present`) и обновлений `shgl_tick()` / ранней
   консоли.
2. **Неатомарный `set-resolution` / modeset:** риск гонок при
   освобождении старого DRM-FB и выделении нового в `qemu-vga` и
   `vboxvideo`.
3. **Отсутствие жёсткой синхронизации и `damage rects`:** лишние
   копирования всего экрана `1024x768x32` / `1368x768x32`, отсутствие
   `FRAME_DONE`/fence и возможные расхождения по `pitch` (stride).
4. **Атрибуты маппинга BAR0/MMIO:** возможные просадки
   производительности и артефакты при прямой записи без `backbuffer` и
   правильного write-combining в `long mode`.

---

## Архитектура D-Bus / DeltaIPC

### Пространство имён сервисов

| Сервис | Владелец | Назначение |
| :--- | :--- | :--- |
| `org.deltaos.Kernel` | Ядро / `usrdrv` | Эксклюзивный DRM-lease для `meteoritd`, статус драйверов, события падения/перезапуска (`DriverEvent`) |
| `org.deltaos.Display` | `meteoritd` (control) | Режимы экрана, `SetResolution`, `GetOutputs`, `Dpms`, сигнал `OutputChanged` |
| `org.deltaos.Meteorit` | `meteoritd` (control) | Жизненный цикл окон (`CreateSurface`/`DestroySurface`), фокус, z-order, права доступа к `DeltaMemObject` |
| `org.deltaos.Compute` | `meteoritd` / compute | Пулы `DeltaMemObject`, очереди команд (`MGL`/Vulkan/OpenCL), синхронизация `fence` |

### Control-plane методы и сигналы

- `Display.SetResolution(w, h, refresh_mhz, flags) -> status, mode_id`
- `Display.GetOutputs() -> outputs[]` (`connector`, `w`, `h`, `pitch`, `format`)
- `Meteorit.CreateSurface(desc) -> surface_id, bus_channel_id`
- `Meteorit.DestroySurface(surface_id)`
- `Meteorit.RequestFocus(surface_id)`
- `Kernel.DriverEvent(driver_name, state, generation)`

### Fast-path сообщения (бинарный конверт DeltaIPC)

Единый заголовок: `magic`, `version`, `msg_type`, `flags`, `sender_pid`,
`seq`, `payload_len`.

- `MSG_MEM_ATTACH`: привязка `mem_id` (`size`, `pitch`, `format`,
  `domain_mask`) к `surface_id`.
- `MSG_SURF_COMMIT`: `surface_id`, `commit_seq`, `acquire_fence_id`,
  `damage_count`, массив `rect{x, y, w, h}`.
- `MSG_FRAME_DONE`: `surface_id`, `commit_seq`, `release_fence_id`,
  `present_ts_ns`.
- `MSG_INPUT_EVENT`: `target_surface_id`, `type`
  (`KEY`/`REL`/`ABS`/`WHEEL`), `code`, `value`, `local_x`, `local_y`,
  `ts_ns`.

### Безопасность, владение памятью и устойчивость

- **Поколения (`generation`):** монотонный `gen_id` у `meteoritd` и
  DRM-lease. При перезапуске композитора старые `mem_id`/`fence`
  отклоняются с `ERR_STALE_GEN`, клиент пересоздаёт поверхности.
- **Запрет raw-указателей:** в IPC передаются только ID/хендлы
  объектов с проверкой `pid` и прав на стороне ядра/шины.
- **Backpressure и квоты:** при переполнении очереди коммитов (нет
  свободного буфера в triple-buffer) шина/SDK ограничивает частоту или
  отбрасывает промежуточный кадр.
- **Очистка при падении клиента:** ядро/шина шлёт `SurfaceLost(pid)` в
  `meteoritd`, тот удаляет поверхность, освобождает `mem_id` и
  пересчитывает `damage`.

---

## Этап 0: Диагностика и замеры (Baseline)

### 0.1 Инструментирование и baseline

- [x] **0.1.1** Добавить тайминги в `COM1` для операций `SURF_COMMIT`,
  композитинга (`compose`), `memcpy` в MMIO и `page_flip`:
  - [x] Точки замера в `kernel/drm.c`, `kernel/drm_wm.c`,
    `kernel/usrdrv.c`, `kernel/lcompat.c`;
  - [x] Точки замера в `drivers/gpu/qemu-vga` и `drivers/gpu/vboxvideo`;
  - [x] Единый формат лога `METEORIT_PERF` с длительностью в микросекундах;
  - [x] Счётчики FPS, времени кадра, числа commit/flip/копирований.
- [x] **0.1.2** Измерить baseline в QEMU (`qemu-vga`) и VirtualBox
  (`vboxvideo`): FPS, время кадра, задержку `SURF_COMMIT`, время
  композитинга, стоимость `page_flip`.
- [x] **0.1.3** Проверить и задокументировать отсутствие паник ядра при
  перезапуске `usrdrv`, `qemu-vga` и `vboxvideo` (сценарии загрузки,
  выгрузки и crash recovery).

### Тесты по этапу 0

- [x] **0.T1** QEMU-прогон `qemu-vga` с логами `METEORIT_PERF` и фиксацией
  baseline в отчёте.
- [x] **0.T2** VirtualBox-прогон `vboxvideo` с фиксацией baseline и
  проверкой `VMMDevReq_GetDisplayChangeRequest2`.
- [x] **0.T3** Документация: `Documents/os/4.5-meteorit-baseline.md`,
  обновление `Documents/os/README.md` и `Documents/DeltaOS_TODO_Meteorit.md`.

### 0.2 Реализованные компоненты этапа 0

- [x] **0.2.1** Модуль `kernel/meteorit_perf.{h,c}`: TSC→мкс, счётчики
  `surf_commit/compose/mmio_copy/page_flip`, кадровые метрики FPS,
  ограничение частоты событий COM1, отчёт `op=summary`/`op=report`.
- [x] **0.2.2** Хуки: `kernel/drm.c` (flip), `kernel/drm_wm.c`
  (commit/compose/mmio), `kernel/usrdrv.c` (load/crash/restart/failed),
  `kernel/lcompat.c` (module load/unload), `drivers/gpu/qemu-vga` и
  `drivers/gpu/vboxvideo` (`driver_init`).
- [x] **0.2.3** Диагностическая команда `drmperf` в `kernel/shell.c` и
  `/programs/debug/testmenu.elf drmperf`; тестовая программа
  `programs/meteorit-baseline-test` и цель
  `make test-meteorit-baseline-qemu`.
- [x] **0.2.4** Исправлена привязка переиспользуемых scheduler-слотов
  `task_id` в `kernel/thread.c` (старый zombie-поток больше не
  перехватывает `proc_current_pid()` нового драйвера).

### 0.3 Документация и тесты этапа 0

- [x] **0.3.1** `Documents/os/4.5-meteorit-baseline.md` содержит формат
  логирования, точки замера, пример baseline QEMU/VirtualBox и проверку
  рестарта `usrdrv`.
- [x] **0.3.2** `tests/test_meteorit_baseline_qemu.py` проверяет QEMU
  `qemu-vga` и VirtualBox `vboxvideo`, ненулевые счётчики, кадровые
  метрики, события `crash/restart/failed` и отсутствие паник.

---

## Этап 1: Жёсткий lock в ядре (Эксклюзивное владение)

### 1.1 Единственный владелец экрана

- [x] **1.1.1** Модифицировать `kernel/usrdrv.c` и `kernel/lcompat.c`:
  запретить системные вызовы прямого доступа к framebuffer
  (`FB_GET`/`FB_SET`/`page_flip` и прямые DRM-FB map) для всех
  процессов, кроме `meteoritd`.
  - [x] Ввести владельца/`lease_id` для DRM-выхода и таблицу разрешений;
  - [x] Возвращать `EPERM`/`EACCES` для неавторизованных процессов;
  - [x] Сохранить разрешённый доступ для загрузчика/ранней консоли и
    rescue-режима.
- [x] **1.1.2** Реализовать эксклюзивный DRM-lease для `meteoritd` через
  сервис `org.deltaos.Kernel`: выдача, обновление `generation`, отзыв
  при завершении владельца, повторная выдача после рестарта.
- [x] **1.1.3** Добавить обработку `fence` при `page_flip` на уровне ядра:
  - [x] `fence_id` в запросе flip и `acquire/release`-семаника;
  - [x] ожидание с таймаутом и диагностикой времени ожидания;
  - [x] уведомление о завершении кадра (`FRAME_DONE`).
- [x] **1.1.4** Реализовать генерацию события `DriverEvent` при
  crash-recovery видеодрайверов (`qemu-vga`/`vboxvideo`) с полями
  `driver_name`, `state`, `generation`; доставка через ядро/DeltaIPC.
  Автоперезапуск видеодрайверов (`max_restarts=2`) и hot-restart/fallback
  на стандартный `stdvga` реализованы.

### Тесты по этапу 1

- [x] **1.T1** QEMU-тест: сторонний процесс получает отказ на прямой
  `FB_GET/SET/page_flip`; `meteoritd` получает lease и рисует кадр.
- [x] **1.T2** Тест crash-recovery: горячий перезапуск `qemu-vga`,
  автоматический restart при сбое и замена сломанного драйвера на
  стандартный `stdvga`; проверка `DriverEvent`, отсутствие паники ядра
  и восстановление lease/DRM (`make test-meteorit-video-recovery-qemu`).
- [x] **1.T3** Документация: `Documents/os/4.5-meteorit-lock.md`,
  обновление индекса документации.

---

## Этап 2: Шина D-Bus / DeltaIPC (Control & Data Plane)

### 2.1 Control-plane и сервисы

- [x] **2.1.1** Зарегистрировать пространства имён сервисов:
  `org.deltaos.Kernel`, `org.deltaos.Display`, `org.deltaos.Meteorit`,
  `org.deltaos.Compute`; добавить реестр владельцев и маршрутизацию.
- [x] **2.1.2** Реализовать control-plane методы:
  - [x] `Display.SetResolution`, `Display.GetOutputs`, `Display.Dpms`,
    сигнал `OutputChanged`;
  - [x] `Meteorit.CreateSurface`, `Meteorit.DestroySurface`,
    `Meteorit.RequestFocus`;
  - [x] `Kernel.DriverEvent`.
- [x] **2.1.3** Внедрить проверки безопасности: ACL на сервисы и
  поверхности, валидацию `pid`/sender, проверку `generation`
  (возврат `ERR_STALE_GEN` для устаревших хендлов).
- [x] **2.1.4** Реализовать очистку ресурсов (`SurfaceLost`) при
  аварийном завершении клиента: сигнал от ядра/шины в `meteoritd`,
  удаление поверхностей, `mem_id` и пересчёт `damage`.

### 2.2 Fast-path и бинарный DeltaIPC

- [x] **2.2.1** Зафиксировать бинарный конверт DeltaIPC: `magic`,
  `version`, `msg_type`, `flags`, `sender_pid`, `seq`, `payload_len`;
  сериализация/десериализация с проверкой границ.
- [x] **2.2.2** Реализовать сообщения:
  - [x] `MSG_MEM_ATTACH` (`mem_id`, `size`, `pitch`, `format`,
    `domain_mask`, `surface_id`);
  - [x] `MSG_SURF_COMMIT` (`surface_id`, `commit_seq`,
    `acquire_fence_id`, массив damage rects);
  - [x] `MSG_FRAME_DONE` (`surface_id`, `commit_seq`,
    `release_fence_id`, `present_ts_ns`);
  - [x] `MSG_INPUT_EVENT` (`KEY`/`REL`/`ABS`/`WHEEL`, `code`, `value`,
    `local_x`, `local_y`, `ts_ns`).
- [x] **2.2.3** Реализовать backpressure и квоты на очередь коммитов
  (защита от переполнения при triple-buffer, ограничение частоты или
  сброс промежуточного кадра).
- [x] **2.2.4** Добавить тестовый control-клиент и эмулятор клиента
  поверхности для проверки контрактов без композитора.

### Тесты по этапу 2

- [x] **2.T1** Host-тест: сериализация/десериализация всех сообщений,
  ACL, `pid`/`generation`, `ERR_STALE_GEN`, лимиты очереди коммитов.
- [x] **2.T2** QEMU-тест: `Display.SetResolution` через
  `org.deltaos.Display`, `OutputChanged`, создание/уничтожение
  поверхности, `SurfaceLost` при убийстве клиента.
- [x] **2.T3** Документация: `Documents/os/4.5-meteorit-ipc.md`,
  обновление `Documents/DeltaOS_TODO_Meteorit.md`.
  (Реализована библиотека/эмулятор шины; интеграция с отдельным
  `meteoritd` и реальным DRM-сервисом — этап 3.)

---

## Этап 3: Композитор meteoritd (Системный процесс)

### 3.1 Демон и композитинг

- [x] **3.1.1** Вынести логику композитинга из библиотек
  `libmeteorit.dlib`/`libGL.dlib` в отдельный демон `meteoritd` в
  `system/meteoritd/`; добавить сервис `etc/services/meteoritd.link` и
  запуск через `deltaInit`. (Ядро сцены/композитинга создано в
  `system/meteoritd/`, сервис запускается deltaInit в пассивном режиме до
  перевода клиентов на этапах 5–6.)
- [x] **3.1.2** Реализовать Scene Graph и управление Z-order окон:
  - [x] дерево поверхностей/слоёв и порядок наложения;
  - [x] перемещение окна, изменение размера, сворачивание/закрытие;
  - [x] фокус и активная поверхность (`RequestFocus`).
- [x] **3.1.3** Внедрить объединение damage rects для минимизации
  перерисовки; перерисовывать только изменившиеся области.
- [x] **3.1.4** Реализовать double/triple buffering для поверхностей и
  синхронизацию `commit_seq` / `acquire_fence` / `release_fence`;
  backpressure при отсутствии свободного буфера.
- [x] **3.1.5** Вынести курсор в отдельный слой (программный слой в
  compositor; задел под аппаратный курсор и SVG-курсоры портируемых
  библиотек).
- [x] **3.1.6** Реализовать маршрутизацию ввода с implicit grab:
  - [x] доставка `KEY`/`REL`/`ABS`/`WHEEL` целевой поверхности;
  - [x] захват мыши при перетаскивании, освобождение при отпускании;
  - [x] локальные координаты `local_x`/`local_y`.
- [x] **3.1.7** Обеспечить атомарный `set-resolution` без мерцания и
  tearing: подготовка нового FB, атомарное переключение, освобождение
  старого FB после завершения кадра, синхронизация с драйвером.
- [x] **3.1.8** Убрать смешение `DGL`/`MGL`, оконной логики и
  `page_flip`: клиентские библиотеки больше не управляют scanout.
  (Закрыто: DRM-fallback удалён из `system/meteorit/src/meteorit.c`,
  `shell`/`shell_gl.c` работает через окно `meteoritd`
  (`meteorit_window_create/present`, `meteorit_poll_event`), при внешнем
  клиенте окно shell уничтожается/пересоздаётся, прямых DRM-вызовов в
  shell/glcube/gltest нет.)

### Тесты по этапу 3

- [x] **3.T1** QEMU-тест композитора: два окна, Z-order, damage rects,
  перекрытие, перемещение, фокус и `implicit grab`
  (`make test-meteoritd-qemu`, host `make meteoritd-test`).
- [x] **3.T2** Тест modeset: многократная смена разрешений
  (`800x600`, `1024x768`, `1280x1024`, `1368x768`) во время активной
  отрисовки — без чёрного экрана и tearing.
- [x] **3.T3** Документация: `Documents/os/4.5-meteoritd.md`,
  обновление индекса и `Documents/os/4.4-opengl.md`.

---

## Этап 4: Единый Memory/Compute слой

### 4.1 DeltaMemObject и синхронизация

- [x] **4.1.1** Ввести структуры `delta_mem_t`, `delta_sync_t`,
  `cmd_queue_t` в IPC-путь (`meteoritd`) и заголовки SDK
  (`system/meteorit/delta_mem.h`); определить `mem_id`, `size`, `pitch`,
  `format`, домен кэширования (`domain_mask`) и `fence`-поля.
  (Отдельная kernel-таблица объектов памяти — в следующем шаге 4.1.5.)
- [x] **4.1.2** Реализовать единый объект `DeltaMemObject` (дескриптор
  буфера с `mem_id`, `pitch`, формат, домен кэширования, fence) с
  созданием/уничтожением/attach и проверкой прав.
- [x] **4.1.3** Отвязать `system/meteorit/src/dgl.c` и `mgl.c` от
  прямого доступа к scanout и оконной логике; они рисуют в переданный
  буфер/объект памяти (DGL/MGL уже surface-only, добавлен учёт
  выровненного pitch).
- [x] **4.1.4** Оптимизировать `pitch` и 64-бит/SSE fast-path записи
  пикселей в `dgl.c`; замерить время отрисовки в QEMU (`draw_us` в
  `test-mem`).
- [x] **4.1.5** Обеспечить сквозной проход `DeltaMemObject` без
  копирования: compute-задача → `surface` → `meteoritd` (zero-copy).
  (Kernel shared memory увеличен до `IPC_SHM_MAX_PAGES=1024` (4 МиБ) с
  динамической таблицей физических страниц; добавлены
  `delta_mem_os.c` (`dmem_os_create/import/release`), per-process
  аргументы программ для `delta_spawn`, QEMU-тест `memipc`:
  300×240, 75 страниц, parent/child zero-copy через общую mapping;
  `make test-memipc-qemu`.)

### Тесты по этапу 4

- [x] **4.T1** Host-тест: жизненный цикл `DeltaMemObject`, `pitch`
  (включая выравнивание), домены кэширования, fence и `cmd_queue_t`
  (`make test-meteorit-memory`).
- [x] **4.T2** QEMU-тест: отрисовка в `DeltaMemObject`, передача в
  `meteoritd`, проверка zero-copy и отсутствия порчи памяти
  (`make test-meteoritd-qemu`, `test-mem`).
- [x] **4.T3** Документация: `Documents/os/4.5-meteorit-memory.md`,
  обновление `Documents/os/4.4-opengl.md`.

---

## Этап 5: Новый клиентский SDK libmeteorit

### 5.1 Клиент IPC + shm + fence

- [x] **5.1.1** Переписать `system/meteorit/src/meteorit.c` и `mgl.c`
  как тонкие клиенты шины DeltaIPC: `CreateSurface`, `MEM_ATTACH`,
  `SURF_COMMIT`, ожидание `FRAME_DONE`, обработка `INPUT_EVENT`.
  (`meteorit_client.c`, `/system/services/meteoritd/pid`, IPC-ветка
  `meteorit.c` с fallback; `mgl.c` получил `mglCreateContextWindow`/
  `mglAttachWindow`, `mglSwapBuffers` отправляет SURF_COMMIT.)
- [x] **5.1.2** Сохранить заголовки `GL/gl.h` и `mesa/` как эталон API
  для совместимости; сохранить существующие вызовы `meteorit_*`.
- [x] **5.1.3** Убрать прямой scanout из `testmenu.elf`/`glcube` и
  перевести его в обычный клиентский режим через `MSG_SURF_COMMIT`.
  (`gltest` создаёт MGL-окно, `glcube` рисует в полноэкранное окно
  Meteorit; прямой DRM-FB/page_flip из glcube убран.)
- [x] **5.1.4** Реализовать обработку `ERR_STALE_GEN` в SDK:
  автоматическое пересоздание поверхностей/хендлов при рестарте
  `meteoritd`. (`-4/-2` маппятся в `MCL_ERR_STALE_GEN`,
  `meteorit_window_present` перечитывает PID, пересоздаёт surface/attach
  и повторяет commit; проверено `test-meteorit-client-qemu`.)
- [x] **5.1.5** Обновить сборку `libmeteorit.dlib`/`libGL.dlib` и формат
  `docs` по публичному API клиента. (Сборка `meteorit_client.o` в
  libmeteorit и программах; добавлен `Documents/os/4.5-meteorit-sdk.md`.)

### Тесты по этапу 5

- [x] **5.T1** QEMU-тест: окно с MGL рисует через `SURF_COMMIT`,
  получает ввод через `INPUT_EVENT`, переживает рестарт `meteoritd`
  (пересоздание после `ERR_STALE_GEN`). (`make
  test-meteorit-client-qemu`; MGL-окно дополнительно проверяется в
  `make test-gl-qemu`.)
- [x] **5.T2** Host-тест SDK: сериализация запросов, fence-ожидания,
  обработка ошибок шины и `ERR_STALE_GEN`. (`tests/test_meteorit_sdk.c`,
  `make test-meteorit-sdk`: кодирование/декодирование, события ввода,
  `STALE_GEN`, `BUSY`, `mcl_wait_fence` с BUSY-опросами, таймаутом и
  ошибками шины/устаревшей генерации.)
- [x] **5.T3** Документация: `Documents/PROGRAMS.md`,
  `Documents/os/4.4-opengl.md`, `Documents/os/4.5-meteorit-sdk.md`.
  (Добавлены клиентский режим, IPC-окно, fence-wait и тесты этапа 5.)

---

## Этап 6: Переписывание системных программ и shell

### 6.1 Перевод пользовательской среды

- [x] **6.1.1** Адаптировать `shell` для работы через новый
  `libmeteorit` (рендеринг через композитор; ввод через
  `MSG_INPUT_EVENT`). (Закрыто в 3.1.8: `shell_gl.c` создаёт окно
  Meteorit, рисует в его shm-поверхность и читает `INPUT_EVENT` через
  `meteorit_poll_event`; при запуске внешних программ окно
  уничтожается/пересоздаётся.)
- [x] **6.1.2** Адаптировать `mc` и `nano` для работы в оконном режиме
  с получением ввода через `MSG_INPUT_EVENT`. (Реализованы общий
  TUI-рантайм `programs/common/meteorit_tui.{h,c}`, оконный рендер и
  ввод/мышь для `mc`/`nano`; `make test-nano` и
  `python3 tests/test_mc_qemu.py` — PASS; см.
  `Documents/os/4.5-meteorit-clients.md`.)
- [x] **6.1.3** Обновить `testmenu.elf` (`gltest`, `glcube`) для
  использования нового SDK и оконного режима. (Закрыто: `gltest`
  проверяет клиентское окно `MGLContext` через `meteorit_window_create`/
  `mglSwapBuffers`; `glcube` работает через окно `meteoritd`; прямых
  scanout-вызовов в графических путях нет. `drmtest` оставлен
  диагностическим тестом DRM API.)
- [x] **6.1.4** Ограничить аварийный вывод (fallback tty) только портом
  `COM1` или специальным rescue-флагом ядра; убрать прямые обходы
  композитора в штатном режиме. (Добавлены `kernel/rescue.{h,c}` и
  boot-флаг `rescue`/`delta.rescue`; без него fallback-консоль ядра при
  недоступном DRM уходит в COM1, VGA-вывод отключён; штатные клиенты
  работают через окна Meteorit/TUI-рантайм.)
- [x] **6.1.5** Обеспечить прохождение целей `make test-gl-qemu`,
  `make test-shell-gl-qemu`, `make test-iso-qemu`. (`test-gl-qemu`,
  `test-shell-gl-qemu` и `test-iso-qemu` — PASS. Причина прежнего
  double-fault на ISO: `cmpq` по 32-битному `syscall_exit_requested` в
  `kernel/syscall_asm.S` захватывал соседний `iso_cache_valid`, который
  на ISO становится 1 после чтения CD; заменено на `cmpl`.)

### Тесты по этапу 6

- [x] **6.T1** `make test-gl-qemu`: gltest/glcube через композитор,
  screendump подтверждает кадр; отсутствие прямого scanout. (PASS;
  интерактивная анимация glcube проверяется опросом кадров.)
- [x] **6.T2** `make test-shell-gl-qemu`: shell, прокрутка, ввод и
  переключение фокуса; `make test-iso-qemu` с ISO-образом.
  (`test-shell-gl-qemu` — PASS; `test-iso-qemu` — PASS: загрузка cd-only
  и cd-hdd, shell, `/programs/debug`, testmenu `deltafstest`/`posixtest`
  с CD; исправлен `cmpq`/`cmpl` в `kernel/syscall_asm.S`.)
- [x] **6.T3** Документация: `Documents/PROGRAMS.md`,
  `Documents/os/4.5-meteorit-clients.md`. (Создан
  `Documents/os/4.5-meteorit-clients.md`; добавлен раздел в
  `Documents/PROGRAMS.md`.)

---

## Этап 7: Расширение GPU-бэкендов

### 7.1 Драйверы и API

- [x] **7.1.1** Унифицировать интерфейсы драйверов в `drivers/gpu/`
  (`qemu-vga`, `vboxvideo`): общий контракт DRM/KMS и lease/fence.
  (Добавлен `drivers/gpu/gpu_driver.h` ABI 1 с `gpu_driver_desc_t` и caps;
  `DRM_CAP_LEASE/FENCE` в `sys_drm_info`; контракт применён к `qemu-vga`,
  `vboxvideo`, `stdvga`, `drm-kms`, `virtio-gpu`.)
- [x] **7.1.2** Добавить задел под драйвер `virtio-gpu` и расширение
  `lcompat` DRM/KMS. (Пакет `drivers/gpu/virtio-gpu` для PCI `1AF4:1050`,
  автоподгрузка в `etc/drivers.conf`; `linuxk_drm_extend`/caps/fence/
  atomic_commit/properties, host-тест 124 checks PASS.)
- [x] **7.1.3** Расширить каркасы `Vulkan` и `OpenCL` поверх единого
  `DeltaMemObject` (очереди команд, fences, `org.deltaos.Compute`).
  (`delta_compute.h/vulkan.h/opencl.h`, `compute.c` в `libmeteorit.dlib`;
  `meteorit_bus` `MBUS_MSG_COMPUTE_SUBMIT/DONE` и методы `Submit`,
  `WaitFence`, `GetInfo`; `test-meteorit-compute` PASS.)
- [ ] **7.1.4** Провести стресс-тесты на целевом железе и в
  гипервизорах (QEMU, VirtualBox), зафиксировать результаты.
  (QEMU-часть выполнена: `make test-gpu-stress-qemu` — PASS (4 цикла
  `drmtest stress`, hot-restart `qemu-vga`, ввод, восстановление
  `1280x1024x32`), `make test-drm-qemu` — PASS; ранее
  `test-video-audio-qemu`, `test-vbox-drivers` (QEMU + VirtualBox),
  `test-meteorit-video-recovery-qemu` — PASS. Остались стресс-прогоны
  на целевом железе и расширенный VirtualBox-стресс.)

### Тесты по этапу 7

- [x] **7.T1** QEMU/VirtualBox: регрессия `qemu-vga` и `vboxvideo`,
  стресс-тесты modeset, flip, ввода и рестарта драйверов.
  (`test-drm-qemu` — PASS: `drmtest hold` исправлен, внешний VRAM-буфер
  сохраняется после возврата из testmenu; `test-gpu-stress-qemu` —
  PASS (`DRM STRESS: cycles=4 flips=... PASS`, 2 hot-restart
  `qemu-vga`, ввод shell, финальный `drmtest stress`); ранее
  `test-video-audio-qemu`, `test-vbox-drivers` (QEMU + VirtualBox) и
  `test-meteorit-video-recovery-qemu` — PASS.)
- [x] **7.T2** Host-тест/сборка кадров Vulkan/OpenCL-заделов на
  `DeltaMemObject`. (`make test-meteorit-compute` и
  `make test-gpu-contract` — PASS.)
- [x] **7.T3** Документация: `Documents/os/4.5-meteorit-gpu.md`,
  обновление индекса. (Создан документ; ссылки добавлены в
  `Documents/os/README.md`, `drivers/gpu/README.md`,
  `system/meteorit/README.md`.)

---

## План тестирования и критерии приёмки

### Мерцание и modeset

- [ ] Многократная смена разрешений (`800x600`, `1024x768`,
  `1280x1024`, `1368x768`) и VMMDev display change в `vboxvideo` во
  время активной отрисовки проходит без чёрного экрана и tearing.
- [ ] Атомарный `set-resolution` не освобождает старый FB до завершения
  кадра и не допускает промежуточного пустого scanout.

### Ввод и фокус

- [ ] Корректное движение курсора и отрисовка без шлейфов.
- [ ] `implicit grab` при зажатой кнопке мыши и освобождение при
  отпускании.
- [ ] Прокрутка колесом в `mc` и `shell`.
- [ ] Бесшовное переключение фокуса между окнами через
  `RequestFocus`/`INPUT_EVENT`.

### Отказоустойчивость (`testmenu.elf`)

- [ ] Принудительное убийство клиента во время `MSG_SURF_COMMIT`:
  корректная очистка `surface` и `mem_id` (`SurfaceLost`).
- [ ] Перезапуск `meteoritd`: клиенты получают `ERR_STALE_GEN` и
  восстанавливают окна.
- [ ] Перезапуск `qemu-vga`/`vboxvideo` в `usrdrv`: корректная
  обработка `DriverEvent` без падения ядра.

### Регрессии сборки

- [ ] `make test-gl-qemu` с `screendump`.
- [ ] `make test-shell-gl-qemu`.
- [ ] `make test-iso-qemu`.
- [ ] Отсутствие прямого `FB_GET/FB_SET/page_flip` из клиентских
  процессов в штатном режиме (кроме `meteoritd`).

---

## Что сознательно не делаем на текущем этапе

- Не собираем полный `Mesa 24.3.4` в freestanding-окружении DeltaOS
  (из-за отсутствия libc/POSIX/pthread/dlopen/LLVM). `mesa/` остаётся
  эталоном API и заделом под будущий Gallium/softpipe.
- Не смешиваем `DGL`/`MGL` (растеризацию в буфер) с логикой оконного
  менеджера и `page_flip`.
- Не пропускаем тяжёлые пиксельные буферы через D-Bus — только через
  `shm` / `DeltaMemObject`.
