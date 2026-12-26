/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Logitech SoundMan Wave emulation.
 *
 *          Hardware:
 *            - Media Vision MVD1216 (Jazz16) Sound Blaster compatible DSP
 *            - Sierra Semiconductor SC18076 5-channel stereo analog mixer
 *            - Yamaha YMF278B (OPL4) FM + 24-voice wavetable synth + 2 MB YRW801 ROM
 *            - Intel 8031 MIDI microprocessor with 8 KB shared CODE/XDATA SRAM
 *            - MPU-401 UART interface (wired to 8031 serial RXD at 31,250 baud)
 *            - Optional Zilog Z5380 SCSI CD-ROM controller
 *            - IBM-standard game port
 *
 * Copyright 2026 86Box contributors.
 */

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/gameport.h>
#include <86box/io.h>
#include <86box/midi.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_ncr5380.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include <86box/snd_mpu401.h>
#include <86box/snd_opl.h>
#include <86box/snd_sb.h>

#include "mcs51/mcs51.h"

#define SMWAVE_CFG_PORT       0x0201
#define SMWAVE_WAKEUP         0xaf
#define SMWAVE_SET_PORTS      0x50

#define SMWAVE_MCU_RAM_SIZE   8192
#define SMWAVE_MIDI_FIFO_SIZE 2
#define SMWAVE_MCU_TICK_US    100
#define SMWAVE_UART_BIT_CYC   32 /* 12 MHz / 12 = 1 MHz machine cycles; 1e6 / 31250 = 32 */

#define SMWAVE_CTRL_MPRST     0x01
#define SMWAVE_CTRL_MPDRST    0x02
#define SMWAVE_CTRL_OPL4_SEL0 0x10
#define SMWAVE_CTRL_OPL4_SEL1 0x20
#define SMWAVE_CTRL_SCSI_MASK 0xc0

#ifdef ENABLE_SMWAVE_LOG
int smwave_do_log = ENABLE_SMWAVE_LOG;

