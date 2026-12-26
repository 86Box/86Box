/* A push that faults after the new CS is loaded puts all of CS back:
   selector, base, limits and the operand size, not the selector alone (a
   V86 far call whose stack page is missing left the new base in place) */
#    define CALL_FAR_RESTORE_CS()                                                                  \
        do {                                                                                        \
            cpu_state.seg_cs = old_cs_seg;                                                          \
            mem_held_release();                                                                     \
            cpu_use32            = old_use32;                                                           \
            cpu_cur_status   = (cpu_cur_status & ~CPU_STATUS_USE32) | (old_status & CPU_STATUS_USE32); \
            call_far_a_pending = 0;                                                                 \
        } while (0)
/* A push of the return address that faults after a call gate to a more
   privileged level also puts back the caller's stack and CPL */
#    define CALL_FAR_UNDO_GATE()                \
        do {                                    \
            if (call_gate_undo.active)          \
                call_gate_undo_restore();       \
        } while (0)
/* The new code segment's Accessed bit, where the manual loads the
   descriptor after the return address is pushed: a fault of that write
   undoes the pushes and the CS load */
#    define CALL_FAR_ACCESSED()                                        \
        do {                                                           \
            if (call_far_a_pending && op_call_far_set_accessed()) {    \
                CALL_FAR_RESTORE_CS();                                 \
                cpu_cur_status = old_status;                           \
                ESP            = old_esp;                              \
                return 1;                                              \
            }                                                          \
        } while (0)
#    define CALL_FAR_w(new_seg, new_pc)  \
        old_cs       = CS;               \
        old_cs_seg   = cpu_state.seg_cs; \
        old_use32    = cpu_use32;            \
        old_status   = cpu_cur_status;   \
        old_pc       = cpu_state.pc;     \
        if (((call_far_stack_test == CALL_FAR_TEST_ALL_MODES) || (call_far_checks_eip_limit == CALL_FAR_TEST_ALL_MODES)) && \
            (!(msw & 1) || (cpu_state.eflags & VM_FLAG)) && call_far_rm_fault(new_pc, 0)) \
            return 1;                    \
        cpu_state.pc = new_pc;           \
        optype       = CALL;             \
        cgate16 = cgate32 = cgate_task = 0; \
        call_far_a_pending = 0;          \
        call_gate_undo.active = 0;       \
        if (msw & 1)                     \
            op_loadcscall(new_seg, old_pc, 0); \
        else {                           \
            op_loadcs(new_seg);          \
            cycles -= timing_call_rm;    \
        }                                \
        optype = 0;                      \
        if (cpu_state.abrt) {            \
            cgate16 = cgate32 = 0;       \
            call_far_a_pending = 0;      \
            return 1;                    \
        }                                \
        oldss = ss;                      \
        if (cgate_task) {                \
            cgate_task = 0;              \
        } else if (cgate32) {            \
            uint32_t old_esp = ESP;      \
            PUSH_L(old_cs);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                cgate16 = cgate32 = 0;   \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            PUSH_L(old_pc);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                ESP = old_esp;           \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            CALL_FAR_ACCESSED();         \
        } else {                         \
            uint32_t old_esp = ESP;      \
            PUSH_W(old_cs);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                cgate16 = cgate32 = 0;   \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            PUSH_W(old_pc);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                ESP = old_esp;           \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            CALL_FAR_ACCESSED();         \
        }

