/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          I-O DATA SC-98II C-BUS SCSI interface, using its WD33C93B
 *          controller core.
 *
 *          The board exposes the WD33C93 through an indirect address/data
 *          port pair at base+0 / base+2, a C-BUS DMA gate and FIFO at
 *          base+4 / base+6, and board-specific registers through the same
 *          indirect address/data pair.  The board's programmed-I/O status
 *          and FIFO ports are modelled alongside its C-BUS DMA channel.
 */
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/pc98_dma.h>
#include <86box/mem.h>
#include <86box/pc98_log.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/dma.h>
#include <86box/timer.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_wd33c93b.h>
#include <86box/scsi_pc98.h>
#include <86box/rom.h>

#ifndef RELEASE_BUILD
static void sc98_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
sc98_log(const char *fmt, ...)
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
#    define sc98_log(...) ((void) 0)
#endif

#define SC98_BIOS_107        "roms/scsi/iodata/sc98/SC98BIOS.107"
#define SC98_BIOS_103        "roms/scsi/iodata/sc98/SC98BIOS.103"
#define SC98_BIOS_DIV0_107   "roms/scsi/iodata/sc98/SC98BIOS_DIV0.107"
#define SC98_ROM_SIZE        0x2000
#define SC98_ROM_WINDOW_SIZE 0x1000

#define SC98_REG_BOARD_CTRL  0x30
#define SC98_REG_HOST_IRQ      0x33
#define SC98_REG_CONFIG_GATE   0x50
#define SC98_CONFIG_ENABLE     0x0c
#define SC98_STATUS_READY      0x02
#define SC98_STATUS_CONFIG_BUSY 0x08

#define SC98_CTRL_RESET      0x02
#define SC98_CTRL_IRQ_ENABLE 0x04
#define SC98_CTRL_ROM_BANK   0x40

/* Board registers written by the option ROM during its hardware probe.
   They are not WD33C93 registers; their exact high-level meaning is not
   publicly documented.  Preserve the last value for readback. */
#define SC98_BOARD_REGS       0x80

/* Board status register 0x37: bit 2 enables the on-board byte FIFO
   exposed at base+6, and bit 0 reports that a byte is available. */
#define SC98_REG_BOARD_STATUS    0x37
#define SC98_BOARD_FIFO_ENABLE   0x04
#define SC98_BOARD_FIFO_READY    0x01

/* Buffer for the protected-mode read path, which accepts up to 64 KiB.
   Incoming SCSI data is captured here while the host DMA gate is closed. */
#define SC98_FIFO_SIZE        0x10000
#define SC98_FIFO_CHUNK       0x100

/* Data moves in bursts of this length, and the first one takes at least the start
   time, in which the host sets the board up. */
#define SC98_BURST_US 50.0
#define SC98_START_US 10.0

typedef struct sc98_t {
    wd33c93b_t wd;
    pc_timer_t timer;
    uint8_t    board_addr;
    uint8_t    memory_bank;
    uint8_t    rom_window_dirty;
    uint8_t    board_dma_status;
    uint8_t    dma_channel;
    uint8_t    source_id;
    uint8_t    irq;
    uint8_t    irq_pending;
    uint8_t    irq_line;
    uint16_t   io_base;
    uint32_t   rom_addr;
    rom_t     *bios;
    uint8_t    board_regs[SC98_BOARD_REGS];
    uint8_t    fifo[SC98_FIFO_SIZE];
    uint32_t   fifo_head;
    uint32_t   fifo_count;
    uint8_t    irq_deferred;
} sc98_t;

static void
sc98_update_irq(sc98_t *dev)
{
    const int line = dev->irq_pending && (dev->memory_bank & SC98_CTRL_IRQ_ENABLE);

    if (line && !dev->irq_line) {
        picint(1u << dev->irq);
        dev->irq_line = 1;
    } else if (!line && dev->irq_line) {
        picintc(1u << dev->irq);
        dev->irq_line = 0;
    }
}

/* With the FIFO enabled but the host DMA gate closed, incoming data stays
   in the board's FIFO.  The WD33C93 still moves the SCSI bytes through its
   normal DMA engine; this board layer changes only their destination. */
