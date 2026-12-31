/*
 * SpanDSP - a series of DSP components for telephony
 *
 * v8.c - V.8 modem negotiation processing.
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2004 Steve Underwood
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

/*! \file */

#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <inttypes.h>
#include <stdlib.h>
#include <stdio.h>
#include <memory.h>
#include <string.h>
#if defined(HAVE_TGMATH_H)
#include <tgmath.h>
#endif
#if defined(HAVE_MATH_H)
#include <math.h>
#endif
#if defined(HAVE_STDBOOL_H)
#include <stdbool.h>
#else
#include "spandsp/stdbool.h"
#endif
#include "floating_fudge.h"

#include "spandsp/telephony.h"
#include "spandsp/alloc.h"
#include "spandsp/logging.h"
#include "spandsp/queue.h"
#include "spandsp/async.h"
#include "spandsp/vector_int.h"
#include "spandsp/complex.h"
#include "spandsp/dds.h"
#include "spandsp/tone_detect.h"
#include "spandsp/tone_generate.h"
#include "spandsp/super_tone_rx.h"
#include "spandsp/power_meter.h"
#include "spandsp/fsk.h"
#include "spandsp/modem_connect_tones.h"
#include "spandsp/v8.h"

#include "spandsp/private/logging.h"
#include "spandsp/private/power_meter.h"
#include "spandsp/private/fsk.h"
#include "spandsp/private/modem_connect_tones.h"
#include "spandsp/private/v8.h"

enum
{
    /* Start point when sending CI */
    V8_WAIT_1S = 0,
    /* Start point when sending initial silence */
    V8_AWAIT_ANSAM,
    V8_CI_ON,
    V8_CI_OFF,
    V8_HEARD_ANSAM,
    V8_CM_ON,
    V8_CJ_ON,
    V8_CM_WAIT,
    V8_POST_CM_WAIT,

    V8_SIGC,
    V8_JM_ON,
    V8_SIGA,

    V8_PARKED
} v8_states_e;

enum
{
    V8_SYNC_UNKNOWN = 0,
    V8_SYNC_CI,
    V8_SYNC_CM_JM,
    V8_SYNC_V92
} v8_sync_types_e;

enum
{
    V8_CALL_FUNCTION_TAG = 0x01,
    V8_MODULATION_TAG = 0x05,
    V8_PROTOCOLS_TAG = 0x0A,
    V8_PSTN_ACCESS_TAG = 0x0D,
    V8_NSF_TAG = 0x0F,
    V8_PCM_MODEM_AVAILABILITY_TAG = 0x07,
    V8_T66_TAG = 0x0E
};

enum
{
    V8_CI_SYNC_OCTET = 0x00,
    V8_CM_JM_SYNC_OCTET = 0xE0,
    V8_V92_SYNC_OCTET = 0x55
};

#define Te_TIMEOUT      500
/* V.25 4.3: the answering DCE "maintains silence on the line for a period
   between 1.8 and 2.5 s, then transmits the answering tone".  A CI burst
   (four CI sequences of 30 bits at 300 bit/s, 400 ms) is kept out of that
   onset window, measured from the start of V.8 with margin for the path
   delay, so the answerer's ANSam never starts under our CI. */
#define CI_BURST_MS             400
#define CI_HOLD_FROM_MS         1800
#define CI_HOLD_UNTIL_MS        3000
/* Longest a CI burst waits on a 2100 Hz tone the detector has not yet
   called ANS or ANSam (it needs 550 ms steady, or three 450 ms cycles). */
#define CI_TONE_HOLD_MAX_MS     2000

