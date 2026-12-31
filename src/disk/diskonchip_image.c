/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Image files of DiskOnChips: makes new ones, and finds out what
 *          an existing one is of.
 *
 *          M-Systems' driver only takes a chip that has its structures. A
 *          new one gets these and the driver, as M-Systems' DFORMAT writes
 *          them to an erased chip, but no partition and no file system. It
 *          is an empty hard disk then, for FDISK and FORMAT.
 *
 *            firmware       the loader and the driver, 48 KB
 *            media header   and the table of bad units; two copies
 *            data units     erased
 *
 *          The structures are described in Linux's include/mtd/nftl-user.h,
 *          where the format is called NFTL. The later DiskOnChip 2000 has
 *          another one, INFTL, for which there is inftl-user.h:
 *
 *            boot code      1 KB, in two copies
 *            media header   two copies in one unit
 *            firmware       64 KB
 *            quick mount    left to the driver
 *            data units     erased, but for one sector
 *            bad blocks     a table at the end of each floor
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/plat.h>
#include <86box/random.h>
#include <86box/rom.h>
#include <86box/flash_nand.h>
#include <86box/diskonchip.h>
#include <86box/diskonchip_image.h>

#define SECTOR DOC_PAGE_DATA

/* The spare area: the code, the state of the sector twice, and eight bytes
   whose meaning depends on the place of the sector in its unit. */
#define OOB_STATE   6
#define OOB_EXTRA   8

#define SECTOR_USED 0x55

/* The firmware's file. Its first 1 KB is the boot code of the Millennium, in
   two copies: it reads that from its flash. The loader follows, and then
   modules with the layout of option ROMs. */
#define FW_LOADER      0x400
#define FW_DRIVER      0x2000
#define FW_LOADER_HALF 256 /* The boot ROM reads half pages of the loader. */
#define FW_DRIVER_PAGE 32
#define FW_AREA        0xc000  /* Set aside for all of it on the chip. */
#define FW_AREA_V5     0x10000 /* The same for TrueFFS 5, but for the Millennium. */
#define FW_MAX_SIZE    0x40000

/* The file of TrueFFS 5 has one firmware for each kind of DiskOnChip. After
   the name are the size of the file, the number of firmwares, and for each the
   kind, the start, the end, and the places of the loader and the driver. */
#define FW_FILE_NAME      "OSAK5140"
#define FW_FILE_NUM       12
#define FW_FILE_ENTRIES   16
#define FW_FILE_MAX       16 /* entries; there are 4 */
#define FW_ENTRY_KIND     0
#define FW_ENTRY_START    4
#define FW_ENTRY_END      8
#define FW_ENTRY_LOADER   12
#define FW_ENTRY_DRIVER   16
#define FW_ENTRY_SIZE     20
#define FW_KIND_NFTL      1 /* the DiskOnChip 2000 and the Millennium */
#define FW_KIND_LATE      3 /* the later DiskOnChip 2000 */

/* The fields that DFORMAT fills in at the start of the loader. The loader
   reads the size, and stops there. Next is a number that is another one each
   time: the loader does nothing if it finds a driver with the same in memory,
   so two chips in a PC need different ones. Then there is 8 and 12/1024 for
   each unit, which could be KB of memory for the driver. The last keeps the
   sum that the boot ROM checks.
   The loader of version 4.2 also has the place where it starts to look for
   the driver, as the file has it. Older ones have a text there.
   In TrueFFS 5 the size stays as it is, the number is odd and has only one
   byte, and the memory is in the driver instead, which has a sum of 0. */
#define FW_FIELD_SIZE        4 /* of the firmware's area, in sectors */
#define FW_FIELD_ID          5
#define FW_FIELD_UNITS       8
#define FW_FIELD_CHECK       9
#define FW_FIELD_VERSION     10 /* and the second part of it in the next */
#define FW_FIELD_DRIVER      43
#define FW_FIELD_V5_7        7
#define FW_FIELD_V5_8        8
#define FW_DRIVER_V5_MEMORY  0x0b
#define FW_DRIVER_V5_CHECK   0x0f
#define FW_CHECKSUM          0x55

