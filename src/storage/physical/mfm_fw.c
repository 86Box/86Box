/* SPDX-License-Identifier: GPL-2.0-or-later
 * Seagate drive-side processors. See mfm-notes.md for mappings and
 * the limits of the synthesized read channel and timer models. */
#include "mfm_fw.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef struct mfm_fw {
    unsigned board, size;
    uint8_t rom[4096];
    uint8_t ram[512], a,x,y,sp,p,irq,status_flags;
    uint16_t pc;
    uint32_t status,phase;
    uint64_t cycles, due, clock_rem;
    int32_t motion;
    int32_t count, reload;
    uint16_t steps;
    uint8_t ready,seek_complete,timer_irq,dir,enabled;
    uint8_t prev_index, powered,pa;
    uint8_t dac, serial;
    double lag, velocity;
    double rot;
} cpu;

static void move(cpu *s, int n)
{
    s->motion+=n;
    if(s->board==251)s->lag+=0.5*n;
    s->phase=(s->phase+n+40)%(s->board==251?20:8);
}

static uint8_t rd(cpu *s, uint16_t a)
{
    if(a>=0x800)return s->rom[a&(s->size-1)];
    if(a>=512)return 255;
    if(s->board==225){
        if(a==128)return (s->ram[128]&0x78)|s->pa;
        if(a==134)return s->steps>>8;
        if(a==135)return s->steps;
        if(a==143)return (s->ram[a]&63)|s->status_flags;
    }else if(s->board==251){
        if(a==0)return (s->ram[0]&~13)|s->pa;
        if(a==1)return (s->ram[1]&~6)|(s->dir<<1);
        if(a==16)return 255;
        if(a==17)return s->status_flags;
        if(a==24)s->status_flags&=~16;
        if(a==25)return (uint16_t)s->count>>8;
        if(a==24||a==26)return s->count;
        if(a==28)s->status_flags&=~32;
        if(a==29)return s->steps>>8;
        if(a==28||a==30)return s->steps;
    }else{
        if(a==128)return (s->ram[128]&1)|s->pa;
        if(a==133){uint8_t v=s->status_flags;s->status_flags&=~64;return v;}
        if(a==132){s->status_flags&=~128;return s->count;}
    }
    return s->ram[a];
}
static void wr(cpu *s,uint16_t a,uint8_t v)
{
    if(a>=512){
        if(s->board==412 && a==0x200){
            static const uint8_t p[16]={0xaa,0xbb,0x99,0xdd,0x55,0x77,0x66,0xee,
                                        0xaa,0xb8,0x99,0xd1,0x55,0x74,0x66,0xe2};
            for(unsigned i=0;i<16;i++)if(v==p[i]){
                int d=(int)((i-s->phase+4)&7)-4;
                s->motion-=d;s->phase=i&7;break;
            }
        }
        return;
    }
    uint8_t prev=s->ram[a];
    s->ram[a]=v;
    if(s->board==225){
        if(a==130){
            if((prev&1)&&!(v&1))move(s,(v&2)?1:-1);
            s->ready=!(v&16);
            if(!(prev&8)&&(v&8))s->seek_complete=1;
        }
        if(a==136){s->steps=0;s->irq=0;}
        if(a==137)s->status_flags&=~64;
        if(a==143)s->enabled=(v&16)!=0;
    }else if(s->board==251){
        if(a==0){
            s->ready=!(v&2);
            if(!(s->ram[256]&16)&&!(prev&16)&&(v&16))
                s->serial=(s->serial>>1)|((v&64)<<1);
        }
        if(a==256 && !(prev&16)&&(v&16)&&(s->serial&128))
            s->dac=s->serial;
        if(a==16)s->status_flags&=v;
        if(a==24 || a==26)s->status_flags&=~16;
        if(a==25 || a==26)s->reload=v*256+s->ram[24]+1;
        if(a==26)s->count=s->reload;
        if(a==28||a==30)s->status_flags&=~32;
        if(a==30)s->steps=v*256+s->ram[28];
        if(a==257 && (s->ram[256]&128)){
            int step=(s->ram[256]&4)?2:1;
            move(s,(s->ram[256]&2)?-step:step);
        }
        if(a==261)s->phase=0;
        if(a==263)s->seek_complete=1;
    }else{
        if(a==130){s->ready=!(v&128);s->seek_complete=!!(v&64);}
        if((a&0xf4)==0x94 && a<256){
            static const int div[]={1,8,64,1024};
            s->count=v*div[a&3]+1;
            s->timer_irq=!!(a&8);
            s->status_flags&=~128;
        }
    }
}
#include "core.inc"

void mfm_fw_reset(cpu *s)
{
    if(!s)return;
    memset(s->ram,0,sizeof(*s)-offsetof(cpu,ram));
    s->pc=s->board==251?0x3ffa:rd(s,0xfffc)+256u*rd(s,0xfffd);s->p=I|F;
    s->sp=255;s->dac=0x80;
    if(s->board==225)memset(s->ram+128,255,4);
}

