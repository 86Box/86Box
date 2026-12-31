/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the I-modem's board.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The Courier I-modem's board: an 80386EX, two flash chips, RAM, the ISDN chip,
// and the same ASIC and signal processor as the other Couriers, the processor's
// serial port on the ISDN chip instead of a codec. CourierEmu, docs/imodem-board-map.md.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>

#include "c5x_core.h"
#include "dsp.hpp"
#include "ex386.hpp"
#include "i386.hpp"
#include "isdn_controller.hpp"

namespace courier_board {

// The ASIC's watch on the external modem's serial line. The signal processor
// turns it on, by its port 6e, while the modem waits for a command. It then keeps
// what arrives from the serial channel until a command begins: an A tells it the
// speed, from the width of the start bit, and a T, a slash or a > after that is
// the beginning. Each of the two gives the processor an NMI, and what has been
// found is at ports 60 and 62. It also does the echo of a command.
class AttentionDetector {
public:
    enum { NEW_SPEED = 0x20, FRAMING = 0x10 };
    uint8_t status = 0, kind = 0;
    std::deque<uint8_t> characters; // the whole of what arrived, for the echo

    explicit AttentionDetector(double clock) : clock_(clock) {}
    void reset() { *this = AttentionDetector(clock_); }
    void arm(bool on) { armed_ = on; if (!on) after_a_ = false; }
    bool armed() const { return armed_; }
    uint64_t next() const { return sample_at_; }
    // The line, whenever it may have changed.
    void line(bool high, uint64_t now) {
        if (high == high_) return;
        high_ = high;
        if (slower_) follow(high, now);
        if (!high && state_ == IDLE) { state_ = START; began_ = now; }
        else if (high && state_ == START) measure(now);
    }
    // True when there is something to tell the processor.
    bool advance(uint64_t now) {
        bool found = false;
        while (sample_at_ <= now) {
            if (count_ < 8) {
                shift_ |= unsigned(high_) << count_++;
                // An A is told of before the T that follows it begins.
                if (count_ == 8 && armed_ && !after_a_ && letter(shift_) == 'A') { speed_ = using_; status = uint8_t(NEW_SPEED | speed_); found = true; }
                sample_at_ = began_ + uint64_t((count_ + (count_ == 8 ? 2 : 1.5)) * bit_);
            } else if (slower_ && double(sample_at_ - edge_) < (high_ ? 1.2 : late_ ? 1.3 : 0) * clock_ / RATES[slower_ - 1]) {
                // The character is over, but could be the start of a slower A as well.
                late_ = true;
                wait(high_ ? 1.25 : 1.35);
            } else if (slower_ && !high_) {
                begin(slower_);
                while (sample_at_ < now) { shift_ |= unsigned('A' >> count_ & 1) << count_; ++count_; sample_at_ = began_ + uint64_t((count_ + 1.5) * bit_); }
            } else {
                state_ = IDLE;
                sample_at_ = NEVER;
                slower_ = 0;
                late_ = false;
                found |= character(shift_);
                if (!high_) { state_ = START; began_ = now; }
            }
        }
        return found;
    }

private:
    enum { IDLE, START, DATA } state_ = IDLE;
    double clock_, bit_ = 0;
    bool high_ = true, armed_ = false, after_a_ = false, parity_ = false;
    static constexpr int RATES[] = {230400, 115200, 57600, 38400, 19200, 9600, 4800, 2400, 1200, 600, 300};
    uint8_t speed_ = 0, using_ = 0, slower_ = 0; // the last A's, this character's, and the one it may yet be at
    int count_ = 0, edges_ = 0;
    bool late_ = false; // the character has ended, and only the other possibility is left to exclude
    unsigned shift_ = 0;
    uint64_t began_ = 0, sample_at_ = NEVER, edge_ = 0;

