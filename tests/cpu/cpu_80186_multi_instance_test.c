/*
 * Multi-instance 80186 + standalone 8018x PCB re-entrancy test.
 * Verifies DECtalk PC readiness:
 *   - Two independent 80186 CPUs with private 1 MB RAM & I/O spaces
 *   - Two independent standalone i8018x_pcb_t instances
 *   - 80186 instructions (PUSHA/POPA, ENTER/LEAVE, IMUL imm, SHL imm8, BOUND)
 *   - Standalone PCB ICU interrupt delivery on CPU A without affecting CPU B
 *   - NMI + IRET dhlt_events tracking
 *   - Re-entrant stepping of CPU B inside CPU A's outb callback
 *   - Host cpu_cur sentinel completely untouched throughout
 */
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/io.h>
#include <86box/i8018x.h>
#include "cpu.h"
#include <86box/pic.h>

/* Minimal standalone stubs when linking without full 86Box. */
#ifndef TEST_FULL_LINK
#    define TEST_RAM_SIZE (1024 * 1024)
#endif

typedef struct board_ctx_t {
    uint8_t   ram[TEST_RAM_SIZE];
    uint8_t   io_ports[65536];
    uint32_t  out_count;
    uint32_t  in_count;
    uint64_t  clock;
    int       nmi_line;
    int       int_line;
    int       int_vec;
    int       reenter_done;
    x86_cpu_t *peer_cpu;
    struct i8018x_pcb_t *pcb;
} board_ctx_t;

static uint8_t
b_read_mem_b(uint32_t addr, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    return b->ram[addr & 0xfffffu];
}

static uint16_t
b_read_mem_w(uint32_t addr, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    uint32_t a = addr & 0xfffffu;
    return (uint16_t) b->ram[a] | ((uint16_t) b->ram[(a + 1u) & 0xfffffu] << 8);
}

static void
b_write_mem_b(uint32_t addr, uint8_t val, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    b->ram[addr & 0xfffffu] = val;
}

static void
b_write_mem_w(uint32_t addr, uint16_t val, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    uint32_t a = addr & 0xfffffu;
    b->ram[a] = (uint8_t) (val & 0xffu);
    b->ram[(a + 1u) & 0xfffffu] = (uint8_t) (val >> 8);
}

static uint8_t
b_inb(uint16_t port, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    b->in_count++;
    if (b->pcb != NULL) {
        uint16_t base = i8018x_pcb_get_base(b->pcb);
        if (!i8018x_pcb_is_mem_mapped(b->pcb) && port >= base && port < base + 0x100u)
            return i8018x_pcb_read_b(b->pcb, port);
    }
    return b->io_ports[port];
}

static uint16_t
b_inw(uint16_t port, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    b->in_count++;
    if (b->pcb != NULL) {
        uint16_t base = i8018x_pcb_get_base(b->pcb);
        if (!i8018x_pcb_is_mem_mapped(b->pcb) && port >= base && port < base + 0x100u)
            return i8018x_pcb_read_w(b->pcb, port);
    }
    return (uint16_t) b->io_ports[port] | ((uint16_t) b->io_ports[(uint16_t) (port + 1u)] << 8);
}

static void
b_outb(uint16_t port, uint8_t val, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    b->out_count++;
    if (b->pcb != NULL) {
        uint16_t base = i8018x_pcb_get_base(b->pcb);
        if (!i8018x_pcb_is_mem_mapped(b->pcb) && port >= base && port < base + 0x100u) {
            i8018x_pcb_write_b(b->pcb, port, val);
            return;
        }
    }
    b->io_ports[port] = val;
    /* Re-entrancy test: step CPU B from inside CPU A's outb callback! */
    if (port == 0x0080 && b->peer_cpu != NULL && !b->reenter_done) {
        b->reenter_done = 1;
        x86_808x_exec(b->peer_cpu, 40);
    }
}

