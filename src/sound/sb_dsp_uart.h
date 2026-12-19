/* SPDX-License-Identifier: BSD-3-Clause
 * MIDI wire at 31250 baud. The MCU samples RXD with its own UART clocks.
 */
#ifndef SOUND_SB_DSP_UART_H
#define SOUND_SB_DSP_UART_H
#include <stdint.h>
#include <string.h>

typedef struct sb_dsp_uart_t {
    uint8_t  rx[256], rp, wp, line;
    uint16_t used, shift;
    unsigned bits, remaining, cycles_per_bit;
} sb_dsp_uart_t;

static inline void
sb_dsp_uart_init(sb_dsp_uart_t *u, unsigned machine_hz)
{
    memset(u, 0, sizeof(*u));
    u->line           = 1;
    u->cycles_per_bit = machine_hz / 31250;
}

static inline int
sb_dsp_uart_receive(sb_dsp_uart_t *u, uint8_t data)
{
    if (u->used == sizeof(u->rx))
        return 0;
    u->rx[u->wp++] = data;
    u->used++;
    return 1;
}

static inline void
sb_dsp_uart_tick(sb_dsp_uart_t *u)
{
    if (u->bits) {
        if (--u->remaining)
            return;
        u->shift >>= 1;
        u->bits--;
        u->line      = u->bits ? (u->shift & 1) : 1;
        u->remaining = u->cycles_per_bit;
    }
    if (!u->bits && u->used) {
        u->shift = (u->rx[u->rp++] << 1) | 0x200;
        u->used--;
        u->bits      = 10;
        u->remaining = u->cycles_per_bit;
        u->line      = 0;
    }
}
#endif
