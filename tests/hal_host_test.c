/* Host test for the basic HAL (TODO 2.1.1): device registry,
 * hal_device_open/close/ioctl/read/write and the devfs bridge/fallback. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/hal.h"
#include "kernel/syscall.h"
#include "drivers/filesystem/devfs.h"

#define MOCK_FD_MAX 64
#define MOCK_FD_FIRST 3

typedef struct mock_fd {
    int used;
    int kind;   /* 1 = null, 2 = zero, 3 = pattern */
    int access; /* flags & 3 */
} mock_fd_t;

static mock_fd_t mock_fds[MOCK_FD_MAX];
static int mock_open_calls;
static int mock_close_calls;
static int mock_read_calls;
static int mock_write_calls;
static int mock_ioctl_calls;
static int mock_last_flags;
static int mock_last_fd;
static int mock_last_request;
static const char *mock_last_path;
static void *mock_last_arg;
static int mock_open_fail;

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

static void mock_reset(void)
{
    memset(mock_fds, 0, sizeof(mock_fds));
    mock_open_calls = 0;
    mock_close_calls = 0;
    mock_read_calls = 0;
    mock_write_calls = 0;
    mock_ioctl_calls = 0;
    mock_last_flags = 0;
    mock_last_fd = -1;
    mock_last_request = 0;
    mock_last_path = NULL;
    mock_last_arg = NULL;
    mock_open_fail = 0;
}

static mock_fd_t *mock_lookup(int fd)
{
    if (fd < MOCK_FD_FIRST || fd >= MOCK_FD_MAX || !mock_fds[fd].used)
        return NULL;
    return &mock_fds[fd];
}

int devfs_device_open(const char *path, int flags)
{
    int kind = 0;
    int fd;

    mock_open_calls++;
    mock_last_path = path;
    mock_last_flags = flags;
    if (mock_open_fail || !path)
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
    mock_fd_t *h = mock_lookup(fd);

    mock_read_calls++;
    mock_last_fd = fd;
    if (!h || h->access == 1 || (!buf && count))
        return -1;
    if (h->kind == 1)
        return 0;
    if (count > 0x7FFFFFFFu)
        return -1;
    if (h->kind == 2)
        memset(buf, 0, count);
    else
        memset(buf, 0x5A, count);
    return (int)count;
}

int devfs_device_write(int fd, const void *buf, uint32_t count)
{
    mock_fd_t *h = mock_lookup(fd);

    mock_write_calls++;
    mock_last_fd = fd;
    if (!h || h->access == 0 || (!buf && count))
        return -1;
    if (count > 0x7FFFFFFFu)
        return -1;
    return (int)count;
}

int devfs_device_ioctl(int fd, int request, void *arg)
{
    mock_fd_t *h = mock_lookup(fd);

    mock_ioctl_calls++;
    mock_last_fd = fd;
    mock_last_request = request;
    mock_last_arg = arg;
    if (!h)
        return -1;
    return request == DELTA_DEV_IOCTL_FLUSH ? 0 : -1;
}

int devfs_device_close(int fd)
{
    mock_fd_t *h = mock_lookup(fd);

    mock_close_calls++;
    mock_last_fd = fd;
    if (!h)
        return -1;
    memset(h, 0, sizeof(*h));
    return 0;
}

typedef struct fake_dev {
    int opens;
    int closes;
    int reads;
    int writes;
    int ioctls;
    int last_flags;
    int last_fd;
    int last_request;
    void *last_arg;
    int fail_open;
    int backend_fd;
} fake_dev_t;

static int fake_open(void *ctx, int flags)
{
    fake_dev_t *f = (fake_dev_t *)ctx;

    if (!f)
        return -1;
    f->opens++;
    f->last_flags = flags;
    if (f->fail_open)
        return -1;
    return f->backend_fd;
}

static int fake_close(void *ctx, int fd)
{
    fake_dev_t *f = (fake_dev_t *)ctx;

    if (!f)
        return -1;
    f->closes++;
    f->last_fd = fd;
    return 0;
}

static int fake_read(void *ctx, int fd, void *buf, uint32_t count)
{
    fake_dev_t *f = (fake_dev_t *)ctx;

    if (!f || (!buf && count))
        return -1;
    f->reads++;
    f->last_fd = fd;
    if (buf)
        memset(buf, 'R', count);
    return (int)count;
}

static int fake_write(void *ctx, int fd, const void *buf, uint32_t count)
{
    fake_dev_t *f = (fake_dev_t *)ctx;

    if (!f || (!buf && count))
        return -1;
    f->writes++;
    f->last_fd = fd;
    return (int)count;
}

static int fake_ioctl(void *ctx, int fd, int request, void *arg)
{
    fake_dev_t *f = (fake_dev_t *)ctx;

    if (!f)
        return -1;
    f->ioctls++;
    f->last_fd = fd;
    f->last_request = request;
    f->last_arg = arg;
    if (request != 0x1234)
        return -1;
    if (arg)
        *(int *)arg = 77;
    return 0;
}

