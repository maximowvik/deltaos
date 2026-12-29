/* kernel/ipc.c — pipes, signals, shared memory и message queues (1.6.1). */

#include "ipc.h"

#include <stddef.h>

#include "spinlock.h"

/* SMP-001: общий рекурсивный lock IPC-таблиц (pipes/signals/shm/mq/mail/
 * rings). Guard освобождает lock на любом return; блокирующие функции
 * (pipe_read/write, signal_deliver, ring_enter) lock не берут целиком,
 * чтобы не держать spinlock через sched_yield(). */
static spinlock_t g_ipc_lock = SPINLOCK_INIT;
static inline void ipc_guard_release(uint32_t *flags)
{
    spin_unlock_irqrestore(&g_ipc_lock, *flags);
}
#define IPC_GUARD() \
    uint32_t __ipc_flags __attribute__((cleanup(ipc_guard_release))) = \
        spin_lock_irqsave(&g_ipc_lock); \
    (void)__ipc_flags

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
static uint32_t g_host_next_virt = 0x60000000u;

static uint32_t ipc_host_virt_alloc(uint32_t pages)
{
    uint32_t v = g_host_next_virt;
    g_host_next_virt += (pages ? pages : 1u) * 4096u;
    return v;
}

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
#include "timer.h"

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

static void ipc_ring_flush_pid(int pid);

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
    IPC_GUARD();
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
    IPC_GUARD();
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
    IPC_GUARD();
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
    IPC_GUARD();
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
    IPC_GUARD();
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
    IPC_GUARD();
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
    IPC_GUARD();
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
    IPC_GUARD();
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
    uint32_t holds;       /* zero-copy сообщения держат сегмент до приёма */
#ifdef IPC_HOST_TEST
    uint8_t *host_mem;
#endif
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

static ipc_shm_t *shm_lookup_raw(int id)
{
    if (id < 1 || id > IPC_SHM_MAX)
        return 0;
    if (!g_shms[id - 1].used)
        return 0;
    return &g_shms[id - 1];
}

static ipc_shm_t *shm_lookup(int id)
{
    ipc_shm_t *s = shm_lookup_raw(id);
    if (!s || s->deleted)
        return 0;
    return s;
}

/* Сегмент доступен для attach/get_info, пока он не удалён или пока его
 * удерживает недоставленное zero-copy сообщение (holds > 0). */
static ipc_shm_t *shm_lookup_live(int id)
{
    ipc_shm_t *s = shm_lookup_raw(id);
    if (!s || (s->deleted && s->holds == 0u))
        return 0;
    return s;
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
#ifdef IPC_HOST_TEST
    if (s->host_mem)
        free(s->host_mem);
    s->host_mem = 0;
#endif
    s->phys = 0;
    s->used = 0;
    s->deleted = 0;
    s->pages = 0;
    s->size = 0;
    s->attach_count = 0;
    s->holds = 0;
    s->owner_pid = 0;
    s->key = 0;
}

int ipc_shm_create(uint32_t key, uint32_t size)
{
    IPC_GUARD();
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
    s->holds = 0;
    s->deleted = 0;
    s->owner_pid = 0;
    s->reserved = 0;
#ifdef IPC_HOST_TEST
    s->host_mem = 0;
#endif
    for (i = 0; i < pages; i++) {
        s->phys[i] = ipc_alloc_page();
        if (!s->phys[i]) {
            shm_free_segment(s);
            return -1;
        }
    }
#ifdef IPC_HOST_TEST
    s->host_mem = (uint8_t *)calloc(pages, 4096u);
    if (!s->host_mem) {
        shm_free_segment(s);
        return -1;
    }
#endif
    return slot + 1;
}

int ipc_shm_get_info(int id, uint32_t *size_out, uint32_t *pages_out,
                     uint64_t *phys_out)
{
    IPC_GUARD();
    ipc_shm_t *s = shm_lookup_live(id);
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
    IPC_GUARD();
    ipc_shm_t *s = shm_lookup_live(id);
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
    IPC_GUARD();
    ipc_shm_t *s = shm_lookup_live(id);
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
    IPC_GUARD();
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
    IPC_GUARD();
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
            if (s->deleted && s->attach_count == 0 && s->holds == 0)
                shm_free_segment(s);
        }
    }
    return 0;
}

