/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * C166 instruction interpreter. Encoding and condition codes follow
 * Infineon C166 Family Instruction Set, V2.0 (March 2001).
 * Physical addresses below are byte addresses. The short-register and
 * bit-addressing paths bypass DPP translation, including inside EXTP/S.
 * Timing uses minimum CPU clocks from table 11, without pipeline hazards,
 * external wait states, bus contention or the hardware jump cache.
 */
#include "ps_c166.h"
#include <string.h>

enum { N=1, C=2, V=4, Z=8, E=16, IEN=0x800, SGTDIS=0x800 };
enum { SEGMENT=1, PAGE=2, EXTR=4 };

void
ps_c166_reset(ps_c166 *c)
{
    memset(c,0,sizeof(*c));
    c->cp = c->sp = c->stkun = 0xfc00;
    c->stkov = 0xfa00;
    c->dpp[1]=1; c->dpp[2]=2; c->dpp[3]=3;
}

static uint16_t *
special(ps_c166 *c, uint32_t a)
{
    if (a >= 0xfe00 && a < 0xfe08)
        return &c->dpp[(a-0xfe00)>>1];
    switch (a) {
        case 0xfe08: return &c->csp;
        case 0xfe0c: return &c->mdh;
        case 0xfe0e: return &c->mdl;
        case 0xfe10: return &c->cp;
        case 0xfe12: return &c->sp;
        case 0xfe14: return &c->stkov;
        case 0xfe16: return &c->stkun;
        case 0xff0e: return &c->mdc;
        case 0xff10: return &c->psw;
        case 0xff12: return &c->syscon;
        default: return NULL;
    }
}

static uint16_t
read_special(ps_c166 *c, const ps_c166_bus *bus, uint32_t a, unsigned bytes)
{
    uint16_t *p, value;
    p=special(c,a&~1u);
    if (p==&c->mdl) c->mdc&=~0x10;
    if (p) value=*p;
    else if ((a&~1u)==0xff1c) value=0;
    else if ((a&~1u)==0xff1e) value=0xffff;
    else return bus->read(bus->user,a,bytes,0)&(bytes==1 ? 255u : 65535u);
    return bytes==1 ? (value>>((a&1)*8))&255 : value;
}

static void
write_special(ps_c166 *c, const ps_c166_bus *bus, uint32_t a, unsigned bytes, uint16_t v)
{
    uint16_t *p;
    if ((a&~3u)==0xff1c) return;
    p=special(c,a&~1u);
    if (!p) { bus->write(bus->user,a,bytes,v); return; }
    if (bytes==1) v=(a&1) ? ((*p&255)|(v<<8)) : ((*p&0xff00)|v);
    if (a>=0xfe00 && a<0xfe08) v&=1023;
    if (p==&c->csp) return; /* Only control transfers write CSP. */
    if (p==&c->mdh || p==&c->mdl) c->mdc|=0x10;
    if (p==&c->mdc) v&=255;
    if (p==&c->cp || p==&c->sp || p==&c->stkov || p==&c->stkun) v=(v&0xffe)|0xf000;
    if (p==&c->cp && !(v&0xe00)) v|=0xc00;
    *p=v;
}

/* Keep common RAM/register and external accesses out of the SFR decoder. */
static inline uint16_t
read_data(ps_c166 *c, const ps_c166_bus *bus, uint32_t a, unsigned bytes)
{
    if (c->fault) return 0;
    if (bytes==2 && (a&1)) { c->fault=PS_C166_ALIGNMENT; return 0; }
    if (a-0xf600u<2048) {
        uint16_t value=c->ram[(a-0xf600u)>>1];
        return bytes==2 ? value : (value>>((a&1)*8))&255;
    }
    if (a-0xfe00u<512) return read_special(c,bus,a,bytes);
    return bus->read(bus->user,a,bytes,0)&(bytes==1 ? 255u : 65535u);
}

