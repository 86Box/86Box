/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of Intel 386EX-based embedded machines.
 *
 *          The 386EX shares the 386SX instruction core but extends the
 *          external address bus to 26 bits (64 MB) and integrates a
 *          number of peripherals (DMA, PIC, timers, UARTs, watchdog,
 *          chip selects, SMM). The address bus extension is part of the
 *          CPU (CPU_PKG_386EX) and the peripherals are i386ex_device;
 *          this file is the board logic around them.
 *
 * Authors: Nathan Lewis, <git@nrlewis.dev>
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
#include "cpu.h"
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/device.h>
#include <86box/diskonchip.h>
#include <86box/diskonchip_image.h>
#include <86box/diskonchip_socket.h>
#include <86box/mem.h>
#include <86box/flash.h>
#include <86box/i386ex.h>
#include <86box/rom.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/nvr.h>
#include <86box/plat.h>
#include <86box/port_92.h>
#include <86box/serial.h>
#include <86box/board_led.h>
#include <86box/video.h>
#include <86box/machine.h>
#include <86box/plat_unused.h>

/*
 * TS-3x00 board logic: the CPLD that sits around the 386EX.
 *
 * Its registers are a 16-byte I/O block on CS5#, which the BIOS puts at
 * 0x70, decoded from A3:0:
 *
 *   0x0      Read: clock code; write: RTC (DS12887) index
 *   0x1      RTC data
 *   0x2-0x3  LCD port, RS following A0 (instruction at 0x2, data at 0x3)
 *   0x4      Product code: 1 = TS-3100, 2 = TS-3200, 4 = TS-3400
 *   0x5      Options: bit 0 battery-backed SRAM, bit 1 RS-485 on COM1
 *   0x6      Options: bit 0 external reset, bit 1 industrial temperature
 *   0x7      Jumpers: bit 1 JP3, bit 2 JP4
 *   0xD      DIO2 and LCD control
 *   0xE      DIO2
 *   0xF      Written by the BIOS before it resets the board through the
 *            watchdog; what it does is not known
 *
 * Of the options, only the SRAM can be fitted. The rest of the block reads
 * 0xFF.
 *
 * The clock code tells the BIOS the processor clock, from which it picks
 * CLKPRS and RFSCIR out of a table: 0 = 20 MHz, 1 = 25 MHz, 2 = 33 MHz,
 * 3 = 40 MHz and 4 = 32 MHz. The codes are not documented; they follow
 * from the table, whose CLKPRS for each code divides that clock down to
 * the 1 MHz the BIOS programs the timer for, and whose refresh intervals
 * are 15.6 us at that clock.
 *
 * The LCD port is a bus to an HD44780-style LCD in LCD mode (control bit 4),
 * on which each access is a bus cycle with RS from A0, and the LCD header's
 * pins are I/O in DIO mode: 0x2 is pins 7-14, whose nibbles control bits 2
 * and 3 make outputs, and 0x3 has the RS (bit 7) and WR# (bit 6) pins to
 * read and the EN pin (bit 0) to write. DIO2 is pins 1-15 of the DIO2
 * header, whose low and high nibbles control bits 0 and 1 make outputs.
 *
 * The LCD header is the onboard LCD bus, for an HD44780 LCD (a video card)
 * whose port is set to it. In DIO mode the board leaves the LCD's RS and R/W
 * pins to their pull-ups, so a pulse on EN is a data read, with the LCD
 * driving pins 7-14 while EN is high. Without the LCD, the LCD header's
 * inputs read high, as does the LCD bus; nothing is attached to DIO2, so its
 * inputs read high too.
 *
 * Each "checked" jumper config value represents an installed jumper. The
 * board pulls the jumper pins up and an installed jumper grounds its pin,
 * so the jumpers on the 386EX's pins read 0 when installed; those in the
 * jumper register read 1.
 *
 *   JP1 - Manufacturing Mode        - 386EX P1.7  - I/O 0xF860 bit 7
 *   JP2 - Redirect Console to COM2  - 386EX P1.4  - I/O 0xF860 bit 4
 *   JP3 - Enable Flash Write        -             - I/O 0x0077 bit 1
 *   JP4 - Reduced Clock Rate        -             - I/O 0x0077 bit 2
 *   JP5 - User Jumper               - 386EX P3.2  - I/O 0xF870 bit 2
 *
 * The jumpers on the 386EX's pins are read through the machine's GPIO pins,
 * which the 386EX's I/O ports are, as is the board's LED: P1.6 drives it
 * through an inverter, so it lights while P1.6 is low, as it is from reset
 * on its weak pull-down.
 */
#define TS3X00_REG_CLOCK     0x0 /* On reads; writes are the RTC's. */
#define TS3X00_REG_RTC       0x0
#define TS3X00_REG_LCD_INST  0x2
#define TS3X00_REG_LCD_DATA  0x3
#define TS3X00_REG_PRODUCT   0x4
#define TS3X00_REG_OPTIONS1  0x5
#define TS3X00_REG_OPTIONS2  0x6
#define TS3X00_REG_JUMPERS   0x7
#define TS3X00_REG_DIO_CTRL  0xd
#define TS3X00_REG_DIO2      0xe
#define TS3X00_REG_RESET     0xf

#define TS3X00_REG_BLOCK     16

#define TS3100_PRODUCT       0x01
#define TS3200_PRODUCT       0x02
#define TS3400_PRODUCT       0x04

#define TS3X00_CLOCK_20MHZ   0x00
#define TS3X00_CLOCK_25MHZ   0x01
#define TS3X00_CLOCK_33MHZ   0x02
#define TS3X00_CLOCK_40MHZ   0x03

#define TS3X00_OPTIONS1_SRAM 0x01

#define TS3X00_JUMPERS_JP3   0x02
#define TS3X00_JUMPERS_JP4   0x04

#define TS3X00_DIO2_LOW_OUT  0x01 /* DIO2_0-3 (pins 1, 3, 5 and 7) are outputs. */
#define TS3X00_DIO2_HIGH_OUT 0x02 /* DIO2_4-7 (pins 9, 11, 13 and 15) are outputs. */
#define TS3X00_LCD_LOW_OUT   0x04 /* LCD pins 7-10 are outputs. */
#define TS3X00_LCD_HIGH_OUT  0x08 /* LCD pins 11-14 are outputs. */
#define TS3X00_LCD_MODE      0x10 /* The LCD port is an LCD bus. */

#define TS3X00_LCD_EN        0x01 /* In DIO mode, at 0x3. */
#define TS3X00_LCD_E0        0x01 /* The LCD header's E line, E0 of the onboard LCD bus. */

#define TS3X00_ADDR_SPACE    0x04000000 /* The 386EX's 26-bit address space. */
#define TS3X00_SEL_SHIFT     MEM_GRANULARITY_BITS
#define TS3X00_SEL_MASK      MEM_GRANULARITY_MASK
#define TS3X00_SEL_UCS       0x01
#define TS3X00_SEL_CS4       0x02

#define TS3100_WRAP          0x00200000 /* The TS-3100 decodes A20:0, so its memory repeats every 2 MB. */
#define TS3100_RAM_MASK      0x0007ffff /* Where in its 512k of DRAM the TS-3100 keeps a 1 MB address. */

