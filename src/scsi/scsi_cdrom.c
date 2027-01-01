/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the CD-ROM drive with SCSI(-like)
 *          commands, for both ATAPI and SCSI usage.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Nat Portillo, <claunia@claunia.com>
 *
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2025 Nat Portillo.
 */
#include <inttypes.h>
#include <math.h>
#ifdef ENABLE_SCSI_CDROM_LOG
#include <stdarg.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/cdrom.h>
#include <86box/device.h>
#include <86box/log.h>
#include <86box/machine.h>
#include <86box/nvr.h>
#include <86box/plat.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/scsi_cdrom.h>
#include <86box/scsi_pd.h>
#include <86box/ui.h>

#define IDE_ATAPI_IS_EARLY             id->sc->pad0

#pragma pack(push, 1)
typedef struct gesn_cdb_t {
    uint8_t  opcode;
    uint8_t  polled;
    uint8_t  reserved2[2];
    uint8_t  class;
    uint8_t  reserved3[2];
    uint16_t len;
    uint8_t  control;
} gesn_cdb_t;

typedef struct gesn_event_header_t {
    uint16_t len;
    uint8_t  notification_class;
    uint8_t  supported_events;
} gesn_event_header_t;
#pragma pack(pop)

// clang-format off
/*
   Table of all SCSI commands and their flags, needed for the new disc change /
   not ready handler.
 */
uint8_t scsi_cdrom_command_flags[0x100] = {
    [0x00]          = IMPLEMENTED | CHECK_READY,
    [0x01]          = IMPLEMENTED | ALLOW_UA | SCSI_ONLY,
    [0x03]          = IMPLEMENTED | ALLOW_UA,
    [0x04]          = IMPLEMENTED | CHECK_READY,
    [0x08]          = IMPLEMENTED | CHECK_READY,
    [0x0a]          = IMPLEMENTED | CHECK_READY,
    [0x0b]          = IMPLEMENTED | CHECK_READY,
    [0x0d]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0x12]          = IMPLEMENTED | ALLOW_UA,
    [0x13]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0x15]          = IMPLEMENTED,
    [0x1a]          = IMPLEMENTED,
    [0x1b]          = IMPLEMENTED | CHECK_READY,
    [0x1e]          = IMPLEMENTED | CHECK_READY,
    [0x22]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0x23]          = IMPLEMENTED | CHECK_READY,
    [0x25]          = IMPLEMENTED | CHECK_READY,
    [0x26]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0x28]          = IMPLEMENTED | CHECK_READY,
    [0x2a]          = IMPLEMENTED | CHECK_READY,
    [0x2b]          = IMPLEMENTED | CHECK_READY,
    [0x2e]          = IMPLEMENTED | CHECK_READY,
    [0x2f]          = IMPLEMENTED | CHECK_READY,
    [0x35]          = IMPLEMENTED | CHECK_READY,
    [0x42]          = IMPLEMENTED | CHECK_READY,
    /*
       Read TOC/PMA/ATIP - can get through UNIT_ATTENTION, per VIDE-CDD.SYS.

       NOTE: The ATAPI reference says otherwise, but I think this is a question of
             interpreting things right - the UNIT ATTENTION condition we have here
             is a tradition from not ready to ready, by definition the drive
             eventually becomes ready, make the condition go away.
     */
    [0x43 ... 0x45] = IMPLEMENTED | CHECK_READY,
    [0x46]          = IMPLEMENTED | ALLOW_UA,
    [0x47 ... 0x49] = IMPLEMENTED | CHECK_READY,
    [0x4a]          = IMPLEMENTED | ALLOW_UA,
    [0x4b]          = IMPLEMENTED | CHECK_READY,
    [0x4e]          = IMPLEMENTED | CHECK_READY,
    [0x51 ... 0x54] = IMPLEMENTED | CHECK_READY,
    [0x55]          = IMPLEMENTED,
    [0x58]          = IMPLEMENTED | CHECK_READY,
    [0x5a]          = IMPLEMENTED,
    [0x5b]          = IMPLEMENTED | CHECK_READY,
    [0x5c]          = IMPLEMENTED | CHECK_READY,
    [0x5d]          = IMPLEMENTED | CHECK_READY,
    [0xa1]          = IMPLEMENTED | CHECK_READY,
    [0xa5]          = IMPLEMENTED | CHECK_READY,
    [0xa6]          = IMPLEMENTED | ALLOW_UA | ATAPI_ONLY, /* NEC changer LOAD/UNLOAD */
    [0xa8 ... 0xa9] = IMPLEMENTED | CHECK_READY,
    [0xaa]          = IMPLEMENTED | CHECK_READY,
    [0xad]          = IMPLEMENTED,
    [0xae]          = IMPLEMENTED | CHECK_READY,
    [0xaf]          = IMPLEMENTED | CHECK_READY,
    [0xb4]          = IMPLEMENTED | CHECK_READY | ATAPI_ONLY,
    [0xb8]          = IMPLEMENTED | CHECK_READY | ATAPI_ONLY,
    [0xb9 ... 0xba] = IMPLEMENTED | CHECK_READY,
    [0xbb]          = IMPLEMENTED,
    [0xbc]          = IMPLEMENTED | CHECK_READY,
    [0xbd]          = IMPLEMENTED,
    [0xbe ... 0xbf] = IMPLEMENTED | CHECK_READY,
    [0xc0 ... 0xcd] = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xd4]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xd5]          = IMPLEMENTED | CHECK_READY,
    [0xd2 ... 0xd3] = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xd8 ... 0xde] = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xdf]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xe0 ... 0xe1] = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xe2 ... 0xe9] = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xea]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xeb]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xec]          = IMPLEMENTED | CHECK_READY | SCSI_ONLY,
    [0xed ... 0xee] = IMPLEMENTED | CHECK_READY | SCSI_ONLY
};

static uint64_t scsi_cdrom_ms_page_flags           = (GPMODEP_R_W_ERROR_PAGE | GPMODEP_CDROM_PAGE |
                                                      GPMODEP_CDROM_AUDIO_PAGE | GPMODEP_DATA_COMPRESS_PAGE |
                                                      GPMODEP_REMOVABLE_BLOCK_PAGE |
                                                      GPMODEP_CAPABILITIES_PAGE | GPMODEP_ALL_PAGES);
static uint64_t scsi_cdrom_ms_page_flags_scsi      = (GPMODEP_UNIT_ATN_PAGE | GPMODEP_R_W_ERROR_PAGE |
                                                      GPMODEP_DISCONNECT_PAGE | GPMODEP_FORMAT_DEVICE_PAGE |
                                                      GPMODEP_CDROM_PAGE | GPMODEP_CDROM_AUDIO_PAGE |
                                                      GPMODEP_DATA_COMPRESS_PAGE | GPMODEP_REMOVABLE_BLOCK_PAGE |
                                                      GPMODEP_CAPABILITIES_PAGE | GPMODEP_ALL_PAGES);
static uint64_t scsi_cdrom_ms_page_flags_sony_scsi = (GPMODEP_R_W_ERROR_PAGE | GPMODEP_DISCONNECT_PAGE |
                                                      GPMODEP_CDROM_PAGE_SONY | GPMODEP_CDROM_AUDIO_PAGE_SONY |
                                                      GPMODEP_DATA_COMPRESS_PAGE | GPMODEP_CAPABILITIES_PAGE |
                                                      GPMODEP_ALL_PAGES);
static uint64_t scsi_cdrom_ms_page_flags_cdrw      = (GPMODEP_R_W_ERROR_PAGE | GPMODEP_DISCONNECT_PAGE |
                                                       GPMODEP_FLEXIBLE_DISK_PAGE | GPMODEP_CACHING_PAGE |
                                                       GPMODEP_REMOVABLE_BLOCK_PAGE |
                                                       GPMODEP_CDROM_PAGE_SONY | GPMODEP_CDROM_AUDIO_PAGE_SONY |
                                                       GPMODEP_CAPABILITIES_PAGE | GPMODEP_ALL_PAGES);

static uint64_t scsi_cdrom_drive_status_page_flags = (GPMODEP_DRIVE_STATUS_PIONEER | GPMODEP_AUDIO_STATUS_PIONEER |
                                                      GPMODEP_DATA_COMPRESS_PAGE | GPMODEP_ALL_PAGES);

static const mode_sense_pages_t scsi_cdrom_drive_status_pages = {
    { [0x01] = { GPMODE_DRIVE_STATUS_PIONEER, 0x00, 0x02, 0x0f, 0xbf },    /* Drive Status Data Format */
      [0x02] = { GPMODE_AUDIO_STATUS_PIONEER, 0x00, 0x01, 0x00       } }   /* Audio Play Status Format */
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_default = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00 },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0x00, 0x01, 0x00, 0x3c, 0x00, 0x4b },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0x04, 0x00, 0x00, 0x00, 0x00, 0x4b,
                 0x01,                                0xff, 0x02, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x0f] = { 0x0f,                                0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x1b] = { GPMODE_REMOVABLE_BLOCK_PAGE,         0x0a, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,            0x12, 0x07, 0x00, 0x7f, 0x01, 0x0d, 0x03,
                 0x02,                                0xc2, 0x01, 0x00, 0x00, 0x00, 0x02, 0xc2,
                 0x00,                                0x00, 0x00, 0x00                         } }
};

/* NEC CDR-260 M16A (1.01), MODE SENSE tables at 41CAh and 4202h.
 * Page 0Fh predates the ATAPI 2Ah capabilities page. Both speed fields
 * are 0161h (353 kB/s, 2x). There are no saved pages. */
static const mode_sense_pages_t scsi_cdrom_ms_pages_default_nec260 = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE, 0x06, 0x00, 0x0f },
      [0x0d] = { GPMODE_CDROM_PAGE, 0x06, 0x00, 0x09, 0x00, 0x3c, 0x00, 0x4b },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE, 0x0e, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x01, 0xff, 0x02, 0xff },
      [0x0f] = { 0x0f, 0x0e, 0x00, 0x00, 0xe7, 0x3f, 0x00, 0x00,
                 0x01, 0x61, 0x00, 0x28, 0x01, 0x00, 0x01, 0x61 } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_changeable_nec260 = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE, 0x06, 0x01, 0xff },
      [0x0d] = { GPMODE_CDROM_PAGE, 0x06, 0x00, 0x0f },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x03, 0xff, 0x03, 0xff },
      [0x0f] = { 0x0f, 0x0e } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_default_scsi = {
    { [0x00] = { GPMODE_UNIT_ATN_PAGE,                0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },     /* Guesswork */
      [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x03] = { GPMODE_FORMAT_DEVICE_PAGE,           0x16, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01,
                 0x00,                                0x01, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0x00, 0x01, 0x00, 0x3c, 0x00, 0x4b },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0x05, 0x04, 0x00, 0x80, 0x00, 0x4b,
                 0x01,                                0xff, 0x02, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x0f] = { 0x0f,                                0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x1b] = { GPMODE_REMOVABLE_BLOCK_PAGE,         0x0a, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,            0x12, 0x07, 0x00, 0x7f, 0x01, 0x0d, 0x03,
                 0x02,                                0xc2, 0x01, 0x00, 0x00, 0x00, 0x02, 0xc2,
                 0x00,                                0x00, 0x00, 0x00                         } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_default_sony_scsi = {
    { { 0, 0 },
      [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x08] = { GPMODE_CDROM_PAGE_SONY,              0x02, 0x00, 0x05                         },
      [0x09] = { GPMODE_CDROM_AUDIO_PAGE_SONY | 0x80, 0x0e, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x01,                                0xff, 0x02, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0x00, 0x01, 0x00, 0x3c, 0x00, 0x4b },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0x05, 0x04, 0x00, 0x80, 0x00, 0x4b,
                 0x01,                                0xff, 0x02, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x0f] = { 0x0f,                                0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,            0x12, 0x07, 0x00, 0x7f, 0x01, 0x0d, 0x03,
                 0x02,                                0xc2, 0x01, 0x00, 0x00, 0x00, 0x02, 0xc2,
                 0x00,                                0x00, 0x00, 0x00                         } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_changeable = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                 0xff,                                0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x0f] = { 0x0f,                                0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x1b] = { GPMODE_REMOVABLE_BLOCK_PAGE,         0x0a, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,            0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00             } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_changeable_scsi = {
    { [0x00] = { GPMODE_UNIT_ATN_PAGE,                0x06, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },    /* Guesswork */
      [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x03] = { GPMODE_FORMAT_DEVICE_PAGE,           0x16, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                 0xff,                                0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x0f] = { 0x0f,                                0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x1b] = { GPMODE_REMOVABLE_BLOCK_PAGE,         0x0a, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,            0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00             } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_changeable_sony_scsi = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x08] = { GPMODE_CDROM_PAGE_SONY,              0x02, 0xff, 0xff },
      [0x09] = { GPMODE_CDROM_AUDIO_PAGE_SONY | 0x80, 0x0e, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                 0xff,                                0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                 0xff,                                0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x0f] = { 0x0f,                                0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,            0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00                         } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_default_cdrw = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x0a, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00,
                                                      0x03, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0x10, 0xf0, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00 },
      [0x05] = { GPMODE_CDROM_WRITE_PARAMETERS_PAGE,  0x36, 0x00, 0xc7, 0x0a, 0x00, 0x00, 0x00,
                                                      0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x96, 0x00, 0x20, 0x20, 0x20, 0x20, 0x20,
                                                      0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
                                                      0x20, 0x00, 0x00, 0x00, 0x20, 0x20, 0x20,
                                                      0x20, 0x20, 0x30, 0x30, 0x30, 0x30, 0x30,
                                                      0x30, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x08, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x08] = { GPMODE_CACHING_PAGE,                 0x0a, 0x04, 0x00, 0xff, 0xff, 0x00, 0x00,
                                                      0xff, 0xff, 0xff, 0xff },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x4b },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,   0x0e, 0x04, 0x00, 0x00, 0x00, 0x00, 0x4b,
                                                      0x01, 0xff, 0x02, 0xff, 0x00, 0x00, 0x00,
                                                      0x00 },
      [0x1b] = { GPMODE_REMOVABLE_BLOCK_PAGE,         0x0a, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,           0x1c, 0x07, 0x07, 0x71, 0x6f, 0x29, 0x03,
                                                      0x0b, 0x06, 0x01, 0x00, 0x10, 0x00, 0x10,
                                                      0x8a, 0x00, 0x00, 0x0b, 0x00, 0x0b, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x00,
                                                      0x00 } }
};

// Not true values, need to check real hardware
static const mode_sense_pages_t scsi_cdrom_ms_pages_changeable_cdrw = {
    {
      [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x0a, 0xf7, 0xff, 0x00, 0x00, 0x00, 0x03,
                                                      0xff, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0x00,
                                                      0x00 },
      [0x05] = { GPMODE_CDROM_WRITE_PARAMETERS_PAGE,  0x36, 0x5f, 0xff, 0x0f, 0x00, 0x00, 0x3f,
                                                      0xff, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
                                                      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                                      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                                      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                                      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                                      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                                      0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x08] = { GPMODE_CACHING_PAGE,                 0x0a, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00 },
      [0x0d] = { GPMODE_CDROM_PAGE,                   0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x0f, 0xff, 0x0f, 0xff, 0x00, 0x00, 0x00,
                                                      0x00 },
      [0x1b] = { GPMODE_REMOVABLE_BLOCK_PAGE,         0x0a, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00             },
      [0x2a] = { GPMODE_CAPABILITIES_PAGE,            0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00 } }
};

/* The Philips recorders, page 05 is not exposed and only holds the write parameters in use. */
static uint64_t scsi_cdrom_ms_page_flags_philips = (GPMODEP_R_W_ERROR_PAGE | GPMODEP_DISCONNECT_PAGE |
                                                    GPMODEP_CDROM_AUDIO_PAGE | (0x3fULL << 0x20ULL) |
                                                    GPMODEP_ALL_PAGES);

static const mode_sense_pages_t scsi_cdrom_ms_pages_default_philips = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x05] = { GPMODE_CDROM_WRITE_PARAMETERS_PAGE,  0x32, 0x00, 0x01, 0x04, 0x08 },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0x04, 0x00, 0x00, 0x00, 0x00, 0x4b,
                 0x01,                                0xff, 0x02, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x20] = { GPMODE_SUBHEADER_PAGE_PHILIPS,       0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x21] = { GPMODE_WRITE_TRACK_PAGE_PHILIPS,     0x0e, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x22] = { GPMODE_CATALOGUE_PAGE_PHILIPS,       0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00                                     },
      [0x23] = { GPMODE_SPEED_PAGE_PHILIPS,           0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      [0x24] = { GPMODE_INCREMENT_PAGE_PHILIPS,       4 * 49 + 1, 0x00 },
      [0x25] = { GPMODE_INCREMENT_EXT_PAGE_PHILIPS,   4 * 49 } }
};

static const mode_sense_pages_t scsi_cdrom_ms_pages_changeable_philips = {
    { [0x01] = { GPMODE_R_W_ERROR_PAGE,               0x06, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x02] = { GPMODE_DISCONNECT_PAGE,              0x0e, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x00,                                0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 },
      [0x05] = { GPMODE_CDROM_WRITE_PARAMETERS_PAGE,  0x32, 0x00, 0x00, 0x00, 0x00 },
      [0x0e] = { GPMODE_CDROM_AUDIO_PAGE | 0x80,      0x0e, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                 0xff,                                0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
      [0x20] = { GPMODE_SUBHEADER_PAGE_PHILIPS,       0x06, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00 },
      [0x21] = { GPMODE_WRITE_TRACK_PAGE_PHILIPS,     0x0e, 0x00, 0x7f, 0xff, 0xff, 0xff, 0xff,
                 0xff,                                0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00 },
      [0x22] = { GPMODE_CATALOGUE_PAGE_PHILIPS,       0x08, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                 0xff,                                0xff                                     },
      [0x23] = { GPMODE_SPEED_PAGE_PHILIPS,           0x06, 0xff, 0x01, 0xff, 0x00, 0x00, 0x80 },
      [0x24] = { GPMODE_INCREMENT_PAGE_PHILIPS,       4 * 49 + 1 },
      [0x25] = { GPMODE_INCREMENT_EXT_PAGE_PHILIPS,   4 * 49 } }
};
// clang-format on

static gesn_cdb_t          *gesn_cdb;
static gesn_event_header_t *gesn_event_header;

static void scsi_cdrom_command_complete(scsi_cdrom_t *dev);

void scsi_cdrom_command(scsi_common_t *sc, const uint8_t *cdb);

static void scsi_cdrom_philips_subchannel(scsi_cdrom_t *dev, const uint8_t format);

static void scsi_cdrom_mode_sense_load(scsi_cdrom_t *dev);
static void scsi_cdrom_drive_status_load(scsi_cdrom_t *dev);

static void scsi_cdrom_init(scsi_cdrom_t *dev);

#ifdef ENABLE_SCSI_CDROM_LOG
int scsi_cdrom_do_log = ENABLE_SCSI_CDROM_LOG;

static void
scsi_cdrom_log(void *priv, const char *format, ...)
{
    if (scsi_cdrom_do_log) {
        va_list ap;
        va_start(ap, format);
        log_out(priv, format, ap);
        va_end(ap);
    }
}
#else
#    define scsi_cdrom_log(priv, format, ...)
#endif

/* An ATAPI drive on an IDE channel: on the IDE bus, or behind a parallel
   port bridge that has an IDE board of its own (all but the BackPack). */
static int
scsi_cdrom_on_ide(const cdrom_t *drv)
{
    return (drv->bus_type == CDROM_BUS_ATAPI) ||
           ((drv->bus_type == CDROM_BUS_LPT) && (drv->lpt_bridge != HDD_LPT_BPCK));
}

static int
scsi_cdrom_is_nec260(const cdrom_t *drv)
{
    if (!scsi_cdrom_on_ide(drv))
        return 0;

    const char *name = cdrom_get_internal_name(drv->type);
    return !strcmp(name, "nec_260") || !strcmp(name, "nec_260_106");
}

static int
scsi_cdrom_ide_channel(const cdrom_t *drv)
{
    return (drv->bus_type == CDROM_BUS_LPT) ? ide_lpt_channel(drv->res & (PARALLEL_MAX - 1)) :
                                              drv->ide_channel;
}

static void
scsi_cdrom_set_callback(const scsi_cdrom_t *dev)
{
    if (dev && dev->drv && (dev->drv->bus_type != CDROM_BUS_SCSI) &&
        ((dev->drv->bus_type != CDROM_BUS_LPT) || scsi_cdrom_on_ide(dev->drv)))
        ide_set_callback(ide_drives[scsi_cdrom_ide_channel(dev->drv)], dev->callback);
}

static void
scsi_cdrom_init(scsi_cdrom_t *dev)
{
    if (dev != NULL) {
        /* Do a reset (which will also rezero it). */
        scsi_cdrom_reset((scsi_common_t *) dev);

        /* Configure the drive. */
        dev->requested_blocks = 1;

        dev->drv->bus_mode = 0;
        if (dev->drv->bus_type >= CDROM_BUS_ATAPI)
            dev->drv->bus_mode |= 2;
        if (dev->drv->bus_type < CDROM_BUS_SCSI)
            dev->drv->bus_mode |= 1;
        scsi_cdrom_log(dev->log, "Bus type %i, bus mode %i\n",
                       dev->drv->bus_type, dev->drv->bus_mode);

        dev->sense[0] = 0xf0;
        dev->sense[7] = 10;
        /* NEC only */
        if (dev->drv->is_early)
            dev->tf->status = READY_STAT | DSC_STAT;
        else
            dev->tf->status = 0;
        dev->tf->pos         = 0;
        dev->packet_status   = PHASE_NONE;
        scsi_cdrom_sense_key = scsi_cdrom_asc =
        scsi_cdrom_ascq = dev->unit_attention = 0;
        scsi_cdrom_info      = 0x00000000;
        dev->drv->cd_status &= ~CD_STATUS_TRANSITION;
        dev->drv->cur_speed  = dev->drv->real_speed;
        dev->drv->disc_speed = 0;
        if (cdrom_is_writable(dev->drv->type))
            dev->drv->cur_write_speed = 16;
        scsi_cdrom_mode_sense_load(dev);

        if ((dev->drv->bus_type == CDROM_BUS_SCSI) && dev->drv->is_pioneer)
            scsi_cdrom_drive_status_load(dev);
    }
}

/* Returns: 0 for none, 1 for PIO, 2 for DMA. */
static int
scsi_cdrom_current_mode(const scsi_cdrom_t *dev)
{
    if (dev->drv->bus_type == CDROM_BUS_SCSI)
        return 2;
    else if ((dev->drv->bus_type == CDROM_BUS_LPT) && !scsi_cdrom_on_ide(dev->drv))
        /*
         * A parallel-port bridge moves everything a byte at a time; there is
         * no DMA to offer. Saying so matters: an unrecognised bus falls
         * through to "no transfer" below, and the drive then completes every
         * command with no data phase at all.
         */
        return 1;
    else if (scsi_cdrom_on_ide(dev->drv)) {
        scsi_cdrom_log(dev->log, "ATAPI drive, setting to %s\n",
                       (dev->tf->features & 1) ? "DMA" : "PIO",
                       dev->id);
        return (dev->tf->features & 1) ? 2 : 1;
    }

    return 0;
}

static uint32_t
scsi_cdrom_get_channel(void *priv, const int channel)
{
    const scsi_cdrom_t *dev = (scsi_cdrom_t *) priv;
    uint32_t ret = channel + 1;

    if (dev != NULL)
        ret = dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE][channel ? 10 : 8] & 0x0f;

    return ret;
}

/* M16A 55ADh / M25E 560Bh: both selectors feed one DSP mute mask.
 * M16A also turns down the individual attenuator for a disabled port. */
static uint32_t
scsi_cdrom_nec260_get_channel(void *priv, const int channel)
{
    const scsi_cdrom_t *dev = (scsi_cdrom_t *) priv;
    if (!dev)
        return channel + 1;

    const uint8_t *p = dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE];

    if (dev->ms_pages_changeable.pages[GPMODE_CDROM_AUDIO_PAGE][9] && !p[channel ? 10 : 8])
        return 0;

    return (p[8] | p[10]) & (1u << channel);
}

static uint32_t
scsi_cdrom_get_volume(void *priv, const int channel)
{
    const scsi_cdrom_t *dev = (scsi_cdrom_t *) priv;
    uint32_t ret = 255;

    if (dev != NULL)
        ret = dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE][(channel & 1) ? 11 : 9];

    return ret;
}

static void
scsi_cdrom_mode_sense_load(scsi_cdrom_t *dev)
{
    char  file_name[512] = { 0 };

    if (scsi_cdrom_is_nec260(dev->drv)) {
        dev->ms_page_flags       = GPMODEP_R_W_ERROR_PAGE | GPMODEP_CDROM_PAGE | GPMODEP_CDROM_AUDIO_PAGE |
                                   (1ULL << 0x0f) | GPMODEP_ALL_PAGES;
        dev->ms_pages_default    = scsi_cdrom_ms_pages_default_nec260;
        dev->ms_pages_changeable = scsi_cdrom_ms_pages_changeable_nec260;
        if (!strcmp(cdrom_get_internal_name(dev->drv->type), "nec_260_106")) {
            /* M25E keeps both 0161h speeds but has no programmable volume. */
            dev->ms_pages_default.pages[0x0f][5]  = 0x27;
            dev->ms_pages_default.pages[0x0f][11] = 0x02;
            dev->ms_pages_changeable.pages[GPMODE_CDROM_AUDIO_PAGE][9]  = 0;
            dev->ms_pages_changeable.pages[GPMODE_CDROM_AUDIO_PAGE][11] = 0;
        }
        dev->ms_pages_saved = dev->ms_pages_default;
        return;
    }

    memset(&dev->ms_pages_saved, 0x00, sizeof(mode_sense_pages_t));
    memcpy(&dev->ms_pages_saved, &dev->ms_pages_default,
           sizeof(mode_sense_pages_t));

    if (dev->drv->bus_type == CDROM_BUS_SCSI)
        sprintf(file_name, "scsi_cdrom_%02i_mode_sense_bin", dev->id);
    else
        sprintf(file_name, "cdrom_%02i_mode_sense_bin", dev->id);
    FILE *fp = plat_fopen(nvr_path(file_name), "rb");
    if (fp) {
        if (fread(dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE], 1, 0x10, fp) != 0x10)
            log_fatal(dev->log, "scsi_cdrom_mode_sense_load(): Error reading data\n");
        (void) !fread(dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE_SONY], 1,
                     0x10, fp);
        fclose(fp);
    }
}

static void
scsi_cdrom_mode_sense_save(const scsi_cdrom_t *dev)
{
    char  file_name[512] = { 0 };

    if (dev->drv->bus_type == CDROM_BUS_SCSI)
        sprintf(file_name, "scsi_cdrom_%02i_mode_sense_bin", dev->id);
    else
        sprintf(file_name, "cdrom_%02i_mode_sense_bin", dev->id);
    FILE *fp = plat_fopen(nvr_path(file_name), "wb");
    if (fp) {
        fwrite(dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE], 1, 0x10, fp);
        fwrite(dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE_SONY], 1, 0x10, fp);
        fclose(fp);
    }
}

/* SCSI Drive Status (Pioneer only). */
static void
scsi_cdrom_drive_status_load(scsi_cdrom_t *dev)
{
    memset(&dev->ms_drive_status_pages_saved, 0x00, sizeof(mode_sense_pages_t));
    memcpy(&dev->ms_drive_status_pages_saved, &scsi_cdrom_drive_status_pages,
           sizeof(mode_sense_pages_t));
}

static uint8_t
scsi_cdrom_drive_status_read(const scsi_cdrom_t *dev, const uint8_t page,
                             const uint8_t pos)
{
    return dev->ms_drive_status_pages_saved.pages[page][pos];
}

static uint32_t
scsi_cdrom_drive_status(const scsi_cdrom_t *dev, uint8_t *buf, uint8_t page)
{
    uint32_t      pos   = 0;

    page &= 0x3f;

    for (uint8_t i = 0; i < 0x40; i++) {
        if ((page == i) && (scsi_cdrom_drive_status_page_flags &
                            (1LL << ((uint64_t) (page & 0x3f))))) {
            buf[pos++]    = scsi_cdrom_drive_status_read(dev, i, 0);
            uint16_t len  = (scsi_cdrom_drive_status_read(dev, i, 1) << 8);
            len          |= scsi_cdrom_drive_status_read(dev, i, 2);
            buf[pos++]    = (len >> 8) & 0xff;
            buf[pos++]    = len & 0xff;
            scsi_cdrom_log(dev->log, "CD-ROM %i: DRIVE STATUS: Page [%02X] length %i\n",
                           i, len);
            for (uint16_t j = 0; j < len; j++) {
                if (i == 0x01) {
                    buf[pos++] = scsi_cdrom_drive_status_read(dev, i, 3 + j);
                    if (!(j & 1)) {               /* MSB of Drive Status. */
                        if (dev->drv->ops)        /* Bit 11 of Drive Status, */
                            buf[pos] &= ~0x08;    /* Disc is present. */
                        else
                            buf[pos] |= 0x08;     /* Disc not present. */
                    }
                } else if ((i == 0x02) && (j == 0))
                    buf[pos++] = ((dev->drv->cd_status == CD_STATUS_PLAYING) ?
                                 0x01 : 0x00);
                else
                    buf[pos++] = scsi_cdrom_drive_status_read(dev, i, 3 + j);
            }
        }
    }

    return pos;
}

/*SCSI Mode Sense 6/10*/
static uint8_t
scsi_cdrom_mode_sense_read(const scsi_cdrom_t *dev, const uint8_t pgctl,
                           const uint8_t page, const uint8_t pos)
{
    uint8_t ret = 0;

    switch (pgctl) {
        case 0: case 3:
            ret = dev->ms_pages_saved.pages[page][pos];
            break;

        case 1:
            ret = dev->ms_pages_changeable.pages[page][pos];
            break;

        case 2:
             ret = dev->ms_pages_default.pages[page][pos];
             break;

        default:
             break;
    }

    return ret;
}

/* What 1x is for the disc in the drive, in 1000 bytes/s. */
static int
scsi_cdrom_1x_kbs(const scsi_cdrom_t *dev)
{
    switch (dev->drv->cd_status) {
        case CD_STATUS_DVD:
            return 1385;
        case CD_STATUS_HDDVD:
        case CD_STATUS_BLURAY:
            return 4500;
        default:
            return 176;
    }
}

/* A speed as the capabilities page gives it, in 1000 bytes/s of the disc in the drive. */
static int
scsi_cdrom_kbs(const scsi_cdrom_t *dev, const int speed)
{
    if (scsi_cdrom_1x_kbs(dev) == 176)
        return MIN((int) round(speed * 176.4), 0xffff);

    return MIN(speed * scsi_cdrom_1x_kbs(dev), 0xffff);
}