/* INFTL. The first unit is that of the boot code, the second has the header. */
#define INFTL_HEADER        1
#define INFTL_FIRMWARE      2
#define INFTL_HEADER_COPY   8 /* The pages in a unit with more than data. */
#define INFTL_ERASE_MARK    2
#define INFTL_UNIT_COPY     4
#define INFTL_PERCENT       98
#define INFTL_BINARY        0x20000000
#define INFTL_BDTL          0x40000000
#define INFTL_LAST          0x80000000
#define INFTL_BLOCK_GOOD    0xff
#define INFTL_BLOCK_IN_USE  0x01 /* not for data */
#define INFTL_MAX_UNITS     0x8000

/* The versions, as in the loader. */
#define FW_V5                DOC_VERSION(5, 0)

#define MAX_UNITS(unit_size) ((unit_size) - SECTOR)
#define MANY_UNITS           0x3000
#define LARGE_UNIT           64 /* sectors */

/* A unit for data has its number in the first sector's spare area, all have
   the number of erasures and a mark in the second's. */
static const uint8_t erase_mark[8]    = { 0x01, 0x00, 0x00, 0x00, 0x69, 0x3c, 0x69, 0x3c };
static const uint8_t firmware_mark[4] = { 0x84, 0xa8, 0xac, 0xa0 };
static const uint8_t table_mark[8]    = { 'M', 'S', 'Y', 'S', '_', 'B', 'B', 'T' };

typedef struct doc_firmware_t {
    uint8_t *data;
    uint32_t kind;   /* as in the file */
    uint32_t driver;
    uint32_t end;
    uint16_t version;
} doc_firmware_t;

typedef struct doc_layout_t {
    uint32_t unit_pages;
    uint32_t units;      /* In the whole chip. */
    uint32_t first;      /* The first after the firmware. */
    uint32_t data_units; /* What the disk has. */
    uint32_t quick;      /* The first for a quick mount, with INFTL. */
} doc_layout_t;

static void
put16(uint8_t *buf, uint16_t val)
{
    buf[0] = val & 0xff;
    buf[1] = val >> 8;
}

static void
put32(uint8_t *buf, uint32_t val)
{
    put16(buf, val & 0xffff);
    put16(buf + 2, val >> 16);
}

static uint32_t
get32(const uint8_t *buf)
{
    return buf[0] | (buf[1] << 8) | (buf[2] << 16) | ((uint32_t) buf[3] << 24);
}

/* Programs a page with its code, as used. */
static int
put_page(nand_t *nand, uint32_t num, const uint8_t *data, int len, const uint8_t *extra)
{
    uint8_t page[DOC_PAGE_SIZE];

    memset(page, 0xff, sizeof(page));
    memcpy(page, data, len);
    doc_calc_ecc(page, &page[SECTOR]);
    page[SECTOR + OOB_STATE]     = SECTOR_USED;
    page[SECTOR + OOB_STATE + 1] = SECTOR_USED;
    if (extra != NULL)
        memcpy(&page[SECTOR + OOB_EXTRA], extra, 8);

    return nand_store_page(nand, num, page);
}

/* Adds to the spare area of a page that has data, or none. */
static int
put_extra(nand_t *nand, uint32_t num, const uint8_t *extra)
{
    uint8_t page[DOC_PAGE_SIZE];

    if (!nand_load_page(nand, num, page))
        return 0;
    memcpy(&page[SECTOR + OOB_EXTRA], extra, 8);

    return nand_store_page(nand, num, page);
}

/* The driver of version 5.1 loses what it writes to a disk without any unit. So
   a new one has its first unit, with a blank sector. The number of the unit is
   there twice, and between them that of the unit it is replaced by, here none. */
