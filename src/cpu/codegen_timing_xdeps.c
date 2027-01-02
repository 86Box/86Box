/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Extended dependency tables for the recompiler timing models.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>

#include "codegen_timing_common.h"

/* The extended dependency tables. Laid out as opcode_deps and its siblings in
   codegen_timing_common.c, they add what those leave out: a bit per flag read
   and written, the registers of the string instructions, XLAT and POPA, the
   register operands of the 0F map, with WIDE_REG, WIDE_RM and BYTE_RM where the
   opcode's parity gives the wrong width, a table per member of the 0F 00, 0F 01
   and 0F BA groups, the x87 stack reads and pushes, and PACKUSWB's use of the
   MMX shifter.

   The K5 reads this set, and the Pentium its two opcode maps, the 0F BA group
   and the x87 tables. The opcode_deps tables are the ones the other models were
   tuned against; moving a model onto these moves its figures. A table the two
   sets would hold identically exists once, as opcode_deps_*, and
   codegen_timing_common.h maps its opcode_xdeps_* name onto it. */

/* A string operation reads and moves on its address registers */
#define STR_SI    (SRCDEP_ESI | DSTDEP_ESI | SRCDEP_DF)
#define STR_DI    (SRCDEP_EDI | DSTDEP_EDI | SRCDEP_DF)
/* POPA reads ESP, and writes every register but ESP from the stack */
#define POPA_DEPS (IMPL_ESP | DSTDEP_EAX | DSTDEP_ECX | DSTDEP_EDX | DSTDEP_EBX | DSTDEP_EBP | DSTDEP_ESI | DSTDEP_EDI)

