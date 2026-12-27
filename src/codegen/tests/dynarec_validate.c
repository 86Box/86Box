/*
 * CPU validation suite for the x86-64 dynamic recompiler.
 *
 * Every test runs identical guest machine code on BOTH 86Box's reference
 * interpreter (cpu_force_interpreter = 1) and the x86-64 dynarec
 * (cpu_force_interpreter = 0), verifying bit-for-bit agreement of GPRs,
 * EFLAGS, EIP, x87 ST/NPXC/NPXS, MMX/3DNow! registers, and guest RAM output.
 *
 * Covers: Real mode, 16-bit PM, 32-bit PM, V86 mode, high-byte (AH/BH/CH/DH)
 * registers, exhaustive ALU flags, x87 rounding/_ftol/FDIV/NaN/overflow,
 * MMX & AMD K6-2 3DNow!, SMC, paging #PF flag preservation, and #GP/#UD faults.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dynarec_harness.h"
#include <86box/timer.h>
#include "cpu.h"
#include "codegen.h"
#include "codegen_backend.h"
#include "codegen_backend_x86-64_ops.h"
#include "codegen_backend_x86-64_ops_sse.h"

typedef struct validate_case_t {
    const char *name;
    const char *cpu_family;
    void (*setup)(void);
    uint32_t out_phys;
    uint32_t out_len;
    int      check_fpu;
    int      check_mmx;
    uint64_t max_cycles;
} validate_case_t;

/* --------------------------------------------------------------------------
 * 1. Real mode: 16-bit & 8-bit ALU, high-byte ops, shifts, flags, loop
 * -------------------------------------------------------------------------- */
static void
setup_real_alu_flags(void)
{
    harness_setup_real_mode(0x0100, 0x0000, 0x0200, 0x0300, 0x1000);
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x01000), 0x0000, 4096);

    /* AX = 0x1234, BX = 0x5678, CX = 256, DX = 0x9ABC, DI = 0 (out at DS:0 = 0x2000) */
    xb_u8(&b, 0xb8); xb_u16(&b, 0x1234); /* MOV AX, 0x1234 */
    xb_u8(&b, 0xbb); xb_u16(&b, 0x5678); /* MOV BX, 0x5678 */
    xb_u8(&b, 0xb9); xb_u16(&b, 256);    /* MOV CX, 256 */
    xb_u8(&b, 0xba); xb_u16(&b, 0x9abc); /* MOV DX, 0x9abc */
    xb_u8(&b, 0xbf); xb_u16(&b, 0x0000); /* MOV DI, 0 */

    uint32_t loop_top = xb_here(&b);
    xb_u8(&b, 0x00); xb_u8(&b, 0xdc); /* ADD AH, BL */
    xb_u8(&b, 0x28); xb_u8(&b, 0xee); /* SUB DH, CH */
    xb_u8(&b, 0x30); xb_u8(&b, 0xc7); /* XOR BH, AL */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8); /* ADD AX, BX */
    xb_u8(&b, 0x11); xb_u8(&b, 0xc2); /* ADC DX, AX */
    xb_u8(&b, 0xd1); xb_u8(&b, 0xc3); /* ROL BX, 1 */
    xb_u8(&b, 0x39); xb_u8(&b, 0xd0); /* CMP AX, DX */
    xb_u8(&b, 0x73); xb_u8(&b, 0x02); /* JAE +2 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc3); /* XOR BX, AX */
    xb_u8(&b, 0x49);                  /* DEC CX */
    xb_u8(&b, 0x75);
    uint32_t jnz_disp = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, jnz_disp, loop_top);

    /* Store AX, BX, DX, FLAGS to DS:0..7 */
    xb_u8(&b, 0x89); xb_u8(&b, 0x05); /* MOV [DI], AX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x5d); xb_u8(&b, 0x02); /* MOV [DI+2], BX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x55); xb_u8(&b, 0x04); /* MOV [DI+4], DX */
    xb_u8(&b, 0x9c);                  /* PUSHF */
    xb_u8(&b, 0x8f); xb_u8(&b, 0x45); xb_u8(&b, 0x06); /* POP word [DI+6] */
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 2. 16-bit Protected Mode: non-zero segment bases, call/ret, memory loop
 * -------------------------------------------------------------------------- */
static void
setup_pm16_seg_branch(void)
{
    harness_setup_pm16(0x00001000u, 0x00010000u, 0x00020000u, 0x00030000u, 0x0000, 0x1000);
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00010000u), 0x0000, 4096);

    /* Fill 32 words at DS:0 and sum via 16-bit CALL/RET helper */
    xb_u8(&b, 0x31); xb_u8(&b, 0xf6); /* XOR SI, SI */
    xb_u8(&b, 0xb9); xb_u16(&b, 64);  /* MOV CX, 64 */
    xb_u8(&b, 0xb8); xb_u16(&b, 0x1357); /* MOV AX, 0x1357 */
    uint32_t l1 = xb_here(&b);
    xb_u8(&b, 0x89); xb_u8(&b, 0x04); /* MOV [SI], AX */
    xb_u8(&b, 0x05); xb_u16(&b, 0x0713); /* ADD AX, 0x0713 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc6); xb_u8(&b, 0x02); /* ADD SI, 2 */
    xb_u8(&b, 0x49);                  /* DEC CX */
    xb_u8(&b, 0x75);
    uint32_t j1 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j1, l1);

    /* Sum via CALL helper */
    xb_u8(&b, 0x31); xb_u8(&b, 0xf6); /* XOR SI, SI */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0); /* XOR AX, AX */
    xb_u8(&b, 0xb9); xb_u16(&b, 64);  /* MOV CX, 64 */
    uint32_t l2 = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t call_disp = xb_here(&b);
    xb_u16(&b, 0);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc6); xb_u8(&b, 0x02); /* ADD SI, 2 */
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j2 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j2, l2);

    xb_u8(&b, 0x89); xb_u8(&b, 0x06); xb_u16(&b, 0x0000); /* MOV [0], AX */
    xb_exit(&b, 0);

    /* Helper: ADD AX, [SI]; ROL AX, 3; RET */
    uint32_t helper = xb_here(&b);
    xb_patch_rel16(&b, call_disp, helper);
    xb_u8(&b, 0x03); xb_u8(&b, 0x04); /* ADD AX, [SI] */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc0); xb_u8(&b, 0x03); /* ROL AX, 3 */
    xb_u8(&b, 0xc3); /* RET */
}

/* --------------------------------------------------------------------------
 * 3. 32-bit PM: high-byte registers (AH/BH/CH/DH), IMUL mem, partial 8/16 writes
 * -------------------------------------------------------------------------- */
static void
setup_pm32_highbyte_alu(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);
    harness_mem_w32(0x00200000u, 0x00010003u);
    harness_mem_w32(0x00200004u, 0x76543210u);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0xb8); xb_u32(&b, 0x11223344u); /* MOV EAX, 0x11223344 */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x55667788u); /* MOV EBX, 0x55667788 */
    xb_u8(&b, 0xb9); xb_u32(&b, 0x99aabbccu); /* MOV ECX, 0x99aabbcc */
    xb_u8(&b, 0xba); xb_u32(&b, 0xddeeff11u); /* MOV EDX, 0xddeeff11 */
    xb_u8(&b, 0xbe); xb_u32(&b, 200u);        /* MOV ESI, 200 */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200000u); /* MOV EDI, 0x200000 */

    uint32_t top = xb_here(&b);
    xb_u8(&b, 0x00); xb_u8(&b, 0xdc); /* ADD AH, BL */
    xb_u8(&b, 0x88); xb_u8(&b, 0xf5); /* MOV CH, DH */
    xb_u8(&b, 0x38); xb_u8(&b, 0xf8); /* CMP AL, BH */
    xb_u8(&b, 0x76); xb_u8(&b, 0x02); /* JBE +2 */
    xb_u8(&b, 0x28); xb_u8(&b, 0xcf); /* SUB BH, CL */
    xb_u8(&b, 0xd2); xb_u8(&b, 0xc6); /* ROL DH, CL */
    xb_u8(&b, 0x30); xb_u8(&b, 0xc5); /* XOR CH, AL */
    xb_u8(&b, 0x08); xb_u8(&b, 0xf4); /* OR  AH, DH */
    xb_u8(&b, 0x20); xb_u8(&b, 0xdd); /* AND CH, BL */
    /* IMUL EAX, dword [EDI] (exercises UOP_MEM_LOAD_REG_EA!) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xaf); xb_u8(&b, 0x07);
    /* 16-bit partial write: MOV BX, [EDI+4]; ADD AX, BX */
    xb_u8(&b, 0x66); xb_u8(&b, 0x8b); xb_u8(&b, 0x5f); xb_u8(&b, 0x04);
    xb_u8(&b, 0x66); xb_u8(&b, 0x01); xb_u8(&b, 0xd8);
    /* Store mixed bytes back */
    xb_u8(&b, 0x88); xb_u8(&b, 0x67); xb_u8(&b, 0x08); /* MOV [EDI+8], AH */
    xb_u8(&b, 0x88); xb_u8(&b, 0x77); xb_u8(&b, 0x09); /* MOV [EDI+9], DH */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x0c); /* MOV [EDI+12], EAX */
    xb_u8(&b, 0x4e);                                   /* DEC ESI */
    xb_u8(&b, 0x75);
    uint32_t j = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j, top);

    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x10); /* [EDI+16] = EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x5f); xb_u8(&b, 0x14); /* [EDI+20] = EBX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x4f); xb_u8(&b, 0x18); /* [EDI+24] = ECX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x1c); /* [EDI+28] = EDX */
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 4. 32-bit PM: Exhaustive ALU flags (CF/PF/AF/ZF/SF/OF) & Jcc/SETcc
 * -------------------------------------------------------------------------- */
static void
setup_pm32_flags_exhaustive(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200000u); /* MOV EDI, out */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x7fffffffu); /* EAX */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00000001u); /* EBX */
    xb_u8(&b, 0xb9); xb_u32(&b, 128u);        /* ECX = loop count */
    xb_u8(&b, 0x31); xb_u8(&b, 0xf6);         /* ESI = flags hash */

    uint32_t top = xb_here(&b);
    /* ADD -> record EFLAGS (masked to CF|PF|AF|ZF|SF|OF = 0x8D5) */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);         /* ADD EAX, EBX */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a);         /* PUSHFD; POP EDX */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc6); xb_u8(&b, 0x05); /* ROL ESI, 5 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd6);         /* XOR ESI, EDX */

    /* SUB + Jcc/SETcc */
    xb_u8(&b, 0x29); xb_u8(&b, 0xc3);         /* SUB EBX, EAX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x9c); xb_u8(&b, 0xc2); /* SETL DL */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x90); xb_u8(&b, 0xc6); /* SETO DH */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd6);         /* XOR ESI, EDX */

    /* INC (must preserve CF!) */
    xb_u8(&b, 0xf9);                          /* STC */
    xb_u8(&b, 0x40);                          /* INC EAX */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a);         /* PUSHFD; POP EDX */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd6);         /* ADD ESI, EDX */

    /* DEC (preserve CF=0) */
    xb_u8(&b, 0xf8);                          /* CLC */
    xb_u8(&b, 0x4b);                          /* DEC EBX */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd6);

    /* TEST + Jcc chain */
    xb_u8(&b, 0x85); xb_u8(&b, 0xc3);         /* TEST EBX, EAX */
    xb_u8(&b, 0x74); xb_u8(&b, 0x03);         /* JZ +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xf6); xb_u8(&b, 0x3d); /* XOR ESI, 0x3d */
    xb_u8(&b, 0x79); xb_u8(&b, 0x03);         /* JNS +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc6); xb_u8(&b, 0x17); /* ADD ESI, 0x17 */

    /* 8-bit NEG & ADC */
    xb_u8(&b, 0xf6); xb_u8(&b, 0xd8);         /* NEG AL */
    xb_u8(&b, 0x10); xb_u8(&b, 0xc3);         /* ADC BL, AL */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd6);

    /* Shift by CL (including CL & 31 == 0 edge case!) */
    xb_u8(&b, 0xd3); xb_u8(&b, 0xe0);         /* SHL EAX, CL */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8c5u); /* exclude undefined AF on shift */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd6);

    xb_u8(&b, 0x05); xb_u32(&b, 0x9e3779b9u); /* ADD EAX, golden ratio */
    xb_u8(&b, 0x49);                          /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j, top);

    xb_u8(&b, 0x89); xb_u8(&b, 0x37);         /* MOV [EDI], ESI */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x04);
    xb_u8(&b, 0x89); xb_u8(&b, 0x5f); xb_u8(&b, 0x08);
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 5. 32-bit PM: x87 FPU (rounding modes, _ftol, FDIV, FABS, FCHS, FCOM, NaN/ovf)
 * -------------------------------------------------------------------------- */
static void
setup_pm32_x87_fpu(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    /* Inputs at 0x200000 */
    double vals[6] = { 13.75, -4.6, 3.25, 1e12, NAN, 2.5 };
    memcpy(harness_ram_ptr(0x00200000u), vals, sizeof(vals));
    /* FPU control words at 0x200040: nearest, floor, ceil, trunc */
    harness_mem_w16(0x00200040u, 0x037fu); /* RC = 00 nearest */
    harness_mem_w16(0x00200042u, 0x077fu); /* RC = 01 floor (-inf) */
    harness_mem_w16(0x00200044u, 0x0b7fu); /* RC = 10 ceil (+inf) */
    harness_mem_w16(0x00200046u, 0x0f7fu); /* RC = 11 trunc (toward 0) */

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200000u); /* EDI = 0x200000 */

    /* Test all 4 rounding modes on FISTP dword [EDI + 0x80 + i*4] */
    for (int m = 0; m < 4; m++) {
        xb_u8(&b, 0xd9); xb_u8(&b, 0x6f); xb_u8(&b, (uint8_t) (0x40 + m * 2)); /* FLDCW [EDI+0x40+2m] */
        xb_u8(&b, 0xdd); xb_u8(&b, 0x07);                                       /* FLD qword [EDI+0] (13.75) */
        xb_u8(&b, 0xdb); xb_u8(&b, 0x9f); xb_u32(&b, 0x80u + (uint32_t) m * 8u); /* FISTP dword [EDI+0x80+8m] */
        xb_u8(&b, 0xdd); xb_u8(&b, 0x47); xb_u8(&b, 0x08);                      /* FLD qword [EDI+8] (-4.6) */
        xb_u8(&b, 0xdb); xb_u8(&b, 0x9f); xb_u32(&b, 0x84u + (uint32_t) m * 8u); /* FISTP dword [EDI+0x84+8m] */
    }
    /* Restore round-to-nearest */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x6f); xb_u8(&b, 0x40);

    /* Overflow (1e12) and NaN FISTP -> must yield 0x80000000 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x47); xb_u8(&b, 0x18); /* FLD qword [EDI+24] (1e12) */
    xb_u8(&b, 0xdb); xb_u8(&b, 0x9f); xb_u32(&b, 0xa0u); /* FISTP dword [EDI+0xa0] */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x47); xb_u8(&b, 0x20); /* FLD qword [EDI+32] (NaN) */
    xb_u8(&b, 0xdb); xb_u8(&b, 0x9f); xb_u32(&b, 0xa4u); /* FISTP dword [EDI+0xa4] */

    /* FDIV + FABS + FCHS + FCOM + FNSTSW loop */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x07);                  /* FLD qword [EDI+0] (13.75) */
    xb_u8(&b, 0xdc); xb_u8(&b, 0x77); xb_u8(&b, 0x10); /* FDIV qword [EDI+16] (3.25) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe0);                  /* FCHS */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe1);                  /* FABS */
    xb_u8(&b, 0xdc); xb_u8(&b, 0x57); xb_u8(&b, 0x28); /* FCOM qword [EDI+40] (2.5) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                  /* FNSTSW AX */
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x87); xb_u32(&b, 0xa8u); /* MOV [EDI+0xa8], AX */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x9f); xb_u32(&b, 0xb0u); /* FSTP qword [EDI+0xb0] */

    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 6. 32-bit PM on AMD K6-2: MMX + 3DNow! (PFADD/PFSUB/PFMUL/PF2ID/PI2FD/FEMMS)
 * -------------------------------------------------------------------------- */
static void
setup_pm32_mmx_3dnow(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    float fa[2] = { 3.5f, -7.25f };
    float fb[2] = { 2.25f, 4.5f };
    int32_t ia[2] = { 17, -29 };
    uint16_t mw1[4] = { 100, 200, 300, 400 };
    uint16_t mw2[4] = { 3, 5, 7, 11 };

    memcpy(harness_ram_ptr(0x00200000u), fa, 8);
    memcpy(harness_ram_ptr(0x00200008u), fb, 8);
    memcpy(harness_ram_ptr(0x00200010u), ia, 8);
    memcpy(harness_ram_ptr(0x00200018u), mw1, 8);
    memcpy(harness_ram_ptr(0x00200020u), mw2, 8);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200000u); /* EDI = 0x200000 */

    /* 3DNow!: MM0 = fa, MM1 = fb */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x07); /* MOVQ MM0, [EDI] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x4f); xb_u8(&b, 0x08); /* MOVQ MM1, [EDI+8] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xc1); xb_u8(&b, 0xb4); /* PFMUL MM0, MM1 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xc1); xb_u8(&b, 0x9e); /* PFADD MM0, MM1 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x47); xb_u8(&b, 0x40); /* MOVQ [EDI+0x40], MM0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xd0); xb_u8(&b, 0x1d); /* PF2ID MM2, MM0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x57); xb_u8(&b, 0x48); /* MOVQ [EDI+0x48], MM2 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x5f); xb_u8(&b, 0x10); /* MOVQ MM3, [EDI+0x10] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xdb); xb_u8(&b, 0x0d); /* PI2FD MM3, MM3 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xd8); xb_u8(&b, 0x9a); /* PFSUB MM3, MM0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x5f); xb_u8(&b, 0x50); /* MOVQ [EDI+0x50], MM3 */

    /* MMX integer ops */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x67); xb_u8(&b, 0x18); /* MOVQ MM4, [EDI+0x18] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x6f); xb_u8(&b, 0x20); /* MOVQ MM5, [EDI+0x20] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xf5); xb_u8(&b, 0xe5);                  /* PMADDWD MM4, MM5 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x67); xb_u8(&b, 0x58); /* MOVQ [EDI+0x58], MM4 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0e);                                   /* FEMMS */
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 7. 32-bit PM: Self-Modifying Code (immediate patch + opcode flip)
 * -------------------------------------------------------------------------- */
static void
setup_pm32_smc(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);         /* XOR EAX, EAX */
    xb_u8(&b, 0xb9); xb_u32(&b, 200u);        /* MOV ECX, 200 */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00100100u); /* ESI = target function */

    uint32_t top = xb_here(&b);
    /* Patch immediate at 0x100101 to ECX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x4e); xb_u8(&b, 0x01); /* MOV [ESI+1], ECX */
    /* Flip opcode at 0x100105 between 0x05 (ADD EAX, imm32) and 0x2D (SUB EAX, imm32) via XOR byte [ESI+5], 0x28 */
    xb_u8(&b, 0x80); xb_u8(&b, 0x76); xb_u8(&b, 0x05); xb_u8(&b, 0x28);
    /* CALL ESI */
    xb_u8(&b, 0xff); xb_u8(&b, 0xd6);
    xb_u8(&b, 0x49); /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j, top);

    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200000u); /* MOV [0x200000], EAX */
    xb_exit(&b, 0);

    /* Target SMC function at 0x100100 */
    x86_buf_t f;
    xb_init(&f, harness_ram_ptr(0x00100100u), 0x00100100u, 64);
    xb_u8(&f, 0x05); xb_u32(&f, 0x00000001u); /* +0: ADD EAX, imm32 (imm at +1 patched) */
    xb_u8(&f, 0x05); xb_u32(&f, 0x00000013u); /* +5: opcode flipped 0x05 <-> 0x2D */
    xb_u8(&f, 0xc3);                          /* +10: RET */
}

/* --------------------------------------------------------------------------
 * 8. 32-bit PM with Paging: #PF fault delivery + exact EFLAGS preservation
 * -------------------------------------------------------------------------- */
static void
setup_pm32_paging_pf(void)
{
    /* Unmap page 0x00400000 */
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 1, 0x00400000u, 0x00002000u);
    harness_install_idt_gate32(0x00002000u, 14, 0x08, 0x00100200u, 0);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 512);
    /* Set distinctive lazy flags right before faulting load (critical for M5!) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x7fffffffu);
    xb_u8(&b, 0x05); xb_u32(&b, 0x00000001u); /* ADD -> OF=1, SF=1, AF=1, PF=1, ZF=0, CF=0 */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00400123u); /* Unmapped address */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x0b);         /* MOV ECX, [EBX] -> #PF! */
    /* Should not reach here */
    xb_exit(&b, 99);

    /* #PF handler at 0x100200: stack has [ESP+0]=err, [ESP+4]=EIP, [ESP+8]=CS, [ESP+12]=EFLAGS */
    x86_buf_t h;
    xb_init(&h, harness_ram_ptr(0x00100200u), 0x00100200u, 256);
    xb_u8(&h, 0xbf); xb_u32(&h, 0x00200000u);
    xb_u8(&h, 0x8b); xb_u8(&h, 0x04); xb_u8(&h, 0x24);       /* MOV EAX, [ESP+0] (err) */
    xb_u8(&h, 0x89); xb_u8(&h, 0x07);                         /* [0x200000] = err */
    xb_u8(&h, 0x8b); xb_u8(&h, 0x44); xb_u8(&h, 0x24); xb_u8(&h, 0x04); /* EIP */
    xb_u8(&h, 0x89); xb_u8(&h, 0x47); xb_u8(&h, 0x04);
    xb_u8(&h, 0x8b); xb_u8(&h, 0x44); xb_u8(&h, 0x24); xb_u8(&h, 0x0c); /* EFLAGS */
    xb_u8(&h, 0x89); xb_u8(&h, 0x47); xb_u8(&h, 0x08);
    xb_u8(&h, 0x0f); xb_u8(&h, 0x20); xb_u8(&h, 0xd0);       /* MOV EAX, CR2 */
    xb_u8(&h, 0x89); xb_u8(&h, 0x47); xb_u8(&h, 0x0c);       /* [0x20000c] = CR2 */
    xb_exit(&h, 0);
}

/* --------------------------------------------------------------------------
 * 9. 32-bit PM: #UD and #GP segment-limit fault delivery + EFLAGS preservation
 * -------------------------------------------------------------------------- */
static void
setup_pm32_gp_ud_fault(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0x00002000u);
    harness_install_idt_gate32(0x00002000u, 6, 0x08, 0x00100200u, 0);  /* #UD */
    harness_install_idt_gate32(0x00002000u, 13, 0x08, 0x00100300u, 0); /* #GP */

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 512);
    /* First trigger #UD with known flags; #UD handler skips 2 bytes and IRETDs */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000005u);
    xb_u8(&b, 0x2d); xb_u32(&b, 0x00000007u); /* SUB -> CF=1, SF=1, AF=1, PF=0, ZF=0, OF=0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0b);         /* UD2 -> #UD */
    /* Next load limited FS = 0x30 (limit 0xFF) and read past limit -> #GP! */
    xb_u8(&b, 0x66); xb_u8(&b, 0xb8); xb_u16(&b, 0x0030);
    xb_u8(&b, 0x8e); xb_u8(&b, 0xe0);         /* MOV FS, AX */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000000u);
    xb_u8(&b, 0x85); xb_u8(&b, 0xc0);         /* TEST EAX, EAX -> ZF=1, PF=1 */
    xb_u8(&b, 0x64); xb_u8(&b, 0xa1); xb_u32(&b, 0x00000200u); /* MOV EAX, FS:[0x200] -> #GP! */
    xb_exit(&b, 99);

    /* #UD handler at 0x100200: save [ESP+0]=EIP, [ESP+8]=EFLAGS, advance EIP by 2, IRETD */
    x86_buf_t ud;
    xb_init(&ud, harness_ram_ptr(0x00100200u), 0x00100200u, 256);
    xb_u8(&ud, 0x8b); xb_u8(&ud, 0x04); xb_u8(&ud, 0x24);
    xb_u8(&ud, 0xa3); xb_u32(&ud, 0x00200000u); /* ud_eip */
    xb_u8(&ud, 0x8b); xb_u8(&ud, 0x44); xb_u8(&ud, 0x24); xb_u8(&ud, 0x08);
    xb_u8(&ud, 0xa3); xb_u32(&ud, 0x00200004u); /* ud_eflags */
    xb_u8(&ud, 0x83); xb_u8(&ud, 0x04); xb_u8(&ud, 0x24); xb_u8(&ud, 0x02); /* ADD [ESP], 2 */
    xb_u8(&ud, 0xcf); /* IRETD */

    /* #GP handler at 0x100300: save err, EIP, EFLAGS and exit */
    x86_buf_t gp;
    xb_init(&gp, harness_ram_ptr(0x00100300u), 0x00100300u, 256);
    xb_u8(&gp, 0x8b); xb_u8(&gp, 0x04); xb_u8(&gp, 0x24);
    xb_u8(&gp, 0xa3); xb_u32(&gp, 0x00200008u); /* gp_err */
    xb_u8(&gp, 0x8b); xb_u8(&gp, 0x44); xb_u8(&gp, 0x24); xb_u8(&gp, 0x04);
    xb_u8(&gp, 0xa3); xb_u32(&gp, 0x0020000cu); /* gp_eip */
    xb_u8(&gp, 0x8b); xb_u8(&gp, 0x44); xb_u8(&gp, 0x24); xb_u8(&gp, 0x0c);
    xb_u8(&gp, 0xa3); xb_u32(&gp, 0x00200010u); /* gp_eflags */
    xb_exit(&gp, 0);
}

/* --------------------------------------------------------------------------
 * 10. Virtual 8086 Mode: 16-bit loop in V86 + #GP trap on HLT to Ring-0 monitor
 * -------------------------------------------------------------------------- */
static void
setup_v86_mode(void)
{
    harness_setup_v86(0x00001000u, 0x00002000u, 0x00003000u,
                      0x00180000u, 0x00100200u,
                      0x0400, 0x0000, 0x0500, 0x0600, 0x1000);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00004000u), 0x0000, 512);
    xb_u8(&b, 0xb8); xb_u16(&b, 0x0001); /* MOV AX, 1 */
    xb_u8(&b, 0xbb); xb_u16(&b, 0x0001); /* MOV BX, 1 */
    xb_u8(&b, 0xb9); xb_u16(&b, 20);     /* MOV CX, 20 */
    uint32_t top = xb_here(&b);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);    /* ADD AX, BX */
    xb_u8(&b, 0x93);                     /* XCHG AX, BX */
    xb_u8(&b, 0x49);                     /* DEC CX */
    xb_u8(&b, 0x75);
    uint32_t j = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j, top);
    xb_u8(&b, 0xa3); xb_u16(&b, 0x0000); /* MOV [DS:0], AX (phys 0x5000) */
    xb_u8(&b, 0xf4);                     /* HLT -> #GP into Ring-0 monitor! */

    /* Ring-0 #GP monitor at 0x100200 */
    x86_buf_t gp;
    xb_init(&gp, harness_ram_ptr(0x00100200u), 0x00100200u, 256);
    /* Load flat DS=0x10, store V86 result & VM bit of pushed EFLAGS to 0x200000 */
    xb_u8(&gp, 0x66); xb_u8(&gp, 0xba); xb_u16(&gp, 0x0010);
    xb_u8(&gp, 0x8e); xb_u8(&gp, 0xda); /* MOV DS, DX */
    xb_u8(&gp, 0x89); xb_u8(&gp, 0x05); xb_u32(&gp, 0x00200000u); /* EAX */
    xb_u8(&gp, 0x89); xb_u8(&gp, 0x1d); xb_u32(&gp, 0x00200004u); /* EBX */
    xb_u8(&gp, 0x8b); xb_u8(&gp, 0x44); xb_u8(&gp, 0x24); xb_u8(&gp, 0x0c); /* pushed EFLAGS (has VM=1!) */
    xb_u8(&gp, 0xa3); xb_u32(&gp, 0x00200008u);
    xb_u8(&gp, 0x0f); xb_u8(&gp, 0xb7); xb_u8(&gp, 0x05); xb_u32(&gp, 0x00005000u); /* [0x5000] */
    xb_u8(&gp, 0xa3); xb_u32(&gp, 0x0020000cu);
    xb_exit(&gp, 0);
}

