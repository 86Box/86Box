/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Modem ringback timing and audio tests.
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2025-2026 Jasmine Iwanek.
 */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <86box/modem/modem_sound.h>
#include "../../../src/device/modem/v90modem/v90modem_bridge.h"

int sound_sample_rate = 8000;
static void (*sound_callback)(int32_t *, uint16_t, void *);
static void *sound_callback_priv;

void *
sound_source_add_stream(uint8_t, void (*get_buffer)(int32_t *, uint16_t, void *), void *priv)
{
    sound_callback = get_buffer;
    sound_callback_priv = priv;
    return priv;
}

void
pclog(const char *, ...)
{
}

static const char *system_language   = "";
static const char *emulator_language = "";

void
plat_system_language(char *outbuf, int len)
{
    snprintf(outbuf, static_cast<size_t>(len), "%s", system_language);
}

void
plat_ui_language(char *outbuf, int len)
{
    snprintf(outbuf, static_cast<size_t>(len), "%s", emulator_language);
}

/* The handshake itself is not under test here. */
static int      pair_starts;
static int      pair_stops;
static uint32_t pair_gen;

uint32_t
v90m_pair_start(const char *, int, bool, bool, int, int)
{
    pair_starts++;
    return pair_gen;
}

void
v90m_pair_stop(uint32_t)
{
    pair_stops++;
}

void
v90m_pair_shutdown(void)
{
}

bool
v90m_pair_pop_sample(uint32_t, int16_t *, int16_t *)
{
    return false;
}

bool
v90m_pair_status(uint32_t gen, bool *, bool *, int *)
{
    return gen && gen == pair_gen;
}

void
sound_source_remove(void *source)
{
    EXPECT_NE(source, nullptr);
    if (source == sound_callback_priv) {
        sound_callback = nullptr;
        sound_callback_priv = nullptr;
    }
}
}

namespace {

int32_t
render_ms(uint32_t duration)
{
    int32_t peak = 0;
    uint32_t samples = duration * static_cast<uint32_t>(sound_sample_rate) / 1000;
    while (samples) {
        const auto count = static_cast<uint16_t>(std::min(samples, 32000u));
        std::vector<int32_t> buffer(static_cast<size_t>(count) * 2);
        sound_callback(buffer.data(), count, sound_callback_priv);
        for (const int32_t sample : buffer)
            peak = std::max(peak, std::abs(sample));
        samples -= count;
    }
    return peak;
}

} // namespace

TEST(ModemSound, DialTimingUsesS6S8S11AndVirtualDialTone)
{
    EXPECT_EQ(modem_sound_dial_ms("12", 2, 3, 90, 0, 1), 1760u);
    EXPECT_EQ(modem_sound_dial_ms("12", 5, 3, 50, 0, 0), 5800u);
    EXPECT_EQ(modem_sound_dial_ms("1,W2", 2, 3, 90, 0, 1), 5560u);
    EXPECT_EQ(modem_sound_dial_ms("2", 2, 3, 50, 1, 1), 2300u);
    EXPECT_EQ(modem_sound_dial_ms("1", 0, 0, 0, 0, 0), 600u);
}

TEST(ModemSound, DialAudioHonorsConfiguredToneAndGap)
{
    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    ASSERT_NE(sound_callback, nullptr);

    modem_sound_event(sound, MODEM_SOUND_DIAL, "12", MODEM_SOUND_DIAL_ARG(1, 0, 50, 0, 0));
    EXPECT_GT(render_ms(1000), 300);
    EXPECT_GT(render_ms(50), 300);
    EXPECT_LT(render_ms(50), 100);
    EXPECT_GT(render_ms(50), 300);
    EXPECT_LT(render_ms(50), 100);
    EXPECT_LT(render_ms(600), 100);
    modem_sound_close(sound);
}

