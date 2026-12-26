/* kernel/ipc.c — pipes, signals, shared memory и message queues (1.6.1). */

#include "ipc.h"

#include <stddef.h>

#ifdef IPC_HOST_TEST
#include <stdlib.h>

static uint64_t *ipc_shm_alloc_phys(uint32_t pages)
{
    return (uint64_t *)calloc(pages, sizeof(uint64_t));
}

static void ipc_shm_free_phys(uint64_t *phys)
{
    free(phys);
}

static uint32_t g_host_next_phys = 0x100000u;

static uint64_t ipc_alloc_page(void)
{
    uint32_t p = g_host_next_phys;
    g_host_next_phys += 4096u;
    return p;
}

static void ipc_free_page(uint64_t phys)
{
    (void)phys;
}

static void ipc_yield(void)
{
}
#else
#include "heap.h"
#include "sched.h"
#include "physmem.h"
#include "process.h"

static uint64_t *ipc_shm_alloc_phys(uint32_t pages)
{
    return (uint64_t *)kzalloc(pages * (uint32_t)sizeof(uint64_t));
}

static void ipc_shm_free_phys(uint64_t *phys)
{
    kfree(phys);
}

static uint64_t ipc_alloc_page(void)
{
    return alloc_page();
}

static void ipc_free_page(uint64_t phys)
{
    free_page(phys);
}

static void ipc_yield(void)
{
    if (!sched_block_wait(0u, 0, 0u, 1u))
        sched_yield();
}
#endif

/* Очереди сообщений хранят слоты в куче: статические массивы
 * g_mails/g_mqs при IPC_MSG_MAX=512 раздували BSS ядра сверх
 * ограничения 0x9F000. */
static ipc_msg_t *ipc_msg_array_alloc(void)
{
#ifdef IPC_HOST_TEST
    return (ipc_msg_t *)calloc(IPC_MQ_SLOTS, sizeof(ipc_msg_t));
#else
    return (ipc_msg_t *)kzalloc(IPC_MQ_SLOTS * (uint32_t)sizeof(ipc_msg_t));
#endif
}

static ipc_msg_t *ipc_mail_array_alloc(void)
{
#ifdef IPC_HOST_TEST
    return (ipc_msg_t *)calloc(IPC_MAIL_SLOTS, sizeof(ipc_msg_t));
#else
    return (ipc_msg_t *)kzalloc(IPC_MAIL_SLOTS * (uint32_t)sizeof(ipc_msg_t));
#endif
}

static void ipc_msg_array_free(ipc_msg_t *arr)
{
#ifdef IPC_HOST_TEST
    free(arr);
#else
    kfree(arr);
#endif
}

/* --- Pipes ------------------------------------------------------------- */

typedef struct ipc_pipe {
    int used;
    int readers;
    int writers;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint8_t buf[IPC_PIPE_BUF];
} ipc_pipe_t;

static ipc_pipe_t g_pipes[IPC_PIPE_MAX];

static ipc_pipe_t *pipe_lookup(int id)
{
    if (id < 1 || id > IPC_PIPE_MAX)
        return 0;
    if (!g_pipes[id - 1].used)
        return 0;
    return &g_pipes[id - 1];
}

int ipc_pipe_create(void)
{
    for (int i = 0; i < IPC_PIPE_MAX; i++) {
        if (!g_pipes[i].used) {
            ipc_pipe_t *p = &g_pipes[i];
            p->used = 1;
            p->readers = 1;
            p->writers = 1;
            p->head = p->tail = p->count = 0;
            return i + 1;
        }
    }
    return -1;
}

int ipc_pipe_read(int id, void *buf, uint32_t len)
{
    ipc_pipe_t *p;
    uint8_t *dst = (uint8_t *)buf;
    uint32_t n, i;

    if (!buf || len == 0)
        return -1;
    p = pipe_lookup(id);
    if (!p)
        return -1;
    while (p->count == 0) {
        if (p->writers == 0)
            return 0;
        ipc_yield();
        if (!p->used)
            return -1;
    }
    n = len < p->count ? len : p->count;
    for (i = 0; i < n; i++) {
        dst[i] = p->buf[p->tail];
        p->tail = (p->tail + 1) % IPC_PIPE_BUF;
    }
    p->count -= n;
    return (int)n;
}

