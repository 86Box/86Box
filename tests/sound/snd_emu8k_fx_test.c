#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/snd_emu8k_fx.h>

static int32_t
sext24(uint32_t x)
{
    x &= 0xFFFFFFu;
    return (x & 0x800000u) ? (int32_t) (x | 0xFF000000u) : (int32_t) x;
}

static void
check_u24(const char *label, int32_t got, uint32_t expected)
{
    const uint32_t got_u = (uint32_t) got & 0xFFFFFFu;
    if (got_u != expected) {
        fprintf(stderr, "FAIL: %s: got %06X, expected %06X\n", label, got_u, expected);
        exit(1);
    }
}

static void
test_reference_opcodes(void)
{
    /* Reference table from https://www.fptr.net/emu8000-effects/index.html#emulation
     * Initial state: R5 = 9ABCDE, R6 = 123456, RF = 004080,
     * first D = 173500, second D = 82D7FF. */
    static const struct {
        uint16_t word;
        uint32_t r6;
        uint32_t r5;
        uint32_t w_mem;
    } vectors[] = {
        { 0x0601, 0x173500, 0x9ABCDE, 0x173500 },
        { 0x0618, 0x0E1AD5, 0x9ABCDE, 0x194100 },
        { 0x062A, 0x2295B5, 0x9ABCDE, 0xFC96DF },
        { 0x0655, 0x0048D1, 0x9ABCDE, 0x0048D0 },
        { 0x06B5, 0xACF134, 0x777778, 0xACF3FF },
        { 0x06C5, 0xFEAD7F, 0x9ABCDE, 0xFEAD7F },
        { 0x06D5, 0x123463, 0x9ABCDE, 0x123400 },
        { 0x06E5, 0x800000, 0x173500, 0x8003FF },
        { 0x06F5, 0xDF92C6, 0x9ABCDE, 0xDF93FF },
        { 0x36FF, 0x12221E, 0x9ABCDE, 0x122200 },
    };

    const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    emu8k_fx_t   *fx          = calloc(1, sizeof(*fx));
    assert(fx != NULL);

    for (size_t k = 0; k < sizeof(vectors) / sizeof(vectors[0]); k++) {
        emu8k_fx_reset(fx);
        fx->r[5]   = sext24(0x9ABCDE);
        fx->r[6]   = sext24(0x123456);
        fx->r[15]  = sext24(0x004080);
        fx->tap[0] = fx->r[15];
        fx->tap[1] = fx->r[15];
        fx->buf[0] = sext24(0x173500);
        fx->buf[1] = sext24(0x82D7FF);

        /* Run in slot 10; slot 12 writes W of slot 10 to offset 0x2000. */
        fx->off[10] = 0x1000;
        fx->op[10]  = vectors[k].word;
        fx->off[12] = 0x2000;
        fx->op[12]  = 0x0000;

        emu8k_fx_slot(fx, 10, zero_bus, 0);
        emu8k_fx_slot(fx, 11, zero_bus, 0);
        emu8k_fx_slot(fx, 12, zero_bus, 0);

        const uint16_t addr = (uint16_t) (((uint32_t) fx->n + 0x2000u) & fx->ram_mask);
        char           msg[64];
        snprintf(msg, sizeof(msg), "opcode %04X R6", vectors[k].word);
        check_u24(msg, fx->r[6], vectors[k].r6);
        snprintf(msg, sizeof(msg), "opcode %04X R5", vectors[k].word);
        check_u24(msg, fx->r[5], vectors[k].r5);
        snprintf(msg, sizeof(msg), "opcode %04X W", vectors[k].word);
        check_u24(msg, fx->ram[addr], vectors[k].w_mem);
    }

    free(fx);
}

