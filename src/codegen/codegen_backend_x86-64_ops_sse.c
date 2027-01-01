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

void
host_x86_ADDPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 3);
    codegen_addbyte3(block, 0x0f, 0x58, 0xc0 | src_reg | (dst_reg << 3)); /*ADDPS dst_reg, src_reg*/
}
void
host_x86_ADDSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf2, 0x0f, 0x58, 0xc0 | src_reg | (dst_reg << 3));
}

void
host_x86_CMPPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg, int type)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x0f, 0xc2, 0xc0 | src_reg | (dst_reg << 3), type); /*CMPPS dst_reg, src_reg, type*/
}

void
host_x86_COMISD_XREG_XREG(codeblock_t *block, int src_reg_a, int src_reg_b)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x2e, 0xc0 | src_reg_b | (src_reg_a << 3));
}

void
host_x86_CVTDQ2PS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 3);
    codegen_addbyte3(block, 0x0f, 0x5b, 0xc0 | src_reg | (dst_reg << 3)); /*CVTDQ2PS dst_reg, src_reg*/
}
void
host_x86_CVTPS2DQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x5b, 0xc0 | src_reg | (dst_reg << 3)); /*CVTPS2DQ dst_reg, src_reg*/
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
host_x86_CVTSD2SS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf2, 0x0f, 0x5a, 0xc0 | src_reg | (dst_reg << 3));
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
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf3, 0x0f, 0x5a, 0xc0 | src_reg | (dst_reg << 3));
}
void
host_x86_CVTSS2SD_XREG_BASE_INDEX(codeblock_t *block, int dst_reg, int base_reg, int idx_reg)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f5a, dst_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*CVTSS2SD XMMx, [base_reg + idx_reg]*/
}

void
host_x86_DIVSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf2, 0x0f, 0x5e, 0xc0 | src_reg | (dst_reg << 3));
}
/*FMA3. XMM0-XMM7 only, as the rest here*/
void
host_x86_VFNMADD231SD_XREG_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg_a, int src_reg_b)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte3(block, 0xc4, 0xe2, 0x81 | ((~src_reg_a & 0xf) << 3));
    codegen_addbyte2(block, 0xbd, 0xc0 | src_reg_b | (dst_reg << 3)); /*VFNMADD231SD dst_reg, src_reg_a, src_reg_b: dst -= a * b, rounded once*/
}
void
host_x86_DIVSS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf3, 0x0f, 0x5e, 0xc0 | src_reg | (dst_reg << 3)); /*DIVSS dst_reg, src_reg*/
}

void
host_x86_LDMXCSR(codeblock_t *block, void *p)
{
    int64_t offset = (int64_t) (uintptr_t) p - ((int64_t) (uintptr_t) &cpu_state + 128);

    if (offset >= INT32_MIN && offset <= INT32_MAX)
        emit_mem(block, 0, 0, 0, 2, 0x0fae, 2, REG_RBP, NO_INDEX, 0, (int32_t) offset, DISP_AUTO, 0, 0);
    else {
        host_x86_MOV64_REG_IMM(block, REG_R9, (uintptr_t) p);
        emit_mem(block, 0, 0, 0, 2, 0x0fae, 2, REG_R9, NO_INDEX, 0, 0, DISP_AUTO, 0, 0);
    }
}

void
host_x86_MAXSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf2, 0x0f, 0x5f, 0xc0 | src_reg | (dst_reg << 3)); /*MAXSD dst_reg, src_reg*/
}

