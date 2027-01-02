/* A compare's work past its operand fetch is its core (sf_core_*), which the
   handler calls: the recompiler calls the same cores (codegen_ops_fpu_sf.c,
   through sf_jit_lookup) */
#define sf_CMP_CORE(name, optype, use_var, is_nan, cycle_postfix)                                                                                  \
    static int sf_core_FCOM##name(uint32_t fetchdat, optype temp, int pop)                                                                         \
    {                                                                                                                                              \
        floatx80                  a;                                                                                                               \
        int                       rc;                                                                                                              \
        struct softfloat_status_t status;                                                                                                          \
        clear_C1();                                                                                                                                \
        if (IS_TAG_EMPTY(0)) {                                                                                                                     \
            FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);                                                                                    \
            if (is_IA_masked()) { /* unmasked #IA: flags kept */                                                                                   \
                setcc(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);                                                                                          \
                if (pop)                                                                                                                           \
                    FPU_pop();                                                                                                                     \
            }                                                                                                                                      \
            goto next_ins;                                                                                                                         \
        }                                                                                                                                          \
        status = i387cw_to_sf_status(i387_get_control_word());                                                                                     \
        a      = FPU_read_regi(0);                                                                                                                 \
        if (is_nan) {                                                                                                                              \
            rc = softfloat_relation_unordered;                                                                                                     \
            softfloat_raiseFlags(&status, softfloat_flag_invalid);                                                                                 \
        } else {                                                                                                                                   \
            rc = extF80_compare_normal(a, use_var, &status);                                                                                       \
        }                                                                                                                                          \
        if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid) || is_IA_masked())                                                         \
            setcc(FPU_status_word_flags_fpu_compare(rc));                                                                                          \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0) && pop)                                                                   \
            FPU_pop();                                                                                                                             \
                                                                                                                                                   \
next_ins:                                                                                                                                          \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom##cycle_postfix) : ((x87_timings.fcom##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom##cycle_postfix) : ((x87_concurrency.fcom##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }

#define sf_CMP_MEM(instr, name, optype, a_size, rw, pop)       \
    static int sf_##instr##name##_a##a_size(uint32_t fetchdat) \
    {                                                          \
        optype temp;                                           \
        FP_ENTER();                                            \
        FPU_check_pending_exceptions();                        \
        fetch_ea_##a_size(fetchdat);                           \
        SEG_CHECK_READ(cpu_state.ea_seg);                      \
        temp = rw;                                             \
        if (cpu_state.abrt)                                    \
            return 1;                                          \
        return sf_core_FCOM##name(fetchdat, temp, pop);        \
    }
#define cmp_FPU(name, optype, a_size, rw)          \
    sf_CMP_MEM(FCOM, name, optype, a_size, rw, 0)  \
    sf_CMP_MEM(FCOMP, name, optype, a_size, rw, 1)

// clang-format off
sf_CMP_CORE(s, float32, f32_to_extF80(temp, &status), extF80_isNaN(a) || extF80_isUnsupported(a) || f32_isNaN(temp), _32)
sf_CMP_CORE(d, float64, f64_to_extF80(temp, &status), extF80_isNaN(a) || extF80_isUnsupported(a) || f64_isNaN(temp), _64)
sf_CMP_CORE(iw, int16_t, i32_to_extF80((int32_t)temp), 0, _i16)
sf_CMP_CORE(il, int32_t, i32_to_extF80(temp), 0, _i32)

cmp_FPU(s, float32, 16, geteal())
cmp_FPU(d, float64, 16, geteaq())
cmp_FPU(iw, int16_t, 16, (int16_t)geteaw())
cmp_FPU(il, int32_t, 16, (int32_t)geteal())
#ifndef FPU_8087
cmp_FPU(s, float32, 32, geteal())
cmp_FPU(d, float64, 32, geteaq())
cmp_FPU(iw, int16_t, 32, (int16_t)geteaw())
cmp_FPU(il, int32_t, 32, (int32_t)geteal())
#endif
// clang-format on

