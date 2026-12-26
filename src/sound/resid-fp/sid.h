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

#ifndef SIDFP_H
#define SIDFP_H

#include <memory>

#include <cassert>
#include <cstdint>

#include "residfp/residfp_defs.h"
#include "siddefs-fp.h"
#include "ExternalFilter.h"
#include "Filter.h"
#include "Integrator6581.h"
#include "Integrator8580.h"
#include "Voice.h"
#include "Limiter.h"
#include "Noise.h"
#include "resample/PassThrough.h"

#include "State.h"

namespace reSIDfp
{

class Filter;
class Filter6581;
class Filter8580;
class Resampler;

/**
 * SID error exception.
 */
class SIDError
{
private:
    const char* message;

public:
    explicit SIDError(const char* msg) :
        message(msg) {}
    const char* getMessage() const { return message; }
};

/**
 * MOS6581/MOS8580 emulation.
 */
class SID
{
    friend class State;

private:
    /// Currently active filter
    Filter* filter;

    /// Filter used, if model is set to 6581
    Filter6581* const filter6581;

    /// Filter used, if model is set to 8580
    Filter8580* const filter8580;

    /// Resampler used by audio generation code.
    std::unique_ptr<Resampler> resampler;
    std::unique_ptr<Resampler> scopeResampler[4];

    /**
     * External filter that provides high-pass and low-pass filtering
     * to adjust sound tone slightly.
     */
    ExternalFilter externalFilter;

    /// SID voices
    Voice voice[3];
    unsigned soloVoice = 0;

    Noise m_noise;
    AnalogMode analogMode = AnalogMode::Classic;
    AnalogConfig analogConfig;
    AnalogProfile analogProfile = AnalogProfile::nominal();

    /// Used to amplify the output by x/2 to get an adequate playback volume
    int scaleFactor;

    /// Time to live for the last written value
    int busValueTtl;

    /// Current chip model's bus value TTL
    int modelTTL;

    /// Time until #voiceSync must be run.
    unsigned int nextVoiceSync;

    unsigned int offset_6581;

    /// Currently active chip model.
    ChipModel model;

    /// Currently selected combined waveforms strength.
    CombinedWaveforms cws;

    // Dac leakage
    double dacLeakage;

    /// Last written value
    uint8_t busValue;

    /// Paddle coordinates.
    //@{
    uint8_t paddleX = 0xff;
    uint8_t paddleY = 0xff;
    //@}

    /**
     * Emulated nonlinearity of the envelope DAC.
     *
     * @See Dac
     */
    float envDAC[256];

    /**
     * Emulated nonlinearity of the oscillator DAC.
     *
     * @See Dac
     */
    float oscDAC[4096];

    /// Parameters for save state
    Params* p;

private:
    /**
     * Age the bus value and zero it if it's TTL has expired.
     *
     * @param n the number of cycles
     */
    void ageBusValue(unsigned int n);

    /**
     * Calculate the numebr of cycles according to current parameters
     * that it takes to reach sync.
     *
     * @param sync whether to do the actual voice synchronization
     */
    void voiceSync(bool sync);

    /// clock waveform generators
    inline void clockWaveGen()
    {
        voice[0].wave()->clock();
        voice[1].wave()->clock();
        voice[2].wave()->clock();
    }

    /// clock envelope generators
    inline void clockEnvGen()
    {
        voice[0].envelope()->clock();
        voice[1].envelope()->clock();
        voice[2].envelope()->clock();
    }

    template<class Config, class I, bool Spice, bool Solo>
    inline int32_t clockFilt()
    {
        const unsigned solo = Solo ? soloVoice : 0;
        const uint16_t output = Spice ? filter->clockSpice<Config, Solo>(voice[0], voice[1], voice[2], solo)
            : filter->clock<Config, I, Solo>(voice[0], voice[1], voice[2], solo);
        const int32_t input = static_cast<int32_t>(output) + INT16_MIN;
        return Spice ? externalFilter.clockSpice(input) : externalFilter.clock(input);
    }

    template<bool Scope, bool Solo>
    int clockCycles(unsigned int cycles, int16_t* buf, ScopeFrame* scope);

