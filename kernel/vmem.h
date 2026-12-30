#ifndef KERNEL_VMEM_H
#define KERNEL_VMEM_H

/* kernel/vmem.h — виртуальная память, 4-уровневые таблицы x86_64 и CoW.
 *
 * Страницы 4 KiB, физические адреса 64-битные. Слой без железа собирается
 * на хосте (tests/test_vmem.c) поверх callback'ов vm_ops_t. Адресное
 * пространство — PML4 (512 записей на уровень); кроме 4-KiB PT/PD/PDPT
 * поддерживаются большие 2-MiB страницы (PS в PD) для identity-карты ядра.
 */

#include <stdint.h>
#include <stdbool.h>

#define VM_PAGE_SIZE 4096ULL
#define VM_PAGE_MASK 0x000FFFFFFFFFF000ULL
#define VM_PCID_MASK     0x0000000000000FFFULL
#define VM_CR3_NOFLUSH   (1ULL << 63)
#define VM_TABLE_ENTRIES 512u
#define VM_PD_ENTRIES 512u
#define VM_PT_ENTRIES 512u
#define VM_USER_PD_INDEX 2u /* PDE low 2 MiB slot 4..6 MiB; legacy name */
#define VM_PAGE_PAT_LARGE (1ULL << 12) /* PAT bit in 2-MiB PDE */

#define VM_PAGE_PRESENT  0x001ULL
#define VM_PAGE_WRITABLE 0x002ULL
#define VM_PAGE_USER     0x004ULL
#define VM_PAGE_PWT      0x008ULL
#define VM_PAGE_PCD      0x010ULL
#define VM_PAGE_ACCESSED 0x020ULL
#define VM_PAGE_DIRTY    0x040ULL
#define VM_PAGE_PAT      0x080ULL /* PAT bit in 4-KiB PTE (same bit as PS at upper levels) */
#define VM_PAGE_PS       0x080ULL /* large page (PD/PDPT) */
#define VM_PAGE_COW      0x200ULL
#define VM_PAGE_NO_REF   0x400ULL
/* Программный флаг API для NX: в PTE он превращается в бит 63. */
#define VM_PAGE_NX       0x800ULL
#define VM_PAGE_NX_BIT   (1ULL << 63)

#define VM_PAGE_ALLOWED_INPUT \
    (VM_PAGE_WRITABLE | VM_PAGE_USER | VM_PAGE_PWT | VM_PAGE_PCD | \
     VM_PAGE_ACCESSED | VM_PAGE_DIRTY | VM_PAGE_PAT | VM_PAGE_NO_REF | \
     VM_PAGE_NX)
/* Права, которые сравниваются/задаются для пользовательских страниц.
 * ACCESSED/DIRTY меняет аппаратура, поэтому в сравнение не входят. */
#define VM_PAGE_RIGHTS_MASK \
    (VM_PAGE_USER | VM_PAGE_WRITABLE | VM_PAGE_PWT | VM_PAGE_PCD | \
     VM_PAGE_PAT | VM_PAGE_NX)
#define VM_PAGE_USER_ALLOWED VM_PAGE_RIGHTS_MASK

#define VM_OK             0
#define VM_ERR_INVAL     (-1)
#define VM_ERR_NOMEM     (-2)
#define VM_ERR_EXIST     (-3)
#define VM_ERR_NOTFOUND  (-4)
#define VM_ERR_REFCOUNT  (-5)
#define VM_ERR_UNSUPPORTED (-6)

#define VM_PF_PRESENT 0x001u
#define VM_PF_WRITE   0x002u
#define VM_PF_USER    0x004u
#define VM_PF_INSTR   0x010u

/* VM-005: canonical-адреса x86-64. Разрядность активного режима paging
 * определяется по CR4.LA57 (48 бит для 4-level, 57 для 5-level); сейчас
 * таблицы строятся 4-уровневыми, но проверка готова и к 5-level. */
