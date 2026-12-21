/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and IBM PC systems and compatibles.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Modem speaker audio emulation interface.
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *          Xeon3D (original creator)
 *
 *          Copyright 2026 Xeon3D.
 *          Copyright 2025-2026 Jasmine Iwanek.
 */
#ifndef EMU_MODEM_SOUND_H
#define EMU_MODEM_SOUND_H

#define MODEM_SOUND_DIAL_CONNECT_AFTER (1 << 9)
/* Outgoing ringback cycles; 0 skips ringback. Incoming rings use S0. */
#ifndef MODEM_SOUND_RING_COUNT
#    define MODEM_SOUND_RING_COUNT 1
#endif
#if MODEM_SOUND_RING_COUNT < 0 || MODEM_SOUND_RING_COUNT > 1000
#    error "MODEM_SOUND_RING_COUNT must be between 0 and 1000"
#endif
#define MODEM_SOUND_DIAL_ARG(s6, s8, s11, pulse, detect) \
    (((s8) & 0xff) | (((pulse) & 1) << 8) | (((s6) & 0xff) << 10) \
     | (((s11) & 0xff) << 18) | (((detect) & 1) << 26))

/* MODEM_SOUND_ANSWER argument: bit 0 is set on the modem that answers the call,
   bit 1 makes a V.92 handshake use Quick Connect, bits 8 and up carry the DTE speed
   divided by 100 (used to pick the standard). */
#define MODEM_SOUND_ANSWER_ANSWERER    (1 << 0)
#define MODEM_SOUND_ANSWER_QUICK       (1 << 1)
#define MODEM_SOUND_ANSWER_ARG(answerer, quick, baud) \
    (((answerer) ? MODEM_SOUND_ANSWER_ANSWERER : 0) | ((quick) ? MODEM_SOUND_ANSWER_QUICK : 0) \
     | ((int) ((baud) / 100) << 8))

typedef struct modem_sound_t modem_sound_t;

/* The values are saved in configuration files. */
enum {
    MODEM_SOUND_REGION_SYSTEM_LANGUAGE   = -2,
    MODEM_SOUND_REGION_EMULATOR_LANGUAGE = -1,
    MODEM_SOUND_REGION_NORTH_AMERICA     = 0,
    MODEM_SOUND_REGION_UK,
    MODEM_SOUND_REGION_EUROPE,
    MODEM_SOUND_REGION_JAPAN,
    MODEM_SOUND_REGION_FRANCE,
    MODEM_SOUND_REGION_LATIN_AMERICA,
    MODEM_SOUND_REGION_RUSSIA,
    MODEM_SOUND_REGION_CHINA,
    MODEM_SOUND_REGION_KOREA,
    MODEM_SOUND_REGION_HONG_KONG,
    MODEM_SOUND_REGION_AUSTRALIA,
    MODEM_SOUND_REGION_NEW_ZEALAND,
    MODEM_SOUND_REGION_SOUTHERN_AFRICA,
    MODEM_SOUND_REGION_ITALY,
    MODEM_SOUND_REGION_GREECE,
    MODEM_SOUND_REGION_CZECH,
    MODEM_SOUND_REGION_COUNT
};

/* device_config_selection_t entries for the region, shared by every modem. */
#define MODEM_SOUND_REGION_SELECTION \
    { .description = "Automatic (system language)",   .value = MODEM_SOUND_REGION_SYSTEM_LANGUAGE },   \
    { .description = "Automatic (emulator language)", .value = MODEM_SOUND_REGION_EMULATOR_LANGUAGE }, \
    { .description = "North America",               .value = MODEM_SOUND_REGION_NORTH_AMERICA },   \
    { .description = "United Kingdom",              .value = MODEM_SOUND_REGION_UK },              \
    { .description = "Continental Europe",          .value = MODEM_SOUND_REGION_EUROPE },          \
    { .description = "Nordic / Latin America",      .value = MODEM_SOUND_REGION_LATIN_AMERICA },   \
    { .description = "France / francophone Africa", .value = MODEM_SOUND_REGION_FRANCE },          \
    { .description = "Italy",                       .value = MODEM_SOUND_REGION_ITALY },           \
    { .description = "Greece / former Yugoslavia",  .value = MODEM_SOUND_REGION_GREECE },          \
    { .description = "Czech Republic / Slovakia",   .value = MODEM_SOUND_REGION_CZECH },           \
    { .description = "Russia / CIS",                .value = MODEM_SOUND_REGION_RUSSIA },          \
    { .description = "China",                       .value = MODEM_SOUND_REGION_CHINA },           \
    { .description = "Hong Kong",                   .value = MODEM_SOUND_REGION_HONG_KONG },       \
    { .description = "Japan",                       .value = MODEM_SOUND_REGION_JAPAN },           \
    { .description = "Korea",                       .value = MODEM_SOUND_REGION_KOREA },           \
    { .description = "Australia / Southeast Asia",  .value = MODEM_SOUND_REGION_AUSTRALIA },       \
    { .description = "New Zealand / Pacific",       .value = MODEM_SOUND_REGION_NEW_ZEALAND },     \
    { .description = "Southern Africa / India",     .value = MODEM_SOUND_REGION_SOUTHERN_AFRICA }

