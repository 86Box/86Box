/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Philips FI1216 MK2 (1997-03-13), FM1216, FM1236 (1997-02-03) and FI1236 MK2
 * tuner modules.
 * The guest programs the PLL over I2C. The VM's virtual TV stations (tv_station.h)
 * broadcast in the RF system of the VM's video standard; with none set up the VM
 * video input is the one station, on the RF channel set in the VM's video input
 * settings (video_input_rf_channel). The tuner receives the station nearest its
 * PLL frequency and switches its card's video input consumer to it.
 * The FI1216 and FM1216 receive B/G/H and D/K; the FM1236 and FI1236 receive
 * M/N. On the Voodoo3 3500 PAL, its 3dfxV3TV WDM driver also tunes the FI1216's
 * PAL-D/K with a 40.125 MHz picture IF. The FI1236 MK2 (1996-03-19) receives
 * M/N with the FM1236's TV programming: the same address byte, divider
 * (N = 16 * (fRF + fIF), picture IF 45.75 MHz), control byte, band ports P7,
 * P5 and P4 and status byte (FI1236MK2 datasheet, pp. 2, 12-14). It has no FM
 * radio and no power-down port: P0-P2 are plain outputs, read back as I0-I2.
 * The FMxxxx models include the FM IF and demodulator: port P2 selects FM
 * radio (low band, 10.7 MHz IF), while the FIxxxx models are TV-only and P2 is
 * a plain output. The PLL step selected by the control byte (62.5 or 50 kHz)
 * changes frequency resolution, not whether the tuner has FM hardware.
 * The Bt8xx boards' explicit Tuner option selects one of these models, or
 * PHILIPS_TUNER_AUTO, which stands for the region's generic model and receives
 * every TV system. An explicit model determines whether FM radio is fitted;
 * only an automatic tuner gets an FM receiver from the card's FM radio option
 * (its tuner ID strap or EEPROM names an FM model). In FM mode the ADC
 * reads the field strength with port P0 clear and the AFC with P0 set, as 3dfx
 * VPXTuner.dll expects (SetRadioFreq, GetRadioSignalStrength). */
#include <stdint.h>
#include <stdlib.h>

#include <86box/i2c.h>
#include <86box/fm_radio.h>
#include <86box/plat_unused.h>
#include <86box/vid_philips_tuner.h>
#include <86box/tv_station.h>
#include <86box/vid_video_input.h>

enum {
    TUNER_SELECT_BYTE,
    TUNER_DIVIDER_LOW,
    TUNER_PORTS
};

/* RF systems, by channel width, sound carrier and modulation. */
typedef enum philips_tuner_system_t {
    TUNER_SYSTEM_MN, /* 6 MHz, sound 4.5 MHz FM */
    TUNER_SYSTEM_BG, /* 7/8 MHz, sound 5.5 MHz FM (B, G and H) */
    TUNER_SYSTEM_I,  /* 8 MHz, sound 6.0 MHz FM */
    TUNER_SYSTEM_DK, /* 8 MHz, sound 6.5 MHz FM */
    TUNER_SYSTEM_L,  /* 8 MHz, positive modulation, sound 6.5 MHz AM */
    TUNER_SYSTEM_LC  /* L' in band I: L with the spectrum inverted */
} philips_tuner_system_t;

typedef struct philips_tuner_station_t {
    uint32_t picture_hz;
    uint8_t  system;
    bool     japan; /* NTSC-J: the Japanese tuners' IF */
} philips_tuner_station_t;

struct philips_tuner_t {
    void                   *bus;
    video_input_consumer_t *source;
    fm_radio_receiver_t    *radio_rx;
    philips_tuner_model_t    model;
    uint64_t                retune_us;
    uint32_t                tune_gen;
    uint16_t                divider;
    uint8_t                 addr;
    uint8_t                 divider_high;
    uint8_t                 control;
    uint8_t                 ports;
    uint8_t                 next_byte;
    bool                    power_on;
};

