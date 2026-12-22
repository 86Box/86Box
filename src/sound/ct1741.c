/* SPDX-License-Identifier: BSD-3-Clause
 * Creative CT1741 MCU and DMA/DAC interface.
 * Register map and FIFO logic adapted from MAME sound/ct1741.cpp.
 * Copyright holders: Carl, Angelo Salese.
 *
 * The 8052 executes the original firmware, including command parsing,
 * ADPCM decoding, identification and interrupt handling. This device models
 * the hardware connected to it; it does not decode host DSP commands.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ct1741.h"
#include "ct1748.h"
#include "mcs51/mcs51.h"
#include "sb_dsp_uart.h"

#define BIT(v, n) (((v) >> (n)) & 1)
#define FIFO_SIZE 16

struct ct1741_t {
    mcs51_t           *cpu;
    ct1748_t          *csp;
    int                csp_enabled;
    sb_dsp_callbacks_t cb;
    uint8_t            rom[0x2000];
    uint8_t            data_in, data_out, in_byte, out_byte;
    uint8_t            freq, mode, ctrl5, ctrl8, ctrl16, dac_ctrl, adc_ctrl;
    uint8_t            port1, reset, resetting;
    uint8_t            raw_dma_request, raw_dma_ready, raw_dma_byte;
    uint8_t            raw_dma_output, raw_dma_output_ready;
    uint16_t           len8, len16;
    uint32_t           count8, count16;
    uint8_t            done8, done16, irq8, irq16, drq8, drq16;
    uint8_t            dac_done_pending;
    uint8_t            reported_drq;
    uint8_t            dac_fifo[FIFO_SIZE][4];
    uint16_t           adc_fifo[FIFO_SIZE], adc_out, adc_left, adc_right;
    int16_t            dac_right;
    uint8_t            dac_head, dac_tail, adc_head, adc_tail;
    uint8_t            dac_count, adc_count;
    uint8_t            dac_r, adc_out_ready, adc_ready, adc_bypass_r, adc_input_r;
    uint64_t           sample_phase, cycles;
    sb_dsp_uart_t      uart;
    uint8_t            mpu_uart, mpu_in_full, mpu_out_full, mpu_in, mpu_out;
};

static void
irq_update(ct1741_t *d)
{
    if (d->cb.irq)
        d->cb.irq(d->cb.priv, d->irq8, d->irq16);
}

static uint8_t
code_read(void *priv, uint16_t addr)
{
    return ((ct1741_t *) priv)->rom[addr & 0x1fff];
}

static void
serial_tx(void *priv, uint8_t data)
{
    ct1741_t *d = priv;
    if (d->cb.midi)
        d->cb.midi(d->cb.priv, data);
}

static uint8_t
port_read(void *priv, int port)
{
    const ct1741_t *d = priv;
    if (port == 1)
        return d->data_out | (d->data_in << 1) | (d->mpu_uart << 6);
    if (port == 2)
        return 0;
    if (port == 3)
        return 0xfe | d->uart.line;
    return 0xff;
}

static void
port_write(void *priv, int port, uint8_t data)
{
    ct1741_t *d = priv;
    if (port == 1) {
        if (d->cpu && !d->resetting && (data & 0x20) && !(d->port1 & 0x20)) {
            d->raw_dma_request = !!((d->mode & 2) || d->raw_dma_output_ready);
            d->drq8            = 1;
        }
        d->port1 = data;
    }
}

static uint16_t
count8_read(const ct1741_t *d)
{
    return d->count8 - 1;
}

static uint8_t
xdata_read(void *priv, uint16_t addr)
{
    ct1741_t *d = priv;
    switch (addr & 0xff) {
        case 0x00:
            d->data_in = 0;
            return d->in_byte;
        case 0x01:
            d->mpu_in_full = 0;
            return d->mpu_in;
        case 0x02:
            return 0x3f | (d->mpu_in_full << 6) | (!d->mpu_out_full << 7);
        case 0x04:
            return d->mode;
        case 0x05:
            /* CT3990: low three bits latch, upper bits read high. The
               interrupt-clear write strobe is not a readable latch. */
            return 0xf8 | d->ctrl5;
        case 0x06:
            return 0xf0 | d->done8 | (d->done16 << 1);
        case 0x07:
            return 0xf0;
        case 0x08:
            return d->ctrl8;
        case 0x09:
            return d->freq;
        case 0x0a:
            return count8_read(d);
        case 0x0d:
            return count8_read(d) >> 8;
        case 0x0e:
            return 0xf8 | d->dac_ctrl;
        case 0x0f:
            return ((d->mode & 2) ? d->raw_dma_ready : (d->dac_count != 0)) << 6;
        case 0x10:
            return d->ctrl16;
        case 0x16:
            return 0xf8 | d->adc_ctrl;
        case 0x17:
            return 0x3c | (d->adc_count == FIFO_SIZE)
                | (!d->adc_count << 1) | (d->adc_out_ready << 6) | (d->adc_ready << 7);
        case 0x1b:
            {
                int16_t left = 0, right = 0;
                if (d->cb.input)
                    d->cb.input(d->cb.priv, &left, &right);
                return (left >> 8) ^ 0x80;
            }
        case 0x1f:
            d->raw_dma_ready = 0;
            return d->raw_dma_byte;
        case 0x80:
        case 0x81:
        case 0x82:
        case 0x83:
            return d->csp_enabled ? ct1748_read(d->csp, addr & 0xff) : 0xff;
        default:
            return 0xff;
    }
}

