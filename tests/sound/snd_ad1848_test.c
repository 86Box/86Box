/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The InterWave's codec: its registers are written and read
 *          through the codec's ports as a probe did it on a real Gravis
 *          UltraSound PnP, and read back as that card did.
 *
 *          The rest of the emulator is stubbed: only the timers are
 *          real.
 *
 * Authors: Andreas Zdziarstek (https://github.com/gmcn42)
 *
 *          Copyright 2027 Andreas Zdziarstek.
 */
#include <stdlib.h>

#include "../../src/sound/snd_ad1848.c"

#include <86box/mem.h>
#include <86box/plat_unused.h>

static unsigned checks;
static unsigned failures;

#define CHECK(expr)                                                        \
    do {                                                                   \
        checks++;                                                          \
        if (!(expr)) {                                                     \
            if (failures < 20)                                             \
                fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                    \
        }                                                                  \
    } while (0)

uint64_t     tsc;
vga_window_t vga_window;
int          sound_pos_global;

static ad1848_t codec;

/* What the codec needs to come up. */
void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

void
rivatimer_init(void)
{
}

/* The codec's IRQ line. */
static int test_irq_line;

void
picint_common(UNUSED(uint16_t num), UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    test_irq_line = set;
}

/* DMA: the byte the playback channel gives, the words the record channel got. */
static int      test_dma_byte = DMA_NODATA;
static uint16_t test_dma_got[4];
static int      test_dma_count;
static int      test_dma_reads;

int
dma_channel_read(UNUSED(int channel))
{
    test_dma_reads++;

    return test_dma_byte;
}

int
dma_channel_write(UNUSED(int channel), uint16_t val)
{
    if (test_dma_count < 4)
        test_dma_got[test_dma_count] = val;
    test_dma_count++;

    return 0;
}

void
sound_source_set_rate(UNUSED(void *src), UNUSED(double rate))
{
}

void
sound_set_cd_audio_filter(UNUSED(void (*filter)(int channel, double *buffer, void *priv)), UNUSED(void *priv))
{
}

void *
fifo_init(UNUSED(int len))
{
    return NULL;
}

int
fifo_get_count(UNUSED(void *priv))
{
    return 0;
}

int
fifo_get_full(UNUSED(void *priv))
{
    return 0;
}

int
fifo_get_empty(UNUSED(void *priv))
{
    return 1;
}

uint8_t
fifo_read(UNUSED(void *priv))
{
    return 0;
}

void
fifo_write(UNUSED(uint8_t val), UNUSED(void *priv))
{
}

/* The codec's ports: index, data, status. */
static void
wr(const int index, const int val, const int mce)
{
    ad1848_write(0, index | (mce ? 0x40 : 0x00), &codec);
    ad1848_write(1, val, &codec);
}

static uint8_t
rd(const int index, const int mce)
{
    ad1848_write(0, index | (mce ? 0x40 : 0x00), &codec);

    return ad1848_read(1, &codec);
}

static void
set_mode(const int mode)
{
    wr(12, (mode == 3) ? 0x6c : ((mode == 2) ? 0x40 : 0x00), 0);
}

/* The registers of the card as its own software had left them, read in mode
   3; the card was in mode 2. */
static const uint8_t card_found[32] = {
    0xc0, 0xc0, 0x08, 0x08, 0x0a, 0x0a, 0x02, 0x02, 0x0b, 0x00, 0x00, 0x00, 0xea, 0xfc, 0x00, 0x1f,
    0x81, 0x02, 0x0a, 0x0a, 0x00, 0x00, 0x8a, 0x8a, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00
};

static void
put_back(void)
{
    set_mode(3);
    for (int i = 0; i < 32; i++) {
        if ((i != 11) && (i != 12) && (i != 24))
            wr(i, card_found[i], 1);
    }
    wr(12, 0x4a, 0);
    ad1848_write(0, 0x00, &codec);
}

/* Each register but I12 was written with 00h, FFh, A5h and 5Ah and read back
   after each, first without and then with the mode change enable bit (index
   bit 6), in each mode. The probe never set the enables (I9 bits 1-0) nor
   the interrupt enable (I10 bit 1). Most registers read back what was
   written; these are the card's others. In mode 1 index bit 4 is not there,
   so 24 to 28 are 8 to 12 again: I25 sets the enables that way, and I28
   leaves mode 1 with its second value. */
static const struct {
    uint8_t mode;
    uint8_t index;
    uint8_t got[8];
    uint8_t unsure; /* bits not compared */
} card_regs[] = {
    // clang-format off
    { 1,  8, { 0x0b, 0x0b, 0x0b, 0x0b, 0x00, 0x7f, 0x25, 0x5a }, 0x00 },
    { 1,  9, { 0x00, 0x00, 0x00, 0x00, 0x00, 0xcc, 0x84, 0x48 }, 0x00 },
    { 1, 10, { 0x00, 0xc8, 0x80, 0x48, 0x00, 0xc8, 0x80, 0x48 }, 0x00 },
    { 1, 11, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, 0x00 },
    { 1, 24, { 0x0b, 0x0b, 0x0b, 0x0b, 0x00, 0x7f, 0x25, 0x5a }, 0x00 },
    { 1, 25, { 0x00, 0x03, 0x01, 0x02, 0x00, 0xcf, 0x85, 0x4a }, 0x00 },
    { 1, 26, { 0x00, 0xca, 0x80, 0x4a, 0x00, 0xca, 0x80, 0x4a }, 0x00 },
    /* bit 4 of I11 is the DMA request that I25 has raised: not emulated */
    { 1, 27, { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10 }, 0x10 },
    { 1, 28, { 0x8a, 0x00, 0x00, 0x00, 0x00, 0xf0, 0xa0, 0x50 }, 0x00 },
    { 2,  8, { 0x0b, 0x0b, 0x0b, 0x0b, 0x00, 0xff, 0xa5, 0x5a }, 0x00 },
    { 2,  9, { 0x00, 0x00, 0x00, 0x00, 0x00, 0xcc, 0x84, 0x48 }, 0x00 },
    { 2, 10, { 0x00, 0xc8, 0x80, 0x48, 0x00, 0xc8, 0x80, 0x48 }, 0x00 },
    { 2, 11, { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10 }, 0x10 },
    { 2, 16, { 0x00, 0xc1, 0x81, 0x40, 0x00, 0xc1, 0x81, 0x40 }, 0x00 },
    { 2, 17, { 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x01, 0x00 }, 0x00 },
    /* the card read CDh once on each of these two: taken as 00h */
    { 2, 22, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, 0x00 },
    { 2, 23, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, 0x00 },
    { 2, 24, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, 0x00 },
    { 2, 25, { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }, 0x00 },
    /* bit 5 is mode 3's and read as the value just written most times */
    { 2, 26, { 0x00, 0xff, 0x85, 0x5a, 0x00, 0xff, 0xa5, 0x5a }, 0x20 },
    { 2, 27, { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }, 0x00 },
    { 2, 28, { 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0xa0, 0x50 }, 0x00 },
    { 2, 29, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, 0x00 },
    { 3,  8, { 0x0b, 0x0b, 0x0b, 0x0b, 0x00, 0xff, 0xa5, 0x5a }, 0x00 },
    { 3,  9, { 0x00, 0x00, 0x00, 0x00, 0x00, 0xcc, 0x84, 0x48 }, 0x00 },
    { 3, 10, { 0x00, 0xc8, 0x80, 0x48, 0x00, 0xc8, 0x80, 0x48 }, 0x00 },
    { 3, 11, { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10 }, 0x10 },
    { 3, 16, { 0x00, 0xf1, 0xa1, 0x50, 0x00, 0xf1, 0xa1, 0x50 }, 0x00 },
    { 3, 17, { 0x00, 0xf7, 0xa5, 0x52, 0x00, 0xf7, 0xa5, 0x52 }, 0x00 },
    { 3, 24, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, 0x00 },
    { 3, 28, { 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xa5, 0x5a }, 0x00 },
    // clang-format on
};

static void
interwave_registers(void)
{
    static const uint8_t pattern[4] = { 0x00, 0xff, 0xa5, 0x5a };

    put_back();
    /* I9 has bit 3 set after a reset: the calibration bit came up with the
       first fall of the mode change enable bit */
    (void) rd(11, 0);
    for (int mode = 1; mode <= 3; mode++) {
        for (int i = 0; i < 32; i++) {
            const uint8_t *card   = NULL;
            uint8_t        unsure = 0x00;
            const uint8_t  keep   = (i == 9) ? 0xfc : ((i == 10) ? 0xfd : 0xff);

            if (i == 12)
                continue;
            for (size_t c = 0; c < (sizeof(card_regs) / sizeof(card_regs[0])); c++) {
                if ((card_regs[c].mode == mode) && (card_regs[c].index == i)) {
                    card   = card_regs[c].got;
                    unsure = card_regs[c].unsure;
                }
            }
            set_mode(mode);
            for (int n = 0; n < 8; n++) {
                const int mce = (n >= 4);

                wr(i, pattern[n & 3] & keep, mce);
                CHECK(!((rd(i, mce) ^ (card ? card[n] : pattern[n & 3])) & ~unsure));
            }
            wr(i, card_found[i], 1);
            ad1848_write(0, 0x00, &codec);
        }

        /* the mode register's other bits are not written; the values here
           leave mode 3, which 6Ch alone enters */
        set_mode(mode);
        CHECK(rd(12, 0) == ((mode == 1) ? 0x8a : ((mode == 2) ? 0xca : 0xea)));
        for (int n = 0; n < 4; n++) {
            static const uint8_t other[4] = { 0x00, 0x1f, 0x8f, 0x9f };

            wr(12, other[n] | ((mode == 1) ? 0x00 : ((mode == 2) ? 0x40 : 0x60)), 0);
            CHECK(rd(12, 0) == ((mode == 1) ? 0x8a : 0xca));
        }

        /* the index register, and index bit 4 in mode 1 */
        set_mode(mode);
        for (int n = 0; n < 6; n++) {
            static const uint8_t index[6] = { 0x00, 0x1f, 0x20, 0x40, 0x80, 0xff };
            static const uint8_t card1[6] = { 0x00, 0x0f, 0x20, 0x40, 0x00, 0x6f };
            static const uint8_t card2[6] = { 0x00, 0x1f, 0x20, 0x40, 0x00, 0x7f };

            ad1848_write(0, index[n], &codec);
            CHECK(ad1848_read(0, &codec) == ((mode == 1) ? card1[n] : card2[n]));
        }
        ad1848_write(0, 0x00, &codec);
        wr(2, 0x11, 0);
        wr(18, 0x0c, 0);
        CHECK(rd(2, 0) == ((mode == 1) ? 0x0c : 0x11));
        CHECK(rd(18, 0) == 0x0c);
        put_back();
    }
    for (int i = 0; i < 32; i++) {
        if ((i != 11) && (i != 12) && (i != 24)) {
            set_mode(3);
            CHECK(rd(i, 0) == card_found[i]);
        }
    }
    put_back();
}

/* What mode 3's registers are in the other modes, how mode 3 is entered, and
   the calibration bit: a second probe on the same card. */
static void
interwave_modes(void)
{
    static const uint8_t mode_val[11]  = { 0x6c, 0xec, 0x2c, 0x20, 0x60, 0x64, 0x68, 0x6d, 0x7c, 0x4c, 0x0c };
    static const uint8_t mode_card[11] = { 0xea, 0xca, 0x8a, 0x8a, 0xca, 0xca, 0xca, 0xca, 0xca, 0xca, 0x8a };
    static const uint8_t index[9]      = { 16, 17, 22, 23, 25, 26, 27, 28, 29 };
    static const uint8_t in_mode3[9]   = { 0xb1, 0xa7, 0x15, 0x0a, 0x0b, 0x25, 0x14, 0x5b, 0x33 };
    static const uint8_t in_mode2[9]   = { 0x00, 0x00, 0x1f, 0x1f, 0x1f, 0x00, 0x1f, 0x00, 0xff };
    /* I29 read CCh here and its value in the next row: not compared */
    static const uint8_t card_mode2[9] = { 0xb1, 0x01, 0x00, 0x00, 0x80, 0x05, 0x80, 0x50, 0xcc };
    /* I23 read CCh: taken as 00h */
    static const uint8_t card_wrote[9] = { 0x30, 0x00, 0x00, 0x00, 0x80, 0x00, 0x80, 0x00, 0x33 };
    static const uint8_t card_back[9]  = { 0x30, 0xa6, 0x15, 0x0a, 0x0b, 0x20, 0x14, 0x0b, 0x33 };

    put_back();
    for (int n = 0; n < 11; n++) {
        wr(12, mode_val[n], 0);
        CHECK(rd(12, 0) == mode_card[n]);
    }

    /* With I9 bit 3 set, I11 bit 5 is up after the mode change enable bit
       falls, until I11 is read; a status read does not take it down. */
    set_mode(2);
    wr(9, 0x08, 1);
    ad1848_write(0, 0x00, &codec);
    CHECK(rd(11, 0) == 0x20);
    CHECK(rd(11, 0) == 0x00);
    CHECK(rd(11, 0) == 0x00);
    wr(9, 0x08, 1);
    ad1848_write(0, 0x00, &codec);
    (void) ad1848_read(2, &codec);
    CHECK(rd(11, 0) == 0x20);
    CHECK(rd(11, 0) == 0x00);
    wr(9, 0x00, 1);
    ad1848_write(0, 0x00, &codec);
    CHECK(rd(11, 0) == 0x00);
    CHECK(rd(11, 0) == 0x00);

    set_mode(3);
    for (int n = 0; n < 9; n++)
        wr(index[n], in_mode3[n], 1);
    ad1848_write(0, 0x00, &codec);
    for (int n = 0; n < 9; n++)
        CHECK(rd(index[n], 0) == in_mode3[n]);
    set_mode(2);
    for (int n = 0; n < 8; n++)
        CHECK(rd(index[n], 0) == card_mode2[n]);
    for (int n = 0; n < 9; n++)
        wr(index[n], in_mode2[n], 1);
    ad1848_write(0, 0x00, &codec);
    for (int n = 0; n < 9; n++)
        CHECK(rd(index[n], 0) == card_wrote[n]);
    set_mode(3);
    for (int n = 0; n < 9; n++)
        CHECK(rd(index[n], 0) == card_back[n]);
    set_mode(1);
    set_mode(3);
    for (int n = 0; n < 9; n++)
        CHECK(rd(index[n], 0) == card_back[n]);

    /* the format's bit 7 stays through mode 1, which cannot set it */
    wr(8, 0xcb, 1);
    ad1848_write(0, 0x00, &codec);
    CHECK(rd(8, 0) == 0xcb);
    set_mode(1);
    CHECK(rd(8, 0) == 0xcb);
    set_mode(2);
    CHECK(rd(8, 0) == 0xcb);
    set_mode(1);
    wr(8, 0x0b, 1);
    ad1848_write(0, 0x00, &codec);
    CHECK(rd(8, 0) == 0x0b);
    set_mode(3);
    CHECK(rd(8, 0) == 0x0b);
    put_back();
}

/* The output filter's level at a fraction of the sample rate, in dB. */
static double
filter_level(const double f)
{
    double re = 0.0;
    double im = 0.0;

    for (int n = 0; n < SB16_NCoef; n++) {
        re += low_fir_ad1848_coef[n] * cos(2.0 * M_PI * f * (double) n);
        im += low_fir_ad1848_coef[n] * sin(2.0 * M_PI * f * (double) n);
    }

    return 20.0 * log10(sqrt((re * re) + (im * im)));
}

/* Sines played by DMA at fractions of the sample rate, on the card's line
   output against the lowest of them, at 5.5 to 11 kHz where its output stage
   does not count yet. */
static void
interwave_filter(void)
{
    static const struct {
        double f;
        double db;
    } card[5] = {
        { 0.25,     0.0  },
        { 0.375,    0.0  },
        { 0.4375,   0.1  },
        { 0.46875,  -2.4 },
        { 0.484375, -7.1 }
    };

    put_back();
    wr(8, 0x0b, 1);
    ad1848_write(0, 0x00, &codec);
    for (int n = 0; n < 5; n++)
        CHECK(fabs(filter_level(card[n].f) - card[n].db) < 0.5);
}

/* One sample played by DMA, of the one value the channel gives (a byte, or
   a word on a 16-bit channel): what the DAC has then. */
static int
play_byte(const uint8_t format, const uint16_t value)
{
    wr(8, format, 1);
    wr(9, codec.regs[9] | 0x01, 0);
    test_dma_byte = value;
    ad1848_poll(&codec);
    test_dma_byte = DMA_NODATA;

    return codec.out_l;
}

/* The two reserved playback formats (I8 bits 7-5 = 100 and 111) play 8-bit
   samples: the card plays a sine of 8-bit data as loud with them as in the
   8-bit format. */
static void
interwave_formats(void)
{
    put_back();
    set_mode(2);
    wr(6, 0x00, 0);
    wr(7, 0x00, 0);
    CHECK(play_byte(0x0b, 0xc0) == 0x4000);
    CHECK(play_byte(0x8b, 0xa0) == 0x2000);
    CHECK(play_byte(0xeb, 0x90) == 0x1000);
    CHECK(codec.out_r == 0x1000);
    wr(9, 0x00, 0);
    put_back();
}

/* What the board has on the codec's AUX1 input: on the card the synthesizer. */
static double test_aux1[2];

static void
test_aux1_in(UNUSED(void *priv), double *l, double *r)
{
    *l = test_aux1[0];
    *r = test_aux1[1];
}

/* One sample recorded by DMA (16 bits, on a 16-bit channel), with the ADC's
   two sides on the sources given and the AUX1 gain registers as given. */
static void
record_sample(const uint8_t left, const uint8_t right, const uint8_t aux1_gain)
{
    wr(0, left, 0);
    wr(1, right, 0);
    wr(2, aux1_gain, 0);
    wr(3, aux1_gain, 0);
    wr(9, codec.regs[9] | 0x02, 0);
    test_dma_count = 0;
    memset(test_dma_got, 0x00, sizeof(test_dma_got));
    ad1848_input_poll(&codec);
    wr(9, codec.regs[9] & ~0x02, 0);
}

/* How far a recorded number is from the card's, in dB. */
static double
off_card(const int16_t got, const double card)
{
    return (got > 0) ? fabs(20.0 * log10((double) got / card)) : 99.0;
}

/* The ADC's sources on the card, which has its synthesizer on AUX1. The
   synthesizer played a sine with a voice in the middle, an amplitude of
   6320 on the left and 5920 on the right, the DAC one of 6270: these are
   their amplitudes in the recordings. */
static void
interwave_recording(void)
{
    put_back();
    set_mode(2);
    /* playback and recording each on a 16-bit channel of its own */
    ad1848_setdma(&codec, 6);
    ad1848_setdma2(&codec, 7);
    wr(8, 0x5b, 1);
    wr(28, 0x50, 1);
    wr(9, 0x00, 1);
    ad1848_write(0, 0x00, &codec);

    /* a board that has nothing to say records the host's inputs alone */
    test_aux1[0] = 6320.0;
    test_aux1[1] = 5920.0;
    record_sample(0xc0, 0xc0, 0x08);
    CHECK(test_dma_count == 2);
    CHECK((test_dma_got[0] == 0) && (test_dma_got[1] == 0));

    codec.aux1_in = test_aux1_in;

    /* the mixer's output has AUX1 after its gain (I2/I3) */
    record_sample(0xc0, 0xc0, 0x08);
    CHECK(test_dma_count == 2);
    CHECK(off_card((int16_t) test_dma_got[0], 6236.0) < 0.3);
    CHECK(off_card((int16_t) test_dma_got[1], 5966.0) < 0.3);
    record_sample(0xc0, 0xc0, 0x00);
    CHECK(off_card((int16_t) test_dma_got[0], 24711.0) < 0.3);
    record_sample(0xc0, 0xc0, 0x10);
    CHECK(off_card((int16_t) test_dma_got[0], 1546.0) < 0.3);
    record_sample(0xc0, 0xc0, 0x1f);
    CHECK(off_card((int16_t) test_dma_got[0], 116.0) < 0.3);
    record_sample(0xc0, 0xc0, 0x88);
    CHECK((test_dma_got[0] == 0) && (test_dma_got[1] == 0));

    /* AUX1 itself is ahead of that gain and its mute */
    record_sample(0x40, 0x40, 0x08);
    CHECK(off_card((int16_t) test_dma_got[0], 6257.0) < 0.3);
    record_sample(0x40, 0x40, 0x00);
    CHECK(off_card((int16_t) test_dma_got[0], 6258.0) < 0.3);
    record_sample(0x40, 0x40, 0x10);
    CHECK(off_card((int16_t) test_dma_got[0], 6258.0) < 0.3);
    record_sample(0x40, 0x40, 0x88);
    CHECK(off_card((int16_t) test_dma_got[0], 6258.0) < 0.3);

    /* each side has its own source; the line input is the host's */
    record_sample(0xc0, 0x00, 0x08);
    CHECK(off_card((int16_t) test_dma_got[0], 6236.0) < 0.3);
    CHECK(test_dma_got[1] == 0);
    record_sample(0x00, 0x40, 0x08);
    CHECK(test_dma_got[0] == 0);
    CHECK(off_card((int16_t) test_dma_got[1], 5965.0) < 0.3);

    /* the ADC's gain: 1.5 dB a code, and the limit of its 16 bits */
    record_sample(0xc1, 0xc1, 0x08);
    CHECK(off_card((int16_t) test_dma_got[0], 6236.0 * pow(10.0, 1.48 / 20.0)) < 0.3);
    record_sample(0xc4, 0xc4, 0x08);
    CHECK(off_card((int16_t) test_dma_got[0], 6236.0 * pow(10.0, 6.03 / 20.0)) < 0.3);
    record_sample(0xc8, 0xc8, 0x08);
    CHECK(off_card((int16_t) test_dma_got[0], 6236.0 * pow(10.0, 12.11 / 20.0)) < 0.3);
    record_sample(0xcf, 0xcf, 0x08);
    CHECK((int16_t) test_dma_got[0] == 32767);
    test_aux1[0] = test_aux1[1] = -6320.0;
    record_sample(0xcf, 0xcf, 0x08);
    CHECK((int16_t) test_dma_got[0] == -32768);
    test_aux1[0] = 6320.0;
    test_aux1[1] = 5920.0;

    /* the output attenuation (I25/I27, mode 3) is after the mixer's output */
    set_mode(3);
    wr(25, 0x9f, 0);
    wr(27, 0x9f, 0);
    record_sample(0xc0, 0xc0, 0x08);
    CHECK(off_card((int16_t) test_dma_got[0], 6236.0) < 0.3);
    wr(25, 0x00, 0);
    wr(27, 0x00, 0);
    set_mode(2);

    /* the DAC is in the mixer's output, after its attenuation (I6/I7), and
       not on AUX1: the card's levels against the sine's own are -0.08 dB,
       and -12.16 dB with I6/I7 = 08h */
    wr(6, 0x00, 0);
    wr(7, 0x00, 0);
    CHECK(play_byte(0x5b, 0x3100) == 0x3100);
    wr(28, 0x50, 1);
    ad1848_write(0, 0x00, &codec);
    record_sample(0xc0, 0xc0, 0x88);
    CHECK(off_card((int16_t) test_dma_got[0], 12544.0 * pow(10.0, -0.08 / 20.0)) < 0.3);
    record_sample(0xc0, 0xc0, 0x08);
    CHECK(off_card((int16_t) test_dma_got[0], 12544.0 + 6236.0) < 0.3);
    record_sample(0x40, 0x40, 0x88);
    CHECK(off_card((int16_t) test_dma_got[0], 6258.0) < 0.3);
    wr(6, 0x08, 0);
    wr(7, 0x08, 0);
    (void) play_byte(0x5b, 0x3100);
    record_sample(0xc0, 0xc0, 0x88);
    CHECK(off_card((int16_t) test_dma_got[0], 12544.0 * pow(10.0, -12.16 / 20.0)) < 0.3);
    wr(6, 0x80, 0);
    wr(7, 0x80, 0);
    (void) play_byte(0x5b, 0x3100);
    record_sample(0xc0, 0xc0, 0x88);
    CHECK(test_dma_got[0] == 0);

    /* a mono recording is the left side */
    wr(28, 0x40, 1);
    ad1848_write(0, 0x00, &codec);
    test_aux1[0] = 8067.0;
    test_aux1[1] = 0.0;
    record_sample(0x40, 0x40, 0x08);
    CHECK(test_dma_count == 1);
    CHECK((int16_t) test_dma_got[0] == 8067);
    test_aux1[0] = 0.0;
    test_aux1[1] = 8237.0;
    record_sample(0x40, 0x40, 0x08);
    CHECK(test_dma_count == 1);
    CHECK(test_dma_got[0] == 0);

    wr(9, 0x00, 0);
    codec.aux1_in = NULL;
    ad1848_setdma(&codec, 0);
    ad1848_setdma2(&codec, 0);
    put_back();
}

/* How many samples are played (or recorded) before the interrupt bit of the
   status register comes: 0 if it has not come after 400. */
static int
samples_to_irq(const int rec)
{
    for (int n = 1; n <= 400; n++) {
        if (rec)
            ad1848_input_poll(&codec);
        else
            ad1848_poll(&codec);
        if (ad1848_read(2, &codec) & 0x01)
            return n;
    }

    return 0;
}

/* Playback or recording of 8-bit mono samples with the counters loaded (I14/I15
   and I30/I31), in the mode and with I17 as given: the samples to the first
   interrupt and from there to the next. */
static void
count_run(const int mode, const int i17, const int i16, const int i9, const int play_count, const int rec_count, int *first, int *next)
{
    set_mode(3);
    wr(17, (i17 < 0) ? 0x02 : i17, 0);
    wr(16, (i16 < 0) ? 0x81 : i16, 0);
    set_mode(mode);
    wr(10, 0x00, 0);
    wr(8, 0x00, 1);
    wr(9, i9 & 0xfc, 1);
    if (mode > 1)
        wr(28, 0x00, 1);
    ad1848_write(0, 0x00, &codec);
    wr(15, play_count, 0);
    wr(14, 0, 0);
    if (mode > 1) {
        wr(31, rec_count, 0);
        wr(30, 0, 0);
    }
    ad1848_write(2, 0x00, &codec);
    wr(9, i9, 0);
    test_dma_byte = 0x80;
    *first        = samples_to_irq(i9 & 0x02);
    ad1848_write(2, 0x00, &codec);
    *next         = samples_to_irq(i9 & 0x02);
    test_dma_byte = DMA_NODATA;
    wr(9, i9 & 0xfc, 0);
    ad1848_write(2, 0x00, &codec);
}

/* The sample counters and their interrupt, as timed on the card (where the
   playback counter's first interrupt comes 16 samples early, for the FIFO that
   DMA fills at the start: not here). */
static void
interwave_counters(void)
{
    int first;
    int next;

    put_back();

    /* playback: a count of N is N + 1 samples, in every mode; in mode 3 only
       with I17 bit 6, and not with I16 bit 4 */
    count_run(2, -1, -1, 0x05, 99, 0, &first, &next);
    CHECK((first == 100) && (next == 100));
    count_run(1, -1, -1, 0x05, 99, 0, &first, &next);
    CHECK((first == 100) && (next == 100));
    count_run(3, 0x02, -1, 0x05, 99, 0, &first, &next);
    CHECK((first == 0) && (next == 0));
    count_run(3, 0x82, -1, 0x05, 99, 0, &first, &next);
    CHECK((first == 0) && (next == 0));
    count_run(3, 0x42, -1, 0x05, 99, 0, &first, &next);
    CHECK((first == 100) && (next == 100));
    count_run(3, 0xc2, -1, 0x05, 99, 0, &first, &next);
    CHECK((first == 100) && (next == 100));
    count_run(3, 0x42, 0x91, 0x05, 99, 0, &first, &next);
    CHECK((first == 0) && (next == 0));
    count_run(3, 0x42, 0xa1, 0x05, 99, 0, &first, &next);
    CHECK((first == 100) && (next == 100));
    /* I17 bit 6 set in mode 3 does not matter in mode 2, nor does I16 bit 4 */
    count_run(2, 0xc2, 0x91, 0x05, 99, 0, &first, &next);
    CHECK((first == 100) && (next == 100));

    /* recording: I14/I15 in mode 1; I30/I31 in modes 2 and 3 with one DMA
       channel (I9 bit 2) or two; in mode 3 only with I17 bit 7 */
    count_run(1, -1, -1, 0x06, 49, 149, &first, &next);
    CHECK((first == 50) && (next == 50));
    count_run(2, -1, -1, 0x06, 49, 149, &first, &next);
    CHECK((first == 150) && (next == 150));
    count_run(2, -1, -1, 0x02, 49, 149, &first, &next);
    CHECK((first == 150) && (next == 150));
    count_run(3, 0x02, -1, 0x06, 49, 149, &first, &next);
    CHECK((first == 0) && (next == 0));
    count_run(3, 0x42, -1, 0x02, 49, 149, &first, &next);
    CHECK((first == 0) && (next == 0));
    count_run(3, 0x82, -1, 0x06, 49, 149, &first, &next);
    CHECK((first == 150) && (next == 150));
    count_run(3, 0x82, -1, 0x02, 49, 149, &first, &next);
    CHECK((first == 150) && (next == 150));

    /* The interrupt: the status bit, I24 bit 4 and the IRQ line with I10 bit
       1. Reads clear nothing; I24 written with bit 4 clear, or a write to the
       status register, clears all three; I10 bit 1 cleared takes the line
       down and leaves the rest. */
    for (int how = 0; how < 6; how++) {
        set_mode(2);
        wr(10, 0x02, 0);
        wr(8, 0x00, 1);
        wr(9, 0x04, 1);
        ad1848_write(0, 0x00, &codec);
        wr(15, 3, 0);
        wr(14, 0, 0);
        ad1848_write(2, 0x00, &codec);
        test_irq_line = 0;
        wr(9, 0x05, 0);
        test_dma_byte = 0x80;
        for (int n = 0; n < 4; n++)
            ad1848_poll(&codec);
        test_dma_byte = DMA_NODATA;
        CHECK((ad1848_read(2, &codec) & 0x01) && (rd(24, 0) == 0x10) && test_irq_line);
        switch (how) {
            case 0: /* a status read and an I24 read were just made */
                CHECK((ad1848_read(2, &codec) & 0x01) && (rd(24, 0) == 0x10) && test_irq_line);
                break;
            case 1:
                wr(24, 0xef, 0);
                CHECK(!(ad1848_read(2, &codec) & 0x01) && (rd(24, 0) == 0x00) && !test_irq_line);
                break;
            case 2: /* bit 5 is the record counter's */
                wr(24, 0xdf, 0);
                CHECK((ad1848_read(2, &codec) & 0x01) && (rd(24, 0) == 0x10) && test_irq_line);
                break;
            case 3:
                ad1848_write(2, 0x00, &codec);
                CHECK(!(ad1848_read(2, &codec) & 0x01) && (rd(24, 0) == 0x00) && !test_irq_line);
                break;
            case 4:
                wr(10, 0x00, 0);
                CHECK((ad1848_read(2, &codec) & 0x01) && (rd(24, 0) == 0x10) && !test_irq_line);
                wr(10, 0x02, 0);
                CHECK(test_irq_line);
                break;
            default: /* playback disabled */
                wr(9, 0x04, 0);
                CHECK((ad1848_read(2, &codec) & 0x01) && (rd(24, 0) == 0x10) && test_irq_line);
                break;
        }
        wr(9, 0x04, 0);
        wr(10, 0x00, 0);
        ad1848_write(2, 0x00, &codec);
    }
    put_back();
}

static pc_timer_t test_idle_timer;

/* Runs the timers for the given time. */
static void
run_us(const double us)
{
    const uint64_t end = tsc + (uint64_t) (us * (double) (TIMER_USEC >> 32));

    while (timer_target <= end) {
        tsc = timer_target;
        timer_process();
    }
    tsc = end;
}

/* The microseconds from the codec timer's enable (I16 bit 6) with the count
   given to its interrupt (I24 bit 6), looked for every microsecond. */
static int
timer_irq_us(const int count, const int crystal)
{
    int us = 0;

    set_mode(2);
    wr(8, crystal, 1);
    wr(16, 0x00, 0);
    wr(24, 0x00, 0);
    wr(20, count & 0xff, 0);
    wr(21, count >> 8, 0);
    wr(16, 0x40, 0);
    while (!(rd(24, 0) & 0x40) && (us < 50000)) {
        run_us(1.0);
        us++;
    }
    wr(16, 0x00, 0);
    wr(24, 0x00, 0);
    wr(8, 0x00, 1);

    return us;
}

/* The samples DMA playback takes in 100 ms. */
static int
samples_in_100ms(void)
{
    test_dma_reads = 0;
    run_us(100000.0);

    return test_dma_reads;
}

/* What else runs in time on the card: index bit 5, the timer's unit and the
   variable frequency of mode 3. */
static void
interwave_timing(void)
{
    put_back();

    /* Index bit 5 (transfer request disable): DMA stands from the interrupt
       to the write to the status register. Without the bit it goes on. */
    for (int trd = 0; trd < 2; trd++) {
        set_mode(2);
        wr(8, 0x00, 1);
        wr(9, 0x04, 1);
        wr(10, 0x02, 0);
        wr(15, 3, 0);
        wr(14, 0, 0);
        ad1848_write(2, 0x00, &codec);
        wr(9, 0x05, 0);
        ad1848_write(0, trd ? 0x2b : 0x0b, &codec);
        test_dma_byte  = 0x80;
        test_dma_reads = 0;
        for (int n = 0; n < 4; n++)
            ad1848_poll(&codec);
        CHECK((test_dma_reads == 4) && (ad1848_read(2, &codec) & 0x01));
        for (int n = 0; n < 10; n++)
            ad1848_poll(&codec);
        CHECK(test_dma_reads == (trd ? 4 : 14));
        ad1848_write(2, 0x00, &codec);
        test_dma_reads = 0;
        for (int n = 0; n < 3; n++)
            ad1848_poll(&codec);
        CHECK(test_dma_reads == 3);
        test_dma_byte = DMA_NODATA;
        wr(9, 0x04, 0);
        wr(10, 0x00, 0);
        ad1848_write(2, 0x00, &codec);
    }

    /* The timer: a count of N is N + 1 units of 9.928 us with the 24.576 MHz
       crystal (244 of its periods) and of 9.915 us with the 16.9344 MHz one.
       The card: 9.93 ms and 9.92 ms for a count of 999. */
    CHECK(abs(timer_irq_us(999, 0) - 9928) <= 2);
    CHECK(abs(timer_irq_us(999, 1) - 9915) <= 2);
    CHECK(abs(timer_irq_us(99, 0) - 993) <= 2);
    CHECK(abs(timer_irq_us(9, 0) - 99) <= 2);

    /* Recording at 8 kHz with a count of 149: the first interrupt 149.03 to
       149.18 periods after the enable on the card (18,629 to 18,648 us),
       the next ones 150 periods apart (18,752 us). */
    set_mode(2);
    wr(8, 0x00, 1);
    wr(28, 0x00, 1);
    wr(9, 0x04, 1);
    wr(31, 149, 0);
    wr(30, 0, 0);
    ad1848_write(2, 0x00, &codec);
    wr(9, 0x06, 0);
    for (int n = 0; n < 2; n++) {
        int us = 0;

        while (!(ad1848_read(2, &codec) & 0x01) && (us < 40000)) {
            run_us(5.0);
            us += 5;
        }
        ad1848_write(2, 0x00, &codec);
        if (n == 0)
            CHECK((us >= 18625) && (us <= 18655));
        else
            CHECK((us >= 18745) && (us <= 18760));
    }
    wr(9, 0x04, 0);
    ad1848_write(2, 0x00, &codec);

    /* The variable frequency (mode 3, I17 bit 2): the crystal over 16 x (48 +
       I29), from the write on, with no write to I8 needed. The card plays at
       it within 0.15 %. With the bit clear I29 does nothing. */
    set_mode(3);
    wr(17, 0x02, 0);
    wr(8, 0x00, 1); /* 8 kHz */
    wr(9, 0x04, 1);
    wr(15, 0xff, 0);
    wr(14, 0xff, 0);
    test_dma_byte = 0x80;
    wr(9, 0x05, 0);
    CHECK(abs(samples_in_100ms() - 800) <= 2);
    wr(29, 0x00, 0);
    CHECK(abs(samples_in_100ms() - 800) <= 2);
    wr(17, 0x06, 0); /* 24.576 MHz / (16 x 48) = 32 kHz */
    CHECK(abs(samples_in_100ms() - 3200) <= 8);
    wr(29, 0x30, 0); /* 16 kHz */
    CHECK(abs(samples_in_100ms() - 1600) <= 4);
    wr(29, 0xff, 0); /* 5069 Hz */
    CHECK(abs(samples_in_100ms() - 507) <= 2);
    wr(17, 0x02, 0);
    CHECK(abs(samples_in_100ms() - 800) <= 2);
    test_dma_byte = DMA_NODATA;
    wr(9, 0x04, 0);
    ad1848_write(2, 0x00, &codec);
    put_back();
}

int
main(void)
{
    /* 100 timer units to the microsecond */
    TIMER_USEC = 100ULL << 32;
    timer_init();
    /* the timer list wants a second timer behind the one that runs out */
    timer_add(&test_idle_timer, NULL, NULL, 0);
    timer_on_auto(&test_idle_timer, 3600000000.0);

    ad1848_init(&codec, AD1848_TYPE_INTERWAVE);

    interwave_registers();
    interwave_modes();
    interwave_filter();
    interwave_formats();
    interwave_recording();
    interwave_counters();
    interwave_timing();

    printf("%u checks, %u failures\n", checks, failures);

    return failures ? 1 : 0;
}
