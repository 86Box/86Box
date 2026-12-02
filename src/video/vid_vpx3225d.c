/* SPDX-License-Identifier: GPL-2.0-or-later
 * Micronas VPX 3225D I2C bus, field status, and decoded output.
 * Pure C11 with no 86Box dependencies so standalone tests can link it directly.
 */
#include "86box/vid_vpx3225d.h"

#include <string.h>

/* FP 30h scales Cb/Cr around 128 (vpxapi32 writes saturation << 4, so its
   default 128 gives 800h). The reset value is the unity level. */
#define VPX_SATURATION_UNITY 2070u

/* Micronas 6251-432-2PD, sections 2.14, 2.15 and 6. The external
 * decoder's input is already digitized by the host media backend. */
enum {
    VPX_FP_STATUS      = 0x35,
    VPX_FP_READ        = 0x36,
    VPX_FP_WRITE       = 0x37,
    VPX_FP_DATA        = 0x38,
    VPX_LLC            = 0xaa,
    VPX_HSYNC_COUNT    = 0xb5,
    VPX_OENA           = 0xf2,
    VPX_ASR            = 0x13,
    VPX_SATURATION     = 0x30,
    VPX_VCOUNT         = 0x15,
    VPX_STANDARD       = 0x20,
    VPX_INPUT          = 0x21,
    VPX_LINES          = 0xcb,
    VPX_VBI_CONTROL    = 0x138,
    VPX_WINDOW_1       = 0x120,
    VPX_WINDOW_2       = 0x12a,
    VPX_VBI_EVEN_BEGIN = 0x134,
    VPX_VBI_ODD_BEGIN  = 0x136,
    VPX_CONTROL        = 0x140,
    VPX_INFO           = 0x141,
    VPX_FORMAT         = 0x150,
    VPX_REF            = 0x153,
    VPX_MUX            = 0x154,
    VPX_DECIMATION     = 0x157,
    VPX_FP_ADDRESS_MASK = 0x1ff,
    VPX_FP_VALUE_MASK  = 0xfff,
    VPX_FP_LATCH       = 0xc60,
    VPX_READY          = 0x800,
    VPX_FRAME_INTERVAL = 3000
};

static void
vpx_latch_window(vpx3225d_window_t *window, const uint16_t *fp)
{
    window->first_line      = fp[0] & 0x1ffu;
    window->lines_in        = fp[1] & 0x1ffu;
    window->lines_out       = fp[2] & 0x1ffu;
    window->left            = fp[3] & 0x7ffu;
    window->width           = fp[4] & 0x7feu;
    window->scaled_width    = fp[5] & 0x7feu;
    window->disabled_fields = (uint8_t) (fp[1] >> 10u);
    window->decimate        = (fp[1] & 0x200u) != 0u;
    window->swap_chroma     = (fp[6] & 0x100u) != 0u;
    /* Brightness is two's complement (vpxapi32 writes level - 80h). */
    window->brightness      = (int16_t) (int8_t) (fp[7] & 0xffu);
    window->contrast        = fp[8] & 0x7ffu;
    window->source_width    = 0u;
    if (window->scaled_width < 32u || window->scaled_width > VPX3225D_MAX_WIDTH ||
        window->left >= window->scaled_width) {
        window->width = 0;
    } else if (window->width > window->scaled_width - window->left) {
        window->width = (uint16_t) ((window->scaled_width - window->left) & ~1u);
    }
}

