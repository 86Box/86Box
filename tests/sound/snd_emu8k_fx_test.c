#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/snd_emu8k_fx.h>

static unsigned checks;
static unsigned failures;

#define CHECK(expr)                                                        \
    do {                                                                   \
        checks++;                                                          \
        if (!(expr)) {                                                     \
            if (failures < 20)                                             \
                fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                    \
        }                                                                  \
    } while (0)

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
    checks++;
    if (got_u != expected) {
        if (failures < 20)
            fprintf(stderr, "FAIL: %s: got %06X, expected %06X\n", label, got_u, expected);
        failures++;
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
    CHECK(fx != NULL);
    if (!fx)
        return;

    for (size_t k = 0; k < sizeof(vectors) / sizeof(vectors[0]); k++) {
        emu8k_fx_reset(fx);
        emu8k_fx_host_write_reg(fx, 5u, 0x9ABCDEu);
        emu8k_fx_host_write_reg(fx, 6u, 0x123456u);
        emu8k_fx_host_write_reg(fx, 15u, 0x004080u);
        fx->read_queue[0] = sext24(0x173500);
        fx->read_queue[1] = sext24(0x82D7FF);

        /* Run in slot 10; slot 12 writes W of slot 10 to offset 0x2000. */
        emu8k_fx_set_slot(fx, 10u, 0x1000u, vectors[k].word);
        emu8k_fx_set_slot(fx, 12u, 0x2000u, 0x0000u);

        emu8k_fx_step_slot(fx, 10u, zero_bus, 0);
        emu8k_fx_step_slot(fx, 11u, zero_bus, 0);
        emu8k_fx_step_slot(fx, 12u, zero_bus, 0);

        const uint16_t addr = (uint16_t) (((uint32_t) fx->delay_ptr + 0x2000u) & fx->delay_mask);
        char           msg[64];
        snprintf(msg, sizeof(msg), "opcode %04X R6", vectors[k].word);
        check_u24(msg, fx->regs[6], vectors[k].r6);
        snprintf(msg, sizeof(msg), "opcode %04X R5", vectors[k].word);
        check_u24(msg, fx->regs[5], vectors[k].r5);
        snprintf(msg, sizeof(msg), "opcode %04X W", vectors[k].word);
        check_u24(msg, fx->delay_ram[addr], vectors[k].w_mem);
    }

    free(fx);
}

