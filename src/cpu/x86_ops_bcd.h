static int
opAAA(UNUSED(uint32_t fetchdat))
{
    flags_rebuild();
    if ((cpu_state.flags & A_FLAG) || ((AL & 0xF) > 9)) {
        /* On 286, it's indeed AX - behavior difference from 808x. */
        AX += 6;
        AH++;
        cpu_state.flags |= (A_FLAG | C_FLAG);
    } else
        cpu_state.flags &= ~(A_FLAG | C_FLAG);
    AL &= 0xF;
    CLOCK_CYCLES(is486 ? 3 : 4);
    PREFETCH_RUN(is486 ? 3 : 4, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opAAD(uint32_t fetchdat)
{
    int      base = getbytef();
    uint16_t sum;

    if (!cpu_isintel && (cpu_s->cpu_type != CPU_Cx5x86))
        base = 10;
    sum = (uint8_t) (AH * base) + AL;
    AX  = (uint8_t) sum;
    setznp8(AL);
    /* The Cx5x86 reports carry from the final byte addition. */
    if ((cpu_s->cpu_type == CPU_Cx5x86) && (sum & 0x100)) {
        flags_rebuild();
        cpu_state.flags |= C_FLAG;
    }
    CLOCK_CYCLES((is486) ? 14 : 19);
    PREFETCH_RUN(is486 ? 14 : 19, 2, -1, 0, 0, 0, 0, 0);
    return 0;
}

/* 18 clocks on the P5 core, as the recompiler's Pentium timing charges. A
   block's first passes run here: a different count makes AAM timing loops,
   such as MR BIOS's CPU clock measurement, disagree with themselves. */
#define AAM_CYCLES (((cpu_s->cpu_type == CPU_P24T) || (cpu_s->cpu_type == CPU_PENTIUM) || \
                     (cpu_s->cpu_type == CPU_PENTIUMMMX)) ? 18 : (is486 ? 15 : 17))

static int
opAAM(uint32_t fetchdat)
{
    int base = getbytef();

    if (!cpu_isintel && (cpu_s->cpu_type != CPU_Cx5x86))
        base = 10;
    else if (!base) {
        /* A division by zero, like DIV: #DE. */
        x86_int(0);
        return 1;
    }
    AH = AL / base;
    AL %= base;
    setznp8(AL);
    CLOCK_CYCLES(AAM_CYCLES);
    PREFETCH_RUN(AAM_CYCLES, 2, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opAAS(UNUSED(uint32_t fetchdat))
{
    flags_rebuild();
    if ((cpu_state.flags & A_FLAG) || ((AL & 0xF) > 9)) {
        /* On 286, it's indeed AX - behavior difference from 808x. */
        AX -= 6;
        AH--;
        cpu_state.flags |= (A_FLAG | C_FLAG);
    } else
        cpu_state.flags &= ~(A_FLAG | C_FLAG);
    AL &= 0xF;
    CLOCK_CYCLES(is486 ? 3 : 4);
    PREFETCH_RUN(is486 ? 3 : 4, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opDAA(UNUSED(uint32_t fetchdat))
{
    uint16_t tempw;
    uint16_t old_AL;
    uint16_t old_CF;
    uint16_t old_OF;

    flags_rebuild();
    old_AL = AL;
    old_OF = cpu_state.flags & V_FLAG;
    old_CF = cpu_state.flags & C_FLAG;
    cpu_state.flags &= ~C_FLAG;

    if (((AL & 0xf) > 9) || (cpu_state.flags & A_FLAG)) {
        int tempi = ((uint16_t) AL) + 6;
        AL += 6;
        if (old_CF || (tempi & 0x100))
            cpu_state.flags |= C_FLAG;
        cpu_state.flags |= A_FLAG;
    } else
        cpu_state.flags &= ~A_FLAG;

    if ((old_AL > 0x99) || old_CF) {
        AL += 0x60;
        cpu_state.flags |= C_FLAG;
    } else
        cpu_state.flags &= ~C_FLAG;

    tempw = cpu_state.flags & (C_FLAG | A_FLAG);
    setznp8(AL);
    flags_rebuild();
    cpu_state.flags = (cpu_state.flags & ~(C_FLAG | A_FLAG)) | tempw;
    /* Cyrix books: OF is unchanged (Intel: undefined) */
    if (cpu_iscyrix)
        cpu_state.flags = (cpu_state.flags & ~V_FLAG) | old_OF;
    CLOCK_CYCLES(4);
    PREFETCH_RUN(4, 1, -1, 0, 0, 0, 0, 0);

    return 0;
}

static int
opDAS(UNUSED(uint32_t fetchdat))
{
    uint16_t tempw;
    uint16_t old_AL;
    uint16_t old_CF;
    uint16_t old_OF;

    flags_rebuild();
    old_AL = AL;
    old_OF = cpu_state.flags & V_FLAG;
    old_CF = cpu_state.flags & C_FLAG;
    cpu_state.flags &= ~C_FLAG;

    if (((AL & 0xf) > 9) || (cpu_state.flags & A_FLAG)) {
        int tempi = ((uint16_t) AL) - 6;
        AL -= 6;
        if (old_CF || (tempi & 0x100))
            cpu_state.flags |= C_FLAG;
        cpu_state.flags |= A_FLAG;
    } else
        cpu_state.flags &= ~A_FLAG;

    if ((old_AL > 0x99) || old_CF) {
        AL -= 0x60;
        cpu_state.flags |= C_FLAG;
    }

    tempw = cpu_state.flags & (C_FLAG | A_FLAG);
    setznp8(AL);
    flags_rebuild();
    cpu_state.flags = (cpu_state.flags & ~(C_FLAG | A_FLAG)) | tempw;
    /* Cyrix books: OF is unchanged (Intel: undefined) */
    if (cpu_iscyrix)
        cpu_state.flags = (cpu_state.flags & ~V_FLAG) | old_OF;
    CLOCK_CYCLES(4);
    PREFETCH_RUN(4, 1, -1, 0, 0, 0, 0, 0);

    return 0;
}
