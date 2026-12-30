/* kernel/vmem.c — 4-уровневая виртуальная память x86_64 и CoW.
 * Слой таблиц не зависит от железа (host-тест tests/test_vmem.c),
 * нижняя секция vmem_init() строит identity-карту ядра. */

#include "vmem.h"
#include "elf.h"
#include "spinlock.h"

/* SMP-001: единый рекурсивный лок таблиц VM. Все публичные mutating
 * операции и обход таблиц берут его; порядок захвата — vm_lock, затем
 * аллокаторы (physmem/heap), обратного порядка нет. */
static spinlock_t g_vmem_lock = SPINLOCK_INIT;

#if defined(__x86_64__) && !defined(VM_HOST_TEST)
static bool g_nx_enabled;
static bool vm_nx_available(void)
{
    return g_nx_enabled;
}
#else
static bool g_host_nx_available = true;
static bool vm_nx_available(void)
{
    /* Host-тест проверяет раскладку NX-бита без реального CPU и может
     * смоделировать CPU без NX через vm_host_set_nx_available(false). */
    return g_host_nx_available;
}
void vm_host_set_nx_available(bool available)
{
    g_host_nx_available = available;
}
#endif

bool vmem_nx_enabled(void)
{
    return vm_nx_available();
}

static void vm_zero_bytes(void *dst, uint64_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void vm_copy_bytes(void *dst, const void *src, uint64_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

#if defined(__x86_64__) && !defined(VM_HOST_TEST)
static void vm_tlb_flush_space_page(vm_space_t *space, uint64_t virt);
static int vm_pcid_assign(vm_space_t *space);
static void vm_pcid_release(vm_space_t *space);
#else
static void vm_tlb_flush_space_page(vm_space_t *space, uint64_t virt)
{
    (void)space;
    (void)virt;
}

static int vm_pcid_assign(vm_space_t *space)
{
    if (space) {
        space->pcid = 0;
        space->pcid_flush_needed = true;
    }
    return 0;
}

static void vm_pcid_release(vm_space_t *space)
{
    if (space) {
        space->pcid = 0;
        space->pcid_flush_needed = false;
    }
}

uint64_t vmem_cr3_for_space(vm_space_t *space)
{
    return space ? space->pd_phys : 0;
}

bool vmem_pcid_enabled(void)
{
    return false;
}
#endif

static uint32_t idx_pml4(uint64_t virt) { return (uint32_t)((virt >> 39) & 0x1FFu); }
static uint32_t idx_pdpt(uint64_t virt) { return (uint32_t)((virt >> 30) & 0x1FFu); }
static uint32_t idx_pd(uint64_t virt)   { return (uint32_t)((virt >> 21) & 0x1FFu); }
static uint32_t idx_pt(uint64_t virt)   { return (uint32_t)((virt >> 12) & 0x1FFu); }

/* VM-005: canonical-проверка для активного режима x86-64.
 * 4-level (48-bit VA): биты 63:47 — знаковое расширение бита 47;
 * 5-level (57-bit VA): биты 63:56 — знаковое расширение бита 56.
 * Current kernel строит 4-уровневые таблицы и CR4.LA57 не включает, поэтому
 * активный режим — 4-level; при будущем включении LA57 разрядность
 * подхватится из CR4 автоматически. */
uint32_t vm_canonical_bits(void)
{
#if defined(__x86_64__) && !defined(VM_HOST_TEST)
    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    return (cr4 & (1ULL << 12)) ? VM_CANON_BITS_5LEVEL
                                : VM_CANON_BITS_4LEVEL;
#else
    return VM_CANON_BITS_4LEVEL;
#endif
}

bool vm_addr_canonical_for(uint64_t addr, uint32_t bits)
{
    uint64_t top;

    if (bits == 0u || bits >= 64u)
        return false;
    top = addr >> (bits - 1u);
    return top == 0u || top == (~0ULL >> (bits - 1u));
}

bool vm_addr_canonical(uint64_t addr)
{
    return vm_addr_canonical_for(addr, vm_canonical_bits());
}

static bool ops_valid(const vm_ops_t *ops)
{
    return ops && ops->frame_ptr && ops->alloc_frame;
}

static vm_page_table_t *table_of(const vm_space_t *space, uint64_t phys)
{
    if (!space || !space->ops.frame_ptr)
        return 0;
    return (vm_page_table_t *)space->ops.frame_ptr(space->ops.ud, phys);
}

static uint16_t *ref_ptr(const vm_space_t *space, uint64_t phys)
{
    uint64_t off;
    if (!space->ops.refcounts || space->ops.refcount_frames == 0)
        return 0;
    if (phys < space->ops.refcount_base)
        return 0;
    off = phys - space->ops.refcount_base;
    if (off >= (uint64_t)space->ops.refcount_frames * VM_PAGE_SIZE)
        return 0;
    return &space->ops.refcounts[off / VM_PAGE_SIZE];
}

static void release_entry(const vm_space_t *space, uint64_t entry)
{
    uint16_t *ref;
    if (!(entry & VM_PAGE_PRESENT) || (entry & VM_PAGE_NO_REF))
        return;
    ref = ref_ptr(space, entry & VM_PAGE_MASK);
    if (!ref || *ref == 0)
        return;
    (*ref)--;
    if (*ref == 0 && space->ops.free_frame)
        space->ops.free_frame(space->ops.ud, entry & VM_PAGE_MASK);
}

static uint64_t alloc_frame_zeroed(vm_space_t *space)
{
    uint64_t phys = space->ops.alloc_frame(space->ops.ud);
    uint8_t *p;
    uint16_t *ref;
    if (phys == 0)
        return 0;
    p = (uint8_t *)space->ops.frame_ptr(space->ops.ud, phys);
    if (!p) {
        if (space->ops.free_frame)
            space->ops.free_frame(space->ops.ud, phys);
        return 0;
    }
    vm_zero_bytes(p, VM_PAGE_SIZE);
    ref = ref_ptr(space, phys);
    if (ref)
        *ref = 0;
    return phys;
}

/* Create next-level table if missing; returns 0 on error/PS conflict.
 * Для ring3 бит U/S обязан стоять на ВСЕХ уровнях обхода (PML4/PDPT/PD/PTE):
 * иначе обращение из CPL3 даёт #PF present=1/user=1 даже при U/S в PTE. */
static uint64_t ensure_next_table(vm_space_t *space, uint64_t *entry_ptr,
                                  uint32_t flags)
{
    uint64_t entry = *entry_ptr;
    uint64_t phys;
    if (entry & VM_PAGE_PRESENT) {
        if (entry & VM_PAGE_PS)
            return 0; /* cannot descend into large page */
        if (flags & VM_PAGE_USER) {
            entry |= VM_PAGE_USER;
            *entry_ptr = entry;
        }
        return entry & VM_PAGE_MASK;
    }
    phys = alloc_frame_zeroed(space);
    if (phys == 0)
        return 0;
    *entry_ptr = phys | VM_PAGE_PRESENT | VM_PAGE_WRITABLE |
                 (entry & VM_PAGE_USER) | (flags & VM_PAGE_USER);
    return phys;
}

static uint64_t *find_pte(const vm_space_t *space, uint64_t virt,
                          vm_page_table_t **pt_out)
{
    vm_page_table_t *pml4, *pdpt, *pd, *pt;
    uint64_t e;
    if (!vm_addr_canonical(virt))
        return 0;
    pml4 = table_of(space, space->pd_phys);
    if (!pml4) return 0;
    e = pml4->entries[idx_pml4(virt)];
    if (!(e & VM_PAGE_PRESENT) || (e & VM_PAGE_PS)) return 0;
    pdpt = table_of(space, e & VM_PAGE_MASK);
    if (!pdpt) return 0;
    e = pdpt->entries[idx_pdpt(virt)];
    if (!(e & VM_PAGE_PRESENT) || (e & VM_PAGE_PS)) return 0;
    pd = table_of(space, e & VM_PAGE_MASK);
    if (!pd) return 0;
    e = pd->entries[idx_pd(virt)];
    if (!(e & VM_PAGE_PRESENT)) return 0;
    if (e & VM_PAGE_PS) { /* signal large page via NULL PT? handled by caller translate */
        if (pt_out) *pt_out = 0;
        return 0;
    }
    pt = table_of(space, e & VM_PAGE_MASK);
    if (!pt) return 0;
    if (pt_out) *pt_out = pt;
    return &pt->entries[idx_pt(virt)];
}

static int vm_space_create_locked(vm_space_t *space, const vm_ops_t *ops)
{
    uint64_t root;
    if (!space || !ops_valid(ops))
        return VM_ERR_INVAL;
    space->pd_phys = 0;
    space->pcid = 0;
    space->ops = *ops;
    space->ready = false;
    space->is_kernel = false;
    space->pcid_flush_needed = true;
    root = alloc_frame_zeroed(space);
    if (root == 0)
        return VM_ERR_NOMEM;
    space->pd_phys = root;
    space->ready = true;
    return VM_OK;
}

int vm_space_create(vm_space_t *space, const vm_ops_t *ops)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_space_create_locked(space, ops);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static int vm_space_init_locked(vm_space_t *space, uint64_t pd_phys,
                                const vm_ops_t *ops)
{
    if (!space || !ops_valid(ops) || pd_phys == 0 ||
        (pd_phys & (VM_PAGE_SIZE - 1)) != 0)
        return VM_ERR_INVAL;
    space->pd_phys = pd_phys;
    space->pcid = 0;
    space->ops = *ops;
    space->ready = true;
    space->is_kernel = false;
    space->pcid_flush_needed = true;
    return VM_OK;
}

int vm_space_init(vm_space_t *space, uint64_t pd_phys, const vm_ops_t *ops)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_space_init_locked(space, pd_phys, ops);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static void destroy_table(vm_space_t *space, uint64_t table_phys, int level)
{
    vm_page_table_t *t = table_of(space, table_phys);
    uint32_t i;
    if (!t) return;
    for (i = 0; i < VM_TABLE_ENTRIES; i++) {
        uint64_t e = t->entries[i];
        if (!(e & VM_PAGE_PRESENT))
            continue;
        if (level == 0) {
            /* В PT bit7 — PAT, а не PS: освобождаем как leaf. */
            release_entry(space, e);
            continue;
        }
        if (e & VM_PAGE_PS)
            continue;
        {
            uint64_t child = e & VM_PAGE_MASK;
            destroy_table(space, child, level - 1);
            if (space->ops.free_frame)
                space->ops.free_frame(space->ops.ud, child);
        }
    }
}

static void vm_space_destroy_locked(vm_space_t *space)
{
    if (!space || !space->ready || space->is_kernel)
        return;
    destroy_table(space, space->pd_phys, 3);
    if (space->ops.free_frame)
        space->ops.free_frame(space->ops.ud, space->pd_phys);
    vm_pcid_release(space);
    space->pd_phys = 0;
    space->ops.ud = 0;
    space->ops.frame_ptr = 0;
    space->ops.alloc_frame = 0;
    space->ops.free_frame = 0;
    space->ops.refcounts = 0;
    space->ops.refcount_base = 0;
    space->ops.refcount_frames = 0;
    space->ready = false;
    space->pcid_flush_needed = false;
}

void vm_space_destroy(vm_space_t *space)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    vm_space_destroy_locked(space);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
}

static int map_memory_locked(vm_space_t *space, uintptr_t virt_in, uint64_t phys,
                             uint32_t flags)
{
    uint64_t virt = (uint64_t)virt_in;
    vm_page_table_t *pml4, *pdpt, *pd, *pt;
    uint64_t *ep, tphys;
    uint64_t *pte;
    uint16_t *ref;

    if (!space || !space->ready || !ops_valid(&space->ops))
        return VM_ERR_INVAL;
    if ((virt & (VM_PAGE_SIZE - 1)) != 0 ||
        (phys & (VM_PAGE_SIZE - 1)) != 0)
        return VM_ERR_INVAL;
    if ((phys & ~VM_PAGE_MASK) != 0)
        return VM_ERR_INVAL;
    if (!vm_addr_canonical(virt))
        return VM_ERR_INVAL;
    if ((flags & (uint32_t)VM_PAGE_NX) && !vm_nx_available())
        return VM_ERR_UNSUPPORTED;

    flags = (flags & (uint32_t)VM_PAGE_ALLOWED_INPUT) | (uint32_t)VM_PAGE_PRESENT;
    flags &= ~(uint32_t)VM_PAGE_COW;

    pml4 = table_of(space, space->pd_phys);
    if (!pml4) return VM_ERR_INVAL;
    ep = &pml4->entries[idx_pml4(virt)];
    tphys = ensure_next_table(space, ep, flags);
    if (!tphys) return VM_ERR_NOMEM;
    pdpt = table_of(space, tphys);
    ep = &pdpt->entries[idx_pdpt(virt)];
    tphys = ensure_next_table(space, ep, flags);
    if (!tphys) return VM_ERR_NOMEM;
    pd = table_of(space, tphys);
    ep = &pd->entries[idx_pd(virt)];
    tphys = ensure_next_table(space, ep, flags);
    if (!tphys) return VM_ERR_NOMEM;
    pt = table_of(space, tphys);
    if (!pt) return VM_ERR_INVAL;
    pte = &pt->entries[idx_pt(virt)];
    if (*pte & VM_PAGE_PRESENT)
        return VM_ERR_EXIST;

    ref = (flags & (uint32_t)VM_PAGE_NO_REF) ? 0 : ref_ptr(space, phys);
    if (ref && *ref == 0xFFFFu)
        return VM_ERR_REFCOUNT;
    *pte = (phys & VM_PAGE_MASK) |
           (uint64_t)(flags & ~(uint32_t)VM_PAGE_NX) |
           ((flags & (uint32_t)VM_PAGE_NX) ? VM_PAGE_NX_BIT : 0ULL);
    if (ref)
        (*ref)++;
    vm_tlb_flush_space_page(space, virt);
    return VM_OK;
}

int map_memory(vm_space_t *space, uintptr_t virt_in, uint64_t phys,
               uint32_t flags)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = map_memory_locked(space, virt_in, phys, flags);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static int unmap_memory_locked(vm_space_t *space, uintptr_t virt_in)
{
    uint64_t virt = (uint64_t)virt_in;
    vm_page_table_t *pml4, *pdpt, *pd, *pt;
    uint64_t *ep, *pte, e, pt_phys;
    uint16_t *dummy = 0;

    if (!space || !space->ready)
        return VM_ERR_INVAL;
    if ((virt & (VM_PAGE_SIZE - 1)) != 0)
        return VM_ERR_INVAL;
    if (!vm_addr_canonical(virt))
        return VM_ERR_INVAL;
    pml4 = table_of(space, space->pd_phys);
    if (!pml4) return VM_ERR_INVAL;
    ep = &pml4->entries[idx_pml4(virt)];
    if (!(*ep & VM_PAGE_PRESENT) || (*ep & VM_PAGE_PS)) return VM_ERR_NOTFOUND;
    pdpt = table_of(space, *ep & VM_PAGE_MASK);
    if (!pdpt) return VM_ERR_INVAL;
    ep = &pdpt->entries[idx_pdpt(virt)];
    if (!(*ep & VM_PAGE_PRESENT) || (*ep & VM_PAGE_PS)) return VM_ERR_NOTFOUND;
    pd = table_of(space, *ep & VM_PAGE_MASK);
    if (!pd) return VM_ERR_INVAL;
    ep = &pd->entries[idx_pd(virt)];
    if (!(*ep & VM_PAGE_PRESENT) || (*ep & VM_PAGE_PS)) return VM_ERR_NOTFOUND;
    pt_phys = *ep & VM_PAGE_MASK;
    pt = table_of(space, pt_phys);
    if (!pt) return VM_ERR_INVAL;
    pte = &pt->entries[idx_pt(virt)];
    if (!(*pte & VM_PAGE_PRESENT)) return VM_ERR_NOTFOUND;
    e = *pte;
    *pte = 0;
    release_entry(space, e);

    (void)dummy;
    /* Empty PT: free it and clear PDE. */
    {
        bool empty = true;
        for (uint32_t i = 0; i < VM_TABLE_ENTRIES; i++)
            if (pt->entries[i] & VM_PAGE_PRESENT) { empty = false; break; }
        if (empty) {
            vm_page_table_t *pd_t = pd;
            *ep = 0;
            if (space->ops.free_frame)
                space->ops.free_frame(space->ops.ud, pt_phys);
            /* Clear PD if empty, then PDPT if empty. */
            {
                bool pd_empty = true;
                for (uint32_t i = 0; i < VM_TABLE_ENTRIES; i++)
                    if (pd_t->entries[i] & VM_PAGE_PRESENT) { pd_empty = false; break; }
                if (pd_empty) {
                    uint64_t pd_phys;
                    uint64_t *pde_ptr = &pdpt->entries[idx_pdpt(virt)];
                    pd_phys = *pde_ptr & VM_PAGE_MASK;
                    *pde_ptr = 0;
                    if (space->ops.free_frame)
                        space->ops.free_frame(space->ops.ud, pd_phys);
                    {
                        bool pdpt_empty = true;
                        for (uint32_t i = 0; i < VM_TABLE_ENTRIES; i++)
                            if (pdpt->entries[i] & VM_PAGE_PRESENT) { pdpt_empty = false; break; }
                        if (pdpt_empty) {
                            uint64_t pdpt_phys = pml4->entries[idx_pml4(virt)] & VM_PAGE_MASK;
                            pml4->entries[idx_pml4(virt)] = 0;
                            if (space->ops.free_frame)
                                space->ops.free_frame(space->ops.ud, pdpt_phys);
                        }
                    }
                }
            }
        }
    }
    vm_tlb_flush_space_page(space, virt);
    return VM_OK;
}

int unmap_memory(vm_space_t *space, uintptr_t virt_in)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = unmap_memory_locked(space, virt_in);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

/* VM-006: безопасная арифметика размеров и диапазонов. */
bool vm_pages_to_bytes(uint32_t pages, uint64_t *bytes_out)
{
    uint64_t bytes;

    if (!bytes_out || pages == 0u)
        return false;
    bytes = (uint64_t)pages * VM_PAGE_SIZE;
    if (bytes == 0u || bytes / VM_PAGE_SIZE != (uint64_t)pages)
        return false;
    *bytes_out = bytes;
    return true;
}

bool vm_size_to_pages(uint64_t size, uint32_t *pages_out)
{
    uint64_t pages;

    if (!pages_out || size == 0u)
        return false;
    if (size > UINT64_MAX - (VM_PAGE_SIZE - 1u))
        return false;
    pages = (size + VM_PAGE_SIZE - 1u) / VM_PAGE_SIZE;
    if (pages == 0u || pages > (uint64_t)UINT32_MAX)
        return false;
    *pages_out = (uint32_t)pages;
    return true;
}

bool vm_range_within_limit(uint64_t start, uint64_t size, uint64_t limit)
{
    if (start > limit)
        return false;
    return size <= limit - start;
}

bool vm_phys_range_ok(uint64_t phys, uint32_t pages)
{
    uint64_t span;

    if (!vm_pages_to_bytes(pages, &span))
        return false;
    if ((phys & (VM_PAGE_SIZE - 1u)) != 0u)
        return false;
    if ((phys & ~VM_PAGE_MASK) != 0u)
        return false;
    /* Последняя база страницы не должна выходить за 52-битную маску. */
    return (span - VM_PAGE_SIZE) <= (VM_PAGE_MASK - phys);
}

/* VM-004: общий mapper не имеет искусственного ограничения 4 GiB.
 * Диапазон проверяется только по выравниванию и переполнению 64-битной
 * арифметики; физический адрес ограничен 52-битной маской PTE x86-64
 * (VM_PAGE_MASK), а не 4 GiB. Ранние boot-операции, которым действительно
 * нужен identity-диапазон ниже 4 GiB, используют специализированные
 * kernel_map_2m()/kernel_map_4k_identity() и этот контракт не наследуют. */
static bool vm_range_virt_ok(uintptr_t virt, uint32_t pages)
{
    uint64_t start = (uint64_t)virt;
    uint64_t bytes, last;
    uint32_t bits;

    if (!vm_pages_to_bytes(pages, &bytes))
        return false;
    if ((start & (VM_PAGE_SIZE - 1u)) != 0)
        return false;
    /* Без переполняющегося сложения: последний байт = start + bytes - 1. */
    if (bytes - 1u > UINT64_MAX - start)
        return false;
    last = start + (bytes - 1u);
    bits = vm_canonical_bits();
    if (!vm_addr_canonical_for(start, bits) ||
        !vm_addr_canonical_for(last, bits))
        return false;
    /* Начало и конец обязаны лежать в одной (lower или upper) половине:
     * иначе диапазон проходит через canonical hole. */
    return (start >> (bits - 1u)) == (last >> (bits - 1u));
}

static int vm_map_range_locked(vm_space_t *space, uintptr_t virt, uint64_t phys,
                               uint32_t pages, uint32_t flags)
{
    uint32_t i;
    int rc = VM_OK;
    if (!vm_range_virt_ok(virt, pages) ||
        !vm_phys_range_ok(phys, pages))
        return VM_ERR_INVAL;
    for (i = 0; i < pages; i++) {
        rc = map_memory(space, (uintptr_t)(virt + (uint64_t)i * VM_PAGE_SIZE),
                        phys + (uint64_t)i * VM_PAGE_SIZE, flags);
        if (rc != VM_OK) break;
    }
    if (rc != VM_OK) {
        for (uint32_t j = 0; j < i; j++)
            (void)unmap_memory(space, (uintptr_t)(virt + (uint64_t)j * VM_PAGE_SIZE));
    }
    return rc;
}

int vm_map_range(vm_space_t *space, uintptr_t virt, uint64_t phys,
                 uint32_t pages, uint32_t flags)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_map_range_locked(space, virt, phys, pages, flags);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static int vm_unmap_range_locked(vm_space_t *space, uintptr_t virt,
                                 uint32_t pages)
{
    uint32_t i;
    int first = VM_OK;
    if (!vm_range_virt_ok(virt, pages))
        return VM_ERR_INVAL;
    for (i = 0; i < pages; i++) {
        int rc = unmap_memory(space, (uintptr_t)(virt + (uint64_t)i * VM_PAGE_SIZE));
        if (rc != VM_OK && first == VM_OK) first = rc;
    }
    return first;
}

int vm_unmap_range(vm_space_t *space, uintptr_t virt, uint32_t pages)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_unmap_range_locked(space, virt, pages);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static uint32_t vm_pte_flags(uint64_t e)
{
    uint32_t fl = (uint32_t)(e & 0xFFFu) & ~(uint32_t)VM_PAGE_NO_REF;
    if (e & VM_PAGE_NX_BIT)
        fl |= (uint32_t)VM_PAGE_NX;
    return fl;
}

static bool vm_translate_locked(const vm_space_t *space, uintptr_t virt_in,
                                uint64_t *phys_out, uint32_t *flags_out)
{
    uint64_t virt = (uint64_t)virt_in;
    vm_page_table_t *pml4, *pdpt, *pd, *pt;
    uint64_t e, phys;
    uint32_t flags;
    if (!space || !space->ready) return false;
    if (!vm_addr_canonical(virt)) return false;
    pml4 = table_of(space, space->pd_phys);
    if (!pml4) return false;
    e = pml4->entries[idx_pml4(virt)];
    if (!(e & VM_PAGE_PRESENT)) return false;
    if (e & VM_PAGE_PS) return false;
    pdpt = table_of(space, e & VM_PAGE_MASK);
    if (!pdpt) return false;
    e = pdpt->entries[idx_pdpt(virt)];
    if (!(e & VM_PAGE_PRESENT)) return false;
    if (e & VM_PAGE_PS) {
        phys = (e & 0x000FFFFFC0000000ULL) | (virt & ((1ULL << 30) - 1));
        flags = vm_pte_flags(e);
        if (phys_out) *phys_out = phys;
        if (flags_out) *flags_out = flags;
        return true;
    }
    pd = table_of(space, e & VM_PAGE_MASK);
    if (!pd) return false;
    e = pd->entries[idx_pd(virt)];
    if (!(e & VM_PAGE_PRESENT)) return false;
    if (e & VM_PAGE_PS) {
        phys = (e & 0x000FFFFFFFE00000ULL) | (virt & ((1ULL << 21) - 1));
        flags = vm_pte_flags(e);
        if (phys_out) *phys_out = phys;
        if (flags_out) *flags_out = flags;
        return true;
    }
    pt = table_of(space, e & VM_PAGE_MASK);
    if (!pt) return false;
    e = pt->entries[idx_pt(virt)];
    if (!(e & VM_PAGE_PRESENT)) return false;
    phys = (e & VM_PAGE_MASK) | (virt & (VM_PAGE_SIZE - 1));
    flags = vm_pte_flags(e);
    if (phys_out) *phys_out = phys;
    if (flags_out) *flags_out = flags;
    return true;
}

bool vm_translate(const vm_space_t *space, uintptr_t virt_in,
                  uint64_t *phys_out, uint32_t *flags_out)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    bool ok = vm_translate_locked(space, virt_in, phys_out, flags_out);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return ok;
}

