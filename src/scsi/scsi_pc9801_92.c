/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-9801-92 SCSI interface, using the WD33C93B
 *          SCSI controller core.
 *
 *          The PC-9801-92 is the PC-98 C-Bus successor of the PC-9801-55.
 *          The WD33C93B is reached through the same indirect address/data
 *          pair at 0CC0h/0CC2h, with the board registers at indirect
 *          30h..35h. On top of that the board has a 32 KiB transfer FIFO
 *          (0C84h byte count, 1C84h data port) used by the CPU transfer
 *          half of the ROM, and a 128 KiB banked option ROM.
 */
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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
#include <86box/scsi_wd33c93b.h>
#include <86box/scsi_pc98.h>
#include <86box/rom.h>

#ifndef RELEASE_BUILD
static void pc98_92_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
pc98_92_log(const char *fmt, ...)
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
#    define pc98_92_log(...) ((void) 0)
#endif

#define PC98_92_ROM             "roms/scsi/nec/pc9801_92/pc9801_92.bin"
#define PC98_92_ROM_SIZE        0x20000
#define PC98_92_ROM_WINDOW_SIZE 0x1000
#define PC98_92_FIFO_SIZE       0x8000

/* PC-9801-92 board clock: 40 MHz active oscillator. The WD33C93B
   datasheet limits its CLK input to 20 MHz, so the controller sees half
   of the board oscillator (20 MHz). The WD33C93B core timing
   calculations use this divided WD CLK, not the 40 MHz board clock. */
#define PC98_92_BOARD_OSC_HZ 40000000u
#define PC98_92_WD_CLK_DIV   2u
#define PC98_92_WD_CLK_HZ    (PC98_92_BOARD_OSC_HZ / PC98_92_WD_CLK_DIV)


#define PC98_92_REG_MEMORY_BANK   0x30
#define PC98_92_REG_MEMORY_WINDOW 0x31
#define PC98_92_REG_VENDOR_LATCH  0x32
#define PC98_92_REG_RESET_IRQ     0x33
#define PC98_92_REG_FIFO_GUARD    0x34
#define PC98_92_REG_FIFO_ADJUST   0x35

#define PC98_92_IRQ_ENABLE 0x04
#define PC98_92_BUS_RESET  0x02

#define PC98_92_TRANSFER_DMA 0
#define PC98_92_TRANSFER_CPU 1

/* Data moves in bursts of this length, and the first one takes at least the start
   time: the BIOS clears the FIFO after it has started it, and would discard a
   short reply that was already there. */
#define PC98_92_BURST_US 50.0
#define PC98_92_START_US 10.0

typedef struct pc98_92_t {
    wd33c93b_t wd;
    pc_timer_t timer;
    uint8_t    board_addr;
    uint8_t    memory_bank;
    uint8_t    reg32;
    uint8_t    board_dma_status;
    uint8_t    dma_channel;
    uint8_t    dma_switch;
    uint8_t    source_id;
    uint8_t    irq;
    uint8_t    irq_pending;
    uint8_t    irq_line;
    uint8_t    transfer_mode;
    uint8_t    rom_enabled;
    uint8_t    fifo_guard;
    uint8_t    fifo_adjust;
    uint8_t    fifo_started;
    uint8_t    fifo_dir;
    uint8_t    fifo_irq_armed; /* 34h bit 0 written since the FIFO last stopped */
    uint8_t   *fifo;
    uint32_t   fifo_head;
    uint32_t   fifo_count;
    uint16_t   fifo_hold; /* last word read from the FIFO output latch */
    uint16_t   io_base;
    uint16_t   fifo_count_port;
    uint16_t   fifo_data_port;
    uint32_t   rom_addr;
    rom_t     *bios;
} pc98_92_t;

static int pc98_92_missing_rom_reported;

/* FIFO read interrupt, as the Win98 SCSICBUS.MPD driver uses it (not yet
   confirmed on a real card). For a CPU-mode read the driver writes E1h to 34h
   and starts the FIFO; its ISR drains the FIFO only when 34h bit 4 is set, and
   otherwise stops the FIFO and handles the WD33C93B status.
   - 34h bit 0 enables the interrupt; 34h bit 4 reports it while the FIFO runs
     in the read direction and is half full, or holds the end of a transfer.
     The level that raises it on a real card is not known.
   - Once the host has set 34h bit 0, the WD33C93B interrupt is kept off the
     line until the FIFO is stopped, so stopping it gives the WD interrupt a
     fresh edge. The option ROM never sets bit 0 and is unaffected. */
static int
pc98_92_fifo_irq(const pc98_92_t *dev)
{
    return (dev->transfer_mode == PC98_92_TRANSFER_CPU) && (dev->fifo_guard & 0x01) &&
           dev->fifo_started && !dev->fifo_dir &&
           ((dev->fifo_count >= (PC98_92_FIFO_SIZE / 2)) ||
            ((dev->fifo_count > 0) && (dev->wd.state != WD33C93B_STATE_TRANSFER)));
}

