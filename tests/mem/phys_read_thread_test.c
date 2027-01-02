/* A physical read from a device thread must leave the CPU thread's memory
   state alone: the page walk it last recorded, the linear address of its
   current access, and its read lookup table. Device threads (a graphics
   card's command processor, say) read guest memory through mem_readl_phys()
   and mem_read_phys_block() while the CPU thread runs; that state belongs to
   the CPU thread alone. A physical read on the CPU thread still forgets the
   walk, since no walk describes it.
   What the CPU thread keeps of a page walk must not outlive a change of the
   page table or of the ring, and direct writes to the VGA window must end at
   an access to another card and at a flush. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

/* Include the implementation so the test reaches the file-scope state, while
   running the production paths. */
#include "../../src/mem/mem.c"

/* Stand-ins for what mem.c uses from the CPU, platform and machine code. */
__thread int is_cpu_thread;
cpu_state_t  cpu_state;
cpu_events_t cpu_events;
uint32_t     abrt_error;
uint32_t     addr64;
uint32_t     addr64a[8];
uint8_t      ccr1;
int          cpl_override;
int          cpl_override_wp_exempt;
int          cpu_16bitbus;
int          cpu_cyrix_alignment;
uint32_t     cpu_features;
int          cpu_iscyrix;
int          cpu_mem_prefetch_cycles;
int          cpu_pc98_hooks;
int          cpu_prefetch_cycles;
int          cpu_rom_prefetch_cycles;
int          cpu_use_exec;
uint32_t     cr2;
uint32_t     cr3;
uint32_t     cr4;
int          is286;
int          is386ex;
int          is486;
int          is6117;
int          is_cxsmm;
int          is_pcjr;
int          isibm486;
uint32_t     mem_size;
uintptr_t    mmut_hit_r;
uintptr_t    mmut_hit_r2;
uint32_t     mmut_hit_r2_page;
uint32_t     mmut_hit_r_page;
uintptr_t    mmut_hit_w;
uint32_t     mmut_hit_w_page;
uint32_t     old_rammask;
int          read_type;
int          timing_misaligned;
int          unmask_a20_in_smm;

const uint32_t *
agpgart_cpu_entry(const mem_mapping_t *map, uint32_t addr, _Atomic uint32_t **gen, uint32_t *val, uint32_t *ra)
{
    (void) map; (void) addr; (void) gen; (void) val; (void) ra;
    return NULL;
}
int agpgart_is_aperture(const mem_mapping_t *map) { (void) map; return 0; }
void cpu_car_reset(void) { }
void mem_debug_check_addr(uint32_t addr, int write) { (void) addr; (void) write; }
void pcjr_waitstates(void *priv) { (void) priv; }
void pclog(const char *fmt, ...) { (void) fmt; }
void
fatal(const char *fmt, ...)
{
    fprintf(stderr, "fatal: %s\n", fmt);
    exit(1);
}
void *
plat_mmap(size_t size, uint8_t executable, uint8_t *large)
{
    (void) executable;
    if (large)
        *large = 0;
    return calloc(1, size);
}
void plat_munmap(void *ptr, size_t size) { (void) size; free(ptr); }
int cpu_pc98_prefetch_cycles_impl(uint32_t addr) { (void) addr; return 0; }
mutex_t *thread_create_mutex(void) { return NULL; }
int thread_wait_mutex(mutex_t *mutex) { (void) mutex; return 1; }
int thread_release_mutex(mutex_t *mutex) { (void) mutex; return 1; }
uint32_t recomp_page;
int      codegen_in_recompile;
void codegen_flush(void) { }
void codegen_invalidate_page_masks(page_t *page) { (void) page; }
#ifndef codegen_link_epoch_move /* a macro on hosts without the recompiler */
void codegen_link_epoch_move(void) { }
void codegen_link_epoch_wrap(void) { }
#endif

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