uint64_t opcode_xdeps[256] = {
    // clang-format off
/*      ADD                                                    ADD                                                       ADD                                             ADD*/
/*00*/  SRCDEP_REG | MODRM | DSTDEP_FLAGS,                     SRCDEP_REG | MODRM | DSTDEP_FLAGS,                        SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS,
/*      ADD                                                    ADD                                                       PUSH ES                                         POP ES*/
        SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8 | DSTDEP_FLAGS,     SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632 | DSTDEP_FLAGS,     IMPL_ESP,                                       IMPL_ESP,
/*      OR                                                     OR                                                        OR                                              OR*/
        SRCDEP_REG | MODRM | DSTDEP_FLAGS,                     SRCDEP_REG | MODRM | DSTDEP_FLAGS,                        SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS,
/*      OR                                                     OR                                                        PUSH CS*/
        SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8 | DSTDEP_FLAGS,     SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632 | DSTDEP_FLAGS,     IMPL_ESP,                                       0,

/*      ADC -- the only ALU group that reads a flag as well as writing one*/
/*10*/  SRCDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS,                 SRCDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS,                    SRCDEP_REG | DSTDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS,
/*      ADC                                                            ADC                                                               PUSH SS                                                     POP SS*/
        SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8 | SRCDEP_CF | DSTDEP_FLAGS, SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632 | SRCDEP_CF | DSTDEP_FLAGS, IMPL_ESP,                                                   IMPL_ESP,
/*      SBB*/
        SRCDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS,                 SRCDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS,                    SRCDEP_REG | DSTDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | MODRM | SRCDEP_CF | DSTDEP_FLAGS,
/*      SBB                                                            SBB                                                               PUSH DS                                                     POP DS*/
        SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8 | SRCDEP_CF | DSTDEP_FLAGS, SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632 | SRCDEP_CF | DSTDEP_FLAGS, IMPL_ESP,                                                   IMPL_ESP,

/*      AND                                                    AND                                                       AND                                             AND*/
/*20*/  SRCDEP_REG | MODRM | DSTDEP_FLAGS,                     SRCDEP_REG | MODRM | DSTDEP_FLAGS,                        SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS,
/*      AND                                                    AND                                                                                                       DAA -- reads CF and AF*/
        SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8 | DSTDEP_FLAGS,     SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632 | DSTDEP_FLAGS,     0,                                              SRCDEP_EAX | DSTDEP_EAX | SRCDEP_CF | SRCDEP_AF | DSTDEP_FLAGS,
/*      SUB                                                    SUB                                                       SUB                                             SUB*/
        SRCDEP_REG | MODRM | DSTDEP_FLAGS,                     SRCDEP_REG | MODRM | DSTDEP_FLAGS,                        SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS,
/*      SUB                                                    SUB                                                                                                       DAS*/
        SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8 | DSTDEP_FLAGS,     SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632 | DSTDEP_FLAGS,     0,                                              SRCDEP_EAX | DSTDEP_EAX | SRCDEP_CF | SRCDEP_AF | DSTDEP_FLAGS,

/*      XOR                                                    XOR                                                       XOR                                             XOR*/
/*30*/  SRCDEP_REG | MODRM | DSTDEP_FLAGS,                     SRCDEP_REG | MODRM | DSTDEP_FLAGS,                        SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | MODRM | DSTDEP_FLAGS,
/*      XOR                                                    XOR                                                                                                       AAA -- reads AF*/
        SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8 | DSTDEP_FLAGS,     SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632 | DSTDEP_FLAGS,     0,                                              SRCDEP_EAX | DSTDEP_EAX | SRCDEP_AF | DSTDEP_FLAGS,
/*      CMP                                                    CMP                                                       CMP                                             CMP*/
        SRCDEP_REG | MODRM | DSTDEP_FLAGS,                     SRCDEP_REG | MODRM | DSTDEP_FLAGS,                        SRCDEP_REG | MODRM | DSTDEP_FLAGS,              SRCDEP_REG | MODRM | DSTDEP_FLAGS,
/*      CMP                                                    CMP                                                                                                       AAS*/
        SRCDEP_EAX | HAS_IMM8 | DSTDEP_FLAGS,                  SRCDEP_EAX | HAS_IMM1632 | DSTDEP_FLAGS,                  0,                                              SRCDEP_EAX | DSTDEP_EAX | SRCDEP_AF | DSTDEP_FLAGS,

/*      INC and DEC are the reason the carry has a bit of its own: they are the
        one ALU group that leaves it untouched, so an ADC after an INC still
        waits on whatever set the carry before it.
        INC EAX                                     INC ECX                                     INC EDX                                     INC EBX*/
/*40*/  SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS_NOCF, SRCDEP_ECX | DSTDEP_ECX | DSTDEP_FLAGS_NOCF, SRCDEP_EDX | DSTDEP_EDX | DSTDEP_FLAGS_NOCF, SRCDEP_EBX | DSTDEP_EBX | DSTDEP_FLAGS_NOCF,
/*      INC ESP                                     INC EBP                                     INC ESI                                     INC EDI*/
        SRCDEP_ESP | DSTDEP_ESP | DSTDEP_FLAGS_NOCF, SRCDEP_EBP | DSTDEP_EBP | DSTDEP_FLAGS_NOCF, SRCDEP_ESI | DSTDEP_ESI | DSTDEP_FLAGS_NOCF, SRCDEP_EDI | DSTDEP_EDI | DSTDEP_FLAGS_NOCF,
/*      DEC EAX                                     DEC ECX                                     DEC EDX                                     DEC EBX*/
        SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS_NOCF, SRCDEP_ECX | DSTDEP_ECX | DSTDEP_FLAGS_NOCF, SRCDEP_EDX | DSTDEP_EDX | DSTDEP_FLAGS_NOCF, SRCDEP_EBX | DSTDEP_EBX | DSTDEP_FLAGS_NOCF,
/*      DEC ESP                                     DEC EBP                                     DEC ESI                                     DEC EDI*/
        SRCDEP_ESP | DSTDEP_ESP | DSTDEP_FLAGS_NOCF, SRCDEP_EBP | DSTDEP_EBP | DSTDEP_FLAGS_NOCF, SRCDEP_ESI | DSTDEP_ESI | DSTDEP_FLAGS_NOCF, SRCDEP_EDI | DSTDEP_EDI | DSTDEP_FLAGS_NOCF,

/*      PUSH EAX               PUSH ECX               PUSH EDX               PUSH EBX*/
/*50*/  SRCDEP_EAX | IMPL_ESP, SRCDEP_ECX | IMPL_ESP, SRCDEP_EDX | IMPL_ESP, SRCDEP_EBX | IMPL_ESP,
/*      PUSH ESP               PUSH EBP               PUSH ESI               PUSH EDI*/
        SRCDEP_ESP | IMPL_ESP, SRCDEP_EBP | IMPL_ESP, SRCDEP_ESI | IMPL_ESP, SRCDEP_EDI | IMPL_ESP,
/*      POP EAX                POP ECX                POP EDX                POP EBX*/
        DSTDEP_EAX | IMPL_ESP, DSTDEP_ECX | IMPL_ESP, DSTDEP_EDX | IMPL_ESP, DSTDEP_EBX | IMPL_ESP,
/*      POP ESP                POP EBP                POP ESI                POP EDI*/
        DSTDEP_ESP | IMPL_ESP, DSTDEP_EBP | IMPL_ESP, DSTDEP_ESI | IMPL_ESP, DSTDEP_EDI | IMPL_ESP,

/*      PUSHA                   POPA                                       BOUND                 ARPL*/
/*60*/  IMPL_ESP,               POPA_DEPS,                                 0,                    DSTDEP_ZF,
        0,                      0,                                         0,                    0,
/*      PUSH imm                IMUL -- writes CF and OF, the rest undefined*/
        IMPL_ESP | HAS_IMM1632, DSTDEP_REG | MODRM | DSTDEP_CF | DSTDEP_OF, IMPL_ESP | HAS_IMM8, DSTDEP_REG | MODRM | DSTDEP_CF | DSTDEP_OF,
/*      INSB                    INSW                                       OUTSB                 OUTSW*/
        SRCDEP_EDX | STR_DI,    SRCDEP_EDX | STR_DI,                       SRCDEP_EDX | STR_SI,  SRCDEP_EDX | STR_SI,

/*      Jcc rel8*/
/*70*/  SRCDEP_CC_O,   SRCDEP_CC_O,   SRCDEP_CC_B,   SRCDEP_CC_B,
        SRCDEP_CC_E,   SRCDEP_CC_E,   SRCDEP_CC_BE,  SRCDEP_CC_BE,
        SRCDEP_CC_S,   SRCDEP_CC_S,   SRCDEP_CC_P,   SRCDEP_CC_P,
        SRCDEP_CC_L,   SRCDEP_CC_L,   SRCDEP_CC_LE,  SRCDEP_CC_LE,

/*80*/  0, 0, 0, 0,
/*      TEST                                TEST                                XCHG                                 XCHG*/
        SRCDEP_REG | MODRM | DSTDEP_FLAGS,  SRCDEP_REG | MODRM | DSTDEP_FLAGS,  SRCDEP_REG | DSTDEP_REG | MODRM,     SRCDEP_REG | DSTDEP_REG | MODRM,
/*      MOV                      MOV                      MOV                                  MOV*/
        SRCDEP_REG | MODRM,      SRCDEP_REG | MODRM,      DSTDEP_REG | MODRM,                  DSTDEP_REG | MODRM,
/*      MOV from seg             LEA                      MOV to seg                           POP*/
        MODRM,                   DSTDEP_REG | MODRM,      MODRM,                               IMPL_ESP | MODRM,

/*      NOP                                                XCHG                                                XCHG                                              XCHG*/
/*90*/  0,                                                 SRCDEP_EAX | DSTDEP_EAX | SRCDEP_ECX | DSTDEP_ECX, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EDX | DSTDEP_EDX, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EBX | DSTDEP_EBX,
/*      XCHG                                               XCHG                                                XCHG                                              XCHG*/
        SRCDEP_EAX | DSTDEP_EAX | SRCDEP_ESP | DSTDEP_ESP, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EBP | DSTDEP_EBP, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_ESI | DSTDEP_ESI, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EDI | DSTDEP_EDI,
/*      CBW                                                CWD                                                CALL far                                           WAIT*/
        SRCDEP_EAX | DSTDEP_EAX,                           SRCDEP_EAX | DSTDEP_EDX,                           0,                                                 0,
/*      PUSHF                                              POPF                                               SAHF and LAHF move the low byte of EFLAGS, so they
                                                                                                              carry every status flag but the overflow*/
        IMPL_ESP | SRCDEP_FLAGS | SRCDEP_DF,               IMPL_ESP | DSTDEP_FLAGS | DSTDEP_DF,               SRCDEP_EAX | (DSTDEP_FLAGS & ~DSTDEP_OF),          DSTDEP_EAX | (SRCDEP_FLAGS & ~SRCDEP_OF),

/*      MOV                      MOV                      MOV                      MOV*/
/*a0*/  DSTDEP_EAX,              DSTDEP_EAX,              SRCDEP_EAX,              SRCDEP_EAX,
/*      Every string operation reads the direction flag. That REP uses ECX is
        not said here: the entry does not know about the prefix.
        MOVSB                      MOVSW                      CMPSB                      CMPSW*/
        STR_SI | STR_DI,           STR_SI | STR_DI,           STR_SI | STR_DI | DSTDEP_FLAGS, STR_SI | STR_DI | DSTDEP_FLAGS,
/*      TEST                       TEST                       STOSB                      STOSW*/
        SRCDEP_EAX | DSTDEP_FLAGS, SRCDEP_EAX | DSTDEP_FLAGS, SRCDEP_EAX | STR_DI,       SRCDEP_EAX | STR_DI,
/*      LODSB                      LODSW                      SCASB                      SCASW*/
        DSTDEP_EAX | STR_SI,       DSTDEP_EAX | STR_SI,       SRCDEP_EAX | STR_DI | DSTDEP_FLAGS, SRCDEP_EAX | STR_DI | DSTDEP_FLAGS,

/*      MOV*/
/*b0*/  DSTDEP_EAX | HAS_IMM8,    DSTDEP_ECX | HAS_IMM8,    DSTDEP_EDX | HAS_IMM8,    DSTDEP_EBX | HAS_IMM8,
        DSTDEP_EAX | HAS_IMM8,    DSTDEP_ECX | HAS_IMM8,    DSTDEP_EDX | HAS_IMM8,    DSTDEP_EBX | HAS_IMM8,
        DSTDEP_EAX | HAS_IMM1632, DSTDEP_ECX | HAS_IMM1632, DSTDEP_EDX | HAS_IMM1632, DSTDEP_EBX | HAS_IMM1632,
        DSTDEP_ESP | HAS_IMM1632, DSTDEP_EBP | HAS_IMM1632, DSTDEP_ESI | HAS_IMM1632, DSTDEP_EDI | HAS_IMM1632,

/*                                                      RET imm                   RET*/
/*c0*/  0,                       0,                     SRCDEP_ESP | DSTDEP_ESP,  IMPL_ESP,
/*      LES                            LDS                    MOV                       MOV*/
        DSTDEP_REG | WIDE_REG | MODRM, DSTDEP_REG | MODRM,    MODRM | HAS_IMM8,         MODRM | HAS_IMM1632,
/*      ENTER                    LEAVE                  RETF                      RETF*/
        IMPL_ESP,                IMPL_ESP,              IMPL_ESP,                 IMPL_ESP,
/*      INT3                     INT                    INTO                      IRET*/
        0,                       0,                     SRCDEP_OF,                DSTDEP_FLAGS | DSTDEP_DF,

/*d0*/  0,                       0,                       0,                      0,
/*      AAM                                     AAD                                     SETALC                    XLAT*/
        SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS, SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS, DSTDEP_EAX | SRCDEP_CF,   SRCDEP_EAX | SRCDEP_EBX | DSTDEP_EAX,
        0,                       0,                       0,                      0,
        0,                       0,                       0,                      0,

/*      LOOPNE                                LOOPE                                 LOOP                     JCXZ*/
/*e0*/  SRCDEP_ECX | DSTDEP_ECX | SRCDEP_ZF,  SRCDEP_ECX | DSTDEP_ECX | SRCDEP_ZF,  SRCDEP_ECX | DSTDEP_ECX, SRCDEP_ECX,
/*      IN AL                    IN AX                    OUT_AL                   OUT_AX*/
        DSTDEP_EAX,              DSTDEP_EAX,              SRCDEP_EAX,              SRCDEP_EAX,
/*      CALL                     JMP                      JMP                      JMP*/
        IMPL_ESP,                0,                       0,                       0,
/*      IN AL                    IN AX                    OUT_AL                   OUT_AX*/
        SRCDEP_EDX | DSTDEP_EAX, SRCDEP_EDX | DSTDEP_EAX, SRCDEP_EDX | SRCDEP_EAX, SRCDEP_EDX | SRCDEP_EAX,

/*                                                        REPNE                    REPE*/
/*f0*/  0,                       0,                       0,                       0,
/*      HLT                      CMC*/
        0,                       SRCDEP_CF | DSTDEP_CF,   0,                       0,
/*      CLC                      STC                      CLI                      STI*/
        DSTDEP_CF,               DSTDEP_CF,               0,                       0,
/*      CLD                      STD                      INC/DEC r/m8*/
        DSTDEP_DF,               DSTDEP_DF,               MODRM | DSTDEP_FLAGS_NOCF, 0
    // clang-format on
};

/* The register form of the eight ALU groups. Four shapes, repeated eight
   times: op r/m,reg and op reg,r/m -- which differ only in which field is the
   destination -- and the two accumulator-with-immediate forms. Spelled out
   they no longer fit a row, and the repetition is the point. */
#define ALU_RM_R (SRCDEP_REG | SRCDEP_RM | DSTDEP_RM | MODRM)
#define ALU_R_RM (SRCDEP_REG | DSTDEP_REG | SRCDEP_RM | MODRM)
#define ALU_A_I8 (SRCDEP_EAX | DSTDEP_EAX | HAS_IMM8)
#define ALU_A_IZ (SRCDEP_EAX | DSTDEP_EAX | HAS_IMM1632)

