# Delta Desktop — минимальная архитектура (DESKTOP-001)

**Статус:** draft / baseline (2026-12-31)
**Пункт плана:** DESKTOP-001 (P2) — «определить минимальную архитектуру Delta Desktop»
**Связанные:** GFX-001 (boot flicker), DESKTOP-002 (compositor/input hardening), 4.3 compositor bring-up

Документ определяет архитектуру минимального рабочего стола DeltaOS. Для
новичка: **рабочий стол (desktop)** — это то, что пользователь видит после
загрузки: фон, панель задач, окна и курсор. Здесь описано, кто чем владеет,
какие интерфейсы (API) проходят между слоями, как устроены окна, порядок
наложения (z-order), фокус и ввод, какие API есть у терминала и файлового
менеджера, в каком формате хранятся настройки, и что уже реализовано, а
что отложено.

**Сокращения, которые встречаются ниже:** **WM** (window manager, оконный
менеджер) — программа, которая решает, какое окно в фокусе, где оно
расположено и какого размера; **compositor** (композитор) — программа,
которая собирает картинку из окон и выводит её на экран; **IPC**
(inter-process communication) — межпроцессное взаимодействие; **DRM/KMS** —
подсистема графического вывода в ядре; **ACL** (access control list) —
список прав доступа; **VFS** — виртуальная файловая система; **DGL** —
графическая библиотека DeltaOS; **TUI** — текстовый интерфейс; **VT** —
виртуальный терминал.

---

## 1. Цели и не-цели

**Минимальный Delta Desktop** — это работающий стол с:

- панелью задач (Start-меню + часы),
- обоями (фоном),
- окном (или несколькими),
- курсором,
- маршрутизацией ввода (клавиатура и мышь) в фокусное окно.

**Не-цели** (сознательно отложены до стабильного compositor/input pipeline —
конвейера композитинга и ввода):

- сложные анимации, эффекты и скругления поверх всего мира;
- виртуальные рабочие столы, мультисессионность, RDP (Remote Desktop
  Protocol, удалённый рабочий стол);
- полноценный Wayland-протокол в полном объёме (протокол DeltaOS уже
  встроен в meteoritd/meteorit, но набор операций ограничен минимумом);
- per-user persistence и системные профили (профиль пользователей) — это
  архитектурный задел, а не реализованная функция. **Per-user persistence**
  означает сохранение пользовательских настроек между сессиями.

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
| Kernel core | scheduling, VFS, memory, IPC mailbox, DRM/KMS driver, input routing, boot protocol | рендерингом, управлением окнами, UI |
| meteoritd (session daemon) | scene graph поверхностей, z-order, damage, double buffering, DRM modeset, implicit grab ввода, ACL на поверхности | решением WM о фокусе, UI-лейаутом |
| meteorit-compositor (Wayland-роль) | поверхностный конвейер: create/commit/damage, presentation, input routing | фокусом и политикой окон |
| meteorit-wm | политикой окон: фокус/стек/move/resize/maximize/minimize/close, launch-запросы | тем, какую поверхность рисовать, и пикселями |
| meteorit-shell | панелью задач, меню Пуск, часами, запуском программ через WM | рендерингом окон, фокусом |
| Desktop apps | собственными окнами и содержимым | политикой окон, панелью |

Ключевой контракт: **WM и compositor независимы**. Композитор владеет
поверхностями, буферами, композитингом, DRM и вводом; WM — только
политикой (фокус, стек, move/resize/maximize/minimize/close) и сообщает
свои решения композитору через `MD_OP_WM_*`.

---

## 3. API framebuffer/compositor

**Транспорт:** per-process mailbox (почтовый ящик на каждый процесс)
DeltaIPC; конверт — `md_ipc_msg_t`, лимит сообщения — 64 байта,
`MD_IPC_MAGIC` 0x4D444950, `MD_IPC_VERSION` 3.

**Поверхность (surface)** — элемент рендеринга:
`{ id, owner, x, y, w, h, flags, visible, minimized, focus, buttons, z }`.
Поверхность создаётся через `MD_OP_CREATE_SURFACE`, её содержимое
коммитится (отправляется на экран) через `MD_OP_COMMIT` вместе с
damage-rect (прямоугольниками изменившейся области), а завершение кадра
отмечается через `MD_OP_FRAME_DONE`.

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

**Поверхности и ACL:** права `MD_RIGHT_READ/WRITE/DISPLAY/COMPUTE` по
владельцу; `meteoritd` проверяет ACL при доступе к поверхности.

**Input routing (маршрутизация ввода):** implicit grab (неявный захват
ввода) при down/move (`BEGIN_MOVE`/`BEGIN_RESIZE`), release по
`CANCEL_GRAB` или по завершению жеста; события клавиатуры идут в WM, и WM
решает фокус, щелчок и обработку клавиатуры; пиксели курсора задаются через
`SET_CURSOR`.

**Буферы и fences:** double/triple buffering (двойная или тройная
буферизация кадра), fence-wait/signal (ожидание и сигнал синхронизации) для
снапшотов и презентации кадров.

**Статичный test pattern:** `vga_draw_test_pattern()` (kernel/graphics) —
прямой тест framebuffer без WM, больше не требует оконного менеджера.

---

## 4. Модель окон, z-order, focus, input routing

**Модель окна:** каждая поверхность — отдельное окно с идентификатором,
владельцем, геометрией и флагами (`DECORATED`/`FULLSCREEN`/`POPUP`/
`OVERRIDE_REDIRECT`/`MAXIMIZED`/`MINIMIZED`). WM-клиент читает состояние
через `WM_ATTACH` (generation, count, focus) и `WM_SURFACE` (индекс →
id,owner,x,y,w,h / flags,visible,minimized,focus,buttons,z).

