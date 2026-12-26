// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef RESIDFP_ANALOGPROFILE_H
#define RESIDFP_ANALOGPROFILE_H

#include "residfp/residfp_defs.h"
#include <cstdint>
#include <string>

namespace reSIDfp
{

struct Capacitor
{
    double pf;
    double ratedV;
    double insulationOhm;
    double esrOhm;
    double tempPpm;
    double voltageLoss;
    double absorption;
    double absorptionSeconds;
};

struct AnalogProfile
{
    Capacitor pairs[4][2];

    static AnalogProfile nominal();
    static bool loadOrCreate(const char* path, uint64_t seed, AnalogProfile& profile,
                             std::string* diagnostic = nullptr);
    Capacitor* select(ChipModel chip, CapsType type);
    const Capacitor* select(ChipModel chip, CapsType type) const;
};

} // namespace reSIDfp
#endif