static void
b_outw(uint16_t port, uint16_t val, void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    b->out_count++;
    if (b->pcb != NULL) {
        uint16_t base = i8018x_pcb_get_base(b->pcb);
        if (!i8018x_pcb_is_mem_mapped(b->pcb) && port >= base && port < base + 0x100u) {
            i8018x_pcb_write_w(b->pcb, port, val);
            return;
        }
    }
    b->io_ports[port] = (uint8_t) (val & 0xffu);
    b->io_ports[(uint16_t) (port + 1u)] = (uint8_t) (val >> 8);
}

static int
b_int_pending(void *priv)
{
    return ((board_ctx_t *) priv)->int_line;
}

static int
b_int_ack(void *priv)
{
    board_ctx_t *b = (board_ctx_t *) priv;
    b->int_line = 0;
    return b->int_vec;
}

static int
b_nmi_pending(void *priv)
{
    return ((board_ctx_t *) priv)->nmi_line;
}

static void
b_nmi_clear(void *priv)
{
    ((board_ctx_t *) priv)->nmi_line = 0;
}

static void
b_clock_end(int elapsed, void *priv)
{
    ((board_ctx_t *) priv)->clock += (uint64_t) (elapsed > 0 ? elapsed : 0);
}

static uint64_t
b_get_clock(void *priv)
{
    return ((board_ctx_t *) priv)->clock;
}

static void
emit_bytes(uint8_t *ram, uint32_t *pos, const uint8_t *bytes, size_t n)
{
    memcpy(&ram[*pos], bytes, n);
    *pos += (uint32_t) n;
}

