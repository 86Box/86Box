/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ESS Maestro-2E ASSP (the on-chip DSP) interpreter. It runs the
 *          programs the Windows drivers upload (the kernel, the 22.05 kHz
 *          rate converter, Sensaura's speaker virtualizer, the DOS FM
 *          synthesizer); no DSP code ships with the card or with 86Box.
 *
 *          ESS published no documentation of the ASSP. The instruction set
 *          was worked out on a real MX400 by uploading test programs and
 *          recording their effect on DSP memory, in sixteen rounds; the
 *          comments below cite the round that established each behaviour.
 *          Measured:
 *          - 16-bit instruction words; two-word forms per mdsp_ins_len().
 *          - Data page BCnn: a direct operand rr < 80h addresses
 *            nn * 80h + rr. SRAM is 1000h-17FFh and 2000h-23FFh (the host
 *            also sees 1000h-17FFh mirrored at 0000h and 0800h).
 *          - Operands rr >= 80h are pointer modes, and pointer access is
 *            pipelined: an access uses the latched address, then the
 *            latch moves to the address the mode names (bits 3:0 0-7 =
 *            the latch itself, 8-F = pointer (rr & 7); bits 6:4 1 = -1,
 *            2 = +1). 0n rr loads pointer n from [rr] and latches
 *            pointer 0; 8B mm moves the latch without an access.
 *          - A 32-bit accumulator; loads/adds/subtracts with the operand
 *            shifted left 0-15 (1n/2n/3n), 8- and 16-bit immediates
 *            (B8/B9/BA, BF8n), AND (08), store low (90) and high of
 *            acc << n (98-9B), store immediate (AE).
 *          - T and P: 50 rr acc += P, P = T * [rr]; 52 rr acc += P,
 *            T = [rr], P = T * [rr]; 51/53 the same with acc -= P.
 *            70/72 acc += P (72 also copies [rr] to [rr + 1], a delay-line
 *            shift), 71 acc = P, 74 acc -= P.
 *          - Branches E0/E3/E8/E9/EB cc aaaa and returns EF cc test acc
 *            > 0 / < 0 / != 0 / == 0 per the cc field; E1/E2 branch on the
 *            bit-test flag set by 4n rr (bit 15 - n); 7980 jump, 7A80
 *            call; 09/89/5F/A2/A9 return; BEC5 n repeats the next
 *            instruction n + 1 times.
 *          Guessed (marked GUESS below) where the programs need something
 *          the test rounds have not pinned down.
 *
 * Authors: Z2k Retro and contributors.
 *
 *          Copyright 2026 Z2k Retro.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "snd_maestro_dsp.h"

// clang-format off
static int
two_word(uint16_t w)
{
    uint8_t h = w >> 8, l = w & 0xff;
    switch (h) {
        case 0xBF:
            return (l & 0xf0) != 0xe0;     /* round 16: BFEn is one word (acc >>= n + 1) */
        case 0x79: case 0x7A: case 0xAE: case 0xAF: case 0x0C: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            return 1;
        /* round 11: one-word predicates and ops among the E/F groups */
        case 0xE5: case 0xF5: case 0xF6: case 0xF7: case 0xFC: case 0xFD: case 0xFE:
            return 0;
        case 0xBE:
            return (l & 0x80) != 0;
        case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
        case 0xA9:                     /* A9A0 05C0: the kernel's WaveCache refill */
            return (l & 0x80) != 0;
        default:
            return (h >= 0xE0 && h <= 0xEE) || (h >= 0xF0 && h <= 0xFE);
    }
}
// clang-format on

int
mdsp_ins_len(uint16_t w)
{
    return two_word(w) ? 2 : 1;
}

/* ------------------------------------------------------------------ memory */
static uint16_t *
dmem(mdsp_t *d, uint16_t a)
{
    if (a >= 0x1000 && a < 0x1800)
        return &d->data[a];
    if (a >= 0x2000 && a < 0x2400)
        return &d->data[a];
    if (a >= 0x0400 && a < 0x0600) /* WaveCache window (datasheet table 7) */
        return d->wcache ? &d->wcache[a - 0x0400] : &d->data[a];
    if (a < 0x1000) /* round 16: the DSP sees the host's mirror of 1000h-17FFh too:
                       the DOS FM kernel's interrupt 1 handler stores each OPL
                       register at its index (the card's 1000h-11FFh fill up) */
        return &d->data[0x1000 + (a & 0x7ff)];
    return NULL;
}

static uint16_t
rd(mdsp_t *d, uint16_t a)
{
    uint16_t *p = dmem(d, a);
    return p ? *p : 0;
}

static void
wr(mdsp_t *d, uint16_t a, uint16_t v)
{
    uint16_t *p = dmem(d, a);
    if (p)
        *p = v;
}

uint16_t
mdsp_host_read(mdsp_t *d, int space, uint16_t addr)
{
    if (space == 2)
        return d->prog[addr & (MDSP_PROG_WORDS - 1)];
    if (addr < 0x1000 && !(addr >= 0x0400 && addr < 0x0600))
        addr = 0x1000 | (addr & 0x7ff);
    else if (addr >= 0x2400 && addr < 0x4000)
        addr = 0x2000 | (addr & 0x3ff);
    return rd(d, addr);
}

void
mdsp_host_write(mdsp_t *d, int space, uint16_t addr, uint16_t val)
{
    if (space == 2) {
        d->prog[addr & (MDSP_PROG_WORDS - 1)] = val;
        return;
    }
    if (addr < 0x1000 && !(addr >= 0x0400 && addr < 0x0600))
        addr = 0x1000 | (addr & 0x7ff);
    else if (addr >= 0x2400 && addr < 0x4000)
        addr = 0x2000 | (addr & 0x3ff);
    wr(d, addr, val);
}

/* ------------------------------------------------------------------ operands */
/* Pointer addressing (rounds 4-6). One pointer is "current". A pointer-mode
   operand m (>= 80h) first steps the current pointer by bits 6:4 (1 = -1,
   2 = +1, 0/3 = none; 4-7 not understood), then, if bit 3 is set, makes
   pointer (m & 7) current. Accesses are pipelined: an instruction uses the
   address left by the previous pointer operation, and leaves the (new)
   current pointer's value for the next one. */
