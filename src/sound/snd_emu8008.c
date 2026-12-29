/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Creative Sound Blaster AWE64D (EMU8008) PCI audio controller
 *          implementation, reverse-engineered from EMU8008.VXD (Rev 1.06.000).
 *
 *          PCI IDs:
 *            VEN_1102 & DEV_0003 & SUBSYS_00101102 (CT4600 AWE64D)
 *            VEN_1102 & DEV_0003 & SUBSYS_00301102 (CT4650 AWE64D)
 *            VEN_1102 & DEV_0003 & SUBSYS_00311102 (CT4655 AWE64D)
 *
 *          BAR0 (32 I/O ports):
 *            +0x00..+0x0C : EMU8008 Data0..Data6 (Banks 0..6, 16/32-bit)
 *            +0x0E        : EMU8008 Pointer / Index (8-bit, Bank 7)
 *            +0x10        : Interrupt Status / W1C Ack (32-bit, Bank 12)
 *            +0x14..+0x15 : MPU-401 UART Data (+0x14) / Status+Cmd (+0x15)
 *            +0x16        : AC97 / Codec Access Latch (written 0 before index)
 *            +0x18        : Interrupt Enable / Control (16-bit, Bank 11)
 *            +0x1C        : AC97 / Codec Data (16-bit)
 *            +0x1E        : AC97 / Codec Index (8-bit)
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2026 Jasmine Iwanek.
 */
#ifdef ENABLE_EMU8008_LOG
#include <stdarg.h>
#endif
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/gameport.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/snd_ac97.h>
#include <86box/snd_emu8k.h>
#include <86box/snd_mpu401.h>
#include <86box/snd_sb.h>
#include <86box/log.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_EMU8008_LOG
int emu8008_do_log = ENABLE_EMU8008_LOG;

