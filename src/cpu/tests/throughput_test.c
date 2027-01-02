/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Any timing model against its own part's InstLatx64 dump.
 *
 *          The AMD-K5 has had this instrument since the K5 work started:
 *          k5_throughput_test.c holds that model to measurements taken on
 *          five physical K5 parts. Every other model in the tree has had
 *          nothing of the kind, and much of what they charge comes through
 *          the shared dependency tables in codegen_timing_common.c, which
 *          every model reads, so a change there moves them all. This is the
 *          same instrument, with the model chosen at run time instead of
 *          compiled in, so those changes can be scored against the parts
 *          rather than only against each other.
 *
 *          The replay and the operand sets are throughput_emit.c, shared
 *          with the K5's own test so the two instruments cannot drift. What
 *          is here is the model table, the machine state the models read,
 *          and the scoring.
 *
 *          The measured figures come from a generated header named at build
 *          time:
 *
 *            cc -DTHROUGHPUT_FORMS_H='"<dir>/k6_throughput_forms.h"' ...
 *               src/cpu/tests/throughput_test.c
 *               src/cpu/tests/throughput_emit.c
 *               src/cpu/codegen_timing_common.c <every model's file>
 *
 *          The second half of a before-and-after is the same build against
 *          `git show <base>:` copies of codegen_timing_common.c/.h and the
 *          models, extracted into a scratch directory. Add
 *          -DTHROUGHPUT_NO_K5 to that build when the base has no K5 model:
 *          its control entry then has nothing to link against.
 *
 *          and are produced by src/cpu/tests/k5/gen_throughput_table.py from
 *          the raw dumps. No figure in that
 *          header is typed by hand: the first version of the K5's was
 *          hand-copied and carried five figures no dump contains, which made
 *          the harness report two model faults that do not exist.
 *
 *          Two things the corpus says about itself, and this reports rather
 *          than smooths over:
 *
 *          Corroboration. A figure two or more parts independently produced
 *          is the strongest evidence this corpus holds; a figure one part
 *          produced is the weakest. The K5 has five parts and they measure
 *          every form, so every K5 row is corroborated. Most other families
 *          have one dump, where "the parts agree" is a statement about
 *          nothing. Such a row is still scored -- a gap is a gap, and the
 *          alternative is to measure those families not at all -- but it is
 *          marked and counted apart, so a single reading is never read as
 *          agreement.
 *
 *          Provenance that does not travel. A row can be withheld from
 *          scoring because of what the harness fed the instruction: a square
 *          root of zero, a shift whose count was zero. That is a property of
 *          the instrument and holds on every part it ran on. A row can also
 *          be withheld because the K5 disks in k5/silicon contradict the K5
 *          dump at that encoding, which is a statement about the K5 corpus
 *          and says nothing about a Pentium or a K6. The generator decides
 *          which reasons belong in which model's header; this scores what
 *          the header says.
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
#include <86box/plat_unused.h>
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"
#include "throughput_emit.h"

#ifndef THROUGHPUT_FORMS_H
#    define THROUGHPUT_FORMS_H "k5_throughput_forms.h"
#endif

#define STRINGIFY_(x) #x
#define STRINGIFY(x)  STRINGIFY_(x)

int codegen_block_cycles = 0;

/* The mode the K5 model selects its protected-mode templates on. cpu.c is not
   linked into these tests, so the emulator's own definition is not there to
   read and this stands in for it. Real mode: the dumps were taken under an
   operating system, but no form in the corpus is one the K5 prices
   differently by mode. */
uint16_t cpu_cur_status = 0;

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

/* ------------------------------------------------------------------ */
/* Machine state the models read                                       */
/* ------------------------------------------------------------------ */

/* Bus timings. Held constant across every run so they cancel out of a
   before-and-after comparison, and so two models are compared on their own
   tables rather than on their bus figures. These are the 486DX2 figures from
   cpu_table.c, the same ones timing_regression.c fixes for the same reason.
   No form in this corpus has a memory operand, so nothing here reads them
   except the models' own initialisation. */
