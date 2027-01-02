/* SPDX-License-Identifier: GPL-2.0-or-later
 * Philips tuner model tests, driven over the I2C bus as a guest does:
 * - FI1236 MK2 at write address 0xC6 (7-bit 0x63): the power-on POR bit,
 *   the in-lock flag after the settling time, the AFC code on a station only,
 *   both telegram orders, the band ports, the I0-I2 port readback, M/N only
 *   and no FM or power-down mode (FI1236MK2 datasheet, pp. 2, 12-14)
 * - the FM1236 at the same frequency, for the rows the two models share
 */
#undef NDEBUG
#include <assert.h>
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
#include <86box/vid_philips_tuner.h>
#include <86box/tv_station.h>
#include <86box/fm_radio.h>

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
int64_t        sound_in_line_lead_us(void) { return 0; }

/* ---- A host source with a signal ---- */
static void  *src_open(const video_input_config_t *cfg, char *e, size_t sz) { (void) cfg; (void) e; (void) sz; return (void *) 0x1; }
static void   src_close(void *c) { (void) c; }
static bool   src_signal(void *c) { return c != NULL; }
static bool   src_acquire(void *c, uint64_t t, video_input_frame_t *out, void **ref) { (void) c; (void) t; (void) out; (void) ref; return false; }
static size_t src_audio(void *c, int16_t *buf, size_t frames, uint64_t first) { (void) c; (void) first; memset(buf, 0, frames * 4); return frames; }

static const video_input_host_ops_t src_ops = {
    .open          = src_open,
    .close         = src_close,
    .has_signal    = src_signal,
    .acquire_frame = src_acquire,
    .read_audio    = src_audio,
};

/* The AIW 128's tuner: address byte C6h, MA1 = MA0 = 1 (datasheet p. 12). */
#define FI1236_ADDR 0x63

static void    *g_bus;
static uint64_t g_now;

static void
advance(uint64_t us)
{
    g_now += us;
    video_input_set_emu_time_override(true, g_now);
}

static uint8_t
status(uint8_t addr)
{
    assert(i2c_start(g_bus, addr, 1));
    const uint8_t st = i2c_read(g_bus, addr);
    i2c_stop(g_bus, addr);
    return st;
}

static void
write_bytes(uint8_t addr, const uint8_t *b, int n)
{
    assert(i2c_start(g_bus, addr, 0));
    for (int i = 0; i < n; i++)
        assert(i2c_write(g_bus, addr, b[i]));
    i2c_stop(g_bus, addr);
}

/* Db1 Db2 Cb Pb, the order for tuning up (datasheet p. 13). */
static void
tune(uint8_t addr, uint16_t divider, uint8_t control, uint8_t ports)
{
    const uint8_t b[4] = { divider >> 8, divider & 0xff, control, ports };
    write_bytes(addr, b, 4);
}

/* Cb Pb Db1 Db2, the order for tuning down. */
static void
tune_down(uint8_t addr, uint16_t divider, uint8_t control, uint8_t ports)
{
    const uint8_t b[4] = { control, ports, divider >> 8, divider & 0xff };
    write_bytes(addr, b, 4);
}

/* Linux 2.2's tuner module writes the divider and control/ports as two
   separate two-byte I2C messages. */
static void
tune_legacy(uint8_t addr, uint16_t divider, uint8_t control, uint8_t ports)
{
    const uint8_t d[2] = { divider >> 8, divider & 0xff };
    const uint8_t c[2] = { control, ports };
    write_bytes(addr, d, 2);
    write_bytes(addr, c, 2);
}

/* N = 16 * (fRF + fIF) at 62.5 kHz steps, fIF = 45.75 MHz (datasheet pp. 2, 12). */
static uint16_t
divider_for(uint32_t picture_khz)
{
    return (uint16_t) ((picture_khz + 45750) * 16u / 1000u);
}

#define CB_62K5 0x8e /* CP = 0, T0 = 1, RSA = RSB = 1: 62.5 kHz */
#define CB_50K  0x88 /* RSB = 0: 50 kHz */
#define PB_LOW  0xa0 /* P7, P5 */
#define PB_MID  0x90 /* P7, P4 */
#define PB_HIGH 0x30 /* P5, P4 */

