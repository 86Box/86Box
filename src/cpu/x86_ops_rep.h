#define REP_OPS(size, CNT_REG, SRC_REG, DEST_REG)                                                                 \
    static int opREP_INSB_##size(UNUSED(uint32_t fetchdat))                                                       \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
                                                                                                                  \
        cpu_addr64 = 0x00000000;                                                                                      \
                                                                                                                  \
        if (CNT_REG > 0) {                                                                                        \
            uint8_t temp;                                                                                         \
                                                                                                                  \
            check_io_perm(DX, 1);                                                                                 \
                                                                                                                  \
            SEG_CHECK_WRITE(&cpu_state.seg_es);                                                                   \
            CHECK_WRITE(&cpu_state.seg_es, DEST_REG, DEST_REG);                                                   \
            high_page = 0;                                                                                        \
            do_mmut_wb(es, DEST_REG, &cpu_addr64);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            const uint32_t dr6 = cpu_dr[6];                                                                           \
            const int      tr  = cpu_trap;                                                                            \
            temp = inb(DX);                                                                                       \
            writememb_n(es, DEST_REG, cpu_addr64, temp);                                                              \
            if (cpu_state.abrt) {                                                                                 \
                /* The store faulted, so the instruction did not execute and its port                             \
                   read takes no I/O breakpoint trap (Intel 1999 vol. 3 p. 15-9). */                              \
                cpu_dr[6] = dr6;                                                                                      \
                cpu_trap  = tr;                                                                                       \
                return 1;                                                                                         \
            }                                                                                                     \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG--;                                                                                       \
            else                                                                                                  \
                DEST_REG++;                                                                                       \
            CNT_REG--;                                                                                            \
            cycles -= 15;                                                                                         \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += 15;                                                                                   \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, writes, 0, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_INSW_##size(UNUSED(uint32_t fetchdat))                                                       \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
                                                                                                                  \
        cpu_addr64a[0] = cpu_addr64a[1] = 0x00000000;                                                                     \
                                                                                                                  \
        if (CNT_REG > 0) {                                                                                        \
            uint16_t temp;                                                                                        \
                                                                                                                  \
            check_io_perm(DX, 2);                                                                                 \
                                                                                                                  \
            SEG_CHECK_WRITE(&cpu_state.seg_es);                                                                   \
            CHECK_WRITE(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_ww(es, DEST_REG, cpu_addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            const uint32_t dr6 = cpu_dr[6];                                                                           \
            const int      tr  = cpu_trap;                                                                            \
            temp = inw(DX);                                                                                       \
            writememw_n(es, DEST_REG, cpu_addr64a, temp);                                                             \
            if (cpu_state.abrt) {                                                                                 \
                /* The store faulted, so the instruction did not execute and its port                             \
                   read takes no I/O breakpoint trap (Intel 1999 vol. 3 p. 15-9). */                              \
                cpu_dr[6] = dr6;                                                                                      \
                cpu_trap  = tr;                                                                                       \
                return 1;                                                                                         \
            }                                                                                                     \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 2;                                                                                    \
            else                                                                                                  \
                DEST_REG += 2;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 15);                                                                      \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += IO_STR_CYCLES(DX, 15);                                                                \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, writes, 0, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_INSL_##size(UNUSED(uint32_t fetchdat))                                                       \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
                                                                                                                  \
        cpu_addr64a[0] = cpu_addr64a[1] = cpu_addr64a[2] = cpu_addr64a[3] = 0x00000000;                                           \
                                                                                                                  \
        if (CNT_REG > 0) {                                                                                        \
            uint32_t temp;                                                                                        \
                                                                                                                  \
            check_io_perm(DX, 4);                                                                                 \
                                                                                                                  \
            SEG_CHECK_WRITE(&cpu_state.seg_es);                                                                   \
            CHECK_WRITE(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_wl(es, DEST_REG, cpu_addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            const uint32_t dr6 = cpu_dr[6];                                                                           \
            const int      tr  = cpu_trap;                                                                            \
            temp = inl(DX);                                                                                       \
            writememl_n(es, DEST_REG, cpu_addr64a, temp);                                                             \
            if (cpu_state.abrt) {                                                                                 \
                /* The store faulted, so the instruction did not execute and its port                             \
                   read takes no I/O breakpoint trap (Intel 1999 vol. 3 p. 15-9). */                              \
                cpu_dr[6] = dr6;                                                                                      \
                cpu_trap  = tr;                                                                                       \
                return 1;                                                                                         \
            }                                                                                                     \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 4;                                                                                    \
            else                                                                                                  \
                DEST_REG += 4;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 15);                                                                      \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += IO_STR_CYCLES(DX, 15);                                                                \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, reads, 0, writes, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_OUTSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
                                                                                                                  \
        cpu_addr64 = 0x00000000;                                                                                      \
                                                                                                                  \
        if (CNT_REG > 0) {                                                                                        \
            uint8_t temp;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG);                                                       \
            high_page = 0;                                                                                        \
            do_mmut_rb(cpu_state.ea_seg->base, SRC_REG, &cpu_addr64);                                                 \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            check_io_perm(DX, 1);                                                                                 \
                                                                                                                  \
            temp = readmemb_n(cpu_state.ea_seg->base, SRC_REG, cpu_addr64);                                           \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            outb(DX, temp);                                                                                       \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG--;                                                                                        \
            else                                                                                                  \
                SRC_REG++;                                                                                        \
            CNT_REG--;                                                                                            \
            cycles -= 14;                                                                                         \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += 14;                                                                                   \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, writes, 0, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_OUTSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
                                                                                                                  \
        cpu_addr64a[0] = cpu_addr64a[1] = 0x00000000;                                                                     \
                                                                                                                  \
        if (CNT_REG > 0) {                                                                                        \
            uint16_t temp;                                                                                        \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rw(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            check_io_perm(DX, 2);                                                                                 \
                                                                                                                  \
            temp = readmemw_n(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                          \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            outw(DX, temp);                                                                                       \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 2;                                                                                     \
            else                                                                                                  \
                SRC_REG += 2;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 14);                                                                      \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += IO_STR_CYCLES(DX, 14);                                                                \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, writes, 0, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_OUTSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
                                                                                                                  \
        cpu_addr64a[0] = cpu_addr64a[1] = cpu_addr64a[2] = cpu_addr64a[3] = 0x00000000;                                           \
                                                                                                                  \
        if (CNT_REG > 0) {                                                                                        \
            uint32_t temp;                                                                                        \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rl(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            check_io_perm(DX, 4);                                                                                 \
                                                                                                                  \
            temp = readmeml_n(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                          \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            outl(DX, temp);                                                                                       \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 4;                                                                                     \
            else                                                                                                  \
                SRC_REG += 4;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 14);                                                                      \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += IO_STR_CYCLES(DX, 14);                                                                \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, reads, 0, writes, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_MOVSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const       cpu_cur    = cpu_cur_inline();                                                    \
        const uintptr_t * const _rl2       = cpu_cur->_readlookup2;                                               \
        const uintptr_t * const _wl2       = cpu_cur->_writelookup2;                                              \
        x86seg * const          _ea_seg    = cpu_state.ea_seg;                                                    \
        const uint32_t          _src_base  = _ea_seg->base;                                                       \
        const uint32_t          _es_base   = es;                                                                  \
        const int32_t           _dir       = (cpu_state.flags & D_FLAG) ? -1 : 1;                                 \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        cpu_addr64 = cpu_addr64_2 = 0x00000000;                                                                   \
        if (cpu_trap)                                                                                             \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            uint8_t         temp;                                                                                 \
            const uint32_t  _slin = _src_base + SRC_REG;                                                          \
            const uintptr_t _re   = (_src_base != 0xFFFFFFFF)                                                     \
                                        ? *(const volatile uintptr_t *) &_rl2[_slin >> 12]                        \
                                        : (uintptr_t) LOOKUP_INV;                                                 \
                                                                                                                  \
            SEG_CHECK_READ_REP(_ea_seg);                                                                          \
            CHECK_READ_REP(_ea_seg, SRC_REG, SRC_REG);                                                            \
            if (_re != (uintptr_t) LOOKUP_INV) {                                                                  \
                const uint32_t  _dlin = _es_base + DEST_REG;                                                      \
                const uintptr_t _we   = (_es_base != 0xFFFFFFFF)                                                  \
                                            ? *(const volatile uintptr_t *) &_wl2[_dlin >> 12]                    \
                                            : (uintptr_t) LOOKUP_INV;                                             \
                                                                                                                  \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                           \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                                           \
                if (_we != (uintptr_t) LOOKUP_INV) {                                                              \
                    *(uint8_t *) (_we + (uintptr_t) _dlin) = *(const uint8_t *) (_re + (uintptr_t) _slin);        \
                } else {                                                                                          \
                    temp = *(const uint8_t *) (_re + (uintptr_t) _slin);                                          \
                    high_page = 0;                                                                                \
                    do_mmut_wb(_es_base, DEST_REG, &cpu_addr64_2);                                                \
                    if (cpu_state.abrt)                                                                           \
                        break;                                                                                    \
                    writememb_n(_es_base, DEST_REG, cpu_addr64_2, temp);                                          \
                    if (cpu_state.abrt)                                                                           \
                        break;                                                                                    \
                }                                                                                                 \
            } else {                                                                                              \
                high_page = 0;                                                                                    \
                do_mmut_rb(_src_base, SRC_REG, &cpu_addr64);                                                      \
                if (cpu_state.abrt)                                                                               \
                    break;                                                                                        \
                                                                                                                  \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                           \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                                           \
                high_page = 0;                                                                                    \
                do_mmut_wb(_es_base, DEST_REG, &cpu_addr64_2);                                                    \
                if (cpu_state.abrt)                                                                               \
                    break;                                                                                        \
                                                                                                                  \
                temp = readmemb_n(_src_base, SRC_REG, cpu_addr64);                                                \
                writememb_n(_es_base, DEST_REG, cpu_addr64_2, temp);                                              \
                if (cpu_state.abrt)                                                                               \
                    break;                                                                                        \
            }                                                                                                     \
                                                                                                                  \
            DEST_REG += _dir;                                                                                     \
            SRC_REG  += _dir;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RMOV(CNT_REG);                                                                              \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += RMOV(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, writes, 0, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_MOVSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        cpu_addr64a[0] = cpu_addr64a[1] = 0x00000000;                                                                     \
        cpu_addr64a_2[0] = cpu_addr64a_2[1] = 0x00000000;                                                                 \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            uint16_t temp;                                                                                        \
                                                                                                                  \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_rw(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                         \
            high_page = 0;                                                                                        \
            do_mmut_ww(es, DEST_REG, cpu_addr64a_2);                                                                  \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            temp = readmemw_n(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                          \
            writememw_n(es, DEST_REG, cpu_addr64a_2, temp);                                                           \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 2;                                                                                    \
                SRC_REG -= 2;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 2;                                                                                    \
                SRC_REG += 2;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RMOV(CNT_REG);                                                                              \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += RMOV(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, writes, 0, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_MOVSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int reads = 0, writes = 0, total_cycles = 0;                                                              \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        cpu_addr64a[0] = cpu_addr64a[1] = cpu_addr64a[2] = cpu_addr64a[3] = 0x00000000;                                           \
        cpu_addr64a_2[0] = cpu_addr64a_2[1] = cpu_addr64a_2[2] = cpu_addr64a_2[3] = 0x00000000;                                   \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            uint32_t temp;                                                                                        \
                                                                                                                  \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_rl(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                         \
            high_page = 0;                                                                                        \
            do_mmut_wl(es, DEST_REG, cpu_addr64a_2);                                                                  \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            temp = readmeml_n(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a);                                          \
            writememl_n(es, DEST_REG, cpu_addr64a_2, temp);                                                           \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 4;                                                                                    \
                SRC_REG -= 4;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 4;                                                                                    \
                SRC_REG += 4;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RMOV(CNT_REG);                                                                              \
            reads++;                                                                                              \
            writes++;                                                                                             \
            total_cycles += RMOV(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, writes, 0, 0);                                                \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_STOSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int writes = 0, total_cycles = 0;                                                                         \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                                               \
            writememb(es, DEST_REG, AL);                                                                          \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG--;                                                                                       \
            else                                                                                                  \
                DEST_REG++;                                                                                       \
            CNT_REG--;                                                                                            \
            cycles -= RSTS(CNT_REG);                                                                              \
            writes++;                                                                                             \
            total_cycles += RSTS(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, 0, writes, 0, 0);                                                    \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_STOSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int writes = 0, total_cycles = 0;                                                                         \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                         \
            writememw(es, DEST_REG, AX);                                                                          \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 2;                                                                                    \
            else                                                                                                  \
                DEST_REG += 2;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= RSTS(CNT_REG);                                                                              \
            writes++;                                                                                             \
            total_cycles += RSTS(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, 0, writes, 0, 0);                                                    \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_STOSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int writes = 0, total_cycles = 0;                                                                         \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                         \
            writememl(es, DEST_REG, EAX);                                                                         \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 4;                                                                                    \
            else                                                                                                  \
                DEST_REG += 4;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= RSTS(CNT_REG);                                                                              \
            writes++;                                                                                             \
            total_cycles += RSTS(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, 0, 0, writes, 0);                                                    \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_LODSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0;                                                                          \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG);                                                   \
            uint8_t new_AL = readmemb_cpu(cpu_cur, cpu_state.ea_seg->base, SRC_REG);                              \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            AL = new_AL; total_cycles += RDRAM(SRC_REG); CLOCK_CYCLES(RDRAM(SRC_REG));                                                                                          \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG--;                                                                                        \
            else                                                                                                  \
                SRC_REG++;                                                                                        \
            CNT_REG--;                                                                                            \
            cycles -= RLDS(CNT_REG);                                                                              \
            reads++;                                                                                              \
            total_cycles += RLDS(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, 0, 0, 0);                                                     \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_LODSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0;                                                                          \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                             \
            uint16_t new_AX = readmemw_cpu(cpu_cur, cpu_state.ea_seg->base, SRC_REG);                             \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            AX = new_AX; total_cycles += RDRAM(SRC_REG); CLOCK_CYCLES(RDRAM(SRC_REG));                                                                                          \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 2;                                                                                     \
            else                                                                                                  \
                SRC_REG += 2;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RLDS(CNT_REG);                                                                              \
            reads++;                                                                                              \
            total_cycles += RLDS(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, 0, 0, 0);                                                     \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_LODSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0;                                                                          \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                             \
            uint32_t new_EAX = readmeml_cpu(cpu_cur, cpu_state.ea_seg->base, SRC_REG);                            \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            EAX = new_EAX; total_cycles += RDRAM(SRC_REG); CLOCK_CYCLES(RDRAM(SRC_REG));                                                                                        \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 4;                                                                                     \
            else                                                                                                  \
                SRC_REG += 4;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RLDS(CNT_REG);                                                                              \
            reads++;                                                                                              \
            total_cycles += RLDS(CNT_REG);                                                                        \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, reads, 0, 0, 0);                                                     \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }

#define REP_OPS_CMPS_SCAS(size, CNT_REG, SRC_REG, DEST_REG, FV)                                                   \
    static int opREP_CMPSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0, tempz;                                                                   \
        cpu_addr64 = cpu_addr64_2 = 0x00000000;                                                                           \
                                                                                                                  \
        tempz = FV;                                                                                               \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            uint8_t temp, temp2;                                                                                  \
                                                                                                                  \
            SEG_CHECK_READ(&cpu_state.seg_es);                                                                    \
            CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG);                                                    \
            high_page = 0;                                                                                        \
            do_mmut_rb(es, DEST_REG, &cpu_addr64);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG);                                                       \
            high_page = 0;                                                                                        \
            do_mmut_rb2(cpu_state.ea_seg->base, SRC_REG, &cpu_addr64_2);                                              \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            temp = readmemb_n(es, DEST_REG, cpu_addr64);                                                              \
            is_compare = 1;                                                                                       \
            temp2 = readmemb_n2(cpu_state.ea_seg->base, SRC_REG, cpu_addr64_2);                                       \
            is_compare = 0;                                                                                       \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG--;                                                                                       \
                SRC_REG--;                                                                                        \
            } else {                                                                                              \
                DEST_REG++;                                                                                       \
                SRC_REG++;                                                                                        \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= is486 ? 7 : 9;                                                                              \
            reads += 2;                                                                                           \
            total_cycles += is486 ? 7 : 9;                                                                        \
            setsub8(temp2, temp);                                                                                 \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, 0, 0, 0);                                                     \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_CMPSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0, tempz;                                                                   \
        cpu_addr64a[0] = cpu_addr64a[1] = 0x00000000;                                                                     \
        cpu_addr64a_2[0] = cpu_addr64a_2[1] = 0x00000000;                                                                 \
                                                                                                                  \
        tempz = FV;                                                                                               \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            uint16_t temp, temp2;                                                                                 \
                                                                                                                  \
            SEG_CHECK_READ(&cpu_state.seg_es);                                                                    \
            CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                              \
            high_page = 0;                                                                                        \
            do_mmut_rw(es, DEST_REG, cpu_addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rw2(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a_2);                                              \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            temp = readmemw_n(es, DEST_REG, cpu_addr64a);                                                             \
            is_compare = 1;                                                                                       \
            temp2 = readmemw_n2(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a_2);                                      \
            is_compare = 0;                                                                                       \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 2;                                                                                    \
                SRC_REG -= 2;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 2;                                                                                    \
                SRC_REG += 2;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= is486 ? 7 : 9;                                                                              \
            reads += 2;                                                                                           \
            total_cycles += is486 ? 7 : 9;                                                                        \
            setsub16(temp2, temp);                                                                                \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, 0, 0, 0);                                                     \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_CMPSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0, tempz;                                                                   \
        cpu_addr64a[0] = cpu_addr64a[1] = cpu_addr64a[2] = cpu_addr64a[3] = 0x00000000;                                           \
        cpu_addr64a_2[0] = cpu_addr64a_2[1] = cpu_addr64a_2[2] = cpu_addr64a_2[3] = 0x00000000;                                   \
                                                                                                                  \
        tempz = FV;                                                                                               \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            uint32_t temp, temp2;                                                                                 \
                                                                                                                  \
            SEG_CHECK_READ(&cpu_state.seg_es);                                                                    \
            CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                              \
            high_page = 0;                                                                                        \
            do_mmut_rl(es, DEST_REG, cpu_addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rl2(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a_2);                                              \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            temp = readmeml_n(es, DEST_REG, cpu_addr64a);                                                             \
            is_compare = 1;                                                                                       \
            temp2 = readmeml_n2(cpu_state.ea_seg->base, SRC_REG, cpu_addr64a_2);                                      \
            is_compare = 0;                                                                                       \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 4;                                                                                    \
                SRC_REG -= 4;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 4;                                                                                    \
                SRC_REG += 4;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= is486 ? 7 : 9;                                                                              \
            reads += 2;                                                                                           \
            total_cycles += is486 ? 7 : 9;                                                                        \
            setsub32(temp2, temp);                                                                                \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, reads, 0, 0, 0);                                                     \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_SCASB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0, tempz;                                                                   \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                             \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        tempz = FV;                                                                                               \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            const uintptr_t * const _rl2      = cpu_cur->_readlookup2;                                            \
            const uint32_t          _es_base  = es;                                                               \
            const int               _step_cyc = RSCS(0);                                                          \
            const int32_t           _dir      = (cpu_state.flags & D_FLAG) ? -1 : 1;                              \
            const uint8_t           _al       = AL;                                                               \
            do {                                                                                                  \
                uint8_t temp;                                                                                     \
                SEG_CHECK_READ_REP(&cpu_state.seg_es);                                                            \
                CHECK_READ_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                                            \
                if (_es_base != 0xFFFFFFFF) {                                                                     \
                    const uint32_t  _lin = _es_base + DEST_REG;                                                   \
                    const uintptr_t _e   = _rl2[_lin >> 12];                                                      \
                    temp = (_e != (uintptr_t) LOOKUP_INV) ? *(const uint8_t *) (_e + (uintptr_t) _lin)            \
                                                          : readmembl(_lin);                                      \
                } else                                                                                            \
                    temp = readmembl_nh(DEST_REG);                                                                \
                if (cpu_state.abrt)                                                                               \
                    break;                                                                                        \
                                                                                                                  \
                setsub8(_al, temp);                                                                               \
                tempz = (ZF_SET()) ? 1 : 0;                                                                       \
                DEST_REG += _dir;                                                                                 \
                CNT_REG--;                                                                                        \
                cycles -= _step_cyc;                                                                              \
                reads++;                                                                                          \
                total_cycles += _step_cyc;                                                                        \
                if ((cycles < cycles_end) || smi_line)                                                            \
                    break;                                                                                        \
            } while ((CNT_REG > 0) && (FV == tempz));                                                             \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, 0, 0, 0);                                                     \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_SCASW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0, tempz;                                                                   \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                             \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        tempz = FV;                                                                                               \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            const uintptr_t * const _rl2      = cpu_cur->_readlookup2;                                            \
            const uint32_t          _es_base  = es;                                                               \
            const int               _step_cyc = RSCS(0);                                                          \
            const int32_t           _dir      = (cpu_state.flags & D_FLAG) ? -2 : 2;                              \
            const uint16_t          _ax       = AX;                                                               \
            do {                                                                                                  \
                uint16_t temp;                                                                                    \
                SEG_CHECK_READ_REP(&cpu_state.seg_es);                                                            \
                CHECK_READ_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                      \
                if (_es_base != 0xFFFFFFFF) {                                                                     \
                    const uint32_t  _lin = _es_base + DEST_REG;                                                   \
                    const uintptr_t _e   = ((_lin & 1) == 0) ? _rl2[_lin >> 12] : (uintptr_t) LOOKUP_INV;         \
                    temp = (_e != (uintptr_t) LOOKUP_INV) ? *(const uint16_t *) (_e + (uintptr_t) _lin)           \
                                                          : readmemwl(_lin);                                      \
                } else                                                                                            \
                    temp = readmemwl_nh(DEST_REG);                                                                \
                if (cpu_state.abrt)                                                                               \
                    break;                                                                                        \
                                                                                                                  \
                setsub16(_ax, temp);                                                                              \
                tempz = (ZF_SET()) ? 1 : 0;                                                                       \
                DEST_REG += _dir;                                                                                 \
                CNT_REG--;                                                                                        \
                cycles -= _step_cyc;                                                                              \
                reads++;                                                                                          \
                total_cycles += _step_cyc;                                                                        \
                if ((cycles < cycles_end) || smi_line)                                                            \
                    break;                                                                                        \
            } while ((CNT_REG > 0) && (FV == tempz));                                                             \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, reads, 0, 0, 0, 0);                                                     \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }                                                                                                             \
    static int opREP_SCASL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        x86_cpu_t * const cpu_cur = cpu_cur_inline();                                                             \
        int reads = 0, total_cycles = 0, tempz;                                                                   \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                             \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        tempz = FV;                                                                                               \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            const uintptr_t * const _rl2      = cpu_cur->_readlookup2;                                            \
            const uint32_t          _es_base  = es;                                                               \
            const int               _step_cyc = RSCS(0);                                                          \
            const int32_t           _dir      = (cpu_state.flags & D_FLAG) ? -4 : 4;                              \
            const uint32_t          _eax      = EAX;                                                              \
            do {                                                                                                  \
                uint32_t temp;                                                                                    \
                SEG_CHECK_READ_REP(&cpu_state.seg_es);                                                            \
                CHECK_READ_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                      \
                if (_es_base != 0xFFFFFFFF) {                                                                     \
                    const uint32_t  _lin = _es_base + DEST_REG;                                                   \
                    const uintptr_t _e   = ((_lin & 3) == 0) ? _rl2[_lin >> 12] : (uintptr_t) LOOKUP_INV;         \
                    temp = (_e != (uintptr_t) LOOKUP_INV) ? *(const uint32_t *) (_e + (uintptr_t) _lin)           \
                                                          : readmemll(_lin);                                      \
                } else                                                                                            \
                    temp = readmemll_nh(DEST_REG);                                                                \
                if (cpu_state.abrt)                                                                               \
                    break;                                                                                        \
                                                                                                                  \
                setsub32(_eax, temp);                                                                             \
                tempz = (ZF_SET()) ? 1 : 0;                                                                       \
                DEST_REG += _dir;                                                                                 \
                CNT_REG--;                                                                                        \
                cycles -= _step_cyc;                                                                              \
                reads++;                                                                                          \
                total_cycles += _step_cyc;                                                                        \
                if ((cycles < cycles_end) || smi_line)                                                            \
                    break;                                                                                        \
            } while ((CNT_REG > 0) && (FV == tempz));                                                             \
        }                                                                                                         \
        PREFETCH_RUN(total_cycles, 1, -1, 0, reads, 0, 0, 0);                                                     \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt;                                                                                    \
    }

REP_OPS(a16, CX, SI, DI)
REP_OPS(a32, ECX, ESI, EDI)
REP_OPS_CMPS_SCAS(a16_NE, CX, SI, DI, 0)
REP_OPS_CMPS_SCAS(a16_E, CX, SI, DI, 1)
REP_OPS_CMPS_SCAS(a32_NE, ECX, ESI, EDI, 0)
REP_OPS_CMPS_SCAS(a32_E, ECX, ESI, EDI, 1)

static int
opREPNE(uint32_t fetchdat)
{
    fetchdat = fastreadl(cs + cpu_state.pc);
    if (cpu_state.abrt)
        return 1;
    cpu_state.pc++;

    CLOCK_CYCLES(2);
    PREFETCH_PREFIX();
    rep_op = fetchdat & 0xff;
    if (x86_opcodes_REPNE[(fetchdat & 0xff) | cpu_state.op32])
        return x86_opcodes_REPNE[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
    return x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
}
static int
opREPE(uint32_t fetchdat)
{
    fetchdat = fastreadl(cs + cpu_state.pc);
    if (cpu_state.abrt)
        return 1;
    cpu_state.pc++;

    CLOCK_CYCLES(2);
    PREFETCH_PREFIX();
    rep_op = fetchdat & 0xff;
    if (x86_opcodes_REPE[(fetchdat & 0xff) | cpu_state.op32])
        return x86_opcodes_REPE[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
    return x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
}