uint64_t opcode_xdeps_mod3[256] = {
    // clang-format off
/*      ADD*/
/*00*/  ALU_RM_R | DSTDEP_FLAGS,                        ALU_RM_R | DSTDEP_FLAGS,                        ALU_R_RM | DSTDEP_FLAGS,  ALU_R_RM | DSTDEP_FLAGS,
/*      ADD                                             ADD                                             PUSH ES                   POP ES*/
        ALU_A_I8 | DSTDEP_FLAGS,                        ALU_A_IZ | DSTDEP_FLAGS,                        IMPL_ESP,                 IMPL_ESP,
/*      OR*/
        ALU_RM_R | DSTDEP_FLAGS,                        ALU_RM_R | DSTDEP_FLAGS,                        ALU_R_RM | DSTDEP_FLAGS,  ALU_R_RM | DSTDEP_FLAGS,
/*      OR                                              OR                                              PUSH CS*/
        ALU_A_I8 | DSTDEP_FLAGS,                        ALU_A_IZ | DSTDEP_FLAGS,                        IMPL_ESP,                 0,

/*      ADC -- the only ALU group that reads a flag as well as writing one*/
/*10*/  ALU_RM_R | SRCDEP_CF | DSTDEP_FLAGS,            ALU_RM_R | SRCDEP_CF | DSTDEP_FLAGS,            ALU_R_RM | SRCDEP_CF | DSTDEP_FLAGS, ALU_R_RM | SRCDEP_CF | DSTDEP_FLAGS,
/*      ADC                                             ADC                                             PUSH SS                   POP SS*/
        ALU_A_I8 | SRCDEP_CF | DSTDEP_FLAGS,            ALU_A_IZ | SRCDEP_CF | DSTDEP_FLAGS,            IMPL_ESP,                 IMPL_ESP,
/*      SBB*/
        ALU_RM_R | SRCDEP_CF | DSTDEP_FLAGS,            ALU_RM_R | SRCDEP_CF | DSTDEP_FLAGS,            ALU_R_RM | SRCDEP_CF | DSTDEP_FLAGS, ALU_R_RM | SRCDEP_CF | DSTDEP_FLAGS,
/*      SBB                                             SBB                                             PUSH DS                   POP DS*/
        ALU_A_I8 | SRCDEP_CF | DSTDEP_FLAGS,            ALU_A_IZ | SRCDEP_CF | DSTDEP_FLAGS,            IMPL_ESP,                 IMPL_ESP,

/*      AND*/
/*20*/  ALU_RM_R | DSTDEP_FLAGS,                        ALU_RM_R | DSTDEP_FLAGS,                        ALU_R_RM | DSTDEP_FLAGS,  ALU_R_RM | DSTDEP_FLAGS,
/*      AND                                             AND                                                                       DAA -- reads CF and AF*/
        ALU_A_I8 | DSTDEP_FLAGS,                        ALU_A_IZ | DSTDEP_FLAGS,                        0,                        SRCDEP_EAX | DSTDEP_EAX | SRCDEP_CF | SRCDEP_AF | DSTDEP_FLAGS,
/*      SUB*/
        ALU_RM_R | DSTDEP_FLAGS,                        ALU_RM_R | DSTDEP_FLAGS,                        ALU_R_RM | DSTDEP_FLAGS,  ALU_R_RM | DSTDEP_FLAGS,
/*      SUB                                             SUB                                                                       DAS*/
        ALU_A_I8 | DSTDEP_FLAGS,                        ALU_A_IZ | DSTDEP_FLAGS,                        0,                        SRCDEP_EAX | DSTDEP_EAX | SRCDEP_CF | SRCDEP_AF | DSTDEP_FLAGS,

/*      XOR*/
/*30*/  ALU_RM_R | DSTDEP_FLAGS,                        ALU_RM_R | DSTDEP_FLAGS,                        ALU_R_RM | DSTDEP_FLAGS,  ALU_R_RM | DSTDEP_FLAGS,
/*      XOR                                             XOR                                                                       AAA -- reads AF*/
        ALU_A_I8 | DSTDEP_FLAGS,                        ALU_A_IZ | DSTDEP_FLAGS,                        0,                        SRCDEP_EAX | DSTDEP_EAX | SRCDEP_AF | DSTDEP_FLAGS,
/*      CMP -- discards the result, so it writes flags and nothing else*/
        SRCDEP_REG | SRCDEP_RM | MODRM | DSTDEP_FLAGS,  SRCDEP_REG | SRCDEP_RM | MODRM | DSTDEP_FLAGS,  SRCDEP_REG | SRCDEP_RM | MODRM | DSTDEP_FLAGS, SRCDEP_REG | SRCDEP_RM | MODRM | DSTDEP_FLAGS,
/*      CMP                                             CMP                                                                       AAS*/
        SRCDEP_EAX | HAS_IMM8 | DSTDEP_FLAGS,           SRCDEP_EAX | HAS_IMM1632 | DSTDEP_FLAGS,        0,                        SRCDEP_EAX | DSTDEP_EAX | SRCDEP_AF | DSTDEP_FLAGS,

/*      INC and DEC are the reason the carry has a bit of its own: they are the
        one ALU group that leaves it untouched, so an ADC after an INC still
        waits on whatever set the carry before it.
        INC EAX                                     INC ECX                                     INC EDX                                     INC EBX*/
/*40*/  SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS_NOCF, SRCDEP_ECX | DSTDEP_ECX | DSTDEP_FLAGS_NOCF, SRCDEP_EDX | DSTDEP_EDX | DSTDEP_FLAGS_NOCF, SRCDEP_EBX | DSTDEP_EBX | DSTDEP_FLAGS_NOCF,
/*      INC ESP                                     INC EBP                                     INC ESI                                     INC EDI*/
        SRCDEP_ESP | DSTDEP_ESP | DSTDEP_FLAGS_NOCF, SRCDEP_EBP | DSTDEP_EBP | DSTDEP_FLAGS_NOCF, SRCDEP_ESI | DSTDEP_ESI | DSTDEP_FLAGS_NOCF, SRCDEP_EDI | DSTDEP_EDI | DSTDEP_FLAGS_NOCF,
/*      DEC EAX                                     DEC ECX                                     DEC EDX                                     DEC EBX*/
        SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS_NOCF, SRCDEP_ECX | DSTDEP_ECX | DSTDEP_FLAGS_NOCF, SRCDEP_EDX | DSTDEP_EDX | DSTDEP_FLAGS_NOCF, SRCDEP_EBX | DSTDEP_EBX | DSTDEP_FLAGS_NOCF,
/*      DEC ESP                                     DEC EBP                                     DEC ESI                                     DEC EDI*/
        SRCDEP_ESP | DSTDEP_ESP | DSTDEP_FLAGS_NOCF, SRCDEP_EBP | DSTDEP_EBP | DSTDEP_FLAGS_NOCF, SRCDEP_ESI | DSTDEP_ESI | DSTDEP_FLAGS_NOCF, SRCDEP_EDI | DSTDEP_EDI | DSTDEP_FLAGS_NOCF,

/*      PUSH EAX               PUSH ECX               PUSH EDX               PUSH EBX*/
/*50*/  SRCDEP_EAX | IMPL_ESP, SRCDEP_ECX | IMPL_ESP, SRCDEP_EDX | IMPL_ESP, SRCDEP_EBX | IMPL_ESP,
/*      PUSH ESP               PUSH EBP               PUSH ESI               PUSH EDI*/
        SRCDEP_ESP | IMPL_ESP, SRCDEP_EBP | IMPL_ESP, SRCDEP_ESI | IMPL_ESP, SRCDEP_EDI | IMPL_ESP,
/*      POP EAX                POP ECX                POP EDX                POP EBX*/
        DSTDEP_EAX | IMPL_ESP, DSTDEP_ECX | IMPL_ESP, DSTDEP_EDX | IMPL_ESP, DSTDEP_EBX | IMPL_ESP,
/*      POP ESP                POP EBP                POP ESI                POP EDI*/
        DSTDEP_ESP | IMPL_ESP, DSTDEP_EBP | IMPL_ESP, DSTDEP_ESI | IMPL_ESP, DSTDEP_EDI | IMPL_ESP,

/*      PUSHA                   POPA                                                    BOUND                 ARPL*/
/*60*/  IMPL_ESP,               POPA_DEPS,                                              0,                    DSTDEP_ZF,
        0,                      0,                                                      0,                    0,
/*      PUSH imm                IMUL -- writes CF and OF, the rest undefined*/
        IMPL_ESP | HAS_IMM1632, DSTDEP_REG | SRCDEP_RM | MODRM | DSTDEP_CF | DSTDEP_OF, IMPL_ESP | HAS_IMM8,  DSTDEP_REG | SRCDEP_RM | MODRM | DSTDEP_CF | DSTDEP_OF,
/*      INSB                    INSW                                                    OUTSB                 OUTSW*/
        SRCDEP_EDX | STR_DI,    SRCDEP_EDX | STR_DI,                                    SRCDEP_EDX | STR_SI,  SRCDEP_EDX | STR_SI,

/*      Jcc rel8*/
/*70*/  SRCDEP_CC_O,   SRCDEP_CC_O,   SRCDEP_CC_B,   SRCDEP_CC_B,
        SRCDEP_CC_E,   SRCDEP_CC_E,   SRCDEP_CC_BE,  SRCDEP_CC_BE,
        SRCDEP_CC_S,   SRCDEP_CC_S,   SRCDEP_CC_P,   SRCDEP_CC_P,
        SRCDEP_CC_L,   SRCDEP_CC_L,   SRCDEP_CC_LE,  SRCDEP_CC_LE,

/*80*/  0,                                             0,                                             0,                                                        0,
/*      TEST                                           TEST                                           XCHG                                                      XCHG*/
        SRCDEP_REG | SRCDEP_RM | MODRM | DSTDEP_FLAGS, SRCDEP_REG | SRCDEP_RM | MODRM | DSTDEP_FLAGS, SRCDEP_REG | DSTDEP_REG | SRCDEP_RM | DSTDEP_RM | MODRM,  SRCDEP_REG | DSTDEP_REG | SRCDEP_RM | DSTDEP_RM | MODRM,
/*      MOV                             MOV                             MOV                                                       MOV*/
        SRCDEP_REG | DSTDEP_RM | MODRM, SRCDEP_REG | DSTDEP_RM | MODRM, SRCDEP_RM | DSTDEP_REG | MODRM,                           SRCDEP_RM | DSTDEP_REG | MODRM,
/*      MOV from seg                    LEA                             MOV to seg                                                POP*/
        DSTDEP_RM | WIDE_RM | MODRM,    DSTDEP_REG | MODRM,             SRCDEP_RM | WIDE_RM | MODRM,                              IMPL_ESP | DSTDEP_RM | MODRM,

/*      NOP                                                XCHG                                                XCHG                                              XCHG*/
/*90*/  0,                                                 SRCDEP_EAX | DSTDEP_EAX | SRCDEP_ECX | DSTDEP_ECX, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EDX | DSTDEP_EDX, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EBX | DSTDEP_EBX,
/*      XCHG                                               XCHG                                                XCHG                                              XCHG*/
        SRCDEP_EAX | DSTDEP_EAX | SRCDEP_ESP | DSTDEP_ESP, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EBP | DSTDEP_EBP, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_ESI | DSTDEP_ESI, SRCDEP_EAX | DSTDEP_EAX | SRCDEP_EDI | DSTDEP_EDI,
/*      CBW                                                CWD                                                CALL far                                           WAIT*/
        SRCDEP_EAX | DSTDEP_EAX,                           SRCDEP_EAX | DSTDEP_EDX,                           0,                                                 0,
/*      PUSHF                                              POPF                                               SAHF and LAHF move the low byte of EFLAGS, so they
                                                                                                              carry every status flag but the overflow*/
        IMPL_ESP | SRCDEP_FLAGS | SRCDEP_DF,               IMPL_ESP | DSTDEP_FLAGS | DSTDEP_DF,               SRCDEP_EAX | (DSTDEP_FLAGS & ~DSTDEP_OF),          DSTDEP_EAX | (SRCDEP_FLAGS & ~SRCDEP_OF),

/*      MOV                      MOV                      MOV                      MOV*/
/*a0*/  DSTDEP_EAX,              DSTDEP_EAX,              SRCDEP_EAX,              SRCDEP_EAX,
/*      Every string operation reads the direction flag. That REP uses ECX is
        not said here: the entry does not know about the prefix.
        MOVSB                      MOVSW                      CMPSB                      CMPSW*/
        STR_SI | STR_DI,           STR_SI | STR_DI,           STR_SI | STR_DI | DSTDEP_FLAGS, STR_SI | STR_DI | DSTDEP_FLAGS,
/*      TEST                       TEST                       STOSB                      STOSW*/
        SRCDEP_EAX | DSTDEP_FLAGS, SRCDEP_EAX | DSTDEP_FLAGS, SRCDEP_EAX | STR_DI,       SRCDEP_EAX | STR_DI,
/*      LODSB                      LODSW                      SCASB                      SCASW*/
        DSTDEP_EAX | STR_SI,       DSTDEP_EAX | STR_SI,       SRCDEP_EAX | STR_DI | DSTDEP_FLAGS, SRCDEP_EAX | STR_DI | DSTDEP_FLAGS,

/*      MOV*/
/*b0*/  DSTDEP_EAX | HAS_IMM8,    DSTDEP_ECX | HAS_IMM8,    DSTDEP_EDX | HAS_IMM8,    DSTDEP_EBX | HAS_IMM8,
        DSTDEP_EAX | HAS_IMM8,    DSTDEP_ECX | HAS_IMM8,    DSTDEP_EDX | HAS_IMM8,    DSTDEP_EBX | HAS_IMM8,
        DSTDEP_EAX | HAS_IMM1632, DSTDEP_ECX | HAS_IMM1632, DSTDEP_EDX | HAS_IMM1632, DSTDEP_EBX | HAS_IMM1632,
        DSTDEP_ESP | HAS_IMM1632, DSTDEP_EBP | HAS_IMM1632, DSTDEP_ESI | HAS_IMM1632, DSTDEP_EDI | HAS_IMM1632,

/*                                                      RET imm                         RET*/
/*c0*/  0,                       0,                     SRCDEP_ESP | DSTDEP_ESP,        IMPL_ESP,
/*      LES                            LDS                    MOV                             MOV*/
        DSTDEP_REG | WIDE_REG | MODRM, DSTDEP_REG | MODRM,    DSTDEP_RM | MODRM | HAS_IMM8,   DSTDEP_RM | MODRM | HAS_IMM1632,
/*      ENTER                    LEAVE                  RETF                            RETF*/
        IMPL_ESP,                IMPL_ESP,              IMPL_ESP,                       IMPL_ESP,
/*      INT3                     INT                    INTO                            IRET*/
        0,                       0,                     SRCDEP_OF,                      DSTDEP_FLAGS | DSTDEP_DF,

/*d0*/  0,                       0,                       0,                      0,
/*      AAM                                     AAD                                     SETALC                    XLAT*/
        SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS, SRCDEP_EAX | DSTDEP_EAX | DSTDEP_FLAGS, DSTDEP_EAX | SRCDEP_CF,   SRCDEP_EAX | SRCDEP_EBX | DSTDEP_EAX,
        0,                       0,                       0,                      0,
        0,                       0,                       0,                      0,

/*      LOOPNE                                LOOPE                                 LOOP                     JCXZ*/
/*e0*/  SRCDEP_ECX | DSTDEP_ECX | SRCDEP_ZF,  SRCDEP_ECX | DSTDEP_ECX | SRCDEP_ZF,  SRCDEP_ECX | DSTDEP_ECX, SRCDEP_ECX,
/*      IN AL                    IN AX                    OUT_AL                   OUT_AX*/
        DSTDEP_EAX,              DSTDEP_EAX,              SRCDEP_EAX,              SRCDEP_EAX,
/*      CALL                     JMP                      JMP                      JMP*/
        IMPL_ESP,                0,                       0,                       0,
/*      IN AL                    IN AX                    OUT_AL                   OUT_AX*/
        SRCDEP_EDX | DSTDEP_EAX, SRCDEP_EDX | DSTDEP_EAX, SRCDEP_EDX | SRCDEP_EAX, SRCDEP_EDX | SRCDEP_EAX,

/*                                                        REPNE                    REPE*/
/*f0*/  0,                       0,                       0,                       0,
/*      HLT                      CMC*/
        0,                       SRCDEP_CF | DSTDEP_CF,   0,                       0,
/*      CLC                      STC                      CLI                      STI*/
        DSTDEP_CF,               DSTDEP_CF,               0,                       0,
/*      CLD                      STD                      INC/DEC r8*/
        DSTDEP_DF,               DSTDEP_DF,               SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS_NOCF, 0
    // clang-format on
};

