/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the 80C186EB's own peripherals.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The 80C186EB's own peripherals, as far as this board uses them: interrupt
// controller, timers, serial channel 0 and the port pins. Register and bit
// names are the ones in Intel 270830-003.
#pragma once
#include <algorithm>
#include <cstdint>

namespace courier_board {

constexpr uint64_t NEVER = ~uint64_t(0);

class Interrupts {
public:
    // In the default order of priority. The numbers are IMASK's bits.
    enum Source { TIMER = 0, SERIAL = 2, INT4 = 3, INT0 = 4, INT1 = 5, INT2 = 6, INT3 = 7 };

    void reset() {
        for (auto &c : control_) c = 0x0f;
        in_service_ = external_ = timers_ = serial_ = 0;
        level_ = 0;
        priority_mask_ = 7;
        update();
    }
    void timer(int index) { timers_ |= uint8_t(1 << index); update(); }
    void serial(bool transmit) { serial_ |= transmit ? 2 : 1; update(); }
    // An external pin. A request lasts only as long as the pin stays high.
    void pin(Source source, bool high) {
        const uint8_t bit = uint8_t(1 << source);
        if (high && !(level_ & bit)) external_ |= bit;
        if (!high) external_ &= uint8_t(~bit);
        level_ = uint8_t(high ? level_ | bit : level_ & ~bit);
        update();
    }
    bool pending() const { return best_ >= 0; }
    unsigned acknowledge() {
        const int source = best_;
        unsigned vector;
        if (source == TIMER) {
            const int i = timers_ & 1 ? 0 : timers_ & 2 ? 1 : 2;
            timers_ &= uint8_t(~(1 << i));
            vector = i == 0 ? 8 : unsigned(17 + i);
        } else if (source == SERIAL) {
            const bool receive = serial_ & 1;
            serial_ &= receive ? 2 : 0;
            vector = receive ? 0x14 : 0x15;
        } else {
            if (!(control_[source] & 0x10)) external_ &= uint8_t(~(1 << source));
            vector = source == INT4 ? 0x11 : unsigned(0x0c + source - INT0);
        }
        in_service_ |= uint8_t(1 << source);
        update();
        return vector;
    }
    uint16_t read(unsigned reg) {
        switch (reg) {
        case 0x04: { const uint16_t v = poll(); if (pending()) acknowledge(); return v; }
        case 0x06: return poll();
        case 0x08: { uint16_t v = 0; for (int s : ORDER) if (control_[s] & 8) v |= uint16_t(1 << s); return v; }
        case 0x0a: return priority_mask_;
        case 0x0c: return in_service_;
        case 0x0e: return requests();
        case 0x10: return status_;
        default: { const int s = source_of(reg); return s < 0 ? 0 : control_[s]; }
        }
    }
    void write(unsigned reg, uint16_t v) {
        switch (reg) {
        case 0x02: end(v); break;
        case 0x08: for (int s : ORDER) control_[s] = uint8_t((control_[s] & ~8) | (v >> s & 1 ? 8 : 0)); break;
        case 0x0a: priority_mask_ = v & 7; break;
        case 0x0c: in_service_ = uint8_t(v); break;
        case 0x0e: break;
        case 0x10: status_ = v; break;
        default: { const int s = source_of(reg); if (s >= 0) control_[s] = uint8_t(v); }
        }
        update();
    }

private:
    static constexpr int ORDER[7] = {TIMER, SERIAL, INT4, INT0, INT1, INT2, INT3};
    uint8_t control_[8]{}, in_service_ = 0, external_ = 0, level_ = 0, timers_ = 0, serial_ = 0, priority_mask_ = 7;
    uint16_t status_ = 0;
    int best_ = -1;