/* Circular buffers (worked out from ESMGR's code, not probed): registers
   1Ah/1Bh and 1Ch/1Dh hold the first and last word of rings A and B.
   Register 1Eh bit 3 puts pointer (bits 2-0) in ring A, bit 7 pointer
   (bits 6-4) in ring B. The kernel's DMA handler sets 08h (pointer 0 in the
   input ring); the rate converter CBh (pointers 3 and 4 in its left and
   right history rings) and 0Bh (pointer 3 in its output ring). */
/* Round 14: only a pointer that was inside its ring wraps. SpkVirt points
   pointer 5 at IIR coefficients (2026h) below its ring (r1E still 0Dh from
   the FIR) and the card reads them there. */
/* Saturate to the 32-bit accumulator. GUESS (not probed): the card does
   not wrap. Without it the rate converter's filter overshoot on loud waveOut
   audio (Slave Zero's gunfire) wrapped from +1 to -1, heard as clicks. */
static inline int32_t
sat32(int64_t v)
{
    return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN
                                                     : (int32_t) v;
}

static void
ring_wrap(mdsp_t *d, int n, uint16_t old)
{
    uint16_t cfg = d->reg[0x1e];
    for (int r = 0; r < 2; r++) {
        uint16_t sel = cfg >> (r * 4);
        if (!(sel & 8) || (sel & 7) != n)
            continue;
        uint16_t lo = d->reg[0x1a + r * 2], hi = d->reg[0x1b + r * 2];
        if (hi < lo || old < lo || old > hi)
            continue;
        uint16_t size = hi - lo + 1;
        int32_t  p    = d->ptr[n];
        while (p > hi)
            p -= size;
        while (p < lo)
            p += size;
        d->ptr[n] = (uint16_t) p;
    }
}

static void
mode_step(mdsp_t *d, uint8_t m)
{
    int      mod = (m >> 4) & 7;
    uint16_t old = d->ptr[d->cur];
    /* round 6: 0B rr adds [rr] to the step, so 0B16 then AAA0 moved
       pointer 4 by 1 + [1016h] */
    if (mod == 1)
        d->ptr[d->cur] -= 1;
    else if (mod == 2)
        d->ptr[d->cur] += 1;
    else if (mod == 6) /* round 13: += index register 18h (SpkVirt sets it to 2
                          and stores a table's odd words with mode E0) */
        d->ptr[d->cur] += d->reg[0x18];
    else if (mod == 5) /* GUESS: -= register 18h */
        d->ptr[d->cur] -= d->reg[0x18];
    if (mod == 1 || mod == 2 || mod == 5 || mod == 6)
        ring_wrap(d, d->cur, old);
    if (m & 8)
        d->cur = m & 7;
    d->latch = d->ptr[d->cur]; /* modes 4 and 7: no visible step (round 4; 5/6 were 0 there) */
}

/* effective address of operand rr: direct, or the latched address */
static uint16_t
ea(mdsp_t *d, uint8_t rr)
{
    if (rr < 0x80)
        return (uint16_t) (d->dp * 0x80 + rr);
    uint16_t a = d->latch;
    mode_step(d, rr);
    return a;
}

static int32_t
sx(uint16_t v)
{
    return (int16_t) v;
}

/* condition field of branches/returns (rounds 3 and 5) */
static int
cond(const mdsp_t *d, uint8_t cc)
{
    int32_t a = d->acc;
    if (cc == 0x01)
        return 0;
    if (!(cc & 0x0c))
        return 1; /* 00, 02, 10, 20, 40, 80: always */
    int r = 0;
    if (cc & 0x04)
        r |= (cc & 0x40) ? (a < 0) : (a > 0);
    if (cc & 0x08)
        r |= (cc & 0x80) ? (a == 0) : (a != 0);
    return r;
}

/* round 11: the F5/F7/E5 predicates and the delayed branches use the same
   field, but cc 01 is "always" there */
static int
cond_f(const mdsp_t *d, uint8_t cc)
{
    return cond(d, (uint8_t) (cc & ~1));
}

static void
unknown(mdsp_t *d, uint16_t w)
{
    uint8_t h = w >> 8;
    if (!(d->unknown_seen[h >> 5] & (1u << (h & 31)))) {
        d->unknown_seen[h >> 5] |= 1u << (h & 31);
        if (d->host.log) {
            char buf[64];
            snprintf(buf, sizeof buf, "dsp: unmodelled opcode %04X at %04X\n", w, d->pc);
            d->host.log(d->host.priv, buf);
        }
    }
}

static void
push(mdsp_t *d, uint16_t a)
{
    d->stack[d->sp & 15] = a;
    d->sp++;
}

static uint16_t
pop(mdsp_t *d)
{
    d->sp--;
    return d->stack[d->sp & 15];
}

void
mdsp_reset(mdsp_t *d)
{
    /* Control B 0 -> 1 restarts at 0000h. Registers, pointers, T, P and the
       page are NOT reset by this on the real chip (they carried over between
       probe runs), so only the flow-control state is cleared here. */
    d->pc         = 0;
    d->dp         = 0; /* round 2: without BCnn, direct writes went nowhere */
    d->ptr[0]     = 0; /* round 5: 80rr (store pointer 0) gave 0 unless it was set first */
    d->cur        = 0;
    d->step       = 0;
    d->latch      = 0;
    d->sp         = 0;
    d->pend       = -1;
    d->skip       = 0;
    d->rpt        = 0;
    d->blk        = 0;
    d->running    = 1;
    d->waiting    = 0;
    d->ie         = 0; /* round 7: interrupts are off after a start until BE40 */
    d->ie_delay   = 0;
    d->pending    = 0;
    d->depth      = 0;
    d->dma_data_t = d->dma_irq_t = 0;
}

void
mdsp_irq(mdsp_t *d, int n)
{
    d->pending |= 1u << (n & 31);
}

/* ------------------------------------------------------------------ DMA unit
   Round 7: 4000h/4001h hold a host byte address (bits 1:0 ignored); the
   4002h write latches it and starts a 32-byte transfer. Bit 14 = DSP to host.
   The DSP side is 1000h + ((offset XOR 30h) & 3Fh) * 10h (offset 0 = 1300h,
   the datasheet's default base). The address steps by 32 after a transfer. A
   4002h write while one is in flight only changes where it lands. */
static uint16_t
dma_dsp_addr(const mdsp_t *d)
{
    return 0x1000 + (((d->dma_ctl ^ 0x30) & 0x3f) << 4);
}

static void     wr(mdsp_t *d, uint16_t a, uint16_t v);
static uint16_t rd(mdsp_t *d, uint16_t a);