int timing_rr  = 1;
int timing_rm  = 2;
int timing_mr  = 3;
int timing_mm  = 3;
int timing_int = 4;
int timing_bnt = 1;
int timing_lock = 0;

cpu_state_t cpu_state;
uint32_t    pccache;
uint8_t    *pccache2;

static CPU  harness_cpu;
CPU        *cpu_s = &harness_cpu;

/* cpu_set() derives this from the CPU type; cpu.c is not linked here, so the
   selected target carries the mask its arm of that switch produces and this
   reads it. It matters: the Pentium model asks for MMX in four places and
   takes different pairing paths by the answer, so a P55C driven without it is
   a P54C wearing the wrong name. */
uint32_t cpu_features;

int
cpu_has_feature(int feature)
{
    return cpu_features & feature;
}

/* Only the 3DNow! 0F 0F path reads this, which no register form in the corpus
   reaches. It exists so the models link, and returns a pointer into a backing
   buffer so that a stray read cannot fault. */
static uint8_t pccache_backing[4096];

uint8_t *
getpccache(UNUSED(uint32_t a))
{
    return pccache_backing;
}

/* The K6 model's 0F 0F suffix read goes through fastreadb() and, inside an
   illegal LOCK chain, codegen_peekb() (throughput_emit.c reads that from the
   image, for the K5); neither is reached here, and these stand in for the
   emulator's definitions so the model links. */
int codegen_timing_peek      = 0;
int mem_a20_reset_line       = 0;
int mem_a20_reset_line_fetch = 0;

uint8_t
readmembl_nh(UNUSED(uint32_t addr))
{
    return 0;
}

/* ------------------------------------------------------------------ */
/* The parts that can be driven                                        */
/* ------------------------------------------------------------------ */

/* One entry per part the tree can be asked to time, because a model file is
   not a part: the P6 model splits Pentium Pro from Pentium II on cpu_type,
   the K6 model splits the original K6 from the later cores, and the Pentium
   model splits P54C from P55C on the MMX feature bit. Each entry names the
   InstLatx64 signatures its figures should come from, so a run says on its
   own face which dump it is claiming to be measured against.
   Feature masks are the ones cpu_set() produces for that CPU type
   (cpu.c: 486 at 806, WinChip 1395, Pentium 1461, Cyrix 1573, K5 1643,
   K6 1717, P6 1814). Note the Cyrix arm: CPU_Cx6x86MX sorts BELOW CPU_CxGX1
   in the cpu_type enum, so the MII gets MMX and CR4 but not MSR. */
