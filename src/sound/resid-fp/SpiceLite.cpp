// SPDX-License-Identifier: GPL-2.0-or-later
#include "SpiceLite.h"

#include "FilterModelConfig6581.h"
#include <algorithm>
#include <cmath>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define RESIDFP_SPICE_SSE2
#endif

#if defined(__GNUC__) || defined(__clang__)
#define SPICE_INLINE __attribute__((always_inline)) inline
#elif defined(_MSC_VER)
#define SPICE_INLINE __forceinline
#else
#define SPICE_INLINE inline
#endif

namespace reSIDfp
{
namespace
{
constexpr double pi = 3.14159265358979323846;
constexpr double referenceKelvin = 300.15;
constexpr double halfSurfacePotential = 0.7;
constexpr double palClock = 985248.0;

double pole(double dt, double seconds) { return -std::expm1(-dt / seconds); }

double clampValue(double value, double low, double high)
{
    return std::max(low, std::min(value, high));
}

double square(double value) { return value * value; }

// The two devices use the same equations with different coefficients.
// Evaluate both stages in double precision, using two lanes when available.
class DoublePair
{
#ifdef RESIDFP_SPICE_SSE2
    __m128d value;
    explicit DoublePair(__m128d packed) : value(packed) {}

public:
    DoublePair(double bp, double lp) : value(_mm_setr_pd(bp, lp)) {}
    explicit DoublePair(double both) : value(_mm_set1_pd(both)) {}
    explicit DoublePair(const double (&pair)[2]) : value(_mm_loadu_pd(pair)) {}
    double bp() const { return _mm_cvtsd_f64(value); }
    double lp() const { return _mm_cvtsd_f64(_mm_unpackhi_pd(value, value)); }
    DoublePair operator+(DoublePair b) const { return DoublePair(_mm_add_pd(value, b.value)); }
    DoublePair operator-(DoublePair b) const { return DoublePair(_mm_sub_pd(value, b.value)); }
    DoublePair operator*(DoublePair b) const { return DoublePair(_mm_mul_pd(value, b.value)); }
    DoublePair operator/(DoublePair b) const { return DoublePair(_mm_div_pd(value, b.value)); }
    DoublePair maximum(DoublePair b) const { return DoublePair(_mm_max_pd(value, b.value)); }
    DoublePair sqrt() const { return DoublePair(_mm_sqrt_pd(value)); }
    DoublePair abs() const { return DoublePair(_mm_andnot_pd(_mm_set1_pd(-0.0), value)); }
#else
    double bpValue, lpValue;

public:
    DoublePair(double bp, double lp) : bpValue(bp), lpValue(lp) {}
    explicit DoublePair(double both) : DoublePair(both, both) {}
    explicit DoublePair(const double (&pair)[2]) : DoublePair(pair[0], pair[1]) {}
    double bp() const { return bpValue; }
    double lp() const { return lpValue; }
    DoublePair operator+(DoublePair b) const { return {bp() + b.bp(), lp() + b.lp()}; }
    DoublePair operator-(DoublePair b) const { return {bp() - b.bp(), lp() - b.lp()}; }
    DoublePair operator*(DoublePair b) const { return {bp() * b.bp(), lp() * b.lp()}; }
    DoublePair operator/(DoublePair b) const { return {bp() / b.bp(), lp() / b.lp()}; }
    DoublePair maximum(DoublePair b) const { return {std::max(bp(), b.bp()), std::max(lp(), b.lp())}; }
    DoublePair sqrt() const { return {std::sqrt(bp()), std::sqrt(lp())}; }
    DoublePair abs() const { return {std::abs(bp()), std::abs(lp())}; }
#endif
};
}

SpiceLite::SpiceLite(const FilterModelConfig& config, ChipModel chip) :
    amplifierTable(config.getOpampRevTable()),
    ekvTable(chip == MOS6581 ? static_cast<const FilterModelConfig6581&>(config).getSpiceEkvTable() : nullptr),
    oldChip(chip == MOS6581),
    n16(config.getVoltageScale()),
    inverseN16(1.0 / n16),
    voltageMinimum(config.getVoltageMinimum()),
    supplyThreshold(config.getVoltagePosition(config.getVddt())),
    mosThreshold(config.getVth() * n16),
    snakeWidth(oldChip ? static_cast<const FilterModelConfig6581&>(config).getWL_snake() : 0.0),
    nominalBias(config.getOpampRev(32768)),
    bodyAtBias(std::sqrt(halfSurfacePotential + voltageMinimum + nominalBias / n16)),
    mobility(config.getMobility())
{
    const auto profile = AnalogProfile::nominal();
    buildOutputTransfer();
    setCapacitors(profile.select(chip, CAPS470));
    if (oldChip)
        set6581Mobility(mobility);
    setClock(frequency);
}

void SpiceLite::configure(const AnalogConfig& config)
{
    settings = config;
    setClock(frequency);
}

void SpiceLite::setClock(double hz)
{
    frequency = hz;
    const double cycle = 1.0 / hz;
    const double dt = modulationPeriod * cycle;
    bleedAlpha = pole(cycle, 1.0 / (2 * pi * 150.0));
    sagAlpha = pole(dt, 0.0040);
    localSagAlpha = pole(dt, 0.00016);
    boardAlpha = pole(dt, settings.thermalTimeSeconds);
    junctionAlpha = pole(dt, 0.09 * settings.thermalTimeSeconds);
    dividerAlpha = pole(dt, 0.00035);
    const double ripplePole = 2 * pi * settings.rippleHz * 0.00075;
    rippleGain = 1.0 / std::sqrt(1.0 + square(ripplePole));
    ripplePhase = std::atan(ripplePole);
    phaseStep = settings.rippleHz * dt;
    coupling = settings.crosstalk * (oldChip ? 1.0 : 0.35);
    edgeCoupling = oldChip ? 5.0 : 2.5;
    outputAlpha = pole(cycle, oldChip ? 1.55e-6 : 0.70e-6);
    outputTransientRetention = std::exp(-cycle / (oldChip ? 3.2e-6 : 1.4e-6));
    overloadAttack = pole(cycle, 1.8e-6);
    overloadRecovery = pole(cycle, 12e-6);
    overloadCenterAlpha = pole(cycle, 0.0015);
    updateCapacitorConstants();
    updateDevices();
}

void SpiceLite::set6581Mobility(double uCox, double snakeScale)
{
    mobility = uCox;
    snakeWidth = FilterModelConfig6581::getInstance()->getWL_snake() * snakeScale;
    // The fitted process current sets the strength of the four-FET inverter
    // under load. Anchor the estimates to the generic 20 uA/V^2 model.
    const double relativeDrive = std::sqrt(std::max(0.05, uCox / 20e-6));
    overloadHeadroom = n16 * (0.75 + 0.45 * relativeDrive);
    inverseOverloadHeadroom = 1.0 / overloadHeadroom;
    overloadDroop = n16 * 0.20 / relativeDrive;
    overloadGateScale = n16 * 0.055 / relativeDrive;
    updateDevices();
}

void SpiceLite::setGate8580(double voltage)
{
    cutoff = voltage;
    updateDevices();
}

void SpiceLite::setCapacitors(const Capacitor* pair)
{
    caps[0] = pair[0];
    caps[1] = pair[1];
    updateCapacitorConstants();
    updateDevices();
}

void SpiceLite::restart()
{
    // A SID reset does not cool the die or reset the mains phase.
    state.charge = {};
    state.slope = {};
    state.dielectric = {};
    for (double& voltage : state.bleed)
        voltage = 0.0;
    for (double& value : dynamics.previousVoice)
        value = 0.0;
    dynamics.overload = {};
    dynamics.overloadCenter = {};
    dynamics.outputTransient = 0.0;
    dynamics.outputPrimed = false;
    updateAmplifierBias();
}

void SpiceLite::updateCapacitorConstants()
{
    // Capacitor voltage changes in proportion to dt/C. Keep each step at
    // the same scale used for the smallest factory-profile capacitor.
    const double factoryMinimum = oldChip ? 313.5 : 17600.0;
    const double smallest = std::min(caps[0].pf, caps[1].pf);
    const double speed = std::max(1.0, factoryMinimum / smallest);
    // A standard pair can run at one step per SSI-2001 clock. Keep finer
    // subdivision for small capacitors and underclocked hosts.
    constexpr double ssiClock = 14318180.0 / 16.0;
    const double steps = speed == 1.0 && frequency >= ssiClock ? 1.0 : std::ceil(0.95e6 * speed / frequency);
    substeps = static_cast<unsigned>(clampValue(steps, 1.0, 256.0));
    stepSize = 1.0 / substeps;
    // Stock ceramics are around one ohm. Use an algebraic solve for large
    // series resistances, where predicting the instantaneous drop can oscillate.
    solveSeriesResistance = std::max(caps[0].esrOhm, caps[1].esrOhm) > 50.0;
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto& c = caps[i];
        devices.absorption[i] = c.absorption / (c.absorptionSeconds * frequency);
        devices.relaxation[i] = -std::expm1(-1.0 / (c.absorptionSeconds * frequency * substeps));
        devices.biasLoss[i] = c.voltageLoss / (n16 * c.ratedV);
    }
}

