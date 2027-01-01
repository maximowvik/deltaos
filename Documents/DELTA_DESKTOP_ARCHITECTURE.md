# Delta Desktop — минимальная архитектура (DESKTOP-001)

**Статус:** draft / baseline (2026-12-31)
**Пункт плана:** DESKTOP-001 (P2) — «определить минимальную архитектуру Delta Desktop»
**Связанные:** GFX-001 (boot flicker), DESKTOP-002 (compositor/input hardening), 4.3 compositor bring-up

Документ определяет архитектуру минимального рабочего стола DeltaOS: кто
что владеет, какие API между слоями, как устроены окна/z-order/focus/ввод,
какие API у терминала и файлового менеджера, формат конфигурации и хранение
настроек, и что именно реализовано сейчас против что отложено.

---

## 1. Цели и не-цели

**Минимальный Delta Desktop** — это работающий стол с:

- панелью задач (Start-меню + часы),
- обоями/фоном,
- окном (или несколькими),
- курсором,
- маршрутизацией ввода (клавиатура/мышь) в фокусное окно.

**Не-цели** (сознательно отложены до стабильного compositor/input pipeline):

- сложные анимации, эффекты, скругления поверх всего мира;
- виртуальные рабочие столы, мультисессионность, RDP/удалённый доступ;
- полноценный Wayland-протокол в полном объёме (протокол DeltaOS уже
  встроен в meteoritd/meteorit — но набор ops ограничен минимумом);
- per-user persistence/системные фотки (профиль пользователей) — как
  архитектурный задел, а не реализованная функция.

---

## 2. Слои архитектуры

```
┌──────────────────────────────────────────────────────────────┐
│ Desktop apps: env-desktop, terminal, file manager, widgets,  │
│  GL/Vulkan/DGL-приложения, viewer, player, sound              │
├──────────────────────────────────────────────────────────────┤
│ Desktop shell: meteorit-shell (панель + меню Пуск + часы)     │
├──────────────────────────────────────────────────────────────┤
│ Window manager: meteorit-wm (политика: фокус/стек/move/resize)│
├──────────────────────────────────────────────────────────────┤
│ Compositor / session daemon: meteoritd                        │
│   (scene graph поверхностей, z-order, damage, double buffer,  │
│    DRM, маршрутизация ввода с implicit grab и modeset)        │
├──────────────────────────────────────────────────────────────┤
│ Desktop/WM libraries: meteorit (client lib), meteorit-widgets │
│   (meteorit2d/gui/tui), dgl (2D/GL primitives)                │
├──────────────────────────────────────────────────────────────┤
│ Kernel core: scheduler, VFS, memory, IPC (DeltaIPC mailbox), │
│   DRM/KMS driver, boot protocol, input routing, boot graphics │
└──────────────────────────────────────────────────────────────┘
```

**Границы (кто что владеет):**

| Компонент | Владеет | НЕ владеет |
|---|---|---|
| Kernel core | scheduling, VFS, memory, IPC mailbox, DRM/KMS driver, input routing, boot protocol | рендерing, управление окнами, UI |
| meteoritd (session daemon) | scene graph поверхностей, z-order, damage, double buffering, DRM modeset, implicit grab ввода, ACL/прав на поверхности | фокус-решение WM, UI-лейаут |
| meteorit-compositor (Wayland-роль) | поверхностный конвейер: create/commit/damage, presentation, input routing | фокус/политика окон |
| meteorit-wm | политику окон: фокус/стек/move/resize/maximize/minimize/close, launch-запросы | какую поверхность рисовать, пиксели |
| meteorit-shell | панель задач, меню Пуск, часы, пуск программ через WM | рендерing окон, фокус |
| Desktop apps | собственные окна и контент (содержимое) | политика окон, панель |

Ключевой контракт: **WM и compositor независимы**. Композитор владеет
поверхностями/буферами/композитингом/DRM/вводом; WM — только политикой (фокус,
стек, move/resize/maximize/minimize/close) и сообщает решения композитору
через `MD_OP_WM_*`.

---

## 3. API framebuffer/compositor

**Транспорт:** per-process mailbox DeltaIPC (конверт `md_ipc_msg_t`,
лимит сообщения — 64 байта, `MD_IPC_MAGIC` 0x4D444950, `MD_IPC_VERSION` 3).

