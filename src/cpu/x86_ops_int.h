static int
opINT3(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);
#ifdef USE_GDBSTUB
    if (gdbstub_int3())
        return 1;
#endif
    /* Not IOPL-sensitive in V86 mode: only INT n is (the gate's DPL still
       applies) */
    x86_int_sw_iopl_exempt = 1;
    x86_int_sw(3);
    x86_int_sw_iopl_exempt = 0;
    CLOCK_CYCLES((is486) ? 44 : 59);
    PREFETCH_RUN(cycles_old - cycles, 1, -1, 0, 0, 0, 0, 0);
    return 1;
}

static int
opINT1(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);
    if ((cr0 & 1) && (cpu_state.eflags & VM_FLAG) && (IOPL != 3)) {
        x86gpf(NULL, 0);
        return 1;
    }
    x86_int_sw(1);
    CLOCK_CYCLES((is486) ? 44 : 59);
    PREFETCH_RUN(cycles_old - cycles, 1, -1, 0, 0, 0, 0, 0);
    return 1;
}

static int
opINT_n(uint8_t temp, int cycles_old)
{
    UN_USED(cycles_old);

    if ((cr0 & 1) && (cpu_state.eflags & VM_FLAG) && ((IOPL != 3) || (cr4 & CR4_VME))) {
        /* The redirection bit map counts at every IOPL: 0 is the program's
           own table, 1 is #GP below IOPL 3 and the IDT at 3 */
        if (cr4 & CR4_VME) {
            uint16_t t;
            uint8_t  d;

            cpl_override = 1;
            t            = readmemw(tr.base, 0x66) - 32;
            cpl_override = 0;
            if (cpu_state.abrt)
                return 1;

            t += (temp >> 3);
            if (t <= tr.limit) {
                cpl_override = 1;
                d            = readmemb(tr.base, t); // + (temp >> 3));
                cpl_override = 0;
                if (cpu_state.abrt)
                    return 1;

                if (!(d & (1 << (temp & 7)))) {
                    x86_int_sw_rm(temp);
                    PREFETCH_RUN(cycles_old - cycles, 2, -1, 0, 0, 0, 0, 0);
                    return 1;
                }
            }
        }
        if (IOPL != 3) {
            x86gpf_expected(NULL, 0);
            return 1;
        }
    }

    x86_int_sw(temp);
    PREFETCH_RUN(cycles_old - cycles, 2, -1, 0, 0, 0, 0, 0);
    return 1;
}

static int
opINT(uint32_t fetchdat)
{
    int     cycles_old = cycles;
    uint8_t temp       = getbytef();

    if (automation_int_traced_vector(temp)) {
        automation_int_enter(temp);
        opINT_n(temp, cycles_old);
        if (cpu_state.abrt)
            automation_int_fault();
        return 1;
    }

    return opINT_n(temp, cycles_old);
}

static int
opINTO(UNUSED(uint32_t fetchdat))
{
    int cycles_old = cycles;
    UN_USED(cycles_old);

    /* Not IOPL-sensitive in V86 mode, and nothing at all with OF clear */
    if (VF_SET()) {
        x86_int_sw_iopl_exempt = 1;
        x86_int_sw(4);
        x86_int_sw_iopl_exempt = 0;
        PREFETCH_RUN(cycles_old - cycles, 1, -1, 0, 0, 0, 0, 0);
        return 1;
    }
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