static inline void
write_data(ps_c166 *c, const ps_c166_bus *bus, uint32_t a, unsigned bytes, uint16_t v)
{
    if (c->fault) return;
    if (bytes==2 && (a&1)) { c->fault=PS_C166_ALIGNMENT; return; }
    if (bytes==1) v&=255;
    if (a-0xf600u<2048) {
        uint16_t *p=&c->ram[(a-0xf600u)>>1];
        if (bytes==1) v=(a&1) ? ((*p&255)|(v<<8)) : ((*p&0xff00)|v);
        *p=v;
    } else if (a-0xfe00u<512) write_special(c,bus,a,bytes,v);
    else bus->write(bus->user,a,bytes,v);
}

static uint32_t
address(const ps_c166 *c, uint16_t offset)
{
    if (c->prefix & SEGMENT) return ((uint32_t)(c->ext&255)<<16)|offset;
    unsigned page=(c->prefix&PAGE) ? (c->ext&1023) : c->dpp[offset>>14];
    return (page<<14)|(offset&0x3fff);
}

static uint16_t
short_reg(const ps_c166 *c, unsigned id, unsigned bytes)
{
    if (id>=0xf0) return c->cp+(id&15)*bytes;
    return ((c->prefix&EXTR) ? 0xf000 : 0xfe00)+2*id;
}

static uint16_t
bit_reg(const ps_c166 *c, unsigned id)
{
    return id<0x80 ? 0xfd00+id*2 : short_reg(c,id,2);
}

/* A GPR index always addresses the active internal register window.
 * The low bit of a byte register index selects the high or low half. */
static inline uint16_t
reg_get(const ps_c166 *c, unsigned n, unsigned bytes)
{
    if (bytes==2) return ps_c166_reg(c,n);
    return (ps_c166_reg(c,n>>1)>>((n&1)*8))&255;
}

static inline void
reg_set(ps_c166 *c, unsigned n, unsigned bytes, uint16_t v)
{
    unsigned reg=bytes==1 ? (n>>1) : n;
    uint16_t *p=&c->ram[(((c->cp-0xf600u)>>1)+reg)&1023];
    if (bytes==1) v=(n&1) ? ((*p&255)|(v<<8)) : ((*p&0xff00)|(v&255));
    *p=v;
}

static void
push(ps_c166 *c, const ps_c166_bus *bus, uint16_t v)
{
    c->sp-=2;
    write_data(c,bus,c->sp,2,v);
}

static uint16_t
pop(ps_c166 *c, const ps_c166_bus *bus)
{
    uint16_t value=read_data(c,bus,c->sp,2);
    c->sp+=2;
    return value;
}

static void
enter(ps_c166 *c, const ps_c166_bus *bus, unsigned vector)
{
    push(c,bus,c->psw);
    if (!(c->syscon&SGTDIS)) push(c,bus,c->csp);
    push(c,bus,c->ip);
    c->csp=0;
    c->ip=vector*4;
    c->halted=0;
}

unsigned
ps_c166_interrupt(ps_c166 *c,const ps_c166_bus *bus,unsigned vector,unsigned priority)
{
    if (c->fault || c->range || !(c->psw&IEN) || priority<=(unsigned)(c->psw>>12)
        || priority>15 || vector>255) return 0;
    enter(c,bus,vector);
    c->psw=(c->psw&0xfff)|(priority<<12);
    c->cycles+=10;
    return 10;
}

static int
condition(unsigned psw, unsigned cc)
{
    int less=!!(psw&N)!=!!(psw&V);
    switch (cc) {
        case 0: return 1;
        case 1: return !(psw&(Z|E));
        case 2: return psw&Z;
        case 3: return !(psw&Z);
        case 4: return psw&V;
        case 5: return !(psw&V);
        case 6: return psw&N;
        case 7: return !(psw&N);
        case 8: return psw&C;
        case 9: return !(psw&C);
        case 10: return !(psw&Z) && !less;
        case 11: return (psw&Z) || less;
        case 12: return less;
        case 13: return !less;
        case 14: return !(psw&(Z|C));
        default: return psw&(Z|C);
    }
}

