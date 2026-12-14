/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- throughput and latency against silicon.
 *
 *          The second K5 instrument. Where the table
 *          2-2 test holds the scheduler to nine instructions of one AMD
 *          worked example, this one holds it to measurements taken on real
 *          K5 parts, one instruction form at a time.
 *
 *          The measurements are the InstLatx64 project's, which runs the
 *          AIDA64/EVEREST instruction-latency harness on physical silicon
 *          and publishes the raw output. Five K5 parts were measured,
 *          spanning both generations.
 *
 *          The method is the harness's own, run against the model instead
 *          of against silicon -- latency as a dependency chain, throughput
 *          as independent copies -- and it lives in throughput_emit.c,
 *          shared with throughput_test.c, which holds every other model in
 *          the tree to its own part the same way.
 *
 *          The measured figures and the encoding of each form live in
 *          k5_throughput_forms.h, which is generated from the corpus. No
 *          number in this test is typed by hand -- see the comment at the
 *          head of that file for why.
 *
 *          Caveat, worth stating where the numbers are used: the measured
 *          figures come through a benchmark harness, include its loop
 *          overhead, and are quantised to whole nanoseconds before
 *          conversion to cycles. They are good to about
 *          one cycle. A disagreement inside a cycle is not evidence of a
 *          model fault; a disagreement of several is.
 *
 *          Runs headless. No VM, no hardware.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"
#include "codegen_timing_k5_defs.h"

int codegen_block_cycles = 0;

/* The mode the model selects its protected-mode templates on. cpu.c is not
   linked into these tests, so the emulator's own definition is not there to
   read and this stands in for it. Real mode unless a row sets it. */
uint16_t cpu_cur_status = 0;

/* cs for the K5's reads of operand bytes past fetchdat, which
   throughput_emit.c's codegen_peekb() takes from its image: 0. */
cpu_state_t cpu_state;

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

/* Zero times an SSA/5 (CPUID model 0), one a 5k86 (models 1, 2 and 3). The
   two generations are not one part -- the dumps split FMUL two to one -- so
   every instrument here says which one it is measuring. */
extern int k5_model_1_2;

/* Instructions the model charged to the undocumented placeholder rather than
   to a row of SDG table 2-1, counted by the model under K5_TIMING_COVERAGE.
   A form that matches silicon by way of the placeholder has confirmed
   nothing, so it is marked in the output rather than counted as agreement. */
extern int k5_undocumented_charges;
extern int k5_silicon_charges;
extern int k5_station_overflows;

/* The encodings, the form table's shape and the tolerance are in
   throughput_emit.h; the operand sets and the replay are throughput_emit.c.
   None of it is K5-specific -- one InstLatx64 harness measured every part --
   and throughput_test.c drives the other models through the same code, so
   the two instruments cannot drift apart on what a form's throughput means.
   What stays here is the coverage the model counts, the two generations and
   the reservation-station check. */

#include "throughput_emit.h"
#include "k5_throughput_forms.h"

#define NR_FORMS ((int) (sizeof(forms) / sizeof(forms[0])))
#define NR_SPLIT_FORMS ((int) (sizeof(split_forms) / sizeof(split_forms[0])))

/* ------------------------------------------------------------------ */
/* Comparison                                                          */
/* ------------------------------------------------------------------ */

