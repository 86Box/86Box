/* Verify the PC-98 onboard IDE channel masks exposed to the settings UI. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/cdrom.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pic.h>

hard_disk_t hdd[HDD_SLOTS];
cdrom_t     cdrom[CDROM_NUM];

/* Minimal stubs for symbols referenced by hdc_ide_pc98.c. */
uint32_t ide_boards_primary(const device_t *dev) { (void) dev; return 1u << 0; }
uint32_t ide_boards_pri_sec(const device_t *dev) { (void) dev; return (1u << 0) | (1u << 1); }
void    *ide_pc98_init(int board, uint32_t flags) { (void) board; (void) flags; return NULL; }
void     ide_pc98_reset(int board) { (void) board; }
void     ide_pc98_close(int board) { (void) board; }
void     ide_board_set_intrq_callback(int board, void (*cb)(int, void *), void *priv) { (void) board; (void) cb; (void) priv; }
uint8_t  ide_readb(uint16_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
uint16_t ide_readw(uint16_t addr, void *priv) { (void) addr; (void) priv; return 0xffff; }
void     ide_writeb(uint16_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
void     ide_writew(uint16_t addr, uint16_t val, void *priv) { (void) addr; (void) val; (void) priv; }
uint8_t  ide_read_alt_status(uint16_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
void     ide_write_devctl(uint16_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
void     io_handler(uint8_t set, uint16_t base, uint16_t size,
                    uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
                    void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *),
                    void *priv)
{
    (void) set; (void) base; (void) size;
    (void) inb; (void) inw; (void) inl;
    (void) outb; (void) outw; (void) outl; (void) priv;
}
void     io_sethandler_interleaved(uint16_t base, uint16_t size,
                                   uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
                                   void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *),
                                   void *priv)
{
    (void) base; (void) size;
    (void) inb; (void) inw; (void) inl;
    (void) outb; (void) outw; (void) outl; (void) priv;
}
void     io_removehandler_interleaved(uint16_t base, uint16_t size,
                                      uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
                                      void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *),
                                      void *priv)
{
    (void) base; (void) size;
    (void) inb; (void) inw; (void) inl;
    (void) outb; (void) outw; (void) outl; (void) priv;
}
void     mem_mapping_add(mem_mapping_t *mapping, uint32_t base, uint32_t size,
                         uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                         void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *),
                         uint8_t *exec, uint32_t flags, void *priv)
{
    (void) mapping; (void) base; (void) size;
    (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl;
    (void) exec; (void) flags; (void) priv;
}
void     mem_mapping_enable(mem_mapping_t *mapping) { (void) mapping; }
void     mem_mapping_disable(mem_mapping_t *mapping) { (void) mapping; }
void     flushmmucache(void) {}
void     picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }

static unsigned checks;
#define CHECK(c)                                                   \
    do {                                                           \
        checks++;                                                  \
        if (!(c)) {                                                \
            fprintf(stderr, "Failed line %d: %s\n", __LINE__, #c); \
            exit(1);                                               \
        }                                                          \
    } while (0)

int
main(void)
{
    /* Ap2: single bank claimed, only 0:0 usable on IDE BIOS. */
    CHECK(ide_pc9821ap2_device.ide_boards != NULL);
    CHECK(ide_pc9821ap2_device.ide_channels != NULL);
    CHECK(ide_pc9821ap2_device.ide_boards(&ide_pc9821ap2_device) == (1u << 0));
    CHECK(ide_pc9821ap2_device.ide_channels(&ide_pc9821ap2_device) == (1u << 0));

    /* BX4 / Xe10: two banks claimed, only 0:0 and 1:0 usable on IDE BIOS. */
    CHECK(ide_pc9801bx4_device.ide_boards != NULL);
    CHECK(ide_pc9801bx4_device.ide_channels != NULL);
    CHECK(ide_pc9801bx4_device.ide_boards(&ide_pc9801bx4_device) == ((1u << 0) | (1u << 1)));
    CHECK(ide_pc9801bx4_device.ide_channels(&ide_pc9801bx4_device) == ((1u << 0) | (1u << 2)));

    /* An: two banks decoded in hardware, only 0:0 usable on single-bank IDE BIOS. */
    CHECK(ide_pc9821an_device.ide_boards != NULL);
    CHECK(ide_pc9821an_device.ide_channels != NULL);
    CHECK(ide_pc9821an_device.ide_boards(&ide_pc9821an_device) == ((1u << 0) | (1u << 1)));
    CHECK(ide_pc9821an_device.ide_channels(&ide_pc9821an_device) == (1u << 0));

    printf("Passed %u checks.\n", checks);
    return 0;
}
