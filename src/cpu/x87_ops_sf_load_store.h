/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          x87 FPU instructions core.
 *
 *
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */

#define swap_values16u(a, b) \
    {                        \
        uint16_t tmp = a;    \
        a            = b;    \
        b            = tmp;  \
    }

/* A load's work past its operand fetch is its core (sf_core_*), and a
   store's up to its write (sf_store_*), which its handler calls: the
   recompiler calls the same code (codegen_ops_fpu_sf.c, through
   sf_jit_lookup_ldst below) */
#define sf_FILD_CORE(name, optype, conv, timing)                                                                                \
    static int sf_core_##name(uint32_t fetchdat, optype temp)                                                                  \
    {                                                                                                                           \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                                           \
        floatx80          result;                                                                                               \
                                                                                                                                \
        clear_C1();                                                                                                             \
        if (!IS_TAG_EMPTY(-1)) {                                                                                                \
            FPU_stack_overflow(fetchdat);                                                                                       \
        } else {                                                                                                                \
            result = conv(temp);                                                                                                \
            FPU_push();                                                                                                         \
            FPU_save_regi(result, 0);                                                                                           \
        }                                                                                                                       \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.timing) : (x87_timings.timing * cpu_multi));                    \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.timing) : (x87_concurrency.timing * cpu_multi));          \
        return 0;                                                                                                               \
    }

#define sf_FLD_CORE(name, optype, conv, timing)                                                                                 \
    static int sf_core_##name(uint32_t fetchdat, optype load_reg)                                                              \
    {                                                                                                                           \
        x86_cpu_t * const         cpu_cur = cpu_cur_inline();                                                                   \
        struct softfloat_status_t status;                                                                                       \
        floatx80                  result;                                                                                       \
        unsigned                  unmasked;                                                                                     \
                                                                                                                                \
        clear_C1();                                                                                                             \
        if (!IS_TAG_EMPTY(-1)) {                                                                                                \
            FPU_stack_overflow(fetchdat);                                                                                       \
            goto next_ins;                                                                                                      \
        }                                                                                                                       \
        status   = i387cw_to_sf_status(i387_get_control_word());                                                                \
        result   = conv(load_reg, &status);                                                                                     \
        unmasked = FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0);                                                 \
        if (!(unmasked & FPU_CW_Invalid)) {                                                                                     \
            FPU_push();                                                                                                         \
            FPU_save_regi(result, 0);                                                                                           \
        }                                                                                                                       \
                                                                                                                                \
next_ins:                                                                                                                       \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.timing) : (x87_timings.timing * cpu_multi));                    \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.timing) : (x87_concurrency.timing * cpu_multi));          \
        return 0;                                                                                                               \
    }

/* ST(0) converted into *save, and the status word the store leaves once
   its write is done, or -1 when it writes nothing: an unmasked exception,
   or an empty ST(0) with IE unmasked. Until then the status word stays as
   it was, which a write that faults leaves it */
#define sf_STORE_CORE(name, optype, conv, indefinite)                                                                           \
    static __inline int sf_store_##name(uint32_t fetchdat, optype *save)                                                        \
    {                                                                                                                           \
        struct softfloat_status_t status;                                                                                       \
        const uint16_t            sw = fpu_state.swd;                                                                           \
        uint16_t                  done;                                                                                         \
                                                                                                                                \
        *save = indefinite;                                                                                                     \
        clear_C1();                                                                                                             \
        if (IS_TAG_EMPTY(0)) {                                                                                                  \
            FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);                                                                 \
            if (!is_IA_masked())                                                                                                \
                return -1;                                                                                                      \
        } else {                                                                                                                \
            status = i387cw_to_sf_status(i387_get_control_word());                                                              \
            *save  = conv(FPU_read_regi(0), &status);                                                                           \
            if (FPU_exception(fetchdat, status.softfloat_exceptionFlags, 1))                                                    \
                return -1;                                                                                                      \
        }                                                                                                                       \
        done          = fpu_state.swd;                                                                                          \
        fpu_state.swd = sw;                                                                                                     \
        return done;                                                                                                            \
    }