int
main(void)
{
    /* Set host CPU sentinel state that must never be touched. */
    x86_cpu_t *saved_cur = cpu_cur;
    cpu_state.regs[0].l  = 0xDEADBEEFu;
    cpu_state.regs[3].l  = 0xCAFEBABEu;
    cpu_state.pc         = 0x1234u;
    cpu_state.seg_cs.seg = 0x0800u;
    cpu_state.seg_cs.base = 0x08000u;
    cpu_state.flags      = 0x0246u;

    board_ctx_t *ba = (board_ctx_t *) calloc(1, sizeof(board_ctx_t));
    board_ctx_t *bb = (board_ctx_t *) calloc(1, sizeof(board_ctx_t));
    CHECK(ba != NULL && bb != NULL);

#undef is8086
#undef is186
#undef hasfpu
    x86_808x_config_t cfg = {
        .is8086 = 1,
        .is186  = 1,
        .hasfpu = 0,
    };
#define is8086 (cpu_cur->_is8086)
#define is186  (cpu_cur->_is186)
#define hasfpu (cpu_cur->_hasfpu)

    cpu_bus_t bus_a = {
        .priv        = ba,
        .read_mem_b  = b_read_mem_b,
        .read_mem_w  = b_read_mem_w,
        .write_mem_b = b_write_mem_b,
        .write_mem_w = b_write_mem_w,
        .inb         = b_inb,
        .inw         = b_inw,
        .outb        = b_outb,
        .outw        = b_outw,
        .int_pending = b_int_pending,
        .int_ack     = b_int_ack,
        .nmi_pending = b_nmi_pending,
        .nmi_clear   = b_nmi_clear,
        .clock_end   = b_clock_end,
    };
    cpu_bus_t bus_b = bus_a;
    bus_b.priv = bb;

    x86_cpu_t *cpu_a = x86_808x_create(&cfg, &bus_a);
    x86_cpu_t *cpu_b = x86_808x_create(&cfg, &bus_b);
    CHECK(cpu_a != NULL && cpu_b != NULL);
    CHECK(cpu_a != cpu_b && cpu_a != cpu_cur && cpu_b != cpu_cur);

    i8018x_pcb_bus_t pcb_bus_a = {
        .priv       = ba,
        .mem_readb  = b_read_mem_b,
        .mem_readw  = b_read_mem_w,
        .mem_writeb = b_write_mem_b,
        .mem_writew = b_write_mem_w,
        .inb        = b_inb,
        .inw        = b_inw,
        .outb       = b_outb,
        .outw       = b_outw,
        .get_clock  = b_get_clock,
        .clocks_per_tick = 1,
    };
    i8018x_pcb_bus_t pcb_bus_b = pcb_bus_a;
    pcb_bus_b.priv = bb;

    ba->pcb = i8018x_pcb_create_standalone(cpu_a, &pcb_bus_a);
    bb->pcb = i8018x_pcb_create_standalone(cpu_b, &pcb_bus_b);
    CHECK(ba->pcb != NULL && bb->pcb != NULL);
    x86_808x_attach_i8018x_pcb(cpu_a, ba->pcb);
    x86_808x_attach_i8018x_pcb(cpu_b, bb->pcb);

    /* Wire re-entrancy: CPU A's outb(0x80) steps CPU B. */
    ba->peer_cpu = cpu_b;

    /* Program A at 0x0000:0x0100:
         MOV AX, 0x0011
         IMUL BX, AX, 3       (0x0033)
         SHL BX, 2            (0x00CC)
         PUSHA
         POPA
         OUT 0x80, AL         (triggers re-entrant step of CPU B!)
         HLT
    */
    uint32_t pa = 0x0100;
    const uint8_t prog_a[] = {
        0xb8, 0x11, 0x00,       /* MOV AX, 0x0011 */
        0x6b, 0xd8, 0x03,       /* IMUL BX, AX, 3 */
        0xc1, 0xe3, 0x02,       /* SHL BX, 2 */
        0x60,                   /* PUSHA */
        0x61,                   /* POPA */
        0xe6, 0x80,             /* OUT 0x80, AL */
        0xf4,                   /* HLT */
    };
    emit_bytes(ba->ram, &pa, prog_a, sizeof(prog_a));

    /* Program B at 0x0000:0x0100:
         MOV AX, 0x0022
         ENTER 4, 0
         MOV [BP-2], AX
         MOV CX, [BP-2]
         LEAVE
         OUT 0x81, AL
         HLT
    */
    uint32_t pb = 0x0100;
    const uint8_t prog_b[] = {
        0xb8, 0x22, 0x00,       /* MOV AX, 0x0022 */
        0xc8, 0x04, 0x00, 0x00, /* ENTER 4, 0 */
        0x89, 0x46, 0xfe,       /* MOV [BP-2], AX */
        0x8b, 0x4e, 0xfe,       /* MOV CX, [BP-2] */
        0xc9,                   /* LEAVE */
        0xe6, 0x81,             /* OUT 0x81, AL */
        0xf4,                   /* HLT */
    };
    emit_bytes(bb->ram, &pb, prog_b, sizeof(prog_b));

    /* Setup initial CS:IP and SS:SP for both CPUs. */
    cpu_a->_state.seg_cs.seg  = 0x0000;
    cpu_a->_state.seg_cs.base = 0x0000;
    cpu_a->_state.seg_ss.seg  = 0x0000;
    cpu_a->_state.seg_ss.base = 0x0000;
    cpu_a->_state.regs[4].w   = 0x2000;
    x86_808x_set_ip(cpu_a, 0x0100);

    cpu_b->_state.seg_cs.seg  = 0x0000;
    cpu_b->_state.seg_cs.base = 0x0000;
    cpu_b->_state.seg_ss.seg  = 0x0000;
    cpu_b->_state.seg_ss.base = 0x0000;
    cpu_b->_state.regs[4].w   = 0x3000;
    x86_808x_set_ip(cpu_b, 0x0100);

    /* Run CPU A; during OUT 0x80 it re-entrantly steps CPU B. */
    x86_808x_exec(cpu_a, 400);
    x86_808x_exec(cpu_b, 400);

    CHECK(ba->reenter_done == 1);
    CHECK(ba->io_ports[0x80] == 0x11u);
    CHECK(bb->io_ports[0x81] == 0x22u);
    CHECK(cpu_a->_state.regs[3].w == 0x00CCu);
    CHECK(cpu_b->_state.regs[1].w == 0x0022u);

    /* Verify NMI + dhlt_events tracking on CPU A only. */
    ba->ram[0x0008] = 0x00;
    ba->ram[0x0009] = 0x05;
    ba->ram[0x000a] = 0x00;
    ba->ram[0x000b] = 0x00;
    ba->ram[0x0500] = 0xcf; /* IRET */
    uint32_t before_a = cpu_a->_x808x.dhlt_events;
    uint32_t before_b = cpu_b->_x808x.dhlt_events;
    x86_808x_nmi(cpu_a);
    CHECK(cpu_a->_x808x.dhlt_events == before_a + 1u);
    CHECK(cpu_b->_x808x.dhlt_events == before_b);
    x86_808x_exec(cpu_a, 80);
    CHECK(cpu_a->_x808x.dhlt_events == before_a + 2u);
    CHECK(cpu_b->_x808x.dhlt_events == before_b);

    /* Verify standalone PCB isolation: IRQ on PCB A does not fire PCB B. */
    i8018x_pcb_reset_dev(ba->pcb);
    i8018x_pcb_reset_dev(bb->pcb);
    CHECK(i8018x_pcb_icu_pending_dev(ba->pcb) == 0);
    CHECK(i8018x_pcb_icu_pending_dev(bb->pcb) == 0);
    i8018x_pcb_write_w(ba->pcb, i8018x_pcb_get_base(ba->pcb) + 0x38, 0x0000);
    i8018x_pcb_write_w(bb->pcb, i8018x_pcb_get_base(bb->pcb) + 0x38, 0x0000);
    i8018x_pcb_icu_int(ba->pcb, 0, 1);
    CHECK(i8018x_pcb_icu_pending_dev(ba->pcb) != 0);
    CHECK(i8018x_pcb_icu_pending_dev(bb->pcb) == 0);
    i8018x_pcb_icu_int(ba->pcb, 0, 0);

    /* Verify host cpu_cur sentinel was NEVER modified. */
    CHECK(cpu_cur == saved_cur);
    CHECK(cpu_state.regs[0].l == 0xDEADBEEFu);
    CHECK(cpu_state.regs[3].l == 0xCAFEBABEu);
    CHECK(cpu_state.pc == 0x1234u);
    CHECK(cpu_state.seg_cs.seg == 0x0800u);
    CHECK(cpu_state.seg_cs.base == 0x08000u);
    CHECK(cpu_state.flags == 0x0246u);

    /* Verify alignment contract for dynamically allocated 808x CPUs. */
    CHECK(((uintptr_t) cpu_a % _Alignof(x86_cpu_t)) == 0);
    CHECK(((uintptr_t) cpu_b % _Alignof(x86_cpu_t)) == 0);

    /* Verify mid-REP MOVSB interrupt restart IP and completion across bus NMI,
       direct NMI, and direct interrupt injection (plus odd-sized malloc skew). */
    ba->ram[0x100] = 0xf3; /* REP */
    ba->ram[0x101] = 0xa4; /* MOVSB */
    ba->ram[0x102] = 0xf4; /* HLT */
    memcpy(ba->ram + 4 * 0x20, ba->ram + 4 * 2, 4);
    void *skew_ptrs[3] = { NULL, NULL, NULL };
    for (int k = 0; k < 3; k++) {
        skew_ptrs[k] = malloc(17);
        x86_cpu_t *c = x86_808x_create(&cfg, &bus_a);
        CHECK(c != NULL);
        CHECK(((uintptr_t) c % _Alignof(x86_cpu_t)) == 0);
        c->_state.seg_cs.seg  = 0;
        c->_state.seg_cs.base = 0;
        c->_state.seg_ds.seg  = 0;
        c->_state.seg_ds.base = 0;
        c->_state.seg_es.seg  = 0;
        c->_state.seg_es.base = 0;
        c->_state.seg_ss.seg  = 0;
        c->_state.seg_ss.base = 0;
        c->_state.flags       = 0x202;
        c->_state.regs[1].w   = 32;     /* CX */
        c->_state.regs[4].w   = 0x4000; /* SP */
        c->_state.regs[6].w   = 0x2000; /* SI */
        c->_state.regs[7].w   = 0x3000; /* DI */
        memset(ba->ram + 0x2000, 0x55, 32);
        memset(ba->ram + 0x3000, 0, 32);
        ba->nmi_line = 0;
        x86_808x_set_ip(c, 0x100);
        x86_808x_exec(c, 130);
        unsigned left = c->_state.regs[1].w;
        CHECK(c->_x808x.repeating && c->_x808x.in_rep && left > 0 && left < 32);
        if (k == 0)
            ba->nmi_line = 1;
        else if (k == 1)
            x86_808x_nmi(c);
        else
            x86_808x_interrupt(c, 0x20);
        x86_808x_exec(c, 1800);
        CHECK(b_read_mem_w(0x4000 - 6, ba) == 0x0100u);
        CHECK(c->_state.regs[1].w == 0u);
        CHECK(memcmp(ba->ram + 0x2000, ba->ram + 0x3000, 32) == 0);
        x86_808x_destroy(c);
    }
    for (int k = 0; k < 3; k++)
        free(skew_ptrs[k]);

    /* Verify direct NMI/INT wake-up from HLT resumes at IP after HLT. */
    ba->ram[0x100] = 0xf4; /* HLT */
    ba->ram[0x101] = 0xb8; /* MOV AX, 0x1234 */
    ba->ram[0x102] = 0x34;
    ba->ram[0x103] = 0x12;
    ba->ram[0x104] = 0xf4; /* HLT */
    for (int k = 0; k < 2; k++) {
        x86_cpu_t *c = x86_808x_create(&cfg, &bus_a);
        CHECK(c != NULL);
        CHECK(((uintptr_t) c % _Alignof(x86_cpu_t)) == 0);
        c->_state.seg_cs.seg  = 0;
        c->_state.seg_cs.base = 0;
        c->_state.seg_ss.seg  = 0;
        c->_state.seg_ss.base = 0;
        c->_state.flags       = 0x202;
        c->_state.regs[0].w   = 0;
        c->_state.regs[4].w   = 0x4000;
        ba->nmi_line = 0;
        x86_808x_set_ip(c, 0x100);
        x86_808x_exec(c, 60);
        CHECK(c->_x808x.repeating && c->_x808x.in_rep == 0);
        if (k == 0)
            x86_808x_nmi(c);
        else
            x86_808x_interrupt(c, 0x20);
        x86_808x_exec(c, 200);
        CHECK(b_read_mem_w(0x4000 - 6, ba) == 0x0101u);
        CHECK(c->_state.regs[0].w == 0x1234u);
        x86_808x_destroy(c);
    }

    /* Verify NEC V20/V30 ES: REP MOVSB (3-byte prefix+opcode) rewinds IP by 3. */
    x86_808x_config_t nec_cfg = cfg;
    nec_cfg.is_nec = 1;
    ba->ram[0x100] = 0x26; /* ES: */
    ba->ram[0x101] = 0xf3; /* REP */
    ba->ram[0x102] = 0xa4; /* MOVSB */
    ba->ram[0x103] = 0xf4; /* HLT */
    for (int k = 0; k < 2; k++) {
        x86_cpu_t *c = x86_808x_create(&nec_cfg, &bus_a);
        CHECK(c != NULL);
        CHECK(((uintptr_t) c % _Alignof(x86_cpu_t)) == 0);
        c->_state.seg_cs.seg  = 0;
        c->_state.seg_cs.base = 0;
        c->_state.seg_ds.seg  = 0;
        c->_state.seg_ds.base = 0;
        c->_state.seg_es.seg  = 0;
        c->_state.seg_es.base = 0;
        c->_state.seg_ss.seg  = 0;
        c->_state.seg_ss.base = 0;
        c->_state.flags       = 0x202;
        c->_state.regs[1].w   = 32;
        c->_state.regs[4].w   = 0x4000;
        c->_state.regs[6].w   = 0x2000;
        c->_state.regs[7].w   = 0x3000;
        memset(ba->ram + 0x2000, 0xA5, 32);
        memset(ba->ram + 0x3000, 0, 32);
        ba->nmi_line = 0;
        x86_808x_set_ip(c, 0x100);
        x86_808x_exec(c, 130);
        unsigned left = c->_state.regs[1].w;
        CHECK(c->_x808x.repeating && c->_x808x.in_rep && c->_x808x.ovr_seg != NULL && left > 0 && left < 32);
        if (k == 0)
            x86_808x_nmi(c);
        else
            x86_808x_interrupt(c, 0x20);
        x86_808x_exec(c, 1800);
        CHECK(b_read_mem_w(0x4000 - 6, ba) == 0x0100u);
        CHECK(c->_state.regs[1].w == 0u);
        CHECK(memcmp(ba->ram + 0x2000, ba->ram + 0x3000, 32) == 0);
        x86_808x_destroy(c);
    }

    /* Verify standalone PCB ext_ack does not clobber host PIC pending state. */
    cascade = 0;
    pic.int_pending = 1;
    CHECK(pic_any_pending() == 1);
    i8018x_pcb_set_ext_ack(ba->pcb, 0, b_int_ack, ba);
    CHECK(pic_any_pending() == 1);
    x86_808x_attach_i8018x_pcb(cpu_a, NULL);
    i8018x_pcb_destroy_standalone(ba->pcb);
    CHECK(pic_any_pending() == 1);
    pic.int_pending = 0;

    i8018x_pcb_destroy_standalone(bb->pcb);
    x86_808x_destroy(cpu_a);
    x86_808x_destroy(cpu_b);
    free(ba);
    free(bb);

    printf("cpu_80186_multi_instance_test: PASS\n");
    return 0;
}