    static int source_of(unsigned reg) {
        switch (reg) {
        case 0x12: return TIMER;
        case 0x14: return SERIAL;
        case 0x16: return INT4;
        case 0x18: return INT0;
        case 0x1a: return INT1;
        case 0x1c: return INT2;
        case 0x1e: return INT3;
        default: return -1;
        }
    }
    uint8_t requests() const {
        uint8_t v = external_;
        for (int s : {INT4, INT0, INT1, INT2, INT3})
            if ((control_[s] & 0x10) && (level_ >> s & 1)) v |= uint8_t(1 << s);
        return uint8_t(v | (timers_ ? 1 : 0) | (serial_ ? 4 : 0));
    }
    uint16_t poll() {
        if (!pending()) return 0;
        Interrupts copy = *this;
        return uint16_t(0x8000 | copy.acknowledge());
    }
    int highest_in_service() const {
        int found = -1;
        for (int s : ORDER)
            if ((in_service_ >> s & 1) && (found < 0 || (control_[s] & 7) < (control_[found] & 7))) found = s;
        return found;
    }
    void end(uint16_t v) {
        if (v & 0x8000) {
            const int s = highest_in_service();
            if (s >= 0) in_service_ &= uint8_t(~(1 << s));
            return;
        }
        switch (v & 0x1f) {
        case 8: case 18: case 19: in_service_ &= uint8_t(~(1 << TIMER)); break;
        case 0x14: case 0x15: in_service_ &= uint8_t(~(1 << SERIAL)); break;
        case 0x11: in_service_ &= uint8_t(~(1 << INT4)); break;
        case 0x0c: case 0x0d: case 0x0e: case 0x0f: in_service_ &= uint8_t(~(1 << ((v & 0x1f) - 0x0c + INT0))); break;
        }
    }
    void update() {
        const uint8_t wanted = requests();
        best_ = -1;
        if (!wanted) return;
        const int serving = highest_in_service();
        const int ceiling = serving < 0 ? 8 : control_[serving] & 7;
        for (int s : ORDER) {
            const int priority = control_[s] & 7;
            if (!(wanted >> s & 1) || (control_[s] & 8) || priority > priority_mask_ || priority >= ceiling) continue;
            if (best_ < 0 || priority < (control_[best_] & 7)) best_ = s;
        }
    }
};

// Timers 0 to 2, counting CLKOUT/4. Counts are brought up to date when looked
// at, and `next()` says when one will next reach its maximum.
class Timers {
public:
    enum { EN = 0x8000, INH = 0x4000, INT = 0x2000, RIU = 0x1000, MC = 0x20, RTG = 0x10, P = 8, EXT = 4, ALT = 2, CONT = 1 };
    // What happened since the last look: bits 0-2 an interrupt request from
    // that timer, bit 3 a pulse on timer 0's output.
    enum { T0OUT = 8 };

    void reset(uint64_t now) { for (auto &t : t_) t = Timer{}; last_ = now / 4; gate_ = false; }
    unsigned advance(uint64_t now) {
        const uint64_t ticks = now / 4 - last_;
        last_ = now / 4;
        unsigned events = 0;
        if (!ticks) return 0;
        const uint64_t carries = count(2, ticks, events);
        for (int i : {0, 1}) {
            const uint16_t c = t_[i].control;
            if (c & EXT) continue;
            if (!(c & RTG) && i == 1 && !gate_) continue;
            const uint64_t reached = count(i, c & P ? carries : ticks, events);
            if (i == 0 && reached) events |= T0OUT;
        }
        return events;
    }
    // Timer 1's input pin, after an advance to the same moment.
    void gate(bool high) {
        if (high && !gate_ && (t_[1].control & RTG)) t_[1].count = 0;
        gate_ = high;
    }
    uint64_t next() const {
        uint64_t best = NEVER;
        for (int i = 0; i < 3; ++i) {
            const Timer &t = t_[i];
            if (!(t.control & EN) || (i < 2 && (t.control & EXT))) continue;
            if (i == 1 && !(t.control & RTG) && !gate_) continue;
            best = std::min(best, (last_ + left(t)) * 4);
        }
        return best;
    }
    uint16_t read(unsigned reg) const {
        const Timer &t = t_[(reg - 0x30) >> 3];
        switch (reg & 6) {
        case 0: return t.count;
        case 2: return t.a;
        case 4: return t.b;
        default: return t.control;
        }
    }
    void write(unsigned reg, uint16_t v) {
        Timer &t = t_[(reg - 0x30) >> 3];
        switch (reg & 6) {
        case 0: t.count = v; break;
        case 2: t.a = v; break;
        case 4: t.b = v; break;
        default:
            if (!(v & INH)) v = uint16_t((v & ~EN) | (t.control & EN));
            t.control = uint16_t((v & ~(INH | RIU)) | (t.control & RIU));
        }
    }

private:
    struct Timer { uint16_t count = 0, a = 0, b = 0, control = 0; } t_[3];
    uint64_t last_ = 0;
    bool gate_ = false;