/*
 * The TS-3100's ROM card: a socket for a 32-pin ROM on the PC/104 connector,
 * to start the board with when its own flash can not. In place of the DMA
 * signals, the connector has BUCS# (B15), which is the board's select for its
 * flash, and the flash's CS# pin (B16). The board drives that pin through a
 * resistor, so the card wins over it. BUCS# is active while UCS# is, and in
 * the DOS-ROM area whatever UCS# does. The card answers it with the flash if
 * A19 is low and with the ROM if it is high, as it is at the reset vector and
 * in the DOS-ROM area, and looks at no address line above that. So every 1 MB
 * of what BUCS# selects has the flash in its lower 512k and the ROM in its
 * upper 512k, where a smaller ROM repeats.
 *
 * The board's write strobe for the flash is not on the connector, so the ROM
 * can not be written.
 */
#define TS3100_CARD_ROM_MIN  0x00002000
#define TS3100_CARD_ROM_MAX  0x00080000
#define TS3100_CARD_REPEATS  (TS3X00_ADDR_SPACE / (2 * TS3100_CARD_ROM_MAX))

/*
 * The onboard expansion socket has 32 pins, for a DiskOnChip or a battery-
 * backed 32k SRAM. The board logic makes its select from CS4# (sheet 1 of the
 * TS-3100's schematic, sheets 1, 3 and 4 of the TS-3200's). The equations are
 * not known; here the socket is wherever CS4# selects memory. That is up to
 * the BIOS: with bit 0 of the register at 0x75 clear, for no SRAM, it selects
 * 8k at 0xD8000, and 32k from there if it is set. The TS-3300's manual has the
 * same. The TS-3100's and the TS-3200's say 0xD0000, which no BIOS here uses.
 *
 * The socket has no reset line. JP3 is taken to protect the onboard flash
 * only, as the manual has it.
 */
#define TS3X00_CHIP_SRAM     1 /* In the chip setting, where a DiskOnChip has the number of its model. */
#define TS3X00_SRAM_SIZE     0x8000

typedef struct ts3x00_t {
    uint8_t jp1;
    uint8_t jp2;
    uint8_t jp3;
    uint8_t jp4;
    uint8_t jp5;

    uint8_t product;
    uint8_t clock; /* The clock code. */
    uint8_t dio_ctrl;
    uint8_t dio2;    /* The DIO2 latch. */
    uint8_t lcd;     /* The LCD pin 7-14 latch. */
    uint8_t lcd_ctl; /* The LCD EN pin latch. */
    uint8_t lcd_in;  /* In DIO mode, what the LCD drives onto pins 7-14 while EN is high. */

    nvr_t *nvr;

    sst_t *flash;
    doc_t *doc; /* The DiskOnChip in the socket, if there is one. */

    uint8_t *sram;            /* The SRAM in the socket, if there is one. */
    uint8_t  sram_dirty;      /* It has changed since it was saved. */
    char     sram_path[2048]; /* The file with its contents. */

    uint32_t      shadow_base;
    uint32_t      shadow_size;
    uint8_t      *shadow;
    mem_mapping_t shadow_mapping;
    uint32_t      low_top;  /* End of the DRAM at 0. */
    uint32_t      high_top; /* End of the DRAM above 1 MB. */

    uint32_t      wrap;    /* How often the board's own memory repeats, 0 if it does not. */
    uint8_t       dos_rom; /* Reads at 0xE0000-0xEFFFF of every megabyte select the flash. */
    mem_mapping_t ram_mapping;
    mem_mapping_t dos_rom_mapping;

    uint8_t      *card_rom; /* What the ROM card has in its 512k, NULL without the card. */
    mem_mapping_t card_flash[TS3100_CARD_REPEATS];
    rom_t         card_rom_window[TS3100_CARD_REPEATS];

    uint8_t sel[TS3X00_ADDR_SPACE >> TS3X00_SEL_SHIFT]; /* The chip selects claiming each granule. */
} ts3x00_t;

#define TS3X00_GPIO_JP1 (1 << 7)        /* P1.7 */
#define TS3X00_GPIO_JP2 (1 << 4)        /* P1.4 */
#define TS3X00_GPIO_LED (1 << 6)        /* P1.6 */
#define TS3X00_GPIO_JP5 (1 << (16 + 2)) /* P3.2 */

/* For the GPIO handler, which is the machine's and so has no device to go with it. */
static ts3x00_t *ts3x00_board;

/*
   The 386EX hands over what it does to its pins, and reads back their
   levels, which the jumpers pull to ground where installed and pull-ups
   hold high otherwise.
 */
uint32_t
machine_at_ts3x00_gpio_handler(uint8_t write, uint32_t val)
{
    const ts3x00_t *dev = ts3x00_board;
    uint32_t        ret = machine_get_gpio();

    if (write) {
        machine_set_gpio(val);
        board_led_set(0, !(val & TS3X00_GPIO_LED));
        return val;
    }

    if (dev != NULL) {
        ret |= TS3X00_GPIO_JP1 | TS3X00_GPIO_JP2 | TS3X00_GPIO_JP5;
        if (dev->jp1)
            ret &= ~TS3X00_GPIO_JP1;
        if (dev->jp2)
            ret &= ~TS3X00_GPIO_JP2;
        if (dev->jp5)
            ret &= ~TS3X00_GPIO_JP5;
    }

    return ret;
}

/* A port's pins: the latch where they are outputs, and where they are inputs, what drives them. */
static uint8_t
ts3x00_port_pins(uint8_t latch, uint8_t outputs, uint8_t inputs)
{
    return (latch & outputs) | (inputs & ~outputs);
}

static uint8_t
ts3x00_dio2_outputs(const ts3x00_t *dev)
{
    return ((dev->dio_ctrl & TS3X00_DIO2_LOW_OUT) ? 0x0f : 0x00) | ((dev->dio_ctrl & TS3X00_DIO2_HIGH_OUT) ? 0xf0 : 0x00);
}

static uint8_t
ts3x00_lcd_outputs(const ts3x00_t *dev)
{
    return ((dev->dio_ctrl & TS3X00_LCD_LOW_OUT) ? 0x0f : 0x00) | ((dev->dio_ctrl & TS3X00_LCD_HIGH_OUT) ? 0xf0 : 0x00);
}

/* An LCD bus cycle, with RS from A0. Without an LCD on the bus, it reads high. */
static uint8_t
ts3x00_lcd_bus_read(UNUSED(const ts3x00_t *dev), int rs)
{
    return hd44780_bus_read(TS3X00_LCD_E0, rs);
}

static void
ts3x00_lcd_bus_write(UNUSED(ts3x00_t *dev), int rs, uint8_t val)
{
    hd44780_bus_write(TS3X00_LCD_E0, rs, val);
}

/* In DIO mode, EN rising with RS and R/W pulled high is a data read, which
   the LCD drives until EN falls. */
static void
ts3x00_lcd_set_en(ts3x00_t *dev, uint8_t en)
{
    if (en && !(dev->lcd_ctl & TS3X00_LCD_EN))
        dev->lcd_in = hd44780_bus_read(TS3X00_LCD_E0, 1);

    dev->lcd_ctl = en;
}

