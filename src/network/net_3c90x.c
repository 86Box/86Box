/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the 3Com 3C90xB NIC used in the 3Com EtherLink XL and Fast EtherLink XL PCI

 *
 * Authors: NexGenDriven, <nxdcaptain@gmail.com>
 *
 *          Copyright 2026 NexGenDriven (nxdcaptain).
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/dma.h>
#include <86box/pci.h>
#include <86box/timer.h>
#include <86box/random.h>
#include <86box/network.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_3C90X_LOG
int tc90x_do_log = ENABLE_3C90X_LOG;

static void
tc90x_log(const char *fmt, ...)
{
    va_list ap;

    if (tc90x_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tc90x_log(fmt, ...)
#endif

#define TC90X_ROM_PATH "roms/network/3c90x/etherlinkxl.bin"
#define TC90X_ROM_SIZE 0x20000

/* PCI ID */

#define PCI_VENDOR_3COM  0x10b7
#define PCI_DEVICE_905   0x9050
#define PCI_DEVICE_905B  0x9055
#define PCI_REVISION_905 0x00
#define PCI_REVISION     0x24 
#define PCI_DEVICE_900B_TPO 0x9004
#define PCI_DEVICE_900B_CMB 0x9005
#define PCI_REVISION_900B   0x04  

/* The devices' local: the 3C905 (Boomerang) lacks the 3C905B's power
   management, VLAN and hardware checksum features. */
#define TC90X_LOCAL_ONBOARD 0x01
#define TC90X_LOCAL_905     0x02
#define TC90X_LOCAL_900B    0x04

#define TC90X_BOARD_TPO   0
#define TC90X_BOARD_COMBO 1
#define PCI_PM_CAP_PTR   0xdc
#define PHY_ADDRESS      0x18 

/* NIC registers */

#define REG_COMMAND     0x0e
#define REG_INT_STATUS  0x0e
#define REG_TX_PKT_ID   0x18
#define REG_TIMER       0x1a
#define REG_TX_STATUS   0x1b
#define REG_INT_AUTO    0x1e
#define REG_DMA_CTRL    0x20
#define REG_DN_LIST_PTR 0x24
#define REG_DN_BURST    0x2a
#define REG_DN_PRIO     0x2c
#define REG_DN_POLL     0x2d
#define REG_UP_PKT_STAT 0x30
#define REG_FREE_TIMER  0x34
#define REG_COUNTDOWN   0x36
#define REG_UP_LIST_PTR 0x38
#define REG_UP_PRIO     0x3c
#define REG_UP_POLL     0x3d
#define REG_UP_BURST    0x3e
#define REG_REAL_TIME   0x40
#define REG_DN_MAX      0x78
#define REG_UP_MAX      0x7a
#define REG_PM_CTRL     0x7c

/* NIC commands */
#define CMD_GLOBAL_RESET         0x00
#define CMD_SELECT_WINDOW        0x01
#define CMD_ENABLE_DC_CONVERTER  0x02
#define CMD_RX_DISABLE           0x03
#define CMD_RX_ENABLE            0x04
#define CMD_RX_RESET             0x05
#define CMD_STALL                0x06
#define CMD_TX_ENABLE            0x09
#define CMD_TX_DISABLE           0x0a
#define CMD_TX_RESET             0x0b
#define CMD_REQUEST_INTERRUPT    0x0c
#define CMD_ACK_INTERRUPT        0x0d
#define CMD_SET_INTERRUPT_EN     0x0e
#define CMD_SET_INDICATION_EN    0x0f
#define CMD_SET_RX_FILTER        0x10
#define CMD_SET_RX_EARLY_THRESH  0x11
#define CMD_SET_TX_START_THRESH  0x13
#define CMD_STATISTICS_ENABLE    0x15
#define CMD_STATISTICS_DISABLE   0x16
#define CMD_DISABLE_DC_CONVERTER 0x17
#define CMD_SET_TX_RECLAIM       0x18
#define CMD_SET_HASH_FILTER_BIT  0x19

#define INT_LATCH           0x0001
#define INT_HOST_ERROR      0x0002
#define INT_TX_COMPLETE     0x0004
#define INT_RX_COMPLETE     0x0010
#define INT_RX_EARLY        0x0020
#define INT_REQUESTED       0x0040
#define INT_UPDATE_STATS    0x0080
#define INT_DN_COMPLETE     0x0200
#define INT_UP_COMPLETE     0x0400
#define INT_SOURCES         0x06f6 
#define INT_CMD_IN_PROGRESS 0x1000

#define ACK_LATCH   0x0001
#define ACK_RXEARLY 0x0020
#define ACK_INTREQ  0x0040
#define ACK_DNCMPL  0x0200
#define ACK_UPCMPL  0x0400

#define TXS_RECLAIM_ERROR  0x02
#define TXS_OVERFLOW       0x04
#define TXS_MAX_COLLISIONS 0x08
#define TXS_UNDERRUN       0x10
#define TXS_JABBER         0x20
#define TXS_INT_REQUESTED  0x40
#define TXS_COMPLETE       0x80
#define TXS_STACK          31

#define RXF_INDIVIDUAL 0x01
#define RXF_MULTICAST  0x02
#define RXF_BROADCAST  0x04
#define RXF_ALL        0x08
#define RXF_HASH       0x10

#define DMA_DN_STALLED     0x00000004
#define DMA_UP_COMPLETE    0x00000008 
#define DMA_DN_COMPLETE    0x00000010
#define DMA_UP_RXEARLY_EN  0x00000020
#define DMA_ARM_COUNTDOWN  0x00000040
#define DMA_COUNTER_SPEED  0x00000100
#define DMA_COUNTDOWN_MODE 0x00000200
#define DMA_UP_ALT_DISABLE 0x00010000
#define DMA_WRITABLE       0x00710320

#define UPS_LEN_MASK      0x00001fff
#define UPS_STALLED       0x00002000
#define UPS_ERROR         0x00004000
#define UPS_COMPLETE      0x00008000
#define UPS_OVERRUN       0x00010000
#define UPS_RUNT          0x00020000
#define UPS_ALIGNMENT     0x00040000
#define UPS_CRC           0x00080000
#define UPS_OVERSIZED     0x00100000
#define UPS_DRIBBLE       0x00800000
#define UPS_OVERFLOW      0x01000000
#define UPS_IP_ERR        0x02000000
#define UPS_TCP_ERR       0x04000000
#define UPS_UDP_ERR       0x08000000
#define UPS_IMPLIED       0x10000000
#define UPS_IP_CHECKED    0x20000000
#define UPS_TCP_CHECKED   0x40000000
#define UPS_UDP_CHECKED   0x80000000
#define UPS_ERROR_BITS    0x001f0000
#define UPS_IMPLIED_LEN   1528

#define FSH_RNDUP_BNDRY  0x00000003
#define FSH_PKT_ID_SHIFT 2
#define FSH_CRC_DISABLE  0x00002000
#define FSH_TX_INDICATE  0x00008000
#define FSH_DN_COMPLETE  0x00010000
#define FSH_ADD_IP       0x02000000
#define FSH_ADD_TCP      0x04000000
#define FSH_ADD_UDP      0x08000000
#define FSH_RNDUP_DEFEAT 0x10000000
#define FSH_DPD_EMPTY    0x20000000
#define FSH_DN_INDICATE  0x80000000

#define DPD_TYPE1       0x40000000
#define SCHED_TIME_MASK 0x00ffffff
#define SCHED_LOAD      0x10000000
#define SCHED_VALID     0x20000000
#define FRAG_LEN_MASK   0x00001fff
#define FRAG_LAST       0x80000000
#define FRAG_MAX        63

#define FIFO_DIAG_WRITABLE 0x0233 /* txBistEnable/Control, rxBistEnable/Control, keepRxOverrun */
#define FIFO_RX_FULL       0x0800

#define DIAG_UPPER_BYTES_EN 0x0040
#define DIAG_STATS_ENABLED  0x0080
#define DIAG_TX_FATAL       0x0100
#define DIAG_RX_ENABLED     0x0400
#define DIAG_TX_ENABLED     0x0800
#define DIAG_LB_FIFO        0x1000
#define DIAG_LB_MAC         0x2000
#define DIAG_LB_ENDEC       0x4000
#define DIAG_LB_EXTERNAL    0x8000
#define DIAG_WRITABLE       0xf040

#define MEDIA_CRC_STRIP_DIS    0x0004
#define MEDIA_SQE_STATS        0x0008
#define MEDIA_JABBER_GUARD     0x0040
#define MEDIA_LINK_BEAT_ENABLE 0x0080
#define MEDIA_LINK_DETECT      0x0800
#define MEDIA_WRITABLE         0x00cc
#define MEDIA_DC_ENABLED       0x4000
#define MEDIA_AUI_DISABLE      0x8000

#define MEDOPT_10BT  0x0008
#define MEDOPT_COAX  0x0010
#define MEDOPT_AUI   0x0020

#define IC_XCVR_SHIFT 20
#define IC_XCVR_MASK  0x0f
#define XCVR_10BT     0x0
#define XCVR_AUI      0x1
#define XCVR_COAX     0x3
#define XCVR_NWAY     0x8

#define MAC_FULL_DUPLEX   0x0020
#define MAC_LARGE_PACKETS 0x0040
#define MAC_WRITABLE      0x03ff

#define IC_DISABLE_BIOS_ROM 0x02000000

#define MGMT_CLK   0x0001
#define MGMT_DATA  0x0002
#define MGMT_DIR   0x0004
#define MGMT_VALID 0x8007

#define TX_FIFO_SIZE 2048
#define RX_FIFO_SIZE 2048
#define TX_QUEUE     32
#define RX_QUEUE     32

#define TX_BUF_SIZE 8192
#define RX_FRAME_MAX (NET_MAX_FRAME + 4)

#define THRESH_OFF  8188
#define STAT_TIMER  3.2 
#define STAT_TIMER_FAST 0.32

#define POLL_MIN_US 25.0
#define POLL_IDLE_US 100.0
#define KICK_US 5.0

enum {
    STEP_IDLE     = 0,
    STEP_PROGRESS = 1,
    STEP_POLL     = 2  
};

/* MII management states */
enum {
    MII_IDLE = 0,
    MII_START0,
    MII_HEADER,
    MII_WRITE,
    MII_READ
};

typedef struct tc90x_frame_t {
    uint8_t  data[RX_FRAME_MAX + 4];
    uint16_t len;
    uint32_t status;
} tc90x_frame_t;

typedef struct tc90x_txq_t {
    uint8_t  data[TX_BUF_SIZE];
    uint16_t len;
    uint32_t fsh;
} tc90x_txq_t;

typedef struct tc90x_t {
    netcard_t *card;
    uint8_t    mac[6];

    /* PCI */
    uint8_t      pci_slot;
    uint8_t      irq_state;
    uint8_t      has_rom;
    uint8_t      is_905b;     
    uint8_t      is_900b;
    uint8_t      has_aui_coax;
    uint8_t      dc_enabled;
    uint8_t      revision;
    uint16_t     device_id;
    uint8_t      int_line;
    uint8_t      cache_line;
    uint8_t      latency;
    uint8_t      power_state;
    uint16_t     pci_command;
    uint16_t     pci_status;
    uint16_t     pm_ctrl;
    uint16_t     pm_cap;
    uint16_t     pme_event;
    uint32_t     io_base;
    uint32_t     io_mapped;
    uint32_t     mem_base;
    uint32_t     rom_ctl;
    rom_t        bios_rom;
    mem_mapping_t mem_mapping;

    /* Time */
    uint64_t time_base; 
    uint32_t real_time_offset;
    pc_timer_t engine_timer;
    pc_timer_t countdown_timer;

    /* Interrupts */
    uint8_t  window;
    uint8_t  latch;
    uint8_t  timer_running;
    uint64_t timer_start;
    uint16_t int_status;
    uint16_t int_enable;
    uint16_t ind_enable;
    uint8_t  cmd_low;

    uint16_t eeprom[64];
    uint16_t eeprom_cmd;
    uint16_t eeprom_data;
    uint8_t  eeprom_write_enabled;
    uint32_t bios_rom_addr;

    uint8_t  station_addr[6];
    uint8_t  station_mask[6];
    uint16_t reset_options;

    uint32_t internal_config;
    uint16_t max_pkt_size;
    uint16_t mac_control;
    uint16_t media_options;

    uint16_t fifo_diag;
    uint16_t net_diag;
    uint16_t physical_mgmt;
    uint16_t media_status;

    uint16_t tx_start_thresh;
    uint16_t rx_early_thresh;
    uint8_t  tx_reclaim_thresh;
    uint8_t  rx_filter;
    uint8_t  hash_filter[32];

    uint8_t  stats_enabled;
    uint8_t  carrier_lost;
    uint8_t  sqe_errors;
    uint8_t  multiple_coll;
    uint8_t  single_coll;
    uint8_t  late_coll;
    uint8_t  rx_overruns;
    uint8_t  frames_deferred;
    uint8_t  bad_ssd;
    uint32_t frames_xmitted;
    uint32_t frames_rcvd;
    uint32_t bytes_xmitted;
    uint32_t bytes_rcvd;

    uint16_t vlan_mask;
    uint16_t vlan_ethertype;

    uint16_t debug_control;
    uint32_t dma_ctrl;
    uint32_t dn_list_ptr;
    uint32_t up_list_ptr;
    uint32_t up_pkt_status;
    uint8_t  dn_burst_thresh;
    uint8_t  dn_prio_thresh;
    uint8_t  dn_poll;
    uint8_t  up_burst_thresh;
    uint8_t  up_prio_thresh;
    uint8_t  up_poll;
    uint16_t dn_max_burst;
    uint16_t up_max_burst;
    uint8_t  tx_pkt_id;
    uint16_t countdown_value;
    uint64_t countdown_start;
    uint8_t  countdown_armed;
    uint8_t  countdown_pending; 

    uint8_t dn_stalled;
    uint8_t dn_wait_next;
    uint8_t up_stalled;
    uint8_t up_wait_next;

    /* TX */
    uint8_t     tx_enabled;
    uint8_t     tx_status[TXS_STACK];
    uint8_t     tx_status_count;
    uint32_t    tx_fifo_used;
    uint8_t     tx_q_head;
    uint8_t     tx_q_count;
    tc90x_txq_t tx_q[TX_QUEUE];
    uint8_t     tx_buf[TX_BUF_SIZE];

    /* RX */
    uint8_t       rx_enabled;
    uint32_t      rx_fifo_used;
    uint8_t       rx_head;
    uint8_t       rx_count;
    tc90x_frame_t rx_q[RX_QUEUE];

    uint8_t  link_up;
    uint8_t  link_latch;
    uint8_t  an_done;
    uint16_t phy_ctrl;
    uint16_t phy_advert;
    uint16_t phy_mr30;
    uint8_t  mgmt_clk;
    uint8_t  mii_state;
    uint8_t  mii_count;
    uint8_t  mii_out;
    uint8_t  mii_present;
    uint32_t mii_shift;
    uint16_t mii_read_val;
    uint16_t mii_hdr;
} tc90x_t;

static void tc90x_remap(tc90x_t *dev);
static void tc90x_kick(tc90x_t *dev);
static void tc90x_update_irq(tc90x_t *dev);

static uint64_t
tc90x_now(void)
{
#ifdef USE_DYNAREC
    if (cpu_use_dynarec)
        update_tsc();
#endif
    return tsc;
}

static double
tc90x_usec_since(uint64_t then)
{
    double per_us = (double) TIMER_USEC / 4294967296.0; /* Cycles per microsecond */

    if (per_us <= 0.0)
        return 0.0;
    return (double) (tc90x_now() - then) / per_us;
}

static double
tc90x_tick_us(const tc90x_t *dev)
{
    return (dev->dma_ctrl & DMA_COUNTER_SPEED) ? STAT_TIMER_FAST : STAT_TIMER;
}

static uint32_t
tc90x_rd32(uint32_t addr)
{
    uint8_t b[4];

    dma_bm_read(addr, b, 4, 4);
    return (uint32_t) b[0] | ((uint32_t) b[1] << 8) | ((uint32_t) b[2] << 16) | ((uint32_t) b[3] << 24);
}

static void
tc90x_wr32(uint32_t addr, uint32_t val)
{
    uint8_t b[4];

    b[0] = (uint8_t) val;
    b[1] = (uint8_t) (val >> 8);
    b[2] = (uint8_t) (val >> 16);
    b[3] = (uint8_t) (val >> 24);
    dma_bm_write(addr, b, 4, 4);
}

static int
tc90x_bus_master(const tc90x_t *dev)
{
    return (dev->pci_command & 0x04) && (dev->power_state == 0);
}

static uint32_t
tc90x_crc32(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xffffffff;

    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return ~crc;
}

static uint8_t
tc90x_hash(const uint8_t *addr)
{
    uint32_t crc = 0xffffffff;
    uint32_t carry;

    for (uint8_t i = 0; i < 6; i++) {
        uint8_t this_byte = addr[i];

        for (uint8_t j = 0; j < 8; j++) {
            carry = ((crc & 0x80000000) ? 1 : 0) ^ (this_byte & 0x01);
            crc <<= 1;
            this_byte >>= 1;
            if (carry)
                crc = (crc ^ 0x04c11db6) | carry;
        }
    }
    return (uint8_t) (crc & 0xff);
}

static uint32_t
tc90x_csum_add(uint32_t sum, const uint8_t *d, uint32_t len)
{
    uint32_t i;

    for (i = 0; (i + 1) < len; i += 2)
        sum += (uint32_t) ((d[i] << 8) | d[i + 1]);
    if (len & 1)
        sum += (uint32_t) (d[len - 1] << 8);
    return sum;
}

static uint16_t
tc90x_csum_fold(uint32_t sum)
{
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t) (~sum & 0xffff);
}

static uint32_t
tc90x_find_ip(const tc90x_t *dev, const uint8_t *f, uint32_t len)
{
    uint32_t off = 14;
    uint16_t type;

    if (len < 34)
        return 0;
    type = (uint16_t) ((f[12] << 8) | f[13]);
    if ((dev->vlan_ethertype != 0) && (type == dev->vlan_ethertype)) {
        if (len < 38)
            return 0;
        off  = 18;
        type = (uint16_t) ((f[16] << 8) | f[17]);
    }
    if ((type != 0x0800) || ((f[off] >> 4) != 4) || ((f[off] & 0x0f) < 5))
        return 0;
    return off;
}

static int
tc90x_l4_info(const uint8_t *f, uint32_t len, uint32_t ip, uint32_t *l4, uint32_t *l4len, uint8_t *proto)
{
    uint32_t ihl       = (uint32_t) (f[ip] & 0x0f) * 4;
    uint32_t total_len = (uint32_t) ((f[ip + 2] << 8) | f[ip + 3]);

    if ((ip + ihl > len) || (total_len < ihl) || (ip + total_len > len))
        return 0;
    if ((f[ip + 6] & 0x3f) || f[ip + 7])
        return 0;
    *proto = f[ip + 9];
    if ((*proto != 6) && (*proto != 17))
        return 0;
    *l4    = ip + ihl;
    *l4len = total_len - ihl;
    if (*l4len < ((*proto == 6) ? 20U : 8U))
        return 0;
    return 1;
}

static uint16_t
tc90x_l4_csum(const uint8_t *f, uint32_t ip, uint32_t l4, uint32_t l4len, uint8_t proto)
{
    uint32_t sum = 0;
    uint8_t  pseudo[4];

    sum = tc90x_csum_add(sum, f + ip + 12, 8); /* Source and destination */
    pseudo[0] = 0;
    pseudo[1] = proto;
    pseudo[2] = (uint8_t) (l4len >> 8);
    pseudo[3] = (uint8_t) l4len;
    sum = tc90x_csum_add(sum, pseudo, 4);
    sum = tc90x_csum_add(sum, f + l4, l4len);
    return tc90x_csum_fold(sum);
}

static void
tc90x_tx_checksums(const tc90x_t *dev, uint8_t *f, uint32_t len, uint32_t fsh)
{
    uint32_t ip = tc90x_find_ip(dev, f, len);
    uint32_t l4;
    uint32_t l4len;
    uint8_t  proto;
    uint16_t sum;

    if (ip == 0)
        return;

    if (fsh & (FSH_ADD_TCP | FSH_ADD_UDP)) {
        if (tc90x_l4_info(f, len, ip, &l4, &l4len, &proto)) {
            if ((proto == 6) && (fsh & FSH_ADD_TCP)) {
                f[l4 + 16] = 0;
                f[l4 + 17] = 0;
                sum        = tc90x_l4_csum(f, ip, l4, l4len, proto);
                f[l4 + 16] = (uint8_t) (sum >> 8);
                f[l4 + 17] = (uint8_t) sum;
            } else if ((proto == 17) && (fsh & FSH_ADD_UDP)) {
                f[l4 + 6] = 0;
                f[l4 + 7] = 0;
                sum       = tc90x_l4_csum(f, ip, l4, l4len, proto);
                if (sum == 0)
                    sum = 0xffff;
                f[l4 + 6] = (uint8_t) (sum >> 8);
                f[l4 + 7] = (uint8_t) sum;
            }
        }
    }
    if (fsh & FSH_ADD_IP) {
        uint32_t ihl = (uint32_t) (f[ip] & 0x0f) * 4;

        if ((ip + ihl) <= len) {
            f[ip + 10] = 0;
            f[ip + 11] = 0;
            sum        = tc90x_csum_fold(tc90x_csum_add(0, f + ip, ihl));
            f[ip + 10] = (uint8_t) (sum >> 8);
            f[ip + 11] = (uint8_t) sum;
        }
    }
}

static uint32_t
tc90x_rx_checksums(const tc90x_t *dev, const uint8_t *f, uint32_t len)
{
    uint32_t ip = tc90x_find_ip(dev, f, len);
    uint32_t ihl;
    uint32_t bits = 0;
    uint32_t l4;
    uint32_t l4len;
    uint8_t  proto;

    if (ip == 0)
        return 0;
    ihl = (uint32_t) (f[ip] & 0x0f) * 4;
    if ((ip + ihl) > len)
        return 0;
    bits |= UPS_IP_CHECKED;
    if (tc90x_csum_fold(tc90x_csum_add(0, f + ip, ihl)) != 0)
        bits |= UPS_IP_ERR;

    if (tc90x_l4_info(f, len, ip, &l4, &l4len, &proto)) {
        if (proto == 6) {
            bits |= UPS_TCP_CHECKED;
            if (tc90x_l4_csum(f, ip, l4, l4len, proto) != 0)
                bits |= UPS_TCP_ERR;
        } else if ((f[l4 + 6] | f[l4 + 7]) != 0) {
            bits |= UPS_UDP_CHECKED;
            if (tc90x_l4_csum(f, ip, l4, l4len, proto) != 0)
                bits |= UPS_UDP_ERR;
        }
    }
    return bits;
}

/* Interrupts */

static uint16_t
tc90x_int_status(const tc90x_t *dev)
{
    uint16_t v = dev->int_status & dev->ind_enable & INT_SOURCES;

    if (dev->latch)
        v |= INT_LATCH;
    return v | (uint16_t) (dev->window << 13);
}

static void
tc90x_update_irq(tc90x_t *dev)
{
    uint16_t live = dev->int_status & dev->ind_enable & dev->int_enable & INT_SOURCES;

    if (live && !dev->latch) {
        dev->latch         = 1;
        dev->timer_start   = tc90x_now();
        dev->timer_running = 1;
    }
    if (dev->latch)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static void
tc90x_raise(tc90x_t *dev, uint16_t bits)
{
    dev->int_status |= bits;
    tc90x_update_irq(dev);
}

static void
tc90x_lower(tc90x_t *dev, uint16_t bits)
{
    dev->int_status &= (uint16_t) ~bits;
    tc90x_update_irq(dev);
}

static uint8_t
tc90x_timer_read(const tc90x_t *dev)
{
    double ticks;

    if (!dev->timer_running)
        return 0;
    ticks = tc90x_usec_since(dev->timer_start) / STAT_TIMER;
    return (ticks >= 255.0) ? 0xff : (uint8_t) ticks;
}

/* Statistics */

static void
tc90x_stats_indicate(tc90x_t *dev)
{
    uint8_t  upper = (dev->net_diag & DIAG_UPPER_BYTES_EN) != 0;
    uint32_t brx   = dev->bytes_rcvd;
    uint32_t btx   = dev->bytes_xmitted;
    int      half_b;

    half_b = (upper ? (((brx & 0x8000) && ((brx >> 16) == 0x0f)) || ((btx & 0x8000) && ((btx >> 16) == 0x0f)))
                    : ((brx & 0x8000) || (btx & 0x8000)));

    if ((dev->carrier_lost >= 0x08) || (dev->sqe_errors >= 0x08) || (dev->multiple_coll >= 0x80) ||
        (dev->single_coll >= 0x80) || (dev->late_coll >= 0x80) || (dev->rx_overruns >= 0x80) ||
        (dev->frames_deferred >= 0x80) || (dev->bad_ssd >= 0x80) || ((dev->frames_xmitted & 0x3ff) >= 0x200) ||
        ((dev->frames_rcvd & 0x3ff) >= 0x200) || half_b)
        tc90x_raise(dev, INT_UPDATE_STATS);
    else
        tc90x_lower(dev, INT_UPDATE_STATS);
}

static void
tc90x_stat_tx(tc90x_t *dev, uint32_t bytes)
{
    if (!dev->stats_enabled)
        return;
    dev->frames_xmitted = (dev->frames_xmitted + 1) & 0x3ff;
    dev->bytes_xmitted  = (dev->bytes_xmitted + bytes) & 0xfffff;
    tc90x_stats_indicate(dev);
}

static void
tc90x_stat_rx(tc90x_t *dev, uint32_t bytes)
{
    if (!dev->stats_enabled)
        return;
    dev->frames_rcvd = (dev->frames_rcvd + 1) & 0x3ff;
    dev->bytes_rcvd  = (dev->bytes_rcvd + bytes) & 0xfffff;
    tc90x_stats_indicate(dev);
}

static void
tc90x_stats_clear(tc90x_t *dev)
{
    dev->carrier_lost    = 0;
    dev->sqe_errors      = 0;
    dev->multiple_coll   = 0;
    dev->single_coll     = 0;
    dev->late_coll       = 0;
    dev->rx_overruns     = 0;
    dev->frames_deferred = 0;
    dev->bad_ssd         = 0;
    dev->frames_xmitted  = 0;
    dev->frames_rcvd     = 0;
    dev->bytes_xmitted   = 0;
    dev->bytes_rcvd      = 0;
}

/* EEPROM serial */

static void
tc90x_eeprom_build(tc90x_t *dev)
{
    uint16_t *e   = dev->eeprom;
    uint8_t   sum = 0;

    memset(e, 0, sizeof(dev->eeprom));

    e[0x00] = (uint16_t) ((dev->mac[0] << 8) | dev->mac[1]);
    e[0x01] = (uint16_t) ((dev->mac[2] << 8) | dev->mac[3]);
    e[0x02] = (uint16_t) ((dev->mac[4] << 8) | dev->mac[5]);
    e[0x03] = dev->device_id;
    e[0x04] = 0xc64f;
    e[0x05] = 0x0000;
    e[0x06] = 0x5458; 
    e[0x07] = 0x6d50;
    e[0x08] = 0x2971; 
    e[0x09] = dev->has_rom ? 0x1800 : 0x0000; 
    e[0x0a] = e[0x00];
    e[0x0b] = e[0x01];
    e[0x0c] = e[0x02];
    e[0x0d] = 0x0010; 
    e[0x0e] = 0x0000; 
    e[0x0f] = 0x0000; 
    e[0x10] = 0x32a2;
    e[0x12] = dev->has_rom ? 0x0040 : 0x0000;
    e[0x13] = 0x0180;
    e[0x17] = PCI_VENDOR_3COM;
    e[0x18] = dev->device_id;
    e[0x19] = 0x000a;

    if (dev->is_900b) {
        e[0x08] = 0xc171;
        e[0x10] = 0x22a2;
        e[0x19] = dev->has_aui_coax ? (MEDOPT_10BT | MEDOPT_COAX | MEDOPT_AUI) : MEDOPT_10BT;
    }

    if (!dev->is_905b) {
        /* The 3C90x's layout ends at its checksum in word 17h (Table 16). */
        e[0x08] = 0x0418;
        e[0x10] = 0x10a6;
        e[0x12] = 0x02d8;
        e[0x13] = 0x0163;
        e[0x15] = 0x0002;
        e[0x17] = 0x0000;
        e[0x18] = 0x0000;
        e[0x19] = 0x0000;

        for (uint8_t i = 0; i < 0x17; i++)
            sum ^= (uint8_t) ((e[i] & 0xff) ^ (e[i] >> 8));
        e[0x17] = sum;
        return;
    }

    for (uint8_t i = 0; i <= 0x19; i++)
        sum ^= (uint8_t) ((e[i] & 0xff) ^ (e[i] >> 8));
    e[0x20] = sum;
}

static void
tc90x_eeprom_load(tc90x_t *dev, int system)
{
    uint16_t parm = dev->eeprom[0x08];

    dev->internal_config = ((uint32_t) dev->eeprom[0x13] << 16) | dev->eeprom[0x12];
    dev->media_options   = dev->eeprom[0x19];

    if (system && dev->is_905b) {
        dev->pm_cap = 0x0001;
        if (parm & 0x0010)
            dev->pm_cap |= 0x0200 | 0x1000;
        if (parm & 0x0020)
            dev->pm_cap |= 0x0400 | 0x2000;
        if (parm & 0x0001)
            dev->pm_cap |= 0x4000;
        if (parm & 0x0008)
            dev->pm_cap |= 0x8000;
    }
}

static void
tc90x_eeprom_command(tc90x_t *dev, uint8_t val)
{
    uint8_t op   = (val >> 6) & 3;
    uint8_t addr = val & 0x3f;

    dev->eeprom_cmd = val;

    switch (op) {
        case 0: /* WriteDisable, WriteAll, EraseAll, WriteEnable */
            switch ((addr >> 4) & 3) {
                case 0:
                    dev->eeprom_write_enabled = 0;
                    break;
                case 1:
                    if (dev->eeprom_write_enabled) {
                        for (uint8_t i = 0; i < 64; i++)
                            dev->eeprom[i] &= dev->eeprom_data;
                    }
                    dev->eeprom_write_enabled = 0;
                    break;
                case 2:
                    if (dev->eeprom_write_enabled)
                        memset(dev->eeprom, 0xff, sizeof(dev->eeprom));
                    dev->eeprom_write_enabled = 0;
                    break;
                default:
                    dev->eeprom_write_enabled = 1;
                    break;
            }
            break;
        case 1: /* WriteRegister */
            if (dev->eeprom_write_enabled)
                dev->eeprom[addr] &= dev->eeprom_data;
            dev->eeprom_write_enabled = 0;
            break;
        case 2: /* ReadRegister */
            dev->eeprom_data = dev->eeprom[addr];
            break;
        default: /* EraseRegister */
            if (dev->eeprom_write_enabled)
                dev->eeprom[addr] = 0xffff;
            dev->eeprom_write_enabled = 0;
            break;
    }
}

/* Management interface */

static uint8_t
tc90x_xcvr(const tc90x_t *dev)
{
    return (uint8_t) ((dev->internal_config >> IC_XCVR_SHIFT) & IC_XCVR_MASK);
}

static int
tc90x_phy_an(const tc90x_t *dev)
{
    if (dev->is_900b && (tc90x_xcvr(dev) != XCVR_NWAY))
        return 0;
    return (dev->phy_ctrl & 0x1000) != 0;
}

static void
tc90x_phy_speed(const tc90x_t *dev, int *speed100, int *full)
{
    if (tc90x_phy_an(dev)) {
        uint16_t both = dev->phy_advert & 0x01e0;

        if (both & 0x0100) {
            *speed100 = 1;
            *full     = 1;
        } else if (both & 0x0080) {
            *speed100 = 1;
            *full     = 0;
        } else if (both & 0x0040) {
            *speed100 = 0;
            *full     = 1;
        } else {
            *speed100 = 0;
            *full     = 0;
        }
    } else {
        *speed100 = (dev->phy_ctrl & 0x2000) != 0;
        *full     = (dev->phy_ctrl & 0x0100) != 0;
    }
    if (dev->is_900b)
        *speed100 = 0;
}

static void
tc90x_phy_update(tc90x_t *dev)
{
    int speed100;
    int full;

    tc90x_phy_speed(dev, &speed100, &full);
    if (dev->card != NULL)
        dev->card->byte_period = speed100 ? NET_PERIOD_100M : NET_PERIOD_10M;
}

static void
tc90x_phy_reset(tc90x_t *dev)
{
    dev->phy_ctrl   = dev->is_900b ? 0x1100 : 0x3100;
    dev->phy_advert = dev->is_900b ? 0x0061 : 0x01e1;
    dev->phy_mr30   = 0x0008;
    dev->an_done    = dev->link_up;
    dev->link_latch = dev->link_up;
    tc90x_phy_update(dev);
}

static uint16_t
tc90x_phy_read_900b(tc90x_t *dev, uint8_t reg)
{
    int      speed100;
    int      full;
    int      an      = tc90x_phy_an(dev);
    int      partner = dev->link_up && an && dev->an_done;
    uint16_t v;

    tc90x_phy_speed(dev, &speed100, &full);

    switch (reg) {
        case 0x00: /* AutoNegControl */
            v = dev->phy_ctrl & ~(0x2000 | 0x1000 | 0x0100);
            if (an)
                v |= 0x1000;
            if (full)
                v |= 0x0100;
            return v;
        case 0x01: /* AutoNegStatus */
            v = 0x1809;
            if (dev->link_up && dev->link_latch)
                v |= 0x0004;
            dev->link_latch = dev->link_up;
            if (partner)
                v |= 0x0020;
            return v;
        case 0x04: /* AutoNegAdvert */
            return dev->phy_advert;
        case 0x05: /* AutoNegAbility */
            return partner ? 0x41e1 : 0x0000;
        case 0x06: /* AutoNegExpansion */
            return partner ? 0x0001 : 0x0000;
        default:
            return 0x0000;
    }
}

static uint16_t
tc90x_phy_read(tc90x_t *dev, uint8_t reg)
{
    int      speed100;
    int      full;
    uint16_t v;

    if (dev->is_900b)
        return tc90x_phy_read_900b(dev, reg);

    tc90x_phy_speed(dev, &speed100, &full);

    switch (reg) {
        case 0x00: /* MR0 Control */
            v = dev->phy_ctrl & ~(0x2000 | 0x0100);
            if (speed100)
                v |= 0x2000;
            if (full)
                v |= 0x0100;
            return v;
        case 0x01: /* MR1 Status */
            v = 0x7849;
            v |= 0x0008;
            if (dev->link_up && dev->link_latch)
                v |= 0x0004;
            dev->link_latch = dev->link_up;
            if ((dev->phy_ctrl & 0x1000) && dev->link_up && dev->an_done)
                v |= 0x0020;
            return v;
        case 0x02:
            return 0x0140;
        case 0x03:
            return 0x1241;
        case 0x04: /* MR4 Advertisement */
            return dev->phy_advert;
        case 0x05: /* MR5 Link Partner Ability */
            return (dev->link_up && (dev->phy_ctrl & 0x1000) && dev->an_done) ? 0x41e1 : 0x0000;
        case 0x06: /* MR6 Expansion */
            return (dev->link_up && (dev->phy_ctrl & 0x1000) && dev->an_done) ? 0x0005 : 0x0004;
        case 0x07: /* MR7 Next Page Transmit */
            return 0x2001;
        case 0x1c: /* MR28: link 10/100 */
            if (!dev->link_up)
                return 0x0000;
            return speed100 ? 0x0002 : 0x0001;
        case 0x1d:
            return 0x0000;
        case 0x1e:
            return dev->phy_mr30;
        default:
            return 0x0000;
    }
}

static void
tc90x_phy_write(tc90x_t *dev, uint8_t reg, uint16_t val)
{
    switch (reg) {
        case 0x00:
            if (val & 0x8000) {
                tc90x_phy_reset(dev);
                return;
            }
            dev->phy_ctrl = val & ~(dev->is_900b ? 0xa200 : 0x8200);
            if (val & 0x0200)
                dev->an_done = dev->link_up;
            tc90x_phy_update(dev);
            break;
        case 0x04:
            dev->phy_advert = (uint16_t) ((val & (dev->is_900b ? 0x2060 : 0xe1e0)) | 0x0001);
            tc90x_phy_update(dev);
            break;
        case 0x1e:
            if (!dev->is_900b)
                dev->phy_mr30 = val;
            break;
        default:
            break;
    }
}

static void
tc90x_mii_rise(tc90x_t *dev, uint8_t dir, uint8_t data)
{
    switch (dev->mii_state) {
        case MII_IDLE:
            if (dir && (data == 0))
                dev->mii_state = MII_START0;
            break;
        case MII_START0:
            if (!dir) {
                dev->mii_state = MII_IDLE;
            } else if (data) {
                dev->mii_state = MII_HEADER;
                dev->mii_count = 0;
                dev->mii_shift = 0;
            }
            break;
        case MII_HEADER:
            if (!dir) {
                dev->mii_state = MII_IDLE;
                break;
            }
            dev->mii_shift = (dev->mii_shift << 1) | data;
            if (++dev->mii_count == 12) {
                uint8_t op  = (dev->mii_shift >> 10) & 3;
                uint8_t phy = (dev->mii_shift >> 5) & 0x1f;
                uint8_t reg = dev->mii_shift & 0x1f;

                dev->mii_hdr     = (uint16_t) dev->mii_shift;
                dev->mii_present = (phy == PHY_ADDRESS);
                if (op == 2) {
                    dev->mii_state    = MII_READ;
                    dev->mii_count    = 0;
                    dev->mii_read_val = dev->mii_present ? tc90x_phy_read(dev, reg) : 0xffff;
                    dev->mii_out      = 1;
                } else if (op == 1) {
                    dev->mii_state = MII_WRITE;
                    dev->mii_count = 0;
                    dev->mii_shift = 0;
                } else {
                    dev->mii_state = MII_IDLE;
                }
            }
            break;
        case MII_WRITE:
            if (!dir) {
                dev->mii_state = MII_IDLE;
                break;
            }
            dev->mii_shift = (dev->mii_shift << 1) | data;
            if (++dev->mii_count == 18) {
                if (dev->mii_present)
                    tc90x_phy_write(dev, dev->mii_hdr & 0x1f, (uint16_t) (dev->mii_shift & 0xffff));
                dev->mii_state = MII_IDLE;
            }
            break;
        default: 
            break;
    }
}

static void
tc90x_mii_fall(tc90x_t *dev)
{
    if (dev->mii_state != MII_READ)
        return;

    dev->mii_count++;
    if (dev->mii_count == 1) {
        dev->mii_out = 1;
    } else if (dev->mii_count == 2) {
        dev->mii_out = dev->mii_present ? 0 : 1;
    } else if (dev->mii_count <= 18) {
        dev->mii_out = (dev->mii_read_val >> (18 - dev->mii_count)) & 1;
    } else {
        dev->mii_out   = 1;
        dev->mii_state = MII_IDLE;
    }
}

static void
tc90x_mgmt_write(tc90x_t *dev, uint16_t val)
{
    uint8_t clk  = val & MGMT_CLK;
    uint8_t data = (val & MGMT_DATA) ? 1 : 0;
    uint8_t dir  = (val & MGMT_DIR) ? 1 : 0;
    uint8_t old  = dev->mgmt_clk;

    dev->physical_mgmt = val & MGMT_VALID;
    dev->mgmt_clk      = clk;

    if (!old && clk)
        tc90x_mii_rise(dev, dir, data);
    else if (old && !clk)
        tc90x_mii_fall(dev);
}

static uint16_t
tc90x_mgmt_read(const tc90x_t *dev)
{
    uint16_t v = dev->physical_mgmt & (MGMT_CLK | MGMT_DIR | 0x8000);

    if (dev->physical_mgmt & MGMT_DIR) {
        if (dev->physical_mgmt & MGMT_DATA)
            v |= MGMT_DATA;
    } else if (dev->mii_out) {
        v |= MGMT_DATA;
    }
    return v;
}

static int
tc90x_set_link_state(void *priv, uint32_t link_state)
{
    tc90x_t *dev = (tc90x_t *) priv;
    uint8_t  up  = !(link_state & (NET_LINK_DOWN | NET_LINK_TEMP_DOWN));

    if (up != dev->link_up) {
        dev->link_up = up;
        if (!up)
            dev->link_latch = 0;
        dev->an_done = up;
    }
    return 0;
}

/* Transmit */

static void
tc90x_tx_status_push(tc90x_t *dev, uint8_t status)
{
    if (dev->tx_status_count >= TXS_STACK) {
        dev->tx_status[TXS_STACK - 1] = (uint8_t) (TXS_COMPLETE | TXS_OVERFLOW);
        dev->tx_enabled               = 0;
        dev->net_diag &= (uint16_t) ~DIAG_TX_ENABLED;
    } else {
        dev->tx_status[dev->tx_status_count++] = status;
    }
    tc90x_raise(dev, INT_TX_COMPLETE);
}

static uint8_t
tc90x_tx_status_read(const tc90x_t *dev)
{
    return (dev->tx_status_count > 0) ? dev->tx_status[0] : 0x00;
}

static void
tc90x_tx_status_pop(tc90x_t *dev)
{
    if (dev->tx_status_count > 0) {
        memmove(dev->tx_status, dev->tx_status + 1, (size_t) dev->tx_status_count - 1);
        dev->tx_status_count--;
    }
    if (dev->tx_status_count == 0)
        tc90x_lower(dev, INT_TX_COMPLETE);
}

static int tc90x_rx_frame(tc90x_t *dev, const uint8_t *buf, uint32_t len, int mac);

static void
tc90x_tx_emit(tc90x_t *dev, uint8_t *data, uint16_t len, uint32_t fsh)
{
    uint8_t status = TXS_COMPLETE;

    dev->tx_pkt_id = (uint8_t) (fsh >> FSH_PKT_ID_SHIFT);

    if (dev->net_diag & (DIAG_LB_FIFO | DIAG_LB_MAC | DIAG_LB_ENDEC | DIAG_LB_EXTERNAL))
        tc90x_rx_frame(dev, data, len, !(dev->net_diag & DIAG_LB_FIFO));
    if (!(dev->net_diag & (DIAG_LB_FIFO | DIAG_LB_MAC | DIAG_LB_ENDEC)))
        network_tx(dev->card, data, len);

    tc90x_stat_tx(dev, len);

    if (fsh & FSH_TX_INDICATE) {
        status |= TXS_INT_REQUESTED;
        tc90x_tx_status_push(dev, status);
    }
}

static void
tc90x_tx_drain(tc90x_t *dev)
{
    while (dev->tx_enabled && (dev->tx_q_count > 0)) {
        tc90x_txq_t *q = &dev->tx_q[dev->tx_q_head];

        tc90x_tx_emit(dev, q->data, q->len, q->fsh);
        dev->tx_fifo_used -= q->len;
        dev->tx_q_head = (uint8_t) ((dev->tx_q_head + 1) % TX_QUEUE);
        dev->tx_q_count--;
    }
    if (dev->tx_q_count == 0)
        dev->tx_fifo_used = 0;
}

static void
tc90x_tx_flush(tc90x_t *dev)
{
    dev->tx_q_head    = 0;
    dev->tx_q_count   = 0;
    dev->tx_fifo_used = 0;
}

static int
tc90x_tx_frame(tc90x_t *dev, uint8_t *data, uint16_t len, uint32_t fsh)
{
    if (dev->tx_enabled && (dev->tx_q_count == 0)) {
        tc90x_tx_emit(dev, data, len, fsh);
        return 1;
    }
    if ((dev->tx_q_count >= TX_QUEUE) || ((dev->tx_fifo_used + len) > TX_FIFO_SIZE))
        return 0;
    {
        tc90x_txq_t *q = &dev->tx_q[(dev->tx_q_head + dev->tx_q_count) % TX_QUEUE];

        memcpy(q->data, data, len);
        q->len = len;
        q->fsh = fsh;
        dev->tx_q_count++;
        dev->tx_fifo_used += len;
    }
    return 1;
}

/* Download engine */

static uint32_t
tc90x_real_time(const tc90x_t *dev)
{
    return (uint32_t) (tc90x_usec_since(dev->time_base) / 0.8) + dev->real_time_offset;
}

static int
tc90x_dpd_ready(tc90x_t *dev, uint32_t dpd, int load)
{
    uint32_t w1 = tc90x_rd32(dpd + 4);

    if (!(w1 & DPD_TYPE1))
        return 1;
    if (w1 & SCHED_LOAD) {
        if (load)
            dev->real_time_offset = (w1 & SCHED_TIME_MASK) - (uint32_t) (tc90x_usec_since(dev->time_base) / 0.8);
        return 1;
    }
    if (!(w1 & SCHED_VALID))
        return 1;
    return (((tc90x_real_time(dev) - (w1 & SCHED_TIME_MASK)) & 0xffffff) < 0x800000);
}

static int
tc90x_dn_step(tc90x_t *dev)
{
    uint32_t dpd;
    uint32_t w1;
    uint32_t fsh;
    uint32_t fsh_addr;
    uint32_t frag_base;
    uint32_t next;
    uint32_t len = 0;

    if (!tc90x_bus_master(dev) || dev->dn_stalled)
        return STEP_IDLE;

    if (dev->dn_wait_next) {
        if (!dev->dn_poll) {
            dev->dn_wait_next = 0;
            dev->dn_list_ptr  = 0;
            return STEP_IDLE;
        }
        next = tc90x_rd32(dev->dn_list_ptr) & ~7U;
        if (next == 0)
            return STEP_POLL;
        if (!tc90x_dpd_ready(dev, next, 0))
            return STEP_POLL;
        dev->dn_list_ptr  = next;
        dev->dn_wait_next = 0;
    }
    if (dev->dn_list_ptr == 0)
        return STEP_IDLE;

    dpd = dev->dn_list_ptr;
    w1  = tc90x_rd32(dpd + 4);
    if (w1 & DPD_TYPE1) {
        if (!tc90x_dpd_ready(dev, dpd, 1))
            return STEP_POLL;
        fsh_addr  = dpd + 8;
        frag_base = dpd + 0x10;
    } else {
        fsh_addr  = dpd + 4;
        frag_base = dpd + 8;
    }
    fsh = tc90x_rd32(fsh_addr);

    if (!(fsh & FSH_DPD_EMPTY)) {
        for (uint8_t n = 0; n < FRAG_MAX; n++) {
            uint32_t addr = tc90x_rd32(frag_base + (uint32_t) n * 8);
            uint32_t lw   = tc90x_rd32(frag_base + (uint32_t) n * 8 + 4);
            uint32_t flen = lw & FRAG_LEN_MASK;

            if (flen > (TX_BUF_SIZE - len))
                flen = TX_BUF_SIZE - len;
            if (flen > 0)
                dma_bm_read(addr, dev->tx_buf + len, flen, 4);
            len += flen;
            if (lw & FRAG_LAST)
                break;
        }

        if ((fsh & FSH_CRC_DISABLE) && (len > 4))
            len -= 4;

        if (!(fsh & FSH_RNDUP_DEFEAT) && (len & 1) && !(fsh & 1)) {
            uint32_t align = (fsh & 2) ? 2 : 4;

            while ((len % align) && (len < TX_BUF_SIZE))
                dev->tx_buf[len++] = 0;
        }

        if (dev->is_905b && (fsh & (FSH_ADD_IP | FSH_ADD_TCP | FSH_ADD_UDP)))
            tc90x_tx_checksums(dev, dev->tx_buf, len, fsh);

        while ((len < 60) && (len < TX_BUF_SIZE))
            dev->tx_buf[len++] = 0; 

        if (!tc90x_tx_frame(dev, dev->tx_buf, (uint16_t) len, fsh))
            return STEP_POLL;
    }

    tc90x_wr32(fsh_addr, fsh | FSH_DN_COMPLETE);

    if (tc90x_rd32(fsh_addr) & FSH_DN_INDICATE) {
        tc90x_raise(dev, INT_DN_COMPLETE);
        if ((dev->dma_ctrl & DMA_COUNTDOWN_MODE) && dev->countdown_pending) {
            dev->countdown_pending = 0;
            dev->countdown_start   = tc90x_now();
            dev->countdown_armed   = 1;
            dev->dma_ctrl |= DMA_ARM_COUNTDOWN;
            timer_on_auto(&dev->countdown_timer, (double) dev->countdown_value * tc90x_tick_us(dev));
        }
    }

    next = tc90x_rd32(dpd) & ~7U;
    if (next == 0) {
        if (dev->dn_poll)
            dev->dn_wait_next = 1;
        else
            dev->dn_list_ptr = 0;
        return STEP_PROGRESS;
    }
    if (dev->dn_poll && !tc90x_dpd_ready(dev, next, 0)) {
        dev->dn_wait_next = 1; 
        return STEP_PROGRESS;
    }
    dev->dn_list_ptr = next;
    return STEP_PROGRESS;
}

/* Upload engine and recieve FIFO */

static void
tc90x_rx_indicate(tc90x_t *dev)
{
    if (dev->rx_count > 0)
        tc90x_raise(dev, INT_RX_COMPLETE);
    else
        tc90x_lower(dev, INT_RX_COMPLETE);
}

static void
tc90x_rx_flush(tc90x_t *dev)
{
    dev->rx_head      = 0;
    dev->rx_count     = 0;
    dev->rx_fifo_used = 0;
    dev->fifo_diag &= (uint16_t) ~FIFO_RX_FULL;
    tc90x_lower(dev, INT_RX_COMPLETE | INT_RX_EARLY);
}

static void
tc90x_rx_discard(tc90x_t *dev)
{
    tc90x_frame_t *f;

    if (dev->rx_count == 0)
        return;
    f = &dev->rx_q[dev->rx_head];
    dev->rx_fifo_used -= (uint32_t) ((f->len + 3) & ~3);
    dev->rx_head = (uint8_t) ((dev->rx_head + 1) % RX_QUEUE);
    dev->rx_count--;
    dev->fifo_diag &= (uint16_t) ~FIFO_RX_FULL;
    tc90x_rx_indicate(dev);
}

static int
tc90x_rx_accept(const tc90x_t *dev, const uint8_t *dst)
{
    uint8_t f = dev->rx_filter;

    if (f & RXF_ALL)
        return 1;
    if (dst[0] & 0x01) {
        int bcast = (dst[0] & dst[1] & dst[2] & dst[3] & dst[4] & dst[5]) == 0xff;

        if (bcast && (f & (RXF_BROADCAST | RXF_MULTICAST)))
            return 1;
        if (!bcast && (f & RXF_MULTICAST))
            return 1;
        if (f & RXF_HASH) {
            uint8_t idx = tc90x_hash(dst);

            if (dev->is_900b)
                idx &= 0x3f;
            return (dev->hash_filter[idx >> 3] >> (idx & 7)) & 1;
        }
        return 0;
    }
    if (f & RXF_INDIVIDUAL) {
        for (uint8_t i = 0; i < 6; i++) {
            if ((dst[i] ^ dev->station_addr[i]) & ~dev->station_mask[i])
                return 0;
        }
        return 1;
    }
    return 0;
}

static int
tc90x_rx_frame(tc90x_t *dev, const uint8_t *buf, uint32_t io_len, int mac)
{
    tc90x_frame_t *f;
    uint32_t       len = io_len;
    uint32_t       crc;

    if (!dev->rx_enabled || (io_len < (mac ? 14U : 1U)))
        return 1;
    if (mac && !tc90x_rx_accept(dev, buf))
        return 1;

    if (len > NET_MAX_FRAME)
        len = NET_MAX_FRAME;
    if (mac && (len < 60))
        len = 60;

    if ((dev->rx_count >= RX_QUEUE) || ((dev->rx_fifo_used + ((len + 7) & ~3U)) > RX_FIFO_SIZE)) {
        dev->fifo_diag |= FIFO_RX_FULL;
        return 0;
    }

    f = &dev->rx_q[(dev->rx_head + dev->rx_count) % RX_QUEUE];
    memcpy(f->data, buf, (io_len < len) ? io_len : len);
    if (io_len < len)
        memset(f->data + io_len, 0, len - io_len);
    f->len    = (uint16_t) len;
    f->status = 0;

    if (mac) {
        if (len > dev->max_pkt_size)
            f->status |= UPS_OVERSIZED;
        else if (len < 60)
            f->status |= UPS_RUNT;
        if (dev->is_905b)
            f->status |= tc90x_rx_checksums(dev, f->data, len);
    }
    if (mac && (dev->media_status & MEDIA_CRC_STRIP_DIS)) {
        crc              = tc90x_crc32(f->data, len);
        f->data[len]     = (uint8_t) crc;
        f->data[len + 1] = (uint8_t) (crc >> 8);
        f->data[len + 2] = (uint8_t) (crc >> 16);
        f->data[len + 3] = (uint8_t) (crc >> 24);
        f->len += 4;
    }
    dev->rx_fifo_used += (uint32_t) ((f->len + 3) & ~3);
    dev->rx_count++;

    if (mac && !(f->status & UPS_ERROR_BITS))
        tc90x_stat_rx(dev, f->len);

    tc90x_rx_indicate(dev);
    tc90x_kick(dev);
    return 1;
}

static int
tc90x_rx(void *priv, uint8_t *buf, int io_len)
{
    return tc90x_rx_frame((tc90x_t *) priv, buf, (uint32_t) io_len, 1);
}

static int
tc90x_up_step(tc90x_t *dev)
{
    tc90x_frame_t *f;
    uint32_t       upd;
    uint32_t       status;
    uint32_t       next;
    uint32_t       pos = 0;
    uint32_t       space;
    uint32_t       out;

    if (!tc90x_bus_master(dev) || dev->up_stalled)
        return STEP_IDLE;

    if (dev->up_wait_next) {
        if (!dev->up_poll) {
            dev->up_wait_next = 0;
            dev->up_list_ptr  = 0;
            return STEP_IDLE;
        }
        next = tc90x_rd32(dev->up_list_ptr) & ~7U;
        if (next == 0)
            return (dev->rx_count > 0) ? STEP_POLL : STEP_IDLE;
        dev->up_list_ptr  = next;
        dev->up_wait_next = 0;
    }
    if ((dev->up_list_ptr == 0) || (dev->rx_count == 0))
        return STEP_IDLE;

    upd    = dev->up_list_ptr;
    status = tc90x_rd32(upd + 4);
    if (status & UPS_COMPLETE) {
        if (dev->up_poll)
            return STEP_POLL;
        dev->up_stalled = 1;
        return STEP_IDLE;
    }

    f = &dev->rx_q[dev->rx_head];

    out = 0;
    if (status & UPS_IMPLIED) {
        space = UPS_IMPLIED_LEN;
        out   = (f->len > space) ? space : f->len;
        if (out > 0)
            dma_bm_write(upd + 8, f->data, out, 4);
        pos = out;
    } else {
        for (uint8_t n = 0; n < FRAG_MAX; n++) {
            uint32_t addr = tc90x_rd32(upd + 8 + (uint32_t) n * 8);
            uint32_t lw   = tc90x_rd32(upd + 12 + (uint32_t) n * 8);
            uint32_t flen = lw & FRAG_LEN_MASK;

            if (flen > (uint32_t) (f->len - pos))
                flen = (uint32_t) (f->len - pos);
            if (flen > 0)
                dma_bm_write(addr, f->data + pos, flen, 4);
            pos += flen;
            if ((lw & FRAG_LAST) || (pos >= f->len))
                break;
        }
        out = pos;
    }

    status = (out & UPS_LEN_MASK) | UPS_COMPLETE | (f->status & ~UPS_IMPLIED);
    if (out < f->len)
        status |= UPS_OVERFLOW;
    if (status & UPS_ERROR_BITS)
        status |= UPS_ERROR;
    if (!(dev->mac_control & MAC_LARGE_PACKETS) && (f->len > 1514) && !(status & UPS_OVERSIZED))
        status |= UPS_OVERSIZED | UPS_ERROR;

    next = tc90x_rd32(upd) & ~7U;
    tc90x_wr32(upd + 4, status);
    dev->up_pkt_status = status & ~UPS_IMPLIED;

    tc90x_rx_discard(dev);
    tc90x_raise(dev, INT_UP_COMPLETE);

    if (next == 0) {
        if (dev->up_poll)
            dev->up_wait_next = 1;
        else
            dev->up_list_ptr = 0;
    } else {
        dev->up_list_ptr = next;
    }
    return STEP_PROGRESS;
}

/* Engine timer */

static void
tc90x_engine(void *priv)
{
    tc90x_t *dev   = (tc90x_t *) priv;
    int      dn    = STEP_IDLE;
    int      up    = STEP_IDLE;
    int      more  = 0;
    int      poll  = 0;
    double   delay = 0.0;

    for (uint8_t i = 0; i < 16; i++) {
        dn   = tc90x_dn_step(dev);
        up   = tc90x_up_step(dev);
        more = (dn == STEP_PROGRESS) || (up == STEP_PROGRESS);
        if (!more)
            break;
    }

    if (more) {
        delay = KICK_US;
    } else {
        if (dn == STEP_POLL) {
            double us = (double) dev->dn_poll * 0.32;

            delay = (us < POLL_MIN_US) ? POLL_IDLE_US : ((us < POLL_IDLE_US) ? POLL_IDLE_US : us);
            poll  = 1;
        }
        if (up == STEP_POLL) {
            double us = (double) dev->up_poll * 0.32;

            us = (us < POLL_MIN_US) ? POLL_MIN_US : us;
            if (!poll || (us < delay))
                delay = us;
            poll = 1;
        }
    }
    if (delay > 0.0)
        timer_on_auto(&dev->engine_timer, delay);
}

static void
tc90x_kick(tc90x_t *dev)
{
    timer_on_auto(&dev->engine_timer, KICK_US);
}

/* Countdown/FreeTimer */

static void
tc90x_countdown_expired(void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    dev->countdown_armed = 0;
    dev->dma_ctrl &= ~DMA_ARM_COUNTDOWN;
    tc90x_raise(dev, INT_REQUESTED);
}

static uint16_t
tc90x_countdown_read(const tc90x_t *dev)
{
    uint64_t ticks;

    if (dev->countdown_value == 0)
        return 0;
    ticks = (uint64_t) (tc90x_usec_since(dev->countdown_start) / tc90x_tick_us(dev));
    if (dev->countdown_pending)
        return dev->countdown_value;
    return (uint16_t) (dev->countdown_value - (uint16_t) ticks);
}

static void
tc90x_countdown_write(tc90x_t *dev, uint16_t val)
{
    timer_disable(&dev->countdown_timer);
    dev->countdown_value   = val;
    dev->countdown_armed   = 0;
    dev->countdown_pending = 0;
    dev->dma_ctrl &= ~DMA_ARM_COUNTDOWN;

    if (val == 0)
        return;
    dev->dma_ctrl |= DMA_ARM_COUNTDOWN;
    dev->countdown_start = tc90x_now();
    if (dev->dma_ctrl & DMA_COUNTDOWN_MODE) {
        dev->countdown_pending = 1;
    } else {
        dev->countdown_armed = 1;
        timer_on_auto(&dev->countdown_timer, (double) val * tc90x_tick_us(dev));
    }
}

/* Reset */

static void
tc90x_engines_reset(tc90x_t *dev, int down, int up)
{
    if (down) {
        dev->dn_list_ptr  = 0;
        dev->dn_stalled   = 0;
        dev->dn_wait_next = 0;
        tc90x_lower(dev, INT_DN_COMPLETE);
    }
    if (up) {
        dev->up_list_ptr   = 0;
        dev->up_stalled    = 0;
        dev->up_wait_next  = 0;
        dev->up_pkt_status = 0;
        dev->dma_ctrl &= ~DMA_UP_RXEARLY_EN;
        tc90x_lower(dev, INT_UP_COMPLETE);
    }
}

static void
tc90x_tx_reset(tc90x_t *dev, uint16_t mask)
{
    if (!(mask & 0x0004)) {
        dev->tx_enabled = 0;
        dev->net_diag &= (uint16_t) ~(DIAG_TX_ENABLED | DIAG_TX_FATAL);
        dev->tx_status_count = 0;
        tc90x_lower(dev, INT_TX_COMPLETE);
    }
    if (!(mask & 0x0008)) {
        tc90x_tx_flush(dev);
        dev->tx_start_thresh   = THRESH_OFF;
        dev->tx_reclaim_thresh = 8;
    }
    if (!(mask & 0x0100)) {
        tc90x_engines_reset(dev, 1, 0);
        dev->dma_ctrl &= ~(DMA_DN_COMPLETE);
    }
}

static void
tc90x_rx_reset(tc90x_t *dev, uint16_t mask)
{
    if (!(mask & 0x0004)) {
        dev->rx_enabled = 0;
        dev->net_diag &= (uint16_t) ~DIAG_RX_ENABLED;
        dev->rx_filter = 0;
    }
    if (!(mask & 0x0008)) {
        tc90x_rx_flush(dev);
        dev->rx_early_thresh = THRESH_OFF;
    }
    if (!(mask & 0x0100))
        tc90x_engines_reset(dev, 0, 1);
    dev->max_pkt_size = (dev->mac_control & MAC_LARGE_PACKETS) ? 4491 : 1514;
}

static void
tc90x_chip_reset(tc90x_t *dev)
{
    timer_disable(&dev->engine_timer);
    timer_disable(&dev->countdown_timer);

    dev->window            = 0;
    dev->latch             = 0;
    dev->timer_running     = 0;
    dev->int_status        = 0;
    dev->int_enable        = 0;
    dev->ind_enable        = 0;
    dev->cmd_low           = 0;
    dev->eeprom_cmd        = 0;
    dev->eeprom_data       = 0;
    dev->eeprom_write_enabled = 0;
    dev->bios_rom_addr     = 0;

    memset(dev->station_mask, 0, sizeof(dev->station_mask));
    memcpy(dev->station_addr, dev->mac, 6);
    dev->reset_options = 0x0002;

    dev->mac_control    = 0;
    dev->max_pkt_size   = 1514;
    dev->fifo_diag      = 0;
    dev->net_diag       = (uint16_t) ((((dev->is_900b ? dev->revision : (dev->revision >> 2)) & 0x1f)) << 1);
    dev->dc_enabled     = 0;
    dev->physical_mgmt  = 0;
    dev->media_status   = MEDIA_LINK_BEAT_ENABLE;
    dev->tx_start_thresh   = THRESH_OFF;
    dev->rx_early_thresh   = THRESH_OFF;
    dev->tx_reclaim_thresh = 8;
    dev->rx_filter         = 0;
    memset(dev->hash_filter, 0, sizeof(dev->hash_filter));
    dev->vlan_mask      = 0;
    dev->vlan_ethertype = 0;
    dev->pme_event      = 0;
    dev->debug_control  = 0;

    tc90x_stats_clear(dev);
    dev->stats_enabled = 0;

    dev->dma_ctrl        = 0;
    dev->dn_burst_thresh = 8;
    dev->dn_prio_thresh  = 4;
    dev->dn_poll         = 0;
    dev->up_burst_thresh = 8;
    dev->up_prio_thresh  = 4;
    dev->up_poll         = 0;
    dev->dn_max_burst    = 0;
    dev->up_max_burst    = 0;
    dev->tx_pkt_id       = 0;
    dev->countdown_value = 0;
    dev->countdown_armed = 0;
    dev->countdown_pending = 0;
    dev->real_time_offset  = 0;
    dev->time_base         = tc90x_now();

    tc90x_engines_reset(dev, 1, 1);

    dev->tx_enabled      = 0;
    dev->tx_status_count = 0;
    tc90x_tx_flush(dev);
    dev->rx_enabled = 0;
    tc90x_rx_flush(dev);

    dev->mii_state = MII_IDLE;
    dev->mii_out   = 1;
    dev->mgmt_clk  = 0;

    tc90x_update_irq(dev);
}

static void
tc90x_global_reset(tc90x_t *dev, uint16_t mask)
{
    dev->window = 0;
    dev->latch  = 0;
    dev->timer_running = 0;

    if (!(mask & 0x0004)) {
        tc90x_stats_clear(dev);
        dev->stats_enabled = 0;
        dev->net_diag &= (uint16_t) ~(DIAG_STATS_ENABLED | DIAG_LB_FIFO | DIAG_LB_MAC | DIAG_LB_ENDEC | DIAG_LB_EXTERNAL);
        dev->mac_control = 0;
        dev->rx_filter   = 0;
        dev->dc_enabled  = 0;
        dev->tx_enabled  = 0;
        dev->rx_enabled  = 0;
        dev->net_diag &= (uint16_t) ~(DIAG_TX_ENABLED | DIAG_RX_ENABLED);
        dev->tx_status_count = 0;
        tc90x_phy_reset(dev);
    }
    if (!(mask & 0x0008)) {
        tc90x_tx_flush(dev);
        tc90x_rx_flush(dev);
        dev->tx_start_thresh   = THRESH_OFF;
        dev->rx_early_thresh   = THRESH_OFF;
        dev->tx_reclaim_thresh = 8;
        dev->fifo_diag         = 0;
    }
    if (!(mask & 0x0010))
        tc90x_eeprom_load(dev, 0);
    if (!(mask & 0x0020)) {
        dev->int_status = 0;
        dev->int_enable = 0;
        dev->ind_enable = 0;
        tc90x_countdown_write(dev, 0);
    }
    if (!(mask & 0x0100)) {
        tc90x_engines_reset(dev, 1, 1);
        dev->dma_ctrl = 0;
    }
    /* FreeTimer is cleared. */
    dev->time_base = tc90x_now();

    if (dev->tx_status_count == 0)
        dev->int_status &= (uint16_t) ~INT_TX_COMPLETE;
    tc90x_rx_indicate(dev);
    tc90x_update_irq(dev);
}

static void
tc90x_reset(void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    tc90x_eeprom_load(dev, 1);
    tc90x_chip_reset(dev);
    tc90x_phy_reset(dev);

    dev->pci_command = 0;
    dev->pci_status  = 0;
    dev->io_base     = 0;
    dev->mem_base    = 0;
    dev->rom_ctl     = 0;
    dev->int_line    = 0;
    dev->cache_line  = 0;
    dev->latency     = 0;
    dev->power_state = 0;
    dev->pm_ctrl     = 0;
    tc90x_remap(dev);
}

/* NIC Commands */

static void
tc90x_command(tc90x_t *dev, uint16_t val)
{
    uint8_t  code  = (uint8_t) (val >> 11);
    uint16_t param = val & 0x07ff;

    switch (code) {
        case CMD_GLOBAL_RESET:
            tc90x_global_reset(dev, val & 0x07ff);
            break;
        case CMD_SELECT_WINDOW:
            dev->window = (uint8_t) (val & 7);
            break;
        case CMD_ENABLE_DC_CONVERTER:
            if (dev->has_aui_coax)
                dev->dc_enabled = 1;
            break;
        case CMD_DISABLE_DC_CONVERTER:
            dev->dc_enabled = 0;
            break;
        case CMD_RX_DISABLE:
            dev->rx_enabled = 0;
            dev->net_diag &= (uint16_t) ~DIAG_RX_ENABLED;
            break;
        case CMD_RX_ENABLE:
            dev->rx_enabled = 1;
            dev->net_diag |= DIAG_RX_ENABLED;
            break;
        case CMD_RX_RESET:
            tc90x_rx_reset(dev, val & 0x010f);
            break;
        case CMD_STALL:
            switch (val & 3) {
                case 0: /* UpStall */
                    dev->up_stalled = 1;
                    break;
                case 1: /* UpUnStall */
                    dev->up_stalled = 0;
                    tc90x_kick(dev);
                    break;
                case 2: /* DnStall */
                    dev->dn_stalled = 1;
                    break;
                default: /* DnUnStall */
                    dev->dn_stalled = 0;
                    tc90x_kick(dev);
                    break;
            }
            break;
        case CMD_TX_ENABLE:
            dev->tx_enabled = 1;
            dev->net_diag |= DIAG_TX_ENABLED;
            dev->net_diag &= (uint16_t) ~DIAG_TX_FATAL;
            tc90x_tx_drain(dev);
            tc90x_kick(dev);
            break;
        case CMD_TX_DISABLE:
            dev->tx_enabled = 0;
            dev->net_diag &= (uint16_t) ~DIAG_TX_ENABLED;
            break;
        case CMD_TX_RESET:
            tc90x_tx_reset(dev, val & 0x010f);
            break;
        case CMD_REQUEST_INTERRUPT:
            tc90x_raise(dev, INT_REQUESTED);
            if (!dev->latch) {
                dev->timer_start   = tc90x_now();
                dev->timer_running = 1;
            }
            break;
        case CMD_ACK_INTERRUPT:
            if (param & ACK_LATCH)
                dev->latch = 0;
            dev->int_status &= (uint16_t) ~(param & (ACK_RXEARLY | ACK_INTREQ | ACK_DNCMPL | ACK_UPCMPL));
            tc90x_update_irq(dev);
            break;
        case CMD_SET_INTERRUPT_EN:
            dev->int_enable = param & INT_SOURCES;
            tc90x_update_irq(dev);
            break;
        case CMD_SET_INDICATION_EN:
            dev->ind_enable = param & INT_SOURCES;
            tc90x_update_irq(dev);
            break;
        case CMD_SET_RX_FILTER:
            dev->rx_filter = (uint8_t) (val & (dev->is_905b ? 0x1f : 0x0f));
            break;
        case CMD_SET_RX_EARLY_THRESH:
            dev->rx_early_thresh = (uint16_t) ((param & 0x7ff) << 2);
            break;
        case CMD_SET_TX_START_THRESH:
            dev->tx_start_thresh = (uint16_t) ((param & 0x7ff) << 2);
            break;
        case CMD_SET_TX_RECLAIM:
            if (!dev->is_905b)
                break;
            dev->tx_reclaim_thresh = (uint8_t) (val & 0xff);
            break;
        case CMD_SET_HASH_FILTER_BIT: {
            uint8_t idx = (uint8_t) (val & (dev->is_900b ? 0x3f : 0xff));

            if (!dev->is_905b)
                break;

            if (val & 0x0400)
                dev->hash_filter[idx >> 3] |= (uint8_t) (1 << (idx & 7));
            else
                dev->hash_filter[idx >> 3] &= (uint8_t) ~(1 << (idx & 7));
            break;
        }
        case CMD_STATISTICS_ENABLE:
            dev->stats_enabled = 1;
            dev->net_diag |= DIAG_STATS_ENABLED;
            break;
        case CMD_STATISTICS_DISABLE:
            dev->stats_enabled = 0;
            dev->net_diag &= (uint16_t) ~DIAG_STATS_ENABLED;
            break;
        default:
            tc90x_log("3C90x: unknown command %04x\n", val);
            break;
    }
}

/* Register file */

static uint32_t
tc90x_stats_dword(const tc90x_t *dev, uint8_t off)
{
    switch (off) {
        case 0x00:
            return (uint32_t) dev->carrier_lost | ((uint32_t) dev->sqe_errors << 8) |
                   ((uint32_t) dev->multiple_coll << 16) | ((uint32_t) dev->single_coll << 24);
        case 0x04:
            return (uint32_t) dev->late_coll | ((uint32_t) dev->rx_overruns << 8) |
                   ((uint32_t) (dev->frames_xmitted & 0xff) << 16) | ((uint32_t) (dev->frames_rcvd & 0xff) << 24);
        case 0x08:
            return (uint32_t) dev->frames_deferred |
                   ((uint32_t) (((dev->frames_rcvd >> 8) & 0x03) | (((dev->frames_xmitted >> 8) & 0x03) << 4)) << 8) |
                   ((uint32_t) (dev->bytes_rcvd & 0xffff) << 16);
        default:
            return dev->bytes_xmitted & 0xffff;
    }
}

/* Registers the 3C905 does not have: the download and upload scheduling and
   burst controls, RealTimeCnt, the debug registers and PowerMgmtCtrl. */
static int
tc90x_905_absent(uint8_t off)
{
    return (off == 0x28) || (off == 0x2c) || (off == 0x3c) || (off >= 0x40);
}

static uint32_t
tc90x_dword_read(tc90x_t *dev, uint8_t off)
{
    uint32_t v = 0;

    if (off < 0x10) {
        switch (dev->window) {
            case 0:
                if (off == 0x04)
                    v = dev->bios_rom_addr;
                else if (off == 0x08)
                    v = (uint32_t) dev->eeprom_cmd << 16 |
                        (dev->has_rom ? dev->bios_rom.rom[dev->bios_rom_addr & (TC90X_ROM_SIZE - 1)] : 0xff);
                else if (off == 0x0c)
                    v = dev->eeprom_data;
                break;
            case 2:
                if (off == 0x00)
                    v = (uint32_t) dev->station_addr[0] | ((uint32_t) dev->station_addr[1] << 8) |
                        ((uint32_t) dev->station_addr[2] << 16) | ((uint32_t) dev->station_addr[3] << 24);
                else if (off == 0x04)
                    v = (uint32_t) dev->station_addr[4] | ((uint32_t) dev->station_addr[5] << 8) |
                        ((uint32_t) dev->station_mask[0] << 16) | ((uint32_t) dev->station_mask[1] << 24);
                else if (off == 0x08)
                    v = (uint32_t) dev->station_mask[2] | ((uint32_t) dev->station_mask[3] << 8) |
                        ((uint32_t) dev->station_mask[4] << 16) | ((uint32_t) dev->station_mask[5] << 24);
                else
                    v = dev->reset_options;
                break;
            case 3:
                if (off == 0x00)
                    v = dev->internal_config;
                else if (off == 0x04)
                    v = (uint32_t) dev->max_pkt_size | ((uint32_t) dev->mac_control << 16);
                else if (off == 0x08)
                    v = (uint32_t) dev->media_options | ((uint32_t) ((RX_FIFO_SIZE - dev->rx_fifo_used) & 0xffff) << 16);
                else
                    v = (TX_FIFO_SIZE - dev->tx_fifo_used) & 0xffff;
                break;
            case 4:
                if (off == 0x04) {
                    uint16_t fd = dev->fifo_diag;

                    if (fd & 0x0001)
                        fd |= 0x0008;
                    if (fd & 0x0010)
                        fd |= 0x0080;
                    v = (uint32_t) fd | ((uint32_t) dev->net_diag << 16);
                }
                else if (off == 0x08) {
                    uint16_t media = dev->media_status & MEDIA_WRITABLE;

                    if (dev->link_up || !(dev->media_status & MEDIA_LINK_BEAT_ENABLE))
                        media |= MEDIA_LINK_DETECT;
                    if (dev->is_900b) {
                        if (dev->dc_enabled)
                            media |= MEDIA_DC_ENABLED;
                        if (tc90x_xcvr(dev) != XCVR_AUI)
                            media |= MEDIA_AUI_DISABLE;
                    }
                    v = (uint32_t) tc90x_mgmt_read(dev) | ((uint32_t) media << 16);
                } else if (off == 0x0c)
                    v = (uint32_t) dev->bad_ssd | ((uint32_t) (((dev->bytes_rcvd >> 16) & 0x0f) | (((dev->bytes_xmitted >> 16) & 0x0f) << 4)) << 8);
                break;
            case 5:
                if (off == 0x00)
                    v = dev->tx_start_thresh;
                else if (off == 0x04)
                    v = (uint32_t) dev->rx_early_thresh << 16;
                else if (off == 0x08)
                    v = (uint32_t) dev->rx_filter | ((uint32_t) dev->tx_reclaim_thresh << 8) | ((uint32_t) dev->int_enable << 16);
                else
                    v = dev->ind_enable;
                break;
            case 6:
                v = tc90x_stats_dword(dev, off);
                break;
            case 7:
                if (!dev->is_905b)
                    break;
                if (off == 0x00)
                    v = dev->vlan_mask;
                else if (off == 0x04)
                    v = dev->vlan_ethertype;
                else if (off == 0x0c)
                    v = dev->pme_event;
                break;
            default:
                break;
        }
        if (off == 0x0c)
            v = (v & 0xffff) | ((uint32_t) tc90x_int_status(dev) << 16);
        return v;
    }

    if (!dev->is_905b && tc90x_905_absent(off))
        return 0;

    switch (off) {
        case 0x18:
            return (uint32_t) dev->tx_pkt_id | ((uint32_t) tc90x_timer_read(dev) << 16) |
                   ((uint32_t) tc90x_tx_status_read(dev) << 24);
        case 0x1c:
            return (uint32_t) tc90x_int_status(dev) << 16; /* IntStatusAuto */
        case 0x20: {
            uint32_t d = dev->dma_ctrl & ~(DMA_DN_STALLED | DMA_UP_COMPLETE | DMA_DN_COMPLETE);

            if (dev->dn_stalled)
                d |= DMA_DN_STALLED;
            if (dev->int_status & INT_UP_COMPLETE)
                d |= DMA_UP_COMPLETE;
            if (dev->int_status & INT_DN_COMPLETE)
                d |= DMA_DN_COMPLETE;
            return d;
        }
        case 0x24:
            return dev->dn_list_ptr;
        case 0x28:
            return (uint32_t) dev->dn_burst_thresh << 16;
        case 0x2c:
            return (uint32_t) dev->dn_prio_thresh | ((uint32_t) dev->dn_poll << 8);
        case 0x30: {
            uint32_t s = dev->up_pkt_status & ~UPS_STALLED;

            if (dev->up_stalled)
                s |= UPS_STALLED;
            return s;
        }
        case 0x34:
            return (uint32_t) ((uint16_t) (tc90x_usec_since(dev->time_base) / tc90x_tick_us(dev))) |
                   ((uint32_t) tc90x_countdown_read(dev) << 16);
        case 0x38:
            return dev->up_list_ptr;
        case 0x3c:
            return (uint32_t) dev->up_prio_thresh | ((uint32_t) dev->up_poll << 8) | ((uint32_t) dev->up_burst_thresh << 16);
        case 0x40:
            return tc90x_real_time(dev);
        case 0x70:
            return 0; /* DebugData */
        case 0x74:
            return dev->debug_control;
        case 0x78:
            return (uint32_t) dev->dn_max_burst | ((uint32_t) dev->up_max_burst << 16);
        case 0x7c:
            return dev->pm_ctrl;
        default:
            return 0;
    }
}

static void
tc90x_read_effects(tc90x_t *dev, uint8_t off, uint8_t size)
{
#define COVERS(a) ((off <= (a)) && ((uint32_t) off + size > (a)))

    if (dev->is_905b && (off <= REG_INT_AUTO) && ((uint32_t) off + size > REG_INT_AUTO) && (off >= 0x10)) {
        dev->int_enable = 0;
        dev->int_status &= (uint16_t) ~(INT_DN_COMPLETE | INT_UP_COMPLETE | INT_RX_EARLY | INT_REQUESTED);
        dev->latch = 0;
        tc90x_update_irq(dev);
        return;
    }

    if ((off < 0x10) && (dev->window == 6)) {
        if (COVERS(0x00))
            dev->carrier_lost = 0;
        if (COVERS(0x01))
            dev->sqe_errors = 0;
        if (COVERS(0x02))
            dev->multiple_coll = 0;
        if (COVERS(0x03))
            dev->single_coll = 0;
        if (COVERS(0x04))
            dev->late_coll = 0;
        if (COVERS(0x05))
            dev->rx_overruns = 0;
        if (COVERS(0x06))
            dev->frames_xmitted &= ~0xffU;
        if (COVERS(0x07))
            dev->frames_rcvd &= ~0xffU;
        if (COVERS(0x08))
            dev->frames_deferred = 0;
        if (COVERS(0x09)) {
            dev->frames_xmitted &= 0xff;
            dev->frames_rcvd &= 0xff;
        }
        if (COVERS(0x0b))
            dev->bytes_rcvd &= ~0xffffU;
        if (COVERS(0x0d))
            dev->bytes_xmitted &= ~0xffffU;
        tc90x_stats_indicate(dev);
    } else if ((off < 0x10) && (dev->window == 4)) {
        if (COVERS(0x0c))
            dev->bad_ssd = 0;
        if (COVERS(0x0d)) {
            dev->bytes_rcvd &= 0xffff;
            dev->bytes_xmitted &= 0xffff;
        }
        tc90x_stats_indicate(dev);
    }
#undef COVERS
}

static uint32_t
tc90x_reg_read(tc90x_t *dev, uint16_t addr, uint8_t size)
{
    uint8_t  off = (uint8_t) (addr & 0x7f);
    uint32_t v   = tc90x_dword_read(dev, (uint8_t) (off & ~3));

    v >>= (off & 3) * 8;
    if (size == 1)
        v &= 0xff;
    else if (size == 2)
        v &= 0xffff;

    tc90x_read_effects(dev, off, size);
    return v;
}

#define BYTE_W(m, i) ((m) & (1U << (i)))
#define MERGE16(field, old, val, bm, lo) \
    ((uint16_t) (((old) & ~((BYTE_W(bm, lo) ? 0x00ffU : 0) | (BYTE_W(bm, (lo) + 1) ? 0xff00U : 0))) | \
                 ((val) & ((BYTE_W(bm, lo) ? 0x00ffU : 0) | (BYTE_W(bm, (lo) + 1) ? 0xff00U : 0)))))


static uint32_t
tc90x_wbytes(uint32_t val, uint8_t bm, uint8_t lo, uint8_t n)
{
    uint32_t r = 0;

    for (uint8_t i = 0; i < n; i++) {
        if (bm & (1U << (lo + i)))
            r |= ((val >> ((lo + i) * 8)) & 0xff) << (i * 8);
    }
    return r;
}

static void
tc90x_stats_add(tc90x_t *dev, uint8_t off, uint32_t val, uint8_t bm)
{
    uint32_t b;

    switch (off) {
        case 0x00:
            dev->carrier_lost  = (uint8_t) (dev->carrier_lost + tc90x_wbytes(val, bm, 0, 1));
            dev->sqe_errors    = (uint8_t) (dev->sqe_errors + tc90x_wbytes(val, bm, 1, 1));
            dev->multiple_coll = (uint8_t) (dev->multiple_coll + tc90x_wbytes(val, bm, 2, 1));
            dev->single_coll   = (uint8_t) (dev->single_coll + tc90x_wbytes(val, bm, 3, 1));
            break;
        case 0x04:
            dev->late_coll      = (uint8_t) (dev->late_coll + tc90x_wbytes(val, bm, 0, 1));
            dev->rx_overruns    = (uint8_t) (dev->rx_overruns + tc90x_wbytes(val, bm, 1, 1));
            dev->frames_xmitted = (dev->frames_xmitted + tc90x_wbytes(val, bm, 2, 1)) & 0x3ff;
            dev->frames_rcvd    = (dev->frames_rcvd + tc90x_wbytes(val, bm, 3, 1)) & 0x3ff;
            break;
        case 0x08:
            dev->frames_deferred = (uint8_t) (dev->frames_deferred + tc90x_wbytes(val, bm, 0, 1));
            b                    = tc90x_wbytes(val, bm, 1, 1); /* UpperFramesOk */
            dev->frames_rcvd     = (dev->frames_rcvd + ((b & 3) << 8)) & 0x3ff;
            dev->frames_xmitted  = (dev->frames_xmitted + (((b >> 4) & 3) << 8)) & 0x3ff;
            dev->bytes_rcvd      = (dev->bytes_rcvd + tc90x_wbytes(val, bm, 2, 2)) & 0xfffff;
            break;
        case 0x0c:
            dev->bytes_xmitted = (dev->bytes_xmitted + tc90x_wbytes(val, bm, 0, 2)) & 0xfffff;
            break;
        case 0x4c:
            dev->bad_ssd = (uint8_t) (dev->bad_ssd + tc90x_wbytes(val, bm, 0, 1));
            b            = tc90x_wbytes(val, bm, 1, 1); /* UpperBytesOk */
            dev->bytes_rcvd    = (dev->bytes_rcvd + ((b & 0x0f) << 16)) & 0xfffff;
            dev->bytes_xmitted = (dev->bytes_xmitted + (((b >> 4) & 0x0f) << 16)) & 0xfffff;
            break;
        default:
            break;
    }
    tc90x_stats_indicate(dev);
}

static void
tc90x_dword_write(tc90x_t *dev, uint8_t off, uint32_t val, uint8_t bm)
{
    uint32_t cur = tc90x_dword_read(dev, off);
    uint32_t mask = (BYTE_W(bm, 0) ? 0x000000ffU : 0) | (BYTE_W(bm, 1) ? 0x0000ff00U : 0) |
                    (BYTE_W(bm, 2) ? 0x00ff0000U : 0) | (BYTE_W(bm, 3) ? 0xff000000U : 0);
    uint32_t nv   = (cur & ~mask) | (val & mask);

    if (!dev->is_905b && tc90x_905_absent(off))
        return;

    if (off < 0x10) {
        switch (dev->window) {
            case 0:
                if (off == 0x04) {
                    dev->bios_rom_addr = nv & (TC90X_ROM_SIZE - 1);
                } else if ((off == 0x08) && BYTE_W(bm, 2)) {
                    tc90x_eeprom_command(dev, (uint8_t) (nv >> 16));
                } else if (off == 0x0c) {
                    dev->eeprom_data = MERGE16(dev->eeprom_data, dev->eeprom_data, val, bm, 0);
                }
                break;
            case 2:
                if (off == 0x00) {
                    for (uint8_t i = 0; i < 4; i++)
                        if (BYTE_W(bm, i))
                            dev->station_addr[i] = (uint8_t) (val >> (i * 8));
                } else if (off == 0x04) {
                    for (uint8_t i = 0; i < 2; i++)
                        if (BYTE_W(bm, i))
                            dev->station_addr[4 + i] = (uint8_t) (val >> (i * 8));
                    for (uint8_t i = 2; i < 4; i++)
                        if (BYTE_W(bm, i))
                            dev->station_mask[i - 2] = (uint8_t) (val >> (i * 8));
                } else if (off == 0x08) {
                    for (uint8_t i = 0; i < 4; i++)
                        if (BYTE_W(bm, i))
                            dev->station_mask[2 + i] = (uint8_t) (val >> (i * 8));
                }
                break;
            case 3:
                if (off == 0x00) {
                    dev->internal_config = nv;
                    tc90x_remap(dev);
                } else if (off == 0x04) {
                    dev->max_pkt_size = MERGE16(dev->max_pkt_size, dev->max_pkt_size, val, bm, 0) & 0x1fff;
                    dev->mac_control  = (uint16_t) (MERGE16(dev->mac_control, dev->mac_control, val >> 16, bm, 2) & MAC_WRITABLE);
                }
                break;
            case 4:
                if (off == 0x04) {
                    dev->fifo_diag = (uint16_t) ((dev->fifo_diag & ~FIFO_DIAG_WRITABLE) |
                                                 (MERGE16(dev->fifo_diag, dev->fifo_diag, val, bm, 0) & FIFO_DIAG_WRITABLE));
                    {
                        uint16_t nd = MERGE16(dev->net_diag, dev->net_diag, val >> 16, bm, 2);

                        dev->net_diag = (uint16_t) ((dev->net_diag & ~DIAG_WRITABLE) | (nd & DIAG_WRITABLE));
                    }
                } else if (off == 0x08) {
                    if (BYTE_W(bm, 0) || BYTE_W(bm, 1))
                        tc90x_mgmt_write(dev, (uint16_t) (BYTE_W(bm, 0) ? (val & 0xffff) : ((val & 0xff00) | (dev->physical_mgmt & 0x00ff))));
                    if (BYTE_W(bm, 2))
                        dev->media_status = (uint16_t) ((dev->media_status & ~MEDIA_WRITABLE) | ((val >> 16) & MEDIA_WRITABLE));
                }
                else if (off == 0x0c)
                    tc90x_stats_add(dev, 0x40 | off, val, bm); /* BadSSD, UpperBytesOk */
                break;
            case 6:
                tc90x_stats_add(dev, off, val, bm);
                break;
            case 7:
                if (!dev->is_905b)
                    break;
                if (off == 0x00)
                    dev->vlan_mask = MERGE16(dev->vlan_mask, dev->vlan_mask, val, bm, 0);
                else if (off == 0x04)
                    dev->vlan_ethertype = MERGE16(dev->vlan_ethertype, dev->vlan_ethertype, val, bm, 0);
                else if (off == 0x0c)
                    dev->pme_event = (uint16_t) ((dev->pme_event & ~0x0007) | (MERGE16(dev->pme_event, dev->pme_event, val, bm, 0) & 0x0007));
                break;
            default:
                break;
        }
        return;
    }

    switch (off) {
        case 0x18:
            if (BYTE_W(bm, 3))
                tc90x_tx_status_pop(dev);
            break;
        case 0x20:
            dev->dma_ctrl = (dev->dma_ctrl & ~DMA_WRITABLE) | (nv & DMA_WRITABLE);
            break;
        case 0x24:
            if (BYTE_W(bm, 3) && (dev->dn_list_ptr == 0)) {
                dev->dn_list_ptr  = nv & ~7U;
                dev->dn_wait_next = 0;
                tc90x_kick(dev);
            }
            break;
        case 0x28:
            if (BYTE_W(bm, 2))
                dev->dn_burst_thresh = (uint8_t) ((val >> 16) & 0x1f);
            break;
        case 0x2c:
            if (BYTE_W(bm, 0))
                dev->dn_prio_thresh = (uint8_t) (val & 0x3f);
            if (BYTE_W(bm, 1)) {
                dev->dn_poll = (uint8_t) ((val >> 8) & 0x7f);
                tc90x_kick(dev);
            }
            break;
        case 0x34:
            if (BYTE_W(bm, 3))
                tc90x_countdown_write(dev, (uint16_t) (nv >> 16));
            break;
        case 0x38:
            if (BYTE_W(bm, 3)) {
                dev->up_list_ptr   = nv & ~7U;
                dev->up_wait_next  = 0;
                dev->up_pkt_status = 0;
                tc90x_kick(dev);
            }
            break;
        case 0x3c:
            if (BYTE_W(bm, 0))
                dev->up_prio_thresh = (uint8_t) (val & 0x1f);
            if (BYTE_W(bm, 1)) {
                dev->up_poll = (uint8_t) ((val >> 8) & 0x7f);
                tc90x_kick(dev);
            }
            if (BYTE_W(bm, 2))
                dev->up_burst_thresh = (uint8_t) ((val >> 16) & 0x1f);
            break;
        case 0x74:
            dev->debug_control = (uint16_t) (MERGE16(dev->debug_control, dev->debug_control, val, bm, 0) & 0x801f);
            break;
        case 0x78:
            if (BYTE_W(bm, 0) || BYTE_W(bm, 1))
                dev->dn_max_burst = MERGE16(dev->dn_max_burst, dev->dn_max_burst, val, bm, 0) & 0x07e0;
            if (BYTE_W(bm, 2) || BYTE_W(bm, 3))
                dev->up_max_burst = MERGE16(dev->up_max_burst, dev->up_max_burst, val >> 16, bm, 2) & 0x07e0;
            break;
        case 0x7c:
            if (dev->is_905b && (BYTE_W(bm, 0) || BYTE_W(bm, 1))) {
                dev->pm_ctrl = (uint16_t) ((dev->pm_ctrl & 0x80fc) | (val & 0x0003) | (val & 0x0100));
                dev->power_state = (uint8_t) (dev->pm_ctrl & 3);
                tc90x_remap(dev);
            }
            break;
        default:
            break;
    }
}

static void
tc90x_reg_write(tc90x_t *dev, uint16_t addr, uint32_t val, uint8_t size)
{
    uint8_t off = (uint8_t) (addr & 0x7f);
    uint8_t bm;

    /* On the 3C90x the IntStatus/Command register also sits at host
       offset 1Eh, outside the register windows (3C90x and 3C90xB NICs
       Technical Reference, Table 4, p. 34 / PDF 34), and 3Com's own
       drivers write their interrupt acknowledge there. The 3C90xB puts
       the read-only IntStatusAuto at that offset instead (Table 6,
       p. 36 / PDF 36). Offsets 1Ch-1Dh are reserved on the 3C90x
       (Table 4), so a dword write at 1Ch carries only the command in
       its upper word. */
    if (!dev->is_905b && (off >= 0x1c) && (off < 0x20)) {
        if (size == 4) {
            tc90x_command(dev, (uint16_t) (val >> 16));
            return;
        }
        if (off >= 0x1e)
            off -= 0x10;
    }

    if ((off == REG_COMMAND) && (size == 2)) {
        tc90x_command(dev, (uint16_t) val);
        return;
    }
    if ((off == REG_COMMAND + 1) && (size == 1)) {
        tc90x_command(dev, (uint16_t) ((val & 0xff) << 8 | dev->cmd_low));
        dev->cmd_low = 0;
        return;
    }
    if ((off == REG_COMMAND) && (size == 1)) {
        dev->cmd_low = (uint8_t) val;
        return;
    }
    if (((off & ~3) == 0x0c) && (off < 0x10)) {
        uint8_t first = off & 3;
        uint8_t last  = (uint8_t) (first + size - 1);

        if (last >= 2) {
            uint16_t cmd = (uint16_t) ((val >> ((2 - first) * 8)) & 0xffff);

            if (first >= 2)
                cmd = (uint16_t) ((first == 2) ? val : ((val & 0xff) << 8));
            if (first < 2 && size == 4)
                tc90x_dword_write(dev, 0x0c, val, 0x03);
            else if (first < 2)
                tc90x_dword_write(dev, 0x0c, val << (first * 8), (uint8_t) (((1U << size) - 1) << first) & 0x03);
            tc90x_command(dev, cmd);
            return;
        }
    }

    bm = (uint8_t) (((1U << size) - 1) << (off & 3));
    tc90x_dword_write(dev, (uint8_t) (off & ~3), val << ((off & 3) * 8), bm);
}

/* Memory and I/O handlers */

static uint8_t
tc90x_read(uint16_t port, void *priv)
{
    return (uint8_t) tc90x_reg_read((tc90x_t *) priv, port, 1);
}

static uint16_t
tc90x_readw(uint16_t port, void *priv)
{
    return (uint16_t) tc90x_reg_read((tc90x_t *) priv, port, 2);
}

static uint32_t
tc90x_readl(uint16_t port, void *priv)
{
    return tc90x_reg_read((tc90x_t *) priv, port, 4);
}

static void
tc90x_write(uint16_t port, uint8_t val, void *priv)
{
    tc90x_reg_write((tc90x_t *) priv, port, val, 1);
}

static void
tc90x_writew(uint16_t port, uint16_t val, void *priv)
{
    tc90x_reg_write((tc90x_t *) priv, port, val, 2);
}

static void
tc90x_writel(uint16_t port, uint32_t val, void *priv)
{
    tc90x_reg_write((tc90x_t *) priv, port, val, 4);
}

static uint8_t
tc90x_mem_readb(uint32_t addr, void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    return (uint8_t) tc90x_reg_read(dev, (uint16_t) (addr - dev->mem_base), 1);
}

static uint16_t
tc90x_mem_readw(uint32_t addr, void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    return (uint16_t) tc90x_reg_read(dev, (uint16_t) (addr - dev->mem_base), 2);
}

static uint32_t
tc90x_mem_readl(uint32_t addr, void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    return tc90x_reg_read(dev, (uint16_t) (addr - dev->mem_base), 4);
}

static void
tc90x_mem_writeb(uint32_t addr, uint8_t val, void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    tc90x_reg_write(dev, (uint16_t) (addr - dev->mem_base), val, 1);
}

static void
tc90x_mem_writew(uint32_t addr, uint16_t val, void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    tc90x_reg_write(dev, (uint16_t) (addr - dev->mem_base), val, 2);
}

static void
tc90x_mem_writel(uint32_t addr, uint32_t val, void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    tc90x_reg_write(dev, (uint16_t) (addr - dev->mem_base), val, 4);
}

/* PCI Configuration */

static void
tc90x_remap(tc90x_t *dev)
{
    uint8_t d0 = (dev->power_state == 0);

    if (dev->io_mapped) {
        io_removehandler(dev->io_mapped, dev->is_905b ? 128 : 64, tc90x_read, tc90x_readw, tc90x_readl, tc90x_write, tc90x_writew, tc90x_writel, dev);
        dev->io_mapped = 0;
    }
    if ((dev->pci_command & 0x01) && d0 && (dev->io_base != 0)) {
        io_sethandler(dev->io_base, dev->is_905b ? 128 : 64, tc90x_read, tc90x_readw, tc90x_readl, tc90x_write, tc90x_writew, tc90x_writel, dev);
        dev->io_mapped = dev->io_base;
    }

    mem_mapping_disable(&dev->mem_mapping);
    if ((dev->pci_command & 0x02) && d0 && (dev->mem_base != 0))
        mem_mapping_set_addr(&dev->mem_mapping, dev->mem_base, 128);

    if (dev->has_rom) {
        mem_mapping_disable(&dev->bios_rom.mapping);
        if ((dev->rom_ctl & 0x01) && (dev->pci_command & 0x02) && d0 && !(dev->internal_config & IC_DISABLE_BIOS_ROM))
            mem_mapping_set_addr(&dev->bios_rom.mapping, dev->rom_ctl & 0xfffe0000, 0x20000);
    }
}

static uint8_t
tc90x_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;
    uint8_t  parm_gnt = (uint8_t) (((dev->eeprom[0x08] >> 6) & 0x0f) << 1);
    uint8_t  parm_lat = (uint8_t) (dev->eeprom[0x08] >> 10);

    if (func != 0)
        return 0xff;

    switch (addr) {
        case 0x00:
            return PCI_VENDOR_3COM & 0xff;
        case 0x01:
            return PCI_VENDOR_3COM >> 8;
        case 0x02:
            return (uint8_t) (dev->eeprom[0x03] & 0xff);
        case 0x03:
            return (uint8_t) (dev->eeprom[0x03] >> 8);
        case 0x04:
            return (uint8_t) (dev->pci_command & (dev->is_905b ? 0x57 : 0x47));
        case 0x05:
            return (uint8_t) ((dev->pci_command >> 8) & 0x01);
        case 0x06:
            return dev->is_905b ? 0x10 : 0x00; /* Capabilities list */
        case 0x07:
            return (uint8_t) (0x02 | ((dev->pci_status >> 8) & 0xf9));
        case 0x08:
            return dev->revision;
        case 0x09:
        case 0x0a:
            return 0x00;
        case 0x0b:
            return 0x02;
        case 0x0c:
            return dev->cache_line;
        case 0x0d:
            return dev->latency;
        case 0x0e:
            return 0x00;
        case 0x10:
            return (uint8_t) ((dev->io_base & (dev->is_905b ? 0x80 : 0xc0)) | 0x01);
        case 0x11:
        case 0x12:
        case 0x13:
            return (uint8_t) (dev->io_base >> ((addr & 3) * 8));
        case 0x14:
            return dev->is_905b ? (uint8_t) (dev->mem_base & 0x80) : 0x00;
        case 0x15:
        case 0x16:
        case 0x17:
            return dev->is_905b ? (uint8_t) (dev->mem_base >> ((addr & 3) * 8)) : 0x00;
        case 0x2c:
            return dev->is_905b ? (uint8_t) (dev->eeprom[0x17] & 0xff) : 0x00; /* SubsystemVendorId */
        case 0x2d:
            return dev->is_905b ? (uint8_t) (dev->eeprom[0x17] >> 8) : 0x00;
        case 0x2e:
            return dev->is_905b ? (uint8_t) (dev->eeprom[0x18] & 0xff) : 0x00; /* SubsystemId */
        case 0x2f:
            return dev->is_905b ? (uint8_t) (dev->eeprom[0x18] >> 8) : 0x00;
        case 0x30:
            return dev->has_rom ? (uint8_t) (dev->rom_ctl & 0x01) : 0x00;
        case 0x31:
            return 0x00;
        case 0x32:
        case 0x33:
            return dev->has_rom ? (uint8_t) (dev->rom_ctl >> ((addr & 3) * 8)) : 0x00;
        case 0x34:
            return dev->is_905b ? PCI_PM_CAP_PTR : 0x00; /* CapPtr */
        case 0x3c:
            return dev->int_line;
        case 0x3d:
            return PCI_INTA;
        case 0x3e:
            return parm_gnt; /* MinGnt */
        case 0x3f:
            return parm_lat & 0x3f; /* MaxLat */
        case 0xdc:
            return dev->is_905b ? 0x01 : 0x00; /* CapID */
        case 0xdd:
            return 0x00; /* NextPtr */
        case 0xde:
            return (uint8_t) (dev->pm_cap & 0xff);
        case 0xdf:
            return (uint8_t) (dev->pm_cap >> 8);
        case 0xe0:
            return (uint8_t) (dev->pm_ctrl & 0xff);
        case 0xe1:
            return (uint8_t) (dev->pm_ctrl >> 8);
        default:
            return 0x00;
    }
}

static void
tc90x_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    if (func != 0)
        return;

    switch (addr) {
        case 0x04:
            dev->pci_command = (uint16_t) ((dev->pci_command & 0xff00) | (val & (dev->is_905b ? 0x57 : 0x47)));
            tc90x_remap(dev);
            if (tc90x_bus_master(dev))
                tc90x_kick(dev);
            break;
        case 0x05:
            dev->pci_command = (uint16_t) ((dev->pci_command & 0x00ff) | ((val & 0x01) << 8));
            break;
        case 0x07:
            dev->pci_status &= (uint16_t) ~((val & 0xf9) << 8);
            break;
        case 0x0c:
            dev->cache_line = dev->is_905b ? (val & 0x7c) : 0;
            break;
        case 0x0d:
            dev->latency = val & 0xf8;
            break;
        case 0x10:
            dev->io_base = (dev->io_base & ~(dev->is_905b ? 0x80U : 0xc0U)) | (val & (dev->is_905b ? 0x80 : 0xc0));
            tc90x_remap(dev);
            break;
        case 0x11:
        case 0x12:
        case 0x13:
            dev->io_base = (dev->io_base & ~(0xffU << ((addr & 3) * 8))) | ((uint32_t) val << ((addr & 3) * 8));
            dev->io_base &= dev->is_905b ? 0xffffff80 : 0xffffffc0;
            tc90x_remap(dev);
            break;
        case 0x14:
            if (!dev->is_905b)
                break;
            dev->mem_base = (dev->mem_base & ~0x80U) | (val & 0x80);
            tc90x_remap(dev);
            break;
        case 0x15:
        case 0x16:
        case 0x17:
            if (!dev->is_905b)
                break;
            dev->mem_base = (dev->mem_base & ~(0xffU << ((addr & 3) * 8))) | ((uint32_t) val << ((addr & 3) * 8));
            dev->mem_base &= 0xffffff80;
            tc90x_remap(dev);
            break;
        case 0x30:
            if (dev->has_rom) {
                dev->rom_ctl = (dev->rom_ctl & ~0x01U) | (val & 0x01);
                tc90x_remap(dev);
            }
            break;
        case 0x32:
        case 0x33:
            if (dev->has_rom) {
                dev->rom_ctl = (dev->rom_ctl & ~(0xffU << ((addr & 3) * 8))) | ((uint32_t) val << ((addr & 3) * 8));
                dev->rom_ctl &= 0xfffe0001;
                tc90x_remap(dev);
            }
            break;
        case 0x3c:
            dev->int_line = val;
            break;
        case 0xe0:
            if (!dev->is_905b)
                break;
            dev->pm_ctrl     = (uint16_t) ((dev->pm_ctrl & 0xff00) | (val & 0x03));
            dev->power_state = val & 0x03;
            tc90x_remap(dev);
            break;
        case 0xe1:
            if (!dev->is_905b)
                break;
            dev->pm_ctrl = (uint16_t) ((dev->pm_ctrl & ~0x0100U) | ((val & 0x01) << 8));
            if (val & 0x80) 
                dev->pm_ctrl &= (uint16_t) ~0x8000;
            break;
        default:
            break;
    }
}