/* A station at picture_hz in the RF system of the VM's video standard. */
static philips_tuner_station_t
philips_tuner_station(uint32_t picture_hz)
{
    int standard = video_input_standard;

    if (standard < 0 || standard >= VIDEO_INPUT_STANDARD_COUNT)
        standard = VIDEO_INPUT_NTSC_M;

    philips_tuner_station_t station = {
        .picture_hz = picture_hz,
        .japan      = standard == VIDEO_INPUT_NTSC_M_JP
    };
    switch (standard) {
        case VIDEO_INPUT_NTSC_M:
        case VIDEO_INPUT_NTSC_M_JP:
        case VIDEO_INPUT_NTSC_KR:
        case VIDEO_INPUT_PAL_M:
        case VIDEO_INPUT_PAL_N:
        case VIDEO_INPUT_PAL_NC:
            station.system = TUNER_SYSTEM_MN;
            break;
        case VIDEO_INPUT_PAL_I:
            station.system = TUNER_SYSTEM_I;
            break;
        case VIDEO_INPUT_PAL_D:
        case VIDEO_INPUT_PAL_DK:
        case VIDEO_INPUT_SECAM_D:
        case VIDEO_INPUT_SECAM_K:
            station.system = TUNER_SYSTEM_DK;
            break;
        case VIDEO_INPUT_SECAM_L:
            station.system = TUNER_SYSTEM_L;
            break;
        case VIDEO_INPUT_SECAM_LC:
            station.system = TUNER_SYSTEM_LC;
            break;
        default: /* B/G/H, and PAL-60 from a European VCR's modulator */
            station.system = TUNER_SYSTEM_BG;
            break;
    }
    return station;
}

static bool
philips_tuner_receives(const philips_tuner_t *tuner, const philips_tuner_station_t *station)
{
    switch (tuner->model) {
        case PHILIPS_TUNER_FI1216:
        case PHILIPS_TUNER_FM1216:
            return station->system == TUNER_SYSTEM_BG || station->system == TUNER_SYSTEM_DK;
        case PHILIPS_TUNER_FM1236:
        case PHILIPS_TUNER_FI1236:
        case PHILIPS_TUNER_ALPS_TSBH1:
            return station->system == TUNER_SYSTEM_MN;
        default:
            return true;
    }
}

/* Picture IF: 45.75 MHz for M/N (58.75 MHz on Japanese tuners), 38.9 MHz in
   Europe, 33.95 MHz for L'. The FM1236 and FI1236 keep their US IF in Japan. */
static int
philips_tuner_picture_if(const philips_tuner_t *tuner, const philips_tuner_station_t *station)
{
    /* The Voodoo3 3500 PAL's AmigaSport 3.0 3dfxV3TV WDM driver programs
       PAL-D/K as fLO = fChannel + 40.125 MHz, then quantizes to 62.5 kHz.
       On Windows XP with the China table, DS-1 (49.5 MHz saved) writes
       divider 059Ah and DS-13 (471.25 MHz) writes 1FF6h. Keep the FI1216's
       European IF for B/G/H. */
    if (tuner->model == PHILIPS_TUNER_FI1216 && station->system == TUNER_SYSTEM_DK)
        return 40125000;
    switch (station->system) {
        case TUNER_SYSTEM_MN:
            if (tuner->model == PHILIPS_TUNER_AUTO && station->japan)
                return 58750000;
            return 45750000;
        case TUNER_SYSTEM_LC:
            return 33950000;
        default:
            return 38900000;
    }
}

/* Whether the band selected receives the station. The bands overlap at
   their ends, and drivers split them differently: near 160 MHz (US cable
   20-22) and between 450 and 470 MHz (US cable 62-64, S41, C61-C63). */
