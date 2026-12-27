/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ymfm YM2203/YM2608 bridge for the PC-98 sound boards.
 *
 *          snd_opl_ymfm.cpp already wraps ymfm for the OPL family, but its
 *          YMFMChip template is built around chips with no ADPCM and a
 *          single output pair, and it routes everything through the OPL
 *          music buffer.  The OPN parts need ADPCM-A ROM reads, ADPCM-B RAM
 *          reads and writes, and their own mixing, so they get a small
 *          bridge of their own here rather than more special cases there.
 */
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <type_traits>

#include "resid-fp/resample/TwoPassSincResampler.h"
#include "resid-fp/resample/ZeroOrderResampler.h"
/* siddefs-fp.h and 86box.h each define these. */
#undef LIKELY
#undef UNLIKELY
#include "ymfm/ymfm.h"
#include "ymfm/ymfm_opn.h"

extern "C" {
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include <86box/snd_pc98_opn.h>
#include <86box/plat_unused.h>
}

namespace {

/*
 * Chip rate to host rate, through reSID-fp's sinc resampler: ymfm generates the
 * OPN chips at up to a quarter of their clock, about 1 MHz like a SID, and
 * whatever is above half the host rate has to be filtered out first or it folds
 * into the audible range. It only goes down in rate, which holds for every chip
 * here at the 48 kHz sound.c mixes at.
 */
class opn_resampler {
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
                /* Near the host rate (YM3438) the first of two passes would be
                 * 1:1, and its unity coefficient overflows to -1. */
                if (chip_rate < host_rate * 2u)
                    ch.reset(new reSIDfp::SincResampler(chip_rate, host_rate, 20000.0));
                else
                    ch.reset(reSIDfp::TwoPassSincResampler::create(chip_rate, host_rate));
            } catch (const std::invalid_argument &) {
                /* A ratio its sample history cannot hold. */
                ch.reset(new reSIDfp::ZeroOrderResampler(chip_rate, host_rate));
            }
        }
    }

    void
    clear()
    {
        for (auto &ch : m_ch)
            ch->reset();
    }

    /* Takes one sample at the chip rate; true when a host sample is ready. */
    bool
    input(const int32_t *in)
    {
        const bool ready = m_ch[0]->input(in[0]);
        m_ch[1]->input(in[1]); /* Same rates, so ready at the same time. */
        return ready;
    }

    int32_t output(int ch) const { return m_ch[ch]->output(); }

private:
    uint32_t                            m_chip_rate = 0;
    uint32_t                            m_host_rate = 0;
    std::unique_ptr<reSIDfp::Resampler> m_ch[2];
};

class pc98_opn_base {
public:
    virtual ~pc98_opn_base() = default;

    virtual void    reset()                                 = 0;
    virtual uint8_t read(uint32_t addr)                     = 0;
    virtual void    write(uint32_t addr, uint8_t data)      = 0;
    virtual void    generate(int32_t *buf, uint32_t frames) = 0;
    virtual void    set_clock_ptr(const int *clock)         = 0;

    virtual void set_adpcm_rom(const uint8_t *rom, uint32_t len) = 0;
    virtual void set_board_irq(int irq)                          = 0;
    virtual void set_extended(bool enabled)                      = 0;
    virtual void set_output_enabled(bool enabled)                = 0;
    virtual void set_output_gain(int32_t gain)                   = 0;
    virtual void set_ssg_gain(int32_t gain)                      = 0;
    virtual void set_ssg_levels(const int16_t *levels)           = 0;
    virtual bool set_adpcm_ram(bool enabled)                     = 0;

    uint8_t port_a = 0xffu;
    uint8_t port_b = 0x00u;
};