TEST(ModemSound, RingbackCountMatchesRegionalCadenceAndAnswerTiming)
{
    struct Region {
        int id;
        uint32_t wait_ms;
        uint32_t cycle_ms;
        uint32_t silence_ms;
    };
    const Region regions[] = {
        { MODEM_SOUND_REGION_NORTH_AMERICA, 2600, 6000, 2200 },
        { MODEM_SOUND_REGION_UK, 2900, 3000, 450 },
        { MODEM_SOUND_REGION_EUROPE, 5000, 5000, 1200 },
        { MODEM_SOUND_REGION_JAPAN, 2800, 3000, 1200 },
        { MODEM_SOUND_REGION_FRANCE, 5000, 5000, 1700 },
        { MODEM_SOUND_REGION_LATIN_AMERICA, 5000, 5000, 1200 },
        { MODEM_SOUND_REGION_RUSSIA, 4000, 4000, 1000 },
        { MODEM_SOUND_REGION_CHINA, 5000, 5000, 1200 },
        { MODEM_SOUND_REGION_KOREA, 2800, 3000, 1200 },
        { MODEM_SOUND_REGION_HONG_KONG, 3900, 4000, 450 },
        { MODEM_SOUND_REGION_AUSTRALIA, 2900, 3000, 450 },
        { MODEM_SOUND_REGION_NEW_ZEALAND, 2900, 3000, 450 },
        { MODEM_SOUND_REGION_SOUTHERN_AFRICA, 2900, 3000, 450 },
        { MODEM_SOUND_REGION_ITALY, 5000, 5000, 1200 }
    };

    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    ASSERT_NE(sound_callback, nullptr);

    for (const auto &region : regions) {
        SCOPED_TRACE(region.id);
        modem_sound_set_region(sound, region.id);
        const uint32_t expected = MODEM_SOUND_RING_COUNT == 0 ? 0
            : region.wait_ms + (MODEM_SOUND_RING_COUNT - 1) * region.cycle_ms;
        EXPECT_EQ(modem_sound_ring_ms(sound), expected);

        modem_sound_event(sound, MODEM_SOUND_DIAL, "", MODEM_SOUND_DIAL_ARG(2, 0, 90, 0, 1));
        render_ms(modem_sound_dial_ms("", 2, 0, 90, 0, 1) + 1);
        for (int ring = 0; ring < MODEM_SOUND_RING_COUNT; ring++) {
            render_ms(100);
            EXPECT_GT(render_ms(100), 300);
            render_ms(region.silence_ms - 200);
            EXPECT_LT(render_ms(50), 100);
            uint32_t elapsed = region.silence_ms + 50;
            if (region.silence_ms == 450) { /* double ring */
                render_ms(700 - elapsed);
                EXPECT_GT(render_ms(50), 300);
                elapsed = 750;
            }
            if (ring + 1 < MODEM_SOUND_RING_COUNT)
                render_ms(region.cycle_ms - elapsed);
        }
    }

    const uint32_t default_wait = MODEM_SOUND_RING_COUNT == 0 ? 0
        : 2600 + (MODEM_SOUND_RING_COUNT - 1) * 6000;
    EXPECT_EQ(modem_sound_ring_ms(nullptr), default_wait);
    modem_sound_close(sound);
}

TEST(ModemSound, BusyToneStopsAfterItsReportedLength)
{
    struct Region {
        int id;
        uint32_t length_ms;
        uint32_t last_beep_ms;
    };
    const Region regions[] = {
        { MODEM_SOUND_REGION_NORTH_AMERICA, 3000, 2000 },
        { MODEM_SOUND_REGION_UK, 3000, 2250 },
        { MODEM_SOUND_REGION_EUROPE, 3840, 2880 },
        { MODEM_SOUND_REGION_JAPAN, 3000, 2000 },
        { MODEM_SOUND_REGION_LATIN_AMERICA, 3000, 2500 },
        { MODEM_SOUND_REGION_RUSSIA, 3200, 2400 },
        { MODEM_SOUND_REGION_CHINA, 3500, 2800 },
        { MODEM_SOUND_REGION_CZECH, 3300, 2640 }
    };

    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    for (const auto &region : regions) {
        SCOPED_TRACE(region.id);
        modem_sound_set_region(sound, region.id);
        EXPECT_EQ(modem_sound_busy_ms(sound), region.length_ms);
        modem_sound_event(sound, MODEM_SOUND_BUSY, NULL, 0);
        render_ms(region.last_beep_ms + 50);
        EXPECT_GT(render_ms(100), 300);
        render_ms(region.length_ms - region.last_beep_ms - 150);
        EXPECT_LT(render_ms(1000), 1);
    }
    modem_sound_close(sound);
}

TEST(ModemSound, EveryRegionHasTones)
{
    for (int region = 0; region < MODEM_SOUND_REGION_COUNT; region++) {
        SCOPED_TRACE(region);
        modem_line_tone_t tone;
        modem_line_tone_init(&tone, region, 8000);
        for (const int state : { MODEM_LINE_TONE_DIAL, MODEM_LINE_TONE_RINGBACK, MODEM_LINE_TONE_BUSY }) {
            int peak = 0;
            modem_line_tone_set_state(&tone, state);
            for (int i = 0; i < 800; i++)
                peak = std::max(peak, std::abs(static_cast<int>(modem_line_tone_sample(&tone))));
            EXPECT_GT(peak, 5000);
        }
    }
}

