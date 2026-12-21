/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Modem speaker audio emulation.
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *          Xeon3D (original creator)
 *
 *          Copyright 2026 Xeon3D.
 *          Copyright 2025-2026 Jasmine Iwanek.
 */

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/sound.h>
#include <86box/plat_unused.h>
#include <86box/modem/modem_sound.h>

#include "v90modem/v90modem_bridge.h"
#include "v90modem/v90modem_pair.h"

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#define MODEM_SOUND_SLOTS 8
#define EVENT_QUEUE_SIZE 16
#define MAX_STEPS 2048
#define DIAL_TONE_MS 800
#define BUSY_TONE_MS 3000
/* Handshake audio from two back-to-back v90modem instances. */
#define PAIR_RATE       8000
#define PAIR_TIMEOUT_MS 5000   /* connect anyway this long after the expected carrier detect */
#define PAIR_QC_CD_MS   8960   /* carrier detect time with V.92 Quick Connect, see hs_pair_cd_ms */
#define PAIR_LP_HZ      3600.0 /* removes the images of the 8 kHz line audio */

/* Speaker gain for each ATL level. At the default one the line audio comes out as loud as
   from the AC'97 softmodem. */
#define SPEAKER_GAIN(level) (11000.0 * (level))
#define LINE_LEVEL          (0.5 / SPEAKER_GAIN(0.55)) /* one unit of the 16-bit line audio */
#define TONE_LEVEL          (7000.0 * LINE_LEVEL)      /* as in modem_line_tone_sample() */
#define DTMF_LEVEL          (30760.0 * LINE_LEVEL)     /* what Smart Link's driver dials with */

typedef struct {
    int dial_f1;
    int dial_f2;
    int ring_f1;
    int ring_f2;
    int busy_f1;
    int busy_f2;
    uint32_t ring_cadence[4]; /* ms on, off, on, off */
    uint32_t dial_cadence[4]; /* likewise, all 0 for a continuous tone */
    uint32_t ring_wait_ms;
    uint32_t busy_on_ms;
    uint32_t busy_off_ms;
    int law;
} modem_tone_profile_t;

/* Grouped from the national tones listed in the annex to ITU Operational Bulletin 955 (2010).
   Each group takes the tones of its largest members, with a tone modulated by a low frequency
   simplified to the plain tone. Continental Europe uses the German busy tone as a representative. */
static const modem_tone_profile_t modem_tone_profiles[MODEM_SOUND_REGION_COUNT] = {
    [MODEM_SOUND_REGION_NORTH_AMERICA] = {
        .dial_f1 = 350, .dial_f2 = 440, .ring_f1 = 440, .ring_f2 = 480,
        .busy_f1 = 480, .busy_f2 = 620, .ring_cadence = { 2000, 4000 },
        .ring_wait_ms = 2600, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ULAW
    },
    [MODEM_SOUND_REGION_UK] = {
        .dial_f1 = 350, .dial_f2 = 440, .ring_f1 = 400, .ring_f2 = 450,
        .busy_f1 = 400, .busy_f2 = 0, .ring_cadence = { 400, 200, 400, 2000 },
        .ring_wait_ms = 2900, .busy_on_ms = 375, .busy_off_ms = 375, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_EUROPE] = {
        .dial_f1 = 425, .dial_f2 = 0, .ring_f1 = 425, .ring_f2 = 0,
        .busy_f1 = 425, .busy_f2 = 0, .ring_cadence = { 1000, 4000 },
        .ring_wait_ms = 5000, .busy_on_ms = 480, .busy_off_ms = 480, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_JAPAN] = {
        .dial_f1 = 400, .dial_f2 = 0, .ring_f1 = 400, .ring_f2 = 0,
        .busy_f1 = 400, .busy_f2 = 0, .ring_cadence = { 1000, 2000 },
        .ring_wait_ms = 2800, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ULAW
    },
    [MODEM_SOUND_REGION_FRANCE] = {
        .dial_f1 = 440, .dial_f2 = 0, .ring_f1 = 440, .ring_f2 = 0,
        .busy_f1 = 440, .busy_f2 = 0, .ring_cadence = { 1500, 3500 },
        .ring_wait_ms = 5000, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_LATIN_AMERICA] = {
        .dial_f1 = 425, .dial_f2 = 0, .ring_f1 = 425, .ring_f2 = 0,
        .busy_f1 = 425, .busy_f2 = 0, .ring_cadence = { 1000, 4000 },
        .ring_wait_ms = 5000, .busy_on_ms = 250, .busy_off_ms = 250, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_RUSSIA] = {
        .dial_f1 = 425, .dial_f2 = 0, .ring_f1 = 425, .ring_f2 = 0,
        .busy_f1 = 425, .busy_f2 = 0, .ring_cadence = { 800, 3200 },
        .ring_wait_ms = 4000, .busy_on_ms = 400, .busy_off_ms = 400, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_CHINA] = {
        .dial_f1 = 450, .dial_f2 = 0, .ring_f1 = 450, .ring_f2 = 0,
        .busy_f1 = 450, .busy_f2 = 0, .ring_cadence = { 1000, 4000 },
        .ring_wait_ms = 5000, .busy_on_ms = 350, .busy_off_ms = 350, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_KOREA] = {
        .dial_f1 = 350, .dial_f2 = 440, .ring_f1 = 440, .ring_f2 = 480,
        .busy_f1 = 480, .busy_f2 = 620, .ring_cadence = { 1000, 2000 },
        .ring_wait_ms = 2800, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ULAW
    },
    [MODEM_SOUND_REGION_HONG_KONG] = {
        .dial_f1 = 350, .dial_f2 = 440, .ring_f1 = 440, .ring_f2 = 480,
        .busy_f1 = 480, .busy_f2 = 620, .ring_cadence = { 400, 200, 400, 3000 },
        .ring_wait_ms = 3900, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ULAW
    },
    [MODEM_SOUND_REGION_AUSTRALIA] = {
        .dial_f1 = 425, .dial_f2 = 0, .ring_f1 = 400, .ring_f2 = 450,
        .busy_f1 = 425, .busy_f2 = 0, .ring_cadence = { 400, 200, 400, 2000 },
        .ring_wait_ms = 2900, .busy_on_ms = 375, .busy_off_ms = 375, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_NEW_ZEALAND] = {
        .dial_f1 = 400, .dial_f2 = 0, .ring_f1 = 400, .ring_f2 = 450,
        .busy_f1 = 400, .busy_f2 = 0, .ring_cadence = { 400, 200, 400, 2000 },
        .ring_wait_ms = 2900, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_SOUTHERN_AFRICA] = {
        .dial_f1 = 400, .dial_f2 = 0, .ring_f1 = 400, .ring_f2 = 0,
        .busy_f1 = 400, .busy_f2 = 0, .ring_cadence = { 400, 200, 400, 2000 },
        .ring_wait_ms = 2900, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_ITALY] = {
        .dial_f1 = 425, .dial_f2 = 0, .ring_f1 = 425, .ring_f2 = 0,
        .busy_f1 = 425, .busy_f2 = 0, .ring_cadence = { 1000, 4000 }, .dial_cadence = { 200, 200, 600, 1000 },
        .ring_wait_ms = 5000, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_GREECE] = {
        .dial_f1 = 425, .dial_f2 = 0, .ring_f1 = 425, .ring_f2 = 0,
        .busy_f1 = 425, .busy_f2 = 0, .ring_cadence = { 1000, 4000 }, .dial_cadence = { 200, 300, 700, 800 },
        .ring_wait_ms = 5000, .busy_on_ms = 500, .busy_off_ms = 500, .law = V90M_LAW_ALAW
    },
    [MODEM_SOUND_REGION_CZECH] = {
        .dial_f1 = 425, .dial_f2 = 0, .ring_f1 = 425, .ring_f2 = 0,
        .busy_f1 = 425, .busy_f2 = 0, .ring_cadence = { 1000, 4000 }, .dial_cadence = { 330, 330, 660, 660 },
        .ring_wait_ms = 5000, .busy_on_ms = 330, .busy_off_ms = 330, .law = V90M_LAW_ALAW
    }
};

