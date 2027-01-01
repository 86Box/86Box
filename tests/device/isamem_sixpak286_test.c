/* Exercise the SixPak 286 through the ports used by SMART6, INSTALL and REMM. */
#include "../../src/device/isamem_sixpak286.c"

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

CPU_DEFINE_TEST_STUB_INIT(._is286 = 1);

static struct {
    uint8_t (*read)(uint16_t, void *);
    void (*write)(uint16_t, uint8_t, void *);
    void (*writew)(uint16_t, uint16_t, void *);
    void *priv;
} ports[65536];

static mem_mapping_t *maps[SP286_WINDOWS + 3];
static int            count;

int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "size"))
        return 4096;
    CHECK(!strcmp(name, "board"));
    return 4;
}

FILE *
nvr_fopen(char *name, UNUSED(char *mode))
{
    CHECK(!strcmp(name, "a6pak286_4.nvr"));
    return NULL;
}

void
io_handler(uint8_t set, uint16_t base, uint16_t size,
           uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *),
           uint32_t (*rl)(uint16_t, void *), void (*wb)(uint16_t, uint8_t, void *),
           void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *priv)
{
    CHECK(!rw && !rl && !wl);
    for (int i = base; i < base + size; i++) {
        ports[i].read   = set ? rb : NULL;
        ports[i].write  = set ? wb : NULL;
        ports[i].writew = set ? ww : NULL;
        ports[i].priv   = priv;
    }
}

static uint8_t
read_port(uint16_t port)
{
    CHECK(ports[port].read);
    return ports[port].read(port, ports[port].priv);
}

static void
write_port(uint16_t port, uint8_t val)
{
    CHECK(ports[port].write);
    ports[port].write(port, val, ports[port].priv);
}

static void
write_word(uint16_t port, uint16_t val)
{
    if (ports[port].writew)
        ports[port].writew(port, val, ports[port].priv);
    else {
        write_port(port, val & 0xff);
        write_port(port + 1, val >> 8);
    }
}

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *),
                uint8_t *exec, uint32_t flags, void *priv)
{
    CHECK(count < SP286_WINDOWS + 3);
    maps[count++] = map;
    map->base = base; map->size = size; map->enable = !!size;
    map->read_b = rb; map->read_w = rw; map->read_l = rl;
    map->write_b = wb; map->write_w = ww; map->write_l = wl;
    map->exec = exec; map->flags = flags; map->priv = priv;
}

void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{ map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *ptr) { map->exec = ptr; }
void mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access)
{ (void) bitmap; (void) mode; (void) base; (void) size; (void) access; }

/* Later mappings win, as in mem_mapping_recalc(). */
static mem_mapping_t *
active(uint32_t addr)
{
    for (int i = count - 1; i >= 0; i--) {
        mem_mapping_t *m = maps[i];
        if (m->enable && (addr - m->base < m->size))
            return m;
    }
    return NULL;
}

static void
serial_byte(uint8_t value)
{
    for (int bit = 0; bit < 8; bit++)
        write_port(0x2c9, ((value >> bit) & 1) << 3);
}

int
main(void)
{
    /* SMART6 All Expanded on a 256 KB machine, 4 MB card, jumper E12. */
    static const uint8_t record[] = {
        0x06, 0x77, 0x74, 0x00, 0x10, 0x1f, 0x34, 0x02, 0x0a,
        0x20, 0x06, 0x77, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
    };
    sp286_t      *dev = sixpak286_device.init(&sixpak286_device);
    mem_mapping_t ega = { 0 };

    CHECK(!ports[0x218].write && !ports[0x258].write);
    CHECK((dev->nv[0].data[0] >> 3) != sp286_checksum(dev->nv[0].data));
    mem_mapping_add(&ega, 0xc0000, 0x8000, NULL, NULL, NULL, NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, NULL);
    for (size_t i = 0; i < sizeof(sp286_key); i++)
        serial_byte(sp286_key[i]);
    for (size_t i = 0; i < sizeof(record); i++)
        serial_byte(record[i]);
    CHECK(read_port(0x4219) == 4 && read_port(0x8219) == 0x2f);
    CHECK(active(0x40000) == &dev->lin_conv && active(0x9ffff) == &dev->lin_conv);

    /* SMART6 probes unused video space with byte-wide compatible registers. */
    write_port(0x219, 0xa8);
    write_port(0x218, 0x2a);
    CHECK(!read_port(0x218) && !active(0xa0000));
    write_port(0x218, 0x98);
    CHECK(active(0xa0000)->exec == dev->ram + 0x60000);
    write_port(0x218, 0);
    CHECK(!active(0xa0000));

    /* INSTALL writes byte indices before enabling the mapper. They must
       not turn its zero-based page numbers into conventional aliases. */
    for (int i = 0; i < 24; i++) {
        write_port(0xc218, 4 * i);
        write_port(0xc219, 0);
        write_word(0x218, 2 + 4 * i);
    }
    write_word(0x8218, 0x8040);
    CHECK(active(0x40000) == &dev->lin_conv);
    CHECK(active(0x80000) == &dev->lin_conv);
    CHECK(active(0x9ffff) == &dev->lin_conv);
    write_word(0x8218, 0x0040);

    /* REMM preloads 24 conventional pages before enabling the mapper. */
    for (int i = 0; i < 24; i++) {
        lin_writeb(0x40000 + i * SP286_PAGE, i + 1, dev);
        write_word(0xc218, 0x40 + 4 * i);
        write_word(0x218, 2 + 4 * i);
    }
    CHECK(read_port(0x219) == 0xa8 && active(0x40000) == &dev->lin_conv);
    write_word(0x8218, 0x0020);
    write_word(0x8218, 0x9040);
    for (int i = 0; i < 24; i++) {
        uint32_t       addr = 0x40000 + i * SP286_PAGE;
        mem_mapping_t *m    = active(addr);
        CHECK(m == &dev->win[16 + i].mapping);
        CHECK(m->read_b(addr, m->priv) == i + 1);
    }

    /* REMM's probe at C4000h and INSTALL's independent per-base sizing. */
    CHECK(active(0xc4000) == &ega);
    write_port(0xc218, 0xc4);
    write_port(0xc219, 0);
    write_word(0x218, 0x1fe);
    mem_mapping_t *m = active(0xc4000);
    CHECK(m && m->exec == dev->ram + SP286_BASE_RAM - SP286_PAGE);
    m->write_w(0xc4000, 0x55aa, m->priv);
    CHECK(m->read_w(0xc4000, m->priv) == 0x55aa);
    write_word(0x218, 0x202);
    CHECK(active(0xc4000) == &ega);
    write_word(0x8258, 0x8040);
    write_word(0xc258, 0x01c4);
    write_word(0x258, 2);
    CHECK(active(0xc4000) == &ega);
    write_word(0x8258, 0x0120);
    CHECK(active(0xc4000)->exec == dev->ram + SP286_BASE_RAM);
    write_word(0x258, 0);
    CHECK(active(0xc4000) == &ega);
    sixpak286_device.close(dev);
    return 0;
}