SPAN_DECLARE(const char *) v8_status_to_str(int status)
{
    switch (status)
    {
    case V8_STATUS_IN_PROGRESS:
        return "Negotiation in progress";
    case V8_STATUS_V8_OFFERED:
        return "V.8 offered by the other party";
    case V8_STATUS_V8_CALL:
        return "V.8 call negotiation successful";
    case V8_STATUS_NON_V8_CALL:
        return "Non-V.8 call negotiation successful";
    case V8_STATUS_FAILED:
        return "Call negotiation failed";
    case V8_STATUS_CALL_FUNCTION_RECEIVED:
        return "Call function (CI) received";
    case V8_STATUS_CALLING_TONE_RECEIVED:
        return "Calling tone received";
    case V8_STATUS_FAX_CNG_TONE_RECEIVED:
        return "FAX CNG tone received";
    case V8_STATUS_V92_QUICK_CONNECT:
        return "V.92 Quick Connect request (QC1a) received";
    }
    /*endswitch*/
    return "Unknown status";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v8_call_function_to_str(int call_function)
{
    switch (call_function)
    {
    case V8_CALL_TBS:
        return "TBS";
    case V8_CALL_H324:
        return "H.324 PSTN multimedia terminal";
    case V8_CALL_V18:
        return "V.18 textphone";
    case V8_CALL_T101:
        return "T.101 videotext";
    case V8_CALL_T30_TX:
        return "T.30 Tx FAX";
    case V8_CALL_T30_RX:
        return "T.30 Rx FAX";
    case V8_CALL_V_SERIES:
        return "V series modem data";
    case V8_CALL_FUNCTION_EXTENSION:
        return "Call function is in extension octet";
    }
    /*endswitch*/
    return "Unknown call function";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v8_modulation_to_str(int modulation_scheme)
{
    switch (modulation_scheme)
    {
    case V8_MOD_V17:
        return "V.17 half-duplex";
    case V8_MOD_V21:
        return "V.21 duplex";
    case V8_MOD_V22:
        return "V.22/V.22bis duplex";
    case V8_MOD_V23HDX:
        return "V.23 half-duplex";
    case V8_MOD_V23:
        return "V.23 duplex";
    case V8_MOD_V26BIS:
        return "V.26bis duplex";
    case V8_MOD_V26TER:
        return "V.26ter duplex";
    case V8_MOD_V27TER:
        return "V.27ter duplex";
    case V8_MOD_V29:
        return "V.29 half-duplex";
    case V8_MOD_V32:
        return "V.32/V.32bis duplex";
    case V8_MOD_V34HDX:
        return "V.34 half-duplex";
    case V8_MOD_V34:
        return "V.34 duplex";
    case V8_MOD_V90:
        return "V.90 duplex";
    case V8_MOD_V92:
        return "V.92 duplex";
    }
    /*endswitch*/
    return "???";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v8_protocol_to_str(int protocol)
{
    switch (protocol)
    {
    case V8_PROTOCOL_NONE:
        return "None";
    case V8_PROTOCOL_LAPM_V42:
        return "LAPM";
    case V8_PROTOCOL_EXTENSION:
        return "Extension";
    }
    /*endswitch*/
    return "Undefined";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v8_pstn_access_to_str(int pstn_access)
{
    switch (pstn_access)
    {
    case V8_PSTN_ACCESS_CALL_DCE_CELLULAR:
        return "Calling modem on cellular";
    case V8_PSTN_ACCESS_ANSWER_DCE_CELLULAR:
        return "Answering modem on cellular";
    case (V8_PSTN_ACCESS_ANSWER_DCE_CELLULAR | V8_PSTN_ACCESS_CALL_DCE_CELLULAR):
        return "Answering and calling modems on cellular";
    case V8_PSTN_ACCESS_DCE_ON_DIGITAL:
        return "DCE on digital";
    case (V8_PSTN_ACCESS_DCE_ON_DIGITAL | V8_PSTN_ACCESS_CALL_DCE_CELLULAR):
        return "DCE on digital, and calling modem on cellular";
    case (V8_PSTN_ACCESS_DCE_ON_DIGITAL | V8_PSTN_ACCESS_ANSWER_DCE_CELLULAR):
        return "DCE on digital, answering modem on cellular";
    case (V8_PSTN_ACCESS_DCE_ON_DIGITAL | V8_PSTN_ACCESS_ANSWER_DCE_CELLULAR | V8_PSTN_ACCESS_CALL_DCE_CELLULAR):
        return "DCE on digital, and answering and calling modems on cellular";
    }
    /*endswitch*/
    return "PSTN access unknown";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v8_nsf_to_str(int nsf)
{
    switch (nsf)
    {
    case 0:
        return "???";
    }
    /*endswitch*/
    return "???";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v8_pcm_modem_availability_to_str(int pcm_modem_availability)
{
    switch (pcm_modem_availability)
    {
    case 0:
        return "PCM unavailable";
    case V8_PSTN_PCM_MODEM_V90_V92_ANALOGUE:
        return "V.90/V.92 analogue available";
    case V8_PSTN_PCM_MODEM_V90_V92_DIGITAL:
        return "V.90/V.92 digital available";
    case (V8_PSTN_PCM_MODEM_V90_V92_DIGITAL | V8_PSTN_PCM_MODEM_V90_V92_ANALOGUE):
        return "V.90/V.92 digital/analogue available";
    case V8_PSTN_PCM_MODEM_V91:
        return "V.91 available";
    case (V8_PSTN_PCM_MODEM_V91 | V8_PSTN_PCM_MODEM_V90_V92_ANALOGUE):
        return "V.91 and V.90/V.92 analogue available";
    case (V8_PSTN_PCM_MODEM_V91 | V8_PSTN_PCM_MODEM_V90_V92_DIGITAL):
        return "V.91 and V.90/V.92 digital available";
    case (V8_PSTN_PCM_MODEM_V91 | V8_PSTN_PCM_MODEM_V90_V92_DIGITAL | V8_PSTN_PCM_MODEM_V90_V92_ANALOGUE):
        return "V.91 and V.90/V.92 digital/analogue available";
    }
    /*endswitch*/
    return "PCM availability unknown";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) v8_t66_to_str(int t66)
{
    /* T.66 doesn't really define any V.8 values. The bits are all reserved. */
    switch (t66)
    {
    case 0:
        return "???";
    case 1:
        return "Reserved TIA";
    case 2:
        return "Reserved";
    case 3:
        return "Reserved TIA + others";
    case 4:
        return "Reserved";
    case 5:
        return "Reserved TIA + others";
    case 6:
        return "Reserved";
    case 7:
        return "Reserved TIA + others";
    }
    /*endswitch*/
    return "???";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v8_log_supported_modulations(v8_state_t *s, int modulation_schemes)
{
    const char *comma;
    int i;

    comma = "";
    span_log(&s->logging, SPAN_LOG_FLOW, "");
    for (i = 0;  i < 32;  i++)
    {
        if ((modulation_schemes & (1 << i)))
        {
            span_log(&s->logging, SPAN_LOG_FLOW | SPAN_LOG_SUPPRESS_LABELLING, "%s%s", comma, v8_modulation_to_str(modulation_schemes & (1 << i)));
            comma = ", ";
        }
        /*endif*/
    }
    /*endfor*/
    span_log(&s->logging, SPAN_LOG_FLOW | SPAN_LOG_SUPPRESS_LABELLING, " supported\n");
}
/*- End of function --------------------------------------------------------*/

static int report_event(v8_state_t *s)
{
    if (s->result_handler)
        s->result_handler(s->result_handler_user_data, &s->result);
    /*endif*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

static const uint8_t *process_call_function(v8_state_t *s, const uint8_t *p)
{
    s->result.jm_cm.call_function = (*p >> 5) & 0x07;
    span_log(&s->logging, SPAN_LOG_FLOW, "%s\n", v8_call_function_to_str(s->result.jm_cm.call_function));
    return ++p;
}
/*- End of function --------------------------------------------------------*/

static const uint8_t *process_modulation_mode(v8_state_t *s, const uint8_t *p)
{
    unsigned int modulations;

    /* Modulation mode octets */
    /* We must record the number of bytes of modulation information, so a resulting
       JM can be made to have the same number (V.8/8.2.3) */
    modulations = 0;
    s->modulation_bytes = 1;
    if (*p & 0x80)
        modulations |= V8_MOD_V34HDX;
    /*endif*/
    if (*p & 0x40)
        modulations |= V8_MOD_V34;
    /*endif*/
    if (*p & 0x20)
        modulations |= V8_MOD_V90;
    /*endif*/
    ++p;

    /* Check for an extension octet */
    if ((*p & 0x38) == 0x10)
    {
        s->modulation_bytes++;
        if (*p & 0x80)
            modulations |= V8_MOD_V27TER;
        /*endif*/
        if (*p & 0x40)
            modulations |= V8_MOD_V29;
        /*endif*/
        if (*p & 0x04)
            modulations |= V8_MOD_V17;
        /*endif*/
        if (*p & 0x02)
            modulations |= V8_MOD_V22;
        /*endif*/
        if (*p & 0x01)
            modulations |= V8_MOD_V32;
        /*endif*/
        ++p;

        /* Check for an extension octet */
        if ((*p & 0x38) == 0x10)
        {
            s->modulation_bytes++;
            if (*p & 0x80)
                modulations |= V8_MOD_V21;
            /*endif*/
            if (*p & 0x40)
                modulations |= V8_MOD_V23HDX;
            /*endif*/
            if (*p & 0x04)
                modulations |= V8_MOD_V23;
            /*endif*/
            if (*p & 0x02)
                modulations |= V8_MOD_V26BIS;
            /*endif*/
            if (*p & 0x01)
                modulations |= V8_MOD_V26TER;
            /*endif*/
            ++p;
        }
        /*endif*/
    }
    /*endif*/
    /* Keep what the far end ASKED FOR.  jm_cm.modulations below is
       overwritten with an intersection because it is what the outgoing JM is
       built from, and that destroyed the only record of the peer's offer --
       in both the log and the result handler, which is where anything above
       V.8 would have to look to decide what the peer wants.  Measured
       against a Canon TR7560 offering V.34 fax: its CM carries V.34
       half-duplex, V.27ter, V.29, V.17 and V.21, and the answerer logged and
       reported "nothing supported", because our own JM offer is a data one
       and the intersection was empty. */
    s->result.jm_cm.peer_modulations = modulations;
    span_log(&s->logging, SPAN_LOG_FLOW, "Far end offers: ");
    v8_log_supported_modulations(s, modulations);

    /* Intersect the received modulations with what we actually support.
       The JM should only advertise modulations the answerer can do, not
       echo back everything the caller offered.  Without this, a V.92
       modem seeing V.90 in JM + digital-side PCM availability may try
       V.92 quick-connect instead of standard V.34 CJ. */
    if (!s->calling_party)
        modulations &= s->parms.jm_cm.modulations;
    /*endif*/
    if (modulations != s->result.jm_cm.peer_modulations)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "Will offer: ");
        v8_log_supported_modulations(s, modulations);
    }
    /*endif*/
    s->result.jm_cm.modulations = modulations;
    return p;
}
/*- End of function --------------------------------------------------------*/

static const uint8_t *process_protocols(v8_state_t *s, const uint8_t *p)
{
    s->result.jm_cm.protocols = (*p >> 5) & 0x07;
    span_log(&s->logging, SPAN_LOG_FLOW, "%s\n", v8_protocol_to_str(s->result.jm_cm.protocols));
    return ++p;
}
/*- End of function --------------------------------------------------------*/

static const uint8_t *process_pstn_access(v8_state_t *s, const uint8_t *p)
{
    s->result.jm_cm.pstn_access = (*p >> 5) & 0x07;
    span_log(&s->logging, SPAN_LOG_FLOW, "%s\n", v8_pstn_access_to_str(s->result.jm_cm.pstn_access));
    return ++p;
}
/*- End of function --------------------------------------------------------*/

static const uint8_t *process_non_standard_facilities(v8_state_t *s, const uint8_t *p)
{
    const uint8_t *q;

    /* V.8 non-standard facilities are bit-packed across extension octets and do
       not fit the 3-bit jm_cm.nsf placeholder cleanly. Record presence and log
       the raw encoded field instead of reporting a bogus decoded value. */
    s->result.jm_cm.nsf = 1;
    q = p + 1;
    while ((*q & 0x38) == 0x10)
        q++;
    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "Non-standard facilities present (%d encoded octets)\n",
             (int) (q - p));
    span_log_buf(&s->logging, SPAN_LOG_FLOW, ">NSF(raw): ", p, (int) (q - p));
    return p;
}
/*- End of function --------------------------------------------------------*/

static const uint8_t *process_pcm_modem_availability(v8_state_t *s, const uint8_t *p)
{
    s->result.jm_cm.pcm_modem_availability = (*p >> 5) & 0x07;
    s->far_pcm_category = true;
    span_log(&s->logging, SPAN_LOG_FLOW, "%s\n", v8_pcm_modem_availability_to_str(s->result.jm_cm.pcm_modem_availability));
    return ++p;
}
/*- End of function --------------------------------------------------------*/

static const uint8_t *process_t66(v8_state_t *s, const uint8_t *p)
{
    s->result.jm_cm.t66 = (*p >> 5) & 0x07;
    span_log(&s->logging, SPAN_LOG_FLOW, "%s\n", v8_t66_to_str(s->result.jm_cm.t66));
    return ++p;
}
/*- End of function --------------------------------------------------------*/

static void ci_decode(v8_state_t *s)
{
    if (s->got_ci)
        return;
    /*endif*/
    if ((s->rx_data[0] & 0x1F) == V8_CALL_FUNCTION_TAG)
        process_call_function(s, &s->rx_data[0]);
    /*endif*/
    s->got_ci = true;
    s->result.status = V8_STATUS_CALL_FUNCTION_RECEIVED;
    report_event(s);
}
/*- End of function --------------------------------------------------------*/

/* V.90 needs one end that can be the analogue modem and one that can be the digital
   one. Where the PCM modem availability of the two ends does not make such a pair,
   it is not a modulation they have in common, and must not be in the JM (V.8 7.4). */
static void withdraw_unpaired_v90(v8_state_t *s)
{
    const int pair = V8_PSTN_PCM_MODEM_V90_V92_ANALOGUE | V8_PSTN_PCM_MODEM_V90_V92_DIGITAL;
    const int ours = s->parms.jm_cm.pcm_modem_availability;
    const int theirs = s->result.jm_cm.pcm_modem_availability;

    if (!s->far_pcm_category  ||  !(ours & pair)  ||  !(theirs & pair))
        return;
    /*endif*/
    if ((ours & pair) == (theirs & pair)  &&  (ours & pair) != pair)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "Both ends have the same side of V.90 only. Not using it.\n");
        s->result.jm_cm.modulations &= ~V8_MOD_V90;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void cm_jm_decode(v8_state_t *s)
{
    const uint8_t *p;

    /* If we have seen a complete clean CM or JM message, we should ignore repeats of
       that message */
    if (s->got_cm_jm)
        return;
    /*endif*/

    /* We must receive two consecutive identical CM or JM sequences to accept it. */
    if (s->cm_jm_len <= 0
        ||
        s->cm_jm_len != s->rx_data_ptr
        ||
        memcmp(s->cm_jm_data, s->rx_data, s->rx_data_ptr))
    {
        /* Save the current CM or JM sequence */
        s->cm_jm_len = s->rx_data_ptr;
        memcpy(s->cm_jm_data, s->rx_data, s->rx_data_ptr);
        return;
    }
    /*endif*/
    /* We have a matching pair of CMs or JMs, so we are happy this is correct. */
    s->got_cm_jm = true;

    span_log(&s->logging, SPAN_LOG_FLOW, "Decoding\n");

    /* Zero indicates the end */
    s->cm_jm_data[s->cm_jm_len] = 0;

    s->result.jm_cm.modulations = 0;
    s->result.jm_cm.peer_modulations = 0;
    s->far_pcm_category = false;
    p = s->cm_jm_data;

    while (*p)
    {
        switch (*p & 0x1F)
        {
        case V8_CALL_FUNCTION_TAG:
            p = process_call_function(s, p);
            break;
        case V8_MODULATION_TAG:
            p = process_modulation_mode(s, p);
            break;
        case V8_PROTOCOLS_TAG:
            p = process_protocols(s, p);
            break;
        case V8_PSTN_ACCESS_TAG:
            p = process_pstn_access(s, p);
            break;
        case V8_NSF_TAG:
            p = process_non_standard_facilities(s, p);
            break;
        case V8_PCM_MODEM_AVAILABILITY_TAG:
            p = process_pcm_modem_availability(s, p);
            break;
        case V8_T66_TAG:
            p = process_t66(s, p);
            break;
        default:
            p++;
            break;
        }
        /*endswitch*/
        /* Skip any future extensions we do not understand */
        while ((*p & 0x38) == 0x10)
            p++;
        /*endwhile*/
    }
    /*endwhile*/
    withdraw_unpaired_v90(s);
}
/*- End of function --------------------------------------------------------*/

static bool cm_jm_decode_saved(v8_state_t *s)
{
    const uint8_t *p;

    if (s->got_cm_jm || s->cm_jm_len <= 0)
        return false;
    /*endif*/

    s->got_cm_jm = true;

    span_log(&s->logging, SPAN_LOG_FLOW,
             "Decoding single CM/JM candidate after timeout\n");

    s->cm_jm_data[s->cm_jm_len] = 0;

    s->result.jm_cm.modulations = 0;
    s->result.jm_cm.peer_modulations = 0;
    p = s->cm_jm_data;

    while (*p)
    {
        switch (*p & 0x1F)
        {
        case V8_CALL_FUNCTION_TAG:
            p = process_call_function(s, p);
            break;
        case V8_MODULATION_TAG:
            p = process_modulation_mode(s, p);
            break;
        case V8_PROTOCOLS_TAG:
            p = process_protocols(s, p);
            break;
        case V8_PSTN_ACCESS_TAG:
            p = process_pstn_access(s, p);
            break;
        case V8_NSF_TAG:
            p = process_non_standard_facilities(s, p);
            break;
        case V8_PCM_MODEM_AVAILABILITY_TAG:
            p = process_pcm_modem_availability(s, p);
            break;
        case V8_T66_TAG:
            p = process_t66(s, p);
            break;
        default:
            p++;
            break;
        }
        /*endswitch*/
        while ((*p & 0x38) == 0x10)
            p++;
        /*endwhile*/
    }
    /*endwhile*/
    withdraw_unpaired_v90(s);
    return true;
}
/*- End of function --------------------------------------------------------*/

static void v92_decode(v8_state_t *s)
{
    static const char *const anspcm_levels[4] =
    {
        "-9.5 dBm0",
        "-12 dBm0",
        "-15 dBm0",
        "-18 dBm0"
    };
    uint8_t v92;
    bool from_digital;
    bool qca;
    bool lapm;
    int level;

    if (s->rx_data_ptr <= 0)
        return;
    /*endif*/

    v92 = s->rx_data[0];
    s->result.v92 = v92;

    from_digital = (v92 & 0x01) != 0;
    qca = (v92 & 0x02) != 0;
    lapm = (v92 & 0x04) != 0;
    level = (v92 >> 6) & 0x03;

    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "V.92 %s from %s modem (byte=0x%02X, LAPM=%s, ANSpcm=%s)\n",
             qca ? "QCA" : "QC",
             from_digital ? "digital" : "analogue",
             v92,
             lapm ? "yes" : "no",
             anspcm_levels[level]);

    /* V.92 9.2.4.1: QC1a is sent once, followed at once by CM, so it is
       decoded before the caller can have sent anything else.  Table 2 puts a
       0 at bit 25 (byte bit 4) of the analogue forms; an answerer that has
       been told to take Quick Connect responds without waiting for the CM. */
    if (!s->calling_party  &&  s->parms.v92_quick_connect  &&  !s->qc_reported
        &&  !qca  &&  (from_digital  ?  (v92 & 0x38) == 0  :  (v92 & 0x10) == 0))
    {
        s->qc_reported = true;
        s->result.status = V8_STATUS_V92_QUICK_CONNECT;
        report_event(s);
    }
    /*endif*/
    /* V.92 9.2.1.1, the other end of it: the analogue caller that sent QC1a
       and sees QCA1d (Table 5; octet bits 3-5 are the 000 before LM) is
       answered by a digital modem that has taken the offer. */
    else if (s->calling_party  &&  s->parms.v92_quick_connect  &&  !s->qc_reported
             &&  qca  &&  (from_digital  ?  (v92 & 0x38) == 0  :  (v92 & 0x10) == 0))
    {
        /* A QCA octet is not yet Quick Connect: an answerer that has no such
           thing but saw our QC sends it ahead of its JM, in the V.8 stream.
           Table 5's QCA1d ends in ten ONEs and then the line goes quiet (9.2.4.1:
           silence for 75 ms), whereas a JM preamble follows at once in the other
           case.  Report when the carrier drops, not before. */
        s->qc_pending = true;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void put_bit(void *user_data, int bit)
{
    v8_state_t *s;
    int new_preamble_type;
    const char *tag;
    uint8_t data;

    s = user_data;
    if (bit < 0)
    {
        /* Special conditions */
        switch (bit)
        {
        case SIG_STATUS_CARRIER_DOWN:
            if (s->qc_pending)
            {
                s->qc_pending = false;
                s->qc_reported = true;
                s->result.status = V8_STATUS_V92_QUICK_CONNECT;
                report_event(s);
                break;
            }
            /*endif*/
            /* V.8: the calling DCE drops the V.21 carrier immediately after
               sending CJ, before starting Phase 2.  CJ is only three zero
               octets, sent once, so a single bit error loses it for good.
               If CM/JM has already been exchanged and the carrier now drops
               while we are still waiting for CJ, the peer has clearly moved
               on - treat the drop as CJ so marginal analogue paths don't
               stall the whole negotiation. */
            if (s->state == V8_JM_ON  &&  !s->calling_party  &&  s->got_cm_jm)
            {
                span_log(&s->logging, SPAN_LOG_FLOW,
                         "Carrier drop while waiting for CJ - treating as CJ\n");
                s->got_cj = true;
                s->cj_hold_samples = 0;
            }
            /*endif*/
            break;
        case SIG_STATUS_CARRIER_UP:
        case SIG_STATUS_TRAINING_SUCCEEDED:
        case SIG_STATUS_TRAINING_FAILED:
            break;
        default:
            break;
        }
        /*endswitch*/
        return;
    }
    /*endif*/
    //span_log(&s->logging, SPAN_LOG_FLOW, "Bit %d\n", bit);
    /* Wait until we sync. */
    s->bit_stream = (s->bit_stream >> 1) | (bit << 19);
    /* CI preamble is 10 ones then a framed 0x00
       CM/JM preamble is 10 ones then a framed 0x07
       V.92 preamble is 10 ones then a framed 0x55
       Should we look at all 10 ones? The first couple might be
       settling down. */
    /* The preamble + synchronisation bit sequence should be unique in
       any bit stream, so we can rely on seeing this at any time as being
       a real sync code. */
    switch (s->bit_stream)
    {
    case 0x803FF:
        //span_log(&s->logging, SPAN_LOG_FLOW, "New preamble CI\n");
        new_preamble_type = V8_SYNC_CI;
        break;
    case 0xF03FF:
        //span_log(&s->logging, SPAN_LOG_FLOW, "New preamble CM/JM\n");
        new_preamble_type = V8_SYNC_CM_JM;
        break;
    case 0xAABFF:
        //span_log(&s->logging, SPAN_LOG_FLOW, "New preamble V.92\n");
        new_preamble_type = V8_SYNC_V92;
        break;
    default:
        new_preamble_type = V8_SYNC_UNKNOWN;
        break;
    }
    /*endswitch*/
    if (new_preamble_type == V8_SYNC_CM_JM)
        s->qc_pending = false;      /* it was a QCA ahead of JM, not QCA1d */
    /*endif*/
    if (new_preamble_type != V8_SYNC_UNKNOWN)
    {
        /* We have seen a fresh sync code */
        if (span_log_test(&s->logging, SPAN_LOG_FLOW))
        {
            if (s->preamble_type != V8_SYNC_UNKNOWN)
            {
                switch (s->preamble_type)
                {
                case V8_SYNC_CI:
                    tag = ">CI: ";
                    break;
                case V8_SYNC_CM_JM:
                    tag = (s->calling_party)  ?  ">JM: "  :  ">CM: ";
                    break;
                case V8_SYNC_V92:
                    tag = ">V.92: ";
                    break;
                default:
                    tag = ">??: ";
                    break;
                }
                /*endswitch*/
                span_log_buf(&s->logging, SPAN_LOG_FLOW, tag, s->rx_data, s->rx_data_ptr);
            }
            /*endif*/
        }
        /*endif*/
        /* If we were handling a valid sync code then we should process what has been
           received to date. */
        switch (s->preamble_type)
        {
        case V8_SYNC_CI:
            ci_decode(s);
            break;
        case V8_SYNC_CM_JM:
            cm_jm_decode(s);
            break;
        case V8_SYNC_V92:
            v92_decode(s);
            break;
        }
        /*endswitch*/
        s->preamble_type = new_preamble_type;
        s->bit_cnt = 0;
        s->rx_data_ptr = 0;
    }
    /*endif*/

    if (s->preamble_type != V8_SYNC_UNKNOWN)
    {
        /* Parse octets with 1 bit start, 1 bit stop */
        s->bit_cnt++;
        /* Start, stop? */
        if ((s->bit_stream & 0x80400) == 0x80000  &&  s->bit_cnt >= 10)
        {
            /* Store the available data */
            data = (uint8_t) ((s->bit_stream >> 11) & 0xFF);
            /* CJ (3 successive zero octets) detection.  Accept two of the
               three: CJ is sent exactly once and a single corrupted octet
               on a marginal analogue path must not lose the negotiation. */
            if (data == 0)
            {
                if (++s->zero_byte_count == 2)
                {
                    s->got_cj = true;
                    /* Two of three: the third octet is still on the line.
                       Hold JM until it ends (below, V8_JM_ON). */
                    s->cj_hold_samples = milliseconds_to_samples(1000*10/300);
                }
                else if (s->zero_byte_count >= 3)
                {
                    s->cj_hold_samples = 0;
                }
                /*endif*/
            }
            else
            {
                s->zero_byte_count = 0;
            }
            /*endif*/

            if (s->rx_data_ptr < (int) (sizeof(s->rx_data) - 1))
                s->rx_data[s->rx_data_ptr++] = data;
            /*endif*/
            s->bit_cnt = 0;
        }
        /*endif*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void v8_decode_init(v8_state_t *s)
{
    fsk_rx_init(&s->v21rx,
                &preset_fsk_specs[(s->calling_party)  ?  FSK_V21CH2  :  FSK_V21CH1],
                FSK_FRAME_MODE_ASYNC,
                put_bit,
                s);
    fsk_rx_set_signal_cutoff(&s->v21rx, -45.5f);
    s->preamble_type = V8_SYNC_UNKNOWN;
    s->bit_stream = 0;
    s->cm_jm_len = 0;
    s->got_ci = false;
    s->got_cm_jm = false;
    s->got_cj = false;
    s->qc_reported = false;
    s->qc_pending = false;
    s->zero_byte_count = 0;
    s->cj_hold_samples = 0;
    s->rx_data_ptr = 0;
}
/*- End of function --------------------------------------------------------*/

static int get_bit(void *user_data)
{
    v8_state_t *s;
    uint8_t bit;

    s = user_data;
    if (queue_read(s->tx_queue, &bit, 1) <= 0)
        return SIG_STATUS_END_OF_DATA;
    /*endif*/
    /* x2 CM/JM signature: Courier dd62/dd74 reverses the
       carrier amplitude between messages. Preserve the FSK symbol value. */
    if (bit & 0x80)
        s->v21tx.phase_acc += UINT32_C(0x80000000);
    return bit & 1;
}
/*- End of function --------------------------------------------------------*/

static void v8_put_preamble(v8_state_t *s)
{
    static const uint8_t preamble[10] =
    {
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1
    };

    queue_write(s->tx_queue, preamble, 10);
}
/*- End of function --------------------------------------------------------*/

static void v8_put_bytes(v8_state_t *s, const uint8_t buf[], int len)
{
    int i;
    int j;
    uint8_t byte;
    uint8_t bits[10];

    /* Insert start & stop bits */
    for (i = 0;  i < len;  i++)
    {
        bits[0] = 0;
        byte = buf[i];
        for (j = 1;  j < 9;  j++)
        {
            bits[j] = byte & 1;
            byte >>= 1;
        }
        /*endfor*/
        bits[9] = 1;
        queue_write(s->tx_queue, bits, 10);
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void send_cm_jm(v8_state_t *s)
{
    int val;
    uint32_t offered_modulations;
    int protocols;
    int pcm;
    int bytes;
    uint8_t buf[10];
    int ptr;

    /* Send a CM, or a JM as appropriate */
    if (s->x2_phase_reversal)
    {
        const uint8_t preamble[10] = {0x81,1,1,1,1,1,1,1,1,1};
        queue_write(s->tx_queue, preamble, 10);
    }
    else
        v8_put_preamble(s);
    ptr = 0;
    buf[ptr++] = V8_CM_JM_SYNC_OCTET;
    /* Data call */
    buf[ptr++] = (s->result.jm_cm.call_function << 5) | V8_CALL_FUNCTION_TAG;

    /* Supported modulations */
    offered_modulations = s->result.jm_cm.modulations;
    bytes = 0;
    val = 0x05;
    if (offered_modulations & V8_MOD_V90)
        val |= 0x20;
    /*endif*/
    if (offered_modulations & V8_MOD_V34)
        val |= 0x40;
    /*endif*/
    if (offered_modulations & V8_MOD_V34HDX)
        val |= 0x80;
    /*endif*/
    buf[ptr++] = val;
    if (++bytes < s->modulation_bytes)
    {
        val = 0x10;
        if (offered_modulations & V8_MOD_V32)
            val |= 0x01;
        /*endif*/
        if (offered_modulations & V8_MOD_V22)
            val |= 0x02;
        /*endif*/
        if (offered_modulations & V8_MOD_V17)
            val |= 0x04;
        /*endif*/
        if (offered_modulations & V8_MOD_V29)
            val |= 0x40;
        /*endif*/
        if (offered_modulations & V8_MOD_V27TER)
            val |= 0x80;
        /*endif*/
        buf[ptr++] = val;
    }
    /*endif*/
    if (++bytes < s->modulation_bytes)
    {
        val = 0x10;
        if (offered_modulations & V8_MOD_V26TER)
            val |= 0x01;
        /*endif*/
        if (offered_modulations & V8_MOD_V26BIS)
            val |= 0x02;
        /*endif*/
        if (offered_modulations & V8_MOD_V23)
            val |= 0x04;
        /*endif*/
        if (offered_modulations & V8_MOD_V23HDX)
            val |= 0x40;
        /*endif*/
        if (offered_modulations & V8_MOD_V21)
            val |= 0x80;
        /*endif*/
        buf[ptr++] = val;
    }
    /*endif*/
    if (s->calling_party)
    {
        protocols = s->parms.jm_cm.protocols;
    }
    else
    {
        /* JM may include the protocol octet only when the same protocol was
           indicated in CM and is supported locally. */
        protocols = 0;
        if (s->result.jm_cm.protocols == s->parms.jm_cm.protocols)
            protocols = s->result.jm_cm.protocols;
    }
    /*endif*/
    if (protocols)
        buf[ptr++] = (protocols << 5) | V8_PROTOCOLS_TAG;
    /*endif*/
    /* Real-world RAS gear (and the strict 2003-era SmartLink V.8 parser)
       sends/expects the PCM-modem-availability octet before the GSTN-access
       octet; captured field JMs are "... 47 8D", not "... 8D 47". */
    /* V.8 7.4: "The PCM Modem availability category shall be present only
       if it is present in the received CM".  An Agere answered this way
       with a CM offering V.34 alone (AT+MS=V34) took our JM's digital-PCM
       octet as V.90, waited for V.90 Phase 2 while we ran V.34, and the call
       never connected. */
    pcm = s->parms.jm_cm.pcm_modem_availability;
    if (!s->calling_party  &&  !s->far_pcm_category)
        pcm = 0;
    /*endif*/
    if (pcm)
        buf[ptr++] = (pcm << 5) | V8_PCM_MODEM_AVAILABILITY_TAG;
    /*endif*/
    /* The x2 analogue client's CM carries the GSTN-access octet even with no
       category set: Courier 403 CM "e0 c1 45 10 10 0d" (x2 Draft 0.33 3.3,
       Table 3B).  Ie030002's answering classifier rejected a CM without it. */
    /* V.8 6.3: PCM availability requires a PSTN-access category even
       when its value is zero (analogue connection, Table 7). */
    if (s->parms.jm_cm.pstn_access  ||  pcm
        ||  (s->x2_phase_reversal  &&  s->calling_party))
        buf[ptr++] = (s->parms.jm_cm.pstn_access << 5) | V8_PSTN_ACCESS_TAG;
    /*endif*/
    if (s->parms.jm_cm.t66 >= 0)
        buf[ptr++] = (s->parms.jm_cm.t66 << 5) | V8_T66_TAG;
    /*endif*/
    /* No NSF */
    //buf[ptr++] = (0 << 5) | V8_NSF_TAG;
    span_log_buf(&s->logging, SPAN_LOG_FLOW, (s->calling_party)  ?  "<CM: "  :  "<JM: ", &buf[1], ptr - 1);
    v8_put_bytes(s, buf, ptr);
}
/*- End of function --------------------------------------------------------*/

/* Courier Ie030002 DD62/DD74 negates the V.21 carrier between CM/JM
   messages. DE14/DE15 detects this proprietary x2 capability signature.
   It is separate from the standard V.8 PSTN-access category (8D). */
SPAN_DECLARE(void) v8_x2_phase_reversal(v8_state_t *s, bool enable)
{
    s->x2_phase_reversal = enable;
}

SPAN_DECLARE(void) v8_tx_power(v8_state_t *s, float power)
{
    s->v21_tx_power = power;
    fsk_tx_power(&s->v21tx, power);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v8_tx(v8_state_t *s, int16_t *amp, int max_len)
{
    int len;

    /* Every fsk_tx_restart()/fsk_tx_init() in the state machine re-reads the
       preset's own tx_level, so a level set once would be lost at the next
       state change.  Re-applying here is idempotent -- fsk_tx_power() only
       assigns a scaling factor -- and covers all nine of those sites. */
    if (s->v21_tx_power != 0.0f)
        fsk_tx_power(&s->v21tx, s->v21_tx_power);
    /*endif*/

    //span_log(&s->logging, SPAN_LOG_FLOW, "v8_tx state %d\n", s->state);
    len = 0;
    if (s->ansam_start_delay_timer > 0)
    {
        /* Hold silence so a leading calling tone from the peer isn't
           immediately overlapped by our own echoed ANSam (see v8_restart()). */
        vec_zeroi16(amp, max_len);
        s->ansam_start_delay_timer = (s->ansam_start_delay_timer > max_len)
                                    ? (s->ansam_start_delay_timer - max_len) : 0;
        return max_len;
    }
    /*endif*/
    if (s->modem_connect_tone_tx_timer)
    {
        if (s->modem_connect_tone_tx_timer == (milliseconds_to_samples(75) + 2))
        {
            if (s->fsk_tx_on)
            {
                /* The initial silence is over */
                s->modem_connect_tone_tx_timer = 0;
            }
            /*endif*/
        }
        else if (s->modem_connect_tone_tx_timer == (milliseconds_to_samples(75) + 1))
        {
            /* Send the ANSam tone */
            len = modem_connect_tones_tx(&s->ansam_tx, amp, max_len);
            if (len < max_len)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "ANSam or ANSam/ ended\n");
                s->modem_connect_tone_tx_timer = milliseconds_to_samples(75);
            }
            /*endif*/
        }
        else
        {
            /* Send the 75ms of silence after the ANSam tone */
            if (max_len > s->modem_connect_tone_tx_timer)
                len = s->modem_connect_tone_tx_timer;
            else
                len = max_len;
            /*endif*/
            vec_zeroi16(amp, len);
            s->modem_connect_tone_tx_timer -= len;
        }
        /*endif*/
    }
    /*endif*/
    if (s->fsk_tx_on  &&  len < max_len)
    {
        len += fsk_tx(&s->v21tx, &amp[len], max_len - len);
        if (len < max_len)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "FSK ends (%d/%d) %d %d\n", len, max_len, s->fsk_tx_on, s->state);
            s->fsk_tx_on = false;
            //s->state = V8_PARKED;
        }
        /*endif*/
    }
    /*endif*/
    if (s->state != V8_PARKED  &&  len < max_len)
    {
        vec_zeroi16(&amp[len], max_len - len);
        len = max_len;
    }
    /*endif*/
    return len;
}
/*- End of function --------------------------------------------------------*/

static void conditionally_send_v92(v8_state_t *s)
{
    int i;
    uint8_t buf[2];

    if (s->parms.v92 >= 0)
    {
        /* V.92 9.2.4.1: an answering digital modem sends QCA1d only after
           detecting QC1a.  If the caller sent ordinary CM, the mandated
           action is normal V.8; an unsolicited QCA makes some V.92 modems
           abandon that full-startup path and wait for QTS/ANSpcm instead.
           The same response rule applies to the QC2/QCA2 family in 9.2.4.2.
           A locally configured QC is an initiating signal and is therefore
           not gated here. */
        if ((s->parms.v92 & 0x02)
            && (s->result.v92 < 0 || (s->result.v92 & 0x02)))
        {
            span_log(&s->logging,
                     SPAN_LOG_FLOW,
                     "V.92 QCA suppressed: no peer QC received; continuing normal V.8\n");
            return;
        }
        /* 9.2.4.1 again, when a QC1a did arrive: QCA1d commits the answerer to
           "silence for 75 ± 5 ms and then QTS, QTS\ and ANSpcm", and 9.2.1.1
           has the caller stop CM and wait for exactly that.  With Quick
           Connect off (+PQC=3) none of it follows, so QCA here is a promise
           the answerer breaks: slmodemd took it as "Got Good QCA1d", ran its
           QC line verification against nothing and carried its quick connect
           flag into the first V.92 Phase 3, where it never detected our Jd. */
        if ((s->parms.v92 & 0x02)  &&  !s->parms.v92_quick_connect)
        {
            span_log(&s->logging,
                     SPAN_LOG_FLOW,
                     "V.92 QCA suppressed: Quick Connect disabled; answering QC1a with normal V.8\n");
            return;
        }
        /* Send 2 V.92 packets */
        for (i = 0;  i < 2;  i++)
        {
            v8_put_preamble(s);
            buf[0] = V8_V92_SYNC_OCTET;
            buf[1] = s->parms.v92;
            span_log_buf(&s->logging, SPAN_LOG_FLOW, "<V.92: ", &buf[1], 1);
            v8_put_bytes(s, buf, 2);
        }
        /*endfor*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void send_ci(v8_state_t *s)
{
    int i;
    uint8_t buf[2];

    /* Send 4 CI packets in a burst (the spec says at least 3) */
    for (i = 0;  i < 4;  i++)
    {
        v8_put_preamble(s);
        buf[0] = V8_CI_SYNC_OCTET;
        buf[1] = (s->result.jm_cm.call_function << 5) | V8_CALL_FUNCTION_TAG;
        span_log_buf(&s->logging, SPAN_LOG_FLOW, "<CI: ", &buf[1], 1);
        v8_put_bytes(s, buf, 2);
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void handle_calling_modem_connect_tone(v8_state_t *s, int tone)
{
    s->result.modem_connect_tone = tone;
    span_log(&s->logging, SPAN_LOG_FLOW, "'%s' recognised\n", modem_connect_tone_to_str(tone));
    if (tone == MODEM_CONNECT_TONES_ANSAM
        ||
        tone == MODEM_CONNECT_TONES_ANSAM_PR
        ||
        tone == MODEM_CONNECT_TONES_ANS
        ||
        tone == MODEM_CONNECT_TONES_ANS_PR)
    {
        /* On some packet networks the 15Hz AM on ANSam can be stripped or
           mangled while the 2100Hz/phase-reversal structure survives as ANS/ANS_PR.
           Accept those tones as a compatibility fallback for V.8 startup. */
        /* Set the Te interval. The spec. says 500ms is the minimum,
           but gives reasons why 1 second is a better value (V.8/8.1.1). */
        s->state = V8_HEARD_ANSAM;
        s->ci_timer = milliseconds_to_samples(2*Te_TIMEOUT);
        s->negotiation_timer = milliseconds_to_samples(5000);
        v8_decode_init(s);
    }
    else
    {
        /* If we found a connect tone, and it isn't one of the modulated answer tones,
           indicating V.8 startup, we are not going to do V.8 processing. */
        span_log(&s->logging, SPAN_LOG_FLOW, "Non-V.8 modem connect tone detected\n");
        s->state = V8_PARKED;
        s->result.status = V8_STATUS_NON_V8_CALL;
        report_event(s);
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void handle_answering_modem_connect_tone(v8_state_t *s, int tone)
{
    s->result.modem_connect_tone = tone;
    span_log(&s->logging, SPAN_LOG_FLOW, "'%s' recognised\n", modem_connect_tone_to_str(tone));
    if (tone == MODEM_CONNECT_TONES_CALLING_TONE)
    {
        /* Unlike CNG (which specifically means "this is a fax machine, not
           a V.8 modem"), ITU-T V.25's calling tone (1300 Hz) is a generic
           "automatic calling device" indicator that real V.8 modems can
           send as a preliminary signal before still proceeding with normal
           CM/JM negotiation. Parking V8 here would abandon a negotiation
           the calling modem fully intends to continue — just note it and
           keep waiting for CM. */
    }
    else if (tone == MODEM_CONNECT_TONES_FAX_CNG)
    {
        /* T.30 Annex F.2: a V.34 fax source may send CNG before ANSam.
           A recipient offering V.34 half-duplex must still wait for CM;
           absence of CM is decided by the existing negotiation timeout. */
        if ((s->parms.jm_cm.modulations & V8_MOD_V34HDX)
            && (s->parms.jm_cm.call_function == V8_CALL_T30_RX
                || s->parms.jm_cm.call_function == V8_CALL_T30_TX))
            return;
        s->state = V8_PARKED;
        s->result.status = V8_STATUS_FAX_CNG_TONE_RECEIVED;
        report_event(s);
    }
    else
    {
        /* If we found a connect tone, and it isn't one of the modulated answer tones,
           indicating V.8 startup, we are not going to do V.8 processing. */
        span_log(&s->logging, SPAN_LOG_FLOW, "Non-V.8 modem connect tone detected\n");
        s->state = V8_PARKED;
        s->result.status = V8_STATUS_FAILED;
        report_event(s);
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v8_decode_rx(v8_state_t *s, const int16_t *amp, int len)
{
    int tone;

    /* This function is for pure decode, to do things like analyse recordings of V.8
       signals, to extract the messages. */
    modem_connect_tones_rx(&s->ansam_rx, amp, len);
    if ((tone = modem_connect_tones_rx_get(&s->ansam_rx)) != MODEM_CONNECT_TONES_NONE)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "'%s' recognised\n", modem_connect_tone_to_str(tone));
    }
    /*endif*/
    modem_connect_tones_rx(&s->calling_tone_rx, amp, len);
    if ((tone = modem_connect_tones_rx_get(&s->calling_tone_rx)) != MODEM_CONNECT_TONES_NONE)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "'%s' recognised\n", modem_connect_tone_to_str(tone));
    }
    /*endif*/
    modem_connect_tones_rx(&s->cng_tone_rx, amp, len);
    if ((tone = modem_connect_tones_rx_get(&s->cng_tone_rx)) != MODEM_CONNECT_TONES_NONE)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "'%s' recognised\n", modem_connect_tone_to_str(tone));
    }
    /*endif*/
    fsk_rx(&s->v21rx, amp, len);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v8_rx(v8_state_t *s, const int16_t *amp, int len)
{
    int residual_samples;
    int tone;
    uint8_t buf[3];

    //span_log(&s->logging, SPAN_LOG_FLOW, "v8_rx state %d\n", s->state);
    residual_samples = 0;
    do
    {
        switch (s->state)
        {
        case V8_WAIT_1S:
            residual_samples = modem_connect_tones_rx(&s->ansam_rx, amp, len);
            s->ci_elapsed_samples += len;
            /* Wait 1 second before sending the first CI packet */
            if ((s->negotiation_timer -= len) > 0)
                break;
            /*endif*/
            fsk_tx_restart(&s->v21tx, &preset_fsk_specs[FSK_V21CH1]);
            send_ci(s);
            s->state = V8_CI_ON;
            s->fsk_tx_on = true;
            break;
        case V8_CI_ON:
            residual_samples = modem_connect_tones_rx(&s->ansam_rx, amp, len);
            s->ci_elapsed_samples += len;
            /* Check if an ANSam or ANSam/ tone has been detected */
            if ((tone = modem_connect_tones_rx_get(&s->ansam_rx)) != MODEM_CONNECT_TONES_NONE)
            {
                handle_calling_modem_connect_tone(s, tone);
                break;
            }
            /*endif*/
            if (!s->fsk_tx_on)
            {
                s->state = V8_CI_OFF;
                s->ci_timer = milliseconds_to_samples(Te_TIMEOUT);
                s->negotiation_timer = milliseconds_to_samples(5000);
                break;
            }
            /*endif*/
            break;
        case V8_CI_OFF:
            residual_samples = modem_connect_tones_rx(&s->ansam_rx, amp, len);
            s->ci_elapsed_samples += len;
            /* Check if an ANSam or ANSam/ tone has been detected */
            if ((tone = modem_connect_tones_rx_get(&s->ansam_rx)) != MODEM_CONNECT_TONES_NONE)
            {
                handle_calling_modem_connect_tone(s, tone);
                break;
            }
            /*endif*/
            if ((s->ci_timer -= len) <= 0
                &&
                s->ci_elapsed_samples/(SAMPLE_RATE/1000) + CI_BURST_MS > CI_HOLD_FROM_MS
                &&
                s->ci_elapsed_samples/(SAMPLE_RATE/1000) < CI_HOLD_UNTIL_MS)
            {
                /* The next burst would run into the V.25 4.3 answer-tone
                   onset window.  slmodemd answering us had its ANSam start
                   at 2.20 s under our second CI burst (1.85-2.30 s), and then
                   never decoded our CM ("Time Out Waiting For CM", 6 of 6
                   live calls); without that burst it answers.  Stay silent
                   through the window and carry on repeating CI after it, for
                   a call whose answer is still to come (ringback). */
                s->ci_timer = milliseconds_to_samples(CI_HOLD_UNTIL_MS)
                            - s->ci_elapsed_samples;
                span_log(&s->logging, SPAN_LOG_FLOW,
                         "CI held through the V.25 4.3 answer-tone window\n");
            }
            else if (s->ci_timer <= 0
                     &&
                     s->ansam_rx.tone_on
                     &&
                     s->ci_tone_hold_samples < milliseconds_to_samples(CI_TONE_HOLD_MAX_MS))
            {
                /* V.8 8.1.1: CI goes on only until the answer tone is
                   detected.  The detector takes 550 ms of steady tone (or
                   three reversals) to call it ANSam, and a burst started in
                   that time lands on the answerer's ANSam: SmartLink's
                   library answering our V.34 call never decoded our CM after
                   the four CI bursts we sent into its ANSam ("Time Out
                   Waiting For CM"), and answered at once without them.  So
                   no new burst while 2100 Hz dominates the line; the cap
                   hands a tone that never resolves back to CI. */
                if (s->ci_tone_hold_samples == 0)
                    span_log(&s->logging, SPAN_LOG_FLOW,
                             "CI held: 2100 Hz on the line, awaiting the answer tone's verdict (V.8 8.1.1)\n");
                /*endif*/
                s->ci_tone_hold_samples += len;
                s->ci_timer = milliseconds_to_samples(20);
            }
            else if (s->ci_timer <= 0)
            {
                s->ci_tone_hold_samples = 0;
                /* V.8 has the calling DCE repeat CI until it detects ANSam;
                   the overall limit belongs to the modem's carrier-wait
                   timer (S7, typically 50-60 s), not to ten repetitions.  A
                   real modem sends CI through ringback, so a ten-second cap
                   gave up on any call that rang more than a few times --
                   measured dialling the RasFinder hunt group 3999, which
                   rings its ports in turn.  ME_V8_CI_REPEATS sets it
                   (default 60, roughly one repetition a second). */
                int ci_max = 60;

                if (getenv("ME_V8_CI_REPEATS")  &&  atoi(getenv("ME_V8_CI_REPEATS")) > 0)
                    ci_max = atoi(getenv("ME_V8_CI_REPEATS"));
                /*endif*/
                if (++s->ci_repetition_count >= ci_max)
                {
                    span_log(&s->logging, SPAN_LOG_FLOW, "Timeout waiting for modem connect tone\n");
                    s->state = V8_PARKED;
                    s->result.status = V8_STATUS_FAILED;
                    report_event(s);
                }
                else
                {
                    /* Try again */
                    fsk_tx_restart(&s->v21tx, &preset_fsk_specs[FSK_V21CH1]);
                    send_ci(s);
                    s->state = V8_CI_ON;
                    s->fsk_tx_on = true;
                }
                /*endif*/
            }
            /*endif*/
            break;
        case V8_AWAIT_ANSAM:
            residual_samples = modem_connect_tones_rx(&s->ansam_rx, amp, len);
            /* Check if an ANSam or ANSam/ tone has been detected */
            if ((tone = modem_connect_tones_rx_get(&s->ansam_rx)) != MODEM_CONNECT_TONES_NONE)
                handle_calling_modem_connect_tone(s, tone);
            /*endif*/
            break;
        case V8_HEARD_ANSAM:
            /* We have heard the ANSam or ANSam/ signal, but we still need to wait for the
               end of the Te timeout period to comply with the spec. */
            /* ...except that it never did.  Until the timer expires this case
               falls through into V8_CM_ON, whose "queue_contents < 10 -> send
               CM" refills the queue while the CI burst in progress is still
               draining, so CM followed CI with NO silence at all -- measured
               on every RasFinder TX tap, passing and failing alike (CI ends,
               CM's 90-bit period starts in the same 100 ms block).  V.8 8.1.1:
               "the DCE shall transmit no signal for a period Te prior to
               transmitting signal CM.  The silent period Te begins after the
               termination of the call signal"; >= 0.5 s, >= 1 s to allow
               V.25 echo-canceller disabling -- Figure 1 names Te "the silent
               period allowed for disabling of network echo-control
               equipment".  ME_V8_TE_MS=<ms> enforces it, timed from the end
               of CI.  DEFAULT OFF (legacy zero-Te) until a live A/B: the
               conformant timing has never been run against the RasFinder,
               and every call that has passed V.8 there passed without it. */
            {
                static int te_ms = -1;

                if (te_ms < 0)
                {
                    const char *v = getenv("ME_V8_TE_MS");

                    te_ms = (v  &&  *v)  ?  atoi(v)  :  0;
                }
                /*endif*/
                if (te_ms > 0)
                {
                    residual_samples = fsk_rx(&s->v21rx, amp, len);
                    if (s->fsk_tx_on)
                    {
                        /* CI still draining: Te has not begun. */
                        s->ci_timer = milliseconds_to_samples(te_ms);
                        break;
                    }
                    /*endif*/
                    if ((s->ci_timer -= len) > 0)
                        break;
                    /*endif*/
                    s->ci_timer = 0;
                }
                /*endif*/
            }
            if ((s->ci_timer -= len) <= 0)
            {
                v8_decode_init(s);
                s->negotiation_timer = milliseconds_to_samples(5000);
                fsk_tx_restart(&s->v21tx, &preset_fsk_specs[FSK_V21CH1]);
                conditionally_send_v92(s);
                /* x2's CM signature is a carrier inversion at each CM's
                   preamble (get_bit, 0x81).  Ie030002 scores the inversions
                   (DE14) and answers JM 8d, x2, or 83, not x2.  A CM that
                   follows CI's carrier has its first inversion measured
                   against it; one that starts from silence does not, and
                   since the CI hold (V.25 4.3 window) ours does: Ie030002
                   then answered 83 to the 5-octet AT\N0 CM on every call.
                   Ten marks of carrier first restore the first inversion
                   (docs/x2_implementation.md, 30 October). */
                if (s->x2_phase_reversal  &&  !s->fsk_tx_on)
                    v8_put_preamble(s);
                send_cm_jm(s);
                s->fsk_tx_on = true;
                s->state = V8_CM_ON;
                s->cm_on_samples = 0;
                s->cm_gap_samples = 0;
            }
            /*endif*/
            /* Fall through */
        case V8_CM_ON:
            residual_samples = fsk_rx(&s->v21rx, amp, len);
            if (s->got_cm_jm)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "JM recognised\n");
                /* Now JM has been detected, we send CJ and wait for 75 ms
                   before finishing the V.8 analysis. */
                fsk_tx_restart(&s->v21tx, &preset_fsk_specs[FSK_V21CH1]);
                memset(buf, 0, 3);
                v8_put_bytes(s, buf, 3);
                span_log_buf(&s->logging, SPAN_LOG_FLOW, "<CJ: ", &buf[1], 2);
                s->state = V8_CJ_ON;
                s->fsk_tx_on = true;
                break;
            }
            /*endif*/
            if ((s->negotiation_timer -= len) <= 0)
            {
                /* On packetized links it is common to clip a CM/JM burst, which
                   is why V8_CM_WAIT below accepts a single complete candidate
                   for the answering role rather than requiring the second
                   identical repeat.  The same thing happens to the CALLING
                   role's JM, and until now it failed the call outright: the
                   status went to V8_STATUS_FAILED without cm_jm_decode() ever
                   having run, so result.jm_cm.peer_modulations stayed 0 and the
                   engine reported "modulations=none" -- which reads as the peer
                   offering nothing and is in fact us never having decoded what
                   it offered.  Measured dialling a RasFinder analogue RAS over
                   SIP: roughly half the calls failed here while the peer's V.21
                   JM burst is plainly present in the receive tap.  Accept the
                   saved candidate as a last resort, exactly as the answering
                   role does; a corrupt one is rejected later by INFO0/INFO1
                   validation, where failing the whole call here cannot be. */
                if (cm_jm_decode_saved(s))
                {
                    span_log(&s->logging, SPAN_LOG_FLOW,
                             "JM recognised from single saved candidate\n");
                    fsk_tx_restart(&s->v21tx, &preset_fsk_specs[FSK_V21CH1]);
                    memset(buf, 0, 3);
                    v8_put_bytes(s, buf, 3);
                    span_log_buf(&s->logging, SPAN_LOG_FLOW, "<CJ: ", &buf[1], 2);
                    s->state = V8_CJ_ON;
                    s->fsk_tx_on = true;
                    break;
                }
                /*endif*/
                /* Timeout */
                span_log(&s->logging, SPAN_LOG_FLOW, "Timeout waiting for JM\n");
                s->state = V8_PARKED;
                s->result.status = V8_STATUS_FAILED;
                report_event(s);
            }
            /*endif*/
            /* CM is streamed without a break.  Restarting it after a short
               silence (for a detector that missed the first onset) was
               measured on the RasFinder hunt group (rf-cmr*): with a 1500 ms
               restart V.8 passed on 1 of 6 calls against 4 of 6 without. */
            if (queue_contents(s->tx_queue) < 10)
            {
                /* Send CM again */
                send_cm_jm(s);
            }
            /*endif*/
            break;
        case V8_CJ_ON:
            residual_samples = fsk_rx(&s->v21rx, amp, len);
            if (!s->fsk_tx_on)
            {
                /* V.8 (11/2000) 8.2.2: "Following CJ, the call DCE shall
                   transmit no signal for a period of 75 +- 5 ms, transmit
                   sigC and proceed".  Reporting success the moment CJ ends
                   put INFO0a about 20 ms after it, inside the answerer's own
                   8.2.3 silence; a Cisco MICA digital modem is not yet
                   listening then, never hears INFO0a, and repeats INFO0d
                   until it gives up. */
                s->negotiation_timer = milliseconds_to_samples(75);
                s->state = V8_SIGC;
            }
            /*endif*/
            break;
        case V8_SIGC:
            if ((s->negotiation_timer -= len) <= 0)
            {
                /* The V.8 negotiation has succeeded. */
                span_log(&s->logging, SPAN_LOG_FLOW, "Negotiation succeeded\n");
                s->state = V8_PARKED;
                s->result.status = V8_STATUS_V8_CALL;
                report_event(s);
            }
            /*endif*/
            break;
        case V8_CM_WAIT:
            modem_connect_tones_rx(&s->calling_tone_rx, amp, len);
            modem_connect_tones_rx(&s->cng_tone_rx, amp, len);
            if ((tone = modem_connect_tones_rx_get(&s->calling_tone_rx)) != MODEM_CONNECT_TONES_NONE)
                handle_answering_modem_connect_tone(s, tone);
            else if ((tone = modem_connect_tones_rx_get(&s->cng_tone_rx)) != MODEM_CONNECT_TONES_NONE)
                handle_answering_modem_connect_tone(s, tone);
            /*endif*/
            residual_samples = fsk_rx(&s->v21rx, amp, len);
            if (s->got_cm_jm)
            {
                /* SmartLink's V.8 receiver reports CM before its ANSam echo
                   gate is fully open.  An immediate ANSam-to-JM handoff is
                   repeatably demodulated as "... 47 6D" at its 9.6 kHz DSP
                   input.  Hold ANSam long enough to open that gate, but keep
                   600 ms of this timer in reserve.  This reproduces the
                   4.5-second answer-tone window accepted by this receiver and
                   still leaves time to validate several clean repetitions. */
                if (s->negotiation_timer > milliseconds_to_samples(600))
                {
                    s->negotiation_timer -= len;
                    break;
                }
                /*endif*/
                span_log(&s->logging, SPAN_LOG_FLOW, "CM recognised\n");

                s->result.status = V8_STATUS_V8_OFFERED;
                report_event(s);

                /* If we are simply running a V.8 end point, we can simply continue with
                   the protocol. If we are running V.8 for a gateway, we need to pause at
                   this point, to see what the other side wants to do. */
                if (s->parms.gateway_mode)
                {
                    s->state = V8_POST_CM_WAIT;
                }
                else
                {
                    /* Stop sending ANSam or ANSam/ and send JM instead */
                    fsk_tx_init(&s->v21tx, &preset_fsk_specs[FSK_V21CH2], get_bit, s);
                    /* Set the timeout for JM.  Older analogue softmodem DSPs
                       (2003-era SmartLink) can take 5-6s to validate JM before
                       they answer with CJ; 5s loses the race, so allow 10s. */
                    s->negotiation_timer = milliseconds_to_samples(10000);
                    s->state = V8_JM_ON;
                    conditionally_send_v92(s);
                    send_cm_jm(s);
                    s->modem_connect_tone_tx_timer = milliseconds_to_samples(75);
                    s->fsk_tx_on = true;
                }
                /*endif*/
            }
            else
            {
                if ((s->negotiation_timer -= len) <= 0)
                {
                    /* On packetized links it is common to clip the first CM burst.
                       If we have one complete CM candidate, accept it rather than
                       requiring a second identical repeat. */
                    if (cm_jm_decode_saved(s))
                    {
                        span_log(&s->logging, SPAN_LOG_FLOW,
                                 "CM recognised from single saved candidate\n");

                        s->result.status = V8_STATUS_V8_OFFERED;
                        report_event(s);

                        if (s->parms.gateway_mode)
                        {
                            s->state = V8_POST_CM_WAIT;
                        }
                        else
                        {
                            fsk_tx_init(&s->v21tx, &preset_fsk_specs[FSK_V21CH2], get_bit, s);
                            s->negotiation_timer = milliseconds_to_samples(5000);
                            s->state = V8_JM_ON;
                            conditionally_send_v92(s);
                            send_cm_jm(s);
                            s->modem_connect_tone_tx_timer = milliseconds_to_samples(75);
                            s->fsk_tx_on = true;
                        }
                    }
                    else
                    {
                        /* Timeout */
                        span_log(&s->logging, SPAN_LOG_FLOW, "Timeout waiting for CM\n");
                        s->state = V8_PARKED;
                        s->result.status = V8_STATUS_FAILED;
                        report_event(s);
                    }
                }
                /*endif*/
            }
            /*endif*/
            break;
        case V8_POST_CM_WAIT:
            if (s->proceed)
            {
                /* Stop sending ANSam or ANSam/ and send JM instead */
                fsk_tx_init(&s->v21tx, &preset_fsk_specs[FSK_V21CH2], get_bit, s);
                /* Set the timeout for JM */
                s->negotiation_timer = milliseconds_to_samples(5000);
                s->state = V8_JM_ON;
                conditionally_send_v92(s);
                send_cm_jm(s);
                s->modem_connect_tone_tx_timer = milliseconds_to_samples(75);
                s->fsk_tx_on = true;
            }
            /*endif*/
            break;
        case V8_JM_ON:
            residual_samples = fsk_rx(&s->v21rx, amp, len);
            if (s->got_cj  &&  s->cj_hold_samples > 0)
            {
                /* V.8 8.2.3: the answering DCE stops JM on detecting CJ, and
                   its 75 ms silence (V.34 11.2.1.2.1) runs from there.  CJ is
                   three zero octets; accepting it on the second ended JM one
                   octet (33 ms) before CJ itself had ended, so our INFO0a
                   started 42 ms after CJ.  The 27 ms preamble SpanDSP used to
                   send before INFO0a hid that from our own call modem, which
                   only starts listening at the end of its 8.2.2 silence; with
                   the one point of V.34 10.1.2.3.1 (07de727e) it heard none of
                   INFO0a and every engine-pair V.34 call fell back.  So keep
                   JM up until the third octet ends (or the carrier drops),
                   still accepting two. */
                if ((s->cj_hold_samples -= len) > 0)
                {
                    if (queue_contents(s->tx_queue) < 10)
                        send_cm_jm(s);
                    /*endif*/
                    break;
                }
                /*endif*/
            }
            /*endif*/
            if (s->got_cj)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "CJ recognised\n");
                /* Stop sending JM, flushing anything left in the buffer, and wait 75 ms */
                queue_flush(s->tx_queue);
                s->negotiation_timer = milliseconds_to_samples(75);
                s->state = V8_SIGA;
                break;
            }
            /*endif*/
            if ((s->negotiation_timer -= len) <= 0)
            {
                /* Timeout */
                span_log(&s->logging, SPAN_LOG_FLOW, "Timeout waiting for CJ\n");
                s->state = V8_PARKED;
                s->result.status = V8_STATUS_FAILED;
                report_event(s);
                break;
            }
            /*endif*/
            if (queue_contents(s->tx_queue) < 10)
            {
                /* Send JM */
                send_cm_jm(s);
            }
            /*endif*/
            break;
        case V8_SIGA:
            if (!s->fsk_tx_on)
            //if ((s->negotiation_timer -= len) <= 0)
            {
                /* The V.8 negotiation has succeeded. */
                span_log(&s->logging, SPAN_LOG_FLOW, "Negotiation succeeded\n");
                s->state = V8_PARKED;
                s->result.status = V8_STATUS_V8_CALL;
                report_event(s);
            }
            /*endif*/
            break;
        case V8_PARKED:
            residual_samples = len;
            break;
        }
        /*endswitch*/
        if (residual_samples > 0)
        {
            /* Prepare to feed these residual samples back into the next step of the
               V.8 protocol. */
            amp += (len - residual_samples);
            len = residual_samples;
        }
        /*endif*/
    }
    while (residual_samples > 0  &&  s->state != V8_PARKED);
    return residual_samples;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v8_continue(v8_state_t *s, v8_parms_t *parms)
{
    memcpy(&s->parms.jm_cm, parms, sizeof(s->parms.jm_cm));
    s->proceed = true;
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(logging_state_t *) v8_get_logging_state(v8_state_t *s)
{
    return &s->logging;
}
/*- End of function --------------------------------------------------------*/

static int v8_ansam_start_delay_ms(void)
{
    return 750;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v8_restart(v8_state_t *s, bool calling_party, v8_parms_t *parms)
{
    memcpy(&s->parms, parms, sizeof(s->parms));
    memset(&s->result, 0, sizeof(s->result));

    s->result.status = V8_STATUS_IN_PROGRESS;
    s->proceed = false;
    s->result.send_ci = s->parms.send_ci;
    s->result.modem_connect_tone = MODEM_CONNECT_TONES_NONE;
    s->result.v92 = -1;
    s->result.jm_cm.modulations = s->parms.jm_cm.modulations;
    s->result.jm_cm.call_function = s->parms.jm_cm.call_function;
    s->result.jm_cm.nsf = -1;
    s->result.jm_cm.t66 = -1;

    s->modulation_bytes = 3;

    s->ci_timer = 0;
    s->calling_party = calling_party;
    modem_connect_tones_rx_init(&s->ansam_rx, MODEM_CONNECT_TONES_ANS_PR, NULL, NULL);
    /* A calling DCE that takes ANSam sends CM and waits for JM (V.8 8.1);
       with no JM it never leaves V.8.  So a false ANSam costs little here,
       and a real one with an impairment 8-10 dB below it must not be missed:
       the original Ie030002 I-modem's ANSam carries that until its echo
       canceller settles, and at the default purity (1/6) we heard it only
       after the I-modem had given up (docs/x2_implementation.md). */
    modem_connect_tones_rx_set_notch_ratio(&s->ansam_rx, 3);
    modem_connect_tones_rx_init(&s->calling_tone_rx, MODEM_CONNECT_TONES_CALLING_TONE, NULL, NULL);
    modem_connect_tones_rx_init(&s->cng_tone_rx, MODEM_CONNECT_TONES_FAX_CNG, NULL, NULL);
    v8_decode_init(s);
    if (s->calling_party)
    {
        if (s->parms.send_ci)
        {
            s->state = V8_WAIT_1S;
            s->negotiation_timer = milliseconds_to_samples(1000);
            s->ci_repetition_count = 0;
            s->ci_elapsed_samples = 0;
            s->ci_tone_hold_samples = 0;
        }
        else
        {
            s->state = V8_AWAIT_ANSAM;
        }
        /*endif*/
        fsk_tx_init(&s->v21tx, &preset_fsk_specs[FSK_V21CH1], get_bit, s);
        s->modem_connect_tone_tx_timer = milliseconds_to_samples(75) + 2;
    }
    else
    {
        /* Send the ANSam or ANSam/ tone, after an initial silent hold so a
           leading V.25 calling tone from the calling modem (1300 Hz,
           0.5-0.7s ON) has room to finish before our own tone starts
           overlapping it on a line with no echo cancellation. */
        s->state = V8_CM_WAIT;
        s->ansam_start_delay_timer = milliseconds_to_samples(s->parms.ansam_no_delay ? 0 : v8_ansam_start_delay_ms());
        /* Extend the CM-wait budget by the delay, so it doesn't eat into
           the time actually available for ANSam/CM once it starts. */
        s->negotiation_timer = milliseconds_to_samples(200 + 5000) + s->ansam_start_delay_timer;
        modem_connect_tones_tx_init(&s->ansam_tx, s->parms.modem_connect_tone);
        s->modem_connect_tone_tx_timer = milliseconds_to_samples(75) + 1;
    }
    /*endif*/
    if (s->tx_queue)
        queue_free(s->tx_queue);
    /*endif*/
    if ((s->tx_queue = queue_init(NULL, 1024, 0)) == NULL)
        return -1;
    /*endif*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(v8_state_t *) v8_init(v8_state_t *s,
                                   bool calling_party,
                                   v8_parms_t *parms,
                                   v8_result_handler_t result_handler,
                                   void *user_data)
{
    if (s == NULL)
    {
        if ((s = (v8_state_t *) span_alloc(sizeof(*s))) == NULL)
            return NULL;
        /*endif*/
    }
    /*endif*/
    memset(s, 0, sizeof(*s));
    span_log_init(&s->logging, SPAN_LOG_NONE, NULL);
    span_log_set_protocol(&s->logging, "V.8");
    s->result_handler = result_handler;
    s->result_handler_user_data = user_data;

    v8_restart(s, calling_party, parms);
    return s;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v8_release(v8_state_t *s)
{
    return queue_free(s->tx_queue);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v8_free(v8_state_t *s)
{
    int ret;

    ret = v8_release(s);
    span_free(s);
    return ret;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
