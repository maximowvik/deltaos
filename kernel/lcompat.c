/* kernel/lcompat.c — Linux Driver Compatibility Layer (TODO 2.2.1). */

#include "lcompat.h"

#include <stddef.h>

#include "usrdrv.h"
#ifndef LCOMPAT_HOST_TEST
#include "meteorit_perf.h"
#define LCOMPAT_PERF_EVENT(d, e, s) meteorit_perf_driver_event((d), (e), (s))
#else
#define LCOMPAT_PERF_EVENT(d, e, s) ((void)0)
#endif

#ifdef LCOMPAT_HOST_TEST
#include <stdlib.h>
#define LX_ALLOC(size) malloc(size)
#define LX_FREE(ptr)   free(ptr)
#else
#include "heap.h"
#define LX_ALLOC(size) kmalloc((uint32_t)(size))
#define LX_FREE(ptr)   kfree(ptr)
#endif

typedef struct linuxk_adapter {
    int used;
    const linuxk_file_operations_t *ops;
    void *linux_ctx;
    hal_device_ops_t hal_ops;
    char path[LCOMPAT_PATH_MAX];
} linuxk_adapter_t;

typedef struct lcompat_symbol {
    int used;
    char name[LCOMPAT_SYMBOL_NAME_MAX];
    uintptr_t value;
    unsigned owner_id;
    unsigned flags;
} lcompat_symbol_t;

typedef struct lcompat_module {
    int used;
    unsigned id;
    char name[LCOMPAT_NAME_MAX];
    char version[LCOMPAT_VERSION_MAX];
    char path[LCOMPAT_PATH_MAX];
    unsigned arg;
    unsigned max_restarts;
    unsigned driver_type;
    unsigned dep_count;
    unsigned import_count;
    unsigned export_count;
    char deps[LCOMPAT_DEPS_MAX][LCOMPAT_NAME_MAX];
    char imports[LCOMPAT_SYMBOLS_MAX][LCOMPAT_SYMBOL_NAME_MAX];
    char exports[LCOMPAT_SYMBOLS_MAX][LCOMPAT_SYMBOL_NAME_MAX];
    int usrdrv_id;
    unsigned load_seq;
    int symbols_active;
} lcompat_module_t;

static linuxk_adapter_t *g_adapters;
static lcompat_symbol_t *g_symbols;
static lcompat_module_t *g_modules;
static unsigned g_load_seq;
static int g_lcompat_ready;