/* Card init */

static void *
tc90x_init(const device_t *info)
{
    tc90x_t *dev = (tc90x_t *) calloc(1, sizeof(tc90x_t));
    int      mac;

    dev->is_905b      = !(info->local & TC90X_LOCAL_905);
    dev->is_900b      = !!(info->local & TC90X_LOCAL_900B);
    dev->has_aui_coax = dev->is_900b && (device_get_config_int("board") == TC90X_BOARD_COMBO);
    if (dev->is_900b) {
        dev->device_id = dev->has_aui_coax ? PCI_DEVICE_900B_CMB : PCI_DEVICE_900B_TPO;
        dev->revision  = PCI_REVISION_900B;
    } else {
        dev->device_id = dev->is_905b ? PCI_DEVICE_905B : PCI_DEVICE_905;
        dev->revision  = dev->is_905b ? PCI_REVISION : PCI_REVISION_905;
    }

    dev->mac[0] = 0x00;
    dev->mac[1] = dev->is_900b ? (dev->has_aui_coax ? 0x10 : 0x50) : 0x50;
    dev->mac[2] = dev->is_900b ? (dev->has_aui_coax ? 0x4b : 0xda) : 0x04;
    mac         = device_get_config_mac("mac", -1);
    if (mac & 0xff000000) {
        dev->mac[3] = random_generate();
        dev->mac[4] = random_generate();
        dev->mac[5] = random_generate();
        mac         = (dev->mac[3] << 16) | (dev->mac[4] << 8) | dev->mac[5];
        device_set_config_mac("mac", mac);
    } else {
        dev->mac[3] = (mac >> 16) & 0xff;
        dev->mac[4] = (mac >> 8) & 0xff;
        dev->mac[5] = mac & 0xff;
    }

    if (device_get_config_int("bootrom") && rom_present(TC90X_ROM_PATH)) {
        dev->has_rom = 1;
        rom_init(&dev->bios_rom, TC90X_ROM_PATH, 0xd0000, TC90X_ROM_SIZE, TC90X_ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL);
        mem_mapping_disable(&dev->bios_rom.mapping);
    }

    tc90x_eeprom_build(dev);

    mem_mapping_add(&dev->mem_mapping, 0, 0,
                    tc90x_mem_readb, tc90x_mem_readw, tc90x_mem_readl,
                    tc90x_mem_writeb, tc90x_mem_writew, tc90x_mem_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->mem_mapping);

    timer_add(&dev->engine_timer, tc90x_engine, dev, 0);
    timer_add(&dev->countdown_timer, tc90x_countdown_expired, dev, 0);

    pci_add_card((info->local & TC90X_LOCAL_ONBOARD) ? PCI_ADD_NETWORK : PCI_ADD_NORMAL, tc90x_pci_read, tc90x_pci_write, dev, &dev->pci_slot);

    dev->link_up = 1;
    dev->card    = network_attach(dev, dev->mac, tc90x_rx, tc90x_set_link_state);
    if (dev->card->link_state & NET_LINK_DOWN)
        dev->link_up = 0;
    dev->card->byte_period = dev->is_900b ? NET_PERIOD_10M : NET_PERIOD_100M;

    tc90x_reset(dev);

    tc90x_log("3C90x: %s, %02x:%02x:%02x:%02x:%02x:%02x\n", info->name, dev->mac[0], dev->mac[1], dev->mac[2],
              dev->mac[3], dev->mac[4], dev->mac[5]);
    return dev;
}

