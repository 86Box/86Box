/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the M-Systems DiskOnChip: NAND flash behind a
 *          controller that fits the socket of an 8 KB ROM. This is the
 *          part between the bus and the flash; the flash itself is in
 *          flash_nand.c, and the boards that have a chip map its window.
 *
 *          The public data sheets describe the window and the modes, but
 *          not the registers. These were taken from what the drivers do
 *          with them: M-Systems' own for DOS and Linux, and the free one
 *          of Linux. No real chip was available for comparison.
 *
 *          References, both by M-Systems:
 *           - "DiskOnChip 2000 DIP" data sheet, 91-SR-002-42-8L rev. 3.9
 *           - "DiskOnChip2000 MD2200, MD2201 Data Sheet",
 *             91-SR-002-00-8L rev. 2.1
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/flash_nand.h>
#include <86box/diskonchip.h>

/* The window has four sections of 2 KB (rev. 3.9, section 5.3). */
#define SECTION_SIZE  0x800
#define BOOT_ROM_SIZE 128 /* In two parts, for two sections. */
#define SECTION(addr) (((addr) / SECTION_SIZE) & 3)

#define ID_READS      4 /* The later DiskOnChip 2000 has another ID from this read on. */

/* Section 2: the registers. */
#define REG_CHIP_ID       0x00
#define REG_STATUS        0x01
#define REG_CONTROL       0x02
#define REG_FLOOR         0x03
#define REG_FLASH_CONTROL 0x04
#define REG_FLASH_SELECT  0x05
#define REG_ECC_CONFIG    0x06
#define REG_ECC_STATUS    0x07 /* DiskOnChip 2000, but for the later one */
#define REG_ECC_CODE      0x10 /* Six bytes */
#define REG_ALIAS         0x1b
#define REG_LAST_READ     0x1f /* Millennium, and the later 2000 */
#define REG_LOAD_BOOT     0x3f /* The later 2000 */

/* REG_LOAD_BOOT: loads the boot code again after these two. */
#define LOAD_BOOT_1 0x36
#define LOAD_BOOT_2 0x63

/* REG_CONTROL */
#define CONTROL_MODE   0x03
#define CONTROL_ENABLE 0x04 /* The mode is only changed with this set. */
#define MODE_RESET     0
#define MODE_NORMAL    1

/* REG_FLASH_CONTROL: the control lines of the flash chips. */
#define FLASH_CE    0x01
#define FLASH_CLE   0x02
#define FLASH_ALE   0x04
#define FLASH_WP    0x08
#define FLASH_IO    0x10 /* The flash window reaches the flash... */
#define FLASH_ECC   0x20 /* ...and the error correction. Both only matter for the DiskOnChip 2000. */
#define FLASH_READY 0x80 /* Read only */

/* REG_ECC_CONFIG, and the status that can be read */
#define ECC_KEEP    0x02 /* Clear to reset the logic. */
#define ECC_ENABLE  0x08
#define ECC_WRITE   0x20
#define ECC_TOGGLE  0x04 /* Changes with every read. */
#define ECC_ERROR   0x80

#define FLOORS      4
#define FLOOR_CHIPS 4 /* the most on one of them */

#define ECC_BYTES   6

typedef struct doc_ecc_t {
    uint16_t reg[4]; /* The remainder, lowest power first. */
    uint8_t  parity;
    uint8_t  first; /* The first byte of a pair. */
    uint8_t  bits;  /* Bits waiting for a whole symbol. */
    uint16_t acc;
    uint16_t count; /* Bytes so far. */
} doc_ecc_t;

struct doc_t {
    const doc_model_t *model;
    nand_t            *nand;
    uint8_t            mode;
    uint8_t            control;       /* The last write to the control register... */
    uint8_t            control_valid; /* ...if no other write came after it. */
    uint8_t            boot_detect;   /* The signature's first byte has just been read. */
    uint8_t            id_reads;      /* since the last reset, up to ID_READS */
    uint8_t            load_boot;     /* The first value for that has just been written. */
    uint8_t            floor;
    uint8_t            flash_control;
    uint8_t            flash_select;
    uint8_t            ecc_config;
    uint8_t            ecc_toggle;
    uint8_t            alias;
    doc_ecc_t          ecc;
    uint8_t            boot_rom[BOOT_ROM_SIZE];
    uint8_t            boot[DOC_WINDOW_SIZE]; /* What the window has in reset mode. */
};