static int
put_first_unit(nand_t *nand, uint32_t start)
{
    static const uint8_t extra[8] = { 0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff };
    static const uint8_t blank[SECTOR];

    return put_page(nand, start, blank, SECTOR, extra);
}

/* With INFTL, the number is in two pages, in different orders. It comes with that
   of the unit it replaces, two counters, and the parity of all four. That and the
   last byte are as DFORMAT writes them. */
static int
put_first_inftl_unit(nand_t *nand, uint32_t start)
{
    static const uint8_t extra[8] = { 0x00, 0x00, 0xff, 0xff, 0x01, 0x01, 0x03, 0xaa };
    static const uint8_t copy[8]  = { 0x03, 0x01, 0xff, 0xff, 0x00, 0x00, 0x01, 0x00 };
    static const uint8_t blank[SECTOR];

    return put_page(nand, start, blank, SECTOR, extra) && put_extra(nand, start + INFTL_UNIT_COPY, copy);
}

/* Finds the parts of the firmware that is in a file. */
static int
find_firmware(doc_firmware_t *fw, uint8_t *file, uint32_t size, int asic)
{
    uint32_t kind = (asic == DOC_ASIC_2000_LATE) ? FW_KIND_LATE : FW_KIND_NFTL;

    fw->kind   = FW_KIND_NFTL;
    fw->driver = FW_DRIVER;
    if ((size >= (FW_FILE_ENTRIES + (FW_FILE_MAX * FW_ENTRY_SIZE))) && !memcmp(file, FW_FILE_NAME, 8)) {
        const uint8_t *entry = &file[FW_FILE_ENTRIES];
        uint32_t       num   = get32(&file[FW_FILE_NUM]);
        uint32_t       start;
        uint32_t       end;
        uint32_t       loader;
        uint32_t       driver;

        while ((num > 0) && (num <= FW_FILE_MAX) && (get32(&entry[FW_ENTRY_KIND]) != kind)) {
            entry += FW_ENTRY_SIZE;
            num--;
        }
        if ((num == 0) || (num > FW_FILE_MAX))
            return 0;
        start  = get32(&entry[FW_ENTRY_START]);
        end    = get32(&entry[FW_ENTRY_END]);
        loader = get32(&entry[FW_ENTRY_LOADER]);
        driver = get32(&entry[FW_ENTRY_DRIVER]);
        if ((end > size) || (start >= end) || (loader < start) || ((loader - start) != FW_LOADER) || (driver <= loader) || (driver >= end))
            return 0;
        /* They are copied by the sector, and the first kind is as in a file without parts. */
        if (((driver - loader) % SECTOR) || ((kind == FW_KIND_NFTL) && ((driver - start) != FW_DRIVER)))
            return 0;
        fw->kind   = kind;
        fw->driver = driver - start;
        file += start;
        size = end - start;
    }
    if (size < fw->driver)
        return 0;

    /* The boot code begins with the mark of an option ROM, and the loader has it
       after a jump. */
    if ((file[0] != 0x55) || (file[1] != 0xaa) || (file[FW_LOADER + 2] != 0x55) || (file[FW_LOADER + 3] != 0xaa))
        return 0;
    fw->data    = file;
    fw->version = (file[FW_LOADER + FW_FIELD_VERSION] << 8) | file[FW_LOADER + FW_FIELD_VERSION + 1];

    /* All modules, up to an empty one that fills the rest of the file: that
       has a RETF where the others have a jump. */
    fw->end = fw->driver;
    while (((fw->end + 4) <= size) && (file[fw->end] == 0x55) && (file[fw->end + 1] == 0xaa) && (file[fw->end + 2] != 0) &&
           (file[fw->end + 3] != 0xcb))
        fw->end += file[fw->end + 2] * 512;

    return (fw->end > fw->driver) && (fw->end <= size);
}

static int
is_v5(const doc_firmware_t *fw)
{
    return fw->version >= FW_V5;
}

