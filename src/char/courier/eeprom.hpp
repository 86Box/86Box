/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the settings EEPROM.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The 93C66 that holds the modem's settings: 256 words over three wires.
#pragma once
#include <array>
#include <cstdint>

namespace courier_board {

class Eeprom {
public:
    std::array<uint8_t, 512> data;

    void pins(bool select, bool clock, bool in) {
        if (!select) {
            if (selected_ && opcode_ == 1 && taken_ == 16 && writable_) put(address_, value_);
            if (selected_) begin();
            selected_ = false;
        } else {
            selected_ = true;
            if (clock && !clock_) rise(in);
        }
        clock_ = clock;
    }
    bool out() const { return out_; }

private:
    bool selected_ = false, clock_ = false, out_ = true, started_ = false, writable_ = false, reading_ = false;
    int opcode_ = -1, count_ = 0, taken_ = 0;
    uint16_t bits_ = 0, value_ = 0;
    uint8_t address_ = 0;

    uint16_t get(unsigned a) const { return uint16_t(data[a * 2] | data[a * 2 + 1] << 8); }
    void put(unsigned a, uint16_t v) { data[a * 2] = uint8_t(v); data[a * 2 + 1] = uint8_t(v >> 8); }
    void begin() { started_ = reading_ = false; opcode_ = -1; count_ = taken_ = 0; bits_ = value_ = 0; out_ = true; }
    void rise(bool in) {
        if (reading_) { out_ = value_ & 0x8000; value_ = uint16_t(value_ << 1); return; }
        if (!started_) { started_ = in; return; }
        if (opcode_ >= 0) { value_ = uint16_t(value_ << 1 | in); ++taken_; return; }
        bits_ = uint16_t(bits_ << 1 | in);
        if (++count_ < 10) return;
        opcode_ = bits_ >> 8 & 3;
        address_ = uint8_t(bits_);
        if (opcode_ == 2) { value_ = get(address_); reading_ = true; out_ = false; }
        else if (opcode_ == 3) { if (writable_) put(address_, 0xffff); }
        else if (opcode_ == 0) {
            if (address_ >> 6 == 3) writable_ = true;
            else if (address_ >> 6 == 0) writable_ = false;
            else if (address_ >> 6 == 2 && writable_) data.fill(0xff);
        }
    }
};

} // namespace courier_board