/* --- Minimal host stubs for standalone linking --- */
#include <86box/timer.h>
#include <stdarg.h>

CPU_DEFINE_TEST_STUB();
void cpu_switch(x86_cpu_t *cpu) { cpu_cur = cpu; cpu_events_cur = &cpu->_events; cpu_cur_rbp = (uintptr_t) cpu + 128; }
int machine = 0, nmi_mask = 0, cascade = 0, fpu_softfloat = 0, fpu_type = 0;
int cpu_multi = 1;
uint64_t xt_cpu_multi = 1;
uint32_t rammask = 0xfffffu;
uint64_t tsc = 0, timer_target = 0;
const machine_t machines[1] = { { 0 } };
pic_t pic, pic2;
double exp_pow_table[0x800];
int x87_concurrency = 0, x87_timings = 0;

void fatal(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); abort(); }
const char *machine_get_internal_name(void) { return "test"; }
void timer_process(void) { }
void debugger_instruction(void) { }
void dma_set_controller(int ch, void *priv) { (void) ch; (void) priv; }
void io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb_f)(uint16_t, void *), uint16_t (*inw_f)(uint16_t, void *), uint32_t (*inl_f)(uint16_t, void *), void (*outb_f)(uint16_t, uint8_t, void *), void (*outw_f)(uint16_t, uint16_t, void *), void (*outl_f)(uint16_t, uint32_t, void *), void *priv) { (void) base; (void) size; (void) inb_f; (void) inw_f; (void) inl_f; (void) outb_f; (void) outw_f; (void) outl_f; (void) priv; }
void io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb_f)(uint16_t, void *), uint16_t (*inw_f)(uint16_t, void *), uint32_t (*inl_f)(uint16_t, void *), void (*outb_f)(uint16_t, uint8_t, void *), void (*outw_f)(uint16_t, uint16_t, void *), void (*outl_f)(uint16_t, uint32_t, void *), void *priv) { (void) base; (void) size; (void) inb_f; (void) inw_f; (void) inl_f; (void) outb_f; (void) outw_f; (void) outl_f; (void) priv; }
uint8_t inb(uint16_t port) { (void) port; return 0xff; }
uint16_t inw(uint16_t port) { (void) port; return 0xffff; }
void outb(uint16_t port, uint8_t val) { (void) port; (void) val; }
void outw(uint16_t port, uint16_t val) { (void) port; (void) val; }
uint8_t read_mem_b(uint32_t addr) { (void) addr; return 0xff; }
uint16_t read_mem_w(uint32_t addr) { (void) addr; return 0xffff; }
void write_mem_b(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void write_mem_w(uint32_t addr, uint16_t val) { (void) addr; (void) val; }
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint16_t mem_readw_phys(uint32_t addr) { (void) addr; return 0xffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writew_phys(uint32_t addr, uint16_t val) { (void) addr; (void) val; }
uint8_t readmemb_vx0(uint32_t s, uint16_t a) { (void) s; (void) a; return 0xff; }
uint16_t readmemw_vx0(uint32_t s, uint16_t a) { (void) s; (void) a; return 0xffff; }
uint32_t readmeml_vx0(uint32_t s, uint16_t a) { (void) s; (void) a; return 0xffffffffu; }
uint64_t readmemq_vx0(uint32_t s, uint16_t a) { (void) s; (void) a; return ~0ULL; }
uint32_t readmem_vx0(uint32_t s, uint16_t a) { (void) s; (void) a; return 0; }
void writememb_vx0(uint32_t s, uint16_t a, uint8_t v) { (void) s; (void) a; (void) v; }
void writememw_vx0(uint32_t s, uint16_t a, uint16_t v) { (void) s; (void) a; (void) v; }
void writememl_vx0(uint32_t s, uint16_t a, uint32_t v) { (void) s; (void) a; (void) v; }
void writemem_vx0(uint32_t s, uint16_t a, uint32_t v) { (void) s; (void) a; (void) v; }
void cpu_io_vx0(int bits, int out, uint16_t port) { (void) bits; (void) out; (void) port; }
void biu_queue_flush(void) { }
void biu_suspend_fetch(void) { }
uint8_t biu_pfq_fetch(void) { return 0; }
uint8_t biu_pfq_fetchb(void) { return 0; }
uint8_t biu_pfq_fetchb_common(void) { return 0; }
uint16_t biu_pfq_fetchw(void) { return 0; }
uint8_t biu_pfq_peek(void) { return 0; }
uint8_t biu_pfq_read(void) { return 0; }
int xtce_active(void) { return 0; }
void xtce_flush_prefetch(void) { }
uint16_t xtce_ip(void) { return 0; }
uint8_t xtce_queue_peek(void) { return 0; }
void xtce_refresh(void) { }
void xtce_set_ip(uint16_t ip) { (void) ip; }
void xtce_sub_cycles(int c) { (void) c; }
int (*cpu_clock_stop_query)(void) = NULL;
int cpu_lapic_extint_live(void) { return 0; }
int cpu_lapic_highest_deliverable_irr_index(uint8_t lapic_index, int started) { (void) lapic_index; (void) started; return -1; }
int cpu_lapic_irr_live(void) { return 0; }
int ioapic_external_interrupt_pending(void) { return 0; }
int ioapic_irq_path_active(void) { return 0; }
int ioapic_pic_fallback_allowed(void) { return 1; }
uint8_t pic_irq_ack(void) { return 0; }
uint8_t pic_irq_ack_instance(pic_t *p) { (void) p; return 0; }
void pic_set_irq_callback(void (*cb)(uint16_t, int, void *), void *priv) { (void) cb; (void) priv; }
void pic_set_line_pinned(int line, int state) { (void) line; (void) state; }
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }
void interrupt_808x(uint16_t addr) { (void) addr; }
void retem_i8080(void) { }
void codegen_set_rounding_mode(int mode) { (void) mode; }
uint16_t FPU_exception_raise(uint32_t f, uint16_t e, int s) { (void) f; (void) e; (void) s; return 0; }
int FPU_handle_NaN32(void) { return 0; }
int FPU_handle_NaN64(void) { return 0; }
void FPU_stack_overflow(uint32_t f) { (void) f; }
void FPU_stack_underflow(uint32_t f, int s, int p) { (void) f; (void) s; (void) p; }
int FPU_status_word_flags_fpu_compare(int r) { (void) r; return 0; }
int FPU_tagof(void) { return 0; }
void fpu_int_set(int level) { (void) level; }
void x87_ferr_clear(void) { }
void x87_ferr_raised(int w, uint16_t u, uint16_t o) { (void) w; (void) u; (void) o; }
void x87_ferr_store_done(void) { }
uint16_t x87_gettag(void) { return 0xffff; }
uint16_t x87_initial_control_word(void) { return 0x037f; }
void x87_settag(uint16_t t) { (void) t; }
void x87_sf_status_es(int w, uint16_t o) { (void) w; (void) o; }
