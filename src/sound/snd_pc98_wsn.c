/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound part of the MELCO WSN-A2F/A4F C-bus window accelerator:
 *          a YMF288 at 188h, 86-compatible FM, and a CS4231 at 0F40h laid
 *          out like NEC's MATE-X PCM. The board has no sound BIOS. The
 *          window accelerator side (vid_cl54xx.c) owns the board's control
 *          registers and passes them on here.
 *
 *          No board documentation was available. Sources: MELCO's own
 *          software for the board (WSN98.COM v2.10, the DOS initialiser,
 *          and the Windows 3.1 wave driver WSNSOUND.DRV with VWSND.386, in
 *          wsna_31.exe from Buffalo's support site), a description of the
 *          board (j02.nobody.jp/jto98/n_desk_sound/a4f.htm: I/O 188h-18Fh,
 *          A460h, 4xE0h, 5xE0h; FM interrupt fixed at INT5; JP6 turns the
 *          FM off), a FreeBSD(98) patch for its PCM
 *          (s-sasaji.ddo.jp/pcunix/wsn_pcm228r.diff), and the probe in
 *          Windows 95's SYSDETMG.DLL and the board's WAB.VXD. None of them
 *          touches NEC's 0C24h port decoder: the codec is at 0F40h. Ports
 *          below are given without the board offset (2 on the WSN):
 *
 *            51E0h  bit 1 masks the FM interrupt. VWSND.386 sets it,
 *                   WSN98.COM and FreeBSD clear it unless the PCM shares
 *                   INT5.
 *            57E1h  bit 6 puts the sound ID on A460h. WSN98.COM and
 *                   WSNSOUND.DRV clear it and then expect A460h to read
 *                   Fxh, else another board's sound ("Internal Sound
 *                   Enable") is in the way. Bits 5-4, inverted, are bits
 *                   5-4 of the ID: WSN98.COM's /F sets 70h for 4xh (the
 *                   -86 board at 188h, also VWSND.386's choice) and /P
 *                   50h for 6xh. The Windows 95 probe writes 40h, 70h and
 *                   50h and reads 30h, 00h and 20h in bits 5-4.
 *            5BE1h  bit 1 enables the codec: WSN98.COM clears it to turn
 *                   the PCM and line input off, and sets bits 2-1 (06h)
 *                   to turn them on. It also initialises the codec before
 *                   writing 5BE1h at all, so the codec answers from power
 *                   on; NP2kai's reset value F7h has bits 2-1 set. Bit 2
 *                   has no known effect here. Bit 3 is the video memory
 *                   size.

 *          The codec block at 0F40h: +0 interrupt and DMA as on the
 *          MATE-X PCM (FreeBSD's table has INT0, INT1 and INT5, no INT41),
 *          +3 reads FFh (FreeBSD skips the WSS signature check for it),
 *          +4..+7 the CS4231.
 *
 *          A460h writes keep bits 1-0 as on the -86 board: bit 0 selects
 *          the YMF288's six-channel mode, bit 1 mutes it. VWSND.386 writes
 *          them that way (bits 1-0 = 01b).
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/snd_ad1848.h>
#include <86box/snd_pc98_opn.h>
#include <86box/snd_pc98_wsn.h>
#include <86box/pc98_rom.h>
#include <86box/filters.h>
#include <86box/plat_unused.h>

#define PC98_WSN_FM_CLOCK  7987200u /* OPNA-equivalent clock */
#define PC98_WSN_FM_BASE   0x0188u
#define PC98_WSN_FM_IRQ    12       /* INT5 */
#define PC98_WSN_PCM_BASE  0x0f40u
#define PC98_WSN_ADPCM_LEN 0x2000u

static const char *const pc98_wsn_rom_adpcm[] = {
    "roms/sound/yamaha/ym2608_adpcm_rom.bin",
    "roms/machines/pc9801/ym2608_adpcm_rom.bin",
    "roms/machines/pc9801_86/ym2608_adpcm_rom.bin",
    "roms/sound/pc9801_86/ym2608_adpcm_rom.bin",
    "roms/sound/ym2608/ym2608_adpcm_rom.bin",
    "roms/ym2608/ym2608_adpcm_rom.bin",
    NULL
};

/* Codec +0 bits 5-3 and 2-0, as on the MATE-X PCM and WSN-V (WSNSRN.VXD). */
static const int pc98_wsn_pcm_irq[8] = { -1, 3, 5, 10, 12, 6, -1, -1 };
static const int pc98_wsn_pcm_dma[8] = { -1, 0, 1, 3, -1, 0, 1, 3 };

typedef struct pc98_wsn_snd_t {
    int         has_fm;
    pc98_opn_t *opn;
    void       *src_fm;
    uint8_t    *adpcm_rom;
    int         fm_irq;
    int         irq_state;
    uint8_t     id_mask; /* A460h bits 1-0 */

    int      has_pcm;
    ad1848_t ad1848;
    void    *src_pcm;
    uint8_t  config; /* 0F40h */
    uint8_t  ext;    /* 0F48h */

    uint8_t fm_ctrl;  /* 51E0h */
    uint8_t sys_ctrl; /* 57E1h */
    uint8_t pcm_ctrl; /* 5BE1h */
} pc98_wsn_snd_t;

static int
pc98_wsn_pcm_enabled(const pc98_wsn_snd_t *dev)
{
    return (dev->pcm_ctrl & 0x02) != 0;
}

static void
pc98_wsn_update_irq(pc98_wsn_snd_t *dev)
{
    const int level = dev->has_fm && dev->fm_irq && !(dev->fm_ctrl & 0x02);

    if (level == dev->irq_state)
        return;
    dev->irq_state = level;
    if (level)
        picint(1 << PC98_WSN_FM_IRQ);
    else
        picintc(1 << PC98_WSN_FM_IRQ);
}

static void
pc98_wsn_fm_irq(void *priv, int level)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    dev->fm_irq = level;
    pc98_wsn_update_irq(dev);
}

static uint8_t
pc98_wsn_fm_in(uint16_t port, void *priv)
{
    pc98_wsn_snd_t *dev   = (pc98_wsn_snd_t *) priv;
    const uint32_t  index = (uint32_t) ((port - PC98_WSN_FM_BASE) >> 1);

    if (port & 1)
        return 0xff;
    /* In OPN mode the upper ports float, as on the -86 board. */
    if ((index >= 2) && !(dev->id_mask & 1))
        return 0xff;
    return pc98_opn_read(dev->opn, index);
}

static void
pc98_wsn_fm_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_wsn_snd_t *dev   = (pc98_wsn_snd_t *) priv;
    const uint32_t  index = (uint32_t) ((port - PC98_WSN_FM_BASE) >> 1);

    if (port & 1)
        return;
    if ((index >= 2) && !(dev->id_mask & 1))
        return;
    pc98_opn_write(dev->opn, index, val);
}

