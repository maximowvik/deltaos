#ifndef BOOT_BOOTINFO_H
#define BOOT_BOOTINFO_H

#include <stdint.h>

#define BOOTINFO_MAGIC 0x53724572
#define BOOTINFO_FIRMWARE_UNKNOWN 0u
#define BOOTINFO_FIRMWARE_BIOS    1u
#define BOOTINFO_FIRMWARE_UEFI    2u

/* Физический адрес, по которому загрузчик оставляет boot_info_t */
#define BOOT_INFO_ADDR 0x5000

/* Физический адрес, по которому загрузчик оставляет нормализованную карту
 * памяти (mem_region_t[memmap_count]) для физического аллокатора ядра
 * (TODO 1.2.1). Должно совпадать с MEMMAP_ADDR в boot/vbe.asm. */
#define MEMMAP_ADDR 0x6000u
#define MEMMAP_MAX_ENTRIES 128u
#define MEMMAP_VERSION 1u

/* Типы записей карты памяти (совместимы с E820 type 1 = usable). */
#define MEM_REGION_USABLE   1u /* обычная RAM, доступна аллокатору */
#define MEM_REGION_RESERVED 2u /* всё прочее: занято/ACPI/MMIO/дыры */

/* Нормализованная запись карты памяти: загрузчик переводит сюда E820
 * (BIOS) и UEFI memory map с полными 64-битными адресами. */
typedef struct mem_region {
    uint64_t base;
    uint64_t length;
    uint32_t type; /* MEM_REGION_* */
    uint32_t reserved;
} mem_region_t;

typedef struct fb_info {
    uint32_t addr;   /* линейный framebuffer (LFB), физический адрес */
    uint32_t width;  /* пикселей */
    uint32_t height; /* пикселей */
    uint32_t bpp;    /* бит на пиксель (8 = 256 цветов) */
    uint32_t pitch;  /* байт на строку */
} fb_info_t;

typedef struct boot_info {
    uint32_t magic;         /* BOOTINFO_MAGIC, иначе структура невалидна */
    uint32_t cmdline_ptr;
    uint32_t modules_count;
    uint32_t modules_addr;
    uint32_t num_cpu;
    uint32_t ebda_base;
    fb_info_t fb;           /* framebuffer; fb.addr == 0 => текстовый режим */
    uint32_t total_memory;
    uint32_t root_dev;
    uint32_t kernel_mem_start;
    uint32_t kernel_mem_end;
    uint32_t tables_phys;
    uint32_t rsdp_addr;
    uint32_t sdp_phys;
    /* Формат пикселя 32-битного framebuffer (UEFI GOP; для BIOS/VBE
     * bpp=8, поле не используется). Добавляется в хвост структуры,
     * чтобы не сдвигать офсеты полей VBE-пути в boot/vbe.asm. */
    uint32_t fb_format;
    /* Карта памяти для физического аллокатора (TODO 1.2.1): загрузчик
     * кладёт mem_region_t[memmap_count] по адресу MEMMAP_ADDR и заполняет
     * эти поля хвостом структуры (офсеты 76/80/84, sizeof = 88). */
    uint32_t memmap_addr;    /* MEMMAP_ADDR при валидной карте, иначе 0 */
    uint32_t memmap_count;   /* число записей mem_region_t */
    uint32_t memmap_version; /* MEMMAP_VERSION */
    uint32_t firmware;       /* BOOTINFO_FIRMWARE_* (offset 88) */
    uint32_t total_memory_hi;/* high 32 bits of usable RAM (offset 92) */
    uint32_t fb_addr_hi;     /* high 32 bits of framebuffer base (offset 96) */
    /* Полный образ загрузочного ISO, прочитанный загрузчиком через
     * прошивку (INT13h/EFI BlockIO) в память. Нужен при загрузке через
     * Ventoy/GRUB, где ядро не видит виртуальный CD как ATAPI/AHCI.
     * 0 в ramdisk_addr_lo означает отсутствие RAM-диска. */
    uint32_t ramdisk_addr_lo;/* physical address, low 32 bits (offset 100) */
    uint32_t ramdisk_addr_hi;/* physical address, high 32 bits (offset 104) */
    uint32_t ramdisk_size;   /* bytes (offset 108) */
} boot_info_t;               /* sizeof = 112 */

/* Значения fb_format: dword пикселя в линейном framebuffer */
#define FB_FORMAT_BGR 0u /* 0x00RRGGBB (память: B,G,R — GOP PixelBlueGreenRedReserved) */
#define FB_FORMAT_RGB 1u /* 0x00BBGGRR (память: R,G,B — GOP PixelRedGreenBlueReserved) */

/* boot_info.root_dev: загрузочный носитель, чтобы ядро выбрало правильный
 * том по умолчанию даже при наличии других дисков. Младший байт — вид
 * носителя (BOOT_ROOT_*), старшие — номер привода BIOS/UEFI (0, если
 * неизвестен). */
#define BOOT_ROOT_UNKNOWN 0u
#define BOOT_ROOT_KIND_MASK 0xFFu
#define BOOT_ROOT_FLOPPY 1u
#define BOOT_ROOT_HDD 2u
#define BOOT_ROOT_CD 3u
#define BOOT_ROOT_MAKE(kind, number) \
    (((uint32_t)(kind) & BOOT_ROOT_KIND_MASK) | ((uint32_t)(number) << 8))
#define BOOT_ROOT_KIND(root) ((uint32_t)(root) & BOOT_ROOT_KIND_MASK)
#define BOOT_ROOT_NUMBER(root) ((uint32_t)(root) >> 8)

#endif /* BOOT_BOOTINFO_H */
