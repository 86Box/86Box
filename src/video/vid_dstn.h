/* 86Box dual-scan passive colour LCD. No dependency on SVGA or the renderer. */
#ifndef VIDEO_DSTN_H
#define VIDEO_DSTN_H

#include <stdint.h>

typedef struct dstn_t dstn_t;

/* A shift clock transfers eight RGB subpixels per half, MSB first. */
typedef struct dstn_clock_t {
    uint8_t ud;
    uint8_t ld;
} dstn_clock_t;

/* One LP event. The shift register is valid only during the callback.
   FLM is asserted on row zero. WF is the AC inversion phase. */
typedef void (*dstn_latch_t)(void *priv, unsigned row, int flm, int wf,
                             const dstn_clock_t *data, unsigned clocks);

typedef struct dstn_profile_t {
    unsigned scan_hz;
    double   column_rc_us;
    double   row_coupling;
    double   rise_ms; /* 10% to 90% of the linear light excursion. */
    double   fall_ms; /* 90% to 10%. */
    double   contrast;
} dstn_profile_t;

extern const dstn_profile_t dstn_380d_profile;

/* Width must be a multiple of eight, height even. A reset starts dark. */
dstn_t *dstn_create(unsigned width, unsigned height, const dstn_profile_t *profile);
void    dstn_reset(dstn_t *panel);
void    dstn_destroy(dstn_t *panel);

/* Set both controls between renders. Range 0..100, neutral at 50.
   Brightness changes the backlight. Contrast trims the next field's rails. */
void dstn_set_controls(dstn_t *panel, int brightness, int contrast);

/* Hold the incoming 0xAARRGGBB image for elapsed_us of guest time and
   replace it in place with the visible state. The trace hook is optional. */
void dstn_render(dstn_t *panel, uint32_t *const *lines, unsigned elapsed_us,
                 dstn_latch_t trace, void *priv);

#endif
