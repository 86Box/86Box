/*
 * SMP multi-CPU context, MMU, LAPIC, and IRQ isolation test.
 */
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/mem.h>
#include "cpu.h"

int
main(void)
{
    cpu_mmu_init_bsp();
    CHECK(cpu_cur == &cpu_bsp);
    CHECK(cpu_events_cur == &cpu_bsp._events);
    CHECK(cpu_cur_rbp == (uintptr_t) &cpu_bsp + 128);
    CHECK(cpu_get_count() == 1);

    x86_cpu_t *ap1 = cpu_ap_create(1, 1);
    x86_cpu_t *ap2 = cpu_ap_create(2, 2);
    CHECK(ap1 != NULL && ap2 != NULL);
    CHECK(ap1 != &cpu_bsp && ap2 != &cpu_bsp && ap1 != ap2);
    CHECK(cpu_get_count() == 3);
    CHECK(ap1->_mmu != cpu_bsp._mmu && ap2->_mmu != cpu_bsp._mmu && ap1->_mmu != ap2->_mmu);
    CHECK(ap1->_readlookup2 != cpu_bsp._readlookup2);
    CHECK(ap1->_writelookup2 != cpu_bsp._writelookup2);
    CHECK(ap1->_seg_load_cache != cpu_bsp._seg_load_cache);
    CHECK(ap1->_cs_load_cache != cpu_bsp._cs_load_cache);
    CHECK(ap1->_lapic_index == 1 && ap2->_lapic_index == 2);

    /* Write distinct state on BSP, AP1, AP2. */
    cpu_state.regs[0].l = 0x11111111u;
    cpu_cur->_tsc_offset = 100;
    cr3 = 0x00100000u;
    cpu_state.npxc = 0x037fu;
    readlookup2[10] = 0xAAA000u;

    cpu_switch(ap1);
    CHECK(cpu_cur == ap1);
    CHECK(cpu_events_cur == &ap1->_events);
    CHECK(cpu_cur_rbp == (uintptr_t) ap1 + 128);
    cpu_state.regs[0].l = 0x22222222u;
    cpu_cur->_tsc_offset = 200;
    cr3 = 0x00200000u;
    cpu_state.npxc = 0x027fu;
    readlookup2[10] = 0xBBB000u;

    cpu_switch(ap2);
    CHECK(cpu_cur == ap2);
    CHECK(cpu_events_cur == &ap2->_events);
    CHECK(cpu_cur_rbp == (uintptr_t) ap2 + 128);
    cpu_state.regs[0].l = 0x33333333u;
    cpu_cur->_tsc_offset = 300;
    cr3 = 0x00300000u;
    cpu_state.npxc = 0x017fu;
    readlookup2[10] = 0xCCC000u;

    /* Verify complete isolation on switch-back. */
    cpu_switch(&cpu_bsp);
    CHECK(cpu_state.regs[0].l == 0x11111111u);
    CHECK(cpu_cur->_tsc_offset == 100);
    CHECK(cr3 == 0x00100000u);
    CHECK(cpu_state.npxc == 0x037fu);
    CHECK(readlookup2[10] == 0xAAA000u);

    cpu_switch(ap1);
    CHECK(cpu_state.regs[0].l == 0x22222222u);
    CHECK(cpu_cur->_tsc_offset == 200);
    CHECK(cr3 == 0x00200000u);
    CHECK(cpu_state.npxc == 0x027fu);
    CHECK(readlookup2[10] == 0xBBB000u);

    /* Verify targeted vs broadcast IRQ wakeup. */
    cpu_bsp._events.irq = 0;
    ap1->_events.irq    = 0;
    ap2->_events.irq    = 0;
    cpu_notify_irq(1);
    CHECK(cpu_bsp._events.irq == 0);
    CHECK(ap1->_events.irq == 1);
    CHECK(ap2->_events.irq == 0);

    ap1->_events.irq = 0;
    cpu_events_notify_irq_all();
    CHECK(cpu_bsp._events.irq == 1);
    CHECK(ap1->_events.irq == 1);
    CHECK(ap2->_events.irq == 1);

    /* Verify flushmmucache_all invalidates TLB/pccache across all CPUs. */
    cpu_bsp._pccache = 0x1000u;
    ap1->_pccache    = 0x2000u;
    ap2->_pccache    = 0x3000u;
    flushmmucache_all();
    CHECK(cpu_bsp._pccache == 0xffffffffu);
    CHECK(ap1->_pccache == 0xffffffffu);
    CHECK(ap2->_pccache == 0xffffffffu);

    /* Verify resetreadlookup_cpu resets _readlookup2 entries independently. */
    cpu_bsp._readlookup2[10] = 0x1234000u;
    ap1->_readlookup2[10]    = 0x5678000u;
    ap2->_readlookup2[10]    = 0x9abc000u;
    resetreadlookup_cpu(&cpu_bsp);
    resetreadlookup_cpu(ap1);
    resetreadlookup_cpu(ap2);
    CHECK(cpu_bsp._readlookup2[10] == (uintptr_t) LOOKUP_INV);
    CHECK(ap1->_readlookup2[10] == (uintptr_t) LOOKUP_INV);
    CHECK(ap2->_readlookup2[10] == (uintptr_t) LOOKUP_INV);

    cpu_switch(&cpu_bsp);

    /* Verify alignment contract for BSP and dynamically allocated APs. */
    CHECK(((uintptr_t) &cpu_bsp % _Alignof(x86_cpu_t)) == 0);
    CHECK(((uintptr_t) ap1 % _Alignof(x86_cpu_t)) == 0);
    CHECK(((uintptr_t) ap2 % _Alignof(x86_cpu_t)) == 0);

    /* Verify AP hard reset clears descriptor bases/selectors/access, trap,
       and transient events while preserving irq (owned by the CPU loop). */
    ap1->_gdt.base        = 0x11111000u;
    ap1->_idt.base        = 0x22222000u;
    ap1->_ldt.base        = 0x33333000u;
    ap1->_ldt.seg         = 0x0018u;
    ap1->_seg_tr.base     = 0x44444000u;
    ap1->_seg_tr.seg      = 0x0020u;
    ap1->_seg_tr.access   = 0x89u;
    ap1->_trap            = 1;
    ap1->_events.nmi_req  = 1;
    ap1->_events.halted   = 1;
    ap1->_events.irq      = 1;
    cpu_ap_reset(ap1, 1);
    CHECK(ap1->_gdt.base == 0u && ap1->_gdt.limit == 0xffffu);
    CHECK(ap1->_idt.base == 0u && ap1->_idt.limit == 0xffffu);
    CHECK(ap1->_ldt.base == 0u && ap1->_ldt.seg == 0u && ap1->_ldt.limit == 0xffffu);
    CHECK(ap1->_seg_tr.base == 0u && ap1->_seg_tr.seg == 0u && ap1->_seg_tr.access == 0u && ap1->_seg_tr.limit == 0xffffu);
    CHECK(ap1->_trap == 0);
    CHECK(ap1->_events.nmi_req == 0);
    CHECK(ap1->_events.halted == 0);
    CHECK(ap1->_events.irq == 1);

    /* Verify AP soft/INIT reset also clears descriptor table bases and limits. */
    ap1->_gdt.base  = 0x55555000u;
    ap1->_gdt.limit = 0x00ffu;
    ap1->_idt.base  = 0x66666000u;
    ap1->_idt.limit = 0x01ffu;
    cpu_ap_reset(ap1, 0);
    CHECK(ap1->_gdt.base == 0u && ap1->_gdt.limit == 0xffffu);
    CHECK(ap1->_idt.base == 0u && ap1->_idt.limit == 0xffffu);

    cpu_ap_destroy_all();
    CHECK(cpu_get_count() == 1);

    printf("cpu_smp_context_test: PASS\n");
    return 0;
}

