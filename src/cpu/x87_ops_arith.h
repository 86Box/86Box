/* The register FDIV forms with an extended-denormal operand, as
   x87_dyn_fdiv: an empty one is x87_legacy_divide's stack fault */
#define X87_FDIV_DENORMAL(i) (X87_ST_DENORMAL2(0, i) && !X87_ST_EMPTY2(0, i))

#ifdef FPU_8087
#define x87_div_register(dst, a, b) x87_div(dst, a, b)
#else
#define x87_div_register(dst, a, b) \
    do { \
        if (x87_legacy_divide(&(dst), (a), (b), \
            X87_ST_EMPTY(0) || X87_ST_EMPTY(fetchdat & 7))) \
            return 0; \
    } while (0)
#endif

#ifdef X87_INLINE_ASM
static inline double float_add(double src, double val, int round)
{
    int rounding_mode_orig;

    __m128d xmm_src = _mm_load_sd(&src);
    __m128d xmm_dst = _mm_load_sd(&val);
    __m128d xmm_res;

    rounding_mode_orig = _MM_GET_ROUNDING_MODE();
    if (round == 0) _MM_SET_ROUNDING_MODE(_MM_ROUND_NEAREST);
    if (round == 1) _MM_SET_ROUNDING_MODE(_MM_ROUND_DOWN);
    if (round == 2) _MM_SET_ROUNDING_MODE(_MM_ROUND_UP);
    if (round == 3) _MM_SET_ROUNDING_MODE(_MM_ROUND_TOWARD_ZERO);

    xmm_res = _mm_add_sd(xmm_src, xmm_dst);

    _MM_SET_ROUNDING_MODE(rounding_mode_orig);

    return _mm_cvtsd_f64(xmm_res);
}

/* With two NaN operands, ADDSD/MULSD return the first one. A C operator or
   an intrinsic lets the compiler swap the operands, so pin the order here. */
static inline double x87_add_sd(double a, double b)
{
    __asm__("addsd %1, %0" : "+x"(a) : "xm"(b));
    return a;
}

static inline double x87_mul_sd(double a, double b)
{
    __asm__("mulsd %1, %0" : "+x"(a) : "xm"(b));
    return a;
}

#define DO_FADD(use_var)                                               \
    do                                                                 \
    {                                                                  \
        ST(0) = X87_INDEF2(float_add(ST(0), use_var, (cpu_state.npxc >> 10) & 3), ST(0), use_var); \
    }                                                                  \
    while (0)

#define DO_FMUL(use_var) ST(0) = X87_INDEF2(x87_mul_sd(ST(0), use_var), ST(0), use_var)

#else
static inline double x87_add_sd(double a, double b)
{
    return a + b;
}

static inline double x87_mul_sd(double a, double b)
{
    return a * b;
}

#define DO_FADD(use_var)                                               \
    do                                                                 \
    {                                                                  \
        if ((cpu_state.npxc >> 10) & 3)                                \
            fesetround(rounding_modes[(cpu_state.npxc >> 10) & 3]);    \
        ST(0) = X87_INDEF2(ST(0) + use_var, ST(0), use_var);           \
        if ((cpu_state.npxc >> 10) & 3)                                \
            fesetround(FE_TONEAREST);                                  \
    }                                                                  \
    while (0)

#define DO_FMUL(use_var) ST(0) = X87_INDEF2(ST(0) * use_var, ST(0), use_var)
#endif

