#define PUSH_W_OP(reg)                         \
    static int opPUSH_##reg(UNUSED(uint32_t fetchdat)) \
    {                                          \
        PUSH_W(reg);                           \
        CLOCK_CYCLES((is486) ? 1 : 2);         \
        PREFETCH_RUN(2, 1, -1, 0, 0, 1, 0, 0); \
        return cpu_state.abrt;                 \
    }

#define PUSH_L_OP(reg)                         \
    static int opPUSH_##reg(UNUSED(uint32_t fetchdat)) \
    {                                          \
        PUSH_L(reg);                           \
        CLOCK_CYCLES((is486) ? 1 : 2);         \
        PREFETCH_RUN(2, 1, -1, 0, 0, 0, 1, 0); \
        return cpu_state.abrt;                 \
    }

#define POP_W_OP(reg)                          \
    static int opPOP_##reg(UNUSED(uint32_t fetchdat)) \
    {                                          \
        uint16_t popped_val = POP_W();         \
        /* A faulting POP must not modify its destination register. */ \
        if (!cpu_state.abrt)                   \
            reg = popped_val;                  \
        CLOCK_CYCLES((is486) ? 1 : 4);         \
        PREFETCH_RUN(4, 1, -1, 1, 0, 0, 0, 0); \
        return cpu_state.abrt;                 \
    }

#define POP_L_OP(reg)                          \
    static int opPOP_##reg(UNUSED(uint32_t fetchdat)) \
    {                                          \
        uint32_t popped_val = POP_L();         \
        /* A faulting POP must not modify its destination register. */ \
        if (!cpu_state.abrt)                   \
            reg = popped_val;                  \
        CLOCK_CYCLES((is486) ? 1 : 4);         \
        PREFETCH_RUN(4, 1, -1, 0, 1, 0, 0, 0); \
        return cpu_state.abrt;                 \
    }

PUSH_W_OP(AX)
PUSH_W_OP(BX)
PUSH_W_OP(CX)
PUSH_W_OP(DX)
PUSH_W_OP(SI)
PUSH_W_OP(DI)
PUSH_W_OP(BP)
PUSH_W_OP(SP)

PUSH_L_OP(EAX)
PUSH_L_OP(EBX)
PUSH_L_OP(ECX)
PUSH_L_OP(EDX)
PUSH_L_OP(ESI)
PUSH_L_OP(EDI)
PUSH_L_OP(EBP)
PUSH_L_OP(ESP)

POP_W_OP(AX)
POP_W_OP(BX)
POP_W_OP(CX)
POP_W_OP(DX)
POP_W_OP(SI)
POP_W_OP(DI)
POP_W_OP(BP)
POP_W_OP(SP)

POP_L_OP(EAX)
POP_L_OP(EBX)
POP_L_OP(ECX)
POP_L_OP(EDX)
POP_L_OP(ESI)
POP_L_OP(EDI)
POP_L_OP(EBP)
POP_L_OP(ESP)

