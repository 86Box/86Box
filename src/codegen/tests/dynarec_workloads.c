/*
 * Fixed-seed, deterministic x86-64 dynarec benchmark workload corpus for M0-M6.
 *
 * Workloads:
 *   1. int_branchy  - Integer/branchy LZ-hash + binary search + 8/16/32-bit ALU/flags
 *   2. int_indirect - Bytecode-interpreter indirect jump-table dispatch (8 targets)
 *   3. fpu_ftol_3d  - Quake-style 3D transform + FDIV + FABS/FCHS/FCOM + MSVC _ftol (FLDCW+FISTP)
 *   4. mmx_3dnow    - AMD K6-2 3DNow! vector dot/PF2ID + MMX PMADDWD/PADDSW with interleaved mem
 *   5. smc_heavy    - Self-modifying code patching immediates and flipping opcodes
 *   6. mem_paging   - Paged (CR0.PG=1) 8 MB working-set strided & pseudo-random loads/stores
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen_profile.h"
#include "dynarec_harness.h"

typedef struct workload_desc_t {
    const char *name;
    const char *category;
    const char *cpu_family;
    uint32_t    default_iters;
    void (*setup)(uint32_t iters);
    uint32_t result_phys;
} workload_desc_t;

static uint32_t
xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

/* --------------------------------------------------------------------------
 * 1. int_branchy: Binary search + hash update + high-byte/flag-heavy branching
 *    Data layout:
 *      0x200000: result checksum (u32)
 *      0x201000: sorted array of 1024 uint32_t keys
 *      0x203000: hash table of 1024 uint32_t entries
 * -------------------------------------------------------------------------- */