static void
xdata_write(void *priv, uint16_t addr, uint8_t data)
{
    ct1741_t *d = priv;
    if ((addr & 0xfc) == 0x80) {
        if (d->csp_enabled)
            ct1748_write(d->csp, addr & 0xff, data);
        return;
    }
    switch (addr & 0xff) {
        case 0x00:
            d->data_out = 1;
            d->out_byte = data;
            break;
        case 0x02:
            /* Firmware posts the UART-entry ACK and received MIDI bytes
               to the ASIC's host output latch through this register.
               CT3990 measurements overwrite an unread byte; the firmware
               must poll the ready flag before posting another one. */
            d->mpu_out      = data;
            d->mpu_out_full = 1;
            if (d->cb.mpu_irq)
                d->cb.mpu_irq(d->cb.priv, 1);
            break;
        case 0x04:
            d->mode = data;
            break;
        case 0x05:
            d->ctrl5 = data & 7;
            if (data & 0x40) {
                mcs51_set_irq_line(d->cpu, MCS51_INT0_LINE, 0);
                mcs51_set_irq_line(d->cpu, MCS51_INT1_LINE, 0);
            }
            break;
        case 0x08:
            if (data & 4) {
                d->count8 = (uint32_t) d->len8 + 1;
                d->done8  = 0;
                d->drq8   = 0;
                if (!d->done16)
                    mcs51_set_irq_line(d->cpu, MCS51_INT1_LINE, 0);
            }
            if (data & 2)
                d->drq8 = 0;
            if (data & 0x80) {
                d->irq8 = 1;
                irq_update(d);
            }
            d->ctrl8 = data;
            break;
        case 0x09:
            d->freq         = data;
            d->sample_phase = 0;
            if (data && d->cb.rate)
                d->cb.rate(d->cb.priv, (46615120.0 / 262144.0) * data);
            break;
        case 0x0b:
            d->len8 = (d->len8 & 0xff00) | data;
            break;
        case 0x0c:
            d->len8 = (d->len8 & 0x00ff) | (data << 8);
            break;
        case 0x0e:
            if (((d->dac_ctrl & 1) && !(data & 1)) || (!(d->dac_ctrl & 4) && (data & 4))) {
                d->dac_head = 0;
                d->dac_tail = d->dac_r = 0;
                d->dac_count           = 0;
            }
            d->dac_ctrl = data & 7;
            if (d->cb.speaker)
                d->cb.speaker(d->cb.priv, !(data & 2));
            break;
        case 0x10:
            if (data & 4) {
                d->count16 = (uint32_t) d->len16 + 1;
                d->done16  = 0;
                d->drq16   = 0;
                if (!d->done8)
                    mcs51_set_irq_line(d->cpu, MCS51_INT1_LINE, 0);
            }
            if (data & 2)
                d->drq16 = 0;
            if (data & 0x80) {
                d->irq16 = 1;
                irq_update(d);
            }
            d->ctrl16 = data;
            break;
        case 0x13:
            d->len16 = (d->len16 & 0xff00) | data;
            break;
        case 0x14:
            d->len16 = (d->len16 & 0x00ff) | (data << 8);
            break;
        case 0x16:
            if ((d->adc_ctrl & 1) && !(data & 1)) {
                d->adc_head = 0;
                d->adc_tail = d->adc_count = 0;
                d->adc_out_ready = d->adc_ready = d->adc_input_r = d->adc_bypass_r = 0;
            }
            d->adc_ctrl = data & 7;
            break;
        case 0x19:
            if (d->cb.output)
                d->cb.output(d->cb.priv, (data ^ 0x80) << 8, (data ^ 0x80) << 8);
            break;
        case 0x1d:
            d->raw_dma_output       = data;
            d->raw_dma_output_ready = 1;
            break;
        default:
            break;
    }
}