static void
tc90x_close(void *priv)
{
    tc90x_t *dev = (tc90x_t *) priv;

    if (dev == NULL)
        return;
    timer_disable(&dev->engine_timer);
    timer_disable(&dev->countdown_timer);
    pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    netcard_close(dev->card);
    free(dev);
}

static const device_config_t tc90x_config[] = {
    // clang-format off
    {
        .name           = "mac",
        .description    = "MAC Address",
        .type           = CONFIG_MAC,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "bootrom",
        .description    = "Boot ROM",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t threec905b_device = {
    .name          = "3Com Fast EtherLink XL (3C905B-TX)",
    .internal_name = "3c905b",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = tc90x_init,
    .close         = tc90x_close,
    .reset         = tc90x_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tc90x_config
};

static const device_config_t tc90x_onboard_config[] = {
    // clang-format off
    {
        .name           = "mac",
        .description    = "MAC Address",
        .type           = CONFIG_MAC,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t threec905b_onboard_device = {
    .name          = "3Com Fast EtherLink XL (3C905B-TX) (On-Board)",
    .internal_name = "3c905b_onboard",
    .flags         = DEVICE_PCI,
    .local         = TC90X_LOCAL_ONBOARD,
    .init          = tc90x_init,
    .close         = tc90x_close,
    .reset         = tc90x_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tc90x_onboard_config
};

const device_t threec905_device = {
    .name          = "3Com Fast EtherLink XL (3C905-TX)",
    .internal_name = "3c905",
    .flags         = DEVICE_PCI,
    .local         = TC90X_LOCAL_905,
    .init          = tc90x_init,
    .close         = tc90x_close,
    .reset         = tc90x_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tc90x_config
};

const device_t threec905_onboard_device = {
    .name          = "3Com Fast EtherLink XL (3C905-TX) (On-Board)",
    .internal_name = "3c905_onboard",
    .flags         = DEVICE_PCI,
    .local         = TC90X_LOCAL_905 | TC90X_LOCAL_ONBOARD,
    .init          = tc90x_init,
    .close         = tc90x_close,
    .reset         = tc90x_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tc90x_onboard_config
};

static const device_config_t tc90x_900b_config[] = {
    // clang-format off
    {
        .name           = "board",
        .description    = "Model",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = TC90X_BOARD_COMBO,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "3C900B-TPO (10BASE-T)",             .value = TC90X_BOARD_TPO   },
            { .description = "3C900B-COMBO (10BASE-T, BNC, AUI)", .value = TC90X_BOARD_COMBO },
            { .description = ""                                                              }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "mac",
        .description    = "MAC Address",
        .type           = CONFIG_MAC,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "bootrom",
        .description    = "Boot ROM",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t threec900b_device = {
    .name          = "3Com EtherLink XL (3C900B)",
    .internal_name = "3c900b",
    .flags         = DEVICE_PCI,
    .local         = TC90X_LOCAL_900B,
    .init          = tc90x_init,
    .close         = tc90x_close,
    .reset         = tc90x_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tc90x_900b_config
};
