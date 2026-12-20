#include <stdint.h>

#include "resid-fp/sid.h"
#include <86box/snd_resid.h>

#define RESID_FREQ 48000

using reSIDfp::SID;

struct psid_t {
    SID  sid;
    bool is6581;
};

void *
sid_init(int type, double curve)
{
    auto *psid = new psid_t;
    auto &sid  = psid->sid;

    const bool newer = sid_is_8580(type);
    psid->is6581 = !newer;
    sid.setChipModel(newer ? reSIDfp::CSG8580 : reSIDfp::MOS6581);
    // Combined-waveform samples and analog filter measurements are independent.
    switch (type) {
        case SID_6581_R2_4383:
        case SID_8580_R5_4887:
            sid.setCombinedWaveforms(reSIDfp::WEAK);
            break;
        case SID_6581_R2_0384:
        case SID_8580_R5_1489:
            sid.setCombinedWaveforms(reSIDfp::STRONG);
            break;
        default:
            sid.setCombinedWaveforms(reSIDfp::AVERAGE);
            break;
    }
    if (newer)
        sid.setFilter8580Curve(curve);
    else
        sid.setFilter6581Curve(curve);
    sid.setSamplingParameters(14318180.0 / 16.0, reSIDfp::RESAMPLE, RESID_FREQ);
    // Original SSI-2001 capacitors and the datasheet value for a virtual 8580.
    const double pf = newer ? 6800.0 : 1000.0;
    sid.setAnalogCapacitors({ pf, pf });
    // Measured profiles bypass the curve control. Honor explicit curve adjustments.
    if (curve == 0.5) {
        if (type == SID_6581_R4_AR)
            sid.setFilterProfile(reSIDfp::MOS6581, reSIDfp::FilterProfile::R4AR_3789);
        else if (type == SID_8580_R5_1489)
            sid.setFilterProfile(reSIDfp::CSG8580, reSIDfp::FilterProfile::R5_1489);
    }
    // The Entertainer shares the SSI-2001 output approximation pending
    // documentation of its analog stage. Its SID filter caps are separate.
    sid.setOutputBoard(reSIDfp::OutputBoard::SSI2001);
    sid.setAnalogMode(reSIDfp::AnalogMode::SpiceLite);
    sid.input(0);
    return psid;
}

void
sid_set_6581_options(void *priv, int capacitance_pf, int strong_ps)
{
    auto *psid = static_cast<psid_t *>(priv);
    if (!psid->is6581)
        return;

    switch (capacitance_pf) {
        case 330:
            psid->sid.set6581caps(reSIDfp::CAPS330);
            break;
        case 2200:
            psid->sid.set6581caps(reSIDfp::CAPS2200);
            break;
        default:
            psid->sid.set6581caps(reSIDfp::CAPS470);
            if (capacitance_pf == 470)
                psid->sid.setAnalogCapacitors({ 470.0, 470.0 });
            else
                psid->sid.setAnalogCapacitors({ 1000.0, 1000.0 });
            break;
    }
    psid->sid.enableStrongPS(strong_ps != 0);
}

void
sid_close(void *priv)
{
    delete static_cast<psid_t *>(priv);
}

void
sid_reset(void *priv)
{
    auto *psid = static_cast<psid_t *>(priv);
    psid->sid.reset();
    for (uint8_t c = 0; c < 32; c++)
        psid->sid.write(c, 0);
}

uint8_t
sid_read(uint16_t addr, void *priv)
{
    return static_cast<psid_t *>(priv)->sid.read(addr & 0x1f);
}

void
sid_write(uint16_t addr, uint8_t val, void *priv)
{
    static_cast<psid_t *>(priv)->sid.write(addr & 0x1f, val);
}

void
sid_fillbuf(int16_t *buf, int len, void *priv)
{
    if (len > 0)
        static_cast<psid_t *>(priv)->sid.clock(buf, len);
}
