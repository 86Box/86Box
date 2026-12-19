/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Cheetah B227 C166 board. Addresses are physical bytes. The chip selects
 * and proprietary peripheral behaviour are inferred from the B227 program,
 * not specified by a public ASIC data sheet. See the C167 user manual for
 * the GPT1/GPT2 and interrupt controller register layout.
 */
#include "ps_cheetah.h"
#include "ps_c166.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* Estimated core clock: CAPREL=6250 at fCPU/2 gives a 0.5 ms timebase. */
enum { FLASH_SIZE=0x40000, AUX_SIZE=0x3000,
       RAM_BASE=0x40000, IO_BASE=0x50000, IO_LIMIT=0x54000,
       ASIC_RESET=0x503f1, TX_STATUS=0x520e5, TX_DATA=0x520ec,
       BUFFER_PAGE=0x5039c, BUFFER_COMMAND=0x5039f, BUFFER_DATA=0x50640,
       SEQ_BASE=0x50100, SEQ_HIGH=0x501fe, SEQ_DATA=0x503dc, SEQ_INDEX=0x503de,
       SEQ_COMMAND=0x503d3, SEQ_STATUS=0x503d7, ASIC_IRQ=0x503f9,
       SERVO_CMD=0x52030, SERVO_STATUS=0x52034, SERVO_DATA=0x52036, SERVO_IRQ=0x52039,
       SEQ2_BASE=0x50200, SEQ2_HIGH=0x502fe, SEQ2_DATA=0x50050, SEQ2_INDEX=0x50358 };

struct ps_cheetah {
    /* Keep ROM outside resettable state. No retained bus or drive pointers. */
    uint8_t flash[FLASH_SIZE],aux[AUX_SIZE];
    ps_c166 cpu;
    int64_t budget;
    uint64_t reset_until,tx_until,timer_time,timer_deadline,buffer_until,seq_until;
    uint16_t prescale[5];
    uint8_t ram[IO_LIMIT-RAM_BASE],sfr[4096];
    uint8_t dram[65536][64];
    uint16_t sequencer[256],sequencer2[256];
    uint64_t servo_until,channel_until;
    uint16_t command;
    uint8_t motor_valid,motor,locked;
    uint8_t seek,settled;
    uint16_t cylinder;
    uint8_t poll;
    ps_c166 previous_lap;
};

const uint8_t *ps_cheetah_flash(const ps_cheetah *b)
{
    return b?b->flash:NULL;
}

uint32_t ps_cheetah_crc32(const uint8_t *p,uint32_t size)
{
    uint32_t crc=0xffffffffu;
    while(size--) {
        crc^=*p++;
        for(unsigned i=0;i<8;i++)
            crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);
    }
    return ~crc;
}

void ps_cheetah_reset(ps_cheetah *b)
{
    if(!b) return;
    memset((uint8_t *)b+offsetof(ps_cheetah,cpu),0,sizeof(*b)-offsetof(ps_cheetah,cpu));
    ps_c166_reset(&b->cpu);
    /* Segment 04 overlay, e.g. local calls to 04:502c and 04:5856. */
    memcpy(b->ram+0x5000,b->aux,AUX_SIZE);
    b->ram[0xfc+IO_BASE-RAM_BASE]=0x66; /* B227 supported ASIC IDs at 08:8798 */
    b->ram[TX_STATUS-RAM_BASE]=1;
    b->ram[SERVO_STATUS-RAM_BASE]=1;
    /* P5.11 high, P5.13 low. The jumper comparison at 01:D70C
     * leaves 1110.1 clear, selecting automatic spindle start. */
    b->sfr[0xfa3]=0x08;
}

ps_cheetah *ps_cheetah_create(const uint8_t *main_rom,uint32_t main_size,
                              const uint8_t *aux,uint32_t aux_size)
{
    if(!main_rom||!aux||main_size!=FLASH_SIZE||aux_size!=AUX_SIZE||
       ps_cheetah_crc32(main_rom,main_size)!=0x741dff86u||ps_cheetah_crc32(aux,aux_size)!=0x3a57e169u)
        return NULL;
    ps_cheetah *b=malloc(sizeof(*b));
    if(b) {
        memcpy(b->flash,main_rom,main_size);
        memcpy(b->aux,aux,aux_size);
        ps_cheetah_reset(b);
    }
    return b;
}

