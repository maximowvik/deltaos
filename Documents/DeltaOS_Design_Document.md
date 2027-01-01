# 📃 DeltaOS Design Document

**Версия:** 2.0
**Дата:** 12 декабря 2026
**Автор:** Виктор Максимов
**Статус:** Draft

> **Важно для читателя.** Это документ о проектном замысле (vision), а не
> описание текущего состояния DeltaOS. Здесь перечислено задуманное: swap,
> OOM killer, шифрование файловой системы, пакетный менеджер, обновления,
> сеть и другие подсистемы. Многие из этих возможностей в системе ещё не
> реализованы. Фактическое состояние описано в корневом `README.md` и в
> каталоге `Documents/os/`.

---

## 1 Введение

### 1.1 Цель проекта

Создать легковесную, безопасную и эстетичную операционную систему с интегрированной графической оболочкой на базе технологий GNOME, но без использования Xorg и полноценного Wayland-стека Mutter. ОС должна обеспечивать совместимость с Linux-драйверами в user-space и поставляться с минимальным набором приложений.

### 1.2 Целевая аудитория

- Разработчики и системные администраторы
- Пользователи, ценящие минимализм и скорость
- Энтузиасты, предпочитающие Fluent-дизайн со скруглёнными углами

### 1.3 Ключевые принципы

- **Минимализм** — только необходимый функционал
- **Безопасность** — изоляция компонентов по умолчанию
- **Скорость** — прямой доступ к железу, минимум абстракций
- **Эстетика** — Fluent-стиль, скруглённые углы, плавные анимации
- **Типизация** — строгое разделение объектов (файл, директория, устройство)

---

## 2 Архитектура системы

### 2.1 Общая схема

``` Plain Text
┌─────────────────────────────────────────────────────────┐
│                  Userland Applications                  │
│  (Helium, Nautilus, GNOME Text Editor, Calculator)      │
├─────────────────────────────────────────────────────────┤
│              Custom GNOME Shell (WM + Panel)            │
├─────────────────────────────────────────────────────────┤
│          Minimal Wayland Protocol Layer (wlroots-like)  │
├─────────────────────────────────────────────────────────┤
│              Custom Compositor (DRM/KMS)                │
├─────────────────────────────────────────────────────────┤
│                      Core Kernel                        │
│  ┌──────────┬──────────┬──────────┬──────────────────┐  │
│  │ Scheduler│   VFS    │  Memory  │ Security (MAC)   │  │
│  └──────────┴──────────┴──────────┴──────────────────┘  │
├─────────────────────────────────────────────────────────┤
│              HAL (Hardware Abstraction Layer)           │
├─────────────────────────────────────────────────────────┤
│        User-Space Linux Driver Compatibility Layer      │
├─────────────────────────────────────────────────────────┤
│                    Hardware (DRM/KMS)                   │
└─────────────────────────────────────────────────────────┘
```

### 2.2 Тип ядра

**Гибридное ядро** с элементами микроядерного подхода:

- Критичные подсистемы (планировщик, память, IPC) — в kernel-space
- Драйверы устройств, файловые системы, сетевой стек — в user-space через HAL

---

## 3 Ядро (Kernel)

### 3.1 Основные подсистемы

#### 3.1.1 Планировщик задач

- **Тип:** Preemptive, многоуровневые очереди (MLFQ)
- **Приоритеты:** 0–139 (реальное время 0–99, обычные 100–139)
- **Кванты:** Динамические, адаптивные под нагрузку
- **Поддержка:** SMP, CPU affinity, cgroups-аналог

#### 3.1.2 Управление памятью

- **Виртуальная память:** Paging (4 KB страницы)
- **Аллокаторы:** Slab (для ядра), jemalloc (для user-space)
- **Swap:** Поддержка swap-файлов и разделов
- **OOM Killer:** Интеллектуальный, с приоритетами процессов

#### 3.1.3 IPC (Inter-Process Communication)

- **Механизмы:** Pipes, sockets, shared memory, signals
- **Собственный протокол:** DeltaIPC (бинарный, с сериализацией)
- **D-Bus совместимость:** Через адаптер для GNOME-приложений

### 3.2 Системные вызовы

Совместимый с POSIX набор \+ расширения:

