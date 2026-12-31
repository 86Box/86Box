/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-9801-55 and PC-9801DA-37 SCSI interfaces, using the mainline
 *          WD33C93 SCSI controller core.
 *
 *          The board exposes the WD33C93 through an indirect address/data
 *          port pair at base+0 / base+2, a C-BUS DMA gate at base+4, and
 *          board control / jumper readback registers at indirect 30h / 33h.
 */
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/pc98_dma.h>
#include <86box/mem.h>
#include <86box/pc98_log.h>
#include <86box/plat_unused.h>
#include <86box/pic.h>
#include <86box/dma.h>
#include <86box/timer.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_wd33c9x.h>
#include <86box/scsi_pc98.h>
#include <86box/rom.h>

#ifndef RELEASE_BUILD
static void pc98_55_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
pc98_55_log(const char *fmt, ...)
{
#if PC98_LOG_ENABLED || (defined(ENABLE_PC98_SCSI_LOG) && ENABLE_PC98_SCSI_LOG)
    va_list ap;
    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
#    else
    (void) fmt;
#    endif
}
#else
#    define pc98_55_log(...) ((void) 0)
#endif

#define PC98_55L_ROM_LOW        "roms/scsi/nec/pc9801_55l/eta1b_00.bin"
#define PC98_55L_ROM_HIGH       "roms/scsi/nec/pc9801_55l/eta3b_00.bin"
#define PC98_55U_ROM_LOW        "roms/scsi/nec/pc9801_55u/jnc2b_00.bin"
#define PC98_55U_ROM_HIGH       "roms/scsi/nec/pc9801_55u/jnc3b_00.bin"
#define PC98_DA37               1
#define PC98_DA37_ROM_LOW       "roms/scsi/nec/pc9801da_37/gzc4c02.bin"
#define PC98_DA37_ROM_HIGH      "roms/scsi/nec/pc9801da_37/gzc5c02.bin"
#define PC98_55_ROM_SIZE        0x2000
#define PC98_55_ROM_WINDOW_SIZE 0x1000

#define PC98_55_REG_MEMORY_BANK 0x30
#define PC98_55_REG_RESET_IRQ   0x33

#define PC98_55_IRQ_ENABLE      0x04
#define PC98_55_BUS_RESET       0x02
#define PC98_55_ROM_BANK        0x40

/* Data moves in bursts of this length, and the first one takes at least the start
   time, in which the host sets the board up. */
#define PC98_55_BURST_US 50.0
#define PC98_55_START_US 10.0

typedef struct pc98_55_t {
    wd33c9x_t  wd;
    pc_timer_t timer;
    uint8_t    board_addr;
    uint8_t    memory_bank;
    uint8_t    reg32;
    uint8_t    board_dma_status;
    uint8_t    dma_channel;
    uint8_t    da37;
    uint8_t    source_id;
    uint8_t    irq;
    uint8_t    irq_pending;
    uint8_t    irq_line;
    uint16_t   io_base;
    uint32_t   rom_addr;
    rom_t     *bios;
} pc98_55_t;

static int pc98_55_missing_rom_reported;

static void
pc98_55_update_irq(pc98_55_t *dev)
{
    const int line = dev->irq_pending && (dev->memory_bank & PC98_55_IRQ_ENABLE);

    if (line && !dev->irq_line) {
        picint(1u << dev->irq);
        dev->irq_line = 1;
    } else if (!line && dev->irq_line) {
        picintc(1u << dev->irq);
        dev->irq_line = 0;
    }
}

static void
pc98_55_irq(void *priv, int state)
{
    pc98_55_t *dev   = (pc98_55_t *) priv;
    dev->irq_pending = state ? 1 : 0;
    pc98_55_update_irq(dev);
}

static int
pc98_55_dma_enabled(void *priv)
{
    const pc98_55_t *dev = (const pc98_55_t *) priv;
    return dev->board_dma_status != 0;
}

static int
pc98_55_dma_read(void *priv, uint8_t *val)
{
    pc98_55_t *dev = (pc98_55_t *) priv;
    int        ret;

    if (!dev->board_dma_status)
        return -1;

    dma_set_drq(dev->dma_channel, 1);
    ret = dma_channel_read(dev->dma_channel);
    dma_set_drq(dev->dma_channel, 0);
    if (ret == DMA_NODATA || (ret & DMA_VERIFY))
        return -1;

    *val = (uint8_t) ret;
    return 0;
}