/* A460h is wired-AND with any other board that answers it. */
static uint8_t
pc98_wsn_id_in(UNUSED(uint16_t port), void *priv)
{
    const pc98_wsn_snd_t *dev = (const pc98_wsn_snd_t *) priv;

    if (!(dev->sys_ctrl & 0x40))
        return 0xff;
    return 0x40 | (~dev->sys_ctrl & 0x30) | dev->id_mask;
}

static void
pc98_wsn_id_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    if (dev->opn) {
        if ((dev->id_mask ^ val) & 1)
            pc98_opn_set_extended(dev->opn, val & 1);
        if ((dev->id_mask ^ val) & 2)
            pc98_opn_set_output_enabled(dev->opn, !(val & 2));
    }
    dev->id_mask = val & 3;
}

static void
pc98_wsn_apply_config(pc98_wsn_snd_t *dev)
{
    const int irq = pc98_wsn_pcm_irq[(dev->config >> 3) & 7];
    const int dma = pc98_wsn_pcm_dma[dev->config & 7];

    if (!dev->has_pcm)
        return;

    /* Unconnected: IRQ 15 stays masked on the PC-98, DMA 4 is the cascade. */
    ad1848_setirq(&dev->ad1848, (irq < 0) ? 15 : irq);
    ad1848_setdma(&dev->ad1848, (dma < 0) ? 4 : dma);
}

