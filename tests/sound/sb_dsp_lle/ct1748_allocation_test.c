/* SPDX-License-Identifier: BSD-3-Clause
 * Verify diagnostic execution cleanup after allocation failures.
 */
#ifdef NDEBUG
#    undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ct1748_exec.h"
#include "ct1748_alu.h"

static void    *test_live[32];
static unsigned test_live_count;
static int      test_armed;
static unsigned test_attempts;
static unsigned test_fail_at;
static char     test_allocation_kinds[64];

static unsigned
test_locate(void *pointer)
{
    unsigned i;
    for (i = 0; i < sizeof(test_live) / sizeof(test_live[0]); i++)
        if (test_live[i] == pointer)
            return i;
    abort();
}

static void
test_remember(void *pointer)
{
    unsigned i;
    if (pointer == NULL)
        return;
    for (i = 0; i < sizeof(test_live) / sizeof(test_live[0]); i++) {
        if (test_live[i] == NULL) {
            test_live[i] = pointer;
            test_live_count++;
            return;
        }
    }
    abort();
}

static int
test_fail_allocation(char kind)
{
    if (!test_armed)
        return 0;
    assert(test_attempts < sizeof(test_allocation_kinds));
    test_allocation_kinds[test_attempts++] = kind;
    return test_fail_at != 0 && test_attempts == test_fail_at;
}

static void *
test_malloc(size_t size)
{
    void *pointer;
    if (test_fail_allocation('m'))
        return NULL;
    pointer = malloc(size);
    test_remember(pointer);
    return pointer;
}

static void *
test_calloc(size_t count, size_t size)
{
    void *pointer;
    if (test_fail_allocation('c'))
        return NULL;
    pointer = calloc(count, size);
    test_remember(pointer);
    return pointer;
}

static void *
test_realloc(void *pointer, size_t size)
{
    unsigned index;
    void    *replacement;
    assert(pointer != NULL && size != 0);
    index = test_locate(pointer);
    if (test_fail_allocation('r'))
        return NULL;
    replacement = realloc(pointer, size);
    if (replacement != NULL)
        test_live[index] = replacement;
    return replacement;
}

static void
test_free(void *pointer)
{
    if (pointer != NULL) {
        test_live[test_locate(pointer)] = NULL;
        assert(test_live_count != 0);
        test_live_count--;
    }
    free(pointer);
}

/* Substitute only allocations made by this test's copy of the executor. */
#define malloc  test_malloc
#define calloc  test_calloc
#define realloc test_realloc
#define free    test_free
#include "../../../src/sound/ct1748_exec.c"
#undef malloc
#undef calloc
#undef realloc
#undef free

int
main(void)
{
    uint32_t words[1023];
    char     baseline[64];
    unsigned i, total;
    void    *cpu;

    for (i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        words[i] = 0x04000000u;
    words[1022] = 0x88000000u;
    cpu = ct1748_exec_create(words, 1023, 0, 0, 0);
    assert(cpu != NULL && test_live_count == 2);
    test_armed = 1;
    assert(ct1748_exec_run(cpu, 1024) == 0);
    test_armed = 0;
    total = test_attempts;
    assert(total > 4 && test_live_count == 2);
    memcpy(baseline, test_allocation_kinds, total);
    ct1748_exec_destroy(cpu);
    assert(test_live_count == 0);

    for (i = 1; i <= total; i++) {
        char     error[192];
        unsigned pc;
        cpu = ct1748_exec_create(words, 1023, 0, 0, 0);
        assert(cpu != NULL && test_live_count == 2);
        test_attempts = 0;
        test_fail_at = i;
        test_armed = 1;
        assert(ct1748_exec_run(cpu, 1024) != 0);
        assert(test_attempts == i && test_live_count == 2);
        assert(memcmp(baseline, test_allocation_kinds, i) == 0);
        assert(strstr(ct1748_exec_error(cpu), "out of memory tracking execution state") != NULL);
        pc = ct1748_exec_pc(cpu);
        snprintf(error, sizeof(error), "%s", ct1748_exec_error(cpu));
        assert(ct1748_exec_run(cpu, UINT_MAX) != 0);
        assert(test_attempts == i && ct1748_exec_pc(cpu) == pc);
        assert(strcmp(error, ct1748_exec_error(cpu)) == 0);
        test_armed = 0;
        ct1748_exec_destroy(cpu);
        assert(test_live_count == 0);
        printf("PASS allocation failure %u/%u kind=%c pc=%u live=0\n", i, total, baseline[i - 1], pc);
    }
    printf("PASS deterministic allocation failures=%u outstanding=0\n", total);
    return 0;
}
