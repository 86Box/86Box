/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Philips SAA7110/SAA7110A One-Chip Front-End video decoder.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <86box/i2c.h>
#include <86box/plat_unused.h>
#include <86box/vid_saa7110.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

void
saa7110_reset(saa7110_t *dev)
{
    memset(dev->regs, 0, sizeof(dev->regs));
    dev->regs[SAA7110_MODE] = 0x7d;
    dev->subaddr            = 0;
    dev->snow_rng           = 0;
    dev->snow_bar_y         = 0;
    dev->address_pending    = true;
    dev->signal             = false;
    dev->snow               = false;
}

void
saa7110_init(saa7110_t *dev)
{
    saa7110_reset(dev);
}

static uint8_t
saa7110_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    saa7110_t *dev = priv;

    dev->address_pending = !read;
    return 1;
}

static uint8_t
saa7110_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    saa7110_t *dev = priv;

    if (dev->address_pending) {
        dev->subaddr         = data;
        dev->address_pending = false;
    } else if (dev->subaddr < sizeof(dev->regs)) {
        const unsigned reg = dev->subaddr++;
        if (reg < 0x1a || reg >= 0x20)
            dev->regs[reg] = data;
    }
    return 1;
}

bool
saa7110_locked(const saa7110_t *dev)
{
    return dev->signal && !(dev->regs[SAA7110_IO] & SAA7110_HPLL);
}

bool
saa7110_rf_selected(const saa7110_t *dev)
{
    return !(dev->regs[SAA7110_ADC] & SAA7110_ADC_BYPS) &&
           !(dev->regs[SAA7110_IO] & SAA7110_IO_GPSW);
}

static bool
saa7110_is_ntsc(video_input_standard_t standard)
{
    return standard == VIDEO_INPUT_NTSC_M || standard == VIDEO_INPUT_NTSC_M_JP ||
           standard == VIDEO_INPUT_NTSC_KR;
}

static uint8_t
saa7110_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    const saa7110_t *dev  = priv;
    const uint8_t    mode = dev->regs[SAA7110_MODE];

    /* Reads return the byte selected by SSTB, irrespective of subaddress. */
    if (!(mode & SAA7110_SSTB))
        return 0x01; /* SAA7110A V1 */

    uint8_t status = mode & 0x80; /* STTC: TV/VCR time constant */
    if (!saa7110_locked(dev))
        return status | 0x40; /* HLCK: unlocked */
    if (!video_input_standard_is_50hz((video_input_standard_t) video_input_standard))
        status |= 0x20; /* FIDT: 60 Hz */
    if (!saa7110_is_ntsc((video_input_standard_t) video_input_standard))
        status |= 0x02; /* ALTD: alternating chroma */
    return status | 0x01; /* CODE: color detected */
}

void
saa7110_i2c_attach(void *i2c_bus, uint8_t addr7, saa7110_t *dev)
{
    i2c_sethandler(i2c_bus, addr7, 1, saa7110_start, saa7110_read, saa7110_write, NULL, dev);
}

void
saa7110_i2c_detach(void *i2c_bus, uint8_t addr7, saa7110_t *dev)
{
    i2c_removehandler(i2c_bus, addr7, 1, saa7110_start, saa7110_read, saa7110_write, NULL, dev);
}

static uint8_t
saa7110_clip(int sample)
{
    return (sample < 0) ? 0 : (sample > 255) ? 255 : (uint8_t) sample;
}

bool
saa7110_field(saa7110_t *dev, bool signal, bool is_50hz, int *width)
{
    const uint8_t field       = dev->regs[SAA7110_FIELD];
    const uint8_t io          = dev->regs[SAA7110_IO];
    const bool    output_50hz = (field & SAA7110_AUFD) ? is_50hz : !(field & SAA7110_FSEL);

    dev->signal = signal;
    dev->snow   = false;
    if (width)
        *width = 0;
    if (!saa7110_locked(dev) || !(io & SAA7110_OEHV) || is_50hz != output_50hz)
        return false;
    if (width && (io & SAA7110_OEYC))
        *width = is_50hz ? 768 : 640;
    return true;
}

