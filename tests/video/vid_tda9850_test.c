/* SPDX-License-Identifier: GPL-2.0-or-later
 * Philips TDA9850 BTSC stereo/SAP decoder tests, driven over the I2C bus:
 * - slave address B4h (MAD grounded), power-on reset state (SMU, LMU set)
 * - every subaddress written alone and by auto-increment, with its bit mask;
 *   ALI1/ALI2 read back through ALR1/ALR2
 * - the stereo pilot flag follows the video input's audio; SAP is never there
 * - the mode table, LMU, SMU and the input level stage on the line-in audio
 */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/thread.h>
#include <86box/i2c.h>
#include <86box/vid_video_input.h>
#include <86box/vid_tda9850.h>

/* ---- Stubs ---- */
uint64_t TIMER_USEC = 1000;
int      machine    = 0;

void pclog(const char *fmt, ...) { (void) fmt; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

const device_t *machine_get_vid_device(int id) { (void) id; return NULL; }
const device_t *video_card_getdevice(int c) { (void) c; return NULL; }
void            device_set_context(device_context_t *ctx, const device_t *d, int inst) { memset(ctx, 0, sizeof(*ctx)); (void) d; (void) inst; }
ini_section_t   ini_find_section(ini_t i, const char *h) { (void) i; (void) h; return NULL; }
ini_section_t   ini_find_or_create_section(ini_t i, const char *h) { (void) i; (void) h; return NULL; }
char           *ini_section_get_string(ini_section_t s, const char *n, char *def) { (void) s; (void) n; return def; }
int             ini_section_get_int(ini_section_t s, const char *n, int def) { (void) s; (void) n; return def; }
void            ini_section_set_string(ini_section_t s, const char *n, const char *v) { (void) s; (void) n; (void) v; }
void            ini_section_set_int(ini_section_t s, const char *n, int v) { (void) s; (void) n; (void) v; }
void            ini_section_delete_var(ini_section_t s, const char *n) { (void) s; (void) n; }
void            ini_delete_section_if_empty(ini_t i, ini_section_t s) { (void) i; (void) s; }
mutex_t        *thread_create_mutex(void) { return NULL; }
int             thread_wait_mutex(mutex_t *m) { (void) m; return 0; }
int             thread_release_mutex(mutex_t *m) { (void) m; return 0; }

const device_t verite_v2200_research_device      = { .name = "V2200", .internal_name = "v2200" };
const device_t verite_hercules_thriller3d_device = { .name = "Thriller", .internal_name = "thriller" };
const device_t s3_trio64vplus_pci_device         = { .name = "Trio64V+ PCI", .internal_name = "trio64vp_pci" };
const device_t s3_trio64vplus_vlb_device         = { .name = "Trio64V+ VLB", .internal_name = "trio64vp_vlb" };
const device_t gd5446_pci_device                 = { .name = "GD5446", .internal_name = "cl_gd5446_pci" };
const device_t gd5480_pci_device                 = { .name = "GD5480", .internal_name = "cl_gd5480_pci" };
const device_t voodoo_3_3500_agp_device          = { .name = "Voodoo3 3500", .internal_name = "voodoo3_3500_agp" };
uint64_t       tsc = 0;
FILE          *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
ini_t          config_get_ini(void) { return NULL; }
int            device_available(const device_t *d) { return d != NULL; }

/* The sound card's line in: the stub records the cabled source. */
static void (*g_line_in_mix)(int16_t *, int, int, void *) = NULL;
static void *g_line_in_priv                               = NULL;
static int   g_line_in_sources                            = 0;
static char  g_line_in_id[64]                             = "";

void
sound_in_add_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv)
{
    g_line_in_mix   = mix;
    g_line_in_priv  = priv;
    g_line_in_id[0] = '\0';
    g_line_in_sources++;
}

void
sound_in_set_source_id(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv, const char *id)
{
    if ((mix == g_line_in_mix) && (priv == g_line_in_priv))
        snprintf(g_line_in_id, sizeof(g_line_in_id), "%s", id ? id : "");
}

void
sound_in_remove_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv)
{
    if ((mix == g_line_in_mix) && (priv == g_line_in_priv)) {
        g_line_in_mix   = NULL;
        g_line_in_priv  = NULL;
        g_line_in_id[0] = '\0';
        g_line_in_sources--;
    }
}

int64_t
sound_in_line_lead_us(void)
{
    return 0;
}

