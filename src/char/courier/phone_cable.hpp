/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the Megahertz card's cable to a cellular telephone.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The cable from a Megahertz card to a cellular telephone. Its EEPROM, a 24C02 at
// AEh on two wires, tells the card whose telephone it is for.
#pragma once
#include <array>
#include <cstdint>

namespace courier_board {

class PhoneCable {
public:
    std::array<uint8_t, 256> data;
    bool present = false;

    // `id` is what it has in FDh-FFh, all that the firmware looks at when it finds a cable.
    void plug(uint32_t id) {
        data.fill(0xff);
        for (int i = 0; i < 3; ++i) data[size_t(0xfd + i)] = uint8_t(id >> (16 - 8 * i));
        state_ = IDLE;
        out_ = true;
        present = true;
    }
    void unplug() { present = false; }

    void pins(bool clock, bool in) {
        if (present) {
            if (clock && clock_ && in != in_) in ? stop() : start();
            else if (clock && !clock_) rise(in);
            else if (!clock && clock_) fall();
        }
        clock_ = clock;
        in_ = in;
    }
    bool out() const { return !present || out_; } // low if the cable pulls the data line down

private:
    enum { IDLE, SELECT, POINTER, WRITE, READ } state_ = IDLE;
    bool clock_ = false, in_ = true, out_ = true, more_ = false;
    int bits_ = 0; // of this byte, clocked so far; the ninth is the acknowledgement
    uint8_t shift_ = 0, at_ = 0;

    void start() { state_ = SELECT; bits_ = -1; out_ = true; } // the clock falls once before the first bit
    void stop() { state_ = IDLE; out_ = true; }
    void rise(bool in) {
        if (bits_ < 8) shift_ = uint8_t(shift_ << 1 | in);
        else more_ = !in;
    }
    void fall() {
        if (state_ == IDLE) return;
        ++bits_;
        if (bits_ == 8) {
            out_ = state_ == READ; // which leaves this one to the card
            if (state_ == SELECT) {
                if ((shift_ & 0xfe) != 0xae) return stop();
                next_ = shift_ & 1 ? READ : POINTER;
            } else if (state_ == POINTER) {
                at_ = shift_;
                next_ = WRITE;
            } else if (state_ == WRITE) {
                data[at_++] = shift_;
            }
            more_ = true;
        } else if (bits_ == 9) {
            if (state_ == READ && !more_) return stop();
            if (state_ == SELECT || state_ == POINTER) state_ = next_;
            bits_ = 0;
            out_ = true;
            if (state_ == READ) sending_ = data[at_++];
        }
        if (state_ == READ && bits_ < 8) out_ = sending_ >> (7 - bits_) & 1;
    }
    decltype(state_) next_ = IDLE;
    uint8_t sending_ = 0;
};

} // namespace courier_board
