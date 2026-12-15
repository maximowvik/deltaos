#ifndef KERNEL_VMEM_H
#define KERNEL_VMEM_H

/* kernel/vmem.h — виртуальная память, таблицы страниц и CoW (TODO 1.2.2).
 *
 * Двухуровневый x86 paging с 4 KiB страницами: каталог (PD) из 1024 PDE,
 * каждая present-запись указывает таблицу страниц (PT) из 1024 PTE.
 *
 * Файл разделён на два слоя:
 *
 *   1. Ядро без железа (vm_space_*, map_memory(), unmap_memory(), CoW):
 *      не содержит asm и не зависит от physmem, поэтому собирается и
 *      тестируется на хосте (tests/test_vmem.c) поверх фейковой RAM.
 *      Доступ к кадрам и их аллокация — через callback'и из vm_ops_t:
 *      frame_ptr() превращает физический адрес кадра в указатель,
 *      alloc_frame()/free_frame() выделяют/освобождают кадры.
 *   2. Обёртка над железом (vmem_init() и только она, секция `#if
 *      defined(__i386__)` в vmem.c): identity-карта, загрузка CR3,
 *      включение CR0.PG. На хосте её нет, ядро собирается с -m32.
 *
 * Владение кадрами и refcount:
 *   - map_memory() берёт ссылку на кадр: если для адреса есть запись
 *     в массиве refcount'ов (см. vm_ops_t), она увеличивается.
 *   - unmap_memory() ссылку отпускает; когда refcount падает до нуля,
 *     кадр возвращается аллокатору (free_frame). Кадры вне диапазона
 *     refcount'ов (MMIO, низкая память) и страницы с VM_PAGE_NO_REF
 *     при unmap только снимаются с карты, не освобождаются.
 *   - Таблиц страниц refcount не касается: PT/PD выделяются
 *     через тот же alloc_frame, но их refcount всегда 0, а освобождает
 *     их само адресное пространство (vm_space_destroy()/опустевшая PT).
 */

#include <stdint.h>
#include <stdbool.h>

/* --- Формат записей --------------------------------------------------- */

#define VM_PAGE_SIZE 4096u
#define VM_PAGE_MASK 0xFFFFF000u /* физический адрес кадра в PDE/PTE */
#define VM_PD_ENTRIES 1024u
#define VM_PT_ENTRIES 1024u

/* PD-индекс пользовательской области ELF 0x400000..0x7FFFFF. */
#define VM_USER_PD_INDEX 1u

#define VM_PAGE_PRESENT  0x001u /* P: запись действительна */
#define VM_PAGE_WRITABLE 0x002u /* R/W */
#define VM_PAGE_USER     0x004u /* U/S: доступна кольцу 3 */
#define VM_PAGE_PWT      0x008u /* PWT: сквозная запись кэша */
#define VM_PAGE_PCD      0x010u /* PCD: запрет кэширования (MMIO/FB) */
#define VM_PAGE_ACCESSED 0x020u /* A: выставляет железо при доступе */
#define VM_PAGE_DIRTY    0x040u /* D (только PTE): выставляет железо при записи */
/* Программные биты (9–11), железо игнорирует. */
#define VM_PAGE_COW      0x200u /* страница — общая CoW (read-only копия) */
#define VM_PAGE_NO_REF   0x400u /* unmap не отпускает/не освобождает кадр */

/* Биты, которые map_memory() разрешает установить из аргумента flags
 * (COW снаружи не ставится: его выставляет fork/vm_cow_mark_shared). */
#define VM_PAGE_ALLOWED_INPUT \
    (VM_PAGE_WRITABLE | VM_PAGE_USER | VM_PAGE_PWT | VM_PAGE_PCD | \
     VM_PAGE_ACCESSED | VM_PAGE_DIRTY | VM_PAGE_NO_REF)

/* Коды возврата функций слоя 1 (VM_OK == 0, ошибки отрицательны). */
#define VM_OK             0
#define VM_ERR_INVAL     (-1) /* невыровненный адрес, нет callback'ов и т.п. */
#define VM_ERR_NOMEM     (-2) /* аллокатор кадров исчерпан */
#define VM_ERR_EXIST     (-3) /* виртуальная страница уже замаплена */
#define VM_ERR_NOTFOUND  (-4) /* виртуальная страница не замаплена */
#define VM_ERR_REFCOUNT  (-5) /* CoW невозможен: нет/переполнен refcount */

/* Биты кода ошибки #PF (error code вектора 14) для vm_handle_page_fault(). */
#define VM_PF_PRESENT 0x001u /* страница есть, доступ запрещён правом */
#define VM_PF_WRITE   0x002u /* запись (иначе — чтение/выборка) */
#define VM_PF_USER    0x004u /* нарушение из кольца 3 */
#define VM_PF_INSTR   0x010u /* выборка инструкции */

