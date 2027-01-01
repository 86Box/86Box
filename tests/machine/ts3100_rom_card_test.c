/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the TS-3100's PC/104 ROM card.
 *
 *          The board logic and the 386EX's chip select unit are included
 *          directly, and run with the flash, the DiskOnChip and the ROM
 *          handlers of 86Box.
 *          The memory mappings and the rest of the machine are stubs here.
 *
 * Authors: Nathan Lewis, <git@nrlewis.dev>
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include "../../src/chipset/intel_386ex_csu.c"
#include "../../src/machine/m_at_386ex.c"
#include <86box/path.h>
#include <86box/plat.h>

#define IMAGE      "ts3100_rom_card_test.bin"
#define DOC_FILE   "diskonchip_onboard_md2200_d08.img"
#define SRAM_FILE  "ts3100_rom_card_test.nvr"
#define FLASH_SIZE 0x80000
#define UCS_BASE   0x3400000 /* Where the BIOS has UCS#, 1 MB of it. */
#define GRANULE    MEM_GRANULARITY_SIZE

static int failures;

#define CHECK(expr)                                                     \
    do {                                                                \
        if (!(expr)) {                                                  \
            fprintf(stderr, "%s:%i: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                 \
        }                                                               \
    } while (0)

/* ---- The machine, as stubs ------------------------------------------------------------------- */

static const device_t *board_device;
static CPU             test_cpu = { .rspeed = 25000000 };

int             bios_only;
int             dump_missing;
int             gfxcard[GFXCARD_MAX];
int             machine;
int             cpu_16bitbus = 1;
int             is6117;
int             xi8088_bios_128kb;
const machine_t machines[1];
uint8_t        *ram;
uint8_t        *rom;
uint32_t        biosaddr;
uint32_t        biosmask;
uint32_t        mem_size;
uint32_t        mem_logical_addr;
page_t         *pages;
mem_mapping_t   ram_low_mapping;
mem_mapping_t   ram_mid_mapping;
mem_mapping_t   bios_mapping;
mem_mapping_t   bios_high_mapping;
CPU            *cpu_s = &test_cpu;
rom_path_t      rom_paths;
rom_path_t      asset_paths;
char            usr_path[1024] = "./";
uint64_t        tsc;
uint64_t        TIMER_USEC = 1;

const device_t board_led_device;
const device_t hd44780_device;
const device_t i386ex_device;
const device_t nvr_at_device;
const device_t port_92_device;

static int         chip; /* In the onboard expansion socket. */
static int         card;
static const char *card_fn;
static int         warnings;
static uint8_t     boot_image[FLASH_SIZE]; /* What the flash has at the start. */

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

void    warning(UNUSED(const char *fmt), ...) { warnings++; }
void    pclog(UNUSED(const char *fmt), ...) { }
uint8_t random_generate(void) { return 0; }

int         device_get_config_int(const char *name) { return !strcmp(name, "rom_card") ? card : (!strcmp(name, "chip") ? chip : !strcmp(name, "jp3")); }
const char *device_get_config_string(const char *name) { return !strcmp(name, "rom_card_fn") ? card_fn : (!strcmp(name, "sram_image") ? SRAM_FILE : ""); }
const char *device_get_config_bios(UNUSED(const char *name)) { return "none"; }
const char *device_get_bios_file(UNUSED(const device_t *dev), UNUSED(const char *name), UNUSED(unsigned int num)) { return ""; }
void       *device_add(UNUSED(const device_t *dev)) { return NULL; }
void       *device_add_params(UNUSED(const device_t *dev), UNUSED(void *params)) { return NULL; }
void       *device_get_priv(UNUSED(const device_t *dev)) { return NULL; }

void            machine_at_common_init_ex(UNUSED(const machine_t *model), UNUSED(uint32_t flags)) { }
uint32_t        machine_get_gpio(void) { return 0; }
void            machine_set_gpio(UNUSED(uint32_t val)) { }
const device_t *machine_get_device(UNUSED(int m)) { return board_device; }
const device_t *machine_get_kbc_device(UNUSED(int m)) { return NULL; }
const char     *machine_get_nvr_name_ex(UNUSED(int m)) { return "test"; }
int             machine_at_in530_init(UNUSED(const machine_t *model)) { return 0; }
int             machine_in530_boot_logo(void) { return 0; }
int             machine_xt_xi8088_init(UNUSED(const machine_t *model)) { return 0; }

/* The flash gets what it has from the machine's ROM, and what it saves is not looked at. */
int          nvr_dosave;
__thread int is_cpu_thread = 1;

FILE *nvr_fopen(UNUSED(char *str), char *mode) { return (mode[0] == 'w') ? tmpfile() : NULL; }
void  nvr_at_handler(UNUSED(int set), UNUSED(uint16_t base), UNUSED(nvr_t *nvr)) { }
void  nvr_at_handler_ex(UNUSED(int set), UNUSED(uint16_t base), UNUSED(int flags), UNUSED(nvr_t *nvr)) { }
char *nvr_path(char *str) { return str; }
void  nvr_set_ven_save(UNUSED(void (*save)(void))) { }
int   nvr_load_default(UNUSED(nvr_t *nvr), UNUSED(const char *fn)) { return 0; }

/* The DiskOnChip's boot ROM is always there. */
FILE *
plat_fopen(const char *path, const char *mode)
{
    static const uint8_t boot_rom[128] = { 0x55, 0xaa, 0x10 };
    FILE                *fp;

    if (strstr(path, &DOC_BOOT_ROM_FILE[5]) == NULL) /* without "roms/" */
        return fopen(path, mode);
    fp = tmpfile();
    if (fp != NULL) {
        fwrite(boot_rom, 1, sizeof(boot_rom), fp);
        rewind(fp);
    }

    return fp;
}

int   plat_file_check(const char *path) { FILE *fp = fopen(path, "rb"); if (fp != NULL) fclose(fp); return fp != NULL; }
int   plat_dir_check(UNUSED(char *path)) { return 0; }
int   plat_getcwd(char *bufp, UNUSED(int max)) { bufp[0] = '\0'; return 0; }
int   path_abs(UNUSED(char *path)) { return 1; }
void  path_get_dirname(char *dest, UNUSED(const char *path)) { strcpy(dest, "."); }
void  plat_remove(char *path) { remove(path); }
void  path_normalize(UNUSED(char *path)) { }

void serial_set_next_inst(UNUSED(int ni)) { }
void board_led_set(UNUSED(int led), UNUSED(int on)) { }
void timer_add(UNUSED(pc_timer_t *timer), UNUSED(void (*callback)(void *priv)), UNUSED(void *priv), UNUSED(int start)) { }
void timer_enable(UNUSED(pc_timer_t *timer)) { }
void timer_disable(UNUSED(pc_timer_t *timer)) { }
void timer_on_auto(UNUSED(pc_timer_t *timer), UNUSED(double period)) { }

uint8_t         hd44780_bus_read(UNUSED(uint8_t e), UNUSED(int rs)) { return 0xff; }
void            hd44780_bus_write(UNUSED(uint8_t e), UNUSED(int rs), UNUSED(uint8_t val)) { }
const device_t *video_card_getdevice(UNUSED(int id)) { return NULL; }

void
io_handler(UNUSED(uint8_t set), UNUSED(uint16_t base), UNUSED(uint16_t size),
           UNUSED(uint8_t (*inb)(uint16_t addr, void *priv)), UNUSED(uint16_t (*inw)(uint16_t addr, void *priv)),
           UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)), UNUSED(void (*outb)(uint16_t addr, uint8_t val, void *priv)),
           UNUSED(void (*outw)(uint16_t addr, uint16_t val, void *priv)), UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)),
           UNUSED(void *priv))
{
}