static uint32_t
scsi_cdrom_mode_sense(const scsi_cdrom_t *dev, uint8_t *buf, uint32_t pos,
                      uint8_t page, const uint8_t block_descriptor_len)
{
    const uint8_t pgctl = (page >> 6) & 3;

    page &= 0x3f;

    if (block_descriptor_len) {
        buf[pos++] = dev->drv->is_philips ? 0x00 : 0x01; /* Density code. */
        buf[pos++] = 0x00;                        /* Number of blocks (0 = all). */
        buf[pos++] = 0x00;
        buf[pos++] = 0x00;
        buf[pos++] = 0x00;                        /* Reserved. */
        buf[pos++] = dev->drv->sector_size >> 16; /* Block length (default: 0x800 = 2048 bytes). */
        buf[pos++] = dev->drv->sector_size >> 8;
        buf[pos++] = dev->drv->sector_size;
    }

    for (uint8_t pg = 1; pg < 0x41; pg++) {
        /* Make sure page 0 is always transferred last. */
        const uint8_t i = (pg == 0x40) ? 0 : pg;
        if ((page == GPMODE_ALL_PAGES) || (page == i)) {
            const uint8_t msplen = scsi_cdrom_mode_sense_read(dev, pgctl, i, 1);

            if ((dev->ms_page_flags & (1ULL << ((uint64_t) i))) && msplen) {
                buf[pos++]           = scsi_cdrom_mode_sense_read(dev, pgctl, i, 0);
                buf[pos++]           = msplen;

                scsi_cdrom_log(dev->log, "MODE SENSE: Page [%02X] length %i\n",
                               i, msplen);

                for (uint8_t j = 0; j < msplen; j++) {
                    /*
                       If we are returning changeable values, always return
                       them from the page, so they are all correct.
                     */
                    if (pgctl == 1)
                        buf[pos++] = scsi_cdrom_mode_sense_read(dev, pgctl, i, 2 + j);
                    else {
                        if (cdrom_is_writable(dev->drv->type) &&
                                   (i == GPMODE_CAPABILITIES_PAGE) && ((j >= 2) &&
                                   (j <= 3))) {
                            if (cdrom_is_writable(dev->drv->type) &&
                                !cdrom_is_cdrw(dev->drv->type))
                                buf[pos++] = scsi_cdrom_mode_sense_read(dev, pgctl,
                                                                        i, 2 + j) & 0xfd;
                            else
                                buf[pos++] = scsi_cdrom_mode_sense_read(dev, pgctl,
                                                                        i, 2 + j);
                        } else if ((i == GPMODE_CAPABILITIES_PAGE) && (j == 0)) {
                            /* DVD-ROM read (bit 3) and DVD-RAM read (bit 5), from the drive table. */
                            buf[pos++] = (scsi_cdrom_mode_sense_read(dev, pgctl, i, 2 + j) & ~0x28) |
                                         (cdrom_is_dvd(dev->drv->type) ? 0x08 : 0x00) |
                                         (cdrom_reads_media(dev->drv->type, CDROM_MEDIA_DVD_RAM) ? 0x20 : 0x00);
                        } else if ((i == GPMODE_CAPABILITIES_PAGE) && (j == 1)) {
                            /* DVD-RAM write (bit 5). */
                            buf[pos++] = (scsi_cdrom_mode_sense_read(dev, pgctl, i, 2 + j) & ~0x20) |
                                         (cdrom_is_dvdram(dev->drv->type) ? 0x20 : 0x00);
                        } else if ((i == GPMODE_CAPABILITIES_PAGE) && (j == 4))
                            /* Loading mechanism type 4: individual-disc changer. */
                            buf[pos++] = (scsi_cdrom_mode_sense_read(dev, pgctl, i, 2 + j) & 0x1f) |
                                         (cdrom_is_nec_changer(dev->drv) ? 0x80 :
                                          (cdrom_is_caddy(dev->drv->type) ? 0x00 : 0x20));
                        else if ((i == GPMODE_CAPABILITIES_PAGE) && (j == 5) &&
                                 cdrom_is_nec_changer(dev->drv))
                            /* SSS and SDP: software selection, disc-presence sensing. */
                            buf[pos++] = scsi_cdrom_mode_sense_read(dev, pgctl, i, 2 + j) | 0x0c;
                        else if ((i == GPMODE_CAPABILITIES_PAGE) && (j >= 6) &&
                                   (j <= 7)) {
                            const int max_kbs = scsi_cdrom_kbs(dev, (scsi_cdrom_1x_kbs(dev) == 176) ?
                                                                    dev->drv->speed : cdrom_get_full_speed(dev->drv));
                            buf[pos++]        = (j & 1) ? (max_kbs & 0xff) : (max_kbs >> 8);
                        } else if ((i == GPMODE_CAPABILITIES_PAGE) && (j >= 12) &&
                                   (j <= 13)) {
                            const int cur_kbs = scsi_cdrom_kbs(dev, (scsi_cdrom_1x_kbs(dev) == 176) ?
                                                                    dev->drv->cur_speed : cdrom_get_active_speed(dev->drv));
                            buf[pos++]        = (j & 1) ? (cur_kbs & 0xff) : (cur_kbs >> 8);
                        } else if (cdrom_is_writable(dev->drv->type) &&
                                   (i == GPMODE_CAPABILITIES_PAGE) && (j >= 16) &&
                                   (j <= 17)) {
                            double dsp    = ((double) dev->drv->write_speed * 176400.0) / 1000.0;
                            int    isp    = (int) round(dsp);
                            if (j & 1)
                                buf[pos++] = (isp & 0xff);
                            else
                                buf[pos++] = (isp >> 8);
                        } else if (cdrom_is_writable(dev->drv->type) &&
                                   (i == GPMODE_CAPABILITIES_PAGE) && (((j >= 18) &&
                                   (j <= 19)) || ((j >= 26) && (j <= 27)))) {
                            double dsp    = ((double) dev->drv->cur_write_speed * 176400.0) / 1000.0;
                            int    isp    = (int) round(dsp);
                            if (j & 1)
                                buf[pos++] = (isp & 0xff);
                            else
                                buf[pos++] = (isp >> 8);
                        } else if (dev->drv->is_sony &&
                                   (i == GPMODE_CDROM_AUDIO_PAGE_SONY) &&
                                   (j >= 6) && (j <= 13))
                            buf[pos++] = scsi_cdrom_mode_sense_read(dev, pgctl,
                                                                    GPMODE_CDROM_AUDIO_PAGE, 2 + j);
                        else
                            buf[pos++] = scsi_cdrom_mode_sense_read(dev, pgctl,
                                                                    i, 2 + j);
                    }
                }
            }
        }
    }

    return pos;
}

static void
scsi_cdrom_update_request_length(scsi_cdrom_t *dev, int len, const int block_len)
{
    int32_t min_len = 0;
    int32_t bt;

    dev->max_transfer_len = dev->tf->request_length;

    /*
       For media access commands, make sure the requested DRQ length
       matches the block length.
     */
    switch (dev->current_cdb[0]) {
        case 0xbc:
            if (!dev->drv->is_early) {
                dev->packet_len   = len;
                break;
            }
            fallthrough;
        case 0x08:
        case 0x28:
        case 0xa8:
        case 0xb8:
        case 0xb9:
        case 0xbe:
        case 0xd5:
            /* Round it to the nearest (block length) bytes. */
            if (dev->current_cdb[0] >= 0xb8) {
                /*
                   READ CD MSF and READ CD: Round the request length to the sector size - the
                   device must ensure that a media access comand does not DRQ in the middle
                   of a sector. One of the drivers that relies on the correctness of this
                   behavior is MTMCDAI.SYS (the Mitsumi CD-ROM driver) for DOS which uses
                   the READ CD command to read data on some CD types.
                 */

                /* Round to sector length. */
                const double dlen     = ((double) dev->max_transfer_len) / ((double) block_len);
                dev->max_transfer_len = ((uint16_t) floor(dlen)) * block_len;
            } else if ((dev->drv->bus_type == CDROM_BUS_ATAPI) && cdrom_drive_types[dev->drv->type].single_sector_pio) {
                /* NEC_IDE.SYS and NECCDD.SYS expect a fresh DRQ for each CDR-260 sector. */
                dev->max_transfer_len = block_len;
            } else {
                /* Round it to the nearest 2048 bytes. */
                dev->max_transfer_len = (dev->max_transfer_len / dev->drv->sector_size) * dev->drv->sector_size;
            }

            /*
               Make sure total length is not bigger than sum of the lengths of
               all the requested blocks.
             */
            bt = (dev->requested_blocks * block_len);
            if (len > bt)
                len = bt;

            min_len = block_len;

            if (len <= block_len) {
                /* Total length is less or equal to block length. */
                if (dev->max_transfer_len < block_len) {
                    /* Transfer a minimum of (block size) bytes. */
                    dev->max_transfer_len = block_len;
                    dev->packet_len       = block_len;
                    break;
                }
            }

            if ((dev->drv->bus_type != CDROM_BUS_SCSI) && (dev->block_len != 0))
                dev->requested_blocks = (dev->packet_len  / dev->block_len);
            fallthrough;

        default:
            dev->packet_len   = len;
            break;
    }
    /*
       If the DRQ length is odd, and the total remaining length is bigger,
       make sure it's even.
     */
    if ((dev->max_transfer_len & 1) && (dev->max_transfer_len < len))
        dev->max_transfer_len &= 0xfffe;
    /*
       If the DRQ length is smaller or equal in size to the total remaining length,
       set it to that.
     */
    if (!dev->max_transfer_len)
        dev->max_transfer_len = 65534;

    if ((len <= dev->max_transfer_len) && (len >= min_len))
        dev->tf->request_length = dev->max_transfer_len = len;
    else if (len > dev->max_transfer_len)
        dev->tf->request_length = dev->max_transfer_len;

    return;
}

static double
scsi_cdrom_bus_speed(scsi_cdrom_t *dev)
{
    double ret = -1.0;

    if (dev && dev->drv && scsi_cdrom_on_ide(dev->drv))
        ret = ide_atapi_get_period(scsi_cdrom_ide_channel(dev->drv));

    if (ret == -1.0) {
        if (dev)
            dev->callback = -1.0;
        ret = 0.0;
    }

    return ret;
}

static void
scsi_cdrom_set_period(scsi_cdrom_t *dev)
{
    scsi_cdrom_log(dev->log, "Current speed: %ix\n", dev->drv->cur_speed);

    dev->callback = 0;

    if (dev->packet_status != PHASE_COMPLETE) {
        double  bytes_per_second;
        double  period;

        const int num = ((dev->drv->bus_type == CDROM_BUS_SCSI) || (dev->block_len == 0))
                      ? dev->sectors_num
                      : ((scsi_cdrom_current_mode(dev) == 2) ? 1 : dev->sectors_num);

        /* With DPM, media reads take their time at any speed. */
        if (dev->was_cached == 0) {
            period = cdrom_dpm_period(dev->drv, num);
            if (period >= 0.0) {
                dev->callback += period;
                scsi_cdrom_set_callback(dev);
                return;
            }
        }

        int active = cdrom_get_active_speed(dev->drv);
        int turbo = 0;
        if (dev->drv->cd_status == CD_STATUS_DVD)
            turbo = (active >= 17);
        else if ((dev->drv->cd_status == CD_STATUS_HDDVD) || (dev->drv->cd_status == CD_STATUS_BLURAY)) turbo = (active >= 3);
        else
            turbo = (active > 72);
        if (turbo || (dev->was_cached == -1)) {
            if (dev->drv->bus_type == CDROM_BUS_SCSI)
                dev->callback = -1.0; /* Speed depends on SCSI controller */
            else if (dev->was_cached == -1)
                dev->callback = 512.0 + (scsi_cdrom_bus_speed(dev) * (double) (dev->packet_len));
            else {
                dev->callback = scsi_cdrom_bus_speed(dev) * ((double) num) * 2352.0;
            }
        } else {
            if (dev->was_cached) {
                dev->callback += 512.0;
                scsi_cdrom_set_callback(dev);
                return;
             }

            /* Seek time is in us. */
            period = cdrom_seek_time(dev->drv);
            scsi_cdrom_log(dev->log, "Seek period: %lf us\n", period);
            dev->callback += period;

            /* Media-aware 1x rate:
               CD: 176400 bytes/s (44.1 kHz * 16-bit * 2 ch raw)
               DVD: 1385000 bytes/s (standard DVD 1x) */
             double base_rate;
             if ((dev->drv->cd_status == CD_STATUS_HDDVD) || (dev->drv->cd_status == CD_STATUS_BLURAY))
                 base_rate = 4500000.0; /* HD DVD / Blu-ray 1x */
             else if (dev->drv->cd_status == CD_STATUS_DVD)
                base_rate = 1385000.0;
            else
                base_rate = 176400.0;
            int active;
            switch (dev->current_cdb[0]) {
                case GPCMD_WRITE_6:
                case GPCMD_WRITE_10:
                case GPCMD_WRITE_12:
                case GPCMD_WRITE_AND_VERIFY_10:
                case GPCMD_WRITE_AND_VERIFY_12:
                    active = cdrom_get_active_write_speed(dev->drv);
                    break;
                default:
                    active = cdrom_get_active_speed(dev->drv);
                    break;
            }
            bytes_per_second = base_rate * (double) active;

            period = 1000000.0 / bytes_per_second;
            scsi_cdrom_log(dev->log, "Byte transfer period: %lf us\n", period);
            if (dev->was_cached == -1)
                period *= (double) dev->packet_len;
            else {
                period *= ((double) num) * 2352.0;
            }
            scsi_cdrom_log(dev->log, "Sector transfer period: %lf us\n", period);
            dev->callback += period;
        }
    }
    scsi_cdrom_set_callback(dev);
}

static void
scsi_cdrom_command_common(scsi_cdrom_t *dev)
{
    /* MAP: BUSY_STAT, no DRQ, phase 1. */
    dev->tf->status    = BUSY_STAT;
    dev->tf->phase     = 1;
    dev->tf->pos       = 0;
    dev->callback      = 0;

    scsi_cdrom_set_period(dev);
}

static void
scsi_cdrom_command_complete(scsi_cdrom_t *dev)
{
    dev->packet_status = PHASE_COMPLETE;
    scsi_cdrom_command_common(dev);
    dev->tf->phase = 3;
}

static void
scsi_cdrom_command_read(scsi_cdrom_t *dev)
{
    dev->packet_status = PHASE_DATA_IN;
    scsi_cdrom_command_common(dev);
    dev->tf->phase = !(dev->packet_status & 0x01) << 1;
}

static void
scsi_cdrom_command_read_dma(scsi_cdrom_t *dev)
{
    dev->packet_status = PHASE_DATA_IN_DMA;
    scsi_cdrom_command_common(dev);
}

static void
scsi_cdrom_command_write(scsi_cdrom_t *dev)
{
    dev->packet_status = PHASE_DATA_OUT;
    scsi_cdrom_command_common(dev);
    dev->tf->phase = !(dev->packet_status & 0x01) << 1;
}

static void
scsi_cdrom_command_write_dma(scsi_cdrom_t *dev)
{
    dev->packet_status = PHASE_DATA_OUT_DMA;
    scsi_cdrom_command_common(dev);
}

/*
   dev = Pointer to current CD-ROM device;
   len = Total transfer length;
   block_len = Length of a single block (it matters because media access commands on ATAPI);
   alloc_len = Allocated transfer length;
   direction = Transfer direction (0 = read from host, 1 = write to host).
 */
static void
scsi_cdrom_data_command_finish(scsi_cdrom_t *dev, int len, int block_len, int alloc_len, int direction)
{
    scsi_cdrom_log(dev->log, "Finishing command (%02X): %i, %i, %i, %i, %i\n",
                   dev->current_cdb[0], len, block_len, alloc_len, direction,
                   dev->tf->request_length);
    dev->tf->pos = 0;
    if (alloc_len >= 0) {
        if (alloc_len < len)
            len = alloc_len;
    }
    if ((len == 0) || (scsi_cdrom_current_mode(dev) == 0)) {
        if (dev->drv->bus_type != CDROM_BUS_SCSI)
            dev->packet_len = 0;

        scsi_cdrom_command_complete(dev);
    } else {
        if (scsi_cdrom_current_mode(dev) == 2) {
            if (dev->drv->bus_type != CDROM_BUS_SCSI)
                dev->packet_len = alloc_len;

            if (direction == 0)
                scsi_cdrom_command_read_dma(dev);
            else
                scsi_cdrom_command_write_dma(dev);
        } else {
            scsi_cdrom_update_request_length(dev, len, block_len);
            if ((dev->drv->bus_type != CDROM_BUS_SCSI) &&
                (dev->tf->request_length == 0))
                scsi_cdrom_command_complete(dev);
            else if (direction == 0)
                scsi_cdrom_command_read(dev);
            else
                scsi_cdrom_command_write(dev);
        }
    }

    scsi_cdrom_log(dev->log, "Status: %i, cylinder %i, packet length: %i, position: %i, "
                   "phase: %i\n", dev->packet_status, dev->tf->request_length, dev->packet_len,
                   dev->tf->pos, dev->tf->phase);
}

static void
scsi_cdrom_sense_clear(scsi_cdrom_t *dev, UNUSED(int command))
{
    scsi_cdrom_sense_key = scsi_cdrom_asc = scsi_cdrom_ascq = 0;
    scsi_cdrom_info      = 0x00000000;
}

static void
scsi_cdrom_set_phase(const scsi_cdrom_t *dev, const uint8_t phase)
{
    const uint8_t scsi_bus = (dev->drv->scsi_device_id >> 4) & 0x0f;
    const uint8_t scsi_id  = dev->drv->scsi_device_id & 0x0f;

    if (dev->drv->bus_type == CDROM_BUS_SCSI)
        scsi_devices[scsi_bus][scsi_id].phase = phase;
}

static void
scsi_cdrom_cmd_error(scsi_cdrom_t *dev)
{
    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
    dev->tf->error     = ((scsi_cdrom_sense_key & 0xf) << 4) | ABRT_ERR;
    dev->tf->status    = READY_STAT | ERR_STAT;
    dev->tf->phase     = 3;
    dev->tf->pos       = 0;
    dev->packet_status = PHASE_ERROR;
    dev->callback      = 50.0 * CDROM_TIME;
    scsi_cdrom_set_callback(dev);
    ui_sb_update_icon(SB_CDROM | dev->id, 0);
    ui_sb_update_icon_write(SB_CDROM | dev->id, 0);
    scsi_cdrom_log(dev->log, "[%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X] ERROR: %02X/%02X/%02X\n",
                   dev->current_cdb[0], dev->current_cdb[1], dev->current_cdb[2], dev->current_cdb[3], dev->current_cdb[4], dev->current_cdb[5],
                   dev->current_cdb[6], dev->current_cdb[7], dev->current_cdb[8], dev->current_cdb[9], dev->current_cdb[10], dev->current_cdb[11],
                   scsi_cdrom_sense_key,
                   scsi_cdrom_asc, scsi_cdrom_ascq);
}

static void
scsi_cdrom_unit_attention(scsi_cdrom_t *dev)
{
    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
    dev->tf->error     = (SENSE_UNIT_ATTENTION << 4) | ABRT_ERR;
    dev->tf->status    = READY_STAT | ERR_STAT;
    dev->tf->phase     = 3;
    dev->tf->pos       = 0;
    dev->packet_status = PHASE_ERROR;
    dev->callback      = 50.0 * CDROM_TIME;
    scsi_cdrom_set_callback(dev);
    ui_sb_update_icon(SB_CDROM | dev->id, 0);
    ui_sb_update_icon_write(SB_CDROM | dev->id, 0);
    scsi_cdrom_log(dev->log, "UNIT ATTENTION\n");
}

static const uint16_t scsi_cdrom_media_profiles[CDROM_MEDIA_COUNT] = {
    [CDROM_MEDIA_CD_ROM]    = MMC_PROFILE_CD_ROM,
    [CDROM_MEDIA_CD_R]      = MMC_PROFILE_CD_R,
    [CDROM_MEDIA_CD_RW]     = MMC_PROFILE_CD_RW,
    [CDROM_MEDIA_DVD_ROM]   = MMC_PROFILE_DVD_ROM,
    [CDROM_MEDIA_DVD_RAM]   = MMC_PROFILE_DVD_RAM,
    [CDROM_MEDIA_HDDVD_ROM] = MMC_PROFILE_HDDVD_ROM,
    [CDROM_MEDIA_BD_ROM]    = MMC_PROFILE_BD_ROM,
    [CDROM_MEDIA_PD]        = 0                     /* On a LUN of its own. */
};

/** @brief The pressed disc type of the family of each disc type. */
static const uint8_t scsi_cdrom_media_pressed[CDROM_MEDIA_COUNT] = {
    [CDROM_MEDIA_CD_ROM]    = CDROM_MEDIA_CD_ROM,
    [CDROM_MEDIA_CD_R]      = CDROM_MEDIA_CD_ROM,
    [CDROM_MEDIA_CD_RW]     = CDROM_MEDIA_CD_ROM,
    [CDROM_MEDIA_DVD_ROM]   = CDROM_MEDIA_DVD_ROM,
    [CDROM_MEDIA_DVD_RAM]   = CDROM_MEDIA_DVD_ROM,
    [CDROM_MEDIA_HDDVD_ROM] = CDROM_MEDIA_HDDVD_ROM,
    [CDROM_MEDIA_BD_ROM]    = CDROM_MEDIA_BD_ROM,
    [CDROM_MEDIA_PD]        = CDROM_MEDIA_PD
};

/**
 * @brief Whether GET CONFIGURATION lists the profile of a disc type.
 *
 * A pressed type is listed if the drive reads it, a recordable one only if
 * the drive writes it, as MMC has the write features go with those profiles.
 * PD has no profile.
 *
 * @param media The disc type, CDROM_MEDIA_*.
 */
static int
scsi_cdrom_has_profile(const scsi_cdrom_t *dev, const int media)
{
    if (scsi_cdrom_media_profiles[media] == 0)
        return 0;
    if (scsi_cdrom_media_pressed[media] == media)
        return cdrom_reads_media(dev->drv->type, media);

    return cdrom_writes_media(dev->drv->type, media);
}

static void
scsi_cdrom_buf_alloc(scsi_cdrom_t *dev, const uint32_t len)
{
    scsi_cdrom_log(dev->log, "Allocated buffer length: %i\n", len);

    if (dev->buffer == NULL) {
        dev->buffer = (uint8_t *) calloc(1, len);
        dev->buffer_sz = len;
    }

    if (len > dev->buffer_sz) {
        uint8_t *buf = (uint8_t *) realloc(dev->buffer, len);
        dev->buffer = buf;
        dev->buffer_sz = len;
    }
}

static void
scsi_cdrom_buf_free(scsi_cdrom_t *dev)
{
    if (dev->buffer) {
        scsi_cdrom_log(dev->log, "Freeing buffer...\n");
        free(dev->buffer);
        dev->buffer = NULL;
    }
}

/* The sense information field with the current block in it: high byte first. */
static uint32_t
scsi_cdrom_info_lba(const scsi_cdrom_t *dev)
{
    const uint32_t pos = dev->sector_pos;

    return (pos >> 24) | ((pos >> 8) & 0x0000ff00) | ((pos << 8) & 0x00ff0000) | (pos << 24);
}

