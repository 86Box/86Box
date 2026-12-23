/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the raw sector-based floppy image format,
 *          as well as the Japanese FDI, CopyQM, and FDF formats.
 *
 * NOTE:    This file is still a disaster, needs to be cleaned up and
 *          re-merged with the other files. Much of it is generic to
 *          all formats.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2018-2019 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/config.h>
#include <86box/disksizes.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/fdd.h>
#include <86box/fdd_86f.h>
#include <86box/fdd_img.h>
#include <86box/plat_floppy_ioctl.h>

typedef struct img_t {
    FILE    *        fp;
    uint8_t          track_data[2][688128];
    int              sectors, tracks, sides;
    uint8_t          sector_size;
    /* 0 = not XDF, 1-5 = one of the five XDF types */
    int              xdf_type;
    int              dmf;
    int              track;
    int              physical_track;
    int              track_width;
    uint32_t         base;
    uint8_t          gap2_size;
    uint8_t          gap3_size;
    uint16_t         disk_flags;
    uint16_t         track_flags;
    uint8_t          sector_pos_side[256][256];
    uint16_t         sector_pos[256][256];
    uint16_t         formatted_sector_count[256][2];
    d86f_format_id_t formatted_sector_ids[256][2][256];
    uint8_t          current_sector_pos_side;
    uint16_t         current_sector_pos;
    uint8_t          first_sector_id[2][4];
    uint8_t *        disk_data;
    uint8_t          is_cqm;
    uint8_t          disk_at_once;
    uint8_t          interleave;
    uint8_t          skew;
    uint8_t          is_ioctl;
    fdd_drive_t *    ioctl_drive;
} img_t;

static double    bit_rate_300;
static char     *ext;
static uint8_t   first_byte;
static uint8_t   second_byte;
static uint8_t   third_byte;
static uint8_t   fourth_byte;
static uint8_t   fdf_suppress_final_byte = 0; /* This is hard-coded to 0 -
                                               * if you really need to read
                                               * those NT 3.1 Beta floppy
                                               * images, change this to 1
                                               * and recompile.
                                               */

static void img_seek(void *priv, int track);
static void img_attach(fdd_drive_t *drv, img_t *dev);


const uint8_t dmf_r[21] = { 12, 2, 13, 3, 14, 4, 15, 5, 16, 6, 17, 7, 18, 8, 19, 9, 20, 10, 21, 11, 1 };
static const uint8_t xdf_logical_sectors[2][2] = { { 38, 6 }, { 46, 8 } };
const uint8_t xdf_physical_sectors[2][2] = { { 16, 3 }, { 19, 4 } };
const uint8_t xdf_gap3_sizes[2][2] = { { 60, 69 }, { 60, 50 } };
const uint16_t xdf_trackx_spos[2][8] = { { 0xA7F, 0xF02, 0x11B7, 0xB66, 0xE1B, 0x129E }, { 0x302, 0x7E2, 0xA52, 0x12DA, 0x572, 0xDFA, 0x106A, 0x154A } };

/* XDF: Layout of the sectors in the image. */
const xdf_sector_t xdf_img_layout[2][2][46] = {
    {
        {
            {0x8100}, {0x8200}, {0x8300}, {0x8400}, {0x8500}, {0x8600}, {0x8700}, {0x8800},
            {0x8101}, {0x8201}, {0x0100}, {0x0200}, {0x0300}, {0x0400}, {0x0500}, {0x0600},
            {0x0700}, {0x0800}, {     0},
            {0x8301}, {0x8401}, {0x8501}, {0x8601}, {0x8701}, {0x8801}, {0x8901}, {0x8A01},
            {0x8B01}, {0x8C01}, {0x8D01}, {0x8E01}, {0x8F01}, {0x9001}, {     0}, {     0},
            {     0}, {     0}, {     0}
        },
        { {0x8300}, {0x8600}, {0x8201}, {0x8200}, {0x8601}, {0x8301} }
    }, /* 5.25" 2HD */
    {
        {
            {0x8100}, {0x8200}, {0x8300}, {0x8400}, {0x8500}, {0x8600}, {0x8700}, {0x8800},
            {0x8900}, {0x8A00}, {0x8B00}, {0x8101}, {0x0100}, {0x0200}, {0x0300}, {0x0400},
            {0x0500}, {0x0600}, {0x0700}, {0x0800}, {     0}, {     0}, {     0},
            {0x8201}, {0x8301}, {0x8401}, {0x8501}, {0x8601}, {0x8701}, {0x8801}, {0x8901},
            {0x8A01}, {0x8B01}, {0x8C01}, {0x8D01}, {0x8E01}, {0x8F01}, {     0}, {     0},
            {     0}, {     0}, {     0}, {0x9001}, {0x9101}, {0x9201}, {0x9301}
        },
        { {0x8300}, {0x8400}, {0x8601}, {0x8200}, {0x8201}, {0x8600}, {0x8401}, {0x8301} }
    } /* 3.5" 2HD */
};

/* XDF: Layout of the sectors on the disk's track. */
const xdf_sector_t xdf_disk_layout[2][2][38] = {
    {
        {
            {0x0100}, {0x0200}, {0x8100}, {0x8800}, {0x8200}, {0x0300}, {0x8300}, {0x0400},
            {0x8400}, {0x0500}, {0x8500}, {0x0600}, {0x8600}, {0x0700}, {0x8700}, {0x0800},
            {0x8D01}, {0x8501}, {0x8E01}, {0x8601}, {0x8F01}, {0x8701}, {0x9001}, {0x8801},
            {0x8101}, {0x8901}, {0x8201}, {0x8A01}, {0x8301}, {0x8B01}, {0x8401}, {0x8C01}
        },
            { {0x8300}, {0x8200}, {0x8600}, {0x8201}, {0x8301}, {0x8601} }
    }, /* 5.25" 2HD */
    {
        {
            {0x0100}, {0x8A00}, {0x8100}, {0x8B00}, {0x8200}, {0x0200}, {0x8300}, {0x0300},
            {0x8400}, {0x0400}, {0x8500}, {0x0500}, {0x8600}, {0x0600}, {0x8700}, {0x0700},
            {0x8800}, {0x0800}, {0x8900},
            {0x9001}, {0x8701}, {0x9101}, {0x8801}, {0x9201}, {0x8901}, {0x9301}, {0x8A01},
            {0x8101}, {0x8B01}, {0x8201}, {0x8C01}, {0x8301}, {0x8D01}, {0x8401}, {0x8E01},
            {0x8501}, {0x8F01}, {0x8601}
        },
        { {0x8300}, {0x8200}, {0x8400}, {0x8600}, {0x8401}, {0x8201}, {0x8301}, {0x8601} },
    }, /* 3.5" 2HD */
};

/* First dimension is possible sector sizes (0 = 128, 7 = 16384), second is possible bit rates (250/360, 250, 300, 500/360, 500, 1000). */
/* Disks formatted at 250 kbps @ 360 RPM can be read with a 360 RPM single-RPM 5.25" drive by setting the rate to 250 kbps.
   Disks formatted at 300 kbps @ 300 RPM can be read with any 300 RPM single-RPM drive by setting the rate rate to 300 kbps. */
static const uint8_t maximum_sectors[8][6] = {
    { 26, 31, 38, 53, 64, 118 }, /*   128 */
    { 15, 19, 23, 32, 38,  73 }, /*   256 */
    {  7, 11, 12, 17, 22,  41 }, /*   512 */
    {  3,  5,  6,  9, 11,  22 }, /*  1024 */
    {  2,  2,  3,  4,  5,  11 }, /*  2048 */
    {  1,  1,  1,  2,  2,   5 }, /*  4096 */
    {  0,  0,  0,  1,  1,   3 }, /*  8192 */
    {  0,  0,  0,  0,  0,   1 }  /* 16384 */
};