static void
dma_out(mdsp_t *d, uint16_t port, uint16_t v)
{
    if (port == 0x4000)
        d->dma_lo = v;
    else if (port == 0x4001)
        d->dma_hi = v;
    else if (port == 0x4002) {
        d->dma_ctl = v;
        if (!d->dma_data_t) { /* round 8: back-to-back transfers each landed */
            d->dma_addr   = ((uint32_t) (d->dma_hi & 0x0fff) << 16) | (d->dma_lo & 0xfffc);
            d->dma_data_t = MDSP_DMA_DATA_DELAY;
            d->dma_irq_t  = MDSP_DMA_IRQ_DELAY;
        }
    }
}

static void
dma_land(mdsp_t *d)
{
    uint16_t base = dma_dsp_addr(d);
    int      i;
    if (d->dma_ctl & 0x4000) {
        for (i = 0; i < 16; i++) {
            uint16_t v            = rd(d, base + i);
            d->dma_buf[i * 2]     = v & 0xff;
            d->dma_buf[i * 2 + 1] = v >> 8;
        }
        if (d->host.dma_write)
            d->host.dma_write(d->host.priv, d->dma_addr, d->dma_buf, 32);
    } else {
        memset(d->dma_buf, 0, sizeof d->dma_buf);
        if (d->host.dma_read)
            d->host.dma_read(d->host.priv, d->dma_addr, d->dma_buf, 32);
        for (i = 0; i < 16; i++)
            wr(d, base + i, d->dma_buf[i * 2] | (d->dma_buf[i * 2 + 1] << 8));
    }
    d->dma_addr += 32;
    d->dma_lo = d->dma_addr & 0xffff; /* round 8: 4002h alone continues with the next 32 bytes */
    d->dma_hi = d->dma_addr >> 16;
}

static void
take_irq(mdsp_t *d)
{
    int n;
    for (n = 1; n < 24; n++) /* GUESS: lowest number first */
        if (d->pending & (1u << n))
            break;
    if (n >= 24)
        return;
    d->pending &= ~(1u << n);
    if (d->depth < 16) {
        d->sv_acc[d->depth] = d->acc;
        d->sv_dp[d->depth]  = d->dp;
        /* Not probed: the pipeline and loop state must survive too. An
           end-of-DMA interrupt taken inside the rate converter's block-copy
           loop (BEC6) otherwise resumes with the handler's latch, pointer
           selection and loop count, which shifted its output ring by a word
           (left and right swapped). */
        d->sv_latch[d->depth]     = d->latch;
        d->sv_cur[d->depth]       = d->cur;
        d->sv_tc[d->depth]        = d->tc;
        d->sv_step[d->depth]      = d->step;
        d->sv_blk[d->depth]       = d->blk;
        d->sv_blk_start[d->depth] = d->blk_start;
        d->sv_blk_end[d->depth]   = d->blk_end;
        d->blk                    = 0;
        d->sv_sp[d->depth]        = (uint16_t) d->sp;
    }
    d->depth++;
    d->stack[d->sp & 15] = d->pc;
    d->sp++;
    d->ie      = 0; /* round 8: a handler runs with interrupts off */
    d->waiting = 0;
    d->pc      = (uint16_t) (n * 2);
}

/* return from a handler: restore what the hardware keeps (round 7: acc and
   page come back, pointer 0 does not) */
static void
irq_return(mdsp_t *d)
{
    d->depth--;
    if (d->depth >= 0 && d->depth < 16) {
        d->acc       = d->sv_acc[d->depth];
        d->dp        = d->sv_dp[d->depth];
        d->latch     = d->sv_latch[d->depth];
        d->cur       = d->sv_cur[d->depth];
        d->tc        = d->sv_tc[d->depth];
        d->step      = d->sv_step[d->depth];
        d->blk       = d->sv_blk[d->depth];
        d->blk_start = d->sv_blk_start[d->depth];
        d->blk_end   = d->sv_blk_end[d->depth];
    }
    if (d->depth < 0)
        d->depth = 0;
}

