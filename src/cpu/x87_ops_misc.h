#ifdef FPU_8087
static int
opFI(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    if (fpu_type != FPU_80187) {
        cpu_state.npxc &= ~0x80;
        if (fetchdat == 0xe1)
            cpu_state.npxc |= 0x80;
    }
#ifdef FPU_NEC
    do_cycles(3);
#else
    wait_cycs(3, 0);
#endif
    return 0;
}
#else
static int
opFSTSW_AX(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    /* The status word's TOP field is the stack's: npxs alone can hold a
       stale one (after FRSTOR, FLDENV and every push or pop since). */
    AX = (cpu_state.npxs & 0xC7FF) | ((cpu_state.TOP & 7) << 11);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fstcw_sw) : (x87_timings.fstcw_sw * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fstcw_sw) : (x87_concurrency.fstcw_sw * cpu_multi));
    return 0;
}
#endif

static int
opFNOP(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fnop) : (x87_timings.fnop * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fnop) : (x87_concurrency.fnop * cpu_multi));
    return 0;
}

static int
opFXTRACT(UNUSED(uint32_t fetchdat))
{
    x87_conv_t test;
    int64_t    exp80;
    int64_t    exp80final;
    double     mant;

    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_STACK_PUSH(fxtract);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FXTRACT);
    test.eind.d = ST(0);
    exp80       = test.eind.ll & 0x7ff0000000000000LL;
    exp80final  = (exp80 >> 52) - BIAS64;
    mant        = test.eind.d / exp_pow_table[exp80 >> 52];
    ST(0)       = (double) exp80final;
    FP_TAG_VALID;
    x87_push(mant);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fxtract) : (x87_timings.fxtract * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fxtract) : (x87_concurrency.fxtract * cpu_multi));
    return 0;
}

static int
opFCLEX(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.npxs &= 0xff00;
    x87_ferr_clear();
#ifdef FPU_8087
    /* The 8087's error output drops with the exception it reported. */
    fpu_int_set(0);
#endif
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fnop) : (x87_timings.fnop * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fnop) : (x87_concurrency.fnop * cpu_multi));
    return 0;
}

static int
opFINIT(UNUSED(uint32_t fetchdat))
{
    uint64_t *p;
    FP_ENTER();
    cpu_state.pc++;
    x87_set_control_word(x87_initial_control_word());
#ifdef FPU_8087
    cpu_state.npxs &= 0x4700;
#else
    cpu_state.npxs = 0;
    x87_ferr_clear();
#endif
    p              = (uint64_t *) cpu_state.tag;
    /* Every tag empty, the registers "Not changed" (80387 PRM 1987, Table
       6-1, p. 6-6): TAG_DENORMAL stays in each byte */
    *p &= 0x0202020202020202ULL;
    cpu_state.TOP   = 0;
    cpu_state.ismmx = 0;
    x87_clear_pointers();
    new_ne          = 0;
    if (is286)
        picintc(1 << fpu_irq);
    else
        fpu_int_set(0);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.finit) : (x87_timings.finit * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.finit) : (x87_concurrency.finit * cpu_multi));
    CPU_BLOCK_END();
    return 0;
}

static int
opFFREE(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    /* "the content of the register is unaffected" (80387 PRM 1987, 4.8.13,
       p. 4-28): an extended denormal keeps TAG_DENORMAL */
    cpu_state.tag[(cpu_state.TOP + fetchdat) & 7] &= TAG_DENORMAL;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.ffree) : (x87_timings.ffree * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.ffree) : (x87_concurrency.ffree * cpu_multi));
    return 0;
}

static int
opFFREEP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
    /* As FFREE */
    cpu_state.tag[(cpu_state.TOP + fetchdat) & 7] &= TAG_DENORMAL;
    if (cpu_state.abrt)
        return 1;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.ffree) : (x87_timings.ffree * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.ffree) : (x87_concurrency.ffree * cpu_multi));
    return 0;
}

static int
opFST(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
#ifndef FPU_8087
    if (X87_ST_EMPTY(0)) {
        cpu_state.npxs = (cpu_state.npxs & ~FPU_SW_C1) | 0x41;
        if (!(cpu_state.npxc & 1)) {
            x87_raise_es(FPU_SW_Invalid);
            return 0;
        }
        x87_td indefinite = { .i = UINT64_C(0xfff8000000000000) };
        ST(fetchdat & 7) = indefinite.d;
        cpu_state.tag[(cpu_state.TOP + fetchdat) & 7] = TAG_VALID;
    } else
#endif
    {
    ST(fetchdat & 7)                              = ST(0);
    cpu_state.tag[(cpu_state.TOP + fetchdat) & 7] = cpu_state.tag[cpu_state.TOP & 7];
    cpu_state.MM[(cpu_state.TOP + fetchdat) & 7].q = cpu_state.MM[cpu_state.TOP & 7].q;
    /* C1 clear: no rounding to report (SDM 1999, FST) */
    cpu_state.npxs &= ~FPU_SW_C1;
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst) : (x87_timings.fst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst) : (x87_concurrency.fst * cpu_multi));
    return 0;
}

static int
opFSTP(uint32_t fetchdat)
{
    FP_ENTER();
    cpu_state.pc++;
#ifndef FPU_8087
    if (X87_ST_EMPTY(0)) {
        cpu_state.npxs = (cpu_state.npxs & ~FPU_SW_C1) | 0x41;
        if (!(cpu_state.npxc & 1)) {
            x87_raise_es(FPU_SW_Invalid);
            return 0;
        }
        x87_td indefinite = { .i = UINT64_C(0xfff8000000000000) };
        ST(fetchdat & 7) = indefinite.d;
        cpu_state.tag[(cpu_state.TOP + fetchdat) & 7] = TAG_VALID;
    } else
#endif
    {
    ST(fetchdat & 7)                              = ST(0);
    cpu_state.tag[(cpu_state.TOP + fetchdat) & 7] = cpu_state.tag[cpu_state.TOP & 7];
    cpu_state.MM[(cpu_state.TOP + fetchdat) & 7].q = cpu_state.MM[cpu_state.TOP & 7].q;
    /* C1 clear: no rounding to report (SDM 1999, FST) */
    cpu_state.npxs &= ~FPU_SW_C1;
    }
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fst) : (x87_timings.fst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fst) : (x87_concurrency.fst * cpu_multi));
    return 0;
}

