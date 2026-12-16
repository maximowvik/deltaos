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

    check(delta_stat_into("/system/KERNEL.BIN", &info) == 1, "stat_into kernel.bin");
    check(info.type == OBJ_TYPE_FILE, "kernel.bin type file");
    check(info.reserved == 0, "kernel.bin reserved zero");
    check(str_eq(info.name, "KERNEL.BIN"), "kernel.bin name");
    check(info.size > 0, "kernel.bin size");
    check((info.permissions & VFS_PERM_READ) != 0, "kernel.bin readable");
    check(delta_is_file("/system/KERNEL.BIN") == 1, "is_file kernel.bin");
    check(delta_is_directory("/system/KERNEL.BIN") == 0, "not directory kernel.bin");
    check(delta_get_type("/system/KERNEL.BIN") == OBJ_TYPE_FILE, "get_type kernel.bin");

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
    check(delta_is_directory("/programs/debug/testmenu.elf") == 0,
          "elf not directory");
    check(delta_is_file("/programs/debug/testmenu.elf") == 1, "is_file elf");
    check(delta_get_type("/programs/debug/testmenu.elf") == OBJ_TYPE_FILE,
          "get_type elf");
    check(delta_stat("/programs/debug/testmenu.elf") != 0,
          "stat absolute debug elf");
    check(delta_stat("testmenu.elf") != 0 ||
          delta_stat("programs/debug/testmenu.elf") != 0,
          "stat relative elf");

    check(delta_stat("/no-such-vfs-object") == 0, "missing stat null");
    check(delta_get_type("/no-such-vfs-object") == OBJ_TYPE_UNKNOWN,
          "missing type unknown");
    check(delta_is_file("/no-such-vfs-object") == 0, "missing is_file");
    check(delta_stat_into("/no-such-vfs-object", &info) == 0,
          "missing stat_into");
    check(info.type == OBJ_TYPE_UNKNOWN, "missing out unknown");

    {
        char vname[24];
        char vol[32];
        int d, found = 0;
        for (d = 0; d < BLOCK_DRIVE_COUNT; d++) {
            if (!block_present(d))
                continue;
            block_name(d, vname, sizeof(vname));
            if (!vname[0])
                continue;
            {
                unsigned n = 0;
                while (vname[n] && n + 2 < sizeof(vol)) {
                    vol[n] = vname[n];
                    n++;
                }
                vol[n++] = ':';
                vol[n] = '\0';
            }
            if (delta_stat_into(vol, &info) && info.type == OBJ_TYPE_VOLUME) {
                check((info.flags & VFS_OBJ_FLAG_VOLUME) != 0, "volume flag");
                check(info.reserved == 0, "volume reserved zero");
                check(str_eq(info.name, vol), "volume name");
                check(info.size > 0, "volume size");
                check((info.permissions & VFS_PERM_READ) != 0,
                      "volume readable");
                check(delta_get_type(vol) == OBJ_TYPE_VOLUME,
                      "volume get_type");
                check(delta_is_file(vol) == 0, "volume not file");
                found = 1;
                break;
            }
        }
        check(found, "volume stat");
    }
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
