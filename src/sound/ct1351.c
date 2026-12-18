/* SPDX-License-Identifier: BSD-3-Clause
 * Creative 8-bit DSP external circuitry. Pin wiring documented in
 * schlae/snark-barker, Sb202Spec.md and SnarkBarker.sch.
 * Command handling, timer reloads and ADPCM run entirely in the 8051 ROM.
 */
#include <stdlib.h>
#include <string.h>
#include "ct1351.h"
#include "mcs51/mcs51.h"
#include "sb_dsp_uart.h"

struct ct1351_t {
    mcs51_t           *cpu;
    sb_dsp_callbacks_t cb;
    sb_dsp_uart_t      uart;
    uint8_t            rom[4096];
    uint8_t            in_byte, out_byte, data_in, data_out;
    uint8_t            p1, p2, p3, irq, request, reported_drq, reset, resetting;
    uint8_t            adc, adc_valid, adc_channel;
    int                sbpro;
    uint64_t           cycles;
};

static uint8_t
code_read(void *priv, uint16_t addr)
{
    return ((ct1351_t *) priv)->rom[addr & 4095];
}

static uint8_t
xdata_read(void *priv, uint16_t addr)
{
    ct1351_t *d = priv;
    (void) addr;
    d->data_in = d->adc_valid = 0;
    return d->in_byte;
}

static void
xdata_write(void *priv, uint16_t addr, uint8_t value)
{
    ct1351_t *d = priv;
    (void) addr;
    d->out_byte  = value;
    d->data_out  = 1;
    d->adc_valid = 0;
}

static uint8_t
port_read(void *priv, int port)
{
    ct1351_t *d = priv;
    if (port == 1 && d->sbpro)
        return d->adc;
    if (port == 2) {
        if (!d->adc_valid) {
            int16_t l = 0, r = 0;
            if (d->cb.input)
                d->cb.input(d->cb.priv, &l, &r);
            d->adc       = (l >> 8) ^ 0x80;
            d->adc_valid = 1;
        }
        return 0x1f | ((d->adc < d->p1) ? 0x20 : 0) | (d->data_out << 6) | (d->data_in << 7);
    }
    if (port == 3)
        return 0xfe | d->uart.line;
    return 0xff;
}

static void
port_write(void *priv, int port, uint8_t value)
{
    ct1351_t *d = priv;
    if (port == 1) {
        d->p1 = value;
        if (!d->resetting && d->cb.output)
            d->cb.output(d->cb.priv, (value ^ 0x80) << 8, (value ^ 0x80) << 8);
    } else if (port == 2) {
        /* CT1341 firmware strobes the external ADC on P2.4, then
           reads the parallel sample through P1 (unlike CT1351's SAR). */
        if (d->sbpro && !d->resetting && !(value & 0x10) && (d->p2 & 0x10)) {
            int16_t l = 0, r = 0;
            if (d->cb.input)
                d->cb.input(d->cb.priv, &l, &r);
            d->adc = ((d->adc_channel ? r : l) >> 8) ^ 0x80;
            if (d->p2 & 8)
                d->adc_channel ^= 1;
        }
        /* Firmware A0/A8 drives P2.3 to select mono/stereo capture.
           Its low pulse restarts the external channel multiplexer. */
        if (!(value & 8))
            d->adc_channel = 0;
        d->p2 = value;
        if (!d->resetting && d->cb.speaker)
            d->cb.speaker(d->cb.priv, !(value & 1));
    } else if (port == 3) {
        if (!d->resetting && d->cpu) {
            if (!(value & 4) && (d->p3 & 4)) {
                d->irq = 1;
                if (d->cb.irq)
                    d->cb.irq(d->cb.priv, 1, 0);
            }
            if ((value & 0x20) && !(d->p3 & 0x20))
                d->request = 1;
        }
        d->p3 = value;
    }
}

static void
serial_tx(void *priv, uint8_t value)
{
    ct1351_t *d = priv;
    if (d->cb.midi)
        d->cb.midi(d->cb.priv, value);
}