/* FLDENV/FRSTOR: FIP/FCS/FOP/FDP/FDS from the environment image at the
   current eaaddr, in the layout mode selects (real/V86 or protected,
   16- or 32-bit) */
static void
x87_load_env_pointers(int mode)
{
    uint32_t a = cpu_state.eaaddr;
    uint32_t t;

    cpu_state.fpu_cs = 0;
    cpu_state.fpu_ds = 0;
    switch (mode) {
        case 0x000: /*16-bit real mode: linear pointers*/
            t                = readmemw(easeg, a + 0x08);
            cpu_state.fpu_op = t & 0x07ff;
            cpu_state.fpu_pc = readmemw(easeg, a + 0x06) | ((t & 0xf000) << 4);
            cpu_state.fpu_CS = 0;
            cpu_state.fpu_ea = readmemw(easeg, a + 0x0a) | ((readmemw(easeg, a + 0x0c) & 0xf000) << 4);
            cpu_state.fpu_DS = 0;
            break;
        case 0x001: /*16-bit protected mode: no opcode*/
            cpu_state.fpu_op = 0;
            cpu_state.fpu_pc = readmemw(easeg, a + 0x06);
            cpu_state.fpu_CS = readmemw(easeg, a + 0x08);
            cpu_state.fpu_ea = readmemw(easeg, a + 0x0a);
            cpu_state.fpu_DS = readmemw(easeg, a + 0x0c);
            break;
        case 0x100: /*32-bit real mode: linear pointers*/
            t                = readmeml(easeg, a + 0x10);
            cpu_state.fpu_op = t & 0x07ff;
            cpu_state.fpu_pc = (readmeml(easeg, a + 0x0c) & 0xffff) | ((t & 0x0ffff000) << 4);
            cpu_state.fpu_CS = 0;
            cpu_state.fpu_ea = (readmeml(easeg, a + 0x14) & 0xffff) | ((readmeml(easeg, a + 0x18) & 0x0ffff000) << 4);
            cpu_state.fpu_DS = 0;
            break;
        default: /*32-bit protected mode*/
            t                = readmeml(easeg, a + 0x10);
            cpu_state.fpu_op = (t >> 16) & 0x07ff;
            cpu_state.fpu_pc = readmeml(easeg, a + 0x0c);
            cpu_state.fpu_CS = t & 0xffff;
            cpu_state.fpu_ea = readmeml(easeg, a + 0x14);
            cpu_state.fpu_DS = readmeml(easeg, a + 0x18) & 0xffff;
            break;
    }
}