int
main(void)
{
    int within             = 0;
    int outside            = 0;
    int outside_documented = 0;
    int from_silicon       = 0;
    int within_silicon     = 0;
    int undocumented       = 0;
    int early_out          = 0;
    int count_zero         = 0;
    int disk               = 0;
    int split_within       = 0;
    int split_outside      = 0;

    /* Every row of the main table is a figure all five parts agree on, so the
       generation cannot matter to it; the rows where it does matter are in
       split_forms[] below and are run twice. Set anyway, so that no figure
       here depends on a default. */
    k5_model_1_2 = 0;

    printf("InstLatx64 measured K5 silicon against the model\n");
    printf("Latency is a dependency chain, throughput independent chains, %i copies each.\n",
           NR_COPIES);
    printf("Only forms all five parts agree on, across both K5 generations.\n");
    printf("Measured figures are good to about one cycle; a gap inside that is not a fault.\n");
    printf("A form marked UNDOC was charged to the undocumented placeholder, not to a\n");
    printf("row of SDG table 2-1 or 2-3, so its agreement or disagreement is not evidence\n");
    printf("either way. A form marked SILICON is also absent from AMD's tables, but the model\n");
    printf("carries a decomposition for it taken out of these same dumps: it is scored, since\n");
    printf("the scheduling on top of it can still be wrong, and counted apart from the forms\n");
    printf("the documents cover. A form marked VALUE is a dump row measuring an operand-value shortcut\n");
    printf("the model has no operand values to take, and is not evidence either. COUNT marks a\n");
    printf("shift by CL whose dump figure is the count-of-zero case, and DISK a form two of the\n");
    printf("K5 disks in k5/silicon price differently at the same encoding; both are charged\n");
    printf("from the disks and scored by k5-silicon, and printed here beside the dump's figure.\n\n");
    printf("%-26s %-15s %-15s %s\n", "form", "latency s/m", "throughput s/m", "");
    printf("--------------------------------------------------------------------------------\n");

    for (int i = 0; i < NR_FORMS; i++) {
        const throughput_form_t *form    = &forms[i];
        int              has_lat = (form->silicon_latency != NO_MEASUREMENT);
        double           lat;
        double           thr;
        double           dl;
        double           dt;
        const char      *why  = "ok";
        int              undoc;
        int              from_dump;
        int              before;
        int              before_si;

        before    = k5_undocumented_charges;
        before_si = k5_silicon_charges;
        lat       = throughput_measure(&codegen_timing_k5, form, 1);
        thr       = throughput_measure(&codegen_timing_k5, form, 0);
        undoc     = (k5_undocumented_charges != before);
        from_dump = (k5_silicon_charges != before_si);

        dl = has_lat ? (lat - form->silicon_latency) : 0.0;
        dt = thr - form->silicon_throughput;

        /* Reasons a row cannot be evidence that the DOCUMENTS are right, and
           they are not exclusive: three of the x87 rows are both undocumented
           and operand-value rows. Counted separately, so no total is inflated
           by another, and printed together.

           SILICON is the third and it is scored, unlike the other two: the
           model has a real decomposition for the form and the arithmetic on
           top of it can still be wrong, so a gap outside tolerance is a
           failure exactly as it is for a documented form. What it must not do
           is join the count of forms AMD's tables document. */
        if (undoc)
            undocumented++;
        if (from_dump)
            from_silicon++;
        if (form->early_out == EARLY_OUT)
            early_out++;
        else if (form->early_out == COUNT_ZERO)
            count_zero++;
        else if (form->early_out == DISK)
            disk++;

        if (undoc && form->early_out)
            why = "UND+VAL";
        else if (undoc)
            why = "UNDOC";
        else if (form->early_out == COUNT_ZERO)
            why = "COUNT";
        else if (form->early_out == DISK)
            why = "DISK";
        else if (form->early_out)
            why = "VALUE";
        else if ((dl > TOLERANCE) || (dl < -TOLERANCE) || (dt > TOLERANCE) || (dt < -TOLERANCE)) {
            why = "OUTSIDE";
            outside++;
            if (!from_dump)
                outside_documented++;
        } else if (from_dump) {
            why = "SILICON";
            within_silicon++;
        } else
            within++;

        if (has_lat)
            printf("%-26s %5.2f / %-6.2f  %5.2f / %-6.2f  %-8s",
                   form->form, form->silicon_latency, lat, form->silicon_throughput, thr, why);
        else
            printf("%-26s %5s / %-6.2f  %5.2f / %-6.2f  %-8s",
                   form->form, "--", lat, form->silicon_throughput, thr, why);

        if (why[0] != 'o') {
            if (has_lat)
                printf(" latency%+.2f", dl);
            printf(" throughput%+.2f", dt);
        }
        printf("\n");
    }

    printf("--------------------------------------------------------------------------------\n");
    printf("%i of %i forms AMD's tables document land within one cycle on both figures;\n"
           "%i do not. A further %i forms AMD does not document are charged from a\n"
           "decomposition taken out of the dumps, and %i of those land within a cycle;\n"
           "they are scored, but they are not evidence that the documents are right, so they\n"
           "are counted apart from the forms that are. A further %i have no timing at all and\n"
           "reach the placeholder, so they are printed with what silicon says and not scored\n"
           "either way. %i rows measure an operand-value shortcut the model has no operand\n"
           "values to take, and are likewise printed and not scored. %i rows are shifts by CL\n"
           "whose dump figure is the count-of-zero case, and %i are forms the K5 disks\n"
           "price differently; both are scored by k5-silicon and printed here unscored.\n",
           within, within + outside_documented, outside_documented,
           from_silicon, within_silicon, undocumented, early_out, count_zero, disk);
    if (outside - outside_documented)
        printf("%i of the silicon-charged forms are outside tolerance, which is a fault in\n"
               "the model and not in their provenance.\n", outside - outside_documented);
    printf("\nCoverage: %i of the %i forms the five dumps agree on. The rest need a memory\n"
           "operand or an operand value the model does not carry -- see the head of\n"
           "k5_throughput_forms.h for what is excluded and why.\n",
           NR_FORMS, CORPUS_ELIGIBLE_FORMS);

    /* The generation-split forms, which the table above is eligible to carry
       none of. Each is run twice, once per generation, against that
       generation's own column -- the model carries a separate template for
       these and this is the only instrument in the tree that can score both
       sides, since the four disks all ran on one model 1 part. */
    printf("\n");
    printf("Forms the two K5 generations do NOT agree on. The model carries a\n");
    printf("separate template for each generation; each row is run twice, against the\n");
    printf("column its own parts measured. A figure the parts of one generation disagree\n");
    printf("about among themselves is printed as -- and not scored.\n\n");
    printf("%-26s %-9s %-15s %s\n", "form", "part", "latency s/m", "throughput s/m");
    printf("--------------------------------------------------------------------------------\n");

    for (int i = 0; i < NR_SPLIT_FORMS; i++) {
        for (int gen = 0; gen < 2; gen++) {
            const throughput_form_t *form = &split_forms[i];
            double  want_lat = gen ? split_forms_gen12[i].latency : form->silicon_latency;
            double  want_thr = gen ? split_forms_gen12[i].throughput : form->silicon_throughput;
            double  lat;
            double  thr;
            int     bad = 0;

            k5_model_1_2 = gen;
            lat          = throughput_measure(&codegen_timing_k5, form, 1);
            thr          = throughput_measure(&codegen_timing_k5, form, 0);

            if ((want_lat != NO_MEASUREMENT)
                && ((lat - want_lat > TOLERANCE) || (want_lat - lat > TOLERANCE)))
                bad = 1;
            if ((want_thr != NO_MEASUREMENT)
                && ((thr - want_thr > TOLERANCE) || (want_thr - thr > TOLERANCE)))
                bad = 1;

            printf("%-26s %-9s ", gen ? "" : form->form,
                   gen ? "model 1/2" : "model 0");
            if (want_lat != NO_MEASUREMENT)
                printf("%6.1f / %-6.2f ", want_lat, lat);
            else
                printf("%6s / %-6.2f ", "--", lat);
            if (want_thr != NO_MEASUREMENT)
                printf("%6.1f / %-6.2f ", want_thr, thr);
            else
                printf("%6s / %-6.2f ", "--", thr);
            printf("%s\n", bad ? "OUTSIDE" : "ok");

            if (bad)
                split_outside++;
            else
                split_within++;
        }
    }
    k5_model_1_2 = 0;

    printf("--------------------------------------------------------------------------------\n");
    printf("%i of %i generation-specific figures land within one cycle; %i do not.\n"
           "One table serving both generations cannot be right about these: FMUL is a\n"
           "factor of two apart, and chapter 2 prints the model 0 answer for it.\n",
           split_within, split_within + split_outside, split_outside);

    /* Reservation-station depths, TRM 2.2.3. Not a timing check: no figure
       above moves when this limit is on or off, because a station fills only
       with ROPs already queued behind their own unit, and a dispatch stall
       then never pushes one past the cycle that unit would have made it wait
       anyway. It is checked here because it is the one structural rule in the
       model that no cycle figure reports, so without a counter it could be
       removed or broken and every test would still pass. This corpus is what
       exercises it: before the limit existed it drove ALU 1 to sixteen entries
       against a depth of two. */
    printf("\nReservation stations (TRM 2.2.3): %i dispatch(es) into a full station.\n",
           k5_station_overflows);
    if (k5_station_overflows) {
        printf("FAIL -- a two- or four-entry FIFO was given more ROPs than it holds. The\n"
               "dispatch gate in decode_stage_flush_k5() is meant to make that impossible.\n");
        return 1;
    }

    return (outside || split_outside) ? 1 : 0;
}