/* The most sectors of 128 << sector_size bytes that fit on one track of the
   given rate class (the index into the table above: 0 = 250 kbps at 360 rpm,
   1 = 250, 2 = 300, 3 = 500 kbps at 360 rpm, 4 = 500, 5 = 1000).  Other loaders
   use it to tell which spindle speed a track must have been recorded at. */
int
img_max_sectors_per_track(int sector_size, int rate_class)
{
    if ((sector_size < 0) || (sector_size > 7) || (rate_class < 0) || (rate_class > 5))
        return 0;
    return maximum_sectors[sector_size][rate_class];
}

static const uint8_t xdf_sectors[8][6] = {
    {  0,  0,  0,  0,  0,   0 }, /*   128 */
    {  0,  0,  0,  0,  0,   0 }, /*   256 */
    {  0,  0,  0, 19, 23,   0 }, /*   512 */
    {  0,  0,  0,  0,  0,   0 }, /*  1024 */
    {  0,  0,  0,  0,  0,   0 }, /*  2048 */
    {  0,  0,  0,  0,  0,   0 }, /*  4096 */
    {  0,  0,  0,  0,  0,   0 }, /*  8192 */
    {  0,  0,  0,  0,  0,   0 }  /* 16384 */
};

static const uint8_t xdf_types[8][6]   = {
    {  0,  0,  0,  0,  0,   0 },   /*   128 */
    {  0,  0,  0,  0,  0,   0 },   /*   256 */
    {  0,  0,  0,  1,  2,   0 },   /*   512 */
    {  0,  0,  0,  0,  0,   0 },   /*  1024 */
    {  0,  0,  0,  0,  0,   0 },   /*  2048 */
    {  0,  0,  0,  0,  0,   0 },   /*  4096 */
    {  0,  0,  0,  0,  0,   0 },   /*  8192 */
    {  0,  0,  0,  0,  0,   0 }  /* 16384 */
};

static const double bit_rates_300[6] = { (250.0 * 300.0) / 360.0, 250.0, 300.0, (500.0 * 300.0) / 360.0, 500.0, 1000.0 };

static const uint8_t rates[6] = { 2, 2, 1, 4, 0, 3 };

static const uint8_t holes[6] = { 0, 0, 0, 1, 1, 2 };

const int gap3_sizes[5][8][48] = {
    {
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [0][0] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [0][1] */
          0x54, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF9,   /* [0][2] */
          0xC6, 0x96, 0x6C, 0x48, 0x2A, 0x08, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x83, 0x26, 0x00, 0x00, 0x00, 0x00,   /* [0][3] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [0][4] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [0][5] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [0][6] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [0][7] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
    },
    {
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [1][0] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [1][1] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x1C, 0x0E, 0x00, 0x00,   /* [1][2] */
          0x00, 0x00, 0x6C, 0x48, 0x2A, 0x08, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [1][3] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [1][4] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [1][5] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [1][6] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [1][7] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
    },
    {
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [2][0] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x32, 0x0C, 0x00, 0x00, 0x00, 0x36,   /* [2][1] */
          0x32, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x58, 0x50, 0x28, 0x01, 0x00, 0x00, 0x00, 0x00,   /* [2][2] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x1C, 0x1C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0xF0, 0x74, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [2][3] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [2][4] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [2][5] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [2][6] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [2][7] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
    },
    {
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][0] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][1] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][2] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x53, 0x4E, 0x3D, 0x2C, 0x1C, 0x0D, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][3] */
          0x00, 0x00, 0xF7, 0xAF, 0x6F, 0x55, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][4] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][5] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][6] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [3][7] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
    },
    {
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [4][0] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [4][1] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x92, 0x54,   /* [4][2] */
          0x38, 0x1E, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x74, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [4][3] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [4][4] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [4][5] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [4][6] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* [4][7] */
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
    }
};

#ifdef ENABLE_IMG_LOG
int img_do_log = ENABLE_IMG_LOG;

static void
img_log(const char *fmt, ...)
{
    va_list ap;

    if (img_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define img_log(fmt, ...)
#endif

/* Generic */
static int
sector_size_code(const int sector_size)
{
    switch (sector_size) {
        case 128:
            return 0;

        case 256:
            return 1;

        default:
        case 512:
            return 2;

        case 1024:
            return 3;

        case 2048:
            return 4;

        case 4096:
            return 5;

        case 8192:
            return 6;

        case 16384:
            return 7;
    }
}

static int
bps_is_valid(const uint16_t bps)
{
    for (uint8_t i = 0; i <= 8; i++) {
        if (bps == (128 << i))
            return 1;
    }

    return 0;
}

static int
first_byte_is_valid(const uint8_t byte1)
{
    switch (byte1) {
        case 0x60:
        case 0xe9:
        case 0xeb:
            return 1;

        default:
            break;
    }

    return 0;
}

#define xdf_img_sector  xdf_img_layout[current_xdft][!is_t0][sector]
#define xdf_disk_sector xdf_disk_layout[current_xdft][!is_t0][array_sector]

static int
interleave(int sector, int skew, int track_spt)
{
    const uint32_t add        = (track_spt & 1);
    const uint32_t adjust     = (track_spt >> 1);
    const uint32_t skewed_i   = (sector + skew) % track_spt;
    uint32_t       adjusted_r = (skewed_i >> 1) + 1;

    if (skewed_i & 1)
        adjusted_r += (adjust + add);

    return (int) adjusted_r;
}

/* Only the JX's 40-cylinder raw DD media leaves every other physical track blank. */
static int
img_is_pcjx_360(void *priv, const img_t *dev)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return fdd_is_pcjx_360(drv) && !dev->is_ioctl && !dev->is_cqm &&
           (!dev->disk_at_once || drv->folder_image) && !dev->base && (dev->tracks == 40) &&
           (dev->sides == 2) && ((dev->sectors == 8) || (dev->sectors == 9)) &&
           (dev->sector_size == 2);
}

/* A disk with 40 tracks in a drive with 80. */
static int
img_is_doublestep(fdd_drive_t *drv, const img_t *dev)
{
    return !dev->track_width && fdd_is_525(drv) && fdd_doublestep_40(drv);
}

static void
write_back(void *priv)
{
    fdd_drive_t *drv   = (fdd_drive_t *) priv;
    img_t *      dev   = (img_t *) drv->local;
    const int    ssize = 128 << ((int) dev->sector_size);

    if ((dev->track < 0) || (dev->track >= dev->tracks))
        return;

    if (drv->folder_image) {
        const size_t side_size = (size_t) dev->sectors * ssize;
        for (int side = 0; side < dev->sides; side++)
            memcpy(dev->disk_data + (dev->track * dev->sides + side) * side_size,
                   dev->track_data[side], side_size);
        return;
    }

    if (dev->is_ioctl) {
        for (int side = 0; side < dev->sides; side++) {
            for (int sector = 0; sector < dev->sectors; sector++) {
                floppy_ioctl_write_sector(dev->ioctl_drive, dev->track, side, sector + 1,
                                          &dev->track_data[side][sector * ssize]);
            }
        }
        return;
    }

    if (dev->fp == NULL)
        return;

    if (dev->disk_at_once)
        return;

    if (fseek(dev->fp, (off_t) dev->base +
                       (dev->track * dev->sectors * ssize * dev->sides),
              SEEK_SET) == -1) {
        img_log("IMG write_back(): Error seeking to the beginning of the file\n");
    }
    for (int side = 0; side < dev->sides; side++) {
        const int size = dev->sectors * ssize;
        if (fwrite(dev->track_data[side], 1, size, dev->fp) != size)
            fatal("IMG write_back(): Error writing data\n");
    }

    fflush(dev->fp);
}

static uint16_t
disk_flags(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    const img_t *dev = (img_t *) drv->local;

    return (dev->disk_flags);
}

static uint16_t
side_flags(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    const img_t *dev = (img_t *) drv->local;

    return (dev->track_flags);
}

static void
set_sector(void *priv, UNUSED(int side), UNUSED(uint8_t c), const uint8_t h,
           const uint8_t r, UNUSED(uint8_t n))
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    img_t *      dev = (img_t *) drv->local;

    dev->current_sector_pos_side = dev->sector_pos_side[h][r];
    dev->current_sector_pos      = dev->sector_pos[h][r];
}

