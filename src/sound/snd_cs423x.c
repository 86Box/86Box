/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Crystal CS423x (SBPro/WSS compatible sound chips) emulation.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2021-2025 RichardG.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/gameport.h>
#include <86box/i2c.h>
#include <86box/io.h>
#include <86box/isapnp.h>
#include <86box/midi.h>
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/nvr.h>
#include <86box/acpi.h>
#include <86box/rom.h>
#include <86box/pic.h>
#include <86box/sound.h>
#include <86box/snd_ad1848.h>
#include <86box/snd_opl.h>
#include <86box/snd_sb.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include <86box/filters.h>

#define PNP_ROM_CS4232       "roms/sound/crystal/CS4232.BIN"
#define PNP_ROM_CS4236B      "roms/sound/crystal/PNPISA01.BIN"

#define CRYSTAL_NOEEPROM 0x100
#define CRYSTAL_TP380D       0x200 /* power-on mixer state measured on the ThinkPad 380D */
#define TP380D_CHIP_ID       0xcb  /* C1/X25 on the 380D: CS4236B, revision C/D */

enum {
    CRYSTAL_CS4232  = 0x32, /* no chip ID; dummy value */
    CRYSTAL_CS4236  = 0x36, /* no chip ID; dummy value */
    CRYSTAL_CS4236B = 0xab, /* report an older revision ID to make the values nice and incremental */
    CRYSTAL_CS4237B = 0xc8,
    CRYSTAL_CS4238B = 0xc9,
    CRYSTAL_CS4235  = 0xdd,
    CRYSTAL_CS4239  = 0xde
};
enum {
    CRYSTAL_RAM_CMD     = 0,
    CRYSTAL_RAM_ADDR_LO = 1,
    CRYSTAL_RAM_ADDR_HI = 2,
    CRYSTAL_RAM_DATA    = 3
};
enum {
    CRYSTAL_SLAM_NONE  = 0,
    CRYSTAL_SLAM_INDEX = 1,
    CRYSTAL_SLAM_BYTE1 = 2,
    CRYSTAL_SLAM_BYTE2 = 3
};

static double cs423x_input_gain_vols_4bits[16];

#ifdef ENABLE_CS423X_LOG
int cs423x_do_log = ENABLE_CS423X_LOG;

