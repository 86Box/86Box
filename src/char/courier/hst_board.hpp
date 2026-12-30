/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the 1991 HST model's board.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The Courier HST Dual Standard of 1991: an 80188, a TMS320C25 with its codec, and an
// 80451 that has the serial port, the switches, the relays, the lamps and the settings.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <vector>

#include "dsp.hpp"
#include "eb186.hpp"
#include "hst_codec.hpp"
#include "i186.hpp"
#include "modem.hpp"

namespace courier_board {

// The 80451. Nobody has read its program, so this is what the 80188's needs of it. They
// exchange bytes, each data or control. A control byte from 80h up is one pin: its port,
// its bit, and whether it is high. Either has a copy of the other's pins (0:10bd).
class IoProcessor {
public:
    struct Format { uint32_t baud = 9600; int data = 8; char parity = 'N'; int stop = 1; };
    static constexpr size_t SETTINGS = 512;

    std::deque<uint8_t> from_host, to_host;
    // And the eight bytes that it has of its own: its program's checksum and version.
    std::array<uint8_t, SETTINGS + 8> settings;
    Format host;

    IoProcessor() { settings.fill(0xff); }

    void reset() {
        std::fill(std::begin(out_), std::end(out_), uint8_t(0xff));
        up_.clear();
        out_line_.clear();
        mode_ = 0;
        found_ = 0;
        writing_ = 0;
        paused_ = drain_ = drained_ = started_ = dtr_told_ = follows_rts_ = false;
        escape_ = 0;
    }
    // --- The 80188's side ---
    // Port 81h: bit 0 it takes nothing, bit 1 it has a byte, bit 2 it takes no data.
    uint8_t status() const { return uint8_t((up_.empty() ? 0 : 2) | (out_line_.size() >= 32 ? 4 : 0)); }
    bool data_waits() const { return !up_.empty() && up_.front() > 0xff; }
    uint8_t read() {
        if (up_.empty()) return 0xff;
        const uint8_t v = uint8_t(up_.front());
        up_.pop_front();
        return v;
    }
    void write(uint8_t v, bool control) {
        if (!control) { data(v); return; }
        if (argument_) { registers_[argument_ & 7] = v; argument_ = 0; return; }
        if (trace) std::fprintf(stderr, "[%02x]", v);
        if (v >= 0xf0) { nibble(v & 1); return; }
        if (v >= 0x80) {
            uint8_t &port = out_[v >> 4 & 7];
            const uint8_t bit = uint8_t(1 << (v >> 1 & 7));
            port = uint8_t(v & 1 ? port | bit : port & ~bit);
            if (v == 0xe3) to_line(registers_[5]); // XOFF, S23
            if (v == 0xe2) to_line(registers_[4]); // XON, S22
            return;
        }
        switch (v) {
        case 0x01: { // The 80188 has started, as it also does for ATZ. What it believes of the pins before it is told (0:043e):
            static constexpr uint8_t FIRST[] = {0x45, 0x7f, 0xff, 0xff, 0xbf, 0xff, 0xff};
            std::copy(std::begin(FIRST), std::end(FIRST), told_);
            started_ = true;
            dtr_told_ = false;
            for (int port = 0; port < 7; ++port) for (int bit = 0; bit < 8; ++bit) report(port, bit);
            dtr(dtr_);
            say(0x01);
            break;
        }
        case 0x0c: case 0x0d: case 0x0e: case 0x0f: line_.data = v & 3 ? 7 : 8; line_.parity = "NMOE"[v & 3]; break;
        case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27: argument_ = v; break;
        case 0x34: for (size_t i = 0; i < SETTINGS; ++i) say(settings[i], true); break;
        case 0x35: writing_ = SETTINGS; break;
        case 0x38: for (size_t i = SETTINGS; i < settings.size(); ++i) say(settings[i], true); break;
        case 0x74: case 0x75: follows_rts_ = v & 1; break; // &R2
        case 0x76: drain_ = true; break;
        case 0x7f: say(ringing_ || ring_seen_ ? 0x3f : 0x3e); ring_seen_ = false; break; // was that a ring?
        case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: flow_ = v; break;
        case 0x31: case 0x32: case 0x33: case 0x36: case 0x37: case 0x3c:
            if (v != mode_) found_ = 0;
            mode_ = v;
            escape_ = 0;
            if (v != 0x33) paused_ = false;
            break;
        default: if (v >= 0x10 && v < 0x10 + std::size(SPEEDS)) line_.baud = SPEEDS[v & 15]; // 1Fh is something else, now and then
        }
    }
    // --- The world's ---
    bool pin(int port, int bit) const { return out_[port] >> bit & 1; }
    void input(int port, int bit, bool high) {
        in_[port] = uint8_t((in_[port] & ~(1 << bit)) | int(high) << bit);
        if (started_) report(port, bit);
    }
    void dtr(bool on) {
        dtr_ = on;
        if (started_ && on != dtr_told_) { dtr_told_ = on; say(on ? 0x21 : 0x20); }
    }
    void rts(bool on) { rts_ = on; }
    void ring(bool on) {
        if (on == ringing_) return;
        ringing_ = on;
        if (on) ring_seen_ = true;
        say(on ? 0x28 : 0x29);
    }
    bool echoes() const { return pin(4, 0); }

