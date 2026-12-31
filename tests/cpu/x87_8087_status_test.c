// SPDX-License-Identifier: GPL-2.0-or-later
// The softfloat status the 8087's handlers build inline: the 8087 flags a
// masked underflow of an exact denormal, the 80187, which runs through the
// same handlers, does not.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"

static const int type_8087 = FPU_8087;

// As 808x.c and vx0.c build the handlers: the macro hides the enumerator.
#define FPU_8087
#include "x87_sf.h"
#include "x87.h"

int fpu_type;

// Leaves nonzero bytes on the stack, for a member left unset to show.
static void __attribute__((noinline))
dirty_stack(int value)
{
    volatile uint8_t bytes[512];

    for (unsigned i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t) value;
}

static struct softfloat_status_t __attribute__((noinline))
handler_status(void)
{
    return i387cw_to_sf_status(0x03ff);
}

static int
check(int type, int expected, const char *what)
{
    int failures = 0;

    fpu_type = type;
    for (int fill = 0; fill < 2; fill++) {
        struct softfloat_status_t status;
        uint8_t                   flag;

        dirty_stack(fill);
        status = handler_status();
        memcpy(&flag, &status.softfloat_underflow_when_exact, 1);
        if (flag != expected) {
            fprintf(stderr, "failed: %s, flag %u, expected %d\n", what, flag, expected);
            failures++;
        }
    }
    return failures;
}

int
main(void)
{
    const int failures = check(type_8087, 1, "8087") + check(FPU_80187, 0, "80187");

    printf("x87 8087 status: %d failure(s)\n", failures);
    return failures != 0;
}
