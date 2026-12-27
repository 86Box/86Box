#ifndef _CODEGEN_IR_DEFS_
#define _CODEGEN_IR_DEFS_

#include "codegen_reg.h"

#define UOP_REG(reg, size, version) ((reg) | (size) | (version << 8))

/*uOP is a barrier. All previous uOPs must have completed before this one executes.
  All registers must have been written back or discarded.
  This should be used when calling external functions that may change any emulated
  registers.*/
#define UOP_TYPE_BARRIER (1u << 31)

/*uOP is a barrier. All previous uOPs must have completed before this one executes.
  All registers must have been written back, but do not have to be discarded.
  This should be used when calling functions that preserve registers, but can cause
  the code block to exit (eg memory load/store functions).*/
#define UOP_TYPE_ORDER_BARRIER (1 << 27)

/*uOP uses source and dest registers*/
#define UOP_TYPE_PARAMS_REGS (1 << 28)
/*uOP uses pointer*/
#define UOP_TYPE_PARAMS_POINTER (1 << 29)
/*uOP uses immediate data*/
#define UOP_TYPE_PARAMS_IMM (1 << 30)

/*uOP is a jump, with the destination uOP in uop->jump_dest_uop. The compiler must
  set jump_dest in the destination uOP to the address of the branch offset to be
  written when known.*/
#define UOP_TYPE_JUMP (1 << 26)
/*uOP is the destination of a jump, and must set the destination offset of the jump
  at compile time.*/
#define UOP_TYPE_JUMP_DEST      (1 << 25)
/*uOP is a jump over a cold region: the uOPs up to its destination run only
  when it is not taken. They end in an unconditional jump out of the block,
  or go on at the destination after a call. The IR treats the jump as an
  order barrier; the register allocator writes nothing back at it, compiles
  the region from a copy of its state there and takes that copy back at the
  destination, a region that goes on loading the registers the copy holds
  first (codegen_ir_compile).*/
#define UOP_TYPE_COLD           (1 << 24)

#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
#    define UOP_TYPE_IR_ORDER (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_COLD)
#else
#    define UOP_TYPE_IR_ORDER (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER)
#endif

#define UOP_LOAD_FUNC_ARG_0     (UOP_TYPE_PARAMS_REGS | 0x00)
#define UOP_LOAD_FUNC_ARG_1     (UOP_TYPE_PARAMS_REGS | 0x01)
#define UOP_LOAD_FUNC_ARG_2     (UOP_TYPE_PARAMS_REGS | 0x02)
#define UOP_LOAD_FUNC_ARG_3     (UOP_TYPE_PARAMS_REGS | 0x03)
#define UOP_LOAD_FUNC_ARG_0_IMM (UOP_TYPE_PARAMS_IMM | 0x08 | UOP_TYPE_BARRIER)
#define UOP_LOAD_FUNC_ARG_1_IMM (UOP_TYPE_PARAMS_IMM | 0x09 | UOP_TYPE_BARRIER)
#define UOP_LOAD_FUNC_ARG_2_IMM (UOP_TYPE_PARAMS_IMM | 0x0a | UOP_TYPE_BARRIER)
#define UOP_LOAD_FUNC_ARG_3_IMM (UOP_TYPE_PARAMS_IMM | 0x0b | UOP_TYPE_BARRIER)
#define UOP_CALL_FUNC           (UOP_TYPE_PARAMS_POINTER | 0x10 | UOP_TYPE_BARRIER)
/*UOP_CALL_INSTRUCTION_FUNC - call instruction handler at p with fetchdat, check return value and exit block if non-zero*/
#define UOP_CALL_INSTRUCTION_FUNC (UOP_TYPE_PARAMS_POINTER | UOP_TYPE_PARAMS_IMM | 0x11 | UOP_TYPE_BARRIER)
#define UOP_STORE_P_IMM           (UOP_TYPE_PARAMS_IMM | 0x12)
#define UOP_STORE_P_IMM_8         (UOP_TYPE_PARAMS_IMM | 0x13)
/*UOP_LOAD_SEG - load segment in src_reg_a to segment p via loadseg(), check return value and exit block if non-zero*/
#define UOP_LOAD_SEG (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x14 | UOP_TYPE_BARRIER)
/*UOP_JMP - jump to ptr*/
#define UOP_JMP (UOP_TYPE_PARAMS_POINTER | 0x15 | UOP_TYPE_ORDER_BARRIER)
/*UOP_CALL_FUNC - call instruction handler at p, dest_reg = return value*/
#define UOP_CALL_FUNC_RESULT (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x16 | UOP_TYPE_BARRIER)
/*UOP_JMP_DEST - jump to ptr*/
#define UOP_JMP_DEST       (UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x17 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
#define UOP_NOP_BARRIER    (UOP_TYPE_BARRIER | 0x18)
#define UOP_STORE_P_IMM_16 (UOP_TYPE_PARAMS_IMM | 0x19)
/*UOP_CALL_FUNC_RESULT_ORDERED - dest_reg = C function at p, with registers written back but left
  loaded. The function must only read guest state*/
#define UOP_CALL_FUNC_RESULT_ORDERED (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x1a | UOP_TYPE_ORDER_BARRIER)

#ifdef DEBUG_EXTRA
/*UOP_LOG_INSTR - log non-recompiled instruction in imm_data*/
#    define UOP_LOG_INSTR (UOP_TYPE_PARAMS_IMM | 0x1f)
#endif

/*UOP_MOV_PTR - dest_reg = p*/
#define UOP_MOV_PTR (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x20)
/*UOP_MOV_IMM - dest_reg = imm_data*/
#define UOP_MOV_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x21)
/*UOP_MOV - dest_reg = src_reg_a*/
#define UOP_MOV (UOP_TYPE_PARAMS_REGS | 0x22)
/*UOP_MOVZX - dest_reg = zero_extend(src_reg_a)*/
#define UOP_MOVZX (UOP_TYPE_PARAMS_REGS | 0x23)
/*UOP_MOVSX - dest_reg = sign_extend(src_reg_a)*/
#define UOP_MOVSX (UOP_TYPE_PARAMS_REGS | 0x24)
/*UOP_MOV_DOUBLE_INT - dest_reg = (double)src_reg_a*/
#define UOP_MOV_DOUBLE_INT (UOP_TYPE_PARAMS_REGS | 0x25)
/*UOP_MOV_INT_DOUBLE - dest_reg = (int)src_reg_a, rounded as the x87 RC says (new_fp_control). imm_data is the
  RC the instruction had when compiled: the backend may convert in that mode directly while new_fp_control
  still says it*/
#define UOP_MOV_INT_DOUBLE (UOP_TYPE_PARAMS_REGS | 0x26)
/*UOP_MOV_INT_DOUBLE_64 - dest_reg = (int64)src_reg_a, or src_reg_b if tag src_reg_c says TAG_UINT64. Rounded
  as UOP_MOV_INT_DOUBLE, imm_data the same*/
#define UOP_MOV_INT_DOUBLE_64 (UOP_TYPE_PARAMS_REGS | 0x27)
/*UOP_MOV_REG_PTR - dest_reg = *p*/
#define UOP_MOV_REG_PTR (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x28)
/*UOP_MOVZX_REG_PTR_8 - dest_reg = *(uint8_t *)p*/
#define UOP_MOVZX_REG_PTR_8 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x29)
/*UOP_MOVZX_REG_PTR_16 - dest_reg = *(uint16_t *)p*/
#define UOP_MOVZX_REG_PTR_16 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x2a)
/*UOP_ADD - dest_reg = src_reg_a + src_reg_b*/
#define UOP_ADD (UOP_TYPE_PARAMS_REGS | 0x30)
/*UOP_ADD_IMM - dest_reg = src_reg_a + immediate*/
#define UOP_ADD_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x31)
/*UOP_AND - dest_reg = src_reg_a & src_reg_b*/
#define UOP_AND (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x32)
/*UOP_AND_IMM - dest_reg = src_reg_a & immediate*/
#define UOP_AND_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x33)
/*UOP_ADD_LSHIFT - dest_reg = src_reg_a + (src_reg_b << imm_data)
  Intended for EA calcluations, imm_data must be between 0 and 3*/
#define UOP_ADD_LSHIFT (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x34)
/*UOP_OR - dest_reg = src_reg_a | src_reg_b*/
#define UOP_OR (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x35)
/*UOP_OR_IMM - dest_reg = src_reg_a | immediate*/
#define UOP_OR_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x36)
/*UOP_SUB - dest_reg = src_reg_a - src_reg_b*/
#define UOP_SUB (UOP_TYPE_PARAMS_REGS | 0x37)
/*UOP_SUB_IMM - dest_reg = src_reg_a - immediate*/
#define UOP_SUB_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x38)
/*UOP_XOR - dest_reg = src_reg_a ^ src_reg_b*/
#define UOP_XOR (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x39)
/*UOP_XOR_IMM - dest_reg = src_reg_a ^ immediate*/
#define UOP_XOR_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x3a)
/*UOP_ANDN - dest_reg = ~src_reg_a & src_reg_b*/
#define UOP_ANDN (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x3b)
/*UOP_SMI_EXIT_IMM - if an SMI is pending, set pc to the immediate and exit block*/
#define UOP_SMI_EXIT_IMM (UOP_TYPE_PARAMS_IMM | 0x3c | UOP_TYPE_ORDER_BARRIER)
/*UOP_SMI_EXIT - if an SMI is pending, exit block, with pc already set*/
#define UOP_SMI_EXIT (0x3d | UOP_TYPE_ORDER_BARRIER)
/*UOP_CALL_REP_STRING - call REP string routine at p with immediate, exit block if it returns non-zero.
  The routine reads and writes the guest registers in cpu_state, so the caller reloads them*/
#define UOP_CALL_REP_STRING (UOP_TYPE_PARAMS_POINTER | UOP_TYPE_PARAMS_IMM | 0x3e | UOP_TYPE_ORDER_BARRIER)
/*UOP_CALL_FUNC_ORDERED - call C function at p with registers written back but left loaded.
  The function must not change anything the IR caches unless the caller reloads it*/
#define UOP_CALL_FUNC_ORDERED (UOP_TYPE_PARAMS_POINTER | 0x3f | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_LOAD_ABS - dest_reg = src_reg_a:[immediate]*/
#define UOP_MEM_LOAD_ABS (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x40 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_LOAD_REG - dest_reg = src_reg_a:[src_reg_b]*/
#define UOP_MEM_LOAD_REG (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x41 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_STORE_ABS - src_reg_a:[immediate] = src_reg_b*/
#define UOP_MEM_STORE_ABS (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x42 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_STORE_REG - src_reg_a:[src_reg_b] = src_reg_c*/
#define UOP_MEM_STORE_REG (UOP_TYPE_PARAMS_REGS | 0x43 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_STORE_IMM_8 - byte src_reg_a:[src_reg_b] = imm_data*/
#define UOP_MEM_STORE_IMM_8 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x44 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_STORE_IMM_16 - word src_reg_a:[src_reg_b] = imm_data*/
#define UOP_MEM_STORE_IMM_16 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x45 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_STORE_IMM_32 - long src_reg_a:[src_reg_b] = imm_data*/
#define UOP_MEM_STORE_IMM_32 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x46 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_LOAD_SINGLE - dest_reg = (float)src_reg_a:[src_reg_b]*/
#define UOP_MEM_LOAD_SINGLE (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x47 | UOP_TYPE_ORDER_BARRIER)
/*UOP_CMP_IMM_JZ - if (src_reg_a == imm_data) then jump to ptr*/
#define UOP_CMP_IMM_JZ (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x48 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_LOAD_DOUBLE - dest_reg = (double)src_reg_a:[src_reg_b]*/
#define UOP_MEM_LOAD_DOUBLE (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x49 | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_STORE_SINGLE - src_reg_a:[src_reg_b] = src_reg_c*/
#define UOP_MEM_STORE_SINGLE (UOP_TYPE_PARAMS_REGS | 0x4a | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_STORE_DOUBLE - src_reg_a:[src_reg_b] = src_reg_c*/
#define UOP_MEM_STORE_DOUBLE (UOP_TYPE_PARAMS_REGS | 0x4b | UOP_TYPE_ORDER_BARRIER)
/*UOP_CMP_JB - if (src_reg_a < src_reg_b) then jump to ptr*/
#define UOP_CMP_JB (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x4c | UOP_TYPE_ORDER_BARRIER)
/*UOP_CMP_JNBE - if (src_reg_a > src_reg_b) then jump to ptr*/
#define UOP_CMP_JNBE (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x4d | UOP_TYPE_ORDER_BARRIER)
/*UOP_MEM_LOAD_REG_EA - dest_reg = src_reg_a:[src_reg_b], 16 or 32 bits, loaded directly
  whenever the interpreter's geteaw/geteal would read through eal_r*/
#define UOP_MEM_LOAD_REG_EA (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x4e | UOP_TYPE_ORDER_BARRIER)