/* ST(0) with ST(st), then pops registers popped */
#define sf_CMP_REG(name, st, compare, pops, timing)                                                                        \
    static int sf_core_##name(uint32_t fetchdat)                                                                           \
    {                                                                                                                      \
        struct softfloat_status_t status;                                                                                  \
        int                       rc;                                                                                      \
                                                                                                                           \
        clear_C1();                                                                                                        \
        if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(st)) {                                                                         \
            FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);                                                            \
            if (is_IA_masked()) { /* unmasked #IA: flags kept */                                                           \
                setcc(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);                                                                  \
                for (int i = 0; i < pops; i++)                                                                             \
                    FPU_pop();                                                                                             \
            }                                                                                                              \
            goto next_ins;                                                                                                 \
        }                                                                                                                  \
        status = i387cw_to_sf_status(i387_get_control_word());                                                             \
        rc     = compare(FPU_read_regi(0), FPU_read_regi(st), &status);                                                    \
        if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid) || is_IA_masked())                                 \
            setcc(FPU_status_word_flags_fpu_compare(rc));                                                                  \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {                                                \
            for (int i = 0; i < pops; i++)                                                                                 \
                FPU_pop();                                                                                                 \
        }                                                                                                                  \
                                                                                                                           \
next_ins:                                                                                                                  \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.timing) : (x87_timings.timing * cpu_multi));               \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.timing) : (x87_concurrency.timing * cpu_multi));     \
        return 0;                                                                                                          \
    }                                                                                                                      \
    static int sf_##name(uint32_t fetchdat)                                                                                \
    {                                                                                                                      \
        FP_ENTER();                                                                                                        \
        FPU_check_pending_exceptions();                                                                                    \
        cpu_state.pc++;                                                                                                    \
        return sf_core_##name(fetchdat);                                                                                   \
    }

sf_CMP_REG(FCOM_sti, fetchdat & 7, extF80_compare_normal, 0, fcom)
sf_CMP_REG(FCOMP_sti, fetchdat & 7, extF80_compare_normal, 1, fcom)
sf_CMP_REG(FCOMPP, 1, extF80_compare_normal, 2, fcom)
#ifndef FPU_8087
sf_CMP_REG(FUCOM_sti, fetchdat & 7, extF80_compare_quiet, 0, fucom)
sf_CMP_REG(FUCOMP_sti, fetchdat & 7, extF80_compare_quiet, 1, fucom)
sf_CMP_REG(FUCOMPP, 1, extF80_compare_quiet, 2, fucom)
#endif

#ifdef IS_DYNAREC
/* For the recompiler: two normal numbers or zeros are compared here, the
   rest in the core */
#    define sf_JIT_CMP(name, b_valid, slow, pops)                                  \
        static int sf_jit_##name(uint32_t fetchdat)                                \
        {                                                                          \
            floatx80 b;                                                            \
            int      cc;                                                           \
                                                                                   \
            if (!IS_TAG_EMPTY(0) && b_valid) {                                     \
                cc = sf_fast_compare(FPU_read_regi(0), b);                         \
                if (cc >= 0) {                                                     \
                    setcc(cc);                                                     \
                    x87_ferr_store_clear();                                        \
                    for (int i = 0; i < pops; i++)                                 \
                        FPU_pop();                                                 \
                    return 0;                                                      \
                }                                                                  \
            }                                                                      \
            return slow;                                                           \
        }