static void
pc98_92_update_irq(pc98_92_t *dev)
{
    const int wd   = dev->irq_pending &&
                     !((dev->transfer_mode == PC98_92_TRANSFER_CPU) && dev->fifo_started &&
                       dev->fifo_irq_armed);
    const int line = (wd || pc98_92_fifo_irq(dev)) && (dev->memory_bank & PC98_92_IRQ_ENABLE);

    if (line && !dev->irq_line) {
        picint(1u << dev->irq);
        dev->irq_line = 1;
    } else if (!line && dev->irq_line) {
        picintc(1u << dev->irq);
        dev->irq_line = 0;
    }
}

static void
pc98_92_irq(void *priv, int state)
{
    pc98_92_t *dev   = (pc98_92_t *) priv;
    dev->irq_pending = state ? 1 : 0;
    pc98_92_update_irq(dev);
}

static uint32_t
pc98_92_rom_bank_offset(const pc98_92_t *dev)
{
    const uint32_t half = (dev->transfer_mode == PC98_92_TRANSFER_CPU) ? 0x10000 : 0x00000;
    const uint32_t bank = (dev->memory_bank >> 5) & 7;
    return half + (bank * PC98_92_ROM_WINDOW_SIZE);
}

static int
pc98_92_transfer_ready(const pc98_92_t *dev)
{
    if (dev->transfer_mode == PC98_92_TRANSFER_CPU)
        return dev->fifo_started != 0;
    return dev->board_dma_status != 0;
}

static int
pc98_92_fifo_push(pc98_92_t *dev, uint8_t val)
{
    if (dev->fifo_count >= PC98_92_FIFO_SIZE) {
        /* Observed on the real card (PROBE92 v3, FIFO2): a write while full
           does not advance the pointer or count; every byte of that access
           lands in the head slot. Thus DEAD leaves 00DE, BEEF leaves 00BE
           and a dword 11223344 leaves 0011 in the first word. */
        dev->fifo[(dev->fifo_head + dev->fifo_count) & (PC98_92_FIFO_SIZE - 1)] = val;
        return -1;
    }
    dev->fifo[(dev->fifo_head + dev->fifo_count) & (PC98_92_FIFO_SIZE - 1)] = val;
    dev->fifo_count++;
    pc98_92_update_irq(dev);
    return 0;
}

static int
pc98_92_fifo_pop(pc98_92_t *dev, uint8_t *val)
{
    if (dev->fifo_count == 0)
        return -1;
    *val = dev->fifo[dev->fifo_head];
    dev->fifo_head = (dev->fifo_head + 1) & (PC98_92_FIFO_SIZE - 1);
    dev->fifo_count--;
    pc98_92_update_irq(dev);
    return 0;
}

static int
pc98_92_dma_enabled(void *priv)
{
    const pc98_92_t *dev = (const pc98_92_t *) priv;

    /* In CPU-FIFO mode the WD33C93B is still driving DMA cycles: the 92
       board feeds its 32 KiB FIFO from the chip's demand-DMA handshake.
       The host starts the FIFO (register 35h) only after issuing the
       Transfer Information command, so the chip must choose the DMA path
       even while the FIFO is stopped; dma_write()/dma_read() stall until
       the FIFO is started. */
    if (dev->transfer_mode == PC98_92_TRANSFER_CPU)
        return 1;
    return pc98_92_transfer_ready(dev);
}