static int
FSTOR(void)
{
    uint64_t *p;
    FP_ENTER();
#ifndef FPU_8087
    const int was_es = cpu_state.npxs & FPU_SW_Summary;
#endif
    /* V86 mode stores the real-mode (linear pointer) layout */
    x87_load_env_pointers(((cr0 & 1) && !(cpu_state.eflags & VM_FLAG)) | (cpu_state.op32 & 0x100));
    switch (((cr0 & 1) && !(cpu_state.eflags & VM_FLAG)) | (cpu_state.op32 & 0x100)) {
        case 0x000: /*16-bit real mode*/
        case 0x001: /*16-bit protected mode*/
            x87_set_control_word(readmemw(easeg, cpu_state.eaaddr));
            cpu_state.npxs = readmemw(easeg, cpu_state.eaaddr + 2);
            x87_settag(readmemw(easeg, cpu_state.eaaddr + 4));
            cpu_state.TOP = (cpu_state.npxs >> 11) & 7;
            cpu_state.eaaddr += 14;
            break;
        case 0x100: /*32-bit real mode*/
        case 0x101: /*32-bit protected mode*/
            x87_set_control_word(readmemw(easeg, cpu_state.eaaddr));
            cpu_state.npxs = readmemw(easeg, cpu_state.eaaddr + 4);
            x87_settag(readmemw(easeg, cpu_state.eaaddr + 8));
            cpu_state.TOP = (cpu_state.npxs >> 11) & 7;
            cpu_state.eaaddr += 28;
            break;
    }
#ifndef FPU_8087
    if (!cpu_state.abrt)
        x87_legacy_status_es(was_es, x87_op);
#endif
    x87_ld_frstor(0);
    cpu_state.eaaddr += 10;
    x87_ld_frstor(1);
    cpu_state.eaaddr += 10;
    x87_ld_frstor(2);
    cpu_state.eaaddr += 10;
    x87_ld_frstor(3);
    cpu_state.eaaddr += 10;
    x87_ld_frstor(4);
    cpu_state.eaaddr += 10;
    x87_ld_frstor(5);
    cpu_state.eaaddr += 10;
    x87_ld_frstor(6);
    cpu_state.eaaddr += 10;
    x87_ld_frstor(7);

    cpu_state.ismmx = 0;
    /*Horrible hack, but as PCem doesn't keep the FPU stack in 80-bit precision at all times
      something like this is needed*/
    p = (uint64_t *) cpu_state.tag;
    if (cpu_state.MM_w4[0] == 0xffff && cpu_state.MM_w4[1] == 0xffff && cpu_state.MM_w4[2] == 0xffff && cpu_state.MM_w4[3] == 0xffff && cpu_state.MM_w4[4] == 0xffff && cpu_state.MM_w4[5] == 0xffff && cpu_state.MM_w4[6] == 0xffff && cpu_state.MM_w4[7] == 0xffff && !cpu_state.TOP && (*p == 0x0101010101010101ULL))
        cpu_state.ismmx = 1;

    /* The new recompiler compiles a block against the TOP it had on entry,
       either fixed or as an offset it computes once. TOP loaded here can
       differ from that, so the block ends: the next instruction then
       starts one dispatched with the TOP it sees. */
    CPU_BLOCK_END();

    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frstor) : (x87_timings.frstor * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frstor) : (x87_concurrency.frstor * cpu_multi));
    return cpu_state.abrt;
}
static int
opFSTOR_a16(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA((cpu_state.op32 & 0x100) ? 108 : 94);
    PROBE_READ_EA((cpu_state.op32 & 0x100) ? 108 : 94);
    const int misaligned = x87_state_xfer_begin();
    FSTOR();
    x87_state_xfer_end(misaligned);
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
opFSTOR_a32(uint32_t fetchdat)
{
    FP_ENTER();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA((cpu_state.op32 & 0x100) ? 108 : 94);
    PROBE_READ_EA((cpu_state.op32 & 0x100) ? 108 : 94);
    const int misaligned = x87_state_xfer_begin();
    FSTOR();
    x87_state_xfer_end(misaligned);
    return cpu_state.abrt;
}
#endif

static int
FSAVE(void)
{
    uint64_t *p;

    FP_ENTER();
    cpu_state.npxs = (cpu_state.npxs & ~(7 << 11)) | ((cpu_state.TOP & 7) << 11);

    /* V86 mode stores the real-mode (linear pointer) layout */
    switch (((cr0 & 1) && !(cpu_state.eflags & VM_FLAG)) | (cpu_state.op32 & 0x100)) {
        case 0x000: {
            /*16-bit real mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 2, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 4, x87_gettag());
            const uint32_t linear_pc = cpu_state.fpu_cs + cpu_state.fpu_pc;
            writememw(easeg, cpu_state.eaaddr + 6, linear_pc & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 8, (((linear_pc >> 16) & 0x0f) << 12) | cpu_state.fpu_op);
            const uint32_t linear_ea = cpu_state.fpu_ds + cpu_state.fpu_ea;
            writememw(easeg, cpu_state.eaaddr + 10, linear_ea & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 12, ((linear_ea >> 16) & 0x0f) << 12);
            cpu_state.eaaddr += 14;
            if (cpu_state.ismmx) {
                x87_stmmx(cpu_state.MM[0]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[1]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[2]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[3]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[4]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[5]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[6]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[7]);
            } else {
                x87_st_fsave(0);
                cpu_state.eaaddr += 10;
                x87_st_fsave(1);
                cpu_state.eaaddr += 10;
                x87_st_fsave(2);
                cpu_state.eaaddr += 10;
                x87_st_fsave(3);
                cpu_state.eaaddr += 10;
                x87_st_fsave(4);
                cpu_state.eaaddr += 10;
                x87_st_fsave(5);
                cpu_state.eaaddr += 10;
                x87_st_fsave(6);
                cpu_state.eaaddr += 10;
                x87_st_fsave(7);
            }
            break;
        } case 0x001: /*16-bit protected mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 2, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 4, x87_gettag());
            writememw(easeg, cpu_state.eaaddr + 6, cpu_state.fpu_pc & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 8, cpu_state.fpu_CS);
            writememw(easeg, cpu_state.eaaddr + 10, cpu_state.fpu_ea & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 12, cpu_state.fpu_DS);
            cpu_state.eaaddr += 14;
            if (cpu_state.ismmx) {
                x87_stmmx(cpu_state.MM[0]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[1]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[2]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[3]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[4]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[5]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[6]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[7]);
            } else {
                x87_st_fsave(0);
                cpu_state.eaaddr += 10;
                x87_st_fsave(1);
                cpu_state.eaaddr += 10;
                x87_st_fsave(2);
                cpu_state.eaaddr += 10;
                x87_st_fsave(3);
                cpu_state.eaaddr += 10;
                x87_st_fsave(4);
                cpu_state.eaaddr += 10;
                x87_st_fsave(5);
                cpu_state.eaaddr += 10;
                x87_st_fsave(6);
                cpu_state.eaaddr += 10;
                x87_st_fsave(7);
            }
            break;
        case 0x100: {
            /*32-bit real mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 4, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 8, x87_gettag());
            const uint32_t linear_pc = cpu_state.fpu_cs + cpu_state.fpu_pc;
            writememw(easeg, cpu_state.eaaddr + 12, linear_pc & 0xffff);
            writememl(easeg, cpu_state.eaaddr + 16, (((linear_pc >> 16) & 0xffff) << 12) | cpu_state.fpu_op);
            const uint32_t linear_ea = cpu_state.fpu_ds + cpu_state.fpu_ea;
            writememw(easeg, cpu_state.eaaddr + 20, linear_ea & 0xffff);
            writememl(easeg, cpu_state.eaaddr + 24, ((linear_ea >> 16) & 0xffff) << 12);
            cpu_state.eaaddr += 28;
            if (cpu_state.ismmx) {
                x87_stmmx(cpu_state.MM[0]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[1]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[2]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[3]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[4]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[5]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[6]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[7]);
            } else {
                x87_st_fsave(0);
                cpu_state.eaaddr += 10;
                x87_st_fsave(1);
                cpu_state.eaaddr += 10;
                x87_st_fsave(2);
                cpu_state.eaaddr += 10;
                x87_st_fsave(3);
                cpu_state.eaaddr += 10;
                x87_st_fsave(4);
                cpu_state.eaaddr += 10;
                x87_st_fsave(5);
                cpu_state.eaaddr += 10;
                x87_st_fsave(6);
                cpu_state.eaaddr += 10;
                x87_st_fsave(7);
            }
            break;
        } case 0x101: /*32-bit protected mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 4, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 8, x87_gettag());
            writememl(easeg, cpu_state.eaaddr + 12, cpu_state.fpu_pc);
            writememl(easeg, cpu_state.eaaddr + 16, cpu_state.fpu_CS | (cpu_state.fpu_op << 16));
            writememl(easeg, cpu_state.eaaddr + 20, cpu_state.fpu_ea);
            writememl(easeg, cpu_state.eaaddr + 24, cpu_state.fpu_DS);
            cpu_state.eaaddr += 28;
            if (cpu_state.ismmx) {
                x87_stmmx(cpu_state.MM[0]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[1]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[2]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[3]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[4]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[5]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[6]);
                cpu_state.eaaddr += 10;
                x87_stmmx(cpu_state.MM[7]);
            } else {
                x87_st_fsave(0);
                cpu_state.eaaddr += 10;
                x87_st_fsave(1);
                cpu_state.eaaddr += 10;
                x87_st_fsave(2);
                cpu_state.eaaddr += 10;
                x87_st_fsave(3);
                cpu_state.eaaddr += 10;
                x87_st_fsave(4);
                cpu_state.eaaddr += 10;
                x87_st_fsave(5);
                cpu_state.eaaddr += 10;
                x87_st_fsave(6);
                cpu_state.eaaddr += 10;
                x87_st_fsave(7);
            }
            break;
    }
    if (cpu_state.abrt)
        return 1; /* a faulting save leaves the FPU as it was */

    x87_set_control_word(x87_initial_control_word());
#ifdef FPU_8087
    cpu_state.npxs &= 0x4700;
#else
    cpu_state.npxs = 0;
    x87_ferr_clear();
#endif
    p              = (uint64_t *) cpu_state.tag;
    /* As FNINIT: TAG_DENORMAL stays */
    *p &= 0x0202020202020202ULL;
    cpu_state.TOP   = 0;
    cpu_state.ismmx = 0;
    x87_clear_pointers();
    /* TOP reset: end the block, see FSTOR. */
    CPU_BLOCK_END();

    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fsave) : (x87_timings.fsave * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fsave) : (x87_concurrency.fsave * cpu_multi));
    return cpu_state.abrt;
}
static int
opFSAVE_a16(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA((cpu_state.op32 & 0x100) ? 108 : 94);
    const int misaligned = x87_state_xfer_begin();
    FSAVE();
    x87_state_xfer_end(misaligned);
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
opFSAVE_a32(uint32_t fetchdat)
{
    FP_ENTER();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA((cpu_state.op32 & 0x100) ? 108 : 94);
    const int misaligned = x87_state_xfer_begin();
    FSAVE();
    x87_state_xfer_end(misaligned);
    return cpu_state.abrt;
}
#endif

static int
opFSTSW_a16(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    seteaw((cpu_state.npxs & 0xC7FF) | ((cpu_state.TOP & 7) << 11));
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fstcw_sw) : (x87_timings.fstcw_sw * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fstcw_sw) : (x87_concurrency.fstcw_sw * cpu_multi));
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
opFSTSW_a32(uint32_t fetchdat)
{
    FP_ENTER();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    seteaw((cpu_state.npxs & 0xC7FF) | ((cpu_state.TOP & 7) << 11));
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fstcw_sw) : (x87_timings.fstcw_sw * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fstcw_sw) : (x87_concurrency.fstcw_sw * cpu_multi));
    return cpu_state.abrt;
}
#endif