int ipc_pipe_write(int id, const void *buf, uint32_t len)
{
    const uint8_t *src = (const uint8_t *)buf;
    ipc_pipe_t *p;
    uint32_t written = 0;

    if (!buf && len)
        return -1;
    if (len == 0)
        return 0;
    p = pipe_lookup(id);
    if (!p || p->readers == 0)
        return -1;
    while (written < len) {
        uint32_t free_space, chunk, i;
        if (p->readers == 0)
            return written ? (int)written : -1;
        while (p->count == IPC_PIPE_BUF) {
            if (p->readers == 0)
                return written ? (int)written : -1;
            ipc_yield();
            if (!p->used)
                return written ? (int)written : -1;
        }
        free_space = IPC_PIPE_BUF - p->count;
        chunk = len - written;
        if (chunk > free_space)
            chunk = free_space;
        for (i = 0; i < chunk; i++) {
            p->buf[p->head] = src[written + i];
            p->head = (p->head + 1) % IPC_PIPE_BUF;
        }
        p->count += chunk;
        written += chunk;
    }
    return (int)written;
}

int ipc_pipe_close_read(int id)
{
    ipc_pipe_t *p = pipe_lookup(id);
    if (!p)
        return -1;
    if (p->readers > 0)
        p->readers--;
    if (p->readers == 0 && p->writers == 0)
        p->used = 0;
    return 0;
}

int ipc_pipe_close_write(int id)
{
    ipc_pipe_t *p = pipe_lookup(id);
    if (!p)
        return -1;
    if (p->writers > 0)
        p->writers--;
    if (p->readers == 0 && p->writers == 0)
        p->used = 0;
    return 0;
}

int ipc_pipe_dup(int id, int pipe_dir)
{
    ipc_pipe_t *p = pipe_lookup(id);

    if (!p)
        return -1;
    if (pipe_dir == 1) {
        if (p->readers >= 0x7FFFFFFF)
            return -1;
        p->readers++;
        return 0;
    }
    if (pipe_dir == 2) {
        if (p->writers >= 0x7FFFFFFF)
            return -1;
        p->writers++;
        return 0;
    }
    return -1;
}

/* --- Signals ----------------------------------------------------------- */

typedef struct ipc_sig_proc {
    int used;
    int pid;
    uint32_t pending;
    uint32_t handlers[IPC_NSIG];
} ipc_sig_proc_t;

static ipc_sig_proc_t g_sig_procs[IPC_MAX_PROCS];

static ipc_sig_proc_t *sig_lookup(int pid, int create)
{
    int i;
    if (pid <= 0)
        return 0;
    for (i = 0; i < IPC_MAX_PROCS; i++) {
        if (g_sig_procs[i].used && g_sig_procs[i].pid == pid)
            return &g_sig_procs[i];
    }
    if (!create)
        return 0;
    for (i = 0; i < IPC_MAX_PROCS; i++) {
        if (!g_sig_procs[i].used) {
            g_sig_procs[i].used = 1;
            g_sig_procs[i].pid = pid;
            g_sig_procs[i].pending = 0;
            for (int k = 0; k < IPC_NSIG; k++)
                g_sig_procs[i].handlers[k] = IPC_SIG_DFL;
            return &g_sig_procs[i];
        }
    }
    return 0;
}

int ipc_signal_set(int pid, int sig, uint32_t handler)
{
    ipc_sig_proc_t *p;
    if (sig <= 0 || sig >= IPC_NSIG)
        return -1;
    p = sig_lookup(pid, 1);
    if (!p)
        return -1;
    p->handlers[sig] = handler;
    return 0;
}