void
io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size),
              UNUSED(uint8_t (*inb)(uint16_t addr, void *priv)), UNUSED(uint16_t (*inw)(uint16_t addr, void *priv)),
              UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)), UNUSED(void (*outb)(uint16_t addr, uint8_t val, void *priv)),
              UNUSED(void (*outw)(uint16_t addr, uint16_t val, void *priv)), UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)),
              UNUSED(void *priv))
{
}

static i386ex_csu_t *csu;

i386ex_csu_t *i386ex_get_csu(UNUSED(i386ex_t *dev)) { return csu; }
void          i386ex_set_comclk(UNUSED(i386ex_t *dev), UNUSED(double freq)) { }
void          i386ex_set_wdtout(UNUSED(i386ex_t *dev), UNUSED(void (*func)(void *priv)), UNUSED(void *priv)) { }
void          i386ex_wdtout_reset(UNUSED(void *priv)) { }

/* ---- The memory, as mem.c has it: the last mapping that the state lets through wins ------------ */

#define MAX_MAPPINGS (2 * TS3100_CARD_REPEATS + 16)
static mem_mapping_t *mappings[MAX_MAPPINGS];
static int            num_mappings;
static uint16_t       state[TS3X00_ADDR_SPACE / GRANULE];

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv),
                uint16_t (*read_w)(uint32_t addr, void *priv),
                uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    *map = (mem_mapping_t) { .enable = 1, .base = base, .size = size, .mask = 0xffffffff,
                             .read_b = read_b, .read_w = read_w, .read_l = read_l,
                             .write_b = write_b, .write_w = write_w, .write_l = write_l,
                             .exec = exec, .flags = flags, .priv = priv };
    if (num_mappings == MAX_MAPPINGS)
        fatal("too many mappings\n");
    mappings[num_mappings++] = map;
}

