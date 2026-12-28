/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the I-modem's 80386EX's own peripherals.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The 80386EX's own peripherals, as far as the I-modem uses them: the two
// interrupt controllers, the three counters, the DMA and a serial channel. Names are the
// ones in Intel 272485-002.
#pragma once
#include <algorithm>
#include <cstdint>

#include "eb186.hpp"

namespace courier_board {

// The pair of 8259s, the second on input 2 of the first.
class InterruptPair {
public:
    void reset() { for (auto &c : chip_) c = Chip{}; best_ = -1; }
    // Inputs 0 to 7 are the first controller's and 8 to 15 the second's. A
    // request is the rise of an input, and is lost if it falls before it is taken.
    void line(int input, bool high) {
        Chip &c = chip_[input >> 3];
        const uint8_t bit = uint8_t(1 << (input & 7));
        if (high && !(c.level & bit)) c.request |= bit;
        if (!high) c.request &= uint8_t(~bit);
        c.level = uint8_t(high ? c.level | bit : c.level & ~bit);
        update();
    }
    void pulse(int input) { line(input, false); line(input, true); }
    bool pending() const { return best_ >= 0; }
    unsigned acknowledge() {
        const int input = best_;
        if (input >= 8) { take(chip_[1], input - 8); take(chip_[0], CASCADE); }
        else take(chip_[0], input);
        update();
        return unsigned(input >= 8 ? chip_[1].base + input - 8 : chip_[0].base + input);
    }
    static bool port(unsigned p) { return (p & ~0x81u) == 0xf020; }
    uint8_t read(unsigned p) const {
        const Chip &c = chip_[p >> 7 & 1];
        return p & 1 ? c.mask : c.read_service ? c.service : uint8_t(c.request | (&c == chip_ && best(chip_[1], false) >= 0 ? 1 << CASCADE : 0));
    }
    void write(unsigned p, uint8_t v) {
        Chip &c = chip_[p >> 7 & 1];
        if (p & 1) {
            if (c.setup == 1) { c.base = v & 0xf8; c.setup = c.single ? (c.fourth ? 3 : 0) : 2; }
            else if (c.setup == 2) c.setup = c.fourth ? 3 : 0;
            else if (c.setup == 3) { c.automatic = v & 2; c.nested = v & 0x10; c.setup = 0; }
            else c.mask = v;
        } else if (v & 0x10) {
            c.fourth = v & 1;
            c.single = v & 2;
            c.setup = 1;
            c.request = c.service = c.mask = 0;
            c.read_service = c.nested = c.automatic = false;
        } else if (v & 8) { if (v & 2) c.read_service = v & 1; }
        else if (v & 0x20) c.service &= uint8_t(v & 0x40 ? ~(1 << (v & 7)) : c.service - 1);
        update();
    }

private:
    static constexpr int CASCADE = 2;
    struct Chip {
        uint8_t base = 0, mask = 0xff, request = 0, service = 0, level = 0, setup = 0;
        bool fourth = false, single = false, automatic = false, nested = false, read_service = false;
    } chip_[2];
    int best_ = -1;