TEST(ModemSound, DialToneFollowsTheRegionalCadence)
{
    struct Cadence {
        int region;
        std::vector<int> edges_ms; /* alternately on and off, two cycles */
    };
    const Cadence cadences[] = {
        { MODEM_SOUND_REGION_EUROPE, { 4000 } },
        { MODEM_SOUND_REGION_ITALY, { 200, 200, 600, 1000, 200, 200, 600, 1000 } },
        { MODEM_SOUND_REGION_GREECE, { 200, 300, 700, 800, 200, 300, 700, 800 } },
        { MODEM_SOUND_REGION_CZECH, { 330, 330, 660, 660, 330, 330, 660, 660 } }
    };
    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    for (const auto &cadence : cadences) {
        SCOPED_TRACE(cadence.region);
        /* To the driver, then to the speaker. */
        modem_line_tone_t tone;
        modem_line_tone_init(&tone, cadence.region, 8000);
        modem_line_tone_set_state(&tone, MODEM_LINE_TONE_DIAL);
        modem_sound_set_region(sound, cadence.region);
        modem_sound_event(sound, MODEM_SOUND_DIAL, "", MODEM_SOUND_DIAL_ARG(4, 0, 90, 0, 0));
        bool on = true;
        for (const int length : cadence.edges_ms) {
            int peak = 0;
            for (int i = 0; i < length * 8; i++) {
                const int sample = std::abs(static_cast<int>(modem_line_tone_sample(&tone)));
                if (i >= 80 && i < length * 8 - 80)
                    peak = std::max(peak, sample);
            }
            render_ms(10);
            const int32_t speaker = render_ms(length - 20);
            render_ms(10);
            if (on) {
                EXPECT_GT(peak, 5000);
                EXPECT_GT(speaker, 300);
            } else {
                EXPECT_EQ(peak, 0);
                EXPECT_LT(speaker, 100);
            }
            on = !on;
        }
    }
    modem_sound_close(sound);
}

TEST(ModemSound, SteadyDialToneIgnoresTheCadence)
{
    modem_line_tone_t tone;
    modem_line_tone_init(&tone, MODEM_SOUND_REGION_ITALY, 8000);
    tone.steady_dial = 1;
    modem_line_tone_set_state(&tone, MODEM_LINE_TONE_DIAL);
    for (int ms = 0; ms < 2000; ms += 50) {
        int peak = 0;
        for (int i = 0; i < 400; i++)
            peak = std::max(peak, std::abs(static_cast<int>(modem_line_tone_sample(&tone))));
        EXPECT_GT(peak, 5000);
    }
}