// clang-format off
sf_FILD_CORE(FILDiw, int16_t, i32_to_extF80, fild_16)
sf_FILD_CORE(FILDil, int32_t, i32_to_extF80, fild_32)
sf_FILD_CORE(FILDiq, int64_t, i64_to_extF80, fild_64)
sf_FLD_CORE(FLDs, float32, f32_to_extF80, fst_32)
sf_FLD_CORE(FLDd, float64, f64_to_extF80, fld_64)
sf_STORE_CORE(FISTiw, int16_t, extF80_to_i16, int16_indefinite)
sf_STORE_CORE(FISTil, int32_t, extF80_to_i32_normal, int32_indefinite)
sf_STORE_CORE(FISTiq, int64_t, extF80_to_i64_normal, int64_indefinite)
sf_STORE_CORE(FSTs, float32, extF80_to_f32, float32_default_nan)
sf_STORE_CORE(FSTd, float64, extF80_to_f64, float64_default_nan)
// clang-format on

static int
sf_FILDiw_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int16_t           temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteaw();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FILDiw(fetchdat, temp);
}
#ifndef FPU_8087
static int
sf_FILDiw_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int16_t           temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteaw();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FILDiw(fetchdat, temp);
}
#endif

static int
sf_FILDil_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteal();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FILDil(fetchdat, temp);
}
#ifndef FPU_8087
static int
sf_FILDil_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteal();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FILDil(fetchdat, temp);
}
#endif

static int
sf_FILDiq_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int64_t           temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteaq();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FILDiq(fetchdat, temp);
}
#ifndef FPU_8087
static int
sf_FILDiq_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int64_t           temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteaq();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FILDiq(fetchdat, temp);
}
#endif

