#if defined __loongarch_lp64

/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          LoongArch64 backend for the "new" dynamic recompiler -
 *          primitive emitters and the codegen_direct_* accessors.
 *
 *          Encodings follow the binutils 2.47 opcode table;
 *          instruction-selection patterns follow QEMU's TCG LoongArch
 *          backend.
 */

#    include <inttypes.h>
#    include <stdint.h>
#    include <stdlib.h>
#    include <string.h>
#    include <86box/86box.h>
#    include "cpu.h"
#    include <86box/mem.h>
#    include <86box/plat_unused.h>

#    include "codegen.h"
#    include "codegen_allocator.h"
#    include "codegen_backend.h"
#    include "codegen_backend_loongarch64_defs.h"
#    include "codegen_backend_loongarch64.h"
#    include "codegen_ir_defs.h"

#    define Rd(x)                    (x)
#    define Rj(x)                    ((x) << 5)
#    define Rk(x)                    ((x) << 10)

#    define IMM12(x)                 (((x) & 0xfff) << 10)
#    define IMM20(x)                 (((x) & 0xfffff) << 5)
#    define IMM14_LDPT(x)            (((x) & 0x3fff) << 10)
#    define UIMM10_5(x)              (((x) & 0x1f) << 10)
#    define UIMM10_6(x)              (((x) & 0x3f) << 10)
#    define BSTR_MSB_W(x)            (((x) & 0x1f) << 16)
#    define BSTR_LSB_W(x)            (((x) & 0x1f) << 10)
#    define BSTR_MSB_D(x)            (((x) & 0x3f) << 16)
#    define BSTR_LSB_D(x)            (((x) & 0x3f) << 10)
#    define ALSL_SA2(x)              ((((x) -1) & 3) << 15)

/*DJSk16 conditional branches.*/
#    define OPCODE_BEQ               0x58000000
#    define OPCODE_BNE               0x5c000000
#    define OPCODE_BLT               0x60000000
#    define OPCODE_BGE               0x64000000
#    define OPCODE_BLTU              0x68000000
#    define OPCODE_BGEU              0x6c000000
#    define OPCODE_B                 0x50000000
/*Unpatched standalone B_ sentinel: marks a patchable unconditional branch so
  host_loong64_branch_set_offset() never inspects opcode[-1].*/
#    define OPCODE_B_UNCOND_SENTINEL (OPCODE_B | 1u)
#    define OPCODE_BL                0x54000000
#    define OPCODE_JIRL              0x4c000000
#    define OPCODE_BCEQZ             0x48000000
#    define OPCODE_BCNEZ             0x48000100

/*3-register ALU.*/
#    define OPCODE_ADD_W             0x00100000
#    define OPCODE_ADD_D             0x00108000
#    define OPCODE_SUB_W             0x00110000
#    define OPCODE_SUB_D             0x00118000
#    define OPCODE_SLT               0x00120000
#    define OPCODE_SLTU              0x00128000
#    define OPCODE_MASKEQZ           0x00130000
#    define OPCODE_MASKNEZ           0x00138000
#    define OPCODE_NOR               0x00140000
#    define OPCODE_AND               0x00148000
#    define OPCODE_OR                0x00150000
#    define OPCODE_XOR               0x00158000
#    define OPCODE_SLL_W             0x00170000
#    define OPCODE_SRL_W             0x00178000
#    define OPCODE_SRA_W             0x00180000
#    define OPCODE_SLL_D             0x00188000
#    define OPCODE_SRL_D             0x00190000
#    define OPCODE_SRA_D             0x00198000
#    define OPCODE_ROTR_B            0x001a0000
#    define OPCODE_ROTR_H            0x001a8000
#    define OPCODE_ROTR_W            0x001b0000
#    define OPCODE_ROTR_D            0x001b8000
#    define OPCODE_MUL_W             0x001c0000
#    define OPCODE_MULH_W            0x001c8000
#    define OPCODE_MULH_WU           0x001d0000
#    define OPCODE_MULW_D_W          0x001f0000
#    define OPCODE_DIV_WU            0x00210000
#    define OPCODE_DIV_D             0x00220000
#    define OPCODE_DIV_DU            0x00230000
#    define OPCODE_ALSL_D            0x002c0000

/*LBT x86 extension ops (emitted only when loong64_has_lbt_x86).*/
#    define OPCODE_X86INC_B          0x00008000
#    define OPCODE_X86INC_H          0x00008001
#    define OPCODE_X86INC_W          0x00008002
#    define OPCODE_X86DEC_B          0x00008004
#    define OPCODE_X86DEC_H          0x00008005
#    define OPCODE_X86DEC_W          0x00008006
#    define OPCODE_SETX86J           0x00368000
#    define OPCODE_X86MUL_B          0x003e8000
#    define OPCODE_X86MUL_H          0x003e8001
#    define OPCODE_X86MUL_W          0x003e8002
#    define OPCODE_X86MUL_BU         0x003e8004
#    define OPCODE_X86MUL_HU         0x003e8005
#    define OPCODE_X86MUL_WU         0x003e8006
#    define OPCODE_X86ADD_B          0x003f0004
#    define OPCODE_X86ADD_H          0x003f0005
#    define OPCODE_X86ADD_W          0x003f0006
#    define OPCODE_X86SUB_B          0x003f0008
#    define OPCODE_X86SUB_H          0x003f0009
#    define OPCODE_X86SUB_W          0x003f000a
#    define OPCODE_X86ADC_B          0x003f000c
#    define OPCODE_X86ADC_H          0x003f000d
#    define OPCODE_X86ADC_W          0x003f000e
#    define OPCODE_X86SBC_B          0x003f0010
#    define OPCODE_X86SBC_H          0x003f0011
#    define OPCODE_X86SBC_W          0x003f0012
#    define OPCODE_X86SLL_B          0x003f0014
#    define OPCODE_X86SLL_H          0x003f0015
#    define OPCODE_X86SLL_W          0x003f0016
#    define OPCODE_X86SRL_B          0x003f0018
#    define OPCODE_X86SRL_H          0x003f0019
#    define OPCODE_X86SRL_W          0x003f001a
#    define OPCODE_X86SRA_B          0x003f001c
#    define OPCODE_X86SRA_H          0x003f001d
#    define OPCODE_X86SRA_W          0x003f001e
#    define OPCODE_X86ROTR_B         0x003f8000
#    define OPCODE_X86ROTR_H         0x003f8001
/*Note: x86rotr.d is 0x003f8002 and x86rotr.w is 0x003f8003 (swapped vs x86rotl).*/
#    define OPCODE_X86ROTR_W         0x003f8003
#    define OPCODE_X86ROTL_B         0x003f8004
#    define OPCODE_X86ROTL_H         0x003f8005
#    define OPCODE_X86ROTL_W         0x003f8006
#    define OPCODE_X86AND_B          0x003f8010
#    define OPCODE_X86AND_H          0x003f8011
#    define OPCODE_X86AND_W          0x003f8012
#    define OPCODE_X86OR_B           0x003f8014
#    define OPCODE_X86OR_H           0x003f8015
#    define OPCODE_X86OR_W           0x003f8016
#    define OPCODE_X86XOR_B          0x003f8018
#    define OPCODE_X86XOR_H          0x003f8019
#    define OPCODE_X86XOR_W          0x003f801a
#    define OPCODE_X86ROTRI_B        0x0054200c
#    define OPCODE_X86ROTRI_H        0x0054400d
#    define OPCODE_X86ROTRI_W        0x0054800e
#    define OPCODE_X86ROTLI_B        0x00542014
#    define OPCODE_X86ROTLI_H        0x00544015
#    define OPCODE_X86ROTLI_W        0x00548016
#    define OPCODE_X86MFFLAG         0x005c0000
#    define OPCODE_X86MTFLAG         0x005c0020

/*Register formats with only two operands.*/
#    define OPCODE_CLZ_W             0x00001400
#    define OPCODE_CTZ_W             0x00001c00
#    define OPCODE_REVB_2W           0x00003800
#    define OPCODE_EXT_W_H           0x00005800
#    define OPCODE_EXT_W_B           0x00005c00
#    define OPCODE_BSTRINS_W         0x00600000
#    define OPCODE_BSTRPICK_W        0x00608000
#    define OPCODE_BSTRINS_D         0x00800000
#    define OPCODE_BSTRPICK_D        0x00c00000

/*Immediates.*/
#    define OPCODE_SLTI              0x02000000
#    define OPCODE_SLTUI             0x02400000
#    define OPCODE_ADDI_W            0x02800000
#    define OPCODE_ADDI_D            0x02c00000
#    define OPCODE_LU52I_D           0x03000000
#    define OPCODE_ANDI              0x03400000
#    define OPCODE_ORI               0x03800000
#    define OPCODE_XORI              0x03c00000
#    define OPCODE_LU12I_W           0x14000000
#    define OPCODE_LU32I_D           0x16000000
#    define OPCODE_PCADDI            0x18000000
#    define OPCODE_PCALAU12I         0x1a000000

#    define OPCODE_SLLI_W            0x00408000
#    define OPCODE_SLLI_D            0x00410000
#    define OPCODE_SRLI_W            0x00448000
#    define OPCODE_SRLI_D            0x00450000
#    define OPCODE_SRAI_W            0x00488000
#    define OPCODE_SRAI_D            0x00490000
#    define OPCODE_ROTRI_B           0x004c2000
#    define OPCODE_ROTRI_H           0x004c4000
#    define OPCODE_ROTRI_W           0x004c8000
#    define OPCODE_ROTRI_D           0x004d0000

