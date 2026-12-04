/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: State-specialized x86-64 SSE2/SSSE3/SSE4.1 Pixel Span Dynarec.
 *
 * Emits one branch-free native x86-64 span kernel per 64-bit pixel-pipeline
 * state key. Keeps texture unpack, bilinear filtering, Gouraud modulation,
 * distance fog, alpha blending, and dithering entirely in XMM registers with
 * runtime CPUID dispatch (SSE4.1 / SSSE3 upgrades, pure SSE2 baseline).
 */
#include "software_pixel_jit.h"
#include "rdv2x/seed_rom.h"
#include "software_internal.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)
#define RDV_PJIT_X64 1
#include "backend/x86_64/x64_emit.h"
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sys/mman.h>
#endif
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#else
#define RDV_PJIT_X64 0
#endif

static volatile int g_pjit_enabled = 1;

void rdv_pixel_jit_set_enabled(bool enabled) {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&g_pjit_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
#else
    g_pjit_enabled = enabled ? 1 : 0;
#endif
}

bool rdv_pixel_jit_is_enabled(void) {
#if !RDV_PJIT_X64
    return false;
#elif defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(&g_pjit_enabled, __ATOMIC_ACQUIRE) != 0;
#else
    return g_pjit_enabled != 0;
#endif
}

/* Lock-free single-slot cache for validated seed ROM tables. */
static const uint32_t *g_valid_seed_ptr = NULL;

bool rdv_pixel_jit_seed_valid(const uint32_t *seed_table, size_t count) {
    if (!seed_table || count != RDV_SEED_ROM_WORDS)
        return false;
#if defined(__GNUC__) || defined(__clang__)
    if (__atomic_load_n(&g_valid_seed_ptr, __ATOMIC_ACQUIRE) == seed_table)
        return true;
#else
    if (g_valid_seed_ptr == seed_table)
        return true;
#endif
    for (size_t i = RDV_SEED_ROM_WORDS / 2u; i < RDV_SEED_ROM_WORDS; ++i) {
        if (seed_table[i] < 0x40000000u || seed_table[i] >= 0x80000000u)
            return false;
    }
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&g_valid_seed_ptr, seed_table, __ATOMIC_RELEASE);
#else
    g_valid_seed_ptr = seed_table;
#endif
    return true;
}

#if !RDV_PJIT_X64

rdv_pixel_span_jit_fn rdv_pixel_jit_get(rdv_pixel_jit_key key) {
    (void)key;
    return NULL;
}

void rdv_pixel_jit_get_stats(rdv_pixel_jit_stats *out) {
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
}

#else /* RDV_PJIT_X64 */

/* --------------------------------------------------------------------------
 * 16-byte aligned SIMD constant table (loaded once per span via RIP-free ptr)
 * -------------------------------------------------------------------------- */
typedef struct rdv_pjit_consts {
    uint16_t c128[8];
    uint16_t c255[8];
    uint16_t c256[8];
    uint16_t alpha255[8];
    uint16_t rgb565_shifts[8];
    uint16_t rgb565_mask[8];
    uint16_t rgb565_scale[8];
    uint16_t rgb565_bias[8];
    uint16_t argb4444_shifts[8];
    uint16_t argb4444_scale[8];
    uint16_t argb1555_shifts[8];
    uint16_t argb1555_mask[8];
    uint16_t argb1555_scale[8];
    uint16_t argb1555_bias[8];
    uint16_t argb1555_amask[8];
    uint16_t argb1555_ascale[8];
} rdv_pjit_consts;

#if defined(_MSC_VER)
__declspec(align(16))
#else
__attribute__((aligned(16)))
#endif
static const rdv_pjit_consts g_consts = {
    .c128            = {128, 128, 128, 128, 128, 128, 128, 128},
    .c255            = {255, 255, 255, 255, 255, 255, 255, 255},
    .c256            = {256, 256, 256, 256, 256, 256, 256, 256},
    .alpha255        = {0, 0, 0, 255, 0, 0, 0, 255},
    .rgb565_shifts   = {2048, 32, 1, 0, 2048, 32, 1, 0},
    .rgb565_mask     = {0xf800u, 0xfc00u, 0xf800u, 0, 0xf800u, 0xfc00u, 0xf800u, 0},
    .rgb565_scale    = {527, 518, 527, 0, 527, 518, 527, 0},
    .rgb565_bias     = {46, 66, 46, 0, 46, 66, 46, 0},
    .argb4444_shifts = {4096, 256, 16, 1, 4096, 256, 16, 1},
    .argb4444_scale  = {17, 17, 17, 17, 17, 17, 17, 17},
    .argb1555_shifts = {2048, 64, 2, 0, 2048, 64, 2, 0},
    .argb1555_mask   = {0xf800u, 0xf800u, 0xf800u, 0, 0xf800u, 0xf800u, 0xf800u, 0},
    .argb1555_scale  = {527, 527, 527, 0, 527, 527, 527, 0},
    .argb1555_bias   = {23, 23, 23, 0, 23, 23, 23, 0},
    .argb1555_amask  = {0, 0, 0, 0x8000u, 0, 0, 0, 0x8000u},
    .argb1555_ascale = {0, 0, 0, 255, 0, 0, 0, 255},
};

/* --------------------------------------------------------------------------
 * Additional x86-64 GPR & SSE2 / SSSE3 / SSE4.1 emitter helpers
 * -------------------------------------------------------------------------- */
enum {
    XMM0 = 0,  XMM1 = 1,  XMM2 = 2,  XMM3 = 3,
    XMM4 = 4,  XMM5 = 5,  XMM6 = 6,  XMM7 = 7,
    XMM8 = 8,  XMM9 = 9,  XMM10 = 10, XMM11 = 11,
    XMM12 = 12, XMM13 = 13, XMM14 = 14, XMM15 = 15
};

/* [base + idx * (1 << scale) + disp], idx != RSP */
static inline void emit_modrm_sib_scale_disp(x64_buf *b, int reg, int base, int idx,
                                             unsigned scale, int32_t disp) {
    const int b3 = base & 7;
    const int i3 = idx & 7;
    const uint8_t sib = (uint8_t)(((scale & 3u) << 6u) | ((i3 & 7) << 3u) | b3);
    if (disp == 0 && b3 != 5) {
        x64_b(b, (uint8_t)(((reg & 7) << 3u) | 4u));
        x64_b(b, sib);
    } else if (disp >= -128 && disp <= 127) {
        x64_b(b, (uint8_t)(0x44u | ((reg & 7) << 3u)));
        x64_b(b, sib);
        x64_b(b, (uint8_t)(int8_t)disp);
    } else {
        x64_b(b, (uint8_t)(0x84u | ((reg & 7) << 3u)));
        x64_b(b, sib);
        x64_u32(b, (uint32_t)disp);
    }
}

static inline void emit_load16z(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xB7u);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_load16z_sib2(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xB7u);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 1u, 0);
}

static inline void emit_load32_sib4(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x8Bu);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 2u, 0);
}

static inline void emit_store16(x64_buf *b, int base, int32_t disp, int src) {
    x64_b(b, 0x66u);
    x64_rex(b, false, src, 0, base);
    x64_b(b, 0x89u);
    x64_modrm_disp(b, src, base, disp);
}

static inline void emit_add_rm32(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x03u);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_imul_rm32(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xAFu);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_sub_rr64(x64_buf *b, int dst, int src) {
    x64_rex(b, true, src, 0, dst);
    x64_b(b, 0x29u);
    x64_modrm_rr(b, src, dst);
}

static inline void emit_and_rr64(x64_buf *b, int dst, int src) {
    x64_rex(b, true, src, 0, dst);
    x64_b(b, 0x21u);
    x64_modrm_rr(b, src, dst);
}

static inline void emit_cmp_rr64(x64_buf *b, int a, int c) {
    x64_rex(b, true, c, 0, a);
    x64_b(b, 0x39u);
    x64_modrm_rr(b, c, a);
}

static inline void emit_cmovcc64(x64_buf *b, int cc, int dst, int src) {
    x64_rex(b, true, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, (uint8_t)(0x40u + (cc & 15)));
    x64_modrm_rr(b, dst, src);
}

static inline void emit_sar_ri64(x64_buf *b, int dst, uint8_t sh) {
    x64_shift_ri(b, true, 7, dst, sh);
}

static inline void emit_shl_cl64(x64_buf *b, int dst) {
    x64_rex(b, true, 0, 0, dst);
    x64_b(b, 0xD3u);
    x64_modrm_rr(b, 4, dst);
}

static inline void emit_sar_cl64(x64_buf *b, int dst) {
    x64_rex(b, true, 0, 0, dst);
    x64_b(b, 0xD3u);
    x64_modrm_rr(b, 7, dst);
}

static inline void emit_test_ri32(x64_buf *b, int reg, uint32_t imm) {
    x64_rex(b, false, 0, 0, reg);
    x64_b(b, 0xF7u);
    x64_modrm_rr(b, 0, reg);
    x64_u32(b, imm);
}

static inline void emit_dec32(x64_buf *b, int reg) {
    x64_rex(b, false, 0, 0, reg);
    x64_b(b, 0xFFu);
    x64_modrm_rr(b, 1, reg);
}