static uint64_t count_table_pages(const vm_space_t *space, uint64_t table_phys, int level)
{
    vm_page_table_t *t = table_of(space, table_phys);
    uint64_t n = 0;
    uint32_t i;
    if (!t) return 0;
    for (i = 0; i < VM_TABLE_ENTRIES; i++) {
        uint64_t e = t->entries[i];
        if (!(e & VM_PAGE_PRESENT)) continue;
        if (level == 0) { n++; continue; }
        if (e & VM_PAGE_PS) {
            n += (level == 1) ? 512u : 262144u;
            continue;
        }
        n += count_table_pages(space, e & VM_PAGE_MASK, level - 1);
    }
    return n;
}

uint32_t vm_mapped_pages(const vm_space_t *space)
{
    if (!space || !space->ready) return 0;
    return (uint32_t)count_table_pages(space, space->pd_phys, 3);
}

static uint32_t count_user_pages(const vm_space_t *space, uint64_t table_phys,
                                 int level)
{
    vm_page_table_t *t = table_of(space, table_phys);
    uint32_t n = 0;
    uint32_t i;
    if (!t) return 0;
    for (i = 0; i < VM_TABLE_ENTRIES; i++) {
        uint64_t e = t->entries[i];
        if (!(e & VM_PAGE_PRESENT)) continue;
        if (level == 0) {
            if (e & VM_PAGE_USER) n++;
            continue;
        }
        if (e & VM_PAGE_PS) {
            if (e & VM_PAGE_USER)
                n += (level == 1) ? 512u : 262144u;
            continue;
        }
        n += count_user_pages(space, e & VM_PAGE_MASK, level - 1);
    }
    return n;
}