static int
pc98_55_dma_write(void *priv, uint8_t val)
{
    pc98_55_t *dev = (pc98_55_t *) priv;
    int        ret;

    if (!dev->board_dma_status)
        return -1;

    dma_set_drq(dev->dma_channel, 1);
    ret = dma_channel_write(dev->dma_channel, val);
    dma_set_drq(dev->dma_channel, 0);
    if (ret == DMA_NODATA || (ret & DMA_VERIFY))
        return -1;

    return 0;
}

/* The bus engine reports the target's delay in scsibus.period, which the pacing
   below picks up when the data phase starts. */
static void
pc98_55_bus_timer(UNUSED(void *priv), UNUSED(double period))
{
}

/* Time per byte in microseconds: the slower of the SCSI bus and the DMA channel. */
static double
pc98_55_byte_us(const pc98_55_t *dev)
{
    const double bus_us = 1000000.0 / scsi_bus_get_speed(dev->wd.bus);

    return fmax(bus_us, pc98_dma_byte_us(dev->dma_channel));
}

static int
pc98_55_transferring(const pc98_55_t *dev)
{
    return (dev->wd.state == WD33C9X_STATE_TRANSFER) && (dev->wd.tx_mode != WD33C9X_TX_PIO) && dev->board_dma_status;
}

/* Start the timer for a new or resumed transfer. */
static void
pc98_55_kick(pc98_55_t *dev)
{
    if (!pc98_55_transferring(dev) || (dev->wd.pace_started && timer_is_enabled(&dev->timer)))
        return;

    dev->wd.pace_byte_us = pc98_55_byte_us(dev);
    timer_stop(&dev->timer);
    timer_on_auto(&dev->timer, wd33c9x_pace_start(&dev->wd));
}

static void
pc98_55_timer_cb(void *priv)
{
    pc98_55_t *dev = (pc98_55_t *) priv;

    if (pc98_55_transferring(dev)) {
        wd33c9x_pace_grant(&dev->wd);
        wd33c9x_service_dma(&dev->wd);
    }

    if (pc98_55_transferring(dev))
        timer_on_auto(&dev->timer, wd33c9x_pace_next(&dev->wd));
    else
        timer_stop(&dev->timer);
}

static void
pc98_55_reset_wd_idle(pc98_55_t *dev, int reset_targets)
{
    if (reset_targets) {
        for (uint8_t id = 0; id < SCSI_ID_MAX; id++)
            scsi_device_reset(&scsi_devices[dev->wd.bus][id]);
    }

    wd33c9x_reset(&dev->wd);
    /* Clear the power-on/hard-reset CSR so ASR starts at 0x00 until the
       guest explicitly issues WD33C9X_CMD_RESET. */
    (void) wd33c9x_port_read(&dev->wd, 0);
    wd33c9x_port_write(&dev->wd, 0, WD33C9X_SCSI_STATUS);
    (void) wd33c9x_port_read(&dev->wd, 1);

    dev->wd.addr                = 0;
    dev->board_addr             = 0;
    dev->wd.own_id              = dev->source_id;
    dev->wd.own_id_valid        = 1;
    dev->wd.cdbsize             = (uint8_t) (0x40 | dev->source_id); /* 12-15 MHz clock */
    dev->wd.regs[WD33C9X_OWN_ID]     = dev->wd.cdbsize;
    dev->wd.regs[WD33C9X_SOURCE_ID]  = dev->source_id;
    dev->wd.regs[WD33C9X_SCSI_STATUS] = WD33C9X_CSR_RESET;
    pc98_55_irq(dev, 0);
}

static void
pc98_55_reset(void *priv)
{
    pc98_55_t *dev = (pc98_55_t *) priv;

    timer_stop(&dev->timer);
    dma_set_drq(dev->dma_channel, 0);
    if (dev->da37)
        dev->dma_channel = 0;
    /* Power-on/reset readback of the inverted vendor-check latch. */
    dev->reg32            = 0x02;
    dev->memory_bank      = 0;
    dev->board_dma_status = 0;
    pc98_55_reset_wd_idle(dev, 1);
    mem_mapping_set_exec(&dev->bios->mapping, dev->bios->rom);
}