/*UOP_SAR - dest_reg = src_reg_a >> src_reg_b*/
#define UOP_SAR (UOP_TYPE_PARAMS_REGS | 0x50)
/*UOP_SAR_IMM - dest_reg = src_reg_a >> immediate*/
#define UOP_SAR_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x51)
/*UOP_SHL - dest_reg = src_reg_a << src_reg_b*/
#define UOP_SHL (UOP_TYPE_PARAMS_REGS | 0x52)
/*UOP_SHL_IMM - dest_reg = src_reg_a << immediate*/
#define UOP_SHL_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x53)
/*UOP_SHR - dest_reg = src_reg_a >> src_reg_b*/
#define UOP_SHR (UOP_TYPE_PARAMS_REGS | 0x54)
/*UOP_SHR_IMM - dest_reg = src_reg_a >> immediate*/
#define UOP_SHR_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x55)
/*UOP_ROL - dest_reg = src_reg_a rotate<< src_reg_b*/
#define UOP_ROL (UOP_TYPE_PARAMS_REGS | 0x56)
/*UOP_ROL_IMM - dest_reg = src_reg_a rotate<< immediate*/
#define UOP_ROL_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x57)
/*UOP_ROR - dest_reg = src_reg_a rotate>> src_reg_b*/
#define UOP_ROR (UOP_TYPE_PARAMS_REGS | 0x58)
/*UOP_ROR_IMM - dest_reg = src_reg_a rotate>> immediate*/
#define UOP_ROR_IMM (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x59)

/*UOP_CMP_IMM_JZ_DEST - if (src_reg_a == imm_data) then jump to ptr*/
#define UOP_CMP_IMM_JZ_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x60 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_IMM_JNZ_DEST - if (src_reg_a != imm_data) then jump to ptr*/
#define UOP_CMP_IMM_JNZ_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x61 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_IMM_JZ_DEST_COLD - UOP_CMP_IMM_JZ_DEST over a cold region*/
#define UOP_CMP_IMM_JZ_DEST_COLD (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x6e | UOP_TYPE_COLD | UOP_TYPE_JUMP)
/*UOP_TEST_IMM_JZ_DEST_COLD - if (!(src_reg_a & imm_data)) then jump to ptr, over a
  cold region*/
#define UOP_TEST_IMM_JZ_DEST_COLD (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x7b | UOP_TYPE_COLD | UOP_TYPE_JUMP)

/*UOP_CMP_JB_DEST - if (src_reg_a < src_reg_b) then jump to ptr*/
#define UOP_CMP_JB_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x62 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JNB_DEST - if (src_reg_a >= src_reg_b) then jump to ptr*/
#define UOP_CMP_JNB_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x63 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JO_DEST - if (src_reg_a < src_reg_b) then jump to ptr*/
#define UOP_CMP_JO_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x64 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JNO_DEST - if (src_reg_a >= src_reg_b) then jump to ptr*/
#define UOP_CMP_JNO_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x65 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JZ_DEST - if (src_reg_a == src_reg_b) then jump to ptr*/
#define UOP_CMP_JZ_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x66 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JNZ_DEST - if (src_reg_a != src_reg_b) then jump to ptr*/
#define UOP_CMP_JNZ_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x67 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JL_DEST - if (signed)(src_reg_a < src_reg_b) then jump to ptr*/
#define UOP_CMP_JL_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x68 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JNL_DEST - if (signed)(src_reg_a >= src_reg_b) then jump to ptr*/
#define UOP_CMP_JNL_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x69 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JBE_DEST - if (src_reg_a <= src_reg_b) then jump to ptr*/
#define UOP_CMP_JBE_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x6a | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JNBE_DEST - if (src_reg_a > src_reg_b) then jump to ptr*/
#define UOP_CMP_JNBE_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x6b | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JLE_DEST - if (signed)(src_reg_a <= src_reg_b) then jump to ptr*/
#define UOP_CMP_JLE_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x6c | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_JNLE_DEST - if (signed)(src_reg_a > src_reg_b) then jump to ptr*/
#define UOP_CMP_JNLE_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x6d | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)

/*UOP_TEST_JNS_DEST - if (src_reg_a positive) then jump to ptr*/
#define UOP_TEST_JNS_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x70 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_TEST_JS_DEST - if (src_reg_a positive) then jump to ptr*/
#define UOP_TEST_JS_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0x71 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_CMP_SET - dest_reg = (src_reg_a CMP src_reg_b satisfies condition imm) ? 1 : 0.
  imm is a uop_cc_t; sources are both B, both W or both L, dest is L*/
#define UOP_CMP_SET (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x72)
/*UOP_TEST_SET - dest_reg = (src_reg_a TEST src_reg_a satisfies condition imm) ? 1 : 0.
  imm is UOP_CC_Z, UOP_CC_NZ, UOP_CC_S or UOP_CC_NS; dest is L*/
#define UOP_TEST_SET (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x73)
/*UOP_BSWAP - dest_reg = src_reg_a with its four bytes reversed; both L*/
#define UOP_BSWAP (UOP_TYPE_PARAMS_REGS | 0x74)
/*UOP_IMUL - dest_reg = low 32 bits of (signed)src_reg_a * (signed)src_reg_b; all L*/
#define UOP_IMUL (UOP_TYPE_PARAMS_REGS | 0x75)
/*UOP_IMUL_OV - dest_reg = 1 if (signed)src_reg_a * (signed)src_reg_b doesn't fit
  in 32 bits, else 0; all L*/
#define UOP_IMUL_OV (UOP_TYPE_PARAMS_REGS | 0x76)
/*UOP_MUL_HI - dest_reg = high 32 bits of (unsigned)src_reg_a * (unsigned)src_reg_b; all L*/
#define UOP_MUL_HI (UOP_TYPE_PARAMS_REGS | 0x77)
/*UOP_IMUL_HI - dest_reg = high 32 bits of (signed)src_reg_a * (signed)src_reg_b; all L*/
#define UOP_IMUL_HI (UOP_TYPE_PARAMS_REGS | 0x78)
/*UOP_BSF - dest_reg = src_reg_a ? index of its lowest set bit : src_reg_b; all L*/
#define UOP_BSF (UOP_TYPE_PARAMS_REGS | 0x79)
/*UOP_BSR - dest_reg = src_reg_a ? index of its highest set bit : src_reg_b; all L*/
#define UOP_BSR (UOP_TYPE_PARAMS_REGS | 0x7a)

/*UOP_FP_ENTER - must be called before any FPU register accessed*/
#define UOP_FP_ENTER (UOP_TYPE_PARAMS_IMM | 0x80 | UOP_TYPE_BARRIER)
/*UOP_FP_ENTER_ORDERED - UOP_FP_ENTER with registers written back but left loaded. The #NM path
  raises the exception and leaves the block, so nothing the IR caches changes on the path that
  continues*/
#define UOP_FP_ENTER_ORDERED (UOP_TYPE_PARAMS_IMM | 0x8b | UOP_TYPE_ORDER_BARRIER)
/*UOP_FADD - (floating point) dest_reg = src_reg_a + src_reg_b*/
#define UOP_FADD (UOP_TYPE_PARAMS_REGS | 0x81)
/*UOP_FSUB - (floating point) dest_reg = src_reg_a - src_reg_b*/
#define UOP_FSUB (UOP_TYPE_PARAMS_REGS | 0x82)
/*UOP_FMUL - (floating point) dest_reg = src_reg_a * src_reg_b*/
#define UOP_FMUL (UOP_TYPE_PARAMS_REGS | 0x83)
/*UOP_FDIV - (floating point) dest_reg = src_reg_a / src_reg_b*/
#define UOP_FDIV (UOP_TYPE_PARAMS_REGS | 0x84)
/*UOP_FCOM - dest_reg = flags from compare(src_reg_a, src_reg_b)*/
#define UOP_FCOM (UOP_TYPE_PARAMS_REGS | 0x85)
/*UOP_FABS - dest_reg = fabs(src_reg_a)*/
#define UOP_FABS (UOP_TYPE_PARAMS_REGS | 0x86)
/*UOP_FCHS - dest_reg = fabs(src_reg_a)*/
#define UOP_FCHS (UOP_TYPE_PARAMS_REGS | 0x87)
/*UOP_FTST - dest_reg = flags from compare(src_reg_a, 0)*/
#define UOP_FTST (UOP_TYPE_PARAMS_REGS | 0x88)
/*UOP_FSQRT - dest_reg = fsqrt(src_reg_a)*/
#define UOP_FSQRT (UOP_TYPE_PARAMS_REGS | 0x89)
/*UOP_FROUND_S - dest_reg = (double)(float)src_reg_a (x87 precision control = 24)*/
#define UOP_FROUND_S (UOP_TYPE_PARAMS_REGS | 0x8a)

/*UOP_MMX_ENTER - must be called before any MMX registers accessed*/
#define UOP_MMX_ENTER (UOP_TYPE_PARAMS_IMM | 0x90 | UOP_TYPE_ORDER_BARRIER)
/*UOP_PADDB - (packed byte) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PADDB (UOP_TYPE_PARAMS_REGS | 0x91)
/*UOP_PADDW - (packed word) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PADDW (UOP_TYPE_PARAMS_REGS | 0x92)
/*UOP_PADDD - (packed long) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PADDD (UOP_TYPE_PARAMS_REGS | 0x93)
/*UOP_PADDSB - (packed byte with signed saturation) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PADDSB (UOP_TYPE_PARAMS_REGS | 0x94)
/*UOP_PADDSW - (packed word with signed saturation) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PADDSW (UOP_TYPE_PARAMS_REGS | 0x95)
/*UOP_PADDUSB - (packed byte with unsigned saturation) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PADDUSB (UOP_TYPE_PARAMS_REGS | 0x96)
/*UOP_PADDUSW - (packed word with unsigned saturation) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PADDUSW (UOP_TYPE_PARAMS_REGS | 0x97)
/*UOP_PSUBB - (packed byte) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PSUBB (UOP_TYPE_PARAMS_REGS | 0x98)
/*UOP_PSUBW - (packed word) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PSUBW (UOP_TYPE_PARAMS_REGS | 0x99)
/*UOP_PSUBD - (packed long) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PSUBD (UOP_TYPE_PARAMS_REGS | 0x9a)
/*UOP_PSUBSB - (packed byte with signed saturation) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PSUBSB (UOP_TYPE_PARAMS_REGS | 0x9b)
/*UOP_PSUBSW - (packed word with signed saturation) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PSUBSW (UOP_TYPE_PARAMS_REGS | 0x9c)
/*UOP_PSUBUSB - (packed byte with unsigned saturation) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PSUBUSB (UOP_TYPE_PARAMS_REGS | 0x9d)
/*UOP_PSUBUSW - (packed word with unsigned saturation) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PSUBUSW (UOP_TYPE_PARAMS_REGS | 0x9e)
/*UOP_PSLLW_IMM - (packed word) dest_reg = src_reg_a << immediate*/
#define UOP_PSLLW_IMM (UOP_TYPE_PARAMS_REGS | 0x9f)
/*UOP_PSLLD_IMM - (packed long) dest_reg = src_reg_a << immediate*/
#define UOP_PSLLD_IMM (UOP_TYPE_PARAMS_REGS | 0xa0)
/*UOP_PSLLQ_IMM - (packed quad) dest_reg = src_reg_a << immediate*/
#define UOP_PSLLQ_IMM (UOP_TYPE_PARAMS_REGS | 0xa1)
/*UOP_PSRAW_IMM - (packed word) dest_reg = src_reg_a >> immediate*/
#define UOP_PSRAW_IMM (UOP_TYPE_PARAMS_REGS | 0xa2)
/*UOP_PSRAD_IMM - (packed long) dest_reg = src_reg_a >> immediate*/
#define UOP_PSRAD_IMM (UOP_TYPE_PARAMS_REGS | 0xa3)
/*UOP_PSRLW_IMM - (packed word) dest_reg = src_reg_a >> immediate*/
#define UOP_PSRLW_IMM (UOP_TYPE_PARAMS_REGS | 0xa5)
/*UOP_PSRLD_IMM - (packed long) dest_reg = src_reg_a >> immediate*/
#define UOP_PSRLD_IMM (UOP_TYPE_PARAMS_REGS | 0xa6)
/*UOP_PSRLQ_IMM - (packed quad) dest_reg = src_reg_a >> immediate*/
#define UOP_PSRLQ_IMM (UOP_TYPE_PARAMS_REGS | 0xa7)
/*UOP_PCMPEQB - (packed byte) dest_reg = (src_reg_a == src_reg_b) ? ~0 : 0*/
#define UOP_PCMPEQB (UOP_TYPE_PARAMS_REGS | 0xa8)
/*UOP_PCMPEQW - (packed word) dest_reg = (src_reg_a == src_reg_b) ? ~0 : 0*/
#define UOP_PCMPEQW (UOP_TYPE_PARAMS_REGS | 0xa9)
/*UOP_PCMPEQD - (packed long) dest_reg = (src_reg_a == src_reg_b) ? ~0 : 0*/
#define UOP_PCMPEQD (UOP_TYPE_PARAMS_REGS | 0xaa)
/*UOP_PCMPGTB - (packed signed byte) dest_reg = (src_reg_a > src_reg_b) ? ~0 : 0*/
#define UOP_PCMPGTB (UOP_TYPE_PARAMS_REGS | 0xab)
/*UOP_PCMPGTW - (packed signed word) dest_reg = (src_reg_a > src_reg_b) ? ~0 : 0*/
#define UOP_PCMPGTW (UOP_TYPE_PARAMS_REGS | 0xac)
/*UOP_PCMPGTD - (packed signed long) dest_reg = (src_reg_a > src_reg_b) ? ~0 : 0*/
#define UOP_PCMPGTD (UOP_TYPE_PARAMS_REGS | 0xad)
/*UOP_PUNPCKLBW - (packed byte) dest_reg = interleave low src_reg_a/src_reg_b*/
#define UOP_PUNPCKLBW (UOP_TYPE_PARAMS_REGS | 0xae)
/*UOP_PUNPCKLWD - (packed word) dest_reg = interleave low src_reg_a/src_reg_b*/
#define UOP_PUNPCKLWD (UOP_TYPE_PARAMS_REGS | 0xaf)
/*UOP_PUNPCKLDQ - (packed long) dest_reg = interleave low src_reg_a/src_reg_b*/
#define UOP_PUNPCKLDQ (UOP_TYPE_PARAMS_REGS | 0xb0)
/*UOP_PUNPCKHBW - (packed byte) dest_reg = interleave high src_reg_a/src_reg_b*/
#define UOP_PUNPCKHBW (UOP_TYPE_PARAMS_REGS | 0xb1)
/*UOP_PUNPCKHWD - (packed word) dest_reg = interleave high src_reg_a/src_reg_b*/
#define UOP_PUNPCKHWD (UOP_TYPE_PARAMS_REGS | 0xb2)
/*UOP_PUNPCKHDQ - (packed long) dest_reg = interleave high src_reg_a/src_reg_b*/
#define UOP_PUNPCKHDQ (UOP_TYPE_PARAMS_REGS | 0xb3)
/*UOP_PACKSSWB - dest_reg = interleave src_reg_a/src_reg_b, converting words to bytes with signed saturation*/
#define UOP_PACKSSWB (UOP_TYPE_PARAMS_REGS | 0xb4)
/*UOP_PACKSSDW - dest_reg = interleave src_reg_a/src_reg_b, converting longs to words with signed saturation*/
#define UOP_PACKSSDW (UOP_TYPE_PARAMS_REGS | 0xb5)
/*UOP_PACKUSWB - dest_reg = interleave src_reg_a/src_reg_b, converting words to bytes with unsigned saturation*/
#define UOP_PACKUSWB (UOP_TYPE_PARAMS_REGS | 0xb6)
/*UOP_PMULLW - (packed word) dest_reg = (src_reg_a * src_reg_b) & 0xffff*/
#define UOP_PMULLW (UOP_TYPE_PARAMS_REGS | 0xb7)
/*UOP_PMULHW - (packed word) dest_reg = (src_reg_a * src_reg_b) >> 16*/
#define UOP_PMULHW (UOP_TYPE_PARAMS_REGS | 0xb8)
/*UOP_PMADDWD - (packed word) dest_reg = (src_reg_a * src_reg_b) >> 16*/
#define UOP_PMADDWD (UOP_TYPE_PARAMS_REGS | 0xb9)

