#include "codegen_ops.h"

/*Instruction has input dependency on register in REG field*/
#define SRCDEP_REG (1ULL << 0)
/*Instruction has input dependency on register in R/M field*/
#define SRCDEP_RM (1ULL << 1)
/*Instruction modifies register in REG field*/
#define DSTDEP_REG (1ULL << 2)
/*Instruction modifies register in R/M field*/
#define DSTDEP_RM    (1ULL << 3)

#define SRCDEP_SHIFT 4
#define DSTDEP_SHIFT 12

/*Instruction has input dependency on given register*/
#define SRCDEP_EAX (1ULL << 4)
#define SRCDEP_ECX (1ULL << 5)
#define SRCDEP_EDX (1ULL << 6)
#define SRCDEP_EBX (1ULL << 7)
#define SRCDEP_ESP (1ULL << 8)
#define SRCDEP_EBP (1ULL << 9)
#define SRCDEP_ESI (1ULL << 10)
#define SRCDEP_EDI (1ULL << 11)

/*Instruction modifies given register*/
#define DSTDEP_EAX (1ULL << 12)
#define DSTDEP_ECX (1ULL << 13)
#define DSTDEP_EDX (1ULL << 14)
#define DSTDEP_EBX (1ULL << 15)
#define DSTDEP_ESP (1ULL << 16)
#define DSTDEP_EBP (1ULL << 17)
#define DSTDEP_ESI (1ULL << 18)
#define DSTDEP_EDI (1ULL << 19)

/*Instruction has ModR/M byte*/
#define MODRM (1ULL << 20)
/*Instruction implicitly uses ESP*/
#define IMPL_ESP (1ULL << 21)

/*Instruction is MMX shift or pack/unpack instruction*/
#define MMX_SHIFTPACK (1ULL << 22)
/*Instruction is MMX multiply instruction*/
#define MMX_MULTIPLY (1ULL << 23)

/*Instruction pops the FPU stack*/
#define FPU_POP (1ULL << 24)
/*Instruction pops the FPU stack twice*/
#define FPU_POP2 (1ULL << 25)
/*Instruction pushes onto the FPU stack*/
#define FPU_PUSH (1ULL << 26)

/*Instruction writes to ST(0)*/
#define FPU_WRITE_ST0 (1ULL << 27)
/*Instruction reads from ST(0)*/
#define FPU_READ_ST0 (1ULL << 28)
/*Instruction reads from and writes to ST(0)*/
#define FPU_RW_ST0 (3ULL << 27)

/*Instruction reads from ST(1)*/
#define FPU_READ_ST1 (1ULL << 29)
/*Instruction writes to ST(1)*/
#define FPU_WRITE_ST1 (1ULL << 30)
/*Instruction reads from and writes to ST(1)*/
#define FPU_RW_ST1 (3ULL << 29)

/*Instruction reads from ST(reg)*/
#define FPU_READ_STREG (1ULL << 31)
/*Instruction writes to ST(reg)*/
#define FPU_WRITE_STREG (1ULL << 32)
/*Instruction reads from and writes to ST(reg)*/
#define FPU_RW_STREG      (3ULL << 31)

#define FPU_FXCH          (1ULL << 33)

#define HAS_IMM8          (1ULL << 34)
#define HAS_IMM1632       (1ULL << 35)

/*Flag dependencies, one bit per architectural flag, in the EFLAGS bit order of
  the AMD-K5 TRM figure 3-6. A flag an instruction leaves architecturally
  undefined but physically writes counts as written, because the hardware
  result bus carries it either way.

  These are deliberately kept out of the register masks get_srcdep_mask() and
  get_dstdep_mask() build: a timing model opts in by reading the bits itself.
  Flags are not a scheduling dependency on every machine these tables drive --
  the Pentium pairs a compare with the branch that reads it -- so surfacing
  them in the shared mask would charge stalls the hardware does not take.*/
#define SRCDEP_FLAG_SHIFT 36
#define DSTDEP_FLAG_SHIFT 43
#define FLAGMASK_ALL      0x7f

/*Instruction has input dependency on given flag*/
#define SRCDEP_CF (1ULL << 36)
#define SRCDEP_PF (1ULL << 37)
#define SRCDEP_AF (1ULL << 38)
#define SRCDEP_ZF (1ULL << 39)
#define SRCDEP_SF (1ULL << 40)
#define SRCDEP_OF (1ULL << 41)
#define SRCDEP_DF (1ULL << 42)