**z-order (порядок наложения):** поднимание и опускание выполняются через
`WM_RAISE`/`WM_LOWER`; focus-up-stack (поднять сфокусированное окно)
используется при switch-focus (`WM_FOCUS` + `WM_RAISE`).

**Focus (фокус):** WM получает `MD_EVENT_WM_WINDOW` (created/destroyed) и
`MD_EVENT_WM_INPUT` (move/down/up/key/keyup), решает, какое окно в фокусе,
и передаёт решения композитору через `WM_FOCUS`/`WM_RAISE`/`WM_MINIMIZE`/
`WM_MAXIMIZE`/`WM_CLOSE`/`WM_CONFIGURE`. Переключение фокуса —
`wm_cycle_focus()` (вперёд/назад, `MD_MOD_SHIFT`).

**Input routing:**

- клавиатура → WM (`MD_EVENT_WM_INPUT`), WM решает, пробросить событие или
  обработать щелчок;
- мышь → WM для перемещения и изменения размера (`BEGIN_MOVE`/`BEGIN_RESIZE`,
  implicit grab), WM держит grab и отпускает его по `CANCEL_GRAB`;
- приложения получают фокус через compositor (фокусная поверхность
  становится целью ввода);
- push-policy: WM не владеет пикселями приложения — композитор их рисует.

---

## 5. API терминала и файлового менеджера

**Терминал (DeltaTerminal / `MD_PROGRAM_TERMINAL`):**

- TUI в kernel-VT: `vga_*` API ядра (печать строки и точки, VT bindings,
  scrollback, status bar) — это текстовая консоль;
- TUI в userland через `libdelta.h` (`delta_vga_*`) — те же функции поверх
  framebuffer console;
- init-файл конфигурации терминала: `/etc/dtty.conf` (`width=960`,
  `height=624`, `title=DeltaTerminal`, центровка при отсутствии x/y);
- пользовательские настройки (задел): `/user/<name>/config/dtty.conf`,
  перекрывают системные (пока только в файле-заголовке, не реализовано).

**Файловый менеджер (`MD_PROGRAM_FILES`):**

- графический файловый менеджер — `programs/filemanager/main.c`;
- структура — отдельная программа с собственным окном, запускается WM или
  shell через `MD_OP_WM_LAUNCH(MD_PROGRAM_FILES)`;
- API композитинга ФС — те же `MD_*` surfaces/compositor; мост к VFS через
  libdelta (`fs_*`, `file_*`);
- горячие клавиши и стартовое меню — start-menu + `MD_OP_WM_LAUNCH`.

---

## 6. Конфигурационный формат и хранение настроек

| Файл | Формат | Назначение |
|---|---|---|
| `/etc/wm.css` | CSS custom properties | темы WM: цвета (windows/titles/buttons/taskbar/start), геометрии (`--titlebar-h`, `--border-w`, `--taskbar-h`, ...), шрифты, длина меню Пуск |
| `/etc/theme.conf` | key=value | `theme` (интерфейс), `theme_cursor`, `theme_audio`, `language` (`english`) |
| `/etc/dtty.conf` | `key=value` | настройки терминала по умолчанию (`width`/`height`/`title`/`x`/`y`) |
| `/etc/services/*.dsys` | JSON (format 1) | дескрипторы пользовательских сервисов (compositor.dsys и т.д.) — `name`/`version`/`binary`/`elf`/`type`/`max_restarts`/`ring`/`deps` |
| `/etc/start_menu/*` | — | стартовое меню (item files) |

**Хранение:** системные настройки — в `/etc/`; пользовательские — в
`/user/<name>/config/` (задел, не реализован); тема, иконки и курсоры — в
`/system/resources/{cursors,audio,language,fonts}/`.

**Горячая перезагрузка конфигурации пока не реализована** — настройки
читаются при старте; вопрос о перечитывании при изменении остаётся
открытым.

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
столы, мультисессия, per-user settings persistence, compositor hot-reload.

---

## 8. Открытые вопросы / TODO

- `cmdline_ptr` не передаётся ни одним загрузчиком — триггер `gfx_test` из
  GFX-001 сейчас dormant (неактивен; это документ, не ядро).
- Пользовательские конфигурации `/user/<name>/config/` — задел, не
  реализован.
- Горячая перезагрузка wm.css / theme.conf — не реализована.
- Разделение boot console (kernel/VGA text) и графического renderer-а —
  СДЕЛАНО 2026-12-31: `kernel/bootconsole.c` — self-contained ранний
  text VGA 80x25 модуль (0xB8000, hardware cursor, scroll/clear, единый
  cursor state), не зависящий от renderer-а; `vga.c` делегирует text-mode
  путь туда.
- Per-user persistence и SSO (Single Sign-On, единый вход) — вне scope
  минимального desktop.

---

## 9. Definition of done (DESKTOP-001)

- [x] Определены слои и границы (kernel / userland services / WM / shell / apps).
- [x] Определён API framebuffer/compositor (MD_OP_* контракт).
- [x] Определена модель окон, z-order, focus, input routing.
- [x] Определены API терминала и файлового менеджера (+ terminal config).
- [x] Определены форматы конфигурации и хранение настроек.
- [x] Определён минимальный desktop shell (панель, фон, окно, курсор) — измерен и разделён на «готово» и «задел».
- [x] Подтверждено: анимации не делаются до стабильного compositor/input pipeline.
- [x] Границы документально зафиксированы (данный файл + kernel/graphics/vga.h/meteoritd_ipc.h).