static void
setup_int_branchy(uint32_t iters)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    uint32_t rng = 0x12345678u;
    uint32_t acc = 100u;
    for (uint32_t i = 0; i < 1024u; i++) {
        acc += (xorshift32(&rng) & 0x3fu) + 1u;
        harness_mem_w32(0x00201000u + i * 4u, acc);
        harness_mem_w32(0x00203000u + i * 4u, xorshift32(&rng));
    }

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    /* EBP = checksum, EDI = outer iters, ESI = PRNG state */
    xb_u8(&b, 0xbd); xb_u32(&b, 0x9e3779b9u); /* MOV EBP, 0x9e3779b9 */
    xb_u8(&b, 0xbf); xb_u32(&b, iters);       /* MOV EDI, iters */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x13579bdfu); /* MOV ESI, seed */

    uint32_t outer_top = xb_here(&b);
    /* xorshift32 in ESI -> target key in EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0); /* MOV EAX, ESI */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 13); /* SHL EAX, 13 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc6); /* XOR ESI, EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe8); xb_u8(&b, 17); /* SHR EAX, 17 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc6);
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 5);  /* SHL EAX, 5 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc6);

    /* Target key = [0x201000 + (ESI & 1023)*4] + ((ESI >> 10) & 3) */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf2); /* MOV EDX, ESI */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 1023u);
    xb_u8(&b, 0x8b); xb_u8(&b, 0x04); xb_u8(&b, 0x95); xb_u32(&b, 0x00201000u); /* MOV EAX, [0x201000 + EDX*4] */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf2);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xea); xb_u8(&b, 10);
    xb_u8(&b, 0x83); xb_u8(&b, 0xe2); xb_u8(&b, 3);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd0); /* ADD EAX, EDX (target key) */

    /* Binary search: EBX = lo (0), ECX = hi (1023) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xdb); /* XOR EBX, EBX */
    xb_u8(&b, 0xb9); xb_u32(&b, 1023u);

    uint32_t bs_top = xb_here(&b);
    xb_u8(&b, 0x39); xb_u8(&b, 0xcb); /* CMP EBX, ECX */
    xb_u8(&b, 0x77);
    uint32_t j_bs_done = xb_here(&b);
    xb_u8(&b, 0x00);

    /* EDX = (EBX + ECX) >> 1 */
    xb_u8(&b, 0x8d); xb_u8(&b, 0x14); xb_u8(&b, 0x0b); /* LEA EDX, [EBX + ECX] */
    xb_u8(&b, 0xd1); xb_u8(&b, 0xea);                  /* SHR EDX, 1 */
    /* Compare [0x201000 + EDX*4] with EAX */
    xb_u8(&b, 0x3b); xb_u8(&b, 0x04); xb_u8(&b, 0x95); xb_u32(&b, 0x00201000u); /* CMP EAX, [table + EDX*4] */
    xb_u8(&b, 0x74);
    uint32_t j_found = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_u8(&b, 0x72);
    uint32_t j_less = xb_here(&b);
    xb_u8(&b, 0x00);

    /* greater: lo = mid + 1 */
    xb_u8(&b, 0x8d); xb_u8(&b, 0x5a); xb_u8(&b, 0x01); /* LEA EBX, [EDX+1] */
    xb_u8(&b, 0xeb);
    uint32_t j_bs_back1 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_bs_back1, bs_top);

    /* less: hi = mid - 1 (guard mid == 0) */
    uint32_t lbl_less = xb_here(&b);
    xb_patch_rel8(&b, j_less, lbl_less);
    xb_u8(&b, 0x85); xb_u8(&b, 0xd2); /* TEST EDX, EDX */
    xb_u8(&b, 0x74);
    uint32_t j_zero = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_u8(&b, 0x8d); xb_u8(&b, 0x4a); xb_u8(&b, 0xff); /* LEA ECX, [EDX-1] */
    xb_u8(&b, 0xeb);
    uint32_t j_bs_back2 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_bs_back2, bs_top);

    uint32_t lbl_bs_done = xb_here(&b);
    xb_patch_rel8(&b, j_bs_done, lbl_bs_done);
    xb_patch_rel8(&b, j_found, lbl_bs_done);
    xb_patch_rel8(&b, j_zero, lbl_bs_done);

    /* Mix with hash table entry + high-byte ops (stresses 8-bit pool & flags) */
    xb_u8(&b, 0x89); xb_u8(&b, 0xda); /* MOV EDX, EBX */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 1023u);
    xb_u8(&b, 0x8b); xb_u8(&b, 0x0c); xb_u8(&b, 0x95); xb_u32(&b, 0x00203000u); /* MOV ECX, [hash + EDX*4] */
    xb_u8(&b, 0x00); xb_u8(&b, 0xdc); /* ADD AH, BL */
    xb_u8(&b, 0x30); xb_u8(&b, 0xcd); /* XOR CH, CL */
    xb_u8(&b, 0x01); xb_u8(&b, 0xc1); /* ADD ECX, EAX */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc1); xb_u8(&b, 7); /* ROL ECX, 7 */
    xb_u8(&b, 0x89); xb_u8(&b, 0x0c); xb_u8(&b, 0x95); xb_u32(&b, 0x00203000u); /* store back */
    xb_u8(&b, 0x31); xb_u8(&b, 0xcd); /* XOR EBP, ECX */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 3); /* ROL EBP, 3 */

    xb_u8(&b, 0x4f); /* DEC EDI */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t j_outer = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_outer, outer_top);

    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200000u); /* MOV [0x200000], EBP */
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 2. int_indirect: Bytecode interpreter with 8-way indirect JMP dispatch
 *    Data layout:
 *      0x200000: result checksum (u32)
 *      0x201000: jump table of 8 handler EIPs
 *      0x202000: 4096-byte deterministic bytecode stream (opcodes 0..7)
 * -------------------------------------------------------------------------- */