/*Loads / stores.*/
#    define OPCODE_LD_B              0x28000000
#    define OPCODE_LD_H              0x28400000
#    define OPCODE_LD_W              0x28800000
#    define OPCODE_LD_D              0x28c00000
#    define OPCODE_ST_B              0x29000000
#    define OPCODE_ST_H              0x29400000
#    define OPCODE_ST_W              0x29800000
#    define OPCODE_ST_D              0x29c00000
#    define OPCODE_LD_BU             0x2a000000
#    define OPCODE_LD_HU             0x2a400000
#    define OPCODE_LD_WU             0x2a800000
#    define OPCODE_LDPTR_W           0x24000000
#    define OPCODE_STPTR_W           0x25000000
#    define OPCODE_LDPTR_D           0x26000000
#    define OPCODE_STPTR_D           0x27000000
#    define OPCODE_LDX_B             0x38000000
#    define OPCODE_LDX_H             0x38040000
#    define OPCODE_LDX_W             0x38080000
#    define OPCODE_LDX_D             0x380c0000
#    define OPCODE_STX_B             0x38100000
#    define OPCODE_STX_H             0x38140000
#    define OPCODE_STX_W             0x38180000
#    define OPCODE_STX_D             0x381c0000
#    define OPCODE_LDX_BU            0x38200000
#    define OPCODE_LDX_HU            0x38240000
#    define OPCODE_LDX_WU            0x38280000

/*FP and LSX loads/stores, plus GPR<->FPR moves.*/
#    define OPCODE_FLD_S             0x2b000000
#    define OPCODE_FLD_D             0x2b800000
#    define OPCODE_FST_S             0x2b400000
#    define OPCODE_FST_D             0x2bc00000
#    define OPCODE_FLDX_S            0x38300000
#    define OPCODE_FLDX_D            0x38340000
#    define OPCODE_FSTX_S            0x38380000
#    define OPCODE_FSTX_D            0x383c0000
#    define OPCODE_VLD               0x2c000000
#    define OPCODE_VST               0x2c400000
#    define OPCODE_VLDX              0x38400000
#    define OPCODE_VSTX              0x38440000
#    define OPCODE_XVLD              0x2c800000
#    define OPCODE_XVST              0x2cc00000
#    define OPCODE_XVLDX             0x38480000
#    define OPCODE_XVSTX             0x384c0000
#    define OPCODE_XVREPLGR2VR_B     0x769f0000
#    define OPCODE_XVREPLGR2VR_H     0x769f0400
#    define OPCODE_XVREPLGR2VR_W     0x769f0800
#    define OPCODE_XVREPLGR2VR_D     0x769f0c00
#    define OPCODE_XVPICKEV_D        0x751f8000
#    define OPCODE_XVPICKOD_D        0x75218000
#    define OPCODE_XVAND_V           0x75260000
#    define OPCODE_XVOR_V            0x75268000
#    define OPCODE_XVXOR_V           0x75270000
#    define OPCODE_XVSETEQZ_V        0x769c9800
#    define OPCODE_XVSETNEZ_V        0x769c9c00
#    define OPCODE_XVPERMI_D         0x77e80000
#    define OPCODE_VPICKEV_D         0x711f8000
#    define OPCODE_VPICKOD_D         0x71218000
#    define OPCODE_VAND_V            0x71260000
#    define OPCODE_VOR_V             0x71268000
#    define OPCODE_VXOR_V            0x71270000
#    define OPCODE_VSETEQZ_V         0x729c9800
#    define OPCODE_VSETNEZ_V         0x729c9c00
#    define OPCODE_MOVGR2FR_W        0x0114a400
#    define OPCODE_MOVGR2FR_D        0x0114a800
#    define OPCODE_MOVFR2GR_S        0x0114b400
#    define OPCODE_MOVFR2GR_D        0x0114b800

/*Scalar FP arithmetic / conversion / compare (D-form). Encodings per
  Vol1 FP chapter, cross-checked binutils loongarch-opc.c vs qemu
  insns.decode; field layout is fd=[4:0], fj=[9:5], fk=[14:10] like the
  GPR 3R forms. FCMP takes fcond at [18:15] and the FCC destination at
  [2:0] (mask 0xffff8018).*/
#    define OPCODE_FADD_S            0x01008000
#    define OPCODE_FADD_D            0x01010000
#    define OPCODE_FSUB_D            0x01030000
#    define OPCODE_FMUL_D            0x01050000
#    define OPCODE_FDIV_D            0x01070000
#    define OPCODE_FNMSUB_D          0x08e00000
#    define OPCODE_FSEL              0x0d000000
#    define OPCODE_FABS_D            0x01140800
#    define OPCODE_FNEG_D            0x01141800
#    define OPCODE_FCLASS_D          0x01143800
#    define OPCODE_FSQRT_D           0x01144800
#    define OPCODE_FMOV_D            0x01149800
#    define OPCODE_MOVGR2FCSR        0x0114c000
#    define OPCODE_MOVFCSR2GR        0x0114c800
#    define OPCODE_FCVT_S_D          0x01191800
#    define OPCODE_FCVT_D_S          0x01192400
#    define OPCODE_FTINTRM_W_D       0x011a0800
#    define OPCODE_FTINTRP_W_D       0x011a4800
#    define OPCODE_FTINTRZ_W_D       0x011a8800
#    define OPCODE_FTINTRNE_W_D      0x011ac800
#    define OPCODE_FTINTRM_L_D       0x011a2800
#    define OPCODE_FTINTRP_L_D       0x011a6800
#    define OPCODE_FTINTRZ_L_D       0x011aa800
#    define OPCODE_FTINTRNE_L_D      0x011ae800
#    define OPCODE_FFINT_D_W         0x011d2000
#    define OPCODE_FFINT_D_L         0x011d2800
#    define OPCODE_FCMP_D            0x0c200000
#    define OPCODE_MOVCF2GR          0x0114dc00
#    define OPCODE_MOVGR2CF          0x0114d800

/*vori.b vd, vj, 0 - the LA64 register-register FP/vector move (LA64 has
  no fmov; the f regs alias the low 64 bits of the v regs).*/
#    define OPCODE_VORI_B            0x73d40000

#    define OPCODE_NOP               0x03400000

/*Branch offsets are byte deltas; SK16 fields hold delta>>2 in bits
  [25:10], BCEQZ/BCNEZ split 21-bit delta>>2 across [25:10] and [4:0],
  B/BL split 26-bit delta>>2 across [25:10] and [9:0].*/
#    define BR16(x)                  ((((x) >> 2) & 0xffff) << 10)
#    define BR21(x)                  (((((x) >> 2) & 0xffff) << 10) | (((x) >> 18) & 0x1f))
#    define BR26(x)                  (((((x) >> 2) & 0xffff) << 10) | (((x) >> 18) & 0x3ff))

/*Invert a DJSk16 condition: BEQ<->BNE, BLT<->BGE, BLTU<->BGEU all differ
  in bit 26.*/
#    define BRANCH_INVERT(op)        ((op) ^ 0x04000000)

/*Signed 12-bit si12 displacement range: -2048..2047 (negative offsets
  allowed, unlike arm64's unsigned imm12).*/
#define IN_RANGE_SI12(off)  ((off) >= -0x800 && (off) <= 0x7ff)
/*ldptr/stptr displacement: signed 16-bit byte range, 4-aligned.*/
#define IN_RANGE_LDPTR(off) (!(((off) &3)) && (off) >= -0x8000 && (off) <= 0x7ffc)

/*SK16 conditional branch range: +-128 KiB, 4-aligned.*/
static inline int
can_branch_sk16(const uint8_t *src_insn_addr, const void *dst)
{
    intptr_t offset = (intptr_t) dst - (intptr_t) src_insn_addr;

    if (offset & 3)
        return 0;
    return offset >= -(1 << 17) && offset <= ((1 << 17) - 4);
}

/*SK21 FCC conditional branch range (bceqz/bcnez): +-4 MiB, 4-aligned.*/
static inline int
can_branch_sk21(const uint8_t *src_insn_addr, const void *dst)
{
    intptr_t offset = (intptr_t) dst - (intptr_t) src_insn_addr;

    if (offset & 3)
        return 0;
    return offset >= -(1 << 22) && offset <= ((1 << 22) - 4);
}

static void codegen_allocate_new_block(codeblock_t *block);
static inline uint32_t br26_packed(intptr_t offset);

static inline void
codegen_addlong(codeblock_t *block, uint32_t val)
{
    if (block_pos >= (BLOCK_MAX - 4))
        codegen_allocate_new_block(block);
    *(uint32_t *) &block_write_data[block_pos] = val;
    block_pos += 4;
}

static void
codegen_allocate_new_block(codeblock_t *block)
{
    /*Current block is full. Allocate a new block*/
    struct mem_block_t *new_block = codegen_allocator_allocate(block->head_mem_block, get_block_nr(block));
    uint8_t            *new_ptr   = codeblock_allocator_get_ptr(new_block);
    uint8_t            *jump_src  = &block_write_data[block_pos];
    intptr_t            offset    = (uintptr_t) new_ptr - (uintptr_t) jump_src;

    if (!codegen_allocator_can_branch_imm26(jump_src, new_ptr))
        fatal("codegen_allocate_new_block - offset out of range %" PRIxPTR "\n", (uintptr_t) offset);
    /*Add a jump instruction to the new block. B takes the 26-bit layout
      (imm[15:0] at bits[25:10], imm[25:16] at bits[9:0]); BR16 packs a
      16-bit conditional-branch field, so any bridge offset >= 256KB
      (recycled continuation slots can sit megabytes away) is truncated
      and the jump lands in never-allocated JIT memory -> SIGILL. */
    *(uint32_t *) &block_write_data[block_pos] = OPCODE_B | br26_packed(offset);

    /*Set write address to start of new block*/
    block_pos        = 0;
    block_write_data = new_ptr;
}

void
codegen_alloc(codeblock_t *block, int size)
{
    if (block_pos >= (BLOCK_MAX - size))
        codegen_allocate_new_block(block);
}

/*Raw immediate encoders.*/