ps_cheetah *ps_cheetah_clone(const ps_cheetah *b)
{
    if(!b) return NULL;
    ps_cheetah *copy=malloc(sizeof(*copy));
    if(copy) memcpy(copy,b,sizeof(*b));
    return copy;
}

void ps_cheetah_free(ps_cheetah *b)
{
    free(b);
}

static uint16_t word(const uint8_t *p)
{
    return (uint16_t)(p[0]|((unsigned)p[1]<<8));
}

static void put_word(uint8_t *p,unsigned v)
{
    p[0]=(uint8_t)v;
    p[1]=(uint8_t)(v>>8);
}

/* T2..T6. Timer mode, plus the T6OTL -> T5 cascade used by B227.
 * Schedule at instruction boundaries. T6 can reload on underflow and T3
 * can reload from T2/T4 on the selected output transitions. */
static void timer_advance(ps_cheetah *b,unsigned n,unsigned ticks)
{
    uint8_t *count=b->sfr+0xe40+2*n;
    uint8_t *control=count+0x100;
    unsigned ctrl=word(control),v=word(count),down=ctrl&0x80;
    while(ticks) {
        unsigned until=down?v+1:65536-v;
        if(ticks<until) {
            v=down?v-ticks:v+ticks;
            break;
        }
        ticks-=until;
        v=down?65535:0;
        control[0x20]|=0x80; /* TnIR */
        if(n==4||n==1) {
            ctrl^=0x400; /* toggle TnOTL */
            put_word(control,ctrl);
            unsigned edge=(ctrl&0x400)?1:2;
            if(n==4) {
                unsigned t5=word(control-2);
                if(ctrl&0x8000) v=word(count+2);
                if((t5&0x7c)==0x4c&&(t5&edge))
                    timer_advance(b,3,1);
            } else {
                for(unsigned j=0;j<=2;j+=2) {
                    unsigned other=word(b->sfr+0xf40+j*2);
                    if((other&0x3c)==0x24&&(other&edge))
                        v=word(b->sfr+0xe40+j*2);
                }
            }
        }
    }
    put_word(count,v);
}

/* Between rollovers the timer values are affine in CPU cycles. Materialize
 * them only on a visible register access or the first instruction boundary
 * at/after the next rollover. Keep fractional prescaler phase across reads. */
static void sync_timers(ps_cheetah *b)
{
    unsigned delta=(unsigned)(b->cpu.cycles-b->timer_time);
    b->timer_time=b->cpu.cycles;
    b->timer_deadline=UINT64_MAX;
    for(int n=4;n>=0;n--) {
        unsigned ctrl=b->sfr[0xf40+n*2];
        if((ctrl&0x78)!=0x40) continue;
        unsigned shift=(n>=3?1:3)+(ctrl&7);
        unsigned ticks=b->prescale[n]+delta;
        b->prescale[n]=(uint16_t)(ticks&((1u<<shift)-1));
        if(ticks>>shift) timer_advance(b,(unsigned)n,ticks>>shift);
        unsigned value=word(b->sfr+0xe40+n*2);
        unsigned until=(ctrl&0x80)?value+1:65536-value;
        uint64_t due=b->timer_time+(until<<shift)-b->prescale[n];
        if(due<b->timer_deadline) b->timer_deadline=due;
    }
}

static inline void timers(ps_cheetah *b)
{
    if(b->cpu.cycles>=b->timer_deadline) sync_timers(b);
}

static inline int timer_register(uint32_t addr)
{
    return addr-0xfe40u<12 || addr-0xff40u<10; /* T2..T6, CAPREL, TnCON */
}