template <typename ChipType>
class pc98_opn_chip final : public pc98_opn_base, public ymfm::ymfm_interface {
public:
    pc98_opn_chip(uint32_t clock, void (*irq)(void *, int), void *priv)
        : m_chip(*this)
        , m_clock(clock)
        , m_irq(irq)
        , m_priv(priv)
    {
        m_clock_us = 1000000.0 / (double) m_clock;
        update_resampler();
        std::memset(m_samples, 0, sizeof(m_samples));
        std::memset(m_buffer, 0, sizeof(m_buffer));

        timer_add(&m_timers[0], pc98_opn_chip::timer_callback<0>, this, 0);
        timer_add(&m_timers[1], pc98_opn_chip::timer_callback<1>, this, 0);
        if constexpr (std::is_same_v<ChipType, ymfm::ym2608>) {
            timer_add(&m_timers[2], pc98_opn_chip::timer_callback<2>, this, 0);
        } else if constexpr (std::is_same_v<ChipType, ymfm::ymf297>) {
            timer_add(&m_timers[2], pc98_opn_chip::timer_callback<2>, this, 0);
            timer_add(&m_timers[3], pc98_opn_chip::timer_callback<3>, this, 0);
        }
        timer_add(&m_busy_timer, pc98_opn_chip::busy_timer_expired, this, 0);
    }

    /*
     * The two timer objects live inside this allocation and are linked into
     * 86Box's global timer list by timer_add().  Freeing the chip without
     * unhooking them leaves that list holding pointers into freed memory,
     * and the emulator dies on the next tick.  This is the same
     * use-after-free PC98_MERGE_NOTES.txt records for the video device's
     * frame timer; it bites here whenever a sound card is replaced, which
     * includes every settings change.
     */
    ~pc98_opn_chip() override
    {
        for (auto &timer : m_timers)
            timer_disable(&timer);
        timer_disable(&m_busy_timer);
        if (m_irq_asserted && m_irq) {
            m_irq_asserted = false;
            m_irq(m_priv, 0);
        }
        std::free(m_ram);
    }

    void
    reset() override
    {
        m_busy = false;
        for (auto &timer : m_timers)
            timer_disable(&timer);
        timer_disable(&m_busy_timer);
        m_buffer_pos = 0;
        m_resampler.clear();
        std::memset(m_samples, 0, sizeof(m_samples));
        std::memset(m_buffer, 0, sizeof(m_buffer));
        update_resampler();
        m_extended       = false;
        m_output_enabled = true;
        m_address_port   = 0;
        m_address_data   = 0;
        m_irq_enable     = 0x1f;
        m_adpcm_control  = 0;
        m_chip.reset();
        if constexpr (ChipType::OUTPUTS == 2) {
            /* ymfm's YM2612/YM3438 reset only resets the FM engine. The
             * discrete DAC enable/data latches also reset on the board. */
            m_chip.write(0u, 0x2bu);
            m_chip.write(1u, 0u);
            m_chip.write(0u, 0x2au);
            m_chip.write(1u, 0x80u);
            m_busy = false;
            timer_disable(&m_busy_timer);
        }
        m_chip.write(0u, 0u);
        port_a = 0xffu;
        port_b = 0x00u;
    }

    uint8_t
    read(uint32_t addr) override
    {
        update_to(now());
        uint8_t data = m_chip.read(addr);
        if constexpr (std::is_same_v<ChipType, ymfm::ymf297>) {
            /* PNP118 reads this after activating PnP to learn the physical
             * FM-jumper IRQ, then programs the CS4232 side to match it. */
            if (addr == 1u && m_address_port == 0u && m_address_data == 0x0eu)
                data = (uint8_t) ((data & 0x3fu) | (m_board_irq << 6));
        }
        return data;
    }

    void
    write(uint32_t addr, uint8_t data) override
    {
        update_to(now());
        if ((addr == 0u) || (addr == 2u)) {
            m_address_port = addr;
            m_address_data = data;
        } else if constexpr (ChipType::OUTPUTS == 3) {
            if ((addr == 1u) && (m_address_port == 0u) && (m_address_data == 0x29u)) {
                m_irq_enable = data;
                data         = (data & 0x7fu) | (m_extended ? 0x80u : 0u);
            }
        }
        if constexpr (std::is_same_v<ChipType, ymfm::ym2608>) {
            if ((addr == 3u) && (m_address_port == 2u) && (m_address_data == 0x01u))
                m_adpcm_control = data;
        }
        m_chip.write(addr, data);
    }