static uint8_t
poll_read_data(void *priv, UNUSED(int side), const uint16_t pos)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    const img_t *dev = (img_t *) drv->local;

    if ((dev->current_sector_pos_side >= dev->sides) ||
        ((uint32_t) dev->current_sector_pos + pos >= sizeof(dev->track_data[0])))
        return 0xff;

    return (dev->track_data[dev->current_sector_pos_side][dev->current_sector_pos + pos]);
}

static void
poll_write_data(void *priv, UNUSED(int side), const uint16_t pos, const uint8_t data)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    img_t *      dev = (img_t *) drv->local;

    if ((dev->current_sector_pos_side >= dev->sides) ||
        ((uint32_t) dev->current_sector_pos + pos >= sizeof(dev->track_data[0])))
        return;

    dev->track_data[dev->current_sector_pos_side][dev->current_sector_pos + pos] = data;
}

static int
format_conditions(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    const img_t *dev = (img_t *) drv->local;

    const int    fmt_sectors = drv->xfer.format_sectors;
    const int    fmt_n       = drv->xfer.format_n;

    /* Allow bigger sector sizes because of HD_COPY. */
    int          temp = (fmt_sectors == 3) ||
                        (fmt_sectors == dev->sectors) ||
                        (fmt_sectors == (dev->sectors + 1));

    temp = temp && (fmt_n == dev->sector_size);
    temp = temp && (dev->xdf_type == 0);
    temp = temp && (dev->track >= 0) && (dev->track < dev->tracks);

    return temp;
}

static int
format_track(void *priv, const int side, const d86f_format_id_t *ids,
             uint16_t count, const uint8_t fill)
{
    fdd_drive_t *    drv = (fdd_drive_t *) priv;
    img_t *          dev = (img_t *) drv->local;
    uint8_t          seen[256][256] = { 0 };
    d86f_format_id_t temp_ids[64] = { 0 };

    if ((dev == NULL) || (side < 0) || (side >= dev->sides) ||
        (dev->track < 0) || (dev->track >= dev->tracks) || (dev->track >= 256))
        return 0;

    /* A 96 tpi drive has an extra track between two tracks of a 48 tpi disk.
       Some BIOSes format it as well, to erase what an 80-track format left
       there. The image has no place for it: keep the track before it. */
    if (img_is_doublestep(drv, dev) && (dev->physical_track & 1)) {
        img_seek(drv, dev->physical_track);
        return 1;
    }

    if ((count != dev->sectors) && (count != (dev->sectors + 1)))
        /* If count is 3, return OK - HD-COPY's data rate test format. */
        return (count == 3) ? 1 : 0;

    /*
     * A raw sector dump has nowhere to store CHRN fields.  Keep a faithful
     * in-memory layout while the image is mounted, and persist the sector
     * contents.  Reject layouts the fixed-size backing store cannot represent
     * instead of reporting a format that did not actually occur.
     */
    int i = 0;
    for (uint16_t sector = 0; sector < count; sector++) {
        const uint8_t h = ids[sector][1];
        const uint8_t r = ids[sector][2];

        /* Ignore sectors with ID equal to 0 or (count + 1). */
        if ((r == 0) || (r == (dev->sectors + 1)))
            continue;

        memcpy(temp_ids[i], ids[sector], sizeof(d86f_format_id_t));

        if ((ids[sector][3] != dev->sector_size) || seen[h][r])
            return 0;
        seen[h][r] = 1;

        i++;
    }

    /* Are there enough matching sector ID's left? */
    if (i != dev->sectors)
        return 0;

    count = MIN(count, dev->sectors);

    const int ssize = 128 << dev->sector_size;
    memcpy(dev->formatted_sector_ids[dev->track][side], temp_ids,
           count * sizeof(d86f_format_id_t));
    dev->formatted_sector_count[dev->track][side] = count;

    for (uint16_t sector = 0; sector < count; sector++)
        memset(&dev->track_data[side][sector * ssize], fill, ssize);

    write_back(drv);
    img_seek(drv, dev->physical_track);
    return 1;
}

