/*
 * SpanDSP - a series of DSP components for telephony
 *
 * private/v42.h
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2003, 2011 Steve Underwood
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

#if !defined(_SPANDSP_PRIVATE_V42_H_)
#define _SPANDSP_PRIVATE_V42_H_

/*! Max retries (9.2.2) */
#define V42_DEFAULT_N_400               5
/*! Default for max octets in an information field (9.2.3) */
#define V42_DEFAULT_N_401               128
/*! Maximum supported value for max octets in an information field */
#define V42_MAX_N_401                   128
/*! Default window size (k) (9.2.4) */
#define V42_DEFAULT_WINDOW_SIZE_K       15
/*! Maximum supported window size (k) */
#define V42_MAX_WINDOW_SIZE_K           15

/*! The number of info frames to allocate */
#define V42_INFO_FRAMES                 (V42_MAX_WINDOW_SIZE_K + 1)
/*! The number of control frames to allocate */
#define V42_CTRL_FRAMES                 8

typedef struct
{
    /* V.42 LAP.M parameters */
    uint8_t v42_tx_window_size_k;
    uint8_t v42_rx_window_size_k;
    uint16_t v42_tx_n401;
    uint16_t v42_rx_n401;
    uint8_t xid_optional_functions_octets;
    /*! V.42 9.2.2 N400: maximum retransmissions of a procedure that needs a
        response.  "No default value is specified ... minimum value of 1." */
    uint16_t n400;
    /*! T400 in ms (V.42 9.1.1); 0 means the 750 ms default. */
    int t400_ms;

    /* V.42bis compressor parameters */
    uint8_t comp;
    int comp_dict_size;
    int comp_max_string;
    bool v44_enabled;
    v42_v44_parameters_t v44;
} v42_config_parameters_t;

typedef struct frame_s
{
    int len;
    uint8_t buf[4 + V42_MAX_N_401];
} v42_frame_t;

/*!
    LAP-M descriptor. This defines the working state for a single instance of LAP-M.
*/
typedef struct
{
    span_get_msg_func_t iframe_get;
    void *iframe_get_user_data;

    span_put_msg_func_t iframe_put;
    void *iframe_put_user_data;

    span_modem_status_func_t status_handler;
    void *status_user_data;

    hdlc_rx_state_t hdlc_rx;
    hdlc_tx_state_t hdlc_tx;

    /*! Negotiated values for the window and maximum info sizes */
    uint8_t tx_window_size_k;
    uint8_t rx_window_size_k;
    uint16_t tx_n401;
    uint16_t rx_n401;

    uint8_t cmd_addr;
    uint8_t rsp_addr;
    uint8_t vs;
    uint8_t va;
    uint8_t vr;
    int state;
    int configuring;
    /*! \brief Set once any XID frame has arrived from the peer during configuration. */
    int xid_response_seen;
    uint8_t xid_optional_functions_octets;
    bool local_busy;
    bool far_busy;
    bool rejected;
    bool peer_ready_pending;
    /*! \brief An I frame was discarded in the own-receiver busy condition, so
               its clearance must be an REJ rather than an RR (V.42 8.4.7). */
    bool busy_discarded;
    int retry_count;

    /* The control frame buffer, and its pointers */
    int ctrl_put;
    int ctrl_get;
    v42_frame_t ctrl_buf[V42_CTRL_FRAMES];

    /* The info frame buffer, and its pointers */
    int info_put;
    int info_get;
    int info_acked;
    v42_frame_t info_buf[V42_INFO_FRAMES];

    void (*packer_process)(v42_state_t *m, int bits);
} lapm_state_t;

/*! Opt-in throughput accounting (V42_STATS=<seconds>).  Time is counted in
    transmitted bits, so it is the line clock both live and offline. */
typedef struct
{
    int enabled_bits;           /*!< report period in seconds, 0 = off */
    uint8_t next_new;           /*!< N(S) after the highest ever sent */
    uint64_t tx_bits;           /*!< every bit v42_tx_bit() has produced */
    uint64_t last_report;
    uint64_t sent_at[128];      /*!< tx_bits when I-frame N(S)=n started */
    /* Per period */
    uint64_t bits_iframe;       /*!< flag/idle bits spent on nothing are below */
    uint64_t bits_ctrl;
    uint64_t bits_idle_window;  /*!< (V(S)-V(A)) == k: window closed */
    uint64_t bits_idle_busy;    /*!< far end RNR */
    uint64_t bits_idle_nodata;  /*!< nothing from the DTE/compressor */
    uint64_t bits_idle_other;   /*!< configuring, not in data state */
    int iframes_tx;
    int iframes_rx;
    int retransmit;
    int octets_tx;
    int octets_rx;
    int rr_tx;
    int rtt_n;
    uint64_t rtt_sum;
    uint64_t rtt_min;
    uint64_t rtt_max;
    int outstanding_max;
    /* Error recovery (V.42 8.4.6/8.4.7, 8.1.3) */
    int bad_fcs;                /*!< frames dropped for a bad FCS */
    int rej_rx;
    int rej_tx;
    int t401;                   /*!< T401 expiries */
} v42_stats_t;

/*! V.42 support negotiation parameters */
typedef struct
{
    /*! Stage in negotiating V.42 support */
    int rx_negotiation_step;
    int rxbits;
    int rxstream;
    int rxoks;
    int odp_seen;
    int txbits;
    int txstream;
    int txadps;
    /*! HDLC flag tracking while detecting: a far end that skips the
        detection phase is already sending LAPM flags. */
    int flag_sr;
    int flag_bits;
    int flag_run;
} v42_negotiation_t;

/*!
    V.42 descriptor. This defines the working state for a single
    instance of a V.42 error corrector.
*/
struct v42_state_s
{
    /*! True if we are the calling party, otherwise false. */
    bool calling_party;
    /*! True if we should detect whether the far end is V.42 capable. False if we go
        directly to protocol establishment. */
    bool detect;
    bool confirm_peer_ready;

    /*! The bit rate, used to time events */
    int tx_bit_rate;

    v42_config_parameters_t config;
    v42_negotiated_parameters_t negotiated;
    v42_negotiation_t neg;
    lapm_state_t lapm;

    int bit_timer;
    void (*bit_timer_func)(v42_state_t *m);

    /*! V.92 9.10.3 (Amd.2): the link is frozen while the modems are on hold.
        The running timer is kept in milliseconds, not bits, because the
        line rate after the reconnect need not be the one before it. */
    bool suspended;
    bool suspended_timer_active;
    int suspended_timer_ms;

    v42_stats_t stats;

    /*! \brief Error and flow logging control */
    logging_state_t logging;
};

#endif
/*- End of file ------------------------------------------------------------*/