**Поверхность** — элемент рендеринга: `{ id, owner, x, y, w, h, flags,
visible, minimized, focus, buttons, z }`. Создаётся через
`MD_OP_CREATE_SURFACE`, контент коммитится через `MD_OP_COMMIT` с
damage-rects, завершение кадра — `MD_OP_FRAME_DONE`.

**Композитор-конвейер:** `MD_OP_CREATE_SURFACE / DESTROY_SURFACE /
ATTACH_MEM / COMMIT / FRAME_DONE / FENCE_WAIT / FENCE_SIGNAL / SET_CURSOR /
GET_STATS / SET_TITLE / SET_ICON / SET_BUTTONS / SET_RESOLUTION /
ACQUIRE_DISPLAY / REQUEST_FRAME / ABI_INFO`.

**WM-политики:** `MD_OP_WM_ATTACH / COUNT / SURFACE / FOCUS / MOVE / RAISE /
LOWER / DECOR / MINIMIZE / MAXIMIZE / CLOSE / CONFIGURE / BEGIN_MOVE /
BEGIN_RESIZE / CANCEL_GRAB / METRICS / LAUNCH`.

**События композитор → WM:** `MD_EVENT_WM_INPUT` (move/down/up/key/keyup),
`MD_EVENT_WM_WINDOW` (created/destroyed), `MD_EVENT_WM_OUTPUT`
(разрешение/taskbar metrics), `MD_EVENT_WM_LAUNCH` (запуск программы).

**Поверхности — ACL:** права `MD_RIGHT_READ/WRITE/DISPLAY/COMPUTE` по
владельцу; `meteoritd` ACL-checks при доступе к поверхности.

**Input routing:** implicit grab при down/move (`BEGIN_MOVE`/`BEGIN_RESIZE`),
release по `CANCEL_GRAB` или по завершению gesture; key events → WM, WM
решает фокус/щелчок/клавиатуру клавиатуры; курсорные пиксели — `SET_CURSOR`.

**Буферы/fences:** double/triple buffering, fence-wait/signal для снапшотов
и презентации кадров.

**Статичный test pattern:** `vga_draw_test_pattern()` (kernel/graphics) —
прямой тест framebuffer без WM, больше не требует оконного менеджера.

---

## 4. Модель окон, z-order, focus, input routing

**Модель окна:** каждая поверхность — отдельное окно с идентификатором,
владельцем, геометрией, флагами (`DECORATED`/`FULLSCREEN`/`POPUP`/
`OVERRIDE_REDIRECT`/`MAXIMIZED`/`MINIMIZED`). WM-клиент читает состояние
через `WM_ATTACH` (generation, count, focus) и `WM_SURFACE` (индекс →
id,owner,x,y,w,h / flags,visible,minimized,focus,buttons,z).

**z-order:** поднимание/опускание — `WM_RAISE`/`WM_LOWER`; focus-up-stack
используется при switch-focus (`WM_FOCUS` + `WM_RAISE`).

**Focus:** WM получает `MD_EVENT_WM_WINDOW` (created/destroyed) и
`MD_EVENT_WM_INPUT` (move/down/up/key/keyup), решает фокус, передаёт
решения композитору через `WM_FOCUS`/`WM_RAISE`/`WM_MINIMIZE`/`WM_MAXIMIZE`/
`WM_CLOSE`/`WM_CONFIGURE`. Переключение фокуса — `wm_cycle_focus()`
(forward/backward, MD_MOD_SHIFT).

**Input routing:**
- клавиатура → WM (`MD_EVENT_WM_INPUT`), WM решает проброс/щелчок;
- мышь → WM для перемещения/изменения размера (BEGIN_MOVE/BEGIN_RESIZE,
  implicit grab), WM держит grab и отпускает по CANCEL_GRAB;
- приложения получают фокус через compositor (фокус-поверхность = target);
- push-policy: WM не владеет пикселями приложения — композитор их рисует.

---

## 5. API терминала и файлового менеджера

**Терминал (DeltaTerminal / `MD_PROGRAM_TERMINAL`):**
- TUI в kernel-VT: `vga_*` API ядра (печать строки/точки, VT bindings,
  scrollback, status bar) — это текстовая консоль;
- TUI в userland через `libdelta.h` (`delta_vga_*`) — те же функции поверх
  framebuffer console.
- Init-файл конфигурации терминала: `/etc/dtty.conf` (`width=960`,
  `height=624`, `title=DeltaTerminal`, центровка при отсутствии x/y).
- Пользовательские настройки (задел): `/user/<name>/config/dtty.conf`,
  перекрывают системные (пока только в файле-заголовке, не реализовано).

