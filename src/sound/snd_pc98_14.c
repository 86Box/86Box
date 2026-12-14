/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * 86Box    NEC PC-9801-14 Music Generator Board (G9VFZ).
 *
 *          The 8255 drives the RI104 and its two envelope DACs. The
 *          independent 8253 supplies the music BIOS with interrupts on
 *          the selected C-BUS line.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pc98_ppi8255.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/pic.h>
#include <86box/pit_exact.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/timer.h>

#include "tms3631/tms3631_stereo.h"

#define PC98_14_TONE_HZ         UINT32_C(1996800)
#define PC98_14_TIMER_HZ        (PC98_14_TONE_HZ / 8)
#define PC98_14_ROM_BYTES       0x4000
#define PC98_14_ROM_PATHS(name) { "roms/sound/pc9801_14/" name, \
                                  "roms/machines/pc9801/" name, \
                                  "roms/pc9801_14/" name, NULL }

static const char *const music_rom[]       = PC98_14_ROM_PATHS("music14.rom");
static const char *const legacy_rom[]      = PC98_14_ROM_PATHS("music.rom");
static const char *const even_rom[]        = PC98_14_ROM_PATHS("vfz02_00.bin");
static const char *const odd_rom[]         = PC98_14_ROM_PATHS("vfz01_00.bin");
static const int         interrupt_lines[] = { 3, 10, 12, 13 }; /* INT0, INT41, INT5, INT6 */

typedef struct pc98_14_t {
    pc98_ppi8255_t ppi;
    pitx_device_t  pit;
    pc_timer_t     clock;
    tms3631        chip;
    tms3631_mix    mix;
    rom_t          bios;

    void      *source;
    const int *sound_clock;
    unsigned   buffer_pos;
    unsigned   buffer_frames;
    uint32_t   sample_rate;
    uint32_t   remainder;

    uint16_t base;
    uint8_t  switches;
    uint8_t  irq_select;
    bool     irq_high;
    uint8_t  mask;
    float    center_gain[2];
    bool     mono;
    float    speaker_volume;
    int32_t  buffer[];
} pc98_14_t;

static void
pc98_14_update(pc98_14_t *dev, unsigned position)
{
    if (position > dev->buffer_frames)
        position = dev->buffer_frames;
    if (position <= dev->buffer_pos)
        return;

    tms3631_render_stereo(&dev->chip, &dev->mix, dev->sample_rate, &dev->remainder,
                          dev->buffer + 2 * dev->buffer_pos, position - dev->buffer_pos);
    dev->buffer_pos = position;
}

static void
pc98_14_mix(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_14_t     *dev    = priv;
    const unsigned frames = len < dev->buffer_frames ? len : dev->buffer_frames;

    pc98_14_update(dev, frames);
    for (unsigned i = 0; i < frames; ++i) {
        int32_t left  = dev->buffer[2 * i];
        int32_t right = dev->buffer[2 * i + 1];
        if (dev->mono)
            left = right = (int32_t) ((float) (left + right) * 0.5f * dev->speaker_volume);
        buffer[2 * i] += left;
        buffer[2 * i + 1] += right;
    }
    dev->buffer_pos = 0;
}

static void
pc98_14_update_gains(pc98_14_t *dev)
{
    /* PA and PB drive the right and left MC1408 envelope DACs, respectively. */
    const float right = dev->ppi.dir_a ? 0.0f : dev->ppi.latch[0] / 255.0f;
    const float left  = dev->ppi.dir_b ? 0.0f : dev->ppi.latch[1] / 255.0f;

    for (unsigned ch = 0; ch < TMS3631_CHANNELS; ++ch) {
        const bool  enabled      = (dev->mask & (1u << ch)) != 0;
        const float routed_left  = ch < 2 ? dev->center_gain[0] : (ch < 5 ? left : 0.0f);
        const float routed_right = ch < 2 ? dev->center_gain[1] : (ch >= 5 ? right : 0.0f);
        dev->mix.channel[ch][0]  = enabled ? routed_left : 0.0f;
        dev->mix.channel[ch][1]  = enabled ? routed_right : 0.0f;
    }
}