/* SSE2 / SSSE3 / SSE4.1 encodings */
static inline void emit_sse_rr(x64_buf *b, uint8_t pfx, uint8_t op, int dst, int src) {
    if (pfx)
        x64_b(b, pfx);
    x64_rex(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_rr(b, dst, src);
}

static inline void emit_sse_rri(x64_buf *b, uint8_t pfx, uint8_t op, int dst, int src, uint8_t imm) {
    emit_sse_rr(b, pfx, op, dst, src);
    x64_b(b, imm);
}

static inline void emit_sse_load_disp(x64_buf *b, uint8_t pfx, uint8_t op, int dst, int base,
                                      int32_t disp) {
    if (pfx)
        x64_b(b, pfx);
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_sse_store_disp(x64_buf *b, uint8_t pfx, uint8_t op, int base, int32_t disp,
                                       int src) {
    if (pfx)
        x64_b(b, pfx);
    x64_rex(b, false, src, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_disp(b, src, base, disp);
}

static inline void emit_movdqu_load(x64_buf *b, int dst, int base, int32_t disp) {
    emit_sse_load_disp(b, 0xF3u, 0x6Fu, dst, base, disp);
}

static inline void emit_movdqu_store(x64_buf *b, int base, int32_t disp, int src) {
    emit_sse_store_disp(b, 0xF3u, 0x7Fu, base, disp, src);
}

static inline void emit_movdqa_load(x64_buf *b, int dst, int base, int32_t disp) {
    emit_sse_load_disp(b, 0x66u, 0x6Fu, dst, base, disp);
}

static inline void emit_movq_load(x64_buf *b, int dst, int base, int32_t disp) {
    emit_sse_load_disp(b, 0xF3u, 0x7Eu, dst, base, disp);
}

static inline void emit_movq_load_sib8_disp(x64_buf *b, int dst, int base, int idx, int32_t disp) {
    x64_b(b, 0xF3u);
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x7Eu);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 3u, disp);
}

static inline void emit_movhps_load_sib8_disp(x64_buf *b, int dst, int base, int idx, int32_t disp) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x16u);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 3u, disp);
}

static inline void emit_movdqa(x64_buf *b, int d, int s) {
    if (d != s)
        emit_sse_rr(b, 0x66u, 0x6Fu, d, s);
}
static inline void emit_movd_to_xmm(x64_buf *b, int xmm, int gpr) {
    emit_sse_rr(b, 0x66u, 0x6Eu, xmm, gpr);
}
static inline void emit_movd_from_xmm(x64_buf *b, int gpr, int xmm) {
    emit_sse_rr(b, 0x66u, 0x7Eu, xmm, gpr);
}
static inline void emit_pxor(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0xEFu, d, s); }
static inline void emit_pand(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0xDBu, d, s); }
static inline void emit_por(x64_buf *b, int d, int s)    { emit_sse_rr(b, 0x66u, 0xEBu, d, s); }
static inline void emit_paddw(x64_buf *b, int d, int s)  { emit_sse_rr(b, 0x66u, 0xFDu, d, s); }
static inline void emit_paddd(x64_buf *b, int d, int s)  { emit_sse_rr(b, 0x66u, 0xFEu, d, s); }
static inline void emit_psubw(x64_buf *b, int d, int s)  { emit_sse_rr(b, 0x66u, 0xF9u, d, s); }
static inline void emit_pmullw(x64_buf *b, int d, int s) { emit_sse_rr(b, 0x66u, 0xD5u, d, s); }
static inline void emit_pminsw(x64_buf *b, int d, int s) { emit_sse_rr(b, 0x66u, 0xEAu, d, s); }
static inline void emit_pmaxsw(x64_buf *b, int d, int s) { emit_sse_rr(b, 0x66u, 0xEEu, d, s); }
static inline void emit_packssdw(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0x6Bu, d, s); }
static inline void emit_packuswb(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0x67u, d, s); }
static inline void emit_punpcklqdq(x64_buf *b, int d, int s) { emit_sse_rr(b, 0x66u, 0x6Cu, d, s); }
static inline void emit_pshuflw(x64_buf *b, int d, int s, uint8_t i) { emit_sse_rri(b, 0xF2u, 0x70u, d, s, i); }
static inline void emit_pshufhw(x64_buf *b, int d, int s, uint8_t i) { emit_sse_rri(b, 0xF3u, 0x70u, d, s, i); }
static inline void emit_pshufd(x64_buf *b, int d, int s, uint8_t i)  { emit_sse_rri(b, 0x66u, 0x70u, d, s, i); }

static inline void emit_pshift_imm(x64_buf *b, uint8_t op, int subop, int dst, uint8_t sh) {
    x64_b(b, 0x66u);
    x64_rex(b, false, 0, 0, dst);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_rr(b, subop, dst);
    x64_b(b, sh);
}

static inline void emit_psrlw_imm(x64_buf *b, int d, uint8_t s) { emit_pshift_imm(b, 0x71u, 2, d, s); }
static inline void emit_psllw_imm(x64_buf *b, int d, uint8_t s) { emit_pshift_imm(b, 0x71u, 6, d, s); }
static inline void emit_psrad_imm(x64_buf *b, int d, uint8_t s) { emit_pshift_imm(b, 0x72u, 4, d, s); }

static inline void emit_pextrw(x64_buf *b, int gpr, int xmm, uint8_t lane) {
    x64_b(b, 0x66u);
    x64_rex(b, false, gpr, 0, xmm);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xC5u);
    x64_modrm_rr(b, gpr, xmm);
    x64_b(b, lane);
}

static inline void emit_pinsrw(x64_buf *b, int xmm, int gpr, uint8_t lane) {
    x64_b(b, 0x66u);
    x64_rex(b, false, xmm, 0, gpr);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xC4u);
    x64_modrm_rr(b, xmm, gpr);
    x64_b(b, lane);
}

/* SSE4.1 PBLENDW xmm1, xmm2, imm8 */
static inline void emit_pblendw(x64_buf *b, int dst, int src, uint8_t mask) {
    x64_b(b, 0x66u);
    x64_rex(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x3Au);
    x64_b(b, 0x0Eu);
    x64_modrm_rr(b, dst, src);
    x64_b(b, mask);
}

/* SSE4.1 PMOVZXBW xmm, [base + disp] */
static inline void emit_pmovzxbw_load(x64_buf *b, int dst, int base, int32_t disp) {
    x64_b(b, 0x66u);
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x38u);
    x64_b(b, 0x30u);
    x64_modrm_disp(b, dst, base, disp);
}

/* --------------------------------------------------------------------------
 * Thread-safe code cache & runtime CPUID detection
 * -------------------------------------------------------------------------- */
enum {
    PJIT_CACHE_SLOTS = 1024u, /* power of two */
    PJIT_CODE_BYTES  = 1024u * 1024u,
    PJIT_MAX_KERNEL  = 4096u
};

typedef struct pjit_slot {
    uint64_t  key;
    uintptr_t fn; /* published with release semantics after key + icache flush */
} pjit_slot;

typedef struct pjit_state {
    uint8_t  *code_buf;
    size_t    code_pos;
    size_t    code_cap;
    pjit_slot slots[PJIT_CACHE_SLOTS];
    uint64_t  kernels_compiled;
    bool      initialized;
    bool      has_ssse3;
    bool      has_sse41;
#ifdef _WIN32
    CRITICAL_SECTION lock;
#else
    pthread_mutex_t lock;
#endif
} pjit_state;

static pjit_state g_pjit;
#ifdef _WIN32
static INIT_ONCE g_pjit_once = INIT_ONCE_STATIC_INIT;
#else
static pthread_once_t g_pjit_once = PTHREAD_ONCE_INIT;
#endif

static void detect_x64_features(bool *out_ssse3, bool *out_sse41) {
    unsigned int eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
#if defined(_MSC_VER)
    int info[4] = {0, 0, 0, 0};
    __cpuid(info, 1);
    ecx = (unsigned int)info[2];
    (void)eax; (void)ebx; (void)edx;
#else
    if (__get_cpuid(1u, &eax, &ebx, &ecx, &edx)) {
        (void)eax; (void)ebx; (void)edx;
    }
#endif
    *out_ssse3 = (ecx & (1u << 9u)) != 0u;
    *out_sse41 = (ecx & (1u << 19u)) != 0u;
}

