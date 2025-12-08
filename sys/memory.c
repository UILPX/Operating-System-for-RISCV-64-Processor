/*! @file memory.c
    @brief Physical and virtual memory manager
    @copyright Copyright (c) 2024-2025 University of Illinois
    @license SPDX-License-identifier: NCSA

*/

#ifdef MEMORY_TRACE
#define TRACE
#endif

#ifdef MEMORY_DEBUG
#define DEBUG
#endif

#include "memory.h"

#include "conf.h"
#include "console.h"
#include "error.h"
#include "heap.h"
#include "misc.h"
#include "process.h"
#include "riscv.h"
#include "string.h"
#include "thread.h"

// COMPILE-TIME CONFIGURATION
//

// Minimum amount of memory in the initial heap block.

#ifndef HEAP_INIT_MIN
#define HEAP_INIT_MIN 256
#endif

// INTERNAL CONSTANT DEFINITIONS
//

#define MEGA_SIZE ((1UL << 9) * PAGE_SIZE)  // megapage size
#define GIGA_SIZE ((1UL << 9) * MEGA_SIZE)  // gigapage size

#define PTE_ORDER 3
#define PTE_CNT (1U << (PAGE_ORDER - PTE_ORDER))

#ifndef PAGING_MODE
#define PAGING_MODE RISCV_SATP_MODE_Sv39
#endif

#ifndef ROOT_LEVEL
#define ROOT_LEVEL 2
#endif

#define ASID_MOD 64
#define USER_START_VMA 0xC0000000
#define USER_END_VMA 0x100000000

// IMPORTED GLOBAL SYMBOLS
//

// linker-provided (kernel.ld)
extern char _kimg_start[];
extern char _kimg_text_start[];
extern char _kimg_text_end[];
extern char _kimg_rodata_start[];
extern char _kimg_rodata_end[];
extern char _kimg_data_start[];
extern char _kimg_data_end[];
extern char _kimg_end[];

// EXPORTED GLOBAL VARIABLES
//

char memory_initialized = 0;

// INTERNAL TYPE DEFINITIONS
//

// We keep free physical pages in a linked list of _chunks_, where each chunk
// consists of several consecutive pages of memory. Initially, all free pages
// are in a single large chunk. To allocate a block of pages, we break up the
// smallest chunk on the list.

/**
 * @brief Section of consecutive physical pages. We keep free physical pages in a
 * linked list of chunks. Initially, all free pages are in a single large chunk. To
 * allocate a block of pages, we break up the smallest chunk in the list
 */
struct page_chunk {
    struct page_chunk *next;  ///< Next page in list
    unsigned long pagecnt;    ///< Number of pages in chunk
};

/**
 * @brief RISC-V PTE. RTDC (RISC-V docs) for what each of these fields means!
 */
struct pte {
    uint64_t flags : 8;
    uint64_t rsw : 2;
    uint64_t ppn : 44;
    uint64_t reserved : 7;
    uint64_t pbmt : 2;
    uint64_t n : 1;
};

// INTERNAL MACRO DEFINITIONS
//

#define VPN(vma) ((vma) / PAGE_SIZE)
#define VPN2(vma) ((VPN(vma) >> (2 * 9)) % PTE_CNT)
#define VPN1(vma) ((VPN(vma) >> (1 * 9)) % PTE_CNT)
#define VPN0(vma) ((VPN(vma) >> (0 * 9)) % PTE_CNT)

#define PPN2(ppn) (ppn % (1 << (2 * 9)))
#define PPN1(ppn) (ppn % (1 << (1 * 9)))
#define PPN0(ppn) (ppn % (1 << (0 * 9)))

// The following macros test is a PTE is valid, global, or a leaf. The argument
// is a struct pte (*not* a pointer to a struct pte).

#define PTE_VALID(pte) (((pte).flags & PTE_V) != 0)
#define PTE_GLOBAL(pte) (((pte).flags & PTE_G) != 0)
#define PTE_LEAF(pte) (((pte).flags & (PTE_R | PTE_W | PTE_X)) != 0)

#define PT_INDEX(lvl, vpn) \
    (((vpn) & (0x1FF << (lvl * (PAGE_ORDER - PTE_ORDER)))) >> (lvl * (PAGE_ORDER - PTE_ORDER)))
// INTERNAL FUNCTION DECLARATIONS
//

/*
static void ptab_reset(struct pte *ptab  // page table to reset
);

static struct pte *ptab_clone(struct pte *ptab  // page table to clone
);

static void ptab_discard(struct pte *ptab  // page table to discard
);

static void ptab_insert(struct pte *ptab,   // page table to modify
                        unsigned long vpn,  // virtual page number to insert
                        void *pp,           // pointer to physical page to insert
                        int rwxug_flags     // flags for inserted mapping
);

static void *ptab_remove(struct pte *ptab, unsigned long vpn);

static void ptab_adjust(struct pte *ptab, unsigned long vpn, int rwxug_flags);
*/

struct pte *ptab_fetch(struct pte *ptab, unsigned long vpn);

static inline mtag_t active_space_mtag(void);
static inline mtag_t ptab_to_mtag(struct pte *root, unsigned int asid);
static inline struct pte *mtag_to_ptab(mtag_t mtag);
static inline struct pte *active_space_ptab(void);

static inline void *pageptr(uintptr_t n);
static inline uintptr_t pagenum(const void *p);
static inline int wellformed(uintptr_t vma);

static inline struct pte leaf_pte(const void *pp, uint_fast8_t rwxug_flags);
static inline struct pte ptab_pte(const struct pte *pt, uint_fast8_t g_flag);
static inline struct pte null_pte(void);

// HELPER FUNCTIONS
static inline int set_flag_single(const void* vp, uint8_t flags, uint8_t flagmask);
static inline int unmap_and_free_single(void* vp);
static inline int validate_vptr_single(const void* vp, uint8_t flags, uint8_t flagmask);
static inline int check_flags(uint8_t flag1, uint8_t flag2, uint8_t mask);
static inline int soft_check_flags(uint8_t check_flag, uint8_t answer_flag, uint8_t mask);
static inline uint8_t set_flags(uint8_t given, uint8_t tar, uint8_t mask);
static inline void free_path_table(uintptr_t vma);
static inline void coalesce_insert(struct page_chunk* pc);

// INTERNAL GLOBAL VARIABLES
//

static mtag_t main_mtag;

static struct pte main_pt2[PTE_CNT] __attribute__((section(".bss.pagetable"), aligned(4096)));