static void
flags(ps_c166 *c, unsigned f)
{
    c->psw=(c->psw&~31u)|f;
}

static unsigned
nz(unsigned v, unsigned sign)
{
    return (!v ? Z : 0)|((v&sign) ? N : 0);
}

static void
move_flags(ps_c166 *c, unsigned v, unsigned bytes)
{
    unsigned sign=(bytes==2) ? 32768 : 128;
    flags(c,(c->psw&(V|C))|nz(v,sign)|(v==sign ? E : 0));
}

static uint16_t
alu(ps_c166 *c, unsigned op, unsigned x, unsigned y, unsigned bytes)
{
    unsigned sign=bytes==1 ? 128 : 32768, mask=2*sign-1;
    unsigned carry=(op==1 || op==3) && (c->psw&C);
    unsigned result, f=y==sign ? E : 0;
    if (op<=4) {
        int sub=op>=2;
        result=sub ? x-y-carry : x+y+carry;
        if (result>mask) f|=C;
        if ((x^result)&(sub ? (x^y) : ~(x^y))&sign) f|=V;
    } else result=op==5 ? x^y : (op==6 ? x&y : x|y);
    result&=mask;
    f|=nz(result,sign);
    if ((op==1 || op==3) && !(c->psw&Z)) f&=~Z;
    flags(c,f);
    return result;
}

static inline uint16_t
fetch(ps_c166 *c, const ps_c166_bus *bus)
{
    uint32_t pc=ps_c166_pc(c);
    c->ip+=2;
    if (pc>=0xf600 && pc<0xfe00) return c->ram[(pc-0xf600)>>1];
    if (bus->flash) {
        uint32_t offset=pc>=bus->mirror ? pc-bus->mirror : pc;
        if (offset+1<bus->flash_limit)
            return bus->flash[offset]|((uint16_t)bus->flash[offset+1]<<8);
    }
    return bus->read(bus->user,pc,2,1);
}

/* Internal RAM is shared by the register windows, stack and general data.
 * Use the same accessors for short registers and memory destinations. */
#define R(i)       ps_c166_reg(c,(i))
#define G(i,size)  ((uint16_t)(c->cp+(i)*(size)))
#define RD(a,size) read_data(c,bus,(a),(size))
#define WR(a,size,v) write_data(c,bus,(a),(size),(v))