/*Instruction modifies given flag*/
#define DSTDEP_CF (1ULL << 43)
#define DSTDEP_PF (1ULL << 44)
#define DSTDEP_AF (1ULL << 45)
#define DSTDEP_ZF (1ULL << 46)
#define DSTDEP_SF (1ULL << 47)
#define DSTDEP_OF (1ULL << 48)
#define DSTDEP_DF (1ULL << 49)

/*The six status flags together, which is what an ALU operation writes*/
#define SRCDEP_FLAGS      (SRCDEP_CF | SRCDEP_PF | SRCDEP_AF | SRCDEP_ZF | SRCDEP_SF | SRCDEP_OF)
#define DSTDEP_FLAGS      (DSTDEP_CF | DSTDEP_PF | DSTDEP_AF | DSTDEP_ZF | DSTDEP_SF | DSTDEP_OF)
/*INC and DEC write every status flag except the carry*/
#define DSTDEP_FLAGS_NOCF (DSTDEP_FLAGS & ~DSTDEP_CF)

/*The flags each condition code reads, indexed the way the low nibble of a Jcc,
  SETcc or CMOVcc opcode is: O NO B AE E NE BE A S NS P NP L GE LE G.*/
#define SRCDEP_CC_O   SRCDEP_OF
#define SRCDEP_CC_B   SRCDEP_CF
#define SRCDEP_CC_E   SRCDEP_ZF
#define SRCDEP_CC_BE  (SRCDEP_CF | SRCDEP_ZF)
#define SRCDEP_CC_S   SRCDEP_SF
#define SRCDEP_CC_P   SRCDEP_PF
#define SRCDEP_CC_L   (SRCDEP_SF | SRCDEP_OF)
#define SRCDEP_CC_LE  (SRCDEP_ZF | SRCDEP_SF | SRCDEP_OF)

/*The REG or R/M field indexes a full-width register even though the model
  derived bit8 from the opcode's parity. That derivation holds across the
  one-byte opcode map, where an even opcode is the byte form of the odd one
  next to it, and does not hold in the 0F map, where the parity means nothing.
  Without these, 0F B6 MOVZX would fold its 32-bit destination register down to
  two bits and alias EBP..EDI onto EAX..EBX.*/
#define WIDE_REG (1ULL << 50)
#define WIDE_RM  (1ULL << 51)
/*The R/M field indexes a byte register even though the opcode is odd. The
  byte-width counterpart of WIDE_RM, for the 0F map: SETcc r/m8 runs over
  0F 90-9F, and an odd one would otherwise read AH..BH as ESP..EDI.*/
#define BYTE_RM  (1ULL << 52)

#define REGMASK_IMPL_ESP  (1 << 8)
#define REGMASK_SHIFTPACK (1 << 9)
#define REGMASK_MULTIPLY  (1 << 9)

extern uint64_t opcode_deps[256];
extern uint64_t opcode_deps_mod3[256];
extern uint64_t opcode_deps_0f[256];
extern uint64_t opcode_deps_0f_mod3[256];
extern uint64_t opcode_deps_0f0f[256];
extern uint64_t opcode_deps_0f0f_mod3[256];
extern uint64_t opcode_deps_shift[8];
extern uint64_t opcode_deps_shift_mod3[8];
extern uint64_t opcode_deps_shift_cl[8];
extern uint64_t opcode_deps_shift_cl_mod3[8];
extern uint64_t opcode_deps_f6[8];
extern uint64_t opcode_deps_f6_mod3[8];
extern uint64_t opcode_deps_f7[8];
extern uint64_t opcode_deps_f7_mod3[8];
extern uint64_t opcode_deps_ff[8];
extern uint64_t opcode_deps_ff_mod3[8];
extern uint64_t opcode_deps_d8[8];
extern uint64_t opcode_deps_d8_mod3[8];
extern uint64_t opcode_deps_d9[8];
extern uint64_t opcode_deps_d9_mod3[64];
extern uint64_t opcode_deps_da[8];
extern uint64_t opcode_deps_da_mod3[8];
extern uint64_t opcode_deps_db[8];
extern uint64_t opcode_deps_db_mod3[64];
extern uint64_t opcode_deps_dc[8];
extern uint64_t opcode_deps_dc_mod3[8];
extern uint64_t opcode_deps_dd[8];
extern uint64_t opcode_deps_dd_mod3[8];
extern uint64_t opcode_deps_de[8];
extern uint64_t opcode_deps_de_mod3[8];
extern uint64_t opcode_deps_df[8];
extern uint64_t opcode_deps_df_mod3[8];
extern uint64_t opcode_deps_81[8];
extern uint64_t opcode_deps_81_mod3[8];
extern uint64_t opcode_deps_8x[8];
extern uint64_t opcode_deps_8x_mod3[8];

