/* SPDX-License-Identifier: GPL-2.0-or-later
 * Offline consumer of the same public ABI as the emulator. No sound assets. */
#include "physical_storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define RATE 48000
static ps_drive *make_drive(ps_config *c)
{
    const char *wind=getenv("PS_WIND_GAIN");
    if (wind && *wind) {
        char *end;
        double level=strtod(wind,&end);
        if (*end || !(level>=0 && level<=4)) {
            fprintf(stderr,"PS_WIND_GAIN must be in [0,4]\n");
            return NULL;
        }
        c->wind_gain=level;
    }
    return ps_create(c);
}
static void configure(ps_config *c, unsigned kind)
{
    const char *profile=getenv("PS_DRIVE_PROFILE");
    if (profile && *profile) {
        if (!ps_profile_config(c,profile,RATE)) {
            fprintf(stderr,"Unknown PS_DRIVE_PROFILE: %s\n",profile);
            exit(2);
        }
    } else ps_defaults(c,kind,RATE);
}
static void u16(FILE *f, unsigned x) { fputc(x&255,f); fputc((x>>8)&255,f); }
static void u32(FILE *f, unsigned x) { u16(f,x); u16(f,x>>16); }
static void header(FILE *f, unsigned n)
{
    rewind(f);
    fwrite("RIFF",1,4,f); u32(f,36+2*n); fwrite("WAVEfmt ",1,8,f); u32(f,16);
    u16(f,1); u16(f,1); u32(f,RATE); u32(f,2*RATE); u16(f,2); u16(f,16);
    fwrite("data",1,4,f); u32(f,2*n);
}
static unsigned length;
static double peak;
static void render(ps_drive *d, FILE *wav, unsigned n, double gain)
{
    float data[256];
    while (n) {
        unsigned count = n > 256 ? 256 : n;
        ps_render(d,data,count);
        for (unsigned i=0; i<count; ++i) {
            double sample = data[i]*gain;
            if (fabs(sample)>peak) peak = fabs(sample);
            if (sample > 1) sample = 1;
            if (sample < -1) sample = -1;
            u16(wav,(unsigned)(int)(sample*32767));
        }
        length += count;
        n -= count;
    }
}
static int butterfly(FILE *wav)
{
    ps_config c;
    configure(&c,PS_FLOPPY_35);
    c.fidelity = PS_DETAILED;
    ps_drive *d = make_drive(&c);
    if (!d) return 1;
    const double gain = 1.65;
    ps_access(d,0,PS_READ,1);
    render(d,wav,RATE*3/4,gain);
    int last=0, errors=0;
    for (int i=1; i<80; ++i) {
        int track = i%2 ? 80-(i+1)/2 : i/2;
        ps_access(d,track/79.,PS_READ,1);
        unsigned travel = (unsigned)ceil(RATE*abs(track-last)*c.track_pitch_mm/c.max_velocity);
        render(d,wav,travel+RATE*35/1000,gain);
        ps_state s;
        ps_get_state(d,&s);
        if (!s.locked || fabs(s.radius-(c.outer_mm-track*c.track_pitch_mm))>.02) ++errors;
        last=track;
    }
    render(d,wav,RATE/3,gain);
    ps_access(d,last/79.,PS_IDLE,0);
    render(d,wav,RATE,gain);
    ps_destroy(d);
    printf("79 seeks, %d missed settle checks. ",errors);
    return errors != 0;
}
/* Start the recording on an already spinning spindle at cylinder 70.
 * SPECIFY SRT=Dh at 500 kb/s, RECALIBRATE 07h. */
