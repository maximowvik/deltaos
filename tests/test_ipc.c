/* tests/test_ipc.c — host-тест IPC (1.6.1). */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/ipc.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int test_pipes(void)
{
    char buf[16];
    int p = ipc_pipe_create();
    CHECK(p > 0, "pipe create");
    CHECK(ipc_pipe_write(p, "hello", 5) == 5, "pipe write");
    CHECK(ipc_pipe_read(p, buf, 5) == 5 && memcmp(buf, "hello", 5) == 0,
          "pipe read");
    CHECK(ipc_pipe_close_write(p) == 0, "pipe close write");
    CHECK(ipc_pipe_read(p, buf, sizeof(buf)) == 0, "pipe EOF");
    CHECK(ipc_pipe_close_read(p) == 0, "pipe close read");
    CHECK(ipc_pipe_read(p, buf, 1) == -1, "pipe invalid after close");
    CHECK(ipc_pipe_write(p, "x", 1) == -1, "pipe write invalid");
    return 0;
}

static int test_signals(void)
{
    int sig = 0;
    uint32_t h = 0;

    ipc_init();
    CHECK(ipc_signal_set(5, IPC_SIGUSR1, 0x401234u) == 0, "signal set");
    CHECK(ipc_signal_send(5, IPC_SIGUSR1) == 0, "signal send");
    CHECK(ipc_signal_take(5, &sig, &h) == 1 && sig == IPC_SIGUSR1 &&
          h == 0x401234u, "signal take");
    CHECK(ipc_signal_take(5, &sig, &h) == 0, "signal pending cleared");
    CHECK(ipc_signal_send(5, IPC_SIGUSR2) == 0, "signal send usr2");
    CHECK(ipc_signal_set(5, IPC_SIGUSR2, 0x402000u) == 0, "signal set usr2");
    CHECK(ipc_signal_take(5, &sig, &h) == 1 && sig == IPC_SIGUSR2 &&
          h == 0x402000u, "signal take usr2");
    CHECK(ipc_signal_send(5, 0) == -1 && ipc_signal_send(0, 1) == -1,
          "signal validation");
    ipc_process_exit(5);
    CHECK(ipc_signal_take(5, &sig, &h) == 0, "signal cleanup");
    return 0;
}

static int test_shm(void)
{
    uint32_t size = 0, pages = 0;
    uint64_t *phys = (uint64_t *)malloc(IPC_SHM_MAX_PAGES * sizeof(uint64_t));
    int id = ipc_shm_create(0x1111, 8192);
    int id2;
    if (!phys)
        return 1;

    CHECK(id > 0, "shm create");
    CHECK(ipc_shm_get_info(id, &size, &pages, phys) == 0 &&
          size == 8192 && pages == 2, "shm info");
    CHECK(phys[0] != 0 && phys[1] != 0 && phys[0] != phys[1],
          "shm physical pages");
    id2 = ipc_shm_create(0x1111, 4096);
    CHECK(id2 == id, "shm lookup by key");
    CHECK(ipc_shm_create(0x1111, 16384) == -1, "shm key size overflow");
    CHECK(ipc_shm_add_attach(id, 7, 0x7E0000u) == 0, "shm attach 7");
    CHECK(ipc_shm_add_attach(id, 8, 0x7E2000u) == 0, "shm attach 8");
    CHECK(ipc_shm_find_attach(7, 0x7E0000u, &id2, &pages) == 0 &&
          id2 == id && pages == 2, "shm find attach");
    CHECK(ipc_shm_destroy(id) == 0, "shm destroy with attaches");
    CHECK(ipc_shm_get_info(id, &size, &pages, phys) == -1,
          "deleted shm not attachable");
    CHECK(ipc_shm_remove_attach(7, 0x7E0000u, &id2, &pages) == 0,
          "shm remove attach 7");
    CHECK(ipc_shm_remove_attach(8, 0x7E2000u, &id2, &pages) == 0,
          "shm remove attach 8");
    CHECK(ipc_shm_get_info(id, &size, &pages, phys) == -1,
          "shm freed after last detach");
    /* Большой shm > старых 64 КиБ (IPC_SHM_MAX_PAGES увеличен). */
    id = ipc_shm_create(0x2223, 160u * 1024u);
    CHECK(id > 0 && ipc_shm_get_info(id, &size, &pages, 0) == 0 &&
          size == 160u * 1024u && pages == 40u, "large shm create");
    CHECK(ipc_shm_get_page(id, 0, &phys[0]) == 0 && phys[0] != 0 &&
          ipc_shm_get_page(id, 39, &phys[39]) == 0 && phys[39] != 0 &&
          ipc_shm_get_page(id, 40, &phys[40]) == -1, "shm page access");
    CHECK(ipc_shm_destroy(id) == 0, "large shm destroy");
    id = ipc_shm_create(0x2222, 4096);
    CHECK(id > 0, "shm recreate");
    CHECK(ipc_shm_add_attach(id, 9, 0x7E0000u) == 0, "shm attach 9");
    ipc_shm_process_exit(9);
    CHECK(ipc_shm_find_attach(9, 0x7E0000u, &id2, &pages) == -1,
          "shm process exit detaches");
    CHECK(ipc_shm_destroy(id) == 0, "shm destroy after process exit");
    free(phys);
    return 0;
}