static void
test_fi1236(void)
{
    video_input_standard   = VIDEO_INPUT_NTSC_M;
    video_input_rf_channel = 3;
    video_input_apply();
    g_now = 1000;
    advance(0);

    video_input_consumer_t *c     = video_input_consumer_attach(NULL, NULL);
    philips_tuner_t        *tuner = philips_tuner_init(g_bus, FI1236_ADDR, PHILIPS_TUNER_FI1236, c, false);

    /* Only C6h/C7h answers. */
    assert(!i2c_start(g_bus, 0x60, 0) && !i2c_start(g_bus, 0x61, 0) && !i2c_start(g_bus, 0x62, 0));
    i2c_stop(g_bus, 0x60);

    /* POR after power-up, cleared at the end of data (p. 14). */
    assert(status(FI1236_ADDR) == 0x80);
    assert(status(FI1236_ADDR) == 0x00);
    printf("FI1236 power-up status 80h then 00h\n");

    /* Channel 3, 61.25 MHz: N = 1712. FL waits eight periods of the 7.8125 kHz
       reference (1024 us); then the AFC reads code 02 (on frequency). */
    const uint16_t n3 = divider_for(61250);
    assert(n3 == 1712);
    tune(FI1236_ADDR, n3, CB_62K5, PB_LOW);
    assert(status(FI1236_ADDR) == 0x00);
    advance(1023);
    assert(status(FI1236_ADDR) == 0x00);
    advance(1);
    assert(status(FI1236_ADDR) == 0x42);
    assert(philips_tuner_is_tuned(tuner) && philips_tuner_select(tuner, true));
    printf("FI1236 ch3 N=%u low band: status 42h tuned\n", n3);

    /* AFC saturates at +/-125 kHz (p. 11), but the station remains in range
       through +/-250 kHz. Status 40h alone cannot distinguish the two. */
    static const struct {
        int     steps;
        uint8_t st;
        bool    tuned;
    } afc[] = {
        { 1, 0x43, true  }, { -1, 0x41, true  },
        { 2, 0x44, true  }, { -2, 0x40, true  },
        { 3, 0x44, true  }, { -3, 0x40, true  },
        { 4, 0x44, true  }, { -4, 0x40, true  },
        { 5, 0x40, false }, { -5, 0x40, false }
    };
    for (size_t i = 0; i < sizeof(afc) / sizeof(afc[0]); i++) {
        tune(FI1236_ADDR, (uint16_t) (n3 + afc[i].steps), CB_62K5, PB_LOW);
        advance(2000);
        assert(status(FI1236_ADDR) == afc[i].st);
        assert(philips_tuner_is_tuned(tuner) == afc[i].tuned);
        assert(philips_tuner_select(tuner, true) == afc[i].tuned);
        printf("FI1236 N=%u: status %02Xh\n", n3 + afc[i].steps, afc[i].st);
    }

    /* Channel 4 is empty: the PLL locks (FL) but there is no station. */
    const uint16_t n4 = divider_for(67250);
    tune_down(FI1236_ADDR, n4, CB_62K5, PB_LOW);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x40 && !philips_tuner_is_tuned(tuner));
    printf("FI1236 ch4 N=%u (empty): status 40h not tuned\n", n4);

    /* Station on channel 4, tuned down to channel 3 and back with the other telegram order. */
    video_input_rf_channel = 4;
    video_input_apply();
    assert(status(FI1236_ADDR) == 0x42 && philips_tuner_is_tuned(tuner));
    tune_down(FI1236_ADDR, n3, CB_62K5, PB_LOW);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x40);
    video_input_rf_channel = 3;
    video_input_apply();
    assert(status(FI1236_ADDR) == 0x42);

    /* The low-band station is not received with the mid or high band ports. */
    tune(FI1236_ADDR, n3, CB_62K5, PB_MID);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x40 && !philips_tuner_is_tuned(tuner));
    tune(FI1236_ADDR, n3, CB_62K5, PB_HIGH);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x40 && !philips_tuner_is_tuned(tuner));
    printf("FI1236 ch3 mid/high band ports: status 40h not tuned\n");

    /* 50 kHz steps: N = 20 * (fRF + fIF) = 2140 for channel 3; FL waits 1280 us. */
    tune(FI1236_ADDR, 2140, CB_50K, PB_LOW);
    advance(1279);
    assert(status(FI1236_ADDR) == 0x00);
    advance(1);
    assert(status(FI1236_ADDR) == 0x42);
    printf("FI1236 ch3 N=2140 at 50 kHz: status 42h\n");

    /* OS = 1 switches the charge pump off: no lock. */
    tune(FI1236_ADDR, n3, CB_62K5 | 1, PB_LOW);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x00 && !philips_tuner_is_tuned(tuner));

    /* P0-P2 are plain outputs read back as I0-I2; P2 is not FM mode and P0 is
       not power down on this model. */
    tune(FI1236_ADDR, n3, CB_62K5, PB_LOW | 0x07);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x7a);
    assert(philips_tuner_is_tuned(tuner) && !philips_tuner_radio_receiver(tuner));
    printf("FI1236 ports P0-P2 set: status 7Ah tuned, no FM receiver\n");

    /* M/N only: a B/G station (CCIR E3, 55.25 MHz) is not received at its
       European IF of 38.9 MHz, where a B/G tuner hears it. */
    video_input_standard = VIDEO_INPUT_PAL_B;
    video_input_apply();
    assert(tv_station_picture_hz(0) == 55250000u);
    tune(FI1236_ADDR, divider_for(55250 + 38900 - 45750), CB_62K5, PB_LOW);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x40 && !philips_tuner_is_tuned(tuner));
    /* NTSC-J channel 1 (91.25 MHz) at the US IF. */
    video_input_standard   = VIDEO_INPUT_NTSC_M_JP;
    video_input_rf_channel = 1;
    video_input_apply();
    tune(FI1236_ADDR, divider_for(91250), CB_62K5, PB_LOW);
    advance(2000);
    assert(status(FI1236_ADDR) == 0x42);
    printf("FI1236 PAL B: not received; NTSC-J ch1 at 45.75 MHz IF: status 42h\n");

    /* Reset: POR again, divider cleared. */
    philips_tuner_reset(tuner);
    assert(status(FI1236_ADDR) == 0x80 && status(FI1236_ADDR) == 0x00);

    philips_tuner_close(tuner);
    assert(!i2c_start(g_bus, FI1236_ADDR, 1));
    video_input_consumer_detach(c);
    video_input_standard   = VIDEO_INPUT_NTSC_M;
    video_input_rf_channel = 0;
    video_input_apply();
}

