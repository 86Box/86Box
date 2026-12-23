/*
 * 86Box    Desktop Pentium manufacturer revisions.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef EMU_PENTIUM_STEPPING_H
#define EMU_PENTIUM_STEPPING_H

#include <stdint.h>
#include <string.h>
#include "cpu_table.h"

/* Intel 242480-024, identification tables and errata 20 / 23.
   S-spec selects a real package as well as a revision. The index is
   internal only. Configs store the S-spec and zero uses the model defaults. */
typedef struct {
    const char *spec;
    const char *revision;
    unsigned    signature;
    unsigned    mhz;
    double      multiplier; /* zero when the S-spec supports both buses */
    int         fdiv;
    const char *finish;
} pentium_step_t;

static const pentium_step_t pentium_steps[] = {
    { NULL,    NULL,   0,       0, 0,   0, NULL },
    { "Q0399", "B1'",  0x513,  50, 1,   1, "ceramic" },
    { "Q0352", "B1'",  0x513,  60, 1,   1, "ceramic" },
    { "Q0394", "B1'",  0x513,  60, 1,   1, "gold" },
    { "SX753", "B1\"", 0x513,  60, 1,   1, "ceramic" },
    { "SX835", "C1",   0x515,  60, 1,   1, "gold" },
    { "SX948", "D1",   0x517,  60, 1,   0, "gold" },
    { "Q0353", "B1'",  0x513,  66, 1,   1, "ceramic" },
    { "Q0395", "B1'",  0x513,  66, 1,   1, "gold" },
    { "SX754", "B1\"", 0x513,  66, 1,   1, "ceramic" },
    { "SX837", "C1",   0x515,  66, 1,   1, "gold" },
    { "SX950", "D1",   0x517,  66, 1,   0, "gold" },
    { "Q0540", "B1",   0x521,  75, 1.5, 1, "gold" },
    { "SX961", "B5",   0x524,  75, 1.5, 0, "gold" },
    { "SX969", "C2",   0x525,  75, 1.5, 0, "ceramic" },
    { "SY005", "E0",   0x526,  75, 1.5, 0, "ceramic" },
    { "SX879", "B1",   0x521,  90, 1.5, 1, "gold" },
    { "SX923", "B3",   0x522,  90, 1.5, 1, "gold" },
    { "SX957", "B5",   0x524,  90, 1.5, 0, "gold" },
    { "SX968", "C2",   0x525,  90, 1.5, 0, "ceramic" },
    { "SY006", "E0",   0x526,  90, 1.5, 0, "ceramic" },
    { "SX886", "B1",   0x521, 100, 1.5, 1, "gold" },
    { "SX960", "B3",   0x522, 100, 1.5, 1, "gold" },
    { "SX962", "B5",   0x524, 100, 1.5, 0, "gold" },
    { "SX963", "C2",   0x525, 100, 0,   0, "ceramic" },
    { "SY007", "E0",   0x526, 100, 0,   0, "ceramic" },
    { "Q0708", "B5",   0x524, 120, 2,   0, "gold" },
    { "SX994", "C2",   0x525, 120, 2,   0, "ceramic" },
    { "SK110", "cB1",  0x52b, 120, 2,   0, "ceramic" },
    { "SY062", "cC0",  0x52c, 120, 2,   0, "ceramic" },
    { "SY033", "E0",   0x526, 120, 2,   0, "ceramic" },
    { "SK098", "C2",   0x525, 133, 2,   0, "ceramic" },
    { "SK107", "cB1",  0x52b, 133, 2,   0, "ceramic" },
    { "SY022", "cC0",  0x52c, 133, 2,   0, "ceramic" },
    { "SY015", "cC0",  0x52c, 150, 2.5, 0, "ceramic" },
    { "Q0878", "cC0",  0x52c, 150, 2.5, 0, "ppga" },
    { "SY016", "cC0",  0x52c, 166, 2.5, 0, "ceramic" },
    { "SY037", "cC0",  0x52c, 166, 2.5, 0, "ppga" },
    { "SY045", "cC0",  0x52c, 200, 3,   0, "ppga" }
};

#define PENTIUM_STEP_COUNT ((int) (sizeof(pentium_steps) / sizeof(pentium_steps[0])))

static inline const pentium_step_t *
pentium_step_for(const cpu_family_t *family, const CPU *model, int index)
{
    if (index <= 0 || index >= PENTIUM_STEP_COUNT || !family || !model)
        return NULL;
    const pentium_step_t *step = &pentium_steps[index];
    if (step->mhz != model->rspeed / 1000000 ||
        (step->multiplier && step->multiplier != model->multi) ||
        strcmp(family->internal_name, step->signature < 0x520 ? "pentium_p5" : "pentium_p54c"))
        return NULL;
    return step;
}

static inline int
pentium_step_find(const cpu_family_t *family, const CPU *model, const char *spec)
{
    if (spec && *spec)
        for (int i = 1; i < PENTIUM_STEP_COUNT; i++)
            if (!strcmp(spec, pentium_steps[i].spec) && pentium_step_for(family, model, i))
                return i;
    return 0;
}

extern int cpu_stepping;

#endif