int ipc_signal_send(int pid, int sig)
{
    ipc_sig_proc_t *p;
    if (pid <= 0 || sig <= 0 || sig >= IPC_NSIG)
        return -1;
    p = sig_lookup(pid, 1);
    if (!p)
        return -1;
    p->pending |= (1u << sig);
    return 0;
}

int ipc_signal_get_handler(int pid, int sig, uint32_t *handler_out)
{
    ipc_sig_proc_t *p;
    if (pid <= 0 || sig <= 0 || sig >= IPC_NSIG)
        return -1;
    p = sig_lookup(pid, 0);
    if (handler_out)
        *handler_out = p ? p->handlers[sig] : IPC_SIG_DFL;
    return 0;
}

int ipc_signal_take(int pid, int *sig_out, uint32_t *handler_out)
{
    ipc_sig_proc_t *p = sig_lookup(pid, 0);
    if (!p)
        return 0;
    for (int sig = 1; sig < IPC_NSIG; sig++) {
        if (p->pending & (1u << sig)) {
            p->pending &= ~(1u << sig);
            if (sig_out)
                *sig_out = sig;
            if (handler_out)
                *handler_out = p->handlers[sig];
            return 1;
        }
    }
    return 0;
}

void ipc_signal_deliver(int pid)
{
    for (;;) {
        int sig = 0;
        uint32_t handler = IPC_SIG_DFL;
        if (!ipc_signal_take(pid, &sig, &handler))
            return;
#ifndef IPC_HOST_TEST
        if (handler > IPC_SIG_IGN) {
            void (*fn)(int) = (void (*)(int))(uintptr_t)handler;
            fn(sig);
        } else if (handler == IPC_SIG_DFL &&
                   (sig == IPC_SIGTERM || sig == 9) && pid > 1) {
            proc_exit_current(128 + sig);
            sched_exit_current();
            return;
        }
#else
        (void)sig;
        (void)handler;
#endif
    }
}

/* --- Shared memory ----------------------------------------------------- */

typedef struct ipc_shm {
    uint64_t *phys;
    uint32_t key;
    uint32_t size;
    uint32_t pages;
    int32_t owner_pid;
    int32_t attach_count;
    uint8_t used;
    uint8_t deleted;
    uint16_t reserved;
} ipc_shm_t;

typedef struct ipc_shm_attach {
    int used;
    int pid;
    int shmid;
    uint32_t virt;
    uint32_t pages;
} ipc_shm_attach_t;

static ipc_shm_t g_shms[IPC_SHM_MAX];
static ipc_shm_attach_t g_shm_attaches[IPC_SHM_ATTACH_MAX];

static ipc_shm_t *shm_lookup(int id)
{
    if (id < 1 || id > IPC_SHM_MAX)
        return 0;
    if (!g_shms[id - 1].used || g_shms[id - 1].deleted)
        return 0;
    return &g_shms[id - 1];
}

static void shm_free_segment(ipc_shm_t *s)
{
    uint32_t i;
    if (!s)
        return;
    if (s->phys) {
        for (i = 0; i < s->pages; i++)
            if (s->phys[i])
                ipc_free_page(s->phys[i]);
        ipc_shm_free_phys(s->phys);
    }
    s->phys = 0;
    s->used = 0;
    s->deleted = 0;
    s->pages = 0;
    s->size = 0;
    s->attach_count = 0;
    s->owner_pid = 0;
    s->key = 0;
}

