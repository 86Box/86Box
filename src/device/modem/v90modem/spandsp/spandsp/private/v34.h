/*
 * SpanDSP - a series of DSP components for telephony
 *
 * private/v34.h - ITU V.34 modem
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2009 Steve Underwood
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

#if !defined(_SPANDSP_PRIVATE_V34_H_)
#define _SPANDSP_PRIVATE_V34_H_

/* Self-contained (plain floats, no spandsp types), so including it here
   costs nothing to the other users of this header. */
#include "v34_gardner.h"
#include "v34_carrier.h"

/*! The number of taps in the info data transmit pulse shaping filter */
#define V34_INFO_TX_FILTER_STEPS            9
#define V34_TX_FILTER_STEPS                 21
/* The primary and control channel modulators share one RRC ring. */
#define V34_TX_RRC_RING_STEPS               ((V34_TX_FILTER_STEPS > V34_INFO_TX_FILTER_STEPS)  ?  V34_TX_FILTER_STEPS  :  V34_INFO_TX_FILTER_STEPS)

#define V34_RX_FILTER_STEPS                 27
#define V34_RX_PULSESHAPER_COEFF_SETS       192
/* Per-call cap on the receiver's T/2 eye flips (v34rx.c); shared so the
   transmitter's Phase 4 conditioning can reserve flips for Phase 4. */
#define V34_RX_EYE_MAX_FLIPS                4
#define V34_RX_CC_PULSESHAPER_COEFF_SETS    12

#define V34_EQUALIZER_PRE_LEN               63
#define V34_EQUALIZER_POST_LEN              63
#define V34_EQUALIZER_MASK                  127

/* V.90 upstream DATA receiver.  The bearer remains 8 kHz; only this private
   receive branch runs at 9.6 kHz so 3200 baud is exactly three samples/T. */
#define V34_V90_T3_HILBERT_TAPS             63
#define V34_V90_T3_RESAMPLE_TAPS            33
#define V34_V90_T3_RRC_TAPS                 97
/* T/3-spaced fractionally spaced equalizer.  Seven taps (a bit over two
   symbols) left the B1 template's (39,5) arriving as (33.9,4.3) -- errors of
   four to five units against a constellation spacing of two, which is
   hopeless for 31200 and is why the upstream decoded to white.  A 98.6%
   *energy* fit sounds close and is not: 1.4% of a symbol power of 700 is
   about 3.2 rms.  21 taps spans seven symbols and is still well determined
   by B1's 128 symbols (42 unknowns, 256 equations). */
#define V34_V90_T3_FSE_TAPS                 21
/* The FSE's length is per call (v90_t3_fse_taps), up to this.  At 3429 baud
   (V.90 6.2, opt-in) 21 taps capped the D-Modem Broadcom row's upstream at
   27.5 dB and 41 taps reach 35.7 dB on the same tap; the band runs to within
   155 Hz of the bearer's 4 kHz Nyquist and seven symbols cannot equalise its
   edges.  41 is the default at 3000/3200 too since 2026-12-12: live on
   v90ras (D-Modem Agere/Broadcom/Intel/ESS, 3 rounds alternated) it took
   Agere and Broadcom from 28800 to 31200 up (4-point SNR 34 -> 38 dB) and
   kept ESS at 31200 without a 9.6 step down.  V90_T3_FSE_TAPS overrides. */
#define V34_V90_T3_FSE_TAPS_MAX             41
/* Retain the B1 waveform until the CP-bitstream E detector catches up
   (V.90 9.4.2.4-.5). The SmartLink corpus needed only ~5100 T/3 samples,
   but the direct Apple pair (2026-10-17) detected E over six seconds late:
   8192 samples discarded B1 before the first search. The identical native
   recording acquires at 99.8% fit with an early replay handover.

   131072 samples retain 13.65 s at 3200 baud, covering the existing 120000
   sample search-back window plus its forward/processing margin. These two
   complex rings cost 2 MiB together; they retain observations only and do
   not delay, insert or remove bearer samples. See docs/apple_usb_modem_sm56.md.

   Rebuild ALL SpanDSP and repository objects after changing this geometry:
   a partial rebuild uses stale private-structure offsets. */
#define V34_V90_T3_RAW_SIZE                 131072
/*! Samples in the window the DIL-mode S watch slides (20 ms). */
#define V34_V90_DIL_S_WINDOW                160

/* Ja capture geometry.  A RING of V34_JA_CAPTURE_BITS bits, packed 8 to a
   byte.  The *_len counters keep counting TOTAL bits appended -- they are not
   clamped to the ring -- so a caller can tell "the window is full" from "the
   peer stopped talking", and the engine's re-search throttle still has a
   monotonic quantity to key on.  Use v34_ja_window_bits()/v34_ja_window_get()
   to read; they translate a position within the retained window to a ring slot.

   Sized from what the decode actually consumes, not from how long Ja runs.  A
   full DIL descriptor on this peer is ~1701 bits (N=144), and
   v90_dil_try_repeated_frames() votes across up to V90_JA_VOTE_MAX_REPEATS (6)
   of them, so the decode never looks further back than ~10200 bits; the
   comment on that constant puts the peer's whole Ja window at ~1.62 s (~7800
   bits).  16384 is 1.6x the voting span and 2.1x the peer's entire Ja burst.

   It used to be 65536 with no wrap, which is why the captures saturated: the
   descriptor can start late (one measured case at bit 16340), so the buffer
   was sized for the OFFSET to the frame rather than for the frame.  A ring
   does not need that -- the search runs every ME_V90_DIL_HYP_RETRY_BITS (512)
   new bits, so a descriptor is scanned ~32 times before it ages out. */
#if defined(V34_FIXED_POINT)
#include "v34_fixed.h"
#endif

#define V34_JA_CAPTURE_BITS                 16384
#define V34_JA_CAPTURE_BYTES                (V34_JA_CAPTURE_BITS/8)

static __inline__ int v34_ja_bit_get(const uint8_t *cap, int bit)
{
    return (cap[bit >> 3] >> (bit & 7)) & 1;
}

static __inline__ void v34_ja_bit_set(uint8_t *cap, int bit, int value)
{
    uint8_t m = (uint8_t) (1u << (bit & 7));

    if (value & 1)
        cap[bit >> 3] |= m;
    else
        cap[bit >> 3] &= (uint8_t) ~m;
}

/* Append one bit to the ring.  total is the running count of bits EVER
   appended; it is the caller's and is not clamped. */
static __inline__ void v34_ja_append(uint8_t *cap, int total, int value)
{
    v34_ja_bit_set(cap, total % V34_JA_CAPTURE_BITS, value);
}

/* How many bits the ring still holds, given the total ever appended. */
static __inline__ int v34_ja_window_bits(int total)
{
    return (total < V34_JA_CAPTURE_BITS) ? total : V34_JA_CAPTURE_BITS;
}

/* Read position i of the retained window, oldest first. */
static __inline__ int v34_ja_window_get(const uint8_t *cap, int total, int i)
{
    int base = (total < V34_JA_CAPTURE_BITS) ? 0 : (total % V34_JA_CAPTURE_BITS);

    return v34_ja_bit_get(cap, (base + i) % V34_JA_CAPTURE_BITS);
}
#define V34_V90_T3_RAW_MASK                 (V34_V90_T3_RAW_SIZE - 1)
#define V34_V90_T3_B1_MAX_SYMBOLS           256
#define V34_V90_T3_GAIN_TRIALS              33
/* The widest superframe (j) any V.34 symbol rate uses, so the upstream
   phase search knows how many candidates it can ever have to try. */
#define V34_MAX_SUPER_FRAME_PHASES          8
/* Mean square distance to the constellation above which the upstream timing
   loop holds still: its detector needs symbols that mean something, and 2/3
   is what symbols unrelated to the lattice give. */
#define V34_V90_T3_TIMING_TRACK_ERR         0.35f

/*! Two estimates of that distance are kept.  The slow one (1/256 per symbol,
    80 ms at 3200 baud) is what the frame-phase logic and the logs read: it
    describes how the call is going.  The fast one is what the adaptive
    elements gate on, and the difference matters more than it sounds.  A slip
    shuts the eye in a single symbol; with only the slow estimate, the
    decision-directed LMS goes on adapting HARD onto wrong decisions for the
    hundred symbols the average takes to notice, and by the time the slip
    search runs, the filter it would search with has already been walked off
    -- which is why the search used to come back with every candidate offset
    scoring the same 0.65 and nothing to choose between them. */
#define V34_V90_T3_ERR_FAST_SHIFT           16.0f

/*! Percentage of shell-mapping frames whose index r0 did not fit in k bits,
    above which the frame phase is wrong.  9.6.3.3 builds r0 from the ring
    indices of eight 2D symbols that belong together and the transmitter's own
    construction bounds it, so an index that does not fit cannot have come
    from a correctly grouped frame.

    This is the only frame-phase evidence that owes nothing to what the peer
    is sending, and that matters because the obvious metric lies: the soak
    pattern is mostly digits, and '0' is 0x30, which LSB-first between a zero
    start bit and a one stop bit is three ones in ten -- so a PERFECT decode
    of it reads 30-40% ones and a rule that releases a lock below 70% throws
    away exactly the decodes it is there to keep.  Measured over round1:
    correct-phase windows read 0% in 194 of 202 and never above 3%, while
    wrong-phase windows read 3% or more in 92 of every 100. */
#define V34_V90_T3_SHELL_BAD_PCT            3
/*! A STANDING lock is judged on accumulated frames, not one window.  A noisy
    upstream overflows the occasional index at the correct phase too: the
    Diva 4BRI's 31200 upstream (decision error 0.15, SNR 36.6 dB, LAPM up)
    read 0,0,0,0,1,1,2 bad over ~61-frame windows (4 of ~430, 0.9%), and the
    2-of-61 window hit 3% and released a lock that was carrying LAPM.  Every
    one of three 2026-11-10 calls died that way: release, a sweep that could
    not tell phases apart on flags, a "discontinuity", then a 9.6 resync the
    peer answered by retraining to V.34.  Over 240 frames a wrong phase
    (4-13% per frame, above) reads >= 4% with probability 0.5-1, and a 0.9%
    correct phase reads >= 4% (10 bad, mean 2.2) with probability ~4e-4. */
#define V34_V90_T3_LOCK_MIN_FRAMES          240
#define V34_V90_T3_LOCK_BAD_PCT             4
/*! One window this bad is a wrong phase whatever the noise: with ~61
    frames it is 12 or more bad. */
#define V34_V90_T3_LOCK_FAST_BAD_PCT        20
/*! HDLC flags (01111110, V.42 8.1.1 / ISO 3309) per thousand descrambled
    bits at or above which the frame phase counts as right.  An idle LAPM
    link sends back-to-back flags: 125 per mille at the right grouping.  The
    ones fraction cannot see grouping (a wrong one permutes bits within a
    frame, 71-75% ones at every offset of the 2026-11-10 sweep), but it does
    break the flag pattern: a random stream at 75% ones matches it ~11 times
    per thousand. */
#define V34_V90_T3_FLAG_LOCK_PERMIL         60
/*! A lost RTP packet reaches the receiver as a frame of one repeated fill
    octet (sip_modem.c keeps the sample count), and a live upstream at rms
    ~1800 never repeats one value this many times.  Symbols whose equalizer
    window touches such a run are still decoded -- the frame count must
    advance -- but nothing adapts on them and nothing counts them towards a
    slip, a loss or a frame-phase verdict.  Measured live 2026-11-10: a 30 s
    burst of 26 lost packets (20-40 ms holes) walked the equalizer to 0.22,
    the holes then read as a discontinuity, and the 9.6 that followed never
    reacquired B1 while packets kept dropping; LAPM gave up (N400). */
#define V34_V90_T3_ERASE_MIN_RUN            16
/*! Longer than this is not packet loss (a peer's retrain silence reads the
    same): stop treating it as an erasure and let the loss logic see it. */
#define V34_V90_T3_ERASE_MAX_RUN            960
/*! Symbols after an erasure during which shell frames are not counted: the
    Viterbi traceback (15 4D pairs) plus two mapping frames. */
#define V34_V90_T3_ERASE_SHELL_HOLD         64
/* Distance from the constellation below which the equalizer is considered
   demonstrably good and worth snapshotting, and the number of consecutive
   symbols above the tracking threshold before the snapshot is restored --
   about a second at 3200 baud, long enough not to fire on a burst. */
#define V34_V90_T3_FSE_KEEP_ERR             0.20f
/*! The snapshot and restore thresholds as multiples of the receiver's own
    settled error, and the range they are clamped to.  A fixed threshold
    cannot work here because the settled figure is a property of the line:
    measured on the SmartLink rig it is 0.165-0.22, so V34_V90_T3_FSE_KEEP_ERR
    sits inside the normal operating range and the restore fires on a working
    receiver -- after which it puts back taps from 3200 symbols ago, which
    raises the error, which triggers the next restore.  Measured on
    reference-data/artifacts/goal-v90-073744Z: 287 restores, the first at 4.2 s with the
    error at a healthy 0.213, and the error never below 0.3 again in the
    remaining 107 seconds of the call. */
#define V34_V90_T3_FSE_KEEP_MULT            1.30f
#define V34_V90_T3_FSE_LOST_MULT            2.20f
#define V34_V90_T3_FSE_KEEP_MIN             0.10f
#define V34_V90_T3_FSE_KEEP_MAX             0.45f
#define V34_V90_T3_FSE_LOST_MIN             0.35f
#define V34_V90_T3_FSE_LOST_MAX             0.60f
/*! Symbols of settled running used to establish that baseline. */
#define V34_V90_T3_ERR_BASE_SYMBOLS         3200
/*! Distance from the constellation at which the upstream is judged to have
    lost carrier, and how many consecutive symbols it must hold for.  2/3 is
    the value for symbols bearing no relation to the lattice, so 0.55 is well
    clear of a merely noisy eye; a second at 3200 baud is far longer than any
    burst, and short against the 48 s this link runs clean for. */
#define V34_V90_T3_LOST_ERR                 0.55f
#define V34_V90_T3_LOST_SYMBOLS             3200
/*! In-band received power (after the T/3 RRC, ahead of the FSE and the
    blind loop) below this fraction of its settled value also counts towards
    the lost run: 20 dB down is a mute, not a noisy eye.  The decision error
    alone cannot say so -- the CMA loop lifts whatever is left to
    constellation power, and on an A-law mute (idle 0xD5, +8) the 41-tap
    filter's output read 0.55-0.65 against LOST_ERR 0.55, so loss came 4.1 s
    after the squelch instead of 1.0 s, and in a 1 s mute never. */
#define V34_V90_T3_LOST_POWER_RATIO         0.01f
/*! A discontinuity is reported before the one-second carrier-loss timer when
    this many consecutive early slip searches cannot find a viable local
    timing solution.  Three 48-symbol windows are about 45 ms at 3200 baud:
    long enough to reject an isolated burst, but early enough to begin the
    V.90 9.6 / V.34 11.6 training-and-B1 resynchronization while the peer can
    still decode its opener. */
#define V34_V90_T3_RESYNC_MISSES            3
#define V34_V90_T3_RESYNC_ERR_MIN           0.50f
#define V34_V90_T3_RESYNC_ERR_MULT          2.0f
/*! The same three figures for the plain V.34 data mode, which had no read on
    its own health at all.  Same threshold and the same reasoning: 2/3 is the
    mean squared distance for symbols bearing no relation to 9.x's odd-integer
    grid, so 0.55 is well clear of a merely noisy eye.  The settle window
    keeps B1 and the first moments after it out of the judgement. */
#define V34_DATA_LOST_ERR                   0.55f
#define V34_DATA_LOST_SYMBOLS               3200
#define V34_DATA_LOST_SETTLE_SYMBOLS        3200
/* Time constant of the data-mode SNR averages, and the symbols a reading
   needs before v34_get_data_snr_db() reports it (B1's settle plus three time
   constants). */
#define V34_DATA_SNR_EMA_SYMBOLS            4096.0f
#define V34_DATA_SNR_MIN_SYMBOLS            16000
/*! T/3 samples of fresh wire between two acquisition attempts, and the most
    attempts to make.  Together they sweep the window forward over the
    seconds after E, which is where a B1 the first attempt missed will be. */
#define V34_V90_T3_ACQ_RETRY_GAP            4800
/*! A window that held no B1 at all (in-sample fit under 0.95) says nothing
    about the samples after it, so the next look need not wait half a second
    for a fresh 4800: it covers only the new wire, 125 ms of it, and costs a
    few hundred coarse positions instead of a rescan of the whole ring.  The
    count keeps the same 28800-sample reach as six full windows.  A B1 that
    arrives 0.7 s after the E anchor (the Apple rig's loop delay) used to wait
    for the second full window, 1.05 s after the anchor. */
#define V34_V90_T3_ACQ_FAST_GAP             1200
#define V34_V90_T3_ACQ_FAST_MAX             24
/*! T/3 samples (20 ms at 9600 Hz, one RTP packet) between two passes of the
    B1 template search, and the most data symbols one call of the emitter may
    produce.  pjmedia sends our next packet only when the receive callback
    returns, so work done in one callback is a hole in our transmit; against
    the RasFinder's AudioCodes a 107 ms one moved its playout -- and so our
    echo -- 80 ms later, mid-call (docs/v90_rasfinder_phase4.md, 2026-10-16). */
#define V34_V90_T3_ACQ_STEP_GAP             192
/*! T/3 samples between two STEPS of the B1 search (a template, a trellis
    state, a stage of the 4-point training).  One packet apart was not far
    enough: a step is a 28-33 ms media callback on the CT 117 host, the next
    transmit tick starts that much less 20 ms late, and with a step in every
    packet the lateness adds up.  CX93001 through an AudioCodes, 2026-11-12:
    three steps in three packets, ticks 0.1, 14.0, 27.1 and 37.7 ms late, the
    gateway moved its playout and with it our echo by +25 ms ("echo moved +200
    samples") and the upstream read white until the canceller followed, on
    one call for the 30 s it lasted.  Three packets apart, one step's 13 ms is
    made up before the next.  V.90 only: K56flex and x2 keep the one-packet
    gap (V34_V90_T3_ACQ_STEP_GAP).  The search runs 20-30 steps, so this puts
    V.90 acquisition about 1.1 s later (MT9234 replays), and the K56flex
    56000 +10 ppm pair, which has no live evidence for the change, loses its
    downstream payload at the later acquisition. */
#define V34_V90_T3_ACQ_STEP_SPACING         576
#define V34_V90_T3_EMIT_BUDGET              1
/*! Few, because the fallback has to be REACHABLE.  Holding out for a good
    acquisition is only safe if settling for the best one seen costs a couple
    of seconds rather than the call: measured live on 2026-08-21, a first
    version at 24 retries rejected the same window seventeen times over a
    fifteen-second call, never reached the fallback, and delivered no upstream
    at all -- worse than the poor acquisition it was refusing.  At six the
    worst case is the old behaviour about three seconds later.

    Retries are also worth little on this peer, and it is worth knowing why
    before raising this again: B1 sits about 0.35 s past the E anchor, which
    the very first search window already covers, so a later window does not
    contain B1 at all.  What the retries buy is another look at the SAME B1
    with more of the wire either side of it, not a different B1. */
