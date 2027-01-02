/* A page that held code and was written over as a whole gets direct write
   entries (page_written_over(), mem.c). The guest must not be able to tell:
   its stores mark, list and cost what they do on any page holding code, and
   once the dirty bits are cleared they are marked again. The entries are made
   by stores through real page tables, by the production memory code, and
   cleared by the recompiler's own codegen_check_flush(). */
#include "../../src/mem/mem.c"
#include "../../src/codegen/codegen_block.c"

/* What the two use from the CPU, platform and machine code */
cpu_state_t  cpu_state;
cpu_events_t cpu_events;
__thread int is_cpu_thread = 1;
uint32_t     abrt_error;
uint32_t     addr64;
uint32_t     addr64a[8];
uint8_t      ccr1;
uint16_t     cpu_cur_status;
uint32_t     cpu_features;
int          cpl_override;
int          cpl_override_wp_exempt;
int          cpu_16bitbus = 1; /* the smaller page table, for a quick reset */
int          cpu_block_end;
int          cpu_cyrix_alignment;
int          cpu_iscyrix;
int          cpu_mem_prefetch_cycles;
int          cpu_pc98_hooks;
int          cpu_prefetch_cycles;
int          cpu_rom_prefetch_cycles;
int          cpu_use_exec = 1;
uint32_t     cr2;
uint32_t     cr3;
uint32_t     cr4;
int          is286 = 1;
int          is386ex;
int          is486 = 1;
int          is6117;
int          is_cxsmm;
int          is_pcjr;
int          isibm486;
uint32_t     mem_size = 4096;
uintptr_t    mmut_hit_r;
uintptr_t    mmut_hit_r2;
uint32_t     mmut_hit_r2_page;
uint32_t     mmut_hit_r_page;
uintptr_t    mmut_hit_w;
uint32_t     mmut_hit_w_page;
uint32_t     old_rammask;
int          read_type;
int          timing_misaligned = 3;
uint64_t     tsc;
int          unmask_a20_in_smm;

static codeblock_t blocks[2];
static uint32_t    block_hash[HASH_SIZE];
codeblock_t       *codeblock      = blocks;
uint32_t          *codeblock_hash = block_hash;
int                codegen_in_recompile;
int                codegen_record_faulted;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
codegen_link_slot_t codegen_link_slots[BLOCK_SIZE][CODEGEN_LINK_SLOTS];
#endif

void codegen_allocator_free(UNUSED(struct mem_block_t *block)) { }
void codegen_allocator_free_version(UNUSED(struct mem_block_t *block)) { }
void codegen_allocator_owner(UNUSED(int code_block), UNUSED(int owns)) { }

const uint32_t *
agpgart_cpu_entry(UNUSED(const mem_mapping_t *map), UNUSED(uint32_t addr), UNUSED(_Atomic uint32_t **gen), UNUSED(uint32_t *val), UNUSED(uint32_t *ra))
{
    return NULL;
}
int  agpgart_is_aperture(UNUSED(const mem_mapping_t *map)) { return 0; }
void cpu_car_reset(void) { }
int  cpu_pc98_prefetch_cycles_impl(UNUSED(uint32_t addr)) { return 0; }
void mem_debug_check_addr(UNUSED(uint32_t addr), UNUSED(int write)) { }
void pcjr_waitstates(UNUSED(void *priv)) { }
void pclog(UNUSED(const char *fmt), ...) { }
void
fatal(const char *fmt, ...)
{
    fprintf(stderr, "fatal: %s\n", fmt);
    exit(1);
}
void *
plat_mmap(size_t size, UNUSED(uint8_t executable), uint8_t *large)
{
    *large = 0;
    return calloc(1, size);
}
void     plat_munmap(void *ptr, UNUSED(size_t size)) { free(ptr); }
mutex_t *thread_create_mutex(void) { return NULL; }
int      thread_wait_mutex(UNUSED(mutex_t *mutex)) { return 1; }
int      thread_release_mutex(UNUSED(mutex_t *mutex)) { return 1; }