void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec) { map->exec = exec; }
void mem_mapping_set_mask(mem_mapping_t *map, uint32_t mask) { map->mask = mask; }

void
mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    map->enable = 1;
    map->base   = base;
    map->size   = size;
}

void
mem_set_access(UNUSED(uint8_t bitmap), UNUSED(int mode), uint32_t base, uint32_t size, uint16_t access)
{
    for (uint32_t i = base / GRANULE; i < ((base + size) / GRANULE); i++)
        state[i] = access;
}

void flushmmucache(void) { }
void mem_set_page_byte_masks(UNUSED(page_t *page), UNUSED(uint32_t mask_page)) { }
void mem_write_ramb_page(uint32_t addr, uint8_t val, UNUSED(page_t *page)) { ram[addr] = val; }
void mem_write_ramw_page(UNUSED(uint32_t addr), UNUSED(uint16_t val), UNUSED(page_t *page)) { }
void mem_write_raml_page(UNUSED(uint32_t addr), UNUSED(uint32_t val), UNUSED(page_t *page)) { }
void addreadlookup(UNUSED(uint32_t virt), UNUSED(uint32_t phys)) { }
void addwritelookup_remapped(UNUSED(uint32_t virt), UNUSED(uint32_t phys), UNUSED(uint32_t ram_addr)) { }

/* The mapping that answers at an address, or NULL. */
static mem_mapping_t *
answers(uint32_t addr, int write)
{
    uint16_t access = state[addr / GRANULE];
    uint16_t intern = write ? ACCESS_W_INTERNAL : ACCESS_R_INTERNAL;
    uint16_t romcs  = write ? ACCESS_W_ROMCS : ACCESS_R_ROMCS;

    if (access & (write ? ACCESS_W_DISABLED : ACCESS_R_DISABLED))
        return NULL;

    for (int i = num_mappings - 1; i >= 0; i--) {
        mem_mapping_t *m = mappings[i];

        if (!m->enable || (addr < m->base) || ((addr - m->base) >= m->size) || (write ? (m->write_b == NULL) : (m->read_b == NULL)))
            continue;
        if (access & intern) {
            if (!(m->flags & MEM_MAPPING_EXTERNAL))
                return m;
        } else if (!(m->flags & MEM_MAPPING_INTERNAL) &&
                   (!(m->flags & MEM_MAPPING_IS_ROM) || (!(access & romcs) == !(m->flags & MEM_MAPPING_ROMCS))))
            return m;
    }

    return NULL;
}

/* A byte as the processor reads it. On the card, it has to be what it would execute there. */
static int
rd(uint32_t addr)
{
    const mem_mapping_t *m = answers(addr, 0);
    int                  ret;

    if (m == NULL)
        return -1;
    ret = m->read_b(addr, m->priv);
    if (m->read_b == rom_read)
        CHECK(m->exec[(addr - m->base) & m->mask] == ret);

    return ret;
}

static void
wr(uint32_t addr, uint8_t val)
{
    const mem_mapping_t *m = answers(addr, 1);

    if (m != NULL)
        m->write_b(addr, val, m->priv);
}

/* ---- The tests --------------------------------------------------------------------------------- */

/* Bytes that tell where in an image they are from, and the card's from the flash's. */
static uint8_t
pattern(uint32_t offset, uint8_t seed)
{
    return (offset & 0xfff) ? (uint8_t) (offset ^ seed) : (uint8_t) ((offset >> 12) + seed);
}

#define FLASH(offset) pattern(offset, 0x5a)
#define CARD(offset)  pattern(offset, 0x93)