static int test_mq(void)
{
    ipc_msg_t msg;
    int id = ipc_mq_create(0x55, 3);
    char buf[8];

    CHECK(id > 0, "mq create");
    CHECK(ipc_mq_recv(id, 0, &msg) == 0, "mq empty");
    CHECK(ipc_mq_send(id, 1, "one", 3) == 0, "mq send one");
    CHECK(ipc_mq_send(id, 2, "two", 3) == 0, "mq send two");
    CHECK(ipc_mq_recv(id, 2, &msg) == 1 && msg.type == 2 && msg.len == 3 &&
          memcmp(msg.data, "two", 3) == 0, "mq recv by type");
    CHECK(ipc_mq_recv(id, 0, &msg) == 1 && msg.type == 1 &&
          memcmp(msg.data, "one", 3) == 0, "mq recv remaining");
    CHECK(ipc_mq_send(id, 1, "x", IPC_MSG_MAX + 1u) == -1,
          "mq oversize rejected");
    (void)buf;
    CHECK(ipc_mq_destroy(id) == 0, "mq destroy");
    CHECK(ipc_mq_send(id, 1, "x", 1) == -1, "mq destroyed invalid");
    id = ipc_mq_create(0x66, 4);
    CHECK(id > 0, "mq recreate");
    ipc_process_exit(4);
    CHECK(ipc_mq_destroy(id) == -1, "mq owner exit cleanup");
    return 0;
}

static int test_mailbox(void)
{
    ipc_msg_t msg;
    int32_t sender = -1;
    int32_t exit_payload[2] = { 42, 7 };
    ipc_init();
    CHECK(ipc_mail_recv(7, 0, &msg) == -1, "mailbox absent");
    CHECK(ipc_mail_send(0, 1, "x", 1) == -1, "mailbox bad pid");
    CHECK(ipc_mail_has(7, 0) == 0, "mailbox has empty");
    CHECK(ipc_mail_send(7, 1, "one", 3) == 0, "mailbox send");
    CHECK(ipc_mail_send_ex(7, 2, "two", 3, 42) == 0, "mailbox send ex");
    CHECK(ipc_mail_send(7, 1, "x", IPC_MSG_MAX + 1u) == -1,
          "mailbox oversize rejected");
    CHECK(ipc_mail_has(7, 0) == 1 && ipc_mail_has(7, 1) == 1 &&
          ipc_mail_has(7, 2) == 1 && ipc_mail_has(7, 99) == 0,
          "mailbox has by type without consuming");
    CHECK(ipc_mail_recv_from(7, 2, &msg, &sender) == 1 && msg.type == 2 &&
          msg.len == 3 && sender == 42 && memcmp(msg.data, "two", 3) == 0,
          "mailbox recv from preserves sender");
    CHECK(ipc_mail_recv(7, 0, &msg) == 1 && msg.type == 1 &&
          memcmp(msg.data, "one", 3) == 0, "mailbox recv remaining");
    CHECK(ipc_mail_recv(7, 0, &msg) == 0, "mailbox empty");
    CHECK(ipc_mail_has(7, 0) == 0, "mailbox has empty after recv");
    CHECK(ipc_mail_watch_exit(9) == 0, "exit watcher register");
    ipc_mail_notify_process_exit(42, 7);
    CHECK(ipc_mail_recv_from(9, IPC_MAIL_TYPE_PROC_EXIT, &msg, &sender) == 1 &&
          msg.len == sizeof(exit_payload) && sender == 0 &&
          memcmp(msg.data, exit_payload, sizeof(exit_payload)) == 0,
          "process exit notification delivered");
    CHECK(ipc_mail_watch_exit(0) == 0, "exit watcher clear");
    ipc_mail_process_exit(7);
    CHECK(ipc_mail_recv(7, 0, &msg) == -1, "mailbox exit cleanup");
    ipc_init();
    return 0;
}

int main(void)
{
    ipc_init();
    if (test_pipes() != 0)
        return 1;
    if (test_signals() != 0)
        return 1;
    if (test_shm() != 0)
        return 1;
    if (test_mq() != 0)
        return 1;
    if (test_mailbox() != 0)
        return 1;
    printf("PASS: IPC pipes, signals, shared memory, message queues and mailboxes\n");
    return 0;
}