static uint8_t
pc98_wsn_pcm_in(uint16_t port, void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;
    const unsigned  off = port - PC98_WSN_PCM_BASE;

    if (!pc98_wsn_pcm_enabled(dev))
        return 0xff;
    if (off == 0)
        return dev->config;
    if ((off >= 4) && (off <= 7))
        return ad1848_read((uint16_t) (off - 4), &dev->ad1848);
    if (off == 8)
        return dev->ext;
    return 0xff;
}

static void
pc98_wsn_pcm_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;
    const unsigned  off = port - PC98_WSN_PCM_BASE;

    if (!pc98_wsn_pcm_enabled(dev))
        return;
    if (off == 0) {
        dev->config = val & 0x3f;
        pc98_wsn_apply_config(dev);
    } else if ((off >= 4) && (off <= 7))
        ad1848_write((uint16_t) (off - 4), val, &dev->ad1848);
    else if (off == 8)
        dev->ext = val;
}

void
pc98_wsn_snd_set_ctrl(void *priv, uint8_t fm_ctrl, uint8_t sys_ctrl, uint8_t pcm_ctrl)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    if (!dev)
        return;
    dev->fm_ctrl  = fm_ctrl;
    dev->sys_ctrl = sys_ctrl;
    dev->pcm_ctrl = pcm_ctrl;
    pc98_wsn_update_irq(dev);
}

static void
pc98_wsn_get_fm_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    pc98_opn_generate(dev->opn, buffer, len);
}

static void
pc98_wsn_get_pcm_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    ad1848_update(&dev->ad1848);
    for (int c = 0; c < len * 2; c += 2) {
        buffer[c] += (int32_t) low_fir_ad1848(0, (double) dev->ad1848.buffer[c]);
        buffer[c + 1] += (int32_t) low_fir_ad1848(1, (double) dev->ad1848.buffer[c + 1]);
    }
    dev->ad1848.pos = 0;
}

static void
pc98_wsn_snd_reset(void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    if (dev->opn)
        pc98_opn_reset(dev->opn);
    dev->id_mask = 0;
    dev->fm_irq  = 0;
    dev->config  = 0;
    dev->ext     = 0xa2;
    pc98_wsn_apply_config(dev);
    pc98_wsn_update_irq(dev);
}