    // An A, being odd, has a start bit that ends by itself, and gives the speed.
    // Any other character, and all of a command, is at the last speed, but its
    // start can be as wide as that of an A at a slower one. Such an A is one bit
    // high after that and four or five low, which only a character that is low to
    // its last bits can still be when it ends.
    void measure(uint64_t now) {
        const double width = double(now - began_);
        uint8_t speed = speed_;
        state_ = IDLE;
        if (armed_ && !after_a_) {
            for (int i = 0; i < 11; ++i) if (std::abs(width * RATES[i] / clock_ - 1) < 0.1) speed = uint8_t(i + 1);
        }
        if (!speed) return;
        const bool either = speed_ && speed > speed_ && RATES[speed_ - 1] % RATES[speed - 1] == 0;
        begin(either ? speed_ : speed);
        if (either) { slower_ = speed; edges_ = 0; edge_ = now; }
        while (sample_at_ < now) { ++count_; sample_at_ = began_ + uint64_t((count_ + 1.5) * bit_); }
    }
    void begin(uint8_t speed) {
        using_ = speed;
        slower_ = 0;
        late_ = false;
        bit_ = clock_ / RATES[speed - 1];
        state_ = DATA;
        shift_ = 0;
        count_ = 0;
        sample_at_ = began_ + uint64_t(1.5 * bit_);
    }
    void wait(double bits) { sample_at_ = edge_ + uint64_t(bits * clock_ / RATES[slower_ - 1]); }
    void follow(bool high, uint64_t now) {
        const double bits = double(now - edge_) * RATES[slower_ - 1] / clock_;
        const uint64_t last = edge_;
        edge_ = now;
        if (high ? edges_ == 1 && bits > 3.75 && bits < 5.25 : edges_ == 0 && bits > 0.75 && bits < 1.25) {
            ++edges_;
            if (late_) wait(1.35);
            return;
        }
        slower_ = 0;
        if (!late_) return;
        // It was a character of the last speed, and this belongs to the next one.
        late_ = false;
        character(shift_);
        state_ = START;
        sample_at_ = NEVER;
        began_ = high ? last : now;
        if (high) measure(now);
    }
    static unsigned letter(unsigned c) { return c & 0x5f; }
    // The whole of a character. True for the second of two that begin a command.
    bool character(unsigned c) {
        const unsigned plain = c & 0x7f;
        if (characters.size() < 16) characters.push_back(uint8_t(c));
        if (after_a_ && (letter(c) == 'T' || plain == '/' || plain == '>')) {
            after_a_ = armed_ = false;
            // The top bits of both: 1 is even parity, 2 is odd and 0 none.
            status = uint8_t(FRAMING | (parity_ ? 2 : 0) | c >> 7);
            kind = plain == '/' ? 1 : plain == '>' ? 2 : 0;
            return true;
        }
        after_a_ = armed_ && letter(c) == 'A';
        parity_ = c >> 7;
        return false;
    }
};

// The signal processor on the ISDN chip's highway: two octets every 125 us.
class DigitalProcessor {
public:
    Mailbox mailbox;

