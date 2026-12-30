/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the I-modem and its line.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The I-modem as the library's interface has it: its board, and the network at
// the other end of its line.
#pragma once
#include <algorithm>
#include <cstring>

#include "imodem.hpp"
#include "isdn_exchange.hpp"
#include "modem.hpp"

namespace courier_board {

class IsdnBoard final : public courier_modem {
public:
    // The settings, and after them the 16 KB at the end that have not been read
    // from any board.
    static constexpr uint32_t SETTINGS = 0xf8000;
    static_assert(SETTINGS == Imodem::ROM_BASE + COURIER_IMODEM_ROM_SIZE && SETTINGS + COURIER_IMODEM_SETTINGS_SIZE == 0x100000);

    // Its firmware starts where the loader on the board jumps to: MOV AX,0CE0h and MOV DS,AX.
    static bool recognises(const uint8_t *rom, size_t size) {
        static const char name[] = "I-Modem";
        return size == COURIER_IMODEM_ROM_SIZE && !std::memcmp(rom + 0x300, "\xb8\xe0\x0c\x8e\xd8", 5) &&
               std::search(rom, rom + size, name, name + sizeof name - 1) != rom + size;
    }

    IsdnBoard(const uint8_t *rom, const uint8_t *dsp_rom, const uint8_t *settings)
        : board_(whole(rom, settings).data(), dsp_rom), exchange_(board_.isdn, Imodem::CLOCK) {}

    void reset() override {
        board_.reset();
        board_.from_modem.clear();
        exchange_.restart();
    }
    void run_for(uint32_t us) override {
        // The network looks at the line every millisecond.
        for (; us; us -= std::min(us, 1000u)) {
            const uint64_t barks = board_.barks;
            board_.run(std::min(us, 1000u) * uint64_t(Imodem::CLOCK / 1000000));
            if (board_.barks != barks) exchange_.restart();
            exchange_.advance(board_.now);
        }
    }
    void format(uint32_t baud, int data, char parity, int stop) override { board_.line.format(double(Imodem::CLOCK) / baud, data, parity, stop); }
    void set_signals(unsigned signals) override {
        board_.signals = signals;
        board_.signals_changed();
    }
    void set_switches(unsigned closed) override { board_.switches = (closed & COURIER_SWITCH_COMMANDS ? 1 : 0) | (closed & COURIER_SWITCH_FACTORY ? 0 : 2); }
    std::deque<uint8_t> &sending() override { return board_.to_modem; }
    std::deque<uint8_t> &received() override { return board_.from_modem; }
    IsdnExchange *exchange() override { return &exchange_; }

    bool off_hook() const override {
        const auto call = exchange_.call();
        return call == IsdnExchange::DIALLED || call == IsdnExchange::CONNECTING || call == IsdnExchange::ACTIVE;
    }
    unsigned lamps() const override {
        const uint8_t port = board_.latch[0x14], panel = board_.panel;
        return (panel & 0x04 ? COURIER_LAMP_AA : 0) | (port & 0x01 ? 0 : COURIER_LAMP_CD) | (off_hook() ? COURIER_LAMP_OH : 0) |
               (board_.latch[0x12] & 0x02 ? 0 : COURIER_LAMP_MR) | (port & 0x02 ? 0 : COURIER_LAMP_CS) |
               (port & 0x20 ? 0 : COURIER_LAMP_ARQ) | (panel & 0x01 ? COURIER_LAMP_NS : 0) |
               (panel & 0x10 ? COURIER_LAMP_B1 : 0) | (panel & 0x40 ? COURIER_LAMP_B2 : 0);
    }
    unsigned status() const override {
        const uint8_t port = board_.latch[0x14];
        return (port & 0x02 ? 0 : COURIER_CTS) | (port & 0x08 ? 0 : COURIER_DSR) | (port & 0x01 ? 0 : COURIER_DCD);
    }
    const uint8_t *settings() const override { return board_.memory.data() + SETTINGS; }
    const uint8_t *rom(uint64_t &changes) const override {
        changes = board_.flash.changes + board_.lower.changes;
        return board_.memory.data() + Imodem::ROM_BASE;
    }
    uint8_t peek(uint32_t address) const override { return board_.memory[address]; }
    void stats(courier_stats_t &s) const override {
        s.cycles = board_.now;
        s.instructions = board_.instructions;
        // Its devices' interrupts are 20h to 2Fh.
        std::copy_n(board_.taken, 16, s.interrupts);
        std::copy_n(board_.taken + 0x20, 16, s.interrupts + 16);
        s.faults = board_.cpu.faults;
        s.cs = board_.cpu.s[board_.cpu.CS];
        s.ip = board_.cpu.ip;
        s.dsp_pc = board_.dsp.core().program_counter();
        s.codec_rate = COURIER_LINE_RATE;
        s.dsp_instructions = board_.dsp.core().instruction_count();
        s.dsp_faults = board_.dsp.faults();
    }

private:
    Imodem board_;
    IsdnExchange exchange_;

    static std::vector<uint8_t> whole(const uint8_t *rom, const uint8_t *settings) {
        std::vector<uint8_t> flash(rom, rom + COURIER_IMODEM_ROM_SIZE);
        flash.resize(Imodem::ROM_SIZE);
        uint8_t *stored = flash.data() + COURIER_IMODEM_ROM_SIZE;
        if (settings) std::memcpy(stored, settings, COURIER_IMODEM_SETTINGS_SIZE);
        else courier_settings_factory(stored, COURIER_IMODEM_SETTINGS_SIZE);
        return flash;
    }
};

} // namespace courier_board
