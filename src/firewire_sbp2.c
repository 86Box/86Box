/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          FireWire Mass Storage: Serial Bus Protocol 2 (SBP-2) bridge to
 *          one 86Box SCSI bus whose drives are its logical units.
 *
 *          Written from:
 *          - ANSI NCITS 325-1998, Information Technology - Serial Bus
 *            Protocol 2 (SBP-2).
 *          - IEEE Std 1212-2001, Control and Status Registers (CSR)
 *            Architecture for Microcomputer Buses.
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
#include <86box/mem.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/firewire.h>
#include <86box/plat_unused.h>

#define SBP2_MAX_LOGINS        8
#define SBP2_ROM_QUADS         256

#define SBP2_MGT_AGENT_OFFSET  0xFFFFF0010000ULL
#define SBP2_AGENT_BASE        0xFFFFF0020000ULL
#define SBP2_AGENT_STRIDE      0x40ULL

/* SBP-2 Management ORB function codes (NCITS 325-1998 Table 13). */
#define SBP2_MGT_LOGIN         0x0
#define SBP2_MGT_QUERY_LOGINS  0x1
#define SBP2_MGT_RECONNECT     0x3
#define SBP2_MGT_SET_PASSWORD  0x4
#define SBP2_MGT_LOGOUT        0x7
#define SBP2_MGT_ABORT_TASK    0xB
#define SBP2_MGT_ABORT_SET     0xC
#define SBP2_MGT_LUN_RESET     0xE
#define SBP2_MGT_TARGET_RESET  0xF

/* SBP-2 Status Block resp values. */
#define SBP2_RESP_COMPLETE     0x0
#define SBP2_RESP_TRANS_FAIL   0x1
#define SBP2_RESP_ILLEGAL_REQ  0x2
#define SBP2_RESP_VENDOR_DEP   0x3

/* SBP-2 Status Block sbp_status values. */
#define SBP2_STATUS_NO_ADD_INFO 0x00
#define SBP2_STATUS_UNSUPPORTED 0x01
#define SBP2_STATUS_UNSPEC_ERR  0x03
#define SBP2_STATUS_DUMMY_ORB   0x0B

/* SBP-2 Fetch Agent states. */
#define SBP2_STATE_RESET       0
#define SBP2_STATE_ACTIVE      1
#define SBP2_STATE_SUSPENDED   2
#define SBP2_STATE_DEAD        3

typedef struct sbp2_login_t {
    uint8_t  active;
    uint8_t  state;
    uint8_t  exclusive;
    uint16_t lun;
    uint16_t initiator_id;
    uint64_t status_fifo;
    uint64_t last_orb;
    uint8_t  unsol_status_en;
} sbp2_login_t;

typedef struct fw_sbp2_t {
    fw_dev_t     fw;
    uint8_t      bus;
    uint16_t     host_node_id;
    uint16_t     dev_node_id;
    uint32_t     rom[SBP2_ROM_QUADS];
    int          rom_quads;
    sbp2_login_t logins[SBP2_MAX_LOGINS];
} fw_sbp2_t;

static inline uint32_t
sbp2_be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) |
           ((uint32_t) p[1] << 16) |
           ((uint32_t) p[2] << 8) |
           ((uint32_t) p[3]);
}

static inline void
sbp2_put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
}

static inline void
sbp2_put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t) (v >> 8);
    p[1] = (uint8_t) v;
}

static inline uint64_t
sbp2_ptr_offset(uint32_t hi, uint32_t lo)
{
    return (((uint64_t) (hi & 0xFFFFu)) << 32) | lo;
}

static scsi_device_t *
sbp2_lun_to_sd(const fw_sbp2_t *dev, int lun)
{
    int idx = 0;

    lun &= 0x07FF;
    if (dev->bus >= SCSI_BUS_MAX || lun < 0)
        return NULL;

    for (uint8_t id = 0; id < SCSI_ID_MAX; id++) {
        scsi_device_t *sd = &scsi_devices[dev->bus][id];
        if (!scsi_device_present(sd) || sd->sc == NULL)
            continue;
        if (idx == lun)
            return sd;
        idx++;
    }

    return NULL;
}

static int
sbp2_write_text_leaf(uint32_t *dst, const char *text)
{
    int      slen  = (int) strlen(text);
    int      quads = (slen + 3) / 4;
    uint8_t *bytes;

    dst[1] = 0x00000000u; /* minimal ASCII */
    dst[2] = 0x00000000u; /* language ID: English */
    bytes  = (uint8_t *) calloc((size_t) quads * 4u, 1);
    if (bytes == NULL)
        return 0;
    memcpy(bytes, text, (size_t) slen);
    for (int i = 0; i < quads; i++)
        dst[3 + i] = sbp2_be32(bytes + i * 4);
    free(bytes);

    int body_quads = 2 + quads;
    uint16_t crc   = fw_crc16(&dst[1], body_quads);
    dst[0]         = ((uint32_t) body_quads << 16) | crc;
    return 1 + body_quads;
}

