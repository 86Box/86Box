/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          SoftFloat x87 FPU state structure without pulling in
 *          softfloat_types.h (whose float16_t/float32_t/float64_t typedefs
 *          collide with ARM64 <arm_neon.h>).
 */
#ifndef EMU_X87_SF_STATE_H
#define EMU_X87_SF_STATE_H

#include <stdint.h>

#ifndef _SOFTFLOAT_EXTFLOAT80M_DEFINED
#define _SOFTFLOAT_EXTFLOAT80M_DEFINED
struct extFloat80M {
    uint64_t signif;
    uint16_t signExp;
};

typedef struct extFloat80M extFloat80_t, floatx80;
#endif

typedef struct {
    uint16_t      cwd;
    uint16_t      swd;
    uint16_t      tag;
    uint16_t      foo;
    uint32_t      fip;
    uint32_t      fdp;
    uint16_t      fcs;
    uint16_t      fds;
    floatx80      st_space[8];
    unsigned char tos;
    unsigned char align1;
    unsigned char align2;
    unsigned char align3;
} fpu_state_t;

#endif /*EMU_X87_SF_STATE_H*/
