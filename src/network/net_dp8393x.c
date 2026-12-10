/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the National Semiconductor DP8393x (SONIC /
 *          SONIC-T) Ethernet controller core.
 *
 * Authors: Herve Poussineau (QEMU)
 *          Adapted for 86Box
 *
 *          Copyright 2008-2009 Herve Poussineau.
 *          Copyright 2026 86Box contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/net_dp8393x.h>

#ifdef ENABLE_DP8393X_LOG
int dp8393x_do_log = ENABLE_DP8393X_LOG;

static void
dp8393x_log(const char *fmt, ...)
{
    va_list ap;

    if (dp8393x_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define dp8393x_log(fmt, ...)
#endif

static uint32_t
dp8393x_crc32_fcs(const uint8_t *buf, uint32_t size)
{
    uint32_t crc = 0xffffffff;

    for (uint32_t i = 0; i < size; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
    }

    return crc ^ 0xffffffff;
}

static uint32_t
dp8393x_cdp(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_URRA] << 16) | s->regs[SONIC_CDP];
}

static uint32_t
dp8393x_crba(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_CRBA1] << 16) | s->regs[SONIC_CRBA0];
}

static uint32_t
dp8393x_crda(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_URDA] << 16) | (s->regs[SONIC_CRDA] & SONIC_DESC_ADDR);
}

static uint32_t
dp8393x_rbwc(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_RBWC1] << 16) | s->regs[SONIC_RBWC0];
}

static uint32_t
dp8393x_rrp(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_URRA] << 16) | s->regs[SONIC_RRP];
}

static uint32_t
dp8393x_tsa(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_TSA1] << 16) | s->regs[SONIC_TSA0];
}

static uint32_t
dp8393x_ttda(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_UTDA] << 16) | (s->regs[SONIC_TTDA] & SONIC_DESC_ADDR);
}

static uint32_t
dp8393x_wt(const dp8393x_t *s)
{
    return ((uint32_t) s->regs[SONIC_WT1] << 16) | s->regs[SONIC_WT0];
}

static uint16_t
dp8393x_get(dp8393x_t *s, uint32_t addr, int offset)
{
    uint8_t buf[4];

    if (s->regs[SONIC_DCR] & SONIC_DCR_DW) {
        addr += (uint32_t) offset << 2;
        s->mem_read(s->priv, addr, buf, 4);
        if (s->big_endian)
            return ((uint16_t) buf[2] << 8) | buf[3];
        else
            return ((uint16_t) buf[1] << 8) | buf[0];
    } else {
        addr += (uint32_t) offset << 1;
        s->mem_read(s->priv, addr, buf, 2);
        if (s->big_endian)
            return ((uint16_t) buf[0] << 8) | buf[1];
        else
            return ((uint16_t) buf[1] << 8) | buf[0];
    }
}

static void
dp8393x_put(dp8393x_t *s, uint32_t addr, int offset, uint16_t val)
{
    uint8_t buf[4];

    if (s->regs[SONIC_DCR] & SONIC_DCR_DW) {
        addr += (uint32_t) offset << 2;
        if (s->big_endian) {
            buf[0] = 0;
            buf[1] = 0;
            buf[2] = (val >> 8) & 0xff;
            buf[3] = val & 0xff;
        } else {
            buf[0] = val & 0xff;
            buf[1] = (val >> 8) & 0xff;
            buf[2] = 0;
            buf[3] = 0;
        }
        s->mem_write(s->priv, addr, buf, 4);
    } else {
        addr += (uint32_t) offset << 1;
        if (s->big_endian) {
            buf[0] = (val >> 8) & 0xff;
            buf[1] = val & 0xff;
        } else {
            buf[0] = val & 0xff;
            buf[1] = (val >> 8) & 0xff;
        }
        s->mem_write(s->priv, addr, buf, 2);
    }
}

static void
dp8393x_update_irq(dp8393x_t *s)
{
    int level = (s->regs[SONIC_IMR] & s->regs[SONIC_ISR]) ? 1 : 0;

    if (level != s->irq_level) {
        s->irq_level = level;
        if (s->irq_cb)
            s->irq_cb(s->priv, level);
    }
}

