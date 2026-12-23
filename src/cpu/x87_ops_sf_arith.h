/* Each instruction's work past its operand fetch is its core
   (sf_core_*), which the handler calls: the recompiler calls the same cores
   (codegen_ops_fpu_sf.c, through sf_jit_lookup below) */

#define sf_FPU_CORES(name, optype, use_var, is_nan, cycle_postfix)                                                                                  \
    static int sf_core_FADD##name(uint32_t fetchdat, optype temp)                                                                                   \
    {                                                                                                                                               \
        floatx80           a, result;                                                                                                               \
        struct softfloat_status_t status;                                                                                                           \
        clear_C1();                                                                                                                                 \
        if (IS_TAG_EMPTY(0)) {                                                                                                                      \
            FPU_stack_underflow(fetchdat, 0, 0);                                                                                                    \
            goto next_ins;                                                                                                                          \
        }                                                                                                                                           \
        status = i387cw_to_sf_status(i387_get_control_word());                                                                          \
        a      = FPU_read_regi(0);                                                                                                                  \
        if (!is_nan)                                                                                                                                \
            result = extF80_add(a, use_var, &status);                                                                                               \
                                                                                                                                                    \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))                                                                           \
            FPU_save_regi(result, 0);                                                                                                               \
                                                                                                                                                    \
next_ins:                                                                                                                                           \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd##cycle_postfix) : ((x87_timings.fadd##cycle_postfix) * cpu_multi));            \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi));  \
        return 0;                                                                                                                                   \
    }                                                                                                                                               \
    static int sf_core_FDIV##name(uint32_t fetchdat, optype temp)                                                                                   \
    {                                                                                                                                               \
        floatx80           a, result;                                                                                                               \
        struct softfloat_status_t status;                                                                                                           \
        clear_C1();                                                                                                                                 \
        if (IS_TAG_EMPTY(0)) {                                                                                                                      \
            FPU_stack_underflow(fetchdat, 0, 0);                                                                                                    \
            goto next_ins;                                                                                                                          \
        }                                                                                                                                           \
        status = i387cw_to_sf_status(i387_get_control_word());                                                                          \
        a      = FPU_read_regi(0);                                                                                                                  \
        if (!is_nan) {                                                                                                                              \
            result = extF80_div(a, use_var, &status);                                                                                               \
        }                                                                                                                                           \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))                                                                           \
            FPU_save_regi(result, 0);                                                                                                               \
                                                                                                                                                    \
next_ins:                                                                                                                                           \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv##cycle_postfix) : ((x87_timings.fdiv##cycle_postfix) * cpu_multi));            \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi));  \
        return 0;                                                                                                                                   \
    }                                                                                                                                               \
    static int sf_core_FDIVR##name(uint32_t fetchdat, optype temp)                                                                                  \
    {                                                                                                                                               \
        floatx80           a, result;                                                                                                               \
        struct softfloat_status_t status;                                                                                                           \
        clear_C1();                                                                                                                                 \
        if (IS_TAG_EMPTY(0)) {                                                                                                                      \
            FPU_stack_underflow(fetchdat, 0, 0);                                                                                                    \
            goto next_ins;                                                                                                                          \
        }                                                                                                                                           \
        status = i387cw_to_sf_status(i387_get_control_word());                                                                          \
        a      = FPU_read_regi(0);                                                                                                                  \
        if (!is_nan) {                                                                                                                              \
            result = extF80_div(use_var, a, &status);                                                                                               \
        }                                                                                                                                           \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))                                                                           \
            FPU_save_regi(result, 0);                                                                                                               \
                                                                                                                                                    \