static void
sbp2_build_config_rom(fw_sbp2_t *dev)
{
    memset(dev->rom, 0, sizeof(dev->rom));

    /* Bus Info Block (quadlets 1..4). */
    dev->rom[1] = 0x31333934u;                /* "1394" */
    dev->rom[2] = 0x00FF8202u;                /* cyc_clk_acc=FF, max_rec=8 (512B), max_rom=2, spd=S400 */
    dev->rom[3] = 0x00086B00u;                /* GUID Hi (EUI-64) */
    dev->rom[4] = 0x53425032u;                /* GUID Lo ("SBP2") */
    dev->rom[0] = (0x04u << 24) | (0x04u << 16) | fw_crc16(&dev->rom[1], 4);

    /* Reserve positions for Root Directory, Vendor Leaf, Unit Directory, Model Leaf. */
    int root_idx = 5;
    int pos      = root_idx + 1 + 4; /* 4 entries in root dir */

    int vendor_leaf_idx = pos;
    pos                += sbp2_write_text_leaf(&dev->rom[vendor_leaf_idx], "86Box");

    int unit_idx = pos;
    int u_len    = 0;
    uint32_t u[32];
    memset(u, 0, sizeof(u));

    u[u_len++] = (0x12u << 24) | 0x00609Eu;   /* Unit_Spec_Id: NCITS T10 */
    u[u_len++] = (0x13u << 24) | 0x010483u;   /* Unit_Sw_Version: SBP-2 */
    u[u_len++] = (0x54u << 24) | 0x004000u;   /* Management_Agent offset (0xFFFFF0010000 - F0000000) / 4 */
    u[u_len++] = (0x3Au << 24) | 0x000A08u;   /* Unit_Characteristics: mgt_timeout=5s, ORB_size=8 quads */
    u[u_len++] = (0x38u << 24) | 0x00609Eu;   /* Command_Set_Spec_Id: NCITS T10 */
    u[u_len++] = (0x39u << 24) | 0x0104D8u;   /* Command_Set: RBC/SCSI */
    u[u_len++] = (0x3Du << 24) | 0x000002u;   /* Reconnect_Timeout: 2s */
    u[u_len++] = (0x17u << 24) | 0x000001u;   /* Model ID */
    int model_leaf_entry = u_len++;

    /* Populate Logical_Unit_Number entries for each present SCSI device. */
    int lun_count = 0;
    if (dev->bus < SCSI_BUS_MAX) {
        for (uint8_t id = 0; id < SCSI_ID_MAX; id++) {
            scsi_device_t *sd = &scsi_devices[dev->bus][id];
            if (!scsi_device_present(sd) || sd->sc == NULL)
                continue;
            uint32_t dev_type = (uint32_t) (sd->type & 0x1Fu);
            u[u_len++]        = (0x14u << 24) | (dev_type << 16) | (1u << 14) | (uint32_t) lun_count;
            lun_count++;
            if (u_len >= 30)
                break;
        }
    }
    if (lun_count == 0)
        u[u_len++] = (0x14u << 24) | (1u << 14) | 0u; /* Default ordered LUN 0 */

    int model_leaf_idx = unit_idx + 1 + u_len;
    pos                = model_leaf_idx + sbp2_write_text_leaf(&dev->rom[model_leaf_idx], "86Box SBP-2 Bridge");

    /* Patch Model Textual Leaf relative offset inside Unit Directory. */
    u[model_leaf_entry] = (0x81u << 24) | (uint32_t) (model_leaf_idx - (unit_idx + 1 + model_leaf_entry));

    for (int i = 0; i < u_len; i++)
        dev->rom[unit_idx + 1 + i] = u[i];
    dev->rom[unit_idx] = ((uint32_t) u_len << 16) | fw_crc16(&dev->rom[unit_idx + 1], u_len);

    /* Root Directory entries. */
    dev->rom[root_idx + 1] = (0x03u << 24) | 0x00086Bu; /* Vendor ID */
    dev->rom[root_idx + 2] = (0x81u << 24) | (uint32_t) (vendor_leaf_idx - (root_idx + 2));
    dev->rom[root_idx + 3] = (0x0Cu << 24) | 0x0083C0u; /* Node Capabilities */
    dev->rom[root_idx + 4] = (0xD1u << 24) | (uint32_t) (unit_idx - (root_idx + 4));
    dev->rom[root_idx]     = (0x04u << 16) | fw_crc16(&dev->rom[root_idx + 1], 4);

    dev->rom_quads = pos;
}