static void
setup_int_indirect(uint32_t iters)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    uint32_t rng = 0xCAFEBABEu;
    for (uint32_t i = 0; i < 4096u; i++) {
        harness_mem_w8(0x00202000u + i, (uint8_t) (xorshift32(&rng) & 7u));
    }

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 8192);

    /* EAX=acc0, EBX=acc1, ECX=iters, EDX=pc_idx, ESI=0x202000, EDI=0x201000 */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x9abcdef0u);
    xb_u8(&b, 0xb9); xb_u32(&b, iters);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2); /* XOR EDX, EDX */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00202000u);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00201000u);

    uint32_t dispatch = xb_here(&b);
    xb_u8(&b, 0x85); xb_u8(&b, 0xc9); /* TEST ECX, ECX */
    xb_u8(&b, 0x74);
    uint32_t j_done = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_u8(&b, 0x49); /* DEC ECX */
    /* EBP = byte [ESI + EDX], EDX = (EDX + 1) & 4095 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0x2c); xb_u8(&b, 0x16); /* MOVZX EBP, byte [ESI + EDX] */
    xb_u8(&b, 0x42); /* INC EDX */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 4095u);
    /* Indirect jump: JMP dword [EDI + EBP*4] */
    xb_u8(&b, 0xff); xb_u8(&b, 0x24); xb_u8(&b, 0xaf);

    uint32_t lbl_done = xb_here(&b);
    xb_patch_rel8(&b, j_done, lbl_done);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd8); /* XOR EAX, EBX */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200000u);
    xb_exit(&b, 0);

    /* 8 distinct handler blocks spaced across cache lines */
    for (int h = 0; h < 8; h++) {
        while ((xb_here(&b) & 63u) != 0)
            xb_u8(&b, 0x90); /* NOP align */
        harness_mem_w32(0x00201000u + (uint32_t) h * 4u, xb_pc(&b));
        switch (h) {
            case 0:
                xb_u8(&b, 0x01); xb_u8(&b, 0xd8); /* ADD EAX, EBX */
                xb_u8(&b, 0x05); xb_u32(&b, 0x11111111u);
                break;
            case 1:
                xb_u8(&b, 0x29); xb_u8(&b, 0xc3); /* SUB EBX, EAX */
                xb_u8(&b, 0xc1); xb_u8(&b, 0xc3); xb_u8(&b, 5); /* ROL EBX, 5 */
                break;
            case 2:
                xb_u8(&b, 0x31); xb_u8(&b, 0xd8); /* XOR EAX, EBX */
                xb_u8(&b, 0xc1); xb_u8(&b, 0xc8); xb_u8(&b, 3); /* ROR EAX, 3 */
                break;
            case 3:
                xb_u8(&b, 0x8d); xb_u8(&b, 0x04); xb_u8(&b, 0x43); /* LEA EAX, [EBX + EAX*2] */
                xb_u8(&b, 0x83); xb_u8(&b, 0xc0); xb_u8(&b, 7);
                break;
            case 4:
                xb_u8(&b, 0x0f); xb_u8(&b, 0xaf); xb_u8(&b, 0xc3); /* IMUL EAX, EBX */
                xb_u8(&b, 0x83); xb_u8(&b, 0xc3); xb_u8(&b, 13);
                break;
            case 5:
                xb_u8(&b, 0x89); xb_u8(&b, 0xc5); /* MOV EBP, EAX */
                xb_u8(&b, 0xc1); xb_u8(&b, 0xed); xb_u8(&b, 7); /* SHR EBP, 7 */
                xb_u8(&b, 0x31); xb_u8(&b, 0xeb); /* XOR EBX, EBP */
                break;
            case 6:
                xb_u8(&b, 0x01); xb_u8(&b, 0xc3); /* ADD EBX, EAX */
                xb_u8(&b, 0x81); xb_u8(&b, 0xf3); xb_u32(&b, 0x5a5a5a5au);
                break;
            case 7:
                xb_u8(&b, 0x93);                  /* XCHG EAX, EBX */
                xb_u8(&b, 0x05); xb_u32(&b, 0x00010007u);
                break;
        }
        xb_u8(&b, 0xe9);
        uint32_t j_back = xb_here(&b);
        xb_u32(&b, 0);
        xb_patch_rel32(&b, j_back, dispatch);
    }
}