static int
sf_FBLD_PACKED_BCD_a16(uint32_t fetchdat)
{
    floatx80              result;
    uint16_t              load_reg_hi;
    uint64_t              load_reg_lo;
    int64_t               val64 = 0;
    int64_t               scale = 1;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(10);
    load_reg_hi = readmemw(easeg, (cpu_state.eaaddr + 8) & 0xffff);
    load_reg_lo = readmemq(easeg, cpu_state.eaaddr);
    if (cpu_state.abrt)
        return 1;
    clear_C1();
    if (!IS_TAG_EMPTY(-1)) {
        FPU_stack_overflow(fetchdat);
    } else {
        for (int n = 0; n < 16; n++) {
            val64 += ((load_reg_lo & 0x0f) * scale);
            load_reg_lo >>= 4;
            scale *= 10;
        }
        val64 += ((load_reg_hi & 0x0f) * scale);
        val64 += (((load_reg_hi >> 4) & 0x0f) * scale * 10);

        result = (floatx80) i64_to_extF80(val64);

        if (load_reg_hi & 0x8000)
            result = floatx80_chs(result); /* chs returns the negated copy */

        FPU_push();
        FPU_save_regi(result, 0);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fild_64) : (x87_timings.fild_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fild_64) : (x87_concurrency.fild_64 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FBLD_PACKED_BCD_a32(uint32_t fetchdat)
{
    floatx80              result;
    uint16_t              load_reg_hi;
    uint64_t              load_reg_lo;
    int64_t               val64 = 0;
    int64_t               scale = 1;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(10);
    load_reg_hi = readmemw(easeg, cpu_state.eaaddr + 8);
    load_reg_lo = readmemq(easeg, cpu_state.eaaddr);
    if (cpu_state.abrt)
        return 1;
    clear_C1();
    if (!IS_TAG_EMPTY(-1)) {
        FPU_stack_overflow(fetchdat);
    } else {
        for (int n = 0; n < 16; n++) {
            val64 += ((load_reg_lo & 0x0f) * scale);
            load_reg_lo >>= 4;
            scale *= 10;
        }
        val64 += ((load_reg_hi & 0x0f) * scale);
        val64 += (((load_reg_hi >> 4) & 0x0f) * scale * 10);

        result = (floatx80) i64_to_extF80(val64);

        if (load_reg_hi & 0x8000)
            result = floatx80_chs(result); /* chs returns the negated copy */

        FPU_push();
        FPU_save_regi(result, 0);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fild_64) : (x87_timings.fild_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fild_64) : (x87_concurrency.fild_64 * cpu_multi));
    return 0;
}
#endif

static int
sf_FLDs_a16(uint32_t fetchdat)
{
    float32 temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteal();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FLDs(fetchdat, temp);
}
#ifndef FPU_8087
static int
sf_FLDs_a32(uint32_t fetchdat)
{
    float32 temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteal();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FLDs(fetchdat, temp);
}
#endif

static int
sf_FLDd_a16(uint32_t fetchdat)
{
    float64 temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteaq();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FLDd(fetchdat, temp);
}
#ifndef FPU_8087
static int
sf_FLDd_a32(uint32_t fetchdat)
{
    float64 temp;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    temp = geteaq();
    if (cpu_state.abrt)
        return 1;
    return sf_core_FLDd(fetchdat, temp);
}
#endif

static int
sf_FLDe_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    floatx80          result;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(10);
    result.signif  = readmemq(easeg, cpu_state.eaaddr);
    result.signExp = readmemw(easeg, cpu_state.eaaddr + 8);
    if (cpu_state.abrt)
        return 1;

    clear_C1();
    if (!IS_TAG_EMPTY(-1)) {
        FPU_stack_overflow(fetchdat);
    } else {
        const int regnr = (fpu_state.tos - 1) & 7;
        fpu_state.tos             = regnr;
        fpu_state.st_space[regnr] = result;
        x87_sf_written           |= 1 << regnr;
        fpu_state.tag            &= ~(3 << (regnr * 2));
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_80) : (x87_timings.fld_80 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_80) : (x87_concurrency.fld_80 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FLDe_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    floatx80          result;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(10);
#ifndef OPS_286_386
    {
        const uint32_t lin = easeg + cpu_state.eaaddr;
        if (eal_r && ((lin & 7) == 0) && ((lin & 0xfff) <= 0xff6)) {
            const uint8_t *p = (const uint8_t *) eal_r;
            result.signif    = *(const uint64_t *) p;
            result.signExp   = *(const uint16_t *) (p + 8);
        } else {
            result.signif  = readmemq(easeg, cpu_state.eaaddr);
            result.signExp = readmemw(easeg, cpu_state.eaaddr + 8);
        }
    }
#else
    result.signif  = readmemq(easeg, cpu_state.eaaddr);
    result.signExp = readmemw(easeg, cpu_state.eaaddr + 8);
#endif
    if (cpu_state.abrt)
        return 1;

    clear_C1();
    if (!IS_TAG_EMPTY(-1)) {
        FPU_stack_overflow(fetchdat);
    } else {
        const int regnr = (fpu_state.tos - 1) & 7;
        fpu_state.tos             = regnr;
        fpu_state.st_space[regnr] = result;
        x87_sf_written           |= 1 << regnr;
        fpu_state.tag            &= ~(3 << (regnr * 2));
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_80) : (x87_timings.fld_80 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_80) : (x87_concurrency.fld_80 * cpu_multi));
    return 0;
}
#endif

static int
sf_FLD_sti(uint32_t fetchdat)
{
    const floatx80 floatx80_default_nan = packFloatx80(0, floatx80_default_nan_exp, floatx80_default_nan_fraction);
    floatx80       sti_reg;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (!IS_TAG_EMPTY(-1)) {
        FPU_stack_overflow(fetchdat);
        goto next_ins;
    }
    sti_reg = floatx80_default_nan;
    if (IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        if (!is_IA_masked())
            goto next_ins;
    } else
        sti_reg = FPU_read_regi(fetchdat & 7);

    FPU_push();
    FPU_save_regi(sti_reg, 0);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld) : (x87_timings.fld * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld) : (x87_concurrency.fld * cpu_multi));
    return 0;
}

