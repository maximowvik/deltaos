/* vfstest — проверка VFS и типизированных объектов (TODO 1.7.1). */

#include "libdelta.h"

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static int fails;

static void check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
}

static int str_eq(const char *a, const char *b)
{
    if (!a || !b)
        return a == b;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

int delta_main(unsigned drive)
{
    object_info_t info;
    object_info_t saved;
    object_info_t *p;

    (void)drive;

    check(delta_stat_into("/BOOT.BIN", &info) == 1, "stat_into boot.bin");
    check(info.type == OBJ_TYPE_FILE, "boot.bin type file");
    check(info.reserved == 0, "boot.bin reserved zero");
    check(str_eq(info.name, "BOOT.BIN"), "boot.bin name");
    check(info.size > 0, "boot.bin size");
    check((info.permissions & VFS_PERM_READ) != 0, "boot.bin readable");
    check(delta_is_file("/BOOT.BIN") == 1, "is_file boot.bin");
    check(delta_is_directory("/BOOT.BIN") == 0, "not directory boot.bin");
    check(delta_get_type("/BOOT.BIN") == OBJ_TYPE_FILE, "get_type boot.bin");

    p = delta_stat("/programs");
    check(p != 0, "delta_stat pointer");
    if (p) {
        saved = *p;
        check(saved.type == OBJ_TYPE_DIRECTORY, "programs directory");
        check((saved.flags & VFS_OBJ_FLAG_DIRECTORY) != 0,
              "programs directory flag");
        check((saved.permissions & VFS_PERM_READ) != 0 &&
              (saved.permissions & VFS_PERM_EXEC) != 0,
              "programs directory perms");
        check(saved.reserved == 0, "programs reserved zero");
        check(str_eq(saved.name, "programs"), "programs name");
    }
    check(delta_is_directory("/programs/vfstest.elf") == 0,
          "elf not directory");
    check(delta_is_file("/programs/vfstest.elf") == 1, "is_file elf");
    check(delta_get_type("/programs/vfstest.elf") == OBJ_TYPE_FILE,
          "get_type elf");
    check(delta_stat("/programs/vfstest.elf") != 0, "stat relative/absolute elf");
    check(delta_stat("vfstest.elf") != 0, "stat relative elf");

    check(delta_stat("/no-such-vfs-object") == 0, "missing stat null");
    check(delta_get_type("/no-such-vfs-object") == OBJ_TYPE_UNKNOWN,
          "missing type unknown");
    check(delta_is_file("/no-such-vfs-object") == 0, "missing is_file");
    check(delta_stat_into("/no-such-vfs-object", &info) == 0,
          "missing stat_into");
    check(info.type == OBJ_TYPE_UNKNOWN, "missing out unknown");

    check(delta_stat_into("sda:", &info) == 1, "volume stat");
    check(info.type == OBJ_TYPE_VOLUME, "volume type");
    check((info.flags & VFS_OBJ_FLAG_VOLUME) != 0, "volume flag");
    check(info.reserved == 0, "volume reserved zero");
    check(str_eq(info.name, "sda:"), "volume name");
    check(info.size > 0, "volume size");
    check((info.permissions & VFS_PERM_READ) != 0, "volume readable");
    check(delta_get_type("sda:") == OBJ_TYPE_VOLUME, "volume get_type");
    check(delta_is_file("sda:") == 0, "volume not file");
    check(delta_stat("sdz:") == 0, "invalid volume");
    check(delta_get_type("sdz:") == OBJ_TYPE_UNKNOWN,
          "invalid volume unknown");

    if (fails) {
        say("VFS TEST: FAIL\n");
        return 1;
    }
    say("VFS TEST: PASS file=1 dir=1 volume=1 unknown=1 info=1\n");
    return 0;
}
