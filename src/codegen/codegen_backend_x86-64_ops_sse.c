#if defined __amd64__ || defined _M_X64

#    include <stdint.h>
#    include <86box/86box.h>
#    include "cpu.h"
#    include <86box/mem.h>
#    include <86box/plat_unused.h>

#    include "codegen.h"
#    include "codegen_allocator.h"
#    include "codegen_backend.h"
#    include "codegen_backend_x86-64_defs.h"
#    include "codegen_backend_x86-64_ops_sse.h"
#    include "codegen_backend_x86-64_ops.h"
#    include "codegen_backend_x86-64_ops_helpers.h"

static inline void
emit_rr_imm8(codeblock_t *block, uint8_t prefix, int w, int op_len, uint32_t op, int reg, int rm, uint8_t imm)
{
    uint8_t rex = rex_prefix(w, reg, 0, rm);

    emit_head(block, prefix, rex, op_len, op, 2);
    codegen_addbyte2(block, 0xc0 | ((reg & 7) << 3) | (rm & 7), imm);
}

static inline void
emit_xreg_abs(codeblock_t *block, uint8_t prefix, uint32_t op, int xreg, const void *p)
{
    int64_t offset = (int64_t) (uintptr_t) p - ((int64_t) (uintptr_t) &cpu_state + 128);

    if (offset >= INT32_MIN && offset <= INT32_MAX)
        emit_mem(block, prefix, 0, 0, 2, op, xreg, REG_RBP, NO_INDEX, 0, (int32_t) offset, DISP_AUTO, 0, 0);
    else if ((uintptr_t) p <= UINT32_MAX)
        emit_abs32(block, prefix, 0, 0, 2, op, xreg, (uint32_t) (uintptr_t) p, 0, 0);
    else {
        host_x86_MOV64_REG_IMM(block, REG_R11, (uintptr_t) p);
        emit_mem(block, prefix, 0, 0, 2, op, xreg, REG_R11, NO_INDEX, 0, 0, DISP_AUTO, 0, 0);
    }
}

void
host_x86_ADDPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0, 0, 0, 2, 0x0f58, dst_reg, src_reg); /*ADDPS dst_reg, src_reg*/
}
void
host_x86_ADDSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f58, dst_reg, src_reg); /*ADDSD dst_reg, src_reg*/
}
void
host_x86_ADDSS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f58, dst_reg, src_reg); /*ADDSS dst_reg, src_reg*/
}
void
host_x86_ANDPD_XREG_ABS(codeblock_t *block, int dst_reg, const void *p)
{
    emit_xreg_abs(block, 0x66, 0x0f54, dst_reg, p); /*ANDPD dst_reg, [p]*/
}

void
host_x86_CMPPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg, int type)
{
    emit_rr_imm8(block, 0, 0, 2, 0x0fc2, dst_reg, src_reg, (uint8_t) type); /*CMPPS dst_reg, src_reg, type*/
}

void
host_x86_COMISD_XREG_XREG(codeblock_t *block, int src_reg_a, int src_reg_b)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f2e, src_reg_a, src_reg_b); /*UCOMISD src_reg_a, src_reg_b*/
}

void
host_x86_CVTDQ2PS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0, 0, 0, 2, 0x0f5b, dst_reg, src_reg); /*CVTDQ2PS dst_reg, src_reg*/
}
void
host_x86_CVTPS2DQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f5b, dst_reg, src_reg); /*CVTPS2DQ dst_reg, src_reg*/
}
void
host_x86_CVTTPS2DQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f5b, dst_reg, src_reg); /*CVTTPS2DQ dst_reg, src_reg*/
}

void
host_x86_CVTSD2SI_REG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f2d, dst_reg, src_reg); /*CVTSD2SI dst_reg, src_reg*/
}
void
host_x86_CVTSD2SI_REG64_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 1, 0, 2, 0x0f2d, dst_reg, src_reg); /*CVTSD2SI dst_reg, src_reg*/
}
void
host_x86_CVTTSD2SI_REG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f2c, dst_reg, src_reg); /*CVTTSD2SI dst_reg, src_reg*/
}
void
host_x86_CVTTSD2SI_REG64_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 1, 0, 2, 0x0f2c, dst_reg, src_reg); /*CVTTSD2SI dst_reg, src_reg*/
}
void
host_x86_ROUNDSD_XREG_XREG_IMM(codeblock_t *block, int dst_reg, int src_reg, uint8_t imm)
{
    emit_rr_imm8(block, 0x66, 0, 3, 0x0f3a0b, dst_reg, src_reg, imm); /*ROUNDSD dst_reg, src_reg, imm*/
}
void
host_x86_CVTSD2SS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f5a, dst_reg, src_reg); /*CVTSD2SS dst_reg, src_reg*/
}

