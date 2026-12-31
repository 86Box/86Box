/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the memory interface.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2017-2020 Fred N. van Kempen.
 *          Copyright 2016-2020 Miran Grca.
 */
#ifndef EMU_MEM_H
#define EMU_MEM_H

#include <stdint.h>
#ifndef __cplusplus
#include <stdatomic.h>
#endif

#define MEM_MAP_TO_SHADOW_RAM_MASK 1
#define MEM_MAP_TO_RAM_ADDR_MASK   2

#define STATE_CPU                  0
#define STATE_BUS                  2

#define ACCESS_CPU                 1  /* Update CPU non-SMM access. */
#define ACCESS_CPU_SMM             2  /* Update CPU SMM access. */
#define ACCESS_BUS                 4  /* Update bus access. */
#define ACCESS_BUS_SMM             8  /* Update bus SMM access. */
#define ACCESS_NORMAL              5  /* Update CPU and bus non-SMM accesses. */
#define ACCESS_SMM                 10 /* Update CPU and bus SMM accesses. */
#define ACCESS_CPU_BOTH            3  /* Update CPU non-SMM and SMM accesses. */
#define ACCESS_BUS_BOTH            12 /* Update bus non-SMM and SMM accesses. */
#define ACCESS_ALL                 15 /* Update all accesses. */

#define ACCESS_INTERNAL            1
#define ACCESS_ROMCS               2
#define ACCESS_SMRAM               4
#define ACCESS_CACHE               8
#define ACCESS_DISABLED            16

#define ACCESS_X_INTERNAL          1
#define ACCESS_X_ROMCS             2
#define ACCESS_X_SMRAM             4
#define ACCESS_X_CACHE             8
#define ACCESS_X_DISABLED          16
#define ACCESS_W_INTERNAL          32
#define ACCESS_W_ROMCS             64
#define ACCESS_W_SMRAM             128
#define ACCESS_W_CACHE             256
#define ACCESS_W_DISABLED          512
#define ACCESS_R_INTERNAL          1024
#define ACCESS_R_ROMCS             2048
#define ACCESS_R_SMRAM             4096
#define ACCESS_R_CACHE             8192
#define ACCESS_R_DISABLED          16384

#define ACCESS_EXECUTE             0
#define ACCESS_READ                1
#define ACCESS_WRITE               2

#define ACCESS_SMRAM_OFF           0
#define ACCESS_SMRAM_X             1
#define ACCESS_SMRAM_W             2
#define ACCESS_SMRAM_WX            3
#define ACCESS_SMRAM_R             4
#define ACCESS_SMRAM_RX            5
#define ACCESS_SMRAM_RW            6
#define ACCESS_SMRAM_RWX           7

/* Conversion #define's - we need these to seamlessly convert the old mem_set_mem_state() calls to
   the new stuff in order to make this a drop in replacement.

   Read here includes execute access since the old code also used read access for execute access,
   with some exceptions. */

#define MEM_READ_DISABLED (ACCESS_X_DISABLED | ACCESS_R_DISABLED)
#define MEM_READ_INTERNAL (ACCESS_X_INTERNAL | ACCESS_R_INTERNAL)
#define MEM_READ_EXTERNAL 0
/* These two are going to be identical - on real hardware, chips that don't care about ROMCS#,
   are not magically disabled. */
#define MEM_READ_ROMCS  (ACCESS_X_ROMCS | ACCESS_R_ROMCS)
#define MEM_READ_EXTANY MEM_READ_ROMCS
/* Internal execute access, external read access. */
#define MEM_READ_EXTERNAL_EX 0
#define MEM_READ_SMRAM       (ACCESS_X_SMRAM | ACCESS_R_SMRAM)
#define MEM_READ_CACHE       (ACCESS_X_CACHE | ACCESS_R_CACHE)
#define MEM_READ_SMRAM_EX    (ACCESS_X_SMRAM)
#define MEM_EXEC_SMRAM       MEM_READ_SMRAM_EX
#define MEM_READ_SMRAM_2     (ACCESS_R_SMRAM)
/* Theese two are going to be identical. */
#define MEM_READ_DISABLED_EX MEM_READ_DISABLED
#define MEM_READ_MASK        0x7c1f

#define MEM_WRITE_DISABLED   (ACCESS_W_DISABLED)
#define MEM_WRITE_INTERNAL   (ACCESS_W_INTERNAL)
#define MEM_WRITE_EXTERNAL   0
/* These two are going to be identical - on real hardware, chips that don't care about ROMCS#,
   are not magically disabled. */
#define MEM_WRITE_ROMCS  (ACCESS_W_ROMCS)
#define MEM_WRITE_EXTANY (ACCESS_W_ROMCS)
#define MEM_WRITE_SMRAM  (ACCESS_W_SMRAM)
#define MEM_WRITE_CACHE  (ACCESS_W_CACHE)
/* Theese two are going to be identical. */
#define MEM_WRITE_DISABLED_EX MEM_READ_DISABLED
#define MEM_WRITE_MASK        0x03e0

