/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests that the floppy tape drive is timed with the data rate
 *          of the controller. No timer runs here: a seek reports how long
 *          its steps take, and the drive how long one byte does.
 *
 * Authors: lotar
 *
 *          Copyright 2026 lotar.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/timer.h>
#include <86box/ui.h>
#include <86box/fdd.h>
#include <86box/fdd_tape.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>

uint64_t     TIMER_USEC = 1ULL << 32;
uint64_t     tsc;
fdd_drive_t  drives[FDD_NUM];
tape_drive_t tape_drives[TAPE_NUM];

static fdd_format_t format;
static int          rate_code;
static unsigned     checks, failures;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* What the drive needs from the rest of the emulator. */
void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, UNUSED(int start_timer))
{
    timer->callback = callback;
    timer->priv     = priv;
}
void
timer_enable(UNUSED(pc_timer_t *timer))
{
}
void
timer_disable(UNUSED(pc_timer_t *timer))
{
}
void
fdd_format_clear(UNUSED(fdd_drive_t *drv))
{
}
void
fdd_format_set(UNUSED(fdd_drive_t *drv), const fdd_format_t *ops)
{
    format = *ops;
}
void
fdd_load(UNUSED(void *priv), UNUSED(char *fn))
{
}
FILE *
plat_fopen(UNUSED(const char *path), UNUSED(const char *mode))
{
    return NULL;
}
void
ui_sb_update_icon(UNUSED(int tag), UNUSED(int active))
{
}
void
ui_sb_update_icon_state(UNUSED(int tag), UNUSED(int state))
{
}
void
ui_sb_update_icon_wp(UNUSED(int tag), UNUSED(int state))
{
}
void
ui_sb_update_icon_write(UNUSED(int tag), UNUSED(int write))
{
}

/* The code the controller gives, see fdc_get_bit_rate(). */
static int
get_bit_rate(UNUSED(void *priv))
{
    return rate_code;
}

int
main(void)
{
    static const struct {
        int code;
        int kbps;
    } rates[] = {
        { 0,     500  },
        { 1,     300  },
        { 1 | 4, 2000 },
        { 2,     250  },
        { 3,     1000 },
    };
    const fdd_ctrl_t ctrl = { .get_bit_rate = get_bit_rate };
    fdd_drive_t     *drv  = &drives[1];

    for (int i = 0; i < FDD_NUM; i++)
        drives[i].id = i;
    tape_drives[0].bus_type  = TAPE_BUS_FDC;
    tape_drives[0].fdd_unit  = 1;
    tape_drives[0].read_only = 1;
    fdd_tape_init();
    CHECK(format.byteperiod != NULL);

    /* Without a controller: 2 ms for a step. */
    CHECK(fdd_tape_step(drv, 1) == 2000);

    drv->ctrl           = &ctrl;
    drv->xfer.step_rate = 15; /* the fastest, 1 ms at 1 Mbps */
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        rate_code = rates[i].code;
        printf("%4d kbps: a step takes %d us, a byte %.1f us\n", rates[i].kbps, fdd_tape_step(drv, 1),
               (double) format.byteperiod(drv) / (double) TIMER_USEC);
        CHECK(fdd_tape_step(drv, 1) == 1000000 / rates[i].kbps);
        CHECK(fdd_tape_step(drv, 6) == 6 * (1000000 / rates[i].kbps));
        CHECK(format.byteperiod(drv) == 8000ULL * TIMER_USEC / (uint64_t) rates[i].kbps);
    }

    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