#define RAM_BYTES   (64 * 1024)
#define EXEC_PAGE   0x1000u   /* RAM read straight from the exec bytes */
#define HANDLER_PAGE 0x2000u  /* RAM read through the handler: no exec bytes */
#define WALK_FRAME  0x00345000ULL
#define WALK_PREV   0x00678000ULL
#define CPU_LINEAR  0x80123000u

static mem_mapping_t exec_map;
static mem_mapping_t handler_map;

/* What the CPU thread holds in the middle of an access: a recorded walk and
   the linear address it is reading. */
static void
cpu_access_in_progress(void)
{
    mmu_walk_frame      = WALK_FRAME;
    mmu_walk_prev_frame = WALK_PREV;
    mem_logical_addr    = CPU_LINEAR;
}

static int
cpu_state_untouched(void)
{
    return (mmu_walk_frame == WALK_FRAME) && (mmu_walk_prev_frame == WALK_PREV) &&
           (mem_logical_addr == CPU_LINEAR) &&
           (readlookup2[CPU_LINEAR >> 12] == (uintptr_t) LOOKUP_INV);
}

static uint8_t  block_buf[16];
static uint32_t read_result;

static void *
device_read_block(void *arg)
{
    (void) arg;
    read_result = mem_read_phys_block(block_buf, EXEC_PAGE, sizeof(block_buf));
    return NULL;
}

static void *
device_readl(void *arg)
{
    read_result = mem_readl_phys((uint32_t) (uintptr_t) arg);
    return NULL;
}

static int
run_on_device_thread(void *(*fn)(void *), void *arg)
{
    pthread_t t;

    if (pthread_create(&t, NULL, fn, arg) != 0)
        return 0;
    return pthread_join(t, NULL) == 0;
}

static int
row(const char *name, int ok)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    return ok ? 0 : 1;
}

/* A machine with 640 KB of RAM and two cards, whose handlers note the access.
   A read gives the complement of the address. */
#define CARD_A 0x000a0000u /* the VGA window */
#define CARD_B 0x10000000u

static mem_mapping_t card_map[2];
static uint32_t      card_addr;
static uint32_t      card_val;
static int           card_size;
static int           window_left_open;

static uint32_t
card_access(uint32_t addr, uint32_t val, int size)
{
    card_addr = addr;
    card_val  = val;
    card_size = size;
    window_left_open |= (addr >= CARD_B) && vga_window.len;
    return val;
}
static uint8_t  card_read_b(uint32_t addr, UNUSED(void *priv)) { return card_access(addr, ~addr, 1); }
static uint16_t card_read_w(uint32_t addr, UNUSED(void *priv)) { return card_access(addr, ~addr, 2); }
static uint32_t card_read_l(uint32_t addr, UNUSED(void *priv)) { return card_access(addr, ~addr, 4); }
static void     card_write_b(uint32_t addr, uint8_t val, UNUSED(void *priv)) { card_access(addr, val, 1); }
static void     card_write_w(uint32_t addr, uint16_t val, UNUSED(void *priv)) { card_access(addr, val, 2); }
static void     card_write_l(uint32_t addr, uint32_t val, UNUSED(void *priv)) { card_access(addr, val, 4); }

static void
machine_setup(void)
{
    mem_size = 640;
    mem_reset();
    resetreadlookup();
    is486     = 1;
    rammask   = 0xffffffff;
    cachesize = 8; /* so few that entries make room for others */
    for (int i = 0; i < 2; i++)
        mem_mapping_add(&card_map[i], i ? CARD_B : CARD_A, 0x10000, card_read_b, card_read_w, card_read_l,
                        card_write_b, card_write_w, card_write_l, NULL, MEM_MAPPING_EXTERNAL, NULL);
}

/* An access as the CPU makes it (386_common.h): by the lookup table if it has
   the page, else by a call. Returns val, for a read with the low bytes read. */
