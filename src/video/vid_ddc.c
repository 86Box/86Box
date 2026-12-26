/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          DDC monitor emulation.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>
#include <wchar.h>
#include <math.h>
#include <86box/86box.h>
#include <86box/i2c.h>
#include <86box/vid_ddc.h>
#include <86box/plat.h>
#include <86box/ui.h>

#define PIXEL_MM(px) (((px) * 25.4) / 96.0)
#define STANDARD_TIMING(slot, width, aspect_ratio, refresh)                             \
    do {                                                                                \
        edid->slot.horiz_pixels              = ((width) >> 3) - 31;                     \
        edid->slot.aspect_ratio_refresh_rate = ((aspect_ratio) << 6) | ((refresh) -60); \
    } while (0)
#define DETAILED_TIMING(slot, clk, width, height, hblank, vblank, hfp, hsp, vfp, vsp)                                                             \
    do {                                                                                                                                          \
        edid->slot.pixel_clock_lsb               = ((clk) / 10) & 0xff;                                                                           \
        edid->slot.pixel_clock_msb               = ((clk) / 10) >> 8;                                                                             \
        edid->slot.h_active_lsb                  = (width) &0xff;                                                                                 \
        edid->slot.h_blank_lsb                   = (hblank) &0xff;                                                                                \
        edid->slot.h_active_blank_msb            = (((width) >> 4) & 0xf0) | (((hblank) >> 8) & 0x0f);                                            \
        edid->slot.v_active_lsb                  = (height) &0xff;                                                                                \
        edid->slot.v_blank_lsb                   = (vblank) &0xff;                                                                                \
        edid->slot.v_active_blank_msb            = (((height) >> 4) & 0xf0) | (((vblank) >> 8) & 0x0f);                                           \
        edid->slot.h_front_porch_lsb             = (hfp) &0xff;                                                                                   \
        edid->slot.h_sync_pulse_lsb              = (hsp) &0xff;                                                                                   \
        edid->slot.v_front_porch_sync_pulse_lsb  = (((vfp) &0x0f) << 4) | ((vsp) &0x0f);                                                          \
        edid->slot.hv_front_porch_sync_pulse_msb = (((hfp) >> 2) & 0xc0) | (((hsp) >> 4) & 0x30) | (((vfp) >> 2) & 0x0c) | (((vsp) >> 4) & 0x03); \
        edid->slot.h_size_lsb                    = (uint8_t) horiz_mm;                                                                            \
        edid->slot.v_size_lsb                    = (uint8_t) vert_mm;                                                                             \
        edid->slot.hv_size_msb                   = ((((uint16_t) horiz_mm) >> 4) & 0xf0) | ((((uint16_t) vert_mm) >> 8) & 0x0f);                  \
    } while (0)

enum {
    STD_ASPECT_16_10 = 0x0,
    STD_ASPECT_4_3,
    STD_ASPECT_5_4,
    STD_ASPECT_16_9
};

typedef struct {
    uint8_t horiz_pixels, aspect_ratio_refresh_rate;
} edid_standard_timing_t;

typedef struct {
    uint8_t pixel_clock_lsb, pixel_clock_msb, h_active_lsb, h_blank_lsb,
        h_active_blank_msb, v_active_lsb, v_blank_lsb, v_active_blank_msb,
        h_front_porch_lsb, h_sync_pulse_lsb, v_front_porch_sync_pulse_lsb,
        hv_front_porch_sync_pulse_msb, h_size_lsb, v_size_lsb, hv_size_msb,
        h_border, v_border, features;
} edid_detailed_timing_t;

