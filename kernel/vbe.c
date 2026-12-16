/* kernel/vbe.c — deferred VBE mode switch before launching the shell.
 *
 * The BIOS bootloader leaves VGA text mode 80x25 active so early kernel
 * init output stays readable. Right before shell/user programs are loaded,
 * this module executes a copied real-mode trampoline which calls VBE BIOS
 * (int 10h) to select a 1024x748 or 1024x768 LFB mode (32 bpp preferred,
 * 8 bpp fallback), then returns to protected mode with paging/GDT/IDT restored.
 */

#include "vbe.h"
#include "drivers/video/vga.h"
#include "printk.h"
#include <stdint.h>
#include <stddef.h>

#define VBE_TRAMP_ADDR 0x1000u
#define VBE_DATA_ADDR  0x1A00u
#define VBE_TRAMP_MAX  0x1000u

typedef struct __attribute__((packed)) {
    uint16_t req_width;
    uint16_t req_height;
    uint16_t status;
    uint16_t mode;
    uint16_t width;
    uint16_t height;
    uint16_t bpp;
    uint16_t pitch;
    uint32_t fb_addr;
} vbe_data_t;

extern const unsigned char _binary_vbe_tramp_bin_start[];
extern const unsigned char _binary_vbe_tramp_bin_end[];

static int g_tramp_ready;

static int vbe_prepare_trampoline(void)
{
    const unsigned char *src = _binary_vbe_tramp_bin_start;
    size_t size = (size_t)(_binary_vbe_tramp_bin_end - src);
    volatile unsigned char *dst = (volatile unsigned char *)(uintptr_t)VBE_TRAMP_ADDR;
    size_t i;

    if (size == 0 || size > VBE_TRAMP_MAX)
        return 0;
    for (i = 0; i < size; i++)
        dst[i] = src[i];
    g_tramp_ready = 1;
    return 1;
}

static int vbe_call_bios(unsigned width, unsigned height)
{
    volatile vbe_data_t *data = (volatile vbe_data_t *)(uintptr_t)VBE_DATA_ADDR;
    void (*tramp)(void) = (void (*)(void))(uintptr_t)VBE_TRAMP_ADDR;

    if (!g_tramp_ready && !vbe_prepare_trampoline())
        return 0;
    if (width == 0 || height == 0 || width > 4096 || height > 4096)
        return 0;

    data->req_width = (uint16_t)width;
    data->req_height = (uint16_t)height;
    data->status = 0;
    data->mode = 0;
    data->width = 0;
    data->height = 0;
    data->bpp = 0;
    data->pitch = 0;
    data->fb_addr = 0;

    tramp();

    if (data->status != 1 || data->fb_addr == 0 ||
        data->width == 0 || data->height == 0 || data->pitch == 0)
        return 0;
    if (data->bpp != 8 && data->bpp != 32)
        return 0;
    return 1;
}

int vbe_enter_graphics(boot_info_t *info, unsigned width, unsigned height)
{
    volatile vbe_data_t *data = (volatile vbe_data_t *)(uintptr_t)VBE_DATA_ADDR;
    unsigned w, h, bpp, pitch;
    uint32_t fb_addr;

    if (!info)
        return 0;
    if (info->fb.addr != 0 && info->fb.width != 0 && info->fb.height != 0)
        return 1;

    if (!vbe_call_bios(width, height))
        return 0;

    w = data->width;
    h = data->height;
    bpp = data->bpp;
    pitch = data->pitch;
    fb_addr = data->fb_addr;

    if (w == 0 || h == 0 || fb_addr == 0 ||
        (bpp != 8 && bpp != 32) || pitch < w * (bpp / 8))
        return 0;

    info->fb.addr = fb_addr;
    info->fb_addr_hi = 0;
    info->fb.width = w;
    info->fb.height = h;
    info->fb.bpp = bpp;
    info->fb.pitch = pitch;
    info->fb_format = (bpp == 32) ? FB_FORMAT_BGR : 0u;

    vga_init_framebuffer((unsigned long long)fb_addr, pitch, w, h, bpp, info->fb_format);
    klog_print(KLOG_INFO, "[video] VBE mode %u set: %ux%ux%u pitch=%u\n",
               (unsigned)data->mode, w, h, bpp, pitch);
    return 1;
}