    // Let `seconds` pass.
    void advance(double seconds) {
        time_ += seconds;
        // To the computer, at the speed that the 80188 has set or that was found.
        const bool held = paused_ || (follows_rts_ && !rts_ && (mode_ == 0x33 || mode_ == 0x3c));
        while (!out_line_.empty() && !held && time_ >= sent_until_) {
            sent_until_ = std::max(sent_until_, time_ - seconds) + frame(line_);
            const int heard = through(out_line_.front(), line_, host);
            out_line_.pop_front();
            if (heard >= 0 && to_host.size() < 4096) to_host.push_back(uint8_t(heard));
        }
        if (out_line_.empty() && time_ >= sent_until_ && up_.empty()) {
            if (drained_) { drained_ = false; say(0x33); }
            if (drain_) { drain_ = false; say(0x3a); }
        }
        if (mode_ == 0x37) return;
        // From it. Bytes do not wait on the line, or a computer that stops for CTS would
        // have stopped too late; more than one can come between two of the DSP's words.
        while (!from_host.empty() && time_ >= heard_until_) {
            heard_until_ = std::max(heard_until_, time_ - seconds) + frame(host);
            const uint8_t c = from_host.front();
            from_host.pop_front();
            hear(c);
        }
        // Three of S2, with S12 fiftieths of a second of nothing before and after.
        const double guard = registers_[6] / 50.0;
        if (escape_ == 3 && time_ - last_ >= guard) { escape_ = 0; say(0x35); }
    }

    bool trace = false; // says on stderr what they say to each other

private:
    static constexpr uint32_t SPEEDS[] = {110, 300, 600, 1200, 2400, 4800, 9600, 19200, 38400};
    std::deque<uint16_t> up_; // to the 80188; 100h with data
    std::deque<uint8_t> out_line_;
    std::array<uint8_t, SETTINGS> staging_{};
    Format line_;
    uint8_t in_[7]{0x45, 0x7f, 0xff, 0xff, 0xbf, 0xff, 0xff}, told_[7]{}, out_[8]{}, registers_[8]{43, 13, 10, 8, 17, 19, 50, 10}; // S2 S3 S4 S5 S22 S23 S12 S21
    uint8_t mode_ = 0, argument_ = 0, flow_ = 0x78, first_ = 0;
    int found_ = 0, escape_ = 0;
    size_t writing_ = 0;
    bool paused_ = false, drain_ = false, drained_ = false, started_ = false, dtr_ = false, dtr_told_ = false, ringing_ = false, ring_seen_ = false;
    bool rts_ = false, follows_rts_ = false;
    double time_ = 0, sent_until_ = 0, heard_until_ = 0, last_ = 0;
    // The line's own bits, for a call without a protocol.
    int sending_bits_ = 0, sending_at_ = 0, hearing_at_ = -1;
    unsigned sending_ = 0, hearing_ = 0;

