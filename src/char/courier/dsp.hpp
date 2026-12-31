/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the signal processor's half of the board.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The signal processor's half of the board: the C5x and its AC01 codec, the
// part of the ASIC that joins it to the 80186, and the telephone line and
// speaker on the codec's analog side.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <vector>

#include "c5x_core.h"

namespace courier_board {

constexpr uint32_t DSP_CLOCK = 40320000;
constexpr uint64_t RESET_CYCLES = 17;
constexpr uint32_t LINE_RATE = 8000;
constexpr uint32_t CYCLES_PER_LINE_SAMPLE = DSP_CLOCK / LINE_RATE;

// The registers the two processors talk through. Each side writes its own bank
// of latches and reads the other's. The handshake is the same for every bit:
// the CPU raises a flag by writing a one, the DSP lowers it by writing a one,
// and the CPU reads it upside down. A raised flag is a word for the DSP in one
// direction, and room for the DSP's next word in the other.
class Mailbox {
public:
    void reset() { *this = Mailbox{}; }

    // 80186 ports 18-1E are the flags and 40-7E the words, a byte at a time.
    static bool cpu_port(unsigned port) { return !(port & 1) && ((port >= 0x18 && port <= 0x1e) || (port >= 0x40 && port <= 0x7e)); }
    uint8_t cpu_read(unsigned port) const {
        if (port < 0x20) return uint8_t(~(flags_ >> (port - 0x18) * 4));
        return uint8_t(from_dsp_[(port - 0x40) >> 2] >> (port & 2 ? 8 : 0));
    }
    void cpu_write(unsigned port, uint8_t v) {
        if (port < 0x20) { flags_ |= uint32_t(v) << (port - 0x18) * 4; return; }
        uint16_t &word = to_dsp_[(port - 0x40) >> 2];
        word = port & 2 ? uint16_t((word & 0x00ff) | v << 8) : uint16_t((word & 0xff00) | v);
    }
    // DSP ports 56 and 57 are the flags, 58-5F and 60-67 the words. Its address
    // line A4 goes nowhere.
    uint16_t dsp_read(unsigned port) const {
        const int i = index(port);
        if (i == -2 || i == -1) return uint16_t(flags_ >> (i + 2) * 16);
        return i < 0 ? 0xffff : to_dsp_[i];
    }
    void dsp_write(unsigned port, uint16_t v) {
        const int i = index(port);
        if (i == -2 || i == -1) flags_ &= ~(uint32_t(v) << (i + 2) * 16);
        else if (i >= 0) from_dsp_[i] = v;
    }

private:
    uint32_t flags_ = 0;
    uint16_t to_dsp_[16]{}, from_dsp_[16]{};
    static int index(unsigned port) {
        if (port < 0x50 || port > 0x7f) return -9;
        const unsigned low = port & 15;
        if (port & 0x20) return low < 8 ? int(8 + low) : -9;
        return low >= 8 ? int(low - 8) : low >= 6 ? int(low) - 8 : -9;
    }
};

// Codec samples, each at its own moment, to a steady 8 kHz: a Kaiser-windowed
// sinc, flat to the 3.7 kHz that V.34's fastest symbol rate needs.
class Resampler {
public:
    void put(double when, double value) { points_.push_back({when, value}); }
    // The line sample for the next eighth of a millisecond. It is for a moment
    // far enough back that every codec sample around it has arrived. When none
    // come, as with the codec in reset, it is silence.
    int16_t take(double spacing) {
        const double at = next_ - HALF * std::max<double>(spacing, CYCLES_PER_LINE_SAMPLE);
        next_ += CYCLES_PER_LINE_SAMPLE;
        const double reach = HALF * spacing;
        while (!points_.empty() && points_.front().when <= at - reach) points_.pop_front();
        if (points_.empty()) return 0;
        const double cutoff = 0.98 * std::min(1.0, spacing / CYCLES_PER_LINE_SAMPLE);
        if (cutoff != cutoff_) design(cutoff);
        double sum = 0;
        for (const auto &p : points_) {
            const double t = std::fabs(p.when - at) / spacing * STEPS;
            const size_t i = size_t(t);
            if (i >= HALF * STEPS) break;
            sum += p.value * (kernel_[i] + (t - double(i)) * (kernel_[i + 1] - kernel_[i]));
        }
        return int16_t(std::lround(std::clamp(sum, -32768.0, 32767.0)));
    }

private:
    static constexpr int HALF = 48, STEPS = 512;
    struct Point { double when, value; };
    std::deque<Point> points_;
    std::vector<double> kernel_;
    double next_ = 0, cutoff_ = 0;