static uint32_t
cpu_access(uint32_t addr, uint32_t val, int size, int write)
{
    const uintptr_t entry = write ? writelookup2[addr >> 12] : readlookup2[addr >> 12];

    if ((entry != (uintptr_t) LOOKUP_INV) && !(addr & (size - 1))) {
        if (write)
            memcpy((void *) (entry + addr), &val, size);
        else
            memcpy(&val, (void *) (entry + addr), size);
    } else if (!write)
        val = (size == 1) ? readmembl(addr) : (size == 2) ? readmemwl(addr) : readmemll(addr);
    else if (size == 1)
        writemembl(addr, val);
    else if (size == 2)
        writememwl(addr, val);
    else
        writememll(addr, val);
    return val;
}

static void
window_set(UNUSED(const mem_mapping_t *map))
{
    vga_window.len = 0x10000;
}

/* The second write to the VGA window opens it for direct writes. */
#define CHECK_ENDS_WINDOW(what) do { \
    writemembl(CARD_A, 1); \
    writemembl(CARD_A, 1); \
    CHECK(vga_window.len != 0); \
    what; \
    CHECK(vga_window.len == 0); \
} while (0)

static int
test_vga_window(void)
{
    vga_window.set = window_set;
    for (int size = 1; size <= 4; size <<= 1) {
        for (int offset = 0; offset < 2; offset++) {
            CHECK_ENDS_WINDOW(cpu_access(CARD_B + offset, 0, size, 0));
            CHECK_ENDS_WINDOW(cpu_access(CARD_B + offset, 0, size, 1));
        }
    }
    CHECK_ENDS_WINDOW(flushmmucache_write());
    CHECK_ENDS_WINDOW(mem_mapping_disable(&card_map[0]));
    mem_mapping_enable(&card_map[0]);
    CHECK(!window_left_open); /* it was closed before the other card ran */
    return 0;
}

#define PAGE_DIR   0x1000u
#define PAGE_TABLE 0x2000u
#define DATA       0x8000u     /* 8 pages of RAM */
#define ALIAS      0x80400000u /* maps the same pages as linear address 0 */
#define PAGES      20          /* some below 64 KB, some above */

static uint32_t
rnd(uint32_t n)
{
    static uint64_t seed = 0x86b0c5f6a5eed001ULL;

    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (uint32_t) (seed >> 32) % n;
}

static uint32_t
random_entry(void)
{
    static const uint32_t frames[4] = { DATA, DATA, CARD_A, CARD_B };
    static const uint32_t rights[4] = { 7, 7, 3, 5 }; /* all, all, supervisor, read only */
    const uint32_t        first     = frames[rnd(4)];
    const uint32_t        frame     = first + (rnd(8) << 12);

    return rnd(16) ? (frame | rights[rnd(4)]) : frame;
}

/* Random accesses to RAM and to the cards, checked against the page table,
   which changes now and then, as do the ring and CR0.WP, each time with the
   flush the CPU makes. */
