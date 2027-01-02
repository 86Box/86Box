/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The Gravis UltraSound's voices: they are set up through the
 *          card's ports and what the card plays is checked, also
 *          against the words the GF1 sends to its DAC
 *          (snd_gus_gf1_vectors.h).
 *
 *          The rest of the emulator is stubbed: only the timers are
 *          real. The Linux linker drops what the test does not reach
 *          with --gc-sections, the Windows linker wants it all.
 *
 * Authors: Andreas Zdziarstek (https://github.com/gmcn42)
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#include "../../src/sound/snd_gus.c"

#include "snd_gus_gf1_vectors.h"

#define TEST_BASE 0x240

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

uint64_t tsc;
vga_window_t vga_window;
int      other_ide_present;
int      sound_pos_global;
double   low_fir_ad1848_coef[SB16_NCoef];

const device_t gameport_201_device     = { 0 };
const device_t gameport_pnp_1io_device = { 0 };
const device_t ide_isa_sec_device      = { 0 };
const device_t ide_qua_pnp_device      = { 0 };

static gus_t *gus;
static void (*test_get_buffer)(int32_t *buffer, uint16_t len, void *priv);
static void *test_get_buffer_priv;
static int   test_clock;
static int   test_frames;
static int   test_samples;

static uint64_t test_frame_time;
static uint64_t test_source_time;
static int32_t  test_out[2];
/* the left side of the source's samples, when a test wants them all */
static int32_t *test_capture;
static int      test_capture_size;
static int      test_captured;
static double   test_rate_min = 1e9;
static double   test_rate_max;

/* What the card needs to come up and to play. */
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

int
device_get_config_int(const char *name)
{
    /* 1 MB of DRAM */
    return !strcmp(name, "gus_ram") ? 4 : 0;
}

int
device_get_config_hex16(UNUSED(const char *name))
{
    return TEST_BASE;
}

void *
log_open(UNUSED(const char *dev_name))
{
    return NULL;
}

/* The ports the card has its general purpose registers at. */
static uint16_t test_gp_ports[2];
static int      test_gp_count;

void
io_sethandler(uint16_t base, UNUSED(uint16_t size),
              uint8_t (*inb)(uint16_t port, void *priv),
              UNUSED(uint16_t (*inw)(uint16_t port, void *priv)),
              UNUSED(uint32_t (*inl)(uint16_t port, void *priv)),
              UNUSED(void (*outb)(uint16_t port, uint8_t val, void *priv)),
              UNUSED(void (*outw)(uint16_t port, uint16_t val, void *priv)),
              UNUSED(void (*outl)(uint16_t port, uint32_t val, void *priv)),
              UNUSED(void *priv))
{
    if ((inb == gus_gp_read) && (test_gp_count < 2))
        test_gp_ports[test_gp_count++] = base;
}

void
io_removehandler(uint16_t base, UNUSED(uint16_t size),
                 uint8_t (*inb)(uint16_t port, void *priv),
                 UNUSED(uint16_t (*inw)(uint16_t port, void *priv)),
                 UNUSED(uint32_t (*inl)(uint16_t port, void *priv)),
                 UNUSED(void (*outb)(uint16_t port, uint8_t val, void *priv)),
                 UNUSED(void (*outw)(uint16_t port, uint16_t val, void *priv)),
                 UNUSED(void (*outl)(uint16_t port, uint32_t val, void *priv)),
                 UNUSED(void *priv))
{
    if (inb != gus_gp_read)
        return;
    if ((test_gp_count == 2) && (test_gp_ports[0] == base))
        test_gp_ports[0] = test_gp_ports[1];
    else if (!test_gp_count || (test_gp_ports[test_gp_count - 1] != base))
        abort();
    test_gp_count--;
}

void *
gameport_add(UNUSED(const device_t *gameport_type))
{
    return NULL;
}

void
gameport_remap(UNUSED(void *priv), UNUSED(uint16_t address))
{
}

/* The InterWave's line out switch (2x0 bit 1) goes on to the codec. */
void
ad1848_update_cd_vol(UNUSED(ad1848_t *ad1848))
{
}

/* The lines the board gives its codec. */
static int test_codec_irq;

void
ad1848_setirq(UNUSED(ad1848_t *ad1848), int irq)
{
    test_codec_irq = irq;
}

void
ad1848_setdma(UNUSED(ad1848_t *ad1848), UNUSED(int dma))
{
}

void
ad1848_setdma2(UNUSED(ad1848_t *ad1848), UNUSED(int dma))
{
}

/* The NMIs the card asked for. */
static int test_nmis;

void
nmi_raise(void)
{
    test_nmis++;
}

/* The IRQ lines, a bit each. */
static uint16_t test_irq_lines;

void
picint_common(uint16_t num, UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    if (set)
        test_irq_lines |= num;
    else
        test_irq_lines &= ~num;
}

/* The MIDI transmitter of midi.c without its timer: midi_byte_out() lets the
   time of one byte pass. */
static midi_tx_t *test_midi_tx;
static uint8_t    test_midi_wire[32];
static int        test_midi_sent;

void
midi_tx_init(midi_tx_t *tx, UNUSED(uint8_t *fifo), unsigned int size, void (*complete)(void *), void *priv)
{
    tx->size     = size;
    tx->count    = 0;
    tx->complete = complete;
    tx->priv     = priv;
    test_midi_tx = tx;
}

void
midi_tx_reset(midi_tx_t *tx)
{
    tx->count = 0;
}

void
midi_tx_write(midi_tx_t *tx, uint8_t val)
{
    if (tx->count < tx->size)
        tx->data[tx->count++] = val;
}

/* The DMA controller: the bytes a transfer hands the card, as words on a
   16-bit channel. */
static const uint8_t *test_dma_data;
static int            test_dma_len;
static int            test_dma_pos;
static int            test_dma_wide;

int
dma_channel_read(UNUSED(int channel))
{
    int val;

    if (test_dma_pos >= test_dma_len)
        return DMA_NODATA;
    val = test_dma_data[test_dma_pos++];
    if (test_dma_wide)
        val |= test_dma_data[test_dma_pos++] << 8;
    if (test_dma_pos >= test_dma_len)
        val |= DMA_OVER;

    return val;
}

/* DMA from the card: the words the PC got, and how many it wants. */
static uint16_t test_dma_got[16];
static int      test_dma_got_count;
static int      test_dma_want;

int
dma_channel_write(UNUSED(int channel), uint16_t val)
{
    if (test_dma_got_count >= test_dma_want)
        return DMA_NODATA;
    if (test_dma_got_count < 16)
        test_dma_got[test_dma_got_count] = val;
    test_dma_got_count++;

    return (test_dma_got_count >= test_dma_want) ? DMA_OVER : 0;
}

static void
midi_byte_out(void)
{
    midi_tx_t *tx = test_midi_tx;

    if (!tx->count)
        return;
    if (test_midi_sent < (int) sizeof(test_midi_wire))
        test_midi_wire[test_midi_sent++] = tx->data[0];
    tx->count--;
    memmove(tx->data, &tx->data[1], tx->count);
    tx->complete(tx->priv);
}

void
sound_set_cd_audio_filter(UNUSED(void (*filter)(int channel, double *buffer, void *priv)), UNUSED(void *priv))
{
}

void *
sound_source_add_stream(UNUSED(uint8_t stream), void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv),
                        void *priv)
{
    test_get_buffer      = get_buffer;
    test_get_buffer_priv = priv;
    return &test_clock;
}

const int *
sound_source_get_pos_ptr(UNUSED(void *src))
{
    return &test_clock;
}

void
sound_source_set_label(UNUSED(void *src), UNUSED(const char *what))
{
}

void
sound_source_set_rate(UNUSED(void *src), double rate)
{
    if (rate < test_rate_min)
        test_rate_min = rate;
    if (rate > test_rate_max)
        test_rate_max = rate;
}

int
sound_source_get_rate(UNUSED(void *src))
{
    return 44100;
}

int
sound_stream_rate(UNUSED(const uint8_t src))
{
    return 44100;
}

uint64_t
sound_source_phase_delay(UNUSED(void *src), UNUSED(pc_timer_t *timer), uint64_t latch)
{
    return latch;
}

void *
sound_line_monitor_add(UNUSED(void (*gain)(void *priv, double *l, double *r)), UNUSED(void *priv))
{
    return NULL;
}

void
sound_in_add_split_handler(UNUSED(void (*put_split)(int16_t *host, int16_t *line, int len, void *priv)),
                           UNUSED(void *priv))
{
}

void
sound_in_start_input(void)
{
}

/* What a GUS classic that only plays never calls. */
// clang-format off
void ad1848_filter_channel(void *priv, int channel, double *out_l, double *out_r) { /* 0 dB */ }
void ad1848_init(ad1848_t *ad1848, uint8_t type) { abort(); }
void ad1848_line_gain(void *priv, double *l, double *r) { abort(); }
uint8_t ad1848_read(uint16_t addr, void *priv) { abort(); }
void ad1848_set_cd_audio_channel(void *priv, int channel) { abort(); }
void ad1848_set_source(ad1848_t *ad1848, void *src) { abort(); }
void ad1848_speed_changed(ad1848_t *ad1848) { abort(); }
void ad1848_update(ad1848_t *ad1848) { abort(); }
void ad1848_write(uint16_t addr, uint8_t val, void *priv) { abort(); }
void *device_add(const device_t *dev) { abort(); }
void dma_set_drq(int channel, int set) { abort(); }
void ess_calc_input_gains(void) { abort(); }
void ess_filter_cd_audio(int channel, double *buffer, void *priv) { abort(); }
void ess_mixer_reset(sb_t *ess) { abort(); }
void ess_put_buffer(int16_t *host, int16_t *line, int len, void *priv) { abort(); }
void ess_rsk_reset(void *priv) { abort(); }
uint8_t fm_driver_get_cs(int chip_id, fm_drv_t *drv) { abort(); }
void i2c_eeprom_close(void *dev_handle) { abort(); }
void *i2c_eeprom_init(void *i2c, uint8_t addr, uint8_t *data, uint32_t size, uint8_t writable) { abort(); }
void i2c_gpio_close(void *dev_handle) { abort(); }
void *i2c_gpio_get_bus(void *dev_handle) { abort(); }
uint8_t i2c_gpio_get_scl(void *dev_handle) { abort(); }
uint8_t i2c_gpio_get_sda(void *dev_handle) { abort(); }
void *i2c_gpio_init(char *bus_name) { abort(); }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { abort(); }
uint32_t ide_boards_quaternary(const device_t *dev) { abort(); }
void ide_handlers(uint8_t board, int set) { abort(); }
void ide_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv) { abort(); }
void ide_set_base_addr(int board, int base, uint16_t port) { abort(); }
void ide_set_irq(int board, int irq) { abort(); }
void *isapnp_add_card(uint8_t *rom, uint16_t rom_size, void (*config_changed)(uint8_t ld, isapnp_device_config_t *config, void *priv), void (*csn_changed)(uint8_t csn, void *priv), uint8_t (*read_vendor_reg)(uint8_t ld, uint8_t reg, void *priv), void (*write_vendor_reg)(uint8_t ld, uint8_t reg, uint8_t val, void *priv), void *priv) { abort(); }
void log_close(void *priv) { abort(); }
void midi_in_handler(int set, void (*msg)(void *priv, uint8_t *msg, uint32_t len), int (*sysex)(void *priv, uint8_t *buffer, uint32_t len, int abort), int (*remain)(void *priv), void *priv) { abort(); }
void mpu401_init(mpu_t *mpu, uint16_t addr, int irq, int mode, int receive_input) { abort(); }
FILE *rom_fopen(const char *fn, char *mode) { abort(); }
int rom_present(const char *fn) { abort(); }
void sb_dsp_init(sb_dsp_t *dsp, int type, int subtype, void *parent) { abort(); }
void sb_dsp_input_msg(void *priv, uint8_t *msg, uint32_t len) { abort(); }
int sb_dsp_input_remain(void *priv) { abort(); }
int sb_dsp_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int stop) { abort(); }
void sb_dsp_setaddr(sb_dsp_t *dsp, uint16_t addr) { abort(); }
void sb_dsp_setdma16_8(sb_dsp_t *dsp, int dma) { abort(); }
void sb_dsp_setdma16_supported(sb_dsp_t *dsp, int supported) { abort(); }
void sb_dsp_setdma8(sb_dsp_t *dsp, int dma) { abort(); }
void sb_dsp_setirq(sb_dsp_t *dsp, int irq) { abort(); }
void sb_dsp_set_mpu(sb_dsp_t *dsp, mpu_t *src_mpu) { abort(); }
void sb_dsp_set_real_opl(sb_dsp_t *dsp, uint8_t has_real_opl) { abort(); }
void sb_get_buffer_ess(int32_t *buffer, uint16_t len, void *priv) { abort(); }
void sb_get_music_buffer_ess(int32_t *buffer, uint16_t len, void *priv) { abort(); }
int sound_backend_input_get_rate(void) { abort(); }
void sound_line_monitor_remove(void *mon) { abort(); }
void sound_source_remove(void *src) { abort(); }
// clang-format on

/* The card through its ports, the way a program uses it. */
static void
port_out(const uint16_t port, const uint8_t val)
{
    gus_write(TEST_BASE + port - 0x200, val, gus);
}

/* A word, as the InterWave's port block takes it. */
static void
port_outw(const uint16_t port, const uint16_t val)
{
    gus_iw_writew(TEST_BASE + port - 0x200, val, gus);
}

static uint8_t
port_in(const uint16_t port)
{
    return gus_read(TEST_BASE + port - 0x200, gus);
}

static void
voice(const int v)
{
    port_out(0x302, v);
}

static uint8_t
rd8(const uint8_t reg)
{
    port_out(0x303, reg | 0x80);
    return port_in(0x305);
}

static uint16_t
rd16(const uint8_t reg)
{
    port_out(0x303, reg | 0x80);
    return port_in(0x304) | (port_in(0x305) << 8);
}

/* Where the selected voice stands: its address with the 9-bit fraction. */
static uint32_t
position(void)
{
    return ((uint32_t) (rd16(0x0a) & 0x1fff) << 16) | rd16(0x0b);
}

/* The selected voice's 12-bit volume. */
static int
volume(void)
{
    return rd16(0x09) >> 4;
}

static void
reg8(const uint8_t reg, const uint8_t val)
{
    port_out(0x303, reg);
    port_out(0x305, val);
}

static void
reg16(const uint8_t reg, const uint16_t val)
{
    port_out(0x303, reg);
    port_out(0x304, val & 0xff);
    port_out(0x305, val >> 8);
}

/* A 20-bit address with a 9-bit fraction into a pair of address registers. */
static void
address(const uint8_t reg_high, const uint32_t addr, const uint16_t frac)
{
    reg16(reg_high, (addr >> 7) & 0x1fff);
    reg16(reg_high + 1, ((addr & 0x7f) << 9) | (frac & 0x1ff));
}

static void
poke(const uint32_t addr, const uint8_t val)
{
    reg16(0x43, addr & 0xffff);
    reg8(0x44, (addr >> 16) & 0x0f);
    port_out(0x307, val);
}

/* A frame of the GF1. The source takes its samples at 44.1 kHz of the same
   emulated time, a block of one each: one a frame at up to 14 voices, more
   when the frames get longer. */
static void
count_frame(void *priv)
{
    const uint64_t period = (uint64_t) ((double) TIMER_USEC * (1000000.0 / 44100.0));
    const uint64_t now    = (gus->samp_timer.ts_integer << 32) | gus->samp_timer.ts_frac;

    if (test_frames > 0)
        test_source_time += now - test_frame_time;
    test_frame_time = now;

    gus_poll_wave(priv);
    test_frames++;

    while (test_source_time >= period) {
        int32_t buffer[2] = { 0, 0 };

        test_source_time -= period;
        test_clock = 1;
        test_get_buffer(buffer, 1, test_get_buffer_priv);
        test_clock  = 0;
        test_out[0] = buffer[0];
        test_out[1] = buffer[1];
        if (test_captured < test_capture_size)
            test_capture[test_captured++] = buffer[0];
        test_samples++;
    }
}

static void
run_frames(const int n)
{
    const int target = test_frames + n;

    while (test_frames != target) {
        tsc = timer_target;
        timer_process();
    }
}

/* The sample the card is playing now, as the mixer gets it: the source has it
   half the length of its filter later. */
static void
playing(int32_t *l, int32_t *r)
{
    run_frames(SOUND_RESAMPLE_TAPS);
    *l = test_out[0];
    *r = test_out[1];
}

static void
card_reset(void)
{
    reg8(0x4c, 0x00);
    run_frames(2);
    reg8(0x4c, 0x01);
    run_frames(2);
    reg8(0x0e, 0xc0 | 13);
    for (int v = 0; v < 32; v++) {
        voice(v);
        reg8(0x00, 0x03);
        reg8(0x0d, 0x03);
        reg16(0x09, 0);
        reg16(0x01, 0);
        address(0x02, 0, 0);
        address(0x04, 0xfffff, 0x1e0);
        address(0x0a, 0, 0);
    }
    /* DAC on */
    reg8(0x4c, 0x03);
    run_frames(2);
}

/* Tells the test's card, a classic one, to be an InterWave: its 4 MB are the
   chip's first memory bank, and the DRAM configuration (52h) names that, as
   the card's set-up program would. */
static void
card_is_interwave(void)
{
    gus->type            = GUS_INTERWAVE;
    gus->iw_bank_mask[0] = gus->gus_end_ram - 1;
    reg16(0x52, 0x000a);
}

/* What the card plays on the left for a voice that loops over one sample
   value, at full volume and panned all the way to the left. */
static int32_t
level_of(const int wide, const uint16_t sample, const uint16_t rate)
{
    const uint32_t ram = 0x1000;
    /* a 16-bit voice counts in words */
    const uint32_t start = (wide ? (ram / 2) : ram) + 2;
    int32_t        l;
    int32_t        r;

    for (int i = 0; i < 16; i++) {
        if (wide) {
            /* low byte first */
            poke(ram + (2 * i), sample & 0xff);
            poke(ram + (2 * i) + 1, sample >> 8);
        } else
            poke(ram + i, sample & 0xff);
    }

    voice(0);
    address(0x02, start, 0);
    address(0x04, start + 8, 0);
    address(0x0a, start, 0);
    reg16(0x01, rate);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    reg8(0x0d, 0x03);
    reg8(0x00, wide ? 0x0c : 0x08);
    run_frames(3);
    playing(&l, &r);
    reg8(0x00, 0x03);
    run_frames(1);

    return l;
}

/* A 16-bit sample with a low byte of 0 is the 8-bit sample of its high byte. */
static void
wide_as_narrow(void)
{
    static const uint8_t high[] = { 0x00, 0x01, 0x40, 0x7f, 0x80, 0x81, 0xc0, 0xff };

    for (unsigned int i = 0; i < (sizeof(high) / sizeof(high[0])); i++) {
        const int32_t narrow = level_of(0, high[i], 0x400);

        CHECK(level_of(1, high[i] << 8, 0x400) == narrow);
        CHECK(narrow || !high[i]);
    }
}

/* The low byte of a 16-bit sample counts: a quarter of a high byte's step
   more is louder, at one sample a frame and between samples. */
static void
low_byte_counts(void)
{
    static const uint16_t rates[] = { 0x400, 0x200 };

    for (unsigned int i = 0; i < (sizeof(rates) / sizeof(rates[0])); i++) {
        int32_t last = level_of(1, 0x4000, rates[i]);

        for (uint16_t sample = 0x4040; sample <= 0x4100; sample += 0x40) {
            const int32_t now = level_of(1, sample, rates[i]);

            CHECK(now > last);
            last = now;
        }

        last = level_of(1, 0xbf00, rates[i]);
        for (uint16_t sample = 0xbf40; sample <= 0xc000; sample += 0x40) {
            const int32_t now = level_of(1, sample, rates[i]);

            CHECK(now > last);
            last = now;
        }
    }
    CHECK(level_of(1, 0x4100, 0x400) == level_of(0, 0x41, 0x400));
}

static void
voices(const int n)
{
    reg8(0x0e, 0xc0 | (n - 1));
}

/* Eight different samples, one a frame: at 14 voices the source gets every
   frame as the GF1 made it, in their order. */