static void
make_image(uint32_t size)
{
    FILE *fp = fopen(IMAGE, "wb");

    if (fp == NULL)
        fatal("%s can not be written\n", IMAGE);
    for (uint32_t i = 0; i < size; i++)
        fputc(CARD(i), fp);
    fclose(fp);
}

static ts3x00_t *
start(const device_t *dev, const ts3x00_model_t *model)
{
    ts3x00_t *board;

    num_mappings = 0;
    memset(state, 0, sizeof(state));
    rom      = boot_image;
    biosmask = sizeof(boot_image) - 1;
    mem_size = model->wrap ? 512 : 8192;
    csu      = i386ex_csu_init(NULL);
    board    = ts3x00_dev_init(dev);
    ts3x00_board_init(board, model, NULL);

    return board;
}

static void
stop(ts3x00_t *board)
{
    ts3x00_dev_close(board);
    i386ex_csu_close(csu);
}

static void
start_stop(void)
{
    stop(start(&ts3100_device, &ts3100_model));
}

static void
chip_select(int num, uint16_t adl, uint16_t adh, uint16_t mskl, uint16_t mskh)
{
    uint16_t port = CS0ADL + (num * 8);

    i386ex_csu_writew(port + 4, 0x0000, csu);
    i386ex_csu_writew(port + 0, adl, csu);
    i386ex_csu_writew(port + 2, adh, csu);
    i386ex_csu_writew(port + 6, mskh, csu);
    i386ex_csu_writew(port + 4, mskl, csu);
}

static void
ucs(uint16_t adl, uint16_t adh, uint16_t mskl, uint16_t mskh)
{
    chip_select(I386EX_CSU_UCS, adl, adh, mskl, mskh);
}

/* 1 MB at UCS_BASE, as the BIOS has it once it runs from its shadow. */
static void
bios_ucs(void)
{
    ucs(0x0507, 0x0340, 0xfc01, 0x000f);
}

/* A command to an Am29F040, with the lower 512k of a megabyte or the upper one. */
static void
command(uint32_t base, uint8_t val)
{
    wr(base + 0x5555, 0xaa);
    wr(base + 0x2aaa, 0x55);
    wr(base + 0x5555, val);
}

static void
test_without(void)
{
    ts3x00_t *board;

    card    = 0;
    card_fn = IMAGE;
    make_image(0x10000);
    board = start(&ts3100_device, &ts3100_model);
    CHECK(board->card_rom == NULL);

    /* From reset on, all there is is the flash. */
    for (uint32_t i = 0; i < FLASH_SIZE; i += 0x1234)
        CHECK((rd(i) == FLASH(i)) && (rd(0x3f80000 + i) == FLASH(i)));
    bios_ucs();
    for (uint32_t i = 0; i < FLASH_SIZE; i += 0x1234)
        CHECK((rd(UCS_BASE + i) == FLASH(i)) && (rd(UCS_BASE + FLASH_SIZE + i) == FLASH(i)));
    CHECK((rd(0xe1000) == FLASH(0x61000)) && (rd(0x1e1000) == FLASH(0x61000)));
    CHECK(rd(0xd0000) == -1);
    stop(board);
}

static void
test_sizes(void)
{
    card     = 1;
    card_fn  = IMAGE;
    warnings = 0;
    for (uint32_t size = TS3100_CARD_ROM_MIN; size <= TS3100_CARD_ROM_MAX; size <<= 1) {
        ts3x00_t *board;

        make_image(size);
        CHECK(ts3100_card_image_fits("1", IMAGE));
        board = start(&ts3100_device, &ts3100_model);

        /* The processor starts from the card, in the last 16 bytes of its address space. */
        CHECK(rd(0x3fffff0) == CARD(size - 16));
        CHECK((rd(0) == FLASH(0)) && (rd(0x3f00000) == FLASH(0)));

        bios_ucs();
        for (uint32_t i = 0; i < FLASH_SIZE; i += 0x800) {
            CHECK(rd(UCS_BASE + i) == FLASH(i));
            CHECK(rd(UCS_BASE + FLASH_SIZE + i) == CARD(i & (size - 1)));
        }
        CHECK((rd(UCS_BASE + 0x7ffff) == FLASH(0x7ffff)) && (rd(UCS_BASE + 0xfffff) == CARD(size - 1)));

        /* The DOS-ROM area is on BUCS# without UCS# too, in every megabyte. A19 is high there, so it is the card's,
           and as on the rest of it, nothing takes a write. Nothing else there is on BUCS#. */
        for (uint32_t i = 0x60000; i < 0x70000; i += 0x800) {
            for (uint32_t j = 0; j < TS3X00_ADDR_SPACE; j += 0x100000)
                CHECK(rd(j + FLASH_SIZE + i) == CARD(i & (size - 1)));
            CHECK((answers(FLASH_SIZE + i, 1) == NULL) && (answers(0x100000 + FLASH_SIZE + i, 1) == NULL));
        }
        CHECK((rd(0xdffff) == -1) && (rd(UCS_BASE - 0x30000) == -1));
        stop(board);
    }
    CHECK(warnings == 0);
}

