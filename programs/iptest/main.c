/* iptest — проверка IPC: pipes, signals, shared memory, message queues. */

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

static int str_eq_len(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static volatile int got_sig;
static void signal_handler(int sig)
{
    got_sig = sig;
}

static void test_pipe(void)
{
    int fds[2] = {0, 0};
    char buf[16];

    check(delta_pipe(fds) == 0, "pipe create");
    check(fds[0] >= 3 && fds[1] >= 3 && fds[0] != fds[1], "pipe fds");
    if (fds[0] >= 3 && fds[1] >= 3) {
        check(fs_write(fds[1], "hello", 5) == 5, "pipe write");
        for (int i = 0; i < (int)sizeof(buf); i++)
            buf[i] = 0;
        check(fs_read(fds[0], buf, 5) == 5 && str_eq_len(buf, "hello", 5),
              "pipe read");
        check(fs_close(fds[1]) == 0, "pipe close write");
        check(fs_read(fds[0], buf, sizeof(buf)) == 0, "pipe EOF");
        check(fs_close(fds[0]) == 0, "pipe close read");
    }
}

static void test_signals(void)
{
    int parent, pid, st = 0, r;

    got_sig = 0;
    check(delta_signal(IPC_SIGUSR1, signal_handler) == 0, "signal set self");
    check(delta_kill(delta_getpid(), IPC_SIGUSR1) == 0, "kill self");
    check(got_sig == IPC_SIGUSR1, "signal self delivery");

    got_sig = 0;
    check(delta_signal(IPC_SIGUSR2, signal_handler) == 0, "signal set child");
    parent = delta_getpid();
    pid = delta_fork();
    if (pid == 0) {
        delta_kill(parent, IPC_SIGUSR2);
        delta_posix_exit(0);
    }
    check(pid > 0, "signal fork");
    r = delta_wait(pid, &st);
    check(r == pid && st == 0, "signal child wait");
    check(got_sig == IPC_SIGUSR2, "signal child->parent delivery");
}

static void test_shm(void)
{
    int shmid, pid, st = 0, r;
    volatile int *shm;

    shmid = delta_shm_create(0x1234, 4096);
    check(shmid > 0, "shm create");
    shm = (volatile int *)delta_shm_attach(shmid);
    check(shm != 0, "shm attach parent");
    if (!shm)
        return;
    *shm = 7;
    pid = delta_fork();
    if (pid == 0) {
        volatile int *c = (volatile int *)delta_shm_attach(shmid);
        if (!c)
            delta_posix_exit(1);
        if (*c != 7) {
            delta_shm_detach((void *)c);
            delta_posix_exit(2);
        }
        *c = 42;
        delta_shm_detach((void *)c);
        delta_posix_exit(0);
    }
    check(pid > 0, "shm fork");
    r = delta_wait(pid, &st);
    check(r == pid, "shm child wait");
    check(*shm == 42, "shm child write visible to parent");
    check(delta_shm_detach((void *)shm) == 0, "shm detach parent");
    check(delta_shm_destroy(shmid) == 0, "shm destroy");
}

static void test_mq(void)
{
    int mq, pid, st = 0, r, n;
    char buf[32];

    mq = delta_mq_create(0x777);
    check(mq > 0, "mq create");
    if (mq <= 0)
        return;
    pid = delta_fork();
    if (pid == 0) {
        delta_mq_send(mq, 7, "child-msg", 9);
        delta_posix_exit(0);
    }
    check(pid > 0, "mq fork");
    r = delta_wait(pid, &st);
    check(r == pid && st == 0, "mq child wait");
    n = delta_mq_recv(mq, 7, buf, sizeof(buf));
    check(n == 9 && str_eq_len(buf, "child-msg", 9), "mq child->parent");

    check(delta_mq_send(mq, 1, "one", 3) == 0, "mq send one");
    check(delta_mq_send(mq, 2, "two", 3) == 0, "mq send two");
    n = delta_mq_recv(mq, 2, buf, sizeof(buf));
    check(n == 3 && str_eq_len(buf, "two", 3), "mq receive by type");
    n = delta_mq_recv(mq, 1, buf, sizeof(buf));
    check(n == 3 && str_eq_len(buf, "one", 3), "mq receive remaining");
    check(delta_mq_recv(mq, 0, buf, sizeof(buf)) < 0, "mq empty");
    check(delta_mq_destroy(mq) == 0, "mq destroy");
}

int delta_main(unsigned drive)
{
    (void)drive;
    test_pipe();
    test_signals();
    test_shm();
    test_mq();
    if (fails) {
        say("IPC TEST: FAIL\n");
        return 1;
    }
    say("IPC TEST: PASS pipes=1 signals=2 shm=1 mq=2\n");
    return 0;
}