/* The FM1236 at the same frequency: TV rows match the FI1236; its P2 is FM
   mode and its P0 power down, the two rows where the models differ. */
static void
test_fm1236_differs(void)
{
    video_input_standard   = VIDEO_INPUT_NTSC_M;
    video_input_rf_channel = 3;
    video_input_apply();
    advance(1000);

    video_input_consumer_t *c     = video_input_consumer_attach(NULL, NULL);
    philips_tuner_t        *tuner = philips_tuner_init(g_bus, 0x61, PHILIPS_TUNER_FM1236, c, false);
    assert(status(0x61) == 0x80);
    tune(0x61, 1712, CB_62K5, PB_LOW);
    advance(2000);
    assert(status(0x61) == 0x42);
    tune(0x61, 1712, CB_62K5, PB_LOW | 0x01);
    advance(2000);
    assert((status(0x61) & 0x47) == 0x40 && !philips_tuner_is_tuned(tuner));
    tune(0x61, 1712, CB_62K5, PB_LOW | 0x04);
    advance(2000);
    assert(philips_tuner_radio_receiver(tuner) && !philips_tuner_is_tuned(tuner));
    printf("FM1236 ch3: status 42h; P0 power down and P2 FM mode lose the station\n");
    philips_tuner_close(tuner);
    video_input_consumer_detach(c);
    video_input_rf_channel = 0;
    video_input_apply();
}

/* Alps TSBH1 (S3 Live, RFMTUNER.INI): write address C2h (7-bit 61h),
   control CEh (62.5 kHz step), band bytes 01h (low), 02h (mid), 08h (high),
   45.75 MHz M/N IF, no FM radio. */