static int
sf_FISTiw_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int16_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTiw(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaw(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_16) : (x87_timings.fist_16 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_16) : (x87_concurrency.fist_16 * cpu_multi));
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
sf_FISTiw_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int16_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTiw(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaw(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_16) : (x87_timings.fist_16 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_16) : (x87_concurrency.fist_16 * cpu_multi));
    return cpu_state.abrt;
}
#endif

static int
sf_FISTPiw_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int16_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTiw(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaw(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_16) : (x87_timings.fist_16 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_16) : (x87_concurrency.fist_16 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FISTPiw_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int16_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTiw(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaw(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_16) : (x87_timings.fist_16 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_16) : (x87_concurrency.fist_16 * cpu_multi));
    return 0;
}
#endif

static int
sf_FISTil_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTil(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_32) : (x87_timings.fist_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_32) : (x87_concurrency.fist_32 * cpu_multi));
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
sf_FISTil_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTil(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_32) : (x87_timings.fist_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_32) : (x87_concurrency.fist_32 * cpu_multi));
    return cpu_state.abrt;
}
#endif

static int
sf_FISTPil_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTil(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_32) : (x87_timings.fist_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_32) : (x87_concurrency.fist_32 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FISTPil_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTil(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_32) : (x87_timings.fist_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_32) : (x87_concurrency.fist_32 * cpu_multi));
    return 0;
}
#endif

static int
sf_FISTPiq_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int64_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTiq(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaq(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_64) : (x87_timings.fist_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_64) : (x87_concurrency.fist_64 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FISTPiq_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int64_t           save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FISTiq(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaq(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fist_64) : (x87_timings.fist_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fist_64) : (x87_concurrency.fist_64 * cpu_multi));
    return 0;
}
#endif

static int
sf_FBSTP_PACKED_BCD_a16(uint32_t fetchdat)
{
    struct softfloat_status_t status;
    uint16_t                  sw          = fpu_state.swd;
    uint16_t                  save_reg_hi = 0xffff;
    uint64_t                  save_reg_lo = BX_CONST64(0xC000000000000000);
    floatx80                  reg;
    int64_t                   save_val;
    int                       sign;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA(10);
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        if (!is_IA_masked())
            goto next_ins;
    } else {
        status   = i387cw_to_sf_status(i387_get_control_word());
        reg      = FPU_read_regi(0);
        save_val = extF80_to_i64_normal(reg, &status);
        sign     = extF80_sign(reg);
        if (sign)
            save_val = -save_val;

        if (save_val > BX_CONST64(999999999999999999))
            softfloat_setFlags(&status, softfloat_flag_invalid); // throw away other flags

        if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid)) {
            save_reg_hi = sign ? 0x8000 : 0;
            save_reg_lo = 0;
            for (int i = 0; i < 16; i++) {
                save_reg_lo += ((uint64_t) (save_val % 10)) << (4 * i);
                save_val /= 10;
            }
            save_reg_hi += (uint16_t) (save_val % 10);
            save_val /= 10;
            save_reg_hi += (uint16_t) (save_val % 10) << 4;
        }
        /* check for fpu arithmetic exceptions */
        if (FPU_exception(fetchdat, status.softfloat_exceptionFlags, 1)) {
            goto next_ins;
        }
    }
    // store to the memory might generate an exception, in this case original FPU_SW must be kept
    swap_values16u(sw, fpu_state.swd);

    // write packed bcd to memory
    writememq(easeg, cpu_state.eaaddr, save_reg_lo);
    writememw(easeg, cpu_state.eaaddr + 8, save_reg_hi);
    if (cpu_state.abrt)
        return 1;
    FPU_store_done(sw);
    FPU_pop();

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fbstp) : (x87_timings.fbstp * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fbstp) : (x87_concurrency.fbstp * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FBSTP_PACKED_BCD_a32(uint32_t fetchdat)
{
    struct softfloat_status_t status;
    uint16_t                  sw          = fpu_state.swd;
    uint16_t                  save_reg_hi = 0xffff;
    uint64_t                  save_reg_lo = BX_CONST64(0xC000000000000000);
    floatx80                  reg;
    int64_t                   save_val;
    int                       sign;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA(10);
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        if (!is_IA_masked())
            goto next_ins;
    } else {
        status   = i387cw_to_sf_status(i387_get_control_word());
        reg      = FPU_read_regi(0);
        save_val = extF80_to_i64_normal(reg, &status);
        sign     = extF80_sign(reg);
        if (sign)
            save_val = -save_val;

        if (save_val > BX_CONST64(999999999999999999))
            softfloat_setFlags(&status, softfloat_flag_invalid); // throw away other flags

        if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid)) {
            save_reg_hi = sign ? 0x8000 : 0;
            save_reg_lo = 0;
            for (int i = 0; i < 16; i++) {
                save_reg_lo += ((uint64_t) (save_val % 10)) << (4 * i);
                save_val /= 10;
            }
            save_reg_hi += (uint16_t) (save_val % 10);
            save_val /= 10;
            save_reg_hi += (uint16_t) (save_val % 10) << 4;
        }
        /* check for fpu arithmetic exceptions */
        if (FPU_exception(fetchdat, status.softfloat_exceptionFlags, 1)) {
            goto next_ins;
        }
    }
    // store to the memory might generate an exception, in this case original FPU_SW must be kept
    swap_values16u(sw, fpu_state.swd);

    // write packed bcd to memory
    writememq(easeg, cpu_state.eaaddr, save_reg_lo);
    writememw(easeg, cpu_state.eaaddr + 8, save_reg_hi);
    if (cpu_state.abrt)
        return 1;
    FPU_store_done(sw);
    FPU_pop();

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fbstp) : (x87_timings.fbstp * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fbstp) : (x87_concurrency.fbstp * cpu_multi));
    return 0;
}
#endif