typedef struct {
    uint8_t magic[2], reserved, tag, range_limit_offsets;
    union {
        char ascii[13];
        struct {
            uint8_t min_v_field, max_v_field, min_h_line, max_h_line, max_pixel_clock,
                timing_type;
            union {
                uint8_t padding[7];
                struct {
                    uint8_t reserved, gtf_start_freq, gtf_c, gtf_m_lsb, gtf_m_msb,
                        gtf_k, gtf_j;
                };
                struct {
                    uint8_t cvt_version, add_clock_precision, max_active_pixels,
                        aspect_ratios, aspect_ratio_pref, scaling_support,
                        refresh_pref;
                };
            };
        } range_limits;
        struct {
            edid_standard_timing_t timings[6];
            uint8_t                padding;
        } ext_standard_timings;
        struct {
            uint8_t version;
            struct {
                uint8_t lines_lsb, lines_msb_aspect_ratio, refresh_rate;
            } timings[4];
        } cvt_timings;
        struct {
            uint8_t version, timings[6], reserved[6];
        } established_timings3;
    };
} edid_descriptor_t;

typedef struct {
    uint8_t magic[8], mfg[2], mfg_product[2], serial[4], mfg_week, mfg_year,
        edid_version, edid_rev;
    uint8_t input_params, horiz_size, vert_size, gamma, features;
    uint8_t red_green_lsb, blue_white_lsb, red_x_msb, red_y_msb, green_x_msb,
        green_y_msb, blue_x_msb, blue_y_msb, white_x_msb, white_y_msb;
    uint8_t                established_timings[3];
    edid_standard_timing_t standard_timings[8];
    union {
        edid_detailed_timing_t detailed_timings[4];
        edid_descriptor_t      descriptors[4];
    };
    uint8_t extensions, checksum;

    uint8_t ext_tag, ext_rev, ext_dtd_offset, ext_native_dtds;
    union {
        edid_detailed_timing_t ext_detailed_timings[6];
        edid_descriptor_t      ext_descriptors[6];
    };
    uint8_t padding[15], checksum2;
} edid_t;

/* A DDC monitor: the EDID EEPROM on the card's I2C bus and the EDID
   buffer backing it, which the EEPROM does not own. */
typedef struct ddc_t {
    void    *eeprom;
    uint8_t *edid;
} ddc_t;

static void *
ddc_attach(void *i2c, uint8_t *edid_bytes, size_t edid_size)
{
    ddc_t *ddc  = calloc(1, sizeof(ddc_t));
    ddc->edid   = edid_bytes;
    ddc->eeprom = i2c_eeprom_init(i2c, 0x50, edid_bytes, edid_size, 0);
    return ddc;
}