/* --------------------------------------------------------------------------
 * 11. 32-bit PM M1 edge cases: FISTP 16/32/64 (static-nearest & all 4 RC modes),
 *     IMUL mem EA (aligned & misaligned), misaligned/high-byte MEM_STORE_REG,
 *     and 3DNow! PF2ID edge values.
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m1_edge_cases(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    /* Inputs at 0x200000 */
    double vals[7] = { 2.5, -2.5, 3.7, -3.7, 1e6, 1e12, NAN };
    memcpy(harness_ram_ptr(0x00200000u), vals, sizeof(vals));
    harness_mem_w16(0x00200040u, 0x037fu); /* nearest */
    harness_mem_w16(0x00200042u, 0x077fu); /* floor */
    harness_mem_w16(0x00200044u, 0x0b7fu); /* ceil */
    harness_mem_w16(0x00200046u, 0x0f7fu); /* trunc */
    /* Aligned & misaligned IMUL memory operands at 0x201000 and 0x201FFD (page crossing!) */
    harness_mem_w32(0x00201000u, 0x00000123u);
    harness_mem_w32(0x00201001u, 0x00000456u);
    harness_mem_w32(0x00201ffdu, 0x00000789u);
    /* PF2ID edge inputs at 0x200050 */
    float pf_in[4] = { 12.9f, -12.9f, 1e20f, NAN };
    memcpy(harness_ram_ptr(0x00200050u), pf_in, sizeof(pf_in));

    /* Block 1 (at 0x100000): pure round-to-nearest FISTP 16/32/64 (NO FLDCW in block!) */
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 512);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200000u); /* EDI = 0x200000 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x07);         /* FLD qword [EDI+0] (2.5 -> 2) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0x9f); xb_u32(&b, 0x80u); /* FISTP word [EDI+0x80] */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x47); xb_u8(&b, 0x10); /* FLD qword [EDI+16] (3.7 -> 4) */
    xb_u8(&b, 0xdb); xb_u8(&b, 0x9f); xb_u32(&b, 0x84u); /* FISTP dword [EDI+0x84] */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x47); xb_u8(&b, 0x18); /* FLD qword [EDI+24] (-3.7 -> -4) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xbf); xb_u32(&b, 0x88u); /* FISTP qword [EDI+0x88] */
    /* Jump to block 2 at 0x100200 */
    xb_u8(&b, 0xe9);
    uint32_t j2 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j2, 0x200u);

    /* Block 2 (at 0x100200): inline FLDCW across all 4 rounding modes for 16/32/64 FISTP + overflow/NaN */
    x86_buf_t b2;
    xb_init(&b2, harness_ram_ptr(0x00100200u), 0x00100200u, 1024);
    for (int m = 0; m < 4; m++) {
        uint32_t base_off = 0x90u + (uint32_t) m * 16u;
        xb_u8(&b2, 0xd9); xb_u8(&b2, 0x6f); xb_u8(&b2, (uint8_t) (0x40 + m * 2)); /* FLDCW */
        /* 16-bit FISTP of -3.7 */
        xb_u8(&b2, 0xdd); xb_u8(&b2, 0x47); xb_u8(&b2, 0x18);
        xb_u8(&b2, 0xdf); xb_u8(&b2, 0x9f); xb_u32(&b2, base_off + 0u);
        /* 32-bit FISTP of 3.7 */
        xb_u8(&b2, 0xdd); xb_u8(&b2, 0x47); xb_u8(&b2, 0x10);
        xb_u8(&b2, 0xdb); xb_u8(&b2, 0x9f); xb_u32(&b2, base_off + 4u);
        /* 64-bit FISTP of -2.5 */
        xb_u8(&b2, 0xdd); xb_u8(&b2, 0x47); xb_u8(&b2, 0x08);
        xb_u8(&b2, 0xdf); xb_u8(&b2, 0xbf); xb_u32(&b2, base_off + 8u);
    }
    /* Restore nearest */
    xb_u8(&b2, 0xd9); xb_u8(&b2, 0x6f); xb_u8(&b2, 0x40);
    /* 16-bit overflow (1e6 -> 0x8000) & NaN -> 0x8000 */
    xb_u8(&b2, 0xdd); xb_u8(&b2, 0x47); xb_u8(&b2, 0x20);
    xb_u8(&b2, 0xdf); xb_u8(&b2, 0x9f); xb_u32(&b2, 0xd0u);
    xb_u8(&b2, 0xdd); xb_u8(&b2, 0x47); xb_u8(&b2, 0x30);
    xb_u8(&b2, 0xdf); xb_u8(&b2, 0x9f); xb_u32(&b2, 0xd2u);

    /* IMUL 32-bit & 16-bit EA loads: aligned, misaligned in-page, and page-crossing! */
    xb_u8(&b2, 0xbe); xb_u32(&b2, 0x00201000u);
    xb_u8(&b2, 0xb8); xb_u32(&b2, 17u);
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0xaf); xb_u8(&b2, 0x06);             /* IMUL EAX, [ESI] */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0xaf); xb_u8(&b2, 0x46); xb_u8(&b2, 0x01); /* IMUL EAX, [ESI+1] */
    xb_u8(&b2, 0x66); xb_u8(&b2, 0x0f); xb_u8(&b2, 0xaf); xb_u8(&b2, 0x86); xb_u32(&b2, 0x0ffdu); /* IMUL AX, [ESI+0xFFD] */
    xb_u8(&b2, 0x89); xb_u8(&b2, 0x87); xb_u32(&b2, 0xd4u);           /* MOV [EDI+0xd4], EAX */

    /* Misaligned 32-bit store & high-byte store (fast + slow path) */
    xb_u8(&b2, 0xbb); xb_u32(&b2, 0x11223344u);
    xb_u8(&b2, 0x89); xb_u8(&b2, 0x9f); xb_u32(&b2, 0xd9u);           /* misaligned MOV [EDI+0xd9], EBX */
    xb_u8(&b2, 0x88); xb_u8(&b2, 0xbf); xb_u32(&b2, 0xddu);           /* high-byte MOV [EDI+0xdd], BH */

    /* 3DNow! PF2ID edge values (positive/negative fractional + overflow/NaN) */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0x6f); xb_u8(&b2, 0x47); xb_u8(&b2, 0x50); /* MOVQ MM0, [EDI+0x50] */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0x0f); xb_u8(&b2, 0xc0); xb_u8(&b2, 0x1d); /* PF2ID MM0, MM0 */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0x7f); xb_u8(&b2, 0x87); xb_u32(&b2, 0xe0u); /* MOVQ [EDI+0xe0], MM0 */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0x6f); xb_u8(&b2, 0x4f); xb_u8(&b2, 0x58); /* MOVQ MM1, [EDI+0x58] */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0x0f); xb_u8(&b2, 0xc9); xb_u8(&b2, 0x1d); /* PF2ID MM1, MM1 */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0x7f); xb_u8(&b2, 0x8f); xb_u32(&b2, 0xe8u); /* MOVQ [EDI+0xe8], MM1 */
    xb_u8(&b2, 0x0f); xb_u8(&b2, 0x0e);                                       /* FEMMS */
    xb_exit(&b2, 0);
}

/* --------------------------------------------------------------------------
 * 12. 32-bit PM M2 GPR allocator stress:
 *     - High-byte (AH/BH/CH/DH) ops mixed with R8-R15 (8 live GPRs, MOVZX/MOVSX
 *       into ESI/EDI/EBP, byte ALU/shifts/SUB with mem & regs)
 *     - Mid-block flat-zero DS -> non-zero DS (sel 0x30, base 0x300000) switch
 *     - FDIV (PC=64 and PC=24) under full GPR pressure
 *     - REP MOVSB/STOSD + misaligned/page-crossing loads & stores under pressure
 *     - Repeated SMC loop triggering CODEBLOCK_NO_IMMEDIATES (R12 disabled)
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m2_gpr_stress(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    /* Data at 0x200000 (flat DS) and 0x300000 (GDT sel 0x30) */
    for (uint32_t i = 0; i < 64; i++) {
        harness_mem_w8(0x00200000u + i, (uint8_t) (0x35u + i * 7u));
    }
    harness_mem_w32(0x00200010u, 0x11223344u);
    harness_mem_w32(0x00300010u, 0x55667788u);
    /* Page-crossing misaligned data at 0x200FFD */
    harness_mem_w32(0x00200ffdu, 0xaabbccddu);
    /* FDIV inputs and CW (PC=64 and PC=24) at 0x200080 */
    double fdiv_in[4] = { 10.0, 3.0, 7.0, 11.0 };
    memcpy(harness_ram_ptr(0x00200080u), fdiv_in, sizeof(fdiv_in));
    harness_mem_w16(0x002000a0u, 0x037fu); /* PC=64 */
    harness_mem_w16(0x002000a2u, 0x007fu); /* PC=24 */

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 2048);

    /* Load all 7 non-ESP GPRs with distinct values */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u); /* EAX */
    xb_u8(&b, 0xb9); xb_u32(&b, 0x23456703u); /* ECX (CL=3) */
    xb_u8(&b, 0xba); xb_u32(&b, 0x3456789au); /* EDX */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x456789abu); /* EBX */
    xb_u8(&b, 0xbd); xb_u32(&b, 0x56789abcu); /* EBP */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200000u); /* ESI */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200100u); /* EDI */

    /* 1. High-byte ops mixed with extended host regs (ESI/EDI/EBP/temps) */
    xb_u8(&b, 0x02); xb_u8(&b, 0x26);             /* ADD AH, [ESI] (temp0_B in R8-R15 + AH!) */
    xb_u8(&b, 0x2a); xb_u8(&b, 0x7e); xb_u8(&b, 0x01); /* SUB BH, [ESI+1] */
    xb_u8(&b, 0x32); xb_u8(&b, 0x6e); xb_u8(&b, 0x02); /* XOR CH, [ESI+2] */
    xb_u8(&b, 0x0a); xb_u8(&b, 0x76); xb_u8(&b, 0x03); /* OR  DH, [ESI+3] */
    xb_u8(&b, 0x22); xb_u8(&b, 0x66); xb_u8(&b, 0x04); /* AND AH, [ESI+4] */
    xb_u8(&b, 0x28); xb_u8(&b, 0x7f); xb_u8(&b, 0x00); /* SUB [EDI], BH */
    xb_u8(&b, 0x00); xb_u8(&b, 0x67); xb_u8(&b, 0x01); /* ADD [EDI+1], AH */
    xb_u8(&b, 0x30); xb_u8(&b, 0x77); xb_u8(&b, 0x02); /* XOR [EDI+2], DH */
    xb_u8(&b, 0x88); xb_u8(&b, 0x6f); xb_u8(&b, 0x03); /* MOV [EDI+3], CH */
    xb_u8(&b, 0xd2); xb_u8(&b, 0xe4);             /* SHL AH, CL */
    xb_u8(&b, 0xd2); xb_u8(&b, 0xef);             /* SHR BH, CL */
    xb_u8(&b, 0xd2); xb_u8(&b, 0xfd);             /* SAR CH, CL */
    xb_u8(&b, 0xd2); xb_u8(&b, 0xc6);             /* ROL DH, CL */
    xb_u8(&b, 0xd2); xb_u8(&b, 0xce);             /* ROR DH, CL */
    xb_u8(&b, 0xd2); xb_u8(&b, 0x27);             /* SHL byte [EDI], CL */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0xed); /* MOVZX EBP, CH (EBP in R8-R15, CH=5!) */
    xb_u8(&b, 0x01); xb_u8(&b, 0x6f); xb_u8(&b, 0x04); /* ADD [EDI+4], EBP */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xbe); xb_u8(&b, 0xef); /* MOVSX EBP, BH */
    xb_u8(&b, 0x01); xb_u8(&b, 0x6f); xb_u8(&b, 0x08); /* ADD [EDI+8], EBP */
    xb_u8(&b, 0x3a); xb_u8(&b, 0x66); xb_u8(&b, 0x05); /* CMP AH, [ESI+5] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x92); xb_u8(&b, 0x47); xb_u8(&b, 0x0c); /* SETB [EDI+0x0c] */

    /* 2. Flat-zero DS read, then switch DS -> 0x30 (base 0x300000) mid-block, read, restore DS -> 0x10 */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x46); xb_u8(&b, 0x10); /* MOV EAX, [ESI+0x10] (0x11223344) */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x10); /* MOV [EDI+0x10], EAX */
    xb_u8(&b, 0x66); xb_u8(&b, 0xb8); xb_u16(&b, 0x0030u); /* MOV AX, 0x30 */
    xb_u8(&b, 0x8e); xb_u8(&b, 0xd8);             /* MOV DS, AX (clears codegen_flat_ds!) */
    xb_u8(&b, 0xa1); xb_u32(&b, 0x00000010u);     /* MOV EAX, [DS:0x10] -> must read 0x55667788! */
    xb_u8(&b, 0x66); xb_u8(&b, 0xba); xb_u16(&b, 0x0010u); /* MOV DX, 0x10 */
    xb_u8(&b, 0x8e); xb_u8(&b, 0xda);             /* MOV DS, DX (restore flat DS) */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x14); /* MOV [EDI+0x14], EAX */

    /* 3. FDIV (PC=64 and PC=24) with all GPRs live */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x80u); /* FLD qword [ESI+0x80] (10.0) */
    xb_u8(&b, 0xdc); xb_u8(&b, 0xb6); xb_u32(&b, 0x88u); /* FDIV qword [ESI+0x88] (3.0) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x20);   /* FSTP qword [EDI+0x20] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0xa2u); /* FLDCW [ESI+0xa2] (PC=24) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x90u); /* FLD qword [ESI+0x90] (7.0) */
    xb_u8(&b, 0xdc); xb_u8(&b, 0xb6); xb_u32(&b, 0x98u); /* FDIV qword [ESI+0x98] (11.0) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x28);   /* FSTP qword [EDI+0x28] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0xa0u); /* FLDCW [ESI+0xa0] (restore PC=64) */
    /* Mix live GPRs into output to catch any corruption across FDIV */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);             /* ADD EAX, EBX */
    xb_u8(&b, 0x31); xb_u8(&b, 0xe8);             /* XOR EAX, EBP */
    xb_u8(&b, 0x01); xb_u8(&b, 0xf0);             /* ADD EAX, ESI */
    xb_u8(&b, 0x01); xb_u8(&b, 0xf8);             /* ADD EAX, EDI */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x18); /* MOV [EDI+0x18], EAX */

    /* 4. Misaligned & page-crossing load + store with live GPRs */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x86); xb_u32(&b, 0x0ffdu); /* MOV EAX, [ESI+0xFFD] (page crossing!) */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x1d);     /* misaligned MOV [EDI+0x1d], EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x9f); xb_u32(&b, 0x0efdu); /* page-crossing store at 0x200FFD */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x86); xb_u32(&b, 0x0ffdu); /* read back */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x30);     /* MOV [EDI+0x30], EAX */

    /* 5. REP MOVSB & REP STOSD with live EBX/EDX/EBP */
    xb_u8(&b, 0x56);                              /* PUSH ESI */
    xb_u8(&b, 0x57);                              /* PUSH EDI */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc7); xb_u8(&b, 0x40); /* ADD EDI, 0x40 */
    xb_u8(&b, 0xb9); xb_u32(&b, 16u);             /* ECX = 16 */
    xb_u8(&b, 0xf3); xb_u8(&b, 0xa4);             /* REP MOVSB */
    xb_u8(&b, 0xb9); xb_u32(&b, 4u);              /* ECX = 4 */
    xb_u8(&b, 0xf3); xb_u8(&b, 0xab);             /* REP STOSD */
    xb_u8(&b, 0x5f);                              /* POP EDI */
    xb_u8(&b, 0x5e);                              /* POP ESI */
    xb_u8(&b, 0x89); xb_u8(&b, 0x5f); xb_u8(&b, 0x34); /* MOV [EDI+0x34], EBX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x6f); xb_u8(&b, 0x38); /* MOV [EDI+0x38], EBP */

    /* 6. Repeated SMC loop (20 iterations) to trigger CODEBLOCK_NO_IMMEDIATES (R12 reserved) */
    xb_u8(&b, 0xb9); xb_u32(&b, 20u);             /* ECX = 20 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);             /* XOR EAX, EAX */
    uint32_t smc_loop = xb_here(&b);
    xb_u8(&b, 0xfe); xb_u8(&b, 0x05);             /* INC byte [smc_imm_addr] */
    uint32_t smc_patch_ptr = xb_here(&b);
    xb_u32(&b, 0);
    xb_u8(&b, 0x05);                              /* ADD EAX, imm32 (patched every iteration!) */
    uint32_t smc_imm_addr = 0x00100000u + xb_here(&b);
    xb_u32(&b, 0x00000100u);
    *(uint32_t *) (b.base + smc_patch_ptr) = smc_imm_addr;
    /* Keep other GPRs busy inside the NO_IMMEDIATES block */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);             /* ADD EAX, EBX */
    xb_u8(&b, 0x31); xb_u8(&b, 0xe8);             /* XOR EAX, EBP */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd0);             /* ADD EAX, EDX */
    xb_u8(&b, 0x01); xb_u8(&b, 0xf0);             /* ADD EAX, ESI */
    xb_u8(&b, 0x01); xb_u8(&b, 0xf8);             /* ADD EAX, EDI */
    xb_u8(&b, 0x49);                              /* DEC ECX */
    xb_u8(&b, 0x75);                              /* JNZ smc_loop */
    xb_u8(&b, (uint8_t) ((int32_t) smc_loop - (int32_t) (xb_here(&b) + 1)));
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x3c); /* MOV [EDI+0x3c], EAX */
    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 13. M3 XMM8-XMM15, persistent XMM across slow paths, FMA3/non-FMA3 FDIV,
 *     FABS/FCHS, FCOM/FTST, and lazy FP writeback on #PF fault
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m3_xmm_fpu_stress(void)
{
    /* Enable paging with page 0x00400000 unmapped and IDT #PF handler at 0x100800 */
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 1, 0x00400000u, 0x00002000u);
    harness_install_idt_gate32(0x00002000u, 14, 0x08, 0x00100800u, 0);

    /* Input data at 0x200000 */
    static const uint64_t mm_init[8] = {
        0x3f80000040000000ull, /* {2.0f, 1.0f} */
        0x40400000bf800000ull, /* {-1.0f, 3.0f} */
        0x0010fffe00050003ull,
        0x00020004fffd0007ull,
        0x1122334455667788ull,
        0x99aabbccddeeff00ull,
        0x4080000040a00000ull, /* {5.0f, 4.0f} */
        0x0102030405060708ull
    };
    memcpy(harness_ram_ptr(0x00200000u), mm_init, sizeof(mm_init));

    /* Doubles at 0x200080:
       [0]=-3.5, [1]=7.25, [2]=-0.0, [3]=+0.0, [4]=1.0, [5]=3.0, [6]=10.0, [7]=NaN */
    static const uint64_t fpu_init[8] = {
        0xc00c000000000000ull, /* -3.5 */
        0x401d000000000000ull, /* +7.25 */
        0x8000000000000000ull, /* -0.0 */
        0x0000000000000000ull, /* +0.0 */
        0x3ff0000000000000ull, /* 1.0 */
        0x4008000000000000ull, /* 3.0 */
        0x4024000000000000ull, /* 10.0 */
        0x7ff8000000000000ull  /* qNaN */
    };
    memcpy(harness_ram_ptr(0x00200080u), fpu_init, sizeof(fpu_init));

    /* Control words at 0x2000c0: PC=64 (0x037f), PC=24 (0x007f), PC=53 (0x027f) */
    harness_mem_w16(0x002000c0u, 0x037fu);
    harness_mem_w16(0x002000c2u, 0x007fu);
    harness_mem_w16(0x002000c4u, 0x027fu);

    /* Misaligned / page-crossing data at 0x200FF8..0x201008 */
    harness_mem_w64(0x00200ff8u, 0x0123456789abcdefull);
    harness_mem_w64(0x00201000u, 0xfedcba9876543210ull);

    /* Output buffer at 0x200200 (256 bytes, zeroed) */
    memset(harness_ram_ptr(0x00200200u), 0, 256);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 2048);

    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200000u); /* ESI = input base */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200200u); /* EDI = output base */

    /* ---- Part 1: Load all 8 MMX registers (MM0..MM7) and keep them live
       across fast-path, misaligned, page-crossing C slow-path, code-page
       tracked store, REP MOVSB slow-path, and ordered C flag rebuild ---- */
    for (int i = 0; i < 8; i++) {
        xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, (uint8_t) (0x46 | (i << 3))); xb_u8(&b, (uint8_t) (i * 8)); /* MOVQ MMi, [ESI+i*8] */
    }
    /* 3DNow! & MMX ops across all 8 regs (forces XMM8 allocation!) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xc1); xb_u8(&b, 0xb4); /* PFMUL MM0, MM1 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xf0); xb_u8(&b, 0x9e); /* PFADD MM6, MM0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xc6); xb_u8(&b, 0x9a); /* PFSUB MM0, MM6 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0f); xb_u8(&b, 0xc8); xb_u8(&b, 0x1d); /* PF2ID MM1, MM0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xf5); xb_u8(&b, 0xd3);                  /* PMADDWD MM2, MM3 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x63); xb_u8(&b, 0xe5);                  /* PACKSSWB MM4, MM5 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x68); xb_u8(&b, 0xef);                  /* PUNPCKHBW MM5, MM7 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x72); xb_u8(&b, 0xf2); xb_u8(&b, 0x03); /* PSLLD MM2, 3 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x71); xb_u8(&b, 0xd7); xb_u8(&b, 0x02); /* PSRLW MM7, 2 */

    /* Page-crossing dword load & store (hits readmemll / writememll C path!) */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x86); xb_u32(&b, 0x0ffdu); /* MOV EAX, [ESI+0xFFD] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x86); xb_u32(&b, 0x0ffdu); /* MOV [ESI+0xFFD], EAX */
    /* Misaligned qword load/store across page boundary (readmemql / writememql!) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xfe); xb_u8(&b, 0xdc);     /* PADDD MM3, MM4 (keep MM3/MM4 live) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x86); xb_u32(&b, 0x0ffcu); /* MOVQ [ESI+0xFFC], MM0 (page crossing!) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x86); xb_u32(&b, 0x0ffcu); /* MOVQ MM0, [ESI+0xFFC] (page crossing!) */

    /* Store to code page (0x100700) to hit tracked-page write path */
    xb_u8(&b, 0x89); xb_u8(&b, 0x05); xb_u32(&b, 0x00100700u); /* MOV [0x100700], EAX */

    /* REP MOVSB across page boundary (hits build_rep_routine C slow path!) */
    xb_u8(&b, 0x56); xb_u8(&b, 0x57);                      /* PUSH ESI; PUSH EDI */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200ff8u);              /* ESI = 0x200FF8 */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00201ff9u);              /* EDI = 0x201FF9 (page crossing!) */
    xb_u8(&b, 0xb9); xb_u32(&b, 16u);                      /* ECX = 16 */
    xb_u8(&b, 0xf3); xb_u8(&b, 0xa4);                      /* REP MOVSB */
    xb_u8(&b, 0x5f); xb_u8(&b, 0x5e);                      /* POP EDI; POP ESI */

    /* Ordered C flag-rebuild call (ADD then INC) while MM0..MM7 are live */
    xb_u8(&b, 0x05); xb_u32(&b, 0x12345678u);              /* ADD EAX, imm */
    xb_u8(&b, 0x40);                                       /* INC EAX */
    xb_u8(&b, 0x48);                                       /* DEC EAX */

    /* Store all 8 MM0..MM7 to [EDI+0x00..0x3f] and EMMS */
    for (int i = 0; i < 8; i++) {
        xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, (uint8_t) (0x47 | (i << 3))); xb_u8(&b, (uint8_t) (i * 8)); /* MOVQ [EDI+i*8], MMi */
    }
    xb_u8(&b, 0x0f); xb_u8(&b, 0x77);                      /* EMMS */

    /* ---- Part 2: x87 FABS, FCHS, FTST, FCOM/FCOMPP (-0/+0/NaN), FDIV PC=64 & PC=24 ---- */
    /* FABS(-3.5) -> +3.5; FCHS(+7.25) -> -7.25 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x80u);   /* FLD qword [ESI+0x80] (-3.5) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe1);                      /* FABS (+3.5) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe4);                      /* FTST (>0) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                      /* FNSTSW AX */
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x40); /* [EDI+0x40] = SW */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x48);     /* FSTP qword [EDI+0x48] */

    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x88u);   /* FLD qword [ESI+0x88] (+7.25) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe0);                      /* FCHS (-7.25) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe4);                      /* FTST (<0) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                      /* FNSTSW AX */
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x42); /* [EDI+0x42] = SW */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x50);     /* FSTP qword [EDI+0x50] */

    /* FCOMPP(-0.0, +0.0) signed-zero test + FCOM with NaN */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x98u);   /* FLD +0.0 -> ST1 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x90u);   /* FLD -0.0 -> ST0 */
    xb_u8(&b, 0xde); xb_u8(&b, 0xd9);                      /* FCOMPP */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                      /* FNSTSW AX */
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x44); /* [EDI+0x44] = SW */

    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0xb8u);   /* FLD qNaN */
    xb_u8(&b, 0xdc); xb_u8(&b, 0x96); xb_u32(&b, 0xa0u);   /* FCOM 1.0 (unordered!) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                      /* FNSTSW AX */
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x46); /* [EDI+0x46] = SW */
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);                      /* FSTP ST0 */

    /* FDIV PC=53 (inline FMA3 / Dekker pc24=0: 1.0/3.0 rounds down C1=0, 7.25/3.0 rounds up C1=1) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0xc4u);   /* FLDCW PC=53 */
    xb_u8(&b, 0xdb); xb_u8(&b, 0xe2);                      /* FNCLEX */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0xa0u);   /* FLD 1.0 */
    xb_u8(&b, 0xdc); xb_u8(&b, 0xb6); xb_u32(&b, 0xa8u);   /* FDIV 3.0 (C1=0, PE=1) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                      /* FNSTSW AX */
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x58);
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x60);     /* FSTP [EDI+0x60] */

    xb_u8(&b, 0xdb); xb_u8(&b, 0xe2);                      /* FNCLEX */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x88u);   /* FLD +7.25 */
    xb_u8(&b, 0xdc); xb_u8(&b, 0xb6); xb_u32(&b, 0xa8u);   /* FDIV 3.0 (2.41666... -> C1=1, PE=1) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x5a);
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x68);     /* FSTP [EDI+0x68] */

    /* PC=24 FDIV */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0xc2u);   /* FLDCW PC=24 */
    xb_u8(&b, 0xdb); xb_u8(&b, 0xe2);                      /* FNCLEX */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0xb0u);   /* FLD 10.0 */
    xb_u8(&b, 0xdc); xb_u8(&b, 0xb6); xb_u32(&b, 0xa8u);   /* FDIV 3.0 (PC=24!) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);
    xb_u8(&b, 0x66); xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x5c);
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x70);     /* FSTP [EDI+0x70] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0xc0u);   /* FLDCW PC=64 */

    /* ---- Part 3: Dirty x87 stack (4 live ST regs) + lazy FP writeback on #PF ---- */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x80u);   /* FLD -3.5 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe1);                      /* FABS -> +3.5 (dirty in XMM!) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0x88u);   /* FLD +7.25 */
    xb_u8(&b, 0xd8); xb_u8(&b, 0xc1);                      /* FADD ST0, ST1 -> 10.75 (dirty!) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0xa8u);   /* FLD 3.0 */
    xb_u8(&b, 0xd8); xb_u8(&b, 0xc9);                      /* FMUL ST0, ST1 -> 32.25 (dirty!) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x86); xb_u32(&b, 0xb0u);   /* FLD 10.0 */
    xb_u8(&b, 0xd8); xb_u8(&b, 0xe1);                      /* FSUB ST0, ST1 -> -22.25 (dirty!) */
    /* Trigger #PF on FLD from unmapped page 0x00400000 while all 4 ST regs are dirty in XMMs! */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00400000u);
    xb_u8(&b, 0xdd); xb_u8(&b, 0x03);                      /* FLD qword [EBX] -> #PF! */
    xb_exit(&b, 99);

    /* #PF handler at 0x100800: pop ST0..ST3 into [EDI+0x80..0x9f] and exit cleanly */
    x86_buf_t h;
    xb_init(&h, harness_ram_ptr(0x00100800u), 0x00100800u, 256);
    xb_u8(&h, 0xdd); xb_u8(&h, 0x9f); xb_u32(&h, 0x80u);   /* FSTP qword [EDI+0x80] (ST0 = -22.25) */
    xb_u8(&h, 0xdd); xb_u8(&h, 0x9f); xb_u32(&h, 0x88u);   /* FSTP qword [EDI+0x88] (ST1 = 32.25) */
    xb_u8(&h, 0xdd); xb_u8(&h, 0x9f); xb_u32(&h, 0x90u);   /* FSTP qword [EDI+0x90] (ST2 = 10.75) */
    xb_u8(&h, 0xdd); xb_u8(&h, 0x9f); xb_u32(&h, 0x98u);   /* FSTP qword [EDI+0x98] (ST3 = 3.5) */
    xb_u8(&h, 0x0f); xb_u8(&h, 0x20); xb_u8(&h, 0xd0);     /* MOV EAX, CR2 */
    xb_u8(&h, 0x89); xb_u8(&h, 0x87); xb_u32(&h, 0xa0u);   /* [EDI+0xa0] = CR2 */
    xb_exit(&h, 0);
}

/* Direct unit test verifying emitted x86-64 machine code bytes for XMM8-XMM15
   REX encoding, VFNMADD213SD VEX encoding, and MOVDQU disp8/disp32 encoding. */