/*UOP_PFADD - (packed float) dest_reg = src_reg_a + src_reg_b*/
#define UOP_PFADD (UOP_TYPE_PARAMS_REGS | 0xba)
/*UOP_PFSUB - (packed float) dest_reg = src_reg_a - src_reg_b*/
#define UOP_PFSUB (UOP_TYPE_PARAMS_REGS | 0xbb)
/*UOP_PFMUL - (packed float) dest_reg = src_reg_a * src_reg_b*/
#define UOP_PFMUL (UOP_TYPE_PARAMS_REGS | 0xbc)
/*UOP_PFMAX - (packed float) dest_reg = MAX(src_reg_a, src_reg_b)*/
#define UOP_PFMAX (UOP_TYPE_PARAMS_REGS | 0xbd)
/*UOP_PFMIN - (packed float) dest_reg = MIN(src_reg_a, src_reg_b)*/
#define UOP_PFMIN (UOP_TYPE_PARAMS_REGS | 0xbe)
/*UOP_PFCMPEQ - (packed float) dest_reg = (src_reg_a == src_reg_b) ? ~0 : 0*/
#define UOP_PFCMPEQ (UOP_TYPE_PARAMS_REGS | 0xbf)
/*UOP_PFCMPGE - (packed float) dest_reg = (src_reg_a >= src_reg_b) ? ~0 : 0*/
#define UOP_PFCMPGE (UOP_TYPE_PARAMS_REGS | 0xc0)
/*UOP_PFCMPGT - (packed float) dest_reg = (src_reg_a > src_reg_b) ? ~0 : 0*/
#define UOP_PFCMPGT (UOP_TYPE_PARAMS_REGS | 0xc1)
/*UOP_PF2ID - (packed long)dest_reg = (packed float)src_reg_a*/
#define UOP_PF2ID (UOP_TYPE_PARAMS_REGS | 0xc2)
/*UOP_PF2IW - dest_reg keeps high 32-bit lane from src_reg_a; low 32 bits get truncated low words from src_reg_b floats*/
#define UOP_PF2IW (UOP_TYPE_PARAMS_REGS | 0xc9)
/*UOP_PI2FD - (packed float)dest_reg = (packed long)src_reg_a*/
#define UOP_PI2FD (UOP_TYPE_PARAMS_REGS | 0xc3)
/*UOP_PI2FW - (packed float)dest_reg = sign-extended low words from src_reg_a*/
#define UOP_PI2FW (UOP_TYPE_PARAMS_REGS | 0xca)
/*UOP_PFRCP - (packed float) dest_reg[0] = dest_reg[1] = 1.0 / src_reg[0]*/
#define UOP_PFRCP (UOP_TYPE_PARAMS_REGS | 0xc4)
/*UOP_PFRSQRT - (packed float) dest_reg[0] = dest_reg[1] = 1.0 / sqrt(src_reg[0])*/
#define UOP_PFRSQRT (UOP_TYPE_PARAMS_REGS | 0xc5)
/*UOP_PFACC - (packed float) dest_reg[0] = dest_reg[0] + dest_reg[1], dest_reg[1] = src_reg_b[0] + src_reg_b[1]*/
#define UOP_PFACC (UOP_TYPE_PARAMS_REGS | 0xc6)
/*UOP_PFNACC - (packed float) dest_reg[0] = src_reg_a[0] - src_reg_a[1], dest_reg[1] = src_reg_b[0] - src_reg_b[1]*/
#define UOP_PFNACC (UOP_TYPE_PARAMS_REGS | 0xcb)
/*UOP_PFPNACC - (packed float) dest_reg[0] = src_reg_a[0] - src_reg_a[1], dest_reg[1] = src_reg_b[0] + src_reg_b[1]*/
#define UOP_PFPNACC (UOP_TYPE_PARAMS_REGS | 0xcc)
/*UOP_PSWAPD - (packed float) dest_reg[0] = src_reg_a[1], dest_reg[1] = src_reg_a[0]*/
#define UOP_PSWAPD (UOP_TYPE_PARAMS_REGS | 0xcd)
/*UOP_PMULHRW - (packed word) dest_reg = ((src_reg_a * src_reg_b) + 0x8000) >> 16*/
#define UOP_PMULHRW (UOP_TYPE_PARAMS_REGS | 0xc7)
/*UOP_PAVGUSB - (packed byte) dest_reg = (src_reg_a + src_reg_b + 1) >> 1*/
#define UOP_PAVGUSB (UOP_TYPE_PARAMS_REGS | 0xc8)
/*UOP_FCMP_JWITHIN_DEST - if (src_reg_b < src_reg_a < src_reg_c), all ordered (a NaN
  anywhere fails), then jump to ptr*/
#define UOP_FCMP_JWITHIN_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0xce | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_FCMP_JWITHIN_DEST_COLD - UOP_FCMP_JWITHIN_DEST over a cold region*/
#define UOP_FCMP_JWITHIN_DEST_COLD (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0x6f | UOP_TYPE_COLD | UOP_TYPE_JUMP)
/*UOP_CMP_JNWITHIN - if (src_reg_a < src_reg_b || src_reg_a + imm > src_reg_c), unsigned,
  then jump to ptr*/
#define UOP_CMP_JNWITHIN (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xcf | UOP_TYPE_ORDER_BARRIER)
/*UOP_CMN_IMM_JC - if src_reg_a + imm carries out of 32 bits, then jump to ptr*/
#define UOP_CMN_IMM_JC (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xd5 | UOP_TYPE_ORDER_BARRIER)
/*UOP_CMP_JNWITHIN_TOP - if (src_reg_a < src_reg_b || src_reg_a + imm carries out
  of 32 bits), unsigned, then jump to ptr*/
#define UOP_CMP_JNWITHIN_TOP (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xd6 | UOP_TYPE_ORDER_BARRIER)
/*UOP_FP_CONTROL_SET - src_reg_a is the x87 control word just loaded, one that
  unmasks no set flag: the host rounding state follows its RC field (as
  codegen_set_rounding_mode) and FERR# goes low (as x87_ferr_clear)*/
#define UOP_FP_CONTROL_SET (UOP_TYPE_PARAMS_REGS | 0xd0)
/*UOP_FDIV_JSLOW_DEST - src_reg_c = src_reg_a / src_reg_b as the host rounded it
  (UOP_FDIV); jump to ptr when the x87 divide cannot be finished from that
  quotient: an operand outside the exponent window of x87_divide_fast (a
  memory operand of the single kind in imm is held to the single's normal
  range as well) or a power-of-two quotient. imm is x87_dyn_fdiv's layout.*/
#define UOP_FDIV_JSLOW_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xd1 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_FDIV_FLAGS_JSLOW_DEST - dest_reg = the status word bits the divide
  src_reg_b / src_reg_c with the quotient src_reg_a (UOP_FDIV) raises at the
  precision control: PE from the exact remainder, C1 when the result rounded
  up in magnitude (x87_divide_fast). Jump to ptr when the precision is 24 bits
  (imm) and the quotient is a single-precision midpoint or its single is not
  normal, or when PE is raised and unmasked: those finish as the software
  divide does. The control word is read from cpu_state: the uop is an order
  barrier, so a loaded copy has been written back.*/
#define UOP_FDIV_FLAGS_JSLOW_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xd2 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
/*UOP_FCOM_SIGNED_ZERO - as UOP_FCOM, except that src_reg_a = -0 against
  src_reg_b = +0 (the double images 0x8000000000000000 and 0) reports less
  (C0), the interpreter's FCOMPP answer on a 287XL or later (opFCOMPP, the
  80387 detection case)*/
#define UOP_FCOM_SIGNED_ZERO (UOP_TYPE_PARAMS_REGS | 0xd3)
/*UOP_FCOM_CHKCOP - as UOP_FCOM, except that src_reg_a 0x3fec1a6ff866a936
  against src_reg_b 0x3fec1a6ff866a938 (double images) reports equal (C3),
  the interpreter's x87_compare() case for CHKCOP; with imm_data 1, also
  src_reg_a -0 against src_reg_b +0 reports less (C0), as
  UOP_FCOM_SIGNED_ZERO*/
#define UOP_FCOM_CHKCOP (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xd4)

/*Host memory at p + src_reg_a (an offset, zero-extended), imm_data bytes
  wide (1, 2 or 4 into an L register, zero-extended; 8 into a Q or D
  register): LOAD_PTR_IDX into dest_reg_a, STORE_PTR_IDX from src_reg_b.
  STORE_PTR_REG stores src_reg_a at p itself. For host state no IR register
  holds (the softfloat FPU's): not guest memory, and nothing to fault*/
#define UOP_LOAD_PTR_IDX  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | UOP_TYPE_PARAMS_IMM | 0xd7)
#define UOP_STORE_PTR_IDX (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | UOP_TYPE_PARAMS_IMM | 0xd8)
#define UOP_STORE_PTR_REG (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | UOP_TYPE_PARAMS_IMM | 0xd9)

/*Swaps the 16 bytes at p + src_reg_a with those at p + src_reg_b (offsets,
  zero-extended): a softfloat register with another, where the backend
  has it (CODEGEN_BACKEND_HAS_SWAP16)*/
#define UOP_SWAP_PTR_IDX16 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_POINTER | 0xda)

/*UOP_FADD_RC_S - dest_reg = (double)(float)(src_reg_a + src_reg_b), the sum
  rounded to 53 bits as the x87 RC (new_fp_control) says: FADD of memory with
  RC other than nearest and 24-bit precision (x87_add_rc.h)*/
#define UOP_FADD_RC_S (UOP_TYPE_PARAMS_REGS | 0xdb)

/*Fused host-EFLAGS uops (CODEGEN_BACKEND_HAS_HOST_EFLAGS).
  Condition code is stored in uop->cc (uop_cc_t).*/