/* The size of the area for the firmware, in sectors. */
static uint32_t
get_area(const doc_firmware_t *fw, int asic)
{
    return ((is_v5(fw) && (asic != DOC_ASIC_MILLENNIUM)) ? FW_AREA_V5 : FW_AREA) / SECTOR;
}

/* What DFORMAT fills in. */
static void
set_fields(const doc_firmware_t *fw, int asic, uint32_t area, uint32_t units, uint16_t id)
{
    uint8_t *loader = &fw->data[FW_LOADER];
    uint8_t *driver = &fw->data[fw->driver];
    uint8_t  sum    = 0;

    put16(&loader[FW_FIELD_ID], id);
    if (is_v5(fw)) {
        uint8_t memory = 1 + ((units * 6) / 1024);

        loader[FW_FIELD_V5_7] = 0x0c;
        loader[FW_FIELD_V5_8] = 0x06;
        driver[FW_DRIVER_V5_CHECK] += driver[FW_DRIVER_V5_MEMORY] - memory;
        driver[FW_DRIVER_V5_MEMORY] = memory;
    } else {
        loader[FW_FIELD_SIZE]  = area;
        loader[FW_FIELD_UNITS] = 8 + ((units * 12) / 1024);
        if ((asic != DOC_ASIC_MILLENNIUM) && (get32(&loader[FW_FIELD_DRIVER]) == FW_DRIVER))
            put32(&loader[FW_FIELD_DRIVER], FW_DRIVER_PAGE * SECTOR);
    }

    loader[FW_FIELD_CHECK] = 0;
    for (uint32_t i = FW_LOADER; i < fw->driver; i++)
        sum += fw->data[i];
    /* The erased pages up to the driver add 4 * 256 * FFh, or 0. */
    loader[FW_FIELD_CHECK] = FW_CHECKSUM - sum;
}

/* Marks the blocks of the area for the firmware, also where nothing else is.
   In TrueFFS 5 each has its number too, and the last one FFFFh, in hexadecimal. */
static int
put_marks(nand_t *nand, const doc_firmware_t *fw, uint32_t start, uint32_t area)
{
    uint32_t step = nand_get_part(nand)->block_pages;
    uint8_t  extra[8];
    int      ok = 1;

    for (uint32_t i = 0; i < area; i += step) {
        char num[5] = "\xff\xff\xff\xff";

        if (is_v5(fw))
            snprintf(num, sizeof(num), "%04X", ((i + step) < area) ? (unsigned int) ((i / step) & 0xffff) : 0xffff);
        memcpy(extra, firmware_mark, sizeof(firmware_mark));
        memcpy(&extra[sizeof(firmware_mark)], num, 4);
        ok = ok && put_extra(nand, start + i, extra);
    }

    return ok;
}

static int
put_firmware(nand_t *nand, int asic, const doc_firmware_t *fw, uint32_t area)
{
    uint32_t page = 0;
    int      ok   = 1;

    if (asic == DOC_ASIC_MILLENNIUM) {
        if (fw->end > (area * SECTOR))
            return 0;
        for (uint32_t i = 0; i < fw->end; i += SECTOR)
            ok = ok && put_page(nand, page++, &fw->data[i], SECTOR, NULL);
    } else {
        if ((fw->end - FW_DRIVER + (FW_DRIVER_PAGE * SECTOR)) > (area * SECTOR))
            return 0;
        for (uint32_t i = FW_LOADER; i < FW_DRIVER; i += FW_LOADER_HALF)
            ok = ok && put_page(nand, page++, &fw->data[i], FW_LOADER_HALF, NULL);
        page = FW_DRIVER_PAGE;
        for (uint32_t i = FW_DRIVER; i < fw->end; i += SECTOR)
            ok = ok && put_page(nand, page++, &fw->data[i], SECTOR, NULL);
    }

    return ok && put_marks(nand, fw, 0, area);
}