enum {
    MODEM_SOUND_HANGUP = 0,
    MODEM_SOUND_DIAL,
    MODEM_SOUND_ANSWER,
    MODEM_SOUND_CONNECT,
    MODEM_SOUND_BUSY,
    MODEM_SOUND_RINGING
};

/* Handshake setting. The values are saved in configuration files (0 was a short imitation). */
enum {
    MODEM_SOUND_HANDSHAKE_FULL = 1,
    MODEM_SOUND_HANDSHAKE_OFF  = 2 /* silent, and the call connects without the delay */
};

/* Modulation standard of the handshake. */
enum {
    MODEM_SOUND_STD_AUTO = 0, /* chosen from the DTE speed */
    MODEM_SOUND_STD_V21,
    MODEM_SOUND_STD_V22,
    MODEM_SOUND_STD_V22BIS,
    MODEM_SOUND_STD_V32,
    MODEM_SOUND_STD_V32BIS,
    MODEM_SOUND_STD_V34,
    MODEM_SOUND_STD_K56FLEX, /* 1996-97 */
    MODEM_SOUND_STD_X2,      /* 1997 */
    MODEM_SOUND_STD_V90,     /* 1998 */
    MODEM_SOUND_STD_V92,     /* 2000 */
    MODEM_SOUND_STD_COUNT
};

/* Modulation selected with +MS. Rates are in bit/s, 0 for no limit. */
typedef struct modem_sound_modulation_t {
    int      standard; /* MODEM_SOUND_STD_*, except for AUTO */
    int      automode; /* may fall back to a lower standard to stay within the limits */
    uint32_t min_tx;
    uint32_t max_tx;
    uint32_t min_rx;
    uint32_t max_rx;
} modem_sound_modulation_t;

modem_sound_t *modem_sound_init(void);
void modem_sound_close(modem_sound_t *sound);
void modem_sound_event(modem_sound_t *sound, int type, const char *number, int arg);
void modem_sound_speaker(modem_sound_t *sound, int mode, int level);
void modem_sound_set_region(modem_sound_t *sound, int region);
/* handshake is MODEM_SOUND_HANDSHAKE_*; standard is MODEM_SOUND_STD_*. */
void modem_sound_set_handshake(modem_sound_t *sound, int handshake, int standard);
int modem_sound_has_handshake(modem_sound_t *sound);
/* Override the configured standard, until called with NULL. Returns 0 and changes nothing if
   no connection is possible within the limits. */
int modem_sound_set_modulation(modem_sound_t *sound, const modem_sound_modulation_t *modulation);
/* Modulation standard in use, MODEM_SOUND_STD_* except for AUTO. */
int modem_sound_standard(modem_sound_t *sound, uint32_t baud);
uint32_t modem_sound_dial_ms(const char *number, int s6, int s8, int s11, int pulse, int detect);
uint32_t modem_sound_ring_ms(modem_sound_t *sound);
/* Length of the busy tone, in whole cycles. */
uint32_t modem_sound_busy_ms(modem_sound_t *sound);
/* Speed at which the modulation standard in use connects. */
uint32_t modem_sound_line_rate(modem_sound_t *sound, uint32_t baud);
/* The same for the data sent by the guest. */
uint32_t modem_sound_line_tx_rate(modem_sound_t *sound, uint32_t baud);
/* The handshake of the call last answered has reached its data phase: time for CONNECT. */
int modem_sound_carrier(modem_sound_t *sound);
/* How long after the answer to connect without modem_sound_carrier(), should the audio have
   stalled. 0 when the handshake is off. */
uint32_t modem_sound_handshake_for(modem_sound_t *sound, uint32_t baud, int quick);
/* A softmodem starts (1) or is done (0) making noise. Its audio comes from the guest, so it
   takes the speaker and the DSP time from any other modem, which goes on in silence. */
void modem_sound_softmodem(int active);

/* Reusable regional PSTN line tone generator (shared with AC'97 softmodem). */
enum {
    MODEM_LINE_TONE_SILENCE = 0,
    MODEM_LINE_TONE_DIAL,
    MODEM_LINE_TONE_RINGBACK,
    MODEM_LINE_TONE_BUSY
};

typedef struct modem_line_tone_t {
    int      region;
    int      state;
    int      rate;
    int      steady_dial; /* play the region's dial tone without its interruptions */
    uint32_t sample;
    double   phase1;
    double   phase2;
} modem_line_tone_t;

void     modem_line_tone_init(modem_line_tone_t *lt, int region, int rate);
void     modem_line_tone_set_region(modem_line_tone_t *lt, int region);
void     modem_line_tone_set_state(modem_line_tone_t *lt, int state);
int16_t  modem_line_tone_sample(modem_line_tone_t *lt);
int      modem_line_tone_ring_on(int region, uint32_t ms);
uint32_t modem_line_tone_ring_ms(int region);
/* G.711 law of the region's digital network, as V90M_LAW_*. */
int      modem_sound_region_law(int region);
/* Turns a configured region into an actual one, looking up the language for the automatic settings. */
int      modem_sound_resolve_region(int region);

#endif /*EMU_MODEM_SOUND_H*/