static void
sbp2_write_status(fw_sbp2_t *dev, const sbp2_login_t *login, uint64_t orb_offset,
                  uint8_t src, uint8_t resp, uint8_t dead, uint8_t sbp_status,
                  const uint8_t *extra, uint16_t extra_len)
{
    uint8_t  sb[32];
    uint16_t total = (uint16_t) (8u + extra_len);
    uint8_t  len_q;

    if (dev->fw.hc == NULL || login->status_fifo == 0)
        return;

    if (total > 32)
        total = 32;
    len_q = (uint8_t) ((total + 3u) / 4u);
    if (len_q < 2)
        len_q = 2;

    memset(sb, 0, sizeof(sb));
    sb[0] = (uint8_t) (((src & 0x3u) << 6) | ((resp & 0x3u) << 4) |
                       ((dead & 0x1u) << 3) | ((len_q - 1u) & 0x7u));
    sb[1] = sbp_status;
    sbp2_put_be16(sb + 2, (uint16_t) (orb_offset >> 32));
    sbp2_put_be32(sb + 4, (uint32_t) orb_offset);

    if (extra != NULL && extra_len > 0)
        memcpy(sb + 8, extra, (extra_len > 24) ? 24 : extra_len);

    fw_host_write(dev->fw.hc, dev->dev_node_id, login->status_fifo, sb, (uint16_t) (len_q * 4u));
}

static void
sbp2_handle_management_orb(fw_sbp2_t *dev, uint16_t src_id, uint64_t orb_offset)
{
    uint8_t orb[32];

    if (dev->fw.hc == NULL)
        return;

    if (fw_host_read(dev->fw.hc, dev->dev_node_id, orb_offset, orb, 32) != FW_RCODE_COMPLETE)
        return;

    uint32_t q4        = sbp2_be32(orb + 16);
    uint8_t  exclusive = (uint8_t) ((q4 >> 28) & 0x01u);
    uint8_t  reconnect = (uint8_t) ((q4 >> 20) & 0x0Fu);
    uint8_t  function  = (uint8_t) ((q4 >> 16) & 0x0Fu);
    uint16_t lun       = (uint16_t) (q4 & 0xFFFFu);
    uint64_t resp_addr = sbp2_ptr_offset(sbp2_be32(orb + 8), sbp2_be32(orb + 12));
    uint64_t sfifo     = sbp2_ptr_offset(sbp2_be32(orb + 24), sbp2_be32(orb + 28));

    sbp2_login_t tmp_login;
    memset(&tmp_login, 0, sizeof(tmp_login));
    tmp_login.status_fifo  = sfifo;
    tmp_login.initiator_id = src_id;

    switch (function) {
        case SBP2_MGT_LOGIN: {
            int slot = -1;
            for (int i = 0; i < SBP2_MAX_LOGINS; i++) {
                if (!dev->logins[i].active) {
                    slot = i;
                    break;
                }
            }
            if (slot < 0) {
                sbp2_write_status(dev, &tmp_login, orb_offset, 0,
                                  SBP2_RESP_COMPLETE, 0, SBP2_STATUS_UNSPEC_ERR, NULL, 0);
                return;
            }

            sbp2_login_t *lg  = &dev->logins[slot];
            lg->active        = 1;
            lg->state         = SBP2_STATE_RESET;
            lg->exclusive     = exclusive;
            lg->lun           = lun;
            lg->initiator_id  = src_id;
            lg->status_fifo   = sfifo;
            lg->last_orb      = 0;

            uint8_t lresp[16];
            memset(lresp, 0, sizeof(lresp));
            sbp2_put_be16(lresp + 0, 16);
            sbp2_put_be16(lresp + 2, (uint16_t) slot);
            uint64_t agent = SBP2_AGENT_BASE + (uint64_t) slot * SBP2_AGENT_STRIDE;
            sbp2_put_be32(lresp + 4, (uint32_t) (agent >> 32));
            sbp2_put_be32(lresp + 8, (uint32_t) agent);
            sbp2_put_be16(lresp + 14, reconnect ? reconnect : 0x0002u);

            if (resp_addr != 0)
                fw_host_write(dev->fw.hc, dev->dev_node_id, resp_addr, lresp, 16);

            sbp2_write_status(dev, lg, orb_offset, 0,
                              SBP2_RESP_COMPLETE, 0, SBP2_STATUS_NO_ADD_INFO, NULL, 0);
            break;
        }

        case SBP2_MGT_QUERY_LOGINS: {
            uint8_t qresp[16];
            memset(qresp, 0, sizeof(qresp));
            sbp2_put_be16(qresp + 0, 4);
            sbp2_put_be16(qresp + 2, SBP2_MAX_LOGINS);
            if (resp_addr != 0)
                fw_host_write(dev->fw.hc, dev->dev_node_id, resp_addr, qresp, 4);
            sbp2_write_status(dev, &tmp_login, orb_offset, 0,
                              SBP2_RESP_COMPLETE, 0, SBP2_STATUS_NO_ADD_INFO, NULL, 0);
            break;
        }

        case SBP2_MGT_RECONNECT: {
            uint16_t login_id = lun;
            if (login_id < SBP2_MAX_LOGINS && dev->logins[login_id].active) {
                dev->logins[login_id].initiator_id = src_id;
                dev->logins[login_id].state        = SBP2_STATE_RESET;
                sbp2_write_status(dev, &dev->logins[login_id], orb_offset, 0,
                                  SBP2_RESP_COMPLETE, 0, SBP2_STATUS_NO_ADD_INFO, NULL, 0);
            } else {
                sbp2_write_status(dev, &tmp_login, orb_offset, 0,
                                  SBP2_RESP_ILLEGAL_REQ, 0, SBP2_STATUS_UNSPEC_ERR, NULL, 0);
            }
            break;
        }

        case SBP2_MGT_LOGOUT: {
            uint16_t login_id = lun;
            if (login_id < SBP2_MAX_LOGINS && dev->logins[login_id].active) {
                sbp2_login_t saved = dev->logins[login_id];
                memset(&dev->logins[login_id], 0, sizeof(dev->logins[login_id]));
                sbp2_write_status(dev, &saved, orb_offset, 0,
                                  SBP2_RESP_COMPLETE, 0, SBP2_STATUS_NO_ADD_INFO, NULL, 0);
            } else {
                sbp2_write_status(dev, &tmp_login, orb_offset, 0,
                                  SBP2_RESP_ILLEGAL_REQ, 0, SBP2_STATUS_UNSPEC_ERR, NULL, 0);
            }
            break;
        }

        case SBP2_MGT_ABORT_TASK:
        case SBP2_MGT_ABORT_SET:
        case SBP2_MGT_LUN_RESET:
        case SBP2_MGT_TARGET_RESET:
            if (lun < SBP2_MAX_LOGINS)
                dev->logins[lun].state = SBP2_STATE_RESET;
            sbp2_write_status(dev, &tmp_login, orb_offset, 0,
                              SBP2_RESP_COMPLETE, 0, SBP2_STATUS_NO_ADD_INFO, NULL, 0);
            break;

        default:
            sbp2_write_status(dev, &tmp_login, orb_offset, 0,
                              SBP2_RESP_ILLEGAL_REQ, 0, SBP2_STATUS_UNSUPPORTED, NULL, 0);
            break;
    }
}