- `delta_spawn()`, `delta_yield()`, `delta_ipc_send()`
- Полная поддержка POSIX.1-2017

#### 3.2.1 Расширенные системные вызовы

```c
// Определение типа объекта
object_type_t delta_get_type(const char* path);

// Проверка типа
int delta_is_file(const char* path);
int delta_is_directory(const char* path);
int delta_is_device(const char* path);
int delta_is_blockdev(const char* path);

// Создание объектов разных типов
int delta_create_file(const char* path, mode_t mode);
int delta_create_directory(const char* path, mode_t mode);
int delta_create_device(const char* path, dev_t dev, mode_t mode);
int delta_create_blockdev(const char* path, dev_t dev, mode_t mode);
```

---

## 4. Файловая система

### 4.1 DeltaFS (собственная ФС)

**Характеристики:**

- **Тип:** Journaling, copy-on-write (CoW)
- **Поддержка:** ACL, расширенные атрибуты (xattr), снапшоты
- **Шифрование:** AES-256-XTS на уровне файлов и каталогов
- **Максимальный размер:** 16 EB (exabytes)
- **Максимальный файл:** 8 EB

**Структура:**

``` bash
Superblock → Block Group → Inode Table → Data Blocks
                              ↓
                     Extended Attributes
                              ↓
                     Encryption Context
```

### 4.2 Типизированная модель объектов

**Принцип:** Каждый объект в системе имеет строгий тип и соответствующий API.

``` Plain Text
┌─────────────────────────────────────────────────────────┐
│                    Object Types                         │
├─────────────────────────────────────────────────────────┤
│  File       │ Обычный файл (данные, текст, бинарники)   │
│  Directory  │ Контейнер для объектов                    │
│  Device     │ Символьное устройство (последовательный   │
│             │ доступ: клавиатура, мышь, терминал)       │
│  BlockDev   │ Блочное устройство (диск, SSD, USB-накоп) │
│  Socket     │ Сетевое соединение                        │
│  Pipe       │ Канал межпроцессного взаимодействия       │
└─────────────────────────────────────────────────────────┘
```

### 4.3 Иерархия каталогов

``` Plain Text
/
├── bin/              # Системные утилиты (files)
├── dev/              # Устройства (devices)
│   ├── input/        # Клавиатура, мышь
│   ├── tty/          # Терминалы
│   └── gpu/          # Графические устройства
├── drivers/          # Драйверы устройств (files)
│   ├── input/        # Драйверы ввода
│   ├── block/        # Драйверы блочных устройств
│   ├── net/          # Сетевые драйверы
│   └── gpu/          # Графические драйверы
├── disks/            # Точки монтирования блочных устройств
│   ├── sda/          # Первый диск
│   ├── sdb/          # Второй диск
│   └── nvme0/        # NVMe накопитель
├── etc/              # Конфигурации (files)
├── home/             # Пользовательские данные (directories)
├── lib/              # Библиотеки (files)
├── proc/             # Виртуальная ФС процессов (directories)
├── sys/              # Системная информация (directories)
├── tmp/              # Временные файлы (files)
├── usr/              # Пользовательские программы (directories)
└── var/              # Переменные данные (directories)
```

### 4.4 API для типизированных объектов

#### 4.4.1 Базовые операции

```c
// Определение типа объекта
typedef enum {
    OBJ_FILE,
    OBJ_DIRECTORY,
    OBJ_DEVICE,
    OBJ_BLOCKDEV,
    OBJ_SOCKET,
    OBJ_PIPE
} object_type_t;

// Получение информации об объекте
typedef struct {
    object_type_t type;
    uint64_t size;
    uint64_t permissions;
    uint64_t owner_uid;
    uint64_t owner_gid;
    timestamp_t created;
    timestamp_t modified;
    timestamp_t accessed;
} object_info_t;

object_info_t* delta_stat(const char* path);
```

#### 4.4.2 Операции для файлов

```c
int delta_file_open(const char* path, int flags);
ssize_t delta_file_read(int fd, void* buf, size_t count);
ssize_t delta_file_write(int fd, const void* buf, size_t count);
int delta_file_close(int fd);
int delta_file_create(const char* path, mode_t mode);
int delta_file_delete(const char* path);
int delta_file_truncate(const char* path, off_t length);
```