static bool
philips_tuner_band_receives(philips_tuner_model_t model, unsigned band,
                            const philips_tuner_station_t *station)
{
    const uint32_t hz = station->picture_hz;

    if (model == PHILIPS_TUNER_ALPS_TSBH1) {
        /* Alps TSBH1 (RFMTUNER.INI): 01h low (cable 2-6, 95-99, 14-15),
           02h mid (cable 16-22, 7-13, 23-47), 08h high (48+). */
        switch (band) {
            case 0x01:
                return hz < 135000000u;
            case 0x02:
                return hz >= 130000000u && hz < 370000000u;
            case 0x08:
                return hz >= 360000000u;
            default:
                return false;
        }
    }

    switch (band) {
        case 0xa0:
            return hz < 170000000u;
        case 0x90:
            return hz >= 150000000u && hz < 470000000u;
        case 0x30:
            return hz >= 440000000u;
        default:
            return false;
    }
}

/* The FI1216/FM1236/FI1236 band outputs are P7, P5 and P4; Alps TSBH1 uses P3-P0. */
static unsigned
philips_tuner_band(const philips_tuner_t *tuner)
{
    return (tuner->model == PHILIPS_TUNER_ALPS_TSBH1) ? (tuner->ports & 0x0f) : (tuner->ports & 0xb0);
}

/* FM radio IF. */
#define TUNER_FM_IF_HZ 10700000

/* FMxxxx tuners have the FM IF and demodulator, selected by port P2;
   FIxxxx tuners are TV-only and P2 is a plain output. */
bool
philips_tuner_model_has_fm(philips_tuner_model_t model)
{
    return model == PHILIPS_TUNER_FM1216 || model == PHILIPS_TUNER_FM1236;
}

/* FM mode: port P2 set. The generic tuner also stands for the multi-standard
   FI1216MF ("Philips SECAM" in the Bt8xx drivers' tuner tables), whose P0-P2
   pick the sound system and keep P2 set for TV too (BtWDM: A5h on SECAM-D).
   Its radio is told apart by the 50 kHz step the drivers tune FM with (CB
   88h: BtWDM, bttv, averapi.dll; 8Ch: Pinnacle), where they tune TV with
   62.5 kHz (8Eh/CEh). */
static bool
philips_tuner_radio(const philips_tuner_t *tuner)
{
    if (!tuner->radio_rx || !(tuner->ports & 0x04))
        return false;
    if (tuner->model == PHILIPS_TUNER_AUTO)
        return !(tuner->control & 0x02);
    return philips_tuner_model_has_fm(tuner->model);
}

static int
philips_tuner_step(const philips_tuner_t *tuner)
{
    if (!(tuner->control & 0x02))
        return 50000;
    return (tuner->control & 0x04) ? 62500 : 31250;
}

static bool
philips_tuner_locked(const philips_tuner_t *tuner)
{
    const unsigned band       = philips_tuner_band(tuner);
    const bool     valid_band = (tuner->model == PHILIPS_TUNER_ALPS_TSBH1)
                                    ? (band == 0x01 || band == 0x02 || band == 0x08)
                                    : (band == 0xa0 || band == 0x90 || band == 0x30);
    if (!tuner->divider || (tuner->control & 1) || !valid_band)
        return false;

    /* FL requires eight periods of the internal reference (PLL step / 8). */
    const uint64_t now       = video_input_get_emu_time_us();
    const unsigned step      = philips_tuner_step(tuner);
    const unsigned settle_us = (64000000u + step - 1) / step;
    return now < tuner->retune_us || now - tuner->retune_us >= settle_us;
}

/* In FM mode, on the band and with the PLL locked: what the radio hears. */
static bool
philips_tuner_radio_receiving(const philips_tuner_t *tuner)
{
    return philips_tuner_radio(tuner) && philips_tuner_band(tuner) == 0xa0 && philips_tuner_locked(tuner);
}

/* Follows the PLL with the FM receiver after every programming change. */
static void
philips_tuner_update_radio(philips_tuner_t *tuner)
{
    if (!tuner->radio_rx)
        return;

    uint32_t freq = 0;
    if (philips_tuner_radio(tuner) && philips_tuner_band(tuner) == 0xa0 && !(tuner->control & 1)) {
        const int64_t lo = (int64_t) tuner->divider * philips_tuner_step(tuner);
        if (lo > TUNER_FM_IF_HZ)
            freq = (uint32_t) (lo - TUNER_FM_IF_HZ);
    }
    fm_radio_receiver_tune(tuner->radio_rx, freq);
}

