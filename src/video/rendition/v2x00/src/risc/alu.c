/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-002: arithmetic operations, V2200 spec §2.3 pp8-9.
 * Selected vector pairs use this ALU twice; vector timing is uncalibrated.
 */
#include "alu_internal.h"
#include <stdint.h>
static uint32_t asr32(uint32_t v, unsigned bits) {
    bits &= 31u;
    if (!bits)
        return v;
    return (v >> bits) | ((v & 0x80000000u) ? (~0u << (32u - bits)) : 0u);
}
uint32_t rdv_alu_eval(uint8_t op, uint32_t a, uint32_t b) {
    unsigned base = op;
    uint64_t product;
    int64_t signed_product;
    unsigned shift;
    if (op <= 0x0eu)
        base = op + 0x10u;
    if (op >= 0x40u && op <= 0x4du) {
        switch (op) {
        case 0x40:
            return a + (b << 16);
        case 0x41:
            return a - (b << 16);
        case 0x43:
            return (b << 16) - a;
        case 0x44:
            return (a >> (b & 31u)) | (a << ((32u - (b & 31u)) & 31u));
        case 0x45:
            return a << (b & 31u);
        case 0x46:
            return asr32(a, b);
        case 0x47:
            return a >> (b & 31u);
        case 0x48:
            return (uint32_t)((int32_t)a < (int32_t)b);
        case 0x49:
            return (uint32_t)(a < b);
        case 0x4a:
            return (uint32_t)(a == b);
        case 0x4b:
            return a + (b << 8);
        case 0x4c:
            return ((int32_t)a < (int32_t)b) ? a : b;
        case 0x4d:
            return ((int32_t)a > (int32_t)b) ? a : b;
        default:
            return 0;
        }
    }
    if (base >= 0x18u && base <= 0x1du) {
        signed_product = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
        product = (uint64_t)signed_product;
        shift = base == 0x18u   ? 0u
                : base == 0x19u ? 8u
                : base == 0x1au ? 16u
                : base == 0x1bu ? 24u
                : base == 0x1cu ? 32u
                                : 31u;
        return (uint32_t)(product >> shift);
    }
    switch (base) {
    case 0x10:
        return a + b;
    case 0x11:
        return a - b;
    case 0x12:
        return a & ~b;
    case 0x13:
        return b - a;
    case 0x14:
        return a & b;
    case 0x15:
        return a | b;
    case 0x16:
        return ~(a | b);
    case 0x17:
        return a ^ b;
    case 0x54:
        return (a >> (b & 31u)) | (a << ((32u - (b & 31u)) & 31u));
    case 0x55:
        return a << (b & 31u);
    case 0x56:
        return asr32(a, b);
    case 0x57:
        return a >> (b & 31u);
    case 0x58:
        return (uint32_t)((int32_t)a < (int32_t)b);
    case 0x59:
        return (uint32_t)(a < b);
    case 0x5a:
        return (uint32_t)(a == b);
    case 0x5c:
        return (int32_t)a < (int32_t)b ? a : b;
    case 0x5d:
        return (int32_t)a > (int32_t)b ? a : b;
    case 0x5e:
        return (a + b) & 0xffff0000u;
    default:
        return 0;
    }
}