void
vpx3225d_reset(vpx3225d_t *vpx)
{
    memset(vpx, 0, sizeof(*vpx));
    vpx->fp[0x12]                     = 0x200u; /* Flywheel interlace disabled at reset. */
    vpx->fp[VPX_INPUT]                = 0x224u | VPX_READY;
    vpx->fp[VPX_STANDARD]             = VPX_READY;
    vpx->fp[VPX_SATURATION]           = VPX_SATURATION_UNITY;
    vpx->fp[0x39]                     = 25u;
    vpx->fp[0x3a]                     = 5u;
    vpx->fp[0xf8]                     = 4096u - 720u;
    vpx->fp[VPX_CONTROL]              = VPX_FP_LATCH;
    vpx->fp[VPX_WINDOW_1]             = 12u;
    vpx->fp[VPX_WINDOW_1 + 4]         = vpx->fp[VPX_WINDOW_1 + 5] = 704u;
    vpx->fp[VPX_WINDOW_2]             = 17u;
    vpx->fp[VPX_WINDOW_2 + 1]         = 500u;
    vpx->fp[VPX_WINDOW_2 + 2]         = 240u;
    vpx->fp[VPX_WINDOW_2 + 4]         = vpx->fp[VPX_WINDOW_2 + 5] = 640u;
    /* Reset brightness is zero offset. */
    vpx->fp[VPX_WINDOW_1 + 7]         = vpx->fp[VPX_WINDOW_2 + 7] = 0u;
    vpx->fp[VPX_WINDOW_1 + 8]         = vpx->fp[VPX_WINDOW_2 + 8] = 32u;
    vpx->fp[VPX_VBI_EVEN_BEGIN]       = 272u;
    vpx->fp[VPX_VBI_EVEN_BEGIN + 1]   = 283u;
    vpx->fp[VPX_VBI_ODD_BEGIN]        = 10u;
    vpx->fp[VPX_VBI_ODD_BEGIN + 1]    = 21u;
    vpx->fp[VPX_FORMAT]               = 0x10u;
    vpx->fp[0x151]                    = 40u;
    vpx->fp[0x152]                    = 720u;
    vpx->fp[0x171]                    = 6u;
    vpx->fp[0x172]                    = 15u;
    vpx->fp[VPX_DECIMATION]           = vpx->decimation_frames = VPX_FRAME_INTERVAL;
    vpx->standard_50hz                = true;
    vpx->output_frame                 = true;
}

static void
vpx_fp_write(vpx3225d_t *vpx, unsigned address, uint16_t word)
{
    if (address >= sizeof(vpx->fp) / sizeof(vpx->fp[0]))
        return;
    switch (address) {
        case VPX_ASR:
        case 0x31:
        case 0x74:
        case VPX_LINES:
        case 0xf0:
        case 0xf9:
        case 0x10f:
        case 0x11f:
        case VPX_INFO:
        case 0x170:
            return;
        case VPX_STANDARD:
        case VPX_INPUT:
            vpx->fp[VPX_STANDARD] &= (uint16_t) ~VPX_READY;
            word                  &= (uint16_t) ~VPX_READY;
            break;
        default:
            break;
    }
    vpx->fp[address] = word & VPX_FP_VALUE_MASK;
}

void
vpx3225d_start(vpx3225d_t *vpx, bool read)
{
    vpx->byte_index = 0;
    if (!read)
        vpx->addressed = false;
}

void
vpx3225d_stop(vpx3225d_t *vpx)
{
    vpx->addressed = false;
}

bool
vpx3225d_write(vpx3225d_t *vpx, uint8_t byte)
{
    if (!vpx->addressed) {
        vpx->subaddress = byte;
        vpx->addressed  = true;
        return true;
    }
    if (vpx->subaddress >= VPX_FP_READ && vpx->subaddress <= VPX_FP_DATA) {
        if (vpx->byte_index == 0u) {
            vpx->word = (uint16_t) byte << 8u;
        } else if (vpx->byte_index == 1u) {
            vpx->word |= byte;
            if (vpx->subaddress == VPX_FP_READ) {
                vpx->fp_read_addr = vpx->word & VPX_FP_ADDRESS_MASK;
            } else if (vpx->subaddress == VPX_FP_WRITE) {
                vpx->fp_write_addr = vpx->word & VPX_FP_ADDRESS_MASK;
            } else {
                const unsigned address = vpx->fp_write_addr;
                vpx_fp_write(vpx, address, vpx->word);
                vpx->fp_write_addr = (uint16_t) ((address + 1u) & VPX_FP_ADDRESS_MASK);
            }
        } else {
            return false;
        }
    } else {
        if (vpx->byte_index != 0u)
            return false;
        if (vpx->subaddress == VPX_LLC && (byte & 4u)) {
            vpx3225d_reset(vpx);
            return true;
        }
        if (vpx->subaddress >= 4u && vpx->subaddress != VPX_FP_STATUS &&
            (vpx->subaddress < 0xb3u || vpx->subaddress > 0xb7u))
            vpx->direct[vpx->subaddress] = byte;
    }
    ++vpx->byte_index;
    return true;
}

