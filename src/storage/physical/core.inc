/* SPDX-License-Identifier: GPL-2.0-or-later
 * Compact instruction interpreter for NMOS 6502 and Rockwell bit ops.
 * Device access is instruction-granular. Stop on unknown opcodes. */
enum { C=1, Z=2, I=4, D=8, B=16, F=32, V=64, N=128 };
static uint8_t fetch(cpu *s) { uint16_t a=s->pc++; return rd(s,a); }
static uint16_t word(cpu *s) { unsigned l=fetch(s); return l+256u*fetch(s); }
static void push(cpu *s,int val){ wr(s,0x100+s->sp--,(uint8_t)val); }
static uint8_t pull(cpu *s){ return rd(s,0x100+(++s->sp)); }
static uint8_t nz(cpu *s,uint8_t v)
{
    s->p=(s->p&~(N|Z))|(v&N)|(v?0:Z);
    return v;
}
static void flag(cpu *s,int mask,int bit){ s->p=(s->p&~mask)|(bit?mask:0); }
static void compare(cpu *s,int a,int b){ flag(s,C,a>=b); nz(s,a-b); }
static void alu(cpu *s,int m,int sub)
{
    int a=s->a, carry=s->p&C;
    int rhs=sub?(m^255):m;
    int bin=a+rhs+carry;
    flag(s,V,(~(a^rhs)&(a^bin)&128));
    flag(s,C,bin>255);
    nz(s,bin);
    if(s->p&D) {
        if(sub) {
            if((a&15)-(m&15)+carry-1<0)bin-=6;
            if(!(s->p&C))bin-=96;
        }else{
            int lo=(a&15)+(m&15)+carry;
            if(lo>9)lo=((lo+6)&15)+16;
            int hi=(a&240)+(m&240)+lo;
            flag(s,N,hi&128);
            flag(s,V,~(a^m)&(a^hi)&128);
            bin=hi+(hi>=160?96:0);
            flag(s,C,bin>255);
        }
    }
    s->a=(uint8_t)bin;
}
static int branch(cpu *s,int yes)
{
    int off=(int8_t)fetch(s);
    if(!yes)return 2;
    uint16_t old=s->pc;
    s->pc+=off;
    return 3+((old^s->pc)>255);
}
static int interrupt(cpu *s,int brk)
{
    push(s,s->pc>>8); push(s,s->pc);
    push(s,s->p|F|(brk?B:0));
    s->p|=I;
    s->pc=rd(s,0xfffe)+256u*rd(s,0xffff);
    return 7;
}
static int instruction(cpu *s)
{
    uint8_t op=fetch(s), v;
    int a=0,base=0,t=0,x=0;
    unsigned group=op>>5, m=(op>>2)&7;
    if((op&15)==7 && s->board==251){
        a=fetch(s); int mask=1<<((op>>4)&7); v=rd(s,a);
        wr(s,a,(op&128)?(v|mask):(v&~mask)); return 5;
    }
    if((op&15)==15 && s->board==251){
        v=rd(s,fetch(s));return 3+branch(s,!!(v&(1<<((op>>4)&7)))==!!(op&128));
    }
    if((op&31)==16){
        static const int bits[]={N,V,C,Z};
        return branch(s,!!(s->p&bits[op>>6])==!!(op&32));
    }
    switch(op){
    case 0x00:s->pc++;return interrupt(s,1);
    case 0x08:push(s,s->p|B|F);return 3;
    case 0x28:s->p=pull(s)&~B;return 4;
    case 0x48:push(s,s->a);return 3;
    case 0x68:s->a=nz(s,pull(s));return 4;
    case 0x18:s->p&=~C;return 2;
    case 0x38:s->p|=C;return 2;
    case 0x58:s->p&=~I;return 2;
    case 0x78:s->p|=I;return 2;
    case 0xb8:s->p&=~V;return 2;
    case 0xd8:s->p&=~D;return 2;
    case 0xf8:s->p|=D;return 2;
    case 0x20:a=word(s);push(s,(s->pc-1)>>8);push(s,s->pc-1);s->pc=a;return 6;
    case 0x40:s->p=pull(s)&~B; a=pull(s);s->pc=a+256u*pull(s);return 6;
    case 0x60:a=pull(s);s->pc=1+a+256u*pull(s);return 6;
    case 0x4c:s->pc=word(s);return 3;
    case 0x6c:a=word(s);s->pc=rd(s,a)+256u*rd(s,(a&0xff00)|((a+1)&255));return 5;
    case 0x88:s->y=nz(s,s->y-1);return 2;
    case 0xc8:s->y=nz(s,s->y+1);return 2;
    case 0xca:s->x=nz(s,s->x-1);return 2;
    case 0xe8:s->x=nz(s,s->x+1);return 2;
    case 0x8a:s->a=nz(s,s->x);return 2;
    case 0x98:s->a=nz(s,s->y);return 2;
    case 0x9a:s->sp=s->x;return 2;
    case 0xba:s->x=nz(s,s->sp);return 2;
    case 0xaa:s->x=nz(s,s->a);return 2;
    case 0xa8:s->y=nz(s,s->a);return 2;
    case 0xea:return 2;
    }
    if((op&3)==3)goto fail;
    if((op&3)==0){
        switch(op){
        case 0x24:case 0x2c:case 0x84:case 0x8c:case 0x94:case 0xa0:
        case 0xa4:case 0xac:case 0xb4:case 0xbc:case 0xc0:case 0xc4:
        case 0xcc:case 0xe0:case 0xe4:case 0xec:break;
        default:goto fail;
        }
    }
    if((op&3)==2 && ((m==0&&group!=5)||(m==2&&group>=4)||m==4||m==6||(m==7&&group==4)))goto fail;
    if(op==0x89)goto fail;
    int rmw=(op&3)==2 && group!=4 && group!=5;
    int store=group==4;
    int accum=rmw&&m==2;
    int index=((op&3)==2 && (group==4||group==5))?s->y:s->x;
    switch(m){
    case 0:
        if((op&3)==1){
            x=(fetch(s)+s->x)&255;
            a=rd(s,x)+256u*rd(s,(x+1)&255); t=6;
        }else{a=s->pc++; t=2;}
        break;
    case 1:a=fetch(s);t=3;break;
    case 2:if(!accum)a=s->pc++;t=2;break;
    case 3:a=word(s);t=4;break;
    case 4:x=fetch(s);base=rd(s,x)+256u*rd(s,(x+1)&255);
        a=base+s->y;t=5+(store||((a^base)>255));break;
    case 5:a=(fetch(s)+index)&255;t=4;break;
    case 6:case 7:
        base=word(s);a=base+(m==6?s->y:index);
        t=4+(store||rmw||((a^base)>255));break;
    }
    if(store){
        wr(s,a,(op&3)==1?s->a:(op&3)==2?s->x:s->y);
        return t;
    }
    v=accum?s->a:rd(s,a);
    if((op&3)==1){
        switch(group){
        case 0:s->a=nz(s,s->a|v);break;
        case 1:s->a=nz(s,s->a&v);break;
        case 2:s->a=nz(s,s->a^v);break;
        case 3:alu(s,v,0);break;
        case 5:s->a=nz(s,v);break;
        case 6:compare(s,s->a,v);break;
        case 7:alu(s,v,1);break;
        }
    }else if((op&3)==0){
        if(group==1){s->p=(s->p&~(Z|V|N))|(v&(V|N))|((v&s->a)?0:Z);}
        else if(group==5)s->y=nz(s,v);
        else compare(s,group==6?s->y:s->x,v);
    }else if(group==5)s->x=nz(s,v);
    else{
        unsigned c=s->p&C;
        if(group<2){flag(s,C,v&128);v=(v<<1)|(group?c:0);}
        else if(group<4){flag(s,C,v&1);v=(v>>1)|(group==3?(c<<7):0);}
        else v+=group==6?-1:1;
        nz(s,v);
        if(accum)s->a=v;else{wr(s,a,v);t+=2;}
    }
    return t;
fail:
    s->status=0x100u|op;
    return 2;
}