#### 4.4.3 Операции для директорий

```c
int delta_dir_create(const char* path, mode_t mode);
int delta_dir_delete(const char* path);
int delta_dir_list(const char* path, object_info_t** entries, size_t* count);
int delta_dir_change(const char* path);  // cd
```

#### 4.4.4 Операции для устройств (символьных)

```c
int delta_device_open(const char* path, int flags);
ssize_t delta_device_read(int fd, void* buf, size_t count);
ssize_t delta_device_write(int fd, const void* buf, size_t count);
int delta_device_ioctl(int fd, int request, void* arg);
int delta_device_close(int fd);
```

#### 4.4.5 Операции для блочных устройств

```c
int delta_blockdev_open(const char* path);
ssize_t delta_blockdev_read(int fd, void* buf, size_t blocks, uint64_t offset);
ssize_t delta_blockdev_write(int fd, const void* buf, size_t blocks, uint64_t offset);
int delta_blockdev_flush(int fd);
int delta_blockdev_close(int fd);

typedef struct {
    uint64_t total_blocks;
    uint64_t block_size;
    uint64_t free_blocks;
    char model[64];
    char serial[64];
} blockdev_info_t;

blockdev_info_t* delta_blockdev_info(int fd);
```

### 4.5 Совместимость файловых систем

При работе с внешними ФС (ext4, btrfs) выполняется маппинг:

``` Plain Text
Linux special files → DeltaOS object types
─────────────────────────────────────────────
Обычный файл        → OBJ_FILE
Директория          → OBJ_DIRECTORY
Символьное устр.    → OBJ_DEVICE
Блочное устр.       → OBJ_BLOCKDEV
Socket              → OBJ_SOCKET
FIFO                → OBJ_PIPE
```

---

## 5 Сетевая инфраструктура

### 5.1 Сетевой стек

- **Протоколы:** IPv4, IPv6, TCP, UDP, ICMP, ARP
- **Реализация:** User-space через HAL
- **Производительность:** Zero-copy, scatter-gather I/O

### 5.2 Wi-Fi поддержка

- **Драйверы:** User-space через nl80211-совместимый интерфейс
- **Аутентификация:** WPA2, WPA3 (через wpa_supplicant-аналог)
- **Управление:** NetworkManager-совместимый API

### 5.3 Службы

- **DHCP Client:** Встроенный
- **DNS Resolver:** Встроенный, с кэшированием
- **Firewall:** iptables-совместимый синтаксис

---

## 6 Безопасность

### 6.1 Модель доступа

- **DAC (Discretionary Access Control):** UNIX-права (rwxrwxrwx)
- **MAC (Mandatory Access Control):** Собственная политика (аналог SELinux)
- **Capabilities:** Детализированные привилегии (CAP_NET_BIND, CAP_SYS_ADMIN и т.д.)

### 6.2 Изоляция процессов

- **Sandbox:** Seccomp-аналог для ограничения системных вызовов
- **Namespaces:** Изоляция PID, network, mount, user
- **Chroot:** Поддержка изолированных окружений

### 6.3 Аутентификация

- **PAM-совместимый модуль:** delta_pam
- **Методы:** Password, SSH key, FIDO2/WebAuthn
- **Шифрование паролей:** Argon2id

### 6.4 Пользователи и роли

``` Plain Text
Роли:
├── root          # Полный доступ
├── admin         # Управление системой
├── user          # Обычный пользователь
├── guest         # Ограниченный доступ
└── service       # Системные службы
```

---

## 7 Драйверы и HAL

### 7.1 Hardware Abstraction Layer (HAL)

**Задачи:**

- Абстрагировать доступ к железу
- Обеспечить user-space работу драйверов
- Изолировать сбои драйверов от ядра

**API:**

```c
hal_device_t* hal_device_open(const char* path);
int hal_device_ioctl(hal_device_t* dev, int request, void* arg);
void hal_device_close(hal_device_t* dev);
```

### 7.2 Linux Driver Compatibility Layer

**Принцип работы:**

1. Linux kernel-модули загружаются в user-space
2. Специальный транслятор конвертирует kernel API → HAL API
3. Драйвер работает в изолированном процессе
4. Сбои драйвера не влияют на систему

**Поддерживаемые типы:**