/* The sizes of the volume, for a chip without bad blocks. The unit is a block
   of the flash, or the smallest multiple with which the table of all units
   fits in one with the header. If that leaves 12288 or more of less than 32 KB,
   as with 192 MB, it is twice as much. The disk gets 98% of the units, less those
   of the firmware and the two headers, and in TrueFFS 5 one more. */
static void
get_layout(const nand_t *nand, const doc_firmware_t *fw, uint32_t area, doc_layout_t *layout)
{
    uint32_t unit = nand_get_part(nand)->block_pages;

    while ((nand_pages(nand) / unit) > MAX_UNITS(unit * SECTOR))
        unit *= 2;
    if (((nand_pages(nand) / unit) >= MANY_UNITS) && (unit < LARGE_UNIT))
        unit *= 2;
    layout->unit_pages = unit;
    layout->units      = nand_pages(nand) / unit;
    layout->first      = (area + unit - 1) / unit;
    layout->data_units = ((layout->units * 98) / 100) - layout->first - 2;
    if (is_v5(fw))
        layout->data_units--;
}

/* All of the other kinds. */
static int
put_nftl(nand_t *nand, int asic, const doc_firmware_t *fw, uint16_t id)
{
    uint32_t     area;
    doc_layout_t layout;
    uint8_t      buf[SECTOR];
    int          ok;

    area = get_area(fw, asic);
    get_layout(nand, fw, area, &layout);
    area = layout.first * layout.unit_pages; /* It takes whole units. */
    set_fields(fw, asic, area, layout.units, id);
    ok = put_firmware(nand, asic, fw, area);

    for (uint32_t i = 0; i < 2; i++) {
        uint32_t start = (layout.first + i) * layout.unit_pages;

        /* The rest has a field for the blocks in a unit, FFh for one and FEh for
           two, which DFORMAT leaves as it is even where there are two. */
        memset(buf, is_v5(fw) ? 0x00 : 0xff, sizeof(buf));
        memcpy(buf, "ANAND", 6);
        put16(&buf[6], layout.units - layout.first);
        put16(&buf[8], layout.first);
        put32(&buf[10], layout.data_units * layout.unit_pages * SECTOR);
        ok = ok && put_page(nand, start, buf, SECTOR, NULL);

        /* One byte for each unit. All are good. */
        memset(buf, 0xff, sizeof(buf));
        for (uint32_t j = 0; j < layout.units; j += SECTOR)
            ok = ok && put_page(nand, start + 1 + (j / SECTOR), buf, SECTOR, j ? NULL : erase_mark);
    }

    ok = ok && put_first_unit(nand, (layout.first + 2) * layout.unit_pages);

    /* All others have been erased once, also those that wait to be used. */
    for (uint32_t i = layout.first + 2; i < layout.units; i++)
        ok = ok && put_extra(nand, (i * layout.unit_pages) + 1, erase_mark);

    return ok;
}

/* The layout for INFTL, where the unit is as many blocks as give no more than
   32768 units. The header has their number, which is 98% without the units
   before the data and one for each floor. A quick mount takes a sector and three
   bytes for each unit. */
static void
get_inftl_layout(const nand_t *nand, uint32_t area, uint32_t floors, doc_layout_t *layout)
{
    uint32_t unit = nand_get_part(nand)->block_pages;
    uint32_t quick;

    while ((nand_pages(nand) / unit) > INFTL_MAX_UNITS)
        unit *= 2;
    layout->unit_pages = unit;
    layout->units      = nand_pages(nand) / unit;
    layout->quick      = INFTL_FIRMWARE + (area / unit);
    quick              = 1 + (((layout->units * 3) + SECTOR - 1) / SECTOR);
    layout->first      = layout->quick + ((quick + unit - 1) / unit);
    layout->data_units = ((layout->units * INFTL_PERCENT) / 100) - layout->first - floors;
}

