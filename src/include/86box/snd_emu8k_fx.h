/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          EMU8000 low-level 64-slot effects processor (reverb, chorus, EQ).
 *          Implemented purely from the hardware specification and CT1920
 *          Goldfinch measurements published by florian3:
 *          https://www.fptr.net/emu8000-effects/index.html
 *          https://www.fptr.net/emu8000-effects/delay.html
 *
 *          Copyright 2026 86Box contributors.
 */
#ifndef SOUND_EMU8K_FX_H
#define SOUND_EMU8K_FX_H

#include <stdint.h>

#define EMU8K_FX_SLOTS         64
#define EMU8K_FX_REGS          16
#define EMU8K_FX_RAM_MAX_WORDS 65536
#define EMU8K_FX_RAM_MASK_16K  0x3FFFu /* Measured 64K x 4 DRAM on CT1920 Goldfinch */
#define EMU8K_FX_RAM_MASK_64K  0xFFFFu /* Full 16-bit address space (256K x 4 DRAM) */

typedef struct emu8k_fx_uop_t {
    uint16_t offset;
    uint8_t  kind;  /* Flat decoded opcode */
    uint8_t  flags; /* Bitfield: read mem, moving offset, early/late FIFO pop */
    uint8_t  a;     /* Register a (or even pair base for groups 6/7) */
    uint8_t  p;     /* Nibble p */
    uint8_t  q;     /* Nibble q (or even pair base for group 7 / shift amount) */
    uint8_t  c;     /* Full byte c */
} emu8k_fx_uop_t;

typedef struct emu8k_fx_t {
    emu8k_fx_uop_t uops[EMU8K_FX_SLOTS];
    int32_t        regs[EMU8K_FX_REGS]; /* Signed 24-bit registers R0..RF */
    int32_t        read_queue[4];       /* 4-entry delay memory read FIFO */
    int32_t        write_stage_prev;    /* Writeback result W from slot i-1 */
    int32_t        write_stage_due;     /* Writeback result W from slot i-2 */
    int32_t        rf_stage_prev;       /* RF pipelined for slot i+1 */
    int32_t        rf_stage_active;     /* RF tap active in slot i */
    uint16_t       delay_ptr;           /* 16-bit ring pointer (advances at slot 63) */
    uint16_t       delay_mask;          /* Storage wrap mask (0x3FFF or 0xFFFF) */
    uint16_t       prev_writes;         /* Registers written by previous slot */
    uint8_t        read_rd_idx;         /* Read queue pop position (0..3) */
    uint8_t        read_wr_idx;         /* Read queue push position (0..3) */

    /* Exact idle fast-path metadata (recomputed lazily when program changes). */
    uint8_t        idle_dirty;
    uint8_t        idle_capable;
    uint8_t        idle_accum_count;
    uint8_t        ram_is_zero;
    uint8_t        idle_accum_dst[4];
    uint8_t        idle_accum_inc[4];
    uint32_t       quiet_frames;

    int32_t        delay_ram[EMU8K_FX_RAM_MAX_WORDS];
} emu8k_fx_t;

void    emu8k_fx_reset(emu8k_fx_t *fx);
void    emu8k_fx_set_ram_size(emu8k_fx_t *fx, int dram_k);
void    emu8k_fx_set_slot(emu8k_fx_t *fx, unsigned slot_idx, uint16_t offset, uint16_t word);
void    emu8k_fx_set_word(emu8k_fx_t *fx, unsigned init_bank, unsigned index, uint16_t val);
void    emu8k_fx_host_write_reg(emu8k_fx_t *fx, unsigned reg_idx, uint32_t val24);
int32_t emu8k_fx_clamp24(int32_t x);
int32_t emu8k_fx_wrap24(int32_t x);
void    emu8k_fx_mix_voice(int32_t bus[4], int32_t voice_sample, uint16_t cv, const uint8_t gain[4]);
void    emu8k_fx_step_slot(emu8k_fx_t *fx, unsigned slot_idx, const int32_t bus[4], int32_t next_reverb);
void    emu8k_fx_process_frame(emu8k_fx_t *fx, const int32_t bus[4], int32_t next_reverb,
                               int32_t *out_l, int32_t *out_r);
void    emu8k_fx_process_block(emu8k_fx_t *fx, const int32_t (*bus)[4], int32_t prev_bus[4],
                               int32_t *out_stereo, int count, int unmuted);
void    emu8k_fx_load_default_program(emu8k_fx_t *fx, uint16_t init1[32], uint16_t init2[32],
                                      uint16_t init3[32], uint16_t init4[32]);

#endif /* SOUND_EMU8K_FX_H */