    void say(uint8_t v, bool data = false) {
        if (trace && !data) std::fprintf(stderr, "<%02x>", v);
        up_.push_back(uint16_t(v | (data ? 0x100 : 0)));
    }
    void report(int port, int bit) {
        const uint8_t mask = uint8_t(1 << bit), high = in_[port] >> bit & 1;
        if (!((in_[port] ^ told_[port]) & mask)) return;
        told_[port] ^= mask;
        say(uint8_t(0x80 | port << 4 | bit << 1 | high));
    }
    void to_line(uint8_t v) { out_line_.push_back(v); }
    static int bits(const Format &f) { return 1 + f.data + (f.parity != 'N') + f.stop; }
    static double frame(const Format &f) { return double(bits(f)) / f.baud; }
    // A character on the wire, from its start bit on.
    static unsigned wire(uint8_t c, const Format &f) {
        unsigned v = c & ((1u << f.data) - 1), w = v << 1;
        int n = 1 + f.data;
        if (f.parity != 'N') {
            const bool odd = __builtin_parity(v);
            w |= unsigned(f.parity == 'M' ? 1 : f.parity == 'E' ? odd : f.parity == 'O' ? !odd : 0) << n++;
        }
        return w | ~0u << n;
    }
    // What one end hears of the other's, sampling at its own speed, with a parity bit
    // after seven as the eighth: -1 if nothing.
    static int through(uint8_t c, const Format &from, const Format &to) {
        const unsigned w = wire(c, from);
        const auto level = [&](double bit) { const int n = int(bit * from.baud / to.baud); return n > 31 || (w >> n & 1); };
        if (level(0.5)) return -1;
        unsigned v = 0;
        for (int i = 0; i < 8; ++i) v |= unsigned(level(i + 1.5)) << i;
        return int(v & (to.data + (to.parity != 'N') >= 8 ? 0xff : to.data == 7 ? 0x7f : (1u << to.data) - 1));
    }
    void data(uint8_t v) {
        if (writing_) {
            staging_[SETTINGS - writing_] = v;
            if (!--writing_) { std::copy(staging_.begin(), staging_.end(), settings.begin()); say(0x37); }
            return;
        }
        // Among the results a NUL asks to be told when they have gone.
        if (mode_ != 0x33 && mode_ != 0x3c && !v) { drained_ = true; return; }
        to_line(v);
    }
    void hear(uint8_t c) {
        if (mode_ == 0x31 && found_ < 3) { find(c); return; }
        const int heard = through(c, host, line_);
        if (heard < 0) return;
        const uint8_t v = uint8_t(heard);
        if (mode_ == 0x33 || mode_ == 0x3c) {
            if ((flow_ == 0x79 || flow_ == 0x7a) && ((v & 0x7f) == registers_[4] || (v & 0x7f) == registers_[5])) {
                paused_ = (v & 0x7f) == registers_[5];
                if (flow_ == 0x7a) return;
            }
            const double guard = registers_[6] / 50.0, gap = time_ - last_;
            const bool code = registers_[0] < 128 && (v & 0x7f) == registers_[0];
            escape_ = !code ? 0 : escape_ == 0 || escape_ == 3 ? gap >= guard : gap < guard ? escape_ + 1 : 1;
            last_ = time_;
            say(v, true);
            return;
        }
        if (mode_ != 0x31 && mode_ != 0x32) return;
        if (mode_ == 0x31 && echoes()) to_line(c);
        const uint8_t plain = v & 0x7f;
        if (mode_ == 0x32) { say(plain, true); return; }
        const bool end = plain == registers_[1];
        say(end ? 0 : plain, true);
        if (end) found_ = 0;
    }
    // Finds the speed and the parity from the A and T that every command begins with.
    void find(uint8_t c) {
        const uint8_t v = c & 0x7f, upper = v & 0x5f;
        if (upper == 'A') { found_ = 1; first_ = c; if (echoes()) to_line_as_host(c); return; }
        if (found_ != 1) return;
        found_ = 0;
        if (upper != 'T' && v != '/' && v != '>') return;
        for (size_t i = 0; i < std::size(SPEEDS); ++i) {
            if (std::abs(double(host.baud) / SPEEDS[i] - 1) > 0.03) continue;
            const bool a = wire(first_, host) >> 8 & 1, t = wire(c, host) >> 8 & 1;
            const bool known = upper == 'T' && (host.data == 7 || a || t);
            const int parity = !known ? 0 : a && t ? 1 : a ? 2 : t ? 3 : 0;
            line_ = {SPEEDS[i], parity ? 7 : 8, "NMOE"[parity], 1};
            say(uint8_t(0x0c + parity));
            say(uint8_t(0x10 + i));
            if (echoes()) to_line(c);
            if (upper != 'T') { say(v == '/' ? 0x31 : 0x32); mode_ = 0x32; return; }
            say(0x30);
            found_ = 3;
            return;
        }
    }
    void to_line_as_host(uint8_t c) { if (to_host.size() < 4096) to_host.push_back(c); }
    // Four times a bit of 600: what the DSP has heard, for what the computer sends.
    void nibble(bool level) {
        const double step = line_.baud / 2400.0;
        if (hearing_at_ < 0) { if (!level) { hearing_at_ = 0; hearing_ = 0; } }
        else ++hearing_at_;
        if (hearing_at_ >= 0) {
            const int before = int((hearing_at_ - 1) * step + 0.5), bit = int(hearing_at_ * step + 0.5);
            if (bit != before && bit > 0 && bit <= 9) {
                if (bit == 9) {
                    hearing_at_ = -1;
                    if (level) { const int v = through(uint8_t(hearing_), {line_.baud, 8, 'N', 1}, host); if (v >= 0) to_host.push_back(uint8_t(v)); }
                } else hearing_ |= unsigned(level) << (bit - 1);
            }
        }
        if (!sending_bits_ && !from_host.empty()) {
            sending_ = wire(from_host.front(), host);
            from_host.pop_front();
            sending_bits_ = bits(host);
            sending_at_ = 0;
        }
        bool mark = true;
        if (sending_bits_) {
            const int bit = int(sending_at_++ * step);
            if (bit >= sending_bits_) sending_bits_ = 0;
            else mark = sending_ >> bit & 1;
        }
        up_.push_back(mark ? 0x4f : 0x40);
    }
};

class HstBoard final : public courier_modem, private Telephone {
public:
    // Its reset stub sets UMCS and jumps to F000:02C0.
    static bool recognises(const uint8_t *rom, size_t size) {
        return size == COURIER_HST_ROM_SIZE && !std::memcmp(rom + 0xfff0, "\xfa\xba\xa0\xff\xb8\x3c\xf0\xef\xea\xc0\x02\x00\xf0", 13);
    }
    // The C25's program, low byte first. It starts with B 0020h.
    static bool dsp_recognises(const uint8_t *rom, size_t size) {
        return size == COURIER_HST_DSP_ROM_SIZE && !std::memcmp(rom, "\x80\xff\x20\x00", 4);
    }
    HstBoard(const uint8_t *rom, const uint8_t *dsp_rom, const uint8_t *settings) : cpu_(*this) {
        std::copy_n(rom, rom_.size(), rom_.begin());
        std::vector<uint8_t> words(COURIER_HST_DSP_ROM_SIZE, 0xff);
        for (size_t i = 0; dsp_rom && i < words.size(); ++i) words[i] = dsp_rom[i ^ 1];
        dsp_.init(words, nullptr);
        dsp_.use_line(COURIER_LINE_RATE);
        has_dsp_ = dsp_rom;
        if (settings) std::copy_n(settings, iop_.settings.size(), iop_.settings.begin());
        reset();
    }