static unsigned service(ps_cheetah *b,const ps_c166_bus *bus)
{
    if(!(b->cpu.psw&0x800)) return 0;
    unsigned best=0,vector=0;
    uint8_t *pending=NULL;
    for(unsigned i=0;i<5;i++) {
        uint8_t *ic=b->sfr+0xf60+i*2;
        if((*ic&0xc0)==0xc0&&(*ic&63)>best) {
            best=*ic&63;
            vector=0x22+i;
            pending=ic;
        }
    }
    uint8_t *cc15=b->sfr+0xf96;
    if((*cc15&0xc0)==0xc0&&(*cc15&63)>best) {
        best=*cc15&63;
        vector=0x1f;
        pending=cc15;
    }
    if(!pending) return 0;
    unsigned clocks=ps_c166_interrupt(&b->cpu,bus,vector,best>>2);
    if(clocks) *pending&=0x7f;
    return clocks;
}

/* A030/A032/A058 is a mailbox to a separate servo processor. Its
 * command/response contract is inferred from 0B:4B58, 0B:6106 and the
 * CC15 ISR. A034.0 means idle, A039.4 signals an unmasked reply. */
static void servo_command(ps_cheetah *b,uint16_t cmd)
{
    b->command=cmd;
    b->seek=0;
    b->ram[SERVO_STATUS-RAM_BASE]=0;
    b->ram[SERVO_IRQ-RAM_BASE]&=0xef;
    b->servo_until=b->cpu.cycles+128;
    if(cmd==0x0100||cmd==0x0003) {
        b->motor_valid=1;
        b->motor=cmd==0x0100;
    }
}

static void servo_advance(ps_cheetah *b)
{
    if(!b->servo_until||b->cpu.cycles<b->servo_until) return;
    if((b->command==0x0100&&!b->locked)||(b->seek&&!b->settled)) return;
    b->seek=0;
    unsigned reply=b->command==0x1001?b->locked:0;
    put_word(b->ram+(SERVO_DATA-RAM_BASE),reply);
    b->ram[SERVO_STATUS-RAM_BASE]=1;
    b->ram[SERVO_IRQ-RAM_BASE]|=0x10;
    if(!(b->ram[SERVO_IRQ-RAM_BASE]&0x40)) b->sfr[0xf96]|=0x80;
    b->servo_until=0;
}

static uint8_t read_byte(ps_cheetah *b,uint32_t addr,int fetch)
{
    if(!fetch&&addr>=0xf000&&addr<0x10000) return b->sfr[addr-0xf000];
    /* The flash is visible at reset and in banks 08..0B. */
    if(addr<FLASH_SIZE||(addr>=0x80000&&addr<0xc0000))
        return b->flash[addr&(FLASH_SIZE-1)];
    if(addr>=RAM_BASE&&addr<IO_LIMIT) {
        /* 02:F702 tests 857B.6 as soon as the spindle-start command
         * completes. Treat this as a lock input to the channel ASIC. */
        if(addr==0x5057b) return (b->ram[addr-RAM_BASE]&0xbf)|(b->locked?0x40:0);
        if(addr==0x5052e&&b->cpu.cycles>=b->channel_until)
            b->ram[addr-RAM_BASE]&=0xdf;
        if(addr==SEQ_STATUS&&b->seq_until&&b->cpu.cycles>=b->seq_until)
            b->ram[addr-RAM_BASE]|=0x80;
        if((addr&~1u)==SEQ2_DATA) {
            uint8_t index=b->ram[SEQ2_INDEX-RAM_BASE];
            return (uint8_t)(b->sequencer2[index]>>((addr&1)*8));
        }
        if((addr&~1u)==SEQ_DATA) {
            uint8_t index=b->ram[SEQ_INDEX-RAM_BASE];
            return (uint8_t)(b->sequencer[index]>>((addr&1)*8));
        }
        if(addr==ASIC_RESET&&b->cpu.cycles>=b->reset_until) {
            b->ram[addr-RAM_BASE]=0;
            b->reset_until=0;
        }
        if(addr==BUFFER_COMMAND&&b->cpu.cycles>=b->buffer_until)
            b->ram[addr-RAM_BASE]&=0xfd;
        if(addr==TX_STATUS&&b->cpu.cycles>=b->tx_until)
            b->ram[addr-RAM_BASE]|=1;
        return b->ram[addr-RAM_BASE];
    }
    return 0xff;
}

