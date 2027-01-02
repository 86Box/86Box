/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          IEEE 1394 (FireWire) Open Host Controller Interface (OHCI) 1.1
 *          engine, IEEE 1394a PHY, Self-ID/AT/AR/Physical DMA, autonomous
 *          CSRs, and pluggable device bus.
 *
 *          Written from:
 *          - 1394 Open Host Controller Interface Specification, Release 1.1,
 *            January 6, 2000 ("OHCI 1.1").
 *          - IEEE Std 1394-1995 / IEEE Std 1394a-2000.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2027 Cacodemon345.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/firewire.h>
#include <86box/plat_unused.h>

#define FW_ASYNC_MAX_BYTES 4096

/* Global list of registered FireWire devices (attached to the first active OHCI). */
static fw_dev_t  *fw_devices[FW_MAX_DEVICES];
static int        fw_device_count = 0;
static fw_ohci_t *fw_primary_hc   = NULL;

typedef struct fw_at_ctx_t {
    uint32_t ctrl;
    uint32_t cmd_ptr;
} fw_at_ctx_t;

typedef struct fw_ar_ctx_t {
    uint32_t ctrl;
    uint32_t cmd_ptr;
    uint8_t  has_desc;
    uint32_t cur_desc;
    uint32_t cur_addr;
    uint16_t cur_req;
    uint16_t cur_res;
    uint32_t cur_branch;
    uint8_t  cur_z;
    uint8_t  cur_irq;
} fw_ar_ctx_t;

typedef struct fw_it_ctx_t {
    uint32_t ctrl;
    uint32_t cmd_ptr;
} fw_it_ctx_t;

typedef struct fw_ir_ctx_t {
    uint32_t ctrl;
    uint32_t cmd_ptr;
    uint32_t match;
} fw_ir_ctx_t;

struct fw_ohci_t {
    /* Hardware identity (preserved across soft reset). */
    uint32_t      version;
    uint32_t      vendor_id;
    uint32_t      guid_hi;
    uint32_t      guid_lo;
    uint8_t       guid_rom[16];
    uint8_t       guid_rom_addr;
    uint32_t      guid_rom_reg;
    uint8_t       num_ports;
    uint32_t      phy_oui;
    uint32_t      phy_product_id;

    /* PCI / host attachment state. */
    void        (*set_irq)(void *priv, int level);
    void         *irq_priv;
    int           irq_level;
    uint8_t       bus_master;
    uint8_t       global_swap;
    uint32_t      mmio_base;
    int           mmio_enabled;
    mem_mapping_t mmio_mapping;

    /* OHCI control registers. */
    uint32_t      at_retries;
    uint32_t      csr_data;
    uint32_t      csr_compare;
    uint32_t      csr_control;
    uint32_t      config_rom_hdr;
    uint32_t      bus_options;
    uint32_t      config_rom_map;
    uint32_t      config_rom_map_next;
    uint8_t       config_rom_dirty;
    uint32_t      posted_write_lo;
    uint32_t      posted_write_hi;
    uint32_t      hc_control;
    uint32_t      self_id_buf;
    uint32_t      self_id_count;
    uint8_t       self_id_gen;
    uint32_t      ir_multichan_hi;
    uint32_t      ir_multichan_lo;
    uint32_t      int_event;
    uint32_t      int_mask;
    uint32_t      iso_xmit_event;
    uint32_t      iso_xmit_mask;
    uint32_t      iso_recv_event;
    uint32_t      iso_recv_mask;
    uint32_t      init_bw_avail;
    uint32_t      init_ch_avail_hi;
    uint32_t      init_ch_avail_lo;
    uint32_t      fairness_ctrl;
    uint32_t      link_control;
    uint32_t      node_id;
    uint32_t      phy_control;
    uint32_t      cycle_timer;
    uint32_t      async_req_filt_hi;
    uint32_t      async_req_filt_lo;
    uint32_t      phys_req_filt_hi;
    uint32_t      phys_req_filt_lo;
    uint32_t      phys_upper_bound;

    /* Autonomous Bus Management CSRs (OHCI 1.1 Section 5.5.1). */
    uint32_t      csr_bus_manager_id;
    uint32_t      csr_bw_avail;
    uint32_t      csr_ch_avail_hi;
    uint32_t      csr_ch_avail_lo;

    /* IEEE 1394a PHY register bank. */
    uint8_t       phy_regs[16];
    uint8_t       local_phy_id;

    /* DMA contexts. */
    fw_at_ctx_t   at_req;
    fw_at_ctx_t   at_resp;
    fw_ar_ctx_t   ar_req;
    fw_ar_ctx_t   ar_resp;
    fw_it_ctx_t   it[FW_ISO_CTX_COUNT];
    fw_ir_ctx_t   ir[FW_ISO_CTX_COUNT];

    /* Timers. */
    pc_timer_t    bus_reset_timer;
    pc_timer_t    cycle_timer_cb;
    uint64_t      cycle_timer_tsc;
    uint8_t       bus_reset_pending;
    uint8_t       cycle_timer_ticks;
};

static inline uint32_t
fw_bswap32(uint32_t v)
{
    return ((v & 0x000000FFu) << 24) |
           ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8) |
           ((v & 0xFF000000u) >> 24);
}

static inline uint32_t
fw_get_be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) |
           ((uint32_t) p[1] << 16) |
           ((uint32_t) p[2] << 8) |
           ((uint32_t) p[3]);
}

static inline void
fw_put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
}

uint16_t
fw_crc16(const uint32_t *quads, int count)
{
    uint32_t crc = 0;

    for (int i = 0; i < count; i++) {
        uint32_t data = quads[i];
        for (int shift = 28; shift >= 0; shift -= 4) {
            uint32_t sum = ((crc >> 12) ^ (data >> shift)) & 0xFu;
            crc          = (crc << 4) ^ (sum << 12) ^ (sum << 5) ^ sum;
            crc         &= 0xFFFFu;
        }
    }

    return (uint16_t) crc;
}

static void
fw_dma_read_u32(fw_ohci_t *hc, uint32_t addr, uint32_t *dst, int count)
{
    dma_bm_read(addr, (uint8_t *) dst, (uint32_t) count * 4u, 4);
    if (hc->global_swap) {
        for (int i = 0; i < count; i++)
            dst[i] = fw_bswap32(dst[i]);
    }
}

static void
fw_dma_write_u32(fw_ohci_t *hc, uint32_t addr, const uint32_t *src, int count)
{
    uint32_t tmp[16];

    if (!hc->global_swap) {
        dma_bm_write(addr, (const uint8_t *) src, (uint32_t) count * 4u, 4);
        return;
    }

    for (int off = 0; off < count; off += 16) {
        int n = count - off;
        if (n > 16)
            n = 16;
        for (int i = 0; i < n; i++)
            tmp[i] = fw_bswap32(src[off + i]);
        dma_bm_write(addr + (uint32_t) off * 4u, (const uint8_t *) tmp, (uint32_t) n * 4u, 4);
    }
}

/* Convert a 32-bit data quadlet between host-memory byte order and 1394 wire
   big-endian integer value, honoring HCControl.noByteSwapData (OHCI 1.1 s5.7.1).
   When noByteSwapData == 0 on little-endian x86, byte streams in memory match
   1394 wire bytes directly, so a wire quadlet W sits in memory as bswap32(W). */
static uint32_t
fw_data_quad_to_wire(const fw_ohci_t *hc, uint32_t host_q)
{
    return (hc->hc_control & FW_HC_NO_BYTE_SWAP_DATA) ? host_q : fw_bswap32(host_q);
}

static uint32_t
fw_wire_quad_to_data(const fw_ohci_t *hc, uint32_t wire_q)
{
    return (hc->hc_control & FW_HC_NO_BYTE_SWAP_DATA) ? wire_q : fw_bswap32(wire_q);
}

/* Convert block payload bytes between host memory and 1394 wire byte order. */
static void
fw_swap_block_if_needed(const fw_ohci_t *hc, uint8_t *buf, uint32_t len)
{
    if (!(hc->hc_control & FW_HC_NO_BYTE_SWAP_DATA))
        return;

    uint32_t n = len & ~3u;
    for (uint32_t i = 0; i < n; i += 4) {
        uint8_t t0 = buf[i];
        uint8_t t1 = buf[i + 1];
        buf[i]     = buf[i + 3];
        buf[i + 1] = buf[i + 2];
        buf[i + 2] = t1;
        buf[i + 3] = t0;
    }
}

static uint32_t
fw_int_event_effective(const fw_ohci_t *hc)
{
    uint32_t ev = hc->int_event & ~(FW_INT_ISOCH_TX | FW_INT_ISOCH_RX);

    if (hc->iso_xmit_event & hc->iso_xmit_mask)
        ev |= FW_INT_ISOCH_TX;
    if (hc->iso_recv_event & hc->iso_recv_mask)
        ev |= FW_INT_ISOCH_RX;

    return ev;
}

static void
fw_update_irq(fw_ohci_t *hc)
{
    int level = 0;

    if ((hc->int_mask & FW_INT_MASTER_ENABLE) &&
        (fw_int_event_effective(hc) & hc->int_mask & 0x7FFFFFFFu))
        level = 1;

    if (level != hc->irq_level) {
        hc->irq_level = level;
        if (hc->set_irq != NULL)
            hc->set_irq(hc->irq_priv, level);
    }
}

static void
fw_raise_int(fw_ohci_t *hc, uint32_t bits)
{
    hc->int_event |= bits;
    fw_update_irq(hc);
}

static void fw_sync_cycle_timer(fw_ohci_t *hc);

static uint16_t
fw_timestamp16(fw_ohci_t *hc)
{
    fw_sync_cycle_timer(hc);
    return (uint16_t) ((hc->cycle_timer >> 12) & 0xFFFFu);
}

static void
fw_reset_bm_csrs(fw_ohci_t *hc)
{
    hc->csr_bus_manager_id = 0x3Fu;
    hc->csr_bw_avail       = hc->init_bw_avail & 0x1FFFu;
    hc->csr_ch_avail_hi    = hc->init_ch_avail_hi;
    hc->csr_ch_avail_lo    = hc->init_ch_avail_lo;
}

static void
fw_init_phy_regs(fw_ohci_t *hc)
{
    memset(hc->phy_regs, 0, sizeof(hc->phy_regs));
    hc->phy_regs[0] = (uint8_t) ((hc->local_phy_id << 2) | 0x03u); /* root + CPS */
    hc->phy_regs[1] = 0x3Fu;                                        /* gap count 63 */
    hc->phy_regs[2] = (uint8_t) (0xE0u | (hc->num_ports & 0x0Fu));  /* extended 1394a PHY, num ports */
    hc->phy_regs[3] = 0x40u;                                        /* max speed S400 */
    hc->phy_regs[4] = 0x80u;                                        /* link_active */
    hc->phy_regs[5] = 0x03u;                                        /* en_accel | en_multi */
}

static int
fw_hc_device_count(const fw_ohci_t *hc)
{
    int count = 0;

    for (int i = 0; i < fw_device_count; i++) {
        if (fw_devices[i] != NULL && fw_devices[i]->hc == hc)
            count++;
    }

    return count;
}

static uint8_t
fw_phy_read_reg(const fw_ohci_t *hc, uint8_t reg)
{
    uint8_t page = (hc->phy_regs[7] >> 5) & 0x07u;
    uint8_t port = hc->phy_regs[7] & 0x0Fu;

    if (reg >= 8 && page == 0) {
        /* Page 0: port status (IEEE 1394a Table 4-10). */
        int connected = (port < hc->num_ports) && (port < fw_hc_device_count(hc));
        switch (reg) {
            case 8:
                /* b1:0 = AStat, b3:2 = BStat, b4 = child, b5 = connected, b6 = bias, b7 = dis */
                return connected ? 0xAEu : 0xA0u;
            case 9:
                /* b5:4 = max_speed (S400=2), b6 = fault/ch */
                return connected ? 0x40u : 0x00u;
            default:
                return 0x00u;
        }
    }

    if (reg >= 8 && page == 1) {
        /* Page 1: vendor identification (IEEE 1394a Table 4-11). */
        switch (reg) {
            case 8:
                return 0x01u; /* compliance = 1394a */
            case 10:
                return (uint8_t) (hc->phy_oui >> 16);
            case 11:
                return (uint8_t) (hc->phy_oui >> 8);
            case 12:
                return (uint8_t) hc->phy_oui;
            case 13:
                return (uint8_t) (hc->phy_product_id >> 16);
            case 14:
                return (uint8_t) (hc->phy_product_id >> 8);
            case 15:
                return (uint8_t) hc->phy_product_id;
            default:
                return 0x00u;
        }
    }

    return hc->phy_regs[reg & 0x0Fu];
}

