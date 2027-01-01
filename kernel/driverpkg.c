/* kernel/driverpkg.c — загрузчик внешних пакетов драйверов при старте. */

#include "driverpkg.h"
#include "shutdown.h"

#include <stddef.h>
#include <string.h>

#include "bsod.h"
#include "drivers/filesystem/fs.h"
#include "drm.h"
#include "driver_event.h"
#include "heap.h"
#include "lcompat.h"
#include "printk.h"
#include "sched.h"
#include "syscall.h"
#include "timer.h"
#include "usrdrv.h"

#define DRIVERPKG_MANIFEST_CAP 4096u
#define DRIVERPKG_BINARY_CAP   0x200000u /* ELF_FILE_CAP в kernel/elf.c */

typedef struct driverpkg_record {
    char name[DRIVERPKG_NAME_MAX];
    char version[DRIVERPKG_VERSION_MAX];
    char path[DRIVERPKG_PATH_MAX];
    char binary[DRIVERPKG_FILE_MAX];
    char conf[DRIVERPKG_FILE_MAX];
    uint32_t driver_type;
    uint32_t max_restarts;
    uint32_t ring;
    uint32_t has_conf;
    uint32_t dep_count;
    char deps[DRIVERPKG_DEPS_MAX][DRIVERPKG_NAME_MAX];
} driverpkg_record_t;

typedef struct driverpkg_list_ctx {
    char names[DRIVERPKG_MAX][DRIVERPKG_NAME_MAX];
    unsigned count;
    int too_many;
    int bad_name;
} driverpkg_list_ctx_t;

/* Таблица пакетов (~16.9 КиБ) вынесена в кучу: ядро должно помещаться
 * ниже 0x9F000 вместе с bootstrap-стеком, а BSS уже у лимита. */
static driverpkg_record_t *g_driverpkgs;
static unsigned g_driverpkg_count;

static int driverpkg_table_ensure(void)
{
    if (!g_driverpkgs)
        g_driverpkgs = (driverpkg_record_t *)kzalloc(
            (uint32_t)(sizeof(driverpkg_record_t) * DRIVERPKG_MAX));
    return g_driverpkgs != 0;
}

static int dp_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void dp_zero(void *ptr, unsigned len)
{
    unsigned char *p = (unsigned char *)ptr;
    while (len--)
        *p++ = 0;
}

static void dp_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static int dp_append(char *dst, unsigned cap, unsigned *pos, const char *s)
{
    unsigned i = 0;

    if (!s)
        return -1;
    while (s[i]) {
        if (*pos + 1 >= cap)
            return -1;
        dst[(*pos)++] = s[i++];
    }
    dst[*pos] = '\0';
    return 0;
}

static int dp_path_join(char *dst, unsigned cap, const char *base,
                        const char *name, const char *file)
{
    unsigned pos = 0;

    if (!dst || cap == 0)
        return -1;
    dst[0] = '\0';
    if (dp_append(dst, cap, &pos, base) != 0)
        return -1;
    if (name && name[0]) {
        if (pos > 0 && dst[pos - 1] != '/') {
            if (dp_append(dst, cap, &pos, "/") != 0)
                return -1;
        }
        if (dp_append(dst, cap, &pos, name) != 0)
            return -1;
    }
    if (file && file[0]) {
        if (pos > 0 && dst[pos - 1] != '/') {
            if (dp_append(dst, cap, &pos, "/") != 0)
                return -1;
        }
        if (dp_append(dst, cap, &pos, file) != 0)
            return -1;
    }
    return 0;
}

static void driverpkg_fatal(uint32_t code, const char *detail)
{
    if (kernel_shutdown_in_progress())
        return;
    bsod_fatal(code, detail, 0, 0);
}

static void driverpkg_list_cb(const char *name, uint32_t size, int is_dir,
                              void *ctx)
{
    driverpkg_list_ctx_t *c = (driverpkg_list_ctx_t *)ctx;

    (void)size;
    if (!c || !is_dir)
        return;
    if (!driverpkg_name_valid(name)) {
        c->bad_name = 1;
        return;
    }
    if (c->count >= DRIVERPKG_MAX) {
        c->too_many = 1;
        return;
    }
    dp_copy(c->names[c->count], sizeof(c->names[c->count]), name);
    c->count++;
}