static int
opPUSHA_w(UNUSED(uint32_t fetchdat))
{
    if (stack_frame_fault(stack32 ? (ESP - 16) : ((SP - 16) & 0xffff), 2))
        return 1;
    if (stack32) {
        writememw(ss, ESP - 2, AX);
        writememw(ss, ESP - 4, CX);
        writememw(ss, ESP - 6, DX);
        writememw(ss, ESP - 8, BX);
        writememw(ss, ESP - 10, SP);
        writememw(ss, ESP - 12, BP);
        writememw(ss, ESP - 14, SI);
        writememw(ss, ESP - 16, DI);
        if (!cpu_state.abrt)
            ESP -= 16;
    } else {
        writememw(ss, ((SP - 2) & 0xFFFF), AX);
        writememw(ss, ((SP - 4) & 0xFFFF), CX);
        writememw(ss, ((SP - 6) & 0xFFFF), DX);
        writememw(ss, ((SP - 8) & 0xFFFF), BX);
        writememw(ss, ((SP - 10) & 0xFFFF), SP);
        writememw(ss, ((SP - 12) & 0xFFFF), BP);
        writememw(ss, ((SP - 14) & 0xFFFF), SI);
        writememw(ss, ((SP - 16) & 0xFFFF), DI);
        if (!cpu_state.abrt)
            SP -= 16;
    }
    CLOCK_CYCLES((is486) ? 11 : 18);
    PREFETCH_RUN(18, 1, -1, 0, 0, 8, 0, 0);
    return cpu_state.abrt;
}
static int
opPUSHA_l(UNUSED(uint32_t fetchdat))
{
    if (stack_frame_fault(stack32 ? (ESP - 32) : ((SP - 32) & 0xffff), 4))
        return 1;
    if (stack32) {
        writememl(ss, ESP - 4, EAX);
        writememl(ss, ESP - 8, ECX);
        writememl(ss, ESP - 12, EDX);
        writememl(ss, ESP - 16, EBX);
        writememl(ss, ESP - 20, ESP);
        writememl(ss, ESP - 24, EBP);
        writememl(ss, ESP - 28, ESI);
        writememl(ss, ESP - 32, EDI);
        if (!cpu_state.abrt)
            ESP -= 32;
    } else {
        writememl(ss, ((SP - 4) & 0xFFFF), EAX);
        writememl(ss, ((SP - 8) & 0xFFFF), ECX);
        writememl(ss, ((SP - 12) & 0xFFFF), EDX);
        writememl(ss, ((SP - 16) & 0xFFFF), EBX);
        writememl(ss, ((SP - 20) & 0xFFFF), ESP);
        writememl(ss, ((SP - 24) & 0xFFFF), EBP);
        writememl(ss, ((SP - 28) & 0xFFFF), ESI);
        writememl(ss, ((SP - 32) & 0xFFFF), EDI);
        if (!cpu_state.abrt)
            SP -= 32;
    }
    CLOCK_CYCLES((is486) ? 11 : 18);
    PREFETCH_RUN(18, 1, -1, 0, 0, 0, 8, 0);
    return cpu_state.abrt;
}