#define V34_V90_T3_ACQ_MAX_RETRIES          6

/*! Symbol quality at which the frame-phase sweep is allowed to run without
    waiting for marks to prove the line has idle in it.  An open constellation
    with white bits is precisely a frame-phase fault. */
#define V34_V90_T3_SWEEP_ERR                0.15f

/*! How far above its own settled error the eye may be before the frame-phase
    machinery -- both the release rule and the sweep steps -- stops believing
    what it reads.

    Neither piece of evidence the phase logic uses survives a shut eye.  The
    shell-index check owes nothing to what the peer is SENDING, which is why
    it replaced the ones fraction, but it owes everything to the symbols being
    right: 9.6.3.3's r0 is built from eight ring indices, and a ring index the
    noise moved puts r0 out of range exactly as a wrong grouping does.  The
    sweep score is worse off still -- on white symbols every candidate reads
    the same, so stepping is a walk, and each step resets the Viterbi state.

    Measured on reference-data/artifacts/goal-matrix-115515Z/rate28800-r1: the receiver ran
    19 s at 0.10-0.12 from the lattice with 0% bad shell frames, met a
    transient that took it to 0.28, released the lock on the 4% bad frames
    that transient produced, and then swept -- stepping the phase every
    0.1 s on symbols already at 0.6 -- and never recovered in the 95 s that
    remained.  That one collapse is the whole of the "28800 is anomalously
    bad" reading in docs/v90_upstream_rate_matrix.tsv: it is not the
    constellation, it is the highest rate whose eye is good enough to lock
    and tight enough for a transient to look like a phase fault.

    A phase that is genuinely wrong leaves the symbols CLEAN -- 0.10 with 50%
    ones is the case this machinery exists for -- so gating it on eye health
    costs it nothing it could ever have fixed. */
#define V34_V90_T3_PHASE_TRUST_MULT         1.30f

/*! How far above its own settled error the decision-directed LMS may still
    adapt, as a multiple of that error; 0 disables the test and leaves only
    the absolute one, which is the default because a baseline-relative gate
    was MEASURED to be much worse here.

    The plain V.34 data mode needed exactly this gate -- there the DD-LMS is a
    ratchet that turns one disturbance into a permanent collapse -- so it is
    the obvious thing to reach for, and on this path it is wrong.  Swept on
    reference-data/artifacts/goal-matrix-115515Z/rate28800-r1, whose settled error is 0.096:
    the absolute gate alone holds the call clean for 19.7 s, while multiples
    of 3.0, 2.0 and 1.5 all collapse it after 2.0 s.  The adaptation between
    two and four times the settled error is not the receiver walking off -- it
    is what keeps it on. */
#define V34_V90_T3_DD_GATE_MULT             0.00f

/*! Blind recovery.  Symbols the eye must stay shut for before the
    constant-modulus loop takes the taps over (half a second at 3200 baud, far
    longer than any burst and short against the minute-plus a collapse used to
    cost), the step it adapts at, and the most episodes allowed in a call so a
    receiver that cannot be recovered does not spend the call being stirred. */
#define V34_V90_T3_CMA_START_RUN            1600
#define V34_V90_T3_CMA_MU                   0.05f
#define V34_V90_T3_CMA_MAX_EPISODES         64
/*! Mean symbol power above which the receiver is diverged rather than merely
    wrong, and every reading taken from its output is meaningless.

    The lattice distance is the receiver's own health metric and it is NOT
    scale-invariant at the top end: the decision is 2*floorf(y/2) + 1, and a
    float32 above 2^24 has no fractional part left, so EVERY symbol lands
    exactly on the grid and the distance reads ~0.  Measured while developing
    the blind-recovery loop below: a run whose taps had run away to a mean
    symbol power of 1.5e20 reported "decision error 0.0078, receive SNR
    222.9 dB" for 75 seconds and looked, to every summary built on that
    figure, like the best call ever recorded.  Any constellation V.34 defines
    sits under 2000, so five thousand is far above a working receiver and far
    below the range where the metric silently inverts. */
#define V34_V90_T3_DIVERGED_POWER           5000.0f
/*! Symbols the LOCAL transmitter is run for to measure the dispersion
    constant at the B1 handover.  It is a property of the constellation, so it
    is known there and never measured from the wire -- measured from received
    symbols it both needs a settled call, which a call that collapses early
    never provides, and can feed back on the blind loop's own output (it
    reached 2.6e10 that way on rate28800-r2 before this was fixed). */
#define V34_V90_T3_CMA_MEASURE_SYMBOLS      32000
/*! Symbols one blind episode may run for before it is abandoned. */
#define V34_V90_T3_CMA_MAX_SYMBOLS          1600

/*! How many exhaustive sweeps a call may run off the symbol-quality gate.
    A full sweep is 112 candidates at a short window each -- worth spending to
    escape a phase that is simply wrong, but not worth repeating for ever, and
    measurably costly on a call whose phase was right all along. */
#define V34_V90_T3_SWEEP_EPISODES           2

/*! Frame-phase confirmation.  A wrong grouping cannot produce a shell index
    that fits k bits (9.6.3.3), but it only FAILS to fit on some frames: the
    measured overflow rate of a wrong phase is 4-13% per frame, so the
    probability it reads clean over N frames is about (1-q)^N.  At the coarse
    window's ~15 frames that is 0.96^15 = 0.54 -- a coin toss, and exactly the
    ~50% of candidates seen scoring zero on a live call.  At 120 frames it is
    0.96^120 = 0.007.  So confirm over a window long enough to hold that many
    mapping frames, and require the frames to actually be there. */
#define V34_V90_T3_CONFIRM_BITS             9600
#define V34_V90_T3_CONFIRM_MIN_FRAMES       100
/*! A coarse window must carry at least this many frames before "zero bad" is
    treated as evidence at all -- with none, zero bad and no evidence print
    the same. */
#define V34_V90_T3_COARSE_MIN_FRAMES        8
/*! How many mapping frames of evidence must accumulate before the receiver
    will believe the phase it is on is wrong and start a sweep. */
#define V34_V90_T3_WRONG_MIN_FRAMES         120

/*! Symbols after B1 used to check that an acquisition generalises. */
#define V34_V90_T3_VALIDATE_SYMBOLS         256

/*! B1 template positions the wire may disagree with before the template is
    simply the wrong one: one mapping frame.  A Diva card's B1 after a
    digital-initiated V.90 9.6 renegotiation differs from 10.1.3.1/V.34's in
    its final 4D symbol only (2026-11-19), and least squares lets those two
    symbols -- 58 grid units out -- bend the whole fit. */
#define V34_V90_T3_B1_MISMATCH_MAX          8
/*! A position is a mismatch when its fit residual is this many times the
    median residual and at least V34_V90_T3_B1_MISMATCH_MIN (squared grid
    units: 4 is one lattice step, i.e. a different constellation point). */
#define V34_V90_T3_B1_MISMATCH_RATIO        25.0
#define V34_V90_T3_B1_MISMATCH_MIN          4.0

/*! The out-of-sample symbols have to land at least this close to the
    lattice, and carry no more than this multiple of the B1 template's own
    power, for the fit to be believed.  A good acquisition measured 0.002 at
    the template's power; the live failure measured 0.66 at a hundred times
    it. */
#define V34_V90_T3_VALIDATE_ERR             0.40f
#define V34_V90_T3_VALIDATE_POWER_RATIO     4.0f

/*! What a GOOD acquisition looks like: out-of-sample distance as a FRACTION
    of the symbol power that carries it.

    V34_V90_T3_VALIDATE_ERR is a last-resort gate, set wide enough to tell a
    real acquisition (0.002) from a hopeless one (0.66), and at 0.40 it lets
    through everything in between.  Live that is the whole problem: measured
    across four consecutive calls against the d-modem rig on 2026-08-21,
    EVERY acquisition landed at 0.118 to 0.125 and every one of those calls
    then ran its entire length at a symbol error of about 0.11 -- far above
    the 0.05 the shell decode needs -- while the same recorded audio replayed
    offline acquires at 0.002 and holds a median of 0.002.  The retry
    machinery that exists for exactly this never fired, because 0.125 passes
    0.40.

    An ABSOLUTE distance cannot be the gate, and this was measured rather
    than reasoned: the offline T/3 regression runs at 21600, where a fit of
    99.9-100% honestly reads 0.053 to 0.074 -- so a fixed 0.05 rejects a
    perfect acquisition.  The same rate-dependence already bit the power half
    of this check once; see the comment there about a constant ratio
    rejecting a perfect acquisition.

    Divided by the symbol power it carries, the three populations separate
    cleanly, and this is the natural normalisation because the ratio is
    simply the inverse SNR:

        21600 loopback, fit 99.9-100%    0.053-0.074 / 93-120  = 0.00058-0.00061
        9600 live audio replayed, good   0.002       / 7.1     = 0.00028
        9600 live, the poor acquisition  0.125       / 7.2     = 0.0174

    0.002 sits at the geometric middle of the tightest gap (at 21600 a closed
    eye reads 0.67/120 = 0.0056, a good one 0.00061), so it has about a
    factor of three either side at the worst rate. */
#define V34_V90_T3_ACQ_GOOD_SNR             0.002f

/*! ...and, whatever the power, no further from the lattice than this.  The
    ratio above cannot see a white constellation at a high rate: white is
    0.667 from the odd-integer grid at ANY power, and at 31200 the symbol
    power is about 700, so white reads 0.00095 and passes 0.002.  Live
    against the Diva cards (2026-11-10, ctrl 8) every re-acquisition after a
    retrain or a 9.6 renegotiation that then lost the upstream was accepted
    on its first window at 0.392-0.646 (call i8-2: 0.546 at power 709, "good"
    by the ratio), while every acquisition that held read 0.036-0.176.  0.30
    splits them with a margin either side; 21600 loopback reads 0.053-0.074. */
#define V34_V90_T3_ACQ_GOOD_DIST            0.30f

/*! ...unless the error has the SHAPE of a real constellation.  A white one
    puts each axis's error uniform on [-1, 1), so half the components land
    within 0.5 of the grid at any power; a real one peaks at zero however
    noisy.  The hardware Courier's 28800 upstream is real and noisy (about
    35 dB; LAPM clean) and reads 0.336-0.405 from the grid, so 0.30 refused it
    and the call retrained into V.34.  Replayed on CT 117 (2026-11-17): Courier
    69.7-77.7% near, held 31200 acquisitions 88.9-92.6%, white windows
    46.7-50.6%.  60% sits in that gap; the distance cap keeps a half-white
    window out. */
#define V34_V90_T3_ACQ_GOOD_NEAR            0.60f
#define V34_V90_T3_ACQ_NEAR_MAX_DIST        0.50f

/*! Symbols off the constellation before a slip search runs.  A slip is a
    step, not a drift, so this only has to be long enough not to fire on a
    noise burst -- and it must be SHORT, because everything that goes wrong
    after a slip goes wrong while this is counting.

    The peer really does slip whole samples: tools/measure_timing_slips.py
    reads the transmitter's symbol epoch straight off the wire, out of the
    phase of the symbol-rate line in the squared analytic envelope, and on
    reference-data/artifacts/dmodem-soak-0821-rounds/round1 it steps by exactly one sample
    28 times in 290 s -- a net 7.2 ppm, and in bursts of three a second
    apart.  A receiver that takes a second to answer one of those has two
    more on top of it before it has finished, and two slips corrected as one
    is a whole-symbol move: the lattice cannot tell +2 samples from -1, so
    the correction lands a symbol out and the frame phase goes with it.
    Measured before this was shortened: the call decoded perfectly for 68 s,
    hit a burst of three, and was still white 145 s later with the wire
    provably quiet in between. */
#define V34_V90_T3_SLIP_RUN                 48

/*! Symbols of recent history each candidate offset is scored over. */
#define V34_V90_T3_SLIP_WINDOW              192

/*! How far either side of the current position a slip search may look, in
    THIRDS of a sample.  The score a candidate is judged on is the distance
    from the equalized symbols to the lattice, and that measure is periodic
    in one symbol -- three samples at T/3 -- because a whole-symbol shift
    still lands every symbol on the constellation.  So the distinct sampling
    positions all lie within one symbol of the current one, and searching
    wider does not find anything new: it only offers the same minimum again
    under a label three samples away, and adopting THAT inserts or drops a
    whole symbol.

    The unit here is a SIXTH of a T/3 sample, and +/-9 of them is exactly the
    half symbol either side that covers every distinct position once.  The
    step has to be finer than a third, because the quantum the peer slips by
    is one 8 kHz sample, and at 3200 baud that is 1.2 of these T/3 samples --
    a third-of-a-sample grid has no point within 0.13 of it.

    Measured on reference-data/artifacts/dmodem-soak-0821-rounds/round1: with the search
    running to +/-3 samples, 46 of 81 corrections on one call were an
    equivalent offset a whole symbol out -- 36 of them "+2.67", which is
    -0.33 plus one symbol.  Each moved the shell decoder's position within
    the data frame, and the frame-phase sweep cannot undo that because it
    searches frame LABELS, not single symbols.  The call decoded at 100%
    ones for 69 s and then never read above 59% again, with the symbols
    themselves clean for 237 of the remaining windows. */
#define V34_V90_T3_SLIP_SPAN                9

/*! A candidate has to put the symbols this close to the lattice to be
    adopted; anything worse is not a recovered slip. */
#define V34_V90_T3_SLIP_ACCEPT_ERR          0.45f

/*! Multiple of the receiver's own settled error at which a slip is looked
    for.  The search used to be armed on the absolute
    V34_V90_T3_TIMING_TRACK_ERR alone, which is right for a call that settles
    near it and blind on one that does not: measured live at 19200 the eye
    settles at 0.013, the wire slips a whole bearer sample, the error steps to
    0.112 -- eight times its operating point and a clear fault -- and 0.112 is
    a third of 0.35, so nothing ever looked.  A bearer sample is 1.2 T/3
    samples here, and a slip is a passband delay, so it arrives with about 82
    degrees of rotation at 3200 baud on the low carrier.  That is outside the
    +/-45 degrees a decision-directed carrier loop on a square constellation
    can pull in, so the loop settles on the wrong lattice point and the
    symbols come back to the constellation decoding as garbage.
    Arming the search on that step was tried and does NOT recover the call:
    on the live 19200 capture above, a multiple of 6 gives 25% of the call
    clean against 27% with the absolute arm alone, and 3 is no better.  The
    search finds no offset that scores better, so whatever a bearer slip does
    to this receiver is not a whole-sample move of the symbol instant that a
    T/3 search can undo.  Left at 0 -- the behaviour that predates it -- with
    the measurement beside it. */
#define V34_V90_T3_SLIP_MULT                0.0f
/*! Never arm the search below this, whatever the settled error: the scorer
    needs a real degradation to choose between candidates, and an eye that
    settles very close to the lattice would otherwise re-search on noise. */
#define V34_V90_T3_SLIP_MULT_MIN            0.05f

/*! Symbols of relaxed adaptation after a corrected slip. */
#define V34_V90_T3_SLIP_RECOVER             8000

#define V34_V90_T3_FSE_BAD_RUN              1200

/*! The offset between x index values, and what they mean in terms of the V.34
    spec numbering */
#define V34_XOFF                            3

#define V34_RX_PULSESHAPER_GAIN             1.000000f

extern const complexf_t v34_constellation[16];

