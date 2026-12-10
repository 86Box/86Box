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
    VPX_FRAME_INTERVAL = 3000,

    /* VPX 3220A / CL-PX4072 register map */
    VPX3220_FP_READ    = 0x26,
    VPX3220_FP_WRITE   = 0x27,
    VPX3220_FP_DATA    = 0x28,
    VPX3220_FP_STATUS  = 0x29,
    VPX3220_AFEND      = 0x33,
    VPX3220_CBM_BRI    = 0xe6,
    VPX3220_CBM_CON    = 0xe7,
    VPX3220_FORMAT     = 0xe8,
    VPX3220_OFIFO      = 0xf0,
    VPX3220_OMUX       = 0xf1,
    VPX3220_OENA       = 0xf2,

    VPX3220_VERSION    = 0x50,
    VPX3220_WINDOW_1   = 0x88,
    VPX3220_WINDOW_2   = 0x8e,
    VPX3220_ACCREF     = 0xa0,
    VPX3220_LINES      = 0xeb,
    VPX3220_ASR        = 0xed,
    /* Not in the data sheet: PX4072.DRV's video-present test (the TVTap
       autoscan) writes 1F0h to FP E0h and 3Eh, then wants FP 3Bh and EDh
       to read 1 ten times each, and FP EBh to hold the line count. */
    VPX3220_SYNC_FLAG  = 0x3b,
    VPX3220_SYNC_SEL_1 = 0x3e,
    VPX3220_SYNC_SEL_2 = 0xe0,
    VPX3220_CMDWD      = 0xf0,
    VPX3220_SDT        = 0xf2,
    VPX3220_SDT_READ   = 0xf3
};

static void
vpx_clamp_window(vpx3225d_window_t *window)
{
    if (window->scaled_width < 32u || window->scaled_width > VPX3225D_MAX_WIDTH ||
        window->left >= window->scaled_width) {
        window->width = 0;
    } else if (window->width > window->scaled_width - window->left) {
        window->width = (uint16_t) ((window->scaled_width - window->left) & ~1u);
    }
}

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
    vpx_clamp_window(window);
}

static void
vpx3220_latch_window(vpx3225d_window_t *window, const uint16_t *fp)
{
    window->first_line      = fp[0] & 0x1ffu;
    window->lines_in        = fp[1] & 0x1ffu;
    window->lines_out       = fp[2] & 0x1ffu;
    window->left            = fp[3] & 0x7ffu;
    window->width           = fp[4] & 0x7feu;
    window->scaled_width    = fp[5] & 0x7feu;
    window->disabled_fields = (uint8_t) ((fp[1] >> 10u) & 3u);
    window->decimate        = (fp[1] & 0x200u) != 0u;
    window->swap_chroma     = false;
    window->brightness      = 0;
    window->contrast        = 32u;
    window->source_width    = 0u;
    vpx_clamp_window(window);
}

