/* Production M-ACPA/A converters and DSP status, with passive timer, sound
   input and interrupt endpoints. Host audio capture supplies line and
   microphone samples; no firmware or BIOS is needed. */
#include "../../src/sound/snd_acpa.c"

static unsigned checks, failures;
static int      line_connected, input_on;
static acpa_t   card_a, card_b;

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        failures++; \
    } \
} while (0)

int sound_in_line_connected(void) { return line_connected; }
int sound_backend_input_get_rate(void) { return 88200; }
void sound_in_start_input(void) { input_on = 1; }
void sound_in_stop_input(void) { input_on = 0; }
void picint_common(uint16_t n, int l, int s, uint8_t *q) { (void) n; (void) l; (void) s; (void) q; }

uint64_t tsc;
void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }

static acpa_t *
card_reset(acpa_t *dev, int enable, int inp_sel, int ad_chan, int noise, int connected,
           int16_t l, int16_t r)
{
    memset(dev, 0, sizeof(*dev));
    dev->loopback_noise = noise;
    line_connected = connected;
    for (int i = 0; i < 64; i++)
        dev->sample[SM_DACL + i] = (uint16_t) l, dev->sample[SM_DACR + i] = (uint16_t) r;
    acpa_dsp_io_write(dev, 0, (uint16_t) (0xf0 | enable | (inp_sel << 3) | (ad_chan << 8)));
    return dev;
}

static void
feed(acpa_t *dev, int16_t l, int16_t r, int16_t mic)
{
    static int16_t host[3600 * 2], line[3600 * 2];

    for (int i = 0; i < 3600; i++)
        line[i * 2] = l, line[i * 2 + 1] = r, host[i * 2] = host[i * 2 + 1] = mic;
    acpa_put_buffer(host, line, 3600, dev);
}

static int16_t
adc_tick(acpa_t *dev)
{
    const int idx = (dev->blk << 8) | (dev->pos & 0xff);
    acpa_sample_tick(dev);
    return (int16_t) dev->sample[SM_ADC + idx];
}

static void
test_dsp_status(void)
{
    acpa_t *dev = card_reset(&card_a, 7, 0, 0, 0, 0, 0, 0);

    CHECK(dev->enable == 7 && dev->dsp_status == 7 && input_on && (dev->dsp.ifr & (1 << C25_INT0)));

    acpa_dsp_io_write(dev, 0, 0xe7); /* SPB IAK low */
    CHECK(dev->dsp_status == 7 && (dev->dsp.ifr & (1 << C25_INT0)) == 0);
    CHECK((acpa_dsp_io_read(dev, 0) & 7) == 7);

    acpa_dsp_io_write(dev, 0, 0xf3); /* disable ADC */
    CHECK(dev->enable == 3 && dev->dsp_status == 3 && !input_on);
    acpa_dsp_io_write(dev, 0, 0xf0); /* disable all */
    CHECK(dev->enable == 0 && dev->dsp_status == 0);
}

static void
test_inputs(void)
{
    acpa_t *dev;

    /* External line: right word first; DAC values differ from line input. */
    dev = card_reset(&card_a, 7, 1, 1, 1, 1, 0x3333, 0x4444);
    feed(dev, 0x1111, 0x2222, 0x5555);
    CHECK(adc_tick(dev) == 0x2222);
    CHECK(adc_tick(dev) == 0x1111);

    /* Microphone select in stereo: right word mic, left word line left. */
    dev = card_reset(&card_a, 7, 0, 1, 0, 1, 0x3333, 0x4444);
    feed(dev, 0x1111, 0x2222, 0x4000);
    CHECK(adc_tick(dev) == 0x4000);
    CHECK(adc_tick(dev) == 0x1111);

    /* Mono microphone, even with loopback noise enabled and no line source. */
    dev = card_reset(&card_a, 7, 0, 0, 1, 0, 0x3333, 0x4444);
    feed(dev, 0x1111, 0x2222, 4000);
    CHECK(adc_tick(dev) == 4000);

    /* Internal feedback is right first; a silent plug replaces both words. */
    dev = card_reset(&card_a, 7, 1, 1, 0, 0, 0x3333, 0x4444);
    int16_t ri = adc_tick(dev), li = adc_tick(dev);
    CHECK(ri == 0x4444 && li == 0x3333);
    line_connected = 1;
    feed(dev, 0, 0, 0);
    dev->loopback_noise = 1;
    ri = adc_tick(dev), li = adc_tick(dev);
    CHECK(ri == 0 && li == 0);
}

static void
noise_device(acpa_t *dev, int16_t base)
{
    card_reset(dev, 7, 1, 0, 1, 0, 0, base);
}

static void
test_noise(void)
{
    acpa_t *dev = card_reset(&card_a, 7, 1, 0, 0, 0, 0, 0);
    for (int i = 0; i < 32; i++)
        dev->sample[SM_DACR + i] = (uint16_t) (1000 + i * 37);
    int off_ok = 1;
    for (int i = 0; i < 32; i++)
        if (adc_tick(dev) != (int16_t) dev->sample[SM_DACR + i])
            off_ok = 0;
    CHECK(off_ok);

    int small = 1, deterministic = 1, changed = 0;
    noise_device(&card_a, 1234);
    noise_device(&card_b, 1234);
    for (int i = 0; i < 64; i++) {
        const int16_t va = adc_tick(&card_a), vb = adc_tick(&card_b);
        const int     d  = (int) va - 1234;

        small &= d >= -8 && d <= 8;
        deterministic &= va == vb;
        changed |= d != 0;
    }
    CHECK(small && deterministic && changed);

    const int16_t rails[] = { 32767, -32768 };
    for (unsigned int r = 0; r < sizeof(rails) / sizeof(rails[0]); r++) {
        int ok = 1;

        noise_device(&card_a, rails[r]);
        for (int i = 0; i < 64; i++) {
            const int d = (int) adc_tick(&card_a) - rails[r];

            ok &= d >= -8 && d <= 8;
        }
        CHECK(ok);
    }

    /* Actual DAC playback is unchanged by loopback noise. */
    dev = card_reset(&card_a, 7, 1, 0, 1, 0, 0x1234, -0x2345);
    int dac_ok = 1;
    for (int i = 0; i < 16; i++) {
        int32_t out[2] = { 0, 0 };
        acpa_sample_tick(dev);
        acpa_get_buffer(out, 1, dev);
        if (out[0] != 0x1234 || out[1] != -0x2345)
            dac_ok = 0;
    }
    CHECK(dac_ok);
}

int
main(void)
{
    test_dsp_status();
    test_inputs();
    test_noise();
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