static void
run_delay_test(int dram_k, int control, int reverse, const uint32_t expected[4])
{
    /* Program from https://www.fptr.net/emu8000-effects/delay-test.txt */
    const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    int32_t       out_l = 0, out_r = 0;
    emu8k_fx_t   *fx = calloc(1, sizeof(*fx));
    CHECK(fx != NULL);
    if (!fx)
        return;

    emu8k_fx_reset(fx);
    emu8k_fx_set_ram_size(fx, dram_k);

    for (unsigned i = 0; i < 64u; i++)
        emu8k_fx_set_slot(fx, i, 0x2000u, 0x0030u);

    for (unsigned j = 0; j < 4u; j++) {
        const uint16_t off = (uint16_t) (0x1234u + j * (control ? 1u : 0x4000u));
        const uint16_t w   = (uint16_t) (0x0030u + (reverse ? (4u - j) : (j + 1u)));
        emu8k_fx_set_word(fx, 0u, j * 2u + 1u, w);
        emu8k_fx_set_word(fx, 0u, (j + 2u) * 2u, off);
        emu8k_fx_set_slot(fx, j + 6u, off, 0x8000u);
        emu8k_fx_set_slot(fx, j + 10u, 0x2000u, (uint16_t) (0x0401u + (j << 8)));
    }
    emu8k_fx_set_slot(fx, 14u, 0x2000u, 0x0230u);
    emu8k_fx_set_slot(fx, 15u, 0x2000u, 0x0330u);

    for (int f = 0; f < 4; f++)
        emu8k_fx_process_frame(fx, zero_bus, 0, &out_l, &out_r);

    for (unsigned j = 0; j < 4u; j++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "delay-test dram_k=%d ctrl=%d rev=%d R%u", dram_k, control, reverse, 4u + j);
        check_u24(msg, fx->regs[4u + j], expected[j]);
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

    run_delay_test(64, 1, 0, exp_ctrl);
    run_delay_test(64, 0, 0, exp_16k);
    run_delay_test(64, 0, 1, exp_16k_rev);
    run_delay_test(0, 0, 0, exp_16k); /* fallback defaults to 64K x 4 (16K words) */
    run_delay_test(256, 0, 0, exp_64k);
    run_delay_test(256, 0, 1, exp_64k_rev);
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
    CHECK(fx != NULL);
    if (!fx)
        return;

    emu8k_fx_reset(fx);

    for (unsigned i = 0; i < 64u; i++)
        emu8k_fx_set_slot(fx, i, 0x1000u, 0x3400u);

    emu8k_fx_set_slot(fx, 8u, 0x1000u, 0x0572u);
    emu8k_fx_set_slot(fx, 10u, 0x3000u, 0x3400u);
    emu8k_fx_set_slot(fx, 16u, 0x2D23u, 0xB400u);
    emu8k_fx_set_slot(fx, 20u, 0x1000u, 0x2380u);

    int32_t out_l = 0, out_r = 0;
    for (int n = 0; n < 800; n++) {
        const int32_t bus[4] = { 0, 0, (n == 0) ? 0x100000 : 0, 0 };
        emu8k_fx_process_frame(fx, bus, 0, &out_l, &out_r);
        if (n == 0) {
            CHECK(out_l == 0x1000);
            CHECK(out_r == 0);
        } else if (n == 733) {
            CHECK(out_l == 0);
            CHECK(out_r == 0x0800);
        } else {
            CHECK(out_l == 0);
            CHECK(out_r == 0);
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
    CHECK(fx != NULL);
    if (!fx)
        return;

    emu8k_fx_reset(fx);
    emu8k_fx_load_default_program(fx, NULL, NULL, NULL, NULL);
    for (int i = 0; i < 28; i++)
        emu8k_fx_set_word(fx, (unsigned) (rv_slots[i][0] - 1), rv_slots[i][1], rv_delay[i]);

    int32_t out_l = 0, out_r = 0;
    int     l_hits[4] = { 0 }, r_hits[4] = { 0 };
    int     l_cnt = 0, r_cnt = 0;

    for (int n = 0; n < 16000; n++) {
        const int32_t bus[4] = { (n == 0) ? 100000 : 0, 0, (n == 0) ? 100000 : 0, 0 };
        emu8k_fx_process_frame(fx, bus, 0, &out_l, &out_r);
        if (abs(out_l) > 200 && l_cnt < 4)
            l_hits[l_cnt++] = n;
        if (abs(out_r) > 200 && r_cnt < 4)
            r_hits[r_cnt++] = n;
    }

    CHECK(l_cnt == 4 && r_cnt == 3);
    CHECK(l_hits[0] == 0);
    CHECK(l_hits[1] == 5037);
    CHECK(l_hits[2] == 10173);
    CHECK(l_hits[3] == 15309);
    CHECK(r_hits[0] == 4913);
    CHECK(r_hits[1] == 10049);
    CHECK(r_hits[2] == 15185);

    free(fx);
}

static void
test_timing_and_pipeline_edge_cases(void)
{
    const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    emu8k_fx_t   *fx          = calloc(1, sizeof(*fx));
    CHECK(fx != NULL);
    if (!fx)
        return;

    /* 1. Collision: Ra wins over Rq in 0aBq when a == q. */
    emu8k_fx_reset(fx);
    fx->regs[5] = 0x001000;
    emu8k_fx_set_slot(fx, 10u, 0u, 0x05B5u);
    emu8k_fx_step_slot(fx, 10u, zero_bus, 0);
    check_u24("collision 05B5 R5", fx->regs[5], 0x002000);

    /* 2. Early RF write in 05BF feeds slot 11's offset 0000 and 0aFq gain. */
    emu8k_fx_reset(fx);
    fx->delay_ptr       = 0;
    fx->regs[5]         = 0x000100;
    fx->regs[15]        = 0x000080; /* diff = 0x000080 -> rf>>8 = 0, low byte = 0x80 */
    fx->rf_stage_active = 0;
    fx->rf_stage_prev   = 0;
    emu8k_fx_set_slot(fx, 10u, 0x1000u, 0x05BFu); /* R5 = R5 + RF (0x180); early RF = R5 - RF (0x80) */
    emu8k_fx_set_slot(fx, 11u, 0x0000u, 0x81F5u); /* read at n + 0 + (0x000080>>8), R1 += G8(R5, 0x80) = 0xC0 */
    fx->delay_ram[0] = 0x123450;
    fx->regs[1]      = 0;
    emu8k_fx_step_slot(fx, 10u, zero_bus, 0);
    emu8k_fx_step_slot(fx, 11u, zero_bus, 0);
    check_u24("early RF tap gain", fx->regs[1], 0x0000C0);
    check_u24("early RF read", fx->read_queue[0], 0x123450);

    /* 3. Offset 0002 ignores RF >> 8. */
    emu8k_fx_reset(fx);
    fx->delay_ptr         = 0x0010;
    fx->rf_stage_active   = 0x010000; /* rf >> 8 = 0x0100 */
    fx->delay_ram[0x0012] = 0x00CAFE;
    fx->delay_ram[0x0112] = 0x00BEEF;
    emu8k_fx_set_slot(fx, 0u, 0x0002u, 0x8000u);
    emu8k_fx_step_slot(fx, 0u, zero_bus, 0);
    check_u24("offset 0002 ignores RF", fx->read_queue[0], 0x00CAFE);

    /* 4. Offset 0001 wraps 16-bit before storage mask. */
    emu8k_fx_reset(fx);
    fx->delay_ptr         = 0xFFF0;
    fx->rf_stage_active   = 0x002000; /* rf >> 8 = 0x20 -> 0xFFF0 + 1 + 0x20 = 0x0011 */
    fx->delay_ram[0x0011] = 0x055550;
    emu8k_fx_set_slot(fx, 1u, 0x0001u, 0x8000u);
    emu8k_fx_step_slot(fx, 1u, zero_bus, 0);
    check_u24("offset 0001 wraps 16-bit", fx->read_queue[0], 0x055550);

    /* 5. Slot 63 resets FIFO between early pop and late pop. */
    emu8k_fx_reset(fx);
    fx->read_rd_idx   = 2;
    fx->read_queue[2] = 0x100000; /* early D0 */
    fx->read_queue[0] = 0x250000; /* late D1 after reset to 0 */
    emu8k_fx_set_slot(fx, 63u, 0u, 0x04E5u); /* R5 = D0, R4 = S(D1 - D0) */
    emu8k_fx_step_slot(fx, 63u, zero_bus, 0);
    check_u24("slot63 04E5 R5", fx->regs[5], 0x100000);
    check_u24("slot63 04E5 R4", fx->regs[4], 0x150000);

    /* 6. Bus load suppressed if previous slot wrote R0..R3; late operand sees next_reverb. */
    emu8k_fx_reset(fx);
    emu8k_fx_set_slot(fx, 62u, 0u, 0x00B1u); /* R0 = R0 + R1, R1 = R0 - R1; R0 is late -> sees next_reverb */
    fx->regs[0]               = 0x000100;
    fx->regs[1]               = 0x000010;
    const int32_t next_bus[4] = { 0x001000, 0, 0, 0 };
    emu8k_fx_step_slot(fx, 62u, zero_bus, next_bus[0]);
    check_u24("slot62 late next_reverb R0", fx->regs[0], 0x001010);
    check_u24("slot62 early R1", fx->regs[1], 0x0000F0);
    /* Slot 63 must NOT overwrite R0 with next_bus[0] because slot 62 wrote R0. */
    emu8k_fx_set_slot(fx, 63u, 0u, 0x0000u);
    emu8k_fx_step_slot(fx, 63u, next_bus, 0);
    check_u24("slot63 bus load suppressed", fx->regs[0], 0x001010);

    /* 7. Voice mixer clamp and arithmetic right shift on negative inputs. */
    int32_t       bus[4] = { 0, 0, 0, 0 };
    const uint8_t g[4]   = { 255, 128, 64, 0 };
    emu8k_fx_mix_voice(bus, -65536, 0xFFFF, g);
    /* v = (-65536 * 65535) >> 13 = -524280 (clamped at -524288 if larger) */
    CHECK(bus[2] == -524280);
    CHECK(bus[3] == 0);
    bus[0] = bus[1] = bus[2] = bus[3] = 0;
    emu8k_fx_mix_voice(bus, 100000, 0xFFFF, g);
    CHECK(bus[2] == 524287); /* v clamped at +524287 */

    free(fx);
}

static void
test_chunk_boundary_slot62_next0(void)
{
    /* Verify the 1-sample delayed bus pipeline produces identical output
     * regardless of chunk splitting when slot 62 reads R0 late (03B0). */
    enum { FRAMES = 16 };
    static const int32_t inputs[FRAMES][4] = {
        { 0x010000, 0, 0x001000, 0 }, { 0x020000, 0, 0x002000, 0 },
        { 0x030000, 0, 0x003000, 0 }, { 0x040000, 0, 0x004000, 0 },
        { 0x050000, 0, 0x005000, 0 }, { 0x060000, 0, 0x006000, 0 },
        { 0x070000, 0, 0x007000, 0 }, { 0x080000, 0, 0x008000, 0 },
        { 0x070000, 0, 0x007000, 0 }, { 0x060000, 0, 0x006000, 0 },
        { 0x050000, 0, 0x005000, 0 }, { 0x040000, 0, 0x004000, 0 },
        { 0x030000, 0, 0x003000, 0 }, { 0x020000, 0, 0x002000, 0 },
        { 0x010000, 0, 0x001000, 0 }, { 0x000000, 0, 0x000000, 0 },
    };
    static const int splits[3][5] = {
        { 16, 0, 0, 0, 0 },
        { 1, 1, 1, 1, 12 },
        { 3, 5, 2, 4, 2 },
    };

    emu8k_fx_t *fx = calloc(1, sizeof(*fx));
    CHECK(fx != NULL);
    if (!fx)
        return;

    int32_t out_stereo[3][FRAMES * 2] = { { 0 } };

    for (int s = 0; s < 3; s++) {
        int32_t prev_bus[4] = { 0, 0, 0, 0 };
        emu8k_fx_reset(fx);
        for (unsigned i = 0; i < 64u; i++)
            emu8k_fx_set_slot(fx, i, 0x1000u, 0x0430u); /* harmless R4 = 0 */
        /* Slot 62: R3 = S(late R3 + late R0), R0 = S(old R3 - old R0). */
        emu8k_fx_set_slot(fx, 62u, 0x1000u, 0x03B0u);

        int pos = 0;
        for (int c = 0; c < 5 && pos < FRAMES; c++) {
            const int len = splits[s][c];
            emu8k_fx_process_block(fx, &inputs[pos], prev_bus, &out_stereo[s][pos * 2], len, 1);
            pos += len;
        }
    }

    for (int n = 0; n < FRAMES * 2; n++) {
        CHECK(out_stereo[1][n] == out_stereo[0][n]);
        CHECK(out_stereo[2][n] == out_stereo[0][n]);
    }
    /* Frame 0 must already see inputs[0][0] (0x010000 >> 8 = 0x100) in R3. */
    CHECK(out_stereo[0][1] == 0x100);

    free(fx);
}

static void
test_idle_fast_path_bit_exact(void)
{
    enum { SILENT_FRAMES = 10000 };
    static const int32_t zero_bus[4] = { 0, 0, 0, 0 };

    emu8k_fx_t *ref  = calloc(1, sizeof(*ref));
    emu8k_fx_t *fast = calloc(1, sizeof(*fast));
    int32_t    *zero = calloc((size_t) SILENT_FRAMES * 4u, sizeof(int32_t));
    int32_t    *out  = calloc((size_t) SILENT_FRAMES * 2u, sizeof(int32_t));
    CHECK(ref != NULL && fast != NULL && zero != NULL && out != NULL);
    if (!ref || !fast || !zero || !out) {
        free(ref);
        free(fast);
        free(zero);
        free(out);
        return;
    }

    /* 1. Default guide program with active phase counters must match frame-for-frame. */
    emu8k_fx_reset(ref);
    emu8k_fx_reset(fast);
    emu8k_fx_load_default_program(ref, NULL, NULL, NULL, NULL);
    emu8k_fx_load_default_program(fast, NULL, NULL, NULL, NULL);
    emu8k_fx_host_write_reg(ref, 9u, 0x001234u);
    emu8k_fx_host_write_reg(fast, 9u, 0x001234u);
    emu8k_fx_host_write_reg(ref, 10u, 0x000083u);
    emu8k_fx_host_write_reg(fast, 10u, 0x000083u);
    emu8k_fx_host_write_reg(ref, 13u, 0x008000u);
    emu8k_fx_host_write_reg(fast, 13u, 0x008000u);

    for (int n = 0; n < SILENT_FRAMES; n++) {
        int32_t l = 0, r = 0;
        emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
        CHECK(l == 0 && r == 0);
    }

    int32_t prev_bus[4] = { 0, 0, 0, 0 };
    for (int pos = 0; pos < SILENT_FRAMES; pos += 500) {
        const int len = (SILENT_FRAMES - pos < 500) ? (SILENT_FRAMES - pos) : 500;
        emu8k_fx_process_block(fast, (const int32_t (*)[4]) &zero[pos * 4], prev_bus, &out[pos * 2], len, 1);
    }

    CHECK(fast->idle_capable == 1u);
    CHECK(fast->ram_is_zero == 1u);
    CHECK(fast->delay_ptr == ref->delay_ptr);
    CHECK(fast->rf_stage_active == ref->rf_stage_active);
    CHECK(fast->rf_stage_prev == ref->rf_stage_prev);
    CHECK(fast->write_stage_due == ref->write_stage_due);
    CHECK(fast->write_stage_prev == ref->write_stage_prev);
    CHECK(fast->read_rd_idx == ref->read_rd_idx);
    CHECK(fast->read_wr_idx == ref->read_wr_idx);
    CHECK(fast->prev_writes == ref->prev_writes);
    for (unsigned r = 0; r < EMU8K_FX_REGS; r++)
        CHECK(fast->regs[r] == ref->regs[r]);
    for (int n = 0; n < SILENT_FRAMES * 2; n++)
        CHECK(out[n] == 0);

    /* 2. A program that writes a nonzero constant into R4 must NOT use the idle fast-path. */
    emu8k_fx_reset(fast);
    emu8k_fx_load_default_program(fast, NULL, NULL, NULL, NULL);
    emu8k_fx_set_slot(fast, 62u, 0x1000u, 0x0431u); /* R4 = 0x100000 (not overwritten before frame end) */
    memset(prev_bus, 0, sizeof(prev_bus));
    emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, 16, 1);
    CHECK(fast->idle_capable == 0u);
    check_u24("non-idle program R4", fast->regs[4], 0x100000u);

    free(ref);
    free(fast);
    free(zero);
    free(out);
}

static int32_t
ref_gain(int32_t x, uint32_t k, unsigned bits)
{
    const uint32_t mag = (x >= 0) ? (uint32_t) x : (uint32_t) (~x);
    uint32_t       acc = 0;
    for (unsigned i = 0; i < bits; i++) {
        if ((k >> i) & 1u)
            acc += mag >> (bits - i);
    }
    return (x >= 0) ? (int32_t) acc : -(int32_t) acc;
}

static void
test_gain_tables_exhaustive(void)
{
    const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    emu8k_fx_t   *fx          = calloc(1, sizeof(*fx));
    CHECK(fx != NULL);
    if (!fx)
        return;

    /* Exhaustively exercise every entry of G4 low-nibble rounding table [16][16]. */
    for (unsigned q = 0; q < 16u; q++) {
        for (unsigned lo = 0; lo < 16u; lo++) {
            const int32_t pos = (int32_t) (0x123450u | lo);
            const int32_t neg = -pos - 1;
            const uint16_t op = (uint16_t) (0x4400u | (q << 4));

            emu8k_fx_reset(fx);
            emu8k_fx_host_write_reg(fx, 4u, (uint32_t) pos & 0xFFFFFFu);
            emu8k_fx_set_slot(fx, 10u, 0x1000u, op);
            emu8k_fx_step_slot(fx, 10u, zero_bus, 0);
            check_u24("G4 pos", fx->regs[4], (uint32_t) ref_gain(pos, q, 4u) & 0xFFFFFFu);

            emu8k_fx_reset(fx);
            emu8k_fx_host_write_reg(fx, 4u, (uint32_t) neg & 0xFFFFFFu);
            emu8k_fx_set_slot(fx, 10u, 0x1000u, op);
            emu8k_fx_step_slot(fx, 10u, zero_bus, 0);
            check_u24("G4 neg", fx->regs[4], (uint32_t) ref_gain(neg, q, 4u) & 0xFFFFFFu);
        }
    }

    /* Exhaustively verify G8 across all 256 gain bytes for positive and negative values. */
    static const int32_t vals[] = { 0x12345F, 0x7FFFFF, -0x800000, -1 };
    for (size_t v = 0; v < sizeof(vals) / sizeof(vals[0]); v++) {
        for (unsigned c = 0; c < 256u; c++) {
            emu8k_fx_reset(fx);
            emu8k_fx_host_write_reg(fx, 4u, (uint32_t) vals[v] & 0xFFFFFFu);
            emu8k_fx_set_slot(fx, 10u, 0x1000u, (uint16_t) (0x3400u | c));
            emu8k_fx_step_slot(fx, 10u, zero_bus, 0);
            check_u24("G8", fx->regs[4], (uint32_t) ref_gain(vals[v], c, 8u) & 0xFFFFFFu);
        }
    }

    free(fx);
}

static void
fill_read_nops(emu8k_fx_t *fx)
{
    for (unsigned s = 0; s < EMU8K_FX_SLOTS; s++)
        emu8k_fx_set_slot(fx, s, 0x2000u, 0x8400u);
}

static void
check_fx_state_eq(const char *label, const emu8k_fx_t *fast, const emu8k_fx_t *ref)
{
    CHECK(fast->delay_ptr == ref->delay_ptr);
    CHECK(fast->rf_stage_active == ref->rf_stage_active);
    CHECK(fast->rf_stage_prev == ref->rf_stage_prev);
    CHECK(fast->write_stage_due == ref->write_stage_due);
    CHECK(fast->write_stage_prev == ref->write_stage_prev);
    CHECK(fast->read_rd_idx == ref->read_rd_idx);
    CHECK(fast->read_wr_idx == ref->read_wr_idx);
    CHECK(fast->prev_writes == ref->prev_writes);
    for (unsigned r = 0; r < EMU8K_FX_REGS; r++) {
        if (fast->regs[r] != ref->regs[r]) {
            char msg[80];
            snprintf(msg, sizeof(msg), "%s R%u", label, r);
            check_u24(msg, fast->regs[r], (uint32_t) ref->regs[r] & 0xFFFFFFu);
        } else {
            checks++;
        }
    }
    for (unsigned i = 0; i < 4u; i++)
        CHECK(fast->read_queue[i] == ref->read_queue[i]);
    const uint32_t words = (uint32_t) ref->delay_mask + 1u;
    CHECK(memcmp(fast->delay_ram, ref->delay_ram, words * sizeof(int32_t)) == 0);
}

static void
test_idle_fast_path_regressions(void)
{
    static const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    enum { MAX_FRAMES = 17640 };

    emu8k_fx_t *ref  = calloc(1, sizeof(*ref));
    emu8k_fx_t *fast = calloc(1, sizeof(*fast));
    int32_t    *zero = calloc((size_t) 512 * 4u, sizeof(int32_t));
    int32_t    *out  = calloc((size_t) 512 * 2u, sizeof(int32_t));
    CHECK(ref != NULL && fast != NULL && zero != NULL && out != NULL);
    if (!ref || !fast || !zero || !out) {
        free(ref);
        free(fast);
        free(zero);
        free(out);
        return;
    }

    /* 1a. NOP on R9..RF still sends regs[a] into the write pipeline. */
    emu8k_fx_reset(ref);
    emu8k_fx_reset(fast);
    fill_read_nops(ref);
    fill_read_nops(fast);
    emu8k_fx_set_slot(ref, 10u, 0x2000u, 0x8A00u);
    emu8k_fx_set_slot(ref, 12u, 0x0010u, 0x0400u);
    emu8k_fx_set_slot(ref, 20u, 0x000Fu, 0x8400u);
    emu8k_fx_set_slot(ref, 21u, 0x2000u, 0x8201u);
    emu8k_fx_set_slot(fast, 10u, 0x2000u, 0x8A00u);
    emu8k_fx_set_slot(fast, 12u, 0x0010u, 0x0400u);
    emu8k_fx_set_slot(fast, 20u, 0x000Fu, 0x8400u);
    emu8k_fx_set_slot(fast, 21u, 0x2000u, 0x8201u);

    int32_t prev_bus[4] = { 0, 0, 0, 0 };
    for (int pos = 0; pos < 5000; pos += 500) {
        for (int n = 0; n < 500; n++) {
            int32_t l = 0, r = 0;
            emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
        }
        emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, 500, 1);
    }
    CHECK(fast->idle_capable == 0u);
    emu8k_fx_host_write_reg(ref, 10u, 0x100000u);
    emu8k_fx_host_write_reg(fast, 10u, 0x100000u);
    emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, 512, 1);
    for (int n = 0; n < 512; n++) {
        int32_t l = 0, r = 0;
        emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
        CHECK(out[n * 2] == l && out[n * 2 + 1] == r);
        if (n >= 1)
            CHECK(out[n * 2] == 0x1000);
    }
    check_fx_state_eq("idle-1a-nop-leak", fast, ref);

    /* 1b. 0aFq uses the pipelined RF tap (2 slots earlier), not current RF. */
    emu8k_fx_reset(ref);
    emu8k_fx_reset(fast);
    fill_read_nops(ref);
    fill_read_nops(fast);
    emu8k_fx_set_slot(ref, 30u, 0x2000u, 0x89AAu);
    emu8k_fx_set_slot(ref, 0u, 0x2000u, 0x8F79u);
    emu8k_fx_set_slot(ref, 1u, 0x2000u, 0x8FF9u);
    emu8k_fx_set_slot(fast, 30u, 0x2000u, 0x89AAu);
    emu8k_fx_set_slot(fast, 0u, 0x2000u, 0x8F79u);
    emu8k_fx_set_slot(fast, 1u, 0x2000u, 0x8FF9u);
    emu8k_fx_host_write_reg(ref, 10u, 1u);
    emu8k_fx_host_write_reg(fast, 10u, 1u);

    memset(prev_bus, 0, sizeof(prev_bus));
    for (int pos = 0; pos < MAX_FRAMES; pos += 441) {
        for (int n = 0; n < 441; n++) {
            int32_t l = 0, r = 0;
            emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
        }
        emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, 441, 1);
    }
    CHECK(fast->idle_capable == 0u);
    check_u24("idle-1b-rf-lag RF", fast->regs[15], 0x00693Au);
    check_fx_state_eq("idle-1b-rf-lag", fast, ref);

    /* 1c. Host write to R0..R8 while idle must clear ram_is_zero. */
    emu8k_fx_reset(ref);
    emu8k_fx_reset(fast);
    fill_read_nops(ref);
    fill_read_nops(fast);
    emu8k_fx_set_slot(ref, 7u, 0x0010u, 0x0400u);
    emu8k_fx_set_slot(ref, 8u, 0x2000u, 0x8430u);
    emu8k_fx_set_slot(ref, 20u, 0x3DB8u, 0x8400u);
    emu8k_fx_set_slot(ref, 21u, 0x2000u, 0x8201u);
    emu8k_fx_set_slot(fast, 7u, 0x0010u, 0x0400u);
    emu8k_fx_set_slot(fast, 8u, 0x2000u, 0x8430u);
    emu8k_fx_set_slot(fast, 20u, 0x3DB8u, 0x8400u);
    emu8k_fx_set_slot(fast, 21u, 0x2000u, 0x8201u);

    memset(prev_bus, 0, sizeof(prev_bus));
    for (int pos = 0; pos < 5292; pos += 441) {
        for (int n = 0; n < 441; n++) {
            int32_t l = 0, r = 0;
            emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
        }
        emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, 441, 1);
    }
    CHECK(fast->idle_capable == 1u);
    CHECK(fast->ram_is_zero == 1u);

    emu8k_fx_host_write_reg(ref, 4u, 0x123400u);
    emu8k_fx_host_write_reg(fast, 4u, 0x123400u);
    CHECK(fast->ram_is_zero == 0u);

    int saw_delayed = 0;
    for (int pos = 0; pos < 1000; pos += 200) {
        emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, 200, 1);
        for (int n = 0; n < 200; n++) {
            int32_t l = 0, r = 0;
            emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
            CHECK(out[n * 2] == l && out[n * 2 + 1] == r);
            if (l == 0x1234)
                saw_delayed = 1;
        }
    }
    CHECK(saw_delayed == 1);
    check_fx_state_eq("idle-1c-host-write-r4", fast, ref);

    /* Finding 2. Large negative increment in 0aAq accumulator skip must not overflow. */
    emu8k_fx_reset(ref);
    emu8k_fx_reset(fast);
    fill_read_nops(ref);
    fill_read_nops(fast);
    emu8k_fx_set_slot(ref, 10u, 0x2000u, 0x89AAu);
    emu8k_fx_set_slot(fast, 10u, 0x2000u, 0x89AAu);
    emu8k_fx_host_write_reg(ref, 9u, 0xDF0C9Fu);
    emu8k_fx_host_write_reg(ref, 10u, 0x800001u);
    emu8k_fx_host_write_reg(fast, 9u, 0xDF0C9Fu);
    emu8k_fx_host_write_reg(fast, 10u, 0x800001u);

    memset(prev_bus, 0, sizeof(prev_bus));
    for (int pos = 0; pos < 10000; pos += 500) {
        for (int n = 0; n < 500; n++) {
            int32_t l = 0, r = 0;
            emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
        }
        emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, 500, 1);
    }
    CHECK(fast->idle_capable == 1u);
    CHECK(fast->ram_is_zero == 1u);
    check_fx_state_eq("idle-accum-wrap", fast, ref);

    free(ref);
    free(fast);
    free(zero);
    free(out);
}