**Файловый менеджер (`MD_PROGRAM_FILES`):**
- графический файловый менеджер — `programs/filemanager/main.c`;
- структура — отдельная программа с собственным окном, запускается WM/shell
  через `MD_OP_WM_LAUNCH(MD_PROGRAM_FILES)`;
- API фс-композитинга — те же MD_* surfaces/compositor; мост к VFS через
  libdelta (`fs_*`, `file_*`);
- горячие клавиши/стартовое меню — start-menu + `MD_OP_WM_LAUNCH`.

---

## 6. Конфигурационный формат и хранение настроек

| Файл | Формат | Назначение |
|---|---|---|
| `/etc/wm.css` | CSS custom properties | темы WM: цвета (windows/titles/buttons/taskbar/start), геометрии (`--titlebar-h`, `--border-w`, `--taskbar-h`, ...), шрифты, длина меню Пуск |
| `/etc/theme.conf` | key=value | `theme` (интерфейс), `theme_cursor`, `theme_audio`, `language` (`english`) |
| `/etc/dtty.conf` | `key=value` | настройки терминала по умолчанию (`width`/`height`/`title`/`x`/`y`) |
| `/etc/services/*.dsys` | JSON (format 1) | дескрипторы пользовательских сервисов (compositor.dsys и т.д.) — `name`/`version`/`binary`/`elf`/`type`/`max_restarts`/`ring`/`deps` |
| `/etc/start_menu/*` | — | стартовое меню (item files) |

**Хранение:** системные настройки — `/etc/`; пользовательские — `/user/<name>/config/` (задел, не реализован); тема/иконки/курсоры — `/system/resources/{cursors,audio,language,fonts}/`.

**Горячая перезагрузка конфигурации пока не реализована** — настройки
читаются при старте; перечитваться при изменении — открытый вопрос.

---

## 7. Минимальный desktop shell: что есть сейчас

| Компонент | Статус | Комментарий |
|---|---|---|
| Панель задач | есть | `programs/meteorit-shell/main.c` — панель + меню Пуск (стиль 95/98, Win98-like), Start-button, часы из RTC |
| Фон/обои | есть | `programs/env-desktop/main.c` — обои (render в DGL), DEMO-десктоп с обоями + значками + панелью |
| Окно | есть | WM-политика + compositor + приложения-окна (terminal, filemanager, viewer, player, widgets) |
| Курсор | есть | kernel: `vga_mouse_center()` / `fb_mouse_*` overlay; compositor: `MD_OP_SET_CURSOR` |
| Ввод | есть | implicit grab ввода (WM), key routing → WM, focus per window |
| Один shell-процесс | есть | `meteorit-shell` как единый shell-процесс (панель + меню Пуск) |

**Не реализовано** (признано не-целью на этом этапе): анимации, рабочие
столы, мультисессия, per-user settings persistence, compositor-compositor
hot-reload.

---

## 8. Открытые вопросы / TODO

- cmdline_ptr не передаётся ни одним загрузчиком — триггер `gfx_test` из
  GFX-001 сейчас dormant (документ, не ядро).
- Пользовательские конфигурации `/user/<name>/config/` — задел, не
  реализован.
- Горячая перезагрузка wm.css / theme.conf — не реализована.
- Разделение boot console (kernel/VGA text) и графического renderer'а —
  СДЕЛАНО 2026-12-31: `kernel/bootconsole.c` — self-contained ранний text VGA
  80x25 модуль (0xB8000, hardware cursor, scroll/clear, единый cursor state),
  не зависящий от renderer'а; `vga.c` делегирует text-mode путь туда.
- Per-user persistence, SSO — вне scope минимального desktop.

---

## 9. Definition of done (DESKTOP-001)

- [x] Определены слои и границы (kernel / userland services / WM / shell / apps).
- [x] Определен API framebuffer/compositor (MD_OP_* контракт).
- [x] Определена модель окон, z-order, focus, input routing.
- [x] Определены API терминала и файлового менеджера (+ terminal config).
- [x] Определены форматы конфигурации и хранение настроек.
- [x] Определён минимальный desktop shell (панель, фон, окно, курсор) — измерен и разделен на «готово» vs «задел».
- [x] Подтверждено: анимации не делаются до стабильного compositor/input pipeline.
- [x] Границы документально зафиксированы (данный файл + kernel/graphics/vga.h/meteoritd_ipc.h).