static uint16_t
vpx_fp_read(const vpx3225d_t *vpx, unsigned address)
{
    switch (address) {
        case VPX_ASR:
            return vpx->signal ? 0x083u : 0x104u;
        case 0x74: /* Nominal sync amplitude for a locked decoded source. */
            return vpx->signal ? 768u : 0u;
        case VPX_LINES:
            return vpx->pal ? 312u : 262u;
        case 0xf7:
            return vpx->signal && vpx->fp[address] == 100u ? 0xfffu : 0u;
        default:
            return address < sizeof(vpx->fp) / sizeof(vpx->fp[0]) ? vpx->fp[address] : 0u;
    }
}

uint8_t
vpx3225d_read(vpx3225d_t *vpx)
{
    if (!vpx->addressed)
        return 0xffu;
    if (vpx->subaddress == VPX_FP_DATA) {
        if (vpx->byte_index == 0u) {
            vpx->word = vpx_fp_read(vpx, vpx->fp_read_addr);
            ++vpx->byte_index;
            return (uint8_t) (vpx->word >> 8u);
        }
        if (vpx->byte_index == 1u) {
            vpx->fp_read_addr = (vpx->fp_read_addr + 1u) & VPX_FP_ADDRESS_MASK;
            ++vpx->byte_index;
            return (uint8_t) vpx->word;
        }
        return 0xffu;
    }
    if (vpx->byte_index != 0u)
        return 0xffu;
    ++vpx->byte_index;
    switch (vpx->subaddress) {
        case 0x00:
            return 0xecu;
        case 0x01:
            return 0x30u;
        case 0x02:
            return 0x72u;
        case 0x03:
            return (uint8_t) (vpx->odd != ((vpx->fp[VPX_REF] & 1u) != 0u));
        case VPX_FP_STATUS:
            return 0u; /* The emulated fast processor completes register accesses synchronously. */
        case VPX_HSYNC_COUNT:
            return vpx->signal ? (vpx->pal ? 156u : 131u) : 0u;
        default:
            return vpx->direct[vpx->subaddress];
    }
}

void
vpx3225d_field(vpx3225d_t *vpx, bool signal, bool pal, bool odd)
{
    vpx->signal = signal && (vpx->fp[VPX_INPUT] & 3u) != 3u && !(vpx->direct[VPX_LLC] & 3u);
    vpx->pal    = pal;
    vpx->odd    = odd;
    if (!(vpx->fp[VPX_STANDARD] & VPX_READY)) {
        const unsigned standard = vpx->fp[VPX_STANDARD] & 7u;
        vpx->standard_50hz      = standard == 0u || standard == 2u || standard == 5u;
        vpx->fp[VPX_STANDARD]  |= VPX_READY;
        vpx->fp[VPX_INPUT]     |= VPX_READY;
    }
    if (vpx->signal || vpx3225d_scanning(vpx))
        vpx->fp[VPX_VCOUNT] = (vpx->fp[VPX_VCOUNT] + 1u) & VPX_FP_VALUE_MASK;
    if (!odd) {
        if (vpx->fp[VPX_CONTROL] & 0x20u)
            vpx_latch_window(&vpx->window[0], &vpx->fp[VPX_WINDOW_1]);
        if (vpx->fp[VPX_CONTROL] & 0x40u)
            vpx_latch_window(&vpx->window[1], &vpx->fp[VPX_WINDOW_2]);
        if (vpx->fp[VPX_VBI_CONTROL] & 0x800u) {
            vpx->vbi_start[0]           = vpx->fp[VPX_VBI_EVEN_BEGIN] & 0x3ffu;
            vpx->vbi_end[0]             = vpx->fp[VPX_VBI_EVEN_BEGIN + 1] & 0x3ffu;
            vpx->vbi_start[1]           = vpx->fp[VPX_VBI_ODD_BEGIN] & 0x3ffu;
            vpx->vbi_end[1]             = vpx->fp[VPX_VBI_ODD_BEGIN + 1] & 0x3ffu;
            vpx->vbi_control            = (uint8_t) (vpx->fp[VPX_VBI_CONTROL] & 7u);
            vpx->fp[VPX_VBI_CONTROL]   &= (uint16_t) ~0x800u;
        }
        if (vpx->fp[VPX_CONTROL] & 0x800u)
            vpx->timing_mode = (uint8_t) (vpx->fp[VPX_CONTROL] & 3u);
        if (vpx->fp[VPX_CONTROL] & 0x400u) {
            const uint16_t requested = vpx->fp[VPX_DECIMATION];
            vpx->decimation_frames   = requested < VPX_FRAME_INTERVAL ? requested : VPX_FRAME_INTERVAL;
            vpx->decimation_phase    = VPX_FRAME_INTERVAL - vpx->decimation_frames;
        }
        vpx->decimation_phase += vpx->decimation_frames;
        vpx->output_frame      = vpx->decimation_phase >= VPX_FRAME_INTERVAL;
        if (vpx->output_frame)
            vpx->decimation_phase -= VPX_FRAME_INTERVAL;
        vpx->fp[VPX_INFO]     = vpx->fp[VPX_CONTROL] & 4u;
        vpx->fp[VPX_CONTROL] &= (uint16_t) ~VPX_FP_LATCH;
    }
}

