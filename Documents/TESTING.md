# Матрица тестирования DeltaOS (TEST-001)

Этот документ — путеводитель по тестам DeltaOS: он объясняет, какие
проверки существуют, что именно каждая из них проверяет, как их запускать и
как сохранить доказательство прохождения. Новичку удобно начинать с раздела
«Быстрый старт», а потом искать нужную строку в таблице «Матрица».

Документ фиксирует **инвентаризацию всех тестовых целей Makefile** и способ
проверяемого запуска. Наличие цели `test-*` в `Makefile` само по себе **не**
доказывает, что тест проходит: результат подтверждается только запуском с
сохранённым логом и exit code (кодом возврата) — см. раздел «Раннер».
`TEST-001` — это идентификатор задачи из `Documents/fix_problem/DeltaOS_Fixes_and_TODO.md`;
он нужен, чтобы связать документ с планом работ.

Источник правды — `tests/test_matrix.py`; таблица ниже генерируется командой
`python3 tests/run_tests.py --markdown` и проверяется на актуальность через
`make test-matrix-check`.

Как читать таблицу: **цель** — имя, которое можно передать команде `make`;
**тип** — где и как тест выполняется; **группа** — подсистема ОС; **что
проверяет** — краткое описание проверки; **требования** — программы,
которые должны быть установлены; **в агрегате** — в какую общую команду
(`test-host` или `test-qemu`) входит тест. Расшифровки типов:

- `unit` — небольшой тест C-модуля на обычном компьютере (host), собранный
  компилятором `gcc`; QEMU для него не нужен.
- `host` — скриптовый или интеграционный тест на хосте (`sh`/`python3`).
- `qemu` — интеграционный тест, запускающий саму DeltaOS в эмуляторе QEMU
  (QEMU — бесплатный эмулятор машин, позволяющий запускать ОС без реального
  железа); некоторым целям нужны собранный образ (`make all`/`make iso`) и
  прошивка OVMF для загрузки UEFI.
- `hardware` — ручная проверка на физическом компьютере (автоматических
  таких целей в Makefile пока нет).

Технические сокращения в таблице: **BIOS/UEFI** — старая и современная
прошивка загрузки; **exFAT/FAT32/DeltaFS/ISO9660** — файловые системы;
**CoW** — копирование страницы памяти при записи (copy-on-write);
**IPC** — межпроцессное взаимодействие; **SMP** — многопроцессорная работа;
**HAL** — слой абстракции от оборудования; **DRM/KMS** — подсистема вывода
изображения; **BSOD** — экран критической ошибки; **ELF** — формат
исполняемых файлов; **ABI** — двоичный интерфейс. Сопоставление пунктов
TODO с тестами и ручной чек-лист для реального железа вынесены в
`Documents/REGRESSION_MATRIX.md` (TEST-003); оба документа должны
согласовываться друг с другом.

## Быстрый старт

```sh
make test-matrix          # таблица матрицы (цель, тип, группа, требования, агрегат)
make test-matrix-check    # сверка матрицы с Makefile и этим документом
make test-report          # все host-тесты (unit + host) через раннер с логами
make static-check         # проверка синтаксиса Python/shell-скриптов
make test-report TEST_ARGS="--type qemu --timeout 1800"   # QEMU-тесты
python3 tests/run_tests.py test-sched test-heap           # выборочные цели
python3 tests/run_tests.py --group boot                   # фильтр по подсистеме
make test-host            # прежний агрегатор host-целей (make напрямую)
make test-qemu            # прежний агрегатор QEMU-целей (make напрямую)
make test                 # оба агрегатора
```

## Типы тестов

| Тип | Что означает | Требования |
|:----|:-------------|:-----------|
| `unit` | Host-тест C-модуля ядра/библиотеки через `gcc`, без QEMU | `gcc` |
| `host` | Host-скриптовый/интеграционный тест (`sh`/`python3`), без QEMU | `sh`/`python3`, при сборке `gcc` |
| `qemu` | QEMU-интеграционный тест загрузки/работы ОС | `python3`, `qemu-system-x86_64`, для части целей — собранный образ (`make all`/`make iso`) и OVMF |
| `hardware` | Проверка на реальном оборудовании (в Makefile пока нет автоматизированных целей) | реальное железо |

## Матрица

