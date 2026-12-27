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

static int test_zero_copy(void)
{
    ipc_msg_t msg;
    ipc_zc_delivery_t d;
    uint32_t size = 0, pages = 0;
    int id2 = 0;
    uint32_t pages2 = 0;
    uint8_t *p;
    int shm, shm2;
    unsigned i;

    ipc_init();
    shm = ipc_shm_create(0u, 4096u);
    CHECK(shm > 0, "zc shm create");
    CHECK(ipc_shm_set_owner(shm, 10) == 0, "zc shm owner");
    CHECK(ipc_shm_add_attach(shm, 10, 0x70000000u) == 0,
          "zc sender attach");
    p = (uint8_t *)ipc_shm_host_ptr(shm);
    CHECK(p != 0, "zc host backing");
    for (i = 0u; i < 1000u; i++)
        p[64u + i] = (uint8_t)((i * 7u) & 0xFFu);
    CHECK(ipc_mail_send_zc(20, 0x77u, shm, 64u, 1000u, 10) == 0,
          "zc send >512 bytes");
    CHECK(ipc_mail_send_zc(20, 0x78u, shm, 4000u, 200u, 10) == -1,
          "zc send offset overflow rejected");
    CHECK(ipc_mail_send_zc(20, 0x78u, 999, 0u, 1u, 10) == -1,
          "zc send bad shm rejected");
    CHECK(ipc_mail_recv(20, 0x77u, &msg) == 0,
          "legacy recv skips zero-copy message");
    CHECK(ipc_shm_remove_attach(10, 0x70000000u, 0, 0) == 0,
          "zc sender detach");
    CHECK(ipc_shm_destroy(shm) == 0, "zc sender destroy while held");
    CHECK(ipc_shm_get_info(shm, &size, &pages, 0) == 0 &&
          size == 4096u && pages == 1u, "held shm stays alive");
    CHECK(ipc_zc_recv_map(20, 0x77u, &d) == 1, "zc recv map");
    CHECK(d.type == 0x77u && d.length == 1000u && d.offset == 64u &&
          d.sender_pid == 10 && d.shm_id == (uint32_t)shm &&
          d.virt != 0u && d.pages == 1u && (d.flags & IPC_MSG_F_ZC) != 0u,
          "zc delivery descriptor");
    CHECK(p[64u] == 0u && p[64u + 999u] == (uint8_t)((999u * 7u) & 0xFFu),
          "zc payload bytes preserved zero-copy");
    CHECK(ipc_zc_recv_map(20, 0x77u, &d) == 0,
          "zc mailbox empty after recv");
    CHECK(ipc_shm_remove_attach(20, d.virt, &id2, &pages2) == 0 &&
          id2 == shm && pages2 == 1u, "zc receiver detach mapped segment");
    CHECK(ipc_shm_add_attach(shm, 30, 0x71000000u) == -1,
          "zc shm freed after receiver detach");
    shm2 = ipc_shm_create(0u, 4096u);
    CHECK(shm2 > 0, "zc shm recreate");
    CHECK(ipc_shm_destroy(shm2) == 0, "zc shm cleanup");
    ipc_init();
    return 0;
}

static void zero_sqe(ipc_ring_sqe_t *s)
{
    uint8_t *p = (uint8_t *)s;
    unsigned i;

    for (i = 0u; i < (unsigned)sizeof(*s); i++)
        p[i] = 0u;
}

