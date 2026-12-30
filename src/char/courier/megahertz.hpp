/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the Megahertz cards' processor and what is around it.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The 3Com/Megahertz XJ5560 PC Card modem, whose firmware is TC and a number:
// one TMS320C5x that is controller and signal processor both, 512 KB of flash,
// a UART towards the PC and an AC01 codec. Worked out from what the firmware
// does to its ports; the code addresses below are TC110's, a flash page:address
// or a plain address in program RAM.
//
// The XJ1560 before it, whose firmware is TB01R, is the same but for its clock and
// half the flash.
//
// Program 0000-7fff is RAM, and 8000-ffff the flash page that port 806f holds.
// Data space reaches the same RAM: 1:8002 copies code to data 1000 and jumps to
// program 1000, and the echo canceller's filters are written and run that way.
// The processor's own mask ROM shows at 0000-0fff once PMST's MP/MC is cleared.
// The card's has not been dumped, but the early 3453B Courier's is its library:
// each routine that the card's firmware calls there starts at that very address.
#pragma once

#include "amd_flash.hpp"
#include "c5x_core.h"
#include "dsp.hpp"
#include "phone_cable.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <stdexcept>
#include <vector>

namespace courier_board {

class Megahertz : public Telephone {
public:
    static constexpr size_t PAGE = 0x8000;
    static constexpr uint32_t SETTINGS_SIZE = 0x2000;
    struct Card {
        const AmdFlash::Part &flash;
        uint32_t settings; // they have a block of the flash to themselves
        // The codec clock's rows (2a57) give exactly three times each V.34 symbol
        // rate from this. That the processor runs at it too is an assumption, but
        // ATI7 has twice this for "Clock Freq": 92.0 and 96.0 MHz.
        uint32_t clock_hz;
    };
    static constexpr Card XJ5560{AmdFlash::F400_BOTTOM, 0x6000, 46'080'000};
    static constexpr Card XJ1560{AmdFlash::F200_TOP, 0x3a000, 48'000'000}; // 1:ee94
    const Card &card;

    std::deque<uint8_t> from_host, to_host;
    std::vector<uint8_t> flash; // low byte first
    uint64_t firmware_changes = 0; // writes to the flash but for the settings
    bool ringing = false;
    // What is in the socket for a cellular telephone. The card's sound then goes
    // that way, with its relay to the telephone line open.
    void plug_cable(uint32_t id) { cable_.plug(id); cable_moved_ = true; }
    void unplug_cable() { cable_moved_ |= cable_.present; cable_.unplug(); }

    // `rom` is the 3453B's, of which this takes the first 4K words. Without it
    // the core fetches the RAM there, where the firmware keeps a copy of the
    // vectors. That does for commands but not for calls.
    Megahertz(const Card &which, std::vector<uint8_t> image, const std::vector<uint16_t> &rom = {})
        : card(which), flash(std::move(image)), chip_(card.flash, flash.data()), core_(courier::C5xCore::Model::C52) {
        if (flash.size() != card.flash.size) throw std::invalid_argument("not the size of the card's flash");
        if (!rom.empty()) {
            if (rom.size() < 0x1000) throw std::invalid_argument("the mask ROM is 4K words");
            core_.load_rom(rom.data(), 0x1000);
        }
        core_.configure_rom_codec(true);
        core_.set_mpmc_pin(1);
        core_.set_shared_window(0x0800, 0x7fff); // below it data is on the chip
        core_.set_io_callbacks([this](uint16_t port) { return read(port); },
                               [this](uint16_t port, uint16_t v) { write(port, v); });
        core_.set_program_write_callback(0x8000, [this](uint16_t a, uint16_t v) { program(a, v); });
        reset();
    }
    Megahertz(const Megahertz &) = delete;

    void reset() {
        chip_.reset();
        uart_ = {};
        clock_ = {};
        interrupt_ = false;
        core_.reset();
        core_.configure_line_frame_interrupt(5, 0xffff);
        core_.set_line_input_rate(LINE_RATE * courier_cycle_, 4, false);
        core_.clear_line_tx();
        transmit_ = monitor_ = {};
        latch_ = {};
        latch_[9] = 0x08; // on hook
        latch_[15] = 0x20;
        int16_t none;
        core_.take_monitor(&none, 0);
        next_line_ = cycles_per_line_ / 2;
        page_ = 0;
        show();
        // Page 0's first instructions clear 0000-7fff, so they run up here.
        core_.set_pc(0x8000);
    }