static unsigned lx_strlen(const char *s)
{
    unsigned n = 0;

    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int lx_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void lx_copy(char *dst, unsigned cap, const char *src)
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

static void lx_zero(void *ptr, unsigned len)
{
    unsigned char *p = (unsigned char *)ptr;

    if (!p)
        return;
    while (len--)
        *p++ = 0;
}

static int lx_valid_text(const char *s, unsigned cap)
{
    unsigned n;

    if (!s || !s[0])
        return 0;
    n = lx_strlen(s);
    return n < cap;
}

static int lx_valid_symbol_name(const char *s)
{
    unsigned i = 0;

    if (!s || !s[0])
        return 0;
    while (s[i]) {
        char c = s[i];

        if (i + 1 >= LCOMPAT_SYMBOL_NAME_MAX)
            return 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-'))
            return 0;
        i++;
    }
    return 1;
}

static int lx_type_to_hal(linuxk_device_type_t type)
{
    switch (type) {
    case LINUXK_DEV_CHAR:
        return HAL_DEVICE_CHAR;
    case LINUXK_DEV_BLOCK:
        return HAL_DEVICE_BLOCK;
    case LINUXK_DEV_OTHER:
        return HAL_DEVICE_OTHER;
    default:
        return -1;
    }
}

/* --- Адаптер linuxk_file_operations_t -> hal_device_ops_t --------------- */

static int lx_adapter_open(void *ctx, int flags)
{
    linuxk_adapter_t *a = (linuxk_adapter_t *)ctx;

    if (!a || !a->used || !a->ops)
        return -1;
    if (a->ops->open)
        return a->ops->open(a->linux_ctx, flags);
    return 0;
}

static int lx_adapter_close(void *ctx, int fd)
{
    linuxk_adapter_t *a = (linuxk_adapter_t *)ctx;

    if (!a || !a->used || !a->ops)
        return -1;
    if (a->ops->release)
        return a->ops->release(a->linux_ctx, fd);
    return 0;
}

static int lx_adapter_read(void *ctx, int fd, void *buf, uint32_t count)
{
    linuxk_adapter_t *a = (linuxk_adapter_t *)ctx;

    if (!a || !a->used || !a->ops || !a->ops->read)
        return -1;
    return a->ops->read(a->linux_ctx, fd, buf, count);
}

static int lx_adapter_write(void *ctx, int fd, const void *buf, uint32_t count)
{
    linuxk_adapter_t *a = (linuxk_adapter_t *)ctx;

    if (!a || !a->used || !a->ops || !a->ops->write)
        return -1;
    return a->ops->write(a->linux_ctx, fd, buf, count);
}

static int lx_adapter_ioctl(void *ctx, int fd, int request, void *arg)
{
    linuxk_adapter_t *a = (linuxk_adapter_t *)ctx;

    if (!a || !a->used || !a->ops || !a->ops->unlocked_ioctl)
        return -1;
    return a->ops->unlocked_ioctl(a->linux_ctx, fd, (unsigned int)request,
                                  (unsigned long)(uintptr_t)arg);
}

static void lx_adapter_clear(linuxk_adapter_t *a)
{
    lx_zero(a, sizeof(*a));
}

static int lx_symbol_clear_owner_internal(unsigned owner_id)
{
    unsigned i;
    int removed = 0;

    for (i = 0; i < LCOMPAT_SYMBOL_TABLE_MAX; i++) {
        if (g_symbols[i].used && g_symbols[i].owner_id == owner_id) {
            g_symbols[i].used = 0;
            removed++;
        }
    }
    return removed;
}

static void lx_module_clear(lcompat_module_t *m)
{
    lx_zero(m, sizeof(*m));
}

static lcompat_module_t *lx_module_find(const char *name, int *idx_out)
{
    unsigned i;

    if (!name || !name[0])
        return NULL;
    for (i = 0; i < LCOMPAT_MODULE_MAX; i++) {
        if (g_modules[i].used && lx_streq(g_modules[i].name, name)) {
            if (idx_out)
                *idx_out = (int)i;
            return &g_modules[i];
        }
    }
    return NULL;
}

static lcompat_module_t *lx_module_by_id(unsigned id)
{
    unsigned i;

    for (i = 0; i < LCOMPAT_MODULE_MAX; i++) {
        if (g_modules[i].used && g_modules[i].id == id)
            return &g_modules[i];
    }
    return NULL;
}

static int lx_symbol_find(const char *name)
{
    unsigned i;

    if (!name || !name[0])
        return -1;
    for (i = 0; i < LCOMPAT_SYMBOL_TABLE_MAX; i++) {
        if (g_symbols[i].used && lx_streq(g_symbols[i].name, name))
            return (int)i;
    }
    return -1;
}

/* --- Конвертер kernel API -> HAL API ------------------------------------ */

static void lx_init_builtin_symbols(void)
{
    /* names/указатели: конвертер доступен модулям через таблицу символов */
    (void)lcompat_symbol_register("linuxk_open", (uintptr_t)linuxk_open,
                                  0, 0);
    (void)lcompat_symbol_register("linuxk_close", (uintptr_t)linuxk_close,
                                  0, 0);
    (void)lcompat_symbol_register("linuxk_read", (uintptr_t)linuxk_read,
                                  0, 0);
    (void)lcompat_symbol_register("linuxk_write", (uintptr_t)linuxk_write,
                                  0, 0);
    (void)lcompat_symbol_register("linuxk_ioctl", (uintptr_t)linuxk_ioctl,
                                  0, 0);
    (void)lcompat_symbol_register("linuxk_register_device",
                                  (uintptr_t)linuxk_register_device, 0, 0);
}

void lcompat_init(void)
{
    g_lcompat_ready = 0;
    g_load_seq = 0;
    if (g_adapters) {
        LX_FREE(g_adapters);
        g_adapters = NULL;
    }
    if (g_symbols) {
        LX_FREE(g_symbols);
        g_symbols = NULL;
    }
    if (g_modules) {
        LX_FREE(g_modules);
        g_modules = NULL;
    }
    g_adapters = (linuxk_adapter_t *)LX_ALLOC(
        sizeof(linuxk_adapter_t) * LCOMPAT_HAL_ADAPTER_MAX);
    g_symbols = (lcompat_symbol_t *)LX_ALLOC(
        sizeof(lcompat_symbol_t) * LCOMPAT_SYMBOL_TABLE_MAX);
    g_modules = (lcompat_module_t *)LX_ALLOC(
        sizeof(lcompat_module_t) * LCOMPAT_MODULE_MAX);
    if (!g_adapters || !g_symbols || !g_modules) {
        if (g_adapters)
            LX_FREE(g_adapters);
        if (g_symbols)
            LX_FREE(g_symbols);
        if (g_modules)
            LX_FREE(g_modules);
        g_adapters = NULL;
        g_symbols = NULL;
        g_modules = NULL;
        return;
    }
    lx_zero(g_adapters, sizeof(linuxk_adapter_t) * LCOMPAT_HAL_ADAPTER_MAX);
    lx_zero(g_symbols, sizeof(lcompat_symbol_t) * LCOMPAT_SYMBOL_TABLE_MAX);
    lx_zero(g_modules, sizeof(lcompat_module_t) * LCOMPAT_MODULE_MAX);
    g_lcompat_ready = 1;
    lx_init_builtin_symbols();
}

int lcompat_ready(void)
{
    return g_lcompat_ready;
}

hal_device_t *linuxk_open(const char *path, int flags)
{
    if (!g_lcompat_ready || !path || !path[0])
        return NULL;
    return hal_device_open_flags(path, flags);
}

int linuxk_close(hal_device_t *dev)
{
    if (!g_lcompat_ready || !dev)
        return -1;
    hal_device_close(dev);
    return 0;
}

int linuxk_read(hal_device_t *dev, void *buf, uint32_t count)
{
    if (!g_lcompat_ready || !dev)
        return -1;
    return hal_device_read(dev, buf, count);
}

int linuxk_write(hal_device_t *dev, const void *buf, uint32_t count)
{
    if (!g_lcompat_ready || !dev)
        return -1;
    return hal_device_write(dev, buf, count);
}

int linuxk_ioctl(hal_device_t *dev, unsigned int cmd, unsigned long arg)
{
    if (!g_lcompat_ready || !dev)
        return -1;
    return hal_device_ioctl(dev, (int)cmd, (void *)(uintptr_t)arg);
}

int linuxk_register_device(const linuxk_device_desc_t *desc)
{
    linuxk_adapter_t *a = NULL;
    hal_device_desc_t hdesc;
    int hal_type;
    int id;
    unsigned i;

    if (!g_lcompat_ready || !desc || !desc->name || !desc->path || !desc->ops)
        return -1;
    if (!lx_valid_text(desc->name, HAL_NAME_MAX) ||
        !lx_valid_text(desc->path, HAL_PATH_MAX) ||
        desc->path[0] != '/')
        return -1;
    if (desc->driver && lx_strlen(desc->driver) >= HAL_DRIVER_MAX)
        return -1;
    hal_type = lx_type_to_hal(desc->type);
    if (hal_type < 0)
        return -1;
    for (i = 0; i < LCOMPAT_HAL_ADAPTER_MAX; i++) {
        if (!g_adapters[i].used) {
            a = &g_adapters[i];
            break;
        }
    }
    if (!a)
        return -1;
    lx_adapter_clear(a);
    a->ops = desc->ops;
    a->linux_ctx = desc->ctx;
    a->hal_ops.open = lx_adapter_open;
    a->hal_ops.close = lx_adapter_close;
    a->hal_ops.read = lx_adapter_read;
    a->hal_ops.write = lx_adapter_write;
    a->hal_ops.ioctl = lx_adapter_ioctl;
    lx_copy(a->path, sizeof(a->path), desc->path);
    a->used = 1;

    hdesc.name = desc->name;
    hdesc.path = desc->path;
    hdesc.driver = desc->driver ? desc->driver : "lcompat";
    hdesc.type = (hal_device_type_t)hal_type;
    hdesc.flags = desc->flags;
    hdesc.ops = &a->hal_ops;
    hdesc.ctx = a;
    id = hal_register_device(&hdesc);
    if (id <= 0) {
        lx_adapter_clear(a);
        return -1;
    }
    return id;
}

int linuxk_unregister_device(const char *path)
{
    unsigned i;

    if (!g_lcompat_ready || !path || !path[0])
        return -1;
    for (i = 0; i < LCOMPAT_HAL_ADAPTER_MAX; i++) {
        if (!g_adapters[i].used || !lx_streq(g_adapters[i].path, path))
            continue;
        if (hal_unregister_device(path) != 0)
            return -1;
        lx_adapter_clear(&g_adapters[i]);
        return 0;
    }
    return -1;
}

/* --- Таблица символов --------------------------------------------------- */

int lcompat_symbol_register(const char *name, uintptr_t value,
                            unsigned owner_id, unsigned flags)
{
    unsigned i;

    if (!g_lcompat_ready || !lx_valid_symbol_name(name))
        return -1;
    if (lx_symbol_find(name) >= 0)
        return -1;
    for (i = 0; i < LCOMPAT_SYMBOL_TABLE_MAX; i++) {
        if (g_symbols[i].used)
            continue;
        g_symbols[i].used = 1;
        lx_copy(g_symbols[i].name, sizeof(g_symbols[i].name), name);
        g_symbols[i].value = value;
        g_symbols[i].owner_id = owner_id;
        g_symbols[i].flags = flags;
        return 0;
    }
    return -1;
}

int lcompat_symbol_unregister(const char *name, unsigned owner_id)
{
    int idx;

    if (!g_lcompat_ready || !name)
        return -1;
    idx = lx_symbol_find(name);
    if (idx < 0)
        return -1;
    if (g_symbols[idx].owner_id != owner_id)
        return -1;
    lx_zero(&g_symbols[idx], sizeof(g_symbols[idx]));
    return 0;
}

int lcompat_symbol_unregister_owner(unsigned owner_id)
{
    if (!g_lcompat_ready || owner_id == 0)
        return -1;
    return lx_symbol_clear_owner_internal(owner_id);
}

int lcompat_symbol_lookup(const char *name, uintptr_t *value_out,
                          unsigned *owner_out, unsigned *flags_out)
{
    int idx;

    if (!g_lcompat_ready || !name)
        return 0;
    idx = lx_symbol_find(name);
    if (idx < 0)
        return 0;
    if (value_out)
        *value_out = g_symbols[idx].value;
    if (owner_out)
        *owner_out = g_symbols[idx].owner_id;
    if (flags_out)
        *flags_out = g_symbols[idx].flags;
    return 1;
}

int lcompat_symbol_count(void)
{
    unsigned i;
    int n = 0;

    for (i = 0; i < LCOMPAT_SYMBOL_TABLE_MAX; i++) {
        if (g_symbols[i].used)
            n++;
    }
    return n;
}

/* --- Менеджер модулей --------------------------------------------------- */

static int lx_module_export_conflicts(const struct sys_lxmod_desc *desc,
                                      unsigned index)
{
    const char *name = desc->exports[index];
    unsigned i, j;

    if (lcompat_symbol_lookup(name, NULL, NULL, NULL))
        return 1;
    for (i = 0; i < index; i++) {
        if (lx_streq(desc->exports[i], name))
            return 1;
    }
    for (i = 0; i < LCOMPAT_MODULE_MAX; i++) {
        if (!g_modules[i].used)
            continue;
        for (j = 0; j < g_modules[i].export_count; j++) {
            if (lx_streq(g_modules[i].exports[j], name))
                return 1;
        }
    }
    return 0;
}

static int lx_activate_symbols(lcompat_module_t *m)
{
    unsigned i;

    if (!m)
        return -1;
    if (m->symbols_active)
        return 0;
    for (i = 0; i < m->export_count; i++) {
        if (lcompat_symbol_register(m->exports[i], 0, m->id,
                                    LCOMPAT_SYMBOL_MODULE) != 0) {
            (void)lcompat_symbol_unregister_owner(m->id);
            return -1;
        }
    }
    m->symbols_active = 1;
    return 0;
}

int lcompat_register_module(const struct sys_lxmod_desc *desc)
{
    unsigned i, j;
    int slot = -1;
    int usrdrv_id;

    if (!g_lcompat_ready || !desc)
        return -1;
    if (!lx_valid_symbol_name(desc->name) ||
        !lx_valid_text(desc->version, LCOMPAT_VERSION_MAX) ||
        !lx_valid_text(desc->path, LCOMPAT_PATH_MAX) ||
        desc->path[0] != '/' ||
        desc->max_restarts > USRDRV_RESTART_LIMIT ||
        desc->driver_type > LCOMPAT_DRV_TYPE_MAX)
        return -1;
    if (desc->dep_count > LCOMPAT_DEPS_MAX ||
        desc->import_count > LCOMPAT_SYMBOLS_MAX ||
        desc->export_count > LCOMPAT_SYMBOLS_MAX)
        return -1;
    if (lx_module_find(desc->name, NULL))
        return -1;

    for (i = 0; i < desc->dep_count; i++) {
        if (!lx_valid_symbol_name(desc->deps[i]))
            return -1;
        for (j = 0; j < i; j++) {
            if (lx_streq(desc->deps[j], desc->deps[i]))
                return -1;
        }
    }
    for (i = 0; i < desc->import_count; i++) {
        if (!lx_valid_symbol_name(desc->imports[i]))
            return -1;
        for (j = 0; j < i; j++) {
            if (lx_streq(desc->imports[j], desc->imports[i]))
                return -1;
        }
    }
    for (i = 0; i < desc->export_count; i++) {
        if (!lx_valid_symbol_name(desc->exports[i]))
            return -1;
        if (lx_module_export_conflicts(desc, i))
            return -1;
    }

    for (i = 0; i < LCOMPAT_MODULE_MAX; i++) {
        if (!g_modules[i].used) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0)
        return -1;

    usrdrv_id = usrdrv_register(desc->name, desc->version, desc->path,
                                USRDRV_ABI_VERSION, desc->max_restarts);
    if (usrdrv_id <= 0)
        return -1;

    lx_module_clear(&g_modules[slot]);
    g_modules[slot].used = 1;
    g_modules[slot].id = (unsigned)slot + 1;
    lx_copy(g_modules[slot].name, sizeof(g_modules[slot].name), desc->name);
    lx_copy(g_modules[slot].version, sizeof(g_modules[slot].version),
            desc->version);
    lx_copy(g_modules[slot].path, sizeof(g_modules[slot].path), desc->path);
    g_modules[slot].arg = desc->arg;
    g_modules[slot].max_restarts = desc->max_restarts;
    g_modules[slot].driver_type = desc->driver_type;
    g_modules[slot].dep_count = desc->dep_count;
    g_modules[slot].import_count = desc->import_count;
    g_modules[slot].export_count = desc->export_count;
    for (i = 0; i < desc->dep_count; i++) {
        lx_copy(g_modules[slot].deps[i],
                sizeof(g_modules[slot].deps[i]), desc->deps[i]);
    }
    for (i = 0; i < desc->import_count; i++) {
        lx_copy(g_modules[slot].imports[i],
                sizeof(g_modules[slot].imports[i]), desc->imports[i]);
    }
    for (i = 0; i < desc->export_count; i++) {
        lx_copy(g_modules[slot].exports[i],
                sizeof(g_modules[slot].exports[i]), desc->exports[i]);
    }
    g_modules[slot].usrdrv_id = usrdrv_id;
    g_modules[slot].load_seq = 0;
    g_modules[slot].symbols_active = 0;
    return (int)g_modules[slot].id;
}

static int lx_resolve_dfs(int idx, int *visit, int *order, unsigned *count)
{
    lcompat_module_t *m = &g_modules[idx];
    unsigned i;

    if (visit[idx] == 1)
        return -1; /* цикл */
    if (visit[idx] == 2)
        return 0;
    visit[idx] = 1;
    for (i = 0; i < m->dep_count; i++) {
        int dep_idx = -1;

        if (!lx_module_find(m->deps[i], &dep_idx))
            return -1;
        if (lx_resolve_dfs(dep_idx, visit, order, count) != 0)
            return -1;
    }
    visit[idx] = 2;
    if (*count >= LCOMPAT_MODULE_MAX)
        return -1;
    order[(*count)++] = idx;
    return 0;
}

static int lx_import_available(const char *sym, const int *order,
                               unsigned pos)
{
    unsigned i, j;
    uintptr_t value = 0;
    unsigned owner = 0, flags = 0;

    /* Экспорты модулей, которые будут загружены раньше в этом плане. */
    for (i = 0; i < pos; i++) {
        lcompat_module_t *m = &g_modules[order[i]];

        for (j = 0; j < m->export_count; j++) {
            if (lx_streq(m->exports[j], sym))
                return 1;
        }
    }
    /* Встроенные символы или экспорты уже работающих модулей. */
    if (!lcompat_symbol_lookup(sym, &value, &owner, &flags))
        return 0;
    (void)value;
    (void)flags;
    if (owner == 0)
        return 1;
    {
        lcompat_module_t *m = lx_module_by_id(owner);
        struct sys_userdrv_info info;

        if (m && usrdrv_info(m->name, &info) == 1 &&
            info.state == USRDRV_STATE_RUNNING)
            return 1;
    }
    return 0;
}

static int lx_prevalidate_imports(const int *order, unsigned count)
{
    unsigned pos, j;

    for (pos = 0; pos < count; pos++) {
        lcompat_module_t *m = &g_modules[order[pos]];

        for (j = 0; j < m->import_count; j++) {
            if (!lx_import_available(m->imports[j], order, pos))
                return -1;
        }
    }
    return 0;
}

int lcompat_load_module(const char *name)
{
    int start = -1;
    int visit[LCOMPAT_MODULE_MAX];
    int order[LCOMPAT_MODULE_MAX];
    unsigned order_count = 0;
    unsigned i;

    if (!g_lcompat_ready || !lx_module_find(name, &start))
        return -1;
    lx_zero(visit, sizeof(visit));
    lx_zero(order, sizeof(order));
    if (lx_resolve_dfs(start, visit, order, &order_count) != 0)
        return -1;
    if (lx_prevalidate_imports(order, order_count) != 0)
        return -1;

    for (i = 0; i < order_count; i++) {
        lcompat_module_t *m = &g_modules[order[i]];
        struct sys_userdrv_info info;
        int pid;

        if (usrdrv_info(m->name, &info) != 1)
            return -1;
        if (info.state == USRDRV_STATE_RUNNING) {
            if (!m->symbols_active && lx_activate_symbols(m) != 0)
                return -1;
            if (m->load_seq == 0)
                m->load_seq = ++g_load_seq;
            continue;
        }
        if (info.state != USRDRV_STATE_STOPPED)
            return -1;
        pid = usrdrv_load(m->name, m->arg);
        if (pid <= 0)
            return -1;
        if (usrdrv_info(m->name, &info) != 1 ||
            info.state != USRDRV_STATE_RUNNING)
            return -1;
        if (!m->symbols_active && lx_activate_symbols(m) != 0)
            return -1;
        m->load_seq = ++g_load_seq;
    }
    LCOMPAT_PERF_EVENT("lcompat", "module_load", (int)order_count);
    return 0;
}

static int lx_module_depends_on(const lcompat_module_t *m, const char *dep)
{
    unsigned i;

    if (!m || !dep)
        return 0;
    for (i = 0; i < m->dep_count; i++) {
        if (lx_streq(m->deps[i], dep))
            return 1;
    }
    return 0;
}

int lcompat_unload_module(const char *name)
{
    int idx = -1;
    lcompat_module_t *m;
    unsigned i;

    if (!g_lcompat_ready || !lx_module_find(name, &idx))
        return -1;
    m = &g_modules[idx];
    for (i = 0; i < LCOMPAT_MODULE_MAX; i++) {
        lcompat_module_t *other = &g_modules[i];
        struct sys_userdrv_info info;

        if (!other->used || other == m)
            continue;
        if (!lx_module_depends_on(other, m->name))
            continue;
        if (usrdrv_info(other->name, &info) == 1 &&
            (info.state == USRDRV_STATE_RUNNING ||
             info.state == USRDRV_STATE_CRASHED))
            return -1;
    }
    if (usrdrv_unload(m->name) != 0)
        return -1;
    if (m->symbols_active) {
        (void)lcompat_symbol_unregister_owner(m->id);
        m->symbols_active = 0;
    }
    m->load_seq = 0;
    LCOMPAT_PERF_EVENT("lcompat", "module_unload", 0);
    return 0;
}

int lcompat_module_info(const char *name, struct sys_lxmod_info *out)
{
    int idx = -1;
    lcompat_module_t *m;
    struct sys_userdrv_info info;
    unsigned i;

    if (!g_lcompat_ready || !out || !lx_module_find(name, &idx))
        return 0;
    m = &g_modules[idx];
    lx_zero(out, sizeof(*out));
    out->id = m->id;
    out->usrdrv_id = m->usrdrv_id;
    out->dep_count = m->dep_count;
    out->import_count = m->import_count;
    out->export_count = m->export_count;
    out->load_seq = m->load_seq;
    out->max_restarts = m->max_restarts;
    out->arg = m->arg;
    out->driver_type = m->driver_type;
    lx_copy(out->name, sizeof(out->name), m->name);
    lx_copy(out->version, sizeof(out->version), m->version);
    lx_copy(out->path, sizeof(out->path), m->path);
    if (usrdrv_info(m->name, &info) == 1) {
        out->state = info.state;
        out->pid = info.pid;
    } else {
        out->state = LCOMPAT_STATE_STOPPED;
        out->pid = 0;
    }
    for (i = 0; i < m->dep_count; i++) {
        struct sys_userdrv_info dinfo;

        if (usrdrv_info(m->deps[i], &dinfo) == 1 &&
            dinfo.state == USRDRV_STATE_RUNNING)
            out->deps_loaded++;
    }
    return 1;
}

int lcompat_module_count(void)
{
    unsigned i;
    int n = 0;

    for (i = 0; i < LCOMPAT_MODULE_MAX; i++) {
        if (g_modules[i].used)
            n++;
    }
    return n;
}

void lcompat_poll(void)
{
    unsigned i;

    if (!g_lcompat_ready)
        return;
    for (i = 0; i < LCOMPAT_MODULE_MAX; i++) {
        lcompat_module_t *m = &g_modules[i];
        struct sys_userdrv_info info;

        if (!m->used || !m->symbols_active)
            continue;
        if (usrdrv_info(m->name, &info) == 1 &&
            (info.state == USRDRV_STATE_STOPPED ||
             info.state == USRDRV_STATE_FAILED)) {
            (void)lcompat_symbol_unregister_owner(m->id);
            m->symbols_active = 0;
            m->load_seq = 0;
        }
    }
}
