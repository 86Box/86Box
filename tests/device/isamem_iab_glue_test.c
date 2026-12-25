#include "../../src/device/isamem_iab.c"

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

uint32_t mem_size = 512, isa_mem_size;
CPU_DEFINE_TEST_STUB_INIT(._is286 = 1);
static int cfg_size = 2048, cfg_conv = 512, cfg_ext_start = 1024, cfg_ext_size = 512;
static int warnings, mappings;

int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "size")) return cfg_size;
    if (!strcmp(name, "conv_start")) return cfg_conv;
    if (!strcmp(name, "ext_start")) return cfg_ext_start;
    if (!strcmp(name, "ext_size")) return cfg_ext_size;
    CHECK(0);
    return 0;
}

int device_get_config_hex16(const char *name) { CHECK(!strcmp(name, "base")); return 0x258; }
int device_get_instance(void) { return 1; }
void *log_open(const char *name) { (void) name; return NULL; }
void log_close(void *priv) { (void) priv; }
void log_warning(void *priv, const char *fmt, ...) { (void) priv; (void) fmt; warnings++; }
FILE *nvr_fopen(char *name, char *mode) { (void) name; (void) mode; return NULL; }

void
io_handler(uint8_t set, uint16_t base, uint16_t size,
           uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
           uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
           void (*outw)(uint16_t, uint16_t, void *),
           void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) set; (void) base; (void) size; (void) inb; (void) inw; (void) inl;
    (void) outb; (void) outw; (void) outl; (void) priv;
}

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *),
                uint8_t *exec, uint32_t flags, void *priv)
{
    map->base = base; map->size = size; map->enable = 1;
    map->read_b = rb; map->read_w = rw; map->read_l = rl;
    map->write_b = wb; map->write_w = ww; map->write_l = wl;
    map->exec = exec; map->flags = flags; map->priv = priv;
    mappings++;
}

void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *ptr) { map->exec = ptr; }
void mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access)
{ (void) bitmap; (void) mode; (void) base; (void) size; (void) access; }

static void
test_at_mappings(void)
{
    iab_t *dev = iab_init(&iab_at_device);
    CHECK(dev != NULL);
    CHECK(dev->conv_mapping.enable && dev->conv_mapping.base == 0x80000);
    CHECK(dev->conv_mapping.size == 128 * 1024 && dev->conv_mapping.write_w);
    CHECK(dev->ext_mapping.enable && dev->ext_mapping.base == 0x100000);
    CHECK(dev->ext_mapping.size == 512 * 1024 && isa_mem_size == 640);

    dev->conv_mapping.write_b(0x80003, 0x35, dev->conv_mapping.priv);
    dev->ext_mapping.write_b(0x100003, 0xa6, dev->ext_mapping.priv);
    iab_out(0x259, 0x80, dev);
    iab_out(0x258, 0x80, dev);
    CHECK(dev->win[24].mapping.enable);
    CHECK(dev->win[24].mapping.read_b(0xc0003, dev->win[24].mapping.priv) == 0x35);
    iab_out(0x258, 0x88, dev);
    CHECK(dev->win[24].mapping.read_b(0xc0003, dev->win[24].mapping.priv) == 0xa6);
    iab_reset_dev(dev);
    CHECK(!dev->win[24].mapping.enable);
    CHECK(dev->conv_mapping.read_b(0x80003, dev->conv_mapping.priv) == 0x35);
    CHECK(dev->ext_mapping.read_b(0x100003, dev->ext_mapping.priv) == 0xa6);
    iab_close(dev);
}

static void
test_pc_mappings(void)
{
    is286 = 0;
    mem_size = 320;
    isa_mem_size = 0;
    cfg_conv = 320;
    iab_t *dev = iab_init(&iab_pc_device);
    CHECK(dev != NULL);
    CHECK(dev->conv_mapping.enable && dev->conv_mapping.base == 0x50000);
    CHECK(dev->conv_mapping.size == 320 * 1024 && isa_mem_size == 320);
    CHECK(!dev->conv_mapping.read_w && !dev->ext_mapping.enable);
    iab_close(dev);
}

static void
test_invalid_configuration(void)
{
    int before = mappings;
    cfg_size = 128;
    cfg_conv = 256;
    CHECK(iab_init(&iab_pc_device) == NULL);
    CHECK(warnings == 1 && mappings == before);
}

int
main(void)
{
    test_at_mappings();
    test_pc_mappings();
    test_invalid_configuration();
    puts("Above Board 86Box mapping tests passed");
    return 0;
}