void
host_x86_MOVD_BASE_INDEX_XREG(codeblock_t *block, int base_reg, int idx_reg, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0f7e, src_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*MOVD [base_reg + idx_reg], XMMx*/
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
    int64_t offset = (int64_t) (uintptr_t) p - ((int64_t) (uintptr_t) &cpu_state + 128);

    if (src_reg & 8)
        fatal("host_x86_MOVQ_ABS_REG reg & 8\n");
    codegen_link_store(block, p, 8);

    if (offset >= -128 && offset <= 127) {
        codegen_alloc_bytes(block, 5);
        codegen_addbyte4(block, 0x66, 0x0f, 0xd6, 0x45 | (src_reg << 3)); /*MOVQ offset[EBP], src_reg*/
        codegen_addbyte(block, offset);
    } else if (offset >= INT32_MIN && offset <= INT32_MAX) {
        /* CPU state and temporaries can lie outside the short displacement. */
        codegen_alloc_bytes(block, 8);
        codegen_addbyte4(block, 0x66, 0x0f, 0xd6, 0x85 | (src_reg << 3));
        codegen_addlong(block, (uint32_t) offset);
    } else {
        if ((uintptr_t) p >> 32)
            fatal("host_x86_MOVQ_ABS_XREG - out of range %p\n", p);
        emit_abs32(block, 0x66, 0, 0, 2, 0x0fd6, src_reg, (uint32_t) (uintptr_t) p, 0, 0);
    }
}
void
host_x86_MOVQ_ABS_REG_REG_SHIFT_XREG(codeblock_t *block, uint32_t addr, int src_reg_a, int src_reg_b, int shift, int src_reg)
{
    if ((src_reg & 8) || (src_reg_a & 8) || (src_reg_b & 8))
        fatal("host_x86_MOVQ_ABS_REG_REG_SHIFT_REG - bad reg\n");

    if (addr < 0x80 || addr >= 0xffffff80) {
        codegen_alloc_bytes(block, 6);
        codegen_addbyte3(block, 0x66, 0x0f, 0xd6); /*MOVQ addr[src_reg_a + src_reg_b << shift], XMMx*/
        codegen_addbyte3(block, 0x44 | (src_reg << 3), src_reg_a | (src_reg_b << 3) | (shift << 6), addr & 0xff);
    } else {
        codegen_alloc_bytes(block, 9);
        codegen_addbyte3(block, 0x66, 0x0f, 0xd6); /*MOVQ addr[src_reg_a + src_reg_b << shift], XMMx*/
        codegen_addbyte2(block, 0x84 | (src_reg << 3), src_reg_a | (src_reg_b << 3) | (shift << 6));
        codegen_addlong(block, addr);
    }
}