static void
img_seek(void *priv, int track)
{
    fdd_drive_t *drv   = (fdd_drive_t *) priv;
    img_t       *dev   = (img_t *) drv->local;
    uint8_t      id[4] = { 0, 0, 0, 0 };
    int      side;
    int      sector;
    int      current_pos;
    int      buf_pos;

    if (dev == NULL)
        return;

    const int current_xdft = dev->xdf_type - 1;
    int       ssize        = 128 << ((int) dev->sector_size);

    if (dev->fp == NULL && !dev->is_ioctl && !drv->folder_image)
        return;

    const int pcjx_360     = img_is_pcjx_360(drv, dev);

    dev->physical_track = track;
    if (pcjx_360)
        track = ((track >= 0) && (track <= 78) && !(track & 1)) ? track / 2 : -1;
    else if ((track >= 0) && img_is_doublestep(drv, dev))
        track /= 2;

    dev->track = track;
    d86f_set_cur_track(drv, pcjx_360 ? dev->physical_track : track);

    /* Retire both the flux and turbo views before any early return or I/O. */
    d86f_reset_index_hole_pos(drv, 0);
    d86f_reset_index_hole_pos(drv, 1);
    d86f_destroy_linked_lists(drv, 0);
    d86f_destroy_linked_lists(drv, 1);
    d86f_zero_track(drv);
    memset(dev->sector_pos_side, 0xff, sizeof(dev->sector_pos_side));
    memset(dev->sector_pos, 0, sizeof(dev->sector_pos));
    memset(dev->first_sector_id, 0, sizeof(dev->first_sector_id));
    dev->current_sector_pos_side = 0xff;
    dev->current_sector_pos = 0;

    if ((track < 0) || (track >= dev->tracks))
        return;

    const int is_t0        = (track == 0) ? 1 : 0;

    if (dev->is_ioctl) {
        for (side = 0; side < dev->sides; side++) {
            for (sector = 0; sector < dev->sectors; sector++) {
                if (!floppy_ioctl_read_sector(dev->ioctl_drive, track, side, sector + 1,
                                              &dev->track_data[side][sector * ssize]))
                    /* initialize with 0xf6 as per INT 0x1e Disk Parameter Table */
                    memset(&dev->track_data[side][sector * ssize], 0xf6, ssize);
            }
        }
    } else if (!dev->disk_at_once) {
        if (fseek(dev->fp, (off_t) dev->base +
                           (track * dev->sectors * ssize * dev->sides), SEEK_SET) == -1)
            fatal("img_seek): Error seeking\n");

        for (side = 0; side < dev->sides; side++) {
            const int read_bytes = (int) fread(dev->track_data[side], 1,
                                               (size_t) dev->sectors * ssize, dev->fp);
            if (read_bytes < (dev->sectors * ssize))
                /* initialize with 0xf6 as per INT 0x1e Disk Parameter Table */
                memset(dev->track_data[side] + read_bytes, 0xf6,
                       (dev->sectors * ssize) - read_bytes);
        }
    } else {
        for (side = 0; side < dev->sides; side++) {
            const uint32_t cur_pos = (track * dev->sectors * ssize * dev->sides) +
                                     (side * dev->sectors * ssize);
            memcpy(dev->track_data[side], dev->disk_data + cur_pos,
                   (size_t) dev->sectors * ssize);
        }
    }

    if (!dev->xdf_type || dev->is_cqm) {
        for (side = 0; side < dev->sides; side++) {
            const uint16_t formatted_count =
                ((track >= 0) && (track < 256))
                    ? dev->formatted_sector_count[track][side]
                    : 0;

            current_pos = d86f_prepare_pretrack(drv, side, 0);

            for (sector = 0; sector < dev->sectors; sector++) {
                int sr;

                if (formatted_count == dev->sectors) {
                    memcpy(id, dev->formatted_sector_ids[track][side][sector],
                           sizeof(d86f_format_id_t));
                    sr = id[2];
                } else if (dev->is_cqm) {
                    if (dev->interleave)
                        sr = interleave(sector, dev->skew, dev->sectors);
                    else {
                        sr = sector + 1;
                        sr += dev->skew;
                        if (sr > dev->sectors)
                            sr -= dev->sectors;
                    }
                } else {
                    if (dev->gap3_size < 68)
                        sr = interleave(sector, 1, dev->sectors);
                    else
                        sr = dev->dmf ? (dmf_r[sector]) : (sector + 1);
                }
                if (formatted_count != dev->sectors) {
                    id[0] = track;
                    id[1] = side;
                    id[2] = sr;
                    id[3] = dev->sector_size;
                }

                buf_pos = ((formatted_count == dev->sectors) ? sector : (sr - 1)) * ssize;
                dev->sector_pos_side[id[1]][id[2]] = side;
                dev->sector_pos[id[1]][id[2]]      = buf_pos;
                current_pos = d86f_prepare_sector(
                    drv, side, current_pos, id,
                    &dev->track_data[side][buf_pos], ssize,
                    dev->gap2_size, dev->gap3_size, 0);

                if (sector == 0) {
                    memcpy(dev->first_sector_id[side], id, sizeof(id));
                    d86f_initialize_last_sector_id(drv, id[0], id[1], id[2], id[3]);
                }
            }
        }
    } else {
        int       img_pos = 0;
        int       sside   = 0;
        const int total   = dev->sectors;

        /* Pass 1, get sector positions in the image. */
        for (sector = 0; sector < xdf_logical_sectors[current_xdft][!is_t0]; sector++) {
            if (is_t0) {
                img_pos = (sector % total) << 9;
                sside   = (sector >= total) ? 1 : 0;
            }

            if (xdf_img_sector.word) {
                dev->sector_pos_side[xdf_img_sector.id.h][xdf_img_sector.id.r] = sside;
                dev->sector_pos[xdf_img_sector.id.h][xdf_img_sector.id.r]      = img_pos;
            }

            if (!is_t0) {
                img_pos += (128 << (xdf_img_sector.id.r & 7));
                if (img_pos >= (total << 9))
                    sside = 1;
                img_pos %= (total << 9);
            }
        }

        /* Pass 2, prepare the actual track. */
        for (side = 0; side < dev->sides; side++) {
            current_pos = d86f_prepare_pretrack(drv, side, 0);

            for (sector = 0; sector < xdf_physical_sectors[current_xdft][!is_t0]; sector++) {
                const int array_sector = (side * xdf_physical_sectors[current_xdft][!is_t0]) +
                                         sector;
                const int buf_side     = dev->sector_pos_side[xdf_disk_sector.id.h][xdf_disk_sector.id.r];
                buf_pos                = dev->sector_pos[xdf_disk_sector.id.h][xdf_disk_sector.id.r];

                id[0] = track;
                id[1] = xdf_disk_sector.id.h;
                id[2] = xdf_disk_sector.id.r;

                if (is_t0) {
                    id[3]       = 2;
                    current_pos = d86f_prepare_sector(drv, side, current_pos, id,
                                                      &dev->track_data[buf_side][buf_pos],
                                                      ssize, dev->gap2_size,
                                                      xdf_gap3_sizes[current_xdft][0],
                                                      0);
                } else {
                    id[3]       = id[2] & 7;
                    ssize       = (128 << id[3]);
                    current_pos = d86f_prepare_sector(drv, side,
                                                      xdf_trackx_spos[current_xdft][array_sector],
                                                      id,
                                                      &dev->track_data[buf_side][buf_pos],
                                                      ssize, dev->gap2_size,
                                                      xdf_gap3_sizes[current_xdft][1],
                                                      0);
                }

                if (sector == 0)
                    d86f_initialize_last_sector_id(drv, id[0], id[1], id[2], id[3]);
            }
        }
    }
}

static void
img_readaddress(void *priv, const int side, const int density)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    const img_t *dev = (img_t *) drv->local;

    /*
     * The common turbo engine returns its saved ID rather than scanning flux.
     * Supply the selected side's real ID, and never reuse it on a blank track.
     */
    if (fdd_get_turbo(drv) && fdd_is_pcjx_360(drv) && !dev->xdf_type) {
        if ((dev->track < 0) || (dev->track >= dev->tracks) ||
            (side < 0) || (side >= dev->sides)) {
            drv->ctrl->noidam(drv->ctrl_priv);
            return;
        }
        const uint8_t *id = dev->first_sector_id[side];
        d86f_initialize_last_sector_id(drv, id[0], id[1], id[2], id[3]);
    }
    d86f_readaddress(drv, side, density);
}

int
is_divisible(const uint16_t total, const uint8_t what)
{
    int ret = 0;

    if ((total != 0) && (what != 0))
        ret = ((total % what) == 0);

    return ret;
}