static uint32_t
fw_build_self_id_quad(uint32_t phy_id, int is_root, int num_ports,
                      int connected_ports, uint8_t gap_cnt, uint32_t parent_port_mask, uint32_t child_port_mask)
{
    uint32_t q = 0x80000000u;

    q |= (phy_id & 0x3Fu) << 24;
    q |= (1u << 22);                  /* L = link active */
    q |= ((uint32_t) (gap_cnt & 0x3Fu) << 16);
    q |= (2u << 14);                  /* sp = S400 */
    if (is_root)
        q |= (1u << 11);              /* c = contender */
    q |= (is_root ? 4u : 0u) << 8;    /* pwr = +4 */

    for (int p = 0; p < 3; p++) {
        uint32_t status = 0; /* not present */
        if (p < num_ports) {
            if (parent_port_mask & (1u << p))
                status = 2u; /* parent */
            else if (child_port_mask & (1u << p))
                status = 3u; /* child */
            else if (p < connected_ports)
                status = 3u;
            else
                status = 1u; /* unconnected */
        }
        q |= (status << (6 - p * 2));
    }

    return q;
}

static void
fw_ar_reset_state(fw_ar_ctx_t *ctx)
{
    ctx->has_desc   = 0;
    ctx->cur_desc   = 0;
    ctx->cur_addr   = 0;
    ctx->cur_req    = 0;
    ctx->cur_res    = 0;
    ctx->cur_branch = 0;
    ctx->cur_z      = 0;
    ctx->cur_irq    = 0;
}

static int
fw_ar_load_desc(fw_ohci_t *hc, fw_ar_ctx_t *ctx, uint32_t addr)
{
    uint32_t d[4];

    if (addr == 0)
        return 0;

    fw_dma_read_u32(hc, addr, d, 4);

    uint8_t cmd = (uint8_t) ((d[0] >> 28) & 0xFu);
    if (cmd != 2u) {
        /* Invalid AR descriptor. */
        ctx->ctrl |= FW_CTX_DEAD;
        ctx->ctrl &= ~(FW_CTX_ACTIVE | FW_CTX_EVENT_MASK);
        ctx->ctrl |= FW_EVT_UNKNOWN;
        fw_raise_int(hc, FW_INT_UNRECOVERABLE_ERR);
        return 0;
    }

    ctx->cur_desc   = addr;
    ctx->cur_addr   = d[1];
    ctx->cur_branch = d[2] & ~0xFu;
    ctx->cur_z      = (uint8_t) (d[2] & 0xFu);
    ctx->cur_req    = (uint16_t) (d[0] & 0xFFFFu);
    ctx->cur_res    = (uint16_t) (d[3] & 0xFFFFu);
    ctx->cur_irq    = (uint8_t) ((d[0] >> 20) & 0x3u);
    ctx->cmd_ptr    = (addr & ~0xFu) | 1u;
    ctx->has_desc   = 1;
    return 1;
}

static int
fw_ar_fetch_next(fw_ohci_t *hc, fw_ar_ctx_t *ctx)
{
    if (!ctx->has_desc) {
        uint32_t addr = ctx->cmd_ptr & ~0xFu;
        uint8_t  z    = (uint8_t) (ctx->cmd_ptr & 0xFu);
        if (z == 0 || addr == 0)
            return 0;
        return fw_ar_load_desc(hc, ctx, addr);
    }

    /* Re-read branchAddress + Z from current descriptor so software can append. */
    uint32_t branch_word = 0;
    fw_dma_read_u32(hc, ctx->cur_desc + 8, &branch_word, 1);
    ctx->cur_branch = branch_word & ~0xFu;
    ctx->cur_z      = (uint8_t) (branch_word & 0xFu);

    if (ctx->cur_z == 0 || ctx->cur_branch == 0)
        return 0;

    return fw_ar_load_desc(hc, ctx, ctx->cur_branch);
}

static void
fw_ar_write_desc_status(fw_ohci_t *hc, fw_ar_ctx_t *ctx, uint16_t xfer_status)
{
    uint32_t val = ((uint32_t) xfer_status << 16) | ctx->cur_res;
    fw_dma_write_u32(hc, ctx->cur_desc + 12, &val, 1);
}

/* Deliver a pre-formatted AR DMA packet (header + payload + trailer) into
   either AR Request (is_resp=0) or AR Response (is_resp=1) in bufferFill mode. */
static int
fw_ar_deliver(fw_ohci_t *hc, int is_resp, const uint8_t *pkt_bytes, uint32_t pkt_len,
              uint8_t event_code, uint8_t speed)
{
    fw_ar_ctx_t *ctx    = is_resp ? &hc->ar_resp : &hc->ar_req;
    uint32_t     buf_int = is_resp ? FW_INT_ARRS : FW_INT_ARRQ;
    uint32_t     pkt_int = is_resp ? FW_INT_RS_PKT : FW_INT_RQ_PKT;

    if (!hc->bus_master || !(ctx->ctrl & FW_CTX_RUN) || (ctx->ctrl & FW_CTX_DEAD))
        return 0;

    /* Ensure we have a descriptor with space, or fetch one. */
    if (!ctx->has_desc || ctx->cur_res == 0) {
        if (!fw_ar_fetch_next(hc, ctx))
            return 0;
    }

    /* Total bytes = pkt_len + 4-byte trailer. */
    uint32_t total = pkt_len + 4u;

    /* Check total space across available descriptors first so we can back out cleanly. */
    uint32_t avail = ctx->cur_res;
    if (avail < total) {
        uint32_t scan_desc = ctx->cur_desc;
        while (avail < total) {
            uint32_t bw = 0;
            fw_dma_read_u32(hc, scan_desc + 8, &bw, 1);
            uint8_t  bz = (uint8_t) (bw & 0xFu);
            uint32_t ba = bw & ~0xFu;
            if (bz == 0 || ba == 0)
                return 0; /* Out of buffers — back out cleanly without touching resCount. */
            uint32_t d[4];
            fw_dma_read_u32(hc, ba, d, 4);
            avail    += (uint16_t) (d[3] & 0xFFFFu);
            scan_desc = ba;
        }
    }

    ctx->ctrl |= FW_CTX_ACTIVE;
    ctx->ctrl &= ~((FW_CTX_SPD_MASK << FW_CTX_SPD_SHIFT) | FW_CTX_EVENT_MASK);
    ctx->ctrl |= ((uint32_t) (speed & FW_CTX_SPD_MASK) << FW_CTX_SPD_SHIFT) |
                 (event_code & FW_CTX_EVENT_MASK);

    uint16_t xfer_status = (uint16_t) (ctx->ctrl & 0xFFFFu);
    uint16_t ts          = fw_timestamp16(hc);
    uint32_t trailer     = ((uint32_t) xfer_status << 16) | ts;

    uint8_t trailer_bytes[4];
    memcpy(trailer_bytes, &trailer, 4);
    if (hc->global_swap) {
        uint32_t sw = fw_bswap32(trailer);
        memcpy(trailer_bytes, &sw, 4);
    }

    uint32_t pos       = 0;
    uint32_t int_flags = pkt_int;

    while (pos < total) {
        if (ctx->cur_res == 0) {
            if (!fw_ar_fetch_next(hc, ctx))
                return 0;
        }

        uint32_t offset = (uint32_t) ctx->cur_req - ctx->cur_res;
        uint32_t chunk  = total - pos;
        if (chunk > ctx->cur_res)
            chunk = ctx->cur_res;

        /* Write payload portion and/or trailer portion. */
        uint32_t written = 0;
        if (pos < pkt_len) {
            uint32_t pchunk = pkt_len - pos;
            if (pchunk > chunk)
                pchunk = chunk;
            dma_bm_write(ctx->cur_addr + offset, pkt_bytes + pos, pchunk, 1);
            written += pchunk;
        }
        if (written < chunk) {
            uint32_t tpos   = (pos + written) - pkt_len;
            uint32_t tchunk = chunk - written;
            dma_bm_write(ctx->cur_addr + offset + written, trailer_bytes + tpos, tchunk, 1);
        }

        ctx->cur_res -= (uint16_t) chunk;
        pos          += chunk;
        fw_ar_write_desc_status(hc, ctx, xfer_status);

        if (ctx->cur_res == 0 && ctx->cur_irq == 3u)
            int_flags |= buf_int;
    }

    /* Advance to the next queued descriptor before signaling the IRQ: if the
       current descriptor filled completely, an ISR that immediately recycles
       it (clearing branchAddress) must not strand cur_desc on the recycled tail. */
    if (ctx->cur_res == 0) {
        if (!fw_ar_fetch_next(hc, ctx))
            ctx->ctrl &= ~FW_CTX_ACTIVE;
    }

    fw_raise_int(hc, int_flags);
    return 1;
}

static void
fw_ar_append_quad(uint8_t *dst, uint32_t *len, uint32_t q, int global_swap)
{
    uint32_t v = global_swap ? fw_bswap32(q) : q;
    memcpy(dst + *len, &v, 4);
    *len += 4;
}

/* Deliver a synthesized 16-byte Bus Reset packet into AR Request (OHCI 1.1 Figure 8-6). */
static void
fw_ar_deliver_bus_reset(fw_ohci_t *hc)
{
    uint8_t  pkt[12];
    uint32_t len = 0;

    fw_ar_append_quad(pkt, &len, (uint32_t) (FW_TCODE_PHY << 4), hc->global_swap);
    fw_ar_append_quad(pkt, &len, 0u, hc->global_swap);
    fw_ar_append_quad(pkt, &len, ((uint32_t) hc->self_id_gen << 16), hc->global_swap);

    fw_ar_deliver(hc, 0, pkt, len, FW_EVT_BUS_RESET, 0);
}

static void
fw_ar_deliver_resp_nodata(fw_ohci_t *hc, uint16_t dest_id, uint16_t src_id,
                          uint8_t tlabel, uint8_t tcode, uint8_t rcode, uint8_t speed)
{
    uint8_t  pkt[12];
    uint32_t len = 0;

    fw_ar_append_quad(pkt, &len,
                      ((uint32_t) dest_id << 16) | ((uint32_t) (tlabel & 0x3Fu) << 10) |
                      (1u << 8) | ((uint32_t) (tcode & 0xFu) << 4),
                      hc->global_swap);
    fw_ar_append_quad(pkt, &len,
                      ((uint32_t) src_id << 16) | ((uint32_t) (rcode & 0xFu) << 12),
                      hc->global_swap);
    fw_ar_append_quad(pkt, &len, 0u, hc->global_swap);

    fw_ar_deliver(hc, 1, pkt, len, FW_ACK_COMPLETE, speed);
}

static void
fw_ar_deliver_resp_quad(fw_ohci_t *hc, uint16_t dest_id, uint16_t src_id,
                        uint8_t tlabel, uint8_t rcode, uint32_t data_wire, uint8_t speed)
{
    uint8_t  pkt[16];
    uint32_t len = 0;

    fw_ar_append_quad(pkt, &len,
                      ((uint32_t) dest_id << 16) | ((uint32_t) (tlabel & 0x3Fu) << 10) |
                      (1u << 8) | ((uint32_t) FW_TCODE_READQRESP << 4),
                      hc->global_swap);
    fw_ar_append_quad(pkt, &len,
                      ((uint32_t) src_id << 16) | ((uint32_t) (rcode & 0xFu) << 12),
                      hc->global_swap);
    fw_ar_append_quad(pkt, &len, 0u, hc->global_swap);
    fw_ar_append_quad(pkt, &len, fw_wire_quad_to_data(hc, data_wire), hc->global_swap);

    fw_ar_deliver(hc, 1, pkt, len, FW_ACK_COMPLETE, speed);
}

static void
fw_ar_deliver_resp_block(fw_ohci_t *hc, uint16_t dest_id, uint16_t src_id,
                         uint8_t tlabel, uint8_t tcode, uint8_t rcode, uint16_t ext_tcode,
                         const uint8_t *data, uint16_t data_len, uint8_t speed)
{
    uint8_t  pkt[FW_ASYNC_MAX_BYTES + 20];
    uint32_t len    = 0;
    uint16_t padded = (uint16_t) ((data_len + 3u) & ~3u);

    if (padded > FW_ASYNC_MAX_BYTES)
        padded = FW_ASYNC_MAX_BYTES;

    fw_ar_append_quad(pkt, &len,
                      ((uint32_t) dest_id << 16) | ((uint32_t) (tlabel & 0x3Fu) << 10) |
                      (1u << 8) | ((uint32_t) (tcode & 0xFu) << 4),
                      hc->global_swap);
    fw_ar_append_quad(pkt, &len,
                      ((uint32_t) src_id << 16) | ((uint32_t) (rcode & 0xFu) << 12),
                      hc->global_swap);
    fw_ar_append_quad(pkt, &len, 0u, hc->global_swap);
    fw_ar_append_quad(pkt, &len, ((uint32_t) data_len << 16) | ext_tcode, hc->global_swap);

    if (data_len > 0 && data != NULL) {
        memcpy(pkt + len, data, data_len);
        if (padded > data_len)
            memset(pkt + len + data_len, 0, padded - data_len);
        fw_swap_block_if_needed(hc, pkt + len, padded);
        len += padded;
    }

    fw_ar_deliver(hc, 1, pkt, len, FW_ACK_COMPLETE, speed);
}