static void pjit_init_impl(void) {
    const char *disable_env = getenv("RDV2X_NO_PIXEL_JIT");
    if (disable_env && disable_env[0] != '\0' && disable_env[0] != '0') {
        rdv_pixel_jit_set_enabled(false);
        g_pjit.code_buf = NULL;
        g_pjit.code_cap = 0u;
        g_pjit.code_pos = 0u;
        g_pjit.initialized = true;
        return;
    }
#ifdef _WIN32
    InitializeCriticalSection(&g_pjit.lock);
    g_pjit.code_buf = (uint8_t *)VirtualAlloc(NULL, PJIT_CODE_BYTES,
                                              MEM_COMMIT | MEM_RESERVE,
                                              PAGE_EXECUTE_READWRITE);
#else
    pthread_mutex_init(&g_pjit.lock, NULL);
    void *p = mmap(NULL, PJIT_CODE_BYTES, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    g_pjit.code_buf = (p == MAP_FAILED) ? NULL : (uint8_t *)p;
#endif
    g_pjit.code_cap = g_pjit.code_buf ? PJIT_CODE_BYTES : 0u;
    g_pjit.code_pos = 0u;
    detect_x64_features(&g_pjit.has_ssse3, &g_pjit.has_sse41);
    g_pjit.initialized = true;
}

#ifdef _WIN32
static BOOL CALLBACK pjit_init_win32(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    pjit_init_impl();
    return TRUE;
}
#endif

static void pjit_ensure_init(void) {
#ifdef _WIN32
    InitOnceExecuteOnce(&g_pjit_once, pjit_init_win32, NULL, NULL);
#else
    pthread_once(&g_pjit_once, pjit_init_impl);
#endif
}

static inline uint32_t pjit_hash(uint64_t k) {
    k ^= k >> 33u;
    k *= UINT64_C(0xff51afd7ed558ccd);
    k ^= k >> 33u;
    k *= UINT64_C(0xc4ceb9fe1a85ec53);
    k ^= k >> 33u;
    return (uint32_t)k & (PJIT_CACHE_SLOTS - 1u);
}

/* --------------------------------------------------------------------------
 * Code generation helpers for individual pixel pipeline stages
 *
 * Register contract inside compiled loop:
 *   RBP = rdv_pixel_jit_ctx *ctx
 *   R8  = uint8_t *dst_ptr
 *   R9  = uint8_t *z_ptr (when zmode || zwrite)
 *   R10 = uint32_t count (remaining pixels)
 *   R11 = const uint8_t *tex_base (local + src_base)
 *   R12 = uint32_t u
 *   R13 = uint32_t v
 *   R14 = uint32_t z (when zmode || zwrite || z_scissor_en)
 *   R15 = uint32_t q (persp_mode==2) or uint64_t const_recip (persp_mode==1)
 *   RBX = bits 0..2: dirty_flags (hit=1, zw=2, dw=4); bits 8..9: dith_idx (0..3)
 *   RAX, RCX, RDX, RSI, RDI = free scratch per pixel
 *
 *   XMM0 = active pixel [B, G, R, A] (4x uint16 in 0..255)
 *   XMM1..XMM5 = scratch
 *   XMM6 = live [cb, cg, cr, ca] (4x int32, 16.16) when iter_color
 *   XMM7 = live [dcb, dcg, dcr, dca] (4x int32) when iter_color
 *   XMM8 = c128 ([128 x 8])
 *   XMM9 = c255 ([255 x 8])
 *   XMM10 = zero ([0 x 8])
 *   XMM11 = fog_color16 (when fog_en)
 *   XMM12 = rgb565_shifts (when src_fmt==4 or dst_read565)
 *   XMM13 = rgb565_mask
 *   XMM14 = rgb565_scale
 *   XMM15 = rgb565_bias
 * -------------------------------------------------------------------------- */
#define CTX_OFF(field) ((int32_t)offsetof(rdv_pixel_jit_ctx, field))
#define CONST_OFF(field) ((int32_t)offsetof(rdv_pjit_consts, field))

/* Emit normalized divide-by-255 on 4x16-bit product sum in xmm_dst:
 * biased = sum + 128; res = (biased + (biased >> 8)) >> 8. Clobbers xmm_tmp. */
static void emit_div255_w(x64_buf *b, int xmm_dst, int xmm_tmp) {
    emit_paddw(b, xmm_dst, XMM8); /* + 128 */
    emit_movdqa(b, xmm_tmp, xmm_dst);
    emit_psrlw_imm(b, xmm_tmp, 8u);
    emit_paddw(b, xmm_dst, xmm_tmp);
    emit_psrlw_imm(b, xmm_dst, 8u);
}

/* Interleaved dual-pair RGB565 unpack for maximum Out-of-Order ILP on x86-64. */
static void emit_unpack565_dual_xmm(x64_buf *b, int xmm_a, int xmm_b, bool nopad) {
    emit_pmullw(b, xmm_a, XMM12);
    emit_pmullw(b, xmm_b, XMM12);
    emit_pand(b, xmm_a, XMM13);
    emit_pand(b, xmm_b, XMM13);
    if (nopad) {
        emit_psrlw_imm(b, xmm_a, 8u);
        emit_psrlw_imm(b, xmm_b, 8u);
    } else {
        emit_psrlw_imm(b, xmm_a, 10u);
        emit_psrlw_imm(b, xmm_b, 10u);
        emit_pmullw(b, xmm_a, XMM14);
        emit_pmullw(b, xmm_b, XMM14);
        emit_paddw(b, xmm_a, XMM15);
        emit_paddw(b, xmm_b, XMM15);
        emit_psrlw_imm(b, xmm_a, 7u);
        emit_psrlw_imm(b, xmm_b, 7u);
    }
}

/* Unpack 1 or 2 RGB565 words already broadcast in xmm_dst (low 64 = w0, high 64 = w1). */
static void emit_unpack565_xmm(x64_buf *b, int xmm_dst, bool nopad) {
    emit_pmullw(b, xmm_dst, XMM12);
    emit_pand(b, xmm_dst, XMM13);
    if (nopad) {
        emit_psrlw_imm(b, xmm_dst, 8u);
    } else {
        emit_psrlw_imm(b, xmm_dst, 10u);
        emit_pmullw(b, xmm_dst, XMM14);
        emit_paddw(b, xmm_dst, XMM15);
        emit_psrlw_imm(b, xmm_dst, 7u);
    }
}

/* Unpack 1 or 2 ARGB4444 words already broadcast in xmm_dst (low 64 = w0, high 64 = w1).
 * Uses r_consts (pointing to g_consts) and XMM5 as scratch. */
static void emit_unpack4444_xmm(x64_buf *b, int xmm_dst, bool nopad, int r_consts) {
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb4444_shifts));
    emit_pmullw(b, xmm_dst, XMM5);
    emit_psrlw_imm(b, xmm_dst, 12u);
    if (nopad) {
        emit_psllw_imm(b, xmm_dst, 4u);
    } else {
        emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb4444_scale));
        emit_pmullw(b, xmm_dst, XMM5);
    }
}

/* Unpack 1 or 2 ARGB1555 words already broadcast in xmm_dst (low 64 = w0, high 64 = w1).
 * Uses r_consts (pointing to g_consts), XMM4, XMM5 as scratch. */
static void emit_unpack1555_xmm(x64_buf *b, int xmm_dst, bool nopad, int r_consts) {
    emit_movdqa(b, XMM4, xmm_dst);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_amask));
    emit_pand(b, XMM4, XMM5);
    emit_psrlw_imm(b, XMM4, 15u);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_ascale));
    emit_pmullw(b, XMM4, XMM5);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_shifts));
    emit_pmullw(b, xmm_dst, XMM5);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_mask));
    emit_pand(b, xmm_dst, XMM5);
    if (nopad) {
        emit_psrlw_imm(b, xmm_dst, 8u);
    } else {
        emit_psrlw_imm(b, xmm_dst, 11u);
        emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_scale));
        emit_pmullw(b, xmm_dst, XMM5);
        emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_bias));
        emit_paddw(b, xmm_dst, XMM5);
        emit_psrlw_imm(b, xmm_dst, 6u);
    }
    emit_por(b, xmm_dst, XMM4);
}

/* Broadcast a single 16-bit value in gpr to low 4 lanes of xmm_dst. */
static void emit_splat16_lo(x64_buf *b, int xmm_dst, int gpr) {
    emit_movd_to_xmm(b, xmm_dst, gpr);
    emit_pshuflw(b, xmm_dst, xmm_dst, 0x00u);
}

/* Broadcast a single 16-bit value in gpr to all 8 lanes of xmm_dst. */
static void emit_splat16_all(x64_buf *b, int xmm_dst, int gpr) {
    emit_movd_to_xmm(b, xmm_dst, gpr);
    emit_pshuflw(b, xmm_dst, xmm_dst, 0x00u);
    emit_pshufd(b, xmm_dst, xmm_dst, 0x00u);
}

/* Pack two 16-bit words (gpr_lo, gpr_hi) so low 64 bits = [gpr_lo x 4],
 * high 64 bits = [gpr_hi x 4]. Zero temp XMM register needed! */
static void emit_splat16_pair(x64_buf *b, int xmm_dst, int gpr_lo, int gpr_hi) {
    emit_movd_to_xmm(b, xmm_dst, gpr_lo);
    emit_pinsrw(b, xmm_dst, gpr_hi, 4u);
    emit_pshuflw(b, xmm_dst, xmm_dst, 0x00u);
    emit_pshufhw(b, xmm_dst, xmm_dst, 0x00u);
}

/* Emit texture_axis_wide on 64-bit reg (tu or tv) -> 32-bit result in same reg.
 * Clobbers r_tmp. */
static void emit_tex_axis(x64_buf *b, int reg, int r_tmp, bool clamp,
                          int32_t mask_f_off, int32_t edge_off) {
    if (!clamp) {
        x64_shr_ri32(b, reg, 8u);
        x64_and_rm32(b, reg, X64_RBP, mask_f_off);
    } else {
        /* if (reg < 0) reg = 0; else { c = (uint64)reg >> 8; reg = min(c, edge); } */
        x64_mov_ri32(b, r_tmp, 0u);
        x64_test_rr64(b, reg, reg);
        emit_cmovcc64(b, X64_CC_S, reg, r_tmp);
        x64_shr_ri64(b, reg, 8u);
        x64_load32(b, r_tmp, X64_RBP, edge_off); /* zero-extended to 64-bit! */
        emit_cmp_rr64(b, reg, r_tmp);
        emit_cmovcc64(b, X64_CC_A, reg, r_tmp);
    }
}

/* Emit Z comparison jump-if-fail for zmode (1..6 or RDV_Z_LEQUAL_PLUS_ONE=8).
 * new_z in r_new, old_z in r_old. Returns patch site for jump to skip_pixel. */