#define UOP_CMP_IMM_JCC_DEST  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xdc | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
#define UOP_TEST_REG_JCC_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xdd | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
#define UOP_TEST_IMM_JCC_DEST (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xde | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
#define UOP_ADD_JCC_DEST      (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xdf | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_SUB_JCC_DEST      (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xe0 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_AND_JCC_DEST      (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xe1 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_OR_JCC_DEST       (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xe2 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_XOR_JCC_DEST      (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xe3 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_ADD_IMM_JCC_DEST  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xe4 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_SUB_IMM_JCC_DEST  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xe5 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_AND_IMM_JCC_DEST  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xe6 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_CMP_IMM_SET       (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xe7)
#define UOP_TEST_REG_SET      (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xe8)
#define UOP_TEST_IMM_SET      (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xe9)
/*UOP_FDIV_FLAGS_JOK_DEST_COLD - combined FDIV window + remainder/flags check
  (24/53/64-bit PC) jumping over a cold fdiv_call region when OK.*/
#define UOP_FDIV_FLAGS_JOK_DEST_COLD (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xea | UOP_TYPE_COLD | UOP_TYPE_JUMP)
/*UOP_REBUILD_C_JOK_DEST_COLD - inline CF rebuild for expected flags_op
  (FLAGS_ZN*, FLAGS_ADD*, FLAGS_SUB*), jumping over a cold jit_flags_rebuild_c
  call when flags_op matches.*/
#define UOP_REBUILD_C_JOK_DEST_COLD  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xeb | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_CMP_IMM_JNZ_DEST_COLD    (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xec | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_TEST_IMM_JNZ_DEST_COLD   (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xed | UOP_TYPE_COLD | UOP_TYPE_JUMP)
/*UOP_LEA - dest_reg = (src_reg_a ? src_reg_a : 0) + (src_reg_b ? (src_reg_b << cc) : 0) + imm_data*/
#define UOP_LEA                      (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xee)
/*Additional fused ALU/shift + Jcc and ADD-flags (CMN) uops (M9.3)*/
#define UOP_OR_IMM_JCC_DEST          (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xef | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_XOR_IMM_JCC_DEST         (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xf0 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_SHL_IMM_JCC_DEST         (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xf1 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_SHR_IMM_JCC_DEST         (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xf2 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_SAR_IMM_JCC_DEST         (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xf3 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_CMN_JCC_DEST             (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xf4 | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)
#define UOP_CMN_SET                  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xf5)
/*M10.1a: cold JBE check (CLI/STI) and native host SHLD/SHRD*/
#define UOP_CMP_JBE_DEST_COLD        (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xf6 | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_SHLD_IMM                 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xf7)
#define UOP_SHRD_IMM                 (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0xf8)
#define UOP_SHLD                     (UOP_TYPE_PARAMS_REGS | 0xf9)
#define UOP_SHRD                     (UOP_TYPE_PARAMS_REGS | 0xfa)
/*M10.1b: DIV/IDIV with cold #DE guard and branchless CMOVNZ*/
#define UOP_DIV_JOK_DEST_COLD        (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | UOP_TYPE_PARAMS_POINTER | 0xfb | UOP_TYPE_COLD | UOP_TYPE_JUMP)
#define UOP_CMOVNZ                   (UOP_TYPE_PARAMS_REGS | 0xfc)
/*M10.1b Priority-2: MMX variable shifts & FRNDINT*/
#define UOP_PSRLW                    (UOP_TYPE_PARAMS_REGS | 0xfd)
#define UOP_PSRLD                    (UOP_TYPE_PARAMS_REGS | 0xfe)
#define UOP_PSRLQ                    (UOP_TYPE_PARAMS_REGS | 0xff)
#define UOP_PSRAW                    (UOP_TYPE_PARAMS_REGS | 0x100)
#define UOP_PSRAD                    (UOP_TYPE_PARAMS_REGS | 0x101)
#define UOP_PSLLW                    (UOP_TYPE_PARAMS_REGS | 0x102)
#define UOP_PSLLD                    (UOP_TYPE_PARAMS_REGS | 0x103)
#define UOP_PSLLQ                    (UOP_TYPE_PARAMS_REGS | 0x104)
#define UOP_FRNDINT                  (UOP_TYPE_PARAMS_REGS | UOP_TYPE_PARAMS_IMM | 0x105)

#define UOP_MAX     0x106

#define UOP_INVALID 0xffff

#define UOP_MASK    0xffff

/*Conditions for UOP_CMP_SET and UOP_TEST_SET, numbered as the x86 condition
  codes, so that cc ^ 1 is the opposite condition*/
typedef enum uop_cc_t {
    UOP_CC_O   = 0x0,
    UOP_CC_NO  = 0x1,
    UOP_CC_B   = 0x2,
    UOP_CC_NB  = 0x3,
    UOP_CC_Z   = 0x4,
    UOP_CC_NZ  = 0x5,
    UOP_CC_BE  = 0x6,
    UOP_CC_NBE = 0x7,
    UOP_CC_S   = 0x8,
    UOP_CC_NS  = 0x9,
    UOP_CC_P   = 0xa,
    UOP_CC_NP  = 0xb,
    UOP_CC_L   = 0xc,
    UOP_CC_NL  = 0xd,
    UOP_CC_LE  = 0xe,
    UOP_CC_NLE = 0xf
} uop_cc_t;

typedef struct uop_t {
    uint32_t      type;
    ir_reg_t      dest_reg_a;
    ir_reg_t      src_reg_a;
    ir_reg_t      src_reg_b;
    ir_reg_t      src_reg_c;
#if defined __ARM_EABI__ || defined _ARM_ || defined _M_ARM || defined __aarch64__ || defined _M_ARM64 || defined __loongarch_lp64
    uintptr_t     imm_data;
#else
    uint32_t      imm_data;
#endif
    /*A uop that can leave the block: what its exit adds to cycles first
      (codegen_exit_cycles)*/
    int           imm_data2;
    void         *p;
    ir_host_reg_t dest_reg_a_real;
    ir_host_reg_t src_reg_a_real, src_reg_b_real, src_reg_c_real;
    int           is_a16;
    uint8_t       cc;
    /*Bitmask (0, 1, 3, or 7) of contiguous low address bits statically proven
      to be zero on flat-segment memory ops (codegen_known_align_pass).*/
    uint8_t       known_align;
    /*Intra-block page-base CSE / single-lookup RMW metadata (MEM_CSE_*).*/
    uint8_t       mem_cse_flags;
    uint8_t       mem_cse_span;
    /*On a limit test: the parts of it that may move to the slow path of its
      access. On an access: the parts it makes there (LATE_LIMIT_*,
      codegen_late_limits_pass)*/
    int           late_limits;
    int           jump_dest_uop;
    int           jump_list_next;
    void         *jump_dest;
    uint32_t      pc;
} uop_t;

/*The low limit of a wide0 segment*/
#define LATE_LIMIT_LOW 1
/*A push or pop whose end passes 4 GB on a stack with base 0*/
#define LATE_LIMIT_TOP 2

/*Intra-block page-base CSE & single-lookup RMW flags (uop->mem_cse_flags)*/
#define MEM_CSE_PRODUCER     0x01
#define MEM_CSE_CONSUMER     0x02
#define MEM_CSE_WRITE_LOOKUP 0x04
#define MEM_CSE_SKIP_ALIGN   0x08
#define MEM_CSE_SPAN_CHECK   0x10
#define MEM_CSE_KEEP_RSI     0x20

#define UOP_NR_MAX 4096

typedef struct ir_data_t {
    uop_t               uops[UOP_NR_MAX];
    int                 wr_pos;
    struct codeblock_t *block;
    /*Every uop allocated with UOP_TYPE_JUMP, in order. No uop gains the type
      later*/
    int                 jump_uops[UOP_NR_MAX];
    int                 nr_jump_uops;
} ir_data_t;

/* What an exit taken before the block's end adds to cycles: the cycles
   accumulated so far, and with held what the timing model holds for the
   block's end. codegen_exit_stamp gives it to the uop just generated, whose
   exit path the backend charges (codegen.c) */
extern int  codegen_exit_cycles(int held);
extern void codegen_exit_stamp(ir_data_t *ir, int held);
extern void codegen_record_exit(int pos, int held);
extern void codegen_record_route(int pos, void *p);

/* The exits of the uops generated between codegen_exit_end_charge_begin and
   _end leave where a C call of the last instruction would have raised the
   fault and left at the block's end: they charge what the timing model
   drains there in place of the held cycle (codegen_exit_end_charge_apply,
   from the block's end). For an instruction that ends the block */
extern void codegen_exit_end_charge_begin(ir_data_t *ir);
extern void codegen_exit_end_charge_end(ir_data_t *ir);
extern void codegen_exit_end_charge_apply(ir_data_t *ir, int drain);
extern void codegen_exit_end_charge_clear(void);

/* Whether the exits taken on a fault, or to run an instruction again,
   charge the timing model's held cycle too */
#define EXIT_FAULT_HELD 1

/* The uops that can leave the block: an access or check that faults, a
   call whose nonzero answer leaves (the interpreter's op, a REP string
   routine), and the test for an SMI raised by the instruction before it.
   Each is stamped as it is generated, so every handler's exits charge what
   the block's end would */
static inline int
uop_type_can_fault(uint32_t uop_type)
{
    switch (uop_type & UOP_MASK) {
        case UOP_CALL_INSTRUCTION_FUNC & UOP_MASK:
        case UOP_SMI_EXIT_IMM & UOP_MASK:
        case UOP_SMI_EXIT & UOP_MASK:
        case UOP_CALL_REP_STRING & UOP_MASK:
        case UOP_MEM_LOAD_ABS & UOP_MASK:
        case UOP_MEM_LOAD_REG & UOP_MASK:
        case UOP_MEM_LOAD_REG_EA & UOP_MASK:
        case UOP_MEM_LOAD_SINGLE & UOP_MASK:
        case UOP_MEM_LOAD_DOUBLE & UOP_MASK:
        case UOP_MEM_STORE_ABS & UOP_MASK:
        case UOP_MEM_STORE_REG & UOP_MASK:
        case UOP_MEM_STORE_IMM_8 & UOP_MASK:
        case UOP_MEM_STORE_IMM_16 & UOP_MASK:
        case UOP_MEM_STORE_IMM_32 & UOP_MASK:
        case UOP_MEM_STORE_SINGLE & UOP_MASK:
        case UOP_MEM_STORE_DOUBLE & UOP_MASK:
        case UOP_LOAD_SEG & UOP_MASK:
        case UOP_CMP_IMM_JZ & UOP_MASK:
        case UOP_CMP_JB & UOP_MASK:
        case UOP_CMP_JNBE & UOP_MASK:
        case UOP_CMP_JNWITHIN & UOP_MASK:
        case UOP_CMN_IMM_JC & UOP_MASK:
        case UOP_CMP_JNWITHIN_TOP & UOP_MASK:
            return 1;
        default:
            return 0;
    }
}

static inline uop_t *
uop_alloc(ir_data_t *ir, uint32_t uop_type)
{
    uop_t *uop;

    if (ir->wr_pos >= UOP_NR_MAX)
        fatal("Exceeded uOP max\n");

    uop = &ir->uops[ir->wr_pos++];
    if (uop_type & UOP_TYPE_JUMP)
        ir->jump_uops[ir->nr_jump_uops++] = ir->wr_pos - 1;

    uop->is_a16      = 0;
    uop->cc          = 0;
    uop->late_limits = 0;
    if (uop_type_can_fault(uop_type)) {
        uop->imm_data2 = codegen_exit_cycles(EXIT_FAULT_HELD);
        codegen_record_exit(ir->wr_pos - 1, EXIT_FAULT_HELD);
    } else
        uop->imm_data2 = 0;

    uop->dest_reg_a = invalid_ir_reg;
    uop->src_reg_a  = invalid_ir_reg;
    uop->src_reg_b  = invalid_ir_reg;
    uop->src_reg_c  = invalid_ir_reg;

    uop->pc = cpu_state.oldpc;

    uop->jump_dest_uop  = -1;
    uop->jump_list_next = -1;

    if (uop_type & UOP_TYPE_IR_ORDER)
        dirty_ir_regs[0] = dirty_ir_regs[1] = ~0ULL;

    return uop;
}

static inline uop_t *
uop_alloc_unroll(ir_data_t *ir, uint32_t uop_type)
{
    uop_t *uop;

    if (ir->wr_pos >= UOP_NR_MAX)
        fatal("Exceeded uOP max\n");

    uop = &ir->uops[ir->wr_pos++];
    if (uop_type & UOP_TYPE_JUMP)
        ir->jump_uops[ir->nr_jump_uops++] = ir->wr_pos - 1;

    uop->is_a16      = 0;
    uop->cc          = 0;
    uop->late_limits = 0;

    uop->dest_reg_a = invalid_ir_reg;
    uop->src_reg_a  = invalid_ir_reg;
    uop->src_reg_b  = invalid_ir_reg;
    uop->src_reg_c  = invalid_ir_reg;

    uop->pc = cpu_state.oldpc;

    uop->jump_dest_uop  = -1;
    uop->jump_list_next = -1;

    if (uop_type & UOP_TYPE_IR_ORDER)
        codegen_reg_mark_as_required();

    return uop;
}

static inline void
uop_set_jump_dest(ir_data_t *ir, int jump_uop)
{
    uop_t *uop = &ir->uops[jump_uop];

    uop->jump_dest_uop = ir->wr_pos;
}

static inline int
uop_gen(uint32_t uop_type, ir_data_t *ir)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type = uop_type;

    return ir->wr_pos - 1;
}