static uint16_t board_read(void *user,uint32_t addr,unsigned bytes,int fetch)
{
    ps_cheetah *b=user;
    if(!fetch&&timer_register(addr)) sync_timers(b);
    uint16_t v=read_byte(b,addr,fetch);
    if(bytes==2) v|=(uint16_t)(read_byte(b,addr+1,fetch)<<8);
    return v;
}

static void write_byte(ps_cheetah *b,uint32_t addr,uint8_t v)
{
    if(addr>=0xf000&&addr<0x10000) {
        b->sfr[addr-0xf000]=v;
    } else if(addr>=RAM_BASE&&addr<IO_LIMIT) {
        if(addr==SERVO_STATUS) return;
        if(addr==ASIC_IRQ||addr==ASIC_IRQ-1) b->ram[addr-RAM_BASE]&=(uint8_t)~v;
        else b->ram[addr-RAM_BASE]=v;
        if(addr==SERVO_IRQ&&(v&0x40)) b->ram[addr-RAM_BASE]&=0xef;
        if(addr>=SEQ2_BASE&&addr<SEQ2_HIGH)
            b->sequencer2[addr-SEQ2_BASE]=(uint16_t)(v|(b->ram[SEQ2_HIGH-RAM_BASE]<<8));
        if(addr==0x5052e&&(v&0x20)) b->channel_until=b->cpu.cycles+64;
        if(addr==SEQ_COMMAND) {
            b->ram[SEQ_STATUS-RAM_BASE]&=0x7f;
            b->seq_until=(v&2)?b->cpu.cycles+64:0;
        }
        /* 09:76a8 tests the sequencer store. 81FE latches the upper
         * byte, 8100..81FD commits the lower byte at the given index. */
        if(addr>=SEQ_BASE&&addr<SEQ_HIGH)
            b->sequencer[addr-SEQ_BASE]=(uint16_t)(v|((b->ram[SEQ_HIGH-RAM_BASE]&0xbf)<<8));
        /* Self-clearing reset command and serial transmitter FIFO space.
         * Completion latencies are estimates in CPU clocks. */
        if(addr==ASIC_RESET&&b->reset_until==0) b->reset_until=b->cpu.cycles+16;
        /* B227's DRAM sizing test and overlay routines issue a 16-bit
         * page index, then 3 to write a line, or 2 to read it. */
        if(addr==BUFFER_COMMAND&&(v&2)) {
            uint8_t *line=b->dram[word(b->ram+(BUFFER_PAGE-RAM_BASE))];
            uint8_t *window=b->ram+(BUFFER_DATA-RAM_BASE);
            if(v&1) memcpy(line,window,64);
            else memcpy(window,line,64);
            b->buffer_until=b->cpu.cycles+32;
        }
        if(addr==TX_DATA) {
            b->ram[TX_STATUS-RAM_BASE]&=0xfe;
            b->tx_until=b->cpu.cycles+32;
        }
    }
}

static void board_write(void *user,uint32_t addr,unsigned bytes,uint16_t value)
{
    ps_cheetah *b=user;
    if(timer_register(addr)) {
        sync_timers(b);
        b->timer_deadline=0; /* Recompute after the write with new limits. */
    }
    write_byte(b,addr,(uint8_t)value);
    if(bytes==2) write_byte(b,addr+1,(uint8_t)(value>>8));
    if(addr==0x4112c&&bytes==2&&b->cpu.opcode==0x8f24) b->poll=1;
    if(addr==SERVO_CMD&&bytes==2) servo_command(b,value);
    /* 00:6FD8 writes the low byte, cylinder and auxiliary arguments,
     * then 00:7256 commits the command by writing A031. The upper
     * argument bit is a flag. Wait for radial settle before CC15. */
    if(addr==SERVO_CMD+1&&bytes==1) {
        uint16_t cmd=word(b->ram+(SERVO_CMD-RAM_BASE));
        servo_command(b,cmd);
        if((cmd&63)==0x15||(cmd&63)==0x25) {
            b->cylinder=word(b->ram+(SERVO_CMD+2-RAM_BASE))&0x7fff;
            b->seek=1;
            b->settled=0;
        }
    }
}