/* Countries (upper case, and the codes used for Latin America as a whole) in each region, then
   languages (lower case) for when the country is not known. Continental Europe has none listed, as
   it stands in for everywhere else: 425 Hz is the most common tone and what ITU-T E.180 prefers.
   Countries missing from the ITU's list go with their neighbors or former administrators. */
static const char *const modem_region_codes[MODEM_SOUND_REGION_COUNT] = {
    [MODEM_SOUND_REGION_NORTH_AMERICA]   = "US CA AG AI AS BB BM BS DM GD GU JM KN MP MS PH PR TC TT UM VG VI en",
    [MODEM_SOUND_REGION_UK]              = "GB AC AE BW FK GG GI IM JE PG QA SC SH VC",
    [MODEM_SOUND_REGION_JAPAN]           = "JP AO CL GH IL IQ MZ NG PK ST TH he ja th ur",
    [MODEM_SOUND_REGION_FRANCE]          = "FR BJ BL CG CM GA GF GP HN KM MC MF MG MQ NC NE PF PM RE RW SN TD TF TG WF YT fr",
    [MODEM_SOUND_REGION_LATIN_AMERICA]   = "BR MX 419 XL AD AR AX BO CO EC EE FI FO GL GT HU IS LT LV MM NI NP PA SR SV TN "
                                           "et fi fo hu is lt lv my ne pt",
    [MODEM_SOUND_REGION_RUSSIA]          = "RU AM AZ BY ET KG KZ MD TJ TM UA UZ WS am az be hy kk ky ru tg tk uk uz",
    [MODEM_SOUND_REGION_CHINA]           = "CN BD CD CR GN SY bn zh",
    [MODEM_SOUND_REGION_KOREA]           = "KR IO TW ko",
    [MODEM_SOUND_REGION_HONG_KONG]       = "HK",
    [MODEM_SOUND_REGION_AUSTRALIA]       = "AU BH CC CX FJ IE KE KH KI LC LK MY NF OM SG ga km ms si",
    [MODEM_SOUND_REGION_NEW_ZEALAND]     = "NZ BN CK NR NU SB TK mi",
    [MODEM_SOUND_REGION_SOUTHERN_AFRICA] = "ZA BT DO IN MV NA SZ TZ af gu hi kn ml mr pa sw ta te zu",
    [MODEM_SOUND_REGION_ITALY]           = "IT MT SM VA it mt",
    [MODEM_SOUND_REGION_GREECE]          = "GR BA GY HR ME MK RS SI XK bs el hr mk sl sr",
    [MODEM_SOUND_REGION_CZECH]           = "CZ SK cs sk"
};

typedef struct {
    int kind;
    int digit;
    uint32_t samples;
} dial_step_t;

typedef struct {
    int type;
    int arg;
    int seq;
    char number[128];
} sound_event_t;

enum { PH_IDLE, PH_DIAL, PH_RING, PH_HANDSHAKE, PH_ONLINE, PH_BUSY, PH_RINGING };
enum { STEP_TONE, STEP_DTMF, STEP_PULSE, STEP_SILENCE, STEP_MAKE };

struct modem_sound_t {
    sound_event_t events[EVENT_QUEUE_SIZE];
    atomic_uint write_index;
    atomic_uint read_index;
    atomic_int mode;
    atomic_int level;
    atomic_int region;
    atomic_int off;
    atomic_int standard;
    atomic_int ms_standard; /* +MS override, MODEM_SOUND_STD_AUTO for none */
    atomic_int ms_down;     /* rate it connects at */
    atomic_int ms_up;       /* upstream limit, 0 for none */
    int in_use;
    void *source;
    int phase;
    int rate;
    int pulse;
    int s8;
    uint32_t sample;
    uint32_t step_start;
    int step_count;
    int step_index;
    int dial_connect_after;
    int pending_event;
    int pending_arg;
    int pending_seq;
    int hs_answerer;
    int hs_off;
    int hs_seq;        /* call the handshake belongs to */
    int hs_cd;         /* carrier detect, in ms from the answer */
    atomic_int call_seq;    /* advances on every event but CONNECT */
    atomic_int carrier_seq; /* call whose handshake has reached its data phase */
    uint32_t pair_gen; /* pair session, 0 once it is over */
    int pair_started;
    double pair_pos;
    double pair_hist[2][4];
    double pair_bq[5];
    double pair_z[2][4];
    double out_l; /* local modem */
    double out_r; /* telephone line */
    dial_step_t steps[MAX_STEPS];
    double phase1;
    double phase2;
    double phase3;
    uint32_t noise_state;
};

static modem_sound_t *modem_speakers[MODEM_SOUND_SLOTS];

/* Only one modem is heard at a time: several of them dialing at once (Multilink PPP) would be
   a mess, and there is only one pair for the handshake. */
static _Atomic(modem_sound_t *) modem_speaker_owner;
static modem_sound_t            modem_speaker_softmodem; /* stands for the softmodems as the owner */
static int                      modem_speaker_softmodems;

static void
modem_speaker_release(modem_sound_t *sound)
{
    modem_sound_t *owner = sound;

    atomic_compare_exchange_strong(&modem_speaker_owner, &owner, NULL);
}

/* First come, first served. A modem that is kept silent goes through its calls all the same. */
static int
modem_speaker_claim(modem_sound_t *sound)
{
    modem_sound_t *owner = NULL;

    /* Leave it to the others when the speaker is off (ATM0). */
    if (!atomic_load(&sound->mode)) {
        modem_speaker_release(sound);
        return 0;
    }
    return atomic_compare_exchange_strong(&modem_speaker_owner, &owner, sound) || owner == sound;
}