bool
saa7110_snow_field(saa7110_t *dev, bool is_50hz, int *width)
{
    const uint8_t field       = dev->regs[SAA7110_FIELD];
    const uint8_t io          = dev->regs[SAA7110_IO];
    const bool    output_50hz = (field & SAA7110_AUFD) ? is_50hz : !(field & SAA7110_FSEL);
    const unsigned field_h    = (is_50hz ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT) / 2u;

    dev->signal = false;
    dev->snow   = false;
    if (width)
        *width = 0;
    if (!(io & SAA7110_OEHV) || is_50hz != output_50hz)
        return false;
    dev->snow       = true;
    dev->snow_bar_y = (uint16_t) ((dev->snow_bar_y + 4u) % field_h);
    (void) video_input_snow_rng(&dev->snow_rng);
    if (width && (io & SAA7110_OEYC))
        *width = is_50hz ? 768 : 640;
    return true;
}

void
saa7110_render_line(const saa7110_t *dev, const video_input_field_t *input,
                    int line, unsigned width, bool yfirst, uint8_t *buf)
{
    const video_input_standard_t std        = dev->snow ? (video_input_standard_t) video_input_standard
                                                        : input->frame.standard;
    const bool                   secam      = std >= VIDEO_INPUT_SECAM_B;
    const bool                   secam_mode = !!(dev->regs[SAA7110_MODE] & SAA7110_SECS);
    const bool                   color      = secam == secam_mode || (dev->regs[SAA7110_CHROMA] & SAA7110_COLO);
    const int                    contrast   = (int8_t) dev->regs[SAA7110_CONTRAST];
    const int                    brightness = dev->regs[SAA7110_BRIGHT] - 0x8b;
    const double                 saturation = color ? (int8_t) dev->regs[SAA7110_SAT] / 64.0 : 0.0;
    const double                 hue        = saa7110_is_ntsc(std)
                                                  ? (int8_t) dev->regs[SAA7110_HUE] * (M_PI / 128.0)
                                                  : 0.0;
    const double                 chroma_cos = saturation * cos(hue);
    const double                 chroma_sin = saturation * sin(hue);
    bool                         picture    = false;

    if (dev->snow) {
        const unsigned field_h = (video_input_standard_is_50hz(std) ? VIDEO_INPUT_PAL_HEIGHT
                                                                    : VIDEO_INPUT_NTSC_HEIGHT) /
                                 2u;
        uint32_t rng = dev->snow_rng ^ ((uint32_t) line * 0x9e3779b9u);
        video_input_fill_snow_line(&rng, buf, width, (unsigned) line, field_h, dev->snow_bar_y, 9u, true);
        picture = true;
    } else
        picture = video_input_field_yuyv_line(input, line, buf, width);

    for (unsigned x = 0; x < width * 2; x += 4) {
        uint8_t y0 = 16, y1 = 16, cb = 128, cr = 128;
        if (picture) {
            const int u = buf[x + 1] - 128;
            const int v = buf[x + 3] - 128;
            /* The host already supplies CCIR levels. Normalize to the
               reference gain and offset in the Philips startup table. */
            y0 = saa7110_clip((buf[x] - 16) * contrast / 0x46 + 16 + brightness);
            y1 = saa7110_clip((buf[x + 2] - 16) * contrast / 0x46 + 16 + brightness);
            cb = saa7110_clip((int) lround(u * chroma_cos - v * chroma_sin) + 128);
            cr = saa7110_clip((int) lround(u * chroma_sin + v * chroma_cos) + 128);
        }
        buf[x + !yfirst]     = y0;
        buf[x + yfirst]      = cb;
        buf[x + 2 + !yfirst] = y1;
        buf[x + 2 + yfirst]  = cr;
    }
}
