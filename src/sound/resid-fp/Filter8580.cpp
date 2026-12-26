/*
 * This file is part of libsidplayfp, a SID player engine.
 *
 * Copyright 2011-2026 Leandro Nini <drfiemost@users.sourceforge.net>
 * Copyright 2007-2010 Antti Lankila
 * Copyright 2004,2010 Dag Lem <resid@nimrod.no>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#include "Filter8580.h"

#include "Integrator8580.h"

namespace reSIDfp
{

/**
 * W/L ratio of frequency DAC bit 0,
 * other bit are proportional.
 * When no bit are selected a resistance with half
 * W/L ratio is selected.
 */
constexpr double DAC_WL0 = 0.00615;

Filter8580::~Filter8580() = default;

void Filter8580::updateCenterFrequency()
{
    const double wl = DAC_WL0 * (getFC() ? getFC() : 0.5);

    spice.setCutoff8580(selectedProfile == FilterProfile::Default ? wl : measuredWidth[getFC()]);
    hpIntegrator.setFc(wl);
    bpIntegrator.setFc(wl);
}

void Filter8580::setFilterCurve(double curvePosition)
{
    curve = curvePosition;
    // Adjust cp
    // 1.2 <= cp <= 1.8
    const double cp = 1.8 - curvePosition * 3./5.;

    const auto& config = *FilterModelConfig8580::getInstance();
    const double spiceCp = selectedProfile == FilterProfile::Default ? cp : 1.5;
    spice.setGate8580(config.getVoltagePosition(config.getVref() * spiceCp - config.getVth()));
    hpIntegrator.setV(cp);
    bpIntegrator.setV(cp);
}

bool Filter8580::setFilterProfile(FilterProfile profile)
{
    const auto* calibration = profile8580(profile);
    if (!calibration && profile != FilterProfile::Default)
        return false;
    if (profile == selectedProfile)
        return true;
    if (calibration)
    {
        measuredWidth[0] = DAC_WL0 * 0.5;
        for (unsigned fc = 1; fc < 2048; ++fc)
        {
            const unsigned i = fc / 128;
            const unsigned span = i == 15 ? 127 : 128;
            const double fraction = static_cast<double>(fc % 128) / span;
            const double a = calibration->width[i];
            const double b = calibration->width[i + 1];
            measuredWidth[fc] = DAC_WL0 * (a + fraction * (b - a)) / 16.0;
        }
    }
    selectedProfile = profile;
    setFilterCurve(curve);
    updateCenterFrequency();
    return true;
}

} // namespace reSIDfp