static int
frames_as_made(void)
{
    static const uint8_t samples[8] = { 0x10, 0x30, 0x7f, 0x00, 0x80, 0xc0, 0xff, 0x40 };
    const uint32_t       ram        = 0x2000;
    int32_t              level[8];
    int32_t              out[16];
    int                  ok = 0;

    for (int i = 0; i < 8; i++)
        level[i] = level_of(0, samples[i], 0x400);
    /* a loop goes from the sample after its start to its end */
    for (int i = 0; i < 8; i++)
        poke(ram + 1 + i, samples[i]);

    voice(0);
    address(0x02, ram, 0);
    address(0x04, ram + 8, 0);
    address(0x0a, ram + 1, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    reg8(0x0d, 0x03);
    reg8(0x00, 0x08);
    run_frames(SOUND_RESAMPLE_TAPS + 8);
    for (int i = 0; i < 16; i++) {
        run_frames(1);
        out[i] = test_out[0];
    }
    reg8(0x00, 0x03);
    run_frames(1);

    for (int first = 0; (first < 8) && !ok; first++) {
        ok = 1;
        for (int i = 0; i < 16; i++) {
            if (out[i] != level[(first + i) % 8])
                ok = 0;
        }
    }
    return ok;
}

/* More than 14 voices make the GF1's frames longer. The source stays at
   44.1 kHz all the same, a steady voice stays as loud through any change of
   the voice count, and after a silence at 14 voices the source is back on
   the frames themselves. */
static void
more_voices(void)
{
    static const int counts[] = { 20, 14, 32, 17, 15, 28, 14, 31, 30, 29, 32, 14 };
    const int32_t    level    = level_of(0, 0x40, 0x400);
    int32_t          low;
    int32_t          high;
    int32_t          l;
    int32_t          r;

    CHECK(frames_as_made());

    /* a voice on one sample value, left running */
    for (int i = 0; i < 16; i++)
        poke(0x1000 + i, 0x40);
    voice(0);
    address(0x02, 0x1002, 0);
    address(0x04, 0x100a, 0);
    address(0x0a, 0x1002, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    reg8(0x0d, 0x03);
    reg8(0x00, 0x08);
    playing(&l, &r);
    CHECK(l == level);

    low = high = l;
    for (int pass = 0; pass < 4; pass++) {
        for (unsigned int i = 0; i < (sizeof(counts) / sizeof(counts[0])); i++) {
            voices(counts[i]);
            /* also changes that follow each other within a few frames */
            for (int f = 0; f < ((pass & 1) ? 3 : 150); f++) {
                run_frames(1);
                if (test_out[0] < low)
                    low = test_out[0];
                if (test_out[0] > high)
                    high = test_out[0];
            }
        }
    }
    CHECK((level - low) <= 1);
    CHECK((high - level) <= 1);

    for (int n = 15; n <= 32; n++) {
        voices(n);
        playing(&l, &r);
        CHECK((l >= (level - 1)) && (l <= (level + 1)));
    }
    CHECK(test_rate_min == 44100.0);
    CHECK(test_rate_max == 44100.0);

    reg8(0x00, 0x03);
    voices(14);
    run_frames(2 * SOUND_RESAMPLE_TAPS);
    CHECK(frames_as_made());
}

/* One voice that stands on a pair of samples (its rate is 0): the sample
   between the two, at every kind of volume and pan position, is the word
   the GF1 sends to its DAC. */
static void
single_voices(void)
{
    const int count = sizeof(gus_gf1_voice_vectors) / sizeof(gus_gf1_voice_vectors[0]);

    card_reset();
    voice(10);
    for (int i = 0; i < count; i++) {
        const gus_gf1_voice_vector_t *vec  = &gus_gf1_voice_vectors[i];
        const uint32_t                addr = 0x1000 + (4 * i);
        int32_t                       l;
        int32_t                       r;

        if (vec->wide) {
            /* low byte first; the voice counts in words */
            poke(addr, vec->s0 & 0xff);
            poke(addr + 1, vec->s0 >> 8);
            poke(addr + 2, vec->s1 & 0xff);
            poke(addr + 3, vec->s1 >> 8);
            address(0x0a, addr / 2, vec->frac);
        } else {
            poke(addr, vec->s0);
            poke(addr + 1, vec->s1);
            address(0x0a, addr, vec->frac);
        }
        reg16(0x09, vec->vol << 4);
        reg8(0x0c, vec->pan);
        reg8(0x00, vec->wide ? 0x04 : 0x00);
        run_frames(2);
        playing(&l, &r);
        CHECK(l == vec->l);
        CHECK(r == vec->r);
        if ((l != vec->l || r != vec->r) && failures <= 20)
            fprintf(stderr, "   voice vector %d: %d %d, the chip %d %d\n", i, l, r, vec->l, vec->r);
    }
}

/* Fourteen voices at once: the sum, and where it stops at 16 bits. */
static void
mixes(void)
{
    const int count = sizeof(gus_gf1_mix_vectors) / sizeof(gus_gf1_mix_vectors[0]);

    card_reset();
    for (int v = 0; v < 14; v++) {
        poke(0x8000 + (4 * v), gus_gf1_mix_samples[v]);
        poke(0x8001 + (4 * v), gus_gf1_mix_samples[v]);
        voice(v);
        address(0x0a, 0x8000 + (4 * v), 0);
        reg8(0x00, 0x00);
    }
    for (int i = 0; i < count; i++) {
        const gus_gf1_mix_vector_t *vec = &gus_gf1_mix_vectors[i];
        int32_t                     l;
        int32_t                     r;

        for (int v = 0; v < 14; v++) {
            voice(v);
            reg16(0x09, vec->vol[v] << 4);
            reg8(0x0c, vec->pan[v]);
        }
        run_frames(2);
        playing(&l, &r);
        CHECK(l == vec->l);
        CHECK(r == vec->r);
        if ((l != vec->l || r != vec->r) && failures <= 20)
            fprintf(stderr, "   mix vector %d: %d %d, the chip %d %d\n", i, l, r, vec->l, vec->r);
    }
}

/* Where one-shot voices and their ramps come to rest: a step that would
   pass the end is not taken, one that lands on it is. The values are what a
   real UltraSound (board 3.7) and gf1.v read back. */
static void
rest_positions(void)
{
    static const struct {
        uint8_t  ctrl;
        uint16_t freq;
        uint32_t start;
        uint32_t end;
        uint16_t end_frac;
        uint32_t cur;
        uint16_t cur_frac;
        uint8_t  rctrl;
        uint8_t  rate;
        uint8_t  rstart;
        uint8_t  rend;
        uint16_t vol;
        uint8_t  ctrl_at_rest;
        uint32_t addr_at_rest;
        uint16_t frac_at_rest;
        uint8_t  rctrl_at_rest;
        uint16_t vol_at_rest;
    } v[] = {
        // clang-format off
        { 0x00, 0x0400, 0x10, 0x30, 0x000, 0x11, 0x000, 0x00, 0x05, 0x20, 0x28, 0x201, 0x01, 0x30, 0x000, 0x01, 0x27e },
        { 0x00, 0x0200, 0x10, 0x30, 0x000, 0x11, 0x000, 0x00, 0x3f, 0x20, 0x28, 0x201, 0x01, 0x30, 0x000, 0x01, 0x27f },
        { 0x00, 0x0600, 0x10, 0x30, 0x000, 0x11, 0x000, 0x00, 0x01, 0x20, 0x22, 0x201, 0x01, 0x2f, 0x000, 0x01, 0x220 },
        { 0x00, 0x07fe, 0x10, 0x30, 0x000, 0x11, 0x080, 0x00, 0x11, 0x20, 0x28, 0x205, 0x01, 0x2f, 0x071, 0x01, 0x27c },
        { 0x00, 0x1234, 0x10, 0x30, 0x000, 0x11, 0x000, 0x40, 0x05, 0x20, 0x28, 0x27f, 0x01, 0x2c, 0x09c, 0x41, 0x202 },
        { 0x00, 0x0666, 0x10, 0x30, 0x100, 0x11, 0x003, 0x40, 0x3f, 0x20, 0x28, 0x27f, 0x01, 0x2f, 0x0cc, 0x41, 0x201 },
        { 0x00, 0x0400, 0x10, 0x30, 0x1fe, 0x12, 0x000, 0x40, 0x11, 0x20, 0x28, 0x27b, 0x01, 0x30, 0x000, 0x41, 0x204 },
        { 0x00, 0x0802, 0x10, 0x31, 0x000, 0x11, 0x000, 0x00, 0x45, 0x20, 0x22, 0x201, 0x01, 0x2f, 0x00f, 0x01, 0x21f },
        { 0x40, 0x0400, 0x10, 0x30, 0x000, 0x2f, 0x000, 0x40, 0x45, 0x20, 0x22, 0x21f, 0x41, 0x10, 0x000, 0x41, 0x201 },
        { 0x40, 0x0600, 0x10, 0x30, 0x000, 0x2f, 0x000, 0x00, 0x10, 0x20, 0x28, 0x200, 0x41, 0x11, 0x000, 0x01, 0x280 },
        { 0x40, 0x1234, 0x10, 0x30, 0x000, 0x2f, 0x100, 0x40, 0x10, 0x20, 0x28, 0x280, 0x41, 0x14, 0x064, 0x41, 0x200 },
        { 0x40, 0x0666, 0x11, 0x30, 0x000, 0x2f, 0x1fe, 0x00, 0x07, 0x20, 0x21, 0x20f, 0x41, 0x11, 0x135, 0x01, 0x20f },
        { 0x04, 0x0600, 0x10, 0x30, 0x000, 0x11, 0x000, 0x40, 0x07, 0x20, 0x21, 0x201, 0x05, 0x2f, 0x000, 0x41, 0x201 },
        /* at 33 samples a frame the voice still goes forwards */
        { 0x00, 0x8400, 0x100, 0x8000, 0x000, 0x100, 0x000, 0x00, 0x05, 0x20, 0x28, 0x201, 0x01, 0x7ff9, 0x000, 0x01, 0x27e },
        // clang-format on
    };
    const int count = sizeof(v) / sizeof(v[0]);

    card_reset();
    for (int i = 0; i < count; i++) {
        voice(i);
        address(0x02, v[i].start, 0);
        address(0x04, v[i].end, v[i].end_frac);
        address(0x0a, v[i].cur, v[i].cur_frac);
        reg16(0x01, v[i].freq);
        reg8(0x07, v[i].rstart);
        reg8(0x08, v[i].rend);
        reg16(0x09, v[i].vol << 4);
        reg8(0x06, v[i].rate);
    }
    for (int i = 0; i < count; i++) {
        voice(i);
        reg8(0x00, v[i].ctrl);
        reg8(0x0d, v[i].rctrl);
    }
    run_frames(1200);
    for (int i = 0; i < count; i++) {
        voice(i);
        CHECK(rd8(0x00) == v[i].ctrl_at_rest);
        CHECK(position() == ((v[i].addr_at_rest << 9) | v[i].frac_at_rest));
        CHECK(rd8(0x0d) == v[i].rctrl_at_rest);
        CHECK(volume() == v[i].vol_at_rest);
        if (failures && failures <= 20)
            fprintf(stderr, "   voice %d rests at %02x %08x %02x %03x\n", i, rd8(0x00), position(), rd8(0x0d), volume());
    }

    /* A step past the bottom of the address range or of the volume wraps
       around and ends nothing. */
    card_reset();
    voice(0);
    address(0x04, 0x40, 0);
    address(0x0a, 0x03, 0);
    reg16(0x01, 0x400);
    reg8(0x07, 0x00);
    reg8(0x08, 0x10);
    reg16(0x09, 0x013 << 4);
    reg8(0x06, 5);
    reg8(0x00, 0x40);
    reg8(0x0d, 0x40);
    run_frames(100);
    CHECK(rd8(0x00) == 0x40);
    CHECK((position() >> 9) == (0xfffff - 96));
    CHECK(rd8(0x0d) == 0x40);
    CHECK(volume() == ((0x013 - 500) & 0xfff));
    reg8(0x00, 0x03);
    reg8(0x0d, 0x03);
}

/* A looping voice is on its end and never on its start (backwards: the other
   way round); a bidirectional one touches both. */
static void
loop_ends(void)
{
    static const uint8_t modes[3] = { 0x08, 0x48, 0x18 };

    for (int m = 0; m < 3; m++) {
        int seen[5] = { 0, 0, 0, 0, 0 };
        int other   = 0;

        card_reset();
        voice(0);
        address(0x02, 0x10, 0);
        address(0x04, 0x14, 0);
        address(0x0a, 0x12, 0);
        reg16(0x01, 0x400);
        reg8(0x00, modes[m]);
        for (int f = 0; f < 64; f++) {
            const uint32_t pos = position();

            run_frames(1);
            if (((pos >> 9) >= 0x10) && ((pos >> 9) <= 0x14) && !(pos & 0x1ff))
                seen[(pos >> 9) - 0x10]++;
            else
                other++;
        }
        CHECK(!other);
        CHECK(seen[1] && seen[2] && seen[3]);
        if (m == 0)
            CHECK(!seen[0] && (seen[4] == 16));
        else if (m == 1)
            CHECK((seen[0] == 16) && !seen[4]);
        else
            CHECK((seen[0] == 8) && (seen[4] == 8));
        reg8(0x00, 0x03);
    }
}

/* A ramp adds its whole increment on one frame in 8 (rate 1) or 64 (rate 2),
   and voice n is n frames ahead of voice 0. */
static void
ramp_steps(void)
{
    static const int other[2] = { 5, 13 };

    for (int rate = 1; rate <= 2; rate++) {
        const int every   = 1 << (3 * rate);
        int       last[2] = { 0x100, 0x100 };
        int       at[2]   = { -1, -1 };
        int       wrong   = 0;

        card_reset();
        for (int i = 0; i < 2; i++) {
            voice(i ? other[rate - 1] : 0);
            reg8(0x07, 0x10);
            reg8(0x08, 0xf0);
            reg16(0x09, 0x100 << 4);
            reg8(0x06, (rate << 6) | 5);
            reg8(0x0d, 0x00);
        }
        for (int f = 0; f < (4 * every); f++) {
            run_frames(1);
            for (int i = 0; i < 2; i++) {
                int now;

                voice(i ? other[rate - 1] : 0);
                now = volume();
                if (now != last[i]) {
                    if ((now != (last[i] + 5)) || ((at[i] >= 0) && ((f - at[i]) != every)))
                        wrong++;
                    at[i] = f;
                }
                last[i] = now;
            }
        }
        CHECK(!wrong);
        CHECK((at[0] >= 0) && (at[1] >= 0));
        CHECK((((at[0] - at[1]) % every) + every) % every == (other[rate - 1] % every));
    }
}

/* A stopped voice plays the sample it stands on, and its volume and pan
   position still act. A one-shot voice holds the sample it came to rest on. */
static void
stopped_voices(void)
{
    static const uint8_t samples[5] = { 0x10, 0x20, 0x30, 0x50, 0x70 };
    const int32_t        level      = level_of(0, 0x40, 0x400);
    const int32_t        last       = level_of(0, samples[4], 0x400);
    int32_t              l;
    int32_t              r;

    card_reset();
    for (int i = 0; i < 16; i++)
        poke(0x1000 + i, 0x40);
    voice(3);
    address(0x0a, 0x1004, 0);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    playing(&l, &r);
    CHECK(rd8(0x00) & 1);
    CHECK(l == level);
    CHECK(r == 0);

    reg16(0x09, 0xeff0);
    playing(&l, &r);
    CHECK((l > 0) && (l < level));
    reg16(0x09, 0xfff0);
    reg8(0x0c, 15);
    playing(&l, &r);
    CHECK(l == 0);
    CHECK(r == level);

    /* at volume 0 a negative sample still leaves -1 on each side */
    poke(0x1004, 0xc0);
    reg16(0x09, 0);
    reg8(0x0c, 7);
    playing(&l, &r);
    CHECK(l == -1);
    CHECK(r == -1);

    card_reset();
    for (int i = 0; i < 5; i++)
        poke(0x1000 + i, samples[i]);
    voice(3);
    address(0x02, 0x1000, 0);
    address(0x04, 0x1004, 0);
    address(0x0a, 0x1000, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    reg8(0x00, 0x00);
    playing(&l, &r);
    CHECK(rd8(0x00) & 1);
    CHECK(l == last);
    reg16(0x09, 0);
}

/* The output's low-cut: a level that a stopped voice holds fades away, taking
   it away shows as a step the other way, and a tone passes as it is. */
static void
output_lowcut(void)
{
    const int32_t level = level_of(0, 0x40, 0x400);
    int32_t       l;
    int32_t       r;
    int32_t       low;
    int32_t       high;

    card_reset();
    run_frames(4 * SOUND_RESAMPLE_TAPS);
    gus->dac_direct = 0;

    for (int i = 0; i < 16; i++)
        poke(0x1000 + i, 0x40);
    voice(3);
    address(0x0a, 0x1004, 0);
    reg8(0x0c, 0);
    reg16(0x09, 0xfff0);
    playing(&l, &r);
    CHECK((l > ((level * 8) / 10)) && (l <= level));
    run_frames(4410);
    CHECK((l = test_out[0]) < (level / 100));
    CHECK(l >= 0);
    run_frames(3 * 4410);
    CHECK(test_out[0] == 0);

    reg16(0x09, 0);
    playing(&l, &r);
    CHECK((l < -((level * 8) / 10)) && (l >= -level));
    run_frames(4 * 4410);
    CHECK(test_out[0] == 0);

    /* a square wave of 689 Hz */
    for (int i = 0; i < 64; i++)
        poke(0x2000 + i, (i < 32) ? 0x40 : 0xc0);
    address(0x02, 0x2000, 0);
    address(0x04, 0x2040, 0);
    address(0x0a, 0x2001, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0xfff0);
    reg8(0x00, 0x08);
    run_frames(4410);
    low = high = 0;
    for (int f = 0; f < 128; f++) {
        run_frames(1);
        if (test_out[0] < low)
            low = test_out[0];
        if (test_out[0] > high)
            high = test_out[0];
    }
    /* its flat parts tilt by a twentieth, which adds to the edges */
    CHECK(((high - low) >= (2 * level)) && ((high - low) < ((2 * level * 105) / 100)));

    reg16(0x09, 0);
    reg8(0x00, 0x03);
    run_frames(4 * 4410);
    gus->dac_direct = 1;
}

/* The level of the component at hz in what the source got, under a Hann
   window. */
static double
component(const int32_t *x, const int n, const double hz)
{
    double re  = 0.0;
    double im  = 0.0;
    double sum = 0.0;

    for (int i = 0; i < n; i++) {
        const double w = 0.5 - (0.5 * cos((2.0 * M_PI * (double) i) / (double) (n - 1)));

        re += w * (double) x[i] * cos((2.0 * M_PI * hz * (double) i) / 44100.0);
        im -= w * (double) x[i] * sin((2.0 * M_PI * hz * (double) i) / 44100.0);
        sum += w;
    }
    return (2.0 * sqrt((re * re) + (im * im))) / sum;
}

/* A sine of 64 samples a period on voice 0, at a number of them a frame;
   the source's samples of a tenth of a second go to out. */
static void
sine_at(const int step, int32_t *out, const int n)
{
    for (int i = 0; i < 66; i++)
        poke(0x3000 + i, (uint8_t) lrint(100.0 * sin((2.0 * M_PI * (double) i) / 64.0)));
    voice(0);
    address(0x02, 0x3000, 0);
    address(0x04, 0x3040, 0);
    address(0x0a, 0x3000, 0);
    reg16(0x01, step * 0x400);
    reg8(0x0c, 0);
    reg16(0x09, 0xfff0);
    reg8(0x00, 0x08);
    run_frames(2000);
    test_capture      = out;
    test_capture_size = n;
    test_captured     = 0;
    while (test_captured < n)
        run_frames(16);
    test_capture_size = 0;
    reg16(0x09, 0);
    reg8(0x00, 0x03);
}

/* What the card puts out behind its DAC: each word held for its frame,
   through a low-pass that stays where it is. The figures are a real
   UltraSound's (board 3.7). */
static void
card_output(void)
{
    enum { N = 4410 };
    static int32_t x[N];
    double         low;
    double         high;
    double         tone;
    double         image;

    card_reset();
    run_frames(4 * SOUND_RESAMPLE_TAPS);
    gus->dac_direct = 0;

    /* 14 voices: 689 Hz comes out at the DAC's level (a sine of 100 in the
       upper byte, at full volume on one side, is 25,550), 5.5 kHz is 1.0 dB
       under it: 0.2 dB for the held word, 0.8 dB for the low-pass. */
    sine_at(1, x, N);
    low = component(x, N, 44100.0 / 64.0);
    CHECK((low > (25550.0 * 0.98)) && (low < (25550.0 * 1.01)));
    sine_at(8, x, N);
    high = component(x, N, 44100.0 / 8.0);
    CHECK((20.0 * log10(high / low)) < -0.8);
    CHECK((20.0 * log10(high / low)) > -1.2);

    /* 32 voices: a 1.2 kHz tone has its image at 18.1 kHz, 29 dB under it */
    voices(32);
    sine_at(4, x, N);
    tone  = component(x, N, (617400.0 / 32.0) * (4.0 / 64.0));
    image = component(x, N, (617400.0 / 32.0) * (60.0 / 64.0));
    CHECK((20.0 * log10(image / tone)) < -27.5);
    CHECK((20.0 * log10(image / tone)) > -30.5);
    if (failures && failures <= 20)
        fprintf(stderr, "   card output: 689 Hz %.1f, 5.5 kHz %+.2f dB, image %+.2f dB\n", low, 20.0 * log10(high / low), 20.0 * log10(image / tone));

    /* the DAC's words without the card's output: no image */
    gus->dac_direct = 1;
    sine_at(4, x, N);
    tone  = component(x, N, (617400.0 / 32.0) * (4.0 / 64.0));
    image = component(x, N, (617400.0 / 32.0) * (60.0 / 64.0));
    CHECK((20.0 * log10(image / tone)) < -45.0);

    voices(14);
    run_frames(4 * SOUND_RESAMPLE_TAPS);
}

static uint8_t
peek(const uint32_t addr)
{
    reg16(0x43, addr & 0xffff);
    reg8(0x44, (addr >> 16) & 0x0f);

    return port_in(0x307);
}

/* A global register, read at 3x5. */
static uint8_t
global8(const uint8_t reg)
{
    port_out(0x303, reg);

    return port_in(0x305);
}

/* Lets that many microseconds pass. */
static void
run_us(const uint32_t us)
{
    const uint64_t end = tsc + ((uint64_t) us * (TIMER_USEC >> 32));

    while (timer_target <= end) {
        tsc = timer_target;
        timer_process();
    }
    tsc = end;
}

/* Waits until a timer of 86Box has just been served. */
static void
after_tick(const pc_timer_t *timer)
{
    const uint32_t next = timer->ts_integer;

    while (tsc <= next) {
        tsc = timer_target;
        timer_process();
    }
}

static void
timer_start(const uint8_t val)
{
    port_out(0x208, 0x04);
    port_out(0x209, val);
}

/* The timers, as a real UltraSound (board 3.7) runs them: count in 46h (80 us
   a count) and 47h (320 us), IRQ enable in 45h (bits 2 and 3), start in 2x9
   (bits 0 and 1), IRQ in 2x6 (bits 2 and 3), status in 2x8. A count of F0h
   is 16 counts: the IRQ comes 1,200 to 1,280 us after the start. */
static void
timers(void)
{
    card_reset();
    timer_start(0x80);
    timer_start(0x00);

    /* a timer runs from its start bit, not from its count */
    reg8(0x45, 0x04);
    reg8(0x46, 0xf0);
    run_us(3000);
    CHECK(!(port_in(0x206) & 0x04));
    timer_start(0x01);
    run_us(1190);
    CHECK(!(port_in(0x206) & 0x04));
    run_us(100);
    CHECK((port_in(0x206) & 0x0c) == 0x04);
    CHECK(port_in(0x208) == 0xc4);

    /* 2x9 = 80h takes the status bits away, not the IRQ, and the timer runs on */
    timer_start(0x80);
    CHECK((port_in(0x206) & 0x0c) == 0x04);
    CHECK(port_in(0x208) == 0x04);
    reg8(0x45, 0x00);
    CHECK(!(port_in(0x206) & 0x0c));
    CHECK(port_in(0x208) == 0x00);
    reg8(0x45, 0x04);
    run_us(1290);
    CHECK((port_in(0x206) & 0x0c) == 0x04);
    CHECK(port_in(0x208) == 0xc4);

    /* stopped, it stays quiet, and it starts over when it is started again */
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    reg8(0x45, 0x04);
    run_us(3000);
    CHECK(!(port_in(0x206) & 0x04));
    CHECK(port_in(0x208) == 0x00);
    timer_start(0x01);
    run_us(1190);
    CHECK(!(port_in(0x206) & 0x04));
    run_us(100);
    CHECK((port_in(0x206) & 0x0c) == 0x04);

    /* a count written less than a tick before the start is not in the timer
       yet: the old one (80h, 128 counts) runs first */
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    reg8(0x45, 0x04);
    reg8(0x46, 0x80);
    run_us(1000);
    after_tick(&gus->timer_1);
    reg8(0x46, 0xf0);
    timer_start(0x01);
    run_us(10100);
    CHECK(!(port_in(0x206) & 0x04));
    run_us(200);
    CHECK((port_in(0x206) & 0x0c) == 0x04);
    /* a tick later it is */
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    reg8(0x45, 0x04);
    reg8(0x46, 0x80);
    run_us(1000);
    after_tick(&gus->timer_1);
    reg8(0x46, 0xf0);
    run_us(90);
    timer_start(0x01);
    run_us(1290);
    CHECK((port_in(0x206) & 0x0c) == 0x04);

    /* without the enable in 45h there is no IRQ, only the status */
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    timer_start(0x01);
    run_us(1290);
    CHECK(!(port_in(0x206) & 0x0c));
    CHECK(port_in(0x208) == 0xc0);
    timer_start(0x80);
    CHECK(port_in(0x208) == 0x00);

    /* masked in 2x9 (bit 6), the IRQ is there and the status is not */
    timer_start(0x00);
    reg8(0x45, 0x04);
    timer_start(0x41);
    run_us(1290);
    CHECK((port_in(0x206) & 0x0c) == 0x04);
    CHECK(port_in(0x208) == 0x04);

    /* timer 2: FCh is 4 counts of 320 us */
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    reg8(0x45, 0x08);
    reg8(0x47, 0xfc);
    run_us(3000);
    CHECK(!(port_in(0x206) & 0x08));
    timer_start(0x02);
    run_us(950);
    CHECK(!(port_in(0x206) & 0x08));
    run_us(340);
    CHECK((port_in(0x206) & 0x0c) == 0x08);
    CHECK(port_in(0x208) == 0xa2);

    /* The GF1 divides its 9.8784 MHz by 790 for timer 1 (gf1.v, and a real
       UltraSound): 256 counts are 20,473 us, not 20,480. */
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    reg8(0x45, 0x04);
    reg8(0x46, 0x00);
    run_us(1000);
    after_tick(&gus->timer_1);
    timer_start(0x01);
    run_us(20470);
    CHECK(!(port_in(0x206) & 0x04));
    run_us(6);
    CHECK((port_in(0x206) & 0x0c) == 0x04);

    /* The InterWave's timers count 79.37 and 317.5 us, as a real UltraSound
       PnP's do: 256 counts are 20,317 and 81,270 us (20,473 and 81,892 on a
       GF1). The test's card is a classic one, told to be an InterWave for
       these checks; its output is left alone meanwhile (the codec behind an
       InterWave is not in the test). */
    timer_set_callback(&gus->samp_timer, gus_poll_wave);
    card_is_interwave();
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    reg8(0x45, 0x0c);
    reg8(0x46, 0x00);
    reg8(0x47, 0x00);
    run_us(1000);
    after_tick(&gus->timer_1);
    timer_start(0x01);
    run_us(20200);
    CHECK(!(port_in(0x206) & 0x04));
    run_us(200);
    CHECK((port_in(0x206) & 0x0c) == 0x04);
    timer_start(0x00);
    after_tick(&gus->timer_2);
    timer_start(0x02);
    run_us(81100);
    CHECK(!(port_in(0x206) & 0x08));
    run_us(300);
    CHECK((port_in(0x206) & 0x08) == 0x08);
    gus->type = GUS_CLASSIC;
    timer_set_callback(&gus->samp_timer, count_frame);

    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    run_us(1000);
}

/* A GF1 that is reset or has its DAC enable off (4Ch bits 0 and 1) leaves the
   word its DAC got last standing, as a real UltraSound (board 3.7) does: its
   output goes on from the level it was at. */
static void
dac_holds(void)
{
    const int32_t level = level_of(0, 0x40, 0x400);
    int32_t       l;
    int32_t       r;

    card_reset();
    for (int i = 0; i < 16; i++)
        poke(0x1000 + i, 0x40);
    voice(3);
    address(0x0a, 0x1004, 0);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    playing(&l, &r);
    CHECK(l == level);

    /* DAC enable off, then the reset as well */
    reg8(0x4c, 0x01);
    playing(&l, &r);
    CHECK(l == level);
    CHECK(r == 0);
    reg8(0x4c, 0x00);
    playing(&l, &r);
    CHECK(l == level);
    /* what is written meanwhile shows once the GF1 runs again */
    reg8(0x4c, 0x01);
    voice(3);
    reg16(0x09, 0);
    playing(&l, &r);
    CHECK(l == level);
    reg8(0x4c, 0x03);
    playing(&l, &r);
    CHECK(l == 0);
}

/* The microseconds from the start of a one-shot voice of 400 samples at one
   sample a frame to its wave IRQ in 2x6, or 0 if there is none in 14 ms. */
static int
one_shot_us(const uint8_t count, const int v)
{
    int us = 0;

    card_reset();
    reg8(0x0e, count);
    run_us(2000);
    voice(v);
    reg8(0x00, 0x03);
    address(0x02, 0x1000, 0);
    address(0x04, 0x1000 + 400, 0);
    address(0x0a, 0x1000, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0);
    reg8(0x0d, 0x03);
    reg8(0x00, 0x20);
    while (!(port_in(0x206) & 0x20) && (us < 14000)) {
        run_us(10);
        us += 10;
    }
    voice(v);
    reg8(0x00, 0x03);
    rd8(0x0f);

    return (us < 14000) ? us : 0;
}

/* Fewer than 14 voices written to 0Eh, as a real UltraSound (board 3.7) takes
   it: the GF1 works on the voices written and its frame has 16 periods of the
   9.8784 MHz clock for each, so the card gets faster (the manuals give 14 as
   the least, and the UltraSound PnP does keep the frame of 14). With one
   voice the frame is that of three, with two that of four. The times are the
   card's, from the start of a one-shot voice of 400 samples to its IRQ. */
static void
fewer_voices(void)
{
    static const struct {
        uint8_t count;
        int     us;
    } frames[] = {
        { 0xcd, 9108 }, /* 14 voices: 22.69 us a frame */
        { 0xcc, 8457 },
        { 0xcb, 7818 },
        { 0xca, 7165 },
        { 0xc9, 6506 },
        { 0xc8, 5859 },
        { 0xc7, 5213 },
        { 0xc6, 4559 },
        { 0xc5, 3908 }, /* six voices: 9.74 us a frame, 102.9 kHz */
        { 0xc4, 3276 },
        { 0xc3, 2625 },
        { 0xc2, 1974 }, /* three voices: 4.92 us */
        { 0xc1, 2625 }, /* two voices: as four */
        { 0xc0, 1970 }, /* one voice: as three */
        { 0xce, 9758 }, /* 15 voices */
        /* the other bits of the register do not count */
        { 0x05, 3910 },
        { 0x45, 3926 },
        { 0x85, 3928 },
        { 0x00, 1972 }
    };

    for (unsigned i = 0; i < (sizeof(frames) / sizeof(frames[0])); i++) {
        const int us = one_shot_us(frames[i].count, 0);

        CHECK(abs(us - frames[i].us) <= ((frames[i].us / 100) + 10));
    }

    /* the voices that run: as many as written, from one on */
    CHECK(one_shot_us(0xc5, 5) != 0);
    CHECK(one_shot_us(0xc5, 6) == 0);
    CHECK(one_shot_us(0xc5, 13) == 0);
    CHECK(one_shot_us(0xc0, 1) == 0);
    CHECK(one_shot_us(0xc1, 1) != 0);
    CHECK(one_shot_us(0xc1, 2) == 0);
    CHECK(one_shot_us(0xc2, 2) != 0);
    CHECK(one_shot_us(0xc2, 3) == 0);
    CHECK(one_shot_us(0xc3, 3) != 0);
    CHECK(one_shot_us(0xc3, 4) == 0);
    CHECK(one_shot_us(0xcd, 13) != 0);
    CHECK(one_shot_us(0xcd, 14) == 0);

    /* the register reads its five bits back (E5h on the card) */
    reg8(0x0e, 0x85);
    CHECK(rd8(0x0e) == 0xe5);
    card_reset();
}

/* A voice on 20 samples at one sample a frame, with its wave IRQ enabled. */
static void
irq_voice(const int v, const uint8_t ctrl, const uint32_t at)
{
    voice(v);
    reg8(0x00, 0x03);
    address(0x02, 0x100, 0);
    address(0x04, 0x114, 0);
    address(0x0a, at, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0);
    reg8(0x0d, 0x03);
    reg8(0x00, ctrl);
}

/* The voice IRQ, as a real UltraSound (board 3.7) raises it: 2x6 bit 5 (wave)
   and bit 6 (ramp), and 8Fh, which names the voice (bits 0 to 4), has bit 7
   clear for a wave IRQ and bit 6 clear for a ramp IRQ, and acknowledges. */
static void
voice_irqs(void)
{
    card_reset();

    /* A one-shot voice: the IRQ comes with the step that would pass the end,
       a frame after the 20 steps to it. The voice stops there. */
    irq_voice(0, 0x20, 0x100);
    run_frames(20);
    CHECK(!(port_in(0x206) & 0x60));
    run_frames(2);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    /* 8Fh names it, and the IRQ is gone at once; the voice still stands at
       its end, and a frame or two later its IRQ is back */
    CHECK(rd8(0x0f) == 0x60);
    CHECK(!(port_in(0x206) & 0x60));
    CHECK(rd8(0x0f) == 0xe0);
    run_frames(1);
    CHECK(!(port_in(0x206) & 0x60));
    run_frames(1);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    voice(0);
    CHECK(rd8(0x00) == 0x21);
    CHECK(rd8(0x0f) == 0x60);
    voice(0);
    reg8(0x00, 0x03);
    rd8(0x0f);
    run_frames(3);
    CHECK(!(port_in(0x206) & 0x60));

    /* A looping voice: after the acknowledge the IRQ is back at the next
       loop end and not before */
    irq_voice(0, 0x28, 0x100);
    run_frames(22);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    CHECK(rd8(0x0f) == 0x60);
    voice(0);
    CHECK(rd8(0x00) == 0x28);
    run_frames(17);
    CHECK(!(port_in(0x206) & 0x60));
    run_frames(5);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    voice(0);
    CHECK(rd8(0x00) == 0xa8);
    reg8(0x00, 0x03);
    rd8(0x0f);
    run_frames(3);

    /* Three voices stand stopped at their end with their IRQs enabled: 8Fh
       names them in turn, in the order of their numbers, whenever it is
       read; right after a read it keeps the number without an IRQ */
    for (int v = 3; v <= 11; v += 4)
        irq_voice(v, 0x23, 0x114);
    run_frames(3);
    for (int i = 0; i < 9; i++) {
        const uint8_t want = 0x60 | (3 + (4 * (i % 3)));

        CHECK((port_in(0x206) & 0x60) == 0x20);
        CHECK(rd8(0x0f) == want);
        CHECK(!(port_in(0x206) & 0x60));
        CHECK(rd8(0x0f) == (want | 0x80));
        run_frames((i & 1) ? 7 : 2);
    }
    /* without their IRQ enables the one that is held is still named, once */
    for (int v = 3; v <= 11; v += 4) {
        voice(v);
        reg8(0x00, 0x03);
    }
    run_frames(3);
    CHECK(rd8(0x0f) == 0x63);
    CHECK(rd8(0x0f) == 0xe3);
    CHECK(!(port_in(0x206) & 0x60));
    run_frames(3);
    CHECK(rd8(0x0f) == 0xe3);

    /* A ramp that stands stopped at its end asks the same way */
    voice(5);
    reg8(0x07, 0x10);
    reg8(0x08, 0x80);
    reg16(0x09, 0x8000);
    reg8(0x06, 0x01);
    reg8(0x0d, 0x23);
    run_frames(2);
    CHECK((port_in(0x206) & 0x60) == 0x40);
    CHECK(rd8(0x0f) == 0xa5);
    CHECK(!(port_in(0x206) & 0x60));
    run_frames(2);
    CHECK((port_in(0x206) & 0x60) == 0x40);
    reg8(0x0d, 0x03);
    CHECK(rd8(0x0f) == 0xa5);
    run_frames(3);
    CHECK(rd8(0x0f) == 0xe5);
    reg16(0x09, 0);
}

/* A frame of the card as an InterWave. The test's output path is left out:
   the codec behind an InterWave is not in the test. */
static void
count_frame_interwave(void *priv)
{
    gus_poll_wave(priv);
    test_frames++;
}

/* The InterWave in its GF1 mode steps its voices and raises their IRQs as the
   GF1 does, and ramps by its increment's share on every frame; the numbers
   are a real UltraSound PnP's. The test's card is a classic one, told to be
   an InterWave for these checks. */
static void
interwave_voices(void)
{
    int seen = 0;

    card_reset();
    timer_set_callback(&gus->samp_timer, count_frame_interwave);
    card_is_interwave();
    /* as after power-on: in its GF1 mode, every voice's mode register at
       its default */
    gus_iw_power_on(gus);

    /* A one-shot voice from 10h at a rate of 1.5: 11.5, 13, and the step to
       14.5 would pass the end at 14h, so it stops on 13h. Backwards from 14h
       it stops on 11h. */
    voice(0);
    address(0x02, 0x10, 0);
    address(0x04, 0x14, 0);
    address(0x0a, 0x10, 0);
    reg16(0x01, 0x600);
    reg16(0x09, 0);
    reg8(0x0d, 0x03);
    reg8(0x00, 0x00);
    run_frames(6);
    CHECK(rd8(0x00) == 0x01);
    CHECK(position() == (0x13 << 9));
    address(0x0a, 0x14, 0);
    reg8(0x00, 0x40);
    run_frames(6);
    CHECK(rd8(0x00) == 0x41);
    CHECK(position() == (0x11 << 9));

    /* A loop at a rate of 1.0 is seen on its end and never on its start. */
    address(0x0a, 0x11, 0);
    reg16(0x01, 0x400);
    reg8(0x00, 0x08);
    for (int i = 0; i < 12; i++) {
        run_frames(1);
        CHECK(((position() >> 9) >= 0x11) && ((position() >> 9) <= 0x14));
        seen |= ((position() >> 9) == 0x14);
    }
    CHECK(seen);
    reg8(0x00, 0x03);

    /* A ramp from 100h to 150h in steps of 3 a frame stops on 14Eh. Its IRQ
       is named by 8Fh, is gone with that read, and is back two frames later
       with the ramp's own pending bit, because the ramp still stands at its
       end. */
    reg8(0x07, 0x10);
    reg8(0x08, 0x15);
    reg16(0x09, 0x100 << 4);
    reg8(0x06, 0x03);
    reg8(0x0d, 0x20);
    run_frames(30);
    CHECK(volume() == 0x14e);
    CHECK((port_in(0x206) & 0x60) == 0x40);
    CHECK(rd8(0x0f) == 0xa0);
    CHECK(!(port_in(0x206) & 0x60));
    run_frames(2);
    CHECK((port_in(0x206) & 0x60) == 0x40);
    CHECK(rd8(0x0d) == 0xa1);
    reg8(0x0d, 0x03);
    rd8(0x0f);
    run_frames(3);
    CHECK(!(port_in(0x206) & 0x60));

    /* A ramp that loops in steps of 5 visits 105h to 150h: its end, and
       not its start. */
    reg16(0x09, 0x100 << 4);
    reg8(0x06, 0x05);
    reg8(0x0d, 0x08);
    run_frames(20);
    seen = 0;
    for (int i = 0; i < 40; i++) {
        run_frames(1);
        CHECK((volume() >= 0x105) && (volume() <= 0x150));
        seen |= (volume() == 0x150);
    }
    CHECK(seen);
    reg8(0x0d, 0x03);

    /* A ramp whose step would leave the volume's range ends like one that
       passes its start or end, where the GF1's runs on from the other end
       of the range. AMD's PLAY.EXE and the module player of Gravis' Windows
       drivers fade a voice out from FC0h to a start of 00h in steps of 63,
       which lands on 0, and wait for the ramp to stop. A real UltraSound
       PnP at rate 7Fh (63 in 8 frames), start 00h and end FFh: down from
       FC0h it stops on 000h, down from 050h on 001h, up from FE0h on FEFh. */
    reg8(0x07, 0x00);
    reg8(0x08, 0xff);
    reg16(0x09, 0xfc0 << 4);
    reg8(0x06, 0x3f);
    reg8(0x0d, 0x40);
    run_frames(70);
    CHECK(rd8(0x0d) == 0x41);
    CHECK(volume() == 0x000);
    reg16(0x09, 0xfc0 << 4);
    reg8(0x06, 0x7f);
    reg8(0x0d, 0x40);
    run_frames(530);
    CHECK(rd8(0x0d) == 0x41);
    CHECK(volume() == 0x000);
    reg16(0x09, 0x050 << 4);
    reg8(0x0d, 0x40);
    run_frames(20);
    CHECK(rd8(0x0d) == 0x41);
    CHECK(volume() == 0x001);
    reg16(0x09, 0xfe0 << 4);
    reg8(0x0d, 0x00);
    run_frames(10);
    CHECK(rd8(0x0d) == 0x01);
    CHECK(volume() == 0xfef);
    reg8(0x07, 0x10);
    reg8(0x08, 0x15);

    /* At rate 1 an increment of 5 is five eighths of a step a frame: 5 after
       8 frames, where the GF1 adds 5 at once on one frame in 8. */
    reg16(0x09, 0x100 << 4);
    reg8(0x06, 0x45);
    reg8(0x0d, 0x00);
    run_frames(4);
    CHECK(volume() == 0x102);
    run_frames(4);
    CHECK(volume() == 0x105);
    reg8(0x0d, 0x03);

    /* Three voices stand stopped at their end with their IRQs enabled: 8Fh
       names them in turn, in the order of their numbers. */
    for (int v = 3; v <= 11; v += 4)
        irq_voice(v, 0x23, 0x114);
    run_frames(3);
    for (int i = 0; i < 6; i++) {
        CHECK((port_in(0x206) & 0x60) == 0x20);
        CHECK(rd8(0x0f) == (0x60 | (3 + (4 * (i % 3)))));
        CHECK(!(port_in(0x206) & 0x60));
        run_frames(2);
    }
    for (int v = 3; v <= 11; v += 4) {
        voice(v);
        reg8(0x00, 0x03);
    }
    rd8(0x0f);
    run_frames(3);
    CHECK(!(port_in(0x206) & 0x60));

    /* In its GF1 mode the InterWave works on the active voices only: with
       14 of them voice 20 does not move. Its mode and upper address
       registers are held at their defaults there. */
    irq_voice(20, 0x00, 0x100);
    run_frames(5);
    CHECK(position() == (0x100 << 9));
    reg8(0x00, 0x03);
    voice(0);
    reg8(0x15, 0x20);
    reg8(0x10, 0x03);
    CHECK(rd8(0x15) == 0x02);
    CHECK(rd8(0x10) == 0x00);

    /* The enhanced mode (19h bit 0) has every voice switched off (15h =
       02h) until its mode register is written: voice 5 stands, with 15h =
       00h it runs. */
    reg8(0x19, 0x01);
    CHECK(rd8(0x15) == 0x02);
    irq_voice(5, 0x00, 0x100);
    run_frames(5);
    CHECK(position() == (0x100 << 9));
    reg8(0x00, 0x03);
    reg8(0x15, 0x00);
    irq_voice(5, 0x00, 0x100);
    run_frames(5);
    CHECK(position() == (0x105 << 9));
    reg8(0x00, 0x03);

    /* The enhanced mode runs at 44.1 kHz whatever the voice count says:
       with 32 active voices a voice of 20 samples has its IRQ after 21
       frames of 22.7 us, not of 51.8 us as in the GF1 mode. */
    reg8(0x0e, 0xc0 | 31);
    irq_voice(5, 0x20, 0x100);
    run_us(430);
    CHECK(!(port_in(0x206) & 0x60));
    run_us(120);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    reg8(0x00, 0x03);
    rd8(0x0f);
    /* the GF1 mode reads what the enhanced mode wrote to 15h, and so does
       the enhanced mode when it is entered again */
    reg8(0x19, 0x00);
    CHECK(rd8(0x15) == 0x00);
    reg8(0x19, 0x01);
    CHECK(rd8(0x15) == 0x00);
    voice(6);
    CHECK(rd8(0x15) == 0x02);
    voice(5);
    reg8(0x19, 0x00);
    /* unless it was written in the GF1 mode: that puts the default back */
    reg8(0x15, 0x20);
    reg8(0x19, 0x01);
    CHECK(rd8(0x15) == 0x02);
    reg8(0x19, 0x00);
    irq_voice(5, 0x20, 0x100);
    run_us(550);
    CHECK(!(port_in(0x206) & 0x60));
    run_us(650);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    reg8(0x00, 0x03);
    rd8(0x0f);
    reg8(0x0e, 0xc0 | 13);

    /* An acknowledge is for the voice that was read from 8Fh, also when
       another voice's IRQ of the other kind is taken before the chip is
       back at that voice: voice 3 loops with its wave IRQ held, voice 0 has
       a ramp that stands at its end with its IRQ enabled. After the read of
       8Fh voice 0's ramp IRQ comes, and voice 3 asks again only at its loop
       end, with its pending bit down until then. */
    card_reset();
    card_is_interwave();
    gus_iw_power_on(gus);
    irq_voice(3, 0x28, 0x100);
    run_frames(22);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    voice(0);
    reg8(0x07, 0x10);
    reg8(0x08, 0x80);
    reg16(0x09, 0x8000);
    reg8(0x06, 0x01);
    reg8(0x0d, 0x23);
    CHECK((rd8(0x0f) & 0x9f) == 0x03);
    run_frames(1);
    CHECK((port_in(0x206) & 0x60) == 0x40);
    voice(0);
    reg8(0x0d, 0x03);
    CHECK((rd8(0x0f) & 0x5f) == 0x00);
    run_frames(3);
    voice(3);
    CHECK(!(port_in(0x206) & 0x60) && !(rd8(0x00) & 0x80));
    run_frames(20);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    voice(3);
    reg8(0x00, 0x03);
    rd8(0x0f);

    /* An acknowledge that waits for a voice is carried out when that voice
       leaves the active count: the next IRQ comes. (A real UltraSound, board
       3.7, may keep it waiting instead and is then deaf to voice IRQs until
       it is reset, depending on where it is in its frame: that is not
       modelled.) */
    gus->type = GUS_CLASSIC;
    timer_set_callback(&gus->samp_timer, count_frame);
    card_reset();
    reg8(0x0e, 0xdf);
    irq_voice(20, 0x20, 0x100);
    run_frames(22);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    CHECK((rd8(0x0f) & 0x9f) == 0x14);
    reg8(0x0e, 0xcd);
    run_frames(2);
    CHECK(!(port_in(0x206) & 0x60));
    irq_voice(3, 0x20, 0x100);
    run_frames(22);
    CHECK((port_in(0x206) & 0x60) == 0x20);
    CHECK((rd8(0x0f) & 0x9f) == 0x03);
    voice(3);
    reg8(0x00, 0x03);
    rd8(0x0f);

    gus->type = GUS_CLASSIC;
    timer_set_callback(&gus->samp_timer, count_frame);
    card_reset();
    /* the output has not seen the frames above: let it settle */
    run_frames(200);
}

/* The two data ports and what the registers read back, on the GF1: the
   values of gf1.v (LPC-GUS), and what a real GUS (board 3.7) reads. */
static void
data_ports(void)
{
    card_reset();
    voice(3);

    /* a byte written to 3x4 is held until 3x5 is written */
    reg16(0x01, 0x1234);
    port_out(0x303, 0x01);
    port_out(0x304, 0x56);
    CHECK(rd16(0x01) == 0x1235);
    port_out(0x303, 0x01);
    port_out(0x305, 0x78);
    CHECK(rd16(0x01) == 0x7857);
    reg16(0x01, 0x1234);
    port_out(0x303, 0x01);
    port_out(0x305, 0x9a);
    CHECK(rd16(0x01) == 0x9a35);
    /* and goes with whichever register gets its high byte next */
    reg16(0x09, 0xdeb0);
    port_out(0x303, 0x09);
    port_out(0x304, 0x77);
    port_out(0x303, 0x01);
    port_out(0x305, 0x44);
    CHECK(rd16(0x01) == 0x4477);
    CHECK(rd16(0x09) == 0xdebf);
    /* an 8-bit register is the byte at 3x5 */
    reg8(0x06, 0x21);
    port_out(0x303, 0x06);
    port_out(0x304, 0x0a);
    CHECK(rd16(0x06) == 0x21ff);
    reg8(0x0c, 0x05);
    port_out(0x303, 0x0c);
    port_out(0x304, 0x0a);
    CHECK(rd16(0x0c) == 0xf5ff);

    /* Every register reads back, with 1 in the bits it does not have: the
       upper three of the address registers, the lowest five of the start
       and end addresses, bit 0 of the frequency, the lowest four of the
       volume, the upper four of the pan position. */
    reg16(0x01, 0x0000);
    reg16(0x02, 0x0000);
    reg16(0x03, 0x0000);
    reg16(0x04, 0x0000);
    reg16(0x05, 0x0000);
    reg16(0x09, 0x0000);
    reg16(0x0a, 0x0000);
    reg16(0x0b, 0x0000);
    reg8(0x06, 0x00);
    reg8(0x07, 0x00);
    reg8(0x08, 0x00);
    reg8(0x0c, 0x00);
    CHECK(rd16(0x01) == 0x0001);
    CHECK(rd16(0x02) == 0xe000);
    CHECK(rd16(0x03) == 0x001f);
    CHECK(rd16(0x04) == 0xe000);
    CHECK(rd16(0x05) == 0x001f);
    CHECK(rd16(0x06) == 0x00ff);
    CHECK(rd16(0x07) == 0x00ff);
    CHECK(rd16(0x08) == 0x00ff);
    CHECK(rd16(0x09) == 0x000f);
    CHECK(rd16(0x0a) == 0xe000);
    CHECK(rd16(0x0b) == 0x0000);
    CHECK(rd8(0x0c) == 0xf0);
    reg16(0x04, 0xa5c3);
    reg16(0x05, 0xa5c3);
    reg8(0x07, 0x5a);
    reg8(0x08, 0xc3);
    CHECK(rd16(0x04) == 0xe5c3);
    CHECK(rd16(0x05) == 0xa5df);
    CHECK(rd8(0x07) == 0x5a);
    CHECK(rd8(0x08) == 0xc3);
    /* the number of active voices: E0h and the five bits written, also
       below 14 */
    reg8(0x0e, 0xc0 | 5);
    CHECK(rd8(0x0e) == 0xe5);
    reg8(0x0e, 0x1f);
    CHECK(rd8(0x0e) == 0xff);
    reg8(0x0e, 0xc0 | 13);
    CHECK(rd8(0x0e) == 0xed);

    /* The five bits that a loop's ends do not have count as 0: a loop from
       10h to an end written as 18.1FFh turns at 18.1E0h. */
    card_reset();
    voice(0);
    address(0x02, 0x10, 0x000);
    address(0x04, 0x18, 0x1ff);
    address(0x0a, 0x17, 0x1c0);
    reg16(0x01, 0x0460);
    reg8(0x00, 0x08);
    run_frames(1);
    /* 17.1C0h and 1.030h are 18.1F0h: 010h past the end */
    CHECK(position() == ((0x10 << 9) | 0x010));
    reg8(0x00, 0x03);

    card_reset();
    run_frames(200);
}

/* An InterWave voice that stands on a sample, and what it sends to the DAC. */
static void
interwave_held(const uint32_t at, const uint16_t frac, const uint16_t vol, const uint8_t pan, int32_t *l, int32_t *r)
{
    voice(0);
    reg8(0x00, 0x03);
    reg8(0x0d, 0x03);
    address(0x0a, at, frac);
    reg16(0x09, vol << 4);
    reg16(0x0c, pan << 8);
    playing(l, r);
}

/* The InterWave mixes its voices as the GF1 does (the same volume curve,
   interpolation at every rate, the sum kept in 16 bits), with all 9 bits of
   the address fraction, its own pan table, and in the enhanced mode offsets
   in place of the pan position, mu-law samples, the LFO registers and a tenth
   fraction bit of the frequency. The levels are those of a real UltraSound
   PnP, within 0.02 dB for the pan positions and 0.04 dB for the volumes. The
   test's card is a classic one, told to be an InterWave for these checks. */
static void
interwave_mix(void)
{
    int32_t l;
    int32_t r;

    card_reset();
    card_is_interwave();
    gus_iw_power_on(gus);
    poke(0, 0);
    poke(1, 0);
    for (int i = 0; i < 16; i++) {
        poke(0x2000 + i, 0x40);
        poke(0x2100 + i, (i & 1) ? 0x00 : 0x40);
        poke(0x2200 + i, 0x80);
        poke(0x2300 + i, 0x7f);
        poke(0x2400 + (2 * i), 0xff);
        poke(0x2400 + (2 * i) + 1, 0x7f);
    }

    /* the pan positions: the middle is 2.2 and 2.8 dB down, not 5 and 6 */
    interwave_held(0x2004, 0, 0xfff, 0, &l, &r);
    CHECK((l == 16352) && (r == 0));
    interwave_held(0x2004, 0, 0xfff, 7, &l, &r);
    CHECK((l == 12640) && (r == 11840));
    interwave_held(0x2004, 0, 0xfff, 14, &l, &r);
    CHECK((l == 4272) && (r == 15936));
    interwave_held(0x2004, 0, 0xfff, 15, &l, &r);
    CHECK((l == 0) && (r == 16352));
    /* the volume: two octaves down */
    interwave_held(0x2004, 0, 0xdff, 0, &l, &r);
    CHECK(l == 4088);

    /* between 40h and 00h: every step of the 9-bit fraction counts */
    interwave_held(0x2104, 0x0fe, 0xfff, 0, &l, &r);
    CHECK(l == 8239);
    interwave_held(0x2104, 0x0ff, 0xfff, 0, &l, &r);
    CHECK(l == 8207);
    interwave_held(0x2104, 0x100, 0xfff, 0, &l, &r);
    CHECK(l == 8176);
    interwave_held(0x2104, 0x101, 0xfff, 0, &l, &r);
    CHECK(l == 8144);

    /* a 16-bit sample with its low byte, and the 16-bit limit of the sum */
    voice(0);
    reg8(0x00, 0x07);
    address(0x0a, (0x2400 / 2) + 2, 0);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    playing(&l, &r);
    CHECK(l == 32703);
    interwave_held(0x2304, 0, 0xfff, 0, &l, &r);
    CHECK(l == 32448);
    voice(1);
    reg8(0x00, 0x03);
    reg8(0x0d, 0x03);
    address(0x0a, 0x2304, 0);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    playing(&l, &r);
    CHECK(l == 32767);
    reg16(0x09, 0);

    /* The enhanced mode. The volume LFO register counts four steps of the
       volume: 63 is 5.9 dB up from D00h, -63 as much down; in the GF1 mode
       the register is held at 0. */
    reg8(0x19, 0x01);
    voice(0);
    reg8(0x15, 0x00);
    interwave_held(0x2004, 0, 0xd00, 0, &l, &r);
    CHECK(l == 2048);
    reg8(0x18, 0x3f);
    playing(&l, &r);
    CHECK(l == 4064);
    reg8(0x18, 0xc1);
    playing(&l, &r);
    CHECK(l == 1040);
    /* in the GF1 mode the register reads 00h and counts as before; a write
       there leaves 00h in it */
    reg8(0x19, 0x00);
    CHECK(rd8(0x18) == 0x00);
    playing(&l, &r);
    CHECK(l == 1040);
    reg8(0x19, 0x01);
    reg8(0x15, 0x00);
    CHECK(rd8(0x18) == 0xc1);
    reg8(0x19, 0x00);
    reg8(0x18, 0x7f);
    playing(&l, &r);
    CHECK(l == 2048);
    reg8(0x19, 0x01);
    reg8(0x15, 0x00);
    CHECK(rd8(0x18) == 0x00);

    /* The LFOs (19h bit 1), one of the 64 a frame: 16 bytes each in the
       card's memory at the LFO base address. The volume LFO of voice 0 from
       position 3F00h in steps of 1 with the full depth: 7Dh after its
       first two turns, 7Eh after the third (the value comes from the
       position before the step), and the position goes back to memory. */
    reg16(0x1a, 0x0002);
    for (int i = 0; i < 32; i++)
        poke(0x800 + i, 0x00);
    poke(0x800 + 8, 0x00);
    poke(0x800 + 9, 0x3f);
    poke(0x800 + 10, 0xff);
    poke(0x800 + 11, 0x1f);
    poke(0x800 + 0, 0x01);
    poke(0x800 + 1, 0x80);
    reg8(0x19, 0x03);
    run_frames(64);
    CHECK(rd8(0x18) == 0x7d);
    run_frames(64);
    CHECK(rd8(0x18) == 0x7d);
    run_frames(64);
    CHECK(rd8(0x18) == 0x7e);
    CHECK((peek(0x800 + 8) == 0x03) && (peek(0x800 + 9) == 0x3f));
    playing(&l, &r);
    CHECK(l == 8064);
    /* from 0 in steps of 400h: 00h, 07h, 0Fh; inverted (bit 12) E9h next */
    poke(0x800 + 8, 0x00);
    poke(0x800 + 9, 0x00);
    poke(0x800 + 0, 0x00);
    poke(0x800 + 1, 0x84);
    run_frames(64);
    CHECK(rd8(0x18) == 0x00);
    run_frames(64);
    CHECK(rd8(0x18) == 0x07);
    run_frames(64);
    CHECK(rd8(0x18) == 0x0f);
    poke(0x800 + 1, 0x94);
    run_frames(64);
    CHECK(rd8(0x18) == 0xe9);
    /* the frequency LFO (the second 16 bytes) only moves its register while
       the voice runs */
    poke(0x810 + 10, 0xff);
    poke(0x810 + 11, 0x1f);
    poke(0x810 + 8, 0x00);
    poke(0x810 + 9, 0x08);
    poke(0x810 + 0, 0x00);
    poke(0x810 + 1, 0x80);
    run_frames(64);
    CHECK(rd8(0x17) == 0x00);
    CHECK(peek(0x810 + 9) == 0x08);
    address(0x02, 0x3000, 0);
    address(0x04, 0x3800, 0);
    address(0x0a, 0x3000, 0);
    reg16(0x01, 0x010);
    reg8(0x00, 0x08);
    run_frames(64);
    CHECK(rd8(0x17) == 0x0f);
    reg8(0x00, 0x03);
    /* a depth on its way: DEPTHINC (10h) every 512 frames towards 32 times
       DEPTHFINAL */
    poke(0x800 + 1, 0x00);
    poke(0x800 + 10, 0x00);
    poke(0x800 + 11, 0x00);
    poke(0x800 + 2, 0x01);
    poke(0x800 + 3, 0x10);
    poke(0x800 + 1, 0x80);
    run_frames(512);
    CHECK(peek(0x800 + 10) == 0x10);
    run_frames(512);
    CHECK(peek(0x800 + 10) == 0x20);
    run_frames(512);
    CHECK(peek(0x800 + 10) == 0x20);
    poke(0x800 + 1, 0x00);
    poke(0x810 + 1, 0x00);
    reg8(0x19, 0x01);
    reg8(0x17, 0x00);
    reg8(0x18, 0x00);
    reg8(0x15, 0x00);

    /* offsets in place of the pan position (15h bit 5): 256 halves a side,
       4095 switches it off */
    reg8(0x15, 0x20);
    reg16(0x13, 256 << 4);
    reg16(0x1c, 256 << 4);
    reg16(0x0c, 0);
    reg16(0x1b, 0);
    interwave_held(0x2004, 0, 0xfff, 0, &l, &r);
    CHECK((l == 8176) && (r == 16352));
    /* a voice left in the offset mode stays in it in the GF1 mode: on a
       real UltraSound PnP its two sides keep their levels there */
    reg8(0x19, 0x00);
    CHECK(rd8(0x15) == 0x20);
    playing(&l, &r);
    CHECK((l == 8176) && (r == 16352));
    reg8(0x19, 0x01);
    reg16(0x13, 4095 << 4);
    reg16(0x1c, 4095 << 4);
    reg16(0x0c, 13 << 4);
    reg16(0x1b, 13 << 4);
    playing(&l, &r);
    CHECK((l == 0) && (r == 15936));
    /* an offset moves by one a frame towards its final value */
    reg16(0x0c, 0);
    reg16(0x1b, 100 << 4);
    run_frames(40);
    CHECK((rd16(0x0c) >> 4) == 40);
    run_frames(80);
    CHECK((rd16(0x0c) >> 4) == 100);
    reg16(0x0c, 0x0000);
    reg16(0x1b, 0x0000);
    /* a pan position is not on its way anywhere; the left offset is, and
       the effects volume, with or without bit 5 */
    reg8(0x15, 0x00);
    reg16(0x1b, 0x0200);
    reg8(0x0c, 0x0f);
    reg16(0x1c, 0x0000);
    reg16(0x13, 0x1000);
    reg16(0x1d, 0x0000);
    reg16(0x16, 0x1000);
    run_frames(89);
    CHECK((rd16(0x0c) & 0xff00) == 0x0f00);
    CHECK(rd16(0x13) == 0x0a70);
    CHECK(rd16(0x16) == 0x0a70);
    /* a voice that the enhanced mode has switched off stands */
    reg8(0x15, 0x02);
    run_frames(20);
    CHECK(rd16(0x13) == 0x0a70);
    reg8(0x15, 0x00);
    reg16(0x13, 0x0000);
    reg16(0x16, 0x0000);
    reg16(0x0c, 0x0000);
    reg16(0x1b, 0x0000);

    /* mu-law samples (15h bit 6): 80h is 32124 */
    reg8(0x15, 0x40);
    interwave_held(0x2204, 0, 0xfff, 0, &l, &r);
    CHECK(l == 32061);
    /* and in the GF1 mode, until the register is written there */
    reg8(0x19, 0x00);
    playing(&l, &r);
    CHECK(l == 32061);
    reg8(0x15, 0x40);
    CHECK(rd8(0x15) == 0x02);
    playing(&l, &r);
    CHECK(l == -32704);
    reg8(0x19, 0x01);
    reg8(0x15, 0x00);
    reg16(0x09, 0);

    /* the frequency's lowest bit is a tenth fraction bit: 401h is 512.5
       samples in 512 frames; the frequency LFO register counts in it too */
    address(0x02, 0x3000, 0);
    address(0x04, 0x3800, 0);
    address(0x0a, 0x3000, 0);
    reg16(0x01, 0x401);
    reg8(0x00, 0x00);
    run_frames(512);
    reg8(0x00, 0x03);
    CHECK(position() == ((0x3200 << 9) | 0x100));
    address(0x0a, 0x3000, 0);
    reg16(0x01, 0x400);
    reg8(0x17, 0x1f);
    reg8(0x00, 0x00);
    run_frames(512);
    reg8(0x00, 0x03);
    CHECK(position() == ((0x320f << 9) | 0x100));
    reg8(0x17, 0x00);
    /* the GF1 mode leaves the frequency's bit out, not the LFO register's */
    reg8(0x17, 0x01);
    reg8(0x19, 0x00);
    address(0x0a, 0x3000, 0);
    reg16(0x01, 0x401);
    reg8(0x00, 0x00);
    run_frames(512);
    reg8(0x00, 0x03);
    CHECK(position() == ((0x3200 << 9) | 0x100));
    reg8(0x17, 0x00);
    address(0x0a, 0x3000, 0);
    reg8(0x00, 0x00);
    run_frames(512);
    reg8(0x00, 0x03);
    CHECK(position() == (0x3200 << 9));
    reg16(0x01, 0x400);

    /* An address does not wrap: a voice two samples under the top of the
       range stops there, and one that runs backwards from 1 stops on it. */
    address(0x02, 0, 0);
    address(0x04, 0xfffff, 0x1e0);
    address(0x0a, 0xffffe, 0);
    reg16(0x01, 0x600);
    reg8(0x00, 0x00);
    run_frames(6);
    CHECK(rd8(0x00) == 0x01);
    CHECK(position() == ((0xfffff << 9) | 0x100));
    address(0x0a, 0x00001, 0);
    reg8(0x00, 0x40);
    run_frames(6);
    CHECK(rd8(0x00) == 0x41);
    CHECK(position() == (0x00001 << 9));

    gus->iw_bank_mask[0] = 0;
    gus->type            = GUS_CLASSIC;
    card_reset();
    run_frames(200);
}

/* Voice 1 on the samples 0, 1, 2 ... (their numbers), with a loop from 10 to
   30, set to a place and started. */
static void
ring_voice(const uint8_t ctrl, const uint8_t ramp_ctrl, const uint16_t rate, const uint32_t at, const uint16_t frac)
{
    voice(1);
    reg8(0x00, 0x03);
    reg8(0x0d, ramp_ctrl);
    address(0x02, 0x2800 + 10, 0);
    address(0x04, 0x2800 + 30, 0);
    address(0x0a, 0x2800 + at, frac);
    reg16(0x01, rate);
    reg8(0x00, ctrl);
}

/* Where voice 1 stands after some more frames, in 512ths of a sample. */
static uint32_t
ring_after(const int frames)
{
    run_frames(frames);
    return position() - (0x2800 << 9);
}

/* The InterWave's ring: in the enhanced mode a forward loop with the PCM
   operation bit (0Dh bit 2) has one sample more, and between its last
   sample and its first it interpolates. The places are those a real
   UltraSound PnP visits (a voice on numbered samples, written down frame by
   frame through the effects path). The test's card is a classic one, told
   to be an InterWave for these checks. */
static void
interwave_ring(void)
{
    int32_t l;
    int32_t r;

    card_reset();
    card_is_interwave();
    gus_iw_power_on(gus);
    for (int i = 0; i < 48; i++)
        poke(0x2800 + i, i);
    reg8(0x19, 0x01);
    voice(1);
    reg8(0x15, 0x00);
    reg16(0x09, 0xfff << 4);
    reg16(0x0c, 0x0000);

    /* without the bit: 30, then 11 */
    ring_voice(0x08, 0x03, 0x400, 25, 0);
    CHECK(ring_after(5) == (30 << 9));
    CHECK(ring_after(1) == (11 << 9));
    /* with it: 30, 10, 11, and around in 21 frames */
    ring_voice(0x08, 0x07, 0x400, 25, 0);
    CHECK(ring_after(5) == (30 << 9));
    CHECK(ring_after(1) == (10 << 9));
    CHECK(ring_after(1) == (11 << 9));
    CHECK(ring_after(20) == (10 << 9));
    /* at a rate of 2.0: 27, 29, 10, 12 ... 30, 11 */
    ring_voice(0x08, 0x07, 0x800, 25, 0);
    CHECK(ring_after(2) == (29 << 9));
    CHECK(ring_after(1) == (10 << 9));
    CHECK(ring_after(10) == (30 << 9));
    CHECK(ring_after(1) == (11 << 9));
    /* at 0.25 the address runs on to 30.75 and is at 10 after that; without
       the bit it goes from 30 to 10.25 */
    ring_voice(0x08, 0x07, 0x100, 29, 0);
    CHECK(ring_after(4) == (30 << 9));
    CHECK(ring_after(3) == ((30 << 9) | 384));
    CHECK(ring_after(1) == (10 << 9));
    ring_voice(0x08, 0x03, 0x100, 29, 0);
    CHECK(ring_after(4) == (30 << 9));
    CHECK(ring_after(1) == ((10 << 9) | 128));
    /* a loop that runs backwards or both ways is the same with the bit */
    ring_voice(0x48, 0x07, 0x400, 15, 0);
    CHECK(ring_after(5) == (10 << 9));
    CHECK(ring_after(1) == (29 << 9));
    ring_voice(0x18, 0x07, 0x400, 25, 0);
    CHECK(ring_after(5) == (30 << 9));
    CHECK(ring_after(1) == (29 << 9));
    /* and there is no ring in the GF1 mode */
    reg8(0x19, 0x00);
    ring_voice(0x08, 0x07, 0x400, 25, 0);
    CHECK(ring_after(5) == (30 << 9));
    CHECK(ring_after(1) == (11 << 9));
    reg8(0x19, 0x01);

    /* half a sample past the end the ring plays the middle of the samples
       at 30 and at 10; a plain loop does not get there, and the samples
       after it are those at 30 and 31 */
    ring_voice(0x0b, 0x07, 0x400, 30, 256);
    playing(&l, &r);
    CHECK(l == 5110);
    ring_voice(0x0b, 0x03, 0x400, 30, 256);
    playing(&l, &r);
    CHECK(l == 7792);

    reg8(0x00, 0x03);
    reg16(0x09, 0);
    gus->iw_bank_mask[0] = 0;
    gus->type            = GUS_CLASSIC;
    card_reset();
    run_frames(200);
}

/* The InterWave's registers as a real UltraSound PnP reads them back: a bit
   that is not there reads 0, the address registers have 13 bits in the GF1
   mode and 15 in the enhanced mode, the offsets and effects volumes 12. The
   enhanced mode's auto-increment moves the register index. The test's card
   is a classic one, told to be an InterWave for these checks. */
static void
interwave_registers(void)
{
    card_reset();
    card_is_interwave();
    gus_iw_power_on(gus);
    voice(9);
    reg8(0x00, 0x03);
    reg8(0x0d, 0x03);

    /* the GF1 mode */
    reg16(0x01, 0xa5a5);
    reg16(0x02, 0x5a5a);
    reg16(0x03, 0xa5a5);
    reg16(0x04, 0x5a5a);
    reg16(0x05, 0xa5a5);
    reg8(0x06, 0xa5);
    reg8(0x07, 0x5a);
    reg8(0x08, 0xa5);
    reg16(0x09, 0x5a5a);
    reg16(0x0a, 0xa5a5);
    reg16(0x0b, 0x5a5a);
    reg16(0x0c, 0xa5a5);
    reg16(0x1b, 0xa5a5);
    reg16(0x1c, 0x5a5a);
    reg16(0x13, 0x5a5a);
    reg16(0x1d, 0xa5a5);
    reg16(0x16, 0xa5a5);
    reg16(0x11, 0xa5a5);
    reg16(0x12, 0x5a5a);
    CHECK(rd16(0x00) == 0x0300);
    CHECK(rd16(0x01) == 0xa5a4);
    CHECK(rd16(0x02) == 0x1a5a);
    CHECK(rd16(0x03) == 0xa5a0);
    CHECK(rd16(0x04) == 0x1a5a);
    CHECK(rd16(0x05) == 0xa5a0);
    CHECK(rd16(0x06) == 0xa500);
    CHECK(rd16(0x07) == 0x5a00);
    CHECK(rd16(0x08) == 0xa500);
    CHECK(rd16(0x09) == 0x5a5a);
    CHECK(rd16(0x0a) == 0x05a5);
    CHECK(rd16(0x0b) == 0x5a5a);
    CHECK(rd16(0x0c) == 0xa5a0);
    CHECK(rd16(0x0d) == 0x0300);
    CHECK(rd16(0x1b) == 0xa5a0);
    CHECK(rd16(0x1c) == 0x5a50);
    CHECK(rd16(0x13) == 0x5a50);
    CHECK(rd16(0x1d) == 0xa5a0);
    CHECK(rd16(0x16) == 0xa5a0);
    CHECK(rd16(0x11) == 0x25a5);
    CHECK(rd16(0x12) == 0x5a00);
    /* the number of active voices: C0h and the five bits written */
    reg8(0x0e, 0x0d);
    CHECK(rd8(0x0e) == 0xcd);
    reg8(0x0e, 0xff);
    CHECK(rd8(0x0e) == 0xdf);
    reg8(0x0e, 0xc5);
    CHECK(rd8(0x0e) == 0xc5);
    reg8(0x0e, 0xcd);
    /* with a write index selected: the index, but for 0Eh */
    port_out(0x303, 0x09);
    CHECK((port_in(0x304) == 0x09) && (port_in(0x305) == 0x09));
    port_out(0x303, 0x0e);
    CHECK(port_in(0x305) == 0xcd);
    /* the auto-increment bit does nothing here and reads 0 */
    port_out(0x302, 0x89);
    CHECK(port_in(0x302) == 0x09);
    reg16(0x01, 0x1110);
    port_out(0x304, 0x20);
    port_out(0x305, 0x22);
    CHECK(port_in(0x303) == 0x01);
    CHECK(rd16(0x01) == 0x2220);

    /* a frame is 27.5 periods of the 16.9344 MHz crystal for every voice,
       less one, in whole periods */
    for (int i = 0; i < 4; i++) {
        static const int count[4]   = { 14, 25, 26, 32 };
        static const int periods[4] = { 384, 686, 714, 879 };
        uint64_t         from;

        voices(count[i]);
        run_frames(2);
        from = tsc;
        run_frames(1000);
        CHECK(fabs((((double) (tsc - from) / (double) (TIMER_USEC >> 32)) * 16.9344 / 1000.0) - (double) periods[i]) < 0.01);
    }
    /* with six voices written the frame is as long as with 14, and the
       chip works on those six: voice 5 runs, voice 6 stands */
    reg8(0x0e, 0xc5);
    for (int v = 5; v <= 6; v++) {
        voice(v);
        address(0x02, 0x100, 0);
        address(0x04, 0x900, 0);
        address(0x0a, 0x100, 0);
        reg16(0x01, 0x400);
        reg8(0x00, 0x00);
    }
    run_frames(2);
    {
        const uint64_t from = tsc;

        run_frames(1000);
        CHECK(fabs((((double) (tsc - from) / (double) (TIMER_USEC >> 32)) * 16.9344 / 1000.0) - 384.0) < 0.01);
    }
    voice(5);
    CHECK(position() == ((0x100 + 1002) << 9));
    reg8(0x00, 0x03);
    voice(6);
    CHECK(position() == (0x100 << 9));
    reg8(0x00, 0x03);
    voice(9);
    voices(14);

    /* the enhanced mode */
    reg8(0x19, 0x01);
    voice(9);
    reg8(0x15, 0xff);
    CHECK(rd8(0x15) == 0xf3);
    reg8(0x15, 0x00);
    reg8(0x10, 0xff);
    CHECK(rd8(0x10) == 0x03);
    reg16(0x01, 0xa5a5);
    reg16(0x02, 0xa5a5);
    reg16(0x0a, 0xa5a5);
    CHECK(rd16(0x01) == 0xa5a5);
    CHECK(rd16(0x02) == 0x25a5);
    CHECK(rd16(0x0a) == 0x25a5);
    reg8(0x10, 0x00);
    /* three words after index 01h go to registers 01h, 02h and 03h, three
       bytes after 06h to 06h, 07h and 08h */
    port_out(0x302, 0x89);
    CHECK(port_in(0x302) == 0x89);
    port_out(0x303, 0x01);
    port_out(0x304, 0x10);
    port_out(0x305, 0x11);
    port_out(0x304, 0x20);
    port_out(0x305, 0x22);
    port_out(0x304, 0x20);
    port_out(0x305, 0x33);
    CHECK(port_in(0x303) == 0x04);
    port_out(0x303, 0x06);
    port_out(0x305, 0x11);
    port_out(0x305, 0x22);
    port_out(0x305, 0x33);
    CHECK(port_in(0x303) == 0x09);
    voice(9);
    CHECK(rd16(0x01) == 0x1110);
    CHECK(rd16(0x02) == 0x2220);
    CHECK(rd16(0x03) == 0x3320);
    CHECK(rd8(0x06) == 0x11);
    CHECK(rd8(0x07) == 0x22);
    CHECK(rd8(0x08) == 0x33);

    /* A word at 3X4 goes into the register in one piece and leaves the
       byte held from a write to 3X4 alone as it was (on a GF1 card the
       word's low byte is what stays: data_ports()). A real UltraSound PnP
       in both of its modes: 1234h, 7856h, 9A56h, DEBCh; the right offset
       keeps 12 bits. */
    for (int enhanced = 1; enhanced >= 0; enhanced--) {
        reg8(0x19, enhanced);
        voice(0);
        for (int r = 0; r < 2; r++) {
            const uint8_t  reg  = r ? 0x0c : 0x01;
            const uint16_t mask = r ? 0xfff0 : 0xffff;

            port_out(0x303, reg);
            port_outw(0x304, 0x1234);
            port_out(0x304, 0x56);
            CHECK(rd16(reg) == (0x1234 & mask));
            port_out(0x303, reg);
            port_out(0x305, 0x78);
            CHECK(rd16(reg) == (0x7856 & mask));
            port_out(0x303, reg);
            port_outw(0x304, 0x1234);
            port_out(0x305, 0x9a);
            CHECK(rd16(reg) == (0x9a56 & mask));
            port_out(0x303, reg);
            port_out(0x304, 0xbc);
            port_out(0x305, 0xde);
            CHECK(rd16(reg) == (0xdebc & mask));
        }
        /* a word at the two select ports is two bytes: voice 5, register
           09h */
        port_outw(0x302, 0x0905);
        port_outw(0x304, 0x4560);
        voice(5);
        CHECK(rd16(0x09) == 0x4560);
        reg16(0x09, 0x0000);
    }

    reg8(0x19, 0x00);
    gus->type = GUS_CLASSIC;
    card_reset();
    run_frames(200);
}

/* The InterWave's memory port with all 24 bits of the address. */
static void
poke24(const uint32_t addr, const uint8_t val)
{
    reg16(0x43, addr & 0xffff);
    reg8(0x44, addr >> 16);
    port_out(0x307, val);
}

static uint8_t
peek24(const uint32_t addr)
{
    reg16(0x43, addr & 0xffff);
    reg8(0x44, addr >> 16);

    return port_in(0x307);
}

#define FX_SAMPLE 0x1800 /* the word the sending voices stand on (bytes from 3000h) */
#define FX_LINE   0x8000 /* the effects processor's line, in words (bytes from 10000h) */

static uint16_t
peek16(const uint32_t word)
{
    return peek(2 * word) | (peek((2 * word) + 1) << 8);
}

static void
poke16(const uint32_t word, const uint16_t val)
{
    poke(2 * word, val & 0xff);
    poke((2 * word) + 1, val >> 8);
}

/* Voice v as an effects processor: its loop, where it reads and where it
   writes. It is switched on last. */
static void
fx_processor(const int v, const uint8_t ctrl, const uint8_t ramp_ctrl, const uint32_t start, const uint32_t end,
             const uint32_t at, const uint32_t write_at)
{
    voice(v);
    reg8(0x15, 0x02);
    reg8(0x00, ctrl | 0x03);
    reg8(0x0d, ramp_ctrl);
    address(0x02, start, 0);
    address(0x04, end, 0);
    address(0x0a, at, 0);
    address(0x11, write_at, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0);
    reg16(0x16, 0);
    reg16(0x1d, 0);
    reg8(0x14, 0x00);
    reg8(0x00, ctrl);
    reg8(0x15, 0x01);
}

/* Voice v stopped on a 16-bit sample, sending it to the accumulators of
   `to` by the normal path (mode 00h) or the alternate one (10h). */
static void
fx_sender(const int v, const uint32_t word, const uint16_t vol, const uint16_t evol, const uint8_t to, const uint8_t mode)
{
    voice(v);
    reg8(0x15, 0x02);
    reg8(0x00, 0x07);
    reg8(0x0d, 0x03);
    address(0x0a, word, 0);
    reg16(0x09, vol << 4);
    reg16(0x16, evol << 4);
    reg16(0x1d, evol << 4);
    reg8(0x14, to);
    reg8(0x15, mode);
}

/* The selected voice's effects address. */
static uint32_t
fx_write_at(void)
{
    return ((uint32_t) (rd16(0x11) & 0x7fff) << 7) | (rd16(0x12) >> 9);
}

/* What voice 4 writes once the card has settled: its line is nine words. */
static uint16_t
fx_word(void)
{
    run_frames(12);
    return peek16(FX_LINE + 2);
}

/* The InterWave's effects path. Every voice can send its sample to any of
   eight accumulators (14h); a voice with 15h bit 0 takes the accumulator of
   its number mod 8, writes it into the card's memory at its effects address
   and reads it back later as its own samples: a delay. All the words below
   were read from the memory of a real UltraSound PnP, where the path writes
   them. The test's card is a classic one, told to be an InterWave for these
   checks. */
static void
interwave_effects(void)
{
    static const uint16_t samples[4] = { 0x7fff, 0x1234, 0x8000, 0xedcb };
    /* volume, effects volume, and the words for the four samples */
    static const uint16_t alt[5][6] = {
        { 0xfff, 0xfff, 0x7fbf, 0x122a, 0x8040, 0xedd4 },
        { 0xfff, 0xe55, 0x2a9f, 0x060f, 0xd560, 0xf9ef },
        { 0xfff, 0x7ff, 0x007f, 0x0012, 0xff80, 0xffed },
        { 0xfff, 0x000, 0x0000, 0x0000, 0xffff, 0xffff },
        { 0x000, 0xfff, 0x7fbf, 0x122a, 0x8040, 0xedd4 }
    };
    static const uint16_t normal[5][6] = {
        { 0xfff, 0x000, 0x7fbf, 0x122a, 0x8040, 0xedd4 },
        { 0xfff, 0x1ab, 0x2a7f, 0x060b, 0xd580, 0xf9f4 },
        { 0xe55, 0x123, 0x131f, 0x02b8, 0xece0, 0xfd47 },
        { 0x800, 0x801, 0x0000, 0x0000, 0xffff, 0xffff },
        { 0xfff, 0xfff, 0x0000, 0x0000, 0xffff, 0xffff }
    };
    /* a word in a line whose voice feeds itself at half the level */
    static const uint16_t halves[7] = { 0x3cde, 0x1e5f, 0x0f27, 0x078f, 0x03c5, 0x01e1, 0x00f0 };

    card_reset();
    card_is_interwave();
    gus_iw_power_on(gus);
    reg8(0x19, 0x01);

    /* What a voice sends: by the alternate path its sample at the effects
       volume, by the normal one at the volume less the effects volume. A
       negative sample at no volume still sends -1. */
    fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 8, FX_LINE, FX_LINE + 4);
    fx_sender(1, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    for (int i = 0; i < 5; i++) {
        for (int k = 0; k < 4; k++) {
            poke16(FX_SAMPLE, samples[k]);
            voice(1);
            reg8(0x15, 0x10);
            reg16(0x09, alt[i][0] << 4);
            reg16(0x16, alt[i][1] << 4);
            reg16(0x1d, alt[i][1] << 4);
            CHECK(fx_word() == alt[i][2 + k]);
            reg8(0x15, 0x00);
            reg16(0x09, normal[i][0] << 4);
            reg16(0x16, normal[i][1] << 4);
            reg16(0x1d, normal[i][1] << 4);
            CHECK(fx_word() == normal[i][2 + k]);
        }
    }
    /* the volume LFO's register counts on the normal path only */
    poke16(FX_SAMPLE, 0x7fff);
    voice(1);
    reg16(0x09, 0xe00 << 4);
    reg16(0x16, 0);
    reg16(0x1d, 0);
    reg8(0x18, 0x10);
    CHECK(fx_word() == 0x27ff);
    reg8(0x18, 0x80);
    CHECK(fx_word() == 0x07ff);
    reg8(0x15, 0x10);
    reg16(0x16, 0xe00 << 4);
    reg16(0x1d, 0xe00 << 4);
    CHECK(fx_word() == 0x1fff);
    reg8(0x18, 0x00);
    /* a voice that is switched off sends nothing; no bit in 14h, nothing */
    reg8(0x15, 0x12);
    CHECK(fx_word() == 0x0000);
    reg8(0x15, 0x10);
    reg8(0x14, 0x20);
    CHECK(fx_word() == 0x0000);

    /* The accumulators are kept in 16 bits after every addition, in the
       order of the voices. */
    poke16(FX_SAMPLE, 0x7fff);
    poke16(FX_SAMPLE + 4, 0x8000);
    fx_sender(1, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    fx_sender(2, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    CHECK(fx_word() == 0x7fff);
    fx_sender(3, FX_SAMPLE + 4, 0xfff, 0xfff, 0x10, 0x10);
    CHECK(fx_word() == 0x003f);
    fx_sender(1, FX_SAMPLE + 4, 0xfff, 0xfff, 0x10, 0x10);
    fx_sender(3, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    CHECK(fx_word() == 0x7fbe);
    fx_sender(2, FX_SAMPLE + 4, 0xfff, 0xfff, 0x10, 0x10);
    CHECK(fx_word() == 0xffbf);
    for (int v = 1; v < 4; v++) {
        voice(v);
        reg8(0x14, 0x00);
        reg8(0x15, 0x02);
    }

    /* Who takes an accumulator: the next effects processor on it in the
       order of the voices. Voices 4 and 12 both have accumulator 4. */
    poke16(FX_SAMPLE, 0x4000);
    fx_processor(12, 0x0c, 0x07, FX_LINE + 0x40, FX_LINE + 0x48, FX_LINE + 0x40, FX_LINE + 0x44);
    fx_sender(1, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    CHECK(fx_word() == 0x3fe0);
    CHECK(peek16(FX_LINE + 0x42) == 0x0000);
    reg8(0x15, 0x02);
    fx_sender(8, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    CHECK(fx_word() == 0x0000);
    CHECK(peek16(FX_LINE + 0x42) == 0x3fe0);
    reg8(0x15, 0x02);
    fx_sender(20, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    CHECK(fx_word() == 0x3fe0);
    CHECK(peek16(FX_LINE + 0x42) == 0x0000);
    reg8(0x14, 0x00);
    reg8(0x15, 0x02);
    voice(12);
    reg8(0x15, 0x02);

    /* While nobody takes it an accumulator keeps adding, up to its limit.
       An effects processor that is stopped clears it without writing. */
    poke16(FX_SAMPLE, 0x0100);
    run_frames(1); /* voice 4 takes what voice 20 sent last */
    voice(4);
    reg8(0x15, 0x02);
    fx_sender(1, FX_SAMPLE, 0xfff, 0xfff, 0x10, 0x10);
    run_frames(20);
    fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 0x40, FX_LINE, FX_LINE);
    run_frames(2);
    CHECK(peek16(FX_LINE) == 21 * 255);
    CHECK(peek16(FX_LINE + 1) == 255);
    reg8(0x15, 0x02);
    run_frames(200);
    fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 0x40, FX_LINE, FX_LINE);
    run_frames(1);
    CHECK(peek16(FX_LINE) == 0x7fff);
    reg8(0x00, 0x0f);
    poke16(FX_LINE + 1, 0xeeee);
    run_frames(20);
    CHECK(fx_write_at() == FX_LINE + 1);
    reg8(0x00, 0x0c);
    run_frames(1);
    CHECK(peek16(FX_LINE + 1) == 255);

    /* The write address goes up by one a frame and is written on END. From
       there it goes to START when the voice is a forward loop with the PCM
       operation bit, and to 0 when it is not; its own rate does not count,
       and an 8-bit voice writes words all the same. */
    for (int i = 0; i < 6; i++) {
        /* 00h, 0Dh, the rate, and whether START follows END */
        static const uint16_t how[6][4] = {
            { 0x0c, 0x07, 0x400, 1 },
            { 0x0c, 0x03, 0x400, 0 },
            { 0x04, 0x07, 0x400, 0 },
            { 0x1c, 0x07, 0x400, 0 },
            { 0x0c, 0x07, 0x800, 1 },
            { 0x08, 0x07, 0x400, 1 }
        };

        for (int k = 0; k < 8; k++) {
            poke16(k, 0xeeee);
            poke16(FX_LINE + k, 0xeeee);
            poke16(FX_LINE + 0x3c + k, 0xeeee);
        }
        fx_processor(4, how[i][0], how[i][1], FX_LINE, FX_LINE + 0x40, FX_LINE, FX_LINE + 0x3e);
        reg16(0x01, how[i][2]);
        run_frames(3);
        CHECK(peek16(FX_LINE + 0x3e) == 255);
        CHECK(peek16(FX_LINE + 0x40) == 255);
        CHECK(peek16(FX_LINE + 0x41) == 0xeeee);
        CHECK(fx_write_at() == (how[i][3] ? FX_LINE : 0));
        run_frames(2);
        CHECK(peek16(how[i][3] ? (FX_LINE + 1) : 1) == 255);
        CHECK(peek16(how[i][3] ? 1 : (FX_LINE + 1)) == 0xeeee);
        CHECK(fx_write_at() == (how[i][3] ? FX_LINE : 0) + 2);
    }
    /* above END it is written once and goes the same way */
    fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 0x40, FX_LINE, FX_LINE + 0x44);
    run_frames(1);
    CHECK(peek16(FX_LINE + 0x44) == 255);
    CHECK(fx_write_at() == FX_LINE);
    voice(1);
    reg8(0x14, 0x00);
    reg8(0x15, 0x02);

    /* The voice reads before it writes, and sends what it read in the same
       frame. Fed back to itself at half the level (effects volume EFFh), a
       word comes back halved once for every pass of the distance between the
       read and the write address: 3CDEh, 1E5Fh, 0F27h ... At no distance it
       takes a whole line (65 frames). A negative word ends at -1 and stays. */
    for (int dist = 1; dist <= 8; dist += (dist == 2) ? 6 : 1) {
        for (int k = 0; k <= 0x40; k++)
            poke16(FX_LINE + k, 0);
        poke16(FX_LINE, halves[0]);
        fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 0x40, FX_LINE, FX_LINE + dist);
        reg16(0x16, 0xeff << 4);
        reg16(0x1d, 0xeff << 4);
        reg8(0x14, 0x10);
        reg8(0x15, 0x11);
        run_frames(6 * dist + 1);
        for (int k = 1; k < 7; k++) {
            CHECK(peek16(FX_LINE + (k * dist)) == halves[k]);
            if (dist > 1)
                CHECK(peek16(FX_LINE + (k * dist) - 1) == 0x0000);
        }
    }
    for (int k = 0; k <= 0x40; k++)
        poke16(FX_LINE + k, 0);
    poke16(FX_LINE, halves[0]);
    fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 0x40, FX_LINE, FX_LINE);
    reg16(0x16, 0xeff << 4);
    reg16(0x1d, 0xeff << 4);
    reg8(0x14, 0x10);
    reg8(0x15, 0x11);
    run_frames(65);
    CHECK(peek16(FX_LINE) == halves[1]);
    CHECK(peek16(FX_LINE + 1) == 0x0000);
    run_frames(1);
    CHECK(peek16(FX_LINE) == halves[2]);
    poke16(FX_LINE + 10, 0xfcfc);
    fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 0x40, FX_LINE + 10, FX_LINE + 11);
    reg16(0x16, 0xeff << 4);
    reg16(0x1d, 0xeff << 4);
    reg8(0x14, 0x10);
    reg8(0x15, 0x11);
    run_frames(30);
    CHECK(peek16(FX_LINE + 11) == 0xfe7e);
    CHECK(peek16(FX_LINE + 12) == 0xff3f);
    CHECK(peek16(FX_LINE + 20) == 0xffff);
    CHECK(peek16(FX_LINE + 40) == 0xffff);
    reg8(0x14, 0x00);
    reg16(0x16, 0);
    reg16(0x1d, 0);

    /* In the GF1 mode nothing is sent, but an effects processor among the
       active voices goes on writing: zeros. One above them stands. */
    poke16(FX_SAMPLE, 0x4000);
    fx_processor(4, 0x0c, 0x07, FX_LINE, FX_LINE + 0x40, FX_LINE, FX_LINE);
    fx_processor(21, 0x0c, 0x07, FX_LINE + 0x80, FX_LINE + 0xc0, FX_LINE + 0x80, FX_LINE + 0x80);
    fx_sender(1, FX_SAMPLE, 0xfff, 0x000, 0x30, 0x00);
    run_frames(70);
    CHECK(peek16(FX_LINE + 0x20) == 0x3fe0);
    CHECK(peek16(FX_LINE + 0xa0) == 0x3fe0);
    reg8(0x19, 0x00);
    voice(4);
    CHECK(rd8(0x15) == 0x01);
    reg8(0x0e, 0xcd);
    run_frames(70);
    CHECK(peek16(FX_LINE + 0x20) == 0x0000);
    CHECK(peek16(FX_LINE + 0xa0) == 0x3fe0);
    reg8(0x19, 0x01);
    run_frames(70);
    CHECK(peek16(FX_LINE + 0x20) == 0x3fe0);

    for (int v = 0; v < 32; v++) {
        voice(v);
        reg8(0x14, 0x00);
        reg8(0x15, 0x02);
    }
    /* the other tests' voices stand on the first bytes of the memory */
    for (int k = 0; k < 8; k++)
        poke16(k, 0);
    gus->iw_bank_mask[0] = 0;
    gus->type            = GUS_CLASSIC;
    card_reset();
    run_frames(200);
}

/* The IRQ status (2x6), the AdLib status (2x8), the 2xF read and the line of
   IRQ channel 1 are as given, and channel 2's line is down. */
static int
emu_state(const uint8_t irq_status, const uint8_t adlib_status, const uint8_t usrr, const int irq1)
{
    return (port_in(0x206) == irq_status) && (port_in(0x208) == adlib_status) && (port_in(0x20f) == usrr) && (!!(test_irq_lines & (1 << 7)) == irq1) && !(test_irq_lines & (1 << 11));
}

/* 2xB index 5 written: the flags of the 2xF read go. */
static void
emu_clear(void)
{
    port_out(0x20f, 0x05);
    port_out(0x20b, 0x00);
    port_out(0x20f, 0x00);
}

/* The InterWave's AdLib and Sound Blaster emulation interrupts, step for
   step as on a real UltraSound PnP set up with IRQ 7 for channel 1 and IRQ
   11 for channel 2, both masked at the PC's interrupt controllers, where the
   lines can be read. Each source has a flag that comes up only while its
   enable is set, and the line of channel 1 is up as long as a flag is. The
   ones enabled in 45h fall when the enable is cleared, the ones enabled in
   2xF by a write to 2xB index 5, and by nothing else. */
static void
interwave_emulation(void)
{
    uint8_t compat;

    card_reset();
    card_is_interwave();
    /* what the Plug and Play configuration does: IRQ 7 and IRQ 11 */
    gus->irq      = 7;
    gus->irq_midi = 11;
    gus->irq2     = 11;
    gus->irq_ctrl = 0x2c;
    port_out(0x200, 0x08);
    reg8(0x45, 0x00);
    emu_clear();
    gus_update_int_status(gus);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));

    /* the references: a timer on channel 1, the MIDI port on channel 2 */
    reg8(0x46, 0xff);
    reg8(0x45, 0x04);
    run_us(100);
    timer_start(0x01);
    run_us(200);
    CHECK((port_in(0x206) == 0x04) && (test_irq_lines == (1 << 7)));
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    port_out(0x300, 0x20);
    CHECK(test_irq_lines == (1 << 11));
    port_out(0x300, 0x03);
    port_out(0x300, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));

    /* the AdLib data register: without 45h bit 1 a write is only kept */
    port_out(0x208, 0x01);
    port_out(0x209, 0x33);
    CHECK(emu_state(0x00, 0x00, 0x03, 0) && (port_in(0x209) == 0x33));
    reg8(0x45, 0x02);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    port_out(0x209, 0x44);
    CHECK(emu_state(0x10, 0x01, 0x03, 1));
    /* reads clear nothing, nor does the timers' reset bit or 2xB index 5 */
    CHECK((port_in(0x209) == 0x44) && emu_state(0x10, 0x01, 0x03, 1));
    port_out(0x208, 0x04);
    port_out(0x209, 0x80);
    CHECK((port_in(0x209) == 0x44) && emu_state(0x10, 0x01, 0x03, 1));
    emu_clear();
    CHECK(emu_state(0x10, 0x01, 0x03, 1));
    reg8(0x45, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    reg8(0x45, 0x02);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    reg8(0x45, 0x00);

    /* writes to 2x6 and 2xC, with 45h bit 5 */
    port_out(0x206, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    reg8(0x45, 0x20);
    port_out(0x206, 0x00);
    CHECK(emu_state(0x10, 0x08, 0x03, 1));
    port_out(0x20c, 0x5a);
    CHECK(emu_state(0x10, 0x18, 0x03, 1) && (port_in(0x20c) == 0x5a));
    emu_clear();
    CHECK(emu_state(0x10, 0x18, 0x03, 1));
    reg8(0x45, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    /* 2xD writes 2xC without the interrupt */
    reg8(0x45, 0x20);
    port_out(0x20d, 0xc3);
    CHECK(emu_state(0x00, 0x00, 0x03, 0) && (port_in(0x20c) == 0xc3));
    reg8(0x45, 0x00);

    /* 2xC with 2xF bit 5: bit 7 reads a flip-flop that turns over with every
       read of 2xC, also the reads without the bit. What was written stays,
       and writes to 2xC and 2xD do not turn it. */
    {
        uint8_t first;

        port_out(0x20d, 0xc3);
        CHECK(port_in(0x20c) == 0xc3);
        port_out(0x20f, 0x20);
        first = port_in(0x20c);
        CHECK((first & 0x7f) == 0x43);
        CHECK(port_in(0x20c) == (first ^ 0x80));
        port_out(0x20c, 0xc3);
        CHECK(port_in(0x20c) == first);
        port_out(0x20d, 0xc3);
        CHECK(port_in(0x20c) == (first ^ 0x80));
        /* one read without the bit, and two */
        port_out(0x20f, 0x00);
        CHECK(port_in(0x20c) == 0xc3);
        port_out(0x20f, 0x20);
        CHECK(port_in(0x20c) == (first ^ 0x80));
        port_out(0x20f, 0x00);
        CHECK((port_in(0x20c) == 0xc3) && (port_in(0x20c) == 0xc3));
        port_out(0x20f, 0x20);
        CHECK(port_in(0x20c) == first);
        /* another byte: the flip-flop goes on as it was */
        port_out(0x20d, 0x3c);
        CHECK(port_in(0x20c) == ((first ^ 0x80) & 0x80) + 0x3c);
        CHECK(port_in(0x20c) == (first & 0x80) + 0x3c);
        port_out(0x20f, 0x00);
        CHECK(port_in(0x20c) == 0x3c);
        CHECK(emu_state(0x00, 0x00, 0x03, 0));
    }

    /* a read of 2xE, with 2xF bit 7 and nothing of 45h */
    port_out(0x20e, 0x99);
    CHECK((port_in(0x20e) == 0x99) && emu_state(0x00, 0x00, 0x03, 0));
    port_out(0x20f, 0x80);
    CHECK((port_in(0x20e) == 0x99) && emu_state(0x00, 0x00, 0x83, 1));
    /* the enable cleared: flag and line stay */
    port_out(0x20f, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x83, 1));
    reg8(0x45, 0x20);
    reg8(0x45, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x83, 1));
    emu_clear();
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    /* a read without the enable brings nothing, also when enabled later */
    CHECK((port_in(0x20e) == 0x99) && emu_state(0x00, 0x00, 0x03, 0));
    port_out(0x20f, 0x80);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    port_out(0x20f, 0x00);

    /* 2xF bit 1 is 2x0 bit 3 */
    port_out(0x200, 0x00);
    CHECK(port_in(0x20f) == 0x01);
    port_out(0x200, 0x08);
    CHECK(port_in(0x20f) == 0x03);

    /* The general purpose registers at 2A0h and 2A1h: address bits 9-8 in
       59h, the rest in 2xB index 3 and 4. */
    port_out(0x303, 0x59);
    compat = port_in(0x305);
    reg8(0x59, (compat & 0xf0) | 0x0a);
    port_out(0x20f, 0x03);
    port_out(0x20b, 0xa0);
    port_out(0x20f, 0x04);
    port_out(0x20b, 0xa1);
    CHECK((test_gp_count == 2) && (test_gp_ports[0] == 0x2a0) && (test_gp_ports[1] == 0x2a1));
    /* the side written through 2xB is read at the address, and the other way */
    port_out(0x20f, 0x01);
    port_out(0x20b, 0x5a);
    port_out(0x20f, 0x02);
    port_out(0x20b, 0xa5);
    port_out(0x20f, 0x40);
    CHECK((gus_gp_read(0x2a0, gus) == 0x5a) && (gus_gp_read(0x2a1, gus) == 0xa5));
    gus_gp_write(0x2a0, 0xc3, gus);
    gus_gp_write(0x2a1, 0x3c, gus);
    port_out(0x20f, 0x41);
    CHECK(port_in(0x20b) == 0xc3);
    port_out(0x20f, 0x42);
    CHECK(port_in(0x20b) == 0x3c);
    /* none of that was enabled: no flag, and none when enabled afterwards */
    port_out(0x20f, 0x58);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    /* register 1 with 2xF bit 3: a read is bit 4 of the 2xF read, a write bit 3 */
    gus_gp_read(0x2a0, gus);
    CHECK(emu_state(0x00, 0x00, 0x13, 1));
    gus_gp_write(0x2a0, 0x11, gus);
    CHECK(emu_state(0x00, 0x00, 0x1b, 1));
    /* the enables and the access bit cleared: flag and line stay */
    port_out(0x20f, 0x40);
    CHECK(emu_state(0x00, 0x00, 0x1b, 1));
    port_out(0x20f, 0x08);
    CHECK(emu_state(0x00, 0x00, 0x1b, 1));
    emu_clear();
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    /* register 2 with 2xF bit 4: a write is bit 5, a read bit 6 */
    port_out(0x20f, 0x50);
    gus_gp_write(0x2a1, 0x22, gus);
    CHECK(emu_state(0x00, 0x00, 0x23, 1));
    gus_gp_read(0x2a1, gus);
    CHECK(emu_state(0x00, 0x00, 0x63, 1));
    emu_clear();
    /* each with the other one's enable: nothing */
    port_out(0x20f, 0x50);
    gus_gp_read(0x2a0, gus);
    gus_gp_write(0x2a0, 0x12, gus);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    port_out(0x20f, 0x48);
    gus_gp_read(0x2a1, gus);
    gus_gp_write(0x2a1, 0x12, gus);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    /* without the access bit the addresses are not the card's */
    port_out(0x20f, 0x18);
    CHECK((gus_gp_read(0x2a0, gus) == 0xff) && (gus_gp_read(0x2a1, gus) == 0xff));
    gus_gp_write(0x2a0, 0x56, gus);
    CHECK(emu_state(0x00, 0x00, 0x03, 0));
    port_out(0x20f, 0x41);
    CHECK(port_in(0x20b) == 0x12);

    /* the addresses follow 59h */
    reg8(0x59, (compat & 0xf0) | 0x0f);
    CHECK((test_gp_count == 2) && (test_gp_ports[0] == 0x3a0) && (test_gp_ports[1] == 0x3a1));
    port_out(0x20f, 0x00);

    /* The interrupt control register with its line selections locked (59h
       bit 4 clear): the selections stay, bit 7 is taken, and the emulation
       interrupts go to NMI and not to the IRQ. Gravis' IWSBOS sets the card
       up this way and then tests its NMI handler with a write to 2x6 (the
       programmer's guide, "ICMPTI" and "UICI"). */
    reg8(0x59, 0x0f);
    port_out(0x200, 0x48);
    /* the card, its selections 04h: 1Bh reads 04h, 5Bh 44h, 9Bh 84h, DBh C4h */
    port_out(0x20b, 0x1b);
    CHECK(port_in(0x20b) == 0x2c);
    port_out(0x20b, 0x5b);
    CHECK(port_in(0x20b) == 0x6c);
    port_out(0x20b, 0x9b);
    CHECK(port_in(0x20b) == 0xac);
    port_out(0x20b, 0xdb);
    CHECK(port_in(0x20b) == 0xec);
    port_out(0x20b, 0xc4);
    CHECK((port_in(0x20b) == 0xec) && (test_codec_irq == 7));
    port_out(0x200, 0x08);
    test_nmis = 0;
    reg8(0x45, 0x20);
    port_out(0x206, 0x01);
    CHECK((test_nmis == 1) && (port_in(0x206) == 0x10) && (port_in(0x208) == 0x08) && !test_irq_lines);
    reg8(0x45, 0x00);
    /* the MIDI port is with channel 1 now (bit 6) */
    port_out(0x300, 0x20);
    CHECK(test_irq_lines == (1 << 7));
    port_out(0x300, 0x03);
    port_out(0x300, 0x00);
    /* and back */
    port_out(0x200, 0x48);
    port_out(0x20b, 0x07);
    CHECK(port_in(0x20b) == 0x2c);
    port_out(0x200, 0x08);
    reg8(0x45, 0x20);
    port_out(0x206, 0x01);
    CHECK((test_nmis == 1) && emu_state(0x10, 0x08, 0x03, 1));
    reg8(0x45, 0x00);
    port_out(0x300, 0x20);
    CHECK(test_irq_lines == (1 << 11));
    port_out(0x300, 0x03);
    port_out(0x300, 0x00);
    /* the DMA control register the same way */
    port_out(0x20b, 0x47);
    CHECK((port_in(0x20b) & 0xc0) == 0x40);
    port_out(0x20b, 0x07);
    CHECK((port_in(0x20b) & 0xc0) == 0x00);
    /* with the bit set all of a write is taken (the card: 1Bh reads 1Bh) */
    reg8(0x59, 0x1f);
    port_out(0x200, 0x48);
    port_out(0x20b, 0x1b);
    CHECK(port_in(0x20b) == 0x1b);
    port_out(0x20b, 0x2c);
    CHECK(port_in(0x20b) == 0x2c);
    port_out(0x200, 0x08);
    reg8(0x59, compat);
    gus->type = GUS_CLASSIC;
    card_reset();
}

/* The GF1's side of the same: what a flag comes up with and what the IRQ
   line does is as on the InterWave (interwave_emulation()), what takes a
   flag down is not. Step for step as on a real UltraSound (board 3.7) with
   Gravis' ULTRINIT run (channel 1 on IRQ 7, channel 2 on IRQ 11), the lines
   masked at the PC's interrupt controllers and read there:

   - the data flag (2x8 bit 0, 2x6 bit 4) falls with a read of the AdLib
     data register, and with nothing else;
   - the flags of the writes to 2x6 and 2xC fall with 45h bit 5;
   - the board's 2xE read interrupt (2xF bit 7; bit 7 of the 2xF read) falls
     with a read of 2xE while the enable is off, and with nothing else. */
static void
gf1_emulation(void)
{
    uint8_t first;

    card_reset();
    gus->type = GUS_CLASSIC_37;
    port_out(0x20f, 0x00);
    port_out(0x200, 0x48);
    port_out(0x20b, 0x2c);
    port_out(0x200, 0x08);
    reg8(0x45, 0x00);
    timer_start(0x00);
    timer_start(0x80);
    port_in(0x20e);
    port_in(0x209);
    port_out(0x208, 0x00);
    gus_update_int_status(gus);
    CHECK(emu_state(0x00, 0x00, 0x02, 0));

    /* the AdLib data flag */
    port_out(0x208, 0x01);
    port_out(0x209, 0x33);
    CHECK(emu_state(0x00, 0x00, 0x02, 0));
    reg8(0x45, 0x02);
    CHECK(emu_state(0x00, 0x00, 0x02, 0));
    port_out(0x209, 0x44);
    CHECK(emu_state(0x10, 0x01, 0x02, 1));
    port_in(0x20a);
    reg8(0x45, 0x00);
    CHECK(emu_state(0x10, 0x01, 0x02, 1));
    reg8(0x45, 0x02);
    timer_start(0x80);
    CHECK(emu_state(0x10, 0x01, 0x02, 1));
    CHECK((port_in(0x209) == 0x44) && emu_state(0x00, 0x00, 0x02, 0));
    port_out(0x208, 0x01);
    port_out(0x209, 0x55);
    reg8(0x45, 0x00);
    CHECK((port_in(0x209) == 0x55) && emu_state(0x00, 0x00, 0x02, 0));

    /* the Sound Blaster flags */
    port_out(0x206, 0x00);
    port_out(0x20c, 0x5a);
    CHECK(emu_state(0x00, 0x00, 0x02, 0));
    reg8(0x45, 0x20);
    CHECK(emu_state(0x00, 0x00, 0x02, 0));
    port_out(0x206, 0x00);
    CHECK(emu_state(0x10, 0x08, 0x02, 1));
    port_in(0x209);
    port_in(0x20c);
    port_in(0x20e);
    CHECK(emu_state(0x10, 0x08, 0x02, 1));
    reg8(0x45, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x02, 0));
    reg8(0x45, 0x20);
    port_out(0x20c, 0x5a);
    CHECK(emu_state(0x10, 0x10, 0x02, 1));
    port_in(0x20c);
    port_out(0x20d, 0x5a);
    CHECK(emu_state(0x10, 0x10, 0x02, 1));
    reg8(0x45, 0x02);
    CHECK(emu_state(0x00, 0x00, 0x02, 0));
    reg8(0x45, 0x00);

    /* the 2xE read */
    port_out(0x20f, 0x80);
    port_in(0x20e);
    CHECK(emu_state(0x00, 0x00, 0x82, 1));
    reg8(0x45, 0x20);
    reg8(0x45, 0x00);
    port_out(0x20f, 0x00);
    CHECK(emu_state(0x00, 0x00, 0x82, 1));
    emu_clear();
    port_out(0x20e, 0x99);
    CHECK(emu_state(0x00, 0x00, 0x82, 1));
    CHECK((port_in(0x20e) == 0x99) && emu_state(0x00, 0x00, 0x02, 0));

    /* with a timer's interrupt: each goes its own way */
    reg8(0x46, 0xff);
    run_us(1000);
    reg8(0x45, 0x06);
    port_out(0x208, 0x01);
    port_out(0x209, 0x66);
    timer_start(0x01);
    run_us(1000);
    CHECK(emu_state(0x14, 0xc5, 0x02, 1));
    port_out(0x208, 0x01);
    port_in(0x209);
    CHECK(emu_state(0x04, 0xc4, 0x02, 1));
    reg8(0x45, 0x02);
    CHECK(emu_state(0x00, 0xc0, 0x02, 0));
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x45, 0x00);
    port_out(0x208, 0x00);

    /* 2xF bit 1 is 2x0 bit 3 */
    port_out(0x200, 0x00);
    CHECK(port_in(0x20f) == 0x00);
    port_out(0x200, 0x08);
    CHECK(port_in(0x20f) == 0x02);

    /* The GF1's reset bit (4Ch bit 0) takes 45h down, with the flags it
       enables and the timers: the card reads 22h, 10h and 09h from 45h, 2x6
       and 2x8 before and 00h from all three while the bit is clear and
       after; a write to 2x6 then raises nothing, and a timer that ran with
       its interrupt (04h, C4h) is quiet 3 ms after the reset. */
    reg8(0x45, 0x22);
    port_out(0x208, 0x01);
    port_out(0x209, 0x44);
    port_out(0x206, 0x00);
    CHECK((global8(0x45) == 0x22) && (port_in(0x206) == 0x10) && (port_in(0x208) == 0x09));
    reg8(0x4c, 0x00);
    CHECK((global8(0x45) == 0x00) && (port_in(0x206) == 0x00) && (port_in(0x208) == 0x00));
    reg8(0x4c, 0x01);
    CHECK((global8(0x45) == 0x00) && (port_in(0x206) == 0x00) && (port_in(0x208) == 0x00));
    port_out(0x206, 0x00);
    CHECK((port_in(0x206) == 0x00) && (port_in(0x208) == 0x00) && !test_irq_lines);
    port_in(0x209);
    reg8(0x4c, 0x03);
    reg8(0x46, 0xf0);
    run_us(2000);
    reg8(0x45, 0x04);
    timer_start(0x80);
    timer_start(0x01);
    run_us(3000);
    CHECK((port_in(0x206) == 0x04) && (port_in(0x208) == 0xc4));
    reg8(0x4c, 0x00);
    CHECK((port_in(0x206) == 0x00) && (port_in(0x208) == 0x00) && (global8(0x45) == 0x00));
    reg8(0x4c, 0x01);
    run_us(3000);
    CHECK((port_in(0x206) == 0x00) && (port_in(0x208) == 0x00) && (global8(0x45) == 0x00));
    reg8(0x4c, 0x03);

    /* 2xC with 2xF bit 5, as on the InterWave */
    port_out(0x20d, 0xc3);
    CHECK(port_in(0x20c) == 0xc3);
    port_out(0x20f, 0x20);
    first = port_in(0x20c);
    CHECK((first & 0x7f) == 0x43);
    CHECK(port_in(0x20c) == (first ^ 0x80));
    port_out(0x20d, 0xc3);
    CHECK(port_in(0x20c) == first);
    port_out(0x20f, 0x00);
    CHECK((port_in(0x20c) == 0xc3) && (port_in(0x20c) == 0xc3));
    port_out(0x20f, 0x20);
    CHECK(port_in(0x20c) == (first ^ 0x80));
    port_out(0x20f, 0x00);

    /* sent to NMI (bit 7 of the interrupt control register) they leave
       the IRQ line alone */
    port_out(0x200, 0x48);
    port_out(0x20b, 0xac);
    port_out(0x200, 0x08);
    test_nmis = 0;
    reg8(0x45, 0x20);
    port_out(0x206, 0x00);
    CHECK((test_nmis == 1) && (port_in(0x206) == 0x10) && (port_in(0x208) == 0x08) && !test_irq_lines);
    reg8(0x45, 0x00);
    port_out(0x200, 0x48);
    port_out(0x20b, 0x00);
    port_out(0x200, 0x08);

    gus->type = GUS_CLASSIC;
    card_reset();
}

