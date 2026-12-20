/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Philips TDA9850 BTSC stereo/SAP decoder.
 *
 *          The guest writes the control and alignment registers over I2C
 *          and reads the two alignment read bytes, which carry the stereo
 *          and SAP pilot flags. The decoder's composite input is the TV
 *          sound of the card's video input: the VM-wide video input, or
 *          the station its tuner receives. The stereo frames of that audio
 *          stand for the decoded L and R channels; the input level stage
 *          and the mode and mute switch of the outputs OUTL and OUTR are
 *          applied to them, and OUTL/OUTR are cabled to the sound cards'
 *          line in.
 *
 *          The video input delivers two-channel audio with no mono or
 *          stereo flag and no second audio program, so the datasheet
 *          cannot say what pilots the broadcast carries. The stereo pilot
 *          is modeled as received whenever that audio is routed to the
 *          decoder and present, so the left/right row of the mode table
 *          passes both channels through (a mono source arrives with L
 *          equal to R). Whether audio is present is learned when the sound
 *          cards pull line in; until the first pull it is taken as present
 *          (modeled). The SAP pilot is modeled as never received, so the
 *          SAP selections give the "no SAP received" rows of the mode
 *          table. The SAP pin output, the noise detector thresholds, the
 *          stereo level switch and the timing current have no effect on
 *          the modeled audio, which carries no noise.
 *
 *          Setting ADJ starts the decoder's self-alignment, which
 *          overwrites ALI1 and ALI2 with the values it finds (TDA9850
 *          datasheet, p. 8). The datasheet gives no result values, since
 *          they depend on the set, so the model keeps the written values
 *          (modeled).
 *
 *          Relevant literature:
 *
 *          [1] Philips Semiconductors, "TDA9850 I2C-bus controlled BTSC
 *              stereo/SAP decoder", preliminary specification, 1995 Jun 19.
 *              Cited as "TDA9850 datasheet, p. N" with its table numbers.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/i2c.h>
#include <86box/sound.h>
#include <86box/vid_video_input.h>
#include <86box/vid_tda9850.h>

/* Bits that exist in each register; the others are 0 in Table 6 (TDA9850
   datasheet, p. 16). Indexed by subaddress - CON1. */
static const uint8_t tda9850_masks[TDA9850_REGS] = {
    0x0f, /* CON1: ST3-ST0 */
    0x0f, /* CON2: SP3-SP0 */
    0xd8, /* CON3: SAP, STEREO, SMU, LMU */
    0x0f, /* CON4: L3-L0 */
    0x1f, /* ALI1: A14-A10 */
    0x9f, /* ALI2: STS, A24-A20 */
    0x87  /* ALI3: ADJ, TC2-TC0 */
};

/* Input level adjustment, -3.5 to +4.0 dB in 0.5 dB steps, 0 dB at
   L3-L0 = 0111 (Table 10, p. 18). */
static void
tda9850_update_level(tda9850_t *dev)
{
    const int code = dev->regs[TDA9850_CON4 - TDA9850_CON1] & 0x0f;

    dev->level_q12 = (int32_t) lrint(4096.0 * pow(10.0, (code - 7) * 0.5 / 20.0));
}

void
tda9850_reset(tda9850_t *dev)
{
    /* A reset sets SMU and LMU, muting the SAP pin and OUTL/OUTR, and resets
       the I2C receiver (p. 14, note 5). The other register bits have no
       documented reset state; they are modeled as 0. */
    memset(dev->regs, 0, sizeof(dev->regs));
    dev->regs[TDA9850_CON3 - TDA9850_CON1] = TDA9850_CON3_SMU | TDA9850_CON3_LMU;
    tda9850_update_level(dev);
    dev->have_subaddress = false;
    dev->subaddress      = 0;
    dev->read_alr2       = false;
    dev->source_audio    = true;
}

uint8_t
tda9850_reg(const tda9850_t *dev, uint8_t subaddress)
{
    if (subaddress < TDA9850_CON1 || subaddress > TDA9850_ALI3)
        return 0;
    return dev->regs[subaddress - TDA9850_CON1];
}

static bool
tda9850_input_enabled(const tda9850_t *dev)
{
    return !dev->input_enabled || dev->input_enabled(dev->input_priv);
}

bool
tda9850_stereo_pilot(tda9850_t *dev)
{
    if (!tda9850_input_enabled(dev) || !dev->source_audio)
        return false;
    return dev->source ? video_input_consumer_on_air(dev->source) : video_input_mode != VIDEO_INPUT_OFF;
}

