/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier stored settings, telephone line, flash and watchdog tests.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <gtest/gtest.h>

#include "../../../src/char/courier/boot_block_flash.hpp"
#include "../../../src/char/courier/courieremulib.h"
#include "../../../src/char/courier/telephone.hpp"

namespace {

std::vector<uint8_t>
factory()
{
    std::vector<uint8_t> settings(COURIER_SETTINGS_SIZE);

    courier_settings_factory(settings.data());
    return settings;
}

/* The digits heard in ms of two tones. */
std::string
listen(courier_board::DtmfReceiver &receiver, double low, double high, int ms, double level = 4000)
{
    std::string heard;

    for (int i = 0; i < ms * 8; i++) {
        const double t = i * 2 * 3.14159265358979 / 8000;
        if (const char digit = receiver.listen(int16_t(level * (std::sin(low * t) + std::sin(high * t)))))
            heard += digit;
    }
    return heard;
}

} // namespace

TEST(CourierSettings, FactoryImageIsValid)
{
    auto settings = factory();

    EXPECT_TRUE(courier_settings_valid(settings.data()));
    settings[0] ^= 0xff;
    EXPECT_FALSE(courier_settings_valid(settings.data()));
}

TEST(CourierSettings, ChangesStayValidAndApart)
{
    auto      settings = factory();
    const int s7       = courier_settings_get(settings.data(), "S7");

    EXPECT_EQ(courier_settings_set(settings.data(), "S0", 3), 0);
    EXPECT_EQ(courier_settings_set(settings.data(), "&B", 2), 0);
    EXPECT_EQ(courier_settings_get(settings.data(), "S0"), 3);
    EXPECT_EQ(courier_settings_get(settings.data(), "&B"), 2);
    EXPECT_EQ(courier_settings_get(settings.data(), "S7"), s7);
    EXPECT_TRUE(courier_settings_valid(settings.data()));
}

TEST(CourierSettings, RejectsWhatDoesNotFit)
{
    auto       settings = factory();
    const auto before   = settings;

    EXPECT_EQ(courier_settings_get(settings.data(), "&D"), -1);
    EXPECT_EQ(courier_settings_set(settings.data(), "S0", 256), -1);
    EXPECT_EQ(courier_settings_set(settings.data(), "nonsense", 1), -1);
    EXPECT_EQ(settings, before);
}

TEST(CourierSettings, KeepsTelephoneNumbers)
{
    auto settings = factory();
    char number[COURIER_PHONE_LENGTH + 1];

    EXPECT_EQ(courier_settings_set_phone(settings.data(), 5, "9,555-0102"), 0);
    courier_settings_get_phone(settings.data(), 5, number);
    EXPECT_STREQ(number, "9,555-0102");
    courier_settings_get_phone(settings.data(), 4, number);
    EXPECT_STREQ(number, "");

    EXPECT_EQ(courier_settings_set_phone(settings.data(), 0, "hello"), -1);
    EXPECT_EQ(courier_settings_set_phone(settings.data(), 0, std::string(COURIER_PHONE_LENGTH + 1, '1').c_str()), -1);
    EXPECT_TRUE(courier_settings_valid(settings.data()));
}

TEST(CourierLine, HearsEachDigitOnce)
{
    static const double         rows[]    = { 697, 770, 852, 941 };
    static const double         columns[] = { 1209, 1336, 1477, 1633 };
    courier_board::DtmfReceiver receiver;
    std::string                 heard;

    for (const double row : rows)
        for (const double column : columns) {
            heard += listen(receiver, row, column, 80);
            heard += listen(receiver, 0, 0, 80);
        }
    EXPECT_EQ(heard, "123A456B789C*0#D");
}

TEST(CourierLine, HearsNoDigitInOtherSounds)
{
    courier_board::DtmfReceiver receiver;

    EXPECT_EQ(listen(receiver, 350, 440, 200), "");      /* dial tone */
    EXPECT_EQ(listen(receiver, 697, 697, 200), "");      /* half of one */
    EXPECT_EQ(listen(receiver, 697, 1209, 20), "");      /* too short */
    receiver.reset();
    EXPECT_EQ(listen(receiver, 697, 1209, 200, 20), ""); /* too faint */
}

