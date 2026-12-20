#include <stdint.h>

#include "resid-fp/sid.h"
#include <86box/snd_resid.h>

#define RESID_FREQ 48000

using reSIDfp::SID;

struct psid_t {
    SID              sid;
    reSIDfp::CapsType caps = reSIDfp::CAPS470;
    bool             is6581 = true;
};

void *
sid_init(int type, double curve)
{
    auto *psid = new psid_t;
    auto &sid  = psid->sid;

    const bool newer = sid_is_8580(type);
    psid->is6581 = !newer;
    sid.setChipModel(newer ? reSIDfp::CSG8580 : reSIDfp::MOS6581);
    // reSIDfp has no R4 AR measurement. Keep the original average 6581
    // profile (sample 0486S) for that package and old configurations.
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
    // Curve is per chip. reSIDfp's 6581 range setter changes global tables.
    if (newer)
        sid.setFilter8580Curve(curve);
    else
        sid.setFilter6581Curve(curve);
    sid.setSamplingParameters(14318180.0 / 16.0, reSIDfp::RESAMPLE, RESID_FREQ);
    sid.input(0);
    return psid;
}

void
sid_set_6581_options(void *priv, int capacitance_pf, int strong_ps)
{
    auto *psid = static_cast<psid_t *>(priv);
    if (!psid->is6581)
        return;

    psid->caps = capacitance_pf == 330 ? reSIDfp::CAPS330 :
                 capacitance_pf == 2200 ? reSIDfp::CAPS2200 : reSIDfp::CAPS470;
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
    if (len <= 0)
        return;
    auto *psid = static_cast<psid_t *>(priv);
    // reSIDfp shares the 6581 coefficient table. Select this card's
    // capacitors before each block on the emulation thread.
    if (psid->is6581)
        psid->sid.set6581caps(psid->caps);
    psid->sid.clock(buf, len);
}