static void
pc98_14_ppi_output(void *priv, unsigned port, uint8_t value)
{
    pc98_14_t *dev = priv;
    if (port == 2) {
        /* DATA is PC5:0, WCLK is PC6 and CE is PC7. Only driven outputs
           reach the chip. Mode 0 is the board's normal configuration. */
        const uint8_t upper = dev->ppi.dir_c_upper || dev->ppi.mode_a ? 0 : 0xf0;
        const uint8_t lower = dev->ppi.dir_c_lower ? 0 : dev->ppi.mode_b ? 0x08
                                                                         : 0x0f;
        value &= upper | lower;
        tms3631_set_pins(&dev->chip, (value & 0x80) != 0, (value & 0x40) != 0, value);
    } else {
        pc98_14_update_gains(dev);
    }
}

static void
pc98_14_set_irq(pc98_14_t *dev, bool high)
{
    const uint16_t line = (uint16_t) (1u << interrupt_lines[dev->irq_select]);
    if (high == dev->irq_high)
        return;

    dev->irq_high = high;
    if (high)
        picint(line);
    else
        picintc(line);
}

static uint64_t
pc98_14_timer_period(void)
{
    return (uint64_t) (TIMER_USEC * (1000000.0 / PC98_14_TIMER_HZ));
}

static void
pc98_14_timer_tick(void *priv)
{
    pc98_14_t *dev = priv;
    pitx_tick_channel(&dev->pit, 2);
    pc98_14_set_irq(dev, pitx_get_output(&dev->pit, 2));
    timer_advance_u64(&dev->clock, pc98_14_timer_period());
}

static uint8_t
pc98_14_in(uint16_t port, void *priv)
{
    pc98_14_t     *dev  = priv;
    const uint16_t addr = port & 0x3fff;

    if (addr == 0x008e)
        return dev->switches;
    if (addr >= dev->base && addr <= dev->base + 4)
        return pc98_ppi8255_read(&dev->ppi, (addr - dev->base) >> 1);
    switch (addr - dev->base) {
        case 0x100:
        case 0x102:
            return (uint8_t) ~dev->mask;
        case 0x104:
            return pitx_data_read(&dev->pit, 2);
        case 0x106:
            return (uint8_t) (dev->irq_select << 6);
        default:
            return 0xff;
    }
}

static void
pc98_14_out(uint16_t port, uint8_t value, void *priv)
{
    pc98_14_t *dev    = priv;
    const int  offset = (port & 0x3fff) - dev->base;

    switch (offset) {
        case 0:
        case 2:
        case 4:
        case 6:
            pc98_14_update(dev, (unsigned) SOUND_CLOCK(dev->sound_clock, sound_pos_global));
            pc98_ppi8255_write(&dev->ppi, (unsigned) offset >> 1, value);
            break;
        case 0x100:
        case 0x102:
            pc98_14_update(dev, (unsigned) SOUND_CLOCK(dev->sound_clock, sound_pos_global));
            dev->mask = value;
            pc98_14_update_gains(dev);
            break;
        case 0x104:
            pitx_data_write(&dev->pit, 2, value);
            pc98_14_set_irq(dev, pitx_get_output(&dev->pit, 2));
            if (!timer_is_enabled(&dev->clock))
                timer_set_delay_u64(&dev->clock, pc98_14_timer_period());
            break;
        case 0x106:
            if ((value & 0xc0) == 0x80) {
                pitx_control_write(&dev->pit, value);
                pc98_14_set_irq(dev, pitx_get_output(&dev->pit, 2));
            }
            break;
        default:
            break;
    }
}

static void
pc98_14_map_io(pc98_14_t *dev, bool add)
{
    /* Only the low byte of each word-wide C-BUS slot is wired. A14/A15
       do not participate in decoding. The DIP read stays at 008Eh. */
    for (unsigned alias = 0; alias <= 0xc000; alias += 0x4000) {
        for (unsigned bank = 0; bank <= 0x100; bank += 0x100) {
            for (unsigned reg = 0; reg <= 6; reg += 2) {
                const uint16_t port = (uint16_t) (alias | bank | dev->base | reg);
                if (add)
                    io_sethandler(port, 1, pc98_14_in, NULL, NULL, pc98_14_out, NULL, NULL, dev);
                else
                    io_removehandler(port, 1, pc98_14_in, NULL, NULL, pc98_14_out, NULL, NULL, dev);
            }
        }
        if (dev->base != 0x88) {
            const uint16_t port = (uint16_t) (alias | 0x8e);
            if (add)
                io_sethandler(port, 1, pc98_14_in, NULL, NULL, NULL, NULL, NULL, dev);
            else
                io_removehandler(port, 1, pc98_14_in, NULL, NULL, NULL, NULL, NULL, dev);
        }
    }
}