static int
sf_FSTs_a16(uint32_t fetchdat)
{
    float32 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTs(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_32) : (x87_timings.fst_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_32) : (x87_concurrency.fst_32 * cpu_multi));
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
sf_FSTs_a32(uint32_t fetchdat)
{
    float32 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTs(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_32) : (x87_timings.fst_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_32) : (x87_concurrency.fst_32 * cpu_multi));
    return cpu_state.abrt;
}
#endif

static int
sf_FSTPs_a16(uint32_t fetchdat)
{
    float32 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTs(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_32) : (x87_timings.fst_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_32) : (x87_concurrency.fst_32 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FSTPs_a32(uint32_t fetchdat)
{
    float32 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTs(fetchdat, &save_reg);
    if (sw >= 0) {
        seteal(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_32) : (x87_timings.fst_32 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_32) : (x87_concurrency.fst_32 * cpu_multi));
    return 0;
}
#endif

static int
sf_FSTd_a16(uint32_t fetchdat)
{
    float64 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTd(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaq(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_64) : (x87_timings.fst_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_64) : (x87_concurrency.fst_64 * cpu_multi));
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
sf_FSTd_a32(uint32_t fetchdat)
{
    float64 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTd(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaq(save_reg);
        if (!cpu_state.abrt)
            FPU_store_done(sw);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_64) : (x87_timings.fst_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_64) : (x87_concurrency.fst_64 * cpu_multi));
    return cpu_state.abrt;
}
#endif

static int
sf_FSTPd_a16(uint32_t fetchdat)
{
    float64 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTd(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaq(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_64) : (x87_timings.fst_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_64) : (x87_concurrency.fst_64 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FSTPd_a32(uint32_t fetchdat)
{
    float64 save_reg;
    int     sw;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    sw = sf_store_FSTd(fetchdat, &save_reg);
    if (sw >= 0) {
        seteaq(save_reg);
        if (cpu_state.abrt)
            return 1;
        FPU_store_done(sw);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_64) : (x87_timings.fst_64 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_64) : (x87_concurrency.fst_64 * cpu_multi));
    return 0;
}
#endif

static int
sf_FSTPe_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    const floatx80    floatx80_default_nan = packFloatx80(0, floatx80_default_nan_exp, floatx80_default_nan_fraction);
    floatx80       save_reg;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA(10);
    if (cpu_state.abrt)
        return 1;
    save_reg = floatx80_default_nan;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        if (!is_IA_masked()) {
            goto next_ins;
        }
    } else {
        save_reg = FPU_read_regi(0);
    }
    writememq(easeg, cpu_state.eaaddr, save_reg.signif);
    writememw(easeg, cpu_state.eaaddr + 8, save_reg.signExp);
    if (cpu_state.abrt)
        return 1; /* a faulting store leaves the stack as it was */
    FPU_pop();

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_80) : (x87_timings.fst_80 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_80) : (x87_concurrency.fst_80 * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
sf_FSTPe_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    const floatx80    floatx80_default_nan = packFloatx80(0, floatx80_default_nan_exp, floatx80_default_nan_fraction);
    floatx80          save_reg;

    FP_ENTER();
    FPU_check_pending_exceptions();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA(10);
    if (cpu_state.abrt)
        return 1;
    save_reg = floatx80_default_nan;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        if (!is_IA_masked())
            goto next_ins;
    } else {
        save_reg = FPU_read_regi(0);
    }
#ifndef OPS_286_386
    {
        const uint32_t lin = easeg + cpu_state.eaaddr;
        if (eal_w && ((lin & 7) == 0) && ((lin & 0xfff) <= 0xff6)) {
            uint8_t *p            = (uint8_t *) eal_w;
            *(uint64_t *) p       = save_reg.signif;
            *(uint16_t *) (p + 8) = save_reg.signExp;
        } else {
            writememq(easeg, cpu_state.eaaddr, save_reg.signif);
            writememw(easeg, cpu_state.eaaddr + 8, save_reg.signExp);
        }
    }
#else
    writememq(easeg, cpu_state.eaaddr, save_reg.signif);
    writememw(easeg, cpu_state.eaaddr + 8, save_reg.signExp);
#endif
    if (cpu_state.abrt)
        return 1; /* a faulting store leaves the stack as it was */
    FPU_pop();

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst_80) : (x87_timings.fst_80 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst_80) : (x87_concurrency.fst_80 * cpu_multi));
    return 0;
}
#endif