- DRM/KMS (видео)
- ALSA (аудио)
- Input (клавиатура, мышь)
- Network (Ethernet, Wi-Fi)
- USB (через libusb-совместимый слой)

### 7.3 Директория `/drivers`

**Структура:**

``` Plain Text
/drivers/
├── input/
│   ├── keyboard.drv
│   ├── mouse.drv
│   └── touchscreen.drv
├── block/
│   ├── sata.drv
│   ├── nvme.drv
│   └── usb_storage.drv
├── net/
│   ├── ethernet.drv
│   ├── wifi.drv
│   └── bluetooth.drv
├── gpu/
│   ├── intel.drv
│   ├── amd.drv
│   └── nvidia.drv
├── audio/
│   ├── hda.drv
│   └── usb_audio.drv
└── usb/
    ├── usb-xhci.drv
    ├── usb-ehci.drv
    ├── usb-ohci.drv
    └── usb-uhci.drv
```

**Формат драйвера:**

```json
{
    "name": "intel_gpu",
    "version": "1.0.0",
    "type": "gpu",
    "author": "DeltaOS Team",
    "license": "MIT",
    "dependencies": ["drm_core", "pci"],
    "devices": [
        {"vendor": "0x8086", "device": "*"}
    ]
}
```

### 7.4 Управление драйверами

**Команды:**

```sh
# Загрузка драйвера
delta-driver load /drivers/gpu/intel.drv

# Выгрузка драйвера
delta-driver unload intel_gpu

# Список загруженных драйверов
delta-driver list

# Информация о драйвере
delta-driver info intel_gpu

# Автоматическая загрузка при старте
delta-driver enable intel_gpu
```

---

## 8 Графическая подсистема

### 8.1 Compositor

**Тип:** DRM/KMS-based, прямой рендеринг

**Функции:**

- Управление видеобуферами (page flipping)
- Композитинг окон (alpha blending, scaling)
- Анимации (через GPU shaders)
- Управление курсором

### 8.2 Wayland Protocol Layer

**Минимальная реализация:**

- `wl_display`, `wl_registry`
- `wl_surface`, `wl_buffer`
- `wl_seat` (input devices)
- `xdg_shell` (оконный менеджер)

### 8.3 Рендеринг

- **Backend:** OpenGL ES 3.2 / Vulkan 1.2
- **Темы:** CSS-based (GTK4), Fluent-стиль
- **Иконки:** Скруглённые углы, 256×256 PNG/SVG

---

## 9 Userland и приложения

### 9.1 Custom GNOME Shell

**Компоненты:**

- **Window Manager:** Минимальный, только управление окнами
- **Panel:** Верхняя панель (часы, статус, меню)
- **Extensions:** Отключены по умолчанию

### 9.2 Приложения

#### 9.2.1 Helium Browser

- **Движок:** WebKitGTK
- **Особенности:** Минималистичный UI, встроенный ad-blocker
- **Расширения:** Поддержка WebExtensions

#### 9.2.2 Nautilus (Files)

- **Версия:** Адаптированная под DeltaFS
- **Функции:** Снапшоты, шифрование, поиск
- **Интеграция:** Полная поддержка DeltaFS metadata

#### 9.2.3 GNOME Text Editor

- **Версия:** Минимальная, без лишних плагинов
- **Подсветка:** Синтаксис для 50+ языков
- **Темы:** Fluent Dark/Light

#### 9.2.4 GNOME Calculator

- **Режимы:** Basic, Advanced, Programming
- **История:** Локальное хранение
- **Конвертер:** Валюты, единицы измерения

---

## 10 Пакетный менеджер

### 10.1 Формат пакетов

- **Расширение:** `.dpkg` (Delta Package)
- **Формат:** Tar-архив с метаданными
- **Сжатие:** Zstd
- **Подписи:** Ed25519

**Структура пакета:**

``` Plain Text
package.dpkg/
├── manifest.json      # Метаданные
├── files/             # Файлы пакета
├── scripts/           # Pre/post install скрипты
└── signature.sig      # Цифровая подпись
```

### 10.2 Репозитории

- **Официальный:** `repo.deltaos.org`
- **Подписи:** Все пакеты подписаны
- **Мирроры:** Поддержка региональных зеркал

