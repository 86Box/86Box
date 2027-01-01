/* A port access may reset the CPU, itself or by running the timers (a PIT
   read brings the TSC up to date): the instruction then ends the recompiled
   block, and the reset is done (x86_reset_deferred). A trapped I/O cycle
   asserts SMI# during the instruction, also taken at its boundary. A read
   of an ACPI P_LVL2/P_LVL3 register stops the processor at it (cpu_stpclk).
   A port matching an I/O breakpoint (trap bit 2) takes #DB right after the
   instruction, which compiled code leaves to the loop (io_op_trap). */
static __inline int
io_op_trap(void)
{
    return !!(cpu_trap & 4);
}

static __inline int
io_op_end(void)
{
    return x86_was_reset || smi_line || (nmi && nmi_enable && nmi_mask) || cpu_stpclk || io_op_trap();
}

static int
opIN_AL_imm(uint32_t fetchdat)
{
    uint16_t port = (uint16_t) getbytef();
    check_io_perm(port, 1);
    AL = inb(port);
    CLOCK_CYCLES(12 + io_waitstates);
    PREFETCH_RUN(12, 2, -1, 1, 0, 0, 0, 0);
    /* A trapped I/O cycle asserts SMI# during the instruction: the SMI is
       taken at this instruction's boundary, so a recompiled block ends here
       (the return value) before the guest can use the result. */
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opIN_AX_imm(uint32_t fetchdat)
{
    uint16_t port = (uint16_t) getbytef();
    check_io_perm(port, 2);
    AX = inw(port);
    CLOCK_CYCLES(12 + io_waitstates);
    PREFETCH_RUN(12, 2, -1, 1, 0, 0, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opIN_EAX_imm(uint32_t fetchdat)
{
    uint16_t port = (uint16_t) getbytef();
    check_io_perm(port, 4);
    EAX = inl(port);
    CLOCK_CYCLES(12 + io_waitstates);
    PREFETCH_RUN(12, 2, -1, 0, 1, 0, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}

static int
opOUT_AL_imm(uint32_t fetchdat)
{
    uint16_t port = (uint16_t) getbytef();
    check_io_perm(port, 1);
    outb(port, AL);
    CLOCK_CYCLES(10 + io_waitstates);
    PREFETCH_RUN(10, 2, -1, 0, 0, 1, 0, 0);
    if (port == 0x64)
        return x86_was_reset || smi_line || io_op_trap();
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opOUT_AX_imm(uint32_t fetchdat)
{
    uint16_t port = (uint16_t) getbytef();
    check_io_perm(port, 2);
    outw(port, AX);
    CLOCK_CYCLES(10 + io_waitstates);
    PREFETCH_RUN(10, 2, -1, 0, 0, 1, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opOUT_EAX_imm(uint32_t fetchdat)
{
    uint16_t port = (uint16_t) getbytef();
    check_io_perm(port, 4);
    outl(port, EAX);
    CLOCK_CYCLES(10 + io_waitstates);
    PREFETCH_RUN(10, 2, -1, 0, 0, 0, 1, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}

static int
opIN_AL_DX(UNUSED(uint32_t fetchdat))
{
    check_io_perm(DX, 1);
    AL = inb(DX);
    CLOCK_CYCLES(12 + io_waitstates);
    PREFETCH_RUN(12, 1, -1, 1, 0, 0, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opIN_AX_DX(UNUSED(uint32_t fetchdat))
{
    check_io_perm(DX, 2);
    AX = inw(DX);
    CLOCK_CYCLES(12 + io_waitstates);
    PREFETCH_RUN(12, 1, -1, 1, 0, 0, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opIN_EAX_DX(UNUSED(uint32_t fetchdat))
{
    check_io_perm(DX, 4);
    EAX = inl(DX);
    CLOCK_CYCLES(12 + io_waitstates);
    PREFETCH_RUN(12, 1, -1, 0, 1, 0, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}

static int
opOUT_AL_DX(UNUSED(uint32_t fetchdat))
{
    check_io_perm(DX, 1);
    outb(DX, AL);
    CLOCK_CYCLES(11 + io_waitstates);
    PREFETCH_RUN(11, 1, -1, 0, 0, 1, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opOUT_AX_DX(UNUSED(uint32_t fetchdat))
{
    check_io_perm(DX, 2);
    outw(DX, AX);
    CLOCK_CYCLES(11 + io_waitstates);
    PREFETCH_RUN(11, 1, -1, 0, 0, 1, 0, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
static int
opOUT_EAX_DX(UNUSED(uint32_t fetchdat))
{
    check_io_perm(DX, 4);
    outl(DX, EAX);
    CLOCK_CYCLES(11 + io_waitstates);
    PREFETCH_RUN(11, 1, -1, 0, 0, 0, 1, 0);
    if (smi_line || NMI_TAKEABLE())
        return 1;
    return io_op_end();
}
