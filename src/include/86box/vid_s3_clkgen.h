/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The clock synthesizers in the S3 Trio and ViRGE families.
 *
 *          The PLLs run on the values that were last loaded into them, not on what SR10-SR13 hold. See section 9
 *          and the descriptions of SR10-SR17 in the Trio32/Trio64, Trio64V+ and ViRGE data books.
 */
#ifndef VIDEO_S3_CLKGEN_H
#define VIDEO_S3_CLKGEN_H

typedef struct s3_clkgen_t {
    double   dclk;         /* Hz, as loaded */
    double   mclk;         /* Hz, as loaded */
    double   dclk_pending; /* loaded with SR15 bit 5, takes effect once 3C2h selects SR12/SR13; 0 = none */
    double   count;        /* clock test counter, up to count_tsc */
    uint64_t count_tsc;
} s3_clkgen_t;

#define S3_DCLK_25    25175000.0
#define S3_DCLK_28    28322000.0
#define S3_MCLK_PWRON 45000000.0

/* The clock test counter runs while SR14 bit 2 = 1, on DCLK (bit 3 = 0) or MCLK (bit 3 = 1), and is held at 0 by
   bit 4. Bits 0 and 1 power the DCLK and the MCLK PLL down. Call this before any of that changes. */
static inline void
s3_clkgen_count(s3_clkgen_t *clkgen, const uint8_t *seqregs)
{
    const uint8_t sr14 = seqregs[0x14];

    if ((sr14 & 0x04) && !(sr14 & ((sr14 & 0x08) ? 0x02 : 0x01)))
        clkgen->count += (double) (tsc - clkgen->count_tsc) * ((sr14 & 0x08) ? clkgen->mclk : clkgen->dclk) / cpuclock;
    if (sr14 & 0x10)
        clkgen->count = 0.0;
    clkgen->count_tsc = tsc;
}

/* SR16 (high byte) and SR17 (low byte). */
static inline uint8_t
s3_clkgen_count_read(s3_clkgen_t *clkgen, const uint8_t *seqregs, int index)
{
    s3_clkgen_count(clkgen, seqregs);

    return (uint8_t) ((uint64_t) clkgen->count >> ((index == 0x16) ? 8 : 0));
}

/* Load the PLLs as SR15 asks for: bit 0 loads MCLK, bit 1 loads DCLK and bit 5 loads both. clk_sel is 3C2h
   bits 3-2, and dclk and mclk are what SR10-SR13 give. fixed_always: the 25.175 and 28.322 MHz clocks have
   their own registers and do not need SR15 bit 1. */
static inline void
s3_clkgen_load(s3_clkgen_t *clkgen, const uint8_t *seqregs, int clk_sel, double dclk, double mclk, int fixed_always)
{
    const uint8_t sr15 = seqregs[0x15];

    s3_clkgen_count(clkgen, seqregs);

    if (sr15 & 0x21)
        clkgen->mclk = mclk;

    if (clk_sel < 2) {
        if (fixed_always || (sr15 & 0x22))
            clkgen->dclk = clk_sel ? S3_DCLK_28 : S3_DCLK_25;
        if (sr15 & 0x20)
            clkgen->dclk_pending = dclk;
    } else {
        if (sr15 & 0x22)
            clkgen->dclk = dclk;
        else if (clkgen->dclk_pending > 0.0)
            clkgen->dclk = clkgen->dclk_pending;
        clkgen->dclk_pending = 0.0;
    }
}

/* 3C2h bits 3-2 = 00b or 01b put the values for 25.175 or 28.322 MHz in SR12 and SR13. The books do not list the
   values; these are the ones the S3 BIOSes program. */
static inline void
s3_clkgen_fixed_values(uint8_t *seqregs, int clk_sel)
{
    if (clk_sel < 2) {
        seqregs[0x12] = clk_sel ? 0x49 : 0x61;
        seqregs[0x13] = clk_sel ? 0x55 : 0x28;
    }
}

/* Power-on: DCLK 25.175 MHz and MCLK 45 MHz. The books give the frequency that SR10 and SR11 start with but not
   the values, so these are ones that give 45 MHz. */
static inline void
s3_clkgen_init(s3_clkgen_t *clkgen, uint8_t *seqregs)
{
    clkgen->dclk         = S3_DCLK_25;
    clkgen->mclk         = S3_MCLK_PWRON;
    clkgen->dclk_pending = 0.0;
    clkgen->count        = 0.0;
    seqregs[0x10]        = 0x45;
    seqregs[0x11]        = 0x56;
}

#endif /*VIDEO_S3_CLKGEN_H*/