static size_t emit_z_compare_fail(x64_buf *b, unsigned zmode, int r_new, int r_old, int r_tmp) {
    int fail_cc = X64_CC_AE;
    if (zmode == RDV_Z_LEQUAL_PLUS_ONE) {
        x64_lea_disp32(b, r_tmp, r_old, 1);
        x64_cmp_rr32(b, r_new, r_tmp);
        return x64_jcc_rel32(b, X64_CC_A, 0);
    }
    x64_cmp_rr32(b, r_new, r_old);
    switch (zmode) {
    case 1u: fail_cc = X64_CC_AE; break; /* <  fails on >= */
    case 2u: fail_cc = X64_CC_NE; break; /* == fails on != */
    case 3u: fail_cc = X64_CC_A;  break; /* <= fails on >  */
    case 4u: fail_cc = X64_CC_BE; break; /* >  fails on <= */
    case 5u: fail_cc = X64_CC_E;  break; /* != fails on == */
    case 6u: fail_cc = X64_CC_B;  break; /* >= fails on <  */
    default: fail_cc = X64_CC_NE; break;
    }
    return x64_jcc_rel32(b, fail_cc, 0);
}

/* Emit saturate int64 reg to [INT32_MIN, INT32_MAX]. Clobbers r_tmp. */
static void emit_sat_i32(x64_buf *b, int reg, int r_tmp) {
    x64_mov_ri64(b, r_tmp, (uint64_t)(int64_t)INT32_MIN);
    emit_cmp_rr64(b, reg, r_tmp);
    emit_cmovcc64(b, X64_CC_L, reg, r_tmp);
    x64_mov_ri64(b, r_tmp, (uint64_t)(int64_t)INT32_MAX);
    emit_cmp_rr64(b, reg, r_tmp);
    emit_cmovcc64(b, X64_CC_G, reg, r_tmp);
}

/* Emit horizontal+vertical bilinear on XMM0 (left pair: [c00, c01]) and
 * XMM1 (right pair: [c10, c11]) with splatted fu in XMM2 (all 8 lanes) and
 * splatted fv in XMM3 (low 4 lanes). Zero memory traffic!
 * Result [B, G, R, A] left in low 64 bits of XMM0. */
static void emit_bilinear_xmm_regs(x64_buf *b) {
    /* Horizontal: XMM4 = 256 - fu (via 255 - fu + 1? Even faster: sub from c256?
     * Wait: XMM2 = fu (0..255), XMM9 = 255 -> XMM4 = 255 - fu, then we want 256 - fu = (255-fu)+1!
     * Or: (left * (256 - fu) + right * fu + 128) >> 8 = (left * 256 + (right - left) * fu + 128) >> 8
     * WAIT: right - left is signed [-255, +255], (right - left)*fu fits in signed int16?
     * Check: -255 * 255 = -65025 (overflows int16!). So use unsigned:
     * left * (255 - fu) + left + right * fu + 128!
     * CHECK: left * (256 - fu) + right * fu + 128 = left*(255-fu) + right*fu + left + 128!
     * Zero extra constant needed: XMM9 is ALREADY 255 in all 8 lanes!! */
    emit_movdqa(b, XMM4, XMM9);
    emit_psubw(b, XMM4, XMM2);   /* 255 - fu */
    emit_pmullw(b, XMM4, XMM0);  /* left * (255 - fu) */
    emit_paddw(b, XMM4, XMM0);   /* left * (256 - fu) */
    emit_pmullw(b, XMM1, XMM2);  /* right * fu */
    emit_paddw(b, XMM4, XMM1);
    emit_paddw(b, XMM4, XMM8);   /* + 128 */
    emit_psrlw_imm(b, XMM4, 8u); /* horizontal: low64 = top, high64 = bottom */
    /* Vertical: XMM0 = top, XMM1 = bottom, XMM3 = fv */
    emit_pshufd(b, XMM1, XMM4, 0xEEu);
    emit_movdqa(b, XMM0, XMM9);
    emit_psubw(b, XMM0, XMM3);   /* 255 - fv */
    emit_pmullw(b, XMM0, XMM4);  /* top * (255 - fv) */
    emit_paddw(b, XMM0, XMM4);   /* top * (256 - fv) */
    emit_pmullw(b, XMM1, XMM3);  /* bottom * fv */
    emit_paddw(b, XMM0, XMM1);
    emit_paddw(b, XMM0, XMM8);   /* + 128 */
    emit_psrlw_imm(b, XMM0, 8u);
}

/* --------------------------------------------------------------------------
 * Main state-specialized span kernel compiler
 * -------------------------------------------------------------------------- */
