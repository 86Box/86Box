/* SPDX-License-Identifier: GPL-2.0-or-later
 * MiniScribe 4020 MC6803 and 40216-12 board. Implements the instruction
 * subset reached by this 2 KiB drive ROM. The 1 MHz timer and ports are
 * advanced at instruction boundaries. Board pin assignments inferred
 * from the firmware self-tests and stepper routines. */
#include "mini_fw.h"
#include <stdlib.h>
#include <string.h>

enum { C=1, V=2, Z=4, N=8, I=16, H=32 };
struct mini_fw {
    uint8_t rom[2048];
    uint8_t m[256], a, b, cc, status, flags_read;
    uint16_t pc, x, sp, timer, compare, capture;
    unsigned index, step_count, inward, strap, seek_latch, reset_latch;
    unsigned pulse, ready, powered, fault;
    int position, motion;
    int64_t budget;
    uint64_t cycles;
};

static uint8_t rd(struct mini_fw *f, uint16_t a)
{
    if ((a & 0x1800)==0x1800) return f->rom[a&2047];
    switch (a) {
    case 2: return (uint8_t)(0x80 | f->strap | (f->seek_latch<<1) | f->inward | (f->m[2]&0x0c));
    case 3: return (uint8_t)(f->index | (f->m[3]&2));
    case 8: f->flags_read=f->m[8]&0xe0; return f->m[8];
    case 9: f->m[8]&=~(f->flags_read&0x20); return (uint8_t)(f->timer>>8);
    case 10: return (uint8_t)f->timer;
    case 11: return (uint8_t)(f->compare>>8);
    case 12: return (uint8_t)f->compare;
    case 13: f->m[8]&=~(f->flags_read&0x80); return (uint8_t)(f->capture>>8);
    case 14: return (uint8_t)f->capture;
    case 0x40: f->seek_latch=!f->step_count; break;
    case 0x41: f->seek_latch=0; break;
    case 0x42: f->reset_latch=0; break;
    case 0x43: f->step_count=0; break;
    case 0x46: return (uint8_t)(f->step_count | (f->position<=3 ? 0x40 : 0) | f->reset_latch);
    default: break;
    }
    return a<256 ? f->m[a] : 0xff;
}

