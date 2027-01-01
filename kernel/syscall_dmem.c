/* kernel/syscall_dmem.c — syscall SYS_DELTA_MEM и backend реестра
 * DeltaMemObject поверх ipc_shm и DRM/KMS FB (TODO 10.1.2). */
#include "syscall_internal.h"
#include "delta_mem.h"
#include "drm.h"
#include "drm_lease.h"

static int k_shm_create(uint32_t size, uint32_t *shm_id, uint32_t *pages)
{
    int sid;
    uint32_t sz = 0, p = 0;
    if (!shm_id || !pages || size == 0u)
        return -1;
    sid = ipc_shm_create(0u, size);
    if (sid <= 0)
        return -1;
    if (ipc_shm_get_info(sid, &sz, &p, 0) != 0 || p == 0u) {
        (void)ipc_shm_destroy(sid);
        return -1;
    }
    *shm_id = (uint32_t)sid;
    *pages = p;
    return 0;
}

static int k_shm_destroy(uint32_t shm_id)
{
    return ipc_shm_destroy((int)shm_id) == 0 ? 0 : -1;
}

static int k_shm_info(uint32_t shm_id, uint32_t *size, uint32_t *pages)
{
    if (!size || !pages)
        return -1;
    return ipc_shm_get_info((int)shm_id, size, pages, 0) == 0 ? 0 : -1;
}

static int k_shm_map(uint32_t shm_id, int32_t pid, uint32_t *virt,
                     uint32_t *pages)
{
    uint64_t *phys = 0;
    uint32_t size = 0, p = 0, v = 0;
    if (!virt || !pages || pid <= 0)
        return -1;
    if (ipc_shm_get_info((int)shm_id, &size, &p, 0) != 0 ||
        p == 0u || p > IPC_SHM_MAX_PAGES)
        return -1;
    phys = (uint64_t *)kmalloc(p * (uint32_t)sizeof(uint64_t));
    if (!phys)
        return -1;
    if (ipc_shm_get_info((int)shm_id, &size, &p, phys) != 0 ||
        proc_user_map_shared(pid, phys, p, &v) != 0) {
        kfree(phys);
        return -1;
    }
    kfree(phys);
    if (ipc_shm_add_attach((int)shm_id, pid, v) != 0) {
        (void)proc_user_unmap_shared(pid, v, p);
        return -1;
    }
    *virt = v;
    *pages = p;
    return 0;
}

static int k_shm_unmap(uint32_t shm_id, int32_t pid, uint32_t virt,
                       uint32_t pages)
{
    int rc = 0;
    (void)shm_id;
    if (!virt || !pages || pid <= 0)
        return -1;
    (void)ipc_shm_remove_attach(pid, virt, 0, 0);
    if (proc_user_unmap_shared(pid, virt, pages) != 0)
        rc = -1;
    return rc;
}

static int k_fb_create(uint32_t width, uint32_t height, uint32_t format,
                       uint32_t flags, uint32_t *fb_id, uint32_t *pitch,
                       uint32_t *size)
{
    struct sys_drm_fb_req req;
    struct sys_drm_fb_info fi;
    uint32_t id = 0;
    if (!fb_id || !pitch || !size || width == 0u || height == 0u)
        return -1;
    req.width = width;
    req.height = height;
    req.bpp = 32u;
    req.format = format;
    req.flags = flags;
    if (drm_kms_fb_create(0u, &req, &id) != 0)
        return -1;
    if (drm_kms_fb_info(0u, id, &fi) != 1) {
        (void)drm_kms_fb_destroy(0u, id);
        return -1;
    }
    *fb_id = id;
    *pitch = fi.pitch;
    *size = fi.size;
    return 0;
}

static int k_fb_destroy(uint32_t fb_id)
{
    return drm_kms_fb_destroy(0u, fb_id) == 0 ? 0 : -1;
}

static int k_fb_map(uint32_t fb_id, int32_t pid, uint32_t *virt,
                    uint32_t *pages)
{
    struct sys_drm_fb_info fi;
    uint32_t v = 0;
    if (!virt || !pages || pid <= 0 || pid != proc_current_pid())
        return -1;
    if (drm_kms_fb_map(0u, fb_id, &v) != 0)
        return -1;
    if (drm_kms_fb_info(0u, fb_id, &fi) != 1 || fi.size == 0u) {
        (void)drm_kms_fb_unmap(0u, fb_id, v);
        return -1;
    }
    *virt = v;
    *pages = (fi.size + 4095u) / 4096u;
    return 0;
}

