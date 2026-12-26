/*
 * This file is part of libsidplayfp, a SID player engine.
 *
 * Copyright 2011-2026 Leandro Nini <drfiemost@users.sourceforge.net>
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

#ifndef FILTER_H
#define FILTER_H

#include "FilterModelConfig.h"
#include "Integrator.h"
#include "Voice.h"
#include "SpiceLite.h"
#include <type_traits>

#include "siddefs-fp.h"

namespace reSIDfp
{

class FilterModelConfig8580;

/**
 * SID filter base class
 */
class Filter
{
    friend class State;

private:
    uint16_t* mixer;
    uint16_t* summer;
    uint16_t* resonance;
    uint16_t* volume;

    const FilterModelConfig& m_fmc;

    const Integrator& m_hpIntegrator;

    const Integrator& m_bpIntegrator;
    const float mixerVoiceScale;
    bool spiceEnabled = false;
    unsigned summerEnd = 0;
    unsigned mixerEnd = 0;
    unsigned analogTaps = 0;
    float voice1Scale = 1.0f;
    float voice2Scale = 1.0f;
    float voice3Scale = 1.0f;
    int32_t route1 = 0, route2 = 0, route3 = 0, routeExt = 0;
    int32_t tapLP = 0, tapBP = 0, tapHP = 0;
    int32_t voice3Connected = -1;
    int32_t extVoltage = 0;

    /// Current filter/voice mixer setting.
    uint16_t* currentMixer = nullptr;

    /// Filter input summer setting.
    uint16_t* currentSummer = nullptr;

    /// Filter resonance value.
    uint16_t* currentResonance = nullptr;

    /// Current volume amplifier setting.
    uint16_t* currentVolume = nullptr;

    /// Filter highpass state.
    int32_t Vhp = 0;

    /// Filter bandpass state.
    int32_t Vbp = 0;

    /// Filter lowpass state.
    int32_t Vlp = 0;

    /// Filter external input.
    float extin = 0;

    /// Filter cutoff frequency.
    uint16_t fc = 0;

    /// Routing to filter or outside filter
    //@{
    bool filt1 = false;
    bool filt2 = false;
    bool filt3 = false;
    bool filtE = false;
    //@}

    /// Switch voice 3 off.
    bool voice3off = false;

    /// Highpass, bandpass, and lowpass filter modes.
    //@{
    bool hp = false;
    bool bp = false;
    bool lp = false;
    //@}

private:
    /// Current volume.
    uint8_t vol = 0;

    /// Filter enabled.
    bool enabled = true;

    /// Selects which inputs to route through filter.
    uint8_t filt = 0;

protected:
    SpiceLite spice;

    /**
     * Update filter cutoff frequency.
     */
    virtual void updateCenterFrequency() = 0;

    /**
     * Update filter resonance.
     *
     * @param res the new resonance value
     */
    void updateResonance(uint8_t res) { currentResonance = resonance + (res * (1<<16)); }

    /**
     * Mixing configuration modified (offsets change)
     */
    void updateMixing();

    /**
     * Get the filter cutoff register value
     */
    inline unsigned int getFC() const { return static_cast<unsigned int>(fc); }

    virtual void restartIntegrators() = 0;

public:
    Filter(const FilterModelConfig& fmc,
           const Integrator& hpIntegrator,
           const Integrator& bpIntegrator, ChipModel model, float mixerScale);

    virtual ~Filter() = default;

    /**
     * SID clocking - 1 cycle
     *
     * @param voice1 voice 1 in
     * @param voice2 voice 2 in
     * @param voice3 voice 3 in
     * @return filtered output, unsigned 16 bit
     */
    template<class Config, class I, bool Solo = false>
    uint16_t clock(Voice& voice1, Voice& voice2, Voice& voice3, unsigned solo = 0);
    template<class Config, bool Solo = false>
    uint16_t clockSpice(Voice& voice1, Voice& voice2, Voice& voice3, unsigned solo = 0);

    void setAnalogMode(AnalogMode mode);
    void setAnalogConfig(const AnalogConfig& config) { spice.configure(config); }
    void setAnalogClock(double hz) { spice.setClock(hz); }
    void setAnalogCapacitors(const Capacitor* pair) { spice.setCapacitors(pair); }
    double getAnalogTemperatureC() const { return spice.temperatureC(); }