void
modem_sound_softmodem(int active)
{
    if (active) {
        modem_speaker_softmodems++;
        atomic_store(&modem_speaker_owner, &modem_speaker_softmodem);
    } else if (--modem_speaker_softmodems == 0)
        modem_speaker_release(&modem_speaker_softmodem);
}

static double
modem_oscillator(double *phase, double frequency, int rate)
{
    *phase += 2.0 * M_PI * frequency / rate;
    if (*phase >= 2.0 * M_PI)
        *phase -= 2.0 * M_PI;
    return sin(*phase);
}

static double
modem_noise(modem_sound_t *sound)
{
    sound->noise_state = sound->noise_state * 1664525u + 1013904223u;
    return ((double) (sound->noise_state >> 8) / 8388608.0) - 1.0;
}

static const modem_tone_profile_t *
modem_sound_profile(modem_sound_t *sound)
{
    int region = atomic_load(&sound->region);
    if (region < 0 || region >= MODEM_SOUND_REGION_COUNT)
        region = MODEM_SOUND_REGION_NORTH_AMERICA;
    return &modem_tone_profiles[region];
}

static double
modem_tone(modem_sound_t *sound, int f1, int f2)
{
    double value = modem_oscillator(&sound->phase1, f1, sound->rate);
    if (f2)
        value = 0.5 * value + 0.5 * modem_oscillator(&sound->phase2, f2, sound->rate);
    return value;
}

static uint32_t
modem_cadence_ms(const uint32_t *cadence)
{
    return cadence[0] + cadence[1] + cadence[2] + cadence[3];
}

static int
modem_cadence_on(const uint32_t *cadence, uint32_t ms)
{
    uint32_t cycle = modem_cadence_ms(cadence);

    if (!cycle)
        return 1;
    ms %= cycle;
    if (ms < cadence[0])
        return 1;
    ms -= cadence[0];
    return ms >= cadence[1] && ms < cadence[1] + cadence[2];
}

static double
modem_dial_tone(modem_sound_t *sound, uint32_t ms)
{
    const modem_tone_profile_t *profile = modem_sound_profile(sound);
    return modem_cadence_on(profile->dial_cadence, ms)
               ? modem_tone(sound, profile->dial_f1, profile->dial_f2)
               : 0.0;
}

static uint32_t
modem_ms_samples(modem_sound_t *sound, uint32_t milliseconds)
{
    return (uint32_t) (((uint64_t) milliseconds * (uint64_t) sound->rate) / 1000u);
}

static void
modem_add_step(modem_sound_t *sound, int kind, int digit, uint32_t ms)
{
    if (!ms || sound->step_count >= MAX_STEPS)
        return;
    sound->steps[sound->step_count++] = (dial_step_t) {
        .kind = kind,
        .digit = digit,
        .samples = modem_ms_samples(sound, ms)
    };
}

static void
modem_build_dial(modem_sound_t *sound, const char *number, int s6, int s8, int s11,
                 int pulse, int detect)
{
    sound->step_count = 0;
    modem_add_step(sound, STEP_TONE, 0, detect ? DIAL_TONE_MS : (uint32_t) s6 * 1000u);
    for (const char *p = number; p && *p; p++) {
        const char c = *p;
        if (c == 'T' || c == 't')
            pulse = 0;
        else if (c == 'P' || c == 'p')
            pulse = 1;
        else if (c == ',')
            modem_add_step(sound, STEP_TONE, 0, (uint32_t) s8 * 1000u);
        else if (c == 'W' || c == 'w')
            modem_add_step(sound, STEP_TONE, 0, DIAL_TONE_MS);
        else if (c >= '0' && c <= '9') {
            if (pulse) {
                const int count = c == '0' ? 10 : c - '0';
                for (int i = 0; i < count; i++) {
                    modem_add_step(sound, STEP_PULSE, 0, 60);
                    modem_add_step(sound, STEP_MAKE, 0, 40);
                }
                modem_add_step(sound, STEP_SILENCE, 0, 700);
            } else {
                modem_add_step(sound, STEP_DTMF, c, (uint32_t) s11);
                modem_add_step(sound, STEP_SILENCE, 0, (uint32_t) s11);
            }
        } else if (!pulse && (c == '*' || c == '#' || (c >= 'A' && c <= 'D'))) {
            modem_add_step(sound, STEP_DTMF, c, (uint32_t) s11);
            modem_add_step(sound, STEP_SILENCE, 0, (uint32_t) s11);
        }
    }
    modem_add_step(sound, STEP_SILENCE, 0, 600);
    sound->step_index = 0;
    sound->step_start = 0;
    sound->phase = PH_DIAL;
    sound->sample = 0;
}

uint32_t
modem_sound_dial_ms(const char *number, int s6, int s8, int s11, int pulse, int detect)
{
    uint32_t ms = (detect ? DIAL_TONE_MS : (uint32_t) s6 * 1000u) + 600;
    for (const char *p = number; p && *p; p++) {
        const char c = *p;
        if (c == 'T' || c == 't')
            pulse = 0;
        else if (c == 'P' || c == 'p')
            pulse = 1;
        else if (c == ',')
            ms += (uint32_t) s8 * 1000u;
        else if (c == 'W' || c == 'w')
            ms += DIAL_TONE_MS;
        else if (c >= '0' && c <= '9')
            ms += pulse ? (uint32_t) ((c == '0' ? 10 : c - '0') * 100 + 700) : (uint32_t) s11 * 2u;
        else if (!pulse && (c == '*' || c == '#' || (c >= 'A' && c <= 'D')))
            ms += (uint32_t) s11 * 2u;
    }
    return ms;
}

/* ---- Handshake ----------------------------------------------------------------------- */

static int
hs_resolve_standard(int standard, uint32_t baud)
{
    if (standard > MODEM_SOUND_STD_AUTO && standard < MODEM_SOUND_STD_COUNT)
        return standard;
    if (baud <= 300)
        return MODEM_SOUND_STD_V21;
    if (baud <= 1200)
        return MODEM_SOUND_STD_V22;
    if (baud <= 2400)
        return MODEM_SOUND_STD_V22BIS;
    if (baud <= 9600)
        return MODEM_SOUND_STD_V32;
    if (baud <= 14400)
        return MODEM_SOUND_STD_V32BIS;
    if (baud <= 38400)
        return MODEM_SOUND_STD_V34;
    return MODEM_SOUND_STD_V90;
}

/* v90modem modulation names for the back-to-back pair. */
static const char *const hs_pair_modes[MODEM_SOUND_STD_COUNT] = {
    [MODEM_SOUND_STD_V21]     = "v21",
    [MODEM_SOUND_STD_V22]     = "v22-1200",
    [MODEM_SOUND_STD_V22BIS]  = "v22",
    [MODEM_SOUND_STD_V32]     = "v32",
    [MODEM_SOUND_STD_V32BIS]  = "v32bis",
    [MODEM_SOUND_STD_V34]     = "v34",
    [MODEM_SOUND_STD_K56FLEX] = "k56",
    [MODEM_SOUND_STD_X2]      = "x2",
    [MODEM_SOUND_STD_V90]     = "v90",
    [MODEM_SOUND_STD_V92]     = "v92"
};