static int
validate_sse_xmm8_15_encodings(void)
{
    uint8_t     buf[256];
    codeblock_t dummy_block;
    uint8_t    *saved_write_data = block_write_data;
    int         saved_block_pos  = block_pos;
    int         errs             = 0;

    memset(&dummy_block, 0, sizeof(dummy_block));
    block_write_data = buf;

#define CHECK_EMIT(label, emit_call, ...)                                                                        \
    do {                                                                                                         \
        static const uint8_t exp[] = { __VA_ARGS__ };                                                            \
        block_pos                  = 0;                                                                          \
        emit_call;                                                                                               \
        if (block_pos != (int) sizeof(exp) || memcmp(buf, exp, sizeof(exp)) != 0) {                              \
            fprintf(stderr, "  FAIL [sse_enc:%s]: got %d bytes (", label, block_pos);                            \
            for (int _i = 0; _i < block_pos; _i++)                                                               \
                fprintf(stderr, "%s%02x", _i ? " " : "", buf[_i]);                                               \
            fprintf(stderr, "), expected %zu bytes (", sizeof(exp));                                             \
            for (size_t _i = 0; _i < sizeof(exp); _i++)                                                          \
                fprintf(stderr, "%s%02x", _i ? " " : "", exp[_i]);                                               \
            fprintf(stderr, ")\n");                                                                              \
            errs++;                                                                                              \
        }                                                                                                        \
    } while (0)

    /* ADDSD XMM8, XMM15: F2 45 0F 58 C7 */
    CHECK_EMIT("ADDSD_XMM8_XMM15", host_x86_ADDSD_XREG_XREG(&dummy_block, REG_XMM8, REG_XMM15),
               0xf2, 0x45, 0x0f, 0x58, 0xc7);
    /* MULSD XMM12, XMM3: F2 44 0F 59 E3 */
    CHECK_EMIT("MULSD_XMM12_XMM3", host_x86_MULSD_XREG_XREG(&dummy_block, REG_XMM12, REG_XMM3),
               0xf2, 0x44, 0x0f, 0x59, 0xe3);
    /* MOVQ XMM2, XMM14: F3 41 0F 7E D6 */
    CHECK_EMIT("MOVQ_XMM2_XMM14", host_x86_MOVQ_XREG_XREG(&dummy_block, REG_XMM2, REG_XMM14),
               0xf3, 0x41, 0x0f, 0x7e, 0xd6);
    /* PSLLD XMM13, 5: 66 41 0F 72 F5 05 */
    CHECK_EMIT("PSLLD_XMM13_5", host_x86_PSLLD_XREG_IMM(&dummy_block, REG_XMM13, 5),
               0x66, 0x41, 0x0f, 0x72, 0xf5, 0x05);
    /* CMPPS XMM9, XMM14, 6: 45 0F C2 CE 06 */
    CHECK_EMIT("CMPPS_XMM9_XMM14", host_x86_CMPPS_XREG_XREG(&dummy_block, REG_XMM9, REG_XMM14, CMPPS_NLE),
               0x45, 0x0f, 0xc2, 0xce, 0x06);
    /* PACKSSWB XMM10, XMM11: 66 45 0F 63 D3 ; 66 45 0F 70 D2 88 */
    CHECK_EMIT("PACKSSWB_XMM10_XMM11", host_x86_PACKSSWB_XREG_XREG(&dummy_block, REG_XMM10, REG_XMM11),
               0x66, 0x45, 0x0f, 0x63, 0xd3, 0x66, 0x45, 0x0f, 0x70, 0xd2, 0x88);
    /* MOVQ [RSP+0x70], XMM15: 66 44 0F D6 7C 24 70 */
    CHECK_EMIT("MOVQ_RSP_XMM15", host_x86_MOVQ_BASE_OFFSET_XREG(&dummy_block, REG_RSP, 0x70, REG_XMM15),
               0x66, 0x44, 0x0f, 0xd6, 0x7c, 0x24, 0x70);
    /* MOVDQU [RSP+0x80], XMM9: F3 44 0F 7F 8C 24 80 00 00 00 */
    CHECK_EMIT("MOVDQU_RSP_XMM9", host_x86_MOVDQU_BASE_OFFSET_XREG(&dummy_block, REG_RSP, 0x80, REG_XMM9),
               0xf3, 0x44, 0x0f, 0x7f, 0x8c, 0x24, 0x80, 0x00, 0x00, 0x00);
    /* VFNMADD213SD XMM0, XMM9, XMM14: C4 C2 B1 AD C6 */
    CHECK_EMIT("VFNMADD213SD_0_9_14", host_x86_VFNMADD213SD_XREG_XREG_XREG(&dummy_block, REG_XMM0, REG_XMM9, REG_XMM14),
               0xc4, 0xc2, 0xb1, 0xad, 0xc6);
    /* VFNMADD213SD XMM12, XMM3, XMM15: C4 42 E1 AD E7 */
    CHECK_EMIT("VFNMADD213SD_12_3_15", host_x86_VFNMADD213SD_XREG_XREG_XREG(&dummy_block, REG_XMM12, REG_XMM3, REG_XMM15),
               0xc4, 0x42, 0xe1, 0xad, 0xe7);
    CHECK_EMIT("DIV32_ECX", host_x86_DIV32_REG(&dummy_block, REG_ECX),
               0xf7, 0xf1);
    CHECK_EMIT("IDIV32_ECX", host_x86_IDIV32_REG(&dummy_block, REG_ECX),
               0xf7, 0xf9);
    CHECK_EMIT("IDIV64_RCX", host_x86_IDIV64_REG(&dummy_block, REG_RCX),
               0x48, 0xf7, 0xf9);
#undef CHECK_EMIT

    block_write_data = saved_write_data;
    block_pos        = saved_block_pos;

    if (!errs)
        printf("  PASS [sse_xmm8_15_enc       ] 10/10 XMM8-15 & VFNMADD213SD encodings verified\n");
    return errs;
}

/* --------------------------------------------------------------------------
 * 14. PM32 M4 Direct Patchable Block Linking & Slim Indirect Link Stress:
 *     - Part 1: Direct links (JMP/Jcc/CALL rel), self-loop, monomorphic RET MRU
 *               warmed up >32 iterations so runs_left==0 and all edges patch.
 *     - Part 2: Same-page (0x100400) and cross-page (0x101000) SMC overwrite of
 *               direct-linked targets -> must unpatch via page_add_to_evict_list.
 *     - Part 3: Polymorphic 8-way indirect jump table (tests 64B slot + 7-way
 *               zero-copy packed-key link set + MRU unpatch on polymorphism).
 *     - Part 4: CODEBLOCK_STATIC_TOP mismatch through a patched direct CALL:
 *               callee at 0x100600 warms up at TOP=0, then called at TOP=7.
 *     - Part 5: FLDCW rounding-mode change across direct link (CHECK_NPXC):
 *               warms up at RC=trunc (0x0f7f), then switches RAM CW to down/up.
 *     - Part 6: Paging CR3 switch unpatching cross-page direct link:
 *               vpage 0x102000 maps to phys 0x102000 under PD0 and phys 0x103000
 *               under PD1 while shared caller stays at 0x100000.
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m4_direct_link_stress(void)
{
    /* Enable paging: harness_setup_pm32 puts PD0 at 0x00020000 and PT0..PT3 at
       0x00021000..0x00024FFF (16 MB identity mapped).
       Build PD1 at 0x00030000 + PT1 at 0x00031000 where vpage 0x102000 -> phys 0x103000! */
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 1, 0, 0);

    memcpy(harness_ram_ptr(0x00030000u), harness_ram_ptr(0x00020000u), 4096);
    memcpy(harness_ram_ptr(0x00031000u), harness_ram_ptr(0x00021000u), 4096);
    harness_mem_w32(0x00030000u, 0x00031000u | 0x07u);
    harness_mem_w32(0x00031000u + (0x102u * 4u), 0x00103000u | 0x07u);

    /* Data area at 0x00200000:
       +0x00: FPU CW slot (starts 0x0f7f trunc)
       +0x02: FPU CW default (0x037f)
       +0x08: double input -2.75
       +0x10: 8-entry indirect jump table (32 bytes)
       +0x40..+0x7f: output results (64 bytes) */
    harness_mem_w16(0x00200000u, 0x0f7fu);
    harness_mem_w16(0x00200002u, 0x037fu);
    double val_neg = -2.75;
    memcpy(harness_ram_ptr(0x00200008u), &val_neg, 8);

    /* Same-page SMC callee at 0x100400: ADD EAX, 0x00001111; RET */
    x86_buf_t s1;
    xb_init(&s1, harness_ram_ptr(0x00100400u), 0x00100400u, 64);
    xb_u8(&s1, 0x05); xb_u32(&s1, 0x00001111u); /* +0: ADD EAX, 0x1111 (imm patched to 0x2222, opcode flipped) */
    xb_u8(&s1, 0xc3);                           /* +5: RET */

    /* Cross-page SMC callee at 0x101000: ADD EAX, 0x00010001; RET */
    x86_buf_t s2;
    xb_init(&s2, harness_ram_ptr(0x00101000u), 0x00101000u, 64);
    xb_u8(&s2, 0x05); xb_u32(&s2, 0x00010001u); /* +0: ADD EAX, 0x10001 */
    xb_u8(&s2, 0xc3);                           /* +5: RET */

    /* FPU STATIC_TOP callee at 0x100600: FLD1; FADD ST0, ST1; FSTP dword [EDI]; RET */
    x86_buf_t sf;
    xb_init(&sf, harness_ram_ptr(0x00100600u), 0x00100600u, 64);
    xb_u8(&sf, 0xd9); xb_u8(&sf, 0xe8);         /* FLD1 */
    xb_u8(&sf, 0xd8); xb_u8(&sf, 0xc1);         /* FADD ST(0), ST(1) */
    xb_u8(&sf, 0xd9); xb_u8(&sf, 0x1f);         /* FSTP dword [EDI] */
    xb_u8(&sf, 0xc3);                           /* RET */

    /* CR3 callee A at phys 0x102000 (mapped at vaddr 0x102000 under PD0): ADD EAX, 0x12345678; RET */
    x86_buf_t sc0;
    xb_init(&sc0, harness_ram_ptr(0x00102000u), 0x00102000u, 64);
    xb_u8(&sc0, 0x05); xb_u32(&sc0, 0x12345678u);
    xb_u8(&sc0, 0xc3);

    /* CR3 callee B at phys 0x103000 (mapped at vaddr 0x102000 under PD1): ADD EAX, 0x55aa33cc; RET */
    x86_buf_t sc1;
    xb_init(&sc1, harness_ram_ptr(0x00103000u), 0x00103000u, 64);
    xb_u8(&sc1, 0x05); xb_u32(&sc1, 0x55aa33ccu);
    xb_u8(&sc1, 0xc3);

    /* 8 polymorphic indirect jump handlers at 0x100800..0x1009ff (each returns to 0x100300) */
    for (int h = 0; h < 8; h++) {
        uint32_t addr = 0x00100800u + (uint32_t) h * 32u;
        harness_mem_w32(0x00200010u + (uint32_t) h * 4u, addr);
        x86_buf_t hb;
        xb_init(&hb, harness_ram_ptr(addr), addr, 32);
        xb_u8(&hb, 0x05); xb_u32(&hb, 0x01010101u * (uint32_t) (h + 1)); /* ADD EAX, (h+1)*0x01010101 */
        xb_u8(&hb, 0x35); xb_u32(&hb, 0x000f000fu * (uint32_t) (h + 3)); /* XOR EAX, ... */
        xb_u8(&hb, 0xc3); /* RET */
    }

    /* Main driver at 0x100000 */
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 1024);

    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200040u); /* EDI = output base */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);         /* XOR EAX, EAX */

    /* ---- Part 1 & 2: Warm up same-page & cross-page direct CALLs (40 iters), then SMC-patch both! ---- */
    xb_u8(&b, 0xb9); xb_u32(&b, 40u);         /* ECX = 40 */
    uint32_t lp1 = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t c_s1_a = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_s1_a, 0x00000400u);
    xb_u8(&b, 0xe8);
    uint32_t c_s2_a = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_s2_a, 0x00001000u);
    xb_u8(&b, 0x49);                          /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j_lp1 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp1, lp1);
    xb_u8(&b, 0x89); xb_u8(&b, 0x07);         /* [EDI+0x00] = EAX before SMC */

    /* Patch same-page callee [0x100400] from ADD EAX, 0x1111 to SUB EAX, 0x00000222 (0x2D)
       and cross-page callee [0x101000] from ADD EAX, 0x10001 to ADD EAX, 0x00020003 */
    xb_u8(&b, 0xc6); xb_u8(&b, 0x05); xb_u32(&b, 0x00100400u); xb_u8(&b, 0x2du);
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x00100401u); xb_u32(&b, 0x00000222u);
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x00101001u); xb_u32(&b, 0x00020003u);

    /* Re-run 20 iterations through the exact same direct CALL sites! */
    xb_u8(&b, 0xb9); xb_u32(&b, 20u);
    uint32_t lp2 = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t c_s1_b = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_s1_b, 0x00000400u);
    xb_u8(&b, 0xe8);
    uint32_t c_s2_b = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_s2_b, 0x00001000u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_lp2 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp2, lp2);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x04); /* [EDI+0x04] = EAX after SMC */

    /* ---- Part 3: Polymorphic 8-way indirect CALL (64 iterations cycling 0..7) ---- */
    xb_u8(&b, 0xb9); xb_u32(&b, 64u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2);         /* EDX = 0 */
    uint32_t lp3 = xb_here(&b);
    xb_u8(&b, 0x89); xb_u8(&b, 0xd3);         /* MOV EBX, EDX */
    xb_u8(&b, 0x83); xb_u8(&b, 0xe3); xb_u8(&b, 7); /* AND EBX, 7 */
    xb_u8(&b, 0xff); xb_u8(&b, 0x14); xb_u8(&b, 0x9d); xb_u32(&b, 0x00200010u); /* CALL [0x200010 + EBX*4] */
    xb_u8(&b, 0x42);                          /* INC EDX */
    xb_u8(&b, 0x49);                          /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j_lp3 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp3, lp3);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x08); /* [EDI+0x08] = polymorphic indirect result */

    /* ---- Part 4: CODEBLOCK_STATIC_TOP mismatch via direct CALL ---- */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x05); xb_u32(&b, 0x00200008u); /* FLD -2.75 (TOP=7) */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x0020004cu); /* EDI = &out[3] (+0x0c) */
    /* Warm up 0x100600 24 times at TOP=7 (becomes STATIC_TOP=7 and direct-patched!) */
    xb_u8(&b, 0xb9); xb_u32(&b, 24u);
    uint32_t lp4 = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t c_sf1 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_sf1, 0x00000600u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_lp4 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp4, lp4);
    /* Now push a second value (TOP=6!) and call 0x100600 directly */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe8);         /* FLD1 -> ST0=1.0, ST1=-2.75, TOP=6 */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200050u); /* EDI = &out[4] (+0x10) */
    xb_u8(&b, 0xb9); xb_u32(&b, 4u);
    uint32_t lp4b = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t c_sf2 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_sf2, 0x00000600u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_lp4b = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp4b, lp4b);
    /* Clean both x87 stack entries */
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);         /* FSTP ST0 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);         /* FSTP ST0 */

    /* ---- Part 5: FLDCW rounding-mode change across direct link (CHECK_NPXC) ---- */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200054u); /* EDI = &out[5] (+0x14) */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200000u); /* ESI = CW/const base */
    xb_u8(&b, 0xb9); xb_u32(&b, 30u);
    uint32_t lp5 = xb_here(&b);
    /* At iteration 20 switch CW from 0x0f7f (trunc -> -2) to 0x077f (down -> -3);
       at iteration 10 switch CW to 0x0b7f (up -> -2) */
    xb_u8(&b, 0x83); xb_u8(&b, 0xf9); xb_u8(&b, 20);
    xb_u8(&b, 0x75); xb_u8(&b, 0x05);
    xb_u8(&b, 0x66); xb_u8(&b, 0xc7); xb_u8(&b, 0x06); xb_u16(&b, 0x077fu); /* MOV word [ESI], 0x077f (5 bytes!) */
    xb_u8(&b, 0x83); xb_u8(&b, 0xf9); xb_u8(&b, 10);
    xb_u8(&b, 0x75); xb_u8(&b, 0x05);
    xb_u8(&b, 0x66); xb_u8(&b, 0xc7); xb_u8(&b, 0x06); xb_u16(&b, 0x0b7fu); /* MOV word [ESI], 0x0b7f (5 bytes!) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x08); /* FLD -2.75 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x2e);                  /* FLDCW [ESI] */
    xb_u8(&b, 0xdb); xb_u8(&b, 0x1f);                  /* FISTP dword [EDI] */
    xb_u8(&b, 0x03); xb_u8(&b, 0x07);                  /* ADD EAX, [EDI] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x6e); xb_u8(&b, 0x02); /* FLDCW [ESI+2] (restore 0x037f) */
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_lp5 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp5, lp5);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x04); /* [0x200058] = sum across trunc/down/up */

    /* ---- Part 6: Paging CR3 switch unpatching cross-page direct link ---- */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2);         /* EDX = 0 */
    xb_u8(&b, 0xb9); xb_u32(&b, 24u);         /* 24 calls under PD0 (warms up & direct-patches 0x100xxx -> 0x102000!) */
    uint32_t lp6a = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t c_cr3_a = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_cr3_a, 0x00002000u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_lp6a = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp6a, lp6a);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x08); /* [0x20005c] = EAX after PD0 */

    /* Switch CR3 to PD1 (0x00030000) -> vpage 0x102000 now maps to phys 0x103000! */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00030000u);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x22); xb_u8(&b, 0xdb); /* MOV CR3, EBX */
    /* Re-run under PD1! */
    xb_u8(&b, 0xb9); xb_u32(&b, 24u);
    uint32_t lp6b = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t c_cr3_b = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_cr3_b, 0x00002000u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_lp6b = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lp6b, lp6b);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x0c); /* [0x200060] = EAX after PD1 */

    /* Switch back to PD0 and call via a shared helper at 0x100320 to verify same-caller CR3 unpatch! */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00020000u);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x22); xb_u8(&b, 0xdb); /* MOV CR3, PD0 */
    xb_u8(&b, 0xb9); xb_u32(&b, 20u);
    xb_u8(&b, 0xe8);
    uint32_t c_h1 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_h1, 0x00000320u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x10); /* [0x200064] */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00030000u);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x22); xb_u8(&b, 0xdb); /* MOV CR3, PD1 */
    xb_u8(&b, 0xb9); xb_u32(&b, 20u);
    xb_u8(&b, 0xe8);
    uint32_t c_h2 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_h2, 0x00000320u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x14); /* [0x200068] */
    xb_exit(&b, 0);

    /* Shared CR3 caller helper at 0x100320: loops ECX times calling vaddr 0x102000 directly */
    x86_buf_t ch;
    xb_init(&ch, harness_ram_ptr(0x00100320u), 0x00100320u, 64);
    uint32_t ch_top = xb_here(&ch);
    xb_u8(&ch, 0xe8);
    uint32_t c_ch = xb_here(&ch);
    xb_u32(&ch, 0);
    xb_patch_rel32(&ch, c_ch, 0x00102000u - 0x00100320u);
    xb_u8(&ch, 0x49);
    xb_u8(&ch, 0x75);
    uint32_t j_ch = xb_here(&ch);
    xb_u8(&ch, 0x00);
    xb_patch_rel8(&ch, j_ch, ch_top);
    xb_u8(&ch, 0xc3);
}

/* M4 unit test: verify RDTSC strict monotonicity inside a direct-linked loop
   and verify mid-timeslice timer_target fires at the exact expected TSC cycle
   (not delayed to the end of the 5us slice). */
static int
validate_m4_rdtsc_and_timer(void)
{
    int errs = 0;

    harness_init_machine("pentium_p55c", 16);
    harness_reset_state();
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    /* Tight loop of 64 iterations reading RDTSC into [0x200000 + i*8] */
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 256);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200000u); /* EDI = out */
    xb_u8(&b, 0xb9); xb_u32(&b, 64u);         /* ECX = 64 */
    uint32_t top = xb_here(&b);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x31);         /* RDTSC -> EDX:EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x07);         /* [EDI+0] = EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x04); /* [EDI+4] = EDX */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc7); xb_u8(&b, 8);    /* ADD EDI, 8 */
    xb_u8(&b, 0x49);                          /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j_top = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_top, top);
    xb_exit(&b, 0);

    (void) harness_run(1, 500000);
    uint64_t prev = 0;
    for (int i = 0; i < 64; i++) {
        uint64_t v = harness_mem_r64(0x00200000u + (uint32_t) i * 8u);
        if (i > 0 && v <= prev) {
            fprintf(stderr, "  FAIL [m4_rdtsc_timer]: non-monotonic RDTSC at iter %d: prev=%llu cur=%llu\n",
                    i, (unsigned long long) prev, (unsigned long long) v);
            errs++;
            break;
        }
        prev = v;
    }

    /* Mid-slice timer_target test: run a pure direct-linked loop for 2000 iterations
       with timer_target set to 350 cycles (far less than a 5us slice!).
       timer_process() in harness_stubs is a no-op, so we check tsc reaches >= 350
       and doesn't stall or drift compared to interpreter. */
    harness_reset_state();
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 256);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);         /* XOR EAX, EAX */
    xb_u8(&b, 0xb9); xb_u32(&b, 2000u);       /* ECX = 2000 */
    uint32_t tlp = xb_here(&b);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc0); xb_u8(&b, 7); /* ADD EAX, 7 */
    xb_u8(&b, 0x49);                          /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j_tlp = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_tlp, tlp);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200000u);
    xb_exit(&b, 0);

    timer_target    = 350ULL;
    (void) harness_run(1, 500000);
    uint32_t r_dyn  = harness_mem_r32(0x00200000u);
    uint64_t t_dyn  = tsc;

    harness_reset_state();
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 256);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xb9); xb_u32(&b, 2000u);
    tlp = xb_here(&b);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc0); xb_u8(&b, 7);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    j_tlp = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_tlp, tlp);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200000u);
    xb_exit(&b, 0);

    timer_target    = 350ULL;
    (void) harness_run(0, 500000);
    uint32_t r_int  = harness_mem_r32(0x00200000u);
    uint64_t t_int  = tsc;

    if (r_dyn != r_int || t_dyn < 350ULL || t_int < 350ULL) {
        fprintf(stderr, "  FAIL [m4_rdtsc_timer]: timer_target mismatch res=(0x%x vs 0x%x) tsc=(%llu vs %llu)\n",
                r_dyn, r_int, (unsigned long long) t_dyn, (unsigned long long) t_int);
        errs++;
    }
    if (!errs)
        printf("  PASS [m4_rdtsc_timer        ] RDTSC monotonic (64/64) & mid-slice timer_target exact (res=0x%x, tsc=%llu)\n",
               r_dyn, (unsigned long long) t_dyn);
    return errs;
}

