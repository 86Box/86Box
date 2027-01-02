/* What a page fault tells the guest: the error code, CR2 and the Accessed
   bits, through the memory accesses of both interpreters and of the
   recompiler. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Included, as in phys_read_thread_test.c: the walks run without a machine. */
#include "../../src/mem/mem.c"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x86_flags.h"
#include "386_common.h"

/* CMPXCHG8B checks its pages itself; the test sets the address of the operand. */
#define fetch_ea_16(rmdat)
#define fetch_ea_32(rmdat)
#define ILLEGAL(fetchdat) 1
#define CLOCK_CYCLES(c)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "x86_ops_atomic.h"
#pragma GCC diagnostic pop

/* What mem.c and mmu_2386.c use from the CPU, platform and machine code. */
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
int          cpu_old_paging;
int          cpu_pc98_hooks;
int          cpu_prefetch_cycles;
int          cpu_rom_prefetch_cycles;
int          cpu_use_exec;
uint32_t     cr2;
uint32_t     cr3;
uint32_t     cr4;
uint32_t     dr[8];
uint32_t    *eal_r;
uint32_t    *eal_w;
uint32_t     easeg;
int          is286;
int          is386ex;
int          is486 = 1;
int          is6117;
int          is_cxsmm;
int          is_pcjr;
int          is_vpc;
int          isibm486;
uint32_t     mem_size;
uintptr_t    mmut_hit_r;
uintptr_t    mmut_hit_r2;
uint32_t     mmut_hit_r2_page;
uint32_t     mmut_hit_r_page;
uintptr_t    mmut_hit_w;
uint32_t     mmut_hit_w_page;
uint32_t     old_rammask;
int          timing_misaligned;
int          trap;
int          unmask_a20_in_smm;
uint8_t      znptable8[256];

const uint32_t *
agpgart_cpu_entry(const mem_mapping_t *map, uint32_t addr, _Atomic uint32_t **gen, uint32_t *val, uint32_t *ra)
{
    (void) map; (void) addr; (void) gen; (void) val; (void) ra;
    return NULL;
}
int agpgart_is_aperture(const mem_mapping_t *map) { (void) map; return 0; }
void cpu_car_reset(void) { }
void pcjr_waitstates(void *priv) { (void) priv; }
void pclog(const char *fmt, ...) { (void) fmt; }
void
fatal(const char *fmt, ...)
{
    fprintf(stderr, "fatal: %s\n", fmt);
    exit(1);
}
void x86gpf(char *s, uint16_t error) { (void) s; (void) error; cpu_state.abrt = ABRT_GPF; }
void x86np(char *s, uint16_t error) { (void) s; (void) error; cpu_state.abrt = ABRT_NP; }
void x86ss(char *s, uint16_t error) { (void) s; (void) error; cpu_state.abrt = ABRT_SS; }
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
void cpu_pc98_memory_wait_impl(uint32_t addr, unsigned size) { (void) addr; (void) size; }
mutex_t *thread_create_mutex(void) { return NULL; }
int thread_wait_mutex(mutex_t *mutex) { (void) mutex; return 1; }
int thread_release_mutex(mutex_t *mutex) { (void) mutex; return 1; }

extern uint64_t mmutranslatereal_2386(uint32_t addr, int rw);

#define RAM_BYTES (64 * 1024)
#define DIR       0x1000u
#define TABLE     0x2000u
#define FRAME     0x3000u
#define LINEAR    0x00400000u /* directory entry 1, or 2 with PAE */

static mem_mapping_t ram_map;
static int           fails;

static uint8_t  rd_b(uint32_t addr, void *priv) { (void) priv; return ram[addr]; }
static uint32_t rd_l(uint32_t addr, void *priv) { (void) priv; return *(uint32_t *) &ram[addr]; }
static void     wr_b(uint32_t addr, uint8_t val, void *priv) { (void) priv; ram[addr] = val; }
static void     wr_l(uint32_t addr, uint32_t val, void *priv) { (void) priv; *(uint32_t *) &ram[addr] = val; }

static uint64_t data; /* what an access has read or is to write */

/* The bytes at four translated addresses. */
static void
at_phys(const uint32_t *p, int write)
{
    for (int i = 0; (i < 4) && !cpu_state.abrt; i++)
        if (write)
            ram[p[i]] = (uint8_t) (data >> (i * 8));
        else
            data |= (uint64_t) ram[p[i]] << (i * 8);
}

