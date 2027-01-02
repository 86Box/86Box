/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Creative CT1748A Advanced Signal Processor definitions.
 *
 * Authors: Chris Healy, <cphealy@gmail.com>
 *
 *          Copyright 2027 Chris Healy.
 *
 *          Written with the help of AI (Anthropic's Claude).
 */
#ifndef SOUND_SND_SB_ASP_H
#define SOUND_SND_SB_ASP_H

#include <stdint.h>

#define ASP_PRAM_WORDS 512
#define ASP_PRAM_BYTES (ASP_PRAM_WORDS * 4)
#define ASP_XRAM_WORDS 192
#define ASP_YRAM_WORDS 128
#define ASP_ERAM_WORDS 512

/* Instruction rate, measured on a CT1748A. */
#define ASP_CLOCK 11650000

/* Interrupt vectors, which are also the program addresses they jump to. */
enum {
    ASP_VEC_RESET     = 0,
    ASP_VEC_ADC       = 2, /* Input sample taken. */
    ASP_VEC_DAC       = 3, /* Output sample due. */
    ASP_VEC_HOST      = 4, /* DSP command 05h wrote the host port. */
    ASP_VEC_HOST_READ = 5  /* DSP command 03h read the host port. */
};

/* Ports, in E space. */
enum {
    ASP_PORT_DMA_L   = 0x800, /* R: playback data from the PC. */
    ASP_PORT_DMA_R   = 0x801,
    ASP_PORT_REC_L   = 0x802, /* W: recorded data to the PC. */
    ASP_PORT_REC_R   = 0x803,
    ASP_PORT_DAC_L   = 0x804, /* W: output samples. */
    ASP_PORT_DAC_R   = 0x805,
    ASP_PORT_ADC_L   = 0x806, /* R: input samples. */
    ASP_PORT_ADC_R   = 0x807,
    ASP_PORT_HOST    = 0x808,  /* R: parameter from the PC; W: reply. */
    ASP_PORT_CONTROL = 0x10000 /* W: playback data request. */
};

/* Audio routing bits of CTRL.MODE. */
#define ASP_AUDIO_RECORD 0x1000
#define ASP_AUDIO_PLAY   0x2000

/* External branch conditions, by condition code. */
enum {
    ASP_COND_BS0    = 12,
    ASP_COND_BS1    = 13, /* Set while no playback data is ready. */
    ASP_COND_BS2    = 14, /* Set while the PC has read the last reply. */
    ASP_COND_RDYOIN = 15
};

/* A hardware loop counts instructions, wherever they are. */
typedef struct asp_loop_t {
    uint8_t  active;
    uint8_t  setup; /* Set by the instruction that is not counted itself. */
    uint8_t  delay; /* Instructions before the first pass. */
    uint8_t  length;
    uint8_t  left;   /* Instructions left in this pass. */
    uint8_t  repeat; /* Passes after this one. */
    uint16_t start;
} asp_loop_t;

typedef struct asp_t {
    /* Program memory as uploaded (obfuscated bytes), and decoded. */
    uint8_t  pram_raw[ASP_PRAM_BYTES];
    uint32_t pram[ASP_PRAM_WORDS];

    uint16_t xram[ASP_XRAM_WORDS];
    uint16_t yram[ASP_YRAM_WORDS];
    uint16_t eram[ASP_ERAM_WORDS];

    /* Registers are 32 bits wide, with 16-bit data in the high half. */
    uint32_t a;
    uint32_t b;
    uint32_t t;
    uint32_t f;       /* ALU output latch. */
    uint32_t bank[3]; /* The A, B and T not in use. */

    /* Multiplier: signed M by unsigned N, with a two-stage pipeline. */
    uint16_t m;
    uint16_t n;
    uint32_t p;
    uint32_t mul_pipe[2];
    uint8_t  mul_valid[2];

    /* ALU result FIFO. */
    uint32_t fifo[4];
    uint8_t  fifo_rp;
    uint8_t  fifo_used;

    /* Condition codes. */
    uint8_t cc_sr;
    uint8_t cc_si;
    uint8_t cc_cr;
    uint8_t cc_ci;
    uint8_t cc_z;
    uint8_t cc_ovf;
    uint8_t cc_movf;
    uint8_t cc_maovf; /* Memorized: a result was too large to be doubled. */

    /* Modes. */
    uint8_t  mode;
    uint8_t  sat;
    uint16_t ctl; /* Control register, without the mode and saturation. */
    uint8_t  amr;
    uint16_t audio_mode; /* ASP_AUDIO_*, 0 if never written. */
    uint8_t  bsc;        /* Barrel shifter count. */
    uint8_t  bsc_limit;  /* The count can only be lowered. */
    uint8_t  rc;         /* Replace-code register: an ALU operation... */
    uint8_t  rc_to_b;    /* ...and its destination. */

    /* Address pointers. In circular mode X0, Y0 and E0 name the current pointer,
       and the values loaded before that are the lower limits. */
    uint8_t  x_circ;
    uint8_t  y_circ;
    uint8_t  x_low;
    uint8_t  x_cur;
    uint8_t  x1;
    uint8_t  y_low;
    uint8_t  y_cur;
    uint8_t  y1;
    uint8_t  e_circ;
    uint16_t e_low;
    uint16_t e_cur;
    uint16_t e1;

    /* Sequencer. */
    uint16_t   pc;
    uint16_t   stack[2];
    uint16_t   save[2]; /* Stack for the registers of a program. */
    uint8_t    save_pos;
    asp_loop_t loop;
    asp_loop_t main_loop; /* Of the program, during a handler. */

    /* Interrupts: one handler runs at a time. */
    uint8_t irq_pending;
    uint8_t irq_vector; /* Handler being run, 0 if none. */
    uint8_t irq_mask;   /* Bits 4 to 7 enable vectors 2 to 5. */
    uint8_t irq_enable;

    /* Supplied by the card. */
    uint16_t cond; /* External conditions, bit n for condition code n. */
    void    *priv;
    uint16_t (*port_read)(void *priv, uint16_t port);
    void (*port_write)(void *priv, uint32_t port, uint16_t val);
} asp_t;

extern void asp_init(asp_t *asp);
extern void asp_start(asp_t *asp);
extern void asp_pram_write(asp_t *asp, uint16_t addr, uint8_t val);
extern void asp_irq(asp_t *asp, int vector);
extern int  asp_step(asp_t *asp);
extern void asp_run(asp_t *asp, int count);

#endif /*SOUND_SND_SB_ASP_H*/