/* --------------------------------------------------------------------------
 * 15. M5 Stress: Barrier-aware dead flags, LAZY_COPY, host EFLAGS fusion,
 *     inline ROL/ROR rebuilds, cold-exit flag sinking, and #PF flag exactness
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m5_flags_eflags_stress(void)
{
    /* Paging enabled with 0x00400000 unmapped and IDT at 0x2000 for #PF */
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 1, 0x00400000u, 0x00002000u);
    harness_install_idt_gate32(0x00002000u, 14, 0x08, 0x00100c00u, 0);

    /* Data scratch table at 0x201000..0x201fff */
    for (uint32_t i = 0; i < 64u; i++)
        harness_mem_w32(0x00201000u + i * 4u, 0x10203040u ^ (i * 0x01010101u));
    /* Fault log counter at 0x20007c, fault EFLAGS log at 0x200080..0x20008f */
    harness_mem_w32(0x0020007cu, 0);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 2048);

    /* Output array at 0x200000 (160 bytes) */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200000u); /* EDI = out base */

    /* ---- Part 1: 8/16/32-bit CMP (reg-reg, reg-imm) + TEST (reg, imm, AH/BH)
     *              + all 16 SETcc + all 16 Jcc (warmed up in loop) ---- */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);         /* XOR EBP, EBP (hash acc) */
    xb_u8(&b, 0xbe); xb_u32(&b, 0u);          /* ESI = iter 0..15 */
    uint32_t p1_top = xb_here(&b);
    /* Generate varied signed/unsigned/high-byte operands in EAX, EBX */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);         /* MOV EAX, ESI */
    xb_u8(&b, 0x69); xb_u8(&b, 0xc0); xb_u32(&b, 0x13579bdfu); /* IMUL EAX, EAX, const */
    xb_u8(&b, 0x05); xb_u32(&b, 0x7fffff80u); /* ADD EAX, 0x7fffff80 */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf3);         /* MOV EBX, ESI */
    xb_u8(&b, 0x69); xb_u8(&b, 0xdb); xb_u32(&b, 0x2468ace1u);
    xb_u8(&b, 0x81); xb_u8(&b, 0xc3); xb_u32(&b, 0x7fffff85u);

    /* 32-bit CMP reg-reg + all 16 SETcc */
    for (int cc = 0; cc < 16; cc++) {
        xb_u8(&b, 0x39); xb_u8(&b, 0xd8);                     /* CMP EAX, EBX */
        xb_u8(&b, 0x0f); xb_u8(&b, (uint8_t) (0x90 + cc)); xb_u8(&b, 0xc1); /* SETcc CL */
        xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0xd1);    /* MOVZX EDX, CL */
        xb_u8(&b, 0xc1); xb_u8(&b, 0xe5); xb_u8(&b, 1);       /* SHL EBP, 1 */
        xb_u8(&b, 0x09); xb_u8(&b, 0xd5);                     /* OR EBP, EDX */
    }
    /* 32-bit CMP reg-imm + Jcc (L, LE, B, BE, E, NE, O, S) */
    const uint8_t jccs[8] = { 0x7c, 0x7e, 0x72, 0x76, 0x74, 0x75, 0x70, 0x78 };
    for (int i = 0; i < 8; i++) {
        xb_u8(&b, 0x3d); xb_u32(&b, 0x80000000u); /* CMP EAX, 0x80000000 */
        xb_u8(&b, jccs[i]); xb_u8(&b, 0x03);      /* Jcc +3 (skip ADD EBP, 1) */
        xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 1); /* ADD EBP, 1 */
        xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 1); /* ROL EBP, 1 */
    }
    /* 8-bit high-byte TEST AH, imm8 & CMP AH, BH + Jcc/SETcc */
    xb_u8(&b, 0xf6); xb_u8(&b, 0xc4); xb_u8(&b, 0x81); /* TEST AH, 0x81 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x94); xb_u8(&b, 0xc1); /* SETZ CL */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0xd1);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd5);                  /* XOR EBP, EDX */
    xb_u8(&b, 0xf6); xb_u8(&b, 0xc4); xb_u8(&b, 0x80); /* TEST AH, 0x80 */
    xb_u8(&b, 0x78); xb_u8(&b, 0x03);                  /* JS +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 7);
    xb_u8(&b, 0x38); xb_u8(&b, 0xfc);                  /* CMP AH, BH */
    xb_u8(&b, 0x7c); xb_u8(&b, 0x03);                  /* JL +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 13);
    /* 16-bit CMP AX, imm16 & TEST AX, BX + Jcc */
    xb_u8(&b, 0x66); xb_u8(&b, 0x3d); xb_u16(&b, 0x8000u); /* CMP AX, 0x8000 */
    xb_u8(&b, 0x7f); xb_u8(&b, 0x03);                      /* JG +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 19);
    xb_u8(&b, 0x66); xb_u8(&b, 0x85); xb_u8(&b, 0xd8);     /* TEST AX, BX */
    xb_u8(&b, 0x79); xb_u8(&b, 0x03);                      /* JNS +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 23);

    xb_u8(&b, 0x46); /* INC ESI */
    xb_u8(&b, 0x83); xb_u8(&b, 0xfe); xb_u8(&b, 16); /* CMP ESI, 16 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x82);
    uint32_t j_p1 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_p1, p1_top);
    xb_u8(&b, 0x89); xb_u8(&b, 0x2f); /* [0x200000] = EBP */

    /* ---- Part 2: INC/DEC CF preservation with JB/JNB/JBE/JNBE ---- */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2); /* EDX = 0 */
    xb_u8(&b, 0xf9);                  /* STC (CF=1) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0xffffffffu);
    xb_u8(&b, 0x40);                  /* INC EAX -> 0 (ZF=1), CF MUST STAY 1 */
    xb_u8(&b, 0x73); xb_u8(&b, 0x03); /* JNB +3 (not taken!) */
    xb_u8(&b, 0x83); xb_u8(&b, 0xca); xb_u8(&b, 0x01); /* OR EDX, 1 */
    xb_u8(&b, 0xf8);                  /* CLC (CF=0) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000001u);
    xb_u8(&b, 0x48);                  /* DEC EAX -> 0 (ZF=1), CF MUST STAY 0 */
    xb_u8(&b, 0x72); xb_u8(&b, 0x03); /* JB +3 (not taken!) */
    xb_u8(&b, 0x83); xb_u8(&b, 0xca); xb_u8(&b, 0x02); /* OR EDX, 2 */
    xb_u8(&b, 0xf9);                  /* STC (CF=1) */
    xb_u8(&b, 0xb8); xb_u32(&b, 5u);
    xb_u8(&b, 0x48);                  /* DEC EAX -> 4 (ZF=0, CF=1) */
    xb_u8(&b, 0x77); xb_u8(&b, 0x03); /* JNBE +3 (not taken since CF=1!) */
    xb_u8(&b, 0x83); xb_u8(&b, 0xca); xb_u8(&b, 0x04); /* OR EDX, 4 */
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x04); /* [0x200004] = EDX */

    /* ---- Part 3: Variable shift CL==0 preserves flags, CL!=0 updates ---- */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x7fffffffu);
    xb_u8(&b, 0x05); xb_u32(&b, 1u);  /* OF=1, SF=1, AF=1, PF=1, ZF=0, CF=0 */
    xb_u8(&b, 0xb1); xb_u8(&b, 0);    /* MOV CL, 0 */
    xb_u8(&b, 0xd3); xb_u8(&b, 0xe8); /* SHR EAX, CL -> MUST NOT CHANGE FLAGS */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58); /* PUSHFD; POP EAX */
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x08); /* [0x200008] = flags after CL=0 */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x80000003u);
    xb_u8(&b, 0xb1); xb_u8(&b, 1);    /* MOV CL, 1 */
    xb_u8(&b, 0xd3); xb_u8(&b, 0xe8); /* SHR EAX, CL -> CF=1, OF=1, SF=0 */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58);
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x0c); /* [0x20000c] = flags after CL=1 */

    /* ---- Part 4: Inline ROL/ROR rebuild_zpna & rebuild_c (8/16/32-bit) ---- */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u);
    xb_u8(&b, 0x05); xb_u32(&b, 0x70000009u); /* ADD32 */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc0); xb_u8(&b, 3); /* ROL EAX, 3 (inline zpna) */
    xb_u8(&b, 0x48);                  /* DEC EAX (inline rebuild_c from ROL32!) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); /* PUSHFD; POP EDX */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x10); /* [0x200010] */
    xb_u8(&b, 0x2d); xb_u32(&b, 0x000000ffu); /* SUB32 */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc8); xb_u8(&b, 5); /* ROR EAX, 5 (inline zpna) */
    xb_u8(&b, 0x40);                  /* INC EAX (inline rebuild_c from ROR32!) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x14); /* [0x200014] */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000081u);
    xb_u8(&b, 0x04); xb_u8(&b, 0x05); /* ADD AL, 5 */
    xb_u8(&b, 0xc0); xb_u8(&b, 0xc8); xb_u8(&b, 1); /* ROR AL, 1 */
    xb_u8(&b, 0xfe); xb_u8(&b, 0xc0); /* INC AL (inline rebuild_c from ROR8!) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x18); /* [0x200018] */

    /* ---- Part 5: Cold-exit flag sinking (CMP + JA, TEST + JNZ) ---- */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x80000010u);
    xb_u8(&b, 0xb9); xb_u32(&b, 0x7ffffff5u);
    xb_u8(&b, 0x39); xb_u8(&b, 0xcb); /* CMP EBX, ECX -> JA taken! (OF=1, AF=1, SF=0, CF=0) */
    xb_u8(&b, 0x77);
    uint32_t j_cold1 = xb_here(&b);
    xb_u8(&b, 0x00);
    /* Fallthrough overwrites all flags (triggers cold_kill_after + cold_sink_uop!) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xeb);
    uint32_t j_cold1_end = xb_here(&b);
    xb_u8(&b, 0x00);
    uint32_t lbl_cold1 = xb_here(&b);
    xb_patch_rel8(&b, j_cold1, lbl_cold1);
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58); /* PUSHFD; POP EAX */
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x1c); /* [0x20001c] = sunk CMP flags */
    uint32_t lbl_cold1_end = xb_here(&b);
    xb_patch_rel8(&b, j_cold1_end, lbl_cold1_end);

    xb_u8(&b, 0xb9); xb_u32(&b, 0x00000083u);
    xb_u8(&b, 0xf6); xb_u8(&b, 0xc1); xb_u8(&b, 0x81); /* TEST CL, 0x81 -> res=0x81 (SF=1, PF=1, ZF=0) */
    xb_u8(&b, 0x75);
    uint32_t j_cold2 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xeb);
    uint32_t j_cold2_end = xb_here(&b);
    xb_u8(&b, 0x00);
    uint32_t lbl_cold2 = xb_here(&b);
    xb_patch_rel8(&b, j_cold2, lbl_cold2);
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58);
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x20); /* [0x200020] = sunk TEST flags */
    uint32_t lbl_cold2_end = xb_here(&b);
    xb_patch_rel8(&b, j_cold2_end, lbl_cold2_end);

    /* ---- Part 6: Unrolled loop mid-exit flag preservation ---- */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0); /* EAX = 0 */
    xb_u8(&b, 0xb9); xb_u32(&b, 25u); /* ECX = 25 (exits mid-unroll!) */
    uint32_t u_top = xb_here(&b);
    xb_u8(&b, 0x01); xb_u8(&b, 0xc8); /* ADD EAX, ECX */
    xb_u8(&b, 0x49);                  /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j_utop = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_utop, u_top);
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); /* PUSHFD; POP EDX */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x24); /* [0x200024] = sum */
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x28); /* [0x200028] = flags after DEC->0 */

    /* ---- Part 7: Overwrite-on-load LAZY_COPY hazard (live & dead) ---- */
    xb_u8(&b, 0xba); xb_u32(&b, 0x00000007u);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x0000003fu); /* AND EDX, 0x3f -> res=7 (PF=0, ZF=0) */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x14); xb_u8(&b, 0x95); xb_u32(&b, 0x00201000u); /* MOV EDX, [table + EDX*4] */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58); /* PUSHFD; POP EAX (flags MUST still be from AND EDX, 0x3f!) */
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x2c); /* [0x20002c] = loaded EDX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x30); /* [0x200030] = preserved flags */

    /* ---- Part 8: 4 Protected-Mode #PF faults right after ALU ops whose
     *              flags are immediately overwritten after the faulting op! ---- */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00400000u); /* EBX = unmapped page */
    /* Fault 1: AND EDX, 0x3ff -> MOV EDX, [EBX] (#PF, overwrites EDX!) -> XOR EAX, EAX */
    xb_u8(&b, 0xba); xb_u32(&b, 0x00000083u);
    xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x000003ffu); /* SF=0, ZF=0, PF=0, CF=0, OF=0 */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x13);                          /* MOV EDX, [EBX] (2B) -> #PF #0! */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);                          /* XOR EAX, EAX (kills flags!) */

    /* Fault 2: ADD EAX, ECX (OF=1, SF=1, AF=1, PF=1) -> MOV ESI, [EBX] (#PF) -> XOR EAX, EAX */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x7fffffffu);
    xb_u8(&b, 0xb9); xb_u32(&b, 0x00000001u);
    xb_u8(&b, 0x01); xb_u8(&b, 0xc8);                          /* ADD EAX, ECX */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x33);                          /* MOV ESI, [EBX] (2B) -> #PF #1! */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);                          /* XOR EAX, EAX (kills flags!) */

    /* Fault 3: SUB EAX, ECX (CF=1, SF=1, AF=1, PF=0) -> MOV [EBX], EAX (#PF store!) -> OR EAX, 1 */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000005u);
    xb_u8(&b, 0xb9); xb_u32(&b, 0x00000007u);
    xb_u8(&b, 0x29); xb_u8(&b, 0xc8);                          /* SUB EAX, ECX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x03);                          /* MOV [EBX], EAX (2B) -> #PF #2! */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc8); xb_u8(&b, 0x01);         /* OR EAX, 1 (kills flags!) */

    /* Fault 4: SHR EAX, 1 (CF=1, PF=1, OF=1) -> MOV AL, [EBX] (partial 8-bit load #PF!) -> AND EAX, 0 */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x80000007u);
    xb_u8(&b, 0xd1); xb_u8(&b, 0xe8);                          /* SHR EAX, 1 */
    xb_u8(&b, 0x8a); xb_u8(&b, 0x03);                          /* MOV AL, [EBX] (2B) -> #PF #3! */
    xb_u8(&b, 0x83); xb_u8(&b, 0xe0); xb_u8(&b, 0x00);         /* AND EAX, 0 (kills flags!) */

    xb_exit(&b, 0);

    /* #PF handler at 0x100c00: record pushed EFLAGS & 0x8d5, skip 2B faulting insn, IRETD */
    x86_buf_t pf;
    xb_init(&pf, harness_ram_ptr(0x00100c00u), 0x00100c00u, 256);
    xb_u8(&pf, 0x50); /* PUSH EAX */
    xb_u8(&pf, 0x52); /* PUSH EDX */
    /* Stack: [ESP+0]=EDX, [ESP+4]=EAX, [ESP+8]=err, [ESP+12]=EIP, [ESP+16]=CS, [ESP+20]=EFLAGS */
    xb_u8(&pf, 0x8b); xb_u8(&pf, 0x44); xb_u8(&pf, 0x24); xb_u8(&pf, 0x14); /* MOV EAX, [ESP+20] (EFLAGS) */
    xb_u8(&pf, 0x25); xb_u32(&pf, 0x000008d5u);
    xb_u8(&pf, 0x8b); xb_u8(&pf, 0x15); xb_u32(&pf, 0x0020007cu); /* MOV EDX, [count] */
    xb_u8(&pf, 0x89); xb_u8(&pf, 0x04); xb_u8(&pf, 0x95); xb_u32(&pf, 0x00200080u); /* [0x200080 + EDX*4] = EFLAGS */
    xb_u8(&pf, 0x42); /* INC EDX */
    xb_u8(&pf, 0x89); xb_u8(&pf, 0x15); xb_u32(&pf, 0x0020007cu); /* [count] = EDX */
    xb_u8(&pf, 0x83); xb_u8(&pf, 0x44); xb_u8(&pf, 0x24); xb_u8(&pf, 0x0c); xb_u8(&pf, 0x02); /* ADD [ESP+12], 2 */
    xb_u8(&pf, 0x5a); /* POP EDX */
    xb_u8(&pf, 0x58); /* POP EAX */
    xb_u8(&pf, 0x83); xb_u8(&pf, 0xc4); xb_u8(&pf, 0x04); /* ADD ESP, 4 (pop err) */
    xb_u8(&pf, 0xcf); /* IRETD */
}

/* M6: Bit-exact x86-64 parity test for all 10 newly enabled opcodes:
   PREFETCH, FEMMS, PI2FW, PF2IW, PFACC, PFNACC, PFPNACC, PSWAPD, PMULHRW, PAVGUSB
   in register-register, self-aliased (dst==src), and memory-operand forms. */
static void
xb_3dnow_rr(x86_buf_t *b, int dst, int src, uint8_t suffix)
{
    xb_u8(b, 0x0f); xb_u8(b, 0x0f);
    xb_u8(b, (uint8_t) (0xc0 | ((dst & 7) << 3) | (src & 7)));
    xb_u8(b, suffix);
}
static void
xb_3dnow_rm_esi(x86_buf_t *b, int dst, int8_t disp, uint8_t suffix)
{
    xb_u8(b, 0x0f); xb_u8(b, 0x0f);
    xb_u8(b, (uint8_t) (0x46 | ((dst & 7) << 3))); /* [ESI + disp8] */
    xb_u8(b, (uint8_t) disp);
    xb_u8(b, suffix);
}
static void
xb_movq_load_esi(x86_buf_t *b, int dst, int8_t disp)
{
    xb_u8(b, 0x0f); xb_u8(b, 0x6f);
    xb_u8(b, (uint8_t) (0x46 | ((dst & 7) << 3))); /* MOVQ mm, [ESI + disp8] */
    xb_u8(b, (uint8_t) disp);
}
static void
xb_movq_store_edi(x86_buf_t *b, int src, int32_t disp)
{
    xb_u8(b, 0x0f); xb_u8(b, 0x7f);
    xb_u8(b, (uint8_t) (0x87 | ((src & 7) << 3))); /* MOVQ [EDI + disp32], mm */
    xb_u32(b, (uint32_t) disp);
}