static uint16_t
fw_local_node_id(const fw_ohci_t *hc)
{
    return (uint16_t) (hc->node_id & 0xFFFFu);
}

static int
fw_is_local_node(const fw_ohci_t *hc, uint16_t dest_id)
{
    uint16_t bus  = dest_id >> 6;
    uint16_t node = dest_id & 0x3Fu;
    uint16_t lbus = (uint16_t) ((hc->node_id >> FW_NODE_ID_BUS_SHIFT) & FW_NODE_ID_BUS_MASK);

    return (node == hc->local_phy_id) && (bus == 0x3FFu || bus == lbus);
}

static int
fw_src_filter_match(uint32_t filt_hi, uint32_t filt_lo, uint32_t all_bit,
                    const fw_ohci_t *hc, uint16_t src_id)
{
    if (filt_hi & all_bit)
        return 1;

    uint16_t bus  = src_id >> 6;
    uint16_t node = src_id & 0x3Fu;
    uint16_t lbus = (uint16_t) ((hc->node_id >> FW_NODE_ID_BUS_SHIFT) & FW_NODE_ID_BUS_MASK);

    if (bus != 0x3FFu && bus != lbus)
        return 0;

    if (node < 32)
        return (filt_lo & (1u << node)) != 0;
    else if (node < 63)
        return (filt_hi & (1u << (node - 32))) != 0;

    return 0;
}

static uint64_t
fw_phys_upper_bound_bytes(const fw_ohci_t *hc)
{
    if (hc->phys_upper_bound == 0)
        return 0x100000000ULL; /* 4 GB default (OHCI 1.1 Table 5-23) */
    return (uint64_t) hc->phys_upper_bound << 16;
}

static int
fw_read_autonomous_csr(const fw_ohci_t *hc, uint64_t offset, uint32_t *val)
{
    switch (offset) {
        case FW_CSR_BUS_MANAGER_ID:
            *val = hc->csr_bus_manager_id;
            return FW_RCODE_COMPLETE;
        case FW_CSR_BANDWIDTH_AVAILABLE:
            *val = hc->csr_bw_avail;
            return FW_RCODE_COMPLETE;
        case FW_CSR_CHANNELS_AVAIL_HI:
            *val = hc->csr_ch_avail_hi;
            return FW_RCODE_COMPLETE;
        case FW_CSR_CHANNELS_AVAIL_LO:
            *val = hc->csr_ch_avail_lo;
            return FW_RCODE_COMPLETE;
        default:
            return -1;
    }
}

static int
fw_lock_autonomous_csr(fw_ohci_t *hc, uint64_t offset, uint32_t compare_val,
                       uint32_t new_val, uint32_t *old_val)
{
    uint32_t *reg = NULL;

    switch (offset) {
        case FW_CSR_BUS_MANAGER_ID:
            reg = &hc->csr_bus_manager_id;
            break;
        case FW_CSR_BANDWIDTH_AVAILABLE:
            reg = &hc->csr_bw_avail;
            break;
        case FW_CSR_CHANNELS_AVAIL_HI:
            reg = &hc->csr_ch_avail_hi;
            break;
        case FW_CSR_CHANNELS_AVAIL_LO:
            reg = &hc->csr_ch_avail_lo;
            break;
        default:
            return -1;
    }

    *old_val = *reg;
    if (*reg == compare_val)
        *reg = new_val;

    return FW_RCODE_COMPLETE;
}

static int
fw_read_config_rom_quad(fw_ohci_t *hc, uint64_t offset, uint32_t *val)
{
    uint32_t off = (uint32_t) (offset - FW_CSR_CONFIG_ROM_BASE);

    switch (off) {
        case 0x00:
            *val = hc->config_rom_hdr;
            return FW_RCODE_COMPLETE;
        case 0x04:
            *val = 0x31333934u; /* "1394" */
            return FW_RCODE_COMPLETE;
        case 0x08:
            *val = hc->bus_options;
            return FW_RCODE_COMPLETE;
        case 0x0C:
            *val = hc->guid_hi;
            return FW_RCODE_COMPLETE;
        case 0x10:
            *val = hc->guid_lo;
            return FW_RCODE_COMPLETE;
        default:
            if (off < 0x400 && hc->config_rom_map != 0 && hc->bus_master) {
                uint32_t raw = 0;
                fw_dma_read_u32(hc, hc->config_rom_map + off, &raw, 1);
                *val = fw_data_quad_to_wire(hc, raw);
                return FW_RCODE_COMPLETE;
            }
            *val = 0;
            return FW_RCODE_ADDRESS_ERROR;
    }
}

static fw_dev_t *
fw_find_device_by_node(const fw_ohci_t *hc, uint16_t dest_id)
{
    uint16_t bus  = dest_id >> 6;
    uint16_t node = dest_id & 0x3Fu;
    uint16_t lbus = (uint16_t) ((hc->node_id >> FW_NODE_ID_BUS_SHIFT) & FW_NODE_ID_BUS_MASK);

    if (bus != 0x3FFu && bus != lbus)
        return NULL;

    for (int i = 0; i < fw_device_count; i++) {
        if (fw_devices[i] != NULL && fw_devices[i]->hc == hc && fw_devices[i]->phy_id == node)
            return fw_devices[i];
    }

    return NULL;
}

static void
fw_reload_config_rom_shadow(fw_ohci_t *hc)
{
    if (!(hc->hc_control & FW_HC_BIB_IMAGE_VALID) || !hc->config_rom_dirty)
        return;

    hc->config_rom_map   = hc->config_rom_map_next;
    hc->config_rom_dirty = 0;

    if (hc->config_rom_map != 0 && hc->bus_master) {
        uint32_t hdr = 0;
        uint32_t opt = 0;
        fw_dma_read_u32(hc, hc->config_rom_map + 0x00, &hdr, 1);
        fw_dma_read_u32(hc, hc->config_rom_map + 0x08, &opt, 1);
        hc->config_rom_hdr = fw_data_quad_to_wire(hc, hdr);
        hc->bus_options    = fw_data_quad_to_wire(hc, opt);
    }
}

/* Execute a completed bus reset and Self-ID phase (OHCI 1.1 Chapter 11 & Annex C). */
void
fw_ohci_process_bus_reset(fw_ohci_t *hc)
{
    hc->bus_reset_pending = 0;
    timer_disable(&hc->bus_reset_timer);

    hc->self_id_gen = (uint8_t) ((hc->self_id_gen + 1u) & 0xFFu);

    /* Clear selfIDComplete, assert busReset (OHCI 1.1 s6.1.1). */
    hc->int_event &= ~FW_INT_SELF_ID_COMPLETE;
    hc->int_event |= FW_INT_BUS_RESET;

    /* Reset NodeID.iDValid and busNumber (OHCI 1.1 s5.11). */
    hc->node_id = (0x3FFu << FW_NODE_ID_BUS_SHIFT);

    /* Clear per-node filter bits, preserving the All/AllBuses bits (s5.14). */
    hc->async_req_filt_hi &= (1u << 31);
    hc->async_req_filt_lo  = 0;
    hc->phys_req_filt_hi  &= (1u << 31);
    hc->phys_req_filt_lo   = 0;

    /* Reset bus management CSRs (s5.5.1, s5.8). */
    fw_reset_bm_csrs(hc);

    /* Quiesce AT contexts (s7.2.3.1). */
    hc->at_req.ctrl  &= ~FW_CTX_ACTIVE;
    hc->at_resp.ctrl &= ~FW_CTX_ACTIVE;

    /* Atomically update ConfigROMmap shadow if dirty (s5.5.6). */
    fw_reload_config_rom_shadow(hc);

    /* Assign PHY IDs 0..N-1 to devices attached to this controller, N to local host (root). */
    fw_dev_t *hc_devs[62];
    int       n_devs = 0;
    for (int i = 0; i < fw_device_count && n_devs < 62; i++) {
        if (fw_devices[i] != NULL && fw_devices[i]->hc == hc) {
            fw_devices[i]->phy_id = (uint8_t) n_devs;
            hc_devs[n_devs++]     = fw_devices[i];
        }
    }
    hc->local_phy_id = (uint8_t) n_devs;

    hc->phy_regs[0] = (uint8_t) ((hc->local_phy_id << 2) | 0x03u);
    hc->node_id     = FW_NODE_ID_VALID | FW_NODE_ID_ROOT | FW_NODE_ID_CPS |
                      (0x3FFu << FW_NODE_ID_BUS_SHIFT) | hc->local_phy_id;

    /* Write Self-ID buffer if rcvSelfID is enabled (OHCI 1.1 Chapter 11). */
    uint32_t self_id_quads = 1u + 2u * (uint32_t) (n_devs + 1);
    if ((hc->link_control & FW_LINK_RCV_SELF_ID) && hc->self_id_buf != 0 && hc->bus_master) {
        uint32_t buf_ptr = hc->self_id_buf & ~0x7FFu;
        uint32_t idx     = 1;

        uint8_t gap_cnt = hc->phy_regs[1] & 0x3Fu;
        for (int i = 0; i < n_devs; i++) {
            uint32_t q    = fw_build_self_id_quad((uint32_t) i, 0, 1, 1, gap_cnt, 1u, 0u);
            uint32_t pair[2] = { q, ~q };
            fw_dma_write_u32(hc, buf_ptr + idx * 4u, pair, 2);
            idx += 2;
        }

        uint32_t child_mask = (n_devs > 0) ? ((1u << (n_devs > hc->num_ports ? hc->num_ports : n_devs)) - 1u) : 0u;
        uint32_t hq         = fw_build_self_id_quad(hc->local_phy_id, 1, hc->num_ports, n_devs, gap_cnt, 0u, child_mask);
        uint32_t hpair[2]   = { hq, ~hq };
        fw_dma_write_u32(hc, buf_ptr + idx * 4u, hpair, 2);

        /* Write header quadlet 0 (generation + timestamp) LAST (OHCI 1.1 s11.2). */
        uint32_t hdr = ((uint32_t) hc->self_id_gen << 16) | fw_timestamp16(hc);
        fw_dma_write_u32(hc, buf_ptr, &hdr, 1);

        hc->self_id_count = ((uint32_t) hc->self_id_gen << FW_SELF_ID_GEN_SHIFT) |
                            ((self_id_quads & FW_SELF_ID_SIZE_MASK) << FW_SELF_ID_SIZE_SHIFT);
    } else {
        hc->self_id_count = ((uint32_t) hc->self_id_gen << FW_SELF_ID_GEN_SHIFT);
    }

    /* Synthesize Bus Reset packet in AR Request context (OHCI 1.1 Figure 8-6). */
    fw_ar_deliver_bus_reset(hc);

    /* Signal Self-ID completion (OHCI 1.1 s11.5). */
    hc->int_event |= FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2;

    /* Notify devices attached to this controller of the new bus generation and node IDs. */
    uint16_t host_nid = fw_local_node_id(hc);
    for (int i = 0; i < n_devs; i++) {
        fw_dev_t *d = hc_devs[i];
        if (d->ops != NULL && d->ops->bus_reset != NULL)
            d->ops->bus_reset(d, hc->self_id_gen, host_nid, (uint16_t) (0xFFC0u | d->phy_id));
    }

    fw_update_irq(hc);
}

static void
fw_bus_reset_timer_cb(void *priv)
{
    fw_ohci_process_bus_reset((fw_ohci_t *) priv);
}

void
fw_ohci_trigger_bus_reset(fw_ohci_t *hc)
{
    if (hc == NULL)
        return;

    hc->bus_reset_pending = 1;
    hc->int_event &= ~FW_INT_SELF_ID_COMPLETE;
    hc->int_event |= FW_INT_BUS_RESET;
    timer_on_auto(&hc->bus_reset_timer, 50.0);
    fw_update_irq(hc);
}

