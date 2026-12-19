/*
 * boot/efi/main.c — UEFI-загрузчик DeltaOS (x86-64, прототип BOOTX64.EFI).
 *
 * Что делает:
 *   1. Находит собственный том (ESP, с которого загрузился) через
 *      LoadedImage и читает \system\KERNEL.BIN (плоский бинарник ядра).
 *   2. Запрашивает GOP: физический framebuffer, разрешение и шаг строки.
 *   3. Кладёт ядро по 0x10000, заполняет boot_info_t по 0x5000
 *      (magic, GOP framebuffer 32 bpp, RSDP из конфигурационных таблиц),
 *      как это на BIOS-пути делает boot/vbe.asm.
 *   4. Снимает memory map, вызывает ExitBootServices и передаёт
 *      управление uefi_enter_pm32() (boot/efi/pm32.S), который
 *      остаётся в long mode, ставит собственные identity-таблицы
 *      (первые 4 ГиБ) и прыгает в 64-битный вход ядра по 0x10000.
 *
 * Соглашение с ядром — то же, что у BIOS-загрузчика: селекторы
 * 0x08/0x10, interrupts off, boot_info по 0x5000. Отладочные метки
 * в debugcon (порт 0xE9): U — вход, F — ядро прочитано, G — GOP,
 * X — ExitBootServices выполнен, P — long-mode переход, дальше ядро
 * пишет K/C.
 */

#include "efi.h"
#include "../../boot/bootinfo.h"

#define KERNEL_ADDR_PHYS 0x10000u
#define KERNEL_MAX_SIZE  0x70000u /* KERNEL_ADDR..0x80000 (boot/layout.inc) */

static efi_system_table_t *g_st;

static void dbg_char(char c)
{
    __asm__ volatile("outb %0, %1" : : "a"((unsigned char)c), "Nd"((unsigned short)0xE9));
}

static void dbg_str(const char *s)
{
    while (*s)
        dbg_char(*s++);
}

static void *memcpy_fwd(void *dst, const void *src, efi_u64 n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    efi_u64 i;
    for (i = 0; i < n; i++)
        d[i] = s[i];
    return dst;
}

static void *memset_fwd(void *dst, unsigned char v, efi_u64 n)
{
    unsigned char *d = (unsigned char *)dst;
    efi_u64 i;
    for (i = 0; i < n; i++)
        d[i] = v;
    return dst;
}

/* Печать ASCII-строки через ConOut (UTF-16LE). */
static void con_print(const char *s)
{
    efi_u16 buf[128];
    unsigned i = 0;
    if (!g_st || !g_st->con_out || !g_st->con_out->output_string)
        return;
    while (s[i] && i < 126) {
        buf[i] = (efi_u16)(unsigned char)s[i];
        i++;
    }
    buf[i++] = '\r';
    buf[i++] = '\n';
    buf[i] = 0;
    g_st->con_out->output_string(g_st->con_out, buf);
}

static void die(const char *what, efi_status_t status)
{
    dbg_char('!');
    dbg_str(what);
    dbg_char('\n');
    con_print(what);
    (void)status;
    for (;;) {
        __asm__ volatile("hlt");
    }
}

/* Формат пикселя GOP в терминах bootinfo.h: dword в кадре = 0x00RRGGBB
 * для BlueGreenRed и 0x00BBGGRR для RedGreenBlue. */
static efi_u32 gop_fb_format(const efi_graphics_output_protocol_t *gop)
{
    const efi_graphics_output_mode_information_t *info = gop->mode->info;
    if (info->pixel_format == EFI_PIXEL_BLUE_GREEN_RED_RESERVED)
        return FB_FORMAT_BGR;
    if (info->pixel_format == EFI_PIXEL_RED_GREEN_BLUE_RESERVED)
        return FB_FORMAT_RGB;
    if (info->pixel_format == EFI_PIXEL_BIT_MASK) {
        efi_pixel_bitmask_t m = info->pixel_information;
        if (m.red_mask > m.blue_mask)
            return FB_FORMAT_BGR;
        return FB_FORMAT_RGB;
    }
    return FB_FORMAT_BGR;
}