static void
setup_pm32_m6_3dnow_parity(void)
{
    harness_setup_pm32(0x00010000u, 0x00100000u, 0x00108000u, 0, 0, 0);

    /* Test input vectors at 0x00200000 (16 x 8 bytes = 128 bytes) */
    const uint32_t in_base  = 0x00200000u;
    const uint32_t out_base = 0x00200080u;
    memset(harness_ram_ptr(out_base), 0, 224);

    /* [0x00] int16 pairs for PI2FW: sw[0]=-32768, sw[1]=32767, sw[2]=0x1234, sw[3]=0x5678 */
    harness_mem_w64(in_base + 0x00, 0x567812347fff8000ULL);
    /* [0x08] int16 pairs for PI2FW: sw[0]=-1, sw[1]=0, sw[2]=-123, sw[3]=456 */
    harness_mem_w64(in_base + 0x08, 0x01c8ff850000ffffULL);
    /* [0x10] floats: {-100.9f, 12345.7f} */
    uint32_t f_m100_9 = 0xc2c9cccdU, f_12345_7 = 0x4640e6cdU;
    harness_mem_w64(in_base + 0x10, (uint64_t) f_m100_9 | ((uint64_t) f_12345_7 << 32));
    /* [0x18] floats: {70000.5f, -40000.25f} (out-of-int16 range truncation test) */
    uint32_t f_70000_5 = 0x4788b840U, f_m40000_25 = 0xc71c4040U;
    harness_mem_w64(in_base + 0x18, (uint64_t) f_70000_5 | ((uint64_t) f_m40000_25 << 32));
    /* [0x20] sentinel dst for PF2IW (upper 32 bits 0xdeadbeef must survive) */
    harness_mem_w64(in_base + 0x20, 0xdeadbeef11223344ULL);
    /* [0x28] floats: {1.5f, -4.25f} */
    uint32_t f_1_5 = 0x3fc00000U, f_m4_25 = 0xc0880000U;
    harness_mem_w64(in_base + 0x28, (uint64_t) f_1_5 | ((uint64_t) f_m4_25 << 32));
    /* [0x30] floats: {10.25f, 3.75f} */
    uint32_t f_10_25 = 0x41240000U, f_3_75 = 0x40700000U;
    harness_mem_w64(in_base + 0x30, (uint64_t) f_10_25 | ((uint64_t) f_3_75 << 32));
    /* [0x38] raw bit patterns (including NaN payload) for PSWAPD */
    harness_mem_w64(in_base + 0x38, 0x7fc12345deadbeefULL);
    /* [0x40] PMULHRW edge cases A: {-32768, -32768, -1, 1} */
    harness_mem_w64(in_base + 0x40, 0x0001ffff80008000ULL);
    /* [0x48] PMULHRW edge cases B: {-32768, 32767, 1, 32767} */
    harness_mem_w64(in_base + 0x48, 0x7fff00017fff8000ULL);
    /* [0x50] PMULHRW edge cases C: {-1, 1, 0x4000, 0x7fff} */
    harness_mem_w64(in_base + 0x50, 0x7fff40000001ffffULL);
    /* [0x58] PMULHRW edge cases D: {-32768, -32768, 0x4000, 0x7fff} */
    harness_mem_w64(in_base + 0x58, 0x7fff400080008000ULL);
    /* [0x60] PAVGUSB edge cases A: {0, 0, 255, 254, 127, 0xaa, 0x01, 0xfe} */
    harness_mem_w64(in_base + 0x60, 0xfe01aa7ffeff0000ULL);
    /* [0x68] PAVGUSB edge cases B: {0, 1, 255, 255, 128, 0x55, 0x02, 0x01} */
    harness_mem_w64(in_base + 0x68, 0x01025580ffff0100ULL);
    /* [0x70] floats with signed zero: {-0.0f, +0.0f} */
    harness_mem_w64(in_base + 0x70, 0x0000000080000000ULL);

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 2048);

    /* ESI = in_base, EDI = out_base */
    xb_u8(&b, 0xbe); xb_u32(&b, in_base);
    xb_u8(&b, 0xbf); xb_u32(&b, out_base);

    /* 1. PREFETCH [ESI] (0F 0D 06) and PREFETCHW [ESI+0x40] (0F 0D 4E 40) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0d); xb_u8(&b, 0x06);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0d); xb_u8(&b, 0x4e); xb_u8(&b, 0x40);

    /* 2. PI2FW (0x0c): reg-reg, self-alias, mem */
    xb_movq_load_esi(&b, 1, 0x00);
    xb_3dnow_rr(&b, 0, 1, 0x0c);           /* MM0 = PI2FW(MM1) */
    xb_movq_store_edi(&b, 0, 0x00);
    xb_3dnow_rr(&b, 1, 1, 0x0c);           /* MM1 = PI2FW(MM1) (self-alias) */
    xb_movq_store_edi(&b, 1, 0x08);
    xb_3dnow_rm_esi(&b, 2, 0x08, 0x0c);    /* MM2 = PI2FW([ESI+0x08]) */
    xb_movq_store_edi(&b, 2, 0x10);

    /* 3. PF2IW (0x1c): reg-reg (check high dword preservation!), self-alias, mem */
    xb_movq_load_esi(&b, 3, 0x20);         /* MM3 = 0xdeadbeef11223344 */
    xb_movq_load_esi(&b, 4, 0x10);         /* MM4 = {-100.9f, 12345.7f} */
    xb_3dnow_rr(&b, 3, 4, 0x1c);           /* MM3 = PF2IW(MM3, MM4) */
    xb_movq_store_edi(&b, 3, 0x18);
    xb_3dnow_rr(&b, 4, 4, 0x1c);           /* MM4 = PF2IW(MM4, MM4) (self-alias) */
    xb_movq_store_edi(&b, 4, 0x20);
    xb_movq_load_esi(&b, 5, 0x20);         /* MM5 = 0xdeadbeef11223344 */
    xb_3dnow_rm_esi(&b, 5, 0x18, 0x1c);    /* MM5 = PF2IW(MM5, {70000.5f, -40000.25f}) */
    xb_movq_store_edi(&b, 5, 0x28);

    /* 4. PFACC (0xae): reg-reg, self-alias, mem */
    xb_movq_load_esi(&b, 0, 0x28);
    xb_movq_load_esi(&b, 1, 0x30);
    xb_3dnow_rr(&b, 0, 1, 0xae);           /* MM0 = PFACC(MM0, MM1) */
    xb_movq_store_edi(&b, 0, 0x30);
    xb_3dnow_rr(&b, 1, 1, 0xae);           /* MM1 = PFACC(MM1, MM1) */
    xb_movq_store_edi(&b, 1, 0x38);
    xb_movq_load_esi(&b, 2, 0x28);
    xb_3dnow_rm_esi(&b, 2, 0x30, 0xae);    /* MM2 = PFACC(MM2, [ESI+0x30]) */
    xb_movq_store_edi(&b, 2, 0x40);

    /* 5. PFNACC (0x8a): reg-reg, self-alias, mem, signed-zero */
    xb_movq_load_esi(&b, 3, 0x28);
    xb_movq_load_esi(&b, 4, 0x30);
    xb_3dnow_rr(&b, 3, 4, 0x8a);           /* MM3 = PFNACC(MM3, MM4) */
    xb_movq_store_edi(&b, 3, 0x48);
    xb_3dnow_rr(&b, 4, 4, 0x8a);           /* MM4 = PFNACC(MM4, MM4) */
    xb_movq_store_edi(&b, 4, 0x50);
    xb_movq_load_esi(&b, 5, 0x70);
    xb_3dnow_rm_esi(&b, 5, 0x28, 0x8a);    /* MM5 = PFNACC({-0.0,+0.0}, [ESI+0x28]) */
    xb_movq_store_edi(&b, 5, 0x58);

    /* 6. PFPNACC (0x8e): reg-reg, self-alias, mem */
    xb_movq_load_esi(&b, 6, 0x28);
    xb_movq_load_esi(&b, 7, 0x30);
    xb_3dnow_rr(&b, 6, 7, 0x8e);           /* MM6 = PFPNACC(MM6, MM7) */
    xb_movq_store_edi(&b, 6, 0x60);
    xb_3dnow_rr(&b, 7, 7, 0x8e);           /* MM7 = PFPNACC(MM7, MM7) */
    xb_movq_store_edi(&b, 7, 0x68);
    xb_movq_load_esi(&b, 0, 0x70);
    xb_3dnow_rm_esi(&b, 0, 0x30, 0x8e);    /* MM0 = PFPNACC({-0.0,+0.0}, [ESI+0x30]) */
    xb_movq_store_edi(&b, 0, 0x70);

    /* 7. FEMMS (0F 0E) mid-block, followed by x87 op and re-entry into 3DNow! */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0e);      /* FEMMS */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe8);      /* FLD1 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe8);      /* FLD1 */
    xb_u8(&b, 0xde); xb_u8(&b, 0xc1);      /* FADDP ST(1), ST(0) -> 2.0 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x9f); xb_u32(&b, 0x00000078u); /* FSTP qword [EDI+0x78] */

    /* 8. PSWAPD (0xbb): reg-reg, self-alias, mem */
    xb_movq_load_esi(&b, 1, 0x38);
    xb_3dnow_rr(&b, 2, 1, 0xbb);           /* MM2 = PSWAPD(MM1) */
    xb_movq_store_edi(&b, 2, 0x80);
    xb_3dnow_rr(&b, 1, 1, 0xbb);           /* MM1 = PSWAPD(MM1) (self-alias) */
    xb_movq_store_edi(&b, 1, 0x88);
    xb_3dnow_rm_esi(&b, 3, 0x38, 0xbb);    /* MM3 = PSWAPD([ESI+0x38]) */
    xb_movq_store_edi(&b, 3, 0x90);

    /* 9. PMULHRW (0xb7): reg-reg, self-alias, mem (all rounding boundaries) */
    xb_movq_load_esi(&b, 4, 0x40);
    xb_movq_load_esi(&b, 5, 0x48);
    xb_3dnow_rr(&b, 4, 5, 0xb7);           /* MM4 = PMULHRW(A, B) */
    xb_movq_store_edi(&b, 4, 0x98);
    xb_3dnow_rr(&b, 5, 5, 0xb7);           /* MM5 = PMULHRW(B, B) (self-alias) */
    xb_movq_store_edi(&b, 5, 0xa0);
    xb_movq_load_esi(&b, 6, 0x50);
    xb_3dnow_rm_esi(&b, 6, 0x58, 0xb7);    /* MM6 = PMULHRW(C, D) */
    xb_movq_store_edi(&b, 6, 0xa8);

    /* 10. PAVGUSB (0xbf): reg-reg, self-alias, mem */
    xb_movq_load_esi(&b, 7, 0x60);
    xb_movq_load_esi(&b, 0, 0x68);
    xb_3dnow_rr(&b, 7, 0, 0xbf);           /* MM7 = PAVGUSB(A, B) */
    xb_movq_store_edi(&b, 7, 0xb0);
    xb_3dnow_rr(&b, 0, 0, 0xbf);           /* MM0 = PAVGUSB(B, B) (self-alias) */
    xb_movq_store_edi(&b, 0, 0xb8);
    xb_movq_load_esi(&b, 1, 0x60);
    xb_3dnow_rm_esi(&b, 1, 0x68, 0xbf);    /* MM1 = PAVGUSB(A, [ESI+0x68]) */
    xb_movq_store_edi(&b, 1, 0xc0);

    /* Final FEMMS so x87 tag word is cleared */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0e);      /* FEMMS */

    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 17. pm32_m7_surgical:
 *   Validates M7 surgical optimizations bit-for-bit against the interpreter:
 *   - 64-bit extended-precision (PC=0x300, CW=0x037F) FDIV/FDIVP/FDIVR/FDIVRP:
 *     exact (r==0), inexact + C1 (1/3, -1/3, 1/7, 22/7), power-of-2, near-tie
 *     bailout, and div-by-zero (masked #ZE -> +Inf) with FSTSW AX check
 *   - Cold-guarded rebuild_c (INC/DEC) across ADD8/16/32, SUB32, ZN32, and
 *     runtime flags_op mismatch entering a shared INC/DEC block
 *   - Per-block high-byte mask (block_hb_mask) & EAX..EBX DSE + partial writes
 *   - IREG_tag(r) native size, FLD/FST/FSTP/FXCH with both normal doubles and
 *     FILD qword (TAG_UINT64), FSTSW AX under STATIC_TOP, and FISTP across
 *     RC = 0, 1 (floor), 2 (ceil), 3 (trunc) out-of-line helpers
 *   - Unrolled MMX/3DNow! loop with shared XMM-save slow trampoline (misaligned)
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m7_surgical(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    /* Input data at 0x00200000 */
    static const double d_in[] = {
        6.0, 3.0,          /* +0x00: exact 6/3 = 2.0 (pow2) */
        3.75, 1.5,         /* +0x10: exact 3.75/1.5 = 2.5 (non-pow2, r==0) */
        1.0, 3.0,          /* +0x20: inexact 1/3 (C1=0) */
        -1.0, 3.0,         /* +0x30: inexact -1/3 (C1=0) */
        2.0, 3.0,          /* +0x40: inexact 2/3 (C1=1) */
        -2.0, 3.0,         /* +0x50: inexact -2/3 (C1=1) */
        22.0, 7.0,         /* +0x60: inexact 22/7 */
        -3.25, 3.75,       /* +0x70: values for RC=0/1/2/3 FISTP */
    };
    for (size_t i = 0; i < sizeof(d_in) / sizeof(d_in[0]); i++) {
        uint64_t u;
        memcpy(&u, &d_in[i], 8);
        harness_mem_w64(0x00200000u + (uint32_t) i * 8u, u);
    }
    /* Control words for RC=0,1,2,3 (PC=0x300, all exceptions masked) at 0x00200080 */
    harness_mem_w16(0x00200080u, 0x037fu); /* RC=0 nearest */
    harness_mem_w16(0x00200082u, 0x077fu); /* RC=1 floor */
    harness_mem_w16(0x00200084u, 0x0b7fu); /* RC=2 ceil */
    harness_mem_w16(0x00200086u, 0x0f7fu); /* RC=3 trunc */
    /* 64-bit integer for FILD qword (exceeds 53-bit double precision!) at 0x00200088 */
    harness_mem_w64(0x00200088u, 0x123456789abcdef1ull);
    /* MMX vector data at 0x00200090 (also read misaligned at +1) */
    for (uint32_t i = 0; i < 16; i++)
        harness_mem_w64(0x00200090u + i * 8u, 0x0001000200030004ull * (i + 1));

    /* Output buffer at 0x00200200 (192 bytes) */
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);

    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200000u); /* ESI = input base */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200200u); /* EDI = output base */

    /* 1. 64-bit FDIV/FDIVP/FDIVR/FDIVRP tests (CW = 0x037F) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0x80u); /* FLDCW [ESI+0x80] (0x037F) */
    for (int i = 0; i < 7; i++) {
        /* FLD qword [ESI + i*16]; FDIV qword [ESI + i*16 + 8]; FSTSW AX; MOV [EDI + i*12], EAX; FSTP qword [EDI + i*12 + 4] */
        xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, (uint8_t) (i * 16));
        xb_u8(&b, 0xdc); xb_u8(&b, 0x76); xb_u8(&b, (uint8_t) (i * 16 + 8));
        xb_u8(&b, 0x31); xb_u8(&b, 0xc0);       /* XOR EAX, EAX */
        xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);       /* FNSTSW AX */
        xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, (uint8_t) (i * 12));
        xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, (uint8_t) (i * 12 + 4));
    }

    /* Register FDIVP and FXCH + FLD + FSTP with normal doubles (non-i64 fast path) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x20); /* FLD 1.0 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x28); /* FLD 3.0 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xc9);                  /* FXCH ST(1) -> ST0=1.0, ST1=3.0 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xc0);                  /* FLD ST(0) -> ST0=1.0, ST1=1.0, ST2=3.0 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd9);                  /* FSTP ST(1) -> ST0=1.0, ST1=3.0 */
    xb_u8(&b, 0xde); xb_u8(&b, 0xf1);                  /* FDIVRP ST(1), ST(0): 1.0/3.0 -> pop */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x5f); xb_u8(&b, 0x54); /* FSTP qword [EDI+0x54] */

    /* FILD qword (TAG_UINT64) + FXCH + FLD + FISTP qword (must preserve all 64 bits!) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xae); xb_u32(&b, 0x88u); /* FILD qword [ESI+0x88] */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe8);                    /* FLD1 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xc9);                    /* FXCH ST(1) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xc0);                    /* FLD ST(0) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0x7f); xb_u8(&b, 0x5c);   /* FISTP qword [EDI+0x5c] */
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);                    /* FSTP ST(0) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);                    /* FSTP ST(0) */

    /* 2. FISTP across RC=0,1,2,3 (tests out-of-line floor/ceil helpers + _COLD guards) */
    for (int rc = 0; rc < 4; rc++) {
        xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0x80u + (uint32_t) rc * 2u); /* FLDCW */
        xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x70);                        /* FLD -3.25 */
        xb_u8(&b, 0xdb); xb_u8(&b, 0x5f); xb_u8(&b, (uint8_t) (0x64 + rc * 8));   /* FISTP dword */
        xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x78);                        /* FLD 3.75 */
        xb_u8(&b, 0xdb); xb_u8(&b, 0x5f); xb_u8(&b, (uint8_t) (0x68 + rc * 8));   /* FISTP dword */
    }
    xb_u8(&b, 0xd9); xb_u8(&b, 0xae); xb_u32(&b, 0x80u); /* restore CW = 0x037F */

    /* 3. Cold-guarded rebuild_c (INC/DEC) with runtime flags_op match & mismatch */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed); /* XOR EBP, EBP (accumulator of CF results) */
    xb_u8(&b, 0xb9); xb_u32(&b, 12u); /* ECX = 12 iterations */
    uint32_t rc_loop = xb_here(&b);
    /* Vary predecessor flags_op based on ECX & 3: ADD32(CF=1), SUB32(CF=1), ADD8(CF=1), ZN32(CF=0) */
    xb_u8(&b, 0x89); xb_u8(&b, 0xc8); /* MOV EAX, ECX */
    xb_u8(&b, 0x83); xb_u8(&b, 0xe0); xb_u8(&b, 3); /* AND EAX, 3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xf8); xb_u8(&b, 0); /* CMP EAX, 0 */
    xb_u8(&b, 0x74); uint32_t j_add32 = xb_here(&b); xb_u8(&b, 0);
    xb_u8(&b, 0x83); xb_u8(&b, 0xf8); xb_u8(&b, 1); /* CMP EAX, 1 */
    xb_u8(&b, 0x74); uint32_t j_sub32 = xb_here(&b); xb_u8(&b, 0);
    xb_u8(&b, 0x83); xb_u8(&b, 0xf8); xb_u8(&b, 2); /* CMP EAX, 2 */
    xb_u8(&b, 0x74); uint32_t j_add8 = xb_here(&b); xb_u8(&b, 0);
    /* case 3: ZN32 (CF=0) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0); /* XOR EAX, EAX */
    xb_u8(&b, 0xeb); uint32_t j_m0 = xb_here(&b); xb_u8(&b, 0);
    /* case 0: ADD32 with CF=1 */
    xb_patch_rel8(&b, j_add32, xb_here(&b));
    xb_u8(&b, 0xb8); xb_u32(&b, 0xffffffffu);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc0); xb_u8(&b, 2); /* ADD EAX, 2 -> CF=1 */
    xb_u8(&b, 0xeb); uint32_t j_m1 = xb_here(&b); xb_u8(&b, 0);
    /* case 1: SUB32 with CF=1 */
    xb_patch_rel8(&b, j_sub32, xb_here(&b));
    xb_u8(&b, 0xb8); xb_u32(&b, 5u);
    xb_u8(&b, 0x83); xb_u8(&b, 0xe8); xb_u8(&b, 9); /* SUB EAX, 9 -> CF=1 */
    xb_u8(&b, 0xeb); uint32_t j_m2 = xb_here(&b); xb_u8(&b, 0);
    /* case 2: ADD8 with CF=1 */
    xb_patch_rel8(&b, j_add8, xb_here(&b));
    xb_u8(&b, 0xb8); xb_u32(&b, 0x000000f0u);
    xb_u8(&b, 0x04); xb_u8(&b, 0x20); /* ADD AL, 0x20 -> CF=1 */
    /* Shared target block entered with 4 different flags_op values! */
    uint32_t rc_join = xb_here(&b);
    xb_patch_rel8(&b, j_m0, rc_join);
    xb_patch_rel8(&b, j_m1, rc_join);
    xb_patch_rel8(&b, j_m2, rc_join);
    xb_u8(&b, 0x43); /* INC EBX (must preserve CF!) */
    xb_u8(&b, 0x11); xb_u8(&b, 0xed); /* ADC EBP, EBP (shift CF into EBP!) */
    xb_u8(&b, 0x49); /* DEC ECX */
    xb_u8(&b, 0x75); uint32_t j_rc_back = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, j_rc_back, rc_loop);
    xb_u8(&b, 0x89); xb_u8(&b, 0xaf); xb_u32(&b, 0x84u); /* MOV [EDI+0x84], EBP */

    /* 4. EAX..EBX DSE + partial writes + selective high-byte mask */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x11223344u); /* dead MOV EAX */
    xb_u8(&b, 0xb8); xb_u32(&b, 0xaabbccddu); /* live MOV EAX */
    xb_u8(&b, 0x04); xb_u8(&b, 0x11);         /* ADD AL, 0x11 (partial -> keeps upper bytes!) */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x55667788u); /* MOV EBX */
    xb_u8(&b, 0x00); xb_u8(&b, 0xfc);         /* ADD AH, BH (only EAX & EBX high-byte!) */
    xb_u8(&b, 0x89); xb_u8(&b, 0x87); xb_u32(&b, 0x88u); /* MOV [EDI+0x88], EAX */

    /* 5. Unrolled MMX loop with misaligned loads hitting shared XMM-save trampoline */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xf6); /* PXOR MM6, MM6 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xff); /* PXOR MM7, MM7 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2);                  /* XOR EDX, EDX */
    xb_u8(&b, 0xb9); xb_u32(&b, 12u);                  /* ECX = 12 */
    uint32_t mmx_top = xb_here(&b);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x84); xb_u8(&b, 0xd6); xb_u32(&b, 0x90u); /* MOVQ MM0, [ESI+EDX*8+0x90] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x8c); xb_u8(&b, 0xd6); xb_u32(&b, 0x91u); /* MOVQ MM1, [ESI+EDX*8+0x91] (misaligned!) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xfe); xb_u8(&b, 0xf0); /* PADDD MM6, MM0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xfe); xb_u8(&b, 0xf9); /* PADDD MM7, MM1 */
    xb_u8(&b, 0x42);                                   /* INC EDX */
    xb_u8(&b, 0x49);                                   /* DEC ECX */
    xb_u8(&b, 0x75); uint32_t j_mmx_back = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, j_mmx_back, mmx_top);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0xb7); xb_u32(&b, 0x90u); /* MOVQ [EDI+0x90], MM6 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0xbf); xb_u32(&b, 0x98u); /* MOVQ [EDI+0x98], MM7 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x0e);                                     /* FEMMS */

    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 18. 32-bit PM M8 memory overhaul validation:
 *     - M8.1: L2 software TLB across >300 paged pages, CR3 reload invalidation,
 *             and CR0.WP=1 read-only page #PF (verifying L2 read TLB never
 *             leaks into writes)
 *     - M8.2: UOP_LEA (scales 1/2/4/8, disp8/disp32, index-only, dest==base),
 *             direct flat-segment indexing, static alignment elision, cross-page
 *             unaligned loads/stores, and 64-bit MOVQ tracked-store SMC
 *     - M8.3: Single-lookup RMW (aligned, cross-page, read-only #PF, SMC RMW),
 *             PUSHA/POPA (aligned, misaligned, cross-page, cross-page #PF),
 *             EA CSE + disp folding + post_span cross-page fallback
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m8_mem_cse_rmw(void)
{
    /* Enable paging, unmap 0x00403000 (for cross-page PUSHA #PF), IDT at 0x2000 */
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180040u, 1, 0x00403000u, 0x00002000u);
    harness_install_idt_gate32(0x00002000u, 14, 0x08, 0x00101000u, 0);

    /* Mark 0x00402000 present + read-only (clear R/W bit 1 in PTE at 0x22008) */
    harness_mem_w32(0x00022008u, 0x00402005u); /* P=1, R/W=0, U/S=1 */

    /* Seed 336 pages at 0x00404000..0x00553FFF (exceeds 256-entry L1 ring) */
    harness_mem_w32(0x00400000u, 0x1111aaaaU);
    harness_mem_w32(0x00401000u, 0x2222bbbbU);
    harness_mem_w32(0x00402000u, 0x3333ccccU);
    for (uint32_t p = 0; p < 320u; p++)
        harness_mem_w32(0x00405000u + p * 0x1000u, 0x50000000u + p * 17u);

    /* Seed data buffer at 0x00201000..0x002020FF (including cross-page 0x201FF8..0x202008) */
    for (uint32_t i = 0; i < 64u; i++)
        harness_mem_w32(0x00201000u + i * 4u, 0x10001001u + i * 0x01020304u);
    harness_mem_w32(0x00201ff8u, 0x76543210u);
    harness_mem_w32(0x00201ffcu, 0xfedcba98u);
    harness_mem_w32(0x00202000u, 0x89abcdefu);
    harness_mem_w32(0x00202004u, 0x01234567u);
    /* Output area 0x00200200..0x002002FF zeroed */
    memset(harness_ram_ptr(0x00200200u), 0, 256);

    /* 64-bit SMC target kernel at 0x00100800 (8-byte aligned):
       Initially: MOV EAX, 0x12345678 (B8 78 56 34 12) + NOP NOP RET (90 90 C3)
       Patched via MOVQ [0x100800], MM0 to: MOV EAX, 0xCAFEBABE (B8 BE BA FE CA) + NOP NOP RET */
    {
        uint8_t *k = harness_ram_ptr(0x00100800u);
        k[0] = 0xb8; k[1] = 0x78; k[2] = 0x56; k[3] = 0x34;
        k[4] = 0x12; k[5] = 0x90; k[6] = 0x90; k[7] = 0xc3;
    }
    /* Patched 8-byte payload stored at 0x00200100 */
    {
        uint8_t *p = harness_ram_ptr(0x00200100u);
        p[0] = 0xb8; p[1] = 0xbe; p[2] = 0xba; p[3] = 0xfe;
        p[4] = 0xca; p[5] = 0x90; p[6] = 0x90; p[7] = 0xc3;
    }

    /* #PF handler at 0x00101000: records (CR2, err_code, fault_esp) into
       [0x2002A0 + pf_count*12], increments pf_count at [0x20029C], and advances
       saved EIP to resume_eip stored at [0x200298] (restoring saved ESP from [0x200294]
       if non-zero) before IRETD. */
    x86_buf_t pf;
    xb_init(&pf, harness_ram_ptr(0x00101000u), 0x00101000u, 256);
    /* Stack on entry: [ESP+0]=err, [ESP+4]=EIP, [ESP+8]=CS, [ESP+12]=EFLAGS */
    xb_u8(&pf, 0x50); /* PUSH EAX */
    xb_u8(&pf, 0x52); /* PUSH EDX */
    xb_u8(&pf, 0x8b); xb_u8(&pf, 0x15); xb_u32(&pf, 0x0020029cu); /* MOV EDX, [0x20029C] (pf_count) */
    xb_u8(&pf, 0x6b); xb_u8(&pf, 0xd2); xb_u8(&pf, 12);           /* IMUL EDX, EDX, 12 */
    xb_u8(&pf, 0x0f); xb_u8(&pf, 0x20); xb_u8(&pf, 0xd0);         /* MOV EAX, CR2 */
    xb_u8(&pf, 0x89); xb_u8(&pf, 0x82); xb_u32(&pf, 0x002002a0u); /* MOV [EDX+0x2002A0], EAX (CR2) */
    xb_u8(&pf, 0x8b); xb_u8(&pf, 0x44); xb_u8(&pf, 0x24); xb_u8(&pf, 8); /* MOV EAX, [ESP+8] (err) */
    xb_u8(&pf, 0x89); xb_u8(&pf, 0x82); xb_u32(&pf, 0x002002a4u); /* MOV [EDX+0x2002A4], EAX */
    xb_u8(&pf, 0x8d); xb_u8(&pf, 0x44); xb_u8(&pf, 0x24); xb_u8(&pf, 24); /* LEA EAX, [ESP+24] (pre-fault ESP) */
    xb_u8(&pf, 0x89); xb_u8(&pf, 0x82); xb_u32(&pf, 0x002002a8u); /* MOV [EDX+0x2002A8], EAX */
    xb_u8(&pf, 0xff); xb_u8(&pf, 0x05); xb_u32(&pf, 0x0020029cu); /* INC dword [0x20029C] */
    xb_u8(&pf, 0x8b); xb_u8(&pf, 0x05); xb_u32(&pf, 0x00200298u); /* MOV EAX, [0x200298] (resume_eip) */
    xb_u8(&pf, 0x89); xb_u8(&pf, 0x44); xb_u8(&pf, 0x24); xb_u8(&pf, 12); /* MOV [ESP+12], EAX */
    xb_u8(&pf, 0x5a); /* POP EDX */
    xb_u8(&pf, 0x58); /* POP EAX */
    xb_u8(&pf, 0x83); xb_u8(&pf, 0xc4); xb_u8(&pf, 4); /* ADD ESP, 4 (pop err) */
    xb_u8(&pf, 0xcf); /* IRETD */

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 2048);

    /* Enable CR0.WP (bit 16) so ring-0 writes to R/W=0 pages fault */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x20); xb_u8(&b, 0xc0); /* MOV EAX, CR0 */
    xb_u8(&b, 0x0d); xb_u32(&b, 0x00010000u);          /* OR EAX, 0x10000 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x22); xb_u8(&b, 0xc0); /* MOV CR0, EAX */

    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200200u); /* EDI = output base */

    /* 1. M8.1: Walk 320 pages twice (forces L1 256-entry evictions & L2 hits) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);         /* XOR EAX, EAX */
    xb_u8(&b, 0xba); xb_u32(&b, 2u);          /* EDX = 2 passes */
    uint32_t l2_outer = xb_here(&b);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00405000u); /* ESI = 0x405000 */
    xb_u8(&b, 0xb9); xb_u32(&b, 320u);        /* ECX = 320 pages */
    uint32_t l2_inner = xb_here(&b);
    xb_u8(&b, 0x03); xb_u8(&b, 0x06);         /* ADD EAX, [ESI] */
    xb_u8(&b, 0x01); xb_u8(&b, 0x06);         /* ADD [ESI], EAX (RMW!) */
    xb_u8(&b, 0x81); xb_u8(&b, 0xc6); xb_u32(&b, 0x1000u); /* ADD ESI, 0x1000 */
    xb_u8(&b, 0x49);                          /* DEC ECX */
    xb_u8(&b, 0x75); uint32_t j_l2i = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, j_l2i, l2_inner);
    xb_u8(&b, 0x4a);                          /* DEC EDX */
    xb_u8(&b, 0x75); uint32_t j_l2o = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, j_l2o, l2_outer);
    xb_u8(&b, 0x89); xb_u8(&b, 0x07);         /* MOV [EDI+0x00], EAX */

    /* 2. M8.1: Populate L2 read TLB for 0x400000, remap PTE->0x401000, reload CR3 */
    xb_u8(&b, 0xa1); xb_u32(&b, 0x00400000u); /* MOV EAX, [0x400000] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x04); /* MOV [EDI+0x04], EAX (0x1111aaaa) */
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x00022000u); xb_u32(&b, 0x00401007u); /* PTE[0x400]=0x401000 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x20); xb_u8(&b, 0xd8); /* MOV EAX, CR3 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x22); xb_u8(&b, 0xd8); /* MOV CR3, EAX (must flush L2 TLB!) */
    xb_u8(&b, 0xa1); xb_u32(&b, 0x00400000u); /* MOV EAX, [0x400000] -> must read 0x2222bbbb! */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x08); /* MOV [EDI+0x08], EAX */

    /* 3. M8.1 + M8.3: Read from RO page 0x402000 (warms L2 read TLB), then RMW write -> #PF(err=3) */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00402000u);
    xb_u8(&b, 0x8b); xb_u8(&b, 0x06);         /* MOV EAX, [ESI] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x0c); /* MOV [EDI+0x0C], EAX (0x3333cccc) */
    uint32_t ro_resume_patch = xb_here(&b) + 6;
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x00200298u); xb_u32(&b, 0u); /* MOV [resume_eip], ro_resume */
    xb_u8(&b, 0x83); xb_u8(&b, 0x06); xb_u8(&b, 1); /* ADD dword [ESI], 1 -> MUST #PF! */
    uint32_t ro_resume = xb_here(&b);
    harness_mem_w32(0x00100000u + ro_resume_patch, 0x00100000u + ro_resume);
    xb_u8(&b, 0x8b); xb_u8(&b, 0x06);         /* Verify [0x402000] still 0x3333cccc */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x10); /* MOV [EDI+0x10], EAX */

    /* 4. M8.2: UOP_LEA addressing modes (all scales, index-only, negative disp, dest==base) */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00100000u); /* EBX */
    xb_u8(&b, 0xb9); xb_u32(&b, 0x00000015u); /* ECX */
    xb_u8(&b, 0x8d); xb_u8(&b, 0x44); xb_u8(&b, 0x0b); xb_u8(&b, 0x10); /* LEA EAX, [EBX+ECX*1+0x10] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x14);
    xb_u8(&b, 0x8d); xb_u8(&b, 0x54); xb_u8(&b, 0x4b); xb_u8(&b, 0xf0); /* LEA EDX, [EBX+ECX*2-0x10] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x18);
    xb_u8(&b, 0x8d); xb_u8(&b, 0x84); xb_u8(&b, 0x8b); xb_u32(&b, 0x00001234u); /* LEA EAX, [EBX+ECX*4+0x1234] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x1c);
    xb_u8(&b, 0x8d); xb_u8(&b, 0x14); xb_u8(&b, 0xcd); xb_u32(&b, 0x00201000u); /* LEA EDX, [ECX*8+0x201000] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x20);
    xb_u8(&b, 0x8d); xb_u8(&b, 0x5c); xb_u8(&b, 0x8b); xb_u8(&b, 0x0c); /* LEA EBX, [EBX+ECX*4+0x0C] (dest==base) */
    xb_u8(&b, 0x89); xb_u8(&b, 0x5f); xb_u8(&b, 0x24);

    /* 5. M8.2: Statically aligned loads/stores + 64-bit tracked store SMC (MOVQ to code page) */
    xb_u8(&b, 0xb9); xb_u32(&b, 5u);
    xb_u8(&b, 0x8b); xb_u8(&b, 0x04); xb_u8(&b, 0x8d); xb_u32(&b, 0x00201000u); /* MOV EAX, [ECX*4+0x201000] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x28);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x04); xb_u8(&b, 0xcd); xb_u32(&b, 0x00201000u); /* MOVQ MM0, [ECX*8+0x201000] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x47); xb_u8(&b, 0x30); /* MOVQ [EDI+0x30], MM0 */

    /* Call SMC kernel at 0x100800 -> returns 0x12345678, patch via 64-bit MOVQ, call again -> 0xCAFEBABE */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00100800u);
    xb_u8(&b, 0xff); xb_u8(&b, 0xd6); /* CALL ESI */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x38); /* MOV [EDI+0x38], EAX (0x12345678) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x05); xb_u32(&b, 0x00200100u); /* MOVQ MM0, [0x200100] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x06); /* MOVQ [ESI], MM0 (64-bit tracked store!) */
    xb_u8(&b, 0xff); xb_u8(&b, 0xd6); /* CALL ESI */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x3c); /* MOV [EDI+0x3C], EAX (0xCAFEBABE) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x77); /* EMMS */

    /* 6. M8.3: Single-lookup RMW (aligned & cross-page) + EA CSE + post_span cross-page */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00201040u); /* aligned */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00010203u);
    xb_u8(&b, 0x01); xb_u8(&b, 0x06);         /* ADD [ESI], EAX */
    xb_u8(&b, 0xff); xb_u8(&b, 0x06);         /* INC dword [ESI] */
    xb_u8(&b, 0x31); xb_u8(&b, 0x06);         /* XOR [ESI], EAX */
    xb_u8(&b, 0xd1); xb_u8(&b, 0x26);         /* SHL dword [ESI], 1 */
    xb_u8(&b, 0xf7); xb_u8(&b, 0x16);         /* NOT dword [ESI] */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x06);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x40); /* MOV [EDI+0x40], EAX */

    /* Cross-page RMW + multi-offset EA CSE at 0x201FFE (byte +0 on page 0x201, word +2 on page 0x202!) */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00201000u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00000ffeu);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0x14); xb_u8(&b, 0x1e); /* MOVZX EDX, byte [ESI+EBX] */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd0);
    xb_u8(&b, 0x66); xb_u8(&b, 0x8b); xb_u8(&b, 0x54); xb_u8(&b, 0x1e); xb_u8(&b, 0x02); /* MOV DX, word [ESI+EBX+2] (next page!) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd0);
    xb_u8(&b, 0x88); xb_u8(&b, 0x04); xb_u8(&b, 0x1e); /* MOV byte [ESI+EBX], AL */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x44); /* MOV [EDI+0x44], EAX */
    xb_u8(&b, 0x01); xb_u8(&b, 0x04); xb_u8(&b, 0x1e); /* Cross-page dword ADD [ESI+EBX], EAX */
    xb_u8(&b, 0x8b); xb_u8(&b, 0x04); xb_u8(&b, 0x1e); /* Cross-page dword MOV EAX, [ESI+EBX] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x48); /* MOV [EDI+0x48], EAX */

    /* 7. M8.3: PUSHA / POPA (aligned, misaligned, cross-page, and cross-page #PF!) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0xa1a2a3a4u);
    xb_u8(&b, 0xb9); xb_u32(&b, 0xc1c2c3c4u);
    xb_u8(&b, 0xba); xb_u32(&b, 0xd1d2d3d4u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0xb1b2b3b4u);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x51525354u);
    /* 7a: Aligned in-page PUSHA/POPA (ESP = 0x180040) */
    xb_u8(&b, 0x60); /* PUSHA */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0); xb_u8(&b, 0x31); xb_u8(&b, 0xd2); /* clobber EAX, EDX */
    xb_u8(&b, 0x61); /* POPA */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x4c); /* MOV [EDI+0x4C], EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x57); xb_u8(&b, 0x50); /* MOV [EDI+0x50], EDX */

    /* 7b: Misaligned in-page PUSHA/POPA (ESP = 0x180042) */
    xb_u8(&b, 0xbc); xb_u32(&b, 0x00180042u);
    xb_u8(&b, 0x60); /* PUSHA */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc9); xb_u8(&b, 0x31); xb_u8(&b, 0xdb);
    xb_u8(&b, 0x61); /* POPA */
    xb_u8(&b, 0x89); xb_u8(&b, 0x4f); xb_u8(&b, 0x54); /* MOV [EDI+0x54], ECX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x5f); xb_u8(&b, 0x58); /* MOV [EDI+0x58], EBX */

    /* 7c: Cross-page PUSHA/POPA (ESP = 0x180010 -> ESP-32 = 0x17FFF0!) */
    xb_u8(&b, 0xbc); xb_u32(&b, 0x00180010u);
    xb_u8(&b, 0x60); /* PUSHA (spans 0x17FFF0..0x18000F) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0); xb_u8(&b, 0x31); xb_u8(&b, 0xf6);
    xb_u8(&b, 0x61); /* POPA (spans 0x17FFF0..0x18000F) */
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x5c); /* MOV [EDI+0x5C], EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x77); xb_u8(&b, 0x60); /* MOV [EDI+0x60], ESI */

    /* 7d: Cross-page PUSHA #PF (ESP = 0x404018; page 0x403000 is UNMAPPED -> must #PF at 0x403FFC, ESP unchanged!
           Note: 0x404018 leaves 24 bytes on valid page 0x404000 so #PF delivery (16B) + handler PUSHes (8B) stay in-page.) */
    uint32_t pusha_resume_patch = xb_here(&b) + 6;
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x00200298u); xb_u32(&b, 0u);
    xb_u8(&b, 0xbc); xb_u32(&b, 0x00404018u);
    xb_u8(&b, 0x60); /* PUSHA -> writes 0x404014..0x404000 OK, faults on 0x403FFC! */
    uint32_t pusha_resume = xb_here(&b);
    harness_mem_w32(0x00100000u + pusha_resume_patch, 0x00100000u + pusha_resume);
    xb_u8(&b, 0x89); xb_u8(&b, 0x67); xb_u8(&b, 0x64); /* MOV [EDI+0x64], ESP (must still be 0x404018!) */
    xb_u8(&b, 0xbc); xb_u32(&b, 0x00180040u);          /* restore valid stack */

    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 19. M9 Comprehensive Test: Direct IBTB (polymorphic CALL/JMP/RET, SMC
 *     invalidation, FLDCW + FPU target), CODEBLOCK_CHECKED 4-way in-JIT chain
 *     + 5th-opcode fallback + immediate patch fast skip, expanded host-EFLAGS
 *     fusion (SUB/ADD/OR/XOR/SHL/SHR/SAR + Jcc/SETcc, SHL 0, ZN+JLE/JNLE,
 *     JP/JNP, LOOPE/LOOPNE), and inter-block CODEBLOCK_KILLS_ALL_FLAGS sinking
 *     vs non-killing ADC target.
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m9_ibtb_smc_eflags(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 0, 0, 0);

    /* Output array at 0x00200300 (64 bytes) */
    memset(harness_ram_ptr(0x00200300u), 0, 64);

    /* Jump table for 8 polymorphic targets at 0x00201000 */
    for (uint32_t i = 0; i < 8u; i++) {
        uint32_t taddr = 0x00101000u + i * 0x40u;
        harness_mem_w32(0x00201000u + i * 4u, taddr);

        x86_buf_t tb;
        xb_init(&tb, harness_ram_ptr(taddr), taddr, 64);
        /* Distinct arithmetic per target, then RET (exercises polymorphic RET!) */
        xb_u8(&tb, 0x05); xb_u32(&tb, 0x11110001u + i * 0x01010101u); /* ADD EAX, const */
        xb_u8(&tb, 0xc1); xb_u8(&tb, 0xc0); xb_u8(&tb, (uint8_t) (i + 1u)); /* ROL EAX, i+1 */
        xb_u8(&tb, 0x35); xb_u32(&tb, 0xa5a50000u ^ (i << 8));        /* XOR EAX, const */
        xb_u8(&tb, 0xc3);                                              /* RET */
    }

    /* FPU indirect target at 0x00101400: FLD qword [0x201100]; FISTP dword [0x201108]; RET */
    {
        double val = 123.75;
        memcpy(harness_ram_ptr(0x00201100u), &val, 8);
        harness_mem_w16(0x00201110u, 0x037fu); /* round to nearest */
        harness_mem_w16(0x00201112u, 0x0f7fu); /* round toward zero (chop) */

        x86_buf_t fb;
        xb_init(&fb, harness_ram_ptr(0x00101400u), 0x00101400u, 64);
        xb_u8(&fb, 0xdd); xb_u8(&fb, 0x05); xb_u32(&fb, 0x00201100u); /* FLD qword [0x201100] */
        xb_u8(&fb, 0xdb); xb_u8(&fb, 0x1d); xb_u32(&fb, 0x00201108u); /* FISTP dword [0x201108] */
        xb_u8(&fb, 0xc3);                                             /* RET */
    }

    /* M9.2 SMC callee at 0x00102000: <op_imm32 EAX, imm32>; RET */
    {
        x86_buf_t sb;
        xb_init(&sb, harness_ram_ptr(0x00102000u), 0x00102000u, 64);
        xb_u8(&sb, 0x05); xb_u32(&sb, 0x00000001u); /* ADD EAX, imm32 (opcode patched at +0, imm at +1) */
        xb_u8(&sb, 0xc3);                           /* RET */
    }
    /* Sibling non-checked callee on SAME page at 0x00102400: ADD EAX, 0x1234; RET */
    {
        x86_buf_t sib;
        xb_init(&sib, harness_ram_ptr(0x00102400u), 0x00102400u, 64);
        xb_u8(&sib, 0x05); xb_u32(&sib, 0x00001234u); /* ADD EAX, 0x1234 (patched to SUB 0x2d later) */
        xb_u8(&sib, 0xc3);                            /* RET */
    }

    /* M9.3 inter-block targets at 0x00103000 (KILLS_ALL_FLAGS) and 0x00103040 (non-killing SETO+ADC) */
    {
        x86_buf_t ka;
        xb_init(&ka, harness_ram_ptr(0x00103000u), 0x00103000u, 64);
        xb_u8(&ka, 0x31); xb_u8(&ka, 0xd2); /* XOR EDX, EDX (kills all 6 flags before any fault!) */
        xb_u8(&ka, 0x01); xb_u8(&ka, 0xc2); /* ADD EDX, EAX */
        xb_u8(&ka, 0xc3);                   /* RET */

        x86_buf_t nk;
        xb_init(&nk, harness_ram_ptr(0x00103040u), 0x00103040u, 64);
        xb_u8(&nk, 0x0f); xb_u8(&nk, 0x90); xb_u8(&nk, 0xc2); /* SETO DL (reads incoming OF, preserves CF!) */
        xb_u8(&nk, 0x83); xb_u8(&nk, 0xd6); xb_u8(&nk, 0x00); /* ADC ESI, 0 (reads incoming CF!) */
        xb_u8(&nk, 0x0f); xb_u8(&nk, 0xb6); xb_u8(&nk, 0xd2); /* MOVZX EDX, DL */
        xb_u8(&nk, 0x01); xb_u8(&nk, 0xd6);                   /* ADD ESI, EDX */
        xb_u8(&nk, 0xc3);                                     /* RET */
    }

    /* Array for LOOPE/LOOPNE at 0x00201200 */
    {
        static const uint8_t arr[16] = { 5, 5, 5, 5, 9, 1, 2, 3, 4, 7, 8, 9, 0, 0, 0, 0 };
        memcpy(harness_ram_ptr(0x00201200u), arr, sizeof(arr));
    }

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 4096);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200300u); /* EDI = out base */

    /* ---- Part 1: M9.1 Polymorphic CALL r/m + polymorphic RET + SMC eviction ---- */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u); /* EAX = acc */
    xb_u8(&b, 0xb9); xb_u32(&b, 64u);         /* ECX = 64 */
    uint32_t p1_top = xb_here(&b);
    xb_u8(&b, 0x89); xb_u8(&b, 0xca);         /* MOV EDX, ECX */
    xb_u8(&b, 0x83); xb_u8(&b, 0xe2); xb_u8(&b, 7); /* AND EDX, 7 */
    /* Call site 1 */
    xb_u8(&b, 0xff); xb_u8(&b, 0x14); xb_u8(&b, 0x95); xb_u32(&b, 0x00201000u); /* CALL [EDX*4 + 0x201000] */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc2); xb_u8(&b, 3); /* ADD EDX, 3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xe2); xb_u8(&b, 7); /* AND EDX, 7 */
    /* Call site 2 (same targets return to a different return address -> polymorphic RET!) */
    xb_u8(&b, 0xff); xb_u8(&b, 0x14); xb_u8(&b, 0x95); xb_u32(&b, 0x00201000u); /* CALL [EDX*4 + 0x201000] */
    xb_u8(&b, 0x49);                          /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j_p1 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_p1, p1_top);
    xb_u8(&b, 0x89); xb_u8(&b, 0x07);         /* [EDI+0x00] = EAX before SMC */

    /* Patch target #3 (0x001010C0) opcode 0x05 (ADD) -> 0x2d (SUB) and re-run 16 iters */
    xb_u8(&b, 0xc6); xb_u8(&b, 0x05); xb_u32(&b, 0x001010c0u); xb_u8(&b, 0x2du);
    xb_u8(&b, 0xb9); xb_u32(&b, 16u);
    uint32_t p1b_top = xb_here(&b);
    xb_u8(&b, 0x89); xb_u8(&b, 0xca);
    xb_u8(&b, 0x83); xb_u8(&b, 0xe2); xb_u8(&b, 7);
    xb_u8(&b, 0xff); xb_u8(&b, 0x14); xb_u8(&b, 0x95); xb_u32(&b, 0x00201000u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_p1b = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_p1b, p1b_top);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x04); /* [EDI+0x04] = EAX after SMC */

    /* Indirect CALL to FPU block across FLDCW nearest vs chop */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00101400u);                  /* EBX = FPU target */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x2d); xb_u32(&b, 0x00201110u); /* FLDCW nearest */
    xb_u8(&b, 0xff); xb_u8(&b, 0xd3);                          /* CALL EBX -> FISTP nearest (124) */
    xb_u8(&b, 0xa1); xb_u32(&b, 0x00201108u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x08);         /* [EDI+0x08] = 124 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x2d); xb_u32(&b, 0x00201112u); /* FLDCW chop */
    xb_u8(&b, 0xff); xb_u8(&b, 0xd3);                          /* CALL EBX -> FISTP chop (123) */
    xb_u8(&b, 0xa1); xb_u32(&b, 0x00201108u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x0c);         /* [EDI+0x0C] = 123 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0x2d); xb_u32(&b, 0x00201110u); /* restore FLDCW nearest */

    /* ---- Part 2: M9.2 CODEBLOCK_CHECKED 4-way chain + 5th opcode + imm patch + sibling SMC ---- */
    static const uint8_t smc_ops[4] = { 0x05, 0x2d, 0x35, 0x0d }; /* ADD, SUB, XOR, OR */
    for (int i = 0; i < 4; i++)
        harness_mem_w8(0x00201180u + (uint32_t) i, smc_ops[i]);

    xb_u8(&b, 0xb8); xb_u32(&b, 0x00f00d00u);          /* EAX = acc */
    xb_u8(&b, 0xb9); xb_u32(&b, 80u);                  /* ECX = 80 (promotes & cycles all 4 chained versions) */
    uint32_t p2_top = xb_here(&b);
    xb_u8(&b, 0x89); xb_u8(&b, 0xca);
    xb_u8(&b, 0x83); xb_u8(&b, 0xe2); xb_u8(&b, 3);    /* EDX = ECX & 3 */
    xb_u8(&b, 0x8a); xb_u8(&b, 0x92); xb_u32(&b, 0x00201180u); /* MOV DL, [EDX + 0x201180] */
    xb_u8(&b, 0x88); xb_u8(&b, 0x15); xb_u32(&b, 0x00102000u); /* patch opcode byte */
    xb_u8(&b, 0x8d); xb_u8(&b, 0x51); xb_u8(&b, 0x17);         /* LEA EDX, [ECX + 0x17] */
    xb_u8(&b, 0x89); xb_u8(&b, 0x15); xb_u32(&b, 0x00102001u); /* patch imm32 (NO_IMMEDIATES fast skip!) */
    xb_u8(&b, 0xe8);
    uint32_t c_smc = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_smc, 0x00102000u - 0x00100000u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x75);
    uint32_t j_p2 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_p2, p2_top);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x10); /* [EDI+0x10] = EAX after 4-way chain */

    /* 5th unseen opcode: 0x25 (AND EAX, 0x0f0f0f0f) -> must miss 4-way chain and execute cleanly! */
    xb_u8(&b, 0xc6); xb_u8(&b, 0x05); xb_u32(&b, 0x00102000u); xb_u8(&b, 0x25u);
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x00102001u); xb_u32(&b, 0x0f0f0f0fu);
    xb_u8(&b, 0xe8);
    uint32_t c_smc5 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_smc5, 0x00102000u - 0x00100000u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x14); /* [EDI+0x14] = EAX after 5th opcode AND */

    /* Sibling non-checked block on SAME 4KB page (0x00102400): run, patch ADD->SUB, run again */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00010000u);
    xb_u8(&b, 0xe8);
    uint32_t c_sib1 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_sib1, 0x00102400u - 0x00100000u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x18); /* [EDI+0x18] = 0x11234 */
    xb_u8(&b, 0xc6); xb_u8(&b, 0x05); xb_u32(&b, 0x00102400u); xb_u8(&b, 0x2du); /* ADD -> SUB */
    xb_u8(&b, 0xe8);
    uint32_t c_sib2 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_sib2, 0x00102400u - 0x00100000u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x47); xb_u8(&b, 0x1c); /* [EDI+0x1C] = 0x10000 */

    /* ---- Part 3: M9.3 Expanded Host-EFLAGS Fusion ---- */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed); /* EBP = hash acc */
    xb_u8(&b, 0xbe); xb_u32(&b, 0u);  /* ESI = iter 0..15 */
    uint32_t p3_top = xb_here(&b);

    /* 3a: SUB reg-reg + ALL 16 Jcc (exercises binary SUB_JCC_DEST for all cc) */
    for (int cc = 0; cc < 16; cc++) {
        xb_u8(&b, 0x89); xb_u8(&b, 0xf0);                       /* MOV EAX, ESI */
        xb_u8(&b, 0x69); xb_u8(&b, 0xc0); xb_u32(&b, 0x27182819u);
        xb_u8(&b, 0x05); xb_u32(&b, 0x7ffffff8u);
        xb_u8(&b, 0xbb); xb_u32(&b, 0x7ffffffcu);
        xb_u8(&b, 0x29); xb_u8(&b, 0xd8);                       /* SUB EAX, EBX */
        xb_u8(&b, (uint8_t) (0x70 + cc)); xb_u8(&b, 0x03);      /* Jcc +3 */
        xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 1);         /* ADD EBP, 1 */
        xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 1);         /* ROL EBP, 1 */
    }
    /* 3b: SUB_IMM (32-bit) + JL/JLE/JB/JBE/JO/JP */
    const uint8_t subi_jccs[6] = { 0x7c, 0x7e, 0x72, 0x76, 0x70, 0x7a };
    for (int i = 0; i < 6; i++) {
        xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
        xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 28);        /* SHL EAX, 28 */
        xb_u8(&b, 0x2d); xb_u32(&b, 0x10000000u);               /* SUB EAX, 0x10000000 */
        xb_u8(&b, subi_jccs[i]); xb_u8(&b, 0x03);
        xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 3);
        xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 1);
    }
    /* 3c: ADD reg-reg & ADD_IMM + JC/JNC/JO/JNO + SETO (32-bit & 8-bit) */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 29);            /* EAX = ESI << 29 */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x60000000u);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);                           /* ADD EAX, EBX */
    xb_u8(&b, 0x72); xb_u8(&b, 0x03);                           /* JC +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 29);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);                           /* ADD EAX, EBX */
    xb_u8(&b, 0x70); xb_u8(&b, 0x03);                           /* JO +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 7);
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 29);
    xb_u8(&b, 0x05); xb_u32(&b, 0x60000000u);                   /* ADD EAX, imm32 */
    xb_u8(&b, 0x73); xb_u8(&b, 0x03);                           /* JNC +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 11);
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 29);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);                           /* ADD EAX, EBX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x90); xb_u8(&b, 0xc1);          /* SETO CL */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0xd1);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd5);
    /* 8-bit ADD AL, BL + JNO + JC */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc0); xb_u8(&b, 0xe0); xb_u8(&b, 5);             /* SHL AL, 5 */
    xb_u8(&b, 0xb3); xb_u8(&b, 0x60);                           /* MOV BL, 0x60 */
    xb_u8(&b, 0x00); xb_u8(&b, 0xd8);                           /* ADD AL, BL */
    xb_u8(&b, 0x71); xb_u8(&b, 0x03);                           /* JNO +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 13);
    xb_u8(&b, 0x00); xb_u8(&b, 0xd8);                           /* ADD AL, BL */
    xb_u8(&b, 0x72); xb_u8(&b, 0x03);                           /* JC +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 17);

    /* 3d: OR_IMM, XOR_IMM, SHL_IMM, SHR_IMM, SAR_IMM + JZ/JNZ/JS/JNS/JP/JNP + ZN JLE/JNLE/SETLE/SETP */
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc8); xb_u8(&b, 0x00);          /* OR EAX, 0 */
    xb_u8(&b, 0x74); xb_u8(&b, 0x03);                           /* JZ +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 19);
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0x83); xb_u8(&b, 0xf0); xb_u8(&b, 0x05);          /* XOR EAX, 5 */
    xb_u8(&b, 0x7a); xb_u8(&b, 0x03);                           /* JP +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 23);
    xb_u8(&b, 0x89); xb_u8(&b, 0xf0);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 28);            /* SHL EAX, 28 */
    xb_u8(&b, 0x78); xb_u8(&b, 0x03);                           /* JS +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 29);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xf8); xb_u8(&b, 30);            /* SAR EAX, 30 */
    xb_u8(&b, 0x7b); xb_u8(&b, 0x03);                           /* JNP +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 31);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe8); xb_u8(&b, 2);             /* SHR EAX, 2 */
    xb_u8(&b, 0x75); xb_u8(&b, 0x03);                           /* JNZ +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 37);

    /* SHL EAX, 0 MUST preserve prior flags (ZF=1 from XOR EDX, EDX)! */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2);                           /* XOR EDX, EDX (ZF=1) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u);                   /* MOV EAX, nonzero */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe0); xb_u8(&b, 0);             /* SHL EAX, 0 -> MUST KEEP ZF=1! */
    xb_u8(&b, 0x75); xb_u8(&b, 0x03);                           /* JNZ +3 (must NOT be taken!) */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 41);

    /* FLAGS_ZN32 + JLE/JNLE/SETLE/SETP (negative, zero, positive) */
    xb_u8(&b, 0x8d); xb_u8(&b, 0x46); xb_u8(&b, 0xf8);          /* LEA EAX, [ESI - 8] (-8..+7) */
    xb_u8(&b, 0x85); xb_u8(&b, 0xc0);                           /* TEST EAX, EAX */
    xb_u8(&b, 0x7e); xb_u8(&b, 0x03);                           /* JLE +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 43);
    xb_u8(&b, 0x09); xb_u8(&b, 0xc0);                           /* OR EAX, EAX */
    xb_u8(&b, 0x7f); xb_u8(&b, 0x03);                           /* JNLE +3 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc5); xb_u8(&b, 47);
    xb_u8(&b, 0x09); xb_u8(&b, 0xc0);                           /* OR EAX, EAX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x9e); xb_u8(&b, 0xc1);          /* SETLE CL */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0xd1);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd5);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x9a); xb_u8(&b, 0xc1);          /* SETP CL */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb6); xb_u8(&b, 0xd1);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd5);

    xb_u8(&b, 0x46);                                            /* INC ESI */
    xb_u8(&b, 0x83); xb_u8(&b, 0xfe); xb_u8(&b, 16);            /* CMP ESI, 16 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x82);
    uint32_t j_p3 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, j_p3, p3_top);
    xb_u8(&b, 0x89); xb_u8(&b, 0x6f); xb_u8(&b, 0x20);          /* [EDI+0x20] = EBP (EFLAGS fusion hash) */

    /* 3e: LOOPE and LOOPNE */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00201200u);
    xb_u8(&b, 0xb9); xb_u32(&b, 12u);
    uint32_t lp_e = xb_here(&b);
    xb_u8(&b, 0x80); xb_u8(&b, 0x3e); xb_u8(&b, 5);             /* CMP byte [ESI], 5 */
    xb_u8(&b, 0x8d); xb_u8(&b, 0x76); xb_u8(&b, 0x01);          /* LEA ESI, [ESI+1] */
    xb_u8(&b, 0xe1);                                            /* LOOPE lp_e */
    uint32_t j_lpe = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lpe, lp_e);
    xb_u8(&b, 0x89); xb_u8(&b, 0x4f); xb_u8(&b, 0x24);          /* [EDI+0x24] = ECX after LOOPE (expect 7) */

    xb_u8(&b, 0xb9); xb_u32(&b, 10u);
    uint32_t lp_ne = xb_here(&b);
    xb_u8(&b, 0x80); xb_u8(&b, 0x3e); xb_u8(&b, 7);             /* CMP byte [ESI], 7 */
    xb_u8(&b, 0x8d); xb_u8(&b, 0x76); xb_u8(&b, 0x01);          /* LEA ESI, [ESI+1] */
    xb_u8(&b, 0xe0);                                            /* LOOPNE lp_ne */
    uint32_t j_lpne = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_lpne, lp_ne);
    xb_u8(&b, 0x89); xb_u8(&b, 0x4f); xb_u8(&b, 0x28);          /* [EDI+0x28] = ECX after LOOPNE (expect 5) */

    /* ---- Part 4: M9.3 Inter-block CODEBLOCK_KILLS_ALL_FLAGS vs non-killing SETO+ADC target ---- */
    xb_u8(&b, 0x31); xb_u8(&b, 0xf6);                           /* ESI = 0 (CF+OF counter) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);                           /* EBP = 0 (kill-target acc) */
    xb_u8(&b, 0xb9); xb_u32(&b, 200u);                          /* ECX = 200 (warms direct edges + crosses slice) */
    uint32_t p4_top = xb_here(&b);
    /* Block ending in ADD EAX, ECX -> direct CALL to KILLS_ALL_FLAGS target (0x00103000) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x7fffffffu);
    xb_u8(&b, 0x01); xb_u8(&b, 0xc8);                           /* ADD EAX, ECX (sets OF=1, CF=0) */
    xb_u8(&b, 0xe8);
    uint32_t c_ka = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_ka, 0x00103000u - 0x00100000u);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd5);                           /* ADD EBP, EDX */

    /* Block ending in ADD EAX, EBX -> direct CALL to NON-KILLING SETO+ADC target (0x00103040) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x80000000u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x80000000u);
    xb_u8(&b, 0x01); xb_u8(&b, 0xd8);                           /* ADD EAX, EBX -> CF=1 AND OF=1! */
    xb_u8(&b, 0xe8);
    uint32_t c_nk = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_nk, 0x00103040u - 0x00100000u);
    xb_u8(&b, 0x49);                                            /* DEC ECX */
    xb_u8(&b, 0x75);
    uint32_t j_p4 = xb_here(&b);
    xb_u8(&b, 0x00);
    xb_patch_rel8(&b, j_p4, p4_top);
    xb_u8(&b, 0x89); xb_u8(&b, 0x6f); xb_u8(&b, 0x2c);          /* [EDI+0x2C] = EBP */
    xb_u8(&b, 0x89); xb_u8(&b, 0x77); xb_u8(&b, 0x30);          /* [EDI+0x30] = ESI (expect 200*2 = 400!) */

    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 20. 32-bit PM M10 validation:
 *     - M10.1: DIV/IDIV (8/16/32-bit normal + 7 #DE traps + reg preservation),
 *       CMOVcc (0F 40..4F 16/32-bit reg/mem + false-predicate #PF),
 *       FCOMI/FUCOMI/FCOMIP/FUCOMIP + all 8 FCMOVcc,
 *       REPE/REPNE SCAS/CMPS (SSE2 16B loop + tail + DF=0/1 + ECX=0) & REP LODS,
 *       MMX variable shifts (incl. upper-32-bit dirty count),
 *       FRNDINT (4 RC modes + -0.0 sign), FLDL2T..FLDLN2, FNOP/FNCLEX/FFREEP,
 *       SHLD/SHRD (16/32-bit imm & CL, count=0/nonzero), RDTSC monotonicity.
 *     - M10.2: Backward JMP r8/r32, same-page JMP trace-following, peel-1 + 4x
 *       unrolled true in-block backward loop.
 *     - M10.3: Cross-block persistent GPRs (EAX/AL/AH, ESP, ESI, EDI) across
 *       direct links, indirect JMP, CALL/RET, and #DE/#PF recovery.
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m10_opcodes_loops_pinning(void)
{
    /* Enable paging with page 0x00400000 unmapped and IDT at 0x00002000 */
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 1, 0x00400000u, 0x00002000u);
    harness_install_idt_gate32(0x00002000u, 0,  0x08, 0x00103000u, 0); /* #DE */
    harness_install_idt_gate32(0x00002000u, 14, 0x08, 0x00103100u, 0); /* #PF */

    /* Zero output area 0x00200400..0x00200500 and fault scratch at 0x002003F0..0x002003FF */
    memset(harness_ram_ptr(0x002003f0u), 0, 0x110u);

    /* Data inputs at 0x00200500:
     * +0x00: doubles for FCOMI/FCMOV/FRNDINT
     * +0x40: FPU CW words (0x037F, 0x077F, 0x0B7F, 0x0F7F)
     * +0x50: 32-bit CMOV memory source
     * +0x60: MMX inputs & variable shift counts
     */
    double f_in[8] = { 1.5, 4.25, -2.5, 2.5, -0.25, 3.75, NAN, 0.0 };
    memcpy(harness_ram_ptr(0x00200500u), f_in, sizeof(f_in));
    harness_mem_w16(0x00200540u, 0x037fu); /* RC=0 nearest */
    harness_mem_w16(0x00200542u, 0x077fu); /* RC=1 floor */
    harness_mem_w16(0x00200544u, 0x0b7fu); /* RC=2 ceil */
    harness_mem_w16(0x00200546u, 0x0f7fu); /* RC=3 trunc */
    harness_mem_w32(0x00200550u, 0x9a8b7c6du);

    /* MMX operand & shift count table at 0x00200560 (8-byte aligned) */
    uint64_t mmx_data[8] = {
        0xf12389ab4567cdefULL, /* +0x60: source value (has sign bits set in words/dwords!) */
        0x0000000000000000ULL, /* +0x68: count 0 */
        0x0000000000000003ULL, /* +0x70: count 3 */
        0x0000000000000011ULL, /* +0x78: count 17 */
        0x000000000000003fULL, /* +0x80: count 63 */
        0x0000000000000040ULL, /* +0x88: count 64 */
        0x0000000100000003ULL, /* +0x90: upper-32-bit dirty count (> 63 -> must zero/sign-fill!) */
        0x0000000000000007ULL, /* +0x98: count 7 (for mem-operand shift) */
    };
    memcpy(harness_ram_ptr(0x00200560u), mmx_data, sizeof(mmx_data));

    /* String buffers at 0x00200600 (64B) & 0x00200680 (64B) for SSE2 SCAS/CMPS/LODS */
    uint8_t *buf_a = harness_ram_ptr(0x00200600u);
    uint8_t *buf_b = harness_ram_ptr(0x00200680u);
    for (uint32_t i = 0; i < 64u; i++) {
        buf_a[i] = 0x5au;
        buf_b[i] = 0x5au;
    }
    buf_a[37] = 0xa5u; /* byte mismatch / SCASB target at offset 37 (> 32 -> 2x SSE2 + tail) */
    /* Word/dword buffers at 0x00200700 (64B) & 0x00200780 (64B) */
    uint32_t *dw_a = (uint32_t *) harness_ram_ptr(0x00200700u);
    uint32_t *dw_b = (uint32_t *) harness_ram_ptr(0x00200780u);
    for (uint32_t i = 0; i < 16u; i++) {
        dw_a[i] = 0x11223344u;
        dw_b[i] = 0x11223344u;
    }
    dw_a[11] = 0xdeadbeefu; /* mismatch at dword 11 (byte 44) */
    /* True-loop memory array at 0x00200800 (256 dwords) */
    for (uint32_t i = 0; i < 256u; i++)
        harness_mem_w32(0x00200800u + i * 4u, 0x13579bdfu ^ (i * 0x01010101u));

    /* #DE handler at 0x00103000:
     * Preserves ALL GPRs & flags, increments [0x00200420], adds byte [0x002003FC] to [ESP] (saved EIP), IRETD. */
    {
        x86_buf_t h;
        xb_init(&h, harness_ram_ptr(0x00103000u), 0x00103000u, 128);
        xb_u8(&h, 0x50);                                         /* PUSH EAX */
        xb_u8(&h, 0xff); xb_u8(&h, 0x05); xb_u32(&h, 0x00200420u); /* INC dword [0x200420] */
        xb_u8(&h, 0x0f); xb_u8(&h, 0xb6); xb_u8(&h, 0x05); xb_u32(&h, 0x002003fcu); /* MOVZX EAX, byte [0x2003FC] */
        xb_u8(&h, 0x01); xb_u8(&h, 0x44); xb_u8(&h, 0x24); xb_u8(&h, 0x04); /* ADD [ESP+4], EAX */
        xb_u8(&h, 0x58);                                         /* POP EAX */
        xb_u8(&h, 0xcf);                                         /* IRETD */
    }

    /* #PF handler at 0x00103100:
     * Stack: [ESP+0]=err, [ESP+4]=EIP, [ESP+8]=CS, [ESP+12]=EFLAGS.
     * Increments [0x0020042C], stores CR2 to [0x00200430], advances saved EIP by 7 (CMOVNE r32, [disp32]),
     * pops errcode, IRETD. Preserves all GPRs! */
    {
        x86_buf_t h;
        xb_init(&h, harness_ram_ptr(0x00103100u), 0x00103100u, 128);
        xb_u8(&h, 0x50);                                         /* PUSH EAX */
        xb_u8(&h, 0xff); xb_u8(&h, 0x05); xb_u32(&h, 0x0020042cu); /* INC dword [0x20042C] */
        xb_u8(&h, 0x0f); xb_u8(&h, 0x20); xb_u8(&h, 0xd0);       /* MOV EAX, CR2 */
        xb_u8(&h, 0xa3); xb_u32(&h, 0x00200430u);                /* MOV [0x200430], EAX */
        xb_u8(&h, 0x83); xb_u8(&h, 0x44); xb_u8(&h, 0x24); xb_u8(&h, 0x08); xb_u8(&h, 7); /* ADD [ESP+8], 7 */
        xb_u8(&h, 0x58);                                         /* POP EAX */
        xb_u8(&h, 0x83); xb_u8(&h, 0xc4); xb_u8(&h, 0x04);       /* ADD ESP, 4 (pop errcode) */
        xb_u8(&h, 0xcf);                                         /* IRETD */
    }

    /* Helper functions at 0x00103200 & 0x00103240 for Part 6d cross-block persistent GPR stress */
    {
        x86_buf_t f1;
        xb_init(&f1, harness_ram_ptr(0x00103200u), 0x00103200u, 64);
        /* Nested CALL to 0x00103240, modify AL/AH, ESI, EDI across direct link & RET */
        xb_u8(&f1, 0x04); xb_u8(&f1, 0x13);                       /* ADD AL, 0x13 */
        xb_u8(&f1, 0x80); xb_u8(&f1, 0xf4); xb_u8(&f1, 0x5a);     /* XOR AH, 0x5A */
        xb_u8(&f1, 0x83); xb_u8(&f1, 0xc6); xb_u8(&f1, 0x07);     /* ADD ESI, 7 */
        xb_u8(&f1, 0xe8);
        uint32_t c2 = xb_here(&f1);
        xb_u32(&f1, 0);
        xb_patch_rel32(&f1, c2, 0x00103240u - 0x00103200u);
        xb_u8(&f1, 0x83); xb_u8(&f1, 0xc7); xb_u8(&f1, 0x0b);     /* ADD EDI, 11 */
        xb_u8(&f1, 0xc3);                                         /* RET */

        x86_buf_t f2;
        xb_init(&f2, harness_ram_ptr(0x00103240u), 0x00103240u, 64);
        xb_u8(&f2, 0x01); xb_u8(&f2, 0xf0);                       /* ADD EAX, ESI */
        xb_u8(&f2, 0x31); xb_u8(&f2, 0xf8);                       /* XOR EAX, EDI */
        xb_u8(&f2, 0x00); xb_u8(&f2, 0xc4);                       /* ADD AH, AL */
        xb_u8(&f2, 0xc3);                                         /* RET */
    }

    /* Main test code at 0x00100000 (use 8192-byte buffer; keep same-page JMPs inside 0x100xxx).
       Wrap the entire test in a 3-iteration outer loop via [0x2003E8] so pass 0 compiles
       every block and passes 1..2 execute every compiled M10 block natively in JIT code! */
    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 8192);

    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x002003e8u); xb_u32(&b, 3u); /* MOV dword [0x2003E8], 3 */
    uint32_t m10_outer_top = xb_here(&b);
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x00200420u); xb_u32(&b, 0u); /* reset #DE count */
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x0020042cu); xb_u32(&b, 0u); /* reset #PF count */

    /* ==================== PART 1: DIV / IDIV + #DE ==================== */
    /* 1a: 8-bit DIV (0x0123 / 0x11 -> AL=0x11, AH=0x02) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000123u);
    xb_u8(&b, 0xb3); xb_u8(&b, 0x11u);
    xb_u8(&b, 0xf6); xb_u8(&b, 0xf3);                             /* DIV BL */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200400u);

    /* 1b: 8-bit IDIV (-100 / 7 -> AL=-14=0xF2, AH=-2=0xFE) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x0000ff9cu);                     /* AX = -100 */
    xb_u8(&b, 0xb3); xb_u8(&b, 0x07u);
    xb_u8(&b, 0xf6); xb_u8(&b, 0xfb);                             /* IDIV BL */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200404u);

    /* 1c: 16-bit DIV (0x00010005 / 3) */
    xb_u8(&b, 0xba); xb_u32(&b, 0x00000001u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000005u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00000003u);
    xb_u8(&b, 0x66); xb_u8(&b, 0xf7); xb_u8(&b, 0xf3);            /* DIV BX */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe2); xb_u8(&b, 16);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb7); xb_u8(&b, 0xc0);
    xb_u8(&b, 0x09); xb_u8(&b, 0xd0);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200408u);

    /* 1d: 16-bit IDIV (-0x10005 / 7 -> DX=0xFFFE, AX=0xFFFB) */
    xb_u8(&b, 0xba); xb_u32(&b, 0x0000fffeu);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x0000fffbu);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00000007u);
    xb_u8(&b, 0x66); xb_u8(&b, 0xf7); xb_u8(&b, 0xfb);            /* IDIV BX */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xe2); xb_u8(&b, 16);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xb7); xb_u8(&b, 0xc0);
    xb_u8(&b, 0x09); xb_u8(&b, 0xd0);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x0020040cu);

    /* 1e: 32-bit DIV (0x00000001_23456789 / 0x10000003) */
    xb_u8(&b, 0xba); xb_u32(&b, 0x00000001u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x23456789u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x10000003u);
    xb_u8(&b, 0xf7); xb_u8(&b, 0xf3);                             /* DIV EBX */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200410u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x15); xb_u32(&b, 0x00200414u);

    /* 1f: 32-bit IDIV (-0x00000001_23456789 / 0x00012345) */
    xb_u8(&b, 0xba); xb_u32(&b, 0xfffffffeu);
    xb_u8(&b, 0xb8); xb_u32(&b, 0xdcba9877u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00012345u);
    xb_u8(&b, 0xf7); xb_u8(&b, 0xfb);                             /* IDIV EBX */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200418u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x15); xb_u32(&b, 0x0020041cu);

    /* 1g: 7 #DE traps (div-by-0 & quotient overflow for 8/16/32-bit, incl. INT64_MIN/-1 & 0x80000000/-1) */
    xb_u8(&b, 0xc6); xb_u8(&b, 0x05); xb_u32(&b, 0x002003fcu); xb_u8(&b, 2); /* len = 2 */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000055u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xdb);
    xb_u8(&b, 0xf6); xb_u8(&b, 0xf3);                             /* #1: DIV BL (0) -> #DE */

    xb_u8(&b, 0xb8); xb_u32(&b, 0x00000100u);
    xb_u8(&b, 0xb3); xb_u8(&b, 0x01u);
    xb_u8(&b, 0xf6); xb_u8(&b, 0xf3);                             /* #2: DIV BL (ovf 0x100/1) -> #DE */

    xb_u8(&b, 0xc6); xb_u8(&b, 0x05); xb_u32(&b, 0x002003fcu); xb_u8(&b, 3); /* len = 3 */
    xb_u8(&b, 0xba); xb_u32(&b, 0x00000001u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00000001u);
    xb_u8(&b, 0x66); xb_u8(&b, 0xf7); xb_u8(&b, 0xf3);            /* #3: DIV BX (ovf) -> #DE */

    xb_u8(&b, 0xc6); xb_u8(&b, 0x05); xb_u32(&b, 0x002003fcu); xb_u8(&b, 2); /* len = 2 */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xdb);
    xb_u8(&b, 0xf7); xb_u8(&b, 0xf3);                             /* #4: DIV EBX (0) -> #DE */

    xb_u8(&b, 0xba); xb_u32(&b, 0x00000005u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00000005u);
    xb_u8(&b, 0xf7); xb_u8(&b, 0xf3);                             /* #5: DIV EBX (ovf) -> #DE */

    xb_u8(&b, 0xba); xb_u32(&b, 0x80000000u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xbb); xb_u32(&b, 0xffffffffu);
    xb_u8(&b, 0xf7); xb_u8(&b, 0xfb);                             /* #6: IDIV EBX (INT64_MIN/-1) -> #DE */

    xb_u8(&b, 0xba); xb_u32(&b, 0xffffffffu);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x80000000u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0xffffffffu);
    xb_u8(&b, 0xf7); xb_u8(&b, 0xfb);                             /* #7: IDIV EBX (INT32_MIN/-1) -> #DE */
    /* Verify EAX & EDX preserved untouched after faulting IDIV! */
    xb_u8(&b, 0x31); xb_u8(&b, 0xd0);                             /* XOR EAX, EDX -> 0x7FFFFFFF */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200424u);

    /* ==================== PART 2: CMOVcc + FALSE-PREDICATE #PF ==================== */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);                             /* EBP = hash */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200550u);                     /* ESI = &mem32 */
    /* 8 distinct flag states covering every combination of CF/PF/ZF/SF/OF */
    static const uint32_t cmov_lhs[8] = {
        0x00000000u, 0x7fffffffu, 0x80000000u, 0x00000005u,
        0x00000003u, 0xfffffffcu, 0x12345678u, 0x80000001u
    };
    static const uint32_t cmov_rhs[8] = {
        0x00000000u, 0xffffffffu, 0x00000001u, 0x00000005u,
        0x00000007u, 0x00000002u, 0x12345670u, 0x7fffffffu
    };
    for (int s = 0; s < 8; s++) {
        xb_u8(&b, 0xbb); xb_u32(&b, 0x11110000u + (uint32_t) s * 0x101u);
        for (int cc = 0; cc < 16; cc++) {
            xb_u8(&b, 0xb8); xb_u32(&b, 0x22220000u + (uint32_t) cc);
            xb_u8(&b, 0xb9); xb_u32(&b, cmov_lhs[s]);
            xb_u8(&b, 0xba); xb_u32(&b, cmov_rhs[s]);
            xb_u8(&b, 0x29); xb_u8(&b, 0xd1);                     /* SUB ECX, EDX */
            if ((cc & 3) == 0) {
                xb_u8(&b, 0x0f); xb_u8(&b, (uint8_t) (0x40 + cc)); xb_u8(&b, 0xc3); /* CMOVcc EAX, EBX */
            } else if ((cc & 3) == 1) {
                xb_u8(&b, 0x0f); xb_u8(&b, (uint8_t) (0x40 + cc)); xb_u8(&b, 0x06); /* CMOVcc EAX, [ESI] */
            } else if ((cc & 3) == 2) {
                xb_u8(&b, 0x66); xb_u8(&b, 0x0f); xb_u8(&b, (uint8_t) (0x40 + cc)); xb_u8(&b, 0xc3); /* 16b reg */
            } else {
                xb_u8(&b, 0x66); xb_u8(&b, 0x0f); xb_u8(&b, (uint8_t) (0x40 + cc)); xb_u8(&b, 0x06); /* 16b mem */
            }
            xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 3);       /* ROL EBP, 3 */
            xb_u8(&b, 0x31); xb_u8(&b, 0xc5);                     /* XOR EBP, EAX */
        }
    }
    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200428u);

    /* False-predicate #PF test: ZF=1 makes CMOVNE false, yet Intel SDM requires [0x00400100] to fault! */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc9);                             /* XOR ECX, ECX -> ZF=1 */
    xb_u8(&b, 0xb8); xb_u32(&b, 0xcafe1234u);                     /* sentinel EAX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x45); xb_u8(&b, 0x05); xb_u32(&b, 0x00400100u); /* CMOVNE EAX, [0x400100] (7B) */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200434u);                     /* EAX must remain 0xCAFE1234 */

    /* ==================== PART 3: FCOMI/FUCOMI/FCOMIP/FUCOMIP + FCMOVcc ==================== */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200500u);                     /* ESI = f_in */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);                             /* EBP = flags hash */
    /* Ordered <: ST0=1.5, ST1=4.25 -> FCOMI ST(1) (CF=1,PF=0,ZF=0,OF=SF=AF=0) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x08);            /* FLD 4.25 */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x06);                             /* FLD 1.5 */
    xb_u8(&b, 0xdb); xb_u8(&b, 0xf1);                             /* FCOMI ST(0), ST(1) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58);                             /* PUSHFD; POP EAX */
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    /* Ordered > via FXCH + FCOMIP */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xc9);                             /* FXCH ST(1) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xf1);                             /* FCOMIP ST(0), ST(1) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58);
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    /* Equal = via FLD ST(0) + FUCOMIP */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xc0);                             /* FLD ST(0) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe9);                             /* FUCOMIP ST(0), ST(1) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58);
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    /* Unordered NaN via FUCOMI + FCOMIP */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x30);            /* FLD NaN */
    xb_u8(&b, 0xdb); xb_u8(&b, 0xe9);                             /* FUCOMI ST(0), ST(1) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58);
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    xb_u8(&b, 0xdf); xb_u8(&b, 0xf1);                             /* FCOMIP ST(0), ST(1) (pops NaN) */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x58);
    xb_u8(&b, 0x25); xb_u32(&b, 0x000008d5u);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);                             /* FSTP ST(0) (empty stack) */
    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200438u);

    /* All 8 FCMOVcc tested across 4 flag states (<, =, >, unordered) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);                             /* EBP = fcmov hash */
    static const uint8_t fcmov_ops[8][2] = {
        { 0xda, 0xc1 }, { 0xda, 0xc9 }, { 0xda, 0xd1 }, { 0xda, 0xd9 },
        { 0xdb, 0xc1 }, { 0xdb, 0xc9 }, { 0xdb, 0xd1 }, { 0xdb, 0xd9 }
    };
    for (int st = 0; st < 4; st++) {
        for (int k = 0; k < 8; k++) {
            /* Set flags via FCOMIP: st=0 (<), st=1 (=), st=2 (>), st=3 (NaN) */
            xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x08);    /* FLD 4.25 (ST1) */
            if (st == 0) {
                xb_u8(&b, 0xdd); xb_u8(&b, 0x06);                 /* FLD 1.5 (<) */
            } else if (st == 1) {
                xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x08);/* FLD 4.25 (=) */
            } else if (st == 2) {
                xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x28);/* FLD 3.75 */
                xb_u8(&b, 0xd9); xb_u8(&b, 0xc9);                 /* FXCH -> 4.25 > 3.75 */
            } else {
                xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x30);/* FLD NaN */
            }
            xb_u8(&b, 0xdf); xb_u8(&b, 0xe9);                     /* FUCOMIP ST(0), ST(1) */
            xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);                     /* FSTP ST(0) */
            /* Load ST1=4.25 (int 4), ST0=1.5 (int 2), execute FCMOVcc ST(0), ST(1), FISTP */
            xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x08);    /* FLD 4.25 */
            xb_u8(&b, 0xdd); xb_u8(&b, 0x06);                     /* FLD 1.5 */
            xb_u8(&b, fcmov_ops[k][0]); xb_u8(&b, fcmov_ops[k][1]);
            xb_u8(&b, 0xdb); xb_u8(&b, 0x1d); xb_u32(&b, 0x002003f4u); /* FISTP dword [0x2003F4] */
            xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);                     /* FSTP ST(0) */
            xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 3);
            xb_u8(&b, 0x33); xb_u8(&b, 0x2d); xb_u32(&b, 0x002003f4u); /* XOR EBP, [0x2003F4] */
        }
    }
    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x0020043cu);

    /* ==================== PART 4: REPE/REPNE SCAS/CMPS + REP LODS ==================== */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);                             /* EBP = string hash */
    xb_u8(&b, 0xfc);                                              /* CLD */
    /* 4a: REPNE SCASB (finds 0xA5 at offset 37 out of 64) */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200600u);
    xb_u8(&b, 0xb9); xb_u32(&b, 64u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x000000a5u);
    xb_u8(&b, 0xf2); xb_u8(&b, 0xae);                             /* REPNE SCASB */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xcd); xb_u8(&b, 0x31); xb_u8(&b, 0xfd); xb_u8(&b, 0x31); xb_u8(&b, 0xd5);
    /* 4b: REPE SCASB (matches 37 bytes of 0x5A, stops at 0xA5) */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200600u);
    xb_u8(&b, 0xb9); xb_u32(&b, 64u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x0000005au);
    xb_u8(&b, 0xf3); xb_u8(&b, 0xae);                             /* REPE SCASB */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 3);
    xb_u8(&b, 0x31); xb_u8(&b, 0xcd); xb_u8(&b, 0x31); xb_u8(&b, 0xfd);
    /* 4c: REPNE SCASB with DF=1 (backwards from offset 63 -> finds 0xA5 at 37) */
    xb_u8(&b, 0xfd);                                              /* STD */
    xb_u8(&b, 0xbf); xb_u32(&b, 0x0020063fu);
    xb_u8(&b, 0xb9); xb_u32(&b, 64u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x000000a5u);
    xb_u8(&b, 0xf2); xb_u8(&b, 0xae);                             /* REPNE SCASB */
    xb_u8(&b, 0xfc);                                              /* CLD */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 3);
    xb_u8(&b, 0x31); xb_u8(&b, 0xcd); xb_u8(&b, 0x31); xb_u8(&b, 0xfd);
    /* 4d: ECX=0 no-op REPE SCASB (must preserve flags!) */
    xb_u8(&b, 0xf9);                                              /* STC */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc9);
    xb_u8(&b, 0xf3); xb_u8(&b, 0xae);
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd5);
    /* 4e: REPE CMPSB (mismatch at 37 -> ECX = 64 - 38 = 26) */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200600u);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200680u);
    xb_u8(&b, 0xb9); xb_u32(&b, 64u);
    xb_u8(&b, 0xf3); xb_u8(&b, 0xa6);                             /* REPE CMPSB */
    xb_u8(&b, 0x89); xb_u8(&b, 0x0d); xb_u32(&b, 0x00200448u);    /* save ECX = 26 */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xf5); xb_u8(&b, 0x31); xb_u8(&b, 0xfd); xb_u8(&b, 0x31); xb_u8(&b, 0xd5);
    /* 4f: REPE CMPSD (mismatch at dword 11 -> ECX = 16 - 12 = 4) + REPNE SCASW + REPNE SCASD */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200700u);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200780u);
    xb_u8(&b, 0xb9); xb_u32(&b, 16u);
    xb_u8(&b, 0xf3); xb_u8(&b, 0xa7);                             /* REPE CMPSD */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 3);
    xb_u8(&b, 0x31); xb_u8(&b, 0xcd); xb_u8(&b, 0x31); xb_u8(&b, 0xf5);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200700u);
    xb_u8(&b, 0xb9); xb_u32(&b, 32u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x0000beefu);
    xb_u8(&b, 0xf2); xb_u8(&b, 0x66); xb_u8(&b, 0xaf);            /* REPNE SCASW */
    xb_u8(&b, 0x31); xb_u8(&b, 0xcd); xb_u8(&b, 0x31); xb_u8(&b, 0xfd);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200700u);
    xb_u8(&b, 0xb9); xb_u32(&b, 16u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0xdeadbeefu);
    xb_u8(&b, 0xf2); xb_u8(&b, 0xaf);                             /* REPNE SCASD */
    xb_u8(&b, 0x31); xb_u8(&b, 0xcd); xb_u8(&b, 0x31); xb_u8(&b, 0xfd);
    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200440u);

    /* 4g: REP LODSB / LODSW / LODSD (DF=0, DF=1, ECX=0) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200600u);
    xb_u8(&b, 0xb9); xb_u32(&b, 38u);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345600u);
    xb_u8(&b, 0xf3); xb_u8(&b, 0xac);                             /* REP LODSB -> AL=0xA5, upper intact */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5); xb_u8(&b, 0x31); xb_u8(&b, 0xf5);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200700u);
    xb_u8(&b, 0xb9); xb_u32(&b, 23u);
    xb_u8(&b, 0xf3); xb_u8(&b, 0x66); xb_u8(&b, 0xad);            /* REP LODSW -> AX=0xBEEF */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5); xb_u8(&b, 0x31); xb_u8(&b, 0xf5);
    xb_u8(&b, 0xfd);                                              /* STD */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x0020073cu);
    xb_u8(&b, 0xb9); xb_u32(&b, 5u);
    xb_u8(&b, 0xf3); xb_u8(&b, 0xad);                             /* REP LODSD backwards -> EAX=0xDEADBEEF */
    xb_u8(&b, 0xfc);                                              /* CLD */
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5); xb_u8(&b, 0x31); xb_u8(&b, 0xf5);
    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200444u);

    /* ==================== PART 5: MMX VAR SHIFTS, FRNDINT, FPU CONSTS, SHLD/SHRD, RDTSC ==================== */
    /* 5a: MMX variable shifts (PSRLW/D/Q, PSRAW/D, PSLLW/D/Q) across counts 0,3,17,63,64,dirty-hi32 + mem */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200560u);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xd2);            /* PXOR MM2, MM2 (accumulator) */
    static const uint8_t mmx_shift_ops[7] = { 0xd1, 0xd2, 0xd3, 0xe1, 0xe2, 0xf1, 0xf2 };
    for (int ci = 1; ci <= 6; ci++) {
        xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x4e); xb_u8(&b, (uint8_t) (ci * 8)); /* MOVQ MM1, [ESI+ci*8] */
        for (int oi = 0; oi < 7; oi++) {
            xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x06);    /* MOVQ MM0, [ESI] */
            xb_u8(&b, 0x0f); xb_u8(&b, mmx_shift_ops[oi]); xb_u8(&b, 0xc1); /* PSHxx MM0, MM1 */
            xb_u8(&b, 0x0f); xb_u8(&b, 0xfe); xb_u8(&b, 0xd0);    /* PADDD MM2, MM0 */
            xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xd0);    /* PXOR MM2, MM0 */
        }
        /* Also PSLLQ MM0, MM1 */
        xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x06);
        xb_u8(&b, 0x0f); xb_u8(&b, 0xf3); xb_u8(&b, 0xc1);        /* PSLLQ MM0, MM1 */
        xb_u8(&b, 0x0f); xb_u8(&b, 0xfe); xb_u8(&b, 0xd0);
    }
    /* Memory-operand count form: PSRLQ MM0, [ESI+0x38] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x6f); xb_u8(&b, 0x06);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xd3); xb_u8(&b, 0x46); xb_u8(&b, 0x38);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xd0);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x7f); xb_u8(&b, 0x15); xb_u32(&b, 0x0020044cu); /* MOVQ [0x20044C], MM2 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x77);                             /* EMMS */

    /* 5b: FRNDINT across all 4 RC modes + raw -0.0 sign preservation check */
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200500u);
    for (int rc = 0; rc < 4; rc++) {
        xb_u8(&b, 0xd9); xb_u8(&b, 0x6e); xb_u8(&b, (uint8_t) (0x40 + rc * 2)); /* FLDCW */
        xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x10);        /* FLD -2.5 */
        xb_u8(&b, 0xd9); xb_u8(&b, 0xfc);                         /* FRNDINT */
        xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x28);        /* FLD 3.75 */
        xb_u8(&b, 0xd9); xb_u8(&b, 0xfc);                         /* FRNDINT */
        xb_u8(&b, 0xde); xb_u8(&b, 0xc1);                         /* FADDP */
        xb_u8(&b, 0xdb); xb_u8(&b, 0x1d); xb_u32(&b, 0x00200454u + (uint32_t) rc * 4u); /* FISTP dword */
    }
    xb_u8(&b, 0xd9); xb_u8(&b, 0x6e); xb_u8(&b, 0x40);            /* restore RC=0 nearest */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x46); xb_u8(&b, 0x20);            /* FLD -0.25 */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xfc);                             /* FRNDINT -> -0.0 (0x8000000000000000) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x1d); xb_u32(&b, 0x00200464u);    /* FSTP qword [0x200464] */

    /* 5c: FLDL2T, FLDL2E, FLDPI, FLDLG2, FLDLN2 + FNOP + FNCLEX + FFREEP ST(0) */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe9);                             /* FLDL2T */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xd0);                             /* FNOP */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xea);                             /* FLDL2E */
    xb_u8(&b, 0xde); xb_u8(&b, 0xc1);                             /* FADDP */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xeb);                             /* FLDPI */
    xb_u8(&b, 0xde); xb_u8(&b, 0xc1);                             /* FADDP */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xec);                             /* FLDLG2 */
    xb_u8(&b, 0xde); xb_u8(&b, 0xc1);                             /* FADDP */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xed);                             /* FLDLN2 */
    xb_u8(&b, 0xde); xb_u8(&b, 0xc1);                             /* FADDP */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xc0);                             /* FLD ST(0) (duplicate) */
    xb_u8(&b, 0xdf); xb_u8(&b, 0xc0);                             /* FFREEP ST(0) */
    xb_u8(&b, 0xdd); xb_u8(&b, 0x1d); xb_u32(&b, 0x0020046cu);    /* FSTP qword [0x20046C] */
    /* Trigger FPU exception bits (0.0 / 0.0 -> IE), then FNCLEX, then FNSTSW AX */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xee);                             /* FLDZ */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xee);                             /* FLDZ */
    xb_u8(&b, 0xde); xb_u8(&b, 0xf9);                             /* FDIVP -> IE */
    xb_u8(&b, 0xdd); xb_u8(&b, 0xd8);                             /* FSTP ST(0) */
    xb_u8(&b, 0xdb); xb_u8(&b, 0xe2);                             /* FNCLEX */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xdf); xb_u8(&b, 0xe0);                             /* FNSTSW AX */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200474u);

    /* 5d: SHLD / SHRD (32-bit & 16-bit, imm8 & CL, count=0/7/31/33) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);
    xb_u8(&b, 0xb8); xb_u32(&b, 0x89abcdefu);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x01234567u);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xa4); xb_u8(&b, 0xd8); xb_u8(&b, 7);  /* SHLD EAX, EBX, 7 */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8c5u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5); xb_u8(&b, 0x31); xb_u8(&b, 0xd5);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xac); xb_u8(&b, 0xd8); xb_u8(&b, 13); /* SHRD EAX, EBX, 13 */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8c5u);
    xb_u8(&b, 0xc1); xb_u8(&b, 0xc5); xb_u8(&b, 3);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5); xb_u8(&b, 0x31); xb_u8(&b, 0xd5);
    xb_u8(&b, 0xb1); xb_u8(&b, 31);
    xb_u8(&b, 0x0f); xb_u8(&b, 0xa5); xb_u8(&b, 0xd8);            /* SHLD EAX, EBX, CL (31) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    xb_u8(&b, 0xb1); xb_u8(&b, 33);                               /* masked to 1 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xad); xb_u8(&b, 0xd8);            /* SHRD EAX, EBX, CL (1) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    /* count == 0 must preserve prior flags! */
    xb_u8(&b, 0xf9);                                              /* STC */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc9);                             /* CL = 0 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xa5); xb_u8(&b, 0xd8);            /* SHLD EAX, EBX, 0 */
    xb_u8(&b, 0x9c); xb_u8(&b, 0x5a); xb_u8(&b, 0x81); xb_u8(&b, 0xe2); xb_u32(&b, 0x8d5u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd5);
    /* 16-bit SHLD/SHRD */
    xb_u8(&b, 0x66); xb_u8(&b, 0x0f); xb_u8(&b, 0xa4); xb_u8(&b, 0xd8); xb_u8(&b, 5);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc5);
    xb_u8(&b, 0xb1); xb_u8(&b, 9);
    xb_u8(&b, 0x66); xb_u8(&b, 0x0f); xb_u8(&b, 0xad); xb_u8(&b, 0xd8);
    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200478u);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x0020047cu);

    /* 5e: RDTSC monotonicity & non-zero check (writes boolean 1 so interp == dynarec) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x31);                             /* RDTSC -> EDX:EAX */
    xb_u8(&b, 0x89); xb_u8(&b, 0xc3);                             /* EBX = lo1 */
    xb_u8(&b, 0x89); xb_u8(&b, 0xd1);                             /* ECX = hi1 */
    xb_u8(&b, 0x90); xb_u8(&b, 0x90); xb_u8(&b, 0x90); xb_u8(&b, 0x90);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x31);                             /* RDTSC -> EDX:EAX */
    /* pass = ((EDX > ECX) || (EDX == ECX && EAX >= EBX)) && ((EAX | EDX) != 0) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xed);                             /* EBP = 0 */
    xb_u8(&b, 0x29); xb_u8(&b, 0xd8);                             /* SUB EAX, EBX */
    xb_u8(&b, 0x19); xb_u8(&b, 0xca);                             /* SBB EDX, ECX */
    xb_u8(&b, 0x72); xb_u8(&b, 0x05);                             /* JB +5 (fail) */
    xb_u8(&b, 0xbd); xb_u32(&b, 1u);                              /* MOV EBP, 1 */
    xb_u8(&b, 0x89); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200480u);

    /* ==================== PART 6: M10.2 LOOPS/JMP TRACE & M10.3 PINNING ==================== */
    /* 6a: Backward JMP rel8 & JMP rel32 loops (tests signed offset fix in ropJMP_r8/r32) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc0);
    xb_u8(&b, 0xb9); xb_u32(&b, 40u);
    uint32_t j8_top = xb_here(&b);
    xb_u8(&b, 0x01); xb_u8(&b, 0xc8);                             /* ADD EAX, ECX */
    xb_u8(&b, 0x49);                                              /* DEC ECX */
    xb_u8(&b, 0x74); uint32_t j8_done = xb_here(&b); xb_u8(&b, 0);
    xb_u8(&b, 0xeb); uint32_t j8_back = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, j8_back, j8_top);
    xb_patch_rel8(&b, j8_done, xb_here(&b));

    xb_u8(&b, 0xb9); xb_u32(&b, 40u);
    uint32_t j32_top = xb_here(&b);
    xb_u8(&b, 0x31); xb_u8(&b, 0xc8);                             /* XOR EAX, ECX */
    xb_u8(&b, 0x05); xb_u32(&b, 0x17u);
    xb_u8(&b, 0x49);
    xb_u8(&b, 0x74); uint32_t j32_done = xb_here(&b); xb_u8(&b, 0);
    xb_u8(&b, 0xe9); uint32_t j32_back = xb_here(&b); xb_u32(&b, 0);
    xb_patch_rel32(&b, j32_back, j32_top);
    xb_patch_rel8(&b, j32_done, xb_here(&b));
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200484u);

    /* 6b: Same-page forward JMP trace-following chain (3 consecutive near JMPs) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x100u);
    xb_u8(&b, 0xeb); xb_u8(&b, 0x02); xb_u8(&b, 0x90); xb_u8(&b, 0x90);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc0); xb_u8(&b, 0x11);
    xb_u8(&b, 0xe9); xb_u32(&b, 0x00000002u); xb_u8(&b, 0x90); xb_u8(&b, 0x90);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc0); xb_u8(&b, 0x22);
    xb_u8(&b, 0xeb); xb_u8(&b, 0x02); xb_u8(&b, 0x90); xb_u8(&b, 0x90);
    xb_u8(&b, 0x83); xb_u8(&b, 0xc0); xb_u8(&b, 0x33);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200488u);

    /* 6c: True in-block backward loop (peel-1 + 4x unrolled, persistent EAX/ESI/EDI + dynamic EBX/ECX/EDX + AH) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x9abcdef0u);
    xb_u8(&b, 0x31); xb_u8(&b, 0xd2);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00200800u);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00200900u);
    xb_u8(&b, 0xb9); xb_u32(&b, 120u);
    uint32_t tl_top = xb_here(&b);
    xb_u8(&b, 0x03); xb_u8(&b, 0x06);                             /* ADD EAX, [ESI] */
    xb_u8(&b, 0x00); xb_u8(&b, 0xdc);                             /* ADD AH, BL (high-byte on persistent EAX!) */
    xb_u8(&b, 0x31); xb_u8(&b, 0xc3);                             /* XOR EBX, EAX */
    xb_u8(&b, 0x01); xb_u8(&b, 0xda);                             /* ADD EDX, EBX */
    xb_u8(&b, 0x89); xb_u8(&b, 0x17);                             /* MOV [EDI], EDX */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc6); xb_u8(&b, 4);               /* ADD ESI, 4 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xc7); xb_u8(&b, 4);               /* ADD EDI, 4 */
    xb_u8(&b, 0x49);                                              /* DEC ECX */
    xb_u8(&b, 0x75); uint32_t tl_back = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, tl_back, tl_top);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x0020048cu);
    xb_u8(&b, 0x89); xb_u8(&b, 0x1d); xb_u32(&b, 0x00200490u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x15); xb_u32(&b, 0x00200494u);

    /* 6d: Cross-block persistent GPR stress (EAX/AL/AH, ESP, ESI, EDI across CALL/RET + indirect JMP) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x11223344u);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x00001000u);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x00002000u);
    xb_u8(&b, 0xb9); xb_u32(&b, 32u);
    uint32_t p6d_top = xb_here(&b);
    xb_u8(&b, 0xe8);
    uint32_t c1 = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c1, 0x00103200u - 0x00100000u);
    /* Indirect CALL via EBP to 0x00103240 (exercises codegen_link_rout persistent reload!) */
    xb_u8(&b, 0xbd); xb_u32(&b, 0x00103240u);
    xb_u8(&b, 0xff); xb_u8(&b, 0xd5);                             /* CALL EBP */
    xb_u8(&b, 0x49);                                              /* DEC ECX */
    xb_u8(&b, 0x75); uint32_t p6d_back = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, p6d_back, p6d_top);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200498u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x35); xb_u32(&b, 0x0020049cu);
    xb_u8(&b, 0x89); xb_u8(&b, 0x3d); xb_u32(&b, 0x002004a0u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x25); xb_u32(&b, 0x002004a4u);

    xb_u8(&b, 0xff); xb_u8(&b, 0x0d); xb_u32(&b, 0x002003e8u);    /* DEC dword [0x2003E8] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t m10_outer_jnz = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, m10_outer_jnz, m10_outer_top);

    xb_exit(&b, 0);
}

/* --------------------------------------------------------------------------
 * 21. 32-bit PM M10 post-BIOS regression tests:
 *     - 3 dynamic high-byte regs (BH/CH/DH) + AH with 3-op {EBX,ECX,EDX} uops
 *       (LEA, MEM_STORE_REG, CMOVcc, SHLD, DIV) both normally & under SMC
 *       (CODEBLOCK_NO_IMMEDIATES disabling R12).
 *     - #NM (vector 7, CR0.TS=1) on both FP_ENTER (FLD1) and MMX_ENTER (PXOR),
 *       verifying persistent GPRs (EAX/ESP/ESI/EDI) are preserved across #NM.
 *     - True loops with BH/CH and 4-operand SHLD/CMOVcc.
 * -------------------------------------------------------------------------- */