#undef STR_SI
#undef STR_DI
#undef POPA_DEPS
#undef ALU_RM_R
#undef ALU_R_RM
#undef ALU_A_I8
#undef ALU_A_IZ

/* Shorthand for the 0F entries whose operand set is long enough to hide the
   shape of the table. _MEM is the form with a memory R/M operand, _REG the
   form where R/M is a register. Live only for the two tables below. */
#define CPUID_DEPS     (SRCDEP_EAX | DSTDEP_EAX | DSTDEP_EBX | DSTDEP_ECX | DSTDEP_EDX)
#define CMPXCHG8B_DEPS (SRCDEP_EAX | SRCDEP_EBX | SRCDEP_ECX | SRCDEP_EDX | DSTDEP_EAX | DSTDEP_EDX | DSTDEP_ZF | MODRM)
#define CMOV_MEM       (SRCDEP_REG | DSTDEP_REG | WIDE_REG | MODRM)
#define CMOV_REG       (CMOV_MEM | SRCDEP_RM | WIDE_RM)
#define SHLD_MEM       (SRCDEP_REG | WIDE_REG | DSTDEP_FLAGS | MODRM)
#define SHLD_REG       (SHLD_MEM | SRCDEP_RM | DSTDEP_RM | WIDE_RM)
#define CMPXCHG_MEM    (SRCDEP_EAX | DSTDEP_EAX | SRCDEP_REG | DSTDEP_FLAGS | MODRM)
#define CMPXCHG_REG    (CMPXCHG_MEM | SRCDEP_RM | DSTDEP_RM)
#define XADD_MEM       (SRCDEP_REG | DSTDEP_REG | DSTDEP_FLAGS | MODRM)
#define XADD_REG       (XADD_MEM | SRCDEP_RM | DSTDEP_RM)
#define BIT_TEST_MEM   (SRCDEP_REG | WIDE_REG | DSTDEP_CF | MODRM)
#define BIT_TEST_REG   (BIT_TEST_MEM | SRCDEP_RM | WIDE_RM)
#define BIT_MOD_REG    (BIT_TEST_REG | DSTDEP_RM)

/* The 0F map. One thing about it differs from the one-byte map above: bit8 is
   derived by every model from the opcode's parity, which carries no meaning
   here, so a REG or R/M field holding a full-width register is marked
   WIDE_REG or WIDE_RM whatever the parity, and the byte register SETcc writes
   is marked BYTE_RM.

   Three entries in it are not instructions but groups selected by ModR/M[5:3]
   -- 0F 00 (Grp6), 0F 01 (Grp7) and 0F BA (BT/BTS/BTR/BTC by immediate). Their
   entries here carry what the whole group has in common, which for 0F 00 and
   0F 01 is nothing but the addressing, and a model that dispatches to the
   group tables below never reads them. */