static int
pc98_92_system_dma_read(pc98_92_t *dev, uint8_t *val)
{
    int ret;

    if (!dev->board_dma_status || (dev->dma_switch == 1))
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
pc98_92_system_dma_write(pc98_92_t *dev, uint8_t val)
{
    int ret;

    if (!dev->board_dma_status || (dev->dma_switch == 1))
        return -1;

    dma_set_drq(dev->dma_channel, 1);
    ret = dma_channel_write(dev->dma_channel, val);
    dma_set_drq(dev->dma_channel, 0);
    if (ret == DMA_NODATA || (ret & DMA_VERIFY))
        return -1;

    return 0;
}

static int
pc98_92_dma_read(void *priv, uint8_t *val)
{
    pc98_92_t *dev = (pc98_92_t *) priv;

    if (dev->transfer_mode == PC98_92_TRANSFER_CPU) {
        if (!dev->fifo_started)
            return -1;
        return pc98_92_fifo_pop(dev, val);
    }
    return pc98_92_system_dma_read(dev, val);
}

static int
pc98_92_dma_write(void *priv, uint8_t val)
{
    pc98_92_t *dev = (pc98_92_t *) priv;

    if (dev->transfer_mode == PC98_92_TRANSFER_CPU) {
        /* The WD33C93B keeps the byte and retries while the FIFO is full.
           Only host writes overwrite the head slot. */
        if (!dev->fifo_started || (dev->fifo_count >= PC98_92_FIFO_SIZE))
            return -1;
        return pc98_92_fifo_push(dev, val);
    }
    return pc98_92_system_dma_write(dev, val);
}

/* The bus engine reports the target's delay in scsibus.period, which the pacing
   below picks up when the data phase starts. */
static void
pc98_92_bus_timer(UNUSED(void *priv), UNUSED(double period))
{
}

/* Time per byte in microseconds: the slower of the SCSI bus and the DMA channel. */
static double
pc98_92_byte_us(const pc98_92_t *dev)
{
    const double bus_us = 1000000.0 / scsi_bus_get_speed(dev->wd.bus);
    const double sync_us = wd33c93b_sync_active(&dev->wd) ? ((double) wd33c93b_transfer_byte_ps(&dev->wd) / 1000000.0) : 0.0;
    const double chip_us = fmax(bus_us, sync_us);

    return (dev->transfer_mode == PC98_92_TRANSFER_DMA) ? fmax(chip_us, pc98_dma_byte_us(dev->dma_channel)) : chip_us;
}

static int
pc98_92_transferring(const pc98_92_t *dev)
{
    return (dev->wd.state == WD33C93B_STATE_TRANSFER) && (dev->wd.tx_mode != WD33C93B_TX_PIO) && pc98_92_transfer_ready(dev);
}

/* Start the timer for a new or resumed transfer. */
static void
pc98_92_kick(pc98_92_t *dev)
{
    if (!pc98_92_transferring(dev) || (dev->wd.pace_started && timer_is_enabled(&dev->timer)))
        return;

    dev->wd.pace_byte_us = pc98_92_byte_us(dev);
    timer_stop(&dev->timer);
    timer_on_auto(&dev->timer, wd33c93b_pace_start(&dev->wd));
}

static void
pc98_92_timer_cb(void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;

    if (pc98_92_transferring(dev)) {
        wd33c93b_pace_grant(&dev->wd);
        wd33c93b_service_dma(&dev->wd);
    }

    if (pc98_92_transferring(dev))
        timer_on_auto(&dev->timer, wd33c93b_pace_next(&dev->wd));
    else
        timer_stop(&dev->timer);
    pc98_92_update_irq(dev);
}

static void
pc98_92_reset_wd_idle(pc98_92_t *dev, int reset_targets)
{
    if (reset_targets) {
        for (uint8_t id = 0; id < SCSI_ID_MAX; id++)
            scsi_device_reset(&scsi_devices[dev->wd.bus][id]);
    }

    wd33c93b_reset(&dev->wd);
    if (dev->rom_enabled) {
        /* With SW2-8 ON the option ROM runs at POST and consumes the
           power-on/hard-reset CSR, so ASR reads 0x00 by the time DOS runs.
           With SW2-8 OFF no option ROM runs: the pending reset interrupt
           remains and a real probe read CC0h = 80h. */
        (void) wd33c93b_port_read(&dev->wd, 0);
        wd33c93b_port_write(&dev->wd, 0, WD33C93B_SCSI_STATUS);
        (void) wd33c93b_port_read(&dev->wd, 1);
    }

    dev->wd.addr                 = 0;
    dev->board_addr              = 0;
    dev->wd.own_id               = dev->source_id;
    dev->wd.own_id_valid         = 1;
    dev->wd.cdbsize              = (uint8_t) (0x40 | dev->source_id); /* FS=01: divide-by-three, EAF off */
    dev->wd.fs_divisor            = 3; /* FS=01 strap: divide-by-three, as SC-98II */
    dev->wd.regs[WD33C93B_OWN_ID]      = dev->wd.cdbsize;
    dev->wd.regs[WD33C93B_SOURCE_ID]   = dev->source_id;
    dev->wd.regs[WD33C93B_SCSI_STATUS] = WD33C93B_CSR_RESET;
    pc98_92_irq(dev, 0);
}

static void
pc98_92_reset(void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;

    timer_stop(&dev->timer);
    if (dev->dma_switch != 1)
        dma_set_drq(dev->dma_channel, 0);
    /* Reset state observed on a real card booting with SW2-8 OFF (option
       ROM locked out): 30h=00, 32h=00, 34h=48, 35h reads 58h. With the
       ROM enabled the option ROM initializes these to 30h=2Ch, 32h=06,
       34h=40h before DOS starts. */
    dev->reg32            = 0x00;
    /* With SW2-8 ON the POST-time bank state carries MEM1 (08h): real
       card snapshot after POST is 2Ch. With SW2-8 OFF it is untouched at 00h. */
    dev->memory_bank      = dev->rom_enabled ? 0x08 : 0x00;
    dev->board_dma_status = 0;
    dev->fifo_guard       = 0x40;
    dev->fifo_adjust      = 0;
    dev->fifo_started     = 0;
    dev->fifo_irq_armed   = 0;
    dev->fifo_dir         = 0;
    dev->fifo_head        = 0;
    dev->fifo_count       = 0;
    dev->fifo_hold        = 0;
    pc98_92_reset_wd_idle(dev, 1);
    mem_mapping_set_exec(&dev->bios->mapping, dev->bios->rom + pc98_92_rom_bank_offset(dev));
    if (dev->rom_enabled)
        mem_mapping_enable(&dev->bios->mapping);
    else
        mem_mapping_disable(&dev->bios->mapping);
    /* The bank switch may have happened while executing from inside the
       ROM window; drop compiled blocks for the old bank as well. */
    mem_invalidate_range(dev->rom_addr, dev->rom_addr + PC98_92_ROM_WINDOW_SIZE - 1);
    flushmmucache();
}

/* 86Box numbers PC-98 interrupt levels by their 8259 IRQ line; the card
   manual's INT0/1/2/3/5/6 correspond to IRQ 3/5/6/9/12/13 (same as the 55). */
static uint8_t
pc98_92_irq_code(const uint8_t irq)
{
    switch (irq) {
        case 3: return 0;
        case 5: return 1;
        case 6: return 2;
        case 9: return 3;
        case 12: return 4;
        case 13: return 5;
        default: return 0xff;
    }
}

static uint8_t
pc98_92_in(uint16_t port, void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;

    switch ((port - dev->io_base) & 0x07) {
        case 0:
            return wd33c93b_port_read(&dev->wd, 0);

        case 2:
            switch (dev->board_addr) {
                case PC98_92_REG_MEMORY_BANK:
                    return dev->memory_bank;
                case PC98_92_REG_MEMORY_WINDOW:
                    return (uint8_t) (0x60 | (((dev->rom_addr - 0xd0000) >> 13) & 7));
                case PC98_92_REG_VENDOR_LATCH:
                    return dev->reg32;
                case PC98_92_REG_RESET_IRQ:
                    return (uint8_t) ((dev->source_id & 7) | (pc98_92_irq_code(dev->irq) << 3));
                case PC98_92_REG_FIFO_GUARD:
                    /* Real card: R34 low bit3 reads 1 while WD33C93B has an
                       interrupt pending (WD reset pending with SW2-8 OFF:
                       R34=48h; after the option ROM clears it: 40h). Bits
                       7-5 are the written control latch; the writes in probe
                       T34 (00/40/80/C0) confirm bits 7-6. Bit 4 is the FIFO
                       read interrupt (see pc98_92_fifo_irq()). */
                    return (uint8_t) ((dev->fifo_guard & 0xe0) | (pc98_92_fifo_irq(dev) ? 0x10 : 0x00) | ((dev->wd.regs[WD33C93B_AUX_STATUS] & WD33C93B_ASR_INT) ? 0x08 : 0x00));
                case PC98_92_REG_FIFO_ADJUST:
                    /* Real-card readback: 35h reads back mode/CW1 plus status bits
                       0x58 (probe: write 00/40/80/A0 -> read 58/58/D8/F8).
                       Bit 4 follows the DMA/CPU transfer switch: Win98's
                       SCSI.INF installs a DMA-mode -92 as a -55 (*nEC0551,
                       no FIFO ports), and SCSICBUS.MPD selects FIFO transfers
                       from this bit alone. */
                    return (uint8_t) ((dev->fifo_adjust & 0xa0) | 0x48 | ((dev->transfer_mode == PC98_92_TRANSFER_CPU) ? 0x10 : 0x00));
                default:
                    break;
            }
            if (dev->board_addr < WD33C93B_REG_COUNT) {
                const uint8_t val = wd33c93b_port_read(&dev->wd, 1);
                dev->board_addr   = dev->wd.addr;
                return val;
            }
            return 0xff;

        case 4:
            /* Bits 7,5-2 read back high on real hardware; the low two bits
               are the raw SW1 7-8 switch code: 0=DMA 0, 1=disabled,
               2=DMA 2, 3=DMA 3. Real probe: DMA 3 -> BFh, ON-OFF -> BDh. */
            return (uint8_t) (0xbc | (dev->dma_switch & 0x03));

        default:
            return 0xff;
    }
}

static void
pc98_92_out(uint16_t port, uint8_t value, void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;

    switch ((port - dev->io_base) & 0x07) {
        case 0:
            dev->board_addr = value & 0x3f;
            if (dev->board_addr < WD33C93B_REG_COUNT)
                wd33c93b_port_write(&dev->wd, 0, dev->board_addr);
            break;

        case 2:
            switch (dev->board_addr) {
                case PC98_92_REG_MEMORY_BANK: {
                    const uint8_t previous = dev->memory_bank;
                    dev->memory_bank       = value;
                    pc98_92_log("[PC98-92] board control=%02X (ROM bank=%u IRQ enable=%u bus reset=%u)\n",
                                value, (value >> 5) & 7,
                                !!(value & PC98_92_IRQ_ENABLE), !!(value & PC98_92_BUS_RESET));
                    pc98_92_update_irq(dev);
                    mem_mapping_set_exec(&dev->bios->mapping,
                                         dev->bios->rom + pc98_92_rom_bank_offset(dev));
                    if (((previous >> 5) & 7) != ((value >> 5) & 7)) {
                        /* Compiled blocks at this window's physical addresses
                           belong to the old bank: discard them and flush the
                           fetch cache so the next dispatch uses the new bank. */
                        mem_invalidate_range(dev->rom_addr, dev->rom_addr + PC98_92_ROM_WINDOW_SIZE - 1);
                        flushmmucache();
                    }
                    if ((value & PC98_92_BUS_RESET) && !(previous & PC98_92_BUS_RESET)) {
                        pc98_92_reset_wd_idle(dev, 1);
                        dev->board_addr = PC98_92_REG_MEMORY_BANK;
                    }
                    return;
                }
                case PC98_92_REG_MEMORY_WINDOW:
                    /* DIP switch readback only. */
                    return;
                case PC98_92_REG_VENDOR_LATCH:
                    dev->reg32 = (uint8_t) ~value;
                    return;
                case PC98_92_REG_RESET_IRQ:
                    /* Read only. */
                    return;
                case PC98_92_REG_FIFO_GUARD:
                    dev->fifo_guard = value;
                    if (value & 0x01)
                        dev->fifo_irq_armed = 1;
                    pc98_92_log("[PC98-92] FIFO guard=%02X\n", value);
                    pc98_92_update_irq(dev);
                    return;
                case PC98_92_REG_FIFO_ADJUST:
                    dev->fifo_adjust = value;
                    if ((value & 0xc0) == 0x80) {
                        dev->fifo_started = 1;
                        dev->fifo_dir     = (value & 0x20) ? 1 : 0;
                        pc98_92_kick(dev);
                    } else if ((value & 0xc0) == 0x40) {
                        dev->fifo_started = 0;
                        dev->fifo_irq_armed = 0;
                        timer_stop(&dev->timer);
                    }
                    pc98_92_log("[PC98-92] FIFO adjust=%02X started=%u dir=%u\n", value, dev->fifo_started, dev->fifo_dir);
                    pc98_92_update_irq(dev);
                    return;
                default:
                    break;
            }
            if (dev->board_addr < WD33C93B_REG_COUNT) {
                wd33c93b_port_write(&dev->wd, 1, value);
                dev->board_addr = dev->wd.addr;
                pc98_92_kick(dev);
            }
            break;

        case 4:
            if (value == 0x01) {
                dev->board_dma_status = 1;
                if (dev->transfer_mode == PC98_92_TRANSFER_DMA)
                    pc98_92_kick(dev);
            } else if (value == 0x02) {
                dev->board_dma_status = 0;
                timer_stop(&dev->timer);
            }
            break;

        default:
            break;
    }
}

/* 0C84h: FIFO byte count (read) / clear FIFO (write). */
static uint8_t
pc98_92_fifo_count_inb(UNUSED(uint16_t port), void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;
    if (!dev->fifo_started)
        return 0xff;
    if ((dev->wd.state == WD33C93B_STATE_TRANSFER) && pc98_92_transfer_ready(dev))
        wd33c93b_service_dma(&dev->wd);
    return (uint8_t) dev->fifo_count;
}

static uint16_t
pc98_92_fifo_count_inw(UNUSED(uint16_t port), void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;
    if (!dev->fifo_started)
        return 0xffff;
    if ((dev->wd.state == WD33C93B_STATE_TRANSFER) && pc98_92_transfer_ready(dev))
        wd33c93b_service_dma(&dev->wd);
    return (uint16_t) dev->fifo_count;
}

static uint32_t
pc98_92_fifo_count_inl(UNUSED(uint16_t port), void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;
    if (!dev->fifo_started)
        return 0xffffffff;
    if ((dev->wd.state == WD33C93B_STATE_TRANSFER) && pc98_92_transfer_ready(dev))
        wd33c93b_service_dma(&dev->wd);
    return dev->fifo_count;
}

static void
pc98_92_fifo_count_out(pc98_92_t *dev)
{
    dev->fifo_head  = 0;
    dev->fifo_count = 0;
    pc98_92_update_irq(dev);
    if ((dev->wd.state == WD33C93B_STATE_TRANSFER) && pc98_92_transfer_ready(dev))
        wd33c93b_service_dma(&dev->wd);
}

static void
pc98_92_fifo_count_outb(UNUSED(uint16_t port), UNUSED(uint8_t val), void *priv)
{
    pc98_92_fifo_count_out((pc98_92_t *) priv);
}

static void
pc98_92_fifo_count_outw(UNUSED(uint16_t port), UNUSED(uint16_t val), void *priv)
{
    pc98_92_fifo_count_out((pc98_92_t *) priv);
}

static void
pc98_92_fifo_count_outl(UNUSED(uint16_t port), UNUSED(uint32_t val), void *priv)
{
    pc98_92_fifo_count_out((pc98_92_t *) priv);
}

/* 1C84h: FIFO data port (8/16/32-bit accesses). */
static uint32_t
pc98_92_fifo_data_in(pc98_92_t *dev, int bytes)
{
    uint32_t val = 0;
    uint8_t  b;
    int      popped = 0;

    /* With the FIFO stopped the data port reads all ones on the real card. */
    if (!dev->fifo_started)
        return (bytes == 4) ? 0xffffffffu : ((1u << (8 * bytes)) - 1u);

    for (int i = 0; i < bytes; i++) {
        if (pc98_92_fifo_pop(dev, &b) == 0) {
            val |= ((uint32_t) b) << (8 * i);
            popped++;
        } else {
            /* Empty FIFO: real PROBE92 v3 reads return the last word read
               (3FFF or DFFF depending on fill), through count reads and a
               count-port clear; only stopping the FIFO returns FFFF. */
            b = (uint8_t) (dev->fifo_hold >> ((8 * i) & 15));
            val |= ((uint32_t) b) << (8 * i);
        }
    }

    /* Remember the last complete word taken from the output latch. */
    if (popped == bytes) {
        if (bytes == 2)
            dev->fifo_hold = (uint16_t) val;
        else if (bytes == 4)
            dev->fifo_hold = (uint16_t) (val >> 16);
        else if (bytes == 1)
            dev->fifo_hold = (uint16_t) ((dev->fifo_hold & 0xff00u) | val);
    }
    if ((dev->wd.state == WD33C93B_STATE_TRANSFER) && pc98_92_transfer_ready(dev))
        wd33c93b_service_dma(&dev->wd);
    return val;
}

static uint8_t
pc98_92_fifo_data_inb(UNUSED(uint16_t port), void *priv)
{
    return (uint8_t) pc98_92_fifo_data_in((pc98_92_t *) priv, 1);
}

static uint16_t
pc98_92_fifo_data_inw(UNUSED(uint16_t port), void *priv)
{
    return (uint16_t) pc98_92_fifo_data_in((pc98_92_t *) priv, 2);
}

static uint32_t
pc98_92_fifo_data_inl(UNUSED(uint16_t port), void *priv)
{
    return pc98_92_fifo_data_in((pc98_92_t *) priv, 4);
}

static void
pc98_92_fifo_data_out(pc98_92_t *dev, uint32_t val, int bytes)
{
    for (int i = 0; i < bytes; i++)
        (void) pc98_92_fifo_push(dev, (uint8_t) (val >> (8 * i)));
    if ((dev->wd.state == WD33C93B_STATE_TRANSFER) && pc98_92_transfer_ready(dev))
        wd33c93b_service_dma(&dev->wd);
}

static void
pc98_92_fifo_data_outb(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc98_92_fifo_data_out((pc98_92_t *) priv, val, 1);
}

static void
pc98_92_fifo_data_outw(UNUSED(uint16_t port), uint16_t val, void *priv)
{
    pc98_92_fifo_data_out((pc98_92_t *) priv, val, 2);
}

static void
pc98_92_fifo_data_outl(UNUSED(uint16_t port), uint32_t val, void *priv)
{
    pc98_92_fifo_data_out((pc98_92_t *) priv, val, 4);
}

static uint8_t
pc98_92_rom_readb(uint32_t addr, void *priv)
{
    const pc98_92_t *dev    = (const pc98_92_t *) priv;
    const uint32_t   offset = pc98_92_rom_bank_offset(dev) + ((addr - dev->rom_addr) & (PC98_92_ROM_WINDOW_SIZE - 1));

    return dev->bios->rom[offset & (PC98_92_ROM_SIZE - 1)];
}

static uint16_t
pc98_92_rom_readw(uint32_t addr, void *priv)
{
    return (uint16_t) (pc98_92_rom_readb(addr, priv) | ((uint16_t) pc98_92_rom_readb(addr + 1, priv) << 8));
}

static uint32_t
pc98_92_rom_readl(uint32_t addr, void *priv)
{
    return (uint32_t) pc98_92_rom_readb(addr, priv) | ((uint32_t) pc98_92_rom_readb(addr + 1, priv) << 8) |
           ((uint32_t) pc98_92_rom_readb(addr + 2, priv) << 16) | ((uint32_t) pc98_92_rom_readb(addr + 3, priv) << 24);
}

static int
pc98_92_available(void)
{
    const int available = rom_present(PC98_92_ROM);

    if (available) {
        if (pc98_92_missing_rom_reported)
            pc98_92_log("[PC98-92] required ROM is now available\n");
        pc98_92_missing_rom_reported = 0;
    } else if (!pc98_92_missing_rom_reported) {
        pclog("[PC98-92] SCSI option hidden: install a 128 KiB PC-9801-92 ROM as %s\n", PC98_92_ROM);
        pc98_92_missing_rom_reported = 1;
    }

    return available;
}

static void *
pc98_92_init(const device_t *info)
{
    pc98_92_t *dev = (pc98_92_t *) calloc(1, sizeof(pc98_92_t));
    uint8_t    bus;

    if (!dev)
        return NULL;

    dev->transfer_mode = (uint8_t) device_get_config_int("transfer");
    dev->io_base       = (uint16_t) device_get_config_int("base");
    /* Manual table (CPU FIFO ports per SW3/SW4): CC0h -> C84h/1C84h,
       CD0h -> D84h/1D84h, CE0h -> E84h/1E84h, CF0h -> F84h/1F84h. */
    dev->fifo_count_port = (uint16_t) (0x0c84 + ((dev->io_base - 0x0cc0) << 4));
    dev->fifo_data_port  = (uint16_t) (dev->fifo_count_port + 0x1000);
    dev->irq           = (uint8_t) device_get_config_int("irq");
    dev->source_id     = (uint8_t) device_get_config_int("scsi_id");
    dev->dma_switch    = (uint8_t) device_get_config_int("dma");
    dev->dma_channel   = (dev->dma_switch == 1) ? 0 : dev->dma_switch;
    dev->rom_enabled   = device_get_config_int("rom_enable") ? 1 : 0;
    dev->rom_addr      = device_get_config_hex20("bios_addr");

    if ((pc98_92_irq_code(dev->irq) == 0xff) || (dev->source_id >= 8) ||
        (dev->dma_switch > 3) ||
        (dev->transfer_mode > PC98_92_TRANSFER_CPU) || (dev->rom_addr < 0xd0000) ||
        (dev->rom_addr > 0xde000) || ((dev->rom_addr & 0x1fff) != 0)) {
        pclog("[PC98-92] init rejected invalid config: IRQ=%u host_id=%u DMA_SW=%u mode=%u ROM=%05X\n",
              dev->irq, dev->source_id, dev->dma_switch, dev->transfer_mode, dev->rom_addr);
        free(dev);
        return NULL;
    }

    dev->fifo = (uint8_t *) calloc(PC98_92_FIFO_SIZE, 1);
    dev->bios = (rom_t *) calloc(1, sizeof(rom_t));
    if ((dev->fifo == NULL) || (dev->bios == NULL)) {
        free(dev->fifo);
        free(dev->bios);
        free(dev);
        return NULL;
    }

    if (!rom_present(PC98_92_ROM) || (rom_init(dev->bios, PC98_92_ROM, dev->rom_addr, PC98_92_ROM_SIZE, PC98_92_ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL) != 0)) {
        pclog("[PC98-92] init failed to load ROM: %s\n", PC98_92_ROM);
        free(dev->fifo);
        free(dev->bios);
        free(dev);
        return NULL;
    }
    pc98_92_log("[PC98-92] ROM loaded: %s map=%05X size=%05X window=%04X mode=%u\n",
                PC98_92_ROM, dev->rom_addr, PC98_92_ROM_SIZE, PC98_92_ROM_WINDOW_SIZE, dev->transfer_mode);

    mem_mapping_set_addr(&dev->bios->mapping, dev->rom_addr, PC98_92_ROM_WINDOW_SIZE);
    mem_mapping_set_handler(&dev->bios->mapping, pc98_92_rom_readb, pc98_92_rom_readw,
                            pc98_92_rom_readl, NULL, NULL, NULL);
    mem_mapping_set_p(&dev->bios->mapping, dev);
    mem_mapping_set_exec(&dev->bios->mapping, dev->bios->rom);

    bus = scsi_get_bus();
    if (bus == 0xff) {
        pclog("[PC98-92] init failed: no free SCSI bus\n");
        mem_mapping_disable(&dev->bios->mapping);
        mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
        mem_mapping_set_exec(&dev->bios->mapping, NULL);
        mem_mapping_set_p(&dev->bios->mapping, NULL);
        free(dev->bios->rom);
        free(dev->bios);
        free(dev->fifo);
        free(dev);
        return NULL;
    }

    wd33c93b_init(&dev->wd, PC98_92_WD_CLK_HZ);
    dev->wd.bus                = bus;
    dev->wd.priv               = dev;
    dev->wd.iface              = WD33C93B_IFACE_INDIRECT;
    dev->wd.own_id             = dev->source_id;
    dev->wd.own_id_valid       = 1;
    dev->wd.irq_ena            = pc98_92_irq;
    dev->wd.dma_enabled        = pc98_92_dma_enabled;
    dev->wd.dma_read           = pc98_92_dma_read;
    dev->wd.dma_write          = pc98_92_dma_write;
    dev->wd.scsibus.bus_device = bus;
    dev->wd.scsibus.priv       = dev;
    dev->wd.scsibus.timer      = pc98_92_bus_timer;

    wd33c93b_pace_init(&dev->wd, 0.1, PC98_92_BURST_US, PC98_92_START_US);

    timer_add(&dev->timer, pc98_92_timer_cb, dev, 0);
    pc98_92_reset(dev);
    io_sethandler(dev->io_base, 6, pc98_92_in, NULL, NULL, pc98_92_out, NULL, NULL, dev);
    io_sethandler(dev->fifo_count_port, 4, pc98_92_fifo_count_inb, pc98_92_fifo_count_inw, pc98_92_fifo_count_inl,
                  pc98_92_fifo_count_outb, pc98_92_fifo_count_outw, pc98_92_fifo_count_outl, dev);
    io_sethandler(dev->fifo_data_port, 4, pc98_92_fifo_data_inb, pc98_92_fifo_data_inw, pc98_92_fifo_data_inl,
                  pc98_92_fifo_data_outb, pc98_92_fifo_data_outw, pc98_92_fifo_data_outl, dev);
    scsi_bus_set_speed(bus, 10000000.0);

    pc98_92_log("[PC98-92] initialized (WD33C93B): bus=%u I/O=%04X IRQ=%u DMA=%u host_id=%u ROM=%05X mode=%s\n",
                bus, dev->io_base, dev->irq, dev->dma_switch, dev->source_id, dev->rom_addr,
                dev->transfer_mode == PC98_92_TRANSFER_CPU ? "CPU FIFO" : "DMA");

    return dev;
}

static void
pc98_92_close(void *priv)
{
    pc98_92_t *dev = (pc98_92_t *) priv;

    if (dev) {
        pc98_92_log("[PC98-92] closing bus=%u I/O=%04X\n", dev->wd.bus, dev->io_base);
        timer_disable(&dev->timer);
        wd33c93b_shutdown(&dev->wd);
        io_removehandler(dev->io_base, 6, pc98_92_in, NULL, NULL, pc98_92_out, NULL, NULL, dev);
        io_removehandler(dev->fifo_count_port, 4, pc98_92_fifo_count_inb, pc98_92_fifo_count_inw, pc98_92_fifo_count_inl,
                         pc98_92_fifo_count_outb, pc98_92_fifo_count_outw, pc98_92_fifo_count_outl, dev);
        io_removehandler(dev->fifo_data_port, 4, pc98_92_fifo_data_inb, pc98_92_fifo_data_inw, pc98_92_fifo_data_inl,
                         pc98_92_fifo_data_outb, pc98_92_fifo_data_outw, pc98_92_fifo_data_outl, dev);
        dma_set_drq(dev->dma_channel, 0);
        pc98_92_irq(dev, 0);
        mem_mapping_disable(&dev->bios->mapping);
        mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
        mem_mapping_set_exec(&dev->bios->mapping, NULL);
        mem_mapping_set_p(&dev->bios->mapping, NULL);
        free(dev->bios->rom);
        free(dev->bios);
        free(dev->fifo);
        free(dev);
    }
}

/* SW1 sets the host ID (1-3), IRQ (4-6) and DMA channel (7-8).
   SW2 sets the ROM window (1-7) and enables the BIOS at power-on (8).
   SW3/SW4 select the I/O base. SW5 selects DMA (1-2) or CPU FIFO (2-3). */
// clang-format off
static const device_config_t pc98_92_config[] = {
    {
        .name           = "bios_ver",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "pc9801_92",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "PC-9801-92",
                .internal_name = "pc9801_92",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = PC98_92_ROM_SIZE,
                .files         = { PC98_92_ROM, "" }
            },
            { .files_no = 0 }
        }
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
            { .description = "", .value = 0 }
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
            { .description = "INT0 (IRQ 3)", .value = 3 },
            { .description = "INT1 (IRQ 5)", .value = 5 },
            { .description = "INT2 (IRQ 6)", .value = 6 },
            { .description = "INT3 (IRQ 9)", .value = 9 },
            { .description = "INT5 (IRQ 12)", .value = 12 },
            { .description = "INT6 (IRQ 13)", .value = 13 },
            { .description = "", .value = 0 }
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
            { .description = "Disabled",  .value = 1 },
            { .description = "Channel 2", .value = 2 },
            { .description = "Channel 3", .value = 3 },
            { .description = "", .value = 0 }
        },
        .bios           = { { 0 } }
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
            { .description = "D000H", .value = 0xd0000 },
            { .description = "D200H", .value = 0xd2000 },
            { .description = "D400H", .value = 0xd4000 },
            { .description = "D600H", .value = 0xd6000 },
            { .description = "D800H", .value = 0xd8000 },
            { .description = "DA00H", .value = 0xda000 },
            { .description = "DC00H", .value = 0xdc000 },
            { .description = "DE00H", .value = 0xde000 },
            { .description = "", .value = 0 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "rom_enable",
        .description    = "Enable SCSI BIOS",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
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
            { .description = "", .value = 0 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "transfer",
        .description    = "Mode",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "DMA",      .value = PC98_92_TRANSFER_DMA },
            { .description = "CPU FIFO", .value = PC98_92_TRANSFER_CPU },
            { .description = "", .value = 0 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t scsi_pc9801_92_device = {
    .name          = "NEC PC-9801-92 SCSI (WD33C93B)",
    .internal_name = "pc9801_92_scsi",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_92_init,
    .close         = pc98_92_close,
    .reset         = pc98_92_reset,
    .available     = pc98_92_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc98_92_config,
    .short_name    = "PC-9801-92"
};