    // --- What the processor sees ---
    uint8_t read8(uint32_t a) {
        a &= 0xfffff;
        if (a >= 0xf0000) return rom_[a - 0xf0000];
        if (mapped_ && (a >> 8) == 0xff) return uint8_t(peripheral(a & 0xfe) >> (8 * (a & 1)));
        return a < ram_.size() ? ram_[a] : 0xff;
    }
    uint16_t read16(uint32_t a) {
        if (mapped_ && (a >> 8) == 0xff && !(a & 1)) return peripheral(a & 0xff);
        const uint8_t low = read8(a);
        return uint16_t(low | read8(a + 1) << 8);
    }
    void write8(uint32_t a, uint8_t v) {
        a &= 0xfffff;
        if (mapped_ && (a >> 8) == 0xff) {
            const unsigned shift = 8 * (a & 1);
            peripheral(a & 0xfe, uint16_t((peripheral(a & 0xfe) & ~(255 << shift)) | v << shift));
        } else if (a < ram_.size()) ram_[a] = v;
    }
    void write16(uint32_t a, uint16_t v) {
        if (mapped_ && (a >> 8) == 0xff && !(a & 1)) peripheral(a & 0xff, v);
        else { write8(a, uint8_t(v)); write8(a + 1, uint8_t(v >> 8)); }
    }
    uint16_t in(uint16_t port, int size) {
        if (!mapped_ && port >= 0xff00) return peripheral(port & 0xfe);
        switch (port) {
        case 0x00: return size == 1 ? uint8_t(from_dsp_) : from_dsp_;
        case 0x01: return uint8_t(from_dsp_ >> 8);
        case 0x80: { const uint8_t v = iop_.read(); strobe(); return v; }
        case 0x81: strobe(); return iop_.status();
        default: return size == 1 ? 0xff : 0xffff;
        }
    }
    void out(uint16_t port, uint16_t v, int) {
        if (!mapped_ && port >= 0xff00) peripheral(port & 0xfe, v);
        else if (port == 0x02 && !(v & 0x40)) to_dsp_ = v;
        // Timer 0's output says which it is, high for control.
        else if (port == 0x80) {
            iop_.write(uint8_t(v), timers_.read(0x36) & Timers::RIU);
            // The DSP's reset line is the 80451's.
            if (!iop_.pin(2, 4)) resetting_ = true;
            else if (resetting_) { resetting_ = false; link_ = Link::quiet; dsp_.reset(); }
        }
    }