uint64_t opcode_xdeps_0f[256] = {
    // clang-format off
/*      GRP6                                          GRP7                                          LAR                                                     LSL*/
/*00*/  MODRM,                                        MODRM,                                        DSTDEP_REG | WIDE_REG | DSTDEP_ZF | MODRM,              DSTDEP_REG | WIDE_REG | DSTDEP_ZF | MODRM,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      MODRM,   0,       MODRM,

/*10*/  0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*20*/  MODRM,  MODRM,   MODRM,   MODRM,
        MODRM,  MODRM,   0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*      WRMSR                                         RDTSC                                         RDMSR                                                   RDPMC*/
/*30*/  SRCDEP_EAX | SRCDEP_ECX | SRCDEP_EDX,         DSTDEP_EAX | DSTDEP_EDX,                      SRCDEP_ECX | DSTDEP_EAX | DSTDEP_EDX,                   SRCDEP_ECX | DSTDEP_EAX | DSTDEP_EDX,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*      CMOVcc -- the destination is only written where the condition holds, so
        the value already in it is an input as well as an output*/
/*40*/  CMOV_MEM | SRCDEP_CC_O,   CMOV_MEM | SRCDEP_CC_O,   CMOV_MEM | SRCDEP_CC_B,   CMOV_MEM | SRCDEP_CC_B,
        CMOV_MEM | SRCDEP_CC_E,   CMOV_MEM | SRCDEP_CC_E,   CMOV_MEM | SRCDEP_CC_BE,  CMOV_MEM | SRCDEP_CC_BE,
        CMOV_MEM | SRCDEP_CC_S,   CMOV_MEM | SRCDEP_CC_S,   CMOV_MEM | SRCDEP_CC_P,   CMOV_MEM | SRCDEP_CC_P,
        CMOV_MEM | SRCDEP_CC_L,   CMOV_MEM | SRCDEP_CC_L,   CMOV_MEM | SRCDEP_CC_LE,  CMOV_MEM | SRCDEP_CC_LE,

/*50*/  0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*60*/  MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        MODRM,                  MODRM,                   MODRM,                   MODRM | MMX_SHIFTPACK,
        MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        0,                      0,                       MODRM,                   MODRM,

/*70*/  0,      MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        MODRM,  MODRM,   MODRM,   0,
        0,      0,       0,       0,
        0,      0,       MODRM,   MODRM,

/*      Jcc rel16/32*/
/*80*/  SRCDEP_CC_O,   SRCDEP_CC_O,   SRCDEP_CC_B,   SRCDEP_CC_B,
        SRCDEP_CC_E,   SRCDEP_CC_E,   SRCDEP_CC_BE,  SRCDEP_CC_BE,
        SRCDEP_CC_S,   SRCDEP_CC_S,   SRCDEP_CC_P,   SRCDEP_CC_P,
        SRCDEP_CC_L,   SRCDEP_CC_L,   SRCDEP_CC_LE,  SRCDEP_CC_LE,

/*      SETcc r/m8*/
/*90*/  MODRM | SRCDEP_CC_O,   MODRM | SRCDEP_CC_O,   MODRM | SRCDEP_CC_B,   MODRM | SRCDEP_CC_B,
        MODRM | SRCDEP_CC_E,   MODRM | SRCDEP_CC_E,   MODRM | SRCDEP_CC_BE,  MODRM | SRCDEP_CC_BE,
        MODRM | SRCDEP_CC_S,   MODRM | SRCDEP_CC_S,   MODRM | SRCDEP_CC_P,   MODRM | SRCDEP_CC_P,
        MODRM | SRCDEP_CC_L,   MODRM | SRCDEP_CC_L,   MODRM | SRCDEP_CC_LE,  MODRM | SRCDEP_CC_LE,

/*      PUSH FS                        POP FS                         CPUID                          BT*/
/*a0*/  IMPL_ESP,                      IMPL_ESP,                      CPUID_DEPS,                    BIT_TEST_MEM,
/*      SHLD imm8                      SHLD CL*/
        SHLD_MEM,                      SHLD_MEM | SRCDEP_ECX,         0,                             0,
/*      PUSH GS                        POP GS                         RSM                            BTS*/
        IMPL_ESP,                      IMPL_ESP,                      0,                             BIT_TEST_MEM,
/*      SHRD imm8                      SHRD CL                        GRP15                          IMUL*/
        SHLD_MEM,                      SHLD_MEM | SRCDEP_ECX,         MODRM,                         SRCDEP_REG | DSTDEP_REG | WIDE_REG | DSTDEP_CF | DSTDEP_OF | MODRM,

/*      CMPXCHG r/m8, r8               CMPXCHG r/m, r                 LSS                            BTR*/
/*b0*/  CMPXCHG_MEM,                   CMPXCHG_MEM | WIDE_REG,        DSTDEP_REG | WIDE_REG | MODRM, BIT_TEST_MEM,
/*      LFS                            LGS                            MOVZX r/m8                     MOVZX r/m16*/
        DSTDEP_REG | WIDE_REG | MODRM, DSTDEP_REG | WIDE_REG | MODRM, DSTDEP_REG | WIDE_REG | MODRM, DSTDEP_REG | WIDE_REG | MODRM,
/*                                                                    GRP8 BT/BTS/BTR/BTC imm8       BTC*/
        0,                             0,                             DSTDEP_CF | MODRM,             BIT_TEST_MEM,
/*      BSF                                        BSR                                        MOVSX r/m8                     MOVSX r/m16*/
        DSTDEP_REG | WIDE_REG | DSTDEP_ZF | MODRM, DSTDEP_REG | WIDE_REG | DSTDEP_ZF | MODRM, DSTDEP_REG | WIDE_REG | MODRM, DSTDEP_REG | WIDE_REG | MODRM,

/*      XADD r/m8, r8                                 XADD r/m, r                                                                                                 */
/*c0*/  XADD_MEM,                                     XADD_MEM | WIDE_REG,                          0,                                                      0,
        0,      0,       0,       CMPXCHG8B_DEPS,
/*      BSWAP*/
        SRCDEP_EAX | DSTDEP_EAX,  SRCDEP_ECX | DSTDEP_ECX,  SRCDEP_EDX | DSTDEP_EDX,  SRCDEP_EBX | DSTDEP_EBX,
        SRCDEP_ESP | DSTDEP_ESP,  SRCDEP_EBP | DSTDEP_EBP,  SRCDEP_ESI | DSTDEP_ESI,  SRCDEP_EDI | DSTDEP_EDI,

/*                                                               PMOVMSKB, the one entry in the MMX
                                                                 range that writes a general register
                                                                 rather than an MMX one. Its source
                                                                 must be a register, so only the
                                                                 mod3 form is reachable*/
/*d0*/  0,      MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        0,      MODRM | MMX_MULTIPLY,   0,                       DSTDEP_REG | WIDE_REG | MODRM,
        MODRM,  MODRM,                  0,                       MODRM,
        MODRM,  MODRM,                  0,                       MODRM,

/*e0*/  0,      MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   0,
        0,      MODRM | MMX_MULTIPLY,   0,                       0,
        MODRM,  MODRM,                  0,                       MODRM,
        MODRM,  MODRM,                  0,                       MODRM,

/*f0*/  0,      MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        0,      MODRM | MMX_MULTIPLY,   0,                       0,
        MODRM,  MODRM,                  MODRM,                   0,
        MODRM,  MODRM,                  MODRM,                   0,
    // clang-format on
};
uint64_t opcode_xdeps_0f_mod3[256] = {
    // clang-format off
/*      GRP6                           GRP7                           LAR                                                    LSL*/
/*00*/  MODRM,                         MODRM,                         DSTDEP_REG | SRCDEP_RM | WIDE_REG | WIDE_RM | DSTDEP_ZF | MODRM, DSTDEP_REG | SRCDEP_RM | WIDE_REG | WIDE_RM | DSTDEP_ZF | MODRM,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      MODRM,   0,       MODRM,

/*10*/  0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*      MOV r32, CR                           MOV r32, DR                           MOV CR, r32                           MOV DR, r32*/
/*20*/  DSTDEP_RM | WIDE_RM | MODRM,          DSTDEP_RM | WIDE_RM | MODRM,          SRCDEP_RM | WIDE_RM | MODRM,          SRCDEP_RM | WIDE_RM | MODRM,
/*      MOV r32, TR                                                                 MOV TR, r32*/
        DSTDEP_RM | WIDE_RM | MODRM,          MODRM,                                SRCDEP_RM | WIDE_RM | MODRM,          0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*      WRMSR                                 RDTSC                                 RDMSR                                 RDPMC*/
/*30*/  SRCDEP_EAX | SRCDEP_ECX | SRCDEP_EDX, DSTDEP_EAX | DSTDEP_EDX,              SRCDEP_ECX | DSTDEP_EAX | DSTDEP_EDX, SRCDEP_ECX | DSTDEP_EAX | DSTDEP_EDX,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*      CMOVcc*/
/*40*/  CMOV_REG | SRCDEP_CC_O,   CMOV_REG | SRCDEP_CC_O,   CMOV_REG | SRCDEP_CC_B,   CMOV_REG | SRCDEP_CC_B,
        CMOV_REG | SRCDEP_CC_E,   CMOV_REG | SRCDEP_CC_E,   CMOV_REG | SRCDEP_CC_BE,  CMOV_REG | SRCDEP_CC_BE,
        CMOV_REG | SRCDEP_CC_S,   CMOV_REG | SRCDEP_CC_S,   CMOV_REG | SRCDEP_CC_P,   CMOV_REG | SRCDEP_CC_P,
        CMOV_REG | SRCDEP_CC_L,   CMOV_REG | SRCDEP_CC_L,   CMOV_REG | SRCDEP_CC_LE,  CMOV_REG | SRCDEP_CC_LE,

/*50*/  0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,
        0,      0,       0,       0,

/*60*/  MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        MODRM,                  MODRM,                   MODRM,                   MODRM | MMX_SHIFTPACK,
        MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
/*                                                       MOVD mm, r32                          MOVQ*/
        0,                      0,                       SRCDEP_RM | WIDE_RM | MODRM,          MODRM,

/*70*/  0,      MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        MODRM,  MODRM,   MODRM,   0,
        0,      0,       0,       0,
/*                                       MOVD r32, mm                          MOVQ*/
        0,      0,                       DSTDEP_RM | WIDE_RM | MODRM,          MODRM,

/*      Jcc rel16/32*/
/*80*/  SRCDEP_CC_O,   SRCDEP_CC_O,   SRCDEP_CC_B,   SRCDEP_CC_B,
        SRCDEP_CC_E,   SRCDEP_CC_E,   SRCDEP_CC_BE,  SRCDEP_CC_BE,
        SRCDEP_CC_S,   SRCDEP_CC_S,   SRCDEP_CC_P,   SRCDEP_CC_P,
        SRCDEP_CC_L,   SRCDEP_CC_L,   SRCDEP_CC_LE,  SRCDEP_CC_LE,

/*      SETcc r8*/
/*90*/  DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_O,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_O,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_B,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_B,
        DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_E,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_E,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_BE,  DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_BE,
        DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_S,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_S,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_P,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_P,
        DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_L,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_L,   DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_LE,  DSTDEP_RM | BYTE_RM | MODRM | SRCDEP_CC_LE,

/*      PUSH FS                        POP FS                         CPUID                          BT*/
/*a0*/  IMPL_ESP,                      IMPL_ESP,                      CPUID_DEPS,                    BIT_TEST_REG,
/*      SHLD imm8                      SHLD CL*/
        SHLD_REG,                      SHLD_REG | SRCDEP_ECX,         0,                             0,
/*      PUSH GS                        POP GS                         RSM                            BTS*/
        IMPL_ESP,                      IMPL_ESP,                      0,                             BIT_MOD_REG,
/*      SHRD imm8                      SHRD CL                        GRP15                          IMUL*/
        SHLD_REG,                      SHLD_REG | SRCDEP_ECX,         MODRM,                         SRCDEP_REG | DSTDEP_REG | SRCDEP_RM | WIDE_REG | WIDE_RM | DSTDEP_CF | DSTDEP_OF | MODRM,

/*      CMPXCHG r8, r8                 CMPXCHG r32, r32               LSS                            BTR*/
/*b0*/  CMPXCHG_REG,                   CMPXCHG_REG | WIDE_REG | WIDE_RM, MODRM,                      BIT_MOD_REG,
/*      LFS                            LGS                            MOVZX r8                       MOVZX r16*/
        MODRM,                         MODRM,                         DSTDEP_REG | SRCDEP_RM | WIDE_REG | MODRM, DSTDEP_REG | SRCDEP_RM | WIDE_REG | WIDE_RM | MODRM,
/*                                                                    GRP8 BT/BTS/BTR/BTC imm8       BTC*/
        0,                             0,                             SRCDEP_RM | WIDE_RM | DSTDEP_CF | MODRM, BIT_MOD_REG,
/*      BSF                                                    BSR                                                    MOVSX r8                                   MOVSX r16*/
        DSTDEP_REG | SRCDEP_RM | WIDE_REG | WIDE_RM | DSTDEP_ZF | MODRM, DSTDEP_REG | SRCDEP_RM | WIDE_REG | WIDE_RM | DSTDEP_ZF | MODRM, DSTDEP_REG | SRCDEP_RM | WIDE_REG | MODRM, DSTDEP_REG | SRCDEP_RM | WIDE_REG | WIDE_RM | MODRM,

/*      XADD r8, r8                    XADD r32, r32*/
/*c0*/  XADD_REG,                      XADD_REG | WIDE_REG | WIDE_RM, 0,                             0,
        0,      0,       0,       CMPXCHG8B_DEPS,
/*      BSWAP*/
        SRCDEP_EAX | DSTDEP_EAX,  SRCDEP_ECX | DSTDEP_ECX,  SRCDEP_EDX | DSTDEP_EDX,  SRCDEP_EBX | DSTDEP_EBX,
        SRCDEP_ESP | DSTDEP_ESP,  SRCDEP_EBP | DSTDEP_EBP,  SRCDEP_ESI | DSTDEP_ESI,  SRCDEP_EDI | DSTDEP_EDI,

/*                                                               PMOVMSKB, the one entry in the MMX
                                                                 range that writes a general register
                                                                 rather than an MMX one. Its source
                                                                 must be a register, so only the
                                                                 mod3 form is reachable*/
/*d0*/  0,      MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        0,      MODRM | MMX_MULTIPLY,   0,                       DSTDEP_REG | WIDE_REG | MODRM,
        MODRM,  MODRM,                  0,                       MODRM,
        MODRM,  MODRM,                  0,                       MODRM,

/*e0*/  0,      MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   0,
        0,      MODRM | MMX_MULTIPLY,   0,                       0,
        MODRM,  MODRM,                  0,                       MODRM,
        MODRM,  MODRM,                  0,                       MODRM,

/*f0*/  0,      MODRM | MMX_SHIFTPACK,  MODRM | MMX_SHIFTPACK,   MODRM | MMX_SHIFTPACK,
        0,      MODRM | MMX_MULTIPLY,   0,                       0,
        MODRM,  MODRM,                  MODRM,                   0,
        MODRM,  MODRM,                  MODRM,                   0,
    // clang-format on
};