static uint8_t
ts3x00_read(uint16_t port, void *priv)
{
    const ts3x00_t *dev = (ts3x00_t *) priv;
    uint8_t         ret = 0xff;

    switch (port & (TS3X00_REG_BLOCK - 1)) {
        case TS3X00_REG_CLOCK:
            ret = dev->clock;
            break;
        case TS3X00_REG_LCD_INST:
        case TS3X00_REG_LCD_DATA:
            if (dev->dio_ctrl & TS3X00_LCD_MODE)
                ret = ts3x00_lcd_bus_read(dev, port & 1);
            else if (!(port & 1))
                ret = ts3x00_port_pins(dev->lcd, ts3x00_lcd_outputs(dev),
                                       (dev->lcd_ctl & TS3X00_LCD_EN) ? dev->lcd_in : 0xff);
            /* The RS and WR# pins, which nothing drives, read high, as does the rest. */
            break;
        case TS3X00_REG_PRODUCT:
            ret = dev->product;
            break;
        case TS3X00_REG_OPTIONS1:
            ret = (dev->sram != NULL) ? TS3X00_OPTIONS1_SRAM : 0x00;
            break;
        case TS3X00_REG_OPTIONS2:
            ret = 0x00;
            break;
        case TS3X00_REG_JUMPERS:
            ret = (dev->jp3 ? TS3X00_JUMPERS_JP3 : 0x00) | (dev->jp4 ? TS3X00_JUMPERS_JP4 : 0x00);
            break;
        case TS3X00_REG_DIO_CTRL:
            ret = dev->dio_ctrl;
            break;
        case TS3X00_REG_DIO2:
            ret = ts3x00_port_pins(dev->dio2, ts3x00_dio2_outputs(dev), 0xff);
            break;
        default:
            break;
    }

    return ret;
}

static void
ts3x00_write(uint16_t port, uint8_t val, void *priv)
{
    ts3x00_t *dev = (ts3x00_t *) priv;

    switch (port & (TS3X00_REG_BLOCK - 1)) {
        case TS3X00_REG_LCD_INST:
        case TS3X00_REG_LCD_DATA:
            if (dev->dio_ctrl & TS3X00_LCD_MODE)
                ts3x00_lcd_bus_write(dev, port & 1, val);
            else if (port & 1)
                ts3x00_lcd_set_en(dev, val & TS3X00_LCD_EN);
            else
                dev->lcd = val;
            break;
        case TS3X00_REG_DIO_CTRL:
            dev->dio_ctrl = val;
            break;
        case TS3X00_REG_DIO2:
            dev->dio2 = val;
            break;
        default:
            break;
    }
}

/*
   CS5#: the board's register block, which repeats every 16 bytes of the
   block CS5# selects. The RTC is the machine's, so it is mapped on its own,
   but for reads of its index port, which are the clock code.
 */
static void
ts3x00_cs5(void *priv, int set, int is_mem, uint32_t base, uint32_t size)
{
    ts3x00_t *dev = (ts3x00_t *) priv;

    if (is_mem)
        return;

    for (uint32_t blk = base; blk < (base + size); blk += TS3X00_REG_BLOCK) {
        uint32_t len = MIN(TS3X00_REG_BLOCK, base + size - blk);

        /* The RTC's two registers, when the block has them; the board's own read 0xFF at the data port. */
        if (!(blk & (TS3X00_REG_BLOCK - 1)) && (len >= 2))
            nvr_at_handler_ex(set, blk + TS3X00_REG_RTC, NVR_AT_INDEX_WO, dev->nvr);

        io_handler(set, blk, len, ts3x00_read, NULL, NULL, ts3x00_write, NULL, NULL, dev);
    }
}

/* How much there is in an image for the ROM card, which is then read from its start, or 0 if no ROM for it has that size. */
static long
ts3100_card_image_size(FILE *fp)
{
    const long size = (fseek(fp, 0, SEEK_END) == 0) ? ftell(fp) : 0;

    rewind(fp);

    return ((size >= TS3100_CARD_ROM_MIN) && (size <= TS3100_CARD_ROM_MAX) && !(size & (size - 1))) ? size : 0;
}

/* For the settings: if the card is in, and if it can have this image. */
static int
ts3100_card_is_in(const char *enabled)
{
    return atoi(enabled) != 0;
}

static int
ts3100_card_image_fits(UNUSED(const char *enabled), const char *image)
{
    FILE *fp  = rom_fopen(image, "rb");
    int   ret = 0;

    if (fp != NULL) {
        ret = ts3100_card_image_size(fp) != 0;
        fclose(fp);
    }

    return ret;
}

/* Put the ROM card in if it is set up, with the image in its 512k as often as it fits. Without a usable one, it is left out. */
static void
ts3100_card_open(ts3x00_t *dev)
{
    const char *fn;
    FILE       *fp;
    long        size = 0;

    if (!device_get_config_int("rom_card")) {
        doc_socket_forget_faults("rom_card");
        return;
    }

    fn = device_get_config_string("rom_card_fn");
    fp = ((fn != NULL) && (fn[0] != '\0')) ? rom_fopen(fn, "rb") : NULL;

    if (fp != NULL) {
        size = ts3100_card_image_size(fp);
        if (size != 0) {
            dev->card_rom = (uint8_t *) malloc(TS3100_CARD_ROM_MAX);
            if (fread(dev->card_rom, 1, size, fp) != (size_t) size) {
                free(dev->card_rom);
                dev->card_rom = NULL;
            }
        }
        fclose(fp);
    }

    if (dev->card_rom == NULL) {
        if ((fn == NULL) || (fn[0] == '\0'))
            doc_socket_other_fault("TS-3100", "rom_card", "the ROM card has no image. It is left out.");
        else
            doc_socket_other_fault("TS-3100", "rom_card", "%s cannot be used for the ROM card, which needs a file of 8, 16, 32, 64, 128, 256 or 512 KB. "
                                                          "The card is left out.", fn);
        return;
    }

    doc_socket_forget_faults("rom_card");
    for (long i = size; i < TS3100_CARD_ROM_MAX; i += size)
        memcpy(&dev->card_rom[i], dev->card_rom, size);
}

static int
ts3x00_sram_size_fits(FILE *fp)
{
    return (fseek(fp, 0, SEEK_END) == 0) && (ftell(fp) == TS3X00_SRAM_SIZE) && (fseek(fp, 0, SEEK_SET) == 0);
}

static int
ts3x00_chip_is_sram(const char *chip)
{
    return atoi(chip) == TS3X00_CHIP_SRAM;
}

/* For the settings: if a file can have the contents of the SRAM, also if there is none
   yet. The one without a name depends on the machine, which may not be this
   one yet. */
static int
ts3x00_sram_fits(UNUSED(const char *chip), const char *image)
{
    char  path[2048];
    FILE *fp;
    int   ret;

    if (image[0] == '\0')
        return 1;
    if (!doc_socket_path(path, sizeof(path), image) || !doc_socket_file_usable(path))
        return 0;
    fp = plat_fopen(path, "rb");
    if (fp == NULL)
        return 1;
    ret = ts3x00_sram_size_fits(fp);
    fclose(fp);

    return ret;
}

