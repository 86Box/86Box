/* SPDX-License-Identifier: GPL-2.0-or-later
 * Creative DSP firmware backend. Compatible cards retain snd_sb_dsp_hle.c.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/snd_sb.h>
#include <86box/snd_mpu401.h>
#include "ct1741.h"
#include "ct1351.h"

extern uint8_t sb_read_hle(uint16_t addr, void *priv);
extern void    sb_write_hle(uint16_t addr, uint8_t val, void *priv);
extern void    sb_doreset_hle(sb_dsp_t *dsp);
extern void    sb_dsp_speed_changed_hle(sb_dsp_t *dsp);
extern void    sb_dsp_close_hle(sb_dsp_t *dsp);
extern void    sb_dsp_input_msg_hle(void *priv, uint8_t *msg, uint32_t len);
extern int     sb_dsp_input_sysex_hle(void *priv, uint8_t *buffer, uint32_t len, int abort);
extern int     sb_dsp_input_remain_hle(void *priv);

typedef struct sb_dsp_lle_t {
    ct1741_t  *chip;
    ct1351_t  *classic;
    sb_dsp_t  *dsp;
    pc_timer_t timer;
    uint128_t  last_time;
    int64_t    credit;
    uint64_t   fraction;
    int        syncing;
    uint8_t    drq_channels;
    uint64_t   input_cycle, input_fraction;
} sb_dsp_lle_t;

static void lle_drq(void *priv, int drq8, int drq16);

static const char *
firmware_path(int type)
{
    switch (type) {
        case SB_DSP_202:
            return "roms/sound/creative/dsp/sbv202.bin";
        case SBPRO_DSP_302:
            return "roms/sound/creative/dsp/v302_4k_4701c5fc.bin";
        case SB16_DSP_404:
            return "roms/sound/creative/dsp/v404-8k_49fc3869.bin";
        case SB16_DSP_405:
            return "roms/sound/creative/dsp/v405-8k_e51aff23.bin";
        case SB16_DSP_411:
            return "roms/sound/creative/dsp/v411-8k_4d75e821.bin";
        case SBAWE32_DSP_412:
            return "roms/sound/creative/dsp/v412-8k_e5d3a248.bin";
        case SBAWE32_DSP_413:
            return "roms/sound/creative/dsp/v413-8k_e22e9001.bin";
        case SBAWE64_DSP_416:
            return "roms/sound/creative/dsp/v416-8k_b15514ef.bin";
        default:
            return NULL;
    }
}

static void
lle_sync(sb_dsp_lle_t *l)
{
    const uint128_t now = timer_get_now_u64();
    if (l->syncing || now < l->last_time)
        return;
    const uint128_t elapsed = now - l->last_time + l->fraction;
    const uint64_t  cycle   = TIMER_USEC / (l->classic ? 1 : 2);
    l->last_time            = now;
    l->credit += elapsed / cycle;
    l->fraction   = elapsed % cycle;
    l->syncing    = 1;
    const int drq = l->classic ? ct1351_drq_state(l->classic) : ct1741_drq_state(l->chip);
    lle_drq(l->dsp, drq & 1, (drq >> 1) & 1);
    while (l->credit > 0) {
        const int budget = l->credit > 32 ? 32 : (int) l->credit;
        l->credit -= l->classic ? ct1351_run(l->classic, budget) : ct1741_run(l->chip, budget);
    }
    l->syncing = 0;
}

static void
lle_timer(void *priv)
{
    sb_dsp_lle_t *l = priv;
    timer_advance_u64(&l->timer, TIMER_USEC * 16);
    lle_sync(l);
}

void
sb_dsp_lle_irq_refresh(sb_dsp_t *dsp)
{
    dsp->irq_update(dsp->irq_priv, (dsp->sb_irq8 && !dsp->sb_irqm8) || (dsp->sb_irq16 && !dsp->sb_irqm16) || (dsp->sb_irq401 && !dsp->sb_irqm401));
}

static void
lle_irq(void *priv, int irq8, int irq16)
{
    sb_dsp_t *dsp = priv;
    dsp->sb_irq8  = irq8;
    dsp->sb_irq16 = irq16;
    sb_dsp_lle_irq_refresh(dsp);
}

static int
lle_dma16_channel(const sb_dsp_t *dsp)
{
    if (!dsp->sb_16_dma_enabled)
        return dsp->sb_8_dmanum;
    if (dsp->sb_16_dma_supported && !dsp->sb_16_dma_translate)
        return (dsp->sb_16_dmanum == 4) ? dsp->sb_8_dmanum : dsp->sb_16_dmanum;
    return dsp->sb_16_8_dmanum;
}

static void
lle_drq(void *priv, int drq8, int drq16)
{
    sb_dsp_t *dsp = priv;
    if (!dsp->lle)
        return;
    const int hi       = lle_dma16_channel(dsp);
    uint8_t   channels = 0;
    if (drq8 && dsp->sb_8_dmanum >= 0 && dsp->sb_8_dmanum < 8)
        channels |= 1 << dsp->sb_8_dmanum;
    if (drq16 && hi >= 0 && hi < 8)
        channels |= 1 << hi;
    const uint8_t changed = channels ^ dsp->lle->drq_channels;
    for (int i = 0; i < 8; i++) {
        if (changed & (1 << i))
            dma_set_drq(i, !!(channels & (1 << i)));
    }
    dsp->lle->drq_channels = channels;
}

static int
lle_dma_read(void *priv, int word)
{
    sb_dsp_t *dsp = priv;
    return word ? dsp->dma_readw(dsp->dma_priv) : dsp->dma_readb(dsp->dma_priv);
}

static int
lle_dma_write(void *priv, int word, uint16_t data)
{
    sb_dsp_t *dsp    = priv;
    const int result = word ? dsp->dma_writew(dsp->dma_priv, data) : dsp->dma_writeb(dsp->dma_priv, data);
    return result != DMA_NODATA && result != 1;
}

static void
lle_output(void *priv, int16_t left, int16_t right)
{
    sb_dsp_t *dsp = priv;
    sb_dsp_update(dsp);
    if (dsp->lle && dsp->lle->classic && dsp->stereo) {
        if (dsp->sbleftright)
            dsp->sbdatr = left;
        else
            dsp->sbdatl = left;
        dsp->sbleftright ^= 1;
    } else {
        dsp->sbdatl = left;
        dsp->sbdatr = right;
    }
}

static void
lle_input(void *priv, int16_t *left, int16_t *right)
{
    sb_dsp_t *dsp = priv;
    if (dsp->lle && dsp->lle->classic) {
        sb_dsp_lle_t  *l     = dsp->lle;
        const uint64_t now   = ct1351_cycles(l->classic);
        const uint64_t phase = (now - l->input_cycle) * dsp->sb_freq + l->input_fraction;
        dsp->record_pos_read = (dsp->record_pos_read + (phase / 1000000) * 2) & 0xffff;
        l->input_fraction    = phase % 1000000;
        l->input_cycle       = now;
    }
    *left  = dsp->record_buffer[dsp->record_pos_read];
    *right = dsp->record_buffer[(dsp->record_pos_read + 1) & 0xffff];
    if (!dsp->lle || !dsp->lle->classic)
        dsp->record_pos_read = (dsp->record_pos_read + 2) & 0xffff;
}

static void
lle_speaker(void *priv, int enabled)
{
    sb_dsp_t *dsp = priv;
    sb_dsp_update(dsp);
    dsp->sb_speaker = enabled;
    dsp->muted      = !enabled;
}

static void
lle_midi(void *priv, uint8_t data)
{
    (void) priv;
    midi_raw_out_byte(data);
}

static void
lle_rate(void *priv, double hz)
{
    sb_dsp_t *dsp = priv;
    dsp->sb_freq  = (int) (hz + 0.5);
    if (dsp->clock)
        sound_source_set_rate_by_clock(dsp->clock, hz);
}

void
sb_dsp_init_creative(sb_dsp_t *dsp, int type, void *parent)
{
    /* Common mixer, DMA adapters and MPU state, with the original HLE idle. */
    sb_dsp_init(dsp, type, SB_SUBTYPE_DEFAULT, parent);
    if (!device_get_config_int("dsp_lle"))
        return;

    const char *path = firmware_path(type);
    if (!path)
        fatal("Sound Blaster DSP LLE: no original firmware is configured for DSP type %d.\n", type);
    uint8_t      rom[8192];
    const size_t rom_size = (type < SB16_DSP_404) ? 4096 : 8192;
    FILE        *f        = rom_fopen(path, "rb");
    if (!f)
        fatal("Sound Blaster DSP LLE: missing firmware %s\n", path);
    const size_t size  = fread(rom, 1, rom_size, f);
    const int    extra = fgetc(f);
    fclose(f);
    if (size != rom_size || extra != EOF)
        fatal("Sound Blaster DSP LLE: %s must contain exactly %u bytes.\n", path, (unsigned) rom_size);

    sb_dsp_lle_t *l = calloc(1, sizeof(*l));
    if (!l)
        fatal("Sound Blaster DSP LLE: allocation failed.\n");
    l->dsp                      = dsp;
    const sb_dsp_callbacks_t cb = {
        .dma_read = lle_dma_read, .dma_write = lle_dma_write, .irq = lle_irq, .drq = lle_drq, .output = lle_output, .input = lle_input, .speaker = lle_speaker, .rate = lle_rate, .midi = lle_midi, .priv = dsp
    };
    if (type < SB16_DSP_404)
        l->classic = ct1351_create(rom, type >= SBPRO_DSP_300, &cb);
    else
        l->chip = ct1741_create(rom, &cb);
    if (!l->chip && !l->classic)
        fatal("Sound Blaster DSP LLE: could not create MCU.\n");
    dsp->lle     = l;
    l->last_time = timer_get_now_u64();
    timer_add(&l->timer, lle_timer, l, 0);
    timer_set_delay_u64(&l->timer, TIMER_USEC * 16);
    pclog("Sound Blaster DSP: executing original firmware %s on %s\n", path,
          l->classic ? "8051 at 12 MHz" : "8052 at 24 MHz");
}

