#include "../../src/device/isamem_everex.c"
#include <86box/timer.h>
#include <86box/nvr.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

uint32_t mem_size = 640, isa_mem_size;
CPU_DEFINE_TEST_STUB_INIT(._is286 = 1);
static int cfg_size = 2048, cfg_base = 0x33a0, cfg_conv = 512, cfg_ext = 256, cfg_ext_start = 1024;
static uint16_t installed_base, installed_size;
static uint8_t (*io_read)(uint16_t, void *);
static void (*io_write)(uint16_t, uint8_t, void *);
static void *io_priv;

int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "size")) return cfg_size;
    if (!strcmp(name, "conv_start")) return cfg_conv;
    if (!strcmp(name, "ext_size")) return cfg_ext;
    if (!strcmp(name, "ext_start")) return cfg_ext_start;
    if (!strcmp(name, "width")) return 16;
    CHECK(0);
    return 0;
}

int device_get_config_hex16(const char *name) { CHECK(!strcmp(name, "base")); return cfg_base; }
void *log_open(const char *name) { (void) name; return NULL; }
void log_close(void *priv) { (void) priv; }
void log_out(void *priv, const char *fmt, va_list ap) { (void) priv; (void) fmt; (void) ap; }
void log_warning(void *priv, const char *fmt, ...) { (void) priv; (void) fmt; }
void fatal(UNUSED(const char *fmt), ...) { abort(); }
int device_get_instance(void) { return 1; }

void *
device_add_inst_params(const device_t *dev, int inst, void *params)
{
    CHECK(dev == &nmc93cxx_device);
    CHECK(inst == device_get_instance() + 12);
    CHECK(((nmc93cxx_eeprom_params_t *) params)->type == NMC_93C46_x16_64);
    device_t child = *dev;
    child.local = (uintptr_t) params;
    return child.init(&child);
}

/* Keep the EEPROM in memory. Reading it requires no programming timer. */
FILE *nvr_fopen(UNUSED(char *name), UNUSED(char *mode)) { return NULL; }
void timer_on_auto(UNUSED(pc_timer_t *timer), UNUSED(double period)) { abort(); }

void
timer_add(UNUSED(pc_timer_t *timer), UNUSED(void (*callback)(void *)), UNUSED(void *priv), int start)
{
    CHECK(!start);
}

void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
              uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
              void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) inw; (void) inl; (void) outw; (void) outl;
    installed_base = base; installed_size = size;
    io_read = inb; io_write = outb; io_priv = priv;
}

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *),
                uint8_t *exec, uint32_t flags, void *priv)
{
    (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl;
    (void) exec; (void) flags; (void) priv;
    map->base = base; map->size = size; map->enable = 1;
}
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{ map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *ptr) { map->exec = ptr; }
void mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access)
{ (void) bitmap; (void) mode; (void) base; (void) size; (void) access; }

static void test_outb(unsigned reg, uint8_t val) { io_write(installed_base + reg, val, io_priv); }
static uint8_t test_inb(unsigned reg) { return io_read(installed_base + reg, io_priv); }
static void test_outw(unsigned reg, uint16_t val) { test_outb(reg, val); test_outb(reg + 1, val >> 8); }
static uint16_t test_inw(unsigned reg) { uint16_t lo = test_inb(reg); return lo | (test_inb(reg + 1) << 8); }

static uint16_t
read_eeprom_word(uint8_t address)
{
    /* Start bit, READ opcode and six address bits, with CS asserted. */
    uint16_t command = 0x180 | address;
    uint16_t word    = 0;

    for (int i = 8; i >= 0; i--) {
        uint8_t pins = 2 | (((command >> i) & 1) << 2);
        test_outb(15, pins);
        test_outb(15, pins | 1);
    }
    CHECK(!(test_inb(13) & 1));
    for (int i = 0; i < 16; i++) {
        test_outb(15, 2);
        test_outb(15, 3);
        word = (word << 1) | (test_inb(13) & 1);
    }
    test_outb(15, 0);
    /* The setup utility receives the low byte first. */
    return (word >> 8) | (word << 8);
}

