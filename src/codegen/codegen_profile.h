#ifndef _CODEGEN_PROFILE_H_
#define _CODEGEN_PROFILE_H_

#include <stdint.h>

#ifdef CODEGEN_PROFILE

typedef struct codegen_profile_t {
    /* Compilation counters */
    uint64_t blocks_compiled;
    uint64_t guest_insns_compiled;
    uint64_t host_bytes_emitted;
    uint64_t chunk_chains;

    /* Dynamic execution counters */
    uint64_t blocks_executed;
    uint64_t guest_insns_executed;

    /* Host GPR allocator counters (compile-time) */
    uint64_t gpr_hits;
    uint64_t gpr_reloads;
    uint64_t gpr_spills;
    uint64_t gpr_flushes;

    /* Host XMM/FP allocator counters (compile-time) */
    uint64_t xmm_hits;
    uint64_t xmm_reloads;
    uint64_t xmm_spills;
    uint64_t xmm_flushes;
    uint64_t xmm_evictions;

    /* Block-linking runtime counters (codegen_link_rout) */
    uint64_t link_entries;
    uint64_t link_swaps;
    uint64_t link_misses;
} codegen_profile_t;

extern codegen_profile_t codegen_profile;
extern uint64_t          codegen_profile_chunk_bytes;
extern uint64_t          codegen_profile_chunk_chains;

extern void codegen_profile_reset(void);
extern void codegen_profile_dump_csv_header(void);
extern void codegen_profile_dump(const char *label);

#endif /* CODEGEN_PROFILE */

#endif /* _CODEGEN_PROFILE_H_ */
