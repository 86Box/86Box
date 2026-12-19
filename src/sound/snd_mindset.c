/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mindset Personal Computer sound processor emulation.
 *
 *          U16 on the board is a 253006 sound processor, an 8042 with its own
 *          firmware.  The CPU sets up a sound by posting a register number and
 *          then a value through the mailbox at 82A2h/82A0h, and the firmware
 *          runs the voice generators: P1 carries the sample it hands to the
 *          board's D/A converter (idle at 80h) and P2 the volume it scales it
 *          by (00h is silent, FFh the loudest). The mixer pulls that converter
 *          a sample at a time, running the firmware forward with the audio clock
 *          so its waveform comes out at the right rate.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/upi42.h>
#include <86box/plat_unused.h>

#define MIND_SND_ROM_FILE "roms/sound/mindset/U16_253006-001.bin"
#define MIND_SND_ROM_SIZE 2048

/* U16 runs straight from the board's 12 MHz crystal: fifteen clocks to the
   machine cycle, so 800000 cycles a second (eight every five microseconds).
   The pitch conversion factors in the Software Developer's Guide, table 5-2,
   give a voice update rate of 10 kHz (8.16 kHz in mode 2), which the firmware
   reaches in 80 machine cycles a round; 6 MHz would play an octave low. With
   no sound source running the firmware is advanced on demand, converting the
   emulated tsc time through TIMER_USEC. */
#define MIND_SND_CYC_PER_SEC 800000
#define MIND_SND_CYC_PER_US  8
#define MIND_SND_US_PER_CYC  5
#define MIND_SND_MAX_US      2000000

/* The voices take turns on the one converter, so each of them is a
   staircase that steps 10000 times a second (8160 in mode 2), and everything
   the step edges add sits as images around 10000 Hz and its multiples: without
   a reconstruction filter that is a 10 to 15 kHz tone under the music. Nothing
   a voice plays is above half its update rate, the highest pitch the processor
   can reach, so four low-pass sections of an eighth-order Butterworth response
   cut at 5000 Hz take the images and leave the voices. */
#define MIND_SND_LP_HZ 5000.0

/* The Q of each second-order section of an eighth-order Butterworth response. */
static const double mind_snd_lp_q[4] = { 0.50979558, 0.60134439, 0.89997622, 2.56291575 };

typedef struct {
    double b0, b1, b2, a1, a2; /* the response, normalized to a0 = 1 */
    double z1, z2;             /* transposed direct form II state */
} mind_snd_biquad_t;

static void
mind_snd_set_biquad(mind_snd_biquad_t *f, const double q, const double rate)
{
    const double w0 = 2.0 * 3.14159265358979323846 * MIND_SND_LP_HZ / rate;
    const double al = sin(w0) / (2.0 * q);
    const double cw = cos(w0);
    const double a0 = 1.0 + al;

    f->b0 = ((1.0 - cw) / 2.0) / a0;
    f->b1 = (1.0 - cw) / a0;
    f->b2 = f->b0;
    f->a1 = (-2.0 * cw) / a0;
    f->a2 = (1.0 - al) / a0;
    f->z1 = 0.0;
    f->z2 = 0.0;
}

static double
mind_snd_biquad(mind_snd_biquad_t *f, const double x)
{
    const double y = (f->b0 * x) + f->z1;

    f->z1 = (f->b1 * x) - (f->a1 * y) + f->z2;
    f->z2 = (f->b2 * x) - (f->a2 * y);

    return y;
}

typedef struct {
    upi42_t *mcu;
    uint8_t  rom[MIND_SND_ROM_SIZE];
    uint32_t sample_acc; /* cycles for the ones the audio clock owes */
    uint64_t acc;        /* fractional machine cycles device is owed */
    uint64_t tsc;        /* emulated time the firmware has been run to */
    int      module;     /* this instance is the stereo module, on the right */
    void    *source;     /* the mixer's input from P1 and P2 */
    uint8_t  p1;         /* the sample the D/A converter is holding */
    uint8_t  p2;         /* the volume it scales that sample by */
    uint8_t  pend;       /* a sample P1 has taken that its volume has not */
    int      pending;
    int      filt_rate;  /* the rate filt was computed for; 0 until it is */
    mind_snd_biquad_t filt[4]; /* the converter's reconstruction filter */
} mindset_snd_t;