static int
test_page_table_changes(void)
{
    uint32_t *dir    = (uint32_t *) &ram[PAGE_DIR];
    uint32_t *table  = (uint32_t *) &ram[PAGE_TABLE];
    int       cards  = 0;
    int       faults = 0;

    dir[0] = dir[ALIAS >> 22] = PAGE_TABLE | 7;
    for (int i = 0; i < PAGES; i++)
        table[i] = random_entry();
    cr3 = PAGE_DIR;
    cr0 = 0x80010001; /* PG, WP, PE */
    flushmmucache();
#ifdef LOOKUP_HI_FIRST
    mem_lookup_hi_start();
#endif

    for (int n = 0; n < 400000; n++) {
        const int      size  = 1 << rnd(3);
        const int      write = rnd(2);
        const int      page  = rnd(PAGES);
        const uint32_t base  = rnd(2) ? ALIAS : 0;
        const uint32_t addr  = base + (page << 12) + (rnd(0x1000 / size) * size);
        const uint32_t mask  = 0xffffffff >> (32 - (8 * size));
        uint32_t       val   = rnd(0xffffffff) & mask;
        uint32_t       phys;
        int            user;
        int            ok;

        if (!rnd(12)) {
            const int changed = rnd(PAGES);

            table[changed] = random_entry();
            if (rnd(2))
                flushmmucache();
            else
                flushmmucache_nopc();
        }
        if (!rnd(40)) { /* from ring 0 to 3 or back */
            cpu_state.seg_cs.access ^= 0x60;
            if (CPL == 3)
                flushmmucache_ring3();
            else
                mem_held_release();
        }
        if (!rnd(40)) { /* ring 0 may or may not write read only pages */
            cr0 ^= WP_FLAG;
            flushmmucache_write();
            mem_held_release();
        }
        cpl_override = !rnd(10); /* as for a descriptor table */
        user         = (CPL == 3) && !cpl_override;

        cpu_state.abrt = 0;
        card_size      = 0;
        val            = cpu_access(addr, val, size, write);

        phys = (table[page] & ~0xfff) + (addr & 0xfff);
        if (!(table[page] & 1) || (user && !(table[page] & 4)) ||
            (write && !(table[page] & 2) && (user || (cr0 & WP_FLAG)))) {
            ok = (cpu_state.abrt == ABRT_PF) && !card_size;
            faults++;
        } else {
            ok = !cpu_state.abrt && (!write || (table[page] & 0x40)); /* the dirty bit */
            if (phys < CARD_A)
                ok = ok && !card_size && !memcmp(&ram[phys], &val, size);
            else {
                ok = ok && (card_size == size) && (card_addr == phys) && ((card_val & mask) == val);
                cards++;
            }
        }
#ifdef LOOKUP_HI_FIRST
        /* The _hi tables hold the same, but nothing of the first 64 KB. */
        for (int i = 0; i < PAGES; i++) {
            const uint32_t high = (ALIAS >> 12) + i;

            ok = ok && (readlookup2_hi[high] == readlookup2[high]) && (writelookup2_hi[high] == writelookup2[high]) &&
                 (readlookup2_hi[i] == ((i < LOOKUP_HI_FIRST) ? (uintptr_t) LOOKUP_INV : readlookup2[i])) &&
                 (writelookup2_hi[i] == ((i < LOOKUP_HI_FIRST) ? (uintptr_t) LOOKUP_INV : writelookup2[i]));
        }
#endif
        if (!ok) {
            fprintf(stderr, "    access %d: %s of %d at %08x, page table entry %08x, CPL %d, CR0 %08x\n", n,
                    write ? "write" : "read", size, addr, table[page], CPL, cr0);
            return 1;
        }
    }
    CHECK((cards > 100000) && (faults > 20000));
    return 0;
}