### 10.3 Команды

```sh
# Установка пакета
delta-pkg install <package>

# Удаление пакета
delta-pkg remove <package>

# Обновление всех пакетов
delta-pkg update

# Поиск пакета
delta-pkg search <query>

# Информация о пакете
delta-pkg info <package>

# Список установленных пакетов
delta-pkg list

# Проверка зависимостей
delta-pkg deps <package>
```

### 10.4 Управление зависимостями

- Автоматическое разрешение зависимостей
- Проверка конфликтов
- Поддержка альтернативных пакетов

---

## 11 Система обновлений

### 11.1 Атомарные обновления

- **Принцип:** Обновление применяется целиком или откатывается
- **Rollback:** Возможность отката к предыдущей версии
- **Снапшоты:** Автоматическое создание снапшотов перед обновлением

### 11.2 Типы обновлений

- **Ядро:** Полная замена ядра
- **Драйверы:** Обновление отдельных драйверов
- **Приложения:** Поштучное обновление
- **Система:** Полное обновление userland

### 11.3 Delta-обновления

- **Принцип:** Передаются только измененные блоки
- **Экономия:** До 80% трафика
- **Алгоритм:** rsync-like diff

### 11.4 Команды

```sh
# Проверка обновлений
delta-update check

# Применение обновлений
delta-update apply

# Откат к предыдущей версии
delta-update rollback

# Список доступных версий
delta-update list
```

---

## 12. Power Management

### 12.1 ACPI поддержка

- **События:** Кнопка питания, крышка ноутбука, батарея
- **Уведомления:** Интеграция с GNOME Shell  
- **Действия:** Suspend, hibernate, shutdown
- **Реализация:** ранний встроенный fallback `drivers/acpi/acpi.c` и внешний
  пакет `drivers/acpi/acpi/` (`acpi.drv`) с AML-интерпретатором DSDT/SSDT,
  claim состояния через `SYS_DRV_ACPI_CLAIM` и событиями
  `SYS_DRV_ACPI_NOTIFY`

### 12.2 CPU Frequency Scaling

- **Governors:** performance, powersave, ondemand, conservative  
- **Профили:** Автоматическое переключение по нагрузке  
- **Thermal throttling:** Защита от перегрева

### 12.3 Sleep/Hibernate/Suspend

- **Suspend to RAM:** Быстрый выход из сна  
- **Hibernate to disk:** Полное выключение с сохранением состояния  
- **Hybrid sleep:** Комбинация suspend \+ hibernate

### 12.4 Оптимизация для ноутбуков

- **Battery monitor:** Отслеживание заряда  
- **Power profiles:** Balanced, power saver, performance  
- **Auto-brightness:** Адаптивная яркость  
- **Wake-on-LAN:** Поддержка удаленного пробуждения

---

## 13 Логирование

### 13.1 Структура логов

- **Формат:** JSON (структурированные логи)  
- **Поля:** timestamp, level, module, message, context  
- **Кодировка:** UTF-8

### 13.2 Уровни логирования

``` Plain Text
DEBUG    → Детальная отладочная информация
INFO     → Информационные сообщения
WARN     → Предупреждения
ERROR    → Ошибки
CRITICAL → Критические ошибки
```

### 13.3 Ротация и архивация

- **Размер:** Максимум 100 MB на лог  
- **Количество:** Хранение последних 10 файлов  
- **Архивация:** Gzip сжатие старых логов  
- **Удаление:** Автоматическое удаление старше 30 дней

### 13.4 Команды

```sh
# Просмотр логов
delta-log view

# Фильтрация по уровню
delta-log view --level=ERROR

# Фильтрация по модулю
delta-log view --module=kernel

# Экспорт логов
delta-log export > system.log

# Очистка старых логов
delta-log cleanup
```

---

## 14 Конфигурация системы

### 14.1 Формат конфигурации

- **Основной:** TOML (человекочитаемый)
- **Альтернатива:** YAML
- **Кодировка:** UTF-8

### 14.2 Иерархия конфигурации

``` Plain Text
/etc/delta/              # Системные настройки
├── system.toml          # Основные настройки системы
├── network.toml         # Сетевые настройки
├── security.toml        # Настройки безопасности
└── drivers.toml         # Настройки драйверов

~/.config/delta/         # Пользовательские настройки
├── user.toml            # Настройки пользователя
├── desktop.toml         # Настройки рабочего стола
└── apps.toml            # Настройки приложений
```