static int16_t
tda9850_sat(int32_t v)
{
    return (int16_t) (v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* The mode selection of Table 8 (p. 17), with no SAP received. */
void
tda9850_render(const tda9850_t *dev, int16_t *samples, unsigned frames, bool stereo)
{
    const uint8_t con3  = dev->regs[TDA9850_CON3 - TDA9850_CON1];
    const int32_t level = dev->level_q12;

    for (unsigned f = 0; f < frames; f++) {
        const int32_t l = (samples[f * 2] * level) >> 12;
        const int32_t r = (samples[f * 2 + 1] * level) >> 12;
        const int32_t m = (l + r) / 2;
        int32_t       out_l;
        int32_t       out_r;

        switch (con3 & (TDA9850_CON3_STEREO | TDA9850_CON3_SAP)) {
            case TDA9850_CON3_STEREO | TDA9850_CON3_SAP: /* SAP/SAP; mute without SAP */
                out_l = out_r = 0;
                break;
            case TDA9850_CON3_STEREO: /* left/right; mono without a pilot */
                out_l = stereo ? l : m;
                out_r = stereo ? r : m;
                break;
            case TDA9850_CON3_SAP: /* mono/SAP; mono/mute without SAP */
                out_l = m;
                out_r = 0;
                break;
            default: /* mono/mono */
                out_l = out_r = m;
                break;
        }
        /* LMU forces OUTL and OUTR to mute (Table 15, p. 18). */
        if (con3 & TDA9850_CON3_LMU)
            out_l = out_r = 0;
        samples[f * 2]     = tda9850_sat(out_l);
        samples[f * 2 + 1] = tda9850_sat(out_r);
    }
}

/* Line-in source: OUTL/OUTR at the rate the sound cards take input at. */
#define TDA9850_MIX_CHUNK 1024

static void
tda9850_audio_mix(int16_t *buffer, int frames, int rate, void *priv)
{
    tda9850_t *dev = (tda9850_t *) priv;
    int16_t    in[TDA9850_MIX_CHUNK * 2];

    if (frames <= 0 || rate <= 0)
        return;
    if (!tda9850_input_enabled(dev)) {
        video_input_audio_reader_reset(&dev->reader);
        return;
    }

    for (int done = 0; done < frames;) {
        const int n = (frames - done) > TDA9850_MIX_CHUNK ? TDA9850_MIX_CHUNK : (frames - done);
        /* heard when the sound core plays this part of its line-in block */
        const int64_t lead = sound_in_line_lead_us() + ((int64_t) done * 1000000) / rate;
        const size_t  got  = dev->source ?
                                 video_input_consumer_audio_read(dev->source, &dev->reader, in, (size_t) n, (uint32_t) rate, lead) :
                                 video_input_audio_read(&dev->reader, in, (size_t) n, (uint32_t) rate, lead);
        dev->source_audio = got != 0;
        if (!got)
            return;
        tda9850_render(dev, in, (unsigned) n, true);
        for (int i = 0; i < n * 2; i++)
            buffer[done * 2 + i] = tda9850_sat(buffer[done * 2 + i] + in[i]);
        done += n;
    }
}

static uint8_t
tda9850_i2c_start(void *bus, uint8_t addr, uint8_t read, void *priv)
{
    tda9850_t *dev = (tda9850_t *) priv;

    (void) bus;
    (void) addr;
    (void) read;
    dev->have_subaddress = false;
    dev->read_alr2       = false;
    return 1;
}

/* Read: ALR1, ALR2, ALR1, ... until the master stops (Tables 2 and 3,
   p. 15). Bit 7 (Y) is indefinite; it reads as 0 here. */
static uint8_t
tda9850_i2c_read(void *bus, uint8_t addr, void *priv)
{
    tda9850_t *dev = (tda9850_t *) priv;

    (void) bus;
    (void) addr;
    const uint8_t pilots = tda9850_stereo_pilot(dev) ? TDA9850_ALR_STP : 0;
    const uint8_t align  = dev->regs[(dev->read_alr2 ? TDA9850_ALI2 : TDA9850_ALI1) - TDA9850_CON1] & 0x1f;
    dev->read_alr2       = !dev->read_alr2;
    return pilots | align;
}

/* Write: subaddress, then data with auto-increment in the order of Table 5
   (p. 16). Data for a subaddress outside the table, or past ALI3, is not
   documented; it is ignored here. */
static uint8_t
tda9850_i2c_write(void *bus, uint8_t addr, uint8_t data, void *priv)
{
    tda9850_t *dev = (tda9850_t *) priv;

    (void) bus;
    (void) addr;
    if (!dev->have_subaddress) {
        dev->subaddress      = data;
        dev->have_subaddress = true;
        return 1;
    }
    if (dev->subaddress >= TDA9850_CON1 && dev->subaddress <= TDA9850_ALI3) {
        const unsigned i = dev->subaddress - TDA9850_CON1;
        dev->regs[i]     = data & tda9850_masks[i];
        if (dev->subaddress == TDA9850_CON4)
            tda9850_update_level(dev);
        dev->subaddress++;
    }
    return 1;
}

static void
tda9850_i2c_stop(void *bus, uint8_t addr, void *priv)
{
    tda9850_t *dev = (tda9850_t *) priv;

    (void) bus;
    (void) addr;
    dev->have_subaddress = false;
}

void
tda9850_set_video_source(tda9850_t *dev, struct video_input_consumer_t *source)
{
    if (dev) {
        dev->source = source;
        video_input_audio_reader_reset(&dev->reader);
    }
}

void
tda9850_set_audio_id(tda9850_t *dev, const char *id)
{
    if (!dev)
        return;
    sound_in_set_source_id(tda9850_audio_mix, dev, id);
}

tda9850_t *
tda9850_init(void *bus, uint8_t addr7, bool (*input_enabled)(void *priv), void *input_priv)
{
    tda9850_t *dev = (tda9850_t *) calloc(1, sizeof(*dev));

    dev->bus           = bus;
    dev->addr          = addr7;
    dev->input_enabled = input_enabled;
    dev->input_priv    = input_priv;
    tda9850_reset(dev);
    if (bus)
        i2c_sethandler(bus, addr7, 1, tda9850_i2c_start, tda9850_i2c_read,
                       tda9850_i2c_write, tda9850_i2c_stop, dev);
    sound_in_add_source(tda9850_audio_mix, dev);
    return dev;
}

void
tda9850_close(tda9850_t *dev)
{
    if (!dev)
        return;
    sound_in_remove_source(tda9850_audio_mix, dev);
    if (dev->bus)
        i2c_removehandler(dev->bus, dev->addr, 1, tda9850_i2c_start, tda9850_i2c_read,
                          tda9850_i2c_write, tda9850_i2c_stop, dev);
    free(dev);
}