int ipc_shm_destroy(int id)
{
    IPC_GUARD();
    ipc_shm_t *s;
    if (id < 1 || id > IPC_SHM_MAX)
        return -1;
    s = &g_shms[id - 1];
    if (!s->used || s->deleted)
        return -1;
    if (s->attach_count == 0 && s->holds == 0) {
        shm_free_segment(s);
        return 0;
    }
    s->deleted = 1;
    return 0;
}

int ipc_shm_set_owner(int id, int pid)
{
    IPC_GUARD();
    ipc_shm_t *s;
    if (id < 1 || id > IPC_SHM_MAX || pid <= 0)
        return -1;
    s = &g_shms[id - 1];
    if (!s->used || s->deleted)
        return -1;
    s->owner_pid = pid;
    return 0;
}

int ipc_shm_hold(int id)
{
    IPC_GUARD();
    ipc_shm_t *s = shm_lookup(id);
    if (!s)
        return -1;
    if (s->holds == 0xFFFFFFFFu)
        return -1;
    s->holds++;
    return 0;
}

int ipc_shm_release(int id)
{
    IPC_GUARD();
    ipc_shm_t *s = shm_lookup_raw(id);
    if (!s || s->holds == 0u)
        return -1;
    s->holds--;
    if (s->deleted && s->attach_count == 0 && s->holds == 0u)
        shm_free_segment(s);
    return 0;
}

#ifdef IPC_HOST_TEST
void *ipc_shm_host_ptr(int id)
{
    ipc_shm_t *s = shm_lookup_live(id);
    return s ? (void *)s->host_mem : 0;
}
#endif