    // --- What the interface asks ---
    void reset() override {
        ram_.fill(0);
        std::memset(registers_, 0, sizeof registers_);
        mapped_ = resetting_ = false;
        to_dsp_ = 0x7f3f;
        from_dsp_ = 0x3f7f;
        next_frame_ = double(cycles_) + CLOCK / 2400.0;
        link_ = Link::quiet;
        interrupts_.reset();
        timers_.reset(cycles_);
        iop_.reset();
        iop_.from_host.clear();
        iop_.to_host.clear();
        cpu_.reset();
        dsp_.reset();
        pins();
    }
    void run_for(uint32_t us) override {
        part_ += uint64_t(us) * (CLOCK / 1000);
        const uint64_t end = due_ += part_ / 1000;
        part_ %= 1000;
        for (; cycles_ < end; cycles_ += CYCLES_PER_INSTRUCTION) {
            const unsigned events = timers_.advance(cycles_);
            for (int i = 0; i < 3; ++i) if (events >> i & 1) interrupts_.timer(i);
            if (double(cycles_) >= next_frame_) frame();
            if (interrupts_.pending() && (cpu_.f & cpu_.IF) && !cpu_.shadow) {
                const unsigned vector = interrupts_.acknowledge();
                ++taken_[vector & 31];
                cpu_.interrupt(vector);
            }
            if (!cpu_.halted) { cpu_.step(); ++instructions_; }
        }
    }
    void format(uint32_t baud, int data, char parity, int stop) override { iop_.host = {baud, data, parity, stop}; }
    void set_signals(unsigned signals) override {
        signals_ = signals;
        iop_.dtr(signals & COURIER_DTR);
        iop_.rts(signals & COURIER_RTS);
    }
    void set_switches(unsigned closed) override { switches_ = closed; }
    void ring(bool on) override { iop_.ring(on); }
    bool off_hook() const override { return !iop_.pin(1, 2); }
    // As its lamp test has them, ATY5, whose table is at 1bd8.
    unsigned lamps() const override {
        return (off_hook() ? COURIER_LAMP_OH : 0) | (iop_.pin(4, 4) ? 0 : COURIER_LAMP_CD) | (iop_.pin(4, 2) ? 0 : COURIER_LAMP_CS) |
               (iop_.pin(2, 0) ? 0 : COURIER_LAMP_AA) | (iop_.pin(2, 2) ? 0 : COURIER_LAMP_ARQ) |
               (iop_.pin(2, 3) ? 0 : COURIER_LAMP_SYN) | (iop_.pin(2, 1) ? 0 : COURIER_LAMP_MR) | (iop_.pin(4, 5) ? 0 : COURIER_LAMP_HS);
    }
    unsigned status() const override {
        return (iop_.pin(4, 2) ? 0 : COURIER_CTS) | (iop_.pin(4, 3) ? 0 : COURIER_DSR) | (iop_.pin(4, 4) ? 0 : COURIER_DCD);
    }
    const uint8_t *settings() const override { return iop_.settings.data(); }
    const uint8_t *rom(uint64_t &changes) const override { changes = 0; return rom_.data(); }
    uint8_t peek(uint32_t a) const override { return a < ram_.size() ? ram_[a] : 0xff; }
    void stats(courier_stats_t &s) const override {
        s.cycles = cycles_;
        s.instructions = instructions_;
        std::copy(std::begin(taken_), std::end(taken_), s.interrupts);
        s.faults = cpu_.faults;
        s.cs = cpu_.s[cpu_.CS];
        s.ip = cpu_.ip;
        s.dsp_pc = dsp_.program_counter();
        s.codec_rate = uint32_t(dsp_.rates().first + 0.5);
        s.dsp_instructions = dsp_.cycles();
        s.dsp_faults = dsp_.faults();
    }
    std::deque<uint8_t> &sending() override { return iop_.from_host; }
    std::deque<uint8_t> &received() override { return iop_.to_host; }
    Telephone *telephone() override { return this; }

private:
    static constexpr uint32_t CLOCK = 10000000; // the slowest that it runs at; see CourierEmu, docs/hst-1991-timer-and-handshake.md
    static constexpr uint32_t CYCLES_PER_INSTRUCTION = 12; // about, on its bus of eight bits
    std::array<uint8_t, 65536> rom_{};
    std::array<uint8_t, 32768> ram_{};
    uint16_t registers_[128]{};
    I186<HstBoard> cpu_;
    Interrupts interrupts_;
    Timers timers_;
    IoProcessor iop_;
    courier_hst::VariableDsp dsp_;
    uint16_t to_dsp_ = 0x7f3f, from_dsp_ = 0x3f7f;
    uint64_t cycles_ = 0, due_ = 0, part_ = 0, instructions_ = 0, taken_[32]{};
    unsigned signals_ = 0, switches_ = COURIER_SWITCHES_DEFAULT;
    bool mapped_ = false, resetting_ = false, has_dsp_ = false;