#undef CPUID_DEPS
#undef CMPXCHG8B_DEPS
#undef CMOV_MEM
#undef CMOV_REG
#undef SHLD_MEM
#undef SHLD_REG
#undef CMPXCHG_MEM
#undef CMPXCHG_REG
#undef XADD_MEM
#undef XADD_REG
/* The three 0F group tables, indexed by ModR/M[5:3].

   0F BA. All four read the R/M operand and write the carry; BTS, BTR and BTC
   also write it back, and BT does not. That difference is the reason the group
   needs a table: expressed as one entry it has to be either a missing write on
   three instructions or an invented one on the most common of the four. Their
   count is an immediate, so there is no REG operand, which is what separates
   these from the 0F A3/AB/B3/BB forms above. Sub-opcodes 0 to 3 are not
   instructions.

   Grp6 and Grp7 split the same way -- SLDT, STR and SMSW write their operand
   where LLDT, LTR, LMSW, VERR and VERW read theirs -- and VERR and VERW write
   ZF, which nothing else in either group touches. Read out of
   x86_ops_pmode.h's op0F00_common() and op0F01_common() rather than out of an
   instruction reference, so these and the interpreter cannot disagree.

   Opcodes 00 and BA are even, so every model derives bit8 = 1 from their
   parity; the R/M operands here are 16- or 32-bit registers and carry WIDE_RM
   so they do not fold EBP..EDI onto EAX..EBX.

   The memory forms declare no register operand at all: their R/M is memory, so
   MODRM covers the address registers and there is nothing else to name. That
   makes all four 0F BA memory entries identical, and the group table exists
   for them only so that the mod3 and non-mod3 paths stay the same shape. */
uint64_t opcode_xdeps_0f_ba[8] = {
    // clang-format off
/*                                              BT             BTS            BTR            BTC*/
    0,             0,             0,             0,
    DSTDEP_CF | MODRM, DSTDEP_CF | MODRM, DSTDEP_CF | MODRM, DSTDEP_CF | MODRM
    // clang-format on
};

uint64_t opcode_xdeps_0f_ba_mod3[8] = {
    // clang-format off
    0, 0, 0, 0,
/*  BT                                             BTS*/
    SRCDEP_RM | WIDE_RM | DSTDEP_CF | MODRM,       SRCDEP_RM | DSTDEP_RM | WIDE_RM | DSTDEP_CF | MODRM,
/*  BTR                                            BTC*/
    SRCDEP_RM | DSTDEP_RM | WIDE_RM | DSTDEP_CF | MODRM, SRCDEP_RM | DSTDEP_RM | WIDE_RM | DSTDEP_CF | MODRM
    // clang-format on
};

uint64_t opcode_xdeps_0f_00[8] = {
    // clang-format off
/*  SLDT    STR     LLDT    LTR*/
    MODRM,  MODRM,  MODRM,  MODRM,
/*  VERR                  VERW*/
    MODRM | DSTDEP_ZF,    MODRM | DSTDEP_ZF,    0,    0
    // clang-format on
};