void ipc_shm_process_exit(int pid)
{
    IPC_GUARD();
    for (int i = 0; i < IPC_SHM_ATTACH_MAX; i++) {
        if (g_shm_attaches[i].used && g_shm_attaches[i].pid == pid) {
            int id = g_shm_attaches[i].shmid;
            g_shm_attaches[i].used = 0;
            if (id >= 1 && id <= IPC_SHM_MAX) {
                ipc_shm_t *s = &g_shms[id - 1];
                if (s->used) {
                    if (s->attach_count > 0)
                        s->attach_count--;
                    if (s->deleted && s->attach_count == 0 && s->holds == 0)
                        shm_free_segment(s);
                }
            }
        }
    }
    /* Сегменты, созданные завершившимся процессом, освобождаются:
     * если остались чужие attach (сервер/композитор) или удержание
     * zero-copy сообщения, помечаем deleted и освобождаем после
     * последнего detach/получения. */
    for (int i = 0; i < IPC_SHM_MAX; i++) {
        ipc_shm_t *s = &g_shms[i];
        if (!s->used || s->deleted || s->owner_pid != pid)
            continue;
        s->owner_pid = 0;
        if (s->attach_count == 0 && s->holds == 0) {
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
    IPC_GUARD();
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
    IPC_GUARD();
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
    m->flags = 0;
    m->shm_id = 0;
    m->offset = 0;
    m->reserved = 0;
    for (i = 0; i < len; i++)
        m->data[i] = src[i];
    for (; i < IPC_MSG_MAX; i++)
        m->data[i] = 0;
    q->count++;
    return 0;
}

int ipc_mq_recv(int id, uint32_t type, ipc_msg_t *out)
{
    IPC_GUARD();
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
    IPC_GUARD();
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
    IPC_GUARD();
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

/* Добавление сообщения в mailbox без пробуждения планировщика.
 * Вызывается только под g_ipc_lock; sched_wake_mail() нельзя вызывать
 * под этим lock: sched_block_wait() держит g_sched_lock и сам вызывает
 * ipc_mail_has() (обратный порядок g_ipc_lock -> g_sched_lock). */
static int ipc_mail_send_ex_locked(int dst_pid, uint32_t type,
                                   const void *data, uint32_t len,
                                   int32_t sender_pid)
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
    slot->flags = 0;
    slot->shm_id = 0;
    slot->offset = 0;
    slot->reserved = 0;
    for (i = 0; i < len; i++)
        slot->data[i] = src[i];
    for (; i < IPC_MSG_MAX; i++)
        slot->data[i] = 0;
    m->count++;
    return 0;
}

int ipc_mail_send_ex(int dst_pid, uint32_t type, const void *data,
                     uint32_t len, int32_t sender_pid)
{
    int rc;

    {
        IPC_GUARD();
        rc = ipc_mail_send_ex_locked(dst_pid, type, data, len, sender_pid);
    }
#ifndef IPC_HOST_TEST
    if (rc == 0) {
        /* L1.5: событийное пробуждение задачи, ожидающей сообщение в этой
         * почте. Планировщик берём уже после освобождения g_ipc_lock. */
        sched_wake_mail(dst_pid, type);
    }
#endif
    return rc;
}

int ipc_mail_send(int dst_pid, uint32_t type, const void *data, uint32_t len)
{
    return ipc_mail_send_ex(dst_pid, type, data, len, mail_current_pid());
}

int ipc_mail_recv_from(int pid, uint32_t type, ipc_msg_t *out,
                       int32_t *sender_pid_out)
{
    IPC_GUARD();
    ipc_mail_t *m = mail_find(pid, 0);
    uint32_t i, j;
    int found = -1;

    if (!m || !m->msgs || !out)
        return -1;
    for (i = 0; i < m->count; i++) {
        if ((type == 0u || m->msgs[i].type == type) &&
            (m->msgs[i].flags & IPC_MSG_F_ZC) == 0u) {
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
    IPC_GUARD();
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

/* Zero-copy отправка: payload уже лежит в shared-сегменте; ядро только
 * удерживает сегмент и кладёт дескриптор в mailbox получателя. */
int ipc_mail_send_zc(int dst_pid, uint32_t type, int shm_id,
                     uint32_t offset, uint32_t len, int32_t sender_pid)
{
    int rc = -1;

    {
        IPC_GUARD();
        ipc_mail_t *m;
        ipc_msg_t *slot;
        ipc_shm_t *s;
        uint32_t i;

        if (dst_pid <= 0 || shm_id <= 0)
            return -1;
        s = shm_lookup(shm_id);
        if (!s || offset > s->size || len > s->size - offset)
            return -1;
        m = mail_find(dst_pid, 1);
        if (!m || !m->msgs || m->count >= IPC_MAIL_SLOTS)
            return -1;
        if (s->holds == 0xFFFFFFFFu)
            return -1;
        slot = &m->msgs[m->count];
        slot->type = type;
        slot->len = len;
        slot->sender_pid = sender_pid;
        slot->flags = IPC_MSG_F_ZC;
        slot->shm_id = (uint32_t)shm_id;
        slot->offset = offset;
        slot->reserved = 0;
        for (i = 0; i < IPC_MSG_MAX; i++)
            slot->data[i] = 0;
        s->holds++;
        m->count++;
        /* Если у получателя уже есть ожидающие RECV_ZC в SQ/CQ-кольце,
         * сразу завершаем их zero-copy дескриптором. */
        ipc_ring_flush_pid(dst_pid);
        rc = 0;
    }
#ifndef IPC_HOST_TEST
    if (rc == 0)
        sched_wake_mail(dst_pid, type);
#endif
    return rc;
}

/* Приём zero-copy сообщения с маппингом сегмента в адресное пространство
 * получателя: payload не копируется, attach удерживает страницы до detach. */
int ipc_zc_recv_map(int pid, uint32_t type, ipc_zc_delivery_t *out)
{
    IPC_GUARD();
    ipc_mail_t *m = mail_find(pid, 0);
    uint32_t i, j;
    int found = -1;
    ipc_msg_t msg;
    ipc_shm_t *s;
    uint32_t virt = 0u, pages = 0u;

    if (!out)
        return -1;
    if (!m || !m->msgs)
        return 0;
    for (i = 0; i < m->count; i++) {
        if ((type == 0u || m->msgs[i].type == type) &&
            (m->msgs[i].flags & IPC_MSG_F_ZC) != 0u) {
            found = (int)i;
            break;
        }
    }
    if (found < 0)
        return 0;
    msg = m->msgs[found];
    for (j = (uint32_t)found; j + 1u < m->count; j++)
        m->msgs[j] = m->msgs[j + 1u];
    m->count--;
    s = shm_lookup_raw((int)msg.shm_id);
    if (!s || !s->used || s->holds == 0u)
        return -1;
    if (msg.offset > s->size || msg.len > s->size - msg.offset) {
        (void)ipc_shm_release((int)msg.shm_id);
        return -1;
    }
    pages = s->pages;
#ifndef IPC_HOST_TEST
    {
        uint64_t *phys = (uint64_t *)kmalloc(pages * (uint32_t)sizeof(uint64_t));
        uint32_t k;
        if (!phys) {
            (void)ipc_shm_release((int)msg.shm_id);
            return -1;
        }
        for (k = 0u; k < pages; k++)
            phys[k] = s->phys[k];
        if (proc_user_map_shared(pid, phys, pages, &virt) != 0) {
            kfree(phys);
            (void)ipc_shm_release((int)msg.shm_id);
            return -1;
        }
        kfree(phys);
    }
#else
    virt = ipc_host_virt_alloc(pages);
#endif
    if (ipc_shm_add_attach((int)msg.shm_id, pid, virt) != 0) {
#ifndef IPC_HOST_TEST
        (void)proc_user_unmap_shared(pid, virt, pages);
#endif
        (void)ipc_shm_release((int)msg.shm_id);
        return -1;
    }
    (void)ipc_shm_release((int)msg.shm_id);
    out->type = msg.type;
    out->length = msg.len;
    out->sender_pid = msg.sender_pid;
    out->shm_id = msg.shm_id;
    out->offset = msg.offset;
    out->virt = virt;
    out->pages = pages;
    out->flags = msg.flags;
    return 1;
}

int ipc_mail_watch_exit(int watcher_pid)
{
    IPC_GUARD();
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
    int32_t target = 0;
    int rc = -1;

    {
        IPC_GUARD();
        if (pid <= 0)
            return;
        if (g_mail_exit_watcher == pid) {
            g_mail_exit_watcher = 0;
            return;
        }
        if (g_mail_exit_watcher > 0) {
            payload[0] = pid;
            payload[1] = status;
            target = g_mail_exit_watcher;
            rc = ipc_mail_send_ex_locked(target, IPC_MAIL_TYPE_PROC_EXIT,
                                         payload, sizeof(payload), 0);
        }
    }
#ifndef IPC_HOST_TEST
    if (target > 0 && rc == 0)
        sched_wake_mail(target, IPC_MAIL_TYPE_PROC_EXIT);
#else
    (void)target;
    (void)rc;
#endif
}

void ipc_mail_process_exit(int pid)
{
    IPC_GUARD();
    ipc_mail_t *m = mail_find(pid, 0);
    if (m) {
        uint32_t i;
        if (m->msgs) {
            for (i = 0u; i < m->count; i++) {
                if (m->msgs[i].flags & IPC_MSG_F_ZC)
                    (void)ipc_shm_release((int)m->msgs[i].shm_id);
            }
        }
        ipc_msg_array_free(m->msgs);
        m->msgs = 0;
        m->used = 0;
        m->pid = 0;
        m->count = 0;
    }
    if (g_mail_exit_watcher == pid)
        g_mail_exit_watcher = 0;
}

/* --- Асинхронные SQ/CQ-кольца IPC (1.6.3, io_uring-стиль) -------------- */

typedef struct ipc_ring_pending {
    int used;
    uint32_t type;
    uint64_t user_data;
} ipc_ring_pending_t;

typedef struct ipc_ring_obj {
    int used;
    int owner_pid;
    uint32_t entries;
    uint32_t pages;
    uint64_t base_phys;
    ipc_ring_hdr_t *hdr;
    uint32_t virt;
    ipc_ring_pending_t pending[IPC_RING_MAX_ENTRIES];
    uint32_t pending_count;
} ipc_ring_obj_t;

static ipc_ring_obj_t g_ipc_rings[IPC_RING_MAX];

static void ring_zero(void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static int ring_entries_ok(uint32_t entries)
{
    if (entries < IPC_RING_MIN_ENTRIES || entries > IPC_RING_MAX_ENTRIES)
        return 0;
    return (entries & (entries - 1u)) == 0u;
}

static uint32_t ring_pages_for(uint32_t entries)
{
    uint32_t bytes = ipc_ring_bytes(entries);
    return (bytes + 4095u) / 4096u;
}

static ipc_ring_obj_t *ring_lookup(int ring_id)
{
    if (ring_id < 1 || ring_id > (int)IPC_RING_MAX)
        return 0;
    if (!g_ipc_rings[ring_id - 1].used)
        return 0;
    return &g_ipc_rings[ring_id - 1];
}

static void ring_free_obj(ipc_ring_obj_t *r, int unmap_owner)
{
    if (!r || !r->used)
        return;
#ifndef IPC_HOST_TEST
    if (unmap_owner && r->virt && r->owner_pid > 0)
        (void)proc_user_unmap_shared(r->owner_pid, r->virt, r->pages);
#else
    (void)unmap_owner;
#endif
    if (r->hdr) {
#ifdef IPC_HOST_TEST
        free(r->hdr);
#else
        if (r->base_phys)
            free_pages(r->base_phys, r->pages);
#endif
    }
    ring_zero(r, (uint32_t)sizeof(*r));
}

static int ring_cq_has_space(const ipc_ring_obj_t *r)
{
    uint32_t head, tail, cap;
    if (!r || !r->hdr)
        return 0;
    head = ipc_ring_load32(&r->hdr->cq_head);
    tail = ipc_ring_load32(&r->hdr->cq_tail);
    cap = r->hdr->cq_entries;
    return cap != 0u && (tail - head) < cap;
}

static int ring_post_cqe(ipc_ring_obj_t *r, const ipc_ring_cqe_t *cqe)
{
    uint32_t head, tail, cap, idx;
    ipc_ring_cqe_t *cq;

    if (!r || !r->hdr || !cqe)
        return -1;
    head = ipc_ring_load32(&r->hdr->cq_head);
    tail = ipc_ring_load32(&r->hdr->cq_tail);
    cap = r->hdr->cq_entries;
    if (cap == 0u || (tail - head) >= cap)
        return -1;
    cq = ipc_ring_cq(r->hdr);
    idx = tail & (cap - 1u);
    cq[idx] = *cqe;
    ipc_ring_barrier();
    ipc_ring_store32(&r->hdr->cq_tail, tail + 1u);
    return 0;
}

static int ring_add_pending(ipc_ring_obj_t *r, uint32_t type,
                            uint64_t user_data)
{
    uint32_t i;
    if (!r)
        return -1;
    for (i = 0u; i < IPC_RING_MAX_ENTRIES; i++) {
        if (!r->pending[i].used) {
            r->pending[i].used = 1;
            r->pending[i].type = type;
            r->pending[i].user_data = user_data;
            r->pending_count++;
            return 0;
        }
    }
    return -1;
}

static void ring_flush_obj(ipc_ring_obj_t *r)
{
    if (!r || !r->hdr)
        return;
    for (;;) {
        uint32_t i;
        int did = 0;
        if (!ring_cq_has_space(r))
            break;
        for (i = 0u; i < IPC_RING_MAX_ENTRIES; i++) {
            ipc_ring_pending_t *p = &r->pending[i];
            ipc_zc_delivery_t d;
            ipc_ring_cqe_t cqe;
            int rc;

            if (!p->used)
                continue;
            rc = ipc_zc_recv_map(r->owner_pid, p->type, &d);
            if (rc == 0)
                continue;
            ring_zero(&cqe, (uint32_t)sizeof(cqe));
            cqe.user_data = p->user_data;
            if (rc == 1) {
                cqe.result = (int32_t)d.length;
                cqe.flags = d.flags;
                cqe.type = d.type;
                cqe.sender_pid = d.sender_pid;
                cqe.length = d.length;
                cqe.shm_id = d.shm_id;
                cqe.offset = d.offset;
                cqe.virt = d.virt;
                cqe.pages = d.pages;
            } else {
                cqe.result = -1;
            }
            (void)ring_post_cqe(r, &cqe);
            p->used = 0;
            if (r->pending_count > 0u)
                r->pending_count--;
            did = 1;
            break;
        }
        if (!did)
            break;
    }
}

static void ipc_ring_flush_pid(int pid)
{
    uint32_t i;
    if (pid <= 0)
        return;
    for (i = 0u; i < IPC_RING_MAX; i++) {
        if (g_ipc_rings[i].used && g_ipc_rings[i].owner_pid == pid)
            ring_flush_obj(&g_ipc_rings[i]);
    }
}

int ipc_ring_setup(int pid, uint32_t entries, uint32_t *ring_id_out,
                   uint32_t *virt_out)
{
    IPC_GUARD();
    uint32_t i, pages, bytes;
    ipc_ring_obj_t *r = 0;
    ipc_ring_hdr_t *h;

    if (pid <= 0 || !ring_id_out || !virt_out || !ring_entries_ok(entries))
        return -1;
    for (i = 0u; i < IPC_RING_MAX; i++) {
        if (!g_ipc_rings[i].used) {
            r = &g_ipc_rings[i];
            break;
        }
    }
    if (!r)
        return -1;
    pages = ring_pages_for(entries);
    if (pages == 0u || pages > 16u)
        return -1;
    bytes = pages * 4096u;
#ifdef IPC_HOST_TEST
    h = (ipc_ring_hdr_t *)calloc(1, bytes);
    if (!h)
        return -1;
    r->base_phys = (uint64_t)(uintptr_t)h;
#else
    {
        uint64_t phys_base = alloc_pages(pages);
        if (!phys_base)
            return -1;
        h = (ipc_ring_hdr_t *)(uintptr_t)phys_base;
        r->base_phys = phys_base;
    }
    ring_zero(h, bytes);
#endif
    h->magic = IPC_RING_MAGIC;
    h->version = IPC_RING_VERSION;
    h->entries = entries;
    h->cq_entries = entries * 2u;
    h->sq_head = 0;
    h->sq_tail = 0;
    h->cq_head = 0;
    h->cq_tail = 0;
    h->flags = 0;
    r->used = 1;
    r->owner_pid = pid;
    r->entries = entries;
    r->pages = pages;
    r->hdr = h;
    r->pending_count = 0;
    ring_zero(r->pending, (uint32_t)sizeof(r->pending));
#ifdef IPC_HOST_TEST
    r->virt = ipc_host_virt_alloc(pages);
    *virt_out = r->virt;
#else
    {
        uint64_t phys[16];
        uint32_t virt = 0;
        for (i = 0u; i < pages; i++)
            phys[i] = r->base_phys + (uint64_t)i * 4096u;
        if (proc_user_map_shared(pid, phys, pages, &virt) != 0) {
            free_pages(r->base_phys, pages);
            ring_zero(r, (uint32_t)sizeof(*r));
            return -1;
        }
        r->virt = virt;
        *virt_out = virt;
    }
#endif
    *ring_id_out = (uint32_t)(r - g_ipc_rings) + 1u;
    return 0;
}

int ipc_ring_destroy(int pid, int ring_id)
{
    IPC_GUARD();
    ipc_ring_obj_t *r = ring_lookup(ring_id);
    if (!r || r->owner_pid != pid)
        return -1;
    ring_free_obj(r, 1);
    return 0;
}

void ipc_ring_process_exit(int pid)
{
    IPC_GUARD();
    uint32_t i;
    if (pid <= 0)
        return;
    for (i = 0u; i < IPC_RING_MAX; i++) {
        if (g_ipc_rings[i].used && g_ipc_rings[i].owner_pid == pid)
            ring_free_obj(&g_ipc_rings[i], 0);
    }
}

int ipc_ring_enter(int pid, int ring_id, uint32_t to_submit,
                   uint32_t min_complete, uint32_t timeout_ms)
{
    ipc_ring_obj_t *r = ring_lookup(ring_id);
    ipc_ring_hdr_t *h;
    ipc_ring_sqe_t *sq;
    uint32_t sq_head, sq_tail, avail, processed;
#ifndef IPC_HOST_TEST
    uint32_t start_ticks = timer_get_ticks();
#else
    (void)timeout_ms;
#endif

    if (!r || r->owner_pid != pid || !r->hdr)
        return -1;
    h = r->hdr;
    ipc_ring_barrier();
    sq_head = ipc_ring_load32(&h->sq_head);
    sq_tail = ipc_ring_load32(&h->sq_tail);
    avail = sq_tail - sq_head;
    if (avail > h->entries)
        avail = h->entries;
    if (to_submit == 0u || to_submit > avail)
        to_submit = avail;
    sq = ipc_ring_sq(h);
    for (processed = 0u; processed < to_submit; processed++) {
        ipc_ring_sqe_t sqe;
        ipc_ring_cqe_t cqe;
        uint32_t idx;

        if (!ring_cq_has_space(r))
            break;
        idx = (sq_head + processed) & (h->entries - 1u);
        sqe = sq[idx];
        ring_zero(&cqe, (uint32_t)sizeof(cqe));
        cqe.user_data = sqe.user_data;
        if (sqe.op == IPC_RING_OP_SEND_ZC) {
            int rc = ipc_mail_send_zc(sqe.dst_pid, sqe.type,
                                      (int)sqe.shm_id, sqe.offset,
                                      sqe.length, r->owner_pid);
            cqe.result = rc == 0 ? (int32_t)sqe.length : -1;
            cqe.type = sqe.type;
            cqe.length = sqe.length;
            cqe.shm_id = sqe.shm_id;
            cqe.offset = sqe.offset;
            (void)ring_post_cqe(r, &cqe);
        } else if (sqe.op == IPC_RING_OP_RECV_ZC) {
            ipc_zc_delivery_t d;
            int rc = ipc_zc_recv_map(pid, sqe.type, &d);
            if (rc == 1) {
                cqe.result = (int32_t)d.length;
                cqe.flags = d.flags;
                cqe.type = d.type;
                cqe.sender_pid = d.sender_pid;
                cqe.length = d.length;
                cqe.shm_id = d.shm_id;
                cqe.offset = d.offset;
                cqe.virt = d.virt;
                cqe.pages = d.pages;
                (void)ring_post_cqe(r, &cqe);
            } else if (rc == 0) {
                if (ring_add_pending(r, sqe.type, sqe.user_data) != 0) {
                    cqe.result = -1;
                    (void)ring_post_cqe(r, &cqe);
                }
            } else {
                cqe.result = -1;
                (void)ring_post_cqe(r, &cqe);
            }
        } else {
            cqe.result = -1;
            (void)ring_post_cqe(r, &cqe);
        }
        ipc_ring_store32(&h->sq_head, sq_head + processed + 1u);
    }
    for (;;) {
        uint32_t cq_head, cq_tail, ready;

        ring_flush_obj(r);
        cq_head = ipc_ring_load32(&h->cq_head);
        cq_tail = ipc_ring_load32(&h->cq_tail);
        ready = cq_tail - cq_head;
        if (ready >= min_complete)
            return (int)ready;
#ifdef IPC_HOST_TEST
        return (int)ready;
#else
        if (timeout_ms != 0u) {
            uint32_t elapsed = (uint32_t)(timer_get_ticks() - start_ticks);
            if (elapsed >= timeout_ms)
                return (int)ready;
        }
        {
            uint32_t rem = 0u;
            if (timeout_ms != 0u) {
                uint32_t elapsed = (uint32_t)(timer_get_ticks() - start_ticks);
                if (elapsed >= timeout_ms)
                    return (int)ready;
                rem = timeout_ms - elapsed;
            }
            if (!sched_block_wait(SCHED_WAIT_MAIL, pid, 0u, rem))
                sched_yield();
        }
#endif
    }
}

#ifdef IPC_HOST_TEST
void *ipc_ring_host_base(int ring_id)
{
    ipc_ring_obj_t *r = ring_lookup(ring_id);
    return r ? (void *)r->hdr : 0;
}
#endif

/* --- Общая инициализация/очистка --------------------------------------- */

void ipc_init(void)
{
    IPC_GUARD();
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
    for (i = 0; i < IPC_MQ_MAX; i++) {
        if (g_mqs[i].msgs)
            ipc_msg_array_free(g_mqs[i].msgs);
        g_mqs[i].msgs = 0;
        g_mqs[i].used = 0;
        g_mqs[i].count = 0;
    }
    for (i = 0; i < IPC_MAX_PROCS; i++) {
        if (g_mails[i].msgs) {
            uint32_t k;
            for (k = 0u; k < g_mails[i].count; k++) {
                if (g_mails[i].msgs[k].flags & IPC_MSG_F_ZC)
                    (void)ipc_shm_release((int)g_mails[i].msgs[k].shm_id);
            }
            ipc_msg_array_free(g_mails[i].msgs);
        }
        g_mails[i].msgs = 0;
        g_mails[i].used = 0;
        g_mails[i].pid = 0;
        g_mails[i].count = 0;
    }
    for (i = 0; i < IPC_SHM_MAX; i++) {
        if (g_shms[i].used)
            shm_free_segment(&g_shms[i]);
    }
    for (i = 0; i < IPC_SHM_ATTACH_MAX; i++)
        g_shm_attaches[i].used = 0;
    for (i = 0; i < (int)IPC_RING_MAX; i++) {
        if (g_ipc_rings[i].used)
            ring_free_obj(&g_ipc_rings[i], 0);
    }
    g_mail_exit_watcher = 0;
}

void ipc_process_exit(int pid)
{
    IPC_GUARD();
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
    ipc_ring_process_exit(pid);
    ipc_mail_process_exit(pid);
    ipc_shm_process_exit(pid);
    ipc_mq_process_exit(pid);
}
