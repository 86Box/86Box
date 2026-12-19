/* SPDX-License-Identifier: GPL-2.0-or-later
 * Timing harness for the exact 6 s drive-2.wav event schedule. */
#include "physical_storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
static double seconds(void)
{
    LARGE_INTEGER t,f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart/f.QuadPart;
}
#else
#include <time.h>
static double seconds(void)
{
    struct timespec t;
    timespec_get(&t,TIME_UTC);
    return (double)t.tv_sec+1e-9*t.tv_nsec;
}
#endif
enum { RUNS=6, BLOCKS=300, FRAMES=960 };
static double times[RUNS*BLOCKS];
static float pcm[FRAMES*BLOCKS];
static int compare(const void *p, const void *q)
{
    double a=*(const double*)p,b=*(const double*)q;
    return (a>b)-(a<b);
}
int main(int argc, char **argv)
{
    for (unsigned f=0; f<2; ++f) {
        ps_config cfg;
        ps_defaults(&cfg,PS_HDD,48000);
        cfg.fidelity=f;
        ps_drive *d=ps_create(&cfg);
        if (!d) return 1;
        double total=0;
        unsigned late=0;
        for (int run=0; run<RUNS; ++run) {
            ps_reset(d);
            for (int b=0;b<BLOCKS;++b) {
                double begin=seconds();
                for(int j=0;j<20;++j) {
                    int t=b*20+j;
                    int gate=t>=3800 && t<4700 ? PS_WRITE : PS_READ;
                    ps_access(d,t>=2000 && t<4800 ? .86 : .10,gate,1);
                    ps_state s;
                    ps_get_state(d,&s);
                    if (t==3300 || t==3600) {
                        ps_command cmd={s.target_rpm,s.radius,gate,t==3300?PS_FAULT_TRACKING:0};
                        ps_command_set(d,&cmd);
                    }
                    ps_render(d,pcm+t*48,48);
                }
                double elapsed=seconds()-begin;
                times[run*BLOCKS+b]=elapsed;
                total+=elapsed;
                if (elapsed>.020) ++late;
            }
        }
        ps_destroy(d);
        qsort(times,RUNS*BLOCKS,sizeof(*times),compare);
        printf("%s: %.3f s per 6 s (%.1fx), mean %.3f ms, p99 %.3f ms, max %.3f ms, late %u/%d\n",
            f?"Detailed":"Real time",total/RUNS,6*RUNS/total,1000*total/(BLOCKS*RUNS),
            1000*times[RUNS*BLOCKS*99/100],1000*times[RUNS*BLOCKS-1],late,RUNS*BLOCKS);
        if (!f && argc>1) {
            FILE *wav=fopen(argv[1],"rb");
            if (!wav || fseek(wav,44,SEEK_SET)) return 1;
            for (int i=0;i<FRAMES*BLOCKS;++i) {
                int a=fgetc(wav),b=fgetc(wav);
                if (a<0 || b<0 || (uint16_t)(int)(pcm[i]*32767.0)!=(uint16_t)(a+b*256)) {
                    fprintf(stderr,"Mismatch at %d\n",i);
                    return 1;
                }
            }
            if (fgetc(wav)!=EOF) return 1;
            fclose(wav);
            puts("288000 samples match drive-2.wav exactly");
        }
    }
    return 0;
}