static void r_w(uint32_t a) { data = readmemwl(a); }
static void r_l(uint32_t a) { data = readmemll(a); }
static void r_q(uint32_t a) { data = readmemql(a); }
static void w_w(uint32_t a) { writememwl(a, (uint16_t) data); }
static void w_l(uint32_t a) { writememll(a, (uint32_t) data); }
static void w_q(uint32_t a) { writememql(a, data); }
static void t_r(uint32_t a) { uint32_t p[4]; high_page = 0; do_mmutranslate(a, p, 4, 0); at_phys(p, 0); }
static void t_w(uint32_t a) { uint32_t p[4]; high_page = 0; do_mmutranslate(a, p, 4, 1); at_phys(p, 1); }
/* A store whose translated pages have left the lookup tables again. */
static void
n_w(uint32_t a)
{
    uint32_t p[4] = { MMUT_UNWALKED, MMUT_UNWALKED, MMUT_UNWALKED, MMUT_UNWALKED };

    high_page = 0;
    writememll_no_mmut(a, p, (uint32_t) data);
}
static void r_w3(uint32_t a) { data = readmemwl_2386(a); }
static void r_l3(uint32_t a) { data = readmemll_2386(a); }
static void r_q3(uint32_t a) { data = readmemql_2386(a); }
static void w_w3(uint32_t a) { writememwl_2386(a, (uint16_t) data); }
static void w_l3(uint32_t a) { writememll_2386(a, (uint32_t) data); }
static void w_q3(uint32_t a) { writememql_2386(a, data); }
static void t_r3(uint32_t a) { uint32_t p[4]; high_page = 0; do_mmutranslate_2386(a, p, 4, 0); at_phys(p, 0); }
static void t_w3(uint32_t a) { uint32_t p[4]; high_page = 0; do_mmutranslate_2386(a, p, 4, 1); at_phys(p, 1); }

static const struct {
    const char *name;
    void (*access)(uint32_t addr);
    uint32_t    size;
    uint32_t    write;
} accesses[] = {
    { "readmemwl",             r_w,  2, 0 },
    { "readmemll",             r_l,  4, 0 },
    { "readmemql",             r_q,  8, 0 },
    { "writememwl",            w_w,  2, 2 },
    { "writememll",            w_l,  4, 2 },
    { "writememql",            w_q,  8, 2 },
    { "do_mmutranslate read",  t_r,  4, 0 },
    { "do_mmutranslate write", t_w,  4, 2 },
    { "writememll_no_mmut",    n_w,  4, 2 },
    { "readmemwl_2386",        r_w3, 2, 0 },
    { "readmemll_2386",        r_l3, 4, 0 },
    { "readmemql_2386",        r_q3, 8, 0 },
    { "writememwl_2386",       w_w3, 2, 2 },
    { "writememll_2386",       w_l3, 4, 2 },
    { "writememql_2386",       w_q3, 8, 2 },
    { "do_mmutranslate_2386 read",  t_r3, 4, 0 },
    { "do_mmutranslate_2386 write", t_w3, 4, 2 },
};

static void
setup(int cpl, uint32_t pde, uint32_t pte0, uint32_t pte1)
{
    cpu_state.abrt          = 0;
    cpu_state.seg_cs.access = 0x9b | (cpl << 5);
    cpl_override            = 0;
    cr2                     = 0;
    abrt_error              = 0xff;
    cr0                     = 0x80000001;
    cr3                     = DIR;
    cr4                     = CR4_PSE;
    wr_l(DIR + 4, pde, NULL);
    wr_l(TABLE, pte0, NULL);
    wr_l(TABLE + 4, pte1, NULL);
}

static void
expect(const char *name, uint32_t addr, uint32_t want_cr2, uint32_t want_error)
{
    if ((cpu_state.abrt == ABRT_PF) && (cr2 == want_cr2) && (abrt_error == want_error))
        return;
    fails++;
    printf("FAIL %s at %08x: abort %d, CR2 %08x, error code %u; expected CR2 %08x, error code %u\n", name, addr,
           cpu_state.abrt, cr2, abrt_error, want_cr2, want_error);
}

/* An operand in two pages, each of them missing in turn. */
static void
test_cr2(void)
{
    for (size_t i = 0; i < (sizeof(accesses) / sizeof(accesses[0])); i++)
        for (uint32_t before = 1; before < accesses[i].size; before++) {
            const uint32_t addr = LINEAR + 0x1000 - before;

            setup(3, TABLE | 0x27, FRAME | 0x67, 0);
            accesses[i].access(addr);
            expect(accesses[i].name, addr, LINEAR + 0x1000, accesses[i].write | 4);

            setup(3, TABLE | 0x27, 0, (FRAME + 0x1000) | 0x67);
            accesses[i].access(addr);
            expect(accesses[i].name, addr, addr, accesses[i].write | 4);
        }
}

