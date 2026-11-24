/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-217: VPX 3225D bus, field status and decoded output.
 */
#include "rdv2x/vpx3225d.h"

#include <string.h>

/* Micronas 6251-432-2PD, sections 2.14, 2.15 and 6. The external
 * decoder's input is already digitized by the host media backend. */
enum {
    VPX_FP_STATUS = 0x35,
    VPX_FP_READ = 0x36,
    VPX_FP_WRITE = 0x37,
    VPX_FP_DATA = 0x38,
    VPX_LLC = 0xaa,
    VPX_OENA = 0xf2,
    VPX_ASR = 0x13,
    VPX_VCOUNT = 0x15,
    VPX_STANDARD = 0x20,
    VPX_INPUT = 0x21,
    VPX_LINES = 0xcb,
    VPX_VBI_CONTROL = 0x138,
    VPX_WINDOW_1 = 0x120,
    VPX_WINDOW_2 = 0x12a,
    VPX_VBI_EVEN_BEGIN = 0x134,
    VPX_VBI_ODD_BEGIN = 0x136,
    VPX_CONTROL = 0x140,
    VPX_INFO = 0x141,
    VPX_FORMAT = 0x150,
    VPX_REF = 0x153,
    VPX_MUX = 0x154,
    VPX_FP_ADDRESS_MASK = 0x1ff,
    VPX_FP_VALUE_MASK = 0xfff,
    VPX_FP_LATCH = 0xc60
};

static void vpx_latch_window(rdv_vpx_window *window, const uint16_t *fp) {
    window->first_line = fp[0] & 0x1ffu;
    window->lines_in = fp[1] & 0x1ffu;
    window->lines_out = fp[2] & 0x1ffu;
    window->left = fp[3] & 0x7feu;
    window->width = fp[4] & 0x7feu;
    window->scaled_width = fp[5] & 0x7feu;
    window->disabled_fields = (uint8_t)(fp[1] >> 10u);
    if (window->scaled_width < 32u || window->scaled_width > RDV_VPX3225D_MAX_WIDTH ||
        window->left >= window->scaled_width) {
        window->width = 0;
    } else if (window->width > window->scaled_width - window->left) {
        window->width = window->scaled_width - window->left;
    }
}

void rdv_vpx3225d_reset(rdv_vpx3225d *vpx) {
    memset(vpx, 0, sizeof(*vpx));
    vpx->fp[VPX_INPUT] = 0x224u;
    vpx->fp[VPX_STANDARD] = 0x800u;
    vpx->fp[VPX_CONTROL] = VPX_FP_LATCH;
    vpx->fp[VPX_WINDOW_1] = 12u;
    vpx->fp[VPX_WINDOW_1 + 4] = vpx->fp[VPX_WINDOW_1 + 5] = 704u;
    vpx->fp[VPX_WINDOW_2] = 17u;
    vpx->fp[VPX_WINDOW_2 + 1] = 500u;
    vpx->fp[VPX_WINDOW_2 + 2] = 240u;
    vpx->fp[VPX_WINDOW_2 + 4] = vpx->fp[VPX_WINDOW_2 + 5] = 640u;
    vpx->fp[VPX_VBI_EVEN_BEGIN] = 272u;
    vpx->fp[VPX_VBI_EVEN_BEGIN + 1] = 283u;
    vpx->fp[VPX_VBI_ODD_BEGIN] = 10u;
    vpx->fp[VPX_VBI_ODD_BEGIN + 1] = 21u;
}

void rdv_vpx3225d_start(rdv_vpx3225d *vpx, bool read) {
    vpx->byte_index = 0;
    if (!read)
        vpx->addressed = false;
}

void rdv_vpx3225d_stop(rdv_vpx3225d *vpx) {
    vpx->addressed = false;
}

bool rdv_vpx3225d_write(rdv_vpx3225d *vpx, uint8_t byte) {
    if (!vpx->addressed) {
        vpx->subaddress = byte;
        vpx->addressed = true;
        return true;
    }
    if (vpx->subaddress >= VPX_FP_READ && vpx->subaddress <= VPX_FP_DATA) {
        if (vpx->byte_index == 0u) {
            vpx->word = (uint16_t)byte << 8u;
        } else if (vpx->byte_index == 1u) {
            vpx->word |= byte;
            if (vpx->subaddress == VPX_FP_READ) {
                vpx->fp_read_addr = vpx->word & VPX_FP_ADDRESS_MASK;
            } else if (vpx->subaddress == VPX_FP_WRITE) {
                vpx->fp_write_addr = vpx->word & VPX_FP_ADDRESS_MASK;
            } else {
                const unsigned address = vpx->fp_write_addr;
                vpx->fp[address] = vpx->word & VPX_FP_VALUE_MASK;
                if (address == VPX_STANDARD || address == VPX_INPUT)
                    vpx->fp[address] |= 0x800u;
                vpx->fp_write_addr = (uint16_t)((address + 1u) & VPX_FP_ADDRESS_MASK);
            }
        } else {
            return false;
        }
    } else {
        if (vpx->byte_index != 0u)
            return false;
        if (vpx->subaddress == VPX_LLC && (byte & 4u)) {
            rdv_vpx3225d_reset(vpx);
            return true;
        }
        if (vpx->subaddress >= 4u && vpx->subaddress != VPX_FP_STATUS)
            vpx->direct[vpx->subaddress] = byte;
    }
    ++vpx->byte_index;
    return true;
}