static efi_block_io_protocol_t *block_io_for(efi_boot_services_t *bs,
                                             efi_handle_t dev)
{
    efi_block_io_protocol_t *bio = 0;
    if (!bs || !dev)
        return 0;
    if (EFI_ERROR(bs->handle_protocol(dev, &EFI_BLOCK_IO_PROTOCOL_GUID,
                                      (void **)&bio)) || !bio ||
        !bio->media || !bio->media->media_present ||
        bio->media->block_size == 0 || !bio->read_blocks)
        return 0;
    return bio;
}

static int block_is_iso(efi_boot_services_t *bs, efi_block_io_protocol_t *bio)
{
    efi_block_io_media_t *m;
    efi_physical_address_t buf_phys = 0;
    unsigned char *buf;
    efi_u64 off = 32768u;
    efi_u32 lba;
    efi_status_t st;
    int ok = 0;

    if (!bs || !bio || !bio->media || !bio->read_blocks)
        return 0;
    m = bio->media;
    if (m->block_size == 0 || (off % m->block_size) != 0)
        return 0;
    lba = (efi_u32)(off / m->block_size);
    if (EFI_ERROR(bs->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA,
                                     1, &buf_phys)) || !buf_phys)
        return 0;
    buf = (unsigned char *)(efi_u64)buf_phys;
    st = bio->read_blocks(bio, m->media_id, lba, m->block_size, buf);
    if (!EFI_ERROR(st) && (buf[0] == 1 || buf[0] == 2) &&
        buf[1] == 'C' && buf[2] == 'D' && buf[3] == '0' &&
        buf[4] == '0' && buf[5] == '1')
        ok = 1;
    (void)bs->free_pages(buf_phys, 1);
    return ok;
}

static efi_block_io_protocol_t *find_iso_block_io(efi_boot_services_t *bs)
{
    efi_u64 count = 0;
    efi_handle_t *handles = 0;
    efi_block_io_protocol_t *found = 0;
    unsigned i;

    if (!bs || !bs->locate_handle_buffer)
        return 0;
    if (EFI_ERROR(bs->locate_handle_buffer(2 /* ByProtocol */,
                                           &EFI_BLOCK_IO_PROTOCOL_GUID, 0,
                                           &count, &handles)) ||
        !handles)
        return 0;
    for (i = 0; i < count; i++) {
        efi_block_io_protocol_t *bio = block_io_for(bs, handles[i]);
        if (bio && block_is_iso(bs, bio)) {
            found = bio;
            break;
        }
    }
    (void)bs->free_pool(handles);
    return found;
}

