/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_bearing.h"
#include <math.h>
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"failed at %d: %s\n",__LINE__,#x); return 1; } } while (0)

int main(void)
{
    const char *names[]={"seagate-st3120a","seagate-st225","seagate-st506"};
    for(unsigned n=0;n<3;n++) {
        ps_config c;
        CHECK(ps_profile_config(&c,names[n],48000));
        ps_state s={0};
        ps_bearing b,slow,replay;
        ps_bearing_init(&b,&c);
        ps_bearing_init(&slow,&c);
        ps_bearing_init(&replay,&c);
        for(unsigned j=0;j<1000;j++) CHECK(ps_bearing_surface(&b,&c,&s)==0);
        double energy=0;
        /* Two traversals at a 2:1 speed ratio. Equal distances touch
         * the same surface even across shaft and cage phase wraps. */
        for(unsigned i=1;i<=24000;i++){
            s.rpm=48000.*60/2048;
            s.phase=(i%2048)/2048.;
            s.cage_turn=fmod(i*slow.cage_ratio/2048,1);
            ps_bearing_surface(&slow,&c,&s);
            if(i%2)continue;
            s.rpm*=2;
            double y=ps_bearing_surface(&b,&c,&s);
            CHECK(y==ps_bearing_surface(&replay,&c,&s));
            CHECK(fabs(b.roughness-slow.roughness)<1e-8);
            energy+=y*y;
        }
        CHECK(isfinite(energy)&&energy>1e-8);
        s.rpm=0;
        for(unsigned j=0;j<12000;j++)ps_bearing_surface(&b,&c,&s);
        CHECK(ps_bearing_surface(&b,&c,&s)==0);
    }
    return 0;
}