static void
pc98_14_load_rom(rom_t *bios, uint32_t address)
{
    char even[PC98_ROM_PATH_MAX], odd[PC98_ROM_PATH_MAX];

    const char *const *const linear[] = { music_rom, legacy_rom };
    for (unsigned i = 0; i < sizeof(linear) / sizeof(linear[0]); ++i) {
        if (pc98_rom_find_quiet(linear[i], even, sizeof(even)) && pc98_rom_has_size(even, PC98_14_ROM_BYTES) && !rom_init(bios, even, address, PC98_14_ROM_BYTES, PC98_14_ROM_BYTES - 1, 0, MEM_MAPPING_EXTERNAL))
            return;
    }
    /* D0–D7 is VFZ02; D8–D15 is VFZ01. */
    if (pc98_rom_find_quiet(even_rom, even, sizeof(even)) && pc98_rom_find_quiet(odd_rom, odd, sizeof(odd)) && pc98_rom_has_size(even, PC98_14_ROM_BYTES / 2) && pc98_rom_has_size(odd, PC98_14_ROM_BYTES / 2) && !rom_init_interleaved(bios, even, odd, address, PC98_14_ROM_BYTES, PC98_14_ROM_BYTES - 1, 0, MEM_MAPPING_EXTERNAL))
        return;

    pc98_log("[PC98] PC-9801-14: missing or invalid music BIOS in roms/sound/pc9801_14.\n");
}

static void
pc98_14_reset(void *priv)
{
    pc98_14_t *dev = priv;
    timer_stop(&dev->clock);
    pc98_14_set_irq(dev, false);
    pitx_reset(&dev->pit, PITX_8253);
    pitx_set_gate(&dev->pit, 2, true);
    pc98_ppi8255_reset(&dev->ppi);
    tms3631_reset(&dev->chip);
    dev->mask       = 0;
    dev->remainder  = 0;
    dev->buffer_pos = 0;
    pc98_14_update_gains(dev);
}

static void
pc98_14_speed_changed(void *priv)
{
    pc98_14_t *dev = priv;
    if (timer_is_enabled(&dev->clock))
        timer_on_auto(&dev->clock, 1000000.0 / PC98_14_TIMER_HZ);
}

static float
pc98_14_percent(const char *name)
{
    const int n = device_get_config_int(name);
    return n < 0 ? 0.0f : n > 100 ? 1.0f
                                  : (float) n / 100.0f;
}

static void *
pc98_14_init(const device_t *info)
{
    static const char *const stop_names[] = { "foot16", "foot8", "foot4", "foot2" };
    (void) info;
    const uint32_t rate   = (uint32_t) sound_sample_rate;
    const unsigned frames = rate / 50;
    pc98_14_t     *dev    = calloc(1, sizeof(*dev) + 2 * frames * sizeof(dev->buffer[0]));
    if (!dev)
        return NULL;

    dev->source = sound_source_add_stream(I_NORMAL, pc98_14_mix, dev);
    if (!dev->source) {
        free(dev);
        return NULL;
    }
    dev->sound_clock    = sound_source_get_pos_ptr(dev->source);
    dev->buffer_frames  = frames;
    dev->sample_rate    = rate;
    dev->switches       = (uint8_t) device_get_config_int("switches");
    dev->base           = (uint16_t) (((dev->switches & 0xf0) << 6) | ((dev->switches & 0x0f) << 4) | 8);
    dev->irq_select     = (uint8_t) (device_get_config_int("irq") & 3);
    dev->center_gain[0] = pc98_14_percent("center_left");
    dev->center_gain[1] = pc98_14_percent("center_right");
    dev->speaker_volume = pc98_14_percent("speaker_volume");
    dev->mono           = device_get_config_int("mono") != 0;
    for (unsigned i = 0; i < TMS3631_TAPS; ++i)
        dev->mix.stop[i] = 1500.0f * pc98_14_percent(stop_names[i]);

    const uint32_t rom_address = (uint32_t) device_get_config_hex20("rom_addr");
    if (rom_address >= 0xc0000 && rom_address <= 0xde000 && !(rom_address & 0x1fff))
        pc98_14_load_rom(&dev->bios, rom_address);

    tms3631_init(&dev->chip, TMS3631_RI104, PC98_14_TONE_HZ);
    pc98_ppi8255_init(&dev->ppi, dev, NULL, pc98_14_ppi_output, NULL);
    timer_add(&dev->clock, pc98_14_timer_tick, dev, 0);
    pc98_14_reset(dev);
    pc98_14_map_io(dev, true);
    pc98_log("[PC98] PC-9801-14 at %04Xh/%04Xh, IRQ %d, music BIOS %05Xh\n",
             (unsigned) dev->base, (unsigned) dev->base + 0x100u,
             interrupt_lines[dev->irq_select], dev->bios.rom ? (unsigned) rom_address : 0);
    return dev;
}