/* ---- A host source with constant stereo audio, L = 8000, R = -4000 ---- */
static void  *src_open(const video_input_config_t *cfg, char *e, size_t sz) { (void) cfg; (void) e; (void) sz; return (void *) 0x1; }
static void   src_close(void *c) { (void) c; }
static bool   src_signal(void *c) { return c != NULL; }
static bool   src_acquire(void *c, uint64_t t, video_input_frame_t *out, void **ref) { (void) c; (void) t; (void) out; (void) ref; return false; }
static size_t
src_audio(void *c, int16_t *buf, size_t frames, uint64_t first)
{
    (void) c;
    (void) first;
    for (size_t i = 0; i < frames; i++) {
        buf[2 * i]     = 8000;
        buf[2 * i + 1] = -4000;
    }
    return frames;
}

static const video_input_host_ops_t src_ops = {
    .open          = src_open,
    .close         = src_close,
    .has_signal    = src_signal,
    .acquire_frame = src_acquire,
    .read_audio    = src_audio,
};

/* The same source with no sound (a still picture, say). */
static const video_input_host_ops_t mute_src_ops = {
    .open          = src_open,
    .close         = src_close,
    .has_signal    = src_signal,
    .acquire_frame = src_acquire,
};

#define ADDR TDA9850_ADDR_MAD_GND

static void *g_bus;
static bool  g_enabled = true;

static bool
input_enabled(void *priv)
{
    (void) priv;
    return g_enabled;
}

static void
write_regs(uint8_t sub, const uint8_t *data, int n)
{
    assert(i2c_start(g_bus, ADDR, 0));
    assert(i2c_write(g_bus, ADDR, sub));
    for (int i = 0; i < n; i++)
        assert(i2c_write(g_bus, ADDR, data[i]));
    i2c_stop(g_bus, ADDR);
}

static void
write_reg(uint8_t sub, uint8_t val)
{
    write_regs(sub, &val, 1);
}

/* Reads n status bytes in one transfer. */
static void
read_status(uint8_t *out, int n)
{
    assert(i2c_start(g_bus, ADDR, 1));
    for (int i = 0; i < n; i++)
        out[i] = i2c_read(g_bus, ADDR);
    i2c_stop(g_bus, ADDR);
}

/* The last line-in frame after mixing 16 frames at the source's rate into
   silence (the first frame of a new reader is the resampler's start). */
static void
line_in(int16_t *l, int16_t *r)
{
    int16_t buf[16 * 2] = { 0 };

    g_line_in_mix(buf, 16, VIDEO_INPUT_AUDIO_RATE, g_line_in_priv);
    *l = buf[30];
    *r = buf[31];
}

static void
expect_out(int16_t l, int16_t r, const char *what)
{
    int16_t got_l, got_r;

    line_in(&got_l, &got_r);
    printf("%-34s OUTL %6d OUTR %6d\n", what, got_l, got_r);
    assert(got_l == l && got_r == r);
}