static uint8_t *
put_partition(uint8_t *buf, uint32_t num, uint32_t first, uint32_t last, uint32_t flags, uint32_t spare, uint32_t start)
{
    put32(&buf[0], num);
    put32(&buf[4], first);
    put32(&buf[8], last);
    put32(&buf[12], flags);
    put32(&buf[16], spare);
    put32(&buf[20], start); /* that for a quick mount comes before the others */

    return &buf[28];
}

/* The end of each floor has a table with a byte for each of its blocks. All are
   good, but the first of all and those of the table are not for data. The units
   before that have been erased once, also those that wait to be used. */
static int
put_floors(nand_t *nand, uint32_t floors, const doc_layout_t *layout)
{
    uint32_t block  = nand_get_part(nand)->block_pages;
    uint32_t pages  = nand_pages(nand) / floors;
    uint32_t blocks = pages / block;
    uint32_t table  = blocks - ((blocks + (block * SECTOR) - 1) / (block * SECTOR));
    uint8_t  buf[SECTOR];
    int      ok = 1;

    for (uint32_t start = 0; start < nand_pages(nand); start += pages) {
        for (uint32_t i = 0; i < blocks; i += SECTOR) {
            for (uint32_t j = 0; j < SECTOR; j++)
                buf[j] = (((i + j) >= table) || ((start + i + j) == 0)) ? INFTL_BLOCK_IN_USE : INFTL_BLOCK_GOOD;
            ok = ok && put_page(nand, start + (table * block) + (i / SECTOR), buf, SECTOR, i ? NULL : table_mark);
        }
        for (uint32_t i = start / layout->unit_pages; i < ((start + (table * block)) / layout->unit_pages); i++) {
            if (i >= layout->first)
                ok = ok && put_extra(nand, (i * layout->unit_pages) + INFTL_ERASE_MARK, erase_mark);
        }
    }

    return ok;
}

/* The header, twice in one unit: after that of the boot code, and at the start of
   the other floors. Two partitions follow, one for the firmware and one for the
   disk, but only the first floor has their places. The last one still has the end. */
static int
put_inftl_header(nand_t *nand, const doc_layout_t *layout, uint32_t floor, uint32_t floors)
{
    uint32_t start = floor ? (floor * (nand_pages(nand) / floors)) : (INFTL_HEADER * layout->unit_pages);
    uint32_t last  = ((floor == 0) || (floor == (floors - 1))) ? (layout->units - 1) : 0;
    uint32_t shift = 0;
    uint8_t  buf[SECTOR];
    uint8_t *disk;
    int      ok;

    while (((uint32_t) nand_get_part(nand)->block_pages << shift) < layout->unit_pages)
        shift++;
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BNAND\0\xff\xff", 8);
    put32(&buf[8], 0xffffffff); /* boot image blocks */
    put32(&buf[12], 1);         /* binary partitions */
    put32(&buf[16], 1);         /* and others */
    put32(&buf[20], shift);     /* blocks in a unit */
    put32(&buf[24], 1);         /* flags */
    memcpy(&buf[28], &FW_FILE_NAME[4], 4);
    put32(&buf[32], INFTL_PERCENT);
    if (floor == 0) {
        disk = put_partition(&buf[36], layout->quick - INFTL_FIRMWARE, INFTL_FIRMWARE, layout->quick - 1, INFTL_BINARY, 0, INFTL_FIRMWARE);
        put_partition(disk, layout->data_units, layout->first, last, INFTL_BDTL | INFTL_LAST, 2, layout->quick);
    } else {
        disk = put_partition(&buf[36], layout->quick - INFTL_FIRMWARE, 0, 0, INFTL_BINARY, 0, 0);
        put_partition(disk, layout->data_units, 0, last, INFTL_BDTL | INFTL_LAST, 2, 0);
    }
    ok = put_page(nand, start, buf, SECTOR, NULL);
    ok = ok && put_page(nand, start + INFTL_HEADER_COPY, buf, SECTOR, NULL);

    return ok && put_extra(nand, start + INFTL_ERASE_MARK, erase_mark);
}