static int
opFLD(uint32_t fetchdat)
{
    int      old_tag;
    uint64_t old_i64;

    FP_ENTER();
    cpu_state.pc++;
    /* An occupied ST(7) first, then an empty source (sf_FLD_sti) */
    if (X87_STACK_FAULTS && !X87_ST_EMPTY(-1)) {
        x87_stack_overflow();
        X87_FAULT_CYCLES(fld);
        return 0;
    }
    if (X87_STACK_FAULTS && X87_ST_EMPTY(fetchdat & 7)) {
        if (x87_stack_fault(0))
            x87_push(x87_indefinite());
        X87_FAULT_CYCLES(fld);
        return 0;
    }
    old_tag = cpu_state.tag[(cpu_state.TOP + fetchdat) & 7];
    old_i64 = cpu_state.MM[(cpu_state.TOP + fetchdat) & 7].q;
    x87_push(ST(fetchdat & 7));
    cpu_state.tag[cpu_state.TOP & 7]  = old_tag;
    cpu_state.MM[cpu_state.TOP & 7].q = old_i64;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld) : (x87_timings.fld * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld) : (x87_concurrency.fld * cpu_multi));
    return 0;
}

static int
opFXCH(uint32_t fetchdat)
{
    double   td;
    uint8_t  old_tag;
    uint64_t old_i64;
    FP_ENTER();
    cpu_state.pc++;
    /* Masked, an empty register is swapped as the indefinite (sf_FXCH_sti) */
    if (X87_STACK_FAULTS && X87_ST_EMPTY2(0, fetchdat & 7)) {
        if (!x87_stack_fault(0)) {
            X87_FAULT_CYCLES(fxch);
            return 0;
        }
        if (X87_ST_EMPTY(0))
            x87_set_indefinite(0);
        if (X87_ST_EMPTY(fetchdat & 7))
            x87_set_indefinite(fetchdat & 7);
    }
    td                                             = ST(0);
    ST(0)                                          = ST(fetchdat & 7);
    ST(fetchdat & 7)                               = td;
    old_tag                                        = cpu_state.tag[cpu_state.TOP & 7];
    cpu_state.tag[cpu_state.TOP & 7]               = cpu_state.tag[(cpu_state.TOP + fetchdat) & 7];
    cpu_state.tag[(cpu_state.TOP + fetchdat) & 7]  = old_tag;
    old_i64                                        = cpu_state.MM[cpu_state.TOP & 7].q;
    cpu_state.MM[cpu_state.TOP & 7].q              = cpu_state.MM[(cpu_state.TOP + fetchdat) & 7].q;
    cpu_state.MM[(cpu_state.TOP + fetchdat) & 7].q = old_i64;

    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fxch) : (x87_timings.fxch * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fxch) : (x87_concurrency.fxch * cpu_multi));
    return 0;
}

static int
opFCHS(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fchs);
    ST(0) = -ST(0);
    /* A denormal stays one */
    cpu_state.tag[cpu_state.TOP & 7] = TAG_VALID | (cpu_state.tag[cpu_state.TOP & 7] & TAG_DENORMAL);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fchs) : (x87_timings.fchs * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fchs) : (x87_concurrency.fchs * cpu_multi));
    return 0;
}

static int
opFABS(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fabs);
    ST(0) = fabs(ST(0));
    /* A denormal stays one */
    cpu_state.tag[cpu_state.TOP & 7] = TAG_VALID | (cpu_state.tag[cpu_state.TOP & 7] & TAG_DENORMAL);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fabs) : (x87_timings.fabs * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fabs) : (x87_concurrency.fabs * cpu_multi));
    return 0;
}