#define MEM_MAPPING_EXTERNAL  1 /* On external bus (ISA/PCI). */
#define MEM_MAPPING_INTERNAL  2 /* On internal bus (RAM). */
#define MEM_MAPPING_ROM_WS    4 /* Executing from ROM may involve additional wait states. */
#define MEM_MAPPING_IS_ROM    8 /* Responds to ROMCS#. */
#define MEM_MAPPING_ROM       (MEM_MAPPING_ROM_WS | MEM_MAPPING_IS_ROM)
#define MEM_MAPPING_ROMCS     16 /* If it responds to ROMCS#, it requires ROMCS# asserted. */
#define MEM_MAPPING_SMRAM     32 /* On internal bus (RAM) but SMRAM. */
#define MEM_MAPPING_CACHE     64 /* Cache or MTRR - please avoid such mappings unless \
                                    stricly necessary (eg. for CoreBoot). */
#define MEM_MAPPING_CACHE_ONLY 128 /* Lines held in the processor's cache: seen only where
                                     the CPU's access state has ACCESS_CACHE, and never
                                     by the bus (mem_set_cache_access). */
#define MEM_MAPPING_CPU_ONLY  256 /* The processor's own: seen by its accesses and never
                                     by a bus master's (mem_*_phys). */
#define MEM_MAPPING_NO_CODEGEN 512 /* Code in it is interpreted: writes to its memory are
                                      not tracked at its own address. */

/* #define's for memory granularity, currently 4k, less does
   not work because of internal 4k pages. */
#define MEM_GRANULARITY_BITS   12
#define MEM_GRANULARITY_SIZE   (1 << MEM_GRANULARITY_BITS)
#define MEM_GRANULARITY_HBOUND (MEM_GRANULARITY_SIZE - 2)
#define MEM_GRANULARITY_QBOUND (MEM_GRANULARITY_SIZE - 4)
#define MEM_GRANULARITY_MASK   (MEM_GRANULARITY_SIZE - 1)
#define MEM_GRANULARITY_HMASK  ((1 << (MEM_GRANULARITY_BITS - 1)) - 1)
#define MEM_GRANULARITY_QMASK  ((1 << (MEM_GRANULARITY_BITS - 2)) - 1)
#define MEM_GRANULARITY_PMASK  ((1 << (MEM_GRANULARITY_BITS - 3)) - 1)
#define MEM_MAPPINGS_NO        ((0x100000 >> MEM_GRANULARITY_BITS) << 12)
#define MEM_GRANULARITY_PAGE   (MEM_GRANULARITY_MASK & ~0xfff)
#define MEM_GRANULARITY_BASE   (~MEM_GRANULARITY_MASK)

/* Compatibility #defines. */
#define mem_set_state(smm, mode, base, size, access) \
    mem_set_access((smm ? ACCESS_SMM : ACCESS_NORMAL), mode, base, size, access)
#define mem_set_mem_state_common(smm, base, size, access) \
    mem_set_access((smm ? ACCESS_SMM : ACCESS_NORMAL), 0, base, size, access)
#define mem_set_mem_state(base, size, access) \
    mem_set_access(ACCESS_NORMAL, 0, base, size, access)
#define mem_set_mem_state_smm(base, size, access) \
    mem_set_access(ACCESS_SMM, 0, base, size, access)
#define mem_set_mem_state_both(base, size, access) \
    mem_set_access(ACCESS_ALL, 0, base, size, access)
#define mem_set_mem_state_cpu_both(base, size, access) \
    mem_set_access(ACCESS_CPU_BOTH, 0, base, size, access)
#define mem_set_mem_state_bus_both(base, size, access) \
    mem_set_access(ACCESS_BUS_BOTH, 0, base, size, access)
#define mem_set_mem_state_smram(smm, base, size, is_smram) \
    mem_set_access((smm ? ACCESS_SMM : ACCESS_NORMAL), 1, base, size, is_smram)
#define mem_set_mem_state_smram_ex(smm, base, size, is_smram) \
    mem_set_access((smm ? ACCESS_SMM : ACCESS_NORMAL), 2, base, size, is_smram)
#define mem_set_access_smram_cpu(smm, base, size, is_smram) \
    mem_set_access((smm ? ACCESS_CPU_SMM : ACCESS_CPU), 1, base, size, is_smram)
#define mem_set_access_smram_bus(smm, base, size, is_smram) \
    mem_set_access((smm ? ACCESS_BUS_SMM : ACCESS_BUS), 1, base, size, is_smram)

typedef struct state_t {
    uint16_t x : 5;
    uint16_t w : 5;
    uint16_t r : 5;
    uint16_t pad : 1;
} state_t;

typedef union mem_state_t {
    uint16_t vals[4];
    state_t  states[4];
} mem_state_t;