int ipc_shm_create(uint32_t key, uint32_t size)
{
    uint32_t pages, i;
    int slot = -1;
    ipc_shm_t *s;

    if (size == 0 || size > IPC_SHM_MAX_BYTES)
        return -1;
    if (key != 0) {
        for (i = 0; i < IPC_SHM_MAX; i++) {
            if (g_shms[i].used && !g_shms[i].deleted &&
                g_shms[i].key == key) {
                if (size > g_shms[i].size)
                    return -1;
                return (int)i + 1;
            }
        }
    }
    for (i = 0; i < IPC_SHM_MAX; i++) {
        if (!g_shms[i].used) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0)
        return -1;
    s = &g_shms[slot];
    pages = (size + 4095u) / 4096u;
    if (pages == 0u || pages > IPC_SHM_MAX_PAGES)
        return -1;
    s->phys = ipc_shm_alloc_phys(pages);
    if (!s->phys)
        return -1;
    s->used = 1;
    s->key = key;
    s->size = size;
    s->pages = pages;
    s->attach_count = 0;
    s->deleted = 0;
    s->owner_pid = 0;
    s->reserved = 0;
    for (i = 0; i < pages; i++) {
        s->phys[i] = ipc_alloc_page();
        if (!s->phys[i]) {
            shm_free_segment(s);
            return -1;
        }
    }
    return slot + 1;
}

int ipc_shm_get_info(int id, uint32_t *size_out, uint32_t *pages_out,
                     uint64_t *phys_out)
{
    ipc_shm_t *s = shm_lookup(id);
    uint32_t i;

    if (!s)
        return -1;
    if (size_out)
        *size_out = s->size;
    if (pages_out)
        *pages_out = s->pages;
    if (phys_out) {
        for (i = 0; i < s->pages; i++)
            phys_out[i] = s->phys[i];
    }
    return 0;
}

int ipc_shm_get_page(int id, uint32_t index, uint64_t *phys_out)
{
    ipc_shm_t *s = shm_lookup(id);
    if (!s || !phys_out || index >= s->pages || !s->phys)
        return -1;
    *phys_out = s->phys[index];
    return 0;
}

static ipc_shm_attach_t *shm_find_attach_mut(int pid, uint32_t virt)
{
    for (int i = 0; i < IPC_SHM_ATTACH_MAX; i++) {
        if (g_shm_attaches[i].used && g_shm_attaches[i].pid == pid &&
            g_shm_attaches[i].virt == virt)
            return &g_shm_attaches[i];
    }
    return 0;
}

