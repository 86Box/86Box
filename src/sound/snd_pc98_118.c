/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-9801-118 sound board ("CanBe Sound 2").
 *
 *          The board carries a YMF297-F, which is an OPN3-L section
 *          (YM288-compatible FM and SSG) and an OPL3 section
 *          (YMF262-compatible) in one package, plus a CS4232 codec for
 *          the WSS-compatible PCM path.  This file models the FM/OPL3
 *          half, the CS4232 WSS PCM path with its PC-98 ADRS register,
 *          the MPU-401 MIDI UART, the joystick port, the board control
 *          registers and the Sound ID port.
 *
 *          The PnP path is an evidence-based ISA PnP model, not a dump of
 *          the card's option ROM. Its ID byte, single logical device and
 *          programmable resources follow the real-hardware PNP118 tool by
 *          drachen6jp; unpublished descriptor bytes are explicitly modeled.
 *          Non-PnP hosts use the DIP-selected fixed resources. The CS4232 is
 *          modeled at the register/protocol level, like snd_cs423x.c;
 *          downloaded patch bytes are retained, not executed by an MCU.
 *
 *          Port map in non-PnP mode (from the 1997 *Error15 notes,
 *          NP2kai's board118.c and the Linux 2.5 PC-98 patches):
 *            0188h-018Eh  OPN3-L (bank 0 at 0188/018A, bank 1 at 018C/018E)
 *            1488h-148Bh  OPL3 (bank 0 at 1488/1489, bank 1 at 148A/148B)
 *            148Ch/148Dh  MPU-401 data / status
 *            148Eh/148Fh  board control index / data
 *            0A460h       Sound ID
 *           0CC000h       sound BIOS (16 KiB, non-PnP with SW4 off)
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/isapnp.h>
#include <86box/mem.h>
#include <86box/midi.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/gameport.h>
#include <86box/pc98_log.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include <86box/snd_ad1848.h>
#include <86box/snd_mpu401.h>
#include <86box/snd_pc98_opn.h>
#include <86box/rom.h>
#include <86box/pc98_rom.h>

/* 33.8688 MHz / 2, the oscillator the 118 feeds the YMF297. */
#define PC98_118_CLOCK 16934400u

/* Sound BIOS window.  In non-PnP mode with SW4 off the board decodes a
 * 16 KiB BIOS at CC000h; the 1997 notes report its contents are binary
 * identical to the 86 board's INT5/188h sound ROM, so a pc9801 sound.rom
 * is accepted as a fallback when no 118 dump is present. */
#define PC98_118_ROM_SIZE 0x4000
#define PC98_118_ROM_ADDR 0x000cc000u

/* Fixed non-PnP port window.  With a PC-9801-86 in the same machine the
 * board moves its Sound ID to B460h and its OPN window to 288h, exactly as
 * the real hardware's strapping does. */
#define PC98_118_WSS_BASE  0x0f40u
#define PC98_118_ID_BASE   0x00a460u
#define PC98_118_ID86_BASE 0x00b460u
#define PC98_118_FW_SIZE   0x10000u

static const char *const pc98_118_rom_sound_bios[] = {
    "roms/machines/pc9801_118/118_E316.BIN",
    "roms/machines/pc9801/sound.rom",
    NULL
};

/* Jumpers [5][6]: FM interrupt level. */
static const int pc98_118_fm_irq_table[4] = { 12, 13, 10, 3 };
/* Jumpers [8][9]: PCM interrupt level. */
static const int pc98_118_pcm_irq[4] = { 12, 5, 10, 3 };

/* ADRS (F40h): IRQ in bits 5-3, playback DMA in bits 1-0, and a
 * separate recording channel in bit 2 (Linux PC-98 cs4232 driver). */
static const int pc98_118_adrs_irq[8] = { -1, 3, 5, 10, 12, -1, -1, -1 };
static const int pc98_118_adrs_dma[4] = { -1, 0, 1, 3 };

/* 148Eh index 21h selects the MIDI interrupt: 0 is INT41, 3 is INT0. */
static const int pc98_118_midi_irq[4] = { 10, 6, 5, 3 };

static uint8_t
pc98_118_adrs_value(int irq, int dma)
{
    uint8_t val = 0x00u;

    switch (irq) {
        case 3:
            val |= 0x08u;
            break;
        case 5:
            val |= 0x10u;
            break;
        case 10:
            val |= 0x18u;
            break;
        case 12:
            val |= 0x20u;
            break;
        default:
            break;
    }

    switch (dma) {
        case 0:
            val |= 0x01u;
            break;
        case 1:
            val |= 0x02u;
            break;
        case 3:
            val |= 0x03u;
            break;
        default:
            break;
    }

    return val;
}

typedef struct pc98_118_t {
    pc98_opn_t *opn;

    void    *src_fm;

    rom_t   *bios;
    int      has_rom;

    uint8_t id_mask;
    uint8_t cfg_index;
    uint8_t cfg_data;
    uint8_t control;

    int fm_irq_level;
    uint16_t irq_state;
    int pcm_irq_level;
    int irq;
    int initial_irq;
    int pcm_irq;
    int dma;
    int group;
    int pnp;
    int dma_channels;
    int active;
    uint16_t id_observer;
    void *pnp_card;
    uint8_t pnp_rom[128]; /* persistent mutable copy for isapnp */
    uint16_t resource[8];
    uint16_t initial_resource[8];
    uint16_t resource_mapped[8];
    uint16_t legacy_slot[16];
    uint8_t legacy_ctrl;

    ad1848_t ad1848;
    void    *src_pcm;

    uint8_t  adrs;
    uint8_t  mix_index;
    uint8_t  mix_data[256];
    void *line_monitor;
    uint8_t *rhythm_rom;

    mpu_t   *mpu;
    int      midi_irq_sel;
    int      midi_irq;
    uint8_t  midi_change_allowed;
    int      receive_input;
    int      midi_irq_enabled;
    int      midi_irq_pending;

    void    *gameport;

    uint8_t  fw_ram[PC98_118_FW_SIZE];
    uint16_t fw_address;
    uint8_t  fw_state;
    uint8_t  fw_address_low;

    uint16_t id_port;
    uint16_t opn_base;
    uint16_t opl_base;
    uint16_t cfg_base;
    uint16_t midi_base;
    uint16_t fw_base;
    uint16_t wss_base;
    uint16_t mix_base;
    uint16_t mapped_fifo;
    uint16_t mapped_mix;
} pc98_118_t;

static void pc98_118_map(pc98_118_t *dev, int enable);
static void pc98_118_legacy_apply(pc98_118_t *dev);

static void
pc98_118_update_irq(pc98_118_t *dev)
{
    uint16_t lines = (dev->active && dev->fm_irq_level && dev->irq > 0) ? (1u << dev->irq) : 0;

    if (dev->active && dev->pcm_irq_level && dev->ad1848.irq > 0)
        lines |= 1u << dev->ad1848.irq;
    if (dev->active && dev->midi_irq_enabled && dev->midi_irq_pending && dev->midi_irq > 0)
        lines |= 1u << dev->midi_irq;

    uint16_t cleared = dev->irq_state & ~lines;
    uint16_t raised = lines & ~dev->irq_state;
    dev->irq_state = lines;
    if (cleared)
        picintc(cleared);
    if (raised)
        picint(raised);
}

static void
pc98_118_pcm_irq_update(void *priv, int level)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    dev->pcm_irq_level = level;
    pc98_118_update_irq(dev);
}

