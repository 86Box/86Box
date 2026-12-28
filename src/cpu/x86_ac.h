/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Alignment check, #AC: a misaligned data access at CPL 3 with
 *          CR0.AM and EFLAGS.AC both set faults with vector 17 and error
 *          code 0, on the 486 and later. Include after cpu.h and x86.h.
 */
#ifndef EMU_X86_AC_H
#define EMU_X86_AC_H

/* Set around an instruction fetch, which is never checked */
extern int ac_code_fetch;

/* Nonzero when data accesses are alignment checked */
#define AC_ARMED() ((cpu_state.eflags & AC_FLAG) && (cr0 & 0x00040000) && (CPL == 3) && !cpl_override && !ac_code_fetch)

/* Raises #AC for a misaligned access. Returns 1 when it did. */
static __inline int
ac_fault(uint32_t addr, int size)
{
    if ((addr & (uint32_t) (size - 1)) && AC_ARMED()) {
        cpu_state.abrt = ABRT_AC;
        abrt_error     = 0;
        return 1;
    }
    return 0;
}

/* Updates CPU_STATUS_AC from EFLAGS.AC, CR0.AM and CPL */
static __inline void
cpu_ac_status_update(void)
{
    if ((cpu_state.eflags & AC_FLAG) && (cr0 & 0x00040000) && (CPL == 3))
        cpu_cur_status |= CPU_STATUS_AC;
    else
        cpu_cur_status &= ~CPU_STATUS_AC;
}

/* Nonzero when an operand needs no alignment check */
#define EAL_AC_OK(size) (!((cpu_state.eflags & AC_FLAG) && ((easeg + cpu_state.eaaddr) & ((size) - 1))))

#endif /*EMU_X86_AC_H*/
