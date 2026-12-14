/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-021/022: software specification-derived regression cases only.
 * This test must not be misrepresented as physical-chip validation.
 */
#include "rdv2x/device.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INS(op, d, s2, s1)                                                                         \
    (((uint32_t)(op) << 24) | ((uint32_t)(d) << 16) | ((uint32_t)(s2) << 8) | (s1))
#define LI(d, v) (0x76000000u | ((uint32_t)(d) << 16) | (uint16_t)(v))
#define HALT 0x6d000000u

static void push(rdv_device *d, unsigned *offset, uint32_t word) {
    assert(rdv_memory_write(&d->mem, *offset, 4u, word) == RDV_OK);
    *offset += 4u;
}
static void run(rdv_device *d, unsigned limit) {
    unsigned k;
    rdv_result rc = RDV_OK;
    rdv_risc_host_start(&d->risc, 0);
    for (k = 0; k < limit && !d->risc.halted && !d->risc.faulted; k++) {
        rc = rdv_risc_tick(&d->risc);
        if (rc != RDV_OK && rc != RDV_STALL_DEPENDENCY && rc != RDV_HALT && rc != RDV_STALL_INPUT &&
            rc != RDV_STALL_OUTPUT)
            break;
    }
    if (!d->risc.halted || d->risc.faulted) {
        fprintf(stderr, "not halted: rc=%d err=%d pc=%08x ir=%08x cycles=%llu\n", rc,
                d->risc.last_error, d->risc.fault_pc, d->risc.fault_ir,
                (unsigned long long)d->risc.cycles);
    }
    assert(d->risc.halted && !d->risc.faulted);
}
static void test_all_26_are_dispatchable(void) {
    static const uint8_t added[] = {0x0e, 0x0f, 0x1e, 0x1f, 0x2e, 0x3e, 0x42, 0x4e, 0x4f,
                                    0x52, 0x53, 0x5f, 0x6c, 0x6e, 0x73, 0x74, 0x75, 0x7c,
                                    0x7d, 0x7e, 0x7f, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4};
    unsigned i, count = 0, missing = 0;
    for (i = 0; i < sizeof(added); i++)
        assert(rdv_opcode_info(added[i])->implemented);
    for (i = 0; i < 256; i++) {
        const rdv_opcode *o = rdv_opcode_info(i);
        if (o->cls != RDV_IC_UNDEFINED) {
            count++;
            if (!o->implemented)
                missing++;
        }
    }
    assert(count == 164u && missing == 0u);
}
static void test_abs_f2i_get(void) {
    uint8_t mem[1024] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    d.risc.gpr[130] = 0x80000000u;
    d.risc.gpr[131] = 0xc0200000u; /* float -2.5 */
    d.risc.gpr[132] = 0x12345678u;
    push(&d, &p, INS(0x52, 134, 0, 130)); /* abs S1, not S2 */
    push(&d, &p, INS(0x0f, 135, 131, 0)); /* f2i(-2.5*1)=-3 */
    push(&d, &p, INS(0xc0, 136, 0, 132)); /* getxy */
    push(&d, &p, INS(0xc1, 138, 0, 132)); /* getyx */
    push(&d, &p, INS(0xc2, 140, 0, 132)); /* getra */
    push(&d, &p, INS(0xc3, 142, 0, 132)); /* getgb */
    push(&d, &p, HALT);
    run(&d, 110u);
    assert(d.risc.gpr[134] == 0x80000000u);
    assert(d.risc.gpr[135] == 0xfffffffdu);
    assert(d.risc.gpr[136] == 0x12340000u && d.risc.gpr[137] == 0x56780000u);
    assert(d.risc.gpr[138] == 0x56780000u && d.risc.gpr[139] == 0x12340000u);
    assert(d.risc.gpr[140] == 0x00340000u && d.risc.gpr[141] == 0x00120000u);
    assert(d.risc.gpr[142] == 0x00560000u && d.risc.gpr[143] == 0x00780000u);
}
static void test_f2i_extremes(void) {
    uint32_t cases[][3] = {{0x3f800000u, 0u, 1u},          {0x3fc00000u, 1u, 3u},
                           {0xbf800000u, 0u, 0xffffffffu}, {0xbf400000u, 0u, 0xffffffffu},
                           {0xc0000000u, 0u, 0xfffffffeu}, {0x7f800000u, 0u, 0x7fffffffu},
                           {0xff800000u, 0u, 0x80000000u}, {0x7f7fffffu, 0u, 0x7fffffffu},
                           {0x00000001u, 0u, 0u},          {0x80000001u, 0u, 0xffffffffu},
                           {0x00000000u, 30u, 0u}};
    unsigned i;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t mem[128] = {0};
        rdv_device d;
        unsigned p = 0;
        rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
        d.risc.gpr[130] = cases[i][0];
        d.risc.gpr[131] = cases[i][1];
        push(&d, &p, INS(0x1f, 132, 130, 131));
        push(&d, &p, HALT);
        run(&d, 40u);
        if (d.risc.gpr[132] != cases[i][2])
            fprintf(stderr, "f2i case %u: %08x != %08x\n", i, d.risc.gpr[132], cases[i][2]);
        assert(d.risc.gpr[132] == cases[i][2]);
    }
}
static void test_clip_and_sort(void) {
    uint8_t mem[256] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    d.risc.gpr[128] = 10u;
    d.risc.gpr[129] = 8u; /* clip false */
    d.risc.gpr[130] = 5u;
    d.risc.gpr[131] = 9u;
    d.risc.gpr[132] = 6u;
    d.risc.gpr[133] = 3u;
    push(&d, &p, INS(0x1e, 0, 128, 129)); /* >, clip 0 */
    push(&d, &p, INS(0x0e, 0, 130, 5));   /* <= imm, clip 1 */
    push(&d, &p, INS(0x2e, 0, 130, 132)); /* even 5<=6 true, odd 9<=3 false */
    push(&d, &p, INS(0x3e, 0, 130, 129)); /* even 5<=8 true, odd 9<=8 false */
    push(&d, &p, HALT);
    run(&d, 80u);
    assert(d.risc.clip == 0x94u); /* 1 0 0 1 0 1 in b7:b2 */
    /* sort program separate: S1 has priority in equal-value ties. */
    rdv_risc_reset_held(&d.risc);
    d.risc.gpr[128] = 0x00020000u;
    d.risc.gpr[144] = 0x00010000u;
    d.risc.gpr[160] = 0x00030000u;
    p = 0;
    push(&d, &p, INS(0xc4, 160, 144, 128));
    push(&d, &p, HALT);
    run(&d, 45u);
    assert((d.risc.seg & 0x0777u) == 0x201u); /* Seg0=1,Seg1=0,Seg2=2 */
    assert(d.risc.gpr[128] == 0x00020000u);
}
typedef struct cb_ctx {
    unsigned n;
    uint8_t reg[8];
    uint32_t value[8];
    unsigned pf;
    uint32_t addr;
} cb_ctx;
static rdv_result pixel_cb(void *ctx, uint8_t reg, uint32_t value) {
    cb_ctx *c = (cb_ctx *)ctx;
    assert(c->n < 8u);
    c->reg[c->n] = reg;
    c->value[c->n] = value;
    c->n++;
    return RDV_OK;
}
static rdv_result pf_cb(void *ctx, uint32_t addr) {
    cb_ctx *c = (cb_ctx *)ctx;
    c->pf++;
    c->addr = addr;
    return RDV_OK;
}
static void test_spr_forms(void) {
    uint8_t mem[256] = {0};
    rdv_device d;
    cb_ctx cb = {0};
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    d.risc.gpr[128] = 0xaabbccddu;
    d.risc.gpr[129] = 0x1bu;
    rdv_risc_bind_pixel_registers(&d.risc, &cb, pixel_cb);
    /* Literal Table 2.1 layouts, with deliberately unrelated D/S2/S1 bytes. */
    push(&d, &p, 0x4e123410u);
    push(&d, &p, 0x4fa58011u);
    push(&d, &p, INS(0x5f, 0, 128, 129));
    push(&d, &p, 0x4f00001fu); /* Genuine BIOS form: Sync(31) <- r0. */
    push(&d, &p, HALT);
    run(&d, 55u);
    assert(cb.n == 4u);
    assert(cb.reg[0] == 0x10u && cb.value[0] == 0x1234u);
    assert(cb.reg[1] == 0x11u && cb.value[1] == 0xaabbccddu);
    assert(cb.reg[2] == 0x1bu && cb.value[2] == 0xaabbccddu);
    assert(cb.reg[3] == 31u && cb.value[3] == 0u);
    {
        rdv_instruction decoded;
        char text[64];
        assert(rdv_decode(0x4e123410u, &decoded) == RDV_OK);
        assert(decoded.s1 == 16u && decoded.imm16 == 0x1234u);
        (void)rdv_disassemble(0x4e123410u, text, sizeof(text));
        assert(strcmp(text, "sprii 16, #0x1234") == 0);
        (void)rdv_disassemble(0x4fa58011u, text, sizeof(text));
        assert(strcmp(text, "spri 17, r128") == 0);
    }
    rdv_risc_reset_held(&d.risc);
    rdv_risc_bind_pixel_registers(&d.risc, NULL, NULL);
    p = 0;
    push(&d, &p, 0x4e123410u);
    push(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 20);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_UNIMPLEMENTED);
}
static void test_memory_specials(void) {
    uint8_t mem[1024] = {0};
    rdv_device d;
    cb_ctx cb = {0};
    unsigned p = 0;
    uint32_t v;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    rdv_risc_bind_prefetch(&d.risc, &cb, pf_cb);
    d.risc.gpr[128] = 0x200;
    d.risc.gpr[130] = 0x11223344u;
    d.risc.gpr[131] = 0x55667788u;
    assert(rdv_memory_write(&d.mem, 0x210u, 4, 0x12345678u) == RDV_OK);
    assert(rdv_memory_write(&d.mem, 0x214u, 4, 0xaabbccddu) == RDV_OK);
    push(&d, &p, INS(0x73, 0, 2, 128));    /* pre 0x210 */
    push(&d, &p, INS(0x74, 134, 2, 128));  /* lv r134/135 <- 0x210 */
    push(&d, &p, INS(0x75, 136, 2, 128));  /* lvra r136/137 <- 0x210, prefetch 0x218 */
    push(&d, &p, INS(0x7c, 4, 130, 128));  /* sv 0x220 <- r130/r131 */
    push(&d, &p, INS(0x7d, 6, 130, 128));  /* sy 0x230 */
    push(&d, &p, INS(0x7e, 8, 130, 128));  /* scr 0x240 */
    push(&d, &p, INS(0x7f, 10, 130, 128)); /* scb 0x250 */
    push(&d, &p, HALT);
    run(&d, 90u);
    assert(cb.pf == 2u && cb.addr == 0x218u);
    assert(d.risc.gpr[134] == 0x12345678u && d.risc.gpr[135] == 0xaabbccddu);
    assert(d.risc.gpr[136] == 0x12345678u && d.risc.gpr[137] == 0xaabbccddu);
    assert(rdv_memory_read(&d.mem, 0x220u, 4, &v) == RDV_OK && v == 0x11223344u);
    assert(rdv_memory_read(&d.mem, 0x224u, 4, &v) == RDV_OK && v == 0x55667788u);
    assert(mem[0x230] == 0x11u && mem[0x232] == 0x22u && mem[0x234] == 0x33u &&
           mem[0x236] == 0x44u);
    assert(mem[0x240 + 1] == 0x11u && mem[0x240 + 5] == 0x22u && mem[0x240 + 9] == 0x33u &&
           mem[0x240 + 13] == 0x44u);
    assert(mem[0x250 + 3] == 0x11u && mem[0x250 + 7] == 0x22u && mem[0x250 + 11] == 0x33u &&
           mem[0x250 + 15] == 0x44u);
    assert(mem[0x250 + 2] == 0u);
}
static void test_jump_forms(void) {
    uint8_t mem[256] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    push(&d, &p, 0x6c000004u);     /* jmp 0x10 */
    push(&d, &p, LI(130, 0x1111)); /* delay slot */
    push(&d, &p, LI(131, 0x2222)); /* skipped */
    push(&d, &p, LI(132, 0x3333)); /* skipped */
    push(&d, &p, 0x6e000008u);     /* jmpl absolute 0x20 */
    push(&d, &p, LI(133, 0x4444)); /* delay */
    push(&d, &p, LI(134, 0x5555)); /* skipped */
    push(&d, &p, LI(135, 0x6666)); /* skipped */
    push(&d, &p, HALT);
    run(&d, 80u);
    assert(d.risc.gpr[130] == 0x1111u && d.risc.gpr[131] == 0u);
    assert(d.risc.gpr[133] == 0x4444u && d.risc.gpr[134] == 0u);
    assert(d.risc.gpr[254] == 0x18u);
}
static void test_absolute_rom_branch_with_provided_bytes(void) {
    uint8_t mem[256] = {0};
    uint8_t rom[RDV_ROM_BYTES] = {0};
    rdv_device d;
    unsigned p = 0;
    /* Test-supplied byte array, NOT an invented production EPROM. */
    rom[RDV_ROM_BYTES - 16u] = 0x6du; /* halt at 0xfffffff0 */
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), rom, sizeof(rom));
    push(&d, &p, 0x6cfffffcu);      /* jump to encoded ROM address fffffff0 */
    push(&d, &p, LI(129, 0xabcdu)); /* delay slot executes */
    push(&d, &p, 0x97000000u);      /* invalid wrong-path fetch */
    run(&d, 50u);
    assert(d.risc.gpr[129] == 0xabcdu && d.risc.retired == 3u);
}
static void test_pair_alignment_fault(void) {
    uint8_t mem[256] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    d.risc.gpr[128] = 0x80u;
    push(&d, &p, INS(0x74, 135, 0, 128)); /* odd destination is illegal */
    push(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 20u);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_ALIGNMENT);
}
static void test_seed_requires_real_table(void) {
    uint8_t mem[256] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    d.risc.gpr[130] = 8u;
    assert(rdv_risc_bind_seed_rom(&d.risc, NULL, 0u) == RDV_OK);
    push(&d, &p, INS(0x42, 131, 130, 0));
    push(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 20);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_UNIMPLEMENTED);
    /* Unit-test fixture only: NOT a fabricated production ROM. */
    {
        uint32_t *test_table = (uint32_t *)calloc(8192u, sizeof(uint32_t));
        assert(test_table);
        rdv_risc_reset_held(&d.risc);
        d.risc.gpr[130] = 8u;
        assert(rdv_risc_bind_seed_rom(&d.risc, test_table, 8192u) == RDV_OK);
        test_table[4096] = 0x60000000u;
        p = 0;
        push(&d, &p, INS(0x42, 131, 130, 0));
        push(&d, &p, INS(0x53, 132, 130, 0)); /* register form, same seeded output */
        push(&d, &p, HALT);
        run(&d, 30u);
        assert(d.risc.gpr[131] == 0x06000000u);
        assert(d.risc.gpr[132] == 0x06000000u);
        assert(d.risc.scale == 4u && d.risc.seed_index == 4096u);
        assert(d.risc.seed == 0x60000000u);
        rdv_risc_bind_seed_rom(&d.risc, NULL, 0u);
        free(test_table);
    }
}
int main(void) {
    test_all_26_are_dispatchable();
    test_abs_f2i_get();
    test_f2i_extremes();
    test_clip_and_sort();
    test_spr_forms();
    test_memory_specials();
    test_jump_forms();
    test_pair_alignment_fault();
    test_absolute_rom_branch_with_provided_bytes();
    test_seed_requires_real_table();
    puts("RDV2X Stage1B-1 CPU/controls/memory tests PASS (software specification tests)");
    return 0;
}
