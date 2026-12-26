// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef RESIDFP_SPICELITE_H
#define RESIDFP_SPICELITE_H

#include "residfp/residfp_defs.h"
#include "AnalogProfile.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace reSIDfp
{

class FilterModelConfig;

/** Reduced transient circuit for the two SID filter capacitors and the analog rail. */
class SpiceLite
{
    friend class State;

public:
    struct Nodes
    {
        double hp, bp, lp;
    };

    SpiceLite(const FilterModelConfig& model, ChipModel chip);
    void configure(const AnalogConfig& config);
    void setClock(double hz);
    void setCutoff6581(double voltage) { cutoff = voltage; }
    void setCutoff8580(double width) { bankWidth = width; }
    void setGate8580(double voltage);
    void set6581Mobility(double mobility, double snakeScale = 1.0);
    void setCapacitors(const Capacitor* pair);
    void restart();
    void modulate(float (&voices)[3], unsigned volume);
    void writeVolume(unsigned previous, unsigned next);
    template<bool OldChip>
    uint16_t clockOutput(double voltage);
    Nodes step(double input, const uint16_t* summer, unsigned summerEnd,
               const uint16_t* resonance, unsigned taps, bool connected);
    double temperatureC() const { return state.temperature; }

    template<class Value>
    static double interpolate(const Value* table, unsigned end, double index)
    {
        if (!(index > 0.0))
            return table[0];
        if (index >= end)
            return table[end];
        return interpolateSegment(table, index);
    }

private:
    static constexpr unsigned lastVoltage = 65535;
    static constexpr unsigned modulationPeriod = 32;
    struct Pair { double bp, lp; };

    template<class Value>
    static double interpolateSegment(const Value* table, double index)
    {
        const auto i = static_cast<int>(index);
        return table[i] + (index - i) * (table[i + 1] - table[i]);
    }

    static double voltage(double value)
    {
        return std::max(0.0, std::min(value, static_cast<double>(lastVoltage)));
    }

    struct Memory
    {
        Pair charge{};
        Pair slope{};
        Pair dielectric{};
        double bleed[3]{};
        double temperature = 27.0;
        double sag = 0.0;
        double phase = 0.0;
        double rail = 0.0;
        double loadSum = 0.0;
        unsigned ticks = 0;
    } state;

    // Kept separate from Memory so states written by earlier builds load.
    struct Dynamics
    {
        Pair overload{};
        Pair overloadCenter{};
        double boardTemperature = 27.0;
        double digitalSag = 0.0;
        double digitalLoadSum = 0.0;
        double previousVoice[3]{};
        double dividerRatio = 0.5;
        double output = 0.0;
        double outputTransient = 0.0;
        double switchingLoad = 0.0;
        bool outputPrimed = false;
    } dynamics;

    const uint16_t* const amplifierTable;
    const double* const ekvTable;
    const bool oldChip;
    const double n16;
    const double inverseN16;
    const double voltageMinimum;
    const double supplyThreshold;
    const double mosThreshold;
    double snakeWidth;
    const double nominalBias;
    const double bodyAtBias;

    AnalogConfig settings;
    double frequency = 1e6;
    double mobility = 0.0;
    Capacitor caps[2];
    double cutoff = 0.0;
    double bankWidth = 0.0;
    // Keep corresponding BP and LP coefficients adjacent for each stage solve.
    struct CapacitorSteps
    {
        double beta[2], ekvScale[2], snakeScale[2], leakage[2];
        double esr[2], absorption[2], relaxation[2], biasLoss[2];
    } devices;
    double inverseThermalScale = 1.0;
    double thresholdShift = 0.0;
    double amplifierBiasShift = 0.0;
    double modulatedRail = 0.0;
    double dividerSwing = 0.0;
    double railAtOutput = 0.0;
    double bleedAlpha = 0.0;
    double sagAlpha = 0.0;
    double localSagAlpha = 0.0;
    double boardAlpha = 0.0;
    double junctionAlpha = 0.0;
    double dividerAlpha = 0.0;
    double rippleGain = 1.0;
    double ripplePhase = 0.0;
    double phaseStep = 0.0;
    double coupling = 0.0;
    double edgeCoupling = 0.0;
    double outputAlpha = 0.0;
    double outputTransientRetention = 0.0;
    double overloadAttack = 0.0;
    double overloadRecovery = 0.0;
    double overloadCenterAlpha = 0.0;
    double overloadHeadroom = 0.0;
    double inverseOverloadHeadroom = 0.0;
    double overloadDroop = 0.0;
    double overloadGateScale = 0.0;
    Pair integratorBias{};
    Pair passFetThreshold{};
    uint16_t outputTransfer[1025]{};
    double stepSize = 1.0;
    unsigned substeps = 1;
    bool solveSeriesResistance = false;

    void updateCapacitorConstants();
    void updateDevices();
    void updateModulation();
    void updateOverload();
    void updateAmplifierBias();
    void buildOutputTransfer();
    struct Amplifiers { Nodes output; Pair summingNodes; };
    inline Amplifiers voltages(Pair charge, Pair slope, double input, const uint16_t* summer,
                               unsigned summerEnd, const uint16_t* resonance) const;
    template<unsigned Stage>
    inline double tapVoltage(double charge, double slope) const;
    template<bool OldChip>
    inline Pair currents(Pair charge, Pair slope, double input, const uint16_t* summer,
                         unsigned summerEnd, const uint16_t* resonance) const;
    template<bool OldChip>
    Pair solveCurrents(Pair charge, Pair slope, double input, const uint16_t* summer,
                       unsigned summerEnd, const uint16_t* resonance) const;
    template<bool OldChip, bool ImplicitESR>
    inline Pair integratorCurrent(Pair charge, Pair seed, double input, const uint16_t* summer,
                                   unsigned summerEnd, const uint16_t* resonance) const;
    template<bool OldChip, bool ImplicitESR, bool OneStep = false>
    Nodes stepModel(double input, const uint16_t* summer, unsigned summerEnd,
                    const uint16_t* resonance, unsigned taps);
};

inline void SpiceLite::modulate(float (&voices)[3], unsigned volume)
{
    double ac[3];
    double edgeEnergy = 0.0;
    double voiceEnergy = 0.0;
    for (unsigned i = 0; i < 3; ++i)
    {
        const double centered = voices[i] - state.bleed[i];
        const double edge = voices[i] - dynamics.previousVoice[i];
        state.bleed[i] += bleedAlpha * centered;
        dynamics.previousVoice[i] = voices[i];
        voiceEnergy += centered * centered;
        edgeEnergy += std::abs(edge);
        // The faster capacitive path sits on top of common-impedance coupling.
        ac[i] = centered + edgeCoupling * edge;
    }

    state.loadSum += 0.26 + (0.12 / 15.0) * volume + voiceEnergy;
    dynamics.digitalLoadSum += edgeEnergy + dynamics.switchingLoad;
    dynamics.switchingLoad = 0.0;
    if (++state.ticks == modulationPeriod)
        updateModulation();

    // These unequal path lengths are estimates for the die layout.
    voices[0] += static_cast<float>(coupling * (0.93 * ac[1] + 0.37 * ac[2]));
    voices[1] += static_cast<float>(coupling * (0.81 * ac[0] + 1.08 * ac[2]));
    voices[2] += static_cast<float>(coupling * (0.44 * ac[0] + 0.96 * ac[1]));
}

template<bool OldChip>
inline uint16_t SpiceLite::clockOutput(double volts)
{
    // The volume amplifier produces a 16-bit range. The follower has
    // a final knot at 65536, so the input always lies inside a segment.
    const double pin = OldChip ? interpolateSegment(outputTransfer, volts / 64.0) : volts;
    const double target = pin + dynamics.outputTransient + railAtOutput;
    dynamics.outputTransient *= outputTransientRetention;
    if (!dynamics.outputPrimed)
    {
        dynamics.output = target;
        dynamics.outputPrimed = true;
    }
    dynamics.output += outputAlpha * (target - dynamics.output);
    return static_cast<uint16_t>(voltage(dynamics.output));
}

} // namespace reSIDfp
#endif