static void
cs423x_log(const char *fmt, ...)
{
    va_list ap;

    if (cs423x_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cs423x_log(fmt, ...)
#endif

static const uint8_t slam_init_key[32] = { 0x96, 0x35, 0x9A, 0xCD, 0xE6, 0xF3, 0x79, 0xBC,
                                           0x5E, 0xAF, 0x57, 0x2B, 0x15, 0x8A, 0xC5, 0xE2,
                                           0xF1, 0xF8, 0x7C, 0x3E, 0x9F, 0x4F, 0x27, 0x13,
                                           0x09, 0x84, 0x42, 0xA1, 0xD0, 0x68, 0x34, 0x1A };

static const uint8_t cs4232_default[] = {
    // clang-format off
    /* Chip configuration */
    0x00, /* external decode length */
    0x48, /* reserved */
    0x75, 0xb9, 0xfc, /* IRQ routing */
    0x10, 0x03, /* DMA routing */

    /* Default PnP data */
    0x0e, 0x63, 0x42, 0x32, 0x00, 0x00, 0x00, 0x01, 0x00 /* hinted by documentation to be just the header */
    // clang-format on
};

static const uint8_t cs4236_default[] = {
    // clang-format off
    /* Chip configuration */
    0x00, 0x03, /* CD-ROM and modem decode */
    0x80, /* misc. config */
    0x80, /* global config */
    0x0b, /* [code base byte (CS4236B+)] / reserved (CS4236) */
    0x20, 0x04, 0x08, 0x10, 0x80, 0x00, 0x00, /* reserved */
    0x00, /* external decode length */
    0x48, /* reserved */
    0x75, 0xb9, 0xfc, /* IRQ routing */
    0x10, 0x03, /* DMA routing */

    /* Default PnP data */
    0x0e, 0x63, 0x42, 0x36, 0xff, 0xff, 0xff, 0xff, 0x00 /* hinted by documentation to be just the header */
    // clang-format on
};

typedef struct cs423x_t {
    void    *pnp_card;
    ad1848_t ad1848;
    sb_t    *sb;
    void    *src_snd;
    void    *line_mon; /* the mixers playing the line in */
    void    *src_music;
    void    *gameport;
    void    *i2c;
    void    *eeprom;

    uint16_t wss_base;
    uint16_t opl_base;
    uint16_t sb_base;
    uint16_t ctrl_base;
    uint16_t ram_addr;
    uint16_t eeprom_size : 11;
    uint16_t pnp_offset;
    uint16_t pnp_size;
    uint8_t  type;
    uint8_t  ad1848_type;
    uint8_t  tp380d;
    uint8_t  regs[8];
    uint8_t  indirect_regs[16];
    uint8_t  eeprom_data[2048];
    uint8_t  ram_data[65536];
    uint8_t  ram_dl : 2;
    char    *nvr_path;

    uint8_t                 pnp_enable : 1;
    uint8_t                 key_pos : 5;
    uint8_t                 slam_enable : 1;
    uint8_t                 slam_state : 2;
    uint8_t                 slam_ld;
    uint8_t                 slam_reg;
    isapnp_device_config_t *slam_config;
} cs423x_t;

static void cs423x_slam_enable(cs423x_t *dev, uint8_t enable);
static void cs423x_ctxswitch_write(uint16_t addr, UNUSED(uint8_t val), void *priv);
static void cs423x_pnp_enable(cs423x_t *dev, uint8_t update_rom, uint8_t update_hwconfig);
static void cs423x_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv);
static void cs423x_reset(void *priv);

static void
cs423x_nvram(cs423x_t *dev, uint8_t save)
{
    FILE *fp = nvr_fopen(dev->nvr_path, save ? "wb" : "rb");
    if (fp) {
        if (save)
            fwrite(dev->eeprom_data, sizeof(dev->eeprom_data), 1, fp);
        else
            (void) !fread(dev->eeprom_data, sizeof(dev->eeprom_data), 1, fp);
        fclose(fp);
    } else {
        cs423x_log("CS423x: EEPROM data %s failed\n", save ? "save" : "load");
    }
}

static void
cs423x_codec_reset(cs423x_t *dev)
{
    ad1848_init(&dev->ad1848, dev->ad1848_type);
    ad1848_set_cd_audio_channel(&dev->ad1848, AD1848_AUX2);

    /* The FM comes in muted: the external OPL3 on the LINE input (I18/I19
       reset to 88h), the CS4236B-38B's internal FM through X6/X7 (reset to
       80h). The CS4235's FM follows the hardware configuration instead. */
    if (dev->type < CRYSTAL_CS4235)
        dev->ad1848.fm_vol_l = dev->ad1848.fm_vol_r = 0;
}

static uint8_t
cs423x_read(uint16_t addr, void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;
    uint8_t   reg = addr & 7;
    uint8_t   ret = dev->regs[reg];

    switch (reg) {
        case 1: /* EEPROM Interface */
            ret &= ~0x04;
            if ((dev->regs[1] & 0x04) && i2c_gpio_get_sda(dev->i2c))
                ret |= 0x04;
            break;

        case 3: /* Control Indirect Access Register (CS4236B+) */
            /* Intel VS440FX BIOS tells CS4236 from CS4232 through the upper bits. Setting them is enough. */
            if ((dev->type >= CRYSTAL_CS4236) && !dev->tp380d)
                ret |= 0xf0;
            break;

        case 4: /* Control Indirect Data Register (CS4236B+) / Control Data Register (CS4236) */
            if (dev->type >= CRYSTAL_CS4236B)
                ret = dev->indirect_regs[dev->regs[3] & 0x0f]; /* the 380D keeps all eight index bits */
            break;

        case 5: /* Control/RAM Access */
            /* Reading RAM is undocumented, but performed by:
               - Windows drivers (unknown purpose)
               - Intel VS440FX BIOS (PnP ROM checksum recalculation) */
            if (dev->ram_dl == CRYSTAL_RAM_DATA) {
                ret = dev->ram_data[dev->ram_addr];
                cs423x_log("CS423x: RAM read(%04X) = %02X\n", dev->ram_addr, ret);
                dev->ram_addr++;
            }
            break;

        case 7: /* Global Status (CS4236+) */
            if (dev->type < CRYSTAL_CS4236)
                break;

            /* Context switching: take active context and interrupt flag, then clear interrupt flag. */
            ret &= 0xc0;
            dev->regs[7] &= 0x80;

            if (dev->sb->mpu->state.irq_pending) /* MPU interrupt */
                ret |= 0x08;
            if (dev->ad1848.status & 0x01) /* WSS interrupt */
                ret |= 0x10;
            if (dev->sb->dsp.sb_irq8 || dev->sb->dsp.sb_irq16 || dev->sb->dsp.sb_irq401) /* SBPro interrupt */
                ret |= 0x20;

            break;

        default:
            break;
    }

    cs423x_log("CS423x: read(%X) = %02X\n", reg, ret);

    return ret;
}

static void
cs423x_write(uint16_t addr, uint8_t val, void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;
    uint8_t   reg = addr & 7;

    cs423x_log("CS423x: write(%X, %02X)\n", reg, val);

    switch (reg) {
        case 0: /* Joystick and Power Control */
            if (dev->type <= CRYSTAL_CS4232)
                val &= 0xeb;
            if ((dev->type >= CRYSTAL_CS4235) && (addr == 0) && (val & 0x08)) {
                /* CS4235+ through X26 backdoor only (hence the addr check): WSS off (one-way trip?) */
                io_removehandler(dev->wss_base, 4, ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &dev->ad1848);
                io_removehandler(dev->wss_base, 4, NULL, NULL, NULL, cs423x_ctxswitch_write, NULL, NULL, dev);
                dev->wss_base = 0;
            }
            break;

        case 1: /* EEPROM Interface */
            if (dev->type <= CRYSTAL_CS4232)
                val &= 0x37;
            if (val & 0x04)
                i2c_gpio_set(dev->i2c, val & 0x01, val & 0x02);
            break;

        case 2: /* Block Power Down (CS4236+) */
            if (dev->type < CRYSTAL_CS4236)
                return;
            break;

        case 3: /* Control Indirect Access Register (CS4236B+) */
            if (dev->type < CRYSTAL_CS4236) /* must be writable on CS4236 for the aforementioned VS440FX BIOS check */
                return;
            if (!dev->tp380d) /* the 380D's chip keeps all eight bits: it reads back 1Dh after the BIOS wrote it [M] */
                val &= 0x0f;
            break;

        case 4: /* Control Indirect Data Register (CS4236B+) / Control Data Register (CS4236) */
            if (dev->type < CRYSTAL_CS4236) {
                return;
            } else if (dev->type == CRYSTAL_CS4236) {
                val &= 0x40;
                break;
            }
            switch (dev->regs[3] & 0x0f) {
                case 0: /* WSS Master Control */
                    if ((dev->type < CRYSTAL_CS4235) && (val & 0x80))
                        cs423x_codec_reset(dev);
                    val &= 0x07;
                    break;

                case 1:         /* Version / Chip ID */
                case 7:         /* Reserved */
                case 10 ... 15: /* unspecified */
                    return;

                case 2: /* 3D Space and {Center|Volume} (CS4237B+) */
                    if (dev->type < CRYSTAL_CS4237B)
                        return;
                    break;

                case 3: /* 3D Enable (CS4237B+) */
                    if (dev->type < CRYSTAL_CS4237B)
                        return;
                    val &= 0xe0;
                    break;

                case 4: /* Consumer Serial Port Enable (CS423[78]B, unused on CS4235+) */
                    if (dev->type < CRYSTAL_CS4237B)
                        return;
                    val &= 0xf0;
                    break;

                case 5: /* Lower Channel Status (CS423[78]B, unused on CS4235+) */
                    if (dev->type < CRYSTAL_CS4237B)
                        return;
                    if (dev->type < CRYSTAL_CS4235) /* bit 0 changed from reserved to unused on CS4235 */
                        val &= 0xfe;
                    break;

                case 6: /* Upper Channel Status (CS423[78]B, unused on CS4235+) */
                    if (dev->type < CRYSTAL_CS4237B)
                        return;
                    break;

                case 8: /* CS9236 Wavetable Control */
                    val &= 0x0f;
                    cs423x_pnp_enable(dev, 0, 0);

                    /* Update WTEN state on the WSS codec. */
                    dev->ad1848.wten = !!(val & 0x08);
                    ad1848_updatevolmask(&dev->ad1848);
                    break;

                case 9: /* Power Management (CS4235+) */
                    if (dev->type < CRYSTAL_CS4235)
                        return;
                    if ((dev->indirect_regs[dev->regs[3] & 0x0f] & 0x80) && !(val & 0x80)) {
                        cs423x_reset(dev);
                        return;
                    }
                    val &= 0x83;
                    break;

                default:
                    break;
            }
            dev->indirect_regs[dev->regs[3] & 0x0f] = val;
            break;

        case 5: /* Control/RAM Access */
            switch (dev->ram_dl) {
                case CRYSTAL_RAM_CMD: /* commands */
                    switch (val) {
                        case 0x55: /* Disable PnP Key */
                            dev->pnp_enable = 0;
                            fallthrough;

                        case 0x5a: /* Update Hardware Configuration Data */
                            cs423x_pnp_enable(dev, 0, 1);
                            break;

                        case 0x56: /* Disable Crystal Key */
                            cs423x_slam_enable(dev, 0);
                            break;

                        case 0x57: /* Jump to ROM */
                            break;

                        case 0xaa: /* Download RAM */
                            dev->ram_dl = CRYSTAL_RAM_ADDR_LO;
                            break;

                        default:
                            break;
                    }
                    break;

                case CRYSTAL_RAM_ADDR_LO: /* low address byte */
                    dev->ram_addr = val;
                    dev->ram_dl = CRYSTAL_RAM_ADDR_HI;
                    break;

                case CRYSTAL_RAM_ADDR_HI: /* high address byte */
                    dev->ram_addr |= val << 8;
                    dev->ram_dl = CRYSTAL_RAM_DATA;
                    cs423x_log("CS423x: RAM start(%04X)\n", dev->ram_addr);
                    break;

                case CRYSTAL_RAM_DATA: /* data */
                    cs423x_log("CS423x: RAM write(%04X, %02X)\n", dev->ram_addr, val);
                    dev->ram_data[dev->ram_addr++] = val;
                    break;

                default:
                    break;
            }
            break;

        case 6: /* RAM Access End */
            /* Any value written ends RAM access. BIOSes write all sorts of values here:
               TriGem Delhi-III writes 0x40; Intel Atlantis, Holly, Monaco, Morrison and
               Thor write 0x25, 0x60, 0x69, 0x86, 0xE2, 0xFE and 0xFF; Dell OptiPlex GXa,
               E1 and GX1 write the high byte of the burst's start address (0x41, 0x40). */
            cs423x_log("CS423x: RAM end\n");
            dev->ram_dl = CRYSTAL_RAM_CMD;
            /* CS4232 resource data at 0x2090/2091 is written backwards */
            if (dev->type == CRYSTAL_CS4232) {
                dev->ram_data[0x2090] = 0x00;
                dev->ram_data[0x2091] = 0x48;
            }

            /* Update PnP state and resource data. */
            dev->pnp_size = (dev->type >= CRYSTAL_CS4236) ? 384 : 256; /* we don't know the length */
            cs423x_pnp_enable(dev, 1, 0);
            break;

        case 7: /* Global Status (CS4236+) */
            return;

        default:
            break;
    }

    dev->regs[reg] = val;
}

static void
cs423x_slam_write(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;
    uint8_t   idx;

    if ((dev->slam_state != CRYSTAL_SLAM_NONE) || (val == slam_init_key[dev->key_pos])) /* cut down on ISAPnP-related noise */
        cs423x_log("CS423x: slam_write(%02X)\n", val);

    switch (dev->slam_state) {
        case CRYSTAL_SLAM_NONE:
            /* Not in SLAM: read and compare Crystal key. */
            if (val == slam_init_key[dev->key_pos]) {
                dev->key_pos++;
                /* Was the key successfully written? */
                if (!dev->key_pos) {
                    /* Discard any pending logical device configuration, just to be safe. */
                    if (dev->slam_config) {
                        free(dev->slam_config);
                        dev->slam_config = NULL;
                    }

                    /* Enter SLAM. */
                    cs423x_log("CS423x: SLAM unlocked\n");
                    dev->slam_state = CRYSTAL_SLAM_INDEX;
                }
            } else {
                dev->key_pos = 0;
            }
            break;

        case CRYSTAL_SLAM_INDEX:
            /* Intercept the Activate Audio Device command. */
            if (val == 0x79) {
                cs423x_log("CS423x: Exiting SLAM\n");

                /* Apply the last logical device's configuration. */
                if (dev->slam_config) {
                    cs423x_pnp_config_changed(dev->slam_ld, dev->slam_config, dev);
                    free(dev->slam_config);
                    dev->slam_config = NULL;
                }

                /* Exit out of SLAM. */
                dev->slam_state = CRYSTAL_SLAM_NONE;
                break;
            }

            /* Write register index. */
            dev->slam_reg   = val;
            dev->slam_state = CRYSTAL_SLAM_BYTE1;
            break;

        case CRYSTAL_SLAM_BYTE1:
        case CRYSTAL_SLAM_BYTE2:
            /* Write register value: two bytes for I/O ports, single byte otherwise. */
            cs423x_log("CS423x: SLAM write(%02X, %02X)\n", dev->slam_reg, val);
            switch (dev->slam_reg) {
                case 0x06: /* Card Select Number */
                    isapnp_set_csn(dev->pnp_card, val);
                    break;

                case 0x15: /* Logical Device ID */
                    /* Apply the previous logical device's configuration, and reuse its config structure. */
                    if (dev->slam_config)
                        cs423x_pnp_config_changed(dev->slam_ld, dev->slam_config, dev);
                    else
                        dev->slam_config = (isapnp_device_config_t *) calloc(1, sizeof(isapnp_device_config_t));

                    /* Start new logical device. */
                    dev->slam_ld = val;
                    break;

                case 0x47: /* I/O Port Base Address 0 */
                case 0x48: /* I/O Port Base Address 1 */
                case 0x42: /* I/O Port Base Address 2 */
                    idx = (dev->slam_reg == 0x42) ? 2 : (dev->slam_reg - 0x47);
                    if (dev->slam_state == CRYSTAL_SLAM_BYTE1) {
                        /* Set high byte, or ignore it if no logical device is selected. */
                        if (dev->slam_config)
                            dev->slam_config->io[idx].base = val << 8;

                        /* Prepare for the second (low byte) write. */
                        dev->slam_state = CRYSTAL_SLAM_BYTE2;
                        return;
                    } else if (dev->slam_config) {
                        /* Set low byte, or ignore it if no logical device is selected. */
                        dev->slam_config->io[idx].base |= val;
                    }
                    break;

                case 0x22: /* Interrupt Select 0 */
                case 0x27: /* Interrupt Select 1 */
                    /* Stop if no logical device is selected. */
                    if (!dev->slam_config)
                        break;

                    /* Set IRQ value. */
                    idx                            = (dev->slam_reg == 0x22) ? 0 : 1;
                    dev->slam_config->irq[idx].irq = val & 15;
                    break;

                case 0x2a: /* DMA Select 0 */
                case 0x25: /* DMA Select 1 */
                    /* Stop if no logical device is selected. */
                    if (!dev->slam_config)
                        break;

                    /* Set DMA value. */
                    idx                            = (dev->slam_reg == 0x2a) ? 0 : 1;
                    dev->slam_config->dma[idx].dma = val & 7;
                    break;

                case 0x33: /* Activate Device */
                    /* Stop if no logical device is selected. */
                    if (!dev->slam_config)
                        break;

                    /* Activate or deactivate the device. */
                    dev->slam_config->activate = val & 0x01;
                    break;

                default:
                    break;
            }

            /* Prepare for the next register, unless a two-byte write returns above. */
            dev->slam_state = CRYSTAL_SLAM_INDEX;
            break;

        default:
            break;
    }
}

static void
cs423x_slam_enable(cs423x_t *dev, uint8_t enable)
{
    /* Disable SLAM. */
    if (dev->slam_enable) {
        dev->slam_state  = CRYSTAL_SLAM_NONE;
        dev->slam_enable = 0;
        io_removehandler(0x279, 1, NULL, NULL, NULL, cs423x_slam_write, NULL, NULL, dev);
    }

    /* Enable SLAM if the CKD bit is not set. */
    if (enable && !(dev->ram_data[0x4002] & 0x10)) {
        cs423x_log("CS423x: Enabling SLAM\n");
        dev->slam_enable = 1;
        io_sethandler(0x279, 1, NULL, NULL, NULL, cs423x_slam_write, NULL, NULL, dev);
    } else {
        cs423x_log("CS423x: Disabling SLAM\n");
    }
}

/* Whether the FM synthesizer is there: the external OPL3 of the CS4232 and
   CS4236 always, the internal FM of the CS4236B and later when enabled. */
static int
cs423x_fm_present(const cs423x_t *dev)
{
    /* CS4232/4236 (non-B) doesn't have an IFM bit, always enable the OPL on these chips */
    if (dev->type <= CRYSTAL_CS4236)
        return 1;

    return !!(dev->ad1848.xregs[4] & 0x10); /* CS4236B+: IFM */
}

static void
cs423x_ctxswitch_write(uint16_t addr, UNUSED(uint8_t val), void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;
    uint8_t   ctx = (dev->regs[7] & 0x80);

    /* Check if a context switch (WSS=1 <-> SBPro=0) occurred through the address being written. */
    if ((dev->regs[7] & 0x80) ? ((addr & 0xfff0) == dev->sb_base) : ((addr & 0xfffc) == dev->wss_base)) {
        /* Flip context bit. */
        dev->regs[7] ^= 0x80;
        ctx ^= 0x80;
        cs423x_log("CS423x: Context switch to %s\n", ctx ? "WSS" : "SBPro");

        /* Update CD audio filter.
           FIXME: not thread-safe: filter function TOCTTOU in sound_cd_thread! */
        sound_set_cd_audio_filter(NULL, NULL);
        if (ctx) /* WSS */
            sound_set_cd_audio_filter(ad1848_filter_cd_audio, &dev->ad1848);
        else /* SBPro */
            sound_set_cd_audio_filter(sbpro_filter_cd_audio, dev->sb);

        /* Fire a context switch interrupt if enabled. */
        if ((dev->regs[0] & 0x20) && (dev->ad1848.irq > 0)) {
            dev->regs[7] |= 0x40;         /* set interrupt flag */
            picint(1 << dev->ad1848.irq); /* control device shares IRQ with WSS and SBPro */
        }
    }
}

#define CS423X_RECORD_CLAMP(x) (((x) < -32768) ? -32768 : (((x) > 32767) ? 32767 : (x)))

/* filter when freq < capture rate */
#define CS423X_RECORD_ANTIALIAS 1

/* nyquist anti alias */
#define CS423X_RECORD_AA_NYQ 0.9

/* audio filter called on filter rate change */
static void
cs423x_record_aa_design(ad1848_t *ad1848, int out_rate, int in_rate)
{
    const double fc    = (CS423X_RECORD_AA_NYQ * 0.5) * ((double) out_rate);
    const double w0    = (2.0 * M_PI * fc) / ((double) in_rate);
    const double cw    = cos(w0);
    const double sw    = sin(w0);
    const double alpha = sw / (2.0 * 0.70710678118654752);
    const double a0    = 1.0 + alpha;

    ad1848->record_aa_b0_mic = ((1.0 - cw) / 2.0) / a0;
    ad1848->record_aa_b1_mic = (1.0 - cw) / a0;
    ad1848->record_aa_b2_mic = ad1848->record_aa_b0_mic;
    ad1848->record_aa_a1_mic = (-2.0 * cw) / a0;
    ad1848->record_aa_a2_mic = (1.0 - alpha) / a0;
}

static double
cs423x_record_aa_step(ad1848_t *ad1848, int ch, double x)
{
    const double y = (ad1848->record_aa_b0_mic * x) + ad1848->record_aa_z1_mic[ch];

    ad1848->record_aa_z1_mic[ch] = (ad1848->record_aa_b1_mic * x) - (ad1848->record_aa_a1_mic * y)
                                + ad1848->record_aa_z2_mic[ch];
    ad1848->record_aa_z2_mic[ch] = (ad1848->record_aa_b2_mic * x) - (ad1848->record_aa_a2_mic * y);

    return y;
}

static void
cs423x_put_buffer(int16_t *host, int16_t *line, int len, void *priv)
{
    cs423x_t *cs423x = (cs423x_t *) priv;

    /* divisor is rate capture device opened at*/
    const int cap_rate = sound_backend_input_get_rate();
    const int denom    = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    int rate = 0;
    if (cs423x->ad1848.regs[9] & 0x02)
        rate = (cs423x->ad1848.rec_freq > 0) ? cs423x->ad1848.rec_freq : cs423x->ad1848.freq;
    else
        rate = cs423x->sb->dsp.sb_freq;

    int c;
    int gain_l;
    int gain_r;
    int sel_l_mic, sel_l_linel;
    int sel_r_mic, sel_r_liner;
    int interp;
    int filt;

    /* freq is 0 until the guest programs a rate  */
    if (rate <= 0)
        return;

    if ((denom != cs423x->ad1848.record_denom_mic) || (rate != cs423x->ad1848.record_rate_mic)) {
        cs423x->ad1848.record_denom_mic      = denom;
        cs423x->ad1848.record_rate_mic       = rate;
        cs423x->ad1848.record_phase_mic      = 0;
        cs423x->ad1848.record_prev_l_mic     = 0;
        cs423x->ad1848.record_prev_r_mic     = 0;
        cs423x->ad1848.record_prev_valid_mic = 0;

        cs423x->ad1848.record_aa_z1_mic[0] = 0.0;
        cs423x->ad1848.record_aa_z1_mic[1] = 0.0;
        cs423x->ad1848.record_aa_z2_mic[0] = 0.0;
        cs423x->ad1848.record_aa_z2_mic[1] = 0.0;
        cs423x->ad1848.record_aa_active_mic = 0;

#if CS423X_RECORD_ANTIALIAS
        /* only when decimating */
        if (rate < denom) {
            cs423x_record_aa_design(&cs423x->ad1848, rate, denom);
            cs423x->ad1848.record_aa_active_mic = 1;
        }
#endif
    }

    interp = (rate != denom);
    filt   = cs423x->ad1848.record_aa_active_mic;

    gain_l = cs423x->ad1848.regs[0] & 0x0f;
    gain_r = cs423x->ad1848.regs[1] & 0x0f;

    if (!(cs423x->regs[7] & 0x80)) {
        /* SBPro context: the chip shadows the SBPro mixer's input select (0Ch) into the codec */
        const sb_ct1345_mixer_t *mixer = &cs423x->sb->mixer_sbpro;

        sel_l_mic   = (mixer->input_selector == INPUT_MIC) ? 1 : 0;
        sel_l_linel = (mixer->input_selector & INPUT_LINE_L) ? 1 : 0;

        sel_r_mic   = sel_l_mic;
        sel_r_liner = (mixer->input_selector & INPUT_LINE_R) ? 1 : 0;
    } else if (cs423x->type >= CRYSTAL_CS4236B) {
        sel_l_mic   = (((cs423x->ad1848.xregs[2] & 0x80) == 0x80) ? 0 : 1);
        sel_l_linel = (((cs423x->ad1848.regs[2] & 0x40) == 0x40) ? 0 : 1);

        sel_r_mic   = (((cs423x->ad1848.xregs[2] & 0x80) == 0x80) ? 0 : 1);
        sel_r_liner = (((cs423x->ad1848.regs[3] & 0x40) == 0x40) ? 0 : 1);
    } else {
        /* The line in jack is on AUX1 (select 01), LINE (00) carries the FM. */
        sel_l_mic   = (((cs423x->ad1848.regs[0] & 0xc0) == 0x80) ? ad1848_mic_boost(&cs423x->ad1848, 0) : 0);
        sel_l_linel = (((cs423x->ad1848.regs[0] & 0xc0) == 0x40) ? 1 : 0);

        sel_r_mic   = (((cs423x->ad1848.regs[1] & 0xc0) == 0x80) ? ad1848_mic_boost(&cs423x->ad1848, 1) : 0);
        sel_r_liner = (((cs423x->ad1848.regs[1] & 0xc0) == 0x40) ? 1 : 0);
    }

    for (c = 0; c < len * 2; c += 2) {
        const int32_t cap_l = (int32_t) line[c];
        const int32_t cap_r = (int32_t) line[c + 1];

        /* mic is the host's input, mixed to mono. truncating division for dc symmetry */
        const int32_t mic = ((int32_t) host[c] + (int32_t) host[c + 1]) / 2;

        int32_t mix_l = (mic * sel_l_mic) + (cap_l * sel_l_linel);
        int32_t mix_r = (mic * sel_r_mic) + (cap_r * sel_r_liner);
        int32_t in_l;
        int32_t in_r;

        /* run on every input frame*/
        if (filt) {
            mix_l = (int32_t) lrint(cs423x_record_aa_step(&cs423x->ad1848, 0, (double) mix_l));
            mix_r = (int32_t) lrint(cs423x_record_aa_step(&cs423x->ad1848, 1, (double) mix_r));
        }

        in_l = CS423X_RECORD_CLAMP(mix_l * cs423x_input_gain_vols_4bits[gain_l]);
        in_r = CS423X_RECORD_CLAMP(mix_r * cs423x_input_gain_vols_4bits[gain_r]);

        /* start new device change with first frame in interpolartor queue */
        if (!cs423x->ad1848.record_prev_valid_mic) {
            cs423x->ad1848.record_prev_l_mic     = in_l;
            cs423x->ad1848.record_prev_r_mic     = in_r;
            cs423x->ad1848.record_prev_valid_mic = 1;
        }

        /* phase ticks this forward, while-loop for new samples so they arent dropped */
        cs423x->ad1848.record_phase_mic += rate;
        while (cs423x->ad1848.record_phase_mic >= denom) {
            int32_t out_l;
            int32_t out_r;

            cs423x->ad1848.record_phase_mic -= denom; /* denom tracks input frame vs emitted frame , (rate - phase) / rate */

            if (interp) {

                const int32_t num = rate - cs423x->ad1848.record_phase_mic;

                out_l = cs423x->ad1848.record_prev_l_mic
                        + (int32_t) ((((int64_t) (in_l - cs423x->ad1848.record_prev_l_mic)) * num) / rate);
                out_r = cs423x->ad1848.record_prev_r_mic
                        + (int32_t) ((((int64_t) (in_r - cs423x->ad1848.record_prev_r_mic)) * num) / rate);
            } else {
                out_l = in_l;
                out_r = in_r;
            }

            cs423x->ad1848.record_buffer[cs423x->ad1848.record_pos_write_mic]                = (int16_t) out_l;
            cs423x->ad1848.record_buffer[(cs423x->ad1848.record_pos_write_mic + 1) & 0xffff] = (int16_t) out_r;
            cs423x->sb->dsp.record_buffer[cs423x->sb->dsp.record_pos_write_mic]                = (int16_t) out_l;
            cs423x->sb->dsp.record_buffer[(cs423x->sb->dsp.record_pos_write_mic + 1) & 0xffff] = (int16_t) out_r;

            cs423x->ad1848.record_pos_write_mic = (cs423x->ad1848.record_pos_write_mic + 2) & 0xffff;
            cs423x->sb->dsp.record_pos_write_mic = (cs423x->sb->dsp.record_pos_write_mic +2) & 0xffff;
        }

        cs423x->ad1848.record_prev_l_mic = in_l;
        cs423x->ad1848.record_prev_r_mic = in_r;
    }
}

static void
cs423x_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    cs423x_t       *dev = (cs423x_t *) priv;

    /* Output audio from the WSS codec. */
    ad1848_update(&dev->ad1848);

    /* Don't output anything if the analog section or DAC is powered down. */
    if (!(dev->regs[2] & 0xb4) && !(dev->indirect_regs[9] & 0x04)) {
        for (int c = 0; c < len * 2; c += 2) {
            buffer[c] += (int32_t) (low_fir_ad1848(0, (double) dev->ad1848.buffer[c])) / 2;
            buffer[c + 1] += (int32_t) (low_fir_ad1848(1, (double) dev->ad1848.buffer[c + 1])) / 2;
        }
    }

    dev->ad1848.pos = 0;
}