    static void take(Chip &c, int input) {
        c.request &= uint8_t(~(1 << input));
        if (!c.automatic) c.service |= uint8_t(1 << input);
    }
    // The first controller's input 2 is the second's output. In its special
    // fully nested mode that input can interrupt itself.
    static int best(const Chip &c, bool cascade) {
        const uint8_t wanted = uint8_t((c.request | (cascade ? 1 << CASCADE : 0)) & ~c.mask);
        for (int i = 0; i < 8; ++i) {
            const int bit = 1 << i;
            if ((c.service & bit) && !(cascade && c.nested && i == CASCADE && (wanted & bit))) return -1;
            if (wanted & bit) return i;
        }
        return -1;
    }
    void update() {
        const int second = best(chip_[1], false), first = best(chip_[0], second >= 0);
        best_ = first == CASCADE ? (second < 0 ? -1 : 8 + second) : first;
    }
};

// The three counters of the 8254, of which the firmware uses mode 2: a pulse each
// time one has counted down. They count the processor's clock through a divider.
class Counters {
public:
    void reset(uint64_t now) { for (auto &c : c_) c = Counter{}; divider_ = 4; start_ = now; base_ = 0; }
    // CLKPRS: twice the value and two more.
    void prescale(unsigned v, uint64_t now) { base_ = ticks(now); start_ = now; divider_ = 2 * ((v & 0x1ff) + 2); }
    // One bit for each counter that has come round.
    unsigned advance(uint64_t now) {
        const uint64_t t = ticks(now);
        unsigned events = 0;
        for (int i = 0; i < 3; ++i) {
            Counter &c = c_[i];
            if (!c.running || t < c.due) continue;
            c.due += (t - c.due) / c.period() * c.period() + c.period();
            events |= 1u << i;
        }
        return events;
    }
    uint64_t next() const {
        uint64_t best = NEVER;
        for (const auto &c : c_) if (c.running) best = std::min(best, start_ + (c.due - base_) * divider_);
        return best;
    }
    uint8_t read(unsigned port, uint64_t now) {
        if ((port & 3) == 3) return 0;
        Counter &c = c_[port & 3];
        const uint16_t v = c.latched ? c.latch : c.count(ticks(now));
        const bool high = c.access == 2 || (c.access == 3 && c.high_next);
        if (c.access == 3) c.high_next = !c.high_next;
        if (c.access != 3 || high) c.latched = false;
        return uint8_t(high ? v >> 8 : v);
    }
    void write(unsigned port, uint8_t v, uint64_t now) {
        const uint64_t t = ticks(now);
        if ((port & 3) == 3) {
            if (v >> 6 == 3) return;
            Counter &c = c_[v >> 6];
            if (!(v & 0x30)) { if (!c.latched) { c.latch = c.count(t); c.latched = true; } return; }
            c.access = v >> 4 & 3;
            c.high_next = c.half = c.latched = c.running = false;
            return;
        }
        Counter &c = c_[port & 3];
        if (c.access == 3 && !c.half) { c.low = v; c.half = true; return; }
        c.initial = c.access == 3 ? uint16_t(c.low | v << 8) : c.access == 2 ? uint16_t(v << 8) : v;
        c.half = false;
        c.running = true;
        c.due = t + c.period();
    }

private:
    struct Counter {
        uint16_t initial = 0, latch = 0;
        uint8_t access = 3, low = 0;
        bool half = false, high_next = false, latched = false, running = false;
        uint64_t due = 0;
        uint64_t period() const { return initial ? initial : 0x10000; }
        uint16_t count(uint64_t t) const { return running ? uint16_t(due - t) : initial; }
    } c_[3];
    uint64_t divider_ = 4, start_ = 0, base_ = 0;
    uint64_t ticks(uint64_t now) const { return base_ + (now - start_) / divider_; }
};

// The two DMA channels, as far as the firmware uses them, which is for its serial
// channel when it has hardware flow control: 0 sends from memory, and 1 receives
// into 2 KB of it, over and over. Each moves a byte when the serial channel is
// ready, from its requester to its target, and only the end in memory advances.
class Dma {
public:
    void reset() { *this = Dma(); }
    static bool port(unsigned p) { return (p & ~0x1fu) == 0xf000 || ((p & ~0x1fu) == 0xf080 && p != 0xf092); }
    uint8_t read(unsigned p) {
        if (uint32_t *at = address(p)) return uint8_t(*at >> shift(p));
        switch (p) {
        case 0xf001: case 0xf003: return uint8_t(c_[p >> 1 & 1].count >> shift(p));
        case 0xf098: case 0xf099: return uint8_t(c_[p & 1].count >> 16);
        case 0xf008: { const uint8_t v = ended_; ended_ = 0; return v; }
        case 0xf00f: return masked_;
        case 0xf01c: return enabled_;
        default: return 0;
        }
    }
    void write(unsigned p, uint8_t v) {
        if (uint32_t *at = address(p)) { put(*at, shift(p), v); c_[channel(p)].first = c_[channel(p)].target; return; }
        switch (p) {
        case 0xf001: case 0xf003: put(c_[p >> 1 & 1].count, shift(p), v); c_[p >> 1 & 1].length = c_[p >> 1 & 1].count; break;
        case 0xf098: case 0xf099: put(c_[p & 1].count, 16, v); c_[p & 1].length = c_[p & 1].count; break;
        case 0xf00a: masked_ = uint8_t((masked_ & ~(1 << (v & 1))) | (v & 4 ? 1 << (v & 1) : 0)); break;
        case 0xf00b: c_[v & 1].again = v & 0x10; break;
        case 0xf00c: second_ = false; break;
        case 0xf00d: reset(); break;
        case 0xf00e: masked_ = 0; break;
        case 0xf00f: masked_ = v & 3; break;
        case 0xf01c: enabled_ = v & 3; break;
        case 0xf01e: ended_ = 0; break;
        }
    }
    bool ready(int channel) const { return !(masked_ >> channel & 1); }
    // The end in memory of the next byte: the requester of 0, and the target of 1.
    uint32_t next(int channel) {
        Channel &c = c_[channel];
        uint32_t &at = channel ? c.target : c.requester;
        const uint32_t here = at++;
        if (c.count--) return here;
        ended_ |= uint8_t(1 << channel);
        c.count = 0xffffff;
        if (c.again) { c.target = c.first; c.count = c.length; }
        else masked_ |= uint8_t(1 << channel);
        return here;
    }
    bool interrupting() const { return ended_ & enabled_; }

private:
    struct Channel { uint32_t target = 0, first = 0, requester = 0, count = 0, length = 0; bool again = false; } c_[2];
    uint8_t masked_ = 3, enabled_ = 0, ended_ = 0;
    bool second_ = false; // of the two bytes that some ports take in turn