### 14.3 Утилита управления

```sh
# Получить значение
delta-config get system.hostname

# Установить значение
delta-config set system.hostname "my-laptop"

# Список всех настроек
delta-config list

# Сброс к значениям по умолчанию
delta-config reset system.hostname

# Импорт конфигурации
delta-config import config.toml

# Экспорт конфигурации
delta-config export > config.toml
```

---

## 15 Темы и персонализация

### 15.1 GTK4 темы

- **Формат:** CSS
- **Стиль:** Fluent по умолчанию
- **Варианты:** Light, Dark, High Contrast

### 15.2 Иконки

- **Формат:** SVG (масштабируемые)
- **Стиль:** Скругленные углы, Fluent-дизайн
- **Размеры:** 16x16, 24x24, 32x32, 48x48, 64x64, 128x128, 256x256

### 15.3 Курсоры

- **Формат:** XCursor \+ Wayland
- **Стиль:** Fluent, анимированные
- **Размеры:** 24px, 32px, 48px

### 15.4 Шрифты

- **Основной:** Inter (sans-serif)
- **Моноширинный:** JetBrains Mono
- **Размеры:** 9pt, 10pt, 11pt, 12pt, 14pt

### 15.5 Обои

- **Формат:** PNG, JPG, WebP
- **Разрешение:** 4K (3840x2160)
- **Стиль:** Минималистичные, абстрактные

---

## 16 Локализация (i18n)

### 16.1 gettext совместимость

- **Формат:** PO/MO файлы
- **Кодировка:** UTF-8
- **Плуралы:** Поддержка всех форм

### 16.2 Поддерживаемые языки

- **Основные:** English, Русский, Deutsch, Français, Español
- **Дополнительные:** 中文, 日本語, 한국어, العربية
- **RTL:** Полная поддержка арабского и иврита

### 16.3 Языковые пакеты

```sh
# Установка языкового пакета
delta-pkg install lang-ru

# Смена языка системы
delta-lang set ru_RU.UTF-8

# Список доступных языков
delta-lang list
```

---

## 17 Accessibility

### 17.1 Screen Reader

- **Название:** Delta Speak
- **Совместимость:** AT-SPI2
- **Функции:** Чтение текста, навигация, описание элементов

### 17.2 High Contrast темы

- **Режимы:** Black on White, White on Black, Yellow on Black
- **Переключение:** Горячая клавиша (Super+H)

### 17.3 Keyboard Navigation

- **Полная навигация:** Без мыши
- **Горячие клавиши:** Все действия доступны
- **Focus indicators:** Видимые индикаторы фокуса

### 17.4 Magnifier

- **Увеличение:** До 16x
- **Режимы:** Полноэкранный, следование за курсором
- **Горячие клавиши:** Super++ (увеличить), Super+- (уменьшить)

---

## 18 Backup и восстановление

### 18.1 Снапшоты DeltaFS

- **Тип:** Copy-on-Write
- **Частота:** Автоматические (ежедневно)
- **Хранение:** До 10 снапшотов

### 18.2 Incremental Backup

- **Принцип:** Передаются только измененные файлы
- **Сжатие:** Zstd
- **Шифрование:** AES-256

### 18.3 Remote Backup

- **Протоколы:** SSH, S3-compatible
- **Расписание:** Ежедневно, еженедельно, ежемесячно
- **Ротация:** Автоматическое удаление старых бэкапов

### 18.4 Команды

```sh
# Создать снапшот
delta-backup snapshot create

# Список снапшотов
delta-backup snapshot list

# Восстановить из снапшота
delta-backup snapshot restore <id>

# Создать backup
delta-backup create --destination ssh://user@host/backup

# Восстановить из backup
delta-backup restore --source ssh://user@host/backup
```

---

## 19 Система уведомлений

### 19.1 Notification Daemon

- **Совместимость:** D-Bus, freedesktop.org
- **Стиль:** Fluent, скругленные углы
- **Позиция:** Верхний правый угол

### 19.2 Типы уведомлений