/* The DA-37 asserts the motherboard's active-low SCSI presence line
   even with no targets attached. Port reads are ANDed by the I/O core. */
static uint8_t
pc98_da37_in(UNUSED(uint16_t port), UNUSED(void *priv))
{
    return 0xbf;
}

static void
pc98_da37_out(UNUSED(uint16_t port), uint8_t value, void *priv)
{
    pc98_55_t *dev = (pc98_55_t *) priv;

    /* The DA ITF selects DMA 0 or 1 via F6h, independently of A20. */
    if ((value == 0x04) || (value == 0x44))
        dev->dma_channel = value >> 6;
}

static uint8_t
pc98_55_in(uint16_t port, void *priv)
{
    pc98_55_t *dev = (pc98_55_t *) priv;

    switch ((port - dev->io_base) & 0x07) {
        case 0:
            return wd33c9x_port_read(&dev->wd, 0);

        case 2:
            if (dev->board_addr == PC98_55_REG_MEMORY_BANK)
                return dev->memory_bank;
            if (dev->board_addr == 0x31)
                return 0x66;
            if (dev->board_addr == 0x32)
                return dev->reg32;
            if (dev->board_addr == PC98_55_REG_RESET_IRQ)
                return (dev->source_id & 7) | ((dev->irq == 3) ? 0x00 : (dev->irq == 5) ? 0x08
                                                   : (dev->irq == 6)                    ? 0x10
                                                   : (dev->irq == 9)                    ? 0x18
                                                   : (dev->irq == 12)                   ? 0x20
                                                                                        : 0x28);
            if (dev->board_addr < WD33C9X_REG_COUNT) {
                const uint8_t val = wd33c9x_port_read(&dev->wd, 1);
                dev->board_addr   = dev->wd.addr;
                return val;
            }
            return 0xff;

        case 4:
            /* CC4h reports the board jumpers, not the DA's DMA routing. */
            return dev->da37 ? 0 : (uint8_t) (dev->dma_channel & 0x03);

        default:
            return 0xff;
    }
}

static void
pc98_55_out(uint16_t port, uint8_t value, void *priv)
{
    pc98_55_t *dev = (pc98_55_t *) priv;

    switch ((port - dev->io_base) & 0x07) {
        case 0:
            dev->board_addr = value & 0x3f;
            if (dev->board_addr < WD33C9X_REG_COUNT)
                wd33c9x_port_write(&dev->wd, 0, dev->board_addr);
            break;

        case 2:
            if (dev->board_addr == PC98_55_REG_MEMORY_BANK) {
                const uint8_t previous = dev->memory_bank;
                dev->memory_bank       = value;
                pc98_55_log("[PC98-55] board control=%02X (ROM bank=%u IRQ enable=%u bus reset=%u)\n",
                            value, !!(value & PC98_55_ROM_BANK),
                            !!(value & PC98_55_IRQ_ENABLE), !!(value & PC98_55_BUS_RESET));
                pc98_55_update_irq(dev);
                if ((previous ^ value) & PC98_55_ROM_BANK)
                    mem_mapping_set_exec(&dev->bios->mapping,
                                         dev->bios->rom + ((value & PC98_55_ROM_BANK) ? PC98_55_ROM_WINDOW_SIZE : 0));
                if ((value & PC98_55_BUS_RESET) && !(previous & PC98_55_BUS_RESET)) {
                    pc98_55_reset_wd_idle(dev, 1);
                    dev->board_addr = PC98_55_REG_MEMORY_BANK;
                }
                return;
            }
            if (dev->board_addr == 0x32) {
                /* NEC vendor-check scratch register: read back the one's
                   complement of the written byte (BIOS 0x55 -> 0xAA,
                   NetWare PC98SCSI driver 0xA5 -> 0x5A). */
                dev->reg32 = (uint8_t) ~value;
                return;
            }
            if (dev->board_addr < WD33C9X_REG_COUNT) {
                wd33c9x_port_write(&dev->wd, 1, value);
                dev->board_addr = dev->wd.addr;
                pc98_55_kick(dev);
            }
            break;

        case 4:
            if (value == 0x01) {
                dev->board_dma_status = 1;
                pc98_55_kick(dev);
            } else if (value == 0x02) {
                dev->board_dma_status = 0;
                timer_stop(&dev->timer);
            }
            break;

        default:
            break;
    }
}