static void
dma_done(ct1741_t *d, int word)
{
    /* The stock firmware resets the DAC FIFO in its completion ISR.
       Deliver completion after the last queued frame reaches the DAC. */
    if ((word ? BIT(d->mode, 0) : !BIT(d->mode, 0)) && d->dac_count) {
        d->dac_done_pending |= word ? 2 : 1;
        if (word)
            d->drq16 = 0;
        else
            d->drq8 = 0;
        return;
    }
    if (word) {
        d->done16 = 1;
        d->drq16  = 0;
    } else {
        d->done8 = 1;
        d->drq8  = 0;
    }
    if (d->mode & 4) {
        /* Every terminal count produces an INT1 edge. A second DMA channel
           can finish while the firmware is still servicing the first. */
        mcs51_set_irq_line(d->cpu, MCS51_INT1_LINE, 0);
        mcs51_set_irq_line(d->cpu, MCS51_INT1_LINE, 1);
    }
}

static void
dack_write(ct1741_t *d, int word, uint16_t data)
{
    uint8_t  *sample = d->dac_fifo[d->dac_head];
    const int done   = word ? !--d->count16 : !--d->count8;
    const int mono   = d->mode & (word ? 0x80 : 0x40);
    if (word) {
        sample[d->dac_r * 2]     = data;
        sample[d->dac_r * 2 + 1] = data >> 8;
    } else
        sample[d->dac_r * 2] = data;
    if (!mono) {
        d->dac_r ^= 1;
        if (d->dac_r) {
            if (!done)
                return;
            /* A terminal count may follow only the left channel. Do not
               fetch a nonexistent right-channel DMA unit to finish a frame. */
            uint16_t right = (uint16_t) d->dac_right;
            if (!(d->mode & (word ? 0x20 : 0x10)))
                right ^= 0x8000;
            sample[2] = word ? right : right >> 8;
            sample[3] = right >> 8;
            d->dac_r  = 0;
        }
    }
    d->dac_head = (d->dac_head + 1) % FIFO_SIZE;
    d->dac_count++;
    if (done) {
        dma_done(d, word);
        return;
    }
    if ((d->dac_ctrl & 4) || (d->dac_count == FIFO_SIZE)) {
        if (word)
            d->drq16 = 0;
        else
            d->drq8 = 0;
    }
}

static void
dack_read_advance(ct1741_t *d, int word)
{
    d->adc_out_ready = 0;
    if (word ? !--d->count16 : !--d->count8) {
        dma_done(d, word);
        return;
    }
    if (word)
        d->drq16 = 0;
    else
        d->drq8 = 0;
}

static void
adc_prefetch(ct1741_t *d)
{
    /* Native CT3990: sixteen channel samples plus a readable output latch,
       independently of mono/stereo and byte/word DMA. With the sample clock
       stopped, the existing output can be consumed but no next word loads. */
    if (d->freq && !(d->adc_ctrl & 1) && !d->adc_out_ready && d->adc_count) {
        d->adc_out  = d->adc_fifo[d->adc_tail];
        d->adc_tail = (d->adc_tail + 1) % FIFO_SIZE;
        d->adc_count--;
        d->adc_out_ready = 1;
        d->adc_ready     = 0;
    }
    if (d->adc_out_ready) {
        if ((d->mode & 1) && !(d->mode & 2) && !(d->ctrl8 & 2) && !d->done8 && d->count8)
            d->drq8 = 1;
        if (!(d->mode & 1) && !(d->ctrl16 & 2) && !d->done16 && d->count16)
            d->drq16 = 1;
    }
}