    // Its own registers are 20h above those of the later boards' 80C186EB.
    uint16_t peripheral(unsigned reg) {
        if (reg >= 0x50 && reg <= 0x66) return timers_.read(reg - 0x20);
        if (reg >= 0x22 && reg <= 0x3e) return interrupts_.read(reg - 0x20);
        return registers_[reg / 2];
    }
    void peripheral(unsigned reg, uint16_t v) {
        if (reg >= 0x50 && reg <= 0x66) timers_.write(reg - 0x20, v);
        else if (reg >= 0x22 && reg <= 0x3e) interrupts_.write(reg - 0x20, v);
        else registers_[reg / 2] = v;
        if (reg == 0xfe) mapped_ = v == 0x30ff;
    }
    // INT1's pin says whether what waits is data. It is polled and never interrupts.
    void strobe() { interrupts_.pin(Interrupts::INT1, iop_.data_waits()); }
    // The switches, which it reports once the 80188 has started.
    void pins() {
        const auto closed = [&](unsigned s) { return bool(switches_ & s); };
        iop_.input(0, 0, !closed(COURIER_SWITCH_NUMERIC));
        iop_.input(0, 1, !closed(COURIER_SWITCH_RESULT_CODES));
        iop_.input(0, 2, !closed(COURIER_SWITCH_NO_ECHO));
        iop_.input(0, 3, !closed(COURIER_SWITCH_NO_AUTO_ANSWER));
        iop_.input(0, 4, !closed(COURIER_SWITCH_COMMANDS));
        iop_.input(0, 5, closed(COURIER_SWITCH_ESCAPE));
        iop_.input(0, 6, !closed(COURIER_SWITCH_FACTORY));
        iop_.input(0, 7, !closed(COURIER_SWITCH_CARRIER_OVERRIDE));
        iop_.input(1, 7, !closed(COURIER_SWITCH_DTR_OVERRIDE));
        iop_.input(5, 7, !closed(COURIER_SWITCH_QUIET_ANSWER));
        iop_.dtr(signals_ & COURIER_DTR);
    }
    // What the DSP came to on its link: it reads a word, and then sends one, which is INT0.
    void frame() {
        strobe();
        const bool dsp = mapped_ && has_dsp_ && !dsp_.faults();
        if (link_ == Link::reads) {
            dsp_.give(resetting_ ? 0x7f3f : to_dsp_);
            to_dsp_ = 0x7f3f;
        } else if (link_ == Link::sent || (mapped_ && !dsp)) {
            from_dsp_ = !dsp || resetting_ ? 0x3f7f : dsp_.take();
            interrupts_.pin(Interrupts::INT0, false);
            interrupts_.pin(Interrupts::INT0, true);
        }
        dsp_.hybrid_return(off_hook() ? TRANSMIT_LOSS * 26 / 256 : 0); // as on the later boards
        const double from = dsp_.seconds();
        link_ = dsp ? dsp_.run_to_exchange(courier_hst::VariableDsp::clock / 2400) : Link::quiet;
        const double seconds = dsp ? dsp_.seconds() - from : 1 / 2400.0;
        next_frame_ += seconds * CLOCK;
        iop_.advance(seconds);
        while (dsp_.line_due()) {
            int16_t heard = 0;
            if (!line_in.empty()) { heard = line_in.front(); line_in.pop_front(); }
            dsp_.hear(off_hook() ? heard : int16_t(0));
            const double said = dsp_.say() * TRANSMIT_LOSS;
            push(line_out, off_hook() ? int16_t(std::lround(std::clamp(said, -32768.0, 32767.0))) : int16_t(0));
            // The pin is low when the speaker is on. How loud is a knob, not ATL.
            const double sound = iop_.pin(1, 6) ? 0 : said + (off_hook() ? heard : 0);
            push(speaker_out, int16_t(std::lround(std::clamp(sound, -32768.0, 32767.0))));
        }
    }
    using Link = courier_hst::VariableDsp::Link;
    Link link_ = Link::quiet;
    double next_frame_ = 0;
    static constexpr double TRANSMIT_LOSS = 0.2692;
    static void push(std::deque<int16_t> &q, int16_t v) {
        q.push_back(v);
        if (q.size() > COURIER_LINE_RATE) q.pop_front();
    }
};

} // namespace courier_board