#define opFPU(name, optype, a_size, load_var, get, use_var, cycle_postfix)                                                                         \
    static int opFADD##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                 \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FADD##name##_a##a_size);                                                                   \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fadd##cycle_postfix);                                                                           \
        DO_FADD(use_var); FP_ROUND_PC(ST(0));                                                                                                                          \
        FP_TAG_VALID;                                                                                                                              \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd##cycle_postfix) : ((x87_timings.fadd##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }                                                                                                                                              \
    static int opFCOM##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                 \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FCOM##name##_a##a_size);                                                                   \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY(0), 0, fcom##cycle_postfix);                                                                      \
        cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);                                                                                    \
        cpu_state.npxs |= x87_compare(ST(0), (double) use_var);                                                                                    \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom##cycle_postfix) : ((x87_timings.fcom##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom##cycle_postfix) : ((x87_concurrency.fcom##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }                                                                                                                                              \
    static int opFCOMP##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FCOMP##name##_a##a_size);                                                                  \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY(0), 1, fcom##cycle_postfix);                                                                      \
        cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);                                                                                    \
        cpu_state.npxs |= x87_compare(ST(0), (double) use_var);                                                                                    \
        x87_pop();                                                                                                                                 \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom##cycle_postfix) : ((x87_timings.fcom##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom##cycle_postfix) : ((x87_concurrency.fcom##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }                                                                                                                                              \
    static int opFDIV##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                 \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FDIV##name##_a##a_size);                                                                   \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        x87_div_memory(ST(0), ST(0), use_var, use_var); FP_ROUND_PC(ST(0)); \
        FP_TAG_VALID;                                                                                                                              \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv##cycle_postfix) : ((x87_timings.fdiv##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }                                                                                                                                              \
    static int opFDIVR##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FDIVR##name##_a##a_size);                                                                  \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        x87_div_memory(ST(0), use_var, ST(0), use_var); FP_ROUND_PC(ST(0)); \
        FP_TAG_VALID;                                                                                                                              \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv##cycle_postfix) : ((x87_timings.fdiv##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv##cycle_postfix) : ((x87_concurrency.fdiv##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }                                                                                                                                              \
    static int opFMUL##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                 \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FMUL##name##_a##a_size);                                                                   \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fmul##cycle_postfix);                                                                           \
        DO_FMUL(use_var); FP_ROUND_PC(ST(0));                                                                                                                          \
        FP_TAG_VALID;                                                                                                                              \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul##cycle_postfix) : ((x87_timings.fmul##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul##cycle_postfix) : ((x87_concurrency.fmul##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }                                                                                                                                              \
    static int opFSUB##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                 \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FSUB##name##_a##a_size);                                                                   \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fadd##cycle_postfix);                                                                           \
        ST(0) = X87_INDEF2(ST(0) - use_var, ST(0), use_var); FP_ROUND_PC(ST(0));                                                                                                                          \
        FP_TAG_VALID;                                                                                                                              \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd##cycle_postfix) : ((x87_timings.fadd##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }                                                                                                                                              \
    static int opFSUBR##name##_a##a_size(UNUSED(uint32_t fetchdat))                                                                                        \
    {                                                                                                                                              \
        optype t;                                                                                                                                  \
        X87_CHECK_DENORMAL_ENTRY(X87_ST_DENORMAL(0), sf_FSUBR##name##_a##a_size);                                                                  \
        FP_ENTER();                                                                                                                                \
        fetch_ea_##a_size(fetchdat);                                                                                                               \
        SEG_CHECK_READ(cpu_state.ea_seg);                                                                                                          \
        load_var = get();                                                                                                                          \
        if (cpu_state.abrt)                                                                                                                        \
            return 1;                                                                                                                              \
        X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fadd##cycle_postfix);                                                                           \
        ST(0) = X87_INDEF2(use_var - ST(0), use_var, ST(0)); FP_ROUND_PC(ST(0));                                                                                                                   \
        FP_TAG_VALID;                                                                                                                              \
        CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd##cycle_postfix) : ((x87_timings.fadd##cycle_postfix) * cpu_multi));           \
        CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd##cycle_postfix) : ((x87_concurrency.fadd##cycle_postfix) * cpu_multi)); \
        return 0;                                                                                                                                  \
    }

// clang-format off
opFPU(s, x87_ts, 16, t.i, geteal, t.s, _32)
#ifndef FPU_8087
opFPU(s, x87_ts, 32, t.i, geteal, t.s, _32)
#endif
opFPU(d, x87_td, 16, t.i, geteaq, t.d, _64)
#ifndef FPU_8087
opFPU(d, x87_td, 32, t.i, geteaq, t.d, _64)
#endif

opFPU(iw, uint16_t, 16, t, geteaw, (double) (int16_t) t, _i16)
#ifndef FPU_8087
opFPU(iw, uint16_t, 32, t, geteaw, (double) (int16_t) t, _i16)
#endif
opFPU(il, uint32_t, 16, t, geteal, (double) (int32_t) t, _i32)
#ifndef FPU_8087
opFPU(il, uint32_t, 32, t, geteal, (double) (int32_t) t, _i32)
#endif
// clang-format on

static int opFADD(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), 0, 0, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FADD_st0_stj);
    ST(0) = X87_INDEF2(x87_add_sd(ST(0), ST(fetchdat & 7)), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
opFADDr(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 0, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FADD_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(x87_add_sd(ST(fetchdat & 7), ST(0)), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
opFADDP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 1, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FADDP_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(x87_add_sd(ST(fetchdat & 7), ST(0)), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}

/* FCOMI/FUCOMI: ZF, PF and CF are C3, C2 and C0 of the compare (the caller
   clears them), and OF, SF and AF are cleared (SDM vol. 2, FCOMI) */
static inline void
x87_eflags_from_compare(uint32_t c)
{
    cpu_state.flags &= ~(V_FLAG | N_FLAG | A_FLAG);
    if (c & FPU_SW_C3)
        cpu_state.flags |= Z_FLAG;
    if (c & FPU_SW_C2)
        cpu_state.flags |= P_FLAG;
    if (c & FPU_SW_C0)
        cpu_state.flags |= C_FLAG;
}

static int
opFCOM(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY2(0, fetchdat & 7), 0, fcom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FCOM_sti);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    cpu_state.npxs |= x87_compare(ST(0), ST(fetchdat & 7)); /* unordered: 111 */
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom) : (x87_timings.fcom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom) : (x87_concurrency.fcom * cpu_multi));
    return 0;
}