uint32_t vm_user_pages(const vm_space_t *space)
{
    if (!space || !space->ready) return 0;
    return count_user_pages(space, space->pd_phys, 3);
}

bool vm_user_page_shared(const vm_space_t *space, uintptr_t virt)
{
    uint64_t *pte;

    if (!space || !space->ready)
        return false;
    pte = find_pte(space, (uint64_t)virt, 0);
    if (!pte || !(*pte & VM_PAGE_PRESENT) || !(*pte & VM_PAGE_USER))
        return false;
    return (*pte & VM_PAGE_NO_REF) != 0;
}

uint16_t vm_frame_refcount(const vm_space_t *space, uint64_t phys)
{
    uint16_t *ref;
    if (!space || !space->ready) return 0;
    ref = ref_ptr(space, phys & VM_PAGE_MASK);
    return ref ? *ref : 0;
}

/* --- copy / fork with CoW ------------------------------------------------ */

#if defined(__x86_64__) && !defined(VM_HOST_TEST)
static uint64_t clone_table_plain(vm_space_t *space, uint64_t src_phys, int level)
{
    vm_page_table_t *src = table_of(space, src_phys);
    vm_page_table_t *dst;
    uint64_t dst_phys;
    if (!src) return 0;
    dst_phys = alloc_frame_zeroed(space);
    if (!dst_phys) return 0;
    dst = table_of(space, dst_phys);
    if (!dst) {
        if (space->ops.free_frame) space->ops.free_frame(space->ops.ud, dst_phys);
        return 0;
    }
    for (uint32_t i = 0; i < VM_TABLE_ENTRIES; i++) {
        uint64_t e = src->entries[i];
        if (!(e & VM_PAGE_PRESENT)) continue;
        if (level == 0 || (e & VM_PAGE_PS)) {
            dst->entries[i] = e;
        } else {
            uint64_t child = clone_table_plain(space, e & VM_PAGE_MASK, level - 1);
            if (!child) {
                destroy_table(space, dst_phys, level);
                if (space->ops.free_frame) space->ops.free_frame(space->ops.ud, dst_phys);
                return 0;
            }
            dst->entries[i] = (child & VM_PAGE_MASK) | (e & ~VM_PAGE_MASK);
        }
    }
    return dst_phys;
}