void
host_x86_CVTSI2SD_XREG_REG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f2a, dst_reg, src_reg); /*CVTSI2SD dst_reg, src_reg*/
}
void
host_x86_CVTSI2SS_XREG_REG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f2a, dst_reg, src_reg); /*CVTSI2SS dst_reg, src_reg*/
}
void
host_x86_CVTSI2SD_XREG_REG64(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 1, 0, 2, 0x0f2a, dst_reg, src_reg); /*CVTSI2SD dst_reg, src_reg*/
}

void
host_x86_CVTSS2SD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f5a, dst_reg, src_reg); /*CVTSS2SD dst_reg, src_reg*/
}
void
host_x86_CVTSS2SD_XREG_BASE_INDEX(codeblock_t *block, int dst_reg, int base_reg, int idx_reg)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f5a, dst_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*CVTSS2SD XMMx, [base_reg + idx_reg]*/
}
void
host_x86_CVTSS2SD_XREG_BASE_INDEX_DISP(codeblock_t *block, int dst_reg, int base_reg, int idx_reg, int32_t disp)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f5a, dst_reg, base_reg, idx_reg, 0, disp, DISP_AUTO, 0, 0);
}

void
host_x86_DIVSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f5e, dst_reg, src_reg); /*DIVSD dst_reg, src_reg*/
}
void
host_x86_DIVSS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f5e, dst_reg, src_reg); /*DIVSS dst_reg, src_reg*/
}

void
host_x86_LDMXCSR(codeblock_t *block, void *p)
{
    int64_t offset = (int64_t) (uintptr_t) p - ((int64_t) (uintptr_t) &cpu_state + 128);

    if (offset >= INT32_MIN && offset <= INT32_MAX)
        emit_mem(block, 0, 0, 0, 2, 0x0fae, 2, REG_RBP, NO_INDEX, 0, (int32_t) offset, DISP_AUTO, 0, 0);
    else {
        host_x86_MOV64_REG_IMM(block, REG_R11, (uintptr_t) p);
        emit_mem(block, 0, 0, 0, 2, 0x0fae, 2, REG_R11, NO_INDEX, 0, 0, DISP_AUTO, 0, 0);
    }
}

void
host_x86_MAXSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f5f, dst_reg, src_reg); /*MAXSD dst_reg, src_reg*/
}

void
host_x86_MOVD_BASE_INDEX_XREG(codeblock_t *block, int base_reg, int idx_reg, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0f7e, src_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*MOVD [base_reg + idx_reg], XMMx*/
}
void
host_x86_MOVD_BASE_INDEX_DISP_XREG(codeblock_t *block, int base_reg, int idx_reg, int32_t disp, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0f7e, src_reg, base_reg, idx_reg, 0, disp, DISP_AUTO, 0, 0);
}
void
host_x86_MOVD_REG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f7e, src_reg, dst_reg); /*MOVD dst_reg, XMMx*/
}
void
host_x86_MOVD_XREG_BASE_INDEX(codeblock_t *block, int dst_reg, int base_reg, int idx_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0f6e, dst_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*MOVD XMMx, [base_reg + idx_reg]*/
}
void
host_x86_MOVD_XREG_REG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f6e, dst_reg, src_reg); /*MOVD XMMx, src_reg*/
}

void
host_x86_MOVQ_ABS_XREG(codeblock_t *block, void *p, int src_reg)
{
    codegen_link_store(block, p, 8);
    emit_xreg_abs(block, 0x66, 0x0fd6, src_reg, p); /*MOVQ [p], src_reg*/
}
void
host_x86_MOVQ_ABS_REG_REG_SHIFT_XREG(codeblock_t *block, uint32_t addr, int src_reg_a, int src_reg_b, int shift, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0fd6, src_reg, src_reg_a, src_reg_b, shift, (int32_t) addr, DISP_AUTO, 0, 0); /*MOVQ addr[src_reg_a + src_reg_b << shift], XMMx*/
}

