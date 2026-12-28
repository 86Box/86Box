/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the I-modem's ISDN chip.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// AMD's Am79C30A, the I-modem's ISDN chip: the registers behind ports 300-307,
// the D channel's frames, and the switch that joins the B channels to the
// signal processor's serial port.
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <vector>

namespace courier_board {

class IsdnController {
public:
    using Frame = std::vector<uint8_t>;
    std::deque<Frame> sent;                // D channel, to the network
    std::deque<uint8_t> b_in[2], b_out[2]; // B1 and B2, from and to it

    void reset() {
        for (auto &r : registers_) r.fill(0);
        registers_[0xc0][0] = 1;
        interrupt_ = status_ = error_ = 0;
        received_.clear();
        building_.clear();
        at_ = 0;
        last_ = false;
        hook_changed_ = false;
        // The line does not know that the modem has started again.
        if (state_ != 0) interrupt_ |= LINE;
    }
    // The state of the S interface as LSR gives it: 0 to 2 without a signal, 4
    // synchronised, 5 activated, 6 framing lost.
    void line_state(uint8_t state) { if (state != state_) { state_ = state; interrupt_ |= LINE; } }
    bool activated() const { return state_ == 5; }
    void deliver(const Frame &frame) { if (!frame.empty()) { received_.push_back(frame); interrupt_ |= RECEIVED; } }
    bool interrupting() const { return interrupt_ & 0x2f; }

    static bool port(unsigned p) { return (p & ~7u) == 0x300; }
    uint8_t read(unsigned p) {
        switch (p & 7) {
        case 0: {
            const uint8_t v = interrupt_;
            interrupt_ = uint8_t((received_.empty() ? 0 : RECEIVED) | (status_ ? STATUS : 0));
            return v;
        }
        case 1: return data();
        case 2: { const uint8_t v = status_; status_ = 0; return v; }
        case 3: { const uint8_t v = error_; error_ = 0; return v; }
        case 4: return byte();
        // Room to transmit, a byte waiting, and whether the last one ended its frame.
        case 7: return uint8_t(0x10 | (received_.empty() ? 0 : 2) | (last_ ? 1 : 0));
        default: return 0;
        }
    }
    void write(unsigned p, uint8_t v) {
        switch (p & 7) {
        case 0: selected_ = v; cursor_ = 0; break;
        case 1:
            if (cursor_ < LONGEST) registers_[selected_][cursor_++] = v;
            // Its length completes a frame.
            if (selected_ == 0x85 && cursor_ == 2) {
                const size_t length = registers_[0x85][0] | registers_[0x85][1] << 8;
                if (length && length < building_.size()) building_.resize(length);
                sent.push_back(std::move(building_));
                building_.clear();
                status_ |= 0x40;
                interrupt_ |= STATUS;
            }
            break;
        case 4: if (building_.size() < 1024) building_.push_back(v); break;
        }
    }

    // One frame of 125 us. `slots` are the two octets of the signal processor's
    // word, which it is given back with what it receives.
    void exchange(uint8_t slots[2]) {
        uint8_t in[9], out[9];
        std::fill(in, in + 9, uint8_t(0xff));
        std::fill(out, out + 9, uint8_t(0xff));
        for (int b = 0; b < 2; ++b)
            if (activated() && !b_in[b].empty()) { in[1 + b] = b_in[b].front(); b_in[b].pop_front(); }
        // The peripheral port's first two slots are always Bd and Be.
        const bool connected = registers_[0xc0][0] & 3;
        if (connected) { in[6] = slots[0]; in[7] = slots[1]; }
        for (int r = 0x41; r <= 0x43; ++r) {
            const int a = registers_[r][0] >> 4, b = registers_[r][0] & 15;
            if (a < 1 || a > 8 || b < 1 || b > 8) continue;
            if (!activated() && (a < 3 || b < 3)) continue;
            out[a] = in[b];
            out[b] = in[a];
        }
        for (int b = 0; b < 2; ++b) { b_out[b].push_back(out[1 + b]); if (b_out[b].size() > 8000) b_out[b].pop_front(); }
        slots[0] = connected ? out[6] : 0xff;
        slots[1] = connected ? out[7] : 0xff;
    }

private:
    enum : uint8_t { RECEIVED = 2, STATUS = 4, LINE = 0x20 };
    static constexpr size_t LONGEST = 46;
    std::array<uint8_t, LONGEST> registers_[256]{};
    uint8_t selected_ = 0, interrupt_ = 0, status_ = 0, error_ = 0, state_ = 0;
    size_t cursor_ = 0, at_ = 0, length_ = 0;
    bool last_ = false, hook_changed_ = false;
    uint32_t random_ = 0x2189;
    std::deque<Frame> received_;
    Frame building_;

    uint8_t data() {
        switch (selected_) {
        case 0xa1: { // LSR. Bit 6 is the telephone's hook, and 7 a change of it.
            const uint8_t v = uint8_t(state_ | 0x40 | (hook_changed_ ? 0x80 : 0));
            hook_changed_ = false;
            return v;
        }
        case 0x8a: case 0x8b: random_ = random_ * 1664525 + 1013904223; return uint8_t(random_ >> 16);
        case 0x89: return uint8_t(length_ >> 8 * (cursor_++ & 1));
        default: return cursor_ < LONGEST ? registers_[selected_][cursor_++] : 0;
        }
    }
    uint8_t byte() {
        last_ = false;
        if (received_.empty()) return 0;
        const Frame &f = received_.front();
        const uint8_t v = f[at_++];
        if (at_ == f.size()) {
            length_ = f.size();
            last_ = true;
            at_ = 0;
            received_.pop_front();
            error_ = 0;
            status_ |= 2;
            interrupt_ |= STATUS;
        }
        return v;
    }
};

} // namespace courier_board