static void
adc_sample(ct1741_t *d)
{
    /* Bit 1 holds input in FIFO mode; native bypass mode ignores it.
       Acquisition runs independently of the host DMA pause state. */
    if ((d->adc_ctrl & 1) || (!(d->adc_ctrl & 4) && (d->adc_ctrl & 2)))
        return;
    int16_t l = 0, r = 0;
    if (d->cb.input)
        d->cb.input(d->cb.priv, &l, &r);
    d->adc_left               = l;
    d->adc_right              = r;
    const int      word       = !(d->mode & 1);
    const int      mono       = d->mode & (word ? 0x80 : 0x40);
    const uint16_t samples[2] = { (uint16_t) l, (uint16_t) r };
    for (int channel = 0; channel < (mono ? 1 : 2); channel++) {
        d->adc_ready = 1;
        if (d->adc_count >= ((d->adc_ctrl & 4) ? 1 : FIFO_SIZE))
            break;
        d->adc_fifo[d->adc_head] = samples[mono ? 0 : d->adc_input_r];
        d->adc_head              = (d->adc_head + 1) % FIFO_SIZE;
        d->adc_count++;
        d->adc_input_r = mono ? 0 : !d->adc_input_r;
        adc_prefetch(d);
    }
}

static void
dma_service(ct1741_t *d, int word)
{
    if (!word && d->raw_dma_request) {
        if (d->raw_dma_output_ready) {
            if (d->cb.dma_write && d->cb.dma_write(d->cb.priv, 0, d->raw_dma_output))
                d->raw_dma_output_ready = d->raw_dma_request = d->drq8 = 0;
            return;
        }
        const int data = d->cb.dma_read ? d->cb.dma_read(d->cb.priv, 0) : -1;
        if (data != -1) {
            d->raw_dma_byte    = data;
            d->raw_dma_ready   = 1;
            d->raw_dma_request = d->drq8 = 0;
        }
        return;
    }
    if (!(word ? d->drq16 : d->drq8))
        return;
    if (word ? (!d->count16 || d->done16) : (!d->count8 || d->done8))
        return;
    if (word ? BIT(d->mode, 0) : !BIT(d->mode, 0)) {
        if (d->dac_ctrl & 1)
            return;
        if (d->dac_count >= ((d->dac_ctrl & 4) ? 1 : FIFO_SIZE))
            return;
        const int data = d->cb.dma_read ? d->cb.dma_read(d->cb.priv, word) : -1;
        if (data != -1)
            dack_write(d, word, data);
    } else {
        if (d->adc_ctrl & 1)
            return;
        if (!d->adc_out_ready)
            return;
        const int      mono   = d->mode & (word ? 0x80 : 0x40);
        const uint16_t sample = (d->adc_ctrl & 4) ? ((d->adc_bypass_r && !mono) ? d->adc_right : d->adc_left) : d->adc_out;
        const uint16_t data   = word ? sample ^ ((d->mode & 0x20) ? 0 : 0x8000)
                                     : (sample >> 8) ^ ((d->mode & 0x10) ? 0 : 0x80);
        if (d->cb.dma_write && d->cb.dma_write(d->cb.priv, word, data)) {
            d->adc_bypass_r = mono ? 0 : !d->adc_bypass_r;
            dack_read_advance(d, word);
        }
    }
}