void
host_x86_MOVQ_BASE_INDEX_XREG(codeblock_t *block, int base_reg, int idx_reg, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0fd6, src_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*MOVQ [base_reg + idx_reg], XMMx*/
}
void
host_x86_MOVQ_BASE_INDEX_DISP_XREG(codeblock_t *block, int base_reg, int idx_reg, int32_t disp, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0fd6, src_reg, base_reg, idx_reg, 0, disp, DISP_AUTO, 0, 0);
}
void
host_x86_MOVQ_BASE_OFFSET_XREG(codeblock_t *block, int base_reg, int offset, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0fd6, src_reg, base_reg, NO_INDEX, 0, offset, DISP_AUTO, 0, 0); /*MOVQ [base_reg + offset], XMMx*/
}

void
host_x86_MOVQ_XREG_ABS(codeblock_t *block, int dst_reg, void *p)
{
    emit_xreg_abs(block, 0xf3, 0x0f7e, dst_reg, p); /*MOVQ dst_reg, [p]*/
}
void
host_x86_MOVQ_XREG_ABS_REG_REG_SHIFT(codeblock_t *block, int dst_reg, uint32_t addr, int src_reg_a, int src_reg_b, int shift)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f7e, dst_reg, src_reg_a, src_reg_b, shift, (int32_t) addr, DISP_AUTO, 0, 0); /*MOVQ XMMx, addr[src_reg_a + src_reg_b << shift]*/
}
void
host_x86_MOVQ_XREG_BASE_INDEX(codeblock_t *block, int dst_reg, int base_reg, int idx_reg)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f7e, dst_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*MOVQ XMMx, [base_reg + idx_reg]*/
}
void
host_x86_MOVQ_XREG_BASE_INDEX_DISP(codeblock_t *block, int dst_reg, int base_reg, int idx_reg, int32_t disp)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f7e, dst_reg, base_reg, idx_reg, 0, disp, DISP_AUTO, 0, 0);
}
void
host_x86_MOVQ_XREG_BASE_OFFSET(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f7e, dst_reg, base_reg, NO_INDEX, 0, offset, DISP_AUTO, 0, 0); /*MOVQ XMMx, [base_reg + offset]*/
}

void
host_x86_MOVQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f7e, dst_reg, src_reg); /*MOVQ dst_reg, src_reg*/
}

void
host_x86_MOVQ_REG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 1, 0, 2, 0x0f7e, src_reg, dst_reg); /*MOVQ dst_reg, src_reg*/
}
void
host_x86_MOVQ_XREG_REG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 1, 0, 2, 0x0f6e, dst_reg, src_reg); /*MOVQ dst_reg, src_reg*/
}

void
host_x86_MAXPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0, 0, 0, 2, 0x0f5f, dst_reg, src_reg); /*MAXPS dst_reg, src_reg*/
}
void
host_x86_MINPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0, 0, 0, 2, 0x0f5d, dst_reg, src_reg); /*MINPS dst_reg, src_reg*/
}

void
host_x86_MULPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0, 0, 0, 2, 0x0f59, dst_reg, src_reg); /*MULPS dst_reg, src_reg*/
}
void
host_x86_MULSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f59, dst_reg, src_reg); /*MULSD dst_reg, src_reg*/
}

void
host_x86_PACKSSWB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f63, dst_reg, src_reg); /*PACKSSWB dst_reg, src_reg*/
    emit_rr_imm8(block, 0x66, 0, 2, 0x0f70, dst_reg, dst_reg, 0x88); /*PSHUFD dst_reg, dst_reg, 0x88 (move bits 64-95 to 32-63)*/
}
void
host_x86_PACKSSDW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f6b, dst_reg, src_reg); /*PACKSSDW dst_reg, src_reg*/
    emit_rr_imm8(block, 0x66, 0, 2, 0x0f70, dst_reg, dst_reg, 0x88); /*PSHUFD dst_reg, dst_reg, 0x88 (move bits 64-95 to 32-63)*/
}
void
host_x86_PACKUSWB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f67, dst_reg, src_reg); /*PACKUSWB dst_reg, src_reg*/
    emit_rr_imm8(block, 0x66, 0, 2, 0x0f70, dst_reg, dst_reg, 0x88); /*PSHUFD dst_reg, dst_reg, 0x88 (move bits 64-95 to 32-63)*/
}