/* The receiver follows the PLL as it is programmed; it hears nothing while
   the frequency is off the band (tuned to 0). */
fm_radio_receiver_t *
philips_tuner_radio_receiver(const philips_tuner_t *tuner)
{
    if (!tuner || !tuner->radio_rx || !philips_tuner_radio(tuner))
        return NULL;
    return tuner->radio_rx;
}

/* The station the tuner is tuned to: on its band, the nearest within
   250 kHz of the PLL's picture frequency, the picture still coming through
   the IF filter where the AFC output has saturated. Drivers' IFs differ
   from the datasheets' by that much (BtWDM: 38.75 MHz for the Philips
   SECAM tuner). -1 for none. Called with the station lock held. */
static int
philips_tuner_find(const philips_tuner_t *tuner, int *offset)
{
    const philips_tuner_station_t system = philips_tuner_station(0);
    if (!philips_tuner_receives(tuner, &system) || philips_tuner_radio(tuner) ||
        (tuner->model == PHILIPS_TUNER_FM1236 && (tuner->ports & 1)) ||
        !philips_tuner_locked(tuner))
        return -1;

    const int64_t received = (int64_t) tuner->divider * philips_tuner_step(tuner) -
                             philips_tuner_picture_if(tuner, &system);
    const int     stations = tv_station_receivable();
    int           best     = -1;
    int64_t       best_d   = 0;
    for (int i = 0; i < stations; i++) {
        const philips_tuner_station_t station = philips_tuner_station(tv_station_picture_hz(i));
        if (!station.picture_hz || !philips_tuner_band_receives(tuner->model, philips_tuner_band(tuner), &station))
            continue;
        const int64_t d = received - (int64_t) station.picture_hz;
        if (d < -250000 || d > 250000)
            continue;
        if (best < 0 || llabs(d) < llabs(best_d)) {
            best   = i;
            best_d = d;
        }
    }
    if (offset)
        *offset = (int) best_d;
    return best;
}

bool
philips_tuner_is_tuned(const philips_tuner_t *tuner)
{
    if (!tuner)
        return false;

    tv_station_lock();
    const int station = philips_tuner_find(tuner, NULL);
    tv_station_unlock();
    return station >= 0;
}

bool
philips_tuner_select(const philips_tuner_t *tuner, bool rf)
{
    if (!tuner)
        return true;

    tv_station_lock();
    const int             station = rf ? philips_tuner_find(tuner, NULL) : -1;
    video_input_source_t *src     = !rf ? video_input_main_source() :
                                          (station >= 0 ? tv_station_source(station) : NULL);
    video_input_consumer_set_source(tuner->source, src);
    tv_station_unlock();
    return !rf || station >= 0;
}

static uint8_t
philips_tuner_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), void *priv)
{
    philips_tuner_t *tuner = priv;

    tuner->next_byte = TUNER_SELECT_BYTE;
    return 1;
}

static uint8_t
philips_tuner_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    const philips_tuner_t *tuner  = priv;
    uint8_t               status = (tuner->power_on ? 0x80 : 0) | ((tuner->ports & 7) << 3);

    if (philips_tuner_locked(tuner))
        status |= 0x40;
    if (tuner->radio_rx && philips_tuner_radio(tuner)) {
        if (philips_tuner_radio_receiving(tuner)) {
            fm_radio_receiver_t *rx     = tuner->radio_rx;
            const int            signal = fm_radio_receiver_signal(rx);
            if (!(tuner->ports & 1))
                status |= signal; /* field strength */
            else if (signal) {
                /* AFC: five steps of 62.5 kHz, centered at code 2, high
                   when tuned below the station: AVerMedia's averapi.dll
                   scans upwards for 3/2 then 1/0 (PCTV Radio takes either
                   way). */
                int afc = (156250 - fm_radio_receiver_offset(rx)) / 62500;
                status |= afc < 0 ? 0 : afc > 4 ? 4 : afc;
            }
        }
    } else {
        tv_station_lock();
        int       offset  = 0;
        const int station = philips_tuner_find(tuner, &offset);
        if (station >= 0 && video_input_source_has_signal(tv_station_source(station))) {
            /* Five AFC steps, centered at code 2. */
            const int afc = (offset + 156250) / 62500;
            status |= afc < 0 ? 0 : afc > 4 ? 4 : afc;
        }
        tv_station_unlock();
    }
    return status;
}