static inline int
uop_gen_reg_src1(uint32_t uop_type, ir_data_t *ir, int src_reg_a)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);

    return ir->wr_pos - 1;
}

static inline void
uop_gen_reg_src1_arg(uint32_t uop_type, ir_data_t *ir, UNUSED(int arg), int src_reg_a)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
}

static inline int
uop_gen_reg_src1_imm(uint32_t uop_type, ir_data_t *ir, int src_reg, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg);
    uop->imm_data  = imm;

    return ir->wr_pos - 1;
}

static inline void
uop_gen_reg_dst_imm(uint32_t uop_type, ir_data_t *ir, int dest_reg, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;
    /*A tag set to a constant: valid with TAG_VALID (bit 0) in it, empty as
      TAG_EMPTY (0) (x87.h). No constant has TAG_DENORMAL, which a valid one
      must not (codegen_fpu_guard_stack)*/
    if (((uop_type & UOP_MASK) == (UOP_MOV_IMM & UOP_MASK)) && ((unsigned) (IREG_GET_REG(dest_reg) - IREG_tag0) < 8)) {
        const uint8_t bit = (uint8_t) (1u << (IREG_GET_REG(dest_reg) - IREG_tag0));
        if (imm & 1)
            codegen_fpu_tag_valid |= bit;
        else if (!imm)
            codegen_fpu_tag_empty |= bit;
        if (!(imm & 0x80))
            codegen_fpu_tag_no_i64 |= bit;
    }
}

static inline void
uop_gen_reg_dst_pointer(uint32_t uop_type, ir_data_t *ir, int dest_reg, void *p)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->p          = p;
}

static inline void
uop_gen_reg_dst_src1(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg)
{
    uop_t    *uop      = uop_alloc(ir, uop_type);
    const int src_tag  = IREG_GET_REG(src_reg) - IREG_tag0;
    const int dest_tag = IREG_GET_REG(dest_reg) - IREG_tag0;
    int       valid    = 0;
    int       empty    = 0;
    int       no_i64   = 0;

    /*A tag copied from another keeps what is known of it, read before the
      write forgets the destination's (the two can be one)*/
    if (((uop_type & UOP_MASK) == (UOP_MOV & UOP_MASK)) && ((unsigned) src_tag < 8)) {
        valid  = (codegen_fpu_tag_valid >> src_tag) & 1;
        empty  = (codegen_fpu_tag_empty >> src_tag) & 1;
        no_i64 = (codegen_fpu_tag_no_i64 >> src_tag) & 1;
    }
    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    if ((unsigned) dest_tag < 8) {
        codegen_fpu_tag_valid  |= valid << dest_tag;
        codegen_fpu_tag_empty  |= empty << dest_tag;
        codegen_fpu_tag_no_i64 |= no_i64 << dest_tag;
    }
}

static inline void
uop_gen_reg_dst_src1_imm(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg_a, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg_a);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;
}

static inline int
uop_gen_reg_dst_src1_imm_ret(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg_a, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg_a);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;

    return ir->wr_pos - 1;
}

static inline void
uop_gen_reg_dst_src2(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg_a, int src_reg_b)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg_a);
    uop->src_reg_b  = codegen_reg_read(src_reg_b);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
}

static inline void
uop_gen_reg_dst_src2_imm(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg_a, int src_reg_b, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->is_a16     = 0;    
    uop->src_reg_a  = codegen_reg_read(src_reg_a);
    if (src_reg_b == IREG_eaa16) {
        uop->src_reg_b  = codegen_reg_read(IREG_eaaddr);
        uop->is_a16     = 1;
    } else
        uop->src_reg_b  = codegen_reg_read(src_reg_b);
    uop->is_a16     = 0;    
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;
}

static inline void
uop_gen_reg_dst_src3(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg_a, int src_reg_b, int src_reg_c)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg_a);
    uop->src_reg_b  = codegen_reg_read(src_reg_b);
    uop->src_reg_c  = codegen_reg_read(src_reg_c);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
}

static inline void
uop_gen_reg_dst_src_imm(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;
}

static inline int
uop_gen_reg_src2(uint32_t uop_type, ir_data_t *ir, int src_reg_a, int src_reg_b)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->src_reg_b = codegen_reg_read(src_reg_b);

    return ir->wr_pos - 1;
}

static inline void
uop_gen_reg_src2_imm(uint32_t uop_type, ir_data_t *ir, int src_reg_a, int src_reg_b, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->imm_data  = imm;
}

static inline int
uop_gen_reg_src3(uint32_t uop_type, ir_data_t *ir, int src_reg_a, int src_reg_b, int src_reg_c)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->src_reg_c = codegen_reg_read(src_reg_c);

    return ir->wr_pos - 1;
}

static inline int
uop_gen_reg_src3_imm(uint32_t uop_type, ir_data_t *ir, int src_reg_a, int src_reg_b, int src_reg_c, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->src_reg_c = codegen_reg_read(src_reg_c);
    uop->imm_data  = imm;

    return ir->wr_pos - 1;
}

static inline int
uop_gen_reg_dst_src3_imm(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg_a, int src_reg_b, int src_reg_c, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg_a);
    uop->src_reg_b  = codegen_reg_read(src_reg_b);
    uop->src_reg_c  = codegen_reg_read(src_reg_c);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;

    return ir->wr_pos - 1;
}

static inline void
#if defined __ARM_EABI__ || defined _ARM_ || defined _M_ARM || defined __aarch64__ || defined _M_ARM64 || defined __loongarch_lp64
uop_gen_imm(uint32_t uop_type, ir_data_t *ir, uintptr_t imm)
#else
uop_gen_imm(uint32_t uop_type, ir_data_t *ir, uint32_t imm)
#endif
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type     = uop_type;
    uop->imm_data = imm;
}

static inline void
uop_gen_imm2(uint32_t uop_type, ir_data_t *ir, uint32_t imm, int imm2)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->imm_data  = imm;
    uop->imm_data2 = imm2;
    codegen_record_exit(ir->wr_pos - 1, EXIT_FAULT_HELD);
}

static inline void
uop_gen_pointer(uint32_t uop_type, ir_data_t *ir, void *p)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type = uop_type;
    uop->p    = p;
    if ((uop_type & UOP_MASK) == (UOP_JMP & UOP_MASK))
        codegen_record_route(ir->wr_pos - 1, p);
}

static inline void
uop_gen_pointer_imm(uint32_t uop_type, ir_data_t *ir, void *p, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type     = uop_type;
    uop->p        = p;
    uop->imm_data = imm;
}

static inline void
uop_gen_reg_src_pointer(uint32_t uop_type, ir_data_t *ir, int src_reg_a, void *p)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->p         = p;
}

static inline void
uop_gen_reg_src_pointer_imm(uint32_t uop_type, ir_data_t *ir, int src_reg_a, void *p, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->p         = p;
    uop->imm_data  = imm;
}

static inline void
uop_gen_reg_src2_pointer(uint32_t uop_type, ir_data_t *ir, int src_reg_a, int src_reg_b, void *p)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->p         = p;
}

static inline void
uop_gen_reg_dst_src1_imm_pointer(uint32_t uop_type, ir_data_t *ir, int dest_reg, int src_reg_a, uint32_t imm, void *p)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type       = uop_type;
    uop->src_reg_a  = codegen_reg_read(src_reg_a);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;
    uop->p          = p;
}

static inline void
uop_gen_reg_src2_imm_pointer(uint32_t uop_type, ir_data_t *ir, int src_reg_a, int src_reg_b, uint32_t imm, void *p)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->imm_data  = imm;
    uop->p         = p;
}

static inline void
uop_gen_reg_src3_imm_pointer(uint32_t uop_type, ir_data_t *ir, int src_reg_a, int src_reg_b, int src_reg_c, uint32_t imm, void *p)
{
    uop_t *uop = uop_alloc(ir, uop_type);

    uop->type      = uop_type;
    uop->src_reg_a = codegen_reg_read(src_reg_a);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->src_reg_c = codegen_reg_read(src_reg_c);
    uop->imm_data  = imm;
    uop->p         = p;
}

extern int codegen_mmx_enter(void);
extern int codegen_femms(void);
extern int codegen_fp_enter(void);
extern int codegen_fp_pending(void);
/* A pending exception of the legacy FPU (ES set by an unmasked one) is
   taken before an MMX instruction, as the interpreter takes it: ES tested
   inline, the helper called only when it is set (codegen.c). A waiting x87
   instruction's is in codegen_generate_call. */
extern void codegen_fp_pending_check(ir_data_t *ir);
/* The exit a helper's answer of 1 in reg takes (a fault, or the FERR# wait),
   charging the cycles accumulated so far on that path only (codegen.c) */
extern void codegen_exit_on_one(ir_data_t *ir, int reg);
extern int  codegen_fpu_rc_nearest(ir_data_t *ir);
extern int  codegen_fpu_rc_any(ir_data_t *ir);
extern int  codegen_fpu_class_dirty;
extern int  codegen_fpu_rc_modified;
/* A store from an empty ST(0): the interpreter's version, then the block
   ends (codegen.c) */
extern void codegen_fpu_guard_empty(ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t interp_pc, x86seg *target_seg);
/* A stack fault, an empty register of regs or an occupied push
   destination: the interpreter's version, then the block ends (codegen.c).
   interp_pc: op_pc - 1 for a register form, op_pc once codegen_generate_ea
   has run for a memory one. */
#define FPU_GUARD_ST(i)  (1 << (i))
#define FPU_GUARD_PUSH   0x100
/* The softfloat FPU's instructions compiled beside their handler's call
   (codegen_ops_fpu_sf.c) */
extern int  codegen_fpu_sf(codeblock_t *block, ir_data_t *ir, int (*handler)(uint32_t fetchdat), uint32_t fetchdat, x86seg *target_seg, uint32_t pc);
extern void codegen_fpu_guard_stack(ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t interp_pc, x86seg *target_seg, int regs);
/* FIST/FISTP of a value that may not fit: the interpreter's version */
extern void codegen_fpu_guard_int_range(ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t interp_pc, x86seg *target_seg, const double *bounds);
extern void codegen_fpu_guard_int_indefinite(ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t interp_pc, x86seg *target_seg, int src_reg, uint32_t indefinite);
/* FLDCW of a word (cw_reg) that unmasks a set flag: the error is raised and
   the block ends at next_pc */
extern void codegen_fpu_guard_cw_unmasks(ir_data_t *ir, uint32_t next_pc, int cw_reg);
/* The compiled x87 instruction's FPU pointers, for a handler that can
   leave the block before its end: emitted ahead of that exit, in place of
   codegen_generate_call's record after the handler (codegen.c) */
extern void codegen_fpu_record_pointers(ir_data_t *ir);

#define uop_LOAD_FUNC_ARG_REG(ir, arg, reg)                      uop_gen_reg_src1(UOP_LOAD_FUNC_ARG_0 + arg, ir, reg)

#define uop_LOAD_FUNC_ARG_IMM(ir, arg, imm)                      uop_gen_imm(UOP_LOAD_FUNC_ARG_0_IMM + arg, ir, imm)

static inline void
uop_LEA(ir_data_t *ir, int dest_reg, int base_reg, int index_reg, uint8_t scale, uint32_t disp)
{
    uop_t *uop = uop_alloc(ir, UOP_LEA);

    uop->type     = UOP_LEA;
    uop->imm_data = disp;
    uop->cc       = scale;
    if (base_reg != IREG_INVALID)
        uop->src_reg_a = codegen_reg_read(base_reg);
    if (index_reg != IREG_INVALID)
        uop->src_reg_b = codegen_reg_read(index_reg);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
}

#define uop_ADD(ir, dst_reg, src_reg_a, src_reg_b)               uop_gen_reg_dst_src2(UOP_ADD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_ADD_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_ADD_IMM, ir, dst_reg, src_reg, imm)
#define uop_ADD_LSHIFT(ir, dst_reg, src_reg_a, src_reg_b, shift) uop_gen_reg_dst_src2_imm(UOP_ADD_LSHIFT, ir, dst_reg, src_reg_a, src_reg_b, shift)
#define uop_AND(ir, dst_reg, src_reg_a, src_reg_b)               uop_gen_reg_dst_src2(UOP_AND, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_AND_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_AND_IMM, ir, dst_reg, src_reg, imm)
#define uop_ANDN(ir, dst_reg, src_reg_a, src_reg_b)              uop_gen_reg_dst_src2(UOP_ANDN, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_OR(ir, dst_reg, src_reg_a, src_reg_b)                uop_gen_reg_dst_src2(UOP_OR, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_OR_IMM(ir, dst_reg, src_reg, imm)                    uop_gen_reg_dst_src_imm(UOP_OR_IMM, ir, dst_reg, src_reg, imm)
#define uop_SUB(ir, dst_reg, src_reg_a, src_reg_b)               uop_gen_reg_dst_src2(UOP_SUB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_SUB_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_SUB_IMM, ir, dst_reg, src_reg, imm)
#define uop_XOR(ir, dst_reg, src_reg_a, src_reg_b)               uop_gen_reg_dst_src2(UOP_XOR, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_XOR_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_XOR_IMM, ir, dst_reg, src_reg, imm)