/* Writes the file of the SRAM, and makes it if it is not there. Nothing is left of one that
   could not be made: a part of it would not be an SRAM's the next time. Returns what is
   wrong, or NULL. */
static const char *
ts3x00_sram_write_file(const ts3x00_t *dev)
{
    FILE  *fp      = plat_fopen(dev->sram_path, "r+b");
    int    is_new  = 0;
    int    error   = 0;

    if ((fp == NULL) && (errno == ENOENT)) {
        fp     = plat_fopen(dev->sram_path, "w+bx");
        is_new = (fp != NULL);
    }
    if (fp == NULL)
        return strerror(errno);
    if (!is_new && !ts3x00_sram_size_fits(fp)) { /* another one since */
        fclose(fp);
        return "it does not have 32 KB";
    }

    errno = 0;
    if (fwrite(dev->sram, 1, TS3X00_SRAM_SIZE, fp) != TS3X00_SRAM_SIZE)
        error = (errno != 0) ? errno : EIO;
    if ((fclose(fp) != 0) && (error == 0))
        error = (errno != 0) ? errno : EIO;
    if (error == 0)
        return NULL;
    if (is_new)
        plat_remove((char *) dev->sram_path);

    return strerror(error);
}

/* Puts the SRAM in the socket, with what its file has: the one from the settings, or else
   one with the name of the machine in the nvr directory. A new one is blank. If the file
   is not an SRAM's, it is left alone, and the socket is empty. */
static void
ts3x00_sram_open(ts3x00_t *dev)
{
    const char *image = device_get_config_string("sram_image");
    const char *fault = NULL;
    char        name[128];
    FILE       *fp;

    if (image[0] == '\0') {
        snprintf(name, sizeof(name), "%s_sram.nvr", machine_get_nvr_name_ex(machine));
        snprintf(dev->sram_path, sizeof(dev->sram_path), "%s", nvr_path(name));
    } else if (!doc_socket_path(dev->sram_path, sizeof(dev->sram_path), image)) {
        doc_socket_other_fault("TS-3x00", "sram_open", "the path of the SRAM's file %s is too long. The socket is left empty.", image);
        return;
    }

    dev->sram = (uint8_t *) calloc(1, TS3X00_SRAM_SIZE);

    fp = plat_fopen(dev->sram_path, "r+b");
    if (fp != NULL) {
        if (!ts3x00_sram_size_fits(fp))
            fault = "it does not have 32 KB";
        else if (fread(dev->sram, 1, TS3X00_SRAM_SIZE, fp) != TS3X00_SRAM_SIZE)
            fault = "it cannot be read";
        fclose(fp);
    } else
        fault = ts3x00_sram_write_file(dev);

    if (fault != NULL) {
        doc_socket_other_fault("TS-3x00", "sram_open", "%s cannot be used for the SRAM: %s. The socket is left empty.",
                               dev->sram_path, fault);
        free(dev->sram);
        dev->sram = NULL;
    } else
        doc_socket_forget_faults("sram_open");
}

static void
ts3x00_sram_save(ts3x00_t *dev)
{
    const char *fault;

    if (!dev->sram_dirty)
        return;

    fault = ts3x00_sram_write_file(dev);
    if (fault != NULL) {
        doc_socket_other_fault("TS-3x00", "sram_save", "the SRAM cannot be saved to %s: %s.", dev->sram_path, fault);
    } else {
        dev->sram_dirty = 0;
        doc_socket_forget_faults("sram_save");
    }
}

/* The SRAM is saved with the CMOS, by a function that gets nothing to go with it. The
   window saves that too when it is closed, but the machine still runs then. The SRAM is
   saved after that, with the board. */
static void
ts3x00_nvr_save(void)
{
    if (is_cpu_thread && (ts3x00_board != NULL))
        ts3x00_sram_save(ts3x00_board);
}

static void *
ts3x00_dev_init(const device_t *info)
{
    ts3x00_t *dev = (ts3x00_t *) calloc(1, sizeof(ts3x00_t));
    int       chip;

    dev->jp1 = device_get_config_int("jp1");
    dev->jp2 = device_get_config_int("jp2");
    dev->jp3 = device_get_config_int("jp3");
    dev->jp4 = device_get_config_int("jp4");
    dev->jp5 = device_get_config_int("jp5");

    chip = device_get_config_int(DOC_SOCKET_CHIP_NAME);
    if (chip == TS3X00_CHIP_SRAM)
        ts3x00_sram_open(dev);
    else
        dev->doc = doc_socket_open(info, chip, "", "diskonchip_onboard");
    if (info->local == TS3100_PRODUCT)
        ts3100_card_open(dev);

    return dev;
}

static void
ts3x00_dev_close(void *priv)
{
    ts3x00_t *dev = (ts3x00_t *) priv;

    if (dev->flash != NULL)
        sst_flash_destroy(dev->flash);
    doc_close(dev->doc);
    ts3x00_sram_save(dev);
    free(dev->sram);

    ts3x00_board = NULL;
    free(dev->card_rom);
    free(dev);
}

// clang-format off
#define TS3X00_JUMPER_CONFIG                            \
    {                                                   \
        .name        = "jp1",                           \
        .description = "JP1: Manufacturing mode",       \
        .type        = CONFIG_BINARY,                   \
        .default_int = 0                                \
    },                                                  \
    {                                                   \
        .name        = "jp2",                           \
        .description = "JP2: Redirect console to COM2", \
        .type        = CONFIG_BINARY,                   \
        .default_int = 1                                \
    },                                                  \
    {                                                   \
        .name        = "jp3",                           \
        .description = "JP3: Enable flash write",       \
        .type        = CONFIG_BINARY,                   \
        .default_int = 1                                \
    },                                                  \
    {                                                   \
        .name        = "jp4",                           \
        .description = "JP4: Reduced clock rate",       \
        .type        = CONFIG_BINARY,                   \
        .default_int = 0                                \
    },                                                  \
    {                                                   \
        .name        = "jp5",                           \
        .description = "JP5: User jumper",              \
        .type        = CONFIG_BINARY,                   \
        .default_int = 0                                \
    }

/* The same for each board. */
#define TS3X00_SOCKET_CONFIG                                                            \
    { .name = "", .description = "Onboard Expansion Socket", .type = CONFIG_GROUP },    \
    {                                                                                   \
        .name        = DOC_SOCKET_CHIP_NAME,                                            \
        .description = "Chip",                                                          \
        .type        = CONFIG_SELECTION,                                                \
        .default_int = 0,                                                               \
        .selection   = {                                                                \
            { .description = "None", .value = 0 },                                      \
            { .description = "Battery-backed SRAM, 32 KB", .value = TS3X00_CHIP_SRAM }, \
            DOC_SOCKET_MODELS                                                           \
            { .description = "" }                                                       \
        }                                                                               \
    },                                                                                  \
    {                                                                                   \
        .name           = "sram_image",                                                 \
        .description    = "Image file",                                                 \
        .type           = CONFIG_FNAME,                                                 \
        .default_string = "",                                                           \
        .file_filter    = "SRAM images (*.nvr *.bin)|*.nvr,*.bin",                      \
        .depends_on     = DOC_SOCKET_CHIP_NAME,                                         \
        .applies        = ts3x00_chip_is_sram,                                          \
        .fits           = ts3x00_sram_fits                                              \
    },                                                                                  \
    DOC_SOCKET_FILES("")