/* The part numbers are those of the data sheets, which are all for DIP parts. A
   DiskOnChip 2000 TSOP is only known with 16 MB; the Millennium of that kind is
   the MD2810.

   Which flash chips are in them was seen in what Linux writes for 16, 96, 256
   (two of 128 MB), 288 and 384 MB. The readme of 5.1.2 has those of 128 MB for
   256, 384 and 768 MB. The others are the largest that divide the capacity, but
   the high-profile models from 160 to 288 MB, which are 32 MB apart, have those
   of 32 MB, and 128 MB has two of 64 MB.

   The controller does not show in the part number. The later one goes with
   another format of the flash, INFTL, which M-Systems has for the low-profile
   models from 192 MB on and the high-profile ones from 384 MB on (DiskOnChip
   Software Utilities, 91-SR-002-02-7L rev. 4.1, section 1.2). The others have the
   boot ROM that DOCPMAP of the utilities 1.23 and 4.2, which are for models of up
   to 288 MB, compares the window with.

   Two are missing: 2 MB, whose flash has pages of 256 bytes, and 1 GB, which
   would have 65536 blocks, too many for the 16 bits in which M-Systems' DFORMAT
   counts them. */
#define DOC_MODEL_ROW(name, id, num, part_number, size, package, asic, chips, part, boot) \
    { name, id, num, part_number, size, DOC_PACKAGE_##package, DOC_ASIC_##asic, chips, &nand_part_##part, DOC_BOOT_##boot },
const doc_model_t doc_models[] = {
    DOC_MODEL_LIST(DOC_MODEL_ROW)
    { .name = NULL }
};

const doc_model_t *
doc_get_model(int id)
{
    for (int i = 0; doc_models[i].name != NULL; i++) {
        if (doc_models[i].id == id)
            return &doc_models[i];
    }

    return NULL;
}

/* TrueFFS 5 takes all floors to be of one size: it has a header at every third of
   nine chips, which has to be the start of a floor. The numbers of chips that the
   older models have cannot all be divided like that. */
int
doc_floor_chips(const doc_model_t *model)
{
    if (model->asic != DOC_ASIC_2000_LATE)
        return FLOOR_CHIPS;

    return model->chips / ((model->chips + FLOOR_CHIPS - 1) / FLOOR_CHIPS);
}

#ifdef ENABLE_DISKONCHIP_LOG
int diskonchip_do_log = ENABLE_DISKONCHIP_LOG;

static void
diskonchip_log(const char *fmt, ...)
{
    va_list ap;

    if (diskonchip_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define diskonchip_log(fmt, ...)
#endif

/* The error correction code is a Reed-Solomon code with symbols of 10 bits,
   in the field with x^10 + x^3 + 1. Its generator has the powers 510 to 513
   of x as roots, which makes it x^4 + 3BAh x^3 + 300h x^2 + 3BAh x + 1. The
   field and the roots are in Linux's driver; the preset to all ones, the
   order of the bits and the parity byte follow from the code of an erased
   page that it lists, and from how it finds the place of an error. */
static uint16_t
ecc_multiply(uint16_t a, uint16_t b)
{
    uint16_t ret = 0;

    for (; b != 0; b >>= 1) {
        if (b & 1)
            ret ^= a;
        a <<= 1;
        if (a & 0x400)
            a ^= 0x409;
    }

    return ret;
}

static void
ecc_symbol(doc_ecc_t *ecc, uint16_t symbol)
{
    uint16_t feedback = symbol ^ ecc->reg[3];

    ecc->reg[3] = ecc->reg[2] ^ ecc_multiply(feedback, 0x3ba);
    ecc->reg[2] = ecc->reg[1] ^ ecc_multiply(feedback, 0x300);
    ecc->reg[1] = ecc->reg[0] ^ ecc_multiply(feedback, 0x3ba);
    ecc->reg[0] = feedback;
}

static void
ecc_bits(doc_ecc_t *ecc, uint8_t val)
{
    ecc->acc = (ecc->acc << 8) | val;
    ecc->bits += 8;

    if (ecc->bits >= 10) {
        ecc->bits -= 10;
        ecc_symbol(ecc, (ecc->acc >> ecc->bits) & 0x3ff);
        ecc->acc &= (1 << ecc->bits) - 1;
    }
}

static void
ecc_reset(doc_ecc_t *ecc)
{
    memset(ecc, 0, sizeof(*ecc));
    for (int i = 0; i < 4; i++)
        ecc->reg[i] = 0x3ff;
    ecc->bits = 6; /* Fills up 513 bytes to 411 symbols. */
}

/* Takes the next byte. The logic works on words with the high byte first. A
   parity byte follows the data: when writing, it is made here, and when
   reading, it is the second byte from the spare area. */
static void
ecc_byte(doc_ecc_t *ecc, uint8_t val, int writing)
{
    if (ecc->count >= (writing ? DOC_PAGE_DATA : (DOC_PAGE_DATA + ECC_BYTES)))
        return;

    if ((ecc->count < DOC_PAGE_DATA) || (ecc->count == (DOC_PAGE_DATA + 1)))
        ecc->parity ^= val;

    if (ecc->count & 1) {
        ecc_bits(ecc, val);
        ecc_bits(ecc, ecc->first);
    } else
        ecc->first = val;
    ecc->count++;

    if (writing && (ecc->count == DOC_PAGE_DATA))
        ecc_bits(ecc, ecc->parity);
}

static uint8_t
ecc_code(const doc_ecc_t *ecc, int num)
{
    switch (num) {
        case 0:
            return ecc->reg[3] >> 2;
        case 1:
            return ecc->parity;
        case 2:
            return (ecc->reg[1] >> 6) | (ecc->reg[2] << 4);
        case 3:
            return (ecc->reg[2] >> 4) | (ecc->reg[3] << 6);
        case 4:
            return ecc->reg[0] & 0xff;
        default:
            return (ecc->reg[0] >> 8) | (ecc->reg[1] << 2);
    }
}

static int
ecc_error(const doc_ecc_t *ecc)
{
    return ecc->parity || ecc->reg[0] || ecc->reg[1] || ecc->reg[2] || ecc->reg[3];
}

void
doc_calc_ecc(const uint8_t *data, uint8_t *code)
{
    doc_ecc_t ecc;

    ecc_reset(&ecc);
    for (int i = 0; i < DOC_PAGE_DATA; i++)
        ecc_byte(&ecc, data[i], 1);
    for (int i = 0; i < ECC_BYTES; i++)
        code[i] = ecc_code(&ecc, i);
}

int
doc_page_is_good(const uint8_t *page)
{
    doc_ecc_t ecc;

    ecc_reset(&ecc);
    for (int i = 0; i < (DOC_PAGE_DATA + ECC_BYTES); i++)
        ecc_byte(&ecc, page[i], 0);

    return !ecc_error(&ecc);
}

/* The Millennium and the later DiskOnChip 2000 have the same registers, but for
   the few that are named. */
static int
doc_is_2000(const doc_t *dev)
{
    return dev->model->asic == DOC_ASIC_2000;
}

/* The section with the window to the flash. */
static int
doc_flash_section(const doc_t *dev)
{
    return doc_is_2000(dev) ? 3 : 1;
}

/* Loads 512 bytes of boot code from a page of the flash, or from the next if that
   has an error, and repeats them in a section. */
static void
doc_load_boot_page(doc_t *dev, int section, uint32_t num)
{
    uint8_t page[DOC_PAGE_SIZE];

    nand_load_page(dev->nand, num, page);
    if (!doc_page_is_good(page))
        nand_load_page(dev->nand, num + 1, page);

    for (int i = 0; i < SECTION_SIZE; i += DOC_PAGE_DATA)
        memcpy(&dev->boot[(section * SECTION_SIZE) + i], page, DOC_PAGE_DATA);
}

/* Fills in the boot code. The Millennium loads 512 bytes from its flash, and has
   them in both sections. The later DiskOnChip 2000 loads 1 KB: GETIMAGE 5.1.4 of
   M-Systems reads the second half at 1A00h, where the other has the first. */
static void
doc_load_boot_code(doc_t *dev)
{
    memset(dev->boot, 0x00, sizeof(dev->boot));

    if (!doc_is_2000(dev)) {
        doc_load_boot_page(dev, 0, 0);
        doc_load_boot_page(dev, 3, (dev->model->asic == DOC_ASIC_2000_LATE) ? 2 : 0);
    } else {
        for (int i = 0; i < SECTION_SIZE; i += BOOT_ROM_SIZE / 2) {
            memcpy(&dev->boot[i], &dev->boot_rom[0], BOOT_ROM_SIZE / 2);
            memcpy(&dev->boot[SECTION_SIZE + i], &dev->boot_rom[BOOT_ROM_SIZE / 2], BOOT_ROM_SIZE / 2);
        }
    }
}

/* The number of the flash chip that is selected, or -1 for none. */
static int
doc_flash_chip(const doc_t *dev)
{
    if ((dev->floor >= FLOORS) || (dev->flash_select >= doc_floor_chips(dev->model)))
        return -1;

    return (dev->floor * doc_floor_chips(dev->model)) + dev->flash_select;
}

/* The chip whose CE is active, or -1. */
static int
doc_selected_chip(const doc_t *dev)
{
    return (dev->flash_control & FLASH_CE) ? doc_flash_chip(dev) : -1;
}

static void
doc_set_mode(doc_t *dev, uint8_t mode)
{
    if (mode == dev->mode)
        return;

    diskonchip_log("DOC: mode %i\n", mode);
    dev->mode = mode;

    if (mode == MODE_RESET) {
        nand_deselect(dev->nand, doc_selected_chip(dev));
        dev->floor         = 0;
        dev->flash_control = 0;
        dev->flash_select  = 0;
        dev->ecc_config    = 0;
        dev->alias         = 0;
        dev->id_reads      = 0;
        dev->load_boot     = 0;
        ecc_reset(&dev->ecc);
        nand_set_wp(dev->nand, 1);
    }
}

void
doc_reset(doc_t *dev)
{
    dev->mode          = MODE_NORMAL; /* So that the reset below takes place. */
    dev->control_valid = 0;
    dev->boot_detect   = 0;
    dev->ecc_toggle    = 0;
    doc_set_mode(dev, MODE_RESET);
    nand_reset(dev->nand);
    doc_load_boot_code(dev);
}

/* While data goes to the error correction alone, the flash does not see it.
   M-Systems' boot code uses the flash with neither of the two bits set. On the
   others, Linux's doc2000.c reads and writes pages with FLASH_ECC alone. */
static int
doc_flash_enabled(const doc_t *dev)
{
    if (!(dev->flash_control & FLASH_CE))
        return 0;

    return !doc_is_2000(dev) || ((dev->flash_control & (FLASH_IO | FLASH_ECC)) != FLASH_ECC);
}

/* If the error correction gets the data that is read or written. Linux's
   doc2001.c and its current driver never set FLASH_ECC on the others. */
static int
doc_ecc_enabled(const doc_t *dev, int writing)
{
    if (doc_is_2000(dev) && !(dev->flash_control & FLASH_ECC))
        return 0;

    return (dev->ecc_config & (ECC_ENABLE | ECC_WRITE)) == (writing ? (ECC_ENABLE | ECC_WRITE) : ECC_ENABLE);
}

static uint8_t
doc_flash_read(doc_t *dev)
{
    uint8_t ret = 0xff;

    if (doc_flash_enabled(dev))
        ret = nand_read(dev->nand, doc_flash_chip(dev));

    if (doc_ecc_enabled(dev, 0))
        ecc_byte(&dev->ecc, ret, 0);

    return ret;
}

static void
doc_flash_write(doc_t *dev, uint8_t val)
{
    if (doc_flash_enabled(dev)) {
        if (dev->flash_control & FLASH_CLE)
            nand_command(dev->nand, doc_flash_chip(dev), val);
        else if (dev->flash_control & FLASH_ALE)
            nand_address(dev->nand, doc_flash_chip(dev), val);
        else
            nand_write(dev->nand, doc_flash_chip(dev), val);
    }

    /* The driver writes three more bytes after the data to push these
       through the logic. There is no such delay here. */
    if (doc_ecc_enabled(dev, 1))
        ecc_byte(&dev->ecc, val, 1);
}

/* The later DiskOnChip 2000 has the Millennium's ID, but only for the first
   three reads after a reset. M-Systems' driver 5.1.4 and Linux's docprobe.c look
   at the fourth, and Linux's current driver at the fifth. What it is then is not
   known: the value is made up. */
static uint8_t
doc_chip_id(doc_t *dev)
{
    if (doc_is_2000(dev))
        return 0x20;

    if ((dev->model->asic == DOC_ASIC_2000_LATE) && (dev->id_reads < ID_READS))
        dev->id_reads++;

    return (dev->id_reads == ID_READS) ? 0x31 : 0x30;
}

/* The bit that changes with every read tells the drivers that this is not
   memory. Where that and the error are depends on the controller. */
static uint8_t
doc_ecc_status(doc_t *dev)
{
    uint8_t ret = dev->ecc_config & ~(ECC_TOGGLE | ECC_ERROR);

    dev->ecc_toggle ^= ECC_TOGGLE;
    ret |= dev->ecc_toggle;
    if (((dev->ecc_config & (ECC_ENABLE | ECC_WRITE)) == ECC_ENABLE) && ecc_error(&dev->ecc))
        ret |= ECC_ERROR;

    return ret;
}

static uint8_t
doc_reg_read(doc_t *dev, uint32_t reg)
{
    uint8_t ret = 0x00;

    switch (reg) {
        case REG_CHIP_ID:
            ret = doc_chip_id(dev);
            break;

        /* M-Systems' driver takes 0 here for a chip that has gone back to
           reset mode. What the bits are is not known. */
        case REG_STATUS:
            ret = dev->mode;
            break;

        case REG_CONTROL:
            ret = dev->control;
            break;

        case REG_FLOOR:
            ret = dev->floor;
            break;

        case REG_FLASH_CONTROL:
            ret = dev->flash_control;
            if (nand_ready(dev->nand, doc_flash_chip(dev)))
                ret |= FLASH_READY;
            break;

        case REG_FLASH_SELECT:
            ret = dev->flash_select;
            break;

        case REG_ECC_CONFIG:
            ret = doc_is_2000(dev) ? dev->ecc_config : doc_ecc_status(dev);
            break;

        case REG_ECC_STATUS:
            if (doc_is_2000(dev))
                ret = doc_ecc_status(dev);
            break;

        case REG_ECC_CODE ... REG_ECC_CODE + ECC_BYTES - 1:
            ret = ecc_code(&dev->ecc, reg - REG_ECC_CODE);
            break;

        case REG_ALIAS:
            ret = dev->alias;
            break;

        case REG_LAST_READ:
            if (!doc_is_2000(dev))
                ret = doc_flash_read(dev);
            break;

        default: /* Among them registers that are read to pass the time. */
            break;
    }

    return ret;
}

static void
doc_reg_write(doc_t *dev, uint32_t reg, uint8_t val)
{
    int selected  = doc_selected_chip(dev);
    int load_boot = dev->load_boot;

    dev->load_boot = 0;

    switch (reg) {
        case REG_FLOOR:
            dev->floor = val;
            break;

        case REG_FLASH_CONTROL:
            if ((dev->flash_control & FLASH_ALE) && !(val & FLASH_ALE))
                nand_address_end(dev->nand, doc_flash_chip(dev));
            dev->flash_control = val & ~FLASH_READY;
            nand_set_wp(dev->nand, val & FLASH_WP);
            break;

        case REG_FLASH_SELECT:
            dev->flash_select = val;
            break;

        case REG_ECC_CONFIG:
            dev->ecc_config = val;
            if (!(val & (ECC_KEEP | ECC_ENABLE)))
                ecc_reset(&dev->ecc);
            break;

        case REG_ALIAS:
            dev->alias = val;
            break;

        case REG_LOAD_BOOT:
            if (dev->model->asic != DOC_ASIC_2000_LATE)
                break;
            if (load_boot && (val == LOAD_BOOT_2))
                doc_load_boot_code(dev);
            dev->load_boot = (val == LOAD_BOOT_1);
            break;

        default:
            break;
    }

    /* M-Systems' DFORMAT up to version 1.21 reads to the end of a page, does
       this, and goes on with the next command without waiting. */
    if (doc_selected_chip(dev) != selected)
        nand_deselect(dev->nand, selected);
}

uint8_t
doc_read(doc_t *dev, uint32_t addr)
{
    int section = SECTION(addr);

    addr &= DOC_WINDOW_SIZE - 1;

    /* The "Boot Detector" of the data sheet (rev. 3.9, section 4) changes the
       mode by itself, so that a BIOS finds an option ROM whatever ran before.
       What it looks for is not documented. This takes the BIOS's look at the
       signature: a read of address 0, and next of address 1. */
    if ((addr == 1) && dev->boot_detect)
        doc_set_mode(dev, MODE_RESET);
    dev->boot_detect = (addr == 0);

    if (dev->mode == MODE_NORMAL) {
        if (section == 2)
            return doc_reg_read(dev, addr % SECTION_SIZE);
        if (section == doc_flash_section(dev))
            return doc_flash_read(dev);
    }

    return dev->boot[addr];
}

void
doc_write(doc_t *dev, uint32_t addr, uint8_t val)
{
    int section = SECTION(addr);

    addr %= SECTION_SIZE;

    /* The mode is changed by writing the same value twice in a row. This is
       all that is accepted in reset mode. */
    if ((section == 2) && (addr == REG_CONTROL)) {
        if (dev->control_valid && (dev->control == val) && (val & CONTROL_ENABLE)) {
            if ((val & CONTROL_MODE) <= MODE_NORMAL)
                doc_set_mode(dev, val & CONTROL_MODE);
            dev->control_valid = 0;
        } else {
            dev->control       = val;
            dev->control_valid = 1;
        }
        return;
    }
    dev->control_valid = 0;

    if (dev->mode != MODE_NORMAL)
        return;

    if (section == 2)
        doc_reg_write(dev, addr, val);
    else if (section == doc_flash_section(dev))
        doc_flash_write(dev, val);
}

/* Gets the boot ROM of a DiskOnChip 2000. The other kinds have none. */
static int
doc_get_boot_rom(const doc_model_t *model, uint8_t *rom)
{
    FILE *fp;
    int   ok;

    if (model->boot != DOC_BOOT_MASK_ROM)
        return 1;

    fp = rom_fopen(DOC_BOOT_ROM_FILE, "rb");
    if (fp == NULL)
        return 0;
    ok = (fread(rom, 1, BOOT_ROM_SIZE, fp) == BOOT_ROM_SIZE) && (rom[0] == 0x55) && (rom[1] == 0xaa);
    fclose(fp);

    return ok;
}

int
doc_has_boot_code(const doc_model_t *model)
{
    uint8_t rom[BOOT_ROM_SIZE];

    return doc_get_boot_rom(model, rom);
}

doc_t *
doc_open(const doc_model_t *model, const char *path)
{
    doc_t *dev = (doc_t *) calloc(1, sizeof(doc_t));

    if (dev == NULL)
        return NULL;

    dev->model = model;
    if (doc_get_boot_rom(model, dev->boot_rom))
        dev->nand = nand_open(model->part, model->chips, path);
    if (dev->nand == NULL) {
        free(dev);
        return NULL;
    }

    doc_reset(dev);

    return dev;
}

void
doc_close(doc_t *dev)
{
    if (dev == NULL)
        return;

    nand_close(dev->nand);
    free(dev);
}
