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
// What a telephone exchange needs: its tones, a DTMF receiver and Caller ID. 8000 Hz.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace courier_board {

inline int16_t tones(uint64_t time, double a, double b) {
    const double t = double(time % 8000) * 6.283185307179586 / 8000;
    return int16_t(4000 * (std::sin(a * t) + std::sin(b * t)));
}

// A tone of an exchange: one frequency, two together, or the first with its loudness
// going up and down by the second. Then how long it is on and off, in ms, for up to
// two of each, if it is not on all the time.
struct Tone {
    int a, b;
    bool modulated;
    int cadence[4];

    // `time` is since it began, in samples.
    bool on(uint64_t time) const {
        const int all = cadence[0] + cadence[1] + cadence[2] + cadence[3];
        if (!all) return true;
        const int at = int(time / 8 % uint64_t(all)), again = cadence[0] + cadence[1];
        return at < cadence[0] || (at >= again && at < again + cadence[2]);
    }
    // The first ring, or pair of them, in samples.
    uint64_t first() const { return 8 * uint64_t(cadence[2] ? cadence[0] + cadence[1] + cadence[2] : cadence[0]); }
    int16_t sample(uint64_t time) const {
        if (!on(time)) return 0;
        if (b && !modulated) return tones(time, a, b);
        const double t = double(time % 8000) * 6.283185307179586 / 8000;
        return int16_t(5657 * std::sin(a * t) * (modulated ? (1 + 0.9 * std::sin(b * t)) / 1.9 : 1));
    }
};
struct CountryTones {
    const char *name;
    Tone dial, busy, ring; // the bell rings as the last does
};

