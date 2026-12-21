/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_storage.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"failed at %d: %s\n",__LINE__,#x); return 1; } } while (0)
/* Integrate bands over half a second using Goertzel bins.
 * The harness uses 48 kHz mono. */
static double band_energy(const float *pcm, int blocks, int lo, int hi)
{
    double sum=0;
    const int size=24000/blocks;
    for (int hz=lo; hz<hi; hz+=2*blocks) {
        double w=2*cos(6.283185307179586*hz/48000);
        for (int b=0;b<blocks;b++) {
            double a=0, z=0;
            for (int i=0;i<size;i++) {
                double next=pcm[b*size+i]+w*a-z;
                z=a; a=next;
            }
            sum+=a*a+z*z-w*a*z;
        }
    }
    return sum*(2./size);
}

/* Compare step harmonics over equal spans of travel. Integer-period
 * windows separate adjacent orders of the STEP pulse train. */
static double step_order(const float *pcm, int period, int cycles, int order)
{
    double x=0, y=0;
    for (int n=0;n<period*cycles;n++) {
        const double phase=6.283185307179586*order*n/period;
        x+=pcm[n]*cos(phase);
        y+=pcm[n]*sin(phase);
    }
    return x*x+y*y;
}

int main(void)
{
    ps_config c;
    /* Phoenix PB300SX long sweep, 12 ms per step. With no spindle
     * running, the support response must come from carriage motion.
     * Bound its energy relative to guide texture, independent of gain. */
    for (unsigned mode=PS_REALTIME;mode<=PS_DETAILED;mode++) {
        for (int large=0;large<=1;large++) {
            static float sweep[24000];
            CHECK(ps_profile_config(&c,large ? "epson-sd700" : "epson-sd800",48000));
            c.fidelity=mode;
            ps_drive *d=ps_create(&c);
            CHECK(d && ps_floppy_pulses(d,50,12000));
            ps_render(d,sweep,24000);
            double support=band_energy(sweep,1,240,262);
            double texture=band_energy(sweep,1,2000,6000);
            CHECK(support>.10*texture && support<2*texture);
            ps_render(d,NULL,24000);
            ps_render(d,sweep,24000);
            for (int i=0;i<24000;i++) CHECK(fabs(sweep[i])<1e-5);
            ps_destroy(d);
            /* A case is independent of the drive. The recorded PB seeks
             * have a strong STEP fundamental, which must decay at rest. */
            d=ps_create(&c);
            CHECK(d && !ps_set_case(d,"unknown") && ps_set_case(d,"pb300sx"));
            CHECK(ps_floppy_pulses(d,50,12000));
            ps_render(d,sweep,24000);
            CHECK(!ps_set_case(d,"bench"));
            const double bass=band_energy(sweep,1,72,96);
            const double upper=band_energy(sweep,1,120,6000);
            /* Keep the 83 Hz POST character without letting panel motion
             * bury the guide. Power ratio bounds are about 1–5 dB for
             * the small carrier and 8–12 dB for the large carrier. */
            CHECK(bass>upper*(large ? 6 : 1.25) && bass<upper*(large ? 16 : 3.2));
            if (large) {
                double start=step_order(sweep+4*576,576,6,6);
                double end=step_order(sweep+34*576,576,6,6);
                CHECK(start>3*end);
            }
            ps_reset(d);
            static float again[24000];
            CHECK(ps_floppy_pulses(d,50,12000));
            ps_render(d,again,24000);
            CHECK(!memcmp(again,sweep,sizeof(sweep)));
            ps_render(d,NULL,24000);
            ps_render(d,sweep,24000);
            for (int i=0;i<24000;i++) CHECK(fabs(sweep[i])<1e-5);
            ps_destroy(d);
        }
    }
    /* With no case and no spinning disk, the balance between orders
     * must still change with position, even on a continuous fast seek.
     * Compare power ratios so a gain envelope alone cannot pass. */
    static const struct {
        const char *name;
        int tracks, period, falling, rising;
    } sweep_cases[] = {
        { "epson-sd800",79,147,3,1 }, { "epson-sd700",79,147,7,1 },
        { "alps-df354",79,246,4,1 }, { "panasonic-ju475",39,294,1,2 }
    };
    for (unsigned mode=PS_REALTIME;mode<=PS_DETAILED;mode++) {
        for (unsigned j=0;j<sizeof(sweep_cases)/sizeof(*sweep_cases);j++) {
            static float sweep[24000];
            const int count=sweep_cases[j].tracks, period=sweep_cases[j].period;
            const int a=sweep_cases[j].falling, b=sweep_cases[j].rising;
            CHECK(ps_profile_config(&c,sweep_cases[j].name,48000));
            c.fidelity=mode;
            ps_drive *d=ps_create(&c);
            CHECK(d && ps_floppy_pulses(d,count,period*1e6/48000));
            ps_render(d,sweep,24000);
            const float *first=sweep+4*period, *last=sweep+(count-13)*period;
            double outer=step_order(first,period,10,a)*step_order(last,period,10,b);
            double inner=step_order(last,period,10,a)*step_order(first,period,10,b);
            printf("%s mode %u order change %.2f dB\n",sweep_cases[j].name,mode,10*log10(outer/inner));
            CHECK(outer>2*inner && inner>0);
            ps_destroy(d);
        }
    }
    /* A continuous train split across API calls must be sample identical.
     * A guide that rests between bursts must release again, even if the
     * motion continues in the same direction with the spindle stopped. */
    for (unsigned mode=PS_REALTIME;mode<=PS_DETAILED;mode++) {
        for (unsigned j=0;j<sizeof(sweep_cases)/sizeof(*sweep_cases);j++) {
            CHECK(ps_profile_config(&c,sweep_cases[j].name,48000));
            c.fidelity=mode;
            ps_drive *d=ps_create(&c);
            float continuous[8*576], split[8*576];
            CHECK(d && ps_floppy_pulses(d,8,12000));
            ps_render(d,continuous,8*576);
            ps_reset(d);
            for (int i=0;i<2;i++) {
                CHECK(ps_floppy_pulses(d,4,12000));
                ps_render(d,split+4*576*i,4*576);
            }
            CHECK(!memcmp(continuous,split,sizeof(split)));
            double peak[4]={0};
            for (int i=0;i<4;i++) {
                ps_render(d,NULL,7200);
                CHECK(ps_floppy_pulses(d,i<2 ? 4 : -4,12000));
                ps_render(d,split,4*576);
                for (int n=0;n<480;n++)
                    peak[i]=fmax(peak[i],fabs(split[n]));
            }
            double cruising=0;
            for (int i=4;i<8;i++) {
                double top=0;
                for (int n=0;n<480;n++) top=fmax(top,fabs(continuous[i*576+n]));
                cruising+=top*.25;
            }
            CHECK(peak[0]+peak[1]>2*cruising && peak[2]+peak[3]>2*cruising);
            ps_destroy(d);
        }
    }
    /* A commutation changes the voltage immediately, not the current.
     * Single-step, drive at the measured acoustic cadence, and exercise
     * both timer variants. Releasing STEP must not release seek power. */
    for (unsigned mode=PS_REALTIME;mode<=PS_DETAILED;mode++) {
        for (unsigned j=0;j<sizeof(sweep_cases)/sizeof(*sweep_cases);j++) {
            CHECK(ps_profile_config(&c,sweep_cases[j].name,48000));
            c.fidelity=mode;
            const int small=c.kind==PS_FLOPPY_35;
            ps_drive *d=ps_create(&c);
            ps_floppy_state first, run, next, rest;
            ps_state mechanical;
            CHECK(d && ps_floppy_pulses(d,2,1278e6/48000));
            ps_render(d,NULL,1);
            CHECK(ps_get_floppy(d,&first) && first.torque_nm<0 && first.rail_a>0);
            ps_render(d,NULL,47);
            CHECK(ps_get_floppy(d,&run) && run.torque_nm<first.torque_nm);
            CHECK(run.copper_w>first.copper_w && run.boost_left_s>0);
            ps_render(d,NULL,1278-48);
            CHECK(ps_get_floppy(d,&run) && ps_get_state(d,&mechanical));
            CHECK(mechanical.steps==1 && fabs(mechanical.radius-c.outer_mm+c.track_pitch_mm)<.001);
            if (small) CHECK(run.boost_left_s==0 && run.rail_a==0 && run.copper_w<1e-8);
            else CHECK(run.boost_left_s>0 && run.rail_a>.30 && run.copper_w>3);
            ps_render(d,NULL,1);
            CHECK(ps_get_floppy(d,&next) && next.boost_left_s>run.boost_left_s);
            CHECK(ps_get_state(d,&mechanical) && mechanical.steps==2 && !mechanical.seek_busy);
            CHECK(fabs(next.phase_a-run.phase_a)+fabs(next.phase_b-run.phase_b)<.12);
            ps_render(d,NULL,4800);
            CHECK(ps_get_floppy(d,&rest) && !rest.boost_left_s && fabs(rest.torque_nm)<1e-8);
            CHECK(small ? rest.rail_a==0 : (rest.rail_a>0 && rest.rail_a<run.rail_a));
            ps_reset(d);
            ps_command weak={0,c.outer_mm,PS_IDLE,PS_FAULT_SUPPLY};
            CHECK(ps_command_set(d,&weak));
            ps_render(d,NULL,480);
            CHECK(ps_floppy_pulses(d,1,12000));
            ps_render(d,NULL,1);
            CHECK(ps_get_floppy(d,&next) && next.torque_nm<0 && fabs(next.torque_nm)<.6*fabs(first.torque_nm));
            ps_destroy(d);
        }
    }
    /* A stopped carriage in the same machine must produce a diffuse
     * tail without an extra STEP or spindle. Reset clears all delay
     * lines and rendering in chunks cannot move an echo. */
    for (unsigned mode=PS_REALTIME;mode<=PS_DETAILED;mode++) {
        static const unsigned rates[]={22050,48000,192000};
        for (unsigned k=0;k<3;k++) {
            static float direct[192000],wet[192000],again[192000];
            const unsigned rate=rates[k];
            CHECK(ps_profile_config(&c,"epson-sd800",rate));
            c.fidelity=mode;
            ps_drive *d=ps_create(&c);
            CHECK(d && ps_set_case(d,"tower-room") && ps_set_case(d,"pb300sx"));
            CHECK(ps_floppy_pulses(d,1,12000));
            ps_render(d,direct,rate);
            ps_reset(d);
            CHECK(ps_set_case(d,"pb300sx-room") && ps_floppy_pulses(d,1,12000));
            ps_render(d,wet,rate);
            double dry=0, reflected=0, residual=0;
            for (unsigned i=0;i<rate;i++) {
                CHECK(isfinite(wet[i]) && fabs(wet[i])<=1);
                if (i>=rate/5 && i<rate/3) {
                    dry+=direct[i]*direct[i];
                    reflected+=wet[i]*wet[i];
                }
                if (i>9*rate/10) residual+=wet[i]*wet[i];
            }
            CHECK(reflected>dry*2 && residual<reflected*.0001);
            ps_reset(d);
            CHECK(ps_floppy_pulses(d,1,12000));
            for (unsigned i=0;i<rate;i+=317)
                ps_render(d,again+i,rate-i<317 ? rate-i : 317);
            CHECK(!memcmp(again,wet,rate*sizeof(float)));
            ps_reset(d);
            CHECK(ps_set_case(d,"pb300sx-room") && ps_floppy_pulses(d,1,12000));
            ps_render(d,NULL,rate/4);
            ps_render(d,again,1000);
            CHECK(!memcmp(again,wet+rate/4,1000*sizeof(float)));
            /* A lone drive and a one-source bus have the same sound. */
            ps_reset(d);
            CHECK(ps_set_case(d,"pb300sx-coupled") && ps_floppy_pulses(d,1,12000));
            ps_render(d,wet,rate);
            ps_reset(d);
            CHECK(ps_floppy_pulses(d,1,12000));
            ps_surface *s=ps_surface_create(rate,"pb300sx-coupled");
            CHECK(s);
            ps_render_load(d,again,direct,rate);
            for (unsigned j=0;j<rate;j+=113)
                ps_surface_add(s,again+j,direct+j,rate-j<113 ? rate-j : 113);
            CHECK(!memcmp(again,wet,rate*sizeof(float)));
            ps_surface_destroy(s);
            ps_reset(d);
            CHECK(ps_floppy_pulses(d,1,12000));
            ps_render(d,NULL,rate/4);
            ps_render(d,again,1000);
            CHECK(!memcmp(again,wet+rate/4,1000*sizeof(float)));
            ps_destroy(d);
            /* Drive the actual speaker path, stop it and drain its tail. */
            static int32_t beep[2*192000];
            memset(beep,0,sizeof(beep));
            memset(direct,0,sizeof(direct));
            memset(again,0,sizeof(again));
            memset(wet,0,sizeof(wet));
            for (unsigned j=0;j<rate/8;++j)
                beep[2*j]=beep[2*j+1]=(j*1800/rate)%2 ? 2600 : -2600;
            s=ps_surface_create(rate,"tower-coupled");
            CHECK(s);
            ps_surface_speaker(s,again,direct,beep,rate/8);
            ps_surface_speaker(s,again+rate/8,direct+rate/8,NULL,rate-rate/8);
            ps_surface_add(s,wet,direct,rate);
            ps_surface_destroy(s);
            double reaction=0,tail=0,final=0;
            for (unsigned j=0;j<rate;++j) {
                CHECK(isfinite(again[j]+wet[j]) && fabs(again[j]+wet[j])<1);
                reaction+=wet[j]*wet[j];
                if (j>rate/6 && j<rate/3) tail+=again[j]*again[j];
                if (j>9*rate/10) final+=again[j]*again[j]+wet[j]*wet[j];
            }
            CHECK(reaction>1e-8 && tail>1e-7 && final<tail*1e-6);

            /* Mount projection only. Drive each mounting point with the
             * same diaphragm signal and compare desk loads. */
            static const char *mounts[]={"front-piezo","front-cone","bottom-cone","board-piezo"};
            double load_energy[4]={0};
            for (int mount=0;mount<4;mount++) {
                s=ps_surface_create(rate,"tower-coupled");
                CHECK(s);
                ps_surface_speaker_mount(s,mounts[mount]);
                memset(direct,0,sizeof(direct));
                memset(again,0,sizeof(again));
                ps_surface_speaker(s,again,direct,beep,rate/8);
                for (unsigned j=0;j<rate/8;j++) {
                    CHECK(isfinite(again[j]) && fabs(again[j])<1);
                    load_energy[mount]+=direct[j]*direct[j];
                }
                ps_surface_destroy(s);
            }
            CHECK(load_energy[2]>load_energy[1] && load_energy[1]>load_energy[0]);
            CHECK(load_energy[0]>load_energy[3] && load_energy[3]>0);
            /* A quiet excitation scales linearly. Exceeding breakaway
             * changes the waveform, not just its loudness. */
            for (unsigned j=0;j<rate;++j)
                direct[j]=j<rate/6 ? (float)sin(6.28318530718*105*j/rate) : 0;
            double ref_energy=0;
            static float quiet[192000];
            static const double levels[]={1.e-6,2.e-6,.18,0};
            for (unsigned pass=0;pass<4;++pass) {
                const double level=levels[pass];
                s=ps_surface_create(rate,"pb300sx-coupled");
                CHECK(s);
                for (unsigned j=0;j<rate;j++) {
                    wet[j]=(float)(level*direct[j]);
                    again[j]=0;
                }
                ps_surface_add(s,again,wet,rate);
                ps_surface_destroy(s);
                double error=0;
                for (unsigned j=0;j<rate;++j) {
                    if (!level) { CHECK(again[j]==0); continue; }
                    double v=again[j]/level;
                    CHECK(isfinite(v));
                    if (!pass) {
                        quiet[j]=(float)v;
                        ref_energy+=v*v;
                    } else {
                        double e=v-quiet[j];
                        error+=e*e;
                    }
                }
                CHECK(ref_energy>0);
                if (pass==1) CHECK(error<ref_energy*1.e-7);
                if (pass==2) CHECK(error>ref_energy*.001);
            }
        }
    }
    CHECK(!ps_surface_create(48000,"pb300sx-room") && !ps_surface_create(0,"tower-coupled"));
    /* Changing enclosure cannot change the motor or controller state. */
    CHECK(ps_case_name(0) && !strcmp(ps_case_name(0),"bench"));
    CHECK(!ps_case_name(UINT32_MAX));
    for (unsigned kind=0;kind<PS_KIND_COUNT;kind++) {
        CHECK(ps_defaults(&c,kind,48000));
        ps_state ref={0};
        float sample[4800], base[4800];
        for (unsigned i=0;ps_case_name(i);i++) {
            ps_drive *d=ps_create(&c);
            CHECK(d && ps_set_case(d,ps_case_name(i)));
            CHECK(ps_access(d,.5,PS_IDLE,1));
            ps_render(d,sample,4800);
            ps_state state={0};
            CHECK(ps_get_state(d,&state));
            for (int n=0;n<4800;n++) CHECK(isfinite(sample[n]) && fabs(sample[n])<=1);
            if (i==0) {
                ref=state;
                memcpy(base,sample,sizeof(base));
            } else {
                CHECK(state.rpm==ref.rpm && state.radius==ref.radius && state.steps==ref.steps);
                CHECK(memcmp(base,sample,sizeof(base)));
            }
            ps_destroy(d);
        }
    }
    /* A repeated three-cylinder scan near the outer edge used to
     * concentrate almost all seek energy in the pivot resonance. */
    double low_band[2];
    for (unsigned mode=0;mode<2;mode++) {
        static float pcm[24000];
        CHECK(ps_profile_config(&c,"seagate-st3120a",48000));
        c.fidelity=mode;
        ps_drive *d=ps_create(&c);
        CHECK(d && ps_set_travel(d,3166,3300,32000));
        CHECK(ps_access(d,0,PS_IDLE,1));
        ps_render(d,NULL,144000);
        ps_render(d,pcm,24000);
        low_band[mode]=band_energy(pcm,10,1000,2000);
        /* The rolling load zone produces a lower sideband near 2558 Hz.
         * It should be detectable without overwhelming its carrier. */
        double carrier=band_energy(pcm,1,2586,2596);
        double side=band_energy(pcm,1,2554,2564);
        CHECK(side>.025*carrier && side<carrier);
        double idle=0, scan=0;
        for (int i=0;i<24000;i++)idle+=pcm[i]*pcm[i];
        for (unsigned j=0;j<36;j++) {
            CHECK(ps_access(d,((j/2%3)+1+(j%2)*3)/3165.,PS_READ,1));
            ps_render(d,pcm+672*j,j==35 ? 480 : 672);
        }
        for (int i=0;i<24000;i++)scan+=pcm[i]*pcm[i];
        CHECK(scan>1.15*idle && scan<8*idle);
        CHECK(band_energy(pcm,10,1060,1360)<.55*scan);
        ps_destroy(d);
    }
    CHECK(low_band[0]>0 && low_band[1]<2.5*low_band[0]);
    CHECK(ps_version()==PS_ABI_VERSION && !ps_defaults(&c,PS_KIND_COUNT,48000));
    CHECK(!ps_defaults(&c,PS_HDD,0) && !ps_create(NULL));
    CHECK(ps_defaults(&c,PS_CD,48000));
    c.inertia = NAN;
    CHECK(!ps_create(&c));
    CHECK(ps_step_period_us(13,500)==3000 && ps_step_period_us(13,250)==6000);
    CHECK(ps_step_period_us(16,500)==0);
    ps_defaults(&c,PS_FLOPPY_35,48000);
    ps_drive *fdd = ps_create(&c);
    ps_state f;
    CHECK(ps_floppy_seek(fdd,0,3000,77));
    ps_render(fdd,NULL,256); ps_get_state(fdd,&f);
    CHECK(f.track_zero && f.steps==0 && !f.seek_busy);
    CHECK(ps_floppy_pulses(fdd,79,3000));
    ps_render(fdd,NULL,12000); ps_get_state(fdd,&f);
    CHECK(f.steps==79 && !f.track_zero);
    CHECK(ps_floppy_seek(fdd,0,3000,77));
    for (int i=0;i<77*144;++i) {
        ps_render(fdd,NULL,1); ps_get_state(fdd,&f);
        CHECK(f.step_impulse == (i%144==0 ? 1 : 0));
    }
    CHECK(!f.track_zero && f.steps==77 && f.equipment_check);
    CHECK(ps_floppy_seek(fdd,0,3000,77));
    ps_render(fdd,NULL,480); ps_get_state(fdd,&f);
    CHECK(f.track_zero && f.steps==2 && !f.equipment_check);
    ps_command jam = {300,c.outer_mm,PS_IDLE,PS_FAULT_TRK0};
    CHECK(ps_command_set(fdd,&jam) && ps_floppy_seek(fdd,0,3000,77));
    ps_render(fdd,NULL,12000); ps_get_state(fdd,&f);
    CHECK(!f.track_zero && f.steps==77 && f.equipment_check);
    ps_destroy(fdd);
    /* Bound startup pitch overshoot in both motor integration modes. */
    for (unsigned mode=0;mode<2;++mode) {
        CHECK(ps_profile_config(&c,"alps-df354",48000));
        c.fidelity=mode;
        fdd=ps_create(&c);
        CHECK(fdd && ps_access(fdd,0,PS_IDLE,1));
        for (int i=0;i<600;++i) {
            ps_render(fdd,NULL,48);
            ps_get_state(fdd,&f);
            CHECK(f.rpm<=301 && (i<275 || f.rpm>298));
        }
        ps_destroy(fdd);
    }
    /* A read pending throughout startup should produce one head
     * engagement, even under the added drag of the head itself. */
    for (unsigned kind=PS_FLOPPY_35;kind<=PS_FLOPPY_525;++kind) {
        CHECK(ps_defaults(&c,kind,48000));
        fdd=ps_create(&c);
        CHECK(fdd && ps_access(fdd,0,PS_READ,1));
        int loaded=0;
        for (int i=0;i<600;++i) {
            ps_render(fdd,NULL,48);
            ps_get_state(fdd,&f);
            CHECK(!loaded || f.head_load>.5);
            loaded |= f.head_load>.5;
            CHECK(f.rpm<c.nominal_rpm*1.01);
        }
        CHECK(loaded && f.read_gate);
        ps_destroy(fdd);
    }
    /* Bound the sharpest current drop over 20 ms near operating speed.
     * Use averaged voltage so PWM sampling cannot skew the comparison. */
    const char *models[]={"seagate-st3120a","seagate-st506"};
    for (unsigned k=0;k<2;k++) {
        CHECK(ps_profile_config(&c,models[k],48000));
        ps_drive *spindle=ps_create(&c);
        CHECK(spindle && ps_access(spindle,0,PS_IDLE,1));
        double history[20]={0};
        for (int i=0;i<(k ? 8500 : 3000);i++) {
            ps_render(spindle,NULL,48);
            ps_get_state(spindle,&f);
            if (f.rpm>.90*c.nominal_rpm)
                CHECK(history[i%20]-f.current<.07*c.max_current);
            history[i%20]=f.current;
        }
        CHECK(fabs(f.rpm/c.nominal_rpm-1)<.005);
        ps_destroy(spindle);
    }
    /* Forecasting must not move the actuator, consume audio or spend
     * emulated time. Compare to the first real tracking lock following
     * a short move, a long move and a reversal during flight. */
    for (unsigned mode=0;mode<2;mode++) {
        CHECK(ps_profile_config(&c,"seagate-st3120a",48000));
        c.fidelity=mode;
        ps_drive *a=ps_create(&c);
        CHECK(a && ps_set_travel(a,3166,3300,32000));
        CHECK(ps_access(a,0,PS_IDLE,1));
        ps_render(a,NULL,3*48000);
        CHECK(!ps_set_travel(a,3166,3300,32000));
        CHECK(ps_seek_time_us(a,0,PS_READ)==0 && ps_seek_time_us(a,NAN,PS_READ)<0);
        const double goals[]={1./3165,.94,.18};
        double previous=0;
        for (int j=0;j<3;j++) {
            if (j==2) {
                CHECK(ps_access(a,.05,PS_READ,1));
                ps_render(a,NULL,300);
            }
            ps_state before,after;
            ps_get_state(a,&before);
            double us=ps_seek_time_us(a,goals[j],PS_READ);
            ps_get_state(a,&after);
            CHECK(before.frame==after.frame && before.radius==after.radius &&
                  before.velocity==after.velocity && before.phase==after.phase);
            CHECK(us>0 && us<60000);
            if (j==1) CHECK(us>previous*3);
            previous=us;
            CHECK(ps_access(a,goals[j],PS_READ,1));
            unsigned frames=(unsigned)lround(us*48000/1e6);
            ps_render(a,NULL,frames-1);
            ps_get_state(a,&after);
            CHECK(!after.locked);
            ps_render(a,NULL,1);
            ps_get_state(a,&after);
            CHECK(after.locked && after.read_gate);
        }
        ps_destroy(a);
    }
    /* Same radial distance at two starting angles and a short move
     * from rest. Compare physics state, independent of audio noise. */
    for (unsigned mode=0;mode<2;mode++) {
        CHECK(ps_profile_config(&c,"seagate-st3120a",48000));
        c.fidelity=mode;
        ps_drive *arm=ps_create(&c);
        CHECK(arm && ps_set_travel(arm,3166,3300,32000));
        CHECK(ps_access(arm,0,PS_IDLE,1));
        ps_render(arm,NULL,144000);
        const double destination[]={.12,.44,.56,.561,1,0};
        double current[6]={0};
        unsigned frames[6]={0};
        for (int j=0;j<6;j++) {
            CHECK(ps_access(arm,destination[j],PS_READ,1));
            do {
                float sample;
                ps_render(arm,&sample,1);
                CHECK(ps_get_state(arm,&f) && isfinite(sample));
                CHECK(f.impact==0 && ++frames[j]<4800);
                current[j]=fmax(current[j],fabs(f.actuator_current));
            } while (!f.read_gate);
            ps_render(arm,NULL,4800);
        }
        CHECK(current[3]<current[0] && frames[3]<frames[0]);
        CHECK(fabs(current[0]-current[2])>.001 && frames[0]!=frames[2]);
        ps_destroy(arm);
    }
    /* A cruise segment draws drag compensation after the coil has
     * settled. A full-force demand here would overdrive the housing. */
    CHECK(ps_profile_config(&c,"seagate-st3120a",48000));
    ps_drive *sweep=ps_create(&c);
    CHECK(sweep && ps_set_travel(sweep,3166,3300,32000));
    CHECK(ps_access(sweep,0,PS_READ,1));
    ps_render(sweep,NULL,144000);
    CHECK(ps_access(sweep,.98,PS_READ,1));
    ps_render(sweep,NULL,480);
    CHECK(ps_get_state(sweep,&f) && fabs(f.velocity)>950 &&
          fabs(f.actuator_current)>.05 && fabs(f.actuator_current)<.18);
    ps_destroy(sweep);

    /* A loaded diskette under an explicit rub must still sound
     * different from a healthy one at the same head position. */
    for (unsigned kind=PS_FLOPPY_35;kind<=PS_FLOPPY_525;kind++) {
        CHECK(ps_defaults(&c,kind,48000));
        ps_drive *diskette=ps_create(&c);
        CHECK(diskette && ps_access(diskette,0,PS_READ,1));
        ps_render(diskette,NULL,48000);
        double energy[2]={0}, edge_energy[2]={0};
        for (int rub=0;rub<2;rub++) {
            ps_command contact={c.nominal_rpm,c.outer_mm,PS_READ,rub?PS_FAULT_RUB:0};
            CHECK(ps_command_set(diskette,&contact));
            ps_render(diskette,NULL,9600);
            double previous=0;
            for (int n=0;n<40;n++) {
                float samples[240];
                ps_render(diskette,samples,240);
                for (int i=0;i<240;i++) {
                    CHECK(isfinite(samples[i]) && fabs(samples[i])<1);
                    energy[rub]+=samples[i]*samples[i];
                    /* The first difference weights fine texture above
                     * the strong rotation-synchronous background. */
                    const double edge=samples[i]-previous;
                    if (i || n) edge_energy[rub]+=edge*edge;
                    previous=samples[i];
                }
            }
        }
        CHECK(energy[1]>energy[0] && edge_energy[1]>2*edge_energy[0]);
        ps_destroy(diskette);
    }
    /* A blocked rotor can draw stall current but cannot repeatedly
     * commutate. Freeing the shaft must produce actual torque dips. */
    CHECK(ps_profile_config(&c,"seagate-st506",48000));
    CHECK(c.wind_gain==.24);
    ps_drive *quiet=ps_create(&c), *loud=ps_create(&c);
    CHECK(quiet && loud && !ps_wind_gain(quiet,NAN) && !ps_wind_gain(quiet,4.1));
    CHECK(ps_wind_gain(quiet,0) && ps_wind_gain(loud,1));
    CHECK(ps_access(quiet,0,PS_IDLE,1) && ps_access(loud,0,PS_IDLE,1));
    ps_render(quiet,NULL,48000); ps_render(loud,NULL,48000);
    float dry[960], wet[960];
    ps_state second;
    ps_render(quiet,dry,960); ps_render(loud,wet,960);
    ps_get_state(quiet,&f); ps_get_state(loud,&second);
    CHECK(memcmp(dry,wet,sizeof dry) && f.rpm==second.rpm && f.current==second.current &&
          f.phase==second.phase && f.bearing_force==second.bearing_force);
    ps_destroy(quiet); ps_destroy(loud);
    ps_config invalid=c;
    invalid.ball_ratio=.58;
    CHECK(!ps_create(&invalid));
    ps_drive *stalled=ps_create(&c);
    ps_command start={3600,c.outer_mm,PS_IDLE,PS_FAULT_STALL};
    CHECK(stalled && ps_command_set(stalled,&start));
    ps_render(stalled,NULL,4800);
    ps_get_state(stalled,&f);
    CHECK(f.rpm==0 && f.current>1 && fabs(f.commutation_torque)<1e-6);
    start.faults=0;
    CHECK(ps_command_set(stalled,&start));
    int pulses=0,broken=0;
    double last=0;
    for (int i=0;i<24000;++i) {
        ps_render(stalled,NULL,1); ps_get_state(stalled,&f);
        if (f.commutation_torque-last>.005) ++pulses;
        if (f.breakaway_torque>0) ++broken;
        last=f.commutation_torque;
    }
    CHECK(broken==1 && pulses>2 && f.rpm>0);
    ps_destroy(stalled);
    ps_drive *mfm=ps_create(&c);
    CHECK(mfm && !ps_st506_rest(mfm,153) && ps_st506_rest(mfm,152));
    CHECK(ps_access(mfm,0,PS_IDLE,1));
    for (int i=0;i<1900;++i) {
        ps_render(mfm,NULL,480);
        ps_get_state(mfm,&f);
        if (f.revolutions<512) CHECK(!f.locked && !f.steps);
        else if (f.revolutions<=815) CHECK(f.steps==f.revolutions-511 || f.steps==f.revolutions-512);
    }
    CHECK(f.steps==304 && f.locked && f.track_zero);
    CHECK(ps_access(mfm,2./152,PS_IDLE,1));
    ps_render(mfm,NULL,135); ps_get_state(mfm,&f);
    CHECK(f.steps==305 && !f.track_zero && !f.locked);
    ps_render(mfm,NULL,1); ps_get_state(mfm,&f);
    CHECK(f.steps==306);
    ps_render(mfm,NULL,9); ps_get_state(mfm,&f);
    CHECK(f.steps==307);
    ps_render(mfm,NULL,1000); ps_get_state(mfm,&f);
    CHECK(f.locked && f.steps==308);
    CHECK(ps_access(mfm,2./152,PS_IDLE,0));
    ps_render(mfm,NULL,12*48000); ps_get_state(mfm,&f);
    CHECK(f.rpm==0 && !f.locked && f.steps==308);
    ps_mfm_state board;
    CHECK(ps_get_mfm(mfm,&board) && board.source==PS_MFM_PROM && board.host_steps==2);
    ps_destroy(mfm);
    CHECK(ps_profile_config(&c,"miniscribe-8425",48000));
    mfm=ps_create(&c);
    CHECK(mfm && !ps_mfm_rom_name(mfm) && ps_mfm_rest(mfm,614));
    CHECK(ps_access(mfm,0,PS_IDLE,1));
    ps_render(mfm,NULL,480);
    /* A request arriving before READY must use the requested cylinder. */
    double predicted=ps_seek_time_us(mfm,1,PS_READ);
    CHECK(predicted>0 && ps_get_mfm(mfm,&board) && !board.host_steps && !board.ready);
    CHECK(ps_access(mfm,1,PS_READ,1));
    ps_render(mfm,NULL,(uint32_t)lround(predicted*.048));
    CHECK(ps_get_mfm(mfm,&board) && board.source==PS_MFM_MODEL &&
          board.cylinder==614 && board.seek_complete && board.host_steps==614);
    CHECK(ps_access(mfm,0,PS_IDLE,1));
    ps_render(mfm,NULL,480);
    CHECK(ps_access(mfm,.5,PS_READ,1));
    ps_render(mfm,NULL,24000);
    CHECK(ps_get_mfm(mfm,&board) && board.cylinder==307 && board.seek_complete &&
          board.host_steps==614+614+307);
    ps_destroy(mfm);
    /* Check the ST-225 spindle independently of the optional controller
     * ROM. Both solvers must cover the measured run-up and braking curve. */
    for (unsigned mode=PS_REALTIME; mode<=PS_DETAILED; ++mode) {
        CHECK(ps_profile_config(&c,"seagate-st225",48000));
        c.fidelity=mode;
        mfm=ps_create(&c);
        CHECK(mfm && ps_access(mfm,0,PS_IDLE,1));
        CHECK(!ps_hdd_lines(mfm));
        /* Count actual winding exchanges over the first complete turn.
         * Ignore initial current buildup. Allow a substep on either
         * side of the torque threshold without counting an edge twice. */
        int exchanges=0, active=0;
        for (int j=0;j<24000;++j) {
            ps_render(mfm,NULL,1);
            CHECK(ps_get_state(mfm,&f));
            if (f.revolutions) break;
            int now=f.commutation_torque>.004;
            if (j>480 && now && !active) ++exchanges;
            active=now;
        }
        CHECK(f.revolutions==1 && exchanges==4);
        ps_render(mfm,NULL,2*48000-(uint32_t)f.frame);
        CHECK(!ps_hdd_lines(mfm));
        CHECK(ps_get_state(mfm,&f) && f.rpm>1050 && f.rpm<1550);
        ps_render(mfm,NULL,5*48000);
        CHECK(ps_get_state(mfm,&f) && f.rpm>2950 && f.rpm<3450);
        static float run[24000];
        ps_render(mfm,NULL,120000);
        ps_render(mfm,run,24000);
        CHECK(ps_get_state(mfm,&f) && fabs(f.rpm-3600)<36);
        /* The low shaft line must be driven by imbalance. Compare
         * against an otherwise identical balanced pack at speed. */
        /* Check idle burstiness independently of gain. Second differences
         * suppress the shaft tone. Driving roughness directly with each
         * rolling pulse gave kurtosis around 9 instead of about 3. */
        double energy=0, fourth=0;
        for (int j=2;j<24000;++j) {
            double diff=run[j]-2.*run[j-1]+run[j-2];
            energy+=diff*diff;
            fourth+=diff*diff*diff*diff;
        }
        CHECK(energy>0 && 23998*fourth<5*energy*energy);
        const double shaft=band_energy(run,1,58,64);
        /* Compare structural participation against the shaft line,
         * independent of recording gain. At speed the fixed race
         * passes at 149 Hz and the rotating race at about 211 Hz. */
        const double outer=band_energy(run,1,145,155);
        const double inner2=band_energy(run,1,418,428);
        const double inner3=band_energy(run,1,629,639);
        const double inner9=band_energy(run,1,1894,1904);
        /* Bound the shaft against the entire upper band as well as the
         * individual bearing orders. The fixture fit used to put the
         * shaft about 15 dB above this band. Aim for 4–8 dB at speed. */
        const double detail=band_energy(run,1,160,7500);
        CHECK(shaft>2.5*detail && shaft<6.3*detail);
        CHECK(outer>.002*shaft && outer<.008*shaft);
        CHECK(inner2>inner3 && inner3>.02*shaft && inner3<.05*shaft);
        CHECK(inner9>.0005*shaft && inner9<.002*shaft);
        c.imbalance=0;
        ps_drive *balanced=ps_create(&c);
        CHECK(balanced && ps_access(balanced,0,PS_IDLE,1));
        ps_render(balanced,NULL,456000);
        ps_render(balanced,run,24000);
        CHECK(band_energy(run,1,58,64)<.02*shaft);
        ps_destroy(balanced);
        CHECK(ps_hdd_lines(mfm)==(PS_HDD_READY|PS_HDD_SEEK_COMPLETE));
        CHECK(ps_access(mfm,1,PS_READ,1));
        CHECK(ps_hdd_lines(mfm)==PS_HDD_READY);
        ps_render(mfm,NULL,480);
        CHECK(ps_hdd_lines(mfm)==PS_HDD_READY);
        ps_render(mfm,NULL,24000);
        CHECK(ps_hdd_lines(mfm)==(PS_HDD_READY|PS_HDD_SEEK_COMPLETE));
        CHECK(ps_access(mfm,0,PS_IDLE,0));
        CHECK(!ps_hdd_lines(mfm));
        /* Track the gentle release, peak braking and long coast
         * separately. A fixed short can pass the ten-second mark. */
        ps_render(mfm,NULL,2*48000);
        CHECK(ps_get_state(mfm,&f) && f.rpm>3330 && f.rpm<3500);
        ps_render(mfm,NULL,2*48000);
        CHECK(ps_get_state(mfm,&f) && f.rpm>2760 && f.rpm<2940 && f.current<0);
        ps_render(mfm,NULL,6*48000);
        CHECK(ps_get_state(mfm,&f) && f.rpm>1320 && f.rpm<1470);
        ps_render(mfm,NULL,10*48000);
        CHECK(ps_get_state(mfm,&f) && f.rpm>470 && f.rpm<580);
        ps_render(mfm,NULL,13*48000);
        CHECK(ps_get_state(mfm,&f) && f.rpm==0);
        ps_destroy(mfm);
    }
    /* A 120 Hz shaft line falls through 60 Hz about 1.75 s after
     * power removal on the ST314220A. Check both electrical solvers. */
    for(unsigned mode=PS_REALTIME;mode<=PS_DETAILED;mode++){
        CHECK(ps_profile_config(&c,"seagate-st314220a",48000));
        c.fidelity=mode;
        ps_drive *spindle=ps_create(&c);
        CHECK(spindle && ps_access(spindle,0,PS_IDLE,1));
        ps_render(spindle,NULL,8*48000);
        CHECK(ps_get_state(spindle,&f) && f.rpm>7170 && f.rpm<7230);
        CHECK(ps_access(spindle,0,PS_IDLE,0));
        double before=f.rpm;
        for(unsigned j=1;j<=200;j++){
            ps_render(spindle,NULL,2400);
            CHECK(ps_get_state(spindle,&f) && f.rpm<=before && f.rpm>=0);
            if(j==1)CHECK(f.current<-2.4 && f.current>-3.5 && f.duty==0);
            if(j==35)CHECK(f.rpm>3370 && f.rpm<3820);
            if(j==70)CHECK(f.rpm>1500 && f.rpm<1930);
            before=f.rpm;
        }
        CHECK(f.rpm==0 && fabs(f.current)<1e-8);
        ps_destroy(spindle);
    }
    CHECK(!ps_profile_config(&c,"invalid",48000));
    for (uint32_t id=1; ps_profile_name(id); ++id) {
        CHECK(ps_profile_config(&c,ps_profile_name(id),48000) && c.profile==id);
        ps_drive *d=ps_create(&c);
        CHECK(d && ps_access(d,.5,PS_READ,1));
        ps_render(d,NULL,48000*(c.kind==PS_ST506 ? 19 : 7));
        ps_state st;
        ps_get_state(d,&st);
        printf("Profile %s, %.1f rpm\n",ps_profile_name(id),st.rpm);
        CHECK(st.locked && st.read_gate);
        ps_destroy(d);
    }
    for (unsigned k=0; k<PS_KIND_COUNT; ++k)
    for (unsigned f=0; f<2; ++f) {
        ps_defaults(&c,k,48000);
        c.fidelity = f;
        ps_drive *a = ps_create(&c), *b = ps_create(&c);
        float x[512], y[512];
        ps_state s;
        CHECK(a && b && !ps_access(a,NAN,0,1));
        ps_access(a,.1,PS_READ,1);
        ps_access(b,.1,PS_READ,1);
        double energy = 0;
        for (int j=0; j<480; ++j) {
            ps_render(a,x,512);
            if (j<20) {
                ps_render(b,y,111);
                ps_render(b,y+111,401);
                CHECK(!memcmp(x,y,sizeof(x)));
            }
            for (int i=0; i<512; ++i) {
                CHECK(isfinite(x[i]) && fabs(x[i])<=1);
                energy += x[i]*x[i];
            }
        }
        ps_get_state(a,&s);
        printf("kind %u fidelity %u rpm %.2f / %.2f, radius %.3f, rms %.4f\n",k,f,s.rpm,s.target_rpm,s.radius,sqrt(energy/s.frame));
        CHECK(s.locked && s.read_gate && !s.write_gate && energy>.001);
        CHECK(s.phase>=0 && s.phase<1 && s.revolutions>0 && s.frame==480*512);
        if (f==0) {
            ps_read_request q={.1,.625,1,1,3,3000,3};
            CHECK(ps_read_start(a,&q) && !ps_read_start(a,&q));
            ps_render(a,NULL,48000*2); ps_get_state(a,&s);
            CHECK(s.read_status==PS_READ_OK && s.read_attempts==2 && s.read_failures==1);
            q.failures=UINT32_MAX; q.excursion=0;
            CHECK(ps_read_start(a,&q));
            ps_render(a,NULL,48000*2); ps_get_state(a,&s);
            CHECK(s.read_status==PS_READ_UNCORRECTABLE && s.read_attempts==2 && !s.read_gate);
            q.phase=NAN;
            CHECK(!ps_read_start(a,&q));
            q.phase=.2; q.timeout_s=.0001; q.position=.65;
            CHECK(ps_read_start(a,&q));
            ps_render(a,NULL,100); ps_get_state(a,&s);
            CHECK(s.read_status==PS_READ_TIMEOUT);
            CHECK(ps_read_start(a,&q) && ps_access(a,.1,PS_IDLE,0));
            ps_get_state(a,&s); CHECK(s.read_status==PS_READ_CANCELLED);
        }
        CHECK(ps_access(a,.8,PS_WRITE,1));
        ps_render(a,NULL,1); ps_get_state(a,&s);
        CHECK(!s.write_gate && !s.read_gate);
        ps_render(a,NULL,96000); ps_get_state(a,&s);
        CHECK(s.write_gate && s.locked);
        ps_command cmd = {s.target_rpm,s.radius,PS_WRITE,PS_FAULT_TRACKING};
        CHECK(ps_command_set(a,&cmd));
        ps_render(a,NULL,1); ps_get_state(a,&s);
        CHECK(!s.locked && !s.write_gate);
        cmd.faults = PS_FAULT_STALL | PS_FAULT_SUPPLY;
        ps_command_set(a,&cmd);
        ps_render(a,NULL,144000); ps_get_state(a,&s);
        CHECK(!s.locked && s.rpm<1 && s.bus_voltage<c.voltage*.65);
        ps_reset(a); ps_reset(b);
        ps_render(a,x,512); ps_render(b,y,512);
        CHECK(!memcmp(x,y,sizeof(x)));
        ps_destroy(a); ps_destroy(b);
    }
    /* Stages are qualified by actual usable revolutions. A blocked
     * focus return must hold the lead-in indefinitely. */
    for (unsigned kind=PS_CD; kind<=PS_DVD; ++kind) {
        ps_defaults(&c,kind,48000);
        ps_drive *d=ps_create(&c);
        CHECK(d && ps_optical_speed(d,kind==PS_CD ? 8 : 4));
        ps_command blind={c.nominal_rpm,c.inner_mm,PS_READ,PS_FAULT_FOCUS};
        CHECK(ps_command_set(d,&blind));
        ps_render(d,NULL,48000);
        ps_optical_state o;
        CHECK(ps_get_optical(d,&o) && !o.focus_locked && o.focus_sweeps>1 && o.speed_stage==1);
        blind.faults=0;
        CHECK(ps_command_set(d,&blind) && ps_access(d,.02,PS_READ,1));
        unsigned seen=0, ramp_tracking=0;
        for (int j=0;j<600;++j) {
            ps_render(d,NULL,480);
            CHECK(ps_get_state(d,&f) && ps_get_optical(d,&o));
            seen|=1u<<o.speed_stage;
            if (o.tracking_locked && f.rpm>1.1*c.nominal_rpm && f.rpm<.90*f.target_rpm) {
                ++ramp_tracking;
                CHECK(!f.read_gate);
            }
            CHECK(!f.read_gate || (o.speed_stage==4 && o.focus_locked && o.tracking_locked));
        }
        CHECK(ramp_tracking>5);
        CHECK((seen&22)==22 && (kind==PS_CD || (seen&8)) && f.locked && f.read_gate);
        /* Fine jumps during a speed change must reacquire before
         * speed qualification, without any injected signal outage. */
        for (unsigned j=0;j<2;++j) {
            double r=sqrt(.98*c.inner_mm*c.inner_mm+.02*c.outer_mm*c.outer_mm)
                     +(j ? 0 : 20*c.track_pitch_mm);
            ps_command jump={c.nominal_rpm*2,r,PS_READ,0};
            CHECK(ps_command_set(d,&jump));
            unsigned frames=0;
            do {
                ps_render(d,NULL,1);
                ++frames;
                CHECK(ps_get_optical(d,&o) && ps_get_state(d,&f));
                CHECK(!f.read_gate && (frames>1 || !o.tracking_locked));
            } while (!o.tracking_locked && frames<4800);
            CHECK(o.tracking_locked && !f.locked && o.focus_locked);
        }
        ps_destroy(d);
    }
    return 0;
}