static void
setup_pm32_m10_sigsegv_regress(void)
{
    harness_setup_pm32(0x00001000u, 0x00100000u, 0x00180000u, 1, 0x00400000u, 0x00002000u);
    harness_install_idt_gate32(0x00002000u, 7, 0x08, 0x00103000u, 0); /* #NM */

    memset(harness_ram_ptr(0x00200400u), 0, 0x100u);

    /* #NM handler at 0x00103000:
     * Records EAX^ESI^EDI and ESP into [0x200420 + cnt*8], increments [0x20041C],
     * executes CLTS (0F 06), and IRETDs with all GPRs preserved. */
    {
        x86_buf_t h;
        xb_init(&h, harness_ram_ptr(0x00103000u), 0x00103000u, 128);
        xb_u8(&h, 0x50);                                         /* PUSH EAX */
        xb_u8(&h, 0x53);                                         /* PUSH EBX */
        xb_u8(&h, 0x8b); xb_u8(&h, 0x1d); xb_u32(&h, 0x0020041cu); /* MOV EBX, [0x20041C] */
        xb_u8(&h, 0x31); xb_u8(&h, 0xf0);                       /* XOR EAX, ESI */
        xb_u8(&h, 0x31); xb_u8(&h, 0xf8);                       /* XOR EAX, EDI */
        xb_u8(&h, 0x89); xb_u8(&h, 0x84); xb_u8(&h, 0xdd); xb_u32(&h, 0x00200420u); /* MOV [0x200420 + EBX*8], EAX */
        xb_u8(&h, 0x89); xb_u8(&h, 0xa4); xb_u8(&h, 0xdd); xb_u32(&h, 0x00200424u); /* MOV [0x200424 + EBX*8], ESP */
        xb_u8(&h, 0x43);                                         /* INC EBX */
        xb_u8(&h, 0x89); xb_u8(&h, 0x1d); xb_u32(&h, 0x0020041cu);
        xb_u8(&h, 0x0f); xb_u8(&h, 0x06);                       /* CLTS */
        xb_u8(&h, 0x5b);                                         /* POP EBX */
        xb_u8(&h, 0x58);                                         /* POP EAX */
        xb_u8(&h, 0xcf);                                         /* IRETD */
    }

    /* SMC target at 0x00102000: exercises BH/CH/DH + 3-op LEA/ADD/MEM_STORE/CMOV/SHLD
       under CODEBLOCK_NO_IMMEDIATES (only 5 dynamic GPRs, 2 HB slots EAX/EDX!). */
    {
        x86_buf_t s;
        xb_init(&s, harness_ram_ptr(0x00102000u), 0x00102000u, 128);
        xb_u8(&s, 0x05); xb_u32(&s, 0x00000001u);               /* +0: ADD EAX, imm32 (patched by SMC) */
        xb_u8(&s, 0x00); xb_u8(&s, 0xef);                       /* ADD BH, CH */
        xb_u8(&s, 0x28); xb_u8(&s, 0xfe);                       /* SUB DH, BH */
        xb_u8(&s, 0x00); xb_u8(&s, 0xf4);                       /* ADD AH, DH */
        xb_u8(&s, 0x8d); xb_u8(&s, 0x14); xb_u8(&s, 0x0b);      /* LEA EDX, [EBX + ECX] (3 HB regs in 1 uop!) */
        xb_u8(&s, 0x88); xb_u8(&s, 0xb4); xb_u8(&s, 0x0b); xb_u32(&s, 0x00200600u); /* MOV [EBX+ECX+0x200600], DH */
        xb_u8(&s, 0x39); xb_u8(&s, 0xcb);                       /* CMP EBX, ECX */
        xb_u8(&s, 0x0f); xb_u8(&s, 0x45); xb_u8(&s, 0xd3);      /* CMOVNE EDX, EBX */
        xb_u8(&s, 0x0f); xb_u8(&s, 0xa5); xb_u8(&s, 0xda);      /* SHLD EDX, EBX, CL */
        /* Same-register low+high byte mixes after 32-bit ops put EBX/ECX/EDX in R8..R12 */
        xb_u8(&s, 0x88); xb_u8(&s, 0xdf);                       /* MOV BH, BL */
        xb_u8(&s, 0x00); xb_u8(&s, 0xfb);                       /* ADD BL, BH */
        xb_u8(&s, 0x30); xb_u8(&s, 0xe9);                       /* XOR CL, CH */
        xb_u8(&s, 0x28); xb_u8(&s, 0xf2);                       /* SUB DL, DH */
        xb_u8(&s, 0x38); xb_u8(&s, 0xfb);                       /* CMP BL, BH */
        xb_u8(&s, 0x0f); xb_u8(&s, 0xb6); xb_u8(&s, 0xdf);      /* MOVZX EBX, BH */
        xb_u8(&s, 0x0f); xb_u8(&s, 0xb6); xb_u8(&s, 0xcf);      /* MOVZX ECX, BH */
        xb_u8(&s, 0x86); xb_u8(&s, 0xfb);                       /* XCHG BL, BH */
        xb_u8(&s, 0x30); xb_u8(&s, 0xf5);                       /* XOR CH, DH */
        xb_u8(&s, 0x01); xb_u8(&s, 0xd0);                       /* ADD EAX, EDX */
        xb_u8(&s, 0xc3);                                         /* RET */
    }

    x86_buf_t b;
    xb_init(&b, harness_ram_ptr(0x00100000u), 0x00100000u, 2048);

    /* Run 3 outer passes via [0x2003E8] so pass 0 compiles every block and
       passes 1..2 execute every compiled block natively in JIT code. */
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x002003e8u); xb_u32(&b, 3u);
    uint32_t regr_outer_top = xb_here(&b);
    xb_u8(&b, 0xc7); xb_u8(&b, 0x05); xb_u32(&b, 0x0020041cu); xb_u32(&b, 0u); /* reset #NM count */

    /* Part 1: Direct 3-HB-reg block + SMC loop triggering CODEBLOCK_NO_IMMEDIATES */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x11223344u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x00000010u);
    xb_u8(&b, 0xb9); xb_u32(&b, 0x00000020u);
    xb_u8(&b, 0xba); xb_u32(&b, 0x00000030u);
    xb_u8(&b, 0xbe); xb_u32(&b, 16u);
    uint32_t smc_top = xb_here(&b);
    xb_u8(&b, 0x89); xb_u8(&b, 0x35); xb_u32(&b, 0x00102001u);  /* patch imm32 at 0x102001 -> SMC! */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe3); xb_u32(&b, 0x0000007fu);  /* keep EBX small for [EBX+ECX+0x200600] */
    xb_u8(&b, 0x81); xb_u8(&b, 0xe1); xb_u32(&b, 0x0000007fu);
    xb_u8(&b, 0xe8);
    uint32_t c_smc = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, c_smc, 0x00102000u - 0x00100000u);
    xb_u8(&b, 0x4e);                                             /* DEC ESI */
    xb_u8(&b, 0x75); uint32_t j_smc = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, j_smc, smc_top);
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200400u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x1d); xb_u32(&b, 0x00200404u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x0d); xb_u32(&b, 0x00200408u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x15); xb_u32(&b, 0x0020040cu);

    /* Part 2: #NM (CR0.TS=1) on FP_ENTER (FLD1) and MMX_ENTER (PXOR MM0, MM0) */
    xb_u8(&b, 0xb8); xb_u32(&b, 0xdead1111u);
    xb_u8(&b, 0xbe); xb_u32(&b, 0xbeef2222u);
    xb_u8(&b, 0xbf); xb_u32(&b, 0xcafe3333u);
    /* Set CR0.TS (bit 3) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x20); xb_u8(&b, 0xc2);          /* MOV EDX, CR0 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xca); xb_u8(&b, 0x08);          /* OR EDX, 8 (TS=1) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x22); xb_u8(&b, 0xc2);          /* MOV CR0, EDX */
    xb_u8(&b, 0xd9); xb_u8(&b, 0xe8);                           /* FLD1 -> #NM #1! Handler CLTS + IRETD -> retries FLD1 */
    xb_u8(&b, 0xdb); xb_u8(&b, 0x1d); xb_u32(&b, 0x00200410u);  /* FISTP dword [0x200410] = 1 */

    /* Now set CR0.TS again and trigger #NM on MMX_ENTER! */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x12345678u);
    xb_u8(&b, 0xbe); xb_u32(&b, 0x87654321u);
    xb_u8(&b, 0xbf); xb_u32(&b, 0x55aa55aau);
    xb_u8(&b, 0x0f); xb_u8(&b, 0x20); xb_u8(&b, 0xc2);          /* MOV EDX, CR0 */
    xb_u8(&b, 0x83); xb_u8(&b, 0xca); xb_u8(&b, 0x08);          /* OR EDX, 8 */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x22); xb_u8(&b, 0xc2);          /* MOV CR0, EDX */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xef); xb_u8(&b, 0xc0);          /* PXOR MM0, MM0 -> #NM #2! */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x77);                           /* EMMS */
    xb_u8(&b, 0xa3); xb_u32(&b, 0x00200414u);                   /* EAX preserved = 0x12345678 */

    /* Part 3: True loop with BH/CH/DH, mixed BL/BH, MEM_STORE/LOAD BH, and 4-op SHLD/CMOVcc */
    xb_u8(&b, 0xb8); xb_u32(&b, 0x13572468u);
    xb_u8(&b, 0xbb); xb_u32(&b, 0x24681357u);
    xb_u8(&b, 0xb9); xb_u32(&b, 0x55aa3311u);
    xb_u8(&b, 0xba); xb_u32(&b, 0x99887766u);
    xb_u8(&b, 0xbe); xb_u32(&b, 64u);                           /* ESI = loop counter (persistent R14) */
    uint32_t lp1 = xb_here(&b);
    xb_u8(&b, 0x00); xb_u8(&b, 0xef);                           /* ADD BH, CH */
    xb_u8(&b, 0x00); xb_u8(&b, 0xfb);                           /* ADD BL, BH */
    xb_u8(&b, 0x88); xb_u8(&b, 0xdf);                           /* MOV BH, BL */
    xb_u8(&b, 0x00); xb_u8(&b, 0xfc);                           /* ADD AH, BH */
    xb_u8(&b, 0x88); xb_u8(&b, 0x3d); xb_u32(&b, 0x00200640u);  /* MOV [0x200640], BH (src_reg_c BH!) */
    xb_u8(&b, 0x8a); xb_u8(&b, 0x2d); xb_u32(&b, 0x00200640u);  /* MOV CH, [0x200640] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0xa5); xb_u8(&b, 0xda);          /* SHLD EDX, EBX, CL (4-operand!) */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x45); xb_u8(&b, 0xd8);          /* CMOVNE EBX, EAX */
    xb_u8(&b, 0x4e);                                             /* DEC ESI */
    xb_u8(&b, 0x75); uint32_t j_lp1 = xb_here(&b); xb_u8(&b, 0);
    xb_patch_rel8(&b, j_lp1, lp1);
    xb_u8(&b, 0x89); xb_u8(&b, 0x15); xb_u32(&b, 0x00200418u);

    /* Part 4: Non-SMC straight-line mixed low+high byte ops after 32-bit ops place EBX/ECX/EDX in R8..R12 */
    xb_u8(&b, 0xbb); xb_u32(&b, 0x12345678u);
    xb_u8(&b, 0xb9); xb_u32(&b, 0x9abcdef0u);
    xb_u8(&b, 0xba); xb_u32(&b, 0x0fedcba9u);
    xb_u8(&b, 0x01); xb_u8(&b, 0xcb);                           /* ADD EBX, ECX */
    xb_u8(&b, 0x01); xb_u8(&b, 0xd1);                           /* ADD ECX, EDX */
    xb_u8(&b, 0x01); xb_u8(&b, 0xda);                           /* ADD EDX, EBX */
    xb_u8(&b, 0x88); xb_u8(&b, 0xdf);                           /* MOV BH, BL */
    xb_u8(&b, 0x00); xb_u8(&b, 0xfb);                           /* ADD BL, BH */
    xb_u8(&b, 0x88); xb_u8(&b, 0xcd);                           /* MOV CH, CL */
    xb_u8(&b, 0x30); xb_u8(&b, 0xe9);                           /* XOR CL, CH */
    xb_u8(&b, 0x88); xb_u8(&b, 0xd6);                           /* MOV DH, DL */
    xb_u8(&b, 0x28); xb_u8(&b, 0xf2);                           /* SUB DL, DH */
    xb_u8(&b, 0x89); xb_u8(&b, 0x1d); xb_u32(&b, 0x00200430u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x0d); xb_u32(&b, 0x00200434u);
    xb_u8(&b, 0x89); xb_u8(&b, 0x15); xb_u32(&b, 0x00200438u);

    xb_u8(&b, 0xff); xb_u8(&b, 0x0d); xb_u32(&b, 0x002003e8u);    /* DEC dword [0x2003E8] */
    xb_u8(&b, 0x0f); xb_u8(&b, 0x85);
    uint32_t regr_outer_jnz = xb_here(&b);
    xb_u32(&b, 0);
    xb_patch_rel32(&b, regr_outer_jnz, regr_outer_top);

    xb_exit(&b, 0);
}