/* Line In into the output mix, following the mixer CD audio follows: the
   codec's AUX1 input (I2/I3), where the line in jack is wired (data sheet
   figure 3; the FM comes in on LINE, CD audio on AUX2), in the WSS context,
   the SB Pro mixer's line volume (2Eh) and master in the SB context. */
static void
cs423x_line_gain(void *priv, double *l, double *r)
{
    const cs423x_t *dev = (const cs423x_t *) priv;

    if (dev->regs[7] & 0x80)
        ad1848_line_gain((void *) &dev->ad1848, l, r);
    else
        sb_line_gain_sbpro(dev->sb, l, r);
}

static void
cs423x_get_music_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    cs423x_t      *dev     = (cs423x_t *) priv;
    const int32_t *opl_buf = dev->sb->opl.update(dev->sb->opl.priv);

    /* The FM synthesizer always plays through the codec, in both contexts:
       the external OPL3 into the LINE input (I18/I19, data sheet figure 3),
       the internal FM through X6/X7. The SBPro mixer's FM volume reaches it
       through the codec (cs423x_sb_mixer_write). Don't output anything if
       the analog section, DAC (DAC2 instead on CS4235+) or FM synth is
       powered down. */
    uint8_t bpd_mask = (dev->type >= CRYSTAL_CS4235) ? 0xb1 : 0xb5;
    if (cs423x_fm_present(dev) && !(dev->regs[2] & bpd_mask) && !(dev->indirect_regs[9] & 0x06)) {
        for (int c = 0; c < (len * 2); c += 2) {
            buffer[c] += (int32_t) (((int64_t) opl_buf[c] * dev->ad1848.fm_vol_l) >> 16);
            buffer[c + 1] += (int32_t) (((int64_t) opl_buf[c + 1] * dev->ad1848.fm_vol_r) >> 16);
        }
    }

    dev->sb->opl.reset_buffer(dev->sb->opl.priv);
}

