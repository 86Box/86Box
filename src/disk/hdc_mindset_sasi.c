/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mindset hard disk module and hard disk BIOS cartridge.
 *
 *          The module (schematic 100597-001) is a bare SASI host adapter for
 *          an external Xebec S1410 class controller, with one 17 x 512 track
 *          format and up to two drives. Its BIOS comes on a 16 KB ROM
 *          cartridge, which the system BIOS starts from slot 1 at 80000h.
 *          The cartridge is loaded by the cartridge slots; this module only
 *          selects the drive type index on the jumper port.
 *
 *          A4 and A5 pick one of four registers in the module's window:
 *
 *                  read                          write
 *            00h   module ID, in ID mode         bit 2: interrupt enable
 *            10h   bus lines, active low         bus reset
 *            20h   interrupt and jumpers         target ID, pulses SEL
 *            30h   data                          data
 *
 *          The data register handshakes REQ/ACK by itself, and the BIOS moves
 *          the sectors through it with unsynchronized 80186 DMA.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/hdd.h>
#include <86box/io.h>
#include <86box/ui.h>
#include <86box/plat.h>
#include <86box/indicator.h>
#include <86box/m_mindset.h>
#include <86box/pc98_sasi.h>
#include <86box/plat_unused.h>

/* The second module socket: the stereo sound module sits in the first. */
#define MIND_HDC_PORT       0x80c0
#define MIND_HDC_PORT_SIZE  0x0040

#define MIND_HDC_BLOCK_SIZE 512
#define MIND_HDC_SPT        17

/* Only D4 is driven low in ID mode, so the BIOS sees ID 6Fh. */
#define MIND_HDC_ID         0xef

/* 10h: the bus lines as they are, low when asserted. D1 and D0 are open, and
   so is ATN, which nothing on the bus drives. */
#define MIND_HDC_ST_REQ     0x80
#define MIND_HDC_ST_BSY     0x40
#define MIND_HDC_ST_MSG     0x20
#define MIND_HDC_ST_CD      0x10
#define MIND_HDC_ST_IO      0x08

/* 20h: jumper S0 on D6 is open on the module the BIOS takes, and S1 and S2 on
   D5 and D4 select one of its four drive types, a closed jumper reading 0. */
#define MIND_HDC_SW_IRQ     0x80
#define MIND_HDC_SW_OPEN    0x7f

/* Drive type configuration values. Auto (0) matches the geometry entered
   in the hard disk configuration against the fixed list of cartridge drive
   types. The other entries force the type index returned on the jumper port;
   the cartridge ROM version is not known at load time, so the labels only
   distinguish the entries by geometry, Alt (same geometry, different retry
   byte) and the ROM file pair whose table entry the geometry comes from. The
   selected entry has to match the table in the cartridge that is loaded. */
enum {
    MIND_HDC_CFG_AUTO = 0,
    MIND_HDC_CFG_TYPE0,        /* 306/4/17 (used by both ROM tables) */
    MIND_HDC_CFG_TYPE1,        /* 306/4/17 (different retry times) */
    MIND_HDC_CFG_TYPE2_X127,   /* 306/8/17 (HI/LO.bin table) */
    MIND_HDC_CFG_TYPE3_X127,   /* 306/12/17 (HI/LO.bin table) */
    MIND_HDC_CFG_TYPE2_V102,   /* 612/4/17 (0375/A900.bin table) */
    MIND_HDC_CFG_TYPE3_V102,   /* 841/8/17 (0375/A900.bin table) */
};

typedef struct mindset_sasi_t {
    pc98_sasi_t core;
    int8_t      unit_hdd[PC98_SASI_MAX_UNITS];    /* index into hdd[], -1 = none */
    uint32_t    unit_blocks[PC98_SASI_MAX_UNITS];
    uint8_t     id_mode;
    uint8_t     irq;
    uint8_t     irq_enable;
    int         drive_type;                       /* -1 = auto, 0..3 = forced type */
    int         drive_cfg;                        /* selected MIND_HDC_CFG_* value */
} mindset_sasi_t;

typedef struct mind_hdc_geom_t {
    uint16_t cylinders;
    uint8_t  heads;
    uint8_t  spt;
} mind_hdc_geom_t;

typedef struct mind_hdc_type_t {
    int             cfg;
    uint8_t         type;
    mind_hdc_geom_t geom;
} mind_hdc_type_t;

