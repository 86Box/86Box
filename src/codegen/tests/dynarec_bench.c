/*
 * CLI entry point for the headless x86-64 dynarec benchmark & validation harness.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen_profile.h"
#include "dynarec_harness.h"

static void
usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --validate           Run CPU correctness suite (dynarec vs interpreter)\n"
            "  --list               List deterministic benchmark workloads\n"
            "  --workload <name>    Run a single workload\n"
            "  --all                Run all benchmark workloads\n"
            "  --scale <float>      Iteration multiplier (default: 1.0)\n"
            "  --profile-csv        Emit CODEGEN_PROFILE CSV output (requires -DCODEGEN_PROFILE=ON)\n",
            prog);
}

int
main(int argc, char **argv)
{
    int         do_validate    = 0;
    int         do_list        = 0;
    int         do_all         = 0;
    int         profile_csv    = 0;
    double      scale          = 1.0;
    const char *workload_name  = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--validate") == 0) {
            do_validate = 1;
        } else if (strcmp(argv[i], "--list") == 0) {
            do_list = 1;
        } else if (strcmp(argv[i], "--all") == 0) {
            do_all = 1;
        } else if (strcmp(argv[i], "--profile-csv") == 0) {
            profile_csv = 1;
        } else if (strcmp(argv[i], "--workload") == 0 && i + 1 < argc) {
            workload_name = argv[++i];
        } else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            scale = atof(argv[++i]);
        } else {
            usage(argv[0]);
            return 1;
        }
    }

    if (!do_validate && !do_list && !do_all && !workload_name) {
        usage(argv[0]);
        return 1;
    }

    if (do_list) {
        dynarec_list_workloads();
        return 0;
    }
    if (do_validate) {
        if (dynarec_run_validation_suite() != 0)
            return 1;
    }
    if (workload_name) {
#ifdef CODEGEN_PROFILE
        if (profile_csv)
            codegen_profile_dump_csv_header();
#endif
        if (dynarec_run_workload_by_name(workload_name, scale, profile_csv) != 0)
            return 1;
    }
    if (do_all) {
        if (dynarec_run_all_workloads(scale, profile_csv) != 0)
            return 1;
    }

    return 0;
}