static void *
pc98_wsn_snd_init(const device_t *info)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) calloc(1, sizeof(pc98_wsn_snd_t));
    char            path[PC98_ROM_PATH_MAX];

    if (!dev)
        return NULL;

    dev->has_fm = (info->local == 0);
    if (dev->has_fm) {
        dev->opn = pc98_opn_create(PC98_OPN_YMF288, PC98_WSN_FM_CLOCK, pc98_wsn_fm_irq, dev);
        if (!dev->opn) {
            free(dev);
            return NULL;
        }
        dev->src_fm = sound_source_add_stream(I_NORMAL, pc98_wsn_get_fm_buffer, dev);
        sound_source_set_label(dev->src_fm, "WSN FM");
        pc98_opn_set_clock(dev->opn, sound_source_get_pos_ptr(dev->src_fm));

        /* The YMF288's rhythm samples are the YM2608's, in an internal ROM. */
        if (pc98_rom_find_quiet(pc98_wsn_rom_adpcm, path, sizeof(path))) {
            dev->adpcm_rom = (uint8_t *) malloc(PC98_WSN_ADPCM_LEN);
            if (dev->adpcm_rom && rom_load_linear(path, 0, PC98_WSN_ADPCM_LEN, 0, dev->adpcm_rom))
                pc98_opn_set_adpcm_rom(dev->opn, dev->adpcm_rom, PC98_WSN_ADPCM_LEN);
        }
        io_sethandler(PC98_WSN_FM_BASE, 8, pc98_wsn_fm_in, NULL, NULL, pc98_wsn_fm_out, NULL, NULL, dev);
    }

    /* The machine's built-in CS4231 answers on the same ports and DMA channel;
       two codecs would split the DMA data, so the board's one stays out. */
    dev->has_pcm = !((sound_card_current[0] == SOUND_INTERNAL) && (machine_get_snd_device(machine) == &pc98_pcm_internal_device));
    if (dev->has_pcm) {
        ad1848_init(&dev->ad1848, AD1848_TYPE_CS4231);
        dev->src_pcm = sound_source_add_stream(I_NORMAL, pc98_wsn_get_pcm_buffer, dev);
        sound_source_set_label(dev->src_pcm, "WSN PCM");
        dev->ad1848.clock = sound_source_get_pos_ptr(dev->src_pcm);
        ad1848_set_source(&dev->ad1848, dev->src_pcm);

        io_sethandler(PC98_WSN_PCM_BASE, 10, pc98_wsn_pcm_in, NULL, NULL, pc98_wsn_pcm_out, NULL, NULL, dev);
    }

    /* WAB.VXD probes the sound ID even when the built-in PCM owns 0F40h. */
    if (dev->has_fm || dev->has_pcm)
        io_sethandler(0xa460, 1, pc98_wsn_id_in, NULL, NULL, pc98_wsn_id_out, NULL, NULL, dev);

    pc98_wsn_snd_reset(dev);
    return dev;
}

static void
pc98_wsn_snd_close(void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    if (dev->has_fm)
        io_removehandler(PC98_WSN_FM_BASE, 8, pc98_wsn_fm_in, NULL, NULL, pc98_wsn_fm_out, NULL, NULL, dev);
    if (dev->has_pcm)
        io_removehandler(PC98_WSN_PCM_BASE, 10, pc98_wsn_pcm_in, NULL, NULL, pc98_wsn_pcm_out, NULL, NULL, dev);
    if (dev->has_fm || dev->has_pcm)
        io_removehandler(0xa460, 1, pc98_wsn_id_in, NULL, NULL, pc98_wsn_id_out, NULL, NULL, dev);
    if (dev->irq_state)
        picintc(1 << PC98_WSN_FM_IRQ);
    if (dev->src_fm)
        sound_source_remove(dev->src_fm);
    if (dev->src_pcm)
        sound_source_remove(dev->src_pcm);
    if (dev->opn)
        pc98_opn_destroy(dev->opn);
    free(dev->adpcm_rom);
    free(dev);
}

static void
pc98_wsn_snd_speed_changed(void *priv)
{
    pc98_wsn_snd_t *dev = (pc98_wsn_snd_t *) priv;

    if (dev->has_pcm)
        ad1848_speed_changed(&dev->ad1848);
}

const device_t pc98_wsn_sound_device = {
    .name          = "MELCO WSN sound (YMF288 + CS4231)",
    .internal_name = "pc98_wsn_sound",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_wsn_snd_init,
    .close         = pc98_wsn_snd_close,
    .reset         = pc98_wsn_snd_reset,
    .available     = NULL,
    .speed_changed = pc98_wsn_snd_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc98_wsn_pcm_sound_device = {
    .name          = "MELCO WSN-V sound (CS4231)",
    .internal_name = "pc98_wsn_pcm_sound",
    .flags         = DEVICE_CBUS,
    .local         = 1,
    .init          = pc98_wsn_snd_init,
    .close         = pc98_wsn_snd_close,
    .reset         = pc98_wsn_snd_reset,
    .available     = NULL,
    .speed_changed = pc98_wsn_snd_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
