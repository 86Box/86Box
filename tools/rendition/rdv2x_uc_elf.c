/* SPDX-License-Identifier: GPL-2.0-or-later
 * Strict loader for V2200 ELF32 BE microcode samples; evidence tool only.
 */
#include "rdv2x_uc_elf.h"
#include <string.h>

#define ELF_HEADER_BYTES 52u
#define ELF32_PROGRAM_HEADER_BYTES 32u
#define ELF_ET_EXEC 2u
#define ELF_PT_LOAD 1u
#define ELF_PF_X 1u

typedef struct parsed_segment {
    uint32_t offset;
    uint32_t vaddr;
    uint32_t paddr;
    uint32_t file_bytes;
    uint32_t memory_bytes;
    uint32_t flags;
    uint32_t align;
} parsed_segment;

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8u) | (uint16_t)p[1]);
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
           ((uint32_t)p[2] << 8u) | (uint32_t)p[3];
}

static bool is_power_of_two(uint32_t value) {
    return value != 0u && (value & (value - 1u)) == 0u;
}

static uint32_t rotr32(uint32_t value, unsigned shift) {
    return (value >> shift) | (value << (32u - shift));
}

static void sha256_block(uint32_t state[8], const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,
        0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,
        0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,
        0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,
        0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,
        0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,
        0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,
        0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,
        0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t w[64];
    uint32_t a,b,c,d,e,f,g,h;
    unsigned i;
    for (i = 0u; i < 16u; ++i) w[i] = be32(block + (size_t)i * 4u);
    for (i = 16u; i < 64u; ++i) {
        uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^
                      (w[i - 15u] >> 3u);
        uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^
                      (w[i - 2u] >> 10u);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    a=state[0]; b=state[1]; c=state[2]; d=state[3];
    e=state[4]; f=state[5]; g=state[6]; h=state[7];
    for (i = 0u; i < 64u; ++i) {
        uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + k[i] + w[i];
        uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

rdv_result rdv_uc_sha256_hex(const uint8_t *data, size_t size, char hex[65]) {
    static const char digits[] = "0123456789abcdef";
    uint32_t state[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
                         0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    uint8_t tail[128];
    size_t full, remain, pad_bytes, i;
    uint64_t bit_length;
    if (!data || !hex || size > (size_t)(UINT64_MAX / 8u)) return RDV_ERR_CONFIG;
    full = size / 64u;
    remain = size % 64u;
    for (i = 0u; i < full; ++i) sha256_block(state, data + i * 64u);
    memset(tail, 0, sizeof(tail));
    if (remain != 0u) memcpy(tail, data + full * 64u, remain);
    tail[remain] = 0x80u;
    pad_bytes = remain < 56u ? 64u : 128u;
    bit_length = (uint64_t)size * 8u;
    for (i = 0u; i < 8u; ++i)
        tail[pad_bytes - 1u - i] = (uint8_t)(bit_length >> (i * 8u));
    sha256_block(state, tail);
    if (pad_bytes == 128u) sha256_block(state, tail + 64u);
    for (i = 0u; i < 8u; ++i) {
        unsigned j;
        for (j = 0u; j < 4u; ++j) {
            uint8_t byte = (uint8_t)(state[i] >> (24u - j * 8u));
            size_t position = i * 8u + j * 2u;
            hex[position] = digits[byte >> 4u];
            hex[position + 1u] = digits[byte & 15u];
        }
    }
    hex[64] = '\0';
    return RDV_OK;
}

rdv_result rdv_uc_elf32_be_load(const uint8_t *image, size_t image_bytes,
                                uint8_t *local_memory, size_t local_bytes,
                                rdv_uc_image_info *info) {
    rdv_uc_image_info parsed_info;
    parsed_segment segments[RDV_UC_MAX_LOAD_SEGMENTS];
    uint16_t phnum, phentsize;
    uint32_t phoff, entry, flags;
    size_t segment_count = 0u;
    size_t loaded = 0u, zeroed = 0u;
    size_t i, j;
    bool entry_executable = false;
    rdv_result rc;
    if (!image || !local_memory || !info) return RDV_ERR_CONFIG;
    if (image_bytes < ELF_HEADER_BYTES) return RDV_ERR_CONFIG;
    if (image[0] != 0x7fu || image[1] != 'E' || image[2] != 'L' || image[3] != 'F' ||
        image[4] != 1u || image[5] != 2u || image[6] != 1u)
        return RDV_ERR_CONFIG;
    if (be16(image + 16u) != ELF_ET_EXEC ||
        be16(image + 18u) != RDV_UC_ELF_MACHINE || be32(image + 20u) != 1u ||
        be16(image + 40u) != ELF_HEADER_BYTES)
        return RDV_ERR_CONFIG;

    entry = be32(image + 24u);
    phoff = be32(image + 28u);
    flags = be32(image + 36u);
    phentsize = be16(image + 42u);
    phnum = be16(image + 44u);
    if (phentsize != ELF32_PROGRAM_HEADER_BYTES || phnum == 0u ||
        (uint64_t)phoff + (uint64_t)phnum * phentsize > image_bytes)
        return RDV_ERR_CONFIG;

    for (i = 0u; i < phnum; ++i) {
        const uint8_t *ph = image + (size_t)phoff + i * phentsize;
        parsed_segment s;
        uint64_t memory_end, file_end;
        if (be32(ph) != ELF_PT_LOAD) continue;
        if (segment_count >= RDV_UC_MAX_LOAD_SEGMENTS) return RDV_ERR_CONFIG;
        s.offset = be32(ph + 4u);
        s.vaddr = be32(ph + 8u);
        s.paddr = be32(ph + 12u);
        s.file_bytes = be32(ph + 16u);
        s.memory_bytes = be32(ph + 20u);
        s.flags = be32(ph + 24u);
        s.align = be32(ph + 28u);
        if (s.file_bytes > s.memory_bytes || s.paddr != s.vaddr)
            return RDV_ERR_CONFIG;
        file_end = (uint64_t)s.offset + s.file_bytes;
        memory_end = (uint64_t)s.vaddr + s.memory_bytes;
        if (file_end > image_bytes) return RDV_ERR_CONFIG;
        if (memory_end > local_bytes) return RDV_ERR_MEMORY;
        if (s.align > 1u && (!is_power_of_two(s.align) ||
                             ((s.offset ^ s.vaddr) & (s.align - 1u)) != 0u))
            return RDV_ERR_CONFIG;
        for (j = 0u; j < segment_count; ++j) {
            uint64_t prev_start = segments[j].vaddr;
            uint64_t prev_end = prev_start + segments[j].memory_bytes;
            if ((uint64_t)s.vaddr < prev_end && prev_start < memory_end)
                return RDV_ERR_CONFIG;
        }
        if ((s.flags & ELF_PF_X) != 0u && entry >= s.vaddr &&
            (uint64_t)entry < (uint64_t)s.vaddr + s.file_bytes)
            entry_executable = true;
        segments[segment_count++] = s;
    }
    if (segment_count == 0u || (entry & 3u) != 0u || !entry_executable)
        return RDV_ERR_CONFIG;

    memset(&parsed_info, 0, sizeof(parsed_info));
    parsed_info.type = be16(image + 16u);
    parsed_info.machine = be16(image + 18u);
    parsed_info.program_header_count = phnum;
    parsed_info.load_segment_count = (uint16_t)segment_count;
    parsed_info.entry = entry;
    parsed_info.flags = flags;
    rc = rdv_uc_sha256_hex(image, image_bytes, parsed_info.sha256);
    if (rc != RDV_OK) return rc;

    /* All ranges are checked before changing memory, so a malformed ELF
     * cannot leave a partially loaded image behind. */
    for (i = 0u; i < segment_count; ++i) {
        const parsed_segment *s = &segments[i];
        if (s->file_bytes != 0u)
            memcpy(local_memory + s->vaddr, image + s->offset, s->file_bytes);
        if (s->memory_bytes > s->file_bytes)
            memset(local_memory + s->vaddr + s->file_bytes, 0,
                   s->memory_bytes - s->file_bytes);
        parsed_info.segments[i].address = s->vaddr;
        parsed_info.segments[i].file_bytes = s->file_bytes;
        parsed_info.segments[i].memory_bytes = s->memory_bytes;
        parsed_info.segments[i].flags = s->flags;
        loaded += s->file_bytes;
        zeroed += (size_t)(s->memory_bytes - s->file_bytes);
    }
    parsed_info.file_bytes_loaded = loaded;
    parsed_info.bss_bytes_zeroed = zeroed;
    *info = parsed_info;
    return RDV_OK;
}