uint8_t
sb_read(uint16_t addr, void *priv)
{
    sb_dsp_t *dsp = priv;
    if (!dsp->lle)
        return sb_read_hle(addr, priv);
    lle_sync(dsp->lle);
    return dsp->lle->classic ? ct1351_host_read(dsp->lle->classic, addr & 15) : ct1741_host_read(dsp->lle->chip, addr & 15);
}

void
sb_write(uint16_t addr, uint8_t data, void *priv)
{
    sb_dsp_t *dsp = priv;
    if (!dsp->lle) {
        sb_write_hle(addr, data, priv);
        return;
    }
    lle_sync(dsp->lle);
    if (dsp->lle->classic)
        ct1351_host_write(dsp->lle->classic, addr & 15, data);
    else
        ct1741_host_write(dsp->lle->chip, addr & 15, data);
}

void
sb_doreset(sb_dsp_t *dsp)
{
    if (!dsp->lle) {
        sb_doreset_hle(dsp);
        return;
    }
    if (dsp->lle->classic)
        ct1351_reset(dsp->lle->classic);
    else
        ct1741_reset(dsp->lle->chip);
    dsp->lle->last_time = timer_get_now_u64();
    dsp->lle->credit = dsp->lle->fraction = 0;
    dsp->lle->input_cycle                 = dsp->lle->classic ? ct1351_cycles(dsp->lle->classic) : 0;
    dsp->lle->input_fraction              = 0;
}