static unsigned checks;
static unsigned failures;
#define CHECK(condition)                                                                       \
    do {                                                                                       \
        checks++;                                                                              \
        if (!(condition)) {                                                                    \
            failures++;                                                                        \
            fprintf(stderr, "%s:%d (%s): %s failed\n", __FILE__, __LINE__, where, #condition); \
        }                                                                                      \
    } while (0)
static char where[96];

#define CODE_PAGE  0x20u     /* physical page number of the page under test */
#define DATA_PAGE  0x21u     /* one that never held code */
#define OTHER_PAGE 0x22u     /* another one with code */
#define ALIAS_PAGE 0x380u    /* a second bus address of CODE_PAGE's RAM */
#define LIN        0x100000u /* linear pages: see map() */
#define PAGE_DIR   0x10000u
#define PAGE_TABLE 0x11000u

static void
map(uint32_t lin, uint32_t page, int user)
{
    *(uint32_t *) &ram[PAGE_TABLE + ((lin >> 12) << 2)] = (page << 12) | (user ? 7 : 3);
}

static void
start(void)
{
    mem_reset();
    resetreadlookup();
    recomp_page   = (uint32_t) -1;
    cpl_override  = 0;
    cr4           = 0;
    cr0           = 0x80010001; /* PG, WP, PE */
    cr3           = PAGE_DIR;
    rammask       = 0xffffffff;
    cpu_state.seg_cs.access      = 0;
    *(uint32_t *) &ram[PAGE_DIR] = PAGE_TABLE | 7;
}

/* A page that holds code, whose masks say so everywhere */
static page_t *
code_page(uint32_t nr, int dirty)
{
    page_t *page = &pages[nr];

    page->block             = 1;
    page->code_present_mask = ~0ULL;
    page->dirty_mask        = dirty ? ~0ULL : 0;
    for (int c = 0; c < 64; c++) {
        page->byte_code_present_mask[c] = ~0ULL;
        page->byte_dirty_mask[c]        = dirty ? ~0ULL : 0;
    }
    if (dirty && !page_in_evict_list(page))
        page_add_to_evict_list(page);
    return page;
}

/* As the last block leaves the page */
static void
no_blocks(page_t *page)
{
    page->block = 0;
}

static int
is_direct(uint32_t lin)
{
    return writelookup2[lin >> 12] != (uintptr_t) LOOKUP_INV;
}

static int
is_tracked(uint32_t lin, const page_t *page)
{
#ifdef LOOKUP_HI_FIRST
    /* The copy compiled code reads */
    if (writelookup2_hi[lin >> 12] != (uintptr_t) LOOKUP_INV)
        return 0;
#endif
    return !is_direct(lin) && (page_lookup[lin >> 12] == page);
}

/* A store of a value that is not there yet, and what it cost */
static int
store(uint32_t lin)
{
    static uint32_t v = 0x5a000000;
    const int       before = cycles;

    v += 0x01010101;
    writememl(0, lin, v);
    return before - cycles;
}

/* The same as an instruction that has read its operand stores it (seteal()) */
static int
store_ea(uint32_t lin)
{
    static uint32_t v      = 0xa5000000;
    const int       before = cycles;
    uint32_t       *ptr    = fetch_ea_w(lin);

    v += 0x01010101;
    if (ptr)
        *ptr = v;
    else
        writememl_ea(0, lin, v);
    return before - cycles;
}

/* Which pages get a direct entry, and that a store through any entry leaves
   the page as the tracked path does: marked, and on the evict list. For page
   0 as well, whose number also ends the evict list, and with other pages on
   the list before and after it. */
enum { WRITTEN_OVER, OFF_LIST, CLEAN_CHUNK, CLEAN_BYTE, NO_HANDLER, OWN_HANDLER, PAE, SHARED_MASKS, STATES };
static const char *const state_name[STATES] = { "written over", "off the evict list", "a clean chunk", "a clean byte", "no RAM", "other handlers", "PAE", "masks of another page" };
static int               own_calls;

static void
own_write_l(uint32_t addr, uint32_t val, page_t *page)
{
    own_calls++;
    mem_write_raml_page(addr, val, page);
}

static void
own_write_b(uint32_t addr, uint8_t val, page_t *page)
{
    own_calls++;
    mem_write_ramb_page(addr, val, page);
}

static void
test_rule(uint32_t nr, int others, int state, uint32_t off)
{
    const uint32_t lin = LIN;
    page_t        *page;

    snprintf(where, sizeof(where), "page %x, other pages %i, %s at %x", nr, others, state_name[state], off);
    start();
    map(lin, nr, 1);
    mem_set_ram_alias(ALIAS_PAGE << 12, CODE_PAGE << 12, 0x1000, 1);
    if (others & 1)
        code_page(OTHER_PAGE, 1);
    page = code_page(nr, 1);
    if (others & 2)
        code_page(OTHER_PAGE + 1, 1);
    own_calls = 0;
    switch (state) {
        case OFF_LIST:
            page_remove_from_evict_list(page);
            break;
        case CLEAN_CHUNK:
            page->dirty_mask &= ~(1ULL << (off >> 6));
            break;
        case CLEAN_BYTE:
            page->byte_dirty_mask[off >> 6] &= ~(1ULL << (off & 63));
            break;
        case NO_HANDLER:
            page->mem = page_ff;
            break;
        case OWN_HANDLER:
            page->write_b = own_write_b;
            page->write_l = own_write_l;
            break;
        case PAE:
            cr4 = CR4_PAE;
            break;
        default:
            break;
    }
    addwritelookup(lin, nr << 12);
    CHECK(page_lookup[lin >> 12] == page);
    CHECK(is_direct(lin) == (state == WRITTEN_OVER));
    if ((state == NO_HANDLER) || (state == PAE))
        return;
    store(lin + off);
    CHECK(page_in_evict_list(page));
    CHECK(page->dirty_mask == ~0ULL);
    CHECK(page->byte_dirty_mask[off >> 6] == ~0ULL);
    CHECK((state != OWN_HANDLER) || own_calls);
}

/* Once the dirty bits are cleared, stores through an entry made before are
   marked again. on_alias: they are cleared through a page that shares them. */
static void
test_flush(uint32_t nr, int on_alias, int blocks)
{
    const uint32_t lin = LIN;
    page_t        *page;

    snprintf(where, sizeof(where), "flush of page %x%s, blocks %i", nr, on_alias ? " through its alias" : "", blocks);
    start();
    map(lin, nr, 1);
    map(LIN + 0x1000, OTHER_PAGE, 1);
    mem_set_ram_alias(ALIAS_PAGE << 12, nr << 12, 0x1000, 1);
    pages[ALIAS_PAGE].dirty_mask = 1; /* its own, unlike the byte masks */
    page = code_page(nr, 1);
    code_page(OTHER_PAGE, 1);
    /* No block left: the entry is made while one is recorded there that is
       given up before it is listed. */
    if (!blocks) {
        no_blocks(page);
        recomp_page = nr << 12;
    }
    store(lin);
    store(LIN + 0x1000);
    recomp_page = (uint32_t) -1;
    CHECK(is_direct(lin) && (page_lookup[lin >> 12] == page));
    no_blocks(page);
    mmut_hit_w = writelookup2[lin >> 12];
    codegen_check_flush(on_alias ? &pages[ALIAS_PAGE] : page, 0, 0);
    CHECK(mmut_hit_w == (uintptr_t) LOOKUP_INV);
    CHECK(is_tracked(lin, page));
    CHECK(is_direct(LIN + 0x1000));
    CHECK(page->byte_dirty_mask[2] == 0);
    store(lin + 0x84);
    CHECK(page->byte_dirty_mask[2] == 0xf0);
}

/* The same wherever the entry is in the table: the last of n */
static void
test_slot(int n)
{
    const uint32_t lin = LIN + ((n - 1) << 12);
    page_t        *page;

    snprintf(where, sizeof(where), "flush, entry %i", n);
    start();
    page = code_page(CODE_PAGE, 1);
    for (int c = 0; c < n; c++) {
        map(LIN + (c << 12), (c == (n - 1)) ? CODE_PAGE : DATA_PAGE, 1);
        store(LIN + (c << 12));
    }
    CHECK(writel_used == n);
    CHECK(is_direct(lin) && (page_lookup[lin >> 12] == page));
    no_blocks(page);
    codegen_check_flush(page, 0, 0);
    CHECK(is_tracked(lin, page));
}

/* The same for an entry held for ring 3: made there by a store to a
   descriptor table (cpl_override) on a supervisor page */
static void
test_held(int flush)
{
    const uint32_t lin = LIN;
    page_t        *page;
    int            slot;

    snprintf(where, sizeof(where), "held entry, flush %i", flush);
    start();
    map(lin, CODE_PAGE, 0);
    mem_set_ram_alias(ALIAS_PAGE << 12, CODE_PAGE << 12, 0x1000, 1);
    page                    = code_page(CODE_PAGE, 1);
    cpu_state.seg_cs.access = 3 << 5;
    cpl_override            = CPL_OVERRIDE_ON;
    store(lin);
    CHECK(!is_direct(lin) && (page_lookup[lin >> 12] == NULL));
    slot = writelookup_held_at(lin >> 12);
    CHECK(slot >= 0);
    if (slot < 0)
        return;
    CHECK(writelookup_held_page[slot] == page);
    CHECK(writelookup_held_ptr[slot] == ((uintptr_t) page->mem - lin));
    no_blocks(page);
    if (flush == 1)
        codegen_check_flush(page, 0, 0);
    else if (flush == 2)
        codegen_check_flush(&pages[ALIAS_PAGE], 0, 0);
    else if (flush == 3)
        mem_flush_write_page(ALIAS_PAGE << 12, 0);
    CHECK(writelookup_held_page[slot] == page);
    CHECK((writelookup_held_ptr[slot] == (uintptr_t) LOOKUP_INV) == (flush != 0));
    if ((flush == 1) || (flush == 2)) {
        store(lin + 0x84);
        CHECK(page->byte_dirty_mask[2] == 0xf0);
    }
    /* And as it goes into the tables */
    cpl_override            = 0;
    cpu_state.seg_cs.access = 0;
    mem_held_release();
    CHECK(page_lookup[lin >> 12] == page);
    CHECK(is_direct(lin) == !flush);
}

/* The page's masks, RAM or handlers are changed */
static void
test_new_masks(void)
{
    const uint32_t lin = LIN;
    page_t        *page;

    snprintf(where, sizeof(where), "new masks");
    start();
    map(lin, CODE_PAGE, 1);
    page = code_page(CODE_PAGE, 1);
    store(lin);
    CHECK(is_direct(lin));
    mem_set_page_byte_masks(page, CODE_PAGE);
    CHECK(is_tracked(lin, page));
}

/* A block starts in a page with the same RAM: the entry stays the page's */
static void
test_alias_flush(void)
{
    const uint32_t lin = LIN;
    page_t        *page;

    snprintf(where, sizeof(where), "code in the alias");
    start();
    map(lin, CODE_PAGE, 1);
    map(LIN + 0x1000, DATA_PAGE, 1);
    mem_set_ram_alias(ALIAS_PAGE << 12, CODE_PAGE << 12, 0x1000, 1);
    page = code_page(CODE_PAGE, 1);
    store(lin);
    store(LIN + 0x1000);
    CHECK(is_direct(lin));
    mem_flush_write_page(ALIAS_PAGE << 12, 0);
    CHECK(is_tracked(lin, page));
    /* A plain entry becomes one of the page it is flushed for. */
    CHECK(is_direct(LIN + 0x1000) && (page_lookup[(LIN + 0x1000) >> 12] == NULL));
    mem_flush_write_page(DATA_PAGE << 12, 0);
    CHECK(is_tracked(LIN + 0x1000, &pages[DATA_PAGE]));
}

/* An entry held with a pointer alone, its page table entry changed without a
   flush, and then a page with code there: both forms, but the pointer is not
   that page's. It is no page written over and stays as it is. */
static void
test_other_pointer(void)
{
    const uint32_t lin = LIN;
    uintptr_t      ptr;
    page_t        *page;

    snprintf(where, sizeof(where), "pointer of another page");
    start();
    ptr  = (uintptr_t) &ram[DATA_PAGE << 12] - lin;
    page = code_page(CODE_PAGE, 1);
    map(lin, DATA_PAGE, 1);
    store(lin);
    page_lookup[lin >> 12] = page;
    CHECK(writelookup2[lin >> 12] == ptr);
    CHECK(fetch_ea_w(lin + 1) == (uint32_t *) (ptr + lin + 1));
    no_blocks(page);
    codegen_check_flush(page, 0, 0);
    CHECK(writelookup2[lin >> 12] == ptr);
    mem_flush_write_page(DATA_PAGE << 12, 0);
    CHECK(is_tracked(lin, &pages[DATA_PAGE]));
}

/* The page table entry of a page with a plain entry then points at the page
   written over, without a flush, and a store crosses into it: the pointer
   already there stays, as in a processor's TLB. held: the entry is held for
   ring 3. */
static void
test_stale_pointer(int held)
{
    const uint32_t lin = LIN + 0x1000;
    page_t        *page;

    snprintf(where, sizeof(where), "page table entry changed, held %i", held);
    start();
    map(LIN, OTHER_PAGE, 1);
    map(lin, DATA_PAGE, !held);
    page = code_page(CODE_PAGE, 1);
    if (held) {
        cpu_state.seg_cs.access = 3 << 5;
        cpl_override            = CPL_OVERRIDE_ON;
    }
    store(lin);
    CHECK((writelookup_held_at(lin >> 12) >= 0) == held);
    map(lin, CODE_PAGE, !held);
    if (held)
        addwritelookup(lin, CODE_PAGE << 12);
    else
        store(lin - 2);
    cpl_override            = 0;
    cpu_state.seg_cs.access = 0;
    mem_held_release();
    CHECK(page_lookup[lin >> 12] == page);
    CHECK(writelookup2[lin >> 12] == ((uintptr_t) &ram[DATA_PAGE << 12] - lin));
    *(uint32_t *) &ram[DATA_PAGE << 12] = 0;
    store(lin);
    CHECK(*(uint32_t *) &ram[DATA_PAGE << 12] != 0);
}

/* What stores cost: on the page written over the same as on one with code
   that is not */
static void
test_cost(void)
{
    static const uint32_t at[] = { 0x10, 0x11, 0x12, 0x13, 0x3f, 0xffc, 0xffe, 0xfff };
    int                   cost[2][2][8][2];

    for (int over = 0; over < 2; over++) {
        for (int ea = 0; ea < 2; ea++) {
            for (int c = 0; c < 8; c++) {
                /* 0xffe and 0xfff: from a page never holding code into it */
                const int      crosses = at[c] > 0xffc;
                const uint32_t lin     = LIN + (crosses ? 0 : 0x1000);

                start();
                map(LIN, DATA_PAGE, 1);
                map(LIN + 0x1000, CODE_PAGE, 1);
                code_page(CODE_PAGE, 1);
                if (!over)
                    pages[CODE_PAGE].byte_dirty_mask[63] = 0;
                for (int again = 0; again < 2; again++)
                    cost[over][ea][c][again] = ea ? store_ea(lin + at[c]) : store(lin + at[c]);
                snprintf(where, sizeof(where), "cost at %x, operand pointer %i", at[c], ea);
                CHECK(is_direct(LIN + 0x1000) == over);
            }
        }
    }
    for (int ea = 0; ea < 2; ea++) {
        for (int c = 0; c < 8; c++) {
            for (int again = 0; again < 2; again++) {
                snprintf(where, sizeof(where), "cost at %x, operand pointer %i, %s store", at[c], ea, again ? "second" : "first");
                CHECK(cost[1][ea][c][again] == cost[0][ea][c][again]);
            }
        }
        snprintf(where, sizeof(where), "cost, operand pointer %i", ea);
        CHECK(cost[0][ea][1][1] == timing_misaligned);
    }
}

/* The same for the first stores after ring 3 may use an entry held for it:
   the page table entry was changed without a flush */
static void
test_held_cost(void)
{
    static const uint32_t at[] = { 0x10, 0x11, 0x12, 0x13, 0xffb, 0xffc };
    int                   cost[2][2][6][2];

    for (int over = 0; over < 2; over++) {
        for (int size = 0; size < 2; size++) {
            for (int c = 0; c < 6; c++) {
                snprintf(where, sizeof(where), "held entry, cost at %x", at[c]);
                start();
                map(LIN, CODE_PAGE, 0);
                code_page(CODE_PAGE, 1);
                if (!over)
                    pages[CODE_PAGE].byte_dirty_mask[8] = 0;
                cpu_state.seg_cs.access = 3 << 5;
                cpl_override            = CPL_OVERRIDE_ON;
                store(LIN);
                cpl_override = 0;
                CHECK(writelookup_held_at(LIN >> 12) >= 0);
                map(LIN, CODE_PAGE, 1);
                for (int again = 0; again < 2; again++) {
                    const int before = cycles;

                    if (size)
                        store_ea(LIN + at[c]);
                    else {
                        uint16_t *ptr = (uint16_t *) fetch_ea_w(LIN + at[c]);

                        if (ptr)
                            *ptr = again;
                        else
                            writememw_ea(0, LIN + at[c], again);
                    }
                    cost[over][size][c][again] = before - cycles;
                }
                CHECK(is_direct(LIN) == over);
            }
        }
    }
    for (int size = 0; size < 2; size++) {
        for (int c = 0; c < 6; c++) {
            for (int again = 0; again < 2; again++) {
                snprintf(where, sizeof(where), "held entry, cost at %x, %s, %s store", at[c], size ? "dword" : "word", again ? "second" : "first");
                CHECK(cost[1][size][c][again] == cost[0][size][c][again]);
            }
        }
        CHECK(cost[0][size][1][0] == timing_misaligned);
    }
}

int
main(void)
{
    mem_init();
#ifdef LOOKUP_HI_FIRST
    mem_lookup_hi_start();
#endif
    for (int others = 0; others < 4; others++) {
        test_rule(ALIAS_PAGE, others, SHARED_MASKS, 0x7c4);
        for (int state = 0; state < SHARED_MASKS; state++) {
            test_rule(CODE_PAGE, others, state, 0x7c4);
            /* Once another page went on the empty list, page 0 counts as
               listed for the tracked path too: there is no off the list. */
            if ((state != OFF_LIST) || !others)
                test_rule(0, others, state, 0x7c4);
        }
    }
    for (int state = CLEAN_CHUNK; state <= CLEAN_BYTE; state++) {
        test_rule(CODE_PAGE, 0, state, 0);
        test_rule(CODE_PAGE, 0, state, 0xffc);
    }
    for (int blocks = 0; blocks < 2; blocks++) {
        for (int on_alias = 0; on_alias < 2; on_alias++) {
            test_flush(CODE_PAGE, on_alias, blocks);
            test_flush(0, on_alias, blocks);
        }
    }
    test_slot(1);
    test_slot(3);
    test_slot(256);
    for (int flush = 0; flush < 4; flush++)
        test_held(flush);
    test_new_masks();
    test_alias_flush();
    test_other_pointer();
    test_stale_pointer(0);
    test_stale_pointer(1);
    test_cost();
    test_held_cost();
    mem_close();
    printf("Pages written over: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
