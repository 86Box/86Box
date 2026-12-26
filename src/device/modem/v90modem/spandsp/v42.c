/*
 * SpanDSP - a series of DSP components for telephony
 *
 * v42.c
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2004, 2011 Steve Underwood
 *
 * All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License version 2.1,
 * as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/* THIS IS A WORK IN PROGRESS. IT IS NOT FINISHED. */

/*! \file */

#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <ctype.h>
#if defined(HAVE_STDBOOL_H)
#include <stdbool.h>
#else
#include "spandsp/stdbool.h"
#endif
#include <assert.h>

#include "spandsp/telephony.h"
#include "spandsp/alloc.h"
#include "spandsp/unaligned.h"
#include "spandsp/logging.h"
#include "spandsp/bit_operations.h"
#include "spandsp/async.h"
#include "spandsp/hdlc.h"
#include "spandsp/v42.h"

#include "spandsp/private/logging.h"
#include "spandsp/private/hdlc.h"
#include "spandsp/private/v42.h"

/* Detection phase timer */
#define T_400                           750
/* Acknowledgement timer - 1 second between SABME's */
#define T_401                           1000
/* Replay delay timer (optional) */
#define T_402                           1000
/* Inactivity timer (optional). No default - use 10 seconds with no packets */
#define T_403                           10000

#define LAPM_DLCI_DTE_TO_DTE            0
#define LAPM_DLCI_LAYER2_MANAGEMENT     63

#define elements(a) (sizeof(a)/sizeof((a)[0]))

/* LAPM definitions */

#define LAPM_FRAMETYPE_MASK             0x03

enum
{
    LAPM_FRAMETYPE_I = 0x00,
    LAPM_FRAMETYPE_I_ALT = 0x02,
    LAPM_FRAMETYPE_S = 0x01,
    LAPM_FRAMETYPE_U = 0x03
};

/* Supervisory headers */
enum
{
    LAPM_S_RR = 0x00,       /* cr */
    LAPM_S_RNR = 0x04,      /* cr */
    LAPM_S_REJ = 0x08,      /* cr */
    LAPM_S_SREJ = 0x0C      /* cr */
};

#define LAPM_S_PF                       0x01

/* Unnumbered headers */
enum
{
    LAPM_U_UI = 0x00,       /* cr */
    LAPM_U_DM = 0x0C,       /*  r */
    LAPM_U_DISC = 0x40,     /* c  */
    LAPM_U_UA = 0x60,       /*  r */
    LAPM_U_SABME = 0x6C,    /* c  */
    LAPM_U_FRMR = 0x84,     /*  r */
    LAPM_U_XID = 0xAC,      /* cr */
    LAPM_U_TEST = 0xE0      /* c  */
};

#define LAPM_U_PF                       0x10

/* XID sub-field definitions */
#define FI_GENERAL                      0x82
#define GI_PARAM_NEGOTIATION            0x80
#define GI_PRIVATE_NEGOTIATION          0xF0
#define GI_USER_DATA                    0xFF

/* Param negotiation (Table 11a/V.42) */
enum
{
    PI_HDLC_OPTIONAL_FUNCTIONS = 0x03,
    PI_TX_INFO_MAXSIZE = 0x05,
    PI_RX_INFO_MAXSIZE = 0x06,
    PI_TX_WINDOW_SIZE = 0x07,
    PI_RX_WINDOW_SIZE = 0x08
};

/* Private param negotiation (Table 11b/V.42) */
enum
{
    PI_PARAMETER_SET_ID = 0x00,
    PI_V42BIS_COMPRESSION_REQUEST = 0x01,
    PI_V42BIS_NUM_CODEWORDS = 0x02,
    PI_V42BIS_MAX_STRING_LENGTH = 0x03
};

#define LAPM_DLCI_DTE_TO_DTE            0
#define LAPM_DLCI_LAYER2_MANAGEMENT     63

/* Type definitions */
enum
{
    LAPM_DETECT = 0,
    LAPM_IDLE = 1,
    LAPM_ESTABLISH = 2,
    LAPM_DATA = 3,
    LAPM_RELEASE = 4,
    LAPM_SIGNAL = 5,
    LAPM_SETPARM = 6,
    LAPM_TEST = 7,
    LAPM_V42_UNSUPPORTED = 8
};

/* Prototypes */
static int lapm_connect(v42_state_t *ss);
static int lapm_disconnect(v42_state_t *s);
static void reset_lapm(v42_state_t *s);
static void lapm_hdlc_underflow(void *user_data);

static int lapm_config(v42_state_t *ss);

