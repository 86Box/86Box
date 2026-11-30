#ifndef TEST_PC98_PIC_STUBS_H
#define TEST_PC98_PIC_STUBS_H

#include <stdint.h>

#include <86box/cpu_events.h>
#include <86box/plat_unused.h>

/* These fixtures exercise the legacy PIC without ACPI or an I/O APIC. */
int          acpi_sleeping;
uint32_t     cpu_fast_off_flags;
cpu_events_t cpu_events;

void
cpu_fast_off_advance(void)
{
}

void
acpi_irq_resume(UNUSED(uint16_t lines), UNUSED(uint16_t unmasked))
{
}

void
ioapic_legacy_irq(UNUSED(uint16_t mask), UNUSED(int level), UNUSED(int set))
{
}

#endif