static int
opFTST(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FTST);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    if (X87_STACK_FAULTS && X87_ST_EMPTY(0)) {
        /* Unordered whether or not #IA is masked, unlike FCOM (sf_FTST) */
        cpu_state.npxs |= FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3;
        x87_stack_fault(0);
    } else if (isnan(ST(0))) {
        /* Unordered, an invalid operation: "#IA ... operand is a NaN"
           (SDM 1999, FTST); ES with it when unmasked */
        cpu_state.npxs |= FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3 | FPU_SW_Invalid;
        if (!(cpu_state.npxc & FPU_SW_Invalid))
            x87_raise_es(FPU_SW_Invalid);
    }
    else if (ST(0) == 0.0)
        cpu_state.npxs |= FPU_SW_C3;
    else if (ST(0) < 0.0)
        cpu_state.npxs |= FPU_SW_C0;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.ftst) : (x87_timings.ftst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.ftst) : (x87_concurrency.ftst * cpu_multi));
    return 0;
}

#ifndef FPU_8087
static int
opFTSTP(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FTSTP);
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    if (X87_STACK_FAULTS && X87_ST_EMPTY(0)) {
        /* As FTST, and no pop either way */
        cpu_state.npxs |= FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3;
        x87_stack_fault(0);
    } else if (isnan(ST(0))) {
        /* Unordered, an invalid operation: "#IA ... operand is a NaN"
           (SDM 1999, FTST); ES with it when unmasked */
        cpu_state.npxs |= FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3 | FPU_SW_Invalid;
        if (!(cpu_state.npxc & FPU_SW_Invalid))
            x87_raise_es(FPU_SW_Invalid);
    }
    else if (ST(0) == 0.0)
        cpu_state.npxs |= FPU_SW_C3;
    else if (ST(0) < 0.0)
        cpu_state.npxs |= FPU_SW_C0;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.ftst) : (x87_timings.ftst * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.ftst) : (x87_concurrency.ftst * cpu_multi));
    return 0;
}
#endif

static int
opFXAM(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C1 | FPU_SW_C2 | FPU_SW_C3);
    if (X87_ST_EMPTY(0))
        cpu_state.npxs |= (FPU_SW_C0 | FPU_SW_C3);
    else switch (fpclassify(ST(0)))
    {
        case FP_SUBNORMAL:
            cpu_state.npxs |= FPU_SW_C2 | FPU_SW_C3;
            break;
        case FP_NAN:
            cpu_state.npxs |= FPU_SW_C0;
            break;
        case FP_INFINITE:
            cpu_state.npxs |= FPU_SW_C0 | FPU_SW_C2;
            break;
        case FP_ZERO:
            cpu_state.npxs |= FPU_SW_C3;
            break;
        case FP_NORMAL:
            cpu_state.npxs |= FPU_SW_C2;
            break;
    }
    if (signbit(ST(0))) /* the sign bit: -0 and negative NaNs too */
        cpu_state.npxs |= FPU_SW_C1;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fxam) : (x87_timings.fxam * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fxam) : (x87_concurrency.fxam * cpu_multi));
    return 0;
}

static int
opFLD1(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    x87_push(1.0);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_z1) : (x87_timings.fld_z1 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_z1) : (x87_concurrency.fld_z1 * cpu_multi));
    return 0;
}

static int
opFLDL2T(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    x87_push(3.3219280948873623);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_const) : (x87_timings.fld_const * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_const) : (x87_concurrency.fld_const * cpu_multi));
    return 0;
}

static int
opFLDL2E(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    x87_push(1.4426950408889634);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_const) : (x87_timings.fld_const * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_const) : (x87_concurrency.fld_const * cpu_multi));
    return 0;
}

static int
opFLDPI(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    x87_push(3.141592653589793);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_const) : (x87_timings.fld_const * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_const) : (x87_concurrency.fld_const * cpu_multi));
    return 0;
}

static int
opFLDEG2(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    x87_push(0.3010299956639812);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_const) : (x87_timings.fld_const * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_const) : (x87_concurrency.fld_const * cpu_multi));
    return 0;
}

static int
opFLDLN2(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    x87_push_u64(0x3fe62e42fefa39f0ULL);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_const) : (x87_timings.fld_const * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_const) : (x87_concurrency.fld_const * cpu_multi));
    return 0;
}

static int
opFLDZ(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    x87_push(0.0);
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fld_z1) : (x87_timings.fld_z1 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fld_z1) : (x87_concurrency.fld_z1 * cpu_multi));
    return 0;
}

static int
opF2XM1(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, f2xm1);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_F2XM1);
    ST(0) = pow(2.0, ST(0)) - 1.0;
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.f2xm1) : (x87_timings.f2xm1 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.f2xm1) : (x87_concurrency.f2xm1 * cpu_multi));
    return 0;
}

static int
opFYL2X(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, 1), 1, 1, fyl2x);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FYL2X);
    ST(1) = ST(1) * (log(ST(0)) / log(2.0));
    FP_TAG_VALID_N;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fyl2x) : (x87_timings.fyl2x * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fyl2x) : (x87_concurrency.fyl2x * cpu_multi));
    return 0;
}

static int
opFYL2XP1(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, 1), 1, 1, fyl2xp1);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FYL2XP1);
    ST(1) = ST(1) * (log1p(ST(0)) / log(2.0));
    FP_TAG_VALID_N;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fyl2xp1) : (x87_timings.fyl2xp1 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fyl2xp1) : (x87_concurrency.fyl2xp1 * cpu_multi));
    return 0;
}

/* FSIN/FCOS/FPTAN/FSINCOS take |x| < 2^63 (387 on): beyond it C2 is set
   and the stack is left as it was */
#define X87_TRIG_RANGE()                                              \
    if ((fpu_type >= FPU_287XL) && isfinite(ST(0)) && (fabs(ST(0)) >= 9223372036854775808.0)) { \
        cpu_state.npxs |= FPU_SW_C2;                                  \
        return 0;                                                     \
    }