/* Fixed list of drive types provided by the Hard Disk cartridge ROMs. The
   type 0 entry precedes the type 1 Alt entry so Auto picks type 0 for the
   shared 306/4/17 geometry. */
static const mind_hdc_type_t mind_hdc_types[] = {
    // clang-format off
    { MIND_HDC_CFG_TYPE0,      0, { 306,  4, 17 } },
    { MIND_HDC_CFG_TYPE1,      1, { 306,  4, 17 } },
    { MIND_HDC_CFG_TYPE2_X127, 2, { 306,  8, 17 } },
    { MIND_HDC_CFG_TYPE3_X127, 3, { 306, 12, 17 } },
    { MIND_HDC_CFG_TYPE2_V102, 2, { 612,  4, 17 } },
    { MIND_HDC_CFG_TYPE3_V102, 3, { 841,  8, 17 } },
    // clang-format on
};

static const mind_hdc_type_t *
mind_hdc_find_cfg(int cfg)
{
    for (size_t i = 0; i < (sizeof(mind_hdc_types) / sizeof(mind_hdc_types[0])); i++) {
        if (mind_hdc_types[i].cfg == cfg)
            return &mind_hdc_types[i];
    }

    return NULL;
}

static int
mind_hdc_config_type(int cfg)
{
    switch (cfg) {
        case MIND_HDC_CFG_TYPE0:
            return 0;
        case MIND_HDC_CFG_TYPE1:
            return 1;
        case MIND_HDC_CFG_TYPE2_V102:
        case MIND_HDC_CFG_TYPE2_X127:
            return 2;
        case MIND_HDC_CFG_TYPE3_V102:
        case MIND_HDC_CFG_TYPE3_X127:
            return 3;
        default:
            return -1;
    }
}

/* The system controller's output port switches every socket's window at once. */
static mindset_sasi_t *mind_hdc;

static int
mind_hdc_read_blocks(void *priv, unsigned unit, uint32_t lba, uint32_t count, uint8_t *buf)
{
    const mindset_sasi_t *dev = (mindset_sasi_t *) priv;

    if (dev->unit_hdd[unit] < 0)
        return 0;

    indicator_set(IND_HDD, HDD_BUS_SASI, IND_READ, 1);

    return hdd_image_read((uint8_t) dev->unit_hdd[unit], lba, count, buf) >= 0;
}

static int
mind_hdc_write_blocks(void *priv, unsigned unit, uint32_t lba, uint32_t count, const uint8_t *buf)
{
    const mindset_sasi_t *dev = (mindset_sasi_t *) priv;

    if (dev->unit_hdd[unit] < 0)
        return 0;

    indicator_set(IND_HDD, HDD_BUS_SASI, IND_WRITE, 1);

    return hdd_image_write((uint8_t) dev->unit_hdd[unit], lba, count, (uint8_t *) buf) >= 0;
}

static uint32_t
mind_hdc_capacity(void *priv, unsigned unit)
{
    return ((mindset_sasi_t *) priv)->unit_blocks[unit];
}

static int
mind_hdc_is_read_only(void *priv, unsigned unit)
{
    const int id = ((mindset_sasi_t *) priv)->unit_hdd[unit];

    return (id >= 0) && (hdd_image_is_read_only((uint8_t) id) || hdd[id].wp);
}

static void
mind_hdc_set_irq(mindset_sasi_t *dev, int level)
{
    dev->irq = !!level;
    mindset_module_irq(dev->irq);
}

/* Every REQ clocks the interrupt flip-flop, which comes on for a status or
   message byte; with the interrupt disabled it is held off. */
static void
mind_hdc_update_irq(mindset_sasi_t *dev)
{
    if (!dev->irq_enable)
        mind_hdc_set_irq(dev, 0);
    else if (dev->core.lines.req)
        mind_hdc_set_irq(dev, dev->core.lines.cd && dev->core.lines.io);
}