static void
smwave_log(const char *fmt, ...)
{
    va_list ap;

    if (smwave_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define smwave_log(fmt, ...)
#endif

typedef struct smwave_t {
    sb_t sb;

    uint8_t  cfg_state;
    uint8_t  cfg_index;
    uint16_t base;
    uint16_t mpu_base;

    /* Control register & 8031 host interface */
    uint8_t ctrl_reg;
    uint8_t opl4_bus_mapped;
    uint8_t mp_addr_lo;
    uint8_t mp_addr_hi;
    uint8_t mcu_ram[SMWAVE_MCU_RAM_SIZE];

    /* 8031 MCU & 31,250-baud serial link from MPU-401 */
    mcs51_t   *mcu;
    pc_timer_t mcu_timer;
    int        mcu_running;
    int        mcu_cycle_debt;
    int        external_midi;

    uint8_t  midi_fifo[SMWAVE_MIDI_FIFO_SIZE];
    uint16_t fifo_r;
    uint16_t fifo_w;
    uint16_t fifo_count;

    uint16_t tx_shift;
    uint8_t  tx_bits_left;
    uint8_t  tx_bit_cycles;
    uint8_t  rxd_pin;

    /* Sierra SC18076 mixer */
    uint8_t sc_index;
    uint8_t sc_regs[0x11];
    double  gain_opl_l;
    double  gain_opl_r;
    double  gain_pcm_l;
    double  gain_pcm_r;
    double  gain_cd_l;
    double  gain_cd_r;
    double  gain_line_l;
    double  gain_line_r;
    void   *line_mon; /* the SC18076 playing the line in */
    double  gain_master_l;
    double  gain_master_r;

    /* Optional Zilog Z5380 SCSI */
    int     has_scsi;
    ncr_t   ncr;
} smwave_t;

/* ------------------------------------------------------------------ */
/* Sierra Semiconductor SC18076 Mixer                                  */
/* ------------------------------------------------------------------ */

static double
sc18076_chan_gain(uint8_t reg_val, uint8_t route_bit)
{
    if (!(reg_val & route_bit))
        return 0.0;

    const uint8_t atten = reg_val & 0x1f;
    if (atten >= 24)
        return 0.0;

    return pow(10.0, -(double) atten * 2.0 / 20.0);
}

static double
sc18076_master_gain(uint8_t reg_val)
{
    const uint8_t atten = reg_val & 0x7f;
    if (atten >= 96)
        return 0.0;

    return pow(10.0, -(double) atten * 0.75 / 20.0);
}

static void
smwave_mixer_recalc(smwave_t *smw)
{
    smw->gain_opl_l    = sc18076_chan_gain(smw->sc_regs[0x05], 0x20);
    smw->gain_opl_r    = sc18076_chan_gain(smw->sc_regs[0x06], 0x40);
    smw->gain_cd_l     = sc18076_chan_gain(smw->sc_regs[0x07], 0x20);
    smw->gain_cd_r     = sc18076_chan_gain(smw->sc_regs[0x08], 0x40);
    smw->gain_line_l   = sc18076_chan_gain(smw->sc_regs[0x03], 0x20);
    smw->gain_line_r   = sc18076_chan_gain(smw->sc_regs[0x04], 0x40);
    smw->gain_pcm_l    = sc18076_chan_gain(smw->sc_regs[0x09], 0x20);
    smw->gain_pcm_r    = sc18076_chan_gain(smw->sc_regs[0x0a], 0x40);
    smw->gain_master_l = sc18076_master_gain(smw->sc_regs[0x0b]);
    smw->gain_master_r = sc18076_master_gain(smw->sc_regs[0x0c]);
}

static void
smwave_mixer_reset(smwave_t *smw)
{
    memset(smw->sc_regs, 0, sizeof(smw->sc_regs));
    smw->sc_index      = 0;
    smw->sc_regs[0x00] = 0x18; /* Telephone muted */
    smw->sc_regs[0x01] = 0x38; /* Mic L muted */
    smw->sc_regs[0x02] = 0x58; /* Mic R muted */
    smw->sc_regs[0x03] = 0x20; /* Line In L */
    smw->sc_regs[0x04] = 0x40; /* Line In R */
    smw->sc_regs[0x05] = 0x20; /* OPL4 L: 0 dB, routed L */
    smw->sc_regs[0x06] = 0x40; /* OPL4 R: 0 dB, routed R */
    smw->sc_regs[0x07] = 0x20; /* CD L: 0 dB, routed L */
    smw->sc_regs[0x08] = 0x40; /* CD R: 0 dB, routed R */
    smw->sc_regs[0x09] = 0x20; /* PCM L: 0 dB, routed L */
    smw->sc_regs[0x0a] = 0x40; /* PCM R: 0 dB, routed R */
    smw->sc_regs[0x0b] = 0x00; /* Master L: 0 dB */
    smw->sc_regs[0x0c] = 0x00; /* Master R: 0 dB */
    smw->sc_regs[0x0d] = 0x88; /* Bass/Treble L flat */
    smw->sc_regs[0x0e] = 0x88; /* Bass/Treble R flat */
    smw->sc_regs[0x0f] = 0x00; /* Config 1 */
    smw->sc_regs[0x10] = 0x38; /* Config 2 */
    smwave_mixer_recalc(smw);
}

static uint8_t
smwave_mixer_read(uint16_t addr, void *priv)
{
    const smwave_t *smw = (const smwave_t *) priv;

    if (!(addr & 1))
        return smw->sc_index;

    if (smw->sc_index <= 0x10)
        return smw->sc_regs[smw->sc_index];

    return 0xff;
}

static void
smwave_mixer_write(uint16_t addr, uint8_t val, void *priv)
{
    smwave_t *smw = (smwave_t *) priv;

    if (!(addr & 1)) {
        smw->sc_index = val;
        return;
    }

    if (smw->sc_index <= 0x10) {
        smw->sc_regs[smw->sc_index] = val;
        smwave_mixer_recalc(smw);
        smwave_log("SMWAVE: SC18076 reg %02X = %02X\n", smw->sc_index, val);
    }
}

/* ------------------------------------------------------------------ */
/* Audio Streams                                                       */
/* ------------------------------------------------------------------ */

static void
smwave_get_pcm_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    smwave_t *smw = (smwave_t *) priv;
    sb_t     *sb  = &smw->sb;

    sb_dsp_update(&sb->dsp);

    const double scale_l = smw->gain_pcm_l * smw->gain_master_l;
    const double scale_r = smw->gain_pcm_r * smw->gain_master_r;

    for (int c = 0; c < len * 2; c += 2) {
        buffer[c]     += (int32_t) ((double) sb->dsp.buffer[c] * scale_l);
        buffer[c + 1] += (int32_t) ((double) sb->dsp.buffer[c + 1] * scale_r);
    }

    sb->dsp.pos = 0;
}

static void
smwave_get_opl4_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    smwave_t *smw = (smwave_t *) priv;
    sb_t     *sb  = &smw->sb;

    if (!sb->opl_enabled)
        return;

    const int32_t *opl_buf = sb->opl.update(sb->opl.priv);
    if (opl_buf == NULL)
        return;

    /* Undo YMFMChip::update()'s /= 2 so full-scale OPL4 output matches midi_opl4.c. */
    const double scale_l = 2.0 * smw->gain_opl_l * smw->gain_master_l;
    const double scale_r = 2.0 * smw->gain_opl_r * smw->gain_master_r;

    for (int c = 0; c < len * 2; c += 2) {
        buffer[c]     += (int32_t) ((double) opl_buf[c] * scale_l);
        buffer[c + 1] += (int32_t) ((double) opl_buf[c + 1] * scale_r);
    }

    sb->opl.reset_buffer(sb->opl.priv);
}