/* --------------------------------------------------------------------------
 * 3. fpu_ftol_3d: Quake-style 3D perspective transform + FDIV + MSVC _ftol
 *    Data layout:
 *      0x200000: result checksum (u32)
 *      0x200020: FPU CW saved (u16), CW trunc 0x0F7F (u16), scratch int32 (u32)
 *      0x200040: constants: scale=320.0, half=160.0, bias=1.5, clip=0.01
 *      0x201000: 256 vertices * 32 bytes (double x, y, z, w)
 *      0x204000: 256 output int32 pairs (sx, sy)
 * -------------------------------------------------------------------------- */
static void
setup_fpu_ftol_3d(uint32_t iters)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    harness_mem_w16(0x00200020u, 0x037fu);
    harness_mem_w16(0x00200022u, 0x0f7fu);

    double consts[4] = { 320.0, 160.0, 1.5, 0.01 };
    memcpy(harness_ram_ptr(0x00200040u), consts, sizeof(consts));

    uint32_t rng = 0x2468ace1u;
    for (uint32_t i = 0; i < 256u; i++) {
        double v[4];
        v[0] = ((double) (int32_t) (xorshift32(&rng) & 0x3ffu) - 512.0) * 0.05;
        v[1] = ((double) (int32_t) (xorshift32(&rng) & 0x3ffu) - 512.0) * 0.05;
        v[2] = ((double) (xorshift32(&rng) & 0x3ffu) + 128.0) * 0.02;
        v[3] = 1.0 + (double) (i & 15u) * 0.125;
        memcpy(harness_ram_ptr(0x00201000u + i * 32u), v, sizeof(v));
    }

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0xbd); xb_u32(&b, iters);       /* EBP = outer passes */
    xb_u8(&b, 0x31); xb_u8(&b, 0xdb);         /* EBX = checksum */
    xb_u8(&b, 0xba); xb_u32(&b, 0x00200000u); /* EDX = base consts */

    uint32_t outer = xb_here(&b);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00201000u); /* ESI = vertices */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00204000u); /* EDI = out */
    xb_u8(&b, 0xb9); xb_u32(&b, 256u);        /* ECX = 256 */

    uint32_t inner = xb_here(&b);
    /* inv_z = scale / (z + bias) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x42); xb_u8(&b, 0x40); /* FLD qword [EDX+0x40] (320.0) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x10); /* FLD qword [ESI+16] (z) */
    xb_u8(&b, 0xdc); xb_u8(&b, 0x42); xb_u8(&b, 0x50); /* FADD qword [EDX+0x50] (1.5) */
    xb_u8(&b, 0xde); xb_u8(&b, 0xf9);                  /* FDIVP ST(1), ST(0) -> ST0 = inv_z */

    /* sx = x * inv_z + half */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x06);                  /* FLD qword [ESI+0] (x) */
    xb_u8(&b, 0xd8); xb_u8(&b, 0xc9);                  /* FMUL ST(0), ST(1) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe1);                  /* FABS */
    xb_u8(&b, 0xdc); xb_u8(&b, 0x42); xb_u8(&b, 0x48); /* FADD qword [EDX+0x48] (160.0) */

    /* MSVC _ftol sequence: FNSTCW; FLDCW trunc; FISTP [EDI]; FLDCW old */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x7a); xb_u8(&b, 0x20); /* FNSTCW [EDX+0x20] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x6a); xb_u8(&b, 0x22); /* FLDCW [EDX+0x22] (trunc) */
    xb_u8(&b, 0xdb); xb_u8(&b, 0x1f);                  /* FISTP dword [EDI] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x6a); xb_u8(&b, 0x20); /* FLDCW [EDX+0x20] (restore) */

    /* sy = (-y) * inv_z + half (pops inv_z too) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x08); /* FLD qword [ESI+8] (y) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe0);                  /* FCHS */
    xb_u8(&b, 0xde); xb_u8(&b, 0xc9);                  /* FMULP ST(1), ST(0) */
    xb_u8(&b, 0xdc); xb_u8(&b, 0x42); xb_u8(&b, 0x48); /* FADD qword [EDX+0x48] */
    xb_u8(&b, 0xdc); xb_u8(&b, 0x52); xb_u8(&b, 0x58); /* FCOM qword [EDX+0x58] */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                  /* FNSTSW AX */

    /* Second _ftol for sy */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x6a); xb_u8(&b, 0x22); /* FLDCW trunc */
    xb_u8(&b, 0xdb); xb_u8(&b, 0x5f); xb_u8(&b, 0x04); /* FISTP dword [EDI+4] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x6a); xb_u8(&b, 0x20); /* FLDCW old */

    /* Accumulate checksum from [EDI], [EDI+4], AX */
    xb_u8(&b, 0x03); xb_u8(&b, 0x1f);                  /* ADD EBX, [EDI] */
    xb_u8(&b, 0x33); xb_u8(&b, 0x5f); xb_u8(&b, 0x04); /* XOR EBX, [EDI+4] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb7); xb_u8(&b, 0xc0); /* MOVZX EAX, AX */
    xb_u8(&b, 0x01); xb_u8(&b, 0xc3);                  /* ADD EBX, EAX */

    xb_u8(&b, 0x83); xb_u8(&b, 0xc6); xb_u8(&b, 32);   /* ADD ESI, 32 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc7); xb_u8(&b, 8);    /* ADD EDI, 8 */
    xb_u8(&b, 0x49);                                   /* DEC ECX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t j_in = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_in, inner);

    xb_u8(&b, 0x4d); /* DEC EBP */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t j_out = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_out, outer);

    xb_u8(&b, 0x89); xb_u8(&b, 0x1d); xb_u32(&b, 0x00200000u); /* MOV [0x200000], EBX */
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 4. mmx_3dnow: K6-2 3DNow! vector dot + PF2ID + MMX PMADDWD/PADDSW/PSRLW
 *    Data layout:
 *      0x200000: result checksum (u32)
 *      0x201000: 256 pairs of float[2] (A), 0x202000: 256 pairs of float[2] (B)
 *      0x203000: 256 int16[4] (M1), 0x204000: 256 int16[4] (M2)
 *      0x205000: 256 output qwords
 * -------------------------------------------------------------------------- */