/* All of a later DiskOnChip 2000. */
static int
put_inftl(nand_t *nand, uint32_t floors, const doc_firmware_t *fw, uint16_t id)
{
    uint32_t     area = FW_AREA_V5 / SECTOR;
    doc_layout_t layout;
    uint32_t     start;
    int          ok = 1;

    if ((fw->end - FW_LOADER) > FW_AREA_V5)
        return 0;
    get_inftl_layout(nand, area, floors, &layout);
    set_fields(fw, DOC_ASIC_2000_LATE, area, layout.units, id);

    /* The boot code, each half twice, and the rest of the firmware. */
    for (uint32_t i = 0; i < (2 * (FW_LOADER / SECTOR)); i++)
        ok = ok && put_page(nand, i, &fw->data[(i / 2) * SECTOR], SECTOR, NULL);
    start = INFTL_FIRMWARE * layout.unit_pages;
    for (uint32_t i = FW_LOADER; i < fw->end; i += SECTOR)
        ok = ok && put_page(nand, start + ((i - FW_LOADER) / SECTOR), &fw->data[i], SECTOR, NULL);
    ok = ok && put_marks(nand, fw, start, area);

    for (uint32_t i = 0; i < floors; i++)
        ok = ok && put_inftl_header(nand, &layout, i, floors);

    ok = ok && put_first_inftl_unit(nand, layout.first * layout.unit_pages);

    return ok && put_floors(nand, floors, &layout);
}

#define DOC_FIRMWARE_ROW(name, id, size, file, version, cpu, phoenix) \
    { name, id, size, file, version, cpu, phoenix },
const doc_firmware_info_t doc_firmwares[] = {
    DOC_FIRMWARE_LIST(DOC_FIRMWARE_ROW)
    { .name = NULL }
};

const doc_firmware_info_t *
doc_get_firmware(const char *internal_name)
{
    for (int i = 0; doc_firmwares[i].name != NULL; i++) {
        if (!strcmp(doc_firmwares[i].internal_name, internal_name))
            return &doc_firmwares[i];
    }

    return NULL;
}

/* Before 5.1 there was nothing for the later controller. The others can have all
   versions that a new chip can get. */
int
doc_takes_version(const doc_model_t *model, uint16_t version)
{
    return version >= ((model->asic == DOC_ASIC_2000_LATE) ? DOC_VERSION_5_1 : DOC_VERSION_1_23);
}

typedef struct doc_source_t {
    const doc_model_t *model;
    const char        *firmware;
    int                result; /* What is wrong with the firmware, if anything. */
} doc_source_t;

static int
program(nand_t *nand, void *priv)
{
    doc_source_t  *source = (doc_source_t *) priv;
    doc_firmware_t fw;
    uint8_t       *file;
    FILE          *fp;
    size_t         size;
    uint16_t       id = 0;
    int            ok;

    file = (uint8_t *) malloc(FW_MAX_SIZE);
    if (file == NULL)
        return 0;
    fp = rom_fopen(source->firmware, "rb");
    if (fp == NULL) {
        source->result = DOC_IMAGE_ERR_NO_FIRMWARE;
        free(file);
        return 0;
    }
    size = fread(file, 1, FW_MAX_SIZE, fp);
    fclose(fp);

    if (!find_firmware(&fw, file, size, source->model->asic))
        source->result = DOC_IMAGE_ERR_BAD_FIRMWARE;
    else if (!doc_takes_version(source->model, fw.version))
        source->result = DOC_IMAGE_ERR_OLD_FIRMWARE;
    else if ((source->model->asic == DOC_ASIC_2000_LATE) != (fw.kind == FW_KIND_LATE))
        source->result = DOC_IMAGE_ERR_BAD_FIRMWARE;
    if (source->result != DOC_IMAGE_OK) {
        free(file);
        return 0;
    }

    while (id == 0)
        id = random_generate() | (random_generate() << 8);
    if (is_v5(&fw))
        id = (id & 0xff) | 0x01;

    if (source->model->asic == DOC_ASIC_2000_LATE)
        ok = put_inftl(nand, source->model->chips / doc_floor_chips(source->model), &fw, id);
    else
        ok = put_nftl(nand, source->model->asic, &fw, id);
    free(file);

    return ok;
}