/* Only A19 counts, wherever and however big the select is. */
static void
test_select(void)
{
    ts3x00_t            *board;
    const mem_mapping_t *m;

    card    = 1;
    card_fn = IMAGE;
    make_image(0x20000);
    board = start(&ts3100_device, &ts3100_model);

    /* 1 MB at 0x3f00000, then 2 MB at 0x3400000. */
    ucs(0x0507, 0x03f0, 0xfc01, 0x000f);
    CHECK((rd(0x3f01000) == FLASH(0x1000)) && (rd(0x3f81000) == CARD(0x1000)));
    CHECK((rd(UCS_BASE) != FLASH(0)) && (rd(UCS_BASE + 0x91000) != CARD(0x11000)));
    ucs(0x0507, 0x0340, 0xfc01, 0x001f);
    for (uint32_t i = 0; i < 0x200000; i += 0x100000)
        CHECK((rd(UCS_BASE + i + 0x1000) == FLASH(0x1000)) && (rd(UCS_BASE + i + 0x91000) == CARD(0x11000)));

    /* The wider reads. */
    m = answers(UCS_BASE + 0x80004, 0);
    CHECK(m->read_w(UCS_BASE + 0x80004, m->priv) == (CARD(4) | (CARD(5) << 8)));
    CHECK(m->read_l(UCS_BASE + 0x80004, m->priv) == (CARD(4) | (CARD(5) << 8) | (CARD(6) << 16) | ((uint32_t) CARD(7) << 24)));
    stop(board);
}

static void
test_writes(void)
{
    ts3x00_t *board;

    card    = 1;
    card_fn = IMAGE;
    make_image(0x10000);
    board = start(&ts3100_device, &ts3100_model);

    /* The BIOS copies itself to the DRAM below it. From the card, the flash sees nothing of that. */
    command(0xf0000, 0x90);
    CHECK(ram[0x75555] == 0x90);
    CHECK((rd(0) == FLASH(0)) && (rd(1) == FLASH(1)));
    CHECK(rd(0xf5555) == CARD(0x5555));

    /* No mapping takes writes for the ROM: one that did would let DMA change it. In its last 64k, they go to
       the DRAM that the BIOS runs from, as without the card. */
    bios_ucs();
    CHECK(rd(0xf5555) == 0x90);
    for (uint32_t i = 0; i < FLASH_SIZE; i += GRANULE)
        CHECK((answers(UCS_BASE + FLASH_SIZE + i, 1) == ((i < 0x70000) ? NULL : &board->ram_mapping)) &&
              (answers(UCS_BASE + i, 1) != NULL));

    /* Commands to the ROM do nothing to either... */
    command(UCS_BASE + FLASH_SIZE, 0x80);
    wr(UCS_BASE + FLASH_SIZE + 0x5555, 0xaa);
    wr(UCS_BASE + FLASH_SIZE + 0x2aaa, 0x55);
    wr(UCS_BASE + FLASH_SIZE + 0x10000, 0x30);
    for (uint32_t i = 0; i < FLASH_SIZE; i += 0x1234)
        CHECK((rd(UCS_BASE + i) == FLASH(i)) && (rd(UCS_BASE + FLASH_SIZE + i) == CARD(i & 0xffff)));

    /* ...and to the flash, they erase a sector of 64k and write a byte to it. */
    command(UCS_BASE, 0x80);
    wr(UCS_BASE + 0x5555, 0xaa);
    wr(UCS_BASE + 0x2aaa, 0x55);
    wr(UCS_BASE + 0x10000, 0x30);
    for (uint32_t i = 0; i < 0x10000; i += 0x123)
        CHECK(rd(UCS_BASE + 0x10000 + i) == 0xff);
    command(UCS_BASE, 0xa0);
    wr(UCS_BASE + 0x12345, 0x42);
    CHECK((rd(UCS_BASE + 0x12345) == 0x42) && (rd(UCS_BASE + 0x12346) == 0xff));
    CHECK((rd(UCS_BASE + 0xffff) == FLASH(0xffff)) && (rd(UCS_BASE + 0x20000) == FLASH(0x20000)));
    CHECK(rd(UCS_BASE + FLASH_SIZE + 0x12345) == CARD(0x2345));
    stop(board);

    /* Without the card, the flash does see the BIOS copy itself. */
    card  = 0;
    board = start(&ts3100_device, &ts3100_model);
    command(0xf0000, 0x90);
    CHECK(ram[0x75555] == 0x90);
    CHECK((rd(0) == 0x01) && (rd(1) == 0xa4)); /* The ID of an Am29F040. */
    stop(board);
}