static void
sbp2_host_read_chunked(fw_sbp2_t *dev, uint64_t addr, uint8_t *dst, uint32_t len)
{
    uint32_t pos = 0;
    while (pos < len) {
        uint16_t chunk = (len - pos > 2048u) ? 2048u : (uint16_t) (len - pos);
        fw_host_read(dev->fw.hc, dev->dev_node_id, addr + pos, dst + pos, chunk);
        pos += chunk;
    }
}

static void
sbp2_host_write_chunked(fw_sbp2_t *dev, uint64_t addr, const uint8_t *src, uint32_t len)
{
    uint32_t pos = 0;
    while (pos < len) {
        uint16_t chunk = (len - pos > 2048u) ? 2048u : (uint16_t) (len - pos);
        fw_host_write(dev->fw.hc, dev->dev_node_id, addr + pos, src + pos, chunk);
        pos += chunk;
    }
}

static int
sbp2_read_data_from_host(fw_sbp2_t *dev, uint64_t desc_addr, uint8_t pt_present,
                         uint8_t page_size, uint16_t data_size, uint8_t *dst, uint32_t max_len)
{
    uint32_t remaining = (data_size > max_len) ? max_len : data_size;
    uint32_t pos       = 0;

    if (!pt_present) {
        if (remaining > 0)
            sbp2_host_read_chunked(dev, desc_addr, dst, remaining);
        return (int) remaining;
    }

    /* Scatter-gather page table (NCITS 325-1998 s5.1.1). */
    uint32_t entries = data_size;
    for (uint32_t i = 0; i < entries && pos < max_len; i++) {
        uint8_t ent[8];
        if (fw_host_read(dev->fw.hc, dev->dev_node_id, desc_addr + i * 8u, ent, 8) != FW_RCODE_COMPLETE)
            break;

        uint32_t seg_len;
        uint64_t seg_addr;
        if (page_size == 0) {
            /* Unrestricted page table: seg_len[15:0], seg_hi[15:0], seg_lo[31:0]. */
            seg_len  = ((uint32_t) ent[0] << 8) | ent[1];
            seg_addr = sbp2_ptr_offset(sbp2_be32(ent + 0), sbp2_be32(ent + 4));
        } else {
            /* Normalized page table (NCITS 325-1998 Table 19): page_bytes = 256 << page_size. */
            uint32_t page_bytes = 256u << page_size;
            seg_addr            = sbp2_ptr_offset(sbp2_be32(ent + 0), sbp2_be32(ent + 4));
            if (i == 0) {
                uint32_t seg_off = ((uint32_t) ent[0] << 8) | ent[1];
                seg_addr        += seg_off;
                seg_len          = (seg_off < page_bytes) ? (page_bytes - seg_off) : 0;
            } else {
                seg_len = page_bytes;
            }
        }

        if (seg_len > max_len - pos)
            seg_len = max_len - pos;
        if (seg_len > 0) {
            sbp2_host_read_chunked(dev, seg_addr, dst + pos, seg_len);
            pos += seg_len;
        }
    }

    return (int) pos;
}