void SpiceLite::updateDevices()
{
    const double deltaC = state.temperature - 27.0;
    const double thermalScale = (referenceKelvin + deltaC) / referenceKelvin;
    inverseThermalScale = 1.0 / thermalScale;
    const double hotMobility = std::pow(thermalScale, -1.5);
    thresholdShift = n16 * (-0.0018 * deltaC);
    const double groundShift = dynamics.digitalSag * (oldChip ? 0.12 : 0.05);
    amplifierBiasShift = n16 * ((oldChip ? 0.28 : 0.02) * state.rail - groundShift);
    // Ceff*f_switch sets the switched-capacitor conductance. The temperature
    // sensor modulates the other leg. The transfer is linearized about the
    // nominal midpoint to compensate the first-order mobility change.
    const double dividerTrim = 4.0 * (dynamics.dividerRatio - 0.5);
    modulatedRail = oldChip ? supplyThreshold + state.rail * n16 :
        state.rail * n16 * 0.06 + (cutoff - nominalBias) * dividerTrim + 0.85 * thresholdShift;
    dividerSwing = 0.60 * state.rail * n16;
    railAtOutput = n16 * ((oldChip ? 0.055 : 0.009) * state.rail - groundShift);
    updateAmplifierBias();
    const double boardDelta = dynamics.boardTemperature - 27.0;
    const double hotLeakage = std::exp2(boardDelta / 20.0);
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto& c = caps[i];
        const double cap = c.pf * 1e-12 * (1.0 + c.tempPpm * 1e-6 * boardDelta);
        const double capPerSecond = cap * frequency;
        devices.beta[i] = (hotMobility * mobility) / (2.0 * capPerSecond * n16);
        devices.snakeScale[i] = devices.beta[i] * (snakeWidth * (i == 0 ? 1.0 : 1.0232));
        // Convert the unquantized 6581 EKV table to voltage counts per cycle.
        devices.ekvScale[i] = (65535.0 / 32767.0) * (470e-6 / capPerSecond) *
            mobility * hotMobility * square(thermalScale);
        devices.leakage[i] = hotLeakage / (c.insulationOhm * capPerSecond);
        devices.esr[i] = c.esrOhm * capPerSecond;
    }
}