void
sb_dsp_speed_changed(sb_dsp_t *dsp)
{
    if (!dsp->lle)
        sb_dsp_speed_changed_hle(dsp);
    else {
        dsp->lle->last_time = timer_get_now_u64();
        dsp->lle->fraction  = 0;
    }
}

void
sb_dsp_close(sb_dsp_t *dsp)
{
    if (dsp->lle) {
        lle_drq(dsp, 0, 0);
        timer_stop(&dsp->lle->timer);
        ct1741_destroy(dsp->lle->chip);
        ct1351_destroy(dsp->lle->classic);
        free(dsp->lle);
        dsp->lle = NULL;
    }
    sb_dsp_close_hle(dsp);
}

int
sb_dsp_input_remain(void *priv)
{
    sb_dsp_t *dsp = priv;
    if (!dsp->lle)
        return sb_dsp_input_remain_hle(priv);
    return dsp->lle->classic ? ct1351_midi_space(dsp->lle->classic) : ct1741_midi_space(dsp->lle->chip);
}

static int
lle_midi_receive(sb_dsp_t *dsp, uint8_t data)
{
    return dsp->lle->classic ? ct1351_midi_receive(dsp->lle->classic, data) : ct1741_midi_receive(dsp->lle->chip, data);
}

void
sb_dsp_input_msg(void *priv, uint8_t *msg, uint32_t len)
{
    sb_dsp_t *dsp = priv;
    if (!dsp->lle) {
        sb_dsp_input_msg_hle(priv, msg, len);
        return;
    }
    for (uint32_t i = 0; i < len; i++) {
        if (!lle_midi_receive(dsp, msg[i]))
            break;
    }
    if (dsp->mpu)
        MPU401_InputMsg(dsp->mpu, msg, len);
}

int
sb_dsp_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int abort)
{
    sb_dsp_t *dsp = priv;
    if (!dsp->lle)
        return sb_dsp_input_sysex_hle(priv, buffer, len, abort);
    if (abort)
        return 0;
    uint32_t sent = 0;
    while (sent < len && lle_midi_receive(dsp, buffer[sent]))
        sent++;
    if (dsp->mpu && sent)
        MPU401_InputSysex(dsp->mpu, buffer, sent, 0);
    return len - sent;
}