static void
emu8008_log(void *priv, const char *fmt, ...)
{
    if (emu8008_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define emu8008_log(priv, fmt, ...)
#endif

/* PCI Identification */
#define EMU8008_PCI_VENDOR          0x1102
#define EMU8008_PCI_DEVICE          0x0003
#define EMU8008_SUBSYS_CT4600       0x0010
#define EMU8008_SUBSYS_CT4650       0x0030
#define EMU8008_SUBSYS_CT4655       0x0031

/* BAR0 I/O Space Size */
#define EMU8008_IO_SIZE             0x20

/* Legacy configuration (PCI 40h-43h, as one dword), from EMU8008.VXD and EMU8008.SYS:
     40h bit 0:    Sound Blaster enable
     40h bit 1:    AdLib enable
     40h bit 2:    Joystick enable
     40h bit 3:    MPU-401 enable
     40h bit 5:    cleared by both drivers, unknown
     40h bits 7-6: Sound Blaster DMA channel
     41h bits 1-0: Sound Blaster IRQ (5, 7, 9, 10)
     41h bit 6:    set by both drivers with the IRQ, unknown
     41h bit 7:    legacy disable (set while no legacy device is started)
     42h bits 1-0: Sound Blaster address (220h + 20h * n)
     42h bits 3-2: MPU-401 address (300h + 10h * n)
     42h bits 5-4: AdLib address (388h + 4 * n)
     43h bits 3-0: Joystick address (200h + n)
     43h bit 7:    set by both drivers with the IRQ, unknown
   The legacy DMA and IRQ reach the chipset as PC/PCI DMA and serial IRQ. */
#define EMU8008_LEG_SB_EN           0x00000001u
#define EMU8008_LEG_ADLIB_EN        0x00000002u
#define EMU8008_LEG_JOY_EN          0x00000004u
#define EMU8008_LEG_MPU_EN          0x00000008u
#define EMU8008_LEG_DMA_SHIFT       6
#define EMU8008_LEG_IRQ_SHIFT       8
#define EMU8008_LEG_DISABLE         0x00008000u
#define EMU8008_LEG_SB_SHIFT        16
#define EMU8008_LEG_MPU_SHIFT       18
#define EMU8008_LEG_ADLIB_SHIFT     20
#define EMU8008_LEG_JOY_SHIFT       24
/* What the drivers program for 220h, IRQ 5, DMA 1, 330h, 388h and 200h. */
#define EMU8008_LEG_DEFAULT         0x800C404Fu

/* Interrupt Status bits (IOBase + 0x10, 32-bit W1C) */
#define EMU8008_INT_BIT23           0x00800000u /* Callback +0x3E724 */
#define EMU8008_INT_BIT22_20        0x00700000u /* Callback +0x3E728 */
#define EMU8008_INT_ADC_HALF        0x00010000u
#define EMU8008_INT_ADC_FULL        0x00020000u
#define EMU8008_INT_ADC_MASK        (EMU8008_INT_ADC_HALF | EMU8008_INT_ADC_FULL)
#define EMU8008_INT_BIT9            0x00000200u /* Callback +0x3E73C */
#define EMU8008_INT_MPU_RX          0x00000100u /* Callback +0x3E734 (MPU-401) */
#define EMU8008_INT_BIT7            0x00000080u /* Callback +0x3E738 */
#define EMU8008_INT_WAV_MASK        0x0000005Fu /* Callback +0x3E730 */
#define EMU8008_INT_VOICE_LOOP      0x00000040u

/* Interrupt Enable bits (IOBase + 0x18, 16-bit R/W) */
#define EMU8008_INTE_BIT23          0x1000u
#define EMU8008_INTE_BIT22_20       0x0E00u
#define EMU8008_INTE_ADC            0x0080u
#define EMU8008_INTE_BIT9           0x0004u
#define EMU8008_INTE_MPU_RX         0x0002u
#define EMU8008_INTE_BIT7           0x0001u

/* Wave Capture (Bank 0, Reg 0x01) field masks */
#define EMU8008_CAP_CONTROL        0x01
#define EMU8008_CAP_PAGE_MASK       0xFFFFF000u
#define EMU8008_CAP_MODE_MASK       0x0300u
#define EMU8008_CAP_MONO            0x0100u
#define EMU8008_CAP_STEREO          0x0300u
#define EMU8008_CAP_RATE_MASK       0x00E0u
#define EMU8008_CAP_RATE_SHIFT      5
#define EMU8008_CAP_SIZE_MASK       0x001Fu
#define EMU8008_CAP_INPUT_FRAMES    4096

static const uint32_t emu8008_cap_rates[8] = {
    48000, 44100, 32000, 24000, 22050, 16000, 11025, 8000
};

#define EMU8008_SAMPLE_PAGE_MASK     0x1FFFu
#define EMU8008_PAGE_TABLE           0x00
#define EMU8008_LOOP_IRQ_ENABLE      0xE0
#define EMU8008_LOOP_START_MASK      0xE4
#define EMU8008_LOOP_END_MASK        0xE5
#define EMU8008_LOOP_PENDING         0xE6
#define EMU8008_LOOP_END_PENDING     0xE7

typedef struct emu8008_t {
    uint8_t  pci_slot;
    uint8_t  irq_state;
    uint16_t subsys_id;
    uint16_t io_base;
    uint8_t  pci_conf[256];

    /* Core Interrupt & Clock state */
    uint32_t int_status;        /* IOBase + 0x10 */
    uint16_t int_enable;        /* IOBase + 0x18 */
    uint16_t sample_clock;      /* 48 kHz sample counter (Bank 5, Reg 0x3B) */
    uint16_t chip_id_reg;       /* Reg 0xE0 low bits (must satisfy & 0x0C == 0x0C) */

    /* EMU8000/EMU8008 indexed register state */
    uint8_t  ptr_reg;           /* IOBase + 0x0E */
    uint32_t bank0_regs[256];   /* Bank 0 (Data0) 32-bit registers */
    uint16_t bank4_regs[256];   /* Bank 4 (Data4) 16-bit registers */
    uint16_t bank5_regs[256];   /* Bank 5 (Data5) 16-bit registers */

    /* At +08h only dword indices 00h–1Fh address the voice cursor. */
    uint32_t bank4_dwords[256 - EMU8K_VOICE_COUNT];
    uint32_t active_voices;
    uint32_t loop_irq_queue;
    int                 playback_pos;
    int32_t             playback_frame[2];
    emu8k_effect_sends_t effect_frame;
    int32_t             playback_buffer[WTBUFLEN * 2];
    int                 playback_gain[2];

    /* Wave Capture / ADC DMA state (Bank 0, Reg 0x01) */
    uint32_t cap_rate;
    uint32_t cap_size;
    uint32_t cap_buf_pos;
    uint32_t cap_phase;
    uint8_t  cap_channels;
    uint8_t  cap_active;

    /* Host samples arrive in blocks and are consumed by the emulated ADC clock. */
    int16_t  cap_input[EMU8008_CAP_INPUT_FRAMES][3]; /* line L/R, then the microphone (the host's input, mono) */
    uint32_t cap_input_read;
    uint32_t cap_input_write;
    uint32_t cap_input_rate;
    uint32_t cap_input_phase;
    uint8_t  cap_input_ready;
    uint8_t  cap_source[2];
    double   cap_gain[2];
    int      cap_mic_boost;

    /* AC97 / Codec Mixer state (IOBase + 0x16/0x1C/0x1E) */
    uint8_t  ac97_latch;
    uint8_t  ac97_index;
    uint16_t codec_ext_regs[3]; /* 0xEB..0xED redirected to Bank 0 0x01EB..0x01ED */
    ac97_codec_t *ac97_codec;

    /* Sub-devices */
    emu8k_t  *emu8k;
    void     *src_wt;
    mpu_t    *mpu;
    sb_t     *sb_legacy;
    void     *gameport;

    /* 48 kHz sample clock timer */
    pc_timer_t clock_timer;

    void    *log;
} emu8008_t;

static void
emu8008_update_irq(emu8008_t *dev)
{
    int assert_irq = 0;

    if ((dev->int_status & EMU8008_INT_BIT23) && (dev->int_enable & EMU8008_INTE_BIT23))
        assert_irq = 1;
    if ((dev->int_status & EMU8008_INT_BIT22_20) && (dev->int_enable & EMU8008_INTE_BIT22_20))
        assert_irq = 1;
    if ((dev->int_status & EMU8008_INT_ADC_MASK) && (dev->int_enable & EMU8008_INTE_ADC))
        assert_irq = 1;
    if ((dev->int_status & EMU8008_INT_MPU_RX) && (dev->int_enable & EMU8008_INTE_MPU_RX))
        assert_irq = 1;
    if ((dev->int_status & EMU8008_INT_BIT9) && (dev->int_enable & EMU8008_INTE_BIT9))
        assert_irq = 1;
    if ((dev->int_status & EMU8008_INT_BIT7) && (dev->int_enable & EMU8008_INTE_BIT7))
        assert_irq = 1;
    if (dev->int_status & EMU8008_INT_WAV_MASK)
        assert_irq = 1;

    if (assert_irq && !dev->irq_state) {
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    } else if (!assert_irq && dev->irq_state) {
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    }
}

static void
emu8008_mpu_irq(void *priv, int state)
{
    emu8008_t *dev = (emu8008_t *) priv;

    if (state)
        dev->int_status |= EMU8008_INT_MPU_RX;
    else
        dev->int_status &= ~EMU8008_INT_MPU_RX;

    emu8008_update_irq(dev);
}

/* --- Wave Capture --- */

static void
emu8008_put_buffer(int16_t *host, int16_t *line, int len, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;

    if (!dev->cap_active)
        return;

    const int      host_rate = sound_backend_input_get_rate();
    const uint32_t rate      = (host_rate > 0) ? host_rate : SOUND_FREQ;

    if (dev->cap_input_rate != rate) {
        dev->cap_input_rate  = rate;
        dev->cap_input_read  = dev->cap_input_write;
        dev->cap_input_phase = 0;
        dev->cap_input_ready = 0;
    }

    for (int i = 0; i < len; i++) {
        const uint32_t pos    = dev->cap_input_write++ % EMU8008_CAP_INPUT_FRAMES;
        dev->cap_input[pos][0] = line[i * 2];
        dev->cap_input[pos][1] = line[i * 2 + 1];
        dev->cap_input[pos][2] = (int16_t) (((int32_t) host[i * 2] + host[i * 2 + 1]) / 2);
    }
    if (dev->cap_input_write - dev->cap_input_read > EMU8008_CAP_INPUT_FRAMES) {
        dev->cap_input_read  = dev->cap_input_write - rate / 25;
        dev->cap_input_phase = 0;
    }
}

static void
emu8008_record_host_frame(emu8008_t *dev, int *left, int *right, int *mic)
{
    const uint32_t available = dev->cap_input_write - dev->cap_input_read;
    const uint32_t phase     = dev->cap_input_phase + dev->cap_input_rate;
    const uint32_t advance   = phase / dev->cap_rate;

    *left = *right = *mic = 0;
    /* Prime for two host blocks so capture continues between callbacks. */
    if (available >= dev->cap_input_rate / 25)
        dev->cap_input_ready = 1;
    if (!dev->cap_input_ready || available < 2 || available < advance) {
        dev->cap_input_ready = 0;
        return;
    }

    const int16_t *a        = dev->cap_input[dev->cap_input_read % EMU8008_CAP_INPUT_FRAMES];
    const int16_t *b        = dev->cap_input[(dev->cap_input_read + 1) % EMU8008_CAP_INPUT_FRAMES];
    const int64_t  fraction = dev->cap_input_phase;

    *left  = a[0] + (int) ((b[0] - a[0]) * fraction / dev->cap_rate);
    *right = a[1] + (int) ((b[1] - a[1]) * fraction / dev->cap_rate);
    *mic   = a[2] + (int) ((b[2] - a[2]) * fraction / dev->cap_rate);
    dev->cap_input_read += advance;
    dev->cap_input_phase = phase % dev->cap_rate;
}

static void
emu8008_update_record_gain(emu8008_t *dev)
{
    if (!dev->ac97_codec)
        return;

    const uint16_t select = ac97_codec_readw(dev->ac97_codec, 0x1a);
    const uint16_t gain   = ac97_codec_readw(dev->ac97_codec, 0x1c);
    const int      muted  = (gain & AC97_MUTE) || (ac97_codec_readw(dev->ac97_codec, 0x26) & 0x0100);

    dev->cap_source[0] = (select >> 8) & 7;
    dev->cap_source[1] = select & 7;
    /* The record gain register uses 1.5 dB steps. */
    dev->cap_gain[0]   = muted ? 0.0 : pow(10.0, ((gain >> 8) & 15) * (1.5 / 20.0));
    dev->cap_gain[1]   = muted ? 0.0 : pow(10.0, (gain & 15) * (1.5 / 20.0));
    dev->cap_mic_boost = (ac97_codec_readw(dev->ac97_codec, 0x0e) & 0x0040) ? 10 : 1;
}

static void
emu8008_capture_frame(emu8008_t *dev)
{
    const unsigned channels = dev->cap_channels;
    uint8_t        frame[4];
    int            input[2];
    int            mic;

    /* Line In is the devices cabled to it, the microphone the host's input. */
    emu8008_record_host_frame(dev, &input[0], &input[1], &mic);
    mic *= dev->cap_mic_boost;
    for (unsigned c = 0; c < channels; c++) {
        int sample = 0;
        if (dev->cap_source[c] == 0)      /* Microphone */
            sample = mic;
        else if (dev->cap_source[c] == 4) /* Line In */
            sample = input[c];
        sample = (int) (sample * dev->cap_gain[c]);
        if (sample < INT16_MIN)
            sample = INT16_MIN;
        else if (sample > INT16_MAX)
            sample = INT16_MAX;
        const uint16_t pcm = (uint16_t) sample;
        frame[c * 2]     = (uint8_t) pcm;
        frame[c * 2 + 1] = pcm >> 8;
    }

    const uint32_t addr = dev->bank0_regs[EMU8008_CAP_CONTROL] & EMU8008_CAP_PAGE_MASK;
    dma_bm_write(addr + dev->cap_buf_pos, frame, channels * 2, 2);
    dev->cap_buf_pos += channels * 2;

    if (dev->cap_buf_pos == dev->cap_size) {
        dev->cap_buf_pos = 0;
        dev->int_status |= EMU8008_INT_ADC_FULL;
        emu8008_update_irq(dev);
    } else if (dev->cap_buf_pos == dev->cap_size / 2) {
        dev->int_status |= EMU8008_INT_ADC_HALF;
        emu8008_update_irq(dev);
    }
}

static void
emu8008_capture_enable(emu8008_t *dev, int enable)
{
    if (enable && !dev->cap_active) {
        dev->cap_active      = 1;
        dev->cap_buf_pos     = 0;
        dev->cap_phase       = 0;
        dev->cap_input_read  = dev->cap_input_write;
        dev->cap_input_phase = 0;
        dev->cap_input_ready = 0;
        sound_in_start_input();
    } else if (!enable && dev->cap_active) {
        dev->cap_active = 0;
        sound_in_stop_input();
    }
}

static void
emu8008_capture_update(emu8008_t *dev)
{
    const uint32_t mode = dev->bank0_regs[EMU8008_CAP_CONTROL] & EMU8008_CAP_MODE_MASK;
    emu8008_capture_enable(dev, (mode == EMU8008_CAP_MONO || mode == EMU8008_CAP_STEREO)
                                && (dev->pci_conf[0x04] & PCI_COMMAND_L_BM));
}

static void
emu8008_capture_control(emu8008_t *dev, uint32_t val)
{
    /* The VxD programs the ring length per channel. Codes 1–4 select
       384, 448, 512 and 640 bytes. Every four codes double those lengths. */
    static const uint16_t sizes[] = { 320, 384, 448, 512 };
    const unsigned size    = val & EMU8008_CAP_SIZE_MASK;
    const uint32_t changed  = dev->bank0_regs[EMU8008_CAP_CONTROL] ^ val;

    dev->bank0_regs[EMU8008_CAP_CONTROL] = val;
    dev->cap_channels = ((val & EMU8008_CAP_MODE_MASK) == EMU8008_CAP_STEREO) ? 2 : 1;
    dev->cap_size     = (sizes[size & 3] << (size >> 2)) * dev->cap_channels;
    dev->cap_rate     = emu8008_cap_rates[(val & EMU8008_CAP_RATE_MASK) >> EMU8008_CAP_RATE_SHIFT];
    if (changed & (EMU8008_CAP_PAGE_MASK | EMU8008_CAP_SIZE_MASK | EMU8008_CAP_MODE_MASK))
        dev->cap_buf_pos = 0;
    if (changed & EMU8008_CAP_RATE_MASK) {
        dev->cap_phase       = 0;
        dev->cap_input_phase = 0;
    }
    emu8008_capture_update(dev);
}

static inline int32_t
emu8008_scale_playback(int32_t sample, int gain)
{
    return (int32_t) (((int64_t) sample * gain) >> 15);
}

static void
emu8008_playback_fill(emu8008_t *dev, int pos)
{
    for (; dev->playback_pos < pos; dev->playback_pos++) {
        dev->playback_buffer[dev->playback_pos * 2]     = dev->playback_frame[0];
        dev->playback_buffer[dev->playback_pos * 2 + 1] = dev->playback_frame[1];
        dev->emu8k->reverb_in_buffer[dev->playback_pos]  = dev->effect_frame.reverb;
        dev->emu8k->chorus_in_buffer[dev->playback_pos]  = dev->effect_frame.chorus;
    }
}

/* Clock the shared effects at the wavetable rate. Flush the old sends and
   returns before an indexed register write or a codec gain change. */
static void
emu8008_update_audio(emu8008_t *dev)
{
    const int pos = dev->emu8k->pos;
    emu8008_playback_fill(dev, SOUND_CLOCK(dev->emu8k->clock, wavetable_pos_global));
    emu8k_update(dev->emu8k);
    for (int i = pos * 2; i < dev->emu8k->pos * 2; i++)
        dev->playback_buffer[i] += emu8008_scale_playback(dev->emu8k->buffer[i],
                                                       dev->playback_gain[i & 1]);
}

static void
emu8008_voice_enable(emu8008_t *dev, unsigned voice)
{
    const emu8k_voice_t *v = &dev->emu8k->voice[voice];
    if (v->cpf_curr_pitch && DCYSUSV_GENERATOR_ENGINE_ON(v->dcysusv))
        dev->active_voices |= 1u << voice;
    else
        dev->active_voices &= ~(1u << voice);
}

static void
emu8008_playback_irq(emu8008_t *dev)
{
    if ((dev->int_status & EMU8008_INT_VOICE_LOOP) || !dev->loop_irq_queue)
        return;

    unsigned voice = 0;
    while (!(dev->loop_irq_queue & (1u << voice)))
        voice++;

    dev->loop_irq_queue &= ~(1u << voice);
    dev->int_status |= EMU8008_INT_VOICE_LOOP | voice;
    emu8008_update_irq(dev);
}

static int16_t
emu8008_playback_sample(const void *context, uint32_t addr)
{
    const uint32_t table = *(const uint32_t *) context;
    uint32_t page = (addr & EMU8K_MEM_ADDRESS_MASK) >> 11;
    uint32_t entry;
    int16_t  sample;

    /* The 8K-entry PCI page table stores the physical page address shifted
       left one bit, with the virtual page number in the low 13 bits. */
    dma_bm_read(table + page * 4u, (uint8_t *) &entry, sizeof(entry), 4);
    if ((entry & EMU8008_SAMPLE_PAGE_MASK) != page)
        return 0;

    dma_bm_read(((entry & ~EMU8008_SAMPLE_PAGE_MASK) >> 1) + (addr & 0x7FFu) * 2u,
                (uint8_t *) &sample, sizeof(sample), 2);
    return sample;
}

static void
emu8008_playback_tick(emu8008_t *dev)
{
    int32_t mix[2] = { 0, 0 };
    emu8k_effect_sends_t sends = { 0 };
    const uint32_t table = dev->bank0_regs[EMU8008_PAGE_TABLE] & ~0xFFFu;

    emu8008_playback_fill(dev, SOUND_CLOCK(dev->emu8k->clock, wavetable_pos_global));
    if (dev->active_voices && table && (dev->pci_conf[0x04] & PCI_COMMAND_L_BM)) {
        for (unsigned i = 0; i < EMU8K_VOICE_COUNT; i++) {
            const uint32_t bit = 1u << i;
            if (!(dev->active_voices & bit))
                continue;

            const unsigned crossed = emu8k_pci_voice_tick(&dev->emu8k->voice[i],
                                                          emu8008_playback_sample, &table, mix, &sends);
            if ((dev->bank0_regs[EMU8008_LOOP_IRQ_ENABLE] & bit) &&
                (((crossed & EMU8K_LOOP_START) && !(dev->bank0_regs[EMU8008_LOOP_START_MASK] & bit)) ||
                 ((crossed & EMU8K_LOOP_END) && !(dev->bank0_regs[EMU8008_LOOP_END_MASK] & bit)))) {
                dev->bank0_regs[EMU8008_LOOP_PENDING] |= bit;
                dev->loop_irq_queue |= bit;
            }
        }
    }
    dev->effect_frame = sends;
    for (unsigned channel = 0; channel < 2; channel++)
        dev->playback_frame[channel] = emu8008_scale_playback(mix[channel], dev->playback_gain[channel]);
    emu8008_playback_irq(dev);
}

static void
emu8008_clock_tick(void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;

    dev->sample_clock++;
    emu8008_playback_tick(dev);
    if (dev->cap_active) {
        dev->cap_phase += dev->cap_rate;
        if (dev->cap_phase >= SOUND_FREQ) {
            dev->cap_phase -= SOUND_FREQ;
            emu8008_capture_frame(dev);
        }
    }
    timer_advance_u64(&dev->clock_timer, (1000000 * TIMER_USEC) / SOUND_FREQ);
}

/* --- EMU8008 Banked Data Port Helpers --- */

static void
emu8008_get_wt_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    emu8008_update_audio(dev);
    for (unsigned i = 0; i < len * 2u; i++)
        buffer[i] += dev->playback_buffer[i];
    dev->playback_pos = 0;

    emu8k_reset_buffer(dev->emu8k);
}


/* The native 16-bit voice and INIT banks use the EMU8000 index layout.
   Bank 4 also has a separate 32-bit map for CCCA and PCI control. */
static const uint16_t emu8008_voice_ports[3] = { 0x0A20, 0x0A22, 0x0E20 };

static int
emu8008_is_core_word(uint8_t bank, uint8_t idx)
{
    return ((bank == 4 || bank == 5) && idx >= 0x40) ||
           (bank == 6 && idx < 0xC0);
}

static uint32_t
emu8008_read_reg32(emu8008_t *dev, uint8_t bank, uint8_t idx)
{
    if ((bank == 6 || bank == 7) && idx == 0xE0) {
        /* Reg 0xE0: bits[19:8] = a counter at 32 times the sample rate, with the
           voice being processed in bits[12:8] and the sample clock above it, and
           bits[7:0] = chip ID (0x0C). The drivers check that the chip is running
           by reading the voice up to 32 times for a change, and wait for one of
           the first voices before some writes. */
        uint64_t period = (1000000 * TIMER_USEC) / SOUND_FREQ;
        uint64_t left   = (uint64_t) timer_get_remaining_u64(&dev->clock_timer);
        uint32_t voice  = (left >= period) ? 0 : (uint32_t) (((period - left) * 32) / period);
        return (((((uint32_t) dev->sample_clock << 5) | voice) & 0x0FFFu) << 8) | (dev->chip_id_reg & 0xFFu);
    }

    static const uint16_t emu8k_bank_ports[4] = { 0x0620, 0x0A20, 0x0A22, 0x0E20 };

    if (bank == 0)
        return dev->bank0_regs[idx];

    if (emu8008_is_core_word(bank, idx))
        return emu8k_inw(emu8008_voice_ports[bank - 4], dev->emu8k);

    if (bank == 5 && idx == 0x3B)
        return dev->sample_clock;

    if (bank == 4) {
        /* EMU8008.VXD checks bit 6 of 3Eh after sending 26h to 3Fh
           at the end of chip initialization. */
        if (idx == 0x3E && (dev->bank4_regs[0x3F] & 0xFF) == 0x26)
            return dev->bank4_regs[idx] | 0x40;
        return dev->bank4_regs[idx];
    }
    if (bank == 5)
        return dev->bank5_regs[idx];

    if (dev->emu8k && bank < 4)
        return emu8k_inl(emu8k_bank_ports[bank], dev->emu8k);

    return 0xFFFFFFFFu;
}

static void
emu8008_write_reg32(emu8008_t *dev, uint8_t bank, uint8_t idx, uint32_t val)
{
    if ((bank == 6 || bank == 7) && idx == 0xE0) {
        dev->chip_id_reg = (uint16_t) ((val & 0xFFu) | 0x0Cu);
        return;
    }

    static const uint16_t emu8k_bank_ports[4] = { 0x0620, 0x0A20, 0x0A22, 0x0E20 };

    if (bank == 0 && idx == EMU8008_CAP_CONTROL) {
        emu8008_capture_control(dev, val);
        return;
    }

    if (bank == 0) {
        dev->bank0_regs[idx] = val;
        return;
    }

    if (emu8008_is_core_word(bank, idx)) {
        const unsigned voice = idx & (EMU8K_VOICE_COUNT - 1);
        if (bank == 6 || idx >= 0x80)
            dev->emu8k->pci_voices |= 1u << voice;
        emu8008_update_audio(dev);
        emu8k_outw(emu8008_voice_ports[bank - 4], (uint16_t) val, dev->emu8k);
        if (bank == 4 && idx >= 0xA0 && idx < 0xC0)
            emu8008_voice_enable(dev, voice);
        return;
    }

    if (bank == 4) {
        dev->bank4_regs[idx] = (uint16_t) val;
        return;
    }

    if (bank == 5) {
        dev->bank5_regs[idx] = (uint16_t) val;
        return;
    }

    /* The remaining compatibility aliases share the ISA pointer. A voice
       already claimed by the native register map belongs to the PCI clock. */
    if (bank < 4 && !(dev->emu8k->pci_voices & (1u << (idx & (EMU8K_VOICE_COUNT - 1))))) {
        emu8008_update_audio(dev);
        emu8k_outl(emu8k_bank_ports[bank], val, dev->emu8k);
    }
}

/* --- BAR0 I/O Handlers --- */

static uint8_t
emu8008_inb(uint16_t port, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    uint16_t off = port - dev->io_base;

    switch (off) {
        case 0x0E:
            return dev->ptr_reg;
        case 0x14:
        case 0x15:
            return dev->mpu ? mpu401_read(port, dev->mpu) : 0xFF;
        case 0x1E:
            return dev->ac97_index;
        default: {
            if (off <= 0x0D) {
                uint8_t bank = (uint8_t) (off >> 1);
                uint32_t v = emu8008_read_reg32(dev, bank, dev->ptr_reg);
                return (uint8_t) ((v >> ((off & 1) * 8)) & 0xFFu);
            }
            return 0xFF;
        }
    }
}

static uint16_t
emu8008_inw(uint16_t port, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    uint16_t off = port - dev->io_base;

    if (off <= 0x0D) {
        uint8_t bank = (uint8_t) (off >> 1);
        return (uint16_t) (emu8008_read_reg32(dev, bank, dev->ptr_reg) & 0xFFFFu);
    }

    switch (off) {
        case 0x0E:
            return (uint16_t) (emu8008_read_reg32(dev, 7, dev->ptr_reg) & 0xFFFFu);
        case 0x16:
            return 0x0000;
        case 0x18:
            return dev->int_enable;
        case 0x1C:
            if (dev->ac97_index >= 0xEB && dev->ac97_index <= 0xED)
                return dev->codec_ext_regs[dev->ac97_index - 0xEB];
            return dev->ac97_codec ? ac97_codec_readw(dev->ac97_codec, dev->ac97_index) : 0xFFFF;
        default:
            return 0xFFFF;
    }
}

static uint32_t
emu8008_inl(uint16_t port, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    uint16_t off = port - dev->io_base;

    if (off <= 0x0D) {
        uint8_t bank = (uint8_t) (off >> 1);
        switch (bank) {
            case 0: return dev->bank0_regs[dev->ptr_reg];
            case 2:
                return emu8k_voice_read(&dev->emu8k->voice[dev->ptr_reg & (EMU8K_VOICE_COUNT - 1)],
                                        dev->ptr_reg >> 5);
            case 4:
                if (dev->ptr_reg < EMU8K_VOICE_COUNT)
                    return emu8k_voice_read(&dev->emu8k->voice[dev->ptr_reg], EMU8K_VOICE_CCCA);
                return dev->bank4_dwords[dev->ptr_reg - EMU8K_VOICE_COUNT];
            default: break;
        }
        return emu8008_read_reg32(dev, bank, dev->ptr_reg);
    }

    switch (off) {
        case 0x0E:
            return emu8008_read_reg32(dev, 7, dev->ptr_reg);
        case 0x10:
            return dev->int_status;
        default:
            return 0xFFFFFFFFu;
    }
}

static void
emu8008_outb(uint16_t port, uint8_t val, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    uint16_t off = port - dev->io_base;

    switch (off) {
        case 0x0E:
            dev->ptr_reg = val;
            emu8008_update_audio(dev);
            emu8k_outw(0x0E22, val, dev->emu8k);
            break;
        case 0x14:
        case 0x15:
            if (dev->mpu)
                mpu401_write(port, val, dev->mpu);
            break;
        case 0x16:
            dev->ac97_latch = val;
            break;
        case 0x1E:
            dev->ac97_index = val;
            break;
        default:
            if (off <= 0x0D) {
                uint8_t bank = (uint8_t) (off >> 1);
                uint32_t cur = emu8008_read_reg32(dev, bank, dev->ptr_reg);
                uint32_t shift = (uint32_t) (off & 1) * 8u;
                cur = (cur & ~(0xFFu << shift)) | ((uint32_t) val << shift);
                emu8008_write_reg32(dev, bank, dev->ptr_reg, cur);
            }
            break;
    }
}

static void
emu8008_outw(uint16_t port, uint16_t val, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    uint16_t off = port - dev->io_base;

    if (off <= 0x0D) {
        uint8_t bank = (uint8_t) (off >> 1);
        uint32_t data = val;
        if (bank == 0 && dev->ptr_reg == EMU8008_CAP_CONTROL)
            data |= dev->bank0_regs[EMU8008_CAP_CONTROL] & 0xFFFF0000u;
        emu8008_write_reg32(dev, bank, dev->ptr_reg, data);
        return;
    }

    switch (off) {
        case 0x0E:
            emu8008_write_reg32(dev, 7, dev->ptr_reg, val);
            break;
        case 0x16:
            dev->ac97_latch = (uint8_t) val;
            break;
        case 0x18:
            dev->int_enable = val;
            emu8008_update_irq(dev);
            break;
        case 0x1C:
            if (dev->ac97_index >= 0xEB && dev->ac97_index <= 0xED) {
                dev->codec_ext_regs[dev->ac97_index - 0xEB] = val;
            } else if (dev->ac97_codec) {
                ac97_codec_writew(dev->ac97_codec, dev->ac97_index, val);
                switch (dev->ac97_index) {
                    case 0x00:
                        emu8008_update_record_gain(dev);
                        /* Codec reset also resets master and PCM volume. */
                        /* fall through */
                    case 0x02:
                    case 0x18:
                        {
                            int master_l, master_r, pcm_l, pcm_r;
                            emu8008_update_audio(dev);
                            ac97_codec_getattn(dev->ac97_codec, 0x02, &master_l, &master_r);
                            ac97_codec_getattn(dev->ac97_codec, 0x18, &pcm_l, &pcm_r);
                            dev->playback_gain[0] = (int) (((int64_t) master_l * pcm_l) >> 15);
                            dev->playback_gain[1] = (int) (((int64_t) master_r * pcm_r) >> 15);
                        }
                        break;
                    case 0x0E:
                    case 0x1A:
                    case 0x1C:
                    case 0x26:
                        emu8008_update_record_gain(dev);
                        break;
                    default:
                        break;
                }
            }
            break;
        default:
            break;
    }
}

static void
emu8008_outl(uint16_t port, uint32_t val, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    uint16_t off = port - dev->io_base;

    if (off <= 0x0D) {
        uint8_t bank = (uint8_t) (off >> 1);
        const uint8_t index = dev->ptr_reg;
        switch (bank) {
            case 0:
                if (index == EMU8008_CAP_CONTROL)
                    emu8008_capture_control(dev, val);
                else if (index == EMU8008_LOOP_PENDING || index == EMU8008_LOOP_END_PENDING)
                    dev->bank0_regs[index] &= ~val;
                else
                    dev->bank0_regs[index] = val;
                return;
            case 2: {
                const unsigned voice = index & (EMU8K_VOICE_COUNT - 1);
                const unsigned reg = index >> 5;
                dev->emu8k->pci_voices |= 1u << voice;
                emu8k_voice_write(&dev->emu8k->voice[voice], reg, val);
                if (reg == EMU8K_VOICE_CPF)
                    emu8008_voice_enable(dev, voice);
                return;
            }
            case 4:
                if (index < EMU8K_VOICE_COUNT) {
                    emu8k_voice_t *voice = &dev->emu8k->voice[index];
                    dev->emu8k->pci_voices |= 1u << index;
                    voice->addr.addr = 0;
                    emu8k_voice_write(voice, EMU8K_VOICE_CCCA, val);
                } else {
                    dev->bank4_dwords[index - EMU8K_VOICE_COUNT] = val;
                    /* HWCF4..7 are effects processor registers R9, RA, RD, RE. */
                    if (index == 0x29 || index == 0x2A || index == 0x2D || index == 0x2E) {
                        emu8008_update_audio(dev);
                        emu8k_outl(0x0A20, val, dev->emu8k);
                    }
                }
                return;
            default:
                break;
        }
        emu8008_write_reg32(dev, bank, dev->ptr_reg, val);
        return;
    }

    switch (off) {
        case 0x10:
            /* W1C interrupt acknowledge */
            if (val & EMU8008_INT_VOICE_LOOP)
                val |= EMU8008_INT_WAV_MASK;
            dev->int_status &= ~val;
            emu8008_playback_irq(dev);
            emu8008_update_irq(dev);
            break;
        default:
            break;
    }
}

/* --- PCI Configuration Space --- */

static void
emu8008_legacy_update(emu8008_t *dev)
{
    static const int irqs[4] = { 5, 7, 9, 10 };
    uint32_t         cfg     = dev->pci_conf[0x40] | (dev->pci_conf[0x41] << 8) |
                               (dev->pci_conf[0x42] << 16) | ((uint32_t) dev->pci_conf[0x43] << 24);
    int              enable  = !(cfg & EMU8008_LEG_DISABLE);
    int              sb      = enable && (cfg & EMU8008_LEG_SB_EN);
    int              adlib   = enable && (cfg & EMU8008_LEG_ADLIB_EN);

    sb_emu8008_legacy_config(dev->sb_legacy,
                             sb ? (0x220 + (((cfg >> EMU8008_LEG_SB_SHIFT) & 0x03) << 5)) : 0,
                             adlib ? (0x388 + (((cfg >> EMU8008_LEG_ADLIB_SHIFT) & 0x03) << 2)) : 0,
                             sb ? irqs[(cfg >> EMU8008_LEG_IRQ_SHIFT) & 0x03] : 0,
                             sb ? (int) ((cfg >> EMU8008_LEG_DMA_SHIFT) & 0x03) : -1);

    mpu401_change_addr(dev->mpu, (enable && (cfg & EMU8008_LEG_MPU_EN)) ?
                                 (0x300 + (((cfg >> EMU8008_LEG_MPU_SHIFT) & 0x03) << 4)) : 0);

    gameport_remap(dev->gameport, (enable && (cfg & EMU8008_LEG_JOY_EN)) ?
                                  (0x200 + ((cfg >> EMU8008_LEG_JOY_SHIFT) & 0x0f)) : 0);
}

static void
emu8008_io_remap(emu8008_t *dev, uint16_t new_base)
{
    if (dev->io_base) {
        io_removehandler(dev->io_base, EMU8008_IO_SIZE,
                         emu8008_inb, emu8008_inw, emu8008_inl,
                         emu8008_outb, emu8008_outw, emu8008_outl, dev);
    }

    dev->io_base = new_base & ~(EMU8008_IO_SIZE - 1);

    if (dev->io_base && (dev->pci_conf[0x04] & PCI_COMMAND_IO)) {
        io_sethandler(dev->io_base, EMU8008_IO_SIZE,
                      emu8008_inb, emu8008_inw, emu8008_inl,
                      emu8008_outb, emu8008_outw, emu8008_outl, dev);
        emu8008_log(dev->log, "EMU8008: BAR0 mapped at %04X\n", dev->io_base);
    }
}

static uint8_t
emu8008_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const emu8008_t *dev = (const emu8008_t *) priv;

    if (func != 0)
        return 0xFF;

    return dev->pci_conf[addr];
}