/* Carrier detect time of the pair in ms after answer. The pair is deterministic, so the
   virtual ISP can schedule CONNECT ahead of time; these match what it measures (in 20 ms
   blocks, both G.711 laws), with V.8bis on for K56flex and V.92. */
static const uint32_t hs_pair_cd_ms[MODEM_SOUND_STD_COUNT] = {
    [MODEM_SOUND_STD_V21]     = 6480,
    [MODEM_SOUND_STD_V22]     = 9560,
    [MODEM_SOUND_STD_V22BIS]  = 8760,
    [MODEM_SOUND_STD_V32]     = 10640,
    [MODEM_SOUND_STD_V32BIS]  = 10540,
    [MODEM_SOUND_STD_V34]     = 13500,
    [MODEM_SOUND_STD_K56FLEX] = 23700,
    [MODEM_SOUND_STD_X2]      = 14780,
    [MODEM_SOUND_STD_V90]     = 15780,
    [MODEM_SOUND_STD_V92]     = 16820
};

/* Downstream rate the pair negotiates (both G.711 laws). */
static const uint32_t hs_pair_rates[MODEM_SOUND_STD_COUNT] = {
    [MODEM_SOUND_STD_V21]     = 300,
    [MODEM_SOUND_STD_V22]     = 1200,
    [MODEM_SOUND_STD_V22BIS]  = 2400,
    [MODEM_SOUND_STD_V32]     = 9600,
    [MODEM_SOUND_STD_V32BIS]  = 14400,
    [MODEM_SOUND_STD_V34]     = 33600,
    [MODEM_SOUND_STD_K56FLEX] = 52000,
    [MODEM_SOUND_STD_X2]      = 56000,
    [MODEM_SOUND_STD_V90]     = 56000,
    [MODEM_SOUND_STD_V92]     = 56000
};

/* Downstream rates the pair can be limited to: low to high bit/s, in steps of a third of step3. */
static const struct {
    uint32_t low;
    uint32_t high;
    uint32_t step3;
} hs_pair_ladders[MODEM_SOUND_STD_COUNT] = {
    [MODEM_SOUND_STD_V21]     = {   300,   300, 900 },
    [MODEM_SOUND_STD_V22]     = {  1200,  1200, 3600 },
    [MODEM_SOUND_STD_V22BIS]  = {  1200,  2400, 3600 },
    [MODEM_SOUND_STD_V32]     = {  4800,  9600, 14400 },
    [MODEM_SOUND_STD_V32BIS]  = {  4800, 14400, 7200 },
    [MODEM_SOUND_STD_V34]     = {  4800, 33600, 7200 },
    [MODEM_SOUND_STD_K56FLEX] = { 32000, 56000, 6000 },
    [MODEM_SOUND_STD_X2]      = { 32000, 56000, 4000 },
    [MODEM_SOUND_STD_V90]     = { 28000, 56000, 4000 },
    [MODEM_SOUND_STD_V92]     = { 28000, 56000, 4000 }
};

/* Next standard down for automode. */
static const int hs_pair_fallback[MODEM_SOUND_STD_COUNT] = {
    [MODEM_SOUND_STD_V32]     = MODEM_SOUND_STD_V22BIS,
    [MODEM_SOUND_STD_V32BIS]  = MODEM_SOUND_STD_V22BIS,
    [MODEM_SOUND_STD_V34]     = MODEM_SOUND_STD_V32BIS,
    [MODEM_SOUND_STD_K56FLEX] = MODEM_SOUND_STD_V34,
    [MODEM_SOUND_STD_X2]      = MODEM_SOUND_STD_V34,
    [MODEM_SOUND_STD_V90]     = MODEM_SOUND_STD_V34,
    [MODEM_SOUND_STD_V92]     = MODEM_SOUND_STD_V90
};

/* Fastest downstream rate of a standard within the limits, 0 if there is none. */
static uint32_t
hs_down_rate(int std, uint32_t min, uint32_t max)
{
    uint32_t best = 0;

    if (!max && hs_pair_rates[std] >= min)
        return hs_pair_rates[std];
    for (uint32_t step = 0;; step++) {
        uint32_t rate = hs_pair_ladders[std].low + step * hs_pair_ladders[std].step3 / 3;

        if (rate > hs_pair_ladders[std].high || (max && rate > max))
            break;
        /* The x2 rates below 40000 are 4000 apart. */
        if (std == MODEM_SOUND_STD_X2 && rate < 40000 && rate % 4000)
            continue;
        best = rate;
    }
    return best >= min ? best : 0;
}

/* Fastest upstream rate of V.34 and the PCM standards, 0 if it can't be as low as max. */
static uint32_t
hs_up_rate(int std, uint32_t max)
{
    uint32_t top = (std == MODEM_SOUND_STD_V34) ? 33600 : 31200;

    if (std == MODEM_SOUND_STD_V92 && (!max || max >= 48000))
        return 48000; /* PCM upstream */
    if (!max || max >= top)
        return top;
    return max < 4800 ? 0 : max / 2400 * 2400;
}

static uint32_t
hs_carrier_ms(int std, int quick)
{
    return (quick && std == MODEM_SOUND_STD_V92) ? PAIR_QC_CD_MS : hs_pair_cd_ms[std];
}

static int
hs_pair_v8bis(int std)
{
    return std == MODEM_SOUND_STD_K56FLEX || std == MODEM_SOUND_STD_V92;
}

uint32_t
modem_sound_ring_ms(modem_sound_t *sound)
{
    const modem_tone_profile_t *profile = sound ? modem_sound_profile(sound)
                                                : &modem_tone_profiles[MODEM_SOUND_REGION_NORTH_AMERICA];
    if (MODEM_SOUND_RING_COUNT == 0)
        return 0;
    return profile->ring_wait_ms + (MODEM_SOUND_RING_COUNT - 1) * modem_cadence_ms(profile->ring_cadence);
}

uint32_t
modem_sound_busy_ms(modem_sound_t *sound)
{
    const modem_tone_profile_t *profile = sound ? modem_sound_profile(sound)
                                                : &modem_tone_profiles[MODEM_SOUND_REGION_NORTH_AMERICA];
    uint32_t cycle = profile->busy_on_ms + profile->busy_off_ms;

    return ((BUSY_TONE_MS + cycle - 1) / cycle) * cycle;
}

int
modem_sound_standard(modem_sound_t *sound, uint32_t baud)
{
    int standard = sound ? atomic_load(&sound->ms_standard) : MODEM_SOUND_STD_AUTO;

    if (sound && standard == MODEM_SOUND_STD_AUTO)
        standard = atomic_load(&sound->standard);
    return hs_resolve_standard(standard, baud);
}