    // The PC's side of the UART. `format` is a 16550's line control register.
    void set_line(unsigned bps, uint8_t format) {
        uart_.divisor = uint16_t(std::clamp(115200u / std::max(bps, 1u), 1u, 0xffffu));
        uart_.control = uint16_t((uart_.control & 0x80) | (format & 0x7f));
        uart_.changes |= CHANGE_LINE;
    }
    void set_lines(bool dtr, bool rts) {
        const uint16_t now = uint16_t((dtr ? DTR : 0) | (rts ? RTS : 0));
        const uint16_t changed = (uart_.lines ^ now) & (DTR | RTS);
        if (!changed) return;
        uart_.lines = uint16_t((uart_.lines & ~(DTR | RTS)) | now | changed >> 4);
        uart_.events |= EVENT_LINES;
    }

    // Run to `target` in the processor's clock.
    void advance(uint64_t target) {
        while (core_.cycle_count() < target) {
            serve_uart();
            // An interrupt is the edge of any event. The handler (1124) reads the
            // events until there are none, so the next one makes an edge again.
            if ((events() || cable_moved_) && !interrupt_) {
                interrupt_ = true;
                core_.interrupt(INT2);
            }
            core_.run_cycles(std::min<uint64_t>(target - core_.cycle_count(), SLICE));
            collect();
            while (core_.cycle_count() >= next_line_) line_sample();
        }
    }

    bool clear_to_send() const { return uart_.modem & 0x02; } // the firmware's RTS is the PC's CTS
    bool off_hook() const { return !(latch_[9] & 0x08); } // port 8059, low to close the relay
    // As a 16550's modem control register, seen from the other end.
    bool data_set_ready() const { return uart_.modem & 0x01; }
    bool carrier() const { return uart_.modem & 0x08; }
    double sample_rate() const { return double(core_.codec_sample_rate_millihz()) / 1000 / courier_cycle_; }
    const courier::C5xCore &core() const { return core_; }
    unsigned page() const { return page_; }

private:
    static constexpr unsigned INT2 = 1; // its bit in IFR and IMR
    static constexpr unsigned SLICE = 500;
    static constexpr size_t FIFO = 16;
    const unsigned cycles_per_line_ = card.clock_hz / LINE_RATE;
    // The core's codec and the resampler reckon in the Courier's 40.32 MHz.
    const double courier_cycle_ = 40'320'000.0 / card.clock_hz;
    // The Courier's, which has the same codec; the card's has not been measured.
    static constexpr double TRANSMIT_LOSS = 0.2692;
    // Port 805b, as the handler takes its bits apart (114e-11bb).
    enum : uint16_t { EVENT_RECEIVED = 0x01, EVENT_SENT = 0x02, EVENT_LINES = 0x08, EVENT_CHANGE = 0x80 };
    enum : uint16_t { CHANGE_LINE = 0x01 }; // port 805c: the PC's line control or divisor
    // Port 8056: RTS and DTR arrive as a 16550's CTS and DCD, their changes in
    // the low four bits (1677-1693). The ring detector is on DSR's (16ac), for
    // which the firmware has no other use.
    enum : uint16_t { RTS = 0x10, RING = 0x20, DTR = 0x80 };

    struct Uart {
        // The firmware starts it at 2400 bit/s (0:c27a) and reads back what the
        // PC has set since.
        uint16_t divisor = 48, enable = 0, control = 0, modem = 0, scratch = 0;
        uint16_t lines = 0, events = 0, changes = 0;
        bool sent = false;
        std::deque<uint8_t> received, sending;
        uint64_t next_in = 0, next_out = 0;
    } uart_;
    struct Clock { uint16_t high = 0, low = 0, part = 0, of = 0; } clock_;

    PhoneCable cable_;
    // Port 805f bit 2. It comes with the UART's interrupt, whose handler (1132) takes it
    // back with 8058 bit 5 and has the socket looked at (19bc).
    bool cable_moved_ = false;
    AmdFlash chip_;
    courier::C5xCore core_;
    std::array<uint16_t, 0x20> latch_{}; // ports 8050-806f
    unsigned page_ = 0;
    bool interrupt_ = false;
    Resampler transmit_, monitor_;
    uint64_t next_line_ = 0;
    double spacing_ = courier::AC01_POWERUP_FRAME_PERIOD_CYCLES;

