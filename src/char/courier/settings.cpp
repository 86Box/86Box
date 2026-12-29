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
// Where the firmware keeps its profile in the settings. Every place
// here was found by giving the command, saving with AT&W and seeing what moved.
#include "courieremulib.h"

#include <cstdlib>
#include <cstring>

#include "factory_settings.hpp"
#include "modem.hpp"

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

uint8_t sum(const uint8_t *s, size_t size) {
    unsigned total = 0;
    while (size) total += s[--size];
    return uint8_t(total);
}
uint16_t crc(const uint8_t *s, size_t size, unsigned c = 0xffff) {
    for (size_t i = 0; i < size; ++i) {
        c ^= s[i];
        for (int bit = 0; bit < 8; ++bit) c = c >> 1 ^ (c & 1 ? 0x8408 : 0);
    }
    return uint16_t(c);
}

// The V.92 model's settings are four records, of which the firmware writes a new
// one each time and erases the others when they are full. The last to be written
// has the highest number. Whether it is right is its CRC, over all before it.
constexpr size_t RECORD = 0x1000, SUM = 0xfa1, NUMBER = 0xffa, CRC = 0xffe;
uint32_t number(const uint8_t *r) { return r[NUMBER] | r[NUMBER + 1] << 8 | uint32_t(r[NUMBER + 2] | r[NUMBER + 3] << 8) << 16; }
void seal(uint8_t *r) {
    r[SUM] = sum(r, SUM);
    const uint16_t c = crc(r, CRC);
    r[CRC] = uint8_t(c);
    r[CRC + 1] = uint8_t(c >> 8);
}

// The I-modem has four such records too, whose CRC starts from another value. See
// CourierEmu, docs/imodem-config-sector.md.
constexpr unsigned IMODEM_SEED = 0x169e;
constexpr size_t LINE_TYPE = 0x1b0; // *W, as a digit
constexpr size_t DATA_NUMBER = 0x1f1, NUMBER_LENGTH = 21; // *P2
void imodem_seal(uint8_t *r) {
    const uint16_t c = crc(r, CRC, IMODEM_SEED);
    r[CRC] = uint8_t(c);
    r[CRC + 1] = uint8_t(c >> 8);
}
// The one in use, or NULL.
const uint8_t *imodem_record(const uint8_t *s) {
    const uint8_t *best = nullptr;
    for (const uint8_t *r = s; r < s + 4 * RECORD; r += RECORD)
        if (crc(r, CRC, IMODEM_SEED) == (r[CRC] | r[CRC + 1] << 8) && (!best || number(r) > number(best))) best = r;
    return best;
}
void imodem_factory(uint8_t *s) {
    using namespace courier_board;
    std::memset(s, 0xff, COURIER_IMODEM_SETTINGS_SIZE);
    // What it was sold with, as on the 403 that was read: without these ATI7 leaves
    // out HST, V.34 and fax. Byte 0 says by clear bits which are given.
    static constexpr uint8_t sold[] = {0xfa, 0x1f, 0x1e, 0x07, 0x1e, 0x00, 0x00};
    std::memcpy(s, sold, sizeof sold);
    // The line's law has been chosen, and is A-law, *W=2A: on mu-law it does not find
    // out what kind of digital call it answers.
    s[0x2e] = 1;
    s[0x2f] = 0xfe;
    // The line: National ISDN-1, *W=2, one modem, *M=0, en bloc, *O=0, and any TEI,
    // *T1=0 and *T2=0. The SPIDs and numbers between are empty. That one of the
    // switch types makes and takes calls without them.
    s[LINE_TYPE] = '2';
    s[0x1b1] = '0';
    std::memset(s + 0x1b2, 0, 0x206 - 0x1b2);
    std::memset(s + 0x206, '0', 5);
    static constexpr uint8_t versions[] = {7, 0, 8, 0};
    std::memcpy(s + 0x20b, versions, sizeof versions);
    std::memcpy(s + 0x24d, FACTORY_PROFILE_IMODEM, sizeof FACTORY_PROFILE_IMODEM);
    s[0x25e] = 0x06; // &C1&D2, which this one stores: the others start so
    static constexpr uint8_t number[] = {1, 0, 1, 0};
    std::memcpy(s + NUMBER, number, sizeof number);
    imodem_seal(s);
}
// Its country is the third byte, given if bit 1 of the first is clear.
int imodem_get(const uint8_t *s, const char *name) {
    const uint8_t *r = imodem_record(s);
    if (r && !std::strcmp(name, "COUNTRY")) return r[0] & 2 ? 0 : r[2];
    if (r && !std::strcmp(name, "*W") && r[LINE_TYPE] >= '0' && r[LINE_TYPE] <= '6') return r[LINE_TYPE] - '0';
    return -1;
}
int imodem_set(uint8_t *s, const char *name, int value) {
    const uint8_t *used = imodem_record(s);
    if (!used || value < 0) return -1;
    uint8_t *r = s + (used - s);
    if (!std::strcmp(name, "COUNTRY") && value <= 0xff) {
        r[0] &= uint8_t(~0x02);
        r[2] = uint8_t(value);
    } else if (!std::strcmp(name, "*W") && value <= 6) r[LINE_TYPE] = uint8_t('0' + value);
    else return -1;
    imodem_seal(r);
    return 0;
}