unsigned
ps_c166_step(ps_c166 *c, const ps_c166_bus *bus)
{
    if (c->fault || c->halted) return 0;
    if (c->ip&1) { c->fault=PS_C166_ALIGNMENT; return 0; }
    uint16_t pc=c->ip, seg=c->csp;
    c->opcode=fetch(c,bus);
    unsigned op=c->opcode&255, b=c->opcode>>8;
    unsigned hi=op>>4, lo=op&15, n=b>>4, m=b&15;
    unsigned size=(op&1) ? 1 : 2;
    unsigned clocks=2;
    uint32_t dst, src;
    unsigned x, y, result, mask;
    uint16_t w;
    if (hi<8 && lo<=9) {
        /* Arithmetic and logic share the addressing modes. */
        switch (lo>>1) {
            case 0:
                y=reg_get(c,m,size);
                goto alu_reg;
            case 1:
                dst=short_reg(c,b,size);
                y=RD(address(c,fetch(c,bus)),size);
                break;
            case 2:
                if (hi==4) goto invalid;
                dst=address(c,fetch(c,bus));
                y=RD(short_reg(c,b,size),size);
                break;
            case 3:
                dst=short_reg(c,b,size);
                y=fetch(c,bus)&(size==1 ? 255 : 65535);
                break;
            default:
                y=m;
                if (m>=8) {
                    unsigned r=m&3;
                    y=RD(address(c,R(r)),size);
                    if (c->fault) goto stopped;
                    if (m>=12) reg_set(c,r,2,R(r)+size);
                }
alu_reg:
                result=alu(c,hi,reg_get(c,n,size),y,size);
                if (hi!=4) reg_set(c,n,size,result);
                goto done;
        }
        x=RD(dst,size);
        result=alu(c,hi,x,y,size);
        if (hi!=4) WR(dst,size,result);
    } else if (lo==13) {
        if (condition(c->psw,hi)) { c->ip+=2*(int8_t)b; clocks=4; }
    } else if (lo>=14) {
        dst=bit_reg(c,b);
        x=RD(dst,2);
        mask=1u<<hi;
        flags(c,(x&mask) ? N : Z);
        WR(dst,2,lo==14 ? x&~mask : x|mask);
    } else if (lo==10) {
        w=fetch(c,bus);
        if (hi>=12) {
            if ((hi&1) || condition(c->psw,n)) {
                if (hi==13) push(c,bus,c->csp);
                if (hi<14) push(c,bus,c->ip);
                if (hi&1) c->csp=b;
                c->ip=w;
                clocks=4;
            }
        } else {
            src=bit_reg(c,b);
            y=RD(src,2);
            mask=1u<<(w>>12);
            unsigned q=!!(y&mask);
            if (hi<2) {
                unsigned clear=hi ? (w&0xff00) : (w&255);
                unsigned set=hi ? ((w&255)<<8) : (w>>8);
                result=(y&~clear)|set;
                flags(c,nz(result,0x8000));
                WR(src,2,result);
            } else if (hi<8) {
                dst=bit_reg(c,w&255);
                x=src==dst ? y : RD(dst,2);
                mask=1u<<((w>>8)&15);
                unsigned z=!!(x&mask);
                if (hi==3 || hi==4) flags(c,q ? N : Z);
                else flags(c,((z|q) ? V : Z)|((z&q) ? C : 0)|((z^q) ? N : 0));
                if (hi!=2) {
                    result=hi==3 ? !q : hi==4 ? q : hi==5 ? z|q : hi==6 ? z&q : z^q;
                    WR(dst,2,result ? x|mask : x&~mask);
                }
            } else if (q!=(hi&1)) {
                if (hi>=10) WR(src,2,y^mask);
                c->ip+=2*(int8_t)w;
                clocks=4;
            }
        }
    } else if (hi>=8 && hi<12 && (lo==0 || lo==2 || lo==6)) {
        x=R(m);
        y=lo==0 ? n : fetch(c,bus);
        if (lo==2) y=RD(address(c,y),2);
        alu(c,4,x,y,2);
        if (!c->fault) reg_set(c,m,2,hi<10 ? x+1+(hi&1) : x-1-(hi&1));
    } else if (hi>=8 && hi<12 && lo==1) {
        size=hi>=10 ? 1 : 2;
        x=reg_get(c,n,size);
        result=(hi&1) ? alu(c,5,size==1 ? 255 : 65535,x,size) : alu(c,2,0,x,size);
        reg_set(c,n,size,result);
    } else switch (op) {
        case 0xe0: case 0xe1: y=n; n=m; goto move_reg;
        case 0xf0: case 0xf1: y=reg_get(c,m,size); goto move_reg;
        case 0xe6: case 0xe7:
            dst=short_reg(c,b,size);
            y=fetch(c,bus)&(size==1 ? 255 : 65535);
            goto move;
        case 0xf2: case 0xf3:
            src=address(c,fetch(c,bus));
            y=RD(src,size);
            if (b>=0xf0) { n=m; goto move_reg; }
            dst=short_reg(c,b,size);
            goto move;
        case 0xf6: case 0xf7:
            dst=address(c,fetch(c,bus));
            y=b>=0xf0 ? reg_get(c,m,size) : RD(short_reg(c,b,size),size);
            goto move;
        case 0xa8: case 0xa9: case 0x98: case 0x99:
            y=RD(address(c,R(m)),size);
            if (hi==9 && !c->fault) reg_set(c,m,2,R(m)+size);
            goto move_reg;
        case 0xb8: case 0xb9: case 0x88: case 0x89:
            y=reg_get(c,n,size);
            if (hi==8) reg_set(c,m,2,R(m)-size);
            dst=address(c,R(m));
            goto move;
        case 0xc8: case 0xc9: case 0xd8: case 0xd9: case 0xe8: case 0xe9:
            dst=address(c,R(n));
            y=RD(address(c,R(m)),size);
            if (c->fault) goto stopped;
            if (hi==13) reg_set(c,n,2,R(n)+size);
            if (hi==14) reg_set(c,m,2,R(m)+size);
            goto move;
        case 0x84: case 0xa4: case 0x94: case 0xb4:
            size=hi>=10 ? 1 : 2;
            x=address(c,fetch(c,bus));
            y=address(c,R(m));
            dst=(hi&1) ? x : y;
            src=(hi&1) ? y : x;
            y=RD(src,size);
            goto move;
        case 0xc4: case 0xd4: case 0xe4: case 0xf4:
            size=hi>=14 ? 1 : 2;
            w=fetch(c,bus);
            dst=address(c,R(m)+w);
            if (hi&1) {
                clocks=4;
                y=RD(dst,size);
                goto move_reg;
            }
            y=reg_get(c,n,size);
move:
            if (c->fault) goto stopped;
            move_flags(c,y,size);
            WR(dst,size,y);
            break;
move_reg:
            if (c->fault) goto stopped;
            move_flags(c,y,size);
            reg_set(c,n,size,y);
            break;
        case 0xc0: case 0xc2: case 0xc5: case 0xd0: case 0xd2: case 0xd5:
            w=lo ? fetch(c,bus) : 0;
            src=!lo ? G(n,1) : lo==2 ? address(c,w) : short_reg(c,b,1);
            dst=!lo ? G(m,2) : lo==2 ? short_reg(c,b,2) : address(c,w);
            y=RD(src,1);
            if (hi==13 && (y&128)) y|=0xff00;
            flags(c,(c->psw&(V|C))|nz(y,0x8000));
            WR(dst,2,y);
            break;
        case 0xd1: case 0xdc: case 0xd7:
            c->range=2+(n&3); /* Includes the current instruction. */
            c->prefix=(b&128) ? EXTR : 0;
            if (op!=0xd1) {
                c->ext=op==0xdc ? R(m) : fetch(c,bus);
                c->prefix|=(b&64) ? PAGE : SEGMENT;
            }
            break;
        case 0xec:
            y=RD(short_reg(c,b,2),2);
            move_flags(c,y,2);
            push(c,bus,y);
            break;
        case 0xfc:
            y=pop(c,bus);
            move_flags(c,y,2);
            WR(short_reg(c,b,2),2,y);
            break;
        case 0xc6: case 0xd6:
            dst=short_reg(c,b,2);
            w=fetch(c,bus);
            y=op==0xc6 ? w : RD(address(c,w),2);
            push(c,bus,RD(dst,2));
            WR(dst,2,y);
            break;
        case 0x9b:
            enter(c,bus,b>>1);
            clocks=4;
            break;
        case 0x9c: case 0xab:
            if (condition(c->psw,n)) {
                y=R(m);
                if (op==0xab) push(c,bus,c->ip);
                c->ip=y;
                clocks=4;
            }
            break;
        case 0xbb:
            push(c,bus,c->ip);
            c->ip+=2*(int8_t)b;
            clocks=4;
            break;
        case 0xe2:
            w=fetch(c,bus);
            y=RD(short_reg(c,b,2),2);
            move_flags(c,y,2);
            push(c,bus,y);
            push(c,bus,c->ip);
            c->ip=w;
            clocks=4;
            break;
        case 0xcb: case 0xdb: case 0xeb: case 0xfb:
            c->ip=pop(c,bus);
            if (op==0xdb || (op==0xfb && !(c->syscon&SGTDIS))) c->csp=pop(c,bus)&255;
            if (op==0xfb) c->psw=pop(c,bus);
            if (op==0xeb) {
                y=pop(c,bus);
                move_flags(c,y,2);
                WR(short_reg(c,b,2),2,y);
            }
            clocks=4;
            break;
        case 0xcc: break;
        case 0x87: case 0x97: case 0xa5: case 0xb5: case 0xa7: case 0xb7:
            w=fetch(c,bus);
            if (b!=(op^255) || w!=op*257) goto invalid;
            if (op==0x87 || op==0x97) c->halted=1;
            if (op==0xa5) c->watchdog_off=1;
            if (op==0xb5) c->initialized=1;
            if (op==0xb7) c->fault=PS_C166_RESET;
            break;
        case 0x0c: case 0x1c: case 0x2c: case 0x3c: case 0x4c: case 0x5c:
        case 0x6c: case 0x7c: case 0xac: case 0xbc: {
            unsigned kind=hi>>1, count=(hi&1) ? n : (R(m)&15);
            unsigned f=0;
            n=(hi&1) ? m : n;
            x=R(n);
            result=x;
            if (count && (kind==0 || kind==2)) {
                if (x&(1u<<(16-count))) f|=C;
                result=(x<<count)&0xffff;
                if (kind==0) result|=x>>(16-count);
            } else if (count) {
                mask=1u<<(count-1);
                if (x&mask) f|=C;
                if (x&(mask-1)) f|=V;
                result=x>>count;
                if (kind==1) result|=(x<<(16-count))&65535;
                if (kind==5 && (x&32768)) result|=(65535u<<(16-count))&65535;
            }
            flags(c,f|nz(result,0x8000));
            reg_set(c,n,2,result);
            break;
        }
        case 0x2b:
            x=R(m);
            result=0;
            while (x && !(x&32768)) { result++; x<<=1; }
            flags(c,x ? 0 : Z);
            reg_set(c,n,2,result);
            break;
        case 0x0b: case 0x1b: {
            int overflow;
            if (!hi) {
                int32_t product=(int16_t)R(n)*(int16_t)R(m);
                overflow=product<INT16_MIN || product>INT16_MAX;
                result=(uint32_t)product;
            } else {
                result=(uint32_t)R(n)*R(m);
                overflow=result>UINT16_MAX;
            }
            c->mdh=result>>16;
            c->mdl=result;
            c->mdc|=0x10;
            flags(c,nz(result,0x80000000u)|(overflow ? V : 0));
            clocks=10;
            break;
        }
        case 0x4b: case 0x5b: case 0x6b: case 0x7b: {
            int64_t dividend=c->mdl, divisor=R(m);
            if (hi>=6) dividend|=(uint32_t)c->mdh<<16;
            if (!(hi&1)) {
                dividend=hi>=6 ? (int32_t)dividend : (int16_t)dividend;
                divisor=(int16_t)divisor;
            }
            c->mdc|=0x10;
            if (!divisor) flags(c,V);
            else {
                int64_t q=dividend/divisor;
                int overflow=(hi&1) ? q>UINT16_MAX : q<INT16_MIN || q>INT16_MAX;
                c->mdl=(uint16_t)q;
                c->mdh=(uint16_t)(dividend%divisor);
                flags(c,nz(c->mdl,0x8000)|(overflow ? V : 0));
            }
            clocks=20;
            break;
        }
        default:
invalid:
            c->fault=PS_C166_BAD_OPCODE;
    }
stopped:
    if (c->fault) {
        c->ip=pc;
        c->csp=seg;
        return 0;
    }
done:
    if (c->range && !--c->range) c->prefix=0;
    c->cycles+=clocks;
    c->instructions++;
    return clocks;
}
