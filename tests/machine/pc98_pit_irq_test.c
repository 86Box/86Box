/* PC-98 PIT port glue: a counter 0 control word drops a stale IRQ0 request
   (86Box issue #10033, Steam Heart's sound effects). */
#include <stdint.h>
#include <stdio.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/pic.h>

typedef struct pc98_mb_t {
    void *pit;
} pc98_mb_t;

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

static unsigned writes, last_reg, cleared;
static uint8_t  last_val;

static void
test_pit_write(uint16_t addr, uint8_t val, void *priv)
{
    (void) priv;
    writes++;
    last_reg = addr;
    last_val = val;
}

pit_intf_t pit_devs[2] = { { .write = test_pit_write } };

void
picint_common(uint16_t num, int level, int set, uint8_t *irq_state)
{
    (void) irq_state;
    if (!set && (level == PIC_IRQ_EDGE))
        cleared |= num;
}

#include "pc98_pit_out.inc"

static void
reset(void)
{
    writes = last_reg = cleared = 0;
    last_val = 0;
}

static void
check_write(uint16_t port, uint8_t val, unsigned reg, unsigned expect_clear)
{
    pc98_mb_t d = { 0 };

    reset();
    pit_out(port, val, &d);
    CHECK(writes == 1);
    CHECK(last_reg == reg);
    CHECK(last_val == val);
    CHECK(cleared == expect_clear);
}

int
main(void)
{
    /* Counter 0 mode 2, LSB/MSB, as PCMDRV writes before its first sample. */
    check_write(0x77, 0x34, 3, 1);
    check_write(0x3fdf, 0x34, 3, 1);
    check_write(0x77, 0x30, 3, 1);
    /* A counter 0 latch command leaves the request alone. */
    check_write(0x77, 0x00, 3, 0);
    /* Control words for counters 1 and 2 and read-back leave IRQ0 alone. */
    check_write(0x77, 0x76, 3, 0);
    check_write(0x77, 0xb6, 3, 0);
    check_write(0x77, 0xc2, 3, 0);
    /* Count bytes go to the counter without touching the PIC. */
    check_write(0x71, 0x7c, 0, 0);
    check_write(0x73, 0x7c, 1, 0);
    check_write(0x75, 0x7c, 2, 0);
    check_write(0x3fd9, 0x9a, 0, 0);

    printf("%u checks, %u failures\n", checks, failures);
    return failures != 0;
}
