#ifndef KERNEL_VBE_H
#define KERNEL_VBE_H

#include <stdint.h>
#include "boot/bootinfo.h"

/* Preferred target of the deferred BIOS/VBE switch (before shell). */
#define VBE_TARGET_WIDTH  1280u
#define VBE_TARGET_HEIGHT 1024u

/* Switch from VGA text mode to a VBE linear-framebuffer graphics mode.
 * info must be the boot_info at 0x5000; on success its fb fields are updated
 * and vga_init_framebuffer() is called. Returns 1 on success, 0 on failure. */
int vbe_enter_graphics(boot_info_t *info, unsigned width, unsigned height);

#endif