/* Dispatch a single asynchronous request packet from AT Request DMA. */
static uint8_t
fw_handle_at_request_pkt(fw_ohci_t *hc, const uint32_t *hdr, const uint8_t *payload, uint16_t payload_len)
{
    uint8_t  tcode   = (uint8_t) ((hdr[0] >> 4) & 0xFu);
    uint8_t  tlabel  = (uint8_t) ((hdr[0] >> 10) & 0x3Fu);
    uint8_t  speed   = (uint8_t) ((hdr[0] >> 16) & 0x7u);
    uint16_t dest_id = (uint16_t) (hdr[1] >> 16);
    uint64_t offset  = (((uint64_t) (hdr[1] & 0xFFFFu)) << 32) | hdr[2];
    uint16_t src_id  = fw_local_node_id(hc);

    if (tcode == FW_TCODE_PHY) {
        /* PHY configuration packet: optionally echo to AR Request if rcvPhyPkt. */
        uint32_t p0 = hdr[1];
        if ((p0 & 0xC0000000u) == 0u && (p0 & (1u << 22))) {
            /* Update gap count. */
            hc->phy_regs[1] = (uint8_t) ((hc->phy_regs[1] & 0xC0u) | ((p0 >> 16) & 0x3Fu));
        }
        if (hc->link_control & FW_LINK_RCV_PHY_PKT) {
            uint8_t  pkt[12];
            uint32_t len = 0;
            fw_ar_append_quad(pkt, &len, (uint32_t) (FW_TCODE_PHY << 4), hc->global_swap);
            fw_ar_append_quad(pkt, &len, hdr[1], hc->global_swap);
            fw_ar_append_quad(pkt, &len, hdr[2], hc->global_swap);
            fw_ar_deliver(hc, 0, pkt, len, FW_ACK_COMPLETE, 0);
        }
        return FW_ACK_COMPLETE;
    }

    /* Local loopback request targeting this host controller. */
    if (fw_is_local_node(hc, dest_id)) {
        if (tcode == FW_TCODE_READQ) {
            uint32_t val   = 0;
            int      rcode = fw_read_autonomous_csr(hc, offset, &val);
            if (rcode < 0 && offset >= FW_CSR_CONFIG_ROM_BASE && offset < FW_CSR_CONFIG_ROM_END)
                rcode = fw_read_config_rom_quad(hc, offset, &val);
            if (rcode < 0)
                rcode = FW_RCODE_ADDRESS_ERROR;
            fw_ar_deliver_resp_quad(hc, src_id, dest_id, tlabel, (uint8_t) rcode, val, speed);
            return FW_ACK_PENDING;
        }
        if (tcode == FW_TCODE_READB) {
            uint16_t dlen = (uint16_t) (hdr[3] >> 16);
            uint8_t  buf[FW_ASYNC_MAX_BYTES];
            if (dlen > FW_ASYNC_MAX_BYTES)
                dlen = FW_ASYNC_MAX_BYTES;
            int rcode = fw_host_read(hc, src_id, offset, buf, dlen);
            fw_ar_deliver_resp_block(hc, src_id, dest_id, tlabel, FW_TCODE_READBRESP,
                                     (uint8_t) rcode, 0, buf, (rcode == FW_RCODE_COMPLETE) ? dlen : 0, speed);
            return FW_ACK_PENDING;
        }
        if (tcode == FW_TCODE_WRITEQ) {
            uint32_t wire = fw_data_quad_to_wire(hc, hdr[3]);
            uint8_t  b[4];
            fw_put_be32(b, wire);
            int rcode = fw_host_write(hc, src_id, offset, b, 4);
            fw_ar_deliver_resp_nodata(hc, src_id, dest_id, tlabel, FW_TCODE_WRITERESP, (uint8_t) rcode, speed);
            return FW_ACK_PENDING;
        }
        if (tcode == FW_TCODE_WRITEB) {
            uint16_t dlen = (uint16_t) (hdr[3] >> 16);
            if (dlen > payload_len)
                dlen = payload_len;
            int rcode = fw_host_write(hc, src_id, offset, payload, dlen);
            fw_ar_deliver_resp_nodata(hc, src_id, dest_id, tlabel, FW_TCODE_WRITERESP, (uint8_t) rcode, speed);
            return FW_ACK_PENDING;
        }
        if (tcode == FW_TCODE_LOCK) {
            uint16_t ext = (uint16_t) (hdr[3] & 0xFFFFu);
            if (ext == FW_EXT_TCODE_COMPARE_SWAP && payload_len >= 8) {
                uint32_t cmp = fw_get_be32(payload);
                uint32_t val = fw_get_be32(payload + 4);
                uint32_t old = 0;
                int      rc  = fw_lock_autonomous_csr(hc, offset, cmp, val, &old);
                if (rc >= 0) {
                    uint8_t ob[4];
                    fw_put_be32(ob, old);
                    fw_ar_deliver_resp_block(hc, src_id, dest_id, tlabel, FW_TCODE_LOCKRESP,
                                             (uint8_t) rc, ext, ob, 4, speed);
                    return FW_ACK_PENDING;
                }
            }
            fw_ar_deliver_resp_block(hc, src_id, dest_id, tlabel, FW_TCODE_LOCKRESP,
                                     FW_RCODE_TYPE_ERROR, ext, NULL, 0, speed);
            return FW_ACK_PENDING;
        }
        return FW_ACK_TYPE_ERROR;
    }

    /* Broadcast write to all devices attached to this controller (no response). */
    if ((dest_id & 0x3Fu) == 63u) {
        if (tcode == FW_TCODE_WRITEQ) {
            uint32_t wire = fw_data_quad_to_wire(hc, hdr[3]);
            for (int i = 0; i < fw_device_count; i++) {
                fw_dev_t *d = fw_devices[i];
                if (d != NULL && d->hc == hc && d->ops != NULL && d->ops->write_quadlet != NULL)
                    d->ops->write_quadlet(d, src_id, offset, wire);
            }
            return FW_ACK_COMPLETE;
        }
        if (tcode == FW_TCODE_WRITEB) {
            uint16_t dlen = (uint16_t) (hdr[3] >> 16);
            if (dlen > payload_len)
                dlen = payload_len;
            for (int i = 0; i < fw_device_count; i++) {
                fw_dev_t *d = fw_devices[i];
                if (d != NULL && d->hc == hc && d->ops != NULL && d->ops->write_block != NULL)
                    d->ops->write_block(d, src_id, offset, payload, dlen);
            }
            return FW_ACK_COMPLETE;
        }
        return FW_ACK_COMPLETE;
    }

    fw_dev_t *dev = fw_find_device_by_node(hc, dest_id);
    if (dev == NULL || dev->ops == NULL)
        return FW_EVT_MISSING_ACK;

    switch (tcode) {
        case FW_TCODE_READQ: {
            uint32_t val   = 0;
            int      rcode = (dev->ops->read_quadlet != NULL)
                                 ? dev->ops->read_quadlet(dev, src_id, offset, &val)
                                 : FW_RCODE_TYPE_ERROR;
            fw_ar_deliver_resp_quad(hc, src_id, dest_id, tlabel, (uint8_t) rcode, val, speed);
            return FW_ACK_PENDING;
        }
        case FW_TCODE_READB: {
            uint16_t dlen = (uint16_t) (hdr[3] >> 16);
            uint8_t  buf[FW_ASYNC_MAX_BYTES];
            if (dlen > FW_ASYNC_MAX_BYTES)
                dlen = FW_ASYNC_MAX_BYTES;
            int rcode = FW_RCODE_TYPE_ERROR;
            if (dev->ops->read_block != NULL)
                rcode = dev->ops->read_block(dev, src_id, offset, buf, dlen);
            else if (dlen == 4 && dev->ops->read_quadlet != NULL) {
                uint32_t q = 0;
                rcode      = dev->ops->read_quadlet(dev, src_id, offset, &q);
                fw_put_be32(buf, q);
            }
            fw_ar_deliver_resp_block(hc, src_id, dest_id, tlabel, FW_TCODE_READBRESP,
                                     (uint8_t) rcode, 0, buf, (rcode == FW_RCODE_COMPLETE) ? dlen : 0, speed);
            return FW_ACK_PENDING;
        }
        case FW_TCODE_WRITEQ: {
            uint32_t wire  = fw_data_quad_to_wire(hc, hdr[3]);
            int      rcode = (dev->ops->write_quadlet != NULL)
                                 ? dev->ops->write_quadlet(dev, src_id, offset, wire)
                                 : FW_RCODE_TYPE_ERROR;
            fw_ar_deliver_resp_nodata(hc, src_id, dest_id, tlabel, FW_TCODE_WRITERESP, (uint8_t) rcode, speed);
            return FW_ACK_PENDING;
        }
        case FW_TCODE_WRITEB: {
            uint16_t dlen = (uint16_t) (hdr[3] >> 16);
            if (dlen > payload_len)
                dlen = payload_len;
            int rcode = FW_RCODE_TYPE_ERROR;
            if (dev->ops->write_block != NULL)
                rcode = dev->ops->write_block(dev, src_id, offset, payload, dlen);
            else if (dlen == 4 && dev->ops->write_quadlet != NULL)
                rcode = dev->ops->write_quadlet(dev, src_id, offset, fw_get_be32(payload));
            fw_ar_deliver_resp_nodata(hc, src_id, dest_id, tlabel, FW_TCODE_WRITERESP, (uint8_t) rcode, speed);
            return FW_ACK_PENDING;
        }
        case FW_TCODE_LOCK: {
            uint16_t ext = (uint16_t) (hdr[3] & 0xFFFFu);
            uint8_t  old_val[16];
            uint16_t resp_len = 0;
            int      rcode    = (dev->ops->lock != NULL)
                                    ? dev->ops->lock(dev, src_id, offset, ext, payload, payload_len, old_val, &resp_len)
                                    : FW_RCODE_TYPE_ERROR;
            fw_ar_deliver_resp_block(hc, src_id, dest_id, tlabel, FW_TCODE_LOCKRESP,
                                     (uint8_t) rcode, ext, old_val, resp_len, speed);
            return FW_ACK_PENDING;
        }
        default:
            return FW_EVT_TCODE_ERR;
    }
}