static int
sbp2_write_data_to_host(fw_sbp2_t *dev, uint64_t desc_addr, uint8_t pt_present,
                        uint8_t page_size, uint16_t data_size, const uint8_t *src, uint32_t src_len)
{
    if (!pt_present) {
        uint32_t n = (data_size > src_len) ? src_len : data_size;
        if (n > 0)
            sbp2_host_write_chunked(dev, desc_addr, src, n);
        return (int) n;
    }

    uint32_t pos     = 0;
    uint32_t entries = data_size;
    for (uint32_t i = 0; i < entries && pos < src_len; i++) {
        uint8_t ent[8];
        if (fw_host_read(dev->fw.hc, dev->dev_node_id, desc_addr + i * 8u, ent, 8) != FW_RCODE_COMPLETE)
            break;

        uint32_t seg_len;
        uint64_t seg_addr;
        if (page_size == 0) {
            seg_len  = ((uint32_t) ent[0] << 8) | ent[1];
            seg_addr = sbp2_ptr_offset(sbp2_be32(ent + 0), sbp2_be32(ent + 4));
        } else {
            /* Normalized page table (NCITS 325-1998 Table 19): page_bytes = 256 << page_size. */
            uint32_t page_bytes = 256u << page_size;
            seg_addr            = sbp2_ptr_offset(sbp2_be32(ent + 0), sbp2_be32(ent + 4));
            if (i == 0) {
                uint32_t seg_off = ((uint32_t) ent[0] << 8) | ent[1];
                seg_addr        += seg_off;
                seg_len          = (seg_off < page_bytes) ? (page_bytes - seg_off) : 0;
            } else {
                seg_len = page_bytes;
            }
        }

        if (seg_len > src_len - pos)
            seg_len = src_len - pos;
        if (seg_len > 0) {
            sbp2_host_write_chunked(dev, seg_addr, src + pos, seg_len);
            pos += seg_len;
        }
    }

    return (int) pos;
}