int vm_user_space_create(vm_space_t *space)
{
    extern vm_space_t *vmem_kernel_space(void);
    vm_space_t *ks = vmem_kernel_space();
    uint64_t root;
    if (!space || !ks || !ks->ready)
        return VM_ERR_INVAL;
    space->pd_phys = 0;
    space->pcid = 0;
    space->ops = ks->ops;
    space->ready = false;
    space->is_kernel = false;
    space->pcid_flush_needed = true;
    root = clone_table_plain(space, ks->pd_phys, 3);
    if (!root)
        return VM_ERR_NOMEM;
    if (vm_pcid_assign(space) != 0) {
        destroy_table(space, root, 3);
        if (space->ops.free_frame)
            space->ops.free_frame(space->ops.ud, root);
        return VM_ERR_NOMEM;
    }
    space->pd_phys = root;
    space->ready = true;
    return VM_OK;
}
#endif

/* Инварианты fork/CoW (VM-003):
 *  - Для каждой present-страницы без VM_PAGE_NO_REF PTE владеет одной
 *    ссылкой на физический кадр; refcount кадра равен числу таких PTE во
 *    всех адресных пространствах.
 *  - Страницы с VM_PAGE_NO_REF (MMIO/framebuffer/IPC/DMA) не владеют кадром,
 *    не меняют refcount и не переводятся в CoW.
 *  - После успешного fork writable-страницы родителя и ребёнка имеют
 *    !WRITABLE|COW; запись разрешается через vm_cow_resolve().
 *
 * Fork двухфазный:
 *  1. clone_fork_table() только строит таблицы child и увеличивает refcount
 *     листовых страниц, не изменяя PTE родителя. При любой ошибке
 *     vm_space_destroy(child) освобождает таблицы и откатывает все уже
 *     увеличенные refcount; адресное пространство родителя не меняется.
 *  2. commit_fork_table() после успешного клонирования и vm_pcid_assign()
 *     переводит writable PTE родителя в !WRITABLE|COW с TLB flush.
 *     Эта фаза не выделяет память и не может завершиться ошибкой. */