void
host_x86_MOVQ_BASE_INDEX_XREG(codeblock_t *block, int base_reg, int idx_reg, int src_reg)
{
    emit_mem(block, 0x66, 0, 0, 2, 0x0fd6, src_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*MOVQ [base_reg + idx_reg], XMMx*/
}
void
host_x86_MOVQ_BASE_OFFSET_XREG(codeblock_t *block, int base_reg, int offset, int src_reg)
{
    if (offset >= -128 && offset < 127) {
        if (base_reg == REG_RSP) {
            codegen_alloc_bytes(block, 6);
            codegen_addbyte4(block, 0x66, 0x0f, 0xd6, 0x44 | (src_reg << 3)); /*MOVQ [RSP + offset], XMMx*/
            codegen_addbyte2(block, 0x24, offset);
        } else {
            codegen_alloc_bytes(block, 5);
            codegen_addbyte4(block, 0x66, 0x0f, 0xd6, 0x40 | base_reg | (src_reg << 3)); /*MOVQ [base_reg + offset], XMMx*/
            codegen_addbyte(block, offset);
        }
    } else
        fatal("MOVQ_BASE_OFFSET_XREG - offset %i\n", offset);
}

void
host_x86_MOVQ_XREG_ABS(codeblock_t *block, int dst_reg, void *p)
{
    int64_t offset = (int64_t) (uintptr_t) p - ((int64_t) (uintptr_t) &cpu_state + 128);

    if (dst_reg & 8)
        fatal("host_x86_MOVQ_REG_ABS reg & 8\n");

    if (offset >= -128 && offset <= 127) {
        codegen_alloc_bytes(block, 5);
        codegen_addbyte4(block, 0xf3, 0x0f, 0x7e, 0x45 | (dst_reg << 3)); /*MOVQ offset[EBP], src_reg*/
        codegen_addbyte(block, offset);
    } else if (offset >= INT32_MIN && offset <= INT32_MAX) {
        /* CPU state and temporaries can lie outside the short displacement. */
        codegen_alloc_bytes(block, 8);
        codegen_addbyte4(block, 0xf3, 0x0f, 0x7e, 0x85 | (dst_reg << 3));
        codegen_addlong(block, (uint32_t) offset);
    } else {
        if ((uintptr_t) p >> 32)
            fatal("host_x86_MOVQ_XREG_ABS - out of range %p\n", p);
        emit_abs32(block, 0xf3, 0, 0, 2, 0x0f7e, dst_reg, (uint32_t) (uintptr_t) p, 0, 0);
    }
}
void
host_x86_MOVQ_XREG_ABS_REG_REG_SHIFT(codeblock_t *block, int dst_reg, uint32_t addr, int src_reg_a, int src_reg_b, int shift)
{
    if ((dst_reg & 8) || (src_reg_a & 8) || (src_reg_b & 8))
        fatal("host_x86_MOVQ_REG_ABS_REG_REG_SHIFT - bad reg\n");

    if (addr < 0x80 || addr >= 0xffffff80) {
        codegen_alloc_bytes(block, 6);
        codegen_addbyte3(block, 0xf3, 0x0f, 0x7e); /*MOVQ XMMx, addr[src_reg_a + src_reg_b << shift]*/
        codegen_addbyte3(block, 0x44 | (dst_reg << 3), src_reg_a | (src_reg_b << 3) | (shift << 6), addr & 0xff);
    } else {
        codegen_alloc_bytes(block, 9);
        codegen_addbyte3(block, 0xf3, 0x0f, 0x7e); /*MOVQ XMMx, addr[src_reg_a + src_reg_b << shift]*/
        codegen_addbyte2(block, 0x84 | (dst_reg << 3), src_reg_a | (src_reg_b << 3) | (shift << 6));
        codegen_addlong(block, addr);
    }
}
void
host_x86_MOVQ_XREG_BASE_INDEX(codeblock_t *block, int dst_reg, int base_reg, int idx_reg)
{
    emit_mem(block, 0xf3, 0, 0, 2, 0x0f7e, dst_reg, base_reg, idx_reg, 0, 0, DISP_AUTO, 0, 0); /*MOVQ XMMx, [base_reg + idx_reg]*/
}
void
host_x86_MOVQ_XREG_BASE_OFFSET(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    if (offset >= -128 && offset < 127) {
        if (base_reg == REG_ESP) {
            codegen_alloc_bytes(block, 6);
            codegen_addbyte4(block, 0xf3, 0x0f, 0x7e, 0x44 | (dst_reg << 3)); /*MOVQ XMMx, [ESP + offset]*/
            codegen_addbyte2(block, 0x24, offset);
        } else {
            codegen_alloc_bytes(block, 5);
            codegen_addbyte4(block, 0xf3, 0x0f, 0x7e, 0x40 | base_reg | (dst_reg << 3)); /*MOVQ XMMx, [base_reg + offset]*/
            codegen_addbyte(block, offset);
        }
    } else
        fatal("MOVQ_REG_BASE_OFFSET - offset %i\n", offset);
}

void
host_x86_MOVQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf3, 0x0f, 0x7e, 0xc0 | src_reg | (dst_reg << 3)); /*MOVQ dst_reg, src_reg*/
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
    codegen_alloc_bytes(block, 3);
    codegen_addbyte3(block, 0x0f, 0x5f, 0xc0 | src_reg | (dst_reg << 3)); /*MAXPS dst_reg, src_reg*/
}
void
host_x86_MINPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 3);
    codegen_addbyte3(block, 0x0f, 0x5d, 0xc0 | src_reg | (dst_reg << 3)); /*MINPS dst_reg, src_reg*/
}

void
host_x86_MULPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 3);
    codegen_addbyte3(block, 0x0f, 0x59, 0xc0 | src_reg | (dst_reg << 3)); /*MULPS dst_reg, src_reg*/
}
void
host_x86_MULSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf2, 0x0f, 0x59, 0xc0 | src_reg | (dst_reg << 3));
}