static int test_ipc_ring(void)
{
    uint32_t rid10 = 0, rid20 = 0, v10 = 0, v20 = 0;
    uint32_t bad_id = 0, bad_virt = 0;
    ipc_ring_hdr_t *h10, *h20;
    ipc_ring_sqe_t *sq;
    ipc_ring_cqe_t *cq;
    int shm, id2 = 0;
    uint32_t pages2 = 0;
    uint8_t *p;
    unsigned i;
    int rc;

    ipc_init();
    CHECK(ipc_ring_setup(10, 8u, &rid10, &v10) == 0 &&
          rid10 > 0u && v10 != 0u, "ring setup sender");
    CHECK(ipc_ring_setup(20, 8u, &rid20, &v20) == 0 &&
          rid20 > 0u && v20 != 0u && rid20 != rid10,
          "ring setup receiver");
    CHECK(ipc_ring_setup(10, 3u, &bad_id, &bad_virt) == -1,
          "ring rejects non-power-of-two entries");
    CHECK(ipc_ring_setup(10, 128u, &bad_id, &bad_virt) == -1,
          "ring rejects too many entries");
    h10 = (ipc_ring_hdr_t *)ipc_ring_host_base((int)rid10);
    h20 = (ipc_ring_hdr_t *)ipc_ring_host_base((int)rid20);
    CHECK(h10 != 0 && h20 != 0 && h10->magic == IPC_RING_MAGIC &&
          h10->version == IPC_RING_VERSION && h10->entries == 8u &&
          h10->cq_entries == 16u, "ring header fields");

    shm = ipc_shm_create(0u, 4096u);
    CHECK(shm > 0, "ring shm create");
    CHECK(ipc_shm_set_owner(shm, 10) == 0, "ring shm owner");
    CHECK(ipc_shm_add_attach(shm, 10, 0x71000000u) == 0,
          "ring shm sender attach");
    p = (uint8_t *)ipc_shm_host_ptr(shm);
    CHECK(p != 0, "ring shm backing");
    for (i = 0u; i < 1000u; i++)
        p[64u + i] = (uint8_t)((i ^ 0x5Au) & 0xFFu);

    /* Асинхронный RECV_ZC остаётся в kernel pending без CQE. */
    sq = ipc_ring_sq(h20);
    zero_sqe(&sq[0]);
    sq[0].op = IPC_RING_OP_RECV_ZC;
    sq[0].type = 0x55u;
    sq[0].user_data = 0xAAAAu;
    ipc_ring_barrier();
    ipc_ring_store32(&h20->sq_tail, 1u);
    rc = ipc_ring_enter(20, (int)rid20, 1u, 0u, 0u);
    CHECK(rc == 0, "ring pending recv enter");
    CHECK(ipc_ring_load32(&h20->cq_tail) == 0u,
          "ring recv not completed without message");

    /* SEND_ZC завершает и свой SQE, и ожидающий RECV_ZC получателя. */
    sq = ipc_ring_sq(h10);
    zero_sqe(&sq[0]);
    sq[0].op = IPC_RING_OP_SEND_ZC;
    sq[0].dst_pid = 20;
    sq[0].type = 0x55u;
    sq[0].shm_id = (uint32_t)shm;
    sq[0].offset = 64u;
    sq[0].length = 1000u;
    sq[0].user_data = 0xBBBBu;
    ipc_ring_barrier();
    ipc_ring_store32(&h10->sq_tail, 1u);
    rc = ipc_ring_enter(10, (int)rid10, 1u, 0u, 0u);
    CHECK(rc >= 1, "ring send enter");
    cq = ipc_ring_cq(h10);
    CHECK(cq[0].user_data == 0xBBBBu && cq[0].result == 1000 &&
          cq[0].type == 0x55u && cq[0].shm_id == (uint32_t)shm &&
          cq[0].offset == 64u, "ring send completion");
    CHECK(ipc_ring_load32(&h20->cq_tail) == 1u,
          "ring recv completed asynchronously on send");
    cq = ipc_ring_cq(h20);
    CHECK(cq[0].user_data == 0xAAAAu && cq[0].result == 1000 &&
          cq[0].sender_pid == 10 && cq[0].type == 0x55u &&
          cq[0].length == 1000u && cq[0].shm_id == (uint32_t)shm &&
          cq[0].offset == 64u && cq[0].virt != 0u && cq[0].pages == 1u,
          "ring zero-copy recv completion descriptor");
    CHECK(p[64u] == (uint8_t)(0u ^ 0x5Au) &&
          p[64u + 999u] == (uint8_t)((999u ^ 0x5Au) & 0xFFu),
          "ring zero-copy payload preserved");

    CHECK(ipc_shm_remove_attach(10, 0x71000000u, 0, 0) == 0,
          "ring sender detach");
    CHECK(ipc_shm_destroy(shm) == 0, "ring sender destroy while receiver maps");
    CHECK(ipc_shm_remove_attach(20, cq[0].virt, &id2, &pages2) == 0 &&
          id2 == shm && pages2 == 1u, "ring receiver detach mapped segment");
    CHECK(ipc_shm_add_attach(shm, 30, 0x72000000u) == -1,
          "ring shm freed after receiver detach");

    CHECK(ipc_ring_enter(999, (int)rid10, 0u, 0u, 0u) == -1,
          "ring wrong owner rejected");
    CHECK(ipc_ring_destroy(10, (int)rid10) == 0, "ring destroy sender");
    CHECK(ipc_ring_destroy(20, (int)rid20) == 0, "ring destroy receiver");
    CHECK(ipc_ring_enter(10, (int)rid10, 0u, 0u, 0u) == -1,
          "ring destroyed invalid");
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
    if (test_zero_copy() != 0)
        return 1;
    if (test_ipc_ring() != 0)
        return 1;
    printf("PASS: IPC pipes, signals, shared memory, message queues, mailboxes, zero-copy and rings\n");
    return 0;
}