static int clone_fork_table(vm_space_t *parent, vm_space_t *child,
                            uint64_t ptbl_phys, uint64_t ctbl_phys, int level,
                            uint64_t virt_base)
{
    vm_page_table_t *pt = table_of(parent, ptbl_phys);
    vm_page_table_t *ct = table_of(child, ctbl_phys);
    (void)virt_base;
    if (!pt || !ct) return VM_ERR_INVAL;
    for (uint32_t i = 0; i < VM_TABLE_ENTRIES; i++) {
        uint64_t e = pt->entries[i];
        if (!(e & VM_PAGE_PRESENT)) continue;
        if (level == 0) {
            uint16_t *ref;
            uint64_t child_e = e;
            if (e & VM_PAGE_NO_REF) {
                ct->entries[i] = child_e;
                continue;
            }
            ref = ref_ptr(parent, e & VM_PAGE_MASK);
            if (ref) {
                if (*ref == 0xFFFFu) return VM_ERR_REFCOUNT;
                (*ref)++;
            }
            if (e & VM_PAGE_WRITABLE) {
                child_e &= ~VM_PAGE_WRITABLE;
                child_e |= VM_PAGE_COW;
            }
            ct->entries[i] = child_e;
        } else if (e & VM_PAGE_PS) {
            ct->entries[i] = e;
        } else {
            uint64_t child_tbl = alloc_frame_zeroed(child);
            if (!child_tbl) return VM_ERR_NOMEM;
            ct->entries[i] = (child_tbl & VM_PAGE_MASK) | (e & ~VM_PAGE_MASK);
            int rc = clone_fork_table(parent, child, e & VM_PAGE_MASK,
                                      child_tbl, level - 1,
                                      virt_base + ((uint64_t)i << (12 + 9 * level)));
            if (rc != VM_OK) {
                destroy_table(child, child_tbl, level - 1);
                if (child->ops.free_frame)
                    child->ops.free_frame(child->ops.ud, child_tbl);
                ct->entries[i] = 0;
                return rc;
            }
        }
    }
    return VM_OK;
}

static void commit_fork_table(vm_space_t *parent, uint64_t ptbl_phys,
                              int level, uint64_t virt_base)
{
    vm_page_table_t *pt = table_of(parent, ptbl_phys);
    if (!pt) return;
    for (uint32_t i = 0; i < VM_TABLE_ENTRIES; i++) {
        uint64_t e = pt->entries[i];
        if (!(e & VM_PAGE_PRESENT)) continue;
        if (level == 0) {
            if (!(e & VM_PAGE_NO_REF) && (e & VM_PAGE_WRITABLE)) {
                pt->entries[i] = (e & ~VM_PAGE_WRITABLE) | VM_PAGE_COW;
                vm_tlb_flush_space_page(parent,
                    virt_base + (uint64_t)i * VM_PAGE_SIZE);
            }
        } else if (!(e & VM_PAGE_PS)) {
            commit_fork_table(parent, e & VM_PAGE_MASK, level - 1,
                              virt_base + ((uint64_t)i << (12 + 9 * level)));
        }
    }
}

static int vm_space_fork_locked(const vm_space_t *parent_in,
                                vm_space_t *child)
{
    vm_space_t *parent = (vm_space_t *)parent_in;
    uint64_t root;
    int rc;
    if (!parent || !parent->ready || !child || child == parent)
        return VM_ERR_INVAL;
    if (!parent->ops.refcounts)
        return VM_ERR_REFCOUNT;
    child->pd_phys = 0;
    child->pcid = 0;
    child->ops = parent->ops;
    child->ready = false;
    child->is_kernel = false;
    child->pcid_flush_needed = true;
    root = alloc_frame_zeroed(child);
    if (!root) return VM_ERR_NOMEM;
    child->pd_phys = root;
    child->ready = true;
    rc = clone_fork_table(parent, child, parent->pd_phys, root, 3, 0);
    if (rc != VM_OK) {
        vm_space_destroy(child);
        return rc;
    }
    if (vm_pcid_assign(child) != 0) {
        vm_space_destroy(child);
        return VM_ERR_NOMEM;
    }
    /* Все точки отказа пройдены: commit не выделяет память и не меняет
     * refcount, поэтому PTE родителя можно менять без rollback-веток. */
    commit_fork_table(parent, parent->pd_phys, 3, 0);
    return VM_OK;
}

int vm_space_fork(const vm_space_t *parent_in, vm_space_t *child)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_space_fork_locked(parent_in, child);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static int vm_cow_mark_shared_locked(vm_space_t *space, uintptr_t virt)
{
    uint64_t *pte, e;
    if (!space || !space->ready) return VM_ERR_INVAL;
    pte = find_pte(space, (uint64_t)virt, 0);
    if (!pte || (*pte & VM_PAGE_PRESENT) == 0) return VM_ERR_NOTFOUND;
    e = *pte;
    if (e & VM_PAGE_COW) return VM_OK;
    if (!(e & VM_PAGE_WRITABLE)) return VM_ERR_INVAL;
    *pte = (e & ~VM_PAGE_WRITABLE) | VM_PAGE_COW;
    vm_tlb_flush_space_page(space, (uint64_t)virt & ~(VM_PAGE_SIZE - 1));
    return VM_OK;
}

int vm_cow_mark_shared(vm_space_t *space, uintptr_t virt)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_cow_mark_shared_locked(space, virt);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static int vm_cow_resolve_locked(vm_space_t *space, uintptr_t virt_in)
{
    uint64_t virt = (uint64_t)virt_in;
    uint64_t *pte, e, phys, new_phys;
    uint16_t *ref, *new_ref;
    void *src, *dst;
    if (!space || !space->ready) return VM_ERR_INVAL;
    pte = find_pte(space, virt, 0);
    if (!pte || (*pte & VM_PAGE_PRESENT) == 0) return VM_ERR_NOTFOUND;
    e = *pte;
    if (!(e & VM_PAGE_COW)) return VM_ERR_INVAL;
    if (e & VM_PAGE_WRITABLE) { *pte = e & ~VM_PAGE_COW; return VM_OK; }
    phys = e & VM_PAGE_MASK;
    ref = ref_ptr(space, phys);
    if (!ref || *ref == 0) return VM_ERR_REFCOUNT;
    if (*ref == 1) {
        *pte = (e | VM_PAGE_WRITABLE) & ~VM_PAGE_COW;
        vm_tlb_flush_space_page(space, virt & ~(VM_PAGE_SIZE - 1));
        return VM_OK;
    }
    new_phys = alloc_frame_zeroed(space);
    if (!new_phys) return VM_ERR_NOMEM;
    src = space->ops.frame_ptr(space->ops.ud, phys);
    dst = space->ops.frame_ptr(space->ops.ud, new_phys);
    if (!src || !dst) {
        if (space->ops.free_frame) space->ops.free_frame(space->ops.ud, new_phys);
        return VM_ERR_INVAL;
    }
    vm_copy_bytes(dst, src, VM_PAGE_SIZE);
    (*ref)--;
    new_ref = ref_ptr(space, new_phys);
    if (new_ref) *new_ref = 1;
    *pte = (new_phys & VM_PAGE_MASK) |
           (e & (VM_PAGE_WRITABLE | VM_PAGE_USER | VM_PAGE_PWT |
                 VM_PAGE_PCD | VM_PAGE_PAT)) |
           VM_PAGE_PRESENT | VM_PAGE_WRITABLE | (e & VM_PAGE_NX_BIT);
    *pte &= ~(VM_PAGE_COW | VM_PAGE_NO_REF);
    vm_tlb_flush_space_page(space, virt & ~(VM_PAGE_SIZE - 1));
    return VM_OK;
}

int vm_cow_resolve(vm_space_t *space, uintptr_t virt_in)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_cow_resolve_locked(space, virt_in);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

/* SYS-004: один page-chunk user<->kernel копирования удерживает VM-lock,
 * поэтому конкурентный unmap/free не может освободить кадр во время
 * memcpy; отдельный pin/refcount не нужен, а удержание lock ограничено
 * одним 4-KiB чанком. */