static void
dp8393x_do_load_cam(dp8393x_t *s)
{
    int      width = (s->regs[SONIC_DCR] & SONIC_DCR_DW) ? 2 : 1;
    int      size  = (int) sizeof(uint16_t) * 4 * width;
    uint16_t index;

    while (s->regs[SONIC_CDC] & 0x1f) {
        index              = dp8393x_get(s, dp8393x_cdp(s), 0) & 0xf;
        s->cam[index][0]   = dp8393x_get(s, dp8393x_cdp(s), 1);
        s->cam[index][1]   = dp8393x_get(s, dp8393x_cdp(s), 2);
        s->cam[index][2]   = dp8393x_get(s, dp8393x_cdp(s), 3);
        dp8393x_log("DP8393x: load CAM[%u] = %02X:%02X:%02X:%02X:%02X:%02X\n",
                    index,
                    s->cam[index][0] & 0xff, s->cam[index][0] >> 8,
                    s->cam[index][1] & 0xff, s->cam[index][1] >> 8,
                    s->cam[index][2] & 0xff, s->cam[index][2] >> 8);
        s->regs[SONIC_CDC]--;
        s->regs[SONIC_CDP] += (uint16_t) size;
    }

    s->regs[SONIC_CE] = dp8393x_get(s, dp8393x_cdp(s), 0);
    s->regs[SONIC_CR] &= ~SONIC_CR_LCAM;
    s->regs[SONIC_ISR] |= SONIC_ISR_LCD;
    dp8393x_update_irq(s);
}

static void
dp8393x_do_read_rra(dp8393x_t *s)
{
    int width = (s->regs[SONIC_DCR] & SONIC_DCR_DW) ? 2 : 1;
    int size  = (int) sizeof(uint16_t) * 4 * width;

    s->regs[SONIC_CRBA0] = dp8393x_get(s, dp8393x_rrp(s), 0);
    s->regs[SONIC_CRBA1] = dp8393x_get(s, dp8393x_rrp(s), 1);
    s->regs[SONIC_RBWC0] = dp8393x_get(s, dp8393x_rrp(s), 2);
    s->regs[SONIC_RBWC1] = dp8393x_get(s, dp8393x_rrp(s), 3);

    s->regs[SONIC_RRP] += (uint16_t) size;
    if (s->regs[SONIC_RRP] == s->regs[SONIC_REA])
        s->regs[SONIC_RRP] = s->regs[SONIC_RSA];

    if (s->regs[SONIC_RRP] == s->regs[SONIC_RWP]) {
        s->regs[SONIC_ISR] |= SONIC_ISR_RBE;
        dp8393x_update_irq(s);
    }

    s->last_rba_is_full = false;
}

static void
dp8393x_set_next_tick(dp8393x_t *s)
{
    uint32_t ticks;
    double   delay_us;

    if (s->regs[SONIC_CR] & SONIC_CR_STP) {
        timer_stop(&s->watchdog);
        return;
    }

    ticks    = dp8393x_wt(s);
    delay_us = (double) ticks / 5.0;
    if (delay_us < 1.0)
        delay_us = 1.0;

    timer_on_auto(&s->watchdog, delay_us);
}

static void
dp8393x_update_wt_regs(dp8393x_t *s)
{
    uint64_t rem_us;
    uint32_t val;

    if (s->regs[SONIC_CR] & SONIC_CR_STP) {
        timer_stop(&s->watchdog);
        return;
    }

    rem_us             = timer_get_remaining_us(&s->watchdog);
    val                = (uint32_t) (rem_us * 5ULL);
    s->regs[SONIC_WT1] = (val >> 16) & 0xffff;
    s->regs[SONIC_WT0] = val & 0xffff;
}