// The profile of either model, from its first byte.
struct Profile {
    const uint8_t *at = nullptr, *record = nullptr;
    int phones = 0;
};
Profile profile(const uint8_t *s, size_t size) {
    if (size == COURIER_SETTINGS_SIZE) return {s, s, 0xfd};
    const uint8_t *best = nullptr;
    if (size == COURIER_V92_SETTINGS_SIZE)
        for (const uint8_t *r = s; r < s + size; r += RECORD)
            if (number(r) != 0xffffffff && crc(r, CRC) == (r[CRC] | r[CRC + 1] << 8) && (!best || number(r) > number(best))) best = r;
    return best ? Profile{best + 0x1d, best, 0x3d8 - 0x1d} : Profile{};
}
// The last byte of an EEPROM is the sum of all but itself and its neighbour.
void changed(uint8_t *s, size_t size, const Profile &p) {
    if (size == COURIER_SETTINGS_SIZE) s[511] = sum(s, 510);
    else seal(s + (p.record - s));
}

// What the modem was sold with, which its firmware reads when it starts. The V.92
// model has it in plain bytes, with a clear bit in the record's first for each that
// is given. The EEPROM has each byte three times, every time in another code, and
// two must agree. Fax is bit 0 of the second byte in both. The first also has bits
// for HST, 1, and fax, 2, which no firmware we have looks at, and for V.34 and V.FC,
// 8: without that ATI7 leaves them out, but calls use V.34 as before.
constexpr size_t FEATURES = 0xbc;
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
// The country is the byte before the features on the V.92 model, and another of
// those records in the EEPROM.
constexpr size_t COUNTRY = 0xcb;
int country(const uint8_t *s, size_t size, const Profile &p) {
    return size == COURIER_SETTINGS_SIZE ? decoded(s + COUNTRY) : p.record[0] & 2 ? 0 : p.record[1];
}
void set_country(uint8_t *s, size_t size, const Profile &p, int value) {
    if (size == COURIER_SETTINGS_SIZE) { encode(s + COUNTRY, uint8_t(value)); return; }
    uint8_t *r = s + (p.record - s);
    r[0] &= uint8_t(~0x02);
    r[1] = uint8_t(value);
}
void feature_bytes(const uint8_t *s, size_t size, const Profile &p, uint8_t &first, uint8_t &second) {
    const bool eeprom = size == COURIER_SETTINGS_SIZE;
    first = eeprom ? decoded(s + FEATURES) : p.record[0] & 4 ? 0 : p.record[2];
    second = eeprom ? decoded(s + FEATURES + 3) : p.record[0] & 8 ? 0 : p.record[3];
}
int features(const uint8_t *s, size_t size, const Profile &p) {
    uint8_t first, second;
    feature_bytes(s, size, p, first, second);
    return (first & FIRST) | (second & 1 ? COURIER_FEATURE_FAX : 0);
}
void set_features(uint8_t *s, size_t size, const Profile &p, int value) {
    uint8_t first, second;
    feature_bytes(s, size, p, first, second);
    first = uint8_t((first & ~FIRST) | (value & FIRST));
    second = uint8_t((second & ~1) | (value & COURIER_FEATURE_FAX ? 1 : 0));
    if (size == COURIER_SETTINGS_SIZE) {
        encode(s + FEATURES, first);
        encode(s + FEATURES + 3, second);
    } else {
        uint8_t *r = s + (p.record - s);
        r[0] &= uint8_t(~0x0c);
        r[2] = first;
        r[3] = second;
    }
}

// Numbers are packed five bits to a character, and zero ends one.
constexpr char CHARACTERS[] = " 0123456789@,!#*?/PRTW()-;";
constexpr int PHONE = 24;

} // namespace

std::string courier_board::imodem_number(const uint8_t *settings) {
    std::string digits;
    if (const uint8_t *r = imodem_record(settings))
        for (const uint8_t *c = r + DATA_NUMBER; c < r + DATA_NUMBER + NUMBER_LENGTH && *c >= '0' && *c <= '9'; ++c) digits += char(*c);
    return digits;
}

