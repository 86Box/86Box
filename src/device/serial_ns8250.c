/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NS8250/16450/16550 UART emulation.
 *
 *          Now passes all the AMIDIAG tests.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2017-2020 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/machine.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/fifo.h>
#include <86box/serial.h>
#include <86box/mouse.h>
#include <86box/nvr.h>
#include <86box/acpi.h>

enum {
    SERIAL_INT_LSR       = 1,
    SERIAL_INT_TIMEOUT   = 2,
    SERIAL_INT_RECEIVE   = 4,
    SERIAL_INT_TRANSMIT  = 8,
    SERIAL_INT_MSR       = 16,
    SERIAL_INT_RX_DMA_TC = 32,
    SERIAL_INT_TX_DMA_TC = 64
};

void serial_update_ints(serial_t *dev);
static void serial_xmit_d_empty_evt(void *priv);

static int next_inst = 0;

#ifdef ENABLE_SERIAL_LOG
int serial_do_log = ENABLE_SERIAL_LOG;

static void
serial_log(const char *fmt, ...)
{
    va_list ap;

    if (serial_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define serial_log(fmt, ...)
#endif

void
serial_reset_port(serial_t *dev)
{
    if (dev->type >= SERIAL_16550) {
        if (dev->fifo_enabled)
            fifo_reset_evt(dev->xmit_fifo);
        else
            fifo_reset(dev->xmit_fifo);
    }

    dev->lsr = 0x60; /* Mark that both THR/FIFO and TXSR are empty. */
    dev->iir = dev->ier = dev->lcr = dev->fcr = 0;

    dev->fifo_enabled                         = 0;
    dev->baud_cycles                          = 0;
    dev->out_new                              = 0xffff;

    dev->txsr_empty = 1;
    dev->thr_empty  = 1;
    dev->tx_burst   = 0;
    dev->tx_held    = 0;

    serial_update_ints(dev);
    dev->irq_state = 0;

    if ((dev->ep.be != NULL) && (dev->ep.be->control != NULL))
        dev->ep.be->control(dev->ep.be->priv, (dev->mctrl & 0x03) | (dev->lcr & 0x40));
}

/* Tell the backend the character format the guest programmed. */
static void
serial_push_format(serial_t *dev)
{
    double ddlab = (dev->dlab != 0x0000) ? (double) dev->dlab : 65536.0;

    if ((dev->ep.be != NULL) && (dev->ep.be->set_format != NULL) && (dev->clock_src > 0.0))
        dev->ep.be->set_format(dev->ep.be->priv, (int) (dev->clock_src / (16.0 * ddlab)),
                            (dev->lcr & 0x03) + 5, (dev->lcr >> 3) & 0x7, !!(dev->lcr & 0x04) + 1);
}

void
serial_transmit_period(serial_t *dev)
{
    double ddlab;

    if (dev->dlab != 0x0000)
        ddlab = (double) dev->dlab;
    else
        ddlab = 65536.0;

    /* Bit period based on DLAB. */
    dev->transmit_period = (16000000.0 * ddlab) / dev->clock_src;
    if ((dev->ep.be != NULL) && (dev->ep.be->transmit_period != NULL))
        dev->ep.be->transmit_period(dev->ep.be->priv, dev->transmit_period);

    serial_push_format(dev);
}

void
serial_do_irq(serial_t *dev, int set)
{
    if (dev->irq_callback != NULL) {
        dev->irq_state = !!set;
        dev->irq_callback(!!set, dev->irq_priv);
        return;
    }

    if (dev->irq != 0xff) {
        if (set || (dev->irq_state != !!set))
            picint_common(1 << dev->irq, !!(dev->type >= SERIAL_16450), set, &dev->irq_state);
        if (dev->type < SERIAL_16450)
            dev->irq_state = !!set;
    }
}

/* Tells lsr_callback of a change of the LSR. */
static void
serial_lsr_changed(serial_t *dev)
{
    if ((dev->lsr_callback != NULL) && (dev->lsr != dev->lsr_told)) {
        dev->lsr_told = dev->lsr;
        dev->lsr_callback(dev, dev->lsr, dev->lsr_priv);
    }
}

void
serial_set_lsr_callback(serial_t *dev, void (*callback)(serial_t *serial, uint8_t lsr, void *priv), void *priv)
{
    dev->lsr_callback = callback;
    dev->lsr_priv     = priv;

    if (callback != NULL) {
        dev->lsr_told = dev->lsr;
        callback(dev, dev->lsr, priv);
    }
}

void
serial_update_ints(serial_t *dev)
{
    /* TODO: The IRQ priorities are 6 - we need to find a way to treat timeout and receive
             as equal and still somehow distinguish them. */
    uint8_t ier_map[7] = { 0x04, 0x01, 0x01, 0x02, 0x08, 0x40, 0x80 };
    uint8_t iir_map[7] = { 0x06, 0x0c, 0x04, 0x02, 0x00, 0x0e, 0x0a };

    dev->iir = (dev->iir & 0xf0) | 0x01;

    for (uint8_t i = 0; i < 7; i++) {
        if ((dev->ier & ier_map[i]) && (dev->int_status & (1 << i))) {
            dev->iir = (dev->iir & 0xf0) | iir_map[i];
            break;
        }
    }

    serial_do_irq(dev, !(dev->iir & 0x01) && ((dev->mctrl & 8) || dev->irq_direct));

    /* Every change of the LSR but the FIFOs' comes through here. */
    serial_lsr_changed(dev);
}

/*
   Whether the interrupt output goes straight to the IRQ, as on the PCjr or
   where a chip connects the UART itself, rather than through OUT2, which on
   a PC's serial port is the IRQ enable. A direct interrupt does not depend
   on OUT2.
 */
void
serial_set_irq_direct(serial_t *dev, int direct)
{
    dev->irq_direct = !!direct;
    serial_update_ints(dev);
}

static void
serial_clear_timeout(serial_t *dev)
{
    /* Disable timeout timer and clear timeout condition. */
    timer_disable(&dev->timeout_timer);
    dev->int_status &= ~SERIAL_INT_TIMEOUT;
    serial_update_ints(dev);
}

/*
   The receive timer polls the host character device, so it should run once
   per character, not once per bit: at 115200 baud that is the difference
   between 11520 and 115200 callbacks per second on the emulation thread.

   bits is 0 until the guest programs the LCR, and arming a timer with 0 is
   presumably why the multiplication was commented out, so assume a full
   10-bit frame until the guest says otherwise.

   Note by OBattler: I originally wrote the receive timer and the per-bit
   polling is intentional because the NT 3.x Logitech serial mouse driver
   likes writing the next byte at a very tight timing after the previous
   byte - changing it to per-byte timing delays the byte movement so much
   that it goes way out of specification, even breaking the Windows 9x
   modem detection.
 */
static double
serial_receive_period(const serial_t *dev)
{
    return dev->rx_period ? dev->rx_period : dev->transmit_period;
}

/* Take the modem status lines from what is plugged into the port, and latch
   the delta bits of the ones that changed. */
static void
serial_poll_status(serial_t *dev)
{
    uint8_t  prev_msr = dev->msr;
    uint32_t flags    = dev->ep.be->status(dev->ep.be->priv);
    uint8_t  mask     = CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_RI | CHAR_COM_DCD;

    dev->msr = (dev->msr & ~mask) | (flags & mask);
    mask &= ~CHAR_COM_RI;
    dev->msr |= ((prev_msr & mask) ^ (dev->msr & mask)) >> 4;
    if ((prev_msr & CHAR_COM_RI) && !(dev->msr & CHAR_COM_RI))
        dev->msr |= CHAR_COM_RI >> 4;
    if (dev->msr & 0x0f) {
        dev->int_status |= SERIAL_INT_MSR;
        serial_update_ints(dev);
    }
}

static void
serial_receive_timer(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    serial_log("serial_receive_timer()\n");

    timer_on_auto(&dev->receive_timer, serial_receive_period(dev));

    /* This timer runs once per bit, and a character takes dev->bits of them. */
    if (dev->rx_wait > 0)
        dev->rx_wait--;

    /* Only read when the receive shift register is free: it still holds the
       previous byte until the code below moves it into the FIFO, so reading
       unconditionally can overwrite input that was never delivered. */
    if ((dev->ep.be != NULL) && (dev->ep.be->read_byte != NULL) && (dev->out_new == 0xffff) && (dev->rx_wait == 0)) {
        int val = dev->ep.be->read_byte(dev->ep.be->priv);
        if (val >= 0) {
            serial_write_fifo(dev, (uint8_t) val);
            dev->rx_wait = dev->bits;
        }
    }

    /* The modem status lines do not change thousands of times a second, and
       querying them is not free on every host. Diagnostic loopback disconnects
       them from the MSR, so what is plugged in must not overwrite it. */
    dev->status_divider++;
    if (!(dev->mctrl & 0x10) && (dev->ep.be != NULL) && (dev->ep.be->status != NULL) && !(dev->status_divider & 0x3f))
        serial_poll_status(dev);

    if (dev->fifo_enabled) {
        /* FIFO mode. */
        if (dev->out_new != 0xffff) {
            /* We have received a byte into the RSR. */

            /* Clear FIFO timeout. */
            serial_clear_timeout(dev);

            fifo_write_evt((uint8_t) (dev->out_new & 0xff), dev->rcvr_fifo);
            dev->out_new = 0xffff;

#if 0
            pclog("serial_receive_timer(): lsr = %02X, ier = %02X, iir = %02X, int_status = %02X\n",
                  dev->lsr, dev->ier, dev->iir, dev->int_status);
#endif

            timer_on_auto(&dev->timeout_timer, 4.0 * dev->bits * dev->transmit_period);
        }
    } else {
        /* Non-FIFO mode. */
        if (dev->out_new != 0xffff) {
            /* We have received a byte into the RSR. */
            serial_log("Byte received: %04X\n", dev->out_new);

            /* Indicate overrun. */
            if (dev->lsr & 0x01)
                dev->lsr |= 0x02;

            dev->dat = (uint8_t) (dev->out_new & 0xff);
            dev->out_new = 0xffff;

            /* Raise Data Ready interrupt. */
            dev->lsr |= 0x01;
            dev->int_status |= SERIAL_INT_RECEIVE;
            if (dev->lsr & 0x02)
                dev->int_status |= SERIAL_INT_LSR;

            serial_update_ints(dev);
        }
    }
}

static void
write_fifo(serial_t *dev, uint8_t dat)
{
    serial_log("write_fifo(%08X, %02X, %i, %i)\n", dev, dat,
               (dev->type >= SERIAL_16550) && dev->fifo_enabled,
               ((dev->type >= SERIAL_16550) && dev->fifo_enabled) ?
               fifo_get_count(dev->rcvr_fifo) : 0);

    /* Do this here, because in non-FIFO mode, this is read directly. */
    dev->out_new = (uint16_t) dat;
}

static void
serial_receive_loopback_break(serial_t *dev)
{
    /* In diagnostic loopback a break delivers a zero character with
       the stop bit and any parity bit held low. */
    if (dev->fifo_enabled)
        fifo_write_evt(0x00, dev->rcvr_fifo);
    else {
        if (dev->lsr & 0x01)
            dev->lsr |= 0x02;
        dev->dat = 0x00;
        dev->lsr |= 0x01;
        dev->int_status |= SERIAL_INT_RECEIVE;
    }

    dev->lsr |= 0x18; /* Break and framing error. */
    /* For zero data only odd and mark parity expect a one. */
    if ((dev->lcr & 0x18) == 0x08)
        dev->lsr |= 0x04;
    dev->int_status |= SERIAL_INT_LSR;
    serial_update_ints(dev);
}

void
serial_write_fifo(serial_t *dev, uint8_t dat)
{
    serial_log("serial_write_fifo(%08X, %02X, %i, %i)\n", dev, dat,
               (dev->type >= SERIAL_16550) && dev->fifo_enabled,
               ((dev->type >= SERIAL_16550) && dev->fifo_enabled) ?
               fifo_get_count(dev->rcvr_fifo) : 0);

    if ((dev != NULL) && !(dev->mctrl & 0x10))
        write_fifo(dev, dat);
}

void
serial_transmit(serial_t *dev, uint8_t val)
{
    if (dev->mctrl & 0x10) {
        const unsigned int data_bits = 5 + (dev->lcr & 0x03);

        write_fifo(dev, val & ((1u << data_bits) - 1));
    } else if ((dev->ep.be != NULL) && (dev->ep.be->write_byte != NULL))
        dev->ep.be->write_byte(dev->ep.be->priv, val);
}

static void
serial_move_to_txsr(serial_t *dev)
{
    dev->txsr_empty = 0;
    if (dev->fifo_enabled) {
        /* NS16550A data sheet, 8.11: when the FIFO runs empty without having held two bytes at
           once since the last THRE, THRE comes a character time less the last stop bit later. */
        dev->tx_held = !dev->tx_burst && (fifo_get_count(dev->xmit_fifo) == 1);
        dev->txsr    = fifo_read_evt(dev->xmit_fifo);
    } else {
        dev->txsr = dev->thr;
        dev->thr  = 0;
        dev->thr_empty = 1;
        serial_xmit_d_empty_evt(dev);
    }

    dev->lsr &= ~0x40;
    serial_log("serial_move_to_txsr(): FIFO %sabled, FIFO pos = %i\n", dev->fifo_enabled ? "en" : "dis",
               fifo_get_count(dev->xmit_fifo) & 0x0f);

    if (!dev->fifo_enabled || (fifo_get_count(dev->xmit_fifo) == 0x0)) {
        /* Update interrupts to signal THRE and that TXSR is no longer empty. */
        serial_update_ints(dev);
    }
    if (!dev->fifo_enabled || (fifo_get_count(dev->xmit_fifo) == 0x0))
        dev->transmit_enabled &= ~1; /* Stop moving. */
    dev->transmit_enabled |= 2;      /* Start transmitting. */
}

static void
serial_process_txsr(serial_t *dev)
{
    serial_log("serial_process_txsr(): FIFO %sabled\n", dev->fifo_enabled ? "en" : "dis");
    serial_transmit(dev, dev->txsr);
    dev->txsr = 0;
    dev->txsr_empty = 1;
    /* Only TEMT changes: THRE and its interrupt came when the THR or the FIFO ran empty. */
    if (dev->lsr & 0x20)
        dev->lsr |= 0x40;
    /* A byte that is waiting follows at once, its start bit right after the stop bit:
       the bit of delay is only for a start from idle. */
    if (dev->fifo_enabled ? (fifo_get_count(dev->xmit_fifo) != 0x0) : !dev->thr_empty) {
        dev->baud_cycles = 1;
        serial_move_to_txsr(dev);
    } else {
        dev->baud_cycles = 0;
        dev->transmit_enabled &= ~3;
    }

    serial_update_ints(dev);
}

/* Transmit_enable flags:
        Bit 0 = Do move if set;
        Bit 1 = Do transmit if set. */
static void
serial_transmit_timer(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    if (dev->transmit_enabled & 3) {
        dev->baud_cycles++;

        /* The last stop bit starts: a THRE that was held back comes now. */
        if (dev->tx_held && (dev->transmit_enabled & 2) && (dev->baud_cycles >= dev->bits)) {
            dev->tx_held = 0;
            serial_xmit_d_empty_evt(dev);
            serial_update_ints(dev);
        }

        /* We have processed (1 + total bits) bit times, transmit the byte. */
        if ((dev->baud_cycles == (dev->bits + 1)) && (dev->transmit_enabled & 2))
            serial_process_txsr(dev);
        /*
           Norton Diagnostics waits for up to 2 bit periods, this is
           confirmed by the NS16550A timings graph, which shows operation
           as follows after a write to an idle transmitter: 1 bit of delay,
           then start bit, and the move from THR to TXSR.
         */
        else if ((dev->baud_cycles == 1) && ((dev->transmit_enabled & 3) == 1))
            serial_move_to_txsr(dev);

        if (dev->transmit_enabled & 3)
            timer_on_auto(&dev->transmit_timer, dev->transmit_period);
    } else {
        dev->baud_cycles = 0;
        return;
    }
}

static void
serial_timeout_timer(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    serial_log("serial_timeout_timer()\n");

    dev->lsr |= 0x01;
    dev->int_status |= SERIAL_INT_TIMEOUT;
    serial_update_ints(dev);
}

void
serial_device_timeout(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    serial_log("serial_device_timeout()\n");

    if (!dev->fifo_enabled) {
        dev->lsr |= 0x10;
        dev->int_status |= SERIAL_INT_LSR;
        serial_update_ints(dev);
    }
}

static void
serial_update_speed(serial_t *dev)
{
    serial_log("serial_update_speed(%lf)\n", dev->transmit_period);
    timer_on_auto(&dev->receive_timer, serial_receive_period(dev));

    if (dev->transmit_enabled & 3)
        timer_on_auto(&dev->transmit_timer, dev->transmit_period);

    if (timer_is_on(&dev->timeout_timer))
        timer_on_auto(&dev->timeout_timer, 4.0 * dev->bits * dev->transmit_period);
}

static void
serial_reset_fifo(serial_t *dev)
{
    dev->tx_held = 0;
    fifo_reset_evt(dev->xmit_fifo);
    fifo_reset_evt(dev->rcvr_fifo);

    /* Nothing left in the receiver FIFO to time out. */
    serial_clear_timeout(dev);
}

void
serial_set_dsr(serial_t *dev, uint8_t enabled)
{
    if (dev->mctrl & 0x10)
        return;

    dev->msr &= ~0x2;
    dev->msr |= ((dev->msr & 0x20) ^ ((!!enabled) << 5)) >> 4;
    dev->msr &= ~0x20;
    dev->msr |= (!!enabled) << 5;
    dev->msr_set &= ~0x20;
    dev->msr_set |= (!!enabled) << 5;

    if (dev->msr & 0x2) {
        dev->int_status |= SERIAL_INT_MSR;
        serial_update_ints(dev);
    }
}

void
serial_set_cts(serial_t *dev, uint8_t enabled)
{
    if (dev->mctrl & 0x10)
        return;

    dev->msr &= ~0x1;
    dev->msr |= ((dev->msr & 0x10) ^ ((!!enabled) << 4)) >> 4;
    dev->msr &= ~0x10;
    dev->msr |= (!!enabled) << 4;
    dev->msr_set &= ~0x10;
    dev->msr_set |= (!!enabled) << 4;

    if (dev->msr & 0x1) {
        dev->int_status |= SERIAL_INT_MSR;
        serial_update_ints(dev);
    }
}

void
serial_set_dcd(serial_t *dev, uint8_t enabled)
{
    if (dev->mctrl & 0x10)
        return;

    dev->msr &= ~0x8;
    dev->msr |= ((dev->msr & 0x80) ^ ((!!enabled) << 7)) >> 4;
    dev->msr &= ~0x80;
    dev->msr |= (!!enabled) << 7;
    dev->msr_set &= ~0x80;
    dev->msr_set |= (!!enabled) << 7;

    if (dev->msr & 0x8) {
        dev->int_status |= SERIAL_INT_MSR;
        serial_update_ints(dev);
    }
}

void
serial_set_ri(serial_t *dev, uint8_t enabled)
{
    uint8_t prev_state = !!(dev->msr & 0x40);
    if (dev->mctrl & 0x10)
        return;

    dev->msr &= ~0x40;
    dev->msr |= (!!enabled) << 6;
    dev->msr_set &= ~0x40;
    dev->msr_set |= (!!enabled) << 6;

    if (prev_state == 0 && (!!enabled) == 1) {
        dev->msr |= 0x4;
        dev->int_status |= SERIAL_INT_MSR;
        serial_update_ints(dev);

        /* A COM port's RI# also reaches the ACPI chipset's ring input, which
           can wake the machine (PIIX4 RI_STS, VIA RI_STS, ALi RING_STS). */
        acpi_gpe_event(ACPI_GPE_RI);
    }
}

int
serial_get_ri(serial_t *dev)
{
    return !!(dev->msr & (1 << 6));
}

void
serial_set_clock_src(serial_t *dev, double clock_src)
{
    dev->clock_src = clock_src;

    serial_transmit_period(dev);
    serial_update_speed(dev);
}

/* Split baud rates (VAXmate 0C80 bit 2): the receiver runs at a fixed rate
   while the transmitter keeps following the DLL/DLM divisor. A baud of 0
   clears the override. */
void
serial_set_split_rx(serial_t *dev, int baud)
{
    if (dev == NULL)
        return;

    dev->rx_period = baud ? (16000000.0 / (16.0 * (double) baud)) : 0.0;
}

void
serial_set_type(serial_t *dev, uint8_t type)
{
    dev->type = type;
}

void
serial_set_card_selected_feedback(serial_t *dev, uint8_t *reg_91)
{
    dev->reg_91 = reg_91;
}

void
serial_write(uint16_t addr, uint8_t val, void *priv)
{
    serial_t *dev = (serial_t *) priv;
    uint8_t   new_msr;
    uint8_t   old;

    serial_log("UART: [%04X:%08X] Write %02X to port %02X\n", CS, cpu_state.pc, val, addr);

    if (dev->reg_91 != NULL)
        *dev->reg_91 |= 0x01;

    cycles -= ISA_CYCLES(8);

    switch (addr & 7) {
        case 0:
            if (dev->lcr & 0x80) {
                dev->dlab = (dev->dlab & 0xff00) | val;
                serial_transmit_period(dev);
                serial_update_speed(dev);
                return;
            }

            if (dev->fifo_enabled && (fifo_get_count(dev->xmit_fifo) < 16)) {
                /* FIFO mode, begin transmitting. */
                if (!(dev->transmit_enabled & 3)) /* else it runs already: do not stretch the bit */
                    timer_on_auto(&dev->transmit_timer, dev->transmit_period);
                dev->transmit_enabled |= 1; /* Start moving. */
                dev->tx_held = 0;
                fifo_write_evt(val, dev->xmit_fifo);
                if (fifo_get_count(dev->xmit_fifo) >= 2)
                    dev->tx_burst = 1;
                /* The FIFO is no longer empty, which cleared the THRE interrupt in
                   int_status: update the IIR and the IRQ line to match. */
                serial_update_ints(dev);
            } else if (!dev->fifo_enabled) {
                /* Indicate THR is no longer empty. */
                dev->lsr &= 0x9f;
                dev->int_status &= ~SERIAL_INT_TRANSMIT;
                serial_update_ints(dev);

                /* Non-FIFO mode, begin transmitting. */
                if (!(dev->transmit_enabled & 3)) /* else it runs already: do not stretch the bit */
                    timer_on_auto(&dev->transmit_timer, dev->transmit_period);
                dev->transmit_enabled |= 1; /* Start moving. */
                dev->thr = val;
                dev->thr_empty = 0;
            }
            break;
        case 1:
            if (dev->lcr & 0x80) {
                dev->dlab = (dev->dlab & 0x00ff) | (val << 8);
                serial_transmit_period(dev);
                serial_update_speed(dev);
                return;
            }
            if ((val & 2) && (dev->lsr & 0x20))
                dev->int_status |= SERIAL_INT_TRANSMIT;
            dev->ier = val & 0xf;
            serial_update_ints(dev);
            break;
        case 2:
            if (dev->type >= SERIAL_16550) {
                if ((val ^ dev->fcr) & 0x01)
                    serial_reset_fifo(dev);
                dev->fcr          = val & 0xf9;
                dev->fifo_enabled = val & 0x01;
                /* TODO: When switching modes, shouldn't we reset the LSR
                         based on the new conditions? */
                if (!dev->fifo_enabled) {
                    fifo_reset(dev->xmit_fifo);
                    fifo_reset(dev->rcvr_fifo);
                    break;
                }
                if (val & 0x02) {
                    if (dev->fifo_enabled)
                        fifo_reset_evt(dev->rcvr_fifo);
                    else
                        fifo_reset(dev->rcvr_fifo);
                    /* The 16550 only signals a character timeout while
                       the receiver FIFO holds data. */
                    serial_clear_timeout(dev);
                }
                if (val & 0x04) {
                    dev->tx_held = 0;
                    if (dev->fifo_enabled)
                        fifo_reset_evt(dev->xmit_fifo);
                    else
                        fifo_reset(dev->xmit_fifo);
                }
                switch ((val >> 6) & 0x03) {
                    case 0:
                        fifo_set_trigger_len(dev->rcvr_fifo, 1);
                        break;
                    case 1:
                        fifo_set_trigger_len(dev->rcvr_fifo, 4);
                        break;
                    case 2:
                        fifo_set_trigger_len(dev->rcvr_fifo, 8);
                        break;
                    case 3:
                        fifo_set_trigger_len(dev->rcvr_fifo, 14);
                        break;

                    default:
                        break;
                }
                fifo_set_trigger_len(dev->xmit_fifo, 16);
                dev->out_new = 0xffff;
                serial_log("FIFO now %sabled\n", dev->fifo_enabled ? "en" : "dis");
            }
            break;
        case 3:
            old      = dev->lcr;
            dev->lcr = val;
            if ((old ^ val) & 0x3f) {
                /* Data bits + start bit. */
                dev->bits = ((dev->lcr & 0x03) + 5) + 1;
                /* Stop bits. */
                dev->bits++; /* First stop bit. */
                if (dev->lcr & 0x04)
                    dev->bits++; /* Second stop bit. */
                /* Parity bit. */
                if (dev->lcr & 0x08)
                    dev->bits++;

                serial_transmit_period(dev);
                serial_update_speed(dev);

                if ((dev->ep.be != NULL) && (dev->ep.be->set_lcr != NULL))
                    dev->ep.be->set_lcr(dev->ep.be->priv, dev->lcr);
            }
            if (!(old & 0x40) && (val & 0x40) && (dev->mctrl & 0x10))
                serial_receive_loopback_break(dev);
            if (((old ^ val) & 0x40) && (dev->ep.be != NULL) && (dev->ep.be->control != NULL))
                dev->ep.be->control(dev->ep.be->priv, (dev->mctrl & 0x03) | (val & 0x40));
            break;
        case 4:
            old = dev->mctrl;
            if ((val & 2) && !(dev->mctrl & 2)) {
                if ((dev->ep.be != NULL) && (dev->ep.be->rcr != NULL)) {
                    serial_log("RTS toggle callback\n");
                    dev->ep.be->rcr(dev->ep.be->priv);
                }
            }
            if ((dev->ep.be != NULL) && (dev->ep.be->dtr != NULL) && ((val ^ dev->mctrl) & 1))
                dev->ep.be->dtr(dev->ep.be->priv, val & 1);
            if (((dev->mctrl ^ val) & 0x03) && (dev->ep.be != NULL) && (dev->ep.be->control != NULL))
                dev->ep.be->control(dev->ep.be->priv, (val & 0x03) | (dev->lcr & 0x40));
            dev->mctrl = val & 0x1f;
            if (val & 0x10) {
                new_msr = (val & 0x0c) << 4;
                new_msr |= (val & 0x02) ? 0x10 : 0;
                new_msr |= (val & 0x01) ? 0x20 : 0;
                new_msr |= dev->msr & 0x0f;

                if ((dev->msr ^ new_msr) & 0x10)
                    new_msr |= 0x01;
                if ((dev->msr ^ new_msr) & 0x20)
                    new_msr |= 0x02;
                if ((dev->msr ^ new_msr) & 0x80)
                    new_msr |= 0x08;
                if ((dev->msr & 0x40) && !(new_msr & 0x40))
                    new_msr |= 0x04;

                dev->msr = new_msr;
            } else if (old & 0x10) {
                /*
                 * Leaving diagnostic loopback reconnects the MSR condition
                 * bits to the external modem-status inputs.  The transition
                 * also latches DCTS, DDSR, TERI, and DDCD exactly as an 8250
                 * input transition would.
                 */
                new_msr = (dev->msr_set & 0xf0) | (dev->msr & 0x0f);

                if ((dev->msr ^ new_msr) & 0x10)
                    new_msr |= 0x01;
                if ((dev->msr ^ new_msr) & 0x20)
                    new_msr |= 0x02;
                if ((dev->msr & 0x40) && !(new_msr & 0x40))
                    new_msr |= 0x04;
                if ((dev->msr ^ new_msr) & 0x80)
                    new_msr |= 0x08;

                dev->msr = new_msr;
            }

            /* A single write can change both the loopback inputs and the
               OUT2 gate for an already pending interrupt. */
            if (((old | val) & 0x10) && (dev->msr & 0x0f)) {
                dev->int_status |= SERIAL_INT_MSR;
                serial_update_ints(dev);
            } else if (((old ^ dev->mctrl) & 0x08) && !dev->irq_direct)
                serial_update_ints(dev);

            /* What is plugged in answers a change of DTR or RTS at once: a
               wrap plug ties them straight to the modem status inputs, and
               IBM's diagnostics read the MSR right after writing the MCR. */
            if (!(val & 0x10) && ((old ^ val) & 0x03) && (dev->ep.be != NULL) &&
                (dev->ep.be->control != NULL) && (dev->ep.be->status != NULL))
                serial_poll_status(dev);
            break;
        case 5:
            dev->lsr = (dev->lsr & 0xe0) | (val & 0x1f);
            if (dev->lsr & 0x01)
                dev->int_status |= SERIAL_INT_RECEIVE;
            if (dev->lsr & 0x1e)
                dev->int_status |= SERIAL_INT_LSR;
            if (dev->lsr & 0x20)
                dev->int_status |= SERIAL_INT_TRANSMIT;
            serial_update_ints(dev);
            break;
        case 6:
#if 0
            dev->msr = (val & 0xf0) | (dev->msr & 0x0f);
            dev->msr = val;
#endif
            /* The actual condition bits of the MSR are read-only, but the delta bits are
               undocumentedly writable, and the PCjr BIOS uses them to raise MSR interrupts. */
            dev->msr = (dev->msr & 0xf0) | (val & 0x0f);
            if (dev->msr & 0x0f)
                dev->int_status |= SERIAL_INT_MSR;
            else
                dev->int_status &= ~SERIAL_INT_MSR;
            serial_update_ints(dev);
            break;
        case 7:
            if (dev->type >= SERIAL_16450)
                dev->scratch = val;
            break;
        default:
            break;
    }
}

uint8_t
serial_read(uint16_t addr, void *priv)
{
    serial_t *dev = (serial_t *) priv;
    uint8_t   ret = 0;

    if (dev->reg_91 != NULL)
        *dev->reg_91 |= 0x01;

    cycles -= ISA_CYCLES(8);

    switch (addr & 7) {
        case 0:
            if (dev->lcr & 0x80) {
                ret = dev->dlab & 0xff;
                break;
            }

            if (dev->fifo_enabled) {
                /* FIFO mode. */
                serial_clear_timeout(dev);
                ret = fifo_read_evt(dev->rcvr_fifo);

                if (dev->lsr & 0x01)
                    timer_on_auto(&dev->timeout_timer, 4.0 * dev->bits * dev->transmit_period);
            } else {
                /* Non-FIFO mode. */
                ret = dev->dat;

                /* Always clear Data Ready interrupt. */
                dev->lsr &= 0xfe;
                dev->int_status &= ~SERIAL_INT_RECEIVE;
                serial_update_ints(dev);
            }

            serial_log("Read data: %02X\n", ret);
            break;
        case 1:
            if (dev->lcr & 0x80)
                ret = (dev->dlab >> 8) & 0xff;
            else
                ret = dev->ier;
            break;
        case 2:
            ret = dev->iir;
            if ((ret & 0xe) == 2) {
                dev->int_status &= ~SERIAL_INT_TRANSMIT;
                serial_update_ints(dev);
            }
            if (dev->fcr & 1)
                ret |= 0xc0;
            break;
        case 3:
            ret = dev->lcr;
            break;
        case 4:
            ret = dev->mctrl;
            break;
        case 5:
            ret = dev->lsr;
            if (dev->lsr & 0x02)
                fifo_clear_overrun(dev->rcvr_fifo);
            if (dev->lsr & 0x1f)
                dev->lsr &= ~0x1e;
            dev->int_status &= ~SERIAL_INT_LSR;
            serial_update_ints(dev);
            break;
        case 6:
            if (dev->mctrl & 0x10)
                ret = dev->msr;
            else
                ret = dev->msr | dev->msr_set;
            dev->msr &= ~0x0f;
            dev->int_status &= ~SERIAL_INT_MSR;
            serial_update_ints(dev);
            break;
        case 7:
            ret = dev->scratch;
            break;
        default:
            break;
    }

    serial_log("UART: [%04X:%08X] Read %02X from port %02X\n", CS, cpu_state.pc, ret, addr);
    return ret;
}

uint8_t
serial_get_shadow(serial_t *dev)
{
    uint8_t ret = dev->fcr;

    return ret;
}

void
serial_remove(serial_t *dev)
{
    if (dev == NULL)
        return;

    if (!com_ports[dev->inst].enabled)
        return;

    if (!dev->base_address)
        return;

    serial_log("Removing serial port %i at %04X...\n", dev->inst, dev->base_address);

    io_removehandler(dev->base_address, 0x0008,
                     serial_read, NULL, NULL, serial_write, NULL, NULL, dev);
    dev->base_address = 0x0000;
}

/*
   Moves the UART's interrupt output to another IRQ line, or to none (0xff).
   Like the multiplexer on a real chip, this drops it from the old line and
   raises it on the new one if an interrupt is pending, so that a level held
   on the old line is released.
 */
static void
serial_set_irq_line(serial_t *dev, uint8_t irq)
{
    if (irq == dev->irq)
        return;

    serial_do_irq(dev, 0);
    dev->irq = irq;
    serial_update_ints(dev);
}

void
serial_setup(serial_t *dev, uint16_t addr, uint8_t irq)
{
    serial_log("Adding serial port %i at %04X...\n", dev->inst, addr);

    if (dev == NULL)
        return;

    if (!com_ports[dev->inst].enabled)
        return;
    if (dev->base_address != 0x0000)
        serial_remove(dev);
    dev->base_address = addr;
    if (addr != 0x0000)
        io_sethandler(addr, 0x0008, serial_read, NULL, NULL, serial_write, NULL, NULL, dev);
    serial_set_irq_line(dev, irq);
}

void
serial_irq(serial_t *dev, const uint8_t irq)
{
    if (dev == NULL)
        return;

    serial_set_irq_line(dev, com_ports[dev->inst].enabled ? irq : 0xff);

    serial_log("Port %i IRQ = %02X\n", dev->inst, irq);
}

static void
serial_rcvr_d_empty_evt(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    dev->lsr = (dev->lsr & 0xfe) | (fifo_get_empty(dev->rcvr_fifo) ? 0 : 1);
    serial_lsr_changed(dev);
}

static void
serial_rcvr_d_overrun_evt(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    if (fifo_get_overrun(dev->rcvr_fifo)) {
        dev->lsr |= 0x02;
        dev->int_status |= SERIAL_INT_LSR;
    } else {
        /* The FIFO was reset: no interrupt may stay pending without an error. */
        dev->lsr &= ~0x02;
        if (!(dev->lsr & 0x1e))
            dev->int_status &= ~SERIAL_INT_LSR;
    }
    serial_update_ints(dev);
}

static void
serial_rcvr_d_ready_evt(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    dev->int_status = (dev->int_status & ~SERIAL_INT_RECEIVE) |
                      (fifo_get_ready(dev->rcvr_fifo) ? SERIAL_INT_RECEIVE : 0);
    serial_update_ints(dev);
}

static void
serial_xmit_d_empty_evt(void *priv)
{
    serial_t *dev = (serial_t *) priv;
    uint8_t is_empty = dev->fifo_enabled ? (fifo_get_empty(dev->xmit_fifo) && !dev->tx_held) : dev->thr_empty;

    if (is_empty)
        dev->tx_burst = 0;
    dev->lsr = (dev->lsr & 0x9f) | (is_empty << 5) | ((dev->txsr_empty && is_empty) << 6);
    dev->int_status = (dev->int_status & ~SERIAL_INT_TRANSMIT) | (is_empty ? SERIAL_INT_TRANSMIT : 0);
    serial_lsr_changed(dev);
}

static void
serial_speed_changed(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    serial_update_speed(dev);
}

/* ---- device side: what an in-machine device can do to this chip --------- */

static void
serial_chip_receive(void *chip, uint8_t byte)
{
    serial_write_fifo((serial_t *) chip, byte);
}

static int
serial_chip_can_receive(void *chip)
{
    serial_t *dev = (serial_t *) chip;

    if ((dev->type >= SERIAL_16550) && dev->fifo_enabled) {
        if (fifo_get_full(dev->rcvr_fifo))
            return 0;
    } else if (dev->lsr & 1) {
        return 0;
    }

    return dev->out_new == 0xffff;
}

static void
serial_chip_set_line(void *chip, uint32_t line, int on)
{
    serial_t *dev = (serial_t *) chip;

    switch (line) {
        case CHAR_COM_CTS:
            serial_set_cts(dev, on);
            break;
        case CHAR_COM_DSR:
            serial_set_dsr(dev, on);
            break;
        case CHAR_COM_DCD:
            serial_set_dcd(dev, on);
            break;
        case CHAR_COM_RI:
            serial_set_ri(dev, on);
            break;
        default:
            break;
    }
}

static int
serial_chip_get_line(void *chip, uint32_t line)
{
    serial_t *dev = (serial_t *) chip;

    if (line == CHAR_COM_DTR)
        return (dev->mctrl & 0x01) ? 1 : 0;
    if (line == CHAR_COM_RTS)
        return (dev->mctrl & 0x02) ? 1 : 0;

    return (dev->msr & line) ? 1 : 0;
}

static const serial_port_ops_t serial_chip_ops = {
    .can_receive = serial_chip_can_receive,
    .set_line    = serial_chip_set_line,
    .get_line    = serial_chip_get_line,
    .receive     = serial_chip_receive
};

/* The seam calls this after a backend is installed or released; push the line
   state at whatever is on the other side now. The storage stays in this chip. */
static void
serial_backend_changed(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    if ((dev->ep.be != NULL) && (dev->ep.be->control != NULL))
        dev->ep.be->control(dev->ep.be->priv, (dev->mctrl & 0x03) | (dev->lcr & 0x40));

    /* A backend attached after the guest set the port up (a hot-plugged
       device, or one whose chip came first) still needs the format. */
    serial_push_format(dev);
}

/* A device backend is attached when any of its callbacks is present. */
static int
serial_has_device(serial_t *dev)
{
    return (dev->ep.dev.rcr_callback != NULL) || (dev->ep.dev.dev_write != NULL) ||
           (dev->ep.dev.dtr_callback != NULL) || (dev->ep.dev.lcr_callback != NULL) ||
           (dev->ep.dev.transmit_period_callback != NULL);
}

static void
serial_close(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    if (serial_has_device(dev) || com_ports[dev->inst].char_port.type) {
        serial_endpoint_detach(&dev->ep);
        fifo_close(dev->rcvr_fifo);
    }

    if ((dev->inst < SERIAL_MAX) && (com_ports[dev->inst].ep == &dev->ep))
        com_ports[dev->inst].ep = NULL;

    /*
       Needed to avoid a segmentation fault at serial_devices_init() for any serial port
       that used be enabled and was then disabled.
     */
    com_ports[dev->inst].serial = NULL;

    free(dev);
}

static void
serial_reset_chip(serial_t *dev)
{
    timer_disable(&dev->transmit_timer);
    timer_disable(&dev->timeout_timer);
    timer_disable(&dev->receive_timer);

    dev->lsr = dev->thr = dev->mctrl = dev->rcr = 0x00;
    dev->iir = dev->ier = dev->lcr = dev->msr = 0x00;
    dev->dat = dev->int_status = dev->scratch = dev->fcr = 0x00;
    dev->fifo_enabled = dev->bits = 0x000;
    dev->data_bits = dev->baud_cycles = 0x00;
    dev->txsr = 0x00;
    dev->txsr_empty = 0x01;
    dev->tx_burst = 0x00;
    dev->tx_held = 0x00;
    dev->rx_wait = 0x00;
    dev->thr_empty = 0x0001;

    dev->dlab = dev->out_new = 0x0000;

    if (dev->rcvr_fifo != NULL)
        fifo_reset(dev->rcvr_fifo);

    serial_reset_port(dev);

    dev->dlab      = 96;
    dev->fcr       = 0x06;

    serial_transmit_period(dev);
    serial_update_speed(dev);
}

static void
serial_reset(void *priv)
{
    serial_t *dev = (serial_t *) priv;

    if (serial_has_device(dev) || com_ports[dev->inst].char_port.type)
        serial_reset_chip(dev);
}

static void *
serial_init(const device_t *info)
{
    serial_t *dev = (serial_t *) calloc(1, sizeof(serial_t));
    int orig_inst = next_inst;

    if (info->local & 0xFFF00000)
        next_inst = SERIAL_MAX - 1;

    dev->inst = next_inst;

    if (com_ports[next_inst].enabled || (info->local & 0xFFF00000)) {
        serial_log("Adding serial port %i...\n", next_inst);
        dev->type = info->local;

        serial_endpoint_init(&dev->ep, dev, &serial_chip_ops);
        dev->ep.on_attach = serial_backend_changed;
        dev->ep.serial    = dev;

        com_ports[next_inst].serial    = dev;
        com_ports[next_inst].ep        = &dev->ep;
        com_ports[next_inst].hotunplug = CHAR_PORT_DETACHED;

        /* A device that asked for this port before the chip existed gets its
           backend built now. */
        serial_device_attach(next_inst);

        if (info->local & 0xfff00000) {
            dev->base_address = info->local >> 20;
            dev->irq          = (info->local >> 16) & 0xF;
            io_sethandler(dev->base_address, 0x0008, serial_read, NULL, NULL, serial_write, NULL, NULL, dev);
            next_inst = orig_inst;
        } else if (next_inst == 6)
            serial_setup(dev, COM7_ADDR, COM7_IRQ);
        else if (next_inst == 5)
            serial_setup(dev, COM6_ADDR, COM6_IRQ);
        else if (next_inst == 4)
            serial_setup(dev, COM5_ADDR, COM5_IRQ);
        else if (next_inst == 3)
            serial_setup(dev, COM4_ADDR, COM4_IRQ);
        else if (next_inst == 2)
            serial_setup(dev, COM3_ADDR, COM3_IRQ);
        else if (next_inst == 1)
            serial_setup(dev, COM2_ADDR, COM2_IRQ);
        else if (next_inst == 0)
            serial_setup(dev, COM1_ADDR, COM1_IRQ);

        /* Default to 1200,N,7. */
        dev->dlab = 96;
        dev->fcr  = 0x06;
        dev->clock_src = 1843200.0;
        timer_add(&dev->transmit_timer, serial_transmit_timer, dev, 0);
        timer_add(&dev->timeout_timer, serial_timeout_timer, dev, 0);
        timer_add(&dev->receive_timer, serial_receive_timer, dev, 0);
        serial_transmit_period(dev);
        serial_update_speed(dev);

        dev->rcvr_fifo = fifo64_init();
        fifo_set_priv(dev->rcvr_fifo, dev);
        fifo_set_d_empty_evt(dev->rcvr_fifo, serial_rcvr_d_empty_evt);
        fifo_set_d_overrun_evt(dev->rcvr_fifo, serial_rcvr_d_overrun_evt);
        fifo_set_d_ready_evt(dev->rcvr_fifo, serial_rcvr_d_ready_evt);
        fifo_reset_evt(dev->rcvr_fifo);
        fifo_set_len(dev->rcvr_fifo, 16);

        dev->xmit_fifo = fifo64_init();
        fifo_set_priv(dev->xmit_fifo, dev);
        fifo_set_d_empty_evt(dev->xmit_fifo, serial_xmit_d_empty_evt);
        fifo_reset_evt(dev->xmit_fifo);
        fifo_set_len(dev->xmit_fifo, 16);

        serial_reset_port(dev);
    }

    if (!(info->local & 0xfff00000))
        next_inst++;

    return dev;
}

serial_t *
serial_card_open(int socket, void (*irq_callback)(int level, void *priv), void *priv)
{
    const int orig_inst = next_inst;

    next_inst                    = SERIAL_MAX + socket;
    com_ports[next_inst].enabled = 1;
    serial_t *dev = (serial_t *) serial_init(&ns16550_device);
    next_inst = orig_inst;

    dev->irq_callback = irq_callback;
    dev->irq_priv     = priv;

    return dev;
}

void
serial_card_reset(serial_t *dev)
{
    serial_reset_chip(dev);
}

void
serial_card_close(serial_t *dev)
{
    timer_disable(&dev->transmit_timer);
    timer_disable(&dev->timeout_timer);
    timer_disable(&dev->receive_timer);
    fifo_close(dev->rcvr_fifo);
    fifo_close(dev->xmit_fifo);

    com_ports[dev->inst].enabled = 0;
    com_ports[dev->inst].ep      = NULL;
    com_ports[dev->inst].serial  = NULL;
    free(dev);
}

void
serial_set_next_inst(int ni)
{
    next_inst = ni;
}

void
serial_standalone_init(void)
{
    const device_t *uart = serial_board_get_uart(serial_board_type);

    if ((serial_board_get_device(serial_board_type) == &robotron_ask_device) &&
        device_is_valid(&robotron_ask_device, machine)) {
        device_add(&robotron_ask_device);
        return;
    }

    if ((serial_board_get_device(serial_board_type) == &ibm_mca_serial_device) &&
        device_is_valid(&ibm_mca_serial_device, machine)) {
        device_add(&ibm_mca_serial_device);
        return;
    }

    if ((uart == NULL) || !device_is_valid(serial_board_get_device(serial_board_type), machine))
        return;

    while (next_inst < (SERIAL_MAX - 1))
        device_add_inst(uart, next_inst + 1);
}

const device_t ns8250_device = {
    .name          = "National Semiconductor 8250(-compatible) UART",
    .internal_name = "ns8250",
    .flags         = 0,
    .local         = SERIAL_8250,
    .init          = serial_init,
    .close         = serial_close,
    .reset         = serial_reset,
    .available     = NULL,
    .speed_changed = serial_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ns16450_device = {
    .name          = "National Semiconductor NS16450(-compatible) UART",
    .internal_name = "ns16450",
    .flags         = 0,
    .local         = SERIAL_16450,
    .init          = serial_init,
    .close         = serial_close,
    .reset         = serial_reset,
    .available     = NULL,
    .speed_changed = serial_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ns16550_device = {
    .name          = "National Semiconductor NS16550(-compatible) UART",
    .internal_name = "ns16550",
    .flags         = 0,
    .local         = SERIAL_16550,
    .init          = serial_init,
    .close         = serial_close,
    .reset         = serial_reset,
    .available     = NULL,
    .speed_changed = serial_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ns16650_device = {
    .name          = "Startech Semiconductor 16650(-compatible) UART",
    .internal_name = "ns16650",
    .flags         = 0,
    .local         = SERIAL_16650,
    .init          = serial_init,
    .close         = serial_close,
    .reset         = serial_reset,
    .available     = NULL,
    .speed_changed = serial_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ns16750_device = {
    .name          = "Texas Instruments 16750(-compatible) UART",
    .internal_name = "ns16750",
    .flags         = 0,
    .local         = SERIAL_16750,
    .init          = serial_init,
    .close         = serial_close,
    .reset         = serial_reset,
    .available     = NULL,
    .speed_changed = serial_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ns16850_device = {
    .name          = "Exar Corporation NS16850(-compatible) UART",
    .internal_name = "ns16850",
    .flags         = 0,
    .local         = SERIAL_16850,
    .init          = serial_init,
    .close         = serial_close,
    .reset         = serial_reset,
    .available     = NULL,
    .speed_changed = serial_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ns16950_device = {
    .name          = "Oxford Semiconductor NS16950(-compatible) UART",
    .internal_name = "ns16950",
    .flags         = 0,
    .local         = SERIAL_16950,
    .init          = serial_init,
    .close         = serial_close,
    .reset         = serial_reset,
    .available     = NULL,
    .speed_changed = serial_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
