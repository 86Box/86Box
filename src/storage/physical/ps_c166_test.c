/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Standalone C166 core regression tests. Optional argument: B227 main.bin.
 * No disk images, board peripherals or third-party firmware required. */
#include "ps_c166.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr,"%d: %s failed\n",__LINE__,#expr); return 1; } } while (0)

static uint8_t mem[0x100000];
static uint16_t
get(void *u,uint32_t a,unsigned size,int fetch)
{
    (void)u;
    (void)fetch;
    if (a>=sizeof(mem)) return 0xffff;
    return mem[a]|(size==2 ? mem[a+1]<<8 : 0);
}

static void
put(void *u,uint32_t a,unsigned size,uint16_t v)
{
    (void)u;
    if (a>=sizeof(mem)) return;
    mem[a]=v;
    if (size==2) mem[a+1]=v>>8;
}

static const ps_c166_bus bus={NULL,get,put,NULL,0,0};

/* Check every pair of byte operands against signed and unsigned arithmetic
 * independently. ADDC/SUBC must accumulate Z across the whole word. */
static int
test_arithmetic(void)
{
    ps_c166 cpu;
    ps_c166_reset(&cpu);
    for (unsigned op=0;op<5;++op) {
        int chained=op==1 || op==3;
        put(NULL,0,2,0x101+(op<<4)); /* RL0, RH0 */
        for (int prev=0;prev<(chained ? 4 : 1);++prev) {
            for (int a=0;a<256;++a) for (int b=0;b<256;++b) {
                int delta=op<2 ? 1 : -1;
                int u=a+delta*(b+(prev&1));
                int s=(a>=128 ? a-256 : a)+delta*((b>=128 ? b-256 : b)+(prev&1));
                uint8_t r=(uint8_t)u;
                unsigned flags=(r>=128 ? 1 : 0) | (u<0 || u>255 ? 2 : 0)
                    | (s< -128 || s>127 ? 4 : 0) | (!r && (!chained || (prev&2)) ? 8 : 0)
                    | (b==128 ? 16 : 0);
                cpu.ip=0;
                cpu.psw=((prev&1)<<1)|((prev&2)<<2);
                cpu.ram[(cpu.cp-0xf600u)>>1]=(uint16_t)((b<<8)|a);
                CHECK(ps_c166_step(&cpu,&bus)==2);
                CHECK(cpu.psw==flags && ps_c166_reg(&cpu,0)==((b<<8)|(op==4 ? a : r)));
            }
        }
    }
    return 0;
}

static int
test_core(void)
{
    ps_c166 cpu;
#define STEP(word) do { put(NULL,ps_c166_pc(&cpu),2,word); \
    CHECK(ps_c166_step(&cpu,&bus)>0); } while (0)