- **Информационные:** Низкий приоритет
- **Предупреждения:** Средний приоритет
- **Критические:** Высокий приоритет, требуют действия

### 19.3 История уведомлений

- **Хранение:** Последние 100 уведомлений
- **Фильтрация:** По приложению, типу, времени
- **Очистка:** Автоматическая (старше 7 дней)

---

## 20 Мониторинг и диагностика

### 20.1 Системные утилиты

```sh
# Процессы, CPU, RAM
delta-top

# Дисковое пространство
delta-df

# Сетевые соединения
delta-netstat

# Информация о железе
delta-hwinfo

# Нагрузка системы
delta-uptime

# Температура CPU
delta-temp
```

### 20.2 Графический монитор

- **Название:** Delta Monitor
- **Виджеты:** CPU, RAM, Disk, Network, Temperature
- **Обновление:** Каждую секунду
- **История:** График за последний час

---

## 21 SDK для разработчиков

### 21.1 Документация

- **Формат:** MDBook \+ Doxygen
- **Разделы:** API Reference, Tutorials, Examples
- **Доступ:** Онлайн \+ оффлайн

### 21.2 Шаблоны проектов

```sh
# Создать проект приложения
delta-dev new-app my-app

# Создать драйвер
delta-dev new-driver my-driver

# Создать библиотеку
delta-dev new-lib my-lib
```

### 21.3 Debugging tools

- **Debugger:** GDB-совместимый
- **Profiler:** perf-аналог
- **Memory checker:** Valgrind-аналог
- **Strace:** delta-strace

---

## 22 Тестирование

### 22.1 Unit Tests

- **Фреймворк:** Собственный (delta-test)
- **Покрытие:** Ядро, драйверы, библиотеки
- **Запуск:** Автоматический при коммите

### 22.2 Integration Tests

- **Сценарии:** Загрузка системы, установка пакетов, работа приложений
- **Автоматизация:** QEMU \+ скрипты
- **CI/CD:** Автоматический запуск

### 22.3 Performance Benchmarks

- **Метрики:** Boot time, app launch, file I/O, network throughput
- **Сравнение:** С предыдущими версиями
- **Отчеты:** Автоматическая генерация

### 22.4 Security Fuzzing

- **Инструменты:** AFL, libFuzzer
- **Цели:** Системные вызовы, парсеры, сетевые протоколы
- **Частота:** Еженедельно

---

## 23 Криптография

### 23.1 OpenSSL-совместимый API

- **Библиотека:** delta-crypto
- **Алгоритмы:** AES, RSA, ECC, SHA-256, SHA-3
- **Сертификаты:** X.509

### 23.2 Key Management

- **Хранилище:** Encrypted keyring
- **Аутентификация:** Password, biometric
- **Экспорт:** Зашифрованный формат

### 23.3 Secure Boot

- **Проверка:** Подписи ядра и драйверов
- **Ключи:** UEFI Secure Boot \+ собственные
- **Откат:** При нарушении целостности

---

## 24 Time Management

### 24.1 NTP клиент

- **Серверы:** pool.ntp.org
- **Синхронизация:** Каждые 15 минут
- **Точность:** До 1 мс

### 24.2 Timezone Database

- **Источник:** IANA tz database
- **Обновления:** Автоматические
- **Правила:** DST (летнее время)

### 24.3 RTC (Real Time Clock)

- **Синхронизация:** При загрузке и выключении
- **Часовой пояс:** UTC в hardware, локальное в software
- **Battery backup:** Поддержка CMOS батареи

### 24.4 Команды

```sh
# Установить время
delta-time set "2026-12-12 15:30:00"

# Синхронизировать с NTP
delta-time sync

# Показать статус
delta-time status

# Сменить часовой пояс
delta-timezone set Europe/Moscow
```

---

## 25 Containers/Virtualization (опционально)

### 25.1 Lightweight Containers

- **Технология:** Chroot \+ namespaces
- **Изоляция:** PID, network, mount, user
- **Управление:** delta-container

### 25.2 Sandbox для приложений

- **Принцип:** Ограниченные права доступа
- **Профили:** Web browser, media player, office
- **Настройка:** delta-sandbox

### 25.3 QEMU/KVM интеграция

- **Тип:** Полная виртуализация
- **Ускорение:** KVM для х86_64
- **Управление:** delta-vm