next_ins:                                                                                                                                           \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv##cycle_postfix) : ((x87_timings.fdiv##cycle_postfix) * cpu_multi));            \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv##cycle_postfix) : ((x87_concurrency.fdiv##cycle_postfix) * cpu_multi));  \
        return 0;                                                                                                                                   \
    }                                                                                                                                               \
    static int sf_core_FMUL##name(uint32_t fetchdat, optype temp)                                                                                   \
    {                                                                                                                                               \
        floatx80           a, result;                                                                                                               \
        struct softfloat_status_t status;                                                                                                           \
        clear_C1();                                                                                                                                 \
        if (IS_TAG_EMPTY(0)) {                                                                                                                      \
            FPU_stack_underflow(fetchdat, 0, 0);                                                                                                    \
            goto next_ins;                                                                                                                          \
        }                                                                                                                                           \
        status = i387cw_to_sf_status(i387_get_control_word());                                                                          \
        a      = FPU_read_regi(0);                                                                                                                  \
        if (!is_nan) {                                                                                                                              \
            result = extF80_mul(a, use_var, &status);                                                                                               \
        }                                                                                                                                           \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))                                                                           \
            FPU_save_regi(result, 0);                                                                                                               \
                                                                                                                                                    \
next_ins:                                                                                                                                           \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul##cycle_postfix) : ((x87_timings.fmul##cycle_postfix) * cpu_multi));            \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul##cycle_postfix) : ((x87_concurrency.fmul##cycle_postfix) * cpu_multi));  \
        return 0;                                                                                                                                   \
    }                                                                                                                                               \
    static int sf_core_FSUB##name(uint32_t fetchdat, optype temp)                                                                                   \
    {                                                                                                                                               \
        floatx80           a, result;                                                                                                               \
        struct softfloat_status_t status;                                                                                                           \
        clear_C1();                                                                                                                                 \
        if (IS_TAG_EMPTY(0)) {                                                                                                                      \
            FPU_stack_underflow(fetchdat, 0, 0);                                                                                                    \
            goto next_ins;                                                                                                                          \
        }                                                                                                                                           \
        status = i387cw_to_sf_status(i387_get_control_word());                                                                          \
        a      = FPU_read_regi(0);                                                                                                                  \
        if (!is_nan)                                                                                                                                \
            result = extF80_sub(a, use_var, &status);                                                                                               \
                                                                                                                                                    \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))                                                                           \
            FPU_save_regi(result, 0);                                                                                                               \
                                                                                                                                                    \
next_ins:                                                                                                                                           \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd##cycle_postfix) : ((x87_timings.fadd##cycle_postfix) * cpu_multi));            \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi));  \
        return 0;                                                                                                                                   \
    }                                                                                                                                               \
    static int sf_core_FSUBR##name(uint32_t fetchdat, optype temp)                                                                                  \
    {                                                                                                                                               \
        floatx80           a, result;                                                                                                               \
        struct softfloat_status_t status;                                                                                                           \
        clear_C1();                                                                                                                                 \
        if (IS_TAG_EMPTY(0)) {                                                                                                                      \
            FPU_stack_underflow(fetchdat, 0, 0);                                                                                                    \
            goto next_ins;                                                                                                                          \
        }                                                                                                                                           \
        status = i387cw_to_sf_status(i387_get_control_word());                                                                          \
        a      = FPU_read_regi(0);                                                                                                                  \
        if (!is_nan)                                                                                                                                \
            result = extF80_sub(use_var, a, &status);                                                                                               \
                                                                                                                                                    \
        if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))                                                                           \
            FPU_save_regi(result, 0);                                                                                                               \
                                                                                                                                                    \
next_ins:                                                                                                                                           \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd##cycle_postfix) : ((x87_timings.fadd##cycle_postfix) * cpu_multi));            \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi));  \
        return 0;                                                                                                                                   \
    }