#    define sf_JIT_CMP_MEM(name, optype, operand, load)                                                           \
        sf_JIT_CMP(FCOM##name, load((optype) operand, &b), sf_core_FCOM##name(fetchdat, (optype) operand, 0), 0)  \
        sf_JIT_CMP(FCOMP##name, load((optype) operand, &b), sf_core_FCOM##name(fetchdat, (optype) operand, 1), 1)
#    define sf_JIT_CMP_REG(name, st, pops) \
        sf_JIT_CMP(name, !IS_TAG_EMPTY(st) && (b = FPU_read_regi(st), 1), sf_core_##name(fetchdat), pops)

// clang-format off
sf_JIT_CMP_MEM(s, float32, sf_jit_operand_32(), sf_fast_load_f32_or_zero)
sf_JIT_CMP_MEM(d, float64, sf_jit_operand, sf_fast_load_f64_or_zero)
sf_JIT_CMP_MEM(iw, int16_t, sf_jit_operand_32(), sf_fast_load_i32_or_zero)
sf_JIT_CMP_MEM(il, int32_t, sf_jit_operand_32(), sf_fast_load_i32_or_zero)
sf_JIT_CMP_REG(FCOM_sti, fetchdat & 7, 0)
sf_JIT_CMP_REG(FCOMP_sti, fetchdat & 7, 1)
sf_JIT_CMP_REG(FCOMPP, 1, 2)
sf_JIT_CMP_REG(FUCOM_sti, fetchdat & 7, 0)
sf_JIT_CMP_REG(FUCOMP_sti, fetchdat & 7, 1)
sf_JIT_CMP_REG(FUCOMPP, 1, 2)
// clang-format on
#endif

#ifndef FPU_8087
#ifndef OPS_286_386
static int
sf_FCOMI_st0_stj(uint32_t fetchdat)
{
    floatx80                  a;
    floatx80                  b;
    struct softfloat_status_t status;
    int                       rc;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    flags_rebuild();
    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        /* Unordered, but with #IA unmasked the flags are not set */
        if (is_IA_masked())
            FPU_write_eflags_fpu_compare(softfloat_relation_unordered);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    rc     = extF80_compare_normal(a, b, &status);
    if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid) || is_IA_masked())
        FPU_write_eflags_fpu_compare(rc);
    FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom) : (x87_timings.fcom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom) : (x87_concurrency.fcom * cpu_multi));
    return 0;
}
static int
sf_FCOMIP_st0_stj(uint32_t fetchdat)
{
    floatx80                  a;
    floatx80                  b;
    struct softfloat_status_t status;
    int                       rc;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    flags_rebuild();
    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        /* Unordered, but with #IA unmasked the flags are not set */
        if (is_IA_masked())
            FPU_write_eflags_fpu_compare(softfloat_relation_unordered);
        if (is_IA_masked()) {
            FPU_pop();
        }
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    rc     = extF80_compare_normal(a, b, &status);
    if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid) || is_IA_masked())
        FPU_write_eflags_fpu_compare(rc);
    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_pop();
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom) : (x87_timings.fcom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom) : (x87_concurrency.fcom * cpu_multi));
    return 0;
}
#endif

#    ifndef OPS_286_386
static int
sf_FUCOMI_st0_stj(uint32_t fetchdat)
{
    floatx80                  a;
    floatx80                  b;
    struct softfloat_status_t status;
    int                       rc;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    flags_rebuild();
    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        /* Unordered, but with #IA unmasked the flags are not set */
        if (is_IA_masked())
            FPU_write_eflags_fpu_compare(softfloat_relation_unordered);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    rc     = extF80_compare_quiet(a, b, &status);
    if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid) || is_IA_masked())
        FPU_write_eflags_fpu_compare(rc);
    FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fucom) : (x87_timings.fucom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fucom) : (x87_concurrency.fucom * cpu_multi));
    return 0;
}
static int
sf_FUCOMIP_st0_stj(uint32_t fetchdat)
{
    floatx80                  a;
    floatx80                  b;
    struct softfloat_status_t status;
    int                       rc;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    flags_rebuild();
    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        /* Unordered, but with #IA unmasked the flags are not set */
        if (is_IA_masked())
            FPU_write_eflags_fpu_compare(softfloat_relation_unordered);
        if (is_IA_masked())
            FPU_pop();

        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    rc     = extF80_compare_quiet(a, b, &status);
    if (!(status.softfloat_exceptionFlags & softfloat_flag_invalid) || is_IA_masked())
        FPU_write_eflags_fpu_compare(rc);
    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))
        FPU_pop();

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fucom) : (x87_timings.fucom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fucom) : (x87_concurrency.fucom * cpu_multi));
    return 0;
}
#endif
#endif

