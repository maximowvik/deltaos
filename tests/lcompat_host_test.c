/* Host test for Linux Driver Compatibility Layer (TODO 2.2.1):
 * translator Linux API -> HAL, symbol table, module dependency resolver. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/lcompat.h"
#include "kernel/hal.h"
#include "kernel/usrdrv.h"
#include "kernel/syscall.h"
#include "drivers/filesystem/devfs.h"

#define MOCK_FD_MAX 64
#define MOCK_FD_FIRST 3
#define MOCK_UD_MAX 16

typedef struct mock_fd {
    int used;
    int kind;   /* 1 = null, 2 = zero, 3 = mock */
    int access;
} mock_fd_t;

typedef struct mock_ud {
    int used;
    char name[USRDRV_NAME_MAX];
    char version[USRDRV_VERSION_MAX];
    char path[USRDRV_PATH_MAX];
    unsigned api_version;
    unsigned max_restarts;
    int state;
    int pid;
} mock_ud_t;

static mock_fd_t mock_fds[MOCK_FD_MAX];
static mock_ud_t mock_uds[MOCK_UD_MAX];
static int mock_next_pid = 100;

static char mock_load_order[MOCK_UD_MAX][USRDRV_NAME_MAX];
static int mock_load_count;
static int mock_unload_count;
static int mock_fail_load;

static unsigned checks;
static unsigned failures;

#define CHECK(condition, ...) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

static void copy_text(char *dst, unsigned cap, const char *src)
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

static void mock_reset(void)
{
    memset(mock_fds, 0, sizeof(mock_fds));
    memset(mock_uds, 0, sizeof(mock_uds));
    memset(mock_load_order, 0, sizeof(mock_load_order));
    mock_next_pid = 100;
    mock_load_count = 0;
    mock_unload_count = 0;
    mock_fail_load = 0;
}

/* --- devfs mock (for HAL /dev/null, /dev/zero) -------------------------- */

static mock_fd_t *mock_lookup_fd(int fd)
{
    if (fd < MOCK_FD_FIRST || fd >= MOCK_FD_MAX || !mock_fds[fd].used)
        return NULL;
    return &mock_fds[fd];
}

int devfs_device_open(const char *path, int flags)
{
    int kind = 0;
    int fd;

    if (!path)
        return -1;
    if (strcmp(path, "/dev/null") == 0)
        kind = 1;
    else if (strcmp(path, "/dev/zero") == 0)
        kind = 2;
    else if (strcmp(path, "/dev/mock") == 0)
        kind = 3;
    else
        return -1;
    for (fd = MOCK_FD_FIRST; fd < MOCK_FD_MAX; fd++) {
        if (!mock_fds[fd].used) {
            mock_fds[fd].used = 1;
            mock_fds[fd].kind = kind;
            mock_fds[fd].access = flags & 3;
            return fd;
        }
    }
    return -1;
}

int devfs_device_read(int fd, void *buf, uint32_t count)
{
    mock_fd_t *h = mock_lookup_fd(fd);

    if (!h || h->access == 1 || (!buf && count))
        return -1;
    if (h->kind == 1)
        return 0;
    if (h->kind == 2)
        memset(buf, 0, count);
    else
        memset(buf, 0x5A, count);
    return (int)count;
}

int devfs_device_write(int fd, const void *buf, uint32_t count)
{
    mock_fd_t *h = mock_lookup_fd(fd);

    if (!h || h->access == 0 || (!buf && count))
        return -1;
    return (int)count;
}

int devfs_device_ioctl(int fd, int request, void *arg)
{
    mock_fd_t *h = mock_lookup_fd(fd);

    (void)arg;
    if (!h)
        return -1;
    return request == DELTA_DEV_IOCTL_FLUSH ? 0 : -1;
}

int devfs_device_close(int fd)
{
    mock_fd_t *h = mock_lookup_fd(fd);

    if (!h)
        return -1;
    memset(h, 0, sizeof(*h));
    return 0;
}

/* --- usrdrv mock -------------------------------------------------------- */