#define sf_FPU(name, optype, a_size, rw)                      \
    static int sf_FADD##name##_a##a_size(uint32_t fetchdat)   \
    {                                                         \
        optype temp;                                          \
        FP_ENTER();                                           \
        FPU_check_pending_exceptions();                       \
        fetch_ea_##a_size(fetchdat);                          \
        SEG_CHECK_READ(cpu_state.ea_seg);                     \
        temp = rw;                                            \
        if (cpu_state.abrt)                                   \
            return 1;                                         \
        return sf_core_FADD##name(fetchdat, temp);            \
    }                                                         \
    static int sf_FDIV##name##_a##a_size(uint32_t fetchdat)   \
    {                                                         \
        optype temp;                                          \
        FP_ENTER();                                           \
        FPU_check_pending_exceptions();                       \
        fetch_ea_##a_size(fetchdat);                          \
        SEG_CHECK_READ(cpu_state.ea_seg);                     \
        temp = rw;                                            \
        if (cpu_state.abrt)                                   \
            return 1;                                         \
        return sf_core_FDIV##name(fetchdat, temp);            \
    }                                                         \
    static int sf_FDIVR##name##_a##a_size(uint32_t fetchdat)  \
    {                                                         \
        optype temp;                                          \
        FP_ENTER();                                           \
        FPU_check_pending_exceptions();                       \
        fetch_ea_##a_size(fetchdat);                          \
        SEG_CHECK_READ(cpu_state.ea_seg);                     \
        temp = rw;                                            \
        if (cpu_state.abrt)                                   \
            return 1;                                         \
        return sf_core_FDIVR##name(fetchdat, temp);           \
    }                                                         \
    static int sf_FMUL##name##_a##a_size(uint32_t fetchdat)   \
    {                                                         \
        optype temp;                                          \
        FP_ENTER();                                           \
        FPU_check_pending_exceptions();                       \
        fetch_ea_##a_size(fetchdat);                          \
        SEG_CHECK_READ(cpu_state.ea_seg);                     \
        temp = rw;                                            \
        if (cpu_state.abrt)                                   \
            return 1;                                         \
        return sf_core_FMUL##name(fetchdat, temp);            \
    }                                                         \
    static int sf_FSUB##name##_a##a_size(uint32_t fetchdat)   \
    {                                                         \
        optype temp;                                          \
        FP_ENTER();                                           \
        FPU_check_pending_exceptions();                       \
        fetch_ea_##a_size(fetchdat);                          \
        SEG_CHECK_READ(cpu_state.ea_seg);                     \
        temp = rw;                                            \
        if (cpu_state.abrt)                                   \
            return 1;                                         \
        return sf_core_FSUB##name(fetchdat, temp);            \
    }                                                         \
    static int sf_FSUBR##name##_a##a_size(uint32_t fetchdat)  \
    {                                                         \
        optype temp;                                          \
        FP_ENTER();                                           \
        FPU_check_pending_exceptions();                       \
        fetch_ea_##a_size(fetchdat);                          \
        SEG_CHECK_READ(cpu_state.ea_seg);                     \
        temp = rw;                                            \
        if (cpu_state.abrt)                                   \
            return 1;                                         \
        return sf_core_FSUBR##name(fetchdat, temp);           \
    }

// clang-format off
sf_FPU_CORES(s, float32, f32_to_extF80(temp, &status), FPU_handle_NaN32_pre(a, temp, &result, &status), _32)
sf_FPU_CORES(d, float64, f64_to_extF80(temp, &status), FPU_handle_NaN64_pre(a, temp, &result, &status), _64)
sf_FPU_CORES(iw, uint16_t, i32_to_extF80((int16_t)temp), 0, _i16)
sf_FPU_CORES(il, uint32_t, i32_to_extF80((int32_t)temp), 0, _i32)

sf_FPU(s, float32, 16, geteal())
#ifndef FPU_8087
sf_FPU(s, float32, 32, geteal())
#endif
sf_FPU(d, float64, 16, geteaq())
#ifndef FPU_8087
sf_FPU(d, float64, 32, geteaq())
#endif

sf_FPU(iw, uint16_t, 16, geteaw())
#ifndef FPU_8087
sf_FPU(iw, uint16_t, 32, geteaw())
#endif
sf_FPU(il, uint32_t, 16, geteal())
#ifndef FPU_8087
sf_FPU(il, uint32_t, 32, geteal())
#endif
// clang-format on