static void
drq_update(ct1351_t *d)
{
    const uint8_t state = d->request && !(d->p3 & 0x10);
    if (state != d->reported_drq) {
        d->reported_drq = state;
        if (d->cb.drq)
            d->cb.drq(d->cb.priv, state, 0);
    }
}

static void
cycle_tick(void *priv)
{
    ct1351_t *d = priv;
    d->cycles++;
    sb_dsp_uart_tick(&d->uart);
    drq_update(d);
    if (!d->reported_drq)
        return;
    if (d->data_out) {
        if (d->cb.dma_write && d->cb.dma_write(d->cb.priv, 0, d->out_byte))
            d->request = d->data_out = 0;
    } else if (!d->data_in && d->cb.dma_read) {
        const int value = d->cb.dma_read(d->cb.priv, 0);
        if (value != -1) {
            d->in_byte = value;
            d->data_in = 1;
            d->request = 0;
        }
    }
    drq_update(d);
}

void
ct1351_reset(ct1351_t *d)
{
    d->resetting = 1;
    d->data_in = d->data_out = d->irq = d->request = d->adc_valid = d->adc_channel = 0;
    d->reported_drq                                                                = 0xff;
    sb_dsp_uart_init(&d->uart, 1000000);
    mcs51_reset_keep_ram(d->cpu);
    d->resetting = 0;
    drq_update(d);
    if (d->cb.irq)
        d->cb.irq(d->cb.priv, 0, 0);
}

ct1351_t *
ct1351_create(const uint8_t *rom, int sbpro, const sb_dsp_callbacks_t *cb)
{
    ct1351_t *d = calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    memcpy(d->rom, rom, sizeof(d->rom));
    d->sbpro = sbpro;
    if (cb)
        d->cb = *cb;
    d->resetting                   = 1;
    const mcs51_callbacks_t cpu_cb = {
        .read_code = code_read, .read_xdata = xdata_read, .write_xdata = xdata_write, .read_port = port_read, .write_port = port_write, .tick_cycle = cycle_tick, .serial_tx = serial_tx, .priv = d
    };
    d->cpu = mcs51_create(&cpu_cb);
    if (!d->cpu) {
        free(d);
        return NULL;
    }
    ct1351_reset(d);
    return d;
}

void
ct1351_destroy(ct1351_t *d)
{
    if (d) {
        mcs51_destroy(d->cpu);
        free(d);
    }
}

int
ct1351_run(ct1351_t *d, int cycles)
{
    if (cycles <= 0 || d->reset)
        return cycles > 0 ? cycles : 0;
    return mcs51_execute(d->cpu, cycles);
}

uint8_t
ct1351_host_read(ct1351_t *d, uint8_t port)
{
    switch (port & 14) {
        case 10:
            d->data_out = 0;
            return d->out_byte;
        case 12:
            return 0x2a | ((d->data_in || (d->p3 & 8)) ? 0x80 : 0);
        case 14:
            d->irq = 0;
            if (d->cb.irq)
                d->cb.irq(d->cb.priv, 0, 0);
            return 0x2a | (d->data_out << 7);
        default:
            return 0xff;
    }
}

void
ct1351_host_write(ct1351_t *d, uint8_t port, uint8_t data)
{
    if ((port & 14) == 6) {
        if ((data & 1) && !d->reset)
            ct1351_reset(d);
        d->reset = data & 1;
    } else if (((port & 14) == 12) && !d->reset) {
        d->in_byte = data;
        d->data_in = 1;
    }
}

int
ct1351_drq_state(const ct1351_t *d)
{
    return d->request && !(d->p3 & 0x10);
}
int
ct1351_midi_receive(ct1351_t *d, uint8_t data)
{
    return sb_dsp_uart_receive(&d->uart, data);
}
int
ct1351_midi_space(const ct1351_t *d)
{
    return sizeof(d->uart.rx) - d->uart.used;
}
uint64_t
ct1351_cycles(const ct1351_t *d)
{
    return d->cycles;
}