void
img_load(void *priv, char *fn)
{
    fdd_drive_t *drv         = (fdd_drive_t *) priv;
    uint8_t      rep_byte    = 0;
    uint8_t      run         = 0;
    uint8_t      real_run    = 0;
    uint16_t     comment_len = 0;
    uint16_t     track_bytes = 0;
    int16_t      block_len   = 0;
    uint32_t     cur_pos     = 0;
    int          temp_rate   = 0;
    int          guess       = 0;
    uint8_t      cqm         = 0;
    uint8_t      fdf         = 0;
    uint8_t      fdi         = 0;
    uint8_t      ddi         = 0;
    uint16_t     bpb_bps;
    uint16_t     bpb_total;
    uint8_t      bpb_sectors;
    uint8_t      bpb_sides;
    uint8_t *    bpos;
    uint8_t *    literal;
    img_t   *    dev;
    int          size;

    ext = path_get_extension(fn);

    d86f_unregister(drv);

    drv->writeprot = 0;

    /* Allocate a drive block. */
    dev = (img_t *) calloc(1, sizeof(img_t));

    dev->fp = plat_fopen(fn, "rb+");
    if (dev->fp == NULL) {
        dev->fp = plat_fopen(fn, "rb");
        if (dev->fp == NULL) {
            free(dev);
            memset(drv->image_path, 0, sizeof(drv->image_path));
            return;
        }
        drv->writeprot = 1;
    }

    if (drv->read_only)
        drv->writeprot = 1;

    dev->interleave = dev->skew = 0;

    if (!strcasecmp(ext, "DDI")) {
        ddi       = 1;
        dev->base = 0x2400;
    } else {
        ddi       = 0;
        dev->base = 0;
    }

    if (!strcasecmp(ext, "FDI")) {
        /* This is a Japanese FDI image, so let's read the header */
        img_log("img_load(): File is a Japanese FDI image...\n");
        fseek(dev->fp, 0x10, SEEK_SET);
        (void) !fread(&bpb_bps, 1, 2, dev->fp);
        fseek(dev->fp, 0x0c, SEEK_SET);
        (void) !fread(&size, 1, 4, dev->fp);
        bpb_total = size / bpb_bps;
        fseek(dev->fp, 0x08, SEEK_SET);
        (void) !fread(&(dev->base), 1, 4, dev->fp);
        fseek(dev->fp, (off_t) dev->base + 0x15, SEEK_SET);
        fseek(dev->fp, 0x14, SEEK_SET);
        bpb_sectors = fgetc(dev->fp);
        fseek(dev->fp, 0x18, SEEK_SET);
        bpb_sides = fgetc(dev->fp);
        fseek(dev->fp, (off_t) dev->base, SEEK_SET);
        first_byte = fgetc(dev->fp);

        fdi               = 1;
        cqm               = 0;
        dev->disk_at_once = 0;
        fdf               = 0;
    } else {
        /* Read the first four bytes. */
        fseek(dev->fp, 0x00, SEEK_SET);
        first_byte = fgetc(dev->fp);
        fseek(dev->fp, 0x01, SEEK_SET);
        second_byte = fgetc(dev->fp);
        fseek(dev->fp, 0x02, SEEK_SET);
        third_byte = fgetc(dev->fp);
        fseek(dev->fp, 0x03, SEEK_SET);
        fourth_byte = fgetc(dev->fp);

        if ((first_byte == 0x1a) && (second_byte == 'F') && (third_byte == 'D') && (fourth_byte == 'F')) {
            /* This is an FDF image. */
            img_log("img_load(): File is a FDF image...\n");
            drv->writeprot = 1;
            fclose(dev->fp);
            dev->fp = plat_fopen(fn, "rb");

            fdf               = 1;
            cqm               = 0;
            dev->disk_at_once = 1;

            fseek(dev->fp, 0x50, SEEK_SET);
            (void) !fread(&dev->tracks, 1, 4, dev->fp);

            /* Decode the entire file - pass 1, no write to buffer, determine length. */
            fseek(dev->fp, 0x80, SEEK_SET);
            size        = 0;
            track_bytes = 0;
            while (!feof(dev->fp)) {
                if (!track_bytes) {
                    /* Skip first 3 bytes - their meaning is unknown to us but could be a checksum. */
                    first_byte = fgetc(dev->fp);
                    (void) !fread(&track_bytes, 1, 2, dev->fp);
                    img_log("Block header: %02X %04X ", first_byte, track_bytes);
                    /* Read the length of encoded data block. */
                    (void) !fread(&track_bytes, 1, 2, dev->fp);
                    img_log("%04X\n", track_bytes);
                }

                if (feof(dev->fp))
                    break;

                if (first_byte == 0xFF)
                    break;

                if (first_byte) {
                    run = fgetc(dev->fp);

                    /*
                       I *HAVE* to read something because fseek tries to be smart and never
                       hits EOF, causing an infinite loop.
                     */
                    track_bytes--;

                    if (run & 0x80) {
                        /* Repeat. */
                        track_bytes--;
                        (void) !fgetc(dev->fp);
                    } else {
                        /* Literal. */
                        track_bytes -= (run & 0x7f);
                        literal = (uint8_t *) calloc(1, run & 0x7f);
                        (void) !fread(literal, 1, (run & 0x7f), dev->fp);
                        free(literal);
                    }
                    size += (run & 0x7f);
                    if (!track_bytes)
                        size -= fdf_suppress_final_byte;
                } else {
                    /* Literal block. */
                    size += (track_bytes - fdf_suppress_final_byte);
                    literal = (uint8_t *) calloc(1, track_bytes);
                    (void) !fread(literal, 1, track_bytes, dev->fp);
                    free(literal);
                    track_bytes = 0;
                }

                if (feof(dev->fp))
                    break;
            }

            /* Allocate the buffer. */
            dev->disk_data = (uint8_t *) calloc(1, size);

            /* Decode the entire file - pass 2, write to buffer. */
            fseek(dev->fp, 0x80, SEEK_SET);
            track_bytes = 0;
            bpos        = dev->disk_data;
            while (!feof(dev->fp)) {
                if (!track_bytes) {
                    /*
                       Skip first 3 bytes - their meaning is unknown to us but could be
                       a checksum.
                     */
                    first_byte = fgetc(dev->fp);
                    (void) !fread(&track_bytes, 1, 2, dev->fp);
                    img_log("Block header: %02X %04X ", first_byte, track_bytes);
                    /* Read the length of encoded data block. */
                    (void) !fread(&track_bytes, 1, 2, dev->fp);
                    img_log("%04X\n", track_bytes);
                }

                if (feof(dev->fp))
                    break;

                if (first_byte == 0xFF)
                    break;

                if (first_byte) {
                    run      = fgetc(dev->fp);
                    real_run = (run & 0x7f);

                    /* I *HAVE* to read something because fseek tries to be smart and never hits EOF, causing an infinite loop. */
                    track_bytes--;

                    if (run & 0x80) {
                        /* Repeat. */
                        track_bytes--;
                        if (!track_bytes)
                            real_run -= fdf_suppress_final_byte;
                        rep_byte = fgetc(dev->fp);
                        if (real_run)
                            memset(bpos, rep_byte, real_run);
                    } else {
                        /* Literal. */
                        track_bytes -= real_run;
                        literal = (uint8_t *) calloc(1, real_run);
                        (void) !fread(literal, 1, real_run, dev->fp);
                        if (!track_bytes)
                            real_run -= fdf_suppress_final_byte;
                        if (run & 0x7f)
                            memcpy(bpos, literal, real_run);
                        free(literal);
                    }
                    bpos += real_run;
                } else {
                    /* Literal block. */
                    literal = (uint8_t *) calloc(1, track_bytes);
                    (void) !fread(literal, 1, track_bytes, dev->fp);
                    memcpy(bpos, literal, track_bytes - fdf_suppress_final_byte);
                    free(literal);
                    bpos += (track_bytes - fdf_suppress_final_byte);
                    track_bytes = 0;
                }

                if (feof(dev->fp))
                    break;
            }

            first_byte = *dev->disk_data;

            bpb_bps     = *(uint16_t *) (dev->disk_data + 0x0b);
            bpb_total   = *(uint16_t *) (dev->disk_data + 0x13);
            bpb_sectors = *(dev->disk_data + 0x18);
            bpb_sides   = *(dev->disk_data + 0x1a);

            /* Jump ahead to determine the image's geometry. */
            goto jump_if_fdf;
        }

        if (((first_byte == 'C') && (second_byte == 'Q')) || ((first_byte == 'c') && (second_byte == 'q'))) {
            img_log("img_load(): File is a CopyQM image...\n");
            drv->writeprot = 1;
            fclose(dev->fp);
            dev->fp = plat_fopen(fn, "rb");

            fseek(dev->fp, 0x03, SEEK_SET);
            (void) !fread(&bpb_bps, 1, 2, dev->fp);
            fseek(dev->fp, 0x10, SEEK_SET);
            bpb_sectors = fgetc(dev->fp);
            fseek(dev->fp, 0x12, SEEK_SET);
            bpb_sides = fgetc(dev->fp);
            fseek(dev->fp, 0x5b, SEEK_SET);
            dev->tracks = fgetc(dev->fp);

            bpb_total = ((uint16_t) bpb_sectors) * ((uint16_t) bpb_sides) * dev->tracks;

            fseek(dev->fp, 0x74, SEEK_SET);
            dev->interleave = fgetc(dev->fp);
            fseek(dev->fp, 0x76, SEEK_SET);
            dev->skew = fgetc(dev->fp);

            dev->disk_data = (uint8_t *) calloc(((uint32_t) bpb_total), ((uint32_t) bpb_bps));
            memset(dev->disk_data, 0xf6, ((uint32_t) bpb_total) * ((uint32_t) bpb_bps));

            fseek(dev->fp, 0x6F, SEEK_SET);
            (void) !fread(&comment_len, 1, 2, dev->fp);

            fseek(dev->fp, -1, SEEK_END);
            size = ftell(dev->fp) + 1;

            fseek(dev->fp, 133 + comment_len, SEEK_SET);

            cur_pos = 0;

            while (!feof(dev->fp)) {
                (void) !fread(&block_len, 1, 2, dev->fp);

                if (!feof(dev->fp)) {
                    if (block_len < 0) {
                        rep_byte  = fgetc(dev->fp);
                        block_len = (int16_t) -block_len;
                        if ((cur_pos + block_len) > ((uint32_t) bpb_total) * ((uint32_t) bpb_bps)) {
                            block_len = (int16_t) (((uint32_t) bpb_total) *
                                                   ((uint32_t) bpb_bps) - cur_pos);
                            memset(dev->disk_data + cur_pos, rep_byte, block_len);
                            break;
                        } else {
                            memset(dev->disk_data + cur_pos, rep_byte, block_len);
                            cur_pos += block_len;
                        }
                    } else if (block_len > 0) {
                        if ((cur_pos + block_len) > ((uint32_t) bpb_total) *
                                                    ((uint32_t) bpb_bps)) {
                            block_len = (int16_t) (((uint32_t) bpb_total) *
                                                   ((uint32_t) bpb_bps) - cur_pos);
                            (void) !fread(dev->disk_data + cur_pos, 1, block_len, dev->fp);
                            break;
                        } else {
                            (void) !fread(dev->disk_data + cur_pos, 1, block_len, dev->fp);
                            cur_pos += block_len;
                        }
                    }
                }
            }
            img_log("Finished reading CopyQM image data\n");

            cqm               = 1;
            dev->disk_at_once = 1;
            fdf               = 0;
            first_byte        = *dev->disk_data;
        } else {
            dev->disk_at_once = 0;
            /* Read the BPB */
            if (ddi) {
                img_log("img_load(): File is a DDI image...\n");
                drv->writeprot = 1;
            } else
                img_log("img_load(): File is a raw image...\n");
            fseek(dev->fp, (off_t) dev->base + 0x0b, SEEK_SET);
            (void) !fread(&bpb_bps, 1, 2, dev->fp);
            fseek(dev->fp, (off_t) dev->base + 0x13, SEEK_SET);
            (void) !fread(&bpb_total, 1, 2, dev->fp);
            fseek(dev->fp, (off_t) dev->base + 0x18, SEEK_SET);
            bpb_sectors = fgetc(dev->fp);
            fseek(dev->fp, (off_t) dev->base + 0x1a, SEEK_SET);
            bpb_sides = fgetc(dev->fp);

            cqm = 0;
        }

        fseek(dev->fp, -1, SEEK_END);
        size = ftell(dev->fp) + 1;
        if (ddi)
            size -= 0x2400;

jump_if_fdf:
        if (!ddi)
            dev->base = 0;
        fdi = 0;
    }

    dev->sides       = 2;
    dev->sector_size = 2;

    img_log("BPB reports %i sides and %i bytes per sector (%i sectors total)\n",
            bpb_sides, bpb_bps, bpb_total);

    /* Invalid conditions: */
    guess = (bpb_sides < 1);                                /* Sides < 1;                                        */
    guess = guess || (bpb_sides > 2);                       /* Sides > 2;                                        */
    guess = guess || !bps_is_valid(bpb_bps);                /* Invalid number of bytes per sector;               */
    guess = guess || !first_byte_is_valid(first_byte);      /* Invalid first bytes;                              */
    guess = guess || !is_divisible(bpb_total, bpb_sectors); /* Total sectors not divisible by sectors per track; */
    guess = guess || !is_divisible(bpb_total, bpb_sides);   /* Total sectors not divisible by sides.             */
    guess = guess || !fdd_get_check_bpb(drv);
    guess = guess && !fdi;
    guess = guess && !cqm;
    if (guess) {
        /*
         * The BPB is giving us a wacky number of sides and/or bytes
         * per sector, therefore it is most probably not a BPB at all,
         * so we have to guess the parameters from file size.
         */
        if (size <= (160 * 1024)) {
            dev->sectors = 8;
            dev->tracks  = 40;
            dev->sides   = 1;
        } else if (size <= (180 * 1024)) {
            dev->sectors = 9;
            dev->tracks  = 40;
            dev->sides   = 1;
        } else if (size <= (315 * 1024)) {
            dev->sectors = 9;
            dev->tracks  = 70;
            dev->sides   = 1;
        } else if (size <= (320 * 1024)) {
            dev->sectors = 8;
            dev->tracks  = 40;
        } else if (size <= (360 * 1024)) { /*DD 360K*/
            dev->sectors = 9;
            dev->tracks  = 40;
        } else if (size <= (400 * 1024)) { /*DEC RX50*/
            dev->sectors = 10;
            dev->tracks  = 80;
            dev->sides   = 1;
        } else if (size <= (640 * 1024)) { /*DD 640K*/
            dev->sectors = 8;
            dev->tracks  = 80;
        } else if (size <= (648 * 1024)) {
            dev->sectors = 8;
            dev->tracks  = 81;
        } else if (size <= (656 * 1024)) {
            dev->sectors = 8;
            dev->tracks  = 82;
        } else if (size <= (664 * 1024)) {
            dev->sectors = 8;
            dev->tracks  = 83;
        } else if (size <= (672 * 1024)) {
            dev->sectors = 8;
            dev->tracks  = 84;
        } else if (size <= (720 * 1024)) {
            dev->sectors = 9;
            dev->tracks  = 80;
        } else if (size <= (729 * 1024)) {
            dev->sectors = 9;
            dev->tracks  = 81;
        } else if (size <= (738 * 1024)) {
            dev->sectors = 9;
            dev->tracks  = 82;
        } else if (size <= (747 * 1024)) {
            dev->sectors = 9;
            dev->tracks  = 83;
        } else if (size <= (756 * 1024)) {
            dev->sectors = 9;
            dev->tracks  = 84;
        } else if (size <= (800 * 1024)) { /*DD*/
            dev->sectors = 10;
            dev->tracks  = 80;
        } else if (size <= (810 * 1024)) {
            dev->sectors = 10;
            dev->tracks  = 81;
        } else if (size <= (820 * 1024)) {
            dev->sectors = 10;
            dev->tracks  = 82;
        } else if (size <= (830 * 1024)) {
            dev->sectors = 10;
            dev->tracks  = 83;
        } else if (size <= (840 * 1024)) {
            dev->sectors = 10;
            dev->tracks  = 84;
        } else if (size <= (880 * 1024)) { /*DD*/
            dev->sectors = 11;
            dev->tracks  = 80;
        } else if (size <= (960 * 1024)) { /*DD*/
            dev->sectors = 12;
            dev->tracks  = 80;
        } else if (size <= (1040 * 1024)) { /*DD*/
            dev->sectors = 13;
            dev->tracks  = 80;
        } else if (size <= (1120 * 1024)) { /*DD*/
            dev->sectors = 14;
            dev->tracks  = 80;
        } else if (size <= 1228800) { /*HD 1.2MB*/
            dev->sectors = 15;
            dev->tracks  = 80;
        } else if (size <= 1261568) { /*HD 1.25MB Japanese*/
            dev->sectors     = 8;
            dev->tracks      = 77;
            dev->sector_size = 3;
        } else if (size <= 1310720) { /*HD 1.3MB*/
            dev->sectors = 16;
            dev->tracks  = 80;
        } else if (size <= (1360 * 1024)) { /*HD 1.36MB*/
            dev->sectors = 17;
            dev->tracks  = 80;
        } else if (size <= (1377 * 1024)) {
            dev->sectors = 17;
            dev->tracks  = 81;
        } else if (size <= (1394 * 1024)) {
            dev->sectors = 17;
            dev->tracks  = 82;
        } else if (size <= (1411 * 1024)) {
            dev->sectors = 17;
            dev->tracks  = 83;
        } else if (size <= (1428 * 1024)) {
            dev->sectors = 17;
            dev->tracks  = 84;
        } else if (size <= (1440 * 1024)) { /*HD 1.44MB*/
            dev->sectors = 18;
            dev->tracks  = 80;
        } else if (size <= (1458 * 1024)) {
            dev->sectors = 18;
            dev->tracks  = 81;
        } else if (size <= (1476 * 1024)) {
            dev->sectors = 18;
            dev->tracks  = 82;
        } else if (size <= (1494 * 1024)) {
            dev->sectors = 18;
            dev->tracks  = 83;
        } else if (size <= (1512 * 1024)) {
            dev->sectors = 18;
            dev->tracks  = 84;
        } else if (size <= (1520 * 1024)) { /*HD*/
            dev->sectors = 19;
            dev->tracks  = 80;
        } else if (size <= (1600 * 1024)) { /*HD 1024 sector*/
#ifdef SYNTH_FORMAT
            dev->sectors     = 10;
            dev->sector_size = 3;
#else
            /* Prefer 20 512-byte sectors per track, used by the OpenStep 4.0 Pre-Release 1 boot disk. */
            dev->sectors     = 20;
#endif
            dev->tracks      = 80;
        } else if (size <= (1620 * 1024)) {
            dev->sectors = 20;
            dev->tracks  = 81;
        } else if (size <= (1640 * 1024)) {
            dev->sectors = 20;
            dev->tracks  = 82;
        } else if (size <= (1660 * 1024)) {
            dev->sectors = 20;
            dev->tracks  = 83;
        } else if (size <= (1680 * 1024)) { /*DMF (Windows 95) */
            dev->sectors = 21;
            dev->tracks  = 80;
        } else if (size <= (1701 * 1024)) {
            dev->sectors = 21;
            dev->tracks  = 81;
        } else if (size <= (1722 * 1024)) {
            dev->sectors = 21;
            dev->tracks  = 82;
        } else if (size <= (1743 * 1024)) {
            dev->sectors = 21;
            dev->tracks  = 83;
        } else if (size <= (1760 * 1024)) { /*HD 1024 sector*/
#ifdef SYNTH_FORMAT
            dev->sectors     = 11;
            dev->sector_size = 3;
#else
            /* Prefer 22 512-byte sectors per track. */
            dev->sectors     = 22;
#endif
            dev->tracks      = 80;
        } else if (size <= (1764 * 1024)) {
            dev->sectors = 21;
            dev->tracks  = 84;
        } else if (size == 1884160) { /*XDF (OS/2 Warp)*/
            dev->sectors = 23;
            dev->tracks  = 80;
        } else if (size <= 2949120) { /*ED*/
            dev->sectors = 36;
            dev->tracks  = 80;
        } else if (size <= 3194880) { /*ED*/
            dev->sectors = 39;
            dev->tracks  = 80;
        } else if (size <= 3276800) { /*ED*/
            dev->sectors = 40;
            dev->tracks  = 80;
        } else if (size <= 3358720) { /*ED, maximum possible size*/
            dev->sectors = 41;
            dev->tracks  = 80;
        } else if (size <= 3440640) { /*ED, maximum possible size*/
            dev->sectors = 42;
            dev->tracks  = 80;
#if 0
        } else if (size <= 3440640) { /*ED 1024 sector*/
            dev->sectors = 21;
            dev->tracks = 80;
            dev->sector_size = 3;
#endif
        } else if (size <= 3604480) { /*ED 1024 sector*/
            dev->sectors     = 22;
            dev->tracks      = 80;
            dev->sector_size = 3;
        } else if (size <= 3610624) { /*ED, maximum possible size*/
            dev->sectors = 41;
            dev->tracks  = 86;
        } else if (size <= 3698688) { /*ED, maximum possible size*/
            dev->sectors = 42;
            dev->tracks  = 86;
        } else {
            img_log("Image is bigger than can fit on an ED floppy, ejecting...\n");
            fclose(dev->fp);
            free(dev);
            memset(drv->image_path, 0, sizeof(drv->image_path));
            return;
        }

        bpb_total = size >> (dev->sector_size + 7);
    } else {
        /* The BPB readings appear to be valid, so let's set the values. */
        if (fdi) {
            /*
               The image is a Japanese FDI, therefore we read the number of tracks from
               the header.
             */
            if (fseek(dev->fp, 0x1C, SEEK_SET) == -1)
                fatal("Japanese FDI: Failed when seeking to 0x1C\n");
            (void) !fread(&(dev->tracks), 1, 4, dev->fp);
        } else {
            if (!cqm && !fdf) {
                /*
                   Number of tracks = number of total sectors divided by sides times
                   sectors per track.
                 */
                dev->tracks = (int) (((uint32_t) bpb_total) /
                                     (((uint32_t) bpb_sides) * ((uint32_t) bpb_sectors)));
            }
        }

        /* The rest we just set directly from the BPB. */
        dev->sectors = bpb_sectors;
        dev->sides   = bpb_sides;

        /* The sector size. */
        dev->sector_size = sector_size_code(bpb_bps);

        temp_rate = 0xff;
    }

    for (uint8_t i = 0; i < 6; i++) {
        if ((dev->sectors >= 15) && (dev->sectors <= 17) &&
            (maximum_sectors[dev->sector_size][i] == 17) &&
            !fdd_is_525(drv) && !fdd_supports_360_rpm(drv))
            continue;
        if (((dev->sectors >= 15) && (dev->sectors <= 17) &&
             (maximum_sectors[dev->sector_size][i] == 22) &&
             !fdd_is_525(drv) && !fdd_supports_360_rpm(drv)) ||
            ((dev->sectors == 18) && (maximum_sectors[dev->sector_size][i] == 17) &&
             fdd_is_525(drv)) ||
            (dev->sectors <= maximum_sectors[dev->sector_size][i]) || (dev->sectors == xdf_sectors[dev->sector_size][i])) {
            bit_rate_300    = bit_rates_300[i];
            temp_rate       = rates[i];
            dev->disk_flags = holes[i] << 1;
            dev->xdf_type   = (dev->sectors == xdf_sectors[dev->sector_size][i]) ? xdf_types[dev->sector_size][i] : 0;
            if ((bit_rate_300 == 500.0) && (dev->sectors == 21) && (dev->sector_size == 2) && (dev->tracks >= 80) &&
                 (dev->tracks <= 82) && (dev->sides == 2))
                /* This is a DMF floppy, set the flag so we know to interleave the sectors. */
                dev->dmf = 1;
            else {
                if ((bit_rate_300 == 500.0) && (dev->sectors == 22) && (dev->sector_size == 2) && (dev->tracks >= 80) && (dev->tracks <= 82) && (dev->sides == 2)) {
                    /* This is marked specially because of the track flag (a RPM slow down is needed). */
                    dev->interleave = 2;
                }
                dev->dmf = 0;
            }

            img_log("Image parameters: bit rate 300: %f, temporary rate: %i, hole: %i, DMF: %i, XDF type: %i\n", bit_rate_300, temp_rate, dev->disk_flags >> 1, dev->dmf, dev->xdf_type);
            break;
        }
    }

    if (temp_rate == 0xff) {
        img_log("Image is bigger than can fit on an ED floppy, ejecting...\n");
        fclose(dev->fp);
        free(dev);
        memset(drv->image_path, 0, sizeof(drv->image_path));
        return;
    }

    dev->gap2_size = (temp_rate == 3) ? 41 : 22;
    if (dev->dmf)
        dev->gap3_size = 8;
    else {
        if (dev->sectors == -1)
            dev->gap3_size = 8;
        else
            dev->gap3_size = gap3_sizes[temp_rate][dev->sector_size][dev->sectors];
    }
    if (!dev->gap3_size) {
        img_log("ERROR: Floppy image of unknown format was inserted into drive %c:!\n", drive + 0x41);
        fclose(dev->fp);
        free(dev);
        memset(drv->image_path, 0, sizeof(drv->image_path));
        return;
    }

    dev->track_width = 0;
    if (dev->tracks > 43)
        dev->track_width = 1; /* If the image has more than 43 tracks, then the tracks are thin (96 tpi). */
    if (dev->sides == 2)
        dev->disk_flags |= 8; /* If the has 2 sides, mark it as such. */
    if (dev->interleave == 2) {
        dev->interleave = 1;
        dev->disk_flags |= 0x60;
    }

    dev->track_flags = 0x08;           /* IMG files are always assumed to be MFM-encoded. */
    dev->track_flags |= temp_rate & 3; /* Data rate. */
    if (temp_rate & 4)
        dev->track_flags |= 0x20; /* RPM. */

    dev->is_cqm = cqm;

    img_log("Disk flags: %i, track flags: %i\n",
            dev->disk_flags, dev->track_flags);

    img_attach(drv, dev);
}

