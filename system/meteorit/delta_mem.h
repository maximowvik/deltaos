#ifndef DELTA_DELTA_MEM_H
#define DELTA_DELTA_MEM_H

#include <stdint.h>
#include <stddef.h>

/* DeltaMemObject и синхронизация (этап 4 Meteorit).
 *
 * Единый объект памяти для compute-задач, поверхностей и композитора:
 *   mem_id, size, pitch, format, domain_mask (домены кэширования),
 *   fence-поля (acquire/release), плюс delta_sync_t и очередь команд
 *   cmd_queue_t. Ядро не зависит от ОС и тестируется на хосте. */

#define DMEM_MAX_OBJECTS    16u
#define DMEM_MAX_IMPORTS    8u
#define DMEM_MAX_SYNC        16u
#define DMEM_MAX_CMDS        16u
#define DMEM_MAX_FENCES      16u
#define DMEM_MAX_BYTES_PER_PROC (64u * 1024u * 1024u)

/* Домены кэширования (битовая маска). */
#define DMEM_DOMAIN_CPU      0x0001u
#define DMEM_DOMAIN_GPU      0x0002u
#define DMEM_DOMAIN_DISPLAY  0x0004u
#define DMEM_DOMAIN_ALL      (DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU | DMEM_DOMAIN_DISPLAY)

/* Форматы пикселей (совместимы с meteoritd MD_FMT_*). */
#define DMEM_FMT_RGB         0u
#define DMEM_FMT_BGR         1u
#define DMEM_FMT_ARGB        2u

/* Флаги объекта. */
#define DMEM_F_SHARED        0x0001u
#define DMEM_F_DISPLAY       0x0002u
#define DMEM_F_COMPUTE       0x0004u
#define DMEM_F_SHM           0x0008u

/* Права импорта памяти. */
#define DMEM_RIGHT_READ      1u
#define DMEM_RIGHT_WRITE     2u
#define DMEM_RIGHT_DISPLAY   4u
#define DMEM_RIGHT_COMPUTE   8u
#define DMEM_RIGHT_ALL       (DMEM_RIGHT_READ | DMEM_RIGHT_WRITE | \
                              DMEM_RIGHT_DISPLAY | DMEM_RIGHT_COMPUTE)

#define DMEM_OK              0
#define DMEM_ERR_INVALID    -1
#define DMEM_ERR_NOT_FOUND  -2
#define DMEM_ERR_NO_RES      -3
#define DMEM_ERR_DENIED     -4
#define DMEM_ERR_STALE_GEN  -5
#define DMEM_ERR_BUSY       -6
#define DMEM_ERR_ALIGN      -7

typedef struct delta_mem_import {
    int used;
    int32_t pid;
    uint32_t rights;
    uint32_t domain_mask;
} delta_mem_import_t;

typedef struct delta_mem {
    int used;
    uint32_t mem_id;
    int32_t owner_pid;
    uint32_t size;
    uint32_t pitch;
    uint32_t height;
    uint32_t width;
    uint32_t format;
    uint32_t domain_mask;
    uint32_t generation;
    uint32_t flags;
    uint32_t map_count;
    uint32_t fence_id;
    uint32_t pending_ops;
    uint32_t shm_id;
    uint32_t shm_pages;
    void *pixels;
    delta_mem_import_t imports[DMEM_MAX_IMPORTS];
    uint32_t import_count;
} delta_mem_t;

typedef struct delta_sync {
    int used;
    uint32_t id;
    uint32_t fence_id;
    uint32_t mem_id;
    uint32_t generation;
    int32_t owner_pid;
    uint32_t state;        /* 0 = pending, 1 = signaled */
    uint32_t seq;
} delta_sync_t;

typedef struct delta_cmd {
    uint32_t op;
    uint32_t mem_id;
    uint32_t fence_id;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t arg2;
} delta_cmd_t;

typedef struct cmd_queue {
    delta_cmd_t cmds[DMEM_MAX_CMDS];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t dropped;
    uint32_t submitted;
    uint32_t completed;
} cmd_queue_t;

typedef struct delta_fence_slot {
    int used;
    uint32_t id;
    uint32_t generation;
    int32_t owner_pid;
    uint32_t signaled;
    uint32_t seq;
} delta_fence_slot_t;

typedef struct delta_mem_manager {
    uint32_t generation;
    uint32_t next_mem_id;
    uint32_t next_fence_id;
    uint32_t next_sync_id;
    delta_mem_t objects[DMEM_MAX_OBJECTS];
    delta_sync_t syncs[DMEM_MAX_SYNC];
    delta_fence_slot_t fences[DMEM_MAX_FENCES];
    cmd_queue_t queue;
} delta_mem_manager_t;