int
main(void)
{
    const uint32_t exec_word    = 0x11223344;
    const uint32_t handler_word = 0x55667788;
    uint32_t       first_word;
    int            fails = 0;

    is_cpu_thread = 1;
    cpu_use_exec  = 1;
    ram           = calloc(1, RAM_BYTES);
    ram_size      = RAM_BYTES;
    CHECK(ram != NULL);
    memset(readlookup, 0xff, sizeof(readlookup));
    for (uint32_t i = 0; i < (sizeof(readlookup2) / sizeof(readlookup2[0])); i++)
        readlookup2[i] = (uintptr_t) LOOKUP_INV;
    memcpy(&ram[EXEC_PAGE], &exec_word, sizeof(exec_word));
    memcpy(&ram[HANDLER_PAGE], &handler_word, sizeof(handler_word));

    exec_map.base   = EXEC_PAGE;
    exec_map.size   = 0x1000;
    exec_map.mask   = 0xfff;
    exec_map.exec   = &ram[EXEC_PAGE];
    exec_map.read_l = mem_read_raml;
    exec_map.enable = 1;
    read_mapping_bus[EXEC_PAGE >> MEM_GRANULARITY_BITS] = &exec_map;

    handler_map.base   = HANDLER_PAGE;
    handler_map.size   = 0x1000;
    handler_map.mask   = 0xffffffff;
    handler_map.read_b = mem_read_ram;
    handler_map.read_w = mem_read_ramw;
    handler_map.read_l = mem_read_raml;
    handler_map.enable = 1;
    read_mapping_bus[HANDLER_PAGE >> MEM_GRANULARITY_BITS] = &handler_map;

    /* R1: a device-thread block read leaves the walk and the linear address. */
    cpu_access_in_progress();
    CHECK(run_on_device_thread(device_read_block, NULL));
    CHECK(read_result == sizeof(block_buf));
    memcpy(&first_word, block_buf, sizeof(first_word));
    CHECK(first_word == exec_word);
    if (row("R1 device-thread mem_read_phys_block keeps the CPU walk and linear address", cpu_state_untouched())) {
        fails++;
        fprintf(stderr, "    frame=%016llx prev=%016llx logical=%08x\n", (unsigned long long) mmu_walk_frame,
                (unsigned long long) mmu_walk_prev_frame, mem_logical_addr);
    }

    /* R2: the same for a single read that takes the exec bytes. */
    cpu_access_in_progress();
    CHECK(run_on_device_thread(device_readl, (void *) (uintptr_t) EXEC_PAGE));
    CHECK(read_result == exec_word);
    if (row("R2 device-thread mem_readl_phys keeps the CPU walk and linear address", cpu_state_untouched())) {
        fails++;
        fprintf(stderr, "    frame=%016llx prev=%016llx logical=%08x\n", (unsigned long long) mmu_walk_frame,
                (unsigned long long) mmu_walk_prev_frame, mem_logical_addr);
    }

    /* R3: a device-thread read through the RAM handler, while the CPU thread
       is reading linear CPU_LINEAR, adds no entry for that address to the
       CPU's read lookup table. */
    cpu_access_in_progress();
    CHECK(run_on_device_thread(device_readl, (void *) (uintptr_t) HANDLER_PAGE));
    CHECK(read_result == handler_word);
    if (row("R3 device-thread handler read adds no CPU read lookup entry",
            readlookup2[CPU_LINEAR >> 12] == (uintptr_t) LOOKUP_INV)) {
        fails++;
        fprintf(stderr, "    readlookup2[%05x]=%llx\n", CPU_LINEAR >> 12,
                (unsigned long long) readlookup2[CPU_LINEAR >> 12]);
    }
    readlookup2[CPU_LINEAR >> 12] = (uintptr_t) LOOKUP_INV;

    /* R4: on the CPU thread a physical read still forgets the walk. */
    cpu_access_in_progress();
    CHECK(mem_read_phys_block(block_buf, EXEC_PAGE, sizeof(block_buf)) == sizeof(block_buf));
    fails += row("R4 CPU-thread mem_read_phys_block forgets the walk and linear address",
                 (mmu_walk_frame == 0xffffffffffffffffULL) && (mmu_walk_prev_frame == 0xffffffffffffffffULL) &&
                 (mem_logical_addr == 0xffffffff));

    /* R5: the same with no exec bytes in use, where the block read copies
       nothing and the caller reads through the handlers: the walk is still
       forgotten first, so those handler reads add no entry from it. */
    cpu_use_exec = 0;
    cpu_access_in_progress();
    CHECK(mem_read_phys_block(block_buf, EXEC_PAGE, sizeof(block_buf)) == 0);
    fails += row("R5 CPU-thread mem_read_phys_block without exec bytes still forgets the walk and linear address",
                 (mmu_walk_frame == 0xffffffffffffffffULL) && (mmu_walk_prev_frame == 0xffffffffffffffffULL) &&
                 (mem_logical_addr == 0xffffffff));
    cpu_use_exec = 1;

    machine_setup();

    /* R6: the VGA window ends before anything that can change the card. */
    fails += row("R6 an access to another card or a flush ends direct VGA window writes", !test_vga_window());

    /* R7: the lookup tables and the kept translations agree with the page
       table. */
    fails += row("R7 no kept page walk outlives a page table or ring change", !test_page_table_changes());

    free(ram);
    return fails ? 1 : 0;
}