static uint8_t
pc98_55_rom_readb(uint32_t addr, void *priv)
{
    const pc98_55_t *dev    = (const pc98_55_t *) priv;
    const uint32_t   bank   = (dev->memory_bank & PC98_55_ROM_BANK) ? PC98_55_ROM_WINDOW_SIZE : 0;
    const uint32_t   offset = (addr - dev->rom_addr) & (PC98_55_ROM_WINDOW_SIZE - 1);

    return dev->bios->rom[bank + offset];
}

static uint16_t
pc98_55_rom_readw(uint32_t addr, void *priv)
{
    return (uint16_t) (pc98_55_rom_readb(addr, priv) | ((uint16_t) pc98_55_rom_readb(addr + 1, priv) << 8));
}

static uint32_t
pc98_55_rom_readl(uint32_t addr, void *priv)
{
    return (uint32_t) pc98_55_rom_readb(addr, priv) | ((uint32_t) pc98_55_rom_readb(addr + 1, priv) << 8) | ((uint32_t) pc98_55_rom_readb(addr + 2, priv) << 16) | ((uint32_t) pc98_55_rom_readb(addr + 3, priv) << 24);
}

static int
pc98_55_rom_pair_present(const char *low, const char *high)
{
    return low && high && rom_present(low) && rom_present(high);
}

static int
pc98_da37_available(void)
{
    return pc98_55_rom_pair_present(PC98_DA37_ROM_LOW, PC98_DA37_ROM_HIGH);
}

static int
pc98_55_available(void)
{
    const int available = pc98_55_rom_pair_present(PC98_55L_ROM_LOW, PC98_55L_ROM_HIGH) || pc98_55_rom_pair_present(PC98_55U_ROM_LOW, PC98_55U_ROM_HIGH);

    if (available) {
        if (pc98_55_missing_rom_reported)
            pc98_55_log("[PC98-55] required ROM pair is now available\n");
        pc98_55_missing_rom_reported = 0;
    } else if (!pc98_55_missing_rom_reported) {
        pclog("[PC98-55] SCSI option hidden: install eta1b_00.bin and eta3b_00.bin under roms/scsi/nec/pc9801_55l/ (or jnc2b_00.bin and jnc3b_00.bin under pc9801_55u/)\n");
        pc98_55_missing_rom_reported = 1;
    }

    return available;
}