static void
dp8393x_watchdog_cb(void *opaque)
{
    dp8393x_t *s = (dp8393x_t *) opaque;

    if (s->regs[SONIC_CR] & SONIC_CR_STP)
        return;

    s->regs[SONIC_WT1] = 0xffff;
    s->regs[SONIC_WT0] = 0xffff;
    dp8393x_set_next_tick(s);

    s->regs[SONIC_ISR] |= SONIC_ISR_TC;
    dp8393x_update_irq(s);
}

static void
dp8393x_do_software_reset(dp8393x_t *s)
{
    timer_stop(&s->watchdog);

    s->regs[SONIC_CR] &= ~(SONIC_CR_LCAM | SONIC_CR_RRRA | SONIC_CR_TXP |
                           SONIC_CR_HTX | SONIC_CR_ST | SONIC_CR_RXEN);
    s->regs[SONIC_CR] |= SONIC_CR_RST | SONIC_CR_STP | SONIC_CR_RXDIS;
}

static void
dp8393x_do_start_timer(dp8393x_t *s)
{
    s->regs[SONIC_CR] &= ~SONIC_CR_STP;
    dp8393x_set_next_tick(s);
}

static void
dp8393x_do_stop_timer(dp8393x_t *s)
{
    dp8393x_update_wt_regs(s);
    s->regs[SONIC_CR] &= ~SONIC_CR_ST;
    s->regs[SONIC_CR] |= SONIC_CR_STP;
    timer_stop(&s->watchdog);
}

static void
dp8393x_do_receiver_enable(dp8393x_t *s)
{
    s->regs[SONIC_CR] &= ~SONIC_CR_RXDIS;
}

static void
dp8393x_do_receiver_disable(dp8393x_t *s)
{
    s->regs[SONIC_CR] &= ~SONIC_CR_RXEN;
}

static int
dp8393x_receive_filter(const dp8393x_t *s, const uint8_t *buf)
{
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    bool                 is_bcast = !memcmp(buf, bcast, sizeof(bcast));
    bool                 is_mcast = (buf[0] & 1) != 0;
    bool                 cam_hit  = false;

    if ((s->regs[SONIC_RCR] & SONIC_RCR_PRO) && !is_mcast)
        return 0;

    if (is_bcast && (s->regs[SONIC_RCR] & (SONIC_RCR_BRD | SONIC_RCR_AMC)))
        return SONIC_RCR_BC;

    if (is_mcast && !is_bcast && (s->regs[SONIC_RCR] & SONIC_RCR_AMC))
        return SONIC_RCR_MC;

    for (int i = 0; i < 16; i++) {
        if (s->regs[SONIC_CE] & (1U << i)) {
            if ((buf[0] == (s->cam[i][0] & 0xff)) &&
                (buf[1] == (s->cam[i][0] >> 8)) &&
                (buf[2] == (s->cam[i][1] & 0xff)) &&
                (buf[3] == (s->cam[i][1] >> 8)) &&
                (buf[4] == (s->cam[i][2] & 0xff)) &&
                (buf[5] == (s->cam[i][2] >> 8))) {
                cam_hit = true;
                break;
            }
        }
    }

    if (s->regs[SONIC_DCR2] & SONIC_DCR2_RJCM)
        cam_hit = !cam_hit;

    if (cam_hit)
        return is_bcast ? SONIC_RCR_BC : (is_mcast ? SONIC_RCR_MC : 0);

    return -1;
}