static int
sc98_fifo_capture(const sc98_t *dev)
{
    return !dev->board_dma_status &&
           (dev->board_regs[SC98_REG_BOARD_STATUS] & SC98_BOARD_FIFO_ENABLE) &&
           (dev->wd.state == WD33C93B_STATE_TRANSFER) &&
           ((dev->wd.scsibus.bus_out & SCSI_PHASE_MESSAGE_IN) == SCSI_PHASE_DATA_IN);
}

static void
sc98_irq(void *priv, int state)
{
    sc98_t *dev = (sc98_t *) priv;

    /* The controller has already finished when its completion interrupt is
       signalled.  In FIFO mode hold that interrupt back until the host has
       read the last captured byte.  The original driver acknowledges the
       command in its ISR and then sees the usual terminal status. */
    if (state && !dev->board_dma_status && dev->fifo_count &&
        (dev->board_regs[SC98_REG_BOARD_STATUS] & SC98_BOARD_FIFO_ENABLE)) {
        dev->irq_pending  = 1;
        dev->irq_deferred = 1;
        return;
    }
    dev->irq_deferred = 0;
    dev->irq_pending  = state ? 1 : 0;
    sc98_update_irq(dev);
}

static int
sc98_dma_enabled(void *priv)
{
    const sc98_t *dev = (const sc98_t *) priv;

    return (dev->board_dma_status != 0) || sc98_fifo_capture(dev);
}