    void
    set_board_irq(int irq) override
    {
        switch (irq) {
            case 3:  m_board_irq = 0u; break;
            case 13: m_board_irq = 1u; break;
            case 10: m_board_irq = 2u; break;
            default: m_board_irq = 3u; break; /* IRQ12 / power-up jumper */
        }
    }

    void
    set_extended(bool enabled) override
    {
        if constexpr (ChipType::OUTPUTS == 3) {
            update_to(now());
            m_extended = enabled;
            /* Board mode selects three or six FM channels. Preserve the
             * guest's IRQ mask and the chip's current address latch. */
            m_chip.write(0u, 0x29u);
            m_chip.write(1u, (m_irq_enable & 0x7fu) | (enabled ? 0x80u : 0u));
            m_chip.write(m_address_port, m_address_data);
        }
    }

    void
    set_output_enabled(bool enabled) override
    {
        update_to(now());
        m_output_enabled = enabled;
    }

    void
    set_output_gain(int32_t gain) override
    {
        if (gain == m_output_gain)
            return;
        update_to(now());
        m_output_gain = gain;
    }

    void
    set_ssg_gain(int32_t gain) override
    {
        if (gain == m_ssg_gain)
            return;
        update_to(now());
        m_ssg_gain = gain;
    }

    void
    set_ssg_levels(const int16_t *levels) override
    {
        if constexpr (std::is_same_v<ChipType, ymfm::ym2608>) {
            update_to(now());
            m_chip.ssg_amplitudes(levels);
        }
    }

    bool
    set_adpcm_ram(bool enabled) override
    {
        update_to(now());
        if (enabled && !m_ram)
            m_ram = (uint8_t *) std::calloc(1, PC98_OPNA_RAM_SIZE);
        else if (!enabled) {
            std::free(m_ram);
            m_ram = nullptr;
        }
        return !enabled || m_ram != nullptr;
    }

    void
    set_adpcm_rom(const uint8_t *rom, uint32_t len) override
    {
        m_adpcm_rom     = rom;
        m_adpcm_rom_len = len;
    }

    /*
     * Resample the chip's native rate up to SOUND_FREQ and accumulate.  The
     * caller's buffer already holds whatever other devices have mixed in,
     * so this adds rather than assigns.
     */
    void
    generate(int32_t *buf, uint32_t frames) override
    {
        update_resampler();
        /*
         * sound_poll() calls handlers at the end of the output buffer.  YM
         * writes have already advanced the chip to sound_pos_global, so
         * finish the tail, mix the buffered samples, and begin the next
         * output buffer at position zero.
         */
        update_to(frames);
        const uint32_t mix_frames = (frames < SOUNDBUFLEN) ? frames : SOUNDBUFLEN;
        for (uint32_t i = 0; i < mix_frames; i++) {
            buf[i * 2] += m_buffer[i * 2];
            buf[i * 2 + 1] += m_buffer[i * 2 + 1];
        }

        m_buffer_pos = 0;
        std::memset(m_buffer, 0, sizeof(m_buffer));
    }

    void
    set_clock_ptr(const int *clock) override
    {
        m_clock_ptr = clock;
    }

    uint32_t
    now() const
    {
        return (uint32_t) SOUND_CLOCK(m_clock_ptr, sound_pos_global);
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
        if (position > SOUNDBUFLEN)
            position = SOUNDBUFLEN;

        /* A sound buffer is retired by generate() before the global cursor
         * wraps, so a backwards cursor here can only be a reset/reconfigure. */
        if (position < m_buffer_pos) {
            m_buffer_pos = 0;
            std::memset(m_buffer, 0, sizeof(m_buffer));
        }

        if (position > m_buffer_pos) {
            generate_samples(&m_buffer[m_buffer_pos * 2], position - m_buffer_pos);
            m_buffer_pos = position;
        }
    }