    void collect() {
        const auto &sent = core_.line_tx_samples();
        int16_t heard[64];
        const size_t n = std::min(core_.take_monitor(heard, 64), sent.size());
        if (!n) return;
        const auto codec = core_.codec_state();
        spacing_ = codec.frame_period;
        const double latest = double(codec.line_frame_next_cycle) - spacing_;
        for (size_t i = 0; i < n; ++i) {
            const double when = (latest - spacing_ * double(n - 1 - i)) * courier_cycle_;
            transmit_.put(when, int16_t(sent[i]));
            monitor_.put(when, heard[i]);
        }
        core_.clear_line_tx();
    }
    void line_sample() {
        next_line_ += cycles_per_line_;
        const int16_t sent = transmit_.take(spacing_ * courier_cycle_), heard = monitor_.take(spacing_ * courier_cycle_);
        push(line_out, off_hook() || on_phone() ? int16_t(std::lround(sent * TRANSMIT_LOSS)) : int16_t(0));
        push(speaker_out, latch_[15] & 0x20 ? int16_t(0) : heard); // port 805f, low for sound
        // Ringing current is 20 cycles a second.
        const bool high = ringing && core_.cycle_count() / (card.clock_hz / 40) % 2;
        if (high != bool(uart_.lines & RING)) {
            uart_.lines = uint16_t((uart_.lines ^ RING) | RING >> 4);
            uart_.events |= EVENT_LINES;
        }
        int16_t in = 0;
        if (!line_in.empty()) { in = line_in.front(); line_in.pop_front(); }
        // As the Courier's. A telephone's microphone and earpiece are apart.
        core_.set_hybrid_return(off_hook() ? 26 : on_phone() ? 0 : 256, 0);
        const uint16_t word = uint16_t(in);
        core_.queue_line_rx(&word, 1);
    }

    // The factory's test cable, 0C 0A 0D, leaves the card on the telephone line.
    bool on_phone() const { return cable_.present && cable_.data[0xfd] != 0x0c; }
    // The EEPROM's clock is port 8058 bit 6 and its data 805f bit 7, which the card
    // lets go of with bit 4.
    bool cable_data() const { return latch_[15] & 0x90; }

    static void push(std::deque<int16_t> &q, int16_t v) {
        q.push_back(v);
        if (q.size() > LINE_RATE) q.pop_front();
    }

    void select(unsigned page) {
        const unsigned was = page_;
        page_ = page % unsigned(flash.size() / (PAGE * 2));
        if (page_ != was) show();
    }
    // What the flash gives at 8000-ffff: the page or its identity. The firmware changes
    // pages thousands of times a second, so each is kept as the core takes it.
    void show() {
        const uint32_t base = uint32_t(page_ * PAGE);
        shown_ = chip_.array();
        if (!shown_) {
            std::vector<uint16_t> words(PAGE);
            for (uint32_t i = 0; i < PAGE; ++i) words[i] = chip_.read(base + i);
            core_.load_program(words.data(), PAGE, 0x8000);
            return;
        }
        if (!(ready_pages_ >> page_ & 1)) {
            pages_.resize(flash.size() / 2);
            for (uint32_t a = base; a < base + PAGE; ++a) pages_[a] = uint16_t(flash[a * 2] | flash[a * 2 + 1] << 8);
            ready_pages_ |= 1u << page_;
        }
        core_.load_program(&pages_[base], PAGE, 0x8000);
    }
    void program(uint16_t address, uint16_t v) {
        const uint32_t word = uint32_t(page_ * PAGE + address - 0x8000);
        const uint64_t before = chip_.changes;
        chip_.write(word, v);
        const bool changed = chip_.changes != before;
        if (changed && (word * 2 < card.settings || word * 2 >= card.settings + SETTINGS_SIZE)) ++firmware_changes;
        if (changed) ready_pages_ = 0; // an erasure can be of them all
        if (changed || chip_.array() != shown_) show();
    }
    std::vector<uint16_t> pages_;
    unsigned ready_pages_ = 0; // a bit for each page
    bool shown_ = false;

    uint64_t character() const {
        const unsigned bits = 7 + (uart_.control & 3) + (uart_.control & 4 ? 1 : 0) + (uart_.control & 8 ? 1 : 0);
        return uint64_t(card.clock_hz) * bits * std::max<uint16_t>(uart_.divisor, 1) / 115200;
    }
    // One character each way in every character's time.
    void serve_uart() {
        const uint64_t now = core_.cycle_count();
        if (!from_host.empty() && now >= uart_.next_in && uart_.received.size() < FIFO) {
            uart_.received.push_back(from_host.front());
            from_host.pop_front();
            uart_.next_in = now + character();
        }
        if (!uart_.sending.empty() && now >= uart_.next_out) {
            to_host.push_back(uart_.sending.front());
            uart_.sending.pop_front();
            uart_.next_out = now + character();
            if (uart_.sending.empty()) uart_.sent = true;
        }
    }
    uint16_t events() const {
        return uint16_t(uart_.events | (!uart_.received.empty() && (uart_.enable & 1) ? EVENT_RECEIVED : 0)
                        | (uart_.sent && (uart_.enable & 2) ? EVENT_SENT : 0)
                        | (uart_.changes & latch_[12] ? EVENT_CHANGE : 0));
    }