/* --- Инициализация/генерации ------------------------------------------ */

void dmem_manager_init(delta_mem_manager_t *m);
uint32_t dmem_owner_bytes(const delta_mem_manager_t *m, int32_t pid);
uint32_t dmem_generation(const delta_mem_manager_t *m);
void dmem_advance_generation(delta_mem_manager_t *m);

/* --- DeltaMemObject ---------------------------------------------------- */

/* Создать объект памяти. width/height/pitch — геометрия (pitch может быть 0,
 * тогда вычисляется с выравниванием 256 байт). pixels — опциональный буфер
 * пользователя (zero-copy); при NULL память объекта не выделяется. */
int dmem_create(delta_mem_manager_t *m, int32_t owner_pid,
                uint32_t width, uint32_t height, uint32_t format,
                uint32_t domain_mask, void *pixels, delta_mem_t **out);
int dmem_destroy(delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid);
int dmem_attach(delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid,
                uint32_t domain_mask);
int dmem_detach(delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid);
int dmem_check(const delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid,
               uint32_t domain);
int dmem_get(const delta_mem_manager_t *m, uint32_t mem_id, delta_mem_t *out);
int dmem_set_format(delta_mem_manager_t *m, uint32_t mem_id, uint32_t format,
                    uint32_t pitch);
int dmem_process_exit(delta_mem_manager_t *m, int32_t pid);

/* --- Fence / delta_sync ------------------------------------------------ */

uint32_t dmem_fence_create(delta_mem_manager_t *m, int32_t owner_pid);
int dmem_fence_signal(delta_mem_manager_t *m, uint32_t fence_id);
int dmem_fence_info(const delta_mem_manager_t *m, uint32_t fence_id,
                    uint32_t *signaled, uint32_t *generation, int32_t *owner);
int dmem_fence_check(const delta_mem_manager_t *m, uint32_t fence_id);

int dsync_create(delta_mem_manager_t *m, uint32_t mem_id, int32_t owner_pid,
                 delta_sync_t **out);
int dsync_signal(delta_mem_manager_t *m, uint32_t sync_id);
int dsync_wait(delta_mem_manager_t *m, uint32_t sync_id, uint32_t timeout_ms);
int dsync_get(const delta_mem_manager_t *m, uint32_t sync_id,
              delta_sync_t *out);
int dsync_release(delta_mem_manager_t *m, uint32_t sync_id, int32_t caller_pid);

/* --- Очередь команд ---------------------------------------------------- */

void cmdq_init(cmd_queue_t *q);
int cmdq_push(cmd_queue_t *q, const delta_cmd_t *cmd);
int cmdq_pop(cmd_queue_t *q, delta_cmd_t *out);
int cmdq_peek(const cmd_queue_t *q, delta_cmd_t *out);
uint32_t cmdq_count(const cmd_queue_t *q);
int cmdq_complete(cmd_queue_t *q);
int cmdq_submit(delta_mem_manager_t *m, uint32_t op, uint32_t mem_id,
                uint32_t fence_id, uint32_t a0, uint32_t a1, uint32_t a2);

/* --- Вспомогательные --------------------------------------------------- */

/* Выравнивание pitch до кратности align (8/64/256). */
uint32_t dmem_align_pitch(uint32_t width, uint32_t bpp, uint32_t align);
uint32_t dmem_size_for(uint32_t width, uint32_t height, uint32_t pitch);

/* --- Kernel-backed shared memory (DeltaOS IPC shm) --------------------- */

/* Создать объект на разделяемой памяти ядра (IPC_SHM_MAX_PAGES) и
 * замаппить его в текущий процесс. */
int dmem_os_create(delta_mem_manager_t *m, int32_t owner_pid,
                   uint32_t width, uint32_t height, uint32_t format,
                   uint32_t domain_mask, delta_mem_t **out);
/* Импортировать существующий shm_id в другой процесс (zero-copy attach). */
int dmem_os_import(delta_mem_manager_t *m, int32_t caller_pid,
                   uint32_t shm_id, uint32_t size, uint32_t width,
                   uint32_t height, uint32_t pitch, uint32_t format,
                   uint32_t domain_mask, delta_mem_t **out);
/* Отцепить mapping и удалить локальный дескриптор; destroy_shm=1 также
 * уничтожает сегмент ядра (владелец). */
int dmem_os_release(delta_mem_manager_t *m, uint32_t mem_id,
                    int32_t caller_pid, int destroy_shm);
uint32_t dmem_os_shm_id(const delta_mem_t *o);

#endif /* DELTA_DELTA_MEM_H */