static bool compile_pixel_kernel(x64_buf *b, rdv_pixel_jit_key key, bool has_sse41) {
    const unsigned dst_fmt       = (unsigned)key.f.dst_fmt;
    const unsigned src_func      = (unsigned)key.f.src_func;
    const unsigned src_fmt       = (unsigned)key.f.src_fmt;
    const bool     bilinear      = key.f.src_filter != 0u;
    const bool     src_nopad     = key.f.src_nopad != 0u;
    const bool     src_bgr       = key.f.src_bgr != 0u;
    const bool     dst_nopad     = key.f.dst_nopad != 0u;
    const bool     dst_bgr       = key.f.dst_bgr != 0u;
    const bool     swap_uv       = key.f.swap_uv != 0u;
    const bool     u_clamp       = key.f.u_clamp != 0u;
    const bool     v_clamp       = key.f.v_clamp != 0u;
    const unsigned persp_mode    = (unsigned)key.f.persp_mode;
    const bool     refine        = key.f.refine_seed != 0u;
    const bool     keep_wide     = key.f.keep_wide != 0u;
    const bool     zero_uses_uv  = key.f.zero_uses_uv != 0u;
    const unsigned zmode         = (unsigned)key.f.zmode;
    const bool     zwrite        = key.f.zwrite != 0u;
    const bool     z_scissor_en  = key.f.z_scissor_en != 0u;
    const bool     chroma_en     = key.f.chroma_en != 0u;
    const bool     alpha_test_en = key.f.alpha_test_en != 0u;
    const unsigned blend_mode    = (unsigned)key.f.blend_mode;
    const bool     read_dst      = key.f.read_dst != 0u;
    const bool     fog_en        = key.f.fog_en != 0u;
    const bool     fog_q8        = key.f.fog_q8 != 0u;
    const bool     mod_q8        = key.f.mod_q8 != 0u;
    const bool     dither_en     = key.f.dither_en != 0u;
    const bool     iter_color    = key.f.iter_color != 0u;
    const bool     iter_f        = key.f.iter_f != 0u;
    const bool     x_neg         = key.f.x_neg != 0u;

    /* Validate supported combinations */
    if (dst_fmt != 4u && dst_fmt != 12u)
        return false;
    if (src_func != 0u && src_func != 1u && src_func != 3u)
        return false;
    if (src_func != 0u && src_fmt != 4u && src_fmt != 5u && src_fmt != 6u && src_fmt != 8u)
        return false;
    if (chroma_en && (src_fmt != 4u || bilinear))
        return false;
    if (zmode == 7u || (zmode > 6u && zmode != RDV_Z_LEQUAL_PLUS_ONE))
        return false;
    if (blend_mode > RDV_PJIT_BLEND_ADD_OPAQUE)
        return false;
    if (dst_fmt == 12u && (blend_mode != RDV_PJIT_BLEND_NONE || dither_en))
        return false;

    const bool use_z       = zmode != 0u || zwrite;
    const bool early_z     = use_z && !alpha_test_en;
    const bool late_z      = use_z && alpha_test_en;
    const bool need_alpha  = alpha_test_en || blend_mode == RDV_PJIT_BLEND_SRC_ALPHA ||
                             blend_mode == RDV_PJIT_BLEND_PREMUL || dst_fmt == 12u;
    const bool load_565_c  = (src_func != 0u && src_fmt == 4u) ||
                             (read_dst && dst_fmt == 4u &&
                              blend_mode != RDV_PJIT_BLEND_REPLACE_RD);
    const int32_t dst_step = (dst_fmt == 4u ? 2 : 4) * (x_neg ? -1 : 1);
    const int32_t z_step   = 2 * (x_neg ? -1 : 1);

    /* Track jump patches to next_pixel */
    size_t skip_patches[16];
    unsigned num_skips = 0u;

    /* ---- PROLOGUE ---- */
    x64_push(b, X64_RBX);
    x64_push(b, X64_RBP);
    x64_push(b, X64_RSI);
    x64_push(b, X64_RDI);
    x64_push(b, X64_R12);
    x64_push(b, X64_R13);
    x64_push(b, X64_R14);
    x64_push(b, X64_R15);
#ifdef _WIN32
    int save_xmms[10];
    int n_save_xmms = 0;
    if (iter_color) {
        save_xmms[n_save_xmms++] = XMM6;
        save_xmms[n_save_xmms++] = XMM7;
    }
    save_xmms[n_save_xmms++] = XMM8;
    save_xmms[n_save_xmms++] = XMM9;
    if (iter_color)
        save_xmms[n_save_xmms++] = XMM10;
    if (fog_en)
        save_xmms[n_save_xmms++] = XMM11;
    if (load_565_c) {
        save_xmms[n_save_xmms++] = XMM12;
        save_xmms[n_save_xmms++] = XMM13;
        if (!src_nopad || !dst_nopad) {
            save_xmms[n_save_xmms++] = XMM14;
            save_xmms[n_save_xmms++] = XMM15;
        }
    }
    const int32_t xmm_frame = n_save_xmms * 16 + 8;
    x64_sub_ri64(b, X64_RSP, xmm_frame);
    for (int i = 0; i < n_save_xmms; ++i)
        emit_movdqu_store(b, X64_RSP, i * 16, save_xmms[i]);
    x64_mov_rr64(b, X64_RBP, X64_RCX); /* Win64 arg0 = RCX */
#else
    x64_mov_rr64(b, X64_RBP, X64_RDI); /* SysV arg0 = RDI */
#endif

    /* Load loop-invariant GPRs */
    x64_load64(b, X64_R8, X64_RBP, CTX_OFF(dst_ptr));
    if (use_z)
        x64_load64(b, X64_R9, X64_RBP, CTX_OFF(z_ptr));
    x64_load32(b, X64_R10, X64_RBP, CTX_OFF(count));
    if (src_func != 0u) {
        x64_load64(b, X64_R11, X64_RBP, CTX_OFF(tex_base));
        x64_load32(b, X64_R12, X64_RBP, CTX_OFF(u));
        x64_load32(b, X64_R13, X64_RBP, CTX_OFF(v));
        if (persp_mode == RDV_PJIT_PERSP_CONST_Q)
            x64_load32(b, X64_R15, X64_RBP, CTX_OFF(const_recip)); /* zero-extended to 64 */
        else if (persp_mode == RDV_PJIT_PERSP_VARY_Q)
            x64_load32(b, X64_R15, X64_RBP, CTX_OFF(q));
    }
    if (use_z || z_scissor_en)
        x64_load32(b, X64_R14, X64_RBP, CTX_OFF(z));

    /* RBX = (dith_init << 8) | 0 (dirty_flags in low 3 bits) */
    if (dither_en) {
        x64_load32(b, X64_RBX, X64_RBP, CTX_OFF(dith_init));
        x64_shl_ri32(b, X64_RBX, 8u);
    } else {
        x64_mov_ri32(b, X64_RBX, 0u);
    }

    /* Load loop-invariant XMM constants */
    x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
    emit_movdqa_load(b, XMM8, X64_RAX, CONST_OFF(c128));
    emit_movdqa_load(b, XMM9, X64_RAX, CONST_OFF(c255));
    if (iter_color)
        emit_pxor(b, XMM10, XMM10);
    if (fog_en)
        emit_movdqu_load(b, XMM11, X64_RBP, CTX_OFF(fog_color16));
    if (load_565_c) {
        emit_movdqa_load(b, XMM12, X64_RAX, CONST_OFF(rgb565_shifts));
        emit_movdqa_load(b, XMM13, X64_RAX, CONST_OFF(rgb565_mask));
        if (!src_nopad || !dst_nopad) {
            emit_movdqa_load(b, XMM14, X64_RAX, CONST_OFF(rgb565_scale));
            emit_movdqa_load(b, XMM15, X64_RAX, CONST_OFF(rgb565_bias));
        }
    }
    if (iter_color) {
        emit_movdqu_load(b, XMM6, X64_RBP, CTX_OFF(c_init));
        emit_movdqu_load(b, XMM7, X64_RBP, CTX_OFF(c_step));
    }

    /* ====================================================================
     * PIXEL LOOP TOP
     * ==================================================================== */
    const size_t loop_top = b->pos;

    /* ---- STAGE 1: Z-SCISSOR & EARLY-Z TEST ---- */
    if (z_scissor_en) {
        emit_test_ri32(b, X64_R14, 0xf8000000u);
        skip_patches[num_skips++] = x64_jcc_rel32(b, X64_CC_NE, 0);
    }
    if (early_z) {
        if (zmode != 0u) {
            emit_load16z(b, X64_RAX, X64_R9, 0);
            x64_rol16_8(b, X64_RAX); /* old_z in EAX */
            x64_mov_rr32(b, X64_RDX, X64_R14);
            x64_shr_ri32(b, X64_RDX, 11u);
            x64_and_ri32(b, X64_RDX, 0xffffu); /* new_z in EDX */
            skip_patches[num_skips++] = emit_z_compare_fail(b, zmode, X64_RDX, X64_RAX, X64_RCX);
            if (zwrite)
                x64_store32(b, X64_RBP, CTX_OFF(tmp_oldz), X64_RAX);
        }
    }

    /* ---- STAGE 2: TEXTURE SAMPLING / UNTEXTURED BASE COLOR -> XMM0 ---- */
    if (src_func == 0u) {
        /* Untextured: color = Gouraud (xmm6) or constant base_color16 */
        if (iter_color) {
            emit_movdqa(b, XMM0, XMM6);
            emit_psrad_imm(b, XMM0, 16u);
            emit_packssdw(b, XMM0, XMM0);
            emit_pmaxsw(b, XMM0, XMM10);
            emit_pminsw(b, XMM0, XMM9);
        } else {
            emit_movq_load(b, XMM0, X64_RBP, CTX_OFF(base_color16));
        }
    } else {
        /* Step 2a: Compute projected (tu in RAX, tv in RDX) */
        if (persp_mode == RDV_PJIT_PERSP_AFFINE) {
            x64_movsxd(b, X64_RAX, X64_R12);
            x64_movsxd(b, X64_RDX, X64_R13);
        } else if (persp_mode == RDV_PJIT_PERSP_CONST_Q) {
            x64_load32(b, X64_RCX, X64_RBP, CTX_OFF(const_shift));
            x64_load64(b, X64_RSI, X64_RBP, CTX_OFF(const_bias));
            /* tu */
            x64_movsxd(b, X64_RAX, X64_R12);
            x64_imul_rr(b, true, X64_RAX, X64_R15);
            x64_mov_rr64(b, X64_RDX, X64_RAX);
            emit_sar_ri64(b, X64_RDX, 63u);
            emit_and_rr64(b, X64_RDX, X64_RSI);
            x64_add_rr64(b, X64_RAX, X64_RDX);
            emit_sar_cl64(b, X64_RAX);
            /* tv */
            x64_movsxd(b, X64_RDX, X64_R13);
            x64_imul_rr(b, true, X64_RDX, X64_R15);
            x64_mov_rr64(b, X64_RDI, X64_RDX);
            emit_sar_ri64(b, X64_RDI, 63u);
            emit_and_rr64(b, X64_RDI, X64_RSI);
            x64_add_rr64(b, X64_RDX, X64_RDI);
            emit_sar_cl64(b, X64_RDX);
            if (!keep_wide) {
                emit_sat_i32(b, X64_RAX, X64_RDI);
                emit_sat_i32(b, X64_RDX, X64_RDI);
            }
        } else {
            /* RDV_PJIT_PERSP_VARY_Q */
            x64_test_rr32(b, X64_R15, X64_R15);
            const size_t qz_patch = x64_jcc_rel32(b, X64_CC_E, 0);
            x64_bsr32(b, X64_RCX, X64_R15);
            x64_xor_ri32(b, X64_RCX, 31u);     /* cl = norm = 31 - bsr(q) */
            x64_mov_rr32(b, X64_RSI, X64_R15);
            x64_shl_cl32(b, X64_RSI);          /* esi = normalized */
            x64_mov_rr32(b, X64_RDX, X64_RSI);
            x64_shr_ri32(b, X64_RDX, 19u);     /* edx = idx */
            x64_load64(b, X64_RDI, X64_RBP, CTX_OFF(seed_table));
            emit_load32_sib4(b, X64_RDI, X64_RDI, X64_RDX); /* rdi = recip (zext) */
            /* cl = 38 - norm */
            x64_mov_ri32(b, X64_RAX, 38u);
            x64_sub_rr32(b, X64_RAX, X64_RCX);
            x64_mov_rr32(b, X64_RCX, X64_RAX);
            if (refine) {
                /* Newton step: factor = ((1<<63) - norm*recip) >> 31;
                 * recip = (uint32)((recip*factor + (1<<30)) >> 31) */
                x64_imul_rr(b, true, X64_RSI, X64_RDI);
                x64_mov_ri64(b, X64_RAX, UINT64_C(0x8000000000000000));
                emit_sub_rr64(b, X64_RAX, X64_RSI);
                x64_shr_ri64(b, X64_RAX, 31u);
                x64_imul_rr(b, true, X64_RDI, X64_RAX);
                x64_add_ri64(b, X64_RDI, 0x40000000);
                x64_shr_ri64(b, X64_RDI, 31u);
                x64_mov_rr32(b, X64_RDI, X64_RDI); /* zero-extend 32->64 */
            }
            /* rsi = bias = (1ULL << cl) - 1 */
            x64_mov_ri32(b, X64_RSI, 1u);
            emit_shl_cl64(b, X64_RSI);
            x64_sub_ri64(b, X64_RSI, 1);
            /* tu -> RAX */
            x64_movsxd(b, X64_RAX, X64_R12);
            x64_imul_rr(b, true, X64_RAX, X64_RDI);
            x64_mov_rr64(b, X64_RDX, X64_RAX);
            emit_sar_ri64(b, X64_RDX, 63u);
            emit_and_rr64(b, X64_RDX, X64_RSI);
            x64_add_rr64(b, X64_RAX, X64_RDX);
            emit_sar_cl64(b, X64_RAX);
            /* tv -> RDX */
            x64_movsxd(b, X64_RDX, X64_R13);
            x64_imul_rr(b, true, X64_RDX, X64_RDI);
            x64_mov_rr64(b, X64_RDI, X64_RDX);
            emit_sar_ri64(b, X64_RDI, 63u);
            emit_and_rr64(b, X64_RDI, X64_RSI);
            x64_add_rr64(b, X64_RDX, X64_RDI);
            emit_sar_cl64(b, X64_RDX);
            if (!keep_wide) {
                emit_sat_i32(b, X64_RAX, X64_RDI);
                emit_sat_i32(b, X64_RDX, X64_RDI);
            }
            const size_t q_done_patch = x64_jmp_rel32(b, 0);
            x64_patch_rel32(b, qz_patch, b->pos);
            if (zero_uses_uv) {
                x64_movsxd(b, X64_RAX, X64_R12);
                x64_movsxd(b, X64_RDX, X64_R13);
            } else {
                x64_mov_ri32(b, X64_RAX, 0u);
                x64_mov_ri32(b, X64_RDX, 0u);
            }
            x64_patch_rel32(b, q_done_patch, b->pos);
        }

        if (swap_uv) {
            x64_mov_rr64(b, X64_RSI, X64_RAX);
            x64_mov_rr64(b, X64_RAX, X64_RDX);
            x64_mov_rr64(b, X64_RDX, X64_RSI);
        }

        /* Step 2b: Apply axis wrap/clamp -> uf in EAX, vf in EDX */
        emit_tex_axis(b, X64_RAX, X64_RCX, u_clamp, CTX_OFF(umask_f), CTX_OFF(u_edge));
        emit_tex_axis(b, X64_RDX, X64_RCX, v_clamp, CTX_OFF(vmask_f), CTX_OFF(v_edge));

        if (!bilinear) {
            /* Point sampling: u0 in EAX, v0 in EDX */
            x64_shr_ri32(b, X64_RAX, 8u); /* u0 */
            x64_shr_ri32(b, X64_RDX, 8u); /* v0 */
            emit_imul_rm32(b, X64_RDX, X64_RBP, CTX_OFF(src_stride)); /* row0 */
            if (src_fmt == 8u) {
                /* 4-bit indexed: branchless 1-uop nibble extract (no shr cl!) */
                x64_mov_rr32(b, X64_RCX, X64_RAX);
                x64_shr_ri32(b, X64_RCX, 1u);
                x64_add_rr32(b, X64_RDX, X64_RCX);
                x64_load8z_idx(b, X64_RSI, X64_R11, X64_RDX);
                x64_mov_rr32(b, X64_RCX, X64_RSI);
                x64_shr_ri32(b, X64_RCX, 4u);
                x64_and_ri32(b, X64_RSI, 15u);
                emit_test_ri32(b, X64_RAX, 1u);
                x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RCX);
                x64_load64(b, X64_RAX, X64_RBP, CTX_OFF(pal64));
                emit_movq_load_sib8_disp(b, XMM0, X64_RAX, X64_RSI, 0);
            } else {
                /* Direct 16-bit (RGB565 / ARGB4444 / ARGB1555) */
                x64_lea_sum32(b, X64_RDX, X64_RDX, X64_RAX);
                x64_add_rr32(b, X64_RDX, X64_RAX); /* row0 + u0*2 */
                x64_load16z_idx(b, X64_RSI, X64_R11, X64_RDX);
                x64_rol16_8(b, X64_RSI); /* w00 in ESI */

                if (chroma_en) {
                    /* Chroma check on raw 16-bit w00:
                     * ((w00 * 0x00010001) ^ chroma_val) & chroma_mask == 0 */
                    x64_mov_rr32(b, X64_RAX, X64_RSI);
                    x64_shl_ri32(b, X64_RAX, 16u);
                    x64_or_rr32(b, X64_RAX, X64_RSI);
                    x64_load32(b, X64_RCX, X64_RBP, CTX_OFF(chroma_val));
                    x64_xor_rr32(b, X64_RAX, X64_RCX);
                    x64_and_rm32(b, X64_RAX, X64_RBP, CTX_OFF(chroma_mask));
                    if (alpha_test_en) {
                        /* Match -> alpha=0 <= alpha_thres -> immediate reject! */
                        skip_patches[num_skips++] = x64_jcc_rel32(b, X64_CC_E, 0);
                        emit_splat16_lo(b, XMM0, X64_RSI);
                        emit_unpack565_xmm(b, XMM0, src_nopad);
                        if (need_alpha) {
                            x64_mov_ri32(b, X64_RAX, 255u);
                            emit_pinsrw(b, XMM0, X64_RAX, 3u);
                        }
                    } else {
                        /* Match -> transparent black (0x00000000) */
                        const size_t no_match = x64_jcc_rel32(b, X64_CC_NE, 0);
                        emit_pxor(b, XMM0, XMM0);
                        const size_t chroma_done = x64_jmp_rel32(b, 0);
                        x64_patch_rel32(b, no_match, b->pos);
                        emit_splat16_lo(b, XMM0, X64_RSI);
                        emit_unpack565_xmm(b, XMM0, src_nopad);
                        if (need_alpha) {
                            x64_mov_ri32(b, X64_RAX, 255u);
                            emit_pinsrw(b, XMM0, X64_RAX, 3u);
                        }
                        x64_patch_rel32(b, chroma_done, b->pos);
                    }
                } else {
                    emit_splat16_lo(b, XMM0, X64_RSI);
                    if (src_fmt == 4u) {
                        emit_unpack565_xmm(b, XMM0, src_nopad);
                        if (need_alpha) {
                            x64_mov_ri32(b, X64_RAX, 255u);
                            emit_pinsrw(b, XMM0, X64_RAX, 3u);
                        }
                    } else {
                        x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                        if (src_fmt == 5u)
                            emit_unpack4444_xmm(b, XMM0, src_nopad, X64_RAX);
                        else
                            emit_unpack1555_xmm(b, XMM0, src_nopad, X64_RAX);
                    }
                }
                if (src_bgr)
                    emit_pshuflw(b, XMM0, XMM0, 0xC6u);
            }
        } else {
            /* Bilinear sampling: splat fu -> XMM2 (all 8 lanes) and fv -> XMM3 (low 4 lanes)
             * directly in XMM registers with zero stack traffic! */
            x64_mov_rr32(b, X64_RCX, X64_RAX);
            x64_and_ri32(b, X64_RCX, 255u);
            emit_splat16_all(b, XMM2, X64_RCX);
            x64_mov_rr32(b, X64_RCX, X64_RDX);
            x64_and_ri32(b, X64_RCX, 255u);
            emit_splat16_lo(b, XMM3, X64_RCX);

            x64_shr_ri32(b, X64_RAX, 8u); /* u0 */
            x64_shr_ri32(b, X64_RDX, 8u); /* v0 */
            /* u1 -> ESI */
            x64_lea_disp32(b, X64_RSI, X64_RAX, 1);
            if (!u_clamp) {
                x64_and_rm32(b, X64_RSI, X64_RBP, CTX_OFF(umask));
            } else {
                x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(umask));
                x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RAX);
            }
            /* v1 -> RDI */
            x64_lea_disp32(b, X64_RDI, X64_RDX, 1);
            if (!v_clamp) {
                x64_and_rm32(b, X64_RDI, X64_RBP, CTX_OFF(vmask));
            } else {
                x64_cmp_rm32(b, X64_RDX, X64_RBP, CTX_OFF(vmask));
                x64_cmovcc32(b, X64_CC_E, X64_RDI, X64_RDX);
            }
            /* row0 -> RDX, row1 -> RDI (full 64-bit pointers) */
            emit_imul_rm32(b, X64_RDX, X64_RBP, CTX_OFF(src_stride));
            emit_imul_rm32(b, X64_RDI, X64_RBP, CTX_OFF(src_stride));
            x64_add_rr64(b, X64_RDX, X64_R11); /* RDX = r0 ptr */
            x64_add_rr64(b, X64_RDI, X64_R11); /* RDI = r1 ptr */

            if (src_fmt == 8u) {
                /* 4-bit indexed bilinear: EAX=u0, ESI=u1, RDX=r0, RDI=r1.
                 * Pack top|bot bytes into one GPR and extract both nibbles at once! */
                x64_store32(b, X64_RBP, CTX_OFF(tmp_v0), X64_RSI); /* save u1 */
                x64_mov_rr32(b, X64_RCX, X64_RAX);
                x64_shr_ri32(b, X64_RCX, 1u); /* u0 >> 1 */
                x64_load8z_idx(b, X64_RSI, X64_RDX, X64_RCX);
                x64_load8z_idx(b, X64_RCX, X64_RDI, X64_RCX);
                x64_shl_ri32(b, X64_RCX, 8u);
                x64_or_rr32(b, X64_RSI, X64_RCX); /* esi = top | (bot << 8) */
                x64_mov_rr32(b, X64_RCX, X64_RSI);
                x64_shr_ri32(b, X64_RCX, 4u);
                emit_test_ri32(b, X64_RAX, 1u);
                x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RCX);
                x64_load64(b, X64_RAX, X64_RBP, CTX_OFF(pal64));
                x64_mov_rr32(b, X64_RCX, X64_RSI);
                x64_and_ri32(b, X64_RCX, 15u);
                emit_movq_load_sib8_disp(b, XMM0, X64_RAX, X64_RCX, 0);
                x64_shr_ri32(b, X64_RSI, 8u);
                x64_and_ri32(b, X64_RSI, 15u);
                emit_movhps_load_sib8_disp(b, XMM0, X64_RAX, X64_RSI, 0);
                /* Right pair: (u1, r0) and (u1, r1) -> XMM1 */
                x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(tmp_v0)); /* u1 */
                x64_mov_rr32(b, X64_RCX, X64_RAX);
                x64_shr_ri32(b, X64_RCX, 1u);
                x64_load8z_idx(b, X64_RSI, X64_RDX, X64_RCX);
                x64_load8z_idx(b, X64_RCX, X64_RDI, X64_RCX);
                x64_shl_ri32(b, X64_RCX, 8u);
                x64_or_rr32(b, X64_RSI, X64_RCX);
                x64_mov_rr32(b, X64_RCX, X64_RSI);
                x64_shr_ri32(b, X64_RCX, 4u);
                emit_test_ri32(b, X64_RAX, 1u);
                x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RCX);
                x64_load64(b, X64_RAX, X64_RBP, CTX_OFF(pal64));
                x64_mov_rr32(b, X64_RCX, X64_RSI);
                x64_and_ri32(b, X64_RCX, 15u);
                emit_movq_load_sib8_disp(b, XMM1, X64_RAX, X64_RCX, 0);
                x64_shr_ri32(b, X64_RSI, 8u);
                x64_and_ri32(b, X64_RSI, 15u);
                emit_movhps_load_sib8_disp(b, XMM1, X64_RAX, X64_RSI, 0);
                /* Already 16-bit unpacked in XMM0/XMM1! Run bilinear directly! */
                emit_bilinear_xmm_regs(b);
            } else {
                /* Direct 16-bit bilinear: EAX=u0, ESI=u1, RDX=r0, RDI=r1 */
                emit_load16z_sib2(b, X64_RCX, X64_RDX, X64_RAX);
                x64_rol16_8(b, X64_RCX);
                emit_load16z_sib2(b, X64_RAX, X64_RDI, X64_RAX);
                x64_rol16_8(b, X64_RAX);
                emit_splat16_pair(b, XMM0, X64_RCX, X64_RAX);
                emit_load16z_sib2(b, X64_RCX, X64_RDX, X64_RSI);
                x64_rol16_8(b, X64_RCX);
                emit_load16z_sib2(b, X64_RAX, X64_RDI, X64_RSI);
                x64_rol16_8(b, X64_RAX);
                emit_splat16_pair(b, XMM1, X64_RCX, X64_RAX);
                if (src_fmt == 4u) {
                    emit_unpack565_dual_xmm(b, XMM0, XMM1, src_nopad);
                } else {
                    x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                    if (src_fmt == 5u) {
                        emit_unpack4444_xmm(b, XMM0, src_nopad, X64_RAX);
                        emit_unpack4444_xmm(b, XMM1, src_nopad, X64_RAX);
                    } else {
                        emit_unpack1555_xmm(b, XMM0, src_nopad, X64_RAX);
                        emit_unpack1555_xmm(b, XMM1, src_nopad, X64_RAX);
                    }
                }
                if (src_bgr) {
                    emit_pshuflw(b, XMM0, XMM0, 0xC6u);
                    emit_pshufhw(b, XMM0, XMM0, 0xC6u);
                    emit_pshuflw(b, XMM1, XMM1, 0xC6u);
                    emit_pshufhw(b, XMM1, XMM1, 0xC6u);
                }
                emit_bilinear_xmm_regs(b);
                if (src_fmt == 4u && need_alpha) {
                    x64_mov_ri32(b, X64_RAX, 255u);
                    emit_pinsrw(b, XMM0, X64_RAX, 3u);
                }
            }
        }

        /* ---- STAGE 3: MODULATE (src_func == 3) ---- */
        if (src_func == 3u) {
            if (iter_color) {
                emit_movdqa(b, XMM1, XMM6);
                emit_psrad_imm(b, XMM1, 16u);
                emit_packssdw(b, XMM1, XMM1);
                emit_pmaxsw(b, XMM1, XMM10);
                emit_pminsw(b, XMM1, XMM9);
            } else {
                emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(base_color16));
            }
            emit_pmullw(b, XMM0, XMM1);
            if (mod_q8) {
                emit_paddw(b, XMM0, XMM8);
                emit_psrlw_imm(b, XMM0, 8u);
            } else {
                emit_div255_w(b, XMM0, XMM1);
            }
        }
    }

    /* ---- STAGE 4: ALPHA TEST ---- */
    if (alpha_test_en) {
        emit_pextrw(b, X64_RAX, XMM0, 3u);
        x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(alpha_thres));
        skip_patches[num_skips++] = x64_jcc_rel32(b, X64_CC_LE, 0);
    }

    /* ---- STAGE 5: DISTANCE FOG ---- */
    if (fog_en) {
        if (need_alpha)
            emit_movdqa(b, XMM4, XMM0); /* preserve alpha lane 3 */
        if (iter_f) {
            /* clamp_fixed_color(cf): v <= 0 ? 0 : v >= 255<<16 ? 255 : v >> 16 */
            x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(cf));
            x64_sar_ri32(b, X64_RAX, 16u);
            x64_mov_ri32(b, X64_RCX, 0u);
            x64_test_rr32(b, X64_RAX, X64_RAX);
            x64_cmovcc32(b, X64_CC_S, X64_RAX, X64_RCX);
            x64_mov_ri32(b, X64_RCX, 255u);
            x64_cmp_ri32(b, X64_RAX, 255u);
            x64_cmovcc32(b, X64_CC_G, X64_RAX, X64_RCX);
        } else {
            x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(const_fog));
        }
        emit_splat16_lo(b, XMM2, X64_RAX);
        if (fog_q8) {
            x64_mov_ri32(b, X64_RDX, 256u);
            x64_sub_rr32(b, X64_RDX, X64_RAX);
            emit_splat16_lo(b, XMM3, X64_RDX);
            emit_pmullw(b, XMM0, XMM2);
            emit_movdqa(b, XMM1, XMM11);
            emit_pmullw(b, XMM1, XMM3);
            emit_paddw(b, XMM0, XMM1);
            emit_paddw(b, XMM0, XMM8);
            emit_psrlw_imm(b, XMM0, 8u);
        } else {
            emit_movdqa(b, XMM3, XMM9);
            emit_psubw(b, XMM3, XMM2); /* 255 - fog */
            emit_pmullw(b, XMM0, XMM2);
            emit_movdqa(b, XMM1, XMM11);
            emit_pmullw(b, XMM1, XMM3);
            emit_paddw(b, XMM0, XMM1);
            emit_div255_w(b, XMM0, XMM1);
        }
        if (need_alpha) {
            if (has_sse41) {
                emit_pblendw(b, XMM0, XMM4, 0x08u);
            } else {
                emit_pextrw(b, X64_RAX, XMM4, 3u);
                emit_pinsrw(b, XMM0, X64_RAX, 3u);
            }
        }
    }

    /* ---- STAGE 6: LATE-Z TEST OR DEFERRED EARLY-Z WRITE ---- */
    /* Placed strictly AFTER texture sampling and BEFORE destination color read
     * so texture-aliases-Z and color-aliases-Z match hardware order identically. */
    if (late_z) {
        x64_mov_rr32(b, X64_RDX, X64_R14);
        x64_shr_ri32(b, X64_RDX, 11u);
        x64_and_ri32(b, X64_RDX, 0xffffu); /* new_z in EDX */
        if (zmode != 0u) {
            emit_load16z(b, X64_RAX, X64_R9, 0);
            x64_rol16_8(b, X64_RAX); /* old_z in EAX */
            skip_patches[num_skips++] = emit_z_compare_fail(b, zmode, X64_RDX, X64_RAX, X64_RCX);
            if (zwrite) {
                x64_cmp_rr32(b, X64_RDX, X64_RAX);
                const size_t same_z = x64_jcc_rel32(b, X64_CC_E, 0);
                x64_rol16_8(b, X64_RDX);
                emit_store16(b, X64_R9, 0, X64_RDX);
                x64_or_ri32(b, X64_RBX, 2u); /* any_z_write = true */
                x64_patch_rel32(b, same_z, b->pos);
            }
        } else if (zwrite) {
            x64_rol16_8(b, X64_RDX);
            emit_store16(b, X64_R9, 0, X64_RDX);
            x64_or_ri32(b, X64_RBX, 2u);
        }
    } else if (early_z && zwrite) {
        x64_mov_rr32(b, X64_RDX, X64_R14);
        x64_shr_ri32(b, X64_RDX, 11u);
        x64_and_ri32(b, X64_RDX, 0xffffu);
        if (zmode != 0u) {
            x64_cmp_rm32(b, X64_RDX, X64_RBP, CTX_OFF(tmp_oldz));
            const size_t same_z = x64_jcc_rel32(b, X64_CC_E, 0);
            x64_rol16_8(b, X64_RDX);
            emit_store16(b, X64_R9, 0, X64_RDX);
            x64_or_ri32(b, X64_RBX, 2u);
            x64_patch_rel32(b, same_z, b->pos);
        } else {
            x64_rol16_8(b, X64_RDX);
            emit_store16(b, X64_R9, 0, X64_RDX);
            x64_or_ri32(b, X64_RBX, 2u);
        }
    }

    /* ---- STAGE 7: DESTINATION READ & BLENDING (RGB565) ---- */
    if (read_dst) {
        emit_load16z(b, X64_RSI, X64_R8, 0);
        x64_rol16_8(b, X64_RSI); /* old in ESI */
        x64_store32(b, X64_RBP, CTX_OFF(tmp_olddst), X64_RSI);
    }
    if (blend_mode != RDV_PJIT_BLEND_NONE && blend_mode != RDV_PJIT_BLEND_REPLACE_RD) {
        if (read_dst) {
            emit_splat16_lo(b, XMM1, X64_RSI);
            emit_unpack565_xmm(b, XMM1, dst_nopad);
            if (dst_bgr)
                emit_pshuflw(b, XMM1, XMM1, 0xC6u);
        } else {
            emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(const_dst16));
        }

        if (blend_mode == RDV_PJIT_BLEND_SRC_ALPHA) {
            emit_pshuflw(b, XMM2, XMM0, 0xFFu); /* SrcAlpha broadcast */
            emit_movdqa(b, XMM3, XMM9);
            emit_psubw(b, XMM3, XMM2);          /* 255 - SrcAlpha */
            emit_pmullw(b, XMM0, XMM2);
            emit_pmullw(b, XMM1, XMM3);
            emit_paddw(b, XMM0, XMM1);
            emit_div255_w(b, XMM0, XMM1);
        } else if (blend_mode == RDV_PJIT_BLEND_ADDITIVE ||
                   blend_mode == RDV_PJIT_BLEND_ADD_OPAQUE) {
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        } else if (blend_mode == RDV_PJIT_BLEND_MUL_DST) {
            emit_pmullw(b, XMM0, XMM1);
            emit_div255_w(b, XMM0, XMM1);
        } else if (blend_mode == RDV_PJIT_BLEND_PREMUL) {
            emit_pshuflw(b, XMM2, XMM0, 0xFFu);
            emit_movdqa(b, XMM3, XMM9);
            emit_psubw(b, XMM3, XMM2);
            emit_pmullw(b, XMM1, XMM3);
            emit_div255_w(b, XMM1, XMM2);
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        }
    }

    /* ---- STAGE 8: DST BGR SWAP, DITHER, PACK & STORE ---- */
    if (dst_bgr)
        emit_pshuflw(b, XMM0, XMM0, 0xC6u);

    if (dst_fmt == 4u) {
        if (dither_en) {
            x64_mov_rr32(b, X64_RAX, X64_RBX);
            x64_shr_ri32(b, X64_RAX, 8u);
            x64_and_ri32(b, X64_RAX, 3u);
            emit_movq_load_sib8_disp(b, XMM1, X64_RBP, X64_RAX, CTX_OFF(dither_vec));
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        }
        /* Pack XMM0 [B, G, R, A] -> 32-bit 0xAARRGGBB in EAX -> RGB565 */
        emit_packuswb(b, XMM0, XMM0);
        emit_movd_from_xmm(b, X64_RAX, XMM0);
        x64_mov_rr32(b, X64_RDX, X64_RAX);
        x64_shr_ri32(b, X64_RDX, 8u);
        x64_and_ri32(b, X64_RDX, 0xf800u);
        x64_mov_rr32(b, X64_RCX, X64_RAX);
        x64_shr_ri32(b, X64_RCX, 5u);
        x64_and_ri32(b, X64_RCX, 0x07e0u);
        x64_or_rr32(b, X64_RDX, X64_RCX);
        x64_shr_ri32(b, X64_RAX, 3u);
        x64_and_ri32(b, X64_RAX, 0x001fu);
        x64_or_rr32(b, X64_RAX, X64_RDX); /* packed RGB565 in EAX */

        if (read_dst) {
            x64_or_ri32(b, X64_RBX, 1u); /* any_hit = true */
            x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(tmp_olddst));
            const size_t same_dst = x64_jcc_rel32(b, X64_CC_E, 0);
            x64_rol16_8(b, X64_RAX);
            emit_store16(b, X64_R8, 0, X64_RAX);
            x64_or_ri32(b, X64_RBX, 4u); /* any_dst_write = true */
            x64_patch_rel32(b, same_dst, b->pos);
        } else {
            x64_rol16_8(b, X64_RAX);
            emit_store16(b, X64_R8, 0, X64_RAX);
            x64_or_ri32(b, X64_RBX, 5u); /* any_hit | any_dst_write */
        }
    } else {
        /* dst_fmt == 12 (ARGB8888 big-endian) */
        emit_packuswb(b, XMM0, XMM0);
        emit_movd_from_xmm(b, X64_RAX, XMM0);
        x64_bswap32(b, X64_RAX);
        x64_store32(b, X64_R8, 0, X64_RAX);
        x64_or_ri32(b, X64_RBX, 5u);
    }

    /* ====================================================================
     * NEXT PIXEL & LOOP BACK-EDGE
     * ==================================================================== */
    const size_t next_pixel = b->pos;
    for (unsigned i = 0u; i < num_skips; ++i)
        x64_patch_rel32(b, skip_patches[i], next_pixel);

    x64_add_ri64(b, X64_R8, dst_step);
    if (use_z)
        x64_add_ri64(b, X64_R9, z_step);
    if (use_z || z_scissor_en)
        emit_add_rm32(b, X64_R14, X64_RBP, CTX_OFF(dz));
    if (src_func != 0u) {
        emit_add_rm32(b, X64_R12, X64_RBP, CTX_OFF(du));
        emit_add_rm32(b, X64_R13, X64_RBP, CTX_OFF(dv));
        if (persp_mode == RDV_PJIT_PERSP_VARY_Q)
            emit_add_rm32(b, X64_R15, X64_RBP, CTX_OFF(dq));
    }
    if (iter_color)
        emit_paddd(b, XMM6, XMM7);
    if (fog_en && iter_f) {
        x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(cf));
        emit_add_rm32(b, X64_RAX, X64_RBP, CTX_OFF(dcf));
        x64_store32(b, X64_RBP, CTX_OFF(cf), X64_RAX);
    }
    if (dither_en) {
        if (x_neg)
            x64_sub_ri32(b, X64_RBX, 0x100u);
        else
            x64_add_ri32(b, X64_RBX, 0x100u);
    }

    emit_dec32(b, X64_R10);
    const size_t loop_back = x64_jcc_rel32(b, X64_CC_NE, 0);
    x64_patch_rel32(b, loop_back, loop_top);

    /* ---- EPILOGUE ---- */
    x64_and_ri32(b, X64_RBX, 7u);
    x64_store32(b, X64_RBP, CTX_OFF(dirty_flags), X64_RBX);