static int
sf_FST_sti(uint32_t fetchdat)
{
    floatx80 st0_reg;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 0);
    } else {
        st0_reg = FPU_read_regi(0);
        FPU_save_regi(st0_reg, fetchdat & 7);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst) : (x87_timings.fst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst) : (x87_concurrency.fst * cpu_multi));
    return 0;
}

static int
sf_FSTP_sti(uint32_t fetchdat)
{
    floatx80 st0_reg;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        /* Stack underflow: masked, the QNaN indefinite and the pop;
           unmasked, nothing changes */
        FPU_stack_underflow(fetchdat, fetchdat & 7, 1);
    } else {
        st0_reg = FPU_read_regi(0);
        FPU_save_regi(st0_reg, fetchdat & 7);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst) : (x87_timings.fst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst) : (x87_concurrency.fst * cpu_multi));
    return 0;
}

#ifndef FPU_8087
#    ifndef OPS_286_386
#        define sf_FCMOV(condition)                                    \
            static int sf_FCMOV##condition(uint32_t fetchdat)          \
            {                                                          \
                FP_ENTER();                                            \
                FPU_check_pending_exceptions();                        \
                cpu_state.pc++;                                        \
                if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7))     \
                    FPU_stack_underflow(fetchdat, 0, 0);               \
                else {                                                 \
                    if (cond_##condition) {                            \
                        FPU_save_regi(FPU_read_regi(fetchdat & 7), 0); \
                    }                                                  \
                }                                                      \
                CLOCK_CYCLES_FPU(4);                                   \
                return 0;                                              \
            }