bool
vpx3225d_output(const vpx3225d_t *vpx)
{
    return (vpx->direct[VPX_OENA] & 9u) == 9u && !(vpx->direct[VPX_LLC] & 3u) &&
           (vpx->fp[VPX_MUX] & 0x200u) && (vpx->fp[VPX_FORMAT] & 3u) != 3u;
}

bool
vpx3225d_scanning(const vpx3225d_t *vpx)
{
    return vpx->timing_mode == 2u;
}

bool
vpx3225d_50hz(const vpx3225d_t *vpx)
{
    return vpx3225d_scanning(vpx) ? vpx->standard_50hz : vpx->pal;
}

bool
vpx3225d_window_active(const vpx3225d_t *vpx, unsigned index, bool odd)
{
    const vpx3225d_window_t *window = &vpx->window[index];
    return window->width != 0u && !(window->disabled_fields & (odd ? 1u : 2u)) &&
           (!window->decimate || vpx->output_frame);
}

unsigned
vpx3225d_vbi_lines(const vpx3225d_t *vpx, bool odd,
                   unsigned active_start, bool *blanked)
{
    if (!(vpx->vbi_control & 1u))
        return 0;
    /* VBI line numbers are relative to the whole frame. Window positions
     * are relative to the current field. Only pre-picture lines are used. */
    const unsigned origin = odd ? 0u : vpx->pal ? 313u : 263u;
    const unsigned first  = vpx->vbi_start[odd] > origin ? vpx->vbi_start[odd] : origin + 1u;
    const unsigned limit  = origin + active_start;
    const unsigned last   = vpx->vbi_end[odd] < limit ? vpx->vbi_end[odd] : limit - 1u;
    *blanked              = (vpx->vbi_control & 4u) != 0u;
    return last >= first ? last - first + 1u : 0u;
}

static uint32_t
vpx_phase(unsigned center, unsigned source_samples, unsigned scaled_width)
{
    const uint32_t position = (uint32_t) ((uint64_t) center * source_samples * 128u / scaled_width);
    const uint32_t end      = (source_samples - 1u) * 256u;
    if (position < 128u)
        return 0u;
    const uint32_t phase = position - 128u;
    return phase > end ? end : phase;
}

static void
vpx_prepare_row(vpx3225d_window_t *window, unsigned src_width)
{
    for (unsigned x = 0; x < window->width; ++x) {
        const unsigned center = 2u * (window->left + x) + 1u;
        window->luma_phase[x] = vpx_phase(center, src_width, window->scaled_width);
    }
    for (unsigned x = 0; x < window->width / 2u; ++x) {
        const unsigned center   = 2u * (window->left + x * 2u + 1u);
        window->chroma_phase[x] = vpx_phase(center, src_width / 2u, window->scaled_width);
    }
    window->source_width = src_width;
}

static unsigned
vpx_interpolate(const uint8_t *src, unsigned stride, uint32_t phase)
{
    const uint8_t *first = src + (phase >> 8u) * stride;
    const unsigned frac  = phase & 255u;
    if (!frac)
        return *first;
    return (*first * (256u - frac) + first[stride] * frac + 128u) >> 8u;
}