    template<class Config, class I, bool Spice, class Sampling, bool Scope, bool Solo>
    int clockModel(unsigned int cycles, int16_t* buf, ScopeFrame* scope);

    void sampleScope();
    void writeScope(ScopeFrame& frame) const;

    template<bool Solo>
    int clockSamples(int16_t* buf, int bufSize);

    template<class Config, class I, bool Spice, class Sampling, bool Solo>
    int clockModel(int16_t* buf, int bufSize);

    /// scale and limit output
    inline int16_t getOutput(int32_t sample) const
    {
        const int32_t out = (scaleFactor * sample) / 2;
        return Limiter::softClip(out + m_noise.output());
    }

private:
    SID(const SID&) = delete;
    SID& operator=(const SID&) = delete;

public:
    SID();
    ~SID();

    /**
     * Set chip model.
     *
     * @param model chip model to use
     * @throw SIDError
     */
    void setChipModel(ChipModel model);

    /**
     * Get currently emulated chip model.
     */
    ChipModel getChipModel() const { return model; }

    /**
     * Set combined waveforms strength.
     *
     * @param cws strength of combined waveforms
     * @throw SIDError
     */
    void setCombinedWaveforms(CombinedWaveforms cws);

    /**
     * SID reset.
     */
    void reset();

    /**
     * 16-bit input (EXT IN). Write 16-bit sample to audio input. NB! The caller
     * is responsible for keeping the value within 16 bits. Note that to mix in
     * an external audio signal, the signal should be resampled to 1MHz first to
     * avoid sampling noise.
     *
     * @param value input level to set
     */
    void input(int value);

    /**
     * Read registers without altering state.
     *
     * @param offset SID register to read
     * @return value read from chip
     */
    uint8_t peek(int offset) const;

    /**
     * Read registers.
     *
     * Reading a write only register returns the last char written to any SID register.
     * The individual bits in this value start to fade down towards zero after a few cycles.
     * All bits reach zero within approximately $2000 - $4000 cycles.
     * It has been claimed that this fading happens in an orderly fashion,
     * however sampling of write only registers reveals that this is not the case.
     * NOTE: This is not correctly modeled.
     * The actual use of write only registers has largely been made
     * in the belief that all SID registers are readable.
     * To support this belief the read would have to be done immediately
     * after a write to the same register (remember that an intermediate write
     * to another register would yield that value instead).
     * With this in mind we return the last value written to any SID register
     * for $2000 cycles without modeling the bit fading.
     *
     * @param offset SID register to read
     * @return value read from chip
     */
    uint8_t read(int offset);

    /**
     * Write registers.
     *
     * @param offset chip register to write
     * @param value value to write
     */
    void write(int offset, uint8_t value);

    /**
     * Setting of SID sampling parameters.
     *
     * Use a clock freqency of 985248Hz for PAL C64, 1022730Hz for NTSC C64.
     * The default end of passband frequency is pass_freq = 0.9*sample_freq/2
     * for sample frequencies up to ~ 44.1kHz, and 20kHz for higher sample frequencies.
     *
     * The two sinc stages each have a fixed-size history. Rates that would
     * require a longer FIR are rejected.
     *
     * The end of passband frequency is also limited: pass_freq <= 0.9*sample_freq/2
     *
     * E.g. for a 44.1kHz sampling rate the end of passband frequency
     * is limited to slightly below 20kHz.
     * This constraint ensures that the FIR table is not overfilled.
     *
     * @param clockFrequency System clock frequency at Hz
     * @param method sampling method to use
     * @param samplingFrequency Desired output sampling rate
     * @throw SIDError
     */
    void setSamplingParameters(
        double clockFrequency,
        SamplingMethod method,
        double samplingFrequency,
        bool scope = false
    );

    /**
     * Clock SID forward using chosen output resampling algorithm.
     *
     * @param cycles c64 clocks to clock
     * @param buf audio output buffer
     * @return number of samples produced
     */
    int clock(unsigned int cycles, int16_t* buf);
    int clockScope(unsigned int cycles, int16_t* buf, ScopeFrame* scope);
    void setSoloVoice(unsigned voice) { soloVoice = voice <= 3 ? voice : 0; }

