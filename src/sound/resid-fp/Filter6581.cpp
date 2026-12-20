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

#include "Filter6581.h"

#include "Integrator6581.h"

#include <cassert>

namespace reSIDfp
{

Filter6581::~Filter6581()
{
    delete [] f0_dac;
}

void Filter6581::updateCenterFrequency()
{
    const uint16_t Vw = f0_dac[getFC()];
    spice.setCutoff6581(measured ? measuredDac[getFC()] : Vw);
    hpIntegrator.setVw(Vw);
    bpIntegrator.setVw(Vw);
}

void Filter6581::setFilterCurve(double curvePosition)
{
    const auto* dac = FilterModelConfig6581::getInstance()->getDAC(curvePosition);
    delete [] f0_dac;
    f0_dac = dac;
    updateCenterFrequency();
}

bool Filter6581::setFilterProfile(FilterProfile profile)
{
    const auto* calibration = profile6581(profile);
    if (!calibration && profile != FilterProfile::Default)
        return false;
    if (profile == selectedProfile)
        return true;
    measured = calibration;
    selectedProfile = profile;
    if (measured)
    {
        for (unsigned fc = 0; fc < 2048; ++fc)
        {
            const unsigned i = fc / 8;
            const int a = measured->gate[i];
            // Preserve the measured jumps at the larger DAC bit boundaries.
            const int b = measured->gate[i % 64 == 63 ? i : i + 1];
            measuredDac[fc] = static_cast<uint16_t>(a + (b - a) * static_cast<int>(fc % 8) / 8);
        }
    }
    updateCenterFrequency();
    spice.set6581Mobility(measured ? measured->mobility : mobility,
                         measured ? measured->snakeScale : 1.0);
    return true;
}

void Filter6581::updateDevices()
{
    const double capScale = FilterModelConfig6581::capacitance(CAPS470) / capacitance;
    const auto& config = *FilterModelConfig6581::getInstance();
    for (unsigned i = 0; i < (1u << 16); ++i)
        vcrCurrent[i] = config.getVcr_n_Ids_term(i, mobility * capScale);
    hpIntegrator.setCurrentScale(mobility, capScale, vcrCurrent);
    bpIntegrator.setCurrentScale(mobility, capScale, vcrCurrent);
    spice.set6581Mobility(measured ? measured->mobility : mobility,
                         measured ? measured->snakeScale : 1.0);
}

} // namespace reSIDfp
