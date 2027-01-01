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

static void
check_constructor_failures(void)
{
    const uint32_t words[] = {0x88000000u};
    /* Encoded bytes for the same taken-in-place branch. */
    const uint8_t encoded[] = {0x00, 0x00, 0x00, 0x44};
    unsigned variant, failure;
    void *cpu;

    for (variant = 0; variant < 2; variant++) {
        for (failure = 0; failure <= 2; failure++) {
            assert(test_live_count == 0);
            test_attempts = 0;
            test_fail_at = failure;
            test_armed = 1;
            if (variant == 0)
                cpu = ct1748_exec_create(words, 1, 0, 0, 0);
            else
                cpu = ct1748_exec_create_encoded(encoded, sizeof(encoded), 0, 0, 0);
            test_armed = 0;
            if (failure == 0) {
                assert(cpu != NULL && test_attempts == 2 && test_live_count == 2);
                assert(memcmp(test_allocation_kinds, "cm", 2) == 0);
                assert(ct1748_exec_run(cpu, 1) == 0);
                ct1748_exec_destroy(cpu);
            } else {
                assert(cpu == NULL && test_attempts == failure);
                assert(memcmp(test_allocation_kinds, "cm", failure) == 0);
            }
            assert(test_live_count == 0);
        }
    }
    printf("PASS constructor allocation failures=4 outstanding=0\n");
}

static void
check_host_event_failures(int read_event)
{
    uint32_t words[1023];
    char baseline[64];
    unsigned i, total = 0, failure;

    for (i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        words[i] = 0x04000000u;
    /* Keep the foreground initialization separate from vectors 4 and 5. */
    words[0] = 0x88000200u;
    words[4] = 0x88000400u;
    words[5] = 0x88000400u;
    words[8] = read_event ? 0x688e80ffu : 0x688e40ffu;
    words[9] = 0x68830000u;
    words[10] = 0x742b0007u;
    words[11] = 0x62808088u;
    words[12] = 0x88000300u;
    /* A long synthetic handler forces the normal state-tracking growth paths. */
    words[1020] = 0x742b0009u;
    words[1021] = 0x62808088u;
    words[1022] = 0xa8080000u;

    for (failure = 0; failure == 0 || failure <= total; failure++) {
        uint8_t value = 0xcc;
        uint8_t output;
        unsigned pc;
        char error[192];
        int status;
        void *cpu = ct1748_exec_create(words, 1023, 0, 0, 0);

        assert(cpu != NULL && test_live_count == 2);
        assert(ct1748_exec_run(cpu, 16) == 0);
        assert(ct1748_exec_pc(cpu) == 12);
        assert(ct1748_exec_peek_output(cpu, &output) == 0 && output == 7);
        test_attempts = 0;
        test_fail_at = failure;
        test_armed = 1;
        if (read_event)
            status = ct1748_exec_host_read(cpu, &value, 2048);
        else
            status = ct1748_exec_host_exchange(cpu, 0x12, 0x34, 2048);
        if (failure == 0) {
            assert(status == 0 && test_attempts > 4 && test_live_count == 2);
            total = test_attempts;
            memcpy(baseline, test_allocation_kinds, total);
            if (read_event)
                assert(value == 7);
            assert(ct1748_exec_pc(cpu) == 12);
            assert(ct1748_exec_peek_output(cpu, &output) == 0 && output == 9);
        } else {
            assert(status != 0 && test_attempts == failure && test_live_count == 2);
            assert(memcmp(baseline, test_allocation_kinds, failure) == 0);
            assert(value == 0xcc);
            assert(strstr(ct1748_exec_error(cpu), "out of memory tracking execution state") != NULL);
            pc = ct1748_exec_pc(cpu);
            snprintf(error, sizeof(error), "%s", ct1748_exec_error(cpu));
            assert(ct1748_exec_host_read(cpu, &value, UINT_MAX) != 0);
            assert(ct1748_exec_host_exchange(cpu, 0, 0, UINT_MAX) != 0);
            assert(test_attempts == failure && ct1748_exec_pc(cpu) == pc);
            assert(value == 0xcc && strcmp(error, ct1748_exec_error(cpu)) == 0);
        }
        test_armed = 0;
        ct1748_exec_destroy(cpu);
        assert(test_live_count == 0);
    }
    printf("PASS host %s allocation failures=%u outstanding=0\n",
           read_event ? "read" : "exchange", total);
}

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
    check_constructor_failures();
    check_host_event_failures(0);
    check_host_event_failures(1);
    return 0;
}