cpu *mfm_fw_create(const char *profile,const unsigned char *rom,unsigned size)
{
    if(!profile||!rom)return NULL;
    unsigned b=(!strcmp(profile,"seagate-st225")?225:
                !strcmp(profile,"seagate-st251")?251:
                !strcmp(profile,"seagate-st412")?412:0);
    if(!b||size!=(b==251?4096u:2048u))return NULL;
    if(b==251?(rom[size-6]!=0x4c||rom[size-5]!=0x00||rom[size-4]!=0x30):(rom[size-4]!=0||rom[size-3]!=8))return NULL;
    cpu *s=calloc(1,sizeof(*s));if(!s)return NULL;
    s->board=b;s->size=size;
    memcpy(s->rom,rom,size);mfm_fw_reset(s);return s;
}
cpu *mfm_fw_clone(const cpu *s){
    if(!s)return NULL;
    cpu *t=malloc(sizeof(*s));if(t)*t=*s;
    return t;
}
void mfm_fw_destroy(cpu *s){free(s);}

/* ST-251 ring detector. Estimate back EMF in the undriven phase from
 * a damped rotor pulled toward the sequencer command. Bilinear step
 * keeps it stable at reduced host rates. DAC 80/aa/ee -> 3.75/6.3/10.43 V.
 * The pole, damping and comparator threshold are engineering estimates. */
static unsigned ringout(cpu *s, unsigned rate)
{
    double dt=1./rate, k=1.05e6*(3.75+0.0607*(s->dac-128));
    double v=s->velocity, x=s->lag;
    if(x==0 && v==0)return 8;
    double mid=(v+0.5*dt*k*x)/(1.+dt*(400.+dt*.25*k));
    s->lag=x-dt*mid;
    s->velocity=2.*mid-v;
    if(s->lag*s->lag+1.e-7*s->velocity*s->velocity<1.e-20)
        s->lag=s->velocity=0;
    return s->velocity>125.?0:8;
}

static void pins(cpu *s,const struct drive_fw_io *io)
{
    int edge=io->index&&!s->prev_index;
    s->prev_index=!!io->index;
    s->rot+=io->rpm/(60.*io->rate);
    if(edge || s->rot>=1)s->rot=0;
    if(io->step)s->dir=!!io->inward;
    if(s->board==225){
        /* Single-pulse lead-in pattern and buffered host step counter. */
        s->pa=(s->dir<<1)|(io->track_zero&&s->rot<.285?128:0)|!!io->index;
        if(edge)s->status_flags|=64;
        if(io->step&&s->enabled){
            if(!s->steps--){s->steps=0xfffe;s->irq=1;}
            s->seek_complete=0;
        }
    }else if(s->board==251){
        uint8_t old=s->pa;
        s->pa=(!!io->index)|(io->track_zero&&s->rot>.24?4:0)|ringout(s,io->rate);
        if(edge)s->status_flags|=1;
        if((old&4)&&!(s->pa&4))s->status_flags|=4;
        if(io->step&&(s->ram[0]&32)){
            if(!s->steps--){s->steps=0xfffe;s->status_flags|=32;}
            s->seek_complete=0;
        }
    }else{
        s->pa=32|8|(s->dir<<6)|(!!io->index<<2)|(io->track_zero?16:0);
        if(io->step){s->status_flags|=64;s->seek_complete=0;}
    }
}
void mfm_fw_tick(cpu *s,struct drive_fw_io *io)
{
    if(!s||!io||!io->rate)return;
    if(!io->powered && s->powered)mfm_fw_reset(s);
    s->motion=0;
    if(io->powered&&!s->status){
        s->powered=1;
        pins(s,io);
        s->clock_rem+=s->board==225?1000000u:2000000u;
        s->due+=s->clock_rem/io->rate;
        s->clock_rem%=io->rate;
        while(s->cycles<s->due&&!s->status){
            int irq=s->irq;
            if(s->board==251)irq=s->status_flags&s->ram[18]&0x30;
            if(s->board==412)irq=(s->status_flags&64)||((s->status_flags&128)&&s->timer_irq);
            int clocks=(irq&&!(s->p&I))?interrupt(s,0):instruction(s);
            s->cycles+=clocks;
            if(s->count>0 && (s->count-=clocks)<=0){
                if(s->board==251){
                    s->status_flags|=16;
                    if(s->reload>0)do s->count+=s->reload;while(s->count<=0);
                }else if(s->board==412)s->status_flags|=128;
            }
        }
    }
    io->cycles=s->cycles;io->pc=s->pc;io->status=s->status;io->phase=s->phase;
    io->motion=s->motion;io->ready=s->ready;io->motor=s->powered;
    io->bipolar=s->board==225 && (s->ram[130]&64);
    io->seek_complete=s->seek_complete;io->fault=!!s->status;
    io->steps_per_track=s->board==251?2:1;
}