#        define cond_U  (PF_SET())
#        define cond_NU (!PF_SET())

// clang-format off
sf_FCMOV(B)
sf_FCMOV(E)
sf_FCMOV(BE)
sf_FCMOV(U)
sf_FCMOV(NB)
sf_FCMOV(NE)
sf_FCMOV(NBE)
sf_FCMOV(NU)
// clang-format on
#    endif
#endif

#ifdef IS_DYNAREC
/* For the recompiler (codegen_ops_fpu_sf.c): a load's core takes the
   operand the compiled code loaded into sf_jit_operand; a store's leaves
   the value to write there, for the compiled code to write, and answers
   what it does then (sf_jit_op_t) */
static int
sf_jit_FILDiw(uint32_t fetchdat)
{
    return sf_core_FILDiw(fetchdat, (int16_t) sf_jit_operand_32());
}
static int
sf_jit_FILDil(uint32_t fetchdat)
{
    return sf_core_FILDil(fetchdat, (int32_t) sf_jit_operand_32());
}
static int
sf_jit_FILDiq(uint32_t fetchdat)
{
    return sf_core_FILDiq(fetchdat, (int64_t) sf_jit_operand);
}
static int
sf_jit_FLDs(uint32_t fetchdat)
{
    return sf_core_FLDs(fetchdat, (float32) sf_jit_operand_32());
}
static int
sf_jit_FLDd(uint32_t fetchdat)
{
    return sf_core_FLDd(fetchdat, (float64) sf_jit_operand);
}

#    define sf_JIT_STORE(name, optype, utype)                                     \
        static int sf_jit_##name(uint32_t fetchdat)                               \
        {                                                                         \
            optype    save_reg;                                                   \
            const int sw = sf_store_##name(fetchdat, &save_reg);                  \
                                                                                  \
            if (sw < 0)                                                           \
                return SF_JIT_STORE_SKIP;                                         \
            sf_jit_operand = (utype) save_reg;                                    \
            return sw | (x87_ferr_store_held() ? SF_JIT_STORE_FERR : 0);          \
        }

// clang-format off
sf_JIT_STORE(FISTiw, int16_t, uint16_t)
sf_JIT_STORE(FISTil, int32_t, uint32_t)
sf_JIT_STORE(FISTiq, int64_t, uint64_t)
sf_JIT_STORE(FSTs, float32, uint32_t)
sf_JIT_STORE(FSTd, float64, uint64_t)
// clang-format on

/* The loads, stores and compares among the instructions sf_jit_lookup hands
   out */
