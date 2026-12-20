// SPDX-License-Identifier: GPL-2.0-or-later
#include "AnalogProfile.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>
#include <string>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace reSIDfp
{
namespace
{
constexpr Capacitor nominalParts[] = {
    {2200, 25, 30e9, 0.7, -350, 0.014, 0.002, 0.018},
    {470,  50, 60e9, 1.0, -300, 0.010, 0.001, 0.015},
    {330,  50, 100e9, 1.0, 30, 0.001, 0.0005, 0.012},
    {22000, 25, 100e9, 0.6, -850, 0.055, 0.010, 0.030}
};
constexpr double tolerance[] = {0.10, 0.10, 0.05, 0.20};
constexpr const char* labels[] = {"6581-2200", "6581-470", "6581-330", "8580-22000"};
const char* profileVersion = "reSIDfp-capacitors-v1";

unsigned bankIndex(ChipModel chip, CapsType type)
{
    return chip == CSG8580 ? 3 : static_cast<unsigned>(type);
}

bool failure(std::string* diagnostic, const std::string& reason)
{
    if (diagnostic)
        *diagnostic = reason;
    return false;
}

bool within(double value, double minimum, double maximum)
{
    return value >= minimum && value <= maximum;
}

bool valid(const Capacitor& c)
{
    return within(c.ratedV, 10.0, 200.0) && within(c.insulationOhm, 1e5, 1e15) &&
           within(c.esrOhm, 0.0, 1000.0) && within(c.tempPpm, -5000.0, 5000.0) &&
           within(c.voltageLoss, 0.0, 0.5) && within(c.absorption, 0.0, 0.1) &&
           within(c.absorptionSeconds, 0.001, 5.0);
}

bool readProfile(std::istream& source, AnalogProfile& profile, std::string* diagnostic)
{
    source.imbue(std::locale::classic());
    std::string label;
    if (!(source >> label))
        return failure(diagnostic, "Cannot read the profile header");
    if (label.compare(0, 3, "\xef\xbb\xbf") == 0)
        label.erase(0, 3);
    if (label != profileVersion)
        return failure(diagnostic, "Expected the reSIDfp-capacitors-v1 header");
    for (unsigned i = 0; i < 4; ++i)
    {
        for (unsigned j = 0; j < 2; ++j)
        {
            auto& cap = profile.pairs[i][j];
            if (!(source >> label >> cap.pf >> cap.ratedV >> cap.insulationOhm >>
                  cap.esrOhm >> cap.tempPpm >> cap.voltageLoss >> cap.absorption >>
                  cap.absorptionSeconds) || label != labels[i])
                return failure(diagnostic, std::string("Expected eight numeric values in ") +
                    labels[i] + (j == 0 ? " CAP2" : " CAP1"));
            if (!AnalogCapacitors::supports(cap.pf))
                return failure(diagnostic, std::string(labels[i]) + (j == 0 ? " CAP2" : " CAP1") +
                    " must be " + std::to_string(AnalogCapacitors::minimumPf) + " to " +
                    std::to_string(AnalogCapacitors::maximumPf) + " pF");
            if (!valid(cap))
                return failure(diagnostic, std::string("An electrical value is out of range in ") +
                    labels[i] + (j == 0 ? " CAP2" : " CAP1"));
        }
    }
    return (!(source >> label) && source.eof()) || failure(diagnostic, "Unexpected data after the capacitor rows");
}

bool install(const char* temporary, const char* path)
{
#ifdef _WIN32
    return MoveFileExA(temporary, path, MOVEFILE_WRITE_THROUGH) != 0;
#else
    return link(temporary, path) == 0;
#endif
}

uint64_t randomSeed()
{
    std::random_device random;
    return (uint64_t(random()) << 32) ^ random() ^
        static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
}
}

AnalogProfile AnalogProfile::nominal()
{
    AnalogProfile profile{};
    for (unsigned i = 0; i < 4; ++i)
        for (auto& cap : profile.pairs[i])
            cap = nominalParts[i];
    return profile;
}

Capacitor* AnalogProfile::select(ChipModel chip, CapsType type)
{
    return pairs[bankIndex(chip, type)];
}

const Capacitor* AnalogProfile::select(ChipModel chip, CapsType type) const
{
    return pairs[bankIndex(chip, type)];
}

bool AnalogProfile::loadOrCreate(const char* path, uint64_t seed, AnalogProfile& profile,
                                std::string* diagnostic)
{
    if (diagnostic)
        diagnostic->clear();
    if (!path || !*path)
        return failure(diagnostic, "The profile path is empty");
    AnalogProfile candidate;
    std::ifstream source(path);
    if (source.is_open())
    {
        if (!readProfile(source, candidate, diagnostic))
            return false;
        profile = candidate;
        return true;
    }

    const uint64_t nonce = randomSeed();
    std::mt19937_64 random(seed ? seed : nonce);
    auto uniform = [&random] { return double(random() >> 11) * (1.0 / 9007199254740992.0); };
    candidate = nominal();
    for (unsigned i = 0; i < 4; ++i)
    {
        for (auto& cap : candidate.pairs[i])
        {
            cap.pf *= 1.0 + tolerance[i] * (2.0 * uniform() - 1.0);
            cap.insulationOhm *= std::pow(10.0, uniform() - 0.5);
            cap.esrOhm *= 0.75 + 0.5 * uniform();
        }
    }

    const std::string temporary = std::string(path) + "." + std::to_string(nonce) + ".tmp";
    std::ofstream output(temporary.c_str());
    if (!output)
        return failure(diagnostic, "Cannot create a profile at this path");
    output.imbue(std::locale::classic());
    output << profileVersion << '\n' << std::setprecision(17);
    for (unsigned i = 0; i < 4; ++i)
        for (const auto& cap : candidate.pairs[i])
            output << labels[i] << ' ' << cap.pf << ' ' << cap.ratedV << ' ' << cap.insulationOhm
                   << ' ' << cap.esrOhm << ' ' << cap.tempPpm << ' ' << cap.voltageLoss
                   << ' ' << cap.absorption << ' ' << cap.absorptionSeconds << '\n';
    output.close();
    const bool saved = output && install(temporary.c_str(), path);
    std::remove(temporary.c_str());
    if (!saved)
    {
        // A concurrent first launch may have installed its profile first.
        std::ifstream winner(path);
        if (!winner)
            return failure(diagnostic, "Cannot open or create a profile at this path");
        if (!readProfile(winner, candidate, diagnostic))
            return false;
    }
    profile = candidate;
    return true;
}

} // namespace reSIDfp
