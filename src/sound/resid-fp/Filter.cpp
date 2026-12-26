/*
 * This file is part of libsidplayfp, a SID player engine.
 *
 * Copyright 2011-2024 Leandro Nini <drfiemost@users.sourceforge.net>
 * Copyright 2007-2010 Antti Lankila
 * Copyright 2004 Dag Lem <resid@nimrod.no>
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

#define FILTER_CPP

#include "Filter.h"
#include "FilterModelConfig6581.h"
#include "FilterModelConfig8580.h"

namespace reSIDfp
{

static constexpr int summerIdx[5] =
{
    FilterModelConfig::summer_offset<0>::value,
    FilterModelConfig::summer_offset<1>::value,
    FilterModelConfig::summer_offset<2>::value,
    FilterModelConfig::summer_offset<3>::value,
    FilterModelConfig::summer_offset<4>::value
};

static constexpr int mixerIdx[8] =
{
    FilterModelConfig::mixer_offset<0>::value,
    FilterModelConfig::mixer_offset<1>::value,
    FilterModelConfig::mixer_offset<2>::value,
    FilterModelConfig::mixer_offset<3>::value,
    FilterModelConfig::mixer_offset<4>::value,
    FilterModelConfig::mixer_offset<5>::value,
    FilterModelConfig::mixer_offset<6>::value,
    FilterModelConfig::mixer_offset<7>::value
};

void Filter::updateMixing()
{
    currentVolume = volume + (vol * (1<<16));

    int Nsum = 0;
    int Nmix = 0;

    (filt1 ? Nsum : Nmix)++;
    (filt2 ? Nsum : Nmix)++;

    if (filt3) Nsum++;
    else if (!voice3off) Nmix++;

    (filtE ? Nsum : Nmix)++;

    currentSummer = summer + summerIdx[Nsum];
    summerEnd = ((Nsum + 2) << 16) - 1;

    if (lp) Nmix++;
    if (bp) Nmix++;
    if (hp) Nmix++;

    currentMixer = mixer + mixerIdx[Nmix];
    mixerEnd = Nmix ? (Nmix << 16) - 1 : 0;
    voice1Scale = filt1 ? 1.0f : mixerVoiceScale;
    voice2Scale = filt2 ? 1.0f : mixerVoiceScale;
    voice3Scale = filt3 ? 1.0f : mixerVoiceScale;
    route1 = filt1 ? -1 : 0;
    route2 = filt2 ? -1 : 0;
    route3 = filt3 ? -1 : 0;
    routeExt = filtE ? -1 : 0;
    tapLP = lp ? -1 : 0;
    tapBP = bp ? -1 : 0;
    tapHP = hp ? -1 : 0;
    analogTaps = (hp ? 4u : 0u) | (bp ? 2u : 0u) | (lp ? 1u : 0u);
    voice3Connected = (filt3 || !voice3off) ? -1 : 0;
    updateExtVoltage();
}

void Filter::writeFC_LO(uint8_t fc_lo)
{
    fc = (fc & 0x7f8) | (fc_lo & 0x007);
    updateCenterFrequency();
}

void Filter::writeFC_HI(uint8_t fc_hi)
{
    fc = (fc_hi << 3 & 0x7f8) | (fc & 0x007);
    updateCenterFrequency();
}

void Filter::writeRES_FILT(uint8_t res_filt)
{
    filt = res_filt;

    updateResonance((res_filt >> 4) & 0x0f);

    if (enabled)
    {
        filt1 = (filt & 0x01) != 0;
        filt2 = (filt & 0x02) != 0;
        filt3 = (filt & 0x04) != 0;
        filtE = (filt & 0x08) != 0;
    }

    updateMixing();
}

void Filter::writeMODE_VOL(uint8_t mode_vol)
{
    if (spiceEnabled)
        spice.writeVolume(vol, mode_vol & 0x0f);
    vol = mode_vol & 0x0f;
    lp = (mode_vol & 0x10) != 0;
    bp = (mode_vol & 0x20) != 0;
    hp = (mode_vol & 0x40) != 0;
    voice3off = (mode_vol & 0x80) != 0;

    updateMixing();
}

Filter::Filter(const FilterModelConfig& fmc,
               const Integrator& hpIntegrator,
               const Integrator& bpIntegrator, ChipModel model, float mixerScale) :
    mixer(fmc.getMixer()),
    summer(fmc.getSummer()),
    resonance(fmc.getResonance()),
    volume(fmc.getVolume()),
    m_fmc(fmc),
    m_hpIntegrator(hpIntegrator),
    m_bpIntegrator(bpIntegrator),
    mixerVoiceScale(mixerScale),
    spice(fmc, model)
{
    input(0);
}

void Filter::enable(bool enable)
{
    enabled = enable;

    if (enabled)
    {
        writeRES_FILT(filt);
    }
    else
    {
        filt1 = filt2 = filt3 = filtE = false;
        updateMixing();
    }
}

void Filter::setAnalogMode(AnalogMode mode)
{
    const bool enableSpice = mode == AnalogMode::SpiceLite;
    if (enableSpice != spiceEnabled)
    {
        spiceEnabled = enableSpice;
        restart();
    }
}

template<class Config, bool Solo>
uint16_t Filter::clockSpice(Voice& voice1, Voice& voice2, Voice& voice3, unsigned solo)
{
    constexpr bool oldChip = std::is_same<Config, FilterModelConfig6581>::value;
    float waves[3];
    uint8_t envelopes[3];
    voiceInputs<Solo>(voice1, voice2, voice3, solo, waves, envelopes);
    spice.modulate(waves, vol);
    // The 8580 uses the base conversion here to preserve SpiceLite's
    // voltage rounding. The 6581 can inline its envelope-dependent DC lookup.
    using Routing = typename std::conditional<oldChip, Config, FilterModelConfig>::type;
    const auto& config = static_cast<const Routing&>(m_fmc);
    int32_t dry;
    const int32_t inputs = route(config, waves[0], waves[1], waves[2],
                                 envelopes[0], envelopes[1], envelopes[2], dry);
    const auto nodes = spice.step(inputs, currentSummer, summerEnd, currentResonance, analogTaps,
                                  filt1 || filt2 || filt3 || filtE);
    const double mixed = dry + (lp ? nodes.lp : 0.0) + (bp ? nodes.bp : 0.0) +
                         (hp ? nodes.hp : 0.0);
    const double out = SpiceLite::interpolate(currentVolume, 65535,
        mixerEnd ? SpiceLite::interpolate(currentMixer, mixerEnd, mixed) : currentMixer[0]);
    return spice.clockOutput<oldChip>(out);
}

template uint16_t Filter::clockSpice<FilterModelConfig6581, false>(Voice&, Voice&, Voice&, unsigned);
template uint16_t Filter::clockSpice<FilterModelConfig8580, false>(Voice&, Voice&, Voice&, unsigned);
template uint16_t Filter::clockSpice<FilterModelConfig6581, true>(Voice&, Voice&, Voice&, unsigned);
template uint16_t Filter::clockSpice<FilterModelConfig8580, true>(Voice&, Voice&, Voice&, unsigned);

void Filter::reset()
{
    writeFC_LO(0);
    writeFC_HI(0);
    writeMODE_VOL(0);
    writeRES_FILT(0);
    if (spiceEnabled)
        spice.restart();
}

} // namespace reSIDfp