#define uop_SAR(ir, dst_reg, src_reg, shift_reg)                 uop_gen_reg_dst_src2(UOP_SAR, ir, dst_reg, src_reg, shift_reg)
#define uop_SAR_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_SAR_IMM, ir, dst_reg, src_reg, imm)
#define uop_SHL(ir, dst_reg, src_reg, shift_reg)                 uop_gen_reg_dst_src2(UOP_SHL, ir, dst_reg, src_reg, shift_reg)
#define uop_SHL_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_SHL_IMM, ir, dst_reg, src_reg, imm)
#define uop_SHR(ir, dst_reg, src_reg, shift_reg)                 uop_gen_reg_dst_src2(UOP_SHR, ir, dst_reg, src_reg, shift_reg)
#define uop_SHR_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_SHR_IMM, ir, dst_reg, src_reg, imm)
#define uop_ROL(ir, dst_reg, src_reg, shift_reg)                 uop_gen_reg_dst_src2(UOP_ROL, ir, dst_reg, src_reg, shift_reg)
#define uop_ROL_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_ROL_IMM, ir, dst_reg, src_reg, imm)
#define uop_ROR(ir, dst_reg, src_reg, shift_reg)                 uop_gen_reg_dst_src2(UOP_ROR, ir, dst_reg, src_reg, shift_reg)
#define uop_ROR_IMM(ir, dst_reg, src_reg, imm)                   uop_gen_reg_dst_src_imm(UOP_ROR_IMM, ir, dst_reg, src_reg, imm)

#define uop_CALL_FUNC(ir, p)                                     uop_gen_pointer(UOP_CALL_FUNC, ir, p)
#define uop_CALL_FUNC_RESULT(ir, dst_reg, p)                     uop_gen_reg_dst_pointer(UOP_CALL_FUNC_RESULT, ir, dst_reg, p)
#define uop_CALL_FUNC_ORDERED(ir, p)                             uop_gen_pointer(UOP_CALL_FUNC_ORDERED, ir, p)
#if defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64
#define uop_CALL_FUNC_RESULT_ORDERED(ir, dst_reg, p)             uop_gen_reg_dst_pointer(UOP_CALL_FUNC_RESULT_ORDERED, ir, dst_reg, p)
#else
/*Only the arm64 and x86-64 backends keep the cached registers across a C call*/
#define uop_CALL_FUNC_RESULT_ORDERED(ir, dst_reg, p)             uop_CALL_FUNC_RESULT(ir, dst_reg, p)
#endif
#define uop_CALL_INSTRUCTION_FUNC(ir, p, imm)                    uop_gen_pointer_imm(UOP_CALL_INSTRUCTION_FUNC, ir, p, imm)
#define uop_CALL_REP_STRING(ir, p, imm)                          uop_gen_pointer_imm(UOP_CALL_REP_STRING, ir, p, imm)
#define uop_SMI_EXIT_IMM(ir, imm)                                uop_gen_imm(UOP_SMI_EXIT_IMM, ir, imm)
#define uop_SMI_EXIT(ir)                                         uop_gen(UOP_SMI_EXIT, ir)

#define uop_CMP_IMM_JZ(ir, src_reg, imm, p)                      uop_gen_reg_src_pointer_imm(UOP_CMP_IMM_JZ, ir, src_reg, p, imm)

#define uop_CMP_IMM_JNZ_DEST(ir, src_reg, imm)                   uop_gen_reg_src1_imm(UOP_CMP_IMM_JNZ_DEST, ir, src_reg, imm)
#define uop_CMP_IMM_JZ_DEST(ir, src_reg, imm)                    uop_gen_reg_src1_imm(UOP_CMP_IMM_JZ_DEST, ir, src_reg, imm)
#define uop_CMP_IMM_JZ_DEST_COLD(ir, src_reg, imm)               uop_gen_reg_src1_imm(UOP_CMP_IMM_JZ_DEST_COLD, ir, src_reg, imm)
#define uop_CMP_IMM_JNZ_DEST_COLD(ir, src_reg, imm)              uop_gen_reg_src1_imm(UOP_CMP_IMM_JNZ_DEST_COLD, ir, src_reg, imm)
#define uop_TEST_IMM_JZ_DEST_COLD(ir, src_reg, imm)              uop_gen_reg_src1_imm(UOP_TEST_IMM_JZ_DEST_COLD, ir, src_reg, imm)
#define uop_TEST_IMM_JNZ_DEST_COLD(ir, src_reg, imm)             uop_gen_reg_src1_imm(UOP_TEST_IMM_JNZ_DEST_COLD, ir, src_reg, imm)

#define uop_CMP_JB(ir, src_reg_a, src_reg_b, p)                  uop_gen_reg_src2_pointer(UOP_CMP_JB, ir, src_reg_a, src_reg_b, p)
#define uop_CMP_JNBE(ir, src_reg_a, src_reg_b, p)                uop_gen_reg_src2_pointer(UOP_CMP_JNBE, ir, src_reg_a, src_reg_b, p)
#define uop_CMP_JNWITHIN(ir, src_reg, lo_reg, hi_reg, imm, p)    uop_gen_reg_src3_imm_pointer(UOP_CMP_JNWITHIN, ir, src_reg, lo_reg, hi_reg, imm, p)
#define uop_CMN_IMM_JC(ir, src_reg, imm, p)                      uop_gen_reg_src_pointer_imm(UOP_CMN_IMM_JC, ir, src_reg, p, imm)
#define uop_CMP_JNWITHIN_TOP(ir, src_reg, lo_reg, imm, p)        uop_gen_reg_src2_imm_pointer(UOP_CMP_JNWITHIN_TOP, ir, src_reg, lo_reg, imm, p)

#define uop_FCMP_JWITHIN_DEST(ir, src_reg, lo_reg, hi_reg)      uop_gen_reg_src3(UOP_FCMP_JWITHIN_DEST, ir, src_reg, lo_reg, hi_reg)
#define uop_FCMP_JWITHIN_DEST_COLD(ir, src_reg, lo_reg, hi_reg) uop_gen_reg_src3(UOP_FCMP_JWITHIN_DEST_COLD, ir, src_reg, lo_reg, hi_reg)
#define uop_FP_CONTROL_SET(ir, src_reg)                         uop_gen_reg_src1(UOP_FP_CONTROL_SET, ir, src_reg)
#define uop_FDIV_JSLOW_DEST(ir, num_reg, den_reg, q_reg, imm)   uop_gen_reg_src3_imm(UOP_FDIV_JSLOW_DEST, ir, num_reg, den_reg, q_reg, imm)
#define uop_FDIV_FLAGS_JSLOW_DEST(ir, dst_reg, q_reg, num_reg, den_reg, imm) uop_gen_reg_dst_src3_imm(UOP_FDIV_FLAGS_JSLOW_DEST, ir, dst_reg, q_reg, num_reg, den_reg, imm)
#define uop_FDIV_FLAGS_JOK_DEST_COLD(ir, dst_reg, q_reg, num_reg, den_reg, imm) uop_gen_reg_dst_src3_imm(UOP_FDIV_FLAGS_JOK_DEST_COLD, ir, dst_reg, q_reg, num_reg, den_reg, imm)
#define uop_REBUILD_C_JOK_DEST_COLD(ir, dst_reg, src_a, src_b, src_c, imm)      uop_gen_reg_dst_src3_imm(UOP_REBUILD_C_JOK_DEST_COLD, ir, dst_reg, src_a, src_b, src_c, imm)
#define uop_REBUILD_C_ZN_JOK_DEST_COLD(ir, dst_reg, src_a, imm)                 uop_gen_reg_dst_src1_imm_ret(UOP_REBUILD_C_JOK_DEST_COLD, ir, dst_reg, src_a, imm)
#define uop_CMP_JNB_DEST(ir, src_reg_a, src_reg_b)               uop_gen_reg_src2(UOP_CMP_JNB_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JNBE_DEST(ir, src_reg_a, src_reg_b)              uop_gen_reg_src2(UOP_CMP_JNBE_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JNL_DEST(ir, src_reg_a, src_reg_b)               uop_gen_reg_src2(UOP_CMP_JNL_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JNLE_DEST(ir, src_reg_a, src_reg_b)              uop_gen_reg_src2(UOP_CMP_JNLE_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JNO_DEST(ir, src_reg_a, src_reg_b)               uop_gen_reg_src2(UOP_CMP_JNO_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JNZ_DEST(ir, src_reg_a, src_reg_b)               uop_gen_reg_src2(UOP_CMP_JNZ_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JB_DEST(ir, src_reg_a, src_reg_b)                uop_gen_reg_src2(UOP_CMP_JB_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JBE_DEST(ir, src_reg_a, src_reg_b)               uop_gen_reg_src2(UOP_CMP_JBE_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JL_DEST(ir, src_reg_a, src_reg_b)                uop_gen_reg_src2(UOP_CMP_JL_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JLE_DEST(ir, src_reg_a, src_reg_b)               uop_gen_reg_src2(UOP_CMP_JLE_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JO_DEST(ir, src_reg_a, src_reg_b)                uop_gen_reg_src2(UOP_CMP_JO_DEST, ir, src_reg_a, src_reg_b)
#define uop_CMP_JZ_DEST(ir, src_reg_a, src_reg_b)                uop_gen_reg_src2(UOP_CMP_JZ_DEST, ir, src_reg_a, src_reg_b)

#define uop_FADD(ir, dst_reg, src_reg_a, src_reg_b)              uop_gen_reg_dst_src2(UOP_FADD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_FADD_RC_S(ir, dst_reg, src_reg_a, src_reg_b)         uop_gen_reg_dst_src2(UOP_FADD_RC_S, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_FCOM(ir, dst_reg, src_reg_a, src_reg_b)              uop_gen_reg_dst_src2(UOP_FCOM, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_FCOM_SIGNED_ZERO(ir, dst_reg, src_reg_a, src_reg_b)  uop_gen_reg_dst_src2(UOP_FCOM_SIGNED_ZERO, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_FCOM_CHKCOP(ir, dst_reg, src_reg_a, src_reg_b, signed_zero) uop_gen_reg_dst_src2_imm(UOP_FCOM_CHKCOP, ir, dst_reg, src_reg_a, src_reg_b, signed_zero)
#define uop_FDIV(ir, dst_reg, src_reg_a, src_reg_b)              uop_gen_reg_dst_src2(UOP_FDIV, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_FMUL(ir, dst_reg, src_reg_a, src_reg_b)              uop_gen_reg_dst_src2(UOP_FMUL, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_FSUB(ir, dst_reg, src_reg_a, src_reg_b)              uop_gen_reg_dst_src2(UOP_FSUB, ir, dst_reg, src_reg_a, src_reg_b)

#define uop_FABS(ir, dst_reg, src_reg)                           uop_gen_reg_dst_src1(UOP_FABS, ir, dst_reg, src_reg)
#define uop_FCHS(ir, dst_reg, src_reg)                           uop_gen_reg_dst_src1(UOP_FCHS, ir, dst_reg, src_reg)
#define uop_FSQRT(ir, dst_reg, src_reg)                          uop_gen_reg_dst_src1(UOP_FSQRT, ir, dst_reg, src_reg)
#define uop_FROUND_S(ir, dst_reg, src_reg)                       uop_gen_reg_dst_src1(UOP_FROUND_S, ir, dst_reg, src_reg)
#define uop_FTST(ir, dst_reg, src_reg)                           uop_gen_reg_dst_src1(UOP_FTST, ir, dst_reg, src_reg)

#if defined __ARM_EABI__ || defined _ARM_ || defined _M_ARM || defined __aarch64__ || defined _M_ARM64 || defined __loongarch_lp64
/*Their exits (#NM, #UD, a pending x87 exception) charge what the block's end
  would on the exit path only (codegen_exit_cycles): imm_data2 of the uop, or
  codegen_exit_on_one after a helper. The path that goes on leaves the cycles
  to the next flush.*/
#if defined __aarch64__ || defined _M_ARM64
#define uop_FP_ENTER_NOWAIT(ir)                             \
    do {                                                    \
        if (!codegen_fpu_entered) {                         \
            uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);   \
            uop_gen_imm2(UOP_FP_ENTER_ORDERED, ir, cpu_state.oldpc, codegen_exit_cycles(EXIT_FAULT_HELD)); \
        }                                                   \
        codegen_mmx_entered = 0;                            \
    } while (0)
#define uop_FP_ENTER(ir)                                    \
    do {                                                    \
        if (!codegen_fpu_entered) {                         \
            uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);   \
            uop_gen_imm2(UOP_FP_ENTER_ORDERED, ir, cpu_state.oldpc, codegen_exit_cycles(EXIT_FAULT_HELD)); \
        }                                                   \
        codegen_fpu_entered = 1;                            \
        codegen_mmx_entered = 0;                            \
    } while (0)
#else
#define uop_FP_ENTER_NOWAIT(ir)                             \
    do {                                                    \
        if (!codegen_fpu_entered) {                         \
            uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);           \
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_fp_enter); \
            codegen_exit_on_one(ir, IREG_temp0);                    \
        }                                                   \
        codegen_mmx_entered = 0;                            \
    } while (0)