static void
pc98_118_fm_irq(void *priv, int level)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    dev->fm_irq_level = level;
    pc98_118_update_irq(dev);
}

/* ------------------------------------------------------------------ */
/* Sound ID (0A460h)                                                   */
/* ------------------------------------------------------------------ */

/*
 * Bits 7-4 carry the sound-source ID: 1000b is "CanBe, FM and PCM".
 * Bit 0 enables the extended OPN bank and channels. Linux initializes
 * CanBe with ID | 03h, so bit 1 must not mute the entire FM/OPL3 stream.
 */
static uint8_t
pc98_118_id_in(UNUSED(uint16_t port), void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    return (uint8_t) (0x80u | dev->id_mask);
}

static void
pc98_118_id_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if ((dev->id_mask ^ val) & 1u)
        pc98_opn_set_extended(dev->opn, val & 1u);
    dev->id_mask = val & ((dev->pnp || dev->group == 5) ? 1u : 3u);
}

/* ------------------------------------------------------------------ */
/* OPN3-L at 0188h-018Eh                                               */
/* ------------------------------------------------------------------ */

static uint8_t
pc98_118_opn_in(uint16_t port, void *priv)
{
    pc98_118_t *dev   = (pc98_118_t *) priv;
    const uint32_t index = (uint32_t) ((port - dev->opn_base) >> 1);

    if (port & 1u)
        return 0xffu;
    if ((!dev->pnp && dev->group != 5 && (dev->id_mask & 2u)) ||
        ((index >= 2u) && !(dev->id_mask & 1u)))
        return 0xffu;

    return pc98_opn_read(dev->opn, index);
}

static void
pc98_118_opn_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_118_t *dev   = (pc98_118_t *) priv;
    const uint32_t index = (uint32_t) ((port - dev->opn_base) >> 1);

    if (port & 1u)
        return;
    if ((!dev->pnp && dev->group != 5 && (dev->id_mask & 2u)) ||
        ((index >= 2u) && !(dev->id_mask & 1u)))
        return;

    pc98_opn_write(dev->opn, index, val);
}

/* ------------------------------------------------------------------ */
/* OPL3 at 1488h-148Bh                                                 */
/* ------------------------------------------------------------------ */

static uint8_t
pc98_118_opl_in(uint16_t port, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    return pc98_opn_read(dev->opn, 4u + (uint32_t) (port - dev->opl_base));
}

static void
pc98_118_opl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    pc98_opn_write(dev->opn, 4u + (uint32_t) (port - dev->opl_base), val);
}

/* ------------------------------------------------------------------ */
/* CS4232 WSS codec, F40h-F47h                                         */
/* ------------------------------------------------------------------ */

/* F40h: ADRS, the PC-98-only address/IRQ/DMA select byte. */
static uint8_t
pc98_118_adrs_in(UNUSED(uint16_t port), void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    return dev->adrs;
}

static void
pc98_118_adrs_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;
    const int   irq = pc98_118_adrs_irq[(val >> 3) & 7u];
    const int   dma = pc98_118_adrs_dma[val & 3u];

    dev->adrs = (uint8_t) (val & ~0x40u);

    if (irq >= 0)
        ad1848_setirq(&dev->ad1848, irq);

    if (dma >= 0) {
        ad1848_setdma(&dev->ad1848, dma);
        ad1848_setdma2(&dev->ad1848,
                       ((val & 0x04u) && (dma < 2)) ? (dma ^ 1) : dma);
    }
    pc98_118_update_irq(dev);
}

/* F43h: Windows Sound System ID; 04h identifies a CS4232. */
static uint8_t
pc98_118_wss_id_in(UNUSED(uint16_t port), UNUSED(void *priv))
{
    return 0x04u;
}

/* F48h/F49h: the WSS FIFO window, unused by the 118. */
static uint8_t
pc98_118_fifo_in(UNUSED(uint16_t port), UNUSED(void *priv))
{
    return 0xffu;
}

static void
pc98_118_fifo_out(UNUSED(uint16_t port), UNUSED(uint8_t val), UNUSED(void *priv))
{
}

/* F4Ah index / F4Bh data: the CanBe volume mixer. */
static uint8_t
pc98_118_mix_in(uint16_t port, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if ((port & 1u) == 0u)
        return dev->mix_index;
    switch (dev->mix_index) {
        case 1:
            return 0;
        case 2: case 3:
        case 0x30: case 0x31: case 0x32: case 0x33:
        case 0x34: case 0x35: case 0x36:
            return dev->mix_data[dev->mix_index];
        default:
            return 0xff;
    }
}

