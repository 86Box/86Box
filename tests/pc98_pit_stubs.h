/* A PIT for the standalone PC-98 device tests, whose channel 1 output the test
 * sets.  pc98_pit_device adds it through device_add(). */
#ifndef TEST_PC98_PIT_STUBS_H
#define TEST_PC98_PIT_STUBS_H

#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/pit_fast.h>
#include <86box/plat_unused.h>

pit_intf_t      pit_devs[2];
int             pit_mode = -1;
int             is286, is486, is8086, cpu_16bitbus;
static pit_t    test_pit;
static pitf_t   test_pitf;
static int      pit_out1;
static unsigned pit_resets, pit_gates, pit_out_funcs, pit_load_funcs;
static double   pit_const_set;

const device_t i8253_ext_io_device      = { .name = "Test PIT" };
const device_t i8253_ext_io_fast_device = { .name = "Test Fast PIT" };

/* NULL for any other device. */
static void *
test_pit_add(const device_t *device)
{
    pit_resets = pit_gates = pit_out_funcs = pit_load_funcs = 0;
    if (device == &i8253_ext_io_device)
        return memset(&test_pit, 0, sizeof(test_pit));
    if (device == &i8253_ext_io_fast_device)
        return memset(&test_pitf, 0, sizeof(test_pitf));
    return NULL;
}

void
pit_device_reset(UNUSED(pit_t *dev))
{
    pit_resets++;
}

void
pitf_device_reset(UNUSED(pitf_t *dev))
{
    pit_resets++;
}

void
pit_restart_timer(UNUSED(pit_t *dev))
{
}

static uint8_t
test_pit_read(uint16_t addr, UNUSED(void *priv))
{
    return (uint8_t) (0xa0u | addr);
}

static void
test_pit_write(UNUSED(uint16_t addr), UNUSED(uint8_t val), UNUSED(void *priv))
{
}

static int
test_pit_get_outlevel(UNUSED(void *data), int counter_id)
{
    return (counter_id == 1) ? pit_out1 : 0;
}

static void
test_pit_set_using_timer(UNUSED(void *data), UNUSED(int counter_id), UNUSED(int using_timer))
{
}

static void
test_pit_set_gate(UNUSED(void *data), int counter_id, int gate)
{
    if (gate)
        pit_gates |= 1u << counter_id;
}

static void
test_pit_set_out_func(UNUSED(void *data), int counter_id, void (*func)(int new_out, int old_out, void *priv))
{
    if (func)
        pit_out_funcs |= 1u << counter_id;
}

static void
test_pit_set_load_func(UNUSED(void *data), int counter_id, void (*func)(uint8_t new_m, int new_count))
{
    if (func)
        pit_load_funcs |= 1u << counter_id;
}

static void
test_pit_set_pit_const(UNUSED(void *data), uint64_t pit_const)
{
    pit_const_set = (double) pit_const;
}

#define TEST_PIT_INTF                                \
    {                                                \
        .read            = test_pit_read,            \
        .write           = test_pit_write,           \
        .get_outlevel    = test_pit_get_outlevel,    \
        .set_gate        = test_pit_set_gate,        \
        .set_using_timer = test_pit_set_using_timer, \
        .set_out_func    = test_pit_set_out_func,    \
        .set_load_func   = test_pit_set_load_func,   \
        .set_pit_const   = test_pit_set_pit_const    \
    }
const pit_intf_t pit_classic_intf = TEST_PIT_INTF;
const pit_intf_t pit_fast_intf    = TEST_PIT_INTF;

#endif
