/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the 20 and 25 MHz models' flash.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The 20 and 25 MHz boards' flash: Intel's 28F400BX-T, 512 KB. The firmware
// copies its loader to RAM to rewrite it: CourierEmu, docs/sdl-boot-block.md.
#pragma once
#include <algorithm>
#include <cstdint>

namespace courier_board {

class BootBlockFlash {
public:
    static constexpr uint32_t SIZE = 0x80000;
    uint64_t changes = 0;

    explicit BootBlockFlash(uint8_t *data) : data_(data) {}
    void reset() { mode_ = ARRAY; next_ = NOTHING; status_ = READY; }
    // Whether reads give the memory, and what they give when they do not.
    bool array() const { return mode_ == ARRAY; }
    uint8_t read(uint32_t a) const {
        if (mode_ == STATUS) return a & 1 ? 0 : status_;
        static constexpr uint8_t identity[] = {0x89, 0x00, 0x70, 0x44};
        return identity[a % sizeof identity]; // the firmware reads it at the top
    }
    // `mask` is ff00 or 00ff for one byte. `power` is the programming voltage.
    // Programming and erasing take no time here.
    void write(uint32_t a, uint16_t v, uint16_t mask, bool power) {
        a &= SIZE - 2;
        const int doing = next_;
        next_ = NOTHING;
        if (doing == PROGRAM) {
            if (power) {
                v |= uint16_t(~mask);
                data_[a] &= uint8_t(v);
                data_[a + 1] &= uint8_t(v >> 8);
                ++changes;
            } else status_ |= PROGRAM_FAILED | NO_POWER;
            return;
        }
        const uint8_t c = uint8_t(v);
        if (doing == ERASE) {
            if (c != 0xd0) status_ |= ERASE_FAILED | PROGRAM_FAILED;
            else if (!power) status_ |= ERASE_FAILED | NO_POWER;
            else erase(a);
            return;
        }
        switch (c) {
        case 0xff: mode_ = ARRAY; break;
        case 0x90: mode_ = IDENTITY; break;
        case 0x70: mode_ = STATUS; break;
        case 0x50: status_ = READY; break;
        case 0x20: mode_ = STATUS; next_ = ERASE; break;
        case 0x10: case 0x40: mode_ = STATUS; next_ = PROGRAM; break;
        }
    }

private:
    enum { ARRAY, IDENTITY, STATUS } mode_ = ARRAY;
    enum { NOTHING, PROGRAM, ERASE } next_ = NOTHING;
    enum : uint8_t { NO_POWER = 0x08, PROGRAM_FAILED = 0x10, ERASE_FAILED = 0x20, READY = 0x80 };
    uint8_t status_ = READY;
    uint8_t *data_;
    void erase(uint32_t a) {
        static constexpr uint32_t starts[] = {0, 0x20000, 0x40000, 0x60000, 0x78000, 0x7a000, 0x7c000, SIZE};
        const uint32_t *end = std::upper_bound(starts, starts + 7, a);
        std::fill(data_ + end[-1], data_ + end[0], uint8_t(0xff));
        ++changes;
    }
};

} // namespace courier_board