---

## 26 Миграция с других ОС

### 26.1 Импорт данных

- **Из Windows:** Документы, настройки, закладки браузера
- **Из Linux:** Домашняя директория, конфигурации
- **Инструмент:** delta-migrate

### 26.2 Конвертация конфигов

- **Форматы:** INI → TOML, JSON → TOML
- **Автоматизация:** Скрипты миграции
- **Ручная:** Интерактивный мастер

### 26.3 Dual-boot настройка

- **Bootloader:** GRUB2-совместимый
- **Детекция:** Автоматическое обнаружение других ОС
- **Меню:** Выбор OC при загрузке

---

## 27 Установка и загрузка

### 27.1 Bootloader

- **Тип:** Собственный UEFI bootloader
- **Поддержка:** Secure Boot, encrypted boot partition
- **Формат:** EFI System Partition (FAT32)

### 27.2 Установка

- **Режимы:** Graphical installer (GTK4-based)
- **Разметка:** Автоматическая / ручная
- **Шифрование:** LUKS-совместимое full-disk encryption

### 27.3 Минимальная установка

- **Размер:** \~2 GB
- **Включено:** Ядро, базовые утилиты, GNOME Shell
- **Опционально:** Приложения устанавливаются отдельно

---

## 28. Системные требования

### 28.1 Минимальные

- **CPU:** x86_64, 2 ядра, 2 GHz
- **RAM:** 2 GB
- **Диск:** 20 GB
- **GPU:** DRM/KMS совместимая (Intel, AMD, NVIDIA с nouveau)

### 28.2 Рекомендуемые

- **CPU:** x86_64, 4 ядра, 3 GHz
- **RAM:** 8 GB
- **Диск:** 50 GB SSD
- **GPU:** Поддержка Vulkan 1.2

---

## 29. Лицензирование

- **Ядро:** GPL v3
- **HAL:** LGPL v3
- **Userland:** MIT / Apache 2.0
- **GNOME-компоненты:** GPL v2+ (оригинальные лицензии)

---

## 30. Roadmap разработки

### Фаза 1: Ядро (3 месяца)

- Базовое ядро, планировщик, память
- VFS и DeltaFS
- Системные вызовы

### Фаза 2: HAL и драйверы (2 месяца)

- HAL API
- DRM/KMS драйвер
- Input драйверы

### Фаза 3: Сеть (1 месяц)

- TCP/IP стек
- Wi-Fi поддержка

### Фаза 4: Графика (2 месяца)

- Compositor
- Wayland protocol layer
- Интеграция GTK4

### Фаза 5: Userland (2 месяца)

- Custom GNOME Shell
- Интеграция приложений
- Installer

### Фаза 6: Дополнительные системы (3 месяца)

- Пакетный менеджер
- Система обновлений
- Power Management
- Логирование и конфигурация

### Фаза 7: Персонализация (2 месяца)

- Темы и иконки
- Локализация
- Accessibility

### Фаза 8: Тестирование (1 месяц)

- Security audit
- Performance testing
- Bug fixing

**Итого:** \~16 месяцев до первого стабильного релиза

---

## 31. Риски и митигация

| Риск | Вероятность | Влияние | Митигация |
| :---- | :---- | :---- | :---- |
| Несовместимость GNOME-приложений | Высокая | Высокое | Раннее тестирование Wayland layer |
| Производительность драйверов | Средняя | Высокое | Оптимизация HAL |
| Безопасность | Средняя | Критическое | Security audit на каждой фазе |
| Поддержка железа | Высокая | Среднее | Фокус на популярных устройствах |
| Сложность разработки | Высокая | Высокое | Модульная архитектура, итеративная разработка |
| Недостаток документации | Средняя | Среднее | Ведение документации параллельно с разработкой |

---

## 32 Заключение

DeltaOS — это амбициозный проект, сочетающий минимализм, безопасность и эстетику. Ключевые технические решения (гибридное ядро, user-space драйверы, кастомный compositor, типизированная файловая система) обеспечивают уникальные характеристики, отличающие ОС от существующих решений.

**Следующие шаги:**

1. Утвердить дизайн-документ
2. Создать детальный TODO с декомпозицией задач
3. Начать разработку ядра (Фаза 1)