static int load_iso_ramdisk(efi_boot_services_t *bs,
                            efi_block_io_protocol_t *bio,
                            boot_info_t *boot_info)
{
    efi_block_io_media_t *m;
    efi_u64 total_size, pages, addr = 0xFFFFFFFFULL, got = 0;
    efi_u32 block_size;
    efi_status_t st;

    if (!bs || !bio || !bio->media || !bio->read_blocks || !boot_info)
        return 0;
    m = bio->media;
    block_size = m->block_size;
    if (!block_size || !m->media_present)
        return 0;
    if (m->last_block >= 0xFFFFFFFFULL / block_size)
        return 0; /* больше 4 ГиБ — не поместится в 32-битный адрес */
    total_size = (m->last_block + 1u) * block_size;
    if (total_size == 0 || total_size > 0xFFFFFFFFULL)
        return 0;
    pages = (total_size + 0xFFFu) / 0x1000u;
    /* Ядро использует фиксированные области 0x400000..0x1000000 (окно
     * пользователя) и 0x1000000..0x1200000 (scratch ELF_FILE_BUF); RAM-диск
     * должен быть выше и не пересекать их. */
    {
        static const efi_u64 candidates[] = {
            0x02000000ULL, 0x04000000ULL, 0x06000000ULL,
            0x08000000ULL, 0x0C000000ULL, 0x10000000ULL
        };
        unsigned ci;
        int placed = 0;
        for (ci = 0; ci < sizeof(candidates) / sizeof(candidates[0]); ci++) {
            addr = candidates[ci];
            st = bs->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA,
                                    pages, &addr);
            if (!EFI_ERROR(st) && addr == candidates[ci]) {
                placed = 1;
                break;
            }
        }
        if (!placed) {
            addr = 0xFFFFFFFFULL;
            st = bs->allocate_pages(EFI_ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA,
                                    pages, &addr);
            if (EFI_ERROR(st))
                return 0;
            if (addr >= 0x2000000ULL &&
                addr + pages * 0x1000u <= 0x100000000ULL)
                placed = 1;
        }
        if (!placed) {
            if (addr && addr != 0xFFFFFFFFULL)
                (void)bs->free_pages(addr, pages);
            return 0;
        }
    }
    if (addr == 0 || addr + pages * 0x1000u > 0x100000000ULL) {
        (void)bs->free_pages(addr, pages);
        return 0;
    }
    /* Первые 16 блоков ISO (32 КиБ system area) у DeltaOS нулевые.
     * Виртуальный BlockIO Ventoy UEFI не заполняет буфер при чтении
     * с LBA 0 (возвращает EFI_SUCCESS), поэтому зону 0..32 КиБ
     * заполняем нулями сами, а образ читаем начиная с LBA 16. */
    {
        unsigned char *zeros = (unsigned char *)(efi_u64)addr;
        efi_u64 n = total_size < 32768u ? total_size : 32768u;
        efi_u64 i;
        for (i = 0; i < n; i++)
            zeros[i] = 0;
        got = n;
    }
    while (got < total_size) {
        efi_u64 chunk = total_size - got;
        /* Виртуальный BlockIO Ventoy UEFI не заполняет буфер при больших
         * запросах (1 МиБ), хотя возвращает EFI_SUCCESS; 64 КиБ работают. */
        efi_u64 max_chunk = 0x10000u;
        if (max_chunk < block_size)
            max_chunk = block_size;
        if (chunk > max_chunk) {
            chunk = max_chunk;
            chunk -= chunk % block_size;
        }
        st = bio->read_blocks(bio, m->media_id, got / block_size, chunk,
                              (void *)(efi_u64)(addr + got));
        if (EFI_ERROR(st)) {
            (void)bs->free_pages(addr, pages);
            return 0;
        }
        got += chunk;
    }
    boot_info->ramdisk_addr_lo = (efi_u32)addr;
    boot_info->ramdisk_addr_hi = (efi_u32)(addr >> 32);
    boot_info->ramdisk_size = (efi_u32)total_size;
    return 1;
}

static unsigned root_kind_from_handle(efi_boot_services_t *bs, efi_handle_t dev)
{
    efi_device_path_t *dp = 0;
    unsigned kind = BOOT_ROOT_UNKNOWN;

    if (!bs || !dev)
        return kind;
    if (EFI_ERROR(bs->handle_protocol(dev, &EFI_DEVICE_PATH_PROTOCOL_GUID,
                                      (void **)&dp)) || !dp)
        return kind;
    {
        const unsigned char *p = (const unsigned char *)dp;
        unsigned guard;
        for (guard = 0; guard < 64; ++guard) {
            unsigned type = p[0], sub = p[1];
            unsigned len = (unsigned)p[2] | ((unsigned)p[3] << 8);
            if (len < 4 || type == 0x7f) break;
            if (type == 4 && sub == 4) kind = BOOT_ROOT_CD;
            else if (type == 4 && sub == 1) kind = BOOT_ROOT_HDD;
            p += len;
        }
    }
    return kind;
}