static void
run_delay_test(uint16_t ram_mask, int control, int reverse, const uint32_t expected[4])
{
    /* Program from https://www.fptr.net/emu8000-effects/delay-test.txt */
    const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    int32_t       out_l = 0, out_r = 0;
    emu8k_fx_t   *fx = calloc(1, sizeof(*fx));
    assert(fx != NULL);

    emu8k_fx_reset(fx);
    fx->ram_mask = ram_mask;

    for (int i = 0; i < 64; i++) {
        fx->off[i] = 0x2000;
        fx->op[i]  = 0x0030;
    }
    for (int j = 0; j < 4; j++) {
        const uint16_t off = (uint16_t) (0x1234 + j * (control ? 1 : 0x4000));
        fx->op[j]          = (uint16_t) (0x0030 + (reverse ? (4 - j) : (j + 1)));
        fx->off[j + 2]     = off;
        fx->off[j + 6]     = off;
        fx->op[j + 6]      = 0x8000;
        fx->op[j + 10]     = (uint16_t) (0x0401 + (j << 8));
    }
    fx->op[14] = 0x0230;
    fx->op[15] = 0x0330;

    for (int f = 0; f < 4; f++)
        emu8k_fx_frame(fx, zero_bus, 0, &out_l, &out_r);

    for (int j = 0; j < 4; j++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "delay-test mask=%04X ctrl=%d rev=%d R%d", ram_mask, control, reverse, 4 + j);
        check_u24(msg, fx->r[4 + j], expected[j]);
    }

    free(fx);
}

static void
test_delay_ram_addressing(void)
{
    static const uint32_t exp_ctrl[4]    = { 0x100000, 0x200000, 0x300000, 0x400000 };
    static const uint32_t exp_16k[4]     = { 0x400000, 0x400000, 0x400000, 0x400000 };
    static const uint32_t exp_16k_rev[4] = { 0x100000, 0x100000, 0x100000, 0x100000 };
    static const uint32_t exp_64k[4]     = { 0x100000, 0x200000, 0x300000, 0x400000 };
    static const uint32_t exp_64k_rev[4] = { 0x400000, 0x300000, 0x200000, 0x100000 };

    run_delay_test(EMU8K_FX_RAM_MASK_16K, 1, 0, exp_ctrl);
    run_delay_test(EMU8K_FX_RAM_MASK_16K, 0, 0, exp_16k);
    run_delay_test(EMU8K_FX_RAM_MASK_16K, 0, 1, exp_16k_rev);
    run_delay_test(EMU8K_FX_RAM_MASK_64K, 0, 0, exp_64k);
    run_delay_test(EMU8K_FX_RAM_MASK_64K, 0, 1, exp_64k_rev);
}

static void
test_stereo_echo_example(void)
{
    /* Stereo echo example from index.html:
     * slot 8:  0572 (R5 = R2)
     * slot 10: 3000, 3400 (write W of slot 8 at offset 3000)
     * slot 16: 2D23, B400 (read offset 2D23 = 733 samples ago)
     * slot 20: 2380 (R3 = S(R3 + G8(D, 0x80))) */
    emu8k_fx_t *fx = calloc(1, sizeof(*fx));
    assert(fx != NULL);
    emu8k_fx_reset(fx);

    for (int i = 0; i < 64; i++) {
        fx->off[i] = 0x1000;
        fx->op[i]  = 0x3400;
    }
    fx->op[8]   = 0x0572;
    fx->off[10] = 0x3000;
    fx->off[16] = 0x2D23;
    fx->op[16]  = 0xB400;
    fx->op[20]  = 0x2380;

    int32_t out_l = 0, out_r = 0;
    for (int n = 0; n < 800; n++) {
        const int32_t bus[4] = { 0, 0, (n == 0) ? 0x100000 : 0, 0 };
        emu8k_fx_frame(fx, bus, 0, &out_l, &out_r);
        if (n == 0) {
            assert(out_l == 0x1000);
            assert(out_r == 0);
        } else if (n == 733) {
            assert(out_l == 0);
            assert(out_r == 0x0800);
        } else {
            assert(out_l == 0);
            assert(out_r == 0);
        }
    }

    free(fx);
}