static void
sample_tick(ct1741_t *d)
{
    adc_sample(d);
    if (d->mode & 2) {
        /* INT0 is clocked once per sample. Older ROMs use edge-triggered
           INT0 without writing the later firmware's register-05 clear. */
        mcs51_set_irq_line(d->cpu, MCS51_INT0_LINE, 0);
        mcs51_set_irq_line(d->cpu, MCS51_INT0_LINE, 1);
        return;
    }
    const uint8_t *sample = d->dac_fifo[d->dac_tail];
    const int      word   = BIT(d->mode, 0);
    const int      mono   = d->mode & (word ? 0x80 : 0x40);
    uint16_t       left   = sample[0] << (word ? 0 : 8);
    uint16_t       right  = sample[2] << (word ? 0 : 8);
    if (word) {
        left |= sample[1] << 8;
        right |= sample[3] << 8;
    }
    if (mono)
        right = left;
    if (!(d->mode & (word ? 0x20 : 0x10))) {
        left ^= 0x8000;
        right ^= 0x8000;
    }
    if (d->dac_count) {
        d->dac_right = right;
        if (d->cb.output)
            d->cb.output(d->cb.priv, left, right);
    }

    if (d->dac_count) {
        d->dac_tail = (d->dac_tail + 1) % FIFO_SIZE;
        d->dac_count--;
    }
    if (!d->dac_count && d->dac_done_pending) {
        const uint8_t pending = d->dac_done_pending;
        d->dac_done_pending   = 0;
        if (pending & 1)
            dma_done(d, 0);
        if (pending & 2)
            dma_done(d, 1);
    }

    if (!(d->ctrl8 & 2) && !d->done8 && d->count8)
        d->drq8 = 1;
    if (!(d->ctrl16 & 2) && !d->done16 && d->count16)
        d->drq16 = 1;
}

static void
drq_update(ct1741_t *d)
{
    const uint8_t state = d->drq8 | (d->drq16 << 1);
    if (state != d->reported_drq) {
        d->reported_drq = state;
        if (d->cb.drq)
            d->cb.drq(d->cb.priv, d->drq8, d->drq16);
    }
}

static void
cycle_tick(void *priv)
{
    ct1741_t *d = priv;
    d->cycles++;
    sb_dsp_uart_tick(&d->uart);
    if (d->freq) {
        d->sample_phase += UINT64_C(46615120) * d->freq;
        if (d->sample_phase >= UINT64_C(2000000) * 262144) {
            d->sample_phase -= UINT64_C(2000000) * 262144;
            sample_tick(d);
        }
    }
    adc_prefetch(d);
    drq_update(d);
    dma_service(d, 0);
    dma_service(d, 1);
    drq_update(d);
}

void
ct1741_reset(ct1741_t *d)
{
    d->data_out = d->data_in = 0;
    d->raw_dma_request = d->raw_dma_ready = 0;
    d->raw_dma_output_ready               = 0;
    /* DSP reset retains the ASIC clock divisor and register-05 latches.
       The original firmware reprograms them on cold boot, while its MIDI
       warm-boot path preserves the divisor and sets control bit 1. */
    d->mode = d->ctrl8 = d->ctrl16 = 0;
    d->len8 = d->len16 = d->count8 = d->count16 = 0;
    d->dac_ctrl = d->adc_ctrl = 0;
    d->adc_head = d->dac_head = 0;
    d->adc_tail = d->dac_tail = 0;
    d->adc_count = d->dac_count = 0;
    d->dac_r = d->adc_out_ready = d->adc_ready = d->adc_bypass_r = d->adc_input_r = 0;
    d->done8 = d->done16 = d->irq8 = d->irq16 = d->drq8 = d->drq16 = 0;
    d->sample_phase                                                = 0;
    d->dac_done_pending                                            = 0;
    d->dac_right                                                   = 0;
    d->reported_drq                                                = 0xff;
    drq_update(d);
    memset(d->adc_fifo, 0, sizeof(d->adc_fifo));
    memset(d->dac_fifo, 0, sizeof(d->dac_fifo));
    irq_update(d);
    d->resetting = 1;
    sb_dsp_uart_init(&d->uart, 2000000);
    mcs51_reset_keep_ram(d->cpu);
    d->resetting = 0;
}