/* The onboard expansion socket is on CS4#, which the card does not see. */
static void
test_socket(void)
{
    card_fn = IMAGE;
    make_image(0x20000);
    remove(DOC_FILE);
    chip = DOC_2000(8);
    for (card = 0; card < 2; card++) {
        ts3x00_t *board = start(&ts3100_device, &ts3100_model);

        CHECK((board->doc != NULL) && ((board->card_rom != NULL) == card));
        CHECK(rd(0xd8000) == (card ? CARD(0x18000) : FLASH(0x58000))); /* UCS# still has all of the memory. */
        bios_ucs();
        CHECK(rd(0xd8000) == -1);

        /* 8k at 0xD8000, as the BIOS has it. */
        chip_select(4, 0x8503, 0x000d, 0x1c01, 0x0000);
        CHECK((rd(0xd8000) == 0x55) && (rd(0xd8001) == 0xaa) && (rd(0xd7fff) == -1) && (rd(0xda000) == -1));
        CHECK(rd(0xd9000) == 0x00);
        wr(0xd9002, 0x85);
        wr(0xd9002, 0x85);
        CHECK(rd(0xd9000) == 0x20);

        /* All the rest is where it is without it. */
        for (uint32_t i = 0; i < FLASH_SIZE; i += 0x1234) {
            CHECK(rd(UCS_BASE + i) == FLASH(i));
            CHECK(rd(UCS_BASE + FLASH_SIZE + i) == (card ? CARD(i & 0x1ffff) : FLASH(i)));
        }
        for (uint32_t i = 0x60000; i < 0x70000; i += 0x800)
            CHECK(rd(FLASH_SIZE + i) == (card ? CARD(i & 0x1ffff) : FLASH(i)));

        /* In the DOS-ROM area, and then where UCS# selects the flash, and the card's ROM. */
        chip_select(4, 0x0503, 0x000e, 0x1c01, 0x0000);
        CHECK((rd(0xe0000) == 0x55) && (rd(0xe2000) == (card ? CARD(0x2000) : FLASH(0x62000))) && (rd(0xd8000) == -1));
        chip_select(4, 0x0503, 0x0340, 0x1c01, 0x0000);
        CHECK((rd(UCS_BASE) == FLASH(0)) && (rd(0xe0000) == (card ? CARD(0) : FLASH(0x60000))));
        chip_select(4, 0x0503, 0x0348, 0x1c01, 0x0000);
        CHECK(rd(UCS_BASE + FLASH_SIZE) == (card ? CARD(0) : FLASH(0)));
        stop(board);
    }
    chip = 0;
    remove(DOC_FILE);
}

/* The same for the SRAM, which the BIOS has as 32k at 0xD8000. */
static void
test_socket_sram(void)
{
    card_fn = IMAGE;
    make_image(0x20000);
    remove(SRAM_FILE);
    chip = TS3X00_CHIP_SRAM;
    for (card = 0; card < 2; card++) {
        ts3x00_t *board = start(&ts3100_device, &ts3100_model);

        CHECK((board->sram != NULL) && ((board->card_rom != NULL) == card) && (ts3x00_read(0x75, board) == 0x01));
        bios_ucs();
        chip_select(4, 0x8503, 0x000d, 0x7c01, 0x0000);
        for (uint32_t i = 0; i < TS3X00_SRAM_SIZE; i++) {
            CHECK(rd(0xd8000 + i) == (card ? (uint8_t) (i * 7) : 0x00)); /* What is in it stays when the card is put in. */
            wr(0xd8000 + i, i * 7);
        }
        for (uint32_t i = 0; i < FLASH_SIZE; i += 0x1234) {
            CHECK(rd(UCS_BASE + i) == FLASH(i));
            CHECK(rd(UCS_BASE + FLASH_SIZE + i) == (card ? CARD(i & 0x1ffff) : FLASH(i)));
        }
        CHECK((rd(0xdffff) == (uint8_t) (0x7fff * 7)) && (rd(0xe0000) == (card ? CARD(0) : FLASH(0x60000))));
        stop(board);
    }
    chip = 0;
    remove(SRAM_FILE);
}