static int
dp8393x_rx_internal(dp8393x_t *s, const uint8_t *buf, int pkt_size, bool loopback)
{
    uint8_t  frame[2048];
    int      packet_type;
    uint32_t available;
    uint32_t address;
    int      rx_len;
    int      padded_len;
    uint32_t checksum;
    int      size;
    int      len;

    if ((s->regs[SONIC_CR] & SONIC_CR_RST) || !(s->regs[SONIC_CR] & SONIC_CR_RXEN))
        return 1;

    if ((pkt_size < 14) || (pkt_size > 1522))
        return 1;

    len = pkt_size;
    memcpy(frame, buf, len);
    if (!loopback && (len < 60)) {
        memset(frame + len, 0, 60 - len);
        len = 60;
    }

    packet_type = dp8393x_receive_filter(s, frame);
    if (packet_type < 0)
        return 1;

    if (s->last_rba_is_full) {
        if (s->regs[SONIC_RRP] != s->regs[SONIC_RWP])
            dp8393x_do_read_rra(s);
        if (s->last_rba_is_full)
            return loopback ? 1 : 0;
    }

    s->regs[SONIC_RCR] &= ~(SONIC_RCR_PRX | SONIC_RCR_LBK | SONIC_RCR_FAER |
                            SONIC_RCR_CRCR | SONIC_RCR_LPKT | SONIC_RCR_BC | SONIC_RCR_MC);

    rx_len = len + 4;
    if (s->regs[SONIC_DCR] & SONIC_DCR_DW)
        padded_len = ((rx_len - 1) | 3) + 1;
    else
        padded_len = ((rx_len - 1) | 1) + 1;

    if ((uint32_t) padded_len > dp8393x_rbwc(s) * 2U) {
        s->regs[SONIC_ISR] |= SONIC_ISR_RBAE;
        dp8393x_update_irq(s);
        s->regs[SONIC_RCR] |= SONIC_RCR_LPKT;
        goto done;
    }

    /* Check for EOL on current RDA */
    if (s->regs[SONIC_LLFA] & SONIC_DESC_EOL) {
        s->regs[SONIC_LLFA] = dp8393x_get(s, dp8393x_crda(s), 5);
        if (s->regs[SONIC_LLFA] & SONIC_DESC_EOL)
            return loopback ? 1 : 0;
        dp8393x_put(s, dp8393x_crda(s), 6, 0x0000);
        s->regs[SONIC_CRDA] = s->regs[SONIC_LLFA];
    }

    s->regs[SONIC_TRBA1] = s->regs[SONIC_CRBA1];
    s->regs[SONIC_TRBA0] = s->regs[SONIC_CRBA0];

    checksum = dp8393x_crc32_fcs(frame, len);
    frame[len + 0] = checksum & 0xff;
    frame[len + 1] = (checksum >> 8) & 0xff;
    frame[len + 2] = (checksum >> 16) & 0xff;
    frame[len + 3] = (checksum >> 24) & 0xff;

    address = dp8393x_crba(s);
    s->mem_write(s->priv, address, frame, rx_len);
    address += rx_len;

    if (rx_len < padded_len) {
        static const uint8_t pad[3] = { 0xff, 0xff, 0xff };
        size                        = padded_len - rx_len;
        s->mem_write(s->priv, address, pad, size);
        address += size;
    }

    s->regs[SONIC_CRBA1] = (address >> 16) & 0xffff;
    s->regs[SONIC_CRBA0] = address & 0xffff;
    available            = dp8393x_rbwc(s);
    available -= (uint32_t) (padded_len >> 1);
    s->regs[SONIC_RBWC1] = (available >> 16) & 0xffff;
    s->regs[SONIC_RBWC0] = available & 0xffff;

    if (dp8393x_rbwc(s) <= s->regs[SONIC_EOBC])
        s->regs[SONIC_RCR] |= SONIC_RCR_LPKT;

    s->regs[SONIC_RCR] |= (uint16_t) packet_type | SONIC_RCR_PRX;
    if (loopback)
        s->regs[SONIC_RCR] |= SONIC_RCR_LBK;

    dp8393x_put(s, dp8393x_crda(s), 0, s->regs[SONIC_RCR]);
    dp8393x_put(s, dp8393x_crda(s), 1, (uint16_t) rx_len);
    dp8393x_put(s, dp8393x_crda(s), 2, s->regs[SONIC_TRBA0]);
    dp8393x_put(s, dp8393x_crda(s), 3, s->regs[SONIC_TRBA1]);
    dp8393x_put(s, dp8393x_crda(s), 4, s->regs[SONIC_RSC]);

    s->regs[SONIC_LLFA] = dp8393x_get(s, dp8393x_crda(s), 5);
    s->regs[SONIC_ISR] |= SONIC_ISR_PKTRX;
    if (s->regs[SONIC_LLFA] & SONIC_DESC_EOL) {
        s->regs[SONIC_ISR] |= SONIC_ISR_RDE;
    } else {
        dp8393x_put(s, dp8393x_crda(s), 6, 0x0000);
        s->regs[SONIC_CRDA] = s->regs[SONIC_LLFA];
    }

    dp8393x_update_irq(s);

    s->regs[SONIC_RSC] = (s->regs[SONIC_RSC] & 0xff00) | ((s->regs[SONIC_RSC] + 1) & 0x00ff);

done:
    if (s->regs[SONIC_RCR] & SONIC_RCR_LPKT) {
        if (s->regs[SONIC_RRP] == s->regs[SONIC_RWP])
            s->last_rba_is_full = true;
        else
            dp8393x_do_read_rra(s);
    }

    return 1;
}

