#include "x86_interrupt.h"

static int
opCBW(UNUSED(uint32_t fetchdat))
{
    AH = (AL & 0x80) ? 0xff : 0;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opCWDE(UNUSED(uint32_t fetchdat))
{
    EAX = (AX & 0x8000) ? (0xffff0000 | AX) : AX;
    CLOCK_CYCLES(3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opCWD(UNUSED(uint32_t fetchdat))
{
    DX = (AX & 0x8000) ? 0xFFFF : 0;
    CLOCK_CYCLES(2);
    PREFETCH_RUN(2, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}
static int
opCDQ(UNUSED(uint32_t fetchdat))
{
    EDX = (EAX & 0x80000000) ? 0xffffffff : 0;
    CLOCK_CYCLES(2);
    PREFETCH_RUN(2, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opNOP(UNUSED(uint32_t fetchdat))
{
    CLOCK_CYCLES((is486) ? 1 : 3);
    PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opSETALC(UNUSED(uint32_t fetchdat))
{
    AL = (CF_SET()) ? 0xff : 0;
    CLOCK_CYCLES(timing_rr);
    PREFETCH_RUN(timing_rr, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opF6_a16(uint32_t fetchdat)
{
    int      tempws  = 0;
    int      tempws2 = 0;
    uint16_t tempw   = 0;
    uint16_t src16;
    uint8_t  src;
    uint8_t  dst;
    int8_t   temps;

    fetch_ea_16(fetchdat);
    if (cpu_mod != 3) {
        SEG_CHECK_READ(cpu_state.ea_seg);
        CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr);
    }
    dst = geteab();
    if (cpu_state.abrt)
        return 1;
    switch (fetchdat & 0x38) {
        case 0x00: /*TEST b,#8*/
        case 0x08:
            src = readmemb_fetch(cs, cpu_state.pc);
            cpu_state.pc++;
            if (cpu_state.abrt)
                return 1;
            setznp8(src & dst);
            if (is486) {
                CLOCK_CYCLES((cpu_mod == 3) ? 1 : 2);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 3, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x10: /*NOT b*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteab(~dst);
            if (cpu_state.abrt)
                return 1;
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
            break;
        case 0x18: /*NEG b*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteab(0 - dst);
            if (cpu_state.abrt)
                return 1;
            setsub8(0, dst);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
            break;
        case 0x20: /*MUL AL,b*/
            AX = AL * dst;
            flags_rebuild_zpna();
            if (AH)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(13);
            PREFETCH_RUN(13, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x28: /*IMUL AL,b*/
            tempws = (int) ((int8_t) AL) * (int) ((int8_t) dst);
            AX     = tempws & 0xffff;
            flags_rebuild_zpna();
            if (((int16_t) AX >> 7) != 0 && ((int16_t) AX >> 7) != -1)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(14);
            PREFETCH_RUN(14, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x30: /*DIV AL,b*/
            src16 = AX;
            if (dst)
                tempw = src16 / dst;
            if (dst && !(tempw & 0xff00)) {
                AH = src16 % dst;
                AL = (src16 / dst) & 0xff;
                if (!cpu_iscyrix && !is6117) {
                    flags_extract();
                    cpu_state.flags |= 0x8D5; /*Not a Cyrix*/
                    cpu_state.flags &= ~1;
                }
            } else {
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES((is486 && !cpu_iscyrix) ? 16 : 14);
            PREFETCH_RUN((is486 && !cpu_iscyrix) ? 16 : 14, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x38: /*IDIV AL,b*/
            tempws = (int) (int16_t) AX;
            if (dst != 0)
                tempws2 = tempws / (int) ((int8_t) dst);
            temps = tempws2 & 0xff;
            if (dst && ((int) temps == tempws2)) {
                AH = (tempws % (int) ((int8_t) dst)) & 0xff;
                AL = tempws2 & 0xff;
                if (!cpu_iscyrix && !is6117) {
                    flags_extract();
                    cpu_state.flags |= 0x8D5; /*Not a Cyrix*/
                    cpu_state.flags &= ~1;
                }
            } else {
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES(19);
            PREFETCH_RUN(19, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;

        default:
            x86illegal();
            return 1;
    }
    return 0;
}
static int
opF6_a32(uint32_t fetchdat)
{
    int      tempws  = 0;
    int      tempws2 = 0;
    uint16_t tempw   = 0;
    uint16_t src16;
    uint8_t  src;
    uint8_t  dst;
    int8_t   temps;

    fetch_ea_32(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_READ(cpu_state.ea_seg);
    dst = geteab();
    if (cpu_state.abrt)
        return 1;
    switch (fetchdat & 0x38) {
        case 0x00: /*TEST b,#8*/
        case 0x08:
            src = readmemb_fetch(cs, cpu_state.pc);
            cpu_state.pc++;
            if (cpu_state.abrt)
                return 1;
            setznp8(src & dst);
            if (is486) {
                CLOCK_CYCLES((cpu_mod == 3) ? 1 : 2);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 3, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x10: /*NOT b*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteab(~dst);
            if (cpu_state.abrt)
                return 1;
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
            break;
        case 0x18: /*NEG b*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteab(0 - dst);
            if (cpu_state.abrt)
                return 1;
            setsub8(0, dst);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
            break;
        case 0x20: /*MUL AL,b*/
            AX = AL * dst;
            flags_rebuild_zpna();
            if (AH)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(13);
            PREFETCH_RUN(13, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x28: /*IMUL AL,b*/
            tempws = (int) ((int8_t) AL) * (int) ((int8_t) dst);
            AX     = tempws & 0xffff;
            flags_rebuild_zpna();
            if (((int16_t) AX >> 7) != 0 && ((int16_t) AX >> 7) != -1)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(14);
            PREFETCH_RUN(14, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x30: /*DIV AL,b*/
            src16 = AX;
            if (dst)
                tempw = src16 / dst;
            if (dst && !(tempw & 0xff00)) {
                AH = src16 % dst;
                AL = (src16 / dst) & 0xff;
                if (!cpu_iscyrix && !is6117) {
                    flags_extract();
                    cpu_state.flags |= 0x8D5; /*Not a Cyrix*/
                    cpu_state.flags &= ~1;
                }
            } else {
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES((is486 && !cpu_iscyrix) ? 16 : 14);
            PREFETCH_RUN((is486 && !cpu_iscyrix) ? 16 : 14, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x38: /*IDIV AL,b*/
            tempws = (int) (int16_t) AX;
            if (dst != 0)
                tempws2 = tempws / (int) ((int8_t) dst);
            temps = tempws2 & 0xff;
            if (dst && ((int) temps == tempws2)) {
                AH = (tempws % (int) ((int8_t) dst)) & 0xff;
                AL = tempws2 & 0xff;
                if (!cpu_iscyrix && !is6117) {
                    flags_extract();
                    cpu_state.flags |= 0x8D5; /*Not a Cyrix*/
                    cpu_state.flags &= ~1;
                }
            } else {
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES(19);
            PREFETCH_RUN(19, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;

        default:
            x86illegal();
            return 1;
    }
    return 0;
}

static int
opF7_w_a16(uint32_t fetchdat)
{
    uint32_t templ;
    uint32_t templ2 = 0;
    int32_t  tempws;
    int64_t  tempws2 = 0;
    uint16_t src;
    uint16_t dst;

    fetch_ea_16(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_READ(cpu_state.ea_seg);
    dst = geteaw();
    if (cpu_state.abrt)
        return 1;
    switch (fetchdat & 0x38) {
        case 0x00: /*TEST w*/
        case 0x08:
            src = getword();
            if (cpu_state.abrt)
                return 1;
            setznp16(src & dst);
            if (is486) {
                CLOCK_CYCLES((cpu_mod == 3) ? 1 : 2);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 4, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x10: /*NOT w*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteaw(~dst);
            if (cpu_state.abrt)
                return 1;
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
            break;
        case 0x18: /*NEG w*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteaw(0 - dst);
            if (cpu_state.abrt)
                return 1;
            setsub16(0, dst);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
            break;
        case 0x20: /*MUL AX,w*/
            templ = (uint32_t) AX * dst;
            AX    = templ & 0xFFFF;
            DX    = templ >> 16;
            flags_rebuild();
            if (DX)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(21);
            PREFETCH_RUN(21, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x28: /*IMUL AX,w*/
            templ = (int) ((int16_t) AX) * (int) ((int16_t) dst);
            AX    = templ & 0xFFFF;
            DX    = templ >> 16;
            flags_rebuild();
            if (((int32_t) templ >> 15) != 0 && ((int32_t) templ >> 15) != -1)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(22);
            PREFETCH_RUN(22, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x30: /*DIV AX,w*/
            templ = ((uint32_t) DX << 16) | AX;
            if (dst)
                templ2 = templ / dst;
            if (dst && !(templ2 & 0xffff0000)) {
                DX = templ % dst;
                AX = (templ / dst) & 0xffff;
                if (!cpu_iscyrix && !is6117)
                    setznp16(AX); /*Not a Cyrix*/
            } else {
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES((is486 && !cpu_iscyrix) ? 24 : 22);
            PREFETCH_RUN((is486 && !cpu_iscyrix) ? 24 : 22, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;
        case 0x38: /*IDIV AX,w*/
            tempws = (int32_t) (((uint32_t) DX << 16) | AX);
            if (dst)
                tempws2 = (int64_t) tempws / (int16_t) dst;
            /* Keep the quotient wide until the architectural range check:
               80000000h / -1 must #DE, without overflowing host arithmetic. */
            if ((dst != 0) && (tempws2 >= -32768) && (tempws2 <= 32767)) {
                DX = tempws % (int) ((int16_t) dst);
                AX = tempws2 & 0xffff;
                if (!cpu_iscyrix && !is6117)
                    setznp16(AX); /*Not a Cyrix*/
            } else {
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES(27);
            PREFETCH_RUN(27, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 0);
            break;

        default:
            x86illegal();
            return 1;
    }
    return 0;
}
static int
opF7_w_a32(uint32_t fetchdat)
{
    uint32_t templ;
    uint32_t templ2 = 0;
    int32_t  tempws;
    int64_t  tempws2 = 0;
    uint16_t src;
    uint16_t dst;

    fetch_ea_32(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_READ(cpu_state.ea_seg);
    dst = geteaw();
    if (cpu_state.abrt)
        return 1;
    switch (fetchdat & 0x38) {
        case 0x00: /*TEST w*/
        case 0x08:
            src = getword();
            if (cpu_state.abrt)
                return 1;
            setznp16(src & dst);
            if (is486) {
                CLOCK_CYCLES((cpu_mod == 3) ? 1 : 2);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 4, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x10: /*NOT w*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteaw(~dst);
            if (cpu_state.abrt)
                return 1;
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
            break;
        case 0x18: /*NEG w*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteaw(0 - dst);
            if (cpu_state.abrt)
                return 1;
            setsub16(0, dst);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mm);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
            break;
        case 0x20: /*MUL AX,w*/
            templ = (uint32_t) AX * dst;
            AX    = templ & 0xFFFF;
            DX    = templ >> 16;
            flags_rebuild();
            if (DX)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(21);
            PREFETCH_RUN(21, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x28: /*IMUL AX,w*/
            templ = (int) ((int16_t) AX) * (int) ((int16_t) dst);
            AX    = templ & 0xFFFF;
            DX    = templ >> 16;
            flags_rebuild();
            if (((int32_t) templ >> 15) != 0 && ((int32_t) templ >> 15) != -1)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(22);
            PREFETCH_RUN(22, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x30: /*DIV AX,w*/
            templ = ((uint32_t) DX << 16) | AX;
            if (dst)
                templ2 = templ / dst;
            if (dst && !(templ2 & 0xffff0000)) {
                DX = templ % dst;
                AX = (templ / dst) & 0xffff;
                if (!cpu_iscyrix && !is6117)
                    setznp16(AX); /*Not a Cyrix*/
            } else {
                //                        fatal("DIVw BY 0 %04X:%04X %i\n",cs>>4,pc,ins);
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES((is486 && !cpu_iscyrix) ? 24 : 22);
            PREFETCH_RUN((is486 && !cpu_iscyrix) ? 24 : 22, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;
        case 0x38: /*IDIV AX,w*/
            tempws = (int32_t) (((uint32_t) DX << 16) | AX);
            if (dst)
                tempws2 = (int64_t) tempws / (int16_t) dst;
            /* Keep the quotient wide until the architectural range check:
               80000000h / -1 must #DE, without overflowing host arithmetic. */
            if ((dst != 0) && (tempws2 >= -32768) && (tempws2 <= 32767)) {
                DX = tempws % (int) ((int16_t) dst);
                AX = tempws2 & 0xffff;
                if (!cpu_iscyrix && !is6117)
                    setznp16(AX); /*Not a Cyrix*/
            } else {
                x86_int(0);
                return 1;
            }
            CLOCK_CYCLES(27);
            PREFETCH_RUN(27, 2, fetchdat, (cpu_mod == 3) ? 0 : 1, 0, 0, 0, 1);
            break;

        default:
            x86illegal();
            return 1;
    }
    return 0;
}

static int
opF7_l_a16(uint32_t fetchdat)
{
    uint64_t temp64;
    uint32_t src;
    uint32_t dst;

    fetch_ea_16(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_READ(cpu_state.ea_seg);
    dst = geteal();
    if (cpu_state.abrt)
        return 1;

    switch (fetchdat & 0x38) {
        case 0x00: /*TEST l*/
        case 0x08:
            src = getlong();
            if (cpu_state.abrt)
                return 1;
            setznp32(src & dst);
            if (is486) {
                CLOCK_CYCLES((cpu_mod == 3) ? 1 : 2);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 5, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 0);
            break;
        case 0x10: /*NOT l*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteal(~dst);
            if (cpu_state.abrt)
                return 1;
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mml);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0);
            break;
        case 0x18: /*NEG l*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteal(0 - dst);
            if (cpu_state.abrt)
                return 1;
            setsub32(0, dst);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mml);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0);
            break;
        case 0x20: /*MUL EAX,l*/
            temp64 = (uint64_t) EAX * (uint64_t) dst;
            EAX    = temp64 & 0xffffffff;
            EDX    = temp64 >> 32;
            flags_rebuild();
            if (EDX)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(21);
            PREFETCH_RUN(21, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 0);
            break;
        case 0x28: /*IMUL EAX,l*/
            temp64 = (int64_t) (int32_t) EAX * (int64_t) (int32_t) dst;
            EAX    = temp64 & 0xffffffff;
            EDX    = temp64 >> 32;
            flags_rebuild();
            if (((int64_t) temp64 >> 31) != 0 && ((int64_t) temp64 >> 31) != -1)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(38);
            PREFETCH_RUN(38, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 0);
            break;
        case 0x30: /*DIV EAX,l*/
            if (divl(dst))
                return 1;
            if (!cpu_iscyrix && !is6117)
                setznp32(EAX); /*Not a Cyrix*/
            CLOCK_CYCLES((is486) ? 40 : 38);
            PREFETCH_RUN(is486 ? 40 : 38, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 0);
            break;
        case 0x38: /*IDIV EAX,l*/
            if (idivl((int32_t) dst))
                return 1;
            if (!cpu_iscyrix && !is6117)
                setznp32(EAX); /*Not a Cyrix*/
            CLOCK_CYCLES(43);
            PREFETCH_RUN(43, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 0);
            break;

        default:
            x86illegal();
            return 1;
    }
    return 0;
}
static int
opF7_l_a32(uint32_t fetchdat)
{
    uint64_t temp64;
    uint32_t src;
    uint32_t dst;

    fetch_ea_32(fetchdat);
    if (cpu_mod != 3)
        SEG_CHECK_READ(cpu_state.ea_seg);
    dst = geteal();
    if (cpu_state.abrt)
        return 1;

    switch (fetchdat & 0x38) {
        case 0x00: /*TEST l*/
        case 0x08:
            src = getlong();
            if (cpu_state.abrt)
                return 1;
            setznp32(src & dst);
            if (is486) {
                CLOCK_CYCLES((cpu_mod == 3) ? 1 : 2);
            } else {
                CLOCK_CYCLES((cpu_mod == 3) ? 2 : 5);
            }
            PREFETCH_RUN((cpu_mod == 3) ? 2 : 5, 5, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 1);
            break;
        case 0x10: /*NOT l*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteal(~dst);
            if (cpu_state.abrt)
                return 1;
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mml);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 1);
            break;
        case 0x18: /*NEG l*/
            if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
            seteal(0 - dst);
            if (cpu_state.abrt)
                return 1;
            setsub32(0, dst);
            CLOCK_CYCLES((cpu_mod == 3) ? timing_rr : timing_mml);
            PREFETCH_RUN((cpu_mod == 3) ? timing_rr : timing_mm, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 1);
            break;
        case 0x20: /*MUL EAX,l*/
            temp64 = (uint64_t) EAX * (uint64_t) dst;
            EAX    = temp64 & 0xffffffff;
            EDX    = temp64 >> 32;
            flags_rebuild();
            if (EDX)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(21);
            PREFETCH_RUN(21, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 1);
            break;
        case 0x28: /*IMUL EAX,l*/
            temp64 = (int64_t) (int32_t) EAX * (int64_t) (int32_t) dst;
            EAX    = temp64 & 0xffffffff;
            EDX    = temp64 >> 32;
            flags_rebuild();
            if (((int64_t) temp64 >> 31) != 0 && ((int64_t) temp64 >> 31) != -1)
                cpu_state.flags |= (C_FLAG | V_FLAG);
            else
                cpu_state.flags &= ~(C_FLAG | V_FLAG);
            CLOCK_CYCLES(38);
            PREFETCH_RUN(38, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 1);
            break;
        case 0x30: /*DIV EAX,l*/
            if (divl(dst))
                return 1;
            if (!cpu_iscyrix && !is6117)
                setznp32(EAX); /*Not a Cyrix*/
            CLOCK_CYCLES((is486) ? 40 : 38);
            PREFETCH_RUN(is486 ? 40 : 38, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 1);
            break;
        case 0x38: /*IDIV EAX,l*/
            if (idivl((int32_t) dst))
                return 1;
            if (!cpu_iscyrix && !is6117)
                setznp32(EAX); /*Not a Cyrix*/
            CLOCK_CYCLES(43);
            PREFETCH_RUN(43, 2, fetchdat, 0, (cpu_mod == 3) ? 0 : 1, 0, 0, 1);
            break;

        default:
            x86illegal();
            return 1;
    }
    return 0;
}

static int
opHLT(UNUSED(uint32_t fetchdat))
{
    if ((CPL || (cpu_state.eflags & VM_FLAG)) && (cr0 & 1)) {
        x86gpf(NULL, 0);
        return 1;
    }
    if (smi_line)
        enter_smm_check(1);
    else if (!((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending())) {
        CLOCK_CYCLES_ALWAYS(100);
        if (!((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending())) {
            cpu_state.pc--;
            cpu_halted = 1; /* an interrupt taken here returns past the HLT */
            if (hlt_hook)
                hlt_hook(hlt_hook_priv);
        }
    } else {
        CLOCK_CYCLES(5);
    }

    CPU_BLOCK_END();
    PREFETCH_RUN(100, 1, -1, 0, 0, 0, 0, 0);

    if (hlt_reset_pending)
        softresetx86();

    return 0;
}

#ifdef OPS_286_386
static int
opLOCK(uint32_t fetchdat)
{
    int legal;
    fetchdat = fastreadl_fetch(cs + cpu_state.pc);
    if (cpu_state.abrt)
        return 0;
    cpu_state.pc++;

    /* Prefixes after this one test the byte that follows them, too */
    in_lock = 1;
    legal   = is_lock_legal(fetchdat);

    ILLEGAL_ON(legal == 0);

    /* The 80286 locks any instruction, but in protected mode only at a
       CPL no greater than IOPL: "#GP(0) if the current privilege level is
       bigger (less privileged) than the I/O privilege level" (80286 PRM,
       LOCK) */
    if (!is386 && (msw & 1) && (CPL > ((cpu_state.flags >> 12) & 3))) {
        x86gpf(NULL, 0);
        return 1;
    }

    CLOCK_CYCLES(4);
    PREFETCH_PREFIX();
    return x86_2386_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
}
#else
static int
opLOCK(uint32_t fetchdat)
{
    uint32_t pc = cpu_state.pc;
    uint8_t  opcode;
    int      is_0f = 0;
    int      legal = 0;

    fetchdat = fastreadl(cs + cpu_state.pc);
    if (cpu_state.abrt)
        return 0;

    /* The 80286 (here with the interpreter overridden) locks any instruction,
       but in protected mode only at a CPL no greater than IOPL. */
    if (!is386) {
        cpu_state.pc++;

        if ((msw & 1) && (CPL > ((cpu_state.flags >> 12) & 3))) {
            x86gpf(NULL, 0);
            return 1;
        }

        CLOCK_CYCLES(4);
        PREFETCH_PREFIX();
        return x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
    }

    /* Past any prefixes after the LOCK to the opcode it applies to */
    opcode = fetchdat & 0xff;
    while ((pc - cpu_state.pc) < 14) {
        if ((opcode != 0x26) && (opcode != 0x2e) && (opcode != 0x36) && (opcode != 0x3e) && (opcode != 0x64) &&
            (opcode != 0x65) && (opcode != 0x66) && (opcode != 0x67) && (opcode != 0xf0) && (opcode != 0xf2) && (opcode != 0xf3))
            break;
        opcode = fastreadb(cs + ++pc);
        if (cpu_state.abrt)
            return 0;
    }
    if (opcode == 0x0f) {
        is_0f  = 1;
        opcode = fastreadb(cs + ++pc);
        if (cpu_state.abrt)
            return 0;
    }
    if (x86_lock_opcode(is_0f, opcode)) {
        legal = x86_lock_legal(is_0f, opcode, fastreadb(cs + pc + 1));
        if (cpu_state.abrt)
            return 0;
    }
    cpu_state.pc++;

    ILLEGAL_ON(!legal);

    CLOCK_CYCLES(4);
    PREFETCH_PREFIX();
    return x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
}
#endif

static int
opBOUND_w_a16(uint32_t fetchdat)
{
    int16_t low;
    int16_t high;

    fetch_ea_16(fetchdat);
    ILLEGAL_ON(cpu_mod == 3);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(4);
#ifndef OPS_286_386
    {
        const uint32_t lin = easeg + cpu_state.eaaddr;
        if (eal_r && ((lin & 1) == 0) && ((lin & 0xfff) <= 0xffc)) {
            const int16_t *p = (const int16_t *) eal_r;
            low              = p[0];
            high             = p[1];
        } else {
            low  = (int16_t) readmemw(easeg, cpu_state.eaaddr);
            high = (int16_t) readmemw(easeg, cpu_state.eaaddr + 2);
        }
    }
#else
    low  = geteaw();
    high = readmemw(easeg, cpu_state.eaaddr + 2);
#endif
    if (cpu_state.abrt)
        return 1;

    if (((int16_t) cpu_state.regs[cpu_reg].w < low) || ((int16_t) cpu_state.regs[cpu_reg].w > high)) {
        x86_int(5);
        return 1;
    }

    CLOCK_CYCLES(is486 ? 7 : 10);
    PREFETCH_RUN(is486 ? 7 : 10, 2, fetchdat, 2, 0, 0, 0, 0);
    return 0;
}
static int
opBOUND_w_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int16_t           low;
    int16_t           high;

    fetch_ea_32(fetchdat);
    ILLEGAL_ON(cpu_mod == 3);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(4);
#ifndef OPS_286_386
    {
        const uint32_t lin = easeg + cpu_state.eaaddr;
        if (eal_r && ((lin & 1) == 0) && ((lin & 0xfff) <= 0xffc)) {
            const int16_t *p = (const int16_t *) eal_r;
            low              = p[0];
            high             = p[1];
        } else {
            low  = (int16_t) readmemw(easeg, cpu_state.eaaddr);
            high = (int16_t) readmemw(easeg, cpu_state.eaaddr + 2);
        }
    }
#else
    low  = geteaw();
    high = readmemw(easeg, cpu_state.eaaddr + 2);
#endif
    if (cpu_state.abrt)
        return 1;

    if (((int16_t) cpu_state.regs[cpu_reg].w < low) || ((int16_t) cpu_state.regs[cpu_reg].w > high)) {
        x86_int(5);
        return 1;
    }

    CLOCK_CYCLES(is486 ? 7 : 10);
    PREFETCH_RUN(is486 ? 7 : 10, 2, fetchdat, 2, 0, 0, 0, 1);
    return 0;
}

static int
opBOUND_l_a16(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           low;
    int32_t           high;

    fetch_ea_16(fetchdat);
    ILLEGAL_ON(cpu_mod == 3);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(8);
#ifndef OPS_286_386
    {
        const uint32_t lin = easeg + cpu_state.eaaddr;
        if (eal_r && ((lin & 3) == 0) && ((lin & 0xfff) <= 0xff8)) {
            low  = (int32_t) eal_r[0];
            high = (int32_t) eal_r[1];
        } else {
            low  = (int32_t) readmeml(easeg, cpu_state.eaaddr);
            high = (int32_t) readmeml(easeg, cpu_state.eaaddr + 4);
        }
    }
#else
    low  = geteal();
    high = readmeml(easeg, cpu_state.eaaddr + 4);
#endif
    if (cpu_state.abrt)
        return 1;

    if (((int32_t) cpu_state.regs[cpu_reg].l < low) || ((int32_t) cpu_state.regs[cpu_reg].l > high)) {
        x86_int(5);
        return 1;
    }

    CLOCK_CYCLES(is486 ? 7 : 10);
    PREFETCH_RUN(is486 ? 7 : 10, 2, fetchdat, 1, 1, 0, 0, 0);
    return 0;
}
static int
opBOUND_l_a32(uint32_t fetchdat)
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    int32_t           low;
    int32_t           high;

    fetch_ea_32(fetchdat);
    ILLEGAL_ON(cpu_mod == 3);
    SEG_CHECK_READ(cpu_state.ea_seg);
    CHECK_READ_EA(8);
#ifndef OPS_286_386
    {
        const uint32_t lin = easeg + cpu_state.eaaddr;
        if (eal_r && ((lin & 3) == 0) && ((lin & 0xfff) <= 0xff8)) {
            low  = (int32_t) eal_r[0];
            high = (int32_t) eal_r[1];
        } else {
            low  = (int32_t) readmeml(easeg, cpu_state.eaaddr);
            high = (int32_t) readmeml(easeg, cpu_state.eaaddr + 4);
        }
    }
#else
    low  = geteal();
    high = readmeml(easeg, cpu_state.eaaddr + 4);
#endif
    if (cpu_state.abrt)
        return 1;

    if (((int32_t) cpu_state.regs[cpu_reg].l < low) || ((int32_t) cpu_state.regs[cpu_reg].l > high)) {
        x86_int(5);
        return 1;
    }

    CLOCK_CYCLES(is486 ? 7 : 10);
    PREFETCH_RUN(is486 ? 7 : 10, 2, fetchdat, 1, 1, 0, 0, 1);
    return 0;
}

static int
opCLTS(UNUSED(uint32_t fetchdat))
{
    if ((CPL || (cpu_state.eflags & VM_FLAG)) && (cr0 & 1)) {
        x86gpf(NULL, 0);
        return 1;
    }
    cr0 &= ~8;
    CLOCK_CYCLES(5);
    PREFETCH_RUN(5, 1, -1, 0, 0, 0, 0, 0);
    return 0;
}

static int
opINVD(UNUSED(uint32_t fetchdat))
{
    if ((CPL || (cpu_state.eflags & VM_FLAG)) && (cr0 & 1)) {
        x86gpf(NULL, 0);
        return 1;
    }
    cpu_car_invalidate();
    CLOCK_CYCLES(1000);
    CPU_BLOCK_END();
    return 0;
}
static int
opWBINVD(UNUSED(uint32_t fetchdat))
{
    if ((CPL || (cpu_state.eflags & VM_FLAG)) && (cr0 & 1)) {
        x86gpf(NULL, 0);
        return 1;
    }
    cpu_car_invalidate();
    CLOCK_CYCLES(10000);
    CPU_BLOCK_END();
    return 0;
}

static void
set_segment_limit(x86seg *s, uint8_t segdat3)
{
    if ((s->access & 0x18) != 0x10 || !(s->access & (1 << 2))) /*expand-down*/
    {
        s->limit_high = s->limit;
        s->limit_low  = 0;
    } else {
        s->limit_high = (segdat3 & 0x40) ? 0xffffffff : 0xffff;
        s->limit_low  = s->limit + 1;
    }
    cpu_mark_64k_status(s);
}

static void
loadall_load_segment(uint32_t addr, x86seg *s)
{
    uint32_t segdat2 = readmemw(0, addr) |
                       ((uint32_t) readmemw(0, addr + 2) << 16);
    s->base          = segdat2 & 0x00ffffff;
    s->access        = segdat2 >> 24;
    s->ar_high       = 0x00;
    s->limit         = readmemw(0, addr + 4);
    s->checked       = 0;
    s->null_sel      = 0;
#ifdef USE_DYNAREC
    if (s == &cpu_state.seg_ds)
        codegen_flat_ds = codegen_wide_ds = 0;
    if (s == &cpu_state.seg_ss)
        codegen_flat_ss = codegen_wide_ss = 0;
    if (s == &cpu_state.seg_es)
        codegen_flat_es = 0;
#endif

    set_segment_limit(s, 0x00);
    cpu_set_wide_status(s);

    if (s == &cpu_state.seg_ds) {
        if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
            cpu_cur_status &= ~CPU_STATUS_NOTFLATDS;
        else
            cpu_cur_status |= CPU_STATUS_NOTFLATDS;
    }
    if (s == &cpu_state.seg_es) {
        if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
            cpu_cur_status &= ~CPU_STATUS_NOTFLATES;
        else
            cpu_cur_status |= CPU_STATUS_NOTFLATES;
    }
    if (s == &cpu_state.seg_ss) {
        if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
            cpu_cur_status &= ~CPU_STATUS_NOTFLATSS;
        else
            cpu_cur_status |= CPU_STATUS_NOTFLATSS;
    }
}

static int
opLOADALL(UNUSED(uint32_t fetchdat))
{
    if (CPL && (cr0 & 1)) {
        x86gpf(NULL, CPL & 0x00);
        return 1;
    }
    msw             = (msw & 1) | readmemw(0, 0x806);
    cpu_state.flags = (readmemw(0, 0x818) & 0x7fd5) | 2;
    flags_extract();
    cpu_tr.seg                  = readmemw(0, 0x816);
    cpu_state.pc            = readmemw(0, 0x81A);
    ldt.seg                 = readmemw(0, 0x81C);
    DS                      = readmemw(0, 0x81E);
    SS                      = readmemw(0, 0x820);
    CS                      = readmemw(0, 0x822);
    ES                      = readmemw(0, 0x824);
    DI                      = readmemw(0, 0x826);
    SI                      = readmemw(0, 0x828);
    BP                      = readmemw(0, 0x82A);
    SP                      = readmemw(0, 0x82C);
    BX                      = readmemw(0, 0x82E);
    DX                      = readmemw(0, 0x830);
    CX                      = readmemw(0, 0x832);
    AX                      = readmemw(0, 0x834);
    loadall_load_segment(0x836, &cpu_state.seg_es);
    loadall_load_segment(0x83c, &cpu_state.seg_cs);
    mem_held_release();
    loadall_load_segment(0x842, &cpu_state.seg_ss);
    loadall_load_segment(0x848, &cpu_state.seg_ds);
    loadall_load_segment(0x84e, &gdt);
    loadall_load_segment(0x854, &ldt);
    loadall_load_segment(0x85a, &idt);
    loadall_load_segment(0x860, &cpu_tr);
    CLOCK_CYCLES(195);
    PREFETCH_RUN(195, 1, -1, 51, 0, 0, 0, 0);
    return 0;
}

static void
loadall386_load_segment(uint32_t addr, x86seg *s)
{
    uint32_t attrib  = readmeml(0, addr);
    uint32_t segdat3 = (attrib >> 16) & 0xff;
    s->access        = (attrib >> 8) & 0xff;
    s->ar_high       = segdat3;
    if (s == &cpu_state.seg_cs)
        mem_held_release();
    s->base          = readmeml(0, addr + 4);
    s->limit         = readmeml(0, addr + 8);
    s->checked       = 0;
    s->null_sel      = 0;
#ifdef USE_DYNAREC
    if (s == &cpu_state.seg_ds)
        codegen_flat_ds = codegen_wide_ds = 0;
    if (s == &cpu_state.seg_ss)
        codegen_flat_ss = codegen_wide_ss = 0;
    if (s == &cpu_state.seg_es)
        codegen_flat_es = 0;
#endif

    if (s == &cpu_state.seg_cs)
        cpu_use32 = (segdat3 & 0x40) ? 0x300 : 0;
    if (s == &cpu_state.seg_ss)
        cpu_stack32 = (segdat3 & 0x40) ? 1 : 0;

    cpu_cur_status &= ~(CPU_STATUS_USE32 | CPU_STATUS_STACK32);
    if (cpu_use32)
        cpu_cur_status |= CPU_STATUS_USE32;
    if (cpu_stack32)
        cpu_cur_status |= CPU_STATUS_STACK32;

    set_segment_limit(s, segdat3);
    cpu_set_wide_status(s);

    if (s == &cpu_state.seg_ds) {
        if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
            cpu_cur_status &= ~CPU_STATUS_NOTFLATDS;
        else
            cpu_cur_status |= CPU_STATUS_NOTFLATDS;
    }
    if (s == &cpu_state.seg_es) {
        if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
            cpu_cur_status &= ~CPU_STATUS_NOTFLATES;
        else
            cpu_cur_status |= CPU_STATUS_NOTFLATES;
    }
    if (s == &cpu_state.seg_ss) {
        if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
            cpu_cur_status &= ~CPU_STATUS_NOTFLATSS;
        else
            cpu_cur_status |= CPU_STATUS_NOTFLATSS;
    }
}

static int
opLOADALL386(UNUSED(uint32_t fetchdat))
{
    uint32_t la_addr = es + EDI;

    cr0              = cpu_cr0_write_value(readmeml(0, la_addr));
    if (cr0 & 1)
        cpu_cur_status |= CPU_STATUS_PMODE;
    else
        cpu_cur_status &= ~CPU_STATUS_PMODE;
    cpu_state.flags  = readmemw(0, la_addr + 4);
    cpu_state.eflags = readmemw(0, la_addr + 6);
    cpu_set_v86_status();
    flags_extract();
    cpu_state.pc = readmeml(0, la_addr + 8);
    EDI          = readmeml(0, la_addr + 0xC);
    ESI          = readmeml(0, la_addr + 0x10);
    EBP          = readmeml(0, la_addr + 0x14);
    ESP          = readmeml(0, la_addr + 0x18);
    EBX          = readmeml(0, la_addr + 0x1C);
    EDX          = readmeml(0, la_addr + 0x20);
    ECX          = readmeml(0, la_addr + 0x24);
    EAX          = readmeml(0, la_addr + 0x28);
    cpu_dr[6]        = readmeml(0, la_addr + 0x2C);
    cpu_dr[7]        = readmeml(0, la_addr + 0x30);
    cpu_dr7_update();
    cpu_tr.seg       = readmemw(0, la_addr + 0x34);
    ldt.seg      = readmemw(0, la_addr + 0x38);
    GS           = readmemw(0, la_addr + 0x3C);
    FS           = readmemw(0, la_addr + 0x40);
    DS           = readmemw(0, la_addr + 0x44);
    SS           = readmemw(0, la_addr + 0x48);
    CS           = readmemw(0, la_addr + 0x4C);
    ES           = readmemw(0, la_addr + 0x50);

    loadall386_load_segment(la_addr + 0x54, &cpu_tr);
    loadall386_load_segment(la_addr + 0x60, &idt);
    loadall386_load_segment(la_addr + 0x6c, &gdt);
    loadall386_load_segment(la_addr + 0x78, &ldt);
    loadall386_load_segment(la_addr + 0x84, &cpu_state.seg_gs);
    loadall386_load_segment(la_addr + 0x90, &cpu_state.seg_fs);
    loadall386_load_segment(la_addr + 0x9c, &cpu_state.seg_ds);
    loadall386_load_segment(la_addr + 0xa8, &cpu_state.seg_ss);
    loadall386_load_segment(la_addr + 0xb4, &cpu_state.seg_cs);
    loadall386_load_segment(la_addr + 0xc0, &cpu_state.seg_es);

    /* CR0 and the debug registers were loaded outright: the processor's
       lookups go. */
    flushmmucache();
    oldcpl = CPL;

    CLOCK_CYCLES(350);
    return 0;
}

static int
opCPUID(UNUSED(uint32_t fetchdat))
{
    x86_cpu_t * const cpu_cur = cpu_cur_inline();
    if (CPUID) {
        cpu_CPUID();
        CLOCK_CYCLES(9);
        return 0;
    }
    cpu_state.pc = cpu_state.oldpc;
    x86illegal();
    return 1;
}

static int
opRDMSR(UNUSED(uint32_t fetchdat))
{
    if (cpu_has_feature(CPU_FEATURE_MSR)) {
        cpu_RDMSR();
#ifdef USE_DYNAREC
        /* The TSC MSR's update_tsc() can run a due timer that resets the
           CPU: the nonzero return ends the recompiled block, as RDTSC */
        if (cpu_use_dynarec && x86_was_reset)
            return 1;
#endif
        CLOCK_CYCLES(9);
        return 0;
    }
    cpu_state.pc = cpu_state.oldpc;
    x86illegal();
    return 1;
}

static int
opWRMSR(UNUSED(uint32_t fetchdat))
{
    if (cpu_has_feature(CPU_FEATURE_MSR)) {
        cpu_WRMSR();
        CLOCK_CYCLES(9);
        return 0;
    }
    cpu_state.pc = cpu_state.oldpc;
    x86illegal();
    return 1;
}

static int
opRSM(UNUSED(uint32_t fetchdat))
{
    if (in_smm) {
        leave_smm();
        if (smi_latched)
            enter_smm(smm_in_hlt);
        CPU_BLOCK_END();
        return 0;
    }
    cpu_state.pc = cpu_state.oldpc;
    x86illegal();
    return 1;
}

/* The AMD Am486DXL/DXL2 leave SMM with 0F 07 (LOADALL386 from ES:EDI). */
static int
opRSM_am486dxl(uint32_t fetchdat)
{
    if (is_am486dxl && in_smm) {
        opLOADALL386(fetchdat);
        leave_smm();
        if (smi_latched)
            enter_smm(smm_in_hlt);
        CPU_BLOCK_END();
        return 0;
    }
    cpu_state.pc = cpu_state.oldpc;
    x86illegal();
    return 1;
}