/* Process an AT Request or AT Response DMA context program (OHCI 1.1 Chapter 7). */
static void
fw_at_process(fw_ohci_t *hc, int is_resp)
{
    fw_at_ctx_t *ctx      = is_resp ? &hc->at_resp : &hc->at_req;
    uint32_t     int_bit  = is_resp ? FW_INT_RESP_TX_COMPLETE : FW_INT_REQ_TX_COMPLETE;
    uint32_t     desc_lim = 0;

    if (!hc->bus_master || !(hc->hc_control & FW_HC_LINK_ENABLE) ||
        (hc->int_event & FW_INT_BUS_RESET))
        return;

    if (!(ctx->ctrl & FW_CTX_RUN) || (ctx->ctrl & FW_CTX_DEAD))
        return;

    uint32_t addr = ctx->cmd_ptr & ~0xFu;
    uint8_t  z    = (uint8_t) (ctx->cmd_ptr & 0xFu);

    if (addr == 0)
        return;

    /* If we were previously parked at a descriptor block with Z=0, re-read its
       branchAddress + Z if wake is set (OHCI 1.1 Figure 3-3). */
    if (!(ctx->ctrl & FW_CTX_ACTIVE) && (ctx->ctrl & FW_CTX_WAKE)) {
        ctx->ctrl &= ~FW_CTX_WAKE;
        if (z == 0) {
            /* Walk isn't needed if CommandPtr already holds the last descriptor's address. */
            uint32_t bw = 0;
            fw_dma_read_u32(hc, addr + 8, &bw, 1);
            z    = (uint8_t) (bw & 0xFu);
            addr = bw & ~0xFu;
            if (z == 0 || addr == 0)
                return;
        }
    }

    if (z < 2 || z > 8) {
        ctx->ctrl |= FW_CTX_DEAD;
        ctx->ctrl &= ~(FW_CTX_ACTIVE | FW_CTX_EVENT_MASK);
        ctx->ctrl |= FW_EVT_UNKNOWN;
        fw_raise_int(hc, FW_INT_UNRECOVERABLE_ERR);
        return;
    }

    ctx->ctrl |= FW_CTX_ACTIVE;
    ctx->ctrl &= ~FW_CTX_WAKE;

    while ((ctx->ctrl & FW_CTX_RUN) && !(ctx->ctrl & FW_CTX_DEAD) && desc_lim < 256) {
        desc_lim++;

        uint32_t hdr[4] = { 0, 0, 0, 0 };
        uint8_t  payload[FW_ASYNC_MAX_BYTES];
        uint16_t payload_len = 0;
        uint32_t off         = 0;
        uint32_t last_desc   = 0;
        uint8_t  i_bits      = 0;
        uint32_t next_branch = 0;
        uint8_t  next_z      = 0;
        int      got_last    = 0;

        while (off < z) {
            uint32_t cur = addr + off * 16u;
            uint32_t d[4];
            fw_dma_read_u32(hc, cur, d, 4);

            uint8_t  cmd       = (uint8_t) ((d[0] >> 28) & 0xFu);
            uint8_t  key       = (uint8_t) ((d[0] >> 24) & 0x7u);
            uint16_t req_count = (uint16_t) (d[0] & 0xFFFFu);

            if (key == 2u) {
                /* *-Immediate descriptor: 32 bytes (2 blocks). */
                uint32_t imm[4];
                fw_dma_read_u32(hc, cur + 16, imm, 4);
                int quads = req_count / 4;
                if (quads > 4)
                    quads = 4;
                for (int q = 0; q < quads; q++)
                    hdr[q] = imm[q];
                off += 2;
            } else {
                /* Non-immediate descriptor: 16 bytes (1 block). */
                if (req_count > 0) {
                    uint32_t copy = req_count;
                    if (payload_len + copy > FW_ASYNC_MAX_BYTES)
                        copy = FW_ASYNC_MAX_BYTES - payload_len;
                    dma_bm_read(d[1], payload + payload_len, copy, 1);
                    payload_len += (uint16_t) copy;
                }
                off += 1;
            }

            if (cmd == 1u) {
                last_desc   = cur;
                i_bits      = (uint8_t) ((d[0] >> 20) & 0x3u);
                next_branch = d[2] & ~0xFu;
                next_z      = (uint8_t) (d[2] & 0xFu);
                got_last    = 1;
                break;
            }
        }

        if (!got_last) {
            ctx->ctrl |= FW_CTX_DEAD;
            ctx->ctrl &= ~(FW_CTX_ACTIVE | FW_CTX_EVENT_MASK);
            ctx->ctrl |= FW_EVT_UNKNOWN;
            fw_raise_int(hc, FW_INT_UNRECOVERABLE_ERR);
            return;
        }

        if (payload_len > 0)
            fw_swap_block_if_needed(hc, payload, payload_len);

        uint8_t event;
        if (!is_resp)
            event = fw_handle_at_request_pkt(hc, hdr, payload, payload_len);
        else
            event = FW_ACK_COMPLETE;

        /* Update ContextControl.event and write xferStatus + timeStamp back. */
        ctx->ctrl &= ~FW_CTX_EVENT_MASK;
        ctx->ctrl |= (event & FW_CTX_EVENT_MASK);
        uint16_t xfer_status = (uint16_t) ((ctx->ctrl & 0xFFFFu) | FW_CTX_ACTIVE);
        uint32_t status_word = ((uint32_t) xfer_status << 16) | fw_timestamp16(hc);
        fw_dma_write_u32(hc, last_desc + 12, &status_word, 1);

        /* Fire completion interrupt per i field (OHCI 1.1 s7.6). */
        if (i_bits == 3u ||
            (i_bits == 1u && event != FW_ACK_COMPLETE && event != FW_ACK_PENDING))
            fw_raise_int(hc, int_bit);

        if (next_z == 0 || next_branch == 0) {
            /* Keep CommandPtr pointing at last_desc so a later wake re-reads its branch/Z. */
            ctx->cmd_ptr = last_desc & ~0xFu;
            ctx->ctrl   &= ~FW_CTX_ACTIVE;
            if (!(ctx->ctrl & FW_CTX_RUN))
                fw_raise_int(hc, int_bit);
            return;
        }

        if (next_z < 2 || next_z > 8) {
            ctx->cmd_ptr = next_branch | next_z;
            ctx->ctrl   |= FW_CTX_DEAD;
            ctx->ctrl   &= ~(FW_CTX_ACTIVE | FW_CTX_EVENT_MASK);
            ctx->ctrl   |= FW_EVT_UNKNOWN;
            fw_raise_int(hc, FW_INT_UNRECOVERABLE_ERR);
            return;
        }

        addr         = next_branch;
        z            = next_z;
        ctx->cmd_ptr = addr | z;
    }
}

static void
fw_handle_context_ctrl_write(fw_ohci_t *hc, int ctx_type, int is_clear, uint32_t val)
{
    uint32_t mask = FW_CTX_RUN | FW_CTX_WAKE;

    if (ctx_type == 0 || ctx_type == 1) {
        fw_at_ctx_t *ctx = (ctx_type == 1) ? &hc->at_resp : &hc->at_req;
        uint32_t     old = ctx->ctrl;

        if (is_clear) {
            ctx->ctrl &= ~(val & FW_CTX_RUN);
            if ((old & FW_CTX_RUN) && !(ctx->ctrl & FW_CTX_RUN)) {
                ctx->ctrl &= ~(FW_CTX_ACTIVE | FW_CTX_DEAD);
                fw_raise_int(hc, ctx_type ? FW_INT_RESP_TX_COMPLETE : FW_INT_REQ_TX_COMPLETE);
            }
        } else {
            ctx->ctrl |= (val & mask);
            if ((!(old & FW_CTX_RUN) && (ctx->ctrl & FW_CTX_RUN)) || (val & FW_CTX_WAKE))
                fw_at_process(hc, ctx_type);
        }
    } else {
        fw_ar_ctx_t *ctx = (ctx_type == 3) ? &hc->ar_resp : &hc->ar_req;
        uint32_t     old = ctx->ctrl;

        if (is_clear) {
            ctx->ctrl &= ~(val & FW_CTX_RUN);
            if ((old & FW_CTX_RUN) && !(ctx->ctrl & FW_CTX_RUN)) {
                ctx->ctrl &= ~(FW_CTX_ACTIVE | FW_CTX_DEAD);
                fw_ar_reset_state(ctx);
                fw_raise_int(hc, ctx_type == 3 ? FW_INT_ARRS : FW_INT_ARRQ);
            }
        } else {
            ctx->ctrl |= (val & mask);
            if (!(old & FW_CTX_RUN) && (ctx->ctrl & FW_CTX_RUN)) {
                fw_ar_reset_state(ctx);
                if (fw_ar_fetch_next(hc, ctx))
                    ctx->ctrl |= FW_CTX_ACTIVE;
            } else if ((val & FW_CTX_WAKE) && (ctx->ctrl & FW_CTX_RUN)) {
                ctx->ctrl &= ~FW_CTX_WAKE;
                if (!ctx->has_desc || ctx->cur_res == 0) {
                    if (fw_ar_fetch_next(hc, ctx))
                        ctx->ctrl |= FW_CTX_ACTIVE;
                }
            }
        }
    }
}

static void
fw_sync_cycle_timer(fw_ohci_t *hc)
{
    if (!(hc->link_control & FW_LINK_CYCLE_TIMER_EN) || TIMER_USEC == 0)
        return;

    uint64_t now   = tsc;
    uint64_t delta = now - hc->cycle_timer_tsc;
    uint64_t ticks = (uint64_t) (((double) delta / (double) TIMER_USEC) * 24.576);
    if (ticks == 0)
        return;

    hc->cycle_timer_tsc += (uint64_t) (((double) ticks / 24.576) * (double) TIMER_USEC);

    uint32_t offset = hc->cycle_timer & 0x0FFFu;
    uint32_t count  = (hc->cycle_timer >> 12) & 0x1FFFu;
    uint32_t sec    = (hc->cycle_timer >> 25) & 0x7Fu;

    uint64_t total_off = (uint64_t) offset + ticks;
    uint64_t add_cyc   = total_off / 3072u;
    offset             = (uint32_t) (total_off % 3072u);

    uint32_t prev_sec = sec;
    if (add_cyc > 0) {
        uint64_t total_cyc = (uint64_t) count + add_cyc;
        uint64_t add_sec   = total_cyc / 8000u;
        count              = (uint32_t) (total_cyc % 8000u);
        sec                = (uint32_t) (((uint64_t) sec + add_sec) & 0x7Fu);
    }

    hc->cycle_timer = (sec << 25) | (count << 12) | offset;
    if ((prev_sec ^ sec) & 0x40u)
        fw_raise_int(hc, FW_INT_CYCLE_64_SECONDS);
}

static void
fw_update_cycle_timer(fw_ohci_t *hc)
{
    int need_synch = (hc->link_control & FW_LINK_CYCLE_TIMER_EN) &&
                     (hc->int_mask & FW_INT_CYCLE_SYNCH);
    int need_64s   = (hc->link_control & FW_LINK_CYCLE_TIMER_EN) &&
                     (hc->int_mask & FW_INT_CYCLE_64_SECONDS);

    if (need_synch)
        timer_on_auto(&hc->cycle_timer_cb, 125.0);
    else if (need_64s)
        timer_on_auto(&hc->cycle_timer_cb, 1000000.0);
    else
        timer_disable(&hc->cycle_timer_cb);
}

static void
fw_cycle_timer_cb(void *priv)
{
    fw_ohci_t *hc = (fw_ohci_t *) priv;

    if (!(hc->link_control & FW_LINK_CYCLE_TIMER_EN))
        return;

    uint32_t old_count = (hc->cycle_timer >> 12) & 0x1FFFu;
    fw_sync_cycle_timer(hc);

    uint32_t count = (hc->cycle_timer >> 12) & 0x1FFFu;
    if (TIMER_USEC == 0 || count == old_count) {
        uint32_t sec      = (hc->cycle_timer >> 25) & 0x7Fu;
        uint32_t prev_sec = sec;

        count = (count + 1u) % 8000u;
        if (count == 0) {
            sec = (sec + 1u) & 0x7Fu;
            if ((prev_sec ^ sec) & 0x40u)
                fw_raise_int(hc, FW_INT_CYCLE_64_SECONDS);
        }
        hc->cycle_timer = (sec << 25) | (count << 12) | (hc->cycle_timer & 0x0FFFu);
    }

    if ((hc->int_mask & FW_INT_CYCLE_SYNCH) && (count & 1u))
        fw_raise_int(hc, FW_INT_CYCLE_SYNCH);

    fw_update_cycle_timer(hc);
}

static int
fw_is_sclk_register(uint32_t off)
{
    if (off >= 0x00C && off <= 0x014)
        return 1;
    if (off >= 0x070 && off <= 0x07C)
        return 1;
    if (off >= 0x0DC && off <= 0x0F0)
        return 1;
    if (off >= 0x100 && off <= 0x11C)
        return 1;
    if (off >= FW_REG_IR_BASE && (off & 0x1Cu) == 0x00)
        return 1;
    return 0;
}