#if defined(SPANDSP_USE_FIXED_POINT)
typedef int16_t v34_rx_shaper_t[V34_RX_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
typedef int16_t cc_rx_shaper_t[V34_RX_CC_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
#else
typedef float v34_rx_shaper_t[V34_RX_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
typedef float cc_rx_shaper_t[V34_RX_CC_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
#endif

/* Generated V.34 tables currently vary in first/second dimension sizes
 * (e.g. 16/32/64 encode states and 4 decode entries), so keep these
 * typedefs dimension-flexible for assignment compatibility. */
typedef const uint8_t conv_encode_table_t[][16];
typedef const uint8_t conv_decode_table_t[][4];

enum
{
    V34_MODULATION_V34 = 0,
    V34_MODULATION_CC,
    V34_MODULATION_TONES,
    V34_MODULATION_L1_L2,
    V34_MODULATION_PCM_L1_L2,
    V34_MODULATION_SILENCE
};

enum v34_rx_stages_e
{
    V34_RX_STAGE_INFO0 = 1,
    V34_RX_STAGE_INFOH,
    V34_RX_STAGE_INFO1C,
    V34_RX_STAGE_INFO1A,
    V34_RX_STAGE_TONE_A,
    V34_RX_STAGE_TONE_B,
    V34_RX_STAGE_L1_L2,
    V34_RX_STAGE_CC,
    V34_RX_STAGE_PRIMARY_CHANNEL,
    V34_RX_STAGE_PHASE3_WAIT_S,
    V34_RX_STAGE_PHASE3_TRAINING,
    V34_RX_STAGE_PHASE3_DONE,
    /*! \brief Phase 4: detecting far-end S signal (180° phase reversals) */
    V34_RX_STAGE_PHASE4_S,
    /*! \brief Phase 4: detected S, waiting for S-bar transition (90° offset) */
    V34_RX_STAGE_PHASE4_S_BAR,
    /*! \brief Phase 4: TRN synchronization after S-bar */
    V34_RX_STAGE_PHASE4_TRN,
    /*! \brief Phase 4: detecting MP on primary channel (DQPSK demod) */
    V34_RX_STAGE_PHASE4_MP,
    /*! \brief Data mode: full constellation decode (Viterbi, shell unmap, etc.) */
    V34_RX_STAGE_DATA,
    /*! \brief V.90 Phase 4: receiving analogue-modem CP on the V.34 upstream.
               Kept after DATA so the pre-existing stage values remain stable. */
    V34_RX_STAGE_V90_CP = 18
};

enum v34_tx_stages_e
{
    /*! \brief An initial bit of extra preamble ahead of the first INFO0, to ensure
               bit synchronisation is OK by the first bit of INFO0 */
    V34_TX_STAGE_INITIAL_PREAMBLE = 1,
    /*! \brief INFO0 is being transmitted the first time */
    V34_TX_STAGE_INFO0,
    /*! \brief Transmitting A while waiting for 50ms timeout */
    V34_TX_STAGE_INITIAL_A,
    /*! \brief Transmitting A while waiting for received INFO0c */
    V34_TX_STAGE_FIRST_A,
    V34_TX_STAGE_FIRST_NOT_A,
    V34_TX_STAGE_FIRST_NOT_A_REVERSAL_SEEN,
    V34_TX_STAGE_SECOND_A,
    /*! \brief L1 is being transmitted */
    V34_TX_STAGE_L1,
    /*! \brief L2 is being transmitted */
    V34_TX_STAGE_L2,
    /*! Answer modem, V.34 11.2.1.2.6: Tone A held after L2 until the call
        modem's Tone B appears.  Without this the Tone A phase reversal is
        transmitted while the call modem is still in the 11.2.1.1.5 silence
        and is never seen. */
    /*! Answer modem: Tone A held after the 11.2.2.2.1 INFO0 acknowledgement,
        giving the call modem time to work through its own recovery and reach
        its receive-probe state before the 11.2.1.2.5 reversal and L1/L2. */
    V34_TX_STAGE_POST_INFO0_RESUME_A,
    V34_TX_STAGE_POST_L2_WAIT_TONE_B,
    V34_TX_STAGE_POST_L2_A,
    V34_TX_STAGE_POST_L2_NOT_A,
    V34_TX_STAGE_A_SILENCE,
    V34_TX_STAGE_PRE_INFO1_A,
    /*! \brief V.34 §11.2.2.2.4: answer modem sending INFOMARKSa after the
               INFO1c wait expired, until INFO1c arrives or Tone B is seen */
    V34_TX_STAGE_INFOMARKSA,
    /*! \brief V.90: waiting for Tone A after L2 before sending INFO1d */
    V34_TX_STAGE_V90_WAIT_TONE_A,
    /*! \brief V.90: waiting for INFO1a after sending INFO1d */
    V34_TX_STAGE_V90_WAIT_INFO1A,
    /*! \brief V.90 §9.2.1.1.5: send Tone B while receiving analog's L1/L2 */
    V34_TX_STAGE_V90_WAIT_RX_L2,
    /*! \brief V.90 §9.2.1.1.6: detected Tone A, waiting for Tone A reversal */
    V34_TX_STAGE_V90_WAIT_TONE_A_REV,
    /*! \brief V.90 §9.2.1.1.6: 40ms delay before Tone B reversal */
    V34_TX_STAGE_V90_B_REV_DELAY,
    /*! \brief V.90 §9.2.1.1.6: send Tone B reversal for 10ms then L1/L2 */
    V34_TX_STAGE_V90_B_REV_10MS,
    /*! \brief V.90 §9.2.1.1.1: digital answerer sending initial Tone B after INFO0d */
    V34_TX_STAGE_V90_PHASE2_B,
    /*! \brief V.90 §9.2.1.1.2: digital answerer has received INFO0a and is waiting for Tone A reversal */
    V34_TX_STAGE_V90_PHASE2_B_INFO0_SEEN,
    /*! \brief V.90 §9.5.1.2: 70 ms silence before Tone B in response to an
               analog-modem retrain request.  This is a Phase 2 state and MUST
               sit below V34_TX_STAGE_FIRST_S: it previously lived at the end
               of the enum, where the application's "tx_stage >= FIRST_S with
               no INFO1a means the peer declined V.90" demotion guard read it
               as late-training and dropped the whole retrained attempt to
               plain V.34 (observed live 2026-07-22).  The application mirrors
               this enum value-for-value; keep both copies in sync. */
    V34_TX_STAGE_V90_RETRAIN_SILENCE,
    /*! \brief INFO1 is being trasnmitted */
    V34_TX_STAGE_INFO1,

    V34_TX_STAGE_FIRST_B,
    V34_TX_STAGE_FIRST_B_INFO_SEEN,
    V34_TX_STAGE_FIRST_NOT_B_WAIT,
    V34_TX_STAGE_FIRST_NOT_B,
    V34_TX_STAGE_FIRST_B_SILENCE,
    V34_TX_STAGE_FIRST_B_POST_REVERSAL_SILENCE,
    V34_TX_STAGE_SECOND_B,
    V34_TX_STAGE_SECOND_B_WAIT,
    V34_TX_STAGE_SECOND_NOT_B,
    /*! Call modem, V.34 11.2.1.1.7: silence held after L1/L2 until the answer
        modem's Tone A appears.  11.2.1.2.8 has the answer modem raise Tone A
        only *after* it has received this probe, so INFO1c sent off the end of
        our own L2 always lands before the peer is conditioned to receive it.
        The mirror image of V34_TX_STAGE_POST_L2_WAIT_TONE_B above. */
    V34_TX_STAGE_POST_L2_WAIT_TONE_A,
    /*! \brief INFO0 is being resent on a bad startup */
    V34_TX_STAGE_INFO0_RETRY,

    V34_TX_STAGE_FIRST_S,
    V34_TX_STAGE_FIRST_NOT_S,
    /*! \brief The optional MD is being transmitted */
    V34_TX_STAGE_MD,
    V34_TX_STAGE_SECOND_S,
    V34_TX_STAGE_SECOND_NOT_S,
    /*! \brief TRN is being transmitted */
    V34_TX_STAGE_TRN,
    /*! \brief J is being transmitted */
    V34_TX_STAGE_J,
    /*! \brief J' is being transmitted */
    V34_TX_STAGE_J_DASHED,
    /*! \brief Phase 4: silence while waiting for caller to complete Phase 3 */
    V34_TX_STAGE_PHASE4_WAIT,
    /*! \brief Phase 4: S signal (128T) before TRN and MP */
    V34_TX_STAGE_PHASE4_S,
    /*! \brief Phase 4: S-bar signal (16T) before TRN and MP */
    V34_TX_STAGE_PHASE4_NOT_S,
    /*! \brief Phase 4: TRN signal (>=512T) before MP */
    V34_TX_STAGE_PHASE4_TRN,
    /*! \brief MP is being transmitted */
    V34_TX_STAGE_MP,

    /*! \brief Half-duplex initial stages */
    V34_TX_STAGE_HDX_INITIAL_A,
    V34_TX_STAGE_HDX_FIRST_A,
    V34_TX_STAGE_HDX_FIRST_NOT_A,
    V34_TX_STAGE_HDX_FIRST_A_SILENCE,
    V34_TX_STAGE_HDX_SECOND_A,
    V34_TX_STAGE_HDX_SECOND_A_WAIT,

    V34_TX_STAGE_HDX_FIRST_B,
    V34_TX_STAGE_HDX_FIRST_B_INFO_SEEN,
    V34_TX_STAGE_HDX_FIRST_NOT_B_WAIT,
    V34_TX_STAGE_HDX_FIRST_NOT_B,
    V34_TX_STAGE_HDX_POST_L2_B,
    V34_TX_STAGE_HDX_POST_L2_SILENCE,

    /*! \brief Half-duplex control channel stages */
    /*! \brief Sh and !Sh are being transmitted */
    V34_TX_STAGE_HDX_SH,
    /*! \brief The first ALT is being transmitted */
    V34_TX_STAGE_HDX_FIRST_ALT,
    /*! \brief The PPh is being transmitted */
    V34_TX_STAGE_HDX_PPH,
    /*! \brief The second ALT is being transmitted */
    V34_TX_STAGE_HDX_SECOND_ALT,
    /*! \brief MPh is being transmitted */
    V34_TX_STAGE_HDX_MPH,
    /*! \brief E is being transmitted */
    V34_TX_STAGE_HDX_E,

    /*! \brief V.90 §9.2.1.1.8 V.34 fallback: digital modem in the call-modem
        role, transmitting silence while the analogue modem (answer role)
        leads Phase 3 with S/S-bar/PP/TRN/J (V.34 §11.3.1.1.1-11.3.1.1.3).
        Appended at the end of the enum so every earlier value stays stable;
        the application mirrors this enum value-for-value. */
    V34_TX_STAGE_V34_FALLBACK_WAIT_J,
    /*! \brief V.34 12.4.1.1: the 70 +/- 5 ms silent interval that opens
        control channel start-up, before PPh.  Distinct from
        V34_TX_STAGE_HDX_POST_L2_SILENCE, which is 12.3.1.1's silence before
        S/S-bar.  Appended so every earlier value stays stable. */
    V34_TX_STAGE_HDX_CC_SILENCE,
    /*! \brief V.34 12.4.1.4/12.4.2.5: user data on the half-duplex control
        channel, after the MPh exchange and E. */
    V34_TX_STAGE_HDX_CC_DATA,
    /*! \brief V.34 12.5.1: B1 and user primary-channel data. Appended to
        preserve the numeric values mirrored by application diagnostics. */
    V34_TX_STAGE_HDX_PRIMARY_DATA,
    V34_TX_STAGE_HDX_AC
};

enum v34_events_e
{
    V34_EVENT_NONE = 0,
    V34_EVENT_TONE_SEEN,
    V34_EVENT_REVERSAL_1,
    V34_EVENT_REVERSAL_2,
    V34_EVENT_REVERSAL_3,
    V34_EVENT_INFO0_OK,
    V34_EVENT_INFO0_BAD,
    V34_EVENT_INFO1_OK,
    V34_EVENT_INFO1_BAD,
    V34_EVENT_INFOH_OK,
    V34_EVENT_INFOH_BAD,
    V34_EVENT_L2_SEEN,
    V34_EVENT_S,
    V34_EVENT_J,
    V34_EVENT_J_DASHED,
    V34_EVENT_PHASE4_TRN_READY,
    V34_EVENT_TRAINING_FAILED,
    V34_EVENT_E,
    /*! The far end abandoned Phase 3/4 and restarted its handshake (V.90
        SILENCERETRAIN -> TONE_AB -> Phase 1).  Reported so the application can
        follow it back to Phase 2 instead of continuing to transmit Phase 3/4
        signals over a peer that is no longer listening for them. */
    V34_EVENT_PEER_RETRAIN,
    /*! A sustained run of binary ones on the DPSK stream, i.e. INFOMARKSa
        (V.34 10.1.2.3.6).  V.90 9.2.1.2.6 has the digital modem condition its
        receiver for "either Tone A or INFOMARKSa" once the INFO1a deadline
        passes, and gives each a different response: re-send INFO1d for
        INFOMARKSa, respond to a retrain for Tone A.  Without this event only
        Tone A could be detected, so the INFO1d re-send was being driven by the
        Tone A trigger -- the wrong branch of that clause. */
    V34_EVENT_INFOMARKSA_SEEN,
    /*! The peer has opened a rate renegotiation with S (V.90 9.6.2,
        V.34 11.6.1.1.1).  The spec calls this the way to "resynchronize
        the receiver without going through a complete retrain", and it
        is the only recovery a peer can start that does not cost a
        startup, so it has to be answered rather than talked over. */
    V34_EVENT_PEER_RENEG_S,
    /*! \brief V.34 12.4: signal PPh detected on the half-duplex control
        channel.  Both 12.4.1.1 and 12.4.2.1 turn on it. */
    V34_EVENT_PPH
};

typedef struct
{
    bool support_baud_rate_low_carrier[6];
    bool support_baud_rate_high_carrier[6];
    bool support_power_reduction;
    uint8_t max_baud_rate_difference;
    bool support_1664_point_constellation;
    uint8_t tx_clock_source;
    bool from_cme_modem;
    bool rate_3429_allowed;
} v34_capabilities_t;

typedef struct
{
    bool use_high_carrier;
    int pre_emphasis;
    int max_bit_rate;
} info1c_baud_rate_parms_t;

typedef struct
{
    int power_reduction;
    int additional_power_reduction;
    int md;
    int freq_offset;
    info1c_baud_rate_parms_t rate_data[6];
} info1c_t;

typedef struct
{
    int power_reduction;
    int additional_power_reduction;
    int md;
    int freq_offset;
    bool use_high_carrier;
    int preemphasis_filter;
    int max_data_rate;
    int baud_rate_a_to_c;
    int baud_rate_c_to_a;
} info1a_t;

typedef struct
{
    int power_reduction;
    int length_of_trn;
    bool use_high_carrier;
    int preemphasis_filter;
    int baud_rate;
    bool trn16;
} infoh_t;

typedef struct
{
    int type;
    int bit_rate_a_to_c;
    int bit_rate_c_to_a;
    int aux_channel_supported;
    int trellis_size;
    bool use_non_linear_encoder;
    bool expanded_shaping;
    bool mp_acknowledged;
    int signalling_rate_mask;
    bool asymmetric_rates_allowed;
    /*! \brief Only in an MP1 message */
    complexi16_t precoder_coeffs[3];
} mp_t;

typedef struct
{
    int type;
    int max_data_rate;
    int control_channel_2400;
    int trellis_size;
    bool use_non_linear_encoder;
    bool expanded_shaping;
    int signalling_rate_mask;
    bool asymmetric_rates_allowed;
    /*! \brief Only in an MPH1 message */
    complexi16_t precoder_coeffs[3];
} mph_t;

/*! The set of working parameters, which defines operation at the current settings */
typedef struct
{
    /*! \brief The code (0-16) for the maximum bit rate */
    int max_bit_rate_code;
    /*! \brief Whether expanded shaping is enabled for this working mode. */
    bool expanded_shaping;
    /*! \brief Parameters for the current bit rate and baud rate */
    int bit_rate;
    /*! \brief Bits per high mapping frame. A low mapping frame is one bit less. */
    int b;
    int j;
    /*! \brief The number of shell mapped bits */
    int k;
    int l;
    int m;
    int p;
    /*! \brief The number of uncoded Q bits per 2D symbol */
    int q;
    int q_mask;
    /*! \brief Mapping frame switching parameter */
    int r;
    int w;
    /*! The numerator of the number of samples per symbol ratio. */
    int samples_per_symbol_numerator;
    /*! The denominator of the number of samples per symbol ratio. */
    int samples_per_symbol_denominator;
} v34_parameters_t;

typedef struct
{
    /*! \brief True if this is the calling side modem. */
    bool calling_party;
    /*! \brief True if this is a full duplex modem. */
    bool duplex;
    /*! The current source end when in half-duplex mode. One of
        V34_HALF_DUPLEX_SOURCE or V34_HALF_DUPLEX_RECIPIENT. */
    int half_duplex_source;
    /*! The current operating state when in half-duplex mode. One of
        V34_HALF_DUPLEX_CONTROL_CHANNEL, _PRIMARY_CHANNEL or _SILENCE.
        NOT a bool: those are 2, 3 and 4, so a bool collapses all three to
        true and no reader can tell the control channel from the primary
        channel from silence. */
    int half_duplex_state;
    /*! \brief */
    int bit_rate;
    /*! \brief The callback function used to get the next bit to be transmitted. */
    span_get_bit_func_t get_bit;
    /*! \brief A user specified opaque pointer passed to the get_bit function. */
    void *get_bit_user_data;

    /*! \brief The callback function used to get the next aux channel bit to be transmitted. */
    span_get_bit_func_t get_aux_bit;
    /*! \brief A user specified opaque pointer passed to the get_aux_bit function. */
    void *get_aux_bit_user_data;

    /*! \brief The current baud rate selection, as a value from 0 to 5. */
    int baud_rate;
    /*! \brief True if using the higher of the two carrier frequency options. */
    bool high_carrier;

    /*! \brief The register for the data scrambler. */
    uint32_t scramble_reg;
    /*! \brief The scrambler tap which selects between the caller and answerer scramblers */
    int scrambler_tap;

    bool use_non_linear_encoder;

#if defined(SPANDSP_USE_FIXED_POINT)
    complexi16_t (*current_getbaud)(v34_state_t *s);
#else
    complexf_t (*current_getbaud)(v34_state_t *s);
#endif

    bool getbaud_null_logged;

    /*! \brief U_INFO for a V.90 analogue-role INFO1a (Table 11 bits 25:31):
               the Ucode the digital modem trains on.  Zero uses the default. */
    int v90_u_info;

    /*! \brief External per-baud symbol source.  When set, the V.34 modulator
               (RRC shaping, carrier, gain) is driven by symbols supplied from
               outside this state machine — see v34_tx_start_external_symbols().
               Used by the V.90 analogue role, whose Phase 3 sequencing is
               governed by PCM-domain events this module never sees. */
    void (*external_symbol_func)(void *user_data, float *re, float *im);
    /*! \brief A user specified opaque pointer passed to external_symbol_func. */
    void *external_symbol_user_data;
    /*! \brief V.90 upstream B1/data handover armed by v34_v90_arm_tx_data():
               taken on the first symbol after external_done_func says the
               external source has finished, so B1 follows E with no gap. */
    bool (*external_done_func)(void *user_data);
    bool v90_data_armed;
    int v90_data_n;
    int v90_data_trellis;
    int v90_data_nonlinear;
    int v90_data_expanded;
    int16_t v90_data_precoder[6];
    /*! \brief Zero-based scrambler tap for that B1/data handover: 0 keeps
               V.90's GPA (4); a K56flex client upstream uses GPC (17). */
    int ext_data_tap;
    /*! \brief Diagnostic: data symbols generated and discarded right after
               that handover, advancing the encoder's frame position. */
    int ext_data_advance;
    /*! \brief INFO0 bits 21:23 (maximum symbol-rate difference), plus 1;
               0 = the capability table's value.  A K56flex client sends 0. */
    int info0_baud_diff_plus1;
    /*! \brief INFO1c bits 40:49 (frequency offset) to send instead of the
               measured one, when info1c_fo_set.  The 7910 starts K56flex
               on bit 0. */
    bool info1c_fo_set;
    int info1c_fo;

    /*! \brief Mapping frame parsed input */
    uint32_t r0;
    uint16_t qbits[8];
    uint16_t ibits[4];

    /*! \brief (x0,y0) (x1,y1)... */
    int mjk[8];

    int step_2d;

    bitstream_state_t bs;
    uint32_t bitstream;

    int i;

    /*! \brief Parameters for the current bit rate and baud rate */
    v34_parameters_t parms;

    /*! \brief We need to remember some old x values
               in the C code:  x[0]  x[1]  x[2]  x[3] x[4] x[5] x[6] x[7] x[8] x[9] x[10]
               in V.34:        x[-3] x[-2] x[-1] x[0] x[1] x[2] x[3] x[4] x[5] x[6] x[7] */
    complexi16_t x[8 + V34_XOFF];
    /*! \brief Precoder coefficients */
    complexi16_t precoder_coeffs[3];

    complexi16_t c;
    complexi16_t p;
    int z;
    int y0;
    int state;

#if defined(SPANDSP_USE_FIXED_POINT)
    int16_t gain;
#else
    float gain;
#endif

#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief The root raised cosine (RRC) pulse shaping filter buffer. */
    int16_t rrc_filter_re[V34_TX_RRC_RING_STEPS];
    int16_t rrc_filter_im[V34_TX_RRC_RING_STEPS];
    complexi16_t lastbit;
#else
    /*! \brief The root raised cosine (RRC) pulse shaping filter buffer. */
    float rrc_filter_re[V34_TX_RRC_RING_STEPS];
    float rrc_filter_im[V34_TX_RRC_RING_STEPS];
    complexf_t lastbit;
#endif
    /*! \brief Current offset into the RRC pulse shaping filter buffer. */
    int rrc_filter_step;

    /*! \brief The current phase of the carrier (i.e. the DDS parameter). */
    uint32_t carrier_phase;
    /*! \brief The update rate for the phase of the control channel carrier (i.e. the DDS increment). */
    int32_t cc_carrier_phase_rate;
    /*! \brief The update rate for the phase of the V.34 carrier (i.e. the DDS increment). */
    int32_t v34_carrier_phase_rate;

    /*! \brief The current phase of the guard tone (i.e. the DDS parameter). */
    uint32_t guard_phase;
    /*! \brief The update rate for the phase of the guard tone (i.e. the DDS increment). */
    int32_t guard_phase_rate;
    /*! \brief Guard tone signal level. */
    float guard_level;
    /*! \brief The current fractional phase of the baud timing. */
    int baud_phase;

    int stage;
    int convolution;
    int training_stage;
    int current_modulator;
    int diff;

    int line_probe_cycles;
    int line_probe_step;
    float line_probe_scaling;
    int tone_duration;

    int super_frame;
    int data_frame;
    int s_bit_cnt;
    int aux_bit_cnt;

    uint16_t v0_pattern;

    /*! \brief Data mode: buffer holding the current mapping frame's 8 x 2D symbols (Q9.7 re,im pairs) */
    int16_t tx_mapping_frame_buf[16];
    /*! \brief Data mode: which 2D symbol (0-7) we're on within the current mapping frame */
    int tx_mapping_frame_step;
    /*! \brief Number of all-ones B1 mapping frames emitted.  Per
        §10.1.3.1/V.34, B1 is one complete data frame (P mapping frames). */
    int b1_frames_sent;
    /*! \brief Mapping frames of data sent since B1 ended (saturating); how long
        the far end has been in data mode, by our transmitter. */
    int data_frames_sent;
    /*! \brief Clause 10.1.3 modulation-factor power normalization. */
    float data_symbol_scale;
    /*! \brief V.34 9.7: apply the non-linear encoder (theta 0.3125) to the whole
        transmitted signal x(n), after linear precoder feedback.  Used by native
        V.34 and V.90 analogue upstream when the peer's MP/MPh selects it. */
    bool nl_x_warp;
    /*! \brief Average energy of x(n) in lattice units, the denominator of zeta in 9.7. */
    float nl_avg_energy;
    /*! \brief True once TX has entered data mode (used by RX to freeze equalizer) */
    bool tx_data_mode;

    uint8_t txbuf[50];
    int txbits;
    int txptr;
    const uint8_t (*conv_encode_table)[16];

    bool info0_acknowledgement;
    int info0_retry_count;
    /*! \brief V.90 analogue caller: 2000 ms waits for the digital modem's
        Tone B reversal that have expired this training (9.2.2.2.2).  Every
        second one resends INFO0a instead of only reversing Tone A again. */
    int v90_tone_b_rev_timeouts;
    /*! \brief Set when the ranging sequence is re-entered from the V.34
        §11.2.2.1.1 INFO0 recovery.  The call modem has left its recovery loop
        and is transmitting Tone B, so FIRST_A must not wait for another
        INFO0c before sending the Tone A phase reversal. */
    bool phase2_reranging;
    /* Plain V.34 answer modem repeating INFO0a for a repeated INFO0c
       without bit 28 (11.2.2.2.1); INFO0_RETRY ends it. */
    bool plain_info0c_recovery;
    /* 11.2.2.1.1, plain V.34 call modem: repeating INFO0c. */
    bool plain_info0a_recovery;
    /* k56_repeated_info0c_reranging(): FIRST_A waits for Tone B afresh. */
    bool k56_info0_rerange;
    /* K56flex: receive-clock time of our 11.2.1.2.3 Tone A reversal, and
       the round trip 11.2.1.2.4 gives from it (-1 until measured). */
    span_sample_timer_t k56_reversal_time;
    int k56_rtd;
    /*! \brief True once this modem has transmitted the 11.2.1.2.5 L1/L2
        probe as the V.34 answer modem.  The 11.2.2.2.1 INFO0 recovery
        resumes differently either side of that point. */
    bool phase2_probe_sent;
    /*! \brief True once INFO0a has been repeated for the 11.2.2.2.1 INFO0
        recovery, so a peer that keeps repeating INFO0c gets the probe it is
        waiting for rather than an unbounded INFO0a storm. */
    bool phase2_info0_repeated;
    /*! \brief How many times 11.2.1.2.5 has been resumed since the INFO0
        recovery was answered.  The call modem reaches its receive-probe state
        several seconds later and waits there only about 2 s, so the probe has
        to be offered more than once to land inside that window. */
    int phase2_resume_count;
    bool phase2_no_rate_pair;

    /*! \brief V.90 mode: when true, INFO0 uses V.90 INFO0d format (62 bits)
        instead of standard V.34 INFO0 (49 bits).  Set by external v90 module. */
    bool v90_mode;
    /*! \brief V.90 §9.2.1.1.8: the analogue modem's INFO1a selected V.34
        (bits 37:39 in 0..5), so the digital modem proceeds per 11.3.1.1/V.34
        "assuming the role of a call modem".  Cleared on retrain, which
        returns to V.90 Phase 2 regardless of the analogue modem's choice. */
    bool v90_v34_fallback;
    /*! \brief V.90 §9.2.2.1.9, analogue role: send the next INFO1a as Table 11
        (bits 37:39 in 0..5, V.34 selected) instead of Table 10. */
    bool v90_analogue_v34_request;
    /*! \brief The INFO1a that went out was Table 11: once it is sent this
        modem proceeds per 11.3.1.2/V.34 "assuming the role of an answer
        modem", so calling_party and v90_mode are cleared for Phase 3/4.
        v34_restart() restores the analogue role, because "any subsequent
        retrains shall use Phase 2 of V.90" (§9.2.2.1.9). */
    bool v90_analogue_v34;
    /*! \brief V.34 11.6 / V.90 9.6 rate renegotiation in progress on the
        transmit side.  The sequence is Phase 4's -- S, S-bar, TRN, MP, MP',
        E, B1 -- so the Phase 4 stages carry it; this only says that it is a
        renegotiation rather than a startup, which matters at the TRN-to-MP
        seam: 11.4 waits for the far end's J', and 11.6 has no J at all. */
    bool reneg_active;
    /* This modem started the 11.6 renegotiation (11.6.1.1), not answered it. */
    bool reneg_initiator;
    /*! 11.7: this renegotiation is a cleardown -- our MP asks for zero rates. */
    bool cleardown;
    /* Let the Phase-4 TRN SNR cap the receive rate this modem asks for in
       MP (v34_set_trn_rate_selection()). */
    bool trn_rate_select;
    /* Phase-4 TRN SNR read when MP's receive rate was chosen (11.4); -99 if none. */
    float mp_trn_snr_db;
    bool mp_trn_snr_valid;
    /*! \brief This Phase 2 was entered by a V.34 11.5 / V.90 9.5 retrain, in
        which the INFO0 exchange is omitted.  FIRST_A's plain-V.34 condition
        is otherwise "INFO0c received", which on a retrain never happens --
        so it waits, the peer holds Tone B, and drops on its unanswered-tone
        timeout (measured: 3.06 s, artifacts/retrain-live-c2). */
    bool retrain_omit_info0;
    /*! \brief V.90 PCM law: 0 = µ-law, 1 = A-law */
    int v90_pcm_law;
    /*! \brief V.92 INFO0d extensions.  Table 15 bit 27 advertises V.92
        capability; bit 26 requests the short Phase 2 procedure (+PQC 0/2). */
    bool v92_info0_capable;
    bool v92_short_phase2_requested;
    /*! \brief V.92 9.4 short Phase 2.  `armed`: this attempt's INFO0 exchange
        was error-free and both INFO0 sequences carried the capability and
        short-request bits, so the Tone A/B reversal transaction below
        replaces ranging.  `active`: that transaction is under way.  `failed`:
        it ran out of time and the call fell back to the full Phase 2, which
        it then keeps for the rest of the call (a retrain omits INFO0 and
        never starts a short Phase 2 anyway). */
    bool v92_short_armed;
    bool v92_short_active;
    bool v92_short_failed;
    bool v92_short_a_seen;
    int v92_short_count;
    span_sample_timer_t v92_short_rev_time;
    /*! V.90 9.2.1.1.3: when our first Tone B reversal went out, for RTDEd (9.2.1.1.4). */
    span_sample_timer_t v90_b_rev_time;
    /*! V.90 9.2.1.1.4 RTDEd in samples, used only for the 9.2.1.2.4 deadline. */
    int v90_rtded;
    bool v92_info1d_mode;
    /*! \brief V.92 INFO1d Table 17 bit 70: PCM upstream supported by this
        digital endpoint.  Off by default -- the upstream data path is still
        V.34/V.22bis, so claiming this commits to a receiver we do not have.
        Advertising it is what makes an analogue peer select V.92 rather than
        V.90, so it exists to exercise the Phase 3/4 upstream receivers. */
    bool v92_pcm_upstream_capable;
    /*! \brief V.90 6.2: the optional 3429-symbol/s upstream.  Digital role:
        INFO0d bit 40 (Table 7) and INFO1d's 3429 row.  Analogue role: prefer
        3429 in INFO1a when the digital modem offered both.  Off by default
        (ME_V90_UPSTREAM_3429, docs/env_knobs.md). */
    bool v90_upstream_3429;
    /*! \brief V.90: count of L1/L2 rounds sent (need 2 before INFO1d) */
    int v90_l2_count;
    /*! \brief V.90 answerer: consecutive fast Tone-A recoveries while waiting
               for INFO1a. Used to abort repeated INFO1d loops earlier. */
    int v90_info1a_fast_retries;
    /*! K56 Phase-2 CC-to-probe alignment: remaining CC shaper delay. */
    int k56_probe_cc_tail_samples;
    /*! \brief V.90 answerer: total Tone-A recovery loops while waiting for
               INFO1a. Used to abort peers that never produce a valid INFO1a
               but keep bouncing between Tone A and INFO1d. */
    int v90_info1a_total_retries;
    /*! \brief V.90 answerer: total Phase 2 INFO0d recovery loops caused by
               repeated stale INFO0a before INFO1a. Used to stop peers from
               trapping us in endless INFO0d/Tone A recovery cycles. */
    int v90_phase2_info0_recovery_loops;
    /*! \brief V.90 answerer: number of §9.5.1.2 retrain responses performed
               after the peer asserted Tone A instead of INFO1a. Bounded so a
               peer that retrains forever cannot trap the start-up. */
    int v90_info1a_retrain_responses;
    /*! \brief Number of durable Phase 2 Tone A reversal transactions already
               consumed by the TX state machine.  RX owns the corresponding
               monotonic count; TX advances this cursor one transaction at a
               time so a later INFO/tone event cannot erase peer progress. */
    int v90_phase2_reversals_consumed;
    /* Digital modem, full Phase 2: the first Tone A reversal has been
       reported but its 40 ms of steady tone is still running, and the
       "reversal" turned out to open a repeated INFO0a. */
    bool v90_first_reversal_unconfirmed;
    bool v90_info0a_repeat_framing;
    /* rx.sample_time when the last 9.2.1.2.1 group of acknowledged INFO0d
       ended and Tone B resumed; 0 if none has been sent. */
    span_sample_timer_t v90_info0_ack_end_time;
    /* rx.sample_time when the receiver was last inside an INFO frame while
       the digital modem was in its INFO0d/Tone B stages. */
    span_sample_timer_t v90_info_rx_activity_time;
    /*! \brief Number of durable Phase 2 L2-complete transactions already
               consumed by the TX state machine. */
    int v90_phase2_l2_consumed;
    union
    {
        info1a_t info1a;
        info1c_t info1c;
        infoh_t infoh;
    };
    union
    {
        mp_t mp;
        mph_t mph;
    };
    /* rx.mp_remote_ack_count when this modem's first MP' went out, and how
       many MP' frames it has sent since (11.4.1.1.3). */
    int mp_prime_ack_base;
    int mp_prime_frames;
    /* Bauds the half-duplex source has held its E for the recipient's. */
    int hdx_e_wait_bauds;
    /*! \brief Optional explicit MP direction-rate policy. When false, MP rate
               advertisement falls back to locally-derived defaults. */
    bool mp_rate_policy_valid;
    /* V.34 11.6 fall-forward: when > 0, the N our receive direction asks for in
       the next MP, measured in data mode (v34_get_data_snr_db()).  It replaces
       the INFO1 projection and the Phase-4 TRN reading, which under-read the
       data mode by about 4 dB on the v90ras Win95 lines; the policy ceiling
       and +MS still apply.  Set and cleared by the engine. */
    int mp_rx_data_rate_n;
    /*! V.250 6.4.1 +MS bounds in bit/s, this modem's transmit and receive
        directions (0 = none).  Applied over whatever chose the MP rates. */
    int mp_lim_min_tx;
    int mp_lim_max_tx;
    int mp_lim_min_rx;
    int mp_lim_max_rx;
    /*! \brief Explicit MP maximum answerer-to-caller signalling rate (N*2400). */
    int mp_rate_a_to_c;
    /*! \brief Explicit MP maximum caller-to-answerer signalling rate (N*2400). */
    int mp_rate_c_to_a;
    /*! \brief Final rates after intersecting both MP rate fields and masks.
        These are separate from mp: MP-prime differs from MP only in its
        acknowledge bit (V.34 10.1.3.9), so negotiation must not rewrite the
        locally transmitted MP body. */
    bool negotiated_rates_valid;
    int negotiated_rate_a_to_c;
    int negotiated_rate_c_to_a;
    /*! \brief The rate fields of the last MP received (V.34 10.1.3.9/Table 20),
        kept so a rate controller can tell what the peer allows before it
        asks: 11.4.1.1.4/.2.4 never select above either MP's maximum. */
    bool peer_mp_valid;
    v34_mp_rate_offer_t peer_mp;
    /*! \brief V.34 12.4.1.3/12.4.2.4: the half-duplex primary channel data
        signalling rate settled by the MPh exchange, as Table 16's N, so the
        rate is N*2400 bit/s.  Zero until an MPh has been received.  Kept
        apart from the duplex pair above: half-duplex has one primary channel
        direction, not two, and no acknowledge bit to distinguish a first
        offer from a settled one. */
    int hdx_negotiated_rate_n;
    int hdx_control_tx_rate;
    int hdx_primary_ceiling_n;

    int persistence2;

    /*! \brief The get_bit function in use at any instant. */
    span_get_bit_func_t current_get_bit;

    /*! \brief Used to align the transmit and receive positions, to ensure things like
               round trip delay are properly handled. */
    span_sample_timer_t sample_time;

    /*! \brief Pre-emphasis filter state for Phase 3+ TX */
    float pre_emphasis_buf[16];
    int pre_emphasis_idx;
    const float *pre_emphasis_coeffs;
    /*! \brief The selected pre-emphasis set, scaled to unity band power gain. */
    float pre_emphasis_norm_coeffs[16];

    /*! \brief Plain V.34 call modem is silent per 11.3.1.1.1-.3 while its
        primary receiver acquires the answerer's PP/TRN/J. */
    bool phase3_call_wait_j;

    /*! \brief Last values emitted by debug stage-change logging. */
    int last_logged_stage;
    int last_logged_modulator;
    /*! \brief sample_time at which the currently logged stage was entered, so
               stage-change logging can report how long each stage actually ran.
               Negative means no stage has been timed yet. */
    span_sample_timer_t stage_entry_sample_time;
    /*! \brief sample_time at which Phase 2 (the first INFO0) began, so the
               stage timeline can be read as an elapsed-time budget. Negative
               means Phase 2 has not started (or has already been summarised). */
    span_sample_timer_t phase2_entry_sample_time;

    logging_state_t *logging;
    /*! \brief V.34 12.4.1.1: start PPh when the current silence ends. */
    bool hdx_pph_after_silence;
    /*! Clause 12.5.3/12.6 normal return to the control channel. */
    int hdx_primary_tail_samples;
    bool hdx_primary_after_cc_tail;
    int hdx_cc_tail_symbols;
    bool hdx_sh_after_silence;
    int hdx_watch_samples;
    int hdx_watch_state;
    bool hdx_retrain_initiator;
    bool hdx_retrain_responding;
    bool hdx_cc_resync;
    bool hdx_alt_peer_seen;
    bool hdx_parameter_change;
    bool hdx_primary_retrain_after_silence;
    bool hdx_initial_control_startup;
} v34_tx_state_t;

typedef struct
{
#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief Low band edge filter for symbol sync. */
    int32_t symbol_sync_low[2];
    /*! \brief High band edge filter for symbol sync. */
    int32_t symbol_sync_high[2];
    /*! \brief DC filter for symbol sync. */
    int32_t symbol_sync_dc_filter[2];
    /*! \brief Baud phase for symbol sync. */
    int32_t baud_phase;
    
    /*! \brief Low band edge filter coefficients for symbol sync. */
    int32_t low_band_edge_coeff[3];
    /*! \brief High band edge filter coefficients for symbol sync. */
    int32_t high_band_edge_coeff[3];
    /*! \brief A coefficient common to the low and high band edges */
    int32_t mixed_edges_coeff_3;
#else
    /*! \brief Low band edge filter for symbol sync. */
    float symbol_sync_low[2];
    /*! \brief High band edge filter for symbol sync. */
    float symbol_sync_high[2];
    /*! \brief DC filter for symbol sync. */
    float symbol_sync_dc_filter[2];
    /*! \brief Baud phase for symbol sync. */
    float baud_phase;

    /*! \brief Low band edge filter coefficients for symbol sync. */
    float low_band_edge_coeff[3];
    /*! \brief High band edge filter coefficients for symbol sync. */
    float high_band_edge_coeff[3];
    /*! \brief A coefficient common to the low and high band edges */
    float mixed_edges_coeff_3;
#endif
} ted_t;

typedef struct
{
    /*! \brief Viterbi trellis state table
               16 4D symbols deep, with 16 states each
               Each state has 4 entries: cumulative path metric, and prev. path pointer, x, y
               circularly addressed */
    struct
    {
        /*! \brief Cumulative path metric */
        uint32_t cumulative_path_metric[64];
        /*! \brief Previous path pointer */
        uint16_t previous_path_ptr[64];
        uint16_t pts[64];
        uint16_t branch_error_x[16];
        /*! \brief Branches of the x and y coords of the points in the eight 4D subsets
                   to which a sequence of 2D points has been sliced.
                   indexed from 0 to 15 --> 8 points for 16 past 4D symbols */
        complexi16_t bb[2][16];
    } vit[16];
    /*! \brief Latest viterbi table slot. */
    int ptr;
    /*! \brief Countdown to the first data being available from the viterbi pipeline */
    int windup;
    int16_t curr_min_state;

    int16_t error[2][4];

    /*! \brief Eight 4D squared branch errors for each of 8 4D subsets.
               Indexed array for indexing from viterbi lookup table */
    uint16_t branch_error[8];

    /*! Number of states in the negotiated trellis (16, 32, or 64). */
    int state_count;
    /*! 9.6.3: C0 is identically zero when the negotiated precoder is zero. */
    bool zero_precoder;
    /*! Predecessor state and branch for each state/input-bit pair.  These are
        kept separately because a packed byte cannot represent a 64-state
        predecessor plus the three-bit branch label. */
    uint8_t previous_state[64][4];
    uint8_t branch[64][4];
    const uint8_t (*encode_table)[16];
} viterbi_t;

typedef struct
{
    /*! \brief True if this is the calling side modem. */
    bool calling_party;
    /*! \brief True if this is a full duplex modem. */
    bool duplex;
    /*! The current source end when in half-duplex mode. One of
        V34_HALF_DUPLEX_SOURCE or V34_HALF_DUPLEX_RECIPIENT. */
    int half_duplex_source;
    /*! The current operating state when in half-duplex mode. One of
        V34_HALF_DUPLEX_CONTROL_CHANNEL, _PRIMARY_CHANNEL or _SILENCE.
        NOT a bool: those are 2, 3 and 4, so a bool collapses all three to
        true and no reader can tell the control channel from the primary
        channel from silence. */
    int half_duplex_state;
    /*! \brief */
    int bit_rate;
    /*! \brief The callback function used to put each bit received. */
    span_put_bit_func_t put_bit;
    /*! \brief A user specified opaque pointer passed to the put_bit routine. */
    void *put_bit_user_data;

    /*! \brief The callback function used to put each aux bit received. */
    span_put_bit_func_t put_aux_bit;
    /*! \brief A user specified opaque pointer passed to the put_aux_bit routine. */
    void *put_aux_bit_user_data;

    /*! V.90 digital-side callback for strictly descrambled Phase 4 CP bits. */
    span_put_bit_func_t put_phase4_bit;
    void *put_phase4_bit_user_data;

    /*! \brief A callback function which may be enabled to report every symbol's
               constellation position. */
    qam_report_handler_t qam_report;
    /* Passive recovered T/2 input/output samples; phase 0 is decision instant. */
    qam_report_handler_t eye_report;
    void *eye_user_data;
    /*! \brief A user specified opaque pointer passed to the qam_report callback
               routine. */
    void *qam_user_data;
    /*! \brief Absolute sample index of the latest primary-channel symbol. */
    int qam_sample_time;

    /*! \brief The current baud rate selection, as a value from 0 to 5. */
    int baud_rate;
    /*! \brief True if using the higher of the two carrier frequency options. */
    bool high_carrier;

    int stage;
    int received_event;

    /*! \brief The register for the data scrambler. */
    uint32_t scramble_reg;
    /*! \brief The scrambler tap which selects between the caller and answerer scramblers */
    int scrambler_tap;
    /*! \brief Distance-to-grid over the B1 era, for comparison with data. */
    float v90_t3_b1_err;
    int v90_t3_b1_err_count;
    /*! \brief Distance-to-grid under a swept gain, to tell a scaling fault
        from symbols that are simply not on the constellation. */
    float v90_t3_gain_err[V34_V90_T3_GAIN_TRIALS];
    /*! \brief Decision-directed NLMS step for the upstream equalizer. */
    float v90_t3_dd_mu;
    /*! \brief V.14 framing evidence per bit phase: a correctly decoded
        async stream has one phase in ten where the start bit is zero and the
        stop bit is one.  Unlike the ones fraction this works whether or not
        the peer's DTE is idle. */
    uint16_t v90_t3_v14_hist;
    int64_t v90_t3_v14_bits;
    int v90_t3_v14_ok[10];
    int v90_t3_v14_count[10];
    /*! \brief Running mean square distance from the constellation, used to
        decide whether the timing detector and the decision-directed update
        are being fed anything real. */
    float v90_t3_sym_err_ema;
    /*! The distance from the constellation this receiver settles at once B1
        has handed it a converged filter -- its own operating point, not a
        constant.  The snapshot/restore thresholds are taken from this: on
        the SmartLink rig the settled figure is 0.165-0.22, which straddles
        a fixed 0.20, so an absolute threshold fires the recovery path on a
        healthy receiver. */
    float v90_t3_err_base;
    int v90_t3_err_base_n;
    /*! Running in-band received power per T/3 sample (post-RRC), and its
        value when the error baseline completed; 0 until then
        (V34_V90_T3_LOST_POWER_RATIO). */
    float v90_t3_in_pow_ema;
    float v90_t3_in_pow_base;
    /*! \brief Consecutive data-mode symbols whose distance from the
        constellation has been at the white level.  V.90 9.6 rate
        renegotiation is the recovery for this: a search over the state the
        receiver is already in has been shown twice not to reach the state
        after one of this peer's one-sample timing slips, whereas a
        renegotiation ends in a fresh B1, which is what this receiver
        acquires against in the first place. */
    int v90_t3_lost_run;
    /*! Consecutive failed local timing searches after a settled receiver
        suffers an abrupt constellation step, and the sticky event handed to
        the engine.  V.90 9.6 requires data-frame synchronization through
        rate renegotiation; V.34 11.6 defines receiver resynchronization as a
        training/MP/E exchange ending in a fresh B1 and superframe.  A blind
        local state shift is therefore only a bounded first aid, not the
        protocol recovery. */
    int v90_t3_resync_misses;
    bool v90_t3_resync_required;

    /* Set when B1 acquisition has run out of windows and there is no
       upstream at all for the rest of the call.  V.90 9.5.1.1 is the only
       thing that can still fix that: a retrain ends in a fresh B1. */
    bool v90_t3_acq_abandoned;

    /* V.90 9.6.2 / V.34 11.6: the peer resynchronising the CHEAP way, by
       opening a rate renegotiation with S.  10.1.3.7 alternates between one
       constellation point and the same point rotated counterclockwise by 90
       degrees -- NOT by 180 -- which decomposes into a DC term and a (-1)^k
       term in equal parts, so THREE lines: fc and fc +/- baud/2, in equal
       thirds of the power, and almost nothing else.  That is what makes it
       detectable on a receiver whose eye has shut, the case it exists for.
       Measured: watching only fc +/- baud/2 caught 0.44 of the block energy
       on a real S and never crossed a 0.60 gate.
       10 ms blocks, because S is 128T and S-bar 16T: 45 ms at 3200 baud is
       the whole window. */
    /* Sample-domain Phase 3 S watch.  Same three-bin measurement as the 9.6
       renegotiation watch, run in V34_RX_STAGE_PHASE3_WAIT_S: 10.1.3.7's S is
       two lines at fc +/- baud/2 plus one at fc, so it can be found without
       the equalizer, carrier loop or timing loop -- which is the whole point,
       because the constellation-domain detector needs the eye and on a real
       analogue line the far end's symbol clock is not phase-locked to our
       sample grid. */
    float p3s_g1[4];
    float p3s_g2[4];
    float p3s_energy;
    int p3s_samples;
    int p3s_blocks;
    bool p3s_reported;
    /* V.90 digital modem, while we transmit Jd: 9.3.2.7's S watched on BOTH
       carriers' three lines (see v34_rx_watch_v90_jd_s()).  Armed by the
       engine only for the Jd stage. */
    bool v90jd_s_armed;
    /* DIL mode: stay armed through DIL, ignore phase3_s_present, hold off
       between events (the 9.3.2.10 S is 128T and may come after a Jd S). */
    bool v90jd_dil_mode;
    bool v90jd_line_event;      /* the last S event came from the line watch */
    int v90jd_holdoff;
    /* V.90 digital: the Phase 3 eye freeze (see process_primary_half_baud())
       ends once Ja has been accepted. */
    bool v90_p3_eye_released;
    float v90jd_g1[6];
    float v90jd_g2[6];
    float v90jd_energy;
    int v90jd_samples;
    int v90jd_blocks;
    /* DIL mode slides its 20 ms window over the last samples instead
       (v34_rx_watch_v90_dil_s()). */
    int16_t v90jd_ring[V34_V90_DIL_S_WINDOW];
    int v90jd_ring_pos;
    int v90jd_ring_fill;

    float reneg_s_g1[3];
    float reneg_s_g2[3];
    float reneg_s_energy;
    int reneg_s_samples;
    int reneg_s_blocks;
    bool reneg_s_reported;
    /* Consecutive tonal blocks, NOT reset when the S event is cleared, so the
       end of the run -- V.90 9.6.1.2.1's S-to-S-bar transition, to within one
       block -- is still seen after the engine has consumed the S event. */
    int reneg_s_run;
    /* Durable: a run of >= 3 tonal blocks has ended since the last S report. */
    bool reneg_s_ended;
    /* V.90 §9.6.1.1.1: armed while WE have opened a rate renegotiation and are
       waiting for the analogue modem's S answer (Figure 8/V.90).  The
       ME_V90_RENEG_RESPOND knob governs RESPONDING to a peer-initiated one;
       detecting the answer to our own is a "shall" of the initiating clause,
       so it must not depend on that knob. */
    bool reneg_s_watch;

    /* Plain V.34 data mode: the same "has this receiver stopped decoding"
       question the V.90 upstream answers with v90_t3_sym_err_ema/lost_run.
       V.34 11.5/11.6 give a receiver that cannot recover a retrain and a
       rate renegotiation, and neither can be reached without first noticing.
       Mean squared distance from the odd-integer grid of 9.x, as an EMA, and
       a run length above the "white" threshold. */
    float data_grid_err_ema;
    int data_grid_symbols;
    int data_lost_run;
    /* The receive SNR of the data mode in use, as running averages of the
       squared distance from the grid and the squared target point (the
       "receive SNR" of the 4096-symbol DATA log line, but always kept and
       readable by the engine).  data_snr_symbols counts symbols since the
       last DATA entry, so a renegotiated data mode starts a fresh window. */
    float data_snr_err_ema;
    float data_snr_sig_ema;
    int data_snr_symbols;
    int v90_t3_lost_reported;
    /*! \brief The equalizer from when it was demonstrably working, and the
        bookkeeping to notice that it no longer is.  B1 is long gone by the
        time a filter walks off, so without this there is nothing to go back
        to. */
    complexf_t v90_t3_fse_good[V34_V90_T3_FSE_TAPS_MAX];
    bool v90_t3_fse_good_valid;
    int v90_t3_fse_good_age;
    int v90_t3_fse_bad_run;
    int v90_t3_fse_restores;
    /*! \brief Carrier recovery for the upstream, independent of the
        ordinary V.34 tracker (which ME_V34_DATA_CARRIER_TRACK can switch
        off, taking the only thing that recovers this constellation with
        it). */
    v34_carrier_state_t v90_t3_carrier;
    /*! The carrier-loop phase actually used to derotate the symbol being
        dumped, for ME_V90_UPSTREAM_SYM_DUMP.  The dumped symbol is
        POST-derotation, so without this no fixed linear filter maps the
        recorded tap to it and any least-squares channel fit reads a null. */
    float v90_t3_dump_phase;
    bool v90_t3_carrier_enabled;
    /*! \brief Gardner timing recovery on the upstream symbol instant. */
    bool v90_t3_timing_enabled;
    v34_gardner_state_t v90_t3_gardner;
    /*! The far end's symbol clock against ours, measured off the T/3 ring
        before B1 (samples per symbol, as v90_t3_gardner.freq): the loop
        starts there, and returns there when a closed eye resets it. */
    float v90_t3_freq_seed;
    /*! Where a CP'-started B1 search was anchored before it was moved back
        over the buffered history, for its second pass; -1 when none is owed. */
    /*! Carrier rate measured on the 4-point signal for a B1 placed from it. */
    float v90_t3_blind_dphi;
    int64_t v90_t3_cpprime_anchor;
    /*! The 4-point signal's end is looked for in everything received, not
        just past the anchor (a CP'-anchored search). */
    bool v90_t3_blind_wide;
    /*! The last pre-B1 clock offset actually measured on this call, for the
        acquisitions (a 9.6 renegotiation's) that have too little signal
        before B1 to measure one. */
    float v90_t3_freq_call;
    bool v90_t3_freq_call_valid;
    /*! \brief First published upstream data bits, for structure checks. */
    uint32_t v90_t3_first_word;
    int v90_t3_first_bits;
    /*! \brief Shadow descrambler for the upstream polynomial check. */
    uint32_t v90_t3_alt_scramble;
    int v90_t3_ones;
    int v90_t3_alt_ones;
    int v90_t3_bit_count;
    /*! \brief Lost-packet erasures (V34_V90_T3_ERASE_*): the run of identical
        bearer samples being measured, in analytic-sample units, and the T/3
        sample range it makes untrustworthy. */
    int16_t v90_t3_run_val;
    int v90_t3_run_len;
    int64_t v90_t3_run_start;
    int64_t v90_t3_erase_from;
    int64_t v90_t3_erase_to;
    bool v90_t3_sym_erased;
    int v90_t3_since_erased;
    int v90_t3_erased_symbols;
    /*! \brief HDLC flags seen in this window (V34_V90_T3_FLAG_LOCK_PERMIL). */
    int v90_t3_flags;
    /*! \brief Shell evidence accumulated while locked
        (V34_V90_T3_LOCK_MIN_FRAMES). */
    int v90_t3_lock_bad;
    int v90_t3_lock_frames;
    /*! \brief Running decision-error statistics for the V.90 upstream. */
    /*! \brief Fast distance-to-lattice estimate, gating the adaptive
        elements; v90_t3_sym_err_ema is the slow one the rest reads. */
    float v90_t3_sym_err_fast;
    /*! \brief Best acquisition seen so far while holding out for a good one,
        so that running out of retries settles for the best window rather than
        whichever one happened to be last. */
    complexf_t v90_t3_acq_best_coeff[V34_V90_T3_FSE_TAPS_MAX];
    float v90_t3_acq_best_rel;
    float v90_t3_acq_best_dist;
    float v90_t3_acq_best_match;
    int v90_t3_acq_best_initial_state;
    int v90_t3_acq_best_tap;
    int v90_t3_acq_best_trellis;
    bool v90_t3_acq_best_expanded;
    complexf_t v90_t3_acq_best_b1[V34_V90_T3_B1_MAX_SYMBOLS];
    int v90_t3_acq_best_b1_symbols;
    double v90_t3_acq_best_cma_p2, v90_t3_acq_best_cma_p4;
    int64_t v90_t3_acq_best_cma_n;
    float v90_t3_acq_best_cma_r2;
    int v90_t3_acq_best_conjugate;
    int64_t v90_t3_acq_best_first;
    bool v90_t3_acq_best_valid;
    /*! \brief Shell-mapping frames whose index r0 did not fit in k bits.
        The transmitter builds r0 to fit by construction, so one that does not
        says the frame grouping is wrong -- a frame-phase check that owes
        nothing to what the peer is sending, unlike the ones fraction. */
    int v90_t3_shell_frames;
    int v90_t3_shell_bad;
    float v90_t3_decision_err;
    float v90_t3_decision_pow;
    int v90_t3_decision_count;
    /*! \brief Capturing into the T/3 ring alongside the normal receiver,
        before the DATA handover. */
    bool v90_t3_capture_only;
    /*! True only while the T/3 emitter is handing a symbol to process_primary_symbol(). */
    bool v90_t3_in_emit;
    /*! \brief Raw descrambled upstream bit dump (ME_V90_UPSTREAM_BIT_DUMP). */
    FILE *v90_t3_bit_dump;
    bool v90_t3_bit_dump_tried;
    uint8_t v90_t3_dump_byte;
    int v90_t3_dump_bits;
    /*! \brief Superframe-phase search over the post-B1 data stream.  The
        peer's superframe counter at B1 is not something B1 tells us, so
        without this the phase is right about one call in j -- measured, one
        in six across fourteen calls.

        The phase is carried as a RELATIVE offset, not as a pair of absolute
        frame labels.  super_frame and data_frame are free-running counters:
        writing the pair (X, Y) into them at a frame boundary shifts the
        labelling by X, Y minus whatever the counters would naturally have
        held at THAT boundary, and that natural value moves on between one
        measurement window and the next.  So an absolute pair does not name a
        candidate -- recording the best one and writing it back later lands on
        a different alignment altogether, which is why a sweep that visited
        the right phase could never return to it.  v90_t3_phase_delta is a
        shift in data frames, applied by the decoder at its own boundary so
        the search never disturbs alignment, and v90_t3_phase_pos accumulates
        the shifts so far, modulo j*p: that IS the candidate's name. */
    int64_t v90_t3_data_symbols;
    int v90_t3_phase_delta;
    bool v90_t3_phase_pending;
    int v90_t3_phase_pos;
    int v90_t3_relocks;
    /*! Consecutive symbols spent off the constellation, and how many
        whole-sample slips have been corrected. */
    int v90_t3_slip_run;
    /*! Multiple of the settled error at which the slip search is armed. */
    float v90_t3_slip_mult;
    int v90_t3_slips_recovered;
    /*! Symbols left in the post-slip window during which the equalizer is
        allowed to adapt at an error that would otherwise gate it off. */
    int v90_t3_recover;
    /*! Blind (constant-modulus) recovery.  The decision-directed loops are
        all gated on the eye being open -- which is right, since adapting onto
        wrong decisions is how a filter gets walked off -- but it leaves the
        receiver with no way back once the eye HAS shut: measured on
        reference-data/artifacts/goal-matrix-115515Z, a 26400 call collapsed at 10.6 s and a
        28800 call at 19.5 s, and neither recovered in the 90-130 s that
        followed, with the wire provably still carrying the peer's signal.
        CMA needs no decisions, so it is the one thing that can reopen an eye
        that is shut.  r2 is Godard's dispersion constant, measured from this
        call's own settled symbols rather than assumed: it is
        E[|y|^4]/E[|y|^2] of the constellation actually in use, and that
        differs by a factor of five across the rates this receiver runs. */
    double v90_t3_cma_p2;
    double v90_t3_cma_p4;
    int64_t v90_t3_cma_n;
    float v90_t3_cma_r2;
    bool v90_t3_cma_active;
    int v90_t3_cma_run;
    int v90_t3_cma_episodes;
    /*! Acquisition windows tried, and the ring position the next one waits
        for.  Without the wait the search repeats on identical samples. */
    /*! Exhaustive frame-phase sweep: the score where it started, the best
        score and phase seen, the phase measured in the last window, and how
        many sweeps have run. */
    int v90_t3_sweep_base;
    int v90_t3_sweep_best;
    int v90_t3_sweep_best_pos;
    int v90_t3_sweep_episodes;
    int v90_t3_acq_retries;
    /*! Whether the 4-point-trained acquisition (no B1 template) has been
        tried on this call. */
    bool v90_t3_blind_tried;
    /* v34_begin_b1_search_after_mp_ack(): a B1 that the 4-point MP'/E
       training has placed is final; the templates are not tried. */
    bool v90_t3_4point_final;
    /* ...and that search, K56flex's, steps once a packet
       (V34_V90_T3_ACQ_STEP_GAP), not V.90's V34_V90_T3_ACQ_STEP_SPACING. */
    bool v90_t3_packet_steps;
    /*! A 4-point-placed B1's symbol offset is still being searched
        (v34rx.c, the DATA window): one symbol skipped per white window. */
    bool v90_t3_sym_search;
    int v90_t3_sym_steps;
    int v90_t3_sym_best;
    int v90_t3_sym_best_dev;
    int v90_t3_sym_pass;
    int64_t v90_t3_acq_retry_at;
    /*! Window of the current fast retry (-1 when none): see
        V34_V90_T3_ACQ_FAST_GAP.  fast_start..fast_end replaces the
        anchor-derived window until a retry of the ordinary kind. */
    int64_t v90_t3_fast_start;
    int64_t v90_t3_fast_end;
    int v90_t3_fast_retries;
    /*! Early looks after E (-1 when none): the end of the next 125 ms
        window and where it starts.  B1 follows E directly on a conventional
        peer, so waiting the classic 4800 samples past the anchor before the
        first look costs 0.5 s of V.42 7.2.1.2's T400 for nothing.  These
        windows run no 4-point (blind) acquisition and are not counted
        against any retry budget; the classic window still runs, unchanged,
        when they have reached it. */
    int64_t v90_t3_prelude_next;
    int64_t v90_t3_prelude_start;
    /*! The search now under way is a prelude or fast window: skip the
        least-squares fits when nothing in it resembles B1. */
    bool v90_t3_srch_cheap;
    bool v90_t3_srch_prelude;
    /*! The B1 template search, one template per media packet rather than all
        of them in one callback (see v90_t3_try_acquire()): whether a search
        is under way, the next template to try and the raw count it waits
        for, the window it searches, and the best fit so far. */
    bool v90_t3_srch_running;
    int v90_t3_srch_step;
    /*! After the search: the template the data decoder will reuse (the
        winner's, or the MP one for a 4-point-trained acquisition) has been
        loaded, in a packet of its own. */
    bool v90_t3_srch_built;
    /*! The 4-point-trained acquisition, run before the templates while its
        training signal is still in the raw ring: 0 = MP template not built,
        1 = built, 3 = end of the 4-point signal located (held in _first),
        2 = done or not wanted; its B1 start (-1 = none) and taps. */
    int v90_t3_srch_blind_stage;
    /*! Stage 1's search back from E for the 4-point CP'/E: the raw index
        the next training window ends at (-1 = start at E), one window per
        packet (v90_t3_blind_locate()). */
    int64_t v90_t3_srch_blind_back;
    /*! Stage 0 built the MP template WITH its constellation power
        (v90_t3_cma_*), so reloading that same template after a failed
        search can skip the 32000-symbol measurement. */
    bool v90_t3_srch_mp_cma_measured;
    /*! That measurement in progress, spread over the packets before its
        only consumer, v90_t3_blind_acquire(): the mapper generating the
        symbols (a v34_state_t, NULL when none is running) and the sums so
        far, in the order v34_build_expected_b1_tap_trellis() takes them. */
    void *v90_t3_cma_tx;
    double v90_t3_cma_run_p2;
    double v90_t3_cma_run_p4;
    int v90_t3_cma_run_n;
    int64_t v90_t3_srch_blind_first;
    complexf_t v90_t3_srch_blind_coeff[V34_V90_T3_FSE_TAPS_MAX];
    int64_t v90_t3_srch_step_at;
    int64_t v90_t3_srch_start;
    int64_t v90_t3_srch_end;
    complexf_t v90_t3_srch_coeff[V34_V90_T3_FSE_TAPS_MAX];
    float v90_t3_srch_match;
    float v90_t3_srch_coarse;
    int64_t v90_t3_srch_first;
    bool v90_t3_srch_conjugate;
    int v90_t3_srch_tap;
    int v90_t3_srch_trellis;
    int v90_t3_srch_initial_state;
    /*! The scrambler state the far end's B1 starts from, when it does not
        reset its scrambler before B1 as 10.1.3.1/V.34 says: bit 23 set means
        use bits 0-22 in place of the reset state in every B1 template built
        for this acquisition.  Read off the CP'/E that precedes B1
        (v90_t3_carried_b1()). */
    uint32_t v90_t3_b1_seed;
    /* Plain V.34: the far end's scrambler register at the end of E, read
       off this receiver's descrambler (bit 23 set when valid), for a peer
       that does not reset its scrambler before B1 (10.1.3.1). */
    uint32_t b1_carried_seed;
    int64_t v90_t3_srch_state_anchor;
    bool v90_t3_srch_expanded;
    /*! ME_V90_UPSTREAM_SYM_DUMP: the equalized data-era symbols, as text. */
    FILE *v90_t3_sym_dump;
    bool v90_t3_sym_dump_tried;
    /*! \brief Whether this call has shown idle, so the ones metric means
        something and the frame-phase sweep is safe to run. */
    bool v90_t3_idle_seen;
    bool v90_t3_sf_locked;
    int v90_t3_sf_tries;
    /*! \brief Frame-phase confirmation stage.
        The coarse sweep measures each candidate over one short window, which
        is enough for the marks on an idle line and NOT enough for the shell
        check on a busy one: a wrong phase overflows k bits in only a few
        percent of frames, so over the ~15 frames a short window holds it
        reads clean about half the time.  Measured on a live 31200 call, 9 of
        the 73 candidates visited scored zero bad frames and the sweep had no
        way to choose between them -- 115 s of open eye and no payload.  So
        the coarse pass now only SHORTLISTS the candidates it cannot reject,
        and each is then re-measured over a long window where the same test
        is decisive. */
    /*! \brief Evidence, accumulated over many windows, that the phase the
        receiver is CURRENTLY on is wrong -- the precondition for starting a
        sweep at all.  A single search window holds ~15 mapping frames, and
        on that little evidence one or two bad frames is noise: the live
        busy-start call relgate-r5 arrived on a good phase (1 bad of 45, then
        0/19, 1/15, 0/16) and was pushed over the 3% threshold by exactly that
        noise, swept 784 steps, and never found its way back -- 111.8 s of
        open eye and no payload.  B1 pins the phase correctly on almost every
        call (18 of 19 idle-start calls decode from step 0), so sweeping is
        the dangerous act and needs positive, well-evidenced cause. */
    int v90_t3_wrong_bad;
    int v90_t3_wrong_frames;
    uint8_t v90_t3_phase_shortlist[32];
    int v90_t3_shortlist_n;
    int v90_t3_confirm_pos;
    bool v90_t3_confirming;
    /*! \brief Where B1 starts in the raw ring, and the running per-frame
        error against the B1 template, used to find where B1 actually ends
        rather than assuming it is one data frame long. */
    int64_t v90_t3_b1_start;
    float v90_t3_b1_frame_err;
    bool v90_t3_in_b1;
    /*! \brief Raw-sample index of the E handover, the anchor the B1 search
        works outwards from.  Negative until E is seen. */
    int64_t v90_t3_e_anchor;
    /*! \brief The far-end scrambler tap as measured on Phase 4 TRN (0 if not
        measured decisively).  Survives the upstream-data handover, which
        otherwise re-imposes the spec's role default. */
    int v90_far_tap_measured;

    /*! \brief Whether the far-end transmitter uses V.34 nonlinear precoding. */
    bool use_non_linear_encoder;

    uint16_t v0_pattern;

    /*! \brief A power meter, to measure the HPF'ed signal power in the channel. */
    power_meter_t power;
    /*! \brief The power meter level at which carrier on is declared. */
    int32_t carrier_on_power;
    /*! \brief The power meter level at which carrier off is declared. */
    int32_t carrier_off_power;
    bool signal_present;
    /*! \brief True once the far end's CC tone has been present, without a
        phase reversal, for long enough to count as Tone B.  V.34 11.2.1.2.6
        gates the answer modem's post-L2 Tone A reversal on this, and unlike
        the reversal events it must not disturb received_event, which carries
        the reversal ordinal. */
    bool tone_b_present;
    /*! \brief True once Tone B has been seen and has then stopped.  11.2.1.1.3
        has the call modem go silent exactly when it is ready to receive the
        answer modem's L1/L2, so the falling edge is a readiness signal. */
    bool tone_b_ended;
    /* Plain duplex V.34 answer modem: a "1" after 20 steady Tone B bits is
       only the first Tone B reversal (11.2.1.1.3) if the bits after it stay
       steady.  An INFO0c repeated in 11.2.2.1.1 recovery opens with fill
       ones "1111", which used to pass for it.  Bits counted since the
       candidate (0: none pending), the ones among them, and its time. */
    int tone_b_rev_pending_bits;
    int tone_b_rev_pending_ones;
    span_sample_timer_t tone_b_rev_pending_time;
    /* Bits by which that confirmation delayed REVERSAL_1; the transmitter's
       11.2.1.2.5 40 ms reply counts from the reversal, not the event. */
    int tone_b_rev_confirm_lag;
    /* 11.5.2.1: an answer modem that INITIATED a retrain takes Tone B only
       after the call modem's 11.5.1.2 silence; until then a still-in-data
       call modem's signal can pass for 20 bits of Tone B. */
    bool retrain_wait_peer_gap;
    bool retrain_peer_gap_seen;
    /* Consecutive no-carrier bits (600 bit/s) counted towards that gap. */
    int retrain_peer_gap_bits;
    /*! \brief Previous +/-90 step seen in Phase 4 S, for spotting the
        S-to-S-bar junction (the one place the alternation repeats). */
    int phase4_s_last_step;
    /*! \brief Bauds remaining of S-bar after that junction, or -1 if the
        junction has not been seen. */
    int phase4_s_bar_left;
    /* Set while an 11.6 initiator waits for the peer's S: the peer is still
       in data mode, and scrambled data reads exactly like TRN to the
       "no alternation" handoff rule below, which must wait for S. */
    bool phase4_reneg_wait_s;
    /* An 11.6 renegotiation kept the data-mode front end: the symbol
       instant data mode was decoding at is the right one, so the T/2
       eye-phase chooser leaves it alone (v34rx.c). */
    bool reneg_frontend_retained;
    /* V.34 11.6.1.1.1/11.6.1.2.2: in a rate renegotiation TRN is optional
       ("may then transmit signal TRN"), so MP can follow S-bar directly and
       the startup TRN ones-lock gate must not hold the receiver. */
    bool reneg_trn_optional;
    /* In this 11.6 the far end went from S-bar straight to MP. */
    bool reneg_peer_no_trn;
    /*! \brief Phase 4 S/S-bar alternation tracker for a caller that entered
        Phase 4 too late to see the junction: the previous differential
        dibit, the current and longest runs of strict +90/-90 alternation,
        and the last 32 bauds' alternation and signal-present histories. */
    int phase4_s_alt_prev;
    int phase4_s_alt_run;
    int phase4_s_alt_run_max;
    uint32_t phase4_s_alt_hist;
    uint32_t phase4_s_pwr_hist;
    /*! V.34 12.5.2 resynchronization: S/S-bar, PP, then B1/data (no TRN/MP). */
    bool hdx_primary_resync;
    bool hdx_s_silence_seen;

    bitstream_state_t bs;
    uint32_t bitstream;

    /*! \brief Mapping frame output */
    uint32_t r0;
    uint16_t qbits[8];
    uint16_t ibits[4];

    /*! \brief (x0,y0) (x1,y1)... */
    int mjk[8];

    int step_2d;
    /*! Absolute incoming 4D-symbol position within the superframe.  This is
        separate from step_2d, which advances only when delayed Viterbi
        decisions emerge. */
    int input_4d;
    /*! Zero-precoder 16-state V0 acquisition, independent of initial state. */
    bool v0_acquiring;
    int v0_pairs;
    uint8_t v0_u[5];
    uint8_t v0_input[5];
    uint16_t v0_score[512];
    /*! V.90 upstream: the V0 epoch is tracked rather than acquired once.
        v0_score holds the current half-superframe of parity misses per
        candidate epoch and v0_half the previous one; their sum over the
        last superframe picks (or drops) the epoch, see
        v34_rx_track_v0_v90(). */
    bool v0_tracking;
    int v0_window_pairs;
    int v0_track_pairs;
    uint16_t v0_half[512];

    /*! \brief Buffer to accumulate 8 equalized 2D symbols (as Q9.7 re,im pairs)
               before calling v34_put_mapping_frame() */
    int16_t mapping_frame_buf[16];
    int mapping_frame_count;
    float data_symbol_scale;
    int data_symbol_rotation;
    bool data_symbol_conjugate;

    /*! \brief V.90 upstream-only 8 kHz -> 9.6 kHz, T/3 receive path.
        It is armed at the E/B1 seam and never touches the G.711 bearer or the
        downstream PCM path.  B1 supplies the timing phase and supervised FSE
        solution; raw/FIR/FSE state then continues unchanged into DATA. */
    bool v90_t3_prepared;
    int v90_t3_trellis_size;
    /*! \brief Three-times-symbol-rate clock, v90_t3_internal_rate /
        v90_t3_internal_den Hz: 9000/1 for 3000 baud, 9600/1 for 3200, and
        72000/7 for 3429 (V.34 Table 1: 2400*10/7 baud, which no integer Hz
        holds -- 10286 would be a 125 ppm clock error).  A zero den is 1. */
    int v90_t3_internal_rate;
    int v90_t3_internal_den;
    bool v90_t3_active;
    bool v90_t3_acquisition_attempted;
    bool v90_t3_acquired;
    int64_t v90_t3_input_count;
    int64_t v90_t3_next_output;
    int64_t v90_t3_output_count;
    float v90_t3_hilbert[V34_V90_T3_HILBERT_TAPS];
    int v90_t3_hilbert_pos;
    complexf_t v90_t3_input[V34_V90_T3_RESAMPLE_TAPS + 8];
    float v90_t3_rrc_coeff[V34_V90_T3_RRC_TAPS];
    complexf_t v90_t3_rrc[V34_V90_T3_RRC_TAPS];
    int v90_t3_rrc_pos;
#if defined(V34_FIXED_POINT)
    /* Fixed-point mirror of the ring, written once per input sample so the
       FSE and its NLMS can run entirely in integer arithmetic.  Only present
       in a fixed-point build; see port/v34_fixed.h for the formats and the
       measurements behind them. */
    v34_fx_complex_t v90_t3_raw_fx[V34_V90_T3_RAW_SIZE];
    v34_fx_complex_t v90_t3_fse_fx[V34_V90_T3_FSE_TAPS_MAX];
    v34_fx_acc_t v90_t3_fse_acc[V34_V90_T3_FSE_TAPS_MAX];
    int v90_t3_fx_primed;
    int v90_t3_fx_rshift;
    /* Front end: incremental phase instead of recomputing -2*pi*fc*n/rate in
       double from the absolute output count, and the receive RRC in Q1.30. */
    v34_fx_nco_t v90_t3_nco;
    int32_t v90_t3_rrc_coeff_fx[V34_V90_T3_RRC_TAPS];
    v34_fx_complex_t v90_t3_rrc_fx[V34_V90_T3_RRC_TAPS];
#endif
    complexf_t v90_t3_raw[V34_V90_T3_RAW_SIZE];
    complexf_t v90_t3_matched[V34_V90_T3_RAW_SIZE];
    int64_t v90_t3_raw_count;
    complexf_t v90_t3_fse[V34_V90_T3_FSE_TAPS_MAX];
    /* Taps in use this call (V34_V90_T3_FSE_TAPS_MAX above). */
    int v90_t3_fse_taps;
    bool v90_t3_fse_conjugate;
    int64_t v90_t3_next_symbol;
    int64_t v90_t3_publish_symbol;
    bool v90_t3_suppress_output;
    int v90_t3_b1_symbols;
    complexf_t v90_t3_b1[V34_V90_T3_B1_MAX_SYMBOLS];
    /*! Positions of the acquired B1 the wire disagreed with
        (v90_t3_b1_mismatch()); the frame-end test and the carrier estimates
        leave them out. */
    bool v90_t3_b1_skip[V34_V90_T3_B1_MAX_SYMBOLS];
    int v90_t3_b1_skipped;
    float v90_t3_training_match;

    /*! Known-sequence B1 acquisition for ordinary V.34 (10.1.3.1). */
    bool b1_acquisition_active;
    /* Set while symbols received during the B1 offset search are replayed
       into DATA: the equalizer's input vector no longer belongs to them. */
    bool b1_replaying;
    /* Symbols the B1 search collects past the nominal B1, decided when the
       nominal B1 is in: 0 if it already correlates where E put it. */
    int b1_search_len;
    /* Normalized correlation of the received B1 with its template; valid
       from B1 acquisition until the next data-mode entry. */
    float b1_corr;
    bool b1_corr_valid;
    /* SNR (dB) of B1 through the taps B1 conditioning fitted
       (v34_rx_condition_b1_equalizer()), < 0 when no fit was made. */
    float b1_fit_snr_db;
    int b1_observed_symbols;
    complexf_t b1_observed[V34_V90_T3_B1_MAX_SYMBOLS];
    /* Leading B1 symbols that carry the known sequence, whole mapping
       frames; 0 = all of them (v34_rx_b1_search()). */
    int b1_fit_symbols;

    /*! \brief Parameters for the current bit rate and baud rate */
    v34_parameters_t parms;

    /*! \brief yt's are the noise corrupted points fed to the viterbi decoder.
               Assumed to have format 9:7 (7 fractional bits) */
    complexi16_t yt;
    complexi16_t xt[4];
  
    complexi16_t x[3];
    complexi16_t h[3];

    /*! \brief These are quantized points in the respective 2D coset (0,1,2,3) */
    complexi16_t xy[2][4];

    viterbi_t viterbi;

    /*! \brief ww contains old z, current z and current w */
    int16_t ww[3];

    /*! \brief The current phase of the carrier (i.e. the DDS parameter). */
    uint32_t carrier_phase;
    /*! \brief The carrier update rate saved for reuse when using short training. */
    int32_t carrier_phase_rate_save;

    /*! \brief The update rate for the phase of the control channel carrier (i.e. the DDS increment). */
    int32_t cc_carrier_phase_rate;
    /*! \brief The update rate for the phase of the V.34 carrier (i.e. the DDS increment). */
    int32_t v34_carrier_phase_rate;

    /*! \brief The root raised cosine (RRC) pulse shaping filter buffer. */
#if defined(SPANDSP_USE_FIXED_POINT)
    int16_t rrc_filter[V34_RX_FILTER_STEPS];
#else
    float rrc_filter[V34_RX_FILTER_STEPS];
#endif
    /*! \brief Adaptive equalizer coefficients and sample history for the primary channel. */
    complexf_t eq_coeff[V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN];
    complexf_t eq_coeff_save[V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN];
    /*! \brief The baud rate and carrier the saved coefficients were trained
        at.  A fractionally spaced equalizer's taps belong to the grid they
        were adapted on; restoring them across a rate change is restoring a
        channel solution to the wrong one. */
    int eq_coeff_save_baud_rate;
    int eq_coeff_save_high_carrier;
    /*! \brief V.90 upstream: the saved Phase-3 coefficients go back in at the
        E-to-B1 boundary (begin_rx_data()), not when the data-mode CP is
        accepted -- CP' and E still arrive on the CP-stage taps (9.4.2.3-.4). */
    bool v90_eq_restore_pending;
    complexf_t eq_buf[V34_EQUALIZER_MASK + 1];
    float eq_delta;
    /*! \brief Exponential moving average of equalizer output magnitude for fixed-radius QPSK target. */
    float eq_target_mag;
    /*! \brief Current offset into the RRC pulse shaping filter buffer. */
    int rrc_filter_step;
    /*! \brief Current read offset into the equalizer buffer. */
    int eq_step;
    /*! \brief Current write offset into the equalizer buffer. */
    int eq_put_step;
    int shaper_sets;
    /* Samples per T/2 interval, as an exact rational in units of
       1/V34_RX_PULSESHAPER_COEFF_SETS of a sample.  2800 baud is the one
       V.34 symbol rate whose 8 kHz sample count per symbol (20/7) is not a
       whole number of coefficient sets, so the increment is carried in
       shaper_t2_acc rather than rounded. */
    /* Phase 4 CMA level convergence; see phase4_cma_converged(). */
    float phase4_cma_mag;
    /*! 4th-power phase coherence EMA of Phase 4 TRN equalizer outputs: how far
        the decisions can be trusted to train on. */
    float phase4_trn_coh_re;
    float phase4_trn_coh_im;
    /*! Decision-directed TRN training has run on coherent decisions in this
        segment (v34_p4_trn_coh_latch()); it keeps the taps to the end. */
    bool phase4_trn_dd_latched;
    /*! The equalizer has been rotated onto the 4th-power TRN phase before
        decision-directed TRN training began in this segment. */
    bool phase4_trn_derotated;
    int phase4_cma_bauds;
    int phase4_cma_settled;
    /* V.90 9.6.1.1.1: a rate renegotiation's CP conditioning starts from a
       fresh equalizer -- the one it would otherwise preserve was last trained
       before data mode, tens of seconds earlier, because the T/3 upstream
       receiver owns data mode.  A fresh equalizer needs training, and the
       ordinary V90_CP freeze (right at startup, where Phase 3 has just
       trained the taps) means nothing ever trains it.  Set while Figure 8's
       SCR is being used as that training material, and cleared as soon as
       the level settles. */
    int reneg_cp_train;
    /* V.90 9.6: stream every descrambled CP-stage bit to the Table-14 framer
       with the pinned transform, instead of only the bits a hypothesis lock
       happens to cover.  Its own scrambler register, so the lock/unlock churn
       of the V.34 MP search cannot disturb it. */
    int v90_cp_stream;
    uint32_t v90_cp_stream_reg;
    float reneg_cma_mag;
    int reneg_cma_bauds;
    /* V.90 9.6: consecutive blocks of digital silence seen in the CP window,
       and how many times this renegotiation has re-acquired after one.  A
       lost packet is concealed as silence and costs the constellation; the
       acquisition that would recover it is otherwise one-shot. */
    int reneg_cp_silent_blocks;
    int reneg_cp_reacquires;
    /* Set once the CP-stage level has settled on SCR.  reneg_cp_train is NOT
       that signal: it is not cleared on every path. */
    int reneg_cp_settled;
    /* T/2 eye selection; see process_primary_half_baud(). */
    float eye_on_sum;
    float eye_off_sum;
    /* V.90 CP stage: differential-angle quality of each T/2 phase. */
    complexf_t eye_prev_on;
    /* Plain V.34 call modem: short EMA of equalized |z| while it sends its own
       Phase 3, to tell the silent answer modem (our echo, ~0.1-0.3) from its
       Phase 4 S (~1). */
    float p3_echo_mag_ema;
    /* Symbols the EMA has sat in the echo band (see v34rx.c). */
    int p3_echo_run;
    complexf_t eye_prev_off;
    float eye_on_aerr;
    float eye_off_aerr;
    int eye_n;
    int eye_flips;
    /*! A flip the T/2 eye chooser measured while PP was being conditioned
        on, to be applied once PP is over. */
    bool eye_flip_pending;
    int eye_votes;
    int shaper_t2_num;
    int shaper_t2_den;
    int shaper_t2_acc;

#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief The scaling factor assessed by the AGC algorithm. */
    int16_t agc_scaling;
    /*! \brief The previous value of agc_scaling, needed to reuse old training. */
    int16_t agc_scaling_save;
#else
    /*! \brief The scaling factor assessed by the AGC algorithm. */
    float agc_scaling;
    /*! \brief The previous value of agc_scaling, needed to reuse old training. */
    float agc_scaling_save;
#endif
    ted_t pri_ted;
    ted_t cc_ted;

#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief The proportional part of the carrier tracking filter. */
    float carrier_track_p;
    /*! \brief The integral part of the carrier tracking filter. */
    float carrier_track_i;
#else
    /*! \brief The proportional part of the carrier tracking filter. */
    float carrier_track_p;
    /*! \brief The integral part of the carrier tracking filter. */
    float carrier_track_i;
#endif

    const v34_rx_shaper_t *shaper_re;
    const v34_rx_shaper_t *shaper_im;

    /*! \brief The total symbol timing correction since the carrier came up.
               This is only for performance analysis purposes. */
    int total_baud_timing_correction;

    /*! \brief The current half of the baud. */
    int baud_half;
    /*! \brief The measured round trip delay estimate, in sample times */
    int round_trip_delay_estimate;

    int duration;
    int bit_count;
    int target_bits;
    uint16_t crc;
    uint32_t last_angles[2];
    /*! Recent info_rx angles, for the three-sample reversal test. */
    uint32_t info_angle_hist[16];
    /*! The demodulated samples behind those angles, to tell a reversal from the
        ringing of a carrier that has stopped. */
    complexf_t info_sample_hist[16];
    int info_angle_idx;

    /*! \brief V.90 mode: when true, INFO0 RX expects V.90 INFO0a format (49 bits)
        instead of standard V.34 INFO0.  Set by external v90 module. */
    bool v90_mode;
    /*! \brief x2 upstream retains the Courier MP shaping choice. */
    bool x2_mode;
    /*! \brief V.90 §9.2.1.1.8: the received INFO1a selected V.34 (Table 11
        layout, bits 37:39 in 0..5).  The frame was re-parsed with the V.34
        INFO1a field layout and the receiver expects the analogue modem to
        run Phase 3 in the V.34 answer-modem role. */
    bool v90_v34_fallback;

    /*! \brief Buffer for receiving info frames. */
    uint8_t info_buf[25];

    int super_frame;
    int data_frame;
    int s_bit_cnt;
    int aux_bit_cnt;

    uint8_t rxbuf[50];
    int rxbits;
    int rxptr;

    int blip_duration;

    v34_capabilities_t far_capabilities;

    /*! \brief Whether or not a carrier drop was detected and the signal delivery is pending. */
    int carrier_drop_pending;
    /*! \brief A count of the current consecutive samples below the carrier off threshold. */
    int low_samples;
    /*! \brief A highest magnitude sample seen. */
    int16_t high_sample;
    /*! \brief Most recent power sample seen by info_rx(), for candidate diagnostics. */
    int32_t last_info_rx_power;
    /*! \brief Peak recent power sample seen by info_rx(), for candidate diagnostics. */
    int32_t last_info_rx_power_peak;
    /*! \brief Sample time of the last info_rx() power-peak reset. */
    span_sample_timer_t last_info_rx_power_peak_reset;
    /*! \brief Fast-attack/slow-decay peak tracker for the level of a real
               carrier, so the Tone A gate scales with the actual line level
               instead of an absolute constant that only suits one
               peer/gateway combination. */
    int32_t info_rx_carrier_ref;
    /*! \brief Consecutive near-silent baseband samples seen while in a
               Phase 3/4 stage, used to spot a peer that has given up and
               restarted its handshake. */
    int phase34_silence_samples;
    /*! \brief Set once a peer retrain has been reported, so it is announced
               only once per Phase 3/4 attempt. */
    bool phase34_retrain_reported;
    /*! \brief Goertzel accumulators (delay line and running block energy) for
               the V.90 Phase 3/4 Tone A retrain detector (9.3.1/9.4.1/V.90). */
    float phase34_tone_a_g1;
    float phase34_tone_a_g2;
    /* V.90 8.2.3.1's 1800 Hz guard tone, beside the analogue modem's Tone A:
       the retrain watcher counts it as part of the tone. */
    float phase34_guard_g1;
    float phase34_guard_g2;
    /* V.90 digital modem, Phase 3: which carrier the analogue modem's S is
       actually on (see v34_rx_watch_phase3_carrier()). */
    float p3car_g1[6];
    float p3car_g2[6];
    float p3car_energy;
    int p3car_samples;
    bool p3car_decided;
    float phase34_tone_a_energy;
    /*! \brief Sample index within the current Tone A Goertzel block. */
    int phase34_tone_a_samples;
    /*! \brief Consecutive Tone-A-dominant blocks seen in a Phase 3/4 stage. */
    int phase34_tone_a_blocks;
    /*! \brief Set once a Tone A retrain has been reported, so it is announced
               only once per Phase 3/4 attempt. */
    bool phase34_tone_a_reported;
    /* K56flex upstream: the retrain tone keeps its V.34 owner (call modem
       Tone B, answer modem Tone A) although v90_mode is set. */
    bool k56_retrain_roles;
    /*! \brief V.34 11.5.1.1 / 11.8.1: the answer modem's 2400 Hz DPSK control
               channel (INFO0a) seen by a duplex call modem in Phase 3/4.
               Per-baud correlations for the current 160-sample block, and
               the run of qualifying blocks. */
    float phase34_cc_re[12];
    float phase34_cc_im[12];
    int phase34_cc_blocks;

    bool info0_acknowledgement;
    uint8_t info0_raw_26_27;
    /*! \brief V.92 9.4 short Phase 2 is under way: INFO1a carries no INFO1d
        row to take the upstream carrier from, so its bit 33 says. */
    bool v92_short_phase2;
    uint8_t info0d_nominal_power_code;
    uint8_t info0d_max_power_code;
    bool info0d_power_measured_at_codec_output;
    bool info0d_pcm_alaw;
    bool info0d_upstream_3429_support;
    uint8_t info0d_reserved_41;
    bool info0d_extensions_valid;

    /*! \brief Set true once a valid INFO0 has been received (survives event overwrites). */
    bool info0_received;
    /* K56flex startup or plain duplex V.34, answer side: an INFO0c arrived
       after the first (11.2.2.2.1); v34tx.c re-ranges from 11.2.1.2.3. */
    bool repeated_info0c_pending;
    /* Plain duplex V.34, call side: an INFO0a arrived after the first while
       we wait for the Tone A reversal (11.2.2.1.1). */
    bool repeated_info0a_pending;
    /* Plain duplex V.34, call side, before INFO0a: bauds of Tone A heard in
       the INFO0 search (11.2.2.1.1's "detects Tone A before receiving
       INFO0a"). */
    int tone_a_pre_info0_run;
    /* Plain duplex V.34, answer side, before INFO0c: bauds of Tone B heard
       in the INFO0 search, and the durable fact that 20 were (11.2.2.2.1's
       "detects Tone B before correctly receiving INFO0c"). */
    int tone_b_pre_info0_run;
    bool tone_b_pre_info0_seen;
    /* Some INFO0 from the peer carried bit 28 = 1: it has ours.  Durable,
       unlike info0_acknowledgement, which each INFO0 frame rewrites. */
    bool info0_ack_seen;
    bool info1a_received;
    bool info1c_received;
    /*! K56flex Phase 2: align CC shaper delay with unshaped L1. */
    bool k56_phase2;
    uint8_t info1a_raw_12_17;
    uint8_t info1a_raw_32_33;
    uint16_t info1a_raw_40_49;
    /*! \brief Per-rate carrier choices transmitted by this digital modem in
        INFO1d.  Table 10 reserves bits 32:33, so the later INFO1a cannot carry
        this choice back; the receiver must retain its own Table 9 rows. */
    /*! Carrier choices sent in local INFO1c/INFO1d, retained because the
        peer's INFO1a selects a row without repeating its carrier bit. */
    bool local_info1c_high_carrier[6];
    /*! Usable receive rows sent in the current V.34 INFO1c (Table 15). */
    bool local_info1c_usable[6];
    /*! Maximum symbol-rate difference advertised in the local V.34 INFO0,
        retained for §11.5 retrains that omit INFO0. */
    int local_info0_max_baud_difference;
    /*! \brief Sticky flag for V.90 answerer recovery when stale INFO0a is seen
               during the INFO1a wait window. */
    bool v90_repeated_info0a_pending;
    /*! \brief The analogue-side mirror: a V.90 calling modem has decoded
               INFO0d again, still with bit 28 clear, after its first one.
               V.90 9.2.2.2.1 makes that the digital modem saying it never
               received INFO0a. */
    bool v90_repeated_info0d_pending;
    /*! \brief Test only (V90_TEST_DROP_INFO0D=N): how many CRC-clean INFO0d
               this analogue receiver has discarded, to exercise the
               9.2.2.2.1 / 9.2.1.2.1 lost-INFO0d recovery. */
    int v90_test_info0d_dropped;
    /*! \brief Set by TX after INFO1d has been sent; tells RX to prioritise
               INFO1a decoding over the INFO0a prefix check. */
    bool v90_info1d_sent;

    union
    {
        info1a_t info1a;
        info1c_t info1c;
        infoh_t infoh;
    };

    int step;
    int persistence1;
    int persistence2;
    /*! Run length of consecutive binary ones on the DPSK info stream, used to
        tell INFOMARKSa (ones, a phase reversal every baud) from Tone A
        (unmodulated, so zeros) while waiting for INFO1a.  See
        V34_EVENT_INFOMARKSA_SEEN. */
    int infomarksa_run;
    /*! Goertzel state for the 1800 Hz guard tone and the 2400 Hz carrier, and
        the ratio between them in dB.  V.34 10.1.2.1 and 10.1.2.3 fix both
        levels, so the ratio says which state the peer is in:
          Tone A / A-bar   Tone A -1 dB, guard 0 dB  ->  about +1 dB
          INFO sequences   carrier -1 dB, guard -7 dB -> about -6 dB
        Measured live at -5.8 dB when INFO1a decoded and +2.9 dB when it did
        not, i.e. the peer was still in Tone A and had not sent INFO1a at all.
        That is the detection 9.2.1.2.6 needs and persistence2 never gave. */
    float guard_g1;
    float guard_g2;
    float carrier_g1;
    float carrier_g2;
    int guard_block_len;
    float guard_carrier_db;
    int guard_carrier_valid;
    /* Energy of the same 320-sample block, and the share of it the 2400 Hz
       bin holds (0..1): Tone A puts about half its power there even beside a
       loud V.90 8.2.3.1 guard tone; V.8's JM (V.21 1650/1850 Hz) puts none. */
    float guard_block_energy;
    float tone_a_sub_g1;
    float tone_a_sub_g2;
    float tone_a_sub_pow;
    float tone_a_bin_frac;
    int tone_a_bin_frac_valid;
    /*! Consecutive 40 ms blocks in which the 2400 Hz bin held at least 0.15
        of the block: how long Tone A has been present, not just whether the
        last block had it.  The answer modem's 50 ms Tone A + reversal
        (11.2.1.2.6) touches at most three blocks. */
    int tone_a_run;
    int phase3_s_guard_samples;
    int phase3_s_hits;
    int phase3_s_event_count;
    /* Dedicated enable for the Phase 3 S detector.  This used to be inferred
       from phase3_j_trn16 >= 0, which is a constellation hint that doubles as
       a "Ja already consumed" latch and is cleared to -1 from several places.
       Any such clear silently switched the S detector off for the rest of the
       call, and the analogue S is what terminates Jd (9.3.1.5) and DIL
       (9.3.1.6) -- so losing it drags all of Phase 3 onto timers.  Same defect
       class as the TRN lock (2bd09c2) and the Tone A reversal count (f90f030):
       do not keep sequencing progress in a shared slot. */
    bool phase3_s_detect_armed;
    /* Set while we are transmitting Jd and the analogue modem is required to
       be silent (§9.3.2.4 "terminate Ja and transmit silence", until §9.3.2.7
       starts S).  Energy arriving in that window is the far end having left
       V.90 altogether -- measured on the d-modem rig, a
       "V90AutoDigitalImpDetector -> drop to V34 requested" abort shows up as
       SILENCERETRAIN then Phase 1 tones, ~2 s before our Jd budget expires.
       Not set during DIL: §9.3.2.9 lets the peer send SCR there. */
    bool phase3_expect_silence;
    int phase3_energy_samples;
    bool phase3_energy_retrain_reported;
    bool phase3_s_present;
    uint32_t phase3_s_alt_window;
    int phase3_s_alt_count;
    int phase3_s_stable_windows;
    uint8_t phase3_s_ring[32];
    float phase3_s_mag_ring[32];
    int phase3_s_counts[4];
    /* Sustained-rotation S detection: against real peers (SmartLink d-modem)
       the far-end S / S-bar present as a steady +/-90 degrees-per-symbol
       rotation (a single dominant differential dibit held for the whole
       128T signal), not the A,B,A,B alternation the alt detector looks for.
       Scrambled Ja never holds one dibit beyond ~10 bauds, so a long-run
       dominant ±90 dibit is an unambiguous S. */
    int phase3_s_dom_windows;   /* consecutive bauds the 32-window is dominated by a +/-90 dibit */
    int phase3_s_dom_symbol;    /* the currently dominant differential dibit (1 or 3), else -1 */
    int phase3_s_fired_symbol;  /* dibit whose rotation set the current phase3_s_present, else -1 */
    /* V.34 12.3.1.1 puts 70 +/- 5 ms of silence between the source's Tone B
       and S.  Both can look like sustained rotation to the differential
       detector, so half-duplex enables that detector only after observing
       the mandatory gap. */
    bool phase3_hdx_tone_b_seen;
    bool phase3_hdx_tone_b_cleared;
    int phase3_hdx_gap_bauds;
    int phase3_s_pos;
    uint8_t phase3_pp_lag8[8];
    int phase3_pp_obs;
    int phase3_pp_match;
    float phase3_pp_error[48];
    complexf_t phase3_pp_corr[48];
    float phase3_pp_corr_energy;
    float phase3_pp_corr_weight;
    complexf_t phase3_pp_rotation;
    int phase3_pp_phase;
    int phase3_pp_phase_score;
    /* Mean |equalized symbol - known PP reference| / |reference| over the PP
       conditioning window: a descrambler-independent front-end health check. */
    float phase3_pp_resid_sum;
    int phase3_pp_resid_count;
    /* End-of-PP detector for plain V.34 Phase 3 (v34rx.c): 8-baud blocks of
       the same residual, the best block so far, whether the last block stood
       out, and the taps after the last block that did not. */
    float phase3_pp_blk_acc;
    int phase3_pp_blk_n;
    float phase3_pp_blk_min;
    bool phase3_pp_blk_high;
    bool phase3_pp_good_valid;
    complexf_t phase3_pp_good[V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN];
    /* Mean distance from the nearest 4-point constellation point over the TRN
       refine window, normalised by the point radius.  Small means the symbols
       are clean and any TRN failure is a mapping/descrambler choice; large
       means the equalizer is not holding once PP stops driving it. */
    float phase3_trn_resid_sum;
    int phase3_trn_resid_count;
    /* V.90 9.4 CP is differentially encoded (10.1.3.3).  A differential
       decode has no carrier-phase ambiguity, so the dibit transform is fixed
       by the encoder convention rather than searched.  -1 = not pinned. */
    int v90_cp_diff_hypothesis;
    int phase3_pp_acquire_hits;
    /* Acquisition baud at which the PP correlation first rose clear of noise,
       or -1; independent of the phase lock, which an eye flip resets. */
    int phase3_pp_onset;
    /* Bauds of PP conditioning skipped because PP was detected late. */
    int phase3_pp_skip;
    int phase3_pp_started;
    uint32_t phase3_j_scramble[24];
    uint32_t phase3_j_stream[24];
    uint8_t phase3_j_prev_z[24];
    uint8_t phase3_j_prev_valid[24];
    uint32_t phase3_j_win[24][3][16];
    int phase3_j_bits;
    int phase3_j_lock_hyp;
    int phase3_j_trn16;
    int phase3_j_candidate_hyp;
    int phase3_j_candidate_phase;
    int phase3_j_candidate_pat;
    int phase3_j_candidate_count;
    int phase3_j_candidate_last_bits;
    /*! \brief Near-exact J windows of one hypothesis/phase that read
               J(4-point) [0] and J(16-point) [1], that hypothesis/phase, and
               the bit count of its first window: the TRN size is the majority
               over the J received so far, not the last window. */
    int phase3_j_votes[2];
    int phase3_j_vote_hyp;
    int phase3_j_vote_phase;
    int phase3_j_vote_first_bits;
    int phase3_j_vote_last_bits;
    uint32_t phase3_trn_scramble[24];
    uint16_t phase3_trn_one_count[24];
    int phase3_trn_bits;
    /*! \brief Bit count at which the TRN hypothesis scores were last rescored,
               so the lock can be retaken on post-convergence data once the
               Phase 3 tracking loops have settled. 0 = not yet rescored. */
    int phase3_trn_rescore_bits;
    /*! \brief Latched once TRN first locks: keeps the Phase 3 tracking loops
               engaged even while the lock itself is being retaken, so a
               rescore does not disengage tracking mid-convergence. */
    bool phase3_tracking_armed;
    int phase3_trn_lock_hyp;
    int phase3_trn_lock_score;
    float phase3_trn_mag_sum;
    int phase3_trn_mag_count;
    uint32_t phase3_ja_scramble[24];
    uint8_t phase3_ja_prev_z[24];
    uint8_t phase3_ja_prev_valid[24];
    int phase3_ja_bits;
    int phase3_ja_hyp;
    /* Ja capture, PACKED 8 bits per byte.  These three used to store one bit
       per byte, which cost 8x: at 24 hypotheses x 65536 the pair below was
       3072 KB and, with their _raw twin, 59% of sizeof(v34_rx_state_t).  The
       *_len fields are still counts of BITS, so nothing outside this struct
       changed units; use the accessors below rather than indexing directly. */
    uint8_t phase3_ja_capture[V34_JA_CAPTURE_BYTES];
    int phase3_ja_capture_len;
    uint8_t phase3_ja_capture_hyp[24][V34_JA_CAPTURE_BYTES];
    int phase3_ja_capture_hyp_len[24];
    uint8_t phase3_ja_capture_hyp_raw[24][V34_JA_CAPTURE_BYTES];
    int phase3_ja_capture_hyp_raw_len[24];
    int phase4_j_seen;
    int phase4_j_lock_hyp;
    int phase4_j_bits;
    uint32_t phase4_j_scramble_tap[2][2][2][24];
    uint32_t phase4_j_stream_tap[2][2][2][24];
    uint8_t phase4_j_prev_z_tap[2][2][2][24];
    uint8_t phase4_j_prev_valid_tap[2][2][2][24];
    uint32_t phase4_j_win_tap[2][2][2][24][16];
    /* Phase 4 J framing (v34rx_phase4_trn.c): the descrambled stream, as
       [domain][tap][order][hyp] flattened, that carries two identical J
       periods; the bit count, mod 16, at which its frames end; and how many
       whole J frames it has delivered since.  -1: not locked. */
    int phase4_jf_combo;
    int phase4_jf_mod;
    int phase4_jf_frames;
    /* Set only when the answer modem enters Phase 4 from Phase 3's J, where
       the caller's J runs on into J' (11.4.1.1.1).  An 11.6 responder sees
       no J, and keeps the old search. */
    bool phase4_jf_expect_j;
    int phase4_trn_after_j;
    /* V.34 11.4: the Phase-4 TRN segment is a constant-modulus 4-point
       constellation carried through the converged equalizer, so it is the
       one place before MP where the receive channel's wideband SNR can be
       measured on the signal the data mode will actually use.  The L1/L2
       probe cannot substitute: it is 21 sparse tones, its per-bin ratio
       carries the DFT's coherent processing gain, and it does not excite
       whatever signal-proportional distortion the far transmitter adds. */
    complexf_t phase4_trn_snr_ring[512];
    /* v90_t3_raw index of each ring symbol's equalizer anchor, so the
       measurement can refit the taps the way B1 conditioning will. */
    int64_t phase4_trn_snr_anchor[512];
    /* The refit taps replaced the TRN LMS solution at the end of TRN, so B1
       reads on them and takes v34_rx_b1_training_rate()'s refit table. */
    bool phase4_trn_refit_installed;
    int phase4_trn_snr_fill;
    int phase4_trn_snr_pos;
    float phase4_trn_snr_db;
    int phase4_trn_snr_rate_n;
    uint32_t phase4_trn_scramble_tap[2][2][2][24];
    uint16_t phase4_trn_one_count_tap[2][2][2][24];
    uint32_t phase4_trn_scramble[24];
    uint8_t phase4_trn_prev_z[24];
    uint8_t phase4_trn_prev_valid[24];
    uint16_t phase4_trn_one_count[24];
    int phase4_trn_lock_hyp;
    int phase4_trn_lock_score;
    int phase4_trn_lock_tap;
    int phase4_trn_lock_order;
    int phase4_trn_lock_domain;
    int phase4_trn_current_hyp;
    int phase4_trn_current_score;
    int phase4_trn_current_tap;
    int phase4_trn_current_order;
    int phase4_trn_current_domain;
    uint32_t phase4_trn_recent_scramble;
    uint16_t phase4_trn_recent_window_bits;
    uint16_t phase4_trn_recent_window_ones;
    uint16_t phase4_trn_recent_window_fill;
    int phase4_trn_recent_score;
    /*! \brief Histogram of the differential dibit over the Phase 4 TRN
        scoring window.  TRN is scrambled ones, so the four dibits must all
        appear; a histogram concentrated on ONE of them is a constant rotation
        -- a carrier offset the loop has not removed -- and the descrambler's
        ones-score is then an artefact of that constant, not a lock.  Measured
        against the RasFinder: a call whose Phase 4 reported a 100% TRN lock
        was 97% dibit 1, and no MP frame ever validated. */
    int phase4_trn_dibit_hist[4];
    uint8_t phase4_trn_recent_symbol_ones[256];
    uint8_t phase4_trn_recent_active;

    /*! \brief V.34 12.4 half-duplex control channel start-up: PPh detection.
        PPh (10.2.4.5) is four periods of a fixed 8-symbol sequence, sent
        unscrambled and undifferentiated, so it is found by correlating the
        control channel symbols against the known pattern.  |correlation| is
        used, which is invariant to the arbitrary carrier phase the CC
        demodulator starts with -- there is no equalizer on this channel. */
    complexf_t pph_corr[2][8];
    float pph_corr_energy;
    float pph_corr_weight;
    bool pph_bounded_acquisition;
    complexf_t pph_history[2][16];
    int pph_history_count[2];
    /*! \brief Set once PPh has been detected in V34_RX_STAGE_CC, so the
        detector stops and the MPh scanner below owns the symbol stream. */
    bool pph_detected;
    int hdx_control_rx_rate;
    bool cc_qam_started;
    complexf_t cc_qam_reference;
    float cc_qam_gain;
    complexf_t cc_qam_mid;
    /*! Clause 12.6: Sh/Sh-bar acquisition at both T/2 eye phases. */
    bool hdx_cc_resync;
    bool hdx_sh_seen;
    bool hdx_tone_a_present;
    bool hdx_repeated_info0_pending;
    bool hdx_retrain_peer_tone;
    float hdx_retrain_g1, hdx_retrain_g2, hdx_retrain_energy;
    int hdx_retrain_samples, hdx_retrain_tone_samples;
    bool hdx_ac_seen;
    complexf_t hdx_ac_previous[2];
    int hdx_ac_count[2];
    complexf_t hdx_sh_history[2][32];
    int hdx_sh_count[2];
    /*! \brief The control channel's own AGC level estimate.  See
        CC_AGC_TARGET_MAG in v34rx.c for why it cannot inherit the primary
        channel's. */
    float cc_level;
    float cc_stat_sum;
    float cc_stat_err;
    float cc_stat_worst;
    int cc_stat_n;
    /*! \brief Symbols spent in V34_RX_STAGE_CC hunting PPh, for 12.4.3.2 and
        12.4.4.1's three second bounds and for the detection log. */
    int pph_hunt_bauds;
    /*! \brief The winning PPh correlator phase on the previous T/2 step, and
        how many consecutive steps it has won for. */
    int pph_best_phase[2];
    int pph_hold_steps[2];
    /*! \brief V.34 12.4.2.1: set once the half-duplex recipient has trained on
        the source's PP and TRN, so the primary channel receiver watches for
        the silence that ends Phase 3 and then moves to the control channel. */
    bool hdx_await_trn_end;
    /*! \brief Consecutive near-zero primary channel symbols seen while
        hdx_await_trn_end is set. */
    int hdx_silence_bauds;

    /* MP or MPh receive tracking data */
    int mp_count;
    int mp_len;
    int mp_and_fill_len;
    int mp_seen;
    bool last_rx_mp_valid;
    mp_t last_rx_mp;
    /*! \brief Baud count when mp_seen was first set to 1 (for E-detect timeout) */
    int mp_accepted_baud;
    /*! \brief Bits received since the last accepted MP frame ended, and that
        frame's length: the grid a later E must fall on if an MP' is lost. */
    /*! 11.7: the peer's MP asked for zero rates in both directions during a
        renegotiation, and the exchange then completed. */
    bool cleardown_requested;
    bool cleardown_ack_seen;        /* peer MP' requesting zero in both directions */
    bool cleardown_complete;
    int mp_bits_since_frame;
    int mp_last_frame_bits;
    /*! \brief Consecutive bauds of above-threshold equalizer output seen
        since entering Phase 4 MP search, used to require the CMA
        equalizer time to re-adapt after a post-TRN silence/ramp-up gap
        before a preamble lock is attempted (see MP_LOCK_MIN_SIGNAL_MAG2
        and MP_LOCK_SETTLE_BAUDS in v34rx.c). Reset to 0 whenever the
        signal drops back below threshold. */
    int mp_signal_settle_bauds;
    int mp_remote_ack_seen;
    /* CRC-valid far-end MP' frames accepted this Phase 4 (bit 33 set).  The
       transmitter compares it with the count when its own MP' began, so it
       sends E only after an MP' received while sending MP' (11.4.1.1.3). */
    int mp_remote_ack_count;
    int mp_hypothesis;
    uint32_t mp_hyp_scramble[24];
    uint32_t mp_hyp_bitstream[24];
    uint8_t mp_frame_bits[188];
    int mp_frame_pos;
    int mp_frame_target;
    int mp_early_rejects;
    /* MP0 majority-vote accumulators, one per dibit hypothesis.  Above 2400
       baud the MP hypothesis churns between frames, so a single accumulator
       keyed on "the current hypothesis" was reset before it ever reached the
       three frames the vote needs.  Keeping one bin per hypothesis lets the
       true one accumulate across the churn. */
    int16_t mp0_vote_counts[24][88];
    int mp0_vote_frames_by_hyp[24];
    /* Consecutive frames read under one uninterrupted lock, per hypothesis. */
    int mp0_vote_same_lock[24];
    int mp0_vote_last_hyp;
    int mp0_vote_frames;
    int mp0_vote_hyp;
    int16_t mp1_vote_counts[188];
    int mp1_vote_frames;
    int mp1_vote_hyp;
    int mp_phase4_default_scrambler_tap;
    int mp_phase4_default_bit_order;
    int mp_phase4_default_domain;
    int mp_phase4_reject_streak;
    int mp_phase4_nolock_count;
    int mp_phase4_alt_tap_active;
    int mp_phase4_alt_order_active;
    int mp_phase4_alt_domain_active;
    int mp_phase4_retry_mode;
    int mp_phase4_bit_order;
    int mp_phase4_domain;
    int mp_phase4_force_abs_active;
    int mp_phase4_diff_collapse_streak;
    int mp_phase4_diff_recover_streak;
    /*! \brief Decision-aided Phase 4 carrier acquisition: expected absolute
        symbol angle (DDS phase units), integrated from the hypothesis-locked
        differential dibit decisions.  Seeded by snapping the received angle
        to the 45-degree constellation family at lock, so the loop pulls the
        constellation onto the true grid up to a 90-degree ambiguity (which
        V.34's differential quadrant bits absorb in data mode). */
    uint32_t phase4_da_expected_ang;
    /*! \brief True once the decision-aided tracker has been seeded. */
    int phase4_da_active;
    /*! \brief Sticky: the tracker has seeded at least once this Phase 4.
        Keeps CMA muted through the CPt-to-CP silence so it cannot
        re-randomize the data-aided equalizer solution on line noise. */
    int phase4_da_seeded;
    /*! \brief Post-equalizer derotator (DDS phase units) owned by the
        decision-aided tracker.  The phase wander it corrects comes from the
        CMA equalizer's phase-blind tap rotation, which sits downstream of
        the carrier NCO -- correcting there fights the equalizer's group
        delay, so the rotation is taken out at the equalizer output where the
        loop delay is zero and a deadbeat update is stable. */
    uint32_t phase4_da_derot;
    /*! \brief Per-symbol advance of that derotator, in the same DDS units: the
        residual carrier FREQUENCY, which the phase term alone cannot remove.
        Training leaves about 0.7 Hz here, and 10.1.3.1's B1 is a known
        sequence long enough to measure it -- without which data mode relies on
        a decision-directed loop that can hold a dense constellation but never
        acquire one. */
    int32_t phase4_da_derot_rate;
    /*! \brief Running mean squared distance of data-mode symbols from the
        constellation grid, and the baseline it settled at just after B1.  The
        decision-directed equalizer may only adapt while the first is close to
        the second: on a real line a disturbance the frozen-tap receiver rides
        out is one the adapting one turns permanent, because it then trains on
        decisions the disturbance has already made wrong. */
    float data_decision_ema;
    /*! Dense-data Mueller/Muller clock loop: normalized detector,
        phase/frequency in 1/192-sample scheduling units. */
    float data_timing_error;
    complexf_t data_timing_previous;
    complexf_t data_timing_decision;
    float data_timing_phase;
    float data_timing_frequency;
    /*! The frequency term a healthy data mode had settled at, and the baud
        rate it was learned at (0 = none yet).  It measures the peer's clock
        against ours, which a §11.6 renegotiation or §11.5 retrain does not
        change, so each later entry into data mode starts from it rather
        than from zero (v34rx_data.c). */
    float data_timing_frequency_carry;
    int data_timing_carry_baud;
    float data_timing_power;
    int data_timing_count;
    float data_decision_baseline;
    /* Data-mode equalizer tap-energy centroid at B1, and a symbol counter for
       steering the sampling instant back to it (v34rx_data.c). */
    float data_tap_centroid_ref;
    int data_centroid_count;
    /*! Integral path of the DATA timing steer: units of eq_put_step per update. */
    float data_steer_rate;
    /*! Fractional eq_put_step carried between updates. */
    float data_steer_frac;
    /*! The last B1 that matched its template (normalized correlation >= 0.9):
        its search offset and conjugation, reused when a later B1 does not. */
    bool b1_good_valid;
    int b1_good_offset;
    /*! Mapping frames the far end's 8.2 switching pattern runs ahead of a
        counter reset at the start of B1 (0 per 8.2/10.1.3.1; 1 for the
        MT5634SMI).  Set by v34_rx_b1_search(), per call. */
    int b1_swp_frames;
    bool b1_good_conjugate;
    /*! The good B1's b1_swp_frames, which a B1 that matches no template
        keeps along with its offset and conjugation. */
    int b1_good_swp_frames;
    int data_decision_count;
    int last_logged_mp_diag_state;

    int dft_ptr;
#if defined(SPANDSP_USE_FIXED_POINT)
    int16_t dft_buffer[160];
    int32_t l1_l2_gains[25];
    int32_t l1_l2_phases[25];
    int32_t base_phase;
    complexf_t last_sample;
    #else
    complexf_t dft_buffer[160];
    float l1_l2_gains[25];
    float l1_l2_phases[25];
    float base_phase;
    complexf_t last_sample;
#endif
    int l1_l2_duration;
    /*! L2-only accumulation used to derive the V.34/V.90/V.92 INFO1
        probing fields.  V.92 Table 17 requires probing results, rather than
        configured transmitter defaults. */
    float l1_l2_gain_sum[25];
    int l1_l2_gain_count;
    float l1_l2_noise_sum;
    int l1_l2_noise_count;
    float l1_l2_prev_1050_phase;
    float l1_l2_1050_phase_step_sum;
    int l1_l2_1050_phase_step_count;
    int l1_l2_have_prev_1050_phase;
    /* Set once a block after L1 is no longer L2 (the call modem's INFO1c or
       Tone B has started); no later block is measured. */
    int l1_l2_probe_ended;
    /* Mean of the probe's empty bins in each L1 block, and their median. */
    float l1_l2_l1_empty[8];
    float l1_l2_empty_floor;

    int current_demodulator;

    /*! \brief Phase 4 S signal detection: count of data_bits=2 in sliding window */
    int s_detect_count;
    /*! \brief How many Tone A phase reversals have been recognised so far.
               Owned solely by the Tone A detector. This progress used to live
               in received_event, which the TX state machine clears in 39
               places, so a reversal sequence could be reset to zero between
               reversals and never reach the third. */
    int phase2_reversal_count;
    /*! \brief How many Phase 2 L1/L2 probes have completed.  Unlike
               received_event, this is not cleared when TX consumes an
               unrelated INFO or tone event. */
    int phase2_l2_count;
    /*! \brief Phase 4 S signal detection: 32-bit circular window of data_bits==2 flags */
    uint32_t s_window;

    /*! \brief Last values emitted by debug stage-change logging. */
    int last_logged_stage;
    int last_logged_event;
    int last_logged_demodulator;
    bool training_failed_reported;

    /*! \brief Used to align the transmit and receive positions, to ensure things like
               round trip delay are properly handled. */
    span_sample_timer_t sample_time;

    span_sample_timer_t tone_ab_hop_time;

    logging_state_t *logging;
} v34_rx_state_t;

/*!
    V.34 modem descriptor. This defines the working state for a single instance
    of a V.34 modem.
*/
struct v34_state_s
{
    int hdx_control_requested_rate;
    bool hdx_control_asymmetric;
    /*! \brief True if this is the calling side modem. */
    bool calling_party;
    /*! \brief True if this is a full duplex modem. */
    bool duplex;
    /*! The current source end when in half-duplex mode. One of
        V34_HALF_DUPLEX_SOURCE or V34_HALF_DUPLEX_RECIPIENT. */
    int half_duplex_source;
    /*! The current operating state when in half-duplex mode. One of
        V34_HALF_DUPLEX_CONTROL_CHANNEL, _PRIMARY_CHANNEL or _SILENCE.
        NOT a bool: those are 2, 3 and 4, so a bool collapses all three to
        true and no reader can tell the control channel from the primary
        channel from silence. */
    int half_duplex_state;
    /*! \brief The bit rate of the modem. */
    int bit_rate;

    v34_tx_state_t tx;
    v34_rx_state_t rx;
    modem_echo_can_state_t *ec;

    /*! \brief True when using the primary channel (Phase 3/4 and data mode).
        During Phase 2, both sides use 1200 Hz DPSK; during Phase 3+, TX and RX
        use separated carriers (e.g. 1829/1920 Hz at 3200 baud).  External echo
        cancellers should only operate when this flag is true. */
    bool primary_channel_active;

    /*! \brief Error and flow logging control */
    logging_state_t logging;
};

#endif
/*- End of file ------------------------------------------------------------*/