static void
test_guide_delay_preset(void)
{
    /* Creative guide program patched with Delay preset (preset 6). */
    static const uint8_t rv_slots[28][2] = {
        { 1, 0x03 }, { 1, 0x05 }, { 4, 0x1F }, { 1, 0x07 }, { 2, 0x14 }, { 2, 0x16 }, { 1, 0x0F },
        { 1, 0x17 }, { 1, 0x1F }, { 2, 0x07 }, { 2, 0x0F }, { 2, 0x17 }, { 2, 0x1D }, { 2, 0x1F },
        { 3, 0x01 }, { 3, 0x03 }, { 1, 0x09 }, { 1, 0x0B }, { 1, 0x11 }, { 1, 0x13 }, { 1, 0x19 },
        { 1, 0x1B }, { 2, 0x01 }, { 2, 0x03 }, { 2, 0x09 }, { 2, 0x0B }, { 2, 0x11 }, { 2, 0x13 }
    };
    static const uint16_t rv_delay[28] = {
        0xB4FF, 0xA470, 0x9500, 0x84B5, 0x333A, 0x39B5, 0x7204, 0x7204, 0x7204, 0x7204,
        0x7204, 0x72F4, 0x4400, 0x4500, 0xA4FF, 0xA5FF, 0x8420, 0x8520, 0x8420, 0x8520,
        0x8420, 0x8520, 0x8420, 0x8520, 0x8420, 0x8520, 0x8420, 0x8520
    };

    emu8k_fx_t *fx = calloc(1, sizeof(*fx));
    assert(fx != NULL);
    emu8k_fx_reset(fx);
    emu8k_fx_load_default_program(fx, NULL, NULL, NULL, NULL);
    for (int i = 0; i < 28; i++)
        emu8k_fx_set_word(fx, (unsigned) (rv_slots[i][0] - 1), rv_slots[i][1], rv_delay[i]);

    int32_t out_l = 0, out_r = 0;
    int     l_hits[4] = { 0 }, r_hits[4] = { 0 };
    int     l_cnt = 0, r_cnt = 0;

    for (int n = 0; n < 16000; n++) {
        const int32_t bus[4] = { (n == 0) ? 100000 : 0, 0, (n == 0) ? 100000 : 0, 0 };
        emu8k_fx_frame(fx, bus, 0, &out_l, &out_r);
        if (abs(out_l) > 200 && l_cnt < 4)
            l_hits[l_cnt++] = n;
        if (abs(out_r) > 200 && r_cnt < 4)
            r_hits[r_cnt++] = n;
    }

    assert(l_cnt == 4 && r_cnt == 3);
    assert(l_hits[0] == 0);
    assert(l_hits[1] == 5037);
    assert(l_hits[2] == 10173);
    assert(l_hits[3] == 15309);
    assert(r_hits[0] == 4913);
    assert(r_hits[1] == 10049);
    assert(r_hits[2] == 15185);

    free(fx);
}