static void
pc98_118_mix_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if ((port & 1u) == 0u)
        dev->mix_index = val;
    else {
        switch (dev->mix_index) {
            case 2: case 3:
            case 0x30: case 0x31: case 0x32: case 0x33:
            case 0x34: case 0x35: case 0x36:
                dev->mix_data[dev->mix_index] = val;
                break;
            default:
                break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* MIDI, 148Ch data / 148Dh status (MPU-401 UART mode)                 */
/* ------------------------------------------------------------------ */

static void
pc98_118_midi_irq_update(void *priv, int level)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    dev->midi_irq_pending = level;
    pc98_118_update_irq(dev);
}

static uint8_t
pc98_118_midi_in(uint16_t port, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (!dev->mpu)
        return ((port & 1u) == 0u) ? 0xffu : 0xbfu;

    return mpu401_read(port & 1u, dev->mpu);
}

static void
pc98_118_midi_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (dev->mpu)
        mpu401_write(port & 1u, val, dev->mpu);
}

/* CS4232 control/RAM window, corresponding to offsets 5/6 in snd_cs423x.c.
 * INIT118 uses AA, address low/high, then reads or writes sequential data;
 * any write to 486h ends access. The 16-bit address space matches that
 * core's RAM shadow; it does not assert 64 KiB of physical on-chip RAM.
 * This interface belongs to the codec, not an optional XG daughterboard. */
static uint8_t
pc98_118_fw_in(uint16_t port, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (port == dev->fw_base && dev->fw_state == 3)
        return dev->fw_ram[dev->fw_address++];
    return 0xffu;
}

static void
pc98_118_fw_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (port == dev->fw_base + 1) {
        dev->fw_state = 0;
        return;
    }
    switch (dev->fw_state) {
        case 0: /* Download RAM command. */
            if (val == 0xaa)
                dev->fw_state = 1;
            break;
        case 1: /* low byte of a write address */
            dev->fw_address_low = val;
            dev->fw_state = 2;
            break;
        case 2: /* high byte of the read/write address */
            dev->fw_address = dev->fw_address_low | ((uint16_t) val << 8);
            dev->fw_state = 3;
            break;
        case 3: {
            dev->fw_ram[dev->fw_address++] = val;
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Board control, 148Eh index / 148Fh data                             */
/* ------------------------------------------------------------------ */

/*
 * The register file is documented in the 1997 notes and matches NP2kai:
 *   00h  board status, bit 3 low means "board present"
 *   05h  window change handshake (04h/0Ch start, 00h end)
 *   20h  MIDI interrupt setting change latch (write 04h to permit
 *        writes to 21h, 00h to prohibit them)
 *   21h  MIDI interrupt level
 *   FFh  capability bits
 * Only OUT accesses to 148Eh are specified to select an index. For
 * compatibility, reading 148Eh returns the latched index and reads of
 * the data port use the table below; actual hardware readback of 148Eh
 * is not documented.
 * Index 04h is undocumented: its write is ignored and reads return 00h
 * as in NP2/NP21W. Reads of 20h and other unlisted indices return FFh;
 * these undocumented replies are compatibility choices, not measurements.
 * FFh bits 2..0 encode board capability (group 1: 02h, group 3: 04h,
 * other groups: 08h) plus bit 0 when MIDI IRQs are enabled (SW10). The
 * b2..b0 assignment is a PnP/DIP mapping convention, not a hardware
 * measurement; the documented bits are only bit 0 and that b2..b0 are
 * nonzero when a MIDI interrupt can be configured.
 * The control handshake is latched, as in the generic CS423x frontend.
 */
static uint8_t
pc98_118_cfg_in(uint16_t port, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (port == dev->cfg_base)
        return dev->cfg_index;

    switch (dev->cfg_index) {
        case 0x00u:
            /* INIT118 checks bit 3; Windows 98 VOPL118.VXD also requires
             * bit 1 clear, otherwise it returns CR_DEVICE_NOT_THERE. */
            return 0xf1u;
        case 0x04u:
            /* Undocumented: follow NP2/NP21W. */
            return 0x00u;
        case 0x05u:
            if ((dev->control == 0x04u) || (dev->control == 0x0cu))
                return 0x04u;
            return dev->control == 0x00u ? 0x00u : 0xffu;
        case 0x21u:
            return (uint8_t) dev->midi_irq_sel;
        case 0xffu:
            /* Legacy group capabilities: emulator convention, not measured. */
            return (dev->group == 1 ? 2u : dev->group == 3 ? 4u : 8u) |
                   (dev->midi_irq_enabled ? 1u : 0u);
        default:
            return 0xffu;
    }
}

static void
pc98_118_cfg_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (port == dev->cfg_base) {
        dev->cfg_index = val;
        return;
    }

    dev->cfg_data = val;

    switch (dev->cfg_index) {
        case 0x05u:
            dev->control = val;
            pc98_log("[PC98] 118: control window change %02Xh\n", val);
            break;
        case 0x20u:
            /* This latch only controls whether 21h may be changed; it is
             * not an IRQ output enable. VOPL118.VXD and VMIDI118.VXD
             * both write 20h=00 after selecting the MIDI IRQ. That routine
             * completion does not disable the interrupt: SW10, the routed
             * IRQ and pending MPU data control the output line. */
            dev->midi_change_allowed = (val & 0x04u) != 0;
            break;
        case 0x21u:
            if (!dev->midi_change_allowed)
                break;
            dev->midi_irq_sel = val & 3u;
            dev->midi_irq     = pc98_118_midi_irq[dev->midi_irq_sel];
            pc98_118_update_irq(dev);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Sound stream                                                        */
/* ------------------------------------------------------------------ */

static void
pc98_118_pcm_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    ad1848_update(&dev->ad1848);
    uint16_t n = (len > SOUNDBUFLEN) ? SOUNDBUFLEN : len;
    for (uint16_t c = 0; c < (n * 2); c++)
        buffer[c] += (int32_t) dev->ad1848.buffer[c];
    dev->ad1848.pos = 0;
}

/* CanBe extended mixer controls 30h/31h FM, 32h/33h CD and
 * 34h/35h TV/Line In. Use NP21/W's 31-step transfer for this board-level
 * attenuator; the codec retains its own independent gain controls. */
static double
pc98_118_mix_gain(pc98_118_t *dev, unsigned reg)
{
    uint8_t value = dev->mix_data[reg];
    return (value & 0x80) ? 0.0 : (31.0 - (value & 31)) / 31.0;
}

static void
pc98_118_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_118_t *dev = priv;
    int32_t fm[SOUNDBUFLEN * 2] = { 0 };
    uint16_t n = len > SOUNDBUFLEN ? SOUNDBUFLEN : len;
    pc98_opn_generate(dev->opn, fm, n);
    double l = pc98_118_mix_gain(dev, 0x30) * dev->ad1848.fm_vol_l / 65536.0;
    double r = pc98_118_mix_gain(dev, 0x31) * dev->ad1848.fm_vol_r / 65536.0;
    for (unsigned i = 0; i < n; i++) {
        buffer[2*i] += (int32_t) (fm[2*i] * l);
        buffer[2*i+1] += (int32_t) (fm[2*i+1] * r);
    }
}

static void
pc98_118_cd_filter(int channel, double *sample, void *priv)
{
    pc98_118_t *dev = priv;
    ad1848_filter_cd_audio(channel, sample, &dev->ad1848);
    *sample *= pc98_118_mix_gain(dev, 0x32 + channel);
}

static void
pc98_118_line_gain(void *priv, double *l, double *r)
{
    pc98_118_t *dev = priv;
    ad1848_line_gain(&dev->ad1848, l, r);
    *l *= pc98_118_mix_gain(dev, 0x34);
    *r *= pc98_118_mix_gain(dev, 0x35);
}

static void
pc98_118_put_buffer(int16_t *host, int16_t *line, int frames, void *priv)
{
    pc98_118_t *dev = priv;
    if (!dev->active || dev->group != 5)
        return;
    int rate = sound_backend_input_get_rate();
    ad1848_capture_split(&dev->ad1848, host, line, frames, rate > 0 ? rate : SOUND_FREQ);
}

/* ad1848_init allocates a FIFO and registers timers. Retire these before
 * resetting the codec or freeing the parent board. */
static void
pc98_118_codec_stop(pc98_118_t *dev)
{
    timer_disable(&dev->ad1848.timer_count);
    timer_disable(&dev->ad1848.rec_timer_count);
    timer_disable(&dev->ad1848.cs4231a_irq_timer);
    timer_disable(&dev->ad1848.fifo_play_timer);
    dev->pcm_irq_level = 0;
    pc98_118_update_irq(dev);
    fifo_close(dev->ad1848.play_fifo);
    dev->ad1848.play_fifo = NULL;
}

static void
pc98_118_speed_changed(void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    ad1848_speed_changed(&dev->ad1848);
}

/* C-Bus non-PnP codec window programming, also exposed in the PnP
 * resource list. These are the same indexed slots as the built-in WSS. */
static uint8_t
pc98_118_legacy_in(uint16_t port, void *priv)
{
    pc98_118_t *dev = priv;
    if (port == dev->resource[4])
        return dev->legacy_ctrl | 0x1c;
    uint16_t base = dev->legacy_slot[dev->legacy_ctrl & 15];
    return port == dev->resource[5] ? (uint8_t) base : (uint8_t) (base >> 8);
}

static void
pc98_118_legacy_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_118_t *dev = priv;
    if (port == dev->resource[4]) {
        dev->legacy_ctrl = val;
        pc98_118_map(dev, dev->active);
        return;
    }
    if ((dev->legacy_ctrl & 0xc0) != 0xc0)
        return;
    unsigned slot = dev->legacy_ctrl & 15;
    if (port == dev->resource[5])
        dev->legacy_slot[slot] = (dev->legacy_slot[slot] & 0xff00) | val;
    else
        dev->legacy_slot[slot] = (dev->legacy_slot[slot] & 0x00ff) | ((uint16_t) val << 8);
    pc98_118_legacy_apply(dev);
}