TEST(ModemSound, AutomaticRegionFollowsTheLanguage)
{
    const struct {
        const char *language;
        int         region;
    } languages[] = {
        { "", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "C", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "C.UTF-8", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "POSIX", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "en-US", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "en-Latn-US", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "fr-CA", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "en", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "en-GB", MODEM_SOUND_REGION_UK },
        { "en_AU.UTF-8", MODEM_SOUND_REGION_AUSTRALIA },
        { "en_NZ:en_US", MODEM_SOUND_REGION_NEW_ZEALAND },
        { "de-DE", MODEM_SOUND_REGION_EUROPE },
        { "es-ES", MODEM_SOUND_REGION_EUROPE },
        { "ca_ES@valencia", MODEM_SOUND_REGION_EUROPE },
        { "pl", MODEM_SOUND_REGION_EUROPE },
        { "en-ZW", MODEM_SOUND_REGION_EUROPE },
        { "fil-PH", MODEM_SOUND_REGION_NORTH_AMERICA },
        { "pt-BR", MODEM_SOUND_REGION_LATIN_AMERICA },
        { "pt_BR.UTF-8", MODEM_SOUND_REGION_LATIN_AMERICA },
        { "PT-br", MODEM_SOUND_REGION_LATIN_AMERICA },
        { "pt-PT", MODEM_SOUND_REGION_EUROPE },
        { "es-419", MODEM_SOUND_REGION_LATIN_AMERICA },
        { "fi-FI", MODEM_SOUND_REGION_LATIN_AMERICA },
        { "fr-FR", MODEM_SOUND_REGION_FRANCE },
        { "it-IT", MODEM_SOUND_REGION_ITALY },
        { "it-CH", MODEM_SOUND_REGION_EUROPE },
        { "el-GR", MODEM_SOUND_REGION_GREECE },
        { "sr_RS@latin", MODEM_SOUND_REGION_GREECE },
        { "sr-Latn-RS", MODEM_SOUND_REGION_GREECE },
        { "cs-CZ", MODEM_SOUND_REGION_CZECH },
        { "uk-UA", MODEM_SOUND_REGION_RUSSIA },
        { "ja-JP", MODEM_SOUND_REGION_JAPAN },
        { "ko-KR", MODEM_SOUND_REGION_KOREA },
        { "zh-Hans-CN", MODEM_SOUND_REGION_CHINA },
        { "zh-Hant-HK", MODEM_SOUND_REGION_HONG_KONG },
        { "zh", MODEM_SOUND_REGION_CHINA },
        { "en-IN", MODEM_SOUND_REGION_SOUTHERN_AFRICA }
    };
    for (const auto &entry : languages) {
        SCOPED_TRACE(entry.language);
        system_language   = entry.language;
        emulator_language = "ja-JP";
        EXPECT_EQ(modem_sound_resolve_region(MODEM_SOUND_REGION_SYSTEM_LANGUAGE), entry.region);
        EXPECT_EQ(modem_sound_resolve_region(MODEM_SOUND_REGION_EMULATOR_LANGUAGE), MODEM_SOUND_REGION_JAPAN);
        EXPECT_EQ(modem_sound_resolve_region(MODEM_SOUND_REGION_UK), MODEM_SOUND_REGION_UK);
    }
    system_language = emulator_language = "";
}

TEST(ModemSound, RegionSelectsTheCompandingLaw)
{
    EXPECT_EQ(modem_sound_region_law(MODEM_SOUND_REGION_NORTH_AMERICA), V90M_LAW_ULAW);
    EXPECT_EQ(modem_sound_region_law(MODEM_SOUND_REGION_JAPAN), V90M_LAW_ULAW);
    EXPECT_EQ(modem_sound_region_law(MODEM_SOUND_REGION_UK), V90M_LAW_ALAW);
    EXPECT_EQ(modem_sound_region_law(MODEM_SOUND_REGION_EUROPE), V90M_LAW_ALAW);
}

TEST(ModemSound, LineRateFollowsTheStandard)
{
    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    EXPECT_EQ(modem_sound_line_rate(sound, 115200), 56000u);
    EXPECT_EQ(modem_sound_line_rate(sound, 38400), 33600u);
    EXPECT_EQ(modem_sound_line_rate(sound, 2400), 2400u);
    EXPECT_EQ(modem_sound_line_rate(nullptr, 115200), 56000u);
    EXPECT_EQ(modem_sound_line_tx_rate(sound, 115200), 31200u);
    EXPECT_EQ(modem_sound_line_tx_rate(sound, 38400), 33600u);
    EXPECT_EQ(modem_sound_line_tx_rate(sound, 2400), 2400u);
    EXPECT_EQ(modem_sound_line_tx_rate(nullptr, 115200), 31200u);
    modem_sound_set_handshake(sound, MODEM_SOUND_HANDSHAKE_FULL, MODEM_SOUND_STD_V32BIS);
    EXPECT_EQ(modem_sound_line_rate(sound, 115200), 14400u);
    modem_sound_set_handshake(sound, MODEM_SOUND_HANDSHAKE_FULL, MODEM_SOUND_STD_AUTO);
    modem_sound_close(sound);
}