SPAN_DECLARE(const char *) lapm_status_to_str(int status)
{
    switch (status)
    {
    case LAPM_DETECT:
        return "LAPM_DETECT";
    case LAPM_IDLE:
        return "LAPM_IDLE";
    case LAPM_ESTABLISH:
        return "LAPM_ESTABLISH";
    case LAPM_DATA:
        return "LAPM_DATA";
    case LAPM_RELEASE:
        return "LAPM_RELEASE";
    case LAPM_SIGNAL:
        return "LAPM_SIGNAL";
    case LAPM_SETPARM:
        return "LAPM_SETPARM";
    case LAPM_TEST:
        return "LAPM_TEST";
    case LAPM_V42_UNSUPPORTED:
        return "LAPM_V42_UNSUPPORTED";
    }
    /*endswitch*/
    return "???";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v42_status_to_str(int status)
{
    switch (status)
    {
    case V42_STATUS_DETECTING:
        return "V.42 detection started";
    case V42_STATUS_DETECTION_SUCCEEDED:
        return "V.42 detection succeeded";
    case V42_STATUS_DETECTION_UNSUPPORTED:
        return "V.42 unsupported";
    case V42_STATUS_XID_NEGOTIATED:
        return "V.42 XID negotiated";
    case SIG_STATUS_LINK_CONNECTED:
    case SIG_STATUS_LINK_DISCONNECTED:
    case SIG_STATUS_LINK_ERROR:
    case SIG_STATUS_LINK_IDLE:
        return signal_status_to_str(status);
    }
    return "Unknown V.42 status";
}
/*- End of function --------------------------------------------------------*/

static void report_rx_status_change(v42_state_t *s, int status)
{
    if (s->lapm.status_handler)
        s->lapm.status_handler(s->lapm.status_user_data, status);
    else if (s->lapm.iframe_put)
        s->lapm.iframe_put(s->lapm.iframe_put_user_data, NULL, status);
}
/*- End of function --------------------------------------------------------*/

/* Report a LINK_DISCONNECTED with the reason, so a live call says which peer
   frame ended the link (2026-11-11: three Eicon calls ended exactly 60 s after
   LAPM connected, with no N400 or T401 line to say who did it).  The caller
   has already reset the LAPM state, so the state is not printed here. */
static void report_link_disconnected(v42_state_t *ss, const char *why)
{
    fprintf(stderr, "[V42] link disconnected: %s\n", why);
    report_rx_status_change(ss, SIG_STATUS_LINK_DISCONNECTED);
}
/*- End of function --------------------------------------------------------*/

static inline uint32_t pack_value(const uint8_t *buf, int len)
{
    uint32_t val;

    val = 0;
    while (len--)
    {
        val <<= 8;
        val |= *buf++;
    }
    return val;
}
/*- End of function --------------------------------------------------------*/

static inline v42_frame_t *get_next_free_ctrl_frame(lapm_state_t *s)
{
    v42_frame_t *f;
    int ctrl_put_next;

    if ((ctrl_put_next = s->ctrl_put + 1) >= V42_CTRL_FRAMES)
        ctrl_put_next = 0;
    if (ctrl_put_next == s->ctrl_get)
        return NULL;
    f = &s->ctrl_buf[s->ctrl_put];
    s->ctrl_put = ctrl_put_next;
    return f;
}
/*- End of function --------------------------------------------------------*/

static int tx_unnumbered_frame(lapm_state_t *s, uint8_t addr, uint8_t ctrl, uint8_t *info, int len)
{
    v42_frame_t *f;
    uint8_t *buf;

    if ((f = get_next_free_ctrl_frame(s)) == NULL)
        return -1;
    buf = f->buf;
    buf[0] = addr;
    buf[1] = LAPM_FRAMETYPE_U | ctrl;
    f->len = 2;
    if (info  &&  len)
    {
        memcpy(&buf[f->len], info, len);
        f->len += len;
    }
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int tx_supervisory_frame(lapm_state_t *s, uint8_t addr, uint8_t ctrl, uint8_t pf_mask)
{
    v42_frame_t *f;
    uint8_t *buf;

    if ((f = get_next_free_ctrl_frame(s)) == NULL)
        return -1;
    buf = f->buf;
    buf[0] = addr;
    buf[1] = LAPM_FRAMETYPE_S | ctrl;
    buf[2] = (s->vr << 1) | pf_mask;
    f->len = 3;
    return 0;
}
/*- End of function --------------------------------------------------------*/

/* V.42 9.2.3/9.2.4: the responder's value "shall be between the value chosen
   by the initiator and the default value, inclusive" -- the protocol default
   (128 octets, k = 15), which every entity must be able to use.  Within that,
   take the value nearest what this end was configured for. */
static int negotiate_xid_value(int ours, int offered, int def)
{
    int lo = (offered < def)  ?  offered  :  def;
    int hi = (offered < def)  ?  def  :  offered;

    if (ours < lo)
        return lo;
    /*endif*/
    if (ours > hi)
        return hi;
    /*endif*/
    return ours;
}
/*- End of function --------------------------------------------------------*/

static int clamp_xid_value(int v, int max)
{
    if (v < 1)
        return 1;
    /*endif*/
    return (v > max)  ?  max  :  v;
}
/*- End of function --------------------------------------------------------*/

/* V.44 Annex A uses GI=FF user data: no group length, runs to the FCS.
 * Cor.1/2002 7.4.1 supplies Table 10 defaults for absent parameters. */
static int parse_v44_xid(const uint8_t *p, int n, v42_v44_parameters_t *v, bool *present)
{
    *present = false;
    if (n < 5 || p[0] != 0x40 || p[1] != 3 || memcmp(p + 2, "V44", 3) != 0)
        return 0;  /* User data belonging to another parameter set. */
    *v = (v42_v44_parameters_t){0, 3, 1024, 1024, 255, 255, 3072, 3072};
    bool tx_history = false, rx_history = false;
    p += 5;
    n -= 5;
    while (n > 0)
    {
        if (n < 2 || p[1] > n - 2)
            return -1;
        int id = p[0], len = p[1];
        const uint8_t *value = p + 2;
        int *field = NULL;
        int width = 0;
        switch (id)
        {
        case 0x41: field = &v->capability; width = 1; break;
        case 0x42: field = &v->directions; width = 1; break;
        case 0x43: field = &v->tx_codewords; width = 2; break;
        case 0x44: field = &v->rx_codewords; width = 2; break;
        case 0x45: field = &v->tx_max_string; width = 1; break;
        case 0x46: field = &v->rx_max_string; width = 1; break;
        case 0x47: field = &v->tx_history; width = 2; tx_history = true; break;
        case 0x48: field = &v->rx_history; width = 2; rx_history = true; break;
        }
        if (field)
        {
            if (len != width)
                return -1;
            *field = (int)pack_value(value, len);
        }
        p += len + 2;
        n -= len + 2;
    }
    if (!tx_history) v->tx_history = 3 * v->tx_codewords;
    if (!rx_history) v->rx_history = 3 * v->rx_codewords;
    *present = true;
    return 0;
}

static bool valid_v44(const v42_v44_parameters_t *v)
{
    return v && v->capability >= 0 && v->capability <= 255
           && v->directions >= 0 && v->directions <= 3
           && v->tx_codewords >= 256 && v->tx_codewords <= 65535
           && v->rx_codewords >= 256 && v->rx_codewords <= 65535
           && v->tx_max_string >= 32 && v->tx_max_string <= 255
           && v->rx_max_string >= 32 && v->rx_max_string <= 255
           && v->tx_history >= 512 && v->tx_history <= 65535
           && v->rx_history >= 512 && v->rx_history <= 65535;
}

static int smaller_v44(int a, int b) { return a < b ? a : b; }

static int receive_xid(v42_state_t *ss, const uint8_t *frame, int len)
{
    lapm_state_t *s;
    v42_config_parameters_t config;
    const uint8_t *buf;
    uint8_t group_id;
    uint16_t group_len;
    uint32_t param_val;
    uint8_t param_id;
    uint8_t param_len;
    bool v42bis_group;
    bool v44_present = false;
    int peer_options_octets = 0;
    bool unrequested_options = false;
    bool response = len > 0 && frame[0] == ss->lapm.cmd_addr;
    v42_v44_parameters_t peer_v44 = {0};

    s = &ss->lapm;
    if (len < 3 || frame[2] != FI_GENERAL)
        return -1;
    config = ss->config;
    /* 9.2.3/9.2.4: an absent N401 or k means the default. */
    s->tx_n401 = V42_DEFAULT_N_401;
    s->rx_n401 = V42_DEFAULT_N_401;
    s->tx_window_size_k = V42_DEFAULT_WINDOW_SIZE_K;
    s->rx_window_size_k = V42_DEFAULT_WINDOW_SIZE_K;
    /* V.42bis 5.1: absent P0 means no compression. A peer request may
       select only directions supported locally; LAPM itself supplies no
       V.42bis compressor or decompressor. */
    config.comp = 0;
    config.comp_dict_size = 512;
    config.comp_max_string = 6;
    /* Skip the header octets */
    frame += 3;
    len -= 3;
    while (len > 0)
    {
        if (frame[0] == 0xFF)
        {
            if (parse_v44_xid(frame + 1, len - 1, &peer_v44, &v44_present) != 0
                || (v44_present && !valid_v44(&peer_v44)))
                return -1;
            break;
        }
        if (len < 3)
            return -1;
        group_id = frame[0];
        group_len = frame[1];
        group_len = (group_len << 8) | frame[2];
        frame += 3;
        len -= (3 + group_len);
        if (len < 0)
            return -1;
        buf = frame;
        frame += group_len;
        switch (group_id)
        {
        case GI_PARAM_NEGOTIATION:
            while (group_len > 0)
            {
                if (group_len < 2)
                    return -1;
                param_id = buf[0];
                param_len = buf[1];
                buf += 2;
                if (group_len < (2 + param_len))
                    return -1;
                group_len -= (2 + param_len);
                switch (param_id)
                {
                case PI_HDLC_OPTIONAL_FUNCTIONS:
                    if (param_len != 3 && param_len != 4)
                        return -1;
                    peer_options_octets = param_len;
                    /* Table 11a numbers bits in transmission order. We
                       request none of its optional procedures: s-SREJ (3),
                       TEST (14), extended FCS (17), or m-SREJ (24).
                       Mandatory encoding bits are ignored per Note 1. */
                    unrequested_options = (buf[0] & 0x04)
                                          || (buf[1] & 0x20)
                                          || (buf[2] & 0x81);
                    break;
                /* Table 11 Note 2: "transmit" and "receive" are each from the
                   point of view of the entity sending this XID (PI 7 from the
                   initiator, PI 8 in the response, both name the
                   initiator-to-responder direction).  So the peer's transmit
                   values govern the direction we RECEIVE, and its receive
                   values the direction we transmit.  They were applied the
                   other way round, which symmetric defaults hid: an end
                   offering 64 to send and 32 to receive was sent 64-octet
                   frames it could not take. */
                /* The initiator then uses what the responder answered as is. */
                case PI_TX_INFO_MAXSIZE:
                    param_val = pack_value(buf, param_len) >> 3;
                    s->rx_n401 = clamp_xid_value(response
                                                 ?  (int) param_val
                                                 :  negotiate_xid_value(ss->config.v42_rx_n401, (int) param_val, V42_DEFAULT_N_401),
                                                 V42_MAX_N_401);
                    break;
                case PI_RX_INFO_MAXSIZE:
                    param_val = pack_value(buf, param_len) >> 3;
                    s->tx_n401 = clamp_xid_value(response
                                                 ?  (int) param_val
                                                 :  negotiate_xid_value(ss->config.v42_tx_n401, (int) param_val, V42_DEFAULT_N_401),
                                                 V42_MAX_N_401);
                    break;
                case PI_TX_WINDOW_SIZE:
                    param_val = pack_value(buf, param_len);
                    s->rx_window_size_k = clamp_xid_value(response
                                                          ?  (int) param_val
                                                          :  negotiate_xid_value(ss->config.v42_rx_window_size_k, (int) param_val, V42_DEFAULT_WINDOW_SIZE_K),
                                                          V42_MAX_WINDOW_SIZE_K);
                    break;
                case PI_RX_WINDOW_SIZE:
                    param_val = pack_value(buf, param_len);
                    s->tx_window_size_k = clamp_xid_value(response
                                                          ?  (int) param_val
                                                          :  negotiate_xid_value(ss->config.v42_tx_window_size_k, (int) param_val, V42_DEFAULT_WINDOW_SIZE_K),
                                                          V42_MAX_WINDOW_SIZE_K);
                    break;
                default:
                    break;
                }
                buf += param_len;
            }
            break;
        case GI_PRIVATE_NEGOTIATION:
            v42bis_group = false;
            while (group_len > 0)
            {
                if (group_len < 2)
                    return -1;
                param_id = buf[0];
                param_len = buf[1];
                buf += 2;
                if (group_len < 2 + param_len)
                    return -1;
                group_len -= (2 + param_len);
                switch (param_id)
                {
                case PI_PARAMETER_SET_ID:
                    v42bis_group = param_len == 3 && memcmp(buf, "V42", 3) == 0;
                    break;
                case PI_V42BIS_COMPRESSION_REQUEST:
                    if (!v42bis_group)
                        break;
                    if (param_len != 1 || buf[0] > 3)
                        return -1;
                    config.comp = pack_value(buf, param_len) & ss->config.comp & 3;
                    break;
                case PI_V42BIS_NUM_CODEWORDS:
                    if (!v42bis_group)
                        break;
                    if (param_len != 2)
                        return -1;
                    config.comp_dict_size = pack_value(buf, param_len);
                    break;
                case PI_V42BIS_MAX_STRING_LENGTH:
                    if (!v42bis_group)
                        break;
                    if (param_len != 1)
                        return -1;
                    config.comp_max_string = pack_value(buf, param_len);
                    break;
                default:
                    break;
                }
                buf += param_len;
            }
            break;
        default:
            break;
        }
    }
    /* V.42bis 5.1: agree only supported directions and the smaller limits. */
    if (config.comp_dict_size < 512 || config.comp_dict_size > 65535
        || config.comp_max_string < 6 || config.comp_max_string > 250)
        return -1;
    if (config.comp_dict_size > ss->config.comp_dict_size)
        config.comp_dict_size = ss->config.comp_dict_size;
    if (config.comp_max_string > ss->config.comp_max_string)
        config.comp_max_string = ss->config.comp_max_string;
    /* V.42 8.10.1/8.10.2: finish parameter negotiation before establishment.
       Table 11a requires four option octets; some older peers advertise three
       and misparse our private group at four. Retry once using their encoding,
       without publishing interim parameters or initializing a compressor.
       This is wire-format compatibility, not a dictionary inference. */
    if (ss->config.xid_optional_functions_octets == 0
        && s->state == LAPM_IDLE && peer_options_octets == 3
        && s->xid_optional_functions_octets == 4)
    {
        s->xid_optional_functions_octets = 3;
        if (response && s->configuring)
            return 1;
    }
    if (response && unrequested_options)
    {
        /* V.42 clause 10 and 8.10.2: a response cannot agree to an
           optional procedure we did not request. In particular, a delayed
           reply to the earlier compatibility probe must not complete the
           new exchange. Leave T401 running for the current offer (8.10.3). */
        span_log(&ss->logging, SPAN_LOG_WARNING,
                 "XID: response agrees to unrequested optional procedures; waiting for a valid agreement\n");
        return -1;
    }
    ss->negotiated.v44_valid = v44_present && ss->config.v44_enabled;
    memset(&ss->negotiated.v44, 0, sizeof(ss->negotiated.v44));
    if (ss->negotiated.v44_valid)
    {
        /* 7.4: peer TX maps to local RX, peer RX to local TX. Cor.1/2002:
           C0.N=0 elects XID negotiation even when the peer supports EPM. */
        const v42_v44_parameters_t *local = &ss->config.v44;
        v42_v44_parameters_t *agreed = &ss->negotiated.v44;
        agreed->capability = 0;
        agreed->directions = local->directions
            & (((peer_v44.directions & 1) << 1) | ((peer_v44.directions & 2) >> 1));
        agreed->tx_codewords = smaller_v44(local->tx_codewords, peer_v44.rx_codewords);
        agreed->rx_codewords = smaller_v44(local->rx_codewords, peer_v44.tx_codewords);
        agreed->tx_max_string = smaller_v44(local->tx_max_string, peer_v44.rx_max_string);
        agreed->rx_max_string = smaller_v44(local->rx_max_string, peer_v44.tx_max_string);
        agreed->tx_history = smaller_v44(local->tx_history, peer_v44.rx_history);
        agreed->rx_history = smaller_v44(local->rx_history, peer_v44.tx_history);
        config.comp = 0;  /* At most one compression algorithm per response. */
    }
    ss->negotiated.valid = true;
    ss->negotiated.tx_n401 = s->tx_n401;
    ss->negotiated.rx_n401 = s->rx_n401;
    ss->negotiated.tx_window_size_k = s->tx_window_size_k;
    ss->negotiated.rx_window_size_k = s->rx_window_size_k;
    ss->negotiated.xid_optional_functions_octets = s->xid_optional_functions_octets;
    ss->negotiated.compression_p0 = config.comp;
    ss->negotiated.compression_p1 = config.comp_dict_size;
    ss->negotiated.compression_p2 = config.comp_max_string;
    report_rx_status_change(ss, V42_STATUS_XID_NEGOTIATED);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void transmit_xid(v42_state_t *ss, uint8_t addr)
{
    lapm_state_t *s;
    uint8_t *buf;
    int len;
    int group_len;
    v42_frame_t *f;

    s = &ss->lapm;
    if ((f = get_next_free_ctrl_frame(s)) == NULL)
        return;

    buf = f->buf;
    len = 0;

    /* Figure 11/V.42 */
    *buf++ = addr;
    *buf++ = LAPM_U_XID | LAPM_FRAMETYPE_U;
    /* Format identifier subfield */
    *buf++ = FI_GENERAL;
    len += 3;

    /* Parameter negotiation group */
    group_len = 16 + s->xid_optional_functions_octets;
    *buf++ = GI_PARAM_NEGOTIATION;
    put_net_unaligned_uint16(buf, group_len);
    buf += 2;
    len += 3;

    /* For conformance with the encoding rules in ISO/IEC 8885, the transmitter of an XID command frame shall
       set bit positions 2, 4, 8, 9, 12 and 16 to 1. (Table 11a/V.42)
       Optional bits are:
         3 Selective retransmission procedure (SREJ frame) single I frame request
        14 Loop-back test procedure (TEST frame)
        17
        Extended FCS procedure (32-bit FCS)
        24 Selective retransmission procedure (SREJ frame) multiple I frame request with span list
           capability. */
    *buf++ = PI_HDLC_OPTIONAL_FUNCTIONS;
    /* V.42 (03/2002) Table 11a Note 1 requires four octets. The older
       RasFinder 4.12 negotiated the private compression group correctly with
       three in live tests; make that compatibility deviation explicit, not default. */
    *buf++ = s->xid_optional_functions_octets;
    *buf++ = 0x8A;
    *buf++ = 0x89;
    *buf++ = 0x00;
    if (s->xid_optional_functions_octets == 4)
        *buf++ = 0x00;

    /* A command offers what this end is configured for; a response states
       what receive_xid() settled, from this end's point of view (Table 11
       Note 2) -- the initiator uses exactly those values. */
    {
        bool rsp = (addr == s->rsp_addr);
        int tx_n401 = rsp  ?  s->tx_n401  :  ss->config.v42_tx_n401;
        int rx_n401 = rsp  ?  s->rx_n401  :  ss->config.v42_rx_n401;
        int tx_k = rsp  ?  s->tx_window_size_k  :  ss->config.v42_tx_window_size_k;
        int rx_k = rsp  ?  s->rx_window_size_k  :  ss->config.v42_rx_window_size_k;

        /* Send the maximum as a number of bits, rather than octets */
        *buf++ = PI_TX_INFO_MAXSIZE;
        *buf++ = 2;
        put_net_unaligned_uint16(buf, tx_n401 << 3);
        buf += 2;

        /* Send the maximum as a number of bits, rather than octets */
        *buf++ = PI_RX_INFO_MAXSIZE;
        *buf++ = 2;
        put_net_unaligned_uint16(buf, rx_n401 << 3);
        buf += 2;

        *buf++ = PI_TX_WINDOW_SIZE;
        *buf++ = 1;
        *buf++ = (uint8_t) tx_k;

        *buf++ = PI_RX_WINDOW_SIZE;
        *buf++ = 1;
        *buf++ = (uint8_t) rx_k;
    }

    len += group_len;

    /* A command may offer V.42bis and V.44 together and the response picks at
       most one.  V.44's Annex A user data has no length and runs to the FCS,
       so it goes last.  An offer of V.44 alone (no V.42bis configured) keeps
       its V.44-only form. */
    {
        bool v44_out = (addr == s->cmd_addr && ss->config.v44_enabled)
                       || (addr == s->rsp_addr && ss->negotiated.valid && ss->negotiated.v44_valid);
        bool v42bis_out = !v44_out || (addr == s->cmd_addr && ss->config.comp != 0);

        if (v42bis_out)
        {
            /* V.42bis 5.1/Annex A: state P0 explicitly, including zero, so a
               peer's compression proposal receives an unambiguous refusal. */
            /* Private parameter negotiation group */
            group_len = 15;
            *buf++ = GI_PRIVATE_NEGOTIATION;
            put_net_unaligned_uint16(buf, group_len);
            buf += 2;
            len += 3;

            /* Private parameter for V.42 (ASCII for V42). V.42 says ".42", but V.42bis says "V42",
               and that seems to be what should be used. */
            *buf++ = PI_PARAMETER_SET_ID;
            *buf++ = 3;
            *buf++ = 'V';
            *buf++ = '4';
            *buf++ = '2';

            /* V.42bis P0
               00 Compression in neither direction (default);
               01 Negotiation initiator-responder direction only;
               10 Negotiation responder-initiator direction only;
               11 Both directions. */
            *buf++ = PI_V42BIS_COMPRESSION_REQUEST;
            *buf++ = 1;
            *buf++ = (addr == s->rsp_addr && ss->negotiated.valid)
                         ? ss->negotiated.compression_p0 : ss->config.comp;

            /* V.42bis P1 */
            *buf++ = PI_V42BIS_NUM_CODEWORDS;
            *buf++ = 2;
            put_net_unaligned_uint16(buf, (addr == s->rsp_addr && ss->negotiated.valid)
                                         ? ss->negotiated.compression_p1 : ss->config.comp_dict_size);
            buf += 2;

            /* V.42bis P2 */
            *buf++ = PI_V42BIS_MAX_STRING_LENGTH;
            *buf++ = 1;
            *buf++ = (addr == s->rsp_addr && ss->negotiated.valid)
                         ? ss->negotiated.compression_p2 : ss->config.comp_max_string;

            len += group_len;
        }

        if (v44_out)
        {
            const v42_v44_parameters_t *v = addr == s->cmd_addr
                                           ? &ss->config.v44 : &ss->negotiated.v44;
            int values[] = {v->capability, v->directions, v->tx_codewords, v->rx_codewords,
                            v->tx_max_string, v->rx_max_string, v->tx_history, v->rx_history};
            static const int widths[] = {1, 1, 2, 2, 1, 1, 2, 2};
            *buf++ = 0xFF;  /* Annex A user-data subfield has no length octets. */
            *buf++ = 0x40; *buf++ = 3;
            *buf++ = 'V'; *buf++ = '4'; *buf++ = '4';
            for (int i = 0; i < 8; i++)
            {
                *buf++ = 0x41 + i;
                *buf++ = widths[i];
                if (widths[i] == 2)
                    *buf++ = (uint8_t)(values[i] >> 8);
                *buf++ = (uint8_t)values[i];
            }
            len += 34;
        }
    }
    f->len = len;
}
/*- End of function --------------------------------------------------------*/

static int ms_to_bits(v42_state_t *s, int time)
{
    /* 64-bit: at V.90's 56000 bit/s a 32-bit product overflows above ~38 s. */
    return (int) (((int64_t) time*s->tx_bit_rate)/1000);
}
/*- End of function --------------------------------------------------------*/

/* Opt-in throughput accounting, V42_STATS=<report period in seconds>.  It
   answers one question: when this end is not sending I-frames, why not --
   window closed, far end busy, or nothing to send -- and how long an I-frame
   waits for its acknowledgement.  Time is counted in transmitted bits, i.e.
   the line clock, so it means the same thing live and offline. */
static double stats_ms(v42_state_t *ss, uint64_t bits)
{
    return (ss->tx_bit_rate > 0)  ?  1000.0*(double) bits/(double) ss->tx_bit_rate  :  0.0;
}
/*- End of function --------------------------------------------------------*/

static void stats_report(v42_state_t *ss)
{
    v42_stats_t *st;
    uint64_t period;
    double secs;

    st = &ss->stats;
    period = st->tx_bits - st->last_report;
    if (period == 0  ||  ss->tx_bit_rate <= 0)
        return;
    secs = (double) period/(double) ss->tx_bit_rate;
    fprintf(stderr,
            "[V42STAT] %s rate=%d k=%d/%d n401=%d/%d | tx I=%d (%d retx) %.0f oct/s rx I=%d %.0f oct/s RR=%d"
            " | line: I %.0f%% ctrl %.0f%% idle-window %.0f%% idle-busy %.0f%% idle-nodata %.0f%% idle-other %.0f%%"
            " | ack rtt ms n=%d avg %.0f min %.0f max %.0f outstanding<=%d"
            " | err badfcs=%d rej rx=%d tx=%d t401=%d\n",
            ss->calling_party  ?  "caller"  :  "answerer",
            ss->tx_bit_rate,
            ss->lapm.tx_window_size_k, ss->lapm.rx_window_size_k,
            ss->lapm.tx_n401, ss->lapm.rx_n401,
            st->iframes_tx, st->retransmit, st->octets_tx/secs,
            st->iframes_rx, st->octets_rx/secs, st->rr_tx,
            100.0*st->bits_iframe/period, 100.0*st->bits_ctrl/period,
            100.0*st->bits_idle_window/period, 100.0*st->bits_idle_busy/period,
            100.0*st->bits_idle_nodata/period, 100.0*st->bits_idle_other/period,
            st->rtt_n,
            (st->rtt_n)  ?  stats_ms(ss, st->rtt_sum/st->rtt_n)  :  0.0,
            (st->rtt_n)  ?  stats_ms(ss, st->rtt_min)  :  0.0,
            stats_ms(ss, st->rtt_max),
            st->outstanding_max,
            st->bad_fcs, st->rej_rx, st->rej_tx, st->t401);
    st->last_report = st->tx_bits;
    st->bits_iframe = 0;
    st->bits_ctrl = 0;
    st->bits_idle_window = 0;
    st->bits_idle_busy = 0;
    st->bits_idle_nodata = 0;
    st->bits_idle_other = 0;
    st->iframes_tx = 0;
    st->retransmit = 0;
    st->octets_tx = 0;
    st->iframes_rx = 0;
    st->octets_rx = 0;
    st->rr_tx = 0;
    st->bad_fcs = 0;
    st->rej_rx = 0;
    st->rej_tx = 0;
    st->t401 = 0;
    st->rtt_n = 0;
    st->rtt_sum = 0;
    st->rtt_min = 0;
    st->rtt_max = 0;
    st->outstanding_max = 0;
}
/*- End of function --------------------------------------------------------*/

/* V.42 9.2.1: T401 must exceed the time to send a frame and receive its
   acknowledgement, and the Recommendation leaves its value to the system.  A
   fixed 1000 ms does not: at 2400 bit/s one 128-octet I-frame takes 0.44 s,
   and its acknowledgement, piggybacked on the far end's next I-frame, comes
   ~1.3 s after it started -- so T401 fired on frames that were never lost.
   Allow three maximum-length frames at the line rate on top of the 1000 ms
   (≈ +57 ms at 56000 bit/s, +1.5 s at 2400). */
static int t401_bits(v42_state_t *s)
{
    int n401 = (s->lapm.tx_n401 > s->lapm.rx_n401)  ?  s->lapm.tx_n401  :  s->lapm.rx_n401;

    if (n401 <= 0)
        n401 = V42_DEFAULT_N_401;
    /* Address, control x2, FCS x2, flag; ~1/8 for bit stuffing */
    return ms_to_bits(s, T_401) + 3*(n401 + 6)*9;
}
/*- End of function --------------------------------------------------------*/

static void t400_expired(v42_state_t *ss)
{
    /* Give up trying to detect a V.42 capable peer. */
    ss->bit_timer = 0;
    ss->lapm.state = LAPM_V42_UNSUPPORTED;
    report_rx_status_change(ss, V42_STATUS_DETECTION_UNSUPPORTED);
}
/*- End of function --------------------------------------------------------*/

static __inline__ void t400_start(v42_state_t *s)
{
    s->bit_timer = ms_to_bits(s, (s->config.t400_ms > 0)  ?  s->config.t400_ms  :  T_400);
    s->bit_timer_func = t400_expired;
}
/*- End of function --------------------------------------------------------*/

static __inline__ void t400_stop(v42_state_t *s)
{
    s->bit_timer = 0;
}
/*- End of function --------------------------------------------------------*/

static void t401_expired(v42_state_t *ss)
{
    lapm_state_t *s;

    span_log(&ss->logging, SPAN_LOG_FLOW, "T.401 expired\n");
    ss->stats.t401++;
    s = &ss->lapm;
    if ((s->configuring && s->retry_count >= ss->config.n400)
        || s->retry_count > ss->config.n400)
    {
        s->retry_count = 0;
        if (s->configuring)
        {
            s->configuring = false;
            if (!s->xid_response_seen  &&  s->state == LAPM_IDLE)
            {
                /* V.42 8.3.2.1: the error-corrected connection is requested by SABME, and
                   8.10 makes XID a separate, optional negotiation (8.10.3: after N400
                   unanswered XIDs, notify the control function that the procedure did not
                   complete).  A peer that never answers XID at all has not mismatched
                   anything: both ends keep the LAPM defaults.  Annex III.3's release is
                   for a response that arrived and was corrupted.  So go on to SABME with
                   the defaults; V.42bis was never negotiated and stays off. */
                fprintf(stderr, "[V42] no XID response after %d attempts; establishing with SABME and LAPM defaults\n",
                        ss->config.n400);
                lapm_connect(ss);
                return;
            }
            /* V.42 8.10.3 and Annex III.3: failed XID must be reported;
               do not establish with a possibly different peer configuration. */
            s->state = LAPM_IDLE;
            report_rx_status_change(ss, SIG_STATUS_LINK_ERROR);
            return;
        }
        switch (s->state)
        {
        case LAPM_ESTABLISH:
        case LAPM_RELEASE:
            s->state = LAPM_IDLE;
            report_rx_status_change(ss, SIG_STATUS_LINK_DISCONNECTED);
            break;
        case LAPM_DATA:
            fprintf(stderr, "[V42] disconnect: T401 retries exhausted (N400 %d) vs=%d va=%d vr=%d far_busy=%d\n",
                    ss->config.n400, s->vs, s->va, s->vr, s->far_busy);
            lapm_disconnect(ss);
            break;
        }
        return ;
    }
    s->retry_count++;
    if (s->configuring)
    {
        /* V.42 8.10.2: T401 expired with no XID response.  Some older peers
           (USR's Ie030002 I-modem) silently discard a command whose HDLC
           optional-functions PL is Table 11a's four, and answer three at once,
           so a peer that has said nothing cannot teach the automatic mode its
           width.  Alternate the two on retransmission: a modern peer that only
           lost a frame still gets four every other attempt. */
        if (ss->config.xid_optional_functions_octets == 0
            &&  !s->xid_response_seen  &&  s->state == LAPM_IDLE)
        {
            s->xid_optional_functions_octets = (s->xid_optional_functions_octets == 4)  ?  3  :  4;
        }
        /*endif*/
        transmit_xid(ss, s->cmd_addr);
    }
    else
    {
        switch (s->state)
        {
        case LAPM_ESTABLISH:
            tx_unnumbered_frame(s, s->cmd_addr, LAPM_U_SABME | LAPM_U_PF, NULL, 0);
            break;
        case LAPM_RELEASE:
            tx_unnumbered_frame(s, s->cmd_addr, LAPM_U_DISC | LAPM_U_PF, NULL, 0);
            break;
        case LAPM_DATA:
            tx_supervisory_frame(s, s->cmd_addr, (s->local_busy)  ?  LAPM_S_RNR  :  LAPM_S_RR, 1);
            break;
        }
    }
    ss->bit_timer = t401_bits(ss);
    ss->bit_timer_func = t401_expired;
}
/*- End of function --------------------------------------------------------*/

static __inline__ void t401_start(v42_state_t *s)
{
    s->bit_timer = t401_bits(s);
    s->bit_timer_func = t401_expired;
    s->lapm.retry_count = 0;
}
/*- End of function --------------------------------------------------------*/

static __inline__ void t401_stop(v42_state_t *s)
{
    s->bit_timer = 0;
    s->lapm.retry_count = 0;
}
/*- End of function --------------------------------------------------------*/

static void t403_expired(v42_state_t *ss)
{
    lapm_state_t *s;

    span_log(&ss->logging, SPAN_LOG_FLOW, "T.403 expired\n");
    if (ss->lapm.state != LAPM_DATA)
        return;
    s = &ss->lapm;
    tx_supervisory_frame(s, s->cmd_addr, (ss->lapm.local_busy)  ?  LAPM_S_RNR  :  LAPM_S_RR, 1);
    t401_start(ss);
    ss->lapm.retry_count = 1;
}
/*- End of function --------------------------------------------------------*/

static __inline__ void t401_stop_t403_start(v42_state_t *s)
{
    s->bit_timer = ms_to_bits(s, T_403);
    s->bit_timer_func = t403_expired;
    s->lapm.retry_count = 0;
}
/*- End of function --------------------------------------------------------*/

static void initiate_negotiation_expired(v42_state_t *s)
{
    /* Timer service routine */
    span_log(&s->logging, SPAN_LOG_FLOW, "Start negotiation\n");
    lapm_config(s);
    lapm_hdlc_underflow(s);
}
/*- End of function --------------------------------------------------------*/

static int tx_information_frame(v42_state_t *ss)
{
    lapm_state_t *s;
    v42_frame_t *f;
    uint8_t *buf;
    int n;
    int info_put_next;

    s = &ss->lapm;
    if (s->far_busy  ||  ((s->vs - s->va) & 0x7F) >= s->tx_window_size_k)
        return false;
    if (s->info_get != s->info_put)
        return true;
    if ((info_put_next = s->info_put + 1) >= V42_INFO_FRAMES)
        info_put_next = 0;
    if (info_put_next == s->info_get  ||  info_put_next == s->info_acked)
        return false;
    f = &s->info_buf[s->info_put];
    buf = f->buf;
    if (s->iframe_get == NULL)
        return false;
    n = s->iframe_get(s->iframe_get_user_data, buf + 3, s->tx_n401);
    if (n < 0)
    {
        /* Error */
        report_rx_status_change(ss, SIG_STATUS_LINK_ERROR);
        return false;
    }
    if (n == 0)
        return false;

    f->len = n + 3;
    s->info_put = info_put_next;
    return true;
}
/*- End of function --------------------------------------------------------*/

static void tx_information_rr_rnr_response(v42_state_t *ss, const uint8_t *frame, int len)
{
    lapm_state_t *s;

    s = &ss->lapm;
    /* Respond with information frame, RR, or RNR, as appropriate */
    /* p = 1 may be used for status checking */
    if ((frame[2] & 0x1)  ||  !tx_information_frame(ss))
    {
        /* V.42 8.4.2.1/8.4.2.2: an I-frame response echoes P as F.
           An unsolicited F=1 response can be discarded by the peer. */
        tx_supervisory_frame(s, frame[0], (s->local_busy)  ?  LAPM_S_RNR  :  LAPM_S_RR, frame[2] & 0x1);
    }
}
/*- End of function --------------------------------------------------------*/

static int reject_info(lapm_state_t *s)
{
    uint8_t n;

    /* Reject all non-acked frames */
    if (s->state != LAPM_DATA)
        return 0;
    n = (s->vs - s->va) & 0x7F;
    s->vs = s->va;
    s->info_get = s->info_acked;
    return n;
}
/*- End of function --------------------------------------------------------*/

static int ack_info(v42_state_t *ss, uint8_t nr)
{
    lapm_state_t *s;
    int n;

    s = &ss->lapm;
    /* Check that NR is valid - i.e.  VA <= NR <= VS  &&  VS-VA <= k */
    if (!((((nr - s->va) & 0x7F) + ((s->vs - nr) & 0x7F)) <= s->tx_window_size_k
         &&
         ((s->vs - s->va) & 0x7F) <= s->tx_window_size_k))
    {
        fprintf(stderr, "[V42] disconnect: invalid N(R)=%d with V(A)=%d V(S)=%d k=%d\n",
                nr, s->va, s->vs, s->tx_window_size_k);
        lapm_disconnect(ss);
        return -1;
    }
    n = 0;
    while (s->va != nr  &&  s->info_acked != s->info_get)
    {
        if (ss->stats.enabled_bits)
        {
            uint64_t rtt = ss->stats.tx_bits - ss->stats.sent_at[s->va];

            ss->stats.rtt_sum += rtt;
            if (ss->stats.rtt_n == 0  ||  rtt < ss->stats.rtt_min)
                ss->stats.rtt_min = rtt;
            if (rtt > ss->stats.rtt_max)
                ss->stats.rtt_max = rtt;
            ss->stats.rtt_n++;
        }
        if (++s->info_acked >= V42_INFO_FRAMES)
            s->info_acked = 0;
        s->va = (s->va + 1) & 0x7F;
        n++;
    }
    if (n > 0  &&  s->retry_count == 0)
    {
        t401_stop_t403_start(ss);
        /* 8.4.8 */
        if (((s->vs - s->va) & 0x7F))
            t401_start(ss);
    }
    return n;
}
/*- End of function --------------------------------------------------------*/

static int valid_data_state(v42_state_t *ss)
{
    lapm_state_t *s;

    s = &ss->lapm;
    switch (s->state)
    {
    case LAPM_DETECT:
    case LAPM_IDLE:
        break;
    case LAPM_ESTABLISH:
        reset_lapm(ss);
        s->state = LAPM_DATA;
        report_rx_status_change(ss, SIG_STATUS_LINK_CONNECTED);
        return 1;
    case LAPM_DATA:
        return 1;
    case LAPM_RELEASE:
        reset_lapm(ss);
        s->state = LAPM_IDLE;
        report_rx_status_change(ss, SIG_STATUS_LINK_DISCONNECTED);
        break;
    case LAPM_SIGNAL:
    case LAPM_SETPARM:
    case LAPM_TEST:
    case LAPM_V42_UNSUPPORTED:
        break;
    }
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void confirm_peer_ready(v42_state_t *ss)
{
    if (ss->lapm.peer_ready_pending)
    {
        ss->lapm.peer_ready_pending = false;
        report_rx_status_change(ss, SIG_STATUS_LINK_CONNECTED);
    }
}

static void poll_peer_ready(v42_state_t *ss)
{
    lapm_state_t *s = &ss->lapm;

    s->peer_ready_pending = true;
    tx_supervisory_frame(s, s->cmd_addr, LAPM_S_RR, 1);
    t401_start(ss);
    s->retry_count = 1;
}

static void receive_information_frame(v42_state_t *ss, const uint8_t *frame, int len)
{
    lapm_state_t *s;

    s = &ss->lapm;
    if (!valid_data_state(ss))
        return;
    if (len > s->rx_n401 + 3)
        return;
    /* Ack I frames: NR - 1 */
    if (ack_info(ss, frame[2] >> 1) < 0)
        return;
    if (s->local_busy)
    {
        /* 8.4.7: discarded after updating V(A); P=1 is answered RNR F=1.
           A frame in sequence that is discarded here is an N(S) gap the
           clearance has to report, or the peer only resends it on T401. */
        if ((frame[1] >> 1) == s->vr)
            s->busy_discarded = true;
        if ((frame[2] & 0x1))
            tx_supervisory_frame(s, s->rsp_addr, LAPM_S_RNR, 1);
        return;
    }
    /* NS sequence error */
    if ((frame[1] >> 1) != s->vr)
    {
        if (!s->rejected)
        {
            tx_supervisory_frame(s, s->rsp_addr, LAPM_S_REJ, (frame[2] & 0x1));
            ss->stats.rej_tx++;
            s->rejected = true;
        }
        return;
    }
    s->rejected = false;

    confirm_peer_ready(ss);
    s->iframe_put(s->iframe_put_user_data, frame + 3, len - 3);
    ss->stats.iframes_rx++;
    ss->stats.octets_rx += len - 3;
    /* Increment vr */
    s->vr = (s->vr + 1) & 0x7F;
    tx_information_rr_rnr_response(ss, frame, len);
}
/*- End of function --------------------------------------------------------*/

static void rx_supervisory_cmd_frame(v42_state_t *ss, const uint8_t *frame, int len)
{
    lapm_state_t *s;

    s = &ss->lapm;
    /* If s->local_busy each RR,RNR,REJ with p=1 should be replied by RNR with f=1 (8.4.7) */
    switch (frame[1] & 0x0C)
    {
    case LAPM_S_RR:
        s->far_busy = false;
        ack_info(ss, frame[2] >> 1);
        /* If p = 1 may be used for status checking? */
        tx_information_rr_rnr_response(ss, frame, len);
        break;
    case LAPM_S_RNR:
        s->far_busy = true;
        ack_info(ss, frame[2] >> 1);
        /* V.42 8.4.6: on an RNR, "restart timer T401", and on its expiry
           poll the busy peer.  Without this an RNR that acknowledged
           everything outstanding left only T403 running, so a peer that
           cleared its busy condition without telling us (or whose RR was
           lost) was not asked again for 10 s. */
        if (s->retry_count == 0)
            t401_start(ss);
        /* If p = 1 may be used for status checking? */
        if ((frame[2] & 0x1))
            tx_supervisory_frame(s, s->rsp_addr, (s->local_busy)  ?  LAPM_S_RNR  :  LAPM_S_RR, 1);
        break;
    case LAPM_S_REJ:
        ss->stats.rej_rx++;
        s->far_busy = false;
        ack_info(ss, frame[2] >> 1);
        if (s->retry_count == 0)
        {
            t401_stop_t403_start(ss);
            reject_info(s);
        }
        tx_information_rr_rnr_response(ss, frame, len);
        break;
    case LAPM_S_SREJ:
        /* TODO: */
        return;
    default:
        return;
    }
}
/*- End of function --------------------------------------------------------*/

static void rx_supervisory_rsp_frame(v42_state_t *ss, const uint8_t *frame, int len)
{
    lapm_state_t *s;

    s = &ss->lapm;
    if (s->retry_count == 0  &&  (frame[2] & 0x1))
        return;
    /* Ack I frames <= NR - 1 */
    switch (frame[1] & 0x0C)
    {
    case LAPM_S_RR:
        s->far_busy = false;
        ack_info(ss, frame[2] >> 1);
        if (s->retry_count  &&  (frame[2] & 0x1))
        {
            reject_info(s);
            t401_stop_t403_start(ss);
        }
        break;
    case LAPM_S_RNR:
        s->far_busy = true;
        ack_info(ss, frame[2] >> 1);
        if (s->retry_count  &&  (frame[2] & 0x1))
        {
            reject_info(s);
            t401_stop_t403_start(ss);
        }
        if (s->retry_count == 0)
            t401_start(ss);
        break;
    case LAPM_S_REJ:
        ss->stats.rej_rx++;
        s->far_busy = false;
        ack_info(ss, frame[2] >> 1);
        if (s->retry_count == 0  ||  (frame[2] & 0x1))
        {
            reject_info(s);
            t401_stop_t403_start(ss);
        }
        break;
    case LAPM_S_SREJ:
        /* TODO: */
        return;
    default:
        return;
    }
    if (frame[2] == 1)  /* F=1, N(R)=0 before any I frames have been sent. */
        confirm_peer_ready(ss);
}
/*- End of function --------------------------------------------------------*/

static int rx_unnumbered_cmd_frame(v42_state_t *ss, const uint8_t *frame, int len)
{
    lapm_state_t *s;

    s = &ss->lapm;
    switch (frame[1] & 0xEC)
    {
    case LAPM_U_SABME:
        /* Discard un-acked I frames. Reset vs, vr, and va. Clear exceptions */
        reset_lapm(ss);
        /* Going to connected state */
        s->state = LAPM_DATA;
        /* Respond UA (or DM on error) */
        // fixme: why may be error and LAPM_U_DM ??
        tx_unnumbered_frame(s, s->rsp_addr, LAPM_U_UA | (frame[1] & 0x10), NULL, 0);
        if (ss->confirm_peer_ready)
        {
            /* V.42 §8.3.2.1 note 3: the peer may repeat SABME if it missed
               UA. Those repetitions reset LAPM and discard unacknowledged
               frames. Poll with RR(P=1) (§8.2.3.1) after UA and give the DTE
               the go-ahead once the peer answers or sends a valid I frame.
               An originator may use the RR in place of a lost UA (§8.3.2.1). */
            poll_peer_ready(ss);
        }
        else
        {
            t401_stop_t403_start(ss);
            report_rx_status_change(ss, SIG_STATUS_LINK_CONNECTED);
        }
        break;
    case LAPM_U_UI:
        /* Break signal */
        /* TODO: */
        break;
    case LAPM_U_DISC:
        /* Respond UA (or DM) */
        if (s->state == LAPM_IDLE)
        {
            tx_unnumbered_frame(s, s->rsp_addr, LAPM_U_DM | LAPM_U_PF, NULL, 0);
        }
        else
        {
            /* Going to disconnected state, discard unacked I frames, reset all. */
            s->state = LAPM_IDLE;
            reset_lapm(ss);
            tx_unnumbered_frame(s, s->rsp_addr, LAPM_U_UA | (frame[1] & 0x10), NULL, 0);
            t401_stop(ss);
            /* TODO: notify CF */
            report_link_disconnected(ss, "peer sent DISC (8.5.4)");
        }
        break;
    case LAPM_U_XID:
        /* Exchange general ID info */
        if (receive_xid(ss, frame, len) == 0)
            transmit_xid(ss, s->rsp_addr);
        break;
    case LAPM_U_TEST:
        /* TODO: */
        break;
    default:
        return -1;
    }
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int rx_unnumbered_rsp_frame(v42_state_t *ss, const uint8_t *frame, int len)
{
    lapm_state_t *s;

    s = &ss->lapm;
    switch (frame[1] & 0xEC)
    {
    case LAPM_U_DM:
        switch (s->state)
        {
        case LAPM_IDLE:
            /* Table 9: a DM response with F=0 in the disconnected state asks
               for the connection to be established.  This reported the link
               connected without establishing anything: the control function
               went online over a LAPM entity still in the disconnected state,
               which discarded every I frame it was then given. */
            if (!(frame[1] & 0x10)  &&  !s->configuring)
                lapm_connect(ss);
            break;
        case LAPM_ESTABLISH:
        case LAPM_RELEASE:
            if ((frame[1] & 0x10))
            {
                s->state = LAPM_IDLE;
                reset_lapm(ss);
                t401_stop(ss);
                /* TODO: notify CF */
                report_link_disconnected(ss, "peer DM answering our SABME/DISC");
            }
            break;
        case LAPM_DATA:
            if (s->retry_count  ||  !(frame[1] & 0x10))
            {
                s->state = LAPM_IDLE;
                reset_lapm(ss);
                /* TODO: notify CF */
                report_link_disconnected(ss, (frame[1] & 0x10)
                                         ? "peer DM with F=1 in data mode (retry outstanding)"
                                         : "peer DM with F=0 (unsolicited) in data mode");
            }
            break;
        default:
            break;
        }
        break;
    case LAPM_U_UI:
        /* TODO: */
        break;
    case LAPM_U_UA:
        switch (s->state)
        {
        case LAPM_ESTABLISH:
            s->state = LAPM_DATA;
            reset_lapm(ss);
            /* §8.3.2.1 completes LAPM establishment at UA. On an
               unstable retrained bearer a §8.2.3.1 poll confirms the peer
               is still in data before the local DTE can submit payload. */
            if (ss->confirm_peer_ready)
                poll_peer_ready(ss);
            else
            {
                t401_stop_t403_start(ss);
                report_rx_status_change(ss, SIG_STATUS_LINK_CONNECTED);
            }
            break;
        case LAPM_RELEASE:
            s->state = LAPM_IDLE;
            reset_lapm(ss);
            t401_stop(ss);
            report_rx_status_change(ss, SIG_STATUS_LINK_DISCONNECTED);
            break;
        default:
            /* Unsolicited UA */
            /* TODO: */
            break;
        }
        /* Clear all exceptions, busy states (self and peer) */
        /* Reset vars */
        break;
    case LAPM_U_FRMR:
        /* V.42 8.5.6: "Upon receipt of an FRMR response frame in the connected
           state, the error-correcting entity shall initiate termination"
           (8.4.9.2).  Ignoring it left both ends deaf to each other -- the
           peer that sent it discards everything until a reset -- until N400
           polls had run out, ~20 s later. */
        if (s->state == LAPM_DATA)
        {
            fprintf(stderr, "[V42] disconnect: FRMR received (8.5.6) vs=%d va=%d vr=%d\n",
                    s->vs, s->va, s->vr);
            s->state = LAPM_IDLE;
            reset_lapm(ss);
            t401_stop(ss);
            report_rx_status_change(ss, SIG_STATUS_LINK_DISCONNECTED);
        }
        break;
    case LAPM_U_XID:
        s->xid_response_seen = true;
        if (s->configuring)
        {
            int result = receive_xid(ss, frame, len);
            if (result < 0)
                break;
            if (result > 0)
            {
                span_log(&ss->logging, SPAN_LOG_FLOW,
                         "XID: peer uses three option octets; renegotiating before SABME\n");
                t401_stop(ss);
                s->retry_count = 0;
                transmit_xid(ss, s->cmd_addr);
                t401_start(ss);
                break;
            }
            s->configuring = false;
            t401_stop(ss);
            switch (s->state)
            {
            case LAPM_IDLE:
                lapm_connect(ss);
                break;
            case LAPM_DATA:
                s->local_busy = false;
                tx_supervisory_frame(s, s->cmd_addr, LAPM_S_RR, 0);
                break;
            }
        }
        break;
    default:
        break;
    }
    return 0;
}
/*- End of function --------------------------------------------------------*/

/* V42_FRAME_LOG=1: one stderr line per received or transmitted U/S frame
   (I frames are not logged).  These are a handful per call, so unlike the
   SPAN_LOG_FLOW stream it is safe on a live call -- and it is the only way to
   tell which of the several LAPM paths reported a disconnect. */
static void lapm_frame_log(const v42_state_t *ss, const char *dir, const uint8_t *frame, int len)
{
    static int enabled = -1;
    const char *kind;
    const char *name;

    if (enabled < 0)
        enabled = (getenv("V42_FRAME_LOG") != NULL  &&  getenv("V42_FRAME_LOG")[0] != '0');
    if (!enabled)
        return;
    if (frame == NULL  ||  len < 2)
    {
        /* An HDLC status change, or a fragment too short to classify.  A
           bad-FCS frame is logged whatever its type: when nothing valid
           arrives, these say whether the far end is sending at all. */
        static int shown = 0;
        static int last = 0;
        static int repeats = 0;
        if (len == last)
        {
            repeats++;
            return;
        }
        if (shown++ < 40)
            fprintf(stderr, "[V42] %s len=%d state=%d (previous status repeated %d times)\n",
                    dir, len, ss->lapm.state, repeats);
        last = len;
        repeats = 0;
        return;
    }
    if (strcmp(dir, "rx-BAD-FCS") == 0)
    {
        static int bad = 0;
        if (bad++ < 40)
            fprintf(stderr, "[V42] rx-BAD-FCS len=%d %02x %02x %02x state=%d\n",
                    len, frame[0], frame[1], (len > 2) ? frame[2] : 0, ss->lapm.state);
        return;
    }
    if ((frame[1] & 0x01) == 0)
    {
        /* I-frames only at V42_FRAME_LOG=2: one per frame is far too many
           for a live call, but offline it is the only way to see N(S). */
        static int iframes = -1;

        if (iframes < 0)
            iframes = (atoi(getenv("V42_FRAME_LOG")) >= 2);
        if (iframes)
            fprintf(stderr, "[V42] t=%.3f %s I ns=%d nr=%d p=%d len=%d state=%d vs=%d vr=%d va=%d retry=%d\n",
                    stats_ms((v42_state_t *) ss, ss->stats.tx_bits)/1000.0, dir,
                    frame[1] >> 1, frame[2] >> 1, frame[2] & 1, len,
                    ss->lapm.state, ss->lapm.vs, ss->lapm.vr, ss->lapm.va, ss->lapm.retry_count);
        return;
    }
    if ((frame[1] & 0x03) == LAPM_FRAMETYPE_S)
    {
        kind = "S";
        switch (frame[1] & 0x0C)
        {
        case 0x00: name = "RR"; break;
        case 0x04: name = "RNR"; break;
        case 0x08: name = "REJ"; break;
        default: name = "SREJ"; break;
        }
    }
    else
    {
        kind = "U";
        switch (frame[1] & 0xEC)
        {
        case LAPM_U_SABME: name = "SABME"; break;
        case LAPM_U_DM: name = "DM"; break;
        case LAPM_U_UI: name = "UI"; break;
        case LAPM_U_DISC: name = "DISC"; break;
        case LAPM_U_UA: name = "UA"; break;
        case LAPM_U_FRMR: name = "FRMR"; break;
        case LAPM_U_XID: name = "XID"; break;
        case LAPM_U_TEST: name = "TEST"; break;
        default: name = "?"; break;
        }
    }
    fprintf(stderr, "[V42] t=%.3f %s %s %-5s addr=%02x %s ctrl=%02x ctrl2=%02x len=%d state=%d vs=%d vr=%d va=%d\n",
            stats_ms((v42_state_t *) ss, ss->stats.tx_bits)/1000.0, dir, kind, name, frame[0],
            (frame[0] == ss->lapm.cmd_addr) ? "(our cmd/their rsp)" : "(their cmd/our rsp)",
            frame[1], (len > 2) ? frame[2] : 0, len,
            ss->lapm.state, ss->lapm.vs, ss->lapm.vr, ss->lapm.va);
}
/*- End of function --------------------------------------------------------*/

static void lapm_hdlc_underflow(void *user_data)
{
    lapm_state_t *s;
    v42_state_t *ss;
    v42_frame_t *f;
    v42_stats_t *st;

    ss = (v42_state_t *) user_data;
    s = &ss->lapm;
    st = &ss->stats;
    if (s->ctrl_get != s->ctrl_put)
    {
        /* Send control frame */
        f = &s->ctrl_buf[s->ctrl_get];
        if (++s->ctrl_get >= V42_CTRL_FRAMES)
            s->ctrl_get = 0;
        lapm_frame_log(ss, "tx", f->buf, f->len);
        /* Opening flag + frame + FCS, ignoring bit stuffing */
        st->bits_ctrl += 8*(f->len + 3);
        if (f->len == 3  &&  (f->buf[1] & 0x0F) == (LAPM_FRAMETYPE_S | LAPM_S_RR))
            st->rr_tx++;
    }
    else
    {
        /* V.42 8.4.8/8.5.3: no new I-frames in the timer-recovery condition
           (retry_count > 0, a poll outstanding).  The F=1 response sets V(S)
           to its N(R), so an I-frame sent after the poll would be rewound
           over -- and when the peer then acknowledged it, ack_info() saw an
           N(R) beyond V(S) and disconnected the link. */
        if (s->far_busy  ||  s->configuring  ||  s->state != LAPM_DATA
            ||  s->retry_count > 0  ||  s->peer_ready_pending)
        {
            if (s->far_busy  &&  s->state == LAPM_DATA)
                st->bits_idle_busy += 80;
            else
                st->bits_idle_other += 80;
            hdlc_tx_flags(&s->hdlc_tx, 10);
            return;
        }
        if (s->info_get == s->info_put  &&  !tx_information_frame(ss))
        {
            if (((s->vs - s->va) & 0x7F) >= s->tx_window_size_k)
                st->bits_idle_window += 80;
            else
                st->bits_idle_nodata += 80;
            hdlc_tx_flags(&s->hdlc_tx, 10);
            return;
        }
        /* Send info frame */
        f = &s->info_buf[s->info_get];
        if (++s->info_get >= V42_INFO_FRAMES)
            s->info_get = 0;

        f->buf[0] = s->cmd_addr;
        f->buf[1] = s->vs << 1;
        f->buf[2] = s->vr << 1;
        st->sent_at[s->vs] = st->tx_bits;
        st->iframes_tx++;
        st->octets_tx += f->len - 3;
        st->bits_iframe += 8*(f->len + 3);
        if (((st->next_new - s->vs) & 0x7F) != 0  &&  ((st->next_new - s->vs) & 0x7F) < 64)
            st->retransmit++;
        else
            st->next_new = (s->vs + 1) & 0x7F;
        s->vs = (s->vs + 1) & 0x7F;
        if (((s->vs - s->va) & 0x7F) > st->outstanding_max)
            st->outstanding_max = (s->vs - s->va) & 0x7F;
        /* V.42 8.4.1: transmitting an I-frame starts T401 if it is not
           already running -- and T403, the idle timer, is not T401.  This
           tested only for no timer at all, so an I-frame sent while T403 ran
           (any frame after an idle spell) went out with no T401 behind it,
           and if it was lost nothing recovered it until T403 expired 10 s
           later.  A following frame's N(S) gap (REJ) usually hid that. */
        if (ss->bit_timer == 0  ||  ss->bit_timer_func != t401_expired)
            t401_start(ss);
        /* V42_FRAME_LOG=2 logs received I-frames; log sent ones too, or a
           frame the peer never acknowledges cannot be placed in time. */
        lapm_frame_log(ss, "tx", f->buf, f->len);
    }
    hdlc_tx_frame(&s->hdlc_tx, f->buf, f->len);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) lapm_receive(void *user_data, const uint8_t *frame, int len, int ok)
{
    lapm_state_t *s;
    v42_state_t *ss;

    ss = (v42_state_t *) user_data;
    s = &ss->lapm;
    if (len < 0)
    {
        span_log(&ss->logging, SPAN_LOG_DEBUG, "V.42 rx status is %s (%d)\n", signal_status_to_str(len), len);
        lapm_frame_log(ss, signal_status_to_str(len), NULL, len);
        return;
    }
    if (!ok)
    {
        ss->stats.bad_fcs++;
        lapm_frame_log(ss, "rx-BAD-FCS", frame, len);
        return;
    }
    /* V.42 8.1.3: discard invalid frames with no action.  b) a frame that
       carries sequence numbers (I, S) needs three octets ahead of a 16-bit
       FCS and one that does not (U) two; e) the address must be DLCI 0 with
       EA set, i.e. 0x01 or 0x03.  Neither was checked, so a short frame was
       parsed from stale buffer octets, and a burst of line noise that
       happened to pass the FCS was acted on whatever its address: it is the
       address check that turns most such frames back into nothing. */
    if (len < 2  ||  (frame[0] & 0xFD) != 0x01)
        return;
    if ((frame[1] & LAPM_FRAMETYPE_MASK) != LAPM_FRAMETYPE_U  &&  len < 3)
        return;
    if ((frame[1] & LAPM_FRAMETYPE_MASK) == LAPM_FRAMETYPE_S  &&  len != 3)
        return;
    lapm_frame_log(ss, "rx", frame, len);

    switch ((frame[1] & LAPM_FRAMETYPE_MASK))
    {
    case LAPM_FRAMETYPE_I:
    case LAPM_FRAMETYPE_I_ALT:
        receive_information_frame(ss, frame, len);
        break;
    case LAPM_FRAMETYPE_S:
        if (!valid_data_state(ss))
            return;
        if (frame[0] == s->rsp_addr)
            rx_supervisory_cmd_frame(ss, frame, len);
        else
            rx_supervisory_rsp_frame(ss, frame, len);
        break;
    case LAPM_FRAMETYPE_U:
        if (frame[0] == s->rsp_addr)
            rx_unnumbered_cmd_frame(ss, frame, len);
        else
            rx_unnumbered_rsp_frame(ss, frame, len);
        break;
    }
}
/*- End of function --------------------------------------------------------*/

static int lapm_connect(v42_state_t *ss)
{
    lapm_state_t *s;

    s = &ss->lapm;
    if (s->state != LAPM_IDLE)
        return -1;

    /* Negotiate params */
    //transmit_xid(s, s->cmd_addr);

    reset_lapm(ss);
    /* Connect */
    s->state = LAPM_ESTABLISH;
    tx_unnumbered_frame(s, s->cmd_addr, LAPM_U_SABME | LAPM_U_PF, NULL, 0);
    /* Start T401 (and not T403) */
    t401_start(ss);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int lapm_disconnect(v42_state_t *ss)
{
    lapm_state_t *s;

    s = &ss->lapm;
    s->state = LAPM_RELEASE;
    tx_unnumbered_frame(s, s->cmd_addr, LAPM_U_DISC | LAPM_U_PF, NULL, 0);
    t401_start(ss);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int lapm_config(v42_state_t *ss)
{
    lapm_state_t *s;

    s = &ss->lapm;
    s->xid_response_seen = false;
    s->configuring = true;
    if (s->state == LAPM_DATA)
    {
        s->local_busy = true;
        tx_supervisory_frame(s, s->cmd_addr, LAPM_S_RNR, 1);
    }
    transmit_xid(ss, s->cmd_addr);
    t401_start(ss);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void reset_lapm(v42_state_t *ss)
{
    lapm_state_t *s;

    s = &ss->lapm;
    /* Reset the LAP.M state */
    s->local_busy = false;
    s->far_busy = false;
    s->busy_discarded = false;
    s->rejected = false;
    s->peer_ready_pending = false;
    s->vs = 0;
    s->va = 0;
    s->vr = 0;
    /* Discard any info frames still queued for transmission */
    s->info_put = 0;
    s->info_acked = 0;
    s->info_get = 0;
    /* Discard any control frames */
    s->ctrl_put = 0;
    s->ctrl_get = 0;

    /* 9.2.3/9.2.4: once XID has agreed them, the negotiated N401 and k are
       "the value used during the operation of the error-corrected
       connection".  This runs at SABME/UA, i.e. after the XID exchange, and
       used to put the configured values back over the agreed ones -- so the
       negotiation never reached the running link. */
    if (ss->negotiated.valid)
    {
        s->tx_window_size_k = (uint8_t) ss->negotiated.tx_window_size_k;
        s->rx_window_size_k = (uint8_t) ss->negotiated.rx_window_size_k;
        s->tx_n401 = (uint16_t) ss->negotiated.tx_n401;
        s->rx_n401 = (uint16_t) ss->negotiated.rx_n401;
    }
    else
    {
        s->tx_window_size_k = ss->config.v42_tx_window_size_k;
        s->rx_window_size_k = ss->config.v42_rx_window_size_k;
        s->tx_n401 = ss->config.v42_tx_n401;
        s->rx_n401 = ss->config.v42_rx_n401;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v42_stop(v42_state_t *ss)
{
    lapm_state_t *s;

    s = &ss->lapm;
    ss->bit_timer = 0;
    s->packer_process = NULL;
    lapm_disconnect(ss);
}
/*- End of function --------------------------------------------------------*/

static void restart_lapm(v42_state_t *s)
{
    if (s->calling_party)
    {
        s->bit_timer = 48*8;
        s->bit_timer_func = initiate_negotiation_expired;
    }
    else
    {
        lapm_hdlc_underflow(s);
    }
    s->lapm.packer_process = NULL;
    s->lapm.state = LAPM_IDLE;
}
/*- End of function --------------------------------------------------------*/

static void negotiation_rx_bit(v42_state_t *s, int new_bit)
{
    /* DC1 with even parity, 8-16 ones, DC1 with odd parity, 8-16 ones */
    /* uint8_t odp = "0100010001 11111111 0100010011 11111111"; */
    /* V.42 OK E , 8-16 ones, C, 8-16 ones */
    /* uint8_t adp_v42 = "0101000101  11111111  0110000101  11111111"; */
    /* V.42 disabled E, 8-16 ones, NULL, 8-16 ones */
    /* uint8_t adp_nov42 = "0101000101  11111111  0000000001  11111111"; */

    /* There may be no negotiation, so we need to process this data through the
       HDLC receiver as well */
    if (new_bit < 0)
    {
        /* Special conditions */
        span_log(&s->logging, SPAN_LOG_DEBUG, "V.42 rx status is %s (%d)\n", signal_status_to_str(new_bit), new_bit);
        return;
    }
    /*endif*/
    new_bit &= 1;
    /* V.42 8.10 makes the detection phase optional, so the far end may skip
       it and open with LAPM flags (slmodemd's V.32bis originator does).
       Flags cannot occur in ODP, ADP or V.14 idle -- none carries a run of
       exactly six ones -- so eight back-to-back flags are that peer, and
       waiting out T400 for an ODP that will never come would fall back to
       V.14 and hand its frames to the DTE as text. */
    s->neg.flag_sr = ((s->neg.flag_sr << 1) | new_bit) & 0xFF;
    if (s->neg.flag_sr == 0x7E)
    {
        s->neg.flag_run = (s->neg.flag_bits == 7)  ?  s->neg.flag_run + 1  :  1;
        s->neg.flag_bits = 0;
        if (s->neg.flag_run >= 8)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC flags during detection; far end skipped it, starting LAPM\n");
            t400_stop(s);
            s->lapm.state = LAPM_IDLE;
            report_rx_status_change(s, V42_STATUS_DETECTION_SUCCEEDED);
            restart_lapm(s);
            return;
        }
        /*endif*/
    }
    else if (++s->neg.flag_bits > 7)
    {
        s->neg.flag_run = 0;
    }
    /*endif*/
    s->neg.rxstream = (s->neg.rxstream << 1) | new_bit;
    switch (s->neg.rx_negotiation_step)
    {
    case 0:
        /* Look for some ones */
        if (new_bit)
            break;
        /*endif*/
        s->neg.rx_negotiation_step = 1;
        s->neg.rxbits = 0;
        s->neg.rxstream = ~1;
        s->neg.rxoks = 0;
        break;
    case 1:
        /* Look for the first character */
        if (++s->neg.rxbits < 9)
            break;
        /*endif*/
        s->neg.rxstream &= 0x3FF;
        if (s->calling_party  &&  s->neg.rxstream == 0x145)
        {
            s->neg.rx_negotiation_step++;
        }
        else if (!s->calling_party  &&  s->neg.rxstream == 0x111)
        {
            s->neg.rx_negotiation_step++;
        }
        else
        {
            s->neg.rx_negotiation_step = 0;
        }
        /*endif*/
        s->neg.rxbits = 0;
        s->neg.rxstream = ~0;
        break;
    case 2:
        /* The ones between the characters.  7.2.1.2 sends 8 to 16, but
           7.2.1.3 (ODP) and 7.2.1.2 (ADP) judge only the characters: "four
           DC1s of alternating parity" / "the characters from at least two
           adjacent ADPs".  The Intel 537EP sends its two DC1s back to back
           and then ~600 ones, so the spacing must not be a criterion. */
        s->neg.rxbits++;
        if (new_bit)
            break;
        /*endif*/
        s->neg.rx_negotiation_step++;
        s->neg.rxbits = 0;
        s->neg.rxstream = ~1;
        break;
    case 3:
        /* Look for the second character */
        if (++s->neg.rxbits < 9)
            break;
        /*endif*/
        s->neg.rxstream &= 0x3FF;
        if (s->calling_party  &&  s->neg.rxstream == 0x185)
        {
            s->neg.rx_negotiation_step++;
        }
        else if (s->calling_party  &&  s->neg.rxstream == 0x001)
        {
            s->neg.rx_negotiation_step++;
        }
        else if (!s->calling_party  &&  s->neg.rxstream == 0x113)
        {
            s->neg.rx_negotiation_step++;
        }
        else
        {
            s->neg.rx_negotiation_step = 0;
        }
        /*endif*/
        s->neg.rxbits = 0;
        s->neg.rxstream = ~0;
        break;
    case 4:
        /* The ones after the second character: any number (see case 2). */
        s->neg.rxbits++;
        if (new_bit)
            break;
        /*endif*/
        if (++s->neg.rxoks >= 2)
        {
            /* HIT - we have found the "V.42 supported" pattern. */
            s->neg.rx_negotiation_step++;
            if (s->calling_party)
            {
                t400_stop(s);
                s->lapm.state = LAPM_IDLE;
                report_rx_status_change(s, V42_STATUS_DETECTION_SUCCEEDED);
                restart_lapm(s);
            }
            else
            {
                s->neg.odp_seen = true;
            }
            /*endif*/
            break;
        }
        /*endif*/
        s->neg.rx_negotiation_step = 1;
        s->neg.rxbits = 0;
        s->neg.rxstream = ~1;
        break;
    case 5:
        /* Parked */
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static int v42_support_negotiation_tx_bit(v42_state_t *s)
{
    int bit;

    if (s->calling_party)
    {
        if (s->neg.txbits <= 0)
        {
            s->neg.txstream = 0x3FE22;
            s->neg.txbits = 36;
        }
        else if (s->neg.txbits == 18)
        {
            s->neg.txstream = 0x3FF22;
        }
        /*endif*/
        bit = s->neg.txstream & 1;
        s->neg.txstream >>= 1;
        s->neg.txbits--;
    }
    else
    {
        if (s->neg.odp_seen  &&  s->neg.txadps < 10)
        {
            if (s->neg.txbits <= 0)
            {
                if (++s->neg.txadps >= 10)
                {
                    t400_stop(s);
                    s->lapm.state = LAPM_IDLE;
                    report_rx_status_change(s, V42_STATUS_DETECTION_SUCCEEDED);
                    s->neg.txstream = 1;
                    restart_lapm(s);
                }
                else
                {
                    s->neg.txstream = 0x3FE8A;
                    s->neg.txbits = 36;
                }
                /*endif*/
            }
            else if (s->neg.txbits == 18)
            {
                s->neg.txstream = 0x3FE86;
            }
            /*endif*/
            bit = s->neg.txstream & 1;
            s->neg.txstream >>= 1;
            s->neg.txbits--;
        }
        else
        {
            bit = 1;
        }
        /*endif*/
    }
    /*endif*/
    return bit;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v42_rx_bit(void *user_data, int bit)
{
    v42_state_t *s;

    s = (v42_state_t *) user_data;
    if (s->suspended)
        return;
    if (s->lapm.state == LAPM_DETECT)
        negotiation_rx_bit(s, bit);
    else
        hdlc_rx_put_bit(&s->lapm.hdlc_rx, bit);
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_tx_bit(void *user_data)
{
    v42_state_t *s;
    int bit;

    s = (v42_state_t *) user_data;
    if (s->suspended)
        return 1;
    s->stats.tx_bits++;
    if (s->stats.enabled_bits
        &&
        s->tx_bit_rate > 0
        &&
        s->stats.tx_bits - s->stats.last_report >= (uint64_t) s->stats.enabled_bits*(uint64_t) s->tx_bit_rate)
    {
        stats_report(s);
    }
    if (s->bit_timer  &&  (--s->bit_timer) <= 0)
    {
        s->bit_timer = 0;
        s->bit_timer_func(s);
    }
    if (s->lapm.state == LAPM_DETECT)
        bit = v42_support_negotiation_tx_bit(s);
    else
        bit = hdlc_tx_get_bit(&s->lapm.hdlc_tx);
    /*endif*/
    return bit;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v42_suspend(v42_state_t *s)
{
    if (s == NULL  ||  s->suspended)
        return;
    s->suspended = true;
    s->suspended_timer_active = (s->bit_timer > 0);
    s->suspended_timer_ms = (s->bit_timer > 0  &&  s->tx_bit_rate > 0)
                          ?  (int) (((int64_t) s->bit_timer*1000)/s->tx_bit_rate)
                          :  0;
    span_log(&s->logging, SPAN_LOG_FLOW, "Suspended (V.92 9.10.3), timer %d ms left\n", s->suspended_timer_ms);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v42_resume(v42_state_t *s, int bit_rate)
{
    lapm_state_t *l;

    if (s == NULL  ||  !s->suspended)
        return;
    s->suspended = false;
    if (bit_rate > 0)
        s->tx_bit_rate = bit_rate;
    l = &s->lapm;
    if (l->state != LAPM_DETECT)
    {
        /* Whatever frame was on the line when it went on hold is gone. */
        hdlc_rx_restart(&l->hdlc_rx);
        hdlc_tx_restart(&l->hdlc_tx);
        hdlc_tx_flags(&l->hdlc_tx, 10);
    }
    if (s->suspended_timer_active)
    {
        s->bit_timer = ms_to_bits(s, s->suspended_timer_ms);
        if (s->bit_timer < 1)
            s->bit_timer = 1;
    }
    if (l->state == LAPM_DATA  &&  !l->configuring  &&  l->retry_count == 0  &&  l->vs != l->va)
    {
        /* An I-frame, or its acknowledgement, may have been the frame cut
           off.  Checkpoint now, exactly as T403 expiry does (V.42 8.4.8). */
        tx_supervisory_frame(l, l->cmd_addr, (l->local_busy)  ?  LAPM_S_RNR  :  LAPM_S_RR, 1);
        s->bit_timer = t401_bits(s);
        s->bit_timer_func = t401_expired;
        l->retry_count = 1;
    }
    span_log(&s->logging, SPAN_LOG_FLOW, "Resumed (V.92 9.10.3) at %d bit/s\n", s->tx_bit_rate);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(bool) v42_is_suspended(const v42_state_t *s)
{
    return s != NULL  &&  s->suspended;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_set_bit_rate(v42_state_t *s, int bit_rate)
{
    if (s == NULL  ||  bit_rate <= 0)
        return -1;
    /* V.42 §9.2.1 and §9.2.6 specify timer durations, but the running
       countdown is in transmit bits. Preserve its duration over a rate
       change (e.g. V.34 §11.6). */
    if (s->bit_timer > 0  &&  s->tx_bit_rate > 0  &&  bit_rate != s->tx_bit_rate)
        s->bit_timer = (int) (((int64_t) s->bit_timer*bit_rate + s->tx_bit_rate - 1)/s->tx_bit_rate);
    s->tx_bit_rate = bit_rate;
    return 0;
}
/*- End of function --------------------------------------------------------*/

/* V.42 9.1.1: T400 defaults to 750 ms and "implementations may provide a
   mechanism for the user to set a value different from the default". */
/* V.42 7.2.1.3: the answerer's T400 runs "after establishment of the
   physical connection".  A V.90 digital modem starts transmitting data some
   time before its upstream receiver delivers the first data bit, so the
   application restarts T400 when that bit arrives.  No effect outside the
   detection phase. */
SPAN_DECLARE(void) v42_restart_t400(v42_state_t *s)
{
    if (s  &&  s->lapm.state == LAPM_DETECT  &&  s->bit_timer_func == t400_expired)
        t400_start(s);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_set_t400(v42_state_t *s, int t400_ms){ if(!s||t400_ms<0||t400_ms>60000) return -1; s->config.t400_ms=t400_ms; return 0; }
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_set_n400(v42_state_t *s, int n400)
{
    if (!s || n400 < 1 || n400 > 1000)
        return -1;
    s->config.n400 = (uint16_t) n400;
    return 0;
}

SPAN_DECLARE(int) v42_set_xid_optional_functions_octets(v42_state_t *s, int octets)
{
    if (!s || (octets != 0 && octets != 3 && octets != 4))
        return -1;
    s->config.xid_optional_functions_octets = octets;
    return 0;
}

SPAN_DECLARE(int) v42_set_link_parameters(v42_state_t *s, int tx_k, int rx_k,
                                          int tx_n401, int rx_n401)
{
    if (!s
        ||
        tx_k < 1  ||  tx_k > V42_MAX_WINDOW_SIZE_K  ||  rx_k < 1  ||  rx_k > V42_MAX_WINDOW_SIZE_K
        ||
        tx_n401 < 1  ||  tx_n401 > V42_MAX_N_401  ||  rx_n401 < 1  ||  rx_n401 > V42_MAX_N_401)
    {
        return -1;
    }
    /*endif*/
    s->config.v42_tx_window_size_k = (uint8_t) tx_k;
    s->config.v42_rx_window_size_k = (uint8_t) rx_k;
    s->config.v42_tx_n401 = (uint16_t) tx_n401;
    s->config.v42_rx_n401 = (uint16_t) rx_n401;
    /* reset_lapm() copied the old configuration when the context was set up;
       until XID agrees on something, the link runs on what is offered. */
    s->lapm.tx_window_size_k = (uint8_t) tx_k;
    s->lapm.rx_window_size_k = (uint8_t) rx_k;
    s->lapm.tx_n401 = (uint16_t) tx_n401;
    s->lapm.rx_n401 = (uint16_t) rx_n401;
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_get_bit_rate(const v42_state_t *s)
{
    return (s != NULL)  ?  s->tx_bit_rate  :  0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_set_compression(v42_state_t *s, int p0, int p1, int p2)
{
    if (!s || p0 < 0 || p0 > 3 || p1 < 512 || p1 > 65535 || p2 < 6 || p2 > 250)
        return -1;
    s->config.v44_enabled = false;
    s->config.comp = p0;
    s->config.comp_dict_size = p1;
    s->config.comp_max_string = p2;
    return 0;
}

SPAN_DECLARE(int) v42_set_v44(v42_state_t *s, const v42_v44_parameters_t *p)
{
    if (!s || !valid_v44(p) || p->capability != 0)
        return -1;
    s->config.comp = 0;
    s->config.v44_enabled = true;
    s->config.v44 = *p;
    return 0;
}

SPAN_DECLARE(int) v42_offer_v44(v42_state_t *s, const v42_v44_parameters_t *p)
{
    if (!s || !valid_v44(p) || p->capability != 0)
        return -1;
    s->config.v44_enabled = true;
    s->config.v44 = *p;
    return 0;
}

SPAN_DECLARE(int) v42_get_negotiated_parameters(const v42_state_t *s,
                                                v42_negotiated_parameters_t *out)
{
    if (s == NULL  ||  out == NULL  ||  !s->negotiated.valid)
        return -1;
    *out = s->negotiated;
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(bool) v42_set_local_busy_status(v42_state_t *s, bool busy)
{
    lapm_state_t *l;
    bool previous_busy;

    l = &s->lapm;
    previous_busy = l->local_busy;
    /* An XID exchange inside the connected state owns the busy condition
       (lapm_config) and clears it on the response. */
    if (l->configuring)
        return previous_busy;
    l->local_busy = busy;
    if (busy == previous_busy  ||  l->state != LAPM_DATA)
        return previous_busy;
    if (busy)
    {
        /* V.42 8.4.7: "shall transmit an RNR frame at the earliest
           opportunity".  This only set the flag, so the peer went on sending
           I frames that were discarded unseen until its own T401 poll drew
           an RNR -- a frame window of retransmission per busy spell. */
        l->busy_discarded = false;
        tx_supervisory_frame(l, l->rsp_addr, LAPM_S_RNR, 0);
    }
    else
    {
        /* 8.4.7: clearance is an RR, or an REJ with N(R) = V(R) if an N(S)
           sequence error (here, a frame discarded while busy) has not been
           reported.  Without it the peer stayed in its peer-busy condition
           until it next polled, ~T401 per busy spell. */
        if (l->busy_discarded  &&  !l->rejected)
            s->stats.rej_tx++;
        tx_supervisory_frame(l, l->rsp_addr, (l->busy_discarded  &&  !l->rejected)  ?  LAPM_S_REJ  :  LAPM_S_RR, 0);
        if (l->busy_discarded)
            l->rejected = true;
        l->busy_discarded = false;
    }
    return previous_busy;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(bool) v42_get_far_busy_status(v42_state_t *s)
{
    return s->lapm.far_busy;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(logging_state_t *) v42_get_logging_state(v42_state_t *s)
{
    return &s->logging;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v42_set_status_callback(v42_state_t *s, span_modem_status_func_t status_handler, void *user_data)
{
    s->lapm.status_handler = status_handler;
    s->lapm.status_user_data = user_data;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v42_require_peer_confirmation(v42_state_t *s)
{
    s->confirm_peer_ready = true;
}

SPAN_DECLARE(void) v42_restart(v42_state_t *s)
{
    /* 86Box: begin with three octets, not four. The PCTel driver in Windows XP
       takes this parameter to be three octets long whatever its length says,
       and any more in a command makes it loop forever on the parameters after
       it. Four octets are still tried if there is no response. */
    s->lapm.xid_optional_functions_octets = s->config.xid_optional_functions_octets
                                           ? s->config.xid_optional_functions_octets : 3;
    memset(&s->negotiated, 0, sizeof(s->negotiated));
    s->suspended = false;
    s->suspended_timer_active = false;
    hdlc_tx_init(&s->lapm.hdlc_tx, false, 1, true, lapm_hdlc_underflow, s);
    hdlc_rx_init(&s->lapm.hdlc_rx, false, false, 1, lapm_receive, s);

    if (s->detect)
    {
        /* We need to do the V.42 support detection sequence */
        s->neg.txstream = ~0;
        s->neg.txbits = 0;
        s->neg.rxstream = ~0;
        s->neg.rxbits = 0;
        s->neg.rxoks = 0;
        s->neg.txadps = 0;
        s->neg.rx_negotiation_step = 0;
        s->neg.odp_seen = false;
        s->neg.flag_sr = 0;
        s->neg.flag_bits = 0;
        s->neg.flag_run = 0;
        t400_start(s);
        s->lapm.state = LAPM_DETECT;
        report_rx_status_change(s, V42_STATUS_DETECTING);
    }
    else
    {
        /* Go directly to LAP.M mode */
        s->lapm.state = LAPM_IDLE;
        restart_lapm(s);
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(v42_state_t *) v42_init(v42_state_t *ss,
                                     bool calling_party,
                                     bool detect,
                                     span_get_msg_func_t iframe_get,
                                     span_put_msg_func_t iframe_put,
                                     void *user_data)
{
    lapm_state_t *s;

    if (ss == NULL)
    {
        if ((ss = (v42_state_t *) span_alloc(sizeof(*ss))) == NULL)
            return NULL;
    }
    memset(ss, 0, sizeof(*ss));
    {
        const char *v = getenv("V42_STATS");

        if (v  &&  *v)
            ss->stats.enabled_bits = (atoi(v) > 0)  ?  atoi(v)  :  5;
    }

    s = &ss->lapm;
    ss->calling_party = calling_party;
    ss->detect = detect;
    s->iframe_get = iframe_get;
    s->iframe_get_user_data = user_data;
    s->iframe_put = iframe_put;
    s->iframe_put_user_data = user_data;

    s->state = (ss->detect)  ?  LAPM_DETECT  :  LAPM_IDLE;
    s->local_busy = false;
    s->far_busy = false;

    /* The address octet is:
        Data link connection identifier (0)
        Command/response (0 if answerer, 1 if originator)
        Extended address (1) */
    s->cmd_addr = (LAPM_DLCI_DTE_TO_DTE << 2) | ((ss->calling_party)  ?  0x02  :  0x00) | 0x01;
    s->rsp_addr = (LAPM_DLCI_DTE_TO_DTE << 2) | ((ss->calling_party)  ?  0x00  :  0x02) | 0x01;

    /* Set default values for the LAP.M parameters. These can be modified later. */
    ss->config.v42_tx_window_size_k = V42_DEFAULT_WINDOW_SIZE_K;
    ss->config.v42_rx_window_size_k = V42_DEFAULT_WINDOW_SIZE_K;
    ss->config.v42_tx_n401 = V42_DEFAULT_N_401;
    ss->config.v42_rx_n401 = V42_DEFAULT_N_401;
    ss->config.xid_optional_functions_octets = 0;
    ss->config.n400 = V42_DEFAULT_N_400;

    /* V.42bis 5.1/Annex A: compression is optional and defaults to P0=0.
       This LAPM API carries uncompressed application bytes and has no
       attached V.42bis codec, so do not request compressed traffic. */
    ss->config.comp = 0;
    ss->config.comp_dict_size = 512;
    ss->config.comp_max_string = 6;

    ss->tx_bit_rate = 28800;

    reset_lapm(ss);

    span_log_init(&ss->logging, SPAN_LOG_NONE, NULL);
    span_log_set_protocol(&ss->logging, "V.42");
    return ss;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_release(v42_state_t *s)
{
    reset_lapm(s);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v42_free(v42_state_t *s)
{
    v42_release(s);
    span_free(s);
    return 0;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