/* A global register of 16 bits, read at 3x4 and 3x5. */
static uint16_t
global16(const uint8_t reg)
{
    port_out(0x303, reg);

    return port_in(0x304) | (port_in(0x305) << 8);
}

/* The InterWave's global registers, written with four patterns and read
   back on a real UltraSound PnP: several that the GF1 only takes writes to
   read back, some have fewer bits than were kept here, and an index with
   nothing to read gives the index itself. The mix control register (2x0)
   reads back as well, in both modes. */
static void
interwave_globals(void)
{
    static const struct {
        uint8_t  reg;
        uint8_t  wide;
        uint16_t put[4];
        uint16_t got[4];
    } regs[] = {
        { 0x42, 1, { 0x0000, 0xffff, 0xa5a5, 0x5a5a }, { 0x0000, 0xffff, 0xa5a5, 0x5a5a } },
        { 0x43, 1, { 0x0000, 0xffff, 0xa5a5, 0x5a5a }, { 0x0000, 0xffff, 0xa5a5, 0x5a5a } },
        { 0x44, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0x0f, 0x05, 0x0a }         },
        { 0x45, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0x3f, 0x25, 0x1a }         },
        { 0x46, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0xff, 0xa5, 0x5a }         },
        { 0x47, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0xff, 0xa5, 0x5a }         },
        { 0x48, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x48, 0x48, 0x48, 0x48 }         },
        { 0x4a, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x4a, 0x4a, 0x4a, 0x4a }         },
        { 0x4b, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x40, 0x5f, 0x45, 0x5a }         },
        { 0x4d, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x4d, 0x4d, 0x4d, 0x4d }         },
        { 0x4e, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x4e, 0x4e, 0x4e, 0x4e }         },
        { 0x4f, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x4f, 0x4f, 0x4f, 0x4f }         },
        { 0x50, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0xff, 0xa5, 0x5a }         },
        { 0x53, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0x0f, 0x05, 0x0a }         },
        { 0x54, 1, { 0x0000, 0xffff, 0xa5a5, 0x5a5a }, { 0x5454, 0x5454, 0x5454, 0x5454 } },
        { 0x55, 1, { 0x0000, 0xffff, 0xa5a5, 0x5a5a }, { 0x5555, 0x5555, 0x5555, 0x5555 } },
        { 0x56, 1, { 0x0000, 0xffff, 0xa5a5, 0x5a5a }, { 0x5656, 0x5656, 0x5656, 0x5656 } },
        /* bit 9, the enable of the DMA interleave, on its own */
        { 0x57, 1, { 0x0200, 0xfdff, 0xa5a5, 0x585a }, { 0x0200, 0x05ff, 0x05a5, 0x005a } },
        { 0x58, 1, { 0x0000, 0xffff, 0xa5a5, 0x5a5a }, { 0x0000, 0xffff, 0xa5a5, 0x5a5a } },
        { 0x5c, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0xff, 0xa5, 0x5a }         },
        { 0x5d, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0xff, 0xa5, 0x5a }         },
        { 0x5e, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x5e, 0x5e, 0x5e, 0x5e }         },
        { 0x5f, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0x00, 0x00, 0x00 }         },
        { 0x60, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x00, 0x83, 0x81, 0x02 }         },
        { 0x61, 0, { 0x00, 0xff, 0xa5, 0x5a },         { 0x61, 0x61, 0x61, 0x61 }         }
    };
    static const uint8_t mix_put[] = { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0xff, 0x0c };

    card_reset();
    card_is_interwave();
    gus_iw_power_on(gus);

    for (int mode = 0; mode < 2; mode++) {
        reg8(0x19, mode);
        for (unsigned i = 0; i < (sizeof(regs) / sizeof(regs[0])); i++) {
            for (int p = 0; p < 4; p++) {
                uint16_t want = regs[i].got[p];

                /* the memory address has 24 bits in the enhanced mode */
                if ((regs[i].reg == 0x44) && mode)
                    want = regs[i].put[p];
                if (regs[i].wide) {
                    reg16(regs[i].reg, regs[i].put[p]);
                    CHECK(global16(regs[i].reg) == want);
                } else {
                    reg8(regs[i].reg, regs[i].put[p]);
                    CHECK(global8(regs[i].reg) == want);
                }
            }
            if (regs[i].wide)
                reg16(regs[i].reg, 0x0000);
            else
                reg8(regs[i].reg, 0x00);
        }
        CHECK((global8(0x40) == 0x40) && (global8(0x62) == 0x62) && (global8(0x7f) == 0x7f));

        /* the mix control register (2x0) reads back without its bit 7 */
        for (unsigned i = 0; i < sizeof(mix_put); i++) {
            port_out(0x200, mix_put[i]);
            CHECK(port_in(0x200) == (mix_put[i] & 0x7f));
        }
        port_out(0x200, 0x08);

        /* the memory address as it stands: three reads with auto-increment
           (53h bit 0), then across the end of the low word, then without */
        reg8(0x53, 0x01);
        reg16(0x43, 0x0021);
        reg8(0x44, 0x00);
        port_in(0x307);
        port_in(0x307);
        port_in(0x307);
        CHECK((global16(0x43) == 0x0024) && (global8(0x44) == 0x00));
        reg16(0x43, 0xfffe);
        port_in(0x307);
        port_in(0x307);
        port_in(0x307);
        CHECK((global16(0x43) == 0x0001) && (global8(0x44) == 0x01));
        reg8(0x53, 0x00);
        reg16(0x43, 0x0021);
        reg8(0x44, 0x00);
        port_in(0x307);
        port_in(0x307);
        CHECK(global16(0x43) == 0x0021);

        /* DMA from the card's memory on a 16-bit channel: 42h reads the
           address as it runs, 128 words on; at the end 41h has its bit 6
           once and the enable bit is down */
        for (int i = 0; i < 8; i++)
            poke(0x2000 + i, 0x35 + (7 * i));
        test_dma_got_count = 0;
        test_dma_want      = 128;
        gus->dma           = 7;
        reg8(0x50, 0x00);
        reg16(0x42, 0x0100);
        CHECK(global16(0x42) == 0x0100);
        reg8(0x41, 0x27);
        CHECK((test_dma_got_count == 128) && (test_dma_got[0] == 0x3c35) && (test_dma_got[3] == 0x665f));
        run_frames(8);
        CHECK((global16(0x42) == 0x0108) && (global8(0x50) == 0x00));
        CHECK(port_in(0x206) & 0x80);
        CHECK(global8(0x41) == 0x66);
        CHECK(global8(0x41) == 0x26);
        reg8(0x41, 0x00);
        CHECK(global16(0x42) == 0x0108);
        reg16(0x42, 0x0000);
    }

    /* the upper four bits of the memory address are the enhanced mode's */
    reg8(0x19, 0x01);
    reg8(0x44, 0xa5);
    CHECK(global8(0x44) == 0xa5);
    reg8(0x19, 0x00);
    CHECK(global8(0x44) == 0x05);
    reg8(0x19, 0x01);
    CHECK(global8(0x44) == 0x05);
    reg8(0x19, 0x00);
    reg8(0x44, 0xf5);
    CHECK(global8(0x44) == 0x05);
    reg8(0x19, 0x01);
    CHECK(global8(0x44) == 0x05);
    reg8(0x44, 0x00);
    reg8(0x19, 0x00);

    /* the jumper register behind 2xB has two bits */
    port_out(0x20f, 0x06);
    port_out(0x20b, 0x5a);
    CHECK(port_in(0x20b) == 0x02);
    port_out(0x20b, 0xa5);
    CHECK(port_in(0x20b) == 0x04);
    port_out(0x20b, 0x06);
    CHECK(port_in(0x20b) == 0x06);
    port_out(0x20f, 0x00);

    /* The register read mode (5Bh bit 3): 2xF reads what was written to
       it, and the AdLib data register reads the timers' control bits, which
       do not take bit 7. */
    reg8(0x45, 0x00);
    reg8(0x5b, global8(0x5b) | 0x08);
    port_out(0x20f, 0x47);
    CHECK(port_in(0x20f) == 0x47);
    timer_start(0x63);
    CHECK(port_in(0x209) == 0x63);
    timer_start(0x80);
    CHECK(port_in(0x209) == 0x63);
    timer_start(0x00);
    timer_start(0x80);
    reg8(0x5b, global8(0x5b) & ~0x08);
    port_out(0x20f, 0x00);
    CHECK(port_in(0x20f) == 0x03);

    gus->type = GUS_CLASSIC;
    card_reset();
}