static void *
pc98_55_init(const device_t *info)
{
    pc98_55_t  *dev = (pc98_55_t *) calloc(1, sizeof(pc98_55_t));
    const char *bios_low;
    const char *bios_high;
    uint16_t    base;
    uint8_t     bus;

    if (!dev)
        return NULL;

    dev->da37 = (info->local == PC98_DA37);
    if (dev->da37) {
        base           = 0x0cc0;
        dev->irq       = 9; /* INT3, the PC-98 fixed disk interrupt */
        dev->source_id = 7;
        dev->rom_addr  = 0xdc000;
        bios_low       = PC98_DA37_ROM_LOW;
        bios_high      = PC98_DA37_ROM_HIGH;
    } else {
        const char *bios_ver = device_get_config_bios("bios_ver");

        base             = (uint16_t) device_get_config_int("base");
        dev->irq         = (uint8_t) device_get_config_int("irq");
        dev->source_id   = (uint8_t) device_get_config_int("scsi_id");
        dev->dma_channel = (uint8_t) device_get_config_int("dma");
        dev->rom_addr    = device_get_config_hex20("bios_addr");
        bios_low         = device_get_bios_file(info, bios_ver, 0);
        bios_high        = device_get_bios_file(info, bios_ver, 1);
    }
    dev->io_base = base;
    if ((dev->irq >= 16) || (dev->source_id >= 8) || (dev->dma_channel >= 8)) {
        pclog("[PC98-55] init rejected invalid config: IRQ=%u host_id=%u DMA=%u\n",
              dev->irq, dev->source_id, dev->dma_channel);
        free(dev);
        return NULL;
    }

    dev->bios = (rom_t *) calloc(1, sizeof(rom_t));
    if (dev->bios == NULL) {
        free(dev);
        return NULL;
    }

    if (!dev->da37 && !pc98_55_rom_pair_present(bios_low, bios_high)) {
        if (pc98_55_rom_pair_present(PC98_55L_ROM_LOW, PC98_55L_ROM_HIGH)) {
            bios_low  = PC98_55L_ROM_LOW;
            bios_high = PC98_55L_ROM_HIGH;
        } else if (pc98_55_rom_pair_present(PC98_55U_ROM_LOW, PC98_55U_ROM_HIGH)) {
            bios_low  = PC98_55U_ROM_LOW;
            bios_high = PC98_55U_ROM_HIGH;
        }
    }
    if (!pc98_55_rom_pair_present(bios_low, bios_high) || (rom_init_interleaved(dev->bios, bios_low, bios_high, dev->rom_addr, PC98_55_ROM_SIZE, PC98_55_ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL) != 0)) {
        pclog("[PC98-55] init failed to load ROM pair: low=%s high=%s\n",
              bios_low ? bios_low : "(missing)", bios_high ? bios_high : "(missing)");
        free(dev->bios);
        free(dev);
        return NULL;
    }
    pc98_55_log("[PC98-55] ROM pair loaded: low=%s high=%s map=%05X size=%04X window=%04X\n",
          bios_low, bios_high, dev->rom_addr, PC98_55_ROM_SIZE,
          PC98_55_ROM_WINDOW_SIZE);

    mem_mapping_set_addr(&dev->bios->mapping, dev->rom_addr, PC98_55_ROM_WINDOW_SIZE);
    mem_mapping_set_handler(&dev->bios->mapping, pc98_55_rom_readb, pc98_55_rom_readw,
                            pc98_55_rom_readl, NULL, NULL, NULL);
    mem_mapping_set_p(&dev->bios->mapping, dev);
    mem_mapping_set_exec(&dev->bios->mapping, dev->bios->rom);

    bus = scsi_get_bus();
    if (bus == 0xff) {
        pclog("[PC98-55] init failed: no free SCSI bus\n");
        mem_mapping_disable(&dev->bios->mapping);
        mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
        mem_mapping_set_exec(&dev->bios->mapping, NULL);
        mem_mapping_set_p(&dev->bios->mapping, NULL);
        free(dev->bios->rom);
        dev->bios->rom = NULL;
        free(dev);
        return NULL;
    }

    wd33c9x_init_variant(&dev->wd, WD33C9X_VARIANT_A, 0);

    dev->wd.bus                = bus;
    dev->wd.priv               = dev;
    dev->wd.iface              = WD33C9X_IFACE_INDIRECT;
    dev->wd.own_id             = dev->source_id;
    dev->wd.own_id_valid       = 1;
    dev->wd.irq_ena            = pc98_55_irq;
    dev->wd.dma_enabled        = pc98_55_dma_enabled;
    dev->wd.dma_read           = pc98_55_dma_read;
    dev->wd.dma_write          = pc98_55_dma_write;
    dev->wd.scsibus.bus_device = bus;
    dev->wd.scsibus.priv       = dev;
    dev->wd.scsibus.timer      = pc98_55_bus_timer;

    wd33c9x_pace_init(&dev->wd, 0.2, PC98_55_BURST_US, PC98_55_START_US);

    timer_add(&dev->timer, pc98_55_timer_cb, dev, 0);
    pc98_55_reset(dev);
    io_sethandler(base, 6, pc98_55_in, NULL, NULL, pc98_55_out, NULL, NULL, dev);
    if (dev->da37) {
        io_sethandler(0xf0, 1, pc98_da37_in, NULL, NULL, NULL, NULL, NULL, dev);
        io_sethandler(0xf6, 1, NULL, NULL, NULL, pc98_da37_out, NULL, NULL, dev);
    }
    scsi_bus_set_speed(bus, 5000000.0);

    pc98_55_log("[PC98-55] initialized (mainline WD33C93): bus=%u I/O=%04X IRQ=%u DMA=%u host_id=%u ROM=%05X\n",
          bus, dev->io_base, dev->irq, dev->dma_channel, dev->source_id,
          dev->rom_addr);

    return dev;
}