static void
setup_mmx_3dnow(uint32_t iters)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    uint32_t rng = 0xfeedfaceu;
    for (uint32_t i = 0; i < 256u; i++) {
        float a[2] = {
            (float) ((int32_t) (xorshift32(&rng) & 0xffu) - 128) * 0.25f,
            (float) ((int32_t) (xorshift32(&rng) & 0xffu) - 128) * 0.25f
        };
        float bv[2] = {
            (float) ((int32_t) (xorshift32(&rng) & 0xffu) - 128) * 0.125f,
            (float) ((int32_t) (xorshift32(&rng) & 0xffu) - 128) * 0.125f
        };
        memcpy(harness_ram_ptr(0x00201000u + i * 8u), a, 8);
        memcpy(harness_ram_ptr(0x00202000u + i * 8u), bv, 8);
        harness_mem_w64(0x00203000u + i * 8u,
                        ((uint64_t) (xorshift32(&rng) & 0x0fff0fffu) << 32) | (xorshift32(&rng) & 0x0fff0fffu));
        harness_mem_w64(0x00204000u + i * 8u,
                        ((uint64_t) (xorshift32(&rng) & 0x007f007fu) << 32) | (xorshift32(&rng) & 0x007f007fu));
    }

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0xbd); xb_u32(&b, iters); /* EBP = passes */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);   /* EAX = checksum */

    /* Keep MM6, MM7 live as accumulators across memory ops! (stresses M3 XMM eviction) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xf6); /* PXOR MM6, MM6 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xff); /* PXOR MM7, MM7 */

    uint32_t outer = xb_here(&b);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2);   /* EDX = idx 0..255 */
    xb_u8(&b, 0xb9); xb_u32(&b, 256u);  /* ECX = 256 */

    uint32_t inner = xb_here(&b);
    /* Load A[i], B[i] into MM0, MM1 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x04); xb_u8(&b, 0xd5); xb_u32(&b, 0x00201000u); /* MOVQ MM0, [0x201000 + EDX*8] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x0c); xb_u8(&b, 0xd5); xb_u32(&b, 0x00202000u); /* MOVQ MM1, [0x202000 + EDX*8] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xc1); xb_u8(&b, 0xb4); /* PFMUL MM0, MM1 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xf0); xb_u8(&b, 0x9e); /* PFADD MM6, MM0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xd0); xb_u8(&b, 0x1d); /* PF2ID MM2, MM0 (hits LDMXCSR in M1!) */

    /* Interleaved MMX loads + PMADDWD + PADDSW + PSRLW + store */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x1c); xb_u8(&b, 0xd5); xb_u32(&b, 0x00203000u); /* MOVQ MM3, [0x203000 + EDX*8] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x24); xb_u8(&b, 0xd5); xb_u32(&b, 0x00204000u); /* MOVQ MM4, [0x204000 + EDX*8] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xf5); xb_u8(&b, 0xdc);                  /* PMADDWD MM3, MM4 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xfe); xb_u8(&b, 0xda);                  /* PADDD MM3, MM2 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xfe); xb_u8(&b, 0xfb);                  /* PADDD MM7, MM3 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x1c); xb_u8(&b, 0xd5); xb_u32(&b, 0x00205000u); /* MOVQ [0x205000 + EDX*8], MM3 */

    xb_u8(&b, 0x42); /* INC EDX */
    xb_u8(&b, 0x49); /* DEC ECX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t j_in = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_in, inner);

    xb_u8(&b, 0x4d); /* DEC EBP */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t j_out = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_out, outer);

    /* Finalize checksum from MM6 & MM7 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xf6); xb_u8(&b, 0x1d); /* PF2ID MM6, MM6 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xfe);                  /* PXOR MM7, MM6 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7e); xb_u8(&b, 0xf8);                  /* MOVD EAX, MM7 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x73); xb_u8(&b, 0xd7); xb_u8(&b, 32);   /* PSRLQ MM7, 32 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7e); xb_u8(&b, 0xfb);                  /* MOVD EBX, MM7 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd8);                                   /* XOR EAX, EBX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0e);                                   /* FEMMS */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200000u);
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 5. smc_heavy: Runtime code-patching loop (immediate patches + opcode flips)
 *    Data layout:
 *      0x200000: result checksum (u32)
 *      0x100200: self-modified hot kernel
 * -------------------------------------------------------------------------- */
