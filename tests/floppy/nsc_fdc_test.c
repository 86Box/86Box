/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the data rate and interrupt behaviour of the floppy
 *          controller in the NatSemi PC87306. The host services come from
 *          the EC 1834 test.
 *
 * Authors: Dizzy O'Malley-Morrison, <dizzy@domad.science>
 *
 *          Copyright 2026 Dizzy O'Malley-Morrison.
 */
#define main ec1834_main
#include "ec1834_fdc_test.c"
#undef main

/* Seek, take the interrupt, then Sense Interrupt Status up to the first result byte. */
static void
sense(fdc_t *fdc, uint16_t base)
{
    fdc->fintr = 1;
    fdc_irq(fdc, 1);
    CHECK(irq_line == 1);
    fdc_write(base + 5, 0x08, fdc);
    (void) fdc_read(base + 5, fdc);
}

int
main(void)
{
    const uint16_t base = 0x03f0;
    fdc_t         *fdc  = fdc_at_nsc_device.init(&fdc_at_nsc_device);

    fdc_reset(fdc);

    /* Without the flags: the DSR rate bits are ignored and INT stays up. */
    fdc->rate = 0;
    fdc_write(base + 4, 0x02, fdc);
    CHECK(fdc->rate == 0);
    fdc->interrupt = 0;
    fdc->stat      = 0x80;
    sense(fdc, base);
    CHECK(irq_line == 1);
    (void) fdc_read(base + 5, fdc);
    fdc_irq(fdc, 0);

    /* PC87306: the last write to the CCR or the DSR sets the rate. */
    fdc_set_flags(fdc, FDC_FLAG_DSR_RATE | FDC_FLAG_RESULT_CLEARS_INT);
    fdc_write(base + 7, 0x00, fdc);
    CHECK(fdc->rate == 0);
    fdc_write(base + 4, 0x02, fdc);
    CHECK(fdc->rate == 2);
    fdc_write(base + 7, 0x00, fdc);
    CHECK(fdc->rate == 0);

    /* The drives are timed with the new rate at once, without a transfer. */
    fdc_write(base + 7, 0x02, fdc);
    CHECK(fdc_get_bit_rate(fdc) == 2);
    fdc_write(base + 7, 0x00, fdc);
    CHECK(fdc_get_bit_rate(fdc) == 0);
    fdc_write(base + 4, 0x02, fdc);
    CHECK(fdc_get_bit_rate(fdc) == 2);
    fdc_write(base + 7, 0x00, fdc);

    /* The first result byte takes INT down. */
    fdc->interrupt = 0;
    fdc->stat      = 0x80;
    sense(fdc, base);
    CHECK(irq_line == 0);

    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