extern "C" {

size_t courier_settings_size(int model) {
    if (model == COURIER_MODEL_IMODEM) return COURIER_IMODEM_SETTINGS_SIZE;
    if (model == COURIER_MODEL_MEGAHERTZ || model == COURIER_MODEL_XJ1560) return COURIER_MEGAHERTZ_SETTINGS_SIZE;
    if (model == COURIER_MODEL_HST) return COURIER_HST_SETTINGS_SIZE;
    return model == COURIER_MODEL_V92 ? COURIER_V92_SETTINGS_SIZE : COURIER_SETTINGS_SIZE;
}

void courier_settings_factory(uint8_t *s, size_t size) {
    using namespace courier_board;
    if (size == COURIER_SETTINGS_SIZE) std::memcpy(s, FACTORY_SETTINGS, size);
    if (size == COURIER_IMODEM_SETTINGS_SIZE) imodem_factory(s);
    if (size == COURIER_HST_SETTINGS_SIZE) std::memset(s, 0xff, size); // the modem makes its own of an empty one
    if (size == COURIER_MEGAHERTZ_SETTINGS_SIZE) { // as their firmware files have them
        std::memset(s, 0xff, size);
        std::memset(s, 0, 0x200);
    }
    if (size != COURIER_V92_SETTINGS_SIZE) return;
    std::memset(s, 0xff, size);
    std::memset(s, 0, SUM);
    // The features that the maker sold it with, as on the board that was read. A
    // clear bit in byte 0 says which of the four bytes after it are given; that
    // board has them all, but the country, byte 1, is left at the firmware's own.
    // Byte 2 has V.90; bit 2 of byte 4, among other things, remote access and ATY15.
    s[0] = 0xc2;
    s[2] = 0x1f;
    s[3] = 0x07;
    s[4] = 0x1e;
    std::memcpy(s + 0x1d, FACTORY_PROFILE_V92, sizeof FACTORY_PROFILE_V92);
    // What it also saves, of which E44h on are S71 to S73.
    for (const auto &x : FACTORY_REST_V92) s[x.at] = x.value;
    s[NUMBER] = 1;
    s[NUMBER + 1] = s[NUMBER + 2] = s[NUMBER + 3] = 0;
    seal(s);
}
int courier_settings_valid(const uint8_t *s, size_t size) {
    if (size == COURIER_IMODEM_SETTINGS_SIZE) return imodem_record(s) != nullptr;
    if (size == COURIER_MEGAHERTZ_SETTINGS_SIZE) return 0; // not known how to tell
    const Profile p = profile(s, size);
    return p.at && (size != COURIER_SETTINGS_SIZE || s[511] == sum(s, 510));
}

int courier_settings_get(const uint8_t *s, size_t size, const char *name) {
    if (size == COURIER_IMODEM_SETTINGS_SIZE) return imodem_get(s, name);
    const Profile p = profile(s, size);
    if (!p.at) return -1;
    if (!std::strcmp(name, "FEATURES")) return features(s, size, p);
    if (!std::strcmp(name, "COUNTRY")) return country(s, size, p);
    if (!std::strcmp(name, "&T")) return p.at[0x08] & 0x20 ? 4 : 5;
    Field f;
    return find(name, f) ? p.at[f.at] >> f.shift & f.mask : -1;
}
int courier_settings_set(uint8_t *s, size_t size, const char *name, int value) {
    if (size == COURIER_IMODEM_SETTINGS_SIZE) return imodem_set(s, name, value);
    const Profile p = profile(s, size);
    if (!p.at) return -1;
    if (!std::strcmp(name, "FEATURES")) {
        if (value & ~(FIRST | COURIER_FEATURE_FAX)) return -1;
        set_features(s, size, p, value);
        changed(s, size, p);
        return 0;
    }
    if (!std::strcmp(name, "COUNTRY")) {
        if (value < 0 || value > 0xff) return -1;
        set_country(s, size, p, value);
        changed(s, size, p);
        return 0;
    }
    Field f{"&T", 0x08, 5, 0x01, 1};
    if (!std::strcmp(name, "&T")) {
        if (value != 4 && value != 5) return -1;
        value = value == 4;
    } else if (!find(name, f)) return -1;
    if (value < 0 || value > f.most) return -1;
    uint8_t &byte = s[p.at - s + f.at];
    byte = uint8_t((byte & ~(f.mask << f.shift)) | value << f.shift);
    changed(s, size, p);
    return 0;
}

void courier_settings_get_phone(const uint8_t *s, size_t size, int slot, char *number) {
    const Profile profiled = profile(s, size);
    int length = 0;
    for (int bit = 0; profiled.at && slot >= 0 && slot < COURIER_PHONES && length < COURIER_PHONE_LENGTH; bit += 5) {
        const uint8_t *p = profiled.at + profiled.phones + PHONE * slot + bit / 8;
        const unsigned code = (p[0] << 8 | p[1]) >> (11 - bit % 8) & 31;
        if (!code) break;
        number[length++] = code < sizeof CHARACTERS - 1 ? CHARACTERS[code] : '?';
    }
    number[length] = 0;
}
int courier_settings_set_phone(uint8_t *s, size_t size, int slot, const char *number) {
    const Profile p = profile(s, size);
    if (!p.at || slot < 0 || slot >= COURIER_PHONES || std::strlen(number) > COURIER_PHONE_LENGTH) return -1;
    uint8_t packed[PHONE]{};
    for (int bit = 0; *number; ++number, bit += 5) {
        const char *c = std::strchr(CHARACTERS + 1, *number);
        if (!c || *c == '?') return -1;
        const unsigned code = unsigned(c - CHARACTERS) << (11 - bit % 8);
        packed[bit / 8] |= uint8_t(code >> 8);
        packed[bit / 8 + 1] |= uint8_t(code);
    }
    std::memcpy(s + (p.at - s) + p.phones + PHONE * slot, packed, sizeof packed);
    changed(s, size, p);
    return 0;
}
}