/* The InterWave's synthesizer goes into its codec where the AUX1 pins are,
   when I17 bit 1 of the codec says so: with the bit clear a real UltraSound
   PnP has nothing of it on its line output (86 dB down), nor in a recording
   of the codec's AUX1 input or of its mixer's output. */
static void
interwave_synth_switch(void)
{
    double   aux_l;
    double   aux_r;
    uint64_t was;

    card_reset();
    port_out(0x200, 0x08);
    card_is_interwave();
    reg8(0x19, 0x00);
    /* through the codec's mixer this time, the output attenuation at 0 dB as
       the InterWave's set-up fills it in */
    gus->dac_direct              = 0;
    iw_vols_5bits_master_gain[0] = 65536.0;
    gus->ad1848.regs[25] = gus->ad1848.regs[27] = 0x00;

    gus->ad1848.regs[17] = 0x02;
    CHECK(level_of(0, 0x40, 0x400) > 1000);
    gus->ad1848.regs[17] = 0x00;
    CHECK(level_of(0, 0x40, 0x400) == 0);

    /* the ADC's side of it, at the frame rate: the synthesizer's words as
       they are */
    gus->ad1848.timer_latch = gus->samp_latch;
    gus->ad1848.iw_mode3    = 0;
    gus->out_l              = 1000;
    gus->out_r              = -2000;
    gus_iw_aux1_frame(gus);
    gus_iw_aux1_in(gus, &aux_l, &aux_r);
    CHECK((aux_l == 0.0) && (aux_r == 0.0));
    gus->ad1848.regs[17] = 0x02;
    gus_iw_aux1_in(gus, &aux_l, &aux_r);
    CHECK((aux_l == 1000.0) && (aux_r == -2000.0));

    /* A recording at half the frame rate, 22.05 kHz: the card's ADC against
       the same tones recorded at 44.1 kHz, at these fractions of the record
       rate. What is above half of it would fold into the recording. */
    was                     = tsc;
    tsc                     = gus->samp_timer.ts_integer;
    gus->ad1848.timer_latch = 2 * gus->samp_latch;
    for (int tone = 0; tone < 7; tone++) {
        static const double of_rate[7] = { 0.0, 0.25, 0.406, 0.45, 0.494, 0.55, 0.672 };
        static const double card_db[7] = { 0.0, -0.1, 0.0, 0.1, -3.6, -83.0, -64.0 };
        double              sum        = 0.0;
        double              db;

        /* 1000 frames hold a whole number of periods of each */
        for (int n = 0; n < 2000; n++) {
            gus->out_l = gus->out_r = (int32_t) lrint(10000.0 * cos(M_PI * of_rate[tone] * (double) n));
            gus_iw_aux1_frame(gus);
            gus_iw_aux1_in(gus, &aux_l, &aux_r);
            if (n >= 1000)
                sum += aux_l * aux_l;
        }
        db = 10.0 * log10(((tone == 0) ? 1.0 : 2.0) * (sum / 1000.0) / 1e8);
        if (card_db[tone] < -60.0)
            CHECK(db < -60.0);
        else
            CHECK(fabs(db - card_db[tone]) < ((tone == 4) ? 2.5 : 0.5));
    }

    /* between two frames the ADC gets what lies between their words: a ramp
       of 10 a frame, a quarter, a half and all of a frame on */
    for (int n = 0; n < 2000; n++) {
        gus->out_l = gus->out_r = 10 * n;
        gus_iw_aux1_frame(gus);
    }
    for (int quarter = 0; quarter <= 4; quarter++) {
        double at_start;

        tsc = gus->samp_timer.ts_integer - (gus->frame_latch >> 32);
        gus_iw_aux1_in(gus, &at_start, &aux_r);
        tsc = gus->samp_timer.ts_integer - (((4 - quarter) * (gus->frame_latch >> 32)) / 4);
        gus_iw_aux1_in(gus, &aux_l, &aux_r);
        CHECK(fabs((aux_l - at_start) - (2.5 * (double) quarter)) < 0.1);
    }
    tsc = was;

    gus->out_l = gus->out_r = 0;
    gus->ad1848.regs[17]    = 0x00;
    gus->ad1848.timer_latch = 0;
    gus->dac_direct         = 1;
    gus->iw_bank_mask[0]    = 0;
    gus->type               = GUS_CLASSIC;
    card_reset();
    run_frames(200);
}