static int recalibrate(FILE *wav)
{
    ps_config c;
    configure(&c,PS_FLOPPY_35);
    c.fidelity = PS_DETAILED;
    ps_drive *d = make_drive(&c);
    if (!d) return 1;
    ps_access(d,70./79,PS_IDLE,1);
    ps_render(d,NULL,RATE);
    render(d,wav,RATE/3,1.65);
    ps_floppy_seek(d,0,ps_step_period_us(13,500),77);
    render(d,wav,RATE*2/3,1.65);
    ps_state s;
    ps_get_state(d,&s);
    printf("Home pulses %u, TRK0 %u, EC %u. ",s.steps,s.track_zero,s.equipment_check);
    ps_access(d,0,PS_IDLE,0);
    render(d,wav,RATE,1.65);
    ps_destroy(d);
    return s.steps!=70 || !s.track_zero || s.equipment_check;
}
/* Same initial conditions twice. The second switch never closes. */
static int compare_stop(FILE *wav)
{
    ps_config c;
    configure(&c,PS_FLOPPY_35);
    c.fidelity = PS_DETAILED;
    for (unsigned fault=0; fault<=1; ++fault) {
        ps_drive *d = make_drive(&c);
        if (!d) return 1;
        ps_command cmd = {300,c.outer_mm-36*c.track_pitch_mm,PS_IDLE,fault ? PS_FAULT_TRK0 : 0};
        ps_command_set(d,&cmd);
        ps_render(d,NULL,RATE);
        render(d,wav,RATE/4,1.08);
        ps_floppy_seek(d,0,ps_step_period_us(10,250),77);
        render(d,wav,5*RATE/4,1.08);
        ps_state s;
        ps_get_state(d,&s);
        ps_destroy(d);
        printf("Steps %u, EC %u. ",s.steps,s.equipment_check);
        if (s.steps!=(fault?77u:36u) || s.equipment_check!=fault) return 1;
        for (int i=0; i<RATE/4; ++i) { u16(wav,0); ++length; }
    }
    return 0;
}
/* 1 ms display samples. The WAV and trace are produced in one pass. */
static int replay(unsigned k, FILE *wav, FILE *trace)
{
    ps_config c;
    configure(&c,k<6 ? k : k<9 ? PS_CD : PS_DVD);
    ps_drive *d = make_drive(&c);
    if (!d) return 1;
    for (unsigned ms=0; ms<6000; ++ms) {
        double pos = ms>=2000 && ms<4800 ? .86 : .10;
        unsigned gate = (k!=6 && k!=9 && ms>=3800 && ms<4700) ? PS_WRITE : PS_READ;
        ps_access(d,pos,gate,1);
        ps_state s;
        ps_get_state(d,&s);
        if (ms==3300 || ms==3600) {
            ps_command cmd = {s.target_rpm,s.radius,gate,ms==3300 ? PS_FAULT_TRACKING : 0};
            ps_command_set(d,&cmd);
        }
        u32(trace,(uint32_t)(s.phase*4294967296.0));
        u16(trace,(unsigned)(s.rpm*4+.5));
        u16(trace,(unsigned)(s.radius*1000+.5));
        u16(trace,(unsigned)(int)(s.current*1000));
        fputc(s.locked | ((int)s.write_gate<<1) | ((fabs(s.velocity)>1)<<2) | ((s.faults!=0)<<3),trace);
        fputc((int)(s.focus_error*100)&255,trace);
        render(d,wav,RATE/1000,1);
    }
    ps_destroy(d);
    return 0;
}
/* Replay a trace of emulated controller events with any floppy profile. */
static int post(FILE *wav, const char *path)
{
    FILE *f = fopen(path,"r");
    if (!f) return 1;
    ps_config c;
    configure(&c,PS_FLOPPY_35);
    if (c.kind > PS_FLOPPY_525) { fclose(f); return 1; }
    ps_drive *d = make_drive(&c);
    if (!d) { fclose(f); return 1; }
    unsigned when,unit,motor,rpm,track,gate,count=0,last_motion=0,spinning=0;
    int direction, ok=1;
    char line[256];
    if (!fgets(line,sizeof(line),f)) ok=0;
    while (ok && fgets(line,sizeof(line),f)) {
        if (sscanf(line,"%u,",&when)!=1 || when<length || when>RATE*60) {ok=0; break;}
        render(d,wav,when-length,1);
        if (sscanf(line,"%*u,%*f,step,%u,,,,,%d",&unit,&direction)==2) {
            if (unit==0) {
                if (!ps_floppy_pulses(d,direction,250)) ok=0;
                last_motion=when;
                ++count;
            }
        } else if (sscanf(line,"%*u,%*f,fdd,%u,%u,%u,%u,%u",&unit,&motor,&rpm,&track,&gate)==5) {
            if (unit==0) {
                if (motor || spinning) last_motion=when;
                spinning=!!motor;
                double r=c.outer_mm-track*c.track_pitch_mm;
                ps_command cmd={motor?rpm:0,r<c.inner_mm?c.inner_mm:r,gate,0};
                if (!ps_command_set(d,&cmd)) ok=0;
            }
        } else ok=0;
    }
    if (length<last_motion+42000) render(d,wav,last_motion+42000-length,1);
    fclose(f);
    ps_destroy(d);
    printf("%u STEP events. ",count);
    return !ok || !count;
}