size_t
ddc_create_default_edid(uint8_t **out)
{
    edid_t *edid = calloc(1, sizeof(edid_t));

    uint8_t *edid_bytes = (uint8_t *) edid;
    double horiz_mm     = PIXEL_MM(800);
    double vert_mm      = PIXEL_MM(600);

    memset(&edid->magic[1], 0xff, sizeof(edid->magic) - 2);

    edid->mfg[0]       = 0x09; /* manufacturer "BOX" (currently unassigned by UEFI) */
    edid->mfg[1]       = 0xf8;
    edid->mfg_week     = 48;
    edid->mfg_year     = 2020 - 1990;
    edid->edid_version = 0x01;
    edid->edid_rev     = 0x04; /* EDID 1.4, required for Xorg on newer Linux to use the preferred mode timing instead of maxing out */

    edid->input_params = 0x0e; /* analog input; separate sync; composite sync; sync on green */
    edid->horiz_size   = round(horiz_mm / 10.0);
    edid->vert_size    = round(vert_mm / 10.0);
    edid->features     = 0xeb; /* DPMS standby/suspend/active-off; RGB color; first timing is preferred; GTF/CVT */

    edid->red_green_lsb  = 0x81;
    edid->blue_white_lsb = 0xf1;
    edid->red_x_msb      = 0xa3;
    edid->red_y_msb      = 0x57;
    edid->green_x_msb    = 0x53;
    edid->green_y_msb    = 0x9f;
    edid->blue_x_msb     = 0x27;
    edid->blue_y_msb     = 0x0a;
    edid->white_x_msb    = 0x50;
    edid->white_y_msb    = 0x00;

    memset(&edid->established_timings, 0xff, sizeof(edid->established_timings)); /* all enabled */

    /* 60 Hz timings */
    STANDARD_TIMING(standard_timings[0], 1280, STD_ASPECT_16_9, 60);  /* 1280x720 */
    STANDARD_TIMING(standard_timings[1], 1280, STD_ASPECT_16_10, 60); /* 1280x800 */
    STANDARD_TIMING(standard_timings[2], 1366, STD_ASPECT_16_9, 60);  /* 1360x768 (closest to 1366x768) */
    STANDARD_TIMING(standard_timings[3], 1440, STD_ASPECT_16_10, 60); /* 1440x900 */
    STANDARD_TIMING(standard_timings[4], 1600, STD_ASPECT_16_9, 60);  /* 1600x900 */
    STANDARD_TIMING(standard_timings[5], 1600, STD_ASPECT_4_3, 60);   /* 1600x1200 */
    STANDARD_TIMING(standard_timings[6], 1920, STD_ASPECT_16_9, 60);  /* 1920x1080 */
    STANDARD_TIMING(standard_timings[7], 2048, STD_ASPECT_4_3, 60);   /* 2048x1536 */

    /* Detailed timing for the preferred mode of 800x600 @ 60 Hz */
    DETAILED_TIMING(detailed_timings[0], 40000, 800, 600, 256, 28, 40, 128, 1, 4);

    edid->descriptors[1].tag                          = 0xf7; /* established timings 3 */
    edid->descriptors[1].established_timings3.version = 0x0a;
    memset(&edid->descriptors[1].established_timings3.timings, 0xff, sizeof(edid->descriptors[1].established_timings3.timings)); /* all enabled */
    edid->descriptors[1].established_timings3.timings[5] &= 0xf0;                                                                /* reserved bits */

    edid->descriptors[2].tag                          = 0xfd; /* range limits */
    edid->descriptors[2].range_limits.min_v_field     = 45;
    edid->descriptors[2].range_limits.max_v_field     = 125;
    edid->descriptors[2].range_limits.min_h_line      = 30;   /* 640x480 = ~31.5 KHz */
    edid->descriptors[2].range_limits.max_h_line      = 115;  /* 1920x1440 = 112.5 KHz */
    edid->descriptors[2].range_limits.max_pixel_clock = 30;   /* 1920x1440 = 297 MHz */
    edid->descriptors[2].range_limits.timing_type     = 0x00; /* default GTF */
    edid->descriptors[2].range_limits.padding[0]      = 0x0a;
    memset(&edid->descriptors[2].range_limits.padding[1], 0x20, sizeof(edid->descriptors[2].range_limits.padding) - 1);

    edid->descriptors[3].tag = 0xfc;                          /* display name */
    memcpy(&edid->descriptors[3].ascii, "86Box Monitor", 13); /* exactly 13 characters (would otherwise require LF termination and space padding) */

    edid->extensions = 1;
    for (uint8_t c = 0; c < 127; c++)
        edid->checksum += edid_bytes[c];
    edid->checksum = 256 - edid->checksum;

    edid->ext_tag         = 0x02;
    edid->ext_rev         = 0x03;
    edid->ext_native_dtds = 0x80; /* underscans IT; no native extended modes */
    edid->ext_dtd_offset  = 0x04;

    /* Detailed timing for 1366x768 */
    DETAILED_TIMING(ext_detailed_timings[0], 85500, 1366, 768, 426, 30, 70, 143, 3, 3);

    /* High refresh rate timings (within the standard 85 Hz VGA limit) */
    edid->ext_descriptors[1].tag = 0xfa; /* standard timing identifiers */
#define ext_standard_timings0 ext_descriptors[1].ext_standard_timings.timings
    STANDARD_TIMING(ext_standard_timings0[0], 640, STD_ASPECT_4_3, 85);    /* 640x480 @ 85 Hz */
    STANDARD_TIMING(ext_standard_timings0[1], 800, STD_ASPECT_4_3, 85);    /* 800x600 @ 85 Hz */
    STANDARD_TIMING(ext_standard_timings0[2], 1024, STD_ASPECT_4_3, 85);   /* 1024x768 @ 85 Hz */
    STANDARD_TIMING(ext_standard_timings0[3], 1280, STD_ASPECT_5_4, 85);   /* 1280x1024 @ 85 Hz */
    STANDARD_TIMING(ext_standard_timings0[4], 1600, STD_ASPECT_4_3, 85);   /* 1600x1200 @ 85 Hz */
    STANDARD_TIMING(ext_standard_timings0[5], 1680, STD_ASPECT_16_10, 60); /* 1680x1050 @ 60 Hz (previously in standard timings) */
    edid->ext_descriptors[1].ext_standard_timings.padding = 0x0a;

    for (uint8_t c = 128; c < 255; c++)
        edid->checksum2 += edid_bytes[c];
    edid->checksum2 = 256 - edid->checksum2;

    if (out)
        *out = edid_bytes;
    else
        free(edid_bytes);

    return sizeof(edid_t);
}