/* Every handler installed here has a matching removal. Keeping the old
 * assigned ranges separately is essential when CONFIGMG relocates them. */
static void
pc98_118_bind(pc98_118_t *dev, unsigned slot, uint16_t addr, int add)
{
    static const unsigned length[8] = { 8, 16, 8, 1, 1, 1, 1, 16 };
    if (!addr || (unsigned) addr + length[slot] > 0x10000u)
        return;
#define BIND(base, count, rb, wb, priv) do { \
    if ((base) && (unsigned) (base) + (count) <= 0x10000u) { \
        if (add) io_sethandler(base, count, rb, NULL, NULL, wb, NULL, NULL, priv); \
        else io_removehandler(base, count, rb, NULL, NULL, wb, NULL, NULL, priv); \
    } \
} while (0)
    switch (slot) {
        case 0:
            BIND(addr + 5, 2, pc98_118_fw_in, pc98_118_fw_out, dev);
            break;
        case 1:
            BIND(addr + 8, 4, pc98_118_opl_in, pc98_118_opl_out, dev);
            BIND(addr + 12, 2, pc98_118_midi_in, pc98_118_midi_out, dev);
            BIND(addr + 14, 2, pc98_118_cfg_in, pc98_118_cfg_out, dev);
            break;
        case 2:
            BIND(addr, 8, pc98_118_opn_in, pc98_118_opn_out, dev);
            break;
        case 3:
            BIND(addr, 1, pc98_118_id_in, pc98_118_id_out, dev);
            break;
        case 4: case 5: case 6:
            BIND(addr, 1, pc98_118_legacy_in, pc98_118_legacy_out, dev);
            break;
        case 7:
            BIND(addr, 1, pc98_118_adrs_in, pc98_118_adrs_out, dev);
            BIND(addr + 3, 1, pc98_118_wss_id_in, NULL, dev);
            BIND(addr + 4, 4, ad1848_read, ad1848_write, &dev->ad1848);
            BIND(dev->mapped_fifo, 2, pc98_118_fifo_in, pc98_118_fifo_out, dev);
            BIND(dev->mapped_mix, 2, pc98_118_mix_in, pc98_118_mix_out, dev);
            break;
    }