static void
test_registers(tda9850_t *dev)
{
    static const uint8_t masks[TDA9850_REGS] = { 0x0f, 0x0f, 0xd8, 0x0f, 0x1f, 0x9f, 0x87 };
    uint8_t              st[4];

    /* Power-on reset: SMU and LMU set (p. 14, note 5); the rest 0. */
    for (uint8_t s = TDA9850_CON1; s <= TDA9850_ALI3; s++)
        assert(tda9850_reg(dev, s) == (s == TDA9850_CON3 ? 0x18 : 0x00));
    printf("reset: CON3 = 18h (SMU, LMU), others 00h\n");

    /* Only B4h/B5h answers. */
    assert(!i2c_start(g_bus, TDA9850_ADDR_MAD_OPEN, 0));

    /* Each subaddress alone: all ones and all zeros, masked to its bits. */
    for (uint8_t s = TDA9850_CON1; s <= TDA9850_ALI3; s++) {
        write_reg(s, 0xff);
        assert(tda9850_reg(dev, s) == masks[s - TDA9850_CON1]);
        for (uint8_t o = TDA9850_CON1; o < s; o++)
            assert(tda9850_reg(dev, o) == masks[o - TDA9850_CON1]);
        printf("sub %02Xh <- FFh: %02Xh\n", s, tda9850_reg(dev, s));
    }
    for (uint8_t s = TDA9850_CON1; s <= TDA9850_ALI3; s++) {
        write_reg(s, 0x00);
        assert(tda9850_reg(dev, s) == 0x00);
    }

    /* Auto-increment in the order of Table 5, from any subaddress; bytes past
       ALI3 and subaddresses outside the table change nothing. */
    const uint8_t all[8] = { 0x01, 0x02, 0x18, 0x07, 0x15, 0x8a, 0x83, 0xff };
    write_regs(TDA9850_CON1, all, 8);
    for (uint8_t s = TDA9850_CON1; s <= TDA9850_ALI3; s++)
        assert(tda9850_reg(dev, s) == all[s - TDA9850_CON1]);
    const uint8_t tail[2] = { 0x13, 0x04 };
    write_regs(TDA9850_ALI1, tail, 2);
    assert(tda9850_reg(dev, TDA9850_ALI1) == 0x13 && tda9850_reg(dev, TDA9850_ALI2) == 0x04 &&
           tda9850_reg(dev, TDA9850_ALI3) == 0x83 && tda9850_reg(dev, TDA9850_CON4) == 0x07);
    write_reg(0x03, 0xff);
    write_reg(0x0b, 0xff);
    for (uint8_t s = TDA9850_CON1; s <= TDA9850_ALI2; s++)
        assert(tda9850_reg(dev, s) == (s == TDA9850_ALI1 ? 0x13 : s == TDA9850_ALI2 ? 0x04 : all[s - TDA9850_CON1]));
    printf("auto-increment CON1..ALI3 and ALI1..ALI2: ok; subaddress 03h/0Bh ignored\n");

    /* ALR1, ALR2, ALR1 ...: the expander alignment data with the pilot flags;
       each transfer starts at ALR1 (Table 2, p. 15). Input on, so STP. */
    read_status(st, 4);
    printf("read: ALR1 %02Xh ALR2 %02Xh ALR1 %02Xh ALR2 %02Xh\n", st[0], st[1], st[2], st[3]);
    assert(st[0] == (TDA9850_ALR_STP | 0x13) && st[1] == (TDA9850_ALR_STP | 0x04));
    assert(st[2] == st[0] && st[3] == st[1]);
    read_status(st, 1);
    assert(st[0] == (TDA9850_ALR_STP | 0x13));
    write_regs(TDA9850_ALI1, (const uint8_t[]) { 0x1f, 0x9f }, 2);
    read_status(st, 2);
    assert(st[0] == (TDA9850_ALR_STP | 0x1f) && st[1] == (TDA9850_ALR_STP | 0x1f)); /* STS is not read back */
}

static void
test_pilots(tda9850_t *dev)
{
    uint8_t st[2];

    /* Input on the air with sound: stereo pilot, never SAP. */
    read_status(st, 2);
    assert((st[0] & 0x60) == TDA9850_ALR_STP && (st[1] & 0x60) == TDA9850_ALR_STP);
    /* The board routes another input: no pilot. */
    g_enabled = false;
    read_status(st, 1);
    assert(!(st[0] & 0x60));
    g_enabled = true;
    /* Video input off: no pilot. */
    video_input_mode = VIDEO_INPUT_OFF;
    read_status(st, 1);
    assert(!(st[0] & 0x60));
    video_input_mode = VIDEO_INPUT_STREAM;
    read_status(st, 1);
    assert(st[0] & TDA9850_ALR_STP);
    printf("pilots: STP with sound on the input; none when routed away or off; SAPP never\n");

    /* A source without sound: the line in gets nothing and STP drops. */
    video_input_set_host_ops(&mute_src_ops);
    video_input_apply();
    int16_t l, r;
    write_reg(TDA9850_CON3, TDA9850_CON3_STEREO);
    line_in(&l, &r);
    assert(l == 0 && r == 0);
    read_status(st, 1);
    assert(!(st[0] & 0x60));
    video_input_set_host_ops(&src_ops);
    video_input_apply();
    line_in(&l, &r);
    read_status(st, 1);
    assert(st[0] & TDA9850_ALR_STP);
    printf("pilots: a source without sound reads no STP, and STP returns with sound\n");
    (void) dev;
}

