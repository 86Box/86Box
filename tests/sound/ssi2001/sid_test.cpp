// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <resid-fp/sid.h>
#include <86box/snd_resid.h>

// A 10k line input and C6 give a time constant of about 101 ms.
// With C7 absent, a step must pass immediately and decay to zero.
static bool
check_output_stage()
{
    using namespace reSIDfp;
    constexpr double clock = 14318180.0 / 16.0;
    for (auto model : { MOS6581, CSG8580 }) {
        ExternalFilter output;
        output.setClockFrequency(clock);
        output.setOutputBoard(OutputBoard::SSI2001, model);
        for (int load : { 0, 1 }) {
            output.setExtResistance(load);
            output.reset();
            if (output.clockSpice(-3000) != 0)
                return false;
            const int step = output.clockSpice(7000);
            const int expected = load ? 8280 : 8970;
            if (std::abs(step - expected) > 40)
                return false;
            const int ticks = static_cast<int>(clock * (load ? 0.01095 : 0.10095));
            for (int i = 1; i < ticks; ++i)
                output.clockSpice(7000);
            if (std::abs(output.clockSpice(7000) - step / std::exp(1.0)) > 5)
                return false;
        }
    }

    SID sid;
    sid.setSamplingParameters(clock, RESAMPLE, 48000);
    sid.setAnalogMode(AnalogMode::SpiceLite);
    if (!sid.setOutputBoard(OutputBoard::SSI2001))
        return false;
    sid.setChipModel(CSG8580);
    sid.reset();
    std::vector<char> state(State::size(sid));
    const int size = State::saveState(sid, state.data(), static_cast<int>(state.size()));
    if (size <= 0)
        return false;
    sid.setOutputBoard(OutputBoard::C64C);
    State::restoreState(sid, state.data(), size);
    return sid.getOutputBoard() == OutputBoard::SSI2001;
}

static auto
render(int type, int pf, bool strong, int chunk = 4096)
{
    auto *sid = sid_init(type, 0.5);
    sid_reset(sid);
    if (pf)
        sid_set_6581_options(sid, pf, strong);
    sid_write(0, 77, sid);
    sid_write(1, 63, sid);
    sid_write(3, 8, sid);
    sid_write(6, 0xf0, sid);
    sid_write(22, 128, sid);
    sid_write(23, 1, sid);
    sid_write(24, 0x1f, sid);
    sid_write(4, 0x61, sid);
    std::array<int16_t, 4096> buf{};
    for (int pos = 0; pos < static_cast<int>(buf.size()); pos += chunk)
        sid_fillbuf(buf.data() + pos, std::min(chunk, static_cast<int>(buf.size()) - pos), sid);
    sid_close(sid);
    return buf;
}

int
main()
{
    if (!check_output_stage())
        return 10;

    auto *first = sid_init(SID_6581_R4_AR, 0.5);
    auto *other = sid_init(SID_8580_R5_1088, 0.5);
    sid_reset(first);
    sid_reset(other);
    // Write-only registers read back the last byte on this chip's bus.
    sid_write(0, 0x33, first);
    sid_write(0, 0x4a, other);
    if (sid_read(0, first) != 0x33 || sid_read(0, other) != 0x4a)
        return 1;
    sid_close(first);
    if (sid_read(0, other) != 0x4a)
        return 2;
    sid_close(other);

    for (int type = 0; type < SID_PROFILE_COUNT; ++type) {
        auto *sid = sid_init(type, 0.5);
        sid_reset(sid);
        if (sid_read(0x299, sid) != 0xff || sid_read(0x29a, sid) != 0xff)
            return 7;
        // A reset must leave only the modeled noise floor, even before the first write.
        std::array<int16_t, 960> idle{};
        sid_fillbuf(idle.data(), static_cast<int>(idle.size()), sid);
        for (auto sample : idle)
            if (sample < -64 || sample > 64)
                return 8;
        sid_write(0, 77, sid);
        sid_write(1, 63, sid);
        sid_write(6, 0xf0, sid);
        sid_write(24, 15, sid);
        bool audible = false;
        for (int wave : { 0x31, 0x51, 0x61, 0x71 }) {
            sid_write(4, wave, sid);
            for (int count : { 513, 0, 1, 2, 3, 255, 256, 257, 513 }) {
                std::array<int16_t, 520> buf;
                buf.fill(1234);
                sid_fillbuf(buf.data(), count, sid);
                for (int i = 0; i < count; ++i)
                    audible |= buf[i] != 0 && buf[i] != 1234;
                for (std::size_t i = count; i < buf.size(); ++i)
                    if (buf[i] != 1234)
                        return 3;
            }
        }
        sid_close(sid);
        if (!audible)
            return 4;
        // The 1 ms polling timer must not alter the samples at block boundaries.
        if (render(type, 0, false) != render(type, 1000, false, 48))
            return 9;
    }
    const auto normal = render(SID_6581_R3_0486, 470, false);
    if (normal == render(SID_6581_R3_0486, 330, false) ||
        normal == render(SID_6581_R3_0486, 1000, false) ||
        normal == render(SID_6581_R3_0486, 2200, false) ||
        normal == render(SID_6581_R3_0486, 470, true))
        return 5;
    if (render(SID_8580_R5_1088, 330, true) != render(SID_8580_R5_1088, 470, false))
        return 6;
    return 0;
}