void
host_x86_PADDB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ffc, dst_reg, src_reg); /*PADDB dst_reg, src_reg*/
}
void
host_x86_PADDW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ffd, dst_reg, src_reg); /*PADDW dst_reg, src_reg*/
}
void
host_x86_PADDD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ffe, dst_reg, src_reg); /*PADDD dst_reg, src_reg*/
}
void
host_x86_PADDSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fec, dst_reg, src_reg); /*PADDSB dst_reg, src_reg*/
}
void
host_x86_PADDSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fed, dst_reg, src_reg); /*PADDSW dst_reg, src_reg*/
}
void
host_x86_PADDUSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fdc, dst_reg, src_reg); /*PADDUSB dst_reg, src_reg*/
}
void
host_x86_PADDUSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fdd, dst_reg, src_reg); /*PADDUSW dst_reg, src_reg*/
}

void
host_x86_PAND_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fdb, dst_reg, src_reg); /*PAND dst_reg, src_reg*/
}
void
host_x86_PANDN_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fdf, dst_reg, src_reg); /*PANDN dst_reg, src_reg*/
}
void
host_x86_POR_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0feb, dst_reg, src_reg); /*POR dst_reg, src_reg*/
}
void
host_x86_PXOR_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fef, dst_reg, src_reg); /*PXOR dst_reg, src_reg*/
}

void
host_x86_PCMPEQB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f74, dst_reg, src_reg); /*PCMPEQB dst_reg, src_reg*/
}
void
host_x86_PCMPEQW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f75, dst_reg, src_reg); /*PCMPEQW dst_reg, src_reg*/
}
void
host_x86_PCMPEQD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f76, dst_reg, src_reg); /*PCMPEQD dst_reg, src_reg*/
}
void
host_x86_PCMPGTB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f64, dst_reg, src_reg); /*PCMPGTB dst_reg, src_reg*/
}
void
host_x86_PCMPGTW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f65, dst_reg, src_reg); /*PCMPGTW dst_reg, src_reg*/
}
void
host_x86_PCMPGTD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f66, dst_reg, src_reg); /*PCMPGTD dst_reg, src_reg*/
}

void
host_x86_PMADDWD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ff5, dst_reg, src_reg); /*PMADDWD dst_reg, src_reg*/
}
void
host_x86_PMULHW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fe5, dst_reg, src_reg); /*PMULHW dst_reg, src_reg*/
}
void
host_x86_PMULLW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fd5, dst_reg, src_reg); /*PMULLW dst_reg, src_reg*/
}

void
host_x86_PSLLW_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f71, 0x30, dst_reg, 1, (uint8_t) shift); /*PSLLW dst_reg, imm*/
}
void
host_x86_PSLLD_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f72, 0x30, dst_reg, 1, (uint8_t) shift); /*PSLLD dst_reg, imm*/
}
void
host_x86_PSLLQ_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f73, 0x30, dst_reg, 1, (uint8_t) shift); /*PSLLQ dst_reg, imm*/
}
void
host_x86_PSRAW_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f71, 0x20, dst_reg, 1, (uint8_t) shift); /*PSRAW dst_reg, imm*/
}
void
host_x86_PSRAD_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f72, 0x20, dst_reg, 1, (uint8_t) shift); /*PSRAD dst_reg, imm*/
}
void
host_x86_PSRLW_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f71, 0x10, dst_reg, 1, (uint8_t) shift); /*PSRLW dst_reg, imm*/
}
void
host_x86_PSRLD_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f72, 0x10, dst_reg, 1, (uint8_t) shift); /*PSRLD dst_reg, imm*/
}
void
host_x86_PSRLQ_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    emit_ext(block, 0x66, 0, 0, 2, 0x0f73, 0x10, dst_reg, 1, (uint8_t) shift); /*PSRLQ dst_reg, imm*/
}

void
host_x86_PSUBB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ff8, dst_reg, src_reg); /*PSUBB dst_reg, src_reg*/
}
void
host_x86_PSUBW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ff9, dst_reg, src_reg); /*PSUBW dst_reg, src_reg*/
}
void
host_x86_PSUBD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ffa, dst_reg, src_reg); /*PSUBD dst_reg, src_reg*/
}
void
host_x86_PSUBSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fe8, dst_reg, src_reg); /*PSUBSB dst_reg, src_reg*/
}
void
host_x86_PSUBSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fe9, dst_reg, src_reg); /*PSUBSW dst_reg, src_reg*/
}
void
host_x86_PSUBUSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fd8, dst_reg, src_reg); /*PSUBUSB dst_reg, src_reg*/
}
void
host_x86_PSUBUSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fd9, dst_reg, src_reg); /*PSUBUSW dst_reg, src_reg*/
}