static int
opFPTAN(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.npxs &= ~FPU_SW_C2;
    X87_CHECK_STACK_PUSH(fptan);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FPTAN);
    X87_TRIG_RANGE();
    ST(0) = tan(ST(0));
    FP_TAG_VALID;
    x87_push(1.0);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fptan) : (x87_timings.fptan * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fptan) : (x87_concurrency.fptan * cpu_multi));
    return 0;
}

static int
opFPATAN(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, 1), 1, 1, fpatan);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FPATAN);
    ST(1) = atan2(ST(1), ST(0));
    FP_TAG_VALID_N;
    x87_pop();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fpatan) : (x87_timings.fpatan * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fpatan) : (x87_concurrency.fpatan * cpu_multi));
    return 0;
}

static int
opFDECSTP(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.TOP--;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fincdecstp) : (x87_timings.fincdecstp * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fincdecstp) : (x87_concurrency.fincdecstp * cpu_multi));
    return 0;
}

static int
opFINCSTP(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.TOP++;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fincdecstp) : (x87_timings.fincdecstp * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fincdecstp) : (x87_concurrency.fincdecstp * cpu_multi));
    return 0;
}

/* FPREM (quotient chopped) and FPREM1 (rounded to nearest): with an
   exponent difference below 64 the remainder is complete and the
   quotient's low three bits go to C0, C3 and C1; from 64 on it is partial,
   reduced by ST(1) * 2^(D - N) with N = (D & 1Fh) | 20h as the softfloat
   core does, and C2 is set for the next pass */
static int
x87_fprem_common(int nearest)
{
    double a, b;
    int    q = 0;

    if (X87_STACK_FAULTS && X87_ST_EMPTY2(0, 1)) {
        cpu_state.npxs &= ~FPU_SW_C2;
        x87_stack_underflow(0, 0);
        return 1;
    }
    a = ST(0);
    b = ST(1);

    cpu_state.npxs &= ~(FPU_SW_C0 | FPU_SW_C1 | FPU_SW_C2 | FPU_SW_C3);
    if (isnan(a) || isnan(b) || isinf(a) || (b == 0.0)) {
        cpu_state.npxs |= FPU_SW_Invalid;
        /* Unmasked, the operands stay and ES is set (SDM 1999, FPREM: #IA) */
        if (!(cpu_state.npxc & FPU_SW_Invalid)) {
            x87_raise_es(FPU_SW_Invalid);
            return 0;
        }
        ST(0) = -NAN;
        return 0;
    }
    if ((a != 0.0) && !isinf(b)) {
        x87_td va = { .d = a }, vb = { .d = b };
        int ea = (int) ((va.i >> 52) & 0x7ff);
        int eb = (int) ((vb.i >> 52) & 0x7ff);
        /* Normal operands have the same exponent bias; subnormals need normalization. */
        int d = (ea && eb) ? ea - eb : ilogb(a) - ilogb(b);
        if (d >= 64) {
            int n = (d & 0x1f) | 0x20;
            ST(0) = fmod(a, ldexp(b, d - n));
            cpu_state.npxs |= FPU_SW_C2;
            return 0;
        }
    }
    if (nearest)
        ST(0) = remquo(a, b, &q);
    else {
        double rt = fmod(a, b);
        double rn = remquo(a, b, &q);
        q         = (q < 0) ? -q : q;
        if (rt != rn)
            q = (q - 1) & 7; /* remquo need only return three quotient bits */
        ST(0) = rt;
    }
    q = (q < 0) ? -q : q;
    if (q & 4)
        cpu_state.npxs |= FPU_SW_C0;
    if (q & 2)
        cpu_state.npxs |= FPU_SW_C3;
    if (q & 1)
        cpu_state.npxs |= FPU_SW_C1;
    return 0;
}

static int
opFPREM(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FPREM);
    if (!x87_fprem_common(0))
        FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fprem) : (x87_timings.fprem * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fprem) : (x87_concurrency.fprem * cpu_multi));
    return 0;
}

static int
opFPREM1(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FPREM1);
    if (!x87_fprem_common(1))
        FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fprem1) : (x87_timings.fprem1 * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fprem1) : (x87_concurrency.fprem1 * cpu_multi));
    return 0;
}

static int
opFSQRT(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fsqrt);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FSQRT);
    ST(0) = sqrt(ST(0));
    FP_ROUND_PC(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fsqrt) : (x87_timings.fsqrt * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fsqrt) : (x87_concurrency.fsqrt * cpu_multi));
    return 0;
}

#ifndef FPU_8087
static int
opFSINCOS(UNUSED(uint32_t fetchdat))
{
    double td;
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.npxs &= ~FPU_SW_C2;
    X87_CHECK_STACK_PUSH(fsincos);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FSINCOS);
    X87_TRIG_RANGE();
    td    = ST(0);
    ST(0) = sin(td);
    FP_TAG_VALID;
    x87_push(cos(td));
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fsincos) : (x87_timings.fsincos * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fsincos) : (x87_concurrency.fsincos * cpu_multi));
    return 0;
}
#endif

static int
opFRNDINT(UNUSED(uint32_t fetchdat))
{
    double dst0;

    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, frndint);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FRNDINT);
    /* In the double domain: no integer range limit, and a zero result
       keeps the operand's sign */
    dst0 = x87_fround_rc(ST(0));
    if (dst0 == 0.0)
        dst0 = copysign(0.0, ST(0));
    ST(0) = dst0;
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}

#ifndef FPU_8087
#ifndef OPS_286_386
static int
opFRINT2(UNUSED(uint32_t fetchdat))
{
    double dst0, st0, integral, frac;
    int prevRound;

    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, frndint);
    prevRound = fegetround();
    fesetround(FE_TONEAREST);
    st0 = ST(0);
    frac = modf(st0, &integral);
    if (frac == 0.5 || frac == -0.5) {
        dst0 = (st0 < 0) ? floor(st0) : ceil(st0);
    } else {
        dst0 = round(st0);
    }
    fesetround(prevRound);
    ST(0) = (double) dst0;
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}

static int
opFRINEAR(UNUSED(uint32_t fetchdat))
{
    int prevRound;

    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, frndint);
    prevRound = fegetround();
    fesetround(FE_TONEAREST);
    ST(0) = (double) x87_fround_nearest(ST(0));
    fesetround(prevRound);
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}
#endif