/* An SBPro mixer level in dB, as the SBPro mixer's own table has it:
   level 0 is -46 dB, then 4 dB steps up to 0 dB at level 7. */
static double
cs423x_sb_level_db(const uint8_t level)
{
    return level ? (-4.0 * (7 - level)) : -46.0;
}

/* The SBPro mixer registers are shadowed into the codec mixer (data sheet,
   "Sound Blaster Mixer Registers" and figure 3): the FM volume (26h) sets
   the codec's FM volume. The codec has no master volume, so the SBPro master
   (22h) adds to it. SIMPLIFICATION: the data sheets don't give the
   conversion from the SBPro's eight levels to the codec's 1.5 dB steps; this
   takes the codec step nearest to their dB. On the CS4236B to CS4238B, whose
   FM is internal, it sets the internal FM volume (X6/X7) directly, and on the
   CS4235, whose internal FM goes into DAC2, the DAC2 volume (I18/I19); both
   are assumptions too. */
static void
cs423x_sb_fm_shadow(cs423x_t *dev)
{
    const uint8_t *sbregs   = dev->sb->mixer_sbpro.regs;
    const int      internal = (dev->type >= CRYSTAL_CS4236B) && (dev->type < CRYSTAL_CS4235);
    const long     max      = internal ? 63 : ((dev->type >= CRYSTAL_CS4235) ? 30 : 31); /* 31 mutes DAC2 */

    for (int channel = 0; channel < 2; channel++) {
        const int    shift = channel ? 1 : 5;
        const double db    = cs423x_sb_level_db((sbregs[0x26] >> shift) & 7) + cs423x_sb_level_db((sbregs[0x22] >> shift) & 7);
        long         code;

        if (internal) /* X6/X7: 0 dB at 0, 1.5 dB of attenuation per step */
            code = lrint(-db / 1.5);
        else /* I18/I19: +12 dB at 0, 0 dB at 8, 1.5 dB per step */
            code = lrint((12.0 - db) / 1.5);
        if (code < 0)
            code = 0;
        if (code > max)
            code = max;

        ad1848_set_fm_volume(&dev->ad1848, channel, (uint8_t) code, internal);
    }
}