/* Whether a stretch of sound is 1200 Hz, a 1, rather than 2200. */
static bool
is_mark(const std::vector<int16_t> &sound, double from)
{
    double power[2];

    for (int i = 0; i < 2; i++) {
        const double step = 6.283185307179586 * (i ? 1200 : 2200) / 8000;
        double       a = 0, b = 0;
        for (size_t t = size_t(from); (t < size_t(from + 8000.0 / 1200)) && (t < sound.size()); t++) {
            a += sound[t] * std::cos(step * double(t));
            b += sound[t] * std::sin(step * double(t));
        }
        power[i] = a * a + b * b;
    }
    return power[1] > power[0];
}

TEST(CourierLine, SaysWhoCalls)
{
    const auto  sound = courier_board::caller_id("12271130", "5550101", "P");
    const auto  bit   = [&sound](size_t n) { return is_mark(sound, double(n) * 8000 / 1200); };
    std::string message;
    uint8_t     sum = 0;

    for (size_t n = 310; n < 480; n++)
        EXPECT_TRUE(bit(n));
    for (size_t at = 480; (at + 10) * 8000 / 1200 <= sound.size(); at += 10) {
        uint8_t byte = 0;
        EXPECT_FALSE(bit(at));
        for (int i = 0; i < 8; i++)
            byte |= uint8_t(bit(at + 1 + i) << i);
        EXPECT_TRUE(bit(at + 9));
        message += char(byte);
        sum = uint8_t(sum + byte);
    }
    EXPECT_EQ(sum, 0);
    EXPECT_EQ(message.substr(0, message.size() - 1), "\x80\x16\x01\x08" "12271130" "\x02\x07" "5550101" "\x08\x01" "P");
}

/* The Russian packet goes backwards, and of two digits alike the second to be read is
   a pair of tones of its own. */
TEST(CourierLine, SaysWhoCallsInRussia)
{
    static const int TONES[] = { 700, 900, 1100, 1300, 1500, 1700 };
    const auto       sound   = courier_board::russian_caller_id("5550101", '1');
    std::vector<int> pairs;

    for (size_t at = 0; at + 320 <= sound.size(); at += 320) {
        int pair = 0;
        for (int i = 0; i < 6; i++) {
            const double step = 6.283185307179586 * TONES[i] / 8000;
            double       a = 0, b = 0;
            for (int t = 0; t < 320; t++) {
                a += sound[at + t] * std::cos(step * t);
                b += sound[at + t] * std::sin(step * t);
            }
            if ((std::sqrt(a * a + b * b) / 160) > 2000)
                pair |= 1 << i;
        }
        pairs.push_back(pair);
    }
    const std::vector<int> once = { 0x24, 0x28, 0x03, 0x18, 0x03, 0x18, 0x0a, 0x28, 0x0a };
    std::vector<int>       twice(once);
    twice.insert(twice.end(), once.begin(), once.end());
    EXPECT_EQ(pairs, twice);

    courier_board::RussianRequest request;
    int                           heard[2] = {};
    for (int i = 0; i < 2; i++)
        for (int t = 0; t < 800; t++)
            heard[i] += request.listen(int16_t(8000 * std::sin(6.283185307179586 * (i ? 500 : 700) * t / 8000)));
    EXPECT_EQ(heard[0], 0);
    EXPECT_EQ(heard[1], 1);
}