static mock_ud_t *mock_ud_find(const char *name)
{
    int i;

    if (!name)
        return NULL;
    for (i = 0; i < MOCK_UD_MAX; i++) {
        if (mock_uds[i].used && strcmp(mock_uds[i].name, name) == 0)
            return &mock_uds[i];
    }
    return NULL;
}

static int mock_ud_index(const char *name)
{
    int i;

    if (!name)
        return -1;
    for (i = 0; i < MOCK_UD_MAX; i++) {
        if (mock_uds[i].used && strcmp(mock_uds[i].name, name) == 0)
            return i;
    }
    return -1;
}

int usrdrv_register(const char *name, const char *version, const char *path,
                    unsigned api_version, unsigned max_restarts)
{
    int i;

    if (!name || !version || !path || !name[0] || path[0] != '/' ||
        api_version != USRDRV_ABI_VERSION ||
        max_restarts > USRDRV_RESTART_LIMIT)
        return -1;
    if (mock_ud_find(name))
        return -1;
    for (i = 0; i < MOCK_UD_MAX; i++) {
        if (!mock_uds[i].used) {
            mock_uds[i].used = 1;
            copy_text(mock_uds[i].name, sizeof(mock_uds[i].name), name);
            copy_text(mock_uds[i].version, sizeof(mock_uds[i].version),
                      version);
            copy_text(mock_uds[i].path, sizeof(mock_uds[i].path), path);
            mock_uds[i].api_version = api_version;
            mock_uds[i].max_restarts = max_restarts;
            mock_uds[i].state = USRDRV_STATE_STOPPED;
            mock_uds[i].pid = 0;
            return i + 1;
        }
    }
    return -1;
}

int usrdrv_load(const char *name, unsigned arg)
{
    mock_ud_t *u = mock_ud_find(name);

    (void)arg;
    if (!u || u->state != USRDRV_STATE_STOPPED || mock_fail_load)
        return -1;
    u->state = USRDRV_STATE_RUNNING;
    u->pid = mock_next_pid++;
    if (mock_load_count < MOCK_UD_MAX) {
        copy_text(mock_load_order[mock_load_count],
                  sizeof(mock_load_order[mock_load_count]), name);
    }
    mock_load_count++;
    return u->pid;
}

int usrdrv_unload(const char *name)
{
    mock_ud_t *u = mock_ud_find(name);

    if (!u)
        return -1;
    u->state = USRDRV_STATE_STOPPED;
    u->pid = 0;
    mock_unload_count++;
    return 0;
}

int usrdrv_info(const char *name, struct sys_userdrv_info *out)
{
    mock_ud_t *u = mock_ud_find(name);

    if (!u || !out)
        return 0;
    memset(out, 0, sizeof(*out));
    out->id = (uint32_t)(mock_ud_index(name) + 1);
    out->state = u->state;
    out->pid = u->pid;
    out->api_version = u->api_version;
    out->max_restarts = u->max_restarts;
    copy_text(out->name, sizeof(out->name), u->name);
    copy_text(out->version, sizeof(out->version), u->version);
    copy_text(out->path, sizeof(out->path), u->path);
    return 1;
}

/* --- fake Linux device ops --------------------------------------------- */

typedef struct fake_lx_dev {
    int opens;
    int releases;
    int reads;
    int writes;
    int ioctls;
    int last_flags;
    int last_fd;
    unsigned int last_cmd;
    unsigned long last_arg;
} fake_lx_dev_t;

static int fake_lx_open(void *ctx, int flags)
{
    fake_lx_dev_t *d = (fake_lx_dev_t *)ctx;

    if (!d)
        return -1;
    d->opens++;
    d->last_flags = flags;
    return 7;
}

static int fake_lx_release(void *ctx, int fd)
{
    fake_lx_dev_t *d = (fake_lx_dev_t *)ctx;

    if (!d)
        return -1;
    d->releases++;
    d->last_fd = fd;
    return 0;
}

static int fake_lx_read(void *ctx, int fd, void *buf, uint32_t count)
{
    fake_lx_dev_t *d = (fake_lx_dev_t *)ctx;

    (void)fd;
    if (!d || (!buf && count))
        return -1;
    d->reads++;
    memset(buf, 0x33, count);
    return (int)count;
}