    static double bessel(double x) {
        double total = 1, term = 1;
        for (int k = 1; term > 1e-12 * total; ++k) total += term *= (x / (2 * k)) * (x / (2 * k));
        return total;
    }
    void design(double cutoff) {
        cutoff_ = cutoff;
        kernel_.assign(HALF * STEPS + 2, 0);
        for (int i = 0; i < HALF * STEPS; ++i) {
            const double t = double(i) / STEPS, x = 3.14159265358979323846 * t * cutoff, edge = t / HALF;
            kernel_[size_t(i)] = cutoff * (i ? std::sin(x) / x : 1) * bessel(8 * std::sqrt(1 - edge * edge)) / bessel(8);
        }
    }
};

// The telephone line and the speaker, at LINE_RATE.
struct Telephone {
    std::deque<int16_t> line_in, line_out, speaker_out;
};

class SignalProcessor : public Telephone {
public:
    Mailbox mailbox;
    bool off_hook = false, ringing = false;
    // Register 18 of the Si3034 has its ring detector rectify both halves.
    bool rectifies_ring() const { return core_.codec_register(18) & 0x02; }
    double speaker_gain = 0;

    // The early 3453B combines a C51-class DSP with the Si3034 line side.
    SignalProcessor(const uint8_t *rom, bool v92, bool early_b)
        : v92_(v92), early_b_(early_b), core_(v92 && !early_b ? courier::C5xCore::Model::C52 : courier::C5xCore::Model::C51) {
        const size_t size = v92 && !early_b ? 0x1000 : 0x2000;
        std::vector<uint16_t> words(size);
        for (size_t i = 0; i < size; ++i) words[i] = uint16_t(rom[i * 2] | rom[i * 2 + 1] << 8);
        if (v92) {
            core_.configure_si3034_codec();
            if (!early_b) {
                core_.set_shared_window(0x1000, 0x7fff);
                core_.set_host_io_base(0x8000);
            }
        } else
            core_.configure_rom_codec(true);
        core_.load_rom(words.data(), size);
        core_.set_mpmc_pin(0);
        core_.set_io_callbacks([this](uint16_t port) { return mailbox.dsp_read(port); },
                               [this](uint16_t port, uint16_t v) { mailbox.dsp_write(port, v); });
        restart();
    }

    // Pins from the 80186's port 1, all active low.
    void pins(bool reset, bool nmi, bool int1) {
        // Model the B's port-1 pulse on BIO as well. Its ROM samples low at
        // 0de6 and high at 0e18 to select the host loader, not standalone boot.
        if (early_b_) core_.set_bio_low(nmi);
        if (reset && !reset_) restart();
        // It starts 17 cycles after the pin rises (SPRU056D 4.9). The 3453's
        // 80186 pulses NMI about 30 cycles after it, and the handler returns with
        // no saved registers: the ROM's loader must not have set ARP by then.
        if (!reset && reset_) origin_ = now_ + RESET_CYCLES;
        reset_ = reset;
        if (!reset) {
            if (nmi && !nmi_) core_.nmi();
            if (int1 && !int1_) core_.interrupt(0);
        }
        nmi_ = nmi;
        int1_ = int1;
    }

    // Run to `target` in the DSP's clock. Returns how often XF fell.
    unsigned advance(uint64_t target) {
        const uint64_t falls = core_.xf_falling_edges();
        while (now_ < target) {
            const uint64_t stop = std::min(target, next_line_);
            if (reset_ || stopped_) now_ = stop;
            else if (now_ < origin_) now_ = std::min(stop, origin_);
            else if (stop > now_) {
                // Runs whole instructions, so it can end a little late.
                try {
                    core_.run_cycles(stop - now_);
                } catch (const std::exception &) {
                    // An opcode that does not exist. What the part does then is
                    // not documented; here it stops until the 80186 resets it.
                    stopped_ = true;
                    ++faults_;
                }
                now_ = std::max(now_, origin_ + core_.cycle_count());
                collect();
            }
            while (now_ >= next_line_) line_sample();
        }
        return unsigned(core_.xf_falling_edges() - falls);
    }