void SpiceLite::updateModulation()
{
    const double load = std::min(1.0, state.loadSum / modulationPeriod);
    const double digital = std::min(1.0, dynamics.digitalLoadSum / modulationPeriod);
    const double power = std::min(1.0, load + 0.25 * digital);
    const double rise = settings.selfHeatingC * power * (oldChip ? 1.0 : 0.6);
    dynamics.boardTemperature += boardAlpha *
        (settings.ambientC + 0.58 * rise - dynamics.boardTemperature);
    state.temperature += junctionAlpha *
        (dynamics.boardTemperature + 0.42 * rise - state.temperature);
    state.sag += sagAlpha * (settings.railSagVolts * load - state.sag);
    dynamics.digitalSag += localSagAlpha * (settings.railSagVolts * digital - dynamics.digitalSag);
    state.phase += phaseStep;
    state.phase -= std::floor(state.phase);
    state.rail = settings.rippleVolts * rippleGain * std::sin(2 * pi * state.phase - ripplePhase)
                 - state.sag - 0.20 * dynamics.digitalSag;
    if (!oldChip)
    {
        const double kelvin = referenceKelvin + state.temperature - 27.0;
        const double sensor = (kelvin / referenceKelvin) *
            std::sqrt(kelvin / referenceKelvin);
        const double ratio = sensor * (frequency / palClock) * (1.0 - 0.045 * state.rail);
        dynamics.dividerRatio += dividerAlpha *
            (ratio / (1.0 + ratio) - dynamics.dividerRatio);
    }
    state.loadSum = 0.0;
    dynamics.digitalLoadSum = 0.0;
    state.ticks = 0;
    updateDevices();
}