int vm_user_copy_page(vm_space_t *space, uintptr_t virt_in, int write,
                      vm_user_copy_page_fn fn, void *ctx)
{
    uint32_t lf;
    uint64_t phys = 0, page_phys;
    uint32_t flags = 0;
    uint32_t page_off, max_len;
    void *page;
    int rc;

    if (!space || !space->ready || !fn)
        return VM_ERR_INVAL;
    lf = spin_lock_irqsave(&g_vmem_lock);
    if (!vm_translate_locked(space, virt_in, &phys, &flags)) {
        spin_unlock_irqrestore(&g_vmem_lock, lf);
        return VM_ERR_NOTFOUND;
    }
    if (!(flags & VM_PAGE_PRESENT) || !(flags & VM_PAGE_USER)) {
        spin_unlock_irqrestore(&g_vmem_lock, lf);
        return VM_ERR_INVAL;
    }
    if (write && !(flags & VM_PAGE_WRITABLE)) {
        if (!(flags & VM_PAGE_COW)) {
            spin_unlock_irqrestore(&g_vmem_lock, lf);
            return VM_ERR_EXIST;
        }
        rc = vm_cow_resolve_locked(space, virt_in);
        if (rc != VM_OK) {
            spin_unlock_irqrestore(&g_vmem_lock, lf);
            return rc;
        }
        if (!vm_translate_locked(space, virt_in, &phys, &flags) ||
            !(flags & VM_PAGE_PRESENT) || !(flags & VM_PAGE_USER) ||
            !(flags & VM_PAGE_WRITABLE)) {
            spin_unlock_irqrestore(&g_vmem_lock, lf);
            return VM_ERR_EXIST;
        }
    }
    page_off = (uint32_t)((uint64_t)virt_in & (VM_PAGE_SIZE - 1u));
    max_len = (uint32_t)(VM_PAGE_SIZE - page_off);
    page_phys = phys & ~(uint64_t)(VM_PAGE_SIZE - 1u);
    page = space->ops.frame_ptr(space->ops.ud, page_phys);
    if (!page) {
        spin_unlock_irqrestore(&g_vmem_lock, lf);
        return VM_ERR_INVAL;
    }
    rc = fn(ctx, page, page_off, max_len);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static bool vm_handle_page_fault_locked(vm_space_t *space, uintptr_t addr,
                                        uint32_t err_code)
{
    uint64_t *pte;
    if (!space || !space->ready) return false;
    if (!(err_code & VM_PF_WRITE)) return false;
    pte = find_pte(space, (uint64_t)addr, 0);
    if (!pte || (*pte & VM_PAGE_PRESENT) == 0 || !(*pte & VM_PAGE_COW))
        return false;
    if ((err_code & VM_PF_USER) && !(*pte & VM_PAGE_USER))
        return false;
    return vm_cow_resolve(space, addr) == VM_OK;
}

bool vm_handle_page_fault(vm_space_t *space, uintptr_t addr, uint32_t err_code)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    bool ok = vm_handle_page_fault_locked(space, addr, err_code);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return ok;
}

/* --- Пользовательские страницы ----------------------------------------- */

static int vm_user_flags_valid(uint32_t flags)
{
    /* Пользовательская страница обязана иметь USER и не может содержать
     * служебные/неизвестные биты. */
    if (!(flags & VM_PAGE_USER))
        return 0;
    if (flags & ~VM_PAGE_USER_ALLOWED)
        return 0;
    return 1;
}

static int vm_user_ensure_page_locked(vm_space_t *space, uintptr_t virt_in,
                                      uint32_t flags, uint64_t *phys_out)
{
    uint64_t virt = (uint64_t)virt_in & ~(VM_PAGE_SIZE - 1);
    uint64_t phys, existing;
    uint32_t fl;
    int rc;
    if (!space || !space->ready) return VM_ERR_INVAL;
    if (!vm_user_flags_valid(flags)) return VM_ERR_INVAL;
    if ((flags & (uint32_t)VM_PAGE_NX) && !vm_nx_available())
        return VM_ERR_UNSUPPORTED;
    if (vm_translate(space, virt, &existing, &fl)) {
        /* Существующее отображение должно быть пользовательским и иметь
         * ровно запрошенные права. Ядровые/супервизорные и чужие
         * отображения в окне процесса не отдаём; права существующей
         * страницы не меняем неявно (см. vm_user_protect). */
        if (!(fl & VM_PAGE_USER))
            return VM_ERR_EXIST;
        if ((fl & VM_PAGE_RIGHTS_MASK) != (flags & VM_PAGE_RIGHTS_MASK))
            return VM_ERR_EXIST;
        if (phys_out) *phys_out = existing & VM_PAGE_MASK;
        return VM_OK;
    }
    phys = alloc_frame_zeroed(space);
    if (phys == 0) return VM_ERR_NOMEM;
    rc = map_memory(space, (uintptr_t)virt, phys, flags);
    if (rc != VM_OK) {
        if (space->ops.free_frame) space->ops.free_frame(space->ops.ud, phys);
        return rc;
    }
    if (phys_out) *phys_out = phys;
    return VM_OK;
}

int vm_user_ensure_page(vm_space_t *space, uintptr_t virt_in, uint32_t flags,
                        uint64_t *phys_out)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_user_ensure_page_locked(space, virt_in, flags, phys_out);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

static int vm_user_alloc_page_locked(vm_space_t *space, uintptr_t virt_in,
                                     uint32_t flags, uint64_t *phys_out)
{
    uint64_t virt = (uint64_t)virt_in & ~(VM_PAGE_SIZE - 1);
    if (!space || !space->ready) return VM_ERR_INVAL;
    if (!vm_user_flags_valid(flags)) return VM_ERR_INVAL;
    if ((flags & (uint32_t)VM_PAGE_NX) && !vm_nx_available())
        return VM_ERR_UNSUPPORTED;
    if (vm_translate(space, virt, 0, 0))
        return VM_ERR_EXIST;
    return vm_user_ensure_page(space, virt_in, flags, phys_out);
}

int vm_user_alloc_page(vm_space_t *space, uintptr_t virt_in, uint32_t flags,
                       uint64_t *phys_out)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_user_alloc_page_locked(space, virt_in, flags, phys_out);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

int vm_user_ensure_writable_page(vm_space_t *space, uintptr_t virt_in,
                                 uint64_t *phys_out)
{
    uint32_t flags = VM_PAGE_WRITABLE | VM_PAGE_USER;

    /* Без NX нельзя гарантировать W^X для стека/heap: не создаём
     * writable-и-исполняемую страницу по умолчанию. */
    if (!vm_nx_available())
        return VM_ERR_UNSUPPORTED;
    flags |= (uint32_t)VM_PAGE_NX;
    return vm_user_ensure_page(space, virt_in, flags, phys_out);
}

static int vm_user_protect_locked(vm_space_t *space, uintptr_t virt_in,
                                  uint32_t flags)
{
    uint64_t virt = (uint64_t)virt_in & ~(VM_PAGE_SIZE - 1);
    uint64_t *pte, e;
    if (!space || !space->ready) return VM_ERR_INVAL;
    if (!vm_user_flags_valid(flags)) return VM_ERR_INVAL;
    if ((flags & (uint32_t)VM_PAGE_NX) && !vm_nx_available())
        return VM_ERR_UNSUPPORTED;
    pte = find_pte(space, virt, 0);
    if (!pte || !(*pte & VM_PAGE_PRESENT)) return VM_ERR_NOTFOUND;
    e = *pte;
    if (!(e & VM_PAGE_USER)) return VM_ERR_EXIST;
    if (e & VM_PAGE_COW) return VM_ERR_EXIST; /* CoW требует отдельного resolve */
    *pte = (e & VM_PAGE_MASK) |
           (uint64_t)(flags & ~(uint32_t)VM_PAGE_NX) |
           VM_PAGE_PRESENT |
           (e & (VM_PAGE_ACCESSED | VM_PAGE_DIRTY)) |
           (e & VM_PAGE_NO_REF) |
           ((flags & (uint32_t)VM_PAGE_NX) ? VM_PAGE_NX_BIT : 0ULL);
    vm_tlb_flush_space_page(space, virt);
    return VM_OK;
}