/* An operand in two pages that are both there and lie apart in memory. */
static void
test_data(void)
{
    for (size_t i = 0; i < (sizeof(accesses) / sizeof(accesses[0])); i++)
        for (uint32_t before = 1; before < accesses[i].size; before++) {
            const uint64_t want = 0x8877665544332211ULL >> (64 - (accesses[i].size * 8));
            uint64_t       got  = 0;

            setup(3, TABLE | 0x27, FRAME | 0x67, (FRAME + 0x2000) | 0x67);
            for (uint32_t j = 0; j < accesses[i].size; j++)
                ram[FRAME + 0x1000 - before + j + ((j < before) ? 0 : 0x1000)] =
                    accesses[i].write ? 0 : (uint8_t) (want >> (j * 8));
            data = accesses[i].write ? want : 0;
            accesses[i].access(LINEAR + 0x1000 - before);
            if (accesses[i].write)
                for (uint32_t j = 0; j < accesses[i].size; j++)
                    got |= (uint64_t) ram[FRAME + 0x1000 - before + j + ((j < before) ? 0 : 0x1000)] << (j * 8);
            else
                got = data;
            if (cpu_state.abrt || (got != want)) {
                fails++;
                printf("FAIL %s, %u bytes in the first page: abort %d, data %016llx, expected %016llx\n",
                       accesses[i].name, before, cpu_state.abrt, (unsigned long long) got, (unsigned long long) want);
            }
        }
}

/* The first page may be written, the second one only read. */
static void
test_cmpxchg8b(int (*op)(uint32_t fetchdat), const char *name)
{
    for (uint32_t before = 1; before < 8; before++) {
        setup(3, TABLE | 0x27, FRAME | 0x67, (FRAME + 0x1000) | 0x25);
        cpu_state.eaaddr = LINEAR + 0x1000 - before;
        op(0x08);
        expect(name, cpu_state.eaaddr, LINEAR + 0x1000, 7);
    }

    /* The last operand that lies in the first page alone. */
    setup(3, TABLE | 0x27, FRAME | 0x67, 0);
    cpu_state.eaaddr = LINEAR + 0xff8;
    op(0x08);
    if (cpu_state.abrt) {
        fails++;
        printf("FAIL %s in one page: abort %d, CR2 %08x\n", name, cpu_state.abrt, cr2);
    }
}

/* The user bit: clear for what the processor accesses as ring 0. */
static void
test_error_code(uint64_t (*walk)(uint32_t addr, int rw), const char *name)
{
    static const int overrides[] = { 0, CPL_OVERRIDE_ON, CPL_OVERRIDE_TSS_WRITE, CPL_OVERRIDE_TSS_BUSY };

    for (int cpl = 0; cpl < 4; cpl++)
        for (size_t i = 0; i < (sizeof(overrides) / sizeof(overrides[0])); i++)
            for (int rw = 0; rw < 2; rw++) {
                setup(cpl, TABLE | 0x27, 0, 0);
                cpl_override = overrides[i];
                walk(LINEAR + 0x10, rw);
                expect(name, LINEAR + 0x10, LINEAR + 0x10, (((cpl == 3) && !overrides[i]) ? 4 : 0) | (rw ? 2 : 0));
            }
}

/* A directory entry that led to a table is marked Accessed whatever the
   table's entry then says; an entry that refuses is not. */
static void
test_accessed(uint64_t (*walk)(uint32_t addr, int rw), const char *name)
{
    static const struct {
        uint32_t pde, pte;
        int      rw;
        uint32_t error, want_pde;
    } c[] = {
        { TABLE | 0x07, 0,            0, 4, TABLE | 0x27 }, /* page missing */
        { TABLE | 0x07, FRAME | 0x06, 1, 6, TABLE | 0x27 },
        { TABLE | 0x07, FRAME | 0x03, 0, 5, TABLE | 0x27 }, /* page of the system */
        { TABLE | 0x03, FRAME | 0x07, 0, 5, TABLE | 0x23 }, /* table of the system */
        { TABLE | 0x07, FRAME | 0x05, 1, 7, TABLE | 0x27 }, /* page read only */
        { TABLE | 0x06, FRAME | 0x07, 0, 4, TABLE | 0x06 }, /* table missing */
        { 0x83,         0,            0, 5, 0x83         }, /* 4 MB page of the system */
    };
    /* Marks that are there before an access that is allowed. */
    static const struct {
        uint32_t pde, pte;
        int      rw;
        uint32_t want_pte;
    } ok[] = {
        { 0x07, 0x07, 1, 0x67 },
        { 0x27, 0x07, 0, 0x27 },
        { 0x27, 0x27, 1, 0x67 },
        { 0x07, 0x67, 0, 0x67 },
    };

    for (size_t i = 0; i < (sizeof(c) / sizeof(c[0])); i++) {
        setup(3, c[i].pde, c[i].pte, 0);
        walk(LINEAR, c[i].rw);
        expect(name, LINEAR, LINEAR, c[i].error);
        if ((rd_l(DIR + 4, NULL) != c[i].want_pde) || (rd_l(TABLE, NULL) != c[i].pte)) {
            fails++;
            printf("FAIL %s, case %zu: entries %08x %08x, expected %08x %08x\n", name, i, rd_l(DIR + 4, NULL),
                   rd_l(TABLE, NULL), c[i].want_pde, c[i].pte);
        }
    }

    for (size_t i = 0; i < (sizeof(ok) / sizeof(ok[0])); i++) {
        setup(3, TABLE | ok[i].pde, FRAME | ok[i].pte, 0);
        if ((walk(LINEAR + 0x10, ok[i].rw) != (FRAME + 0x10)) || (rd_l(DIR + 4, NULL) != (TABLE | 0x27)) ||
            (rd_l(TABLE, NULL) != (FRAME | ok[i].want_pte))) {
            fails++;
            printf("FAIL %s, allowed access %zu: entries %08x %08x\n", name, i, rd_l(DIR + 4, NULL), rd_l(TABLE, NULL));
        }
    }
}