uint32_t
modem_sound_line_rate(modem_sound_t *sound, uint32_t baud)
{
    if (sound && atomic_load(&sound->ms_standard) != MODEM_SOUND_STD_AUTO)
        return (uint32_t) atomic_load(&sound->ms_down);
    return hs_pair_rates[modem_sound_standard(sound, baud)];
}

uint32_t
modem_sound_line_tx_rate(modem_sound_t *sound, uint32_t baud)
{
    const int std = modem_sound_standard(sound, baud);

    if (sound && atomic_load(&sound->ms_standard) != MODEM_SOUND_STD_AUTO && atomic_load(&sound->ms_up))
        return (uint32_t) atomic_load(&sound->ms_up);
    return (std <= MODEM_SOUND_STD_V32BIS) ? hs_pair_rates[std] : hs_up_rate(std, 0);
}

int
modem_sound_set_modulation(modem_sound_t *sound, const modem_sound_modulation_t *modulation)
{
    int      std  = modulation ? modulation->standard : MODEM_SOUND_STD_AUTO;
    uint32_t down = 0;
    uint32_t up   = 0;

    if (modulation) {
        while (std != MODEM_SOUND_STD_AUTO) {
            if (std <= MODEM_SOUND_STD_V32BIS) {
                /* The same rate both ways. */
                uint32_t min = MAX(modulation->min_tx, modulation->min_rx);
                uint32_t max = MIN(modulation->max_tx, modulation->max_rx);

                if (!max)
                    max = MAX(modulation->max_tx, modulation->max_rx);
                up = down = hs_down_rate(std, min, max);
            } else {
                down = hs_down_rate(std, modulation->min_rx, modulation->max_rx);
                up   = hs_up_rate(std, modulation->max_tx);
                if (up < modulation->min_tx)
                    up = 0;
            }
            if (down && up)
                break;
            std = modulation->automode ? hs_pair_fallback[std] : MODEM_SOUND_STD_AUTO;
        }
        if (std == MODEM_SOUND_STD_AUTO)
            return 0;
        if (std == MODEM_SOUND_STD_V22BIS && down == 1200)
            std = MODEM_SOUND_STD_V22;
        if (std > MODEM_SOUND_STD_V32BIS && !modulation->max_tx)
            up = 0;
    }

    if (sound) {
        atomic_store(&sound->ms_down, (int) down);
        atomic_store(&sound->ms_up, (int) up);
        atomic_store(&sound->ms_standard, std);
    }
    return 1;
}

uint32_t
modem_sound_handshake_for(modem_sound_t *sound, uint32_t baud, int quick)
{
    if (!modem_sound_has_handshake(sound))
        return 0;
    return hs_carrier_ms(modem_sound_standard(sound, baud), quick) + PAIR_TIMEOUT_MS;
}

int
modem_sound_carrier(modem_sound_t *sound)
{
    return sound && atomic_load(&sound->carrier_seq) == atomic_load(&sound->call_seq);
}

void
modem_sound_set_handshake(modem_sound_t *sound, int handshake, int standard)
{
    if (!sound)
        return;
    atomic_store(&sound->off, handshake == MODEM_SOUND_HANDSHAKE_OFF);
    atomic_store(&sound->standard,
                 (standard >= 0 && standard < MODEM_SOUND_STD_COUNT) ? standard : MODEM_SOUND_STD_AUTO);
}

int
modem_sound_has_handshake(modem_sound_t *sound)
{
    return sound && !atomic_load(&sound->off);
}

void
modem_sound_set_region(modem_sound_t *sound, int region)
{
    if (!sound)
        return;
    if (region < 0 || region >= MODEM_SOUND_REGION_COUNT)
        region = MODEM_SOUND_REGION_NORTH_AMERICA;
    atomic_store(&sound->region, region);
}

void
modem_sound_event(modem_sound_t *sound, int type, const char *number, int arg)
{
    if (!sound)
        return;
    const unsigned write = atomic_load(&sound->write_index);
    const unsigned read = atomic_load(&sound->read_index);
    if (write - read >= EVENT_QUEUE_SIZE)
        return;
    sound_event_t *event = &sound->events[write % EVENT_QUEUE_SIZE];
    if (type != MODEM_SOUND_CONNECT)
        atomic_fetch_add(&sound->call_seq, 1);
    event->seq  = atomic_load(&sound->call_seq);
    event->type = type;
    event->arg = arg;
    snprintf(event->number, sizeof(event->number), "%s", number ? number : "");
    atomic_store(&sound->write_index, write + 1);
}

void
modem_sound_speaker(modem_sound_t *sound, int mode, int level)
{
    if (!sound)
        return;
    atomic_store(&sound->mode, mode < 0 ? 0 : (mode > 3 ? 3 : mode));
    atomic_store(&sound->level, level < 0 ? 0 : (level > 3 ? 3 : level));
}

static void
modem_sound_pair_end(modem_sound_t *sound)
{
    if (sound->pair_gen)
        v90m_pair_stop(sound->pair_gen);
    sound->pair_gen = 0;
}

static void
modem_sound_pair_begin(modem_sound_t *sound, int std, int quick)
{
    int max_down = 0;
    int max_up   = 0;

    if (atomic_load(&sound->ms_standard) != MODEM_SOUND_STD_AUTO) {
        max_down = atomic_load(&sound->ms_down);
        max_up   = atomic_load(&sound->ms_up);
    }

    sound->pair_started = 0;
    sound->pair_pos     = 0.0;
    memset(sound->pair_hist, 0, sizeof(sound->pair_hist));
    memset(sound->pair_z, 0, sizeof(sound->pair_z));

    /* Second-order Butterworth low-pass after the 8 kHz -> output rate interpolation. */
    if (sound->rate > 2.0 * PAIR_LP_HZ) {
        double w0    = 2.0 * M_PI * PAIR_LP_HZ / sound->rate;
        double alpha = sin(w0) / 1.41421356237309504880; /* Q = 1 / sqrt(2) */
        double a0    = 1.0 + alpha;

        sound->pair_bq[0] = (1.0 - cos(w0)) / 2.0 / a0;
        sound->pair_bq[1] = (1.0 - cos(w0)) / a0;
        sound->pair_bq[2] = sound->pair_bq[0];
        sound->pair_bq[3] = -2.0 * cos(w0) / a0;
        sound->pair_bq[4] = (1.0 - alpha) / a0;
    } else {
        sound->pair_bq[0] = 1.0;
        sound->pair_bq[1] = sound->pair_bq[2] = sound->pair_bq[3] = sound->pair_bq[4] = 0.0;
    }

    sound->pair_gen = v90m_pair_start(hs_pair_modes[std], modem_sound_profile(sound)->law, hs_pair_v8bis(std), quick,
                                      max_down, max_up);
    if (sound->pair_gen)
        pclog("Modem sound: %s handshake started%s, %u bps\n", hs_pair_modes[std],
              (quick && std == MODEM_SOUND_STD_V92) ? " (Quick Connect)" : "",
              max_down ? (uint32_t) max_down : hs_pair_rates[std]);
    else
        pclog("Modem sound: the handshake thread did not start, %s handshake is silent\n", hs_pair_modes[std]);
}