static uint8_t
philips_tuner_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    philips_tuner_t *tuner = priv;

    switch (tuner->next_byte) {
        case TUNER_DIVIDER_LOW: {
            const uint16_t divider = (tuner->divider_high << 8) | data;
            if (tuner->divider != divider) {
                tuner->retune_us = video_input_get_emu_time_us();
                tuner->tune_gen++;
            }
            tuner->divider   = divider;
            tuner->next_byte = TUNER_SELECT_BYTE;
            break;
        }
        case TUNER_PORTS: {
            const uint8_t mask = (tuner->model == PHILIPS_TUNER_ALPS_TSBH1) ? 0x0f : 0xb4;
            if ((tuner->ports ^ data) & mask) {
                tuner->retune_us = video_input_get_emu_time_us();
                tuner->tune_gen++;
            }
            tuner->ports     = data;
            tuner->next_byte = TUNER_SELECT_BYTE;
            break;
        }
        default:
            /* Bit 7 distinguishes a control byte from the divider MSB.
               Either pair can come first, and a pair can end the write. */
            if (data & 0x80) {
                if ((tuner->control ^ data) & 0x07) {
                    tuner->retune_us = video_input_get_emu_time_us();
                    tuner->tune_gen++;
                }
                tuner->control   = data;
                tuner->next_byte = TUNER_PORTS;
            } else {
                tuner->divider_high = data;
                tuner->next_byte    = TUNER_DIVIDER_LOW;
            }
            break;
    }
    return 1;
}

static void
philips_tuner_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    philips_tuner_t *tuner = priv;

    philips_tuner_update_radio(tuner);
    tuner->next_byte = TUNER_SELECT_BYTE;
    tuner->power_on  = false;
}

void
philips_tuner_reset(philips_tuner_t *tuner)
{
    tuner->divider   = 0;
    tuner->control   = 0x8e;
    tuner->ports     = 0;
    tuner->power_on  = true;
    tuner->next_byte = TUNER_SELECT_BYTE;
    tuner->retune_us = 0;
    tuner->tune_gen  = 0;
    philips_tuner_update_radio(tuner);
}

uint32_t
philips_tuner_tune_generation(const philips_tuner_t *tuner)
{
    return tuner ? tuner->tune_gen : 0u;
}

philips_tuner_t *
philips_tuner_init(void *bus, uint8_t addr, philips_tuner_model_t model, video_input_consumer_t *source,
                   bool fm_radio)
{
    philips_tuner_t *tuner = calloc(1, sizeof(*tuner));

    tuner->bus    = bus;
    tuner->addr   = addr;
    tuner->model  = model;
    tuner->source = source;
    if (philips_tuner_model_has_fm(model) || (model == PHILIPS_TUNER_AUTO && fm_radio))
        tuner->radio_rx = fm_radio_receiver_create();
    philips_tuner_reset(tuner);
    i2c_sethandler(bus, addr, 1, philips_tuner_start, philips_tuner_read,
                   philips_tuner_write, philips_tuner_stop, tuner);
    return tuner;
}

void
philips_tuner_close(philips_tuner_t *tuner)
{
    i2c_removehandler(tuner->bus, tuner->addr, 1, philips_tuner_start, philips_tuner_read,
                      philips_tuner_write, philips_tuner_stop, tuner);
    fm_radio_receiver_destroy(tuner->radio_rx);
    free(tuner);
}