// clang-format on

static const device_config_t ts3x00_config[] = {
    // clang-format off
    TS3X00_JUMPER_CONFIG,
    TS3X00_SOCKET_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ts3x00_device = {
    .name          = "Technologic Systems TS-3x00",
    .internal_name = "ts3x00",
    .flags         = 0,
    .local         = 0,
    .init          = ts3x00_dev_init,
    .close         = ts3x00_dev_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ts3x00_config
};

static const device_config_t ts3100_config[] = {
    // clang-format off
    TS3X00_JUMPER_CONFIG,
    TS3X00_SOCKET_CONFIG,
    { .name = "", .description = "PC/104 ROM card", .type = CONFIG_GROUP },
    {
        .name        = "rom_card",
        .description = "Enabled",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name           = "rom_card_fn",
        .description    = "ROM image (8 KB to 512 KB)",
        .type           = CONFIG_FNAME,
        .default_string = "",
        .file_filter    = "ROM files (*.bin *.rom)|*.bin,*.rom",
        .depends_on     = "rom_card",
        .applies        = ts3100_card_is_in,
        .fits           = ts3100_card_image_fits
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ts3100_device = {
    .name          = "Technologic Systems TS-3x00",
    .internal_name = "ts3x00",
    .flags         = 0,
    .local         = TS3100_PRODUCT,
    .init          = ts3x00_dev_init,
    .close         = ts3x00_dev_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ts3100_config
};

/*
 * TS-9500 expansion board: a PS/2 keyboard and mouse controller, VGA, a
 * Compact Flash socket and a flash chip on the PC/104 bus, with registers
 * in I/O 0x198-0x19F. The boards have no keyboard controller of their own,
 * and without one are run from a serial console, so one is fitted when a
 * display card is selected, with only its keyboard controller and registers
 * emulated. An HD44780 LCD is not a display card here: it hangs off a
 * parallel port or the LCD header, not the TS-9500's VGA.
 *
 *   0x19A  Bit 0 LED (1 = on), bit 1 KB IRQ, bit 2 mouse IRQ, bit 6 JP1
 *          (write enable for the top 512k of the flash), bit 7 JP2 (user),
 *          jumpers reading 1 when installed
 *   0x19B  DIP switches 1-8, 1 = on
 *   0x19D  Board ID, 0x5F
 *
 * What the IRQ bits report is not documented, so they read 0. With the
 * rest of the board not emulated, it is set up with as little enabled as
 * will do: neither jumper installed, and of the DIP switches only 8 (VGA
 * BIOS and keyboard controller) on. The rest of the block is not
 * documented and reads 0xFF.
 *
 * The BIOS only uses the board ID: when 0x19D reads 0x5F, it connects the
 * 386EX's INT0 pin, which carries the keyboard's IRQ1, to the master's IR1
 * (P3CFG bit 2), and writes 0x74 to 0x199. Besides that, it drives the
 * LED with the board's own, and never reads the IRQ bits or DIP switches.
 */
#define TS9500_REG_BASE    0x0198
#define TS9500_REG_SIZE    8
#define TS9500_REG_CTRL    0x019a
#define TS9500_REG_DIP     0x019b
#define TS9500_REG_ID      0x019d

#define TS9500_CTRL_LED    0x01

#define TS9500_DIP_VGA_KBC 0x80 /* DIP 8. */

#define TS9500_ID          0x5f

typedef struct ts9500_t {
    uint8_t ctrl;
} ts9500_t;

static uint8_t
ts9500_read(uint16_t port, void *priv)
{
    const ts9500_t *dev = (ts9500_t *) priv;

    switch (port) {
        case TS9500_REG_CTRL:
            return dev->ctrl;
        case TS9500_REG_DIP:
            return TS9500_DIP_VGA_KBC;
        case TS9500_REG_ID:
            return TS9500_ID;
        default:
            return 0xff;
    }
}

static void
ts9500_write(uint16_t port, uint8_t val, void *priv)
{
    ts9500_t *dev = (ts9500_t *) priv;

    if (port == TS9500_REG_CTRL)
        dev->ctrl = val & TS9500_CTRL_LED;
}

static void *
ts9500_init(UNUSED(const device_t *info))
{
    ts9500_t *dev = (ts9500_t *) calloc(1, sizeof(ts9500_t));

    io_sethandler(TS9500_REG_BASE, TS9500_REG_SIZE, ts9500_read, NULL, NULL, ts9500_write, NULL, NULL, dev);

    /* The keyboard controller is the one the machine table names. */
    device_add_params(machine_get_kbc_device(machine), (void *) machines[machine].kbc_params);

    return dev;
}

static void
ts9500_close(void *priv)
{
    free(priv);
}

static const device_t ts9500_device = {
    .name          = "TS-9500 Keyboard/Mouse Expansion Board",
    .internal_name = "ts9500",
    .flags         = 0,
    .local         = 0,
    .init          = ts9500_init,
    .close         = ts9500_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/*
 * TS-3x00 memory map. The DRAM sits at the bottom of memory (448k on the
 * TS-3100, 640k on the TS-3200), in a shadow area at the top of the first
 * megabyte (0xF0000-0xFFFFF on the TS-3100, 0xE0000-0xFFFFF on the
 * TS-3200) and, on the TS-3200, above 1 MB. The BIOS
 * flash is on UCS#, which selects all of memory after reset, and wins over
 * whatever else is at an address while UCS# selects it. The shadow DRAM
 * only takes writes while UCS# is active, so the BIOS shadows itself by
 * copying the flash onto itself before moving UCS# away; otherwise the
 * shadow area is read-only.
 *
 * The TS-3100's board logic only decodes A20:0, so its DRAM and shadow
 * area repeat every 2 MB. Its DOS-ROM is not shadowed: a read at
 * 0xE0000-0xEFFFF of any megabyte asserts the flash's chip select, as UCS#
 * does, and the flash only decodes its own address lines, A18:0 on the
 * 512k part, so it returns what it has at 0x60000-0x6FFFF, where the
 * DOS-ROM is. Anything on UCS# or CS4# wins over all of this. What CS4#
 * selects is the external bus, which has the chip in the onboard expansion
 * socket there if one is fitted.
 *
 * Which of these an address is, and so its memory state, is worked out for
 * each 4k granule from what the board decodes there and which chip selects
 * claim it.
 */
enum {
    TS3X00_REGION_NONE = 0,
    TS3X00_REGION_DRAM,
    TS3X00_REGION_SHADOW,
    TS3X00_REGION_DOS_ROM
};

static int
ts3x00_region(const ts3x00_t *j, uint32_t addr)
{
    if (j->dos_rom && ((addr & 0x000f0000) == 0x000e0000))
        return TS3X00_REGION_DOS_ROM;
    if (j->wrap)
        addr &= j->wrap - 1;

    if (addr < j->low_top)
        return TS3X00_REGION_DRAM;
    if ((addr >= j->shadow_base) && (addr < (j->shadow_base + j->shadow_size)))
        return TS3X00_REGION_SHADOW;
    if ((addr >= 0x00100000) && (addr < j->high_top))
        return TS3X00_REGION_DRAM;

    return TS3X00_REGION_NONE;
}

static int
ts3x00_mem_state(const ts3x00_t *j, uint32_t addr)
{
    int region = ts3x00_region(j, addr);

    if (j->sel[addr >> TS3X00_SEL_SHIFT] & TS3X00_SEL_UCS)
        return (region == TS3X00_REGION_SHADOW) ? (MEM_READ_ROMCS | MEM_WRITE_INTERNAL) : (MEM_READ_ROMCS | MEM_WRITE_ROMCS);
    if (j->sel[addr >> TS3X00_SEL_SHIFT] & TS3X00_SEL_CS4)
        return MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL;

    switch (region) {
        case TS3X00_REGION_DRAM:
            return MEM_READ_INTERNAL | MEM_WRITE_INTERNAL;
        case TS3X00_REGION_SHADOW:
            return MEM_READ_INTERNAL | MEM_WRITE_DISABLED;
        case TS3X00_REGION_DOS_ROM:
            return MEM_READ_ROMCS | MEM_WRITE_EXTERNAL;
        default:
            return MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL;
    }
}

/* Set the memory state of the granules from base to base + size, in runs of the same state. */
static void
ts3x00_update_mem(const ts3x00_t *j, uint32_t base, uint32_t size)
{
    uint32_t start = base & ~TS3X00_SEL_MASK;
    uint32_t end   = MIN((uint64_t) base + size + TS3X00_SEL_MASK, TS3X00_ADDR_SPACE) & ~TS3X00_SEL_MASK;
    uint32_t run   = start;
    int      state = ts3x00_mem_state(j, start);

    for (uint32_t addr = start + TS3X00_SEL_MASK + 1; addr <= end; addr += TS3X00_SEL_MASK + 1) {
        int next = (addr < end) ? ts3x00_mem_state(j, addr) : -1;

        if (next != state) {
            mem_set_mem_state_both(run, addr - run, state);
            run   = addr;
            state = next;
        }
    }
}

/* Mark the granules a chip select claims, and work their memory state out again. */
static void
ts3x00_select(ts3x00_t *j, uint8_t sel, int set, uint32_t base, uint32_t size)
{
    uint32_t end = MIN((uint64_t) base + size, TS3X00_ADDR_SPACE);

    for (uint32_t addr = base & ~TS3X00_SEL_MASK; addr < end; addr += TS3X00_SEL_MASK + 1) {
        if (set)
            j->sel[addr >> TS3X00_SEL_SHIFT] |= sel;
        else
            j->sel[addr >> TS3X00_SEL_SHIFT] &= ~sel;
    }

    ts3x00_update_mem(j, base, size);
}

/* UCS#: the CSU maps the flash, which leaves which mapping wins where to the board. */
static void
ts3x00_ucs(void *priv, int set, int is_mem, uint32_t base, uint32_t size)
{
    ts3x00_t *j = (ts3x00_t *) priv;

    if (is_mem)
        ts3x00_select(j, TS3X00_SEL_UCS, set, base, size);
}

/* CS4#: the CSU maps the chip in the socket. Even without one, what it selects is not the board logic's. */
static void
ts3x00_cs4(void *priv, int set, int is_mem, uint32_t base, uint32_t size)
{
    ts3x00_t *j = (ts3x00_t *) priv;

    if (is_mem)
        ts3x00_select(j, TS3X00_SEL_CS4, set, base, size);
}

static void
ts3x00_flash_map(void *priv, mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    sst_flash_map((sst_t *) priv, mapping, base, size);
}

static void
ts3x00_flash_remap(void *priv, mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    sst_flash_remap((sst_t *) priv, mapping, base, size);
}

/* With the ROM card, what BUCS# selects at any address. As for the flash alone, the memory states only show it there. */
static void
ts3100_card_map(ts3x00_t *j)
{
    for (uint32_t i = 0; i < TS3100_CARD_REPEATS; i++) {
        uint32_t base   = i * 2 * TS3100_CARD_ROM_MAX;
        rom_t   *window = &j->card_rom_window[i];

        sst_flash_map(j->flash, &j->card_flash[i], base, TS3100_CARD_ROM_MAX);

        window->rom  = j->card_rom;
        window->sz   = TS3100_CARD_ROM_MAX;
        window->mask = TS3100_CARD_ROM_MAX - 1;
        mem_mapping_add(&window->mapping, base + TS3100_CARD_ROM_MAX, TS3100_CARD_ROM_MAX,
                        rom_read, rom_readw, rom_readl,
                        NULL, NULL, NULL,
                        j->card_rom, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM | MEM_MAPPING_ROMCS, window);
    }
}

/* The DiskOnChip only has A12:0, so it repeats in a bigger block. Where UCS#
   selects as well, the flash answers alone. */
static void
ts3x00_doc_map(void *priv, mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    doc_socket_map((doc_t *) priv, mapping, base, size, MEM_MAPPING_IS_ROM);
}

static uint8_t
ts3x00_sram_read(uint32_t addr, void *priv)
{
    const ts3x00_t *j = (ts3x00_t *) priv;

    return j->sram[addr & (TS3X00_SRAM_SIZE - 1)];
}

static void
ts3x00_sram_write(uint32_t addr, uint8_t val, void *priv)
{
    ts3x00_t *j    = (ts3x00_t *) priv;
    uint8_t  *byte = &j->sram[addr & (TS3X00_SRAM_SIZE - 1)];

    if (*byte != val) {
        *byte         = val;
        j->sram_dirty = 1;
        nvr_dosave    = 1;
    }
}

/* The same for the SRAM, which has A14:0. */
static void
ts3x00_sram_map(void *priv, mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    mem_mapping_add(mapping, base, size,
                    ts3x00_sram_read, NULL, NULL,
                    ts3x00_sram_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, priv);
}

static void
ts3x00_socket_remap(UNUSED(void *priv), mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    mem_mapping_set_addr(mapping, base, size);
}

static uint8_t
ts3x00_shadow_read(uint32_t addr, void *priv)
{
    const ts3x00_t *j = (ts3x00_t *) priv;

    return j->shadow[addr - j->shadow_base];
}

static uint16_t
ts3x00_shadow_readw(uint32_t addr, void *priv)
{
    return ts3x00_shadow_read(addr, priv) | (ts3x00_shadow_read(addr + 1, priv) << 8);
}

static uint32_t
ts3x00_shadow_readl(uint32_t addr, void *priv)
{
    return ts3x00_shadow_readw(addr, priv) | (ts3x00_shadow_readw(addr + 2, priv) << 16);
}

/* Only reached while UCS# selects the shadow area, so the flash sees the write too. */
static void
ts3x00_shadow_write(uint32_t addr, uint8_t val, void *priv)
{
    ts3x00_t *j = (ts3x00_t *) priv;

    j->shadow[addr - j->shadow_base] = val;
    sst_flash_write(j->flash, addr, val);
}

static void
ts3x00_shadow_writew(uint32_t addr, uint16_t val, void *priv)
{
    ts3x00_shadow_write(addr, val & 0xff, priv);
    ts3x00_shadow_write(addr + 1, val >> 8, priv);
}

static void
ts3x00_shadow_writel(uint32_t addr, uint32_t val, void *priv)
{
    ts3x00_shadow_writew(addr, val & 0xffff, priv);
    ts3x00_shadow_writew(addr + 2, val >> 16, priv);
}

/*
   The TS-3100's DRAM and shadow area at every 2 MB. Both are in its 512k of
   DRAM at the same offsets as in the first megabyte, after taking A19 away:
   the shadow area at 0xF0000-0xFFFFF is the DRAM after the low 448k. The
   memory states only let the mapping through where one of them is.
 */
static uint8_t
ts3x00_wrap_read(uint32_t addr, UNUSED(void *priv))
{
    uint32_t offset = addr & TS3100_RAM_MASK;

    addreadlookup(mem_logical_addr, offset);

    return ram[offset];
}

static uint16_t
ts3x00_wrap_readw(uint32_t addr, UNUSED(void *priv))
{
    uint32_t offset = addr & TS3100_RAM_MASK;

    addreadlookup(mem_logical_addr, offset);

    return *(uint16_t *) &ram[offset];
}

static uint32_t
ts3x00_wrap_readl(uint32_t addr, UNUSED(void *priv))
{
    uint32_t offset = addr & TS3100_RAM_MASK;

    addreadlookup(mem_logical_addr, offset);

    return *(uint32_t *) &ram[offset];
}

/* Writes to the shadow area only get here while UCS# selects it, and go to the flash too. With the ROM card they
   go to its ROM, as A19 is high there, which ignores them. */
static void
ts3x00_wrap_write(uint32_t addr, uint8_t val, void *priv)
{
    const ts3x00_t *j      = (ts3x00_t *) priv;
    uint32_t        offset = addr & TS3100_RAM_MASK;

    if (offset >= j->low_top) {
        ram[offset] = val;
        if (j->card_rom == NULL)
            sst_flash_write(j->flash, addr, val);
        return;
    }

    addwritelookup_remapped(mem_logical_addr, addr, offset);
    mem_write_ramb_page(offset, val, &pages[addr >> 12]);
}

static void
ts3x00_wrap_writew(uint32_t addr, uint16_t val, void *priv)
{
    const ts3x00_t *j      = (ts3x00_t *) priv;
    uint32_t        offset = addr & TS3100_RAM_MASK;

    if (offset >= j->low_top) {
        ts3x00_wrap_write(addr, val & 0xff, priv);
        ts3x00_wrap_write(addr + 1, val >> 8, priv);
        return;
    }

    addwritelookup_remapped(mem_logical_addr, addr, offset);
    mem_write_ramw_page(offset, val, &pages[addr >> 12]);
}

static void
ts3x00_wrap_writel(uint32_t addr, uint32_t val, void *priv)
{
    const ts3x00_t *j      = (ts3x00_t *) priv;
    uint32_t        offset = addr & TS3100_RAM_MASK;

    if (offset >= j->low_top) {
        ts3x00_wrap_writew(addr, val & 0xffff, priv);
        ts3x00_wrap_writew(addr + 2, val >> 16, priv);
        return;
    }

    addwritelookup_remapped(mem_logical_addr, addr, offset);
    mem_write_raml_page(offset, val, &pages[addr >> 12]);
}

/* Point the page table at the DRAM wherever it repeats, as the RAM write paths need. */
static void
ts3x00_wrap_pages(const ts3x00_t *j)
{
    for (uint32_t base = j->wrap; base < TS3X00_ADDR_SPACE; base += j->wrap) {
        for (uint32_t c = base >> 12; c < ((base + j->low_top) >> 12); c++) {
            uint32_t offset = (c << 12) & TS3100_RAM_MASK;

            mem_set_page_byte_masks(&pages[c], offset >> 12);
            pages[c].mem        = &ram[offset];
            pages[c].write_b    = mem_write_ramb_page;
            pages[c].write_w    = mem_write_ramw_page;
            pages[c].write_l    = mem_write_raml_page;
            pages[c].evict_prev = EVICT_NOT_IN_LIST;
        }
    }
}

typedef struct ts3x00_model_t {
    const char     *rom;
    const char     *nvr; /* The CMOS as the board ships, with the flash disk set up. */
    uint32_t        rom_addr;
    int             rom_size;
    uint8_t         product;
    const device_t *flash;
    uint32_t        low_ram_top;
    uint32_t        shadow_base;
    uint32_t        wrap;
    uint8_t         dos_rom;
} ts3x00_model_t;

static const ts3x00_model_t ts3100_model = {
    .rom         = "roms/machines/ts3100/ts3100.bin",
    .nvr         = "roms/machines/ts3100/ts3100.nvr",
    .rom_addr    = 0x00080000,
    .rom_size    = 524288,
    .product     = TS3100_PRODUCT,
    .flash       = &amd_flash_29f040a_device,
    .low_ram_top = 0x00070000,
    .shadow_base = 0x000f0000,
    .wrap        = TS3100_WRAP,
    .dos_rom     = 1
};

static const ts3x00_model_t ts3200_model = {
    .rom         = "roms/machines/ts3200/ts3200.bin",
    .nvr         = "roms/machines/ts3200/ts3200.nvr",
    .rom_addr    = 0x00000000,
    .rom_size    = 1048576,
    .product     = TS3200_PRODUCT,
    .flash       = &amd_flash_29f080a_device,
    .low_ram_top = 0x000a0000,
    .shadow_base = 0x000e0000
};

/* A faster TS-3200 with more DRAM, and otherwise the same board. */
static const ts3x00_model_t ts3400_model = {
    .rom         = "roms/machines/ts3400/ts3400.bin",
    .nvr         = "roms/machines/ts3400/ts3400.nvr",
    .rom_addr    = 0x00000000,
    .rom_size    = 1048576,
    .product     = TS3400_PRODUCT,
    .flash       = &amd_flash_29f080a_device,
    .low_ram_top = 0x000a0000,
    .shadow_base = 0x000e0000
};

/* The clock code for the processor clock, or for the nearest clock there is one for. */
static uint8_t
ts3x00_clock_code(void)
{
    static const struct {
        uint32_t clock;
        uint8_t  code;
    } codes[] = {
        { 20000000, TS3X00_CLOCK_20MHZ },
        { 25000000, TS3X00_CLOCK_25MHZ },
        { 33333333, TS3X00_CLOCK_33MHZ },
        { 40000000, TS3X00_CLOCK_40MHZ }
    };
    uint8_t  code = codes[0].code;
    uint32_t best = 0xffffffff;

    for (size_t i = 0; i < (sizeof(codes) / sizeof(codes[0])); i++) {
        uint32_t diff = (cpu_s->rspeed > codes[i].clock) ? (cpu_s->rspeed - codes[i].clock) : (codes[i].clock - cpu_s->rspeed);

        if (diff < best) {
            best = diff;
            code = codes[i].code;
        }
    }

    return code;
}

static void
ts3x00_board_init(ts3x00_t *j, const ts3x00_model_t *ts, i386ex_t *ex)
{
    sst_flash_cfg_t cfg          = { 0 };
    i386ex_cs_mem_t flash_target = { .map = ts3x00_flash_map, .remap = ts3x00_flash_remap };
    i386ex_cs_mem_t doc_target   = { .map = ts3x00_doc_map, .remap = ts3x00_socket_remap };
    i386ex_cs_mem_t sram_target  = { .map = ts3x00_sram_map, .remap = ts3x00_socket_remap, .priv = j };
    uint32_t        shadow_base  = ts->shadow_base;

    /* The flash replaces the BIOS ROM. */
    mem_mapping_disable(&bios_mapping);
    mem_mapping_disable(&bios_high_mapping);

    cfg.nvr_name  = machine_get_nvr_name_ex(machine);
    cfg.image     = rom;
    cfg.image_len = biosmask + 1;

    j->product = ts->product;
    j->clock   = ts3x00_clock_code();

    j->flash = sst_flash_create(ts->flash, &cfg);
    sst_flash_set_write_protect(j->flash, !j->jp3);

    /*
       Lay the DRAM out as on the board. The shadow area uses the RAM left
       over below 1 MB: on the TS-3100 that is the top 64k of its 512k, on
       the TS-3200 the RAM at the shadow area's own address. With less RAM
       than the board has, the layout is cut short and, if there is no RAM
       left for it, there is no shadow area.
     */
    j->low_top     = MIN(ts->low_ram_top, mem_size * 1024);
    j->high_top    = (mem_size > 1024) ? (mem_size * 1024) : 0x00100000;
    j->shadow_base = shadow_base;
    j->shadow_size = 0x00100000 - shadow_base;
    if ((mem_size * 1024) >= 0x00100000)
        j->shadow = ram + shadow_base;
    else if ((mem_size * 1024) >= (ts->low_ram_top + j->shadow_size))
        j->shadow = ram + ts->low_ram_top;
    else
        j->shadow_size = 0;

    j->wrap    = ts->wrap;
    j->dos_rom = ts->dos_rom;

    if (j->wrap) {
        /* One mapping for the DRAM and shadow area at every 2 MB; the memory states pick them out. */
        mem_mapping_disable(&ram_low_mapping);
        mem_mapping_add(&j->ram_mapping, 0x00000000, TS3X00_ADDR_SPACE,
                        ts3x00_wrap_read, ts3x00_wrap_readw, ts3x00_wrap_readl,
                        ts3x00_wrap_write, ts3x00_wrap_writew, ts3x00_wrap_writel,
                        ram, MEM_MAPPING_INTERNAL, j);
        mem_mapping_set_mask(&j->ram_mapping, TS3100_RAM_MASK);
        ts3x00_wrap_pages(j);
    } else {
        mem_mapping_set_addr(&ram_low_mapping, 0x00000000, j->low_top);
        if (mem_size > 768)
            mem_mapping_disable(&ram_mid_mapping);
        if (j->shadow_size != 0)
            mem_mapping_add(&j->shadow_mapping, j->shadow_base, j->shadow_size,
                            ts3x00_shadow_read, ts3x00_shadow_readw, ts3x00_shadow_readl,
                            ts3x00_shadow_write, ts3x00_shadow_writew, ts3x00_shadow_writel,
                            j->shadow, MEM_MAPPING_INTERNAL, j);
    }

    /* The board asserts the flash's chip select there itself; the flash decodes its own address lines. */
    if (j->card_rom != NULL)
        ts3100_card_map(j);
    else if (j->dos_rom)
        sst_flash_map(j->flash, &j->dos_rom_mapping, 0x00000000, TS3X00_ADDR_SPACE);

    ts3x00_update_mem(j, 0x00000000, TS3X00_ADDR_SPACE);

    /* The RTC and the board's registers only answer through CS5#, which is off after reset. */
    j->nvr = device_get_priv(&nvr_at_device);
    /* With a blank CMOS, the BIOS leaves the flash disk unconfigured. */
    nvr_load_default(j->nvr, ts->nvr);
    nvr_at_handler(0, 0x0070, j->nvr);

    flash_target.priv = j->flash;
    /* With the ROM card, what is on BUCS# is mapped at every address already. */
    if (j->card_rom == NULL)
        i386ex_csu_attach_mem(i386ex_get_csu(ex), I386EX_CSU_UCS, &flash_target);
    i386ex_csu_attach(i386ex_get_csu(ex), I386EX_CSU_UCS, ts3x00_ucs, j);
    if (j->doc != NULL) {
        doc_target.priv = j->doc;
        i386ex_csu_attach_mem(i386ex_get_csu(ex), 4, &doc_target);
    } else if (j->sram != NULL) {
        i386ex_csu_attach_mem(i386ex_get_csu(ex), 4, &sram_target);
        nvr_set_ven_save(ts3x00_nvr_save);
    }
    i386ex_csu_attach(i386ex_get_csu(ex), 4, ts3x00_cs4, j);
    i386ex_csu_attach(i386ex_get_csu(ex), 5, ts3x00_cs5, j);

    ts3x00_board = j;
}

/* Whether any selected video card is one the TS-9500's VGA stands for. */
static int
ts3x00_has_display_card(void)
{
    for (int i = 0; i < GFXCARD_MAX; i++) {
        if ((gfxcard[i] != VID_NONE) && (video_card_getdevice(gfxcard[i]) != &hd44780_device))
            return 1;
    }

    return 0;
}

static int
ts3x00_init(const machine_t *model, const ts3x00_model_t *ts)
{
    ts3x00_t *j;
    i386ex_t *ex;
    int       ret;

    ret = bios_load_linear(ts->rom, ts->rom_addr, ts->rom_size, 0);

    if (bios_only || !ret)
        return ret;

    /* The 386EX's own DMA unit takes the place of the AT's 8237As. */
    machine_at_common_init_ex(model, MACHINE_NONSTANDARD_DMA);

    device_add(&port_92_device);

    /* Before the 386EX, so that the LED shows its pin's state from reset. */
    device_add_params(&board_led_device, (void *) 1);

    ex = device_add_params(&i386ex_device, (void *) (I386EX_SIO0 | I386EX_SIO1));
    /* The board logic resets the processor when the watchdog times out. */
    i386ex_set_wdtout(ex, i386ex_wdtout_reset, NULL);
    /* The board logic drives COMCLK at 1.8519 MHz, not a PC UART's usual 1.8432 MHz. */
    i386ex_set_comclk(ex, 1851900.0);
    /* The 386EX's UARTs are the only serial ports on the board. */
    serial_set_next_inst(SERIAL_MAX - 1);

    j = device_add(machine_get_device(machine));
    ts3x00_board_init(j, ts, ex);

    /* The keyboard controller is on a TS-9500, which the BIOS has to find to
       connect IRQ1. It is only fitted with a display card: without one, the
       board is run from its serial console. */
    if (ts3x00_has_display_card())
        device_add(&ts9500_device);

    return ret;
}

int
machine_at_ts3100_init(const machine_t *model)
{
    return ts3x00_init(model, &ts3100_model);
}

int
machine_at_ts3200_init(const machine_t *model)
{
    return ts3x00_init(model, &ts3200_model);
}

int
machine_at_ts3400_init(const machine_t *model)
{
    return ts3x00_init(model, &ts3400_model);
}