static void
modem_sound_start_handshake(modem_sound_t *sound, int arg, int seq)
{
    const uint32_t baud  = (uint32_t) (arg >> 8) * 100u;
    const int      std   = modem_sound_standard(sound, baud);
    const int      quick = !!(arg & MODEM_SOUND_ANSWER_QUICK);

    sound->phase       = PH_HANDSHAKE;
    sound->sample      = 0;
    sound->hs_off      = atomic_load(&sound->off);
    sound->hs_seq      = seq;
    sound->hs_answerer = !!(arg & MODEM_SOUND_ANSWER_ANSWERER);
    sound->hs_cd       = (int) hs_carrier_ms(std, quick);
    if (sound->hs_off)
        modem_speaker_release(sound);
    else if (modem_speaker_claim(sound))
        modem_sound_pair_begin(sound, std, quick);
    else
        pclog("Modem sound: %s handshake is silent, %s\n", hs_pair_modes[std],
              atomic_load(&sound->mode) ? "another modem is using the speaker" : "the speaker is off");
}

static void
modem_sound_apply_event(modem_sound_t *sound, int type, int arg, int seq)
{
    modem_sound_pair_end(sound);
    switch (type) {
        case MODEM_SOUND_ANSWER:
            modem_sound_start_handshake(sound, arg, seq);
            break;
        case MODEM_SOUND_CONNECT:
            modem_speaker_release(sound);
            sound->phase = PH_ONLINE;
            sound->sample = 0;
            break;
        case MODEM_SOUND_BUSY:
            modem_speaker_claim(sound);
            sound->phase = PH_BUSY;
            sound->sample = 0;
            break;
        case MODEM_SOUND_RINGING:
            modem_speaker_claim(sound);
            sound->phase = PH_RINGING;
            sound->sample = 0;
            sound->phase1 = sound->phase2 = sound->phase3 = 0.0;
            break;
        case MODEM_SOUND_HANGUP:
        default:
            modem_speaker_release(sound);
            sound->phase = PH_IDLE;
            sound->sample = 0;
            break;
    }
}

static void
modem_sound_take_events(modem_sound_t *sound)
{
    const unsigned write = atomic_load(&sound->write_index);
    unsigned read = atomic_load(&sound->read_index);
    while (read != write) {
        const sound_event_t *event = &sound->events[read % EVENT_QUEUE_SIZE];
        if (event->type != MODEM_SOUND_DIAL && sound->phase == PH_DIAL
            && sound->step_index < sound->step_count) {
            /* Do not let a fast failure/hangup erase the dial tones before they play. */
            sound->pending_event = event->type;
            sound->pending_arg = event->arg;
            sound->pending_seq = event->seq;
            read++;
            continue;
        }
        switch (event->type) {
            case MODEM_SOUND_DIAL:
                modem_sound_pair_end(sound);
                modem_speaker_claim(sound);
                modem_build_dial(sound, event->number, (event->arg >> 10) & 0xff,
                                 event->arg & 0xff, (event->arg >> 18) & 0xff,
                                 (event->arg >> 8) & 1, (event->arg >> 26) & 1);
                sound->dial_connect_after = !!(event->arg & MODEM_SOUND_DIAL_CONNECT_AFTER);
                sound->pending_event = -1;
                break;
            default:
                modem_sound_apply_event(sound, event->type, event->arg, event->seq);
                break;
        }
        read++;
    }
    atomic_store(&sound->read_index, read);
}

static double
modem_dtmf(modem_sound_t *sound, int digit)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double rows[] = { 697, 770, 852, 941 };
    static const double cols[] = { 1209, 1336, 1477, 1633 };
    const char *key = strchr(keys, digit);
    if (!key)
        return 0.0;
    const int index = (int) (key - keys);
    return 0.5 * modem_oscillator(&sound->phase1, rows[index / 4], sound->rate)
         + 0.5 * modem_oscillator(&sound->phase2, cols[index % 4], sound->rate);
}

static double
modem_ringback(modem_sound_t *sound)
{
    const modem_tone_profile_t *profile = modem_sound_profile(sound);
    const uint32_t ms = (uint32_t) (((uint64_t) sound->sample * 1000u) / sound->rate);
    return modem_cadence_on(profile->ring_cadence, ms)
               ? modem_tone(sound, profile->ring_f1, profile->ring_f2)
               : 0.0;
}

static double
modem_busy_tone(modem_sound_t *sound)
{
    const modem_tone_profile_t *profile = modem_sound_profile(sound);
    const uint32_t ms = (uint32_t) (((uint64_t) sound->sample * 1000u) / sound->rate);
    const uint32_t cycle = profile->busy_on_ms + profile->busy_off_ms;
    return (ms % cycle < profile->busy_on_ms)
               ? modem_tone(sound, profile->busy_f1, profile->busy_f2)
               : 0.0;
}

static double
modem_ringing_tone(modem_sound_t *sound)
{
    const modem_tone_profile_t *profile = modem_sound_profile(sound);
    const uint32_t ms = (uint32_t) (((uint64_t) sound->sample * 1000u) / sound->rate);
    if (!modem_cadence_on(profile->ring_cadence, ms))
        return 0.0;

    /* A 20 Hz burst-gated dual tone gives the modem speaker a bell-like ring. */
    const double carrier = modem_tone(sound, profile->ring_f1, profile->ring_f2);
    const double ring_gate = modem_oscillator(&sound->phase3, 20, sound->rate);
    return (ring_gate > 0.0) ? carrier : 0.0;
}

static int
hs_audible_cd(const modem_sound_t *sound, int mode, int cd)
{
    switch (mode) {
        case 1:
            return !cd;
        case 2:
            return 1;
        case 3:
            return sound->hs_answerer && !cd;
        default:
            return 0;
    }
}

/* Catmull-Rom interpolation between h[1] and h[2]. */
static double
pair_cubic(const double *h, double t)
{
    return h[1] + 0.5 * t * (h[2] - h[0]
                             + t * (2.0 * h[0] - 5.0 * h[1] + 4.0 * h[2] - h[3]
                                    + t * (3.0 * (h[1] - h[2]) + h[3] - h[0])));
}

static double
pair_filter(modem_sound_t *sound, int ch, double x)
{
    double       *z = sound->pair_z[ch];
    const double *b = sound->pair_bq;
    double        y = b[0] * x + b[1] * z[0] + b[2] * z[1] - b[3] * z[2] - b[4] * z[3];

    z[1] = z[0];
    z[0] = x;
    z[3] = z[2];
    z[2] = y;
    return y;
}

/* Advance the 8 kHz stereo pair stream by one output sample. Returns 0 before the first
   pair sample arrives. */
