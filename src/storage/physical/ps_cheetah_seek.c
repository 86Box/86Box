/* SPDX-License-Identifier: GPL-2.0-or-later
 * B227 host adapter. The SCSI target and LBA translator live in 86Box.
 * Run the ROM's post-translation path in a private call context, keeping
 * the live power-on task's registers and SRAM completely independent.
 * Only actual writes to the servo port produce a new actuator demand.
 */
#include "ps_c166.h"
#include "ps_cheetah.h"

enum { CMD=0x52030, ARG=0x52032, AUX=0x52058 };
typedef struct {
    const uint8_t *flash;
    uint8_t ram[0x4400], port[6], written;
} seek_bus;

static uint8_t get_byte(seek_bus *b,uint32_t a)
{
    if (a>=0x40000 && a<0x40000+sizeof b->ram) return b->ram[a-0x40000];
    if (a==0x52034) return 1; /* idle */
    if (a<0x40000 || (a>=0x80000 && a<0xc0000)) return b->flash[a&0x3ffff];
    return 0;
}

static uint16_t get(void *p,uint32_t a,unsigned bytes,int fetch)
{
    (void)fetch;
    uint16_t v=get_byte(p,a);
    if (bytes==2) v|=(uint16_t)(get_byte(p,a+1)<<8);
    return v;
}

static void put(void *p,uint32_t a,unsigned bytes,uint16_t v)
{
    seek_bus *b=p;
    for (;bytes;bytes--,a++,v>>=8) {
        if (a>=0x40000 && a<0x40000+sizeof b->ram) b->ram[a-0x40000]=(uint8_t)v;
        else if ((a>=CMD && a<=ARG+1) || a==AUX || a==AUX+1) {
            unsigned i=a>=AUX ? 4+a-AUX : a-CMD;
            b->port[i]=(uint8_t)v;
            b->written|=(uint8_t)(1u<<i);
        }
    }
}

unsigned ps_cheetah_seek(const ps_cheetah *board,unsigned cylinder,unsigned gate,
                         unsigned *target,unsigned *command)
{
    const uint8_t *flash=ps_cheetah_flash(board);
    if (!flash || cylinder>65535) return 0;
    seek_bus b={.flash=flash};
    ps_c166_bus bus={&b,get,put,flash,0x40000,0x80000};
    ps_c166 cpu;
    ps_c166_reset(&cpu);
    cpu.ip=0x419e;
    cpu.cp=0xfd00;
    cpu.sp=0xfb6e;
    cpu.dpp[0]=0x10;
    cpu.dpp[1]=0x11;
    cpu.dpp[2]=0x14;
    /* 00:419e reads the CDB opcode from task+7. 00:6f18 compares the
     * request with the previous cylinder. 00:6fd8 packs the head/zone
     * fields and cylinder. Use head zero and no factory defect remaps
     * since the mechanical API has only a normalized radial coordinate. */
    put(&b,0x4120c,2,0x1000);
    put(&b,0x41007,1,gate==PS_WRITE ? 0x2a : 0x28);
    put(&b,0x4120e,1,1);
    put(&b,0x41824,2,0xffff);
    put(&b,0x4183c,2,(uint16_t)cylinder);
    put(&b,0x41842,2,0x4000);
    put(&b,0x44022,2,0x4100);
    for (unsigned i=0;i<512;i++) {
        if (!ps_c166_step(&cpu,&bus)) break;
        if (b.written==0x3f) {
            *command=b.port[0]|((unsigned)b.port[1]<<8);
            *target=b.port[2]|((unsigned)b.port[3]<<8);
            return (unsigned)cpu.cycles;
        }
    }
    return 0;
}
