/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ymfm YM2164 (OPP) bridge for the IBM Music Feature Card.
 */
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

#include "resid-fp/resample/SincResampler.h"
#include "resid-fp/resample/TwoPassSincResampler.h"
#include "resid-fp/resample/ZeroOrderResampler.h"
/* siddefs-fp.h and 86box.h each define these. */
#undef LIKELY
#undef UNLIKELY
#include "ymfm/ymfm.h"
#include "ymfm/ymfm_opm.h"

extern "C" {
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include "snd_imfc_opp.h"
}

namespace {

class opp_resampler {
public:
    void
    configure(uint32_t chip_rate, uint32_t host_rate)
    {
        if ((chip_rate == m_chip_rate) && (host_rate == m_host_rate))
            return;
        m_chip_rate = chip_rate;
        m_host_rate = host_rate;
        chip_rate   = std::max(chip_rate, host_rate);
        for (auto &ch : m_ch) {
            try {
                if (chip_rate < host_rate * 2u)
                    ch.reset(new reSIDfp::SincResampler(chip_rate, host_rate, 20000.0));
                else
                    ch.reset(reSIDfp::TwoPassSincResampler::create(chip_rate, host_rate));
            } catch (const std::invalid_argument &) {
                ch.reset(new reSIDfp::ZeroOrderResampler(chip_rate, host_rate));
            }
        }
    }

    void
    clear()
    {
        for (auto &ch : m_ch)
            if (ch)
                ch->reset();
    }

    bool
    input(const int32_t *in)
    {
        const bool ready = m_ch[0]->input(in[0]);
        m_ch[1]->input(in[1]);
        return ready;
    }

    int32_t output(int ch) const { return m_ch[ch]->output(); }

private:
    uint32_t                            m_chip_rate = 0;
    uint32_t                            m_host_rate = 0;
    std::unique_ptr<reSIDfp::Resampler> m_ch[2];
};

class imfc_opp_chip final : public ymfm::ymfm_interface {
public:
    imfc_opp_chip(uint32_t clock, void (*irq_cb)(void *, int), void *priv)
        : m_chip(*this)
        , m_clock(clock)
        , m_clock_us(1000000.0 / (double) clock)
        , m_irq_cb(irq_cb)
        , m_priv(priv)
    {
        update_resampler();
        ensure_buffer(SOUNDBUFLEN);
        timer_add(&m_timers[0], imfc_opp_chip::timer_callback<0>, this, 0);
        timer_add(&m_timers[1], imfc_opp_chip::timer_callback<1>, this, 0);
        timer_add(&m_busy_timer, imfc_opp_chip::busy_timer_expired, this, 0);
        reset();
    }

    ~imfc_opp_chip() override
    {
        for (auto &timer : m_timers)
            timer_disable(&timer);
        timer_disable(&m_busy_timer);
        if (m_irq_asserted && m_irq_cb) {
            m_irq_asserted = false;
            m_irq_cb(m_priv, 0);
        }
    }

    void
    reset()
    {
        m_busy = false;
        for (auto &timer : m_timers)
            timer_disable(&timer);
        timer_disable(&m_busy_timer);
        m_buffer_pos = 0;
        m_resampler.clear();
        std::memset(m_samples, 0, sizeof(m_samples));
        std::fill(m_buffer.begin(), m_buffer.end(), 0);
        update_resampler();
        m_chip.reset();
        if (m_irq_asserted && m_irq_cb) {
            m_irq_asserted = false;
            m_irq_cb(m_priv, 0);
        }
    }

    uint8_t
    read(uint32_t addr)
    {
        update_to(now());
        return m_chip.read(addr);
    }

    void
    write(uint32_t addr, uint8_t data)
    {
        update_to(now());
        m_chip.write(addr, data);
    }

    void
    generate(int32_t *buf, uint32_t frames)
    {
        update_resampler();
        ensure_buffer(frames);
        update_to(frames);
        for (uint32_t i = 0; i < frames; i++) {
            buf[i * 2] += m_buffer[i * 2];
            buf[i * 2 + 1] += m_buffer[i * 2 + 1];
        }
        m_buffer_pos = 0;
        std::fill(m_buffer.begin(), m_buffer.end(), 0);
    }

    void
    set_clock_ptr(const int *clock_ptr)
    {
        m_clock_ptr = clock_ptr;
    }

    /* ymfm_interface ------------------------------------------------- */

    void
    ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks) override
    {
        const bool phase_corrected = (tnum & 0x8000u) != 0;
        tnum &= 0x7fffu;
        if (tnum >= 2)
            return;

        if ((duration_in_clocks < 0) && !phase_corrected) {
            timer_stop(&m_timers[tnum]);
        } else if (duration_in_clocks <= 0) {
            if (m_engine)
                m_engine->engine_timer_expired(tnum);
        } else {
            timer_on_auto(&m_timers[tnum], m_clock_us * (double) duration_in_clocks);
        }
    }