/* Cyrix: neither entry is marked unless the page can be used. */
static void
test_accessed_cyrix(void)
{
    static const uint32_t pte[] = { 0, FRAME | 0x03, FRAME | 0x07 };

    cpu_iscyrix = 1;
    for (int i = 0; i < 3; i++) {
        const uint32_t marked = (i == 2) ? 0x20 : 0;

        setup(3, TABLE | 0x07, pte[i], 0);
        mmutranslatereal(LINEAR, 0);
        if (i < 2)
            expect("Cyrix", LINEAR, LINEAR, i ? 5 : 4);
        if ((rd_l(DIR + 4, NULL) != (TABLE | 0x07 | marked)) || (rd_l(TABLE, NULL) != (pte[i] | marked))) {
            fails++;
            printf("FAIL Cyrix, case %d: entries %08x %08x\n", i, rd_l(DIR + 4, NULL), rd_l(TABLE, NULL));
        }
    }
    cpu_iscyrix = 0;
}

static void
test_accessed_pae(void)
{
    static const struct {
        uint32_t pde, pte, error, want_pde;
    } c[] = {
        { TABLE | 0x07, 0,            4, TABLE | 0x27 }, /* page missing */
        { TABLE | 0x07, FRAME | 0x03, 5, TABLE | 0x27 }, /* page of the system */
        { 0x83,         0,            5, 0x83         }, /* 2 MB page of the system */
    };

    for (int i = 0; i < 3; i++) {
        setup(3, 0, 0, 0);
        cr4          = CR4_PAE;
        pae_pdpte[0] = DIR | 1;
        wr_l(DIR + 16, c[i].pde, NULL);
        wr_l(DIR + 20, 0, NULL);
        wr_l(TABLE, c[i].pte, NULL);
        mmutranslatereal(LINEAR, 0);
        expect("PAE", LINEAR, LINEAR, c[i].error);
        if ((rd_l(DIR + 16, NULL) != c[i].want_pde) || (rd_l(TABLE, NULL) != c[i].pte)) {
            fails++;
            printf("FAIL PAE, case %d: entries %08x %08x\n", i, rd_l(DIR + 16, NULL), rd_l(TABLE, NULL));
        }
    }
}

int
main(void)
{
    is_cpu_thread = 1;
    rammask       = 0xffffffff;
    ram           = calloc(1, RAM_BYTES);
    if (ram == NULL)
        return 1;
    resetreadlookup();
    ram_map.read_b  = rd_b;
    ram_map.read_l  = rd_l;
    ram_map.write_b = wr_b;
    ram_map.write_l = wr_l;
    for (uint32_t a = 0; a < RAM_BYTES; a += MEM_GRANULARITY_SIZE) {
        read_mapping[a >> MEM_GRANULARITY_BITS]  = &ram_map;
        write_mapping[a >> MEM_GRANULARITY_BITS] = &ram_map;
        _mem_exec[a >> MEM_GRANULARITY_BITS]     = &ram[a];
    }

    test_cr2();
    test_data();
    cpu_state.ea_seg             = &cpu_state.seg_ds;
    cpu_state.seg_ds.access      = 0xf3;
    cpu_state.seg_ds.limit_high  = 0xffffffff;
    test_cmpxchg8b(opCMPXCHG8B_a16, "CMPXCHG8B, 16-bit address");
    test_cmpxchg8b(opCMPXCHG8B_a32, "CMPXCHG8B, 32-bit address");
    test_error_code(mmutranslatereal, "mmutranslatereal");
    test_error_code(mmutranslatereal_2386, "mmutranslatereal_2386");
    test_accessed(mmutranslatereal, "mmutranslatereal");
    test_accessed(mmutranslatereal_2386, "mmutranslatereal_2386");
    test_accessed_cyrix();
    test_accessed_pae();

    printf("%d failures\n", fails);
    free(ram);
    return !!fails;
}