static uint8_t
mind_hdc_read(uint16_t port, void *priv)
{
    mindset_sasi_t          *dev   = (mindset_sasi_t *) priv;
    const pc98_sasi_lines_t *lines = &dev->core.lines;
    uint8_t                  ret   = 0xff;

    switch (port & 0x30) {
        case 0x00:
            if (dev->id_mode)
                ret = MIND_HDC_ID;
            break;

        case 0x10:
            if (lines->req)
                ret &= ~MIND_HDC_ST_REQ;
            if (lines->bsy)
                ret &= ~MIND_HDC_ST_BSY;
            if (lines->msg)
                ret &= ~MIND_HDC_ST_MSG;
            if (lines->cd)
                ret &= ~MIND_HDC_ST_CD;
            if (lines->io)
                ret &= ~MIND_HDC_ST_IO;
            break;

        case 0x20:
            {
                const uint8_t type = (dev->drive_type >= 0) ? (uint8_t) dev->drive_type : 0;

                ret = (MIND_HDC_SW_OPEN & ~(type << 4)) |
                      (dev->irq ? MIND_HDC_SW_IRQ : 0x00);
            }
            break;

        default:
            ret = pc98_sasi_data_in(&dev->core);
            mind_hdc_update_irq(dev);
            break;
    }

    return ret;
}

static void
mind_hdc_write(uint16_t port, uint8_t val, void *priv)
{
    mindset_sasi_t *dev = (mindset_sasi_t *) priv;

    switch (port & 0x30) {
        case 0x00:
            dev->irq_enable = !!(val & 0x04);
            if (!dev->irq_enable)
                mind_hdc_set_irq(dev, 0);
            break;

        case 0x10:
            pc98_sasi_ctrl_out(&dev->core, PC98_SASI_CTL_RST);
            pc98_sasi_ctrl_out(&dev->core, 0x00);
            dev->irq_enable = 0;
            mind_hdc_set_irq(dev, 0);
            break;

        case 0x20:
            /* The target ID goes out with a SEL pulse that ends by itself. */
            if (dev->core.phase == PC98_SASI_BUSFREE) {
                pc98_sasi_data_out(&dev->core, val);
                pc98_sasi_ctrl_out(&dev->core, PC98_SASI_CTL_SEL);
                pc98_sasi_ctrl_out(&dev->core, 0x00);
                mind_hdc_update_irq(dev);
            }
            break;

        default:
            /* Without a REQ to answer, nothing on the bus takes the byte. */
            if (dev->core.phase != PC98_SASI_BUSFREE) {
                pc98_sasi_data_out(&dev->core, val);
                mind_hdc_update_irq(dev);
            }
            break;
    }
}

void
mindset_sasi_window_id_mode(int on)
{
    if (mind_hdc != NULL)
        mind_hdc->id_mode = !!on;
}

/* The drive geometry may be larger than the cartridge geometry (for example
   647/4/17 with a 612/4/17 type); the cartridge geometry must fit inside it. */
static int
mind_hdc_geom_matches(const mind_hdc_geom_t *geom, uint32_t tracks, uint32_t heads, uint32_t spt)
{
    return (tracks >= geom->cylinders) && (heads == geom->heads) && (spt == geom->spt);
}

static const mind_hdc_type_t *
mind_hdc_type_for_geom(uint32_t tracks, uint32_t heads, uint32_t spt)
{
    const mind_hdc_type_t *best = NULL;

    for (size_t candidate = 0; candidate < (sizeof(mind_hdc_types) / sizeof(mind_hdc_types[0])); candidate++) {
        const mind_hdc_type_t *entry = &mind_hdc_types[candidate];

        if (!mind_hdc_geom_matches(&entry->geom, tracks, heads, spt))
            continue;
        if ((best != NULL) && (entry->geom.cylinders <= best->geom.cylinders))
            continue;

        best = entry;
    }

    return best;
}