static void driverpkg_sort_names(driverpkg_list_ctx_t *c)
{
    unsigned i, j;

    for (i = 1; i < c->count; i++) {
        char key[DRIVERPKG_NAME_MAX];
        dp_copy(key, sizeof(key), c->names[i]);
        j = i;
        while (j > 0) {
            const char *a = c->names[j - 1];
            const char *b = key;
            while (*a && *a == *b) {
                a++;
                b++;
            }
            if (*a <= *b)
                break;
            dp_copy(c->names[j], sizeof(c->names[j]), c->names[j - 1]);
            j--;
        }
        dp_copy(c->names[j], sizeof(c->names[j]), key);
    }
}

static int driverpkg_load_one(const char *name, unsigned index)
{
    char base[64];
    char manifest_path[FS_PATH_CAP];
    char binary_path[DRIVERPKG_PATH_MAX];
    char conf_path[FS_PATH_CAP];
    char *json;
    unsigned json_len = 0;
    uint32_t file_size = 0;
    int is_dir = 0;
    driverpkg_manifest_t manifest;
    driverpkg_record_t *rec;

    if (!driverpkg_table_ensure())
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "out of memory");
    if (dp_path_join(base, sizeof(base), "/system/drivers", name, 0) != 0)
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "package path");
    /* Канонический манифест 2.3.2 — driver_manifest.json; старый
     * manifest.json принимается как fallback для совместимости. */
    if (dp_path_join(manifest_path, sizeof(manifest_path), base,
                     0, "driver_manifest.json") != 0)
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "manifest path");
    if (!fs_stat_path(manifest_path, &file_size, &is_dir) || is_dir ||
        file_size == 0 || file_size > DRIVERPKG_MANIFEST_CAP) {
        if (dp_path_join(manifest_path, sizeof(manifest_path), base,
                         0, "manifest.json") != 0 ||
            !fs_stat_path(manifest_path, &file_size, &is_dir) || is_dir ||
            file_size == 0 || file_size > DRIVERPKG_MANIFEST_CAP)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "manifest stat");
    }

    json = (char *)kmalloc(DRIVERPKG_MANIFEST_CAP);
    if (!json)
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "out of memory");
    if (!fs_read_file_full(manifest_path, json, DRIVERPKG_MANIFEST_CAP,
                           &json_len) ||
        driverpkg_parse_manifest(json, json_len, &manifest) != 0) {
        kfree(json);
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "manifest parse");
    }
    kfree(json);

    if (!dp_streq(manifest.name, name))
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "manifest name mismatch");

    if (dp_path_join(binary_path, sizeof(binary_path), base,
                     0, manifest.binary) != 0 ||
        (unsigned)strlen(binary_path) + 1u > USRDRV_PATH_MAX ||
        (unsigned)strlen(binary_path) + 1u > LCOMPAT_PATH_MAX)
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "binary path");
    if (!fs_stat_path(binary_path, &file_size, &is_dir) || is_dir ||
        file_size == 0 || file_size > DRIVERPKG_BINARY_CAP)
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "binary stat");

    if (manifest.has_conf) {
        if (dp_path_join(conf_path, sizeof(conf_path), base,
                         0, manifest.conf) != 0 ||
            !fs_stat_path(conf_path, &file_size, &is_dir) || is_dir)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "conf file");
    }

    rec = &g_driverpkgs[index];
    dp_zero(rec, sizeof(*rec));
    dp_copy(rec->name, sizeof(rec->name), manifest.name);
    dp_copy(rec->version, sizeof(rec->version), manifest.version);
    dp_copy(rec->path, sizeof(rec->path), binary_path);
    dp_copy(rec->binary, sizeof(rec->binary), manifest.binary);
    dp_copy(rec->conf, sizeof(rec->conf), manifest.conf);
    rec->driver_type = manifest.driver_type;
    rec->max_restarts = manifest.max_restarts;
    rec->ring = manifest.ring;
    rec->has_conf = manifest.has_conf;
    rec->dep_count = manifest.dep_count;
    {
        unsigned di;
        for (di = 0; di < manifest.dep_count; di++)
            dp_copy(rec->deps[di], sizeof(rec->deps[di]), manifest.deps[di]);
    }
    g_driverpkg_count = index + 1u;
    klog_print(KLOG_INFO,
               "[driverpkg] found %s %s type=%u ring=%u path=%s\n",
               rec->name, rec->version, rec->driver_type, rec->ring,
               rec->path);
    return 0;
}