uint64_t opcode_xdeps_0f_00_mod3[8] = {
    // clang-format off
/*  SLDT r16                          STR r16*/
    DSTDEP_RM | WIDE_RM | MODRM,      DSTDEP_RM | WIDE_RM | MODRM,
/*  LLDT r16                          LTR r16*/
    SRCDEP_RM | WIDE_RM | MODRM,      SRCDEP_RM | WIDE_RM | MODRM,
/*  VERR r16                                       VERW r16*/
    SRCDEP_RM | WIDE_RM | DSTDEP_ZF | MODRM,       SRCDEP_RM | WIDE_RM | DSTDEP_ZF | MODRM,
    0,                                             0
    // clang-format on
};

uint64_t opcode_xdeps_0f_01[8] = {
    // clang-format off
/*  SGDT    SIDT    LGDT    LIDT*/
    MODRM,  MODRM,  MODRM,  MODRM,
/*  SMSW            --      LMSW    INVLPG*/
    MODRM,  0,      MODRM,  MODRM
    // clang-format on
};

/* SGDT and LGDT are the only two of these that op0F01_common() guards with
   ILLEGAL_ON(cpu_mod == 3); SIDT and LIDT reach seteaw/geteaw with a register
   operand and are given the dependency that produces. Real silicon faults on
   all four, so no program reaches those two rows, and the entries follow the
   interpreter rather than the manual so that the two cannot disagree.
   INVLPG touches only the address. */
uint64_t opcode_xdeps_0f_01_mod3[8] = {
    // clang-format off
/*  SGDT (illegal)  SIDT r16                      LGDT (illegal)  LIDT r16*/
    0,              DSTDEP_RM | WIDE_RM | MODRM,  0,              SRCDEP_RM | WIDE_RM | MODRM,
/*  SMSW r                            --   LMSW r16                          INVLPG*/
    DSTDEP_RM | WIDE_RM | MODRM,      0,   SRCDEP_RM | WIDE_RM | MODRM,      0
    // clang-format on
};

#undef BIT_TEST_MEM
#undef BIT_TEST_REG
#undef BIT_MOD_REG

/* The shift and rotate group, ModR/M[5:3] selecting ROL, ROR, RCL, RCR, SHL,
   SHR, an undefined encoding that behaves as SHL, and SAR.

   The two halves of the group do not write the same flags. A rotate writes
   only the carry and the overflow and leaves the sign, zero, parity and
   auxiliary flags standing, so a JZ after a ROL still reads whatever set the
   zero flag before it. A shift writes all six. RCL and RCR rotate through the
   carry and so read it as well. */
#define ROT_FLAGS   (DSTDEP_CF | DSTDEP_OF)
#define RCROT_FLAGS (SRCDEP_CF | DSTDEP_CF | DSTDEP_OF)

uint64_t opcode_xdeps_shift[8] = {
    // clang-format off
/*      ROL                  ROR                  RCL                    RCR*/
        MODRM | ROT_FLAGS,   MODRM | ROT_FLAGS,   MODRM | RCROT_FLAGS,   MODRM | RCROT_FLAGS,
/*      SHL                  SHR                  (SHL)                  SAR*/
        MODRM | DSTDEP_FLAGS, MODRM | DSTDEP_FLAGS, MODRM | DSTDEP_FLAGS, MODRM | DSTDEP_FLAGS,
    // clang-format on
};
uint64_t opcode_xdeps_shift_mod3[8] = {
    // clang-format off
        SRCDEP_RM | DSTDEP_RM | MODRM | ROT_FLAGS,    SRCDEP_RM | DSTDEP_RM | MODRM | ROT_FLAGS,    SRCDEP_RM | DSTDEP_RM | MODRM | RCROT_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | RCROT_FLAGS,
        SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS, SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS, SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS, SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS,
    // clang-format on
};

uint64_t opcode_xdeps_shift_cl[8] = {
    // clang-format off
        MODRM | SRCDEP_ECX | ROT_FLAGS,    MODRM | SRCDEP_ECX | ROT_FLAGS,    MODRM | SRCDEP_ECX | RCROT_FLAGS,  MODRM | SRCDEP_ECX | RCROT_FLAGS,
        MODRM | SRCDEP_ECX | DSTDEP_FLAGS, MODRM | SRCDEP_ECX | DSTDEP_FLAGS, MODRM | SRCDEP_ECX | DSTDEP_FLAGS, MODRM | SRCDEP_ECX | DSTDEP_FLAGS,
    // clang-format on
};
uint64_t opcode_xdeps_shift_cl_mod3[8] = {
    // clang-format off
        SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | ROT_FLAGS,    SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | ROT_FLAGS,    SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | RCROT_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | RCROT_FLAGS,
        SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | DSTDEP_FLAGS, SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | DSTDEP_FLAGS, SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | DSTDEP_FLAGS, SRCDEP_RM | DSTDEP_RM | MODRM | SRCDEP_ECX | DSTDEP_FLAGS,
    // clang-format on
};

#undef ROT_FLAGS
#undef RCROT_FLAGS

/* The unary group, ModR/M[5:3] selecting TEST, TEST again, NOT, NEG, MUL,
   IMUL, DIV and IDIV. Encoding 1 is a second, undocumented encoding of TEST
   that period silicon decodes, so it carries the same dependencies as
   encoding 0 rather than none.

   NOT is the one member that writes no flags. MUL and IMUL write only the
   carry and the overflow; DIV and IDIV leave every status flag undefined,
   which still means the hardware writes them. */
#define ACC_BYTE     (SRCDEP_EAX | DSTDEP_EAX) /* the byte forms leave EDX alone */
#define MULDIV_A     (SRCDEP_EAX | DSTDEP_EAX | DSTDEP_EDX)
#define DIV_A        (SRCDEP_EAX | SRCDEP_EDX | DSTDEP_EAX | DSTDEP_EDX)
#define MUL_FLAGS    (DSTDEP_CF | DSTDEP_OF)

uint64_t opcode_xdeps_f6[8] = {
    // clang-format off
/*      TEST                              TEST                              NOT                             NEG*/
        MODRM | DSTDEP_FLAGS,             MODRM | DSTDEP_FLAGS,             MODRM,                          MODRM | DSTDEP_FLAGS,
/*      MUL                               IMUL                              DIV                             IDIV*/
        ACC_BYTE | MODRM | MUL_FLAGS,     ACC_BYTE | MODRM | MUL_FLAGS,     ACC_BYTE | MODRM | DSTDEP_FLAGS,   ACC_BYTE | MODRM | DSTDEP_FLAGS
    // clang-format on
};
uint64_t opcode_xdeps_f6_mod3[8] = {
    // clang-format off
/*      TEST                                          TEST                                          NOT                             NEG*/
        SRCDEP_RM | MODRM | DSTDEP_FLAGS,             SRCDEP_RM | MODRM | DSTDEP_FLAGS,             SRCDEP_RM | DSTDEP_RM | MODRM,  SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS,
/*      MUL                                           IMUL                                          DIV                                          IDIV*/
        ACC_BYTE | SRCDEP_RM | MODRM | MUL_FLAGS,     ACC_BYTE | SRCDEP_RM | MODRM | MUL_FLAGS,     ACC_BYTE | SRCDEP_RM | MODRM | DSTDEP_FLAGS,    ACC_BYTE | SRCDEP_RM | MODRM | DSTDEP_FLAGS
    // clang-format on
};
uint64_t opcode_xdeps_f7[8] = {
    // clang-format off
/*      TEST                              TEST                              NOT                             NEG*/
        MODRM | DSTDEP_FLAGS,             MODRM | DSTDEP_FLAGS,             MODRM,                          MODRM | DSTDEP_FLAGS,
/*      MUL                               IMUL                              DIV                             IDIV*/
        MULDIV_A | MODRM | MUL_FLAGS,     MULDIV_A | MODRM | MUL_FLAGS,     DIV_A | MODRM | DSTDEP_FLAGS,   DIV_A | MODRM | DSTDEP_FLAGS
    // clang-format on
};
uint64_t opcode_xdeps_f7_mod3[8] = {
    // clang-format off
/*      TEST                                          TEST                                          NOT                             NEG*/
        SRCDEP_RM | MODRM | DSTDEP_FLAGS,             SRCDEP_RM | MODRM | DSTDEP_FLAGS,             SRCDEP_RM | DSTDEP_RM | MODRM,  SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS,
/*      MUL                                           IMUL                                          DIV                                          IDIV*/
        MULDIV_A | SRCDEP_RM | MODRM | MUL_FLAGS,     MULDIV_A | SRCDEP_RM | MODRM | MUL_FLAGS,     DIV_A | SRCDEP_RM | MODRM | DSTDEP_FLAGS,    DIV_A | SRCDEP_RM | MODRM | DSTDEP_FLAGS
    // clang-format on
};

#undef ACC_BYTE
#undef MULDIV_A
#undef DIV_A
#undef MUL_FLAGS

uint64_t opcode_xdeps_ff[8] = {
    // clang-format off
/*      INC                            DEC                            CALL               CALL far*/
        MODRM | DSTDEP_FLAGS_NOCF,     MODRM | DSTDEP_FLAGS_NOCF,     MODRM | IMPL_ESP,  MODRM,
/*      JMP                            JMP far                        PUSH*/
        MODRM,                         MODRM,                         MODRM | IMPL_ESP,  0
    // clang-format on
};
uint64_t opcode_xdeps_ff_mod3[8] = {
    // clang-format off
/*      INC                                                  DEC                                                  CALL                           CALL far*/
        SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS_NOCF,   SRCDEP_RM | DSTDEP_RM | MODRM | DSTDEP_FLAGS_NOCF,   SRCDEP_RM | MODRM | IMPL_ESP,  MODRM,
/*      JMP                                                  JMP far                                              PUSH*/
        SRCDEP_RM | MODRM,                                   MODRM,                                               SRCDEP_RM | MODRM | IMPL_ESP,  0
    // clang-format on
};