/* The SBPro mixer's reset values on the Crystal chips (CS4232, CS4236B and
   CS4235 data sheets, Sound Blaster mixer registers), in place of the ones
   86Box's SBPro mixer resets to. */
static void
cs423x_sb_mixer_defaults(cs423x_t *dev)
{
    static const uint8_t defaults[][2] = {
        { 0x04, 0x99 }, /* voice */
        { 0x0a, 0x01 }, /* microphone */
        { 0x22, 0x99 }, /* master */
        { 0x26, 0x99 }, /* FM */
        { 0x28, 0x01 }, /* CD */
        { 0x2e, 0x01 }  /* line in */
    };
    const uint8_t index = dev->sb->mixer_sbpro.index;

    for (uint8_t i = 0; i < (sizeof(defaults) / sizeof(defaults[0])); i++) {
        sb_ct1345_mixer_write(4, defaults[i][0], dev->sb);
        sb_ct1345_mixer_write(5, defaults[i][1], dev->sb);
    }
    sb_ct1345_mixer_write(4, index, dev->sb);
}

static uint8_t
cs423x_sb_mixer_read(uint16_t addr, void *priv)
{
    const cs423x_t *dev = (const cs423x_t *) priv;

    return sb_ct1345_mixer_read(addr, dev->sb);
}

static void
cs423x_sb_mixer_write(uint16_t addr, uint8_t val, void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;

    sb_ct1345_mixer_write(addr, val, dev->sb);

    /* Data writes to the reset, master and FM volume registers reach the codec. */
    if (addr & 1) {
        const uint8_t index = dev->sb->mixer_sbpro.index;
        if (index == 0x00)
            cs423x_sb_mixer_defaults(dev);
        if ((index == 0x00) || (index == 0x22) || (index == 0x26))
            cs423x_sb_fm_shadow(dev);
    }
}

