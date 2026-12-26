/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier stored settings and DTMF receiver tests.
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