int vm_user_protect(vm_space_t *space, uintptr_t virt_in, uint32_t flags)
{
    uint32_t lf = spin_lock_irqsave(&g_vmem_lock);
    int rc = vm_user_protect_locked(space, virt_in, flags);
    spin_unlock_irqrestore(&g_vmem_lock, lf);
    return rc;
}

/* --- hardware wrapper ---------------------------------------------------- */

#if defined(__x86_64__) && !defined(VM_HOST_TEST)

#include "physmem.h"
#include "printk.h"
#include "cpu.h"
#include "ap.h"
#include "smp.h"
#include "percpu.h"

#ifndef VM_PCID_MAX
#define VM_PCID_MAX 0x0FFFu
#endif

static vm_space_t g_kernel_space;
vm_space_t *volatile vmem_current_ptr;
static bool g_vmem_ready;
static bool g_paging_on;
static bool g_pcid_enabled;
static uint8_t g_pcid_used[VM_PCID_MAX + 1u];
static uint16_t g_pcid_next = 1u;

static void vmem_nx_enable(void)
{
    uint32_t lo, hi;
    const uint32_t msr = 0xC0000080u;

    if (!cpu_has_nx()) {
        g_nx_enabled = false;
        klog_print(KLOG_WARNING,
                   "[vmem] NX unsupported: W^X cannot be enforced\n");
        return;
    }
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    if (!(lo & (1u << 11))) {
        lo |= (1u << 11); /* EFER.NXE */
        __asm__ volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(msr));
    }
    g_nx_enabled = true;
    klog_print(KLOG_INFO, "[vmem] NX enabled (EFER.NXE)\n");
}

static void vmem_pcid_enable(void)
{
    uint64_t cr4;

    if (!cpu_has_pcid())
        return;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 17); /* CR4.PCIDE */
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");
    g_pcid_enabled = true;
}

void vmem_enable_cpu(void)
{
    uint32_t lo, hi;
    const uint32_t msr = 0xC0000080u;

    if (cpu_has_nx()) {
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
        if (!(lo & (1u << 11))) {
            lo |= (1u << 11); /* EFER.NXE */
            __asm__ volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(msr));
        }
    }
    if (g_pcid_enabled) {
        uint64_t cr4;
        __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
        cr4 |= (1ULL << 17); /* CR4.PCIDE */
        __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");
    }
}

static int vm_pcid_assign(vm_space_t *space)
{
    uint16_t start, p;
    unsigned n;

    if (!space)
        return -1;
    space->pcid = 0;
    space->pcid_flush_needed = true;
    if (!g_pcid_enabled)
        return 0;
    start = g_pcid_next;
    if (start == 0u || start > VM_PCID_MAX)
        start = 1u;
    p = start;
    for (n = 0; n < VM_PCID_MAX; n++) {
        if (!g_pcid_used[p]) {
            g_pcid_used[p] = 1u;
            space->pcid = p;
            g_pcid_next = (uint16_t)((p == VM_PCID_MAX) ? 1u : (p + 1u));
            return 0;
        }
        p++;
        if (p > VM_PCID_MAX)
            p = 1u;
    }
    return -1;
}

static void vm_pcid_release(vm_space_t *space)
{
    if (!space)
        return;
    if (g_pcid_enabled && space->pcid != 0u && space->pcid <= VM_PCID_MAX)
        g_pcid_used[space->pcid] = 0u;
    space->pcid = 0u;
    space->pcid_flush_needed = false;
}

static void vm_tlb_flush_space_page(vm_space_t *space, uint64_t virt)
{
    if (!space)
        return;
    if (!g_pcid_enabled || space == vmem_current_space()) {
        __asm__ volatile("invlpg %0"
                         : : "m"(*(volatile char *)(uintptr_t)virt) : "memory");
    } else {
        /* Адресное пространство не активно локально: при следующем
         * переключении на него CR3 будет загружен без no-flush бита. */
        space->pcid_flush_needed = true;
    }
    /* SMP-001/SMP-003: удалить устаревший перевод и на других CPU. */
    if (smp_hw_count() > 1)
        smp_tlb_shootdown(virt);
}

uint64_t vmem_cr3_for_space(vm_space_t *space)
{
    uint64_t cr3;

    if (!space || !space->ready)
        return 0;
    cr3 = space->pd_phys & VM_PAGE_MASK;
    if (!g_pcid_enabled)
        return cr3;
    cr3 |= (uint64_t)(space->pcid & (uint16_t)VM_PCID_MASK);
    if (space->pcid_flush_needed) {
        space->pcid_flush_needed = false;
    } else {
        cr3 |= VM_CR3_NOFLUSH;
    }
    return cr3;
}

bool vmem_pcid_enabled(void)
{
    return g_pcid_enabled;
}

static void *kernel_frame_ptr(void *ud, uint64_t phys)
{
    (void)ud;
    return (void *)(uintptr_t)phys;
}

static uint64_t kernel_alloc_frame(void *ud)
{
    (void)ud;
    return alloc_page();
}

static void kernel_free_frame(void *ud, uint64_t phys)
{
    (void)ud;
    free_page(phys);
}

static uint64_t kernel_ensure_2m_table(vm_space_t *space, uint64_t *entry,
                                       uint32_t flags)
{
    return ensure_next_table(space, entry, flags);
}

static bool kernel_map_2m(vm_space_t *space, uint64_t virt, uint64_t phys,
                          uint64_t flags)
{
    vm_page_table_t *pml4 = table_of(space, space->pd_phys);
    vm_page_table_t *pdpt, *pd;
    uint64_t e, t;
    uint32_t uflags = (uint32_t)(flags & VM_PAGE_USER);
    if (!pml4 || !vm_addr_canonical(virt)) return false;
    e = pml4->entries[idx_pml4(virt)];
    t = kernel_ensure_2m_table(space, &e, uflags);
    if (!t) return false;
    pml4->entries[idx_pml4(virt)] = t | VM_PAGE_PRESENT | VM_PAGE_WRITABLE |
                                    (e & VM_PAGE_USER);
    pdpt = table_of(space, t);
    if (!pdpt) return false;
    e = pdpt->entries[idx_pdpt(virt)];
    t = kernel_ensure_2m_table(space, &e, uflags);
    if (!t) return false;
    pdpt->entries[idx_pdpt(virt)] = t | VM_PAGE_PRESENT | VM_PAGE_WRITABLE |
                                    (e & VM_PAGE_USER);
    pd = table_of(space, t);
    if (!pd) return false;
    pd->entries[idx_pd(virt)] = (phys & ~0x1FFFFFULL) |
                                flags | VM_PAGE_PRESENT | VM_PAGE_WRITABLE |
                                VM_PAGE_PS;
    return true;
}

static bool kernel_map_4k_identity(vm_space_t *space, uint64_t start,
                                   uint64_t end, uint32_t flags)
{
    uint64_t a;
    for (a = start; a < end; a += VM_PAGE_SIZE) {
        if (map_memory(space, (uintptr_t)a, a, flags) != VM_OK)
            return false;
    }
    return true;
}