static int fake_lx_write(void *ctx, int fd, const void *buf, uint32_t count)
{
    fake_lx_dev_t *d = (fake_lx_dev_t *)ctx;

    (void)fd;
    if (!d || (!buf && count))
        return -1;
    d->writes++;
    return (int)count;
}

static int fake_lx_ioctl(void *ctx, int fd, unsigned int cmd,
                         unsigned long arg)
{
    fake_lx_dev_t *d = (fake_lx_dev_t *)ctx;

    (void)fd;
    if (!d)
        return -1;
    d->ioctls++;
    d->last_cmd = cmd;
    d->last_arg = arg;
    return cmd == 0x1234u ? 0 : -1;
}

static const linuxk_file_operations_t fake_lx_ops = {
    fake_lx_open,
    fake_lx_release,
    fake_lx_read,
    fake_lx_write,
    fake_lx_ioctl
};

/* --- module descriptor helper ------------------------------------------ */

static void desc_clear(struct sys_lxmod_desc *d)
{
    memset(d, 0, sizeof(*d));
}

static void desc_init(struct sys_lxmod_desc *d, const char *name,
                      const char *path, unsigned arg, unsigned max_restarts)
{
    desc_clear(d);
    copy_text(d->name, sizeof(d->name), name);
    copy_text(d->version, sizeof(d->version), "1.0.0");
    copy_text(d->path, sizeof(d->path), path);
    d->arg = arg;
    d->max_restarts = max_restarts;
}

static void desc_dep(struct sys_lxmod_desc *d, const char *name)
{
    copy_text(d->deps[d->dep_count], sizeof(d->deps[d->dep_count]), name);
    d->dep_count++;
}

static void desc_import(struct sys_lxmod_desc *d, const char *name)
{
    copy_text(d->imports[d->import_count],
              sizeof(d->imports[d->import_count]), name);
    d->import_count++;
}

static void desc_export(struct sys_lxmod_desc *d, const char *name)
{
    copy_text(d->exports[d->export_count],
              sizeof(d->exports[d->export_count]), name);
    d->export_count++;
}

