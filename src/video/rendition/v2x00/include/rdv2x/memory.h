/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-049 RDV-EVID-012: V2200 spec §5, pp38-39 (address map).
 * The ROM must be supplied. NEVER generate guessed RISC boot code.
 */
#ifndef RDV2X_MEMORY_H
#define RDV2X_MEMORY_H
#include "types.h"
typedef struct rdv_memory {
    uint8_t *local;
    size_t local_bytes;
    const uint8_t *rom;
    size_t rom_bytes;
    const uint8_t *creative_flash; /* Optional CT6240 board flash, exactly 128 KiB. */
    /* RDV-EVID-051: read observer may satisfy a *local* memory request from
     * validated cache payload. Missing/disabled caches always fall through
     * to backing memory. Instruction and data traffic stay distinct. */
    void *read_observer_user;
    rdv_result (*read_observer)(void *, uint32_t, unsigned, bool, uint32_t *, bool *);
    /* Local read/write observers use physical VRAM offsets. The hardware
     * write watch below still receives the original RISC address. */
    void *write_observer_user;
    void (*write_observer)(void *, uint32_t, unsigned);
    /* Optional live [min, max) byte range that write_observer cares about.
     * When non-NULL, VRAM writes completely outside [*min, *max) skip the
     * observer callback with zero overhead (used for SMC-only JIT tracking). */
    const uint32_t *observer_min_addr;
    const uint32_t *observer_max_addr;
    /* Optional secondary observer for hardware write watchpoints (WriteIntr0/1). */
    void *write_watch_user;
    void (*write_watch)(void *, uint32_t, unsigned);
    void *mmio_user;
    rdv_result (*mmio_read)(void *, uint32_t, unsigned, uint32_t *);
    rdv_result (*mmio_write)(void *, uint32_t, unsigned, uint32_t);
    uint32_t mmio_alias_base; /* Optional second address for the peripheral window. */
    /* Optional power-of-two local VRAM address wrap for live hardware boards. */
    bool wrap_local;
    /* On live hardware, unpopulated local DRAM (>= local_bytes, < RDV_LOCAL_MAX)
     * reads 0 and drops writes instead of wrapping onto low VRAM or faulting. */
    bool permissive_unpopulated;
} rdv_memory;
#define RDV_CREATIVE_FLASH_BASE UINT32_C(0xfff00000)
#define RDV_CREATIVE_FLASH_BYTES RDV_ROM_BYTES

static inline bool rdv_creative_flash_contains(uint32_t address, unsigned bytes) {
    const uint32_t offset = address - RDV_CREATIVE_FLASH_BASE;
    return bytes && bytes <= RDV_CREATIVE_FLASH_BYTES && offset <= RDV_CREATIVE_FLASH_BYTES - bytes;
}

rdv_result rdv_memory_read(rdv_memory *m, uint32_t address, unsigned size, uint32_t *out);
/* GPU masters read authoritative canonical VRAM, independently of RISC
 * I/D-cache payloads and outstanding CPU-cache miss deadlines. */
rdv_result rdv_memory_read_local(rdv_memory *m, uint32_t address, unsigned size, uint32_t *out);
rdv_result rdv_memory_fetch(rdv_memory *m, uint32_t address, uint32_t *out);
rdv_result rdv_memory_write(rdv_memory *m, uint32_t address, unsigned size, uint32_t value);

static inline bool rdv_memory_write_observed(const rdv_memory *m, uint32_t address,
                                             uint32_t bytes) {
    if (!m->write_observer)
        return false;
    if (!m->observer_min_addr)
        return true;
    const uint32_t lo = *m->observer_min_addr;
    const uint32_t hi = *m->observer_max_addr;
    return lo < hi && address < hi && (uint64_t)address + bytes > (uint64_t)lo;
}
#endif
