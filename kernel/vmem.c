/* kernel/vmem.c — виртуальная память и CoW (TODO 1.2.2).
 *
 * Слой без железа: двухуровневые таблицы страниц поверх callback'ов
 * аллокации кадров (см. vmem.h). Файл собирается на хосте в
 * tests/test_vmem.c как есть, поэтому здесь нет asm, нет physmem и нет
 * libc: обнуление/копирование кадров делаются вручную. Единственное
 * исключение — invlpg под __i386__ и вся секция включения paging в
 * конце файла (тоже только __i386__: ядро собирается с -m32, хост-тест —
 * нативным 64-битным gcc, где этой секции просто нет). */

#include "vmem.h"

/* --- Мелочи ------------------------------------------------------------ */

static void vm_zero_bytes(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    uint32_t i;
    for (i = 0; i < n; i++)
        p[i] = 0;
}

static void vm_copy_bytes(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;
    for (i = 0; i < n; i++)
        d[i] = s[i];
}

/* Сброс кэша TLB одной страницы. На хосте TLB нет — пустая операция;
 * строки кода вне текущего пространства сброса не требуют, но лишний
 * invlpg безвреден, поэтому зовём его при каждой смене PTE. */
static void vm_tlb_flush_page(uint32_t virt)
{
#if defined(__i386__) && !defined(VM_HOST_TEST)
    __asm__ volatile("invlpg %0" : : "m"(*(volatile char *)(uintptr_t)virt)
                     : "memory");
#else
    (void)virt;
#endif
}

static uint32_t pd_index(uint32_t virt)
{
    return virt >> 22;
}

static uint32_t pt_index(uint32_t virt)
{
    return (virt >> 12) & (VM_PT_ENTRIES - 1u);
}

static bool ops_valid(const vm_ops_t *ops)
{
    return ops && ops->frame_ptr && ops->alloc_frame;
}

static vm_page_directory_t *pd_of(const vm_space_t *space)
{
    if (!space || !space->ready || !space->ops.frame_ptr)
        return 0;
    return (vm_page_directory_t *)space->ops.frame_ptr(space->ops.ud,
                                                       space->pd_phys);
}

static vm_page_table_t *pt_of(const vm_space_t *space, uint32_t pde)
{
    return (vm_page_table_t *)space->ops.frame_ptr(space->ops.ud,
                                                   pde & VM_PAGE_MASK);
}

static uint16_t *ref_ptr(const vm_space_t *space, uint32_t phys)
{
    uint64_t end;

    if (!space->ops.refcounts || space->ops.refcount_frames == 0)
        return 0;
    if (phys < space->ops.refcount_base)
        return 0;
    end = (uint64_t)space->ops.refcount_base +
          (uint64_t)space->ops.refcount_frames * VM_PAGE_SIZE;
    if ((uint64_t)phys >= end)
        return 0;
    return &space->ops.refcounts[(phys - space->ops.refcount_base) /
                                  VM_PAGE_SIZE];
}

/* Отпустить одну ссылку на кадр из PTE (см. владение в vmem.h). */
static void release_entry(const vm_space_t *space, uint32_t entry)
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