static void
test_audio(tda9850_t *dev)
{
    /* Reset mutes OUTL/OUTR. */
    tda9850_reset(dev);
    expect_out(0, 0, "reset (LMU)");

    /* 0 dB input level, then each mode of Table 8 (p. 17), SAP not received. */
    write_reg(TDA9850_CON4, 0x07);
    write_reg(TDA9850_CON3, TDA9850_CON3_STEREO);
    expect_out(8000, -4000, "STEREO: left/right");
    write_reg(TDA9850_CON3, 0x00);
    expect_out(2000, 2000, "mono/mono");
    write_reg(TDA9850_CON3, TDA9850_CON3_SAP);
    expect_out(2000, 0, "SAP: mono/mute (no SAP)");
    write_reg(TDA9850_CON3, TDA9850_CON3_STEREO | TDA9850_CON3_SAP);
    expect_out(0, 0, "STEREO+SAP: mute/mute (no SAP)");
    write_reg(TDA9850_CON3, TDA9850_CON3_STEREO | TDA9850_CON3_SMU);
    expect_out(8000, -4000, "STEREO+SMU: SAP pin only");
    write_reg(TDA9850_CON3, TDA9850_CON3_STEREO | TDA9850_CON3_LMU);
    expect_out(0, 0, "STEREO+LMU: forced mute");

    /* Input level, Table 10 (p. 18): +4.0 dB and -3.5 dB. */
    write_reg(TDA9850_CON3, TDA9850_CON3_STEREO);
    write_reg(TDA9850_CON4, 0x0f);
    const int32_t up = (int32_t) lrint(4096.0 * pow(10.0, 4.0 / 20.0));
    expect_out((int16_t) ((8000 * up) >> 12), (int16_t) ((-4000 * up) >> 12), "CON4 1111: +4.0 dB");
    write_reg(TDA9850_CON4, 0x00);
    const int32_t dn = (int32_t) lrint(4096.0 * pow(10.0, -3.5 / 20.0));
    expect_out((int16_t) ((8000 * dn) >> 12), (int16_t) ((-4000 * dn) >> 12), "CON4 0000: -3.5 dB");
    write_reg(TDA9850_CON4, 0x07);

    /* Routed away: nothing reaches the line in. */
    g_enabled = false;
    expect_out(0, 0, "input routed away");
    g_enabled = true;

    /* The mix adds to what is already there, saturating. */
    int16_t buf[16 * 2];
    for (int i = 0; i < 32; i++)
        buf[i] = 30000;
    g_line_in_mix(buf, 16, VIDEO_INPUT_AUDIO_RATE, g_line_in_priv);
    assert(buf[30] == 32767 && buf[31] == 26000);

    /* STEREO selected without a stereo pilot: mono/mono (Table 8). */
    int16_t frame[2] = { 8000, -4000 };
    tda9850_render(dev, frame, 1, false);
    assert(frame[0] == 2000 && frame[1] == 2000);
    printf("%-34s OUTL %6d OUTR %6d\n", "STEREO, no pilot: mono/mono", frame[0], frame[1]);
}

/* The board path: audio and pilot from a card's own video input consumer
   (the station its tuner receives), not the VM-wide input. */
static void
test_consumer_source(tda9850_t *dev)
{
    video_input_consumer_t *card = video_input_consumer_attach(NULL, NULL);
    uint8_t                 st[1];

    tda9850_set_video_source(dev, card);
    write_reg(TDA9850_CON3, TDA9850_CON3_STEREO);
    expect_out(8000, -4000, "consumer on the video input");
    read_status(st, 1);
    assert(st[0] & TDA9850_ALR_STP);

    /* Tuned to nothing: no audio, no pilot. */
    video_input_consumer_set_source(card, NULL);
    expect_out(0, 0, "consumer tuned to nothing");
    read_status(st, 1);
    assert(!(st[0] & 0x60));

    video_input_consumer_set_source(card, video_input_main_source());
    expect_out(8000, -4000, "consumer back on the input");
    read_status(st, 1);
    assert(st[0] & TDA9850_ALR_STP);

    tda9850_set_video_source(dev, NULL);
    video_input_consumer_detach(card);
}

int
main(void)
{
    video_input_set_host_ops(&src_ops);
    video_input_mode = VIDEO_INPUT_STREAM;
    g_bus            = i2c_addbus("tda9850_test");

    video_input_consumer_t *c = video_input_consumer_attach(NULL, NULL);
    video_input_apply();

    tda9850_t *dev = tda9850_init(g_bus, ADDR, input_enabled, NULL);
    assert(g_line_in_sources == 1 && g_line_in_priv == dev);
    test_registers(dev);
    test_pilots(dev);
    test_audio(dev);
    test_consumer_source(dev);
    tda9850_close(dev);
    assert(g_line_in_sources == 0);
    assert(!i2c_start(g_bus, ADDR, 0));

    video_input_consumer_detach(c);
    i2c_removebus(g_bus);
    video_input_shutdown();
    video_input_set_host_ops(NULL);
    printf("TDA9850 tests passed\n");
    return 0;
}