#undef BIND
}

static void
pc98_118_map(pc98_118_t *dev, int enable)
{
    if (dev->gameport)
        gameport_remap(dev->gameport, 0);
    if (dev->id_observer) {
        io_removehandler(dev->id_observer, 1, NULL, NULL, NULL, pc98_118_id_out, NULL, NULL, dev);
        dev->id_observer = 0;
    }
    for (unsigned slot = 0; slot < 8; slot++) {
        pc98_118_bind(dev, slot, dev->resource_mapped[slot], 0);
        dev->resource_mapped[slot] = 0;
    }
    dev->active = enable;
    pc98_118_update_irq(dev);
    if (!enable)
        return;
    dev->fw_base = dev->resource[0] ? dev->resource[0] + 5 : 0;
    dev->opl_base = dev->resource[1] ? dev->resource[1] + 8 : 0;
    dev->midi_base = dev->resource[1] ? dev->resource[1] + 12 : 0;
    dev->cfg_base = dev->resource[1] ? dev->resource[1] + 14 : 0;
    dev->opn_base = dev->resource[2];
    dev->id_port = dev->resource[3];
    dev->wss_base = dev->resource[7];
    dev->mix_base = dev->legacy_slot[5];
    dev->mapped_fifo = dev->legacy_slot[2];
    dev->mapped_mix = dev->mix_base;
    for (unsigned slot = 0; slot < 8; slot++) {
        if (dev->pnp && slot >= 4 && slot <= 6)
            continue;
        if (!dev->pnp && ((dev->group == 1 && slot >= 2) || (dev->group == 3 && slot >= 3)))
            continue;
        if (slot == 7 && !(dev->legacy_ctrl & 1))
            continue;
        dev->resource_mapped[slot] = dev->resource[slot];
        pc98_118_bind(dev, slot, dev->resource_mapped[slot], 1);
    }
    if (dev->gameport && dev->resource[1])
        gameport_remap(dev->gameport, dev->resource[1]);
    if (!dev->pnp && dev->group == 3) {
        dev->id_observer = PC98_118_ID_BASE;
        io_sethandler(dev->id_observer, 1, NULL, NULL, NULL, pc98_118_id_out, NULL, NULL, dev);
    }
}

static void
pc98_118_legacy_apply(pc98_118_t *dev)
{
    int active = dev->active;
    pc98_118_map(dev, 0);
    dev->resource[7] = dev->legacy_slot[0];
    dev->resource[3] = dev->legacy_slot[1];
    dev->resource[2] = dev->legacy_slot[4];
    pc98_118_map(dev, active);
}

static void
pc98_118_pnp_config(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    pc98_118_t *dev = priv;
    if (ld)
        return;
    int was_active = dev->active;
    pc98_118_map(dev, 0);
    for (unsigned slot = 0; slot < 8; slot++)
        dev->resource[slot] = config->io[slot].base;
    /* PNP118 on a real board: IRQ0 belongs to MIDI on ID68. IRQ1 changes
     * the CS4232 PnP interrupt, while YMF297 keeps its FM jumper and reports
     * it in OPN register 0Eh. Keep dev->irq (FM) independent of config. */
    dev->midi_irq = config->irq[0].irq;
    for (unsigned sel = 0; sel < 4; sel++)
        if (pc98_118_midi_irq[sel] == dev->midi_irq)
            dev->midi_irq_sel = sel;
    ad1848_setirq(&dev->ad1848, config->irq[1].irq);
    ad1848_setdma(&dev->ad1848, config->dma[0].dma);
    /* The modeled ID (8168h) has one PnP DMA; do not promise a recording
     * channel through ID 8165/8166 until its descriptor has evidence. */
    ad1848_setdma2(&dev->ad1848, config->dma[0].dma);
    dev->adrs = pc98_118_adrs_value(config->irq[1].irq, config->dma[0].dma);
    dev->legacy_slot[0] = dev->resource[7];
    dev->legacy_slot[1] = dev->resource[3];
    dev->legacy_slot[2] = dev->resource[7] ? dev->resource[7] + 8 : 0;
    dev->legacy_slot[4] = dev->resource[2];
    dev->legacy_slot[5] = dev->resource[7] ? dev->resource[7] + 10 : 0;
    pc98_118_map(dev, config->activate);
    if (!dev->active) {
        /* An inactive logical device must not keep issuing DMA requests.
         * Keep the interface register so activation can resume the codec. */
        timer_disable(&dev->ad1848.timer_count);
        timer_disable(&dev->ad1848.rec_timer_count);
        timer_disable(&dev->ad1848.fifo_play_timer);
        dev->ad1848.enable = dev->ad1848.rec_enable = dev->ad1848.fifo_enable = 0;
        dev->ad1848.out_l = dev->ad1848.out_r = 0;
    } else if (!was_active) {
        uint8_t index = dev->ad1848.index;
        dev->ad1848.index = 9;
        ad1848_write(1, dev->ad1848.regs[9], &dev->ad1848);
        dev->ad1848.index = index;
    }
}

/* A synthesized ISA PnP resource record, not the contents of a hardware
 * ROM. PNP118 identifies the full-function card as ...8168h and uses one
 * logical device. The I/O tags below encode the resources it programs;
 * their limits are a compatibility envelope, not a byte-for-byte dump.
 * Slots 5 and 6 are undocumented, so they are zero-length placeholders
 * which keep the numbering of slot 7 without inventing port addresses. */