    DigitalProcessor(const uint8_t *rom, IsdnController &isdn, AttentionDetector &attention) : isdn_(isdn), attention_(attention), core_(courier::C5xCore::Model::C51) {
        std::vector<uint16_t> words(0x2000);
        for (size_t i = 0; i < words.size(); ++i) words[i] = uint16_t(rom[i * 2] | rom[i * 2 + 1] << 8);
        core_.configure_rom_codec(false);
        core_.configure_digital_pcm(true, 0xff, DSP_CLOCK);
        core_.load_rom(words.data(), words.size());
        core_.set_mpmc_pin(0);
        core_.set_io_callbacks([this](uint16_t port) { return mailbox.dsp_read(port); },
                               [this](uint16_t port, uint16_t v) {
                                   if (port == 0x6e) attention_.arm(v & 1);
                                   else mailbox.dsp_write(port, v);
                               });
        restart();
    }
    void pins(bool reset, bool nmi) {
        if (reset && !reset_) restart();
        if (!reset && reset_) origin_ = now_ + RESET_CYCLES - core_.cycle_count();
        reset_ = reset;
        if (!reset && nmi && !nmi_) core_.nmi();
        nmi_ = nmi;
    }
    // Returns how often its timer has run out.
    unsigned advance(uint64_t target) {
        const uint64_t before = core_.timer_expiries();
        while (now_ < target) {
            if (reset_ || stopped_) { now_ = target; break; }
            if (now_ < origin_) { now_ = std::min(target, origin_); continue; }
            // Never more than a frame, so that what it is sent is there in time.
            const uint64_t stop = std::min<uint64_t>(target, now_ + CYCLES_PER_LINE_SAMPLE / 2);
            try {
                core_.run_cycles(stop - now_);
            } catch (const std::exception &) { stopped_ = true; ++faults_; }
            now_ = std::max(now_ + 1, origin_ + core_.cycle_count());
            exchange();
        }
        return unsigned(core_.timer_expiries() - before);
    }
    const courier::C5xCore &core() const { return core_; }
    uint64_t faults() const { return faults_; }

private:
    IsdnController &isdn_;
    AttentionDetector &attention_;
    courier::C5xCore core_;
    uint64_t now_ = 0, origin_ = 0, faults_ = 0;
    bool reset_ = true, nmi_ = false, stopped_ = false;

    void restart() {
        core_.reset();
        stopped_ = false;
        core_.configure_line_frame_interrupt(5, 0xffff);
        core_.drop_g711_tx(core_.g711_tx().size());
        core_.drop_g711_rx_tail(core_.g711_rx_pending());
        const uint8_t idle[] = {0xff, 0xff};
        core_.queue_g711_rx(idle, 2);
        origin_ = now_;
    }
    void exchange() {
        const auto &out = core_.g711_tx();
        size_t i = 0;
        for (; i + 2 <= out.size(); i += 2) {
            uint8_t slots[] = {out[i], out[i + 1]};
            isdn_.exchange(slots);
            core_.queue_g711_rx(slots, 2);
        }
        if (i) core_.drop_g711_tx(i);
    }
};

// AMD's Am29F400AT, 512 KB. Programming and erasing take no time here.
class SectorFlash {
public:
    static constexpr uint32_t SIZE = 0x80000;
    // Leaves out the settings, from 78000 up.
    uint64_t changes = 0;
    // Of the lower chip the processor only sees what is above the RAM.
    explicit SectorFlash(uint8_t *data, uint32_t first = 0, uint32_t settings = 0x78000) : data_(data), first_(first), settings_(settings) {}
    void reset() { step_ = 0; identify_ = program_ = erase_ = false; }
    bool array() const { return !identify_; }
    uint8_t read(uint32_t a) const {
        static constexpr uint8_t identity[] = {0x01, 0x00, 0x23, 0x22};
        return identity[a & 3];
    }
    void write(uint32_t a, uint16_t v, uint16_t mask, bool enabled) {
        a &= SIZE - 2;
        const uint8_t c = uint8_t(v);
        const uint32_t where = a & 0xffff;
        if (program_) {
            program_ = false;
            if (!enabled) return;
            v |= uint16_t(~mask);
            data_[a] &= uint8_t(v);
            data_[a + 1] &= uint8_t(v >> 8);
            changes += a < settings_;
            return;
        }
        if (step_ == 2) {
            step_ = 0;
            if (erase_ && (c == 0x30 || c == 0x10)) {
                erase_ = false;
                if (enabled) erase(a, c == 0x10);
            } else if (c == 0x80) erase_ = true;
            else { erase_ = false; identify_ = c == 0x90; program_ = c == 0xa0; }
            return;
        }
        if (c == 0xaa && where == 0xaaaa) step_ = 1;
        else if (c == 0x55 && where == 0x5554 && step_ == 1) step_ = 2;
        else { step_ = 0; if (c == 0xf0) identify_ = erase_ = false; }
    }

private:
    uint8_t *data_;
    uint32_t first_, settings_;
    int step_ = 0;
    bool identify_ = false, program_ = false, erase_ = false;
    void erase(uint32_t a, bool whole) {
        static constexpr uint32_t starts[] = {0, 0x10000, 0x20000, 0x30000, 0x40000, 0x50000, 0x60000, 0x70000, 0x78000, 0x7a000, 0x7c000, SIZE};
        const uint32_t *end = std::upper_bound(starts, starts + 11, a);
        if (whole) std::fill(data_ + first_, data_ + SIZE, uint8_t(0xff));
        else std::fill(data_ + end[-1], data_ + end[0], uint8_t(0xff));
        changes += whole || a < settings_;
    }
};

class Imodem {
public:
    static constexpr uint32_t CLOCK = 25000000;
    // The firmware's part of the flash, from 40000 to the end.
    static constexpr uint32_t ROM_BASE = 0x40000, ROM_SIZE = 0xc0000, CHIP = 0x80000;
    static constexpr size_t BUFFER = 4096;