typedef struct _mem_mapping_ {
    struct _mem_mapping_ *prev;
    struct _mem_mapping_ *next;

    int enable;

    uint32_t base;
    uint32_t size;

    uint32_t base_ignore;
    uint32_t mask;

    uint8_t (*read_b)(uint32_t addr, void *priv);
    uint16_t (*read_w)(uint32_t addr, void *priv);
    uint32_t (*read_l)(uint32_t addr, void *priv);
    void (*write_b)(uint32_t addr, uint8_t val, void *priv);
    void (*write_w)(uint32_t addr, uint16_t val, void *priv);
    void (*write_l)(uint32_t addr, uint32_t val, void *priv);

    uint8_t *exec;

    uint32_t flags;

    /* There is never a needed to pass a pointer to the mapping itself, it is much preferable to
       prepare a structure with the requires data (usually, the base address and mask) instead. */
    void *priv; /* backpointer to device */

    /* Optional: n dword writes at addr, addr + 4, ... of the values at src, in that order, in one
       call. It must do exactly what n calls of write_l would do, and return how many of them it
       did (a prefix, 0 to n); the caller does the rest one by one. It takes only addresses whose
       write_l leaves the CPU state, the cycle count, the lookup tables and the mappings alone and
       raises no SMI, interrupt or abort; for any other it returns 0. Set with
       mem_mapping_set_write_l_run(); setting the mapping or its handlers clears it. */
    uint32_t (*write_l_run)(uint32_t addr, const uint32_t *src, uint32_t n, void *priv);
} mem_mapping_t;

/* For the memory viewer, on a video card's memory: where the byte the
   processor would read at addr is in the card's memory, found without the
   read handler's side effects (latches, wait states, blitter data); NULL
   where no such byte is. priv is the mapping's. write: the viewer will
   write the byte, so the card redraws it. */
typedef uint8_t *(*mem_debug_ptr_t)(uint32_t addr, int write, void *priv);

extern uint64_t *byte_dirty_mask;
extern uint64_t *byte_code_present_mask;

#    define PAGE_BYTE_MASK_SHIFT       6
#    define PAGE_BYTE_MASK_OFFSET_MASK 63
#    define PAGE_BYTE_MASK_MASK        63

#    define EVICT_NOT_IN_LIST          ((uint32_t) -1)
typedef struct page_t {
    void (*write_b)(uint32_t addr, uint8_t val, struct page_t *page);
    void (*write_w)(uint32_t addr, uint16_t val, struct page_t *page);
    void (*write_l)(uint32_t addr, uint32_t val, struct page_t *page);

    uint8_t *mem;

    /*The chunks of store_fast_mask whose bytes are all dirty: any store there
      changes no mask. Right after mem, so both load as a pair.*/
    uint64_t store_full_mask;

    /*Chunks that hold no code and whose dirty bit is set, of a page that owns
      its byte masks: a store there whose bytes are already dirty changes no
      mask. Cleared whenever a chunk gets code or the dirty bits are cleared.*/
    uint64_t store_fast_mask;

    uint32_t block, block_2;

    /*Head of codeblock tree associated with this page*/
    uint32_t head;

    uint64_t code_present_mask;
    uint64_t dirty_mask;

    uint32_t evict_prev;
    uint32_t evict_next;

    /*byte_dirty_mask and byte_code_present_mask are this page's own, not
      those of another page it aliases*/
    uint8_t byte_masks_own;

    uint64_t *byte_dirty_mask;
    uint64_t *byte_code_present_mask;
} page_t;

extern uint32_t purgable_page_list_head;
__attribute__((always_inline)) static inline int
page_in_evict_list(page_t *page)
{
    return (page->evict_prev != EVICT_NOT_IN_LIST);
}
void page_remove_from_evict_list(page_t *page);
void page_add_to_evict_list(page_t *page);

extern uint8_t *ram;
extern uint32_t rammask;

extern uint8_t *rom;
extern uint32_t biosmask;
extern uint32_t biosaddr;

#define MEM_READLOOKUP2_SIZE  2097152
#define MEM_WRITELOOKUP2_SIZE 1048576
#define MEM_PAGE_LOOKUP_SIZE  1048576
#define MEM_READLOOKUP_SIZE   512
#define MEM_WRITELOOKUP_SIZE  256

struct cpu_mmu_t;
struct x86_cpu_t;

extern uint32_t   ram_mapped_addr[64];
extern uint8_t    page_ff[4096];

extern mem_mapping_t ram_low_mapping;
extern mem_mapping_t ram_mid_mapping;
extern mem_mapping_t ram_remapped_mapping;
extern mem_mapping_t ram_high_mapping;
extern mem_mapping_t bios_mapping;
extern mem_mapping_t bios_high_mapping;

extern page_t  *pages;