    /**
     * Enable filter.
     *
     * @param enable
     */
    void enable(bool enable);

    /**
     * SID reset.
     */
    void reset();

    /**
     * Write Frequency Cutoff Low register.
     *
     * @param fc_lo Frequency Cutoff Low-Byte
     */
    void writeFC_LO(uint8_t fc_lo);

    /**
     * Write Frequency Cutoff High register.
     *
     * @param fc_hi Frequency Cutoff High-Byte
     */
    void writeFC_HI(uint8_t fc_hi);

    /**
     * Write Resonance/Filter register.
     *
     * @param res_filt Resonance/Filter
     */
    void writeRES_FILT(uint8_t res_filt);

    /**
     * Write filter Mode/Volume register.
     *
     * @param mode_vol Filter Mode/Volume
     */
    void writeMODE_VOL(uint8_t mode_vol);
    unsigned volumeRegister() const { return vol; }

    /**
     * Apply a signal to EXT-IN
     *
     * @param input a signed 16 bit sample
     */
    void input(int16_t input)
    {
        extin = input / 65535.f;
        updateExtVoltage();
    }

    void restart() { restartIntegrators(); spice.restart(); Vhp = 0; Vlp = 0; Vbp = 0; }

private:
    template<bool Solo>
    static void voiceInputs(Voice& v1, Voice& v2, Voice& v3, unsigned solo,
                            float (&waves)[3], uint8_t (&envelopes)[3])
    {
        // Every oscillator must produce its output, including the voices
        // used as modulators or read through OSC3 by the player.
        waves[0] = v1.output();
        waves[1] = v2.output();
        waves[2] = v3.output();
        envelopes[0] = v1.envelope()->output();
        envelopes[1] = v2.envelope()->output();
        envelopes[2] = v3.envelope()->output();
        if (Solo)
            for (unsigned i = 0; i < 3; ++i)
                if (solo != i + 1)
                {
                    waves[i] = 0.0f;
                    envelopes[i] = 0;
                }
    }

    void updateExtVoltage()
    {
        extVoltage = m_fmc.getNormalizedVoice(extin * (filtE ? 1.0f : mixerVoiceScale), 0);
    }

    template<class Config>
    inline int32_t route(const Config& config, float wav1, float wav2, float wav3,
                         uint8_t env1, uint8_t env2, uint8_t env3, int32_t& dry) const
    {
        constexpr bool noScaling = std::is_same<Config, FilterModelConfig8580>::value;
        const int32_t v1 = config.getNormalizedVoice(noScaling ? wav1 : wav1 * voice1Scale, env1);
        const int32_t v2 = config.getNormalizedVoice(noScaling ? wav2 : wav2 * voice2Scale, env2);
        const int32_t v3 = config.getNormalizedVoice(noScaling ? wav3 : wav3 * voice3Scale, env3) & voice3Connected;
        const int32_t wet = (v1 & route1) + (v2 & route2) + (v3 & route3) + (extVoltage & routeExt);
        dry = v1 + v2 + v3 + extVoltage - wet;
        return wet;
    }
};

} // namespace reSIDfp

namespace reSIDfp
{

template<class Config, class I, bool Solo>
uint16_t Filter::clock(Voice& voice1, Voice& voice2, Voice& voice3, unsigned solo)
{
    float waves[3];
    uint8_t envelopes[3];
    voiceInputs<Solo>(voice1, voice2, voice3, solo, waves, envelopes);
    const auto& config = static_cast<const Config&>(m_fmc);
    int32_t Vmix;
    const int32_t inputs = route(config, waves[0], waves[1], waves[2],
                                 envelopes[0], envelopes[1], envelopes[2], Vmix);

    Vhp = currentSummer[inputs + Vlp + currentResonance[Vbp]];
    Vbp = static_cast<const I&>(m_hpIntegrator).solve(Vhp);
    Vlp = static_cast<const I&>(m_bpIntegrator).solve(Vbp);
    Vmix += (Vlp & tapLP) + (Vbp & tapBP) + (Vhp & tapHP);
    return currentVolume[currentMixer[Vmix]];
}

} // namespace reSIDfp

#endif