int
img_load_ram(void *priv, uint8_t *data, const disk_size_t *format)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    img_t *dev = (img_t *) calloc(1, sizeof(img_t));
    if (dev == NULL)
        return 0;

    dev->disk_data    = data;
    dev->disk_at_once = 1;
    dev->tracks       = format->tracks;
    dev->sides        = format->sides;
    dev->sectors      = format->sectors;
    dev->sector_size  = format->sector_len;
    dev->track_width  = format->tracks > 43;
    dev->disk_flags   = (format->hole << 1) | ((format->sides - 1) << 3);
    dev->track_flags  = format->data_rate | (format->encoding << 3) | (format->rpm << 5);
    dev->gap2_size    = format->data_rate == 3 ? 41 : 22;
    dev->gap3_size    = gap3_sizes[format->rpm ? 4 : format->data_rate][format->sector_len][format->sectors];

    drv->folder_image = 1;
    drv->writeprot    = drv->read_only;
    img_attach(drv, dev);
    return 1;
}

static void
img_attach(fdd_drive_t *drv, img_t *dev)
{
    drv->local = dev;

    /* Attach this format to the D86F engine. */
    drv->d86f_handler.disk_flags        = disk_flags;
    drv->d86f_handler.side_flags        = side_flags;
    drv->d86f_handler.writeback         = write_back;
    drv->d86f_handler.set_sector        = set_sector;
    drv->d86f_handler.format_track      = format_track;
    drv->d86f_handler.read_data         = poll_read_data;
    drv->d86f_handler.write_data        = poll_write_data;
    drv->d86f_handler.format_conditions = format_conditions;
    drv->d86f_handler.extra_bit_cells   = null_extra_bit_cells;
    drv->d86f_handler.encoded_data      = common_encoded_data;
    drv->d86f_handler.read_revolution   = common_read_revolution;
    drv->d86f_handler.index_hole_pos    = null_index_hole_pos;
    drv->d86f_handler.get_raw_size      = common_get_raw_size;
    drv->d86f_handler.check_crc         = 1;
    d86f_set_version(drv, 0x0063);

    d86f_common_handlers(drv);

    const fdd_format_t ops = {
        .seek        = img_seek,
        .readaddress = img_readaddress
    };

    fdd_format_set(drv, &ops);
}