static void
smwave_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const smwave_t *smw    = (const smwave_t *) priv;
    const double    cd     = channel ? smw->gain_cd_r : smw->gain_cd_l;
    const double    master = channel ? smw->gain_master_r : smw->gain_master_l;

    *buffer = *buffer * cd * master;
}

/* Line In into the output mix as CD audio goes: the SC18076's line
   attenuators (03h/04h), then its master. */
static void
smwave_line_gain(void *priv, double *l, double *r)
{
    const smwave_t *smw = (const smwave_t *) priv;

    *l = smw->gain_line_l * smw->gain_master_l;
    *r = smw->gain_line_r * smw->gain_master_r;
}

/* ------------------------------------------------------------------ */
/* 8031 MIDI Microprocessor & MPU-401 Serial Link                     */
/* ------------------------------------------------------------------ */

static int
smwave_mpu_tx_ready_cb(void *priv)
{
    const smwave_t *smw = priv;

    if (smw->external_midi && (smw->sb.mpu->tx.count >= smw->sb.mpu->tx_limit))
        return 0;
    return !smw->mcu_running || ((smw->fifo_count + !!smw->tx_bits_left) < SMWAVE_MIDI_FIFO_SIZE);
}

static void
smwave_mpu_tx_cb(void *priv, uint8_t val)
{
    smwave_t *smw = priv;

    if (!smwave_mpu_tx_ready_cb(smw))
        return;

    /* The external connector runs in parallel with the 8031 serial input,
       including while the on-board processor is held in reset. */
    if (smw->external_midi)
        midi_tx_write(&smw->sb.mpu->tx, val);

    if (smw->mcu_running) {
        smw->midi_fifo[smw->fifo_w] = val;
        smw->fifo_w = (smw->fifo_w + 1) % SMWAVE_MIDI_FIFO_SIZE;
        smw->fifo_count++;
    }
}

static void
smwave_mcu_tick_cycle(void *priv)
{
    smwave_t *smw = (smwave_t *) priv;

    if (smw->tx_bits_left == 0) {
        if (smw->fifo_count > 0) {
            const uint8_t b = smw->midi_fifo[smw->fifo_r];
            smw->fifo_r = (smw->fifo_r + 1) % SMWAVE_MIDI_FIFO_SIZE;
            smw->fifo_count--;
            /* 1 start bit (0), 8 data bits LSB-first, 1 stop bit (1) */
            smw->tx_shift      = (1u << 9) | ((uint16_t) b << 1);
            smw->tx_bits_left  = 10;
            smw->tx_bit_cycles = SMWAVE_UART_BIT_CYC;
        } else {
            smw->rxd_pin = 1;
            return;
        }
    }

    smw->rxd_pin = smw->tx_shift & 1;
    if (--smw->tx_bit_cycles == 0) {
        smw->tx_shift >>= 1;
        smw->tx_bits_left--;
        smw->tx_bit_cycles = SMWAVE_UART_BIT_CYC;
    }
}

static uint8_t
smwave_mcu_read_code(void *priv, uint16_t addr)
{
    const smwave_t *smw = (const smwave_t *) priv;

    return smw->mcu_ram[addr & (SMWAVE_MCU_RAM_SIZE - 1)];
}