/* Run the drive's own index-clocked recalibration, then a host diagnostic.
 * Start on the innermost data cylinder to exercise the full return. */
static int st506(FILE *wav, int baseline)
{
    ps_config c;
    ps_profile_config(&c,baseline ? "seagate-st506-early" : "seagate-st506",RATE);
    if (baseline) c.motor_exposure=0;
    c.fidelity=PS_DETAILED;
    ps_drive *d=make_drive(&c);
    if (!d || !ps_st506_rest(d,152)) {ps_destroy(d); return 1;}
    ps_state s;
    const double gain=1.5;
    ps_access(d,0,PS_IDLE,1);
    unsigned bad=0,previous_steps=0;
    do {
        render(d,wav,48,gain);
        ps_get_state(d,&s);
        if (!previous_steps && s.steps) printf("Recal %.3f s. ",length/(double)RATE);
        previous_steps=s.steps;
    } while (!s.locked && length<20*RATE);
    printf("Ready %.3f s, %u half steps. ",length/(double)RATE,s.steps);
    if (!s.locked || s.steps!=304 || !s.track_zero) ++bad;
    render(d,wav,RATE/2,gain);
    printf("Butterfly %.3f s. ",length/(double)RATE);
    int last=0;
    for (int i=1;i<=152;++i) {
        int track=(i&1) ? 153-(i+1)/2 : i/2;
        ps_access(d,track/152.,PS_IDLE,1);
        render(d,wav,144*abs(track-last)+RATE*22/1000,gain);
        ps_get_state(d,&s);
        if (!s.locked || fabs(s.radius-(c.outer_mm-track*c.track_pitch_mm))>.01) ++bad;
        last=track;
    }
    printf("152 seeks, %u half steps in total, %u errors. ",s.steps,bad);
    if (s.steps!=304+152*153) ++bad;
    render(d,wav,RATE*3/4,gain);
    printf("Brake %.3f s. ",length/(double)RATE);
    ps_access(d,last/152.,PS_IDLE,0);
    do {
        render(d,wav,48,gain);
        ps_get_state(d,&s);
    } while (s.rpm>0 && length<80*RATE);
    printf("Stop %.3f s. ",length/(double)RATE);
    render(d,wav,RATE/3,gain);
    ps_destroy(d);
    return bad || s.rpm>0;
}

/* Four controlled failures on a spinning 3.5-inch drive, followed by
 * four successful rereads. Motion and clocking belong to the DLL. */