static void
sbp2_process_orb_chain(fw_sbp2_t *dev, sbp2_login_t *login, uint64_t orb_offset)
{
    uint32_t guard = 0;

    login->state = SBP2_STATE_ACTIVE;

    while (guard++ < 128 && dev->fw.hc != NULL) {
        uint8_t orb[32];
        if (fw_host_read(dev->fw.hc, dev->dev_node_id, orb_offset, orb, 32) != FW_RCODE_COMPLETE) {
            login->state = SBP2_STATE_DEAD;
            return;
        }

        login->last_orb = orb_offset;

        uint32_t next_hi   = sbp2_be32(orb + 0);
        uint32_t next_lo   = sbp2_be32(orb + 4);
        uint32_t desc_hi   = sbp2_be32(orb + 8);
        uint32_t desc_lo   = sbp2_be32(orb + 12);
        uint32_t misc      = sbp2_be32(orb + 16);
        uint8_t  notify    = (uint8_t) ((misc >> 31) & 1u);
        uint8_t  rq_fmt    = (uint8_t) ((misc >> 29) & 3u);
        uint8_t  dir       = (uint8_t) ((misc >> 27) & 1u); /* 0=write to dev, 1=read from dev */
        uint8_t  pt_pres   = (uint8_t) ((misc >> 19) & 1u);
        uint8_t  page_size = (uint8_t) ((misc >> 16) & 7u);
        uint16_t data_size = (uint16_t) (misc & 0xFFFFu);
        uint64_t desc_addr = sbp2_ptr_offset(desc_hi, desc_lo);

        if (rq_fmt == 3u) {
            /* Dummy ORB. */
            if (notify) {
                sbp2_write_status(dev, login, orb_offset, 0,
                                  SBP2_RESP_COMPLETE, 0, SBP2_STATUS_DUMMY_ORB, NULL, 0);
            }
        } else if (rq_fmt == 0u) {
            scsi_device_t *sd = sbp2_lun_to_sd(dev, login->lun);
            if (sd == NULL) {
                uint8_t extra[8];
                memset(extra, 0, sizeof(extra));
                extra[0] = (0u << 6) | SCSI_STATUS_CHECK_CONDITION;
                extra[1] = 0x05; /* ILLEGAL REQUEST */
                extra[2] = 0x25; /* LOGICAL UNIT NOT SUPPORTED */
                sbp2_write_status(dev, login, orb_offset, 0,
                                  SBP2_RESP_COMPLETE, 0, SBP2_STATUS_NO_ADD_INFO, extra, 8);
            } else {
                uint8_t cdb[12];
                memcpy(cdb, orb + 20, 12);

                /* Clear redundant SCSI-2 LUN bits in CDB[1][7:5] when they match login->lun. */
                uint16_t unit_lun = login->lun & 0x07FFu;
                if (unit_lun != 0 && ((cdb[1] >> 5) == unit_lun))
                    cdb[1] &= 0x1Fu;

                sd->buffer_length = -1;
                scsi_device_command_phase0(sd, cdb);

                if (sd->phase == SCSI_PHASE_DATA_OUT) {
                    if (dir == 0 && sd->buffer_length > 0 &&
                        sd->sc != NULL && sd->sc->temp_buffer != NULL) {
                        uint32_t max_len = (uint32_t) sd->buffer_length;
                        if (max_len > (uint32_t) sd->sc->temp_buffer_sz)
                            max_len = (uint32_t) sd->sc->temp_buffer_sz;
                        sbp2_read_data_from_host(dev, desc_addr, pt_pres, page_size,
                                                 data_size, sd->sc->temp_buffer, max_len);
                        scsi_device_command_phase1(sd);
                    } else {
                        scsi_device_command_stop(sd);
                    }
                } else if (sd->phase == SCSI_PHASE_DATA_IN) {
                    if (dir == 1 && sd->buffer_length > 0 &&
                        sd->sc != NULL && sd->sc->temp_buffer != NULL) {
                        uint32_t send_len = (uint32_t) sd->buffer_length;
                        if (send_len > (uint32_t) sd->sc->temp_buffer_sz)
                            send_len = (uint32_t) sd->sc->temp_buffer_sz;
                        sbp2_write_data_to_host(dev, desc_addr, pt_pres, page_size,
                                                data_size, sd->sc->temp_buffer, send_len);
                        scsi_device_command_phase1(sd);
                    } else {
                        scsi_device_command_stop(sd);
                    }
                }

                if (sd->status == SCSI_STATUS_OK) {
                    if (notify) {
                        sbp2_write_status(dev, login, orb_offset, 0,
                                          SBP2_RESP_COMPLETE, 0, SBP2_STATUS_NO_ADD_INFO, NULL, 0);
                    }
                } else {
                    /* SBP-2 s5.3 & Table 22: CHECK CONDITION always delivers a status block
                       with dead=1 and halts the Fetch Agent in the dead state. */
                    uint8_t extra[16];
                    memset(extra, 0, sizeof(extra));
                    if (sd->sc != NULL && sd->sc->sense[0] != 0) {
                        extra[0] = (uint8_t) (((sd->sc->sense[0] & 0x01u) << 6) | (sd->status & 0x3Fu));
                        extra[1] = (uint8_t) ((sd->sc->sense[0] & 0x80u) |
                                              ((sd->sc->sense[2] & 0xE0u) >> 1) |
                                              (sd->sc->sense[2] & 0x0Fu));
                        extra[2]  = sd->sc->sense[12];            /* ASC */
                        extra[3]  = sd->sc->sense[13];            /* ASCQ */
                        memcpy(extra + 4, sd->sc->sense + 3, 4);  /* info */
                        memcpy(extra + 8, sd->sc->sense + 8, 4);  /* cmd_specific */
                        extra[12] = sd->sc->sense[14];            /* FRU */
                        memcpy(extra + 13, sd->sc->sense + 15, 3); /* sense_key_specific */
                    } else {
                        extra[0] = (uint8_t) (sd->status & 0x3Fu);
                    }
                    sbp2_write_status(dev, login, orb_offset, 0,
                                      SBP2_RESP_COMPLETE, 1, SBP2_STATUS_NO_ADD_INFO, extra, 16);
                    login->state = SBP2_STATE_DEAD;
                    return;
                }
            }
        }

        if (next_hi & 0x80000000u)
            break;

        orb_offset = sbp2_ptr_offset(next_hi, next_lo);
        if (orb_offset == 0)
            break;
    }

    login->state = SBP2_STATE_SUSPENDED;
}

