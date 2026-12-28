#include "syscall_internal.h"
#include "cache.h"
#include "shutdown.h"

int syscall_drv_dispatch(uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid, int drv_id, struct syscall_regs *regs, uint64_t *ret_io)
{
    uint64_t ret = *ret_io;
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    (void)cur_pid; (void)drv_id; (void)regs;
    switch (nr) {
    case SYS_DELTA_DRIVER_LOAD: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)driver_load(path);
        break;
    }
    case SYS_DELTA_DRIVER_UNLOAD:
        ret = driver_unload((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_USERDRV_REGISTER: {
        char name[128], version[128], path[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            copy_user_string(version, sizeof(version), (uintptr_t)a2) < 0 ||
            copy_user_string(path, sizeof(path), (uintptr_t)a3) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)usrdrv_register(name, version, path,
                                        (unsigned)a4, (unsigned)a5);
        break;
    }
    case SYS_USERDRV_LOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)usrdrv_load(name, (unsigned)a2);
        break;
    }
    case SYS_USERDRV_UNLOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = usrdrv_unload(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_USERDRV_INFO: {
        char name[128];
        struct sys_userdrv_info *out =
            (struct sys_userdrv_info *)(uintptr_t)a2;
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            !out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = 0;
            break;
        }
        ret = (uint32_t)usrdrv_info(name, out);
        break;
    }
    case SYS_LXMOD_REGISTER: {
        const struct sys_lxmod_desc *in =
            (const struct sys_lxmod_desc *)(uintptr_t)a1;
        if (!in || !is_user_ptr_valid(in, sizeof(*in))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)lcompat_register_module(in);
        break;
    }
    case SYS_LXMOD_LOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = lcompat_load_module(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_LXMOD_UNLOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = lcompat_unload_module(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_LXMOD_INFO: {
        char name[128];
        struct sys_lxmod_info *out =
            (struct sys_lxmod_info *)(uintptr_t)a2;
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            !out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = 0;
            break;
        }
        ret = (uint32_t)lcompat_module_info(name, out);
        break;
    }
    case SYS_DRV_PCI_FIND:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_drv_pci_find((unsigned)a1, (unsigned)a2);
        break;
    case SYS_DRV_PCI_FIND_CLASS:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_drv_pci_find_class((unsigned)a1, (unsigned)a2);
        break;
    case SYS_DRV_PKG_COUNT:
        ret = (uint32_t)driverpkg_count();
        break;
    case SYS_DRV_PKG_INFO: {
        struct sys_drv_pkg_info *out =
            (struct sys_drv_pkg_info *)(uintptr_t)a2;
        driverpkg_info_t info;
        if (!out || !is_user_ptr_writable(out, sizeof(*out)) ||
            !driverpkg_info_at((unsigned)a1, &info)) {
            ret = 0;
            break;
        }
        sys_memzero(out, sizeof(*out));
        {
            unsigned k = 0;
            while (info.name[k] && k + 1u < sizeof(out->name)) {
                out->name[k] = info.name[k]; k++;
            }
            out->name[k] = '\0';
            k = 0;
            while (info.version[k] && k + 1u < sizeof(out->version)) {
                out->version[k] = info.version[k]; k++;
            }
            out->version[k] = '\0';
            k = 0;
            while (info.path[k] && k + 1u < sizeof(out->path)) {
                out->path[k] = info.path[k]; k++;
            }
            out->path[k] = '\0';
            k = 0;
            while (info.binary[k] && k + 1u < sizeof(out->binary)) {
                out->binary[k] = info.binary[k]; k++;
            }
            out->binary[k] = '\0';
        }
        out->driver_type = info.driver_type;
        out->max_restarts = info.max_restarts;
        out->has_conf = info.has_conf;
        out->state = info.state;
        out->pid = info.pid;
        out->dep_count = info.dep_count <= SYS_DRV_PKG_DEPS_MAX
                             ? info.dep_count : SYS_DRV_PKG_DEPS_MAX;
        {
            unsigned di;
            for (di = 0; di < out->dep_count; di++) {
                unsigned k = 0;
                while (info.deps[di][k] &&
                       k + 1u < SYS_DRV_PKG_DEP_NAME_MAX) {
                    out->deps[di][k] = info.deps[di][k];
                    k++;
                }
                out->deps[di][k] = '\0';
            }
        }
        ret = 1;
        break;
    }
    case SYS_DRV_PKG_LOAD: {
        char name[32];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = driverpkg_load_by_name(name, (int)(a2 & 1u)) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRV_PKG_UNLOAD: {
        char name[32];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = driverpkg_unload_by_name(name) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRV_PKG_RESTART: {
        char name[32];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = driverpkg_restart_by_name(name) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_HW_MATCH: {
        char spec[64];
        if (copy_user_string(spec, sizeof(spec), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_hw_match(spec);
        break;
    }
    case SYS_DRV_PCI_READ:
        if (drv_id <= 0 || !sys_drv_pci_valid((unsigned)a1, (unsigned)a2)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)pci_config_read32(((unsigned)a1 >> 16) & 0xFFu,
                                          ((unsigned)a1 >> 8) & 0x1Fu,
                                          (unsigned)a1 & 0x07u,
                                          (unsigned)a2);
        break;
    case SYS_DRV_PCI_WRITE:
        if (drv_id <= 0 || !sys_drv_pci_valid((unsigned)a1, (unsigned)a2)) {
            ret = (uint32_t)-1;
            break;
        }
        pci_config_write32(((unsigned)a1 >> 16) & 0xFFu,
                           ((unsigned)a1 >> 8) & 0x1Fu,
                           (unsigned)a1 & 0x07u, (unsigned)a2, (uint32_t)a3);
        ret = 0;
        break;
    case SYS_DRV_IO_READ:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = sys_drv_io_read((unsigned)a1, (unsigned)a2);
        break;
    case SYS_DRV_IO_WRITE:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = sys_drv_io_write((unsigned)a1, (unsigned)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRV_MMIO_MAP: {
        uint64_t phys;
        uint32_t virt = 0;
        if (drv_id <= 0) {
            ret = 0;
            break;
        }
        phys = (uint64_t)(uint32_t)a1 | ((uint64_t)(uint32_t)a2 << 32);
        ret = proc_user_map_phys_current(phys, (uint32_t)a3, &virt) == 0
                  ? virt : 0u;
        break;
    }
    case SYS_DRV_MAP_WB: {
        uint64_t phys;
        uint32_t virt = 0;
        if (drv_id <= 0) {
            ret = 0;
            break;
        }
        phys = (uint64_t)(uint32_t)a1 | ((uint64_t)(uint32_t)a2 << 32);
        /* VRAM/FB в эмуляторе — обычная RAM: WB-маппинг (кэшируемый)
         * ускоряет попиксельные и строчные операции драйвера. MMIO-регистры
         * остаются на SYS_DRV_MMIO_MAP с PCD|PWT. */
        ret = proc_user_map_fb_current(phys, (uint32_t)a3, &virt) == 0
                  ? virt : 0u;
        break;
    }
    case SYS_DRV_DMA_ALLOC: {
        uint32_t virt = 0;
        uint64_t phys = 0;
        if (drv_id <= 0 || !a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(uint32_t))) {
            ret = 0;
            break;
        }
        if (proc_user_dma_alloc_current((uint32_t)a1, &virt, &phys) != 0 ||
            phys > 0xFFFFFFFFULL) {
            ret = 0;
            break;
        }
        {
            uint32_t phys32 = (uint32_t)phys;
            if (copy_to_user((uintptr_t)a2, &phys32, sizeof(phys32)) != 0) {
                ret = 0;
                break;
            }
        }
        ret = virt;
        break;
    }
    case SYS_DRV_SHM_PHYS: {
        uint32_t size = 0, pages = 0, max_pages = (uint32_t)a5;
        uint32_t i, ok = 1;
        uint64_t *phys = 0;
        if (drv_id <= 0 || a1 == 0u ||
            !a2 || !is_user_ptr_writable((void *)(uintptr_t)a2,
                                         sizeof(uint32_t)) ||
            !a3 || !is_user_ptr_writable((void *)(uintptr_t)a3,
                                         sizeof(uint32_t)) ||
            max_pages > IPC_SHM_MAX_PAGES ||
            (max_pages > 0u &&
             (!a4 || !is_user_ptr_writable((void *)(uintptr_t)a4,
                                           max_pages * (uint32_t)sizeof(uint32_t))))) {
            ret = (uint32_t)-1;
            break;
        }
        if (ipc_shm_get_info((int)a1, &size, &pages, 0) != 0 ||
            pages == 0u || (max_pages > 0u && pages > max_pages)) {
            ret = (uint32_t)-1;
            break;
        }
        if (max_pages > 0u) {
            phys = (uint64_t *)kmalloc(pages * (uint32_t)sizeof(uint64_t));
            if (!phys ||
                ipc_shm_get_info((int)a1, &size, &pages, phys) != 0) {
                if (phys) kfree(phys);
                ret = (uint32_t)-1;
                break;
            }
            for (i = 0u; i < pages; i++) {
                uint32_t p32 = (uint32_t)phys[i];
                if (phys[i] > 0xFFFFFFFFULL ||
                    copy_to_user((uintptr_t)a4 +
                                     i * (uint32_t)sizeof(uint32_t),
                                 &p32, (uint32_t)sizeof(uint32_t)) != 0) {
                    ok = 0u;
                    break;
                }
            }
            kfree(phys);
            if (!ok) {
                ret = (uint32_t)-1;
                break;
            }
        }
        (void)copy_to_user((uintptr_t)a2, &size, (uint32_t)sizeof(size));
        (void)copy_to_user((uintptr_t)a3, &pages, (uint32_t)sizeof(pages));
        ret = pages;
        break;
    }
    case SYS_DRV_FB_GET: {
        struct sys_drv_fb_info *out = (struct sys_drv_fb_info *)(uintptr_t)a1;
        boot_info_t *bi = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
        if (drv_id <= 0 || !out ||
            !is_user_ptr_writable(out, sizeof(*out))) {
            ret = 0;
            break;
        }
        if (!drm_lease_check(cur_pid) && !usrdrv_is_display_pid(cur_pid)) {
            drm_lease_trace("deny_fb_get", cur_pid, 0);
            ret = 0;
            break;
        }
        sys_memzero(out, sizeof(*out));
        if (bi->magic == BOOTINFO_MAGIC && bi->fb.width != 0 &&
            bi->fb.height != 0 && bi->fb.pitch != 0 &&
            (bi->fb.addr != 0 || bi->fb_addr_hi != 0)) {
            out->addr_lo = bi->fb.addr;
            out->addr_hi = bi->fb_addr_hi;
            out->pitch = bi->fb.pitch;
            out->width = bi->fb.width;
            out->height = bi->fb.height;
            out->bpp = bi->fb.bpp;
            out->format = bi->fb_format;
            ret = 1;
        } else {
            ret = 0;
        }
        break;
    }
    case SYS_DRV_FB_SET: {
        const struct sys_drv_fb_info *in =
            (const struct sys_drv_fb_info *)(uintptr_t)a1;
        boot_info_t *bi = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
        uint64_t addr;
        if (drv_id <= 0 || !in ||
            !is_user_ptr_valid(in, sizeof(*in)) ||
            in->width < 320u || in->width > 4096u ||
            in->height < 200u || in->height > 2160u ||
            (in->bpp != 8u && in->bpp != 32u) || in->pitch == 0 ||
            in->pitch < in->width * (in->bpp / 8u) ||
            in->format > 1u ||
            (in->addr_lo == 0 && in->addr_hi == 0)) {
            ret = (uint32_t)-1;
            break;
        }
        if (!drm_lease_check(cur_pid) && !usrdrv_is_display_pid(cur_pid)) {
            drm_lease_trace("deny_fb_set", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        addr = (uint64_t)in->addr_lo | ((uint64_t)in->addr_hi << 32);
        if (addr == 0) {
            ret = (uint32_t)-1;
            break;
        }
        vga_init_framebuffer(addr, in->pitch, in->width, in->height,
                             in->bpp, in->format);
        if (bi->magic == BOOTINFO_MAGIC) {
            bi->fb.addr = in->addr_lo;
            bi->fb_addr_hi = in->addr_hi;
            bi->fb.pitch = in->pitch;
            bi->fb.width = in->width;
            bi->fb.height = in->height;
            bi->fb.bpp = in->bpp;
            bi->fb_format = in->format;
        }
        cache_set_framebuffer(addr, (uint64_t)in->pitch * in->height);
        ret = 0;
        break;
    }
    case SYS_DRV_USB_CLAIM:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)usb_external_claim_hcd_kind((unsigned)a1);
        break;
    case SYS_DRV_USB_DEVICE_ADD:
        if (drv_id <= 0) {
            ret = 0;
            break;
        }
        ret = (uint32_t)usb_external_add_device(
            (unsigned)a1,
            (unsigned)((a2 >> 16) & 0xFFFFu),
            (unsigned)(a2 & 0xFFFFu),
            (unsigned)((a3 >> 16) & 0xFFu),
            (unsigned)((a3 >> 8) & 0xFFu),
            (unsigned)(a3 & 0xFFu));
        break;
    case SYS_DRV_USB_KEY_EVENT:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        keyboard_inject_key((int)a1, (unsigned)a2);
        usb_external_note_key();
        ret = 0;
        break;
    case SYS_KEY_INJECT:
        if ((int)a1 <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        keyboard_inject_key((int)a1, (unsigned)a2);
        ret = 0;
        break;
    case SYS_DRV_USB_REPORT:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        usb_external_note_report();
        ret = 0;
        break;
    case SYS_DRV_BLOCK_REGISTER: {
        char model[64];
        int kind;
        if (drv_id <= 0 || !a3 ||
            copy_user_string(model, sizeof(model), (uintptr_t)a3) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        kind = (int)a1 == 0 ? BLOCK_KIND_ATAPI : BLOCK_KIND_SATA;
        ret = (uint32_t)block_register_external(proc_current_pid(), kind,
                                                (uint32_t)a2, model,
                                                (int)a4);
        break;
    }
    case SYS_DRV_BLOCK_UNREGISTER:
        if (drv_id <= 0)
            ret = (uint32_t)-1;
        else
            ret = block_unregister_external((int)a1) == 0 ? 0u
                                                          : (uint32_t)-1;
        break;
    case SYS_DRV_BLOCK_MEDIA:
        if (drv_id <= 0 ||
            block_set_external_media((int)a1, (uint32_t)a2) != 0) {
            ret = (uint32_t)-1;
        } else {
            fs_invalidate_drive((unsigned)a1);
            ret = 0u;
        }
        break;
    case SYS_DRV_USB_DEV_COUNT:
        ret = (uint32_t)usb_device_count();
        break;
    case SYS_DRV_USB_DEV_INFO: {
        struct sys_usb_dev_info out;
        usb_device_info_t dev;
        if (!a2 || !is_user_ptr_writable((void *)(uintptr_t)a2,
                                         sizeof(out))) {
            ret = 0;
            break;
        }
        {
            unsigned char *p = (unsigned char *)&out;
            for (unsigned i = 0; i < sizeof(out); i++)
                p[i] = 0;
        }
        if (!usb_device_get((int)a1, &dev)) {
            ret = 0;
            break;
        }
        out.addr = dev.addr;
        out.vendor = dev.vendor;
        out.product = dev.product;
        out.interface_class = dev.interface_class;
        out.interface_subclass = dev.interface_subclass;
        out.interface_protocol = dev.interface_protocol;
        out.kind = dev.kind;
        out.low_speed = dev.low_speed;
        out.maxp0 = dev.maxp0;
        out.interface_num = dev.interface_num;
        out.ep_bulk_in = dev.ep_bulk_in;
        out.ep_bulk_out = dev.ep_bulk_out;
        out.bulk_in_maxp = dev.bulk_in_maxp;
        out.bulk_out_maxp = dev.bulk_out_maxp;
        out.ep_intr_in = dev.ep_intr_in;
        out.intr_in_maxp = dev.intr_in_maxp;
        out.ep_iso_out = dev.ep_iso_out;
        out.iso_out_maxp = dev.iso_out_maxp;
        out.reserved[0] = dev.hcd;
        out.reserved[1] = dev.speed;
        out.device_class = dev.device_class;
        out.bcd_device = dev.bcd_device;
        out.root_hub = dev.root_hub;
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRV_USB_DEVICE_ADD2: {
        struct sys_usb_dev_info info;
        if (drv_id <= 0 || !a1 ||
            copy_from_user(&info, (uintptr_t)a1, sizeof(info)) != 0) {
            ret = 0;
            break;
        }
        ret = (uint32_t)usb_external_add_device2(&info);
        break;
    }
    case SYS_DRV_USB_XFER: {
        struct sys_usb_xfer req;
        uint32_t actual = 0;
        if (drv_id <= 0 || !a1 ||
            copy_from_user(&req, (uintptr_t)a1, sizeof(req)) != 0 ||
            req.data_len > 16384u ||
            (req.data_len && req.data_phys == 0)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = usb_bridge_xfer(&req, &actual) == 0
                  ? (uint32_t)actual : (uint32_t)-1;
        break;
    }
    case SYS_DRV_USB_MOUSE_EVENT:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        input_usb_mouse_event((int)(int32_t)a1, (int)(int32_t)a2,
                              (unsigned)a3, (int)(int32_t)a4);
        usb_external_note_report();
        ret = 0;
        break;
    case SYS_DRV_USB_MOUSE_ABS_EVENT:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        input_usb_mouse_abs_event((int)(int32_t)a1, (int)(int32_t)a2,
                                  (unsigned)a3, (int)(int32_t)a4);
        usb_external_note_report();
        ret = 0;
        break;
    case SYS_DRV_BLOCK_READ: {
        uint8_t sec[BLOCK_SECTOR_SIZE];
        if (drv_id <= 0 || !a3 ||
            !is_user_ptr_writable((void *)(uintptr_t)a3, sizeof(sec))) {
            ret = 0;
            break;
        }
        if (!block_read((unsigned)a1, (uint32_t)a2, sec)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a3, sec, sizeof(sec)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRV_BLOCK_WRITE: {
        uint8_t sec[BLOCK_SECTOR_SIZE];
        if (drv_id <= 0 || !a3 ||
            copy_from_user(sec, (uintptr_t)a3, sizeof(sec)) != 0) {
            ret = 0;
            break;
        }
        ret = block_write((unsigned)a1, (uint32_t)a2, sec) ? 1u : 0u;
        break;
    }
    case SYS_INPUT_DEV_COUNT:
        ret = (uint32_t)input_device_count();
        break;
    case SYS_INPUT_DEV_INFO: {
        struct sys_input_dev_info *out =
            (struct sys_input_dev_info *)(uintptr_t)a2;
        if (!out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)input_device_info((unsigned)a1, out);
        break;
    }
    case SYS_INPUT_READ: {
        struct sys_input_event *buf =
            (struct sys_input_event *)(uintptr_t)a2;
        uint32_t max = (uint32_t)a3;
        uint64_t bytes;
        if (!buf || max == 0 || max > 256u) {
            ret = (uint32_t)-1;
            break;
        }
        bytes = (uint64_t)max * sizeof(*buf);
        if (bytes > 0xFFFFFFFFu ||
            !is_user_ptr_writable(buf, (uint32_t)bytes)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)input_read((unsigned)a1, buf, max);
        break;
    }
    case SYS_INPUT_INJECT: {
        if ((uint64_t)a1 >= INPUT_MAX_DEVICES || a2 > 0xFFFFu ||
            a3 > 0xFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        ret = input_inject((unsigned)a1, (uint32_t)a2, (uint32_t)a3,
                           (int32_t)(uint32_t)a4) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_INPUT_DEV_CREATE: {
        char name[INPUT_DEV_NAME_MAX];
        if (a1 && copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (!a1)
            name[0] = '\0';
        {
            int idx = input_device_create(name, (uint32_t)a2, (uint32_t)a3);
            ret = idx >= 0 ? (uint32_t)idx : (uint32_t)-1;
        }
        break;
    }
    case SYS_INPUT_DEV_DESTROY:
        ret = input_device_destroy((unsigned)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DRV_ACPI_CLAIM: {
        struct sys_acpi_state st;
        if (drv_id <= 0 || !a1 ||
            copy_from_user(&st, (uintptr_t)a1, sizeof(st)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = acpi_external_claim(&st) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRV_ACPI_NOTIFY:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = acpi_external_notify((unsigned)a1, (uint32_t)a2,
                                   (uint32_t)a3) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DRV_NET_REGISTER: {
        char name[LINUXK_TYPE_NAME_MAX];
        uint8_t mac[6];
        if (drv_id <= 0 || !a1 ||
            copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            !a2 || copy_from_user(mac, (uintptr_t)a2, sizeof(mac)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)linuxk_netdev_external_register(
            name, mac, (uint32_t)a3, cur_pid);
        break;
    }
    case SYS_DRV_NET_UNREGISTER:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = linuxk_netdev_external_unregister((int)a1, cur_pid) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRV_NET_TX_POP: {
        uint8_t tmp[LINUXK_NET_MAX_PACKET];
        int n;
        if (drv_id <= 0 || !a2 || a3 == 0 ||
            a3 > LINUXK_NET_MAX_PACKET ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, (uint32_t)a3)) {
            ret = (uint32_t)-1;
            break;
        }
        n = linuxk_netdev_external_tx_pop((int)a1, cur_pid, tmp,
                                          (uint32_t)a3);
        if (n > 0 &&
            copy_to_user((uintptr_t)a2, tmp, (uint32_t)n) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)n;
        break;
    }
    case SYS_DRV_NET_RX_PUSH: {
        uint8_t tmp[LINUXK_NET_MAX_PACKET];
        if (drv_id <= 0 || !a2 || a3 == 0 ||
            a3 > LINUXK_NET_MAX_PACKET ||
            !is_user_ptr_valid((const void *)(uintptr_t)a2, (uint32_t)a3) ||
            copy_from_user(tmp, (uintptr_t)a2, (uint32_t)a3) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = linuxk_netdev_external_rx_push((int)a1, cur_pid, tmp,
                                             (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_POWER:
        if (a1 == 0u)
            kernel_poweroff();
        else if (a1 == 1u)
            kernel_reboot();
        ret = (a1 == 0u || a1 == 1u) ? 0u : (uint32_t)-1;
        break;
    case SYS_DRV_DISPLAY_EVENT: {
        uint32_t w = (uint32_t)a1;
        uint32_t h = (uint32_t)a2;
        uint32_t bpp = (uint32_t)a3;
        if (drv_id <= 0 || !usrdrv_is_display_pid(cur_pid) ||
            w < 320u || w > 8192u || h < 200u || h > 4320u ||
            (bpp != 0u && bpp != 32u)) {
            ret = (uint32_t)-1;
            break;
        }
        driver_event_emit("display", DRIVER_EVENT_DISPLAY_CHANGE,
                          (w << 16) | (h & 0xFFFFu),
                          bpp ? (int)bpp : 32);
        ret = 0u;
        break;
    }
    case SYS_DRV_DRM_FLIP_DONE: {
        uint32_t fence = (uint32_t)a1;
        uint32_t gen = (uint32_t)a2;
        if (drv_id <= 0 || !usrdrv_is_display_pid(cur_pid) ||
            fence == 0u) {
            ret = (uint32_t)-1;
            break;
        }
        if (drm_fence_signal(fence, gen) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        driver_event_emit("display", DRIVER_EVENT_FRAME_DONE,
                          fence, (int)fence);
        ret = 0u;
        break;
    }
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