void
host_loong64_ANDI(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data)
{
    codegen_addlong(block, OPCODE_ANDI | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
}
void
host_loong64_ORI(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data)
{
    codegen_addlong(block, OPCODE_ORI | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
}
void
host_loong64_ADDI_W(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data)
{
    codegen_addlong(block, OPCODE_ADDI_W | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
}
void
host_loong64_ADDI_D(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data)
{
    codegen_addlong(block, OPCODE_ADDI_D | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
}
void
host_loong64_LU12I_W(codeblock_t *block, int dst_reg, uint32_t imm_data)
{
    codegen_addlong(block, OPCODE_LU12I_W | Rd(dst_reg) | IMM20(imm_data));
}
void
host_loong64_LU32I_D(codeblock_t *block, int dst_reg, uint32_t imm_data)
{
    codegen_addlong(block, OPCODE_LU32I_D | Rd(dst_reg) | IMM20(imm_data));
}
void
host_loong64_LU52I_D(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data)
{
    codegen_addlong(block, OPCODE_LU52I_D | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
}
void
host_loong64_PCALAU12I(codeblock_t *block, int dst_reg, int32_t imm_data)
{
    codegen_addlong(block, OPCODE_PCALAU12I | Rd(dst_reg) | IMM20(imm_data));
}
uint32_t *
host_loong64_PCADDI_(codeblock_t *block, int dst_reg)
{
    codegen_alloc(block, 4);
    codegen_addlong(block, OPCODE_PCADDI | Rd(dst_reg));
    return (uint32_t *) &block_write_data[block_pos - 4];
}
void
host_loong64_pcaddi_set_offset(uint32_t *opcode, void *dest)
{
    intptr_t offset = (intptr_t) dest - (intptr_t) opcode;

    if ((offset & 3) || (offset < -(1 << 21)) || (offset >= (1 << 21)))
        fatal("host_loong64_pcaddi_set_offset - offset out of range %" PRIdPTR "\n", offset);
    *opcode = (*opcode & 0xfe00001fu) | IMM20(offset >> 2);
}

/*Moves / field ops.*/

void
host_loong64_MOV_REG(codeblock_t *block, int dst_reg, int src_reg)
{
    if (dst_reg != src_reg)
        codegen_addlong(block, OPCODE_OR | Rd(dst_reg) | Rj(src_reg) | Rk(REG_ZERO));
}
void
host_loong64_MOV_W(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_addlong(block, OPCODE_ADDI_W | Rd(dst_reg) | Rj(src_reg) | IMM12(0));
}
void
host_loong64_BFI_W(codeblock_t *block, int dst_reg, int src_reg, int lsb, int width)
{
    if (width < 1 || lsb < 0 || lsb + width > 32)
        fatal("host_loong64_BFI_W - bad field lsb=%i width=%i\n", lsb, width);
    codegen_addlong(block, OPCODE_BSTRINS_W | Rd(dst_reg) | Rj(src_reg) | BSTR_MSB_W(lsb + width - 1) | BSTR_LSB_W(lsb));
}
void
host_loong64_BFI_D(codeblock_t *block, int dst_reg, int src_reg, int lsb, int width)
{
    if (width < 1 || lsb < 0 || lsb + width > 64)
        fatal("host_loong64_BFI_D - bad field lsb=%i width=%i\n", lsb, width);
    codegen_addlong(block, OPCODE_BSTRINS_D | Rd(dst_reg) | Rj(src_reg) | BSTR_MSB_D(lsb + width - 1) | BSTR_LSB_D(lsb));
}
void
host_loong64_UBFX_D(codeblock_t *block, int dst_reg, int src_reg, int lsb, int width)
{
    if (width < 1 || lsb < 0 || lsb + width > 64)
        fatal("host_loong64_UBFX_D - bad field lsb=%i width=%i\n", lsb, width);
    codegen_addlong(block, OPCODE_BSTRPICK_D | Rd(dst_reg) | Rj(src_reg) | BSTR_MSB_D(lsb + width - 1) | BSTR_LSB_D(lsb));
}
void
host_loong64_SEXT_B(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_addlong(block, OPCODE_EXT_W_B | Rd(dst_reg) | Rj(src_reg));
}
void
host_loong64_SEXT_H(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_addlong(block, OPCODE_EXT_W_H | Rd(dst_reg) | Rj(src_reg));
}
void
host_loong64_CLZ_W(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_addlong(block, OPCODE_CLZ_W | Rd(dst_reg) | Rj(src_reg));
}
void
host_loong64_CTZ_W(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_addlong(block, OPCODE_CTZ_W | Rd(dst_reg) | Rj(src_reg));
}
void
host_loong64_REVB_2W(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_addlong(block, OPCODE_REVB_2W | Rd(dst_reg) | Rj(src_reg));
}

/*Integer ALU.*/

void
host_loong64_ADD_W_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_ADD_W | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_SUB_W_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_SUB_W | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_ADDX_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_ADD_D | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_SUBX_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_SUB_D | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_ALSL_D(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg, int shift)
{
    if (shift < 1 || shift > 4)
        fatal("host_loong64_ALSL_D - bad shift %i\n", shift);
    codegen_addlong(block, OPCODE_ALSL_D | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg) | ALSL_SA2(shift));
}
void
host_loong64_AND_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_AND | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_OR_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_OR | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_XOR_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_XOR | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
/*slt/sltu operate on the full 64-bit registers - callers must canonicalise
  32-bit operands first (sext.w / bstrpick.d).*/
void
host_loong64_SLT(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_SLT | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_SLTU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_SLTU | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_SLTI(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data)
{
    codegen_addlong(block, OPCODE_SLTI | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
}
void
host_loong64_SLTUI(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data)
{
    codegen_addlong(block, OPCODE_SLTUI | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
}
void
host_loong64_MASKEQZ(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_MASKEQZ | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_MASKNEZ(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_MASKNEZ | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_MUL_W(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_MUL_W | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_MULH_W(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_MULH_W | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_MULH_WU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_MULH_WU | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_MULW_D_W(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_MULW_D_W | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_DIV_D(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_DIV_D | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_DIV_DU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_DIV_DU | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_DIV_WU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_DIV_WU | Rd(dst_reg) | Rj(src_a_reg) | Rk(src_b_reg));
}

void
host_loong64_ADD_W_IMM(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data)
{
    int64_t imm = (int32_t) imm_data;

    if (!imm)
        host_loong64_MOV_W(block, dst_reg, src_reg);
    else if (imm >= -0x800 && imm <= 0x7ff)
        codegen_addlong(block, OPCODE_ADDI_W | Rd(dst_reg) | Rj(src_reg) | IMM12(imm));
    else {
        host_loong64_mov_imm_w(block, REG_TEMP2, imm_data);
        codegen_addlong(block, OPCODE_ADD_W | Rd(dst_reg) | Rj(src_reg) | Rk(REG_TEMP2));
    }
}
void
host_loong64_SUB_W_IMM(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data)
{
    int64_t imm = (int32_t) imm_data;

    if (!imm)
        host_loong64_MOV_W(block, dst_reg, src_reg);
    else if (imm >= -0x7ff && imm <= 0x800)
        codegen_addlong(block, OPCODE_ADDI_W | Rd(dst_reg) | Rj(src_reg) | IMM12(-imm));
    else {
        host_loong64_mov_imm_w(block, REG_TEMP2, imm_data);
        codegen_addlong(block, OPCODE_SUB_W | Rd(dst_reg) | Rj(src_reg) | Rk(REG_TEMP2));
    }
}
void
host_loong64_ADDX_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data)
{
    if (!imm_data)
        host_loong64_MOV_REG(block, dst_reg, src_reg);
    else if ((int64_t) imm_data >= -0x800 && (int64_t) imm_data <= 0x7ff)
        codegen_addlong(block, OPCODE_ADDI_D | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
    else {
        host_loong64_mov_imm(block, REG_TEMP2, imm_data);
        codegen_addlong(block, OPCODE_ADD_D | Rd(dst_reg) | Rj(src_reg) | Rk(REG_TEMP2));
    }
}
void
host_loong64_SUBX_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data)
{
    int64_t imm = (int64_t) imm_data;

    if (!imm)
        host_loong64_MOV_REG(block, dst_reg, src_reg);
    else if (imm >= -0x7ff && imm <= 0x800)
        codegen_addlong(block, OPCODE_ADDI_D | Rd(dst_reg) | Rj(src_reg) | IMM12(-imm));
    else {
        host_loong64_mov_imm(block, REG_TEMP2, imm_data);
        codegen_addlong(block, OPCODE_SUB_D | Rd(dst_reg) | Rj(src_reg) | Rk(REG_TEMP2));
    }
}
void
host_loong64_AND_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data)
{
    if (imm_data <= 0xfff)
        host_loong64_ANDI(block, dst_reg, src_reg, (uint32_t) imm_data);
    else {
        host_loong64_mov_imm(block, REG_TEMP2, imm_data);
        host_loong64_AND_REG(block, dst_reg, src_reg, REG_TEMP2);
    }
}
void
host_loong64_OR_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data)
{
    if (imm_data <= 0xfff)
        host_loong64_ORI(block, dst_reg, src_reg, (uint32_t) imm_data);
    else {
        host_loong64_mov_imm(block, REG_TEMP2, imm_data);
        host_loong64_OR_REG(block, dst_reg, src_reg, REG_TEMP2);
    }
}
void
host_loong64_XOR_IMM(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data)
{
    if (imm_data <= 0xfff)
        codegen_addlong(block, OPCODE_XORI | Rd(dst_reg) | Rj(src_reg) | IMM12(imm_data));
    else {
        host_loong64_mov_imm_w(block, REG_TEMP2, imm_data);
        host_loong64_XOR_REG(block, dst_reg, src_reg, REG_TEMP2);
    }
}

/*Shifts.*/

void
host_loong64_SHL_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 31)
        fatal("host_loong64_SHL_W_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_SLLI_W | Rd(dst_reg) | Rj(src_reg) | UIMM10_5(shift));
}
void
host_loong64_SHR_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 31)
        fatal("host_loong64_SHR_W_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_SRLI_W | Rd(dst_reg) | Rj(src_reg) | UIMM10_5(shift));
}
void
host_loong64_SAR_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 31)
        fatal("host_loong64_SAR_W_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_SRAI_W | Rd(dst_reg) | Rj(src_reg) | UIMM10_5(shift));
}
void
host_loong64_SHL_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 63)
        fatal("host_loong64_SHL_D_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_SLLI_D | Rd(dst_reg) | Rj(src_reg) | UIMM10_6(shift));
}
void
host_loong64_SHR_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 63)
        fatal("host_loong64_SHR_D_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_SRLI_D | Rd(dst_reg) | Rj(src_reg) | UIMM10_6(shift));
}
void
host_loong64_SAR_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 63)
        fatal("host_loong64_SAR_D_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_SRAI_D | Rd(dst_reg) | Rj(src_reg) | UIMM10_6(shift));
}

void
host_loong64_SHL_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_SLL_W | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_SHR_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_SRL_W | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_SAR_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_SRA_W | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_SHL_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_SLL_D | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_SHR_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_SRL_D | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_SAR_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_SRA_D | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}

/*Register rotates (rotr.w/d take rk[4:0] - matching x86's 5-bit count mask
  for the 32-bit forms; the shift uops are only emitted with counts 1..31).*/
void
host_loong64_ROTR_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_ROTR_W | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_ROTR_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_ROTR_D | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_ROTR_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 1 || shift > 31)
        fatal("host_loong64_ROTR_W_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_ROTRI_W | Rd(dst_reg) | Rj(src_reg) | UIMM10_5(shift));
}
void
host_loong64_ROTR_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 1 || shift > 63)
        fatal("host_loong64_ROTR_D_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_ROTRI_D | Rd(dst_reg) | Rj(src_reg) | UIMM10_6(shift));
}

