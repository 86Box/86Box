/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ESS Maestro-2E ASSP (the on-chip DSP) interpreter.
 *
 *          The instruction set is undocumented. Everything here was worked
 *          out by running test programs on a real Diamond Monster Sound
 *          MX400 (ES1970 / Maestro-2E) and recording their effect on DSP
 *          memory; see snd_maestro_dsp.c for what is measured and what is
 *          still a guess.
 *
 * Authors: Z2k Retro and contributors.
 *
 *          Copyright 2026 Z2k Retro.
 */
#ifndef SND_MAESTRO_DSP_H
#define SND_MAESTRO_DSP_H

#include <stdint.h>

#define MDSP_PROG_WORDS 0x1000
#define MDSP_DATA_WORDS 0x4000

typedef struct mdsp_t mdsp_t;

typedef struct mdsp_host_t {
    void *priv;
    uint16_t (*io_in)(void *priv, uint16_t port);              /* AF rr pppp */
    void (*io_out)(void *priv, uint16_t port, uint16_t value); /* 0C rr pppp */
    void (*log)(void *priv, const char *msg);
    /* DSP DMA (OUT 4000h/4001h/4002h): 32 bytes at a host byte address */
    void (*dma_read)(void *priv, uint32_t addr, uint8_t *buf, int n);
    void (*dma_write)(void *priv, uint32_t addr, const uint8_t *buf, int n);
    void (*trace)(void *priv, const struct mdsp_t *d); /* debugging: before each instruction */
} mdsp_host_t;

/* Timing measured on the MX400 (probe round 8): about 19 million
   instructions per second; transferred data is visible about 25
   instructions after the 4002h write; the end-of-DMA interrupt comes much
   later (not within ~500 instructions, but within ~2500). */
#define MDSP_DMA_DATA_DELAY 24
#define MDSP_DMA_IRQ_DELAY  200
#define MDSP_IRQ_DMA        7

struct mdsp_t {
    mdsp_host_t host;

    uint16_t  prog[MDSP_PROG_WORDS];
    uint16_t  data[MDSP_DATA_WORDS]; /* DSP data space 0000h-3FFFh */
    uint16_t *wcache;                /* if set: the chip's WaveCache, seen at data 0400h-05FFh */

    /* architectural state */
    uint16_t pc;
    int32_t  acc;
    int32_t  p; /* product */
    int32_t  accb;
    uint8_t  carry; /* round 15: shift carry (BE17 out, BE14 in) */ /* round 14: second accumulator (BE1E saves acc, BE1F loads it) */
    int16_t  t;                                                     /* multiplier input */
    uint16_t ptr[8];
    uint16_t latch;     /* address the next pointer-mode access uses */
    uint8_t  cur;       /* current pointer (rounds 4-6) */
    uint16_t step;      /* extra pointer step set by 0B rr (round 6) */
    uint16_t blkmove;   /* offset within an A9 block copy */
    uint8_t  dp;        /* data page (BCnn) */
    uint8_t  tc;        /* bit-test flag (4n rr) */
    int32_t  pend;      /* delayed branch target (round 11), -1 none */
    uint8_t  pend_n;    /* instructions until it is taken, this one included */
    uint8_t  pend_call; /* round 13: the pending branch is a call (7E) */
    uint8_t  pshift;    /* product shift for AA/AB (0F rr; round 12) */
    uint16_t rpt_k;     /* iteration of the current BEC5/BB repeat, from 0 */
    uint8_t  skip;      /* words still to skip after F5/F6/F7 (round 11) */
    uint16_t reg[0x80];

    uint16_t stack[16];
    int      sp;

    int      rpt; /* BEC5: remaining repeats of the instruction at rpt_pc */
    uint16_t rpt_pc;
    int      blk; /* BEC6: remaining passes of the block rpt_start..blk_end */
    uint16_t blk_start, blk_end;

    int running;
    int waiting; /* stalled in BE30-style wait until an interrupt is taken */

    /* interrupts (probe rounds 7-8) */
    int      ie_delay;   /* instructions before a new BE40 lets interrupts in */
    int      ie;         /* BE40 on, BE41 off; off after a start and while a handler runs */
    uint32_t pending;    /* bit n: interrupt n waiting (kept while interrupts are off) */
    int      depth;      /* handlers entered and not yet returned from */
    int32_t  sv_acc[16]; /* acc and page come back after a handler (round 7 ctx) */
    uint8_t  sv_dp[16];
    uint16_t sv_latch[16], sv_step[16], sv_blk_start[16], sv_blk_end[16];
    uint8_t  sv_cur[16], sv_tc[16];
    int      sv_blk[16];
    uint16_t sv_sp[16]; /* call depth at entry, to tell an interrupt frame on EF */

    /* DMA unit */
    uint16_t dma_lo, dma_hi, dma_ctl;
    uint32_t dma_addr;   /* latched at the 4002h write, +32 after each transfer */
    int      dma_data_t; /* instructions until the data lands (0 = idle) */
    int      dma_irq_t;  /* instructions until interrupt 7 */
    uint8_t  dma_buf[32];
    uint32_t unknown_seen[256 / 32]; /* opcode high bytes executed but not modelled */
    uint64_t steps;
};

void     mdsp_reset(mdsp_t *d);      /* control B 0 -> 1: start at 0000h */
int      mdsp_run(mdsp_t *d, int n); /* execute up to n instructions; returns how many */
uint16_t mdsp_host_read(mdsp_t *d, int space, uint16_t addr);
void     mdsp_host_write(mdsp_t *d, int space, uint16_t addr, uint16_t val);
int      mdsp_disasm(const uint16_t *w, uint16_t pc, char *buf, int len); /* returns words used */
int      mdsp_ins_len(uint16_t w);
void     mdsp_irq(mdsp_t *d, int n); /* raise DSP interrupt n (0-23) */

#endif
