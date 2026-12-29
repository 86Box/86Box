/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          EMU8000 low-level 64-slot effects processor (reverb, chorus, EQ).
 *          Based on hardware measurements and documentation by florian3:
 *          https://www.fptr.net/emu8000-effects/index.html
 *
 *          Copyright 2026 86Box contributors.
 */
#ifndef SOUND_EMU8K_FX_H
#define SOUND_EMU8K_FX_H

#include <stdint.h>

#define EMU8K_FX_SLOTS         64
#define EMU8K_FX_REGS          16
#define EMU8K_FX_RAM_MAX_WORDS 65536
#define EMU8K_FX_RAM_MASK_16K  0x3FFFu /* Measured 64K x 4 DRAM on AWE32/Goldfinch */
#define EMU8K_FX_RAM_MASK_64K  0xFFFFu /* Full 16-bit address space (256K x 4) */

typedef struct emu8k_fx_t {
    uint16_t off[EMU8K_FX_SLOTS];
    uint16_t op[EMU8K_FX_SLOTS];
    int32_t  r[EMU8K_FX_REGS]; /* Signed 24-bit registers R0..RF */
    int32_t  buf[4];           /* 4-entry delay read FIFO */
    int32_t  pipe[2];          /* 2-slot write pipeline (W of slot i-2) */
    int32_t  tap[2];           /* 2-slot RF pipeline for offsets 0/1 and 0aFq */
    uint16_t n;                /* 16-bit delay pointer */
    uint16_t ram_mask;         /* Storage wrap mask (0x3FFF for 16K words) */
    uint8_t  head;             /* FIFO pop index (0..3) */
    uint8_t  tail;             /* FIFO push index (0..3) */
    uint16_t last;             /* Bitmask of registers written by previous slot */
    int32_t  ram[EMU8K_FX_RAM_MAX_WORDS];
} emu8k_fx_t;

void    emu8k_fx_reset(emu8k_fx_t *fx);
void    emu8k_fx_set_ram_size(emu8k_fx_t *fx, int dram_k);
void    emu8k_fx_set_word(emu8k_fx_t *fx, unsigned init_bank, unsigned index, uint16_t val);
int32_t emu8k_fx_sat(int32_t x);
int32_t emu8k_fx_wrap(int32_t x);
int32_t emu8k_fx_gain(int32_t x, uint32_t c, int b);
int32_t emu8k_fx_delay_encode(int32_t x);
void    emu8k_fx_mix_voice(int32_t bus[4], int32_t sample, uint16_t cv, const uint8_t gain[4]);
void    emu8k_fx_slot(emu8k_fx_t *fx, int i, const int32_t bus[4], int32_t next0);
void    emu8k_fx_frame(emu8k_fx_t *fx, const int32_t bus[4], int32_t next0,
                       int32_t *out_l, int32_t *out_r);
void    emu8k_fx_load_default_program(emu8k_fx_t *fx, uint16_t init1[32], uint16_t init2[32],
                                      uint16_t init3[32], uint16_t init4[32]);

#endif /* SOUND_EMU8K_FX_H */