static const uint8_t pc98_118_pnp_resource[] = {
    0xb8, 0xa3, 0x81, 0x68, 0x00, 0x01, 0x02, 0x03, 0x00, /* ID, serial, checksum */
    0x0a, 0x10, 0x00,             /* PnP 1.0 */
    0x15, 0xb8, 0xa3, 0x81, 0x68, 0x01, /* one logical device, ID 8168 */
    0x23, 0x00, 0x04, 0x01,       /* IRQ0: MIDI IRQ10 only */
    0x23, 0x08, 0x14, 0x01,       /* IRQ1: PCM IRQ3, IRQ10, IRQ12 */
    0x2a, 0x0b, 0x0c,             /* DMA: channels 0, 1 and 3 */
    0x47, 0x01, 0x80, 0x04, 0x80, 0x05, 0x10, 0x08, /* 0480/0580, 8 ports */
    0x47, 0x01, 0x80, 0x14, 0x80, 0x15, 0x10, 0x10, /* 1480/1580, 16 ports */
    0x47, 0x01, 0x88, 0x01, 0x88, 0x09, 0x10, 0x08, /* 0188..0988, 8 ports */
    0x47, 0x01, 0x84, 0x01, 0x84, 0x01, 0x01, 0x01, /* Sound ID 0184 */
    0x47, 0x01, 0x86, 0x01, 0x86, 0x01, 0x01, 0x01, /* 0186 checker */
    0x47, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* slot 5: undocumented */
    0x47, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* slot 6: undocumented */
    0x47, 0x01, 0x40, 0x0f, 0x50, 0x0f, 0x10, 0x10, /* 0F40/0F50, 16 ports */
    0x79, 0x00                    /* END; isapnp fills the checksum */
};

static int
pc98_118_pnp_init(pc98_118_t *dev)
{
    /* Keep the record alive with the card; isapnp fills its checksums in
     * place and later serves it from this buffer. */
    _Static_assert(sizeof(pc98_118_pnp_resource) <= sizeof(dev->pnp_rom), "PnP record buffer too small");
    memcpy(dev->pnp_rom, pc98_118_pnp_resource, sizeof(pc98_118_pnp_resource));
    dev->pnp_card = isapnp_add_card(dev->pnp_rom, sizeof(pc98_118_pnp_resource), pc98_118_pnp_config, NULL, NULL, NULL, dev);
    return dev->pnp_card != NULL;
}

/* ------------------------------------------------------------------ */
/* Device plumbing                                                     */
/* ------------------------------------------------------------------ */