static int k_fb_unmap(uint32_t fb_id, int32_t pid, uint32_t virt,
                      uint32_t pages)
{
    if (!virt || pid <= 0)
        return -1;
    if (pid == proc_current_pid())
        return drm_kms_fb_unmap(0u, fb_id, virt) == 0 ? 0 : -1;
    /* Чужой процесс (например, владелец объекта завершился): снимаем
     * только пользовательское отображение; отложенную трассировку
     * освободит drm_map_release_pid при выходе процесса. */
    return proc_user_unmap_shared(pid, virt, pages) == 0 ? 0 : -1;
}

static int k_lease_check(int32_t pid)
{
    return drm_lease_check(pid) ? 1 : 0;
}

static void k_zero_bytes(void *ptr, uint32_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    while (len--)
        *p++ = 0;
}

static int k_shm_zero(uint32_t shm_id, uint32_t size)
{
    uint64_t *phys;
    uint32_t sz = 0u, p = 0u, i;
    if (size == 0u)
        return 0;
    if (ipc_shm_get_info((int)shm_id, &sz, &p, 0) != 0 || p == 0u)
        return -1;
    phys = (uint64_t *)kmalloc(p * (uint32_t)sizeof(uint64_t));
    if (!phys)
        return -1;
    if (ipc_shm_get_info((int)shm_id, &sz, &p, phys) != 0) {
        kfree(phys);
        return -1;
    }
    /* Ядро работает с identity-картой физической RAM: новые страницы
     * shm содержали бы чужие данные, поэтому обнуляем их целиком. */
    for (i = 0u; i < p; i++)
        k_zero_bytes((void *)(uintptr_t)phys[i], 4096u);
    kfree(phys);
    return 0;
}

static int k_fb_zero(uint32_t fb_id, uint32_t size)
{
    /* VRAM обнуляется драйвером drm-kms при FB_CREATE. */
    (void)fb_id;
    (void)size;
    return 0;
}

static const delta_mem_backend_t g_kernel_backend = {
    k_shm_create, k_shm_destroy, k_shm_info, k_shm_map, k_shm_unmap,
    k_fb_create, k_fb_destroy, k_fb_map, k_fb_unmap, k_lease_check,
    k_shm_zero, k_fb_zero
};

static int dmem_kernel_ready(void)
{
    return delta_mem_registry_init(&g_kernel_backend) == 0;
}

int syscall_dmem_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                          uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                          int drv_id, struct syscall_regs *regs,
                          uint64_t *ret_io)
{
    delta_mem_call_t call;
    uint32_t hdr[2];
    uint64_t ret = *ret_io;
    (void)a2; (void)a3; (void)a4; (void)a5;
    (void)drv_id; (void)regs;

    if (nr != SYS_DELTA_MEM)
        return 0;
    if (!dmem_kernel_ready()) {
        *ret_io = (uint32_t)DMEM_ERR_NO_RES;
        return 1;
    }
    if (!a1 || !is_user_ptr_valid((const void *)(uintptr_t)a1, 8u) ||
        !is_user_ptr_writable((void *)(uintptr_t)a1,
                              (uint32_t)sizeof(delta_mem_call_t))) {
        *ret_io = (uint32_t)DMEM_ERR_INVALID;
        return 1;
    }
    if (copy_from_user(hdr, (uintptr_t)a1, 8u) != 0 ||
        hdr[0] != DMEM_SYSCALL_VERSION || hdr[1] != sizeof(delta_mem_call_t)) {
        *ret_io = (uint32_t)DMEM_ERR_INVALID;
        return 1;
    }
    if (copy_from_user(&call, (uintptr_t)a1, (uint32_t)sizeof(call)) != 0) {
        *ret_io = (uint32_t)DMEM_ERR_INVALID;
        return 1;
    }
    call.status = (uint32_t)delta_mem_registry_call(cur_pid, &call);
    (void)copy_to_user((uintptr_t)a1, &call, (uint32_t)sizeof(call));
    ret = (uint32_t)call.status;
    *ret_io = ret;
    return 1;
}