/* The InterWave's memory is four banks, which its DRAM configuration (52h
   bits 3-0) puts one after the other, each as long as the configuration
   names it; the address goes to the bank as it is. What a real UltraSound
   PnP with 256 KB, 256 KB, 1 MB and 1 MB shows: with 0Ch the banks are 4 MB
   apart and repeat what they hold; with 06h (as Gravis' IWINIT leaves it)
   and the others the same cells are found where the table says; the GF1
   mode goes the same way and reads 00h behind the last bank; a reset of the
   synthesizer leaves the register alone; DMA, the LFOs' data and a voice's
   samples go through the same layout. The test's card is a classic one,
   told to be such an InterWave here, with memory for the four banks. */
static void
interwave_memory(void)
{
    static const uint8_t data[8] = { 0x35, 0x32, 0x3b, 0x20, 0x29, 0x16, 0x1f, 0x04 };
    const uint32_t       kb      = 1024;
    const uint32_t       mb      = 1024 * 1024;
    uint8_t *const       ram     = gus->ram;
    const uint32_t       end     = gus->gus_end_ram;
    int32_t              l;
    int32_t              r;

    card_reset();
    /* the DMA latch, as a classic card takes it: DMA 7 */
    port_out(0x200, 0x0b);
    port_out(0x20b, 0x45);
    gus->ram             = calloc(1, 16 * mb);
    gus->gus_end_ram     = 16 * mb;
    gus->type            = GUS_INTERWAVE;
    gus->iw_bank_mask[0] = gus->iw_bank_mask[1] = 0x3ffff;
    gus->iw_bank_mask[2] = gus->iw_bank_mask[3] = 0xfffff;
    gus_iw_power_on(gus);
    reg8(0x19, 0x01);

    /* the banks 4 MB apart, a marker in every quarter megabyte there is */
    reg16(0x52, 0x008c);
    poke24(0, 0x21);
    poke24(4 * mb, 0x29);
    for (uint32_t q = 0; q < 4; q++) {
        poke24((8 * mb) + (q * 256 * kb), 0x31 + q);
        poke24((12 * mb) + (q * 256 * kb), 0x39 + q);
    }
    CHECK(peek24(256 * kb) == 0x21);
    CHECK(peek24((4 * mb) - (256 * kb)) == 0x21);
    CHECK(peek24(5 * mb) == 0x29);
    CHECK(peek24((8 * mb) + (768 * kb)) == 0x34);
    CHECK(peek24(9 * mb) == 0x31);
    CHECK(peek24((15 * mb) + (256 * kb)) == 0x3a);

    /* 06h: 256 KB, 256 KB, 1 MB, 1 MB */
    reg16(0x52, 0x0086);
    CHECK(peek24(0) == 0x21);
    CHECK(peek24(256 * kb) == 0x29);
    CHECK(peek24(512 * kb) == 0x33);
    CHECK(peek24(768 * kb) == 0x34);
    CHECK(peek24(mb) == 0x31);
    CHECK(peek24(mb + (256 * kb)) == 0x32);
    CHECK(peek24(mb + (512 * kb)) == 0x3b);
    CHECK(peek24(2 * mb) == 0x39);
    CHECK(peek24((2 * mb) + (256 * kb)) == 0x3a);
    /* 02h: four of 256 KB */
    reg16(0x52, 0x0082);
    CHECK(peek24(256 * kb) == 0x29);
    CHECK(peek24(512 * kb) == 0x33);
    CHECK(peek24(768 * kb) == 0x3c);
    /* 04h: 256 KB and three of 1 MB */
    reg16(0x52, 0x0084);
    CHECK(peek24(256 * kb) == 0x29);
    CHECK(peek24(mb) == 0x29);
    CHECK(peek24(mb + (256 * kb)) == 0x32);
    CHECK(peek24(2 * mb) == 0x31);
    CHECK(peek24((2 * mb) + (256 * kb)) == 0x3a);
    CHECK(peek24(3 * mb) == 0x39);
    /* 05h: 256 KB, 256 KB, 1 MB */
    reg16(0x52, 0x0085);
    CHECK(peek24(512 * kb) == 0x33);
    CHECK(peek24(mb) == 0x31);
    CHECK(peek24(mb + (256 * kb)) == 0x32);
    /* 08h and 09h: two and four of 1 MB */
    reg16(0x52, 0x0088);
    CHECK(peek24(768 * kb) == 0x21);
    CHECK(peek24(mb) == 0x29);
    reg16(0x52, 0x0089);
    CHECK(peek24(mb) == 0x29);
    CHECK(peek24((2 * mb) + (512 * kb)) == 0x33);
    CHECK(peek24((3 * mb) + (768 * kb)) == 0x3c);
    /* 0Bh: two of 4 MB */
    reg16(0x52, 0x008b);
    CHECK(peek24((4 * mb) - (256 * kb)) == 0x21);
    CHECK(peek24(4 * mb) == 0x29);
    /* 01h: two of 256 KB, and 00h: one */
    reg16(0x52, 0x0081);
    CHECK(peek24(0) == 0x21);
    CHECK(peek24(256 * kb) == 0x29);

    /* the GF1 mode: the same layout; behind the last bank 00h is read and
       nothing written */
    reg16(0x52, 0x0086);
    reg8(0x19, 0x00);
    CHECK(peek(0x00000) == 0x21);
    CHECK(peek(0x40000) == 0x29);
    CHECK(peek(0x80000) == 0x33);
    CHECK(peek(0xc0000) == 0x34);
    reg16(0x52, 0x0081);
    CHECK(peek(0x40000) == 0x29);
    CHECK(peek(0x80000) == 0x00);
    CHECK(peek(0xc0000) == 0x00);
    reg16(0x52, 0x0080);
    CHECK(peek(0x00000) == 0x21);
    CHECK(peek(0x40000) == 0x00);
    poke(0x00020, 0x71);
    poke(0x40020, 0x72);
    CHECK(peek(0x00020) == 0x71);
    CHECK(peek(0x40020) == 0x00);
    reg8(0x19, 0x01);
    reg16(0x52, 0x008c);
    CHECK(peek24(0x20) == 0x71);
    CHECK(peek24((4 * mb) + 0x20) == 0x00);

    /* a reset of the synthesizer leaves the register as it is */
    reg16(0x52, 0x0086);
    reg8(0x4c, 0x00);
    run_frames(2);
    port_out(0x303, 0x52);
    CHECK((port_in(0x304) | (port_in(0x305) << 8)) == 0x0086);
    reg8(0x4c, 0x01);
    run_frames(2);
    port_out(0x303, 0x52);
    CHECK((port_in(0x304) | (port_in(0x305) << 8)) == 0x0086);
    reg8(0x4c, 0x03);
    CHECK(peek(0x40000) == 0x29);

    /* DMA on a 16-bit channel. The GF1 mode, word 8000h of the second and
       of the third 256 KB: the second bank's 10000h, the third's 90000h.
       The enhanced mode, word 110000h: byte 220000h, the fourth bank's
       20000h. */
    test_dma_data = data;
    test_dma_len  = sizeof(data);
    test_dma_wide = 1;
    test_dma_pos  = 0;
    reg16(0x42, 0x4800);
    reg8(0x41, 0x21);
    run_frames(8);
    (void) global8(0x41);
    test_dma_pos = 0;
    reg16(0x42, 0x8800);
    reg8(0x41, 0x21);
    run_frames(8);
    (void) global8(0x41);
    reg8(0x19, 0x01);
    test_dma_pos = 0;
    reg8(0x50, 0x10);
    reg16(0x42, 0x1000);
    reg8(0x41, 0x21);
    run_frames(8);
    (void) global8(0x41);
    reg8(0x41, 0x00);
    reg16(0x52, 0x008c);
    for (unsigned i = 0; i < sizeof(data); i++) {
        CHECK(peek24((4 * mb) + 0x10000 + i) == data[i]);
        CHECK(peek24((8 * mb) + 0x90000 + i) == data[i]);
        CHECK(peek24((12 * mb) + 0x20000 + i) == data[i]);
    }
    CHECK(peek24(0x10000) == 0x00);
    CHECK(peek24(0x50000) == 0x00);

    /* the LFOs' data at 1 MB + 8000h with 06h is the third bank's 8000h:
       the volume LFO of voice 0 from 0 in steps of 400h reads 00h, 07h,
       0Fh, and its position goes back to where it came from */
    for (int i = 0; i < 32; i++)
        poke24((8 * mb) + 0x8000 + i, 0x00);
    poke24((8 * mb) + 0x8000 + 10, 0xff);
    poke24((8 * mb) + 0x8000 + 11, 0x1f);
    poke24((8 * mb) + 0x8000 + 1, 0x84);
    reg16(0x52, 0x0086);
    reg16(0x1a, (mb + 0x8000) >> 10);
    voice(0);
    reg8(0x15, 0x00);
    reg8(0x18, 0x00);
    reg8(0x19, 0x03);
    run_frames(64);
    CHECK(rd8(0x18) == 0x00);
    run_frames(64);
    CHECK(rd8(0x18) == 0x07);
    run_frames(64);
    CHECK(rd8(0x18) == 0x0f);
    reg8(0x19, 0x01);
    reg8(0x18, 0x00);
    reg16(0x1a, 0x0000);
    CHECK(peek24(mb + 0x8000 + 9) == 0x0c);
    reg16(0x52, 0x008c);
    CHECK(peek24((8 * mb) + 0x8000 + 9) == 0x0c);
    CHECK(peek24(0x8000 + 9) == 0x00);

    /* a voice on a sample of the second bank and of the third: there with
       06h, not with 0Ch, where the address is the first bank's 10000h */
    poke24((4 * mb) + 0x10000, 0x40);
    poke24((4 * mb) + 0x10001, 0x40);
    poke24((8 * mb) + 0x90000, 0x40);
    poke24((8 * mb) + 0x90001, 0x40);
    reg16(0x52, 0x0086);
    interwave_held(0x50000, 0, 0xfff, 0, &l, &r);
    CHECK(l == 16352);
    interwave_held(0x90000, 0, 0xfff, 0, &l, &r);
    CHECK(l == 16352);
    reg16(0x52, 0x008c);
    playing(&l, &r);
    CHECK(l == 0);
    interwave_held(0x50000, 0, 0xfff, 0, &l, &r);
    CHECK(l == 0);
    reg16(0x52, 0x0086);
    playing(&l, &r);
    CHECK(l == 16352);
    /* and in the GF1 mode */
    reg8(0x19, 0x00);
    interwave_held(0x90000, 0, 0xfff, 0, &l, &r);
    CHECK(l == 16352);
    reg16(0x52, 0x0081);
    playing(&l, &r);
    CHECK(l == 0);

    reg16(0x52, 0x0000);
    free(gus->ram);
    gus->ram         = ram;
    gus->gus_end_ram = end;
    for (int b = 0; b < 4; b++)
        gus->iw_bank_mask[b] = 0;
    gus->type = GUS_CLASSIC;
    port_out(0x200, 0x0b);
    port_out(0x20b, 0x00);
    port_out(0x200, 0x08);
    card_reset();
    run_frames(200);
}