static const struct {
    const char       *name;
    codegen_timing_t *timing;
    int               cpu_type;
    uint32_t          features;
    const char       *parts;
} targets[] = {
    { "486",          &codegen_timing_486,      CPU_i486DX,     0,
      "no dump: InstLatx64 has measured no 486" },
    { "pentium",      &codegen_timing_pentium,  CPU_PENTIUM,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME,
      "no dump listed for a P54C" },
    { "pentium-mmx",  &codegen_timing_pentium,  CPU_PENTIUMMMX,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME | CPU_FEATURE_MMX,
      "0000543" },
    { "6x86",         &codegen_timing_686,      CPU_Cx6x86,     CPU_FEATURE_RDTSC,
      "no dump listed for a 6x86" },
    { "mii",          &codegen_timing_686,      CPU_Cx6x86MX,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MMX | CPU_FEATURE_CR4, "0000600, 0000601" },
    { "pentiumpro",   &codegen_timing_p6,       CPU_PENTIUMPRO,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME, "0000617" },
    { "pentium2",     &codegen_timing_p6,       CPU_PENTIUM2,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME | CPU_FEATURE_MMX,
      "a Deschutes dump from the index" },
    { "k6",           &codegen_timing_k6,       CPU_K6,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME | CPU_FEATURE_MMX,
      "0000562, 0000570" },
    { "k6-2",         &codegen_timing_k6,       CPU_K6_2,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME | CPU_FEATURE_MMX
          | CPU_FEATURE_3DNOW,
      "0000580" },
    { "k6-2c",        &codegen_timing_k6,       CPU_K6_2C,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME | CPU_FEATURE_MMX
          | CPU_FEATURE_3DNOW,
      "000058C" },
    { "k6-3",         &codegen_timing_k6,       CPU_K6_3,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME | CPU_FEATURE_MMX
          | CPU_FEATURE_3DNOW,
      "0000591" },
    /* 0000585 is family 5 model 8, "IDT WinChip 2-3D" by its own dump, and
       cpu_table.c gives CPU_WINCHIP cpuid_model 0x540 and CPU_WINCHIP2 0x580.
       So it is a WinChip 2 and not the C6+ the index's ordering suggests: the
       C6 has one dump and the WinChip 2 has two. */
    { "winchip",      &codegen_timing_winchip,  CPU_WINCHIP,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MMX | CPU_FEATURE_MSR | CPU_FEATURE_CR4,
      "0000541" },
    { "winchip2",     &codegen_timing_winchip2, CPU_WINCHIP2,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MMX | CPU_FEATURE_MSR | CPU_FEATURE_CR4
          | CPU_FEATURE_3DNOW,
      "0000585, 0000587" },
#ifndef THROUGHPUT_NO_K5
    /* The control. Running the K5 through this instrument and comparing
       against k5_throughput_test's own run is what says the two are the same
       instrument; k5_model_1_2 is pinned below so no figure depends on a
       default. The two score one row differently on purpose: the K5's test
       reads that model's coverage counters and withholds the row charged to
       the undocumented placeholder, and there is no such counter to read
       here, so CPUID comes out OUTSIDE. Every figure is the same. */
    { "k5",           &codegen_timing_k5,       CPU_K5,
      CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME,
      "0000500, 0000501, 0000511, 0000514, 0000524" },
#endif
};

#define NR_TARGETS ((int) (sizeof(targets) / sizeof(targets[0])))

#include THROUGHPUT_FORMS_H

#define NR_FORMS ((int) (sizeof(forms) / sizeof(forms[0])))

/* ------------------------------------------------------------------ */
/* Scoring                                                             */
/* ------------------------------------------------------------------ */

static const char *
unscored_reason(uint8_t early_out)
{
    switch (early_out) {
        case EARLY_OUT:
            return "VALUE";
        case COUNT_ZERO:
            return "COUNT";
        case DISK:
            return "DISK";
        default:
            return NULL;
    }
}

static void
usage(void)
{
    fprintf(stderr, "usage: throughput_test <target>\n\ntargets:\n");
    for (int i = 0; i < NR_TARGETS; i++)
        fprintf(stderr, "    %-14s parts: %s\n", targets[i].name, targets[i].parts);
}

