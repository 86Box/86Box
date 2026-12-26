#include <stdint.h>

#include "resid-fp/sid.h"
#include <86box/snd_resid.h>

using reSIDfp::SID;

void *
sid_init(uint8_t type, double range, int capacitance_pf)
{
    auto *sid = new SID;

    sid->setChipModel(type == 1 ? reSIDfp::CSG8580 : reSIDfp::MOS6581);
    sid->setFilter6581Range(range);
    const double pf = capacitance_pf;
    sid->setAnalogCapacitors({ pf, pf });
    sid->setSamplingParameters(14318180.0 / 16.0, reSIDfp::RESAMPLE, 48000);
    // The Entertainer shares the SSI-2001 output approximation pending
    // documentation of its analog stage. Its SID filter caps are separate.
    sid->setOutputBoard(reSIDfp::OutputBoard::SSI2001);
    sid->setAnalogMode(reSIDfp::AnalogMode::SpiceLite);
    sid->input(0);

    return sid;
}

void
sid_close(void *priv)
{
    delete static_cast<SID *>(priv);
}

void
sid_reset(void *priv)
{
    auto *sid = static_cast<SID *>(priv);

    sid->reset();
    for (uint8_t c = 0; c < 32; c++)
        sid->write(c, 0);
}

uint8_t
sid_read(uint16_t addr, void *priv)
{
    return static_cast<SID *>(priv)->read(addr & 0x1f);
}

void
sid_write(uint16_t addr, uint8_t val, void *priv)
{
    static_cast<SID *>(priv)->write(addr & 0x1f, val);
}

void
sid_fillbuf(int16_t *buf, int len, void *priv)
{
    if (len > 0)
        static_cast<SID *>(priv)->clock(buf, len);
}
