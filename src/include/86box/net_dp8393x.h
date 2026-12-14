/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the National Semiconductor DP8393x (SONIC /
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
#ifndef NET_DP8393X_H
#define NET_DP8393X_H

#include <stdbool.h>
#include <stdint.h>
#include <86box/timer.h>
#include <86box/network.h>

/* Register indices (RA5:0) */
#define SONIC_CR        0x00
#define SONIC_DCR       0x01
#define SONIC_RCR       0x02
#define SONIC_TCR       0x03
#define SONIC_IMR       0x04
#define SONIC_ISR       0x05
#define SONIC_UTDA      0x06
#define SONIC_CTDA      0x07
#define SONIC_TPS       0x08
#define SONIC_TFC       0x09
#define SONIC_TSA0      0x0a
#define SONIC_TSA1      0x0b
#define SONIC_TFS       0x0c
#define SONIC_URDA      0x0d
#define SONIC_CRDA      0x0e
#define SONIC_CRBA0     0x0f
#define SONIC_CRBA1     0x10
#define SONIC_RBWC0     0x11
#define SONIC_RBWC1     0x12
#define SONIC_EOBC      0x13
#define SONIC_URRA      0x14
#define SONIC_RSA       0x15
#define SONIC_REA       0x16
#define SONIC_RRP       0x17
#define SONIC_RWP       0x18
#define SONIC_TRBA0     0x19
#define SONIC_TRBA1     0x1a
#define SONIC_LLFA      0x1f
#define SONIC_TTDA      0x20
#define SONIC_CEP       0x21
#define SONIC_CAP2      0x22
#define SONIC_CAP1      0x23
#define SONIC_CAP0      0x24
#define SONIC_CE        0x25
#define SONIC_CDP       0x26
#define SONIC_CDC       0x27
#define SONIC_SR        0x28
#define SONIC_WT0       0x29
#define SONIC_WT1       0x2a
#define SONIC_RSC       0x2b
#define SONIC_CRCT      0x2c
#define SONIC_FAET      0x2d
#define SONIC_MPT       0x2e
#define SONIC_MDT       0x2f
#define SONIC_DCR2      0x3f

#define SONIC_REG_COUNT 0x40

/* Command Register (CR) */
#define SONIC_CR_HTX    0x0001
#define SONIC_CR_TXP    0x0002
#define SONIC_CR_RXDIS  0x0004
#define SONIC_CR_RXEN   0x0008
#define SONIC_CR_STP    0x0010
#define SONIC_CR_ST     0x0020
#define SONIC_CR_RST    0x0080
#define SONIC_CR_RRRA   0x0100
#define SONIC_CR_LCAM   0x0200
#define SONIC_CR_MASK   0x03bf

/* Data Configuration Register (DCR) */
#define SONIC_DCR_DW    0x0020
#define SONIC_DCR_USR0  0x0100
#define SONIC_DCR_USR1  0x0200
#define SONIC_DCR_LBR   0x2000
#define SONIC_DCR_EXBUS 0x8000

/* Data Configuration Register 2 (DCR2) */
#define SONIC_DCR2_RJCM  0x0001
#define SONIC_DCR2_PCNM  0x0002
#define SONIC_DCR2_PCM   0x0004
#define SONIC_DCR2_PH    0x0010
#define SONIC_DCR2_XWRAP 0x0040
#define SONIC_DCR2_AUTO  0x0100
#define SONIC_DCR2_JD    0x0200
#define SONIC_DCR2_HD    0x0800
#define SONIC_DCR2_MASK_DP83932 0xf017
#define SONIC_DCR2_MASK_DP83934 0xfb57

/* Receive Control Register (RCR) */
#define SONIC_RCR_PRX   0x0001
#define SONIC_RCR_LBK   0x0002
#define SONIC_RCR_FAER  0x0004
#define SONIC_RCR_CRCR  0x0008
#define SONIC_RCR_COL   0x0010
#define SONIC_RCR_CRS   0x0020
#define SONIC_RCR_LPKT  0x0040
#define SONIC_RCR_BC    0x0080
#define SONIC_RCR_MC    0x0100
#define SONIC_RCR_LB0   0x0200
#define SONIC_RCR_LB1   0x0400
#define SONIC_RCR_AMC   0x0800
#define SONIC_RCR_PRO   0x1000
#define SONIC_RCR_BRD   0x2000
#define SONIC_RCR_RNT   0x4000
#define SONIC_RCR_ERR   0x8000

/* Transmit Control Register (TCR) */
#define SONIC_TCR_PTX   0x0001
#define SONIC_TCR_BCM   0x0002
#define SONIC_TCR_FU    0x0004
#define SONIC_TCR_PMB   0x0008
#define SONIC_TCR_OWC   0x0020
#define SONIC_TCR_EXC   0x0040
#define SONIC_TCR_CRSL  0x0080
#define SONIC_TCR_NCRS  0x0100
#define SONIC_TCR_DEF   0x0200
#define SONIC_TCR_EXD   0x0400
#define SONIC_TCR_EXDIS 0x1000
#define SONIC_TCR_CRCI  0x2000
#define SONIC_TCR_POWC  0x4000
#define SONIC_TCR_PINT  0x8000

/* Interrupt Status / Mask Registers (ISR / IMR) */
#define SONIC_ISR_RFO   0x0001
#define SONIC_ISR_MP    0x0002
#define SONIC_ISR_FAE   0x0004
#define SONIC_ISR_CRC   0x0008
#define SONIC_ISR_RBAE  0x0010
#define SONIC_ISR_RBE   0x0020
#define SONIC_ISR_RDE   0x0040
#define SONIC_ISR_TC    0x0080
#define SONIC_ISR_TXER  0x0100
#define SONIC_ISR_TXDN  0x0200
#define SONIC_ISR_PKTRX 0x0400
#define SONIC_ISR_PINT  0x0800
#define SONIC_ISR_LCD   0x1000
#define SONIC_ISR_HBL   0x2000
#define SONIC_ISR_BR    0x4000

/* Descriptor link flags */
#define SONIC_DESC_EOL  0x0001
#define SONIC_DESC_ADDR 0xfffe

/* Silicon revisions */
#define SONIC_SR_DP83932 0x0004
#define SONIC_SR_DP83934 0x0101

typedef struct dp8393x_t {
    uint16_t   regs[SONIC_REG_COUNT];
    uint16_t   cam[16][3];
    uint8_t    tx_buffer[2048];
    bool       last_rba_is_full;
    bool       loopback_packet;
    int        irq_level;
    bool       big_endian;
    uint16_t   silicon_rev;
    uint16_t   dcr2_mask;
    uint16_t   usr_pins;
    pc_timer_t watchdog;
    uint64_t   wt_last_update;

    void (*mem_read)(void *priv, uint32_t addr, uint8_t *buf, int len);
    void (*mem_write)(void *priv, uint32_t addr, const uint8_t *buf, int len);
    void (*irq_cb)(void *priv, int level);
    void *priv;

    netcard_t *nic;
} dp8393x_t;

extern void     dp8393x_init(dp8393x_t *s, uint16_t silicon_rev, uint16_t dcr2_mask,
                             uint16_t usr_pins, bool big_endian,
                             void (*mem_read)(void *priv, uint32_t addr, uint8_t *buf, int len),
                             void (*mem_write)(void *priv, uint32_t addr, const uint8_t *buf, int len),
                             void (*irq_cb)(void *priv, int level),
                             void *priv);
extern void     dp8393x_close(dp8393x_t *s);
extern void     dp8393x_reset(dp8393x_t *s);
extern uint16_t dp8393x_reg_read(dp8393x_t *s, int reg);
extern void     dp8393x_reg_write(dp8393x_t *s, int reg, uint16_t val);
extern int      dp8393x_rx(void *priv, uint8_t *buf, int pkt_size);

#endif /* NET_DP8393X_H */