void *
ddc_init_with_custom_edid(char *edid_path, void *i2c)
{
    uint8_t buffer[384] = { 0 };
    size_t  size        = ddc_load_edid(edid_path, buffer, sizeof(buffer));

    if ((size == 0) || (size > 256)) {
        char errmsg[2048] = { 0 };
        snprintf(errmsg, sizeof(errmsg), plat_get_string((size == 0) ? STRING_EDID_READ_ERROR : STRING_EDID_TOO_LARGE), monitor_edid_path);
        ui_msgbox_header(MBX_ERROR, "EDID", errmsg);

        return NULL;
    } else if (size < 128) {
        size = 128;
    } else if (size < 256) {
        size = 256;
    }

    int checksum = 0;
    for (int i = 0; i < 127; i++) {
        checksum += buffer[i];
    }

    buffer[127] = 256 - checksum;

    if (size == 256) {
        checksum = 0;

        for (int i = 128; i < 255; i++) {
            checksum += buffer[i];
        }
        buffer[255] = 256 - checksum;
    }

    uint8_t *edid_bytes = calloc(1, size);
    memcpy(edid_bytes, buffer, size);

    return ddc_attach(i2c, edid_bytes, size);
}

/* High resolution CRT monitor, used by default on cards whose drivers
   benefit from a larger mode list than the generic 86Box Monitor offers
   (Rage 128). EDID 1.3, 128 bytes, no extension blocks:
   - manufacturer "BOX", product 0x0028, name "86Box HiRes";
   - 40x30 cm analog RGB display, gamma 2.2, DPMS, GTF supported;
   - preferred mode 1920x1200 @ 72 Hz (222 MHz, 2464x1250 total,
     positive syncs), the only detailed timing;
   - established timings up to 1280x1024 @ 75 Hz;
   - standard timings for 640x480 @ 120, 1152x864 @ 75, 1280x960 @ 60,
     1280x1024 @ 60/85, 1600x1200 @ 75/85, 1600x1280 @ 60,
     1920x1080 @ 60, 1920x1200 @ 60, 1920x1440 @ 60 and 2048x1536 @ 60 Hz;
   - range limits 48-200 Hz vertical, 30-142 kHz horizontal, 300 MHz.

   The EDID version is 1.3 because the 1920x1200 @ 60 Hz standard timing
   uses the 16:10 aspect code, which exists only from EDID 1.3; a reader
   of EDID 1.0 to 1.2 decodes the same entry as 1920x1920. The ATI Windows
   2000 and XP drivers read EDID 1.0 to 1.3 and 2.0 (RE: ati2mtaa.sys
   @0x1ebbf), so 1.4 is out for them. The display layer of the ATI Windows
   NT 4.0 4.3.40 and 4.3.73 drivers reads only EDID 1.0 to 1.2 and 2.0
   (RE: ati2mpaa.sys 4.0.3.73 @0x22850); with this EDID it rejects every
   mode and Windows NT starts the VGA driver instead, as it does on a real
   card with any EDID 1.3 monitor. The other ATI Windows NT 4.0 drivers
   accept it.

   Windows stores a detected monitor under its manufacturer and product
   code. Windows 98 also stores the range limits it read at detection and
   keeps hiding the refresh rates outside them, even after the EDID behind
   that code changes. The product code therefore changes whenever the
   range limits change, so Windows detects a new monitor and reads the new
   limits.

   The range limits are those of a high-end CRT: 30-142 kHz is the
   horizontal range of the Iiyama Vision Master Pro 514, whose vertical
   range reaches 200 Hz, and 48 Hz is the vertical minimum of the Sony
   GDM-FW900 and GDM-F520. Under the 4.13 Windows 9x driver they offer
   640x480 and 800x600 at 160 and 200 Hz and 1280x1024 at 100 Hz, which
   narrower limits cut.

   1600x1200 has no 60 Hz standard timing of its own: the 5:4 entry
   1600x1280 @ 60 Hz sits where it would, so the monitor also lists
   1600x1280. 1600x1200 @ 60 Hz still passes the monitor test of every ATI
   Windows 9x driver. The 4.13.7192 driver accepts a standard timing
   taller than the mode when the mode is more than 1024 lines high (RE:
   ati2i9aa.dll @1050:2fee), so 1600x1280 @ 60 Hz covers it; the earlier
   4.13 drivers measurably accept 1600x1200 @ 60 Hz too, though only the
   4.13.7192 rule is decoded. The 4.11.6263 and 4.12.6277 drivers have no
   such rule (RE: ati2i9aa.dll @1050:2840, the 4.11.6263 test;
   ati2i9aa.dll @1050:28fe, the 4.12.6277 test). The 4.11 drivers have no
   range limits parser and match an entry at any refresh up to its listed
   one, so 1600x1200 @ 60 Hz passes through the 75 Hz and 85 Hz entries;
   the 4.12 driver accepts any table mode inside the range limits.

   The detailed timing is chosen around how the ATI Windows 9x driver uses
   it (RE: ati2i9aa.dll @1050:4c10). For each mode the driver walks the
   detailed timings in order and takes the first one whose width OR
   height equals the mode's and whose refresh, rounded, equals the
   requested refresh; it then programs that
   timing in place of its own table entry. A detailed timing therefore
   must not share a width or a height with any other mode at its refresh.
   A 1600x1200 @ 75 Hz detailed timing would capture a 1920x1200 @ 75 Hz
   request and show only its left 1600 columns, so 1600x1200 @ 75 Hz is
   offered through its standard timing alone. 1920x1200 @ 72 Hz matches
   the driver's own 72 Hz entry for that mode, and no other 1920-wide or
   1200-high mode runs at 72 Hz, so the detailed timing captures nothing
   else. Its presence also tells the driver the monitor supports
   1920x1200, so the other 1920x1200 refresh rates come from the
   driver's table.

   The 640x480 @ 120 Hz standard timing serves the same driver's wide
   modes. It accepts an 848x480 (or 720-wide) mode the monitor does not
   list only if 640x480 at the same refresh passes its monitor test, and
   a refresh its own table has no 640x480 entry for (88 Hz) passes only
   when the monitor lists 640x480 at that refresh or higher (RE:
   ati2i9aa.dll @1050:2678, @1050:2fee). The established 640x480
   timings stop at 75 Hz, so without this entry 848x480 @ 88 Hz runs at
   60 Hz. The driver reads the extra standard timings descriptor with a
   one-byte step instead of two (RE: ati2i9aa.dll @1050:35b9), so it
   sees only the first three of its six entries; 640x480 @ 120 Hz sits
   third and 1280x1024 @ 85 Hz, whose size the main standard timings
   already list, sits fourth. The bytes between real entries decode to
   widths no mode has, so they match nothing. */