void driverpkg_init(void)
{
    if (driverpkg_table_ensure())
        dp_zero(g_driverpkgs, sizeof(driverpkg_record_t) * DRIVERPKG_MAX);
    g_driverpkg_count = 0;
}

int driverpkg_load_boot(void)
{
    driverpkg_list_ctx_t ctx;
    uint32_t size = 0;
    int is_dir = 0;
    unsigned i;

    g_driverpkg_count = 0;
    if (!fs_stat_path("/system/drivers", &size, &is_dir)) {
        klog_print(KLOG_INFO,
                   "[driverpkg] /system/drivers not found; using built-in drivers only\n");
        return 0;
    }
    if (!is_dir)
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "/system/drivers");

    dp_zero(&ctx, sizeof(ctx));
    if (!fs_list_dir("/system/drivers", driverpkg_list_cb, &ctx))
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "/system/drivers");
    if (ctx.bad_name || ctx.too_many)
        driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "/system/drivers");
    driverpkg_sort_names(&ctx);

    for (i = 0; i < ctx.count; i++) {
        if (driverpkg_load_one(ctx.names[i], i) != 0)
            break;
    }
    klog_print(KLOG_INFO, "[driverpkg] scan complete: %u package(s)\n",
               g_driverpkg_count);
    return (int)g_driverpkg_count;
}

static int driverpkg_find_index(const char *name)
{
    unsigned i;

    if (!name || !name[0] || !g_driverpkgs)
        return -1;
    for (i = 0; i < g_driverpkg_count; i++) {
        if (dp_streq(g_driverpkgs[i].name, name))
            return (int)i;
    }
    return -1;
}

static int driverpkg_dep_dfs(int idx, int *state, int *order, unsigned *count)
{
    driverpkg_record_t *rec;
    unsigned i;

    if (idx < 0 || (unsigned)idx >= g_driverpkg_count)
        return -1;
    if (state[idx] == 1)
        return -1; /* цикл зависимостей */
    if (state[idx] == 2)
        return 0;
    state[idx] = 1;
    rec = &g_driverpkgs[idx];
    for (i = 0; i < rec->dep_count; i++) {
        int dep = driverpkg_find_index(rec->deps[i]);

        if (dep < 0)
            return -1; /* отсутствующая зависимость */
        if (driverpkg_dep_dfs(dep, state, order, count) != 0)
            return -1;
    }
    state[idx] = 2;
    if (*count >= DRIVERPKG_MAX)
        return -1;
    order[(*count)++] = idx;
    return 0;
}