/* Per-CPU lookup tables and MMU state (redirected through cpu_cur). */
#define readlookup2      (cpu_cur->_readlookup2)
#define writelookup2     (cpu_cur->_writelookup2)
#define page_lookup      (cpu_cur->_page_lookup)
#define readlookup_flags (cpu_cur->_readlookup_flags)
#define mem_logical_addr (cpu_cur->_mem_logical_addr)
#define mmut_hit_r       (cpu_cur->_mmut_hit_r)
#define mmut_hit_r2      (cpu_cur->_mmut_hit_r2)
#define mmut_hit_w       (cpu_cur->_mmut_hit_w)
#define mmut_hit_r_page  (cpu_cur->_mmut_hit_r_page)
#define mmut_hit_r2_page (cpu_cur->_mmut_hit_r2_page)
#define mmut_hit_w_page  (cpu_cur->_mmut_hit_w_page)
#define mem_held_num     (cpu_cur->_mem_held_num)
#define get_phys_virt    (cpu_cur->_get_phys_virt)
#define get_phys_phys    (cpu_cur->_get_phys_phys)
#define high_page        (cpu_cur->_high_page)
#define cpu_read_type    (cpu_cur->_read_type)
#define pae_pdpte        (cpu_cur->_pae_pdpte)
#define pccache          (cpu_cur->_pccache)
#define pccache2         (cpu_cur->_pccache2)
#define cpu_fetch_device (cpu_cur->_fetch_device)
#define mem_a20_reset_line       (cpu_cur->_ctrl._mem_a20_reset_line)
#define mem_a20_reset_line_fetch (cpu_cur->_ctrl._mem_a20_reset_line_fetch)

/* The entries of readlookup2 (its first half) and writelookup2, without those
   of the first LOOKUP_HI_FIRST pages: for the compiled accesses that make
   their limit test on the slow path only (CPU_STATUS_NOTWIDE0DS). */
#if defined(USE_DYNAREC) && (defined(__aarch64__) || defined(_M_ARM64) || defined(__amd64__) || defined(_M_X64) || defined(__loongarch_lp64))
#    define LOOKUP_HI_FIRST 16
#    define readlookup2_hi  (cpu_cur->_readlookup2_hi)
#    define writelookup2_hi (cpu_cur->_writelookup2_hi)
extern void mem_lookup_hi_start(void);
#endif

/* What a translate step that walked nothing (its page was in a lookup table,
   or held) leaves as the operand's first walked address, with paging on. The
   _no_mmut accesses walk then, if the entry is gone by the access. A walked
   address equal to it costs a second walk with the same result. */
#define MMUT_UNWALKED 0xffffffff

/* The lookup entries held out of the tables while the CPU is in ring 3
   (mem.c): how many, what the tables would hold for an access they are held
   for, and their move into the tables; whether a write to the page would
   look at an entry held, with nothing moved. */
extern int       mem_held_write_listed(uint32_t page);
extern uintptr_t mem_held_read(uint32_t addr);
extern page_t   *mem_held_write_page(uint32_t page);
extern void      mem_held_promote(void);

extern struct cpu_mmu_t *cpu_mmu_alloc(void);
extern void              cpu_mmu_free(struct cpu_mmu_t *mmu);
extern void              cpu_mmu_bind(struct x86_cpu_t *cpu, struct cpu_mmu_t *mmu);
extern void              cpu_mmu_init_bsp(void);
extern void              resetreadlookup_cpu(struct x86_cpu_t *cpu);

/* The access functions for a segment base of FFFFFFFFh (386_common.h). */
extern uint8_t  readmembl_nh(uint32_t addr);
extern uint16_t readmemwl_nh(uint32_t addr);
extern uint32_t readmemll_nh(uint32_t addr);
extern uint64_t readmemql_nh(uint32_t addr);
extern uint8_t  readmembl_no_mmut_nh(uint32_t addr, uint32_t a64);
extern uint16_t readmemwl_no_mmut_nh(uint32_t addr, uint32_t *a64);
extern uint32_t readmemll_no_mmut_nh(uint32_t addr, uint32_t *a64);
extern void     writemembl_nh(uint32_t addr, uint8_t val);
extern void     writememwl_nh(uint32_t addr, uint16_t val);
extern void     writememll_nh(uint32_t addr, uint32_t val);
extern void     writememql_nh(uint32_t addr, uint64_t val);
extern void     writemembl_no_mmut_nh(uint32_t addr, uint32_t a64, uint8_t val);
extern void     writememwl_no_mmut_nh(uint32_t addr, uint32_t *a64, uint16_t val);
extern void     writememll_no_mmut_nh(uint32_t addr, uint32_t *a64, uint32_t val);
extern void     do_mmutranslate_nh(uint32_t addr, uint32_t *a64, int num, int write);
extern void     do_mmutranslate_set2(uint32_t addr, uint32_t *a64, int num, int write);

/* For a caller that would have used an operand pointer (fetch_ea's eal_r
   and eal_w, the recompiler's routines with that rule) had the lookup
   entry been there; _eam: past page offset FFCh the memory macro's rule. */