void SpiceLite::writeVolume(unsigned previous, unsigned next)
{
    const unsigned changed = previous ^ next;
    if (!changed)
        return;
    const unsigned rising = changed & next;
    double kick = 0.0;
    for (unsigned bit = 0; bit < 4; ++bit)
    {
        const unsigned mask = 1u << bit;
        if (changed & mask)
        {
            // Routing charge is asymmetric for closing and opening switches.
            kick += (rising & mask ? 1.0 : -0.72) * (1.0 + 0.34 * bit);
            dynamics.switchingLoad += 0.32;
        }
    }
    const double pulse = n16 * (oldChip ? 0.0040 : 0.0022);
    dynamics.outputTransient = clampValue(dynamics.outputTransient + pulse * kick,
                                          -n16 * 0.055, n16 * 0.055);
}

void SpiceLite::buildOutputTransfer()
{
    // NMOS source follower loaded by the 6581's external pulldown.
    // Solve Vs + k*sqrt(Vs) = Vgate - Vth for a square-law device.
    const double k = 0.60;
    const auto follower = [&](double gate) {
        return square(std::sqrt(std::max(0.0, gate - 1.31) + square(0.5 * k)) - 0.5 * k);
    };
    const double bias = voltageMinimum + nominalBias * inverseN16;
    const double center = follower(bias);
    const double normalize = 1.0 + k / (2.0 * std::sqrt(center));
    for (unsigned i = 0; i <= 1024; ++i)
    {
        const double value = static_cast<double>(i) * 64.0;
        const double volts = voltageMinimum + value * inverseN16;
        // Preserve the quiet-signal gain of the upstream volume-stage fit.
        const double pin = oldChip ? nominalBias + n16 * normalize * (follower(volts) - center) : value;
        outputTransfer[i] = static_cast<uint16_t>(voltage(pin) + 0.5);
    }
}

SPICE_INLINE void SpiceLite::updateOverload()
{
    // The filter capacitors can carry a large steady DC offset with silent
    // input. Track that bias so it doesn't masquerade as signal overdrive.
    const Pair excursion{state.charge.bp - dynamics.overloadCenter.bp,
                         state.charge.lp - dynamics.overloadCenter.lp};
    dynamics.overloadCenter.bp += overloadCenterAlpha * excursion.bp;
    dynamics.overloadCenter.lp += overloadCenterAlpha * excursion.lp;
    if (dynamics.overload.bp == 0.0 && dynamics.overload.lp == 0.0 &&
        std::abs(excursion.bp) <= overloadHeadroom && std::abs(excursion.lp) <= overloadHeadroom)
        return;
    const auto recover = [&](double charge, double previous) {
        const double demand = charge * inverseOverloadHeadroom;
        const double target = clampValue(demand - clampValue(demand, -1.0, 1.0), -1.0, 1.0);
        const bool loading = previous * target >= 0.0 && std::abs(target) > std::abs(previous);
        const double next = previous + (loading ? overloadAttack : overloadRecovery) * (target - previous);
        return std::abs(next) < 1e-9 ? 0.0 : next;
    };
    dynamics.overload.bp = recover(excursion.bp, dynamics.overload.bp);
    dynamics.overload.lp = recover(excursion.lp, dynamics.overload.lp);
    updateAmplifierBias();
}

