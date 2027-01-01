/* Real and V86 mode: the popped IP against the CS limit as held, before CS
   is popped, where the CPU's manual has that test */
#define RETF_RM_IP_TEST()                                                         \
    if ((retf_checks_eip_limit == RETF_EIP_TEST_ALL_MODES) && !cpu_state.abrt && \
        (cpu_state.pc > cpu_state.seg_cs.limit_high)) {                           \
        x86gpf(NULL, 0);                                                          \
        return 1;                                                                 \
    }

/* Real and V86 mode: both words are read before CS is loaded. A page fault on
   the stack has to leave CS as it was, for the RETF to be run again. */
#define RETF_a16(stack_offset)                        \
    uint16_t retf_cs;                                 \
    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG)) { \
        op_pmoderetf(0, stack_offset);                \
        return 1;                                     \
    }                                                 \
    if (stack32) {                                    \
        cpu_state.pc = readmemw(ss, ESP);             \
        RETF_RM_IP_TEST();                            \
        retf_cs = readmemw(ss, ESP + 2);              \
    } else {                                          \
        cpu_state.pc = readmemw(ss, SP);              \
        RETF_RM_IP_TEST();                            \
        retf_cs = readmemw(ss, (SP + 2) & 0xffff);    \
    }                                                 \
    if (cpu_state.abrt)                               \
        return 1;                                     \
    op_loadcs(retf_cs);                               \
    if (stack32)                                      \
        ESP += 4 + stack_offset;                      \
    else                                              \
        SP += 4 + stack_offset;                       \
    cycles -= timing_retf_rm;

#define RETF_a32(stack_offset)                        \
    uint16_t retf_cs;                                 \
    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG)) { \
        op_pmoderetf(1, stack_offset);                \
        return 1;                                     \
    }                                                 \
    if (stack32) {                                    \
        cpu_state.pc = readmeml(ss, ESP);             \
        retf_cs = readmeml(ss, ESP + 4) & 0xffff;     \
    } else {                                          \
        cpu_state.pc = readmeml(ss, SP);              \
        retf_cs = readmeml(ss, SP + 4) & 0xffff;      \
    }                                                 \
    if (cpu_state.abrt)                               \
        return 1;                                     \
    op_loadcs(retf_cs);                               \
    if (stack32)                                      \
        ESP += 8 + stack_offset;                      \
    else                                              \
        SP += 8 + stack_offset;                       \
    cycles -= timing_retf_rm;

static int
opRETF_a16(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);

    CPU_BLOCK_END();
    RETF_a16(0);

    PREFETCH_RUN(cycles_old - cycles, 1, -1, 2, 0, 0, 0, 0);
    PREFETCH_FLUSH();
    return 0;
}
static int
opRETF_a32(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);

    CPU_BLOCK_END();
    RETF_a32(0);

    PREFETCH_RUN(cycles_old - cycles, 1, -1, 0, 2, 0, 0, 1);
    PREFETCH_FLUSH();
    return 0;
}

static int
opRETF_a16_imm(uint32_t fetchdat)
{
    uint16_t offset     = getwordf();
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    CPU_BLOCK_END();
    RETF_a16(offset);

    PREFETCH_RUN(cycles_old - cycles, 3, -1, 2, 0, 0, 0, 0);
    PREFETCH_FLUSH();
    return 0;
}
static int
opRETF_a32_imm(uint32_t fetchdat)
{
    uint16_t offset     = getwordf();
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    CPU_BLOCK_END();
    RETF_a32(offset);

    PREFETCH_RUN(cycles_old - cycles, 3, -1, 0, 2, 0, 0, 1);
    PREFETCH_FLUSH();
    return 0;
}

static int
opIRET_186(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);

    if ((cr0 & 1) && (cpu_state.eflags & VM_FLAG) && (IOPL != 3)) {
        x86gpf(NULL, 0);
        return 1;
    }
    if (msw & 1) {
        /* NMIs are unblocked before the stack is read, so also if IRET faults */
        nmi_enable = 1;
        optype     = IRET;
        op_pmodeiret(0);
        optype = 0;
        if (cpu_state.abrt)
            return 1;
    } else {
        uint16_t new_cs;
        if (stack32) {
            cpu_state.pc    = readmemw(ss, ESP);
            new_cs          = readmemw(ss, ESP + 2);
            cpu_state.flags = (cpu_state.flags & 0x7000) | (readmemw(ss, ESP + 4) & 0xffd5) | 2;
            ESP += 6;
        } else {
            cpu_state.pc    = readmemw(ss, SP);
            new_cs          = readmemw(ss, ((SP + 2) & 0xffff));
            cpu_state.flags = (cpu_state.flags & 0x7000) | (readmemw(ss, ((SP + 4) & 0xffff)) & 0x0fd5) | 2;
            SP += 6;
        }
        op_loadcs(new_cs);
        cycles -= timing_iret_rm;
    }
    flags_extract();
    nmi_enable = 1;
    rf_flag_no_clear = 1;
    CPU_BLOCK_END();

    PREFETCH_RUN(cycles_old - cycles, 1, -1, 2, 0, 0, 0, 0);
    PREFETCH_FLUSH();
    return cpu_state.abrt;
}

