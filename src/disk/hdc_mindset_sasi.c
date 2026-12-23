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
#include <86box/indicator.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/m_mindset.h>
#include <86box/pc98_sasi.h>
#include <86box/plat_unused.h>
#include <86box/rom.h>
#include <86box/ui.h>

#define MIND_HDC_ROM_EVEN   "roms/hdd/mindset/Mindset-HardDisk-Cart-LO-U3-27C64-A900.bin"
#define MIND_HDC_ROM_ODD    "roms/hdd/mindset/Mindset-HardDisk-Cart-HI-U1-27C64-0375.bin"
#define MIND_HDC_ROM_ADDR   0x00080000
#define MIND_HDC_ROM_SIZE   0x4000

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

/* The drive types in the cartridge: 16 bytes each, with the cylinders in the
   first word and the heads after it. */
#define MIND_HDC_TYPE_TABLE 0x02d0
#define MIND_HDC_TYPES      4

typedef struct mindset_sasi_t {
    pc98_sasi_t core;
    rom_t       rom;
    int8_t      unit_hdd[PC98_SASI_MAX_UNITS];    /* index into hdd[], -1 = none */
    uint32_t    unit_blocks[PC98_SASI_MAX_UNITS];
    uint8_t     type;
    uint8_t     id_mode;
    uint8_t     irq_enable;
    uint8_t     irq;
} mindset_sasi_t;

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
            ret = (MIND_HDC_SW_OPEN & ~(dev->type << 4)) | (dev->irq ? MIND_HDC_SW_IRQ : 0x00);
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

static void
mind_hdc_attach(mindset_sasi_t *dev)
{
    for (uint8_t i = 0; i < HDD_NUM; i++) {
        const unsigned unit = hdd[i].sasi_channel;

        if ((hdd[i].bus_type != HDD_BUS_SASI) || (unit >= PC98_SASI_MAX_UNITS) || (dev->unit_hdd[unit] >= 0))
            continue;

        if (hdd_image_load(i) <= 0)
            continue;

        if (hdd_image_get_sector_size(i) != MIND_HDC_BLOCK_SIZE) {
            char message[sizeof(hdd[i].fn) + 128];

            snprintf(message, sizeof(message),
                     "SASI disk %u could not be attached:\n%s\n\nThe Mindset needs an image with 512-byte sectors.",
                     unit, hdd[i].fn);
            ui_msgbox(MBX_ERROR, message);
            hdd_image_close(i);
            continue;
        }

        dev->unit_hdd[unit]    = (int8_t) i;
        dev->unit_blocks[unit] = hdd_image_get_last_sector(i) + 1;
    }
}

/* Set the jumpers for the attached drives, which share them: the type with the
   geometry of the first one, or else the largest that fits on all of them. */
static uint8_t
mind_hdc_drive_type(const mindset_sasi_t *dev)
{
    uint32_t blocks     = 0;
    uint32_t best_size  = 0;
    uint8_t  best       = 0;
    int      first      = -1;

    for (int unit = 0; unit < PC98_SASI_MAX_UNITS; unit++) {
        if (dev->unit_hdd[unit] < 0)
            continue;
        if (first < 0)
            first = dev->unit_hdd[unit];
        if ((blocks == 0) || (dev->unit_blocks[unit] < blocks))
            blocks = dev->unit_blocks[unit];
    }

    for (uint8_t type = 0; type < MIND_HDC_TYPES; type++) {
        const uint8_t *entry     = &dev->rom.rom[MIND_HDC_TYPE_TABLE + (type << 4)];
        const uint32_t cylinders = entry[0] | (entry[1] << 8);
        const uint32_t size      = cylinders * entry[2] * MIND_HDC_SPT;

        if (size > blocks)
            continue;
        if ((first >= 0) && (hdd[first].tracks == cylinders) && (hdd[first].hpc == entry[2]) &&
            (hdd[first].spt == MIND_HDC_SPT))
            return type;
        if (size > best_size) {
            best      = type;
            best_size = size;
        }
    }

    return best;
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

    if (rom_init_interleaved(&dev->rom, MIND_HDC_ROM_EVEN, MIND_HDC_ROM_ODD,
                             MIND_HDC_ROM_ADDR, MIND_HDC_ROM_SIZE, MIND_HDC_ROM_SIZE - 1,
                             0, MEM_MAPPING_EXTERNAL)) {
        free(dev);
        return NULL;
    }
    mem_set_mem_state_both(MIND_HDC_ROM_ADDR, MIND_HDC_ROM_SIZE, MEM_READ_EXTANY | MEM_WRITE_EXTANY);

    pc98_sasi_init(&dev->core, &ops);
    pc98_sasi_set_format(&dev->core, MIND_HDC_BLOCK_SIZE, MIND_HDC_SPT);
    /* The cartridge sends INITIALIZE DRIVE with eight copies of a bus status
       byte, so the controller it talks to cannot be using them. */
    dev->core.fixed_geometry = 1;

    memset(dev->unit_hdd, -1, sizeof(dev->unit_hdd));
    mind_hdc_attach(dev);
    dev->type = mind_hdc_drive_type(dev);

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

    free(dev->rom.rom);
    free(dev);
}

int
mindset_sasi_available(void)
{
    return rom_present(MIND_HDC_ROM_EVEN) && rom_present(MIND_HDC_ROM_ODD);
}

const device_t mindset_sasi_device = {
    .name          = "Mindset Hard Disk Module",
    .internal_name = "mindset_sasi",
    .flags         = 0,
    .local         = 0,
    .init          = mind_hdc_init,
    .close         = mind_hdc_close,
    .reset         = mind_hdc_reset,
    .available     = mindset_sasi_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