static void
sbp2_reset(fw_dev_t *fdev)
{
    fw_sbp2_t *dev = (fw_sbp2_t *) fdev->priv;
    memset(dev->logins, 0, sizeof(dev->logins));
    sbp2_build_config_rom(dev);
}

static void
sbp2_bus_reset(fw_dev_t *fdev, UNUSED(uint8_t generation), uint16_t host_node_id, uint16_t dev_node_id)
{
    fw_sbp2_t *dev    = (fw_sbp2_t *) fdev->priv;
    dev->host_node_id = host_node_id;
    dev->dev_node_id  = dev_node_id;
    sbp2_build_config_rom(dev);
}

static int
sbp2_read_quadlet(fw_dev_t *fdev, UNUSED(uint16_t src_id), uint64_t offset, uint32_t *value)
{
    fw_sbp2_t *dev = (fw_sbp2_t *) fdev->priv;

    if (offset >= FW_CSR_CONFIG_ROM_BASE && offset < FW_CSR_CONFIG_ROM_END) {
        int q = (int) ((offset - FW_CSR_CONFIG_ROM_BASE) / 4u);
        *value = (q >= 0 && q < SBP2_ROM_QUADS) ? dev->rom[q] : 0;
        return FW_RCODE_COMPLETE;
    }

    if (offset >= SBP2_AGENT_BASE && offset < SBP2_AGENT_BASE + SBP2_MAX_LOGINS * SBP2_AGENT_STRIDE) {
        int      slot = (int) ((offset - SBP2_AGENT_BASE) / SBP2_AGENT_STRIDE);
        uint32_t reg  = (uint32_t) ((offset - SBP2_AGENT_BASE) % SBP2_AGENT_STRIDE);
        if (reg == 0x00) {
            *value = dev->logins[slot].state;
            return FW_RCODE_COMPLETE;
        }
    }

    *value = 0;
    return FW_RCODE_ADDRESS_ERROR;
}

static int
sbp2_read_block(fw_dev_t *fdev, uint16_t src_id, uint64_t offset, uint8_t *buf, uint16_t len)
{
    fw_sbp2_t *dev = (fw_sbp2_t *) fdev->priv;

    if (offset >= FW_CSR_CONFIG_ROM_BASE && offset + len <= FW_CSR_CONFIG_ROM_END) {
        for (uint16_t i = 0; i < len; i += 4) {
            int     q = (int) ((offset + i - FW_CSR_CONFIG_ROM_BASE) / 4u);
            uint8_t qb[4];
            sbp2_put_be32(qb, (q >= 0 && q < SBP2_ROM_QUADS) ? dev->rom[q] : 0);
            uint16_t n = (len - i < 4) ? (uint16_t) (len - i) : 4;
            memcpy(buf + i, qb, n);
        }
        return FW_RCODE_COMPLETE;
    }

    if (len == 4 && offset >= SBP2_AGENT_BASE) {
        uint32_t val = 0;
        int      rc  = sbp2_read_quadlet(fdev, src_id, offset, &val);
        if (rc == FW_RCODE_COMPLETE)
            sbp2_put_be32(buf, val);
        return rc;
    }

    return FW_RCODE_ADDRESS_ERROR;
}

static int
sbp2_write_quadlet(fw_dev_t *fdev, UNUSED(uint16_t src_id), uint64_t offset, uint32_t value)
{
    fw_sbp2_t *dev = (fw_sbp2_t *) fdev->priv;

    if (offset >= SBP2_AGENT_BASE && offset < SBP2_AGENT_BASE + SBP2_MAX_LOGINS * SBP2_AGENT_STRIDE) {
        int           slot  = (int) ((offset - SBP2_AGENT_BASE) / SBP2_AGENT_STRIDE);
        uint32_t      reg   = (uint32_t) ((offset - SBP2_AGENT_BASE) % SBP2_AGENT_STRIDE);
        sbp2_login_t *login = &dev->logins[slot];

        if (!login->active)
            return FW_RCODE_ADDRESS_ERROR;

        switch (reg) {
            case 0x04: /* AGENT_RESET */
                login->state    = SBP2_STATE_RESET;
                login->last_orb = 0;
                return FW_RCODE_COMPLETE;
            case 0x10: /* DOORBELL */
                if (login->state == SBP2_STATE_SUSPENDED && login->last_orb != 0 && dev->fw.hc != NULL) {
                    uint8_t next[8];
                    if (fw_host_read(dev->fw.hc, dev->dev_node_id, login->last_orb, next, 8) == FW_RCODE_COMPLETE) {
                        uint32_t nh = sbp2_be32(next);
                        uint32_t nl = sbp2_be32(next + 4);
                        if (!(nh & 0x80000000u)) {
                            uint64_t naddr = sbp2_ptr_offset(nh, nl);
                            if (naddr != 0)
                                sbp2_process_orb_chain(dev, login, naddr);
                        }
                    }
                }
                return FW_RCODE_COMPLETE;
            case 0x14: /* UNSOLICITED_STATUS_ENABLE */
                login->unsol_status_en = (uint8_t) (!!value);
                return FW_RCODE_COMPLETE;
            default:
                break;
        }
    }

    return FW_RCODE_ADDRESS_ERROR;
}