int
doc_image_create(const doc_image_create_params_t *params)
{
    doc_source_t source;
    int          err;
    int          exists;

    if ((params == NULL) || (params->model == NULL) || (params->path == NULL) || (params->path[0] == '\0'))
        return DOC_IMAGE_ERR_INVALID_PARAM;

    source.model    = params->model;
    source.firmware = params->firmware;
    source.result   = DOC_IMAGE_OK;
    if (nand_make(source.model->part, source.model->chips, params->path, (source.firmware != NULL) ? program : NULL, &source))
        return DOC_IMAGE_OK;
    if (source.result != DOC_IMAGE_OK)
        return source.result;

    /* Windows has another error for a directory. */
    err    = errno;
    exists = (err == EEXIST) || plat_dir_check((char *) params->path);
    errno  = err;

    return exists ? DOC_IMAGE_ERR_EXISTS : DOC_IMAGE_ERR_IO;
}

/* From the first and the third page. */
static int
doc_pages_asic(const uint8_t *first, const uint8_t *third)
{
    /* Boot code from the flash is an option ROM, and only loaded with a good
       error correction code. On a Millennium the loader is next, on the later
       DiskOnChip 2000 there is more of the boot code. */
    if ((first[0] == 0x55) && (first[1] == 0xaa) && doc_page_is_good(first))
        return ((third[0] == 0xeb) && (third[2] == 0x55) && (third[3] == 0xaa)) ? DOC_ASIC_MILLENNIUM : DOC_ASIC_2000_LATE;

    /* The other's boot ROM loads half pages. M-Systems' loader begins with a
       jump over its fields, the first of which is the same mark. */
    if ((first[0] != 0xeb) || (first[2] != 0x55) || (first[3] != 0xaa))
        return -1;
    for (int i = DOC_PAGE_DATA / 2; i < DOC_PAGE_DATA; i++) {
        if (first[i] != 0xff)
            return -1;
    }

    return DOC_ASIC_2000;
}

/* The models whose image has this size in bytes. Returns how many there are. */
static int
models_of_size(int64_t size, const doc_model_t *models[2])
{
    int num = 0;

    for (const doc_model_t *model = doc_models; (model->name != NULL) && (num < 2); model++) {
        if (nand_file_size(model->part, model->chips) == size)
            models[num++] = model;
    }

    return num;
}

int
doc_image_probe(const char *path, doc_image_info_t *info)
{
    uint8_t            first[DOC_PAGE_SIZE];
    uint8_t            third[DOC_PAGE_SIZE];
    const doc_model_t *models[2];
    int64_t            size;
    int                num;

    if (info == NULL)
        return DOC_IMAGE_ERR_INVALID_PARAM;
    memset(info, 0, sizeof(*info));
    info->asic = -1;
    if ((path == NULL) || (path[0] == '\0'))
        return DOC_IMAGE_ERR_INVALID_PARAM;

    size = nand_peek(path, DOC_PAGE_SIZE, 0, first);
    if (size < 0)
        return (plat_file_check(path) || plat_dir_check((char *) path)) ? DOC_IMAGE_ERR_IO : DOC_IMAGE_ERR_OPEN;
    info->size_bytes = size;

    num = models_of_size(size, models);
    if (num == 0)
        return DOC_IMAGE_ERR_UNSUPPORTED;
    if (nand_peek(path, DOC_PAGE_SIZE, 2, third) < 0)
        return DOC_IMAGE_ERR_IO;

    info->asic = doc_pages_asic(first, third);
    for (int i = 0; i < num; i++) {
        if ((info->asic < 0) || (models[i]->asic == info->asic))
            info->models[info->num_models++] = models[i];
    }

    return DOC_IMAGE_OK;
}