static void
test_timing_and_pipeline_edge_cases(void)
{
    const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    emu8k_fx_t   *fx          = calloc(1, sizeof(*fx));
    assert(fx != NULL);

    /* 1. Collision: Ra wins over Rq in 0aBq when a == q. */
    emu8k_fx_reset(fx);
    fx->r[5]   = 0x001000;
    fx->op[10] = 0x05B5;
    emu8k_fx_slot(fx, 10, zero_bus, 0);
    check_u24("collision 05B5 R5", fx->r[5], 0x002000);

    /* 2. Early RF write in 05BF feeds slot 11's offset 0000 and 0aFq gain. */
    emu8k_fx_reset(fx);
    fx->n        = 0;
    fx->r[5]     = 0x000100;
    fx->r[15]    = 0x000080; /* diff = 0x000080 -> rf>>8 = 0, low byte = 0x80 */
    fx->tap[0]   = 0;
    fx->tap[1]   = 0;
    fx->off[10]  = 0x1000;
    fx->op[10]   = 0x05BF; /* R5 = R5 + RF (0x180); early RF = R5 - RF (0x80) */
    fx->off[11]  = 0x0000;
    fx->op[11]   = 0x81F5; /* read at n + 0 + (0x000080>>8), R1 += G8(R5, 0x80) = 0xC0 */
    fx->ram[0]   = 0x123450;
    fx->r[1]     = 0;
    emu8k_fx_slot(fx, 10, zero_bus, 0);
    emu8k_fx_slot(fx, 11, zero_bus, 0);
    check_u24("early RF tap gain", fx->r[1], 0x0000C0);
    check_u24("early RF read", fx->buf[0], 0x123450);

    /* 3. Offset 0002 ignores RF >> 8. */
    emu8k_fx_reset(fx);
    fx->n        = 0x0010;
    fx->tap[0]   = 0x010000; /* rf >> 8 = 0x0100 */
    fx->ram[0x0012] = 0x00CAFE;
    fx->ram[0x0112] = 0x00BEEF;
    fx->off[0]   = 0x0002;
    fx->op[0]    = 0x8000;
    emu8k_fx_slot(fx, 0, zero_bus, 0);
    check_u24("offset 0002 ignores RF", fx->buf[0], 0x00CAFE);

    /* 4. Offset 0001 wraps 16-bit before storage mask. */
    emu8k_fx_reset(fx);
    fx->n        = 0xFFF0;
    fx->tap[1]   = 0x002000; /* rf >> 8 = 0x20 -> 0xFFF0 + 1 + 0x20 = 0x0011 */
    fx->ram[0x0011] = 0x055550;
    fx->off[1]   = 0x0001;
    fx->op[1]    = 0x8000;
    emu8k_fx_slot(fx, 1, zero_bus, 0);
    check_u24("offset 0001 wraps 16-bit", fx->buf[0], 0x055550);

    /* 5. Slot 63 resets FIFO between early pop and late pop. */
    emu8k_fx_reset(fx);
    fx->head   = 2;
    fx->buf[2] = 0x100000; /* early D0 */
    fx->buf[0] = 0x250000; /* late D1 after reset to 0 */
    fx->op[63] = 0x04E5;   /* R5 = D0, R4 = S(D1 - D0) */
    emu8k_fx_slot(fx, 63, zero_bus, 0);
    check_u24("slot63 04E5 R5", fx->r[5], 0x100000);
    check_u24("slot63 04E5 R4", fx->r[4], 0x150000);

    /* 6. Bus load suppressed if previous slot wrote R0..R3; late operand sees next0. */
    emu8k_fx_reset(fx);
    fx->op[62] = 0x00B1; /* R0 = R0 + R1, R1 = R0 - R1; R0 is late -> sees next0 */
    fx->r[0]   = 0x000100;
    fx->r[1]   = 0x000010;
    const int32_t next_bus[4] = { 0x001000, 0, 0, 0 };
    emu8k_fx_slot(fx, 62, zero_bus, next_bus[0]);
    check_u24("slot62 late next0 R0", fx->r[0], 0x001010);
    check_u24("slot62 early R1", fx->r[1], 0x0000F0);
    /* Slot 63 must NOT overwrite R0 with next_bus[0] because slot 62 wrote R0. */
    fx->op[63] = 0x0000;
    emu8k_fx_slot(fx, 63, next_bus, 0);
    check_u24("slot63 bus load suppressed", fx->r[0], 0x001010);

    /* 7. Voice mixer clamp and arithmetic right shift on negative inputs. */
    int32_t       bus[4] = { 0, 0, 0, 0 };
    const uint8_t g[4]   = { 255, 128, 64, 0 };
    emu8k_fx_mix_voice(bus, -65536, 0xFFFF, g);
    /* v = (-65536 * 65535) >> 13 = -524280 (clamped at -524288 if larger) */
    assert(bus[2] == -524280);
    assert(bus[3] == 0);
    bus[0] = bus[1] = bus[2] = bus[3] = 0;
    emu8k_fx_mix_voice(bus, 100000, 0xFFFF, g);
    assert(bus[2] == 524287); /* v clamped at +524287 */

    free(fx);
}

int
main(void)
{
    test_reference_opcodes();
    test_delay_ram_addressing();
    test_stereo_echo_example();
    test_guide_delay_preset();
    test_timing_and_pipeline_edge_cases();
    printf("All emu8k_fx tests passed.\n");
    return 0;
}