static int open_kernel_on(efi_boot_services_t *bs, efi_handle_t dev,
                          efi_file_protocol_t **root_out,
                          efi_file_protocol_t **file_out)
{
    efi_simple_file_system_protocol_t *fs = 0;
    efi_file_protocol_t *root = 0, *file = 0;
    efi_status_t status;

    if (!bs || !dev || !root_out || !file_out)
        return 0;
    status = bs->handle_protocol(dev, &EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID,
                                 (void **)&fs);
    if (EFI_ERROR(status) || !fs)
        return 0;
    status = fs->open_volume(fs, &root);
    if (EFI_ERROR(status) || !root)
        return 0;
    status = root->open(root, &file, (const efi_u16 *)L"\\system\\KERNEL.BIN",
                        EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status) || !file) {
        file = 0;
        status = root->open(root, &file, (const efi_u16 *)L"\\system\\KERNEL.BIN;1",
                            EFI_FILE_MODE_READ, 0);
        if (EFI_ERROR(status) || !file) {
            root->close(root);
            return 0;
        }
    }
    *root_out = root;
    *file_out = file;
    return 1;
}

efi_u64 efi_main(efi_handle_t image_handle, efi_system_table_t *system_table)
{
    efi_boot_services_t *bs;
    efi_loaded_image_t *loaded;
    efi_file_protocol_t *root = 0, *kernel_file = 0;
    efi_graphics_output_protocol_t *gop = 0;
    efi_status_t status;
    unsigned char info_buf[512]; /* EFI_FILE_INFO целиком (с именем файла) */
    efi_file_info_t *info = (efi_file_info_t *)info_buf;
    efi_u64 info_size, kernel_size, kernel_pages;
    efi_physical_address_t kernel_phys = 0;
    efi_u64 map_size, map_key, desc_size, map_used = 0;
    efi_u32 desc_version;
    efi_memory_descriptor_t *map = 0;
    efi_u64 total_memory = 0;
    boot_info_t *boot_info = (boot_info_t *)(efi_u64)BOOT_INFO_ADDR;
    unsigned root_kind = BOOT_ROOT_UNKNOWN;
    efi_handle_t kernel_dev = 0;
    unsigned i;

    g_st = system_table;
    bs = system_table->boot_services;

    dbg_char('U');
    con_print("DeltaOS UEFI bootloader");

    /* Том, с которого загрузились. */
    status = bs->handle_protocol(image_handle, &EFI_LOADED_IMAGE_PROTOCOL_GUID,
                                 (void **)&loaded);
    if (EFI_ERROR(status))
        die("LoadedImage protocol missing", status);
    /* Определяем загрузочный носитель по Device Path: при загрузке с
     * ISO и подключённом HDD ядро должно выбрать CD как том по умолчанию. */
    root_kind = root_kind_from_handle(bs, loaded->device_handle);

    /* Обычно KERNEL.BIN лежит на том же томе, откуда загружен BOOTX64.EFI.
     * Но при цепочке через Ventoy/GRUB LoadedImage->DeviceHandle может
     * указывать на загрузочный USB, а ISO доступен как отдельный
     * SimpleFileSystem. Поэтому ищем на всех файловых системах UEFI. */
    {
        kernel_dev = loaded->device_handle;
        efi_u64 handle_count = 0;
        efi_handle_t *handles = 0;

        root = 0;
        kernel_file = 0;
        if (!open_kernel_on(bs, kernel_dev, &root, &kernel_file) &&
            bs->locate_handle_buffer &&
            !EFI_ERROR(bs->locate_handle_buffer(2 /* ByProtocol */,
                      &EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID, 0,
                      &handle_count, &handles)) && handles) {
            for (i = 0; i < handle_count; i++) {
                if (handles[i] == kernel_dev)
                    continue;
                if (open_kernel_on(bs, handles[i], &root, &kernel_file)) {
                    kernel_dev = handles[i];
                    break;
                }
            }
            (void)bs->free_pool(handles);
        }
        if (!root || !kernel_file)
            die("/system/KERNEL.BIN not found on any filesystem", EFI_LOAD_ERROR);
        {
            unsigned kind = root_kind_from_handle(bs, kernel_dev);
            if (kind != BOOT_ROOT_UNKNOWN)
                root_kind = kind;
        }
    }

    info_size = sizeof(info_buf);
    status = kernel_file->get_info(kernel_file, &EFI_FILE_INFO_GUID, &info_size, info);
    if (EFI_ERROR(status))
        die("Cannot stat /system/KERNEL.BIN", status);
    kernel_size = info->file_size;
    if (kernel_size == 0 || kernel_size > KERNEL_MAX_SIZE)
        die("/system/KERNEL.BIN size out of range", EFI_LOAD_ERROR);

    kernel_pages = (kernel_size + 0xFFFu) / 0x1000u;
    status = bs->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_CODE, kernel_pages,
                                &kernel_phys);
    if (EFI_ERROR(status)) {
        /* Низкая память занята — читаем куда попало, скопируем после EBS. */
        kernel_phys = 0;
        status = bs->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_CODE,
                                    kernel_pages, &kernel_phys);
        if (EFI_ERROR(status))
            die("Cannot allocate memory for kernel", status);
    }

    {
        efi_u64 got = 0;
        unsigned char *dst = (unsigned char *)(efi_u64)kernel_phys;
        while (got < kernel_size) {
            efi_u64 chunk = kernel_size - got;
            status = kernel_file->read(kernel_file, &chunk, dst + got);
            if (EFI_ERROR(status) || chunk == 0)
                die("Cannot read /system/KERNEL.BIN", status);
            got += chunk;
        }
    }
    kernel_file->close(kernel_file);
    root->close(root);
    dbg_char('F');

    /* GOP (не фатально: без него ядро уйдёт в текстовый режим-отказник). */
    status = bs->locate_protocol(&EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID, 0, (void **)&gop);
    if (!EFI_ERROR(status) && gop && gop->mode && gop->mode->info)
        dbg_char('G');

    /* boot_info по 0x5000: то же соглашение, что у BIOS/VBE пути. */
    memset_fwd(boot_info, 0, sizeof(*boot_info));
    boot_info->magic = BOOTINFO_MAGIC;
    boot_info->firmware = BOOTINFO_FIRMWARE_UEFI;
    boot_info->root_dev = BOOT_ROOT_MAKE(root_kind, 0);
    boot_info->num_cpu = 1;
    /* Загрузочный ISO в RAM: нужен при цепочке Ventoy/GRUB и для UEFI
     * CD, когда ядро не видит виртуальный CD как ATAPI/AHCI. */
    {
        efi_block_io_protocol_t *bio = 0;
        if (root_kind == BOOT_ROOT_CD)
            bio = block_io_for(bs, kernel_dev);
        if (!bio)
            bio = find_iso_block_io(bs);
        if (bio && load_iso_ramdisk(bs, bio, boot_info)) {
            root_kind = BOOT_ROOT_CD;
            boot_info->root_dev = BOOT_ROOT_MAKE(root_kind, 0);
            dbg_char('R');
        }
    }
    if (gop && gop->mode && gop->mode->info &&
        gop->mode->frame_buffer_base != 0) {
        const efi_graphics_output_mode_information_t *gi = gop->mode->info;
        efi_u64 fb_base = gop->mode->frame_buffer_base;
        boot_info->fb.addr = (efi_u32)fb_base;
        boot_info->fb_addr_hi = (efi_u32)(fb_base >> 32);
        boot_info->fb.width = gi->horizontal_resolution;
        boot_info->fb.height = gi->vertical_resolution;
        boot_info->fb.bpp = 32;
        boot_info->fb.pitch = gi->pixels_per_scan_line * 4u;
        boot_info->fb_format = gop_fb_format(gop);
    }
    for (i = 0; i < system_table->number_of_table_entries; i++) {
        if (efi_guid_eq(&system_table->configuration_table[i].vendor_guid,
                        &EFI_ACPI_20_TABLE_GUID)) {
            boot_info->rsdp_addr =
                (efi_u32)(efi_u64)system_table->configuration_table[i].vendor_table;
            break;
        }
    }

    /* Карта памяти: два прохода GetMemoryMap + ExitBootServices с повтором
     * при InvalidParameter (карта могла измениться между вызовами). */
    map_size = 0;
    status = bs->get_memory_map(&map_size, 0, &map_key, &desc_size, &desc_version);
    if (status != EFI_BUFFER_TOO_SMALL && EFI_ERROR(status))
        die("GetMemoryMap failed", status);
    map_size += desc_size * 16u; /* запас на записи, появившиеся при аллокации */
    status = bs->allocate_pool(EFI_LOADER_DATA, map_size, (void **)&map);
    if (EFI_ERROR(status))
        die("Cannot allocate memory map buffer", status);

    for (;;) {
        efi_u64 sz = map_size;
        unsigned char *p;
        efi_u64 remain;

        status = bs->get_memory_map(&sz, map, &map_key, &desc_size, &desc_version);
        if (EFI_ERROR(status))
            die("GetMemoryMap failed", status);
        map_used = sz; /* фактический размер карты для копии в memmap */

        total_memory = 0;
        for (p = (unsigned char *)map, remain = sz; remain >= desc_size;
             p += desc_size, remain -= desc_size) {
            efi_memory_descriptor_t *d = (efi_memory_descriptor_t *)p;
            if (d->type == EFI_CONVENTIONAL_MEMORY ||
                d->type == EFI_LOADER_CODE || d->type == EFI_LOADER_DATA ||
                d->type == EFI_BOOT_SERVICES_CODE || d->type == EFI_BOOT_SERVICES_DATA)
                total_memory += d->number_of_pages * 0x1000ULL;
        }

        status = bs->exit_boot_services(image_handle, map_key);
        if (!EFI_ERROR(status))
            break;
        if (status != EFI_INVALID_PARAMETER)
            die("ExitBootServices failed", status);
        /* InvalidParameter: карта изменилась, пробуем ещё раз. */
    }
    dbg_char('X');

    /* Нормализованная карта памяти для физического аллокатора ядра
     * (TODO 1.2.1): mem_region_t[] по MEMMAP_ADDR. Usable — только
     * EFI_CONVENTIONAL_MEMORY; остальное (ACPI, GOP, рантайм, дыры)
     * ядро обязано считать занятым. Карта ещё валидна после EBS,
     * память identity-mapped, адреса линейные. */
    {
        mem_region_t *slots = (mem_region_t *)(efi_u64)MEMMAP_ADDR;
        unsigned char *p;
        efi_u64 remain;
        unsigned n = 0;

        for (p = (unsigned char *)map, remain = map_used; remain >= desc_size;
             p += desc_size, remain -= desc_size) {
            efi_memory_descriptor_t *d = (efi_memory_descriptor_t *)p;
            efi_u64 base = d->physical_start;
            efi_u64 len = d->number_of_pages * 0x1000ULL;

            if (n >= MEMMAP_MAX_ENTRIES)
                break;
            if (len == 0)
                continue;
            slots[n].base = base;
            slots[n].length = len;
            slots[n].type = (d->type == EFI_CONVENTIONAL_MEMORY) ?
                            MEM_REGION_USABLE : MEM_REGION_RESERVED;
            slots[n].reserved = 0;
            n++;
        }
        boot_info->memmap_addr = MEMMAP_ADDR;
        boot_info->memmap_count = n;
        boot_info->memmap_version = MEMMAP_VERSION;
    }

    /* Диапазон образа ядра — как на BIOS-пути (kernel_mem_start/end). */
    boot_info->kernel_mem_start = KERNEL_ADDR_PHYS;
    boot_info->kernel_mem_end =
        KERNEL_ADDR_PHYS + (efi_u32)((kernel_size + 0xFFFu) & ~0xFFFu);

    /* После ExitBootServices Boot Services недоступны: только прямая
     * работа с памятью. Если ядро читалось не по 0x10000 — копируем.
     * UEFI отображает память identity-mapped, адреса ещё линейные. */
    if (kernel_phys != KERNEL_ADDR_PHYS)
        memcpy_fwd((void *)(efi_u64)KERNEL_ADDR_PHYS,
                   (const void *)(efi_u64)kernel_phys, kernel_size);

    boot_info->total_memory = (efi_u32)total_memory;
    boot_info->total_memory_hi = (efi_u32)(total_memory >> 32);

    /* CPU по-прежнему в long mode; pm32.S остаётся в long mode. Не возвращается. */
    uefi_enter_pm32();
    die("uefi_enter_pm32 returned (impossible)", EFI_LOAD_ERROR);
    return EFI_LOAD_ERROR;
}
