/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Future Domain TMC-950 8-bit SCSI chip,
 *          as used on the TMC-850M host adapter, and of the Seagate ST01,
 *          whose chip has the same registers at other addresses. The Future
 *          Domain TMC-840 has the ST01's chip, with MSG and C/D swapped in
 *          the bus status.
 *
 *          The cards are a memory window with no I/O ports and no DMA:
 *
 *              TMC-850M     ST01, TMC-840
 *            0000-17FF    0000-17FF  BIOS
 *            1800-1BFF    1800-19FF  RAM (1 KB / 128 bytes)
 *            1C00-1DFF    1A00-1BFF  control (write) / bus status (read)
 *            1E00-1FFF    1C00-1FFF  SCSI data, one register
 *
 *          The ST01 modelled has a 16 KB ROM. Its upper half has the same
 *          layout: more BIOS, then the RAM and registers a second time.
 *
 *          The card interrupts only when a target reselects it. The SCSI bus
 *          code has no reselection, so no interrupt is modelled.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/plat.h>
#include <86box/timer.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tmc950.h>

#define TMC850M_ROM     "roms/scsi/futuredomain/TMC850M.BIN"
#define TMC840_ROM      "roms/scsi/futuredomain/TMC840.BIN"
#define ST01_ROM        "roms/scsi/seagate/ST01_V32.BIN"

#define CARD_TMC850M    0
#define CARD_ST01       1
#define CARD_TMC840     2

#define CTRL_RST        0x01
#define CTRL_SEL        0x02
#define CTRL_BSY        0x04
#define CTRL_ATN        0x08
#define CTRL_ARB        0x10
#define CTRL_PARITY     0x20
#define CTRL_INT        0x40
#define CTRL_DRIVE      0x80 /* put the data register on the bus */

#define STAT_BSY        0x01
#define STAT_MSG        0x02
#define STAT_IO         0x04
#define STAT_CD         0x08
#define STAT_REQ        0x10
#define STAT_SEL        0x20
#define STAT_ARB_DONE   0x80

typedef struct tmc950_t {
    rom_t         bios_rom;
    mem_mapping_t mapping;

    uint8_t  ram[0x0400];
    uint32_t ram_mask;
    uint32_t ctrl_base;
    uint32_t data_base;
    uint32_t rom_mask;
    uint8_t  stat_msg;
    uint8_t  stat_cd;

    uint8_t bus;
    uint8_t ctrl;
    uint8_t data;
    uint8_t arb_done;

    pc_timer_t latency_timer;

    scsi_bus_t scsibus;
} tmc950_t;

#ifdef ENABLE_TMC950_LOG
int tmc950_do_log = ENABLE_TMC950_LOG;