/* --- Minimal host stubs for standalone linking --- */
#include <stdarg.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/thread.h>

__thread int is_cpu_thread = 1;
uint32_t mem_size = 16 * 1024 * 1024;
int machine = 0, is_pcjr = 0, fpu_softfloat = 0, fpu_type = 0, cpu = 0, cpu_pc98_hooks = 0;
int agp_burst_time = 0, agp_nonburst_time = 0, pci_burst_time = 0, pci_nonburst_time = 0;
const machine_t machines[1] = { { 0 } };
const cpu_family_t cpu_families[1] = { { 0 } };
int x87_concurrency = 0, x87_concurrency_486 = 0;
int x87_timings = 0, x87_timings_287 = 0, x87_timings_387 = 0, x87_timings_486 = 0, x87_timings_8087 = 0;

void fatal(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); abort(); }
void pclog(const char *fmt, ...) { (void) fmt; }
void x86_init_mod1_tables(x86_cpu_t *c) { (void) c; }
void mmx_init(void) { }
void mmx_init_cpu(x86_cpu_t *c) { (void) c; }
void cpu_lapic_register_context(x86_cpu_t *c, uint8_t lapic_index) { (void) c; (void) lapic_index; }
void cpu_lapic_reset_all(void) { }
void cpu_lapic_ven_reset(void) { }
int cpu_lapic_base_enabled_index(uint8_t i) { (void) i; return 0; }
uint8_t cpu_lapic_index_source(void) { return 0; }
void lapic_set_index_source(int s) { (void) s; }
uint64_t cpu_apic_base_msr_read_current(void) { return 0; }
void cpu_apic_base_msr_write_current(uint64_t v) { (void) v; }
int cpu_apic_feature_enabled(void) { return 0; }
uint32_t cpu_cpuid_apic_id_ebx(void) { return 0; }
void cpu_car_close(x86_cpu_t *c) { (void) c; }
void cpu_car_reset(void) { }
void cpu_car_update(void) { }
void cpu_gxm_smi_pin_check(int w) { (void) w; }
void cpu_pc98_hooks_update(void) { }
int cpu_pc98_prefetch_cycles_impl(uint32_t addr) { (void) addr; return 0; }
int cyrix_smi_enabled(void) { return 0; }
void nmi_raise(void) { }
int io_delay = 0;
int io_delay_multi = 0;
void io_handler(int set, uint16_t base, int size, void *inb, void *inw, void *inl, void *outb, void *outw, void *outl, void *priv) { (void) set; (void) base; (void) size; (void) inb; (void) inw; (void) inl; (void) outb; (void) outw; (void) outl; (void) priv; }
void *config_get_ini(void) { return NULL; }
void *ini_find_section(void *ini, const char *name) { (void) ini; (void) name; return NULL; }
int ini_section_get_int(void *sec, const char *name, int def) { (void) sec; (void) name; return def; }
const device_t *machine_get_device(int m) { (void) m; return NULL; }
int machine_has_bus(int m, uintptr_t b) { (void) m; (void) b; return 0; }
uint32_t machine_pc98_cpu_board_speed(int m, const char *f, uint32_t r, double mu) { (void) m; (void) f; (void) r; (void) mu; return 0; }
int machine_at_cobalt3k_init(const machine_t *m) { (void) m; return 0; }
int machine_at_nupro592_init(const machine_t *m) { (void) m; return 0; }
int machine_at_tandy_vis_init(const machine_t *m) { (void) m; return 0; }
int machine_ibmxt_inboard386_init(const machine_t *m) { (void) m; return 0; }
int machine_pc9801bx4_init(const machine_t *m) { (void) m; return 0; }
int machine_pc9801da_init(const machine_t *m) { (void) m; return 0; }
int machine_pc9801vx_init(const machine_t *m) { (void) m; return 0; }
int machine_pc9821an_init(const machine_t *m) { (void) m; return 0; }
int machine_pc9821xe10_init(const machine_t *m) { (void) m; return 0; }
int machine_xt_ec1834_init(const machine_t *m) { (void) m; return 0; }
int machine_xt_ibm5535_init(const machine_t *m) { (void) m; return 0; }
int machine_xt_ibm5550_init(const machine_t *m) { (void) m; return 0; }
int machine_xt_ibm5550m_init(const machine_t *m) { (void) m; return 0; }
void pc_speed_changed(void) { }
void pcjr_waitstates(void *p) { (void) p; }
void picint_common(uint16_t n, int l, int s, uint8_t *st) { (void) n; (void) l; (void) s; (void) st; }
void *plat_mmap(size_t sz, uint8_t ex) { (void) ex; return calloc(1, sz); }
void plat_munmap(void *p, size_t sz) { (void) sz; free(p); }
void smram_backup_all(void) { }
void smram_recalc_all(void) { }
mutex_t *thread_create_mutex(void) { return NULL; }
int thread_release_mutex(mutex_t *m) { (void) m; return 1; }
int thread_wait_mutex(mutex_t *m) { (void) m; return 1; }
void timer_set_new_tsc(uint64_t t) { (void) t; }
void x86gpf(char *s, uint16_t e) { (void) s; (void) e; }
void mem_debug_check_addr(uint32_t a, int w) { (void) a; (void) w; }
int agpgart_is_aperture(const mem_mapping_t *m) { (void) m; return 0; }
const uint32_t *agpgart_cpu_entry(const mem_mapping_t *m, uint32_t a, _Atomic uint32_t **g, uint32_t *v, uint32_t *r) { (void) m; (void) a; (void) g; (void) v; (void) r; return NULL; }
void exec386(int32_t c) { (void) c; }
void exec386_2386(int32_t c) { (void) c; }
void execvx0(int32_t c) { (void) c; }
void execx86(int32_t c) { (void) c; }
void execxtce(int32_t c) { (void) c; }
void ops_init_cx5x86(void) { }

