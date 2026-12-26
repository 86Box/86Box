/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the tones of a telephone exchange.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// What a telephone exchange needs: its tones, and a DTMF receiver. 8000 Hz.
#pragma once
#include <cmath>
#include <cstdint>

namespace courier_board {

inline int16_t tones(uint64_t time, double a, double b) {
    const double t = double(time % 8000) * 6.283185307179586 / 8000;
    return int16_t(4000 * (std::sin(a * t) + std::sin(b * t)));
}

class DtmfReceiver {
public:
    void reset() { filled_ = runs_ = 0; last_ = 0; }
    // The digit, once, when it has lasted 40 ms: 20 ms blocks, two alike.
    char listen(int16_t sample) {
        block_[filled_++] = sample;
        if (filled_ < 160) return 0;
        filled_ = 0;
        static const double ROWS[] = {697, 770, 852, 941}, COLUMNS[] = {1209, 1336, 1477, 1633};
        double energy = 0, row = 0, column = 0;
        int r = 0, c = 0;
        for (double x : block_) energy += x * x / 160;
        for (int i = 0; i < 4; ++i) {
            const double a = power(ROWS[i]), b = power(COLUMNS[i]);
            if (a > row) { row = a; r = i; }
            if (b > column) { column = b; c = i; }
        }
        const bool pair = energy > 10000 && row + column > 1.6 * energy && row > column / 10 && column > row / 10;
        const char digit = pair ? "123A456B789C*0#D"[r * 4 + c] : 0;
        runs_ = digit && digit == last_ ? runs_ + 1 : 1;
        last_ = digit;
        return runs_ == 2 ? digit : char(0);
    }

private:
    double block_[160]{};
    int filled_ = 0, runs_ = 0;
    char last_ = 0;

    double power(double hz) const {
        const double c = 2 * std::cos(6.283185307179586 * hz / 8000);
        double p = 0, q = 0;
        for (double x : block_) { const double r = x + c * p - q; q = p; p = r; }
        return (p * p + q * q - c * p * q) / (160.0 * 160.0 / 4);
    }
};

} // namespace courier_board