#define uop_FP_ENTER(ir)                                    \
    do {                                                    \
        if (!codegen_fpu_entered) {                         \
            uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);           \
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_fp_enter); \
            codegen_exit_on_one(ir, IREG_temp0);                    \
        }                                                   \
        codegen_fpu_entered = 1;                            \
        codegen_mmx_entered = 0;                            \
    } while (0)
#endif
#define uop_MMX_ENTER(ir)                                    \
    do {                                                     \
        if (!codegen_mmx_entered) {                         \
            uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);            \
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_mmx_enter); \
            codegen_exit_on_one(ir, IREG_temp0);                     \
        }                                                   \
        codegen_mmx_entered = 1;                             \
        codegen_fpu_entered = 0;                             \
    } while (0)
#else
/*The inline check changes nothing the IR caches unless it raises #NM, which
  leaves the block, so cached registers are written back but left loaded*/
#define uop_FP_ENTER_NOWAIT(ir)                             \
    do {                                                    \
        if (!codegen_fpu_entered)                           \
            uop_gen_imm2(UOP_FP_ENTER_ORDERED, ir, cpu_state.oldpc, codegen_exit_cycles(EXIT_FAULT_HELD)); \
        codegen_mmx_entered = 0;                            \
    } while (0)
#define uop_FP_ENTER(ir)                                    \
    do {                                                    \
        if (!codegen_fpu_entered)                           \
            uop_gen_imm2(UOP_FP_ENTER_ORDERED, ir, cpu_state.oldpc, codegen_exit_cycles(EXIT_FAULT_HELD)); \
        codegen_fpu_entered = 1;                            \
        codegen_mmx_entered = 0;                            \
    } while (0)
/*The softfloat FPU's entry is the interpreter's (MMX_ENTER): UOP_MMX_ENTER
  sets the double-based FPU's tags and TOP, not fpu_state's*/
#define uop_MMX_ENTER(ir)                                                    \
    do {                                                                     \
        if (!codegen_mmx_entered) {                                          \
            if (fpu_softfloat) {                                             \
                uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                \
                uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_mmx_enter);     \
                codegen_exit_on_one(ir, IREG_temp0);                         \
            } else {                                                         \
                codegen_fp_pending_check(ir);                                \
                uop_gen_imm2(UOP_MMX_ENTER, ir, cpu_state.oldpc, codegen_exit_cycles(EXIT_FAULT_HELD)); \
            }                                                                \
        }                                                                    \
        codegen_mmx_entered = 1;                                             \
        codegen_fpu_entered = 0;                                             \
    } while (0)
#endif

#define uop_JMP(ir, p)                                                   uop_gen_pointer(UOP_JMP, ir, p)
#define uop_JMP_DEST(ir)                                                 uop_gen(UOP_JMP_DEST, ir)

#define uop_LOAD_SEG(ir, p, src_reg)                                     uop_gen_reg_src_pointer(UOP_LOAD_SEG, ir, src_reg, p)

#if defined __amd64__ || defined _M_X64
extern int codegen_flat_ds;
extern int codegen_flat_ss;
extern int codegen_flat_es;

static inline int
codegen_mem_seg_reg(int seg_reg)
{
    if (seg_reg == IREG_DS_base && codegen_flat_ds && !(cpu_cur_status & CPU_STATUS_NOTFLATDS))
        return IREG_INVALID;
    if (seg_reg == IREG_SS_base && codegen_flat_ss && !(cpu_cur_status & CPU_STATUS_NOTFLATSS))
        return IREG_INVALID;
    if (seg_reg == IREG_ES_base && codegen_flat_es && !(cpu_cur_status & CPU_STATUS_NOTFLATES))
        return IREG_INVALID;
    return seg_reg;
}
#else
static inline int
codegen_mem_seg_reg(int seg_reg)
{
    return seg_reg;
}
#endif

static inline void
uop_gen_mem_dst_src_imm(uint32_t uop_type, ir_data_t *ir, int dest_reg, int seg_reg, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);
    int    s   = codegen_mem_seg_reg(seg_reg);

    uop->type       = uop_type;
    uop->src_reg_a  = (s == IREG_INVALID) ? invalid_ir_reg : codegen_reg_read(s);
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;
}

static inline void
uop_gen_mem_dst_src2_imm(uint32_t uop_type, ir_data_t *ir, int dest_reg, int seg_reg, int src_reg_b, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);
    int    s   = codegen_mem_seg_reg(seg_reg);

    uop->type       = uop_type;
    uop->is_a16     = 0;
    uop->src_reg_a  = (s == IREG_INVALID) ? invalid_ir_reg : codegen_reg_read(s);
    if (src_reg_b == IREG_eaa16) {
        uop->src_reg_b = codegen_reg_read(IREG_eaaddr);
        uop->is_a16    = 1;
    } else
        uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->is_a16     = 0;
    uop->dest_reg_a = codegen_reg_write(dest_reg, ir->wr_pos - 1);
    uop->imm_data   = imm;
}

static inline void
uop_gen_mem_src2_imm(uint32_t uop_type, ir_data_t *ir, int seg_reg, int src_reg_b, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);
    int    s   = codegen_mem_seg_reg(seg_reg);

    uop->type      = uop_type;
    uop->src_reg_a = (s == IREG_INVALID) ? invalid_ir_reg : codegen_reg_read(s);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->imm_data  = imm;
}

static inline int
uop_gen_mem_src3_imm(uint32_t uop_type, ir_data_t *ir, int seg_reg, int src_reg_b, int src_reg_c, uint32_t imm)
{
    uop_t *uop = uop_alloc(ir, uop_type);
    int    s   = codegen_mem_seg_reg(seg_reg);

    uop->type      = uop_type;
    uop->src_reg_a = (s == IREG_INVALID) ? invalid_ir_reg : codegen_reg_read(s);
    uop->src_reg_b = codegen_reg_read(src_reg_b);
    uop->src_reg_c = codegen_reg_read(src_reg_c);
    uop->imm_data  = imm;

    return ir->wr_pos - 1;
}

#define uop_MEM_LOAD_ABS(ir, dst_reg, seg_reg, imm)                      uop_gen_mem_dst_src_imm(UOP_MEM_LOAD_ABS, ir, dst_reg, seg_reg, imm)
#define uop_MEM_LOAD_REG(ir, dst_reg, seg_reg, addr_reg)                 uop_gen_mem_dst_src2_imm(UOP_MEM_LOAD_REG, ir, dst_reg, seg_reg, addr_reg, 0)
#define uop_MEM_LOAD_REG_OFFSET(ir, dst_reg, seg_reg, addr_reg, offset)  uop_gen_mem_dst_src2_imm(UOP_MEM_LOAD_REG, ir, dst_reg, seg_reg, addr_reg, offset)
#define uop_MEM_LOAD_REG_EA(ir, dst_reg, seg_reg, addr_reg)              uop_gen_mem_dst_src2_imm(UOP_MEM_LOAD_REG_EA, ir, dst_reg, seg_reg, addr_reg, 0)
#define uop_MEM_LOAD_SINGLE(ir, dst_reg, seg_reg, addr_reg)              uop_gen_mem_dst_src2_imm(UOP_MEM_LOAD_SINGLE, ir, dst_reg, seg_reg, addr_reg, 0)
#define uop_MEM_LOAD_DOUBLE(ir, dst_reg, seg_reg, addr_reg)              uop_gen_mem_dst_src2_imm(UOP_MEM_LOAD_DOUBLE, ir, dst_reg, seg_reg, addr_reg, 0)
#define uop_MEM_STORE_ABS(ir, seg_reg, imm, src_reg)                     uop_gen_mem_src2_imm(UOP_MEM_STORE_ABS, ir, seg_reg, src_reg, imm)
#define uop_MEM_STORE_REG(ir, seg_reg, addr_reg, src_reg)                uop_gen_mem_src3_imm(UOP_MEM_STORE_REG, ir, seg_reg, addr_reg, src_reg, 0)
#define uop_MEM_STORE_REG_OFFSET(ir, seg_reg, addr_reg, offset, src_reg) uop_gen_mem_src3_imm(UOP_MEM_STORE_REG, ir, seg_reg, addr_reg, src_reg, offset)
#define uop_MEM_STORE_IMM_8(ir, seg_reg, addr_reg, imm)                  uop_gen_mem_src2_imm(UOP_MEM_STORE_IMM_8, ir, seg_reg, addr_reg, imm)
#define uop_MEM_STORE_IMM_16(ir, seg_reg, addr_reg, imm)                 uop_gen_mem_src2_imm(UOP_MEM_STORE_IMM_16, ir, seg_reg, addr_reg, imm)
#define uop_MEM_STORE_IMM_32(ir, seg_reg, addr_reg, imm)                 uop_gen_mem_src2_imm(UOP_MEM_STORE_IMM_32, ir, seg_reg, addr_reg, imm)
#define uop_MEM_STORE_SINGLE(ir, seg_reg, addr_reg, src_reg)             uop_gen_mem_src3_imm(UOP_MEM_STORE_SINGLE, ir, seg_reg, addr_reg, src_reg, 0)
#define uop_MEM_STORE_DOUBLE(ir, seg_reg, addr_reg, src_reg)             uop_gen_mem_src3_imm(UOP_MEM_STORE_DOUBLE, ir, seg_reg, addr_reg, src_reg, 0)

#define uop_MOV(ir, dst_reg, src_reg)                                    uop_gen_reg_dst_src1(UOP_MOV, ir, dst_reg, src_reg)
#define uop_MOV_IMM(ir, reg, imm)                                        uop_gen_reg_dst_imm(UOP_MOV_IMM, ir, reg, imm)
#define uop_MOV_PTR(ir, reg, p)                                          uop_gen_reg_dst_pointer(UOP_MOV_PTR, ir, reg, p)
#define uop_LOAD_PTR_IDX(ir, dst_reg, p, idx_reg, size)          uop_gen_reg_dst_src1_imm_pointer(UOP_LOAD_PTR_IDX, ir, dst_reg, idx_reg, size, p)
#define uop_STORE_PTR_IDX(ir, p, idx_reg, src_reg, size)         uop_gen_reg_src2_imm_pointer(UOP_STORE_PTR_IDX, ir, idx_reg, src_reg, size, p)
#define uop_SWAP_PTR_IDX16(ir, p, idx_a, idx_b)                  uop_gen_reg_src2_pointer(UOP_SWAP_PTR_IDX16, ir, idx_a, idx_b, p)
#define uop_STORE_PTR_REG(ir, p, src_reg, size)                  uop_gen_reg_src_pointer_imm(UOP_STORE_PTR_REG, ir, src_reg, p, size)
#define uop_MOV_REG_PTR(ir, reg, p)                                      uop_gen_reg_dst_pointer(UOP_MOV_REG_PTR, ir, reg, p)
#define uop_MOVZX_REG_PTR_8(ir, reg, p)                                  uop_gen_reg_dst_pointer(UOP_MOVZX_REG_PTR_8, ir, reg, p)
#define uop_MOVZX_REG_PTR_16(ir, reg, p)                                 uop_gen_reg_dst_pointer(UOP_MOVZX_REG_PTR_16, ir, reg, p)
#define uop_MOVSX(ir, dst_reg, src_reg)                                  uop_gen_reg_dst_src1(UOP_MOVSX, ir, dst_reg, src_reg)
#define uop_MOVZX(ir, dst_reg, src_reg)                                  uop_gen_reg_dst_src1(UOP_MOVZX, ir, dst_reg, src_reg)
#define uop_MOV_DOUBLE_INT(ir, dst_reg, src_reg)                         uop_gen_reg_dst_src1(UOP_MOV_DOUBLE_INT, ir, dst_reg, src_reg)
#define uop_MOV_INT_DOUBLE(ir, dst_reg, src_reg, rc)                     uop_gen_reg_dst_src1_imm(UOP_MOV_INT_DOUBLE, ir, dst_reg, src_reg, rc)
#define uop_MOV_INT_DOUBLE_64(ir, dst_reg, src_reg_d, src_reg_q, tag, rc) uop_gen_reg_dst_src3_imm(UOP_MOV_INT_DOUBLE_64, ir, dst_reg, src_reg_d, src_reg_q, tag, rc)

#define uop_NOP_BARRIER(ir)                                              uop_gen(UOP_NOP_BARRIER, ir)

#define uop_PACKSSWB(ir, dst_reg, src_reg_a, src_reg_b)                  uop_gen_reg_dst_src2(UOP_PACKSSWB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PACKSSDW(ir, dst_reg, src_reg_a, src_reg_b)                  uop_gen_reg_dst_src2(UOP_PACKSSDW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PACKUSWB(ir, dst_reg, src_reg_a, src_reg_b)                  uop_gen_reg_dst_src2(UOP_PACKUSWB, ir, dst_reg, src_reg_a, src_reg_b)

#define uop_PADDB(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PADDB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PADDW(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PADDW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PADDD(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PADDD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PADDSB(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_PADDSB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PADDSW(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_PADDSW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PADDUSB(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PADDUSB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PADDUSW(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PADDUSW, ir, dst_reg, src_reg_a, src_reg_b)

#define uop_PCMPEQB(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PCMPEQB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PCMPEQW(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PCMPEQW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PCMPEQD(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PCMPEQD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PCMPGTB(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PCMPGTB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PCMPGTW(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PCMPGTW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PCMPGTD(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PCMPGTD, ir, dst_reg, src_reg_a, src_reg_b)