#define STUB_OPS(name) void (*name[256])(void)
STUB_OPS(ops_cx5x86); STUB_OPS(ops_cx5x86_0f);
STUB_OPS(ops_186); STUB_OPS(ops_186_0f); STUB_OPS(ops_2386_186); STUB_OPS(ops_2386_186_0f);
STUB_OPS(ops_2386_286); STUB_OPS(ops_2386_286_0f); STUB_OPS(ops_2386_386); STUB_OPS(ops_2386_386_0f);
STUB_OPS(ops_2386_486_0f); STUB_OPS(ops_2386_REPE); STUB_OPS(ops_2386_REPE_286);
STUB_OPS(ops_2386_REPNE); STUB_OPS(ops_2386_REPNE_286);
STUB_OPS(ops_2386_ibm486_0f); STUB_OPS(ops_2386_nofpu_a16); STUB_OPS(ops_2386_nofpu_a32);
STUB_OPS(ops_286); STUB_OPS(ops_286_0f); STUB_OPS(ops_386); STUB_OPS(ops_386_0f);
STUB_OPS(ops_3DNOW); STUB_OPS(ops_3DNOWE); STUB_OPS(ops_486_0f);
STUB_OPS(ops_REPE); STUB_OPS(ops_REPE_286); STUB_OPS(ops_REPNE); STUB_OPS(ops_REPNE_286);
STUB_OPS(ops_c486_0f); STUB_OPS(ops_c6x86_0f); STUB_OPS(ops_c6x86l_0f); STUB_OPS(ops_c6x86mx_0f);
STUB_OPS(ops_gxm_0f); STUB_OPS(ops_ibm486_0f); STUB_OPS(ops_k62_0f); STUB_OPS(ops_k6_0f);
STUB_OPS(ops_nofpu_a16); STUB_OPS(ops_nofpu_a32); STUB_OPS(ops_pentium2_0f); STUB_OPS(ops_pentium2d_0f);
STUB_OPS(ops_pentium_0f); STUB_OPS(ops_pentiummmx_0f); STUB_OPS(ops_stpc_0f);
STUB_OPS(ops_winchip2_0f); STUB_OPS(ops_winchip_0f);
#define STUB_FPU_SET(p) \
    STUB_OPS(p##_d8_a16); STUB_OPS(p##_d8_a32); STUB_OPS(p##_d9_a16); STUB_OPS(p##_d9_a32); \
    STUB_OPS(p##_da_a16); STUB_OPS(p##_da_a32); STUB_OPS(p##_db_a16); STUB_OPS(p##_db_a32); \
    STUB_OPS(p##_dc_a16); STUB_OPS(p##_dc_a32); STUB_OPS(p##_dd_a16); STUB_OPS(p##_dd_a32); \
    STUB_OPS(p##_de_a16); STUB_OPS(p##_de_a32); STUB_OPS(p##_df_a16); STUB_OPS(p##_df_a32);
STUB_FPU_SET(ops_fpu) STUB_FPU_SET(ops_sf_fpu)
#define STUB_FPU287_SET(p) \
    STUB_OPS(p##_d9_a16); STUB_OPS(p##_d9_a32); \
    STUB_OPS(p##_da_a16); STUB_OPS(p##_da_a32); STUB_OPS(p##_db_a16); STUB_OPS(p##_db_a32); \
    STUB_OPS(p##_dc_a16); STUB_OPS(p##_dc_a32); STUB_OPS(p##_dd_a16); STUB_OPS(p##_dd_a32); \
    STUB_OPS(p##_de_a16); STUB_OPS(p##_de_a32); STUB_OPS(p##_df_a16); STUB_OPS(p##_df_a32);
STUB_FPU287_SET(ops_fpu_287) STUB_FPU287_SET(ops_sf_fpu_287)
STUB_FPU_SET(ops_2386_fpu) STUB_FPU_SET(ops_2386_sf_fpu)
STUB_FPU287_SET(ops_2386_fpu_287) STUB_FPU287_SET(ops_2386_sf_fpu_287)
STUB_OPS(ops_fpu_686_da_a16); STUB_OPS(ops_fpu_686_da_a32); STUB_OPS(ops_fpu_686_db_a16); STUB_OPS(ops_fpu_686_db_a32);
STUB_OPS(ops_fpu_686_df_a16); STUB_OPS(ops_fpu_686_df_a32);
STUB_OPS(ops_fpu_cyrix_686_db_a16); STUB_OPS(ops_fpu_cyrix_686_db_a32); STUB_OPS(ops_fpu_cyrix_686_df_a16); STUB_OPS(ops_fpu_cyrix_686_df_a32);
STUB_OPS(ops_fpu_cyrix_d9_a16); STUB_OPS(ops_fpu_cyrix_d9_a32); STUB_OPS(ops_fpu_cyrix_dd_a16); STUB_OPS(ops_fpu_cyrix_dd_a32);
STUB_OPS(ops_sf_fpu_686_da_a16); STUB_OPS(ops_sf_fpu_686_da_a32); STUB_OPS(ops_sf_fpu_686_db_a16); STUB_OPS(ops_sf_fpu_686_db_a32);
STUB_OPS(ops_sf_fpu_686_df_a16); STUB_OPS(ops_sf_fpu_686_df_a32);
STUB_OPS(ops_sf_fpu_cyrix_686_db_a16); STUB_OPS(ops_sf_fpu_cyrix_686_db_a32); STUB_OPS(ops_sf_fpu_cyrix_686_df_a16); STUB_OPS(ops_sf_fpu_cyrix_686_df_a32);
STUB_OPS(ops_sf_fpu_cyrix_d9_a16); STUB_OPS(ops_sf_fpu_cyrix_d9_a32); STUB_OPS(ops_sf_fpu_cyrix_dd_a16); STUB_OPS(ops_sf_fpu_cyrix_dd_a32);