static int
sf_core_FADD_st0_stj(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_add(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))
        FPU_save_regi(result, 0);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FADD_st0_stj(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FADD_st0_stj(fetchdat);
}
static int
sf_core_FADD_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_add(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))
        FPU_save_regi(result, fetchdat & 7);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FADD_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FADD_sti_st0(fetchdat);
}

static int
sf_core_FADDP_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 1);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_add(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
        FPU_pop();
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FADDP_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FADDP_sti_st0(fetchdat);
}

static int
sf_core_FDIV_st0_stj(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_div(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))
        FPU_save_regi(result, 0);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
sf_FDIV_st0_stj(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FDIV_st0_stj(fetchdat);
}

static int
sf_core_FDIV_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_div(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))
        FPU_save_regi(result, fetchdat & 7);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
sf_FDIV_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FDIV_sti_st0(fetchdat);
}
static int
sf_core_FDIVP_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 1);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_div(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
        FPU_pop();
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
sf_FDIVP_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FDIVP_sti_st0(fetchdat);
}

static int
sf_core_FDIVR_st0_stj(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_div(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))
        FPU_save_regi(result, 0);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
sf_FDIVR_st0_stj(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FDIVR_st0_stj(fetchdat);
}
static int
sf_core_FDIVR_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_div(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0))
        FPU_save_regi(result, fetchdat & 7);

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
sf_FDIVR_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FDIVR_sti_st0(fetchdat);
}
static int
sf_core_FDIVRP_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 1);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_div(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
        FPU_pop();
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
sf_FDIVRP_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FDIVRP_sti_st0(fetchdat);
}

static int
sf_core_FMUL_st0_stj(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_mul(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul) : (x87_timings.fmul * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul) : (x87_concurrency.fmul * cpu_multi));
    return 0;
}
static int
sf_FMUL_st0_stj(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FMUL_st0_stj(fetchdat);
}
static int
sf_core_FMUL_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_mul(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul) : (x87_timings.fmul * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul) : (x87_concurrency.fmul * cpu_multi));
    return 0;
}
static int
sf_FMUL_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FMUL_sti_st0(fetchdat);
}
static int
sf_core_FMULP_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 1);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_mul(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
        FPU_pop();
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul) : (x87_timings.fmul * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul) : (x87_concurrency.fmul * cpu_multi));
    return 0;
}
static int
sf_FMULP_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FMULP_sti_st0(fetchdat);
}

