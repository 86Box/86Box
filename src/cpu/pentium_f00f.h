/*
 * 86Box    Pentium erratum 81, invalid operand with locked CMPXCHG8B.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef EMU_PENTIUM_F00F_H
#define EMU_PENTIUM_F00F_H

extern int cpu_f00f_locked;

/* Called only for a LOCK prefix rejected by the normal decoder. */
static __inline int
pentium_f00f_applies(int extended, uint8_t opcode_byte, uint8_t modrm)
{
    return cpu_has_f00f_bug && extended && opcode_byte == 0xc7 &&
           (modrm >> 6) == 3 && ((modrm >> 3) & 7) == 1;
}

/* Intel's erratum 81 workaround, pp. 6-7. The #UD gate fetch checks
   supervisor write permission. A fault here prevents the bus lock.
   Probe permission only, without writing the descriptor itself. */
static __inline int
pentium_f00f(uint32_t ignored)
{
    (void) ignored;
    cpu_state.pc = cpu_state.oldpc;
    cpu_block_end = 1;

    if ((cr0 & 1) && idt.limit < 6 * 8 + 7) {
        x86illegal();
        return 1;
    }
    if (cr0 & 0x80000000u) {
        const uint32_t gate = idt.base + 6 * 8;
        const int saved_override = cpl_override;

        cpl_override = CPL_OVERRIDE_ON;
        mmutranslatereal(gate, 1);
        if (!cpu_state.abrt && (gate >> 12) != ((gate + 7) >> 12))
            mmutranslatereal(gate + 7, 1);
        cpl_override = saved_override;
        if (cpu_state.abrt) {
            /* The MMU takes U/S from the interrupted CPL. IDT access is
               supervisor even if the faulting instruction ran in ring 3. */
            abrt_error &= ~4u;
            return 1;
        }
    }

    trap = 0;
    cpu_f00f_locked = 1;
    return 1;
}

#endif
