/* system/meteorit/include/meteorit/memobj.h — ABI системного реестра
 * DeltaMemObject (TODO 10.1.2). Общий для ядра и userspace: версии,
 * операции, права/домены/форматы и структура вызова syscall SYS_DELTA_MEM.
 * В структуре нет пользовательских указателей — только значения. */
#ifndef METEORIT_MEMOBJ_H
#define METEORIT_MEMOBJ_H

#include <stdint.h>
#include "drivers/gpu/delta_fmt.h"

#define DMEM_SYSCALL_VERSION   1u
#define DMEM_MAX_BYTES_PER_PROC (64u * 1024u * 1024u)

/* Домены кэширования (битовая маска). */
#define DMEM_DOMAIN_CPU        0x0001u
#define DMEM_DOMAIN_GPU        0x0002u
#define DMEM_DOMAIN_DISPLAY    0x0004u
#define DMEM_DOMAIN_ALL        (DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU | \
                                DMEM_DOMAIN_DISPLAY)

/* Форматы пикселей (10.1.3): единый канонический набор DELTA_FMT_*.
 * DMEM_FMT_RGB/BGR/ARGB оставлены совместимыми алиасами. */
#define DMEM_FMT_RGB           DELTA_FMT_XRGB8888_LE
#define DMEM_FMT_BGR           DELTA_FMT_XBGR8888_LE
#define DMEM_FMT_ARGB          DELTA_FMT_ARGB8888_LE
#define DMEM_FMT_COUNT         DELTA_FMT_COUNT

/* Размещение памяти объекта. */
#define DMEM_PLACE_SYSTEM      0u
#define DMEM_PLACE_VRAM        1u

/* Флаги объекта. */
#define DMEM_F_SHARED          0x0001u
#define DMEM_F_DISPLAY         0x0002u
#define DMEM_F_COMPUTE         0x0004u
#define DMEM_F_SHM             0x0008u
#define DMEM_F_VRAM            0x0010u
#define DMEM_F_DMABUF          0x0020u

/* Права доступа к объекту. */
#define DMEM_RIGHT_READ        1u
#define DMEM_RIGHT_WRITE       2u
#define DMEM_RIGHT_DISPLAY     4u
#define DMEM_RIGHT_COMPUTE     8u
#define DMEM_RIGHT_ALL         (DMEM_RIGHT_READ | DMEM_RIGHT_WRITE | \
                                DMEM_RIGHT_DISPLAY | DMEM_RIGHT_COMPUTE)

#define DMEM_OK                0
#define DMEM_ERR_INVALID      -1
#define DMEM_ERR_NOT_FOUND    -2
#define DMEM_ERR_NO_RES       -3
#define DMEM_ERR_DENIED       -4
#define DMEM_ERR_STALE_GEN    -5
#define DMEM_ERR_BUSY         -6
#define DMEM_ERR_ALIGN        -7
#define DMEM_ERR_UNSUPPORTED  -8

/* Операции SYS_DELTA_MEM. */
enum delta_mem_op {
    DMEM_OP_CREATE     = 1,
    DMEM_OP_IMPORT     = 2,
    DMEM_OP_EXPORT     = 3,
    DMEM_OP_DESTROY    = 4,
    DMEM_OP_ATTACH     = 5,
    DMEM_OP_DETACH     = 6,
    DMEM_OP_MAP        = 7,
    DMEM_OP_UNMAP      = 8,
    DMEM_OP_INFO       = 9,
    DMEM_OP_STATS      = 10,
    DMEM_OP_SET_RIGHTS = 11,
    DMEM_OP_BIND_BO    = 12,
    DMEM_OP_SET_FORMAT = 13,
    DMEM_OP_CHECK      = 14,
    /* GFX-011: безопасная передача буфера другому процессу через ядро
     * (owner_pid = получатель, handle = исходный handle отправителя). */
    DMEM_OP_TRANSFER   = 15
};

/* Упакованный handle: старшие 32 бита — generation, младшие — mem_id. */
#define DMEM_HANDLE_GEN(h) ((uint32_t)((uint64_t)(h) >> 32))
#define DMEM_HANDLE_ID(h)  ((uint32_t)((uint64_t)(h) & 0xFFFFFFFFu))
#define DMEM_HANDLE(gen, id) (((uint64_t)(uint32_t)(gen) << 32) | \
                              (uint64_t)(uint32_t)(id))

typedef struct delta_mem_call {
    uint32_t version;       /* DMEM_SYSCALL_VERSION */
    uint32_t size;          /* sizeof(delta_mem_call_t) */
    uint32_t op;            /* enum delta_mem_op */
    uint32_t flags;         /* флаги объекта / FB при BIND_BO */
    uint32_t mem_id;
    uint32_t generation;
    uint64_t handle;        /* DMEM_HANDLE(generation, mem_id) */
    uint32_t rights;
    uint32_t domain_mask;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t format;
    uint32_t size_bytes;
    uint32_t placement;     /* DMEM_PLACE_SYSTEM / VRAM */
    uint32_t share_rights;  /* права, разрешённые для импорта */
    uint32_t shm_id;
    uint32_t fb_id;
    uint32_t pages;
    uint32_t map_virt;
    uint32_t owner_pid;
    uint32_t refcount;
    uint32_t map_count;
    uint32_t fence_id;
    uint32_t status;        /* результат операции */
    uint32_t value;         /* универсальный вход/выход (fb flags и т.п.) */
    uint32_t owner_bytes;
    uint32_t total_bytes;
    uint32_t object_count;
    uint32_t reserved[3];
} delta_mem_call_t;

#endif /* METEORIT_MEMOBJ_H */