#define uop_PF2ID(ir, dst_reg, src_reg)                                  uop_gen_reg_dst_src1(UOP_PF2ID, ir, dst_reg, src_reg)
#define uop_PF2IW(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PF2IW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFADD(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PFADD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFCMPEQ(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PFCMPEQ, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFCMPGE(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PFCMPGE, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFCMPGT(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PFCMPGT, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFMAX(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PFMAX, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFMIN(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PFMIN, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFMUL(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PFMUL, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFRCP(ir, dst_reg, src_reg)                                  uop_gen_reg_dst_src1(UOP_PFRCP, ir, dst_reg, src_reg)
#define uop_PFRSQRT(ir, dst_reg, src_reg)                                uop_gen_reg_dst_src1(UOP_PFRSQRT, ir, dst_reg, src_reg)
#define uop_PFACC(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PFACC, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFNACC(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_PFNACC, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFPNACC(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PFPNACC, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PSWAPD(ir, dst_reg, src_reg)                                 uop_gen_reg_dst_src1(UOP_PSWAPD, ir, dst_reg, src_reg)
#define uop_PMULHRW(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PMULHRW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PAVGUSB(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PAVGUSB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PFSUB(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PFSUB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PI2FD(ir, dst_reg, src_reg)                                  uop_gen_reg_dst_src1(UOP_PI2FD, ir, dst_reg, src_reg)
#define uop_PI2FW(ir, dst_reg, src_reg)                                  uop_gen_reg_dst_src1(UOP_PI2FW, ir, dst_reg, src_reg)

#define uop_PMADDWD(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PMADDWD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PMULHW(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_PMULHW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PMULLW(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_PMULLW, ir, dst_reg, src_reg_a, src_reg_b)

#define uop_PSLLW_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSLLW_IMM, ir, dst_reg, src_reg, imm)
#define uop_PSLLD_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSLLD_IMM, ir, dst_reg, src_reg, imm)
#define uop_PSLLQ_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSLLQ_IMM, ir, dst_reg, src_reg, imm)
#define uop_PSRAW_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSRAW_IMM, ir, dst_reg, src_reg, imm)
#define uop_PSRAD_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSRAD_IMM, ir, dst_reg, src_reg, imm)
#define uop_PSRLW_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSRLW_IMM, ir, dst_reg, src_reg, imm)
#define uop_PSRLD_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSRLD_IMM, ir, dst_reg, src_reg, imm)
#define uop_PSRLQ_IMM(ir, dst_reg, src_reg, imm)                         uop_gen_reg_dst_src_imm(UOP_PSRLQ_IMM, ir, dst_reg, src_reg, imm)

#define uop_PSUBB(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PSUBB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PSUBW(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PSUBW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PSUBD(ir, dst_reg, src_reg_a, src_reg_b)                     uop_gen_reg_dst_src2(UOP_PSUBD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PSUBSB(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_PSUBSB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PSUBSW(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_PSUBSW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PSUBUSB(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PSUBUSB, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PSUBUSW(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_PSUBUSW, ir, dst_reg, src_reg_a, src_reg_b)

#define uop_PUNPCKHBW(ir, dst_reg, src_reg_a, src_reg_b)                 uop_gen_reg_dst_src2(UOP_PUNPCKHBW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PUNPCKHWD(ir, dst_reg, src_reg_a, src_reg_b)                 uop_gen_reg_dst_src2(UOP_PUNPCKHWD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PUNPCKHDQ(ir, dst_reg, src_reg_a, src_reg_b)                 uop_gen_reg_dst_src2(UOP_PUNPCKHDQ, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PUNPCKLBW(ir, dst_reg, src_reg_a, src_reg_b)                 uop_gen_reg_dst_src2(UOP_PUNPCKLBW, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PUNPCKLWD(ir, dst_reg, src_reg_a, src_reg_b)                 uop_gen_reg_dst_src2(UOP_PUNPCKLWD, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_PUNPCKLDQ(ir, dst_reg, src_reg_a, src_reg_b)                 uop_gen_reg_dst_src2(UOP_PUNPCKLDQ, ir, dst_reg, src_reg_a, src_reg_b)

#define uop_STORE_PTR_IMM(ir, p, imm)                                    uop_gen_pointer_imm(UOP_STORE_P_IMM, ir, p, imm)
#define uop_STORE_PTR_IMM_8(ir, p, imm)                                  uop_gen_pointer_imm(UOP_STORE_P_IMM_8, ir, p, imm)
#define uop_STORE_PTR_IMM_16(ir, p, imm)                                 uop_gen_pointer_imm(UOP_STORE_P_IMM_16, ir, p, imm)

#define uop_TEST_JNS_DEST(ir, src_reg)                                   uop_gen_reg_src1(UOP_TEST_JNS_DEST, ir, src_reg)
#define uop_TEST_JS_DEST(ir, src_reg)                                    uop_gen_reg_src1(UOP_TEST_JS_DEST, ir, src_reg)
#define uop_CMP_SET(ir, dst_reg, src_reg_a, src_reg_b, cc)               uop_gen_reg_dst_src2_imm(UOP_CMP_SET, ir, dst_reg, src_reg_a, src_reg_b, cc)
#define uop_TEST_SET(ir, dst_reg, src_reg, cc)                           uop_gen_reg_dst_src1_imm(UOP_TEST_SET, ir, dst_reg, src_reg, cc)
static inline int
uop_TEST_REG_JCC_DEST(ir_data_t *ir, int src_reg_a, int src_reg_b, uint8_t cc)
{
    int idx = uop_gen_reg_src2(UOP_TEST_REG_JCC_DEST, ir, src_reg_a, src_reg_b);
    ir->uops[idx].cc = cc;
    return idx;
}
static inline int
uop_CMN_JCC_DEST(ir_data_t *ir, int src_reg_a, int src_reg_b, uint8_t cc)
{
    int idx = uop_gen_reg_src2(UOP_CMN_JCC_DEST, ir, src_reg_a, src_reg_b);
    ir->uops[idx].cc = cc;
    return idx;
}
#define uop_CMN_SET(ir, dst_reg, src_reg_a, src_reg_b, cc)               uop_gen_reg_dst_src2_imm(UOP_CMN_SET, ir, dst_reg, src_reg_a, src_reg_b, cc)
#define uop_CMP_JBE_DEST_COLD(ir, src_reg_a, src_reg_b)                  uop_gen_reg_src2(UOP_CMP_JBE_DEST_COLD, ir, src_reg_a, src_reg_b)
#define uop_SHLD_IMM(ir, dst_reg, src_reg_a, src_reg_b, imm)             uop_gen_reg_dst_src2_imm(UOP_SHLD_IMM, ir, dst_reg, src_reg_a, src_reg_b, imm)
#define uop_SHRD_IMM(ir, dst_reg, src_reg_a, src_reg_b, imm)             uop_gen_reg_dst_src2_imm(UOP_SHRD_IMM, ir, dst_reg, src_reg_a, src_reg_b, imm)
#define uop_SHLD(ir, dst_reg, src_reg_a, src_reg_b, src_reg_c)           uop_gen_reg_dst_src3(UOP_SHLD, ir, dst_reg, src_reg_a, src_reg_b, src_reg_c)
#define uop_SHRD(ir, dst_reg, src_reg_a, src_reg_b, src_reg_c)           uop_gen_reg_dst_src3(UOP_SHRD, ir, dst_reg, src_reg_a, src_reg_b, src_reg_c)
#define uop_DIV_JOK_DEST_COLD(ir, dst_reg, src_a, src_b, src_c, imm)     uop_gen_reg_dst_src3_imm(UOP_DIV_JOK_DEST_COLD, ir, dst_reg, src_a, src_b, src_c, imm)
#define uop_CMOVNZ(ir, dst_reg, src_a, src_b, cond_reg)                  uop_gen_reg_dst_src3(UOP_CMOVNZ, ir, dst_reg, src_a, src_b, cond_reg)
#define uop_PSRLW(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSRLW, ir, dst_reg, src_a, src_b)
#define uop_PSRLD(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSRLD, ir, dst_reg, src_a, src_b)
#define uop_PSRLQ(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSRLQ, ir, dst_reg, src_a, src_b)
#define uop_PSRAW(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSRAW, ir, dst_reg, src_a, src_b)
#define uop_PSRAD(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSRAD, ir, dst_reg, src_a, src_b)
#define uop_PSLLW(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSLLW, ir, dst_reg, src_a, src_b)
#define uop_PSLLD(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSLLD, ir, dst_reg, src_a, src_b)
#define uop_PSLLQ(ir, dst_reg, src_a, src_b)                             uop_gen_reg_dst_src2(UOP_PSLLQ, ir, dst_reg, src_a, src_b)
#define uop_FRNDINT(ir, dst_reg, src_reg, rc_known_nearest)              uop_gen_reg_dst_src1_imm(UOP_FRNDINT, ir, dst_reg, src_reg, rc_known_nearest)
#define uop_BSWAP(ir, dst_reg, src_reg)                                  uop_gen_reg_dst_src1(UOP_BSWAP, ir, dst_reg, src_reg)
#define uop_IMUL(ir, dst_reg, src_reg_a, src_reg_b)                      uop_gen_reg_dst_src2(UOP_IMUL, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_IMUL_OV(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_IMUL_OV, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_MUL_HI(ir, dst_reg, src_reg_a, src_reg_b)                    uop_gen_reg_dst_src2(UOP_MUL_HI, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_IMUL_HI(ir, dst_reg, src_reg_a, src_reg_b)                   uop_gen_reg_dst_src2(UOP_IMUL_HI, ir, dst_reg, src_reg_a, src_reg_b)
#define uop_BSF(ir, dst_reg, src_reg, old_reg)                           uop_gen_reg_dst_src2(UOP_BSF, ir, dst_reg, src_reg, old_reg)
#define uop_BSR(ir, dst_reg, src_reg, old_reg)                           uop_gen_reg_dst_src2(UOP_BSR, ir, dst_reg, src_reg, old_reg)

#ifdef DEBUG_EXTRA
#    define uop_LOG_INSTR(ir, imm) uop_gen_imm(UOP_LOG_INSTR, ir, imm)
#endif

void codegen_direct_read_8(codeblock_t *block, int host_reg, void *p);
void codegen_direct_read_16(codeblock_t *block, int host_reg, void *p);
void codegen_direct_read_32(codeblock_t *block, int host_reg, void *p);
void codegen_direct_read_64(codeblock_t *block, int host_reg, void *p);
void codegen_direct_read_pointer(codeblock_t *block, int host_reg, void *p);
void codegen_direct_read_double(codeblock_t *block, int host_reg, void *p);
void codegen_direct_read_st_8(codeblock_t *block, int host_reg, void *base, int reg_idx);
void codegen_direct_read_st_64(codeblock_t *block, int host_reg, void *base, int reg_idx);
void codegen_direct_read_st_double(codeblock_t *block, int host_reg, void *base, int reg_idx);

void codegen_direct_write_8(codeblock_t *block, void *p, int host_reg);
void codegen_direct_write_16(codeblock_t *block, void *p, int host_reg);
void codegen_direct_write_32(codeblock_t *block, void *p, int host_reg);
void codegen_direct_write_64(codeblock_t *block, void *p, int host_reg);
void codegen_direct_write_pointer(codeblock_t *block, void *p, int host_reg);
void codegen_direct_write_ptr(codeblock_t *block, void *p, int host_reg);
void codegen_direct_write_double(codeblock_t *block, void *p, int host_reg);
void codegen_direct_write_st_8(codeblock_t *block, void *base, int reg_idx, int host_reg);
void codegen_direct_write_st_64(codeblock_t *block, void *base, int reg_idx, int host_reg);
void codegen_direct_write_st_double(codeblock_t *block, void *base, int reg_idx, int host_reg);

void codegen_direct_read_16_stack(codeblock_t *block, int host_reg, int stack_offset);
void codegen_direct_read_32_stack(codeblock_t *block, int host_reg, int stack_offset);
void codegen_direct_read_64_stack(codeblock_t *block, int host_reg, int stack_offset);
void codegen_direct_read_pointer_stack(codeblock_t *block, int host_reg, int stack_offset);
void codegen_direct_read_double_stack(codeblock_t *block, int host_reg, int stack_offset);

void codegen_direct_write_32_stack(codeblock_t *block, int stack_offset, int host_reg);
void codegen_direct_write_64_stack(codeblock_t *block, int stack_offset, int host_reg);
void codegen_direct_write_pointer_stack(codeblock_t *block, int stack_offset, int host_reg);
void codegen_direct_write_double_stack(codeblock_t *block, int stack_offset, int host_reg);

void codegen_set_jump_dest(codeblock_t *block, void *p);

void codegen_direct_write_8_imm(codeblock_t *block, void *p, uint8_t imm_data);
void codegen_direct_write_16_imm(codeblock_t *block, void *p, uint16_t imm_data);
void codegen_direct_write_32_imm(codeblock_t *block, void *p, uint32_t imm_data);
void codegen_direct_write_32_imm_stack(codeblock_t *block, int stack_offset, uint32_t imm_data);

#endif