static void
setup_smc_heavy(uint32_t iters)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0xb8); xb_u32(&b, 0x13572468u); /* EAX = accumulator */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x9abcdef1u); /* EBX = state */
    xb_u8(&b, 0xb9); xb_u32(&b, iters);       /* ECX = outer iters */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00100200u); /* ESI = SMC kernel */

    uint32_t top = xb_here(&b);
    /* Every iteration patches an immediate in the kernel */
    xb_u8(&b, 0x89); xb_u8(&b, 0x4e); xb_u8(&b, 0x01); /* MOV [ESI+1], ECX */
    /* Every 16th iteration flips opcode at [ESI+5] between ADD (0x05) and SUB (0x2D) */
    xb_u8(&b, 0xf6); xb_u8(&b, 0xc1); xb_u8(&b, 0x0f); /* TEST CL, 0x0f */
    xb_u8(&b, 0x75); xb_u8(&b, 0x04);                  /* JNZ +4 */
    xb_u8(&b, 0x80); xb_u8(&b, 0x76); xb_u8(&b, 0x05); xb_u8(&b, 0x28); /* XOR byte [ESI+5], 0x28 */

    /* Call the patched kernel 16 times per patch (amortizes while stressing SMC checks) */
    xb_u8(&b, 0xba); xb_u32(&b, 16u);
    uint32_t call_loop = xb_here(&b);
    xb_u8(&b, 0xff); xb_u8(&b, 0xd6); /* CALL ESI */
    xb_u8(&b, 0x4a);                  /* DEC EDX */
    xb_u8(&b, 0x75);
    uint32_t j_cl = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_cl, call_loop);

    xb_u8(&b, 0x49); /* DEC ECX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t j_top = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_top, top);

    xb_u8(&b, 0x31); xb_u8(&b, 0xd8);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200000u);
    xb_exit(&b, 0);

    /* Self-modified kernel at 0x100200 */
    x86_buf_t k;
    xb_init(&k, harness_ram_ptr(0x00100200u), 0x00100200u, 128);
    xb_u8(&k, 0x05); xb_u32(&k, 0x00000001u); /* +0: ADD EAX, imm32 (imm patched) */
    xb_u8(&k, 0x05); xb_u32(&k, 0x00010003u); /* +5: ADD/SUB EAX, 0x10003 (opcode flipped) */
    xb_u8(&k, 0xc1); xb_u8(&k, 0xc0); xb_u8(&k, 3); /* ROL EAX, 3 */
    xb_u8(&k, 0x31); xb_u8(&k, 0xc3);         /* XOR EBX, EAX */
    xb_u8(&k, 0x01); xb_u8(&k, 0xd8);         /* ADD EAX, EBX */
    xb_u8(&k, 0xc3);                          /* RET */
}