int
dp8393x_rx(void *priv, uint8_t *buf, int pkt_size)
{
    return dp8393x_rx_internal((dp8393x_t *) priv, buf, pkt_size, false);
}

static void
dp8393x_do_transmit_packets(dp8393x_t *s)
{
    int count = 0;

    while (count++ < 256) {
        int tx_len = 0;

        s->regs[SONIC_TTDA]  = s->regs[SONIC_CTDA];
        s->regs[SONIC_TCR]   = dp8393x_get(s, dp8393x_ttda(s), 1) & 0xf000;
        s->regs[SONIC_TPS]   = dp8393x_get(s, dp8393x_ttda(s), 2);
        s->regs[SONIC_TFC]   = dp8393x_get(s, dp8393x_ttda(s), 3);
        s->regs[SONIC_TSA0]  = dp8393x_get(s, dp8393x_ttda(s), 4);
        s->regs[SONIC_TSA1]  = dp8393x_get(s, dp8393x_ttda(s), 5);
        s->regs[SONIC_TFS]   = dp8393x_get(s, dp8393x_ttda(s), 6);

        if (s->regs[SONIC_TCR] & SONIC_TCR_PINT)
            s->regs[SONIC_ISR] |= SONIC_ISR_PINT;
        else
            s->regs[SONIC_ISR] &= ~SONIC_ISR_PINT;

        for (uint16_t i = 0; i < s->regs[SONIC_TFC];) {
            int len = s->regs[SONIC_TFS];
            if (tx_len + len > (int) sizeof(s->tx_buffer))
                len = (int) sizeof(s->tx_buffer) - tx_len;
            if (len > 0) {
                s->mem_read(s->priv, dp8393x_tsa(s), &s->tx_buffer[tx_len], len);
                tx_len += len;
            }
            i++;
            if (i != s->regs[SONIC_TFC]) {
                s->regs[SONIC_TSA0] = dp8393x_get(s, dp8393x_ttda(s), 4 + 3 * i);
                s->regs[SONIC_TSA1] = dp8393x_get(s, dp8393x_ttda(s), 5 + 3 * i);
                s->regs[SONIC_TFS]  = dp8393x_get(s, dp8393x_ttda(s), 6 + 3 * i);
            }
        }

        if ((s->regs[SONIC_TFC] > 0) && (tx_len != (int) s->regs[SONIC_TPS])) {
            s->regs[SONIC_TCR] |= SONIC_TCR_BCM;
            dp8393x_put(s, dp8393x_ttda(s), 0, s->regs[SONIC_TCR] & 0x0fff);
            s->regs[SONIC_ISR] |= SONIC_ISR_TXER;
            break;
        }

        if (s->regs[SONIC_TCR] & SONIC_TCR_CRCI) {
            tx_len -= 4;
            if (tx_len < 0) {
                s->regs[SONIC_TCR] |= SONIC_TCR_BCM;
                dp8393x_put(s, dp8393x_ttda(s), 0, s->regs[SONIC_TCR] & 0x0fff);
                s->regs[SONIC_ISR] |= SONIC_ISR_TXER;
                break;
            }
        }

        if (s->regs[SONIC_RCR] & (SONIC_RCR_LB1 | SONIC_RCR_LB0)) {
            s->regs[SONIC_TCR] |= SONIC_TCR_CRSL | SONIC_TCR_PTX;
            dp8393x_put(s, dp8393x_ttda(s), 0, s->regs[SONIC_TCR] & 0x0fff);
            dp8393x_rx_internal(s, s->tx_buffer, tx_len, true);
        } else {
            if (s->nic)
                network_tx(s->nic, s->tx_buffer, tx_len);
            s->regs[SONIC_TCR] |= SONIC_TCR_PTX;
            dp8393x_put(s, dp8393x_ttda(s), 0, s->regs[SONIC_TCR] & 0x0fff);
        }

        if (s->regs[SONIC_CR] & SONIC_CR_HTX) {
            s->regs[SONIC_CR] &= ~SONIC_CR_HTX;
            break;
        }

        s->regs[SONIC_CTDA] = dp8393x_get(s, dp8393x_ttda(s), 4 + 3 * s->regs[SONIC_TFC]);
        if (s->regs[SONIC_CTDA] & SONIC_DESC_EOL)
            break;
    }

    s->regs[SONIC_CR] &= ~SONIC_CR_TXP;
    s->regs[SONIC_ISR] |= SONIC_ISR_TXDN;
    dp8393x_update_irq(s);
}