    uint32_t sample_rate() const { return uint32_t(core_.codec_sample_rate_millihz() / 1000); }
    const courier::C5xCore &core() const { return core_; }
    uint64_t faults() const { return faults_; }

private:
    // INT 5 is the serial port's; FFFF leaves the vector to the DSP's own ROM.
    static constexpr unsigned FRAME_INTERRUPT = 5;
    static constexpr size_t KEEP = LINE_RATE;
    // 11.4 dB from the codec to the line, CourierEmu's figure from the parts.
    static constexpr double TRANSMIT_LOSS = 0.2692;
    // The line's full scale is the AC01's, +8.75 dBm. The Si3034's is 1 V peak,
    // -0.79 dBm, which it receives as 0.9 dB below full scale.
    static constexpr double SI_TRANSMIT = 0.3334, SI_RECEIVE = 2.704;

    const bool v92_, early_b_;
    courier::C5xCore core_;
    Resampler transmit_, monitor_;
    uint64_t now_ = 0, origin_ = 0;
    // Half a sample out, so that running for exactly a millisecond always
    // takes exactly eight.
    uint64_t next_line_ = CYCLES_PER_LINE_SAMPLE / 2;
    double spacing_ = courier::AC01_POWERUP_FRAME_PERIOD_CYCLES;
    bool reset_ = true, nmi_ = false, int1_ = false, stopped_ = false;
    uint64_t faults_ = 0;

    void restart() {
        core_.reset();
        stopped_ = false;
        core_.configure_line_frame_interrupt(FRAME_INTERRUPT, 0xffff);
        core_.set_line_input_rate(LINE_RATE, 4, false);
        core_.clear_line_tx();
        int16_t none;
        core_.take_monitor(&none, 0);
        origin_ = now_;
    }
    // Samples the codec has converted since the last look: one, if any.
    void collect() {
        int16_t heard[64];
        const size_t n = std::min(core_.take_monitor(heard, 64), core_.line_tx_samples().size());
        if (!n) return;
        const auto codec = core_.codec_state();
        spacing_ = codec.frame_period;
        const double latest = double(origin_ + codec.line_frame_next_cycle) - spacing_;
        for (size_t i = 0; i < n; ++i) {
            const double when = latest - spacing_ * double(n - 1 - i);
            transmit_.put(when, int16_t(core_.line_tx_samples()[i]));
            monitor_.put(when, heard[i]);
        }
        core_.clear_line_tx();
    }
    void line_sample() {
        next_line_ += CYCLES_PER_LINE_SAMPLE;
        if (v92_) core_.set_si3034_line(true, off_hook, ringing);
        const int16_t sent = transmit_.take(spacing_), heard = monitor_.take(spacing_);
        push(line_out, off_hook ? int16_t(std::lround(sent * (v92_ ? SI_TRANSMIT : TRANSMIT_LOSS))) : int16_t(0));
        push(speaker_out, int16_t(heard * speaker_gain));
        int16_t in = 0;
        if (!line_in.empty()) { in = line_in.front(); line_in.pop_front(); }
        if (reset_ || stopped_) return;
        // On hook the transmitter comes straight back to the receiver, which
        // is what the self test listens for. Off hook the line takes most of
        // it; the 20 dB is CourierEmu's assumption, not a measurement.
        // The Si3034's filters hold up a sample by 12 each way, or by 1.6 with
        // the ones that register 16 selects. The AC01 has next to no delay.
        core_.set_hybrid_return(off_hook ? 26 : 256, !v92_ ? 0 : core_.codec_register(16) & 0x10 ? 3 : 24);
        if (v92_) in = int16_t(std::lround(std::clamp(in * SI_RECEIVE, -32768.0, 32767.0)));
        // On hook the line is still heard, which is how Caller ID arrives. The
        // Si3034 only does that when told to, by bit 3 of register 5.
        const uint16_t word = uint16_t(off_hook || !v92_ || (core_.codec_register(5) & 0x08) ? in : int16_t(0));
        core_.queue_line_rx(&word, 1);
    }
    static void push(std::deque<int16_t> &q, int16_t v) {
        q.push_back(v);
        if (q.size() > KEEP) q.pop_front();
    }
};

} // namespace courier_board