void
host_x86_PACKSSWB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 9);
    codegen_addbyte4(block, 0x66, 0x0f, 0x63, 0xc0 | src_reg | (dst_reg << 3)); /*PACKSSWB dst_reg, src_reg*/
    codegen_addbyte4(block, 0x66, 0x0f, 0x70, 0xc0 | dst_reg | (dst_reg << 3)); /*PSHUFD dst_reg, dst_reg, 0x88 (move bits 64-95 to 32-63)*/
    codegen_addbyte(block, 0x88);
}
void
host_x86_PACKSSDW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 9);
    codegen_addbyte4(block, 0x66, 0x0f, 0x6b, 0xc0 | src_reg | (dst_reg << 3)); /*PACKSSDW dst_reg, src_reg*/
    codegen_addbyte4(block, 0x66, 0x0f, 0x70, 0xc0 | dst_reg | (dst_reg << 3)); /*PSHUFD dst_reg, dst_reg, 0x88 (move bits 64-95 to 32-63)*/
    codegen_addbyte(block, 0x88);
}
void
host_x86_PACKUSWB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 9);
    codegen_addbyte4(block, 0x66, 0x0f, 0x67, 0xc0 | src_reg | (dst_reg << 3)); /*PACKUSWB dst_reg, src_reg*/
    codegen_addbyte4(block, 0x66, 0x0f, 0x70, 0xc0 | dst_reg | (dst_reg << 3)); /*PSHUFD dst_reg, dst_reg, 0x88 (move bits 64-95 to 32-63)*/
    codegen_addbyte(block, 0x88);
}

void
host_x86_PADDB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xfc, 0xc0 | src_reg | (dst_reg << 3)); /*PADDB dst_reg, src_reg*/
}
void
host_x86_PADDW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xfd, 0xc0 | src_reg | (dst_reg << 3)); /*PADDW dst_reg, src_reg*/
}
void
host_x86_PADDD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xfe, 0xc0 | src_reg | (dst_reg << 3)); /*PADDD dst_reg, src_reg*/
}
void
host_x86_PADDSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xec, 0xc0 | src_reg | (dst_reg << 3)); /*PADDSB dst_reg, src_reg*/
}
void
host_x86_PADDSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xed, 0xc0 | src_reg | (dst_reg << 3)); /*PADDSW dst_reg, src_reg*/
}
void
host_x86_PADDUSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xdc, 0xc0 | src_reg | (dst_reg << 3)); /*PADDUSB dst_reg, src_reg*/
}
void
host_x86_PADDUSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xdd, 0xc0 | src_reg | (dst_reg << 3)); /*PADDUSW dst_reg, src_reg*/
}

void
host_x86_PAND_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xdb, 0xc0 | src_reg | (dst_reg << 3)); /*PAND dst_reg, src_reg*/
}
void
host_x86_PANDN_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xdf, 0xc0 | src_reg | (dst_reg << 3)); /*PANDN dst_reg, src_reg*/
}
void
host_x86_POR_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xeb, 0xc0 | src_reg | (dst_reg << 3)); /*POR dst_reg, src_reg*/
}
void
host_x86_PXOR_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xef, 0xc0 | src_reg | (dst_reg << 3)); /*PXOR dst_reg, src_reg*/
}

void
host_x86_PCMPEQB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x74, 0xc0 | src_reg | (dst_reg << 3)); /*PCMPEQB dst_reg, src_reg*/
}
void
host_x86_PCMPEQW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x75, 0xc0 | src_reg | (dst_reg << 3)); /*PCMPEQW dst_reg, src_reg*/
}
void
host_x86_PCMPEQD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x76, 0xc0 | src_reg | (dst_reg << 3)); /*PCMPEQD dst_reg, src_reg*/
}
void
host_x86_PCMPGTB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x64, 0xc0 | src_reg | (dst_reg << 3)); /*PCMPGTB dst_reg, src_reg*/
}
void
host_x86_PCMPGTW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x65, 0xc0 | src_reg | (dst_reg << 3)); /*PCMPGTW dst_reg, src_reg*/
}
void
host_x86_PCMPGTD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x66, 0xc0 | src_reg | (dst_reg << 3)); /*PCMPGTD dst_reg, src_reg*/
}

void
host_x86_PMADDWD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xf5, 0xc0 | src_reg | (dst_reg << 3)); /*PMULLW dst_reg, src_reg*/
}
void
host_x86_PMULHW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xe5, 0xc0 | src_reg | (dst_reg << 3)); /*PMULLW dst_reg, src_reg*/
}
void
host_x86_PMULLW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xd5, 0xc0 | src_reg | (dst_reg << 3)); /*PMULLW dst_reg, src_reg*/
}

