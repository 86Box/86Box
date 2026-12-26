/*
 * Tests for IBM EGA secondary-display switch settings.
 */
#include <stdarg.h>
#include <stdio.h>

#include "../../src/video/vid_ega.c"

void
pclog(const char *format, ...)
{
    (void) format;
}

monitor_t *video_primary_monitor;

int
ati_eeprom_read(ati_eeprom_t *eeprom)
{
    (void) eeprom;
    return 0;
}

int
main(void)
{
    static const struct {
        int primary;
        int monitor;
        int expected;
    } cases[] = {
        { VIDEO_FLAG_TYPE_MDA, 6, 0 },
        { VIDEO_FLAG_TYPE_MDA, 7, 1 },
        { VIDEO_FLAG_TYPE_MDA, 8, 2 },
        { VIDEO_FLAG_TYPE_MDA, 9, 3 },
        { VIDEO_FLAG_TYPE_MDA, 0x0b, 3 },
        { VIDEO_FLAG_TYPE_CGA, 0x0b | (DISPLAY_GREEN << 4), 5 },
        { VIDEO_FLAG_TYPE_CGA, 6, 5 },
    };
    int failures = 0;
    monitor_t primary = { 0 };
    monitor_t secondary = { 0 };
    ega_t ega = { 0 };

    video_primary_monitor = &primary;
    ega.monitor = &secondary;
    ega.actual_type = EGA_IBM;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int actual = ega_secondary_switches(cases[i].primary, cases[i].monitor);
        if (actual != cases[i].expected) {
            fprintf(stderr, "case %zu: expected %d, got %d\n",
                    i, cases[i].expected, actual);
            failures++;
        }

        egaswitches = actual;
        int bios_value = 0;
        for (int bit = 0; bit < 4; bit++) {
            egaswitchread = 3 - bit;
            bios_value |= ((ega_in(0x3c2, &ega) & 0x10) != 0) << bit;
        }
        if (bios_value != cases[i].expected) {
            fprintf(stderr, "case %zu: BIOS read %d, expected %d\n",
                    i, bios_value, cases[i].expected);
            failures++;
        }
    }

    ega.attrff = 1;
    if (ega_in(0x3da, &ega) != 0xff || ega.attrff != 1) {
        fprintf(stderr, "secondary monochrome EGA responded to CGA status port\n");
        failures++;
    }
    ega_in(0x3ba, &ega);
    if (ega.attrff != 0) {
        fprintf(stderr, "secondary monochrome EGA did not respond to its status port\n");
        failures++;
    }

    return failures != 0;
}