static int retries(FILE *wav, int healthy)
{
    ps_config c;
    ps_profile_config(&c,"miniscribe-35-1988",RATE);
    ps_drive *d=make_drive(&c);
    if (!d) return 1;
    ps_access(d,.5,PS_IDLE,1);
    ps_render(d,NULL,3*RATE);
    const unsigned start[]={1470,5380,12920,16570};
    const unsigned distance[]={40,41,45,44};
    unsigned bad=0;
    for (int i=0;i<4;i++) {
        unsigned frame=start[i]*48;
        if (frame>length) render(d,wav,frame-length,1.8);
        ps_read_request q={.5,.25,!healthy,1,distance[i],1e6/32.575,5};
        if (!ps_read_start(d,&q)) {++bad;break;}
        ps_state s;
        do {
            render(d,wav,48,1.8);
            ps_get_state(d,&s);
        } while (s.read_status<PS_READ_OK);
        if (s.read_status!=PS_READ_OK || s.read_failures!=(unsigned)!healthy) ++bad;
        printf("Read %d, %u attempts, %.3f s. ",i+1,s.read_attempts,length/(double)RATE);
    }
    if (length<21*RATE+18000) render(d,wav,21*RATE+18000-length,1.8);
    ps_destroy(d);
    return bad!=0;
}

static int spin(FILE *wav)
{
    ps_config c;
    configure(&c,PS_HDD);
    c.fidelity=PS_DETAILED;
    ps_drive *d=make_drive(&c);
    if (!d) return 1;
    ps_state s;
    ps_access(d,0,PS_IDLE,1);
    do {
        render(d,wav,RATE/1000,1.75);
        ps_get_state(d,&s);
    } while (!s.locked && length<25*RATE);
    int ok=s.locked;
    printf("Ready %.3f s. ",length/(double)RATE);
    render(d,wav,RATE*4,1.75);
    ps_access(d,0,PS_IDLE,0);
    printf("Power off %.3f s. ",length/(double)RATE);
    do {
        render(d,wav,RATE/1000,1.75);
        ps_get_state(d,&s);
    } while (s.rpm>0 && length<65*RATE);
    render(d,wav,RATE/3,1.75);
    ps_destroy(d);
    return !ok || s.rpm>0;
}

int main(int argc, char **argv)
{
    int motor = argc==3 && !strcmp(argv[1],"spin");
    int healthy = argc==3 && !strcmp(argv[1],"healthy");
    int mini = healthy || (argc==3 && !strcmp(argv[1],"retries"));
    int baseline = argc==3 && !strcmp(argv[1],"st506-baseline");
    int mfm = baseline || (argc==3 && !strcmp(argv[1],"st506"));
    int seek = argc==3 && !strcmp(argv[1],"butterfly");
    int stop = argc==3 && !strcmp(argv[1],"compare");
    int rec = argc==3 && !strcmp(argv[1],"recalibrate");
    int trace_in = argc==4 && !strcmp(argv[1],"post");
    int demo = argc==5 && !strcmp(argv[1],"replay");
    if (!motor && !mini && !mfm && !seek && !rec && !demo && !stop && !trace_in) {
        fprintf(stderr,"usage: ps_demo spin|retries|healthy|st506|st506-baseline|butterfly|recalibrate|compare output.wav | ps_demo post events.csv output.wav | ps_demo replay 0..12 output.wav output.bin\n");
        return 2;
    }
    unsigned k = demo ? (unsigned)strtoul(argv[2],NULL,10) : 0;
    if (k>12) return 2;
    FILE *wav = fopen(argv[(demo || trace_in) ? 3 : 2],"wb");
    if (!wav) return 1;
    FILE *trace = demo ? fopen(argv[4],"wb") : NULL;
    if (demo && !trace) { fclose(wav); return 1; }
    header(wav,0);
    int rc = motor ? spin(wav) : mini ? retries(wav,healthy) : mfm ? st506(wav,baseline) : trace_in ? post(wav,argv[2]) : stop ? compare_stop(wav) : seek ? butterfly(wav) : rec ? recalibrate(wav) : replay(k,wav,trace);
    header(wav,length);
    printf("%.3f seconds, peak %.4f\n",(double)length/RATE,peak);
    int failed = ferror(wav);
    if (trace) { failed |= ferror(trace); failed |= fclose(trace); }
    return (fclose(wav) || failed || rc) ? 1 : 0;
}