static void
dp8393x_do_command(dp8393x_t *s, uint16_t command)
{
    if (command & SONIC_CR_RST) {
        s->regs[SONIC_CR] |= (command & SONIC_CR_MASK);
        dp8393x_do_software_reset(s);
        return;
    }

    if (s->regs[SONIC_CR] & SONIC_CR_RST)
        s->regs[SONIC_CR] &= ~SONIC_CR_RST;

    s->regs[SONIC_CR] |= (command & SONIC_CR_MASK);
    if (command & SONIC_CR_HTX)
        s->regs[SONIC_CR] &= ~SONIC_CR_HTX;
    if (command & SONIC_CR_TXP)
        dp8393x_do_transmit_packets(s);
    if (command & SONIC_CR_RXDIS)
        dp8393x_do_receiver_disable(s);
    else if (command & SONIC_CR_RXEN)
        dp8393x_do_receiver_enable(s);
    if (command & SONIC_CR_STP)
        dp8393x_do_stop_timer(s);
    else if (command & SONIC_CR_ST)
        dp8393x_do_start_timer(s);
    if (command & SONIC_CR_RRRA) {
        dp8393x_do_read_rra(s);
        s->regs[SONIC_CR] &= ~SONIC_CR_RRRA;
    }
    if (command & SONIC_CR_LCAM)
        dp8393x_do_load_cam(s);
}

uint16_t
dp8393x_reg_read(dp8393x_t *s, int reg)
{
    uint16_t val = 0;

    if ((reg < 0) || (reg >= SONIC_REG_COUNT))
        return 0xffff;

    switch (reg) {
        case SONIC_WT0:
        case SONIC_WT1:
            dp8393x_update_wt_regs(s);
            val = s->regs[reg];
            break;

        case SONIC_CAP2:
        case SONIC_CAP1:
        case SONIC_CAP0:
            if (s->regs[SONIC_CR] & SONIC_CR_RST)
                val = s->cam[s->regs[SONIC_CEP] & 0x0f][SONIC_CAP0 - reg];
            break;

        default:
            val = s->regs[reg];
            break;
    }

    return val;
}