static uint32_t
xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void
test_idle_fast_path_random_programs(void)
{
    static const int32_t zero_bus[4] = { 0, 0, 0, 0 };
    static const int     blk_lens[5] = { 441, 512, 333, 497, 617 };

    emu8k_fx_t *ref  = calloc(1, sizeof(*ref));
    emu8k_fx_t *fast = calloc(1, sizeof(*fast));
    int32_t    *zero = calloc(640u * 4u, sizeof(int32_t));
    int32_t    *out  = calloc(640u * 2u, sizeof(int32_t));
    CHECK(ref != NULL && fast != NULL && zero != NULL && out != NULL);
    if (!ref || !fast || !zero || !out) {
        free(ref);
        free(fast);
        free(zero);
        free(out);
        return;
    }

    uint32_t rng     = 0x6D2B79F5u;
    unsigned engaged = 0;

    for (unsigned prog = 0; prog < 600u; prog++) {
        emu8k_fx_reset(ref);
        emu8k_fx_reset(fast);
        fill_read_nops(ref);
        fill_read_nops(fast);

        const unsigned nops = 2u + (xorshift32(&rng) % 6u);
        for (unsigned j = 0; j < nops; j++) {
            const unsigned s    = xorshift32(&rng) & 63u;
            const uint16_t off  = (uint16_t) (xorshift32(&rng) & 0x3FFFu);
            const unsigned pick = xorshift32(&rng) % ((prog & 1u) ? 12u : 14u);
            uint16_t       word = 0x8000u;

            if (pick == 0u) {
                word = (uint16_t) (0x8000u | (((9u + (xorshift32(&rng) % 7u)) << 8)));
            } else if (pick == 1u) {
                const unsigned a = 9u + (xorshift32(&rng) % 7u);
                const unsigned q = 9u + (xorshift32(&rng) % 7u);
                word             = (uint16_t) (0x8000u | (a << 8) | 0xF0u | q);
            } else if (pick == 2u) {
                const unsigned a = 9u + (xorshift32(&rng) % 7u);
                const unsigned q = 9u + (xorshift32(&rng) % 7u);
                word             = (uint16_t) (0x8000u | (a << 8) | 0xA0u | q);
            } else if (pick == 3u) {
                const unsigned a = 9u + (xorshift32(&rng) % 7u);
                const unsigned q = 9u + (xorshift32(&rng) % 7u);
                word             = (uint16_t) (0x8000u | (a << 8) | 0xB0u | q);
            } else if (pick == 4u) {
                const unsigned a = 9u + (xorshift32(&rng) % 7u);
                const unsigned q = 9u + (xorshift32(&rng) % 7u);
                word             = (uint16_t) (0x8000u | (a << 8) | 0xE0u | q);
            } else if (pick == 5u) {
                const unsigned a = 9u + (xorshift32(&rng) % 7u);
                const unsigned p = (xorshift32(&rng) & 1u) ? 0x10u : 0x20u;
                word             = (uint16_t) (0x8000u | (a << 8) | p | (xorshift32(&rng) & 15u));
            } else if (pick == 6u) {
                word = (uint16_t) (0x8000u | (0x6000u) | ((10u + (xorshift32(&rng) & 5u)) << 8) |
                                   (xorshift32(&rng) & 0xFFu));
            } else if (pick == 7u) {
                const unsigned a = 10u + ((xorshift32(&rng) % 3u) * 2u);
                const unsigned q = 10u + ((xorshift32(&rng) % 3u) * 2u);
                word             = (uint16_t) (0x8000u | 0x7000u | (a << 8) | ((xorshift32(&rng) & 15u) << 4) | q);
            } else if (pick == 8u) {
                /* LOAD_IMM / LOAD_D into R9..RF */
                const unsigned a = 9u + (xorshift32(&rng) % 7u);
                word             = (uint16_t) (0x8000u | (a << 8) | ((xorshift32(&rng) & 1u) ? 0x01u : (0x30u | (xorshift32(&rng) & 15u))));
            } else if (pick == 9u) {
                /* WAVE_COARSE / MOV into R9..RF */
                const unsigned a = 9u + (xorshift32(&rng) % 7u);
                const unsigned q = 9u + (xorshift32(&rng) % 7u);
                word             = (uint16_t) (0x8000u | (a << 8) | ((xorshift32(&rng) & 1u) ? 0xC0u : 0x70u) | q);
            } else if (pick == 10u) {
                /* Audio-only delay read/comb/scale */
                const unsigned a = xorshift32(&rng) % 9u;
                const unsigned g = 1u + (xorshift32(&rng) % 5u);
                word             = (uint16_t) (0x8000u | (g << 12) | (a << 8) | (xorshift32(&rng) & 0xFFu));
            } else if (pick == 11u) {
                /* Audio-only write slot */
                const unsigned a = xorshift32(&rng) % 9u;
                word             = (uint16_t) ((a << 8) | (xorshift32(&rng) & 0xFFu));
            } else if (pick == 12u) {
                word = (uint16_t) (xorshift32(&rng) & 0x7FFFu);
            } else {
                word = (uint16_t) (0x8000u | (xorshift32(&rng) & 0x7FFFu));
            }

            emu8k_fx_set_slot(ref, s, off, word);
            emu8k_fx_set_slot(fast, s, off, word);
        }

        for (unsigned r = 9u; r < EMU8K_FX_REGS; r++) {
            const uint32_t v = xorshift32(&rng) & 0xFFFFFFu;
            emu8k_fx_host_write_reg(ref, r, v);
            emu8k_fx_host_write_reg(fast, r, v);
        }

        int32_t prev_bus[4] = { 0, 0, 0, 0 };
        int     pos         = 0;
        int     idx         = 0;
        int     ok          = 1;
        while (pos < 5500) {
            const int len = blk_lens[idx++ % 5];
            emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, len, 1);
            for (int n = 0; n < len; n++) {
                int32_t l = 0, r = 0;
                emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
                if (out[n * 2] != l || out[n * 2 + 1] != r)
                    ok = 0;
            }
            pos += len;
        }
        if (fast->idle_capable && fast->ram_is_zero)
            engaged++;

        if (xorshift32(&rng) & 1u) {
            const unsigned wr_reg = xorshift32(&rng) & 15u;
            const uint32_t wr_val = xorshift32(&rng) & 0xFFFFFFu;
            emu8k_fx_host_write_reg(ref, wr_reg, wr_val);
            emu8k_fx_host_write_reg(fast, wr_reg, wr_val);
            for (int k = 0; k < 2; k++) {
                const int len = blk_lens[(idx + k) % 5];
                emu8k_fx_process_block(fast, (const int32_t (*)[4]) zero, prev_bus, out, len, 1);
                for (int n = 0; n < len; n++) {
                    int32_t l = 0, r = 0;
                    emu8k_fx_process_frame(ref, zero_bus, 0, &l, &r);
                    if (out[n * 2] != l || out[n * 2 + 1] != r)
                        ok = 0;
                }
            }
        }

        CHECK(ok);
        char msg[48];
        snprintf(msg, sizeof(msg), "rand-prog-%u", prog);
        check_fx_state_eq(msg, fast, ref);
    }

    CHECK(engaged >= 50u);

    free(ref);
    free(fast);
    free(zero);
    free(out);
}

int
main(void)
{
    test_reference_opcodes();
    test_gain_tables_exhaustive();
    test_delay_ram_addressing();
    test_stereo_echo_example();
    test_guide_delay_preset();
    test_timing_and_pipeline_edge_cases();
    test_chunk_boundary_slot62_next0();
    test_idle_fast_path_bit_exact();
    test_idle_fast_path_regressions();
    test_idle_fast_path_random_programs();

    if (failures) {
        fprintf(stderr, "emu8k_fx: %u/%u checks FAILED.\n", failures, checks);
        return 1;
    }

    printf("All emu8k_fx tests passed (%u checks).\n", checks);
    return 0;
}