/* Without a usable image, the board is as without the card. It tells so once for each file, until the card works
   or is taken out. The settings tell too. */
static void
test_unusable(void)
{
    static const uint32_t sizes[] = { 0, 1, 0x1000, 0x1fff, 0x2001, 0x3000, 0x7ffff, 0x80001, 0x100000 };
    ts3x00_t             *board;

    card     = 1;
    card_fn  = IMAGE;
    warnings = 0;
    for (size_t i = 0; i < (sizeof(sizes) / sizeof(sizes[0])); i++) {
        make_image(sizes[i]);
        CHECK(!ts3100_card_image_fits("1", IMAGE));
        board = start(&ts3100_device, &ts3100_model);
        CHECK((board->card_rom == NULL) && (rd(0x3fffff0) == FLASH(0x7fff0)));
        stop(board);
    }
    CHECK(warnings == 1);

    remove(IMAGE);
    CHECK(!ts3100_card_image_fits("1", IMAGE));
    start_stop();
    CHECK(warnings == 1);
    card_fn = "";
    start_stop();
    card_fn = NULL;
    start_stop();
    CHECK(warnings == 2);
    card_fn = IMAGE;
    make_image(TS3100_CARD_ROM_MIN);
    start_stop();
    CHECK(warnings == 2);
    remove(IMAGE);
    start_stop();
    start_stop();
    CHECK(warnings == 3);
    card = 0;
    start_stop();
    card = 1;
    start_stop();
    start_stop();
    CHECK(warnings == 4);
}

/* The card is off unless it is asked for, and only the TS-3100 can have it. Its settings come after those
   that all of the boards have. */
static void
test_boards(void)
{
    const device_config_t *cfg = ts3100_config;
    ts3x00_t              *board;
    int                    num = 0;

    for (; ts3x00_config[num].type != CONFIG_END; num++)
        CHECK((ts3x00_config[num].type == cfg[num].type) && !strcmp(ts3x00_config[num].name, cfg[num].name));
    CHECK((cfg[num].type == CONFIG_GROUP) && !strcmp(cfg[num + 1].name, "rom_card"));

    while ((cfg->type != CONFIG_END) && strcmp(cfg->name, "rom_card"))
        cfg++;
    CHECK((cfg->type == CONFIG_BINARY) && (cfg->default_int == 0));
    cfg++;
    CHECK((cfg->type == CONFIG_FNAME) && !strcmp(cfg->name, "rom_card_fn") && !strcmp(cfg->depends_on, "rom_card"));
    CHECK((cfg->applies == ts3100_card_is_in) && cfg->applies("1") && !cfg->applies("0") && (cfg->fits == ts3100_card_image_fits));
    for (cfg = ts3x00_config; cfg->type != CONFIG_END; cfg++)
        CHECK(strncmp(cfg->name, "rom_card", 8));

    card    = 1;
    card_fn = IMAGE;
    make_image(0x10000);
    for (int i = 0; i < 2; i++) {
        board = start(&ts3x00_device, i ? &ts3400_model : &ts3200_model);
        CHECK(board->card_rom == NULL);
        stop(board);
    }
}

int
main(void)
{
    ram   = calloc(1, 8 << 20);
    pages = calloc(TS3X00_ADDR_SPACE >> 12, sizeof(page_t));
    for (uint32_t i = 0; i < FLASH_SIZE; i++)
        boot_image[i] = FLASH(i);

    test_without();
    test_sizes();
    test_select();
    test_writes();
    test_socket();
    test_socket_sram();
    test_unusable();
    test_boards();

    remove(IMAGE);
    free(pages);
    free(ram);
    if (!failures)
        puts("TS-3100 ROM card: all tests passed");

    return !!failures;
}
