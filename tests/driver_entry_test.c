/* Host test for drivers/common/driver_entry.{h,c} and DELTA_DRIVER_REGISTER. */
#include <stdio.h>
#include <string.h>

#include "driver_entry.h"
#include "kernel/syscall.h"

static int init_arg = -1;
static int init_ret = 0;
static int exit_calls = 0;
static int ipc_calls = 0;

int delta_ipc_recv(unsigned type, void *data, unsigned capacity)
{
    (void)data;
    (void)capacity;
    if (type != USRDRV_MSG_UNLOAD)
        return -1;
    ipc_calls++;
    return ipc_calls >= 2 ? 0 : -1;
}

int delta_ipc_wait(unsigned type, unsigned timeout_ms)
{
    (void)type;
    (void)timeout_ms;
    return 1;
}

void delta_sleep(unsigned milliseconds)
{
    (void)milliseconds;
}

void delta_yield(void)
{
}

static int test_init(unsigned arg)
{
    init_arg = (int)arg;
    return init_ret;
}

static void test_exit(void)
{
    exit_calls++;
}

DELTA_DRIVER_REGISTER("testdrv", "1.2.3", "net", test_init, test_exit);

extern int delta_main(unsigned arg);

static int checks;
static int fails;

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

int main(void)
{
    int rc;

    check(strcmp(delta_driver_descriptor.name, "testdrv") == 0,
          "descriptor name");
    check(strcmp(delta_driver_descriptor.version, "1.2.3") == 0,
          "descriptor version");
    check(strcmp(delta_driver_descriptor.type, "net") == 0,
          "descriptor type");
    check(delta_driver_descriptor.init == test_init,
          "descriptor init");
    check(delta_driver_descriptor.exit == test_exit,
          "descriptor exit");

    init_arg = -1;
    init_ret = 0;
    exit_calls = 0;
    ipc_calls = 0;
    rc = delta_main(7u);
    check(rc == 0, "successful init returns 0 after unload");
    check(init_arg == 7, "init receives arg");
    check(ipc_calls >= 2, "driver waits for USRDRV_MSG_UNLOAD");
    check(exit_calls == 1, "exit callback called once");

    init_arg = -1;
    init_ret = 5;
    exit_calls = 0;
    ipc_calls = 0;
    rc = delta_main(9u);
    check(rc == 5, "failing init returns its error code");
    check(init_arg == 9, "failing init receives arg");
    check(ipc_calls == 0, "failing init does not wait for unload");
    check(exit_calls == 0, "failing init does not call exit");

    if (fails) {
        printf("DRIVER ENTRY TEST: FAIL (%d/%d)\n", fails, checks);
        return 1;
    }
    printf("PASS: %d checks (driver entry / DELTA_DRIVER_REGISTER)\n", checks);
    return 0;
}
