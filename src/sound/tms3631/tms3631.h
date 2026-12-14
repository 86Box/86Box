/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * 86Box    Texas Instruments TMS3631 tone generator.
 */
#ifndef TMS3631_H
#define TMS3631_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TMS3631_REFERENCE_CLOCK_HZ UINT32_C(1999360)

enum {
    TMS3631_CHANNELS = 8,
    TMS3631_TAPS     = 4,
    TMS3631_KEYS     = 49,
    TMS3631_KEY_OFF  = 0
};

typedef enum {
    TMS3631_RI104,
    TMS3631_RI105
} tms3631_variant;

typedef enum {
    TMS3631_TAP_A,
    TMS3631_TAP_B,
    TMS3631_TAP_C,
    TMS3631_TAP_D
} tms3631_tap;

/* Caller-owned state. Initialize it before use and access it through the API. */
typedef struct {
    uint32_t        phase[12];
    uint32_t        clock_hz;
    tms3631_variant variant;
    uint8_t         keys[TMS3631_CHANNELS];
    uint8_t         write_count;
    bool            wclk;
    bool            write_pending;
    bool            running;
} tms3631;

/* Each mask uses bit 0 for tap A through bit 3 for tap D. */
typedef struct {
    uint8_t active;
    uint8_t high;
} tms3631_output;

/* Returns false for an unknown variant or a zero clock. */
bool tms3631_init(tms3631 *chip, tms3631_variant variant, uint32_t clock_hz);
void tms3631_reset(tms3631 *chip);

/* Pins are logical levels. DATA uses the low six bits. A full WCLK pulse
 * under CE high captures DATA on the falling edge. A ninth pulse is SYNC.
 * Call advance separately to model elapsed time between pin changes. */
void tms3631_set_pins(tms3631 *chip, bool ce, bool wclk, uint8_t data);

/* Write count keys sequentially from CH1, ending with CE and WCLK low.
 * SYNC requires all eight keys. Invalid counts leave the chip untouched. */
bool tms3631_write_channels(tms3631 *chip, const uint8_t *keys, size_t count,
                            bool sync);

/* K1..K49 use zero-based indices 0..48. Invalid indices encode as key off.
 * Decoding returns -1 for key off, reserved codes, and values above 0x3f. */
uint8_t tms3631_encode_key(unsigned key_index);
int     tms3631_decode_key(uint8_t data);

void tms3631_advance(tms3631 *chip, uint64_t clock_ticks);

/* Channels use datasheet numbering 1..8. CH1 exposes D on RI104 and C
 * on RI105. Read returns both masks clear for a silent or invalid channel. */
tms3631_output tms3631_read(const tms3631 *chip, unsigned channel);

/* Pitch in Hz for a key code and an available tap, independent of SYNC.
 * Returns zero for a silent key, invalid channel, or unavailable tap. */
double tms3631_frequency(const tms3631 *chip, unsigned channel,
                         uint8_t data, tms3631_tap tap);

#ifdef __cplusplus
}
#endif

#endif
