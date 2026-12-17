/* Host side of the SVGA core test and benchmark; see vid_svga_core_stubs.c. */
#ifndef VID_SVGA_CORE_STUBS_H
#define VID_SVGA_CORE_STUBS_H

/* The default 15/16bpp colour conversion. */
extern uint32_t svga_conv_16to32(struct svga_t *svga, uint16_t color, uint8_t bpp);

/* Calls the memory functions make to the card and to the XGA, in order. */
enum { CALL_VEN_WRITE = 1, CALL_XGA_WRITE, CALL_XGA_READ };

typedef struct call_t {
    uint32_t kind;
    uint32_t addr;
    uint32_t val;
} call_t;

#define MAX_CALLS 64

typedef struct call_log_t {
    int    n;
    call_t calls[MAX_CALLS];
} call_log_t;

extern call_log_t *call_log; /* NULL: calls are not recorded */

extern void log_call(uint32_t kind, uint32_t addr, uint32_t val);

/* xorshift64*: small, fast and the same on every host. */
static inline uint64_t
rng_next(uint64_t *state)
{
    uint64_t x = *state;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545f4914f6cdd1dULL;
}

static inline uint32_t
rng_below(uint64_t *state, uint32_t n)
{
    return (uint32_t) (((rng_next(state) >> 32) * n) >> 32);
}

/* Fills the colour tables and fonts the renderers read. */
extern void stubs_init(uint64_t seed);

#endif /*VID_SVGA_CORE_STUBS_H*/