static void
cs423x_pnp_enable(cs423x_t *dev, uint8_t update_rom, uint8_t update_hwconfig)
{
    cs423x_log("CS423x: Updating PnP ROM=%d hwconfig=%d\n", update_rom, update_hwconfig);

    if (dev->pnp_card) {
        /* Update PnP resource data if requested. */
        if (update_rom)
            isapnp_update_card_rom(dev->pnp_card, &dev->ram_data[dev->pnp_offset], dev->pnp_size);

        /* Disable PnP key if the PKD bit is set, or if it was disabled by command 0x55.
           The 380D's chip does not answer isolation after its BIOS, which sets it up
           with the Crystal key and leaves PKD clear [M]; why is not known. */
        const int no_key = dev->tp380d || (dev->ram_data[0x4002] & 0x20) || !dev->pnp_enable;
        isapnp_enable_card(dev->pnp_card, no_key ? ISAPNP_CARD_NO_KEY : ISAPNP_CARD_ENABLE);
    }

    /* Update some register bits based on the config data in RAM if requested. */
    if (update_hwconfig) {
        /* Update WTEN. */
        if (dev->ram_data[0x4003] & 0x08) {
            dev->indirect_regs[8] |= 0x08;
            dev->ad1848.wten = 1;
        } else {
            dev->indirect_regs[8] &= ~0x08;
            dev->ad1848.wten = 0;
        }

        /* Update SPS. */
        if ((dev->type >= CRYSTAL_CS4236B) && (dev->type <= CRYSTAL_CS4238B)) {
            if (dev->ram_data[0x4003] & 0x04)
                dev->indirect_regs[8] |= 0x04;
            else
                dev->indirect_regs[8] &= ~0x04;
        }

        /* Update IFM. */
        if (dev->ram_data[0x4003] & 0x80)
            dev->ad1848.xregs[4] |= 0x10;
        else
            dev->ad1848.xregs[4] &= ~0x10;

        /* The CS4235's FM mutes (X6/X7) default to the inverse of IFM. */
        if (dev->type >= CRYSTAL_CS4235)
            dev->ad1848.xregs[6] = dev->ad1848.xregs[7] = (dev->ad1848.xregs[4] & 0x10) ? 0x00 : 0x80;

        if (dev->type == CRYSTAL_CS4236) {
            /* Update VCEN. */
            if (dev->ram_data[0x4002] & 0x04)
                dev->regs[4] |= 0x40;
            else
                dev->regs[4] &= ~0x40;            
        }

        if (dev->type >= CRYSTAL_CS4235) {
            /* Update X18 and X19 values. */
            dev->ad1848.xregs[18] = (dev->ad1848.xregs[18] & ~0x3e) | (dev->ram_data[0x400b] & 0x3e);
            dev->ad1848.xregs[19] = dev->ram_data[0x4005];
        }

        /* Inform WSS codec of the changes. */
        ad1848_updatevolmask(&dev->ad1848);
    }
}

static void
cs423x_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;

    switch (ld) {
        case 0: /* WSS, OPL3 and SBPro */
            if (dev->wss_base) {
                io_removehandler(dev->wss_base, 4, ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &dev->ad1848);
                io_removehandler(dev->wss_base, 4, NULL, NULL, NULL, cs423x_ctxswitch_write, NULL, NULL, dev);
                dev->wss_base = 0;
            }

            if (dev->opl_base) {
                io_removehandler(dev->opl_base, 4, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
                dev->opl_base = 0;
            }

            if (dev->sb_base) {
                sb_dsp_setaddr(&dev->sb->dsp, 0);
                io_removehandler(dev->sb_base, 4, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
                io_removehandler(dev->sb_base + 8, 2, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
                io_removehandler(dev->sb_base + 4, 2, cs423x_sb_mixer_read, NULL, NULL, cs423x_sb_mixer_write, NULL, NULL, dev);
                io_removehandler(dev->sb_base, 16, NULL, NULL, NULL, cs423x_ctxswitch_write, NULL, NULL, dev);
                dev->sb_base = 0;
            }

            ad1848_setirq(&dev->ad1848, 0);
            sb_dsp_setirq(&dev->sb->dsp, 0);

            ad1848_setdma(&dev->ad1848, 0);
            ad1848_setdma2(&dev->ad1848, 0);
            sb_dsp_setdma8(&dev->sb->dsp, 0);

            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED) {
                    dev->wss_base = config->io[0].base;
                    io_sethandler(dev->wss_base, 4, ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &dev->ad1848);
                    io_sethandler(dev->wss_base, 4, NULL, NULL, NULL, cs423x_ctxswitch_write, NULL, NULL, dev);
                }

                if (config->io[1].base != ISAPNP_IO_DISABLED) {
                    dev->opl_base = config->io[1].base;
                    io_sethandler(dev->opl_base, 4, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
                }

                if (config->io[2].base != ISAPNP_IO_DISABLED) {
                    dev->sb_base = config->io[2].base;
                    sb_dsp_setaddr(&dev->sb->dsp, dev->sb_base);
                    io_sethandler(dev->sb_base, 4, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
                    io_sethandler(dev->sb_base + 8, 2, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
                    io_sethandler(dev->sb_base + 4, 2, cs423x_sb_mixer_read, NULL, NULL, cs423x_sb_mixer_write, NULL, NULL, dev);
                    io_sethandler(dev->sb_base, 16, NULL, NULL, NULL, cs423x_ctxswitch_write, NULL, NULL, dev);
                }

                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED) {
                    ad1848_setirq(&dev->ad1848, config->irq[0].irq);
                    sb_dsp_setirq(&dev->sb->dsp, config->irq[0].irq);
                }

                if (config->dma[0].dma != ISAPNP_DMA_DISABLED) {
                    ad1848_setdma(&dev->ad1848, config->dma[0].dma);
                    sb_dsp_setdma8(&dev->sb->dsp, config->dma[0].dma);
                }
                if (config->dma[1].dma != ISAPNP_DMA_DISABLED)
                    ad1848_setdma2(&dev->ad1848, config->dma[1].dma);
            }
            break;

        case 1: /* Game Port */
            if (dev->gameport)
                gameport_remap(dev->gameport, (config->activate && (config->io[0].base != ISAPNP_IO_DISABLED)) ? config->io[0].base : 0);
            break;

        case 2: /* Control Registers */
            if (dev->ctrl_base) {
                io_removehandler(dev->ctrl_base, 8, cs423x_read, NULL, NULL, cs423x_write, NULL, NULL, dev);
                dev->ctrl_base = 0;
            }

            if (config->activate && (config->io[0].base != ISAPNP_IO_DISABLED)) {
                dev->ctrl_base = config->io[0].base;
                io_sethandler(dev->ctrl_base, 8, cs423x_read, NULL, NULL, cs423x_write, NULL, NULL, dev);
            }

            break;

        case 3: /* MPU-401 */
            mpu401_change_addr(dev->sb->mpu, 0);
            mpu401_setirq(dev->sb->mpu, 0);

            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED)
                    mpu401_change_addr(dev->sb->mpu, config->io[0].base);

                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED)
                    mpu401_setirq(dev->sb->mpu, config->irq[0].irq);
            }

            break;

        default:
            break;
    }
}

static void
cs423x_load_defaults(cs423x_t *dev, uint8_t *dest)
{
    switch (dev->type) {
        case CRYSTAL_CS4232:
            memcpy(dest, cs4232_default, sizeof(cs4232_default));
            dev->pnp_size = 9; /* header-only PnP ROM size */
            break;
        case CRYSTAL_CS4236:
        case CRYSTAL_CS4236B:
        case CRYSTAL_CS4237B:
        case CRYSTAL_CS4238B:
        case CRYSTAL_CS4235:
        case CRYSTAL_CS4239:
            memcpy(dest, cs4236_default, sizeof(cs4236_default));
            dev->pnp_size = 9; /* header-only PnP ROM size */

            switch (dev->type) {
                case CRYSTAL_CS4236:
                    dest[4] = 0x43; /* code base byte */
                    break;

                case CRYSTAL_CS4235:
                case CRYSTAL_CS4239:
                    dest[4]  = 0x05; /* code base byte */
                    dest[12] = 0x08; /* external decode length */
                    break;
            }
            break;
    }
}