static int
sf_core_FSUB_st0_stj(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_sub(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FSUB_st0_stj(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FSUB_st0_stj(fetchdat);
}
static int
sf_core_FSUB_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_sub(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FSUB_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FSUB_sti_st0(fetchdat);
}
static int
sf_core_FSUBP_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 1);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_sub(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
        FPU_pop();
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FSUBP_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FSUBP_sti_st0(fetchdat);
}

static int
sf_core_FSUBR_st0_stj(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(fetchdat & 7);
    b      = FPU_read_regi(0);
    result = extF80_sub(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FSUBR_st0_stj(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FSUBR_st0_stj(fetchdat);
}
static int
sf_core_FSUBR_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_sub(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FSUBR_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FSUBR_sti_st0(fetchdat);
}
static int
sf_core_FSUBRP_sti_st0(uint32_t fetchdat)
{
    floatx80              a;
    floatx80              b;
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0) || IS_TAG_EMPTY(fetchdat & 7)) {
        FPU_stack_underflow(fetchdat, fetchdat & 7, 1);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    a      = FPU_read_regi(0);
    b      = FPU_read_regi(fetchdat & 7);
    result = extF80_sub(a, b, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, fetchdat & 7);
        FPU_pop();
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
sf_FSUBRP_sti_st0(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FSUBRP_sti_st0(fetchdat);
}

static int
sf_core_FSQRT(uint32_t fetchdat)
{
    floatx80              result;
    struct softfloat_status_t status;

    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    result = extF80_sqrt(FPU_read_regi(0), &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fsqrt) : (x87_timings.fsqrt * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fsqrt) : (x87_concurrency.fsqrt * cpu_multi));
    return 0;
}
static int
sf_FSQRT(uint32_t fetchdat)
{
    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    return sf_core_FSQRT(fetchdat);
}

static int
sf_FRNDINT(uint32_t fetchdat)
{
    floatx80              result;
    struct softfloat_status_t status;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    result = extF80_roundToInt_normal(FPU_read_regi(0), &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}

#ifndef FPU_8087
#ifndef OPS_286_386
static int
sf_FRINT2(uint32_t fetchdat)
{
    floatx80              result;
    struct softfloat_status_t status;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    result = extF80_roundToInt(FPU_read_regi(0), softfloat_round_near_maxMag, true, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}

static int
sf_FRINEAR(uint32_t fetchdat)
{
    floatx80              result;
    struct softfloat_status_t status;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    result = extF80_roundToInt(FPU_read_regi(0), softfloat_round_near_even, true, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}
#endif

static int
sf_FRICHOP(uint32_t fetchdat)
{
    floatx80              result;
    struct softfloat_status_t status;

    FP_ENTER();
    FPU_check_pending_exceptions();
    cpu_state.pc++;
    clear_C1();
    if (IS_TAG_EMPTY(0)) {
        FPU_stack_underflow(fetchdat, 0, 0);
        goto next_ins;
    }
    status = i387cw_to_sf_status(i387_get_control_word());
    result = extF80_roundToInt(FPU_read_regi(0), softfloat_round_to_zero, true, &status);

    if (!FPU_exception(fetchdat, status.softfloat_exceptionFlags, 0)) {
        FPU_save_regi(result, 0);
    }

next_ins:
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}
#endif

#ifdef IS_DYNAREC
/* For the recompiler: a memory form takes its operand from sf_jit_operand.
   FADD, FMUL, FSUB and FSUBR do their common case here (sf_fast_arith); the
   rest goes to the core, as in the handler */
#    include "x87_sf_fast.h"

uint64_t sf_jit_operand;

/* One of 4 bytes or less, which the compiled code stored as 4: a host can't
   forward them from that store to a load of all 8, which then waits for it */
static __inline uint32_t
sf_jit_operand_32(void)
{
    uint32_t operand;

    memcpy(&operand, &sf_jit_operand, sizeof(operand));
    return operand;
}

static __inline void
sf_jit_fast_status(int flags)
{
    fpu_state.swd = (fpu_state.swd & ~FPU_SW_C1) | flags;
    x87_ferr_store_clear();
}

#    define sf_JIT_MEM(name, optype, load, opname, op, rev)                                                \
        static int sf_jit_##opname##name(uint32_t fetchdat)                                               \
        {                                                                                                  \
            const optype temp = (sizeof(optype) <= 4) ? (optype) sf_jit_operand_32() : (optype) sf_jit_operand; \
            floatx80     b, result;                                                                        \
            int          flags;                                                                            \
                                                                                                           \
            if (!IS_TAG_EMPTY(0) && load(temp, &b)) {                                                      \
                flags = rev ? sf_fast_arith(op, b, FPU_read_regi(0), i387_get_control_word(), &result)     \
                            : sf_fast_arith(op, FPU_read_regi(0), b, i387_get_control_word(), &result);    \
                if (flags >= 0) {                                                                          \
                    sf_jit_fast_status(flags);                                                             \
                    FPU_save_regi(result, 0);                                                              \
                    return 0;                                                                              \
                }                                                                                          \
            }                                                                                              \
            return sf_core_##opname##name(fetchdat, temp);                                                 \
        }

#    define sf_JIT_REG(name, op, a_st, b_st, dst_st, pop)                                                   \
        static int sf_jit_##name(uint32_t fetchdat)                                                        \
        {                                                                                                  \
            const int i = fetchdat & 7;                                                                    \
            floatx80  result;                                                                              \
            int       flags;                                                                               \
                                                                                                           \
            if (!IS_TAG_EMPTY(0) && !IS_TAG_EMPTY(i)) {                                                    \
                flags = sf_fast_arith(op, FPU_read_regi(a_st), FPU_read_regi(b_st),                        \
                                      i387_get_control_word(), &result);                                   \
                if (flags >= 0) {                                                                          \
                    sf_jit_fast_status(flags);                                                             \
                    FPU_save_regi(result, dst_st);                                                         \
                    if (pop)                                                                               \
                        FPU_pop();                                                                         \
                    return 0;                                                                              \
                }                                                                                          \
            }                                                                                              \
            return sf_core_##name(fetchdat);                                                               \
        }

/* The core alone, for FDIV and FDIVR */
#    define sf_JIT_CORE(name, optype, opname)                                  \
        static int sf_jit_##opname##name(uint32_t fetchdat)                   \
        {                                                                      \
            return sf_core_##opname##name(fetchdat, (sizeof(optype) <= 4) ? (optype) sf_jit_operand_32() : (optype) sf_jit_operand); \
        }

// clang-format off
sf_JIT_MEM(s, float32, sf_fast_load_f32, FADD, SF_FAST_ADD, 0)
sf_JIT_MEM(s, float32, sf_fast_load_f32, FMUL, SF_FAST_MUL, 0)
sf_JIT_MEM(s, float32, sf_fast_load_f32, FSUB, SF_FAST_SUB, 0)
sf_JIT_MEM(s, float32, sf_fast_load_f32, FSUBR, SF_FAST_SUB, 1)
sf_JIT_CORE(s, float32, FDIV)
sf_JIT_CORE(s, float32, FDIVR)
sf_JIT_MEM(d, float64, sf_fast_load_f64, FADD, SF_FAST_ADD, 0)
sf_JIT_MEM(d, float64, sf_fast_load_f64, FMUL, SF_FAST_MUL, 0)
sf_JIT_MEM(d, float64, sf_fast_load_f64, FSUB, SF_FAST_SUB, 0)
sf_JIT_MEM(d, float64, sf_fast_load_f64, FSUBR, SF_FAST_SUB, 1)
sf_JIT_CORE(d, float64, FDIV)
sf_JIT_CORE(d, float64, FDIVR)
sf_JIT_MEM(iw, uint16_t, sf_fast_load_i16, FADD, SF_FAST_ADD, 0)
sf_JIT_MEM(iw, uint16_t, sf_fast_load_i16, FMUL, SF_FAST_MUL, 0)
sf_JIT_MEM(iw, uint16_t, sf_fast_load_i16, FSUB, SF_FAST_SUB, 0)
sf_JIT_MEM(iw, uint16_t, sf_fast_load_i16, FSUBR, SF_FAST_SUB, 1)
sf_JIT_CORE(iw, uint16_t, FDIV)
sf_JIT_CORE(iw, uint16_t, FDIVR)
sf_JIT_MEM(il, uint32_t, sf_fast_load_i32, FADD, SF_FAST_ADD, 0)
sf_JIT_MEM(il, uint32_t, sf_fast_load_i32, FMUL, SF_FAST_MUL, 0)
sf_JIT_MEM(il, uint32_t, sf_fast_load_i32, FSUB, SF_FAST_SUB, 0)
sf_JIT_MEM(il, uint32_t, sf_fast_load_i32, FSUBR, SF_FAST_SUB, 1)
sf_JIT_CORE(il, uint32_t, FDIV)
sf_JIT_CORE(il, uint32_t, FDIVR)

sf_JIT_REG(FADD_st0_stj, SF_FAST_ADD, 0, i, 0, 0)
sf_JIT_REG(FADD_sti_st0, SF_FAST_ADD, i, 0, i, 0)
sf_JIT_REG(FADDP_sti_st0, SF_FAST_ADD, i, 0, i, 1)
sf_JIT_REG(FMUL_st0_stj, SF_FAST_MUL, 0, i, 0, 0)
sf_JIT_REG(FMUL_sti_st0, SF_FAST_MUL, 0, i, i, 0)
sf_JIT_REG(FMULP_sti_st0, SF_FAST_MUL, i, 0, i, 1)
sf_JIT_REG(FSUB_st0_stj, SF_FAST_SUB, 0, i, 0, 0)
sf_JIT_REG(FSUB_sti_st0, SF_FAST_SUB, i, 0, i, 0)
sf_JIT_REG(FSUBP_sti_st0, SF_FAST_SUB, i, 0, i, 1)
sf_JIT_REG(FSUBR_st0_stj, SF_FAST_SUB, i, 0, 0, 0)
sf_JIT_REG(FSUBR_sti_st0, SF_FAST_SUB, 0, i, i, 0)
sf_JIT_REG(FSUBRP_sti_st0, SF_FAST_SUB, 0, i, i, 1)
// clang-format on

/* The loads and stores (x87_ops_sf_load_store.h) */
static const sf_jit_op_t *sf_jit_lookup_ldst(int (*handler)(uint32_t fetchdat));

/* The compiled form of the handler the softfloat table runs for an
   instruction: NULL for one left to the handler */
const sf_jit_op_t *
sf_jit_lookup(int (*handler)(uint32_t fetchdat))
{
    static const struct {
        int (*handler)(uint32_t fetchdat);
        sf_jit_op_t op;
    } ops[] = {
        { sf_FADDs_a16, { sf_jit_FADDs, 4 } },
        { sf_FADDs_a32, { sf_jit_FADDs, 4 } },
        { sf_FMULs_a16, { sf_jit_FMULs, 4 } },
        { sf_FMULs_a32, { sf_jit_FMULs, 4 } },
        { sf_FSUBs_a16, { sf_jit_FSUBs, 4 } },
        { sf_FSUBs_a32, { sf_jit_FSUBs, 4 } },
        { sf_FSUBRs_a16, { sf_jit_FSUBRs, 4 } },
        { sf_FSUBRs_a32, { sf_jit_FSUBRs, 4 } },
        { sf_FDIVs_a16, { sf_jit_FDIVs, 4 } },
        { sf_FDIVs_a32, { sf_jit_FDIVs, 4 } },
        { sf_FDIVRs_a16, { sf_jit_FDIVRs, 4 } },
        { sf_FDIVRs_a32, { sf_jit_FDIVRs, 4 } },
        { sf_FADDd_a16, { sf_jit_FADDd, 8 } },
        { sf_FADDd_a32, { sf_jit_FADDd, 8 } },
        { sf_FMULd_a16, { sf_jit_FMULd, 8 } },
        { sf_FMULd_a32, { sf_jit_FMULd, 8 } },
        { sf_FSUBd_a16, { sf_jit_FSUBd, 8 } },
        { sf_FSUBd_a32, { sf_jit_FSUBd, 8 } },
        { sf_FSUBRd_a16, { sf_jit_FSUBRd, 8 } },
        { sf_FSUBRd_a32, { sf_jit_FSUBRd, 8 } },
        { sf_FDIVd_a16, { sf_jit_FDIVd, 8 } },
        { sf_FDIVd_a32, { sf_jit_FDIVd, 8 } },
        { sf_FDIVRd_a16, { sf_jit_FDIVRd, 8 } },
        { sf_FDIVRd_a32, { sf_jit_FDIVRd, 8 } },
        { sf_FADDiw_a16, { sf_jit_FADDiw, 2 } },
        { sf_FADDiw_a32, { sf_jit_FADDiw, 2 } },
        { sf_FMULiw_a16, { sf_jit_FMULiw, 2 } },
        { sf_FMULiw_a32, { sf_jit_FMULiw, 2 } },
        { sf_FSUBiw_a16, { sf_jit_FSUBiw, 2 } },
        { sf_FSUBiw_a32, { sf_jit_FSUBiw, 2 } },
        { sf_FSUBRiw_a16, { sf_jit_FSUBRiw, 2 } },
        { sf_FSUBRiw_a32, { sf_jit_FSUBRiw, 2 } },
        { sf_FDIViw_a16, { sf_jit_FDIViw, 2 } },
        { sf_FDIViw_a32, { sf_jit_FDIViw, 2 } },
        { sf_FDIVRiw_a16, { sf_jit_FDIVRiw, 2 } },
        { sf_FDIVRiw_a32, { sf_jit_FDIVRiw, 2 } },
        { sf_FADDil_a16, { sf_jit_FADDil, 4 } },
        { sf_FADDil_a32, { sf_jit_FADDil, 4 } },
        { sf_FMULil_a16, { sf_jit_FMULil, 4 } },
        { sf_FMULil_a32, { sf_jit_FMULil, 4 } },
        { sf_FSUBil_a16, { sf_jit_FSUBil, 4 } },
        { sf_FSUBil_a32, { sf_jit_FSUBil, 4 } },
        { sf_FSUBRil_a16, { sf_jit_FSUBRil, 4 } },
        { sf_FSUBRil_a32, { sf_jit_FSUBRil, 4 } },
        { sf_FDIVil_a16, { sf_jit_FDIVil, 4 } },
        { sf_FDIVil_a32, { sf_jit_FDIVil, 4 } },
        { sf_FDIVRil_a16, { sf_jit_FDIVRil, 4 } },
        { sf_FDIVRil_a32, { sf_jit_FDIVRil, 4 } },
        { sf_FADD_st0_stj, { sf_jit_FADD_st0_stj, 0 } },
        { sf_FADD_sti_st0, { sf_jit_FADD_sti_st0, 0 } },
        { sf_FMUL_st0_stj, { sf_jit_FMUL_st0_stj, 0 } },
        { sf_FMUL_sti_st0, { sf_jit_FMUL_sti_st0, 0 } },
        { sf_FSUB_st0_stj, { sf_jit_FSUB_st0_stj, 0 } },
        { sf_FSUB_sti_st0, { sf_jit_FSUB_sti_st0, 0 } },
        { sf_FSUBR_st0_stj, { sf_jit_FSUBR_st0_stj, 0 } },
        { sf_FSUBR_sti_st0, { sf_jit_FSUBR_sti_st0, 0 } },
        { sf_FDIV_st0_stj, { sf_core_FDIV_st0_stj, 0 } },
        { sf_FDIV_sti_st0, { sf_core_FDIV_sti_st0, 0 } },
        { sf_FDIVR_st0_stj, { sf_core_FDIVR_st0_stj, 0 } },
        { sf_FDIVR_sti_st0, { sf_core_FDIVR_sti_st0, 0 } },
        { sf_FADDP_sti_st0, { sf_jit_FADDP_sti_st0, 0 } },
        { sf_FMULP_sti_st0, { sf_jit_FMULP_sti_st0, 0 } },
        { sf_FSUBP_sti_st0, { sf_jit_FSUBP_sti_st0, 0 } },
        { sf_FSUBRP_sti_st0, { sf_jit_FSUBRP_sti_st0, 0 } },
        { sf_FDIVP_sti_st0, { sf_core_FDIVP_sti_st0, 0 } },
        { sf_FDIVRP_sti_st0, { sf_core_FDIVRP_sti_st0, 0 } },
        { sf_FSQRT, { sf_core_FSQRT, 0 } },
    };

    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
        if (ops[i].handler == handler)
            return &ops[i].op;
    }
    return sf_jit_lookup_ldst(handler);
}
#endif