static const sf_jit_op_t *
sf_jit_lookup_ldst(int (*handler)(uint32_t fetchdat))
{
    static const struct {
        int (*handler)(uint32_t fetchdat);
        sf_jit_op_t op;
    } ops[] = {
        { sf_FILDiw_a16, { sf_jit_FILDiw, 2, 0 } },
        { sf_FILDiw_a32, { sf_jit_FILDiw, 2, 0 } },
        { sf_FILDil_a16, { sf_jit_FILDil, 4, 0 } },
        { sf_FILDil_a32, { sf_jit_FILDil, 4, 0 } },
        { sf_FILDiq_a16, { sf_jit_FILDiq, 8, 0 } },
        { sf_FILDiq_a32, { sf_jit_FILDiq, 8, 0 } },
        { sf_FLDs_a16, { sf_jit_FLDs, 4, 0, 1 } },
        { sf_FLDs_a32, { sf_jit_FLDs, 4, 0, 1 } },
        { sf_FLDd_a16, { sf_jit_FLDd, 8, 0, 1 } },
        { sf_FLDd_a32, { sf_jit_FLDd, 8, 0, 1 } },
        { sf_FISTiw_a16, { sf_jit_FISTiw, 2, SF_JIT_STORE } },
        { sf_FISTiw_a32, { sf_jit_FISTiw, 2, SF_JIT_STORE } },
        { sf_FISTPiw_a16, { sf_jit_FISTiw, 2, SF_JIT_STORE_POP } },
        { sf_FISTPiw_a32, { sf_jit_FISTiw, 2, SF_JIT_STORE_POP } },
        { sf_FISTil_a16, { sf_jit_FISTil, 4, SF_JIT_STORE } },
        { sf_FISTil_a32, { sf_jit_FISTil, 4, SF_JIT_STORE } },
        { sf_FISTPil_a16, { sf_jit_FISTil, 4, SF_JIT_STORE_POP } },
        { sf_FISTPil_a32, { sf_jit_FISTil, 4, SF_JIT_STORE_POP } },
        { sf_FISTPiq_a16, { sf_jit_FISTiq, 8, SF_JIT_STORE_POP } },
        { sf_FISTPiq_a32, { sf_jit_FISTiq, 8, SF_JIT_STORE_POP } },
        { sf_FSTs_a16, { sf_jit_FSTs, 4, SF_JIT_STORE, 1 } },
        { sf_FSTs_a32, { sf_jit_FSTs, 4, SF_JIT_STORE, 1 } },
        { sf_FSTPs_a16, { sf_jit_FSTs, 4, SF_JIT_STORE_POP, 1 } },
        { sf_FSTPs_a32, { sf_jit_FSTs, 4, SF_JIT_STORE_POP, 1 } },
        { sf_FSTd_a16, { sf_jit_FSTd, 8, SF_JIT_STORE, 1 } },
        { sf_FSTd_a32, { sf_jit_FSTd, 8, SF_JIT_STORE, 1 } },
        { sf_FSTPd_a16, { sf_jit_FSTd, 8, SF_JIT_STORE_POP, 1 } },
        { sf_FSTPd_a32, { sf_jit_FSTd, 8, SF_JIT_STORE_POP, 1 } },
        { sf_FCOMs_a16, { sf_jit_FCOMs, 4 } },
        { sf_FCOMs_a32, { sf_jit_FCOMs, 4 } },
        { sf_FCOMPs_a16, { sf_jit_FCOMPs, 4 } },
        { sf_FCOMPs_a32, { sf_jit_FCOMPs, 4 } },
        { sf_FCOMd_a16, { sf_jit_FCOMd, 8 } },
        { sf_FCOMd_a32, { sf_jit_FCOMd, 8 } },
        { sf_FCOMPd_a16, { sf_jit_FCOMPd, 8 } },
        { sf_FCOMPd_a32, { sf_jit_FCOMPd, 8 } },
        { sf_FCOMiw_a16, { sf_jit_FCOMiw, 2 } },
        { sf_FCOMiw_a32, { sf_jit_FCOMiw, 2 } },
        { sf_FCOMPiw_a16, { sf_jit_FCOMPiw, 2 } },
        { sf_FCOMPiw_a32, { sf_jit_FCOMPiw, 2 } },
        { sf_FCOMil_a16, { sf_jit_FCOMil, 4 } },
        { sf_FCOMil_a32, { sf_jit_FCOMil, 4 } },
        { sf_FCOMPil_a16, { sf_jit_FCOMPil, 4 } },
        { sf_FCOMPil_a32, { sf_jit_FCOMPil, 4 } },
        { sf_FCOM_sti, { sf_jit_FCOM_sti, 0 } },
        { sf_FCOMP_sti, { sf_jit_FCOMP_sti, 0 } },
        { sf_FCOMPP, { sf_jit_FCOMPP, 0 } },
        { sf_FUCOM_sti, { sf_jit_FUCOM_sti, 0 } },
        { sf_FUCOMP_sti, { sf_jit_FUCOMP_sti, 0 } },
        { sf_FUCOMPP, { sf_jit_FUCOMPP, 0 } },
    };

    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
        if (ops[i].handler == handler)
            return &ops[i].op;
    }
    return NULL;
}
#endif