static void
mind_hdc_attach(mindset_sasi_t *dev)
{
    const int       forced = (dev->drive_cfg != MIND_HDC_CFG_AUTO);
    int             selected_type = dev->drive_type;
    int             selected_geom_ok = 0;
    int             ref_index = -1;
    mind_hdc_geom_t ref_geom = { 0 };
    mind_hdc_geom_t selected_geom = { 0 };

    /* All drives share the module jumpers, so their matched cartridge geometry
    must be the same even when the physical drives differ in size. */
    for (uint8_t i = 0; i < HDD_NUM; i++) {
        const unsigned unit = hdd[i].sasi_channel;

        if ((hdd[i].bus_type != HDD_BUS_SASI) || (unit >= PC98_SASI_MAX_UNITS))
            continue;

        const mind_hdc_type_t *entry = forced ? mind_hdc_find_cfg(dev->drive_cfg)
                                              : mind_hdc_type_for_geom(hdd[i].tracks, hdd[i].hpc, hdd[i].spt);
        if ((entry == NULL) ||
            !mind_hdc_geom_matches(&entry->geom, hdd[i].tracks, hdd[i].hpc, hdd[i].spt))
            continue;

        if (ref_index < 0) {
            ref_geom  = entry->geom;
            ref_index = i;
            continue;
        }

        if ((entry->geom.cylinders == ref_geom.cylinders) &&
            (entry->geom.heads == ref_geom.heads) &&
            (entry->geom.spt == ref_geom.spt))
            continue;

        char message[sizeof(hdd[i].fn) + sizeof(hdd[ref_index].fn) + 512];

        snprintf(message, sizeof(message),
                 plat_get_string(STRING_MINDSET_HDC_GEOM_MISMATCH),
                 unit, hdd[i].fn, entry->geom.cylinders, entry->geom.heads, entry->geom.spt,
                 hdd[ref_index].fn, ref_geom.cylinders, ref_geom.heads, ref_geom.spt);
        ui_msgbox(MBX_ERROR, message);

        for (uint8_t j = 0; j < HDD_NUM; j++) {
            const unsigned skip_unit = hdd[j].sasi_channel;

            if ((hdd[j].bus_type == HDD_BUS_SASI) && (skip_unit < PC98_SASI_MAX_UNITS))
                hdd_image_close(j);
        }

        if (dev->drive_type < 0)
            dev->drive_type = 0;
        return;
    }

    if (forced) {
        const mind_hdc_type_t *entry = mind_hdc_find_cfg(dev->drive_cfg);

        if (entry != NULL) {
            selected_type    = entry->type;
            selected_geom    = entry->geom;
            selected_geom_ok = 1;
        }
    }

    for (uint8_t i = 0; i < HDD_NUM; i++) {
        const unsigned unit = hdd[i].sasi_channel;

        if ((hdd[i].bus_type != HDD_BUS_SASI) || (unit >= PC98_SASI_MAX_UNITS) || (dev->unit_hdd[unit] >= 0))
            continue;

        /* Use the geometry entered in the hard disk configuration; the image
           loader may replace it with geometry from the image metadata. */
        const uint32_t tracks = hdd[i].tracks;
        const uint32_t heads  = hdd[i].hpc;
        const uint32_t spt    = hdd[i].spt;

        mind_hdc_geom_t geom     = { 0 };
        int             type     = -1;
        int             table_ok = 0;
        int             matched  = 0;

        if (selected_type >= 0) {
            type     = selected_type;
            geom     = selected_geom;
            table_ok = selected_geom_ok;
            matched  = selected_geom_ok && mind_hdc_geom_matches(&selected_geom, tracks, heads, spt);
        } else {
            const mind_hdc_type_t *entry = mind_hdc_type_for_geom(tracks, heads, spt);

            if (entry != NULL) {
                type             = entry->type;
                geom             = entry->geom;
                selected_type    = entry->type;
                selected_geom    = entry->geom;
                selected_geom_ok = 1;
                table_ok         = 1;
                matched          = 1;
            }
        }

        if (!matched) {
            char message[sizeof(hdd[i].fn) + 512];

            if (forced && table_ok)
                snprintf(message, sizeof(message),
                         plat_get_string(STRING_MINDSET_HDC_GEOM_SETTING),
                         unit, hdd[i].fn, tracks, heads, spt,
                         geom.cylinders, geom.heads, geom.spt);
            else if (forced)
                snprintf(message, sizeof(message),
                         plat_get_string(STRING_MINDSET_HDC_TYPE_INVALID),
                         unit, hdd[i].fn);
            else if (type >= 0)
                snprintf(message, sizeof(message),
                         plat_get_string(STRING_MINDSET_HDC_GEOM_TYPE),
                         unit, hdd[i].fn, tracks, heads, spt, type,
                         geom.cylinders, geom.heads, geom.spt);
            else
                snprintf(message, sizeof(message),
                         plat_get_string(STRING_MINDSET_HDC_GEOM_UNSUP),
                         unit, hdd[i].fn, tracks, heads, spt);
            ui_msgbox(MBX_ERROR, message);
            hdd_image_close(i);
            continue;
        }

        if (hdd_image_load(i) <= 0)
            continue;

        if (hdd_image_get_sector_size(i) != MIND_HDC_BLOCK_SIZE) {
            char message[sizeof(hdd[i].fn) + 512];

            snprintf(message, sizeof(message),
                     plat_get_string(STRING_MINDSET_HDC_SECTOR_SIZE),
                     unit, hdd[i].fn);
            ui_msgbox(MBX_ERROR, message);
            hdd_image_close(i);
            continue;
        }

        dev->unit_hdd[unit]    = (int8_t) i;
        dev->unit_blocks[unit] = hdd_image_get_last_sector(i) + 1;
    }

    if (dev->drive_type < 0)
        dev->drive_type = (selected_type >= 0) ? selected_type : 0;
}