static int
opFCOMP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY2(0, fetchdat & 7), 1, fcom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FCOMP_sti);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    cpu_state.npxs |= x87_compare(ST(0), ST(fetchdat & 7));
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom) : (x87_timings.fcom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom) : (x87_concurrency.fcom * cpu_multi));
    return 0;
}

static int
opFCOMPP(UNUSED(uint32_t fetchdat))
{
    uint64_t *p, *q;
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY2(0, 1), 2, fcom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FCOMPP);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    p = (uint64_t *) &ST(0);
    q = (uint64_t *) &ST(1);
    if ((*p == ((uint64_t) 1 << 63) && *q == 0) && (fpu_type >= FPU_287XL))
        cpu_state.npxs |= FPU_SW_C0; /*Nasty hack to fix 80387 detection*/
    else
        cpu_state.npxs |= x87_compare(ST(0), ST(1));

    x87_pop();
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom) : (x87_timings.fcom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom) : (x87_concurrency.fcom * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
opFUCOMPP(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY2(0, 1), 2, fucom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FUCOMPP);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    cpu_state.npxs |= x87_ucompare(ST(0), ST(1));
    x87_pop();
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fucom) : (x87_timings.fucom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fucom) : (x87_concurrency.fucom * cpu_multi));
    return 0;
}

#    ifndef OPS_286_386
static int
opFCOMI(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    flags_rebuild();
    X87_CHECK_UNDERFLOW_COMI(X87_ST_EMPTY2(0, fetchdat & 7), 0, fcom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FCOMI_st0_stj);
    cpu_state.flags &= ~(Z_FLAG | P_FLAG | C_FLAG);
    x87_eflags_from_compare(x87_compare(ST(0), ST(fetchdat & 7)));
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom) : (x87_timings.fcom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom) : (x87_concurrency.fcom * cpu_multi));
    return 0;
}
static int
opFCOMIP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    flags_rebuild();
    X87_CHECK_UNDERFLOW_COMI(X87_ST_EMPTY2(0, fetchdat & 7), 1, fcom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FCOMIP_st0_stj);
    cpu_state.flags &= ~(Z_FLAG | P_FLAG | C_FLAG);
    x87_eflags_from_compare(x87_compare(ST(0), ST(fetchdat & 7)));
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fcom) : (x87_timings.fcom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fcom) : (x87_concurrency.fcom * cpu_multi));
    return 0;
}
#    endif
#endif

static int
opFDIV(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_FDIV_DENORMAL(fetchdat & 7), sf_FDIV_st0_stj);
    x87_div_register(ST(0), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
opFDIVr(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_FDIV_DENORMAL(fetchdat & 7), sf_FDIV_sti_st0);
    x87_div_register(ST(fetchdat & 7), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
opFDIVP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_FDIV_DENORMAL(fetchdat & 7), sf_FDIVP_sti_st0);
    x87_div_register(ST(fetchdat & 7), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}

static int
opFDIVR(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_FDIV_DENORMAL(fetchdat & 7), sf_FDIVR_st0_stj);
    x87_div_register(ST(0), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
opFDIVRr(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_FDIV_DENORMAL(fetchdat & 7), sf_FDIVR_sti_st0);
    x87_div_register(ST(fetchdat & 7), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}
static int
opFDIVRP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_FDIV_DENORMAL(fetchdat & 7), sf_FDIVRP_sti_st0);
    x87_div_register(ST(fetchdat & 7), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fdiv) : (x87_timings.fdiv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fdiv) : (x87_concurrency.fdiv * cpu_multi));
    return 0;
}