void
host_x86_PUNPCKHBW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f60, dst_reg, src_reg); /*PUNPCKLBW dst_reg, src_reg*/
    emit_rr_imm8(block, 0x66, 0, 2, 0x0f70, dst_reg, dst_reg, 0xee); /*PSHUFD dst_reg, dst_reg, 0xee (move top 64-bits to low 64-bits)*/
}
void
host_x86_PUNPCKHWD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f61, dst_reg, src_reg); /*PUNPCKLWD dst_reg, src_reg*/
    emit_rr_imm8(block, 0x66, 0, 2, 0x0f70, dst_reg, dst_reg, 0xee); /*PSHUFD dst_reg, dst_reg, 0xee (move top 64-bits to low 64-bits)*/
}
void
host_x86_PUNPCKHDQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f62, dst_reg, src_reg); /*PUNPCKLDQ dst_reg, src_reg*/
    emit_rr_imm8(block, 0x66, 0, 2, 0x0f70, dst_reg, dst_reg, 0xee); /*PSHUFD dst_reg, dst_reg, 0xee (move top 64-bits to low 64-bits)*/
}
void
host_x86_PUNPCKLBW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f60, dst_reg, src_reg); /*PUNPCKLBW dst_reg, src_reg*/
}
void
host_x86_PUNPCKLWD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f61, dst_reg, src_reg); /*PUNPCKLWD dst_reg, src_reg*/
}
void
host_x86_PUNPCKLDQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f62, dst_reg, src_reg); /*PUNPCKLDQ dst_reg, src_reg*/
}

void
host_x86_SQRTSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f51, dst_reg, src_reg); /*SQRTSD dst_reg, src_reg*/
}
void
host_x86_SQRTSS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f51, dst_reg, src_reg); /*SQRTSS dst_reg, src_reg*/
}

void
host_x86_SUBPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0, 0, 0, 2, 0x0f5c, dst_reg, src_reg); /*SUBPS dst_reg, src_reg*/
}
void
host_x86_SUBSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f5c, dst_reg, src_reg); /*SUBSD dst_reg, src_reg*/
}
void
host_x86_SUBSS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f5c, dst_reg, src_reg); /*SUBSS dst_reg, src_reg*/
}
void
host_x86_MOVSS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf3, 0, 0, 2, 0x0f10, dst_reg, src_reg); /*MOVSS dst_reg, src_reg*/
}
void
host_x86_PAVGB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fe0, dst_reg, src_reg); /*PAVGB dst_reg, src_reg*/
}
void
host_x86_PSHUFD_XREG_XREG_IMM(codeblock_t *block, int dst_reg, int src_reg, uint8_t imm)
{
    emit_rr_imm8(block, 0x66, 0, 2, 0x0f70, dst_reg, src_reg, imm); /*PSHUFD dst_reg, src_reg, imm*/
}
void
host_x86_PSHUFLW_XREG_XREG_IMM(codeblock_t *block, int dst_reg, int src_reg, uint8_t imm)
{
    emit_rr_imm8(block, 0xf2, 0, 2, 0x0f70, dst_reg, src_reg, imm); /*PSHUFLW dst_reg, src_reg, imm*/
}

void
host_x86_UNPCKLPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0, 0, 0, 2, 0x0f14, dst_reg, src_reg); /*UNPCKLPS dst_reg, src_reg*/
}
void
host_x86_PUNPCKLQDQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0f6c, dst_reg, src_reg); /*PUNPCKLQDQ dst_reg, src_reg*/
}
void
host_x86_HADDPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f7c, dst_reg, src_reg); /*HADDPS dst_reg, src_reg*/
}
void
host_x86_HSUBPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0xf2, 0, 0, 2, 0x0f7d, dst_reg, src_reg); /*HSUBPS dst_reg, src_reg*/
}