static void wr(struct mini_fw *f, uint16_t a, uint8_t v)
{
    if (a>=256) return;
    if (a>=0x40 && a<=0x43) { (void)rd(f,a); return; }
    switch (a) {
    case 8: v=(v&31)|(f->m[8]&0xe0); break;
    case 11: case 12:
        f->m[8]&=~(f->flags_read&0x40);
        f->compare=a==11 ? (uint16_t)((v<<8)|(f->compare&255)) :
                            (uint16_t)((f->compare&0xff00)|v);
        break;
    case 0x45:
        /* Control latch STEP clock rises with bit 3. Bit 2 selects OUT.
         * The home sensor switches three half-tracks before the detent. */
        if ((v&8) && !(f->m[0x45]&8)) {
            int dir=(v&4)?-1:1;
            int old=f->position;
            f->position+=dir;
            /* At the inner stop the initial sensor test may step one
               phase into the guard band. Keep host motion in range. */
            if (old>=0 && old<=958 && f->position>=0 && f->position<=958) f->motion+=dir;
        }
        f->ready=(v>>1)&1;
        break;
    default: break;
    }
    f->m[a]=v;
}
static uint16_t r16(struct mini_fw *f,uint16_t a)
{
    uint16_t h=rd(f,a);
    return (uint16_t)((h<<8)|rd(f,(uint16_t)(a+1)));
}
static void w16(struct mini_fw *f,uint16_t a,uint16_t v)
{
    wr(f,a,(uint8_t)(v>>8)); wr(f,(uint16_t)(a+1),(uint8_t)v);
}
static uint16_t fetch16(struct mini_fw *f)
{
    uint16_t a=f->pc; f->pc+=2; return r16(f,a);
}
static void push(struct mini_fw *f,uint8_t v) {wr(f,f->sp--,v);}
static uint8_t pop(struct mini_fw *f) {return rd(f,++f->sp);}
static void push16(struct mini_fw *f,uint16_t v) {push(f,(uint8_t)v);push(f,(uint8_t)(v>>8));}
static uint16_t pop16(struct mini_fw *f)
{
    uint16_t h=pop(f); return (uint16_t)((h<<8)|pop(f));
}
static uint16_t regd(struct mini_fw *f) {return (uint16_t)((f->a<<8)|f->b);}
static void setd(struct mini_fw *f,uint16_t v) {f->a=(uint8_t)(v>>8);f->b=(uint8_t)v;}
static void nz(struct mini_fw *f,uint16_t v,unsigned sign)
{
    f->cc=(uint8_t)((f->cc&~(N|Z|V)) | (!v?Z:0) | (v&sign?N:0));
}
static uint16_t alu(struct mini_fw *f,unsigned a,unsigned b,int sub,int word)
{
    unsigned sign=word?32768:128;
    unsigned r=sub?a-b:a+b;
    uint16_t val=(uint16_t)(r&(2*sign-1));
    nz(f,val,sign);
    if (((a^val)&(a^(sub?b:~b))&sign)!=0) f->cc|=V;
    f->cc=(uint8_t)((f->cc&~C)|((r&(2*sign))?C:0));
    if(!sub && !word)f->cc=(uint8_t)((f->cc&~H)|(((a^b^r)&16)?H:0));
    return val;
}
static void interrupt(struct mini_fw *f,uint16_t vector)
{
    push16(f,f->pc);push16(f,f->x);push(f,f->a);push(f,f->b);push(f,f->cc);
    f->cc|=I;f->pc=r16(f,vector);
}
static int branch(uint8_t cc,unsigned op)
{
    int lt=!!(cc&N)!=!!(cc&V);
    switch(op) {
    case 0x20:return 1;
    case 0x21:return 0;
    case 0x22:return !(cc&(C|Z));
    case 0x23:return !!(cc&(C|Z));
    case 0x24:return !(cc&C);
    case 0x25:return !!(cc&C);
    case 0x26:return !(cc&Z);
    case 0x27:return !!(cc&Z);
    case 0x28:return !(cc&V);
    case 0x29:return !!(cc&V);
    case 0x2a:return !(cc&N);
    case 0x2b:return !!(cc&N);
    case 0x2c:return !lt;
    case 0x2d:return lt;
    case 0x2e:return !lt&&!(cc&Z);
    default:return lt||(cc&Z);
    }
}
static unsigned execute(struct mini_fw *f)
{
    if (!(f->cc&I)) {
        uint8_t t=f->m[8];
        if ((t&0x90)==0x90) {interrupt(f,0xfff6);return 12;}
        if ((t&0x48)==0x48) {interrupt(f,0xfff4);return 12;}
    }
    /* Direct fatal jumps from the recalibration path also enter the
       same handler as SWI. Offset codes by one so zero means no fault. */
    if (f->pc==0x1ee4) f->fault=f->a+1;
    const unsigned op=rd(f,f->pc++);
    if (op>=0x20 && op<=0x2f) {
        int8_t delta=(int8_t)rd(f,f->pc++);
        if(branch(f->cc,op)) f->pc=(uint16_t)(f->pc+delta);
        return 3;
    }
    if (op>=0x80 && op!=0x8d) {
        unsigned mode=(op>>4)&3, r=op&15, group=op>=0xc0;
        unsigned word=r==3 || r>=12;
        uint8_t *acc=group?&f->b:&f->a;
        uint16_t addr=0,val;
        unsigned cost=mode<3 ? 2+mode : 4;
        switch(mode) {
        case 0: addr=f->pc; f->pc+=(uint16_t)(word?2:1);break;
        case 1: addr=rd(f,f->pc++);break;
        case 2: addr=(uint16_t)(f->x+rd(f,f->pc++));break;
        case 3: addr=fetch16(f);break;
        }
        if (r==13 && !group) { push16(f,f->pc);f->pc=addr;return cost+2; }
        if (r==7) {wr(f,addr,*acc);nz(f,*acc,128);return cost;}
        if (r==13 || r==15) {
            val=r==13 ? regd(f) : group ? f->x : f->sp;
            w16(f,addr,val);nz(f,val,32768);return cost+1;
        }
        val=word ? r16(f,addr) : rd(f,addr);
        switch (r) {
        case 0: *acc=(uint8_t)alu(f,*acc,val,1,0);return cost;
        case 1: alu(f,*acc,val,1,0);return cost;
        case 3: setd(f,alu(f,regd(f),val,!group,1));return cost+2;
        case 4: *acc&=(uint8_t)val;break;
        case 5: nz(f,*acc&val,128);return cost;
        case 6: *acc=(uint8_t)val;break;
        case 8: *acc^=(uint8_t)val;break;
        case 10:*acc|=(uint8_t)val;break;
        case 11:*acc=(uint8_t)alu(f,*acc,val,0,0);return cost;
        case 12:if(!group){alu(f,f->x,val,1,1);return cost+2;}
                setd(f,val);nz(f,val,32768);return cost+1;
        case 14:if(group)f->x=val;else f->sp=val;nz(f,val,32768);return cost+1;
        default: f->status=1;return 1;
        }
        nz(f,*acc,128);return cost;
    }
    uint8_t *reg=op>=0x50 ? &f->b : &f->a;
    switch (op) {
    case 1:return 2;
    case 4: {
        uint16_t v=regd(f);
        f->cc=(uint8_t)((f->cc&~(N|Z|V|C)) | (v&1?C|V:0) | (v<2?Z:0));
        setd(f,v>>1);return 3;
    }
    case 8: case 9:f->x=(uint16_t)(f->x+(op==8?1:-1));f->cc=(uint8_t)((f->cc&~Z)|(!f->x?Z:0));return 3;
    case 12:f->cc&=~C;return 2;
    case 13:f->cc|=C;return 2;
    case 14:f->cc&=~I;return 2;
    case 15:f->cc|=I;return 2;
    case 0x11:alu(f,f->a,f->b,1,0);return 2;
    case 0x16:f->b=f->a;nz(f,f->b,128);return 2;
    case 0x17:f->a=f->b;nz(f,f->a,128);return 2;
    case 0x32:f->a=pop(f);return 4;
    case 0x33:f->b=pop(f);return 4;
    case 0x36:push(f,f->a);return 3;
    case 0x37:push(f,f->b);return 3;
    case 0x38:f->x=pop16(f);return 5;
    case 0x39:f->pc=pop16(f);return 5;
    case 0x3a:f->x+=f->b;return 3;
    case 0x3b:f->cc=pop(f);f->b=pop(f);f->a=pop(f);f->x=pop16(f);f->pc=pop16(f);return 10;
    case 0x3c:push16(f,f->x);return 4;
    case 0x3d:setd(f,(uint16_t)(f->a*f->b));f->cc=(uint8_t)((f->cc&~C)|((f->b>>7)&1));return 10;
    case 0x3f:interrupt(f,0xfffa);return 12;
    case 0x44: case 0x54:{
        int bit=*reg&1;*reg>>=1;nz(f,*reg,128);
        f->cc=(uint8_t)((f->cc&~C) | (bit?C|V:0));return 2;
    }
    case 0x48:case 0x58:*reg=(uint8_t)alu(f,*reg,*reg,0,0);return 2;
    case 0x4a:case 0x5a:case 0x4c:case 0x5c:case 0x7a:case 0x7c:{
        uint16_t addr=op>=0x70?fetch16(f):0;
        uint8_t v=op>=0x70?rd(f,addr):*reg;
        int dec=(op&15)==10;
        v=(uint8_t)(v+(dec?-1:1));nz(f,v,128);
        if(v==(dec?127:128))f->cc|=V;
        if(op>=0x70)wr(f,addr,v);else *reg=v;
        return op>=0x70?6:2;
    }
    case 0x4d:case 0x5d:nz(f,*reg,128);f->cc&=~C;return 2;
    case 0x4f:case 0x5f:case 0x7f:
        if(op==0x7f)wr(f,fetch16(f),0);else *reg=0;
        nz(f,0,128);f->cc&=~C;return op==0x7f?6:2;
    case 0x7e:f->pc=fetch16(f);return 3;
    case 0x8d:{int8_t d=(int8_t)rd(f,f->pc++);push16(f,f->pc);f->pc=(uint16_t)(f->pc+d);return 6;}
    default:f->status=1;return 1;
    }
}