/* The extended tables, in codegen_timing_xdeps.c. See the note there. */
extern uint64_t opcode_xdeps[256];
extern uint64_t opcode_xdeps_mod3[256];
extern uint64_t opcode_xdeps_0f[256];
extern uint64_t opcode_xdeps_0f_mod3[256];
/* 0F 00, 0F 01 and 0F BA are groups selected by ModR/M[5:3], not instructions.
   A model reaches these by dispatching on the escaped opcode; one that does not
   gets the whole group's common dependencies out of opcode_xdeps_0f[] instead. */
extern uint64_t opcode_xdeps_0f_ba[8];
extern uint64_t opcode_xdeps_0f_ba_mod3[8];
extern uint64_t opcode_xdeps_0f_00[8];
extern uint64_t opcode_xdeps_0f_00_mod3[8];
extern uint64_t opcode_xdeps_0f_01[8];
extern uint64_t opcode_xdeps_0f_01_mod3[8];
extern uint64_t opcode_xdeps_shift[8];
extern uint64_t opcode_xdeps_shift_mod3[8];
extern uint64_t opcode_xdeps_shift_cl[8];
extern uint64_t opcode_xdeps_shift_cl_mod3[8];
extern uint64_t opcode_xdeps_f6[8];
extern uint64_t opcode_xdeps_f6_mod3[8];
extern uint64_t opcode_xdeps_f7[8];
extern uint64_t opcode_xdeps_f7_mod3[8];
extern uint64_t opcode_xdeps_ff[8];
extern uint64_t opcode_xdeps_ff_mod3[8];
extern uint64_t opcode_xdeps_d9[8];
extern uint64_t opcode_xdeps_d9_mod3[64];
extern uint64_t opcode_xdeps_db[8];
extern uint64_t opcode_xdeps_dd[8];
extern uint64_t opcode_xdeps_df[8];
extern uint64_t opcode_xdeps_81[8];
extern uint64_t opcode_xdeps_81_mod3[8];
extern uint64_t opcode_xdeps_8x[8];
extern uint64_t opcode_xdeps_8x_mod3[8];
/* Identical in both sets, so held once */
#define opcode_xdeps_0f0f      opcode_deps_0f0f
#define opcode_xdeps_0f0f_mod3 opcode_deps_0f0f_mod3
#define opcode_xdeps_d8        opcode_deps_d8
#define opcode_xdeps_d8_mod3   opcode_deps_d8_mod3
#define opcode_xdeps_da        opcode_deps_da
#define opcode_xdeps_da_mod3   opcode_deps_da_mod3
#define opcode_xdeps_db_mod3   opcode_deps_db_mod3
#define opcode_xdeps_dc        opcode_deps_dc
#define opcode_xdeps_dc_mod3   opcode_deps_dc_mod3
#define opcode_xdeps_dd_mod3   opcode_deps_dd_mod3
#define opcode_xdeps_de        opcode_deps_de
#define opcode_xdeps_de_mod3   opcode_deps_de_mod3
#define opcode_xdeps_df_mod3   opcode_deps_df_mod3

static inline uint32_t
get_addr_regmask(uint64_t data, uint32_t fetchdat, int op_32)
{
    uint32_t addr_regmask = 0;

    if (data & MODRM) {
        uint8_t modrm = fetchdat & 0xff;

        if ((modrm & 0xc0) != 0xc0) {
            if (op_32 & 0x200) {
                if ((modrm & 0x7) == 4) {
                    uint8_t sib = (fetchdat >> 8) & 0xff;

                    /*Base 5 is EBP, or no base at all with mod 0*/
                    if ((modrm & 0xc0) || (sib & 7) != 5)
                        addr_regmask = 1 << (sib & 7);
                    if ((sib & 0x38) != 0x20)
                        addr_regmask |= 1 << ((sib >> 3) & 7);
                } else if ((modrm & 0xc7) != 5) {
                    addr_regmask = 1 << (modrm & 7);
                }
            } else {
                if ((modrm & 0xc7) != 0x06) {
                    switch (modrm & 7) {
                        case 0:
                            addr_regmask = (1 << REG_BX) | (1 << REG_SI);
                            break;
                        case 1:
                            addr_regmask = (1 << REG_BX) | (1 << REG_DI);
                            break;
                        case 2:
                            addr_regmask = (1 << REG_BP) | (1 << REG_SI);
                            break;
                        case 3:
                            addr_regmask = (1 << REG_BP) | (1 << REG_DI);
                            break;
                        case 4:
                            addr_regmask = (1 << REG_SI);
                            break;
                        case 5:
                            addr_regmask = (1 << REG_DI);
                            break;
                        case 6:
                            addr_regmask = (1 << REG_BP);
                            break;
                        case 7:
                            addr_regmask = (1 << REG_BX);
                            break;
                    }
                }
            }
        }
    }

    if (data & IMPL_ESP)
        addr_regmask |= REGMASK_IMPL_ESP;

    return addr_regmask;
}