TEST(ModemSound, ModulationLimitsTheLineRate)
{
    const struct {
        modem_sound_modulation_t modulation;
        int      standard; /* AUTO if it must be refused */
        uint32_t rate;
        uint32_t tx_rate;
    } cases[] = {
        { { MODEM_SOUND_STD_V21, 1, 0, 0, 0, 0 }, MODEM_SOUND_STD_V21, 300, 300 },
        { { MODEM_SOUND_STD_V22BIS, 0, 0, 1200, 0, 1200 }, MODEM_SOUND_STD_V22, 1200, 1200 },
        { { MODEM_SOUND_STD_V32BIS, 0, 0, 12000, 0, 14400 }, MODEM_SOUND_STD_V32BIS, 12000, 12000 },
        { { MODEM_SOUND_STD_V34, 0, 0, 0, 0, 0 }, MODEM_SOUND_STD_V34, 33600, 33600 },
        { { MODEM_SOUND_STD_V34, 0, 0, 28800, 0, 30000 }, MODEM_SOUND_STD_V34, 28800, 28800 },
        { { MODEM_SOUND_STD_V34, 1, 0, 2400, 0, 2400 }, MODEM_SOUND_STD_V22BIS, 2400, 2400 },
        { { MODEM_SOUND_STD_V34, 0, 0, 2400, 0, 2400 }, MODEM_SOUND_STD_AUTO, 0, 0 },
        { { MODEM_SOUND_STD_K56FLEX, 1, 0, 0, 0, 0 }, MODEM_SOUND_STD_K56FLEX, 52000, 31200 },
        { { MODEM_SOUND_STD_K56FLEX, 1, 0, 0, 0, 56000 }, MODEM_SOUND_STD_K56FLEX, 56000, 31200 },
        { { MODEM_SOUND_STD_X2, 1, 0, 0, 0, 38666 }, MODEM_SOUND_STD_X2, 36000, 31200 },
        { { MODEM_SOUND_STD_X2, 1, 0, 0, 0, 41333 }, MODEM_SOUND_STD_X2, 41333, 31200 },
        { { MODEM_SOUND_STD_V90, 1, 0, 0, 0, 45000 }, MODEM_SOUND_STD_V90, 44000, 31200 },
        { { MODEM_SOUND_STD_V90, 1, 0, 14400, 0, 54666 }, MODEM_SOUND_STD_V90, 54666, 14400 },
        { { MODEM_SOUND_STD_V90, 1, 0, 14400, 0, 14400 }, MODEM_SOUND_STD_V34, 14400, 14400 },
        { { MODEM_SOUND_STD_V90, 0, 0, 14400, 0, 14400 }, MODEM_SOUND_STD_AUTO, 0, 0 },
        { { MODEM_SOUND_STD_V90, 0, 33600, 0, 0, 0 }, MODEM_SOUND_STD_AUTO, 0, 0 },
        { { MODEM_SOUND_STD_V92, 0, 33600, 0, 0, 0 }, MODEM_SOUND_STD_V92, 56000, 48000 },
        { { MODEM_SOUND_STD_V92, 1, 0, 1200, 0, 0 }, MODEM_SOUND_STD_V22, 1200, 1200 }
    };
    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    modem_sound_set_handshake(sound, MODEM_SOUND_HANDSHAKE_FULL, MODEM_SOUND_STD_V32);
    for (const auto &c : cases) {
        SCOPED_TRACE(testing::Message() << "standard " << c.modulation.standard << " max " << c.modulation.max_tx
                                        << "/" << c.modulation.max_rx);
        modem_sound_set_modulation(sound, nullptr);
        EXPECT_EQ(modem_sound_set_modulation(sound, &c.modulation), c.standard != MODEM_SOUND_STD_AUTO);
        /* A refused modulation leaves the configured standard alone. */
        EXPECT_EQ(modem_sound_standard(sound, 115200), c.rate ? c.standard : MODEM_SOUND_STD_V32);
        EXPECT_EQ(modem_sound_line_rate(sound, 115200), c.rate ? c.rate : 9600u);
        EXPECT_EQ(modem_sound_line_tx_rate(sound, 115200), c.rate ? c.tx_rate : 9600u);
    }
    modem_sound_set_modulation(sound, nullptr);
    EXPECT_EQ(modem_sound_line_rate(sound, 115200), 9600u);
    modem_sound_set_handshake(sound, MODEM_SOUND_HANDSHAKE_FULL, MODEM_SOUND_STD_AUTO);
    modem_sound_close(sound);
}