static int
modem_sound_pair_step(modem_sound_t *sound, double *caller, double *answerer)
{
    int16_t c;
    int16_t a;

    sound->pair_pos += (double) PAIR_RATE / sound->rate;
    while (sound->pair_pos >= 1.0) {
        if (!v90m_pair_pop_sample(sound->pair_gen, &c, &a)) {
            /* Not started yet, or an underrun: hold the position. */
            sound->pair_pos = sound->pair_started ? 0.999 : 1.0;
            if (!sound->pair_started)
                return 0;
            break;
        }
        sound->pair_started = 1;
        for (int ch = 0; ch < 2; ch++) {
            double *h = sound->pair_hist[ch];
            h[0]      = h[1];
            h[1]      = h[2];
            h[2]      = h[3];
            h[3]      = (ch ? a : c) * LINE_LEVEL;
        }
        sound->pair_pos -= 1.0;
    }
    *caller   = pair_filter(sound, 0, pair_cubic(sound->pair_hist[0], sound->pair_pos));
    *answerer = pair_filter(sound, 1, pair_cubic(sound->pair_hist[1], sound->pair_pos));
    return 1;
}

/* Handshake from the back-to-back modem pair: the local modem on the left channel, the line on
   the right. The pair stream is consumed whatever the speaker mode, since carrier detect
   follows its playback position. */
static void
modem_sound_handshake_sample(modem_sound_t *sound, int mode, uint32_t ms)
{
    double caller;
    double answerer;
    bool   cd  = false;
    bool   fin = false;

    if (sound->pair_gen && !v90m_pair_status(sound->pair_gen, &cd, &fin, NULL))
        sound->pair_gen = 0;
    if (!sound->pair_gen)
        cd = ms >= (uint32_t) sound->hs_cd;
    if (cd)
        atomic_store(&sound->carrier_seq, sound->hs_seq);
    if (!sound->pair_gen || !modem_sound_pair_step(sound, &caller, &answerer)
        || !hs_audible_cd(sound, mode, cd))
        return;
    sound->out_l = sound->hs_answerer ? answerer : caller;
    sound->out_r = sound->hs_answerer ? caller : answerer;
}

/* One sample of both channels: the local modem on the left, the telephone line on the right. */
static void
modem_sound_sample(modem_sound_t *sound, int mode)
{
    const uint32_t ms      = (uint32_t) (((uint64_t) sound->sample * 1000u) / sound->rate);
    const int      dialing = mode == 1 || mode == 2; /* ATM3 keeps dialing silent */

    sound->out_l = sound->out_r = 0.0;
    if (sound->phase == PH_DIAL) {
        if (sound->step_index < sound->step_count) {
            const dial_step_t *step = &sound->steps[sound->step_index];
            const uint32_t elapsed = sound->sample - sound->step_start;
            if (dialing) {
                switch (step->kind) {
                    case STEP_TONE:
                        sound->out_r = TONE_LEVEL * modem_dial_tone(sound, (uint32_t) (((uint64_t) elapsed * 1000u) / sound->rate));
                        break;
                    case STEP_DTMF:
                        sound->out_l = DTMF_LEVEL * modem_dtmf(sound, step->digit);
                        break;
                    case STEP_PULSE:
                    case STEP_MAKE: {
                        /* Relay break and make each produce a short, decaying click. */
                        const double age = (double) elapsed / sound->rate;
                        sound->out_l = age < 0.015 ? 0.9 * modem_noise(sound) * exp(-age / 0.0025) : 0.0;
                        break;
                    }
                    default: break;
                }
            }
            if (elapsed + 1 >= step->samples) {
                sound->step_index++;
                sound->step_start = sound->sample + 1;
            }
        } else {
            if (sound->dial_connect_after) {
                sound->dial_connect_after = 0;
                modem_speaker_release(sound);
                sound->phase = PH_ONLINE;
                sound->sample = 0;
            } else if (sound->pending_event >= 0) {
                const int pending_event = sound->pending_event;
                sound->pending_event = -1;
                modem_sound_apply_event(sound, pending_event, sound->pending_arg, sound->pending_seq);
            } else {
                sound->phase = PH_RING;
                sound->sample = 0;
            }
        }
    } else if (sound->phase == PH_RING) {
        if (dialing)
            sound->out_r = TONE_LEVEL * modem_ringback(sound);
    } else if (sound->phase == PH_BUSY) {
        if (ms >= modem_sound_busy_ms(sound)) {
            modem_speaker_release(sound);
            sound->phase = PH_IDLE;
        } else if (dialing)
            sound->out_r = TONE_LEVEL * modem_busy_tone(sound);
    } else if (sound->phase == PH_RINGING) {
        if (mode != 0)
            sound->out_l = sound->out_r = TONE_LEVEL * modem_ringing_tone(sound);
    } else if (sound->phase == PH_HANDSHAKE && !sound->hs_off)
        modem_sound_handshake_sample(sound, mode, ms);
    sound->sample++;
}

static void
modem_sound_get_buffer(int32_t *buffer, uint16_t length, void *priv)
{
    modem_sound_t *sound = (modem_sound_t *) priv;
    if (!sound || !buffer || sound_sample_rate <= 0)
        return;
    sound->rate = sound_sample_rate;
    modem_sound_take_events(sound);
    if (sound->pair_gen && atomic_load(&modem_speaker_owner) != sound) {
        /* The rest of the handshake goes by its usual length. */
        pclog("Modem sound: the handshake is silent from now on, a softmodem took over\n");
        modem_sound_pair_end(sound);
    }
    const int mode = atomic_load(&sound->mode);
    const int level = atomic_load(&sound->level);
    static const double gains[4] = { 0.30, 0.30, 0.55, 0.85 };
    const double gain = mode ? SPEAKER_GAIN(gains[level]) : 0.0;
    for (uint16_t i = 0; i < length; i++) {
        modem_sound_sample(sound, mode);
        if (atomic_load(&modem_speaker_owner) != sound)
            continue;
        buffer[(i << 1)] += (int32_t) (sound->out_l * gain);
        buffer[(i << 1) + 1] += (int32_t) (sound->out_r * gain);
    }
}

modem_sound_t *
modem_sound_init(void)
{
    for (int i = 0; i < MODEM_SOUND_SLOTS; i++) {
        if (!modem_speakers[i]) {
            modem_speakers[i] = (modem_sound_t *) calloc(1, sizeof(modem_sound_t));
            if (!modem_speakers[i])
                return NULL;
            atomic_init(&modem_speakers[i]->write_index, 0);
            atomic_init(&modem_speakers[i]->read_index, 0);
            atomic_init(&modem_speakers[i]->mode, 1);
            atomic_init(&modem_speakers[i]->level, 2);
            atomic_init(&modem_speakers[i]->region, MODEM_SOUND_REGION_NORTH_AMERICA);
            atomic_init(&modem_speakers[i]->call_seq, 0);
            atomic_init(&modem_speakers[i]->carrier_seq, -1);
            atomic_init(&modem_speakers[i]->off, 0);
            atomic_init(&modem_speakers[i]->standard, MODEM_SOUND_STD_AUTO);
            modem_speakers[i]->noise_state = 0x4d4f4445u + (uint32_t) i;
        }
        if (!modem_speakers[i]->in_use) {
            modem_sound_t *sound = modem_speakers[i];
            sound->in_use = 1;
            sound->phase = PH_IDLE;
            sound->step_count = sound->step_index = 0;
            sound->dial_connect_after = 0;
            sound->pending_event = -1;
            sound->pending_arg = 0;
            atomic_store(&sound->read_index, atomic_load(&sound->write_index));
            if (sound->source == NULL)
                sound->source = sound_source_add_stream(I_NORMAL, modem_sound_get_buffer, sound);
            return sound;
        }
    }
    return NULL;
}