    /**
     * Clock SID forward using chosen output resampling algorithm.
     *
     * @param buf audio output buffer
     * @param bufSize the buffer size
     * @return number of c64 clocks run
     */
    int clock(int16_t* buf, int bufSize);

    /**
     * Clock SID forward with no audio production.
     * Only the digital parts are emulated,
     * the analog stage is ignored.
     *
     * @param cycles c64 clocks to clock.
     */
    void clockDigital(unsigned int cycles);

    /**
     * Clock SID forward with no audio production.
     *
     * @note:
     * You can't mix this method of clocking with the audio-producing
     * clock() because components that don't affect OSC3/ENV3 are not
     * emulated.
     *
     * @param cycles c64 clocks to clock.
     */
    void clockSilent(unsigned int cycles);

    /**
     * Set filter curve parameter for 6581 model.
     *
     * @see Filter6581::setFilterCurve(double)
     */
    void setFilter6581Curve(double filterCurve);

    /**
    * Set filter range parameter for 6581 model
    *
    * @see Filter6581::setFilterRange(double)
    */
    void setFilter6581Range(double adjustment);

    /**
     * Set filter curve parameter for 8580 model.
     *
     * @see Filter8580::setFilterCurve(double)
     */
    void setFilter8580Curve(double filterCurve);
    bool setFilterProfile(ChipModel chip, FilterProfile profile);
    FilterProfile getFilterProfile(ChipModel chip) const;

    /**
     * Enable filter emulation.
     *
     * @param enable false to turn off filter emulation
     */
    void enableFilter(bool enable);

    void setAnalogMode(AnalogMode mode);
    AnalogMode getAnalogMode() const { return analogMode; }
    bool setAnalogConfig(const AnalogConfig& config);
    bool setOutputBoard(OutputBoard board);
    OutputBoard getOutputBoard() const { return externalFilter.getOutputBoard(); }
    bool loadOrCreateAnalogProfile(const char* path, uint64_t seed, std::string* diagnostic = nullptr);
    AnalogCapacitors getAnalogCapacitors() const;
    bool setAnalogCapacitors(AnalogCapacitors values);
    double getAnalogTemperatureC() const { return filter->getAnalogTemperatureC(); }

    /**
     * Set paddle coordinates.
     */
    void setPaddle(uint8_t x, uint8_t y);

    /*
     * Set the DAC leakage level.
     */
    void setDacLeakage(double level);

    /*
     * Set the 6581 wave offset.
     */
    void setOffset6581(double offset);

    /*
     * Set the DC-Blocker resistance.
     */
    void setDCBRes(double res);

    /**
     * Set caps for 6581 model.
     */
    void set6581caps(CapsType type);

    /**
     * Set strong P+S for 6581 model.
     */
    void enableStrongPS(bool enable);

    /*
     * Set the background noise level.
     */
    void setNoiseLevel(int level);
};

} // namespace reSIDfp

#if RESIDFP_INLINING || defined(SID_CPP)

#include <algorithm>

#include "resample/Resampler.h"