/* Bytes put into the card's memory by DMA (register 41h: bit 0 go, bit 2
   16-bit channel, bit 5 IRQ at the end, bit 6 16-bit data, bit 7 invert;
   42h the address). The invert bit flips the top bit of every sample: of each
   byte of 8-bit data, of the high byte of 16-bit data. On a 16-bit channel
   the address counts words, and the registers afterwards read as on a real
   UltraSound (board 3.7, DMA 7); the 8-bit channel follows gf1.v. */
static void
dma_upload(void)
{
    static const uint8_t data[8] = { 0x35, 0x32, 0x3b, 0x20, 0x29, 0x16, 0x1f, 0x04 };
    static const struct {
        uint8_t latch; /* the card's DMA latch: 45h DMA 7, 41h DMA 1 */
        uint8_t ctrl;
        uint8_t even; /* what the bytes at even and at odd addresses are flipped by */
        uint8_t odd;
    } cases[] = {
        { 0x45, 0x25, 0x00, 0x00 },
        { 0x45, 0xa5, 0x80, 0x80 },
        { 0x45, 0x65, 0x00, 0x00 },
        { 0x45, 0xe5, 0x00, 0x80 },
        { 0x41, 0x21, 0x00, 0x00 },
        { 0x41, 0xa1, 0x80, 0x80 },
        { 0x41, 0xe1, 0x00, 0x80 }
    };

    card_reset();
    for (unsigned c = 0; c < (sizeof(cases) / sizeof(cases[0])); c++) {
        const int      wide = !!(cases[c].ctrl & 4);
        const uint32_t at   = wide ? 0x2000 : 0x1000;

        for (uint32_t a = at - 2; a < (at + sizeof(data) + 2); a++)
            poke(a, 0xee);
        test_dma_data = data;
        test_dma_len  = sizeof(data);
        test_dma_pos  = 0;
        test_dma_wide = wide;
        port_out(0x200, 0x0b);
        port_out(0x20b, cases[c].latch);
        reg16(0x42, 0x0100);
        reg8(0x41, cases[c].ctrl);

        for (unsigned i = 0; i < sizeof(data); i++)
            CHECK(peek(at + i) == (data[i] ^ ((i & 1) ? cases[c].odd : cases[c].even)));
        CHECK(peek(at - 1) == 0xee);
        CHECK(peek(at + sizeof(data)) == 0xee);

        /* the end: IRQ in 2x6, and 41h reads its bit 6 once, without the go bit */
        run_frames(8);
        CHECK(port_in(0x206) & 0x80);
        CHECK(global8(0x41) == ((cases[c].ctrl & 0xbe) | 0x40));
        CHECK(global8(0x41) == (cases[c].ctrl & 0xbe));
        CHECK(!(port_in(0x206) & 0x80));
    }

    /* On the InterWave bit 2 is read-only and is the channel's width: a
       real UltraSound PnP on DMA 7 puts the data where a 16-bit channel
       puts it with the bit written clear, and reads 64h and 24h back. The
       test's card is a classic one, told to be an InterWave here. */
    port_out(0x200, 0x0b);
    port_out(0x20b, 0x45);
    card_is_interwave();
    for (uint32_t a = 0x2000 - 2; a < (0x2000 + sizeof(data) + 2); a++)
        poke(a, 0xee);
    test_dma_data = data;
    test_dma_len  = sizeof(data);
    test_dma_pos  = 0;
    test_dma_wide = 1;
    reg16(0x42, 0x0100);
    reg8(0x41, 0x21);
    for (unsigned i = 0; i < sizeof(data); i++)
        CHECK(peek(0x2000 + i) == data[i]);
    CHECK(peek(0x2000 - 1) == 0xee);
    CHECK(peek(0x2000 + sizeof(data)) == 0xee);
    run_frames(8);
    CHECK(global8(0x41) == 0x64);
    CHECK(global8(0x41) == 0x24);
    reg8(0x41, 0x00);
    CHECK(global8(0x41) == 0x04);
    gus->type = GUS_CLASSIC;

    port_out(0x200, 0x0b);
    port_out(0x20b, 0x00);
    port_out(0x200, 0x08);
}