static int driverpkg_ensure_registered(driverpkg_record_t *rec, int fatal)
{
    struct sys_lxmod_desc desc;
    struct sys_userdrv_info ui;
    unsigned i;

    if (usrdrv_info(rec->name, &ui)) {
        if (ui.state == USRDRV_STATE_RUNNING)
            return 1;
        if (ui.state != USRDRV_STATE_STOPPED) {
            if (fatal)
                driverpkg_fatal(BSOD_STOP_DRIVER_CRASHED, "driver state");
            return -1;
        }
        return 0;
    }
    dp_zero(&desc, sizeof(desc));
    dp_copy(desc.name, sizeof(desc.name), rec->name);
    dp_copy(desc.version, sizeof(desc.version), rec->version);
    dp_copy(desc.path, sizeof(desc.path), rec->path);
    desc.arg = 0;
    desc.max_restarts = rec->max_restarts;
    desc.driver_type = rec->driver_type;
    desc.dep_count = rec->dep_count;
    if (rec->dep_count > LCOMPAT_DEPS_MAX) {
        if (fatal)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "too many deps");
        return -1;
    }
    for (i = 0; i < rec->dep_count; i++)
        dp_copy(desc.deps[i], sizeof(desc.deps[i]), rec->deps[i]);
    if (lcompat_register_module(&desc) <= 0) {
        if (fatal)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "lcompat register");
        return -1;
    }
    if (usrdrv_set_critical(rec->name, 1) != 0) {
        if (fatal)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "critical flag");
        return -1;
    }
    if (usrdrv_set_ring(rec->name, rec->ring) != 0) {
        if (fatal)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "ring class");
        return -1;
    }
    return 0;
}

int driverpkg_is_display_name(const char *name)
{
    return dp_streq(name, "qemu-vga") || dp_streq(name, "vboxvideo") ||
           dp_streq(name, "drm-kms") || dp_streq(name, "stdvga") ||
           dp_streq(name, "virtio-gpu") || dp_streq(name, "amd-gpu") ||
           dp_streq(name, "amd-stoney");
}

static int dp_wait_stopped(const char *name)
{
    uint32_t start = timer_get_ticks();

    for (;;) {
        struct sys_userdrv_info ui;
        if (usrdrv_info(name, &ui) && ui.state == USRDRV_STATE_STOPPED)
            return 0;
        if ((uint32_t)(timer_get_ticks() - start) >= 3000u)
            return -1;
        usrdrv_poll();
        if (!sched_block_wait(0u, 0, 0u, 1u))
            sched_yield();
    }
}

static int dp_stdvga_available(void)
{
    struct sys_userdrv_info ui;

    if (!usrdrv_info("stdvga", &ui))
        return 0;
    if (ui.state == USRDRV_STATE_RUNNING)
        return 1;
    if (ui.state == USRDRV_STATE_FAILED || ui.state == USRDRV_STATE_CRASHED)
        (void)lcompat_unload_module("stdvga");
    return 0;
}

static int g_dp_fallback_busy;

int driverpkg_display_fallback(const char *failed_name)
{
    struct sys_userdrv_info ui;
    int loaded = 0;
    int rc = -1;

    if (!driverpkg_is_display_name(failed_name))
        return -1;
    if (g_dp_fallback_busy)
        return -1;
    g_dp_fallback_busy = 1;

    if (dp_streq(failed_name, "drm-kms") ||
        dp_streq(failed_name, "stdvga")) {
        drm_kms_fallback_standard();
        driver_event_emit(failed_name, DRIVER_EVENT_FALLBACK, 0u,
                          dp_streq(failed_name, "drm-kms") ? 0 : -1);
        rc = 0;
        goto out;
    }

    loaded = dp_stdvga_available();
    if (!loaded && driverpkg_load_by_name("stdvga", 0) == 0) {
        if (usrdrv_info("stdvga", &ui) &&
            ui.state == USRDRV_STATE_RUNNING)
            loaded = 1;
    }
    if (loaded) {
        driver_event_emit(failed_name, DRIVER_EVENT_FALLBACK, 1u, 0);
        drm_kms_driver_changed("stdvga");
        rc = 0;
    } else {
        drm_kms_fallback_standard();
        driver_event_emit(failed_name, DRIVER_EVENT_FALLBACK, 0u, -1);
        rc = -1;
    }

out:
    g_dp_fallback_busy = 0;
    return rc;
}