#ifdef _WIN32
    for (int i = 0; i < n_save_xmms; ++i)
        emit_movdqu_load(b, save_xmms[i], X64_RSP, i * 16);
    x64_add_ri64(b, X64_RSP, xmm_frame);
#endif
    x64_pop(b, X64_R15);
    x64_pop(b, X64_R14);
    x64_pop(b, X64_R13);
    x64_pop(b, X64_R12);
    x64_pop(b, X64_RDI);
    x64_pop(b, X64_RSI);
    x64_pop(b, X64_RBP);
    x64_pop(b, X64_RBX);
    x64_ret(b);

    return !b->overflow;
}

rdv_pixel_span_jit_fn rdv_pixel_jit_get(rdv_pixel_jit_key key) {
    if (!rdv_pixel_jit_is_enabled() || key.raw == 0u)
        return NULL;
    pjit_ensure_init();
    if (!g_pjit.code_buf)
        return NULL;

    /* Lock-free fast lookup */
    const uint32_t start = pjit_hash(key.raw);
    for (uint32_t probe = 0u; probe < 16u; ++probe) {
        const pjit_slot *slot = &g_pjit.slots[(start + probe) & (PJIT_CACHE_SLOTS - 1u)];
#if defined(__GNUC__) || defined(__clang__)
        const uintptr_t fn = __atomic_load_n(&slot->fn, __ATOMIC_ACQUIRE);
#else
        const uintptr_t fn = slot->fn;
#endif
        if (!fn)
            break;
        if (slot->key == key.raw)
            return (rdv_pixel_span_jit_fn)fn;
    }

    /* Slow path: compile under mutex */
#ifdef _WIN32
    EnterCriticalSection(&g_pjit.lock);
#else
    pthread_mutex_lock(&g_pjit.lock);
#endif

    rdv_pixel_span_jit_fn result = NULL;
    pjit_slot *empty_slot = NULL;
    for (uint32_t probe = 0u; probe < 16u; ++probe) {
        pjit_slot *slot = &g_pjit.slots[(start + probe) & (PJIT_CACHE_SLOTS - 1u)];
        if (slot->fn == 0u) {
            empty_slot = slot;
            break;
        }
        if (slot->key == key.raw) {
            result = (rdv_pixel_span_jit_fn)slot->fn;
            break;
        }
    }

    if (!result && empty_slot) {
        const size_t aligned = (g_pjit.code_pos + 15u) & ~(size_t)15u;
        if (aligned + PJIT_MAX_KERNEL <= g_pjit.code_cap) {
            x64_buf buf;
            buf.base = g_pjit.code_buf + aligned;
            buf.pos = 0u;
            buf.cap = PJIT_MAX_KERNEL;
            buf.overflow = false;
            if (compile_pixel_kernel(&buf, key, g_pjit.has_sse41) && buf.pos > 0u) {
#ifdef _WIN32
                FlushInstructionCache(GetCurrentProcess(), buf.base, buf.pos);
#else
                __builtin___clear_cache((char *)buf.base, (char *)buf.base + buf.pos);
#endif
                g_pjit.code_pos = aligned + buf.pos;
                g_pjit.kernels_compiled++;
                empty_slot->key = key.raw;
                const uintptr_t fn_ptr = (uintptr_t)buf.base;
#if defined(__GNUC__) || defined(__clang__)
                __atomic_store_n(&empty_slot->fn, fn_ptr, __ATOMIC_RELEASE);
#else
                empty_slot->fn = fn_ptr;
#endif
                result = (rdv_pixel_span_jit_fn)fn_ptr;
            }
        }
    }

#ifdef _WIN32
    LeaveCriticalSection(&g_pjit.lock);
#else
    pthread_mutex_unlock(&g_pjit.lock);
#endif
    return result;
}

void rdv_pixel_jit_get_stats(rdv_pixel_jit_stats *out) {
    if (!out)
        return;
    pjit_ensure_init();
    out->kernels_compiled = g_pjit.kernels_compiled;
    out->cache_bytes_used = g_pjit.code_pos;
    out->available = g_pjit.code_buf != NULL;
    out->has_ssse3 = g_pjit.has_ssse3;
    out->has_sse41 = g_pjit.has_sse41;
}

#endif /* RDV_PJIT_X64 */