#define LONG(word,data) do { put(NULL,ps_c166_pc(&cpu)+2,2,data); STEP(word); } while (0)
#define REG(n) ps_c166_reg(&cpu,n)
    ps_c166_reset(&cpu);
    LONG(0xf0e6,0x7fff); /* MOV R0,#7fff */
    STEP(0x0108);        /* ADD R0,#1 */
    CHECK(REG(0)==0x8000 && cpu.psw==5);
    LONG(0xf006,0x8000); /* ADD R0,#8000 */
    CHECK(!REG(0) && cpu.psw==30);
    STEP(0x1018);        /* ADDC R1,#0 */
    CHECK(REG(1)==1 && !cpu.psw);
    STEP(0x1228);        /* SUB R1,#2 */
    CHECK(REG(1)==0xffff && cpu.psw==3);
    STEP(0x1109);        /* ADDB RH0,#1 */
    CHECK(REG(0)==0x0100 && !cpu.psw);
    STEP(0x33d0);        /* MOVBS R3,RH1 */
    CHECK(REG(3)==0xffff && cpu.psw==1);
    STEP(0x33c0);
    CHECK(REG(3)==0xff && !cpu.psw);
    STEP(0x337c);
    CHECK(REG(3)==31 && cpu.psw==6);
    STEP(0x32e0);
    STEP(0x231b);
    CHECK(cpu.mdl==93 && !cpu.mdh && !cpu.psw && (cpu.mdc&16));
    LONG(0xf4f2,0xfe0e);
    CHECK(REG(4)==93 && !(cpu.mdc&16));
    STEP(0x225b);
    CHECK(cpu.mdl==31 && !cpu.mdh && !cpu.psw);
    STEP(0x222b);
    CHECK(REG(2)==14 && !cpu.psw);
    LONG(0xf30a,0x400f); /* BFLDL R3,#0f,#40 */
    CHECK(REG(3)==0x50);
    STEP(0xf34e);
    CHECK(REG(3)==0x40 && cpu.psw==1);
    LONG(0xf34a,0x62f2); /* BMOV R2.2,R3.6 */
    CHECK(REG(2)==14 && cpu.psw==1);
    LONG(0xf3aa,0x6001);
    CHECK(!REG(3));
    STEP(0x03e0);
    uint16_t zero_pc=cpu.ip;
    STEP(0x051d); /* cc_NET false on zero and on the end-of-table marker. */
    CHECK(cpu.ip==zero_pc+2);
    LONG(0xf3e6,0x8000);
    STEP(0x051d);
    CHECK(cpu.ip==zero_pc+8);

    /* Context windows alias ordinary RAM. */
    LONG(0x08e6,0xfa00);
    CHECK(!REG(0));
    LONG(0xf0f2,0xfc00);
    CHECK(REG(0)==0x0100);
    LONG(0x00e6,0x10);
    LONG(0xf0f6,0x1020);
    CHECK(get(NULL,0x41020,2,0)==0x0100);
    LONG(0x10d7,5); /* EXTS #5,#2 */
    LONG(0xf0f6,0x1234);
    LONG(0xf1f2,0x1234);
    CHECK(REG(1)==0x100 && get(NULL,0x51234,2,0)==0x100 && !cpu.range);
    LONG(0x40d7,0x14); /* EXTP #14h,#1 */
    LONG(0xf2f2,0x9234);
    CHECK(REG(2)==0x100);
    STEP(0x80d1);       /* EXTR #1 */
    LONG(0x01e6,0xffff);
    CHECK(get(NULL,0xf002,2,0)==65535 && cpu.dpp[1]==1);

    /* CALLS, nested priority and segmented return. */
    cpu.psw=0x800;
    uint16_t prev=cpu.ip;
    LONG(0x09da,0x3210);
    CHECK(ps_c166_pc(&cpu)==0x93210 && cpu.sp==0xfbfc);
    STEP(0x00d1);
    CHECK(!ps_c166_interrupt(&cpu,&bus,0x22,2));
    STEP(0x00cc);
    CHECK(ps_c166_interrupt(&cpu,&bus,0x22,2));
    CHECK(ps_c166_pc(&cpu)==0x88 && cpu.psw==0x2800 && cpu.sp==0xfbf6);
    CHECK(!ps_c166_interrupt(&cpu,&bus,0x23,2));
    CHECK(ps_c166_interrupt(&cpu,&bus,0x24,3));
    STEP(0x88fb);
    CHECK(ps_c166_pc(&cpu)==0x88 && cpu.psw==0x2800);
    STEP(0x88fb);
    CHECK(ps_c166_pc(&cpu)==0x93214 && cpu.psw==0x800);
    STEP(0x00db);
    CHECK(ps_c166_pc(&cpu)==prev+4u && cpu.sp==0xfc00);
    ps_c166 copy=cpu;
    STEP(0x0108);
    CHECK(ps_c166_step(&copy,&bus) && !memcmp(&copy,&cpu,sizeof(copy)));

    cpu.syscon|=0x800; /* Non-segmented trap returns via the shorter frame. */
    prev=cpu.ip;
    STEP(0x269b);
    CHECK(cpu.ip==0x4c && cpu.sp==0xfbfc);
    STEP(0x88fb);
    CHECK(cpu.ip==prev+2 && cpu.sp==0xfc00);

    prev=cpu.ip;
    put(NULL,prev,2,0x0083);
    CHECK(!ps_c166_step(&cpu,&bus) && cpu.fault==PS_C166_BAD_OPCODE &&
          cpu.ip==prev && cpu.opcode==0x83);
    ps_c166_reset(&cpu);
    put(NULL,0,2,0xf0f2);
    put(NULL,2,2,0x1235);
    CHECK(!ps_c166_step(&cpu,&bus) && cpu.fault==PS_C166_ALIGNMENT && !cpu.ip);

    /* A direct flash mapping must not obscure code in internal RAM.
     * The mirrored bank also uses the exact same flash bytes. */
    const uint8_t rom[]={0xfa,8,4,0,0xe0,0x23};
    ps_c166_bus fast={NULL,get,put,rom,sizeof(rom),0x80000};
    ps_c166_reset(&cpu);
    CHECK(ps_c166_step(&cpu,&fast)==4 && ps_c166_pc(&cpu)==0x80004);
    CHECK(ps_c166_step(&cpu,&fast)==2 && REG(3)==2);
    cpu.csp=0;
    cpu.ip=0xf600;
    cpu.ram[0]=0x33e0;
    CHECK(ps_c166_step(&cpu,&fast)==2 && REG(3)==3);
    return 0;
}

static int
test_reset(const char *path)
{
    ps_c166 cpu;
    FILE *f=fopen(path,"rb");
    CHECK(f);
    memset(mem,0,sizeof(mem));
    CHECK(fread(mem,1,0x40000,f)==0x40000);
    fclose(f);
    memcpy(mem+0x80000,mem,0x40000);
    ps_c166_reset(&cpu);
    for (unsigned i=0;i<100000;++i) {
        if (!ps_c166_step(&cpu,&bus)) {
            fprintf(stderr,"Stopped on %06x opcode %04x fault %u\n",
                    ps_c166_pc(&cpu),cpu.opcode,cpu.fault);
            return 1;
        }
        if (ps_c166_pc(&cpu)==0x9677e) {
            printf("B227 far transfer after %u instructions\n",i+1);
            CHECK(cpu.watchdog_off && cpu.stkov==0xfaa8 && cpu.sp==0xfb6e);
            CHECK(cpu.cp==0xfd00 && cpu.dpp[0]==0x10 && cpu.dpp[2]==0x14);
            return 0;
        }
    }
    fprintf(stderr,"Transfer timeout at PC=%06x\n",ps_c166_pc(&cpu));
    return 1;
}

int
main(int argc,char **argv)
{
    if (test_arithmetic() || test_core() || (argc>1 && test_reset(argv[1]))) return 1;
    puts("C166 tests passed");
    return 0;
}
