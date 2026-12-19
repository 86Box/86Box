/*
 * 86Box    Check all Pentium profiles against the shipping CPU table.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include "pentium_stepping.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); return 1; } } while (0)

int
main(void)
{
    int seen[PENTIUM_STEP_COUNT] = { 0 };
    int bins = 0;
    for (const cpu_family_t *f = cpu_families; f->package; f++) {
        const int supported = !strcmp(f->internal_name, "pentium_p5") || !strcmp(f->internal_name, "pentium_p54c");
        for (const CPU *m = f->cpus; m->cpu_type; m++) {
            CHECK(!pentium_step_for(f, m, 0));
            CHECK(!pentium_step_for(f, m, -1));
            CHECK(!pentium_step_for(f, m, PENTIUM_STEP_COUNT));
            CHECK(!pentium_step_find(f, m, NULL));
            CHECK(!pentium_step_find(f, m, "invalid"));
            int count = 0;
            for (int i = 1; i < PENTIUM_STEP_COUNT; i++) {
                const pentium_step_t *s = pentium_step_for(f, m, i);
                CHECK(pentium_step_find(f, m, pentium_steps[i].spec) == (s ? i : 0));
                if (!s)
                    continue;
                seen[i]++;
                count++;
                CHECK(s->fdiv == (s->signature == 0x513 || s->signature == 0x515 ||
                                  s->signature == 0x521 || s->signature == 0x522));
                CHECK(!strcmp(s->finish, "gold") || !strcmp(s->finish, "ceramic") || !strcmp(s->finish, "ppga"));
                if (m->rspeed == 100000000 && m->multi == 2.0)
                    CHECK(s->signature == 0x525 || s->signature == 0x526);
            }
            CHECK((count > 0) == supported);
            bins += supported;
        }
    }
    for (int i = 1; i < PENTIUM_STEP_COUNT; i++)
        CHECK(seen[i] == (pentium_steps[i].multiplier ? 1 : 2));
    printf("Matched %d Pentium profiles across %d CPU bins.\n", PENTIUM_STEP_COUNT - 1, bins);
    return 0;
}
