/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-98 built-in PCM sound of the PC-9801BX4 / PC-9821Xe10
 *          board: a CS4231 Windows Sound System codec behind NEC's port
 *          decoder.  SETUP calls it "Sound" (サウンド), with its interrupt
 *          and the microphone volume; it has no FM part.
 *
 *          The decoder, as the firmware programs it (ITF F800:293B-2A71,
 *          table at F800:2A8D) and NP2kai models it (cbus/cs4231io.c,
 *          csctrl_oc24/oc2b/oc2d, its "Mate-X PCM"):
 *
 *            0C24h  control: bits 3-0 pick an address slot; with bits 6-5
 *                   both set, 0C2Bh/0C2Dh write the slot's port address
 *                   (low/high byte); bit 7 enables the decoder.  Slot 0 is
 *                   the codec (0F40h), slot 1 the sound ID (A460h), slot 2
 *                   the codec's second register block (0F48h).
 *            0C2Bh/0C2Dh  the selected slot's address, low/high byte.
 *
 *          The ITF writes the three slots with 0C24h = E2h, E1h, E0h, probes
 *          the codec, and leaves 0C24h at C2h/C1h/C0h when the setting is on
 *          or 42h/41h/40h when it is off.  On a real PC-9821Xe10 (the MiSTer
 *          PC-9821 core, github.com/doublej472/MiSTer_PC9821,
 *          docs/bios-setup.md "The built-in sound") the codec then answers
 *          at 0F40h-0F48h (20 FF FF 04 13 08 CC 7F A2), A460h reads 73h and
 *          0C24h DCh with the setting on; with it off 0F40h-0F4Fh float,
 *          A460h is the PC-9801-86 board's and 0C24h reads 5Ch, 0C2Bh/0C2Dh
 *          40h/0Fh.  So bit 7 gates the decoder and 0C24h reads back with
 *          bits 4-2 set.
 *
 *          The codec block at the slot 0 address:
 *            +0  configuration: bits 5-3 interrupt (1 INT0, 2 INT1, 3 INT41,
 *                4 INT5), bits 2-0 DMA channel (1, 2, 3 = DMA 0, 1, 3)
 *            +1, +2  float
 *            +3  a register the ITF writes 04h to (read back)
 *            +4..+7  the CS4231 index, data, status and PIO registers
 *          At the slot 2 address the codec reads A2h, the CS4231A's
 *          version, and takes the ITF's 02h.
 *
 *          A PC-9801-86 board fitted at the same time answers A460h only
 *          while this decoder does not: the Xe10 reads 73h there with the
 *          setting on and the -86 board's ID with it off.  The -86 board
 *          asks pc98_pcm_internal_claims_port() before answering a read.
 *          How the real board keeps the -86 board off the bus is not known,
 *          so its writes to A460h still reach the -86 board.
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
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/snd_ad1848.h>
#include <86box/filters.h>
#include <86box/plat_unused.h>

#define PC98_PCM_SLOT_CODEC 0
#define PC98_PCM_SLOT_ID    1
#define PC98_PCM_SLOT_EXT   2
#define PC98_PCM_SLOTS      16

#define PC98_PCM_CTRL_ENABLE 0x80u
#define PC98_PCM_CTRL_WRITE  0x60u /* both bits: 0C2Bh/0C2Dh write the slot */

typedef struct pc98_pcm_t {
    ad1848_t ad1848;

    uint8_t  ctrl;                  /* 0C24h */
    uint16_t slot[PC98_PCM_SLOTS];  /* port addresses */
    uint16_t mapped[3];             /* addresses with handlers, 0 = none */
    uint8_t  config;                /* codec +0 */
    uint8_t  reg3;                  /* codec +3 */
    uint8_t  ext;                   /* slot 2 */
    uint8_t  id;                    /* slot 1 */

    void *src_snd; /* sound source of the codec stream */
} pc98_pcm_t;

/* Codec +0 bits 5-3 and 2-0 (NP2kai cs4231irq/cs4231dma; its table gives
   INT1 as IRQ 6, which its own reset code and NEC's INT1 = IRQ 5 contradict). */
static const int pc98_pcm_irq[8] = { -1, 3, 5, 10, 12, -1, -1, -1 };
static const int pc98_pcm_dma[8] = { -1, 0, 1, 3, -1, 0, 1, 3 };

/* The board has one of these; the -86 board asks it about A460h. */
static pc98_pcm_t *pc98_pcm_instance;

static int
pc98_pcm_enabled(const pc98_pcm_t *dev)
{
    return (dev->ctrl & PC98_PCM_CTRL_ENABLE) != 0;
}

/* Whether the built-in sound's ID register currently answers at port. */
int
pc98_pcm_internal_claims_port(uint16_t port)
{
    const pc98_pcm_t *dev = pc98_pcm_instance;

    return dev && pc98_pcm_enabled(dev) && (dev->mapped[PC98_PCM_SLOT_ID] == port);
}