TEST(ModemSound, OnlyOneModemIsHeardAtATime)
{
    modem_sound_t *first  = modem_sound_init();
    modem_sound_t *second = modem_sound_init();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    const auto render = [](modem_sound_t *sound, uint32_t ms) {
        sound_callback_priv = sound;
        return render_ms(ms);
    };
    const int dial   = MODEM_SOUND_DIAL_ARG(1, 0, 50, 0, 0);
    const int answer = MODEM_SOUND_ANSWER_ARG(0, 0, 115200);

    /* The first modem to dial has the speaker until its call goes through. */
    pair_starts = 0;
    modem_sound_event(first, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_GT(render(first, 500), 300);
    modem_sound_event(second, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_EQ(render(second, 5000), 0);
    EXPECT_GT(render(first, 5000), 300);
    modem_sound_event(second, MODEM_SOUND_ANSWER, nullptr, answer);
    EXPECT_EQ(render(second, 15000), 0);
    EXPECT_EQ(pair_starts, 0);
    EXPECT_FALSE(modem_sound_carrier(second));
    modem_sound_event(first, MODEM_SOUND_ANSWER, nullptr, answer);
    render(first, 1000);
    EXPECT_EQ(pair_starts, 1);

    /* The silent one takes as long to connect, and leaves the speaker alone. */
    render(second, 1000);
    EXPECT_TRUE(modem_sound_carrier(second));
    modem_sound_event(second, MODEM_SOUND_HANGUP, nullptr, 0);
    modem_sound_event(second, MODEM_SOUND_RINGING, nullptr, 0);
    EXPECT_EQ(render(second, 1000), 0);

    /* The speaker is free once the first one is online. */
    modem_sound_event(first, MODEM_SOUND_CONNECT, nullptr, 0);
    render(first, 10);
    modem_sound_event(second, MODEM_SOUND_ANSWER, nullptr, answer);
    render(second, 10);
    EXPECT_EQ(pair_starts, 2);

    /* So it is after the busy tone, and when the modem goes away. */
    modem_sound_event(second, MODEM_SOUND_BUSY, nullptr, 0);
    EXPECT_GT(render(second, 5000), 300);
    modem_sound_event(first, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_GT(render(first, 500), 300);
    modem_sound_close(first);

    /* A modem with its speaker off does not keep it from the others. */
    first = modem_sound_init();
    ASSERT_NE(first, nullptr);
    modem_sound_speaker(second, 0, 2);
    modem_sound_event(second, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_EQ(render(second, 500), 0);
    modem_sound_event(first, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_GT(render(first, 500), 300);
    modem_sound_speaker(second, 1, 2);
    modem_sound_close(first);
    modem_sound_close(second);
}

TEST(ModemSound, SoftmodemTakesOverFromADialingModem)
{
    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    const int dial   = MODEM_SOUND_DIAL_ARG(1, 0, 50, 0, 0);
    const int answer = MODEM_SOUND_ANSWER_ARG(0, 0, 115200);

    /* While dialing, and for the handshake that follows. */
    pair_starts = pair_stops = 0;
    pair_gen    = 1;
    modem_sound_event(sound, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_GT(render_ms(500), 300);
    modem_sound_softmodem(1);
    EXPECT_EQ(render_ms(5000), 0);
    modem_sound_event(sound, MODEM_SOUND_ANSWER, nullptr, answer);
    render_ms(10);
    EXPECT_EQ(pair_starts, 0);
    modem_sound_softmodem(0);

    /* During the handshake. The call still gets its carrier at the usual time. */
    modem_sound_event(sound, MODEM_SOUND_ANSWER, nullptr, answer);
    render_ms(5000);
    EXPECT_EQ(pair_starts, 1);
    EXPECT_EQ(pair_stops, 0);
    modem_sound_softmodem(1);
    EXPECT_EQ(render_ms(5000), 0);
    EXPECT_EQ(pair_stops, 1);
    EXPECT_FALSE(modem_sound_carrier(sound));
    render_ms(10000);
    EXPECT_TRUE(modem_sound_carrier(sound));

    /* It is not given back before the last softmodem is done. */
    modem_sound_softmodem(1);
    modem_sound_softmodem(0);
    modem_sound_event(sound, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_EQ(render_ms(500), 0);
    modem_sound_softmodem(0);
    modem_sound_event(sound, MODEM_SOUND_DIAL, "12", dial);
    EXPECT_GT(render_ms(500), 300);
    pair_gen = 0;
    modem_sound_close(sound);
}

TEST(ModemSound, QuickConnectOnlyShortensV92)
{
    modem_sound_t *sound = modem_sound_init();
    ASSERT_NE(sound, nullptr);
    modem_sound_set_handshake(sound, MODEM_SOUND_HANDSHAKE_FULL, MODEM_SOUND_STD_V92);
    EXPECT_LT(modem_sound_handshake_for(sound, 115200, 1), modem_sound_handshake_for(sound, 115200, 0));
    modem_sound_set_handshake(sound, MODEM_SOUND_HANDSHAKE_FULL, MODEM_SOUND_STD_V90);
    EXPECT_EQ(modem_sound_handshake_for(sound, 115200, 1), modem_sound_handshake_for(sound, 115200, 0));
    modem_sound_set_handshake(sound, MODEM_SOUND_HANDSHAKE_FULL, MODEM_SOUND_STD_AUTO);
    modem_sound_close(sound);
}