typedef struct vm_page_directory {
    uint32_t entries[VM_PD_ENTRIES];
} vm_page_directory_t;

typedef struct vm_page_table {
    uint32_t entries[VM_PT_ENTRIES];
} vm_page_table_t;

/* --- Callback'и доступа к кадрам --------------------------------------- */

/* Физический адрес кадра -> указатель на его содержимое. В ядре это
 * identity-указатель (физический адрес == виртуальный после identity-
 * карты), в хост-тестах — указатель в буфер фейковой RAM. */
typedef void *(*vm_frame_ptr_fn)(void *ud, uint32_t phys);
/* Выделить кадр; 0 при исчерпании. Слой 1 сам обнуляет кадр и его
 * refcount, возвращённый буфер может быть чем угодно. */
typedef uint32_t (*vm_alloc_frame_fn)(void *ud);
/* Освободить кадр, ранее отданный alloc_frame. Допустим NULL: тогда
 * кадры при достижении refcount 0 просто текут (ядро всегда задаёт). */
typedef void (*vm_free_frame_fn)(void *ud, uint32_t phys);

typedef struct vm_ops {
    void *ud;                       /* контекст для callback'ов */
    vm_frame_ptr_fn frame_ptr;      /* обязателен */
    vm_alloc_frame_fn alloc_frame;  /* обязателен */
    vm_free_frame_fn free_frame;    /* может быть NULL */
    uint16_t *refcounts;            /* счётчики ссылок кадров; NULL = без CoW */
    uint32_t refcount_base;         /* физический адрес кадра с индексом 0 */
    uint32_t refcount_frames;       /* сколько кадров покрывает массив */
} vm_ops_t;

/* Адресное пространство: один каталог страниц + callback'и. */
typedef struct vm_space {
    uint32_t pd_phys;   /* физический адрес page directory */
    vm_ops_t ops;       /* копия ops вызывающего при создании */
    bool ready;         /* true между create/init и destroy */
    /* Для каждого PDE: принадлежит ли PT этому пространству (1) или
     * разделяется с ядром (0, user-space копирует kernel PDE). */
    uint8_t owned_pd[VM_PD_ENTRIES];
} vm_space_t;

/* Создать пространство: выделить и обнулить PD через ops.alloc_frame.
 * Возврат: VM_OK, VM_ERR_INVAL (нет обязательных callback'ов), VM_ERR_NOMEM. */
int vm_space_create(vm_space_t *space, const vm_ops_t *ops);

/* Подключить уже существующий (построенный вызывающим) PD. PD не обнуляется
 * и принадлежит пространству так же, как при create. */
int vm_space_init(vm_space_t *space, uint32_t pd_phys, const vm_ops_t *ops);

/* Уничтожить пространство: отпустить все PTE (кадры с refcount 0 уходят
 * аллокатору), освободить все PT и сам PD. Пространство ядра не уничтожается. */
void vm_space_destroy(vm_space_t *space);

/* Fork: новый PD ребёнка с копиями PT; present-страницы разделяются
 * (refcount++), writable-страницы в ПЕРЕМ и ребёнке становятся
 * read-only + VM_PAGE_COW. Требует refcount'ов родителя. При ошибке
 * откатывает уже обработанное и уничтожает ребёнка. */
int vm_space_fork(const vm_space_t *parent, vm_space_t *child);

/* Создать пространство пользовательского процесса: новый PD, PDE кроме
 * VM_USER_PD_INDEX разделяются с ядром (owned_pd=0), пользовательская
 * область private (owned_pd=1 при маппинге). Уничтожение освобождает
 * только собственные PT/страницы. */
int vm_user_space_create(vm_space_t *space);

/* Выделить и замапить страницу в user-пространстве (или вернуть уже
 * замапленную) для ELF-загрузчика/стека. Возвращает VM_OK и phys. */
int vm_user_ensure_page(vm_space_t *space, uint32_t virt, uint32_t flags,
                        uint32_t *phys_out);

/* Выделить и замапить новую user-страницу с точными правами: в отличие
 * от vm_user_ensure_page() не добавляет VM_PAGE_WRITABLE. Нужна mmap(2)
 * для read-only и read-only file mapping. */
int vm_user_alloc_page(vm_space_t *space, uint32_t virt, uint32_t flags,
                       uint32_t *phys_out);

/* --- Map / unmap --------------------------------------------------------- */