static uint32_t
fw_ohci_readl_raw(fw_ohci_t *hc, uint32_t off)
{
    off &= 0x7FCu;

    /* OHCI 1.1 Chapter 4: SCLK domain registers require HCControl.LPS == 1. */
    if (!(hc->hc_control & FW_HC_LPS) && fw_is_sclk_register(off)) {
        fw_raise_int(hc, FW_INT_REG_ACCESS_FAIL);
        return 0;
    }

    switch (off) {
        case FW_REG_VERSION:
            return hc->version;
        case FW_REG_GUID_ROM:
            return hc->guid_rom_reg;
        case FW_REG_AT_RETRIES:
            return hc->at_retries;
        case FW_REG_CSR_DATA:
            return hc->csr_data;
        case FW_REG_CSR_COMPARE_DATA:
            return hc->csr_compare;
        case FW_REG_CSR_CONTROL:
            return hc->csr_control;
        case FW_REG_CONFIG_ROM_HDR:
            return hc->config_rom_hdr;
        case FW_REG_BUS_ID:
            return 0x31333934u; /* "1394" (OHCI 1.1 s5.5.3) */
        case FW_REG_BUS_OPTIONS:
            return hc->bus_options;
        case FW_REG_GUID_HI:
            return hc->guid_hi;
        case FW_REG_GUID_LO:
            return hc->guid_lo;
        case FW_REG_CONFIG_ROM_MAP:
            return hc->config_rom_map;
        case FW_REG_POSTED_WRITE_LO:
            return hc->posted_write_lo;
        case FW_REG_POSTED_WRITE_HI:
            return hc->posted_write_hi;
        case FW_REG_VENDOR_ID:
            return hc->vendor_id;
        case FW_REG_HC_CONTROL_SET:
        case FW_REG_HC_CONTROL_CLEAR:
            return hc->hc_control;
        case FW_REG_SELF_ID_BUFFER:
            return hc->self_id_buf;
        case FW_REG_SELF_ID_COUNT:
            return hc->self_id_count;
        case FW_REG_IR_MULTICHAN_HI_SET:
        case FW_REG_IR_MULTICHAN_HI_CLR:
            return hc->ir_multichan_hi;
        case FW_REG_IR_MULTICHAN_LO_SET:
        case FW_REG_IR_MULTICHAN_LO_CLR:
            return hc->ir_multichan_lo;
        case FW_REG_INT_EVENT_SET:
            return fw_int_event_effective(hc);
        case FW_REG_INT_EVENT_CLEAR:
            return fw_int_event_effective(hc) & hc->int_mask;
        case FW_REG_INT_MASK_SET:
        case FW_REG_INT_MASK_CLEAR:
            return hc->int_mask;
        case FW_REG_ISO_XMIT_EVENT_SET:
            return hc->iso_xmit_event;
        case FW_REG_ISO_XMIT_EVENT_CLR:
            return hc->iso_xmit_event & hc->iso_xmit_mask;
        case FW_REG_ISO_XMIT_MASK_SET:
        case FW_REG_ISO_XMIT_MASK_CLR:
            return hc->iso_xmit_mask;
        case FW_REG_ISO_RECV_EVENT_SET:
            return hc->iso_recv_event;
        case FW_REG_ISO_RECV_EVENT_CLR:
            return hc->iso_recv_event & hc->iso_recv_mask;
        case FW_REG_ISO_RECV_MASK_SET:
        case FW_REG_ISO_RECV_MASK_CLR:
            return hc->iso_recv_mask;
        case FW_REG_INIT_BW_AVAIL:
            return hc->init_bw_avail;
        case FW_REG_INIT_CH_AVAIL_HI:
            return hc->init_ch_avail_hi;
        case FW_REG_INIT_CH_AVAIL_LO:
            return hc->init_ch_avail_lo;
        case FW_REG_FAIRNESS_CONTROL:
            return hc->fairness_ctrl;
        case FW_REG_LINK_CONTROL_SET:
        case FW_REG_LINK_CONTROL_CLEAR:
            return hc->link_control;
        case FW_REG_NODE_ID:
            return hc->node_id;
        case FW_REG_PHY_CONTROL:
            return hc->phy_control;
        case FW_REG_CYCLE_TIMER:
            fw_sync_cycle_timer(hc);
            return hc->cycle_timer;
        case FW_REG_ASYNC_REQ_FILT_HI_S:
        case FW_REG_ASYNC_REQ_FILT_HI_C:
            return hc->async_req_filt_hi;
        case FW_REG_ASYNC_REQ_FILT_LO_S:
        case FW_REG_ASYNC_REQ_FILT_LO_C:
            return hc->async_req_filt_lo;
        case FW_REG_PHYS_REQ_FILT_HI_S:
        case FW_REG_PHYS_REQ_FILT_HI_C:
            return hc->phys_req_filt_hi;
        case FW_REG_PHYS_REQ_FILT_LO_S:
        case FW_REG_PHYS_REQ_FILT_LO_C:
            return hc->phys_req_filt_lo;
        case FW_REG_PHYS_UPPER_BOUND:
            return hc->phys_upper_bound;

        case FW_REG_AT_REQ_BASE + FW_CTX_CTRL_SET:
        case FW_REG_AT_REQ_BASE + FW_CTX_CTRL_CLEAR:
            return hc->at_req.ctrl;
        case FW_REG_AT_REQ_BASE + FW_CTX_COMMAND_PTR:
            return hc->at_req.cmd_ptr;
        case FW_REG_AT_RESP_BASE + FW_CTX_CTRL_SET:
        case FW_REG_AT_RESP_BASE + FW_CTX_CTRL_CLEAR:
            return hc->at_resp.ctrl;
        case FW_REG_AT_RESP_BASE + FW_CTX_COMMAND_PTR:
            return hc->at_resp.cmd_ptr;
        case FW_REG_AR_REQ_BASE + FW_CTX_CTRL_SET:
        case FW_REG_AR_REQ_BASE + FW_CTX_CTRL_CLEAR:
            return hc->ar_req.ctrl;
        case FW_REG_AR_REQ_BASE + FW_CTX_COMMAND_PTR:
            return hc->ar_req.cmd_ptr;
        case FW_REG_AR_RESP_BASE + FW_CTX_CTRL_SET:
        case FW_REG_AR_RESP_BASE + FW_CTX_CTRL_CLEAR:
            return hc->ar_resp.ctrl;
        case FW_REG_AR_RESP_BASE + FW_CTX_COMMAND_PTR:
            return hc->ar_resp.cmd_ptr;

        default:
            if (off >= FW_REG_IT_BASE && off < FW_REG_IT_BASE + FW_ISO_CTX_COUNT * FW_REG_IT_STRIDE) {
                int      idx = (int) ((off - FW_REG_IT_BASE) / FW_REG_IT_STRIDE);
                uint32_t sub = (off - FW_REG_IT_BASE) % FW_REG_IT_STRIDE;
                if (sub == FW_CTX_CTRL_SET || sub == FW_CTX_CTRL_CLEAR)
                    return hc->it[idx].ctrl;
                if (sub == FW_CTX_COMMAND_PTR)
                    return hc->it[idx].cmd_ptr;
            } else if (off >= FW_REG_IR_BASE && off < FW_REG_IR_BASE + FW_ISO_CTX_COUNT * FW_REG_IR_STRIDE) {
                int      idx = (int) ((off - FW_REG_IR_BASE) / FW_REG_IR_STRIDE);
                uint32_t sub = (off - FW_REG_IR_BASE) % FW_REG_IR_STRIDE;
                if (sub == FW_CTX_CTRL_SET || sub == FW_CTX_CTRL_CLEAR)
                    return hc->ir[idx].ctrl;
                if (sub == FW_CTX_COMMAND_PTR)
                    return hc->ir[idx].cmd_ptr;
                if (sub == FW_CTX_MATCH)
                    return hc->ir[idx].match;
            }
            return 0;
    }
}

