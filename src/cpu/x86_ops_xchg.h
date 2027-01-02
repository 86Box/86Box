static int
opXCHG_b_a16(uint32_t fetchdat)
{
    uint8_t temp;

    fetch_ea_16(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_WRITE(cpu_state.ea_seg);
    temp = geteab();
    if (cpu_state.abrt)
        return 1;
    seteab(getr8(cpu_reg));
    if (cpu_state.abrt)
        return 1;
    setr8(cpu_reg, temp);
    CLOCK_CYCLES((cpu_mod == 3) ? 3 : (5 + timing_lock));
    PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
    return 0;
}
static int
opXCHG_b_a32(uint32_t fetchdat)
{
    uint8_t temp;

    fetch_ea_32(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_WRITE(cpu_state.ea_seg);
    temp = geteab();
    if (cpu_state.abrt)
        return 1;
    seteab(getr8(cpu_reg));
    if (cpu_state.abrt)
        return 1;
    setr8(cpu_reg, temp);
    CLOCK_CYCLES((cpu_mod == 3) ? 3 : (5 + timing_lock));
    PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
    return 0;
}

static int
opXCHG_w_a16(uint32_t fetchdat)
{
    uint16_t temp;

    fetch_ea_16(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_WRITE(cpu_state.ea_seg);
    temp = geteaw();
    if (cpu_state.abrt)
        return 1;
    seteaw(cpu_state.regs[cpu_reg].w);
    if (cpu_state.abrt)
        return 1;
    cpu_state.regs[cpu_reg].w = temp;
    CLOCK_CYCLES((cpu_mod == 3) ? 3 : (5 + timing_lock));
    PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
    return 0;
}
static int
opXCHG_w_a32(uint32_t fetchdat)
{
    uint16_t temp;

    fetch_ea_32(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_WRITE(cpu_state.ea_seg);
    temp = geteaw();
    if (cpu_state.abrt)
        return 1;
    seteaw(cpu_state.regs[cpu_reg].w);
    if (cpu_state.abrt)
        return 1;
    cpu_state.regs[cpu_reg].w = temp;
    CLOCK_CYCLES((cpu_mod == 3) ? 3 : (5 + timing_lock));
    PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
    return 0;
}

static int
opXCHG_l_a16(uint32_t fetchdat)
{
    uint32_t temp;

    fetch_ea_16(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_WRITE(cpu_state.ea_seg);
    if (cpu_16bitbus && (cpu_mod != 3))
        temp = geteal16();
    else
        temp = geteal();
    if (cpu_state.abrt)
        return 1;
    if (cpu_16bitbus && (cpu_mod != 3))
        seteal16(cpu_state.regs[cpu_reg].l);
    else
        seteal(cpu_state.regs[cpu_reg].l);
    if (cpu_state.abrt)
        return 1;
    cpu_state.regs[cpu_reg].l = temp;
    if (cpu_16bitbus) {
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 9);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 9, 2, rmdat, (cpu_mod == 3) ? 0 : 2, 0, (cpu_mod == 3) ? 0 : 2, 0, 0);
    } else {
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : (5 + timing_lock));
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0);
    }
    return 0;
}
static int
opXCHG_l_a32(uint32_t fetchdat)
{
    uint32_t temp;

    fetch_ea_32(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_WRITE(cpu_state.ea_seg);
    if (cpu_16bitbus && (cpu_mod != 3))
        temp = geteal16();
    else
        temp = geteal();
    if (cpu_state.abrt)
        return 1;
    if (cpu_16bitbus && (cpu_mod != 3))
        seteal16(cpu_state.regs[cpu_reg].l);
    else
        seteal(cpu_state.regs[cpu_reg].l);
    if (cpu_state.abrt)
        return 1;
    cpu_state.regs[cpu_reg].l = temp;
    if (cpu_16bitbus) {
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 9);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 9, 2, rmdat, (cpu_mod == 3) ? 0 : 2, 0, (cpu_mod == 3) ? 0 : 2, 0, 1);
    } else {
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : (5 + timing_lock));
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 1);
    }
    return 0;
}