/* Замапить одну страницу: virt и phys обязаны быть выровнены на 4 KiB
 * (смещение внутри страницы учитывает только vm_translate). PRESENT
 * устанавливается всегда, остальные биты берутся из VM_PAGE_ALLOWED_INPUT.
 * Таблица страниц создаётся при необходимости. Уже замапленная страница —
 * VM_ERR_EXIST (перезапись нужно делать явным unmap + map). */
int map_memory(vm_space_t *space, uint32_t virt, uint32_t phys, uint32_t flags);

/* Снять одну страницу: освобождает кадр при refcount 0 (см. владение выше)
 * и удаляет опустевшую PT. Не замаплена — VM_ERR_NOTFOUND. */
int unmap_memory(vm_space_t *space, uint32_t virt);

/* Диапазон из pages подряд идущих страниц (virt/phys тоже выровнены).
 * При ошибке на середине уже замапленные страницы диапазона откатываются. */
int vm_map_range(vm_space_t *space, uint32_t virt, uint32_t phys,
                 uint32_t pages, uint32_t flags);

/* Снять диапазон: снимает все страницы, возвращает первую ошибку (или VM_OK). */
int vm_unmap_range(vm_space_t *space, uint32_t virt, uint32_t pages);

/* Перевести виртуальный адрес в физический. flags_out (может быть NULL) —
 * сырые флаги PTE без VM_PAGE_NO_REF. Нет страницы — false. */
bool vm_translate(const vm_space_t *space, uint32_t virt,
                  uint32_t *phys_out, uint32_t *flags_out);

/* Число present-страниц во всём пространстве (полный проход PD/PT). */
uint32_t vm_mapped_pages(const vm_space_t *space);

/* Текущий refcount кадра: 0, если refcount'ов нет или адрес вне диапазона. */
uint16_t vm_frame_refcount(const vm_space_t *space, uint32_t phys);

/* --- Copy-on-write ------------------------------------------------------- */

/* Понизить writable-страницу до read-only + VM_PAGE_COW, НЕ меняя refcount
 * (примитив fork'а и ядерного пробного теста: вызывающий сам гарантирует,
 * что на кадр есть второй владелец). Уже CoW — VM_OK, не writable и не
 * present — VM_ERR_INVAL/VM_ERR_NOTFOUND. */
int vm_cow_mark_shared(vm_space_t *space, uint32_t virt);

/* Разрешить запись в CoW-страницу: refcount==1 — вернуть writable на месте;
 * refcount>1 — скопировать содержимое в новый кадр и замапить его.
 * Не CoW — VM_ERR_INVAL, нет refcount'ов/переполнение — VM_ERR_REFCOUNT. */
int vm_cow_resolve(vm_space_t *space, uint32_t virt);

/* Точка входа обработчика #PF: true, если неисправность — запись в CoW-
 * страницу этого пространства и она разрешена (инструкцию можно повторить).
 * Чтения, выборки инструкций, не-present и не-CoW страницы — false. */
bool vm_handle_page_fault(vm_space_t *space, uint32_t addr, uint32_t err_code);

/* --- Обёртка над железом (реализация только в -m32 ядре) ----------------- */

/* Инициализировать виртуальную память ядра: refcount'ы и таблицы страниц
 * выделяются из physmem, полная identity-карта покрывает всё адресное
 * пространство 4 GiB (RAM от physmem — кэшируемая часть, всё выше
 * RAM: MMIO, ACPI-области, framebuffer из boot_info — с PCD), затем
 * загружается CR3 и включаются CR0.PG|WP. Без готового physmem
 * возвращает false и paging
 * остаётся выключенным. Успех дополнительно проверяется пробным
 * map/write/unmap и настоящим CoW page fault'ом; при провале пробы
 * paging выключается обратно (ядро работает как до 1.2.2). */
bool vmem_init(void);
bool vmem_ready(void);            /* таблицы построены (в т.ч. если paging снят пробой) */
bool vmem_paging_enabled(void);   /* CR0.PG установлен и проба пройдена */
/* Пространство ядра (в этой ОС адресное пространство пока одно; его и
 * спрашивает обработчик #PF). NULL до успешного vmem_init. */
vm_space_t *vmem_current_space(void);
uint32_t vmem_kernel_pd_phys(void); /* 0, если пространство не создано */
vm_space_t *vmem_kernel_space(void);
/* Адрес текущего пространства для обработчика #PF. Ассемблерные стабы
 * переключения задач/exec пишут его напрямую после загрузки CR3, чтобы не
 * использовать стек старого/нового пространства до его активации. */
extern vm_space_t *volatile vmem_current_ptr;
void vmem_set_current_space(vm_space_t *space); /* без загрузки CR3 */
void vmem_switch_space(vm_space_t *space);      /* загрузить CR3 и текущее */

#endif /* KERNEL_VMEM_H */