static void
emu8008_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;

    if (func != 0)
        return;

    switch (addr) {
        case 0x04:
            dev->pci_conf[0x04] = val & (PCI_COMMAND_IO | PCI_COMMAND_L_BM);
            emu8008_io_remap(dev, dev->io_base);
            emu8008_capture_update(dev);
            break;
        case 0x10:
            dev->pci_conf[0x10] = (val & 0xE0u) | 0x01u;
            emu8008_io_remap(dev, (uint16_t) dev->pci_conf[0x10] |
                                  ((uint16_t) dev->pci_conf[0x11] << 8));
            break;
        case 0x11:
            dev->pci_conf[0x11] = val;
            emu8008_io_remap(dev, (uint16_t) dev->pci_conf[0x10] |
                                  ((uint16_t) dev->pci_conf[0x11] << 8));
            break;
        case 0x3C:
            dev->pci_conf[0x3C] = val;
            break;
        case 0x40 ... 0x43:
            dev->pci_conf[addr] = val;
            emu8008_legacy_update(dev);
            break;
        default:
            break;
    }
}

/* --- Device Lifecycle --- */

static void
emu8008_reset(void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;

    dev->pci_conf[0x40] = EMU8008_LEG_DEFAULT & 0xFF;
    dev->pci_conf[0x41] = (EMU8008_LEG_DEFAULT >> 8) & 0xFF;
    dev->pci_conf[0x42] = (EMU8008_LEG_DEFAULT >> 16) & 0xFF;
    dev->pci_conf[0x43] = EMU8008_LEG_DEFAULT >> 24;
    emu8008_legacy_update(dev);

    dev->int_status   = 0;
    dev->int_enable   = 0;
    dev->ptr_reg      = 0;
    dev->chip_id_reg  = 0x0C;
    dev->sample_clock = 0;
    emu8008_capture_enable(dev, 0);
    memset(dev->bank0_regs, 0, sizeof(dev->bank0_regs));
    memset(dev->bank4_regs, 0, sizeof(dev->bank4_regs));
    memset(dev->bank5_regs, 0, sizeof(dev->bank5_regs));
    memset(dev->bank4_dwords, 0, sizeof(dev->bank4_dwords));
    emu8k_reset_pci_voices(dev->emu8k);
    dev->active_voices = 0;
    dev->loop_irq_queue = 0;
    dev->playback_pos = 0;
    dev->playback_frame[0] = dev->playback_frame[1] = 0;
    dev->effect_frame = (emu8k_effect_sends_t) { 0 };
    /* No volume control without a codec. */
    dev->playback_gain[0] = dev->playback_gain[1] = dev->ac97_codec ? 0 : 32768;
    emu8008_update_record_gain(dev);
    emu8008_update_irq(dev);
}