    Imodem(const uint8_t *rom, const uint8_t *dsp_rom) : cpu(*this), memory(0x100000), attention(CLOCK), uart(CLOCK), other_uart(CLOCK), dsp(dsp_rom, isdn, attention) {
        std::memcpy(memory.data() + ROM_BASE, rom, ROM_SIZE);
        line.format(double(CLOCK) / 9600, 8, 'N', 1);
        reset();
    }

    // --- What the processor sees ---
    uint8_t read8(uint32_t a) {
        if (a >= 0x100000) return 0xff;
        if (a >= ROM_BASE) { const SectorFlash &chip = a >= CHIP ? flash : lower; if (!chip.array()) return chip.read(a); }
        return memory[a];
    }
    uint16_t read16(uint32_t a) { return uint16_t(read8(a) | read8(a + 1) << 8); }
    void write8(uint32_t a, uint8_t v) {
        if (a < ROM_BASE) memory[a] = v;
        else if (a < 0x100000) (a >= CHIP ? flash : lower).write(a, uint16_t(a & 1 ? v << 8 : v), a & 1 ? 0xff00 : 0xff, writable());
    }
    void write16(uint32_t a, uint16_t v) {
        if (a >= ROM_BASE && a < 0xfffff && !(a & 1)) { (a >= CHIP ? flash : lower).write(a, v, 0xffff, writable()); return; }
        write8(a, uint8_t(v));
        write8(a + 1, uint8_t(v >> 8));
    }
    // P2.7 low is the programming voltage for Intel's chips. With AMD's the firmware does without.
    bool writable() const { return true; }