<!-- TEST-MATRIX:BEGIN -->
| Цель | Тип | Группа | Что проверяет | Требования | В агрегате |
|:-----|:----|:-------|:--------------|:-----------|:-----------|
| `test-boot` | qemu | boot | Загрузка BIOS-HDD (exFAT) в QEMU | python3, qemu-system-x86_64 | `test-qemu` |
| `test-mkfs` | qemu | boot | Создание exFAT-образа (mkfs) и загрузка в QEMU | python3, qemu-system-x86_64 | `test-qemu` |
| `test-iso` | qemu | boot | Сборка и загрузка ISO: Joliet, /programs, boot-самотест shell | python3, qemu-system-x86_64 | `test-qemu` |
| `test-iso-qemu` | qemu | boot | Псевдоним test-iso (совместимость имени) | python3, qemu-system-x86_64 | — |
| `test-uefi` | qemu | boot | Загрузка UEFI/OVMF: GPT-диск и SATA CD ISO | python3, qemu-system-x86_64 | `test-qemu` |
| `test-legacy` | qemu | boot | Legacy BIOS: exFAT HDD и ISO, E820/RSDP | python3, qemu-system-x86_64 | `test-qemu` |
| `test-status` | qemu | boot | Панель и дата в QEMU (два сценария) | python3, qemu-system-x86_64 | `test-qemu` |
| `test-physmem` | unit | memory | Физический аллокатор (bitmap) | gcc | `test-host` |
| `test-physmem-qemu` | qemu | memory | Инициализация физической памяти в QEMU (маркеры GMAPKCY) | python3, qemu-system-x86_64 | `test-qemu` |
| `test-vmem` | unit | memory | Виртуальная память и CoW (пункт 1.2.2) | gcc | `test-host` |
| `test-vmem-qemu` | qemu | memory | Включение paging в QEMU (маркеры GMAPKCYV) | python3, qemu-system-x86_64 | `test-qemu` |
| `test-page-protection-qemu` | qemu | memory | Ring3 #PF при записи в RO-страницу и исполнении NX-стека | python3, qemu-system-x86_64 | `test-qemu` |
| `test-heap` | unit | memory | Slab-куча: kmalloc/kfree, пулы, статистика (пункт 1.2.3) | gcc | `test-host` |
| `test-heap-qemu` | qemu | memory | Инициализация кучи в QEMU (маркеры GMAPKCYVH) | python3, qemu-system-x86_64 | `test-qemu` |
| `test-printk` | unit | core | Ранний printk/klog (пункт 1.1.4) | gcc | `test-host` |
| `test-printk-qemu` | qemu | core | Проверка printk-баннера в debugcon под QEMU | python3, qemu-system-x86_64 | `test-qemu` |
| `test-panic` | unit | core | Обработчик panic | gcc | `test-host` |
| `test-bsod` | unit | core | Диагностика BSOD: регистры, stack trace, fallback COM1/debugcon (INT-002) | gcc | `test-host` |
| `test-exceptions` | unit | core | Обработчики исключений #PF/#DE/#GP, стек (пункт 1.3.2) | gcc | `test-host` |
| `test-gdt-tss` | host | core | GDT/TSS | sh, gcc | `test-host` |
| `test-elf` | unit | core | Валидация и загрузка ELF-образов | gcc | `test-host` |
| `test-syscall` | unit | core | User pointers syscall: границы страниц, RO/COW, некорректные адреса и файловые read/write | gcc | `test-host` |
| `test-syscall-qemu` | qemu | core | ABI syscall в QEMU | python3, qemu-system-x86_64 | `test-qemu` |
| `test-ringpolicy` | unit | core | Политика ring3/ring0 | gcc | `test-host` |
| `test-keyinput` | unit | core | Перевод клавиш в байты stdin (SYS_READ fd=0) | gcc | `test-host` |
| `test-rtc` | unit | core | RTC и конвертация времени для FAT | gcc | `test-host` |
| `test-rtc-format` | unit | core | Форматирование даты/времени RTC | gcc | `test-host` |
| `test-rtc-format-gnu` | host | core | Сверка rtc_format с GNU date (python + C helper) | python3, gcc | `test-host` |
| `test-sched` | unit | sched | PCB, кадры, MLFQ, per-CPU планировщик, affinity, IPI (1.4.1–1.4.3, SMP-004) | gcc | `test-host` |
| `test-smp` | unit | sched | Топология SMP: ACPI MADT, CPUID fallback | gcc | `test-host` |
| `test-smp-qemu` | qemu | sched | SMP в QEMU: 1/2/2-x2APIC/4 CPU, LAPIC timer, IPI, live-миграция (SMP-001..005) | python3, qemu-system-x86_64 | `test-qemu` |
| `test-percpu` | unit | sched | Per-CPU данные | gcc | `test-host` |
| `test-process` | unit | proc | Процессы: fork/exec/wait/exit, группы процессов | gcc | `test-host` |
| `test-threads` | unit | proc | Потоки, TLS, mutex и semaphore | gcc | `test-host` |
| `test-ipc` | unit | ipc | IPC ядра: pipes, signals, shared memory, message queues | gcc | `test-host` |
| `test-deltaipc` | unit | ipc | DeltaIPC: протокол, сериализация, D-Bus адаптер | gcc | `test-host` |
| `test-meteorit-ipc` | unit | ipc | Meteorit IPC: конверт, сообщения, ACL, generation, очередь/SurfaceLost | gcc | `test-host` |
| `test-meteorit-ipc-fuzz` | unit | ipc | GFX-012: fuzz разбора сообщений compositor, v4 version/length, rate-limit | gcc | `test-host` |
| `test-fs` | host | fs | Пути файловой системы (shell-скрипт) | sh, gcc, mkfs.fat, truncate | `test-host` |
| `test-fs-qemu` | qemu | fs | FS-команды (mkdir/touch/ls/cat) в QEMU | python3, qemu-system-x86_64 | `test-qemu` |
| `test-vfs` | host | fs | VFS: типы объектов, object_info_t, монтирования | sh, gcc, mkfs.fat, truncate | `test-host` |
| `test-deltafs` | host | fs | DeltaFS | sh, gcc | `test-host` |
| `test-devfs` | host | fs | devfs и мост к устройствам | sh, gcc | `test-host` |
| `test-iso9660` | unit | fs | ISO9660/Joliet драйвер CD/DVD (read-only) | gcc | `test-host` |
| `test-cdrom` | qemu | fs | Чтение ISO9660 с CD в QEMU (ls, read-only) | python3, qemu-system-x86_64 | `test-qemu` |
| `test-hal` | host | drivers | HAL: реестр устройств, open/close/ioctl, devfs-мост | sh, gcc | `test-host` |
| `test-lcompat` | host | drivers | Linux Driver Compatibility Layer | sh, gcc | `test-host` |
| `test-lcompat-types` | host | drivers | Типы драйверов: input, DRM/KMS, ALSA PCM, network netdev | sh, gcc | `test-host` |
| `test-driver-dirs` | host | drivers | Структура /drivers/: канонические каталоги, README, legacy | python3 | `test-host` |
| `test-driver-pkg` | host | drivers | Разбор driver_manifest.json внешних драйверов | sh, gcc | `test-host` |
| `test-driver-entry` | host | drivers | Шаблон driver_entry.c и макрос DELTA_DRIVER_REGISTER | sh, gcc | `test-host` |
| `test-driver-packages` | host | drivers | Сборка тестовых пакетов драйверов *.drv (tests/drivers/*) | gcc | `test-host` |
| `test-vbox-drivers` | qemu | drivers | Внешние драйверы VirtualBox vboxguest (VMMDev) и vboxvideo | python3, qemu-system-x86_64 | — |
| `test-chipset-qemu` | qemu | drivers | Драйверы чипсета i440FX/PIIX3/SMBus в QEMU | python3, qemu-system-x86_64 | `test-qemu` |
| `test-shell-qemu` | qemu | ui | Стрелки, Backspace и история команд shell (10 записей) | python3, qemu-system-x86_64 | `test-qemu` |
| `test-shell-commands-qemu` | qemu | ui | lsblk/lsusb/cp/mv/rename/dmesg и help shell | python3, qemu-system-x86_64 | `test-qemu` |
| `test-dtty-qemu` | qemu | ui | Цепочка deltaInit -> meteoritd/WM -> DeltaTerminal -> shell | python3, qemu-system-x86_64 | `test-qemu` |
| `test-scrollback-qemu` | qemu | ui | Прокрутка истории консоли (PgUp/PgDn) в QEMU | python3, qemu-system-x86_64 | `test-qemu` |
| `test-shell-gl-qemu` | qemu | ui | TUI/GL-рендер окна shell: панель задач WM, текст, курсор, прокрутка | python3, qemu-system-x86_64 | `test-qemu` |
| `test-nano` | qemu | ui | Редактор nano: запуск, UI, ^X, запись файла | python3, qemu-system-x86_64 | `test-qemu` |
| `test-mc-qemu` | qemu | ui | mc: две панели, мышь, просмотр, выход | python3, qemu-system-x86_64 | `test-qemu` |
| `test-btop-qemu` | qemu | ui | btop: UI, графики, мышь, меню, фильтр, выход | python3, qemu-system-x86_64 | `test-qemu` |
| `test-dinput` | unit | core | Ввод: dinput — разбор клавиш/событий ввода | gcc | `test-host` |
| `test-dsys` | unit | core | Разбор .dsys-файлов конфигурации композитора | gcc | `test-host` |
| `test-mouse-cursor` | host | ui | Генератор SVG-курсора и заголовка mouse_cursor.h | python3 | `test-host` |
| `test-deltagfx` | unit | gpu | libdeltagfx: поверхности, fill/blit/blend, clipping, damage, present (17.3) | gcc | `test-host` |
| `test-deltagfx-golden` | unit | gpu | GFX-010: software renderer, retained damage обоих back-буферов, golden-image тесты | gcc | `test-host` |
| `test-drm-contract` | unit | gpu | Единый контракт DRM/KMS: ABI, capabilities, create/map/destroy, set mode, commit, события, владелец экрана (GFX-008) | gcc | `test-host` |
| `test-wayland` | unit | gpu | Wayland-протокол: wire, wl_display/registry, surface/buffer, wl_shm/wl_drm, xdg_shell, decorations, gtk_shell | gcc | `test-host` |
| `test-gpu-contract` | unit | gpu | Контракт GPU-драйверов, 2D/cursor plane, vblank, DRM caps | gcc | `test-host` |
| `test-svga3` | unit | gpu | Заголовок SVGA3 (vboxvideo) | gcc | `test-host` |
| `test-drm-render` | unit | gpu | DRM-рендер и delta_fmt | gcc | `test-host` |
| `test-blitter` | unit | gpu | CPU-примитивы blitter: fill/copy/swap/swap_rb_or/blend/scale | gcc | `test-host` |
| `test-meteorit2d` | unit | gpu | libmeteorit2d: m2d_region_* и blitter-примитивы | gcc | `test-host` |
| `test-meteorit-gui` | unit | gpu | libmeteorit-gui: UTF-8, упаковка, геометрия виджетов | gcc | `test-host` |
| `test-meterorit-widgets` | unit | gpu | Библиотека meterorit-widgets: логика 26 виджетов | gcc | `test-host` |
| `test-meteorit-gl` | unit | gpu | libmeteorit-gl: выбор бэкенда DGL/virgl по умолчанию | gcc | `test-host` |
| `test-meteorit-vulkan` | unit | gpu | libmeteorit-vulkan: software-бэкенд, venus fallback, fill/copy | gcc | `test-host` |
| `test-dgl-host` | unit | gpu | DGL: математика/MVP, растеризатор, 2D и текстуры | gcc | `test-host` |
| `test-llvmpipe` | unit | gpu | llvmpipe: примитивы растеризации | gcc | `test-host` |
| `test-client-damage` | unit | gpu | Клиентская обработка damage-регионов | gcc | `test-host` |
| `meteoritd-test` | unit | gpu | meteoritd: scene graph, z-order, damage, buffers, grab, modeset | gcc | `test-host` |
| `test-meteorit-memory` | unit | gpu | DeltaMemObject: pitch, домены, fence/sync, cmd_queue | gcc | `test-host` |
| `test-meteorit-registry` | unit | gpu | Реестр DeltaMemObject: права, генерации, map/exit/BO | gcc | `test-host` |
| `test-delta-fmt` | unit | gpu | Канонические форматы, альфа-правила, конверсии, NV12-задел | gcc | `test-host` |
| `test-meteorit-compute` | unit | gpu | Vulkan/OpenCL заделы на DeltaMemObject и org.deltaos.Compute | gcc | `test-host` |
| `test-meteorit-sdk` | unit | gpu | Протокол клиента meteord: ответы, ошибки, события | gcc | `test-host` |
| `test-abi` | unit | gpu | ABI-версии, handle/generation, права, wire v2/legacy shim, backend-контексты, enum ошибок | gcc | `test-host` |
| `test-meteoritd-qemu` | qemu | gpu | meteoritd в QEMU: DRM scene, modeset, zero-copy, perf-гейт, COMMIT p95, glcube FPS, input->present, burst ввода | python3, qemu-system-x86_64 | `test-qemu` |
| `test-meteorit-baseline` | qemu | gpu | Meteorit baseline-сценарий в QEMU | python3, qemu-system-x86_64 | — |
| `test-gfx006-3d` | qemu | gpu | GFX-006: 3D-окно windows_gl_cube в QEMU (анимация, закрытие, восстановление десктопа) | python3, qemu-system-x86_64 | — |
| `test-amd-drivers` | host | drivers | AMD GPU и chipset-драйверы: манифесты, политики, ID/режимы, интеграция | python3, gcc | `test-host` |
<!-- TEST-MATRIX:END -->

## Раннер `tests/run_tests.py`

Раннер запускает `make <target>` из корня репозитория и для каждой цели
сохраняет:

- полный stdout+stderr в `distr/test-logs/<run-id>/<target>.log` (заголовок:
  цель, тип, команда, время старта; хвост: время окончания, длительность,
  exit code, статус);
- `distr/test-logs/<run-id>/summary.json` — машиночитаемая сводка (цель, тип,
  группа, статус, причина, команда, returncode, длительность, путь к логу,
  commit);
- `distr/test-logs/<run-id>/summary.md` — таблица для человека.

Коды возврата раннера: `0` — нет FAIL (при `--strict` также нет SKIP),
`1` — есть FAIL (или SKIP при `--strict`), `2` — ошибка аргументов.
Пропуск (`SKIP`) выставляется, если в `PATH` нет требуемого инструмента
(`gcc`, `sh`, `python3`, `qemu-system-x86_64`); это отличие от FAIL.

Полезные опции:

```sh
python3 tests/run_tests.py --list                     # матрица
python3 tests/run_tests.py --check                    # проверка матрицы и документа
python3 tests/run_tests.py --markdown                 # таблица для документа
python3 tests/run_tests.py --dry-run                  # показать команды
python3 tests/run_tests.py --type qemu --group boot   # фильтры
python3 tests/run_tests.py test-sched --log-dir /tmp/logs
```

По умолчанию (без позиционных целей) запускаются все цели типов `unit` и
`host`. Таймаут одной цели по умолчанию 900 с (`--timeout 0` — без таймаута).
Каталог `distr/` уже в `.gitignore`, логи в репозиторий не попадают.

Обязательная регрессионная матрица TEST-003 (соответствие пунктов TODO
тестам, командам и ручной чек-лист ISO на реальном оборудовании) вынесена
в `Documents/REGRESSION_MATRIX.md`.

## CI

`.github/workflows/ci.yml` (TEST-002) содержит job:

- **matrix-and-static**: `python3 tests/run_tests.py --check` и
  `make static-check` (`python3 -m compileall -q tests tools` и
  `sh -n tests/run_*.sh`).
- **host-tests**: чистый `ubuntu-latest`, установка `build-essential` и
  `python3`, затем `python3 tests/run_tests.py --type unit --type host
  --strict --timeout 600`. Логи `distr/test-logs/` выгружаются артефактом
  `test-logs-host` всегда (`if: always()`).
- **sanitizer-tests**: отдельный job с `HOST_CFLAGS`/`CFLAGS`
  `-fsanitize=address,undefined -fno-omit-frame-pointer -g`,
  `ASAN_OPTIONS=detect_leaks=0:abort_on_error=1`,
  `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`; запускает host
  unit-тесты `python3 tests/run_tests.py --type unit --strict
  --timeout 600`. Логи — артефакт `test-logs-sanitizer`.
- **kernel-build**: чистый runner, установка `build-essential`, `nasm`,
  `python3`, `make -j$(nproc) all`; проверяются непустые
  `distr/kernel/kernel.elf` и `distr/simple_disk.img`, оба выгружаются
  артефактами `deltaos-kernel` и `deltaos-disk`.
- **iso-build**: чистый runner, `make -j$(nproc) iso`, проверка
  `distr/deltaos.iso` и выгрузка артефакта `deltaos-iso`.
- **qemu-smoke**: зависит от `kernel-build` и `iso-build`, устанавливает
  `qemu-system-x86`, скачивает артефакты и запускает
  `tests/ci_boot_smoke.py` для HDD и ISO. Проверяется ожидаемый boot-маркер
  ядра `BOOT SELF-TEST: PASS` в serial/debugcon; serial, debugcon и
  qemu-логи всегда пишутся в `distr/test-logs/ci-boot-smoke/` и
  выгружаются артефактом `boot-smoke-logs` (`if: always()`). При ошибке
  `ci_boot_smoke.py` печатает хвосты логов и возвращает exit code 1.
  `tests/test_boot_fat32_qemu.py` также сохраняет serial/debug/qemu-логи
  при падении в каталог из `DELTA_TEST_ARTIFACT_DIR` (раннер выставляет его
  как `distr/test-logs/<run-id>/artifacts/<target>/`).

Форматтеры и линтеры (`clang-format`, `cppcheck`, `shellcheck` и т.п.) в
проекте не настроены; статический контроль ограничен флагами
`-Wall -Wextra -Werror` в Makefile и целью `static-check` для
Python/shell-скриптов.

Локально проверено (2026-12-30): `make static-check`, проверка матрицы
(`run_tests.py --check`), полный host-набор через раннер, sanitizer-набор
unit-тестов (44/44 PASS), чистая сборка `make all` и `make iso` в отдельном
дереве без артефактов, boot smoke HDD+ISO (`BOOT SELF-TEST: PASS`) и режим
ошибки boot smoke (логи сохраняются, exit code 1). Фактический запуск
GitHub Actions не выполнялся (в локальной среде нет runner'а); YAML
проверен вручную, автоматический линтер workflow (`actionlint`/PyYAML)
недоступен.

Полная QEMU-матрица (`make test-qemu` / `python3 tests/run_tests.py --type
qemu`) в CI не запускается из-за времени (часть тестов пересобирает образ
и занимает минуты) и требований к устройствам (VirtualBox, OVMF и пр.);
она запускается вручную или отдельным nightly-job.

## Покрытие и известные ограничения (по состоянию на инвентаризацию)

- До TEST-001 в репозитории **не было ни одной CI-конфигурации** (`.github`,
  `.gitlab-ci.yml`, `.circleci`, `Jenkinsfile`, `azure-pipelines.yml`,
  `.travis.yml`, `bitbucket-pipelines.yml` отсутствовали) — ни одна цель
  реально в CI не запускалась.
- `test-smp-qemu` (QEMU-тест) ошибочно входил в агрегатор `test-host`;
  перенесён в `test-qemu`. В `.PHONY` добавлены ранее отсутствовавшие
  тестовые цели (`test-btop-qemu`, `test-blitter`, `test-meteorit2d`,
  `test-meteorit-gui`, `test-meterorit-widgets`, `test-meteorit-gl`,
  `test-meteorit-vulkan`, `test-dgl-host`, `test-client-damage`,
  `test-meteorit-registry`, `test-delta-fmt`, `test-meteorit-baseline`).
- `test-iso-qemu` — псевдоним `test-iso`, в агрегаторах не указан намеренно.
- `test-vbox-drivers` и `test-meteorit-baseline` существуют как QEMU-цели,
  но не входят ни в `test-host`, ни в `test-qemu` (запускаются вручную).
- Hardware-тестов в Makefile нет (тип `hardware` в матрице отсутствует).
- Скрипты в `tests/`, для которых нет целей Makefile и которые не входят в
  матрицу:
  - `tests/test_interrupts_host.py`
  - `tests/test_interrupts_qemu.py`
  - `tests/test_shell_audio_qemu.py`
  - `tests/test_drives_qemu.py`
  - `tests/test_gpt_qemu.py`
  При этом `Documents/os/1.3.1-interrupts.md` ссылается на цели
  `make test-interrupts-host` / `make test-interrupts-qemu`, которых в
  Makefile нет — это документированный пробел, требующий отдельной задачи.
- `test-driver-packages` — шаг сборки тестовых пакетов `*.drv` (host), а не
  проверка поведения; раннер всё равно фиксирует его exit code и лог.
- Наличие зелёной цели в `make` без лога/exit code раннера не считается
  подтверждением прохождения; для регрессий используйте `make test-report`
  и сохраняйте `distr/test-logs/<run-id>/`.