    void
    ymfm_update_irq(bool asserted) override
    {
        if (m_irq_asserted != asserted) {
            m_irq_asserted = asserted;
            if (m_irq_cb)
                m_irq_cb(m_priv, asserted ? 1 : 0);
        }
    }

    void
    ymfm_set_busy_end(uint32_t clocks) override
    {
        m_busy = (clocks != 0);
        if (m_busy)
            timer_on_auto(&m_busy_timer, m_clock_us * (double) clocks);
        else
            timer_disable(&m_busy_timer);
    }

    bool
    ymfm_is_busy() override
    {
        return m_busy;
    }

private:
    uint32_t
    now() const
    {
        return m_clock_ptr ? (uint32_t) sound_source_clock_read(m_clock_ptr) : 0u;
    }

    void
    ensure_buffer(uint32_t frames)
    {
        const size_t needed = (size_t) frames * 2u;
        if (m_buffer.size() < needed)
            m_buffer.resize(needed, 0);
    }

    void
    update_resampler()
    {
        const uint32_t output_rate = (sound_sample_rate > 0)
            ? (uint32_t) sound_sample_rate
            : SOUND_FREQ;
        m_resampler.configure(m_chip.sample_rate(m_clock), output_rate);
    }

    void
    update_to(uint32_t position)
    {
        ensure_buffer(position);
        if (position < m_buffer_pos) {
            m_buffer_pos = 0;
            std::fill(m_buffer.begin(), m_buffer.end(), 0);
        }
        if (position > m_buffer_pos) {
            generate_samples(&m_buffer[m_buffer_pos * 2u], position - m_buffer_pos);
            m_buffer_pos = position;
        }
    }

    void
    generate_samples(int32_t *buf, uint32_t frames)
    {
        ymfm::ym2164::output_data out;
        for (uint32_t i = 0; i < frames; i++) {
            do {
                m_chip.generate(&out);
                m_samples[0] = out.data[0];
                m_samples[1] = out.data[1];
            } while (!m_resampler.input(m_samples));
            buf[i * 2]     = m_resampler.output(0);
            buf[i * 2 + 1] = m_resampler.output(1);
        }
    }

    template <uint32_t Timer>
    static void
    timer_callback(void *priv)
    {
        imfc_opp_chip *self = (imfc_opp_chip *) priv;
        self->update_to(self->now());
        if (self->m_engine)
            self->m_engine->engine_timer_expired(Timer);
    }

    static void
    busy_timer_expired(void *priv)
    {
        imfc_opp_chip *self = (imfc_opp_chip *) priv;
        self->m_busy        = false;
    }

    ymfm::ym2164         m_chip;
    uint32_t             m_clock;
    double               m_clock_us;
    bool                 m_busy         = false;
    opp_resampler        m_resampler;
    int32_t              m_samples[2]   = { 0, 0 };
    std::vector<int32_t> m_buffer;
    uint32_t             m_buffer_pos   = 0;
    const int           *m_clock_ptr    = nullptr;
    void               (*m_irq_cb)(void *, int) = nullptr;
    void                *m_priv         = nullptr;
    bool                 m_irq_asserted = false;
    pc_timer_t           m_timers[2]    = {};
    pc_timer_t           m_busy_timer   = {};
};

} /* namespace */

struct imfc_opp_t {
    imfc_opp_chip *chip;
};

extern "C" {

imfc_opp_t *
imfc_opp_create(uint32_t clock, void (*irq_cb)(void *priv, int level), void *priv)
{
    imfc_opp_t *handle = (imfc_opp_t *) std::calloc(1, sizeof(imfc_opp_t));
    if (!handle)
        return nullptr;

    handle->chip = new imfc_opp_chip(clock, irq_cb, priv);
    if (!handle->chip) {
        std::free(handle);
        return nullptr;
    }
    return handle;
}

void
imfc_opp_destroy(imfc_opp_t *opp)
{
    if (!opp)
        return;
    delete opp->chip;
    std::free(opp);
}

void
imfc_opp_reset(imfc_opp_t *opp)
{
    if (opp && opp->chip)
        opp->chip->reset();
}

uint8_t
imfc_opp_read(imfc_opp_t *opp, uint32_t addr)
{
    if (!opp || !opp->chip)
        return 0xffu;
    return opp->chip->read(addr);
}

void
imfc_opp_write(imfc_opp_t *opp, uint32_t addr, uint8_t data)
{
    if (opp && opp->chip)
        opp->chip->write(addr, data);
}

void
imfc_opp_generate(imfc_opp_t *opp, int32_t *buf, uint32_t frames)
{
    if (opp && opp->chip)
        opp->chip->generate(buf, frames);
}

void
imfc_opp_set_clock(imfc_opp_t *opp, const int *clock_ptr)
{
    if (opp && opp->chip)
        opp->chip->set_clock_ptr(clock_ptr);
}

} /* extern "C" */