    uint16_t in(uint16_t port, int size) {
        settle();
        const uint16_t v = port_read(port);
        const uint16_t w = size == 1 ? v : uint16_t(v | port_read(uint16_t(port + 1)) << 8);
        update();
        return w;
    }
    void out(uint16_t port, uint16_t v, int size) {
        settle();
        // The 386EX's own registers are a word where the code writes a word.
        port_write(port, uint8_t(v));
        if (size == 2) port_write(uint16_t(port + 1), uint8_t(v >> 8));
        update();
    }
    uint8_t port_read(uint16_t port) {
        // The ASIC's finding is in the way of the signal processor's until read.
        if (found && port == 0x60) { found = !(attention.status & AttentionDetector::NEW_SPEED); return attention.status; }
        if (found && port == 0x62) { found = false; return attention.kind; }
        if (Mailbox::cpu_port(port)) return dsp.mailbox.cpu_read(port);
        if (IsdnController::port(port)) return isdn.read(port);
        if (InterruptPair::port(port)) return interrupts.read(port);
        if ((port & ~3) == 0xf040) return counters.read(port, now);
        if ((port & ~7) == 0xf8f8) return uart.read(port);
        if ((port & ~7) == 0xf4f8) return other_uart.read(port);
        if (Dma::port(port)) return dma.read(port);
        if ((port & 0xff00) == 0xf800) return pins[port & 0xff];
        switch (port) {
        case 0x00: return uint8_t(0x33 | (latch[0] & 0xc4));
        // Two option switches. With bit 6 high it takes no commands, and with bit 4
        // high it starts from AT&F0 and not from what is stored.
        case 0x12: return uint8_t((latch[0x12] & ~0x50) | (switches & 1 ? 0 : 0x40) | (switches & 2 ? 0 : 0x10));
        // The external modem's case joins bit 3 to bit 6.
        case 0x14: return uint8_t((latch[0x14] & ~0x40) | (latch[0x14] & 0x08 ? 0x40 : 0));
        default: return port < sizeof latch ? latch[port] : 0;
        }
    }
    void port_write(uint16_t port, uint8_t v) {
        if (Mailbox::cpu_port(port)) { dsp.mailbox.cpu_write(port, v); return; }
        if (IsdnController::port(port)) { isdn.write(port, v); return; }
        if (InterruptPair::port(port)) { interrupts.write(port, v); return; }
        if ((port & ~3) == 0xf040) { counters.write(port, v, now); return; }
        if ((port & ~7) == 0xf8f8) {
            const int byte = uart.write(port, v, now);
            if (byte >= 0 && from_modem.size() < BUFFER) from_modem.push_back(uint8_t(byte));
            return;
        }
        if ((port & ~7) == 0xf4f8) { other_uart.write(port, v, now); return; }
        if (Dma::port(port)) { dma.write(port, v); transfer(now); return; }
        if ((port & 0xff00) == 0xf800) {
            pins[port & 0xff] = v;
            if (port == 0xf804 || port == 0xf805) counters.prescale(pins[4] | pins[5] << 8, now);
            // SIOCFG: the channel's clock is half the processor's, or a crystal's.
            if (port == 0xf836) uart.clock(v & 2 ? CLOCK / 2.0 : 3686400.0);
            if (port == 0xf862) dsp_pins();
            return;
        }
        if (port == 0x100) panel = v;
        if (port >= sizeof latch) return;
        if (port == 0 && (v & ~latch[0] & 0x40)) watchdog = now + CLOCK * 3ull / 2;
        latch[port] = v;
        if (port == 0x12) dsp_pins();
    }
    // P1.7 is the signal processor's reset and the ASIC's bit 3 its NMI, both low.
    void dsp_pins() { dsp.pins(!(pins[0x62] & 0x80), !(latch[0x12] & 0x08)); }

