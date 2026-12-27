/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: its stored settings.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// Where the 403 firmware keeps its profile in the settings EEPROM. Every place
// here was found by giving the command, saving with AT&W and seeing what moved.
#include "courieremulib.h"

#include <cstdlib>
#include <cstring>

#include "factory_settings.hpp"

namespace {

struct Field { const char *name; uint8_t at, shift, mask, most; };
constexpr Field FIELDS[] = {
    {"F", 0x00, 0, 0x01, 1},   {"P", 0x00, 2, 0x01, 1},   {"X", 0x00, 4, 0x07, 7},   {"B", 0x02, 0, 0x01, 1},
    {"M", 0x02, 3, 0x03, 3},   {"L", 0x02, 6, 0x03, 3},   {"&G", 0x03, 0, 0x03, 2},  {"&B", 0x03, 3, 0x03, 2},
    {"&A", 0x03, 6, 0x03, 3},  {"&K", 0x04, 0, 0x03, 3},  {"&H", 0x04, 5, 0x03, 3},  {"&M", 0x05, 0, 0x07, 5},
    {"&I", 0x05, 4, 0x07, 5},  {"&R", 0x06, 0, 0x03, 2},  {"&Y", 0x07, 0, 0x03, 3},  {"&P", 0x08, 0, 0x01, 1},
    {"&L", 0x08, 2, 0x01, 1},  {"&S", 0x09, 0, 0x07, 5},  {"&U", 0x0c, 0, 0x3f, 39}, {"&N", 0x0d, 0, 0x3f, 39},
};

int register_at(int n) {
    if (n == 0) return 0x13;
    if (n >= 2 && n <= 15) return 0x12 + n;
    if (n == 19) return 0x22;
    if (n >= 21 && n <= 29) return 0x23 + n - 21;
    if (n >= 31 && n <= 44) return 0x2c + n - 31;
    if (n == 51) return 0x3a;
    if (n >= 53 && n <= 61) return 0x3b + n - 53;
    return n == 69 ? 0x44 : -1;
}

bool find(const char *name, Field &field) {
    for (const auto &f : FIELDS) if (!std::strcmp(f.name, name)) { field = f; return true; }
    if (name[0] != 'S' || name[1] < '0' || name[1] > '9') return false;
    const int at = register_at(std::atoi(name + 1));
    field = {name, uint8_t(at), 0, 0xff, 0xff};
    return at >= 0;
}

// The last byte is the sum of all but itself and its neighbour.
uint8_t checksum(const uint8_t *s) {
    unsigned sum = 0;
    for (int i = 0; i < 510; ++i) sum += s[i];
    return uint8_t(sum);
}

// What the modem was sold with, which its firmware reads when it starts: records of a
// byte each, kept three times, every time in another code, and two must agree. ATY14
// shows them. Fax is bit 0 of the one after FEATURES. FEATURES also has bits for HST,
// 1, and fax, 2, which no firmware we have looks at, and for V.34 and V.FC, 8: without
// that ATI7 leaves them out, but calls use V.34 as before.
constexpr size_t FEATURES = 0xbc, COUNTRY = 0xcb;
constexpr int FIRST = COURIER_FEATURE_TERBO | COURIER_FEATURE_V90;
uint8_t decoded(const uint8_t *r) {
    const uint8_t a = uint8_t((r[0] >> 2 | r[0] << 6) + 5), b = uint8_t((r[1] << 1 | r[1] >> 7) - 15), c = r[2] ^ 0x1d;
    return a == b || a == c ? a : b == c ? b : 0;
}
void encode(uint8_t *r, uint8_t value) {
    const uint8_t a = uint8_t(value - 5), b = uint8_t(value + 15);
    r[0] = uint8_t(a << 2 | a >> 6);
    r[1] = uint8_t(b >> 1 | b << 7);
    r[2] = value ^ 0x1d;
}

// Numbers are packed five bits to a character, and zero ends one.
constexpr char CHARACTERS[] = " 0123456789@,!#*?/PRTW()-;";
constexpr int phone_at(int slot) { return 0xfd + 24 * slot; }

} // namespace

extern "C" {

void courier_settings_factory(uint8_t *s) { std::memcpy(s, courier_board::FACTORY_SETTINGS, COURIER_SETTINGS_SIZE); }
int courier_settings_valid(const uint8_t *s) { return s[511] == checksum(s); }

int courier_settings_get(const uint8_t *s, const char *name) {
    if (!std::strcmp(name, "FEATURES")) return (decoded(s + FEATURES) & FIRST) | (decoded(s + FEATURES + 3) & 1 ? COURIER_FEATURE_FAX : 0);
    if (!std::strcmp(name, "COUNTRY")) return decoded(s + COUNTRY);
    if (!std::strcmp(name, "&T")) return s[0x08] & 0x20 ? 4 : 5;
    Field f;
    return find(name, f) ? s[f.at] >> f.shift & f.mask : -1;
}
int courier_settings_set(uint8_t *s, const char *name, int value) {
    if (!std::strcmp(name, "FEATURES")) {
        if (value & ~(FIRST | COURIER_FEATURE_FAX)) return -1;
        encode(s + FEATURES, uint8_t((decoded(s + FEATURES) & ~FIRST) | (value & FIRST)));
        encode(s + FEATURES + 3, uint8_t((decoded(s + FEATURES + 3) & ~1) | (value & COURIER_FEATURE_FAX ? 1 : 0)));
        s[511] = checksum(s);
        return 0;
    }
    if (!std::strcmp(name, "COUNTRY")) {
        if (value < 0 || value > 0xff) return -1;
        encode(s + COUNTRY, uint8_t(value));
        s[511] = checksum(s);
        return 0;
    }
    Field f{"&T", 0x08, 5, 0x01, 1};
    if (!std::strcmp(name, "&T")) {
        if (value != 4 && value != 5) return -1;
        value = value == 4;
    } else if (!find(name, f)) return -1;
    if (value < 0 || value > f.most) return -1;
    s[f.at] = uint8_t((s[f.at] & ~(f.mask << f.shift)) | value << f.shift);
    s[511] = checksum(s);
    return 0;
}

void courier_settings_get_phone(const uint8_t *s, int slot, char *number) {
    int length = 0;
    for (int bit = 0; slot >= 0 && slot < COURIER_PHONES && length < COURIER_PHONE_LENGTH; bit += 5) {
        const uint8_t *p = s + phone_at(slot) + bit / 8;
        const unsigned code = (p[0] << 8 | p[1]) >> (11 - bit % 8) & 31;
        if (!code) break;
        number[length++] = code < sizeof CHARACTERS - 1 ? CHARACTERS[code] : '?';
    }
    number[length] = 0;
}
int courier_settings_set_phone(uint8_t *s, int slot, const char *number) {
    if (slot < 0 || slot >= COURIER_PHONES || std::strlen(number) > COURIER_PHONE_LENGTH) return -1;
    uint8_t packed[24]{};
    for (int bit = 0; *number; ++number, bit += 5) {
        const char *c = std::strchr(CHARACTERS + 1, *number);
        if (!c || *c == '?') return -1;
        const unsigned code = unsigned(c - CHARACTERS) << (11 - bit % 8);
        packed[bit / 8] |= uint8_t(code >> 8);
        packed[bit / 8 + 1] |= uint8_t(code);
    }
    std::memcpy(s + phone_at(slot), packed, sizeof packed);
    s[511] = checksum(s);
    return 0;
}
}