static void
fw_ohci_writel_raw(fw_ohci_t *hc, uint32_t off, uint32_t val)
{
    off &= 0x7FCu;

    if (!(hc->hc_control & FW_HC_LPS) && fw_is_sclk_register(off)) {
        fw_raise_int(hc, FW_INT_REG_ACCESS_FAIL);
        return;
    }

    switch (off) {
        case FW_REG_GUID_ROM:
            if (val & FW_GUID_ROM_ADDR_RESET) {
                hc->guid_rom_addr = 0;
                hc->guid_rom_reg &= ~FW_GUID_ROM_ADDR_RESET;
            } else if (val & FW_GUID_ROM_RD_START) {
                uint8_t byte      = hc->guid_rom[hc->guid_rom_addr & 0xFu];
                hc->guid_rom_addr = (uint8_t) ((hc->guid_rom_addr + 1u) & 0xFu);
                hc->guid_rom_reg  = ((uint32_t) byte << FW_GUID_ROM_RD_DATA_SHIFT);
            }
            break;
        case FW_REG_AT_RETRIES:
            hc->at_retries = val & 0xFFFF0FFFu;
            break;
        case FW_REG_CSR_DATA:
            hc->csr_data = val;
            break;
        case FW_REG_CSR_COMPARE_DATA:
            hc->csr_compare = val;
            break;
        case FW_REG_CSR_CONTROL:
            /* OHCI 1.1 s6.1: writes to CSRControl have no effect during busReset. */
            if (hc->int_event & FW_INT_BUS_RESET)
                break;
            {
                uint32_t sel     = val & FW_CSR_SEL_MASK;
                uint64_t csr_off = FW_CSR_BUS_MANAGER_ID + (uint64_t) sel * 4u;
                uint32_t old_val = 0;
                fw_lock_autonomous_csr(hc, csr_off, hc->csr_compare, hc->csr_data, &old_val);
                hc->csr_data    = old_val;
                hc->csr_control = FW_CSR_DONE | sel;
            }
            break;
        case FW_REG_CONFIG_ROM_HDR:
            hc->config_rom_hdr = val;
            break;
        case FW_REG_BUS_OPTIONS:
            hc->bus_options = val;
            break;
        case FW_REG_GUID_HI:
        case FW_REG_GUID_LO:
            /* Read-only after hardware reset initialization (OHCI 1.1 s5.5.5). */
            break;
        case FW_REG_CONFIG_ROM_MAP:
            val &= ~0x3FFu;
            if ((hc->hc_control & FW_HC_LINK_ENABLE) && (hc->hc_control & FW_HC_BIB_IMAGE_VALID)) {
                hc->config_rom_map_next = val;
                hc->config_rom_dirty    = 1;
            } else {
                hc->config_rom_map      = val;
                hc->config_rom_map_next = val;
                hc->config_rom_dirty    = 0;
            }
            break;
        case FW_REG_HC_CONTROL_SET: {
            uint32_t old_link = hc->hc_control & FW_HC_LINK_ENABLE;
            if (val & FW_HC_SOFT_RESET) {
                fw_ohci_soft_reset(hc);
                break;
            }
            uint32_t rw = FW_HC_BIB_IMAGE_VALID | FW_HC_NO_BYTE_SWAP_DATA |
                          FW_HC_ACK_TARDY_ENABLE | FW_HC_APHY_ENHANCE_ENABLE |
                          FW_HC_LPS | FW_HC_POSTED_WRITE_ENABLE | FW_HC_LINK_ENABLE;
            hc->hc_control |= (val & rw);
            if (!old_link && (hc->hc_control & FW_HC_LINK_ENABLE))
                fw_ohci_trigger_bus_reset(hc);
            break;
        }
        case FW_REG_HC_CONTROL_CLEAR: {
            uint32_t old_link = hc->hc_control & FW_HC_LINK_ENABLE;
            uint32_t clr      = FW_HC_BIB_IMAGE_VALID | FW_HC_NO_BYTE_SWAP_DATA |
                                FW_HC_ACK_TARDY_ENABLE | FW_HC_PROGRAM_PHY_ENABLE |
                                FW_HC_APHY_ENHANCE_ENABLE | FW_HC_LPS |
                                FW_HC_POSTED_WRITE_ENABLE | FW_HC_LINK_ENABLE;
            hc->hc_control &= ~(val & clr);
            if (old_link && !(hc->hc_control & FW_HC_LINK_ENABLE)) {
                hc->at_req.ctrl  &= ~FW_CTX_ACTIVE;
                hc->at_resp.ctrl &= ~FW_CTX_ACTIVE;
            }
            break;
        }
        case FW_REG_SELF_ID_BUFFER:
            hc->self_id_buf = val & ~0x7FFu;
            break;
        case FW_REG_IR_MULTICHAN_HI_SET:
            hc->ir_multichan_hi |= val;
            break;
        case FW_REG_IR_MULTICHAN_HI_CLR:
            hc->ir_multichan_hi &= ~val;
            break;
        case FW_REG_IR_MULTICHAN_LO_SET:
            hc->ir_multichan_lo |= val;
            break;
        case FW_REG_IR_MULTICHAN_LO_CLR:
            hc->ir_multichan_lo &= ~val;
            break;
        case FW_REG_INT_EVENT_SET:
            hc->int_event |= (val & FW_INT_EVENT_WRITABLE_MASK);
            fw_update_irq(hc);
            break;
        case FW_REG_INT_EVENT_CLEAR:
            if ((val & FW_INT_BUS_RESET) && hc->bus_reset_pending)
                val &= ~FW_INT_BUS_RESET; /* Cannot clear during Self-ID phase (s6.1.1). */
            hc->int_event &= ~(val & FW_INT_EVENT_WRITABLE_MASK);
            fw_update_irq(hc);
            break;
        case FW_REG_INT_MASK_SET:
            hc->int_mask |= (val & FW_INT_MASK_WRITABLE_MASK);
            fw_update_cycle_timer(hc);
            fw_update_irq(hc);
            break;
        case FW_REG_INT_MASK_CLEAR:
            hc->int_mask &= ~(val & FW_INT_MASK_WRITABLE_MASK);
            fw_update_cycle_timer(hc);
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_XMIT_EVENT_SET:
            hc->iso_xmit_event |= (val & ((1u << FW_ISO_CTX_COUNT) - 1u));
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_XMIT_EVENT_CLR:
            hc->iso_xmit_event &= ~val;
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_XMIT_MASK_SET:
            hc->iso_xmit_mask |= (val & ((1u << FW_ISO_CTX_COUNT) - 1u));
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_XMIT_MASK_CLR:
            hc->iso_xmit_mask &= ~val;
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_RECV_EVENT_SET:
            hc->iso_recv_event |= (val & ((1u << FW_ISO_CTX_COUNT) - 1u));
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_RECV_EVENT_CLR:
            hc->iso_recv_event &= ~val;
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_RECV_MASK_SET:
            hc->iso_recv_mask |= (val & ((1u << FW_ISO_CTX_COUNT) - 1u));
            fw_update_irq(hc);
            break;
        case FW_REG_ISO_RECV_MASK_CLR:
            hc->iso_recv_mask &= ~val;
            fw_update_irq(hc);
            break;
        case FW_REG_INIT_BW_AVAIL:
            hc->init_bw_avail = val & 0x1FFFu;
            break;
        case FW_REG_INIT_CH_AVAIL_HI:
            hc->init_ch_avail_hi = val;
            break;
        case FW_REG_INIT_CH_AVAIL_LO:
            hc->init_ch_avail_lo = val;
            break;
        case FW_REG_FAIRNESS_CONTROL:
            hc->fairness_ctrl = val & 0xFFu;
            break;
        case FW_REG_LINK_CONTROL_SET: {
            uint32_t old_en = hc->link_control & FW_LINK_CYCLE_TIMER_EN;
            hc->link_control |= (val & (FW_LINK_CYCLE_MASTER | FW_LINK_CYCLE_TIMER_EN |
                                        FW_LINK_RCV_PHY_PKT | FW_LINK_RCV_SELF_ID |
                                        FW_LINK_TAG1_SYNC_LOCK));
            if (!old_en && (hc->link_control & FW_LINK_CYCLE_TIMER_EN))
                hc->cycle_timer_tsc = tsc;
            fw_update_cycle_timer(hc);
            break;
        }
        case FW_REG_LINK_CONTROL_CLEAR:
            if (val & FW_LINK_CYCLE_TIMER_EN)
                fw_sync_cycle_timer(hc);
            hc->link_control &= ~(val & (FW_LINK_CYCLE_MASTER | FW_LINK_CYCLE_TIMER_EN |
                                         FW_LINK_RCV_PHY_PKT | FW_LINK_RCV_SELF_ID));
            fw_update_cycle_timer(hc);
            break;
        case FW_REG_NODE_ID: {
            uint32_t bus_num = (val >> FW_NODE_ID_BUS_SHIFT) & FW_NODE_ID_BUS_MASK;
            hc->node_id      = (hc->node_id & ~(FW_NODE_ID_BUS_MASK << FW_NODE_ID_BUS_SHIFT)) |
                               (bus_num << FW_NODE_ID_BUS_SHIFT);
            break;
        }
        case FW_REG_PHY_CONTROL: {
            uint8_t reg  = (uint8_t) ((val >> FW_PHY_REG_ADDR_SHIFT) & 0x0Fu);
            uint8_t data = (uint8_t) (val & FW_PHY_WR_DATA_MASK);

            hc->phy_control = val & ~(FW_PHY_RD_DONE | FW_PHY_RD_REG | FW_PHY_WR_REG);

            if (val & FW_PHY_WR_REG) {
                hc->phy_regs[reg] = data;
                if ((reg == 1 && (data & 0x40u)) || (reg == 5 && (data & 0x40u))) {
                    /* IBR (reg 1 bit 6) or ISBR (reg 5 bit 6): initiate bus reset. */
                    hc->phy_regs[reg] &= ~0x40u;
                    fw_ohci_trigger_bus_reset(hc);
                }
            }
            if (val & FW_PHY_RD_REG) {
                uint8_t rd = fw_phy_read_reg(hc, reg);
                hc->phy_control = FW_PHY_RD_DONE |
                                  ((uint32_t) reg << FW_PHY_RD_ADDR_SHIFT) |
                                  ((uint32_t) rd << FW_PHY_RD_DATA_SHIFT) |
                                  ((uint32_t) reg << FW_PHY_REG_ADDR_SHIFT) | data;
                fw_raise_int(hc, FW_INT_PHY_REG_RCVD);
            }
            break;
        }
        case FW_REG_CYCLE_TIMER:
            hc->cycle_timer     = val;
            hc->cycle_timer_tsc = tsc;
            break;
        case FW_REG_ASYNC_REQ_FILT_HI_S:
            if (hc->int_event & FW_INT_BUS_RESET)
                hc->async_req_filt_hi |= (val & (1u << 31));
            else
                hc->async_req_filt_hi |= val;
            break;
        case FW_REG_ASYNC_REQ_FILT_HI_C:
            hc->async_req_filt_hi &= ~val;
            break;
        case FW_REG_ASYNC_REQ_FILT_LO_S:
            if (!(hc->int_event & FW_INT_BUS_RESET))
                hc->async_req_filt_lo |= val;
            break;
        case FW_REG_ASYNC_REQ_FILT_LO_C:
            hc->async_req_filt_lo &= ~val;
            break;
        case FW_REG_PHYS_REQ_FILT_HI_S:
            if (hc->int_event & FW_INT_BUS_RESET)
                hc->phys_req_filt_hi |= (val & (1u << 31));
            else
                hc->phys_req_filt_hi |= val;
            break;
        case FW_REG_PHYS_REQ_FILT_HI_C:
            hc->phys_req_filt_hi &= ~val;
            break;
        case FW_REG_PHYS_REQ_FILT_LO_S:
            if (!(hc->int_event & FW_INT_BUS_RESET))
                hc->phys_req_filt_lo |= val;
            break;
        case FW_REG_PHYS_REQ_FILT_LO_C:
            hc->phys_req_filt_lo &= ~val;
            break;
        case FW_REG_PHYS_UPPER_BOUND:
            if (val <= 0xFFFF0000u)
                hc->phys_upper_bound = val;
            break;

        case FW_REG_AT_REQ_BASE + FW_CTX_CTRL_SET:
            fw_handle_context_ctrl_write(hc, 0, 0, val);
            break;
        case FW_REG_AT_REQ_BASE + FW_CTX_CTRL_CLEAR:
            fw_handle_context_ctrl_write(hc, 0, 1, val);
            break;
        case FW_REG_AT_REQ_BASE + FW_CTX_COMMAND_PTR:
            hc->at_req.cmd_ptr = val;
            break;
        case FW_REG_AT_RESP_BASE + FW_CTX_CTRL_SET:
            fw_handle_context_ctrl_write(hc, 1, 0, val);
            break;
        case FW_REG_AT_RESP_BASE + FW_CTX_CTRL_CLEAR:
            fw_handle_context_ctrl_write(hc, 1, 1, val);
            break;
        case FW_REG_AT_RESP_BASE + FW_CTX_COMMAND_PTR:
            hc->at_resp.cmd_ptr = val;
            break;
        case FW_REG_AR_REQ_BASE + FW_CTX_CTRL_SET:
            fw_handle_context_ctrl_write(hc, 2, 0, val);
            break;
        case FW_REG_AR_REQ_BASE + FW_CTX_CTRL_CLEAR:
            fw_handle_context_ctrl_write(hc, 2, 1, val);
            break;
        case FW_REG_AR_REQ_BASE + FW_CTX_COMMAND_PTR:
            hc->ar_req.cmd_ptr = val;
            break;
        case FW_REG_AR_RESP_BASE + FW_CTX_CTRL_SET:
            fw_handle_context_ctrl_write(hc, 3, 0, val);
            break;
        case FW_REG_AR_RESP_BASE + FW_CTX_CTRL_CLEAR:
            fw_handle_context_ctrl_write(hc, 3, 1, val);
            break;
        case FW_REG_AR_RESP_BASE + FW_CTX_COMMAND_PTR:
            hc->ar_resp.cmd_ptr = val;
            break;

        default:
            if (off >= FW_REG_IT_BASE && off < FW_REG_IT_BASE + FW_ISO_CTX_COUNT * FW_REG_IT_STRIDE) {
                int      idx = (int) ((off - FW_REG_IT_BASE) / FW_REG_IT_STRIDE);
                uint32_t sub = (off - FW_REG_IT_BASE) % FW_REG_IT_STRIDE;
                if (sub == FW_CTX_CTRL_SET)
                    hc->it[idx].ctrl |= (val & 0xFFFF8000u);
                else if (sub == FW_CTX_CTRL_CLEAR)
                    hc->it[idx].ctrl &= ~(val & 0xFFFF8000u);
                else if (sub == FW_CTX_COMMAND_PTR)
                    hc->it[idx].cmd_ptr = val;
            } else if (off >= FW_REG_IR_BASE && off < FW_REG_IR_BASE + FW_ISO_CTX_COUNT * FW_REG_IR_STRIDE) {
                int      idx = (int) ((off - FW_REG_IR_BASE) / FW_REG_IR_STRIDE);
                uint32_t sub = (off - FW_REG_IR_BASE) % FW_REG_IR_STRIDE;
                if (sub == FW_CTX_CTRL_SET)
                    hc->ir[idx].ctrl |= (val & 0xFC009000u);
                else if (sub == FW_CTX_CTRL_CLEAR)
                    hc->ir[idx].ctrl &= ~(val & 0xFC009000u);
                else if (sub == FW_CTX_COMMAND_PTR)
                    hc->ir[idx].cmd_ptr = val;
                else if (sub == FW_CTX_MATCH)
                    hc->ir[idx].match = val;
            }
            break;
    }
}

uint32_t
fw_ohci_readl(uint32_t addr, void *priv)
{
    fw_ohci_t *hc = (fw_ohci_t *) priv;
    uint32_t   v  = fw_ohci_readl_raw(hc, addr);
    return hc->global_swap ? fw_bswap32(v) : v;
}

void
fw_ohci_writel(uint32_t addr, uint32_t val, void *priv)
{
    fw_ohci_t *hc = (fw_ohci_t *) priv;
    fw_ohci_writel_raw(hc, addr, hc->global_swap ? fw_bswap32(val) : val);
}

static uint16_t
fw_ohci_readw(uint32_t addr, void *priv)
{
    return (uint16_t) (fw_ohci_readl(addr & ~3u, priv) >> ((addr & 2u) * 8u));
}

static uint8_t
fw_ohci_readb(uint32_t addr, void *priv)
{
    return (uint8_t) (fw_ohci_readl(addr & ~3u, priv) >> ((addr & 3u) * 8u));
}

static void
fw_ohci_writew(uint32_t addr, uint16_t val, void *priv)
{
    fw_ohci_writel(addr & ~3u, (uint32_t) val << ((addr & 2u) * 8u), priv);
}

static void
fw_ohci_writeb(uint32_t addr, uint8_t val, void *priv)
{
    fw_ohci_writel(addr & ~3u, (uint32_t) val << ((addr & 3u) * 8u), priv);
}

int
fw_host_read(fw_ohci_t *hc, uint16_t src_id, uint64_t offset, uint8_t *buf, uint16_t len)
{
    if (hc == NULL || buf == NULL)
        return FW_RCODE_ADDRESS_ERROR;

    if (len == 4) {
        uint32_t val = 0;
        int      rc  = fw_read_autonomous_csr(hc, offset, &val);
        if (rc >= 0) {
            fw_put_be32(buf, val);
            return rc;
        }
    }

    if (offset >= FW_CSR_CONFIG_ROM_BASE && offset < FW_CSR_CONFIG_ROM_END) {
        if (len != 4 && !(hc->hc_control & FW_HC_BIB_IMAGE_VALID))
            return FW_RCODE_TYPE_ERROR;
        for (uint16_t i = 0; i < len; i += 4) {
            uint32_t q  = 0;
            int      rc = fw_read_config_rom_quad(hc, offset + i, &q);
            if (rc != FW_RCODE_COMPLETE)
                return rc;
            uint16_t n = (len - i < 4) ? (uint16_t) (len - i) : 4;
            uint8_t  qb[4];
            fw_put_be32(qb, q);
            memcpy(buf + i, qb, n);
        }
        return FW_RCODE_COMPLETE;
    }

    if (!hc->bus_master || !(hc->hc_control & FW_HC_LINK_ENABLE))
        return FW_RCODE_ADDRESS_ERROR;

    if (!fw_src_filter_match(hc->async_req_filt_hi, hc->async_req_filt_lo, (1u << 31), hc, src_id))
        return FW_RCODE_ADDRESS_ERROR;

    if (offset < fw_phys_upper_bound_bytes(hc) &&
        fw_src_filter_match(hc->phys_req_filt_hi, hc->phys_req_filt_lo, (1u << 31), hc, src_id)) {
        dma_bm_read((uint32_t) offset, buf, len, 1);
        fw_swap_block_if_needed(hc, buf, len);
        return FW_RCODE_COMPLETE;
    }

    return FW_RCODE_ADDRESS_ERROR;
}