static void
close_ev178(everex_t *dev)
{
    nmc93cxx_device.close(dev->eeprom);
    everex_close(dev);
}

int
main(void)
{
    everex_t *dev = everex_init(&ev178_device);
    CHECK(installed_base == 0x33a0 && installed_size == 16);
    CHECK((test_inb(13) & 0xfe) == 6 && test_inb(14) == 8);
    CHECK(test_inb(13) & 1);
    CHECK(read_eeprom_word(1) == 0x0906);
    CHECK(read_eeprom_word(2) == 0);
    CHECK(read_eeprom_word(0x3f) == 0x0178);
    CHECK(dev->conv.active && dev->ext.active);

    /* EMM's latch and auto-increment detection probe. */
    test_outb(0, (uint8_t) ~test_inb(0));
    CHECK(test_inb(0) == 0xff);
    uint16_t index = test_inw(0);
    (void) test_inw(4);
    CHECK(test_inw(0) == ((index + 1) & 0xfff));

    /* Program two pages just as EMM does and switch into virtual mode. */
    test_outw(0, 0x30);
    test_outw(4, 17);
    test_outw(4, 18);
    CHECK(test_inw(0) == 0x32);
    test_outb(7, 2);
    CHECK(!dev->conv.active && !dev->ext.active);
    CHECK(dev->win[0x20].ptr == dev->ram);
    CHECK(dev->win[0x40].ptr == dev->ram + 8 * EV_PG);
    CHECK(dev->win[0x30].ptr == dev->ram + 17 * EV_PG);
    ev_writeb(0xc0000, 0x5a, &dev->win[0x30]);
    CHECK(dev->ram[17 * EV_PG] == 0x5a);
    CHECK(dev->win[0x31].ptr == dev->ram + 18 * EV_PG);

    /* Non-incrementing data, inhibit bit, missing RAM, and bank isolation. */
    test_outw(0, 0x30);
    test_outw(2, 0x800);
    CHECK(test_inw(0) == 0x30 && !dev->win[0x30].active);
    test_outw(2, 0x180);
    CHECK(!dev->win[0x30].active);
    test_outw(0, 0x430);
    test_outw(2, 4);
    CHECK(!dev->win[0x30].active);
    test_outb(6, 1);
    CHECK(dev->win[0x30].ptr == dev->ram + 4 * EV_PG);
    test_outb(6, 0);
    CHECK(!dev->win[0x30].active);
    test_outw(0, 0xfff);
    test_outw(4, 0x123);
    CHECK(test_inw(0) == 0);
    test_outw(0, 0xfff);
    CHECK(test_inw(4) == 0x123 && test_inw(0) == 0);

    test_outb(7, 0);
    CHECK(dev->conv.active && dev->ext.active && !dev->win[0x30].active);

    /* EMM probes up to 512 pages, including addresses beyond installed RAM. */
    test_outb(7, 2);
    int found = 0;
    for (int page = 0; page < 512; page++) {
        test_outw(0, 0x30);
        test_outw(2, (uint16_t) page);
        ev_writew(0xc0000, 0x1234, &dev->win[0x30]);
        if (ev_readw(0xc0000, &dev->win[0x30]) == 0x1234)
            found++;
    }
    CHECK(found == 128);
    close_ev178(dev);

    cfg_conv = 0;
    cfg_ext = 0;
    cfg_size = 2048;
    dev = everex_init(&ev178_device);
    CHECK(dev->conv.active && dev->conv.addr == 0 && dev->conv.size == (640u << 10));
    close_ev178(dev);

    cfg_base = 0x258;
    cfg_conv = -1;
    cfg_ext = 0;
    cfg_size = 16384;
    dev = everex_init(&ev178_device);
    CHECK(installed_base == 0x33a0 && dev->ram_size == (8192u << 10));
    /* With no linear memory EMM must skip, not enter, its base-fill loop. */
    CHECK(!dev->conv.active);
    CHECK((test_inb(13) & 0xfe) == 0 && ((test_inb(14) >> 1) * 8) > 40);
    CHECK(read_eeprom_word(2) == 3);
    close_ev178(dev);

    cfg_size = 8192;
    cfg_ext_start = 15360;
    cfg_ext = 2048;
    dev = everex_init(&ev178_device);
    CHECK(dev->ext.size == (1024u << 10));
    CHECK((test_inb(13) & 0xfe) == 16 && test_inb(14) == 240);
    close_ev178(dev);

    cfg_size = 2048;
    cfg_ext = 0;
    dev = everex_init(&ev158a_device);
    CHECK(dev->set[0].base == 0x258);
    ev158_out(0x258, 0x81, dev);
    CHECK(dev->set[0].win[0].ptr == dev->ram + EV_PG);
    CHECK(dev->set[0].win[0].addr == 0xd0000);
    ev158_out(0x8259, 0x80, dev);
    CHECK(dev->set[0].win[0].addr == 0xe0000);
    ev158_out(0x258, 0, dev);
    CHECK(!dev->set[0].win[0].active);
    everex_close(dev);

    /* Scanning EMS must not write through to conventional backfill. */
    cfg_size = 8192;
    cfg_conv = 256;
    dev = everex_init(&ev158a_device);
    CHECK(dev->conv.active && dev->conv.size == (384u << 10));
    CHECK(dev->nsets == 4);
    memset(dev->ram, 0x5a, dev->conv.size);
    found = 0;
    for (int s = 0; s < dev->nsets; s++) {
        for (int page = 0; page < 128; page++) {
            ev158_out(dev->set[s].base, 0x80 | page, dev);
            ev_win_t *win = &dev->set[s].win[0];
            if (win->active) {
                CHECK(win->ptr == dev->ram + dev->conv.size + found * EV_PG);
                ev_writeb(win->addr, 0xa5, win);
                found++;
            }
        }
    }
    CHECK(found == 488);
    for (uint32_t i = 0; i < dev->conv.size; i++)
        CHECK(dev->ram[i] == 0x5a);
    everex_close(dev);

    /* A partial linear page cannot also be mapped as EMS. */
    cfg_size = 2048;
    cfg_conv = -1;
    cfg_ext_start = 1024;
    cfg_ext = 1;
    dev = everex_init(&ev158a_device);
    ev158_out(0x258, 0x80, dev);
    CHECK(dev->set[0].win[0].ptr == dev->ram + EV_PG);
    everex_close(dev);

    /* EMS starts immediately after all conventional and extended RAM. */
    cfg_size = 10240;
    cfg_ext = 2304;
    dev = everex_init(&ev158a_device);
    CHECK(dev->nsets == 4 && dev->ems_page_offset == 144);
    CHECK(dev->set[0].base == 0x258 && dev->set[3].base == 0x2b8);
    ev158_out(0x258, 0x80, dev);
    CHECK(dev->set[0].win[0].ptr == dev->ram + (2304u << 10));
    ev158_out(0x258, 0x90, dev);
    CHECK(dev->set[0].win[0].ptr == dev->ram + (2560u << 10));
    ev158_out(0x268, 0x80, dev);
    CHECK(dev->set[1].win[0].ptr == dev->ram + (4352u << 10));
    everex_close(dev);

    cfg_conv = 256;
    dev = everex_init(&ev158a_device);
    CHECK(dev->nsets == 4 && dev->ems_page_offset == 168);
    ev158_out(0x258, 0x80, dev);
    CHECK(dev->set[0].win[0].ptr == dev->ram + (2688u << 10));
    everex_close(dev);

    cfg_conv = -1;
    cfg_ext = 8192;
    dev = everex_init(&ev158a_device);
    CHECK(dev->nsets == 1 && dev->ems_page_offset == 512);
    ev158_out(0x258, 0x80, dev);
    CHECK(dev->set[0].win[0].ptr == dev->ram + (8192u << 10));
    everex_close(dev);

    cfg_ext = 10240;
    dev = everex_init(&ev158a_device);
    CHECK(dev->nsets == 0);
    everex_close(dev);
    return 0;
}