static void
scsi_cdrom_bus_master_error(scsi_common_t *sc)
{
    scsi_cdrom_t *dev = (scsi_cdrom_t *) sc;

    if ((dev->pd != NULL) && (dev->active_lun != PD_ROLE_CD)) {
        scsi_pd_bus_master_error(dev);
        return;
    }

    scsi_cdrom_log(dev->log, "Bus master error\n");
    scsi_cdrom_buf_free(dev);
    scsi_cdrom_sense_key = scsi_cdrom_asc = scsi_cdrom_ascq = 0;
    scsi_cdrom_info      = scsi_cdrom_info_lba(dev);
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_error_common(scsi_cdrom_t *dev, uint8_t sense_key, uint8_t asc, uint8_t ascq, uint32_t info)
{
    scsi_cdrom_log(dev->log, "Medium not present\n");
    scsi_cdrom_sense_key = sense_key;
    scsi_cdrom_asc       = asc;
    scsi_cdrom_ascq      = ascq;
    scsi_cdrom_info      = info;
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_not_ready(scsi_cdrom_t *dev)
{
    scsi_cdrom_log(dev->log, "Medium not present\n");
    scsi_cdrom_sense_key = SENSE_NOT_READY;
    scsi_cdrom_asc       = ASC_MEDIUM_NOT_PRESENT;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      = 0x00000000;
    scsi_cdrom_cmd_error(dev);
}

static int scsi_cdrom_philips_write_info(const scsi_cdrom_t *dev, cdrom_write_info_t *wi);

static void
scsi_cdrom_circ_error(scsi_cdrom_t *dev)
{
    cdrom_write_info_t wi;

    scsi_cdrom_log(dev->log, "CIRC unrecovered error\n");
    scsi_cdrom_sense_key = SENSE_MEDIUM_ERROR;
    scsi_cdrom_asc       = ASC_UNRECOVERED_READ_ERROR;
    scsi_cdrom_ascq      = ASCQ_CIRC_UNRECOVERED_ERROR;

    /*
       The 7 blocks before the next writable address are the run-out, link and run-in blocks:
       run-out 1 and 2, link, then run-in 1 to 4.
     */
    if (dev->drv->is_philips && !scsi_cdrom_philips_write_info(dev, &wi) &&
        (dev->sector_pos + 7 >= wi.nwa)) {
        const uint32_t pos = dev->sector_pos + 7 - wi.nwa;

        if (pos == 2) {
            /* Link block, the unrecoverable read error is already set. */
        } else if (pos == 3) {
            scsi_cdrom_asc  = 0xd5;
            scsi_cdrom_ascq = 0x00;
        } else {
            scsi_cdrom_sense_key = SENSE_VOLUME_OVERFLOW;
            scsi_cdrom_asc       = 0xaa;
            scsi_cdrom_ascq      = 0x00;
        }
    }
    scsi_cdrom_info      = scsi_cdrom_info_lba(dev);
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_invalid_lun(scsi_cdrom_t *dev, const uint8_t lun)
{
    scsi_cdrom_log(dev->log, "Invalid LUN\n");
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_INV_LUN;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      = lun << 24;
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_illegal_opcode(scsi_cdrom_t *dev, const uint8_t opcode)
{
    scsi_cdrom_log(dev->log, "Illegal opcode: %02X\n", opcode);
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_ILLEGAL_OPCODE;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      = opcode << 24;
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_lba_out_of_range(scsi_cdrom_t *dev)
{
    scsi_cdrom_log(dev->log, "LBA out of range: %08X (blank %i, block size %i, "
                   "capacity %u, philips %i)\n",
                   dev->sector_pos, dev->drv->blank_media, dev->drv->sector_size,
                   dev->drv->cdrom_capacity, dev->drv->is_philips);
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_LBA_OUT_OF_RANGE;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      = scsi_cdrom_info_lba(dev);
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_invalid_field(scsi_cdrom_t *dev, const uint32_t field)
{
    scsi_cdrom_log(dev->log, "Invalid field in command packet\n");
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_INV_FIELD_IN_CMD_PACKET;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      =  (field >> 24)        |
                           ((field >> 16) <<  8) |
                           ((field >> 8)  << 16) |
                           ( field        << 24);
    scsi_cdrom_cmd_error(dev);
    dev->tf->status = 0x53;
}

static void
scsi_cdrom_invalid_field_pl(scsi_cdrom_t *dev, const uint32_t field)
{
    scsi_cdrom_log(dev->log, "Invalid field in parameter list\n");
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_INV_FIELD_IN_PARAMETER_LIST;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      =  (field >> 24)        |
                           ((field >> 16) <<  8) |
                           ((field >> 8)  << 16) |
                           ( field        << 24);
    scsi_cdrom_cmd_error(dev);
    dev->tf->status = 0x53;
}

static void
scsi_cdrom_incompatible_format(scsi_cdrom_t *dev, const uint32_t val)
{
    scsi_cdrom_log(dev->log, "Incompatible format\n");
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_INCOMPATIBLE_FORMAT;
    scsi_cdrom_ascq      = 2;
    scsi_cdrom_info      =  (val >> 24)        |
                           ((val >> 16) <<  8) |
                           ((val >> 8)  << 16) |
                           ( val        << 24);
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_data_phase_error(scsi_cdrom_t *dev, const uint32_t info)
{
    scsi_cdrom_log(dev->log, "Data phase error\n");
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_DATA_PHASE_ERROR;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      =  (info >> 24)        |
                           ((info >> 16) <<  8) |
                           ((info >> 8)  << 16) |
                           ( info        << 24);
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_illegal_mode(scsi_cdrom_t *dev)
{
    scsi_cdrom_log(dev->log, "Illegal mode for this track\n");
    scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
    scsi_cdrom_asc       = ASC_ILLEGAL_MODE_FOR_THIS_TRACK;
    scsi_cdrom_ascq      = 0;
    scsi_cdrom_info      = scsi_cdrom_info_lba(dev);
    scsi_cdrom_cmd_error(dev);
}

static void
scsi_cdrom_dump(scsi_cdrom_t *dev, const char *what, const uint8_t *buf, const int len)
{
    char line[16 * 3 + 1];

    scsi_cdrom_log(dev->log, "%s (%i bytes):\n", what, len);

    for (int i = 0; i < len; i += 16) {
        for (int j = 0; (j < 16) && (j < len - i); j++)
            snprintf(&line[3 * j], 4, "%02X ", buf[i + j]);

        scsi_cdrom_log(dev->log, "    %04X: %s\n", i, line);
    }
}

static int
scsi_cdrom_get_write_block_size(scsi_cdrom_t *dev)
{
    int data_block_type = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][4] & 0x0f;
    int write_type      = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][2] & 0x0f;

    return cdrom_get_write_block_size(dev->drv, dev->sector_pos, write_type, data_block_type);
}

static int
scsi_cdrom_is_test_write(const scsi_cdrom_t *dev)
{
    /* DVD-RAM is written like a disk, the write parameters page plays no part. */
    if (dev->drv->dvd_ram)
        return 0;

    return !!(dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][2] & 0x10);
}

/* The drive records some media: CD-R(W) or DVD-RAM. */
static int
scsi_cdrom_is_recorder(const scsi_cdrom_t *dev)
{
    return cdrom_is_writable(dev->drv->type) || cdrom_is_dvdram(dev->drv->type);
}

/* A DVD-RAM disc this drive can write on right now. */
static int
scsi_cdrom_dvdram_writable(const scsi_cdrom_t *dev)
{
    return dev->drv->dvd_ram && !dev->drv->dvd_ram_wp && cdrom_is_dvdram(dev->drv->type) &&
           (dev->drv->cd_status == CD_STATUS_DVD);
}

/* SFF-8020i 2.6 §10.8.15: READ CD with LBA FFFFFFFFh and only sub-channel
   data selected polls the current playback position without stopping audio. */
static int
scsi_cdrom_is_current_subch(const uint8_t *cdb)
{
    return ((cdb[0] == GPCMD_READ_CD) || (cdb[0] == GPCMD_READ_CD_OLD) ||
            (cdb[0] == GPCMD_PLAY_CD)) &&
           (cdb[2] == 0xff) && (cdb[3] == 0xff) &&
           (cdb[4] == 0xff) && (cdb[5] == 0xff) &&
           (cdb[9] == 0x00) && ((cdb[10] & 0x07) != 0x00);
}

/*
   Ends a command whose media access failed. The sense data is already set. It
   always ends with an error: over ATAPI, a host that is told the command is
   complete takes the data it did not get for good.
 */
static void
scsi_cdrom_access_failed(scsi_cdrom_t *dev)
{
    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
    dev->packet_status = PHASE_ERROR;
    dev->callback      = 20.0 * CDROM_TIME;
    scsi_cdrom_set_callback(dev);
}

/*
   Whether the sectors still to read are all on the disc. If not, the command
   fails as a whole, before any data: Windows 9x reads 8 KB at a time, also
   across the end of the disc, and then reads the last sectors one by one.
 */
static int
scsi_cdrom_check_range(scsi_cdrom_t *dev, const int type, const int vendor_type)
{
    /* Blocks smaller than a sector: the upper 4 bits are the divisor. */
    const uint32_t mult   = ((type & 0x0f) >= 0x08) ? (type >> 4) : 1;
    const uint64_t blocks = ((uint64_t) dev->drv->cdrom_capacity + 1) * mult;
    uint64_t       end    = (uint64_t) dev->sector_pos + 1;

    /* With a vendor type, the position is not a block number. */
    if ((vendor_type == 0x00) && (dev->sector_len > 0))
        end = (uint64_t) dev->sector_pos + (uint32_t) dev->sector_len;

    if (end <= blocks)
        return 1;

    /* The sense information is the first block that is not there. */
    if (dev->sector_pos < blocks)
        dev->sector_pos = (uint32_t) blocks;

    scsi_cdrom_lba_out_of_range(dev);
    return 0;
}

static int
scsi_cdrom_data(scsi_cdrom_t *dev, const int msf, const int type, const int flags,
                const int vendor_type, const int write)
{
    int       temp_len        = 0;
    int       ret             = 0;
    int       num             = (dev->drv->bus_type == CDROM_BUS_SCSI) ?
                                dev->requested_blocks : 1;
    int       data_block_type = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][4] & 0x0f;
    cdrom_write_info_t blank_wi = { 0 };

    dev->sectors_num   = 0;

    /* We need this kludge so we have a valid block length on ATAPI read from host. */
    if (dev->drv->cached_sector == -2) {
        dev->drv->cached_sector = -1;
        dev->block_len = 0xffffffff;
    }

    if ((dev->drv->cd_status == CD_STATUS_EMPTY) || (dev->drv->cd_status == CD_STATUS_DVD_REJECTED) || (dev->drv->cd_status == CD_STATUS_HDDVD_REJECTED) || (dev->drv->cd_status == CD_STATUS_BLURAY_REJECTED))
        scsi_cdrom_not_ready(dev);
    else if (!write && dev->drv->is_philips && dev->drv->blank_media &&
             !scsi_cdrom_philips_write_info(dev, &blank_wi) &&
             (blank_wi.state == CD_WSTATE_BLANK)) {
        /* Reading the unwritten area of a blank disc. */
        scsi_cdrom_sense_key = SENSE_BLANK_CHECK;
        scsi_cdrom_asc       = 0x00;
        scsi_cdrom_ascq      = 0x00;
        scsi_cdrom_info      = 0;
        scsi_cdrom_cmd_error(dev);
        ret = -1;
    } else if (!write && !scsi_cdrom_check_range(dev, type, vendor_type))
        ret = -1;
    else {
        ret = 1;

        if (write) {
            temp_len = scsi_cdrom_get_write_block_size(dev);

            if (temp_len != 0) {
                dev->block_len = temp_len;

                /* ATAPI PIO hands over what fit in the last DRQ block, its DMA a sector at a time. */
                if (dev->drv->bus_type != CDROM_BUS_ATAPI)
                    num = dev->requested_blocks;
                else if (scsi_cdrom_current_mode(dev) != 2) {
                    const int end = dev->tf->pos ? dev->tf->pos : dev->packet_len;

                    num = (end - dev->buffer_pos) / temp_len;
                }
            }
        }

        for (int i = 0; (i < num) && (ret > 0) && (dev->sector_len > 0); i++) {
            if (write) {
                int write_type = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][2] & 0x0f;
                int ctl        = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][3] & 0x0f;

                temp_len = scsi_cdrom_get_write_block_size(dev);

                if (temp_len == 0)
                    ret = -1;
                else if (!scsi_cdrom_is_test_write(dev)) {
                    scsi_cdrom_log(dev->log, "Writing data from buffer at position %08X "
                                   "(write type %i, data block type %02X)\n",
                                   dev->buffer_pos, write_type, data_block_type);
                    uint32_t sum = 0;

                    /* Philips recorders take the audio samples most significant byte first. */
                    if (dev->drv->is_philips && dev->philips_audio) {
                        for (int k = 0; k < (temp_len - 1); k += 2) {
                            const uint8_t t = dev->buffer[dev->buffer_pos + k];

                            dev->buffer[dev->buffer_pos + k]     = dev->buffer[dev->buffer_pos + k + 1];
                            dev->buffer[dev->buffer_pos + k + 1] = t;
                        }
                    }

                    for (int k = 0; k < temp_len; k++)
                        sum = (sum * 31) + dev->buffer[dev->buffer_pos + k];

                    scsi_cdrom_log(dev->log, "WRITE sector %i: length = %i, checksum = %08X\n",
                                   dev->sector_pos, temp_len, sum);
                    ret = cdrom_writesector(dev->drv, dev->buffer + dev->buffer_pos,
                                            dev->sector_pos, write_type, data_block_type, ctl);
                }
            } else
                ret = cdrom_readsector_raw(dev->drv, dev->buffer + dev->buffer_pos,
                                           dev->sector_pos, msf, type,
                                           flags, &temp_len, vendor_type);

            if (!write) {
                uint32_t sum = 0;

                for (int k = 0; (ret > 0) && (k < temp_len); k++)
                    sum = (sum * 31) + dev->buffer[dev->buffer_pos + k];

                scsi_cdrom_log(dev->log, "READ sector %i: ret = %i, length = %i, checksum = %08X\n",
                               dev->sector_pos, ret, temp_len, sum);
            }

            if (ret < 0) {
                if (write && dev->drv->dvd_ram)
                    scsi_cdrom_error_common(dev, SENSE_MEDIUM_ERROR, ASC_WRITE_ERROR, 0x00,
                                            dev->sector_pos);
                else if (write)
                    scsi_cdrom_invalid_field(dev, data_block_type);
                else
                    scsi_cdrom_circ_error(dev);
            } else if (ret == 0)
                scsi_cdrom_illegal_mode(dev);
            else {
                if (!write && (dev->block_len == 0xffffffff)) {
                    dev->block_len = temp_len;

                    if ((dev->drv->bus_type != CDROM_BUS_SCSI) &&
                        (scsi_cdrom_current_mode(dev) != 2)) {
                        num = (dev->tf->request_length < dev->block_len) ?
                              dev->block_len : dev->tf->request_length;
                        num = (num / dev->block_len) * dev->block_len;
                        if (num > dev->sector_len)
                            num = dev->sector_len;
                    }
                }

                dev->sector_pos++;
                if (!scsi_cdrom_is_current_subch(dev->current_cdb))
                    dev->drv->seek_pos = dev->sector_pos;

                dev->sector_len--;
                dev->sectors_num++;

                dev->buffer_pos += temp_len;
            }
        }
    }

    if ((ret < 1) || (dev->sector_len == 0))
        dev->wait = 0;

    return ret;
}

static int
scsi_cdrom_blocks(scsi_cdrom_t *dev, const int write)
{
    int     ret      = 1;
    int     handled  = 0;
    int     type     = dev->sector_type;
    int     flags    = dev->sector_flags;
    uint8_t ven_type = dev->vendor_type;
#ifdef ENABLE_SCSI_CDROM_LOG
    int num   = (dev->drv->bus_type == CDROM_BUS_SCSI) ?
                dev->requested_blocks : 1;
#endif

    if (dev->drv->is_nec) {
        switch (dev->current_cdb[0]) {
            case GPCMD_READ_CDDA_NEC:
            {
                type = 0;
                flags = CD_SECTOR_FLAG_SCRAMBLED | 0xf8;
                break;
            }
        }
    }

    if (dev->drv->is_pioneer) {
        switch (dev->current_cdb[0]) {
        case GPCMD_READ_CDXA_PIONEER:
        {
            ven_type = 0x00;
            flags = 0x00;
            switch (dev->current_cdb[6]) {
                case 0x00:
                    flags = 0x10;
                    break;
                case 0x0F:
                    flags = 0xF8;
                    break;
                case 0x1F:
                    flags = 0xFA;
                    break;
            }
            break;
        }
        }
    }

    if (dev->drv->is_sony || dev->drv->is_pioneer) {
        switch (dev->current_cdb[0]) {
        case GPCMD_READ_CDDA_MSF:
            ven_type = 0x00;
            fallthrough;
        case GPCMD_READ_CDDA:
            type     = 0x01;

            switch (dev->current_cdb[10]) {
                case 0:
                    flags = 0x000;
                    break;
                case 1:
                    flags = 0x200;
                    break;
                case 2:
                    flags = 0x100;
                    break;
                case 3:
                    flags = 0x100;
                    break;
            }

            flags |= CD_SECTOR_FLAG_SCRAMBLED;
            if (dev->current_cdb[10] != 3)
                flags |= 0xF8;
            handled = 1;
            break;
        }
    }

    if (dev->drv->is_plextor) {
        switch (dev->current_cdb[0]) {
        case GPCMD_READ_CDDA_MSF:
            ven_type = 0x00;
            fallthrough;
        case GPCMD_READ_CDDA:
            type     = 0x01;

            switch (dev->current_cdb[10]) {
                case 0:
                    flags = 0x000;
                    break;
                case 1:
                    flags = 0x200;
                    break;
                case 2:
                    flags = 0x400;
                    break;
                case 3:
                case 8:
                    flags = 0x100;
                    break;
            }

            flags |= CD_SECTOR_FLAG_SCRAMBLED | 0xf8;
            if (dev->current_cdb[10] == 8)
                flags |= 2;
            handled = 1;
            break;
        }
    }

    if (!handled) switch (dev->current_cdb[0]) {
        case GPCMD_READ_CD_MSF_OLD:
        case GPCMD_READ_CD_MSF:
            /*
               No setting of MSF because the position is already converted
               to LBA in scsi_cdrom_command().

               Just force the vendor type 0x00 to avoid any BCD conversion.
             */
            ven_type = 0x00;
            fallthrough;
        case GPCMD_PLAY_CD:
        case GPCMD_READ_CD_OLD:
        case GPCMD_READ_CD:
            type     = (dev->current_cdb[1] >> 2) & 7;
            flags    = dev->current_cdb[9] | (((uint32_t) dev->current_cdb[10]) << 8);
            break;
        case GPCMD_READ_HEADER:
        case GPCMD_READ_HEADER_SONY:
            type     = 0x00;
            flags    = 0x20;
            break;
        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
        case GPCMD_WRITE_AND_VERIFY_10:
        case GPCMD_WRITE_12:
        case GPCMD_WRITE_AND_VERIFY_12:
            break;
        default:
            if (dev->sector_type == 0xff) {
                scsi_cdrom_illegal_mode(dev);
                ret   = 0;
            }
            break;
    }

    if (ret) {
        if (dev->sector_len == 0) {
            scsi_cdrom_command_complete(dev);
            return -1;
        }

        scsi_cdrom_log(dev->log, "%sing %i blocks starting from %i...\n",
                       write ? "Writ" : "Read", num, dev->sector_pos);

        ret = scsi_cdrom_data(dev, 0, type, flags, ven_type, write);

        scsi_cdrom_log(dev->log, "%s %i bytes of blocks (ret = %i)...\n",
                       write ? "Written" : "Read", dev->block_len, ret);
    }

    return ret;
}

/*
   A DVD-RAM recorder whose disc was swapped for another stays without a
   disc for as long as a tray takes to go out and back in, so that a host
   polling it sees the old disc go before the new one comes, and remounts
   instead of writing through what it cached of the old disc.
 */
#define SCSI_CDROM_SWAP_US 2000000ULL

static int
scsi_cdrom_swap_in_progress(const scsi_cdrom_t *dev)
{
    if (!dev->swap_hold || !(dev->drv->cd_status & CD_STATUS_TRANSITION) ||
        !cdrom_is_dvdram(dev->drv->type))
        return 0;

    return ((tsc - dev->transition_start) < (((TIMER_USEC >> 16) * SCSI_CDROM_SWAP_US) >> 16));
}

/*
   A disc swapped for another is reported as a drive without a disc first,
   then as the UNIT ATTENTION condition, so that a host polling the drive
   (Windows does for AutoPlay, every 4 seconds on 2000) sees the old disc go.
   A host which doesn't poll would find the new disc already there. Drivers
   which only look at the drive when it's accessed (XDVD2) take a drive
   without a disc at that point as a read error, so go straight to the
   UNIT ATTENTION condition if nothing was heard from the host for this long.
 */
#define SCSI_CDROM_POLL_US 5000000ULL

static int
scsi_cdrom_host_silent(const uint64_t since)
{
    return ((tsc - since) >= (((TIMER_USEC >> 16) * SCSI_CDROM_POLL_US) >> 16));
}

static void
scsi_cdrom_insert(void *priv)
{
    scsi_cdrom_t *dev = (scsi_cdrom_t *) priv;

    if ((dev == NULL) || (dev->drv == NULL))
        return;

    /* Make sure all cached sectors are cleared. */
    dev->drv->cached_sector = -1;
    dev->drv->subc_sector = -1;

    dev->toc_cached         = 0;

    if (dev->drv->ops == NULL) {
        dev->unit_attention = 0;
        dev->drv->cd_status = CD_STATUS_EMPTY;
        scsi_cdrom_log(dev->log, "Media removal\n");
    } else if (dev->drv->cd_status & CD_STATUS_TRANSITION) {
        dev->unit_attention = 1;
        dev->swap_hold      = 0;
        /* Turn off the medium changed status. */
        dev->drv->cd_status &= ~CD_STATUS_TRANSITION;
        scsi_cdrom_log(dev->log, "Media insert\n");
    } else {
        dev->unit_attention = 0;
        dev->drv->cd_status |= CD_STATUS_TRANSITION;
        dev->transition_start = tsc;
        dev->swap_hold        = dev->drv->swapped;
        dev->host_silent      = scsi_cdrom_host_silent(dev->last_command);
        dev->drv->swapped     = 0;
        scsi_cdrom_log(dev->log, "Media transition\n");
    }
}

static void
scsi_cdrom_insert_blank(void *priv)
{
    scsi_cdrom_t *dev = (scsi_cdrom_t *) priv;

    if (dev == NULL)
        return;

    scsi_cdrom_log(dev->log, "Inserting blank disc\n");
}

static int
scsi_command_check_ready(const scsi_cdrom_t *dev, const uint8_t *cdb)
{
    int ret = 0;

    if (scsi_cdrom_command_flags[cdb[0]] & CHECK_READY) {
        /*
           Note by TC1995: Some vendor commands from X vendor don't really
                           check for ready status but they do on Y vendor.
                           Quite confusing I know.
         */
        if (dev->drv->is_nec && ((cdb[0] == GPCMD_NO_OPERATION_NEC) ||
            (cdb[0] == GPCMD_UNKNOWN_SCSI2_NEC) || (cdb[0] == GPCMD_CADDY_EJECT_NEC) ||
            (cdb[0] == GPCMD_READ_SUBCODEQ_PLAYING_STATUS_NEC) ||
            (cdb[0] == GPCMD_READ_DISC_INFORMATION_NEC) || (cdb[0] == GPCMD_PREVENT_REMOVAL) ||
            (cdb[0] == GPCMD_SET_STOP_TIME_NEC)))
            /* NEC drivers use these to find the drive, with or without a disc. */
            ret = 0;
        else if (!dev->drv->is_sony || (cdb[0] != 0xc0))
            ret = 1;
    } else if ((cdb[0] == GPCMD_READ_DVD_STRUCTURE) && (cdb[7] < 0xc0))
        ret = 1;

    return ret;
}

static int
scsi_cdrom_pre_execution_check(scsi_cdrom_t *dev, const uint8_t *cdb)
{
    int       ready;

    dev->last_command = tsc;

    if ((dev->pd == NULL) && (cdb[0] != GPCMD_REQUEST_SENSE) &&
        (dev->cur_lun == SCSI_LUN_USE_CDB) && (cdb[1] & 0xe0)) {
        scsi_cdrom_log(dev->log, "Attempting to execute a unknown command targeted "
                       "at SCSI LUN %i\n", ((dev->tf->request_length >> 5) & 7));
        scsi_cdrom_invalid_lun(dev, cdb[1] >> 5);
        return 0;
    }

    /* Both CDR-260 dispatchers only implement the ten-byte mode commands. */
    if (!(scsi_cdrom_command_flags[cdb[0]] & IMPLEMENTED) ||
        (((cdb[0] == GPCMD_MODE_SELECT_6) || (cdb[0] == GPCMD_MODE_SENSE_6)) &&
         scsi_cdrom_is_nec260(dev->drv))) {
        scsi_cdrom_log(dev->log, "Attempting to execute unknown command %02X over %s\n",
                       cdb[0], (dev->drv->bus_type == CDROM_BUS_SCSI) ? "SCSI" : "ATAPI");

        scsi_cdrom_illegal_opcode(dev, cdb[0]);
        return 0;
    }

    if ((dev->drv->bus_type < CDROM_BUS_SCSI) &&
        (scsi_cdrom_command_flags[cdb[0]] & SCSI_ONLY)) {
        scsi_cdrom_log(dev->log, "Attempting to execute SCSI-only command %02X over "
                       "ATAPI\n", cdb[0]);
        scsi_cdrom_illegal_opcode(dev, cdb[0]);
        return 0;
    }

    if ((dev->drv->bus_type == CDROM_BUS_SCSI) &&
        (scsi_cdrom_command_flags[cdb[0]] & ATAPI_ONLY)) {
        scsi_cdrom_log(dev->log, "Attempting to execute ATAPI-only command %02X over "
                       "SCSI\n", cdb[0]);
        scsi_cdrom_illegal_opcode(dev, cdb[0]);
        return 0;
    }

    if ((dev->drv->cd_status == CD_STATUS_PLAYING) ||
        (dev->drv->cd_status == CD_STATUS_PAUSED)) {
        ready = 1;
        goto skip_ready_check;
    }

    if ((dev->drv->cd_status & CD_STATUS_TRANSITION) && !scsi_cdrom_swap_in_progress(dev) &&
        (dev->host_silent || scsi_cdrom_host_silent(dev->transition_start)))
        scsi_cdrom_insert((void *) dev);

    if (dev->drv->cd_status & CD_STATUS_TRANSITION) {
        if ((cdb[0] == GPCMD_TEST_UNIT_READY) || (cdb[0] == GPCMD_REQUEST_SENSE) ||
            scsi_cdrom_swap_in_progress(dev))
            ready = 0;
        else {
            if (!(scsi_cdrom_command_flags[cdb[0]] & ALLOW_UA))
                scsi_cdrom_insert((void *) dev);

            ready = (dev->drv->cd_status != CD_STATUS_EMPTY) && (dev->drv->cd_status != CD_STATUS_DVD_REJECTED) && (dev->drv->cd_status != CD_STATUS_HDDVD_REJECTED) && (dev->drv->cd_status != CD_STATUS_BLURAY_REJECTED);
        }
    } else
        ready = (dev->drv->cd_status != CD_STATUS_EMPTY) && (dev->drv->cd_status != CD_STATUS_DVD_REJECTED) && (dev->drv->cd_status != CD_STATUS_HDDVD_REJECTED) && (dev->drv->cd_status != CD_STATUS_BLURAY_REJECTED);

skip_ready_check:
    /*
       If the drive is not ready, there is no reason to keep the
       UNIT ATTENTION condition present, as we only use it to mark
       disc changes.
     */
    if (!ready && (dev->unit_attention > 0))
        dev->unit_attention = 0;

    /*
       If the UNIT ATTENTION condition is set and the command does not allow
       execution under it, error out and report the condition.
     */
    if (dev->unit_attention == 1) {
        /*
           Only increment the unit attention phase if the command can
           not pass through it.
         */
        if (!(scsi_cdrom_command_flags[cdb[0]] & ALLOW_UA)) {
            scsi_cdrom_log(dev->log, "Unit attention now 2\n");
            dev->unit_attention++;
            scsi_cdrom_log(dev->log, "UNIT ATTENTION: Command %02X not allowed to "
                           "pass through\n", cdb[0]);
            scsi_cdrom_unit_attention(dev);
            return 0;
        }
    } else if (dev->unit_attention == 2) {
        if (cdb[0] != GPCMD_REQUEST_SENSE) {
            scsi_cdrom_log(dev->log, "Unit attention now 0\n");
            dev->unit_attention = 0;
        }
    }

    /*
       Unless the command is REQUEST SENSE, clear the sense. This will *NOT* clear
       the UNIT ATTENTION condition if it's set.
     */
    if (cdb[0] != GPCMD_REQUEST_SENSE)
        scsi_cdrom_sense_clear(dev, cdb[0]);

    if (!ready && scsi_command_check_ready(dev, cdb)) {
        scsi_cdrom_log(dev->log, "Not ready (%02X)\n", cdb[0]);
        scsi_cdrom_not_ready(dev);
        return 0;
    }

    scsi_cdrom_log(dev->log, "Continuing with command %02X\n", cdb[0]);
    return 1;
}

static void
scsi_cdrom_calculate_seek_diff(scsi_cdrom_t *dev, uint32_t pos)
{
    uint32_t      old_pos     = dev->sector_pos;
    uint32_t      new_pos     = pos;

    const int32_t old_spos    = *(int32_t *) &old_pos;
    const int32_t new_spos    = *(int32_t *) &new_pos;

    int           old_special;
    int           new_special;

    if (cdrom_media_is_cd(dev->drv)) {
        old_special = ((old_spos >= -45150) && (old_spos >= -151));
        new_special = ((new_spos >= -45150) && (new_spos >= -151));

        const int32_t old_abs_pos = old_spos + (old_special ? 450000 : 0);
        const int32_t new_abs_pos = new_spos + (new_special ? 450000 : 0);

        dev->drv->seek_diff = ABS(new_abs_pos - old_abs_pos);
    } else
        dev->drv->seek_diff = ABS(new_pos - old_pos);
}

static void
scsi_cdrom_rezero(scsi_cdrom_t *dev)
{
    scsi_cdrom_calculate_seek_diff(dev, 0);
    dev->sector_pos = dev->sector_len = 0;
    cdrom_seek(dev->drv, 0, 0);
}

static int
scsi_cdrom_update_sector_flags(scsi_cdrom_t *dev)
{
    int ret = 0;

    switch (dev->drv->sector_size) {
        default:
            dev->sector_type  = 0xff;
            scsi_cdrom_log(dev->log, "Invalid sector size: %i\n", dev->drv->sector_size);
            scsi_cdrom_invalid_field_pl(dev, dev->drv->sector_size);
            ret               = 1;
            break;
        case  128: case  256: case  512: case 2048:
            /*
               Internal type code indicating both Mode 1 and Mode 2 Form 1 are allowed.
               Upper 4 bits indicate the divisor.
             */
            dev->sector_type  = 0x08 | ((2048 / dev->drv->sector_size) << 4);
            dev->sector_flags = 0x0010;
            break;
        case 2052:
            dev->sector_type  = 0x18;
            dev->sector_flags = 0x0030;
            break;
        case 2056:
            dev->sector_type  = 0x18;
            dev->sector_flags = 0x0050;
            break;
        case 2060:
            dev->sector_type  = 0x18;
            dev->sector_flags = 0x0070;
            break;
        case 2324: case 2328:
            dev->sector_type  = (dev->drv->sector_size == 2328) ? 0x1a : 0x1b;
            dev->sector_flags = 0x0018;
            break;
        case 2332: case 2336:
            dev->sector_type  = (dev->drv->sector_size == 2336) ? 0x1c : 0x1d;
            dev->sector_flags = 0x0058;
            break;
        case 2340:
            dev->sector_type  = 0x18;
            dev->sector_flags = 0x0078;
            break;
        case 2352:
            dev->sector_type  = 0x00;
            dev->sector_flags = 0x00f8;
            break;
        case 2368:
            dev->sector_type  = 0x00;
            dev->sector_flags = 0x01f8;
            break;
        case 2448:
            dev->sector_type  = 0x00;
            dev->sector_flags = 0x02f8;
            break;
        case 2646:
            dev->sector_type  = 0x00;
            dev->sector_flags = 0x00fa;
            break;
    }

    return ret;
}

void
scsi_cdrom_reset(scsi_common_t *sc)
{
    scsi_cdrom_t *dev = (scsi_cdrom_t *) sc;

    if (dev != NULL) {
        const int legacy_atapi = scsi_cdrom_on_ide(dev->drv) && cdrom_is_legacy_atapi(dev->drv->type);

        scsi_cdrom_rezero(dev);
        /* The CDR-260 shares the IDE task file and resets with an ATA signature. */
        dev->tf->status = legacy_atapi ? (READY_STAT | DSC_STAT) : 0;
        dev->callback   = 0.0;
        scsi_cdrom_set_callback(dev);
        dev->tf->phase          = 1;
        dev->tf->request_length = legacy_atapi ? 0 : 0xeb14;
        dev->packet_status      = PHASE_NONE;
        dev->unit_attention     = 0xff;
        dev->cur_lun            = SCSI_LUN_USE_CDB;

        /* A hardware reset selects slot zero on the NEC MultiSpin 4X4. */
        if (cdrom_is_nec_changer(dev->drv) &&
            (dev->drv->changer_slot || !dev->drv->changer_loaded))
            (void) cdrom_changer_select(dev->id, 0);

        dev->drv->sector_size   = 2048;
        (void) scsi_cdrom_update_sector_flags(dev);

        scsi_cdrom_sense_key    = scsi_cdrom_asc = scsi_cdrom_ascq = dev->unit_attention = 0;
        scsi_cdrom_info         = 0x00000000;
        dev->drv->cd_status    &= ~CD_STATUS_TRANSITION;
        dev->drv->cached_sector = -1;
        dev->drv->subc_sector   = -1;
        dev->toc_cached         = 0;
        dev->active_lun         = PD_ROLE_CD;
        dev->cd_prevent         = 0;
        if (dev->pd != NULL)
            scsi_pd_reset(dev->pd);
    }
}

static void
scsi_cdrom_request_sense(scsi_cdrom_t *dev, uint8_t *buffer, uint8_t alloc_length)
{
    /* Will return 18 bytes of 0x00. */
    if (alloc_length != 0) {
        memset(buffer, 0x00, alloc_length);
        memcpy(buffer, dev->sense, alloc_length);
    }

    buffer[0] = 0xf0;
    buffer[7] = 0x0a;

    if ((scsi_cdrom_sense_key > 0) && (dev->drv->cd_status == CD_STATUS_PLAYING_COMPLETED)) {
        buffer[2]  = SENSE_ILLEGAL_REQUEST;
        buffer[12] = ASC_AUDIO_PLAY_OPERATION;
        buffer[13] = ASCQ_AUDIO_PLAY_OPERATION_COMPLETED;
    } else if ((scsi_cdrom_sense_key == 0) &&
               ((dev->drv->cd_status == CD_STATUS_PAUSED) || ((dev->drv->cd_status >= CD_STATUS_PLAYING) &&
                (dev->drv->cd_status != CD_STATUS_STOPPED)))) {
        buffer[2]  = SENSE_ILLEGAL_REQUEST;
        buffer[12] = ASC_AUDIO_PLAY_OPERATION;
        buffer[13] = (dev->drv->cd_status == CD_STATUS_PLAYING) ? ASCQ_AUDIO_PLAY_OPERATION_IN_PROGRESS : ASCQ_AUDIO_PLAY_OPERATION_PAUSED;
    } else if (dev->unit_attention && ((scsi_cdrom_sense_key == 0) || (scsi_cdrom_sense_key == 2))) {
        buffer[2]  = SENSE_UNIT_ATTENTION;
        buffer[12] = ASC_MEDIUM_MAY_HAVE_CHANGED;
        buffer[13] = 0;
    }

    scsi_cdrom_log(dev->log, "Reporting sense: %02X %02X %02X\n", buffer[2], buffer[12],
                   buffer[13]);

    if (buffer[2] == SENSE_UNIT_ATTENTION) {
        /* If the last remaining sense is unit attention, clear
           that condition. */
        dev->unit_attention = 0;
    }

    if ((dev->drv->cd_status & CD_STATUS_TRANSITION) && !scsi_cdrom_swap_in_progress(dev)) {
        scsi_cdrom_log(dev->log, "CD_STATUS_TRANSITION: scsi_cdrom_insert()\n");
        scsi_cdrom_insert((void *) dev);
    }
}

void
scsi_cdrom_request_sense_for_scsi(scsi_common_t *sc, uint8_t *buffer, uint8_t alloc_length)
{
    scsi_cdrom_t *dev                = (scsi_cdrom_t *) sc;

    if ((dev->pd != NULL) && (dev->active_lun != PD_ROLE_CD)) {
        scsi_pd_request_sense_for_scsi(dev, buffer, alloc_length);
        return;
    }

    if (((dev->drv->cd_status == CD_STATUS_EMPTY) ||
         (dev->drv->cd_status == CD_STATUS_DVD_REJECTED)) && dev->unit_attention) {
        /*
           If the drive is not ready, there is no reason to keep the UNIT ATTENTION
           condition present, as we only use it to mark disc changes.
         */
        dev->unit_attention = 0;
    }

    /* Do *NOT* advance the unit attention phase. */
    scsi_cdrom_request_sense(dev, buffer, alloc_length);
}

static void
scsi_cdrom_set_buf_len(const scsi_cdrom_t *dev, int32_t *BufLen, int32_t *src_len)
{
    if (*BufLen == -1)
        *BufLen = *src_len;
    else {
        *BufLen  = MIN(*src_len, *BufLen);
        *src_len = *BufLen;
    }
    scsi_cdrom_log(dev->log, "Actual transfer length: %i\n", *BufLen);
}

static void
scsi_cdrom_stop(const scsi_common_t *sc)
{
    const scsi_cdrom_t *dev = (const scsi_cdrom_t *) sc;

    cdrom_stop(dev->drv);

    ui_sb_update_icon(SB_CDROM | dev->id, 0);
}

static void
scsi_cdrom_set_speed(scsi_cdrom_t *dev, const uint8_t *cdb)
{
    /* Stop the audio playing. */
    cdrom_stop(dev->drv);

    /* The read speed is in 1000 bytes/s: how many times 1x that is depends on the disc. */
    const int base  = scsi_cdrom_1x_kbs(dev);
    const int speed = MAX((cdb[3] | (cdb[2] << 8)) / base, 1);

    if (base == 176)
        dev->drv->cur_speed = MIN(speed, dev->drv->real_speed);
    else
        dev->drv->disc_speed = MIN(speed, cdrom_get_full_speed(dev->drv));
    if (cdrom_is_writable(dev->drv->type)) {
        dev->drv->cur_write_speed = (cdb[5] | (cdb[4] << 8)) / 176;
        if (dev->drv->cur_write_speed < 1)
            dev->drv->cur_write_speed = 1;
        else if (dev->drv->cur_write_speed > dev->drv->write_speed)
            dev->drv->cur_write_speed = dev->drv->write_speed;
    }
    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
    scsi_cdrom_command_complete(dev);
}

static uint8_t
scsi_cdrom_command_plextor(void *sc, const uint8_t *cdb, UNUSED(int32_t *BufLen))
{
    scsi_cdrom_t *dev                    = (scsi_cdrom_t *) sc;
    uint8_t       cmd_stat               = 0x00;
    uint32_t      alloc_length           = 0;
    int           pos                    = dev->drv->seek_pos;

    switch (cdb[0]) {
        case GPCMD_READ_CDDA:
        case GPCMD_READ_CDDA_MSF:
            alloc_length = 2852;
            cmd_stat = 1;
            if (dev->current_cdb[0] == GPCMD_READ_CDDA_MSF) {
                dev->sector_len = MSFtoLBA(cdb[7], cdb[8], cdb[9]) - 150;
                dev->sector_pos = MSFtoLBA(cdb[3], cdb[4], cdb[5]) - 150;

                dev->sector_len -= dev->sector_pos;
                dev->sector_len++;
            } else if (dev->current_cdb[0] == GPCMD_READ_CDDA) {
                dev->sector_len = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
                dev->sector_pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
            }

            if (dev->current_cdb[0] == GPCMD_READ_CDDA || dev->current_cdb[0] == GPCMD_READ_CDDA_MSF) {
                if (cdb[10] > 0x3) {
                    /* Illegal mode */
                    scsi_cdrom_invalid_field(dev, cdb[9]);
                    break;
                }
            }
            if (dev->sector_len > 0) {
                uint32_t max_len      = dev->sector_len;
                dev->requested_blocks = max_len;

                dev->packet_len = max_len * alloc_length;
                scsi_cdrom_buf_alloc(dev, dev->packet_len);

                scsi_cdrom_calculate_seek_diff(dev, pos);
                dev->drv->seek_pos  = dev->sector_pos;

                /* Any of these commands stop the audio playing. */
                cdrom_stop(dev->drv);

                if (dev->use_cdb_9 && ((dev->current_cdb[0] == GPCMD_READ_10) || (dev->current_cdb[0] == GPCMD_READ_12)))
                    dev->vendor_type = cdb[9] & 0xc0;
                else
                    dev->vendor_type = 0x00;

                dev->block_len  = 0xffffffff;
                dev->buffer_pos = 0x00000000;

                int ret      = scsi_cdrom_blocks(dev, 0);
                alloc_length = dev->requested_blocks * dev->block_len;

                if (ret > 0) {
                    dev->packet_len = alloc_length;

                    scsi_cdrom_set_buf_len(dev, BufLen,
                                           (int32_t *) &dev->packet_len);

                    scsi_cdrom_data_command_finish(dev, alloc_length,
                                                   dev->block_len,
                                                   alloc_length, 0);

                    if (dev->packet_status != PHASE_COMPLETE)
                        ui_sb_update_icon(SB_CDROM | dev->id, 1);
                    else
                        ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            break;
    }

    return cmd_stat;
}

static uint8_t
scsi_cdrom_command_chinon(void *sc, const uint8_t *cdb, UNUSED(int32_t *BufLen))
{
    scsi_cdrom_t *dev                    = (scsi_cdrom_t *) sc;
    uint8_t       cmd_stat               = 0x00;

    switch (cdb[0]) {
        default:
            break;

        case GPCMD_UNKNOWN_CHINON:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_stop(sc);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_EJECT_CHINON:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_stop(sc);
            cdrom_eject(dev->id);
            dev->toc_cached = 0;
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_STOP_CHINON:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_stop(sc);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;
    }

    return cmd_stat;
}

static void
scsi_cdrom_cache_toc(scsi_cdrom_t *dev)
{
    if (!dev->toc_cached) {
        dev->toc_cached         = 1;
        /* TODO: Advance properly. */
        dev->drv->seek_diff     = dev->drv->seek_pos + 150;
        dev->sector_pos         = -150;
        dev->drv->seek_pos      = -150;
        dev->requested_blocks   = 150;
        dev->drv->cached_sector = -1;
        dev->drv->subc_sector   = -1;
    }
}

static void
scsi_cdrom_one_sector_seek(scsi_cdrom_t *dev)
{
    if (!dev->was_cached) {
        dev->drv->seek_diff   = 0;
        dev->requested_blocks = 1;
    }
}

static void
scsi_cdrom_media_access_failed(scsi_cdrom_t *dev)
{
    ui_sb_update_icon(SB_CDROM | dev->id, 0);
    ui_sb_update_icon_write(SB_CDROM | dev->id, 0);
    scsi_cdrom_access_failed(dev);
}

static void
scsi_cdrom_read(scsi_common_t *sc)
{
    scsi_cdrom_t *dev       = (scsi_cdrom_t *) sc;
    const int osl           = dev->sector_len;

    dev->drv->cached_sector = -1;
    dev->block_len          = 0xffffffff;

    const int ret           = scsi_cdrom_blocks(dev, 0);

    dev->drv->seek_diff     = 0;

    if (ret > 0) {
        if (osl > 0)
            scsi_cdrom_set_period(dev);

        ui_sb_update_icon(SB_CDROM | dev->id,
                          (dev->packet_status != PHASE_COMPLETE));
    } else
        scsi_cdrom_media_access_failed(dev);
}

static void
scsi_cdrom_write(scsi_common_t *sc)
{
    scsi_cdrom_t *dev       = (scsi_cdrom_t *) sc;

    dev->drv->cached_sector = -1;
    dev->block_len          = 0xffffffff;

    const int ret           = scsi_cdrom_blocks(dev, 1);
    const int osl           = dev->sector_len;

    dev->drv->seek_diff     = 0;

    if (ret > 0) {
        if (osl > 0)
            scsi_cdrom_set_period(dev);

        ui_sb_update_icon_write(SB_CDROM | dev->id,
                                (dev->packet_status != PHASE_COMPLETE));
    } else
        scsi_cdrom_media_access_failed(dev);
}

static uint8_t
scsi_cdrom_command_dec_sony_texel(void *sc, const uint8_t *cdb, int32_t *BufLen)
{
    scsi_cdrom_t *dev                    = (scsi_cdrom_t *) sc;
    int           ret                    = 1;
    uint8_t       cmd_stat               = 0x00;
    uint32_t      pos                    = dev->drv->seek_pos;
    int           alloc_length           = 0;
    int           msf;
    int           len;
    int           max_len;

    switch (cdb[0]) {
        default:
            break;

        case GPCMD_READ_ALL_SUBCODES_PIONEER:
            cmd_stat = 1;
            alloc_length = 2852;

            if (!CD_STATUS_IS_AUDIO(dev->drv->cd_status)) {
                scsi_cdrom_illegal_mode(dev);
                break;
            }

            dev->sector_len = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
            dev->sector_pos = dev->drv->seek_pos;
            dev->sector_type = 1;
            dev->sector_flags = 0x100;

            if (dev->sector_len > 0) {
                uint32_t max_len      = dev->sector_len;
                dev->requested_blocks = max_len;

                dev->packet_len = max_len * alloc_length;
                scsi_cdrom_buf_alloc(dev, dev->packet_len);

                scsi_cdrom_calculate_seek_diff(dev, pos);
                dev->drv->seek_pos  = dev->sector_pos;

                dev->vendor_type = 0x00;

                dev->block_len  = 0xffffffff;
                dev->buffer_pos = 0x00000000;

                int ret      = scsi_cdrom_blocks(dev, 0);
                alloc_length = dev->requested_blocks * dev->block_len;

                if (ret > 0) {
                    dev->packet_len = alloc_length;

                    scsi_cdrom_set_buf_len(dev, BufLen,
                                           (int32_t *) &dev->packet_len);

                    scsi_cdrom_data_command_finish(dev, alloc_length,
                                                   dev->block_len,
                                                   alloc_length, 0);

                    if (dev->packet_status != PHASE_COMPLETE)
                        ui_sb_update_icon(SB_CDROM | dev->id, 1);
                    else
                        ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            break;

        case GPCMD_READ_CDDA:
        case GPCMD_READ_CDDA_MSF:
            cmd_stat = 1;
            alloc_length = 2852;
            if (dev->current_cdb[0] == GPCMD_READ_CDDA_MSF) {
                dev->sector_len = MSFtoLBA(cdb[7], cdb[8], cdb[9]) - 150;
                dev->sector_pos = MSFtoLBA(cdb[3], cdb[4], cdb[5]) - 150;

                dev->sector_len -= dev->sector_pos;
                dev->sector_len++;
            } else if (dev->current_cdb[0] == GPCMD_READ_CDDA) {
                dev->sector_len = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
                dev->sector_pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
            }

            if (dev->current_cdb[0] == GPCMD_READ_CDDA || dev->current_cdb[0] == GPCMD_READ_CDDA_MSF) {
                if (cdb[10] > 0x3) {
                    /* Illegal mode */
                    scsi_cdrom_invalid_field(dev, cdb[9]);
                    break;
                }
            }
            if (dev->sector_len > 0) {
                uint32_t max_len      = dev->sector_len;
                dev->requested_blocks = max_len;

                dev->packet_len = max_len * alloc_length;
                scsi_cdrom_buf_alloc(dev, dev->packet_len);

                scsi_cdrom_calculate_seek_diff(dev, pos);
                dev->drv->seek_pos  = dev->sector_pos;

                /* Any of these commands stop the audio playing. */
                cdrom_stop(dev->drv);

                if (dev->use_cdb_9 && ((dev->current_cdb[0] == GPCMD_READ_10) || (dev->current_cdb[0] == GPCMD_READ_12)))
                    dev->vendor_type = cdb[9] & 0xc0;
                else
                    dev->vendor_type = 0x00;

                dev->block_len  = 0xffffffff;
                dev->buffer_pos = 0x00000000;

                int ret      = scsi_cdrom_blocks(dev, 0);
                alloc_length = dev->requested_blocks * dev->block_len;

                if (ret > 0) {
                    dev->packet_len = alloc_length;

                    scsi_cdrom_set_buf_len(dev, BufLen,
                                           (int32_t *) &dev->packet_len);

                    scsi_cdrom_data_command_finish(dev, alloc_length,
                                                   dev->block_len,
                                                   alloc_length, 0);

                    if (dev->packet_status != PHASE_COMPLETE)
                        ui_sb_update_icon(SB_CDROM | dev->id, 1);
                    else
                        ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            break;

        case GPCMD_SET_ADDRESS_FORMAT_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            dev->drv->sony_msf = cdb[8] & 1;
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_TOC_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            msf             = dev->drv->sony_msf;

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];

            scsi_cdrom_buf_alloc(dev, 65536);

            if (dev->drv->ops == NULL)
                scsi_cdrom_not_ready(dev);
            else {
                len = cdrom_read_toc_sony(dev->drv, dev->buffer, cdb[5], msf, max_len);

                if (len == -1)
                    /* If the returned length is -1, this means cdrom_read_toc_sony() has encountered an error. */
                    scsi_cdrom_invalid_field(dev, dev->drv->inv_field);
                else {
                    scsi_cdrom_cache_toc(dev);

                    scsi_cdrom_set_buf_len(dev, BufLen, &len);
                    scsi_cdrom_data_command_finish(dev, len, len, len, 0);
                }
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_SUBCHANNEL_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = cdrom_position_cached(dev->drv);

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];
            msf = dev->drv->sony_msf;

            scsi_cdrom_log(dev->log, "Getting sub-channel type (%s), code-q = %02x\n",
                           msf ? "MSF" : "LBA", cdb[2] & 0x40);

            if (cdb[2] & 0x40) {
                scsi_cdrom_buf_alloc(dev, 9);
                memset(dev->buffer, 0, 9);
                len = 9;
                cdrom_get_current_subchannel_sony(dev->drv, dev->buffer, msf);
                scsi_cdrom_one_sector_seek(dev);
                len = MIN(len, max_len);
                scsi_cdrom_set_buf_len(dev, BufLen, &len);
                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                scsi_cdrom_log(dev->log, "Drive Status All done - callback set\n");
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_HEADER_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            len                   = (cdb[7] << 8) | cdb[8];
            dev->sector_len       = 1;
            dev->sector_pos       = (cdb[2] << 24) | (cdb[3] << 16) |
                                    (cdb[4] << 8) | cdb[5];
            dev->was_cached       = (dev->drv->cached_sector == dev->sector_pos);
            scsi_cdrom_log(dev->log, "READ HEADER SONY: Length: %i, LBA: %i\n",
                           dev->sector_len, dev->sector_pos);

            if (len > 0) {
                max_len               = 1;
                dev->requested_blocks = 1;

                dev->packet_len       = len;
                scsi_cdrom_buf_alloc(dev, 2352);

                scsi_cdrom_one_sector_seek(dev);

                /* Any of these commands stop the audio playing. */
                cdrom_stop(dev->drv);

                dev->vendor_type      = 0x00;

                dev->buffer_pos       = 0x00000000;

                ret = scsi_cdrom_blocks(dev, 0);

                if (ret > 0) {
                    len = MIN(4, len);

                    scsi_cdrom_set_buf_len(dev, BufLen, &len);

                    scsi_cdrom_data_command_finish(dev, len, len,
                                                   len, 0);

                    ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_PLAYBACK_STATUS_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];
            msf = dev->drv->sony_msf;

            scsi_cdrom_buf_alloc(dev, 18);

            len = 18;

            memset(dev->buffer, 0, 18);
            dev->buffer[0] = 0x00;                                    /* Reserved */
            dev->buffer[1] = 0x00;                                    /* Reserved */
            dev->buffer[2] = 0x00;                                    /* Audio Status data length */
            dev->buffer[3] = 0x00;                                    /* Audio Status data length */
            dev->buffer[4] = cdrom_get_audio_status_sony(dev->drv,    /* Audio status */
                                                         &dev->buffer[6], msf);
            dev->buffer[5] = 0x00;

            scsi_cdrom_log(dev->log, "Audio Status = %02x\n", dev->buffer[4]);

            len = MIN(len, max_len);
            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            cmd_stat = 0x01;
            break;

        case GPCMD_PAUSE_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            cdrom_audio_pause_resume(dev->drv, !(cdb[1] & 0x10));
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_PLAY_TRACK_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            msf = 3;
            if ((cdb[5] != 1) || (cdb[8] != 1))
                scsi_cdrom_illegal_mode(dev);
            else {
                const int     pos = cdb[4];

                if ((dev->drv->image_path[0] == 0x00) ||
                    !CD_STATUS_IS_AUDIO(dev->drv->cd_status))
                    scsi_cdrom_illegal_mode(dev);
                else {
                    /* In this case, len is unused so just pass a fixed value of 1 intead. */
                    const int ret         = cdrom_audio_play(dev->drv, pos, 1, msf);
                    dev->requested_blocks = 0;

                    scsi_cdrom_calculate_seek_diff(dev, dev->drv->seek_pos);
                    dev->sector_pos       = dev->drv->seek_pos;

                    if (ret)
                        scsi_cdrom_command_complete(dev);
                    else
                        scsi_cdrom_illegal_mode(dev);
                }
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_PLAY_MSF_SONY:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_MSF;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_MSF.
             */
            break;

        case GPCMD_PLAY_AUDIO_SONY:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_10;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_10.
             */
            break;

        case GPCMD_PLAYBACK_CONTROL_SONY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);

            len = (cdb[7] << 8) | cdb[8];
            if (len == 0) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                scsi_cdrom_log(dev->log, "PlayBack Control Sony All done - "
                               "callback set\n");
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            } else {
                scsi_cdrom_buf_alloc(dev, 65536);

                scsi_cdrom_set_buf_len(dev, BufLen, &len);
                scsi_cdrom_data_command_finish(dev, len, len, len, 1);
            }
            cmd_stat = 0x01;
            break;
    }

    return cmd_stat;
}

static uint8_t
scsi_cdrom_command_matsushita(void *sc, const uint8_t *cdb, UNUSED(int32_t *BufLen))
{
    scsi_cdrom_t  *dev      = (scsi_cdrom_t *) sc;
    const uint8_t  cmd_stat = 0x00;

    scsi_cdrom_log(dev->log,"Panasonic Command 0x%02X, Sense Key %02X, Asc %02X, Ascq %02X, "
                   "Unit attention: %i\n", cdb[0], scsi_cdrom_sense_key, scsi_cdrom_asc,
                   scsi_cdrom_ascq, dev->unit_attention);
    scsi_cdrom_log(dev->log,"Panasonic Request length: %04X\n", dev->tf->request_length);

    scsi_cdrom_log(dev->log,"Panasonic CDB: %02X %02X %02X %02X %02X %02X %02X "
                   "%02X %02X %02X %02X %02X\n",
                   cdb[0], cdb[1], cdb[2], cdb[3], cdb[4], cdb[5], cdb[6], cdb[7],
                   cdb[8], cdb[9], cdb[10], cdb[11]);

    switch (cdb[0]) {
        default:
            break;

        case GPCMD_READ_SUBCHANNEL_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_READ_SUBCHANNEL;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_READ_SUBCHANNEL.
             */
            break;

        case GPCMD_READ_TOC_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_READ_TOC_PMA_ATIP;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_READ_TOC_PMA_ATIP.
             */
            break;

        case GPCMD_READ_HEADER_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_READ_HEADER;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_READ_HEADER.
             */
            break;

        case GPCMD_PLAY_AUDIO_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_10;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_10.
             */
            break;

        case GPCMD_PLAY_AUDIO_MSF_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_MSF;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_MSF.
             */
            break;

        case GPCMD_PLAY_AUDIO_TRACK_INDEX_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_TRACK_INDEX;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_TRACK_INDEX.
             */
            break;

        case GPCMD_PLAY_AUDIO_TRACK_RELATIVE_10_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_TRACK_RELATIVE_10;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_TRACK_RELATIVE_10.
             */
            break;

        case GPCMD_PAUSE_RESUME_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_PAUSE_RESUME;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PAUSE_RESUME.
             */
            break;

        case GPCMD_PLAY_AUDIO_12_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_12;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_12.
             */
            break;

        case GPCMD_PLAY_AUDIO_TRACK_RELATIVE_12_MATSUSHITA:
            dev->current_cdb[0] = GPCMD_PLAY_AUDIO_TRACK_RELATIVE_12;
            /*
               Keep cmd_stat at 0x00, therefore, it's going to process it
               as GPCMD_PLAY_AUDIO_TRACK_RELATIVE_12.
             */
            break;
    }

    return cmd_stat;
}

static uint8_t
scsi_cdrom_command_nec(void *sc, const uint8_t *cdb, int32_t *BufLen)
{
    scsi_cdrom_t *dev                    = (scsi_cdrom_t *) sc;
    uint8_t       cmd_stat               = 0x00;
    int           pos;
    int           ret;
    int           len;
    int           alloc_length;

    scsi_cdrom_log(dev->log, "NEC Command 0x%02X, Sense Key %02X, Asc %02X, Ascq %02X, "
                   "Unit attention: %i\n", cdb[0], scsi_cdrom_sense_key, scsi_cdrom_asc,
                   scsi_cdrom_ascq, dev->unit_attention);
    scsi_cdrom_log(dev->log,"NEC Request length: %04X\n", dev->tf->request_length);

    scsi_cdrom_log(dev->log,"NEC CDB: %02X %02X %02X %02X %02X %02X %02X "
                   "%02X %02X %02X %02X %02X\n",
                   cdb[0], cdb[1], cdb[2], cdb[3], cdb[4], cdb[5], cdb[6], cdb[7],
                   cdb[8], cdb[9], cdb[10], cdb[11]);

    switch (cdb[0]) {
        default:
            break;

        case GPCMD_READ_CDDA_NEC:
            cmd_stat = 0x01;
            alloc_length = 2852;
            dev->sector_len = (cdb[7] << 8) | cdb[8];
            pos             = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];

            if (dev->sector_len > 0) {
                uint32_t max_len      = dev->sector_len;
                dev->requested_blocks = max_len;

                dev->packet_len = max_len * alloc_length;
                scsi_cdrom_buf_alloc(dev, dev->packet_len);

                scsi_cdrom_calculate_seek_diff(dev, pos);
                dev->sector_pos     = pos;
                dev->drv->seek_pos  = dev->sector_pos;

                /* Any of these commands stop the audio playing. */
                cdrom_stop(dev->drv);

                dev->vendor_type = 0x00;

                dev->block_len  = 0xffffffff;
                dev->buffer_pos = 0x00000000;

                int ret      = scsi_cdrom_blocks(dev, 0);
                alloc_length = dev->requested_blocks * dev->block_len;

                if (ret > 0) {
                    dev->packet_len = alloc_length;

                    scsi_cdrom_set_buf_len(dev, BufLen,
                                           (int32_t *) &dev->packet_len);

                    scsi_cdrom_data_command_finish(dev, alloc_length,
                                                   dev->block_len,
                                                   alloc_length, 0);

                    if (dev->packet_status != PHASE_COMPLETE)
                        ui_sb_update_icon(SB_CDROM | dev->id, 1);
                    else
                        ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            break;

        case GPCMD_NO_OPERATION_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_UNKNOWN_SCSI2_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_AUDIO_TRACK_SEARCH_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            dev->was_cached = 0;

            if ((dev->drv->image_path[0] == 0x00) || !CD_STATUS_IS_AUDIO(dev->drv->cd_status))
                scsi_cdrom_illegal_mode(dev);
            else {
                pos                 = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                ret                 = cdrom_audio_track_search(dev->drv, pos, cdb[9] & 0xc0, cdb[1] & 0x01);

                scsi_cdrom_calculate_seek_diff(dev, dev->drv->seek_pos);
                dev->sector_pos     = dev->drv->seek_pos;

                if (ret)
                    scsi_cdrom_command_complete(dev);
                else
                    scsi_cdrom_illegal_mode(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_PLAY_AUDIO_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            if ((dev->drv->image_path[0] == 0x00) || !CD_STATUS_IS_AUDIO(dev->drv->cd_status))
                ret = 0;
            else {
                pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                ret = cdrom_audio_play_toshiba(dev->drv, pos, cdb[9] & 0xc0);
                /* NEC's stop address is the last sector to play: CD_101
                 * sends start + length - 1, and Policenauts needs the
                 * play to stop on the next track's first sector. */
                if (ret && !(cdb[9] & 0x80))
                    dev->drv->cd_end++;
            }

            if (ret)
                scsi_cdrom_command_complete(dev);
             else
                scsi_cdrom_illegal_mode(dev);

            cmd_stat = 0x01;
            break;

        case GPCMD_STILL_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            cdrom_audio_pause_resume(dev->drv, 0x00);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_SET_STOP_TIME_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_CADDY_EJECT_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_stop(sc);
            cdrom_eject(dev->id);
            dev->toc_cached = 0;
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_SUBCODEQ_PLAYING_STATUS_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = cdrom_position_cached(dev->drv);

            alloc_length = cdb[1] & 0x1f;
            len          = 10;

            if (dev->drv->ops == NULL)
                scsi_cdrom_not_ready(dev);
            else if (alloc_length <= 0) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                scsi_cdrom_log(dev->log, "Subcode Q All done - callback set\n");
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            } else {
                scsi_cdrom_buf_alloc(dev, len);
                len = MIN(len, alloc_length);

                memset(dev->buffer, 0, len);
                dev->buffer[0] = cdrom_get_current_subcodeq_playstatus(dev->drv, &dev->buffer[1], 1);
                scsi_cdrom_one_sector_seek(dev);
                scsi_cdrom_log(dev->log, "Audio Status = %02x\n", dev->buffer[0]);

                scsi_cdrom_set_buf_len(dev, BufLen, &alloc_length);
                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_DISC_INFORMATION_NEC:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            /*
               NEC manual claims 4 bytes but the Linux kernel
               (namely sr_vendor.c) actually states otherwise.
             */
            len = ((cdb[1] & 0x03) == 0x03) ? 1022 : 4;
            if ((len == 1022) && ((cdb[2] == 0xa0) || (cdb[2] == 0xb0)))
                len = 22;

            scsi_cdrom_buf_alloc(dev, len);
            memset(dev->buffer, 0x00, len);

            if (dev->drv->ops == NULL) {
                /* No disc: report an empty TOC instead of failing, the PC-98 driver probes with this. */
                len = 4;
                scsi_cdrom_set_buf_len(dev, BufLen, &len);
                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
                cmd_stat = 0x01;
                break;
            }

            ret = cdrom_read_toc_nec(dev->drv, dev->buffer, cdb[2], cdb[1] & 0x03, len);
            if (ret) {
                scsi_cdrom_cache_toc(dev);

                scsi_cdrom_set_buf_len(dev, BufLen, &len);
                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            } else
                scsi_cdrom_invalid_field(dev, dev->drv->inv_field);

            cmd_stat = 0x01;
            break;
    }

    return cmd_stat;
}

static uint8_t
scsi_cdrom_command_pioneer(void *sc, const uint8_t *cdb, int32_t *BufLen)
{
    scsi_cdrom_t *dev                    = (scsi_cdrom_t *) sc;
    uint8_t       cmd_stat               = 0x00;
    int           pos;
    int           ret;
    int           len;
    int           max_len;
    int           alloc_length;

    scsi_cdrom_log(dev->log,"Pioneer Command 0x%02X, Sense Key %02X, Asc %02X, Ascq %02X, "
                   "Unit attention: %i\n", cdb[0], scsi_cdrom_sense_key, scsi_cdrom_asc,
                   scsi_cdrom_ascq, dev->unit_attention);
    scsi_cdrom_log(dev->log,"Pioneer Request length: %04X\n", dev->tf->request_length);

    scsi_cdrom_log(dev->log,"Pioneer CDB: %02X %02X %02X %02X %02X %02X %02X "
                   "%02X %02X %02X %02X %02X\n",
                   cdb[0], cdb[1], cdb[2], cdb[3], cdb[4], cdb[5], cdb[6], cdb[7],
                   cdb[8], cdb[9], cdb[10], cdb[11]);

    switch (cdb[0]) {
        default:
            break;

        case GPCMD_READ_ALL_SUBCODES_PIONEER:
            cmd_stat = 1;
            alloc_length = 2852;

            if (!CD_STATUS_IS_AUDIO(dev->drv->cd_status)) {
                scsi_cdrom_illegal_mode(dev);
                break;
            }

            dev->sector_len = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
            pos             = dev->drv->seek_pos;
            dev->sector_type = 1;
            dev->sector_flags = 0x100;

            if (dev->sector_len > 0) {
                uint32_t max_len      = dev->sector_len;
                dev->requested_blocks = max_len;

                dev->packet_len = max_len * alloc_length;
                scsi_cdrom_buf_alloc(dev, dev->packet_len);

                scsi_cdrom_calculate_seek_diff(dev, pos);
                dev->sector_pos     = pos;
                dev->drv->seek_pos  = dev->sector_pos;
                dev->vendor_type = 0x00;

                dev->block_len  = 0xffffffff;
                dev->buffer_pos = 0x00000000;

                int ret      = scsi_cdrom_blocks(dev, 0);
                alloc_length = dev->requested_blocks * dev->block_len;

                if (ret > 0) {
                    dev->packet_len = alloc_length;

                    scsi_cdrom_set_buf_len(dev, BufLen,
                                           (int32_t *) &dev->packet_len);

                    scsi_cdrom_data_command_finish(dev, alloc_length,
                                                   dev->block_len,
                                                   alloc_length, 0);

                    if (dev->packet_status != PHASE_COMPLETE)
                        ui_sb_update_icon(SB_CDROM | dev->id, 1);
                    else
                        ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            break;

        case GPCMD_READ_CDDA:
        case GPCMD_READ_CDDA_MSF:
        case GPCMD_READ_CDXA_PIONEER:
            cmd_stat = 1;
            alloc_length = 2852;
            if (dev->current_cdb[0] == GPCMD_READ_CDDA_MSF) {
                dev->sector_len = MSFtoLBA(cdb[7], cdb[8], cdb[9]) - 150;
                pos             = MSFtoLBA(cdb[3], cdb[4], cdb[5]) - 150;

                dev->sector_len -= pos;
                dev->sector_len++;
            } else {
                dev->sector_len = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
                pos             = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
            }

            if (dev->current_cdb[0] == GPCMD_READ_CDDA || dev->current_cdb[0] == GPCMD_READ_CDDA_MSF) {
                if (cdb[10] > 0x3) {
                    /* Illegal mode */
                    scsi_cdrom_invalid_field(dev, cdb[9]);
                    break;
                }
            }
            if (dev->sector_len > 0) {
                uint32_t max_len      = dev->sector_len;
                dev->requested_blocks = max_len;

                dev->packet_len = max_len * alloc_length;
                scsi_cdrom_buf_alloc(dev, dev->packet_len);

                scsi_cdrom_calculate_seek_diff(dev, pos);
                dev->sector_pos     = pos;
                dev->drv->seek_pos  = dev->sector_pos;

                /* Any of these commands stop the audio playing. */
                cdrom_stop(dev->drv);

                if (dev->use_cdb_9 && ((dev->current_cdb[0] == GPCMD_READ_10) || (dev->current_cdb[0] == GPCMD_READ_12)))
                    dev->vendor_type = cdb[9] & 0xc0;
                else
                    dev->vendor_type = 0x00;

                dev->block_len  = 0xffffffff;
                dev->buffer_pos = 0x00000000;

                int ret      = scsi_cdrom_blocks(dev, 0);
                alloc_length = dev->requested_blocks * dev->block_len;

                if (ret > 0) {
                    dev->packet_len = alloc_length;

                    scsi_cdrom_set_buf_len(dev, BufLen,
                                           (int32_t *) &dev->packet_len);

                    scsi_cdrom_data_command_finish(dev, alloc_length,
                                                   dev->block_len,
                                                   alloc_length, 0);

                    if (dev->packet_status != PHASE_COMPLETE)
                        ui_sb_update_icon(SB_CDROM | dev->id, 1);
                    else
                        ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            break;

        case GPCMD_MAGAZINE_EJECT_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_stop(sc);
            cdrom_eject(dev->id);
            dev->toc_cached = 0;
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_TOC_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];
            scsi_cdrom_buf_alloc(dev, 65536);

            ret = cdrom_read_toc_pioneer(dev->drv, dev->buffer, cdb[5], (cdb[9] >> 6) & 0x03);
            len = max_len;

            if (ret) {
                scsi_cdrom_cache_toc(dev);

                scsi_cdrom_set_buf_len(dev, BufLen, &len);
                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            } else
                scsi_cdrom_invalid_field(dev, dev->drv->inv_field);

            cmd_stat = 0x01;
            break;

        case GPCMD_READ_SUBCODEQ_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = cdrom_position_cached(dev->drv);

            alloc_length = cdb[7];
            alloc_length <<= 8;
            alloc_length |= cdb[8];
            len          = 9;

            if (dev->drv->ops == NULL)
                scsi_cdrom_not_ready(dev);
            else if (!alloc_length) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                scsi_cdrom_log(dev->log, "Subcode Q All done - callback set\n");
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            } else {
                scsi_cdrom_buf_alloc(dev, len);
                len = MIN(len, alloc_length);

                memset(dev->buffer, 0, len);
                cdrom_get_current_subcodeq(dev->drv, dev->buffer, 0);
                scsi_cdrom_one_sector_seek(dev);

                scsi_cdrom_set_buf_len(dev, BufLen, &alloc_length);
                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_AUDIO_TRACK_SEARCH_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            dev->was_cached = 0;

            if ((dev->drv->image_path[0] == 0x00) || !CD_STATUS_IS_AUDIO(dev->drv->cd_status))
                scsi_cdrom_illegal_mode(dev);
            else {
                pos                 = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                ret                 = cdrom_audio_track_search_pioneer(dev->drv, pos, cdb[9] & 0xc0, cdb[1] & 0x01);

                scsi_cdrom_calculate_seek_diff(dev, dev->drv->seek_pos);
                dev->sector_pos     = dev->drv->seek_pos;

                if (ret)
                    scsi_cdrom_command_complete(dev);
                else
                    scsi_cdrom_illegal_mode(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_PLAY_AUDIO_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            if ((dev->drv->image_path[0] == 0x00) || !CD_STATUS_IS_AUDIO(dev->drv->cd_status))
                ret = 0;
            else {
                pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                ret = cdrom_audio_play_pioneer(dev->drv, pos);
            }

            if (ret)
                scsi_cdrom_command_complete(dev);
            else
                scsi_cdrom_illegal_mode(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_PAUSE_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            cdrom_audio_pause_resume(dev->drv, !(cdb[1] & 0x10));
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_STOP_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_stop(sc);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_PLAYBACK_STATUS_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];

            scsi_cdrom_buf_alloc(dev, 6);

            len = 6;

            memset(dev->buffer, 0, 6);
            dev->buffer[0] = cdrom_get_audio_status_pioneer(dev->drv, &dev->buffer[1]); /*Audio status*/

            scsi_cdrom_log(dev->log, "Audio Status = %02x\n", dev->buffer[4]);

            len = MIN(len, max_len);
            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            cmd_stat = 0x01;
            break;

        case GPCMD_DRIVE_STATUS_PIONEER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            len = (cdb[9] | (cdb[8] << 8));
            scsi_cdrom_buf_alloc(dev, 65536);

            if (!(scsi_cdrom_drive_status_page_flags & (1LL << (uint64_t) (cdb[2] & 0x3f))))
                scsi_cdrom_invalid_field(dev, cdb[2]);
            else if (len <= 0) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                scsi_cdrom_log(dev->log, "Drive Status All done - callback set\n");
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            } else {
                memset(dev->buffer, 0, len);
                alloc_length = len;

                len = scsi_cdrom_drive_status(dev, dev->buffer, cdb[2]);
                len = MIN(len, alloc_length);

                scsi_cdrom_set_buf_len(dev, BufLen, &len);

                scsi_cdrom_log(dev->log, "Reading drive status page: %02X...\n",
                               cdb[2]);

                scsi_cdrom_data_command_finish(dev, len, len, alloc_length, 0);
            }
            cmd_stat = 0x01;
            break;
    }

    return cmd_stat;
}

static uint8_t
scsi_cdrom_command_toshiba(void *sc, const uint8_t *cdb, int32_t *BufLen)
{
    scsi_cdrom_t *dev                    = (scsi_cdrom_t *) sc;
    uint8_t       cmd_stat               = 0x00;
    int           pos;
    int           ret;
    int           len;
    int           alloc_length;

    scsi_cdrom_log(dev->log,"Toshiba Command 0x%02X, Sense Key %02X, Asc %02X, Ascq %02X, "
                   "Unit attention: %i\n", cdb[0], scsi_cdrom_sense_key, scsi_cdrom_asc,
                   scsi_cdrom_ascq, dev->unit_attention);
    scsi_cdrom_log(dev->log,"Toshiba Request length: %04X\n", dev->tf->request_length);

    scsi_cdrom_log(dev->log,"Toshiba CDB: %02X %02X %02X %02X %02X %02X %02X "
                   "%02X %02X %02X %02X %02X\n",
                   cdb[0], cdb[1], cdb[2], cdb[3], cdb[4], cdb[5], cdb[6], cdb[7],
                   cdb[8], cdb[9], cdb[10], cdb[11]);

    switch (cdb[0]) {
        default:
            break;

        case GPCMD_NO_OPERATION_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_AUDIO_TRACK_SEARCH_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            dev->was_cached = 0;

            if ((dev->drv->image_path[0] == 0x00) || !CD_STATUS_IS_AUDIO(dev->drv->cd_status)) {
                scsi_cdrom_illegal_mode(dev);
                break;
            }
            pos                 = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
            ret                 = cdrom_audio_track_search(dev->drv, pos, cdb[9] & 0xc0, cdb[1] & 1);

            scsi_cdrom_calculate_seek_diff(dev, dev->drv->seek_pos);
            dev->sector_pos     = dev->drv->seek_pos;

            if (ret)
                scsi_cdrom_command_complete(dev);
            else
                scsi_cdrom_illegal_mode(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_PLAY_AUDIO_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            if ((dev->drv->image_path[0] == 0x00) || !CD_STATUS_IS_AUDIO(dev->drv->cd_status))
                scsi_cdrom_illegal_mode(dev);
            else {
                pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                ret = cdrom_audio_play_toshiba(dev->drv, pos, cdb[9] & 0xc0);

                if (ret)
                    scsi_cdrom_command_complete(dev);
                else
                    scsi_cdrom_illegal_mode(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_STILL_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            cdrom_audio_pause_resume(dev->drv, 0x00);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_SET_STOP_TIME_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_CADDY_EJECT_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_stop(sc);
            cdrom_eject(dev->id);
            dev->toc_cached = 0;
            scsi_cdrom_command_complete(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_SUBCODEQ_PLAYING_STATUS_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = cdrom_position_cached(dev->drv);

            alloc_length = cdb[1] & 0x1f;
            len          = 10;

            if (dev->drv->ops == NULL)
                scsi_cdrom_not_ready(dev);
            else if (alloc_length <= 0) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                scsi_cdrom_log(dev->log, "Subcode Q All done - callback set\n");
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            } else {
                scsi_cdrom_buf_alloc(dev, len);
                len = MIN(len, alloc_length);

                memset(dev->buffer, 0, len);
                dev->buffer[0] = cdrom_get_current_subcodeq_playstatus(dev->drv, &dev->buffer[1], 0);
                scsi_cdrom_one_sector_seek(dev);
                scsi_cdrom_log(dev->log, "Audio Status = %02x\n", dev->buffer[0]);

                scsi_cdrom_set_buf_len(dev, BufLen, &alloc_length);
                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_DISC_INFORMATION_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            scsi_cdrom_buf_alloc(dev, 4);

            if (dev->drv->ops == NULL)
                scsi_cdrom_not_ready(dev);
            else {
                ret = cdrom_read_disc_info_toc(dev->drv, dev->buffer, cdb[2], cdb[1] & 3);
                len = 4;
                if (ret) {
                    scsi_cdrom_cache_toc(dev);

                    scsi_cdrom_set_buf_len(dev, BufLen, &len);
                    scsi_cdrom_data_command_finish(dev, len, len, len, 0);
                } else
                    scsi_cdrom_invalid_field(dev, dev->drv->inv_field);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_CDROM_MODE_TOSHIBA:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = cdrom_position_cached(dev->drv);

            scsi_cdrom_buf_alloc(dev, 1);

            alloc_length    = 1;

            len             = alloc_length;
            dev->buffer[0]  = cdrom_get_current_mode(dev->drv);

            scsi_cdrom_one_sector_seek(dev);

            scsi_cdrom_set_buf_len(dev, BufLen, &len);
            scsi_cdrom_data_command_finish(dev, len, len, len, 0);

            cmd_stat = 0x01;
            break;
    }

    return cmd_stat;
}

static int
scsi_cdrom_philips_write_info(const scsi_cdrom_t *dev, cdrom_write_info_t *wi)
{
    if (!dev->drv->blank_media || (dev->drv->ops == NULL) ||
        (dev->drv->ops->get_write_info == NULL))
        return -1;

    memset(wi, 0x00, sizeof(cdrom_write_info_t));
    dev->drv->ops->get_write_info(dev->drv->local, wi);

    return (wi->state == CD_WSTATE_CLOSED) ? -1 : 0;
}

static void
scsi_cdrom_philips_status(scsi_cdrom_t *dev)
{
    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
    scsi_cdrom_command_complete(dev);
}

static void
scsi_cdrom_philips_error(scsi_cdrom_t *dev, const uint8_t key, const uint8_t asc)
{
    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
    scsi_cdrom_error_common(dev, key, asc, 0x00, 0x00000000);
}

static void
scsi_cdrom_philips_data_in(scsi_cdrom_t *dev, int32_t *BufLen, const int size, const int alloc)
{
    int32_t len = MIN(size, alloc);

    if (len <= 0)
        scsi_cdrom_philips_status(dev);
    else {
        scsi_cdrom_dump(dev, "Philips response", dev->buffer, len);
        scsi_cdrom_set_buf_len(dev, BufLen, &len);
        scsi_cdrom_data_command_finish(dev, len, len, len, 0);
    }
}

/*
   The recorders have no write parameters page, the shadow of it that the generic
   write code reads is filled in here from the track mode of a WRITE TRACK or of page 21.
 */
static int
scsi_cdrom_philips_start_write(scsi_cdrom_t *dev, const int raw, const int aud, const int mode,
                               const int copy, const int mix)
{
    uint8_t *p   = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE];
    int      dbt;

    if (mix || (copy == 0x03))
        return -1;

    if (aud || raw)
        dbt = 0x00;
    else if (mode == 1)
        dbt = 0x08;
    else if (mode == 2)  switch (dev->drv->sector_size) {
        case 2336:
            dbt = 0x09;
            break;
        case 2056:
            dbt = 0x0b;
            break;
        case 2324:
            dbt = 0x0c;
            break;
        case 2332:
            dbt = 0x0d;
            break;
        default:
            dbt = 0x0a;
            break;
    } else
        return -1;

    p[2] = dev->philips_inc ? 0x00 : ((raw && !aud) ? 0x03 : 0x01);

    if (dev->ms_pages_saved.pages[GPMODE_SPEED_PAGE_PHILIPS][3] & 0x01)
        p[2] |= 0x10;

    p[3] = (aud ? ((mode & 0x01) ? 0x01 : 0x00) : 0x04) | ((copy != 0x00) ? 0x02 : 0x00);
    p[4] = dbt;

    dev->philips_in_seq = 1;
    dev->philips_audio  = aud && !raw;

    return 0;
}

static int
scsi_cdrom_philips_start_page_write(scsi_cdrom_t *dev)
{
    const uint8_t pg = dev->ms_pages_saved.pages[GPMODE_WRITE_TRACK_PAGE_PHILIPS][3];

    return scsi_cdrom_philips_start_write(dev, !!(pg & 0x10), !!(pg & 0x04), pg & 0x03,
                                          (pg >> 5) & 0x03, !!(pg & 0x08));
}

static void
scsi_cdrom_philips_track_info(scsi_cdrom_t *dev, int32_t *BufLen, const uint8_t *cdb)
{
    cdrom_write_info_t wi;
    uint8_t            mmc_cdb[12] = { 0x00 };
    uint8_t            mmc[36]     = { 0x00 };
    uint8_t           *b;
    uint32_t           start;
    uint32_t           length;
    uint32_t           free_blocks;
    uint32_t           packet;
    uint8_t            flags;
    uint8_t            status;
    uint8_t            ctl;
    uint8_t            incr;
    int                tracks = 0;
    int                blank  = !scsi_cdrom_philips_write_info(dev, &wi);

    mmc_cdb[1] = 0x01;
    mmc_cdb[5] = cdb[5];

    /* Blank media returns a shorter block, with the rest left zeroed. */
    if (cdrom_read_track_information(dev->drv, mmc_cdb, mmc) < 28) {
        scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0x81);
        return;
    }

    if (blank)
        tracks = wi.track_packet ? wi.next_track : (wi.next_track - 1);
    else {
        uint8_t rti[65536] = { 0 };
        int     num        = 0;

        dev->drv->ops->get_raw_track_info(dev->drv->local, &num, rti);

        for (int i = 0; i < num; i++) {
            const raw_track_info_t *t = (const raw_track_info_t *) &(rti[i * sizeof(raw_track_info_t)]);

            if ((t->point >= 1) && (t->point <= 99))
                tracks++;
        }
    }

    scsi_cdrom_buf_alloc(dev, 64);
    b = dev->buffer;
    memset(b, 0x00, 20);

    flags       = mmc[6];
    ctl         = mmc[5] & 0x0f;
    start       = (mmc[8] << 24) | (mmc[9] << 16) | (mmc[10] << 8) | mmc[11];
    free_blocks = (mmc[16] << 24) | (mmc[17] << 16) | (mmc[18] << 8) | mmc[19];
    packet      = (mmc[20] << 24) | (mmc[21] << 16) | (mmc[22] << 8) | mmc[23];
    length      = blank ? 0 : ((mmc[24] << 24) | (mmc[25] << 16) | (mmc[26] << 8) | mmc[27]);

    /* The unwritten area has no start address, and reports what would be written: Mode 1 data. */
    if (blank && (flags & 0x40) && !(flags & 0xa0)) {
        start = 0;
        ctl   = 0x04;
        flags = (flags & 0xf0) | 0x01;
    }

    if (blank && (flags & 0x80))
        status = 0x00;
    else if (blank && (flags & 0x20))
        status = 0x01;
    else if (blank && (flags & 0x40))
        status = 0x00;
    else
        status = (ctl & 0x04) ? 0x02 : 0x0f;

    incr = (blank ? 0x08 : 0x00) | ((flags & 0x10) ? 0x04 : 0x00);

    b[0]  = 0x13;
    b[1]  = tracks;
    b[2]  = start >> 24;
    b[3]  = start >> 16;
    b[4]  = start >> 8;
    b[5]  = start;
    b[6]  = length >> 24;
    b[7]  = length >> 16;
    b[8]  = length >> 8;
    b[9]  = length;
    b[10] = (status << 4) | ctl;
    b[11] = (incr << 4) | (flags & 0x0f);
    b[12] = free_blocks >> 24;
    b[13] = free_blocks >> 16;
    b[14] = free_blocks >> 8;
    b[15] = free_blocks;
    b[16] = packet >> 24;
    b[17] = packet >> 16;
    b[18] = packet >> 8;
    b[19] = packet;

    scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
    scsi_cdrom_philips_data_in(dev, BufLen, 20, cdb[8]);
}

static uint8_t
scsi_cdrom_command_philips(void *sc, const uint8_t *cdb, int32_t *BufLen)
{
    scsi_cdrom_t      *dev      = (scsi_cdrom_t *) sc;
    cdrom_write_info_t wi;
    uint8_t            cmd_stat = 0x00;
    uint32_t           lba;
    int                have_wi;
    int                len;

    scsi_cdrom_log(dev->log, "Philips Command 0x%02X, Sense Key %02X, Asc %02X, Ascq %02X, "
                   "Unit attention: %i\n", cdb[0], scsi_cdrom_sense_key, scsi_cdrom_asc,
                   scsi_cdrom_ascq, dev->unit_attention);

    /* After a WRITE TRACK, WRITE SESSION or the first WRITE, only a few commands are allowed. */
    if (dev->philips_in_seq && !dev->philips_internal) switch (cdb[0]) {
        case GPCMD_TEST_UNIT_READY:
        case GPCMD_REQUEST_SENSE:
        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
        case GPCMD_FIRST_WRITABLE_ADDRESS_PHILIPS:
            break;

        case GPCMD_SYNCHRONIZE_CACHE:
            dev->philips_in_seq = 0;
            return 0;

        default:
            scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0x2c);
            return 1;
    }

    have_wi = !scsi_cdrom_philips_write_info(dev, &wi);

    switch (cdb[0]) {
        default:
            break;

        case GPCMD_READ_SUBCHANNEL:
            if (cdb[3] == 0xf0) {
                len = (cdb[7] << 8) | cdb[8];

                scsi_cdrom_buf_alloc(dev, 128);
                memset(dev->buffer, 0x00, 12);

                dev->buffer[1] = cdrom_get_current_status(dev->drv);
                dev->buffer[3] = 0x08;
                dev->buffer[4] = 0xf0;
                dev->buffer[7] = 0x40;    /* Unrestricted use. */

                if (!(cdb[2] & 0x40))
                    scsi_cdrom_invalid_field(dev, cdb[2]);
                else {
                    scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
                    scsi_cdrom_philips_data_in(dev, BufLen, 12, len);
                }
                cmd_stat = 0x01;
            } else if (cdb[3] == 0xf1) {
                /* None of the emulated recorders have a bar code reader. */
                if (cdb[2] & 0x40)
                    scsi_cdrom_invalid_field(dev, cdb[2]);
                else
                    scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xc0);
                cmd_stat = 0x01;
            }
            break;

        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
            if (dev->philips_internal)
                break;

            /* Mixed form 1 and form 2 blocks are not supported. */
            if (cdb[(cdb[0] == GPCMD_WRITE_6) ? 5 : 9] & 0x40) {
                scsi_cdrom_invalid_field(dev, cdb[(cdb[0] == GPCMD_WRITE_6) ? 5 : 9]);
                cmd_stat = 0x01;
            } else if (!dev->philips_in_seq && scsi_cdrom_philips_start_page_write(dev)) {
                scsi_cdrom_invalid_field(dev, dev->ms_pages_saved.pages[GPMODE_WRITE_TRACK_PAGE_PHILIPS][3]);
                cmd_stat = 0x01;
            } else if (!scsi_cdrom_philips_write_info(dev, &wi)) {
                /* The recorder ignores the address and writes at the next writable one. */
                uint8_t *w = (uint8_t *) cdb;

                if (cdb[0] == GPCMD_WRITE_6) {
                    w[1] = (w[1] & 0xe0) | ((wi.nwa >> 16) & 0x1f);
                    w[2] = wi.nwa >> 8;
                    w[3] = wi.nwa;
                } else {
                    w[2] = wi.nwa >> 24;
                    w[3] = wi.nwa >> 16;
                    w[4] = wi.nwa >> 8;
                    w[5] = wi.nwa;
                }
                memcpy(dev->current_cdb, cdb, 12);
            }
            break;

        case GPCMD_READ_OPC_INFO_PHILIPS:
            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0x82);
            else {
                /* There is no laser to calibrate, so no OPC values are ever valid. */
                scsi_cdrom_buf_alloc(dev, 16);
                memset(dev->buffer, 0x00, 10);
                dev->buffer[0] = 0x09;

                scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
                scsi_cdrom_philips_data_in(dev, BufLen, 10, 10);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_WRITE_OPC_INFO_PHILIPS:
            len = (cdb[7] << 8) | cdb[8];

            if (len == 0)
                scsi_cdrom_philips_status(dev);
            else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);
                scsi_cdrom_buf_alloc(dev, 65536);
                scsi_cdrom_set_buf_len(dev, BufLen, &len);

                dev->total_length = len;

                scsi_cdrom_data_command_finish(dev, len, len, len, 1);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_FIRST_WRITABLE_ADDRESS_PHILIPS:
            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa3);
            else if (((cdb[2] & 0x7f) > 99) ||
                     (((cdb[2] & 0x7f) != 0) && (wi.free_blocks == 0)))
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0x81);
            else {
                lba = dev->philips_in_seq ? dev->sector_pos : wi.nwa;

                scsi_cdrom_buf_alloc(dev, 16);
                memset(dev->buffer, 0x00, 6);
                dev->buffer[0] = 0x05;
                dev->buffer[1] = lba >> 24;
                dev->buffer[2] = lba >> 16;
                dev->buffer[3] = lba >> 8;
                dev->buffer[4] = lba;

                scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
                scsi_cdrom_philips_data_in(dev, BufLen, 6, cdb[8]);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_FORMAT_TRACK_PHILIPS: {
            const int rt   = !!(cdb[2] & 0x80);
            const int tao  = !!(cdb[2] & 0x40);
            const int fp   = !!(cdb[2] & 0x20);
            const int mode = cdb[2] & 0x07;

            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa3);
            else if ((mode < 1) || (mode > 2) || (tao && !rt))
                scsi_cdrom_invalid_field(dev, cdb[2]);
            else if (rt && ((((uint32_t) cdb[5] << 24) | (cdb[6] << 16) | (cdb[7] << 8) | cdb[8]) != 0) &&
                     cdrom_reserve_track(dev->drv, ((uint32_t) cdb[5] << 24) | (cdb[6] << 16) |
                                                   (cdb[7] << 8) | cdb[8]))
                scsi_cdrom_invalid_field(dev, cdb[5]);
            else {
                dev->philips_inc    = !rt;
                dev->philips_packet = (fp && !rt) ? ((cdb[3] << 8) | cdb[4]) : 0;

                dev->ms_pages_saved.pages[GPMODE_WRITE_TRACK_PAGE_PHILIPS][3] =
                    (dev->ms_pages_saved.pages[GPMODE_WRITE_TRACK_PAGE_PHILIPS][3] & ~0x03) | mode;

                scsi_cdrom_philips_status(dev);
            }
            cmd_stat = 0x01;
            break;
        }

        case GPCMD_RESERVE_TRACK_PHILIPS:
            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa3);
            else if (cdrom_reserve_track(dev->drv, ((uint32_t) cdb[5] << 24) | (cdb[6] << 16) |
                                                   (cdb[7] << 8) | cdb[8]))
                scsi_cdrom_invalid_field(dev, cdb[5]);
            else {
                dev->philips_inc = 0;
                scsi_cdrom_philips_status(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_TRACK_INFO_PHILIPS:
            scsi_cdrom_philips_track_info(dev, BufLen, cdb);
            cmd_stat = 0x01;
            break;

        case GPCMD_WRITE_TRACK_PHILIPS: {
            const uint8_t flags = cdb[6];
            uint8_t       wcdb[12] = { 0x00 };

            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa3);
            else if ((cdb[9] & 0x40) ||
                     scsi_cdrom_philips_start_write(dev, !!(flags & 0x10), !!(flags & 0x04), flags & 0x03,
                                                    (flags >> 5) & 0x03, !!(flags & 0x08)))
                scsi_cdrom_invalid_field(dev, flags);
            else {
                /* The data is taken as a WRITE (10) that starts at the next writable address. */
                wcdb[0] = GPCMD_WRITE_10;
                wcdb[2] = wi.nwa >> 24;
                wcdb[3] = wi.nwa >> 16;
                wcdb[4] = wi.nwa >> 8;
                wcdb[5] = wi.nwa;
                wcdb[7] = cdb[7];
                wcdb[8] = cdb[8];

                dev->philips_internal = 1;
                scsi_cdrom_command((scsi_common_t *) dev, wcdb);
                dev->philips_internal = 0;
            }
            cmd_stat = 0x01;
            break;
        }

        case GPCMD_MEDIUM_LOAD_UNLOAD_PHILIPS:
            if (cdb[8] & 0x01)
                cdrom_eject(dev->id);
            else
                cdrom_reload(dev->id);

            scsi_cdrom_philips_status(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_FINISH_TRACK_PHILIPS:
            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa3);
            else if (!wi.track_packet)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0x81);
            else if (cdrom_write_to_toc(dev->drv, wi.next_track))
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0x82);
            else {
                dev->toc_cached = 0;
                scsi_cdrom_philips_status(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_FIXATION_PHILIPS:
            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa3);
            else if ((wi.state == CD_WSTATE_BLANK) && (wi.next_track <= 1))
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xb1);
            else if (wi.track_packet || wi.after_reserved)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa9);
            else {
                if (dev->ms_pages_saved.pages[GPMODE_SPEED_PAGE_PHILIPS][3] & 0x01)
                    cdrom_write_to_toc(dev->drv, CD_WTOC_ABORT);
                else
                    cdrom_write_to_toc(dev->drv, (cdb[8] & 0x08) ? CD_WTOC_CLOSE_SESSION :
                                                                   CD_WTOC_CLOSE_DISC);

                dev->philips_inc = 0;
                dev->toc_cached  = 0;
                scsi_cdrom_philips_status(dev);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_UPDATE_PMA_PHILIPS:
        case GPCMD_RECOVER_PHILIPS:
            scsi_cdrom_philips_status(dev);
            cmd_stat = 0x01;
            break;

        case GPCMD_SEND_ABSORPTION_ERRORS_PHILIPS:
            scsi_cdrom_buf_alloc(dev, 16);
            memset(dev->buffer, 0x00, 4);
            dev->buffer[1] = 0x02;

            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            scsi_cdrom_philips_data_in(dev, BufLen, 4, (cdb[7] << 8) | cdb[8]);
            cmd_stat = 0x01;
            break;

        case GPCMD_WRITE_SESSION_PHILIPS:
            len = (cdb[7] << 8) | cdb[8];

            if (!have_wi)
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xa3);
            else if ((wi.state != CD_WSTATE_BLANK) || (wi.next_track > 1))
                scsi_cdrom_philips_error(dev, SENSE_ILLEGAL_REQUEST, 0xb8);
            else if (len == 0)
                scsi_cdrom_invalid_field(dev, cdb[7]);
            else {
                uint8_t *p = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE];

                p[2] = 0x02 | ((dev->ms_pages_saved.pages[GPMODE_SPEED_PAGE_PHILIPS][3] & 0x01) ? 0x10 : 0x00);
                p[3] = (cdb[6] & 0x10) ? 0x80 : 0x00;
                p[4] = 0x00;

                dev->philips_in_seq = 1;

                scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);
                scsi_cdrom_buf_alloc(dev, 65536);
                scsi_cdrom_set_buf_len(dev, BufLen, &len);

                dev->total_length = len;

                scsi_cdrom_data_command_finish(dev, len, len, len, 1);
            }
            cmd_stat = 0x01;
            break;

        case GPCMD_READ_SESSION_INFO_PHILIPS:
            scsi_cdrom_buf_alloc(dev, 16);
            memset(dev->buffer, 0x00, 4);

            /* The lead-in is always the same size, the lead-out of the first session is longer. */
            len = (have_wi && (wi.sessions > 1)) ? 2250 : 6750;

            dev->buffer[0] = 4500 >> 8;
            dev->buffer[1] = 4500 & 0xff;
            dev->buffer[2] = len >> 8;
            dev->buffer[3] = len & 0xff;

            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            scsi_cdrom_philips_data_in(dev, BufLen, 4, cdb[8]);
            cmd_stat = 0x01;
            break;
    }

    return cmd_stat;
}

void
scsi_cdrom_command(scsi_common_t *sc, const uint8_t *cdb)
{
    scsi_cdrom_t *dev                    = (scsi_cdrom_t *) sc;
    int           pos                    = dev->drv->seek_pos;
    int           idx                    = 0;
    int           ret                    = 1;
    int32_t       blen                   = 65536;
    uint8_t       scsi_bus               = (dev->drv->scsi_device_id >> 4) & 0x0f;
    uint8_t       scsi_id                = dev->drv->scsi_device_id & 0x0f;
    char          model[2048]            = { 0 };
    int           msf;
    int           block_desc;
    int           len;
    int           max_len;
    int           used_len;
    int           alloc_length;
    int           size_idx;
    uint32_t      feature;
    unsigned      preamble_len;
    int           toc_format;
    int32_t      *BufLen;

    dev->was_cached  = -1;
    dev->sectors_num = 1;

    if (dev->drv->bus_type == CDROM_BUS_SCSI) {
        BufLen = &scsi_devices[scsi_bus][scsi_id].buffer_length;
        dev->tf->status &= ~ERR_STAT;
    } else {
        BufLen     = &blen;
        dev->tf->error = 0;
    }

    dev->packet_len  = 0;
    dev->request_pos = 0;

    dev->block_len   = 0;

    memcpy(dev->current_cdb, cdb, 12);

    if (dev->pd != NULL) {
        int role = scsi_pd_resolve_role(dev, cdb);
        /* Remember the LUN so the data phases and autosense go to it. */
        dev->active_lun = (uint8_t) role;
        if (role == PD_ROLE_PD) {
            scsi_pd_command(dev, cdb, BufLen);
            return;
        }
        if (role == PD_ROLE_INVALID) {
            scsi_pd_handle_invalid_lun(dev, cdb, BufLen);
            return;
        }
    }

#if ENABLE_SCSI_CDROM_LOG == 2
        scsi_cdrom_log(dev->log, "Command 0x%02X, Sense Key %02X, Asc %02X, Ascq %02X, "
                       "Unit attention: %i\n", cdb[0], scsi_cdrom_sense_key, scsi_cdrom_asc,
                       scsi_cdrom_ascq, dev->unit_attention);
        scsi_cdrom_log(dev->log, "Request length: %04X\n", dev->tf->request_length);

        scsi_cdrom_log(dev->log, "CDB: %02X %02X %02X %02X %02X %02X %02X "
                       "%02X %02X %02X %02X %02X\n",
                       cdb[0], cdb[1], cdb[2], cdb[3], cdb[4], cdb[5], cdb[6], cdb[7],
                       cdb[8], cdb[9], cdb[10], cdb[11]);
#endif

    msf                   = cdb[1] & 2;
    dev->sector_len       = 0;
    dev->requested_blocks = 0;

    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

    /*
       This handles the Not Ready/Unit Attention check if it has to be
       handled at this point.
     */
    if (scsi_cdrom_pre_execution_check(dev, cdb) == 0)
        return;

    if (cdb[0] != GPCMD_REQUEST_SENSE) {
        /* Clear the sense stuff as per the spec. */
        scsi_cdrom_sense_clear(dev, cdb[0]);
    }

    if ((dev->ven_cmd == NULL) ||
        (dev->ven_cmd(sc, cdb, BufLen) == 0x00))  switch (dev->current_cdb[0]) {
        case GPCMD_TEST_UNIT_READY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_REZERO_UNIT:
            dev->was_cached                   = 0;
            scsi_cdrom_stop(sc);
            dev->requested_blocks             = 0;
            scsi_cdrom_calculate_seek_diff(dev, 0);
            cdrom_seek(dev->drv, 0, 0);
            dev->sector_pos                   = dev->drv->seek_pos;
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            break;

        case GPCMD_REQUEST_SENSE:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            max_len = cdb[4];

            if (!max_len) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
                break;
            }

            scsi_cdrom_buf_alloc(dev, 256);
            scsi_cdrom_set_buf_len(dev, BufLen, &max_len);
            scsi_cdrom_request_sense(dev, dev->buffer, max_len);
            scsi_cdrom_data_command_finish(dev, 18, 18, cdb[4], 0);
            break;

        case GPCMD_SET_SPEED:
            scsi_cdrom_set_speed(dev, cdb);
            break;

        case GPCMD_SCAN_PIONEER:
        case GPCMD_AUDIO_SCAN:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            dev->was_cached = 0;

            if ((dev->drv->image_path[0] == 0x00) ||
                !CD_STATUS_IS_AUDIO(dev->drv->cd_status)) {
                scsi_cdrom_illegal_mode(dev);
                break;
            }

            pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
            ret = cdrom_audio_scan(dev->drv, pos);

            scsi_cdrom_calculate_seek_diff(dev, dev->drv->seek_pos);
            dev->sector_pos       = dev->drv->seek_pos;

            if (ret)
                scsi_cdrom_command_complete(dev);
            else
                scsi_cdrom_illegal_mode(dev);
            break;

        case GPCMD_MECHANISM_STATUS: {
            const int changer = cdrom_is_nec_changer(dev->drv);
            const int response_len = changer ? (8 + 4 * NEC_CHANGER_SLOTS) : 8;
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            /* SFF-8020i allocation length uses bytes 8-9. */
            len = (cdb[8] << 8) | cdb[9];
            scsi_cdrom_buf_alloc(dev, response_len);
            scsi_cdrom_set_buf_len(dev, BufLen, &len);
            memset(dev->buffer, 0, response_len);
            dev->buffer[5] = changer ? NEC_CHANGER_SLOTS : 1;
            if (changer) {
                dev->buffer[0] = dev->drv->changer_slot & 0x1f;
                dev->buffer[7] = NEC_CHANGER_SLOTS * 4;
                for (int slot = 0; slot < NEC_CHANGER_SLOTS; slot++) {
                    dev->buffer[8 + slot * 4] =
                        (dev->drv->changer_images[slot][0] ? 0x80 : 0x00) |
                        (dev->drv->changer_changed[slot] ? 0x01 : 0x00);
                }
            }
            scsi_cdrom_data_command_finish(dev, response_len, response_len, len, 0);
            break;
        }

        case 0xa6: { /* ATAPI LOAD/UNLOAD CD: NEC MultiSpin */
            if (!cdrom_is_nec_changer(dev->drv)) {
                scsi_cdrom_illegal_opcode(dev, cdb[0]);
                break;
            }
            if ((cdb[1] & ~0x01) || (cdb[4] & ~0x03)) {
                scsi_cdrom_invalid_field(dev, cdb[4]);
                break;
            }
            const int action = cdb[4] & 0x03;
            if (action == 3) {
                if (cdb[8] >= NEC_CHANGER_SLOTS) {
                    scsi_cdrom_invalid_field(dev, cdb[8]);
                    break;
                }
                (void) cdrom_changer_select(dev->id, cdb[8]);
                if (dev->drv->ops == NULL) {
                    scsi_cdrom_not_ready(dev);
                    break;
                }
            } else if (action == 2) {
                if (!dev->drv->changer_loaded || (dev->drv->ops == NULL)) {
                    scsi_cdrom_invalid_field(dev, cdb[8]);
                    break;
                }
                cdrom_changer_unload(dev->id);
            } else if (action == 1) {
                scsi_cdrom_invalid_field(dev, cdb[4]);
                break;
            } else {
                cdrom_stop(dev->drv);
            }
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            break;
        }

        case GPCMD_READ_TOC_PMA_ATIP:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];

            scsi_cdrom_buf_alloc(dev, 65536);

            toc_format = cdb[2] & 0xf;

            if (toc_format == 0)
                toc_format = (cdb[9] >> 6) & 3;

            if (dev->drv->ops == NULL)
                scsi_cdrom_not_ready(dev);
            else if (toc_format < 3) {
                // Blank discs return invalid field when asked for a TOC
                if (cdrom_is_blank(dev->drv)) {
                    /* The Philips recorders report that they were unable to read the TOC. */
                    if (dev->drv->is_philips)
                        scsi_cdrom_philips_error(dev, SENSE_MEDIUM_ERROR, 0x57);
                    else
                        scsi_cdrom_invalid_field(dev, toc_format);
                    break;
                }

                len = cdrom_read_toc(dev->drv, dev->buffer, toc_format, cdb[6], msf, max_len);

                if (len > 0)
                    scsi_cdrom_dump(dev, "READ TOC", dev->buffer, len);

                /* If the returned length is -1, this means cdrom_read_toc() has encountered an error. */
                if (len == -1)
                    scsi_cdrom_invalid_field(dev, dev->drv->inv_field);
                else {
                    scsi_cdrom_cache_toc(dev);

                    scsi_cdrom_set_buf_len(dev, BufLen, &len);
                    scsi_cdrom_data_command_finish(dev, len, len, len, 0);
                }
            } else if ((toc_format == 3) && dev->drv->blank_media) {
                len = cdrom_read_pma(dev->drv, dev->buffer, max_len);

                /* If the returned length is -1, this means cdrom_read_toc() has encountered an error. */
                if (len == -1)
                    scsi_cdrom_invalid_field(dev, dev->drv->inv_field);
                else {
                    scsi_cdrom_set_buf_len(dev, BufLen, &len);
                    scsi_cdrom_data_command_finish(dev, len, len, len, 0);
                }
            } else if ((toc_format == 4) && dev->drv->blank_media) {
                len = cdrom_read_atip(dev->drv, dev->buffer, max_len);

                /* If the returned length is -1, this means cdrom_read_toc() has encountered an error. */
                if (len == -1)
                    scsi_cdrom_invalid_field(dev, dev->drv->inv_field);
                else {
                    scsi_cdrom_set_buf_len(dev, BufLen, &len);
                    scsi_cdrom_data_command_finish(dev, len, len, len, 0);
                }
            } else
                scsi_cdrom_invalid_field(dev, toc_format);
            break;

        case GPCMD_PLAY_CD:
            /*
               According to the ATAPI specification, this was actually READ CD
               on early drives.
             */
            if (!dev->drv->is_early) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }
            fallthrough;
        case GPCMD_READ_6:
        case GPCMD_READ_10:
        case GPCMD_READ_12:
        case GPCMD_READ_CD_OLD:
        case GPCMD_READ_CD_MSF_OLD:
        case GPCMD_READ_CD:
        case GPCMD_READ_CD_MSF:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = 0;

            alloc_length    = dev->drv->sector_size;

            switch (dev->current_cdb[0]) {
                case GPCMD_READ_6:
                    dev->sector_len = cdb[4];
                    /*
                       For READ (6) and WRITE (6), a length of 0 indicates a transfer of
                       256 sectors.
                     */
                    if (dev->sector_len == 0)
                        dev->sector_len = 256;
                    dev->sector_pos = ((((uint32_t) cdb[1]) & 0x1f) << 16) |
                                      (((uint32_t) cdb[2]) << 8) | ((uint32_t) cdb[3]);
                    if (cdrom_is_track_audio(dev->drv, dev->sector_pos, msf,
                                             dev->sector_type, 0x00)) {
                        scsi_cdrom_illegal_mode(dev);
                        ret = 0;
                    }
                    scsi_cdrom_log(dev->log, "READ (6):  Length: %i, LBA: %i\n",
                                   dev->sector_len, dev->sector_pos);
                    break;
                case GPCMD_READ_10:
                    dev->sector_len = (cdb[7] << 8) | cdb[8];
                    dev->sector_pos = (cdb[2] << 24) | (cdb[3] << 16) |
                                      (cdb[4] << 8) | cdb[5];
                    if (cdrom_is_track_audio(dev->drv, dev->sector_pos, msf,
                                             dev->sector_type, dev->use_cdb_9 ?
                                             (cdb[9] & 0xc0) : 0x00)) {
                        scsi_cdrom_illegal_mode(dev);
                        ret = 0;
                    }
                    scsi_cdrom_log(dev->log, "READ (10): Length: %i, LBA: %i\n",
                                   dev->sector_len, dev->sector_pos);
                    break;
                case GPCMD_READ_12:
                    dev->sector_len = (((uint32_t) cdb[6]) << 24) |
                                      (((uint32_t) cdb[7]) << 16) |
                                      (((uint32_t) cdb[8]) << 8) | ((uint32_t) cdb[9]);
                    dev->sector_pos = (((uint32_t) cdb[2]) << 24) |
                                      (((uint32_t) cdb[3]) << 16) |
                                      (((uint32_t) cdb[4]) << 8) | ((uint32_t) cdb[5]);
                    if (cdrom_is_track_audio(dev->drv, dev->sector_pos, msf,
                                             dev->sector_type, dev->use_cdb_9 ?
                                             (cdb[9] & 0xc0) : 0x00)) {
                        scsi_cdrom_illegal_mode(dev);
                        ret = 0;
                    }
                    scsi_cdrom_log(dev->log, "READ (12): Length: %i, LBA: %i\n",
                                   dev->sector_len, dev->sector_pos);
                    break;
                case GPCMD_READ_CD_MSF_OLD:
                case GPCMD_READ_CD_MSF:
                    msf = 1;
                    fallthrough;
                case GPCMD_PLAY_CD:
                case GPCMD_READ_CD_OLD:
                case GPCMD_READ_CD:
                    alloc_length    = 2856;

                    if (msf) {
                        dev->sector_len = MSFtoLBA(cdb[6], cdb[7], cdb[8]) - 150;
                        dev->sector_pos = MSFtoLBA(cdb[3], cdb[4], cdb[5]) - 150;

                        dev->sector_len -= dev->sector_pos;
                        dev->sector_len++;
                    } else {
                        dev->sector_len = (cdb[6] << 16) | (cdb[7] << 8) | cdb[8];
                        dev->sector_pos = (cdb[2] << 24) | (cdb[3] << 16) |
                                          (cdb[4] << 8) | cdb[5];
                    }

                    if (((cdb[9] & 0xf8) == 0x08) ||
                        ((cdb[9] == 0x00) && (((cdb[10] & 0x07) == 0x03) ||
                                              ((cdb[10] & 0x07) > 0x04)))) {
                        /* Illegal mode or reserved sub-channel selection. */
                        scsi_cdrom_invalid_field(dev, (cdb[9] == 0x00) ? cdb[10] : cdb[9]);
                        ret = 0;
                    } else if ((cdb[9] == 0x00) && ((cdb[10] & 0x07) == 0x00))
                        /*
                           If all the flag bits are cleared, then treat it as a
                           non-data command.
                         */
                        dev->sector_len = 0;
                    else if (!msf && scsi_cdrom_is_current_subch(cdb) && (dev->sector_len > 0)) {
                        if (dev->drv->cd_status == CD_STATUS_PLAYING)
                            dev->sector_pos = dev->drv->audio_handed ?
                                              dev->drv->audio_sector : dev->drv->seek_pos;
                        else {
                            scsi_cdrom_error_common(dev, SENSE_ILLEGAL_REQUEST,
                                                    ASC_PLAY_NOT_IN_PROGRESS, 0x00, 0x00000000);
                            ret = 0;
                        }
                    }
                    break;

                default:
                    break;
            }

            if (ret) {
                if (dev->sector_len > 0) {
                    max_len               = dev->sector_len;
                    dev->requested_blocks = max_len;

                    dev->packet_len = max_len * alloc_length;
                    scsi_cdrom_buf_alloc(dev, dev->packet_len);

                    if (!scsi_cdrom_is_current_subch(cdb)) {
                        scsi_cdrom_calculate_seek_diff(dev, pos);
                        dev->drv->seek_pos  = dev->sector_pos;

                        /* Any of these commands stop the audio playing. */
                        cdrom_stop(dev->drv);
                    }

                    if (dev->use_cdb_9 &&
                        ((dev->current_cdb[0] == GPCMD_READ_10) ||
                         (dev->current_cdb[0] == GPCMD_READ_12)))
                        dev->vendor_type  = cdb[9] & 0xc0;
                    else
                        dev->vendor_type  = 0x00;

                    dev->block_len      = 0xffffffff;
                    dev->buffer_pos     = 0x00000000;

                    ret                 = scsi_cdrom_blocks(dev, 0);
                    alloc_length        = dev->requested_blocks * dev->block_len;

                    if (ret > 0) {
                        dev->packet_len       = alloc_length;

                        scsi_cdrom_set_buf_len(dev, BufLen,
                                               (int32_t *) &dev->packet_len);

                        scsi_cdrom_data_command_finish(dev, alloc_length,
                                                       dev->block_len,
                                                       alloc_length, 0);

                        if (dev->packet_status != PHASE_COMPLETE)
                            ui_sb_update_icon(SB_CDROM | dev->id, 1);
                        else
                            ui_sb_update_icon(SB_CDROM | dev->id, 0);
                    } else {
                        scsi_cdrom_access_failed(dev);
                    }
                } else {
                    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                    /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                    dev->packet_status = PHASE_COMPLETE;
                    dev->callback      = 20.0 * CDROM_TIME;
                    scsi_cdrom_set_callback(dev);
                }
            }
            break;

        case GPCMD_READ_HEADER:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            alloc_length          = 2352;

            len                   = (cdb[7] << 8) | cdb[8];
            dev->sector_len       = 1;
            dev->sector_pos       = (cdb[2] << 24) | (cdb[3] << 16) |
                                    (cdb[4] << 8) | cdb[5];
            dev->was_cached       = (dev->drv->cached_sector == dev->sector_pos);
            scsi_cdrom_log(dev->log, "READ HEADER: Length: %i, LBA: %i\n",
                           dev->sector_len, dev->sector_pos);

            if (len > 0) {
                max_len               = 1;
                dev->requested_blocks = max_len;

                dev->packet_len       = len;
                scsi_cdrom_buf_alloc(dev, 2352);

                scsi_cdrom_one_sector_seek(dev);

                /* Any of these commands stop the audio playing. */
                cdrom_stop(dev->drv);

                dev->vendor_type      = 0x00;

                dev->buffer_pos       = 0x00000000;
                ret = scsi_cdrom_blocks(dev, 0);

                if (ret > 0) {
                    uint8_t header[4] = { 0 };

                    memcpy(header, dev->buffer, 4);

                    dev->buffer[0] = header[3];

                    if (cdb[1] & 0x02) {
                        memset(&(dev->buffer[1]), 0x00, 4);
                        dev->buffer[5] = header[0];
                        dev->buffer[6] = header[1];
                        dev->buffer[7] = header[2];
                    } else {
                        memset(&(dev->buffer[1]), 0x00, 3);
                        uint32_t lba = ((header[0] * 60 * 75) +
                                        (header[1] * 75) +
                                        header[2]) - 150;
                        dev->buffer[4] = (lba >> 24) & 0xff;
                        dev->buffer[5] = (lba >> 16) & 0xff;
                        dev->buffer[6] = (lba >>  8) & 0xff;
                        dev->buffer[7] = lba         & 0xff;
                    }

                    len = MIN(8, len);

                    scsi_cdrom_set_buf_len(dev, BufLen, &len);

                    scsi_cdrom_data_command_finish(dev, len, len,
                                                   len, 0);

                    ui_sb_update_icon(SB_CDROM | dev->id, 0);
                } else {
                    scsi_cdrom_access_failed(dev);
                }
            } else {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            }
            break;

        case GPCMD_MODE_SENSE_6:
        case GPCMD_MODE_SENSE_10:
            /* The CDR-260 rejects page zero and saved values (PC = 3). */
            if (scsi_cdrom_is_nec260(dev->drv) && (!cdb[2] || ((cdb[2] & 0xc0) == 0xc0))) {
                scsi_cdrom_invalid_field(dev, cdb[2]);
                break;
            }
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            if (scsi_cdrom_on_ide(dev->drv))
                block_desc = 0;
            else
                block_desc = !((cdb[1] >> 3) & 1);

            if (dev->current_cdb[0] == GPCMD_MODE_SENSE_6) {
                len = cdb[4];
                scsi_cdrom_buf_alloc(dev, 256);
            } else {
                len = (cdb[8] | (cdb[7] << 8));
                scsi_cdrom_buf_alloc(dev, 65536);
            }

            /*
               If PC == 0 and page code == 0, return only the header and,
               if applicable, the block descriptor.
             */
            if (!cdb[2] || (dev->ms_page_flags &
                            (1ULL << (uint64_t) (cdb[2] & 0x3f)))) {
                memset(dev->buffer, 0, len);
                alloc_length = len;

                const int is_blank = cdrom_is_writable(dev->drv->type) &&
                                     cdrom_is_blank(dev->drv);
                const int is_cdr   = cdrom_is_writable(dev->drv->type) &&
                                     (dev->drv->blank_media == CD_BLANK_CDR);
                const int is_cdrw  = cdrom_is_cdrw(dev->drv->type) &&
                                     (dev->drv->blank_media == CD_BLANK_CDRW);

                /*
                   This determines the media type ID to return which is a SCSI/ATAPI-specific
                   thing, so it makes the most sense to keep this here.

                   Also, the max_len variable is reused as this command does otherwise not
                   use it, to avoid having to declare another variable.
                 */
                if (cdrom_is_cdrw(dev->drv->type) && (dev->drv->blank_media == CD_BLANK_CDRW))
                    max_len = 0;
                else if (cdrom_is_writable(dev->drv->type) && dev->drv->blank_media)
                    max_len = 0;
                if ((dev->drv->cd_status == CD_STATUS_EMPTY) || (dev->drv->cd_status == CD_STATUS_DVD_REJECTED) || (dev->drv->cd_status == CD_STATUS_HDDVD_REJECTED) || (dev->drv->cd_status == CD_STATUS_BLURAY_REJECTED))
                    max_len = 70; /* No media inserted. */
                else if (dev->drv->cd_status == CD_STATUS_DVD)
                    max_len = 65; /* DVD. */
                else if (is_blank && is_cdr)
                    max_len = 0x10; /* 0x70? */
                else if (is_blank && is_cdrw)
                    max_len = 0x20;
                else if (dev->drv->cd_status == CD_STATUS_DATA_ONLY)
                    max_len = is_cdrw ? 0x21 : (is_cdr ? 0x11 : 1); /* Data CD. */
                else if (!cdrom_has_data(dev->drv))
                    max_len = is_cdrw ? 0x22 : (is_cdr ? 0x12 : 2); /* Audio CD. */
                else
                    max_len = is_cdrw ? 0x23 : (is_cdr ? 0x13 : 3); /* Audio or mixed-mode CD. */

                /* The Philips recorders use their own, vendor unique, medium type bits. */
                if (dev->drv->is_philips) {
                    if ((dev->drv->cd_status == CD_STATUS_EMPTY) || (dev->drv->cd_status == CD_STATUS_DVD_REJECTED) ||
                        (dev->drv->cd_status == CD_STATUS_HDDVD_REJECTED) || (dev->drv->cd_status == CD_STATUS_BLURAY_REJECTED) ||
                        (dev->drv->cd_status == CD_STATUS_DVD))
                        max_len = 0x00;
                    else {
                        /* Vendor unique, 120 mm, and a WO area on recordable media. */
                        max_len = 0xa0 | (dev->drv->blank_media ? 0x08 : 0x00);

                        /* Easy CD Creator (cdrims.drv) treats bits 1:0 == 0 as an unknown session type
                           and refuses the disc, so a blank disc reports CD-ROM mode 1 (the E5 track type). Mode 2 is only accepted
                           when a flag the driver never sets for this drive is present. */
                        if (is_blank)
                            max_len |= 0x01;
                        else {
                            if (dev->drv->cd_status != CD_STATUS_DATA_ONLY)
                                max_len |= 0x04;
                            if (cdrom_has_data(dev->drv))
                                max_len |= 0x01;
                        }
                    }
                }
                /* The write protection of a DVD-RAM disc, in the device-specific parameter. */
                const uint8_t dsp = (dev->drv->dvd_ram && (dev->drv->cd_status == CD_STATUS_DVD) &&
                                     !scsi_cdrom_dvdram_writable(dev)) ? 0x80 : 0x00;

                if (dev->current_cdb[0] == GPCMD_MODE_SENSE_6) {
                    len            = scsi_cdrom_mode_sense(dev, dev->buffer, 4, cdb[2], block_desc);
                    dev->buffer[0] = len - 1;
                    len            = MIN(len, alloc_length);
                    dev->buffer[1] = max_len;
                    dev->buffer[2] = dsp;
                    if (block_desc)
                        dev->buffer[3] = 8;
                } else {
                    len            = scsi_cdrom_mode_sense(dev, dev->buffer, 8,
                                                           cdb[2], block_desc);
                    scsi_cdrom_log(dev->log, "len = %i, alloc_length = %i\n",
                                   len, alloc_length);
                    dev->buffer[0] = (len - 2) >> 8;
                    dev->buffer[1] = (len - 2) & 255;
                    len            = MIN(len, alloc_length);
                    dev->buffer[2] = max_len;
                    dev->buffer[3] = dsp;
                    if (block_desc) {
                        dev->buffer[6] = 0;
                        dev->buffer[7] = 8;
                    }
                }

                scsi_cdrom_set_buf_len(dev, BufLen, &alloc_length);

                scsi_cdrom_set_buf_len(dev, BufLen, &alloc_length);

                scsi_cdrom_log(dev->log, "MODE SENSE page %02X (cdb2), DBD=%i:\n",
                               cdb[2], !block_desc);
                scsi_cdrom_dump(dev, "MODE SENSE response", dev->buffer, len);

                scsi_cdrom_log(dev->log, "Reading mode page: %02X...\n", cdb[2]);

                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            } else
                 scsi_cdrom_invalid_field(dev, cdb[2]);
            break;

        case GPCMD_MODE_SELECT_6:
        case GPCMD_MODE_SELECT_10:
            if (scsi_cdrom_is_nec260(dev->drv) && (((cdb[1] & 0x11) != 0x10) || cdb[7])) {
                scsi_cdrom_invalid_field(dev, cdb[7] ? cdb[7] : cdb[1]);
                break;
            }
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);

            if (dev->current_cdb[0] == GPCMD_MODE_SELECT_6) {
                len = cdb[4];
                scsi_cdrom_buf_alloc(dev, 256);
            } else {
                len = (cdb[7] << 8) | cdb[8];
                scsi_cdrom_buf_alloc(dev, 65536);
            }

            if (!len) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
                break;
            }

            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            dev->total_length = len;
            dev->do_page_save = cdb[1] & 1;

            scsi_cdrom_data_command_finish(dev, len, len, len, 1);
            break;

        case GPCMD_SEND_CUE_SHEET:
            if (!cdrom_is_writable(dev->drv->type)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);

            len = (cdb[6] << 16) | (cdb[7] << 8) | cdb[8];
            scsi_cdrom_buf_alloc(dev, 65536);

            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            dev->total_length = len;

            scsi_cdrom_data_command_finish(dev, len, len, len, 1);
            break;

        case GPCMD_BLANK:
            if (!cdrom_is_writable(dev->drv->type)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            if (cdrom_blank(dev->drv, cdb[1] & 0x07, ((uint32_t) cdb[2] << 24) | (cdb[3] << 16) |
                                                     (cdb[4] << 8) | cdb[5])) {
                scsi_cdrom_invalid_field(dev, cdb[1]);
                break;
            }

            dev->toc_cached = 0;

            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_FORMAT_UNIT:
            if (!scsi_cdrom_is_recorder(dev)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }
            if (dev->drv->dvd_ram && !scsi_cdrom_dvdram_writable(dev)) {
                scsi_cdrom_sense_key = SENSE_DATA_PROTECT;
                scsi_cdrom_asc       = ASC_WRITE_PROTECTED;
                scsi_cdrom_ascq      = 0x00;
                scsi_cdrom_cmd_error(dev);
                break;
            }

            if (cdb[1] & 0x10) {
                /* A header and a single format descriptor. */
                scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);

                len = 12;
                scsi_cdrom_buf_alloc(dev, 256);

                scsi_cdrom_set_buf_len(dev, BufLen, &len);

                dev->total_length = len;

                scsi_cdrom_data_command_finish(dev, len, len, len, 1);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            if (cdrom_format(dev->drv, 0, 0, 0)) {
                scsi_cdrom_invalid_field(dev, cdb[1]);
                break;
            }

            dev->toc_cached = 0;

            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_READ_FORMAT_CAPACITIES:
            if (!scsi_cdrom_is_recorder(dev)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            max_len = (cdb[7] << 8) | cdb[8];

            scsi_cdrom_buf_alloc(dev, 65536);

            len = MIN(cdrom_get_format_capacities(dev->drv, dev->buffer), max_len);

            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            break;

        case GPCMD_RESERVE_TRACK:
            if (!cdrom_is_writable(dev->drv->type)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            if (cdrom_reserve_track(dev->drv, ((uint32_t) cdb[5] << 24) | (cdb[6] << 16) |
                                              (cdb[7] << 8) | cdb[8])) {
                scsi_cdrom_invalid_field(dev, cdb[5]);
                break;
            }

            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_SEND_OPC:
            if (!cdrom_is_writable(dev->drv->type)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }

            /* There is no laser to calibrate, the table is taken and dropped. */
            len = (cdb[7] << 8) | cdb[8];

            if (len == 0) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                scsi_cdrom_command_complete(dev);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);

            scsi_cdrom_buf_alloc(dev, 65536);

            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            dev->total_length = len;

            scsi_cdrom_data_command_finish(dev, len, len, len, 1);
            break;

        case GPCMD_CLOSE_TRACK_SESSION:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            if (scsi_cdrom_is_test_write(dev))
                cdrom_write_to_toc(dev->drv, CD_WTOC_ABORT);
            else if ((cdb[2] & 0x03) == 0x01)
                cdrom_write_to_toc(dev->drv, (cdb[4] << 8) | cdb[5]);
            else {
                int multi_session = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][3] & 0x80;

                cdrom_write_to_toc(dev->drv, multi_session ? CD_WTOC_CLOSE_SESSION : CD_WTOC_CLOSE_DISC);
            }

            dev->toc_cached = 0;

            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_SYNCHRONIZE_CACHE: {
            if (!scsi_cdrom_is_recorder(dev)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            int write_type      = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][2] & 0x0f;
            int multi_session   = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][3] & 0x80;

            /* Sectors reach the backing store as they arrive, this only ends SAO recordings. */
            if (scsi_cdrom_is_test_write(dev))
                cdrom_write_to_toc(dev->drv, (write_type == 2) ? CD_WTOC_ABORT : 1);
            else
                cdrom_flush_writes(dev->drv, multi_session | write_type);

            dev->toc_cached = 0;

            scsi_cdrom_command_complete(dev);
            break;

        } case GPCMD_GET_CONFIGURATION: {
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            /* XXX: Could result in alignment problems in some architectures */
            feature = (cdb[2] << 8) | cdb[3];
            max_len = (cdb[7] << 8) | cdb[8];

            const int all           = ((cdb[1] & 3) < 2);
            const int min_feature   = feature;
            const int max_feature   = all ? 0xffff : feature;

            if ((cdb[1] & 3) > 2)
                scsi_cdrom_invalid_field(dev, feature);
            else {
                scsi_cdrom_buf_alloc(dev, 65536);
                memset(dev->buffer, 0, max_len);

                uint8_t      *b = dev->buffer;

                alloc_length    = 0;

                /* Build supported profile list from drive capabilities. */
                uint32_t local_profiles[CDROM_MEDIA_COUNT];
                int max_profiles = 0;
                int current_profile = MMC_PROFILE_CD_ROM;

                for (int m = 0; m < CDROM_MEDIA_COUNT; m++)
                    if (scsi_cdrom_has_profile(dev, m))
                        local_profiles[max_profiles++] = scsi_cdrom_media_profiles[m];

                /*
                   Current profile based on inserted media: the disc's own, or, if the
                   drive has not got that, the pressed one of its family.
                 */
                if ((dev->drv->cd_status != CD_STATUS_EMPTY) &&
                    (dev->drv->cd_status != CD_STATUS_DVD_REJECTED) &&
                    (dev->drv->cd_status != CD_STATUS_HDDVD_REJECTED) &&
                    (dev->drv->cd_status != CD_STATUS_BLURAY_REJECTED)) {
                    int media = dev->drv->media_type;

                    if (!scsi_cdrom_has_profile(dev, media))
                        media = scsi_cdrom_media_pressed[media];
                    current_profile = scsi_cdrom_media_profiles[media];
                }
                scsi_cdrom_log(dev->log, "current_profile = %04X\n", current_profile);

                b[6] = (current_profile >> 8) & 0xff;
                b[7] = current_profile & 0xff;

                /* Find index of current profile for the "current" flag. */
                ret = -1;
                for (int i = 0; i < max_profiles; i++) {
                    if (local_profiles[i] == current_profile) {
                        ret = i;
                        break;
                    }
                }

                alloc_length = 8;
                b += 8;

                if ((min_feature <= 0) && (max_feature >= 0)) {
                    /* Persistent and current. */
                    b[2] = (0 << 2) | 0x02 | 0x01;
                    b[3] = max_profiles * 4;

                    alloc_length += 4;
                    b += 4;

                    for (int i = 0; i < max_profiles; i++) {
                        b[0] = (local_profiles[i] >> 8) & 0xff;
                        b[1] = local_profiles[i] & 0xff;

                        if (ret == i)
                            b[2] |= 1;

                        alloc_length += 4;
                        b += 4;
                    }
                }
                if ((min_feature <= 1) && (max_feature >= 1)) {
                    /* Persistent and current. */
                    b[1] = 1;
                    b[2] = (2 << 2) | 0x02 | 0x01;
                    b[3] = 8;

                    if (dev->drv->bus_type == CDROM_BUS_SCSI)
                        b[7] = 1;
                    else
                        b[7] = 2;
                    b[8] = 1;

                    alloc_length += 12;
                    b += 12;
                }
                if ((min_feature <= 2) && (max_feature >= 2)) {
                    b[1] = 2;
                    /* Persistent and current */
                    b[2] = (1 << 2) | 0x02 | 0x01;
                    b[3] = 4;
                    b[4] = 2;

                    alloc_length += 8;
                    b += 8;
                }
                if ((min_feature <= 3) && (max_feature >= 3)) {
                    b[1] = 3;
                    /* Persistent and current. */
                    b[2] = (0 << 2) | 0x02 | 0x01;
                    b[3] = 4;
                    b[4] = 0x0d | (cdrom_is_caddy(dev->drv->type) ? 0x00 : 0x20);

                    alloc_length += 8;
                    b += 8;
                }
                if ((min_feature <= 0x10) && (max_feature >= 0x10)) {
                    b[1] = 0x10;
                    /* Persistent and current. */
                    b[2] = (0 << 2) | 0x02 | 0x01;
                    b[3] = 8;

                    b[6] = 8;
                    b[9] = 0x10;

                    alloc_length += 12;
                    b += 12;
                }
                if ((min_feature <= 0x1d) && (max_feature >= 0x1d)) {
                    b[1] = 0x1d;
                    /* Persistent and current. */
                    b[2] = (0 << 2) | 0x02 | 0x01;
                    b[3] = 0;

                    alloc_length += 4;
                    b += 4;
                }
                if ((min_feature <= 0x1e) && (max_feature >= 0x1e)) {
                    b[1] = 0x1e;
                    /* Persistent and current. */
                    b[2] = (2 << 2) | 0x02 | 0x01;
                    b[3] = 4;
                    b[4] = 0;

                    alloc_length += 8;
                    b += 8;
                }
                if (cdrom_is_dvd(dev->drv->type) &&
                    ((min_feature <= 0x1f) && (max_feature >= 0x1f))) {
                    b[1] = 0x1f;
                    /* Persistent and current */
                    b[2] = (0 << 2) | 0x02 | 0x01;
                    b[3] = 0;

                    alloc_length += 4;
                    b += 4;
                }
                const int dvdram     = cdrom_is_dvd(dev->drv->type) && cdrom_is_dvdram(dev->drv->type);
                const int dvdram_cur = dvdram && dev->drv->dvd_ram && (dev->drv->cd_status == CD_STATUS_DVD);

                if (dvdram && (min_feature <= 0x20) && (max_feature >= 0x20)) {
                    /* Random Writable. */
                    const uint32_t last = dvdram_cur ? dev->drv->cdrom_capacity : 0;

                    memset(b, 0x00, 16);
                    b[1]  = 0x20;
                    b[2]  = (1 << 2) | ((dvdram_cur && !dev->drv->dvd_ram_wp) ? 0x01 : 0x00);
                    b[3]  = 12;
                    b[4]  = (last >> 24) & 0xff;
                    b[5]  = (last >> 16) & 0xff;
                    b[6]  = (last >> 8) & 0xff;
                    b[7]  = last & 0xff;
                    b[10] = 0x08;                  /* 2048-byte blocks. */
                    b[13] = 0x10;                  /* Blocking: one ECC block. */
                    b[14] = 0x01;                  /* PP: the blocking is valid. */

                    alloc_length += 16;
                    b += 16;
                }
                if (cdrom_is_writable(dev->drv->type) || dvdram) {
                    const int cdr      = cdrom_is_writable(dev->drv->type);
                    int rw             = 0;
                    if (cdrom_is_cdrw(dev->drv->type))
                        rw                 = (dev->drv->blank_media == CD_BLANK_CDRW);
                    const int writable = (dev->drv->blank_media != CD_BLANK_NOT);
                    const int cur      = writable ? 0x01 : 0x00;

                    if (cdr && (min_feature <= 0x21) && (max_feature >= 0x21)) {
                        /* Incremental Streaming Writable. */
                        memset(b, 0x00, 12);
                        b[1]  = 0x21;
                        b[2]  = (1 << 2) | cur;
                        b[3]  = 8;
                        b[4]  = 0x3f;                  /* Data block types 0-3 and 8-13. */
                        b[5]  = 0x0f;
                        b[7]  = 1;                     /* One link size, of 7 blocks. */
                        b[8]  = 7;

                        alloc_length += 12;
                        b += 12;
                    }
                    if ((min_feature <= 0x23) && (max_feature >= 0x23)) {
                        /* Formattable. */
                        memset(b, 0x00, 4);
                        b[1]  = 0x23;
                        b[2]  = (rw || dvdram_cur) ? 0x01 : 0x00;

                        alloc_length += 4;
                        b += 4;
                    }
                    if (dvdram && (min_feature <= 0x24) && (max_feature >= 0x24)) {
                        /* Hardware Defect Management, no spare area information support. */
                        memset(b, 0x00, 8);
                        b[1]  = 0x24;
                        b[2]  = (1 << 2) | (dvdram_cur ? 0x01 : 0x00);
                        b[3]  = 4;

                        alloc_length += 8;
                        b += 8;
                    }
                    if (cdr && (min_feature <= 0x26) && (max_feature >= 0x26)) {
                        /* Restricted Overwrite. */
                        memset(b, 0x00, 4);
                        b[1]  = 0x26;
                        b[2]  = rw ? 0x01 : 0x00;

                        alloc_length += 4;
                        b += 4;
                    }
                    if (cdr && (min_feature <= 0x27) && (max_feature >= 0x27)) {
                        /* CD-RW CAV Write. */
                        memset(b, 0x00, 8);
                        b[1]  = 0x27;
                        b[2]  = rw ? 0x01 : 0x00;
                        b[3]  = 4;

                        alloc_length += 8;
                        b += 8;
                    }
                    if (cdr && (min_feature <= 0x2d) && (max_feature >= 0x2d)) {
                        /* CD Track at Once. */
                        memset(b, 0x00, 8);
                        b[1]  = 0x2d;
                        b[2]  = (2 << 2) | cur;
                        b[3]  = 4;
                        if (cdrom_is_cdrw(dev->drv->type))
                            b[4]  = 0x1f;                  /* R-W, test write, and CD-RW. */
                        else
                            b[4]  = 0x1d;                  /* R-W and test write. */
                        b[6]  = 0x3f;                  /* Data block types 0-3 and 8-13. */
                        b[7]  = 0x0f;

                        alloc_length += 8;
                        b += 8;
                    }
                    if (cdr && (min_feature <= 0x2e) && (max_feature >= 0x2e)) {
                        /* CD Mastering. */
                        memset(b, 0x00, 8);
                        b[1]  = 0x2e;
                        b[2]  = cur;
                        b[3]  = 4;
                        b[4]  = 0x3f;                  /* SAO, raw, multi-session raw, and more. */
                        b[6]  = 0x08;                  /* A 2048-byte cue sheet. */

                        alloc_length += 8;
                        b += 8;
                    }
                }
                /* BD Read (0x40) and HD DVD Read (0x50) features. */
                {
                    int want_bd    = cdrom_is_bd(dev->drv->type);
                    int want_hddvd = cdrom_is_hd_dvd(dev->drv->type);

                    if (want_bd &&
                        (min_feature <= 0x40) && (max_feature >= 0x40)) {
                        b[0] = 0x00;
                        b[1] = 0x40;
                        b[2] = (0 << 2) | 0x02 | 0x01; /* persistent and current */
                        b[3] = 4;
                        b[4] = 0x01; /* BD-ROM readable */
                        alloc_length += 8;
                        b += 8;
                    }
                    if (want_hddvd &&
                        (min_feature <= 0x50) && (max_feature >= 0x50)) {
                        b[0] = 0x00;
                        b[1] = 0x50;
                        b[2] = (0 << 2) | 0x02 | 0x01; /* persistent and current */
                        b[3] = 4;
                        b[4] = 0x01; /* HD DVD-ROM readable */
                        alloc_length += 8;
                        b += 8;
                    }
                }
                if ((min_feature <= 0x100) && (max_feature >= 0x100)) {
                    b[0] = 0x01;
                    /* Persistent and current. */
                    b[2] = (0 << 2) | 0x02 | 0x01;

                    alloc_length += 4;
                    b += 4;
                }
                if ((min_feature <= 0x103) && (max_feature >= 0x103)) {
                    b[0] = 0x01;
                    b[1] = 0x03;
                    /* Persistent and current. */
                    b[2] = (0 << 2) | 0x02 | 0x01;
                    b[3] = 0x00;
                    b[4] = 0x07;

                    b[6] = 0x01;

                    alloc_length += 8;
                    b += 8;
                }
                if ((min_feature <= 0x105) && (max_feature >= 0x105)) {
                    b[0] = 0x01;
                    b[1] = 0x05;
                    /* Persistent and current. */
                    b[2] = (0 << 2) | 0x02 | 0x01;

                    alloc_length += 4;
                }

                dev->buffer[0] = ((alloc_length - 4) >> 24) & 0xff;
                dev->buffer[1] = ((alloc_length - 4) >> 16) & 0xff;
                dev->buffer[2] = ((alloc_length - 4) >> 8) & 0xff;
                dev->buffer[3] = (alloc_length - 4) & 0xff;

                alloc_length = MIN(alloc_length, max_len);

                scsi_cdrom_set_buf_len(dev, BufLen, &alloc_length);

                scsi_cdrom_data_command_finish(dev, alloc_length, alloc_length,
                                               alloc_length, 0);
            }
            break;
        } case GPCMD_GET_EVENT_STATUS_NOTIFICATION:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            scsi_cdrom_buf_alloc(dev, 8 + sizeof(gesn_event_header_t));

            gesn_cdb          = (void *) cdb;
            gesn_event_header = (void *) dev->buffer;

            if (gesn_cdb->polled & 0x01) {
                /*
                   These are the supported events.

                   We currently only support requests of the 'media' type.
                   Notification class requests and supported event classes are bitmasks,
                   but they are built from the same values as the "notification class"
                   field.
                 */
                gesn_event_header->supported_events = 1 << GESN_MEDIA;

                /*
                   We use |= below to set the class field; other bits in this byte
                   are reserved now but this is useful to do if we have to use the
                   reserved fields later.
                 */
                gesn_event_header->notification_class = 0;

                /*
                   Responses to requests are to be based on request priority.  The
                   notification_class_request_type enum above specifies the
                   priority: upper elements are higher prio than lower ones.
                 */
                if (gesn_cdb->class & (1 << GESN_MEDIA)) {
                    gesn_event_header->notification_class |= GESN_MEDIA;

                    /* Bits 7-4 = Reserved, Bits 4-1 = Media Status. */
                    if ((dev->drv->cd_status == CD_STATUS_EMPTY) || (dev->drv->cd_status == CD_STATUS_DVD_REJECTED) || (dev->drv->cd_status == CD_STATUS_HDDVD_REJECTED) || (dev->drv->cd_status == CD_STATUS_BLURAY_REJECTED))
                        dev->buffer[4] = MEC_MEDIA_REMOVAL;
                    else if (dev->drv->cd_status & CD_STATUS_TRANSITION) {
                        /*
                           One disc went for another without the drive going empty in
                           between: the old one is gone, and then the new one is there
                           (with a UNIT ATTENTION for the next command).
                         */
                        if (scsi_cdrom_swap_in_progress(dev))
                            dev->buffer[4] = MEC_MEDIA_REMOVAL;
                        else {
                            scsi_cdrom_insert((void *) dev);
                            dev->buffer[4] = MEC_NEW_MEDIA;
                        }
                    } else
                        dev->buffer[4] = dev->unit_attention ? MEC_NEW_MEDIA : MEC_NO_CHANGE;
                    /* Power Status (1 = Active). */
                    dev->buffer[5] = 1;
                    dev->buffer[6] = 0;
                    dev->buffer[7] = 0;
                    used_len       = 8;
                } else {
                    /* No event available. */
                    gesn_event_header->notification_class = 0x80;
                    used_len                              = sizeof(*gesn_event_header);
                }
                gesn_event_header->len = used_len - sizeof(*gesn_event_header);

                memmove(dev->buffer, gesn_event_header, 4);

                scsi_cdrom_set_buf_len(dev, BufLen, &used_len);

                scsi_cdrom_data_command_finish(dev, used_len, used_len, used_len, 0);
            } else
                /*
                   Only polling is supported, asynchronous mode is not.
                   It is fine by the MMC spec to not support async mode operations.
                 */
                scsi_cdrom_invalid_field(dev, gesn_cdb->polled);
            break;

        case GPCMD_READ_DISC_INFORMATION:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];

            scsi_cdrom_buf_alloc(dev, 65536);

            cdrom_read_disc_information(dev->drv, dev->buffer);

            /* For the Philips recorders, this bit means a restricted use disc. */
            if (dev->drv->is_philips) {
                dev->buffer[7] &= ~0x20;

                /* An empty disc has no invisible track yet, so no last track in the last session. */
                if (dev->drv->blank_media && ((dev->buffer[2] & 0x03) == 0x00))
                    dev->buffer[6] = 0x00;
            }

            len = MIN(34, max_len);

            scsi_cdrom_dump(dev, "READ DISC INFORMATION", dev->buffer, len);

            scsi_cdrom_cache_toc(dev);

            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            break;

        case GPCMD_READ_TRACK_INFORMATION:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];

            scsi_cdrom_buf_alloc(dev, 65536);

            ret = cdrom_read_track_information(dev->drv, cdb, dev->buffer);

            if (ret > 0) {
                len = ret;

                if (len > max_len) {
                    len            = max_len;
                    dev->buffer[0] = ((max_len - 2) >> 8) & 0xff;
                    dev->buffer[1] = (max_len - 2) & 0xff;
                }

                scsi_cdrom_dump(dev, "READ TRACK INFORMATION", dev->buffer, len);

                scsi_cdrom_cache_toc(dev);

                scsi_cdrom_set_buf_len(dev, BufLen, &len);
                scsi_cdrom_data_command_finish(dev, len, len, max_len, 0);
            } else
                scsi_cdrom_invalid_field(dev, -ret);
            break;

        case GPCMD_PLAY_AUDIO_10:
        case GPCMD_PLAY_AUDIO_12:
        case GPCMD_PLAY_AUDIO_MSF:
        case GPCMD_PLAY_AUDIO_TRACK_INDEX:
        case GPCMD_PLAY_AUDIO_TRACK_RELATIVE_10:
        case GPCMD_PLAY_AUDIO_TRACK_RELATIVE_12:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            len = 0;

            switch (dev->current_cdb[0]) {
                case GPCMD_PLAY_AUDIO_10:
                    msf = 0;
                    pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                    len = (cdb[7] << 8) | cdb[8];
                    break;
                case GPCMD_PLAY_AUDIO_12:
                    msf = 0;
                    pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                    len = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
                    break;
                case GPCMD_PLAY_AUDIO_MSF:
                    msf = 1;
                    pos = (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                    len = (cdb[6] << 16) | (cdb[7] << 8) | cdb[8];
                    break;
                case GPCMD_PLAY_AUDIO_TRACK_INDEX:
                    msf = 2;
                    if ((cdb[5] == 1) && (cdb[8] == 1)) {
                        pos = cdb[4];
                        len = cdb[7];
                    } else
                        ret = 0;
                    break;
                case GPCMD_PLAY_AUDIO_TRACK_RELATIVE_10:
                    msf = 0x100 | cdb[6];
                    pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                    len = (cdb[7] << 8) | cdb[8];
                    break;
                case GPCMD_PLAY_AUDIO_TRACK_RELATIVE_12:
                    msf = 0x100 | cdb[10];
                    pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                    len = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
                    break;

                default:
                    break;
            }

            if (ret && (dev->drv->image_path[0] != 0x00) &&
                CD_STATUS_IS_AUDIO(dev->drv->cd_status)) {
                ret                   = cdrom_audio_play(dev->drv, pos, len, msf);

                dev->sector_pos       = dev->drv->seek_pos;
            } else
                ret = 0;

            if (ret)
                scsi_cdrom_command_complete(dev);
            else
                scsi_cdrom_illegal_mode(dev);
            break;

        case GPCMD_READ_SUBCHANNEL:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = cdrom_position_cached(dev->drv);

            max_len = cdb[7];
            max_len <<= 8;
            max_len |= cdb[8];
            msf = (cdb[1] >> 1) & 1;

            scsi_cdrom_buf_alloc(dev, 128);

            scsi_cdrom_log(dev->log, "Getting page %i (%s)\n", cdb[3],
                           msf ? "MSF" : "LBA");

            if (cdb[3] > 3)
                scsi_cdrom_invalid_field(dev, cdb[3]);
            else if ((cdb[3] != 3) && (cdb[6] != 0))
                scsi_cdrom_invalid_field(dev, cdb[6]);
            else if (max_len <= 0) {
                scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                dev->packet_status = PHASE_COMPLETE;
                dev->callback      = 20.0 * CDROM_TIME;
                scsi_cdrom_set_callback(dev);
            } else {
                if (!(cdb[2] & 0x40))
                    alloc_length = 4;
                else  switch (cdb[3]) {
                    case 0:
                        /* SCSI-2: Q-type subchannel, ATAPI: reserved. */
                        alloc_length = (dev->drv->bus_type == CDROM_BUS_SCSI) ? 48 : 4;
                        break;
                    case 1:
                        alloc_length = 16;
                        break;
                    default:
                        alloc_length = 24;
                        break;
                }

                len = alloc_length;

                memset(dev->buffer, 0x00, 128);

                if (alloc_length > 4) {
                    dev->buffer[4] = cdb[3];    /* Format code */
                    cdrom_get_current_subchannel(dev->drv, &dev->buffer[4], msf);

                    if (dev->drv->is_philips)
                        scsi_cdrom_philips_subchannel(dev, cdb[3]);

                    alloc_length = MIN(max_len, alloc_length);

                    dev->buffer[3] = (alloc_length - 4) & 0xff;
                    dev->buffer[4] = cdb[3];    /* Format code */
                }

                dev->buffer[1] = cdrom_get_current_status(dev->drv);

                scsi_cdrom_log(dev->log, "Audio status: %02X\n", dev->buffer[1]);

                scsi_cdrom_one_sector_seek(dev);

                len = MIN(len, max_len);
                scsi_cdrom_set_buf_len(dev, BufLen, &len);

                scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            }
            break;

        case GPCMD_READ_DVD_STRUCTURE:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            alloc_length = (((uint32_t) cdb[8]) << 8) | ((uint32_t) cdb[9]);
            /* The structures are built whole, whatever the allocation length. */
            scsi_cdrom_buf_alloc(dev, 65536);

            if ((cdb[7] < 0xc0) && (dev->drv->cd_status != CD_STATUS_DVD))
                scsi_cdrom_incompatible_format(dev, cdb[7]);
            else {
                memset(dev->buffer, 0, 65536);

                if ((cdb[7] <= 0x7f) || (cdb[7] == 0xff) ||
                    ((cdb[7] == 0xc0) && dev->drv->dvd_ram)) {
                    uint32_t info = 0x00000000;

                    if (cdb[1] == 0) {
                        ret            = cdrom_read_dvd_structure(dev->drv, cdb[6], cdb[7], dev->buffer, &info);
                        if (ret > 0) {
                            dev->buffer[0] = (ret >> 8);
                            dev->buffer[1] = (ret & 0xff);
                            dev->buffer[2] = dev->buffer[3] = 0x00;

                            scsi_cdrom_set_buf_len(dev, BufLen, &alloc_length);
                            scsi_cdrom_data_command_finish(dev, alloc_length,
                                                           alloc_length,
                                                           alloc_length, 0);
                        } else if (ret < 0)
                            scsi_cdrom_error_common(dev, (ret >> 16) & 0xff,
                                                    (ret >> 8) & 0xff, ret & 0xff, info);
                        else {
                            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                            dev->packet_status = PHASE_COMPLETE;
                            dev->callback      = 20.0 * CDROM_TIME;
                            scsi_cdrom_set_callback(dev);
                        }
                    }
                } else
                    scsi_cdrom_invalid_field(dev, cdb[7]);
            }
            break;

        case GPCMD_START_STOP_UNIT:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            switch (cdb[4] & 3) {
                case 0: /* Stop the disc. */
                    scsi_cdrom_stop(sc);
                    break;
                case 1: /* Start the disc and read the TOC. */
                    /*
                       This makes no sense under emulation as this would do
                       absolutely nothing, so just break.
                     */
                    dev->toc_cached = 0;
                    scsi_cdrom_cache_toc(dev);
                    break;
                case 2: /* Eject the disc if possible. */
                    if ((dev->pd != NULL) && (dev->cd_prevent || scsi_pd_is_prevented(dev->pd))) {
                        scsi_cdrom_sense_key = SENSE_ILLEGAL_REQUEST;
                        scsi_cdrom_asc       = 0x53;
                        scsi_cdrom_ascq      = 0x02;
                        scsi_cdrom_cmd_error(dev);
                        return;
                    }
                    scsi_cdrom_stop(sc);
                    cdrom_eject(dev->id);
                    dev->toc_cached = 0;
                    break;
                case 3: /* Load the disc (close tray). */
                    cdrom_reload(dev->id);
                    break;

                default:
                    break;
            }

            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_INQUIRY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            max_len = cdb[3];
            max_len <<= 8;
            max_len |= cdb[4];

            scsi_cdrom_buf_alloc(dev, 65536);

            if (cdb[1] & 1) {
                preamble_len = 4;
                size_idx     = 3;

                if ((dev->pd == NULL) && ((cdb[1] & 0xe0) || ((dev->cur_lun > 0x00) && (dev->cur_lun < 0xff))))
                    dev->buffer[idx++] = 0x7f;    /* No physical device on this LUN */
                else
                    dev->buffer[idx++] = 0x05;    /* CD-ROM */

                dev->buffer[idx++] = cdb[2];

                dev->buffer[idx++] = 0x00;
                dev->buffer[idx++] = 0x00;

                switch (cdb[2]) {
                    case 0x00:
                        dev->buffer[idx++] = 0x00;
                        dev->buffer[idx++] = 0x83;
                        break;
                    case 0x83:
                        if (idx + 24 > max_len) {
                            scsi_cdrom_data_phase_error(dev, idx + 24);
                            scsi_cdrom_buf_free(dev);
                            return;
                        }

                        dev->buffer[idx++] = 0x02;
                        dev->buffer[idx++] = 0x00;
                        dev->buffer[idx++] = 0x00;
                        dev->buffer[idx++] = 0x14;
                        ide_padstr8(dev->buffer + idx, 20, "53R141");                            /* Serial */
                        idx += 20;

                        if (idx + 72 > cdb[4])
                            goto atapi_out;

                        dev->buffer[idx++] = 0x02;
                        dev->buffer[idx++] = 0x01;
                        dev->buffer[idx++] = 0x00;
                        dev->buffer[idx++] = 34;

                        ide_padstr8(dev->buffer + idx,  8,
                                    cdrom_get_inquiry_vendor(dev->drv->type));    /* Vendor */
                        idx += 8;

                        cdrom_get_inquiry_model(dev->drv->type, model, dev->id);
                        ide_padstr8(dev->buffer + idx, 16, model);                               /* Product */
                        idx += 16;

                        ide_padstr8(dev->buffer + idx, 10, "53R141");                            /* Serial */
                        idx += 10;
                        break;

                    default:
                        scsi_cdrom_log(dev->log, "INQUIRY: Invalid page: %02X\n", cdb[2]);
                        scsi_cdrom_invalid_field(dev, cdb[2]);
                        scsi_cdrom_buf_free(dev);
                        return;
                }
            } else {
                preamble_len = 5;
                size_idx     = 4;

                memset(dev->buffer, 0, 8);
                if ((dev->pd == NULL) && ((cdb[1] & 0xe0) || ((dev->cur_lun > 0x00) && (dev->cur_lun < 0xff))))
                    dev->buffer[0] = 0x7f;    /* No physical device on this LUN */
                else
                    dev->buffer[0] = 0x05;    /* CD-ROM */

                dev->buffer[1] = 0x80;    /* Removable */

                if (dev->drv->bus_type == CDROM_BUS_SCSI) {
                    dev->buffer[2] = cdrom_get_scsi_std(dev->drv->type);

                    /* The NEC -75 and -77 manuals give the version of these SCSI-1 drives as 0. */
                    if ((dev->ven_cmd == scsi_cdrom_command_nec) && (dev->buffer[2] < 0x02))
                        dev->buffer[2] = 0x00;

                    if (dev->drv->is_toshiba)
                        /* Linked Command and Relative Addressing supported */
                        dev->buffer[7] = 0x88;
                } else {
                    dev->buffer[2] = 0x00;
                    dev->buffer[3] = cdrom_is_legacy_atapi(dev->drv->type) ? 0x00 : 0x21;
                }

                if (cdrom_is_generic(dev->drv->type)) {
                    dev->buffer[6] = 0x01;    /* 16-bit transfers supported */
                    dev->buffer[7] = 0x20;    /* Wide bus supported */
                }

                ide_padstr8(dev->buffer + 8,   8,
                            cdrom_get_inquiry_vendor(dev->drv->type));      /* Vendor */
                cdrom_get_inquiry_model(dev->drv->type, model, dev->id);
                ide_padstr8(dev->buffer + 16, 16, model);                                 /* Product */
                ide_padstr8(dev->buffer + 32,  4,
                            cdrom_get_revision(dev->drv->type));    /* Revision */

                if (dev->drv->is_pioneer) {
                    dev->buffer[36] = 0x20;
                    ide_padstr8(dev->buffer + 37, 10, "1991/01/01");                      /* Date */
                }

                if (max_len == 96)
                    idx = 96;
                else
                    idx = cdrom_get_inquiry_len(dev->drv->type);

                dev->buffer[4] = idx - 5;
            }

atapi_out:
            dev->buffer[size_idx] = idx - preamble_len;
            len                   = idx;

            len = MIN(len, max_len);

            scsi_cdrom_set_buf_len(dev, BufLen, &max_len);
            scsi_cdrom_log(dev->log, "Inquiry = %d, max = %d, BufLen = %d.\n", len,
                           max_len, *BufLen);

            scsi_cdrom_data_command_finish(dev, len, len, max_len, 0);
            break;

        case GPCMD_REPAIR_TRACK:
            if (!cdrom_is_writable(dev->drv->type)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_VERIFY_10:
        case GPCMD_VERIFY_12: {
            uint32_t vpos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                            ((uint32_t) cdb[4] << 8) | cdb[5];
            uint32_t vlen = (cdb[0] == GPCMD_VERIFY_10) ?
                            (((uint32_t) cdb[7] << 8) | cdb[8]) :
                            (((uint32_t) cdb[6] << 24) | ((uint32_t) cdb[7] << 16) |
                             ((uint32_t) cdb[8] << 8) | cdb[9]);

            /* No byte-by-byte compare (BYTCHK): MMC lets a drive refuse it. */
            if (cdb[1] & 0x02) {
                scsi_cdrom_invalid_field(dev, cdb[1]);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            if ((vlen > 0) && ((uint64_t) vpos + vlen > (uint64_t) dev->drv->cdrom_capacity + 1)) {
                scsi_cdrom_lba_out_of_range(dev);
                break;
            }
            scsi_cdrom_command_complete(dev);
            break;
        }

        case GPCMD_PREVENT_REMOVAL:
            dev->cd_prevent = cdb[4] & 0x01;
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_PAUSE_RESUME:
        case GPCMD_PAUSE_RESUME_ALT:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            cdrom_audio_pause_resume(dev->drv, cdb[8] & 0x01);
            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_SEEK_6:
        case GPCMD_SEEK_10:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
            dev->was_cached = 0;

            switch (dev->current_cdb[0]) {
                case GPCMD_SEEK_6:
                    pos = (cdb[2] << 8) | cdb[3];
                    break;
                case GPCMD_SEEK_10:
                    pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                    break;

                default:
                    break;
            }

            scsi_cdrom_calculate_seek_diff(dev, pos);

            /* Stop the audio playing. */
            cdrom_stop(dev->drv);

            if (dev->use_cdb_9 && (dev->current_cdb[0] == GPCMD_SEEK_10))
                cdrom_seek(dev->drv, pos, cdb[9] & 0xc0);
            else
                cdrom_seek(dev->drv, pos, 0);

            dev->sector_pos     = dev->drv->seek_pos;

            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_READ_CDROM_CAPACITY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);
            dev->was_cached = dev->toc_cached;

            scsi_cdrom_buf_alloc(dev, 8);

            /* IMPORTANT: What's returned is the last LBA block. */
            memset(dev->buffer, 0, 8);
            dev->buffer[0] = (dev->drv->cdrom_capacity >> 24) & 0xff;
            dev->buffer[1] = (dev->drv->cdrom_capacity >> 16) & 0xff;
            dev->buffer[2] = (dev->drv->cdrom_capacity >> 8) & 0xff;
            dev->buffer[3] = (dev->drv->cdrom_capacity) & 0xff;
            dev->buffer[6] = 8;
            len            = 8;

            // Undo the overflow if disc capacity is blank
            if (cdrom_is_blank(dev->drv)) {
                dev->buffer[0] = 0x00;
                dev->buffer[1] = 0x00;
                dev->buffer[2] = 0x00;
                dev->buffer[3] = 0x00;
            }

            scsi_cdrom_log(dev->log, "CD-ROM Capacity: %08X\n",
                           dev->drv->cdrom_capacity);

            scsi_cdrom_cache_toc(dev);
            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            break;

        case GPCMD_STOP_PLAY_SCAN:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);

            /*
               The "Illegal mode for this track" error is invalid for this command
               and trips Nero Burning ROM 4.x when attempting to copy a CD.
             */

            scsi_cdrom_stop(sc);
            scsi_cdrom_command_complete(dev);
            break;

        case GPCMD_READ_BUFFER_CAPACITY:
            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_IN);

            scsi_cdrom_buf_alloc(dev, 12);

            memset(dev->buffer, 0, 12);

            int block = cdb[1] & 1;

            len = cdrom_read_buffer_capacity(dev->drv, dev->buffer, block);

            if (len < 0) {
                scsi_cdrom_invalid_field(dev, cdb[1]);
                break;
            }

            scsi_cdrom_set_buf_len(dev, BufLen, &len);

            scsi_cdrom_data_command_finish(dev, len, len, len, 0);
            break;

        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
        case GPCMD_WRITE_AND_VERIFY_10:
        case GPCMD_WRITE_12:
        case GPCMD_WRITE_AND_VERIFY_12: {
            if (!scsi_cdrom_is_recorder(dev)) {
                scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
                break;
            }

            if (dev->drv->dvd_ram && !scsi_cdrom_dvdram_writable(dev)) {
                /* A protected disc, or a drive that only reads DVD-RAM. */
                if (dev->drv->dvd_ram_wp || !cdrom_is_dvdram(dev->drv->type))
                    scsi_cdrom_error_common(dev, SENSE_DATA_PROTECT, ASC_WRITE_PROTECTED, 0x00, 0);
                else
                    scsi_cdrom_not_ready(dev);
                break;
            }

            scsi_cdrom_set_phase(dev, SCSI_PHASE_DATA_OUT);

            dev->was_cached          = 0;
            dev->drv->cached_sector  = -1;

            int data_block_type      = dev->ms_pages_saved.pages[GPMODE_CDROM_WRITE_PARAMETERS_PAGE][4] & 0x0f;
            int block_size;

            if ((cdb[1] & 6) == 6)
                scsi_cdrom_invalid_field(dev, cdb[1]);
            else {
                switch (dev->current_cdb[0]) {
                    case GPCMD_WRITE_6:
                        dev->sector_len = cdb[4];
                        /*
                           For READ (6) and WRITE (6), a length of 0 indicates a transfer of
                           256 sectors.
                         */
                        if (dev->sector_len == 0)
                            dev->sector_len = 256;
                        dev->sector_pos = ((((uint32_t) cdb[1]) & 0x1f) << 16) |
                                          (((uint32_t) cdb[2]) << 8) | ((uint32_t) cdb[3]);
                        scsi_cdrom_log(dev->log, "WRITE (6):  Length: %i, LBA: %i\n",
                                       dev->sector_len, dev->sector_pos);
                        break;
                    case GPCMD_WRITE_10:
                    case GPCMD_WRITE_AND_VERIFY_10:
                        dev->sector_len = (cdb[7] << 8) | cdb[8];
                        dev->sector_pos = (cdb[2] << 24) | (cdb[3] << 16) |
                                          (cdb[4] << 8) | cdb[5];
                        scsi_cdrom_log(dev->log, "WRITE (10): Length: %i, LBA: %i\n",
                                       dev->sector_len, dev->sector_pos);
                        break;
                    case GPCMD_WRITE_12:
                    case GPCMD_WRITE_AND_VERIFY_12:
                        dev->sector_len = (((uint32_t) cdb[6]) << 24) |
                                          (((uint32_t) cdb[7]) << 16) |
                                          (((uint32_t) cdb[8]) << 8) | ((uint32_t) cdb[9]);
                        dev->sector_pos = (((uint32_t) cdb[2]) << 24) |
                                          (((uint32_t) cdb[3]) << 16) |
                                          (((uint32_t) cdb[4]) << 8) | ((uint32_t) cdb[5]);
                        scsi_cdrom_log(dev->log, "WRITE (12): Length: %i, LBA: %i\n",
                                       dev->sector_len, dev->sector_pos);
                        break;

                    default:
                        break;
                }

                if (dev->drv->dvd_ram &&
                    (((uint64_t) dev->sector_pos + dev->sector_len) >
                     ((uint64_t) dev->drv->cdrom_capacity + 1))) {
                    scsi_cdrom_lba_out_of_range(dev);
                    break;
                }

                /* Under SAO this depends on the track the command starts in. */
                block_size = scsi_cdrom_get_write_block_size(dev);

                if (block_size == 0) {
                    scsi_cdrom_invalid_field(dev, data_block_type);
                    break;
                }

                alloc_length = block_size;

                if (dev->sector_len) {
                    dev->drv->cached_sector  = -2;

                    max_len               = dev->sector_len;
                    dev->requested_blocks = max_len;

                    dev->packet_len = max_len * alloc_length;
                    scsi_cdrom_buf_alloc(dev, dev->packet_len);

                    scsi_cdrom_calculate_seek_diff(dev, pos);
                    dev->drv->seek_pos  = dev->sector_pos;

                    /* Any of these commands stop the audio playing. */
                    cdrom_stop(dev->drv);

                    dev->block_len      = block_size;
                    dev->buffer_pos     = 0x00000000;

                    alloc_length        = dev->requested_blocks * dev->block_len;

                    dev->packet_len     = alloc_length;

                    scsi_cdrom_set_buf_len(dev, BufLen,
                                           (int32_t *) &dev->packet_len);

                    scsi_cdrom_data_command_finish(dev, alloc_length,
                                                   dev->block_len,
                                                   alloc_length, 1);

                    ui_sb_update_icon_write(SB_CDROM | dev->id,
                                            dev->packet_status != PHASE_COMPLETE);
                } else {
                    scsi_cdrom_set_phase(dev, SCSI_PHASE_STATUS);
                    /* scsi_cdrom_log(dev->log, "All done - callback set\n"); */
                    dev->packet_status = PHASE_COMPLETE;
                    dev->callback      = 20.0 * CDROM_TIME;
                    scsi_cdrom_set_callback(dev);
                }
            }
            break;
        } default:
            scsi_cdrom_illegal_opcode(dev, dev->current_cdb[0]);
            break;
    }

    /* scsi_cdrom_log(dev->log, "Phase: %02X, request length: %i\n", dev->tf->phase,
                      dev->tf->request_length); */

    if ((dev->packet_status == PHASE_COMPLETE) || (dev->packet_status == PHASE_ERROR))
        scsi_cdrom_buf_free(dev);
}

static void
scsi_cdrom_command_stop(scsi_common_t *sc)
{
    scsi_cdrom_t *dev = (scsi_cdrom_t *) sc;

    if ((dev->pd != NULL) && (dev->active_lun != PD_ROLE_CD)) {
        scsi_pd_command_stop(dev);
        return;
    }

    scsi_cdrom_command_complete(dev);
    scsi_cdrom_buf_free(dev);
}

static void
scsi_cdrom_philips_cue_entry(uint8_t *cue, int *num, const uint8_t ctl_adr, const uint8_t tno,
                             const uint8_t index, const int32_t lba)
{
    const int32_t abs = lba + 150;

    if (*num >= 256)
        return;

    cue[(*num * 8) + 0] = ctl_adr;
    cue[(*num * 8) + 1] = tno;
    cue[(*num * 8) + 2] = index;
    cue[(*num * 8) + 3] = 0x00;
    cue[(*num * 8) + 4] = 0x00;
    cue[(*num * 8) + 5] = abs / 4500;
    cue[(*num * 8) + 6] = (abs / 75) % 60;
    cue[(*num * 8) + 7] = abs % 75;
    (*num)++;
}

/* Turns the track descriptors of WRITE SESSION into the cue sheet of the raw session write. */
static int
scsi_cdrom_philips_write_session(scsi_cdrom_t *dev, const uint8_t *pl, const int len)
{
    const uint8_t     *cat = dev->ms_pages_saved.pages[GPMODE_CATALOGUE_PAGE_PHILIPS];
    cdrom_write_info_t wi;
    uint8_t            cue[256 * 8] = { 0x00 };
    int                num          = 0;
    int                pos          = 0;
    int                tracks       = 0;
    uint8_t            ctl          = 0x00;
    int32_t            prev_stop    = 0;
    uint8_t            tno;

    if (scsi_cdrom_philips_write_info(dev, &wi))
        return -1;

    tno = wi.next_track;

    if (cat[2] & 0x80) {
        char mcn[13];

        for (int i = 0; i < 13; i++)
            mcn[i] = '0' + ((cat[3 + (i / 2)] >> ((i & 1) ? 0 : 4)) & 0x0f);

        cue[(num * 8) + 0] = 0x02;
        memcpy(&(cue[(num * 8) + 1]), &(mcn[0]), 7);
        num++;
        cue[(num * 8) + 0] = 0x02;
        memcpy(&(cue[(num * 8) + 1]), &(mcn[7]), 6);
        num++;
    }

    while ((pos + 20) <= len) {
        const uint8_t *d     = &(pl[pos]);
        const int      dlen  = (d[0] << 8) | d[1];
        const int      total = ((dlen & 3) == 2) ? (dlen + 2) : dlen;
        const int      n     = (total - 20) / 4;
        const int32_t  start = (d[12] << 24) | (d[13] << 16) | (d[14] << 8) | d[15];
        int32_t        stop;

        if ((total < 20) || ((pos + total) > len) || (tno > 99) || (n > 98))
            return -1;

        ctl  = d[2] & 0x0f;
        stop = (d[total - 4] << 24) | (d[total - 3] << 16) | (d[total - 2] << 8) | d[total - 1];

        if (d[2] & 0x80) {
            char isrc[12];

            for (int i = 0; i < 5; i++)
                isrc[i] = (d[3 + i] & 0x3f) + 0x30;
            for (int i = 0; i < 7; i++)
                isrc[5 + i] = '0' + ((d[8 + (i / 2)] >> ((i & 1) ? 0 : 4)) & 0x0f);

            for (int i = 0; i < 2; i++) {
                cue[(num * 8) + 0] = (ctl << 4) | 0x03;
                cue[(num * 8) + 1] = tno;
                memcpy(&(cue[(num * 8) + 2]), &(isrc[i * 6]), 6);
                num++;
            }
        }

        if (tracks == 0)
            scsi_cdrom_philips_cue_entry(cue, &num, (ctl << 4) | 0x01, tno, 0, start - 150);
        else if (prev_stop < start)
            scsi_cdrom_philips_cue_entry(cue, &num, (ctl << 4) | 0x01, tno, 0, prev_stop);

        scsi_cdrom_philips_cue_entry(cue, &num, (ctl << 4) | 0x01, tno, 1, start);

        for (int i = 0; i < n; i++) {
            const int32_t idx_lba = (d[16 + (i * 4)] << 24) | (d[17 + (i * 4)] << 16) |
                                    (d[18 + (i * 4)] << 8) | d[19 + (i * 4)];

            scsi_cdrom_philips_cue_entry(cue, &num, (ctl << 4) | 0x01, tno, i + 2, idx_lba);
        }

        prev_stop = stop;
        pos      += total;
        tno++;
        tracks++;
    }

    if ((tracks == 0) || (num >= 256))
        return -1;

    scsi_cdrom_philips_cue_entry(cue, &num, (ctl << 4) | 0x01, 0xaa, 1, prev_stop);

    return cdrom_send_cuesheet(dev->drv, cue, num * 8);
}

/* The catalogue number and ISRC are the ones set with the mode pages for writing. */
static void
scsi_cdrom_philips_subchannel(scsi_cdrom_t *dev, const uint8_t format)
{
    const uint8_t *cat   = dev->ms_pages_saved.pages[GPMODE_CATALOGUE_PAGE_PHILIPS];
    const uint8_t *wt    = dev->ms_pages_saved.pages[GPMODE_WRITE_TRACK_PAGE_PHILIPS];
    uint8_t       *mcn_b = NULL;
    uint8_t       *isrc_b = NULL;
    uint8_t       *mcv   = NULL;
    uint8_t       *tcv   = NULL;
    int            has_isrc = 0;

    switch (format) {
        default:
            return;
        case 0x00:
            mcv    = &(dev->buffer[0x10]);
            mcn_b  = &(dev->buffer[0x11]);
            tcv    = &(dev->buffer[0x20]);
            isrc_b = &(dev->buffer[0x21]);
            break;
        case 0x02:
            mcv   = &(dev->buffer[8]);
            mcn_b = &(dev->buffer[9]);
            break;
        case 0x03:
            tcv    = &(dev->buffer[8]);
            isrc_b = &(dev->buffer[9]);
            break;
    }

    if (mcn_b != NULL) {
        if (cat[2] & 0x80) {
            *mcv = 0x80;

            for (int i = 0; i < 13; i++)
                mcn_b[i] = '0' + ((cat[3 + (i / 2)] >> ((i & 1) ? 0 : 4)) & 0x0f);
        }
    }

    for (int i = 5; i < 14; i++)
        has_isrc |= wt[i];

    if ((isrc_b != NULL) && has_isrc) {
        *tcv = 0x80;

        for (int i = 0; i < 5; i++)
            isrc_b[i] = (wt[5 + i] & 0x3f) + 0x30;
        for (int i = 0; i < 7; i++)
            isrc_b[5 + i] = '0' + ((wt[10 + (i / 2)] >> ((i & 1) ? 0 : 4)) & 0x0f);
    }
}

/* M16A 5453h / M25E 54DAh stage the entire MODE SELECT list before
 * changing any settings. The audio page accepts more than its changeable
 * mask suggests, including SOTC and both volume bytes on M25E. */
static int
scsi_cdrom_nec260_mode_select(scsi_cdrom_t *dev, unsigned len)
{
    const uint8_t *buf   = dev->buffer;
    const uint8_t *error = NULL;
    const uint8_t *cd    = NULL;
    const uint8_t *audio = NULL;

    if (len < 8 || buf[0] || buf[1] || buf[3] || buf[4] || buf[5] || buf[6] || buf[7])
        return 0;

    for (unsigned pos = 8; pos < len; ) {
        const uint8_t *p = &buf[pos];
        const unsigned size = (p[0] == GPMODE_CDROM_AUDIO_PAGE) ? 16 : 8;

        if ((size > len - pos) || (p[1] != size - 2))
            return 0;

        switch (p[0]) {
            case GPMODE_R_W_ERROR_PAGE:
                if (p[4] || p[5] || p[6] || p[7])
                    return 0;
                error = p;
                break;
            case GPMODE_CDROM_PAGE:
                if (p[2] || (p[3] > 15) || memcmp(p + 4, dev->ms_pages_default.pages[GPMODE_CDROM_PAGE] + 4, 4))
                    return 0;
                cd = p;
                break;
            case GPMODE_CDROM_AUDIO_PAGE:
                if (((p[2] != 0x04) && (p[2] != 0x06)) || p[3] || p[4] || p[5] || p[6] || p[7] ||
                    (p[8] > 2) || (p[10] > 2) || p[12] || p[13] || p[14] || p[15])
                    return 0;
                audio = p;
                break;
            default:
                return 0;
        }
        pos += size;
    }

    if (error) {
        dev->ms_pages_saved.pages[GPMODE_R_W_ERROR_PAGE][2] = error[2] & 1;
        dev->ms_pages_saved.pages[GPMODE_R_W_ERROR_PAGE][3] = error[3];
    }
    if (cd)
        dev->ms_pages_saved.pages[GPMODE_CDROM_PAGE][3] = cd[3];
    if (audio) {
        uint8_t *saved = dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE];
        memcpy(saved, audio, 16);
        if (!dev->ms_pages_changeable.pages[GPMODE_CDROM_AUDIO_PAGE][9])
            saved[9] = saved[11] = 0xff;
    }

    return 1;
}