#define VM_CANON_BITS_4LEVEL 48u
#define VM_CANON_BITS_5LEVEL 57u
uint32_t vm_canonical_bits(void);
bool vm_addr_canonical_for(uint64_t addr, uint32_t bits);
bool vm_addr_canonical(uint64_t addr);

typedef struct vm_page_table {
    uint64_t entries[VM_TABLE_ENTRIES];
} vm_page_table_t;

typedef void *(*vm_frame_ptr_fn)(void *ud, uint64_t phys);
typedef uint64_t (*vm_alloc_frame_fn)(void *ud);
typedef void (*vm_free_frame_fn)(void *ud, uint64_t phys);

typedef struct vm_ops {
    void *ud;
    vm_frame_ptr_fn frame_ptr;
    vm_alloc_frame_fn alloc_frame;
    vm_free_frame_fn free_frame;
    uint16_t *refcounts;
    uint64_t refcount_base;
    uint32_t refcount_frames;
} vm_ops_t;

typedef struct vm_space {
    uint64_t pd_phys;   /* physical PML4 root (CR3 base) */
    uint16_t pcid;      /* PCID (0 = kernel/legacy, 1..4095 user) */
    vm_ops_t ops;
    bool ready;
    bool is_kernel;     /* kernel space is never destroyed */
    bool pcid_flush_needed; /* force CR3 flush on next activation */
} vm_space_t;

int vm_space_create(vm_space_t *space, const vm_ops_t *ops);
int vm_space_init(vm_space_t *space, uint64_t pd_phys, const vm_ops_t *ops);
void vm_space_destroy(vm_space_t *space);
/* Транзакционный fork/CoW (VM-003): при ошибке parent не изменяется
 * (таблицы/refcount ребёнка откатываются); при успехе writable PTE
 * родителя переводятся в !WRITABLE|COW с TLB flush. */
int vm_space_fork(const vm_space_t *parent, vm_space_t *child);
int vm_user_space_create(vm_space_t *space);
/* Контракт (VM-001/VM-002):
 *  vm_user_ensure_page — гарантирует наличие страницы с ТОЧНО заданными
 *  правами. Для новой страницы выделяет и отображает её; для существующей
 *  возвращает VM_OK только при совпадении прав, иначе VM_ERR_EXIST (права
 *  существующей PTE не меняет неявно).
 *  vm_user_alloc_page — только выделение новой страницы с точными правами;
 *  если страница уже отображена, возвращает VM_ERR_EXIST.
 *  vm_user_protect — явное изменение прав существующей пользовательской
 *  страницы (COW-страницы отклоняются). */
int vm_user_ensure_page(vm_space_t *space, uintptr_t virt, uint32_t flags,
                        uint64_t *phys_out);
int vm_user_alloc_page(vm_space_t *space, uintptr_t virt, uint32_t flags,
                       uint64_t *phys_out);
/* Явная гарантия writable user page (только для мест, которым запись
 * действительно нужна): ensure с правами USER|WRITABLE и NX, если CPU
 * поддерживает NX (иначе страница была бы исполняемой). */
int vm_user_ensure_writable_page(vm_space_t *space, uintptr_t virt,
                                 uint64_t *phys_out);
int vm_user_protect(vm_space_t *space, uintptr_t virt, uint32_t flags);

int map_memory(vm_space_t *space, uintptr_t virt, uint64_t phys,
               uint32_t flags);
int unmap_memory(vm_space_t *space, uintptr_t virt);

/* VM-006: безопасная арифметика размеров и диапазонов.
 *  vm_size_to_pages   — округление размера вверх до страниц (size==0 и
 *                       переполнение / >UINT32_MAX страниц -> false);
 *  vm_pages_to_bytes  — pages*VM_PAGE_SIZE с проверкой переполнения
 *                       (pages==0 -> false);
 *  vm_range_within_limit — start <= limit && size <= limit - start без
 *                       переполняющегося сложения;
 *  vm_phys_range_ok   — диапазон выровненных физических страниц целиком
 *                       в 52-битной маске PTE и без переполнения. */
