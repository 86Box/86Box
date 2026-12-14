/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-049 RDV-EVID-012: Spec §5 p38. Big endian RISC byte ordering §2 p5.
 * Unmapped/unsupported accesses fail explicitly; no fabricated ROM aliases.
 * RDV-EVID-050: see Stage 2B source claim ledger.
 */
#include "rdv2x/memory.h"
#include <string.h>

static inline uint32_t load_be32(const uint8_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    uint32_t w;
    memcpy(&w, p, sizeof(w));
    return __builtin_bswap32(w);
#else
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) | ((uint32_t)p[2] << 8u) | p[3];
#endif
}
static inline uint32_t map_peripheral_alias(const rdv_memory *m, uint32_t address) {
    const uint32_t offset = address - m->mmio_alias_base;
    return m->mmio_alias_base && offset <= 0xffcu ? 0xffe00000u + offset : address;
}
static inline uint32_t load_be16(const uint8_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    uint16_t w;
    memcpy(&w, p, sizeof(w));
    return (uint32_t)__builtin_bswap16(w);
#else
    return ((uint32_t)p[0] << 8u) | p[1];
#endif
}
static inline void store_be32(uint8_t *p, uint32_t value) {
#if defined(__GNUC__) || defined(__clang__)
    uint32_t w = __builtin_bswap32(value);
    memcpy(p, &w, sizeof(w));
#else
    p[0] = (uint8_t)(value >> 24u);
    p[1] = (uint8_t)(value >> 16u);
    p[2] = (uint8_t)(value >> 8u);
    p[3] = (uint8_t)value;
#endif
}
static inline void store_be16(uint8_t *p, uint32_t value) {
#if defined(__GNUC__) || defined(__clang__)
    uint16_t w = __builtin_bswap16((uint16_t)value);
    memcpy(p, &w, sizeof(w));
#else
    p[0] = (uint8_t)(value >> 8u);
    p[1] = (uint8_t)value;
#endif
}
static inline rdv_result mapped(rdv_memory *m, uint32_t address, unsigned size, const uint8_t **ptr,
                                int is_write) {
    if (size != 1 && size != 2 && size != 4)
        return RDV_ERR_CONFIG;
    if ((address & (size - 1u)) != 0)
        return RDV_ERR_ALIGNMENT;
    if (address <= 0x00ffffffu && size <= RDV_LOCAL_MAX - address && m->local) {
        if ((size_t)address + size <= m->local_bytes) {
            *ptr = m->local + address;
            return RDV_OK;
        }
        if (m->wrap_local && m->local_bytes && (m->local_bytes & (m->local_bytes - 1u)) == 0u) {
            size_t wrapped = (size_t)address & (m->local_bytes - 1u);
            if (wrapped + size <= m->local_bytes) {
                *ptr = m->local + wrapped;
                return RDV_OK;
            }
        }
    }
    if (!is_write && m->creative_flash && rdv_creative_flash_contains(address, size)) {
        *ptr = m->creative_flash + (address - RDV_CREATIVE_FLASH_BASE);
        return RDV_OK;
    }
    if (address >= 0xfffe0000u && size <= UINT32_MAX - address + 1u && !is_write && m->rom &&
        m->rom_bytes == RDV_ROM_BYTES) {
        *ptr = m->rom + (address - 0xfffe0000u);
        return RDV_OK;
    }
    return RDV_ERR_MEMORY;
}
static rdv_result read_impl(rdv_memory *m, uint32_t address, unsigned size, uint32_t *out,
                            bool instruction) {
    const uint8_t *p;
    rdv_result rc;
    uint32_t v;
    if (!m || !out)
        return RDV_ERR_CONFIG;
    address = map_peripheral_alias(m, address);
    if (address >= 0xffe00000u && address <= 0xffe00ffcu) {
        if (!m->mmio_read)
            return RDV_ERR_UNIMPLEMENTED;
        return m->mmio_read(m->mmio_user, address, size, out);
    }
    rc = mapped(m, address, size, &p, 0);
    if (rc != RDV_OK) {
        if (rc == RDV_ERR_MEMORY && m->permissive_unpopulated && address <= 0x00ffffffu &&
            size <= RDV_LOCAL_MAX - address && m->local) {
            *out = 0u;
            return RDV_OK;
        }
        return rc;
    }
    if (address <= 0x00ffffffu && m->read_observer) {
        bool handled = false;
        rc = m->read_observer(m->read_observer_user, (uint32_t)(p - m->local),
                              size, instruction, out, &handled);
        if (rc != RDV_OK)
            return rc;
        if (handled)
            return RDV_OK;
    }
    if (size == 4u)
        v = load_be32(p);
    else if (size == 2u)
        v = load_be16(p);
    else
        v = p[0];
    *out = v;
    return RDV_OK;
}
rdv_result rdv_memory_read(rdv_memory *m, uint32_t address, unsigned size, uint32_t *out) {
    return read_impl(m, address, size, out, false);
}
rdv_result rdv_memory_read_local(rdv_memory *m, uint32_t address, unsigned size, uint32_t *out) {
    const uint8_t *p;
    rdv_result rc;
    if (!m || !out)
        return RDV_ERR_CONFIG;
    if (address >= RDV_LOCAL_MAX)
        return RDV_ERR_MEMORY;
    rc = mapped(m, address, size, &p, 0);
    if (rc != RDV_OK) {
        if (rc == RDV_ERR_MEMORY && m->permissive_unpopulated && address <= 0x00ffffffu &&
            size <= RDV_LOCAL_MAX - address && m->local) {
            *out = 0u;
            return RDV_OK;
        }
        return rc;
    }
    if (size == 4u)
        *out = load_be32(p);
    else if (size == 2u)
        *out = load_be16(p);
    else
        *out = p[0];
    return RDV_OK;
}
rdv_result rdv_memory_fetch(rdv_memory *m, uint32_t address, uint32_t *out) {
    if (m && out && address <= 0x00fffffcu && (address & 3u) == 0u && m->local &&
        (size_t)address + 4u <= m->local_bytes) {
        if (m->read_observer) {
            bool handled = false;
            rdv_result rc =
                m->read_observer(m->read_observer_user, address, 4u, true, out, &handled);
            if (rc != RDV_OK)
                return rc;
            if (handled)
                return RDV_OK;
        }
        *out = load_be32(m->local + address);
        return RDV_OK;
    }
    return read_impl(m, address, 4u, out, true);
}
rdv_result rdv_memory_write(rdv_memory *m, uint32_t address, unsigned size, uint32_t value) {
    const uint8_t *cp;
    uint8_t *p;
    rdv_result rc;
    if (!m)
        return RDV_ERR_CONFIG;
    address = map_peripheral_alias(m, address);
    if (address >= 0xffe00000u && address <= 0xffe00ffcu) {
        if (!m->mmio_write)
            return RDV_ERR_UNIMPLEMENTED;
        return m->mmio_write(m->mmio_user, address, size, value);
    }
    rc = mapped(m, address, size, &cp, 1);
    if (rc != RDV_OK) {
        if (rc == RDV_ERR_MEMORY && m->permissive_unpopulated && address <= 0x00ffffffu &&
            size <= RDV_LOCAL_MAX - address && m->local)
            return RDV_OK;
        return rc;
    }
    p = (uint8_t *)cp;
    if (size == 4u)
        store_be32(p, value);
    else if (size == 2u)
        store_be16(p, value);
    else
        p[0] = (uint8_t)value;
    const uint32_t offset = (uint32_t)(p - m->local);
    if (rdv_memory_write_observed(m, offset, size))
        m->write_observer(m->write_observer_user, offset, size);
    if (m->write_watch)
        m->write_watch(m->write_watch_user, address, size);
    return RDV_OK;
}