static void
test_alps_tsbh1(void)
{
    video_input_standard   = VIDEO_INPUT_NTSC_M;
    video_input_rf_channel = 2; /* 55.25 MHz -> div 1616 (0650h), band 01h */
    video_input_apply();
    advance(1000);

    video_input_consumer_t *c     = video_input_consumer_attach(NULL, NULL);
    philips_tuner_t        *tuner = philips_tuner_init(g_bus, 0x61, PHILIPS_TUNER_ALPS_TSBH1, c, false);
    assert(status(0x61) == 0x80);

    /* Low band (ch 2: RFMTUNER.INI 0x01ce5006). */
    tune(0x61, 1616, 0xce, 0x01);
    advance(2000);
    assert(philips_tuner_is_tuned(tuner));
    assert((status(0x61) & 0x47) == 0x42);

    /* Wrong band (mid 02h for ch 2) does not lock onto ch 2. */
    tune(0x61, 1616, 0xce, 0x02);
    advance(2000);
    assert(!philips_tuner_is_tuned(tuner));

    /* Mid band (ch 7: 175.25 MHz, RFMTUNER.INI 0x02ced00d). */
    video_input_rf_channel = 7;
    video_input_apply();
    tune(0x61, 3536, 0xce, 0x02);
    advance(2000);
    assert(philips_tuner_is_tuned(tuner));

    /* High band (ch 14: 471.25 MHz, RFMTUNER.INI 0x08ce5020). */
    video_input_rf_channel = 14;
    video_input_apply();
    tune(0x61, 8272, 0xce, 0x08);
    advance(2000);
    assert(philips_tuner_is_tuned(tuner));
    /* Philips band byte 30h is rejected. */
    tune(0x61, 8272, 0xce, 0x30);
    advance(2000);
    assert(!philips_tuner_is_tuned(tuner));

    /* No FM radio receiver. */
    tune(0x61, 1616, 0xce, 0x05);
    assert(!philips_tuner_radio_receiver(tuner));

    /* M/N only: PAL-B/G station is rejected. */
    video_input_standard   = VIDEO_INPUT_PAL;
    video_input_rf_channel = 14;
    video_input_apply();
    tune(0x61, 8272, 0xce, 0x08);
    advance(2000);
    assert(!philips_tuner_is_tuned(tuner));

    printf("Alps TSBH1: low/mid/high bands 01h/02h/08h, M/N only, no FM\n");
    philips_tuner_close(tuner);
    video_input_consumer_detach(c);
    video_input_standard   = VIDEO_INPUT_NTSC_M;
    video_input_rf_channel = 0;
    video_input_apply();
}

static void
set_fm_station(uint32_t khz)
{
    memset(fm_radio_stations, 0, sizeof(fm_radio_stations));
    fm_radio_stations[0].freq_khz = khz;
    fm_radio_stations[0].source   = FM_RADIO_SOURCE_TONE;
    fm_radio_stations[0].stereo   = false;
    snprintf(fm_radio_stations[0].path, sizeof(fm_radio_stations[0].path), "1000");
    fm_radio_station_count = 1;
    fm_radio_apply();
}

/* FM1236 and FM1216 have an FM receiver; P2 selects it with either 62.5 or
   50 kHz steps. FI1236 and FI1216 have no FM hardware, so P2 does nothing. */
