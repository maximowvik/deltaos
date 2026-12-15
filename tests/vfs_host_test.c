/* Host test for VFS layer and typed objects (TODO 1.7.1). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "drivers/filesystem/vfs.h"
#include "drivers/filesystem/fs.h"

extern int test_disk_open(const char *path);
extern void test_disk_close(void);
extern int test_disk_available;

static unsigned checks, failures;

void print_string(const char *s, unsigned short fg, unsigned short bg)
{
    (void)s; (void)fg; (void)bg;
}

void print_dec(unsigned int n, unsigned short fg, unsigned short bg)
{
    (void)n; (void)fg; (void)bg;
}

#define CHECK(condition, ...) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

static int fake_stat(void *ctx, const char *path, object_info_t *out)
{
    (void)ctx;
    vfs_object_info_init(out);
    if (strcmp(path, "/dev") == 0) {
        out->type = OBJ_TYPE_DIRECTORY;
        out->flags = VFS_OBJ_FLAG_DIRECTORY;
        out->permissions = VFS_PERM_READ | VFS_PERM_EXEC;
        strcpy(out->name, "dev");
        return 1;
    }
    if (strcmp(path, "/dev/keyboard") == 0) {
        out->type = OBJ_TYPE_DEVICE;
        out->permissions = VFS_PERM_READ | VFS_PERM_WRITE;
        strcpy(out->name, "keyboard");
        return 1;
    }
    if (strcmp(path, "/dev/sda") == 0) {
        out->type = OBJ_TYPE_BLOCKDEV;
        out->permissions = VFS_PERM_READ | VFS_PERM_WRITE;
        out->size = 1024;
        strcpy(out->name, "sda");
        return 1;
    }
    if (strcmp(path, "/dev/pipe0") == 0) {
        out->type = OBJ_TYPE_PIPE;
        out->permissions = VFS_PERM_READ | VFS_PERM_WRITE;
        strcpy(out->name, "pipe0");
        return 1;
    }
    if (strcmp(path, "/dev/socket0") == 0) {
        out->type = OBJ_TYPE_SOCKET;
        out->permissions = VFS_PERM_READ | VFS_PERM_WRITE;
        strcpy(out->name, "socket0");
        return 1;
    }
    return 0;
}

struct fake_list_state {
    int seen_keyboard;
    int seen_sda;
    int count;
};

static void fake_list_cb(const object_info_t *info, void *ctx)
{
    struct fake_list_state *st = (struct fake_list_state *)ctx;
    st->count++;
    if (strcmp(info->name, "keyboard") == 0 &&
        info->type == OBJ_TYPE_DEVICE)
        st->seen_keyboard = 1;
    if (strcmp(info->name, "sda") == 0 &&
        info->type == OBJ_TYPE_BLOCKDEV)
        st->seen_sda = 1;
}

static int fake_list(void *ctx, const char *path, vfs_list_cb cb, void *cb_ctx)
{
    object_info_t a, b;

    (void)ctx;
    if (strcmp(path, "/dev") != 0 || !cb)
        return 0;
    fake_stat(0, "/dev/keyboard", &a);
    fake_stat(0, "/dev/sda", &b);
    cb(&a, cb_ctx);
    cb(&b, cb_ctx);
    return 1;
}

static const vfs_ops_t fake_ops = {
    "fake",
    fake_stat,
    fake_list
};

struct vfs_list_state {
    int seen_dir;
    int seen_file;
    uint32_t file_size;
};

static void test_vfs_list_cb(const object_info_t *info, void *ctx)
{
    struct vfs_list_state *st = (struct vfs_list_state *)ctx;
    if (info->type == OBJ_TYPE_DIRECTORY &&
        strcmp(info->name, "BETA") == 0)
        st->seen_dir = 1;
    if (info->type == OBJ_TYPE_FILE &&
        strcmp(info->name, "FILE.TXT") == 0) {
        st->seen_file = 1;
        st->file_size = info->size;
    }
}

int main(int argc, char **argv)
{
    object_info_t info;
    struct vfs_list_state ls;
    struct fake_list_state fls;
    unsigned i;

    if (argc != 2 || !test_disk_open(argv[1])) {
        fprintf(stderr, "usage: %s TEMPORARY_FAT_IMAGE\n", argv[0]);
        return 2;
    }

    CHECK(fs_change_dir("/") == 1, "mount root volume");
    CHECK(fs_mkdir_path("/ALPHA") == 1, "create /ALPHA");
    CHECK(fs_mkdir_path("/ALPHA/BETA") == 1, "create /ALPHA/BETA");
    CHECK(fs_write_file_full("/ALPHA/FILE.TXT", "hello-vfs", 9) == 1,
          "create /ALPHA/FILE.TXT");

    vfs_init();
    CHECK(vfs_mount_count() == 1, "vfs_init mounts root");

    vfs_object_info_init(&info);
    info.type = OBJ_TYPE_DEVICE;
    info.reserved = 123;
    vfs_object_info_init(&info);
    CHECK(info.type == OBJ_TYPE_UNKNOWN && info.reserved == 0 &&
          info.name[0] == '\0', "object_info_init clears struct");

    CHECK(vfs_stat("/ALPHA", &info) == 1, "stat /ALPHA");
    CHECK(info.type == OBJ_TYPE_DIRECTORY, " /ALPHA type dir");
    CHECK(info.reserved == 0, "/ALPHA reserved zero");
    CHECK((info.flags & VFS_OBJ_FLAG_DIRECTORY) != 0, "/ALPHA dir flag");
    CHECK((info.permissions & VFS_PERM_READ) != 0 &&
          (info.permissions & VFS_PERM_EXEC) != 0 &&
          (info.permissions & VFS_PERM_WRITE) != 0, "/ALPHA permissions");
    CHECK(strcmp(info.name, "ALPHA") == 0, "/ALPHA name");

    CHECK(vfs_stat("/ALPHA/FILE.TXT", &info) == 1, "stat file");
    CHECK(info.type == OBJ_TYPE_FILE, "file type");
    CHECK(info.size == 9, "file size=9");
    CHECK(info.reserved == 0, "file reserved zero");
    CHECK(strcmp(info.name, "FILE.TXT") == 0, "file name");
    CHECK(info.permissions == (VFS_PERM_READ | VFS_PERM_WRITE),
          "file permissions");
    CHECK((info.flags & VFS_OBJ_FLAG_DIRECTORY) == 0, "file not directory flag");
    CHECK(info.modified > 0, "FAT modified timestamp converted");

    CHECK(vfs_get_type("/ALPHA") == OBJ_TYPE_DIRECTORY, "get_type dir");
    CHECK(vfs_get_type("/ALPHA/FILE.TXT") == OBJ_TYPE_FILE, "get_type file");
    CHECK(vfs_is_directory("/ALPHA") == 1, "is_directory");
    CHECK(vfs_is_file("/ALPHA/FILE.TXT") == 1, "is_file");
    CHECK(vfs_is_file("/ALPHA") == 0, "dir is not file");
    CHECK(vfs_get_type("/NOPE") == OBJ_TYPE_UNKNOWN, "missing type unknown");
    CHECK(vfs_stat("/NOPE", &info) == 0 && info.type == OBJ_TYPE_UNKNOWN &&
          info.reserved == 0, "missing stat resets out");

    memset(&ls, 0, sizeof(ls));
    CHECK(vfs_list_dir("/ALPHA", test_vfs_list_cb, &ls) == 1, "list /ALPHA");
    CHECK(ls.seen_dir && ls.seen_file && ls.file_size == 9,
          "list entries typed");
    CHECK(vfs_list_dir("/NOPE", test_vfs_list_cb, &ls) == 0, "list missing fails");
    CHECK(vfs_list_dir("sda:", test_vfs_list_cb, &ls) == 0, "list volume locator fails");
    CHECK(vfs_stat("sda:", &info) == 1, "stat volume sda:");
    CHECK(info.type == OBJ_TYPE_VOLUME, "volume type");
    CHECK((info.flags & VFS_OBJ_FLAG_VOLUME) != 0, "volume flag");
    CHECK(info.reserved == 0, "volume reserved zero");
    CHECK(strcmp(info.name, "sda:") == 0, "volume name");
    CHECK(info.size > 0, "volume size");
    CHECK((info.permissions & VFS_PERM_READ) != 0, "volume readable");
    CHECK(vfs_get_type("sda:") == OBJ_TYPE_VOLUME, "volume get_type");
    CHECK(vfs_is_file("sda:") == 0, "volume not file");
    CHECK(vfs_stat("sdz:", &info) == 0 && info.type == OBJ_TYPE_UNKNOWN,
          "invalid volume rejected");
    CHECK(vfs_stat("sda99:", &info) == 0, "invalid partition rejected");

    CHECK(vfs_mount("/dev", &fake_ops, 0) == 0, "mount /dev");
    CHECK(vfs_mount_count() == 2, "mount count 2");
    CHECK(vfs_mount("/dev", &fake_ops, 0) == -1, "duplicate mount rejected");
    CHECK(vfs_mount("dev", &fake_ops, 0) == -1, "relative mount rejected");
    CHECK(vfs_mount("/dev/", &fake_ops, 0) == -1, "trailing slash rejected");
    CHECK(vfs_mount("/null", 0, 0) == -1, "null ops rejected");
    CHECK(vfs_stat("/dev/keyboard", &info) == 1 &&
          info.type == OBJ_TYPE_DEVICE && vfs_is_device("/dev/keyboard") == 1 &&
          vfs_is_blockdev("/dev/keyboard") == 0, "device object");
    CHECK(vfs_stat("/dev/sda", &info) == 1 &&
          info.type == OBJ_TYPE_BLOCKDEV && vfs_is_blockdev("/dev/sda") == 1 &&
          info.size == 1024, "blockdev object");
    CHECK(vfs_get_type("/dev/pipe0") == OBJ_TYPE_PIPE, "pipe type");
    CHECK(vfs_get_type("/dev/socket0") == OBJ_TYPE_SOCKET, "socket type");
    memset(&fls, 0, sizeof(fls));
    CHECK(vfs_list_dir("/dev", fake_list_cb, &fls) == 1 &&
          fls.count == 2 && fls.seen_keyboard && fls.seen_sda,
          "fake list typed objects");
    CHECK(vfs_stat("/dev/nope", &info) == 0 && info.type == OBJ_TYPE_UNKNOWN,
          "fake missing resets out");
    CHECK(strcmp(vfs_type_name(OBJ_TYPE_FILE), "file") == 0 &&
          strcmp(vfs_type_name(OBJ_TYPE_DIRECTORY), "directory") == 0 &&
          strcmp(vfs_type_name(OBJ_TYPE_VOLUME), "volume") == 0 &&
          strcmp(vfs_type_name(OBJ_TYPE_DEVICE), "device") == 0 &&
          strcmp(vfs_type_name(OBJ_TYPE_BLOCKDEV), "blockdev") == 0 &&
          strcmp(vfs_type_name(OBJ_TYPE_UNKNOWN), "unknown") == 0,
          "type names");
    CHECK(vfs_unmount("/dev") == 0 && vfs_mount_count() == 1, "unmount /dev");
    CHECK(vfs_stat("/dev/keyboard", &info) == 0, "unmounted path missing");
    CHECK(vfs_unmount("/dev") == -1, "unmount missing fails");

    for (i = 0; i < VFS_MAX_MOUNTS - 1; i++) {
        char prefix[16];
        snprintf(prefix, sizeof(prefix), "/m%u", i);
        CHECK(vfs_mount(prefix, &fake_ops, 0) == 0, "fill mount table");
    }
    CHECK(vfs_mount_count() == VFS_MAX_MOUNTS, "mount table full");
    CHECK(vfs_mount("/overflow", &fake_ops, 0) == -1, "mount overflow rejected");
    CHECK(vfs_unmount("/") == 0, "unmount root allowed");
    CHECK(vfs_stat("/ALPHA", &info) == 0, "no root backend after unmount");

    test_disk_close();
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
