/* kernel/drm_lease.c — эксклюзивный DRM-lease (этап 1 Meteorit). */

#include "drm_lease.h"

#include <stddef.h>

#include "drm.h"
#include "meteorit_perf.h"
#include "process.h"

typedef struct drm_lease_state {
    int held;
    int boot_open;
    int32_t owner_pid;
    uint32_t flags;
    uint32_t generation;
    char owner[DRM_LEASE_OWNER_MAX];
} drm_lease_state_t;

static drm_lease_state_t g_lease;

static void lease_copy_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int lease_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void lease_clear_owner(void)
{
    unsigned i;

    g_lease.held = 0;
    g_lease.owner_pid = 0;
    g_lease.flags = 0;
    for (i = 0; i < DRM_LEASE_OWNER_MAX; i++)
        g_lease.owner[i] = '\0';
}

void drm_lease_init(void)
{
    g_lease.held = 0;
    g_lease.boot_open = 1;
    g_lease.owner_pid = 0;
    g_lease.flags = 0;
    g_lease.generation = 1u;
    lease_clear_owner();
}

void drm_lease_boot_close(void)
{
    g_lease.boot_open = 0;
}

void drm_lease_boot_reopen(void)
{
    g_lease.boot_open = 1;
}

static int lease_process_allowed(int pid)
{
    const process_t *p;

    if (pid <= 0)
        return 0;
    p = proc_find(pid);
    if (!p)
        return 0;
    return lease_streq(p->name, "meteorit-wm.elf") ||
           lease_streq(p->name, "meteorit-compositor.elf") ||
           lease_streq(p->name, "meteorit-compositor") ||
           lease_streq(p->name, "meteoritd.elf") ||
           lease_streq(p->name, "meteoritd");
}

int drm_lease_acquire(const char *owner, int pid, uint32_t flags,
                      uint32_t *generation_out)
{
    if (!owner || pid <= 0 || pid == 1 || !lease_streq(owner, DRM_LEASE_OWNER_NAME))
        return -1;
    /* Владельцем экрана может стать только процесс композитора meteoritd. */
    if (!lease_process_allowed(pid))
        return -1;

    if (g_lease.held) {
        if (g_lease.owner_pid == pid) {
            g_lease.flags = flags;
            if (generation_out)
                *generation_out = g_lease.generation;
            return 0;
        }
        return -1;
    }

    g_lease.boot_open = 0;
    g_lease.held = 1;
    g_lease.owner_pid = pid;
    g_lease.flags = flags;
    lease_copy_text(g_lease.owner, DRM_LEASE_OWNER_MAX, owner);
    g_lease.generation++;
    if (g_lease.generation == 0u)
        g_lease.generation = 1u;
    if (generation_out)
        *generation_out = g_lease.generation;
    drm_lease_trace("lease_acquire", pid, (int)g_lease.generation);
    return 0;
}

int drm_lease_release(int pid)
{
    if (!g_lease.held || pid <= 0 || g_lease.owner_pid != pid)
        return -1;
    drm_lease_trace("lease_release", pid, (int)g_lease.generation);
    lease_clear_owner();
    g_lease.generation++;
    if (g_lease.generation == 0u)
        g_lease.generation = 1u;
    return 0;
}

void drm_lease_on_process_exit(int pid)
{
    if (!g_lease.held || pid <= 0 || g_lease.owner_pid != pid)
        return;
    /* Release display buffers owned by the dead compositor before the
     * lease is revoked so the next instance can allocate VRAM. */
    (void)drm_kms_release_owner(pid);
    drm_lease_trace("lease_revoke", pid, (int)g_lease.generation);
    lease_clear_owner();
    g_lease.generation++;
    if (g_lease.generation == 0u)
        g_lease.generation = 1u;
}

int drm_lease_is_owner(int pid)
{
    return g_lease.held && pid > 0 && g_lease.owner_pid == pid;
}

int drm_lease_check(int pid)
{
    /* Эксклюзивный доступ к DRM/KMS и framebuffer есть только у текущего
     * владельца lease (meteoritd). Дочерние процессы владельца, shell и
     * любые другие программы доступа не получают. */
    if (g_lease.boot_open && !g_lease.held)
        return 1;
    return drm_lease_is_owner(pid);
}

uint32_t drm_lease_generation(void)
{
    return g_lease.generation;
}

int drm_lease_info(struct sys_drm_lease_info *out)
{
    if (!out)
        return 0;
    out->held = (uint32_t)(g_lease.held ? 1 : 0);
    out->generation = g_lease.generation;
    out->owner_pid = g_lease.owner_pid;
    out->flags = g_lease.flags;
    lease_copy_text(out->owner, DRM_LEASE_OWNER_MAX,
                    g_lease.held ? g_lease.owner : "");
    return out->held;
}

void drm_lease_trace(const char *event, int pid, int status)
{
    meteorit_perf_driver_event("display", event ? event : "event", status);
    (void)pid;
}