static void
pc98_pcm_apply_config(pc98_pcm_t *dev)
{
    const int irq = pc98_pcm_irq[(dev->config >> 3) & 7];
    const int dma = pc98_pcm_dma[dev->config & 7];

    /* With no interrupt selected the codec's line goes nowhere: park it on
       IRQ 15, which the PC-98 leaves masked, rather than IRQ 0 (the timer).
       With no DMA channel, channel 4 is the cascade, which never has data. */
    ad1848_setirq(&dev->ad1848, (irq < 0) ? 15 : irq);
    ad1848_setdma(&dev->ad1848, (dma < 0) ? 4 : dma);
}

static uint8_t
pc98_pcm_codec_in(uint16_t port, void *priv)
{
    pc98_pcm_t    *dev = (pc98_pcm_t *) priv;
    const unsigned off = (unsigned) (port - dev->mapped[PC98_PCM_SLOT_CODEC]);

    if (!pc98_pcm_enabled(dev))
        return 0xff;
    switch (off) {
        case 0:
            return dev->config;
        case 3:
            return dev->reg3;
        case 4:
        case 5:
        case 6:
        case 7:
            return ad1848_read((uint16_t) (off - 4), &dev->ad1848);
        default:
            return 0xff;
    }
}

static void
pc98_pcm_codec_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_pcm_t    *dev = (pc98_pcm_t *) priv;
    const unsigned off = (unsigned) (port - dev->mapped[PC98_PCM_SLOT_CODEC]);

    if (!pc98_pcm_enabled(dev))
        return;
    switch (off) {
        case 0:
            dev->config = val & 0x3fu;
            pc98_pcm_apply_config(dev);
            break;
        case 3:
            dev->reg3 = val;
            break;
        case 4:
        case 5:
        case 6:
        case 7:
            ad1848_write((uint16_t) (off - 4), val, &dev->ad1848);
            break;
        default:
            break;
    }
}

static uint8_t
pc98_pcm_ext_in(UNUSED(uint16_t port), void *priv)
{
    const pc98_pcm_t *dev = (const pc98_pcm_t *) priv;
    return pc98_pcm_enabled(dev) ? 0xa2 : 0xff;
}

static void
pc98_pcm_ext_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc98_pcm_t *dev = (pc98_pcm_t *) priv;
    if (pc98_pcm_enabled(dev))
        dev->ext = val;
}

static uint8_t
pc98_pcm_id_in(UNUSED(uint16_t port), void *priv)
{
    const pc98_pcm_t *dev = (const pc98_pcm_t *) priv;
    return pc98_pcm_enabled(dev) ? dev->id : 0xff;
}

static void
pc98_pcm_id_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc98_pcm_t *dev = (pc98_pcm_t *) priv;
    if (pc98_pcm_enabled(dev))
        dev->id = val;
}

/* Move a slot's handlers to its current address. */
static void
pc98_pcm_map(pc98_pcm_t *dev, unsigned slot)
{
    static const uint16_t span[3] = { 8, 1, 1 };
    const uint16_t        addr    = dev->slot[slot];

    if (slot > PC98_PCM_SLOT_EXT || dev->mapped[slot] == addr)
        return;
    if (dev->mapped[slot]) {
        switch (slot) {
            case PC98_PCM_SLOT_CODEC:
                io_removehandler(dev->mapped[slot], span[slot], pc98_pcm_codec_in, NULL, NULL, pc98_pcm_codec_out, NULL, NULL, dev);
                break;
            case PC98_PCM_SLOT_ID:
                io_removehandler(dev->mapped[slot], span[slot], pc98_pcm_id_in, NULL, NULL, pc98_pcm_id_out, NULL, NULL, dev);
                break;
            default:
                io_removehandler(dev->mapped[slot], span[slot], pc98_pcm_ext_in, NULL, NULL, pc98_pcm_ext_out, NULL, NULL, dev);
                break;
        }
    }
    dev->mapped[slot] = addr;
    if (!addr)
        return;
    switch (slot) {
        case PC98_PCM_SLOT_CODEC:
            io_sethandler(addr, span[slot], pc98_pcm_codec_in, NULL, NULL, pc98_pcm_codec_out, NULL, NULL, dev);
            break;
        case PC98_PCM_SLOT_ID:
            io_sethandler(addr, span[slot], pc98_pcm_id_in, NULL, NULL, pc98_pcm_id_out, NULL, NULL, dev);
            break;
        default:
            io_sethandler(addr, span[slot], pc98_pcm_ext_in, NULL, NULL, pc98_pcm_ext_out, NULL, NULL, dev);
            break;
    }
}

static uint8_t
pc98_pcm_ctrl_in(uint16_t port, void *priv)
{
    const pc98_pcm_t *dev  = (const pc98_pcm_t *) priv;
    const uint16_t    addr = dev->slot[dev->ctrl & 0x0fu];

    switch (port) {
        case 0x0c24:
            return dev->ctrl | 0x1cu;
        case 0x0c2b:
            return (uint8_t) addr;
        default:
            return (uint8_t) (addr >> 8);
    }
}