static void test_registry_and_builtins(void)
{
    hal_device_info_t info;
    hal_device_t *h;
    char buf[8];
    unsigned i;
    hal_device_t *handles[HAL_MAX_HANDLES];

    hal_init();
    CHECK(hal_ready() == 1, "hal_ready after init");
    CHECK(hal_device_count() == 2, "two builtin devices registered");
    CHECK(hal_device_is_registered("/dev/null") == 1,
          "/dev/null registered");
    CHECK(hal_device_is_registered("/dev/zero") == 1,
          "/dev/zero registered");
    CHECK(hal_device_is_registered("/dev/missing") == 0,
          "missing path not registered");

    memset(&info, 0, sizeof(info));
    CHECK(hal_device_info_at(0, &info) == 1 &&
          strcmp(info.name, "null") == 0 &&
          strcmp(info.path, "/dev/null") == 0 &&
          strcmp(info.driver, "devfs") == 0 &&
          info.type == HAL_DEVICE_CHAR &&
          (info.flags & HAL_DEV_READABLE) &&
          (info.flags & HAL_DEV_WRITABLE) &&
          (info.flags & HAL_DEV_IOCTL),
          "builtin null info");
    CHECK(hal_device_info_at(1, &info) == 1 &&
          strcmp(info.name, "zero") == 0 &&
          strcmp(info.path, "/dev/zero") == 0,
          "builtin zero info");
    CHECK(hal_device_info_at(2, &info) == 0, "info_at out of range");
    CHECK(hal_device_info_at(0, NULL) == 0, "info_at NULL output");
    CHECK(hal_device_is_registered(NULL) == 0, "NULL path not registered");

    mock_reset();
    h = hal_device_open("/dev/null");
    CHECK(h != NULL, "open builtin /dev/null");
    CHECK(mock_open_calls == 1 && mock_last_path &&
          strcmp(mock_last_path, "/dev/null") == 0 &&
          mock_last_flags == SYS_O_RDONLY,
          "HAL open forwards path and default RDONLY flags");
    CHECK(hal_device_read(h, buf, sizeof(buf)) == 0,
          "/dev/null read returns EOF");
    CHECK(hal_device_write(h, "x", 1) < 0,
          "/dev/null write rejected on read-only handle");
    CHECK(hal_device_ioctl(h, DELTA_DEV_IOCTL_FLUSH, NULL) == 0,
          "HAL ioctl delegates FLUSH");
    CHECK(hal_device_ioctl(h, 0x777, NULL) < 0,
          "HAL ioctl unknown request rejected");
    hal_device_close(h);
    CHECK(mock_close_calls == 1, "HAL close delegates to devfs");
    CHECK(hal_device_ioctl(h, DELTA_DEV_IOCTL_FLUSH, NULL) < 0,
          "closed HAL handle is invalid");

    h = hal_device_open_flags("/dev/zero", SYS_O_RDWR);
    CHECK(h != NULL && mock_last_flags == SYS_O_RDWR,
          "open /dev/zero with explicit flags");
    memset(buf, 0xAA, sizeof(buf));
    CHECK(hal_device_read(h, buf, 4) == 4 && buf[0] == 0 && buf[3] == 0,
          "/dev/zero read returns zeros through HAL");
    CHECK(hal_device_write(h, "abc", 3) == 3,
          "/dev/zero write through RDWR HAL handle");
    hal_device_close(h);

    mock_reset();
    h = hal_device_open("/dev/mock");
    CHECK(h != NULL, "fallback opens unregistered devfs path");
    memset(buf, 0, sizeof(buf));
    CHECK(hal_device_read(h, buf, 4) == 4 && buf[0] == (char)0x5A,
          "fallback read delegates to devfs");
    CHECK(hal_device_write(h, "x", 1) < 0,
          "fallback RDONLY handle rejects write");
    hal_device_close(h);

    mock_reset();
    mock_open_fail = 1;
    CHECK(hal_device_open("/dev/null") == NULL,
          "backend open failure returns NULL");
    mock_open_fail = 0;

    mock_reset();
    for (i = 0; i < HAL_MAX_HANDLES; i++) {
        handles[i] = hal_device_open("/dev/null");
        CHECK(handles[i] != NULL, "open handle %u", i);
    }
    CHECK(hal_device_open("/dev/null") == NULL,
          "handle table exhaustion returns NULL");
    for (i = 0; i < HAL_MAX_HANDLES; i++) {
        if (handles[i])
            hal_device_close(handles[i]);
    }
}