static inline void
emit_vex3_xmm(codeblock_t *block, uint8_t mmmmm, uint8_t pp, int w, uint8_t op, int dst_reg, int src_a, int src_b)
{
    uint8_t vex1  = (uint8_t) (((dst_reg & 8) ? 0 : 0x80) | 0x40 | ((src_b & 8) ? 0 : 0x20) | (mmmmm & 0x1f));
    uint8_t vex2  = (uint8_t) (((w & 1) << 7) | (((~src_a) & 0x0f) << 3) | (pp & 3));
    uint8_t modrm = (uint8_t) (0xc0 | ((dst_reg & 7) << 3) | (src_b & 7));

    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0xc4, vex1, vex2, op);
    codegen_addbyte(block, modrm);
}

void
host_x86_VADDSD_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x03, 0, 0x58, dst_reg, src_a, src_b);
}
void
host_x86_VSUBSD_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x03, 0, 0x5c, dst_reg, src_a, src_b);
}
void
host_x86_VMULSD_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x03, 0, 0x59, dst_reg, src_a, src_b);
}
void
host_x86_VDIVSD_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x03, 0, 0x5e, dst_reg, src_a, src_b);
}
void
host_x86_VMAXPS_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x00, 0, 0x5f, dst_reg, src_a, src_b);
}
void
host_x86_VMINPS_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x00, 0, 0x5d, dst_reg, src_a, src_b);
}
void
host_x86_VPUNPCKLQDQ_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x01, 0, 0x6c, dst_reg, src_a, src_b);
}
void
host_x86_VHADDPS_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x03, 0, 0x7c, dst_reg, src_a, src_b);
}
void
host_x86_VHSUBPS_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_a, int src_b)
{
    emit_vex3_xmm(block, 0x01, 0x03, 0, 0x7d, dst_reg, src_a, src_b);
}
void
host_x86_PSRLW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fd1, dst_reg, src_reg);
}
void
host_x86_PSRLD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fd2, dst_reg, src_reg);
}
void
host_x86_PSRLQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fd3, dst_reg, src_reg);
}
void
host_x86_PSRAW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fe1, dst_reg, src_reg);
}
void
host_x86_PSRAD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0fe2, dst_reg, src_reg);
}
void
host_x86_PSLLW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ff1, dst_reg, src_reg);
}
void
host_x86_PSLLD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ff2, dst_reg, src_reg);
}
void
host_x86_PSLLQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    emit_rr(block, 0x66, 0, 0, 2, 0x0ff3, dst_reg, src_reg);
}

/* VFNMADD213SD dst_reg, src_reg_a, src_reg_b:
   dst_reg[63:0] = -(dst_reg[63:0] * src_reg_a[63:0]) + src_reg_b[63:0]
   Encoding: VEX.LIG.66.0F38.W1 AD /r (dst=ModRM.reg, src_a=VEX.vvvv, src_b=ModRM.rm). */
void
host_x86_VFNMADD213SD_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg_a, int src_reg_b)
{
    uint8_t vex1 = (uint8_t) (((dst_reg & 8) ? 0 : 0x80) | 0x40 | ((src_reg_b & 8) ? 0 : 0x20) | 0x02);
    uint8_t vex2 = (uint8_t) (0x80 | (((~src_reg_a) & 0x0f) << 3) | 0x01);
    uint8_t modrm = (uint8_t) (0xc0 | ((dst_reg & 7) << 3) | (src_reg_b & 7));

    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0xc4, vex1, vex2, 0xad);
    codegen_addbyte(block, modrm);
}

void
host_x86_XORPD_XREG_ABS(codeblock_t *block, int dst_reg, const void *p)
{
    emit_xreg_abs(block, 0x66, 0x0f57, dst_reg, p); /*XORPD dst_reg, [p]*/
}

/* MOVDQU [base_reg + offset], src_reg: a whole XMM register to the stack
   frame (the Windows x64 prologue saving XMM6-XMM15). */
void
host_x86_MOVDQU_BASE_OFFSET_XREG(codeblock_t *block, int base_reg, int offset, int src_reg)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f7f, src_reg, base_reg, NO_INDEX, 0, offset, DISP_AUTO, 0, 0); /*MOVDQU [base_reg+offset], src_reg*/
}

/* MOVDQU dst_reg, [base_reg + offset]: and back. */
void
host_x86_MOVDQU_XREG_BASE_OFFSET(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f6f, dst_reg, base_reg, NO_INDEX, 0, offset, DISP_AUTO, 0, 0); /*MOVDQU dst_reg, [base_reg+offset]*/
}

#endif