static void *
emu8008_init(UNUSED(const device_t *info))
{
    emu8008_t *dev = calloc(1, sizeof(emu8008_t));
    if (!dev)
        return NULL;
    dev->emu8k = calloc(1, sizeof(emu8k_t));
    if (!dev->emu8k) {
        free(dev);
        return NULL;
    }

    dev->subsys_id = (uint16_t) device_get_config_int("model");

    dev->log = log_open("EMU8008");
    emu8008_log(dev->log, "EMU8008: init subsys=%04X\n", dev->subsys_id);

    /* PCI Configuration Header */
    dev->pci_conf[0x00] = EMU8008_PCI_VENDOR & 0xFF;
    dev->pci_conf[0x01] = EMU8008_PCI_VENDOR >> 8;
    dev->pci_conf[0x02] = EMU8008_PCI_DEVICE & 0xFF;
    dev->pci_conf[0x03] = EMU8008_PCI_DEVICE >> 8;
    dev->pci_conf[0x04] = PCI_COMMAND_IO | PCI_COMMAND_L_BM;
    dev->pci_conf[0x06] = 0x80; /* Fast back-to-back capable */
    dev->pci_conf[0x09] = 0x00; /* Prog IF */
    dev->pci_conf[0x0A] = 0x01; /* Multimedia Audio Controller */
    dev->pci_conf[0x0B] = 0x04;
    dev->pci_conf[0x10] = 0x01; /* BAR0: I/O space (32 bytes) */
    dev->pci_conf[0x2C] = EMU8008_PCI_VENDOR & 0xFF;
    dev->pci_conf[0x2D] = EMU8008_PCI_VENDOR >> 8;
    dev->pci_conf[0x2E] = dev->subsys_id & 0xFF;
    dev->pci_conf[0x2F] = dev->subsys_id >> 8;
    dev->pci_conf[0x3D] = PCI_INTA;

    pci_add_card(PCI_ADD_NORMAL, emu8008_pci_read, emu8008_pci_write, dev, &dev->pci_slot);

    /* Attach AC97 codec, MPU-401 UART, and legacy SB16 emulation */
    ac97_codec_attach(&dev->ac97_codec, 1);
    device_add(&ct1297_device);
    dev->mpu = (mpu_t *) calloc(1, sizeof(mpu_t));
    if (dev->mpu)
        mpu401_init(dev->mpu, 0, 0, M_UART, 1);

    if (dev->mpu)
        mpu401_irq_attach(dev->mpu, emu8008_mpu_irq, NULL, dev);

    /* EMU8000 wavetable core (ROM-less PCI mode) */
    emu8k_init(dev->emu8k, 0, 0);
    emu8k_fx_set_ram_size(&dev->emu8k->fx, device_get_config_int("fx_ram"));

    dev->src_wt       = sound_source_add_stream(I_WT, emu8008_get_wt_buffer, dev);
    dev->emu8k->clock = sound_source_get_pos_ptr(dev->src_wt);
    sound_in_add_split_handler(emu8008_put_buffer, dev);

    /* Creative Gameport Joystick (VIRTUAL\*CTL7009) */
    dev->gameport = gameport_add(&gameport_pnp_device);

    /* Legacy SB16 ISA/DDMA companion (VIRTUAL\SB16EMULATION) */
    dev->sb_legacy = device_add(&sb_emu8008_legacy_device);

    timer_add(&dev->clock_timer, emu8008_clock_tick, dev, 1);
    emu8008_reset(dev);

    return dev;
}