void
host_x86_PSLLW_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x71, 0xc0 | 0x30 | dst_reg); /*PSLLW dst_reg, imm*/
    codegen_addbyte(block, shift);
}
void
host_x86_PSLLD_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x72, 0xc0 | 0x30 | dst_reg); /*PSLLD dst_reg, imm*/
    codegen_addbyte(block, shift);
}
void
host_x86_PSLLQ_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x73, 0xc0 | 0x30 | dst_reg); /*PSLLD dst_reg, imm*/
    codegen_addbyte(block, shift);
}
void
host_x86_PSRAW_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x71, 0xc0 | 0x20 | dst_reg); /*PSRAW dst_reg, imm*/
    codegen_addbyte(block, shift);
}
void
host_x86_PSRAD_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x72, 0xc0 | 0x20 | dst_reg); /*PSRAD dst_reg, imm*/
    codegen_addbyte(block, shift);
}
void
host_x86_PSRLW_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x71, 0xc0 | 0x10 | dst_reg); /*PSRLW dst_reg, imm*/
    codegen_addbyte(block, shift);
}
void
host_x86_PSRLD_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x72, 0xc0 | 0x10 | dst_reg); /*PSRLD dst_reg, imm*/
    codegen_addbyte(block, shift);
}
void
host_x86_PSRLQ_XREG_IMM(codeblock_t *block, int dst_reg, int shift)
{
    codegen_alloc_bytes(block, 5);
    codegen_addbyte4(block, 0x66, 0x0f, 0x73, 0xc0 | 0x10 | dst_reg); /*PSRLD dst_reg, imm*/
    codegen_addbyte(block, shift);
}

void
host_x86_PSLLW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xf1, 0xc0 | src_reg | (dst_reg << 3)); /*PSLLW dst_reg, src_reg*/
}
void
host_x86_PSLLD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xf2, 0xc0 | src_reg | (dst_reg << 3)); /*PSLLD dst_reg, src_reg*/
}
void
host_x86_PSLLQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xf3, 0xc0 | src_reg | (dst_reg << 3)); /*PSLLQ dst_reg, src_reg*/
}
void
host_x86_PSRAW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xe1, 0xc0 | src_reg | (dst_reg << 3)); /*PSRAW dst_reg, src_reg*/
}
void
host_x86_PSRAD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xe2, 0xc0 | src_reg | (dst_reg << 3)); /*PSRAD dst_reg, src_reg*/
}
void
host_x86_PSRLW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xd1, 0xc0 | src_reg | (dst_reg << 3)); /*PSRLW dst_reg, src_reg*/
}
void
host_x86_PSRLD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xd2, 0xc0 | src_reg | (dst_reg << 3)); /*PSRLD dst_reg, src_reg*/
}
void
host_x86_PSRLQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xd3, 0xc0 | src_reg | (dst_reg << 3)); /*PSRLQ dst_reg, src_reg*/
}

void
host_x86_PSUBB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xf8, 0xc0 | src_reg | (dst_reg << 3)); /*PADDB dst_reg, src_reg*/
}
void
host_x86_PSUBW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xf9, 0xc0 | src_reg | (dst_reg << 3)); /*PADDW dst_reg, src_reg*/
}
void
host_x86_PSUBD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xfa, 0xc0 | src_reg | (dst_reg << 3)); /*PADDD dst_reg, src_reg*/
}
void
host_x86_PSUBSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xe8, 0xc0 | src_reg | (dst_reg << 3)); /*PSUBSB dst_reg, src_reg*/
}
void
host_x86_PSUBSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xe9, 0xc0 | src_reg | (dst_reg << 3)); /*PSUBSW dst_reg, src_reg*/
}
void
host_x86_PSUBUSB_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xd8, 0xc0 | src_reg | (dst_reg << 3)); /*PSUBUSB dst_reg, src_reg*/
}
void
host_x86_PSUBUSW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0xd9, 0xc0 | src_reg | (dst_reg << 3)); /*PSUBUSW dst_reg, src_reg*/
}