/* The command second phase function, needed for Mode Select. */
static uint8_t
scsi_cdrom_phase_data_out(scsi_common_t *sc)
{
    scsi_cdrom_t *dev = (scsi_cdrom_t *) sc;
    uint16_t      block_desc_len;
    uint16_t      pos;
    uint16_t      param_list_len;
    uint16_t      i;
    uint8_t       error          = 0;
    uint8_t       page;
    uint8_t       page_len;
    uint8_t       hdr_len;
    uint8_t       val;
    uint8_t       old_val;
    uint8_t       ch;
    int           ret;

    if ((dev->pd != NULL) && (dev->active_lun != PD_ROLE_CD))
        return scsi_pd_phase_data_out(dev);

    switch (dev->current_cdb[0]) {
        case GPCMD_MODE_SELECT_6:
        case GPCMD_MODE_SELECT_10:
            if (dev->current_cdb[0] == GPCMD_MODE_SELECT_10) {
                hdr_len        = 8;
                param_list_len = dev->current_cdb[7];
                param_list_len <<= 8;
                param_list_len |= dev->current_cdb[8];
                if (scsi_cdrom_is_nec260(dev->drv)) {
                    if (!scsi_cdrom_nec260_mode_select(dev, param_list_len)) {
                        scsi_cdrom_invalid_field_pl(dev, 0);
                        scsi_cdrom_buf_free(dev);
                        return 0;
                    }
                    break;
                }
            } else {
                hdr_len        = 4;
                param_list_len = dev->current_cdb[4];
            }

            if (dev->drv->bus_type == CDROM_BUS_SCSI) {
                if (dev->current_cdb[0] == GPCMD_MODE_SELECT_6) {
                    block_desc_len = dev->buffer[2];
                    block_desc_len <<= 8;
                    block_desc_len |= dev->buffer[3];
                    scsi_cdrom_log(dev->log, "BlockDescLen (6): %d, "
                                   "ParamListLen (6): %d\n", block_desc_len, param_list_len);
                } else {
                    block_desc_len = dev->buffer[6];
                    block_desc_len <<= 8;
                    block_desc_len |= dev->buffer[7];
                }
            } else
                block_desc_len = 0;

            if (block_desc_len >= 8) {
                pos = hdr_len + 5;
                uint32_t new_ss = ((uint32_t) dev->buffer[pos] << 16) |
                                  ((uint32_t) dev->buffer[pos + 1] << 8) |
                                  dev->buffer[pos + 2];

                if (dev->drv->dvd_ram && (new_ss != COOKED_SECTOR_SIZE)) {
                    scsi_cdrom_invalid_field_pl(dev, new_ss);
                    error = 1;
                } else {
                    dev->drv->sector_size = new_ss;
                    scsi_cdrom_log(dev->log, "Sector size now %i bytes\n",
                                   dev->drv->sector_size);

                    error |= scsi_cdrom_update_sector_flags(dev);
                }
            }

            pos = hdr_len + block_desc_len;

            scsi_cdrom_dump(dev, "MODE SELECT payload", dev->buffer, MIN(param_list_len, 256));

#ifdef ENABLE_SCSI_CDROM_LOG
            for (uint16_t j = 0; j < pos; j++)
                scsi_cdrom_log(dev->log, "Buffer Mode Select, pos=%d, data=%02x.\n",
                               j, dev->buffer[j]);
#endif
            if (!error)  while (1) {
                if (pos >= param_list_len) {
                    scsi_cdrom_log(dev->log, "Buffer has only block descriptor\n");
                    break;
                }

                page     = dev->buffer[pos] & 0x3F;
                page_len = dev->buffer[pos + 1];

                pos += 2;

                /* Ignore any page codes with zero length. */
                if (page_len == 0)
                    continue;

                if (dev->drv->is_sony && (page == 0x08) && (page_len == 0x02))
                    dev->drv->sony_msf = dev->buffer[pos] & 0x01;

                if (!(dev->ms_page_flags & (1LL << ((uint64_t) page)))) {
                    scsi_cdrom_log(dev->log, "Unimplemented page %02X\n", page);
                    error |= 1;
                    break;
                } else {
                    scsi_cdrom_log(dev->log, "Implemented page %02X, length %02X\n", page, page_len);
                    for (i = 0; i < page_len; i++) {
                        uint8_t pg = page;

                        if (dev->drv->is_sony &&
                            (page == GPMODE_CDROM_AUDIO_PAGE_SONY) &&
                            (i >= 6) && (i <= 13))
                            pg = GPMODE_CDROM_AUDIO_PAGE;

                        ch      = dev->ms_pages_changeable.pages[pg][i + 2];
                        val     = dev->buffer[pos + i];
                        old_val = dev->ms_pages_saved.pages[pg][i + 2];
                        if (val != old_val) {
                            if (ch)
                                dev->ms_pages_saved.pages[pg][i + 2] = val;
                            else {
                                scsi_cdrom_log(dev->log, "Unchangeable value on position "
                                               "%02X on page %02X\n", i + 2, page);
                                scsi_cdrom_invalid_field_pl(dev, val);
                                error |= 1;
                                break;
                            }
                        }
                    }

                    if (error)
                        break;
                }

                pos += page_len;

                val = dev->ms_pages_default.pages[page][0] & 0x80;

                if (dev->do_page_save && val)
                    scsi_cdrom_mode_sense_save(dev);

                if (pos >= dev->total_length)
                    break;
            }

            if (error) {
                scsi_cdrom_buf_free(dev);
                scsi_cdrom_command_stop((scsi_common_t *) dev);
                return 0;
            }
            break;
        case 0xc9:
            if (dev->drv->is_sony) {
                for (i = 0; i < 18; i++) {
                    if ((i >= 8) && (i <= 15))
                        dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE][i] =
                            dev->buffer[i];
                    else
                        dev->ms_pages_saved.pages[GPMODE_CDROM_AUDIO_PAGE_SONY][i] =
                            dev->buffer[i];
                }
            }
            break;
        case GPCMD_SEND_CUE_SHEET: {
            int data_length = dev->current_cdb[6] << 16 |
                              dev->current_cdb[7] << 8 |
                              dev->current_cdb[8];
            ret = cdrom_send_cuesheet(dev->drv, dev->buffer, data_length);

            if (ret) {
                scsi_cdrom_invalid_field_pl(dev, 0);
                scsi_cdrom_buf_free(dev);
                return 0;
            }

            scsi_cdrom_buf_free(dev);
            break;
        }
        case GPCMD_WRITE_SESSION_PHILIPS:
            ret = scsi_cdrom_philips_write_session(dev, dev->buffer,
                                                   (dev->current_cdb[7] << 8) | dev->current_cdb[8]);

            if (ret) {
                dev->philips_in_seq = 0;
                scsi_cdrom_invalid_field_pl(dev, 0);
                scsi_cdrom_buf_free(dev);
                return 0;
            }

            scsi_cdrom_buf_free(dev);
            break;
        case GPCMD_FORMAT_UNIT: {
            const uint32_t blocks = ((uint32_t) dev->buffer[4] << 24) | (dev->buffer[5] << 16) |
                                    (dev->buffer[6] << 8) | dev->buffer[7];
            const uint8_t  type   = dev->buffer[8] >> 2;
            const uint32_t packet = (dev->buffer[9] << 16) | (dev->buffer[10] << 8) | dev->buffer[11];

            scsi_cdrom_dump(dev, "FORMAT UNIT parameters", dev->buffer, 12);
            scsi_cdrom_log(dev->log, "FORMAT UNIT: blocks=%u, type=%02X, packet=%u\n",
                           blocks, type, packet);

            /* A disc only ever has the one formatted session, so there is none to add. */
            if (dev->drv->dvd_ram)
                /* Full format, or spare area expansion; the disc stays as it is. */
                ret = ((type == 0x00) || (type == 0x01)) ? cdrom_format(dev->drv, blocks, packet, 0) : -1;
            else if ((type == 0x00) || (type == 0x10) || (type == 0x11))
                ret = cdrom_format(dev->drv, blocks, packet, (type == 0x11));
            else
                ret = -1;

            if (ret) {
                scsi_cdrom_invalid_field_pl(dev, type);
                scsi_cdrom_buf_free(dev);
                return 0;
            }

            dev->toc_cached = 0;
            break;
        }
        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
        case GPCMD_WRITE_AND_VERIFY_10:
        case GPCMD_WRITE_12:
        case GPCMD_WRITE_AND_VERIFY_12:
            /* IDE takes sectors as they arrive, anything else has the whole transfer now. */
            if (dev->sector_len > 0) {
                dev->block_len = 0xffffffff;

                if (scsi_cdrom_blocks(dev, 1) <= 0) {
                    scsi_cdrom_buf_free(dev);
                    return 0;
                }
            }
            break;
        default:
            break;
    }

    scsi_cdrom_command_stop((scsi_common_t *) dev);
    return 1;
}