int ipc_shm_add_attach(int id, int pid, uint32_t virt)
{
    ipc_shm_t *s = shm_lookup(id);
    int slot = -1;

    if (!s || pid <= 0)
        return -1;
    for (int i = 0; i < IPC_SHM_ATTACH_MAX; i++) {
        if (!g_shm_attaches[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return -1;
    g_shm_attaches[slot].used = 1;
    g_shm_attaches[slot].pid = pid;
    g_shm_attaches[slot].shmid = id;
    g_shm_attaches[slot].virt = virt;
    g_shm_attaches[slot].pages = s->pages;
    s->attach_count++;
    return 0;
}

int ipc_shm_find_attach(int pid, uint32_t virt, int *id_out,
                        uint32_t *pages_out)
{
    ipc_shm_attach_t *a = shm_find_attach_mut(pid, virt);
    if (!a)
        return -1;
    if (id_out)
        *id_out = a->shmid;
    if (pages_out)
        *pages_out = a->pages;
    return 0;
}

int ipc_shm_remove_attach(int pid, uint32_t virt, int *id_out,
                          uint32_t *pages_out)
{
    ipc_shm_attach_t *a = shm_find_attach_mut(pid, virt);
    int id;
    uint32_t pages;

    if (!a)
        return -1;
    id = a->shmid;
    pages = a->pages;
    a->used = 0;
    if (id_out)
        *id_out = id;
    if (pages_out)
        *pages_out = pages;
    if (id >= 1 && id <= IPC_SHM_MAX) {
        ipc_shm_t *s = &g_shms[id - 1];
        if (s->used) {
            if (s->attach_count > 0)
                s->attach_count--;
            if (s->deleted && s->attach_count == 0)
                shm_free_segment(s);
        }
    }
    return 0;
}

int ipc_shm_destroy(int id)
{
    ipc_shm_t *s;
    if (id < 1 || id > IPC_SHM_MAX)
        return -1;
    s = &g_shms[id - 1];
    if (!s->used || s->deleted)
        return -1;
    if (s->attach_count == 0) {
        shm_free_segment(s);
        return 0;
    }
    s->deleted = 1;
    return 0;
}

int ipc_shm_set_owner(int id, int pid)
{
    ipc_shm_t *s;
    if (id < 1 || id > IPC_SHM_MAX || pid <= 0)
        return -1;
    s = &g_shms[id - 1];
    if (!s->used || s->deleted)
        return -1;
    s->owner_pid = pid;
    return 0;
}

void ipc_shm_process_exit(int pid)
{
    for (int i = 0; i < IPC_SHM_ATTACH_MAX; i++) {
        if (g_shm_attaches[i].used && g_shm_attaches[i].pid == pid) {
            int id = g_shm_attaches[i].shmid;
            g_shm_attaches[i].used = 0;
            if (id >= 1 && id <= IPC_SHM_MAX) {
                ipc_shm_t *s = &g_shms[id - 1];
                if (s->used) {
                    if (s->attach_count > 0)
                        s->attach_count--;
                    if (s->deleted && s->attach_count == 0)
                        shm_free_segment(s);
                }
            }
        }
    }
    /* Сегменты, созданные завершившимся процессом, освобождаются:
     * если остались чужие attach (сервер/композитор), помечаем deleted
     * и освобождаем после последнего detach. */
    for (int i = 0; i < IPC_SHM_MAX; i++) {
        ipc_shm_t *s = &g_shms[i];
        if (!s->used || s->deleted || s->owner_pid != pid)
            continue;
        s->owner_pid = 0;
        if (s->attach_count == 0) {
            shm_free_segment(s);
        } else {
            s->deleted = 1;
        }
    }
}

/* --- Message queues ---------------------------------------------------- */

typedef struct ipc_mq {
    int used;
    int owner_pid;
    uint32_t key;
    uint32_t count;
    ipc_msg_t *msgs;
} ipc_mq_t;

static ipc_mq_t g_mqs[IPC_MQ_MAX];

typedef struct ipc_mail {
    int used;
    int pid;
    uint32_t count;
    ipc_msg_t *msgs;
} ipc_mail_t;

static ipc_mail_t g_mails[IPC_MAX_PROCS];

static ipc_mq_t *mq_lookup(int id)
{
    if (id < 1 || id > IPC_MQ_MAX)
        return 0;
    if (!g_mqs[id - 1].used || !g_mqs[id - 1].msgs)
        return 0;
    return &g_mqs[id - 1];
}

int ipc_mq_create(uint32_t key, int owner_pid)
{
    for (int i = 0; i < IPC_MQ_MAX; i++) {
        if (!g_mqs[i].used) {
            ipc_mq_t *q = &g_mqs[i];
            ipc_msg_t *msgs = ipc_msg_array_alloc();
            if (!msgs)
                return -1;
            q->msgs = msgs;
            q->used = 1;
            q->key = key;
            q->owner_pid = owner_pid;
            q->count = 0;
            return i + 1;
        }
    }
    return -1;
}

int ipc_mq_send(int id, uint32_t type, const void *data, uint32_t len)
{
    ipc_mq_t *q = mq_lookup(id);
    ipc_msg_t *m;
    uint32_t i;
    const uint8_t *src = (const uint8_t *)data;

    if (!q || !q->msgs || len > IPC_MSG_MAX || (len && !data))
        return -1;
    if (q->count >= IPC_MQ_SLOTS)
        return -1;
    m = &q->msgs[q->count];
    m->type = type;
    m->len = len;
    m->sender_pid = 0;
    for (i = 0; i < len; i++)
        m->data[i] = src[i];
    for (; i < IPC_MSG_MAX; i++)
        m->data[i] = 0;
    q->count++;
    return 0;
}

int ipc_mq_recv(int id, uint32_t type, ipc_msg_t *out)
{
    ipc_mq_t *q = mq_lookup(id);
    uint32_t i, j;
    int found = -1;

    if (!q || !q->msgs || !out)
        return -1;
    for (i = 0; i < q->count; i++) {
        if (type == 0 || q->msgs[i].type == type) {
            found = (int)i;
            break;
        }
    }
    if (found < 0)
        return 0;
    *out = q->msgs[found];
    for (j = (uint32_t)found; j + 1 < q->count; j++)
        q->msgs[j] = q->msgs[j + 1];
    q->count--;
    return 1;
}

int ipc_mq_destroy(int id)
{
    ipc_mq_t *q = mq_lookup(id);
    if (!q)
        return -1;
    ipc_msg_array_free(q->msgs);
    q->msgs = 0;
    q->used = 0;
    q->count = 0;
    return 0;
}

void ipc_mq_process_exit(int pid)
{
    for (int i = 0; i < IPC_MQ_MAX; i++) {
        if (g_mqs[i].used && g_mqs[i].owner_pid == pid) {
            ipc_msg_array_free(g_mqs[i].msgs);
            g_mqs[i].msgs = 0;
            g_mqs[i].used = 0;
            g_mqs[i].count = 0;
        }
    }
}

/* --- Per-process mailboxes (TODO 1.8.2) -------------------------------- */

static int32_t g_mail_exit_watcher;

static int32_t mail_current_pid(void)
{
#ifdef IPC_HOST_TEST
    return 0;
#else
    return (int32_t)proc_current_pid();
#endif
}

static ipc_mail_t *mail_find(int pid, int create)
{
    int free_idx = -1;
    if (pid <= 0)
        return 0;
    for (int i = 0; i < IPC_MAX_PROCS; i++) {
        if (g_mails[i].used && g_mails[i].pid == pid)
            return &g_mails[i];
        if (!g_mails[i].used && free_idx < 0)
            free_idx = i;
    }
    if (!create || free_idx < 0)
        return 0;
    ipc_msg_t *msgs = ipc_mail_array_alloc();
    if (!msgs)
        return 0;
    g_mails[free_idx].msgs = msgs;
    g_mails[free_idx].used = 1;
    g_mails[free_idx].pid = pid;
    g_mails[free_idx].count = 0;
    return &g_mails[free_idx];
}

int ipc_mail_send_ex(int dst_pid, uint32_t type, const void *data,
                     uint32_t len, int32_t sender_pid)
{
    ipc_mail_t *m;
    ipc_msg_t *slot;
    uint32_t i;
    const uint8_t *src = (const uint8_t *)data;

    if (dst_pid <= 0 || len > IPC_MSG_MAX || (len && !data))
        return -1;
    m = mail_find(dst_pid, 1);
    if (!m || !m->msgs || m->count >= IPC_MAIL_SLOTS)
        return -1;
    slot = &m->msgs[m->count];
    slot->type = type;
    slot->len = len;
    slot->sender_pid = sender_pid;
    for (i = 0; i < len; i++)
        slot->data[i] = src[i];
    for (; i < IPC_MSG_MAX; i++)
        slot->data[i] = 0;
    m->count++;
#ifndef IPC_HOST_TEST
    /* L1.5: событийное пробуждение задачи, ожидающей сообщение в этой почте. */
    sched_wake_mail(dst_pid, type);
#endif
    return 0;
}

int ipc_mail_send(int dst_pid, uint32_t type, const void *data, uint32_t len)
{
    return ipc_mail_send_ex(dst_pid, type, data, len, mail_current_pid());
}

int ipc_mail_recv_from(int pid, uint32_t type, ipc_msg_t *out,
                       int32_t *sender_pid_out)
{
    ipc_mail_t *m = mail_find(pid, 0);
    uint32_t i, j;
    int found = -1;

    if (!m || !m->msgs || !out)
        return -1;
    for (i = 0; i < m->count; i++) {
        if (type == 0 || m->msgs[i].type == type) {
            found = (int)i;
            break;
        }
    }
    if (found < 0)
        return 0;
    *out = m->msgs[found];
    if (sender_pid_out)
        *sender_pid_out = m->msgs[found].sender_pid;
    for (j = (uint32_t)found; j + 1 < m->count; j++)
        m->msgs[j] = m->msgs[j + 1];
    m->count--;
    return 1;
}

int ipc_mail_recv(int pid, uint32_t type, ipc_msg_t *out)
{
    return ipc_mail_recv_from(pid, type, out, 0);
}

int ipc_mail_has(int pid, uint32_t type)
{
    ipc_mail_t *m = mail_find(pid, 0);
    uint32_t i;

    if (!m || !m->msgs)
        return 0;
    for (i = 0; i < m->count; i++) {
        if (type == 0 || m->msgs[i].type == type)
            return 1;
    }
    return 0;
}

int ipc_mail_watch_exit(int watcher_pid)
{
    if (watcher_pid <= 0) {
        g_mail_exit_watcher = 0;
        return 0;
    }
    if (g_mail_exit_watcher != 0 && g_mail_exit_watcher != watcher_pid)
        return -1;
    g_mail_exit_watcher = watcher_pid;
    return 0;
}

void ipc_mail_notify_process_exit(int32_t pid, int32_t status)
{
    int32_t payload[2];

    if (pid <= 0)
        return;
    if (g_mail_exit_watcher == pid) {
        g_mail_exit_watcher = 0;
        return;
    }
    if (g_mail_exit_watcher > 0) {
        payload[0] = pid;
        payload[1] = status;
        (void)ipc_mail_send_ex(g_mail_exit_watcher, IPC_MAIL_TYPE_PROC_EXIT,
                               payload, sizeof(payload), 0);
    }
}

void ipc_mail_process_exit(int pid)
{
    ipc_mail_t *m = mail_find(pid, 0);
    if (m) {
        ipc_msg_array_free(m->msgs);
        m->msgs = 0;
        m->used = 0;
        m->pid = 0;
        m->count = 0;
    }
    if (g_mail_exit_watcher == pid)
        g_mail_exit_watcher = 0;
}

/* --- Общая инициализация/очистка --------------------------------------- */

void ipc_init(void)
{
    int i;
    for (i = 0; i < IPC_PIPE_MAX; i++) {
        g_pipes[i].used = 0;
        g_pipes[i].readers = 0;
        g_pipes[i].writers = 0;
        g_pipes[i].head = g_pipes[i].tail = g_pipes[i].count = 0;
    }
    for (i = 0; i < IPC_MAX_PROCS; i++) {
        g_sig_procs[i].used = 0;
        g_sig_procs[i].pid = 0;
        g_sig_procs[i].pending = 0;
    }
    for (i = 0; i < IPC_SHM_MAX; i++)
        g_shms[i].used = 0;
    for (i = 0; i < IPC_SHM_ATTACH_MAX; i++)
        g_shm_attaches[i].used = 0;
    for (i = 0; i < IPC_MQ_MAX; i++) {
        if (g_mqs[i].msgs)
            ipc_msg_array_free(g_mqs[i].msgs);
        g_mqs[i].msgs = 0;
        g_mqs[i].used = 0;
        g_mqs[i].count = 0;
    }
    for (i = 0; i < IPC_MAX_PROCS; i++) {
        if (g_mails[i].msgs)
            ipc_msg_array_free(g_mails[i].msgs);
        g_mails[i].msgs = 0;
        g_mails[i].used = 0;
        g_mails[i].pid = 0;
        g_mails[i].count = 0;
    }
    g_mail_exit_watcher = 0;
}

void ipc_process_exit(int pid)
{
    ipc_sig_proc_t *sp;
    if (pid <= 0)
        return;
    for (int i = 0; i < IPC_MAX_PROCS; i++) {
        if (g_sig_procs[i].used && g_sig_procs[i].pid == pid) {
            sp = &g_sig_procs[i];
            sp->used = 0;
            sp->pid = 0;
            sp->pending = 0;
        }
    }
    ipc_shm_process_exit(pid);
    ipc_mq_process_exit(pid);
    ipc_mail_process_exit(pid);
}
