/* Stock 8/10 MHz Intel 286 VX board waits added to the 286's existing zero-wait bus cycles.
 * NEC Technical Data Book, Hardware (1993), printed p.39. */
#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include "cpu.h"

int cpu_pc98_hooks = 0;

void
cpu_pc98_hooks_update(void)
{
    cpu_pc98_hooks = IS_ARCH(machine, MACHINE_PC98);
}

int
cpu_pc98_vx_bus_active_impl(void)
{
    if (!cpu_s || cpu_s->cpu_type != CPU_286 || (cpu_s->rspeed != 8000000 && cpu_s->rspeed != 10000000) || cpu_s->multi != 1.0)
        return 0;
    if (!cpu_f || cpu_f->package != CPU_PKG_286 || !cpu_f->internal_name || strcmp(cpu_f->internal_name, "286"))
        return 0;
    if (!IS_ARCH(machine, MACHINE_PC98) || !machines[machine].internal_name || strcmp(machines[machine].internal_name, "pc9801vx"))
        return 0;
    return TIMER_USEC == ((uint64_t) cpu_s->rspeed << 32) / 1000000u;
}

static int
external_wait(void)
{
    return TIMER_USEC > (8ULL << 32) ? 5 : 4;
}

/* Physical byte/word transfers. The 286 core already supplies the two base
 * clocks; charge only WAIT extensions. Onboard DRAM's undocumented boundary
 * rule and board-dependent expansion waits are deliberately not guessed. */
void
cpu_pc98_memory_wait_impl(uint32_t addr, unsigned size)
{
    if (!cpu_pc98_vx_bus_active())
        return;
    unsigned waits = 0;
    while (size) {
        unsigned width = (addr & 1) || size == 1 ? 1 : 2;
        if (addr >= 0xc0000 && addr < 0xe0000)
            waits += external_wait();
        addr += width;
        size -= width;
    }
    cpu_bus_stall((int) waits);
}

/* The C-BUS machines (PC-9821Ap2, PC-9801BX4, PC-9821Xe10, PC-9801DA): the
 * CPU runs on a local bus and reaches the legacy peripherals over the C-BUS.
 * The BX4's ITF depends on this wait in its 8253 tests: it latches a counter
 * two OUTs after loading it in mode 0 and needs it to have moved (TIMER ERROR,
 * F800:0383-03C9), and gives IRQ0 ten OUT 5Fh waits to follow a count of 1Ah
 * (TIMER INTERRUPT ERROR, F800:04A2-04C9).  At bare 486 I/O speed the first
 * failed with the accurate PIT and the second with the recompiler.  The Linux/98
 * boot setup waits for DRDY once, then relies on the two OUT 5Fh waits between
 * its five 62h reads.  On a 486-upgraded DA the C-BUS wait is what
 * lets the uPD7220 refill its data register in time; without it the later
 * reads return the empty-by-0xff placeholder and leave CURD bytes in the FIFO,
 * so the next cursor command hangs waiting for FIFO EMPTY. */
static int
cpu_pc98_486_bus_active(void)
{
    if (!IS_ARCH(machine, MACHINE_PC98) || !machines[machine].internal_name ||
        (strcmp(machines[machine].internal_name, "pc9821ap2") && strcmp(machines[machine].internal_name, "pc9821an") &&
         strcmp(machines[machine].internal_name, "pc9801bx4") &&
         strcmp(machines[machine].internal_name, "pc9821xe10") && strcmp(machines[machine].internal_name, "pc9801da")))
        return 0;
    return TIMER_USEC > 0;
}

void
cpu_pc98_io_wait_impl(uint16_t port, unsigned size)
{
    if (cpu_pc98_vx_bus_active()) {
        unsigned transfers = (size + (port & 1) + 1) / 2;
        unsigned wait      = TIMER_USEC > (8ULL << 32) ? 4 : 3;
        cpu_bus_stall((int) (transfers * wait));
        return;
    }

    if (!cpu_pc98_486_bus_active())
        return;

    /* Onboard C-BUS / legacy 8-10 MHz peripherals (including PIT and ARTIC 5Fh)
     * incur ~1.2 us per bus transfer relative to the 486 local bus. */
    if (port < 0x100u || (port >= 0x3fd9u && port <= 0x3fdfu)) {
        unsigned transfers = (size + (port & 1) + 1) / 2;
        uint64_t wait      = ((TIMER_USEC * 6ULL) / 5ULL) >> 32;
        if (wait > 0) {
            cpu_bus_stall((int) (transfers * wait));
#ifdef USE_DYNAREC
            if (cpu_use_dynarec)
                update_tsc();
#endif
            if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
                timer_process();
        }
    }
}

void
cpu_pc98_interrupt_wait(void)
{
    /* Two acknowledge bus cycles; each has five WAITs at either VX speed. */
    if (cpu_pc98_vx_bus_active())
        cpu_bus_stall(10);
}

int
cpu_pc98_prefetch_cycles_impl(uint32_t addr)
{
    if (!cpu_pc98_vx_bus_active())
        return 0;
    return 2 + (addr >= 0xc0000 && addr < 0xe0000 ? external_wait() : 0);
}