static void
emu8008_close(void *priv)
{
    emu8008_t *dev = (emu8008_t *) priv;
    if (!dev)
        return;

    timer_disable(&dev->clock_timer);
    sound_source_remove(dev->src_wt);
    emu8008_capture_enable(dev, 0);
    sound_in_remove_split_handler(emu8008_put_buffer, dev);
    emu8008_io_remap(dev, 0);
    if (dev->log != NULL) {
        log_close(dev->log);
        dev->log = NULL;
    }
    if (dev->emu8k) {
        emu8k_close(dev->emu8k);
        free(dev->emu8k);
    }
    mpu401_change_addr(dev->mpu, 0);
    free(dev->mpu);
    free(dev);
}

static const device_config_t emu8008_config[] = {
    {
        .name        = "model",
        .description = "Model",
        .type        = CONFIG_SELECTION,
        .default_int = EMU8008_SUBSYS_CT4650,
        .selection   = {
            { .description = "CT4600", .value = EMU8008_SUBSYS_CT4600 },
            { .description = "CT4650", .value = EMU8008_SUBSYS_CT4650 },
            { .description = "CT4655", .value = EMU8008_SUBSYS_CT4655 },
            { .description = ""                                       }
        }
    },
    {
        .name        = "fx_ram",
        .description = "Delay memory size",
        .type        = CONFIG_SELECTION,
        .default_int = 64,
        .selection   = {
            { .description =  "64K x 4 (16K words)", .value =  64 },
            { .description = "256K x 4 (64K words)", .value = 256 },
            { .description = ""                                   }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t sb_awe64d_device = {
    .name          = "Sound Blaster AWE64D",
    .internal_name = "sb_awe64d",
    .flags         = DEVICE_PCI | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = emu8008_init,
    .close         = emu8008_close,
    .reset         = emu8008_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = emu8008_config
};