void mini_fw_reset(struct mini_fw *f)
{
    if (!f) return;
    memset((unsigned char *)f+sizeof(f->rom),0,sizeof(*f)-sizeof(f->rom));
    f->cc=I;
    f->pc=r16(f,0xfffe);
    f->reset_latch=0x80;
    f->compare=65535;
}

struct mini_fw *mini_fw_create(const char *profile,const unsigned char *rom,unsigned size)
{
    if (!profile || strcmp(profile,"miniscribe-4020") || !rom || size!=2048) return NULL;
    /* Confirm reset target and revision, leaving the ROM checksum for
       the firmware's own power-on self-test. */
    if (rom[2046]!=0x18 || rom[2047]!=0x00 ||
        memcmp(rom+0x7eb,"\x04\x02\x16\x12",4)) return NULL;
    struct mini_fw *f=malloc(sizeof(*f));
    if (f) {
        memcpy(f->rom,rom,size);
        mini_fw_reset(f);
    }
    return f;
}

struct mini_fw *mini_fw_clone(const struct mini_fw *f)
{
    if (!f) return NULL;
    struct mini_fw *copy=malloc(sizeof(*copy));
    if(copy) memcpy(copy,f,sizeof(*copy));
    return copy;
}

void mini_fw_destroy(struct mini_fw *f) { free(f); }

