/* usrdrvtest — интеграционная проверка user-space драйверов (TODO 2.1.2):
 * версионирование, загрузка/выгрузка, sandbox и crash recovery. */

#include "libdelta.h"

static int fails;

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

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

static int wait_state(const char *name, int state, unsigned tries)
{
    struct sys_userdrv_info info;

    for (unsigned i = 0; i < tries; i++) {
        if (delta_userdrv_info(name, &info) == 1 && info.state == state)
            return 1;
        delta_sleep(10);
    }
    return 0;
}

static int wait_denials(const char *name, unsigned min_denials,
                        unsigned tries)
{
    struct sys_userdrv_info info;

    for (unsigned i = 0; i < tries; i++) {
        if (delta_userdrv_info(name, &info) == 1 &&
            info.sandbox_denials >= min_denials)
            return 1;
        delta_sleep(10);
    }
    return 0;
}

static int check_invalid_registrations(void)
{
    const char *path = "/programs/udrv.elf";

    check(delta_userdrv_register("bad", "abc", path,
                                 USRDRV_ABI_VERSION, 0) < 0,
          "register invalid version");
    check(delta_userdrv_register("bad", "1", path,
                                 USRDRV_ABI_VERSION, 0) < 0,
          "register version requires major.minor");
    check(delta_userdrv_register("bad", "1.2.3.4", path,
                                 USRDRV_ABI_VERSION, 0) < 0,
          "register version with four parts");
    check(delta_userdrv_register("bad", "1.0", "programs/udrv.elf",
                                 USRDRV_ABI_VERSION, 0) < 0,
          "register relative path");
    check(delta_userdrv_register("bad", "1.0", path,
                                 USRDRV_ABI_VERSION + 1, 0) < 0,
          "register wrong ABI version");
    check(delta_userdrv_register("bad", "1.0", path,
                                 USRDRV_ABI_VERSION,
                                 USRDRV_RESTART_LIMIT + 1) < 0,
          "register max_restarts above limit");
    return 0;
}

int delta_main(unsigned drive)
{
    struct sys_userdrv_info info;
    int id, pid;

    (void)drive;

    say("usrdrv: versioning, sandbox and crash recovery\n");

    check(delta_userdrv_info("missing", &info) == 0,
          "info unknown driver returns 0");
    check_invalid_registrations();

    /* Регистрация, отказ от равной/меньшей версии, загрузка и выгрузка. */
    id = delta_userdrv_register("udrv", "1.0.0", "/programs/udrv.elf",
                                USRDRV_ABI_VERSION, 2);
    check(id > 0, "register udrv 1.0.0");
    check(delta_userdrv_register("udrv", "1.0.0", "/programs/udrv.elf",
                                 USRDRV_ABI_VERSION, 2) < 0,
          "same version rejected");
    check(delta_userdrv_register("udrv", "0.9.9", "/programs/udrv.elf",
                                 USRDRV_ABI_VERSION, 2) < 0,
          "downgrade rejected");
    check(delta_userdrv_info("udrv", &info) == 1 &&
          info.id == (uint32_t)id &&
          str_eq(info.version, "1.0.0") &&
          str_eq(info.path, "/programs/udrv.elf") &&
          info.state == USRDRV_STATE_STOPPED,
          "info after register");

    check(delta_userdrv_load("missing", 0) < 0,
          "load unknown driver fails");
    check(delta_userdrv_unload("missing") < 0,
          "unload unknown driver fails");

    pid = delta_userdrv_load("udrv", 0);
    check(pid > 0, "load udrv");
    check(delta_userdrv_info("udrv", &info) == 1 &&
          info.state == USRDRV_STATE_RUNNING && info.pid == pid,
          "udrv running after load");
    check(delta_userdrv_load("udrv", 0) < 0, "double load rejected");
    check(delta_userdrv_register("udrv", "2.0.0", "/programs/udrv.elf",
                                 USRDRV_ABI_VERSION, 2) < 0,
          "update while running rejected");
    check(delta_userdrv_unload("udrv") == 0, "unload udrv");
    check(wait_state("udrv", USRDRV_STATE_STOPPED, 500),
          "udrv stopped after unload");
    check(delta_userdrv_info("udrv", &info) == 1 &&
          info.pid == 0 && info.crashes == 0 && info.restarts == 0 &&
          info.sandbox_denials == 0,
          "clean udrv unload stats");

    /* Обновление версии после остановки и повторная загрузка. */
    id = delta_userdrv_register("udrv", "2.0.0", "/programs/udrv.elf",
                                USRDRV_ABI_VERSION, 2);
    check(id > 0, "update udrv to 2.0.0");
    check(delta_userdrv_info("udrv", &info) == 1 &&
          str_eq(info.version, "2.0.0"),
          "udrv version updated");
    pid = delta_userdrv_load("udrv", 0);
    check(pid > 0, "reload updated udrv");
    check(delta_userdrv_unload("udrv") == 0, "unload updated udrv");
    check(wait_state("udrv", USRDRV_STATE_STOPPED, 500),
          "updated udrv stopped");

    /* Sandbox: запрещённые syscalls возвращают -1 и учитываются. */
    check(delta_userdrv_register("sandboxdrv", "1.0.0", "/programs/udrv.elf",
                                 USRDRV_ABI_VERSION, 0) > 0,
          "register sandboxdrv");
    pid = delta_userdrv_load("sandboxdrv", 2);
    check(pid > 0, "load sandboxdrv mode 2");
    check(wait_denials("sandboxdrv", 2, 500),
          "sandbox denials counted");
    check(delta_userdrv_info("sandboxdrv", &info) == 1 &&
          info.state == USRDRV_STATE_RUNNING &&
          info.crashes == 0 && info.restarts == 0,
          "sandbox driver remained running");
    check(delta_userdrv_unload("sandboxdrv") == 0, "unload sandboxdrv");
    check(wait_state("sandboxdrv", USRDRV_STATE_STOPPED, 500),
          "sandboxdrv stopped");
    check(delta_userdrv_info("sandboxdrv", &info) == 1 &&
          info.pid == 0 && info.sandbox_denials >= 2 &&
          info.crashes == 0,
          "sandbox unload stats");

    /* Crash recovery: 3 запуска (исходный + 2 перезапуска), затем FAILED. */
    check(delta_userdrv_register("crashdrv", "1.0.0", "/programs/udrv.elf",
                                 USRDRV_ABI_VERSION, 2) > 0,
          "register crashdrv");
    pid = delta_userdrv_load("crashdrv", 1);
    check(pid > 0, "load crashdrv mode 1");
    check(wait_state("crashdrv", USRDRV_STATE_FAILED, 1000),
          "crashdrv reached FAILED");
    check(delta_userdrv_info("crashdrv", &info) == 1 &&
          info.state == USRDRV_STATE_FAILED && info.pid == 0 &&
          info.crashes == 3 && info.restarts == 2 &&
          info.last_status == 42,
          "crashdrv recovery statistics");

    if (fails) {
        say("USERDRV TEST: FAIL\n");
        return 1;
    }
    say("USERDRV TEST: PASS\n");
    return 0;
}