void SpiceLite::updateAmplifierBias()
{
    integratorBias = {amplifierBiasShift + overloadDroop * dynamics.overload.bp,
                      amplifierBiasShift + overloadDroop * dynamics.overload.lp};
    passFetThreshold = {mosThreshold + overloadGateScale * std::abs(dynamics.overload.bp),
                        mosThreshold + overloadGateScale * std::abs(dynamics.overload.lp)};
}

SPICE_INLINE SpiceLite::Amplifiers SpiceLite::voltages(Pair charge, Pair slope, double input, const uint16_t* summer,
                                                       unsigned summerEnd, const uint16_t* resonance) const
{
    const double acrossBP = charge.bp + devices.esr[0] * slope.bp;
    const double acrossLP = charge.lp + devices.esr[1] * slope.lp;
    const double xbp = interpolate(amplifierTable, lastVoltage, 32768.0 + 0.5 * acrossBP)
        + integratorBias.bp;
    const double xlp = interpolate(amplifierTable, lastVoltage, 32768.0 + 0.5 * acrossLP)
        + integratorBias.lp;
    const double bp = voltage(xbp - acrossBP);
    const double lp = voltage(xlp - acrossLP);
    const double feedback = interpolate(resonance, lastVoltage, bp - amplifierBiasShift);
    const double hp = voltage(interpolate(summer, summerEnd, input + lp + feedback) + amplifierBiasShift);
    return {{hp, bp, lp}, {voltage(xbp), voltage(xlp)}};
}

template<unsigned Stage>
inline double SpiceLite::tapVoltage(double charge, double slope) const
{
    const double across = charge + devices.esr[Stage] * slope;
    const double bias = Stage == 0 ? integratorBias.bp : integratorBias.lp;
    const double node = interpolate(amplifierTable, lastVoltage, 32768.0 + 0.5 * across)
        + bias;
    return voltage(node - across);
}

template<bool OldChip>
SPICE_INLINE SpiceLite::Pair SpiceLite::currents(Pair charge, Pair seriesSlope, double input, const uint16_t* summer,
                                                unsigned summerEnd, const uint16_t* resonance) const
{
    const auto amp = voltages(charge, seriesSlope, input, summer, summerEnd, resonance);
    const DoublePair source(amp.output.hp, amp.output.bp);
    const DoublePair node(amp.summingNodes.bp, amp.summingNodes.lp);
    const DoublePair voltage(charge.bp, charge.lp);
    const DoublePair dielectric(state.dielectric.bp, state.dielectric.lp);
    const auto leakage = DoublePair(devices.leakage) * voltage;
    const auto absorption = DoublePair(devices.absorption) * (voltage - dielectric);
    const DoublePair differentialCap = (DoublePair(1.0) -
        DoublePair(devices.biasLoss) * voltage.abs()).maximum(DoublePair(0.7));

    // Reference the substrate body effect to the measured amplifier bias.
    const auto average = (source + node) * DoublePair(0.5 * inverseN16) +
        DoublePair(voltageMinimum);
    const auto body = DoublePair(n16 * (OldChip ? 0.32 : 0.18)) *
        ((DoublePair(halfSurfacePotential) + average).sqrt() - DoublePair(bodyAtBias));
    const auto shift = DoublePair(thresholdShift) + body;
    const DoublePair zero(0.0);
    if (OldChip)
    {
        const auto rail = DoublePair(modulatedRail) - shift;
        const auto fromInput = (rail - source).maximum(zero);
        const auto fromDac = (rail - DoublePair(cutoff) - DoublePair(dividerSwing)).maximum(zero);

        // The cutoff DAC fit already sets the DC gate bias. Apply the traced
        // divider differences to the signal excursion around that bias.
        const auto inputSquared = fromInput * fromInput;
        const auto atBias = (rail - DoublePair(nominalBias + amplifierBiasShift)).maximum(zero);
        const auto divider = DoublePair(0.5) * (inputSquared + fromDac * fromDac) +
            DoublePair(0.050, 0.012) * (inputSquared - atBias * atBias);
        const auto gate = rail - divider.maximum(zero).sqrt();
        const auto overdrive = gate - DoublePair(passFetThreshold.bp, passFetThreshold.lp) - shift;
        const auto vs = (overdrive - node) * DoublePair(inverseThermalScale) + DoublePair(32768.0);
        const auto vd = (overdrive - source) * DoublePair(inverseThermalScale) + DoublePair(32768.0);
        const DoublePair forward(interpolate(ekvTable, lastVoltage, vs.bp()),
                                 interpolate(ekvTable, lastVoltage, vs.lp()));
        const DoublePair reverse(interpolate(ekvTable, lastVoltage, vd.bp()),
                                 interpolate(ekvTable, lastVoltage, vd.lp()));
        const auto acrossSnake = (rail - node).maximum(zero);
        const auto snake = DoublePair(devices.snakeScale) *
            (acrossSnake * acrossSnake - inputSquared);
        const auto slope = (snake + DoublePair(devices.ekvScale) *
            (forward - reverse) - leakage - absorption) / differentialCap;
        return {slope.bp(), slope.lp()};
    }

    // The DAC drive nodes sit inside amplifier feedback loops. Their
    // fitted closed-loop voltages already include the static drive behavior.
    // The cutoff word sets the widths of the parallel FET banks.
    const auto gate = DoublePair(cutoff + modulatedRail) - shift;
    const auto a = (gate - node).maximum(zero);
    const auto b = (gate - source).maximum(zero);
    const auto drive = DoublePair(bankWidth) * (a + b);
    const auto slope = (DoublePair(devices.beta) * drive * (a - b) -
        leakage - absorption) / differentialCap;
    return {slope.bp(), slope.lp()};
}