    static int channel(unsigned p) { return p == 0xf002 || p == 0xf012 || p == 0xf013 || p == 0xf083 || p == 0xf085; }
    uint32_t *address(unsigned p) {
        Channel &c = c_[channel(p)];
        switch (p) {
        case 0xf000: case 0xf002: case 0xf083: case 0xf085: case 0xf086: case 0xf087: return &c.target;
        case 0xf010: case 0xf011: case 0xf012: case 0xf013: return &c.requester;
        default: return nullptr;
        }
    }
    int shift(unsigned p) {
        if (p == 0xf083 || p == 0xf087) return 16;
        if (p == 0xf085 || p == 0xf086) return 24;
        const int which = second_ ? 8 : 0;
        second_ = !second_;
        return which + (p == 0xf011 || p == 0xf013 ? 16 : 0);
    }
    static void put(uint32_t &at, int shift, uint8_t v) { at = (at & ~(0xffu << shift)) | uint32_t(v) << shift; }
};

// A serial channel: a 16450, whose receiver samples the line at its own speed.
class Uart {
public:
    explicit Uart(double cpu_clock) : cpu_clock_(cpu_clock) {}
    void reset() { *this = Uart(cpu_clock_); }
    // What drives the divider: its frequency in Hz.
    void clock(double hz) { clock_ = hz; }
    void line(bool high, uint64_t now) { high_ = high; look(now); }
    // CTS, DSR, RI and DCD as MSR's top four bits.
    void inputs(uint8_t levels) {
        const uint8_t changed = uint8_t((levels ^ inputs_) >> 4);
        deltas_ |= uint8_t((changed & 0x0b) | (changed & 4 && !(levels & 0x40) ? 4 : 0));
        inputs_ = levels & 0xf0;
    }
    uint8_t outputs() const { return modem_ & 0x0f; }
    bool unread() const { return status_ & 1; }
    bool full() const { return held_; } // the transmitter has no room
    bool interrupting() const { return cause() != 1; }
    uint64_t next() const { return std::min(sample_at_, sent_at_); }
    void advance(uint64_t now) {
        while (sample_at_ <= now) {
            const uint64_t at = sample_at_;
            if (!sample_ && high_) { sample_at_ = NEVER; break; } // not a start bit
            if (sample_ && high_) shift_ |= 1u << (sample_ - 1);
            const int data = 5 + (control_ & 3), last = data + (control_ & 8 ? 2 : 1);
            if (++sample_ <= last) { sample_at_ = at + uint64_t(bit()); continue; }
            sample_at_ = NEVER;
            if (status_ & 1) status_ |= 2;
            buffer_ = uint8_t(shift_ & ((1u << data) - 1));
            status_ |= 1;
            if (!(shift_ >> (last - 1) & 1)) { status_ |= shift_ ? 8 : 0x18; waiting_for_idle_ = true; }
            if (control_ & 8) {
                const bool even = control_ & 0x10, stick = control_ & 0x20, parity = shift_ >> data & 1;
                if (parity != (stick ? !even : bool(__builtin_parity(buffer_)) == even)) status_ |= 4;
            }
            look(at);
        }
        if (sent_at_ <= now) { const uint64_t at = sent_at_; sending_ = false; sent_at_ = NEVER; begin(at); }
    }
    uint8_t read(unsigned reg) {
        const bool divisor = control_ & 0x80;
        switch (reg & 7) {
        case 0: if (divisor) return uint8_t(divisor_); status_ &= uint8_t(~1); return buffer_;
        case 1: return divisor ? uint8_t(divisor_ >> 8) : enable_;
        case 2: { const uint8_t v = cause(); if (v == 2) empty_ = false; return v; }
        case 3: return control_;
        case 4: return modem_;
        case 5: { const uint8_t v = uint8_t(status_ | (held_ ? 0 : 0x20) | (held_ || sending_ ? 0 : 0x40)); status_ &= 1; return v; }
        case 6: { const uint8_t v = uint8_t(levels() | deltas_); deltas_ = 0; return v; }
        default: return scratch_;
        }
    }
    // Returns the character if one was given to the transmitter, else -1.
    int write(unsigned reg, uint8_t v, uint64_t now) {
        const bool divisor = control_ & 0x80;
        switch (reg & 7) {
        case 0:
            if (divisor) { divide(uint16_t((divisor_ & 0xff00) | v)); break; }
            if (modem_ & 0x10) { buffer_ = v; status_ |= 1; break; }
            held_ = true;
            empty_ = false;
            begin(now);
            return v;
        case 1:
            if (divisor) { divide(uint16_t((divisor_ & 0xff) | v << 8)); break; }
            if (v & ~enable_ & 2 && !held_) empty_ = true;
            enable_ = v & 15;
            break;
        case 3: control_ = v; break;
        case 4: modem_ = v & 0x1f; break;
        case 7: scratch_ = v; break;
        }
        return -1;
    }

private:
    double cpu_clock_, clock_ = 1843200;
    uint16_t divisor_ = 0;
    uint8_t enable_ = 0, control_ = 0, modem_ = 0, status_ = 0, scratch_ = 0, buffer_ = 0, inputs_ = 0, deltas_ = 0;
    bool high_ = true, waiting_for_idle_ = false, held_ = false, sending_ = false, empty_ = false;
    int sample_ = 0;
    unsigned shift_ = 0;
    uint64_t sample_at_ = NEVER, sent_at_ = NEVER;

