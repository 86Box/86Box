#ifdef NDEBUG
#    undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../src/device/iab_core.h"

static void
test_switch_board(int type)
{
    iab_core_t c = { 0 };
    uint16_t ranges[1][2];
    int hit;
    int at = type == IAB_AT || type == IAB_PSAT;

    c.type = type;
    c.ram_kb = 2048;
    c.sw_iobase = 0x258;
    c.sw_conv_start_kb = at ? 512 : 256;
    c.sw_ext_start_kb = 1024;
    c.sw_ext_size_kb = at ? 512 : 0;
    assert(iab_core_init(&c) == 0);
    assert(iab_io_ranges(&c, ranges, 1) == 1);
    assert(ranges[0][0] == c.sw_iobase && ranges[0][1] == 8);
    assert(c.conv_base == c.sw_conv_start_kb * 1024);
    assert(c.conv_len == (640 - c.sw_conv_start_kb) * 1024);
    assert(c.conv_ptr == c.ram);
    assert(c.ext_len == c.sw_ext_size_kb * 1024);
    if (at) {
        assert(c.ext_base == 0x100000);
        assert(c.ext_ptr == c.ram + c.conv_len);
    }

    /* Select the first frame and map physical page zero in its first slot. */
    if (at)
        iab_io_write(&c, c.iobase + 1, 0x80, &hit);
    iab_io_write(&c, c.iobase, 0x80, &hit);
    assert(hit);
    assert(iab_io_read(&c, c.iobase, &hit) == 0x80 && hit);
    uint8_t *page = iab_window_ptr(&c, at ? 0xc000 : 0xc400);
    if (!at) {
        iab_io_write(&c, c.iobase + 0x4000, 0x80, &hit);
        page = iab_window_ptr(&c, 0xc400);
    }
    assert(page == c.conv_ptr);
    page[13] = 0x51;
    assert(c.conv_ptr[13] == 0x51);

    if (at) {
        iab_io_write(&c, c.iobase, 0x80 | (c.conv_len / IAB_PAGE), &hit);
        page = iab_window_ptr(&c, 0xc000);
        assert(page == c.ext_ptr);
        page[17] = 0xa2;
        assert(c.ext_ptr[17] == 0xa2);
        assert(c.conv_ptr[17] == 0);
    }
    iab_core_reset(&c);
    assert(c.conv_ptr[13] == 0x51);
    assert(c.conv_len != 0);
    assert(c.ext_len == c.sw_ext_size_kb * 1024);
    iab_core_free(&c);
}

static void
test_invalid_switches(void)
{
    iab_core_t c = { 0 };
    c.type = IAB_AT;
    c.ram_kb = 512;
    c.sw_conv_start_kb = 512;
    c.sw_ext_start_kb = 1024;
    c.sw_ext_size_kb = 512;
    assert(iab_core_init(&c) != 0);
    c.sw_conv_start_kb = 0;
    assert(iab_switch_config_valid(&c));
    c.sw_ext_start_kb = 7500;
    assert(!iab_switch_config_valid(&c));
    c.sw_ext_start_kb = 7680;
    assert(!iab_switch_config_valid(&c));
    c.type = IAB_PC;
    assert(!iab_switch_config_valid(&c));
    c.sw_ext_size_kb = 0;
    c.sw_conv_start_kb = 320;
    assert(iab_switch_config_valid(&c));
    c.sw_conv_start_kb = 321;
    assert(!iab_switch_config_valid(&c));
}

static void
test_psat_piggyback(void)
{
    iab_core_t c = { 0 };
    int hit;
    c.type = IAB_PSAT;
    c.ram_kb = 3584;
    c.sw_iobase = 0x258;
    assert(iab_core_init(&c) == 0);
    assert(c.conv_len == 0 && c.ext_len == 0);
    assert(iab_page_ptr(&c, 0, 95) == c.ram + 95 * IAB_PAGE);
    assert(iab_page_ptr(&c, 0, 96) == NULL);
    assert(iab_page_ptr(&c, 1, 0) == c.ram + 1536 * 1024);
    assert(iab_page_ptr(&c, 1, 127) == c.ram + c.ram_size - IAB_PAGE);
    iab_io_write(&c, 0x259, 0x80, &hit);
    iab_io_write(&c, 0x2258, 0xff, &hit);
    assert(hit && iab_window_ptr(&c, 0xc000) == c.ram + c.ram_size - IAB_PAGE);
    iab_core_free(&c);
}

int
main(void)
{
    test_switch_board(IAB_PC);
    test_switch_board(IAB_PSPC);
    test_switch_board(IAB_AT);
    test_switch_board(IAB_PSAT);
    test_invalid_switches();
    test_psat_piggyback();
    puts("Above Board switch-memory tests passed");
    return 0;
}