/* The end of an upload, as a real UltraSound PnP shows it on DMA 7: the
   sampling control register (49h) neither shows nor takes it, 41h does
   (64h, then 24h). A second start that the DMA controller does not serve
   (its channel has reached its count) brings no second end, and its enable
   bit stays (41h reads 25h). gf1.v has the same acknowledge for the GF1: a
   read of 41h and nothing else. */
static void
dma_upload_end(void)
{
    static const uint8_t data[8] = { 0x35, 0x32, 0x3b, 0x20, 0x29, 0x16, 0x1f, 0x04 };

    card_reset();
    for (int iw = 0; iw < 2; iw++) {
        /* what the InterWave's read-only width bit adds on DMA 7 */
        const uint8_t wide = iw ? 0x04 : 0x00;

        port_out(0x200, 0x0b);
        port_out(0x20b, iw ? 0x45 : 0x41);
        if (iw)
            card_is_interwave();
        test_dma_data = data;
        test_dma_len  = sizeof(data);
        test_dma_pos  = 0;
        test_dma_wide = iw;
        reg16(0x42, 0x0100);
        reg8(0x41, 0x21);
        run_frames(8);
        CHECK(port_in(0x206) & 0x80);
        if (iw)
            CHECK(global8(0x49) == 0x00);
        else
            (void) global8(0x49);
        CHECK(port_in(0x206) & 0x80);
        CHECK(global8(0x41) == (0x60 | wide));
        CHECK(!(port_in(0x206) & 0x80));
        CHECK(global8(0x41) == (0x20 | wide));

        /* the second start: the controller has nothing more to hand over */
        reg8(0x41, 0x21);
        run_frames(8);
        CHECK(!(port_in(0x206) & 0x80));
        CHECK(!(global8(0x49) & 0x40));
        CHECK(global8(0x41) == (0x21 | wide));
        reg8(0x41, 0x00);
    }
    gus->type = GUS_CLASSIC;

    port_out(0x200, 0x0b);
    port_out(0x20b, 0x00);
    port_out(0x200, 0x08);
}