/* Between interrupts B227 repeatedly scans three empty task queues.
 * A full idle lap (02:FE8C, 00:0478 and 02:FE50) increments 112C, then
 * restores the same core, stack, task pointer and interrupt enables.
 * Batch only identical completed laps; CPU state including IP is never
 * rewritten. Re-evaluate the ordinary interpreter at every input change,
 * timer event and the scheduler's first threshold at 0700. */
static unsigned repeat_poll(ps_cheetah *b,unsigned rate,unsigned clocks)
{
    ps_c166 *cpu=&b->cpu,*prev=&b->previous_lap;
    const size_t start=offsetof(ps_c166,ip);
    const unsigned lap_clocks=184,lap_instructions=72;
    unsigned count=word(b->ram+0x112c);
    unsigned extra=0;
    b->poll=0;
    if(count<0x6ff&&cpu->cycles-prev->cycles==lap_clocks&&
       cpu->instructions-prev->instructions==lap_instructions&&
       cpu->dpp[0]==0x10&&word(b->ram+0xc6)==0&&word(b->ram+0x236)==0&&
       word(b->ram+0x1112)==0&&!memcmp((uint8_t *)cpu+start,(uint8_t *)prev+start,sizeof(*cpu)-start)) {
        uint64_t deadline=b->timer_deadline;
        if(b->servo_until&&b->servo_until<deadline&&
           !(b->command==0x0100&&!b->locked)&&!(b->seek&&!b->settled))
            deadline=b->servo_until;
        int64_t spare=b->budget-(int64_t)clocks*rate;
        if(deadline>cpu->cycles&&spare>0) {
            uint64_t available=(uint64_t)spare/rate;
            if(available>deadline-cpu->cycles-1) available=deadline-cpu->cycles-1;
            unsigned laps=(unsigned)(available/lap_clocks);
            if(laps>0x6ff-count) laps=0x6ff-count;
            put_word(b->ram+0x112c,count+laps);
            extra=laps*lap_clocks;
            cpu->cycles+=extra;
            cpu->instructions+=laps*lap_instructions;
        }
    }
    *prev=*cpu;
    return extra;
}

void ps_cheetah_tick(ps_cheetah *b,const ps_state *state,const ps_config *config,
                     ps_cheetah_output *out)
{
    if(!out) return;
    memset(out,0,sizeof(*out));
    if(!b||!state||!config||!config->sample_rate) return;
    b->locked=!!state->locked;
    double span=config->outer_mm-config->inner_mm;
    if(b->seek) {
        double distance=fmin(span,b->cylinder*config->track_pitch_mm);
        b->settled=b->locked&&fabs(state->radius-(config->outer_mm-distance))<.5*config->track_pitch_mm;
    }
    ps_c166_bus bus={b,board_read,board_write,b->flash,FLASH_SIZE,0x80000};
    if(!b->cpu.fault) {
        b->budget+=PS_CHEETAH_HZ;
        for(unsigned i=0;b->budget>0&&i<4096;i++) {
            unsigned clocks=service(b,&bus);
            if(!clocks&&b->cpu.halted) {
                /* IDLE stops instruction issue, but GPT and ASIC clocks run. */
                clocks=64;
                b->cpu.cycles+=clocks;
            }
            if(!clocks) clocks=ps_c166_step(&b->cpu,&bus);
            if(!clocks) break;
            if(b->poll) clocks+=repeat_poll(b,config->sample_rate,clocks);
            timers(b);
            servo_advance(b);
            b->budget-=(int64_t)clocks*config->sample_rate;
        }
        if(b->budget>0) b->budget=0;
    }
    out->cycles=b->cpu.cycles;
    out->pc=ps_c166_pc(&b->cpu);
    out->fault=b->cpu.fault;
    if(!out->fault&&b->motor_valid) {
        out->flags|=PS_CHEETAH_MOTOR;
        out->rpm=b->motor?config->nominal_rpm:0;
        if(b->seek&&span>0) {
            out->flags|=PS_CHEETAH_POSITION;
            out->position=fmin(1.0,b->cylinder*config->track_pitch_mm/span);
        }
    }
}