    static uint32_t limit(const Timer &t) {
        const uint16_t v = (t.control & ALT) && (t.control & RIU) ? t.b : t.a;
        return v ? v : 0x10000u;
    }
    // A count already past the maximum has to go right round first.
    static uint32_t left(const Timer &t) {
        const uint32_t top = limit(t);
        return t.count < top ? top - t.count : 0x10000u - t.count + top;
    }
    uint64_t count(int index, uint64_t ticks, unsigned &events) {
        Timer &t = t_[index];
        uint64_t reached = 0;
        while (ticks && (t.control & EN)) {
            const uint32_t need = left(t);
            if (ticks < need) { t.count = uint16_t(t.count + ticks); break; }
            ticks -= need;
            t.count = 0;
            ++reached;
            t.control |= MC;
            if (t.control & INT) events |= 1u << index;
            const bool second = (t.control & ALT) && !(t.control & RIU);
            if (t.control & ALT) t.control ^= RIU;
            if (!(t.control & CONT) && !second) t.control &= uint16_t(~EN);
        }
        return reached;
    }
};

// The computer's end of the receive line: characters queued one after another,
// each a start bit, data, parity and stop at the computer's own speed.
class SerialLine {
public:
    void format(double bit_cycles, int data, char parity, int stop) {
        bit_ = bit_cycles; data_ = data; parity_ = parity; stop_ = stop;
    }
    bool busy() const { return bits_ != 0; }
    void send(uint8_t byte, uint64_t now) {
        frame_ = 0;
        int n = 1;
        const unsigned value = byte & ((1u << data_) - 1);
        frame_ |= value << n;
        n += data_;
        if (parity_ != 'N') frame_ |= unsigned(__builtin_parity(value) ^ (parity_ == 'O')) << n++;
        for (int i = 0; i < stop_; ++i) frame_ |= 1u << n++;
        bits_ = n; at_ = 0; start_ = double(now);
    }
    bool level() const { return !busy() || (frame_ >> at_ & 1); }
    uint64_t next() const { return busy() ? uint64_t(start_ + (at_ + 1) * bit_) : NEVER; }
    void advance() { if (++at_ >= bits_) bits_ = 0; }
    // The character as its receiver has it: a parity bit after seven comes last.
    uint8_t character() const { return uint8_t(frame_ >> 1 & ((2u << (data_ - (parity_ == 'N'))) - 1)); }

private:
    double bit_ = 2100, start_ = 0;
    int data_ = 8, stop_ = 1, bits_ = 0, at_ = 0;
    char parity_ = 'N';
    unsigned frame_ = 0;
};

// Serial channel 0. The receiver samples the line for itself at its own speed,
// so a mismatch with the sender gives the wrong characters, as it should.
class Serial {
public:
    enum { PEN = 8, EVN = 0x10, REN = 0x20, CEN = 0x40, TB8 = 0x80 };
    enum { CTS = 2, OE = 4, TXE = 8, FE = 0x10, TI = 0x20, RI = 0x40, PE = 0x80, DBRK0 = 0x100, DBRK1 = 0x200 };
    enum { RECEIVED = 1, SENT = 2 };

    void reset() { *this = Serial{}; }
    unsigned mode() const { return control_ & 7; }
    uint64_t bit() const { return 8 * uint64_t((compare_ & 0x7fff) + 1); }
    int frame_bits() const { return mode() == 4 ? 9 : mode() == 1 ? 10 : 11; }