void
host_x86_PUNPCKHBW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 9);
    codegen_addbyte4(block, 0x66, 0x0f, 0x60, 0xc0 | src_reg | (dst_reg << 3)); /*PUNPCKLBW dst_reg, src_reg*/
    codegen_addbyte4(block, 0x66, 0x0f, 0x70, 0xc0 | dst_reg | (dst_reg << 3)); /*PSHUFD dst_reg, dst_reg, 0xee (move top 64-bits to low 64-bits)*/
    codegen_addbyte(block, 0xee);
}
void
host_x86_PUNPCKHWD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 9);
    codegen_addbyte4(block, 0x66, 0x0f, 0x61, 0xc0 | src_reg | (dst_reg << 3)); /*PUNPCKLWD dst_reg, src_reg*/
    codegen_addbyte4(block, 0x66, 0x0f, 0x70, 0xc0 | dst_reg | (dst_reg << 3)); /*PSHUFD dst_reg, dst_reg, 0xee (move top 64-bits to low 64-bits)*/
    codegen_addbyte(block, 0xee);
}
void
host_x86_PUNPCKHDQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 9);
    codegen_addbyte4(block, 0x66, 0x0f, 0x62, 0xc0 | src_reg | (dst_reg << 3)); /*PUNPCKLDQ dst_reg, src_reg*/
    codegen_addbyte4(block, 0x66, 0x0f, 0x70, 0xc0 | dst_reg | (dst_reg << 3)); /*PSHUFD dst_reg, dst_reg, 0xee (move top 64-bits to low 64-bits)*/
    codegen_addbyte(block, 0xee);
}
void
host_x86_PUNPCKLBW_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x60, 0xc0 | src_reg | (dst_reg << 3)); /*PUNPCKLBW dst_reg, src_reg*/
}
void
host_x86_PUNPCKLWD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x61, 0xc0 | src_reg | (dst_reg << 3)); /*PUNPCKLWD dst_reg, src_reg*/
}
void
host_x86_PUNPCKLDQ_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0x66, 0x0f, 0x62, 0xc0 | src_reg | (dst_reg << 3)); /*PUNPCKLDQ dst_reg, src_reg*/
}

void
host_x86_SQRTSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf2, 0x0f, 0x51, 0xc0 | src_reg | (dst_reg << 3)); /*SQRTSD dst_reg, src_reg*/
}
void
host_x86_SQRTSS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf3, 0x0f, 0x51, 0xc0 | src_reg | (dst_reg << 3)); /*SQRTSS dst_reg, src_reg*/
}

void
host_x86_SUBPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 3);
    codegen_addbyte3(block, 0x0f, 0x5c, 0xc0 | src_reg | (dst_reg << 3)); /*SUBPS dst_reg, src_reg*/
}
void
host_x86_SUBSD_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 4);
    codegen_addbyte4(block, 0xf2, 0x0f, 0x5c, 0xc0 | src_reg | (dst_reg << 3));
}

void
host_x86_UNPCKLPS_XREG_XREG(codeblock_t *block, int dst_reg, int src_reg)
{
    codegen_alloc_bytes(block, 3);
    codegen_addbyte3(block, 0x0f, 0x14, 0xc0 | src_reg | (dst_reg << 3));
}

#endif

/* MOVDQU [base_reg + offset], src_reg: a whole XMM register to the stack
   frame (the Windows x64 prologue saving XMM6/XMM7). */
void
host_x86_MOVDQU_BASE_OFFSET_XREG(codeblock_t *block, int base_reg, int offset, int src_reg)
{
    if ((offset < -128) || (offset > 127) || (base_reg != REG_RSP) || (src_reg & 8))
        fatal("host_x86_MOVDQU_BASE_OFFSET_XREG - base %i offset %i reg %i\n", base_reg, offset, src_reg);

    codegen_alloc_bytes(block, 6);
    codegen_addbyte3(block, 0xf3, 0x0f, 0x7f);
    codegen_addbyte3(block, 0x44 | (src_reg << 3), 0x24, offset); /*MOVDQU [RSP+offset], src_reg*/
}

/* MOVDQU dst_reg, [base_reg + offset]: and back. */
void
host_x86_MOVDQU_XREG_BASE_OFFSET(codeblock_t *block, int dst_reg, int base_reg, int offset)
{
    if ((offset < -128) || (offset > 127) || (base_reg != REG_RSP) || (dst_reg & 8))
        fatal("host_x86_MOVDQU_XREG_BASE_OFFSET - base %i offset %i reg %i\n", base_reg, offset, dst_reg);

    codegen_alloc_bytes(block, 6);
    codegen_addbyte3(block, 0xf3, 0x0f, 0x6f);
    codegen_addbyte3(block, 0x44 | (dst_reg << 3), 0x24, offset); /*MOVDQU dst_reg, [RSP+offset]*/
}