/*LBT x86 extension ops (emitted only when loong64_has_lbt_x86).*/

void
host_loong64_ROTR_B_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_ROTR_B | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_ROTR_H_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_ROTR_H | Rd(dst_reg) | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_ROTR_B_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 7)
        fatal("host_loong64_ROTR_B_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_ROTRI_B | Rd(dst_reg) | Rj(src_reg) | ((uint32_t) shift << 10));
}
void
host_loong64_ROTR_H_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift)
{
    if (shift < 0 || shift > 15)
        fatal("host_loong64_ROTR_H_IMM - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_ROTRI_H | Rd(dst_reg) | Rj(src_reg) | ((uint32_t) shift << 10));
}

void
host_loong64_X86ADD_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86ADD_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86ADD_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86ADD_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86ADD_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86ADD_W | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86ADC_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86ADC_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86ADC_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86ADC_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86ADC_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86ADC_W | Rj(src_a_reg) | Rk(src_b_reg));
}

void
host_loong64_X86SUB_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86SUB_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86SUB_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86SUB_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86SUB_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86SUB_W | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86SBC_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86SBC_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86SBC_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86SBC_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86SBC_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86SBC_W | Rj(src_a_reg) | Rk(src_b_reg));
}

void
host_loong64_X86INC_B(codeblock_t *block, int src_reg)
{
    codegen_addlong(block, OPCODE_X86INC_B | Rj(src_reg));
}
void
host_loong64_X86INC_H(codeblock_t *block, int src_reg)
{
    codegen_addlong(block, OPCODE_X86INC_H | Rj(src_reg));
}
void
host_loong64_X86INC_W(codeblock_t *block, int src_reg)
{
    codegen_addlong(block, OPCODE_X86INC_W | Rj(src_reg));
}
void
host_loong64_X86DEC_B(codeblock_t *block, int src_reg)
{
    codegen_addlong(block, OPCODE_X86DEC_B | Rj(src_reg));
}
void
host_loong64_X86DEC_H(codeblock_t *block, int src_reg)
{
    codegen_addlong(block, OPCODE_X86DEC_H | Rj(src_reg));
}
void
host_loong64_X86DEC_W(codeblock_t *block, int src_reg)
{
    codegen_addlong(block, OPCODE_X86DEC_W | Rj(src_reg));
}

void
host_loong64_X86AND_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86AND_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86AND_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86AND_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86AND_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86AND_W | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86OR_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86OR_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86OR_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86OR_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86OR_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86OR_W | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86XOR_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86XOR_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86XOR_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86XOR_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86XOR_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86XOR_W | Rj(src_a_reg) | Rk(src_b_reg));
}

