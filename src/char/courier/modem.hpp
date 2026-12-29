/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: what the interface needs of a board.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// What the library's interface needs of a board, whichever it is.
#pragma once
#include <cstdint>
#include <deque>
#include <string>

#include "courieremulib.h"

namespace courier_board {
class IsdnExchange;
struct Telephone;
// The number for data calls in an I-modem's settings, *P2, or an empty one.
std::string imodem_number(const uint8_t *settings);
} // namespace courier_board

struct courier_modem {
    virtual ~courier_modem() = default;
    virtual void reset() = 0;
    virtual void run_for(uint32_t microseconds) = 0;
    virtual void format(uint32_t baud, int data, char parity, int stop) = 0;
    virtual void set_signals(unsigned signals) = 0;
    virtual void set_switches(unsigned) {}
    virtual void ring(bool) {}
    virtual bool cable(int kind) { return kind == COURIER_CABLE_NONE; } // false if it has no socket for one
    virtual bool off_hook() const = 0;
    virtual unsigned lamps() const = 0;
    virtual unsigned status() const = 0;
    virtual const uint8_t *settings() const = 0;
    virtual const uint8_t *rom(uint64_t &changes) const = 0;
    virtual uint8_t peek(uint32_t address) const = 0;
    virtual void stats(courier_stats_t &s) const = 0;
    // Characters to and from the computer.
    virtual std::deque<uint8_t> &sending() = 0;
    virtual std::deque<uint8_t> &received() = 0;
    // The telephone line, and the ISDN line's network, if it has them.
    virtual courier_board::Telephone *telephone() { return nullptr; }
    virtual courier_board::IsdnExchange *exchange() { return nullptr; }
};