static int
sf_FTST(uint32_t fetchdat)
{
    const floatx80            Const_Z = packFloatx80(0, 0x0000, 0);
    struct softfloat_status_t status;
    int                       rc;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        /* FTST sets "unordered" whether or not #IA is masked (SDM 1999, FTST),
           unlike FCOM */
        setcc(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    } else {
        status = i387cw_to_sf_status(i387_get_control_word());
        rc     = extF80_compare_normal(FPU_read_regi(0), Const_Z, &status);
        setcc(FPU_status_word_flags_fpu_compare(rc)); /* unordered for a NaN, #IA masked or not */
        FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0);
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.ftst) : (x87_timings.ftst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.ftst) : (x87_concurrency.ftst * cpu_multi));
    return 0;
}

#ifndef FPU_8087
static int
sf_FTSTP(uint32_t fetchdat)
{
    const floatx80            Const_Z = packFloatx80(0, 0x0000, 0);
    struct softfloat_status_t status;
    int                       rc;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_exception(fetchdat, FPU_EX_Stack_Underflow, 0);
        /* FTST sets "unordered" whether or not #IA is masked (SDM 1999, FTST),
           unlike FCOM */
        setcc(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    } else {
        status = i387cw_to_sf_status(i387_get_control_word());
        rc     = extF80_compare_normal(FPU_read_regi(0), Const_Z, &status);
        setcc(FPU_status_word_flags_fpu_compare(rc)); /* unordered for a NaN, #IA masked or not */
        FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0);
        FPU_pop();
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.ftst) : (x87_timings.ftst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.ftst) : (x87_concurrency.ftst * cpu_multi));
    return 0;
}
#endif

static int
sf_FXAM(UNUSED(uint32_t fetchdat))
{
    floatx80            reg;
    int                 sign;
    softfloat_class_t   aClass;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    reg  = FPU_read_regi(0);
    sign = extF80_sign(reg);
    /*
     * Examine the contents of the ST(0) register and sets the condition
     * code flags C0, C2 and C3 in the FPU status word to indicate the
     * class of value or number in the register.
     */
    if (IS_TAG_EMPTY(0)) {
        setcc(FPU_SW_C0 | FPU_SW_C1 | FPU_SW_C3);
    } else {
        aClass = extF80_class(reg);
        switch (aClass) {
            case softfloat_zero:
                setcc(FPU_SW_C1 | FPU_SW_C3);
                break;
            case softfloat_SNaN:
            case softfloat_QNaN:
                // unsupported handled as NaNs
                if (extF80_isUnsupported(reg))
                    setcc(FPU_SW_C1);
                else
                    setcc(FPU_SW_C0 | FPU_SW_C1);
                break;
            case softfloat_negative_inf:
            case softfloat_positive_inf:
                setcc(FPU_SW_C0 | FPU_SW_C1 | FPU_SW_C2);
                break;
            case softfloat_denormal:
                setcc(FPU_SW_C1 | FPU_SW_C2 | FPU_SW_C3);
                break;
            case softfloat_normalized:
                setcc(FPU_SW_C1 | FPU_SW_C2);
                break;
        }
    }
    /*
     * The C1 flag is set to the sign of the value in ST(0), regardless
     * of whether the register is empty or full.
     */
    if (!sign)
        clear_C1();

    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fxam) : (x87_timings.fxam * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fxam) : (x87_concurrency.fxam * cpu_multi));
    return 0;
}