static uint8_t
vpx_limit(int value, int reserved)
{
    if (value < reserved)
        return (uint8_t) reserved;
    if (value > 255 - reserved)
        return (uint8_t) (255 - reserved);
    return (uint8_t) value;
}

static int
vpx_saturate(unsigned c, unsigned saturation)
{
    if (saturation == VPX_SATURATION_UNITY)
        return (int) c;
    const int delta = ((int) c - 128) * (int) saturation;
    return 128 + (delta >= 0 ? (delta + (int) VPX_SATURATION_UNITY / 2) : (delta - (int) VPX_SATURATION_UNITY / 2)) /
                     (int) VPX_SATURATION_UNITY;
}

static int
vpx_luma(unsigned y, unsigned gain, int pedestal, unsigned noise, unsigned *carry)
{
    /* Work around the selected black pedestal in the already decoded input.
     * Adding 32 keeps the sub-sample arithmetic unsigned even below black. */
    const unsigned fixed = (unsigned) (((int) y - pedestal) * (int) gain + (pedestal + 32) * 32);
    if (noise < 2u)
        return (int) ((fixed + (noise == 0u ? 16u : 0u)) >> 5u) - 32;
    const unsigned bits  = noise - 1u;
    const unsigned accum = (fixed >> (5u - bits)) + *carry;
    *carry               = accum & ((1u << bits) - 1u);
    return (int) (accum >> bits) - 32;
}

void
vpx3225d_row(vpx3225d_t *vpx, unsigned index,
             const uint8_t *src, unsigned src_width, uint8_t *dst)
{
    vpx3225d_window_t *window          = &vpx->window[index];
    const uint16_t     format          = vpx->fp[VPX_FORMAT];
    const unsigned     shuffle         = (format & 4u) ? 1u : 0u;
    const int          reserved_chroma = (format & 3u) == 2u ? 2 : (format & 3u) == 1u ? 1 : 0;
    const int          reserved_luma   = (format & 0x100u) ? 0 : reserved_chroma;
    const unsigned     gain            = (window->contrast & 0x400u) ? 32u : window->contrast & 0x3fu;
    const int          brightness      = (window->contrast & 0x200u) ? 0 : window->brightness;
    const int          pedestal        = (window->contrast & 0x100u) ? 16 : 32;
    const unsigned     noise           = (window->contrast >> 6u) & 3u;
    const unsigned     saturation      = vpx->fp[VPX_SATURATION] & 0xfffu;

    if (!window->width || src_width < 2u)
        return;
    if (src_width == window->scaled_width && !(window->left & 1u) && !shuffle &&
        !window->swap_chroma && gain == 32u && brightness == 0 && !reserved_chroma &&
        saturation == VPX_SATURATION_UNITY) {
        memcpy(dst, src + 2u * window->left, 2u * window->width);
        return;
    }
    /* The host supplies active UYVY samples. Approximate the resizer with two
     * taps at the sample centers, keeping chroma on its half-rate grid. */
    if (window->source_width != src_width)
        vpx_prepare_row(window, src_width);
    const uint8_t *cb    = src + (window->swap_chroma ? 2u : 0u);
    const uint8_t *cr    = src + (window->swap_chroma ? 0u : 2u);
    unsigned       carry = 0;
    for (unsigned x = 0; x < window->width; x += 2u) {
        const uint32_t chroma             = window->chroma_phase[x / 2u];
        const unsigned y0                 = vpx_interpolate(src + 1u, 2u, window->luma_phase[x]);
        const unsigned y1                 = vpx_interpolate(src + 1u, 2u, window->luma_phase[x + 1u]);
        dst[2u * x + shuffle]             = vpx_limit(vpx_saturate(vpx_interpolate(cb, 4u, chroma), saturation), reserved_chroma);
        dst[2u * x + (shuffle ^ 1u)]      = vpx_limit(vpx_luma(y0, gain, pedestal, noise, &carry) + brightness, reserved_luma);
        dst[2u * x + 2u + shuffle]        = vpx_limit(vpx_saturate(vpx_interpolate(cr, 4u, chroma), saturation), reserved_chroma);
        dst[2u * x + 2u + (shuffle ^ 1u)] = vpx_limit(vpx_luma(y1, gain, pedestal, noise, &carry) + brightness, reserved_luma);
    }
}