int driverpkg_restart_by_name(const char *name)
{
    int idx = driverpkg_find_index(name);
    struct sys_userdrv_info ui;

    if (idx < 0)
        return -1;
    if (!usrdrv_info(name, &ui))
        return -1;
    if (ui.state == USRDRV_STATE_RUNNING || ui.state == USRDRV_STATE_CRASHED ||
        ui.state == USRDRV_STATE_FAILED) {
        if (lcompat_unload_module(name) != 0)
            return -1;
        if (dp_wait_stopped(name) != 0)
            return -1;
    }
    if (lcompat_load_module(name) != 0) {
        if (driverpkg_is_display_name(name))
            (void)driverpkg_display_fallback(name);
        return -1;
    }
    if (!usrdrv_info(name, &ui) || ui.state != USRDRV_STATE_RUNNING) {
        if (driverpkg_is_display_name(name))
            (void)driverpkg_display_fallback(name);
        return -1;
    }
    driver_event_emit(name, DRIVER_EVENT_RESTART, (uint32_t)ui.pid, ui.pid);
    drm_kms_driver_changed(name);
    return 0;
}

int driverpkg_load_by_name(const char *name, int fatal)
{
    int start = driverpkg_find_index(name);
    int state[DRIVERPKG_MAX];
    int order[DRIVERPKG_MAX];
    unsigned order_count = 0;
    unsigned pos;
    struct sys_userdrv_info ui;

    if (start < 0) {
        if (fatal)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "unknown package");
        return -1;
    }
    dp_zero(state, sizeof(state));
    dp_zero(order, sizeof(order));
    if (driverpkg_dep_dfs(start, state, order, &order_count) != 0) {
        if (fatal)
            driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID,
                            "dependency missing or cycle");
        return -1;
    }
    for (pos = 0; pos < order_count; pos++) {
        driverpkg_record_t *rec = &g_driverpkgs[order[pos]];
        int reg = driverpkg_ensure_registered(rec, fatal);

        if (reg < 0)
            return -1;
        if (reg > 0) {
            /* Уже запущен (например, зависимость загружена ранее). */
            continue;
        }
        if (lcompat_load_module(rec->name) != 0) {
            if (fatal)
                driverpkg_fatal(BSOD_STOP_DRIVER_PACKAGE_INVALID, "lcompat load");
            if (driverpkg_is_display_name(rec->name))
                (void)driverpkg_display_fallback(rec->name);
            return -1;
        }
        if (!usrdrv_info(rec->name, &ui) ||
            ui.state != USRDRV_STATE_RUNNING) {
            if (fatal)
                driverpkg_fatal(BSOD_STOP_DRIVER_CRASHED, "driver not running");
            if (driverpkg_is_display_name(rec->name))
                (void)driverpkg_display_fallback(rec->name);
            return -1;
        }
        klog_print(KLOG_INFO, "[driverpkg] loaded %s %s type=%u path=%s\n",
                   rec->name, rec->version, rec->driver_type, rec->path);
    }
    return 0;
}

int driverpkg_unload_by_name(const char *name)
{
    if (driverpkg_find_index(name) < 0)
        return -1;
    return lcompat_unload_module(name) == 0 ? 0 : -1;
}

int driverpkg_count(void)
{
    return (int)g_driverpkg_count;
}

int driverpkg_info_at(unsigned index, driverpkg_info_t *out)
{
    driverpkg_record_t *rec;
    struct sys_userdrv_info ui;

    if (!out || index >= g_driverpkg_count)
        return 0;
    rec = &g_driverpkgs[index];
    dp_zero(out, sizeof(*out));
    dp_copy(out->name, sizeof(out->name), rec->name);
    dp_copy(out->version, sizeof(out->version), rec->version);
    dp_copy(out->path, sizeof(out->path), rec->path);
    dp_copy(out->binary, sizeof(out->binary), rec->binary);
    dp_copy(out->conf, sizeof(out->conf), rec->conf);
    out->driver_type = rec->driver_type;
    out->max_restarts = rec->max_restarts;
    out->has_conf = rec->has_conf;
    out->dep_count = rec->dep_count;
    {
        unsigned di;
        for (di = 0; di < rec->dep_count; di++)
            dp_copy(out->deps[di], sizeof(out->deps[di]), rec->deps[di]);
    }
    out->state = USRDRV_STATE_STOPPED;
    if (usrdrv_info(rec->name, &ui)) {
        out->state = ui.state;
        out->pid = ui.pid;
    }
    return 1;
}