/* ------------------------------------------------------------------ execute */
/* The decoder keeps one opcode per line; clang-format would split them. */
// clang-format off
static void
step(mdsp_t *d)
{
    uint16_t pc  = d->pc;
    uint16_t w   = d->prog[pc & (MDSP_PROG_WORDS - 1)];
    uint16_t w2  = d->prog[(pc + 1) & (MDSP_PROG_WORDS - 1)];
    int      len = mdsp_ins_len(w);
    uint8_t  h   = w >> 8, l = w & 0xff;
    uint16_t npc = pc + len;
    uint16_t a;
    int32_t  pend = -1;
    int      pcall = 0;

    if (d->pend >= 0 && --d->pend_n == 0) {    /* last delay slot: jump after it */
        pend         = d->pend;
        pcall        = d->pend_call;
        d->pend      = -1;
        d->pend_call = 0;
    }
    if (d->skip) {                              /* F5/F6/F7 condition false: words skipped */
        d->skip--;
        d->pc = pc + 1;
        d->steps++;
        return;
    }

    if (h >= 0x10 && h <= 0x1f) {               /* acc = [rr] << n */
        d->acc = sx(rd(d, ea(d, l))) << (h & 15);
    } else if (h >= 0x20 && h <= 0x2f) {        /* acc += [rr] << n */
        d->acc += sx(rd(d, ea(d, l))) << (h & 15);
    } else if (h >= 0x30 && h <= 0x3f) {        /* acc -= [rr] << n */
        d->acc -= sx(rd(d, ea(d, l))) << (h & 15);
    } else if (h >= 0x40 && h <= 0x4f) {        /* test bit 15 - n */
        d->tc = (rd(d, ea(d, l)) >> (15 - (h & 15))) & 1;
    } else if (h >= 0x01 && h <= 0x07) {        /* pointer n <- [rr] */
        d->ptr[h] = rd(d, ea(d, l));
        d->latch  = d->ptr[d->cur];
    } else if (h >= 0x90 && h <= 0x97) {        /* store low word of acc << n */
        wr(d, ea(d, l), (uint16_t) ((uint32_t) d->acc << (h & 7)));
    } else if (h >= 0x98 && h <= 0x9f) {        /* store high word of acc << n */
        wr(d, ea(d, l), (uint16_t) (((uint32_t) d->acc << (h & 7)) >> 16));
    } else if (h >= 0xe0 && h <= 0xee) {        /* conditional branches */
        int take;
        switch (h) {
            case 0xe1: take = d->tc; break;
            case 0xe2: take = !d->tc; break;
            case 0xe0: case 0xe3: case 0xe8: case 0xe9: case 0xeb:
                take = cond(d, l); break;
            case 0xec: case 0xed:               /* GUESS: computed targets, not understood */
                unknown(d, w); take = 0; break;
            case 0xe5:
                /* round 11: E5 cc runs the next instruction only if the
                   condition holds (one word; the DOS FM program's E500 9019) */
                take = 0;
                /* Rounds 15/16: E500 runs the next instruction only if the
                   bit-test flag is set. The DOS FM program uses "btst; op;
                   E500; op2" throughout its voice loop, and the card's 1310h
                   (400F tests bit 15 of 0001h, so E500 BE01 is skipped) needs
                   it. Round 11's E500 tests ran it with the flag both "set"
                   and "clear"; the flag there was probably left set. */
                if (l == 0x00 ? !d->tc : !cond_f(d, l))
                    npc = pc + 1 + mdsp_ins_len(w2);
                break;
            default:
                take = 0; break;                /* E4-E7, EA, EE: never on acc */
        }
        if (take) {
            /* EB is a conditional CALL: every EB target in the kernel and the
               rate converter ends in a return (found running ESMGR's code;
               the probes only saw where it went) */
            if (h == 0xeb)
                push(d, npc);
            npc = w2;
        }
    } else switch (h) {
        case 0x00:
            d->ptr[0] = rd(d, ea(d, l));
            d->latch  = d->ptr[d->cur];
            break;
        case 0x08:
            /* acc <- register rr (the kernel saves context with 081A 9075 ...
               and loads pointer 0 with 0810). Registers 10h-17h are the
               pointers. Round 2's "AND" reading was register 11h being 0. */
            if (l < 0x80)
                d->acc = ((l & 0x78) == 0x10) ? d->ptr[l & 7] : d->reg[l];
            else
                unknown(d, w);
            break;
        case 0x09: case 0x89:
            npc = pop(d);
            break;
        case 0x5f:
            /* 5F rr imm (two words; round 12: 5F00 AE4C swallowed AE4C, and
               round 11's "return" was EF00 after the swallowed word): bit-test
               flag <- ([rr] == imm). The DOS FM program uses it on counters:
               5F11 003F, then reset [11h] or count it up. GUESS: equality
               (the probes only saw it clear). */
            d->tc = rd(d, ea(d, l)) == w2;
            break;
        case 0xa2:                              /* returned with low byte 00h/80h (round 4) */
            if (l == 0x00 || l == 0x80)
                npc = pop(d);
            else
                unknown(d, w);
            break;
        case 0x0a:                              /* acc << 1, bit 15 of [rr] in (round 2) */
            d->acc = (int32_t) (((uint32_t) d->acc << 1) | (rd(d, ea(d, l)) >> 15));
            break;
        case 0x0c:                              /* OUT port <- [rr] */
            a = rd(d, ea(d, l));
            if ((w2 & 0xf000) == 0x4000)
                dma_out(d, w2, a);
            else if (d->host.io_out)
                d->host.io_out(d->host.priv, w2, a);
            break;
        case 0x50: case 0x51: case 0x52: case 0x53: {
            uint16_t ad = ea(d, l);
            uint16_t v  = rd(d, ad);
            if (h & 1)
                d->acc -= d->p;
            else
                d->acc += d->p;
            if (h != 0x50)
                d->t = (int16_t) v;
            d->p = (int32_t) d->t * sx(v);
            (void) ad;
            break;
        }
        case 0x60: d->acc += sx(rd(d, ea(d, l))); break;
        case 0x61: {                            /* round 14: saturates (SpkVirt's full-scale mix gave 7FFFh/8000h) */
            int64_t sum = (int64_t) d->acc + (int32_t) ((uint32_t) rd(d, ea(d, l)) << 16);
            d->acc = sum > INT32_MAX ? INT32_MAX : sum < INT32_MIN ? INT32_MIN : (int32_t) sum;
            break;
        }
        case 0x62:                              /* round 15: unsigned (the DOS FM noise LFSR adds its low word) */
            d->acc = sat32((int64_t) d->acc + rd(d, ea(d, l))); break;
        case 0x63:
            d->acc = sat32((int64_t) d->acc + sx(rd(d, ea(d, l)))); break;
        case 0x6c: d->acc ^= rd(d, ea(d, l)); break;   /* round 6: XOR */
        case 0x6d: d->acc |= rd(d, ea(d, l)); break;   /* round 6: OR */
        case 0x64: d->acc -= sx(rd(d, ea(d, l))) + 1; break;   /* round 6: acc + ~x */
        case 0x66: case 0x67:
            d->acc -= sx(rd(d, ea(d, l))); break;
        case 0x65: d->acc -= (int32_t) ((uint32_t) rd(d, ea(d, l)) << 16); break;
        case 0x68: (void) ea(d, l); d->acc = 0x8000; break;
        case 0x69: case 0x6b:
            d->acc = sx(rd(d, ea(d, l)));
            break;
        case 0x6a: case 0x6e:                   /* load high word */
            d->acc = (int32_t) ((uint32_t) rd(d, ea(d, l)) << 16); break;
        /* product to accumulator (rounds 2, 4, 5): 70/72 acc += P, 71 acc = P,
           74 acc -= P; 72 also moves its operand up one word */
        case 0x70: d->acc += d->p; d->t = (int16_t) rd(d, ea(d, l)); break;   /* round 14: T <- [mm] too, like 71 (SpkVirt's 71AD 54AC 70AD 54AC chains) */
        case 0x71: d->acc = d->p; d->t = (int16_t) rd(d, ea(d, l)); break;   /* round 12: T <- [mm] too (7180 then BE80 E9C8: P = 1110h x E9C8h) */
        case 0x72: a = ea(d, l); d->acc += d->p; wr(d, a + 1, rd(d, a)); break;
        case 0x77: a = ea(d, l); wr(d, a + 1, rd(d, a)); unknown(d, w); break; /* moves; rest unknown */
        case 0xaa: case 0xab:
            /* AA/AB mm (round 12, from a clean state): per tap, acc += P, then
               P <- coefficient x [pointer] << shift (shift from 0F rr). The
               coefficient is program memory at r1F + tap, the tap counting
               through a BEC5 repeat as well as the 0B step count (a fresh AA
               starts again at r1F). The first tap of a repeat loads acc from
               P instead of adding. The pointer steps per tap by the mode's
               bits 6-4 (0 none, 1 down, 2 up), wrapping in its ring.
               Measured: [1024h] = 5550h x 4000h = 15540000h in P; two AA80
               in a row: acc += 15540000h, P the same again; BEC5 0003 AA80
               over 4000h/2000h/1000h/0800h: P = 02AA8000h, acc = 25530000h.
               ESMGR's rate converter then does BE04 (acc += P), BE1E, BE10
               (acc << 1). AB does the same and also moves the sample up one word (a delay-line shift). */
            if (l & 0x80) {
                int      n    = d->step + 1, k;
                int      pn   = d->cur;
                int      dir  = (l >> 4) & 7;
                int      in_r = d->rpt && pc == d->rpt_pc;
                uint16_t cp   = d->reg[0x1f] + (in_r ? d->rpt_k * n : 0);
                for (k = 0; k < n; k++) {
                    if (in_r && d->rpt_k == 0 && k == 0)
                        d->acc = 0;     /* round 14: the old P is dropped (SpkVirt's FIR, after BE04 left
                                           the previous sample's last product in P); round 12 had P = 0 */
                    else
                        d->acc = sat32((int64_t) d->acc + d->p);
                    uint16_t x = rd(d, d->ptr[pn]);
                    d->p = (int32_t) ((int64_t) (int16_t) x * (int16_t) d->prog[(cp + k) & (MDSP_PROG_WORDS - 1)] << d->pshift);
                    if (h == 0xab)              /* AB also shifts the delay line: [p + 1] <- [p] (AB80: 1025h <- 5550h) */
                        wr(d, d->ptr[pn] + 1, x);
                    uint16_t old = d->ptr[pn];
                    if (dir == 2)
                        d->ptr[pn]++;
                    else if (dir == 1)
                        d->ptr[pn]--;
                    ring_wrap(d, pn, old);
                }
                d->step = 0;
                mode_step(d, (uint8_t) (l & 0x8f));   /* select, no further step */
            } else
                unknown(d, w);
            break;
        case 0x74: (void) ea(d, l); d->acc -= d->p; break;
        /* ---- round 11, from the programs' own instruction words */
        case 0x73:                              /* T <- [rr] (7311 5414: P = 15; acc kept) */
            d->t = (int16_t) rd(d, ea(d, l));
            break;
        case 0x54: case 0x55:                   /* P <- T x [rr], signed; acc kept (8001h x 7FFFh = C000FFFFh) */
            /* round 14: shifted by the product shift, as AA (SpkVirt's IIR; round 11 had shift 0) */
            d->p = (int32_t) ((int64_t) d->t * (int16_t) rd(d, ea(d, l)) << d->pshift);
            break;
        case 0x5c: a = ea(d, l); wr(d, a, rd(d, a) ^ w2); break;   /* [rr] ^= imm (1110h ^ B800h = A910h) */
        case 0x5d: a = ea(d, l); wr(d, a, rd(d, a) | w2); break;   /* [rr] |= imm (1110h | 0020h = 1130h) */
        case 0x5e: a = ea(d, l); wr(d, a, rd(d, a) & w2); break;   /* [rr] &= imm (1110h & FF8Fh = 1100h) */
        case 0xb0: case 0xb1: case 0xb2: case 0xb3:
        case 0xb4: case 0xb5: case 0xb6: case 0xb7:  /* pointer n <- ii (B103: p1 = 0003h) */
            d->ptr[h & 7] = l;
            if (d->cur == (h & 7))
                d->latch = l;
            break;
        case 0xff:
            /* Round 14: FF cc is a delayed conditional return: the next two
               instructions run, then the return. SpkVirt ends its mixing pass
               with FF00 followed by "stp 0Fh, p2" (the output pointer update,
               which the card does make) and runs its crosstalk section once,
               not twice; FF44 after "sub acc, #11" is its "no output space" exit. */
            if (cond_f(d, l) && d->sp > 0)     /* with an empty stack (round 11 tests) the card went on */
                d->pend = pop(d), d->pend_n = 2;
            break;
        case 0xf5: case 0xf7:                   /* the next two words run only if the condition holds */
            if (!cond_f(d, l))
                d->skip = 2;
            break;
        case 0xf6:                              /* GUESS: never ran the next two words in round 11 (another flag?) */
            d->skip = 2;
            break;
        case 0xf2: case 0xf3: case 0xfb:
            /* delayed conditional jumps: the next two instructions run
               first (F200 then B810 9030: both ran, then the jump). F2 also
               needs the bit-test flag clear. */
            if (cond_f(d, l) && (h != 0xf2 || !d->tc))
                d->pend = w2, d->pend_n = 2;
            break;
        case 0x7d:                              /* 7D80 aaaa: delayed jump */
            if (l & 0x80) {
                mode_step(d, l);
                d->pend = w2, d->pend_n = 2;
            } else
                unknown(d, w);
            break;
        case 0x7f:
            /* 7F mm aaaa: the delayed form of 7B, a counted loop: branch if
               the current pointer is non-zero, then step/select per mm.
               Round 11 only saw it taken (the current pointer was 1020h);
               SpkVirt_CRL and Pos3D close their voice and tap loops with it
               (lea @p6, 7F9B 0977). */
            if (l & 0x80) {
                uint16_t old = d->ptr[d->cur];
                mode_step(d, l);
                if (old != 0)
                    d->pend = w2, d->pend_n = 2;
            } else
                unknown(d, w);
            break;
        case 0x7e:
            /* 7E mm aaaa: delayed call (round 11 saw only the two delay
               slots run, then the jump). Round 13: SpkVirt calls its
               per-channel filter at 0979h twice with "ldp p1, 1Ah; 7E89 0979"
               and "ldp p1, 1Bh; 7E89 0979"; it ends with EF00, and the card
               updated both channels' table entries. */
            if (l & 0x80) {
                mode_step(d, l);
                d->pend = w2, d->pend_n = 2, d->pend_call = 1;
            } else
                unknown(d, w);
            break;
        case 0x0f:                              /* round 12: product shift for AA/AB <- [rr] & 3 (0F04 with [1004h] = 4336h: x4) */
            d->pshift = rd(d, ea(d, l)) & 3;
            break;
        case 0xad:
            /* AD mm: move [pointer] to data address r1F, r1F + 1. GUESS from
               the DOS-box FM kernel's refill handler: r1F <- [1307h], then
               16 x ADA0 copies the 16 synthesized words into the WaveCache
               lines of channels 56/57 (the Windows kernel does the same with
               A9A0 05C0h). */
            a = ea(d, l);
            wr(d, d->reg[0x1f], rd(d, a));
            d->reg[0x1f]++;
            break;
        case 0x7c:                              /* 7C ii (bit 7 clear): current pointer -= ii (7C18: 1020h -> 1008h) */
            if (!(l & 0x80)) {
                d->ptr[d->cur] -= l;
                d->latch = d->ptr[d->cur];
            } else
                unknown(d, w);
            break;
        case 0x79: npc = w2; break;             /* JMP */
        case 0x7b:
            /* 7B mm aaaa, a counted loop: steps the current pointer like any
               mode byte (then selects pointer mm & 7 if bit 3 is set) and
               branches if the stepped pointer was non-zero before the step.
               The rate converter does lea @p7, 7B98 (p7 counts, p0 is
               selected for the loop body); round 7's 7B9F delay entered with
               pointer 0 current and left it one lower. */
            if (l & 0x80) {
                int      n   = d->cur;
                uint16_t old = d->ptr[n];
                mode_step(d, l);
                if (old != 0)
                    npc = w2;
            } else
                unknown(d, w);
            break;
        case 0x7a: push(d, npc); npc = w2; break; /* CALL */
        case 0x80:
            /* store pointer 0 (81-87: pointers 1-7, round 6). The kernel's
               S/PDIF routine does 0CA0 (OUT through pointer 0, then +1) and
               8068 to keep its buffer position at data 1068h. */
            wr(d, ea(d, l), d->ptr[0]);
            break;
        case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
            wr(d, ea(d, l), d->ptr[h & 7]);    /* round 6: store pointer n */
            break;
        case 0x88:                              /* register rr <- acc (10h-17h: pointers) */
            if ((l & 0x78) == 0x10) {
                d->ptr[l & 7] = (uint16_t) d->acc;
                d->latch      = d->ptr[d->cur];
            } else
                d->reg[l & 0x7f] = (uint16_t) d->acc;
            break;
        case 0x8b: mode_step(d, l); break;      /* pointer step/select, no access */
        case 0x0b:                              /* round 6: pointer step extra = [rr] (GUESS: one-shot?) */
            d->step = rd(d, ea(d, l));
            break;
        case 0x78:                              /* round 6: current pointer += ii */
            d->ptr[d->cur] += l;
            d->latch = d->ptr[d->cur];
            break;
        case 0xa0:                              /* round 2/6: doubles acc with a pointer operand only */
            if (l >= 0x80) {
                (void) ea(d, l);
                d->acc <<= 1;
            }
            break;
        case 0x75:                              /* round 6: P high word <- [rr] */
            d->p = (int32_t) (((uint32_t) rd(d, ea(d, l)) << 16) | ((uint32_t) d->p & 0xffff));
            break;
        case 0x8d:                              /* round 14: [rr] <- high word of P
                                                   (SpkVirt: 7324 54A9 8D52, centre x 2D50h; round 6 had P = 0) */
            wr(d, ea(d, l), (uint16_t) ((uint32_t) d->p >> 16));
            break;
        case 0x8c: case 0xa4:                   /* round 6: store an internal register (0 in tests) */
            wr(d, ea(d, l), 0);
            break;
        case 0xa6:
            /* Round 13: table read. [@mm] <- program memory at acc (+1 per
               repeat). SpkVirt copies its 16-word table at 0866h into 201Ch
               with "ld acc,#0866; rpt 16; A6A0". Round 6 read empty program
               memory, hence FFFFh there. */
            {
                uint16_t pa = (uint16_t) (d->acc + (d->rpt ? d->rpt_k : 0));
                /* only 0000-03FFh and 0800-0BFFh exist; rounds 2 and 6 read
                   FFFFh at 1234h and similar */
                wr(d, ea(d, l), ((pa & 0xf000) || (pa & 0x0400)) ? 0xffff : d->prog[pa]);
            }
            break;
        case 0xac:                              /* round 6: store an internal register (FFFFh in tests) */
            wr(d, ea(d, l), 0xffff);
            break;
        case 0x0d:
            /* Round 9: 0D rr sets the data page from [rr]. The kernel stores a
               descriptor page (40h = the converter block at 2000h) at 103Ch,
               then 0D3C, then reads fields 05h/06h/11h/12h; BC20 goes back. */
            d->dp = (uint8_t) rd(d, ea(d, l));
            break;
        case 0x0e:
            /* Round 6: stopped test programs (no state dump). GUESS: a wait. */
            d->waiting = 1;
            break;
        case 0xae: wr(d, ea(d, l), w2); break;
        case 0xaf:
            wr(d, ea(d, l), d->host.io_in ? d->host.io_in(d->host.priv, w2) : 0);
            break;
        case 0xb8: d->acc += l; break;
        case 0xb9: d->acc = l; break;
        case 0xba: d->acc -= l; break;
        case 0xbc: d->dp = l; break;
        case 0xbb:                              /* GUESS: repeat next instruction l + 1 times (BB0F before A9A0) */
            d->rpt    = l + 1;
            d->rpt_pc = npc;
            d->rpt_k  = 0;
            break;
        case 0xa9:
            if (l & 0x80) {                     /* A9 mm aaaa: [aaaa++] <- [@mm] (with BB, a block copy) */
                uint16_t src = ea(d, l);
                uint16_t dst = w2 + d->blkmove;
                wr(d, dst, rd(d, src));
                d->blkmove++;
                if (!(d->rpt && pc == d->rpt_pc && d->rpt > 1))
                    d->blkmove = 0;
            } else if (l == 0x00)
                npc = pop(d);
            else
                unknown(d, w);
            break;
        case 0xbe:
            if (l == 0xc5 || l == 0xc4) {       /* repeat next instruction w2 + 1 times.
                                                   Round 13: SpkVirt's "BEC4 0253; st @p0+" clears
                                                   202Ch-227Fh on the card, so C4 repeats too
                                                   (how it differs from C5 is unknown) */
                d->rpt    = w2 + 1;
                d->rpt_pc = npc;
                d->rpt_k  = 0;
            } else if (l == 0xc6) {             /* GUESS: block loop to w2, count in reg 09h */
                d->blk       = d->reg[0x09] + 1;
                d->blk_start = npc;
                d->blk_end   = w2;
            } else if (l == 0x01) {
                d->acc = ~d->acc;               /* round 6 */
            } else if (l == 0x02) {
                d->acc = -d->acc;
            } else if (l == 0x03) {
                d->acc = d->p;                  /* round 11: 5480 BE03 gave acc = P (round 6 had P = 0) */
            } else if (l == 0x04) {
                d->acc = sat32((int64_t) d->acc + d->p);   /* round 12: 7311 5414 BE04: acc = 15 */
            } else if (l == 0x10) {
                d->acc = sat32((int64_t) d->acc * 2);      /* round 12: AA80 BE04 BE1E BE10 doubled acc */
            } else if (l == 0x1e) {
                /* Round 14: accB <- acc. SpkVirt keeps its first biquad's
                   sum with it and takes it back with BE1F for the other
                   channel; no visible effect in round 12 (the rate converter's
                   BE04 BE1E BE10 only saves it). */
                d->accb = d->acc;
            } else if (l == 0x1f) {
                d->acc = d->accb;               /* round 14: acc <- accB (round 6's "clear" had accB = 0) */
            } else if (l == 0x59) {
                d->acc = 0;                     /* round 12: clears acc and P */
                d->p   = 0;
            } else if (l == 0x80) {
                d->p = d->t * (int16_t) w2;     /* round 12: BE80 nnnn: P <- T x imm */
            } else if (l == 0x12 || l == 0x1c || l == 0x1d) {
                d->acc = 0;                     /* GUESS for 59/1C-1F: they cleared acc in round 6 */
            } else if (l == 0x14) {
                /* Round 15: shift left through the carry. The DOS FM noise
                   generator (a 23-bit XNOR LFSR, taps 22 and 9, as the
                   OPL3's) does ">>9; BE17" to put the feedback bit in the
                   carry, then loads the state and does BE14. */
                uint32_t a = (uint32_t) d->acc;
                d->acc   = (int32_t) ((a << 1) | d->carry);
                d->carry = a >> 31;
            } else if (l == 0x17) {
                d->carry = d->acc & 1;          /* round 15: shift right, bit 0 to the carry */
                d->acc >>= 1;
            } else if (l == 0x1a) {
                d->acc ^= d->accb;              /* round 15: acc ^= second accumulator (the LFSR's tap XOR) */
            } else if (l == 0x09 || l == 0x0c || l == 0x16) {
                d->acc <<= 1;
            } else if (l == 0x0a || l == 0x0d || l == 0x15) {
                d->acc >>= 1;
            } else if (l == 0x19) {
                d->acc -= 1;
            } else if (l == 0x3a && d->depth > 0) {
                npc = pop(d);                   /* round 8: return from interrupt, interrupts on */
                irq_return(d);
                d->ie = 1;
            } else if (l == 0x3a && d->sp > 0) {
                npc  = pop(d);                  /* GUESS (round 15 checks): outside an interrupt, a */
                d->ie = 1;                      /* return from a call, interrupts on */
            } else if (l == 0x30) {
                /* Call the address in acc. The kernel's main loop walks a
                   task list (1020h: 0800h = the rate converter), loads each
                   entry into acc and does BE30; the converter ends in EF00.
                   Probes that "woke" BE30 had called whatever acc held. */
                push(d, npc);
                npc = (uint16_t) (d->acc & 0x0fff);
            } else if (l == 0x40) {
                if (!d->ie)
                    d->ie_delay = 2;            /* round 8: BE41 BE40 BE41 let nothing in */
                d->ie = 1;                      /* round 7 */
            } else if (l == 0x41) {
                d->ie = 0;
            } else if (l == 0x20 || l == 0x21 || l == 0x38 || l == 0x3a || l == 0x3d || (l >= 0x60 && l < 0x80)) {
                /* Rounds 6-8: wait until an interrupt is taken (never, with
                   interrupts off). The kernel idles in BE30. BE38 never woke
                   in round 7; the others woke but resumed oddly on the real
                   chip (round 8), which the kernel avoids. */
                d->waiting = 1;
            } else if (!(l & 0x80)) {
                /* BE04/10/1E/40/41/43/47 etc.: no visible effect on acc */
            } else
                unknown(d, w);
            break;
        case 0xbf:
            if ((l & 0xf0) == 0xe0) {
                /* Rounds 14-16: BFEn (one word): acc >>= n + 1, arithmetic.
                   SpkVirt's downmix halves the front channels with BFE0; the
                   DOS FM noise generator takes its tap with BFE8 (>> 9); the
                   FM voice loop does BFE7 then BFB0 00FF (a table index). */
                d->acc >>= (l & 15) + 1;
                break;
            }
            if (l >= 0x80 && l < 0xe0) {
                /* BF8n-BFDn nnnn: acc op (imm << n). 8 load (round 2);
                   9 add, A subtract, B AND, C OR, D XOR from the kernel:
                   BFB0 403F masks the DMA word, BFC0 0200 sets a flag bit,
                   BFD0 0001 toggles 107Eh, BFA0 0AC4 is a counter limit. */
                int32_t im = sx(w2) << (l & 15);
                switch (l >> 4) {
                    case 0x8: d->acc = im; break;
                    case 0x9: d->acc += im; break;
                    case 0xa: d->acc -= im; break;
                    case 0xb: d->acc &= im; break;
                    case 0xc: d->acc |= im; break;
                    case 0xd: d->acc ^= im; break;
                }
            } else if (l & 0x80)
                d->acc = sx(w2) << (l & 15);
            else if ((l & 0xf8) == 0x08) {      /* BF08+n: pointer n <- imm (kernel: BF09 1000 then 69A9) */
                d->ptr[l & 7] = w2;
                d->latch      = d->ptr[0];
            } else
                d->reg[l & 0x7f] = w2;
            break;
        case 0xef:
            if (cond(d, l)) {
                npc = pop(d);
                /* round 8: EF00 also leaves a handler, but interrupts stay off */
                if (d->depth > 0 && d->depth <= 16 && d->sp == d->sv_sp[d->depth - 1])
                    irq_return(d);
            }
            break;
        default:
            unknown(d, w);
            if (l >= 0x80)
                (void) ea(d, l);
            break;
    }

    /* repeat (BEC5) and block loop (BEC6) */
    if (d->rpt && pc == d->rpt_pc) {
        d->rpt_k++;
        if (--d->rpt > 0)
            npc = pc;
    } else if (d->blk && pc == d->blk_end && npc == (uint16_t) (pc + len)) {
        if (--d->blk > 0)
            npc = d->blk_start;
    }
    if (pend >= 0) {                            /* this was a delay slot */
        if (pcall)
            push(d, npc);
        npc = (uint16_t) pend;
    }
    d->pc = npc;
    d->steps++;
}
// clang-format on