static void
cs423x_reset(void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;

    /* The codec keeps its registers through the MPIIX's suspend: the Windows
       driver sets MODE2 once at start and, after a resume, expects it still
       set (without it the playback interrupt is never acknowledged). */
    if (acpi_external_resume)
        return;

    /* Clear RAM. */
    memset(dev->ram_data, 0, sizeof(dev->ram_data));

    /* Load default configuration data to RAM. */
    /* CS4232 uses 0x2090 as the initial RAM location instead of 0x4000 */
    if (dev->type == CRYSTAL_CS4232)
        cs423x_load_defaults(dev, &dev->ram_data[0x2090]);
    else
        cs423x_load_defaults(dev, &dev->ram_data[0x4000]);

    if (dev->eeprom) {
        /* Load EEPROM data to RAM if the magic bytes are present. */
        if ((dev->eeprom_data[0] == 0x55) && (dev->eeprom_data[1] == 0xbb)) {
            cs423x_log("CS423x: EEPROM data valid, loading to RAM\n");
            dev->pnp_size = (dev->eeprom_data[2] << 8) | dev->eeprom_data[3];
            if (dev->pnp_size > 384)
                dev->pnp_size = 384;
            if (dev->type == CRYSTAL_CS4232)
                memcpy(&dev->ram_data[0x2090], &dev->eeprom_data[4], sizeof(dev->eeprom_data) - 4);
            else
                memcpy(&dev->ram_data[0x4000], &dev->eeprom_data[4], sizeof(dev->eeprom_data) - 4);
        } else {
            cs423x_log("CS423x: EEPROM data invalid, ignoring\n");
        }

        /* Save EEPROM contents to file. */
        cs423x_nvram(dev, 1);
    }

    /* Reset registers. */
    memset(dev->regs, 0, sizeof(dev->regs));
    dev->regs[1] = 0x80;
    memset(dev->indirect_regs, 0, sizeof(dev->indirect_regs));
    dev->indirect_regs[1] = dev->tp380d ? TP380D_CHIP_ID : dev->type;
    if (dev->type == CRYSTAL_CS4238B)
        dev->indirect_regs[2] = 0x20;

    /* Reset WSS codec. */
    cs423x_codec_reset(dev);

    /* Reset the SBPro mixer to the Crystal chips' values. The codec keeps its
       own reset values: the mixer reaches it only on writes. */
    if (dev->sb)
        cs423x_sb_mixer_defaults(dev);

    /* The 380D's chip, read from a cold boot with D2 before any driver ran [M]: the
       DAC outputs are unmuted at 0 dB, the line/aux gains are not the 80h reset values,
       I9 has single-DMA set, and the SB Pro mixer is at 99h (voice, master, FM) and 11h
       (CD, line). Written the way a guest would, so the levels follow. */
    if (dev->tp380d) {
        static const uint8_t wss_init[][2] = {
            { 2, 0xe8 },
            { 3, 0xe8 },
            { 4, 0xc8 },
            { 5, 0xc8 },
            { 6, 0x00 },
            { 7, 0x00 },
            { 9, 0x04 }
        };
        static const uint8_t sb_init[][2] = {
            { 0x04, 0x99 },
            { 0x22, 0x99 },
            { 0x26, 0x99 },
            { 0x28, 0x11 },
            { 0x2e, 0x11 },
            { 0x0a, 0x11 },
            { 0x0c, 0x11 },
            { 0x0e, 0x11 }
        };

        for (uint8_t i = 0; i < sizeof(wss_init) / sizeof(wss_init[0]); i++) {
            ad1848_write(0, wss_init[i][0], &dev->ad1848);
            ad1848_write(1, wss_init[i][1], &dev->ad1848);
        }
        ad1848_write(0, 0, &dev->ad1848);
        /* What a cold boot reads through I12 = 40h/C0h (I16-31) and at the control port [M]:
           I18/I19 = 07h, I23 = F0h, I26 = 63h, control +1 = 84h (bit 2 follows the EEPROM
           data line, high when idle), control +3 = 00h. */
        dev->ad1848.regs[18] = dev->ad1848.regs[19] = 0x07;
        dev->ad1848.line_reads_own                  = 1;
        dev->ad1848.line_readback[0] = dev->ad1848.line_readback[1] = 0x07;
        dev->ad1848.regs[23]                        = 0xf0;
        dev->ad1848.regs[26]                        = 0x63;
        dev->regs[1]                                = 0x84;
        if (dev->sb) {
            for (uint8_t i = 0; i < sizeof(sb_init) / sizeof(sb_init[0]); i++) {
                sb_ct1345_mixer_write(4, sb_init[i][0], dev->sb);
                sb_ct1345_mixer_write(5, sb_init[i][1], dev->sb);
            }
        }
    }

    /* Reset PnP resource data, state and logical devices. */
    dev->pnp_enable = 1;
    cs423x_pnp_enable(dev, 1, 1);
    if (dev->pnp_card && dev->sb)
        isapnp_reset_card(dev->pnp_card);

    /* Reset SLAM. */
    cs423x_slam_enable(dev, 1);
}