void
vpx3225d_reset_model(vpx3225d_t *vpx, vpx_model_t model)
{
    memset(vpx, 0, sizeof(*vpx));
    vpx->model = model;
    if (model == VPX_MODEL_3220A) {
        vpx->fp[VPX3220_VERSION]      = 0x400u;
        vpx->fp[VPX3220_ACCREF]       = 0x901u;
        vpx->fp[VPX3220_CMDWD]        = 0x60u;
        vpx->fp[VPX3220_SDT]          = 0x13u;
        vpx->fp[VPX3220_WINDOW_1 + 0] = 20u;
        vpx->fp[VPX3220_WINDOW_1 + 1] = 240u;
        vpx->fp[VPX3220_WINDOW_1 + 2] = 240u;
        vpx->fp[VPX3220_WINDOW_1 + 4] = 640u;
        vpx->fp[VPX3220_WINDOW_1 + 5] = 640u;
        vpx->fp[VPX3220_WINDOW_2 + 0] = 18u;
        vpx->fp[VPX3220_WINDOW_2 + 1] = 0xc01u;
        vpx->fp[VPX3220_WINDOW_2 + 2] = 1u;
        vpx->fp[VPX3220_WINDOW_2 + 4] = 320u;
        vpx->fp[VPX3220_WINDOW_2 + 5] = 320u;
        vpx->direct[VPX3220_AFEND]    = 0x8eu;
        vpx->direct[VPX3220_CBM_BRI]  = 0x00u;
        vpx->direct[VPX3220_CBM_CON]  = 0x20u;
        vpx->direct[VPX3220_FORMAT]   = 0xf8u;
        vpx->direct[VPX3220_OFIFO]    = 0x80u;
        vpx->direct[VPX3220_OMUX]     = 0x09u;
        vpx->direct[VPX3220_OENA]     = 0x49u;
        vpx->standard_50hz            = false;
        vpx->output_frame             = true;
        return;
    }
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

void
vpx3225d_reset(vpx3225d_t *vpx)
{
    vpx3225d_reset_model(vpx, VPX_MODEL_3225D);
}

static void
vpx_fp_write(vpx3225d_t *vpx, unsigned address, uint16_t word)
{
    if (address >= sizeof(vpx->fp) / sizeof(vpx->fp[0]))
        return;
    if (vpx->model == VPX_MODEL_3220A) {
        if (address == VPX3220_VERSION || address == VPX3220_LINES || address == VPX3220_ASR ||
            address == VPX3220_SDT_READ)
            return;
        vpx->fp[address] = word & VPX_FP_VALUE_MASK;
        return;
    }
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
    const bool    is_3220   = (vpx->model == VPX_MODEL_3220A);
    const uint8_t fp_read   = is_3220 ? VPX3220_FP_READ : VPX_FP_READ;
    const uint8_t fp_write  = is_3220 ? VPX3220_FP_WRITE : VPX_FP_WRITE;
    const uint8_t fp_data   = is_3220 ? VPX3220_FP_DATA : VPX_FP_DATA;
    const uint8_t fp_status = is_3220 ? VPX3220_FP_STATUS : VPX_FP_STATUS;

    if (vpx->subaddress >= fp_read && vpx->subaddress <= fp_data) {
        if (vpx->byte_index == 0u) {
            vpx->word = (uint16_t) byte << 8u;
        } else if (vpx->byte_index == 1u) {
            vpx->word |= byte;
            if (vpx->subaddress == fp_read) {
                vpx->fp_read_addr = vpx->word & VPX_FP_ADDRESS_MASK;
            } else if (vpx->subaddress == fp_write) {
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
            vpx3225d_reset_model(vpx, vpx->model);
            return true;
        }
        if (vpx->subaddress >= 4u && vpx->subaddress != fp_status &&
            (is_3220 || vpx->subaddress < 0xb3u || vpx->subaddress > 0xb7u))
            vpx->direct[vpx->subaddress] = byte;
    }
    ++vpx->byte_index;
    return true;
}

/* VPX 3220A data sheet 6251-368-2PD, TVstndRd. */
static unsigned
vpx3220_detected_standard(video_input_standard_t standard)
{
    switch (standard) {
        case VIDEO_INPUT_NTSC_M:
        case VIDEO_INPUT_NTSC_M_JP:
        case VIDEO_INPUT_NTSC_KR:
            return 1u;
        case VIDEO_INPUT_SECAM_B:
        case VIDEO_INPUT_SECAM_G:
        case VIDEO_INPUT_SECAM_H:
        case VIDEO_INPUT_SECAM_D:
        case VIDEO_INPUT_SECAM_K:
        case VIDEO_INPUT_SECAM_L:
        case VIDEO_INPUT_SECAM_LC:
            return 2u;
        case VIDEO_INPUT_PAL_M:
            return 4u;
        case VIDEO_INPUT_PAL_N:
        case VIDEO_INPUT_PAL_NC:
            return 5u;
        case VIDEO_INPUT_PAL_60:
            return 6u;
        default:
            return 0u;
    }
}

static uint16_t
vpx_fp_read(const vpx3225d_t *vpx, unsigned address)
{
    if (vpx->model == VPX_MODEL_3220A) {
        switch (address) {
            case VPX3220_VERSION:
                return 0x400u;
            case VPX3220_LINES:
                return vpx->signal ? (vpx->pal ? 312u : 262u) : 0u;
            case VPX3220_ASR:
                if (vpx->fp[VPX3220_SYNC_SEL_1] == 0x1f0u && vpx->fp[VPX3220_SYNC_SEL_2] == 0x1f0u)
                    return vpx->signal ? 1u : 0u;
                return vpx->signal ? 0x083u : 0x104u;
            case VPX3220_SYNC_FLAG:
                return vpx->signal ? 1u : 0u;
            case VPX3220_SDT_READ:
                if (!vpx->signal)
                    return 0x020u;
                return (vpx->pal ? 0x400u : 0u) | 0x3c0u |
                       (vpx3220_detected_standard(vpx->input_standard) << 2);
            default:
                return address < sizeof(vpx->fp) / sizeof(vpx->fp[0]) ? vpx->fp[address] : 0u;
        }
    }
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
    const bool    is_3220   = (vpx->model == VPX_MODEL_3220A);
    const uint8_t fp_data   = is_3220 ? VPX3220_FP_DATA : VPX_FP_DATA;
    const uint8_t fp_status = is_3220 ? VPX3220_FP_STATUS : VPX_FP_STATUS;

    if (vpx->subaddress == fp_data) {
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
    if (vpx->subaddress == 0x00u)
        return 0xecu;
    if (vpx->subaddress == 0x01u)
        return is_3220 ? 0x46u : 0x30u;
    if (vpx->subaddress == 0x02u)
        return is_3220 ? 0x80u : 0x72u;
    if (vpx->subaddress == fp_status)
        return 0u; /* The emulated fast processor completes register accesses synchronously. */
    if (!is_3220) {
        if (vpx->subaddress == 0x03u)
            return (uint8_t) (vpx->odd != ((vpx->fp[VPX_REF] & 1u) != 0u));
        if (vpx->subaddress == VPX_HSYNC_COUNT)
            return vpx->signal ? (vpx->pal ? 156u : 131u) : 0u;
    }
    return vpx->direct[vpx->subaddress];
}

void
vpx3225d_field(vpx3225d_t *vpx, bool signal, video_input_standard_t standard, bool odd)
{
    vpx->input_standard = standard;
    vpx->pal            = video_input_standard_is_50hz(standard);
    vpx->odd            = odd;

    if (vpx->model == VPX_MODEL_3220A) {
        vpx->signal = signal && (vpx->direct[VPX3220_AFEND] & 3u) != 3u && !(vpx->direct[VPX_LLC] & 3u);
        if (!odd) {
            if (vpx->fp[VPX3220_CMDWD] & 0x20u)
                vpx3220_latch_window(&vpx->window[0], &vpx->fp[VPX3220_WINDOW_1]);
            if (vpx->fp[VPX3220_CMDWD] & 0x40u)
                vpx3220_latch_window(&vpx->window[1], &vpx->fp[VPX3220_WINDOW_2]);
            vpx->fp[VPX3220_CMDWD] &= (uint16_t) ~0x60u;
            vpx->output_frame       = true;
        }
        return;
    }
    vpx->signal = signal && vpx3225d_luma_input(vpx) != 3u && !(vpx->direct[VPX_LLC] & 3u);
    if (!(vpx->fp[VPX_STANDARD] & VPX_READY)) {
        const unsigned selected = vpx->fp[VPX_STANDARD] & 7u;
        vpx->standard_50hz      = selected == 0u || selected == 2u || selected == 5u;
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

unsigned
vpx3225d_luma_input(const vpx3225d_t *vpx)
{
    /* The VPX 3220A selects its luma input in AFEND (I2C 33h) bits 1:0,
       with the 3225D's FP 21h coding: 0 = VIN3, 1 = VIN2, 2 = VIN1. */
    if (vpx->model == VPX_MODEL_3220A)
        return vpx->direct[VPX3220_AFEND] & 3u;
    return vpx->fp[VPX_INPUT] & 3u;
}

bool
vpx3225d_output(const vpx3225d_t *vpx)
{
    if (vpx->model == VPX_MODEL_3220A) {
        return (vpx->direct[VPX3220_OENA] & 9u) == 9u &&
               (vpx->direct[VPX3220_OMUX] & 1u) != 0u &&
               !(vpx->direct[VPX_LLC] & 3u);
    }
    return (vpx->direct[VPX_OENA] & 9u) == 9u && !(vpx->direct[VPX_LLC] & 3u) &&
           (vpx->fp[VPX_MUX] & 0x200u) && (vpx->fp[VPX_FORMAT] & 3u) != 3u;
}

bool
vpx3225d_scanning(const vpx3225d_t *vpx)
{
    return vpx->model == VPX_MODEL_3225D && vpx->timing_mode == 2u;
}

bool
vpx3225d_50hz(const vpx3225d_t *vpx)
{
    if (vpx->model == VPX_MODEL_3220A)
        return vpx->pal;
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
vpx_saturate(unsigned c, unsigned saturation, unsigned unity)
{
    if (saturation == unity || unity == 0u)
        return (int) c;
    const int delta = ((int) c - 128) * (int) saturation;
    return 128 + (delta >= 0 ? (delta + (int) unity / 2) : (delta - (int) unity / 2)) /
                     (int) unity;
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

static int
vpx3220_ntsc_luma(unsigned y, unsigned gain, int brightness)
{
    /* Real analog NTSC-M carries a 7.5 IRE setup pedestal that drivers such as
     * Cirrus PX4072.INI cancel with CBM_BRI = -33 (0xDF) and CBM_CON = 37 (0x25).
     * Map digital TV-range Y (16..235) onto the analog ADC range (42..235) before
     * applying VPX 3220A's linear contrast/brightness stage. */
    const int y_in = (y <= 16u)  ? 42
                   : (y >= 235u) ? 235
                                 : 42 + ((int) (y - 16u) * 193 + 109) / 219;
    return (y_in * (int) gain + 16) / 32 + brightness;
}

void
vpx3225d_row(vpx3225d_t *vpx, unsigned index,
             const uint8_t *src, unsigned src_width, uint8_t *dst)
{
    vpx3225d_window_t *window          = &vpx->window[index];
    const bool         is_3220         = (vpx->model == VPX_MODEL_3220A);
    const bool         source_setup    = vpx->input_standard == VIDEO_INPUT_NTSC_M ||
                                         vpx->input_standard == VIDEO_INPUT_NTSC_KR;
    const bool         ntsc_setup      = is_3220 && source_setup &&
                                         ((vpx->fp[VPX3220_SDT] & 0x0eu) == 0x02u);
    const uint16_t     format          = vpx->fp[VPX_FORMAT];
    const unsigned     shuffle         = is_3220 ? 0u : ((format & 4u) ? 1u : 0u);
    const int          reserved_chroma = is_3220 ? 0 : ((format & 3u) == 2u ? 2 : (format & 3u) == 1u ? 1 : 0);
    const int          reserved_luma   = is_3220 ? 0 : ((format & 0x100u) ? 0 : reserved_chroma);
    const unsigned     gain            = is_3220 ? (vpx->direct[VPX3220_CBM_CON] & 0x3fu)
                                                 : ((window->contrast & 0x400u) ? 32u : window->contrast & 0x3fu);
    const int          brightness      = is_3220 ? (int) (int8_t) vpx->direct[VPX3220_CBM_BRI]
                                                 : ((window->contrast & 0x200u) ? 0 : window->brightness);
    const int          pedestal        = is_3220 ? 16 : ((window->contrast & 0x100u) ? 16 : 32);
    const unsigned     noise           = is_3220 ? 0u : ((window->contrast >> 6u) & 3u);
    const unsigned     sat_unity       = is_3220 ? (vpx->pal ? 0x700u : 0x901u) : VPX_SATURATION_UNITY;
    const unsigned     saturation      = is_3220 ? (vpx->fp[VPX3220_ACCREF] & 0xfffu)
                                                 : (vpx->fp[VPX_SATURATION] & 0xfffu);

    if (!window->width || src_width < 2u)
        return;
    if (!ntsc_setup && src_width == window->scaled_width && !(window->left & 1u) && !shuffle &&
        !window->swap_chroma && gain == 32u && brightness == 0 && !reserved_chroma &&
        saturation == sat_unity) {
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
        const int      out_y0             = ntsc_setup ? vpx3220_ntsc_luma(y0, gain, brightness)
                                                       : vpx_luma(y0, gain, pedestal, noise, &carry) + brightness;
        const int      out_y1             = ntsc_setup ? vpx3220_ntsc_luma(y1, gain, brightness)
                                                       : vpx_luma(y1, gain, pedestal, noise, &carry) + brightness;
        dst[2u * x + shuffle]             = vpx_limit(vpx_saturate(vpx_interpolate(cb, 4u, chroma), saturation, sat_unity), reserved_chroma);
        dst[2u * x + (shuffle ^ 1u)]      = vpx_limit(out_y0, reserved_luma);
        dst[2u * x + 2u + shuffle]        = vpx_limit(vpx_saturate(vpx_interpolate(cr, 4u, chroma), saturation, sat_unity), reserved_chroma);
        dst[2u * x + 2u + (shuffle ^ 1u)] = vpx_limit(out_y1, reserved_luma);
    }
}