    // The line, whenever it may have changed.
    void line(bool high, uint64_t now) { high_ = high; look(now); }
    void cts(bool asserted, uint64_t now) { cts_ = asserted; begin(now); }

    uint64_t next() const { return std::min(sample_at_, sent_at_); }
    unsigned advance(uint64_t now) {
        unsigned events = 0;
        while (sample_at_ <= now) {
            const uint64_t at = sample_at_;
            if (sample_ == 0 && high_) { sample_at_ = NEVER; break; } // not a start bit
            if (sample_ && high_) shift_ |= 1u << (sample_ - 1);
            if (++sample_ < frame_bits()) { sample_at_ = at + bit(); continue; }
            sample_at_ = NEVER;
            const int data = frame_bits() - 2;
            if (unread_) status_ |= OE;
            buffer_ = uint8_t(shift_ & ((1u << std::min(data, 8)) - 1));
            unread_ = true;
            if (!(shift_ >> data & 1)) { status_ |= FE; if (!shift_) status_ |= DBRK0; waiting_for_idle_ = true; }
            if (data == 9 && (shift_ & 0x100)) status_ |= PE;
            status_ |= RI;
            events |= RECEIVED;
            look(at);
        }
        if (sent_at_ <= now) {
            // TI and an empty shift register come with the stop bit; the line is
            // free a bit later. The firmware takes TI without TXE to mean that
            // another TI is to come, and sends nothing more if none does.
            const uint64_t at = sent_at_;
            if (!stopping_) {
                status_ |= TI;
                events |= SENT;
                stopping_ = true;
                loaded_ = false;
                sent_at_ = at + bit();
                begin(at);
            } else {
                sending_ = stopping_ = false;
                sent_at_ = NEVER;
                begin(at);
            }
        }
        return events;
    }
    uint16_t read(unsigned reg) {
        switch (reg) {
        case 0x60: return compare_;
        case 0x62: return count_;
        case 0x64: return control_;
        case 0x66: {
            const uint16_t v = uint16_t(status_ | (cts_ ? CTS : 0) | (loaded_ || held_ ? 0 : TXE));
            status_ = 0;
            return v;
        }
        case 0x68: unread_ = false; return buffer_;
        default: return transmit_;
        }
    }
    // Returns the character if one was given to the transmitter, else -1.
    int write(unsigned reg, uint16_t v, uint64_t now) {
        switch (reg) {
        case 0x60: compare_ = v; begin(now); break;
        case 0x62: count_ = v; break;
        case 0x64:
            control_ = v;
            if (!(v & REN)) { sample_at_ = NEVER; waiting_for_idle_ = false; }
            look(now);
            begin(now);
            break;
        case 0x66: break;
        case 0x68: buffer_ = uint8_t(v); break;
        case 0x6a:
            transmit_ = uint8_t(v);
            held_ = true;
            begin(now);
            return transmit_;
        }
        return -1;
    }

private:
    uint16_t control_ = 0, status_ = 0, compare_ = 0, count_ = 0;
    uint8_t buffer_ = 0, transmit_ = 0;
    bool high_ = true, cts_ = false, unread_ = false, waiting_for_idle_ = false;
    bool sending_ = false, stopping_ = false;
    bool loaded_ = false, held_ = false; // the shift register and its buffer
    unsigned shift_ = 0;
    int sample_ = 0;
    uint64_t sample_at_ = NEVER, sent_at_ = NEVER;

    void look(uint64_t now) {
        if (high_) waiting_for_idle_ = false;
        if (high_ || waiting_for_idle_ || sample_at_ != NEVER || !(control_ & REN) || !(compare_ & 0x8000)) return;
        sample_ = 0;
        shift_ = 0;
        sample_at_ = now + bit() / 2;
    }
    void begin(uint64_t now) {
        if (held_ && !loaded_) { held_ = false; loaded_ = true; }
        if (sending_ || !loaded_ || !(compare_ & 0x8000) || ((control_ & CEN) && !cts_)) return;
        sending_ = true;
        stopping_ = false;
        sent_at_ = now + uint64_t(frame_bits() - 1) * bit();
    }
};

} // namespace courier_board