static struct pte main_pt1_0x80000[PTE_CNT]
    __attribute__((section(".bss.pagetable"), aligned(4096)));

static struct pte main_pt0_0x80000[PTE_CNT]
    __attribute__((section(".bss.pagetable"), aligned(4096)));

static struct page_chunk *free_chunk_list;

// EXPORTED FUNCTION DECLARATIONS
//

void memory_init(void) {
    const void *const text_start = _kimg_text_start;
    const void *const text_end = _kimg_text_end;
    const void *const rodata_start = _kimg_rodata_start;
    const void *const rodata_end = _kimg_rodata_end;
    const void *const data_start = _kimg_data_start;

    void *heap_start;
    void *heap_end;

    uintptr_t pma;
    const void *pp;

    trace("%s()", __func__);

    assert(RAM_START == _kimg_start);

    debug("           RAM: [%p,%p): %zu MB", RAM_START, RAM_END, RAM_SIZE / 1024 / 1024);
    debug("  Kernel image: [%p,%p)", _kimg_start, _kimg_end);

    // Kernel must fit inside 2MB megapage (one level 1 PTE)

    if (MEGA_SIZE < _kimg_end - _kimg_start) panic(NULL);

    // Initialize main page table with the following direct mapping:
    //
    //         0 to RAM_START:           RW gigapages (MMIO region)
    // RAM_START to _kimg_end:           RX/R/RW pages based on kernel image
    // _kimg_end to RAM_START+MEGA_SIZE: RW pages (heap and free page pool)
    // RAM_START+MEGA_SIZE to RAM_END:   RW megapages (free page pool)
    //
    // RAM_START = 0x80000000
    // MEGA_SIZE = 2 MB
    // GIGA_SIZE = 1 GB

    // Identity mapping of MMIO region as two gigapage mappings
    for (pma = 0; pma < RAM_START_PMA; pma += GIGA_SIZE)
        main_pt2[VPN2(pma)] = leaf_pte((void *)pma, PTE_R | PTE_W | PTE_G);

    // Third gigarange has a second-level subtable
    main_pt2[VPN2(RAM_START_PMA)] = ptab_pte(main_pt1_0x80000, PTE_G);

    // First physical megarange of RAM is mapped as individual pages with
    // permissions based on kernel image region.

    main_pt1_0x80000[VPN1(RAM_START_PMA)] = ptab_pte(main_pt0_0x80000, PTE_G);

    for (pp = text_start; pp < text_end; pp += PAGE_SIZE) {
        main_pt0_0x80000[VPN0((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_X | PTE_G);
    }

    for (pp = rodata_start; pp < rodata_end; pp += PAGE_SIZE) {
        main_pt0_0x80000[VPN0((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_G);
    }

    for (pp = data_start; pp < RAM_START + MEGA_SIZE; pp += PAGE_SIZE) {
        main_pt0_0x80000[VPN0((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_W | PTE_G);
    }

    // Remaining RAM mapped in 2MB megapages

    for (pp = RAM_START + MEGA_SIZE; pp < RAM_END; pp += MEGA_SIZE) {
        main_pt1_0x80000[VPN1((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_W | PTE_G);
    }

    // Enable paging; this part always makes me nervous.

    main_mtag = ptab_to_mtag(main_pt2, 0);
    csrw_satp(main_mtag);

    // Give the memory between the end of the kernel image and the next page
    // boundary to the heap allocator, but make sure it is at least
    // HEAP_INIT_MIN bytes.

    heap_start = _kimg_end;
    heap_end = (void *)ROUND_UP((uintptr_t)heap_start, PAGE_SIZE);

    if (heap_end - heap_start < HEAP_INIT_MIN) {
        heap_end += ROUND_UP(HEAP_INIT_MIN - (heap_end - heap_start), PAGE_SIZE);
    }

    if (RAM_END < heap_end) panic("out of memory");

    // Initialize heap memory manager

    heap_init(heap_start, heap_end);

    debug("Heap allocator: [%p,%p): %zu KB free", heap_start, heap_end,
          (heap_end - heap_start) / 1024);

    // FIXME: Initialize the free chunk list heres
    free_chunk_list = heap_end;
    free_chunk_list->next = NULL;
    free_chunk_list->pagecnt = (RAM_END - heap_end)/PAGE_SIZE;

    // Allow supervisor to access user memory. We could be more precise by only
    // enabling supervisor access to user memory when we are explicitly trying
    // to access user memory, and disable it at other times. This would catch
    // bugs that cause inadvertent access to user memory (due to bugs).

    csrs_sstatus(RISCV_SSTATUS_SUM);

    memory_initialized = 1;
}

mtag_t active_mspace(void) { return active_space_mtag(); }

mtag_t switch_mspace(mtag_t mtag) {
    mtag_t prev;

    prev = csrrw_satp(mtag);
    sfence_vma();
    return prev;
}

mtag_t clone_active_mspace(void) {
    // FIXME
    struct pte* root_tab = active_space_ptab();
    // copying the root table
    void * copy_pp = alloc_phys_page();
    memcpy(copy_pp, root_tab, PAGE_SIZE);
    struct pte* copy_root_tab = (struct pte*)copy_pp;
    struct pte* copy_l1_tab = NULL;
    struct pte* copy_l0_tab = NULL;

    // iterating through root table
    for(int root_idx = 0; root_idx < PTE_CNT; root_idx ++){
        if((root_tab[root_idx].flags & PTE_V )!= 0 && (root_tab[root_idx].flags & PTE_G) == 0){
            // this pte is valid
            struct pte* level1_tab = (struct pte*)pageptr(root_tab[root_idx].ppn);
            // first check if it is gigapage
            if((root_tab[root_idx].flags & PTE_R) != 0 || (root_tab[root_idx].flags & PTE_X) != 0){
                // this is a gigapage
                if((PPN1(root_tab[root_idx].ppn) != 0) || (PPN0(root_tab[root_idx].ppn) != 0)) return -EBADFMT;
                // NOTE, since the RAM is small, this part should NEVER be executed
                copy_pp = alloc_phys_pages(GIGA_SIZE / PAGE_SIZE);
                memcpy(copy_pp, (void*)level1_tab, GIGA_SIZE);
            }
            else{
                // copying level 1 tables
                copy_pp = alloc_phys_page();
                memcpy(copy_pp, (void*)level1_tab, PAGE_SIZE);
                copy_root_tab[root_idx].ppn = pagenum(copy_pp);
                copy_l1_tab = (struct pte*)copy_pp;
                // iterating through level 1 table
                for(int l1_idx = 0; l1_idx < PTE_CNT; l1_idx ++){
                    if((level1_tab[l1_idx].flags & PTE_V) != 0 && (level1_tab[l1_idx].flags & PTE_G) == 0){
                        // this pte is valid
                        struct pte* level0_tab = (struct pte*)pageptr(level1_tab[l1_idx].ppn);
                        // first check if it is megapage
                        if((level1_tab[l1_idx].flags & PTE_R) != 0 || (level1_tab[l1_idx].flags & PTE_X)!= 0){
                            // this is a megapage
                            if(PPN0(level1_tab[l1_idx].ppn) != 0) return -EBADFMT;
                            // none global, deep copy
                            copy_pp = alloc_phys_pages(MEGA_SIZE / PAGE_SIZE);
                            memcpy(copy_pp, (void*)level0_tab, MEGA_SIZE);
                        }
                        else{
                            // copying level 0 tables
                            copy_pp = alloc_phys_page();
                            memcpy(copy_pp, (void*)level0_tab, PAGE_SIZE);
                            copy_l1_tab[l1_idx].ppn = pagenum(copy_pp);
                            copy_l0_tab = (struct pte*)copy_pp;
                            // iterating through level 0 table
                            for(int l0_idx = 0; l0_idx < PTE_CNT; l0_idx ++){
                                if((level0_tab[l0_idx].flags & PTE_V) != 0 && (level0_tab[l0_idx].flags & PTE_G) == 0){
                                    // this pte is valid
                                    void* leaf_page = pageptr(level0_tab[l0_idx].ppn);
                                    // copying leaf pages
                                    copy_pp = alloc_phys_page();
                                    memcpy(copy_pp, leaf_page, PAGE_SIZE);
                                    copy_l0_tab[l0_idx].ppn = pagenum(copy_pp);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    mtag_t copy_mtag = ptab_to_mtag(copy_root_tab, (uintptr_t)copy_root_tab % ASID_MOD);
    return copy_mtag;
}

void reset_active_mspace(void) {
    // FIXME
    struct pte* root_tab = active_space_ptab();
    for(int root_idx = 0; root_idx < PTE_CNT; root_idx ++){
        // iterate through the root table
        // skip all the invalid and global PTE
        if((root_tab[root_idx].flags & PTE_V) != 0 && (root_tab[root_idx].flags & PTE_G) == 0){
            // valid and not global pte
            struct pte* level1_tab = (struct pte*)pageptr(root_tab[root_idx].ppn);
            if((root_tab[root_idx].flags & PTE_R) != 0 || (root_tab[root_idx].flags & PTE_X) != 0){
                // this is a gigapage
                if((PPN1(root_tab[root_idx].ppn) != 0) || (PPN0(root_tab[root_idx].ppn) != 0)) return;
                free_phys_pages((void*)level1_tab, GIGA_SIZE/PAGE_SIZE);
                root_tab[root_idx].flags &= ~PTE_V;
            }
            else{
                for(int l1_idx = 0; l1_idx < PTE_CNT; l1_idx ++){
                    if((level1_tab[l1_idx].flags & PTE_V) != 0 && (level1_tab[l1_idx].flags & PTE_G) == 0){
                        // valid and not global pte
                        struct pte* level0_tab = (struct pte*)pageptr(level1_tab[l1_idx].ppn);
                        if((level1_tab[l1_idx].flags & PTE_R) != 0 || (level1_tab[l1_idx].flags & PTE_X) != 0){
                            // this is a megapage
                            if(PPN0(level1_tab[l1_idx].ppn) != 0) return;
                            free_phys_pages((void*)level0_tab, MEGA_SIZE/PAGE_SIZE);
                            level1_tab[l1_idx].flags &= ~PTE_V;
                        }
                        else{
                            for(int l0_idx = 0; l0_idx < PTE_CNT; l0_idx ++){
                                if((level0_tab[l0_idx].flags & PTE_V) != 0 && (level0_tab[l0_idx].flags & PTE_G) == 0){
                                    // valid and not global pte
                                    void * pp = pageptr(level0_tab[l0_idx].ppn);
                                    free_phys_page(pp);
                                    level0_tab[l0_idx].flags &= ~PTE_V;
                                }
                            }
                        }

                        // free empty tables
                        int flag = 0;
                        for(int l0_idx = 0; l0_idx < PTE_CNT; l0_idx ++){
                            if((level0_tab[l0_idx].flags & PTE_V) != 0){
                                // something in table, cannot free it
                                flag = 1;
                                break;
                            }
                        }

                        if(flag == 0){
                            // empty table, free it
                            free_phys_page((void*)level0_tab);
                            level1_tab[l1_idx].flags &= ~PTE_V;
                        }
                    }
                }
            }

            // free empty tables
            int flag = 0;
            for(int l1_idx = 0; l1_idx < PTE_CNT; l1_idx ++){
                if((level1_tab[l1_idx].flags & PTE_V) != 0){
                    // something in table, cannot free it
                    flag = 1;
                    break;
                }
            }

            if(flag == 0){
                // empty table, free it
                free_phys_page((void*)level1_tab);
                root_tab[root_idx].flags &= ~PTE_V;
            }
        }
    }

    // flush TLB as the mapping just changed
    sfence_vma();
    return;
}

mtag_t discard_active_mspace(void) {
    // FIXME
    reset_active_mspace();
    if(active_mspace() != main_mtag)
        switch_mspace(main_mtag);
    return main_mtag;
}

// The map_page() function maps a single page into the active address space at
// the specified address. The map_range() function maps a range of contiguous
// pages into the active address space. Note that map_page() is a special case
// of map_range(), so it can be implemented by calling map_range(). Or
// map_range() can be implemented by calling map_page() for each page in the
// range. The current implementation does the latter.

// We currently map 4K pages only. At some point it may be desirable to support
// mapping megapages and gigapages.

void *map_page(uintptr_t vma, void *pp, int rwxug_flags) {
    // FIXME
    // this function will allocate pages for tables if they doesn't exist
    // BUT, this function will assume pp page has already be allocated !!!
    // currently, this function will return NULL if the new mapping has a
    // conflict with the existing mapping(if there is one)
    if(wellformed(vma) == 0) return NULL;
    if(vma % PAGE_SIZE != 0) return NULL;
    if(pp == NULL) return NULL;
    if((uintptr_t)pp % PAGE_SIZE != 0) return NULL;

    struct pte* root_tab = active_space_ptab();
    // root table check
    if((root_tab[VPN2(vma)].flags & PTE_V) == 0){
        // this address is not mapped from root
        // we need to contruct from the bottom
        struct pte* l1_tab = (struct pte*)alloc_phys_page();
        struct pte* l0_tab = (struct pte*)alloc_phys_page();
        // clean up the table
        for(int idx = 0; idx < PTE_CNT; idx ++){
            l1_tab[idx].flags = 0;
            l0_tab[idx].flags = 0;
        }
        root_tab[VPN2(vma)] = ptab_pte(l1_tab, 0);
        l1_tab[VPN1(vma)] = ptab_pte(l0_tab, 0);
        l0_tab[VPN0(vma)] = leaf_pte(pp, rwxug_flags);

        // flush TLB as the mapping just changed
        sfence_vma();
        return (void*)vma;
    }
    else if((root_tab[VPN2(vma)].flags & PTE_R) != 0 || (root_tab[VPN2(vma)].flags & PTE_X) != 0){
        // this is a gigapage, and it's already mapped
        return NULL;
    }

    struct pte* l1_tab = (struct pte*)pageptr(root_tab[VPN2(vma)].ppn);
    // level 1 table check
    if((l1_tab[VPN1(vma)].flags & PTE_V) == 0){
        // this address is not mapped from level 1
        struct pte* l0_tab = (struct pte*)alloc_phys_page();
        // clean up the tables
        for(int idx = 0; idx < PTE_CNT; idx ++){
            l0_tab[idx].flags = 0;
        }
        l1_tab[VPN1(vma)] = ptab_pte(l0_tab, 0);
        l0_tab[VPN0(vma)] = leaf_pte(pp, rwxug_flags);

        // flush TLB as the mapping just changed
        sfence_vma();
        return (void*)vma;
    }
    else if((l1_tab[VPN1(vma)].flags & PTE_R) != 0 || (l1_tab[VPN1(vma)].flags & PTE_X) != 0){
        // this is a megapage, and it's already mapped
        return NULL;
    }

    struct pte* l0_tab = (struct pte*)pageptr(l1_tab[VPN1(vma)].ppn);
    if((l0_tab[VPN0(vma)].flags & PTE_V) == 0){
        // this address is not mapped from level 0
        l0_tab[VPN0(vma)] = leaf_pte(pp, rwxug_flags);

        // flush TLB as the mapping just changed
        sfence_vma();
        return (void*)vma;
    }
    
    // the address has already been mapped
    return NULL;
}

void *map_range(uintptr_t vma, size_t size, void *pp, int rwxug_flags) {
    // FIXME
    // this function will all map_page on each page
    // this function will allocate pages for tables
    // BUT will assume pp pages has already been allocated, if not, please
    // use alloc_and_map_range
    if(wellformed(vma) == 0) return NULL;
    if(vma % PAGE_SIZE != 0) return NULL;
    if(pp == NULL) return NULL;
    if((uintptr_t)pp % PAGE_SIZE != 0) return NULL;
    if(size == 0) return NULL;

    uintptr_t map_start = vma;
    size_t size_left = size;
    void * pp_start = pp;
    while(size_left > 0){
        map_page(map_start, pp_start, rwxug_flags);
        map_start += PAGE_SIZE;
        pp_start += PAGE_SIZE;
        size_left -= PAGE_SIZE;
    }

    return (void*)vma;
}

void *alloc_and_map_range(uintptr_t vma, size_t size, int rwxug_flags) {
    // FIXME
    // check alignment
    if(wellformed(vma) == 0) return NULL;
    if(vma % PAGE_SIZE != 0) return NULL;
    if(size == 0) return NULL;
    unsigned int page_cnt = ROUND_UP(size, PAGE_SIZE)/PAGE_SIZE;
    void* pp = alloc_phys_pages(page_cnt);
    void* vp = map_range(vma, size, pp, rwxug_flags);
    return vp;
}

void set_range_flags(const void *vp, size_t size, int rwxug_flags) {
    // FIXME
    if(vp == NULL) return;
    uintptr_t vma = (uintptr_t)vp;
    if(wellformed(vma) == 0) return;
    if(vma % PAGE_SIZE != 0) return;
    if(size == 0) return;

    void * vp_start = (void*)vp;
    size_t size_left = size;
    uint8_t flag_mask = PTE_R|PTE_W|PTE_X|PTE_U|PTE_G;
    while(size_left > 0){
        int page_mode = set_flag_single(vp_start, rwxug_flags, flag_mask);
        if(page_mode < 0) return;
        else if(page_mode == 2){
            // gigapage
            vp_start += GIGA_SIZE;
            size_left -= GIGA_SIZE;
        }
        else if(page_mode == 1){
            // megapage
            vp_start += MEGA_SIZE;
            size_left -= MEGA_SIZE;
        }
        // page
        vp_start += PAGE_SIZE;
        size_left -= PAGE_SIZE;
    }

    // flush TLB as the mapping just changed
    sfence_vma();
    return;
}

void unmap_and_free_range(void *vp, size_t size) {
    // FIXME
    if(vp == NULL) return;
    if((uintptr_t)vp % PAGE_SIZE != 0) return;
    if(size == 0) return;

    void* vp_start = vp;
    size_t size_left = size;
    while(size_left > 0){
        int mode = unmap_and_free_single(vp_start);
        free_path_table((uintptr_t)vp_start);   // free path table
        if(mode < 0) return;
        else if(mode == 2){
            size_left -= GIGA_SIZE;
            vp_start += GIGA_SIZE;
        }
        else if(mode == 1){
            size_left -= MEGA_SIZE;
            vp_start += MEGA_SIZE;
        }
        size_left -= PAGE_SIZE;
        vp_start += PAGE_SIZE;
    }

    // flush TLB as the mapping just changed
    sfence_vma();
    return;
}

int validate_vptr(const void *vp, size_t len, int rwxu_flags) {
    // FIXME
    if(vp == NULL) return -EINVAL;
    uintptr_t vma = (uintptr_t)vp;
    if(wellformed(vma) == 0) return -EINVAL;
    //if(vma % PAGE_SIZE != 0) return -EINVAL;
    if(vma + len < vma) return -EINVAL;

    void * vp_start = (void*)ROUND_DOWN(vma, PAGE_SIZE);
    long len_left = len;
    if(vma % PAGE_SIZE != 0){
        len_left += vma - (uintptr_t)vp_start;
    }
    uint8_t flag_mask = PTE_R|PTE_W|PTE_X|PTE_U;

    while(len_left > 0){
        int mode = validate_vptr_single(vp_start, rwxu_flags, flag_mask);
        if(mode < 0) return -EINVAL;
        if(mode == 2){
            // gigapage
            vp_start += GIGA_SIZE;
            len_left -= GIGA_SIZE;
        }
        else if(mode == 1){
            // gigapage
            vp_start += MEGA_SIZE;
            len_left -= MEGA_SIZE;
        }
        vp_start += PAGE_SIZE;
        len_left -= PAGE_SIZE;
    }
    return 0;
}

int validate_vstr(const char *vs, int rug_flags) {
    // FIXME
    if(vs == NULL) return -EINVAL;

    char * vs_start = (char*)vs;
    uint8_t flag_mask = PTE_R|PTE_U|PTE_G;
    // since a string can start at any location, it is not necessarily aligned
    // we must first handle the unaligned part
    if((uintptr_t)vs_start % PAGE_SIZE != 0){
        int page_remain = PAGE_SIZE - (uintptr_t)vs_start % PAGE_SIZE;
        void* page_start = (void*)ROUND_DOWN((uintptr_t)vs_start, PAGE_SIZE);
        void* page_end = (void*)ROUND_UP((uintptr_t)vs_start, PAGE_SIZE);
        int mode = validate_vptr_single(page_start, rug_flags, flag_mask);
        if(mode < 0) return -EINVAL;
        if(mode == 2){
            // gigapgage
            page_remain = GIGA_SIZE - (uintptr_t)vs_start % GIGA_SIZE;
            page_end = (void*)ROUND_UP((uintptr_t)vs_start, GIGA_SIZE);
        }
        else if(mode == 1){
            // megapgage
            page_remain = MEGA_SIZE - (uintptr_t)vs_start % MEGA_SIZE;
            page_end = (void*)ROUND_UP((uintptr_t)vs_start, MEGA_SIZE);
        }
        for(int idx = 0; idx < page_remain; idx++){
            if(vs_start[idx] == '\0') return 0;
        }
        vs_start = page_end;
    }

    while(1){
        // check if the virtual address is valid for one page
        int mode = validate_vptr_single(vs_start, rug_flags, flag_mask);
        if(mode < 0) return -EINVAL;
        size_t size = PAGE_SIZE;
        if(mode == 2) size = GIGA_SIZE;
        if(mode == 1) size = MEGA_SIZE;
        
        // read through to find the end of char
        for(int idx = 0; idx < size; idx++){
            if(vs_start[idx] == '\0') return 0;
        }
        vs_start += size;
    }
    return 0;
}

void *alloc_phys_page(void) {
    // FIXME
    return alloc_phys_pages(1);
}

void free_phys_page(void *pp) {
    // FIXME
    free_phys_pages(pp, 1);
    return;
}

void *alloc_phys_pages(unsigned int cnt) {
    // FIXME
    if(cnt == 0) return NULL;
    
    // find the target chunk to use or cut
    struct page_chunk* curr = free_chunk_list;
    struct page_chunk* curr_prev = NULL;
    struct page_chunk* tar = NULL;
    struct page_chunk* tar_prev = NULL;
    unsigned long min_size = 0;
    while(curr != NULL){
        if(curr->pagecnt == cnt){
            // we found an exact chunk, use it directly
            tar = curr;
            tar_prev = curr_prev;
            break;
        }
        else if(curr->pagecnt > cnt){
            if(min_size == 0 || curr->pagecnt < min_size){
                // we found another chunk
                // this chunk has a smaller size
                tar = curr;
                tar_prev = curr_prev;
                min_size = curr->pagecnt;
            }
        }
        curr_prev = curr;
        curr = curr->next;
    }

    // we didn't find a chunk with enough size
    if(tar == NULL){
        panic("page allocation, no chunk fit");
    }

    void* alloc_addr = tar;
    unsigned long prev_cnt = tar->pagecnt;
    // modify the free chunk list
    if(tar->pagecnt != cnt){
        // need to split the chunk
        // split policy: always split from the front of the chunk
        // i.e. pagecnt = cnt | (pagecnt - cnt)
        struct page_chunk* tar_next = tar->next;
        tar = (void*)tar + cnt * PAGE_SIZE;
        tar->pagecnt = prev_cnt - cnt;
        tar->next = tar_next;
        if(tar_prev == NULL)
            free_chunk_list = tar;
        else
            tar_prev->next = tar;
    }
    else{
        // need to remove the chunk from the linked list
        if(tar_prev == NULL)
            free_chunk_list = tar->next;
        else
            tar_prev->next = tar->next;
    }

    // unsigned long left = free_phys_page_count();
    // kprintf("%lu pages left\n", left);
    return alloc_addr;
}

void free_phys_pages(void *pp, unsigned int cnt) {
    // FIXME
    if(pp == NULL) return;
    if(cnt == 0) return;
    // check alignment
    if((uintptr_t)pp % PAGE_SIZE != 0) return;

    struct page_chunk* pc = (struct page_chunk*)pp;
    pc->pagecnt = cnt;
    coalesce_insert(pc);
    // struct page_chunk* temp = free_chunk_list;
    // free_chunk_list = (struct page_chunk*)pp;
    // free_chunk_list->next = temp;
    // free_chunk_list->pagecnt = cnt;
    return;
}

unsigned long free_phys_page_count(void) {
    // FIXME
    unsigned long count = 0;
    struct page_chunk* curr = free_chunk_list;
    while(curr != NULL){
        count += curr->pagecnt;
        curr = curr->next;
    }
    return count;
}

int handle_umode_page_fault(struct trap_frame *tfr, uintptr_t vma) {
    // FIXME
    if(vma == 0) return 0;
    // check if the addr is in user address space (USER_START_VMA to USER_END_VMA)
    if(USER_START_VMA <= vma && vma < USER_END_VMA){
        // accessing unmapped address in user addr area
        // do lazy allocation
        // check for alignment
        if(vma % PAGE_SIZE != 0) vma = ROUND_DOWN(vma, PAGE_SIZE);
        if(wellformed(vma) == 0) return 0;
        alloc_and_map_range(vma, PAGE_SIZE, PTE_R|PTE_W|PTE_U);
        return 1;
    }
    //panic("Page Fault occurs out of user memory area");
    return 0;  // no handled
}

/**
 * @brief Reads satp to retrieve tag for active memory space
 * @return Tag for active memory space
 */
mtag_t active_space_mtag(void) { return csrr_satp(); }

/**
 * @brief Constructs tag from page table address and address space identifier
 * @param ptab Pointer to page table to use in tag
 * @param asid Address space identifier to use in tag
 * @return Memory tag formed from paging mode, page table address, and ASID
 */
static inline mtag_t ptab_to_mtag(struct pte *ptab, unsigned int asid) {
    return (((unsigned long)PAGING_MODE << RISCV_SATP_MODE_shift) |
            ((unsigned long)asid << RISCV_SATP_ASID_shift) | pagenum(ptab) << RISCV_SATP_PPN_shift);
}

/**
 * @brief Retrives a page table address from a tag
 * @param mtag Tag to extract page table address from
 * @return Pointer to page table retrieved from tag
 */
static inline struct pte *mtag_to_ptab(mtag_t mtag) { return (struct pte *)((mtag << 20) >> 8); }

/**
 * @brief Returns the address of the page table corresponding to the active memory space
 * @return Pointer to page table extracted from active memory space tag
 */
static inline struct pte *active_space_ptab(void) { return mtag_to_ptab(active_space_mtag()); }

/**
 * @brief Constructs a physical pointer from a physical page number
 * @param n Physical page number to derive physical pointer from
 * @return Pointer to memory corresponding to physical page
 */
static inline void *pageptr(uintptr_t n) { return (void *)(n << PAGE_ORDER); }

/**
 * @brief Constructs a physical page number from a pointer
 * @param p Pointer to derive physical page number from
 * @return Physical page number corresponding to pointer
 */
static inline unsigned long pagenum(const void *p) { return (unsigned long)p >> PAGE_ORDER; }

/**
 * @brief Checks if bits 63:38 of passed virtual memory address are all 1 or all 0
 * @param vma Virtual memory address to check well-formedness of
 * @return 1 if pointer is well-formed, 0 otherwise
 */
static inline int wellformed(uintptr_t vma) {
    // Address bits 63:38 must be all 0 or all 1
    uintptr_t const bits = (intptr_t)vma >> 38;
    return (!bits || !(bits + 1));
}

/**
 * @brief Constructs a page table entry corresponding to a leaf
 * @details For our purposes, a leaf PTE has the A, D, and V flags set
 * @param pp Physical address to set physical page number of PTE from
 * @param rwxug_flags Flags to set on PTE
 * @return PTE initialized with proper flags and PPN
 */
static inline struct pte leaf_pte(const void *pp, uint_fast8_t rwxug_flags) {
    return (struct pte){.flags = rwxug_flags | PTE_A | PTE_D | PTE_V, .ppn = pagenum(pp)};
}

/**
 * @brief Constructs a page table entry corresponding to a page table
 * @param pt Physical address to set physical page number of PTE from
 * @param g_flag Flags to set on PTE (should either be G flag or nothing)
 * @return PTE initialized with proper flags and PPN
 */
static inline struct pte ptab_pte(const struct pte *pt, uint_fast8_t g_flag) {
    return (struct pte){.flags = g_flag | PTE_V, .ppn = pagenum(pt)};
}

/**
 * @brief Returns an empty pte
 * @return An empty pte
 */
static inline struct pte null_pte(void) { return (struct pte){}; }

// HELPER FUNCTIONS

//static inline int set_flag_single(const void* vp, uint8_t flags, uint8_t flagmask)
// Inputs: const void* vp - virtual pointer to set flag
//         uint8_t flags - flags to set
//         uint8_t flagmask - mask to indicate which flags to set
// Outputs: None
// Description: set the flags of a single page at virtual address vp
//              if there is a superpage, set the flags of the superpage
// Side effects: The entire page will be set to the new flags, no partial set
static inline int set_flag_single(const void* vp, uint8_t flags, uint8_t flagmask){
    if(vp == NULL) return -EINVAL;
    uintptr_t vma = (uintptr_t)vp;
    if(wellformed(vma) == 0) return -EINVAL;
    if(vma % PAGE_SIZE != 0) return -EINVAL;

    struct pte* root_tab = active_space_ptab();
    if((root_tab[VPN2(vma)].flags & PTE_R) != 0 || (root_tab[VPN2(vma)].flags & PTE_X) != 0){
        // check for gigapage
        if((PPN1(root_tab[VPN2(vma)].ppn) != 0) || (PPN0(root_tab[VPN2(vma)].ppn) != 0))
            // invalid gigapage format
            return -EBADFMT;
        else{
            // valid gigapage
            uint8_t new_flag = set_flags(root_tab[VPN2(vma)].flags, flags, flagmask);
            if((new_flag & PTE_R) == 0 && (new_flag & PTE_X) == 0) return -EINVAL;
            // copying flags
            root_tab[VPN2(vma)].flags = new_flag;
            return 2;
        }
            
    }

    struct pte* l1_tab = (struct pte*)pageptr(root_tab[VPN2(vma)].ppn);
    if((l1_tab[VPN1(vma)].flags & PTE_R) != 0 || (l1_tab[VPN1(vma)].flags & PTE_X) != 0){
        // check for megapage
        if(PPN0(l1_tab[VPN1(vma)].ppn) != 0)
            // invalid megapage format
            return -EBADFMT;
        else{
            // valid megapage
            uint8_t new_flag = set_flags(l1_tab[VPN1(vma)].flags, flags, flagmask);
            if((new_flag & PTE_R) == 0 && (new_flag & PTE_X) == 0) return -EINVAL;
            // copying flags
            l1_tab[VPN1(vma)].flags = new_flag;
            return 1;
        }
            
    }

    struct pte* l0_tab = (struct pte*)pageptr(l1_tab[VPN1(vma)].ppn);
    // copying flags
    l0_tab[VPN0(vma)].flags = set_flags(l0_tab[VPN0(vma)].flags, flags, flagmask);
    return 0;
}

//static inline int unmap_and_free_single(void* vp)
// Inputs: const void* vp - virtual pointer to unmap and free
// Outputs: 0 - success for a page, or the page is already unmaped
//          1 - success for a megapage, or the megapage is already unmaped
//          2 - success for a gigapage, or the gigapage is already unmaped
//          negative - error
// Description: unmap and free a single page at virtual address vp
//              if there is a superpage, unmap and free the superpage
// Side effects: The entire page will free the entire page, no partial free
//               does not free and unmap global pages

// WARNING: if trying to free part of a superpage, this function will return error because it's not allowed
//
// WARNING: one should NOT free a memory more than once, this function will free superpage all at once
//          So, you MUST check the return value to make sure NOT freeing the superpage more than once
//
static inline int unmap_and_free_single(void* vp){
    if(vp == NULL) return -EINVAL;
    uintptr_t vma = (uintptr_t)vp;
    if(wellformed(vma) == 0) return -EINVAL;
    if(vma % PAGE_SIZE != 0) return -EINVAL;

    struct pte* root_tab = active_space_ptab();
    if((root_tab[VPN2(vma)].flags & PTE_V) == 0 || (root_tab[VPN2(vma)].flags & PTE_G) != 0) return 2;    // the next gigapage is not mapped, or it's global
    else if((root_tab[VPN2(vma)].flags & PTE_R) != 0 || (root_tab[VPN2(vma)].flags & PTE_X) != 0){
        // check for gigapage
        if((PPN1(root_tab[VPN2(vma)].ppn) != 0) || (PPN0(root_tab[VPN2(vma)].ppn) != 0))
            // invalid gigapage format
            return -EBADFMT;
        else{
            // valid gigapage
            void * gpp = pageptr(root_tab[VPN2(vma)].ppn);
            free_phys_pages(gpp, GIGA_SIZE/PAGE_SIZE);
            root_tab[VPN2(vma)].flags &= ~PTE_V;
            return 2;
        }
    }

    struct pte* l1_tab = (struct pte*)pageptr(root_tab[VPN2(vma)].ppn);
    if((l1_tab[VPN1(vma)].flags & PTE_V) == 0 || (l1_tab[VPN1(vma)].flags & PTE_G) != 0) return 1;      // the next megapage is not mapped
    else if((l1_tab[VPN1(vma)].flags & PTE_R) != 0 || (l1_tab[VPN1(vma)].flags & PTE_X) != 0){
        // check for gigapage
        if((PPN0(l1_tab[VPN1(vma)].ppn) != 0))
            // invalid megapage format
            return -EBADFMT;
        else{
            // valid gigapage
            void * mpp = pageptr(l1_tab[VPN1(vma)].ppn);
            free_phys_pages(mpp, MEGA_SIZE/PAGE_SIZE);
            l1_tab[VPN1(vma)].flags &= ~PTE_V;
            return 1;
        }
    }

    struct pte* l0_tab = (struct pte*)pageptr(l1_tab[VPN1(vma)].ppn);
    if((l0_tab[VPN0(vma)].flags & PTE_V) == 0 || (l0_tab[VPN0(vma)].flags & PTE_G) != 0) return 0;      // the page is not mapped
    void * pp = pageptr(l0_tab[VPN0(vma)].ppn);
    free_phys_page(pp);
    l0_tab[VPN0(vma)].flags &= ~PTE_V;
    return 0;
}

//static inline int validate_vptr_single(const void* vp, uint8_t flags, uint8_t flagmask)
// Inputs: const void* vp - virtual pointer to set flag
//         uint8_t flags - flags to set
//         uint8_t flagmask - mask to indicate which flags to set
// Outputs: 0-valid page, 1-valid megapage, 2-valid gigapage, negative-error
// Description: validate the flags of a single page at virtual address vp
//              if there is a superpage, validate the flags of the superpage
//              This function use soft check, i.e. only check the bits that are 1 in flags
// Side effects: None
static inline int validate_vptr_single(const void* vp, uint8_t flags, uint8_t flagmask){
    if(vp == NULL) return -EINVAL;
    uintptr_t vma = (uintptr_t)vp;
    if(wellformed(vma) == 0) return -EINVAL;
    if(vma % PAGE_SIZE != 0) return -EINVAL;

    struct pte* root_tab = active_space_ptab();
    if((root_tab[VPN2(vma)].flags & PTE_V) == 0) return -EINVAL;
    else if((root_tab[VPN2(vma)].flags & PTE_R) != 0 || (root_tab[VPN2(vma)].flags & PTE_X) != 0){
        // check for gigapage
        if((PPN1(root_tab[VPN2(vma)].ppn) != 0) || (PPN0(root_tab[VPN2(vma)].ppn) != 0))
            // invalid gigapage format
            return -EBADFMT;
        else{
            // valid gigapage
            // check for fleg
            if(soft_check_flags(root_tab[VPN2(vma)].flags, flags, flagmask) != 1) return -EINVAL;
            return 2;
        }
    }

    struct pte* l1_tab = (struct pte*)pageptr(root_tab[VPN2(vma)].ppn);
    if((l1_tab[VPN1(vma)].flags & PTE_V) == 0) return -EINVAL;
    else if((l1_tab[VPN1(vma)].flags & PTE_R) != 0 || (l1_tab[VPN1(vma)].flags & PTE_X) != 0){
        // check for megapage
        if(PPN0(l1_tab[VPN1(vma)].ppn) != 0)
            // invalid megapage format
            return -EBADFMT;
        else{
            // valid megapage
            // check for fleg
            if(soft_check_flags(l1_tab[VPN1(vma)].flags, flags, flagmask) != 1) return -EINVAL;
            return 1;
        }
    }

    struct pte* l0_tab = (struct pte*)pageptr(l1_tab[VPN1(vma)].ppn);
    if((l0_tab[VPN0(vma)].flags & PTE_V) == 0) return -EINVAL;
    // check for fleg
    if(soft_check_flags(l0_tab[VPN0(vma)].flags, flags, flagmask) != 1) return -EINVAL;
    return 0;
}

//static inline int check_flags(uint8_t flag1, uint8_t flag2, uint8_t mask)
// Inputs: uint8_t flag1 - first flag to check
//         uint8_t flag2 - second flag to check
//         uint8_t mask - mask to indicate which flags to check
// Outputs: 1 if matches, 0 if not
// Description: check if the flags match based on the mask exactly
//              the flags must match exactly on the bits indicated by the mask
// Side effects: None
static inline int check_flags(uint8_t flag1, uint8_t flag2, uint8_t mask){
    for(int i = 0; i < 8; i++){
        uint8_t bit_mask = 1 << i;
        if((mask & bit_mask) != 0){
            // this bit needs to be checked
            if((flag1 & bit_mask) != (flag2 & bit_mask)) return 0;
        }
    }

    return 1;
}

//static inline int soft_check_flags(uint8_t check_flag, uint8_t answer_flag, uint8_t mask)
// Inputs: uint8_t check_flag - flag to check
//         uint8_t answer_flag - the flag provided as correct flag
//         uint8_t mask - mask to indicate which flags to check
// Outputs: 1 if matches, 0 if not
// Description: check if the flags match based on the mask
//              soft check means only check the bit 1 in answer_flag
//             i.e. if a bit is 1 in answer_flag, it should be one in check_flag
//                 if a bit is 0 in answer_flag, we don't care about that bit in check_flag
// Side effects: None
static inline int soft_check_flags(uint8_t check_flag, uint8_t answer_flag, uint8_t mask){
    for(int i = 0; i < 8; i++){
        uint8_t bit_mask = 1 << i;
        if((mask & bit_mask) != 0 && (answer_flag & bit_mask) != 0){
            // this bit needs to be checked
            if((check_flag & bit_mask) == 0) return 0;
        }
    }

    return 1;
}

//static inline uint8_t set_flags(uint8_t given, uint8_t tar, uint8_t mask)
// Inputs: uint8_t given - the old flag
//         uint8_t tar - the flag to set towards
//         uint8_t mask - mask to indicate which flags to check
// Outputs: the mmodified flag
// Description: set the given flags towards the target flags based on the mask
//              the setting is exact setting which means we won't ignore 0 in tar
// Side effects: None
static inline uint8_t set_flags(uint8_t given, uint8_t tar, uint8_t mask){
    uint8_t new_flags = given;
    for(int i = 0; i < 8; i++){
        uint8_t bit_mask = 1 << i;
        if((mask & bit_mask) != 0){
            // this bit needs to be matched
            if((tar & bit_mask) == 0) new_flags &= ~bit_mask;
            else new_flags |= bit_mask;
        }
    }
    return new_flags;
}

//static inline void free_path_table(uintptr_t vma)
// Inputs: uintptr_t vma - virtual memory address to free path table on
// Outputs: None
// Description: go through the vma in the active memory space, check if any table in this path is empty
//              if any table is empty, free it and update its parent pte
// Side effects: this will free page tables if they are empty and set the "v" flag in parent pte to 0
//             it will not check the flags other than "v" flag, so it may free global tables if there 
//             is no mapping in it
static inline void free_path_table(uintptr_t vma){
    if(wellformed(vma) == 0) return;
    if(vma % PAGE_SIZE != 0) return;
    struct pte* root_tab = active_space_ptab();
    if((root_tab[VPN2(vma)].flags & PTE_V) == 0) return;
    if((root_tab[VPN2(vma)].flags & PTE_R) != 0 || (root_tab[VPN2(vma)].flags & PTE_X) != 0) return;

    struct pte* l1_tab = (struct pte*)pageptr(root_tab[VPN2(vma)].ppn);
    int l1_count = 0;
    for(int l1_idx = 0; l1_idx < PTE_CNT; l1_idx ++){
        if((l1_tab[l1_idx].flags & PTE_V) != 0) l1_count += 1;
    }

    if(l1_count == 0){
        // level 1 table is entirely empty, free it and return
        free_phys_page((void*)l1_tab);
        root_tab[VPN2(vma)].flags &= ~PTE_V;
        return;
    }

    if((l1_tab[VPN1(vma)].flags & PTE_V) == 0) return;
    if((l1_tab[VPN1(vma)].flags & PTE_R) != 0 || (l1_tab[VPN1(vma)].flags & PTE_X) != 0) return;

    struct pte* l0_tab = (struct pte*)pageptr(l1_tab[VPN1(vma)].ppn);
    int l0_count = 0;
    for(int l0_idx = 0; l0_idx < PTE_CNT; l0_idx ++){
        if((l0_tab[l0_idx].flags & PTE_V) != 0) l0_count += 1;
    }
    
    if(l0_count != 0) return;

    // this level 0 table is empty, free it
    free_phys_page((void*)l0_tab);
    l1_tab[VPN1(vma)].flags &= ~PTE_V;
    if(l1_count == 1){
        // the level 1 table is only containing this level 0 table pte, also free it
        free_phys_page((void*)l1_tab);
        root_tab[VPN2(vma)].flags &= ~PTE_V;
    }
    return;
}

//static inline void coalesce_insert(struct page_chunk* pc)
// Inputs: struct page_chunk* pc - page chunk to insert into free chunk list
// Outputs: None
// Description: put a page chunk back to the free chunk list, coalesce if possible
// Side effects: this will automatically sort the chunk list based on address order
//               and will assume the chunk list is already sorted. if coalescing
//               happens, the chunk will be merged into one chunk
static inline void coalesce_insert(struct page_chunk* pc){
    struct page_chunk* curr = free_chunk_list;
    struct page_chunk* prev = NULL;

    while(curr != NULL){
        if((uintptr_t)curr > (uintptr_t)pc) break;
        prev = curr;
        curr = curr->next;
    }

    if(curr == NULL){
        // we are adding chunk at the last
        if(prev == NULL) return;
        if((uintptr_t)prev + prev->pagecnt*PAGE_SIZE == (uintptr_t)pc){
            // the chunk can be merged
            prev->pagecnt += pc->pagecnt;
            return;
        }
        else{
            // cannot be merged
            prev->next = pc;
            pc->next = NULL;
            return;
        }
    }

    if(prev == NULL){
        // we are adding chunk at the start
        if((uintptr_t)pc + pc->pagecnt*PAGE_SIZE == (uintptr_t)curr){
            // the chunk can be merged
            pc->next = curr->next;
            pc->pagecnt += curr->pagecnt;
            free_chunk_list = pc;
            return;
        }
        else{
            //cannot be merged
            pc->next = curr;
            free_chunk_list = pc;
            return;
        }
    }

    // we are in between two chunks
    struct page_chunk* temp = pc;
    if((uintptr_t)prev + prev->pagecnt*PAGE_SIZE == (uintptr_t)pc){
        // the previous chunk can be merged
        prev->pagecnt += pc->pagecnt;
        temp = prev;
    }
    else{
        pc->next = curr;
        prev->next = pc;
    }

    if((uintptr_t)temp + temp->pagecnt*PAGE_SIZE == (uintptr_t)curr){
        // the later chunk can be merged
        temp->next = curr->next;
        temp->pagecnt += curr->pagecnt;
    }
    return;
}

// DEBUG FUNCTIONS
/*
void display_free_chunk_list(void){
    struct page_chunk* curr = free_chunk_list;
    while(curr != NULL){
        kprintf("Chunk at [%p, %p), pagecnt: %lu\n", curr, (void*)curr + curr->pagecnt * PAGE_SIZE, curr->pagecnt);
        curr = curr->next;
    }
    return;
}
    */