uint64_t opcode_xdeps_d9[8] = {
    // clang-format off
/*      FLDs                        FSTs                   FSTPs*/
        FPU_PUSH | FPU_WRITE_ST0 | MODRM, 0,        FPU_READ_ST0 | MODRM,  FPU_READ_ST0 | FPU_POP | MODRM,
/*      FLDENV            FLDCW     FSTENV                 FSTCW*/
        MODRM,            MODRM,    MODRM,                 MODRM
    // clang-format on
};
uint64_t opcode_xdeps_d9_mod3[64] = {
    // clang-format off
        /*FLD*/
        FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,  FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,  FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,  FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,
        FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,  FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,  FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,  FPU_PUSH | FPU_WRITE_ST0 | FPU_READ_STREG,
        /*FXCH*/
        FPU_FXCH,                   FPU_FXCH,                   FPU_FXCH,                   FPU_FXCH,
        FPU_FXCH,                   FPU_FXCH,                   FPU_FXCH,                   FPU_FXCH,
        /*FNOP*/
        0, 0, 0, 0, 0, 0, 0, 0,
        /*FSTP*/
        FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,  FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,  FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,  FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,
        FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,  FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,  FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,  FPU_READ_ST0 | FPU_WRITE_STREG | FPU_POP,
/*      Operand effects below are read out of 86Box's own x87 implementation in
        x87_ops_misc.h, not from an instruction reference, so the dependency
        table and the interpreter cannot disagree.

        Two conventions matter here and both come from the writeback order the
        models share: FPU_POP, FPU_POP2 and FPU_PUSH rotate the shadow stack
        BEFORE any FPU_WRITE_* is applied. So an instruction that computes into
        ST(1) and then pops names its destination as ST(0), which is the slot
        that result occupies once the rotation has happened; and one that
        computes into ST(0) and then pushes writes both slots, because the
        result lands in ST(1) and the pushed value in ST(0), both at the same
        cycle. FPU_READ_* is resolved before the instruction runs and so always
        names the pre-rotation slot.

        D9 E2, E3, E6, E7 and EF are not instructions and stay zero.*/
/*      opFCHS                      opFABS*/
        FPU_RW_ST0,                 FPU_RW_ST0,         0, 0,
/*      opFTST                      opFXAM*/
        FPU_READ_ST0,               FPU_READ_ST0,       0, 0,
/*      opFLD1                      opFLDL2T            opFLDL2E            opFLDPI*/
        FPU_PUSH | FPU_WRITE_ST0,   FPU_PUSH | FPU_WRITE_ST0,  FPU_PUSH | FPU_WRITE_ST0,  FPU_PUSH | FPU_WRITE_ST0,
/*      opFLDEG2                    opFLDLN2            opFLDZ*/
        FPU_PUSH | FPU_WRITE_ST0,   FPU_PUSH | FPU_WRITE_ST0,  FPU_PUSH | FPU_WRITE_ST0,  0,
/*      opF2XM1                     opFYL2X             opFPTAN             opFPATAN*/
        FPU_RW_ST0,                 FPU_READ_ST0 | FPU_READ_ST1 | FPU_POP | FPU_WRITE_ST0,
                                                        FPU_READ_ST0 | FPU_PUSH | FPU_WRITE_ST0 | FPU_WRITE_ST1,
                                                                            FPU_READ_ST0 | FPU_READ_ST1 | FPU_POP | FPU_WRITE_ST0,
/*      opFXTRACT                   opFPREM1            opFDECSTP           opFINCSTP,*/
        FPU_READ_ST0 | FPU_PUSH | FPU_WRITE_ST0 | FPU_WRITE_ST1,
                                    FPU_READ_ST1 | FPU_RW_ST0,
                                                        FPU_PUSH,           FPU_POP,
/*      opFPREM                     opFYL2XP1           opFSQRT             opFSINCOS*/
        FPU_READ_ST1 | FPU_RW_ST0,  FPU_READ_ST0 | FPU_READ_ST1 | FPU_POP | FPU_WRITE_ST0,
                                                        FPU_RW_ST0,         FPU_READ_ST0 | FPU_PUSH | FPU_WRITE_ST0 | FPU_WRITE_ST1,
/*      opFRNDINT                   opFSCALE            opFSIN              opFCOS*/
        FPU_RW_ST0,                 FPU_READ_ST1 | FPU_RW_ST0,
                                                        FPU_RW_ST0,         FPU_RW_ST0
    // clang-format on
};

uint64_t opcode_xdeps_db[8] = {
    // clang-format off
/*      FLDil                                     FSTil                  FSTPil*/
        FPU_PUSH | FPU_WRITE_ST0 | MODRM,    0,   FPU_READ_ST0 | MODRM,  FPU_READ_ST0 | FPU_POP | MODRM,
/*                           FLDe                                        FSTPe*/
        0,                   FPU_PUSH | FPU_WRITE_ST0 | MODRM,    0,     FPU_READ_ST0 | FPU_POP | MODRM
    // clang-format on
};

uint64_t opcode_xdeps_dd[8] = {
    // clang-format off
/*      FLDd                            FSTd                   FSTPd*/
        FPU_PUSH | FPU_WRITE_ST0 | MODRM, 0,      FPU_READ_ST0 | MODRM,  FPU_READ_ST0 | FPU_POP | MODRM,
/*      FRSTOR                          FSAVE                  FSTSW*/
        MODRM,            0,            MODRM,                 MODRM
    // clang-format on
};

uint64_t opcode_xdeps_df[8] = {
    // clang-format off
/*      FILDiw                                FISTiw                           FISTPiw*/
        FPU_PUSH | FPU_WRITE_ST0 | MODRM,  0, FPU_READ_ST0 | MODRM,            FPU_READ_ST0 | FPU_POP | MODRM,
/*                         FILDiq             FBSTP                            FISTPiq*/
        0,                 FPU_PUSH | FPU_WRITE_ST0 | MODRM,  FPU_READ_ST0 | FPU_POP | MODRM,  FPU_READ_ST0 | FPU_POP | MODRM
    // clang-format on
};

/* The immediate ALU group behind opcodes 80 to 83, ModR/M[5:3] selecting ADD,
   OR, ADC, SBB, AND, SUB, XOR and CMP in that order. Every member writes all
   six status flags; ADC and SBB read the carry as well; CMP discards its
   result, which is why the last entry has no destination register. */
uint64_t opcode_xdeps_81[8] = {
    // clang-format off
/*      ADD                                 OR                                   ADC                                             SBB*/
        MODRM | HAS_IMM1632 | DSTDEP_FLAGS, MODRM | HAS_IMM1632 | DSTDEP_FLAGS,  MODRM | HAS_IMM1632 | SRCDEP_CF | DSTDEP_FLAGS, MODRM | HAS_IMM1632 | SRCDEP_CF | DSTDEP_FLAGS,
/*      AND                                 SUB                                  XOR                                             CMP*/
        MODRM | HAS_IMM1632 | DSTDEP_FLAGS, MODRM | HAS_IMM1632 | DSTDEP_FLAGS,  MODRM | HAS_IMM1632 | DSTDEP_FLAGS,             MODRM | HAS_IMM1632 | DSTDEP_FLAGS
    // clang-format on
};
uint64_t opcode_xdeps_81_mod3[8] = {
    // clang-format off
        SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM1632 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM1632 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM1632 | SRCDEP_CF | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM1632 | SRCDEP_CF | DSTDEP_FLAGS,
        SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM1632 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM1632 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM1632 | DSTDEP_FLAGS,              SRCDEP_RM | MODRM | HAS_IMM1632 | DSTDEP_FLAGS
    // clang-format on
};
uint64_t opcode_xdeps_8x[8] = {
    // clang-format off
/*      ADD                              OR                               ADC                                          SBB*/
        MODRM | HAS_IMM8 | DSTDEP_FLAGS, MODRM | HAS_IMM8 | DSTDEP_FLAGS, MODRM | HAS_IMM8 | SRCDEP_CF | DSTDEP_FLAGS, MODRM | HAS_IMM8 | SRCDEP_CF | DSTDEP_FLAGS,
/*      AND                              SUB                              XOR                                          CMP*/
        MODRM | HAS_IMM8 | DSTDEP_FLAGS, MODRM | HAS_IMM8 | DSTDEP_FLAGS, MODRM | HAS_IMM8 | DSTDEP_FLAGS,             MODRM | HAS_IMM8 | DSTDEP_FLAGS
    // clang-format on
};
uint64_t opcode_xdeps_8x_mod3[8] = {
    // clang-format off
        SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM8 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM8 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM8 | SRCDEP_CF | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM8 | SRCDEP_CF | DSTDEP_FLAGS,
        SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM8 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM8 | DSTDEP_FLAGS,  SRCDEP_RM | DSTDEP_RM | MODRM | HAS_IMM8 | DSTDEP_FLAGS,              SRCDEP_RM | MODRM | HAS_IMM8 | DSTDEP_FLAGS
    // clang-format on
};