static void
scsi_cdrom_close(void *priv)
{
    scsi_cdrom_t *dev = (scsi_cdrom_t *) priv;

    if (dev != NULL) {
        if (dev->pd != NULL) {
            scsi_pd_close(dev->pd);
            dev->pd = NULL;
        }

        if (dev->tf != NULL)
            free(dev->tf);

        if (dev->log != NULL) {
            scsi_cdrom_log(dev->log, "Log closed\n");

            log_close(dev->log);
            dev->log = NULL;
        }

        free(dev);
    }
}

static int
scsi_cdrom_get_max(const ide_t *ide, UNUSED(const int ide_has_dma), const int type)
{
    const scsi_cdrom_t *dev         = (scsi_cdrom_t *) ide->sc;
    int                 ret;

    switch (type) {
        case TYPE_PIO:  case TYPE_SDMA:
        case TYPE_MDMA: case TYPE_UDMA:
            ret = cdrom_get_transfer_max(dev->drv->type, type);
            break;
        default:
            ret = -1;
            break;
    }

    return ret;
}

static int
scsi_cdrom_get_timings(const ide_t *ide, UNUSED(const int ide_has_dma), const int type)
{
    const scsi_cdrom_t *dev             = (scsi_cdrom_t *) ide->sc;
    int                 has_dma         = cdrom_has_dma(dev->drv->type);
    int                 pio_cyc_time[5] = { 600, 383, 240, 180, 120 };
    int                 max_pio         = cdrom_get_transfer_max(dev->drv->type, TYPE_PIO);
    int                 ret;

    switch (type) {
        case TIMINGS_DMA:
            ret = has_dma ? 120 : 0;
            break;
        case TIMINGS_PIO:
            if (max_pio <= 0)
                ret = 600;
            else if (max_pio == 1)
                ret = 383;
            else
                ret = 240;
            break;
        case TIMINGS_PIO_FC:
            if (max_pio > 4)
                ret = 120;
            else if (max_pio < 0)
                ret = 600;
            else
                ret = pio_cyc_time[max_pio];
            break;
        default:
            ret = 0;
            break;
    }

    return ret;
}