    uint16_t read(uint16_t port) {
        const uint16_t value = read_port(port);
        if (!events() && !cable_moved_) interrupt_ = false;
        return value;
    }
    uint16_t read_port(uint16_t port) {
        if (port < 0x8050 || port > 0x806f) return 0xffff;
        const bool latch = uart_.control & 0x80;
        switch (port) {
        case 0x8050: {
            if (latch) return uart_.divisor & 0xff;
            if (uart_.received.empty()) return 0;
            const uint8_t c = uart_.received.front();
            uart_.received.pop_front();
            return c;
        }
        case 0x8051: return latch ? uart_.divisor >> 8 : uart_.enable;
        case 0x8052: // reading this takes the transmitter's interrupt back (1343, 1605)
            if (!uart_.received.empty() && (uart_.enable & 1)) return 0x04;
            if (uart_.sent && (uart_.enable & 2)) { uart_.sent = false; return 0x02; }
            return 0x01;
        case 0x8053: return uart_.control;
        case 0x8054: return uart_.modem;
        case 0x8055: return uint16_t((uart_.received.empty() ? 0 : 0x01) | (uart_.sending.empty() ? 0x60 : 0));
        case 0x8056: { const uint16_t v = uart_.lines; uart_.lines &= 0xf0; return v; } // the changes until read
        case 0x8057: return uart_.scratch;
        // Bit 0 is line current, by which 0:8500 and others tell a line is there. Bit 6
        // is what a telephone says on its cable, and high while it is silent.
        case 0x8059: return cable_.present ? 0x41 : 0x01;
        case 0x805b: { const uint16_t v = events(); uart_.events = 0; return v; }
        case 0x805c: { const uint16_t v = uart_.changes; uart_.changes = 0; return v; } // written, a mask
        case 0x805f: return uint16_t((cable_.present ? 0 : 0x40) | (cable_data() && cable_.out() ? 0x80 : 0) | (cable_moved_ ? 0x04 : 0)); // bit 6 is low with a cable in (0:c241)
        default: return latch_[port - 0x8050];
        }
    }

    void write(uint16_t port, uint16_t v) {
        if (port < 0x8050 || port > 0x806f) return;
        latch_[port - 0x8050] = v;
        v &= 0xff;
        const bool latch = uart_.control & 0x80;
        switch (port) {
        case 0x8050:
            if (latch) uart_.divisor = uint16_t((uart_.divisor & 0xff00) | v);
            else {
                if (uart_.sending.empty()) uart_.next_out = std::max(uart_.next_out, core_.cycle_count() + character());
                uart_.sending.push_back(uint8_t(v));
                uart_.sent = false;
            }
            break;
        case 0x8051:
            if (latch) uart_.divisor = uint16_t((uart_.divisor & 0xff) | v << 8);
            else {
                if ((v & 2) && !(uart_.enable & 2) && uart_.sending.empty()) uart_.sent = true;
                uart_.enable = v;
            }
            break;
        case 0x8053: uart_.control = v; break;
        case 0x8054: uart_.modem = v; break;
        case 0x8057: uart_.scratch = v; break;
        // The codec's clock, as the Courier's ASIC takes it on ports 68 and 69:
        // the oscillator over (low - 1) + part / (of + 1). 8064 is written last.
        case 0x8065: clock_.low = v; break;
        case 0x8066: clock_.part = v; break;
        case 0x8067: clock_.of = v; break;
        case 0x8064: clock_.high = v; codec_clock(); break;
        case 0x8058:
            if (v & 0x20) cable_moved_ = false;
            [[fallthrough]];
        case 0x805f: cable_.pins(latch_[8] & 0x40, cable_data()); break;
        case 0x806f: select(v); break;
        default: break;
        }
        if (!events() && !cable_moved_) interrupt_ = false;
    }
    void codec_clock() {
        if (clock_.low < 2) return;
        const double divisor = clock_.low - 1 + double(clock_.part) / (clock_.of + 1);
        // The core takes the codec's clock against the Courier's 40.32 MHz.
        core_.set_codec_mclk(uint32_t(40'320'000 / divisor + 0.5));
    }
};

} // namespace courier_board