static void test_custom_device(void)
{
    fake_dev_t fake;
    hal_device_info_t info;
    hal_device_t *h1;
    hal_device_t *h2;
    hal_device_ops_t ops;
    hal_device_ops_t bad_ops;
    hal_device_desc_t desc;
    hal_device_desc_t bad;
    char buf[8];
    int value = 0;
    int id;

    memset(&fake, 0, sizeof(fake));
    fake.backend_fd = 9;
    ops.open = fake_open;
    ops.close = fake_close;
    ops.read = fake_read;
    ops.write = fake_write;
    ops.ioctl = fake_ioctl;

    desc.name = "fake";
    desc.path = "/dev/fake";
    desc.driver = "fakedrv";
    desc.type = HAL_DEVICE_CHAR;
    desc.flags = HAL_DEV_READABLE | HAL_DEV_WRITABLE | HAL_DEV_IOCTL;
    desc.ops = &ops;
    desc.ctx = &fake;

    id = hal_register_device(&desc);
    CHECK(id > 0, "register custom device");
    CHECK(hal_device_count() == 3, "device count after registration");
    memset(&info, 0, sizeof(info));
    CHECK(hal_device_info_at(2, &info) == 1 &&
          strcmp(info.name, "fake") == 0 &&
          strcmp(info.path, "/dev/fake") == 0 &&
          strcmp(info.driver, "fakedrv") == 0 &&
          info.type == HAL_DEVICE_CHAR &&
          info.flags == desc.flags,
          "custom device info");

    CHECK(hal_register_device(NULL) == -1, "NULL descriptor rejected");
    bad = desc;
    bad.name = "null";
    bad.path = "/dev/other";
    CHECK(hal_register_device(&bad) == -1, "duplicate name rejected");
    bad = desc;
    bad.name = "other";
    bad.path = "/dev/null";
    CHECK(hal_register_device(&bad) == -1, "duplicate path rejected");
    bad = desc;
    bad.name = "badpath";
    bad.path = "dev/bad";
    CHECK(hal_register_device(&bad) == -1, "relative path rejected");
    bad = desc;
    bad.name = "";
    CHECK(hal_register_device(&bad) == -1, "empty name rejected");
    bad = desc;
    bad.ops = NULL;
    CHECK(hal_register_device(&bad) == -1, "NULL ops rejected");
    bad_ops = ops;
    bad_ops.open = NULL;
    bad = desc;
    bad.name = "badopen";
    bad.path = "/dev/badopen";
    bad.ops = &bad_ops;
    CHECK(hal_register_device(&bad) == -1, "ops without open rejected");

    h1 = hal_device_open_flags("/dev/fake", SYS_O_RDWR);
    CHECK(h1 != NULL, "open registered custom device");
    CHECK(fake.opens == 1 && fake.last_flags == SYS_O_RDWR,
          "custom open callback receives flags");
    CHECK(hal_device_ioctl(h1, 0x1234, &value) == 0 && value == 77 &&
          fake.ioctls == 1 && fake.last_request == 0x1234 &&
          fake.last_arg == &value && fake.last_fd == 9,
          "custom ioctl callback and context");
    CHECK(hal_device_ioctl(h1, 0x9999, NULL) < 0,
          "custom ioctl error propagated");
    CHECK(hal_device_read(h1, buf, 4) == 4 && buf[0] == 'R' &&
          fake.reads == 1 && fake.last_fd == 9,
          "custom read callback");
    CHECK(hal_device_write(h1, "abc", 3) == 3 && fake.writes == 1 &&
          fake.last_fd == 9, "custom write callback");

    h2 = hal_device_open("/dev/fake");
    CHECK(h2 != NULL && fake.opens == 2 && fake.last_flags == SYS_O_RDONLY,
          "second open uses default flags");
    CHECK(hal_unregister_device("/dev/fake") == -1,
          "cannot unregister open device");
    hal_device_close(h1);
    CHECK(fake.closes == 1 && fake.last_fd == 9,
          "custom close callback");
    CHECK(hal_unregister_device("/dev/fake") == -1,
          "still busy after one close");

    fake.fail_open = 1;
    CHECK(hal_device_open("/dev/fake") == NULL,
          "failed custom open returns NULL");
    CHECK(fake.opens == 3, "open callback attempted before failure");
    fake.fail_open = 0;

    hal_device_close(h2);
    CHECK(fake.closes == 2, "second custom close");
    CHECK(hal_unregister_device("/dev/fake") == 0,
          "unregister after all handles closed");
    CHECK(hal_device_is_registered("/dev/fake") == 0 &&
          hal_device_count() == 2,
          "unregistered device removed from registry");
    CHECK(hal_unregister_device("/dev/fake") == -1,
          "unregister missing device fails");

    CHECK(hal_device_ioctl(NULL, 0, NULL) == -1,
          "NULL HAL handle ioctl rejected");
    CHECK(hal_device_read(NULL, buf, 1) == -1,
          "NULL HAL handle read rejected");
    CHECK(hal_device_write(NULL, "x", 1) == -1,
          "NULL HAL handle write rejected");
    hal_device_close(NULL);
}

int main(void)
{
    test_registry_and_builtins();
    test_custom_device();
    hal_init();
    CHECK(hal_device_count() == 2, "hal_init resets registry");

    if (failures) {
        fprintf(stderr, "%u checks, %u failures\n", checks, failures);
        return 1;
    }
    printf("PASS: HAL device registry, open/close/ioctl and devfs bridge (%u checks)\n",
           checks);
    return 0;
}
