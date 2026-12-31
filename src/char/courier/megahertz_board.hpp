/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the Megahertz cards.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The Megahertz cards as the library's interface has it.
#pragma once
#include <algorithm>
#include <cstring>
#include <initializer_list>

#include "megahertz.hpp"
#include "modem.hpp"

namespace courier_board {

class MegahertzBoard final : public courier_modem {
public:
    static_assert(COURIER_MEGAHERTZ_ROM_SIZE == Megahertz::XJ5560.flash.size && COURIER_XJ1560_ROM_SIZE == Megahertz::XJ1560.flash.size &&
                  COURIER_MEGAHERTZ_SETTINGS_SIZE == Megahertz::SETTINGS_SIZE);

    // It starts with `mar *, ar1` and `ldp #0`, then sets its wait states. The
    // firmware's own file leaves out the empty end of the flash. NULL if not a card's.
    static const Megahertz::Card *recognise(const uint8_t *rom, size_t size) {
        if (size < 6 || std::memcmp(rom, "\x89\x8b\x00\xbc\x2a\xae", 6)) return nullptr;
        for (const auto *card : {&Megahertz::XJ5560, &Megahertz::XJ1560})
            if (size > card->flash.size - 0x8000 && size <= card->flash.size) return card;
        return nullptr;
    }

    MegahertzBoard(const Megahertz::Card &card, const uint8_t *rom, size_t size, const uint8_t *dsp_rom, const uint8_t *settings)
        : card_(card, whole(card, rom, size, settings), words(dsp_rom)) {}

    void reset() override {
        stopped_ = false;
        card_.reset();
        card_.to_host.clear();
        now_ = 0;
        part_ = 0;
        ready_ = false;
    }
    void run_for(uint32_t us) override {
        part_ += uint64_t(us) * (card_.card.clock_hz / 10000);
        now_ += part_ / 100;
        part_ %= 100;
        if (stopped_) return;
        // The UART is the card's, and its firmware sets it up when it starts: a PC
        // that opens the port does so after that.
        if (!ready_ && now_ > card_.card.clock_hz / 2) {
            ready_ = true;
            card_.set_line(baud_, format_);
            lines();
        }
        try {
            card_.advance(now_);
        } catch (const std::exception &) {
            stopped_ = true; // an opcode that does not exist
        }
    }
    void format(uint32_t baud, int data, char parity, int stop) override {
        baud_ = baud;
        format_ = uint8_t((data - 5) | (stop == 2 ? 4 : 0) | (parity == 'O' ? 0x08 : parity == 'E' ? 0x18 : 0));
        if (ready_) card_.set_line(baud_, format_);
    }
    void set_signals(unsigned signals) override {
        signals_ = signals;
        if (ready_) lines();
    }
    void ring(bool on) override { card_.ringing = on; }
    bool cable(int kind) override {
        // As the firmware knows them (0:cbe9-cc6b). There are more for Nokia and Ericsson.
        static constexpr uint32_t ids[] = {0, 0x200000, 0x1e0000, 0x210000, 0x0c0a0d};
        if (kind == COURIER_CABLE_NONE) { card_.unplug_cable(); return true; }
        // The XJ1560's firmware does not look for one.
        if (kind < 0 || kind > COURIER_CABLE_TEST || &card_.card == &Megahertz::XJ1560) return false;
        card_.plug_cable(ids[kind]);
        return true;
    }
    bool off_hook() const override { return card_.off_hook(); }
    unsigned lamps() const override {
        return (card_.off_hook() ? COURIER_LAMP_OH : 0) | (card_.clear_to_send() ? COURIER_LAMP_CS : 0) | (card_.carrier() ? COURIER_LAMP_CD : 0);
    }
    unsigned status() const override {
        return (card_.clear_to_send() ? COURIER_CTS : 0) | (card_.data_set_ready() ? COURIER_DSR : 0) | (card_.carrier() ? COURIER_DCD : 0);
    }
    const uint8_t *settings() const override { return card_.flash.data() + card_.card.settings; }
    const uint8_t *rom(uint64_t &changes) const override {
        changes = card_.firmware_changes;
        return card_.flash.data();
    }
    uint8_t peek(uint32_t) const override { return 0xff; }
    void stats(courier_stats_t &s) const override {
        s.cycles = card_.core().cycle_count();
        s.dsp_pc = card_.core().program_counter();
        s.codec_rate = uint32_t(card_.sample_rate() + 0.5);
        s.dsp_instructions = card_.core().instruction_count();
        s.dsp_faults = stopped_;
    }
    std::deque<uint8_t> &sending() override { return card_.from_host; }
    std::deque<uint8_t> &received() override { return card_.to_host; }
    Telephone *telephone() override { return &card_; }

private:
    Megahertz card_;
    uint64_t now_ = 0, part_ = 0;
    uint32_t baud_ = 2400;
    uint8_t format_ = 3;
    unsigned signals_ = 0;
    bool ready_ = false, stopped_ = false;

    void lines() { card_.set_lines(signals_ & COURIER_DTR, signals_ & COURIER_RTS); }
    static std::vector<uint8_t> whole(const Megahertz::Card &card, const uint8_t *rom, size_t size, const uint8_t *settings) {
        std::vector<uint8_t> flash(rom, rom + size);
        flash.resize(card.flash.size, 0xff);
        if (settings) std::memcpy(flash.data() + card.settings, settings, COURIER_MEGAHERTZ_SETTINGS_SIZE);
        return flash;
    }
    static std::vector<uint16_t> words(const uint8_t *rom) {
        std::vector<uint16_t> w(rom ? COURIER_DSP_ROM_SIZE / 2 : 0);
        for (size_t i = 0; i < w.size(); ++i) w[i] = uint16_t(rom[i * 2] | rom[i * 2 + 1] << 8);
        return w;
    }
};

} // namespace courier_board