template<bool OldChip>
SpiceLite::Pair SpiceLite::solveCurrents(Pair charge, Pair slope, double input, const uint16_t* summer,
                                        unsigned summerEnd, const uint16_t* resonance) const
{
    // Close the instantaneous I*R feedback around both capacitor branches.
    // Use the two local derivatives so resonance coupling is in the solve.
    const auto residual = [&](Pair guess) {
        const Pair current = currents<OldChip>(charge, guess, input, summer, summerEnd, resonance);
        return Pair{current.bp - guess.bp, current.lp - guess.lp};
    };
    const auto magnitude = [](Pair value) {
        return std::max(std::abs(value.bp), std::abs(value.lp));
    };
    Pair error = residual(slope);
    for (unsigned iteration = 0; iteration < 6 && magnitude(error) * stepSize > 0.002; ++iteration)
    {
        // Perturb by roughly one normalized voltage count at each ESR.
        const double bpDelta = 1.0 / std::max(1.0, devices.esr[0]);
        const double lpDelta = 1.0 / std::max(1.0, devices.esr[1]);
        const Pair bp = residual({slope.bp + bpDelta, slope.lp});
        const Pair lp = residual({slope.bp, slope.lp + lpDelta});
        const double a = (bp.bp - error.bp) / bpDelta;
        const double b = (lp.bp - error.bp) / lpDelta;
        const double c = (bp.lp - error.lp) / bpDelta;
        const double d = (lp.lp - error.lp) / lpDelta;
        const double determinant = a * d - b * c;
        if (std::abs(determinant) < 1e-8)
            break;
        const Pair correction{(b * error.lp - d * error.bp) / determinant,
                              (c * error.bp - a * error.lp) / determinant};
        // Limit the correction when it crosses a clamp on an amplifier.
        bool improved = false;
        for (double fraction = 1.0; fraction >= 0.125; fraction *= 0.5)
        {
            const Pair next{slope.bp + fraction * correction.bp, slope.lp + fraction * correction.lp};
            const Pair nextError = residual(next);
            if (magnitude(nextError) < magnitude(error))
            {
                slope = next;
                error = nextError;
                improved = true;
                break;
            }
        }
        if (!improved)
            break;
    }
    return slope;
}

template<bool OldChip, bool ImplicitESR>
SPICE_INLINE SpiceLite::Pair SpiceLite::integratorCurrent(Pair charge, Pair seed, double input,
                                                         const uint16_t* summer, unsigned summerEnd,
                                                         const uint16_t* resonance) const
{
    return ImplicitESR ? solveCurrents<OldChip>(charge, seed, input, summer, summerEnd, resonance)
                       : currents<OldChip>(charge, seed, input, summer, summerEnd, resonance);
}

