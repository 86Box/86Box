/* Copyright holders: Sarah Walker
   see COPYING for more details
*/
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/fifo.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/lpt.h>
#include <86box/pic.h>
#include <86box/sound.h>
#include <86box/thread.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/plat.h>
#include <86box/plat_fallthrough.h>

#define LPT_SPINLOOP_THRESHOLD 16

extern double cpuclock;

static int    next_inst               = 0;
static int    lpt_3bc_used            = 0;

static lpt_t *lpt1;

lpt_port_t    lpt_ports[PARALLEL_MAX] = { 0 };

lpt_device_t  lpt_devs[PARALLEL_MAX];

#ifdef ENABLE_LPT_LOG
int lpt_do_log = ENABLE_LPT_LOG;

static void
lpt_log(const char *fmt, ...)
{
    va_list ap;

    if (lpt_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define lpt_log(fmt, ...)
#endif

static inline void
lpt_char_update_control(lpt_t *dev, uint32_t flags)
{
    if (dev->char_port.chardev.control && (dev->char_control != flags)) {
        dev->char_control = flags;
        dev->char_port.chardev.control(CHAR_RAW_CONTROL(flags), dev->char_port.chardev.priv);
    }
}

static void
lpt_char_pti_mode(lpt_t *dev, uint8_t mode, int latch)
{
    /* The 8-bit modes are only entered by pulsing nInit low. Without that pulse, the
       software is just reading the cable ID, which must not disturb the other end. */
    if (((mode & 0xed) == 0xe1) && !latch) {
        dev->char_pti_readout = (mode == 0xe1) ? 0xa : ((mode == 0xe3) ? 0x1 : 0xf);
        return;
    }

    dev->char_pti_mode    = mode;
    dev->char_pti_readout = 0xf; /* values are unknown but required for cable detection */
    switch (mode) {
        case 0xe0:
            dev->char_pti_readout = 0xc;
            break;

        case 0xe1:
            lpt_log("[W] PTI bidirectional receive mode\n");
            dev->char_pti_readout = 0xa;
            goto rx_setup_wait;

        case 0xe2:
            dev->char_pti_readout = 0x0;
            break;

        case 0xe3:
            lpt_log("[W] PTI ECP receive mode\n");
            dev->char_pti_readout = 0x1;
rx_setup_wait:
            /* Tell the transmitter to set up (!nFault|!nBusy) but not send data just yet (!Select). */
            if (dev->char_port.chardev.write) {
                lpt_char_update_control(dev, dev->char_control & ~CHAR_LPT_EPP);
                uint8_t buf = 0xf0;
                dev->char_port.chardev.write(&buf, sizeof(buf), dev->char_port.chardev.priv);
            }
            break;

        case 0xe5:
            lpt_log("[W] PTI 4-bit mode\n");
            break;

        case 0xf1:
            lpt_log("[W] PTI bidirectional transmit mode\n");
            goto tx_setup_wait;

        case 0xf3:
            lpt_log("[W] PTI ECP transmit mode\n");
tx_setup_wait:
            /* Assert nFault to wait for the receiver to set up. */
            dev->char_read |= 0x01;
            break;

        default:
            break;
    }
    lpt_log("[R] PTI %02X = %02X (status %02X)\n", mode, dev->char_pti_readout, dev->char_pti_readout << 3);
}

static void
lpt_char_write_data(uint8_t val, void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    /* Reset status read spin loop counter. */
    dev->char_spin_count = 0;

    if ((dev->char_port.chardev.flags & CHAR_LPT_PTI) && ((dev->ctrl & 0x0f) == 0x0e)) {
        /* PTI command mode. (SelectIn|nInit|autofd) */
        lpt_char_pti_mode(dev, val, 0);
    } else if (((dev->char_pti_mode & 0xed) == 0xe1) && (dev->ctrl & 0x08)) {
        /* PTI bidirectional/ECP modes: stop sending status updates until the receiver
           is set up (SelectIn goes low). This ensures the status we've sent upon
           entering a mode isn't overwritten by the E5 written after exiting command mode. */
        lpt_log("Not writing byte %02X due to status hold (ctrl=%02X ecr=%02X)\n", val, dev->ctrl, dev->ecr);
    } else if ((dev->char_port.chardev.flags & CHAR_LPT_USESTROBE) || (dev->char_pti_mode == 0xf1)) { /* PTI bidirectional transmit */
        /* Store data for strobe. */
        dev->char_write = val;
    } else {
        /* Write data immediately. */
        lpt_char_update_control(dev, dev->char_control & ~CHAR_LPT_EPP);
        dev->char_port.chardev.write(&val, sizeof(val), dev->char_port.chardev.priv);
    }
}

static void
lpt_char_strobe(uint8_t old, uint8_t val, void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    /* Write data on trailing edge. */
    if ((dev->char_port.chardev.flags & CHAR_LPT_USESTROBE) && !(val & 0x01) && (old & 0x01)) {
        lpt_char_update_control(dev, dev->char_control & ~CHAR_LPT_EPP);
        dev->char_port.chardev.write(&dev->char_write, sizeof(dev->char_write), dev->char_port.chardev.priv);
    }
}

static size_t
lpt_char_poll(lpt_t *dev, uint64_t *next)
{
    /* It's less likely that we get more than one byte at a time,
       but modern 64-bit CPUs give us a free transition check for 8. */
    uint8_t buf[8] = { 0 };
    int     input  = (dev->ext || dev->epp || (dev->ecp && (dev->ecr & 0xe0))) && (dev->ctrl & 0x20) && /* bidirectional/ECP input */
                     !((dev->char_pti_mode == 0xe1) && ((dev->ctrl & 0x0c) != 0x04)); /* PTI bidirectional receive not in progress (SelectIn || !nInit) */
    size_t  read;
    if (input) {
        if (dev->char_pti_mode == 0xe1) { /* PTI bidirectional receive in progress (!SelectIn && nInit) */
            /* Only read if a receive has been strobed and is pending. (autofd ^ !nBusy) */
            read = !(dev->ctrl & 0x02) ^ !(dev->char_read & 0x10);
        } else if (dev->ecp && (dev->ecr & 0xc0)) { /* ECP receive */
            read = fifo_get_remaining(dev->fifo);
            if (read > sizeof(buf))
                read = sizeof(buf);
        } else { /* regular bidirectional receive */
            read = 1;
        }
    } else { /* 4-bit receive */
        read = sizeof(buf);
    }
    uint64_t latch = TIMER_USEC * 100;
    if (LIKELY(read > 0)) {
        lpt_char_update_control(dev, dev->char_control & ~CHAR_LPT_EPP);
        read = dev->char_port.chardev.read(buf, read, dev->char_port.chardev.priv);
        if (read > 0) {
            lpt_log("Read %cb: %02X%c%02X%c%02X%c%02X%c%02X%c%02X%c%02X%c%02X",
                input ? '8': '4',
                buf[0], (read > 1) ? ' ' : '\0',
                buf[1], (read > 2) ? ' ' : '\0',
                buf[2], (read > 3) ? ' ' : '\0',
                buf[3], (read > 4) ? ' ' : '\0',
                buf[4], (read > 5) ? ' ' : '\0',
                buf[5], (read > 6) ? ' ' : '\0',
                buf[6], (read > 7) ? ' ' : '\0',
                buf[7]
            );
            lpt_log("\n");
            if (input) {
                for (size_t i = 0; i < read; i++)
                    lpt_write_to_fifo(dev, buf[i]);
                if (dev->char_pti_mode == 0xe1) {
                    /* PTI bidirectional receive: signal that the read operation has completed. */
                    if (dev->ctrl & 0x02)
                        buf[read - 1] |= 0x10; /* D4 == !nBusy */
                    else
                        buf[read - 1] &= ~0x10; /* !D4 == nBusy */
                }
                if (dev->ecp && (dev->ecr & 0xc0))
                    latch = (uint64_t) ((1000000.0 / 2500000.0) * (double) (TIMER_USEC * read));
                else
                    latch = TIMER_USEC * 2 * read;
            } else {
                uint64_t masked = AS_U64(buf[0]) & 0x0808080808080808ULL;
                uint64_t prev   = (masked << 8) | (dev->char_read & 0x08);
                if (~prev & masked)
                    lpt_irq(dev, 1);
#ifdef DROP_EMULATION_SPEED_INSTEAD
                if (dev->enable_irq) {
                    latch = TIMER_USEC * 2;
                }
#else
                latch = TIMER_USEC * 2;
#endif
            }
            dev->char_read = buf[read - 1];
        }
    } else if (input) {
        latch = TIMER_USEC;
    }

    /* PTI bidirectional mode: flush a write that has been strobed and is pending. */
    if ((dev->char_pti_mode == 0xf1) && ((dev->ctrl & 0x0c) == 0x04) && (!!(dev->ctrl & 0x02) ^ !(dev->char_read & 0x10))) {
        lpt_char_update_control(dev, dev->char_control & ~CHAR_LPT_EPP);
        if (dev->char_port.chardev.write(&dev->char_write, sizeof(dev->char_write), dev->char_port.chardev.priv)) {
            /* Signal that the write operation has completed. */
            if (dev->ctrl & 0x02)
                dev->char_read &= ~0x10; /* !D4 == nBusy */
            else
                dev->char_read |= 0x10; /* D4 == !nBusy */
        }
    }

    *next = latch;
    return read;
}

static void
lpt_char_callback(void *priv)
{
    lpt_t   *dev = (lpt_t *) priv;
    uint64_t latch;

    lpt_char_poll(dev, &latch);
    timer_advance_u64(&dev->char_timer, latch);
}

/* Trigger a read outside the timer if the guest appears to be waiting for a
   response by spin-looping status reads. Strictest loop limits for reference:
   - DirectParallel Connection Monitor (paralink.vxd): 4096 spins with no wait
   - Windows DCC (ptilink.sys 1.1.0.0): 4096 spins with 1us wait
   - Linux PLIP >=1.1.20: 500 spins with 1us wait
                 <1.1.20: 4 jiffies (40ms?)
   - Crynwr DOS PLIP: 137ms */
static void
lpt_char_spin(lpt_t *dev)
{
    if (++dev->char_spin_count < LPT_SPINLOOP_THRESHOLD)
        return;
    dev->char_spin_count = 0;

    uint64_t latch;
    size_t   read = lpt_char_poll(dev, &latch);

    /* The other end runs on host time, while the guest's loop limit runs on emulated time,
       which goes by a lot faster in bursts. Keep emulated time from getting ahead of host
       time while the guest is waiting. A difference of over 1 ms since the last check means
       the guest was not spinning, so start over from there. */
    if (!read) {
        uint64_t now   = plat_get_ns();
        int64_t  ahead = (int64_t) ((double) (tsc - dev->char_spin_tsc) * (1000000000.0 / cpuclock)) - (int64_t) (now - dev->char_spin_ns);
        if ((ahead > 1000000) || (ahead < -1000000)) {
            dev->char_spin_ns  = now;
            dev->char_spin_tsc = tsc;
        } else if (ahead > 0) {
#ifdef _WIN32
            /* Sleeping takes 1 ms at the very least, so keep polling instead. */
            while (!lpt_char_poll(dev, &latch) && ((plat_get_ns() - now) < (uint64_t) ahead))
                ;
#else
            usleep((ahead / 1000) + 1);
            lpt_char_poll(dev, &latch);
#endif
        }
    }

    /* This read replaces the timer's next one. */
    timer_set_delay_u64(&dev->char_timer, latch);
}

static void
lpt_char_write_ctrl(uint8_t val, void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    /* Reset status read spin loop counter. */
    dev->char_spin_count = 0;

    if ((dev->char_port.chardev.flags & CHAR_LPT_PTI) && ((val & 0x0f) == 0x0e)) { /* PTI command mode (SelectIn|nInit|autofd) */
        lpt_char_pti_mode(dev, dev->dat, (dev->ctrl & 0x0f) == 0x0a);
    } else if ((dev->char_pti_mode & 0xef) == 0xe1) { /* PTI bidirectional modes */
        /* Tell the other end to begin bidirectional transfer (Select|!nBusy) once SelectIn goes low. */
        if ((dev->ctrl & 0x08) && !(val & 0x08)) {
            lpt_char_update_control(dev, dev->char_control & ~CHAR_LPT_EPP);
            uint8_t buf = 0xf2;
            dev->char_port.chardev.write(&buf, sizeof(buf), dev->char_port.chardev.priv);
        }

        /* Strobe data on autofd edge if !SelectIn && nInit. */
        if (((dev->ctrl & 0x0c) == 0x04) && ((dev->ctrl ^ val) & 0x02)) {
            /* Signal that the read/write operation is pending. */
            if (!!(val & 0x02) ^ !(dev->char_pti_mode & 0x10))
                dev->char_read |= 0x10; /* D4 == !nBusy */
            else
                dev->char_read &= ~0x10; /* !D4 == nBusy */
        }
    } else {
        lpt_char_update_control(dev, (dev->char_control & ~0xff00) | ((uint16_t) val << 8));
        if (dev->char_port.chardev.write)
            lpt_char_strobe(dev->ctrl, val, dev);
    }
}

static uint8_t
lpt_char_read_status(void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    if ((dev->char_port.chardev.flags & CHAR_LPT_PTI) && ((dev->ctrl & 0x0f) == 0x0e)) { /* PTI command mode */
        return dev->char_pti_readout << 3;
    } else if (dev->char_port.chardev.flags & (CHAR_LPT_NIBBLE | CHAR_LPT_PTI)) {
        lpt_char_spin(dev);
        return (dev->char_read << 3) ^ (CHAR_RAW_STATUS(0) >> 8);
    } else if (dev->char_port.chardev.status) {
        return CHAR_RAW_STATUS(dev->char_port.chardev.status(dev->char_port.chardev.priv)) >> 8;
    } else {
        return 0xff;
    }
}

static void
lpt_char_epp_write_data(uint8_t is_addr, uint8_t val, void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    lpt_char_update_control(dev, (dev->char_control & ~CHAR_LPT_EPP) | (is_addr ? CHAR_LPT_EPP_ADDR : CHAR_LPT_EPP_DATA));
    dev->char_port.chardev.write(&val, sizeof(val), dev->char_port.chardev.priv);
}

static void
lpt_char_epp_request_read(uint8_t is_addr, void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    lpt_char_update_control(dev, (dev->char_control & ~CHAR_LPT_EPP) | (is_addr ? CHAR_LPT_EPP_ADDR : CHAR_LPT_EPP_DATA));
    dev->char_port.chardev.read(&dev->in_dat, sizeof(dev->in_dat), dev->char_port.chardev.priv);
}

/* The level of the -ACK pin, for a character device that reports its status
   lines as they are. */
static int
lpt_char_ack_level(const lpt_t *dev)
{
    if (!dev->char_port.attached || (dev->char_port.chardev.status == NULL) ||
        (dev->char_port.chardev.flags & (CHAR_LPT_NIBBLE | CHAR_LPT_PTI)))
        return -1;

    return !!(dev->char_port.chardev.status(dev->char_port.chardev.priv) & CHAR_LPT_ACK);
}

/* Something like a wrap plug moves -ACK as soon as the guest writes the data
   or control register. The interrupt comes when -ACK goes from active to
   inactive, also where the same write turns the interrupt enable on. */
static void
lpt_char_check_ack(lpt_t *dev)
{
    const int ack = lpt_char_ack_level(dev);

    if (ack < 0)
        return;

    if (ack && !dev->char_ack)
        lpt_irq(dev, 1);

    dev->char_ack = ack;
}

void
lpt_devices_init(void)
{
    for (uint8_t i = 0; i < PARALLEL_MAX; i++) {
        /* Leave non-hotunpluggable ports and their devices alone. */
        if (lpt_ports[i].hotunplug >= CHAR_PORT_NOHOTUNPLUG)
            continue;

        memset(&(lpt_devs[i]), 0x00, sizeof(lpt_device_t));

        lpt_ports[i].hotunplug = CHAR_PORT_DETACHED;

        lpt_t *lpt = lpt_ports[i].lpt;
        if (!lpt)
            continue;

        memset(&lpt->char_port, 0x00, sizeof(lpt->char_port));
        if (lpt_ports[i].device) {
            lpt->char_port.type = CHAR_PORT_LPT;
            snprintf(lpt->char_port.name, sizeof(lpt->char_port.name), "LPT%i", i + 1);
            const device_t *device = char_get_device(lpt_ports[i].device);
            char_init(&lpt->char_port, device, i + 1);
            if (lpt->char_port.attached) {
                /* Attach character device shim. */
                lpt->char_control = -1; /* force update on first control write */
                lpt_attach_ex(i,
                    lpt->char_port.chardev.write ? lpt_char_write_data : NULL,
                    (lpt->char_port.chardev.control || (lpt->char_port.chardev.flags & (CHAR_LPT_USESTROBE | CHAR_LPT_PTI))) ? lpt_char_write_ctrl : NULL,
                    (lpt->char_port.chardev.write && (lpt->char_port.chardev.flags & CHAR_LPT_USESTROBE)) ? lpt_char_strobe : NULL,
                    (lpt->char_port.chardev.status || (lpt->char_port.chardev.flags & (CHAR_LPT_NIBBLE | CHAR_LPT_PTI))) ? lpt_char_read_status : NULL,
                    NULL, /* read_ctrl */
                    lpt->char_port.chardev.write ? lpt_char_epp_write_data : NULL,
                    lpt->char_port.chardev.read ? lpt_char_epp_request_read : NULL,
                    lpt
                );
                if (lpt->char_port.chardev.read)
                    timer_set_delay_u64(&lpt->char_timer, (uint64_t) (2.0 * (double) TIMER_USEC));
                lpt_char_update_control(lpt, (lpt->char_control & ~0xff00) | ((uint16_t) lpt->ctrl << 8));
                lpt->char_ack = (lpt_char_ack_level(lpt) > 0);
            }

            /* This port is hotunpluggable if the device allows it, unless further lpt_attach attempts are made. */
            if ((device->flags & DEVICE_HOTPLUG_OUT) && (lpt_ports[i].hotunplug >= CHAR_PORT_NOHOTUNPLUG))
                lpt_ports[i].hotunplug = CHAR_PORT_HOTUNPLUG;
        }
    }
}

void *
lpt_attach_ex(int     port,
              void    (*write_data)(uint8_t val, void *priv),
              void    (*write_ctrl)(uint8_t val, void *priv),
              void    (*strobe)(uint8_t old, uint8_t val, void *priv),
              uint8_t (*read_status)(void *priv),
              uint8_t (*read_ctrl)(void *priv),
              void    (*epp_write_data)(uint8_t is_addr, uint8_t val, void *priv),
              void    (*epp_request_read)(uint8_t is_addr, void *priv),
              void    *priv)
{
    /* Make sure this port becomes non-hotunpluggable if a hotunpluggable dropdown
       device and a non-hotunpluggable external device are both trying to claim it. */
    uint8_t hotunplug         = lpt_ports[port].hotunplug;
    lpt_ports[port].hotunplug = CHAR_PORT_NOHOTUNPLUG;
    if (hotunplug != CHAR_PORT_DETACHED)
        return NULL;

    lpt_devs[port].write_data       = write_data;
    lpt_devs[port].write_ctrl       = write_ctrl;
    lpt_devs[port].strobe           = strobe;
    lpt_devs[port].read_status      = read_status;
    lpt_devs[port].read_ctrl        = read_ctrl;
    lpt_devs[port].epp_write_data   = epp_write_data;
    lpt_devs[port].epp_request_read = epp_request_read;
    lpt_devs[port].priv             = priv;

    return lpt_ports[port].lpt;
}

void
lpt_devices_close(int hotplug)
{
    for (uint8_t i = 0; i < PARALLEL_MAX; i++) {
        /* Leave non-hotunpluggable ports and their devices alone in a hotplug operation. */
        if (hotplug && (lpt_ports[i].hotunplug >= CHAR_PORT_NOHOTUNPLUG))
            continue;
        lpt_ports[i].hotunplug = CHAR_PORT_DETACHED;

        memset(&(lpt_devs[i]), 0x00, sizeof(lpt_device_t));

        if (lpt_ports[i].lpt) {
            memset(&lpt_ports[i].lpt->char_port, 0x00, sizeof(lpt_ports[i].lpt->char_port));

            timer_disable(&lpt_ports[i].lpt->char_timer);
        }
    }
}

void
lpt_devices_reset(void)
{
    /* Only close the dropdown devices of the ports that lpt_devices_close() and lpt_devices_init()
       will go through. A port where another device also asked for the port, such as a tape drive's
       Ditto, is left alone by them, and closing its device would leave the port calling into it. */
    for (uint8_t i = 0; i < PARALLEL_MAX; i++) {
        if (lpt_ports[i].hotunplug < CHAR_PORT_NOHOTUNPLUG)
            device_close_by_flags_inst(DEVICE_LPT | DEVICE_HOTPLUG_OUT, i + 1);
    }

    lpt_devices_close(1);

    lpt_devices_init();
}

static uint8_t
lpt_get_ctrl_raw(const lpt_t *dev)
{
    uint8_t ret;

    if (dev->dt && dev->dt->read_ctrl && dev->dt->priv)
        ret = (dev->dt->read_ctrl(dev->dt->priv) & 0xef) | dev->enable_irq;
    else
        ret = 0xc0 | dev->ctrl | dev->enable_irq;

    /* A port whose data direction comes from an output enable outside the
       port has no direction bit of its own. */
    if (dev->oe_is_dir)
        ret = (ret & 0xdf) | (dev->output_enabled ? 0x00 : 0x20);

    return ret;
}

static uint8_t
lpt_is_epp(const lpt_t *dev)
{
    return (dev->epp || ((dev->ecp) && ((dev->ecr & 0xe0) == 0x80)));
}

static uint8_t
lpt_get_ctrl(const lpt_t *dev)
{
    uint8_t ret = lpt_get_ctrl_raw(dev);

    if (!dev->ecp && !dev->epp)
        ret |= 0x20;

    return ret;
}

static void lpt_fifo_deliver(lpt_t *dev);

static void
lpt_write_fifo(lpt_t *dev, const uint8_t val, const uint8_t tag)
{
    /*
     * Real ECP hardware holds the ISA cycle until the FIFO has room, so a host
     * `rep outsb` cannot outrun it. Nothing here models that stall, and without
     * this a full FIFO would silently discard the byte. Deliver one queued byte
     * instead: the same thing the drain timer does, at the moment the stall
     * would have happened. Narrowed to a device implementing the ECP forward
     * path, so chardev and DMA behaviour are unchanged.
     */
    if (fifo_get_full(dev->fifo) && dev->ecp && dev->dt && dev->dt->priv &&
        (dev->dt->ecp_write_data != NULL)) {
        lpt_fifo_deliver(dev);
    }

    if (!fifo_get_full(dev->fifo)) {
        fifo_write_evt_tagged(tag, val, dev->fifo);

        if (!timer_is_enabled(&dev->fifo_out_timer))
            timer_set_delay_u64(&dev->fifo_out_timer, (uint64_t) ((1000000.0 / 2500000.0) * (double) TIMER_USEC));
    }
}

static void
lpt_ecp_update_irq(lpt_t *dev)
{
    if (dev->irq == 0xff)
        return;
    else if (!(dev->ecr & 0x04) && ((dev->fifo_stat | dev->dma_stat) & 0x04))
        picintlevel(1 << dev->irq, &dev->irq_state);
    else
        picintclevel(1 << dev->irq, &dev->irq_state);
}

static void
lpt_strobe(lpt_t *dev, const uint8_t val)
{
    if (dev->output_enabled && dev->dt && dev->dt->strobe && dev->dt->priv)
        dev->dt->strobe(dev->strobe, val, dev->dt->priv);

    dev->strobe = val;
}

/* Hand one queued FIFO byte to the attached device. Called from the drain
   timer and, when the FIFO is full, straight from the port write. */
static void
lpt_fifo_deliver(lpt_t *dev)
{
    uint8_t       tag = 0x00;
    const uint8_t val = fifo_read_evt_tagged(&tag, dev->fifo);

    lpt_log("FIFO: %02X, TAG = %02X\n", val, tag);

    /*
     * Tag 0x00 is an ECP ADDRESS cycle - the byte the host wrote to base+0
     * while in an ECP mode. A device that offers ecp_write_addr is commanded
     * through it; the EPAT bridge takes 0x80/0xC0/0xA0 there and will not
     * move a byte of payload until it has seen one.
     */
    if ((tag == 0x00) && dev->output_enabled && dev->dt &&
        dev->dt->priv && dev->ecp && dev->dt->ecp_write_addr) {
        dev->dt->ecp_write_addr(val, dev->dt->priv);
    }

    if (tag == 0x01) {
        /*
         * In an ECP FIFO mode a device that offers ecp_write_data gets the
         * byte there instead: its write_data() path is framed for SPP block
         * transfers and cannot recognise an ECP payload byte arriving
         * without that framing.
         */
        if (dev->output_enabled && dev->dt && dev->dt->priv &&
            dev->ecp && ((dev->ecr & 0xe0) != 0x00) &&
            dev->dt->ecp_write_data) {
            dev->dt->ecp_write_data(val, dev->dt->priv);
        } else if (dev->output_enabled && dev->dt && dev->dt->write_data && dev->dt->priv) {
            dev->dt->write_data(val, dev->dt->priv);
        }

        lpt_strobe(dev, 1);
        lpt_strobe(dev, 0);
    }
}

static void
lpt_fifo_out_callback(void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    if ((dev->ecr & 0xe0) != 0xc0)  switch (dev->state) {
        default:
            break;

        case LPT_STATE_READ_DMA:
            ;
            int ret = 0xff;

            if (dev->dma == 0xff)
                ret = DMA_NODATA;
            else
                ret = dma_channel_read(dev->dma);

            if (ret != DMA_NODATA) {
                fifo_write_evt_tagged(0x01, (uint8_t) (ret & 0xff), dev->fifo);

                if (ret & DMA_OVER)
                    /* Internal flag to indicate we have finished the DMA reads. */
                    dev->dma_stat = 0x08;
            } else
                /* Clear bit 2 in order to make it clear we're waiting for DMA. */
                dev->fifo_stat &= 0xfb;

            /* Poll at a slower rate while the DMA controller has nothing for us. */
            timer_advance_u64(&dev->fifo_out_timer,
                              (uint64_t) (((ret == DMA_NODATA) ? 10.0 : (1000000.0 / 2500000.0)) * (double) TIMER_USEC));

            if (dev->dma_stat || fifo_get_full(dev->fifo))
                dev->state = LPT_STATE_WRITE_FIFO;
            break;

        case LPT_STATE_WRITE_FIFO:
            if (!fifo_get_empty(dev->fifo))
                lpt_fifo_deliver(dev);

            if (((dev->ecr & 0xe0) != 0xc0) && (dev->ecr & 0x08)) {
                if (fifo_get_empty(dev->fifo)) {
                    if (dev->dma_stat) {
                        /* Now actually set the external flag. */
                        dev->dma_stat = 0x04;
                        dev->state = LPT_STATE_IDLE;
                        lpt_ecp_update_irq(dev);
                    } else {
                        dev->state = LPT_STATE_READ_DMA;

                        timer_advance_u64(&dev->fifo_out_timer,
                                          (uint64_t) ((1000000.0 / 2500000.0) * (double) TIMER_USEC));
                    }
                } else
                    timer_advance_u64(&dev->fifo_out_timer,
                                      (uint64_t) ((1000000.0 / 2500000.0) * (double) TIMER_USEC));
            } else if (!fifo_get_empty(dev->fifo))
                timer_advance_u64(&dev->fifo_out_timer,
                                  (uint64_t) ((1000000.0 / 2500000.0) * (double) TIMER_USEC));
            break;
    }
}

static void
lpt_fifo_d_ready_evt(void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    if (!(dev->ecr & 0x08)) {
        if (((dev->ecr & 0xe0) == 0xc0) || ((dev->ecr & 0xe0) == 0x40) ||
            (lpt_get_ctrl_raw(dev) & 0x20))
            dev->fifo_stat = fifo_get_ready(dev->fifo) ? 0x04 : 0x00;
        else
            dev->fifo_stat = fifo_get_ready(dev->fifo) ? 0x00 : 0x04;
    }

    lpt_ecp_update_irq(dev);
}

void
lpt_write(const uint16_t port, const uint8_t val, void *priv)
{
    lpt_t *dev  = (lpt_t *) priv;
    uint16_t    mask = 0x0407;

    lpt_log("[W] %04X = %02X (ECR = %02X)\n", port, val, dev->ecr);

    /* This is needed so the parallel port at 3BC works. */
    if (dev->addr & 0x0004)
        mask = 0x0403;

    switch (port & mask) {
        case 0x0000:
            if (dev->ecp) {
                if (((dev->ecr & 0xe0) == 0x40) || ((dev->ecr & 0xe0) == 0x60) ||
                    ((dev->ecr & 0xe0) == 0xc0))
                    /* AFIFO */
                    lpt_write_fifo(dev, val, 0x00);
                /*
                 * DATAR drives the pins in the standard, PS/2 and EPP modes;
                 * the latter two are bidirectional and need the direction bit
                 * clear. SD120PPD.SYS leaves the ECR in EPP mode and talks to
                 * its bridge through DATAR.
                 */
                else if ((!(dev->ecr & 0xc0) || ((dev->ecr & 0xe0) == 0x80)) &&
                         (!(dev->ecr & 0xe0) || !(lpt_get_ctrl_raw(dev) & 0x20)) &&
                         dev->output_enabled && dev->dt && dev->dt->write_data && dev->dt->priv)
                    /* DATAR */
                    dev->dt->write_data(val, dev->dt->priv);
                dev->dat = val;
            } else {
                /* DTR */
                if (dev->output_enabled &&
                    (!(dev->ext || dev->epp) || !(lpt_get_ctrl_raw(dev) & 0x20)) && dev->dt &&
                    dev->dt->write_data && dev->dt->priv)
                    dev->dt->write_data(val, dev->dt->priv);
                dev->dat = val;
            }
            lpt_char_check_ack(dev);
            break;

        case 0x0001:
            break;

        case 0x0002:
            /* A bidirectional port still latches DTR writes while its pins are
               inputs. Drive that latched byte before an output-mode strobe. */
            if (dev->output_enabled && (dev->ext || dev->epp) && !dev->oe_is_dir &&
                (dev->ctrl & 0x20) && !(val & 0x20) && dev->dt &&
                dev->dt->write_data && dev->dt->priv)
                dev->dt->write_data(dev->dat, dev->dt->priv);

            if (dev->output_enabled && dev->dt && dev->dt->write_ctrl && dev->dt->priv)
                dev->dt->write_ctrl(val, dev->dt->priv);
            dev->ctrl       = val;
            dev->strobe     = val & 0x01;
            dev->autofeed   = val & 0x02;
            dev->enable_irq = val & 0x10;
            if (!(val & 0x10) && (dev->irq != 0xff))
                picintc(1 << dev->irq);
            dev->irq_state  = 0;
            lpt_char_check_ack(dev);
            break;

        case 0x0003:
            if (lpt_is_epp(dev)) {
                if (dev->output_enabled && dev->dt && dev->dt->epp_write_data && dev->dt->priv)
                    dev->dt->epp_write_data(1, val, dev->dt->priv);
            }
            break;

        case 0x0004 ... 0x0007:
            if (lpt_is_epp(dev)) {
                if (dev->output_enabled && dev->dt && dev->dt->epp_write_data && dev->dt->priv)
                    dev->dt->epp_write_data(0, val, dev->dt->priv);
            }
            break;

        case 0x0404:
            if (dev->cfg_regs_enabled) {
                switch (dev->eir) {
                    case 0x00:
                        dev->ext_regs[0x00] = val & 0x31;
                        break;
                    case 0x02:
                        dev->ext_regs[0x02] = val & 0xd0;
                        if (dev->ext_regs[0x02] & 0x80)
                            dev->ecr        = dev->ret_ecr;
                        else  switch (dev->ret_ecr & 0xe0) {
                            case 0x00: case 0x20:
                            case 0x80:
                                dev->ecr = (dev->ret_ecr & 0x1f) | 0x60;
                                break;
                        }
                        break;
                    case 0x04:
                        dev->ext_regs[0x00] = val & 0x37;
                        break;
                    case 0x05:
                        dev->ext_regs[0x00] = val;
                        dev->cnfga_readout  = (val & 0x80) ? 0x1c : 0x14;
                        dev->cnfgb_readout  = (dev->cnfgb_readout & 0xc0) | (val & 0x3b);
                        break;
                }
                break;
            } else
                fallthrough;
        case 0x0400:
            /* Reset status read spin loop counter. */
            dev->char_spin_count = 0;

            switch (dev->ecr >> 5) {
                default:
                    break;
                case 2: case 6:
                    lpt_write_fifo(dev, val, 0x01);
                    break;
                case 3:
                    if (!(lpt_get_ctrl_raw(dev) & 0x20))
                        lpt_write_fifo(dev, val, 0x01);
                    break;
            }
            break;

        case 0x0402: case 0x0406:
            if ((val & 0xc0) == 0x40) { /* FIFO modes */
                if (((dev->ecr & 0x0c) != 0x08) && ((val & 0x0c) == 0x08)) { /* transition to dmaEn && !serviceIntr */
                    dev->dma_stat = 0x00;
                    dev->state = LPT_STATE_READ_DMA;
                } else if ((val & 0x0c) != 0x08) /* !dmaEn || serviceIntr */
                    dev->state = LPT_STATE_WRITE_FIFO;
                if (((dev->char_pti_mode & 0xef) == 0xe3) && dev->char_port.chardev.write) {
                    /* PTI ECP modes: tell the other end to begin ECP transfer (Select).
                       There's a control write (nInit|ackIntEn) right before this ECR
                       write, but we're not taking any chances with code block boundaries. */
                    lpt_char_update_control(dev, dev->char_control & ~CHAR_LPT_EPP);
                    uint8_t buf = 0xe2;
                    dev->char_port.chardev.write(&buf, sizeof(buf), dev->char_port.chardev.priv);
                    dev->char_pti_mode = 0x00;
                }
                if (!timer_is_enabled(&dev->fifo_out_timer))
                    timer_set_delay_u64(&dev->fifo_out_timer, (uint64_t) ((1000000.0 / 2500000.0) * (double) TIMER_USEC));
            } else { /* non-FIFO modes */
                if ((dev->ecr & 0xc0) && !(val & 0xc0)) /* reset FIFO on transition to standard or PS/2 */
                    fifo_reset(dev->fifo);
                dev->state = LPT_STATE_IDLE;
                if (timer_is_enabled(&dev->fifo_out_timer))
                    timer_disable(&dev->fifo_out_timer);
            }
            if (dev->ext_regs[0x02] & 0x80)
                dev->ecr = val;
            else  switch (val & 0xe0) {
                case 0x00: case 0x20:
                case 0x80:
                    dev->ecr = (val & 0x1f) | 0x60;
                    break;
            }
            dev->ret_ecr = val;
            lpt_fifo_d_ready_evt(dev); /* update fifo_stat and IRQ */
            break;

        case 0x0403: case 0x0407:
            if (dev->cfg_regs_enabled)
                dev->eir = val & 0x07;
            break;

        default:
            break;
    }
}

void
lpt_write_to_fifo(void *priv, const uint8_t val)
{
    lpt_t *dev = (lpt_t *) priv;

    if (dev->ecp) {
        if (((dev->ecr & 0xe0) == 0x20) && (lpt_get_ctrl_raw(dev) & 0x20))
            dev->in_dat = val;
        else if (((dev->ecr & 0xe0) == 0x40) && !fifo_get_full(dev->fifo))
            fifo_write_evt_tagged(0x01, val, dev->fifo);
        else if (((dev->ecr & 0xe0) == 0xc0) && !fifo_get_full(dev->fifo))
            fifo_write_evt_tagged(0x01, val, dev->fifo);
        else if (((dev->ecr & 0xe0) == 0x60) && (lpt_get_ctrl_raw(dev) & 0x20) &&
            !fifo_get_full(dev->fifo))
            fifo_write_evt_tagged(0x01, val, dev->fifo);

        if (((dev->ecr & 0xe0) != 0xc0) && ((dev->ecr & 0x0c) == 0x08) && (dev->dma != 0xff)) {
            const int ret = dma_channel_write(dev->dma, val);

            if (ret & DMA_OVER)
                dev->dma_stat |= 0x04;
        }
    } else {
        if ((dev->ext || dev->epp) && (lpt_get_ctrl_raw(dev) & 0x20))
            dev->in_dat = val;
    }
}

void
lpt_write_to_dat(void *priv, const uint8_t val)
{
    lpt_t *dev = (lpt_t *) priv;

    dev->in_dat = val;
}

static uint8_t
lpt_read_fifo(const lpt_t *dev)
{
    uint8_t ret = 0xff;

    if (!fifo_get_empty(dev->fifo))
        ret = fifo_read(dev->fifo);

    return ret;
}

uint8_t
lpt_read_status(lpt_t *dev)
{
    uint8_t     low_bits = 0x07;
    uint8_t     ret;

    if (dev->ext) {
        low_bits = 0x03 | (dev->irq_state ? 0x00 : 0x04);
        if (dev->irq != 0xff)
            picintclevel(1 << dev->irq, &dev->irq_state);
        dev->irq_state = 0;
    }
    if (dev->epp || dev->ecp) {
        low_bits = lpt_is_epp(dev) ? 0x02 : 0x03;
        if (lpt_get_ctrl_raw(dev) & 0x10)
            low_bits |= (dev->irq_state ? 0x00 : 0x04);
        else
            low_bits |= 0x04;
    }

    if (dev->dt && dev->dt->read_status && dev->dt->priv)
        ret = (dev->dt->read_status(dev->dt->priv) & 0xf8) | low_bits;
    else
        ret = 0xd8 | low_bits;

    return ret;
}

uint8_t
lpt_read_ecp_mode(lpt_t *dev)
{
    return ((dev->ret_ecr & 0xe0) == 0x60) ? 0x60 : 0x00;
}

uint8_t
lpt_read(const uint16_t port, void *priv)
{
    lpt_t    *dev  = (lpt_t *) priv;
    uint16_t  mask = 0x0407;
    uint8_t   ret  = 0xff;

    /* This is needed so the parallel port at 3BC works. */
    if (dev->addr & 0x0004)
        mask = 0x0403;

    switch (port & mask) {
        case 0x0000:
            if (dev->ecp) {
                if (dev->ecr & 0xc0) {
                    if (((dev->ecr & 0xe0) == 0xc0) && !fifo_get_empty(dev->fifo)) {
                        uint8_t tag = 0x00;
                        ret = fifo_read_evt_tagged(&tag, dev->fifo);
                    } else if (((dev->ecr & 0xe0) == 0x60) && !(lpt_get_ctrl_raw(dev) & 0x20) &&
                               !fifo_get_empty(dev->fifo)) {
                        uint8_t tag = 0x00;
                        ret = fifo_read_evt_tagged(&tag, dev->fifo);
                    } else if ((dev->ecr & 0xe0) == 0xe0) {
                        /* The Windows Direct Cable Connection driver (at least ptilink.sys 1.1.0.0)
                           has a bug where it reads data instead of cnfgA in configuration mode while
                           probing the ECP FIFO. This is undefined, and the code doesn't like it if
                           impID is not 1 (8-bit FIFO), so hardware must be aliasing cnfgA to data. */
                        ret = dev->cnfga_readout;
                    }
                } else
                    ret = (lpt_get_ctrl_raw(dev) & 0x20) ? dev->in_dat : dev->dat;
            } else {
                /* DTR */
                ret = (lpt_get_ctrl_raw(dev) & 0x20) ? dev->in_dat : dev->dat;
            }
            break;

        case 0x0001:
            ret = lpt_read_status(dev);
            break;

        case 0x0002:
            ret = lpt_get_ctrl(dev);
            if (dev->ecp)
                ret = (ret & 0xfc) | (dev->ctrl & 0x03);
            break;

        case 0x0003:
            if (lpt_is_epp(dev)) {
                if (dev->dt && dev->dt->epp_request_read && dev->dt->priv)
                    dev->dt->epp_request_read(1, dev->dt->priv);
                ret = dev->in_dat;
            }
            break;

        case 0x0004 ... 0x0007:
            if (lpt_is_epp(dev)) {
                if (dev->dt && dev->dt->epp_request_read && dev->dt->priv)
                    dev->dt->epp_request_read(0, dev->dt->priv);
                ret = dev->in_dat;
            }
            break;

        case 0x0404:
            if (dev->cfg_regs_enabled) {
                switch (dev->eir) {
                    default:
                        ret = 0xff;
                        break;
                    case 0x00: case 0x02:
                    case 0x04: case 0x05:
                        ret = dev->ext_regs[dev->eir];
                        break;
                }
                break;
            } else
                fallthrough;
        case 0x0400:
            /* Reset status read spin loop counter. */
            dev->char_spin_count = 0;

            switch (dev->ecr >> 5) {
                default:
                    break;
                case 3:
                    if (lpt_get_ctrl_raw(dev) & 0x20) {
                        /*
                         * Real FIFO content first - that is the chardev
                         * passthrough. An attached emulated device supplies a
                         * byte on demand when the FIFO has none, which is the
                         * only route it has: nothing fills the FIFO on its
                         * behalf.
                         */
                        if (!fifo_get_empty(dev->fifo))
                            ret = lpt_read_fifo(dev);
                        else if ((dev->dt != NULL) &&
                                 (dev->dt->ecp_read_data != NULL) &&
                                 (dev->dt->priv != NULL)) {
                            ret = dev->dt->ecp_read_data(dev->dt->priv);
                        }
                    }
                    break;
                case 6:
                    /* TFIFO */
                    if (!fifo_get_empty(dev->fifo))
                        ret = fifo_read_evt(dev->fifo);
                    break;
                case 7:
                    /* CNFGA */
                    ret = dev->cnfga_readout;
                    break;
            }
            break;

        case 0x0405:
            if (dev->cfg_regs_enabled) {
                ret = 0x00;
                break;
            } else
                fallthrough;
        case 0x0401:
            if ((dev->ecr & 0xe0) == 0xe0) {
                /* CNFGB */
                ret = dev->cnfgb_readout | (dev->irq_state ? 0x40 : 0x00);
            }
            break;

        case 0x0402: case 0x0406:
            /* Also perform the status spin loop check on ECR reads. */
            if (timer_is_enabled(&dev->char_timer))
                lpt_char_spin(dev);

            ret = (dev->ret_ecr & 0xfc);

            if ((dev->ecr & 0xe0) > 0x20) {
                ret |= dev->fifo_stat | (dev->dma_stat & 0x04);
                if (fifo_get_full(dev->fifo))
                    ret |= 0x02;
                else
                    ret &= ~0x02;
                if (fifo_get_empty(dev->fifo))
                    ret |= 0x01;
                else
                    ret &= ~0x01;
            } else
                ret |= 0x01;
            break;

        case 0x0403: case 0x0407:
            if (dev->cfg_regs_enabled)
                ret = dev->eir;
            break;

        default:
            break;
    }

    lpt_log("[R] %04X = %02X\n", port, ret);

    return ret;
}

uint8_t
lpt_read_port(lpt_t *dev, const uint16_t reg)
{
    return lpt_read(reg, dev);
}

void
lpt_irq(void *priv, const int raise)
{
    lpt_t *dev = (lpt_t *) priv;

    /* The ECP service interrupt shares this line. Don't let a device's nAck pulse
       take it down before the CPU gets to see it. */
    if (dev->ecp && ((dev->ecr & 0xc0) == 0x40) && !(dev->ecr & 0x04) &&
        ((dev->fifo_stat | dev->dma_stat) & 0x04))
        return;

    if (dev->enable_irq) {
        if (dev->irq != 0xff) {
            if (dev->ext || dev->epp) {
                if (raise)
                    picintlevel(1 << dev->irq, &dev->irq_state);
                else
                    picintclevel(1 << dev->irq, &dev->irq_state);
            } else {
                if (raise)
                    picint(1 << dev->irq);
                else
                    picintc(1 << dev->irq);
            }
        }

        if (!(dev->ext || dev->epp) || (dev->irq == 0xff))
            dev->irq_state = raise;
    } else {
        if (dev->irq != 0xff) {
            if (dev->ext || dev->epp)
                picintclevel(1 << dev->irq, &dev->irq_state);
            else
                picintc(1 << dev->irq);
        }

        dev->irq_state = 0;
    }
}

void
lpt_set_ext(lpt_t *dev, const uint8_t ext)
{
    if (lpt_ports[dev->id].enabled)
        dev->ext = ext;
}

void
lpt_set_output_enabled(lpt_t *dev, const uint8_t enabled)
{
    /* Where the output enable is also the data direction, turning the
       drivers back on puts the latched byte on the pins. */
    if (dev->oe_is_dir && enabled && !dev->output_enabled && dev->dt &&
        dev->dt->write_data && dev->dt->priv)
        dev->dt->write_data(dev->dat, dev->dt->priv);

    dev->output_enabled = !!enabled;
}

/* The data direction of the port follows its output enable instead of bit 5
   of the control register, which then does nothing. */
void
lpt_set_oe_is_dir(lpt_t *dev, const uint8_t oe_is_dir)
{
    if (lpt_ports[dev->id].enabled)
        dev->oe_is_dir = !!oe_is_dir;
}

void
lpt_set_ecp(lpt_t *dev, const uint8_t ecp)
{
    if (lpt_ports[dev->id].enabled)
        dev->ecp = ecp;
}

void
lpt_set_epp(lpt_t *dev, const uint8_t epp)
{
    if (lpt_ports[dev->id].enabled)
        dev->epp = epp;
}

void
lpt_set_lv2(lpt_t *dev, const uint8_t lv2)
{
    if (lpt_ports[dev->id].enabled)
        dev->lv2 = lv2;
}

void
lpt_set_fifo_threshold(lpt_t *dev, const int threshold)
{
    if (lpt_ports[dev->id].enabled)
        fifo_set_trigger_len(dev->fifo, threshold);
}

void
lpt_set_cfg_regs_enabled(lpt_t *dev, const uint8_t cfg_regs_enabled)
{
    if (lpt_ports[dev->id].enabled)
        dev->cfg_regs_enabled = cfg_regs_enabled;
}

void
lpt_set_cnfga_readout(lpt_t *dev, const uint8_t cnfga_readout)
{
    if (lpt_ports[dev->id].enabled)
        dev->cnfga_readout = cnfga_readout;
}

void
lpt_set_cnfgb_readout(lpt_t *dev, const uint8_t cnfgb_readout)
{
    if (lpt_ports[dev->id].enabled)
        dev->cnfgb_readout = (dev->cnfgb_readout & 0xc0) | (cnfgb_readout & 0x3f);
}

void
lpt_port_setup(lpt_t *dev, const uint16_t port)
{
    if (lpt_ports[dev->id].enabled) {
        if ((dev->addr != 0x0000) && (dev->addr != 0xffff)) {
            io_removehandler(dev->addr, 0x0008, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
            io_removehandler(dev->addr + 0x0400, 0x0007, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
        }
        if ((port != 0x0000) && (port != 0xffff)) {
            lpt_log("Set handler: %04X-%04X\n", port, port + 0x0003);
            io_sethandler(port, 0x0003, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
            if (dev->epp)
                io_sethandler(port + 0x0003, 0x0005, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
            if (dev->ecp || dev->lv2) {
                io_sethandler(port + 0x0400, 0x0003, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
                if (dev->epp)
                    io_sethandler(port + 0x0404, 0x0003, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
            }
        }
        dev->addr = port;
    } else
        dev->addr = 0xffff;
}

void
lpt_port_irq(lpt_t *dev, const uint8_t irq)
{
    if (lpt_ports[dev->id].enabled)
        dev->irq = irq;
    else
        dev->irq = 0xff;

    lpt_log("Port %i IRQ = %02X\n", dev->id, irq);
}

void
lpt_port_dma(lpt_t *dev, const uint8_t dma)
{
    if (lpt_ports[dev->id].enabled)
        dev->dma = dma;
    else
        dev->dma = 0xff;

    lpt_log("Port %i DMA = %02X\n", dev->id, dma);
}

void
lpt1_dma(const uint8_t dma)
{
    if (lpt1 != NULL)
        lpt_port_dma(lpt1, dma);
}

void
lpt_port_remove(lpt_t *dev)
{
    if (lpt_ports[dev->id].enabled && (dev->addr != 0xffff)) {
        io_removehandler(dev->addr, 0x0008, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
        io_removehandler(dev->addr + 0x0400, 0x0007, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);

        dev->addr = 0xffff;
    }
}

void
lpt1_remove_ams(lpt_t *dev)
{
    if (dev->enabled)
        io_removehandler(dev->addr + 1, 0x0002, lpt_read, NULL, NULL, lpt_write, NULL, NULL, dev);
}

void
lpt_speed_changed(void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    if (timer_is_enabled(&dev->fifo_out_timer)) {
        timer_disable(&dev->fifo_out_timer);
        timer_set_delay_u64(&dev->fifo_out_timer, (uint64_t) ((1000000.0 / 2500000.0) * (double) TIMER_USEC));
    }
}

/* Copy the state that belongs to the emulator rather than to the port registers: the FIFO,
   the timers (which can be on the active timer list) and the attached character device,
   whose timer keeps calling into it. */
static void
lpt_copy_host_state(lpt_t *dst, const lpt_t *src)
{
    dst->id             = src->id;
    dst->dt             = src->dt;
    dst->fifo           = src->fifo;
    dst->char_read      = src->char_read;
    dst->char_control   = src->char_control;
    dst->char_ack       = src->char_ack;
    dst->char_port      = src->char_port;
    dst->fifo_out_timer = src->fifo_out_timer;
    dst->char_timer     = src->char_timer;
}

/* Copy what the Super I/O or the machine sets up through lpt_port_setup(), lpt_port_irq(),
   lpt_port_dma() and the lpt_set_*() calls, except the address, which needs its I/O handlers. */
static void
lpt_copy_config_state(lpt_t *dst, const lpt_t *src)
{
    dst->irq              = src->irq;
    dst->dma              = src->dma;
    dst->ext              = src->ext;
    dst->epp              = src->epp;
    dst->ecp              = src->ecp;
    dst->lv2              = src->lv2;
    dst->output_enabled   = src->output_enabled;
    dst->oe_is_dir        = src->oe_is_dir;
    dst->cfg_regs_enabled = src->cfg_regs_enabled;
}

void
lpt_port_zero(lpt_t *dev)
{
    lpt_t temp = { 0 };

    temp.irq = dev->irq;
    lpt_copy_host_state(&temp, dev);

    if (lpt_ports[dev->id].enabled)
        lpt_port_remove(dev);

    memset(dev, 0x00, sizeof(lpt_t));

    dev->addr           = 0xffff;
    dev->output_enabled = 1;
    dev->irq            = temp.irq;
    lpt_copy_host_state(dev, &temp);

    if (machine_has_bus(machine, MACHINE_BUS_MCA))
        dev->ext = 1;
}

static void
lpt_close(void *priv)
{
    lpt_t *dev = (lpt_t *) priv;

    if (lpt_ports[dev->id].enabled) {
        fifo_close(dev->fifo);
        dev->fifo       = NULL;

        timer_disable(&dev->fifo_out_timer);
        timer_disable(&dev->char_timer);
    }

    if (lpt_ports[dev->id].lpt_init != NULL) {
        free(lpt_ports[dev->id].lpt_init);
        lpt_ports[dev->id].lpt_init = NULL;
    }

    if (lpt1 == dev)
        lpt1 = NULL;

    free(dev);
}

static void
lpt_reset(void *priv)
{
    lpt_t      *dev = (lpt_t *) priv;
    const lpt_t cfg = *dev;

    if (lpt_ports[dev->id].enabled)
        if (timer_is_enabled(&dev->fifo_out_timer))
            timer_disable(&dev->fifo_out_timer);

    lpt_port_zero(dev);

    if (lpt_ports[dev->id].enabled) {
        if (dev->irq_state) {
            if (dev->irq == 0xff)
                dev->irq_state = 0x00;
            else {
                picintclevel(dev->irq, &dev->irq_state);
                picintc(dev->irq);
            }
        }

        if (lpt_ports[dev->id].lpt_init == NULL) {
            dev->enable_irq       = 0x00;
            dev->cfg_regs_enabled = 0;
            dev->ext              = !!(machine_has_bus(machine, MACHINE_BUS_MCA));
            dev->epp              = 0;
            dev->ecp              = 0;
            dev->ecr              = 0x15;
            dev->ret_ecr          = 0x15;
            dev->dat              = 0xff;
            dev->fifo_stat        = 0x00;
            dev->dma_stat         = 0x00;

            memset(dev->ext_regs, 0x00, 8);
            dev->ext_regs[0x02]   = 0x80;
            dev->ext_regs[0x04]   = 0x07;
            dev->cnfga_readout   &= 0xf7;
        }
    }

    const lpt_t *init = lpt_ports[dev->id].lpt_init;
    if (init != NULL) {
        /* Go back to the registers the port had after init. Keep the address, IRQ, DMA and
           modes it had before the reset, and set its I/O handlers up again, which
           lpt_port_zero() removed. Those belong to the Super I/O, which resets them itself if
           it has a reset. One that has none would otherwise find a port that it disabled
           decoding the init address again. */
        lpt_t temp = *dev;

        memcpy(dev, init, sizeof(lpt_t));
        lpt_copy_host_state(dev, &temp);
        lpt_copy_config_state(dev, &cfg);

        dev->addr = 0xffff;
        lpt_port_setup(dev, cfg.addr);
    }
}

static void *
lpt_init(const device_t *info)
{
    lpt_t *dev = (lpt_t *) calloc(1, sizeof(lpt_t));
    int orig_inst   = next_inst;
    int dev_inst    = device_get_instance();

    const uint16_t default_ports[PARALLEL_MAX] = { LPT1_ADDR, LPT2_ADDR, LPT_MDA_ADDR, LPT4_ADDR };
    const uint8_t  default_irqs[PARALLEL_MAX]  = { LPT1_IRQ, LPT2_IRQ, LPT_MDA_IRQ, LPT4_IRQ };

    if (info->local & 0xFFF00000)
        next_inst = PARALLEL_MAX - 1;
    else if (dev_inst > 0)
        next_inst = dev_inst - 1;

    dev->id = next_inst;

    if (lpt_ports[next_inst].enabled || (info->local & 0xFFF00000)) {
        lpt_log("Adding parallel port %i...\n", next_inst);
        dev->dt                  = &(lpt_devs[next_inst]);
        lpt_ports[next_inst].lpt = dev;

        dev->fifo                = NULL;
        memset(&dev->fifo_out_timer, 0x00, sizeof(pc_timer_t));
        memset(&dev->char_timer, 0x00, sizeof(pc_timer_t));

        lpt_port_zero(dev);

        dev->addr             = 0xffff;
        dev->irq              = 0xff;
        if ((jumpered_internal_ecp_dma >= 0) && (jumpered_internal_ecp_dma != 4))
            dev->dma              = jumpered_internal_ecp_dma;
        else
            dev->dma              = 0xff;
        dev->enable_irq       = 0x00;
        dev->cfg_regs_enabled = 0;
        dev->ext              = 0;
        dev->epp              = 0;
        dev->ecp              = 0;
        dev->ecr              = 0x15;
        dev->ret_ecr          = 0x15;
        dev->cnfga_readout    = 0x10;
        dev->cnfgb_readout    = 0x00;

        memset(dev->ext_regs, 0x00, 8);
        dev->ext_regs[0x02]   = 0x80;

        if (lpt_ports[dev->id].enabled) {
            if (info->local & 0xfff00000) {
                lpt_port_setup(dev, info->local >> 20);
                lpt_port_irq(dev, (info->local >> 16) & 0xF);
                next_inst          = orig_inst;
            } else {
                if (info->local & 1u) {
                    /* Native (for example PC-98 PPI) board: backend only. */
                } else if ((dev->id == 2) && (lpt_3bc_used)) {
                    lpt_port_setup(dev, LPT1_ADDR);
                    lpt_port_irq(dev, LPT1_IRQ);
                } else {
                    lpt_port_setup(dev, default_ports[dev->id]);
                    lpt_port_irq(dev, default_irqs[dev->id]);
                }
                if (dev_inst > 0)
                    next_inst          = orig_inst;
            }

            dev->fifo       = fifo16_init();

            fifo_set_trigger_len(dev->fifo, 8);

            fifo_set_d_ready_evt(dev->fifo, lpt_fifo_d_ready_evt);
            fifo_set_priv(dev->fifo, dev);

            timer_add(&dev->fifo_out_timer, lpt_fifo_out_callback, dev, 0);
            timer_add(&dev->char_timer, lpt_char_callback, dev, 0);
        }

        lpt_ports[dev->id].lpt_init = (lpt_t *) calloc(1, sizeof(lpt_t));
        memcpy(lpt_ports[dev->id].lpt_init, dev, sizeof(lpt_t));
    } else
        lpt_ports[dev->id].lpt_init = NULL;

    if (!(info->local & 0xfff00000))
        next_inst++;

    if (lpt1 == NULL)
        lpt1 = dev;

    return dev;
}

void
lpt_set_ecp_read_data(lpt_t *dev, uint8_t (*ecp_read_data)(void *priv))
{
    if ((dev != NULL) && (dev->dt != NULL))
        dev->dt->ecp_read_data = ecp_read_data;
}

void
lpt_set_ecp_write_data(lpt_t *dev, void (*ecp_write_data)(uint8_t val, void *priv))
{
    if ((dev != NULL) && (dev->dt != NULL))
        dev->dt->ecp_write_data = ecp_write_data;
}

void
lpt_set_ecp_write_addr(lpt_t *dev, void (*ecp_write_addr)(uint8_t val, void *priv))
{
    if ((dev != NULL) && (dev->dt != NULL))
        dev->dt->ecp_write_addr = ecp_write_addr;
}

void
lpt_set_next_inst(int ni)
{
    next_inst = ni;
}

int
lpt_get_3bc_used(void)
{
    return lpt_3bc_used;
}

void
lpt_set_3bc_used(int is_3bc_used)
{
    lpt_3bc_used = is_3bc_used;
}

void
lpt_standalone_init(void)
{
    while (next_inst < (PARALLEL_MAX - 1))
        device_add_inst(&lpt_port_device, next_inst + 1);
}

void
lpt_ports_reset(void)
{
    for (int i = 0; i < PARALLEL_MAX; i++)
        lpt_ports[i].lpt = NULL;
}

const device_t lpt_port_device = {
    .name          = "Parallel Port",
    .internal_name = "lpt",
    .flags         = 0,
    .local         = 0,
    .init          = lpt_init,
    .close         = lpt_close,
    .reset         = lpt_reset,
    .available     = NULL,
    .speed_changed = lpt_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t lpt_port_native_device = {
    .name          = "Native Parallel Port Backend",
    .internal_name = "lpt_native",
    .flags         = DEVICE_ONBOARD,
    .local         = 1,
    .init          = lpt_init,
    .close         = lpt_close,
    .reset         = lpt_reset,
    .speed_changed = lpt_speed_changed
};