static void
mind_hdc_reset(void *priv)
{
    mindset_sasi_t *dev = (mindset_sasi_t *) priv;

    pc98_sasi_reset(&dev->core);
    dev->irq_enable = 0;
    mind_hdc_set_irq(dev, 0);
}

static void *
mind_hdc_init(UNUSED(const device_t *info))
{
    mindset_sasi_t *dev = (mindset_sasi_t *) calloc(1, sizeof(mindset_sasi_t));
    pc98_sasi_ops_t ops = {
        .read_blocks  = mind_hdc_read_blocks,
        .write_blocks = mind_hdc_write_blocks,
        .capacity     = mind_hdc_capacity,
        .is_read_only = mind_hdc_is_read_only,
        .priv         = dev
    };

    if (dev == NULL)
        return NULL;

    dev->drive_type = -1;
    dev->drive_cfg  = device_get_config_int("drive_type");

    const int type = mind_hdc_config_type(dev->drive_cfg);
    if (type >= 0)
        dev->drive_type = type;

    pc98_sasi_init(&dev->core, &ops);
    pc98_sasi_set_format(&dev->core, MIND_HDC_BLOCK_SIZE, MIND_HDC_SPT);
    /* The cartridge sends INITIALIZE DRIVE with eight copies of a bus status
       byte, so the controller it talks to cannot be using them. */
    dev->core.fixed_geometry = 1;

    memset(dev->unit_hdd, -1, sizeof(dev->unit_hdd));
    mind_hdc_attach(dev);

    io_sethandler(MIND_HDC_PORT, MIND_HDC_PORT_SIZE,
                  mind_hdc_read, NULL, NULL,
                  mind_hdc_write, NULL, NULL, dev);

    mind_hdc = dev;

    return dev;
}

static void
mind_hdc_close(void *priv)
{
    mindset_sasi_t *dev = (mindset_sasi_t *) priv;

    mind_hdc = NULL;

    for (int unit = 0; unit < PC98_SASI_MAX_UNITS; unit++) {
        if (dev->unit_hdd[unit] >= 0)
            hdd_image_close((uint8_t) dev->unit_hdd[unit]);
    }

    free(dev);
}

static const device_config_t mindset_sasi_config[] = {
    // clang-format off
    {
        .name           = "drive_type",
        .description    = "Drive type",
        .type           = CONFIG_SELECTION,
        .default_int    = MIND_HDC_CFG_AUTO,
        .selection      = {
            { .description = "Auto",                     .value = MIND_HDC_CFG_AUTO       },
            { .description = "306/4/17",                 .value = MIND_HDC_CFG_TYPE0      },
            { .description = "306/4/17 (Alt)",           .value = MIND_HDC_CFG_TYPE1      },
            { .description = "306/8/17 (HI/LO.bin)",     .value = MIND_HDC_CFG_TYPE2_X127 },
            { .description = "306/12/17 (HI/LO.bin)",    .value = MIND_HDC_CFG_TYPE3_X127 },
            { .description = "612/4/17 (0375/A900.bin)", .value = MIND_HDC_CFG_TYPE2_V102 },
            { .description = "841/8/17 (0375/A900.bin)", .value = MIND_HDC_CFG_TYPE3_V102 },
            { .description = ""                                                           }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t mindset_sasi_device = {
    .name          = "Mindset Hard Disk Module",
    .internal_name = "mindset_sasi",
    .flags         = 0,
    .local         = 0,
    .init          = mind_hdc_init,
    .close         = mind_hdc_close,
    .reset         = mind_hdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = mindset_sasi_config
};