/* Выделить кадр через ops, обнулить его и его refcount. */
static uint32_t alloc_frame_zeroed(vm_space_t *space)
{
    uint32_t phys = space->ops.alloc_frame(space->ops.ud);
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

/* Найти PTE без создания таблицы; NULL, если цепочки нет или страница
 * не замаплена. pd/pt при желании возвращаются через out-параметры. */
static uint32_t *find_pte(const vm_space_t *space, uint32_t virt,
                          vm_page_directory_t **pd_out,
                          vm_page_table_t **pt_out, uint32_t *pde_out)
{
    vm_page_directory_t *pd = pd_of(space);
    vm_page_table_t *pt;
    uint32_t pde;

    if (!pd)
        return 0;
    pde = pd->entries[pd_index(virt)];
    if (!(pde & VM_PAGE_PRESENT))
        return 0;
    pt = pt_of(space, pde);
    if (!pt)
        return 0;
    if (pd_out)
        *pd_out = pd;
    if (pde_out)
        *pde_out = pde;
    if (pt_out)
        *pt_out = pt;
    return &pt->entries[pt_index(virt)];
}

static bool pt_is_empty(const vm_page_table_t *pt)
{
    uint32_t i;
    for (i = 0; i < VM_PT_ENTRIES; i++)
        if (pt->entries[i] & VM_PAGE_PRESENT)
            return false;
    return true;
}

/* --- Создание/уничтожение пространств ---------------------------------- */

int vm_space_create(vm_space_t *space, const vm_ops_t *ops)
{
    uint32_t phys;

    if (!space || !ops_valid(ops))
        return VM_ERR_INVAL;
    space->pd_phys = 0;
    space->ops = *ops;
    space->ready = false;
    for (uint32_t i = 0; i < VM_PD_ENTRIES; i++)
        space->owned_pd[i] = 0;

    phys = alloc_frame_zeroed(space);
    if (phys == 0)
        return VM_ERR_NOMEM;
    space->pd_phys = phys;
    space->ready = true;
    return VM_OK;
}

int vm_space_init(vm_space_t *space, uint32_t pd_phys, const vm_ops_t *ops)
{
    if (!space || !ops_valid(ops) || pd_phys == 0 ||
        (pd_phys & (VM_PAGE_SIZE - 1u)) != 0)
        return VM_ERR_INVAL;
    space->pd_phys = pd_phys;
    space->ops = *ops;
    space->ready = true;
    for (uint32_t i = 0; i < VM_PD_ENTRIES; i++)
        space->owned_pd[i] = 1;
    return VM_OK;
}

void vm_space_destroy(vm_space_t *space)
{
    vm_page_directory_t *pd;
    uint32_t pd_phys, i, j;

    if (!space || !space->ready)
        return;
    pd = pd_of(space);
    pd_phys = space->pd_phys;
    if (pd) {
        for (i = 0; i < VM_PD_ENTRIES; i++) {
            uint32_t pde = pd->entries[i];
            vm_page_table_t *pt;
            if (!(pde & VM_PAGE_PRESENT) || !space->owned_pd[i])
                continue;
            pt = pt_of(space, pde);
            if (pt) {
                for (j = 0; j < VM_PT_ENTRIES; j++)
                    release_entry(space, pt->entries[j]);
            }
            if (space->ops.free_frame)
                space->ops.free_frame(space->ops.ud, pde & VM_PAGE_MASK);
        }
    }
    if (space->ops.free_frame)
        space->ops.free_frame(space->ops.ud, pd_phys);
    space->pd_phys = 0;
    space->ops.ud = 0;
    space->ops.frame_ptr = 0;
    space->ops.alloc_frame = 0;
    space->ops.free_frame = 0;
    space->ops.refcounts = 0;
    space->ops.refcount_base = 0;
    space->ops.refcount_frames = 0;
    space->ready = false;
}

/* --- Map / unmap --------------------------------------------------------- */

int map_memory(vm_space_t *space, uint32_t virt, uint32_t phys, uint32_t flags)
{
    vm_page_directory_t *pd;
    vm_page_table_t *pt;
    uint32_t pde, idx, *pte;
    uint16_t *ref;

    if (!space || !space->ready || !ops_valid(&space->ops))
        return VM_ERR_INVAL;
    if ((virt & (VM_PAGE_SIZE - 1u)) != 0 ||
        (phys & (VM_PAGE_SIZE - 1u)) != 0)
        return VM_ERR_INVAL;

    flags = (flags & VM_PAGE_ALLOWED_INPUT) | VM_PAGE_PRESENT;
    flags &= ~VM_PAGE_COW;
    pd = pd_of(space);
    if (!pd)
        return VM_ERR_INVAL;
    idx = pd_index(virt);
    pde = pd->entries[idx];

    if (!(pde & VM_PAGE_PRESENT)) {
        uint32_t pt_phys = alloc_frame_zeroed(space);
        if (pt_phys == 0)
            return VM_ERR_NOMEM;
        pd->entries[idx] = pt_phys | VM_PAGE_PRESENT | VM_PAGE_WRITABLE |
                           (flags & VM_PAGE_USER);
        space->owned_pd[idx] = 1;
        pt = pt_of(space, pd->entries[idx]);
    } else {
        pt = pt_of(space, pde);
        if (!pt)
            return VM_ERR_INVAL;
        pte = &pt->entries[pt_index(virt)];
        if (*pte & VM_PAGE_PRESENT)
            return VM_ERR_EXIST;
        /* PDE обязан разрешать user, если страница пользовательская. */
        if ((flags & VM_PAGE_USER) && !(pde & VM_PAGE_USER))
            pd->entries[idx] = pde | VM_PAGE_USER;
    }
    if (!pt)
        return VM_ERR_INVAL;
    pte = &pt->entries[pt_index(virt)];

    ref = (flags & VM_PAGE_NO_REF) ? 0 : ref_ptr(space, phys);
    if (ref && *ref == 0xFFFFu)
        return VM_ERR_REFCOUNT;
    *pte = phys | flags;
    if (ref)
        (*ref)++;
    vm_tlb_flush_page(virt);
    return VM_OK;
}

int unmap_memory(vm_space_t *space, uint32_t virt)
{
    vm_page_directory_t *pd = 0;
    vm_page_table_t *pt = 0;
    uint32_t pde = 0, *pte, entry, pt_phys;

    if (!space || !space->ready)
        return VM_ERR_INVAL;
    if ((virt & (VM_PAGE_SIZE - 1u)) != 0)
        return VM_ERR_INVAL;
    pte = find_pte(space, virt, &pd, &pt, &pde);
    if (!pte || !pt || (*pte & VM_PAGE_PRESENT) == 0)
        return VM_ERR_NOTFOUND;

    entry = *pte;
    pt_phys = pde & VM_PAGE_MASK;
    *pte = 0;
    release_entry(space, entry);
    if (pt_is_empty(pt)) {
        uint32_t idx = pd_index(virt);
        if (space->owned_pd[idx]) {
            pd->entries[idx] = 0;
            if (space->ops.free_frame)
                space->ops.free_frame(space->ops.ud, pt_phys);
        }
    }
    vm_tlb_flush_page(virt);
    return VM_OK;
}

int vm_map_range(vm_space_t *space, uint32_t virt, uint32_t phys,
                 uint32_t pages, uint32_t flags)
{
    uint32_t i;
    int rc = VM_OK;

    if (pages == 0)
        return VM_ERR_INVAL;
    if ((uint64_t)virt + (uint64_t)pages * VM_PAGE_SIZE > 0x100000000ULL ||
        (uint64_t)phys + (uint64_t)pages * VM_PAGE_SIZE > 0x100000000ULL)
        return VM_ERR_INVAL;
    for (i = 0; i < pages; i++) {
        rc = map_memory(space, virt + i * VM_PAGE_SIZE,
                        phys + i * VM_PAGE_SIZE, flags);
        if (rc != VM_OK)
            break;
    }
    if (rc != VM_OK) {
        uint32_t j;
        for (j = 0; j < i; j++)
            (void)unmap_memory(space, virt + j * VM_PAGE_SIZE);
    }
    return rc;
}

int vm_unmap_range(vm_space_t *space, uint32_t virt, uint32_t pages)
{
    uint32_t i;
    int first = VM_OK;

    if (pages == 0)
        return VM_ERR_INVAL;
    if ((uint64_t)virt + (uint64_t)pages * VM_PAGE_SIZE > 0x100000000ULL)
        return VM_ERR_INVAL;
    for (i = 0; i < pages; i++) {
        int rc = unmap_memory(space, virt + i * VM_PAGE_SIZE);
        if (rc != VM_OK && first == VM_OK)
            first = rc;
    }
    return first;
}

bool vm_translate(const vm_space_t *space, uint32_t virt,
                  uint32_t *phys_out, uint32_t *flags_out)
{
    uint32_t *pte;

    if (!space || !space->ready)
        return false;
    pte = find_pte(space, virt, 0, 0, 0);
    if (!pte || (*pte & VM_PAGE_PRESENT) == 0)
        return false;
    if (phys_out)
        *phys_out = (*pte & VM_PAGE_MASK) | (virt & (VM_PAGE_SIZE - 1u));
    if (flags_out)
        *flags_out = *pte & ~VM_PAGE_NO_REF;
    return true;
}

uint32_t vm_mapped_pages(const vm_space_t *space)
{
    vm_page_directory_t *pd;
    uint32_t i, j, n = 0;

    if (!space || !space->ready)
        return 0;
    pd = pd_of(space);
    if (!pd)
        return 0;
    for (i = 0; i < VM_PD_ENTRIES; i++) {
        vm_page_table_t *pt;
        if (!(pd->entries[i] & VM_PAGE_PRESENT))
            continue;
        pt = pt_of(space, pd->entries[i]);
        if (!pt)
            continue;
        for (j = 0; j < VM_PT_ENTRIES; j++)
            if (pt->entries[j] & VM_PAGE_PRESENT)
                n++;
    }
    return n;
}

uint16_t vm_frame_refcount(const vm_space_t *space, uint32_t phys)
{
    uint16_t *ref;

    if (!space || !space->ready)
        return 0;
    ref = ref_ptr(space, phys & VM_PAGE_MASK);
    return ref ? *ref : 0;
}

/* --- Copy-on-write ------------------------------------------------------- */

static void fork_rollback(vm_space_t *parent, vm_space_t *child)
{
    vm_page_directory_t *cpd = pd_of(child);
    vm_page_directory_t *ppd = pd_of(parent);
    uint32_t i, j;

    /* Восстановить writable в родителе для уже установленных PT ребёнка
     * (CoW в ребёнке означает: родительская запись понижалась именно
     * здесь), затем destroy отпустит взятые при fork ссылки. */
    if (cpd && ppd) {
        for (i = 0; i < VM_PD_ENTRIES; i++) {
            vm_page_table_t *cpt, *ppt;
            if (!child->owned_pd[i] || !parent->owned_pd[i])
                continue;
            if (!(cpd->entries[i] & VM_PAGE_PRESENT) ||
                !(ppd->entries[i] & VM_PAGE_PRESENT))
                continue;
            cpt = pt_of(child, cpd->entries[i]);
            ppt = pt_of(parent, ppd->entries[i]);
            if (!cpt || !ppt)
                continue;
            for (j = 0; j < VM_PT_ENTRIES; j++) {
                if ((cpt->entries[j] & VM_PAGE_COW) &&
                    (ppt->entries[j] & VM_PAGE_PRESENT)) {
                    ppt->entries[j] |= VM_PAGE_WRITABLE;
                    ppt->entries[j] &= ~VM_PAGE_COW;
                    vm_tlb_flush_page((i << 22) | (j << 12));
                }
            }
        }
    }
    vm_space_destroy(child);
}

int vm_space_fork(const vm_space_t *parent_in, vm_space_t *child)
{
    vm_space_t *parent = (vm_space_t *)parent_in; /* записи родителя правим */
    vm_page_directory_t *ppd, *cpd;
    uint32_t i, j, child_pt_phys;
    int rc;

    if (!parent || !parent->ready || !child || child == parent)
        return VM_ERR_INVAL;
    if (!parent->ops.refcounts)
        return VM_ERR_REFCOUNT;

    child->pd_phys = 0;
    child->ops = parent->ops;
    child->ready = false;
    for (i = 0; i < VM_PD_ENTRIES; i++)
        child->owned_pd[i] = 0;
    child->pd_phys = alloc_frame_zeroed(child);
    if (child->pd_phys == 0)
        return VM_ERR_NOMEM;
    child->ready = true; /* pd_of(child) нужен уже сейчас */

    ppd = pd_of(parent);
    cpd = pd_of(child);
    if (!ppd || !cpd) {
        fork_rollback(parent, child);
        return VM_ERR_INVAL;
    }

    for (i = 0; i < VM_PD_ENTRIES; i++) {
        uint32_t ppde = ppd->entries[i];
        vm_page_table_t *ppt, *cpt;
        uint32_t processed = 0;

        if (!(ppde & VM_PAGE_PRESENT))
            continue;
        if (!parent->owned_pd[i]) {
            cpd->entries[i] = ppde;
            child->owned_pd[i] = 0;
            continue;
        }
        ppt = pt_of(parent, ppde);
        if (!ppt) {
            fork_rollback(parent, child);
            return VM_ERR_INVAL;
        }
        /* Переполнение refcount проверяем до касания этой таблицы:
         * дубликаты одного кадра здесь не возникают в одиночку, а
         * повторная проверка в цикле ниже страхует этот случай. */
        for (j = 0; j < VM_PT_ENTRIES; j++) {
            uint16_t *ref;
            if (!(ppt->entries[j] & VM_PAGE_PRESENT) ||
                (ppt->entries[j] & VM_PAGE_NO_REF))
                continue;
            ref = ref_ptr(parent, ppt->entries[j] & VM_PAGE_MASK);
            if (ref && *ref == 0xFFFFu) {
                fork_rollback(parent, child);
                return VM_ERR_REFCOUNT;
            }
        }
        child_pt_phys = alloc_frame_zeroed(child);
        if (child_pt_phys == 0) {
            fork_rollback(parent, child);
            return VM_ERR_NOMEM;
        }
        cpt = (vm_page_table_t *)child->ops.frame_ptr(child->ops.ud,
                                                      child_pt_phys);
        if (!cpt) {
            if (child->ops.free_frame)
                child->ops.free_frame(child->ops.ud, child_pt_phys);
            fork_rollback(parent, child);
            return VM_ERR_INVAL;
        }
        for (j = 0; j < VM_PT_ENTRIES; j++)
            cpt->entries[j] = ppt->entries[j];

        for (j = 0; j < VM_PT_ENTRIES; j++) {
            uint32_t entry = cpt->entries[j];
            uint16_t *ref;
            if (!(entry & VM_PAGE_PRESENT))
                continue;
            /* Shared IPC pages are not CoW-копируемы: ребёнок получает
             * ту же физическую страницу (NO_REF), не меняя её права. */
            if (entry & VM_PAGE_NO_REF) {
                processed = j + 1;
                continue;
            }
            ref = ref_ptr(parent, entry & VM_PAGE_MASK);
            if (ref) {
                if (*ref == 0xFFFFu) {
                    uint32_t k;
                    /* Откатить только уже обработанные записи этой PT
                     * (предыдущие таблицы откатит fork_rollback). */
                    for (k = 0; k < processed; k++) {
                        if (cpt->entries[k] & VM_PAGE_COW) {
                            ppt->entries[k] |= VM_PAGE_WRITABLE;
                            ppt->entries[k] &= ~VM_PAGE_COW;
                        }
                        release_entry(parent, cpt->entries[k]);
                    }
                    if (child->ops.free_frame)
                        child->ops.free_frame(child->ops.ud, child_pt_phys);
                    fork_rollback(parent, child);
                    return VM_ERR_REFCOUNT;
                }
                (*ref)++;
                ppt->entries[j] &= ~VM_PAGE_NO_REF;
                cpt->entries[j] &= ~VM_PAGE_NO_REF;
            }
            if (cpt->entries[j] & VM_PAGE_WRITABLE) {
                cpt->entries[j] &= ~VM_PAGE_WRITABLE;
                cpt->entries[j] |= VM_PAGE_COW;
                ppt->entries[j] &= ~VM_PAGE_WRITABLE;
                ppt->entries[j] |= VM_PAGE_COW;
                vm_tlb_flush_page((i << 22) | (j << 12));
            }
            processed = j + 1;
        }
        cpd->entries[i] = child_pt_phys |
            (ppde & (VM_PAGE_PRESENT | VM_PAGE_WRITABLE | VM_PAGE_USER |
                     VM_PAGE_PWT | VM_PAGE_PCD | VM_PAGE_ACCESSED));
        child->owned_pd[i] = 1;
    }
    rc = VM_OK;
    return rc;
}

int vm_cow_mark_shared(vm_space_t *space, uint32_t virt)
{
    uint32_t *pte;

    if (!space || !space->ready)
        return VM_ERR_INVAL;
    pte = find_pte(space, virt, 0, 0, 0);
    if (!pte || (*pte & VM_PAGE_PRESENT) == 0)
        return VM_ERR_NOTFOUND;
    if (*pte & VM_PAGE_COW)
        return VM_OK; /* уже общая */
    if (!(*pte & VM_PAGE_WRITABLE))
        return VM_ERR_INVAL;
    *pte &= ~VM_PAGE_WRITABLE;
    *pte |= VM_PAGE_COW;
    vm_tlb_flush_page(virt & VM_PAGE_MASK);
    return VM_OK;
}

int vm_cow_resolve(vm_space_t *space, uint32_t virt)
{
    uint32_t *pte, entry, phys, new_phys;
    uint16_t *ref, *new_ref;
    void *src, *dst;

    if (!space || !space->ready)
        return VM_ERR_INVAL;
    pte = find_pte(space, virt, 0, 0, 0);
    if (!pte || (*pte & VM_PAGE_PRESENT) == 0)
        return VM_ERR_NOTFOUND;
    entry = *pte;
    if (!(entry & VM_PAGE_COW))
        return VM_ERR_INVAL;
    if (entry & VM_PAGE_WRITABLE) { /* инвариант уже выполнен */
        *pte = entry & ~VM_PAGE_COW;
        return VM_OK;
    }
    phys = entry & VM_PAGE_MASK;
    ref = ref_ptr(space, phys);
    if (!ref || *ref == 0)
        return VM_ERR_REFCOUNT;
    if (*ref == 1) {
        *pte = (entry | VM_PAGE_WRITABLE) & ~VM_PAGE_COW;
        vm_tlb_flush_page(virt & VM_PAGE_MASK);
        return VM_OK;
    }

    new_phys = alloc_frame_zeroed(space);
    if (new_phys == 0)
        return VM_ERR_NOMEM;
    src = space->ops.frame_ptr(space->ops.ud, phys);
    dst = space->ops.frame_ptr(space->ops.ud, new_phys);
    if (!src || !dst) {
        if (space->ops.free_frame)
            space->ops.free_frame(space->ops.ud, new_phys);
        return VM_ERR_INVAL;
    }
    vm_copy_bytes(dst, src, VM_PAGE_SIZE);
    (*ref)--;
    new_ref = ref_ptr(space, new_phys);
    if (new_ref)
        *new_ref = 1;
    *pte = (new_phys | (entry & VM_PAGE_ALLOWED_INPUT) |
            VM_PAGE_PRESENT | VM_PAGE_WRITABLE) &
           ~VM_PAGE_COW & ~VM_PAGE_NO_REF;
    vm_tlb_flush_page(virt & VM_PAGE_MASK);
    return VM_OK;
}

bool vm_handle_page_fault(vm_space_t *space, uint32_t addr, uint32_t err_code)
{
    uint32_t *pte;

    if (!space || !space->ready)
        return false;
    if (!(err_code & VM_PF_WRITE))
        return false; /* CoW разрешается только для записи */
    pte = find_pte(space, addr, 0, 0, 0);
    if (!pte || (*pte & VM_PAGE_PRESENT) == 0 || !(*pte & VM_PAGE_COW))
        return false;
    if ((err_code & VM_PF_USER) && !(*pte & VM_PAGE_USER))
        return false;
    return vm_cow_resolve(space, addr) == VM_OK;
}

/* --- Включение paging (только ядро __i386__) ----------------------------- */

#if defined(__i386__) && !defined(VM_HOST_TEST)

#include "physmem.h"
#include "printk.h"

static vm_space_t g_kernel_space;
vm_space_t *volatile vmem_current_ptr;
static bool g_vmem_ready;
static bool g_paging_on;

static void *kernel_frame_ptr(void *ud, uint32_t phys)
{
    (void)ud;
    return (void *)(uintptr_t)phys; /* identity: phys == virt в ядре */
}

static uint32_t kernel_alloc_frame(void *ud)
{
    (void)ud;
    return alloc_page();
}

static void kernel_free_frame(void *ud, uint32_t phys)
{
    (void)ud;
    free_page(phys);
}

int vm_user_space_create(vm_space_t *space)
{
    vm_page_directory_t *ppd, *cpd;
    uint32_t phys, i;

    if (!space || !g_vmem_ready || !g_paging_on)
        return VM_ERR_INVAL;
    if (!g_kernel_space.ready)
        return VM_ERR_INVAL;
    space->pd_phys = 0;
    space->ops = g_kernel_space.ops;
    space->ready = false;
    for (i = 0; i < VM_PD_ENTRIES; i++)
        space->owned_pd[i] = 0;
    phys = alloc_frame_zeroed(space);
    if (phys == 0)
        return VM_ERR_NOMEM;
    space->pd_phys = phys;
    space->ready = true;
    ppd = pd_of(&g_kernel_space);
    cpd = pd_of(space);
    if (!ppd || !cpd) {
        vm_space_destroy(space);
        return VM_ERR_INVAL;
    }
    for (i = 0; i < VM_PD_ENTRIES; i++) {
        if (i == VM_USER_PD_INDEX) {
            cpd->entries[i] = 0;
            space->owned_pd[i] = 0;
        } else if (ppd->entries[i] & VM_PAGE_PRESENT) {
            cpd->entries[i] = ppd->entries[i];
            space->owned_pd[i] = 0;
        } else {
            cpd->entries[i] = 0;
            space->owned_pd[i] = 0;
        }
    }
    return VM_OK;
}

int vm_user_ensure_page(vm_space_t *space, uint32_t virt, uint32_t flags,
                        uint32_t *phys_out)
{
    uint32_t phys, existing, fl;
    int rc;

    if (!space || !space->ready)
        return VM_ERR_INVAL;
    virt &= VM_PAGE_MASK;
    if (vm_translate(space, virt, &existing, &fl)) {
        if (phys_out)
            *phys_out = existing & VM_PAGE_MASK;
        return VM_OK;
    }
    phys = alloc_frame_zeroed(space);
    if (phys == 0)
        return VM_ERR_NOMEM;
    rc = map_memory(space, virt, phys,
                    flags | VM_PAGE_WRITABLE | VM_PAGE_USER);
    if (rc != VM_OK) {
        if (space->ops.free_frame)
            space->ops.free_frame(space->ops.ud, phys);
        return rc;
    }
    if (phys_out)
        *phys_out = phys;
    return VM_OK;
}

int vm_user_alloc_page(vm_space_t *space, uint32_t virt, uint32_t flags,
                       uint32_t *phys_out)
{
    uint32_t phys, existing, fl;
    int rc;

    if (!space || !space->ready)
        return VM_ERR_INVAL;
    virt &= VM_PAGE_MASK;
    if (vm_translate(space, virt, &existing, &fl)) {
        if (phys_out)
            *phys_out = existing & VM_PAGE_MASK;
        return VM_OK;
    }
    phys = alloc_frame_zeroed(space);
    if (phys == 0)
        return VM_ERR_NOMEM;
    rc = map_memory(space, virt, phys, (flags & ~VM_PAGE_WRITABLE) |
                    (flags & VM_PAGE_WRITABLE) | VM_PAGE_USER);
    if (rc != VM_OK) {
        if (space->ops.free_frame)
            space->ops.free_frame(space->ops.ud, phys);
        return rc;
    }
    if (phys_out)
        *phys_out = phys;
    return VM_OK;
}

/* Замапить identity-диапазон [start, end) целиком, по одной таблице
 * страниц за раз (диапазон может быть на всё 4 GiB — по-страничный
 * map_memory() тут слишком медленный для TCG). Уже существующие записи
 * пропускаются: вызывающие диапазоны могут перекрываться (framebuffer
 * внутри обычной identity-карты). */
static bool map_identity_range(uint32_t start, uint64_t end, uint32_t flags)
{
    vm_page_directory_t *pd;
    uint32_t entry_flags;
    uint64_t addr;

    if (end > 0x100000000ULL)
        end = 0x100000000ULL;
    entry_flags = (flags & VM_PAGE_ALLOWED_INPUT) | VM_PAGE_PRESENT;
    pd = pd_of(&g_kernel_space);
    if (!pd)
        return false;
    addr = start & VM_PAGE_MASK;
    while (addr < end) {
        uint32_t pd_idx = (uint32_t)(addr >> 22);
        uint64_t chunk_end = (addr & ~0x3FFFFFULL) + 0x400000ULL;
        uint32_t pde, pt_phys;
        vm_page_table_t *pt;

        if (chunk_end > end)
            chunk_end = end;
        pde = pd->entries[pd_idx];
        if (!(pde & VM_PAGE_PRESENT)) {
            pt_phys = alloc_frame_zeroed(&g_kernel_space);
            if (pt_phys == 0)
                return false;
            pde = pt_phys | VM_PAGE_PRESENT | VM_PAGE_WRITABLE |
                  (entry_flags & VM_PAGE_USER);
            pd->entries[pd_idx] = pde;
        }
        pt = pt_of(&g_kernel_space, pde);
        if (!pt)
            return false;
        while (addr < chunk_end) {
            uint32_t *pte = &pt->entries[(addr >> 12) & (VM_PT_ENTRIES - 1u)];

            if (!(*pte & VM_PAGE_PRESENT))
                *pte = (uint32_t)addr | entry_flags;
            addr += VM_PAGE_SIZE;
        }
    }
    return true;
}

/* Проба после включения CR3: обычная страница map/write/unmap и, если
 * есть refcount'ы, настоящий CoW page fault (запись в алиас после
 * vm_cow_mark_shared). Identity-карта покрывает всё адресное
 * пространство, поэтому обе пробные страницы сначала сохраняются и
 * снимаются, а в конце (и при ошибках) восстанавливаются как identity. */
static bool vmem_kernel_probe(bool with_cow)
{
    vm_space_t *space = &g_kernel_space;
    const uint32_t v1 = 0x70000000u;
    const uint32_t v2 = v1 + VM_PAGE_SIZE;
    uint32_t save_phys1 = 0, save_phys2 = 0, save_flags1 = 0, save_flags2 = 0;
    uint32_t phys = 0, ph1 = 0, ph2 = 0;
    bool cleared1 = false, cleared2 = false;
    bool mapped1 = false, mapped2 = false, ok = false;
    volatile uint32_t *p1, *p2;

    if (!vm_translate(space, v1, &save_phys1, &save_flags1) ||
        !vm_translate(space, v2, &save_phys2, &save_flags2))
        return false; /* полной identity-карты нет — пробу делать негде */
    phys = alloc_page();
    if (phys == 0)
        return false;
    if (unmap_memory(space, v1) != VM_OK)
        goto out;
    cleared1 = true;
    if (unmap_memory(space, v2) != VM_OK)
        goto out;
    cleared2 = true;
    if (map_memory(space, v1, phys, VM_PAGE_WRITABLE) != VM_OK)
        goto out;
    mapped1 = true;
    p1 = (volatile uint32_t *)(uintptr_t)v1;
    *p1 = 0x11223344u;
    if (*p1 != 0x11223344u)
        goto out;
    if (!vm_translate(space, v1, &ph1, 0) || ph1 != phys)
        goto out;

    if (with_cow) {
        if (map_memory(space, v2, phys, VM_PAGE_WRITABLE) != VM_OK)
            goto out;
        mapped2 = true;
        if (vm_cow_mark_shared(space, v1) != VM_OK ||
            vm_cow_mark_shared(space, v2) != VM_OK)
            goto out;
        if (*p1 != 0x11223344u)
            goto out;
        p2 = (volatile uint32_t *)(uintptr_t)v2;
        *p2 = 0x55667788u; /* здесь настоящий #PF: обработчик в idt.c */
        if (*p2 != 0x55667788u || *p1 != 0x11223344u)
            goto out;
        if (!vm_translate(space, v1, &ph1, 0) ||
            !vm_translate(space, v2, &ph2, 0) ||
            ph1 != phys || ph2 == phys)
            goto out;
    }
    ok = true;
out:
    if (mapped2)
        (void)unmap_memory(space, v2);
    if (mapped1)
        (void)unmap_memory(space, v1); /* отпускает кадр по refcount */
    else if (phys != 0 && cleared1)
        free_page(phys); /* кадр ещё не замаплен, но identity уже снята */
    /* Восстановить снятые identity-страницы с сохранёнными phys/flags
     * (vm_translate прячет NO_REF — вернуть его обратно). */
    if (cleared2)
        (void)map_memory(space, v2, save_phys2,
                         (save_flags2 & VM_PAGE_ALLOWED_INPUT) |
                         VM_PAGE_NO_REF);
    if (cleared1)
        (void)map_memory(space, v1, save_phys1,
                         (save_flags1 & VM_PAGE_ALLOWED_INPUT) |
                         VM_PAGE_NO_REF);
    return ok;
}

bool vmem_ready(void)
{
    return g_vmem_ready;
}

bool vmem_paging_enabled(void)
{
    return g_paging_on;
}

vm_space_t *vmem_current_space(void)
{
    if (!g_vmem_ready)
        return 0;
    return vmem_current_ptr ? vmem_current_ptr : &g_kernel_space;
}

vm_space_t *vmem_kernel_space(void)
{
    return g_vmem_ready ? &g_kernel_space : 0;
}

uint32_t vmem_kernel_pd_phys(void)
{
    return g_vmem_ready ? g_kernel_space.pd_phys : 0;
}

void vmem_set_current_space(vm_space_t *space)
{
    vmem_current_ptr = space ? space : (g_vmem_ready ? &g_kernel_space : 0);
}

void vmem_switch_space(vm_space_t *space)
{
    if (!space || !space->ready || !g_paging_on)
        return;
    __asm__ volatile("mov %0, %%cr3" : : "r"(space->pd_phys) : "memory");
    vmem_current_ptr = space;
}

bool vmem_init(void)
{
    vm_ops_t ops;
    boot_info_t *info;
    uint32_t total, ref_frames, ref_phys = 0;
    uint64_t top, ident_end;
    uint32_t cr0;

    if (g_vmem_ready)
        return g_paging_on;
    if (!physmem_ready())
        return false;
    total = physmem_total_pages();
    if (total == 0)
        return false;

    ops.ud = 0;
    ops.frame_ptr = kernel_frame_ptr;
    ops.alloc_frame = kernel_alloc_frame;
    ops.free_frame = kernel_free_frame;
    ops.refcounts = 0;
    ops.refcount_base = PHYS_BASE_ADDR;
    ops.refcount_frames = total;

    /* Refcount'ы всех управляемых кадров одним непрерывным куском;
     * не хватило непрерывности — paging всё равно включаем, но CoW
     * будет недоступен (проба пойдёт без CoW-части). */
    ref_frames = (uint32_t)(((uint64_t)total * 2u + VM_PAGE_SIZE - 1u) /
                            VM_PAGE_SIZE);
    ref_phys = alloc_pages(ref_frames);
    if (ref_phys != 0) {
        uint32_t i;
        uint8_t *p = (uint8_t *)(uintptr_t)ref_phys;
        for (i = 0; i < ref_frames * VM_PAGE_SIZE; i++)
            p[i] = 0;
        ops.refcounts = (uint16_t *)(uintptr_t)ref_phys;
    }

    if (vm_space_create(&g_kernel_space, &ops) != VM_OK)
        return false;
    g_vmem_ready = true; /* обработчик #PF уже может спрашивать пространство */
    vmem_current_ptr = &g_kernel_space;

    /* Полная identity-карта [0, 4 GiB): все существующие драйверы
     * (ACPI с таблицами у верха RAM, AHCI/MMIO выше RAM, ELF-области,
     * framebuffer) писались в расчёте на phys == virt, и сужать карту
     * до управляемой RAM от physmem нельзя — такие обращения иначе
     * дают #PF уже при acpi_init() в shell_main(). RAM ниже ram_end
     * кэшируема; всё выше (MMIO, framebuffer, BIOS-область) — с PCD.
     * Минимум 32 MiB для кэшируемой части нужен областям ELF (0x400000)
     * и scratch-буфера (0x1000000), даже если карта отдала меньше.
     * Страницы с NO_REF: unmap identity-страниц кадры не освобождает. */
    top = (uint64_t)PHYS_BASE_ADDR + (uint64_t)total * VM_PAGE_SIZE;
    ident_end = top < 0x2000000ULL ? 0x2000000ULL : top;
    ident_end = (ident_end + VM_PAGE_SIZE - 1u) & ~(uint64_t)(VM_PAGE_SIZE - 1u);
    if (!map_identity_range(0, ident_end,
                            VM_PAGE_WRITABLE | VM_PAGE_NO_REF) ||
        !map_identity_range((uint32_t)ident_end, 0x100000000ULL,
                            VM_PAGE_WRITABLE | VM_PAGE_PCD |
                            VM_PAGE_NO_REF)) {
        klog_print(KLOG_ERR, "[vmem] identity map failed, paging stays off\n");
        vm_space_destroy(&g_kernel_space);
        g_vmem_ready = false;
        vmem_current_ptr = 0;
        return false;
    }

    /* Framebuffer загрузчика уже покрыт верхней (PCD) частью полной
     * identity-карты; вызов ниже — явная гарантия на будущее, если
     * карту когда-нибудь сузят. */
    info = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
    if (info->magic == BOOTINFO_MAGIC && info->fb.addr != 0 &&
        (info->fb.bpp == 8 || info->fb.bpp == 32) &&
        info->fb.width != 0 && info->fb.height != 0 && info->fb.pitch != 0) {
        uint64_t fb_end = (uint64_t)info->fb.addr +
                          (uint64_t)info->fb.pitch * info->fb.height;
        if (!map_identity_range(info->fb.addr, fb_end,
                                VM_PAGE_WRITABLE | VM_PAGE_PCD |
                                VM_PAGE_NO_REF)) {
            klog_print(KLOG_ERR, "[vmem] framebuffer map failed, paging stays off\n");
            vm_space_destroy(&g_kernel_space);
            g_vmem_ready = false;
            vmem_current_ptr = 0;
            return false;
        }
    }

    /* CR3 сбрасывает TLB сам; CR0: PG (0x80000000) + WP (0x00010000 —
     * запрет записи в read-only страницы и из кольца 0, нужен CoW). */
    __asm__ volatile("mov %0, %%cr3" : :
                     "r"(g_kernel_space.pd_phys) : "memory");
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x80010000u;
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
    g_paging_on = true;

    if (!vmem_kernel_probe(ops.refcounts != 0)) {
        klog_print(KLOG_ERR, "[vmem] probe failed, disabling paging\n");
        __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
        cr0 &= ~0x80000000u;
        __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
        g_paging_on = false;
        return false;
    }
    return true;
}

#endif /* __i386__ */