    void
    generate_samples(int32_t *buf, uint32_t frames)
    {
        for (uint32_t i = 0; i < frames; i++) {
            do
                step();
            while (!m_resampler.input(m_samples));
            const int32_t l = m_resampler.output(0);
            const int32_t r = m_resampler.output(1);

            buf[i * 2]     = m_output_enabled ? (int32_t) (((int64_t) l * m_output_gain) / PC98_OPN_GAIN_UNITY) : 0;
            buf[i * 2 + 1] = m_output_enabled ? (int32_t) (((int64_t) r * m_output_gain) / PC98_OPN_GAIN_UNITY) : 0;
        }
    }

    /* ymfm_interface ------------------------------------------------- */

    void
    ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks) override
    {
        /* ymfm sets bit 15 when its first timer interval includes a phase
         * subtraction. Keep the timer number separate from that flag; a
         * corrected interval that is already due must expire into the FM
         * engine instead of being treated as a timer-cancel request. */
        const bool phase_corrected = (tnum & 0x8000u) != 0;
        tnum &= 0x7fffu;
        if (tnum >= TIMER_COUNT)
            return;

        if ((duration_in_clocks < 0) && !phase_corrected) {
            timer_stop(&m_timers[tnum]);
        } else if (duration_in_clocks <= 0) {
            expire_timer(tnum);
        } else {
            timer_on_auto(&m_timers[tnum], m_clock_us * (double) duration_in_clocks);
        }
    }

    void
    ymfm_update_irq(bool asserted) override
    {
        m_irq_asserted = asserted;
        if (m_irq)
            m_irq(m_priv, asserted ? 1 : 0);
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

    uint8_t
    ymfm_external_read(ymfm::access_class type, uint32_t address) override
    {
        switch (type) {
            case ymfm::ACCESS_IO:
                if (address == 0u)
                    return port_a;
                if (address == 1u)
                    return port_b;
                return 0xffu;

            case ymfm::ACCESS_ADPCM_A:
                /* The rhythm samples.  Silence, not garbage, when the ROM
                 * was not supplied. */
                if (m_adpcm_rom && address < m_adpcm_rom_len)
                    return m_adpcm_rom[address];
                return 0u;

            case ymfm::ACCESS_ADPCM_B:
                if (m_ram)
                    return m_ram[address & (PC98_OPNA_RAM_SIZE - 1u)];
                /*
                 * With no RAM, 8-bit DRAM mode (control 2 bits 1:0 = 10b)
                 * reads back the address: the data pins keep the column
                 * (address >> 9) the chip has just driven on them. Bit 0 has
                 * a pin of its own, DT0, which floats high. A real -86's
                 * playback matches this. Its CPU reads also turn some 0s
                 * into 1s, which is not modelled.
                 */
                if ((m_adpcm_control & 0x03u) == 0x02u)
                    return (uint8_t) (((address >> 9) & 0xfeu) | 0x01u);
                return 0xffu;

            default:
                return 0u;
        }
    }

    void
    ymfm_external_write(ymfm::access_class type, uint32_t address,
                        uint8_t data) override
    {
        if (type == ymfm::ACCESS_IO) {
            if (address == 0u)
                port_a = data;
            else if (address == 1u)
                port_b = data;
            return;
        }

        /* Only the ADPCM-B RAM is writable; the rhythm ROM is not. */
        if ((type == ymfm::ACCESS_ADPCM_B) && m_ram)
            m_ram[address & (PC98_OPNA_RAM_SIZE - 1u)] = data;
    }

private:
    void
    step()
    {
        typename ChipType::output_data out;
        m_chip.generate(&out);

        /*
         * if constexpr, not if: the two branches index different numbers of
         * outputs, so the YM2608 instantiation would not compile against
         * data[3] even though it never reaches it.
         */
        if constexpr (ChipType::OUTPUTS == 4) {
            /*
             * YM2203: data[0] is the mono FM output and data[1..3] are the
             * three SSG channels.  The board sums them into one mono line,
             * so both sides get the same value.
             */
            const int32_t ssg = out.data[1] + out.data[2] + out.data[3];
            const int32_t mix = out.data[0] + (ssg >> 3);
            m_samples[0] = m_samples[1] = mix;
        } else if constexpr (ChipType::OUTPUTS == 3) {
            /*
             * YM2608: data[0]/data[1] are FM left/right and data[2] is the
             * mono SSG, which feeds both sides. The board's analog summing
             * sets the SSG's level against the rest: by default an eighth,
             * scaled by the board's SSG gain.
             */
            const int32_t ssg = (int32_t) (((int64_t) out.data[2] * m_ssg_gain) / (8 * PC98_OPN_GAIN_UNITY));
            m_samples[0]      = out.data[0] + ssg;
            m_samples[1]      = out.data[1] + ssg;
        } else {
            /* YM3438: stereo FM/DAC, with no SSG output. */
            m_samples[0] = out.data[0];
            m_samples[1] = out.data[1];
        }
    }

    void
    expire_timer(uint32_t tnum)
    {
        if constexpr (std::is_same_v<ChipType, ymfm::ymf297> || std::is_same_v<ChipType, ymfm::ym2608>)
            m_chip.timer_expired(tnum);
        else
            m_engine->engine_timer_expired(tnum);
    }

    template <uint32_t Timer>
    static void
    timer_callback(void *priv)
    {
        pc98_opn_chip *self = (pc98_opn_chip *) priv;
        self->update_to(self->now());
        self->expire_timer(Timer);
    }

    static void
    busy_timer_expired(void *priv)
    {
        pc98_opn_chip *self = (pc98_opn_chip *) priv;
        self->m_busy        = false;
    }

    ChipType m_chip;
    uint32_t m_clock;
    double   m_clock_us      = 0.0;
    bool     m_busy          = false;
    opn_resampler m_resampler;
    int32_t  m_samples[2]    = { 0, 0 };
    int32_t  m_buffer[SOUNDBUFLEN * 2] { };
    uint32_t m_buffer_pos = 0;
    const int *m_clock_ptr = nullptr;

    void (*m_irq)(void *, int) = nullptr;
    void *m_priv               = nullptr;
    bool  m_irq_asserted       = false;

    const uint8_t *m_adpcm_rom      = nullptr;
    uint32_t       m_adpcm_rom_len  = 0u;
    uint8_t       *m_ram            = nullptr;
    bool           m_extended       = false;
    bool           m_output_enabled = true;
    int32_t        m_output_gain    = PC98_OPN_GAIN_UNITY;
    int32_t        m_ssg_gain       = PC98_OPN_GAIN_UNITY;
    uint32_t       m_address_port   = 0u;
    uint8_t        m_address_data   = 0u;
    uint8_t        m_irq_enable     = 0x1fu;
    uint8_t        m_adpcm_control  = 0u;
    uint8_t        m_board_irq      = 3u;

    static constexpr uint32_t TIMER_COUNT =
        std::is_same_v<ChipType, ymfm::ymf297> ? 4 :
        (std::is_same_v<ChipType, ymfm::ym2608> ? 3 : 2);
    pc_timer_t m_timers[TIMER_COUNT] { };
    pc_timer_t m_busy_timer { };
};

} /* namespace */