static int check_translator(void)
{
    fake_lx_dev_t fake;
    linuxk_device_desc_t desc;
    hal_device_t *h;
    uint8_t buf[8];
    uintptr_t value = 0;
    unsigned owner = 1, flags = 1;

    memset(&fake, 0, sizeof(fake));

    CHECK(linuxk_open(NULL, SYS_O_RDONLY) == NULL, "linuxk_open NULL");
    h = linuxk_open("/dev/null", SYS_O_RDWR);
    CHECK(h != NULL, "linuxk_open /dev/null");
    if (h) {
        CHECK(linuxk_write(h, "abcd", 4) == 4, "linuxk_write null");
        CHECK(linuxk_read(h, buf, sizeof(buf)) == 0, "linuxk_read null");
        CHECK(linuxk_ioctl(h, DELTA_DEV_IOCTL_FLUSH, 0) == 0,
              "linuxk_ioctl null");
        CHECK(linuxk_close(h) == 0, "linuxk_close null");
    }
    h = linuxk_open("/dev/zero", SYS_O_RDONLY);
    CHECK(h != NULL, "linuxk_open /dev/zero");
    if (h) {
        memset(buf, 0xAA, sizeof(buf));
        CHECK(linuxk_read(h, buf, sizeof(buf)) == (int)sizeof(buf),
              "linuxk_read zero");
        CHECK(buf[0] == 0 && buf[7] == 0, "linuxk zero bytes");
        CHECK(linuxk_close(h) == 0, "linuxk_close zero");
    }
    CHECK(linuxk_close(NULL) < 0, "linuxk_close NULL");

    desc.name = "lxmock";
    desc.path = "/dev/lxmock";
    desc.driver = "lxtest";
    desc.type = LINUXK_DEV_CHAR;
    desc.flags = HAL_DEV_READABLE | HAL_DEV_WRITABLE | HAL_DEV_IOCTL;
    desc.ops = &fake_lx_ops;
    desc.ctx = &fake;
    CHECK(linuxk_register_device(NULL) < 0, "register NULL desc");
    CHECK(linuxk_register_device(&desc) > 0, "register linuxk device");
    CHECK(linuxk_register_device(&desc) < 0, "duplicate linuxk device");
    desc.path = "relative";
    CHECK(linuxk_register_device(&desc) < 0, "relative path rejected");
    desc.path = "/dev/lxmock2";
    desc.type = (linuxk_device_type_t)99;
    CHECK(linuxk_register_device(&desc) < 0, "invalid device type");
    desc.path = "/dev/lxmock";

    h = hal_device_open_flags("/dev/lxmock", SYS_O_RDWR);
    CHECK(h != NULL, "HAL open lxmock");
    if (h) {
        CHECK(fake.opens == 1 && fake.last_flags == SYS_O_RDWR,
              "adapter open translation");
        memset(buf, 0, sizeof(buf));
        CHECK(hal_device_read(h, buf, sizeof(buf)) == (int)sizeof(buf) &&
              buf[0] == 0x33 && fake.reads == 1,
              "adapter read translation");
        CHECK(hal_device_write(h, "xy", 2) == 2 && fake.writes == 1,
              "adapter write translation");
        CHECK(hal_device_ioctl(h, 0x1234, (void *)(uintptr_t)0xABC) == 0 &&
              fake.ioctls == 1 && fake.last_cmd == 0x1234u &&
              fake.last_arg == 0xABCu, "adapter ioctl translation");
        CHECK(hal_device_ioctl(h, 0x9999, NULL) < 0,
              "adapter ioctl passthrough error");
        CHECK(linuxk_unregister_device("/dev/lxmock") < 0,
              "unregister busy device refused");
        hal_device_close(h);
        CHECK(fake.releases == 1 && fake.last_fd == 7,
              "adapter release translation");
    }
    CHECK(linuxk_unregister_device("/dev/lxmock") == 0,
          "unregister linuxk device");
    CHECK(linuxk_unregister_device("/dev/lxmock") < 0,
          "double unregister rejected");

    CHECK(lcompat_symbol_lookup("linuxk_open", &value, &owner, &flags) == 1 &&
          value != 0 && owner == 0 && flags == 0,
          "builtin linuxk_open symbol");
    CHECK(lcompat_symbol_lookup("linuxk_read", NULL, NULL, NULL) == 1,
          "builtin linuxk_read symbol");
    CHECK(lcompat_symbol_lookup("missing_sym", NULL, NULL, NULL) == 0,
          "missing symbol lookup");
    CHECK(lcompat_symbol_register("test_sym", 1234, 7,
                                  LCOMPAT_SYMBOL_MODULE) == 0,
          "register module symbol");
    CHECK(lcompat_symbol_register("test_sym", 1, 8, 0) < 0,
          "duplicate symbol rejected");
    CHECK(lcompat_symbol_register("bad sym", 1, 7, 0) < 0,
          "invalid symbol name rejected");
    CHECK(lcompat_symbol_lookup("test_sym", &value, &owner, &flags) == 1 &&
          value == 1234 && owner == 7 &&
          flags == LCOMPAT_SYMBOL_MODULE, "lookup module symbol");
    CHECK(lcompat_symbol_unregister("test_sym", 8) < 0,
          "wrong owner unregister rejected");
    CHECK(lcompat_symbol_unregister("test_sym", 7) == 0,
          "owner unregister symbol");
    CHECK(lcompat_symbol_lookup("test_sym", NULL, NULL, NULL) == 0,
          "symbol removed after unregister");
    CHECK(lcompat_symbol_unregister_owner(0) < 0,
          "builtins protected from owner unregister");
    CHECK(lcompat_symbol_count() >= 6, "builtin symbol count");
    return 0;
}

