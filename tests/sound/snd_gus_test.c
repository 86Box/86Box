/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The Gravis UltraSound's voices: they are set up through the
 *          card's ports and what the card plays is checked.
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

void
io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size),
              UNUSED(uint8_t (*inb)(uint16_t port, void *priv)),
              UNUSED(uint16_t (*inw)(uint16_t port, void *priv)),
              UNUSED(uint32_t (*inl)(uint16_t port, void *priv)),
              UNUSED(void (*outb)(uint16_t port, uint8_t val, void *priv)),
              UNUSED(void (*outw)(uint16_t port, uint16_t val, void *priv)),
              UNUSED(void (*outl)(uint16_t port, uint32_t val, void *priv)),
              UNUSED(void *priv))
{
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

void
picint_common(UNUSED(uint16_t num), UNUSED(int level), UNUSED(int set), UNUSED(uint8_t *irq_state))
{
}

void
midi_tx_init(UNUSED(midi_tx_t *tx), UNUSED(uint8_t *fifo), UNUSED(unsigned int size),
             UNUSED(void (*complete)(void *)), UNUSED(void *priv))
{
}

void
midi_tx_reset(UNUSED(midi_tx_t *tx))
{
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

int
sound_source_clock_read(const int *clock)
{
    return *clock;
}

void
sound_source_set_label(UNUSED(void *src), UNUSED(const char *what))
{
}

void
sound_source_set_rate(UNUSED(void *src), UNUSED(double rate))
{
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
void ad1848_filter_channel(void *priv, int channel, double *out_l, double *out_r) { abort(); }
void ad1848_init(ad1848_t *ad1848, uint8_t type) { abort(); }
void ad1848_line_gain(void *priv, double *l, double *r) { abort(); }
uint8_t ad1848_read(uint16_t addr, void *priv) { abort(); }
void ad1848_set_cd_audio_channel(void *priv, int channel) { abort(); }
void ad1848_setdma(ad1848_t *ad1848, int dma) { abort(); }
void ad1848_setdma2(ad1848_t *ad1848, int dma) { abort(); }
void ad1848_setirq(ad1848_t *ad1848, int irq) { abort(); }
void ad1848_set_source(ad1848_t *ad1848, void *src) { abort(); }
void ad1848_speed_changed(ad1848_t *ad1848) { abort(); }
void ad1848_update(ad1848_t *ad1848) { abort(); }
void ad1848_update_cd_vol(ad1848_t *ad1848) { abort(); }
void ad1848_write(uint16_t addr, uint8_t val, void *priv) { abort(); }
void *device_add(const device_t *dev) { abort(); }
int dma_channel_read(int channel) { abort(); }
int dma_channel_write(int channel, uint16_t val) { abort(); }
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
void io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t port, void *priv), uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv), void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv), void (*outl)(uint16_t port, uint32_t val, void *priv), void *priv) { abort(); }
void *isapnp_add_card(uint8_t *rom, uint16_t rom_size, void (*config_changed)(uint8_t ld, isapnp_device_config_t *config, void *priv), void (*csn_changed)(uint8_t csn, void *priv), uint8_t (*read_vendor_reg)(uint8_t ld, uint8_t reg, void *priv), void (*write_vendor_reg)(uint8_t ld, uint8_t reg, uint8_t val, void *priv), void *priv) { abort(); }
void log_close(void *priv) { abort(); }
void midi_in_handler(int set, void (*msg)(void *priv, uint8_t *msg, uint32_t len), int (*sysex)(void *priv, uint8_t *buffer, uint32_t len, int abort), int (*remain)(void *priv), void *priv) { abort(); }
void midi_tx_write(midi_tx_t *tx, uint8_t val) { abort(); }
void mpu401_init(mpu_t *mpu, uint16_t addr, int irq, int mode, int receive_input) { abort(); }
void nmi_raise(void) { abort(); }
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

static void
voice(const int v)
{
    port_out(0x302, v);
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

static void
count_frame(void *priv)
{
    gus_poll_wave(priv);
    test_frames++;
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

/* The sample the card is playing now, as the mixer gets it. */
static void
playing(int32_t *l, int32_t *r)
{
    int32_t buffer[2] = { 0, 0 };

    test_clock = 1;
    test_get_buffer(buffer, 1, test_get_buffer_priv);
    test_clock = 0;
    *l         = buffer[0];
    *r         = buffer[1];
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
    }
    /* DAC on */
    reg8(0x4c, 0x03);
    run_frames(2);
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

    card_reset();
    wide_as_narrow();
    low_byte_counts();

    printf("%u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