static int
sbp2_write_block(fw_dev_t *fdev, uint16_t src_id, uint64_t offset, const uint8_t *buf, uint16_t len)
{
    fw_sbp2_t *dev = (fw_sbp2_t *) fdev->priv;

    if (len == 4)
        return sbp2_write_quadlet(fdev, src_id, offset, sbp2_be32(buf));

    if (offset == SBP2_MGT_AGENT_OFFSET && len == 8) {
        uint64_t orb_addr = sbp2_ptr_offset(sbp2_be32(buf), sbp2_be32(buf + 4));
        sbp2_handle_management_orb(dev, src_id, orb_addr);
        return FW_RCODE_COMPLETE;
    }

    if (offset >= SBP2_AGENT_BASE && offset < SBP2_AGENT_BASE + SBP2_MAX_LOGINS * SBP2_AGENT_STRIDE) {
        int           slot  = (int) ((offset - SBP2_AGENT_BASE) / SBP2_AGENT_STRIDE);
        uint32_t      reg   = (uint32_t) ((offset - SBP2_AGENT_BASE) % SBP2_AGENT_STRIDE);
        sbp2_login_t *login = &dev->logins[slot];

        if (!login->active)
            return FW_RCODE_ADDRESS_ERROR;

        if (reg == 0x08 && len == 8) { /* ORB_POINTER */
            uint64_t orb_addr = sbp2_ptr_offset(sbp2_be32(buf), sbp2_be32(buf + 4));
            if (orb_addr != 0)
                sbp2_process_orb_chain(dev, login, orb_addr);
            return FW_RCODE_COMPLETE;
        }
    }

    return FW_RCODE_ADDRESS_ERROR;
}

static const fw_dev_ops_t sbp2_ops = {
    .reset         = sbp2_reset,
    .bus_reset     = sbp2_bus_reset,
    .read_quadlet  = sbp2_read_quadlet,
    .read_block    = sbp2_read_block,
    .write_quadlet = sbp2_write_quadlet,
    .write_block   = sbp2_write_block,
    .lock          = NULL
};

static void *
sbp2_init(UNUSED(const device_t *info))
{
    fw_sbp2_t *dev = (fw_sbp2_t *) calloc(1, sizeof(fw_sbp2_t));
    if (dev == NULL)
        return NULL;

    dev->bus = scsi_get_bus();
    other_scsi_present++;

    dev->fw.name  = "86Box SBP-2 Bridge";
    dev->fw.ops   = &sbp2_ops;
    dev->fw.priv  = dev;
    dev->fw.speed = 2; /* S400 */

    sbp2_build_config_rom(dev);
    fw_dev_register(&dev->fw);
    return dev;
}

static void
sbp2_close(void *priv)
{
    fw_sbp2_t *dev = (fw_sbp2_t *) priv;
    if (dev == NULL)
        return;

    fw_dev_unregister(&dev->fw);
    free(dev);
}

const device_t firewire_sbp2_device = {
    .name          = "FireWire Mass Storage (SBP-2)",
    .short_name    = "FireWire Mass Storage",
    .internal_name = "firewire_sbp2",
    .flags         = 0,
    .local         = 0,
    .init          = sbp2_init,
    .close         = sbp2_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* FireWire Mass Storage registry (mirrors usb_msd.c). */
int firewire_msd_type = 0;

static const device_t *const firewire_msd_devices[] = {
    &device_none,
    &firewire_sbp2_device,
    NULL
};

int
firewire_msd_get_ndev(void)
{
    return (int) (sizeof(firewire_msd_devices) / sizeof(firewire_msd_devices[0])) - 1;
}

const device_t *
firewire_msd_get_device(int msd)
{
    return firewire_msd_devices[msd];
}

const char *
firewire_msd_get_internal_name(int msd)
{
    return device_get_internal_name(firewire_msd_devices[msd]);
}

int
firewire_msd_get_from_internal_name(const char *s)
{
    for (int c = 0; firewire_msd_devices[c] != NULL; c++) {
        if (!strcmp(firewire_msd_devices[c]->internal_name, s))
            return c;
    }
    return 0;
}

void
firewire_msd_hard_reset(void)
{
    if (firewire_msd_type > 0 && firewire_msd_type < firewire_msd_get_ndev())
        device_add(firewire_msd_devices[firewire_msd_type]);
}