static void
pc98_55_close(void *priv)
{
    pc98_55_t *dev = (pc98_55_t *) priv;

    if (dev) {
        pc98_55_log("[PC98-55] closing bus=%u I/O=%04X\n", dev->wd.bus, dev->io_base);
        timer_disable(&dev->timer);
        wd33c9x_shutdown(&dev->wd);
        if (dev->da37) {
            io_removehandler(0xf0, 1, pc98_da37_in, NULL, NULL, NULL, NULL, NULL, dev);
            io_removehandler(0xf6, 1, NULL, NULL, NULL, pc98_da37_out, NULL, NULL, dev);
        }
        io_removehandler(dev->io_base, 6, pc98_55_in, NULL, NULL, pc98_55_out, NULL, NULL, dev);
        dma_set_drq(dev->dma_channel, 0);
        pc98_55_irq(dev, 0);
        mem_mapping_disable(&dev->bios->mapping);
        mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
        mem_mapping_set_exec(&dev->bios->mapping, NULL);
        mem_mapping_set_p(&dev->bios->mapping, NULL);
        free(dev->bios->rom);
        dev->bios->rom = NULL;
        free(dev);
    }
}

// clang-format off
static const device_config_t pc98_55_config[] = {
    {
        .name           = "bios_ver",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "pc9801_55l",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "PC-9801-55L",
                .internal_name = "pc9801_55l",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 2,
                .local         = 0,
                .size          = PC98_55_ROM_SIZE,
                .files         = { PC98_55L_ROM_LOW, PC98_55L_ROM_HIGH, "" }
            },
            {
                .name          = "PC-9801-55U",
                .internal_name = "pc9801_55u",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 2,
                .local         = 0,
                .size          = PC98_55_ROM_SIZE,
                .files         = { PC98_55U_ROM_LOW, PC98_55U_ROM_HIGH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "bios_addr",
        .description    = "BIOS address",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xdc000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "C800H", .value = 0xc8000 },
            { .description = "CC00H", .value = 0xcc000 },
            { .description = "D000H", .value = 0xd0000 },
            { .description = "D400H", .value = 0xd4000 },
            { .description = "D800H", .value = 0xd8000 },
            { .description = "DC00H", .value = 0xdc000 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "base",
        .description    = "I/O base",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x0cc0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0CC0H", .value = 0x0cc0 },
            { .description = "0CD0H", .value = 0x0cd0 },
            { .description = "0CE0H", .value = 0x0ce0 },
            { .description = "0CF0H", .value = 0x0cf0 },
            { .description = ""                         }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 5,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 3",  .value = 3 },
            { .description = "IRQ 5",  .value = 5 },
            { .description = "IRQ 6",  .value = 6 },
            { .description = "IRQ 9",  .value = 9 },
            { .description = "IRQ 12", .value = 12 },
            { .description = "IRQ 13 (PC-98 mouse clock)", .value = 13 },
            { .description = ""                    }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "scsi_id",
        .description    = "Host SCSI ID",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 7,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "ID 0", .value = 0 },
            { .description = "ID 1", .value = 1 },
            { .description = "ID 2", .value = 2 },
            { .description = "ID 3", .value = 3 },
            { .description = "ID 4", .value = 4 },
            { .description = "ID 5", .value = 5 },
            { .description = "ID 6", .value = 6 },
            { .description = "ID 7", .value = 7 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "dma",
        .description    = "DMA channel",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Channel 0", .value = 0 },
            { .description = "Channel 2", .value = 2 },
            { .description = "Channel 3", .value = 3 },
            { .description = ""                        }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t scsi_pc9801_55_device = {
    .name          = "NEC PC-9801-55 SCSI (WD33C93)",
    .internal_name = "pc9801_55_scsi",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_55_init,
    .close         = pc98_55_close,
    .reset         = pc98_55_reset,
    .available     = pc98_55_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc98_55_config,
    .short_name    = "PC-9801-55"
};

const device_t scsi_pc9801da_37_device = {
    .name          = "NEC PC-9801DA-37 SCSI (WD33C93A)",
    .internal_name = "pc9801da_37_scsi",
    .flags         = DEVICE_ONBOARD,
    .local         = PC98_DA37,
    .init          = pc98_55_init,
    .close         = pc98_55_close,
    .reset         = pc98_55_reset,
    .available     = pc98_da37_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PC-9801DA-37"
};