static int check_modules(void)
{
    struct sys_lxmod_desc d;
    struct sys_lxmod_info info;
    uintptr_t value = 0;
    unsigned owner = 0, flags = 0;
    int base_id, mid_id, top_id;
    int loads_before;

    /* mid регистрируется раньше своей зависимости base */
    desc_init(&d, "mid", "/programs/lxmid.elf", 21, 1);
    desc_dep(&d, "base");
    desc_import(&d, "base_api");
    desc_export(&d, "mid_api");
    mid_id = lcompat_register_module(&d);
    CHECK(mid_id > 0, "register mid before base");

    desc_init(&d, "base", "/programs/lxbase.elf", 11, 1);
    desc_export(&d, "base_api");
    base_id = lcompat_register_module(&d);
    CHECK(base_id > 0, "register base");

    desc_init(&d, "top", "/programs/lxtop.elf", 31, 1);
    desc_dep(&d, "mid");
    desc_import(&d, "mid_api");
    desc_import(&d, "linuxk_open");
    desc_export(&d, "top_api");
    top_id = lcompat_register_module(&d);
    CHECK(top_id > 0, "register top");

    CHECK(lcompat_module_count() >= 3, "module count after register");
    CHECK(lcompat_register_module(&d) < 0, "duplicate module rejected");
    desc_init(&d, "badpath", "relative.elf", 0, 0);
    CHECK(lcompat_register_module(&d) < 0, "relative module path rejected");
    desc_init(&d, "badname", "/programs/x.elf", 0, 0);
    desc_export(&d, "bad sym");
    CHECK(lcompat_register_module(&d) < 0, "invalid export name rejected");
    desc_init(&d, "dupexport", "/programs/x.elf", 0, 0);
    desc_export(&d, "base_api");
    CHECK(lcompat_register_module(&d) < 0, "duplicate export rejected");

    desc_init(&d, "misdep", "/programs/x.elf", 0, 0);
    desc_dep(&d, "absent_dep");
    CHECK(lcompat_register_module(&d) > 0, "register module with absent dep");
    desc_init(&d, "cyca", "/programs/x.elf", 0, 0);
    desc_dep(&d, "cycb");
    CHECK(lcompat_register_module(&d) > 0, "register cyca");
    desc_init(&d, "cycb", "/programs/x.elf", 0, 0);
    desc_dep(&d, "cyca");
    CHECK(lcompat_register_module(&d) > 0, "register cycb");
    desc_init(&d, "badimp", "/programs/x.elf", 0, 0);
    desc_dep(&d, "base");
    desc_import(&d, "no_such_symbol");
    CHECK(lcompat_register_module(&d) > 0, "register badimp");

    CHECK(lcompat_load_module("unknown") < 0, "load unknown module fails");
    loads_before = mock_load_count;
    CHECK(lcompat_load_module("misdep") < 0, "missing dependency fails");
    CHECK(mock_load_count == loads_before,
          "missing dependency starts no process");
    CHECK(lcompat_load_module("cyca") < 0, "dependency cycle fails");
    CHECK(mock_load_count == loads_before, "cycle starts no process");
    CHECK(lcompat_load_module("badimp") < 0, "unresolved import fails");
    CHECK(mock_load_count == loads_before,
          "unresolved import prevalidated before loading deps");
    CHECK(usrdrv_info("base", &(struct sys_userdrv_info){0}) == 1,
          "base registered in usrdrv");
    {
        struct sys_userdrv_info ui;
        CHECK(usrdrv_info("base", &ui) == 1 &&
              ui.state == USRDRV_STATE_STOPPED,
              "base stays stopped after badimp failure");
    }

    mock_load_count = 0;
    memset(mock_load_order, 0, sizeof(mock_load_order));
    CHECK(lcompat_load_module("top") == 0, "load top with dependencies");
    CHECK(mock_load_count == 3, "three modules loaded in order");
    CHECK(strcmp(mock_load_order[0], "base") == 0 &&
          strcmp(mock_load_order[1], "mid") == 0 &&
          strcmp(mock_load_order[2], "top") == 0,
          "dependency load order base -> mid -> top");
    CHECK(lcompat_symbol_lookup("base_api", NULL, &owner, NULL) == 1 &&
          owner == (unsigned)base_id, "base_api symbol owner");
    CHECK(lcompat_symbol_lookup("mid_api", NULL, &owner, NULL) == 1 &&
          owner == (unsigned)mid_id, "mid_api symbol owner");
    CHECK(lcompat_symbol_lookup("top_api", NULL, &owner, NULL) == 1 &&
          owner == (unsigned)top_id, "top_api symbol owner");
    CHECK(lcompat_symbol_lookup("top_api", &value, &owner, &flags) == 1 &&
          value == 0 && flags == LCOMPAT_SYMBOL_MODULE,
          "module export symbol flags");
    CHECK(lcompat_module_info("base", &info) == 1 &&
          info.state == LCOMPAT_STATE_RUNNING && info.pid > 0,
          "base running info");
    {
        unsigned base_seq = info.load_seq;
        CHECK(lcompat_module_info("mid", &info) == 1 &&
              info.state == LCOMPAT_STATE_RUNNING &&
              info.deps_loaded == 1 && info.load_seq > base_seq,
              "mid running after base");
        {
            unsigned mid_seq = info.load_seq;
            CHECK(lcompat_module_info("top", &info) == 1 &&
                  info.state == LCOMPAT_STATE_RUNNING &&
                  info.dep_count == 1 && info.deps_loaded == 1 &&
                  info.import_count == 2 && info.export_count == 1 &&
                  info.load_seq > mid_seq,
                  "top info and load sequence");
        }
    }
    CHECK(lcompat_module_info("top", &info) == 1 &&
          info.usrdrv_id > 0 && info.path[0] == '/',
          "top usrdrv id and path");

    CHECK(lcompat_load_module("top") == 0, "second load is no-op");
    CHECK(mock_load_count == 3, "second load starts no extra process");

    CHECK(lcompat_unload_module("unknown") < 0,
          "unload unknown module fails");
    loads_before = mock_unload_count;
    CHECK(lcompat_unload_module("mid") < 0,
          "unload module with running dependent refused");
    CHECK(mock_unload_count == loads_before,
          "refused unload does not call usrdrv");
    CHECK(lcompat_unload_module("top") == 0, "unload top");
    CHECK(lcompat_symbol_lookup("top_api", NULL, NULL, NULL) == 0,
          "top exports removed on unload");
    CHECK(lcompat_unload_module("mid") == 0, "unload mid after top");
    CHECK(lcompat_unload_module("base") == 0, "unload base after mid");
    CHECK(lcompat_symbol_lookup("base_api", NULL, NULL, NULL) == 0 &&
          lcompat_symbol_lookup("mid_api", NULL, NULL, NULL) == 0,
          "dependent exports removed");

    mock_load_count = 0;
    memset(mock_load_order, 0, sizeof(mock_load_order));
    CHECK(lcompat_load_module("top") == 0, "reload top after unload");
    CHECK(mock_load_count == 3 &&
          strcmp(mock_load_order[0], "base") == 0 &&
          strcmp(mock_load_order[2], "top") == 0,
          "reload restores dependency order");
    CHECK(lcompat_symbol_lookup("top_api", NULL, NULL, NULL) == 1,
          "reload re-registers exports");

    /* Прямая выгрузка через usrdrv + lcompat_poll снимает символы. */
    CHECK(usrdrv_unload("top") == 0, "external usrdrv unload top");
    lcompat_poll();
    CHECK(lcompat_symbol_lookup("top_api", NULL, NULL, NULL) == 0,
          "lcompat_poll removes exports of stopped module");
    CHECK(lcompat_unload_module("mid") == 0 && lcompat_unload_module("base") == 0,
          "unload remaining modules after poll");

    return 0;
}

int main(void)
{
    mock_reset();
    hal_init();
    lcompat_init();
    CHECK(lcompat_ready() == 1, "lcompat_ready");
    check_translator();
    check_modules();

    if (failures) {
        fprintf(stderr, "FAIL: lcompat host test (%u failures)\n", failures);
        return 1;
    }
    printf("PASS: Linux driver compatibility translator, modules, deps and "
           "symbols (%u checks)\n", checks);
    return 0;
}