const uint8_t ddc_edid_hires_crt[128] = {
    0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x09, 0xf8, 0x28, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x0a, 0x0a, 0x01, 0x03, 0x0e, 0x28, 0x1e, 0x78, 0xeb, 0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26,
    0x0f, 0x50, 0x54, 0xff, 0xff, 0x00, 0xd1, 0xc0, 0xd1, 0x40, 0x81, 0x80, 0xe1, 0x40, 0xa9, 0x80,
    0xa9, 0x4f, 0xa9, 0x59, 0xd1, 0x00, 0xb8, 0x56, 0x80, 0x20, 0x72, 0xb0, 0x32, 0x40, 0x38, 0xe0,
    0xb3, 0x00, 0x90, 0x2c, 0x11, 0x00, 0x00, 0x1e, 0x00, 0x00, 0x00, 0xfa, 0x00, 0x71, 0x4f, 0x81,
    0x40, 0x31, 0x7c, 0x81, 0x99, 0x01, 0x01, 0x01, 0x01, 0x0a, 0x00, 0x00, 0x00, 0xfd, 0x00, 0x30,
    0xc8, 0x1e, 0x8e, 0x1e, 0x00, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x00, 0x00, 0x00, 0xfc,
    0x00, 0x38, 0x36, 0x42, 0x6f, 0x78, 0x20, 0x48, 0x69, 0x52, 0x65, 0x73, 0x0a, 0x20, 0x00, 0x9a
};