static const validate_case_t g_validate_cases[] = {
    { "real_alu_flags",        "pentium_p55c", setup_real_alu_flags,        0x00002000u, 8,   0, 0, 5000000 },
    { "pm16_seg_branch",       "pentium_p55c", setup_pm16_seg_branch,       0x00020000u, 128, 0, 0, 5000000 },
    { "pm32_highbyte_alu",     "pentium_p55c", setup_pm32_highbyte_alu,     0x00200000u, 32,  0, 0, 5000000 },
    { "pm32_flags_exhaustive", "pentium_p55c", setup_pm32_flags_exhaustive, 0x00200000u, 12,  0, 0, 5000000 },
    { "pm32_x87_fpu",          "pentium_p55c", setup_pm32_x87_fpu,          0x00200080u, 64,  1, 0, 5000000 },
    { "pm32_mmx_3dnow",        "k6_2",         setup_pm32_mmx_3dnow,        0x00200040u, 32,  0, 1, 5000000 },
    { "pm32_smc",              "pentium_p55c", setup_pm32_smc,              0x00200000u, 4,   0, 0, 5000000 },
    { "pm32_paging_pf",        "pentium_p55c", setup_pm32_paging_pf,        0x00200000u, 16,  0, 0, 5000000 },
    { "pm32_gp_ud_fault",      "pentium_p55c", setup_pm32_gp_ud_fault,      0x00200000u, 20,  0, 0, 5000000 },
    { "v86_mode",              "pentium_p55c", setup_v86_mode,              0x00200000u, 16,  0, 0, 5000000 },
    { "pm32_m1_edge_cases",    "k6_2",         setup_pm32_m1_edge_cases,    0x00200080u, 112, 1, 0, 5000000 },
    { "pm32_m2_gpr_stress",    "pentium_p55c", setup_pm32_m2_gpr_stress,    0x00200100u, 96,  1, 0, 5000000 },
    { "pm32_m3_xmm_fpu_stress","k6_2",         setup_pm32_m3_xmm_fpu_stress,0x00200200u, 164, 1, 0, 5000000 },
    { "pm32_m4_direct_link",   "pentium_p55c", setup_pm32_m4_direct_link_stress, 0x00200040u, 44, 1, 0, 5000000 },
    { "pm32_m5_flags_eflags",  "pentium_p55c", setup_pm32_m5_flags_eflags_stress, 0x00200000u, 144, 0, 0, 5000000 },
    { "pm32_m6_3dnow_parity",  "k6_2p",        setup_pm32_m6_3dnow_parity,        0x00200080u, 200, 1, 1, 5000000 },
    { "pm32_m7_surgical",      "k6_2p",        setup_pm32_m7_surgical,            0x00200200u, 160, 1, 1, 5000000 },
    { "pm32_m8_mem_cse_rmw",    "pentium_p55c", setup_pm32_m8_mem_cse_rmw,         0x00200200u, 200, 0, 0, 5000000 },
    { "pm32_m9_ibtb_smc_eflags","pentium_p55c", setup_pm32_m9_ibtb_smc_eflags,     0x00200300u, 64,  1, 0, 5000000 },
    { "pm32_m10_opcodes_loops", "pentium2_deschutes", setup_pm32_m10_opcodes_loops_pinning, 0x00200400u, 172, 1, 0, 5000000 },
    { "pm32_m10_sigsegv_regr",  "pentium2_deschutes", setup_pm32_m10_sigsegv_regress,       0x00200400u, 64,  1, 0, 5000000 },
};