static bool vmem_kernel_probe(bool with_cow)
{
    const uint64_t v1 = 0x0000008000000000ULL;
    const uint64_t v2 = v1 + VM_PAGE_SIZE;
    uint64_t phys = 0, ph1 = 0, ph2 = 0;
    volatile uint64_t *p1, *p2;
    bool mapped1 = false, mapped2 = false, ok = false;

    phys = alloc_page();
    if (phys == 0) return false;
    if (map_memory(&g_kernel_space, (uintptr_t)v1, phys, VM_PAGE_WRITABLE) != VM_OK)
        goto out;
    mapped1 = true;
    p1 = (volatile uint64_t *)(uintptr_t)v1;
    *p1 = 0x1122334455667788ULL;
    if (*p1 != 0x1122334455667788ULL) goto out;
    if (!vm_translate(&g_kernel_space, (uintptr_t)v1, &ph1, 0) || ph1 != phys)
        goto out;
    if (with_cow) {
        if (map_memory(&g_kernel_space, (uintptr_t)v2, phys, VM_PAGE_WRITABLE) != VM_OK)
            goto out;
        mapped2 = true;
        if (vm_cow_mark_shared(&g_kernel_space, (uintptr_t)v1) != VM_OK ||
            vm_cow_mark_shared(&g_kernel_space, (uintptr_t)v2) != VM_OK)
            goto out;
        if (*p1 != 0x1122334455667788ULL) goto out;
        p2 = (volatile uint64_t *)(uintptr_t)v2;
        *p2 = 0x8877665544332211ULL;
        if (*p2 != 0x8877665544332211ULL || *p1 != 0x1122334455667788ULL)
            goto out;
        if (!vm_translate(&g_kernel_space, (uintptr_t)v1, &ph1, 0) ||
            !vm_translate(&g_kernel_space, (uintptr_t)v2, &ph2, 0) ||
            ph1 != phys || ph2 == phys)
            goto out;
    }
    ok = true;
out:
    if (mapped2) (void)unmap_memory(&g_kernel_space, (uintptr_t)v2);
    if (mapped1) (void)unmap_memory(&g_kernel_space, (uintptr_t)v1);
    else if (phys) free_page(phys);
    return ok;
}

bool vmem_ready(void) { return g_vmem_ready; }
bool vmem_paging_enabled(void) { return g_paging_on; }
vm_space_t *vmem_current_space(void)
{
    vm_space_t *space;

    if (!g_vmem_ready)
        return 0;
    /* Per-CPU: на AP и BSP одновременно могут исполняться задачи с разными
     * адресными пространствами; глобальный указатель здесь давал гонку. */
    space = (vm_space_t *)percpu_this()->switch_space;
    return space ? space : &g_kernel_space;
}
vm_space_t *vmem_kernel_space(void) { return g_vmem_ready ? &g_kernel_space : 0; }
uint64_t vmem_kernel_pd_phys(void) { return g_vmem_ready ? g_kernel_space.pd_phys : 0; }
void vmem_set_current_space(vm_space_t *space)
{
    vm_space_t *next = space ? space : (g_vmem_ready ? &g_kernel_space : 0);
    percpu_this()->switch_space = (void *)next;
    vmem_current_ptr = next;
}
void vmem_switch_space(vm_space_t *space)
{
    uint64_t cr3;

    if (!space || !space->ready || !g_paging_on) return;
    cr3 = vmem_cr3_for_space(space);
    __asm__ volatile("movq %0, %%cr3" : : "r"(cr3) : "memory");
    percpu_this()->switch_space = (void *)space;
    vmem_current_ptr = space;
}

bool vmem_init(void)
{
    vm_ops_t ops;
    boot_info_t *info;
    uint32_t total, ref_frames;
    uint64_t ref_phys = 0, ram_end;
    uint64_t cr0;
    uint64_t addr;

    if (g_vmem_ready) return g_paging_on;
    if (!physmem_ready()) return false;
    total = physmem_total_pages();
    if (total == 0) return false;

    ops.ud = 0;
    ops.frame_ptr = kernel_frame_ptr;
    ops.alloc_frame = kernel_alloc_frame;
    ops.free_frame = kernel_free_frame;
    ops.refcounts = 0;
    ops.refcount_base = PHYS_BASE_ADDR;
    ops.refcount_frames = total;
    ref_frames = (uint32_t)(((uint64_t)total * 2u + VM_PAGE_SIZE - 1) / VM_PAGE_SIZE);
    ref_phys = alloc_pages(ref_frames);
    if (ref_phys != 0) {
        uint8_t *p = (uint8_t *)(uintptr_t)ref_phys;
        vm_zero_bytes(p, (uint64_t)ref_frames * VM_PAGE_SIZE);
        ops.refcounts = (uint16_t *)(uintptr_t)ref_phys;
    }

    if (vm_space_create(&g_kernel_space, &ops) != VM_OK)
        return false;
    g_kernel_space.is_kernel = true;
    g_vmem_ready = true;
    vmem_current_ptr = &g_kernel_space;
    vmem_nx_enable();

    /* Low 2 MiB: 4-KiB identity map (guard page can be unmapped). */
    if (!kernel_map_4k_identity(&g_kernel_space, 0, 0x200000ULL,
                                VM_PAGE_WRITABLE | VM_PAGE_NO_REF)) {
        klog_print(KLOG_ERR, "[vmem] low identity map failed\n");
        return false;
    }

    ram_end = PHYS_BASE_ADDR + (uint64_t)total * PHYS_PAGE_SIZE;
    /* 2 MiB pages for [2 MiB, 4 GiB), excluding the user VA window
     * (USER_VA_PROG_BASE..USER_VA_END). */
    for (addr = 0x200000ULL; addr < 0x100000000ULL; addr += 0x200000ULL) {
        uint64_t flags = VM_PAGE_WRITABLE | VM_PAGE_NO_REF;
        if (user_va_in_full_window(addr))
            continue;
        if (addr >= ram_end)
            flags |= VM_PAGE_PCD;
        if (!kernel_map_2m(&g_kernel_space, addr, addr, flags)) {
            klog_print(KLOG_ERR, "[vmem] 2M map failed at 0x%llx\n", (unsigned long long)addr);
            return false;
        }
    }
    /* ELF loader scratch buffer sits inside the user window; map it with
     * 4 KiB supervisor identity pages so the kernel can always reach it. */
    if (!kernel_map_4k_identity(&g_kernel_space,
                                (uint64_t)USER_VA_SCRATCH_BASE,
                                (uint64_t)USER_VA_SCRATCH_BASE +
                                (uint64_t)USER_VA_SCRATCH_SIZE,
                                VM_PAGE_WRITABLE | VM_PAGE_NO_REF)) {
        klog_print(KLOG_ERR, "[vmem] ELF scratch map failed\n");
        return false;
    }
    /* Physical RAM above 4 GiB identity-mapped with 2 MiB pages. */
    for (addr = 0x100000000ULL; addr < ram_end; addr += 0x200000ULL) {
        if (!kernel_map_2m(&g_kernel_space, addr, addr,
                           VM_PAGE_WRITABLE | VM_PAGE_NO_REF)) {
            klog_print(KLOG_ERR, "[vmem] high RAM map failed at 0x%llx\n", (unsigned long long)addr);
            return false;
        }
    }

    info = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
    if (info->magic == BOOTINFO_MAGIC &&
        (info->fb.addr != 0 || info->fb_addr_hi != 0)) {
        uint64_t fb_base = (uint64_t)info->fb.addr |
                           ((uint64_t)info->fb_addr_hi << 32);
        uint64_t fb_end = fb_base +
                          (uint64_t)info->fb.pitch * info->fb.height;
        for (addr = (fb_base & ~0x1FFFFFULL);
             addr < fb_end; addr += 0x200000ULL) {
            /* VRAM/scanout: PAT index 4 = WC (та же политика, что у
             * пользовательского маппинга), без WB-алиаса. */
            (void)kernel_map_2m(&g_kernel_space, addr, addr,
                                VM_PAGE_WRITABLE | VM_PAGE_NO_REF |
                                VM_PAGE_PAT_LARGE);
        }
    }

    vmem_pcid_enable();
    g_kernel_space.pcid = 0u;
    g_kernel_space.pcid_flush_needed = true;
    {
        uint64_t cr3 = vmem_cr3_for_space(&g_kernel_space);
        __asm__ volatile("movq %0, %%cr3" : : "r"(cr3) : "memory");
    }
    __asm__ volatile("movq %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x00010000ULL; /* WP */
    __asm__ volatile("movq %0, %%cr0" : : "r"(cr0) : "memory");
    g_paging_on = true;
    if (g_pcid_enabled)
        klog_print(KLOG_INFO, "[vmem] PCID enabled (no-flush CR3)\n");

    if (!vmem_kernel_probe(ops.refcounts != 0)) {
        klog_print(KLOG_ERR, "[vmem] probe failed\n");
        g_paging_on = false;
        return false;
    }
    return true;
}

#endif