// The tones of a country by its name in the firmware. From the ITU's "Various tones
// used in national networks", 2010, where the first of several is taken; what it
// leaves out, and Taiwan, is as in Asterisk. Those that have the most usual tones are
// not in the list: Bulgaria, Denmark, Indonesia, the Netherlands, Norway, Poland,
// Switzerland, and also "CTR21" and "International".
inline const CountryTones &country_tones(const std::string &name) {
    static const CountryTones COUNTRIES[] = {
        {"US/Canada", {350, 440, false, {}}, {480, 620, false, {500, 500}}, {440, 480, false, {2000, 4000}}},
        {"Argentina", {425, 0, false, {}}, {425, 0, false, {300, 200}}, {425, 0, false, {1000, 4000}}},
        {"Australia", {425, 25, true, {}}, {425, 0, false, {375, 375}}, {400, 425, false, {400, 200, 400, 2000}}},
        {"Austria", {420, 0, false, {}}, {420, 0, false, {400, 400}}, {420, 0, false, {1000, 5000}}},
        {"Belgium", {425, 0, false, {}}, {425, 0, false, {500, 500}}, {425, 0, false, {1000, 3000}}},
        {"Brazil", {425, 0, false, {}}, {425, 0, false, {250, 250}}, {425, 0, false, {1000, 4000}}},
        {"China", {450, 0, false, {}}, {450, 0, false, {350, 350}}, {450, 0, false, {1000, 4000}}},
        {"Czech", {425, 0, false, {330, 330, 660, 660}}, {425, 0, false, {330, 330}}, {425, 0, false, {1000, 4000}}},
        {"Finland", {425, 0, false, {}}, {425, 0, false, {300, 300}}, {425, 0, false, {1000, 4000}}},
        {"France", {440, 0, false, {}}, {440, 0, false, {500, 500}}, {440, 0, false, {1500, 3500}}},
        {"Germany", {425, 0, false, {}}, {425, 0, false, {480, 480}}, {425, 0, false, {1000, 4000}}},
        {"Hong Kong", {350, 440, false, {}}, {480, 620, false, {500, 500}}, {440, 480, false, {400, 200, 400, 3000}}},
        {"Hungary", {425, 0, false, {}}, {425, 0, false, {300, 300}}, {425, 0, false, {1250, 3750}}},
        {"India", {400, 25, true, {}}, {400, 0, false, {750, 750}}, {400, 25, true, {400, 200, 400, 2000}}},
        {"Ireland", {425, 0, false, {}}, {425, 0, false, {500, 500}}, {400, 450, false, {400, 200, 400, 2000}}},
        {"Italy", {425, 0, false, {200, 200, 600, 1000}}, {425, 0, false, {500, 500}}, {425, 0, false, {1000, 4000}}},
        {"Japan", {400, 0, false, {}}, {400, 0, false, {500, 500}}, {400, 16, true, {1000, 2000}}},
        {"Korea", {350, 440, false, {}}, {480, 620, false, {500, 500}}, {440, 480, false, {1000, 2000}}},
        {"South Korea", {350, 440, false, {}}, {480, 620, false, {500, 500}}, {440, 480, false, {1000, 2000}}},
        {"Malaysia", {425, 0, false, {}}, {425, 0, false, {500, 500}}, {425, 0, false, {400, 200, 400, 2000}}},
        {"Mexico", {425, 0, false, {}}, {425, 0, false, {250, 250}}, {425, 0, false, {1000, 4000}}},
        {"New Zealand", {400, 0, false, {}}, {400, 0, false, {500, 500}}, {400, 450, false, {400, 200, 400, 2000}}},
        {"Portugal", {425, 0, false, {}}, {425, 0, false, {500, 500}}, {425, 0, false, {1000, 5000}}},
        {"Romania", {450, 0, false, {}}, {450, 0, false, {170, 170}}, {450, 0, false, {1850, 4150}}},
        {"Russia", {425, 0, false, {}}, {425, 0, false, {400, 400}}, {425, 0, false, {800, 3200}}},
        {"Singapore", {425, 0, false, {}}, {425, 0, false, {750, 750}}, {425, 24, true, {400, 200, 400, 2000}}},
        {"South Africa", {400, 33, true, {}}, {400, 0, false, {500, 500}}, {400, 33, true, {400, 200, 400, 2000}}},
        {"Spain", {425, 0, false, {}}, {425, 0, false, {200, 200}}, {425, 0, false, {1500, 3000}}},
        {"Sweden", {425, 0, false, {}}, {425, 0, false, {250, 250}}, {425, 0, false, {1000, 5000}}},
        {"Taiwan", {350, 440, false, {}}, {480, 620, false, {500, 500}}, {440, 480, false, {1000, 2000}}},
        {"Turkey", {450, 0, false, {}}, {450, 0, false, {500, 500}}, {450, 0, false, {2000, 4000}}},
        {"UK", {350, 440, false, {}}, {400, 0, false, {375, 375}}, {400, 450, false, {400, 200, 400, 2000}}},
    }, USUAL = {"", {425, 0, false, {}}, {425, 0, false, {500, 500}}, {425, 0, false, {1000, 4000}}};
    for (const auto &x : COUNTRIES)
        if (name.compare(0, std::string(x.name).size(), x.name) == 0) return x; // "Czech Rep", "Czech/Slovakia"
    return USUAL;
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

// What an exchange sends between the first two rings, by Bellcore's GR-30: the
// date as MMDDhhmm, the number and the name. "O" for either is out of area, "P"
// private. 1200 bit/s, a 1 as 1200 Hz and a 0 as 2200.
inline std::vector<int16_t> caller_id(const std::string &date, const std::string &number, const std::string &name) {
    std::string message;
    const auto add = [&](int type, const std::string &text) { message += char(type); message += char(text.size()); message += text; };
    add(1, date);
    add(number == "O" || number == "P" ? 4 : 2, number);
    if (!name.empty()) add(name == "O" || name == "P" ? 8 : 7, name);
    message = std::string("\x80") + char(message.size()) + message;
    uint8_t sum = 0;
    for (char c : message) sum = uint8_t(sum + uint8_t(c));
    message += char(-sum);

    std::vector<int16_t> sound;
    double phase = 0, end = 0;
    const auto bit = [&](bool one) {
        for (end += 8000.0 / 1200; double(sound.size()) < end;) {
            phase += 6.283185307179586 * (one ? 1200 : 2200) / 8000;
            sound.push_back(int16_t(4000 * std::sin(phase)));
        }
    };
    for (int i = 0; i < 300; ++i) bit(i & 1);
    for (int i = 0; i < 180; ++i) bit(true);
    for (char c : message) {
        bit(false);
        for (int i = 0; i < 8; ++i) bit(c >> i & 1);
        bit(true);
    }
    return sound;
}

// The Russian way: the called modem goes off hook, asks with 500 Hz for 100 ms, and
// the exchange answers with two of six tones for 40 ms a digit, without gaps. The
// packet goes round and round: a start, the caller's category, and the seven digits
// from the last to the first. Of two alike the second, as one reads the number, is
// another pair, so that they can be told apart. That it is this one, and not the
// second to be sent, is what the 4.03 firmware expects.
inline std::vector<int16_t> russian_caller_id(const std::string &number, char category) {
    static const int START = 10, AGAIN = 11, PAIRS[12][2] = {
        {1300, 1500}, {700, 900}, {700, 1100}, {900, 1100}, {700, 1300}, {900, 1300},
        {1100, 1300}, {700, 1500}, {900, 1500}, {1100, 1500}, {1100, 1700}, {1300, 1700}};
    std::vector<int> codes;
    for (char c : number + category) codes.push_back(!codes.empty() && codes.back() == c - '0' ? AGAIN : c - '0');
    codes.push_back(START);
    std::reverse(codes.begin(), codes.end());
    std::vector<int16_t> sound;
    for (int round = 0; round < 2; ++round)
        for (int code : codes)
            for (int i = 0; i < 320; ++i) sound.push_back(tones(sound.size(), PAIRS[code][0], PAIRS[code][1]));
    return sound;
}

// Hears that request, once 60 ms of it have come: 20 ms blocks.
class RussianRequest {
public:
    bool listen(int16_t sample) {
        const double angle = 6.283185307179586 * 500 / 8000 * filled_;
        a_ += sample * std::cos(angle);
        b_ += sample * std::sin(angle);
        energy_ += double(sample) * sample;
        if (++filled_ < 160) return false;
        const bool on = energy_ > 160 * 10000.0 && (a_ * a_ + b_ * b_) / 80 > 0.8 * energy_;
        runs_ = on ? runs_ + 1 : 0;
        a_ = b_ = energy_ = filled_ = 0;
        return runs_ == 3;
    }

private:
    double a_ = 0, b_ = 0, energy_ = 0;
    int filled_ = 0, runs_ = 0;
};

} // namespace courier_board