struct pc98_opn_t {
    pc98_opn_base *chip;
};

extern "C" {

pc98_opn_t *
pc98_opn_create(pc98_opn_type_t type, uint32_t            clock,
                void (*irq)(void *priv, int level), void *priv)
{
    pc98_opn_t *handle = (pc98_opn_t *) std::calloc(1, sizeof(pc98_opn_t));

    if (!handle)
        return nullptr;

    if (type == PC98_OPN_YM2608)
        handle->chip = new pc98_opn_chip<ymfm::ym2608>(clock, irq, priv);
    else if (type == PC98_OPN_YMF288)
        handle->chip = new pc98_opn_chip<ymfm::ymf288>(clock, irq, priv);
    else if (type == PC98_OPN_YM3438)
        handle->chip = new pc98_opn_chip<ymfm::ym3438>(clock, irq, priv);
    else if (type == PC98_OPN_YMF297)
        handle->chip = new pc98_opn_chip<ymfm::ymf297>(clock, irq, priv);
    else
        handle->chip = new pc98_opn_chip<ymfm::ym2203>(clock, irq, priv);

    if (!handle->chip) {
        std::free(handle);
        return nullptr;
    }

    handle->chip->reset();
    return handle;
}

void
pc98_opn_destroy(pc98_opn_t *chip)
{
    if (!chip)
        return;
    delete chip->chip;
    std::free(chip);
}

void
pc98_opn_reset(pc98_opn_t *chip)
{
    if (chip && chip->chip)
        chip->chip->reset();
}

uint8_t
pc98_opn_read(pc98_opn_t *chip, uint32_t addr)
{
    if (!chip || !chip->chip)
        return 0xffu;
    return chip->chip->read(addr);
}

void
pc98_opn_write(pc98_opn_t *chip, uint32_t addr, uint8_t data)
{
    if (chip && chip->chip)
        chip->chip->write(addr, data);
}

void
pc98_opn_set_adpcm_rom(pc98_opn_t *chip, const uint8_t *rom, uint32_t len)
{
    if (chip && chip->chip)
        chip->chip->set_adpcm_rom(rom, len);
}

void
pc98_opn_generate(pc98_opn_t *chip, int32_t *buf, uint32_t frames)
{
    if (chip && chip->chip)
        chip->chip->generate(buf, frames);
}

void
pc98_opn_set_extended(pc98_opn_t *chip, int enabled)
{
    if (chip && chip->chip)
        chip->chip->set_extended(enabled != 0);
}

void
pc98_opn_set_output_enabled(pc98_opn_t *chip, int enabled)
{
    if (chip && chip->chip)
        chip->chip->set_output_enabled(enabled != 0);
}

void
pc98_opn_set_output_gain(pc98_opn_t *chip, int32_t gain)
{
    if (chip && chip->chip)
        chip->chip->set_output_gain(gain);
}

void
pc98_opn_set_ssg_gain(pc98_opn_t *chip, int32_t gain)
{
    if (chip && chip->chip)
        chip->chip->set_ssg_gain(gain);
}

void
pc98_opn_set_ssg_levels(pc98_opn_t *chip, const int16_t *levels)
{
    if (chip && chip->chip)
        chip->chip->set_ssg_levels(levels);
}

int
pc98_opn_set_adpcm_ram(pc98_opn_t *chip, int enabled)
{
    return chip && chip->chip && chip->chip->set_adpcm_ram(enabled != 0);
}

void
pc98_opn_set_clock(pc98_opn_t *chip, const int *clock)
{
    if (chip && chip->chip)
        chip->chip->set_clock_ptr(clock);
}

void
pc98_opn_set_board_irq(pc98_opn_t *chip, int irq)
{
    if (chip && chip->chip)
        chip->chip->set_board_irq(irq);
}

void
pc98_opn_set_port_a(pc98_opn_t *chip, uint8_t value)
{
    if (chip && chip->chip)
        chip->chip->port_a = value;
}

uint8_t
pc98_opn_get_port_b(const pc98_opn_t *chip)
{
    if (!chip || !chip->chip)
        return 0u;
    return chip->chip->port_b;
}

} /* extern "C" */