/**
 * Fill in ide->buffer with the output of the "IDENTIFY PACKET DEVICE" command
 */
static void
scsi_cdrom_identify(const ide_t *ide, UNUSED(const int ide_has_dma))
{
    const scsi_cdrom_t *dev         = (scsi_cdrom_t *) ide->sc;
    char                model[2048] = { 0 };
    const int           has_dma     = cdrom_has_dma(dev->drv->type);

    cdrom_get_identify_model(dev->drv->type, model, dev->id);

    scsi_cdrom_log(dev->log, "ATAPI Identify: %s\n", model);

    if (cdrom_is_legacy_atapi(dev->drv->type)) {
        /* Reproduces the IDENTIFY PACKET DEVICE data of a real NEC CDR-260, strings unswapped. */
        char legacy_model[64] = { 0 };
        char inq_model[32]    = { 0 };

        cdrom_get_inquiry_model(dev->drv->type, inq_model, dev->id);
        snprintf(legacy_model, sizeof(legacy_model), "%-20s%s",
                 cdrom_get_inquiry_vendor(dev->drv->type), inq_model);

        ide->buffer[0] = 0x8080;
        ide_padstr8((uint8_t *) (ide->buffer + 10), 20, "");
        ide_padstr8((uint8_t *) (ide->buffer + 23), 8, cdrom_get_revision(dev->drv->type));
        ide_padstr8((uint8_t *) (ide->buffer + 27), 40, legacy_model);
        ide->buffer[50] = 0x0700;
        ide->buffer[62] = 0x0007;
        ide->buffer[63] = 0x0007;
        return;
    }

    if (dev->drv->is_early)
        ide->buffer[0] = 0x8000 | (5 << 8) | 0x80 | (1 << 5); /* ATAPI device, CD-ROM drive, removable media, interrupt DRQ */
    else
        ide->buffer[0] = 0x8000 | (5 << 8) | 0x80 | (2 << 5); /* ATAPI device, CD-ROM drive, removable media, accelerated DRQ */
    ide_padstr((char *) (ide->buffer + 10), "", 20);                                   /* Serial Number */

    ide_padstr((char *) (ide->buffer + 23), cdrom_get_revision(dev->drv->type), 8);    /* Firmware */
    ide_padstr((char *) (ide->buffer + 27), model, 40);                                /* Model */

    ide->buffer[49]  = 0x200;  /* LBA supported */
    ide->buffer[126] = 0xfffe; /* Interpret zero byte count limit as maximum length */

    if (has_dma) {
        ide->buffer[71] = 30;
        ide->buffer[72] = 30;
        ide->buffer[80] = 0x7e; /*ATA-1 to ATA-6 supported*/
        ide->buffer[81] = 0x19; /*ATA-6 revision 3a supported*/
    }
}