static void *
pc98_118_init(UNUSED(const device_t *info))
{
    pc98_118_t *dev = (pc98_118_t *) calloc(1, sizeof(pc98_118_t));


    if (!dev)
        return NULL;

    dev->group = device_get_config_int("host_group");
    if (dev->group != 1 && dev->group != 3)
        dev->group = 5;
    dev->pnp = device_get_config_int("pnp");
    dev->dma_channels = dev->group == 5 ? device_get_config_int("dma_channels") : 2;
    dev->irq     = pc98_118_fm_irq_table[device_get_config_int("fm_irq") & 3];
    dev->initial_irq = dev->irq;
    dev->pcm_irq = pc98_118_pcm_irq[device_get_config_int("pcm_irq") & 3];
    dev->dma     = 0; /* Reconfigured by the guest through F40h. */

    dev->midi_irq_sel  = 0; /* Reconfigured through 148Eh index 21h. */
    dev->midi_irq      = pc98_118_midi_irq[dev->midi_irq_sel];
    /* Undocumented power-up state. Start with 21h writable so drivers that
     * select an IRQ before writing 20h=00 (INIT118/Linux), or unlock with
     * 20h=04 first (VOPL118/VMIDI118), both work. Compatibility choice. */
    dev->midi_change_allowed = 1;
    dev->receive_input = device_get_config_int("receive_input");
    dev->midi_irq_enabled = device_get_config_int("midi_irq_enable");
    dev->id_port       = device_get_config_int("shared86") ? PC98_118_ID86_BASE : PC98_118_ID_BASE;
    dev->opn_base      = device_get_config_int("shared86") ? 0x0288u : 0x0188u;

    const uint16_t resources[8] = { 0x480, 0x1480, dev->opn_base,
                                  dev->id_port, 0xc24, 0xc2b, 0xc2d, 0xf40 };
    memcpy(dev->resource, resources, sizeof(resources));
    memcpy(dev->initial_resource, resources, sizeof(resources));
    dev->opl_base = 0x1488;
    dev->cfg_base = 0x148e;
    dev->midi_base = 0x148c;
    dev->fw_base = 0x485;
    dev->wss_base = 0xf40;
    dev->mix_base = 0xf4a;
    dev->id_mask = (dev->pnp || dev->group == 5) ? 0 : 3;
    dev->legacy_ctrl = 0xc1;
    dev->legacy_slot[0] = 0xf40;
    dev->legacy_slot[1] = dev->id_port;
    dev->legacy_slot[2] = 0xf48;
    dev->legacy_slot[4] = dev->opn_base;
    dev->legacy_slot[5] = 0xf4a;

    dev->opn = pc98_opn_create(PC98_OPN_YMF297, PC98_118_CLOCK, pc98_118_fm_irq, dev);
    if (!dev->opn) {
        free(dev);
        return NULL;
    }
    pc98_opn_set_board_irq(dev->opn, dev->irq);

    static const char *const rhythm_paths[] = {
        "roms/sound/yamaha/ym2608_adpcm_rom.bin", NULL
    };
    char rhythm_path[PC98_ROM_PATH_MAX];
    if (pc98_rom_find_quiet(rhythm_paths, rhythm_path, sizeof(rhythm_path))) {
        dev->rhythm_rom = malloc(0x2000);
        if (dev->rhythm_rom && rom_load_linear(rhythm_path, 0, 0x2000, 0, dev->rhythm_rom))
            pc98_opn_set_adpcm_rom(dev->opn, dev->rhythm_rom, 0x2000);
        else {
            free(dev->rhythm_rom);
            dev->rhythm_rom = NULL;
        }
    }
    if (!dev->pnp && device_get_config_int("rom")) {
        char bios_path[PC98_ROM_PATH_MAX];

        if (pc98_rom_find_quiet(pc98_118_rom_sound_bios, bios_path,
                                sizeof(bios_path))) {
            dev->bios = (rom_t *) calloc(1, sizeof(rom_t));
            if (dev->bios)
                dev->has_rom = !rom_init(dev->bios, bios_path, PC98_118_ROM_ADDR,
                                         PC98_118_ROM_SIZE, PC98_118_ROM_SIZE - 1,
                                         0, MEM_MAPPING_EXTERNAL);
            if (!dev->has_rom) {
                free(dev->bios);
                dev->bios = NULL;
            }
            if (dev->has_rom)
                pc98_log("[PC98] 118: %s mapped at CC000h\n", bios_path);
        }
        if (!dev->has_rom)
            pclog("[PC98] 118: no sound BIOS ROM found; the FM and OPL3 "
                  "sections still work, the CC000h BIOS entry points do not\n");
    }

    dev->ad1848.irq_update = pc98_118_pcm_irq_update;
    dev->ad1848.irq_priv = dev;
    ad1848_init(&dev->ad1848, AD1848_TYPE_CS4232);
    ad1848_setirq(&dev->ad1848, dev->pcm_irq);
    ad1848_setdma(&dev->ad1848, dev->dma);
    ad1848_setdma2(&dev->ad1848, dev->dma);
    dev->adrs = pc98_118_adrs_value(dev->pcm_irq, dev->dma);

    dev->mpu = (mpu_t *) calloc(1, sizeof(mpu_t));
    if (dev->mpu) {
        /* Board control gates/reroutes the IRQ; the core must not drive a
         * second PIC line directly. */
        mpu401_init(dev->mpu, 0x0000, 0, M_UART | M_PC98, dev->receive_input);
        mpu401_irq_attach(dev->mpu, pc98_118_midi_irq_update, NULL, dev);
    }

    if (device_get_config_int("gameport")) {
        dev->gameport = gameport_add(&gameport_200_device);
        if (dev->gameport)
            gameport_remap(dev->gameport, 0);
    }

    dev->src_pcm = sound_source_add_stream(I_NORMAL, pc98_118_pcm_get_buffer, dev);
    sound_source_set_label(dev->src_pcm, "PCM");
    dev->ad1848.clock = sound_source_get_pos_ptr(dev->src_pcm);
    ad1848_set_source(&dev->ad1848, dev->src_pcm);

    dev->src_fm = sound_source_add_stream(I_NORMAL, pc98_118_get_buffer, dev);
    sound_source_set_label(dev->src_fm, "FM");
    pc98_opn_set_clock(dev->opn, sound_source_get_pos_ptr(dev->src_fm));

    if (dev->pnp && !pc98_118_pnp_init(dev)) {
        pclog("[PC98] 118: unable to register the Plug and Play card\n");
        sound_source_remove(dev->src_pcm);
        sound_source_remove(dev->src_fm);
        pc98_118_codec_stop(dev);
        if (dev->mpu && dev->receive_input)
            midi_in_handler(0, MPU401_InputMsg, MPU401_InputSysex, MPU401_InputQueueRemain, dev->mpu);
        if (dev->mpu) {
            midi_tx_reset(&dev->mpu->tx);
            timer_disable(&dev->mpu->mpu401_event_callback);
            timer_disable(&dev->mpu->mpu401_eoi_callback);
            free(dev->mpu);
        }
        pc98_opn_destroy(dev->opn);
        free(dev->rhythm_rom);
        free(dev);
        return NULL;
    }
    ad1848_set_cd_audio_channel(&dev->ad1848, AD1848_AUX2);
    dev->ad1848.line_reg = AD1848_LINE_IN;
    sound_set_cd_audio_filter(pc98_118_cd_filter, dev);
    sound_in_add_split_handler(pc98_118_put_buffer, dev);
    sound_in_start_input();
    dev->line_monitor = sound_line_monitor_add(pc98_118_line_gain, dev);
    pc98_118_map(dev, !dev->pnp);

    memset(dev->fw_ram, 0xff, sizeof(dev->fw_ram));
    dev->cfg_index = 0x00u;
    dev->cfg_data  = 0x05u;
    pc98_opn_reset(dev->opn);

    pc98_log("[PC98] 118: YMF297 at %03Xh/1488h, FM IRQ %d, PCM IRQ %d, "
             "DMA %d%s\n", dev->opn_base, dev->irq, dev->pcm_irq, dev->dma,
             dev->has_rom ? ", sound BIOS at CC000h" : "");
    return dev;
}

static void
pc98_118_close(void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (!dev)
        return;

    sound_in_remove_split_handler(pc98_118_put_buffer, dev);
    sound_line_monitor_remove(dev->line_monitor);
    pc98_118_map(dev, 0);
    if (dev->pnp_card)
        isapnp_enable_card(dev->pnp_card, ISAPNP_CARD_DISABLE);

    if (dev->gameport) {
        gameport_remap(dev->gameport, 0x0000);
        dev->gameport = NULL;
    }

    pc98_118_codec_stop(dev);
    sound_set_cd_audio_filter(NULL, NULL);
    dev->fm_irq_level = 0;
    pc98_118_update_irq(dev);
    if (dev->mpu) {
        if (dev->receive_input)
            midi_in_handler(0, MPU401_InputMsg, MPU401_InputSysex, MPU401_InputQueueRemain, dev->mpu);
        midi_tx_reset(&dev->mpu->tx);
        timer_disable(&dev->mpu->mpu401_event_callback);
        timer_disable(&dev->mpu->mpu401_eoi_callback);
        dev->midi_irq_pending = 0;
        pc98_118_update_irq(dev);
        free(dev->mpu);
        dev->mpu = NULL;
    }

    sound_source_remove(dev->src_pcm);
    sound_source_remove(dev->src_fm);
    pc98_opn_destroy(dev->opn);
    free(dev->rhythm_rom);
    if (dev->has_rom) {
        /* Mapping nodes stay in the memory subsystem until its next reset;
         * keep the node and drop the backing storage. */
        mem_mapping_disable(&dev->bios->mapping);
        mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
        mem_mapping_set_exec(&dev->bios->mapping, NULL);
        mem_mapping_set_p(&dev->bios->mapping, NULL);
        free(dev->bios->rom);
        dev->bios->rom = NULL;
    }
    free(dev);
}