    // --- Time ---
    void catch_up() {
        // INT6 is the signal processor's timer output. 40.32 MHz to 25 is 1008 to 625.
        if (dsp.advance(now / 625 * 1008 + now % 625 * 1008 / 625)) interrupts.pulse(13);
    }
    void line_changed(uint64_t at) { attention.line(line.level(), at); uart.line(line.level() || attention.armed(), at); }
    // The firmware can be a little too long over the signal processor's interrupt,
    // which comes before the serial channel's, for 115200 bit/s without a pause.
    // So that nothing is lost, a character waits until the last has been read.
    bool feed(uint64_t at) {
        if (line.busy() || to_modem.empty() || uart.unread()) return false;
        line.send(to_modem.front(), at);
        to_modem.pop_front();
        return true;
    }
    void settle() {
        if (feed(now)) line_changed(now);
        while (line.next() <= now) {
            const uint64_t at = line.next();
            uart.advance(at);
            transfer(at);
            noticed(at);
            line.advance();
            feed(at);
            line_changed(at);
        }
        uart.advance(now);
        transfer(now);
        noticed(now);
        other_uart.advance(now);
        const unsigned round = counters.advance(now);
        if (round & 1) interrupts.pulse(0);
        if (round & 2) interrupts.pulse(10);
        if (round & 4) interrupts.pulse(11);
        catch_up();
    }
    // Its serial channel is the only thing that DMA is for.
    void transfer(uint64_t at) {
        if (dma.ready(1) && uart.unread()) write8(dma.next(1), uart.read(0));
        while (dma.ready(0) && !uart.full()) {
            const int byte = uart.write(0, read8(dma.next(0)), at);
            if (byte < 0) break;
            if (from_modem.size() < BUFFER) from_modem.push_back(uint8_t(byte));
        }
    }
    void noticed(uint64_t at) {
        if (attention.advance(at)) nmi = found = true;
        for (; !attention.characters.empty(); attention.characters.pop_front())
            if (!(latch[0x0c] & 0x20) && from_modem.size() < BUFFER) from_modem.push_back(attention.characters.front());
    }
    void update() {
        interrupts.line(3, uart.interrupting());
        interrupts.line(12, dma.interrupting());
        interrupts.line(14, isdn.interrupting());
        next_event = std::min({line.next(), attention.next(), uart.next(), other_uart.next(), counters.next(), watchdog, now + SLICE});
    }
    void run(uint64_t cycles) {
        const uint64_t end = due += cycles;
        settle();
        update();
        while (now < end) {
            if (now >= next_event) {
                if (now >= watchdog) { ++barks; reset(); }
                settle();
                update();
            }
            if (nmi && !cpu.shadow) { nmi = false; ++taken[2]; cpu.interrupt(2); }
            else if (interrupts.pending() && (cpu.f & cpu.IF) && !cpu.shadow) {
                const unsigned vector = interrupts.acknowledge();
                ++taken[vector & 0xff];
                cpu.interrupt(vector);
            }
            if (cpu.halted) { now = std::max(now + 1, std::min(next_event, end)); continue; }
            now += cpu.step();
            ++instructions;
        }
    }
    void reset() {
        std::fill(memory.begin(), memory.begin() + ROM_BASE, uint8_t(0));
        std::memset(latch, 0xff, sizeof latch);
        latch[0] = 0;
        std::memset(pins, 0, sizeof pins);
        pins[0x6a] = 0xff;
        panel = 0;
        watchdog = NEVER;
        flash.reset();
        lower.reset();
        interrupts.reset();
        counters.reset(now);
        dma.reset();
        uart.reset();
        attention.reset();
        nmi = found = false;
        other_uart.reset();
        isdn.reset();
        dsp.pins(true, false);
        dsp.mailbox.reset();
        to_modem.clear();
        cpu.reset();
        // The start of the flash, F8000 up, has not been read from any modem: an
        // update leaves it alone. Without it, begin where the updates do.
        if (memory[0xffff0] == 0xff) { cpu.s[cpu.CS] = 0x4030; cpu.ip = 0; }
        signals_changed();
        line_changed(now);
    }
    // RTS is on CTS: with AT&R2 the firmware sends only while that is 1. DTR is on DSR
    // or DCD, which of the two being a setting of the firmware's: it counts S25 down
    // while that is 0.
    void signals_changed() { uart.inputs(uint8_t((signals & 2 ? 0x10 : 0) | (signals & 1 ? 0xa0 : 0))); }

    static constexpr uint32_t SLICE = 320; // about 13 us
    I386<Imodem> cpu;
    std::vector<uint8_t> memory;
    SectorFlash flash{memory.data() + CHIP}, lower{memory.data(), ROM_BASE, SectorFlash::SIZE};
    InterruptPair interrupts;
    Counters counters;
    Dma dma;
    AttentionDetector attention;
    Uart uart, other_uart;
    SerialLine line;
    IsdnController isdn;
    DigitalProcessor dsp;
    uint8_t latch[0x60]{}, pins[0x100]{}, panel = 0;
    unsigned signals = 0, switches = 3;
    bool nmi = false, found = false;
    uint64_t now = 0, due = 0, next_event = 0, watchdog = NEVER, instructions = 0, barks = 0, taken[256]{};
    std::deque<uint8_t> to_modem, from_modem;
};

} // namespace courier_board