/* The MIDI port: what a real UltraSound (board 3.7) answers at its status
   port (3x0), its data port (3x1) and in the IRQ status (2x6, bit 0 transmit,
   bit 1 receive), with the card looping its MIDI output to its input (mix
   control bit 5). Status bits: 01h a byte has arrived, 02h the port takes a
   byte, 20h a byte was lost, 80h IRQ. */
static void
midi_port(void)
{
    static const uint8_t wire[]    = { 0x61, 0x61, 0x62, 0x61, 0x63, 0x31, 0x32, 0x11, 0x12 };
    static const uint8_t irqs[][3] = {
        /* control, status, 2x6 */
        { 0x00, 0x02, 0x00 }, /* no IRQ enabled, port idle */
        { 0x20, 0x82, 0x01 }, /* transmit IRQ on */
        { 0x00, 0x03, 0x00 }, /* off again, a byte has arrived meanwhile */
        { 0x80, 0x83, 0x02 }, /* receive IRQ on while it waits */
        { 0x00, 0x03, 0x00 }, /* off */
        { 0xa0, 0x83, 0x03 }, /* both on */
        { 0x03, 0x00, 0x00 }, /* reset */
        { 0x00, 0x02, 0x00 }  /* released */
    };

    port_out(0x200, 0x2b);
    port_out(0x300, 0x03);
    CHECK(port_in(0x300) == 0x00);
    port_out(0x300, 0x00);
    CHECK(port_in(0x300) == 0x02);
    CHECK((port_in(0x206) & 3) == 0);
    test_midi_sent = 0;

    /* one byte: the port takes another at once; the byte arrives when it is
       out, and stays in the data port */
    port_out(0x301, 0x61);
    CHECK(port_in(0x300) == 0x02);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x03);
    CHECK(port_in(0x301) == 0x61);
    CHECK(port_in(0x300) == 0x02);
    CHECK(port_in(0x301) == 0x61);

    /* a second byte waits until the first is out; only then the port is busy */
    port_out(0x301, 0x61);
    port_out(0x301, 0x62);
    CHECK(port_in(0x300) == 0x00);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x03);
    CHECK(port_in(0x301) == 0x61);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x03);
    CHECK(port_in(0x301) == 0x62);
    CHECK(port_in(0x300) == 0x02);

    /* a byte written to the busy port replaces the one that waits */
    port_out(0x301, 0x61);
    port_out(0x301, 0x62);
    port_out(0x301, 0x63);
    midi_byte_out();
    CHECK(port_in(0x301) == 0x61);
    midi_byte_out();
    CHECK(port_in(0x301) == 0x63);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x02);

    /* two bytes arrive and none is read: the second is lost. The first read
       takes the byte, the second the overrun bit. */
    port_out(0x301, 0x31);
    port_out(0x301, 0x32);
    midi_byte_out();
    midi_byte_out();
    CHECK(port_in(0x300) == 0x23);
    CHECK(port_in(0x301) == 0x31);
    CHECK(port_in(0x300) == 0x22);
    CHECK(port_in(0x301) == 0x31);
    CHECK(port_in(0x300) == 0x02);

    /* the IRQs: there while enabled, and a byte written to the idle port
       does not take the transmit IRQ away */
    for (int i = 0; i < 2; i++) {
        port_out(0x300, irqs[i][0]);
        CHECK(port_in(0x300) == irqs[i][1]);
        CHECK((port_in(0x206) & 3) == irqs[i][2]);
    }
    port_out(0x301, 0x11);
    CHECK(port_in(0x300) == 0x82);
    CHECK((port_in(0x206) & 3) == 0x01);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x83);
    CHECK((port_in(0x206) & 3) == 0x01);
    for (int i = 2; i < 4; i++) {
        port_out(0x300, irqs[i][0]);
        CHECK(port_in(0x300) == irqs[i][1]);
        CHECK((port_in(0x206) & 3) == irqs[i][2]);
    }
    CHECK(port_in(0x301) == 0x11);
    CHECK(port_in(0x300) == 0x02);
    CHECK((port_in(0x206) & 3) == 0x00);
    port_out(0x301, 0x12);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x83);
    CHECK((port_in(0x206) & 3) == 0x02);
    for (int i = 4; i < 8; i++) {
        port_out(0x300, irqs[i][0]);
        CHECK(port_in(0x300) == irqs[i][1]);
        CHECK((port_in(0x206) & 3) == irqs[i][2]);
    }
    CHECK(test_midi_sent == (int) sizeof(wire));
    CHECK(!memcmp(test_midi_wire, wire, sizeof(wire)));

    /* a byte written in reset is not sent, and after a reset while a byte is
       on its way nothing arrives; the data port keeps what it had */
    port_out(0x300, 0x03);
    port_out(0x301, 0x77);
    port_out(0x300, 0x00);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x02);
    port_out(0x301, 0x78);
    port_out(0x300, 0x03);
    port_out(0x300, 0x00);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x02);
    CHECK(port_in(0x301) == 0x12);
    CHECK(test_midi_sent == (int) sizeof(wire));

    /* without the loop nothing arrives */
    port_out(0x200, 0x0b);
    port_out(0x301, 0x5a);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x02);
    CHECK(port_in(0x301) == 0x12);

    /* The InterWave keeps 16 looped bytes for the reader, as a real
       UltraSound PnP does: the 17th is lost and sets the overrun bit, which
       the first read takes away. The test's card is a classic one, told to
       be an InterWave for these checks. */
    card_is_interwave();
    port_out(0x200, 0x2b);
    port_out(0x300, 0x03);
    port_out(0x300, 0x00);
    for (int c = 0; c < 16; c++) {
        port_out(0x301, 0x40 + c);
        midi_byte_out();
    }
    CHECK(port_in(0x300) == 0x03);
    port_out(0x301, 0x50);
    midi_byte_out();
    CHECK(port_in(0x300) == 0x23);
    for (int c = 0; c < 16; c++) {
        CHECK(port_in(0x301) == 0x40 + c);
        CHECK(port_in(0x300) == ((c < 15) ? 0x03 : 0x02));
    }
    CHECK(port_in(0x301) == 0x4f);
    port_out(0x300, 0x03);
    port_out(0x300, 0x00);
    gus->type = GUS_CLASSIC;
    port_out(0x200, 0x08);
}

/* A voice beyond the active count does not move and is not heard. */
static void
beyond_the_count(void)
{
    const int32_t level = level_of(0, 0x40, 0x400);
    uint32_t      pos;
    int32_t       l;
    int32_t       r;

    card_reset();
    for (int i = 0; i < 16; i++)
        poke(0x1000 + i, 0x40);
    voice(20);
    address(0x02, 0x1002, 0);
    address(0x04, 0x100a, 0);
    address(0x0a, 0x1003, 0);
    reg16(0x01, 0x400);
    reg16(0x09, 0xfff0);
    reg8(0x0c, 0);
    reg8(0x00, 0x08);
    pos = position();
    playing(&l, &r);
    CHECK(l == 0);
    CHECK(position() == pos);

    voices(21);
    run_frames(3);
    CHECK(position() != pos);
    playing(&l, &r);
    CHECK((l >= (level - 1)) && (l <= (level + 1)));

    reg16(0x09, 0);
    reg8(0x00, 0x03);
    voices(14);
    run_frames(2 * SOUND_RESAMPLE_TAPS);
}

int
main(void)
{
    device_t info = { 0 };

    /* 100 timer units to the microsecond */
    TIMER_USEC = 100ULL << 32;
    timer_init();

    info.local = GUS_CLASSIC;
    gus        = gus_init(&info);
    timer_set_callback(&gus->samp_timer, count_frame);
    /* The checks read the words the GF1 sends to its DAC; output_lowcut()
       has the output's low-cut in. */
    gus->dac_direct = 1;

    card_reset();
    wide_as_narrow();
    low_byte_counts();
    more_voices();
    fewer_voices();
    rest_positions();
    loop_ends();
    ramp_steps();
    stopped_voices();
    output_lowcut();
    card_output();
    midi_port();
    dma_upload();
    timers();
    dma_upload_end();
    voice_irqs();
    data_ports();
    interwave_voices();
    interwave_mix();
    interwave_ring();
    interwave_registers();
    interwave_effects();
    interwave_synth_switch();
    interwave_emulation();
    gf1_emulation();
    interwave_globals();
    interwave_memory();
    dac_holds();
    beyond_the_count();
    single_voices();
    mixes();

    printf("%u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