int
fw_host_write(fw_ohci_t *hc, uint16_t src_id, uint64_t offset, const uint8_t *buf, uint16_t len)
{
    if (hc == NULL || buf == NULL)
        return FW_RCODE_ADDRESS_ERROR;

    if (!hc->bus_master || !(hc->hc_control & FW_HC_LINK_ENABLE))
        return FW_RCODE_ADDRESS_ERROR;

    if (!fw_src_filter_match(hc->async_req_filt_hi, hc->async_req_filt_lo, (1u << 31), hc, src_id))
        return FW_RCODE_ADDRESS_ERROR;

    /* Physical DMA write below PhysicalUpperBound when PhysReqFilter allows. */
    if (offset < fw_phys_upper_bound_bytes(hc) &&
        fw_src_filter_match(hc->phys_req_filt_hi, hc->phys_req_filt_lo, (1u << 31), hc, src_id)) {
        uint8_t  tmp[FW_ASYNC_MAX_BYTES];
        uint32_t pos = 0;
        while (pos < len) {
            uint32_t chunk = (uint32_t) len - pos;
            if (chunk > FW_ASYNC_MAX_BYTES)
                chunk = FW_ASYNC_MAX_BYTES;
            memcpy(tmp, buf + pos, chunk);
            fw_swap_block_if_needed(hc, tmp, chunk);
            dma_bm_write((uint32_t) (offset + pos), tmp, chunk, 1);
            pos += chunk;
        }
        return FW_RCODE_COMPLETE;
    }

    /* Otherwise deliver into the AR Request DMA context (e.g. SBP-2 status_FIFO). */
    uint8_t  pkt[FW_ASYNC_MAX_BYTES + 20];
    uint32_t plen    = 0;
    uint16_t dest_id = fw_local_node_id(hc);

    if (len == 4) {
        fw_ar_append_quad(pkt, &plen,
                          ((uint32_t) dest_id << 16) | (1u << 8) | (FW_TCODE_WRITEQ << 4),
                          hc->global_swap);
        fw_ar_append_quad(pkt, &plen,
                          ((uint32_t) src_id << 16) | (uint32_t) (offset >> 32),
                          hc->global_swap);
        fw_ar_append_quad(pkt, &plen, (uint32_t) offset, hc->global_swap);
        fw_ar_append_quad(pkt, &plen, fw_wire_quad_to_data(hc, fw_get_be32(buf)), hc->global_swap);
    } else {
        uint16_t padded = (uint16_t) ((len + 3u) & ~3u);
        if (padded > FW_ASYNC_MAX_BYTES)
            padded = FW_ASYNC_MAX_BYTES;
        fw_ar_append_quad(pkt, &plen,
                          ((uint32_t) dest_id << 16) | (1u << 8) | (FW_TCODE_WRITEB << 4),
                          hc->global_swap);
        fw_ar_append_quad(pkt, &plen,
                          ((uint32_t) src_id << 16) | (uint32_t) (offset >> 32),
                          hc->global_swap);
        fw_ar_append_quad(pkt, &plen, (uint32_t) offset, hc->global_swap);
        fw_ar_append_quad(pkt, &plen, ((uint32_t) len << 16), hc->global_swap);
        memcpy(pkt + plen, buf, len);
        if (padded > len)
            memset(pkt + plen + len, 0, padded - len);
        fw_swap_block_if_needed(hc, pkt + plen, padded);
        plen += padded;
    }

    return fw_ar_deliver(hc, 0, pkt, plen, FW_ACK_PENDING, 2) ? FW_RCODE_COMPLETE : FW_RCODE_CONFLICT;
}

void
fw_ohci_soft_reset(fw_ohci_t *hc)
{
    if (hc == NULL)
        return;

    timer_disable(&hc->bus_reset_timer);
    timer_disable(&hc->cycle_timer_cb);
    hc->bus_reset_pending = 0;

    hc->at_retries          = 0;
    hc->csr_data            = 0;
    hc->csr_compare         = 0;
    hc->csr_control         = FW_CSR_DONE;
    hc->bus_options         = (0xAu << 12) | 0x2u; /* max_rec=2048B (10), S400 (2) */
    hc->config_rom_map      = 0;
    hc->config_rom_map_next = 0;
    hc->config_rom_dirty    = 0;
    hc->posted_write_lo     = 0;
    hc->posted_write_hi     = 0;
    hc->hc_control          = FW_HC_PROGRAM_PHY_ENABLE; /* LPS=0, linkEnable=0, softReset=0 */
    hc->self_id_buf         = 0;
    hc->self_id_count       = 0;
    hc->ir_multichan_hi     = 0;
    hc->ir_multichan_lo     = 0;
    hc->int_event           = 0;
    hc->int_mask            = 0;
    hc->iso_xmit_event      = 0;
    hc->iso_xmit_mask       = 0;
    hc->iso_recv_event      = 0;
    hc->iso_recv_mask       = 0;
    hc->init_bw_avail       = 0x1333u; /* 4915 (OHCI 1.1 Table 5-15) */
    hc->init_ch_avail_hi    = 0xFFFFFFFFu;
    hc->init_ch_avail_lo    = 0xFFFFFFFFu;
    hc->fairness_ctrl       = 0;
    hc->link_control        = 0;
    hc->node_id             = (0x3FFu << FW_NODE_ID_BUS_SHIFT);
    hc->phy_control         = 0;
    hc->cycle_timer         = 0;
    hc->cycle_timer_tsc     = tsc;
    hc->async_req_filt_hi   = 0;
    hc->async_req_filt_lo   = 0;
    hc->phys_req_filt_hi    = 0;
    hc->phys_req_filt_lo    = 0;
    hc->phys_upper_bound    = 0;
    hc->guid_rom_addr       = 0;
    hc->guid_rom_reg        = 0;

    fw_reset_bm_csrs(hc);
    fw_init_phy_regs(hc);

    memset(&hc->at_req, 0, sizeof(hc->at_req));
    memset(&hc->at_resp, 0, sizeof(hc->at_resp));
    memset(&hc->ar_req, 0, sizeof(hc->ar_req));
    memset(&hc->ar_resp, 0, sizeof(hc->ar_resp));
    memset(hc->it, 0, sizeof(hc->it));
    memset(hc->ir, 0, sizeof(hc->ir));

    fw_update_irq(hc);
}

void
fw_ohci_hard_reset(fw_ohci_t *hc)
{
    if (hc == NULL)
        return;

    hc->config_rom_hdr = 0;
    hc->self_id_gen    = 0;
    hc->local_phy_id   = 0;

    fw_ohci_soft_reset(hc);

    for (int i = 0; i < fw_device_count; i++) {
        if (fw_devices[i] != NULL && fw_devices[i]->hc == hc &&
            fw_devices[i]->ops != NULL && fw_devices[i]->ops->reset != NULL)
            fw_devices[i]->ops->reset(fw_devices[i]);
    }
}

void
fw_ohci_set_irq_handler(fw_ohci_t *hc, void (*fn)(void *priv, int level), void *priv)
{
    if (hc == NULL)
        return;
    hc->set_irq  = fn;
    hc->irq_priv = priv;
}

void
fw_ohci_update_mem_mapping(fw_ohci_t *hc, uint32_t base, int enable)
{
    if (hc == NULL)
        return;

    hc->mmio_base    = base & ~(FW_OHCI_MMIO_SIZE - 1u);
    hc->mmio_enabled = enable && (hc->mmio_base != 0);

    if (hc->mmio_enabled)
        mem_mapping_set_addr(&hc->mmio_mapping, hc->mmio_base, FW_OHCI_MMIO_SIZE);
    else
        mem_mapping_disable(&hc->mmio_mapping);
}

void
fw_ohci_set_bus_master(fw_ohci_t *hc, int enable)
{
    if (hc == NULL)
        return;

    int old        = hc->bus_master;
    hc->bus_master = !!enable;

    /* OHCI 1.1 Annex A.2: clearing BusMaster kills all DMA contexts. */
    if (old && !hc->bus_master) {
        hc->at_req.ctrl  &= ~(FW_CTX_RUN | FW_CTX_ACTIVE);
        hc->at_resp.ctrl &= ~(FW_CTX_RUN | FW_CTX_ACTIVE);
        hc->ar_req.ctrl  &= ~(FW_CTX_RUN | FW_CTX_ACTIVE);
        hc->ar_resp.ctrl &= ~(FW_CTX_RUN | FW_CTX_ACTIVE);
        fw_ar_reset_state(&hc->ar_req);
        fw_ar_reset_state(&hc->ar_resp);
        for (int i = 0; i < FW_ISO_CTX_COUNT; i++) {
            hc->it[i].ctrl &= ~(FW_CTX_RUN | FW_CTX_ACTIVE);
            hc->ir[i].ctrl &= ~(FW_CTX_RUN | FW_CTX_ACTIVE);
        }
    }
}

void
fw_ohci_set_global_swap(fw_ohci_t *hc, int swap)
{
    if (hc == NULL)
        return;
    hc->global_swap = !!swap;
}

void
fw_ohci_set_phy_vendor(fw_ohci_t *hc, uint32_t oui, uint32_t product_id)
{
    if (hc == NULL)
        return;
    hc->phy_oui        = oui & 0xFFFFFFu;
    hc->phy_product_id = product_id & 0xFFFFFFu;
}

fw_ohci_t *
fw_ohci_create(uint32_t version, uint32_t vendor_id,
               uint32_t guid_hi, uint32_t guid_lo, uint8_t num_ports)
{
    fw_ohci_t *hc = (fw_ohci_t *) calloc(1, sizeof(fw_ohci_t));
    if (hc == NULL)
        return NULL;

    hc->version   = version;
    hc->vendor_id = vendor_id;
    hc->guid_hi   = guid_hi;
    hc->guid_lo   = guid_lo;
    hc->num_ports = (num_ports > FW_MAX_PORTS) ? FW_MAX_PORTS : num_ports;
    hc->phy_oui   = (guid_hi >> 8) & 0xFFFFFFu;

    /* Populate minimal GUID ROM bytes matching GUIDHi/GUIDLo (big-endian). */
    fw_put_be32(hc->guid_rom + 0, guid_hi);
    fw_put_be32(hc->guid_rom + 4, guid_lo);

    timer_add(&hc->bus_reset_timer, fw_bus_reset_timer_cb, hc, 0);
    timer_add(&hc->cycle_timer_cb, fw_cycle_timer_cb, hc, 0);
    mem_mapping_add(&hc->mmio_mapping, 0, 0,
                    fw_ohci_readb, fw_ohci_readw, fw_ohci_readl,
                    fw_ohci_writeb, fw_ohci_writew, fw_ohci_writel,
                    NULL, MEM_MAPPING_EXTERNAL, hc);

    if (fw_primary_hc == NULL) {
        fw_primary_hc = hc;
        for (int i = 0; i < fw_device_count; i++) {
            if (fw_devices[i] != NULL && fw_devices[i]->hc == NULL)
                fw_devices[i]->hc = fw_primary_hc;
        }
    }

    fw_ohci_hard_reset(hc);
    return hc;
}

void
fw_ohci_destroy(fw_ohci_t *hc)
{
    if (hc == NULL)
        return;

    timer_disable(&hc->bus_reset_timer);
    timer_disable(&hc->cycle_timer_cb);
    mem_mapping_disable(&hc->mmio_mapping);

    for (int i = 0; i < fw_device_count; i++) {
        if (fw_devices[i] != NULL && fw_devices[i]->hc == hc)
            fw_devices[i]->hc = NULL;
    }

    if (fw_primary_hc == hc)
        fw_primary_hc = NULL;

    free(hc);
}

int
fw_dev_register(fw_dev_t *dev)
{
    if (dev == NULL || fw_device_count >= FW_MAX_DEVICES)
        return 0;

    for (int i = 0; i < fw_device_count; i++) {
        if (fw_devices[i] == dev)
            return 1;
    }

    dev->attached                  = 1;
    dev->hc                        = fw_primary_hc;
    fw_devices[fw_device_count++]  = dev;

    if (fw_primary_hc != NULL && (fw_primary_hc->hc_control & FW_HC_LINK_ENABLE))
        fw_ohci_trigger_bus_reset(fw_primary_hc);

    return 1;
}

void
fw_dev_unregister(fw_dev_t *dev)
{
    if (dev == NULL)
        return;

    for (int i = 0; i < fw_device_count; i++) {
        if (fw_devices[i] == dev) {
            dev->attached = 0;
            dev->hc       = NULL;
            for (int j = i; j < fw_device_count - 1; j++)
                fw_devices[j] = fw_devices[j + 1];
            fw_devices[--fw_device_count] = NULL;

            if (fw_primary_hc != NULL && (fw_primary_hc->hc_control & FW_HC_LINK_ENABLE))
                fw_ohci_trigger_bus_reset(fw_primary_hc);
            return;
        }
    }
}

int
firewire_has_bus(int mch)
{
    return machine_has_bus(mch, MACHINE_BUS_FIREWIRE) || firewire_card_has_bus(mch);
}
