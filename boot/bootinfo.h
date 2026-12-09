#ifndef BOOT_BOOTINFO_H
#define BOOT_BOOTINFO_H

#include <stdint.h>

#define BOOTINFO_MAGIC 0x53724572

/* Физический адрес, по которому загрузчик оставляет boot_info_t */
#define BOOT_INFO_ADDR 0x5000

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
} boot_info_t;

#endif /* BOOT_BOOTINFO_H */
