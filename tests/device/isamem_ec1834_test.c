/* Bank switch of the EC 1834's second memory expansion card. */
#include "../../src/device/isamem_ec1834.c"

#include <stdio.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

static int enabled;
static void (*bank_out)(uint16_t, uint8_t, void *);

void mem_mapping_enable(mem_mapping_t *map) { map->enable = enabled = 1; }
void mem_mapping_disable(mem_mapping_t *map) { map->enable = enabled = 0; }

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                UNUSED(uint8_t (*read_b)(uint32_t addr, void *priv)),
                UNUSED(uint16_t (*read_w)(uint32_t addr, void *priv)),
                UNUSED(uint32_t (*read_l)(uint32_t addr, void *priv)),
                UNUSED(void (*write_b)(uint32_t addr, uint8_t val, void *priv)),
                UNUSED(void (*write_w)(uint32_t addr, uint16_t val, void *priv)),
                UNUSED(void (*write_l)(uint32_t addr, uint32_t val, void *priv)),
                uint8_t *exec, UNUSED(uint32_t flags), UNUSED(void *priv))
{
    CHECK((base == 0x40000) && (size == 0x60000) && (exec != NULL));
    mem_mapping_enable(map);
}

void
io_sethandler(uint16_t base, uint16_t size,
              UNUSED(uint8_t (*rb)(uint16_t, void *)), UNUSED(uint16_t (*rw)(uint16_t, void *)),
              UNUSED(uint32_t (*rl)(uint16_t, void *)), void (*wb)(uint16_t, uint8_t, void *),
              UNUSED(void (*ww)(uint16_t, uint16_t, void *)), UNUSED(void (*wl)(uint16_t, uint32_t, void *)),
              UNUSED(void *priv))
{
    CHECK((base == 0x1e8) && (size == 1));
    bank_out = wb;
}

int
main(void)
{
    void *dev = ec1834_mem_device.init(&ec1834_mem_device);

    /* The first card answers until bit 0 is set. */
    CHECK(!enabled);
    bank_out(0x1e8, 0xfe, dev);
    CHECK(!enabled);
    bank_out(0x1e8, 0x01, dev);
    CHECK(enabled);

    ec1834_mem_writeb(0x40000, 0x12, dev);
    ec1834_mem_writew(0x9fffe, 0x3456, dev);
    bank_out(0x1e8, 0x00, dev);
    CHECK(!enabled);

    /* The contents survive, also over a reset. */
    bank_out(0x1e8, 0xff, dev);
    ec1834_mem_device.reset(dev);
    CHECK(!enabled);
    CHECK((ec1834_mem_readb(0x40000, dev) == 0x12) && (ec1834_mem_readw(0x9fffe, dev) == 0x3456));

    ec1834_mem_device.close(dev);

    return 0;
}