static int
opFRICHOP(UNUSED(uint32_t fetchdat))
{
    int prevRound;

    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, frndint);
    prevRound = fegetround();
    fesetround(FE_TONEAREST);
    ST(0) = (double) ((int64_t)(ST(0)));
    fesetround(prevRound);
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.frndint) : (x87_timings.frndint * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.frndint) : (x87_concurrency.frndint * cpu_multi));
    return 0;
}
#endif

static int
opFSCALE(UNUSED(uint32_t fetchdat))
{
    int64_t temp64;
    FP_ENTER();
    cpu_state.pc++;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY2(0, 1), 0, 0, fscale);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL2(0, 1), sf_FSCALE);
    temp64 = (int64_t) ST(1);
    if (ST(0) != 0.0)
        ST(0) = ST(0) * pow(2.0, (double) temp64);
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fscale) : (x87_timings.fscale * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fscale) : (x87_concurrency.fscale * cpu_multi));
    return 0;
}

#ifndef FPU_8087
static int
opFSIN(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.npxs &= ~FPU_SW_C2;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fsin_cos);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FSIN);
    X87_TRIG_RANGE();
    ST(0) = sin(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fsin_cos) : (x87_timings.fsin_cos * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fsin_cos) : (x87_concurrency.fsin_cos * cpu_multi));
    return 0;
}

static int
opFCOS(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    cpu_state.pc++;
    cpu_state.npxs &= ~FPU_SW_C2;
    X87_CHECK_UNDERFLOW(X87_ST_EMPTY(0), 0, 0, fsin_cos);
    X87_CHECK_DENORMAL(X87_ST_DENORMAL(0), sf_FCOS);
    X87_TRIG_RANGE();
    ST(0) = cos(ST(0));
    FP_TAG_VALID;
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fsin_cos) : (x87_timings.fsin_cos * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fsin_cos) : (x87_concurrency.fsin_cos * cpu_multi));
    return 0;
}
#endif

static int
FLDENV(void)
{
    FP_ENTER();
#ifndef FPU_8087
    const int was_es = cpu_state.npxs & FPU_SW_Summary;
#endif
    /* V86 mode stores the real-mode (linear pointer) layout */
    x87_load_env_pointers(((cr0 & 1) && !(cpu_state.eflags & VM_FLAG)) | (cpu_state.op32 & 0x100));
    switch (((cr0 & 1) && !(cpu_state.eflags & VM_FLAG)) | (cpu_state.op32 & 0x100)) {
        case 0x000: /*16-bit real mode*/
        case 0x001: /*16-bit protected mode*/
            x87_set_control_word(readmemw(easeg, cpu_state.eaaddr));
            cpu_state.npxs = readmemw(easeg, cpu_state.eaaddr + 2);
            x87_settag(readmemw(easeg, cpu_state.eaaddr + 4));
            cpu_state.TOP = (cpu_state.npxs >> 11) & 7;
            break;
        case 0x100: /*32-bit real mode*/
        case 0x101: /*32-bit protected mode*/
            x87_set_control_word(readmemw(easeg, cpu_state.eaaddr));
            cpu_state.npxs = readmemw(easeg, cpu_state.eaaddr + 4);
            x87_settag(readmemw(easeg, cpu_state.eaaddr + 8));
            cpu_state.TOP = (cpu_state.npxs >> 11) & 7;
            break;
    }
#ifndef FPU_8087
    if (!cpu_state.abrt)
        x87_legacy_status_es(was_es, x87_op);
#endif
    /* TOP loaded from memory: end the block, see FSTOR. */
    CPU_BLOCK_END();
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fldenv) : (x87_timings.fldenv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fldenv) : (x87_concurrency.fldenv * cpu_multi));
    return cpu_state.abrt;
}

static int
opFLDENV_a16(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA((cpu_state.op32 & 0x100) ? 28 : 14);
    PROBE_READ_EA((cpu_state.op32 & 0x100) ? 28 : 14);
    const int misaligned = x87_state_xfer_begin();
    FLDENV();
    x87_state_xfer_end(misaligned);
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
opFLDENV_a32(uint32_t fetchdat)
{
    FP_ENTER();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA((cpu_state.op32 & 0x100) ? 28 : 14);
    PROBE_READ_EA((cpu_state.op32 & 0x100) ? 28 : 14);
    const int misaligned = x87_state_xfer_begin();
    FLDENV();
    x87_state_xfer_end(misaligned);
    return cpu_state.abrt;
}
#endif

static int
opFLDCW_a16(UNUSED(uint32_t fetchdat))
{
    uint16_t tempw;
    FP_ENTER();
    fetch_ea_16(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    tempw = geteaw();
    if (cpu_state.abrt)
        return 1;
#ifndef FPU_8087
    {
        const int was_es = cpu_state.npxs & FPU_SW_Summary;

        x87_set_control_word(tempw);
        x87_legacy_status_es(was_es, x87_op);
    }
#else
    x87_set_control_word(tempw);
#endif
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fldcw) : (x87_timings.fldcw * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fldcw) : (x87_concurrency.fldcw * cpu_multi));
    return 0;
}
#ifndef FPU_8087
static int
opFLDCW_a32(uint32_t fetchdat)
{
    uint16_t tempw;
    FP_ENTER();
    fetch_ea_32(fetchdat);
    SEG_CHECK_READ(cpu_state.ea_seg);
    tempw = geteaw();
    if (cpu_state.abrt)
        return 1;
#ifndef FPU_8087
    {
        const int was_es = cpu_state.npxs & FPU_SW_Summary;

        x87_set_control_word(tempw);
        x87_legacy_status_es(was_es, x87_op);
    }
#else
    x87_set_control_word(tempw);
#endif
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fldcw) : (x87_timings.fldcw * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fldcw) : (x87_concurrency.fldcw * cpu_multi));
    return 0;
}
#endif