SpiceLite::Nodes SpiceLite::step(double input, const uint16_t* summer, unsigned summerEnd,
                                const uint16_t* resonance, unsigned taps, bool connected)
{
    if (oldChip)
        updateOverload();

    // A disconnected, settled filter only needs the slow rail and temperature ticks.
    if (!taps && !connected && state.ticks != 0 && !solveSeriesResistance &&
        std::abs(state.slope.bp) < 0.25 && std::abs(state.slope.lp) < 0.25)
        return {};

    if (oldChip)
    {
        if (solveSeriesResistance)
            return stepModel<true, true>(input, summer, summerEnd, resonance, taps);
        // Nominal 6581 capacitors normally need just one step at PAL or NTSC rates.
        if (substeps == 1)
            return stepModel<true, false, true>(input, summer, summerEnd, resonance, taps);
        return stepModel<true, false>(input, summer, summerEnd, resonance, taps);
    }
    return solveSeriesResistance ? stepModel<false, true>(input, summer, summerEnd, resonance, taps)
                                 : stepModel<false, false>(input, summer, summerEnd, resonance, taps);
}

template<bool OldChip, bool ImplicitESR, bool OneStep>
SpiceLite::Nodes SpiceLite::stepModel(double input, const uint16_t* summer, unsigned summerEnd,
                                     const uint16_t* resonance, unsigned taps)
{
    const double h = OneStep ? 1.0 : stepSize;
    const unsigned steps = OneStep ? 1 : substeps;
    for (unsigned i = 0; i < steps; ++i)
    {
        const Pair old = state.charge;
        const Pair first = integratorCurrent<OldChip, ImplicitESR>(old, state.slope, input,
                                                                  summer, summerEnd, resonance);
        const Pair mid{old.bp + (h * 0.5) * first.bp, old.lp + (h * 0.5) * first.lp};
        const Pair second = integratorCurrent<OldChip, ImplicitESR>(mid, first, input,
                                                                   summer, summerEnd, resonance);
        const Pair change{second.bp - first.bp, second.lp - first.lp};
        Pair slope = second;
        Pair endSlope{second.bp + change.bp, second.lp + change.lp};

        // The Euler and midpoint predictions differ by h*change. Spend a third
        // evaluation on a third-order Runge-Kutta step when the difference
        // exceeds one tenth of a normalized voltage count on either capacitor.
        if (std::abs(h * change.bp) > 0.10 || std::abs(h * change.lp) > 0.10)
        {
            const Pair high{old.bp + (h * 0.75) * second.bp, old.lp + (h * 0.75) * second.lp};
            const Pair estimate{second.bp + 0.5 * change.bp, second.lp + 0.5 * change.lp};
            const Pair third = integratorCurrent<OldChip, ImplicitESR>(high, estimate, input,
                                                                      summer, summerEnd, resonance);
            slope = {(2.0 / 9.0) * first.bp + (1.0 / 3.0) * second.bp + (4.0 / 9.0) * third.bp,
                     (2.0 / 9.0) * first.lp + (1.0 / 3.0) * second.lp + (4.0 / 9.0) * third.lp};
            endSlope = {2.0 * third.bp - second.bp, 2.0 * third.lp - second.lp};
        }
        const Pair next{clampValue(old.bp + h * slope.bp, -65535.0, 65535.0),
                        clampValue(old.lp + h * slope.lp, -65535.0, 65535.0)};
        state.charge = next;
        state.dielectric.bp += devices.relaxation[0] * ((old.bp + next.bp) * 0.5 - state.dielectric.bp);
        state.dielectric.lp += devices.relaxation[1] * ((old.lp + next.lp) * 0.5 - state.dielectric.lp);
        state.slope = endSlope;
    }
    if (ImplicitESR)
        state.slope = solveCurrents<OldChip>(state.charge, state.slope, input, summer, summerEnd, resonance);
    if (taps & 4)
        return voltages(state.charge, state.slope, input, summer, summerEnd, resonance).output;
    return {0.0, (taps & 2) ? tapVoltage<0>(state.charge.bp, state.slope.bp) : 0.0,
                 (taps & 1) ? tapVoltage<1>(state.charge.lp, state.slope.lp) : 0.0};
}

} // namespace reSIDfp