static int
opPOPA_w(UNUSED(uint32_t fetchdat))
{
    uint16_t di, si, bp, bx, dx, cx, ax;

    if (stack_frame_fault(stack32 ? ESP : SP, 2))
        return 1;
    if (stack32) {
        di = readmemw(ss, ESP);
        if (cpu_state.abrt)
            return 1;
        si = readmemw(ss, ESP + 2);
        if (cpu_state.abrt)
            return 1;
        bp = readmemw(ss, ESP + 4);
        if (cpu_state.abrt)
            return 1;
        bx = readmemw(ss, ESP + 8);
        if (cpu_state.abrt)
            return 1;
        dx = readmemw(ss, ESP + 10);
        if (cpu_state.abrt)
            return 1;
        cx = readmemw(ss, ESP + 12);
        if (cpu_state.abrt)
            return 1;
        ax = readmemw(ss, ESP + 14);
        if (cpu_state.abrt)
            return 1;
        ESP += 16;
    } else {
        di = readmemw(ss, ((SP) &0xFFFF));
        if (cpu_state.abrt)
            return 1;
        si = readmemw(ss, ((SP + 2) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        bp = readmemw(ss, ((SP + 4) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        bx = readmemw(ss, ((SP + 8) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        dx = readmemw(ss, ((SP + 10) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        cx = readmemw(ss, ((SP + 12) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        ax = readmemw(ss, ((SP + 14) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        SP += 16;
    }
    DI = di;
    SI = si;
    BP = bp;
    BX = bx;
    DX = dx;
    CX = cx;
    AX = ax;
    CLOCK_CYCLES((is486) ? 9 : 24);
    PREFETCH_RUN(24, 1, -1, 7, 0, 0, 0, 0);
    return 0;
}
static int
opPOPA_l(UNUSED(uint32_t fetchdat))
{
    uint32_t edi, esi, ebp, ebx, edx, ecx, eax;

    if (stack_frame_fault(stack32 ? ESP : SP, 4))
        return 1;
    if (stack32) {
        edi = readmeml(ss, ESP);
        if (cpu_state.abrt)
            return 1;
        esi = readmeml(ss, ESP + 4);
        if (cpu_state.abrt)
            return 1;
        ebp = readmeml(ss, ESP + 8);
        if (cpu_state.abrt)
            return 1;
        ebx = readmeml(ss, ESP + 16);
        if (cpu_state.abrt)
            return 1;
        edx = readmeml(ss, ESP + 20);
        if (cpu_state.abrt)
            return 1;
        ecx = readmeml(ss, ESP + 24);
        if (cpu_state.abrt)
            return 1;
        eax = readmeml(ss, ESP + 28);
        if (cpu_state.abrt)
            return 1;
        ESP += 32;
    } else {
        edi = readmeml(ss, ((SP) &0xFFFF));
        if (cpu_state.abrt)
            return 1;
        esi = readmeml(ss, ((SP + 4) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        ebp = readmeml(ss, ((SP + 8) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        ebx = readmeml(ss, ((SP + 16) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        edx = readmeml(ss, ((SP + 20) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        ecx = readmeml(ss, ((SP + 24) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        eax = readmeml(ss, ((SP + 28) & 0xFFFF));
        if (cpu_state.abrt)
            return 1;
        /* The 386 takes the upper half of ESP from the image it skips, as
           recorded on an 80386EX (SingleStepTests/80386, 66 61) */
        if ((cpu_s->cpu_type == CPU_386SX) || (cpu_s->cpu_type == CPU_386DX)) {
            uint16_t esp_high = readmemw(ss, ((SP + 14) & 0xFFFF));
            if (cpu_state.abrt)
                return 1;
            ESP = ((uint32_t) esp_high << 16) | SP;
        }
        SP += 32;
    }
    EDI = edi;
    ESI = esi;
    EBP = ebp;
    EBX = ebx;
    EDX = edx;
    ECX = ecx;
    EAX = eax;
    CLOCK_CYCLES((is486) ? 9 : 24);
    PREFETCH_RUN(24, 1, -1, 0, 7, 0, 0, 0);
    return 0;
}

static int
opPUSH_imm_w(uint32_t fetchdat)
{
    uint16_t val = getwordf();
    PUSH_W(val);
    CLOCK_CYCLES(2);
    PREFETCH_RUN(2, 3, -1, 0, 0, 1, 0, 0);
    return cpu_state.abrt;
}
static int
opPUSH_imm_l(UNUSED(uint32_t fetchdat))
{
    uint32_t val = getlong();
    if (cpu_state.abrt)
        return 1;
    PUSH_L(val);
    CLOCK_CYCLES(2);
    PREFETCH_RUN(2, 3, -1, 0, 0, 0, 1, 0);
    return cpu_state.abrt;
}

static int
opPUSH_imm_bw(uint32_t fetchdat)
{
    uint16_t tempw = getbytef();

    if (tempw & 0x80)
        tempw |= 0xFF00;
    PUSH_W(tempw);

    CLOCK_CYCLES(2);
    PREFETCH_RUN(2, 2, -1, 0, 0, 1, 0, 0);
    return cpu_state.abrt;
}
static int
opPUSH_imm_bl(uint32_t fetchdat)
{
    uint32_t templ = getbytef();

    if (templ & 0x80)
        templ |= 0xFFFFFF00;
    PUSH_L(templ);

    CLOCK_CYCLES(2);
    PREFETCH_RUN(2, 2, -1, 0, 0, 0, 1, 0);
    return cpu_state.abrt;
}

static int
opPOPW_a16(uint32_t fetchdat)
{
    uint32_t temp_esp = ESP;
    uint32_t new_esp;
    uint16_t temp;

    ILLEGAL_ON(fetchdat & 0x38); /*8F /1-/7*/

    temp = POP_W();
    if (cpu_state.abrt)
        return 1;

    cpu_state.pc++;
    cpu_mod = (fetchdat >> 6) & 3;
    cpu_reg = (fetchdat >> 3) & 7;
    cpu_rm  = fetchdat & 7;
    if (cpu_mod != 3) {
        fetch_ea_16_long(fetchdat);
        if (cpu_state.abrt) {
            ESP = temp_esp;
            return 1;
        }
    }
    if (cpu_mod == 3) {
        seteaw(temp);
    } else {
        new_esp = ESP;
        ESP     = temp_esp;
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        seteaw(temp);
        if (!cpu_state.abrt)
            ESP = new_esp;
    }

    if (is486) {
        CLOCK_CYCLES((cpu_mod == 3) ? 1 : 6);
    } else {
        CLOCK_CYCLES((cpu_mod == 3) ? 4 : 5);
    }
    PREFETCH_RUN((cpu_mod == 3) ? 4 : 5, 2, rmdat, 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
    return cpu_state.abrt;
}
static int
opPOPW_a32(uint32_t fetchdat)
{
    uint32_t temp_esp = ESP;
    uint32_t new_esp;
    uint16_t temp;

    ILLEGAL_ON(fetchdat & 0x38); /*8F /1-/7*/

    temp = POP_W();
    if (cpu_state.abrt)
        return 1;

    cpu_state.pc++;
    cpu_mod = (fetchdat >> 6) & 3;
    cpu_reg = (fetchdat >> 3) & 7;
    cpu_rm  = fetchdat & 7;
    if (cpu_mod != 3)
        fetch_ea_32_long(fetchdat);
    if (cpu_state.abrt) {
        ESP = temp_esp;
        return 1;
    }
    if (cpu_mod == 3) {
        seteaw(temp);
    } else {
        new_esp = ESP;
        ESP     = temp_esp;
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        seteaw(temp);
        if (!cpu_state.abrt)
            ESP = new_esp;
    }

    if (is486) {
        CLOCK_CYCLES((cpu_mod == 3) ? 1 : 6);
    } else {
        CLOCK_CYCLES((cpu_mod == 3) ? 4 : 5);
    }
    PREFETCH_RUN((cpu_mod == 3) ? 4 : 5, 2, rmdat, 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
    return cpu_state.abrt;
}

static int
opPOPL_a16(uint32_t fetchdat)
{
    uint32_t temp_esp = ESP;
    uint32_t new_esp;
    uint32_t temp;

    ILLEGAL_ON(fetchdat & 0x38); /*8F /1-/7*/

    temp = POP_L();
    if (cpu_state.abrt)
        return 1;

    cpu_state.pc++;
    cpu_mod = (fetchdat >> 6) & 3;
    cpu_reg = (fetchdat >> 3) & 7;
    cpu_rm  = fetchdat & 7;
    if (cpu_mod != 3) {
        fetch_ea_16_long(fetchdat);
        if (cpu_state.abrt) {
            ESP = temp_esp;
            return 1;
        }
    }
    if (cpu_mod == 3) {
        seteal(temp);
    } else {
        new_esp = ESP;
        ESP     = temp_esp;
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        seteal(temp);
        if (!cpu_state.abrt)
            ESP = new_esp;
    }

    if (is486) {
        CLOCK_CYCLES((cpu_mod == 3) ? 1 : 6);
    } else {
        CLOCK_CYCLES((cpu_mod == 3) ? 4 : 5);
    }
    PREFETCH_RUN((cpu_mod == 3) ? 4 : 5, 2, rmdat, 0, 1, 0, (cpu_mod == 3) ? 0 : 1, 0);
    return cpu_state.abrt;
}
static int
opPOPL_a32(uint32_t fetchdat)
{
    uint32_t temp_esp = ESP;
    uint32_t new_esp;
    uint32_t temp;

    ILLEGAL_ON(fetchdat & 0x38); /*8F /1-/7*/

    temp = POP_L();
    if (cpu_state.abrt)
        return 1;

    cpu_state.pc++;
    cpu_mod = (fetchdat >> 6) & 3;
    cpu_reg = (fetchdat >> 3) & 7;
    cpu_rm  = fetchdat & 7;
    if (cpu_mod != 3)
        fetch_ea_32_long(fetchdat);
    if (cpu_state.abrt) {
        ESP = temp_esp;
        return 1;
    }
    if (cpu_mod == 3) {
        seteal(temp);
    } else {
        new_esp = ESP;
        ESP     = temp_esp;
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        seteal(temp);
        if (!cpu_state.abrt)
            ESP = new_esp;
    }

    if (is486) {
        CLOCK_CYCLES((cpu_mod == 3) ? 1 : 6);
    } else {
        CLOCK_CYCLES((cpu_mod == 3) ? 4 : 5);
    }
    PREFETCH_RUN((cpu_mod == 3) ? 4 : 5, 2, rmdat, 0, 1, 0, (cpu_mod == 3) ? 0 : 1, 1);
    return cpu_state.abrt;
}

/* ENTER's accesses that are no push: whether n bytes from addr lie outside the
   limits of SS, with #SS(0) raised if so */
static __inline int
enter_limit_fault(uint32_t addr, uint32_t n)
{
    if ((addr >= cpu_state.seg_ss.limit_low) && (((uint64_t) addr + n - 1) <= cpu_state.seg_ss.limit_high))
        return 0;
    x86ss(NULL, 0);
    return 1;
}

static int
opENTER_w(uint32_t fetchdat)
{
    uint16_t offset;
    int      count;
    uint32_t tempEBP;
    uint32_t tempESP;
    uint32_t frame_ptr;
#ifndef IS_DYNAREC
    int reads        = 0;
    int writes       = 1;
    int instr_cycles = 0;
#endif
    uint16_t tempw;

    offset = getwordf();
    count  = (fetchdat >> 16) & 0x1f; /* The level, mod 32 */
    cpu_state.pc++;
    tempEBP = EBP;
    tempESP = ESP;

    PUSH_W(BP);
    if (cpu_state.abrt)
        return 1;
    /* The stack size picks SP or ESP, BP or EBP; the operand size the pushes */
    frame_ptr = stack32 ? ESP : SP;

    if (count > 0) {
        while (--count) {
            if (stack32)
                EBP -= 2;
            else
                BP -= 2;
            tempw = enter_limit_fault(stack32 ? EBP : BP, 2) ? 0 : readmemw(ss, stack32 ? EBP : BP);
            if (cpu_state.abrt) {
                ESP = tempESP;
                EBP = tempEBP;
                return 1;
            }
            PUSH_W(tempw);
            if (cpu_state.abrt) {
                ESP = tempESP;
                EBP = tempEBP;
                return 1;
            }
            CLOCK_CYCLES((is486) ? 3 : 4);
#ifndef IS_DYNAREC
            reads++;
            writes++;
            instr_cycles += (is486) ? 3 : 4;
#endif
        }
        PUSH_W(frame_ptr);
        if (cpu_state.abrt) {
            ESP = tempESP;
            EBP = tempEBP;
            return 1;
        }
        CLOCK_CYCLES((is486) ? 3 : 5);
#ifndef IS_DYNAREC
        writes++;
        instr_cycles += (is486) ? 3 : 5;
#endif
    }
    /* #SS(0) as well when there is no room for the variables */
    if (enter_limit_fault(stack32 ? (ESP - offset) : ((SP - offset) & 0xffff), 1)) {
        ESP = tempESP;
        EBP = tempEBP;
        return 1;
    }
    /* The operand size picks BP or EBP for the frame (the current SDM's
       ENTER, and Bochs; the 1999 book had the stack size pick it) */
    BP = frame_ptr;

    if (stack32)
        ESP -= offset;
    else
        SP -= offset;
    CLOCK_CYCLES((is486) ? 14 : 10);
#ifndef IS_DYNAREC
    instr_cycles += (is486) ? 14 : 10;
    PREFETCH_RUN(instr_cycles, 3, -1, reads, 0, writes, 0, 0);
#endif
    return 0;
}
static int
opENTER_l(uint32_t fetchdat)
{
    uint16_t offset;
    int      count;
    uint32_t tempEBP;
    uint32_t tempESP;
    uint32_t frame_ptr;
#ifndef IS_DYNAREC
    int reads        = 0;
    int writes       = 1;
    int instr_cycles = 0;
#endif
    uint32_t templ;

    offset = getwordf();
    count  = (fetchdat >> 16) & 0x1f; /* The level, mod 32 */
    cpu_state.pc++;
    tempEBP = EBP;
    tempESP = ESP;

    PUSH_L(EBP);
    if (cpu_state.abrt)
        return 1;
    /* The stack size picks SP or ESP, BP or EBP; the operand size the pushes.
       The frame is all of ESP on a 16-bit stack too */
    frame_ptr = ESP;

    if (count > 0) {
        while (--count) {
            if (stack32)
                EBP -= 4;
            else
                BP -= 4;
            templ = enter_limit_fault(stack32 ? EBP : BP, 4) ? 0 : readmeml(ss, stack32 ? EBP : BP);
            if (cpu_state.abrt) {
                ESP = tempESP;
                EBP = tempEBP;
                return 1;
            }
            PUSH_L(templ);
            if (cpu_state.abrt) {
                ESP = tempESP;
                EBP = tempEBP;
                return 1;
            }
            CLOCK_CYCLES((is486) ? 3 : 4);
#ifndef IS_DYNAREC
            reads++;
            writes++;
            instr_cycles += (is486) ? 3 : 4;
#endif
        }
        PUSH_L(frame_ptr);
        if (cpu_state.abrt) {
            ESP = tempESP;
            EBP = tempEBP;
            return 1;
        }
        CLOCK_CYCLES((is486) ? 3 : 5);
#ifndef IS_DYNAREC
        writes++;
        instr_cycles += (is486) ? 3 : 5;
#endif
    }
    /* #SS(0) as well when there is no room for the variables */
    if (enter_limit_fault(stack32 ? (ESP - offset) : ((SP - offset) & 0xffff), 1)) {
        ESP = tempESP;
        EBP = tempEBP;
        return 1;
    }
    /* The operand size picks BP or EBP for the frame (the current SDM's
       ENTER, and Bochs; the 1999 book had the stack size pick it) */
    EBP = frame_ptr;

    if (stack32)
        ESP -= offset;
    else
        SP -= offset;
    CLOCK_CYCLES((is486) ? 14 : 10);
#ifndef IS_DYNAREC
    instr_cycles += (is486) ? 14 : 10;
    PREFETCH_RUN(instr_cycles, 3, -1, reads, 0, writes, 0, 0);
#endif
    return 0;
}

static int
opLEAVE_w(UNUSED(uint32_t fetchdat))
{
    uint32_t tempESP = ESP;
    uint16_t temp;

    /* The stack size picks SP or ESP, the operand size the pop */
    if (stack32)
        ESP = EBP;
    else
        SP = BP;
    temp = POP_W();
    if (cpu_state.abrt) {
        ESP = tempESP;
        return 1;
    }
    BP = temp;

    CLOCK_CYCLES(4);
    PREFETCH_RUN(4, 1, -1, 1, 0, 0, 0, 0);
    return 0;
}
static int
opLEAVE_l(UNUSED(uint32_t fetchdat))
{
    uint32_t tempESP = ESP;
    uint32_t temp;

    /* The stack size picks SP or ESP, the operand size the pop */
    if (stack32)
        ESP = EBP;
    else
        SP = BP;
    temp = POP_L();
    if (cpu_state.abrt) {
        ESP = tempESP;
        return 1;
    }
    EBP = temp;

    CLOCK_CYCLES(4);
    PREFETCH_RUN(4, 1, -1, 0, 1, 0, 0, 0);
    return 0;
}

#define PUSH_SEG_OPS(seg)                          \
    static int opPUSH_##seg##_w(UNUSED(uint32_t fetchdat)) \
    {                                              \
        PUSH_W(seg);                               \
        CLOCK_CYCLES(2);                           \
        PREFETCH_RUN(2, 1, -1, 0, 0, 1, 0, 0);     \
        return cpu_state.abrt;                     \
    }                                              \
    static int opPUSH_##seg##_l(UNUSED(uint32_t fetchdat)) \
    {                                              \
        PUSH_L(seg);                               \
        CLOCK_CYCLES(2);                           \
        PREFETCH_RUN(2, 1, -1, 0, 0, 0, 1, 0);     \
        return cpu_state.abrt;                     \
    }

#define POP_SEG_OPS(seg, realseg)                          \
    static int opPOP_##seg##_w(UNUSED(uint32_t fetchdat))  \
    {                                                      \
        uint16_t temp_seg;                                 \
        uint32_t temp_esp = ESP;                           \
        temp_seg          = POP_W();                       \
        if (cpu_state.abrt)                                \
            return 1;                                      \
        op_loadseg(temp_seg, realseg);                     \
        if (cpu_state.abrt)                                \
            ESP = temp_esp;                                \
        CLOCK_CYCLES(is486 ? 3 : 7);                       \
        PREFETCH_RUN(is486 ? 3 : 7, 1, -1, 0, 0, 1, 0, 0); \
        return cpu_state.abrt;                             \
    }                                                      \
    static int opPOP_##seg##_l(UNUSED(uint32_t fetchdat))  \
    {                                                      \
        uint32_t temp_seg;                                 \
        uint32_t temp_esp = ESP;                           \
        temp_seg          = POP_L();                       \
        if (cpu_state.abrt)                                \
            return 1;                                      \
        op_loadseg(temp_seg & 0xffff, realseg);            \
        if (cpu_state.abrt)                                \
            ESP = temp_esp;                                \
        CLOCK_CYCLES(is486 ? 3 : 7);                       \
        PREFETCH_RUN(is486 ? 3 : 7, 1, -1, 0, 0, 1, 0, 0); \
        return cpu_state.abrt;                             \
    }

PUSH_SEG_OPS(CS)
PUSH_SEG_OPS(DS)
PUSH_SEG_OPS(ES)
PUSH_SEG_OPS(FS)
PUSH_SEG_OPS(GS)
PUSH_SEG_OPS(SS)
POP_SEG_OPS(DS, &cpu_state.seg_ds)
POP_SEG_OPS(ES, &cpu_state.seg_es)
POP_SEG_OPS(FS, &cpu_state.seg_fs)
POP_SEG_OPS(GS, &cpu_state.seg_gs)

/* A Pentium raises only SP when POP SS goes from a 32-bit to a 16-bit stack
   (Pentium Developer's Manual, Volume 3, 1995, POP, Notes). The Pentium
   OverDrive for 486 boards behaves like the Pentium (its data sheet, 7.1). For
   other types no source was found, they are left as they were. */
static __inline void
pop_ss_keep_esp_high(uint32_t old_esp)
{
    if (!stack32 && (cpu_is_p5() || (cpu_s->cpu_type == CPU_P24T)))
        ESP = (old_esp & 0xffff0000) | SP;
}

static int
opPOP_SS_w(uint32_t fetchdat)
{
    uint16_t temp_seg;
    uint32_t temp_esp = ESP;
    temp_seg          = POP_W();
    if (cpu_state.abrt)
        return 1;
    op_loadseg(temp_seg, &cpu_state.seg_ss);
    if (cpu_state.abrt) {
        ESP = temp_esp;
        return 1;
    }
    pop_ss_keep_esp_high(temp_esp);
    CLOCK_CYCLES(is486 ? 3 : 7);
    PREFETCH_RUN(is486 ? 3 : 7, 1, -1, 0, 0, 1, 0, 0);

    cpu_state.oldpc  = cpu_state.pc;
    cpu_state.op32   = use32;
    cpu_state.ssegs  = 0;
    cpu_state.ea_seg = &cpu_state.seg_ds;
    fetchdat         = fastreadl(cs + cpu_state.pc);
    cpu_state.pc++;
    if (cpu_state.abrt)
        return 1;
#ifdef OPS_286_386
    x86_2386_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
#else
    x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
#endif

    return 1;
}
static int
opPOP_SS_l(uint32_t fetchdat)
{
    uint32_t temp_seg;
    uint32_t temp_esp = ESP;
    temp_seg          = POP_L();
    if (cpu_state.abrt)
        return 1;
    op_loadseg(temp_seg & 0xffff, &cpu_state.seg_ss);
    if (cpu_state.abrt) {
        ESP = temp_esp;
        return 1;
    }
    pop_ss_keep_esp_high(temp_esp);
    CLOCK_CYCLES(is486 ? 3 : 7);
    PREFETCH_RUN(is486 ? 3 : 7, 1, -1, 0, 0, 1, 0, 0);

    cpu_state.oldpc  = cpu_state.pc;
    cpu_state.op32   = use32;
    cpu_state.ssegs  = 0;
    cpu_state.ea_seg = &cpu_state.seg_ds;
    fetchdat         = fastreadl(cs + cpu_state.pc);
    cpu_state.pc++;
    if (cpu_state.abrt)
        return 1;
#ifdef OPS_286_386
    x86_2386_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
#else
    x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
#endif

    return 1;
}
