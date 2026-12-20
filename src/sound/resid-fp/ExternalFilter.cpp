/*
 * This file is part of libsidplayfp, a SID player engine.
 *
 * Copyright 2011-2020 Leandro Nini <drfiemost@users.sourceforge.net>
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

#define EXTERNALFILTER_CPP

#include "ExternalFilter.h"
#include <cmath>

namespace reSIDfp
{

/**
 * Get the 3 dB attenuation point.
 *
 * @param res the resistance value in Ohms
 * @param cap the capacitance value in Farads
 */
constexpr inline double getRC(double res, double cap)
{
    return res * cap;
}

ExternalFilter::ExternalFilter()
{
    reset();
    recalcParams();
}

void ExternalFilter::setClockFrequency(double frequency)
{
    m_frequency = frequency;
    recalcParams();
}

void ExternalFilter::setExtResistance(double res)
{
    // TODO should be logarithmic
    m_ext_res = 1e3 + ((1. - res) * 9e3);
    recalcParams();
}

void ExternalFilter::setOutputBoard(OutputBoard board, ChipModel model)
{
    outputBoard = board;
    chipModel = model;
    recalcParams();
}

void ExternalFilter::recalcParams()
{
    const double dt = 1. / m_frequency;

    // Low-pass:  R = 10kOhm, C = 1000pF; w0l = dt/(dt+RC) = 1e-6/(1e-6+1e4*1e-9) = 0.091
    // Cutoff 1/(2*PI*RC) = 1/(2*PI*1e4*1e-9) = 15915.5 Hz
    w0lp_1_s7 = static_cast<int32_t>((dt / (dt + getRC(10e3, 1000e-12))) * (1 << 7) + 0.5);

    // High-pass: R = 1-10kOhm, C = 10uF;  w0h = dt/(dt+RC)
    // Cutoff 1/(2*PI*RC) ∈ [1.59155,15.9155] Hz
    w0hp_1_s17 = static_cast<int32_t>((dt / (dt + getRC(m_ext_res, 10e-6))) * (1 << 17) + 0.5);

    const auto board = outputBoard == OutputBoard::Auto ?
        (chipModel == MOS6581 ? OutputBoard::C64 : OutputBoard::C64C) : outputBoard;
    if (board == OutputBoard::SSI2001)
    {
        // Renovation SSI-2001, SID population (B. Freisen, 2020):
        // https://github.com/roybaer/renovation_ssi_2001/tree/master/renovation_ssi_2001
        // Input is the voltage at pin 27, already biased by R12 (1k).
        // R11 feeds Q2, a PN2222A emitter follower with R13 to ground.
        // Linearize about the nominal operating point. Beta and Vbe are
        // estimates, as is half-supply bias for the optional 9V SID.
        constexpr double base = 10e3, emitter = 1e3, coupling = 10e-6;
        constexpr double beta = 100.0, vbe = 0.65, thermal = 0.02585;
        const double bias = chipModel == MOS6581 ? 6.0 : 4.5;
        const double reflected = base / (beta + 1.0);
        const double current = (bias - vbe) / (emitter + reflected);
        const double series = reflected + thermal / current;
        const double gain = emitter / (emitter + series);
        const double rout = series * gain; // series in parallel with R13

        // C7 is unpopulated. Only C6 between the follower and RCA load
        // stores charge. Reuse the DC state and its startup bias priming.
        lowAlpha = 1.0;
        cascade = 0.0;
        dcAlpha = -std::expm1(-dt / getRC(rout + m_ext_res, coupling));
        outputGain = gain * m_ext_res / (rout + m_ext_res);
        return;
    }

    const bool direct = board == OutputBoard::Direct;
    // The C64C bootstrap increases the buffer input impedance. These are
    // small-signal equivalent impedances around its normal bias.
    const double inputResistance = board == OutputBoard::C64C ? 820e3 : 330e3;
    const double inputGain = direct ? 1.0 : inputResistance / (10e3 + inputResistance);
    const double sourceResistance = direct ? 270.0 : 85.0;
    outputGain = inputGain * m_ext_res / (sourceResistance + m_ext_res);
    // Direct pickup models short cable capacitance and its own coupling cap.
    const double low = direct ? 1.0 / getRC(sourceResistance, 150e-12) :
                               1.0 / getRC(10e3 * inputGain, 1000e-12);
    const double dc = 1.0 / getRC(sourceResistance + m_ext_res, direct ? 1e-6 : 10e-6);
    // Exact two-pole RC response for a held input over one SID cycle.
    lowAlpha = -std::expm1(-low * dt);
    dcAlpha = -std::expm1(-dc * dt);
    cascade = dc * (lowAlpha - dcAlpha) / (low - dc);
}

void ExternalFilter::reset()
{
    // State of filter.
    Vlp = 0; //1 << (15 + 11);
    Vhp = 0;
    prime = true;
    spiceLP = spiceDC = 0.0;
}

void ExternalFilter::switchAnalog(bool spice)
{
    if (spice)
    {
        spiceLP = Vlp / 2048.0;
        spiceDC = Vhp / 2048.0;
    }
    else
    {
        Vlp = static_cast<int32_t>(spiceLP * 2048.0);
        Vhp = static_cast<int32_t>(spiceDC * 2048.0);
    }
}

} // namespace reSIDfp