static void
pc98_118_reset(void *priv)
{
    pc98_118_t *dev = (pc98_118_t *) priv;

    if (!dev || !dev->opn)
        return;

    pc98_118_map(dev, 0);
    memcpy(dev->resource, dev->initial_resource, sizeof(dev->resource));
    dev->legacy_ctrl = 0xc1;
    memset(dev->legacy_slot, 0, sizeof(dev->legacy_slot));
    dev->legacy_slot[0] = dev->resource[7];
    dev->legacy_slot[1] = dev->resource[3];
    dev->legacy_slot[2] = dev->resource[7] + 8;
    dev->legacy_slot[4] = dev->resource[2];
    dev->legacy_slot[5] = dev->resource[7] + 10;
    dev->irq = dev->initial_irq;

    dev->id_mask      = (dev->pnp || dev->group == 5) ? 0 : 3;
    dev->cfg_index    = 0x00u;
    dev->cfg_data     = 0x05u;
    dev->control      = 0;
    dev->adrs         = pc98_118_adrs_value(dev->pcm_irq, dev->dma);
    dev->mix_index    = 0x00u;
    memset(dev->mix_data, 0x00, sizeof(dev->mix_data));

    pc98_118_codec_stop(dev);
    const int *clock = dev->ad1848.clock;
    memset(&dev->ad1848, 0, sizeof(dev->ad1848));
    dev->ad1848.irq_update = pc98_118_pcm_irq_update;
    dev->ad1848.irq_priv = dev;
    ad1848_init(&dev->ad1848, AD1848_TYPE_CS4232);
    ad1848_setirq(&dev->ad1848, dev->pcm_irq);
    ad1848_setdma(&dev->ad1848, dev->dma);
    ad1848_setdma2(&dev->ad1848, dev->dma);
    dev->ad1848.clock = clock;
    ad1848_set_source(&dev->ad1848, dev->src_pcm);
    /* Compatibility reset value; see the init note on the undocumented
     * power-up state of the 21h change lock. */
    dev->midi_change_allowed = 1;
    dev->midi_irq_pending = 0;
    pc98_118_update_irq(dev);
    dev->midi_irq_sel = 0;
    dev->midi_irq = pc98_118_midi_irq[0];
    dev->fw_state = 0;
    dev->fw_address = 0;
    memset(dev->fw_ram, 0xff, sizeof(dev->fw_ram));
    if (dev->mpu)
        mpu401_reset(dev->mpu);
    dev->fm_irq_level = 0;
    pc98_118_update_irq(dev);
    pc98_opn_set_board_irq(dev->opn, dev->irq);
    pc98_opn_reset(dev->opn);
    ad1848_set_cd_audio_channel(&dev->ad1848, AD1848_AUX2);
    dev->ad1848.line_reg = AD1848_LINE_IN;
    sound_set_cd_audio_filter(pc98_118_cd_filter, dev);
    if (dev->pnp_card)
        isapnp_power_up_card(dev->pnp_card);
    else
        pc98_118_map(dev, 1);
}

static int
pc98_118_available(void)
{
    return 1;
}

static const device_config_t pc98_118_config[] = {
    // clang-format off
    {
        .name = "pnp", .description = "Plug and Play (SW1)",
        .type = CONFIG_BINARY, .default_int = 0
    },
    {
        .name = "host_group", .description = "Host machine group (SW2/SW3/SW11)",
        .type = CONFIG_SELECTION, .default_int = 5,
        .selection = {
            { .description = "Group 1 (built-in FM and WSS)", .value = 1 },
            { .description = "Group 3 (built-in WSS)", .value = 3 },
            { .description = "Groups 2/4/5 (use all board functions)", .value = 5 },
            { .description = "" }
        }
    },
    {
        .name = "dma_channels", .description = "PnP DMA channels (SW7)",
        .type = CONFIG_SELECTION, .default_int = 1,
        .selection = {
            { .description = "One channel", .value = 1 },
            { .description = "Two channels", .value = 2 },
            { .description = "" }
        }
    },
    {
        .name           = "fm_irq",
        .description    = "FM interrupt (SW5/SW6)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "INT0 (IRQ 3)",   .value = 3 },
            { .description = "INT41 (IRQ 10)", .value = 2 },
            { .description = "INT5 (IRQ 12)",  .value = 0 },
            { .description = "INT6 (IRQ 13)",  .value = 1 },
            { .description = ""                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "pcm_irq",
        .description    = "PCM interrupt (SW8/SW9)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "INT0 (IRQ 3)",   .value = 3 },
            { .description = "INT1 (IRQ 5)",   .value = 1 },
            { .description = "INT41 (IRQ 10)", .value = 2 },
            { .description = "INT5 (IRQ 12)",  .value = 0 },
            { .description = ""                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "midi_irq_enable",
        .description    = "Enable MIDI interrupt (SW10 off)",
        .type           = CONFIG_BINARY,
        .default_int    = 1
    },
    {
        .name           = "receive_input",
        .description    = "Receive MIDI input",
        .type           = CONFIG_BINARY,
        .default_int    = 0
    },
    {
        .name           = "gameport",
        .description    = "Joystick port at 1480h",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "shared86",
        .description    = "Coexist with a PC-9801-86 (Sound ID B460h, OPN 288h)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "rom",
        .description    = "Sound BIOS at CC000H (SW4 off)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pc98_118_device = {
    .name          = "NEC PC-9801-118",
    .internal_name = "pc9801_118",
    .flags         = DEVICE_CBUS | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = pc98_118_init,
    .close         = pc98_118_close,
    .reset         = pc98_118_reset,
    .available     = pc98_118_available,
    .speed_changed = pc98_118_speed_changed,
    .force_redraw  = NULL,
    .config        = pc98_118_config
};