static void
test_explicit_fm_models(void)
{
    video_input_standard   = VIDEO_INPUT_NTSC_M;
    video_input_rf_channel = 3;
    video_input_apply();
    set_fm_station(88500);
    g_now = 1000;
    advance(0);

    video_input_consumer_t *c     = video_input_consumer_attach(NULL, NULL);
    philips_tuner_t        *tuner = philips_tuner_init(g_bus, 0x61, PHILIPS_TUNER_FM1236, c, false);
    assert(status(0x61) == 0x80);

    /* Linux 2.2's 62.5 kHz FM programming: divider 1587 (99.1875 MHz LO). */
    tune_legacy(0x61, 1587, CB_62K5, PB_LOW | 0x05);
    advance(2000);
    fm_radio_receiver_t *rx = philips_tuner_radio_receiver(tuner);
    assert(rx != NULL);
    assert(fm_radio_receiver_signal(rx) >= 3);
    assert(fm_radio_receiver_offset(rx) > -50000 && fm_radio_receiver_offset(rx) < 50000);
    assert((status(0x61) & 0x47) == 0x42);
    assert(!philips_tuner_is_tuned(tuner));

    /* Modern 50 kHz FM programming still selects the same receiver. */
    tune_legacy(0x61, 1984, CB_50K, PB_LOW | 0x05);
    advance(2000);
    rx = philips_tuner_radio_receiver(tuner);
    assert(rx != NULL && fm_radio_receiver_signal(rx) >= 3);

    philips_tuner_close(tuner);

    /* FM1216 is the PAL FM model: FM radio and B/G TV both work. */
    video_input_standard   = VIDEO_INPUT_PAL_B;
    video_input_rf_channel = 4; /* 62.25 MHz picture */
    video_input_apply();
    tuner = philips_tuner_init(g_bus, 0x61, PHILIPS_TUNER_FM1216, c, false);
    assert(status(0x61) == 0x80);
    tune_legacy(0x61, 1587, CB_62K5, PB_LOW | 0x05);
    advance(2000);
    rx = philips_tuner_radio_receiver(tuner);
    assert(rx != NULL && fm_radio_receiver_signal(rx) >= 3);
    assert(!philips_tuner_is_tuned(tuner));
    tune(0x61, 1618, CB_62K5, PB_LOW); /* (62.25 + 38.9) / 0.0625 */
    advance(2000);
    assert(philips_tuner_radio_receiver(tuner) == NULL);
    assert(philips_tuner_is_tuned(tuner));
    philips_tuner_close(tuner);

    /* TV-only models never expose an FM receiver, even if the board's FM
       option is enabled and an FM station exists at the divider's frequency. */
    tuner = philips_tuner_init(g_bus, 0x61, PHILIPS_TUNER_FI1236, c, true);
    assert(status(0x61) == 0x80);
    tune_legacy(0x61, 1587, CB_62K5, PB_LOW | 0x05);
    advance(2000);
    assert(philips_tuner_radio_receiver(tuner) == NULL);
    philips_tuner_close(tuner);

    tuner = philips_tuner_init(g_bus, 0x61, PHILIPS_TUNER_FI1216, c, true);
    assert(status(0x61) == 0x80);
    tune_legacy(0x61, 1587, CB_62K5, PB_LOW | 0x05);
    advance(2000);
    assert(philips_tuner_radio_receiver(tuner) == NULL);
    philips_tuner_close(tuner);

    /* Automatic keeps its existing distinction: 62.5 kHz P2 is TV, while
       50 kHz P2 selects the receiver fitted by the board's FM option. */
    tuner = philips_tuner_init(g_bus, 0x61, PHILIPS_TUNER_AUTO, c, true);
    assert(status(0x61) == 0x80);
    tune_legacy(0x61, 1587, CB_62K5, PB_LOW | 0x05);
    advance(2000);
    assert(philips_tuner_radio_receiver(tuner) == NULL);
    tune_legacy(0x61, 1984, CB_50K, PB_LOW | 0x05);
    advance(2000);
    rx = philips_tuner_radio_receiver(tuner);
    assert(rx != NULL && fm_radio_receiver_signal(rx) >= 3);
    philips_tuner_close(tuner);

    printf("Explicit tuner models: FM1236/FM1216 receive FM, FI models do not\n");
    video_input_consumer_detach(c);
    fm_radio_station_count = 0;
    fm_radio_apply();
    video_input_standard   = VIDEO_INPUT_NTSC_M;
    video_input_rf_channel = 0;
    video_input_apply();
}

int
main(void)
{
    video_input_set_host_ops(&src_ops);
    video_input_mode = VIDEO_INPUT_STREAM;
    g_bus            = i2c_addbus("tuner_test");

    video_input_consumer_t *c = video_input_consumer_attach(NULL, NULL);
    video_input_apply();
    test_fi1236();
    test_fm1236_differs();
    test_alps_tsbh1();
    test_explicit_fm_models();
    video_input_consumer_detach(c);

    i2c_removebus(g_bus);
    video_input_shutdown();
    video_input_set_host_ops(NULL);
    video_input_set_emu_time_override(false, 0);
    printf("Philips tuner tests passed\n");
    return 0;
}