static uint8_t
smwave_mcu_read_xdata(void *priv, uint16_t addr)
{
    smwave_t *smw = (smwave_t *) priv;

    if (addr & 0x8000) {
        uint8_t ret = 0xff;
        if (smw->sb.opl.set_do_cycles)
            smw->sb.opl.set_do_cycles(smw->sb.opl.priv, 0);
        ret = smw->sb.opl.read(addr & 0x07, smw->sb.opl.priv);
        if (smw->sb.opl.set_do_cycles)
            smw->sb.opl.set_do_cycles(smw->sb.opl.priv, 1);
        return ret;
    }

    return smw->mcu_ram[addr & (SMWAVE_MCU_RAM_SIZE - 1)];
}

static void
smwave_mcu_write_xdata(void *priv, uint16_t addr, uint8_t val)
{
    smwave_t *smw = (smwave_t *) priv;

    if (addr & 0x8000) {
        smw->sb.opl.write(addr & 0x07, val, smw->sb.opl.priv);
        return;
    }

    smw->mcu_ram[addr & (SMWAVE_MCU_RAM_SIZE - 1)] = val;
}

static uint8_t
smwave_mcu_read_port(void *priv, int port)
{
    const smwave_t *smw = (const smwave_t *) priv;

    if (port == 3)
        return 0xfe | (smw->rxd_pin & 1);

    return 0xff;
}

static void
smwave_mcu_write_port(UNUSED(void *priv), UNUSED(int port), UNUSED(uint8_t val))
{
}

static void
smwave_mcu_poll(void *priv)
{
    smwave_t *smw = (smwave_t *) priv;

    if (!smw->mcu_running)
        return;

    timer_advance_u64(&smw->mcu_timer, SMWAVE_MCU_TICK_US * TIMER_USEC);

    const int budget = SMWAVE_MCU_TICK_US - smw->mcu_cycle_debt;
    if (budget > 0) {
        const int ran = mcs51_execute(smw->mcu, budget);
        smw->mcu_cycle_debt = ran - budget;
    } else {
        smw->mcu_cycle_debt -= SMWAVE_MCU_TICK_US;
    }
}

static void
smwave_update_opl4_bus_mux(smwave_t *smw)
{
    const uint8_t want = !!(smw->ctrl_reg & SMWAVE_CTRL_OPL4_SEL0);

    if (want == smw->opl4_bus_mapped)
        return;

    if (want) {
        io_sethandler(0x0380, 0x0002,
                      smw->sb.opl.read, NULL, NULL,
                      smw->sb.opl.write, NULL, NULL, smw->sb.opl.priv);
    } else {
        io_removehandler(0x0380, 0x0002,
                         smw->sb.opl.read, NULL, NULL,
                         smw->sb.opl.write, NULL, NULL, smw->sb.opl.priv);
    }
    smw->opl4_bus_mapped = want;
}

static void
smwave_update_mcu_state(smwave_t *smw)
{
    const int want_run = (smw->ctrl_reg & (SMWAVE_CTRL_MPRST | SMWAVE_CTRL_MPDRST)) ==
                         (SMWAVE_CTRL_MPRST | SMWAVE_CTRL_MPDRST);

    if (want_run == smw->mcu_running)
        return;

    if (want_run) {
        smw->fifo_r         = 0;
        smw->fifo_w         = 0;
        smw->fifo_count     = 0;
        smw->tx_shift       = 0;
        smw->tx_bits_left   = 0;
        smw->tx_bit_cycles  = 0;
        smw->rxd_pin        = 1;
        smw->mcu_cycle_debt = 0;
        mcs51_reset(smw->mcu);
        smw->mcu_running = 1;
        timer_set_delay_u64(&smw->mcu_timer, SMWAVE_MCU_TICK_US * TIMER_USEC);
        smwave_log("SMWAVE: 8031 released from reset\n");
    } else {
        smw->mcu_running = 0;
        timer_disable(&smw->mcu_timer);
        smwave_log("SMWAVE: 8031 held in reset\n");
    }
}

static void
smwave_update_scsi_irq(smwave_t *smw)
{
    static const int scsi_irqs[4] = { 0, 3, 10, 9 };

    if (smw->has_scsi)
        ncr5380_set_irq(&smw->ncr, scsi_irqs[(smw->ctrl_reg & SMWAVE_CTRL_SCSI_MASK) >> 6]);
}