ct1741_t *
ct1741_create(const uint8_t *rom, const sb_dsp_callbacks_t *cb)
{
    ct1741_t *d = calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    memcpy(d->rom, rom, sizeof(d->rom));
    if (cb)
        d->cb = *cb;
    const mcs51_callbacks_t cpu_cb = {
        .read_code = code_read, .read_xdata = xdata_read, .write_xdata = xdata_write, .read_port = port_read, .write_port = port_write, .tick_cycle = cycle_tick, .serial_tx = serial_tx, .priv = d
    };
    d->cpu = mcs51_create_8052(&cpu_cb);
    d->csp = ct1748_create();
    if (!d->cpu || !d->csp) {
        mcs51_destroy(d->cpu);
        ct1748_destroy(d->csp);
        free(d);
        return NULL;
    }
    ct1741_reset(d);
    return d;
}

void
ct1741_destroy(ct1741_t *d)
{
    if (d) {
        mcs51_destroy(d->cpu);
        ct1748_destroy(d->csp);
        free(d);
    }
}

void
ct1741_set_csp_enabled(ct1741_t *d, int enabled)
{
    d->csp_enabled = !!enabled;
}

int
ct1741_run(ct1741_t *d, int cycles)
{
    if ((cycles <= 0) || d->reset)
        return cycles > 0 ? cycles : 0;
    return mcs51_execute(d->cpu, cycles);
}

int
ct1741_drq_state(const ct1741_t *d)
{
    return d->drq8 | (d->drq16 << 1);
}

int
ct1741_midi_receive(ct1741_t *d, uint8_t data)
{
    return sb_dsp_uart_receive(&d->uart, data);
}

int
ct1741_midi_space(const ct1741_t *d)
{
    return sizeof(d->uart.rx) - d->uart.used;
}

uint64_t
ct1741_cycles(const ct1741_t *d)
{
    return d->cycles;
}

void
ct1741_mpu_reset(ct1741_t *d)
{
    d->mpu_uart = d->mpu_in_full = d->mpu_out_full = 0;
    if (d->cb.mpu_irq)
        d->cb.mpu_irq(d->cb.priv, 0);
}

uint8_t
ct1741_mpu_read(ct1741_t *d, uint8_t port)
{
    if (port & 1)
        return 0x3f | (d->mpu_in_full ? 0x40 : 0) | (d->mpu_out_full ? 0 : 0x80);
    d->mpu_out_full = 0;
    if (d->cb.mpu_irq)
        d->cb.mpu_irq(d->cb.priv, 0);
    return d->mpu_uart ? d->mpu_out : 0xfe;
}

void
ct1741_mpu_write(ct1741_t *d, uint8_t port, uint8_t data)
{
    if (port & 1) {
        if (data == 0xff) {
            /* Leaving UART mode clears the readable-data flag. A reset
               already in command mode advertises FEh; raw command-mode
               data reads return FEh in either case (measured on CT3990). */
            const int was_uart = d->mpu_uart;
            ct1741_mpu_reset(d);
            d->mpu_out      = 0xfe;
            d->mpu_out_full = !was_uart;
            if (d->mpu_out_full && d->cb.mpu_irq)
                d->cb.mpu_irq(d->cb.priv, 1);
        } else if (data == 0x3f) {
            /* P1.6 enters the original firmware's midi_uart_init path.
               Its write to XDATA 02h supplies the ACK, not this decoder. */
            d->mpu_uart = 1;
        }
    } else if (d->mpu_uart && !d->mpu_in_full) {
        d->mpu_in      = data;
        d->mpu_in_full = 1;
    }
}

uint8_t
ct1741_host_read(ct1741_t *d, uint8_t port)
{
    switch (port & 15) {
        case 0x0a:
            d->data_out = 0;
            return d->out_byte;
        case 0x0c:
            return (d->data_in || (d->port1 & 4)) << 7;
        case 0x0e:
            d->irq8 = 0;
            irq_update(d);
            return d->data_out << 7;
        case 0x0f:
            d->irq16 = 0;
            irq_update(d);
            return 0xff;
        default:
            return 0xff;
    }
}

void
ct1741_host_write(ct1741_t *d, uint8_t port, uint8_t data)
{
    switch (port & 15) {
        case 6:
            if ((data & 1) && !d->reset)
                ct1741_reset(d);
            d->reset = data & 1;
            break;
        case 0x0c:
            if (!d->reset) {
                d->in_byte = data;
                d->data_in = 1;
            }
            break;
        default:
            break;
    }
}
