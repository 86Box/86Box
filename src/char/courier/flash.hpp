/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the V.92 model's flash.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The V.92 board's memory: one 1 MB flash, which also holds the settings, and
// 256 KB of RAM, where the 80C186EB's chip selects put them. The other boards'
// flash is in boot_block_flash.hpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace courier_board {

class Flash {
public:
    static constexpr uint32_t SIZE = 0x100000, SETTINGS = 0xf8000;
    std::vector<uint8_t> data = std::vector<uint8_t>(SIZE, 0xff);
    uint16_t maker = 0, device = 0;
    uint64_t changes = 0; // but for the settings

    void reset() { step_ = 0; identify_ = false; }
    bool identify() const { return identify_; }
    uint16_t identity(uint32_t a) const { return (a & 0x1fe) == 0 ? maker : (a & 0x1fe) == 2 ? device : 0; }
    // The command set of AMD's parts, which both makers' have. Commands go to
    // word addresses 555 and 2AA. Programming and erasing take no time here.
    // Returns whether what is read there may have changed.
    bool write(uint32_t a, uint16_t v) {
        const uint32_t at = a >> 1 & 0x7ff;
        const uint8_t c = uint8_t(v);
        if (step_ == PROGRAM) {
            a &= SIZE - 2;
            data[a] &= uint8_t(v);
            data[a + 1] &= uint8_t(v >> 8);
            changes += !setting(a);
            step_ = 0;
            return true;
        }
        if (c == 0xf0 && step_ != ERASE + 2) { const bool was = identify_; reset(); return was; }
        switch (step_) {
        case 0: case ERASE: step_ = at == 0x555 && c == 0xaa ? step_ + 1 : 0; break;
        case 1: case ERASE + 1: step_ = at == 0x2aa && c == 0x55 ? step_ + 1 : 0; break;
        case 2:
            step_ = 0;
            if (at != 0x555) break;
            if (c == 0x90) { identify_ = true; return true; }
            if (c == 0xa0) step_ = PROGRAM;
            if (c == 0x80) step_ = ERASE;
            break;
        case ERASE + 2:
            step_ = 0;
            if (c == 0x30) { erase(a & (SIZE - 1)); return true; }
            break;
        }
        return false;
    }

private:
    enum { PROGRAM = 10, ERASE = 20 };
    int step_ = 0;
    bool identify_ = false;
    // Sectors of 64 KB, but for the last: 32, 8, 8 and 16.
    static bool setting(uint32_t a) { return a >= SETTINGS && a < SETTINGS + 0x4000; }
    void erase(uint32_t a) {
        uint32_t first = a & 0xf0000, size = 0x10000;
        if (a >= 0xfc000) { first = 0xfc000; size = 0x4000; }
        else if (a >= 0xf8000) { first = a & 0xfe000; size = 0x2000; }
        else if (a >= 0xf0000) size = 0x8000;
        std::fill_n(data.begin() + first, size, uint8_t(0xff));
        changes += !setting(first);
    }
};

} // namespace courier_board