void
host_loong64_X86SLL_B(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SLL_B | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SLL_H(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SLL_H | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SLL_W(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SLL_W | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SRL_B(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SRL_B | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SRL_H(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SRL_H | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SRL_W(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SRL_W | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SRA_B(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SRA_B | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SRA_H(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SRA_H | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86SRA_W(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86SRA_W | Rj(src_reg) | Rk(shift_reg));
}

void
host_loong64_X86ROTL_B(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86ROTL_B | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86ROTL_H(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86ROTL_H | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86ROTL_W(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86ROTL_W | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86ROTR_B(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86ROTR_B | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86ROTR_H(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86ROTR_H | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86ROTR_W(codeblock_t *block, int src_reg, int shift_reg)
{
    codegen_addlong(block, OPCODE_X86ROTR_W | Rj(src_reg) | Rk(shift_reg));
}
void
host_loong64_X86ROTLI_B(codeblock_t *block, int src_reg, int shift)
{
    if (shift < 0 || shift > 7)
        fatal("host_loong64_X86ROTLI_B - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_X86ROTLI_B | Rj(src_reg) | ((uint32_t) shift << 10));
}
void
host_loong64_X86ROTLI_H(codeblock_t *block, int src_reg, int shift)
{
    if (shift < 0 || shift > 15)
        fatal("host_loong64_X86ROTLI_H - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_X86ROTLI_H | Rj(src_reg) | ((uint32_t) shift << 10));
}
void
host_loong64_X86ROTLI_W(codeblock_t *block, int src_reg, int shift)
{
    if (shift < 0 || shift > 31)
        fatal("host_loong64_X86ROTLI_W - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_X86ROTLI_W | Rj(src_reg) | ((uint32_t) shift << 10));
}
void
host_loong64_X86ROTRI_B(codeblock_t *block, int src_reg, int shift)
{
    if (shift < 0 || shift > 7)
        fatal("host_loong64_X86ROTRI_B - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_X86ROTRI_B | Rj(src_reg) | ((uint32_t) shift << 10));
}
void
host_loong64_X86ROTRI_H(codeblock_t *block, int src_reg, int shift)
{
    if (shift < 0 || shift > 15)
        fatal("host_loong64_X86ROTRI_H - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_X86ROTRI_H | Rj(src_reg) | ((uint32_t) shift << 10));
}
void
host_loong64_X86ROTRI_W(codeblock_t *block, int src_reg, int shift)
{
    if (shift < 0 || shift > 31)
        fatal("host_loong64_X86ROTRI_W - shift %i out of range\n", shift);
    codegen_addlong(block, OPCODE_X86ROTRI_W | Rj(src_reg) | ((uint32_t) shift << 10));
}

void
host_loong64_X86MUL_B(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86MUL_B | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86MUL_H(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86MUL_H | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86MUL_W(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86MUL_W | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86MUL_BU(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86MUL_BU | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86MUL_HU(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86MUL_HU | Rj(src_a_reg) | Rk(src_b_reg));
}
void
host_loong64_X86MUL_WU(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    codegen_addlong(block, OPCODE_X86MUL_WU | Rj(src_a_reg) | Rk(src_b_reg));
}

void
host_loong64_X86MFFLAG(codeblock_t *block, int dst_reg, int mask)
{
    if (mask < 0 || mask > 0xff)
        fatal("host_loong64_X86MFFLAG - mask %i out of range\n", mask);
    codegen_addlong(block, OPCODE_X86MFFLAG | Rd(dst_reg) | ((uint32_t) mask << 10));
}
void
host_loong64_X86MTFLAG(codeblock_t *block, int src_reg, int mask)
{
    if (mask < 0 || mask > 0xff)
        fatal("host_loong64_X86MTFLAG - mask %i out of range\n", mask);
    /*x86mtflag encodes its source GPR in the rd field (r0:5).*/
    codegen_addlong(block, OPCODE_X86MTFLAG | Rd(src_reg) | ((uint32_t) mask << 10));
}

void
host_loong64_SETX86J(codeblock_t *block, int dst_reg, int cond)
{
    if (cond < 0 || cond > 15)
        fatal("host_loong64_SETX86J - cond %i out of range\n", cond);
    codegen_addlong(block, OPCODE_SETX86J | Rd(dst_reg) | ((uint32_t) cond << 10));
}

/*Loads / stores.*/

/*Selects si12, ldptr/stptr (4-aligned +-32 KiB) or mov_imm+add+ldx/stx.
  op_ldptr is 0 for the access sizes ldptr does not cover (b/h, and unsigned
  32-bit loads since ldptr.w sign-extends).*/
static void
emit_ld_gpr(codeblock_t *block, int op_si12, int op_ldptr, int op_ldx, int dst_reg, int base_reg, int64_t offset)
{
    if (IN_RANGE_SI12(offset)) {
        codegen_addlong(block, op_si12 | Rd(dst_reg) | Rj(base_reg) | IMM12(offset));
    } else if (op_ldptr && IN_RANGE_LDPTR(offset)) {
        codegen_addlong(block, op_ldptr | Rd(dst_reg) | Rj(base_reg) | IMM14_LDPT(offset >> 2));
    } else {
        host_loong64_mov_imm(block, REG_TEMP2, (uint64_t) offset);
        codegen_addlong(block, OPCODE_ADD_D | Rd(REG_TEMP2) | Rj(REG_TEMP2) | Rk(base_reg));
        codegen_addlong(block, op_ldx | Rd(dst_reg) | Rj(REG_TEMP2) | Rk(REG_ZERO));
    }
}

static void
emit_st_gpr(codeblock_t *block, int op_si12, int op_stptr, int op_stx, int src_reg, int base_reg, int64_t offset)
{
    if (IN_RANGE_SI12(offset)) {
        codegen_addlong(block, op_si12 | Rd(src_reg) | Rj(base_reg) | IMM12(offset));
    } else if (op_stptr && IN_RANGE_LDPTR(offset)) {
        codegen_addlong(block, op_stptr | Rd(src_reg) | Rj(base_reg) | IMM14_LDPT(offset >> 2));
    } else {
        host_loong64_mov_imm(block, REG_TEMP2, (uint64_t) offset);
        codegen_addlong(block, OPCODE_ADD_D | Rd(REG_TEMP2) | Rj(REG_TEMP2) | Rk(base_reg));
        codegen_addlong(block, op_stx | Rd(src_reg) | Rj(REG_TEMP2) | Rk(REG_ZERO));
    }
}

void
host_loong64_LDRB_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_ld_gpr(block, OPCODE_LD_BU, 0, OPCODE_LDX_BU, dst_reg, base_reg, offset);
}
void
host_loong64_LDRSB_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_ld_gpr(block, OPCODE_LD_B, 0, OPCODE_LDX_B, dst_reg, base_reg, offset);
}
void
host_loong64_LDRH_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_ld_gpr(block, OPCODE_LD_HU, 0, OPCODE_LDX_HU, dst_reg, base_reg, offset);
}
void
host_loong64_LDRSH_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_ld_gpr(block, OPCODE_LD_H, 0, OPCODE_LDX_H, dst_reg, base_reg, offset);
}
void
host_loong64_LDR_W_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    /*ldptr.w sign-extends to 64 bits; do not use it for zero-extending loads.*/
    emit_ld_gpr(block, OPCODE_LD_WU, 0, OPCODE_LDX_WU, dst_reg, base_reg, offset);
}
void
host_loong64_LDRSW_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_ld_gpr(block, OPCODE_LD_W, OPCODE_LDPTR_W, OPCODE_LDX_W, dst_reg, base_reg, offset);
}
void
host_loong64_LDRX_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_ld_gpr(block, OPCODE_LD_D, OPCODE_LDPTR_D, OPCODE_LDX_D, dst_reg, base_reg, offset);
}

void
host_loong64_LDRB_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_LDX_BU | Rd(dst_reg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_LDRH_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_LDX_HU | Rd(dst_reg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_LDR_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_LDX_WU | Rd(dst_reg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_LDRX_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_LDX_D | Rd(dst_reg) | Rj(base_reg) | Rk(offset_reg));
}

void
host_loong64_STRB_IMM(codeblock_t *block, int src_reg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 1);
    emit_st_gpr(block, OPCODE_ST_B, 0, OPCODE_STX_B, src_reg, base_reg, offset);
}
void
host_loong64_STRH_IMM(codeblock_t *block, int src_reg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 2);
    emit_st_gpr(block, OPCODE_ST_H, 0, OPCODE_STX_H, src_reg, base_reg, offset);
}
void
host_loong64_STR_W_IMM(codeblock_t *block, int src_reg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 4);
    emit_st_gpr(block, OPCODE_ST_W, OPCODE_STPTR_W, OPCODE_STX_W, src_reg, base_reg, offset);
}
void
host_loong64_STRX_IMM(codeblock_t *block, int src_reg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 8);
    emit_st_gpr(block, OPCODE_ST_D, OPCODE_STPTR_D, OPCODE_STX_D, src_reg, base_reg, offset);
}

void
host_loong64_STRB_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_STX_B | Rd(src_reg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_STRH_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_STX_H | Rd(src_reg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_STR_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_STX_W | Rd(src_reg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_STRX_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_STX_D | Rd(src_reg) | Rj(base_reg) | Rk(offset_reg));
}

/*FP/LSX immediate loads and stores: si12 directly, or materialise the
  offset into REG_TEMP2 and use the indexed fldx/fstx/vldx/vstx form.*/
static void
emit_fp_ldst(codeblock_t *block, int op_si12, int op_idx, int freg, int base_reg, int64_t offset)
{
    if (IN_RANGE_SI12(offset)) {
        codegen_addlong(block, op_si12 | Rd(freg) | Rj(base_reg) | IMM12(offset));
    } else {
        host_loong64_mov_imm(block, REG_TEMP2, (uint64_t) offset);
        codegen_addlong(block, op_idx | Rd(freg) | Rj(base_reg) | Rk(REG_TEMP2));
    }
}

void
host_loong64_FLD_S_IMM(codeblock_t *block, int dst_freg, int base_reg, int offset)
{
    emit_fp_ldst(block, OPCODE_FLD_S, OPCODE_FLDX_S, dst_freg, base_reg, offset);
}
void
host_loong64_FLD_D_IMM(codeblock_t *block, int dst_freg, int base_reg, int offset)
{
    emit_fp_ldst(block, OPCODE_FLD_D, OPCODE_FLDX_D, dst_freg, base_reg, offset);
}
void
host_loong64_FST_S_IMM(codeblock_t *block, int src_freg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 4);
    emit_fp_ldst(block, OPCODE_FST_S, OPCODE_FSTX_S, src_freg, base_reg, offset);
}
void
host_loong64_FST_D_IMM(codeblock_t *block, int src_freg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 8);
    emit_fp_ldst(block, OPCODE_FST_D, OPCODE_FSTX_D, src_freg, base_reg, offset);
}

void
host_loong64_FLD_S_REG(codeblock_t *block, int dst_freg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_FLDX_S | Rd(dst_freg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_FLD_D_REG(codeblock_t *block, int dst_freg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_FLDX_D | Rd(dst_freg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_FST_S_REG(codeblock_t *block, int src_freg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_FSTX_S | Rd(src_freg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_FST_D_REG(codeblock_t *block, int src_freg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_FSTX_D | Rd(src_freg) | Rj(base_reg) | Rk(offset_reg));
}

void
host_loong64_VLD_IMM(codeblock_t *block, int dst_vreg, int base_reg, int offset)
{
    emit_fp_ldst(block, OPCODE_VLD, OPCODE_VLDX, dst_vreg, base_reg, offset);
}
void
host_loong64_VST_IMM(codeblock_t *block, int src_vreg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 16);
    emit_fp_ldst(block, OPCODE_VST, OPCODE_VSTX, src_vreg, base_reg, offset);
}
void
host_loong64_VLD_REG(codeblock_t *block, int dst_vreg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_VLDX | Rd(dst_vreg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_VST_REG(codeblock_t *block, int src_vreg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_VSTX | Rd(src_vreg) | Rj(base_reg) | Rk(offset_reg));
}

void
host_loong64_XVLD_IMM(codeblock_t *block, int dst_xreg, int base_reg, int offset)
{
    emit_fp_ldst(block, OPCODE_XVLD, OPCODE_XVLDX, dst_xreg, base_reg, offset);
}
void
host_loong64_XVST_IMM(codeblock_t *block, int src_xreg, int base_reg, int offset)
{
    if (base_reg == REG_CPUSTATE)
        codegen_link_store(block, offset, 32);
    emit_fp_ldst(block, OPCODE_XVST, OPCODE_XVSTX, src_xreg, base_reg, offset);
}
void
host_loong64_XVLD_REG(codeblock_t *block, int dst_xreg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_XVLDX | Rd(dst_xreg) | Rj(base_reg) | Rk(offset_reg));
}
void
host_loong64_XVST_REG(codeblock_t *block, int src_xreg, int base_reg, int offset_reg)
{
    codegen_addlong(block, OPCODE_XVSTX | Rd(src_xreg) | Rj(base_reg) | Rk(offset_reg));
}

void
host_loong64_XVREPLGR2VR_B(codeblock_t *block, int dst_xreg, int src_greg)
{
    codegen_addlong(block, OPCODE_XVREPLGR2VR_B | Rd(dst_xreg) | Rj(src_greg));
}
void
host_loong64_XVREPLGR2VR_H(codeblock_t *block, int dst_xreg, int src_greg)
{
    codegen_addlong(block, OPCODE_XVREPLGR2VR_H | Rd(dst_xreg) | Rj(src_greg));
}
void
host_loong64_XVREPLGR2VR_W(codeblock_t *block, int dst_xreg, int src_greg)
{
    codegen_addlong(block, OPCODE_XVREPLGR2VR_W | Rd(dst_xreg) | Rj(src_greg));
}
void
host_loong64_XVREPLGR2VR_D(codeblock_t *block, int dst_xreg, int src_greg)
{
    codegen_addlong(block, OPCODE_XVREPLGR2VR_D | Rd(dst_xreg) | Rj(src_greg));
}

void
host_loong64_XVAND_V(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg)
{
    codegen_addlong(block, OPCODE_XVAND_V | Rd(dst_xreg) | Rj(src_a_xreg) | Rk(src_b_xreg));
}
void
host_loong64_XVOR_V(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg)
{
    codegen_addlong(block, OPCODE_XVOR_V | Rd(dst_xreg) | Rj(src_a_xreg) | Rk(src_b_xreg));
}
void
host_loong64_XVXOR_V(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg)
{
    codegen_addlong(block, OPCODE_XVXOR_V | Rd(dst_xreg) | Rj(src_a_xreg) | Rk(src_b_xreg));
}
void
host_loong64_XVPICKEV_D(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg)
{
    codegen_addlong(block, OPCODE_XVPICKEV_D | Rd(dst_xreg) | Rj(src_a_xreg) | Rk(src_b_xreg));
}
void
host_loong64_XVPICKOD_D(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg)
{
    codegen_addlong(block, OPCODE_XVPICKOD_D | Rd(dst_xreg) | Rj(src_a_xreg) | Rk(src_b_xreg));
}
void
host_loong64_XVPERMI_D(codeblock_t *block, int dst_xreg, int src_xreg, int imm)
{
    if (imm < 0 || imm > 0xff)
        fatal("host_loong64_XVPERMI_D - imm %i out of range\n", imm);
    codegen_addlong(block, OPCODE_XVPERMI_D | Rd(dst_xreg) | Rj(src_xreg) | ((uint32_t) imm << 10));
}
void
host_loong64_XVSETEQZ_V(codeblock_t *block, int dst_fcc, int src_xreg)
{
    if (dst_fcc < 0 || dst_fcc > 7)
        fatal("host_loong64_XVSETEQZ_V - bad FCC %i\n", dst_fcc);
    codegen_addlong(block, OPCODE_XVSETEQZ_V | Rd(dst_fcc) | Rj(src_xreg));
}
void
host_loong64_XVSETNEZ_V(codeblock_t *block, int dst_fcc, int src_xreg)
{
    if (dst_fcc < 0 || dst_fcc > 7)
        fatal("host_loong64_XVSETNEZ_V - bad FCC %i\n", dst_fcc);
    codegen_addlong(block, OPCODE_XVSETNEZ_V | Rd(dst_fcc) | Rj(src_xreg));
}

void
host_loong64_VAND_V(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg)
{
    codegen_addlong(block, OPCODE_VAND_V | Rd(dst_vreg) | Rj(src_a_vreg) | Rk(src_b_vreg));
}
void
host_loong64_VOR_V(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg)
{
    codegen_addlong(block, OPCODE_VOR_V | Rd(dst_vreg) | Rj(src_a_vreg) | Rk(src_b_vreg));
}
void
host_loong64_VXOR_V(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg)
{
    codegen_addlong(block, OPCODE_VXOR_V | Rd(dst_vreg) | Rj(src_a_vreg) | Rk(src_b_vreg));
}
void
host_loong64_VPICKEV_D(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg)
{
    codegen_addlong(block, OPCODE_VPICKEV_D | Rd(dst_vreg) | Rj(src_a_vreg) | Rk(src_b_vreg));
}
void
host_loong64_VPICKOD_D(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg)
{
    codegen_addlong(block, OPCODE_VPICKOD_D | Rd(dst_vreg) | Rj(src_a_vreg) | Rk(src_b_vreg));
}
void
host_loong64_VSETEQZ_V(codeblock_t *block, int dst_fcc, int src_vreg)
{
    if (dst_fcc < 0 || dst_fcc > 7)
        fatal("host_loong64_VSETEQZ_V - bad FCC %i\n", dst_fcc);
    codegen_addlong(block, OPCODE_VSETEQZ_V | Rd(dst_fcc) | Rj(src_vreg));
}
void
host_loong64_VSETNEZ_V(codeblock_t *block, int dst_fcc, int src_vreg)
{
    if (dst_fcc < 0 || dst_fcc > 7)
        fatal("host_loong64_VSETNEZ_V - bad FCC %i\n", dst_fcc);
    codegen_addlong(block, OPCODE_VSETNEZ_V | Rd(dst_fcc) | Rj(src_vreg));
}

void
host_loong64_MOVGR2FR_W(codeblock_t *block, int dst_freg, int src_greg)
{
    codegen_addlong(block, OPCODE_MOVGR2FR_W | Rd(dst_freg) | Rj(src_greg));
}
void
host_loong64_MOVGR2FR_D(codeblock_t *block, int dst_freg, int src_greg)
{
    codegen_addlong(block, OPCODE_MOVGR2FR_D | Rd(dst_freg) | Rj(src_greg));
}
void
host_loong64_MOVFR2GR_S(codeblock_t *block, int dst_greg, int src_freg)
{
    codegen_addlong(block, OPCODE_MOVFR2GR_S | Rd(dst_greg) | Rj(src_freg));
}
void
host_loong64_MOVFR2GR_D(codeblock_t *block, int dst_greg, int src_freg)
{
    codegen_addlong(block, OPCODE_MOVFR2GR_D | Rd(dst_greg) | Rj(src_freg));
}
void
host_loong64_VMOV_F(codeblock_t *block, int dst_freg, int src_freg)
{
    /*FP<->FP register copy: vori.b dst, src, 0 (copies all 128 bits; the
      f regs alias the low 64).*/
    codegen_addlong(block, OPCODE_VORI_B | Rd(dst_freg) | Rj(src_freg) | IMM12(0));
}

void
host_loong64_LSX_3R(codeblock_t *block, uint32_t opcode, int vd, int vj, int vk)
{
    codegen_alloc(block, 4);
    *(uint32_t *) &block_write_data[block_pos] = opcode | Rd(vd) | Rj(vj) | Rk(vk);
    block_pos += 4;
}

void
host_loong64_LSX_2RI(codeblock_t *block, uint32_t opcode, int vd, int vj, int imm)
{
    codegen_alloc(block, 4);
    *(uint32_t *) &block_write_data[block_pos] = opcode | Rd(vd) | Rj(vj) | ((uint32_t) imm << 10);
    block_pos += 4;
}

void
host_loong64_LSX_2R(codeblock_t *block, uint32_t opcode, int vd, int vj)
{
    /*Two-vector-operand forms (vftintrz.w.s, vffint.s.w): vd=[4:0],
      vj=[9:5], the rest fixed in the opcode constant. vpickve2gr.w
      (a GPR destination) and vinsgr2vr.w (a GPR source) share the
      field layout, so the same emitter covers them via LSX_2RI's imm
      field for the 2-bit selector at [11:10].*/
    codegen_alloc(block, 4);
    *(uint32_t *) &block_write_data[block_pos] = opcode | Rd(vd) | Rj(vj);
    block_pos += 4;
}

void
host_loong64_LSX_4R(codeblock_t *block, uint32_t opcode, int vd, int vj, int vk, int va)
{
    /*Four-vector-operand forms (vbitsel.v): the selector register is
      the fourth field at [19:15].*/
    codegen_alloc(block, 4);
    *(uint32_t *) &block_write_data[block_pos] = opcode | Rd(vd) | Rj(vj) | Rk(vk) | (((uint32_t) va & 0x1f) << 15);
    block_pos += 4;
}

/*Scalar FP arithmetic, S/D-form (true 3-operand: dst may differ from both
  sources, no staging register needed) and 4-operand fused/select forms.*/
void
host_loong64_FADD_S(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg)
{
    codegen_addlong(block, OPCODE_FADD_S | Rd(dst_freg) | Rj(src_a_freg) | Rk(src_b_freg));
}
void
host_loong64_FADD_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg)
{
    codegen_addlong(block, OPCODE_FADD_D | Rd(dst_freg) | Rj(src_a_freg) | Rk(src_b_freg));
}
void
host_loong64_FSUB_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg)
{
    codegen_addlong(block, OPCODE_FSUB_D | Rd(dst_freg) | Rj(src_a_freg) | Rk(src_b_freg));
}
void
host_loong64_FMUL_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg)
{
    codegen_addlong(block, OPCODE_FMUL_D | Rd(dst_freg) | Rj(src_a_freg) | Rk(src_b_freg));
}
void
host_loong64_FDIV_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg)
{
    codegen_addlong(block, OPCODE_FDIV_D | Rd(dst_freg) | Rj(src_a_freg) | Rk(src_b_freg));
}
void
host_loong64_FNMSUB_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg, int src_c_freg)
{
    /*fd = -(fj * fk - fa) = fa - fj * fk (single rounding).*/
    codegen_addlong(block, OPCODE_FNMSUB_D | Rd(dst_freg) | Rj(src_a_freg) | Rk(src_b_freg) | (((uint32_t) src_c_freg & 0x1f) << 15));
}
void
host_loong64_FSEL(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg, int ca)
{
    if (ca < 0 || ca > 7)
        fatal("host_loong64_FSEL - bad FCC %i\n", ca);
    codegen_addlong(block, OPCODE_FSEL | Rd(dst_freg) | Rj(src_a_freg) | Rk(src_b_freg) | ((uint32_t) ca << 15));
}

/*2R unary FP ops (fd, fj).*/
void
host_loong64_FABS_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FABS_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FNEG_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FNEG_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FCLASS_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FCLASS_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FSQRT_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FSQRT_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FMOV_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FMOV_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FCVT_S_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FCVT_S_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FCVT_D_S(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FCVT_D_S | Rd(dst_freg) | Rj(src_freg));
}

/*Fixed-rounding FPR->FPR integer conversions (x87 rounding control is
  applied by picking the variant, never by touching FCSR.RM). x87 mode
  mapping: 0=RN -> ftintrne, 1=RD(-inf) -> ftintrm, 2=RU(+inf) ->
  ftintrp, 3=RZ(chop) -> ftintrz. The .w forms write the 32-bit result
  into fd[31:0] (sign-extended per the LA64 architecture); the .l forms
  write the full 64 bits. Result upper half beyond the width is
  architecturally undefined, so callers treat the result register as
  "32-bit" or "64-bit" exactly as the form chosen.*/
void
host_loong64_FTINTRM_W_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRM_W_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FTINTRP_W_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRP_W_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FTINTRZ_W_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRZ_W_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FTINTRNE_W_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRNE_W_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FTINTRM_L_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRM_L_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FTINTRP_L_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRP_L_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FTINTRZ_L_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRZ_L_D | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FTINTRNE_L_D(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FTINTRNE_L_D | Rd(dst_freg) | Rj(src_freg));
}

/*FPR -> FPR int-to-float (fj[31:0] sign-extended for the .w form).*/
void
host_loong64_FFINT_D_W(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FFINT_D_W | Rd(dst_freg) | Rj(src_freg));
}
void
host_loong64_FFINT_D_L(codeblock_t *block, int dst_freg, int src_freg)
{
    codegen_addlong(block, OPCODE_FFINT_D_L | Rd(dst_freg) | Rj(src_freg));
}

/*Quiet FP compare: fcc = cond(fj, fk). cond values (Vol1 comparison
  table): 2 = clt, 4 = ceq, 8 = cun. The result lands in the 1-bit FCC
  register dst_fcc (fcc0-fcc7), which FSEL/BCEQZ/BCNEZ and movcf2gr
  read; FCCs are not part of FCSR and are not preserved across calls -
  consume them in the same uop they are written in.*/
void
host_loong64_FCMP_D(codeblock_t *block, int dst_fcc, int src_a_freg, int src_b_freg, int cond)
{
    if (dst_fcc < 0 || dst_fcc > 7)
        fatal("host_loong64_FCMP_D - bad FCC %i\n", dst_fcc);
    codegen_addlong(block, OPCODE_FCMP_D | Rd(dst_fcc) | (cond << 15) | Rj(src_a_freg) | Rk(src_b_freg));
}

/*FCC -> GPR: rd = zero-extended CFR[cj] (0 or 1, qemu models it as an
  ld8u so the whole register is the bit value).*/
void
host_loong64_MOVCF2GR(codeblock_t *block, int dst_greg, int cj)
{
    codegen_addlong(block, OPCODE_MOVCF2GR | Rd(dst_greg) | Rj(cj));
}
void
host_loong64_MOVGR2FCSR(codeblock_t *block, int fcsr, int src_greg)
{
    if (fcsr < 0 || fcsr > 3)
        fatal("host_loong64_MOVGR2FCSR - bad FCSR %i\n", fcsr);
    codegen_addlong(block, OPCODE_MOVGR2FCSR | Rd(fcsr) | Rj(src_greg));
}
void
host_loong64_MOVFCSR2GR(codeblock_t *block, int dst_greg, int fcsr)
{
    if (fcsr < 0 || fcsr > 3)
        fatal("host_loong64_MOVFCSR2GR - bad FCSR %i\n", fcsr);
    codegen_addlong(block, OPCODE_MOVFCSR2GR | Rd(dst_greg) | Rj(fcsr));
}
void
host_loong64_MOVGR2CF(codeblock_t *block, int dst_fcc, int src_greg)
{
    codegen_addlong(block, OPCODE_MOVGR2CF | Rd(dst_fcc) | Rj(src_greg));
}

/*Branches / jumps.*/

/*Pack a signed byte offset into the B/BL d10k16 fields.*/
static inline uint32_t
br26_packed(intptr_t offset)
{
    return ((((offset) >> 2) & 0xffff) << 10) | (((offset) >> 18) & 0x3ff);
}

void
host_loong64_B(codeblock_t *block, void *dest)
{
    uint8_t *src;

    codegen_alloc(block, 4);
    src = &block_write_data[block_pos];
    if (!codegen_allocator_can_branch_imm26(src, dest))
        fatal("host_loong64_B - offset out of range\n");
    codegen_addlong(block, OPCODE_B | br26_packed((intptr_t) dest - (intptr_t) src));
}

void
host_loong64_BL(codeblock_t *block, void *dest)
{
    uint8_t *src;

    codegen_alloc(block, 4);
    src = &block_write_data[block_pos];
    if (!codegen_allocator_can_branch_imm26(src, dest))
        fatal("host_loong64_BL - offset out of range\n");
    codegen_addlong(block, OPCODE_BL | br26_packed((intptr_t) dest - (intptr_t) src));
}

void
host_loong64_JR(codeblock_t *block, int reg)
{
    codegen_addlong(block, OPCODE_JIRL | Rd(REG_ZERO) | Rj(reg) | IMM12(0));
}

static uint32_t *
short_branch_emit(codeblock_t *block, uint32_t opc, int src_a_reg, int src_b_reg)
{
    codegen_alloc(block, 4);
    codegen_addlong(block, opc | Rj(src_a_reg) | Rd(src_b_reg));
    return (uint32_t *) &block_write_data[block_pos - 4];
}

uint32_t *
host_loong64_BEQ_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return short_branch_emit(block, OPCODE_BEQ, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BNE_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return short_branch_emit(block, OPCODE_BNE, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BLT_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return short_branch_emit(block, OPCODE_BLT, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BGE_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return short_branch_emit(block, OPCODE_BGE, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BLTU_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return short_branch_emit(block, OPCODE_BLTU, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BGEU_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return short_branch_emit(block, OPCODE_BGEU, src_a_reg, src_b_reg);
}

static uint32_t *
short_branch_fcc_emit(codeblock_t *block, uint32_t opc, int cj)
{
    if (cj < 0 || cj > 7)
        fatal("short_branch_fcc_emit - bad FCC %i\n", cj);
    codegen_alloc(block, 4);
    codegen_addlong(block, opc | Rj(cj));
    return (uint32_t *) &block_write_data[block_pos - 4];
}

uint32_t *
host_loong64_BCEQZ_SHORT_(codeblock_t *block, int cj)
{
    return short_branch_fcc_emit(block, OPCODE_BCEQZ, cj);
}
uint32_t *
host_loong64_BCNEZ_SHORT_(codeblock_t *block, int cj)
{
    return short_branch_fcc_emit(block, OPCODE_BCNEZ, cj);
}

void
host_loong64_short_branch_set_offset(uint32_t *opcode, void *dest)
{
    intptr_t offset = (intptr_t) dest - (intptr_t) opcode;

    if ((*opcode & 0xfc000000u) == OPCODE_BCEQZ) {
        if (!can_branch_sk21((uint8_t *) opcode, dest))
            fatal("host_loong64_short_branch_set_offset - offset out of range %" PRIdPTR "\n", offset);
        *opcode = (*opcode & 0xfc0003e0u) | BR21(offset);
        return;
    }
    if (!can_branch_sk16((uint8_t *) opcode, dest))
        fatal("host_loong64_short_branch_set_offset - offset out of range %" PRIdPTR "\n", offset);
    *opcode = (*opcode & 0xfc0003ffu) | BR16((int) offset);
}

static void
emit_branch_reg(codeblock_t *block, int opc, int src_a_reg, int src_b_reg, void *dest)
{
    uint8_t *src;

    codegen_alloc(block, 8);
    src = &block_write_data[block_pos];
    if (can_branch_sk16(src, dest)) {
        codegen_addlong(block, opc | Rj(src_a_reg) | Rd(src_b_reg) | BR16((intptr_t) dest - (intptr_t) src));
    } else {
        /*Out of SK16 range: invert the condition, skip over a B that
          carries the far target (always in range inside the JIT pool).*/
        codegen_addlong(block, BRANCH_INVERT(opc) | Rj(src_a_reg) | Rd(src_b_reg) | BR16(8));
        host_loong64_B(block, dest);
    }
}

void
host_loong64_branch_reg_eq(codeblock_t *block, int src_a_reg, int src_b_reg, void *dest)
{
    emit_branch_reg(block, OPCODE_BEQ, src_a_reg, src_b_reg, dest);
}
void
host_loong64_branch_reg_ne(codeblock_t *block, int src_a_reg, int src_b_reg, void *dest)
{
    emit_branch_reg(block, OPCODE_BNE, src_a_reg, src_b_reg, dest);
}

/*'if (cond) skip; B <patched>' templates - the B is patched later by
  host_loong64_branch_set_offset(), which collapses the pair back into a
  direct conditional branch when the target lands in SK16 range.*/
static uint32_t *
branch_template(codeblock_t *block, int opc, int src_a_reg, int src_b_reg)
{
    codegen_alloc(block, 12);
    codegen_addlong(block, BRANCH_INVERT(opc) | Rj(src_a_reg) | Rd(src_b_reg) | BR16(8));
    codegen_addlong(block, OPCODE_B);
    return (uint32_t *) &block_write_data[block_pos - 4];
}

uint32_t *
host_loong64_BEQ_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return branch_template(block, OPCODE_BEQ, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BNE_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return branch_template(block, OPCODE_BNE, src_a_reg, src_b_reg);
}

/*Patchable unconditional B (no inverse-cond template - sentinel bit tells
  branch_set_offset not to touch opcode[-1]).*/
uint32_t *
host_loong64_B_(codeblock_t *block)
{
    codegen_alloc(block, 4);
    codegen_addlong(block, OPCODE_B_UNCOND_SENTINEL);
    return (uint32_t *) &block_write_data[block_pos - 4];
}
uint32_t *
host_loong64_BLT_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return branch_template(block, OPCODE_BLT, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BGE_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return branch_template(block, OPCODE_BGE, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BLTU_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return branch_template(block, OPCODE_BLTU, src_a_reg, src_b_reg);
}
uint32_t *
host_loong64_BGEU_(codeblock_t *block, int src_a_reg, int src_b_reg)
{
    return branch_template(block, OPCODE_BGEU, src_a_reg, src_b_reg);
}

static uint32_t *
branch_template_fcc(codeblock_t *block, uint32_t opc, int cj)
{
    if (cj < 0 || cj > 7)
        fatal("branch_template_fcc - bad FCC %i\n", cj);
    codegen_alloc(block, 12);
    codegen_addlong(block, (opc ^ 0x00000100u) | Rj(cj) | BR21(8));
    codegen_addlong(block, OPCODE_B);
    return (uint32_t *) &block_write_data[block_pos - 4];
}

uint32_t *
host_loong64_BCEQZ_(codeblock_t *block, int cj)
{
    return branch_template_fcc(block, OPCODE_BCEQZ, cj);
}
uint32_t *
host_loong64_BCNEZ_(codeblock_t *block, int cj)
{
    return branch_template_fcc(block, OPCODE_BCNEZ, cj);
}

void
host_loong64_branch_set_offset(uint32_t *opcode, void *dest)
{
    uint32_t insn     = *opcode;
    intptr_t offset26 = (intptr_t) dest - (intptr_t) opcode;

    if (insn == OPCODE_B) {
        uint32_t *cond_opcode = opcode - 1;
        uint32_t  cond_insn   = *cond_opcode;

        /*Collapse the 'inverse-cond +8; B' template into a direct SK16/SK21
          branch when possible (mirrors the arm64 backend).*/
        switch (cond_insn & 0xfc000000u) {
            case OPCODE_BEQ:
            case OPCODE_BNE:
            case OPCODE_BLT:
            case OPCODE_BGE:
            case OPCODE_BLTU:
            case OPCODE_BGEU:
                if (((cond_insn >> 10) & 0xffffu) == 2) {
                    uint8_t *cond_src = (uint8_t *) cond_opcode;

                    if (can_branch_sk16(cond_src, dest)) {
                        int offset16 = (int) ((intptr_t) dest - (intptr_t) cond_opcode);

                        /*Clear the template's stale SK16 field (BR16(8)) before
                          OR-ing in the real offset - OR-ing over it leaves the
                          old bits set and makes the collapsed branch overshoot
                          its target by up to 8 bytes.*/
                        *cond_opcode = ((cond_insn ^ 0x04000000u) & 0xfc0003ffu) | BR16(offset16);
                        *opcode      = OPCODE_NOP;
                        return;
                    }
                }
                break;
            case OPCODE_BCEQZ:
                if (!(cond_insn & 0x00000200u) && (((cond_insn >> 10) & 0xffffu) == 2) && !(cond_insn & 0x1fu)) {
                    uint8_t *cond_src = (uint8_t *) cond_opcode;

                    if (can_branch_sk21(cond_src, dest)) {
                        intptr_t offset21 = (intptr_t) dest - (intptr_t) cond_opcode;

                        *cond_opcode = ((cond_insn ^ 0x00000100u) & 0xfc0003e0u) | BR21(offset21);
                        *opcode      = OPCODE_NOP;
                        return;
                    }
                }
                break;
            default:
                break;
        }
    } else if (insn != OPCODE_B_UNCOND_SENTINEL) {
        fatal("host_loong64_branch_set_offset - unexpected opcode %08x\n", insn);
    }

    if (!codegen_allocator_can_branch_imm26((uint8_t *) opcode, dest))
        fatal("host_loong64_branch_set_offset - offset out of range\n");
    *opcode = OPCODE_B | br26_packed(offset26);
}

void
host_loong64_jump(codeblock_t *block, uintptr_t dst_addr)
{
    uint8_t *src;
    void    *dst_ptr = (void *) dst_addr;

#    ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
    if (!codegen_allocator_contains_host_ptr(dst_ptr))
        codegen_link_call(block, dst_ptr, 0);
#    endif
    codegen_alloc(block, 4);
    src = &block_write_data[block_pos];
    if (codegen_allocator_contains_host_ptr(dst_ptr) && codegen_allocator_can_branch_imm26(src, dst_ptr)) {
        codegen_addlong(block, OPCODE_B | br26_packed((intptr_t) dst_ptr - (intptr_t) src));
        return;
    }

    host_loong64_mov_imm(block, REG_T8, dst_addr);
    codegen_addlong(block, OPCODE_JIRL | Rd(REG_ZERO) | Rj(REG_T8) | IMM12(0));
}

void
host_loong64_call(codeblock_t *block, void *dst_addr)
{
    uint8_t *src;

#    ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
    codegen_link_call(block, dst_addr, codegen_allocator_contains_host_ptr(dst_addr));
#    endif
    codegen_alloc(block, 4);
    src = &block_write_data[block_pos];
    if (codegen_allocator_contains_host_ptr(dst_addr) && codegen_allocator_can_branch_imm26(src, dst_addr)) {
        codegen_addlong(block, OPCODE_BL | br26_packed((intptr_t) dst_addr - (intptr_t) src));
        return;
    }

    host_loong64_mov_imm(block, REG_T8, (uint64_t) (uintptr_t) dst_addr);
    codegen_addlong(block, OPCODE_JIRL | Rd(REG_RA) | Rj(REG_T8) | IMM12(0));
}

void
host_loong64_NOP(codeblock_t *block)
{
    codegen_addlong(block, OPCODE_NOP);
}

void
host_loong64_RET(codeblock_t *block)
{
    codegen_addlong(block, OPCODE_JIRL | Rd(REG_ZERO) | Rj(REG_RA) | IMM12(0));
}

/*Reads from cpu_state / the host frame. All accesses go through the
  si12/ldptr/mov+ldx selection in the load/store emitters, so there is no
  separate range check here (unlike arm64, whose si12 is unsigned).*/

void
codegen_direct_read_8(codeblock_t *block, int host_reg, void *p)
{
    host_loong64_LDRB_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_read_16(codeblock_t *block, int host_reg, void *p)
{
    host_loong64_LDRH_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_read_32(codeblock_t *block, int host_reg, void *p)
{
    host_loong64_LDR_W_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_read_64(codeblock_t *block, int host_reg, void *p)
{
    emit_fp_ldst(block, OPCODE_FLD_D, OPCODE_FLDX_D, host_reg, REG_CPUSTATE,
                 (intptr_t) ((uintptr_t) p - (uintptr_t) &cpu_state));
}
void
codegen_direct_read_pointer(codeblock_t *block, int host_reg, void *p)
{
    host_loong64_LDRX_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_read_double(codeblock_t *block, int host_reg, void *p)
{
    emit_fp_ldst(block, OPCODE_FLD_D, OPCODE_FLDX_D, host_reg, REG_CPUSTATE,
                 (intptr_t) ((uintptr_t) p - (uintptr_t) &cpu_state));
}
void
codegen_direct_read_st_8(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_R3, IREG_TOP_diff_stack_offset);
    host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_loong64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 7);
    host_loong64_LDRB_REG(block, host_reg, REG_TEMP2, REG_TEMP);
}
void
codegen_direct_read_st_64(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_R3, IREG_TOP_diff_stack_offset);
    host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_loong64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 7);
    host_loong64_ALSL_D(block, REG_TEMP2, REG_TEMP, REG_TEMP2, 3);
    host_loong64_FLD_D_IMM(block, host_reg, REG_TEMP2, 0);
}
void
codegen_direct_read_st_double(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_R3, IREG_TOP_diff_stack_offset);
    host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_loong64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 7);
    host_loong64_ALSL_D(block, REG_TEMP2, REG_TEMP, REG_TEMP2, 3);
    host_loong64_FLD_D_IMM(block, host_reg, REG_TEMP2, 0);
}

void
codegen_direct_read_16_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_loong64_LDRH_IMM(block, host_reg, REG_R3, stack_offset);
}
void
codegen_direct_read_32_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_loong64_LDR_W_IMM(block, host_reg, REG_R3, stack_offset);
}
void
codegen_direct_read_pointer_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_loong64_LDRX_IMM(block, host_reg, REG_R3, stack_offset);
}
void
codegen_direct_read_64_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_loong64_FLD_D_IMM(block, host_reg, REG_R3, stack_offset);
}
void
codegen_direct_read_double_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_loong64_FLD_D_IMM(block, host_reg, REG_R3, stack_offset);
}

/*Writes to cpu_state / the host frame.*/

void
codegen_direct_write_8(codeblock_t *block, void *p, int host_reg)
{
    host_loong64_STRB_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_16(codeblock_t *block, void *p, int host_reg)
{
    host_loong64_STRH_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_32(codeblock_t *block, void *p, int host_reg)
{
    host_loong64_STR_W_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_64(codeblock_t *block, void *p, int host_reg)
{
    host_loong64_FST_D_IMM(block, host_reg, REG_CPUSTATE, (int) ((uintptr_t) p - (uintptr_t) &cpu_state));
}
void
codegen_direct_write_pointer(codeblock_t *block, void *p, int host_reg)
{
    host_loong64_STRX_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_ptr(codeblock_t *block, void *p, int host_reg)
{
    host_loong64_STRX_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_double(codeblock_t *block, void *p, int host_reg)
{
    host_loong64_FST_D_IMM(block, host_reg, REG_CPUSTATE, (int) ((uintptr_t) p - (uintptr_t) &cpu_state));
}
void
codegen_direct_write_st_8(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_R3, IREG_TOP_diff_stack_offset);
    host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_loong64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 7);
    host_loong64_STRB_REG(block, host_reg, REG_TEMP2, REG_TEMP);
}
void
codegen_direct_write_st_64(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_R3, IREG_TOP_diff_stack_offset);
    host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_loong64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 7);
    host_loong64_ALSL_D(block, REG_TEMP2, REG_TEMP, REG_TEMP2, 3);
    host_loong64_FST_D_IMM(block, host_reg, REG_TEMP2, 0);
}
void
codegen_direct_write_st_double(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_R3, IREG_TOP_diff_stack_offset);
    host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_loong64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 7);
    host_loong64_ALSL_D(block, REG_TEMP2, REG_TEMP, REG_TEMP2, 3);
    host_loong64_FST_D_IMM(block, host_reg, REG_TEMP2, 0);
}

void
codegen_direct_write_32_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_loong64_STR_W_IMM(block, host_reg, REG_R3, stack_offset);
}
void
codegen_direct_write_64_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_loong64_FST_D_IMM(block, host_reg, REG_R3, stack_offset);
}
void
codegen_direct_write_pointer_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_loong64_STRX_IMM(block, host_reg, REG_R3, stack_offset);
}
void
codegen_direct_write_double_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_loong64_FST_D_IMM(block, host_reg, REG_R3, stack_offset);
}