static uint16_t vpx_fp_read(const rdv_vpx3225d *vpx, unsigned address) {
    switch (address) {
        case VPX_ASR:
            return vpx->signal ? 0x083u : 0x104u;
        case 0x74: /* Nominal sync amplitude for a locked decoded source. */
            return vpx->signal ? 768u : 0u;
        case VPX_LINES:
            return vpx->pal ? 312u : 262u;
        default:
            return vpx->fp[address];
    }
}

uint8_t rdv_vpx3225d_read(rdv_vpx3225d *vpx) {
    if (!vpx->addressed)
        return 0xffu;
    if (vpx->subaddress == VPX_FP_DATA) {
        if (vpx->byte_index == 0u) {
            vpx->word = vpx_fp_read(vpx, vpx->fp_read_addr);
            ++vpx->byte_index;
            return (uint8_t)(vpx->word >> 8u);
        }
        if (vpx->byte_index == 1u) {
            vpx->fp_read_addr = (vpx->fp_read_addr + 1u) & VPX_FP_ADDRESS_MASK;
            ++vpx->byte_index;
            return (uint8_t)vpx->word;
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
            return (uint8_t)(vpx->odd != ((vpx->fp[VPX_REF] & 1u) != 0u));
        case VPX_FP_STATUS:
            return 0u; /* The emulated fast processor completes register accesses synchronously. */
        default:
            return vpx->direct[vpx->subaddress];
    }
}

void rdv_vpx3225d_field(rdv_vpx3225d *vpx, bool signal, bool pal, bool odd) {
    vpx->signal = signal;
    vpx->pal = pal;
    vpx->odd = odd;
    if (signal)
        vpx->fp[VPX_VCOUNT] = (vpx->fp[VPX_VCOUNT] + 1u) & VPX_FP_VALUE_MASK;
    if (!odd) {
        if (vpx->fp[VPX_CONTROL] & 0x20u)
            vpx_latch_window(&vpx->window[0], &vpx->fp[VPX_WINDOW_1]);
        if (vpx->fp[VPX_CONTROL] & 0x40u)
            vpx_latch_window(&vpx->window[1], &vpx->fp[VPX_WINDOW_2]);
        if (vpx->fp[VPX_VBI_CONTROL] & 0x800u) {
            vpx->vbi_start[0] = vpx->fp[VPX_VBI_EVEN_BEGIN] & 0x3ffu;
            vpx->vbi_end[0] = vpx->fp[VPX_VBI_EVEN_BEGIN + 1] & 0x3ffu;
            vpx->vbi_start[1] = vpx->fp[VPX_VBI_ODD_BEGIN] & 0x3ffu;
            vpx->vbi_end[1] = vpx->fp[VPX_VBI_ODD_BEGIN + 1] & 0x3ffu;
            vpx->vbi_control = vpx->fp[VPX_VBI_CONTROL] & 7u;
            vpx->fp[VPX_VBI_CONTROL] &= (uint16_t)~0x800u;
        }
        vpx->fp[VPX_INFO] = vpx->fp[VPX_CONTROL] & 4u;
        vpx->fp[VPX_CONTROL] &= (uint16_t)~VPX_FP_LATCH;
    }
}

bool rdv_vpx3225d_output(const rdv_vpx3225d *vpx) {
    return (vpx->direct[VPX_OENA] & 9u) == 9u && !(vpx->direct[VPX_LLC] & 3u) &&
           (vpx->fp[VPX_MUX] & 0x200u);
}

unsigned rdv_vpx3225d_vbi_lines(const rdv_vpx3225d *vpx, bool odd,
                                unsigned active_start, bool *blanked) {
    if (!(vpx->vbi_control & 1u))
        return 0;
    /* VBI line numbers are relative to the whole frame. Window positions
     * are relative to the current field. Only pre-picture lines are used. */
    const unsigned origin = odd ? 0u : vpx->pal ? 313u : 263u;
    const unsigned first = vpx->vbi_start[odd] > origin ? vpx->vbi_start[odd] : origin + 1u;
    const unsigned limit = origin + active_start;
    const unsigned last = vpx->vbi_end[odd] < limit ? vpx->vbi_end[odd] : limit - 1u;
    *blanked = (vpx->vbi_control & 4u) != 0u;
    return last >= first ? last - first + 1u : 0u;
}

void rdv_vpx3225d_row(const rdv_vpx3225d *vpx, const rdv_vpx_window *window,
                      const uint8_t *src, unsigned src_width, uint8_t *dst) {
    const unsigned shuffle = (vpx->fp[VPX_FORMAT] & 4u) ? 1u : 0u;
    if (src_width == window->scaled_width && !shuffle) {
        memcpy(dst, src + 2u * window->left, 2u * window->width);
        return;
    }
    /* The backend supplies active UYVY samples. VIn consumes the payload
     * after sync, so only the window and shuffler affect bytes at this seam. */
    for (unsigned x = 0; x < window->width; x += 2u) {
        const unsigned first = (window->left + x) * src_width / window->scaled_width;
        const unsigned second = (window->left + x + 1u) * src_width / window->scaled_width;
        const unsigned chroma = 2u * (first & ~1u);
        dst[2u * x + shuffle] = src[chroma];
        dst[2u * x + (shuffle ^ 1u)] = src[2u * first + 1u];
        dst[2u * x + 2u + shuffle] = src[chroma + 2u];
        dst[2u * x + 2u + (shuffle ^ 1u)] = src[2u * second + 1u];
    }
}