static int
FSTENV(void)
{
    FP_ENTER();
    cpu_state.npxs = (cpu_state.npxs & ~(7 << 11)) | ((cpu_state.TOP & 7) << 11);

    /* V86 mode stores the real-mode (linear pointer) layout */
    switch (((cr0 & 1) && !(cpu_state.eflags & VM_FLAG)) | (cpu_state.op32 & 0x100)) {
        case 0x000: {
            /*16-bit real mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 2, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 4, x87_gettag());
            const uint32_t linear_pc = cpu_state.fpu_cs + cpu_state.fpu_pc;
            writememw(easeg, cpu_state.eaaddr + 6, linear_pc & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 8, (((linear_pc >> 16) & 0x0f) << 12) | cpu_state.fpu_op);
            const uint32_t linear_ea = cpu_state.fpu_ds + cpu_state.fpu_ea;
            writememw(easeg, cpu_state.eaaddr + 10, linear_ea & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 12, ((linear_ea >> 16) & 0x0f) << 12);
            break;
        } case 0x001: /*16-bit protected mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 2, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 4, x87_gettag());
            writememw(easeg, cpu_state.eaaddr + 6, cpu_state.fpu_pc & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 8, cpu_state.fpu_CS);
            writememw(easeg, cpu_state.eaaddr + 10, cpu_state.fpu_ea & 0xffff);
            writememw(easeg, cpu_state.eaaddr + 12, cpu_state.fpu_DS);
            break;
        case 0x100: {
            /*32-bit real mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 4, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 8, x87_gettag());
            const uint32_t linear_pc = cpu_state.fpu_cs + cpu_state.fpu_pc;
            writememw(easeg, cpu_state.eaaddr + 12, linear_pc & 0xffff);
            writememl(easeg, cpu_state.eaaddr + 16, (((linear_pc >> 16) & 0xffff) << 12) | cpu_state.fpu_op);
            const uint32_t linear_ea = cpu_state.fpu_ds + cpu_state.fpu_ea;
            writememw(easeg, cpu_state.eaaddr + 20, linear_ea & 0xffff);
            writememl(easeg, cpu_state.eaaddr + 24, ((linear_ea >> 16) & 0xffff) << 12);
            break;
        } case 0x101: /*32-bit protected mode*/
            writememw(easeg, cpu_state.eaaddr, cpu_state.npxc);
            writememw(easeg, cpu_state.eaaddr + 4, cpu_state.npxs);
            writememw(easeg, cpu_state.eaaddr + 8, x87_gettag());
            writememl(easeg, cpu_state.eaaddr + 12, cpu_state.fpu_pc);
            writememl(easeg, cpu_state.eaaddr + 16, cpu_state.fpu_CS | (cpu_state.fpu_op << 16));
            writememl(easeg, cpu_state.eaaddr + 20, cpu_state.fpu_ea);
            writememl(easeg, cpu_state.eaaddr + 24, cpu_state.fpu_DS);
            break;
    }
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fstenv) : (x87_timings.fstenv * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fstenv) : (x87_concurrency.fstenv * cpu_multi));
    return cpu_state.abrt;
}

static int
opFSTENV_a16(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA((cpu_state.op32 & 0x100) ? 28 : 14);
    const int misaligned = x87_state_xfer_begin();
    FSTENV();
    x87_state_xfer_end(misaligned);
    /* After the save, every exception is masked */
    if (!cpu_state.abrt)
        cpu_state.npxc |= 0x3f;
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
opFSTENV_a32(uint32_t fetchdat)
{
    FP_ENTER();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA((cpu_state.op32 & 0x100) ? 28 : 14);
    const int misaligned = x87_state_xfer_begin();
    FSTENV();
    x87_state_xfer_end(misaligned);
    /* After the save, every exception is masked */
    if (!cpu_state.abrt)
        cpu_state.npxc |= 0x3f;
    return cpu_state.abrt;
}
#endif

static int
opFSTCW_a16(UNUSED(uint32_t fetchdat))
{
    FP_ENTER();
    fetch_ea_16(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    seteaw(cpu_state.npxc);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fstcw_sw) : (x87_timings.fstcw_sw * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fstenv) : (x87_concurrency.fstenv * cpu_multi));
    return cpu_state.abrt;
}
#ifndef FPU_8087
static int
opFSTCW_a32(uint32_t fetchdat)
{
    FP_ENTER();
    fetch_ea_32(fetchdat);
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    seteaw(cpu_state.npxc);
    CLOCK_CYCLES_FPU((fpu_type >= FPU_487SX) ? (x87_timings.fstcw_sw) : (x87_timings.fstcw_sw * cpu_multi));
    CONCURRENCY_CYCLES((fpu_type >= FPU_487SX) ? (x87_concurrency.fstcw_sw) : (x87_concurrency.fstcw_sw * cpu_multi));
    return cpu_state.abrt;
}
#endif

#ifndef FPU_8087
#    ifndef OPS_286_386
#        define opFCMOV(condition)                                                                      \
            static int opFCMOV##condition(uint32_t fetchdat)                                            \
            {                                                                                           \
                FP_ENTER();                                                                             \
                cpu_state.pc++;                                                                         \
                if (X87_STACK_FAULTS && X87_ST_EMPTY2(0, fetchdat & 7)) {                               \
                    x87_stack_underflow(0, 0);                                                          \
                    CLOCK_CYCLES_FPU(4);                                                                \
                    return 0;                                                                           \
                }                                                                                       \
                if (cond_##condition) {                                                                 \
                    cpu_state.tag[cpu_state.TOP & 7]  = cpu_state.tag[(cpu_state.TOP + fetchdat) & 7];  \
                    cpu_state.MM[cpu_state.TOP & 7].q = cpu_state.MM[(cpu_state.TOP + fetchdat) & 7].q; \
                    ST(0)                             = ST(fetchdat & 7);                               \
                }                                                                                       \
                CLOCK_CYCLES_FPU(4);                                                                    \
                return 0;                                                                               \
            }

#        define cond_U  (PF_SET())
#        define cond_NU (!PF_SET())

// clang-format off
opFCMOV(B)
opFCMOV(E)
opFCMOV(BE)
opFCMOV(U)
opFCMOV(NB)
opFCMOV(NE)
opFCMOV(NBE)
opFCMOV(NU)
// clang-format on
#    endif
#endif