/* The stereo module plugs into a module socket: the system controller's P2
   bit 6 switches every socket's window between reading the module's ID and
   reaching the module itself.  Only one module can be answered here, so the
   flag and the presence of the second processor are file-wide. */
static int mind_snd_windows_id; /* the sockets are in ID mode */
static int mind_snd_stereo;     /* the second processor is plugged in */

#ifdef ENABLE_MINDSET_SOUND_LOG
int mind_snd_do_log = ENABLE_MINDSET_SOUND_LOG;

static void
mind_snd_log(const char *fmt, ...)
{
    va_list ap;

    if (mind_snd_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define mind_snd_log(fmt, ...)
#endif

/* Called from the system controller's output port. */
void
mindset_sound_window_id_mode(int on)
{
    mind_snd_windows_id = !!on;
}

static void
mind_snd_poll(mindset_snd_t *snd)
{
    uint64_t  max = (uint64_t) (((uint128_t) TIMER_USEC * MIND_SND_MAX_US) >> 32);
    uint64_t  delta;
    uint64_t  denom;
    uint128_t num;
    uint32_t  cycles;

    if (snd->mcu == NULL)
        return;

    /* The audio clock can be a little ahead of the machine's: it covers whole
       blocks, so wait for the emulated time to catch up instead of running
       cycles that the next block would run again. */
    if (tsc <= snd->tsc)
        return;

    delta = tsc - snd->tsc;
    if (delta > max)
        delta = max;

    snd->tsc += delta;

    /* TIMER_USEC is tsc ticks per microsecond in 32.32 fixed point. */
    denom    = (uint64_t) MIND_SND_US_PER_CYC * TIMER_USEC;
    num      = (uint128_t) delta * MIND_SND_CYC_PER_US * ((uint128_t) 1 << 32);
    num     += snd->acc;
    cycles   = (uint32_t) (num / denom);
    snd->acc = (uint64_t) (num % denom);

    if (cycles > 0)
        upi42_run(snd->mcu, cycles);
}

/* P1 and P2 are the two halves of the D/A converter's input: the sample and
   the volume that scales it. The firmware writes the sample and its volume
   three machine cycles apart, one voice after another; a sample taken in the
   gap would pair the new sample with the previous voice's volume, and at the
   audio rate the gap is a large part of a sample. So a sample on P1 waits until
   its volume arrives on P2, or until the next sample on P1 tells that the voices
   share one volume, and the converter keeps the last complete pair meanwhile. */
static void
mind_snd_commit(mindset_snd_t *snd)
{
    if (snd->pending) {
        snd->pending = 0;
        snd->p1      = snd->pend;
    }
}

static void
mind_snd_port_out(void *priv, int port, uint8_t val)
{
    mindset_snd_t *snd = (mindset_snd_t *) priv;

    if (port == 1) {
        mind_snd_commit(snd);
        snd->pend    = val;
        snd->pending = 1;
    } else if (port == 2) {
        mind_snd_commit(snd);
        snd->p2 = val;
    }
}

static const upi42_hooks mind_snd_hooks = {
    .t0_in    = NULL,
    .t1_in    = NULL,
    .p1_in    = NULL,
    .p2_in    = NULL,
    .port_out = mind_snd_port_out,
    .irq_out  = NULL
};

/* The mixer pulls the converter's output a sample at a time. The firmware
   runs on its own clock, so each sample hands it that sample's worth of machine
   cycles first and then takes the level P1 and P2 hold; the block also covers
   that much of the emulated time, which keeps the two clocks together. */
static void
mind_snd_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    mindset_snd_t *snd  = (mindset_snd_t *) priv;
    int            rate = sound_source_get_rate(snd->source);

    if ((snd->mcu == NULL) || (rate <= 0))
        return;

    if (snd->filt_rate != rate) {
        for (int i = 0; i < 4; i++)
            mind_snd_set_biquad(&snd->filt[i], mind_snd_lp_q[i], (double) rate);
        snd->filt_rate = rate;
    }

    for (uint16_t c = 0; c < len; c++) {
        int32_t  level;
        double   sample;
        uint32_t cycles;

        snd->sample_acc += MIND_SND_CYC_PER_SEC;
        cycles = snd->sample_acc / (uint32_t) rate;
        snd->sample_acc %= (uint32_t) rate;

        if (cycles > 0)
            upi42_run(snd->mcu, cycles);

        /* The converter takes an unsigned byte and P2 scales it linearly
           from silent at 00h to full at FFh, so the signal is the distance
           from mid scale at full volume. */
        level = (int32_t) ((int8_t) (snd->p1 - 0x80)) * (int32_t) snd->p2 / 255;
        level *= 0x40;

        /* The sections' Q values make the four of them a Butterworth response. */
        sample = (double) level;
        for (int i = 0; i < 4; i++)
            sample = mind_snd_biquad(&snd->filt[i], sample);

        /* The second processor is the stereo module: it owns the right
           channel while the board's own one keeps the left. Without it
           the board is a mono machine and feeds both. */
        if (snd->module)
            buffer[(c * 2) + 1] += (int32_t) sample;
        else if (mind_snd_stereo)
            buffer[c * 2] += (int32_t) sample;
        else {
            buffer[c * 2]       += (int32_t) sample;
            buffer[(c * 2) + 1] += (int32_t) sample;
        }
    }

    snd->tsc += (uint64_t) ((((uint128_t) len * 1000000u * TIMER_USEC) / (uint32_t) rate) >> 32);
}

/* 82A2h is the mailbox: the status byte the host polls before each transfer,
   and the register number of a write. 82A0h carries the value. */
static uint8_t
mind_snd_status_read(UNUSED(uint16_t port), void *priv)
{
    mindset_snd_t *snd = (mindset_snd_t *) priv;

    mind_snd_poll(snd);

    return upi42_master_read_status(snd->mcu);
}

static void
mind_snd_cmd_write(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    mindset_snd_t *snd = (mindset_snd_t *) priv;

    mind_snd_poll(snd);
    upi42_master_write_cmd(snd->mcu, val);
}

static uint8_t
mind_snd_data_read(UNUSED(uint16_t port), void *priv)
{
    mindset_snd_t *snd = (mindset_snd_t *) priv;

    mind_snd_poll(snd);

    return upi42_master_read_data(snd->mcu);
}

static void
mind_snd_data_write(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    mindset_snd_t *snd = (mindset_snd_t *) priv;

    mind_snd_poll(snd);
    upi42_master_write_data(snd->mcu, val);
}

/* In a module socket the two mailbox ports sit at offsets 0 and 2 of the
   window, the spacing the board's own 82A0h/82A2h pair has: the BIOS takes
   the socket address from the ID table, adds two for the register port, and
   its shared helper subtracts two again to reach the data port. While the
   sockets are in ID mode any offset answers with the module's ID and
   writes are ignored. */
#define MIND_SND_MODULE_ID 0x13

static uint8_t
mind_snd_module_read(uint16_t port, void *priv)
{
    if (mind_snd_windows_id)
        return MIND_SND_MODULE_ID;

    if (port & 2)
        return mind_snd_status_read(port, priv);

    return mind_snd_data_read(port, priv);
}

static void
mind_snd_module_write(uint16_t port, uint8_t val, void *priv)
{
    if (mind_snd_windows_id)
        return;

    if (port & 2)
        mind_snd_cmd_write(port, val, priv);
    else
        mind_snd_data_write(port, val, priv);
}

static const device_t mindset_snd_module_device;

static void *
mind_snd_init(const device_t *info)
{
    mindset_snd_t *snd;
    FILE          *fp;

    snd = (mindset_snd_t *) calloc(1, sizeof(mindset_snd_t));
    if (snd == NULL)
        return NULL;

    snd->module = (info->local != 0);

    fp = rom_fopen(MIND_SND_ROM_FILE, "rb");
    if (fp == NULL) {
        free(snd);
        return NULL;
    }

    if (fread(snd->rom, 1, sizeof(snd->rom), fp) != sizeof(snd->rom)) {
        fclose(fp);
        free(snd);
        return NULL;
    }

    fclose(fp);

    snd->mcu = upi42_create(UPI42_8042, snd->rom);
    if (snd->mcu == NULL) {
        free(snd);
        return NULL;
    }

    upi42_attach(snd->mcu, &mind_snd_hooks, snd);
    upi42_reset(snd->mcu);

    snd->sample_acc = 0;
    snd->acc        = 0;
    snd->tsc        = tsc;
    snd->p1         = 0x80; /* the converter idles at mid scale */
    snd->p2         = 0x00; /* and the board comes up silent */
    snd->pend       = 0x80;
    snd->pending    = 0;

    if (snd->module) {
        /* The module answers its socket's window; the system controller
           picks between the ID and the registers. */
        mind_snd_stereo = 1;

        io_sethandler(0x8080, 0x0040,
                      mind_snd_module_read, NULL, NULL,
                      mind_snd_module_write, NULL, NULL, snd);
    } else {
        io_sethandler(0x82a0, 0x0001,
                      mind_snd_data_read, NULL, NULL,
                      mind_snd_data_write, NULL, NULL, snd);
        io_sethandler(0x82a2, 0x0001,
                      mind_snd_status_read, NULL, NULL,
                      mind_snd_cmd_write, NULL, NULL, snd);
    }

    snd->source = sound_source_add_stream(I_NORMAL, mind_snd_get_buffer, snd);

    if (snd->source != NULL)
        sound_source_set_label(snd->source, snd->module ? "Mindset Stereo Sound" : "Mindset Sound");

    mind_snd_log("[MIND] sound: 253006 firmware at %s\n", snd->module ? "8080" : "82A0/82A2");

    /* The stereo module is an option of the board's own sound: it plugs into
       the first module socket and is a second copy of the same processor. */
    if (!snd->module && device_get_config_int("stereo_module"))
        device_add(&mindset_snd_module_device);

    return snd;
}

static void
mind_snd_close(void *priv)
{
    mindset_snd_t *snd = (mindset_snd_t *) priv;

    if (snd->module)
        mind_snd_stereo = 0;

    if (snd->source != NULL)
        sound_source_remove(snd->source);

    if (snd->mcu != NULL)
        upi42_close(snd->mcu);

    free(snd);
}

static void
mind_snd_reset(void *priv)
{
    mindset_snd_t *snd = (mindset_snd_t *) priv;

    upi42_reset(snd->mcu);

    snd->sample_acc = 0;
    snd->acc        = 0;
    snd->tsc        = tsc;
    snd->p1         = 0x80;
    snd->p2         = 0x00;
    snd->pend       = 0x80;
    snd->pending    = 0;
    snd->filt_rate  = 0;
    memset(snd->filt, 0x00, sizeof(snd->filt));
}

static const device_config_t mind_snd_config[] = {
  // clang-format off
    {
        .name           = "stereo_module",
        .description    = "Stereo Sound Module",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t mindset_sound_device = {
    .name          = "Mindset Personal Computer Sound Module",
    .internal_name = "mindset_sound",
    .flags         = 0,
    .local         = 0,
    .init          = mind_snd_init,
    .close         = mind_snd_close,
    .reset         = mind_snd_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = mind_snd_config
};

/* The second processor of the optional module: the same firmware and the same
   converter, but answering its socket's window and driving the right channel. */
static const device_t mindset_snd_module_device = {
    .name          = "Mindset Stereo Sound Module",
    .internal_name = "mindset_stereo_sound",
    .flags         = 0,
    .local         = 1,
    .init          = mind_snd_init,
    .close         = mind_snd_close,
    .reset         = mind_snd_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
