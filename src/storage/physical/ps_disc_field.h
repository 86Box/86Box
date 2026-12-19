/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_DISC_FIELD_H
#define PS_DISC_FIELD_H
#include <stdint.h>
#include <math.h>

/* Evaluate the same piece of substrate on every revolution. Work is
 * bounded by two adjacent rings per scale, independent of track count.
 * A hash supplies stationary spatial knots, never sample-time noise. */
typedef struct ps_relief {
    double height, wander;
} ps_relief;

static inline uint32_t disc_knot(uint32_t seed,unsigned i)
{
    uint32_t v=seed+i*UINT32_C(0x9e3779b9);
    v=(v^(v>>16))*UINT32_C(0x7feb352d);
    v=(v^(v>>15))*UINT32_C(0x846ca68b);
    return v^(v>>16);
}

static inline ps_relief disc_ring(uint32_t key,unsigned ring,double phase,
                                 double spacing,double angular_step)
{
    /* Radial knots at 2 mm. Round to an integral number of tangential
     * knots so that the value and first derivative join at index. */
    unsigned n=(unsigned)(12.566370614359172*ring/spacing+.5);
    if(n<4) n=4;
    const double step=fabs(angular_step)*n;
    if(step>=.83) return (ps_relief){0,0};
    double x=phase*n+.5;
    unsigned center=(unsigned)x;
    double f=x-center;
    unsigned i=center ? center-1 : n-1;
    /* Quadratic B-spline of first differences. Differencing rejects
     * DC and long-wave tilt, already handled by eccentricity and warp.
     * Taper the unresolved band before the angular sampling limit. */
    double a=.5*(1-f)*(1-f), c=.5*f*f, b=1-a-c;
    const double w[4]={-a,a-b,b-c,c};
    double fade=step<=.43 ? 1 : (.83-step)*2.5;
    double z=0,r=0;
    key^=ring*UINT32_C(0x85ebca6b);
    for(unsigned j=0;j<4;j++) {
        uint32_t bits=disc_knot(key,i);
        z+=w[j]*(bits&65535u);
        r+=w[j]*(bits>>16);
        if(++i==n) i=0;
    }
    return (ps_relief){z*(fade/32768),r*(fade/32768)};
}

static inline ps_relief disc_band(uint32_t key,double radius,double phase,
                                 double spacing,double angular_step)
{
    double x=radius*.5;
    unsigned ring=(unsigned)x;
    double t=x-ring;
    t=t*t*(3-2*t);
    const ps_relief a=disc_ring(key,ring,phase,spacing,angular_step);
    const ps_relief b=disc_ring(key,ring+1,phase,spacing,angular_step);
    return (ps_relief){a.height+t*(b.height-a.height),
                       a.wander+t*(b.wander-a.wander)};
}

static inline ps_relief disc_relief(uint32_t seed,double radius,double phase,
                                    double angular_step,double pitch)
{
    /* Estimated substrate waviness and lateral mastering error.
     * Radius and spacing in mm, displacement and pitch in micrometres.
     * The fine component rolls off with increasing spatial frequency. */
    const ps_relief broad=disc_band(seed,radius,phase,1.96,angular_step);
    const ps_relief fine=disc_band(seed^UINT32_C(0x92ad37bf),radius,phase,.83,angular_step);
    return (ps_relief){.052*broad.height+.008*fine.height,
                       pitch*(.014*broad.wander+.0025*fine.wander)};
}
#endif
