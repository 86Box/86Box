/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the Megahertz cards' flash.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The Megahertz cards' flash: the XJ5560's is an Am29F400B-B, 512 KB with the
// small blocks at the bottom, and the XJ1560's an Am29F200B-T, 256 KB with them
// at the top. The firmware also knows Intel's 28F400BX and others, but only a
// chip that wants AMD's unlocking writes can be on every card: TC204 copies its
// code to RAM with the wrong end address (0:805d) and runs on into the flash,
// where Intel's part would take what it writes for commands.
#pragma once
#include <algorithm>
#include <cstdint>

namespace courier_board {

class AmdFlash {
public:
    struct Part {
        uint32_t size;
        uint16_t device;
        uint32_t small, blocks[5]; // where the small blocks are; the others have 64 KB
    };
    static constexpr Part F400_BOTTOM{0x80000, 0x22ab, 0, {0, 0x4000, 0x6000, 0x8000, 0x10000}};
    static constexpr Part F200_TOP{0x40000, 0x2251, 0x30000, {0x30000, 0x38000, 0x3a000, 0x3c000, 0x40000}};
    uint64_t changes = 0;

    AmdFlash(const Part &part, uint8_t *data) : part_(part), data_(data) {}
    void reset() { state_ = READ; identity_ = false; }
    // Whether reads give the memory, and what they give when they do not.
    bool array() const { return !identity_; }
    uint16_t read(uint32_t word) const { return word & 0xff ? word & 1 ? part_.device : 0 : 0x0001; }

    // Programming and erasing take no time here.
    void write(uint32_t word, uint16_t v) {
        const uint32_t a = word % (part_.size / 2) * 2;
        const unsigned low = word & 0x7ff; // the address lines that the chip compares
        const uint8_t c = uint8_t(v);
        const State was = state_;
        state_ = READ;
        switch (was) {
        case PROGRAM:
            data_[a] &= uint8_t(v);
            data_[a + 1] &= uint8_t(v >> 8);
            ++changes;
            return;
        case UNLOCKING: if (low == 0x2aa && c == 0x55) state_ = UNLOCKED; break;
        case ERASE_UNLOCKING: if (low == 0x2aa && c == 0x55) state_ = ERASE_UNLOCKED; break;
        case UNLOCKED:
            if (low != 0x555) break;
            if (c == 0x90) identity_ = true;
            else if (c == 0xa0) state_ = PROGRAM;
            else if (c == 0x80) state_ = ERASE;
            break;
        case ERASE: if (low == 0x555 && c == 0xaa) state_ = ERASE_UNLOCKING; break;
        case ERASE_UNLOCKED:
            if (c == 0x30) erase(a);
            else if (low == 0x555 && c == 0x10) { std::fill(data_, data_ + part_.size, uint8_t(0xff)); ++changes; }
            break;
        case READ: if (low == 0x555 && c == 0xaa) state_ = UNLOCKING; break;
        }
        if (c == 0xf0) reset();
    }

private:
    enum State { READ, UNLOCKING, UNLOCKED, PROGRAM, ERASE, ERASE_UNLOCKING, ERASE_UNLOCKED } state_ = READ;
    bool identity_ = false;
    const Part &part_;
    uint8_t *data_;
    void erase(uint32_t a) {
        uint32_t from = a & ~0xffffu, to = from + 0x10000;
        if (from == part_.small) {
            const uint32_t *next = std::upper_bound(part_.blocks, part_.blocks + 5, a);
            from = next[-1];
            to = *next;
        }
        std::fill(data_ + from, data_ + to, uint8_t(0xff));
        ++changes;
    }
};

} // namespace courier_board