static int
opFMUL(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), 0, 0, fmul);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FMUL_st0_stj);
    ST(0) = X87_INDEF2(x87_mul_sd(ST(0), ST(fetchdat & 7)), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul) : (x87_timings.fmul * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul) : (x87_concurrency.fmul * cpu_multi));
    return 0;
}
static int
opFMULr(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 0, fmul);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FMUL_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(x87_mul_sd(ST(0), ST(fetchdat & 7)), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul) : (x87_timings.fmul * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul) : (x87_concurrency.fmul * cpu_multi));
    return 0;
}
static int
opFMULP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 1, fmul);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FMULP_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(x87_mul_sd(ST(0), ST(fetchdat & 7)), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fmul) : (x87_timings.fmul * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fmul) : (x87_concurrency.fmul * cpu_multi));
    return 0;
}

static int
opFSUB(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), 0, 0, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FSUB_st0_stj);
    ST(0) = X87_INDEF2(ST(0) - ST(fetchdat & 7), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
opFSUBr(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 0, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FSUB_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(ST(fetchdat & 7) - ST(0), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
opFSUBP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 1, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FSUBP_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(ST(fetchdat & 7) - ST(0), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}

static int
opFSUBR(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), 0, 0, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FSUBR_st0_stj);
    ST(0) = X87_INDEF2(ST(fetchdat & 7) - ST(0), ST(fetchdat & 7), ST(0)); FP_ROUND_PC(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
opFSUBRr(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 0, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FSUBR_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(ST(0) - ST(fetchdat & 7), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}
static int
opFSUBRP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, fetchdat & 7), fetchdat & 7, 1, fadd);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FSUBRP_sti_st0);
    ST(fetchdat & 7) = X87_INDEF2(ST(0) - ST(fetchdat & 7), ST(0), ST(fetchdat & 7)); FP_ROUND_PC(ST(fetchdat & 7));
    FP_TAG_VALID_F;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fadd) : (x87_timings.fadd * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fadd) : (x87_concurrency.fadd * cpu_multi));
    return 0;
}

#ifndef FPU_8087
static int
opFUCOM(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY2(0, fetchdat & 7), 0, fucom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FUCOM_sti);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    cpu_state.npxs |= x87_ucompare(ST(0), ST(fetchdat & 7));
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fucom) : (x87_timings.fucom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fucom) : (x87_concurrency.fucom * cpu_multi));
    return 0;
}

static int
opFUCOMP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW_COMPARE(X87_ST_EMPTY2(0, fetchdat & 7), 1, fucom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FUCOMP_sti);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    cpu_state.npxs |= x87_ucompare(ST(0), ST(fetchdat & 7));
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fucom) : (x87_timings.fucom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fucom) : (x87_concurrency.fucom * cpu_multi));
    return 0;
}

#ifndef OPS_286_386
static int
opFUCOMI(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    flags_rebuild();
    X87_CHECK_UNDERFLOW_COMI(X87_ST_EMPTY2(0, fetchdat & 7), 0, fucom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FUCOMI_st0_stj);
    cpu_state.flags &= ~(Z_FLAG | P_FLAG | C_FLAG);
    x87_eflags_from_compare(x87_ucompare(ST(0), ST(fetchdat & 7)));
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fucom) : (x87_timings.fucom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fucom) : (x87_concurrency.fucom * cpu_multi));
    return 0;
}
static int
opFUCOMIP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    flags_rebuild();
    X87_CHECK_UNDERFLOW_COMI(X87_ST_EMPTY2(0, fetchdat & 7), 1, fucom);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, fetchdat & 7), sf_FUCOMIP_st0_stj);
    cpu_state.flags &= ~(Z_FLAG | P_FLAG | C_FLAG);
    x87_eflags_from_compare(x87_ucompare(ST(0), ST(fetchdat & 7)));
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fucom) : (x87_timings.fucom * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fucom) : (x87_concurrency.fucom * cpu_multi));
    return 0;
}
#    endif
#endif