extern uint8_t  readmembl_eam(uint32_t addr);
extern uint16_t readmemwl_eam(uint32_t addr);
extern uint32_t readmemll_eam(uint32_t addr);
extern void     writemembl_eam(uint32_t addr, uint8_t val);
extern void     writememwl_eam(uint32_t addr, uint16_t val);
extern void     writememll_eam(uint32_t addr, uint32_t val);

/* page_lookup, or what an entry held would have put there. */
#ifdef EMU_CPU_TABLE_H
static __inline page_t *
mem_page_lookup(uint32_t page)
{
    page_t *p = page_lookup[page];

    if (!p && mem_held_num)
        p = mem_held_write_page(page);
    return p;
}
#endif

/* Whether p and ptr, the page_lookup and writelookup2 of linear page virt, are
   the direct entry of a page written over (page_written_over(), mem.c). */
static __inline int
mem_entry_written_over(const page_t *p, uintptr_t ptr, uint32_t virt)
{
    return (p != NULL) && (ptr == ((uintptr_t) p->mem - ((uintptr_t) virt << 12)));
}

/* After every change of CPL that can take the CPU out of ring 3. */
#define mem_held_release()                   \
    do {                                     \
        if (mem_held_num && (CPL != 3))      \
            mem_held_promote();              \
    } while (0)

/* Called from any thread after a change to something the block link routines
   read about the block they link to (codegen_link.h). */
#if defined(USE_DYNAREC) && !defined(USE_GDBSTUB) && (defined(__aarch64__) || defined(_M_ARM64) || defined(__amd64__) || defined(_M_X64) || defined(__loongarch_lp64))
extern void codegen_link_epoch_move(void);
extern void codegen_link_epoch_wrap(void);

#    ifdef EMU_CPU_H
/* The same where only the CPU thread comes. */
static __inline void
codegen_link_epoch_move_cpu(void)
{
    if (!++cpu_state.link_epoch)
        codegen_link_epoch_wrap();
}
#    endif
#else
#    define codegen_link_epoch_move()     ((void) 0)
#    define codegen_link_epoch_move_cpu() ((void) 0)
#endif

extern int shadowbios;
extern int shadowbios_write;

extern int memspeed[11];

extern uint8_t *_mem_exec[MEM_MAPPINGS_NO];
/* readlookup_flags[] bits (mem.c). */
#define READLOOKUP_FETCH 0x01
#define READLOOKUP_MOVED 0x02

extern uint32_t pages_sz; /* #pages in table */

extern int mem_a20_state;
extern int mem_a20_alt;
extern int mem_a20_chipset;
extern int mem_a20_key;
extern int mem_a20_inhibit;
extern void (*mem_a20_trap)(int state, void *priv);
extern void  *mem_a20_trap_priv;
extern int    mem_a20_gate;

extern int is_compare;

extern uint8_t  read_mem_b(uint32_t addr);
extern uint16_t read_mem_w(uint32_t addr);
extern void     write_mem_b(uint32_t addr, uint8_t val);
extern void     write_mem_w(uint32_t addr, uint16_t val);

extern uint8_t  readmembl(uint32_t addr);
extern void     writemembl(uint32_t addr, uint8_t val);
extern uint16_t readmemwl(uint32_t addr);
extern void     writememwl(uint32_t addr, uint16_t val);
extern uint32_t readmemll(uint32_t addr);
extern void     writememll(uint32_t addr, uint32_t val);
extern uint64_t readmemql(uint32_t addr);
extern void     writememql(uint32_t addr, uint64_t val);

extern uint8_t  readmembl_no_mmut(uint32_t addr, uint32_t a64);
extern void     writemembl_no_mmut(uint32_t addr, uint32_t a64, uint8_t val);
extern uint16_t readmemwl_no_mmut(uint32_t addr, uint32_t *a64);
extern void     writememwl_no_mmut(uint32_t addr, uint32_t *a64, uint16_t val);
extern uint32_t readmemll_no_mmut(uint32_t addr, uint32_t *a64);
extern void     writememll_no_mmut(uint32_t addr, uint32_t *a64, uint32_t val);

extern void do_mmutranslate(uint32_t addr, uint32_t *a64, int num, int write);

/* The page table entries a page is translated by, for a string instruction
   that stays in the page (mem_walk_keep()). */
typedef struct mem_walk_t {
    const uint32_t *pde_ptr;
    const uint32_t *pte_ptr;
    uint32_t        pde;
    uint32_t        pte;
    uint32_t        gen; /* mem_mapping_gen */
} mem_walk_t;

extern int  mem_walk_keep(mem_walk_t *w, uint32_t addr, int write);
extern int  mem_walk_holds(const mem_walk_t *w);
extern void mem_walk_again(const mem_walk_t *w, uint32_t addr, uint32_t *a64);