    // At another speed the receiver starts again, on the next start bit.
    void divide(uint16_t v) {
        if (v == divisor_) return;
        divisor_ = v;
        sample_at_ = NEVER;
        waiting_for_idle_ = !high_;
    }
    double bit() const { return 16.0 * (divisor_ ? divisor_ : 0x10000) * cpu_clock_ / clock_; }
    uint8_t levels() const {
        if (!(modem_ & 0x10)) return inputs_;
        return uint8_t((modem_ & 2 ? 0x10 : 0) | (modem_ & 1 ? 0x20 : 0) | (modem_ & 4 ? 0x40 : 0) | (modem_ & 8 ? 0x80 : 0));
    }
    uint8_t cause() const {
        if (enable_ & 4 && status_ & 0x1e) return 6;
        if (enable_ & 1 && status_ & 1) return 4;
        if (enable_ & 2 && empty_) return 2;
        if (enable_ & 8 && deltas_) return 0;
        return 1;
    }
    void look(uint64_t now) {
        if (high_) waiting_for_idle_ = false;
        if (high_ || waiting_for_idle_ || sample_at_ != NEVER) return;
        sample_ = 0;
        shift_ = 0;
        sample_at_ = now + uint64_t(bit() / 2);
    }
    void begin(uint64_t now) {
        if (sending_ || !held_) return;
        held_ = false;
        empty_ = sending_ = true;
        const int bits = 7 + (control_ & 3) + (control_ & 4 ? 1 : 0) + (control_ & 8 ? 1 : 0);
        sent_at_ = now + uint64_t(bits * bit());
    }
};

} // namespace courier_board