static int
opXCHG_AX_BX(UNUSED(uint32_t fetchdat))
{
    uint16_t temp = AX;
    AX            = BX;
    BX            = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_AX_CX(UNUSED(uint32_t fetchdat))
{
    uint16_t temp = AX;
    AX            = CX;
    CX            = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_AX_DX(UNUSED(uint32_t fetchdat))
{
    uint16_t temp = AX;
    AX            = DX;
    DX            = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_AX_SI(UNUSED(uint32_t fetchdat))
{
    uint16_t temp = AX;
    AX            = SI;
    SI            = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_AX_DI(UNUSED(uint32_t fetchdat))
{
    uint16_t temp = AX;
    AX            = DI;
    DI            = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_AX_BP(UNUSED(uint32_t fetchdat))
{
    uint16_t temp = AX;
    AX            = BP;
    BP            = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_AX_SP(UNUSED(uint32_t fetchdat))
{
    uint16_t temp = AX;
    AX            = SP;
    SP            = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opXCHG_EAX_EBX(UNUSED(uint32_t fetchdat))
{
    uint32_t temp = EAX;
    EAX           = EBX;
    EBX           = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_EAX_ECX(UNUSED(uint32_t fetchdat))
{
    uint32_t temp = EAX;
    EAX           = ECX;
    ECX           = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_EAX_EDX(UNUSED(uint32_t fetchdat))
{
    uint32_t temp = EAX;
    EAX           = EDX;
    EDX           = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_EAX_ESI(UNUSED(uint32_t fetchdat))
{
    uint32_t temp = EAX;
    EAX           = ESI;
    ESI           = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_EAX_EDI(UNUSED(uint32_t fetchdat))
{
    uint32_t temp = EAX;
    EAX           = EDI;
    EDI           = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_EAX_EBP(UNUSED(uint32_t fetchdat))
{
    uint32_t temp = EAX;
    EAX           = EBP;
    EBP           = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opXCHG_EAX_ESP(UNUSED(uint32_t fetchdat))
{
    uint32_t temp = EAX;
    EAX           = ESP;
    ESP           = temp;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

/* With a 16-bit operand, swapping a zero-extended word and writing back
   only the low word clears it. */
#define opBSWAP(reg)                                                                                          \
    static int opBSWAP_##reg(UNUSED(uint32_t fetchdat))                                                       \
    {                                                                                                         \
        if (cpu_state.op32 & 0x100)                                                                           \
            reg = (reg >> 24) | ((reg >> 8) & 0xff00) | ((reg << 8) & 0xff0000) | ((reg << 24) & 0xff000000); \
        else                                                                                                  \
            reg &= 0xffff0000;                                                                                \
        CLOCK_CYCLES(1);                                                                                      \
        PREFETCH_RUN(1, 1, -1, 0, 0, 0, 0, 0);                                                                \
        return 0;                                                                                             \
    }

// clang-format off
opBSWAP(EAX)
opBSWAP(EBX)
opBSWAP(ECX)
opBSWAP(EDX)
opBSWAP(ESI)
opBSWAP(EDI)
opBSWAP(EBP)
opBSWAP(ESP)
// clang-format on

#ifndef OPS_286_386
/* Word BSWAP on the Cx5x86 swaps all four bytes but writes only the low word. */
#define opBSWAP_cx5x86(reg)                                                   \
    static int opBSWAP_cx5x86_##reg(UNUSED(uint32_t fetchdat))                \
    {                                                                         \
        reg = (reg & 0xffff0000) | (reg >> 24) | ((reg >> 8) & 0xff00);       \
        CLOCK_CYCLES(1);                                                      \
        PREFETCH_RUN(1, 1, -1, 0, 0, 0, 0, 0);                                \
        return 0;                                                             \
    }

// clang-format off
opBSWAP_cx5x86(EAX)
opBSWAP_cx5x86(ECX)
opBSWAP_cx5x86(EDX)
opBSWAP_cx5x86(EBX)
opBSWAP_cx5x86(ESP)
opBSWAP_cx5x86(EBP)
opBSWAP_cx5x86(ESI)
opBSWAP_cx5x86(EDI)
// clang-format on
#endif