static int
sc98_dma_read(void *priv, uint8_t *val)
{
    sc98_t *dev = (sc98_t *) priv;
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
sc98_dma_write(void *priv, uint8_t val)
{
    sc98_t *dev = (sc98_t *) priv;
    int        ret;

    if (!dev->board_dma_status) {
        if (!sc98_fifo_capture(dev) || (dev->fifo_count >= SC98_FIFO_SIZE))
            return -1;
        dev->fifo[(dev->fifo_head + dev->fifo_count) & (SC98_FIFO_SIZE - 1)] = val;
        dev->fifo_count++;
        return 0;
    }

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
sc98_bus_timer(UNUSED(void *priv), UNUSED(double period))
{
}

/* Time per byte in microseconds: the slower of the SCSI bus and the DMA channel. */
static double
sc98_byte_us(const sc98_t *dev)
{
    const double bus_us = 1000000.0 / scsi_bus_get_speed(dev->wd.bus);
    const double sync_us = wd33c93b_sync_active(&dev->wd) ? ((double) wd33c93b_transfer_byte_ps(&dev->wd) / 1000000.0) : 0.0;
    const double chip_us = fmax(bus_us, sync_us);

    return dev->board_dma_status ? fmax(chip_us, pc98_dma_byte_us(dev->dma_channel)) : chip_us;
}

static int
sc98_transferring(const sc98_t *dev)
{
    return (dev->wd.state == WD33C93B_STATE_TRANSFER) && (dev->wd.tx_mode != WD33C93B_TX_PIO) && (dev->board_dma_status || sc98_fifo_capture(dev));
}

/* Start the timer for a new or resumed transfer. */
static void
sc98_kick(sc98_t *dev)
{
    if (!sc98_transferring(dev) || (dev->wd.pace_started && timer_is_enabled(&dev->timer)))
        return;

    dev->wd.pace_byte_us = sc98_byte_us(dev);
    timer_stop(&dev->timer);
    timer_on_auto(&dev->timer, wd33c93b_pace_start(&dev->wd));
}

static void
sc98_timer_cb(void *priv)
{
    sc98_t *dev = (sc98_t *) priv;

    if (sc98_transferring(dev)) {
        wd33c93b_pace_grant(&dev->wd);
        wd33c93b_service_dma(&dev->wd);
    }

    if (sc98_transferring(dev))
        timer_on_auto(&dev->timer, wd33c93b_pace_next(&dev->wd));
    else
        timer_stop(&dev->timer);
}

static void
sc98_reset_wd_idle(sc98_t *dev, int reset_targets)
{
    if (reset_targets) {
        for (uint8_t id = 0; id < SCSI_ID_MAX; id++)
            scsi_device_reset(&scsi_devices[dev->wd.bus][id]);
    }

    wd33c93b_reset(&dev->wd);
    /* Acknowledge the power-on reset through the indirect register pair.
       The core itself reports INT and RESET CSR; the adapter leaves its
       output line low until software enables it, as the original driver
       expects. */
    wd33c93b_port_write(&dev->wd, 0, WD33C93B_SCSI_STATUS);
    (void) wd33c93b_port_read(&dev->wd, 1);

    dev->wd.addr                = 0;
    dev->board_addr             = 0;
    dev->fifo_head               = 0;
    dev->fifo_count              = 0;
    dev->irq_deferred             = 0;
    dev->wd.own_id              = dev->source_id;
    dev->wd.own_id_valid        = 1;
    dev->wd.really_advanced     = 0;
    dev->wd.fs_divisor          = 3; /* initial FS=01 strap: divide by three */
    dev->wd.cdbsize             = (uint8_t) (0x40 | dev->source_id);
    dev->wd.regs[WD33C93B_OWN_ID]     = dev->wd.cdbsize;
    dev->wd.regs[WD33C93B_SOURCE_ID]  = dev->source_id;
    dev->wd.regs[WD33C93B_SCSI_STATUS] = WD33C93B_CSR_RESET;
    sc98_irq(dev, 0);
}

static void
sc98_reset(void *priv)
{
    sc98_t *dev = (sc98_t *) priv;

    timer_stop(&dev->timer);
    dma_set_drq(dev->dma_channel, 0);
    dev->memory_bank      = 0;
    dev->board_dma_status = 0;
    memset(dev->board_regs, 0, sizeof(dev->board_regs));
    /* Board probe latch: the BIOS polls for a set bit 1 and a clear bit 3. */
    dev->board_regs[SC98_REG_BOARD_STATUS] = SC98_STATUS_READY;
    dev->board_regs[0x30] = dev->memory_bank;
    sc98_reset_wd_idle(dev, 1);
    if (dev->bios) {
        mem_mapping_set_exec(&dev->bios->mapping, dev->bios->rom);
        if (dev->rom_window_dirty) {
            mem_invalidate_range(dev->rom_addr, dev->rom_addr + SC98_ROM_WINDOW_SIZE - 1);
            flushmmucache();
            dev->rom_window_dirty = 0;
        }
    }
}

/* The BIOS reads 256 bytes, or whatever is left of the transfer, each time it
   finds the FIFO ready. */
static int
sc98_fifo_ready(const sc98_t *dev)
{
    return (dev->fifo_count >= SC98_FIFO_CHUNK) || (dev->fifo_count && !sc98_fifo_capture(dev));
}

static uint8_t
sc98_in(uint16_t port, void *priv)
{
    sc98_t *dev = (sc98_t *) priv;
    uint8_t val = 0xff;
    const int off = (port - dev->io_base) & 0x07;

    switch (off) {
        case 0:
            val = wd33c93b_port_read(&dev->wd, 0);
            break;

        case 2:
            if (dev->board_addr == SC98_REG_HOST_IRQ) {
                static const uint8_t irq_code[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x08,
                                                    0x10, 0x00, 0x00, 0x18, 0x00, 0x00,
                                                    0x20, 0x28 };
                val = (uint8_t) ((dev->source_id & 7) | ((dev->irq < (sizeof(irq_code) / sizeof(irq_code[0]))) ? irq_code[dev->irq] : 0x28));
            } else if (dev->board_addr >= WD33C93B_REG_COUNT) {
                val = dev->board_regs[dev->board_addr];
                /* The BIOS and protected-mode driver poll this bit before
                   each chunk on the byte FIFO port at base+6.  A captured
                   byte remains readable there even after the controller
                   itself has finished the command. */
                if ((dev->board_addr == SC98_REG_BOARD_STATUS) &&
                    (val & SC98_BOARD_FIFO_ENABLE) &&
                    ((dev->wd.regs[WD33C93B_AUX_STATUS] & WD33C93B_ASR_DBR) || sc98_fifo_ready(dev)))
                    val |= SC98_BOARD_FIFO_READY;
            } else {
                val = wd33c93b_port_read(&dev->wd, 1);
                dev->board_addr = dev->wd.addr;
            }
            break;

        case 4:
            val = (uint8_t) (dev->dma_channel & 0x03);
            break;

        case 6: {
            /* The board FIFO is available at base+6 while bit 2 of status
               register 0x37 is set.  Reading it does not disturb the
               controller's indirect register address. */
            if ((dev->board_regs[SC98_REG_BOARD_STATUS] & SC98_BOARD_FIFO_ENABLE) &&
                dev->fifo_count) {
                val = dev->fifo[dev->fifo_head];
                dev->fifo_head = (dev->fifo_head + 1) & (SC98_FIFO_SIZE - 1);
                dev->fifo_count--;
                if (!dev->fifo_count && dev->irq_deferred) {
                    dev->irq_deferred = 0;
                    sc98_update_irq(dev);
                }
                return val;
            }
            /* With the FIFO flag clear, base+6 is the WD33C93 data port.
               Temporary register selection does not change board_addr. */
            const uint8_t saved_addr = dev->wd.addr;
            dev->wd.addr             = WD33C93B_DATA;
            val = wd33c93b_port_read(&dev->wd, 1);
            dev->wd.addr = saved_addr;
            break;
        }

        default:
            break;
    }

    return val;
}

static void
sc98_out(uint16_t port, uint8_t value, void *priv)
{
    sc98_t *dev = (sc98_t *) priv;
    const int off = (port - dev->io_base) & 0x07;

    switch (off) {
        case 0:
            dev->board_addr = (uint8_t) (value & (SC98_BOARD_REGS - 1));
            if (dev->board_addr < WD33C93B_REG_COUNT)
                wd33c93b_port_write(&dev->wd, 0, dev->board_addr);
            break;

        case 2:
            if (dev->board_addr == SC98_REG_BOARD_CTRL) {
                const uint8_t previous = dev->memory_bank;
                dev->memory_bank       = value;
                dev->board_regs[dev->board_addr] = value;
                sc98_update_irq(dev);
                if (dev->bios && ((previous ^ value) & SC98_CTRL_ROM_BANK)) {
                    mem_mapping_set_exec(&dev->bios->mapping,
                                         dev->bios->rom + ((value & SC98_CTRL_ROM_BANK) ? SC98_ROM_WINDOW_SIZE : 0));
                    /* The bank switch can be executed from inside the ROM
                       window.  Compiled blocks at these physical addresses
                       belong to the old bank: discard them and flush the
                       fetch cache so the next dispatch uses the new bank.
                       Mark it dirty so a later board reset also discards
                       any blocks belonging to the non-default bank. */
                    dev->rom_window_dirty = 1;
                    mem_invalidate_range(dev->rom_addr, dev->rom_addr + SC98_ROM_WINDOW_SIZE - 1);
                    flushmmucache();
                }
                if ((value & SC98_CTRL_RESET) && !(previous & SC98_CTRL_RESET)) {
                    sc98_reset_wd_idle(dev, 1);
                    dev->board_addr = SC98_REG_BOARD_CTRL;
                }
                break;
            }
            if (dev->board_addr >= WD33C93B_REG_COUNT) {
                dev->board_regs[dev->board_addr] = value;
                /* The option ROM opens the configuration gate by writing
                   0x0C to board register 0x50, then polls register 0x37.
                   Opening the gate leaves the board ready (bit 1) and
                   clears the configuration-busy status (bit 3). */
                if ((dev->board_addr == SC98_REG_CONFIG_GATE) && (value == SC98_CONFIG_ENABLE)) {
                    dev->board_regs[SC98_REG_BOARD_STATUS] |= SC98_STATUS_READY;
                    dev->board_regs[SC98_REG_BOARD_STATUS] &= (uint8_t) ~SC98_STATUS_CONFIG_BUSY;
                }
                break;
            }
            if ((dev->board_addr == WD33C93B_COMMAND) &&
                (dev->board_regs[SC98_REG_BOARD_STATUS] & SC98_BOARD_FIFO_ENABLE) &&
                !dev->board_dma_status) {
                dev->fifo_head  = 0;
                dev->fifo_count = 0;
                if (dev->irq_deferred) {
                    dev->irq_deferred = 0;
                    dev->irq_pending  = 0;
                    sc98_update_irq(dev);
                }
            }
            wd33c93b_port_write(&dev->wd, 1, value);
            dev->board_addr = dev->wd.addr;
            sc98_kick(dev);
            break;

        case 4:
            if (value == 0x01) {
                dev->board_dma_status = 1;
                sc98_kick(dev);
            } else if (value == 0x02) {
                dev->board_dma_status = 0;
                timer_stop(&dev->timer);
            }
            break;

        case 6: {
            const uint8_t saved_addr = dev->wd.addr;
            dev->wd.addr             = WD33C93B_DATA;
            wd33c93b_port_write(&dev->wd, 1, value);
            dev->wd.addr = saved_addr;
            break;
        }

        default:
            break;
    }
}

static uint8_t
sc98_rom_readb(uint32_t addr, void *priv)
{
    const sc98_t *dev    = (const sc98_t *) priv;
    const uint32_t   bank   = (dev->memory_bank & SC98_CTRL_ROM_BANK) ? SC98_ROM_WINDOW_SIZE : 0;
    const uint32_t   offset = (addr - dev->rom_addr) & (SC98_ROM_WINDOW_SIZE - 1);

    return dev->bios->rom[bank + offset];
}

static uint16_t
sc98_rom_readw(uint32_t addr, void *priv)
{
    return (uint16_t) (sc98_rom_readb(addr, priv) | ((uint16_t) sc98_rom_readb(addr + 1, priv) << 8));
}

static uint32_t
sc98_rom_readl(uint32_t addr, void *priv)
{
    return (uint32_t) sc98_rom_readb(addr, priv) | ((uint32_t) sc98_rom_readb(addr + 1, priv) << 8) | ((uint32_t) sc98_rom_readb(addr + 2, priv) << 16) | ((uint32_t) sc98_rom_readb(addr + 3, priv) << 24);
}

static int
sc98_available(void)
{
    return rom_present(SC98_BIOS_107) || rom_present(SC98_BIOS_103) ||
           rom_present(SC98_BIOS_DIV0_107);
}

static void *
sc98_init(const device_t *info)
{
    sc98_t  *dev = (sc98_t *) calloc(1, sizeof(sc98_t));
    const char *bios_ver;
    const char *bios_file;
    uint16_t    base;
    uint8_t     bus;

    if (!dev)
        return NULL;

    base             = (uint16_t) device_get_config_int("base");
    dev->irq         = (uint8_t) device_get_config_int("irq");
    dev->source_id   = (uint8_t) device_get_config_int("scsi_id");
    dev->dma_channel = (uint8_t) device_get_config_int("dma");
    dev->io_base     = base;
    dev->rom_addr    = device_get_config_hex20("bios_addr");
    if ((base & 0x0007) || (dev->rom_addr && ((dev->rom_addr < 0xc0000) || (dev->rom_addr > 0xeffff) ||
        (dev->rom_addr & 0x0fff))) || (dev->irq >= 16) || (dev->source_id >= 8) ||
        (dev->dma_channel >= 8)) {
        pclog("[SC98] init rejected invalid config: I/O=%04X ROM=%05X IRQ=%u host_id=%u DMA=%u\n",
              base, dev->rom_addr, dev->irq, dev->source_id, dev->dma_channel);
        free(dev);
        return NULL;
    }

    if (dev->rom_addr != 0) {
        dev->bios = (rom_t *) calloc(1, sizeof(rom_t));
        if (dev->bios == NULL) {
            free(dev);
            return NULL;
        }

        bios_ver  = device_get_config_bios("bios_ver");
        bios_file = device_get_bios_file(info, bios_ver, 0);
        if (!bios_file || !rom_present(bios_file)) {
            pclog("[SC98] init failed: BIOS ROM is missing (%s)\n", bios_file ? bios_file : "(unset)");
            free(dev->bios);
            free(dev);
            return NULL;
        }
        if (rom_init(dev->bios, bios_file, dev->rom_addr, SC98_ROM_SIZE, SC98_ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL) != 0) {
            pclog("[SC98] init failed to load BIOS ROM: %s\n", bios_file);
            free(dev->bios);
            free(dev);
            return NULL;
        }
        sc98_log("[SC98] ROM loaded: %s map=%05X size=%04X window=%04X\n",
              bios_file, dev->rom_addr, SC98_ROM_SIZE,
              SC98_ROM_WINDOW_SIZE);

        mem_mapping_set_addr(&dev->bios->mapping, dev->rom_addr, SC98_ROM_WINDOW_SIZE);
        mem_mapping_set_handler(&dev->bios->mapping, sc98_rom_readb, sc98_rom_readw,
                                sc98_rom_readl, NULL, NULL, NULL);
        mem_mapping_set_p(&dev->bios->mapping, dev);
        mem_mapping_set_exec(&dev->bios->mapping, dev->bios->rom);
    }

    bus = scsi_get_bus();
    if (bus == 0xff) {
        pclog("[SC98] init failed: no free SCSI bus\n");
        if (dev->bios) {
            mem_mapping_disable(&dev->bios->mapping);
            mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
            mem_mapping_set_exec(&dev->bios->mapping, NULL);
            mem_mapping_set_p(&dev->bios->mapping, NULL);
            free(dev->bios->rom);
            dev->bios->rom = NULL;
        }
        free(dev);
        return NULL;
    }

    wd33c93b_init(&dev->wd, 20000000u);
    dev->wd.bus                = bus;
    dev->wd.priv               = dev;
    dev->wd.iface              = WD33C93B_IFACE_INDIRECT;
    dev->wd.own_id             = dev->source_id;
    dev->wd.own_id_valid       = 1;
    dev->wd.irq_ena            = sc98_irq;
    dev->wd.dma_enabled        = sc98_dma_enabled;
    dev->wd.dma_read           = sc98_dma_read;
    dev->wd.dma_write          = sc98_dma_write;
    dev->wd.scsibus.bus_device = bus;
    dev->wd.scsibus.priv       = dev;
    dev->wd.scsibus.timer      = sc98_bus_timer;

    wd33c93b_pace_init(&dev->wd, 0.2, SC98_BURST_US, SC98_START_US);

    timer_add(&dev->timer, sc98_timer_cb, dev, 0);
    sc98_reset(dev);
    io_sethandler(base, 8, sc98_in, NULL, NULL, sc98_out, NULL, NULL, dev);
    scsi_bus_set_speed(bus, 5000000.0);

    sc98_log("[SC98] initialized: bus=%u I/O=%04X IRQ=%u DMA=%u host_id=%u ROM=%05X\n",
          bus, dev->io_base, dev->irq, dev->dma_channel, dev->source_id,
          dev->rom_addr);

    return dev;
}

static void
sc98_close(void *priv)
{
    sc98_t *dev = (sc98_t *) priv;

    if (dev) {
        sc98_log("[SC98] closing bus=%u I/O=%04X\n", dev->wd.bus, dev->io_base);
        timer_disable(&dev->timer);
        wd33c93b_shutdown(&dev->wd);
        io_removehandler(dev->io_base, 8, sc98_in, NULL, NULL, sc98_out, NULL, NULL, dev);
        dma_set_drq(dev->dma_channel, 0);
        sc98_irq(dev, 0);
        if (dev->bios) {
            mem_mapping_disable(&dev->bios->mapping);
            mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
            mem_mapping_set_exec(&dev->bios->mapping, NULL);
            mem_mapping_set_p(&dev->bios->mapping, NULL);
            free(dev->bios->rom);
            dev->bios->rom = NULL;
        }
        /* The memory layer retains the disabled mapping node. Keep its
           rom_t container alive, as the mainline PC-9801-55 adapter does. */
        free(dev);
    }
}

// clang-format off
static const device_config_t sc98_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "sc98bios_107",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "SC-98II BIOS 1.07",
                .internal_name = "sc98bios_107",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = SC98_ROM_SIZE,
                .files         = { SC98_BIOS_107, "" }
            },
            {
                .name          = "SC-98II BIOS 1.03",
                .internal_name = "sc98bios_103",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = SC98_ROM_SIZE,
                .files         = { SC98_BIOS_103, "" }
            },
            {
                .name          = "SC-98II BIOS 1.07 + DIV0 (third-party)",
                .internal_name = "sc98bios_div0_107",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = SC98_ROM_SIZE,
                .files         = { SC98_BIOS_DIV0_107, "" }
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
            { .description = "None", .value = 0 },
            { .description = "D000H", .value = 0xd0000 },
            { .description = "D200H", .value = 0xd2000 },
            { .description = "D400H", .value = 0xd4000 },
            { .description = "D600H", .value = 0xd6000 },
            { .description = "D800H", .value = 0xd8000 },
            { .description = "DA00H", .value = 0xda000 },
            { .description = "DC00H", .value = 0xdc000 },
            { .description = "DE00H", .value = 0xde000 },
            { .description = "E800H", .value = 0xe8000 },
            { .description = "EA00H", .value = 0xea000 },
            { .description = "EC00H", .value = 0xec000 },
            { .description = "EE00H", .value = 0xee000 },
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

const device_t scsi_iodata_sc98_device = {
    .name          = "I-O DATA SC-98II SCSI",
    .internal_name = "iodata_sc98",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = sc98_init,
    .close         = sc98_close,
    .reset         = sc98_reset,
    .available     = sc98_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = sc98_config,
    .short_name    = "SC-98II"
};