/* The flash of the 20 and 25 MHz models, as the firmware's loader uses it. */
TEST(CourierBoard, RewritesItsFlash)
{
    using courier_board::BootBlockFlash;
    std::vector<uint8_t> data(BootBlockFlash::SIZE, 0x5a);
    BootBlockFlash       flash(data.data());

    flash.write(0x7fff0, 0x90, 0xffff, true);
    EXPECT_FALSE(flash.array());
    EXPECT_EQ(flash.read(0x7fff0) | flash.read(0x7fff1) << 8, 0x0089);
    EXPECT_EQ(flash.read(0x7fff2) | flash.read(0x7fff3) << 8, 0x4470);
    flash.write(0x7fff0, 0xff, 0xffff, true);
    EXPECT_TRUE(flash.array());

    /* Nothing is erased or written without the programming voltage. */
    flash.write(0x60000, 0x20, 0xffff, false);
    flash.write(0x60000, 0xd0, 0xffff, false);
    EXPECT_EQ(flash.read(0x60000), 0xa8);
    EXPECT_EQ(flash.changes, 0u);
    flash.write(0x60000, 0x50, 0xffff, true);
    EXPECT_EQ(flash.read(0x60000), 0x80);

    /* The block and no more. */
    flash.write(0x60000, 0x20, 0xffff, true);
    flash.write(0x60000, 0xd0, 0xffff, true);
    EXPECT_EQ(data[0x5ffff], 0x5a);
    EXPECT_EQ(data[0x60000], 0xff);
    EXPECT_EQ(data[0x77fff], 0xff);
    EXPECT_EQ(data[0x78000], 0x5a);

    /* Programming only clears bits. */
    for (uint16_t word : { 0x12f0, 0xff3c }) {
        flash.write(0x60010, 0x40, 0xffff, true);
        flash.write(0x60010, word, 0xffff, true);
    }
    EXPECT_EQ(flash.read(0x60010), 0x80);
    EXPECT_EQ(data[0x60010], 0x30);
    EXPECT_EQ(data[0x60011], 0x12);
    EXPECT_EQ(flash.changes, 3u);
}

/* A program that pulses the watchdog once, goes off hook half a second later
 * and hangs. A second after that the board has to start it again. */
TEST(CourierBoard, StartsAgainWhenItsFirmwareHangs)
{
    static const uint8_t reset[]   = { 0xfa, 0xba, 0xa4, 0xff,         /* cli; mov dx,0ffa4h */
                                       0xea, 0x00, 0x00, 0x00, 0xf0 }; /* jmp 0f000h:0 */
    static const uint8_t program[] = { 0xb0, 0x40, 0xe6, 0x00,         /* mov al,40h; out 0,al */
                                       0xb0, 0x00, 0xe6, 0x00,         /* mov al,0; out 0,al */
                                       0xbb, 0x1a, 0x00,               /* mov bx,26 */
                                       0x31, 0xc9, 0xe2, 0xfe,         /* xor cx,cx; loop $ */
                                       0x4b, 0x75, 0xf9,               /* dec bx; jnz (the xor) */
                                       0xb0, 0x01, 0xe6, 0x10,         /* mov al,1; out 10h,al */
                                       0xeb, 0xfe };                   /* jmp $ */
    static const uint8_t timer[]   = { 0xc7, 0x06, 0x32, 0xff, 0x70, 0x62 }; /* the 20 MHz model's */
    std::vector<uint8_t> rom(COURIER_ROM_SIZE, 0xff);

    std::memcpy(&rom[0], "USRobotics", 10);
    std::memcpy(&rom[0x100], timer, sizeof timer);
    std::memcpy(&rom[COURIER_ROM_SIZE - 0x10000], program, sizeof program);
    std::memcpy(&rom[COURIER_ROM_SIZE - 16], reset, sizeof reset);

    courier_t *modem = courier_new(rom.data(), rom.size(), nullptr, 0, nullptr, COURIER_BOARD_INTERNAL);
    ASSERT_NE(modem, nullptr);
    for (int start = 0; start < 3; start++) {
        courier_run(modem, 250000);
        EXPECT_FALSE(courier_off_hook(modem));
        courier_run(modem, 1000000);
        EXPECT_TRUE(courier_off_hook(modem));
        courier_run(modem, 250000);
    }
    courier_free(modem);
}