extern uint8_t  readmembl_2386(uint32_t addr);
extern void     writemembl_2386(uint32_t addr, uint8_t val);
extern uint16_t readmemwl_2386(uint32_t addr);
extern void     writememwl_2386(uint32_t addr, uint16_t val);
extern uint32_t readmemll_2386(uint32_t addr);
extern void     writememll_2386(uint32_t addr, uint32_t val);
extern uint64_t readmemql_2386(uint32_t addr);
extern void     writememql_2386(uint32_t addr, uint64_t val);

extern uint8_t  readmembl_no_mmut_2386(uint32_t addr, uint32_t a64);
extern void     writemembl_no_mmut_2386(uint32_t addr, uint32_t a64, uint8_t val);
extern uint16_t readmemwl_no_mmut_2386(uint32_t addr, uint32_t *a64);
extern void     writememwl_no_mmut_2386(uint32_t addr, uint32_t *a64, uint16_t val);
extern uint32_t readmemll_no_mmut_2386(uint32_t addr, uint32_t *a64);
extern void     writememll_no_mmut_2386(uint32_t addr, uint32_t *a64, uint32_t val);

extern void     do_mmutranslate_2386(uint32_t addr, uint32_t *a64, int num, int write);

extern uint32_t mem_readl_map(uint32_t addr);
extern void     mem_writel_map(uint32_t addr, uint32_t val);

extern uint8_t *getpccache(uint32_t a);
extern uint64_t mmutranslatereal(uint32_t addr, int rw);
extern uint32_t mmutranslatereal32(uint32_t addr, int rw);
extern void     addreadlookup(uint32_t virt, uint32_t phys);
extern void     addreadlookup_remapped(uint32_t virt, uint32_t phys, uint32_t ram_addr);
extern uint64_t mem_fetch_lookup(uint32_t addr);
extern void     mem_fetch_walked(uint32_t addr, uint64_t phys);
extern void     addreadlookup_quiet(uint32_t virt, uint32_t phys, uint32_t ram_addr);
extern void     mmu_walk_forget(void);
extern void     addwritelookup(uint32_t virt, uint32_t phys);
extern void     addwritelookup_remapped(uint32_t virt, uint32_t phys, uint32_t ram_addr);

extern void mem_mapping_set(mem_mapping_t *,
                            uint32_t base,
                            uint32_t size,
                            uint8_t (*read_b)(uint32_t addr, void *priv),
                            uint16_t (*read_w)(uint32_t addr, void *priv),
                            uint32_t (*read_l)(uint32_t addr, void *priv),
                            void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                            void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                            void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                            uint8_t *exec,
                            uint32_t flags,
                            void    *priv);
extern void mem_mapping_add(mem_mapping_t *,
                            uint32_t base,
                            uint32_t size,
                            uint8_t (*read_b)(uint32_t addr, void *priv),
                            uint16_t (*read_w)(uint32_t addr, void *priv),
                            uint32_t (*read_l)(uint32_t addr, void *priv),
                            void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                            void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                            void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                            uint8_t *exec,
                            uint32_t flags,
                            void    *priv);

extern void mem_mapping_set_handler(mem_mapping_t *,
                                    uint8_t (*read_b)(uint32_t addr, void *priv),
                                    uint16_t (*read_w)(uint32_t addr, void *priv),
                                    uint32_t (*read_l)(uint32_t addr, void *priv),
                                    void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                                    void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                                    void (*write_l)(uint32_t addr, uint32_t val, void *priv));

extern void mem_mapping_set_write_handler(mem_mapping_t *,
                                          void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                                          void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                                          void (*write_l)(uint32_t addr, uint32_t val, void *priv));

extern void mem_mapping_set_p(mem_mapping_t *, void *priv);

extern void mem_mapping_set_write_l_run(mem_mapping_t *,
                                        uint32_t (*write_l_run)(uint32_t addr, const uint32_t *src, uint32_t n, void *priv));
/* Let the memory viewer at the video memory behind any mapping whose byte
   read handler is read_b, through debug_ptr; and write it where the write
   handler is write_b. Cards register their handlers once, at init. */
extern void            mem_debug_add(uint8_t (*read_b)(uint32_t addr, void *priv),
                                     void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                                     mem_debug_ptr_t debug_ptr);
/* The debug_ptr for the mapping's handlers as they are now, or NULL. */
extern mem_debug_ptr_t mem_debug_find(const mem_mapping_t *map, int write);

extern void mem_mapping_set_addr(mem_mapping_t *,
                                 uint32_t base, uint32_t size);
extern void mem_mapping_set_base_ignore(mem_mapping_t *, uint32_t base_ignore);
extern void mem_mapping_set_exec(mem_mapping_t *, uint8_t *exec);
extern void mem_mapping_set_mask(mem_mapping_t *, uint32_t mask);
extern void mem_mapping_disable(mem_mapping_t *);
extern void mem_mapping_enable(mem_mapping_t *);
extern void mem_mapping_recalc(uint64_t base, uint64_t size, uint32_t base_ignore);
extern void mem_mapping_lock(void);
extern void mem_mapping_unlock(void);