/*Immediate stores (enabled by CODEGEN_BACKEND_HAS_MOV_IMM).*/

void
codegen_direct_write_8_imm(codeblock_t *block, void *p, uint8_t imm_data)
{
    /*Used by MOV_IMM-style uops to skip temp register materialization in the IR layer.
      Use REG_TEMP because emit_st_gpr() clobbers REG_TEMP2 on far offsets.*/
    host_loong64_mov_imm(block, REG_TEMP, imm_data);
    host_loong64_STRB_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_16_imm(codeblock_t *block, void *p, uint16_t imm_data)
{
    host_loong64_mov_imm(block, REG_TEMP, imm_data);
    host_loong64_STRH_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_32_imm(codeblock_t *block, void *p, uint32_t imm_data)
{
    host_loong64_mov_imm_w(block, REG_TEMP, imm_data);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}
void
codegen_direct_write_32_imm_stack(codeblock_t *block, int stack_offset, uint32_t imm_data)
{
    host_loong64_mov_imm_w(block, REG_TEMP, imm_data);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_R3, stack_offset);
}

/*Branch patch-up used by codegen_ir_compile().*/

void
codegen_set_jump_dest(codeblock_t *block, void *p)
{
    host_loong64_branch_set_offset(p, &block_write_data[block_pos]);
}

#endif