void
dp8393x_reg_write(dp8393x_t *s, int reg, uint16_t val)
{
    if ((reg < 0) || (reg >= SONIC_REG_COUNT))
        return;

    switch (reg) {
        case SONIC_CR:
            dp8393x_do_command(s, val);
            break;

        case SONIC_CAP2:
        case SONIC_CAP1:
        case SONIC_CAP0:
        case SONIC_SR:
        case SONIC_MDT:
            break;

        case SONIC_DCR:
            if (s->regs[SONIC_CR] & SONIC_CR_RST)
                s->regs[reg] = val & 0xbfff;
            break;

        case SONIC_DCR2:
            if (s->regs[SONIC_CR] & SONIC_CR_RST)
                s->regs[reg] = val & s->dcr2_mask;
            break;

        case SONIC_CE:
            if (s->regs[SONIC_CR] & SONIC_CR_RST)
                s->regs[reg] = val;
            break;

        case SONIC_TCR:
            s->regs[reg] = (s->regs[reg] & 0x0fff) | (val & 0xf000);
            break;

        case SONIC_RCR:
            s->regs[reg] = (s->regs[reg] & 0x01ff) | (val & 0xfe00);
            break;

        case SONIC_IMR:
            s->regs[reg] = val; /* bit 15 is BREN (bus retry enable) */
            dp8393x_update_irq(s);
            break;

        case SONIC_ISR:
            val &= s->regs[reg];
            s->regs[reg] &= ~val;
            if (val & SONIC_ISR_RBE)
                dp8393x_do_read_rra(s);
            dp8393x_update_irq(s);
            break;

        case SONIC_CRDA:
            s->regs[reg]        = val;
            s->regs[SONIC_LLFA] = 0;
            break;

        case SONIC_CDP:
            s->regs[reg] = val & 0xfffe;
            break;

        case SONIC_CDC:
            s->regs[reg] = val & 0x001f;
            break;

        case SONIC_RSA:
        case SONIC_REA:
        case SONIC_RRP:
        case SONIC_RWP:
            if (s->regs[SONIC_DCR] & SONIC_DCR_DW)
                s->regs[reg] = val & 0xfffc;
            else
                s->regs[reg] = val & 0xfffe;
            break;

        case SONIC_CRCT:
        case SONIC_FAET:
        case SONIC_MPT:
            s->regs[reg] = val ^ 0xffff;
            break;

        default:
            s->regs[reg] = val;
            break;
    }

    if ((reg == SONIC_WT0) || (reg == SONIC_WT1))
        dp8393x_set_next_tick(s);
}

void
dp8393x_reset(dp8393x_t *s)
{
    timer_stop(&s->watchdog);

    memset(s->regs, 0, sizeof(s->regs));
    s->regs[SONIC_SR]   = s->silicon_rev;
    s->regs[SONIC_CR]   = SONIC_CR_RST | SONIC_CR_STP | SONIC_CR_RXDIS;
    s->regs[SONIC_DCR]  = s->usr_pins & (SONIC_DCR_USR1 | SONIC_DCR_USR0);
    s->regs[SONIC_TCR]  = SONIC_TCR_NCRS | SONIC_TCR_PTX;
    s->regs[SONIC_EOBC] = 0x02f8;
    s->regs[SONIC_RCR]  = SONIC_RCR_CRS;
    s->last_rba_is_full = false;
    s->loopback_packet  = false;

    dp8393x_update_irq(s);
}

void
dp8393x_init(dp8393x_t *s, uint16_t silicon_rev, uint16_t dcr2_mask,
             uint16_t usr_pins, bool big_endian,
             void (*mem_read)(void *priv, uint32_t addr, uint8_t *buf, int len),
             void (*mem_write)(void *priv, uint32_t addr, const uint8_t *buf, int len),
             void (*irq_cb)(void *priv, int level),
             void *priv)
{
    memset(s, 0, sizeof(*s));
    s->silicon_rev = silicon_rev;
    s->dcr2_mask   = dcr2_mask;
    s->usr_pins    = usr_pins;
    s->big_endian  = big_endian;
    s->mem_read    = mem_read;
    s->mem_write   = mem_write;
    s->irq_cb      = irq_cb;
    s->priv        = priv;

    timer_add(&s->watchdog, dp8393x_watchdog_cb, s, 0);
    dp8393x_reset(s);
}

void
dp8393x_close(dp8393x_t *s)
{
    timer_stop(&s->watchdog);
}