#    define CALL_FAR_l(new_seg, new_pc)  \
        old_cs       = CS;               \
        old_cs_seg   = cpu_state.seg_cs; \
        old_use32    = cpu_use32;            \
        old_status   = cpu_cur_status;   \
        old_pc       = cpu_state.pc;     \
        if (((call_far_stack_test == CALL_FAR_TEST_ALL_MODES) || (call_far_checks_eip_limit == CALL_FAR_TEST_ALL_MODES)) && \
            (!(msw & 1) || (cpu_state.eflags & VM_FLAG)) && call_far_rm_fault(new_pc, 1)) \
            return 1;                    \
        cpu_state.pc = new_pc;           \
        optype       = CALL;             \
        cgate16 = cgate32 = cgate_task = 0; \
        call_far_a_pending = 0;          \
        call_gate_undo.active = 0;       \
        if (msw & 1)                     \
            op_loadcscall(new_seg, old_pc, 1); \
        else {                           \
            op_loadcs(new_seg);          \
            cycles -= timing_call_rm;    \
        }                                \
        optype = 0;                      \
        if (cpu_state.abrt) {            \
            cgate16 = cgate32 = 0;       \
            call_far_a_pending = 0;      \
            return 1;                    \
        }                                \
        oldss = ss;                      \
        if (cgate_task) {                \
            cgate_task = 0;              \
        } else if (cgate16) {            \
            uint32_t old_esp = ESP;      \
            PUSH_W(old_cs);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                cgate16 = cgate32 = 0;   \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            PUSH_W(old_pc);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                ESP = old_esp;           \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            CALL_FAR_ACCESSED();         \
        } else {                         \
            uint32_t old_esp = ESP;      \
            PUSH_L(old_cs);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                cgate16 = cgate32 = 0;   \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            PUSH_L(old_pc);              \
            if (cpu_state.abrt) {        \
                CALL_FAR_RESTORE_CS();    \
                ESP = old_esp;           \
                CALL_FAR_UNDO_GATE();    \
                return 1;                \
            }                            \
            CALL_FAR_ACCESSED();         \
        }

static int
opCALL_far_w(uint32_t fetchdat)
{
    uint32_t old_cs;
    x86seg   old_cs_seg;
    uint32_t old_use32;
    uint32_t old_status;
    uint32_t old_pc;
    uint16_t new_cs;
    uint16_t new_pc;
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    new_pc = getwordf();
    new_cs = getword();
    if (cpu_state.abrt)
        return 1;

    CALL_FAR_w(new_cs, new_pc);
    CPU_BLOCK_END();
    PREFETCH_RUN(cycles_old - cycles, 5, -1, 0, 0, cgate16 ? 2 : 0, cgate16 ? 0 : 2, 0);
    PREFETCH_FLUSH();

    return 0;
}
static int
opCALL_far_l(UNUSED(uint32_t fetchdat))
{
    uint32_t old_cs;
    x86seg   old_cs_seg;
    uint32_t old_use32;
    uint32_t old_status;
    uint32_t old_pc;
    uint32_t new_cs;
    uint32_t new_pc;
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    new_pc = getlong();
    new_cs = getword();
    if (cpu_state.abrt)
        return 1;

    CALL_FAR_l(new_cs, new_pc);
    CPU_BLOCK_END();
    PREFETCH_RUN(cycles_old - cycles, 7, -1, 0, 0, cgate16 ? 2 : 0, cgate16 ? 0 : 2, 0);
    PREFETCH_FLUSH();

    return 0;
}