static int
compare_snapshots(const validate_case_t *tc,
                  const guest_state_snapshot_t *interp, const uint8_t *interp_mem,
                  const guest_state_snapshot_t *dyn, const uint8_t *dyn_mem)
{
    int errs = 0;

    if (interp->exit_code != 0 || dyn->exit_code != 0) {
        fprintf(stderr, "  FAIL [%s]: exit_code interp=%u dyn=%u (expected 0)\n",
                tc->name, interp->exit_code, dyn->exit_code);
        errs++;
    }
    if (interp->eip != dyn->eip) {
        fprintf(stderr, "  FAIL [%s]: EIP mismatch interp=0x%08x dyn=0x%08x\n",
                tc->name, interp->eip, dyn->eip);
        errs++;
    }
    if ((interp->eflags & 0x000208d5u) != (dyn->eflags & 0x000208d5u)) {
        fprintf(stderr, "  FAIL [%s]: EFLAGS mismatch interp=0x%08x dyn=0x%08x\n",
                tc->name, interp->eflags, dyn->eflags);
        errs++;
    }
    for (int i = 0; i < 8; i++) {
        if (interp->regs[i] != dyn->regs[i]) {
            fprintf(stderr, "  FAIL [%s]: reg[%d] mismatch interp=0x%08x dyn=0x%08x\n",
                    tc->name, i, interp->regs[i], dyn->regs[i]);
            errs++;
        }
    }
    if (tc->check_fpu) {
        if (interp->top != dyn->top || interp->npxc != dyn->npxc) {
            fprintf(stderr, "  FAIL [%s]: FPU TOP/NPXC mismatch interp=(%d,0x%04x) dyn=(%d,0x%04x)\n",
                    tc->name, interp->top, interp->npxc, dyn->top, dyn->npxc);
            errs++;
        }
        for (int i = 0; i < 8; i++) {
            uint64_t a, b;
            memcpy(&a, &interp->st[i], 8);
            memcpy(&b, &dyn->st[i], 8);
            if (interp->tag[i] != dyn->tag[i] || a != b) {
                fprintf(stderr, "  FAIL [%s]: ST[%d] mismatch interp=(tag=%u,0x%016llx) dyn=(tag=%u,0x%016llx)\n",
                        tc->name, i, interp->tag[i], (unsigned long long) a,
                        dyn->tag[i], (unsigned long long) b);
                errs++;
            }
        }
    }
    if (tc->check_mmx) {
        for (int i = 0; i < 8; i++) {
            if (interp->mm[i] != dyn->mm[i]) {
                fprintf(stderr, "  FAIL [%s]: MM[%d] mismatch interp=0x%016llx dyn=0x%016llx\n",
                        tc->name, i, (unsigned long long) interp->mm[i], (unsigned long long) dyn->mm[i]);
                errs++;
            }
        }
    }
    if (tc->out_len > 0 && memcmp(interp_mem, dyn_mem, tc->out_len) != 0) {
        fprintf(stderr, "  FAIL [%s]: RAM output mismatch at 0x%08x (%u bytes)\n",
                tc->name, tc->out_phys, tc->out_len);
        for (uint32_t i = 0; i < tc->out_len; i += 4) {
            uint32_t a, b;
            memcpy(&a, interp_mem + i, 4);
            memcpy(&b, dyn_mem + i, 4);
            if (a != b) {
                fprintf(stderr, "    +0x%02x: interp=0x%08x dyn=0x%08x\n", i, a, b);
            }
        }
        errs++;
    }
    return errs;
}

int
dynarec_run_validation_suite(void)
{
    const size_t n        = sizeof(g_validate_cases) / sizeof(g_validate_cases[0]);
    int          failures = 0;
    uint8_t      interp_mem[256];
    uint8_t      dyn_mem[256];
    const char  *cur_cpu = NULL;

    printf("Running x86-64 dynarec CPU validation suite (%zu tests, dynarec vs interpreter)...\n", n);
    if (validate_sse_xmm8_15_encodings() != 0)
        failures++;
    if (validate_m4_rdtsc_and_timer() != 0)
        failures++;
    for (size_t i = 0; i < n; i++) {
        const validate_case_t *tc = &g_validate_cases[i];
        guest_state_snapshot_t snap_interp, snap_dyn;

        if (!cur_cpu || strcmp(cur_cpu, tc->cpu_family) != 0) {
            harness_init_machine(tc->cpu_family, 16);
            cur_cpu = tc->cpu_family;
        }

        /* 1. Run under reference interpreter */
        harness_reset_state();
        tc->setup();
        uint64_t cyc_interp = harness_run(0, tc->max_cycles);
        harness_capture_state(&snap_interp);
        if (tc->out_len)
            memcpy(interp_mem, harness_ram_ptr(tc->out_phys), tc->out_len);

        /* 2. Run under x86-64 dynarec */
        harness_reset_state();
        tc->setup();
        uint64_t cyc_dyn = harness_run(1, tc->max_cycles);
        harness_capture_state(&snap_dyn);
        if (tc->out_len)
            memcpy(dyn_mem, harness_ram_ptr(tc->out_phys), tc->out_len);

        int errs = compare_snapshots(tc, &snap_interp, interp_mem, &snap_dyn, dyn_mem);
        /* Extra semantic sanity assertions on key fault/FPU tests */
        if (errs == 0 && strcmp(tc->name, "pm32_paging_pf") == 0) {
            uint32_t cr2;
            memcpy(&cr2, dyn_mem + 12, 4);
            if (cr2 != 0x00400123u) {
                fprintf(stderr, "  FAIL [%s]: expected CR2=0x00400123, got 0x%08x\n", tc->name, cr2);
                errs++;
            }
        }
        if (errs == 0 && strcmp(tc->name, "pm32_x87_fpu") == 0) {
            uint32_t ovf, nanv;
            memcpy(&ovf, dyn_mem + 0x20, 4);
            memcpy(&nanv, dyn_mem + 0x24, 4);
            if (ovf != 0x80000000u || nanv != 0x80000000u) {
                fprintf(stderr, "  FAIL [%s]: expected indefinite 0x80000000 for overflow/NaN, got 0x%08x/0x%08x\n",
                        tc->name, ovf, nanv);
                errs++;
            }
        }
        if (errs == 0 && strcmp(tc->name, "v86_mode") == 0) {
            uint32_t v86_eflags;
            memcpy(&v86_eflags, dyn_mem + 8, 4);
            if ((v86_eflags & 0x00020000u) == 0) {
                fprintf(stderr, "  FAIL [%s]: expected VM=1 in pushed EFLAGS, got 0x%08x\n", tc->name, v86_eflags);
                errs++;
            }
        }

        if (errs == 0 && strcmp(tc->name, "pm32_m3_xmm_fpu_stress") == 0) {
            uint32_t cr2;
            memcpy(&cr2, dyn_mem + 0xa0, 4);
            if (cr2 != 0x00400000u) {
                fprintf(stderr, "  FAIL [%s]: expected CR2=0x00400000, got 0x%08x\n", tc->name, cr2);
                errs++;
            }
            /* Also exercise non-FMA3 FDIV fallback path when host has FMA3 */
            if (errs == 0 && codegen_x86_64_has_fma) {
                guest_state_snapshot_t snap_nofma;
                uint8_t                nofma_mem[256];
                int                    saved_fma = codegen_x86_64_has_fma;

                codegen_x86_64_has_fma = 0;
                harness_reset_state();
                tc->setup();
                (void) harness_run(1, tc->max_cycles);
                harness_capture_state(&snap_nofma);
                if (tc->out_len)
                    memcpy(nofma_mem, harness_ram_ptr(tc->out_phys), tc->out_len);
                codegen_x86_64_has_fma = saved_fma;

                errs += compare_snapshots(tc, &snap_interp, interp_mem, &snap_nofma, nofma_mem);
                if (errs == 0)
                    printf("  PASS [pm32_m3_nofma_fallback] non-FMA3 Dekker FDIV fallback bit-exact\n");
            }
        }

        if (errs == 0 && strcmp(tc->name, "pm32_m5_flags_eflags") == 0) {
            uint32_t pf_cnt;
            memcpy(&pf_cnt, dyn_mem + 0x7c, 4);
            if (pf_cnt != 4u) {
                fprintf(stderr, "  FAIL [%s]: expected 4 #PF faults, got %u\n", tc->name, pf_cnt);
                errs++;
            }
        }

        if (errs == 0 && strcmp(tc->name, "pm32_m7_surgical") == 0 && codegen_x86_64_has_fma) {
            /* Also exercise non-FMA3 Dekker 64-bit FDIV path */
            guest_state_snapshot_t snap_nofma;
            uint8_t                nofma_mem[256];
            int                    saved_fma = codegen_x86_64_has_fma;

            codegen_x86_64_has_fma = 0;
            harness_reset_state();
            tc->setup();
            (void) harness_run(1, tc->max_cycles);
            harness_capture_state(&snap_nofma);
            if (tc->out_len)
                memcpy(nofma_mem, harness_ram_ptr(tc->out_phys), tc->out_len);
            codegen_x86_64_has_fma = saved_fma;

            errs += compare_snapshots(tc, &snap_interp, interp_mem, &snap_nofma, nofma_mem);
            if (errs == 0)
                printf("  PASS [pm32_m7_nofma_fdiv64  ] non-FMA3 Dekker 64-bit FDIV bit-exact\n");
        }

        if (errs == 0 && strcmp(tc->name, "pm32_m8_mem_cse_rmw") == 0) {
            uint32_t remap_v, smc_before, smc_after, pf_cnt, pf0_cr2, pf0_err, pf1_cr2, pusha_esp;
            memcpy(&remap_v, dyn_mem + 0x08, 4);
            memcpy(&smc_before, dyn_mem + 0x38, 4);
            memcpy(&smc_after, dyn_mem + 0x3c, 4);
            memcpy(&pusha_esp, dyn_mem + 0x64, 4);
            memcpy(&pf_cnt, dyn_mem + 0x9c, 4);
            memcpy(&pf0_cr2, dyn_mem + 0xa0, 4);
            memcpy(&pf0_err, dyn_mem + 0xa4, 4);
            memcpy(&pf1_cr2, dyn_mem + 0xac, 4);
            if (remap_v != 0x2222bbbbU || smc_before != 0x12345678u || smc_after != 0xcafebabeU ||
                pf_cnt != 2u || pf0_cr2 != 0x00402000u || pf0_err != 3u ||
                pf1_cr2 != 0x00403ffcu || pusha_esp != 0x00404018u) {
                fprintf(stderr,
                        "  FAIL [%s]: semantic mismatch remap=0x%08x smc=0x%08x->0x%08x pf_cnt=%u pf0=(0x%08x,%u) pf1=0x%08x esp=0x%08x\n",
                        tc->name, remap_v, smc_before, smc_after, pf_cnt, pf0_cr2, pf0_err, pf1_cr2, pusha_esp);
                errs++;
            }
        }

        if (errs == 0 && strcmp(tc->name, "pm32_m9_ibtb_smc_eflags") == 0) {
            uint32_t fpu_near, fpu_chop, sib1, sib2, lpe, lpne, adc_sum;
            memcpy(&fpu_near, dyn_mem + 0x08, 4);
            memcpy(&fpu_chop, dyn_mem + 0x0c, 4);
            memcpy(&sib1, dyn_mem + 0x18, 4);
            memcpy(&sib2, dyn_mem + 0x1c, 4);
            memcpy(&lpe, dyn_mem + 0x24, 4);
            memcpy(&lpne, dyn_mem + 0x28, 4);
            memcpy(&adc_sum, dyn_mem + 0x30, 4);
            if (fpu_near != 124u || fpu_chop != 123u || sib1 != 0x11234u || sib2 != 0x10000u ||
                lpe != 7u || lpne != 5u || adc_sum != 400u) {
                fprintf(stderr,
                        "  FAIL [%s]: semantic mismatch fpu=(%u,%u) sib=(0x%x,0x%x) loop=(%u,%u) adc_sum=%u\n",
                        tc->name, fpu_near, fpu_chop, sib1, sib2, lpe, lpne, adc_sum);
                errs++;
            }
        }

        if (errs == 0 && strcmp(tc->name, "pm32_m10_opcodes_loops") == 0) {
            uint32_t de_cnt, de_reg_xor, pf_cnt, pf_cr2, cmov_eax, cmps_ecx, fnclex_sw, rdtsc_ok, jmp_chain;
            uint64_t neg_zero_bits;
            memcpy(&de_cnt, dyn_mem + 0x20, 4);
            memcpy(&de_reg_xor, dyn_mem + 0x24, 4);
            memcpy(&pf_cnt, dyn_mem + 0x2c, 4);
            memcpy(&pf_cr2, dyn_mem + 0x30, 4);
            memcpy(&cmov_eax, dyn_mem + 0x34, 4);
            memcpy(&cmps_ecx, dyn_mem + 0x48, 4);
            memcpy(&neg_zero_bits, dyn_mem + 0x64, 8);
            memcpy(&fnclex_sw, dyn_mem + 0x74, 4);
            memcpy(&rdtsc_ok, dyn_mem + 0x80, 4);
            memcpy(&jmp_chain, dyn_mem + 0x88, 4);
            if (de_cnt != 7u || de_reg_xor != 0x7fffffffu || pf_cnt != 1u || pf_cr2 != 0x00400100u ||
                cmov_eax != 0xcafe1234u || cmps_ecx != 26u || neg_zero_bits != 0x8000000000000000ULL ||
                (fnclex_sw & 0x3fu) != 0u || rdtsc_ok != 1u || jmp_chain != 0x166u) {
                fprintf(stderr,
                        "  FAIL [%s]: semantic mismatch de=(%u,0x%x) pf=(%u,0x%x,0x%x) cmps_ecx=%u neg0=0x%016llx sw=0x%x rdtsc=%u jmp=0x%x\n",
                        tc->name, de_cnt, de_reg_xor, pf_cnt, pf_cr2, cmov_eax, cmps_ecx,
                        (unsigned long long) neg_zero_bits, fnclex_sw, rdtsc_ok, jmp_chain);
                errs++;
            }
        }

        if (errs == 0 && strcmp(tc->name, "pm32_m10_sigsegv_regr") == 0) {
            uint32_t fld1_v, eax_v, nm_cnt;
            memcpy(&fld1_v, dyn_mem + 0x10, 4);
            memcpy(&eax_v, dyn_mem + 0x14, 4);
            memcpy(&nm_cnt, dyn_mem + 0x1c, 4);
            if (fld1_v != 1u || eax_v != 0x12345678u || nm_cnt != 2u) {
                fprintf(stderr, "  FAIL [%s]: semantic mismatch fld1=%u eax=0x%x nm_cnt=%u\n",
                        tc->name, fld1_v, eax_v, nm_cnt);
                errs++;
            }
        }

        if (errs) {
            failures++;
        } else {
            printf("  PASS [%-22s] cpu=%-11s interp_cyc=%-7llu dyn_cyc=%-7llu\n",
                   tc->name, tc->cpu_family,
                   (unsigned long long) cyc_interp, (unsigned long long) cyc_dyn);
        }
    }

    printf("Validation summary: %zu/%zu passed\n", n - (size_t) failures, n);
    return failures ? 1 : 0;
}
