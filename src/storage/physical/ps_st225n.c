/* SPDX-License-Identifier: GPL-2.0-or-later
 * Seagate 20427, 80022-501. See SCSI.md for the firmware boundary.
 * Only the drive processor, not the host SCSI adapter, lives here. */
#include "ps_internal.h"
#include "../../sound/mcs51/mcs51.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

struct st225n {
    mcs51_t *cpu;
    uint8_t rom[4096], track[8192];
    uint8_t ram[8192], regs[256], buffer[1024];
    int cylinder, motion, credit;
    unsigned fifo, index, p3, count, loading, running, idle;
};

static uint8_t code(void *priv, uint16_t a)
{
    struct st225n *b=priv;
    if (a<4096) return b->rom[a];
    if (a>=0x4000 && a<0x6000) return b->ram[a-0x4000];
    return 0xff;
}

static unsigned buffer_address(const struct st225n *b)
{
    return ((b->regs[0x5d]&3)<<8) | b->regs[0x5c];
}

/* Reduced AIC-010/300 interface: register tests, buffer data port,
 * ID search and transfer-complete handshakes for service cylinder -2. */
static uint8_t read_data(void *priv, uint16_t a)
{
    struct st225n *b=priv;
    if (a>=0x4000 && a<0x6000) return b->ram[a-0x4000];
    if ((a>>8)!=0x80) return 0xff;
    if (a==0x8070) {
        if (b->loading) return b->track[(b->regs[0xe2]&31)*256+b->regs[0x5c]];
        return b->buffer[buffer_address(b)];
    }
    if (a==0x8079 && b->regs[0x79]==5) {
        if (b->loading) return b->regs[0x78]==0x14 ? 0x10 : 0x70;
        return b->cylinder==-2 ? 0x20 : 0x10;
    }
    if (a==0x807f) {
        unsigned i=b->fifo++&3;
        unsigned lba=(unsigned)b->cylinder*68;
        return i ? (uint8_t)(lba>>(8*(i-1))) : 2;
    }
    return b->regs[a&255];
}

static void write_data(void *priv, uint16_t a, uint8_t v)
{
    struct st225n *b=priv;
    if (a>=0x4000 && a<0x6000) b->ram[a-0x4000]=v;
    if ((a>>8)!=0x80) return;
    b->regs[a&255]=v;
    if (a==0x8070) b->buffer[buffer_address(b)]=v;
}

static uint8_t read_port(void *priv, int port)
{
    struct st225n *b=priv;
    return port==3 ? (uint8_t)(0xfe|b->index) : 0xff;
}

static void write_port(void *priv, int port, uint8_t value)
{
    struct st225n *b=priv;
    if (port!=3) return;
    /* MC3479 clock on P3.1, direction on P3.4. Keep every damping
     * reversal, including excursion past the user cylinder range. */
    if ((value&2) && !(b->p3&2)) {
        int step=(value&16) ? 1 : -1;
        b->motion+=step;
        b->cylinder+=step;
        ++b->count;
    }
    b->p3=value;
}

void st225n_reset(struct st225n *b)
{
    memset((uint8_t *)b+offsetof(struct st225n,ram),0,sizeof(*b)-offsetof(struct st225n,ram));
    b->p3=255;
    mcs51_reset(b->cpu);
}

void st225n_free(struct st225n *b)
{
    if (b) { mcs51_destroy(b->cpu); free(b); }
}

struct st225n *st225n_clone(const struct st225n *b)
{
    struct st225n *copy=malloc(sizeof(*copy));
    if (!copy) return NULL;
    *copy=*b;
    copy->cpu=mcs51_clone(b->cpu,copy);
    if (!copy->cpu) { free(copy); return NULL; }
    return copy;
}

static uint32_t checksum(const uint8_t *bytes, unsigned size)
{
    uint32_t crc=~0u;
    while (size--) {
        crc^=*bytes++;
        for (int i=0;i<8;i++) crc=(crc>>1)^(crc&1 ? 0xedb88320u : 0);
    }
    return ~crc;
}

int st225n_load(ps_drive *d,const uint8_t *rom,uint32_t size,const uint8_t *overlay,uint32_t bytes)
{
    if (!d || d->s.frame || !d->scsi.model || d->c.kind!=PS_ST506 || d->scsi.board ||
        !rom || !overlay || size!=4096 || bytes!=8192 ||
        checksum(rom,size)!=0x0440ff23 || checksum(overlay,bytes)!=0x72a61eed) return 0;
    struct st225n *b=calloc(1,sizeof(*b));
    if (!b) return 0;
    const mcs51_callbacks_t cb={code,read_data,write_data,read_port,write_port,NULL,b};
    b->p3=255;
    b->cpu=mcs51_create(&cb);
    if (!b->cpu) { free(b); return 0; }
    memcpy(b->rom,rom,size);
    memcpy(b->track,overlay,bytes);
    d->scsi.board=b;
    ps_scsi_reset(d);
    return 1;
}

int st225n_tick(ps_drive *d,unsigned cylinder)
{
    struct st225n *b=d->scsi.board;
    ps_scsi_state *s=&d->scsi.status;
    if (b->idle) {
        if ((int)cylinder==b->cylinder) return 1;
        /* The host implements CDBs. Feed the original overlay's common
         * seek dispatcher a cylinder operation at the idle boundary. */
        const uint8_t args[]={8,(uint8_t)(cylinder>>8),(uint8_t)cylinder};
        mcs51_call(b->cpu,0x4ba1,0x27,args,sizeof(args));
        b->idle=0;
    }
    b->index=d->s.rpm>.98*d->c.nominal_rpm && d->s.phase<.004;
    b->motion=0;
    /* U1 clock = 10 MHz. Carry the last instruction's cycle debt. */
    b->credit+=10000000;
    while (b->credit>0) {
        unsigned pc=mcs51_pc(b->cpu);
        if (pc==0x0704) b->loading=1;
        if (pc==0x4000 && !b->running) {
            if (memcmp(b->ram,b->track,sizeof(b->ram))) { s->fault=1; break; }
            b->running=s->overlay=1;
        }
        if (pc==0x41a7 && b->running) {
            b->idle=1;
            b->credit=0;
            break;
        }
        int cycles=mcs51_execute(b->cpu,1);
        s->cycles+=cycles;
        b->credit-=cycles*12*(int)d->c.sample_rate;
    }
    s->pc=mcs51_pc(b->cpu);
    s->pulses=b->count;
    if (b->motion) {
        d->s.step_impulse=b->motion>0 ? -1 : 1;
        d->s.steps=b->count;
        d->scsi.goal=d->c.outer_mm-ps_clip(b->cylinder,0,614)*d->c.track_pitch_mm;
    }
    return b->idle;
}