bool vm_size_to_pages(uint64_t size, uint32_t *pages_out);
bool vm_pages_to_bytes(uint32_t pages, uint64_t *bytes_out);
bool vm_range_within_limit(uint64_t start, uint64_t size, uint64_t limit);
bool vm_phys_range_ok(uint64_t phys, uint32_t pages);
/* Диапазонное отображение (VM-004): без искусственного лимита 4 GiB.
 * virt/phys выровнены на 4 KiB; virt — любая 64-битная канонически
 * допустимая область таблиц (проверка canonical — VM-005), phys — в
 * пределах 52-битной маски PTE; переполнение адреса/размера и неверное
 * выравнивание дают VM_ERR_INVAL. Частичная ошибка откатывает уже
 * замапленные страницы диапазона. */
int vm_map_range(vm_space_t *space, uintptr_t virt, uint64_t phys,
                 uint32_t pages, uint32_t flags);
int vm_unmap_range(vm_space_t *space, uintptr_t virt, uint32_t pages);
bool vm_translate(const vm_space_t *space, uintptr_t virt,
                  uint64_t *phys_out, uint32_t *flags_out);
uint32_t vm_mapped_pages(const vm_space_t *space);
/* Число present-страниц с флагом USER (память пользовательского процесса). */
uint32_t vm_user_pages(const vm_space_t *space);
/* true для внешней/разделяемой страницы (MMIO, framebuffer, IPC, DMA):
 * такая страница не принадлежит процессу и не должна копироваться как его
 * приватная память. */
bool vm_user_page_shared(const vm_space_t *space, uintptr_t virt);
uint16_t vm_frame_refcount(const vm_space_t *space, uint64_t phys);
int vm_cow_mark_shared(vm_space_t *space, uintptr_t virt);
int vm_cow_resolve(vm_space_t *space, uintptr_t virt);
bool vm_handle_page_fault(vm_space_t *space, uintptr_t addr, uint32_t err_code);

/* SYS-004: копирование одного user-байтового чанка под g_vmem_lock.
 * Функция валидирует страницу (present/user; для write — writable или
 * разрешает CoW), удерживает VM-lock на время вызова callback и не даёт
 * конкурентному unmap/free освободить кадр до конца копирования.
 * Callback получает базу страницы, смещение внутри страницы и максимум
 * байт до её конца; возвращает число скопированных байт или <0. */
typedef int (*vm_user_copy_page_fn)(void *ctx, void *page, uint32_t page_off,
                                    uint32_t max_len);
int vm_user_copy_page(vm_space_t *space, uintptr_t virt, int write,
                      vm_user_copy_page_fn fn, void *ctx);

bool vmem_init(void);
bool vmem_ready(void);
bool vmem_paging_enabled(void);
vm_space_t *vmem_current_space(void);
uint64_t vmem_kernel_pd_phys(void);
vm_space_t *vmem_kernel_space(void);
extern vm_space_t *volatile vmem_current_ptr;
void vmem_set_current_space(vm_space_t *space);
void vmem_switch_space(vm_space_t *space);
/* Encoded CR3 value (PCID + no-flush bit when supported). */
uint64_t vmem_cr3_for_space(vm_space_t *space);
bool vmem_pcid_enabled(void);
/* Поддержка NX (EFER.NXE) и признак её успешного включения. */
bool vmem_nx_enabled(void);
#ifdef VM_HOST_TEST
/* Host-тест: смоделировать CPU без NX (проверка безопасного fallback). */
void vm_host_set_nx_available(bool available);
#endif
/* Включить CPU-локальные EFER.NXE/CR4.PCIDE на AP после входа в long mode. */
void vmem_enable_cpu(void);

#endif /* KERNEL_VMEM_H */