/* The group table for a 0F opcode that is a group rather than an instruction,
   with the ModR/M[5:3] index it is read at written to *index. NULL for every
   other 0F opcode, which is indexed by the escaped opcode itself.

   A model on the extended tables that does not call this still works: it
   reads opcode_xdeps_0f[] and gets what the group has in common. */
static inline const uint64_t *
get_xdeps_0f_group(uint8_t opcode, uint32_t fetchdat, int mod3, int *index)
{
    const uint64_t *group;

    switch (opcode) {
        case 0x00:
            group = mod3 ? opcode_xdeps_0f_00_mod3 : opcode_xdeps_0f_00;
            break;
        case 0x01:
            group = mod3 ? opcode_xdeps_0f_01_mod3 : opcode_xdeps_0f_01;
            break;
        case 0xba:
            group = mod3 ? opcode_xdeps_0f_ba_mod3 : opcode_xdeps_0f_ba;
            break;
        default:
            return NULL;
    }

    *index = (fetchdat >> 3) & 7;
    return group;
}

/*The flags an instruction reads, and the flags it writes, as a bit per flag in
  the SRCDEP_CF..SRCDEP_DF order. Separate from the register masks -- see the
  note on the flag bits above.*/
static inline uint32_t
get_srcflag_mask(uint64_t data)
{
    return (uint32_t) ((data >> SRCDEP_FLAG_SHIFT) & FLAGMASK_ALL);
}

static inline uint32_t
get_dstflag_mask(uint64_t data)
{
    return (uint32_t) ((data >> DSTDEP_FLAG_SHIFT) & FLAGMASK_ALL);
}

static inline uint32_t
get_srcdep_mask(uint64_t data, uint32_t fetchdat, int bit8, int op_32)
{
    uint32_t mask = 0;
    if (data & SRCDEP_REG) {
        int reg = (fetchdat >> 3) & 7;
        if (bit8 && !(data & WIDE_REG))
            reg &= 3;
        mask |= (1 << reg);
    }
    if (data & SRCDEP_RM) {
        int reg = fetchdat & 7;
        if ((bit8 || (data & BYTE_RM)) && !(data & WIDE_RM))
            reg &= 3;
        mask |= (1 << reg);
    }
    mask |= ((data >> SRCDEP_SHIFT) & 0xff);
    if (data & MMX_SHIFTPACK)
        mask |= REGMASK_SHIFTPACK;
    if (data & MMX_MULTIPLY)
        mask |= REGMASK_MULTIPLY;

    mask |= get_addr_regmask(data, fetchdat, op_32);

    return mask;
}

static inline uint32_t
get_dstdep_mask(uint64_t data, uint32_t fetchdat, int bit8)
{
    uint32_t mask = 0;
    if (data & DSTDEP_REG) {
        int reg = (fetchdat >> 3) & 7;
        if (bit8 && !(data & WIDE_REG))
            reg &= 3;
        mask |= (1 << reg);
    }
    if (data & DSTDEP_RM) {
        int reg = fetchdat & 7;
        if ((bit8 || (data & BYTE_RM)) && !(data & WIDE_RM))
            reg &= 3;
        mask |= (1 << reg);
    }
    mask |= ((data >> DSTDEP_SHIFT) & 0xff);
    if (data & MMX_SHIFTPACK)
        mask |= REGMASK_SHIFTPACK;
    if (data & MMX_MULTIPLY)
        mask |= REGMASK_MULTIPLY;
    if (data & IMPL_ESP)
        mask |= REGMASK_IMPL_ESP | (1 << REG_ESP);

    return mask;
}