void
img_close(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    img_t *      dev = (img_t *) drv->local;

    if (dev == NULL)
        return;

    d86f_unregister(drv);

    if (dev->is_ioctl) {
        floppy_ioctl_close(dev->ioctl_drive);
    } else if (dev->fp != NULL) {
        fclose(dev->fp);
        dev->fp = NULL;
    }

    if (dev->disk_data != NULL)
        free(dev->disk_data);

    /* Release the memory. */
    free(dev);

    drv->local = NULL;
}

/* Load a raw floppy device (support for ioctl:// path) */
void
img_load_raw_device(void *priv, const char *device_path)
{
    fdd_drive_t *drv       = (fdd_drive_t *) priv;
    int          temp_rate = 0;
    int          tracks;
    int          sides;
    int          sectors;

    d86f_unregister(drv);
    drv->writeprot = 0;

    fdd_set_host_device(drv, device_path);
    if (!floppy_ioctl_open(drv, &tracks, &sides, &sectors, &temp_rate)) {
        memset(drv->image_path, 0, sizeof(drv->image_path));
        return;
    }

    img_t *      dev       = (img_t *) calloc(1, sizeof(img_t));
    if (dev == NULL) {
        floppy_ioctl_close(drv);
        memset(drv->image_path, 0, sizeof(drv->image_path));
        return;
    }

    *dev = (img_t) {
        .fp          = NULL,
        .is_ioctl    = 1,
        .ioctl_drive = drv,
        .sector_size = 2,  /* 512 bytes */
        .tracks      = tracks,
        .sides       = sides,
        .sectors     = sectors
    };

    if (drv->read_only)
        drv->writeprot = 1;

    /* Find the correct disk flags */
    dev->disk_flags = 0;
    for (uint8_t i = 0; i < 6; i++) {
        if (dev->sectors <= maximum_sectors[dev->sector_size][i]) {
            dev->disk_flags = holes[i] << 1;  /* Set hole type in bits 1-2 */
            temp_rate = rates[i];
            break;
        }
    }
    if (dev->sides == 2)  /* Double-sided */
        dev->disk_flags |= 8;

    /* Set track width */
    dev->track_width = 0;
    if (dev->tracks > 43)
        dev->track_width = 1;  /* 96 tpi (thin tracks) */

    /* Set gap sizes */
    dev->gap2_size = (temp_rate == 3) ? 41 : 22;
    dev->gap3_size = gap3_sizes[temp_rate][dev->sector_size][dev->sectors];

    /* Set track flags */
    dev->track_flags = 0x08;           /* MFM encoded */
    dev->track_flags |= temp_rate & 3; /* Data rate */
    if (temp_rate & 4)
        dev->track_flags |= 0x20;      /* RPM */

    /* Set up the drive unit */
    drv->local = dev;

    drv->d86f_handler = (d86f_handler_t) {
        .disk_flags        = disk_flags,
        .side_flags        = side_flags,
        .writeback         = write_back,
        .set_sector        = set_sector,
        .format_track      = format_track,
        .read_data         = poll_read_data,
        .write_data        = poll_write_data,
        .format_conditions = format_conditions,
        .extra_bit_cells   = null_extra_bit_cells,
        .encoded_data      = common_encoded_data,
        .read_revolution   = common_read_revolution,
        .index_hole_pos    = null_index_hole_pos,
        .get_raw_size      = common_get_raw_size,
        .check_crc         = 1
    };
    d86f_set_version(drv, 0x0063);

    d86f_common_handlers(drv);

    const fdd_format_t ops = {
        .seek        = img_seek,
        .readaddress = img_readaddress
    };

    fdd_format_set(drv, &ops);

    drv->local = NULL;
}