/* --------------------------------------------------------------------------
 * 6. mem_paging: 8 MB paged working-set strided & pseudo-random loads/stores
 *    Data layout:
 *      0x200000: result checksum (u32)
 *      0x400000..0xBFFFFF: 8 MB paged working set (2048 pages of 4 KB)
 * -------------------------------------------------------------------------- */
static void
setup_mem_paging(uint32_t iters)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 1, 0, 0);

    /* Initialize one word per 64 bytes across 8 MB deterministically */
    uint32_t rng = 0xabcdef01u;
    for (uint32_t off = 0; off < 0x00800000u; off += 64u) {
        harness_mem_w32(0x00400000u + off, xorshift32(&rng));
    }

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0xbe); xb_u32(&b, 0x00400000u); /* ESI = base 8 MB buffer */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x12345678u); /* EDI = PRNG / index */
    xb_u8(&b, 0xb9); xb_u32(&b, iters);       /* ECX = iterations */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);         /* EAX = checksum */

    uint32_t top = xb_here(&b);
    /* Pseudo-random page-hopping index across 8 MB (0..0x7FFFFC, 4-byte aligned) */
    xb_u8(&b, 0x89); xb_u8(&b, 0xfa); /* MOV EDX, EDI */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe2); xb_u8(&b, 13);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd7);
    xb_u8(&b, 0x89); xb_u8(&b, 0xfa);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xea); xb_u8(&b, 17);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd7);
    xb_u8(&b, 0x89); xb_u8(&b, 0xfa);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe2); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd7);

    /* Address 1: ESI + (EDI & 0x007FFFFC) */
    xb_u8(&b, 0x89); xb_u8(&b, 0xfb); /* MOV EBX, EDI */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe3); xb_u32(&b, 0x007ffffcu);
    xb_u8(&b, 0x8b); xb_u8(&b, 0x14); xb_u8(&b, 0x1e); /* MOV EDX, [ESI + EBX] */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd0);                  /* ADD EAX, EDX */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc2);                  /* XOR EDX, EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x14); xb_u8(&b, 0x1e); /* MOV [ESI + EBX], EDX */

    /* Address 2 (8-bit + 16-bit loads & stores at strided page offset) */
    xb_u8(&b, 0x81); xb_u8(&b, 0xc3); xb_u32(&b, 0x00101040u);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe3); xb_u32(&b, 0x007ffffcu);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0x14); xb_u8(&b, 0x1e); /* MOVZX EDX, byte [ESI + EBX] */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd0);
    xb_u8(&b, 0x66); xb_u8(&b, 0x8b); xb_u8(&b, 0x54); xb_u8(&b, 0x1e); xb_u8(&b, 0x02); /* MOV DX, word [ESI+EBX+2] */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd0);
    xb_u8(&b, 0x88); xb_u8(&b, 0x04); xb_u8(&b, 0x1e); /* MOV byte [ESI+EBX], AL */

    xb_u8(&b, 0x49); /* DEC ECX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t j = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j, top);

    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200000u);
    xb_exit(&b, 0);
}

static const workload_desc_t g_workloads[] = {
    { "int_branchy",  "Integer/Branchy",   "pentium_p55c", 3500000u,  setup_int_branchy,  0x00200000u },
    { "int_indirect", "Indirect/LinkRout", "pentium_p55c", 20000000u, setup_int_indirect, 0x00200000u },
    { "fpu_ftol_3d",  "FPU/_ftol/3D",      "pentium_p55c", 30000u,    setup_fpu_ftol_3d,  0x00200000u },
    { "mmx_3dnow",    "MMX/3DNow!",        "k6_2",         200000u,   setup_mmx_3dnow,    0x00200000u },
    { "smc_heavy",    "SMC-Heavy",         "pentium_p55c", 1500000u,  setup_smc_heavy,    0x00200000u },
    { "mem_paging",   "Paged-8MB-Mem",     "pentium_p55c", 3000000u,  setup_mem_paging,   0x00200000u },
};

void
dynarec_list_workloads(void)
{
    const size_t n = sizeof(g_workloads) / sizeof(g_workloads[0]);
    for (size_t i = 0; i < n; i++) {
        printf("%-14s  %-18s  cpu=%-11s  default_iters=%u\n",
               g_workloads[i].name, g_workloads[i].category,
               g_workloads[i].cpu_family, g_workloads[i].default_iters);
    }
}

static int
run_one_workload(const workload_desc_t *w, double iter_scale, int print_profile_csv)
{
    uint32_t iters = (uint32_t) ((double) w->default_iters * iter_scale);
    if (iters < 1u)
        iters = 1u;

    harness_init_machine(w->cpu_family, 16);
    harness_reset_state();
    w->setup(iters);

#ifdef CODEGEN_PROFILE
    codegen_profile_reset();
#endif

    double   t0     = harness_wall_seconds();
    uint64_t cycles = harness_run(1, 50000000000ULL);
    double   dt     = harness_wall_seconds() - t0;

    uint32_t checksum = harness_mem_r32(w->result_phys);
    if (!harness_done || harness_exit_code != 0) {
        fprintf(stderr, "ERROR: workload '%s' did not exit cleanly (done=%d code=%u)\n",
                w->name, harness_done, harness_exit_code);
        return 1;
    }

    if (print_profile_csv) {
#ifdef CODEGEN_PROFILE
        codegen_profile_dump(w->name);
#else
        fprintf(stderr, "NOTE: built without CODEGEN_PROFILE=ON\n");
#endif
    } else {
        double mcyc_s = dt > 0.0 ? ((double) cycles / 1e6) / dt : 0.0;
        printf("WORKLOAD=%-14s category=%-18s iters=%-9u wall_s=%.4f guest_cycles=%-12llu Mcyc_s=%-8.2f checksum=0x%08x\n",
               w->name, w->category, iters, dt, (unsigned long long) cycles, mcyc_s, checksum);
    }
    return 0;
}

int
dynarec_run_workload_by_name(const char *name, double iter_scale, int print_profile_csv)
{
    const size_t n = sizeof(g_workloads) / sizeof(g_workloads[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(g_workloads[i].name, name) == 0) {
            return run_one_workload(&g_workloads[i], iter_scale, print_profile_csv);
        }
    }
    fprintf(stderr, "ERROR: unknown workload '%s'\n", name);
    return 1;
}

int
dynarec_run_all_workloads(double iter_scale, int print_profile_csv)
{
    const size_t n = sizeof(g_workloads) / sizeof(g_workloads[0]);
#ifdef CODEGEN_PROFILE
    if (print_profile_csv)
        codegen_profile_dump_csv_header();
#endif
    for (size_t i = 0; i < n; i++) {
        if (run_one_workload(&g_workloads[i], iter_scale, print_profile_csv) != 0)
            return 1;
    }
    return 0;
}