static void *
cs423x_init(const device_t *info)
{
    cs423x_t *dev = calloc(1, sizeof(cs423x_t));

    /* Initialize model-specific data. */
    dev->type   = info->local & 0xff;
    dev->tp380d = !!(info->local & CRYSTAL_TP380D);
    cs423x_log("CS423x: init(%02X)\n", dev->type);
    switch (dev->type) {
        case CRYSTAL_CS4232:
        case CRYSTAL_CS4236:
        case CRYSTAL_CS4236B:
        case CRYSTAL_CS4237B:
        case CRYSTAL_CS4238B:
        case CRYSTAL_CS4235:
        case CRYSTAL_CS4239:
            /* Different WSS codec families. */
            dev->ad1848_type = (dev->type >= CRYSTAL_CS4235) ? AD1848_TYPE_CS4235 : ((dev->type >= CRYSTAL_CS4236B) ? AD1848_TYPE_CS4236B : (dev->type >= CRYSTAL_CS4236) ? AD1848_TYPE_CS4236 : AD1848_TYPE_CS4232);

            /* Different Chip Version and ID values (N/A on CS4236), which shouldn't be reset by ad1848_init. */
            dev->ad1848.xregs[25] = dev->tp380d ? TP380D_CHIP_ID : dev->type;

            /* Same EEPROM structure on CS4236+. CS4232 is different. */
            if (dev->type == CRYSTAL_CS4232)
                dev->pnp_offset = 0x2097;
            else
                dev->pnp_offset = 0x4013;

            if (!(info->local & CRYSTAL_NOEEPROM)) {
                /* Start a new EEPROM with the default configuration data. */
                cs423x_load_defaults(dev, &dev->eeprom_data[4]);

                /* Load PnP resource data ROM. */
                if (dev->type == CRYSTAL_CS4232) {
                    FILE *fp = rom_fopen(PNP_ROM_CS4232, "rb");
                    if (fp) {
                        uint16_t eeprom_pnp_offset = (dev->pnp_offset & 0x0f) + 4;
                        /* This is wrong. The header field only indicates PnP resource data length, and real chips use
                           it to locate the firmware patch area, but we don't need any of that, so we can get away
                           with pretending the whole ROM is PnP data, at least until we can get full EEPROM dumps. */
                        dev->pnp_size = fread(&dev->eeprom_data[eeprom_pnp_offset], 1, sizeof(dev->eeprom_data) - eeprom_pnp_offset, fp);
                        fclose(fp);
                    } else {
                        dev->pnp_size = 0;
                    }
                } else {
                    FILE *fp = rom_fopen(PNP_ROM_CS4236B, "rb");
                    if (fp) {
                        uint16_t eeprom_pnp_offset = (dev->pnp_offset & 0x1ff) + 4;
                        /* This is wrong. The header field only indicates PnP resource data length, and real chips use
                           it to locate the firmware patch area, but we don't need any of that, so we can get away
                           with pretending the whole ROM is PnP data, at least until we can get full EEPROM dumps. */
                        dev->pnp_size = fread(&dev->eeprom_data[eeprom_pnp_offset], 1, sizeof(dev->eeprom_data) - eeprom_pnp_offset, fp);
                        fclose(fp);
                    } else {
                        dev->pnp_size = 0;
                    }
                }

                /* Populate EEPROM header if the PnP ROM was loaded. */
                if (dev->pnp_size) {
                    dev->eeprom_data[0] = 0x55;
                    dev->eeprom_data[1] = 0xbb;
                    dev->eeprom_data[2] = dev->pnp_size >> 8;
                    dev->eeprom_data[3] = dev->pnp_size;
                }

                /* Patch PnP ROM and set EEPROM file name. */
                switch (dev->type) {
                    case CRYSTAL_CS4232:
                        dev->nvr_path = "cs4232.nvr";
                        break;

                    case CRYSTAL_CS4236:
                        if (dev->pnp_size) {
                            dev->eeprom_data[26] = 0x36;
                            dev->eeprom_data[45] = ' ';
                        }
                        dev->nvr_path = "cs4236.nvr";
                        break;

                    case CRYSTAL_CS4236B:
                        dev->nvr_path = "cs4236b.nvr";
                        break;

                    case CRYSTAL_CS4237B:
                        if (dev->pnp_size) {
                            dev->eeprom_data[26] = 0x37;
                            dev->eeprom_data[44] = '7';
                        }
                        dev->nvr_path = "cs4237b.nvr";
                        break;

                    case CRYSTAL_CS4238B:
                        if (dev->pnp_size) {
                            dev->eeprom_data[26] = 0x38;
                            dev->eeprom_data[44] = '8';
                        }
                        dev->nvr_path = "cs4238b.nvr";
                        break;

                    case CRYSTAL_CS4235:
                        if (dev->pnp_size) {
                            dev->eeprom_data[26] = 0x25;
                            dev->eeprom_data[44] = '5';
                            dev->eeprom_data[45] = ' ';
                        }
                        dev->nvr_path = "cs4235.nvr";
                        break;

                    case CRYSTAL_CS4239:
                        if (dev->pnp_size) {
                            dev->eeprom_data[26] = 0x29;
                            dev->eeprom_data[44] = '9';
                            dev->eeprom_data[45] = ' ';
                        }
                        dev->nvr_path = "cs4239.nvr";
                        break;

                    default:
                        break;
                }

                /* Load EEPROM contents from file if present. */
                cs423x_nvram(dev, 0);
            }

            /* Initialize game port. The game port on all B chips only
               responds to 6 I/O ports; the remaining 2 are reserved. */
            dev->gameport = gameport_add((dev->ad1848_type == CRYSTAL_CS4236B) ? &gameport_pnp_6io_device : &gameport_pnp_device);

            break;

        default:
            break;
    }

    /* Initialize I2C bus for the EEPROM. */
    dev->i2c = i2c_gpio_init("nvr_cs423x");

    /* Initialize I2C EEPROM if enabled. */
    if (!(info->local & CRYSTAL_NOEEPROM))
        dev->eeprom = i2c_eeprom_init(i2c_gpio_get_bus(dev->i2c), 0x50, dev->eeprom_data, sizeof(dev->eeprom_data), 1);

    /* Initialize ISAPnP. */
    dev->pnp_card = isapnp_add_card(NULL, 0, cs423x_pnp_config_changed, NULL, NULL, NULL, dev);

    /* Initialize SBPro codec. The WSS codec is initialized later by cs423x_reset */
    dev->sb = device_add_inst(&sb_pro_compat_device, -1); /* The next free instance: a second card with an SB Pro core got NULL. */
    /* MPU-401 transmit FIFO: 64 bytes on the CS4232, 16 on the later parts. */
    dev->sb->mpu->tx_limit = (dev->type == CRYSTAL_CS4232) ? 64 : 16;
    dev->sb->crystal_dac   = 1;  /* SBPro audio plays through the codec's DAC */
    sound_set_cd_audio_filter(sbpro_filter_cd_audio, dev->sb); /* CD audio filter for the default context */

    /* Initialize RAM, registers and WSS codec. */
    cs423x_reset(dev);
    dev->src_snd      = sound_source_add_stream(I_NORMAL, cs423x_get_buffer, dev);
    sound_source_set_label(dev->src_snd, "WSS");
    dev->ad1848.clock = sound_source_get_pos_ptr(dev->src_snd);
    ad1848_set_source(&dev->ad1848, dev->src_snd);
    /* The OPL3 plays through the codec in both contexts, on this one stream
       (the SBPro device's own music stream is not used). */
    dev->src_music    = sound_source_add_stream(I_MUSIC, cs423x_get_music_buffer, dev);
    if (dev->sb->opl.set_clock != NULL)
        dev->sb->opl.set_clock(dev->sb->opl.priv, sound_source_get_pos_ptr(dev->src_music));
    /* The codec's ADC records for both contexts: cs423x_put_buffer fills the
       SBPro record buffer too, so the SBPro device must not fill it as well. */
    sound_in_remove_split_handler(sb_put_buffer_sbpro, dev->sb);
    sound_in_add_split_handler(cs423x_put_buffer, dev);
    sound_in_start_input();

    /* One monitor for both contexts, in place of the SB Pro's own. */
    dev->ad1848.line_reg = AD1848_AUX1;
    sound_line_monitor_remove(dev->sb->line_mon);
    dev->sb->line_mon = NULL;
    dev->line_mon     = sound_line_monitor_add(cs423x_line_gain, dev);

    /* Add Control/RAM backdoor handlers for CS4235. */
    dev->ad1848.cram_priv  = dev;
    dev->ad1848.cram_read  = cs423x_read;
    dev->ad1848.cram_write = cs423x_write;

    double attenuation;
    for (uint8_t c = 0; c < 16; c++) {
        attenuation = 0.0;
        if (c & 0x01)
            attenuation += 1.5;
        if (c & 0x02)
            attenuation += 3.0;
        if (c & 0x04)
            attenuation += 6.0;
        if (c & 0x08)
            attenuation += 12.0;

        /* dB of amplitude, kept as a fraction: truncated, 0 to 3 dB would all give 1 */
        attenuation = pow(10, attenuation / 20);

        cs423x_input_gain_vols_4bits[c] = attenuation;
    }

    /* CS423x SBPro codec has a nondefeatable lowpass filter */
    dev->sb->mixer_quirks = QUIRK_FILTERND;
    dev->sb->mixer_sbpro.output_filter = dev->sb->mixer_sbpro.input_filter = 1;

    return dev;
}

static void
cs423x_close(void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;

    cs423x_log("CS423x: close()\n");

    /* Save EEPROM contents to file. */
    if (dev->eeprom) {
        cs423x_nvram(dev, 1);
        i2c_eeprom_close(dev->eeprom);
    }

    i2c_gpio_close(dev->i2c);

    sound_source_remove(dev->src_snd);
    sound_source_remove(dev->src_music);
    sound_line_monitor_remove(dev->line_mon);

    free(dev);
}

static int
cs4232_available(void)
{
    return rom_present(PNP_ROM_CS4232);
}

static int
cs423x_available(void)
{
    return rom_present(PNP_ROM_CS4236B);
}

static void
cs423x_speed_changed(void *priv)
{
    cs423x_t *dev = (cs423x_t *) priv;

    ad1848_speed_changed(&dev->ad1848);
}

const device_t cs4232_device = {
    .name          = "Crystal CS4232",
    .internal_name = "cs4232",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4232,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs4232_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4232_onboard_device = {
    .name          = "Crystal CS4232 (On-Board)",
    .internal_name = "cs4232_onboard",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4232 | CRYSTAL_NOEEPROM,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4235_device = {
    .name          = "Crystal CS4235",
    .internal_name = "cs4235",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4235,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4235_onboard_device = {
    .name          = "Crystal CS4235 (On-Board)",
    .internal_name = "cs4235_onboard",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4235 | CRYSTAL_NOEEPROM,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4236b_tp380d_device = {
    .name          = "Crystal CS4236B (ThinkPad 380D On-Board)",
    .internal_name = "cs4236b_tp380d",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4236B | CRYSTAL_NOEEPROM | CRYSTAL_TP380D,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4236_onboard_device = {
    .name          = "Crystal CS4236 (On-Board)",
    .internal_name = "cs4236_onboard",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4236 | CRYSTAL_NOEEPROM,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4236b_device = {
    .name          = "Crystal CS4236B",
    .internal_name = "cs4236b",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4236B,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4236b_onboard_device = {
    .name          = "Crystal CS4236B (On-Board)",
    .internal_name = "cs4236b",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4236B | CRYSTAL_NOEEPROM,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4237b_device = {
    .name          = "Crystal CS4237B",
    .internal_name = "cs4237b",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4237B,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4238b_device = {
    .name          = "Crystal CS4238B",
    .internal_name = "cs4238b",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = CRYSTAL_CS4238B,
    .init          = cs423x_init,
    .close         = cs423x_close,
    .reset         = cs423x_reset,
    .available     = cs423x_available,
    .speed_changed = cs423x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