static void
tmc950_log(const char *fmt, ...)
{
    va_list ap;

    if (tmc950_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tmc950_log(fmt, ...)
#endif

static uint32_t
tmc950_host_bus(tmc950_t *dev)
{
    uint32_t bus = 0;

    if (dev->ctrl & CTRL_SEL)
        bus |= BUS_SEL;
    if (dev->ctrl & CTRL_BSY)
        bus |= BUS_BSY;
    if (dev->ctrl & CTRL_ATN)
        bus |= BUS_ATN;
    if (dev->ctrl & CTRL_DRIVE)
        bus |= BUS_SETDATA(dev->data);

    return bus;
}

static void
tmc950_update_bus(tmc950_t *dev, uint32_t extra)
{
    scsi_bus_update(&dev->scsibus, tmc950_host_bus(dev) | extra);
}

/* REQ is held off while the target is still fetching the data of a command. */
static uint32_t
tmc950_target_bus(tmc950_t *dev)
{
    uint32_t bus = scsi_bus_read(&dev->scsibus);

    if (timer_is_enabled(&dev->latency_timer))
        bus &= ~BUS_REQ;

    return bus;
}

static void
tmc950_reset_bus(tmc950_t *dev)
{
    scsi_bus_t *scsi_bus = &dev->scsibus;

    timer_stop(&dev->latency_timer);

    scsi_bus->state          = STATE_IDLE;
    scsi_bus->clear_req      = 0;
    scsi_bus->wait_complete  = 0;
    scsi_bus->wait_data      = 0;
    scsi_bus->bus_in         = 0;
    scsi_bus->bus_out        = 0;
    scsi_bus->command_pos    = 0;
    scsi_bus->command_issued = 0;
    scsi_bus->data_wait      = 0;
    scsi_bus->data           = 0;
    for (int i = 0; i < 8; i++)
        scsi_device_reset(&scsi_devices[dev->bus][i]);
    dev->arb_done = 0;
}

static uint8_t
tmc950_status(tmc950_t *dev)
{
    const uint32_t bus = tmc950_target_bus(dev);
    uint8_t        ret;

    /* Arbitration waits for the bus to go free, which can be after it was asked for. */
    if ((dev->ctrl & CTRL_ARB) && !(bus & (BUS_BSY | BUS_SEL)))
        dev->arb_done = 1;

    ret = dev->arb_done ? STAT_ARB_DONE : 0x00;

    if ((bus & BUS_BSY) || (dev->ctrl & CTRL_BSY))
        ret |= STAT_BSY;
    if (bus & BUS_MSG)
        ret |= dev->stat_msg;
    if (bus & BUS_IO)
        ret |= STAT_IO;
    if (bus & BUS_CD)
        ret |= dev->stat_cd;
    if (bus & BUS_REQ)
        ret |= STAT_REQ;
    if ((bus & BUS_SEL) || (dev->ctrl & CTRL_SEL))
        ret |= STAT_SEL;

    return ret;
}

/* An access to the data register acknowledges the byte on the bus by itself. The card
   holds the CPU for a REQ that is on its way, but not for a target that is not ready:
   then the access completes with nothing transferred. */
static int
tmc950_wait_req(tmc950_t *dev)
{
    for (int i = 0; i < 16; i++) {
        const uint32_t bus = tmc950_target_bus(dev);

        if ((bus & (BUS_REQ | BUS_BSY)) == (BUS_REQ | BUS_BSY))
            return 1;
    }

    return 0;
}

static void
tmc950_ack(tmc950_t *dev)
{
    scsi_bus_t *scsi_bus = &dev->scsibus;
    const int   issued   = scsi_bus->command_issued;

    tmc950_update_bus(dev, BUS_ACK);
    tmc950_update_bus(dev, 0);

    if (scsi_bus->command_issued && !issued && (scsi_bus->period > 1.0) &&
        ((scsi_bus->bus_phase == SCSI_PHASE_DATA_IN) || (scsi_bus->bus_phase == SCSI_PHASE_DATA_OUT)))
        timer_on_auto(&dev->latency_timer, scsi_bus->period);
}

static uint8_t
tmc950_data_read(tmc950_t *dev)
{
    scsi_bus_t *scsi_bus = &dev->scsibus;
    uint8_t     ret;

    if ((scsi_bus->bus_out & BUS_IO) && !(scsi_bus->bus_out & BUS_SEL)) {
        if (tmc950_wait_req(dev)) {
            ret = BUS_GETDATA(scsi_bus->bus_out);
            tmc950_ack(dev);
            return ret;
        }
        return BUS_GETDATA(scsi_bus->bus_out);
    }

    if (dev->ctrl & CTRL_DRIVE)
        return dev->data;

    return BUS_GETDATA(scsi_bus->bus_out);
}

static void
tmc950_data_write(tmc950_t *dev, uint8_t val)
{
    scsi_bus_t *scsi_bus = &dev->scsibus;

    dev->data = val;

    if ((scsi_bus->bus_out & BUS_BSY) && !(scsi_bus->bus_out & BUS_IO) &&
        !(dev->ctrl & CTRL_SEL) && tmc950_wait_req(dev))
        tmc950_ack(dev);
    else
        tmc950_update_bus(dev, 0);
}

static void
tmc950_ctrl_write(tmc950_t *dev, uint8_t val)
{
    const uint8_t old = dev->ctrl;

    dev->ctrl = val;

    if (val & CTRL_RST) {
        if (!(old & CTRL_RST))
            tmc950_reset_bus(dev);
        return;
    }

    if (!(val & CTRL_ARB))
        dev->arb_done = 0;

    tmc950_update_bus(dev, 0);
}

static uint8_t
tmc950_read(uint32_t addr, void *priv)
{
    tmc950_t      *dev = (tmc950_t *) priv;
    const uint32_t reg = addr & 0x1fff;
    uint8_t        ret;

    if (reg >= dev->data_base)
        ret = tmc950_data_read(dev);
    else if (reg >= dev->ctrl_base)
        ret = tmc950_status(dev);
    else if (reg >= 0x1800)
        return dev->ram[reg & dev->ram_mask];
    else
        return dev->bios_rom.rom[addr & dev->rom_mask];

    tmc950_log("TMC950: read %04x = %02x\n", reg, ret);
    return ret;
}

static void
tmc950_write(uint32_t addr, uint8_t val, void *priv)
{
    tmc950_t      *dev = (tmc950_t *) priv;
    const uint32_t reg = addr & 0x1fff;

    if (reg >= dev->ctrl_base)
        tmc950_log("TMC950: write %04x = %02x\n", reg, val);

    if (reg >= dev->data_base)
        tmc950_data_write(dev, val);
    else if (reg >= dev->ctrl_base)
        tmc950_ctrl_write(dev, val);
    else if (reg >= 0x1800)
        dev->ram[reg & dev->ram_mask] = val;
}

static void
tmc950_latency_callback(UNUSED(void *priv))
{
    /* Nothing to do: the timer no longer running is what lets REQ through. */
}

/* The bus code reports idle with a period of zero. */
static void
tmc950_bus_timer(void *priv, double period)
{
    tmc950_t *dev = (tmc950_t *) priv;

    if (period <= 0.0)
        timer_stop(&dev->latency_timer);
}

static void *
tmc950_init(const device_t *info)
{
    tmc950_t      *dev      = calloc(1, sizeof(tmc950_t));
    scsi_bus_t    *scsi_bus = &dev->scsibus;
    const uint32_t addr     = device_get_config_hex20("bios_addr");
    const int      st01     = info->local == CARD_ST01;
    const int      tmc840   = info->local == CARD_TMC840;
    const uint32_t size     = st01 ? 0x4000 : 0x2000;

    dev->bus = scsi_get_bus();

    dev->rom_mask  = size - 1;
    dev->ram_mask  = (st01 || tmc840) ? 0x007f : 0x03ff;
    dev->ctrl_base = (st01 || tmc840) ? 0x1a00 : 0x1c00;
    dev->data_base = dev->ctrl_base + 0x0200;
    dev->stat_msg  = tmc840 ? STAT_CD : STAT_MSG;
    dev->stat_cd   = tmc840 ? STAT_MSG : STAT_CD;

    rom_init(&dev->bios_rom, st01 ? ST01_ROM : (tmc840 ? TMC840_ROM : TMC850M_ROM), addr, size, size - 1, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);
    if (!device_get_config_int("boot"))
        memset(dev->bios_rom.rom, 0xff, size);
    mem_mapping_add(&dev->mapping, addr, size,
                    tmc950_read, NULL, NULL,
                    tmc950_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    timer_add(&dev->latency_timer, tmc950_latency_callback, dev, 0);

    scsi_bus->bus_device   = dev->bus;
    scsi_bus->timer        = tmc950_bus_timer;
    scsi_bus->priv         = dev;
    scsi_bus->tx_mode      = DMA_IN_TX_BUS; /* the bus code paces REQ itself */
    scsi_bus->speed        = 0.2;
    scsi_bus->divider      = 1.0;
    scsi_bus->multi        = 1.0;
    scsi_bus_set_speed(dev->bus, 5000000.0);

    for (int i = 0; i < 8; i++)
        scsi_device_reset(&scsi_devices[dev->bus][i]);

    return dev;
}

static void
tmc950_close(void *priv)
{
    tmc950_t *dev = (tmc950_t *) priv;

    timer_stop(&dev->latency_timer);
    free(dev);
}

static int
tmc950_available(void)
{
    return rom_present(TMC850M_ROM);
}

static int
tmc840_available(void)
{
    return rom_present(TMC840_ROM);
}

static int
st01_available(void)
{
    return rom_present(ST01_ROM);
}

// clang-format off
static const device_config_t tmc950_config[] = {
    {
        .name           = "bios_addr",
        .description    = "BIOS address",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xce000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "C800H", .value = 0xc8000 },
            { .description = "CA00H", .value = 0xca000 },
            { .description = "CE00H", .value = 0xce000 },
            { .description = "DE00H", .value = 0xde000 },
            { .description = ""                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "boot",
        .description    = "Enable BIOS",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t tmc840_config[] = {
    {
        .name           = "bios_addr",
        .description    = "BIOS address",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xca000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "C800H", .value = 0xc8000 },
            { .description = "CA00H", .value = 0xca000 },
            { .description = "CE00H", .value = 0xce000 },
            { .description = "DE00H", .value = 0xde000 },
            { .description = ""                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "boot",
        .description    = "Enable BIOS",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t st01_config[] = {
    {
        .name           = "bios_addr",
        .description    = "BIOS address",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xc8000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "C800H", .value = 0xc8000 },
            { .description = "CC00H", .value = 0xcc000 },
            { .description = "DC00H", .value = 0xdc000 },
            { .description = ""                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "boot",
        .description    = "Enable BIOS",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t scsi_tmc850m_device = {
    .name          = "Future Domain TMC-850M",
    .internal_name = "tmc850m",
    .flags         = DEVICE_ISA,
    .local         = CARD_TMC850M,
    .init          = tmc950_init,
    .close         = tmc950_close,
    .reset         = NULL,
    .available     = tmc950_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tmc950_config,
    .short_name    = "TMC-850M"
};

const device_t scsi_tmc840_device = {
    .name          = "Future Domain TMC-840",
    .internal_name = "tmc840",
    .flags         = DEVICE_ISA,
    .local         = CARD_TMC840,
    .init          = tmc950_init,
    .close         = tmc950_close,
    .reset         = NULL,
    .available     = tmc840_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tmc840_config,
    .short_name    = "TMC-840"
};

const device_t scsi_st01_device = {
    .name          = "Seagate ST01",
    .internal_name = "st01",
    .flags         = DEVICE_ISA,
    .local         = CARD_ST01,
    .init          = tmc950_init,
    .close         = tmc950_close,
    .reset         = NULL,
    .available     = st01_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = st01_config,
    .short_name    = "ST01"
};