void
modem_sound_close(modem_sound_t *sound)
{
    if (sound) {
        modem_sound_event(sound, MODEM_SOUND_HANGUP, NULL, 0);
        sound->in_use = 0;
        sound_source_remove(sound->source);
        sound->source = NULL;
        /* The audio callback will not run again to take the hangup. */
        if (sound->pair_gen)
            v90m_pair_stop(sound->pair_gen);
        sound->pair_gen = 0;
        modem_speaker_release(sound);
        for (int i = 0; i < MODEM_SOUND_SLOTS; i++) {
            if (modem_speakers[i] && modem_speakers[i]->in_use)
                return;
        }
        v90m_pair_shutdown();
    }
}

static const modem_tone_profile_t *
modem_region_profile(int region)
{
    if (region < 0 || region >= MODEM_SOUND_REGION_COUNT)
        region = MODEM_SOUND_REGION_NORTH_AMERICA;
    return &modem_tone_profiles[region];
}

void
modem_line_tone_init(modem_line_tone_t *lt, int region, int rate)
{
    if (!lt)
        return;
    memset(lt, 0, sizeof(*lt));
    lt->region = (region >= 0 && region < MODEM_SOUND_REGION_COUNT) ? region : MODEM_SOUND_REGION_NORTH_AMERICA;
    lt->rate   = (rate > 0) ? rate : 8000;
    lt->state  = MODEM_LINE_TONE_SILENCE;
}

void
modem_line_tone_set_region(modem_line_tone_t *lt, int region)
{
    if (!lt)
        return;
    lt->region = (region >= 0 && region < MODEM_SOUND_REGION_COUNT) ? region : MODEM_SOUND_REGION_NORTH_AMERICA;
}

void
modem_line_tone_set_state(modem_line_tone_t *lt, int state)
{
    if (!lt)
        return;
    if (lt->state != state) {
        lt->state  = state;
        lt->sample = 0;
        lt->phase1 = 0.0;
        lt->phase2 = 0.0;
    }
}

int
modem_line_tone_ring_on(int region, uint32_t ms)
{
    return modem_cadence_on(modem_region_profile(region)->ring_cadence, ms);
}

uint32_t
modem_line_tone_ring_ms(int region)
{
    const modem_tone_profile_t *profile = modem_region_profile(region);
    if (MODEM_SOUND_RING_COUNT == 0)
        return 0;
    return profile->ring_wait_ms + (MODEM_SOUND_RING_COUNT - 1) * modem_cadence_ms(profile->ring_cadence);
}

/* Takes both pt-BR and POSIX's pt_BR.UTF-8, with or without a script in the middle. */
static int
modem_language_region(const char *language)
{
    const char *end = language + strcspn(language, ".@:");
    char        code[4] = { 0 };
    int         part    = 0;

    while (language < end) {
        size_t len     = strcspn(language, "-_.@:");
        int    country = part && (len == 2 || (len == 3 && isdigit((unsigned char) language[0])));

        /* No locale at all, as in "C" and "POSIX". */
        if (!part && len != 2 && len != 3)
            break;
        if (!part || country) {
            for (size_t i = 0; i < len; i++)
                code[i] = (char) (part ? toupper((unsigned char) language[i]) : tolower((unsigned char) language[i]));
            code[len] = '\0';
        }
        if (country)
            break;
        part++;
        language += len;
        if (language < end)
            language++;
    }
    if (!code[0])
        return MODEM_SOUND_REGION_NORTH_AMERICA;

    for (int i = 0; i < MODEM_SOUND_REGION_COUNT; i++) {
        if (modem_region_codes[i] && strstr(modem_region_codes[i], code))
            return i;
    }
    return MODEM_SOUND_REGION_EUROPE;
}

int
modem_sound_resolve_region(int region)
{
    char language[64] = { 0 };

    if (region == MODEM_SOUND_REGION_SYSTEM_LANGUAGE)
        plat_system_language(language, sizeof(language));
    else if (region == MODEM_SOUND_REGION_EMULATOR_LANGUAGE)
        plat_ui_language(language, sizeof(language));
    else
        return region;

    region = modem_language_region(language);
    pclog("Modem sound: tone region %d for language %s\n", region, language);
    return region;
}

int
modem_sound_region_law(int region)
{
    return modem_region_profile(region)->law;
}

int16_t
modem_line_tone_sample(modem_line_tone_t *lt)
{
    const modem_tone_profile_t *profile;
    double                      v = 0.0;
    uint32_t                    ms;
    uint32_t                    cycle;

    if (!lt || lt->rate <= 0 || lt->state == MODEM_LINE_TONE_SILENCE)
        return 0;

    profile = modem_region_profile(lt->region);
    ms      = (uint32_t) (((uint64_t) lt->sample * 1000ULL) / (uint64_t) lt->rate);

    switch (lt->state) {
        case MODEM_LINE_TONE_DIAL:
            if (lt->steady_dial || modem_cadence_on(profile->dial_cadence, ms)) {
                v = modem_oscillator(&lt->phase1, profile->dial_f1, lt->rate);
                if (profile->dial_f2)
                    v = 0.5 * v + 0.5 * modem_oscillator(&lt->phase2, profile->dial_f2, lt->rate);
            }
            break;

        case MODEM_LINE_TONE_RINGBACK:
            if (modem_cadence_on(profile->ring_cadence, ms)) {
                v = modem_oscillator(&lt->phase1, profile->ring_f1, lt->rate);
                if (profile->ring_f2)
                    v = 0.5 * v + 0.5 * modem_oscillator(&lt->phase2, profile->ring_f2, lt->rate);
            }
            break;

        case MODEM_LINE_TONE_BUSY:
            cycle = profile->busy_on_ms + profile->busy_off_ms;
            if (cycle > 0 && (ms % cycle) < profile->busy_on_ms) {
                v = modem_oscillator(&lt->phase1, profile->busy_f1, lt->rate);
                if (profile->busy_f2)
                    v = 0.5 * v + 0.5 * modem_oscillator(&lt->phase2, profile->busy_f2, lt->rate);
            }
            break;

        default:
            break;
    }

    lt->sample++;
    /* ~-10 dBm0 nominal PSTN call progress tone level on 16-bit G.711 scale. */
    return (int16_t) lrint(v * 7000.0);
}