int
mdsp_run(mdsp_t *d, int n)
{
    int i;
    for (i = 0; i < n && d->running; i++) {
        if (d->dma_data_t && !--d->dma_data_t)
            dma_land(d);
        if (d->dma_irq_t && !--d->dma_irq_t)
            d->pending |= 1u << MDSP_IRQ_DMA;
        if (d->ie_delay)
            d->ie_delay--;
        else if (d->ie && d->pending && !d->rpt)
            take_irq(d);
        if (d->waiting) {
            if (!d->dma_data_t && !d->dma_irq_t)
                break; /* nothing can wake it inside this call */
            continue;
        }
        if (d->host.trace)
            d->host.trace(d->host.priv, d);
        step(d);
    }
    return i;
}

/* ------------------------------------------------------------------ disassembler */
int
mdsp_disasm(const uint16_t *w, uint16_t pc, char *buf, int len)
{
    uint8_t h = w[0] >> 8, l = w[0] & 0xff;
    int     n = mdsp_ins_len(w[0]);
    char    op[16];

    if (l >= 0x80)
        snprintf(op, sizeof op, "@%s%d%s", (l & 8) ? "p" : "L", (l & 8) ? (l & 7) : 0,
                 ((l >> 4) & 7) == 1 ? "-" : ((l >> 4) & 7) == 2 ? "+"
                     : ((l >> 4) & 7)                            ? "?"
                                                                 : "");
    else
        snprintf(op, sizeof op, "%02Xh", l);
#define P(...) snprintf(buf, len, __VA_ARGS__)
    if (h >= 0x10 && h <= 0x1f)
        P("ld    acc, %s<<%d", op, h & 15);
    else if (h >= 0x20 && h <= 0x2f)
        P("add   acc, %s<<%d", op, h & 15);
    else if (h >= 0x30 && h <= 0x3f)
        P("sub   acc, %s<<%d", op, h & 15);
    else if (h >= 0x40 && h <= 0x4f)
        P("btst  %s, bit %d", op, 15 - (h & 15));
    else if (h <= 0x07 && h != 0x00)
        P("ldp   p%d, %s", h, op);
    else if (h >= 0x90 && h <= 0x97)
        P("st    %s, acc<<%d.lo", op, h & 7);
    else if (h >= 0x98 && h <= 0x9f)
        P("st    %s, acc<<%d.hi", op, h & 7);
    else if (h >= 0xe0 && h <= 0xee)
        P("b%02X   cc=%02X, %04X", h, l, w[1]);
    else
        switch (h) {
            case 0x00:
                P("ldp   p0, %s", op);
                break;
            case 0x08:
                P("ld    acc, r%02X", l);
                break;
            case 0xa9:
                if (l & 0x80)
                    P("move  [%04X+], %s", w[1], op);
                else
                    P("retA9");
                break;
            case 0xbb:
                P("rpt   %d", l + 1);
                break;
            case 0x09:
            case 0x89:
            case 0x5f:
            case 0xa2:
                P("ret%02X", h);
                break;
            case 0x0c:
                P("out   %04X, %s", w[1], op);
                break;
            case 0x50:
                P("mac   %s (+P, P=T*x)", op);
                break;
            case 0x51:
                P("msuT  %s (-P, T=x, P=T*x)", op);
                break;
            case 0x52:
                P("macT  %s (+P, T=x, P=T*x)", op);
                break;
            case 0x53:
                P("msuT  %s (-P, T=x, P=T*x)", op);
                break;
            case 0x61:
                P("addh  acc, %s", op);
                break;
            case 0x62:
            case 0x63:
            case 0x6c:
            case 0x6d:
                P("add%02X acc, %s", h, op);
                break;
            case 0x64:
            case 0x66:
            case 0x67:
                P("sub%02X acc, %s", h, op);
                break;
            case 0x65:
                P("subh  acc, %s", op);
                break;
            case 0x68:
                P("ld    acc, 8000h");
                break;
            case 0x69:
                P("ld    acc, %s", op);
                break;
            case 0x6a:
                P("ldh   acc, %s", op);
                break;
            case 0x70:
                P("add   acc, P");
                break;
            case 0x71:
                P("ld    acc, P");
                break;
            case 0x72:
                P("add   acc, P; move %s", op);
                break;
            case 0x74:
                P("sub   acc, P");
                break;
            case 0x79:
                P("jmp   %04X", w[1]);
                break;
            case 0x7a:
                P("call  %04X", w[1]);
                break;
            case 0x7e:
                P("dcall %04X (2 slots)", w[1]);
                break;
            case 0xa6:
                P("tblr  %02X <- prog[acc]", l);
                break;
            case 0x80:
                P("st    %s, latch", op);
                break;
            case 0x81:
            case 0x82:
            case 0x83:
            case 0x84:
            case 0x85:
            case 0x86:
            case 0x87:
                P("stp   %s, p%d", op, h & 7);
                break;
            case 0x88:
                P("mov   r%02X, acc", l);
                break;
            case 0x8b:
                P("lea   %s", op);
                break;
            case 0xae:
                P("st    %s, #%04X", op, w[1]);
                break;
            case 0xaf:
                P("in    %s, %04X", op, w[1]);
                break;
            case 0xb8:
                P("add   acc, #%02X", l);
                break;
            case 0xb9:
                P("ld    acc, #%02X", l);
                break;
            case 0xba:
                P("sub   acc, #%02X", l);
                break;
            case 0xbc:
                P("page  %02X", l);
                break;
            case 0xbe:
                if (l == 0xc5 || l == 0xc4)
                    P("rpt   %d", w[1] + 1);
                else if (l == 0xc6)
                    P("loop  to %04X", w[1]);
                else
                    P("ctl   %02X%s", l, n == 2 ? " +imm" : "");
                break;
            case 0xbf:
                if (l & 0x80)
                    P("ld    acc, #%04X<<%d", w[1], l & 15);
                else if ((l & 0xf8) == 0x08)
                    P("ldp   p%d, #%04X", l & 7, w[1]);
                else
                    P("mov   r%02X, #%04X", l, w[1]);
                break;
            case 0xef:
                P("ret?  cc=%02X", l);
                break;
            case 0xff:
                P("dret  cc=%02X (2 slots)", l);
                break;
            default:
                if (n == 2)
                    P("?%04X %04X", w[0], w[1]);
                else
                    P("?%04X", w[0]);
        }
#undef P
    (void) pc;
    return n;
}