/* Returns the EDID a card presents when the user has not picked a custom
   one: the card's own default if it supplies a valid one, otherwise the
   generic 86Box Monitor EDID. The returned buffer is heap allocated and
   handed to the EEPROM. */
size_t
ddc_get_default_edid(const uint8_t *card_edid, size_t card_edid_size, uint8_t **out)
{
    if (card_edid && ((card_edid_size == 128) || (card_edid_size == 256))) {
        uint8_t *edid_bytes = malloc(card_edid_size);
        memcpy(edid_bytes, card_edid, card_edid_size);
        if (out)
            *out = edid_bytes;
        else
            free(edid_bytes);
        return card_edid_size;
    }

    return ddc_create_default_edid(out);
}

/* Attaches a DDC monitor to the given I2C bus. A custom EDID selected in
   the display settings always wins; failing that, the card's default EDID
   (card_edid, 128 or 256 bytes) is used, or the generic 86Box Monitor EDID
   if the card passes NULL. */
void *
ddc_init_ex(void *i2c, const uint8_t *card_edid, size_t card_edid_size)
{
    if (monitor_edid && monitor_edid_path[0]) {
        void *ret = ddc_init_with_custom_edid(monitor_edid_path, i2c);

        if (ret) {
            return ret;
        }
    }

    uint8_t *edid_bytes;
    size_t   edid_size = ddc_get_default_edid(card_edid, card_edid_size, &edid_bytes);
    return ddc_attach(i2c, edid_bytes, edid_size);
}

void *
ddc_init(void *i2c)
{
    return ddc_init_ex(i2c, NULL, 0);
}

const uint8_t *
ddc_get_edid(const void *priv)
{
    const ddc_t *ddc = priv;
    return ddc ? ddc->edid : NULL;
}

void
ddc_close(void *priv)
{
    ddc_t *ddc = (ddc_t *) priv;

    if (!ddc)
        return;

    i2c_eeprom_close(ddc->eeprom);
    free(ddc->edid);
    free(ddc);
}
