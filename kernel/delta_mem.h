/* kernel/delta_mem.h — системный реестр DeltaMemObject (TODO 10.1.2).
 * Реестр живёт в куче ядра (kmalloc/kzalloc) и является единственным
 * источником правды о mem_id/handle/generation/правах/учёте памяти.
 * Backend-операции (shm, KMS FB, lease) передаются callback'ами, что
 * позволяет тестировать ядро реестра на хосте. */
#ifndef KERNEL_DELTA_MEM_H
#define KERNEL_DELTA_MEM_H

#include <stdint.h>

#include "../system/meteorit/include/meteorit/memobj.h"

#define DELTA_MEM_REG_MAX_OBJECTS 32u
#define DELTA_MEM_REG_MAX_IMPORTS 16u
#define DELTA_MEM_REG_MAX_MAPS    64u
/* GFX-011: таблица handles на процесс, счётчики ссылок и квоты. */
#define DELTA_MEM_REG_MAX_HANDLES          96u
#define DELTA_MEM_REG_MAX_HANDLES_PER_PROC 16u
#define DELTA_MEM_REG_MAX_OBJECTS_PER_PROC 16u
#define DELTA_MEM_REG_MAX_MAPS_PER_PROC    32u

typedef struct delta_mem_backend {
    int (*shm_create)(uint32_t size, uint32_t *shm_id, uint32_t *pages);
    int (*shm_destroy)(uint32_t shm_id);
    int (*shm_info)(uint32_t shm_id, uint32_t *size, uint32_t *pages);
    int (*shm_map)(uint32_t shm_id, int32_t pid, uint32_t *virt,
                   uint32_t *pages);
    int (*shm_unmap)(uint32_t shm_id, int32_t pid, uint32_t virt,
                     uint32_t pages);
    int (*fb_create)(uint32_t width, uint32_t height, uint32_t format,
                     uint32_t flags, uint32_t *fb_id, uint32_t *pitch,
                     uint32_t *size);
    int (*fb_destroy)(uint32_t fb_id);
    int (*fb_map)(uint32_t fb_id, int32_t pid, uint32_t *virt,
                  uint32_t *pages);
    int (*fb_unmap)(uint32_t fb_id, int32_t pid, uint32_t virt,
                    uint32_t pages);
    int (*lease_check)(int32_t pid);
    /* GFX-011: обнуление новой памяти буфера до выдачи handle. */
    int (*shm_zero)(uint32_t shm_id, uint32_t size);
    int (*fb_zero)(uint32_t fb_id, uint32_t size);
} delta_mem_backend_t;

int delta_mem_registry_init(const delta_mem_backend_t *backend);
void delta_mem_registry_reset(void);

/* Выполнить операцию реестра от имени caller_pid. Заполняет call->status
 * и выходные поля. Возвращает status (0 = DMEM_OK). */
int delta_mem_registry_call(int32_t caller_pid, delta_mem_call_t *call);

/* Очистка объектов/импортов/маппингов/ handles завершившегося процесса.
 * Возвращает число уничтоженных объектов. */
int delta_mem_registry_process_exit(int32_t pid);

/* GFX-011: наследование handles/mappings при fork и закрытие при exec. */
int delta_mem_registry_fork(int32_t parent_pid, int32_t child_pid);
int delta_mem_registry_exec(int32_t pid);

/* Учёт памяти по владельцу (без учёта импортов). */
uint32_t delta_mem_registry_owner_bytes(int32_t pid);
uint32_t delta_mem_registry_total_bytes(void);
/* Число действующих handles процесса (pid <= 0 — всех процессов). */
uint32_t delta_mem_registry_handle_count(int32_t pid);

#endif /* KERNEL_DELTA_MEM_H */
