// SPDX-License-Identifier: MIT
#pragma once

#include <cassert>
#include <cstdint>
#include <optional>

namespace marty::intel {

// The EU drives F from the microcode word. The group decoder can also
// set, clear or complement a flag while the previous word is retiring.
struct FlagsWriteback {
    std::optional<uint16_t> eu;
    uint8_t logicOpcode = 0;

    uint16_t& euInput(uint16_t flags) {
        if (!eu) {
            eu = flags;
        }
        return *eu;
    }

    void clockEU(uint16_t& flags) {
        if (eu) {
            flags = *eu;
            eu.reset();
        }
    }

    bool clock(uint16_t& flags, bool cliDecoded) {
        clockEU(flags);
        // First clock sees the previous instruction's F. Group Decode ROM
        // column 34 gates INTR immediately when CLI is decoded.
        const bool irqEnabled = (flags & 0x200) && !cliDecoded;
        switch (logicOpcode) {
            case 0:    break;
            case 0xf5: flags ^= 1; break;     // CMC
            case 0xf8: flags &= ~1; break;    // CLC
            case 0xf9: flags |= 1; break;     // STC
            case 0xfa: flags &= ~0x200; break; // CLI
            case 0xfb: flags |= 0x200; break;  // STI
            case 0xfc: flags &= ~0x400; break; // CLD
            case 0xfd: flags |= 0x400; break;  // STD
            default: assert(false && "invalid flag control opcode"); break;
        }
        logicOpcode = 0;
        return irqEnabled;
    }
};

} // namespace marty::intel