/* Drives reached through a parallel-port bridge, indexed by LPT port. */
static scsi_device_t lpt_cdrom_devices[PARALLEL_MAX];

/*
 * Hand a parallel-port bridge the drive assigned to its port, or NULL if none
 * is. The bridge owns the wire protocol; the drive owns ATAPI.
 */
scsi_device_t *
cdrom_get_lpt_device(const uint8_t port)
{
    if (port >= PARALLEL_MAX)
        return NULL;

    return (lpt_cdrom_devices[port].sc == NULL) ? NULL : &lpt_cdrom_devices[port];
}

void
scsi_cdrom_drive_reset(const int c)
{
    cdrom_t       *drv = &cdrom[c];
    const uint8_t  scsi_bus = (drv->scsi_device_id >> 4) & 0x0f;
    const uint8_t  scsi_id  = drv->scsi_device_id & 0x0f;
    uint8_t        valid = 0;

    if (drv->bus_type == CDROM_BUS_SCSI) {
        /* Make sure to ignore any SCSI CD-ROM drive that has an out of range SCSI bus. */
        if (scsi_bus >= SCSI_BUS_MAX)
            return;

        /* Make sure to ignore any SCSI CD-ROM drive that has an out of range ID. */
        if (scsi_id >= SCSI_ID_MAX)
            return;
    }

    /* Make sure to ignore any ATAPI CD-ROM drive that has an out of range IDE channel. */
    if ((drv->bus_type == CDROM_BUS_ATAPI) && (drv->ide_channel >= IDE_DRIVES_MAX))
        return;

    if (drv->priv == NULL) {
        drv->priv          = (scsi_cdrom_t *) calloc(1, sizeof(scsi_cdrom_t));
        scsi_cdrom_t  *dev = (scsi_cdrom_t *) drv->priv;

        char n[1024]       = { 0 };

        sprintf(n, "CD-ROM %i SCSI ", c + 1);
        dev->log = log_open(n);
    }

    scsi_cdrom_t  *dev = (scsi_cdrom_t *) drv->priv;

    dev->id  = c;
    dev->drv = drv;

    dev->cur_lun       = SCSI_LUN_USE_CDB;

    dev->toc_cached    = 0;

    drv->cached_sector = -1;
    drv->subc_sector   = -1;

    drv->insert        = scsi_cdrom_insert;
    drv->get_volume    = scsi_cdrom_get_volume;
    drv->get_channel   = scsi_cdrom_is_nec260(drv) ? scsi_cdrom_nec260_get_channel : scsi_cdrom_get_channel;
    drv->close         = scsi_cdrom_close;
    drv->insert_blank     = scsi_cdrom_insert_blank;

    drv->sector_size = 2048;
    (void) scsi_cdrom_update_sector_flags(dev);

    if ((drv->bus_type == CDROM_BUS_LPT) && (drv->lpt_bridge != HDD_LPT_BPCK)) {
        /* Behind a bridge with an IDE board: an ATAPI drive, its master. */
        ide_t *id = ide_get_drive(ide_lpt_channel(drv->res & (PARALLEL_MAX - 1)));

        if (id) {
            dev->ven_cmd               = NULL;
            memset(dev->ven_cmd_is_data, 0x00, sizeof(dev->ven_cmd_is_data));
            dev->use_cdb_9             = 0;
            dev->ms_page_flags         = scsi_cdrom_ms_page_flags;
            dev->ms_pages_default      = scsi_cdrom_ms_pages_default;
            dev->ms_pages_changeable   = scsi_cdrom_ms_pages_changeable;

            id->sc                     = (scsi_common_t *) dev;
            dev->tf                    = id->tf;
            IDE_ATAPI_IS_EARLY         = dev->drv->is_early;
            id->get_max                = scsi_cdrom_get_max;
            id->get_timings            = scsi_cdrom_get_timings;
            id->identify               = scsi_cdrom_identify;
            id->stop                   = scsi_cdrom_stop;
            id->packet_command         = scsi_cdrom_command;
            id->device_reset           = scsi_cdrom_reset;
            id->phase_data_out         = scsi_cdrom_phase_data_out;
            id->command_stop           = scsi_cdrom_command_stop;
            id->bus_master_error       = scsi_cdrom_bus_master_error;
            id->read                   = scsi_cdrom_read;
            id->write                  = NULL;
            id->interrupt_drq          = dev->drv->is_early;
            id->legacy_atapi           = cdrom_is_legacy_atapi(dev->drv->type);

            valid = 1;

            ide_atapi_attach(id);
        }
    } else if (drv->bus_type == CDROM_BUS_LPT) {
        /*
         * Parallel-port drive, reached through a bridge. There is no bus to
         * attach to: the bridge fetches the drive from lpt_cdrom_devices[] by
         * its own port number, and drives it with the same entry points a
         * SCSI drive uses.
         */
        if (dev->tf == NULL)
            dev->tf              = (ide_tf_t *) calloc(1, sizeof(ide_tf_t));

        dev->ms_page_flags       = scsi_cdrom_ms_page_flags;
        dev->ms_pages_default    = scsi_cdrom_ms_pages_default;
        dev->ms_pages_changeable = scsi_cdrom_ms_pages_changeable;

        scsi_device_t *sd        = &lpt_cdrom_devices[drv->res & (PARALLEL_MAX - 1)];

        sd->sc                   = (scsi_common_t *) dev;
        sd->command              = scsi_cdrom_command;
        sd->request_sense        = scsi_cdrom_request_sense_for_scsi;
        sd->reset                = scsi_cdrom_reset;
        sd->phase_data_out       = scsi_cdrom_phase_data_out;
        sd->command_stop         = scsi_cdrom_command_stop;
        sd->type                 = SCSI_REMOVABLE_CDROM;

        valid                    = 1;
    } else if (drv->bus_type == CDROM_BUS_SCSI) {
        char *vendor               = cdrom_get_vendor(dev->drv->type);

        dev->ven_cmd               = NULL;
        memset(dev->ven_cmd_is_data, 0x00, sizeof(dev->ven_cmd_is_data));
        dev->use_cdb_9             = 0;
        dev->ms_page_flags         = scsi_cdrom_ms_page_flags_scsi;
        dev->ms_pages_default      = scsi_cdrom_ms_pages_default_scsi;
        dev->ms_pages_changeable   = scsi_cdrom_ms_pages_changeable_scsi;

        if (dev->drv->is_plextor)
            dev->ven_cmd               = scsi_cdrom_command_plextor;
        else if (dev->drv->is_chinon)
            dev->ven_cmd               = scsi_cdrom_command_chinon;
        else if (dev->drv->is_sony) {
            dev->ven_cmd               = scsi_cdrom_command_dec_sony_texel;
            dev->ven_cmd_is_data[0xc0] = 1;
            dev->ven_cmd_is_data[0xc1] = 1;
            dev->ven_cmd_is_data[0xc2] = 1;
            dev->ven_cmd_is_data[0xc3] = 1;
            dev->ms_page_flags         = scsi_cdrom_ms_page_flags_sony_scsi;
            dev->ms_pages_default      = scsi_cdrom_ms_pages_default_sony_scsi;
            dev->ms_pages_changeable   = scsi_cdrom_ms_pages_changeable_sony_scsi;
        } else if (!strcmp(vendor, "MATSHITA") && !cdrom_is_pd(dev->drv->type))
            dev->ven_cmd               = scsi_cdrom_command_matsushita;
        else if (!strcmp(vendor, "NEC")) {
            dev->ven_cmd               = scsi_cdrom_command_nec;
            dev->ven_cmd_is_data[0xdd] = 1;
            dev->ven_cmd_is_data[0xde] = 1;
        } else if (dev->drv->is_pioneer) {
            dev->ven_cmd               = scsi_cdrom_command_pioneer;
            dev->ven_cmd_is_data[0xc1] = 1;
            dev->ven_cmd_is_data[0xc2] = 1;
            dev->ven_cmd_is_data[0xc3] = 1;
        } else if (dev->drv->is_toshiba) {
            dev->ven_cmd               = scsi_cdrom_command_toshiba;
            dev->ven_cmd_is_data[0xc6] = 1;
            dev->ven_cmd_is_data[0xc7] = 1;
            dev->use_cdb_9             = 1;
        } else if (dev->drv->is_philips) {
            dev->ven_cmd               = scsi_cdrom_command_philips;
            dev->ven_cmd_is_data[0xd3] = 1;
            dev->ven_cmd_is_data[0xed] = 1;
            dev->ms_page_flags         = scsi_cdrom_ms_page_flags_philips;
            dev->ms_pages_default      = scsi_cdrom_ms_pages_default_philips;
            dev->ms_pages_changeable   = scsi_cdrom_ms_pages_changeable_philips;
            memset(&dev->ms_pages_changeable.pages[GPMODE_INCREMENT_PAGE_PHILIPS][2], 0xff, 4 * 49 + 1);
            memset(&dev->ms_pages_changeable.pages[GPMODE_INCREMENT_EXT_PAGE_PHILIPS][2], 0xff, 4 * 49);
            dev->philips_in_seq        = 0;
            dev->philips_inc           = 0;
            dev->philips_internal      = 0;
            dev->philips_packet        = 0;
        } else if (cdrom_is_writable(dev->drv->type)) {
            dev->ms_page_flags         = scsi_cdrom_ms_page_flags_cdrw;
            dev->ms_pages_default      = scsi_cdrom_ms_pages_default_cdrw;
            dev->ms_pages_changeable   = scsi_cdrom_ms_pages_changeable_cdrw;
        }

        scsi_cdrom_log(dev->log, "Mode sense page 2A length: %02X\n",
                       dev->ms_pages_default.pages[0x2a][0x01]);

        if (dev->tf == NULL)
            dev->tf                  = (ide_tf_t *) calloc(1, sizeof(ide_tf_t));

        /* SCSI CD-ROM, attach to the SCSI bus. */
        scsi_device_t *sd        = &scsi_devices[scsi_bus][scsi_id];

        sd->sc                   = (scsi_common_t *) dev;
        sd->command              = scsi_cdrom_command;
        sd->request_sense        = scsi_cdrom_request_sense_for_scsi;
        sd->reset                = scsi_cdrom_reset;
        sd->phase_data_out       = scsi_cdrom_phase_data_out;
        sd->command_stop         = scsi_cdrom_command_stop;
        sd->type                 = SCSI_REMOVABLE_CDROM;

        valid                    = 1;

        scsi_cdrom_log(dev->log, "SCSI CD-ROM drive %i attached to SCSI ID %i\n",
                       c, cdrom[c].scsi_device_id);
    } else if (drv->bus_type == CDROM_BUS_ATAPI) {
        /* ATAPI CD-ROM, attach to the IDE bus. */
        ide_t *id = ide_get_drive(drv->ide_channel);

        /*
           If the IDE channel is initialized, we attach to it, otherwise, we do
           nothing - it's going to be a drive that's not attached to anything.
         */
        if (id) {
            dev->ven_cmd               = NULL;
            memset(dev->ven_cmd_is_data, 0x00, sizeof(dev->ven_cmd_is_data));
            dev->use_cdb_9             = 0;
            dev->ms_page_flags         = scsi_cdrom_ms_page_flags;
            dev->ms_pages_default      = scsi_cdrom_ms_pages_default;
            dev->ms_pages_changeable   = scsi_cdrom_ms_pages_changeable;

            id->sc                     = (scsi_common_t *) dev;
            dev->tf                    = id->tf;
            IDE_ATAPI_IS_EARLY         = dev->drv->is_early;
            id->get_max                = scsi_cdrom_get_max;
            id->get_timings            = scsi_cdrom_get_timings;
            id->identify               = scsi_cdrom_identify;
            id->stop                   = scsi_cdrom_stop;
            id->packet_command         = scsi_cdrom_command;
            id->device_reset           = scsi_cdrom_reset;
            id->phase_data_out         = scsi_cdrom_phase_data_out;
            id->command_stop           = scsi_cdrom_command_stop;
            id->bus_master_error       = scsi_cdrom_bus_master_error;
            id->read                   = scsi_cdrom_read;
            id->write                  = scsi_cdrom_write;
            id->interrupt_drq          = dev->drv->is_early;
            id->legacy_atapi           = cdrom_is_legacy_atapi(dev->drv->type);

            if (cdrom_is_writable(dev->drv->type)) {
                dev->ms_page_flags         = scsi_cdrom_ms_page_flags_cdrw;
                dev->ms_pages_default      = scsi_cdrom_ms_pages_default_cdrw;
                dev->ms_pages_changeable   = scsi_cdrom_ms_pages_changeable_cdrw;
            }

            valid = 1;

            ide_atapi_attach(id);
        }

        scsi_cdrom_log(dev->log, "ATAPI CD-ROM drive %i attached to IDE channel %i\n",
                       c, cdrom[c].ide_channel);
    }

    if (valid) {
        if (cdrom_is_pd(drv->type)) {
            dev->pd = scsi_pd_init(dev);
            if (drv->bus_type == CDROM_BUS_SCSI)
                scsi_devices[scsi_bus][scsi_id].lun_mask = drv->pd_one_lun ? 0x01 : 0x03;
        }
        scsi_cdrom_init(dev);
    }
}