static int
opIRET_286(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);

    if ((cr0 & 1) && (cpu_state.eflags & VM_FLAG) && (IOPL != 3)) {
        x86gpf(NULL, 0);
        return 1;
    }
    if (msw & 1) {
        /* NMIs are unblocked before the stack is read, so also if IRET faults */
        nmi_enable = 1;
        optype     = IRET;
        op_pmodeiret(0);
        optype = 0;
        if (cpu_state.abrt)
            return 1;
    } else {
        uint16_t new_cs;
        if (stack32) {
            cpu_state.pc    = readmemw(ss, ESP);
            new_cs          = readmemw(ss, ESP + 2);
            cpu_state.flags = (cpu_state.flags & 0x7000) | (readmemw(ss, ESP + 4) & 0xffd5) | 2;
            ESP += 6;
        } else {
            cpu_state.pc    = readmemw(ss, SP);
            new_cs          = readmemw(ss, ((SP + 2) & 0xffff));
            cpu_state.flags = (cpu_state.flags & 0x7000) | (readmemw(ss, ((SP + 4) & 0xffff)) & 0x0fd5) | 2;
            SP += 6;
        }
        op_loadcs(new_cs);
        cycles -= timing_iret_rm;
    }
    flags_extract();
    nmi_enable = 1;
    rf_flag_no_clear = 1;
    CPU_BLOCK_END();

    PREFETCH_RUN(cycles_old - cycles, 1, -1, 2, 0, 0, 0, 0);
    PREFETCH_FLUSH();
    return cpu_state.abrt;
}

static int
opIRET(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);

    if ((cr0 & 1) && (cpu_state.eflags & VM_FLAG) && (IOPL != 3)) {
        if (cr4 & CR4_VME) {
            uint16_t new_pc;
            uint16_t new_cs;
            uint16_t new_flags;

            new_pc    = readmemw(ss, SP);
            new_cs    = readmemw(ss, ((SP + 2) & 0xffff));
            new_flags = readmemw(ss, ((SP + 4) & 0xffff));
            if (cpu_state.abrt)
                return 1;

            if ((new_flags & T_FLAG) || ((new_flags & I_FLAG) && (cpu_state.eflags & VIP_FLAG))) {
                x86gpf(NULL, 0);
                return 1;
            }
            SP += 6;
            if (new_flags & I_FLAG)
                cpu_state.eflags |= VIF_FLAG;
            else
                cpu_state.eflags &= ~VIF_FLAG;
            cpu_state.flags = (cpu_state.flags & 0x3300) | (new_flags & 0x4cd5) | 2;
            op_loadcs(new_cs);
            cpu_state.pc = new_pc;

            cycles -= timing_iret_rm;
        } else {
            x86gpf_expected(NULL, 0);
            return 1;
        }
    } else {
        if (msw & 1) {
            /* NMIs are unblocked before the stack is read, so also if IRET faults */
            nmi_enable = 1;
            optype     = IRET;
            op_pmodeiret(0);
            optype = 0;
            if (cpu_state.abrt)
                return 1;
        } else {
            uint16_t new_cs;
            if (stack32) {
                cpu_state.pc    = readmemw(ss, ESP);
                new_cs          = readmemw(ss, ESP + 2);
                cpu_state.flags = (readmemw(ss, ESP + 4) & 0x7fd5) | 2;
                ESP += 6;
            } else {
                cpu_state.pc    = readmemw(ss, SP);
                new_cs          = readmemw(ss, ((SP + 2) & 0xffff));
                cpu_state.flags = (readmemw(ss, ((SP + 4) & 0xffff)) & 0x7fd5) | 2;
                SP += 6;
            }
            op_loadcs(new_cs);
            cycles -= timing_iret_rm;
        }
    }
    flags_extract();
    nmi_enable = 1;
    rf_flag_no_clear = 1;
    CPU_BLOCK_END();

    PREFETCH_RUN(cycles_old - cycles, 1, -1, 2, 0, 0, 0, 0);
    PREFETCH_FLUSH();
    return cpu_state.abrt;
}

static int
opIRETD(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);

    if ((cr0 & 1) && (cpu_state.eflags & VM_FLAG) && (IOPL != 3)) {
        x86gpf_expected(NULL, 0);
        return 1;
    }
    if (msw & 1) {
        /* NMIs are unblocked before the stack is read, so also if IRET faults */
        nmi_enable = 1;
        optype     = IRET;
        op_pmodeiret(1);
        optype = 0;
        if (cpu_state.abrt)
            return 1;
    } else {
        uint16_t new_cs;
        if (stack32) {
            cpu_state.pc     = readmeml(ss, ESP);
            new_cs           = readmemw(ss, ESP + 4);
            cpu_state.flags  = (readmemw(ss, ESP + 8) & 0x7fd5) | 2;
            /* VM, VIF and VIP keep their values in real mode */
            cpu_state.eflags = (cpu_state.eflags & (VM_FLAG | VIF_FLAG | VIP_FLAG)) |
                               (readmemw(ss, ESP + 10) & (RF_FLAG | AC_FLAG | VID_FLAG) & cpu_eflags_implemented());
            ESP += 12;
        } else {
            cpu_state.pc     = readmeml(ss, SP);
            new_cs           = readmemw(ss, ((SP + 4) & 0xffff));
            cpu_state.flags  = (readmemw(ss, (SP + 8) & 0xffff) & 0x7fd5) | 2;
            cpu_state.eflags = (cpu_state.eflags & (VM_FLAG | VIF_FLAG | VIP_FLAG)) |
                               (readmemw(ss, (SP + 10) & 0xffff) & (RF_FLAG | AC_FLAG | VID_FLAG) & cpu_eflags_implemented());
            SP += 12;
        }
        op_loadcs(new_cs);
        cycles -= timing_iret_rm;
    }
    flags_extract();
    nmi_enable = 1;
    rf_flag_no_clear = 1;
    CPU_BLOCK_END();

    PREFETCH_RUN(cycles_old - cycles, 1, -1, 0, 2, 0, 0, 1);
    PREFETCH_FLUSH();
    return cpu_state.abrt;
}