static uint8_t
smwave_mcu_read(uint16_t addr, void *priv)
{
    const smwave_t *smw = (const smwave_t *) priv;

    switch (addr & 0x07) {
        case 0x04: /* MP Data Register */
            if (smw->mcu_running)
                return 0xff;
            return smw->mcu_ram[((uint16_t) (smw->mp_addr_hi & 0x1f) << 8) | smw->mp_addr_lo];

        case 0x07: /* Control Register */
            return smw->ctrl_reg;

        default:
            return 0xff;
    }
}

static void
smwave_mcu_write(uint16_t addr, uint8_t val, void *priv)
{
    smwave_t *smw = (smwave_t *) priv;

    switch (addr & 0x07) {
        case 0x04: /* MP Data Register */
            if (!smw->mcu_running)
                smw->mcu_ram[((uint16_t) (smw->mp_addr_hi & 0x1f) << 8) | smw->mp_addr_lo] = val;
            break;

        case 0x05: /* MP Lower Address */
            smw->mp_addr_lo = val;
            break;

        case 0x06: /* MP Upper Address */
            smw->mp_addr_hi = val & 0x1f;
            break;

        case 0x07: /* Control Register */
            smw->ctrl_reg = val;
            smwave_update_opl4_bus_mux(smw);
            smwave_update_scsi_irq(smw);
            smwave_update_mcu_state(smw);
            break;

        default:
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Zilog Z5380 SCSI Interface (BAM+10h..1Bh)                           */
/* ------------------------------------------------------------------ */

static uint8_t
smwave_scsi_read(uint16_t addr, void *priv)
{
    smwave_t   *smw = (smwave_t *) priv;
    const uint8_t off = addr & 0x1f;

    if (off >= 0x10 && off <= 0x17)
        return ncr5380_read(off - 0x10, &smw->ncr);

    if (off == 0x18 || off == 0x1a)
        return ncr5380_read(0x00, &smw->ncr);

    if (off == 0x19)
        return (smw->ncr.mode & MODE_DMA) ? 0x01 : 0x00;

    return 0xff;
}

static void
smwave_scsi_write(uint16_t addr, uint8_t val, void *priv)
{
    smwave_t   *smw = (smwave_t *) priv;
    const uint8_t off = addr & 0x1f;

    if (off >= 0x10 && off <= 0x17) {
        ncr5380_write(off - 0x10, val, &smw->ncr);
        return;
    }

    if (off == 0x18 || off == 0x1a) {
        ncr5380_write(0x00, val, &smw->ncr);
        return;
    }

    if (off == 0x1b)
        ncr5380_reset(&smw->ncr);
}

/* ------------------------------------------------------------------ */
/* Base Address Configuration Register (BACR at 0x201)                 */
/* ------------------------------------------------------------------ */

static void
smwave_remap_opl(smwave_t *smw, uint16_t new_base)
{
    sb_t *sb = &smw->sb;

    if (!sb->opl_enabled)
        return;

    if (smw->base) {
        io_removehandler(smw->base, 0x0004,
                         sb->opl.read, NULL, NULL,
                         sb->opl.write, NULL, NULL, sb->opl.priv);
        io_removehandler(smw->base + 8, 0x0002,
                         sb->opl.read, NULL, NULL,
                         sb->opl.write, NULL, NULL, sb->opl.priv);
    }

    if (new_base) {
        io_sethandler(new_base, 0x0004,
                      sb->opl.read, NULL, NULL,
                      sb->opl.write, NULL, NULL, sb->opl.priv);
        io_sethandler(new_base + 8, 0x0002,
                      sb->opl.read, NULL, NULL,
                      sb->opl.write, NULL, NULL, sb->opl.priv);
    }
}

static void
smwave_set_ports(smwave_t *smw, uint8_t val)
{
    sb_t          *sb       = &smw->sb;
    const uint16_t new_base = (val & 0x70) ? (0x0200 | (val & 0x70)) : 0;
    const uint8_t  bam_bits = val & 0x03;
    const uint16_t new_mpu  = bam_bits ? (0x0300 | (bam_bits << 4)) : 0;

    if (new_base != smw->base) {
        if (smw->base) {
            io_removehandler(smw->base + 4, 0x0002,
                             smwave_mixer_read, NULL, NULL,
                             smwave_mixer_write, NULL, NULL, smw);
        }

        smwave_remap_opl(smw, new_base);
        sb_dsp_setaddr(&sb->dsp, new_base);

        if (new_base) {
            io_sethandler(new_base + 4, 0x0002,
                          smwave_mixer_read, NULL, NULL,
                          smwave_mixer_write, NULL, NULL, smw);
        }

        smw->base = new_base;
    }

    if (new_mpu != smw->mpu_base) {
        if (smw->mpu_base) {
            io_removehandler(smw->mpu_base + 4, 0x0004,
                             smwave_mcu_read, NULL, NULL,
                             smwave_mcu_write, NULL, NULL, smw);
            if (smw->has_scsi) {
                io_removehandler(smw->mpu_base + 0x10, 0x000c,
                                 smwave_scsi_read, NULL, NULL,
                                 smwave_scsi_write, NULL, NULL, smw);
            }
        }

        if (sb->mpu)
            mpu401_change_addr(sb->mpu, new_mpu);

        if (new_mpu) {
            io_sethandler(new_mpu + 4, 0x0004,
                          smwave_mcu_read, NULL, NULL,
                          smwave_mcu_write, NULL, NULL, smw);
            if (smw->has_scsi) {
                io_sethandler(new_mpu + 0x10, 0x000c,
                              smwave_scsi_read, NULL, NULL,
                              smwave_scsi_write, NULL, NULL, smw);
            }
        }

        smw->mpu_base = new_mpu;
    }

    smwave_log("SMWAVE: BACR=%02X -> SBA=%04X BAM=%04X\n", val, smw->base, smw->mpu_base);
}

static void
smwave_config_write(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    smwave_t *smw = (smwave_t *) priv;

    switch (smw->cfg_state) {
        case 0:
            if (val >= (SMWAVE_WAKEUP - 3) && val <= SMWAVE_WAKEUP) {
                smw->cfg_index = SMWAVE_WAKEUP - val;
                smw->cfg_state = 1;
            }
            break;

        case 1:
            if (val == (uint8_t) (SMWAVE_SET_PORTS + smw->cfg_index))
                smw->cfg_state = 2;
            else
                smw->cfg_state = 0;
            break;

        case 2:
            smwave_set_ports(smw, val);
            smw->cfg_state = 0;
            break;

        default:
            smw->cfg_state = 0;
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Device Lifecycle                                                    */
/* ------------------------------------------------------------------ */

static void *
smwave_init(UNUSED(const device_t *info))
{
    smwave_t *smw = (smwave_t *) calloc(1, sizeof(smwave_t));
    sb_t     *sb  = &smw->sb;

    smw->base          = 0;
    smw->mpu_base      = 0;
    smw->rxd_pin       = 1;
    smw->external_midi = device_get_config_int("external_midi");
    smw->has_scsi      = device_get_config_int("scsi");

    /* Yamaha YMF278B (OPL4) with 2 MB YRW801 ROM */
    sb->opl_enabled = 1;
    fm_driver_get_cs(FM_YMF278B, &sb->opl);

    /* MVD1216 Jazz16 DSP */
    sb_dsp_set_real_opl(&sb->dsp, 0);
    sb_dsp_init(&sb->dsp, SBPRO_DSP_301, SB_SUBTYPE_MVD1216, sb);
    sb_dsp_setaddr(&sb->dsp, 0);
    sb_dsp_setdma16_supported(&sb->dsp, 1);
    sb_dsp_setdma16_enabled(&sb->dsp, 1);

    /* Sierra SC18076 mixer */
    smwave_mixer_reset(smw);
    sb->mixer_enabled = 1;

    /* Fixed OPL3/AdLib ports at 388h..38Bh */
    io_sethandler(0x0388, 0x0004,
                  sb->opl.read, NULL, NULL,
                  sb->opl.write, NULL, NULL, sb->opl.priv);

    /* Audio streams: PCM on I_NORMAL, OPL4 (44.1 kHz native) on I_WT */
    sb->src_snd          = sound_source_add_stream(I_NORMAL, smwave_get_pcm_buffer, smw);
    sb->dsp.clock        = sound_source_get_pos_ptr(sb->src_snd);
    sb->dsp.sbleftrighti = 0;
    sound_in_add_split_handler(sb_put_buffer_sbpro, sb);
    sound_in_start_input();

    sb->src_wt = sound_source_add_stream(I_WT, smwave_get_opl4_buffer, smw);
    sound_source_set_label(sb->src_wt, "OPL4");
    if (sb->opl.set_clock != NULL)
        sb->opl.set_clock(sb->opl.priv, sound_source_get_pos_ptr(sb->src_wt));

    sound_set_cd_audio_filter(smwave_filter_cd_audio, smw);
    smw->line_mon = sound_line_monitor_add(smwave_line_gain, smw);

    /* Intel 8031 MIDI microprocessor */
    const mcs51_callbacks_t mcu_cb = {
        .read_code   = smwave_mcu_read_code,
        .read_xdata  = smwave_mcu_read_xdata,
        .write_xdata = smwave_mcu_write_xdata,
        .read_port   = smwave_mcu_read_port,
        .write_port  = smwave_mcu_write_port,
        .tick_cycle  = smwave_mcu_tick_cycle,
        .priv        = smw
    };
    smw->mcu = mcs51_create(&mcu_cb);
    timer_add(&smw->mcu_timer, smwave_mcu_poll, smw, 0);

    /* MPU-401 UART wired to 8031 serial RXD */
    if (device_get_config_int("mpu401")) {
        sb->mpu = (mpu_t *) calloc(1, sizeof(mpu_t));
        mpu401_set_tx_cb(sb->mpu, smwave_mpu_tx_cb, smwave_mpu_tx_ready_cb, smw);
        mpu401_init(sb->mpu, 0, 0, M_UART, device_get_config_int("receive_input401"));
        /* The idle status reads A8h; SETUP.EXE's MPU-401 test requires
           exactly that before it sends the reset. */
        mpu401_set_status_clear(sb->mpu, 0x17);
    }
    sb_dsp_set_mpu(&sb->dsp, sb->mpu);

    /* Optional Zilog Z5380 SCSI */
    if (smw->has_scsi) {
        smw->ncr.bus  = scsi_get_bus();
        smw->ncr.priv = smw;
        ncr5380_reset(&smw->ncr);
        ncr5380_set_irq(&smw->ncr, 0);
    }

    /* Game port (200h..207h) */
    if (device_get_config_int("gameport")) {
        sb->gameport      = gameport_add(&gameport_200_device);
        sb->gameport_addr = 0x200;
    }

    /* BACR write-only configuration port at 201h */
    io_sethandler(SMWAVE_CFG_PORT, 1,
                  NULL, NULL, NULL,
                  smwave_config_write, NULL, NULL, smw);

    return smw;
}

static void
smwave_close(void *priv)
{
    smwave_t *smw = (smwave_t *) priv;
    sb_t     *sb  = &smw->sb;

    timer_stop(&smw->mcu_timer);
    if (smw->mcu) {
        mcs51_destroy(smw->mcu);
        smw->mcu = NULL;
    }

    sound_source_remove(sb->src_snd);
    sound_source_remove(sb->src_wt);
    sound_line_monitor_remove(smw->line_mon);
    sb_dsp_close(&sb->dsp);

    free(sb->mpu);
    sb->mpu = NULL;

    free(smw);
}

static void
smwave_reset(void *priv)
{
    smwave_t *smw = (smwave_t *) priv;

    smw->ctrl_reg = 0x00;
    smwave_update_opl4_bus_mux(smw);
    smwave_update_scsi_irq(smw);
    smwave_update_mcu_state(smw);
    smwave_set_ports(smw, 0x00);
    smwave_mixer_reset(smw);
}

static int
smwave_available(void)
{
    return rom_present("roms/sound/yamaha/yrw801.rom");
}

static uint32_t
smwave_scsi_buses(const device_t *dev)
{
    return device_get_config_int("scsi") ? 1 : 0;
}

static const device_config_t smwave_config[] = {
    {
        .name        = "mpu401",
        .description = "Enable MPU-401",
        .type        = CONFIG_BINARY,
        .default_int = 1
    },
    {
        .name        = "gameport",
        .description = "Enable Game port",
        .type        = CONFIG_BINARY,
        .default_int = 1
    },
    {
        .name        = "external_midi",
        .description = "Pass MIDI to external output",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "scsi",
        .description = "Enable SCSI",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "receive_input401",
        .description = "Receive MIDI input (MPU-401)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t soundman_wave_device = {
    .name          = "Logitech SoundMan Wave",
    .internal_name = "soundman_wave",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = smwave_init,
    .close         = smwave_close,
    .reset         = smwave_reset,
    .available     = smwave_available,
    .speed_changed = sb_speed_changed,
    .force_redraw  = NULL,
    .config        = smwave_config,
    .scsi_buses    = smwave_scsi_buses
};