extern void mem_set_wp(uint64_t base, uint64_t size, uint8_t flags, uint8_t wp);
extern void mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access);
extern void mem_set_cache_access(uint32_t base, uint32_t size, int cached);
extern int  mem_bus_unbacked(uint32_t base, uint32_t size);

extern const uint8_t *mem_phys_ptr(uint32_t addr, uint32_t len);
extern const mem_mapping_t *mem_read_mapping_at(uint32_t addr);
#ifndef __cplusplus
/* C11's _Atomic is not C++'s std::atomic; no C++ source reads it. */
extern _Atomic uint32_t mem_mapping_gen;
#endif
extern size_t         mem_ram_size(void);

extern uint8_t  mem_readb_phys(uint32_t addr);
extern uint16_t mem_readw_phys(uint32_t addr);
extern uint32_t mem_readl_phys(uint32_t addr);
extern void     mem_read_phys(void *dest, uint32_t addr, int tranfer_size);
extern uint32_t mem_read_phys_block(void *dest, uint32_t addr, uint32_t len);
extern void     mem_writeb_phys(uint32_t addr, uint8_t val);
extern void     mem_writew_phys(uint32_t addr, uint16_t val);
extern void     mem_writel_phys(uint32_t addr, uint32_t val);
extern void     mem_write_phys(void *src, uint32_t addr, int tranfer_size);

/* Views of memory for mem_view_read() and mem_view_write(). */
#define MEM_VIEW_BUS        0 /* DMA and bus masters, as mem_readb_phys() */
#define MEM_VIEW_CPU        1 /* the processor, in or out of SMM as it is now */
#define MEM_VIEW_CPU_NORMAL 2 /* the processor outside SMM */
#define MEM_VIEW_CPU_SMM    3 /* the processor in SMM */

extern uint32_t mem_view_read(int view, uint32_t addr, int width);
extern void     mem_view_write(int view, uint32_t addr, uint32_t val, int width);
extern uint32_t mem_write_phys_block(const void *src, uint32_t addr, uint32_t len);

extern uint8_t  mem_read_ram(uint32_t addr, void *priv);
extern uint16_t mem_read_ramw(uint32_t addr, void *priv);
extern uint32_t mem_read_raml(uint32_t addr, void *priv);
extern void     mem_write_ram(uint32_t addr, uint8_t val, void *priv);
extern void     mem_write_ramw(uint32_t addr, uint16_t val, void *priv);
extern void     mem_write_raml(uint32_t addr, uint32_t val, void *priv);

extern int mem_addr_is_ram(uint32_t addr);

extern uint64_t mmutranslate_noabrt(uint32_t addr, int rw);

extern void mem_invalidate_range(uint32_t start_addr, uint32_t end_addr);
extern int  mem_phys_has_code(uint32_t addr, uint32_t len);
extern void mem_phys_written(uint32_t addr, uint32_t len);
extern void mem_set_page_byte_masks(page_t *page, uint32_t mask_page);
extern void mem_set_ram_alias(uint32_t base, uint32_t ram_addr, uint32_t size, int set);

extern void mem_write_ramb_page(uint32_t addr, uint8_t val, page_t *page);
extern void mem_write_ramw_page(uint32_t addr, uint16_t val, page_t *page);
extern void mem_write_raml_page(uint32_t addr, uint32_t val, page_t *page);
extern void mem_flush_write_page(uint32_t addr, uint32_t virt);
extern void mem_track_writes(const page_t *page);

extern void mem_reset_page_blocks(void);

extern void flushmmucache(void);
extern void flushmmucache_all(void);
extern void flushmmucache_write_all(void);
extern void resetreadlookup_cpu(struct x86_cpu_t *cpu);
extern int      pae_check_load(uint32_t cr3_val);
extern void     pae_load_pdptes(void);
extern void flushmmucache_write(void);
extern void flushmmucache_pc(void);
extern void flushmmucache_nopc(void);
extern void flushmmucache_ring3(void);

extern void mem_debug_check_addr(uint32_t addr, int write);

extern void mem_a20_init(void);
extern void mem_a20_recalc(void);
extern void mem_a20_reset_vector_bypass_once(void);
extern void mem_a20_reset_line_arm(int open);

extern void mem_init(void);
extern void mem_close(void);
extern void mem_zero(void);
extern void mem_reset(void);
extern void mem_remap_top_ex(int kb, uint32_t start);
extern void mem_remap_top_ex_nomid(int kb, uint32_t start);
extern void mem_remap_top(int kb);
/* Permit remapping above 16 MiB on CPUs with a 32-bit address bus. */
extern void mem_remap_top_extended(int kb);
extern void mem_remap_top_nomid(int kb);

extern void pcjr_waitstates(void *);