static void
pc98_pcm_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_pcm_t    *dev  = (pc98_pcm_t *) priv;
    const unsigned slot = dev->ctrl & 0x0fu;

    if (port == 0x0c24) {
        dev->ctrl = val;
        return;
    }
    if ((dev->ctrl & PC98_PCM_CTRL_WRITE) != PC98_PCM_CTRL_WRITE)
        return;
    if (port == 0x0c2b)
        dev->slot[slot] = (uint16_t) ((dev->slot[slot] & 0xff00u) | val);
    else
        dev->slot[slot] = (uint16_t) ((dev->slot[slot] & 0x00ffu) | ((uint16_t) val << 8));
    pc98_pcm_map(dev, slot);
}

static void
pc98_pcm_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_pcm_t *dev = (pc98_pcm_t *) priv;

    ad1848_update(&dev->ad1848);
    for (int c = 0; c < len * 2; c += 2) {
        buffer[c] += (int32_t) low_fir_ad1848(0, (double) dev->ad1848.buffer[c]);
        buffer[c + 1] += (int32_t) low_fir_ad1848(1, (double) dev->ad1848.buffer[c + 1]);
    }
    dev->ad1848.pos = 0;
}

/* Power-on: decoder off at the default addresses, no interrupt or DMA. */
static void
pc98_pcm_reset(void *priv)
{
    pc98_pcm_t *dev = (pc98_pcm_t *) priv;

    dev->ctrl                       = 0x00;
    dev->config                     = 0x00;
    dev->reg3                       = 0x00;
    dev->ext                        = 0x00;
    dev->id                         = 0x73;
    memset(dev->slot, 0, sizeof(dev->slot));
    dev->slot[PC98_PCM_SLOT_CODEC] = 0x0f40;
    dev->slot[PC98_PCM_SLOT_ID]    = 0xa460;
    dev->slot[PC98_PCM_SLOT_EXT]   = 0x0f48;
    for (unsigned s = 0; s <= PC98_PCM_SLOT_EXT; s++)
        pc98_pcm_map(dev, s);
    pc98_pcm_apply_config(dev);
}

static void *
pc98_pcm_init(UNUSED(const device_t *info))
{
    pc98_pcm_t *dev = (pc98_pcm_t *) calloc(1, sizeof(pc98_pcm_t));
    if (!dev)
        return NULL;

    ad1848_init(&dev->ad1848, AD1848_TYPE_CS4231);
    io_sethandler(0x0c24, 1, pc98_pcm_ctrl_in, NULL, NULL, pc98_pcm_ctrl_out, NULL, NULL, dev);
    io_sethandler(0x0c2b, 1, pc98_pcm_ctrl_in, NULL, NULL, pc98_pcm_ctrl_out, NULL, NULL, dev);
    io_sethandler(0x0c2d, 1, pc98_pcm_ctrl_in, NULL, NULL, pc98_pcm_ctrl_out, NULL, NULL, dev);
    pc98_pcm_reset(dev);

    dev->src_snd = sound_source_add_stream(I_NORMAL, pc98_pcm_get_buffer, dev);
    sound_source_set_label(dev->src_snd, "PC-98 built-in PCM");
    dev->ad1848.clock = sound_source_get_pos_ptr(dev->src_snd);
    ad1848_set_source(&dev->ad1848, dev->src_snd);

    pc98_pcm_instance = dev;
    return dev;
}

static void
pc98_pcm_close(void *priv)
{
    pc98_pcm_t *dev = (pc98_pcm_t *) priv;

    if (pc98_pcm_instance == dev)
        pc98_pcm_instance = NULL;
    for (unsigned s = 0; s <= PC98_PCM_SLOT_EXT; s++) {
        dev->slot[s] = 0;
        pc98_pcm_map(dev, s);
    }
    io_removehandler(0x0c24, 1, pc98_pcm_ctrl_in, NULL, NULL, pc98_pcm_ctrl_out, NULL, NULL, dev);
    io_removehandler(0x0c2b, 1, pc98_pcm_ctrl_in, NULL, NULL, pc98_pcm_ctrl_out, NULL, NULL, dev);
    io_removehandler(0x0c2d, 1, pc98_pcm_ctrl_in, NULL, NULL, pc98_pcm_ctrl_out, NULL, NULL, dev);
    sound_source_remove(dev->src_snd);
    free(dev);
}

static void
pc98_pcm_speed_changed(void *priv)
{
    pc98_pcm_t *dev = (pc98_pcm_t *) priv;
    ad1848_speed_changed(&dev->ad1848);
}

const device_t pc98_pcm_internal_device = {
    .name          = "NEC PC-98 built-in PCM (CS4231)",
    .internal_name = "pc98_pcm_internal",
    .flags         = DEVICE_ONBOARD | DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_pcm_init,
    .close         = pc98_pcm_close,
    .reset         = pc98_pcm_reset,
    .available     = NULL,
    .speed_changed = pc98_pcm_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