namespace reSIDfp
{

RESIDFP_INLINE
void SID::ageBusValue(unsigned int n)
{
    if (likely(busValueTtl != 0))
    {
        if (unlikely(n >= static_cast<unsigned int>(busValueTtl)))
        {
            busValue = 0;
            busValueTtl = 0;
        }
        else
            busValueTtl -= static_cast<int>(n);
    }
}

RESIDFP_INLINE
int SID::clock(unsigned int cycles, int16_t* buf)
{
    return unlikely(soloVoice != 0) ? clockCycles<false, true>(cycles, buf, nullptr)
                                   : clockCycles<false, false>(cycles, buf, nullptr);
}

template<bool Scope, bool Solo>
int SID::clockCycles(unsigned int cycles, int16_t* buf, ScopeFrame* scope)
{
    if (unlikely(analogMode == AnalogMode::SpiceLite))
        return model == MOS6581
            ? clockModel<FilterModelConfig6581, Integrator6581, true, Resampler, Scope, Solo>(cycles, buf, scope)
            : clockModel<FilterModelConfig8580, Integrator8580, true, Resampler, Scope, Solo>(cycles, buf, scope);
    if (model == MOS6581)
    {
        if (!Scope && p->method == NONE)
            return clockModel<FilterModelConfig6581, Integrator6581, false, PassThrough, Scope, Solo>(cycles, buf, scope);
        return clockModel<FilterModelConfig6581, Integrator6581, false, Resampler, Scope, Solo>(cycles, buf, scope);
    }
    if (!Scope && p->method == NONE)
        return clockModel<FilterModelConfig8580, Integrator8580, false, PassThrough, Scope, Solo>(cycles, buf, scope);
    return clockModel<FilterModelConfig8580, Integrator8580, false, Resampler, Scope, Solo>(cycles, buf, scope);
}

template<class Config, class I, bool Spice, class Sampling, bool Scope, bool Solo>
int SID::clockModel(unsigned int cycles, int16_t* buf, ScopeFrame* scope)
{
    assert(buf);
    auto& sampling = static_cast<Sampling&>(*resampler);

    ageBusValue(cycles);
    int s = 0;

    while (cycles != 0)
    {
        unsigned int delta_t = std::min(nextVoiceSync, cycles);

        if (likely(delta_t > 0))
        {
            for (unsigned int i = 0; i < delta_t; i++)
            {
                clockWaveGen();
                clockEnvGen();

                const int32_t output = clockFilt<Config, I, Spice, Solo>();
                if (Scope)
                    sampleScope();
                if (unlikely(sampling.input(output)))
                {
                    if (Scope)
                        writeScope(scope[s]);
                    buf[s++] = getOutput(sampling.output());
                }
            }

            cycles -= delta_t;
            nextVoiceSync -= delta_t;
        }

        if (unlikely(nextVoiceSync == 0))
        {
            voiceSync(true);
        }
    }

    return s;
}

RESIDFP_INLINE
int SID::clock(int16_t* buf, int bufSize)
{
    return unlikely(soloVoice != 0) ? clockSamples<true>(buf, bufSize)
                                   : clockSamples<false>(buf, bufSize);
}

template<bool Solo>
int SID::clockSamples(int16_t* buf, int bufSize)
{
    if (unlikely(analogMode == AnalogMode::SpiceLite))
        return model == MOS6581
            ? clockModel<FilterModelConfig6581, Integrator6581, true, Resampler, Solo>(buf, bufSize)
            : clockModel<FilterModelConfig8580, Integrator8580, true, Resampler, Solo>(buf, bufSize);
    if (model == MOS6581)
    {
        if (p->method == NONE)
            return clockModel<FilterModelConfig6581, Integrator6581, false, PassThrough, Solo>(buf, bufSize);
        return clockModel<FilterModelConfig6581, Integrator6581, false, Resampler, Solo>(buf, bufSize);
    }
    if (p->method == NONE)
        return clockModel<FilterModelConfig8580, Integrator8580, false, PassThrough, Solo>(buf, bufSize);
    return clockModel<FilterModelConfig8580, Integrator8580, false, Resampler, Solo>(buf, bufSize);
}

template<class Config, class I, bool Spice, class Sampling, bool Solo>
int SID::clockModel(int16_t* buf, int bufSize)
{
    assert(buf);
    assert(bufSize > 0);
    auto& sampling = static_cast<Sampling&>(*resampler);

    int cycles = 0;

    for (int s = 0; s < bufSize;)
    {
        unsigned int delta_t = nextVoiceSync;

        if (likely(delta_t > 0))
        {
            unsigned int i = 0;
            do
            {
                i++;
                clockWaveGen();
                clockEnvGen();

                const int32_t output = clockFilt<Config, I, Spice, Solo>();
                if (unlikely(sampling.input(output)))
                {
                    buf[s++] = getOutput(sampling.output());
                    if (unlikely(s == bufSize))
                    {
                        break;
                    }
                }
            }
            while (i < delta_t);

            cycles += i;
            nextVoiceSync -= i;
        }

        if (likely(nextVoiceSync == 0))
        {
            voiceSync(true);
        }
    }

    ageBusValue(cycles);

    return cycles;
}

} // namespace reSIDfp

#endif

#endif