int
main(int argc, char **argv)
{
    int within         = 0;
    int outside        = 0;
    int single_within  = 0;
    int single_outside = 0;
    int unscored       = 0;
    int target         = -1;

    if (argc != 2) {
        usage();
        return 2;
    }

    for (int i = 0; i < NR_TARGETS; i++) {
        if (!strcmp(argv[1], targets[i].name))
            target = i;
    }

    if (target < 0) {
        fprintf(stderr, "unknown target: %s\n\n", argv[1]);
        usage();
        return 2;
    }

    harness_cpu.cpu_type = targets[target].cpu_type;
    cpu_features         = targets[target].features;

#ifndef THROUGHPUT_NO_K5
    /* The K5 is the only model in the tree that carries two generations of
       templates in one file. Every row of a generated main table is a figure
       the parts agree on, so the generation cannot matter to one; it is set
       anyway so that no figure depends on a default. The generation-split
       rows are the K5's own business and are scored by k5_throughput_test. */
    k5_model_1_2 = 0;
#endif

    printf("InstLatx64 measured silicon against the %s timing model\n", targets[target].name);
    printf("Parts the figures are claimed from: %s\n", targets[target].parts);
    printf("Figures from %s\n", STRINGIFY(THROUGHPUT_FORMS_H));
    printf("Corpus generated for model '%s' from part(s) %s\n",
           THROUGHPUT_MODEL, THROUGHPUT_CORPUS_PARTS);
    printf("Latency is a dependency chain, throughput independent chains, %i copies each.\n",
           NR_COPIES);
    printf("Measured figures are good to about one cycle; a gap inside that is not a fault.\n");
    printf("A row marked VALUE measures an operand-value shortcut the model has no operand\n");
    printf("values to take, and COUNT a shift by CL whose dump figure is the count-of-zero\n");
    printf("case; both are properties of what the harness fed the instruction, so neither is\n");
    printf("scored on any part. DISK marks a form the K5 disks in k5/silicon price differently\n");
    printf("at the same encoding, which is a statement about the K5 corpus alone and appears\n");
    printf("in no other model's header. A row marked * is one no second part corroborates:\n");
    printf("it is scored, and counted apart from the rows that two parts agree on.\n\n");
    printf("%-26s %-15s %-15s %s\n", "form", "latency s/m", "throughput s/m", "");
    printf("--------------------------------------------------------------------------------\n");

    for (int i = 0; i < NR_FORMS; i++) {
        const throughput_form_t *form    = &forms[i];
        int                      has_lat = (form->silicon_latency != NO_MEASUREMENT);
        double                   lat;
        double                   thr;
        double                   dl;
        double                   dt;
        const char              *why;
        char                     name[64];

        lat = throughput_measure(targets[target].timing, form, 1);
        thr = throughput_measure(targets[target].timing, form, 0);

        dl = has_lat ? (lat - form->silicon_latency) : 0.0;
        dt = thr - form->silicon_throughput;

        why = unscored_reason(form->early_out);
        if (why) {
            unscored++;
        } else if ((dl > TOLERANCE) || (dl < -TOLERANCE) || (dt > TOLERANCE) || (dt < -TOLERANCE)) {
            why = "OUTSIDE";
            outside++;
            if (form->uncorroborated)
                single_outside++;
        } else {
            why = "ok";
            within++;
            if (form->uncorroborated)
                single_within++;
        }

        snprintf(name, sizeof(name), "%s%s", form->form, form->uncorroborated ? " *" : "");

        if (has_lat)
            printf("%-26s %5.2f / %-6.2f  %5.2f / %-6.2f  %-8s",
                   name, form->silicon_latency, lat, form->silicon_throughput, thr, why);
        else
            printf("%-26s %5s / %-6.2f  %5.2f / %-6.2f  %-8s",
                   name, "--", lat, form->silicon_throughput, thr, why);

        if (strcmp(why, "ok")) {
            if (has_lat)
                printf(" latency%+.2f", dl);
            printf(" throughput%+.2f", dt);
        }
        printf("\n");
    }

    printf("--------------------------------------------------------------------------------\n");
    printf("%i of %i scored forms land within one cycle on both figures; %i do not.\n",
           within, within + outside, outside);
    printf("%i further row(s) name a reason the dump's figure is not the one to hold this\n"
           "model to, and are printed unscored.\n", unscored);
    if (single_within + single_outside)
        printf("%i of the scored rows rest on one part alone, with no second part to\n"
               "corroborate them: %i within a cycle, %i outside. Read those as one reading,\n"
               "not as agreement.\n",
               single_within + single_outside, single_within, single_outside);
    else
        printf("Every scored row is a figure two or more parts independently produced.\n");
    printf("\nCoverage: %i of the %i forms this corpus is eligible to carry. The rest need a\n"
           "memory operand, an operand value the model does not carry, or an encoding the\n"
           "emitter has no shape for -- see the head of the forms header.\n",
           NR_FORMS, CORPUS_ELIGIBLE_FORMS);

    return outside ? 1 : 0;
}