extern mem_mapping_t *read_mapping[MEM_MAPPINGS_NO];
extern mem_mapping_t *write_mapping[MEM_MAPPINGS_NO];

/* Where ram[] holds the RAM at bus address addr, for one mem_addr_is_ram()
   accepts: the remapped top of memory is stored elsewhere. */
static __inline uint32_t
mem_ram_addr(uint32_t addr)
{
    const uint8_t *exec = _mem_exec[addr >> MEM_GRANULARITY_BITS];

    if (exec == NULL)
        return addr;

    return (uint32_t) ((uintptr_t) exec - (uintptr_t) ram) | (addr & (MEM_GRANULARITY_SIZE - 1));
}

#ifdef EMU_CPU_H
static __inline uint32_t
get_phys(uint32_t addr)
{
    uint64_t  pa64;
    uintptr_t held;

    /*A page-unaligned get_phys_phys is codegen_flush()'s tag: no entry*/
    if (!((addr ^ get_phys_virt) & ~0xfff) && !(get_phys_phys & 0xfff))
        return get_phys_phys | (addr & 0xfff);

    get_phys_virt = addr;

    if (!(cr0 >> 31)) {
        get_phys_phys = (addr & rammask) & ~0xfff;
        return addr & rammask;
    }

    if ((((int) (readlookup2[addr >> 12])) != -1) && !(readlookup_flags[addr >> 12] & READLOOKUP_MOVED))
        get_phys_phys = ((uintptr_t) readlookup2[addr >> 12] + (addr & ~0xfff)) - (uintptr_t) ram;
    else if (mem_held_num && !(readlookup_flags[addr >> 12] & READLOOKUP_MOVED) && ((held = mem_held_read(addr)) != (uintptr_t) -1))
        get_phys_phys = (held + (addr & ~0xfff)) - (uintptr_t) ram;
    else {
        pa64 = mmutranslatereal(addr, 0);
        if (pa64 > 0xffffffffULL)
            get_phys_phys = 0xffffffff;
        else
            get_phys_phys = (uint32_t) pa64;
        get_phys_phys = (get_phys_phys & rammask) & ~0xfff;
        if (!cpu_state.abrt && mem_addr_is_ram(get_phys_phys))
            addreadlookup_remapped(get_phys_virt, get_phys_phys, mem_ram_addr(get_phys_phys));
    }

    return get_phys_phys | (addr & 0xfff);
}

static __inline uint32_t
get_phys_noabrt(uint32_t addr)
{
    uint64_t  phys_addr;
    uint32_t  phys_addr32;
    uintptr_t held;

    if (!(cr0 >> 31))
        return addr & rammask;

    if ((((int) (readlookup2[addr >> 12])) != -1) && !(readlookup_flags[addr >> 12] & READLOOKUP_MOVED))
        return ((uintptr_t) readlookup2[addr >> 12] + addr) - (uintptr_t) ram;
    if (mem_held_num && !(readlookup_flags[addr >> 12] & READLOOKUP_MOVED) && ((held = mem_held_read(addr)) != (uintptr_t) -1))
        return (held + addr) - (uintptr_t) ram;

    phys_addr   = mmutranslate_noabrt(addr, 0);
    phys_addr32 = (uint32_t) phys_addr;
    if ((phys_addr != 0xffffffffffffffffULL) && (phys_addr <= 0xffffffffULL) && mem_addr_is_ram(phys_addr32 & rammask))
        addreadlookup_quiet(addr, phys_addr32 & rammask, mem_ram_addr(phys_addr32 & rammask));

    if (phys_addr > 0xffffffffULL)
        phys_addr32 = 0xffffffff;

    return phys_addr32;
}
#endif

/* The VGA window at A0000 while a write there does nothing but store its
   bytes, mark their 4 KB of video memory as changed and take its cycles:
   compiled code then does it without C. A byte at offset d goes to
   vram[d + 3 * (d & spread)]. set() fills it in at the second write in C, and
   vga_window_drop() ends it before anything that can change a card runs: a
   port access, a timer, a handler of another mapping. */
typedef struct vga_window_t {
    uint8_t             *vram;
    uint8_t             *changed;
    uint32_t             len;       /* 0 while writes go through C */
    uint32_t             seen;      /* writes in C since the last drop */
    uint32_t             spread;    /* bit 0 set: a word's bytes are 4 apart */
    uint32_t             frames;    /* for changed[] */
    int32_t              charge[3]; /* cycles of a byte, a word, a dword */
    int                  whole;     /* map has all of A0000-AFFFF */
    const mem_mapping_t *map;       /* the mapping last looked at */
    void               (*set)(const mem_mapping_t *map); /* svga_window_set() */
} vga_window_t;
extern vga_window_t vga_window;

static __inline void
vga_window_drop(void)
{
    vga_window.len  = 0;
    vga_window.seen = 0;
}

#endif /*EMU_MEM_H*/