static int
opFF_w_a16(uint32_t fetchdat)
{
    x86seg   old_cs_seg;
    uint32_t old_use32;
    uint32_t old_status;
    uint16_t old_cs;
    uint16_t new_cs;
    uint32_t old_pc;
    uint32_t new_pc;
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    uint16_t temp;

    fetch_ea_16(fetchdat);

    switch (fetchdat & 0x38) {
        case 0x00: /*INC w*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            temp = geteaw();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            seteaw(temp + 1);
            if (cpu_state.abrt)
                return 1;
            setadd16nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
            break;
        case 0x08: /*DEC w*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            temp = geteaw();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            seteaw(temp - 1);
            if (cpu_state.abrt)
                return 1;
            setsub16nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
            break;
        case 0x10: /*CALL*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            new_pc = geteaw();
            if (cpu_state.abrt)
                return 1;
            PUSH_W(cpu_state.pc);
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 7 : 10, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 1, 0, 0);
            PREFETCH_FLUSH();
            break;
        case 0x18: /*CALL far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            new_pc = readmemw(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, (cpu_state.eaaddr + 2));
            if (cpu_state.abrt)
                return 1;

            CALL_FAR_w(new_cs, new_pc);
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 2, 0, cgate16 ? 2 : 0, cgate16 ? 0 : 2, 0);
            PREFETCH_FLUSH();
            break;
        case 0x20: /*JMP*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            new_pc = geteaw();
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 7 : 10, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            PREFETCH_FLUSH();
            break;
        case 0x28: /*JMP far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            old_pc = cpu_state.pc;
            new_pc = readmemw(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, cpu_state.eaaddr + 2);
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            op_loadcsjmp(new_cs, old_pc);
            if (cpu_state.abrt)
                return 1;
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 2, 0, 0, 0, 0);
            PREFETCH_FLUSH();
            break;
        case 0x30: /*PUSH w*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            temp = geteaw();
            if (cpu_state.abrt)
                return 1;
            PUSH_W(temp);
            CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 1, 0, 0);
            break;

        default:
            //                fatal("Bad FF opcode %02X\n",fetchdat&0x38);
            x86illegal();
    }
    return cpu_state.abrt;
}
static int
opFF_w_a32(uint32_t fetchdat)
{
    x86seg   old_cs_seg;
    uint32_t old_use32;
    uint32_t old_status;
    uint16_t old_cs;
    uint16_t new_cs;
    uint32_t old_pc;
    uint32_t new_pc;
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    uint16_t temp;

    fetch_ea_32(fetchdat);

    switch (fetchdat & 0x38) {
        case 0x00: /*INC w*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            temp = geteaw();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            seteaw(temp + 1);
            if (cpu_state.abrt)
                return 1;
            setadd16nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
            break;
        case 0x08: /*DEC w*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            temp = geteaw();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            seteaw(temp - 1);
            if (cpu_state.abrt)
                return 1;
            setsub16nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
            break;
        case 0x10: /*CALL*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            new_pc = geteaw();
            if (cpu_state.abrt)
                return 1;
            PUSH_W(cpu_state.pc);
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 7 : 10, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 1, 0, 1);
            PREFETCH_FLUSH();
            break;
        case 0x18: /*CALL far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            new_pc = readmemw(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, (cpu_state.eaaddr + 2));
            if (cpu_state.abrt)
                return 1;

            CALL_FAR_w(new_cs, new_pc);
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 2, 0, cgate16 ? 2 : 0, cgate16 ? 0 : 2, 1);
            PREFETCH_FLUSH();
            break;
        case 0x20: /*JMP*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            new_pc = geteaw();
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 1, 0, 0, 0, 1);
            PREFETCH_FLUSH();
            break;
        case 0x28: /*JMP far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            old_pc = cpu_state.pc;
            new_pc = readmemw(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, cpu_state.eaaddr + 2);
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            op_loadcsjmp(new_cs, old_pc);
            if (cpu_state.abrt)
                return 1;
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 2, 0, 0, 0, 1);
            PREFETCH_FLUSH();
            break;
        case 0x30: /*PUSH w*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1UL);
            }
            temp = geteaw();
            if (cpu_state.abrt)
                return 1;
            PUSH_W(temp);
            CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 1, 0, 1);
            break;

        default:
            //                fatal("Bad FF opcode %02X\n",fetchdat&0x38);
            x86illegal();
    }
    return cpu_state.abrt;
}

static int
opFF_l_a16(uint32_t fetchdat)
{
    x86seg   old_cs_seg;
    uint32_t old_use32;
    uint32_t old_status;
    uint16_t old_cs;
    uint16_t new_cs;
    uint32_t old_pc;
    uint32_t new_pc;
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    uint32_t temp;

    fetch_ea_16(fetchdat);

    switch (fetchdat & 0x38) {
        case 0x00: /*INC l*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            temp = geteal();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            seteal(temp + 1);
            if (cpu_state.abrt)
                return 1;
            setadd32nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0);
            break;
        case 0x08: /*DEC l*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            temp = geteal();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            seteal(temp - 1);
            if (cpu_state.abrt)
                return 1;
            setsub32nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0);
            break;
        case 0x10: /*CALL*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            new_pc = geteal();
            if (cpu_state.abrt)
                return 1;
            PUSH_L(cpu_state.pc);
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 7 : 10, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 1, 0);
            PREFETCH_FLUSH();
            break;
        case 0x18: /*CALL far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 5UL);
            new_pc = readmeml(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, (cpu_state.eaaddr + 4));
            if (cpu_state.abrt)
                return 1;

            CALL_FAR_l(new_cs, new_pc);
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 1, 1, cgate16 ? 2 : 0, cgate16 ? 0 : 2, 0);
            PREFETCH_FLUSH();
            break;
        case 0x20: /*JMP*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            new_pc = geteal();
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 0, 1, 0, 0, 0);
            PREFETCH_FLUSH();
            break;
        case 0x28: /*JMP far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 5UL);
            old_pc = cpu_state.pc;
            new_pc = readmeml(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, cpu_state.eaaddr + 4);
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            op_loadcsjmp(new_cs, old_pc);
            if (cpu_state.abrt)
                return 1;
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 1, 1, 0, 0, 0);
            PREFETCH_FLUSH();
            break;
        case 0x30: /*PUSH l*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            temp = geteal();
            if (cpu_state.abrt)
                return 1;
            PUSH_L(temp);
            CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 1, 0);
            break;

        default:
            //                fatal("Bad FF opcode %02X\n",fetchdat&0x38);
            x86illegal();
    }
    return cpu_state.abrt;
}
static int
opFF_l_a32(uint32_t fetchdat)
{
    x86seg   old_cs_seg;
    uint32_t old_use32;
    uint32_t old_status;
    uint16_t old_cs;
    uint16_t new_cs;
    uint32_t old_pc;
    uint32_t new_pc;
    int      cycles_old = cycles;
    UN_USED(cycles_old);

    uint32_t temp;

    fetch_ea_32(fetchdat);

    switch (fetchdat & 0x38) {
        case 0x00: /*INC l*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            temp = geteal();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            seteal(temp + 1);
            if (cpu_state.abrt)
                return 1;
            setadd32nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 1);
            break;
        case 0x08: /*DEC l*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            temp = geteal();
            if (cpu_state.abrt)
                return 1;
            if (cpu_mod != 3) {
                CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            seteal(temp - 1);
            if (cpu_state.abrt)
                return 1;
            setsub32nc(temp, 1);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 1);
            break;
        case 0x10: /*CALL*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            new_pc = geteal();
            if (cpu_state.abrt)
                return 1;
            PUSH_L(cpu_state.pc);
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 7 : 10, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 1, 1);
            PREFETCH_FLUSH();
            break;
        case 0x18: /*CALL far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 5UL);
            new_pc = readmeml(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, (cpu_state.eaaddr + 4));
            if (cpu_state.abrt)
                return 1;

            CALL_FAR_l(new_cs, new_pc);
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 1, 1, cgate16 ? 2 : 0, cgate16 ? 0 : 2, 1);
            PREFETCH_FLUSH();
            break;
        case 0x20: /*JMP*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            new_pc = geteal();
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            CPU_BLOCK_END();
            if (is486) {
                CLOCK_CYCLES(5);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 7 : 10);
            }
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 1, 1, 0, 0, 1);
            PREFETCH_FLUSH();
            break;
        case 0x28: /*JMP far*/
            ILLEGAL_ON(cpu_mod == 3);
            SEG_CHECK_READ(cpu_state.ea_seg);
            if (cpu_state.abrt)
                return 1;
            CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 5UL);
            old_pc = cpu_state.pc;
            new_pc = readmeml(easeg, cpu_state.eaaddr);
            new_cs = readmemw(easeg, cpu_state.eaaddr + 4);
            if (cpu_state.abrt)
                return 1;
            cpu_state.pc = new_pc;
            op_loadcsjmp(new_cs, old_pc);
            if (cpu_state.abrt)
                return 1;
            CPU_BLOCK_END();
            PREFETCH_RUN(cycles_old - cycles, 2, fetchdat, 1, 1, 0, 0, 1);
            PREFETCH_FLUSH();
            break;
        case 0x30: /*PUSH l*/
            if (cpu_mod != 3) {
                SEG_CHECK_READ(cpu_state.ea_seg);
                if (cpu_state.abrt)
                    return 1;
                CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);
            }
            temp = geteal();
            if (cpu_state.abrt)
                return 1;
            PUSH_L(temp);
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 1, 1);
            break;

        default:
            //                fatal("Bad FF opcode %02X\n",fetchdat&0x38);
            x86illegal();
    }
    return cpu_state.abrt;
}