void mini_fw_tick(struct mini_fw *f,struct drive_fw_io *io)
{
    if (!f || !io || !io->rate) return;
    f->motion=0;
    if (!io->powered && f->powered) mini_fw_reset(f);
    if (io->powered && !f->powered) {
        f->position=io->cylinder>479 ? 958 : (int)(2*io->cylinder);
        f->strap=0x30^(((8u-(unsigned)f->position)&7u)<<3);
        f->powered=1;
    }
    if(f->powered && !f->status) {
        if(io->step && f->ready) {
            f->inward=!!io->inward;
            f->step_count=(f->step_count+1)&63;
            f->seek_latch=0;
        }
        if(io->index) f->pulse=io->rate/10000+1;
        else if(f->pulse)--f->pulse;
        if(f->index!=!!f->pulse) {
            f->index=!!f->pulse;
            if(f->index==!!(f->m[8]&2)) {
                f->capture=f->timer;f->m[8]|=0x80;f->flags_read&=~0x80;
            }
        }
        f->budget+=1000000;
        while (f->budget>0 && !f->status) {
            unsigned n=execute(f);
            f->budget-=(int64_t)n*io->rate; f->cycles+=n;
            unsigned d=(uint16_t)(f->compare-f->timer);
            if(d && d<=n) {f->m[8]|=0x40;f->flags_read&=~0x40;}
            if(f->timer+n>65535) {f->m[8]|=0x20;f->flags_read&=~0x20;}
            f->timer=(uint16_t)(f->timer+n);
        }
    }
    io->motor=f->powered;io->ready=f->ready;io->seek_complete=f->ready&&f->seek_latch;
    io->motion=f->motion;io->steps_per_track=2;io->phase=(unsigned)f->position&7;
    io->pc=f->pc;io->cycles=f->cycles;io->status=f->status;io->fault=f->fault;
}

double mini_fw_rpm_factor(const struct mini_fw *f)
{
    /* The board drives the motor via OC1. At $1898 the MCU commands
       continuous acceleration, then removes current at $18f1. Once
       input capture and compare interrupts are enabled it uses a 1 kHz
       PWM loop. Hand regulation over to the spindle model in that mode.
       7% unloaded speed margin is an estimate, not a firmware constant. */
    if (!f || !f->powered || f->fault || f->status) return 0.0;
    if (f->m[8]&0x18) return 1.0;
    if (!(f->m[0x45]&1)) return 0.0;
    return (f->m[8]&1) ? 0.0 : 1.07;
}
