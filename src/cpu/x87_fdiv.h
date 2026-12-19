#ifndef EMU_X87_FDIV_H
#define EMU_X87_FDIV_H

/* The first ten fraction bits must be 1, 4, 7, A or D (hex)
   followed by six ones. Ignore the sign, exponent and integer bit. */
static __inline int
x87_p5_divisor(unsigned bits)
{
    return (bits & 63) == 63 && (0x2492u & (1u << ((bits >> 6) & 15)));
}

extFloat80_t x87_p5_div(extFloat80_t a, extFloat80_t b, struct softfloat_status_t *status);

#endif