static void
pc98_14_close(void *priv)
{
    pc98_14_t *dev = priv;
    pc98_14_map_io(dev, false);
    timer_stop(&dev->clock);
    pc98_14_set_irq(dev, false);
    sound_source_remove(dev->source);
    /* Machine shutdown detaches memory mappings before closing devices. */
    free(dev->bios.rom);
    free(dev);
}

#define PC98_14_VOLUME(key, label, value)                                                \
    {                                                                                    \
        .name = key, .description = label, .type = CONFIG_SPINNER, .default_int = value, \
        .spinner = {.min  = 0,                                                           \
                    .max  = 100,                                                         \
                    .step = 1 }                                                          \
    }

static const device_config_t pc98_14_config[] = {
    { .name = "switches", .description = "I/O address jumper value (2C2)", .type = CONFIG_SPINNER, .default_int = 8, .spinner = { .min = 0, .max = 255, .step = 1 } },
    { .name = "irq", .description = "Interrupt level (1L1)", .type = CONFIG_SELECTION, .default_int = 3, .selection = { { .description = "INT0 (IRQ 3)", .value = 0 }, { .description = "INT41 (IRQ 10)", .value = 1 }, { .description = "INT5 (IRQ 12)", .value = 2 }, { .description = "INT6 (IRQ 13)", .value = 3 }, { .description = "" } } },
    { .name = "rom_addr", .description = "Music BIOS address", .type = CONFIG_HEX20, .default_int = 0xcc000, .selection = { { .description = "C0000H", .value = 0xc0000 }, { .description = "C2000H", .value = 0xc2000 }, { .description = "C4000H", .value = 0xc4000 }, { .description = "C6000H", .value = 0xc6000 }, { .description = "C8000H", .value = 0xc8000 }, { .description = "CA000H", .value = 0xca000 }, { .description = "CC000H", .value = 0xcc000 }, { .description = "CE000H", .value = 0xce000 }, { .description = "D0000H", .value = 0xd0000 }, { .description = "D2000H", .value = 0xd2000 }, { .description = "D4000H", .value = 0xd4000 }, { .description = "D6000H", .value = 0xd6000 }, { .description = "D8000H", .value = 0xd8000 }, { .description = "DA000H", .value = 0xda000 }, { .description = "DC000H", .value = 0xdc000 }, { .description = "DE000H", .value = 0xde000 }, { .description = "Disabled", .value = 0 }, { .description = "" } } },
    PC98_14_VOLUME("foot16", "16-foot stop", 100),
    PC98_14_VOLUME("foot8", "8-foot stop", 65),
    PC98_14_VOLUME("foot4", "4-foot stop", 40),
    PC98_14_VOLUME("foot2", "2-foot stop", 25),
    PC98_14_VOLUME("center_left", "Channels 1–2 left trim", 100),
    PC98_14_VOLUME("center_right", "Channels 1–2 right trim", 100),
    { .name = "mono", .description = "Use onboard mono speaker", .type = CONFIG_BINARY },
    PC98_14_VOLUME("speaker_volume", "Onboard speaker volume", 100),
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t pc98_14_device = {
    .name          = "NEC PC-9801-14 Music Generator",
    .internal_name = "pc98_14",
    .flags         = DEVICE_CBUS,
    .init          = pc98_14_init,
    .close         = pc98_14_close,
    .reset         = pc98_14_reset,
    .speed_changed = pc98_14_speed_changed,
    .config        = pc98_14_config
};
