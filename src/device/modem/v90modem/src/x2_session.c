#include "x2_session.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define PI 3.14159265358979323846
static uint16_t crc_step(uint16_t crc, unsigned bit)
{
    return (uint16_t)((crc >> 1) ^ (((crc ^ bit) & 1) ? 0x8408 : 0));
}
int x2_info_encode(uint32_t body, unsigned n, uint8_t *bits)
{
    unsigned i; uint16_t crc = 0xffff;
    if (!bits || (n != 7 && n != 17) || body >= (1u << n)) return -1;
    for (i = 0; i < 12; ++i) bits[i] = (0x4ef >> i) & 1;
    for (i = 0; i < n; ++i) { bits[12+i] = (body >> i) & 1; crc = crc_step(crc, bits[12+i]); }
    for (i = 0; i < 16; ++i) bits[12+n+i] = (crc >> i) & 1;
    for (i = 0; i < 4; ++i) bits[28+n+i] = 1;
    return (int)(32+n);
}
int x2_info_decode(const uint8_t *bits, unsigned n, uint32_t *body)
{
    uint32_t value = 0; unsigned i; uint16_t crc = 0xffff, received = 0;
    if (!bits || !body || (n != 7 && n != 17)) return -1;
    for (i = 0; i < n+16; ++i) if (bits[i] > 1) return -1;
    for (i = 0; i < n; ++i) { value |= (uint32_t)bits[i] << i; crc = crc_step(crc,bits[i]); }
    for (i = 0; i < 16; ++i) received |= (uint16_t)(bits[n+i] << i);
    /* Both CRC transmission conventions are found by the independent capture
     * decoder. Body semantics are still checked before selecting x2. */
    if (received != crc && received != (uint16_t)(crc ^ 0xffff)) return -1;
    *body = value; return 0;
}
int x2_marker_parse(unsigned marker, unsigned answering, unsigned *index, unsigned *high)
{
    unsigned first, second, own;
    if (marker > 127 || answering > 1 || !index || !high) return -1;
    first = (marker >> 1) & 7; second = (marker >> 4) & 7;
    own = answering ? first : second;
    if (own != 6) return -1;
    *index = answering ? second : first; *high = marker & 1; return 0;
}
static uint8_t linear_ulaw(int sample)
{
    int sign = sample < 0 ? 0x80 : 0, exponent = 7, mask = 0x4000;
    if (sample < 0) sample = -sample;
    if (sample > 32635) sample = 32635;
    sample += 132;
    while (exponent > 0 && !(sample & mask)) { --exponent; mask >>= 1; }
    return (uint8_t)~(sign | (exponent << 4) | ((sample >> (exponent+3)) & 15));
}
static uint8_t linear_code(x2_session_t *s,int sample)
{
    if(!s->alaw)return linear_ulaw(sample);
    int mask=sample>=0?0xd5:0x55;
    if(sample<0)sample=-sample-1;
    unsigned seg=0,v=(unsigned)sample|255;
    while(v>>=1)++seg;
    seg-=7;
    return (uint8_t)(((seg<<4)|((sample>>(seg?seg+3:4))&15))^mask);
}
int x2_session_init_symmetric(x2_session_t *s,unsigned alaw,unsigned answering)
{
    if(answering>1 || alaw>1 || x2_session_init(s))return -1;
    s->alaw=alaw;s->symmetric=1;s->answering=answering;
    x2_sym_link_init(&s->sym,answering,NULL,NULL,NULL);
    return 0;
}
static int ones(void *unused) { (void)unused; return 1; }
int x2_session_init(x2_session_t *s)
{
    unsigned i;
    if (!s) return -1;
    memset(s,0,sizeof(*s)); s->stage=X2_INFO0;s->answering=1;
    s->upstream_rate_mask=0x3fff;
    s->downstream_rate_mask=0x7fff;
    /* Captured I-modem INFO0 body 11111111101111000, first bit first.
     * This is V.34's 17-bit INFO0, not V.90's extended INFO0d. */
    s->info_body=0x3dff;
    /* ME_X2_HIGH_POWER=0 withdraws bit 10, the -6 dBm constellation, as the
     * I-modem's S58=0 does. IBM's 56K PC Card needs that with its TC 1.10.17a,
     * which announces the bit but lacks that set's data tables. */
    const char *high=getenv("ME_X2_HIGH_POWER");
    if(high && atoi(high)==0)s->info_body&=~0x400u;
    x2_info_encode(s->info_body,17,s->info_bits);
    /* V.34 10.1.2.4/Table 17, 24 periods in 160 ms. The captured x2
       digital-server probe (5.01..5.17 s) has RMS 2450, not ordinary
       analogue L1's 6 dB boost. Preserve that PCM-server level here. */
    static const unsigned frequencies[]={150,300,450,600,750,1050,1350,1500,1650,1950,2100,2250,2550,2700,2850,3000,3150,3300,3450,3600,3750};
    static const int signs[]={1,-1,1,1,1,1,1,1,-1,1,1,-1,1,-1,1,-1,-1,-1,-1,1,1};
    for(unsigned n=0;n<160;++n) {
        double x=0;
        for(unsigned j=0;j<21;++j)x+=signs[j]*cos(2*PI*frequencies[j]*n/8000.0);
        s->probe[n]=(int16_t)lrint(750*x);
    }
    for(i=0;i<40;++i)s->info_rx[i].clock=i*200;
    x2_scrambler_init(&s->training_scrambler,18,0);
    return 0;
}
int x2_session_init_client(x2_session_t *s,uint16_t pcm_mask,uint16_t upstream_mask,unsigned md)
{
    if(x2_session_init(s))return -1;
    s->client=1;s->answering=0;
    /* The Courier's INFO0 (Draft 0.33 3.3, Table 3B): body bits 12..28
     * 11111111100001000 -- 3200 high carrier (bit 18), asymmetry 0 and CME
     * clear (bits 21..24), so the server's word differs in bit 24 and its
     * gate takes the marker path (clause 12.2). */
    s->info_body=0x21ff;
    x2_info_encode(s->info_body,17,s->info_bits);
    /* Clause 5.1: two lead-in ones, then the 39-bit framed marker. Body 4d:
     * high carrier, PCM (index 6) downstream to us, V.34 index 4 (3200)
     * upstream -- the originator value the server parse accepts. */
    s->marker_bits[0]=s->marker_bits[1]=1;
    if(x2_info_encode(0x4d,7,s->marker_bits+2)!=39)return -1;
    return x2_client_init(&s->cl,pcm_mask,upstream_mask,md);
}
void x2_session_set_alaw(x2_session_t *s)
{
    if(!s || s->symmetric)return;
    s->alaw=1;
    if(s->client){x2_client_set_alaw(&s->cl);return;}
    /* The I-modem's tag-70 capability word carries bit 9 for S58 4 ("Force
       x2 A-law mode", supervisor b2801), and its INFO0 body is that word. */
    s->info_body|=0x200;
    x2_info_encode(s->info_body,17,s->info_bits);
}
static void mp_received(void *context,const x2_mp_t *mp)
{
    x2_session_receive_mp(context,mp);
}
void x2_session_set_payload_source(x2_session_t *s,x2_get_bit_func_t get_bit,void *context)
{
    if(s){s->payload_source=get_bit;s->payload_context=context;}
}
void x2_session_receive_mp(x2_session_t *s,const x2_mp_t *mp)
{
    x2_pcm_config_t c;unsigned eligible,n=0;
    if(!s||!mp||s->stage<X2_TRAIN_C||s->stage>X2_RECORD_TX)return;
    int index=x2_short_record_config_power(mp,s->downstream_rate_mask,s->high_power,&c);
    if(index<0){s->stage=X2_FAILED;return;}
    /* W2 is the V.34 upstream capability mask, independent of PCM N1.
     * Highest allowed N no greater than N2; bit zero represents N=1.
     * V.34 Table 2 has no 33600 (N=14) at our marker's 3200 baud, though a
     * Megahertz x2 card offers it (MP 0384/3ffe). */
    eligible=0x1fff&s->upstream_rate_mask&mp->words[1]&((1u<<((mp->words[0]>>6)&15))-1);
    while(eligible){++n;eligible>>=1;}
    if(!n || n>14){s->stage=X2_FAILED;return;}
    s->peer_mp=*mp;s->data_config=c;s->selected_index=(unsigned)index;
    s->upstream_rate_n=n;s->mp_valid=1;
    if(s->reneg)s->reneg_ack=1;   /* ACK the record from here on */
}
static void build_record(x2_session_t *s)
{
    uint16_t words[3]={(uint16_t)(0xd000|(s->selected_index<<2)|(s->upstream_rate_n<<6)),
                       s->downstream_rate_mask,0};
    if(s->reneg) {
        /* Ie030002 in-data fall forward (captured I-modem pair, 50.25 s):
         * 733c x10 then f33c -- our highest PCM index as the ceiling the
         * Courier selects under, the current upstream N, and bit 15
         * (ACK) only once its new MP has arrived. Bit 13 (Courier B06E
         * nonlinear encoding) stays clear: our upstream is linear. */
        unsigned ceiling=15;
        while(ceiling>1 && !(s->downstream_rate_mask&(1u<<(ceiling-1))))--ceiling;
        words[0]=(uint16_t)((s->reneg_ack?0xd000:0x5000)|(ceiling<<2)|(s->upstream_rate_n<<6));
    }
    /* Draft 0.33 section 20: W2 advertises THIS endpoint's rate
     * capabilities. Courier 403 A675..A690 intersects this PCM mask
     * with its own N1 ceiling for receive data. Copying its upstream
     * V.34 mask (e.g. 03FE) excludes PCM index 1 and makes A661 return
     * zero; C573 then reads an instruction instead of a B-table entry. */
    uint16_t crc=0xffff;unsigned p=0;
    memset(s->record_bits,0,sizeof(s->record_bits));
    for(unsigned i=0;i<17;++i)s->record_bits[p++]=1;
    ++p;
    for(unsigned j=0;j<3;++j) {
        for(unsigned i=0;i<16;++i) {
            unsigned bit=(words[j]>>i)&1;
            s->record_bits[p++]=(uint8_t)bit;crc=crc_step(crc,bit);
        }
        ++p;
    }
    for(unsigned i=0;i<16;++i)s->record_bits[p++]=(uint8_t)((crc>>i)&1);
    s->record_ack_built=s->reneg_ack;
}
static int record_bit(void *context)
{
    x2_session_t *s=context;
    if(s->record_position==0 && s->reneg && s->record_ack_built!=s->reneg_ack)build_record(s);
    unsigned bit=s->record_position<X2_RECORD_BITS?s->record_bits[s->record_position]:0;
    if(++s->record_position>=x2_record_length(&s->training_mapper.config))s->record_position=0;
    return (int)bit;
}
static int payload_bit(void *context)
{
    x2_session_t *s=context;
    if(s->stage!=X2_PAYLOAD||!s->payload_source)return 1;
    return s->payload_source(s->payload_context);
}
static void stage(x2_session_t *s, x2_session_stage_t next)
{
    s->stage=next;s->stage_samples=0;
    if(next==X2_INFO0) {
        s->a_reversals=s->b_reversed=s->b_present=s->b_stable=0;
        s->b_samples=s->b_position=s->b_crossing_valid=0;
    }
    /* The Courier's first burst (PP, TRN) trains the MP receiver's
     * equalizers and baud clock before any MP is framed: on a hardware
     * Courier that halved the time to the first qualified MP (14.85 s
     * against 15.11 s into the call) and doubled the CRC-valid frames. */
    if(next==X2_UPSTREAM_WAIT){x2_mp_rx_init(&s->mp_rx,mp_received,s);s->mp_rx.train_only=1;}
    if(next==X2_TRAIN_C) {
        if(s->mp_rx.train_only)x2_mp_rx_restart(&s->mp_rx);
        else x2_mp_rx_init(&s->mp_rx,mp_received,s);
    }
    if(next==X2_CLIENT_MARKER)s->info_clock=s->info_position=0;
    /* A client retrain's tone exchange is the answer side's; from the probe
       on it is the client again. */
    if(next==X2_CLIENT_PROBE && s->client)s->answering=0;
    if(next==X2_DATA_STARTUP) {
        /* Ie030002 A8F1/C940 (039F bit 7 clear): six final training
         * samples, CFF4 bank selection, 0FF0 mapped samples, then CC02.
         * No C998 reset occurs: retain source history, parity and monitor. */
        s->training_mapper.config=s->data_config;
        s->training_mapper.get_bit=payload_bit;s->training_mapper.user_data=s;
    }
    if(next==X2_TRAIN_B)x2_scrambler_init(&s->training_scrambler,18,0);
    if(next==X2_TRAIN_E) {
        x2_pcm_config_t c;x2_training_config_power(&c,s->high_power);
        if(x2_pcm_tx_init(&s->training_mapper,&c,18,ones,NULL))s->stage=X2_FAILED;
    }
    if(next==X2_RECORD_TX) {
        /* x2 Draft 0.33 sections 6, 20 and 21; Ie030002 CBB8/B54C
         * transmit a THREE-word record in the retained training banks,
         * unlike the Courier's four-word upstream MP. CBB5's data-bank
         * rebuild is not executed in the successful native startup.
         * C9F8 resets source/parity before the 54-sample alignment word.
         * The 85 protected/framing bits occupy whole mapper frames, four
         * of 24 bits at MD=5 (x2_record_length);
         * B58B supplies zero fill until the next record starts. Retain the
         * native ACK/expanded/64-state flags; N2 is the upstream rate,
         * independently from the PCM index. Courier B06E tests bit 13 for
         * nonlinear encoding: keep it clear because the upstream receiver
         * uses a linear constellation (V.34 9.7). */
        build_record(s);
        s->record_position=0;
        x2_pcm_config_t c;x2_training_config_power(&c,s->high_power);
        /* In data the record rides the index-1 (B=19) data allocation at
         * the current MD, not the training alphabet: the captured I-modem
         * record decodes there (pair capture, 25.2 s, from index 1), and
         * from index 6 the Courier ACKs it there and in neither the index-6
         * banks nor the training banks (19 Oct). From index 1 that is also
         * the current allocation, so the observed I-modem cannot tell the
         * two apart; nothing here suggests the startup allocation instead. */
        if(s->reneg && x2_short_profile_power(1,s->reneg_config.independent_signs,s->high_power,&c))s->stage=X2_FAILED;
        if(s->record_continues) {
            /* E's mapper as it stands; only its source changes. */
            s->record_continues=0;
            s->training_mapper.get_bit=record_bit;s->training_mapper.user_data=s;
        } else if(x2_pcm_tx_init(&s->training_mapper,&c,18,record_bit,s))s->stage=X2_FAILED;
    }
}
static void fail(x2_session_t *s,x2_session_failure_t why)
{
    if(s->stage==X2_FAILED)return;
    s->failure=why;s->failed_stage=s->stage;stage(s,X2_FAILED);
}
void x2_session_fail(x2_session_t *s,x2_session_failure_t why)
{
    if(s)fail(s,why);
}
static void info_bit(x2_session_t *s,x2_info_hypothesis_t *h,unsigned bit)
{
    if(!h->count) {
        h->sync=((h->sync<<1)|bit)&255;
        if(h->sync==0x72)h->count=1;
        return;
    }
    h->bits[h->count-1]=(uint8_t)bit;
    unsigned length=h->count++;
    uint32_t body;
    if(!s->client && s->peer_info_valid && !s->peer_not_client && length==23 && !x2_info_decode(h->bits,7,&body)) {
        unsigned index,high;
        /* At startup we answer; in our retrain the marker comes the other
           way round (69, x2_session_client_retrain). */
        if(!x2_marker_parse(body,s->answering,&index,&high)) {
            h->count=0;
            if(index!=4 || !high){stage(s,X2_FAILED);return;}
            s->marker=(uint8_t)body;s->marker_valid=1;++s->accepted_frames;
            stage(s,X2_UPSTREAM_WAIT);
            return;
        }
    }
    if(length!=33)return;
    h->count=0;
    if(x2_info_decode(h->bits,17,&body)){++s->rejected_frames;return;}
    if(!(body&0x40))return;
    if(s->symmetric) {
        if(x2_info_role_select(0x3dff,body)!=X2_ROLE_SYMMETRIC)return;
    } else if(s->client) {
        /* Clause 12.2 from the client side: the peer must be the server. */
        if(x2_info_role_select(s->info_body,body)!=X2_ROLE_CLIENT)return;
    } else s->peer_not_client=(body&0x1800)!=0;
    unsigned repeated=s->peer_info_valid && s->stage==X2_TONE_A && !s->a_reversals;
    s->peer_capabilities=(uint16_t)body;s->peer_info_valid=1;++s->accepted_frames;
    /* Ie030002 95cb..95d4: ffd9 |= 4, the -6 dBm constellation, when both
     * INFO0 bodies carry capability bit 10. A Courier at its defaults sends
     * 25ff; with S58 bit 4 set it sends 21ff and both stay on the low set.
     * Server only: the client's receiver has the low banks alone. */
    s->high_power=!s->client && !s->symmetric && (body&0x400) && (s->info_body&0x400);
    {   const char *align=getenv("ME_X2_STARTUP_ALIGN");
        s->startup_align=align && atoi(align)!=0;
    }
    /* V.34 Table 14 bit 28 and Courier 8E8B/9120/9141: during error
     * recovery the peer repeats 17-bit INFO0 with ACK, even after the
     * first INFO0 was accepted. V.34 11.2.2.2.1 also requires recovery
     * on repeated INFO0c before the tone exchange, even without its ACK.
     * Do not reinterpret either frame as a 7-bit marker. */
    if(((body&0x10000) || repeated) && !s->info_bits[28]) {
        x2_info_encode(s->info_body|0x10000,17,s->info_bits);
        s->info_position=s->info_clock=0;
        stage(s,X2_INFO0);
    }
    for(unsigned i=0;i<40;++i)s->info_rx[i].count=0;
}
/* Draft 0.33 clause 6: the Courier restarts with V.34 S/S-bar while
 * digital J repeats. Inspect the line, independent of a stale TRN equalizer.
 * At 3200/high the alternating S waveform has lines at 320/1920/3520 Hz.
 * Require sustained coherent S, then its polarity reversal into S-bar.
 * A time limit or S onset alone must not release the J acknowledgement.
 * The 40-sample window adds at most one window of detection latency. */
/* The Courier opens an in-data rate change (after its rate check measures a
 * higher PCM index: DSP 0020 reports, then supervisor 0054) with V.34 S for
 * 128T, S-bar and SCR, then its MP and E -- V.90 9.6.2.1's shape. Its DSP
 * then waits up to 1.5 s for the server's RECORD_ALIGN sign pattern (eight
 * --+++- periods then the reversed group; Courier f7d8..f854 matches 0x71c7
 * four times, then 0x71f8) before falling back to a Tone A retrain. */
static void begin_renegotiation(x2_session_t *s)
{
    if(s->stage!=X2_PAYLOAD || s->reneg || s->symmetric)return;
    s->reneg=1;s->reneg_ack=0;++s->renegotiations;
    s->reneg_s_sample=s->rx_samples;s->reneg_s_onset=s->s_onset;
    s->reneg_config=s->data_config;
    s->mp_valid=0;
    x2_mp_rx_init(&s->mp_rx,mp_received,s);
    s->mp_rx.four_point=1;
}
static void upstream_s_sample(x2_session_t *s, int16_t sample)
{
    static const unsigned frequencies[] = {320,1920,3520};
    double re[3]={0}, im[3]={0}, power[3], energy=0, total=0, a_re=0, a_im=0;
    unsigned j,k; int stable=1, reversed=1;
    s->s_window[s->s_position++]=sample;s->s_position%=40;
    if(++s->s_samples<40 || s->s_samples%5)return;
    for(j=0;j<40;++j) {
        double x=s->s_window[(s->s_position+j)%40];
        uint64_t time=s->rx_samples+1-40+j;
        energy+=x*x;
        for(k=0;k<3;++k) {
            double phase=2*PI*frequencies[k]*(double)(time%200)/8000;
            re[k]+=x*cos(phase);im[k]-=x*sin(phase);
        }
        a_re+=x*cos(2*PI*2400*(double)(time%10)/8000);
        a_im-=x*sin(2*PI*2400*(double)(time%10)/8000);
    }
    /* V.90 9.5.2.1 retrain: the Courier abandons a rate change it was not
     * answered in, or retrains outright in data, with 70 ms of silence then
     * 2400 Hz Tone A and the 1800 Hz guard (0.8 of the power in Tone A).
     * Nothing in x2 data is a pure 2400 Hz line for 40 ms. Answer it
     * (9.5.1.2) while the call has retrains left; otherwise end the call
     * with the cause, rather than send data nobody is decoding. */
    if(energy>=40*250.0*250.0 && a_re*a_re+a_im*a_im>=0.6*20*energy) {
        if(++s->tone_a_windows>=64) {
            if(s->retrains<s->max_retrains && !x2_session_server_retrain(s))return;
            fail(s,X2_FAILURE_PEER_RETRAIN);return;
        }
    } else s->tone_a_windows=0;
    for(k=0;k<3;++k){power[k]=re[k]*re[k]+im[k]*im[k];total+=power[k];}
    if(energy<40*10000.0 || total<0.75*energy*20
       || power[0]<0.08*total || power[1]<0.08*total || power[2]<0.08*total) {
        /* Preserve the last coherent reference across the reversal's short
         * cancellation window, but abandon it after 10 ms without S. */
        if(s->stage==X2_PAYLOAD && s->s_stable>=32 && s->s_missing==1)begin_renegotiation(s);
        if(++s->s_missing>16)s->s_stable=0;
        return;
    }
    s->s_missing=0;
    for(k=0;k<3;++k) {
        double reference=s->s_reference_re[k]*s->s_reference_re[k]
                        +s->s_reference_im[k]*s->s_reference_im[k];
        double dot=re[k]*s->s_reference_re[k]+im[k]*s->s_reference_im[k];
        double norm=sqrt(power[k]*reference);
        if(dot<0.85*norm)stable=0;
        if(dot>-0.80*norm || norm==0)reversed=0;
    }
    if(s->s_stable>=32 && reversed) {x2_session_upstream_s_bar(s);return;}
    if(!stable)s->s_stable=0;
    if(++s->s_stable==1)s->s_onset=s->rx_samples+1-40;
    for(k=0;k<3;++k){s->s_reference_re[k]=re[k];s->s_reference_im[k]=im[k];}
}
/* V.34 10.1.2 and 11.2.1.2.3-.5. A 5 ms coherent window
 * distinguishes sustained Tone B from INFO0 phase modulation. Retain the
 * pre-reversal phase through cancellation, and timestamp its zero crossing
 * at the window centre so detector confirmation does not extend the 40 ms.
 * Courier x2 follows this with the short channel probe, then its
 * directional marker in place of ordinary INFO1 (native 9083). */
static void phase2_b_sample(x2_session_t *s,int16_t sample,uint64_t tx_time)
{
    double re=0,im=0,energy=0,guard_re=0,guard_im=0;
    unsigned j;
    s->b_window[s->b_position++]=sample;
    s->b_position%=40;
    if(s->b_samples<40){++s->b_samples;return;}
    for(j=0;j<40;++j) {
        double x=s->b_window[(s->b_position+j)%40];
        double phase=2*PI*(s->answering?1200:2400)*(double)((s->rx_samples+1-40+j)%20)/8000;
        double guard=2*PI*1800*(double)((s->rx_samples+1-40+j)%40)/8000;
        re+=x*cos(phase);im-=x*sin(phase);energy+=x*x;
        guard_re+=x*cos(guard);guard_im-=x*sin(guard);
    }
    double power=re*re+im*im;
    /* V.34 10.1.2.1: an answer modem sends Tone A with the 1800 Hz guard
     * tone, 6 dB down (Ie030002 does; our own server does not). 1800 Hz is
     * three cycles from 2400 Hz in this window, so it is measured apart and
     * counts toward the tone's purity; the reversal tests use 2400 alone. */
    double tone_power=power+(s->answering?0:guard_re*guard_re+guard_im*guard_im);
    double reference=s->b_reference_re*s->b_reference_re+s->b_reference_im*s->b_reference_im;
    double dot=re*s->b_reference_re+im*s->b_reference_im;
    /* V.34 §11.2.1.1.3: caller reverses B 40 ms after the first A
     * reversal, sends reversed B for 10 ms, then waits silently. */
    if(!s->answering && s->b_present) {
        /* Server retrain: after our reversal, the analogue modem reverses
           Tone A back 40 ms later (9.2.2.1.5); our probe follows it. */
        if(s->server_rt && s->a_reversals==1 && !s->a_second_seen) {
            if(reference>0 && dot > 0.8*reference && energy>100000) {
                /* The window centre, where it reversed, is 20 samples back. */
                s->a_second_seen=1;s->probe_tx_sample=tx_time+112-20;
            }
            return;
        }
        if(!s->b_crossing_valid && dot<0) {
            s->b_crossing_sample=s->rx_samples-20;s->b_crossing_valid=1;
        }
        if(!s->b_reversed && reference>0 && dot < -0.8*reference && energy>100000) {
            uint64_t age=s->rx_samples-s->b_crossing_sample;
            s->b_reversed=1;s->second_a_tx_sample=tx_time+(age<320?320-age:0);
        }
        return;
    }
    if(s->a_reversals==1 && s->b_present && !s->b_reversed) {
        if(!s->b_crossing_valid && dot<0) {
            s->b_crossing_sample=s->rx_samples-20;
            s->b_crossing_valid=1;
        }
        if(reference>0 && dot < -0.8*reference && energy>100000) {
            uint64_t age=s->rx_samples-s->b_crossing_sample;
            s->second_a_tx_sample=tx_time+(age<320?320-age:0);
            /* V.34 11.2.1.1.3: it reversed 40 ms after our reversal reached it. */
            s->round_trip=tx_time>s->first_a_tx_sample+age+320
                ? (unsigned)(tx_time-s->first_a_tx_sample-age-320) : 0;
            s->b_reversed=1;
        }
        return;
    }
    if(energy<100000 || 2*tone_power<0.90*40*energy) {
        s->b_stable=0;return;
    }
    if(reference>0 && dot<0.90*sqrt(power*reference))s->b_stable=0;
    s->b_reference_re=re;s->b_reference_im=im;
    if(++s->b_stable>=160)s->b_present=1;
}
/* Client: V.34 11.2.1.2.5 -- after its second Tone A reversal the server
 * sends A for 10 ms and then its 160 ms probe (x2_session.c X2_PROBE; the
 * captured I-modem's at 5.01..5.17 s), and the Courier's marker follows the
 * probe (5.27 s). Track line energy until the probe has come and gone. */
static void client_probe_sample(x2_session_t *s,int16_t sample)
{
    double x=sample;
    s->probe_energy+=(x*x-s->probe_energy)/40;
    if(s->probe_energy>500.0*500.0){++s->probe_loud;s->probe_quiet=0;}
    else if(s->probe_energy<150.0*150.0 && ++s->probe_quiet>=80 && s->probe_loud>=800)
        s->probe_ended=1;
}
void x2_session_rx(x2_session_t *s,const int16_t *samples,size_t count)
{
    size_t k;unsigned i;
    if(!s||!samples)return;
    if(!s->client && s->stage>=X2_UPSTREAM_WAIT && s->stage<=X2_PAYLOAD && !s->mp_rx.e_detected
       && (s->stage>=X2_TRAIN_C || s->mp_rx.train_only))
        x2_mp_rx_audio(&s->mp_rx,samples,count);
    for(k=0;k<count;++k,++s->rx_samples) {
        double phase=2*PI*(s->answering?1200:2400)*(double)(s->rx_samples%20)/8000;
        double re=samples[k]*cos(phase),im=-samples[k]*sin(phase);
        if(s->stage==X2_TONE_A && s->peer_info_valid)
            phase2_b_sample(s,samples[k],s->tx_samples+k);
        if(s->stage==X2_J && !s->s_bar_seen)upstream_s_sample(s,samples[k]);
        if(s->stage==X2_CLIENT_PROBE)client_probe_sample(s,samples[k]);
        if(!s->symmetric && (s->stage==X2_PAYLOAD
           || (s->reneg && s->stage>=X2_RECORD_ALIGN && s->stage<=X2_RECORD_TX))) {
            upstream_s_sample(s,samples[k]);
            /* Bounded: only the Courier's E releases RECORD_TX. */
            if(s->reneg && !s->mp_rx.e_detected && s->stage!=X2_FAILED
               && s->rx_samples-s->reneg_s_sample>X2_RENEG_DEADLINE)
                fail(s,X2_FAILURE_RENEG_TIMEOUT);
        }
        if(s->marker_valid||s->stage==X2_FAILED||(s->client && s->stage>=X2_CLIENT_PROBE))continue;
        for(i=0;i<40;++i) {
            x2_info_hypothesis_t *h=&s->info_rx[i];
            h->re+=re;h->im+=im;h->clock+=600;
            if(h->clock>=8000) {
                double dot=h->re*h->previous_re+h->im*h->previous_im;
                /* Empty signal has no differential phase information. */
                if(h->re*h->re+h->im*h->im>10000 &&
                   h->previous_re*h->previous_re+h->previous_im*h->previous_im>10000)
                    info_bit(s,h,dot<0);
                else {h->count=0;h->sync=0;}
                h->previous_re=h->re;h->previous_im=h->im;
                h->re=h->im=0;h->clock-=8000;
                if(s->marker_valid)break;
            }
        }
    }
}
void x2_session_upstream_j(x2_session_t *s)
{
    if(s && s->stage==X2_UPSTREAM_WAIT) {s->upstream_ready=1;stage(s,X2_ZERO);}
}
void x2_session_upstream_s_bar(x2_session_t *s)
{
    if(s && s->stage==X2_J)s->s_bar_seen=1;
    if(s && s->stage==X2_PAYLOAD)begin_renegotiation(s);
}
static void phase2_b_rearm(x2_session_t *s)
{
    s->b_reversed=s->b_present=s->b_stable=0;
    s->b_samples=s->b_position=s->b_crossing_valid=0;
    s->b_reference_re=s->b_reference_im=0;
}
int x2_session_client_retrain(x2_session_t *s)
{
    if(!s || !s->client || s->stage!=X2_CLIENT)return -1;
    ++s->retrains;
    /* 9.2.2.1.3-.5: the Tone A side, whose first reversal waits for Tone B
     * (the answering branch of x2_session_tx's TONE_A). A retrain sends no
     * INFO0 (9.5.1.1 continues at 9.2.1.1.3), so it is not waited for. */
    s->answering=1;s->peer_info_valid=1;
    phase2_b_rearm(s);
    s->a_reversals=0;s->first_a_tx_sample=s->second_a_tx_sample=0;s->sign=0;
    s->probe_loud=s->probe_quiet=s->probe_ended=0;s->probe_energy=0;
    /* The marker as the other role reads it: x2_marker_parse() checks the
     * second index for 6 on the non-answering side, the first on the
     * answering one. 4d (6, 4) is refused in a retrain and the I-modem clears
     * the call; 69 (4, 6) gets its 0034:0004 retune, as 4d does at startup.
     * On 1200 Hz it is not heard at all. */
    s->marker_bits[0]=s->marker_bits[1]=1;
    x2_info_encode(0x69,7,s->marker_bits+2);
    s->marker_carrier=2400;
    s->rt_silence=560;
    stage(s,X2_TONE_A);
    return 0;
}
int x2_session_server_retrain(x2_session_t *s)
{
    if(!s || s->client || s->symmetric)return -1;
    if(s->stage!=X2_PAYLOAD && !(s->reneg && s->stage>=X2_RECORD_ALIGN && s->stage<=X2_RECORD_TX))
        return -1;
    ++s->retrains;
    /* 9.2.1.1.3: the Tone B side, the non-answering branch of
       x2_session_tx's TONE_A, which reverses 40 ms after the peer's Tone A
       reversal. Neither side sends INFO0 in a retrain (9.5.1.1 continues at
       9.2.1.1.3), so none is waited for. */
    s->answering=0;s->peer_info_valid=1;
    s->a_reversals=s->b_reversed=s->b_present=s->b_stable=0;
    s->b_samples=s->b_position=s->b_crossing_valid=0;
    s->b_reference_re=s->b_reference_im=0;
    s->second_a_tx_sample=0;s->sign=0;
    /* Phase 3 again from the marker: a fresh MP/E receiver (its old E
       would release the new upstream at once), a new record and data banks. */
    s->marker_valid=s->upstream_ready=s->s_bar_seen=0;
    s->mp_valid=0;s->reneg=s->reneg_ack=s->reneg_record_started=s->record_ack_built=0;
    s->tone_a_windows=0;s->s_stable=s->s_missing=s->s_samples=0;
    x2_mp_rx_init(&s->mp_rx,mp_received,s);
    for(unsigned i=0;i<40;++i){s->info_rx[i].count=0;s->info_rx[i].sync=0;}
    s->server_rt=1;s->a_second_seen=0;s->probe_tx_sample=0;
    s->rt_silence=560;
    stage(s,X2_TONE_A);
    return 0;
}
unsigned x2_session_renegotiating(const x2_session_t *s)
{
    return s ? s->reneg : 0;
}
/* RECORD_ALIGN's sign pattern rides each position's lowest-level code of
 * the banks the Courier is decoding: the training banks at startup and the
 * current data banks in data. Every training and index-1 bank starts with
 * A5, so the fixed A5 the I-modem sends (pair capture, 25.2 s) is that rule
 * at index 1. Above index 1 the Courier (403 f7d8..f854) ignores A5: at
 * index 6, where position 0 starts with A3, it never ACKed our record and
 * fell back to Tone A 1.5 s later (docs/x2_implementation.md, 19 Oct). */
static uint8_t align_code(const x2_session_t *s,unsigned position)
{
    return s->reneg ? (uint8_t)((s->reneg_config.banks[position][0]&0xff)|0x80)
                    : s->high_power ? 0x95 : 0xa5;
}
size_t x2_session_tx(x2_session_t *s,uint8_t *octets,size_t count)
{
    size_t k;
    if(!s||!octets)return 0;
    for(k=0;k<count;++k,++s->tx_samples) {
        if(s->rt_silence){--s->rt_silence;octets[k]=linear_code(s,0);continue;}
        unsigned n=s->stage_samples;uint8_t code=0x7f;
        /* Set where the octet comes from linear_code(), already in the
           call's law; every other octet is a µ-law-domain codeword. */
        unsigned coded=0;
        x2_session_stage_t old_stage=s->stage;
        if(n>80000 && s->stage!=X2_FAILED && s->stage!=X2_PAYLOAD && !(s->stage==X2_SYMMETRIC && s->sym.tx_data && s->sym.rx_data)){fail(s,X2_FAILURE_STAGE_TIMEOUT);old_stage=s->stage;n=0;}
        switch(s->stage) {
        case X2_INFO0:
        case X2_TONE_A: {
            if(s->stage==X2_TONE_A) {
                /* V.90 9.2.2.2.2: if Tone B hasn't reversed within
                   2000 ms, qualify B again and repeat 9.2.2.1.3. Keep
                   sending A at its current polarity until we hear B;
                   resetting the sign here would create a false reversal.
                   The existing stage deadline still bounds this retrain. */
                if(s->client && s->retrains && s->answering && s->a_reversals==1
                   && !s->b_reversed && s->tx_samples-s->first_a_tx_sample>=16000) {
                    phase2_b_rearm(s);
                    s->a_reversals=0;
                    ++s->a_reversal_retries;
                }
                if(s->answering && !s->a_reversals && n>=400 && s->peer_info_valid && s->b_present) {
                    s->sign^=1;s->a_reversals=1;
                    s->first_a_tx_sample=s->tx_samples;
                    s->b_crossing_valid=0;
                }
                if(((s->answering && s->a_reversals==1) || (!s->answering && !s->a_reversals)) && s->b_reversed && s->tx_samples>=s->second_a_tx_sample) {
                    s->sign^=1;s->a_reversals=s->answering?2:1;
                }
            }
            if(s->stage==X2_INFO0 && s->info_clock<600 && s->info_bits[s->info_position])s->sign^=1;
            code=linear_code(s,(int)((s->sign?-3000:3000)*cos(2*PI*(s->answering?2400:1200)*(double)(s->tx_samples%20)/8000)));coded=1;
            if(s->stage==X2_INFO0) {
                s->info_clock+=600;
                if(s->info_clock>=8000) {
                    s->info_clock-=8000;
                    if(++s->info_position==49) {
                        s->info_position=0;
                        stage(s,X2_TONE_A);
                    }
                }
            } else if(s->stage==X2_TONE_A) {
                if(s->server_rt && s->a_reversals==1 && s->tx_samples>=s->second_a_tx_sample+80) {
                    /* 9.2.1.1.3: Tone B ends 10 ms after its reversal; silent
                       until the probe is due. */
                    code=linear_code(s,0);coded=1;
                    if(s->a_second_seen && s->tx_samples>=s->probe_tx_sample){s->server_rt=0;stage(s,X2_PROBE);}
                } else if(!s->server_rt && s->a_reversals==(s->answering?2u:1u) && s->tx_samples>=s->second_a_tx_sample+79)
                    stage(s,s->symmetric?X2_SYMMETRIC:s->client?X2_CLIENT_PROBE:X2_PROBE);
            }
            break;
        }
        /* Courier/I-modem asymmetric wire trace: tone A ends before the
         * caller's marker (5.01 s vs 5.27 s). Holding A in MARKER_WAIT
         * prevents the real caller from leaving Phase 2. */
        case X2_PROBE:
            code=linear_code(s,s->probe[n%160]);coded=1;
            if(n==1279)stage(s,X2_MARKER_WAIT);
            break;
        case X2_SYMMETRIC:
            x2_sym_link_tx(&s->sym,&code,1);break;
        case X2_CLIENT_PROBE:
            /* Silent while the server probes; the marker 60 ms after the
             * probe ends, or after 1 s if no probe is heard. */
            if((s->probe_ended && s->probe_quiet>=480) || n>=8000)stage(s,X2_CLIENT_MARKER);
            break;
        case X2_CLIENT_MARKER:
            /* Clause 5.1: the marker is framed like INFO0 and sent the same
             * way, 600 bit/s DPSK on our 1200 Hz carrier (V.34 10.1.2.2). */
            if(s->info_clock<600 && s->marker_bits[s->info_position])s->sign^=1;
            code=linear_code(s,(int)((s->sign?-3000:3000)*cos(2*PI*(s->marker_carrier?s->marker_carrier:1200)*(double)(s->tx_samples%20)/8000)));coded=1;
            s->info_clock+=600;
            if(s->info_clock>=8000) {
                s->info_clock-=8000;
                if(++s->info_position==41)stage(s,X2_CLIENT);
            }
            break;
        case X2_CLIENT:break;
        case X2_MARKER_WAIT:
        case X2_UPSTREAM_WAIT:break;
        case X2_ZERO:if(n==19)stage(s,X2_PATTERN_A);break;
        case X2_PATTERN_A: {
            unsigned cycle=n/11,bit=n%11,levels=cycle&1?~0x712u:0x712u;
            code=((levels>>bit)&1)?0xbd:0xab;
            if((0x5b8>>bit)&1)code^=0x80;
            if(n>=352)code^=0x80;
            if(n==362)stage(s,X2_TRAIN_B);
            break;
        }
        case X2_TRAIN_B:
            code=(uint8_t)(0xb1^(x2_scramble_bit(&s->training_scrambler,1)<<7));
            if(n==20003)stage(s,X2_J);
            break;
        case X2_J:
        case X2_J_ACK: {
            unsigned word=s->stage==X2_J?0x9b0:0x99f;
            code=(uint8_t)(0xb1^(x2_scramble_bit(&s->training_scrambler,(word>>(n%12))&1)<<7));
            if(s->stage==X2_J && s->s_bar_seen && n%12==11)stage(s,X2_J_ACK);
            else if(s->stage==X2_J_ACK && n==11)stage(s,X2_TRAIN_C);
            break;
        }
        case X2_TRAIN_C:
            code=(uint8_t)(0xc1^(x2_scramble_bit(&s->training_scrambler,1)<<7));
            if(n==5999)stage(s,X2_TRAIN_D);
            break;
        case X2_TRAIN_D: {
            static const uint8_t table[]={0x9e,0x28,0xa1,0x21,0xa8,0x1e};
            code=table[(n+n/6)%6];
            if(n==1151)stage(s,X2_TRAIN_E);
            break;
        }
        case X2_TRAIN_E:
            x2_pcm_tx_g711(&s->training_mapper,&code,1);
            if(n==10001)stage(s,X2_RECORD_WAIT);
            break;
        case X2_RECORD_WAIT:
            /* Startup, as Ie030002 sends it (native capture, 15 November
             * 2026): E's mapper and scrambler run on, and on a six-sample
             * frame boundary the source changes from ones to the record.
             * No alignment group and no reset: those belong to the in-data
             * rate change (C936/C9F8). A hardware Courier never
             * acknowledged the record behind a startup alignment group.
             * ME_X2_STARTUP_ALIGN=1 restores it, a TEST of the old form. */
            if(s->mp_valid && s->startup_align) {
                stage(s,X2_RECORD_ALIGN);
                code=align_code(s,0);s->stage_samples=1;
            } else {
                if(s->mp_valid && s->training_mapper.output_position==6) {
                    s->record_continues=1;
                    stage(s,X2_RECORD_TX);
                }
                x2_pcm_tx_g711(&s->training_mapper,&code,1);
            }
            break;
        case X2_RECORD_ALIGN:
            /* C936/C939/C9F8: eight +++--- groups, then one inverted
             * group, on each position's lowest-level code (align_code). */
            code=(uint8_t)(align_code(s,n%6)^((n%6>=3 ? 1u:0u)<<7));
            if(n>=48)code^=0x80;
            if(n==53)stage(s,X2_RECORD_TX);
            break;
        case X2_RECORD_TX:
            x2_pcm_tx_g711(&s->training_mapper,&code,1);
            /* Ie030002 A891/A8F1: received E releases the final training
             * and data-bank handoff. Finish the protected record first. */
            if(s->mp_rx.e_detected && s->record_position==0
               && s->training_mapper.output_position==6) {
                s->training_mapper.get_bit=ones;s->training_mapper.user_data=NULL;
                stage(s,X2_FINAL_TRAINING);
            }
            break;
        case X2_FINAL_TRAINING:
            x2_pcm_tx_g711(&s->training_mapper,&code,1);
            if(n==5)stage(s,X2_DATA_STARTUP);
            break;
        case X2_DATA_STARTUP:
        case X2_PAYLOAD:
            if(s->stage==X2_PAYLOAD && s->reneg && s->training_mapper.output_position==6) {
                /* On the six-sample frame boundary: no source bit is lost. */
                stage(s,X2_RECORD_ALIGN);
                code=align_code(s,0);s->stage_samples=1;
                break;
            }
            if(x2_pcm_tx_g711(&s->training_mapper,&code,1)!=1)return k;
            if(s->stage==X2_DATA_STARTUP && n==4079) {
                stage(s,X2_PAYLOAD);
                s->reneg=0;s->s_stable=0;s->s_missing=0;s->s_samples=0;
            }
            break;
        case X2_FAILED:break;
        }
        /* Asymmetric x2 on A-law: Ie030002's host command 6b (DSP 82d7)
         * sets ffd9 bit 0, and d1c4/cc7a then XOR every output octet with
         * 0x2a -- µ-law stores ~field and A-law field^0x55, so A = µ^0x2a:
         * the same level in A-law. It covers the training script and the
         * record as well as data (an A-law I-modem's B is b1/31 ^ 2a). The
         * banks are unchanged. docs/x2_implementation.md, 30 Oct. */
        if(s->alaw && !s->symmetric && !coded)code^=X2_ALAW_XOR;
        octets[k]=code;
        /* A transition resets the next stage's counter to zero. */
        if(s->stage==old_stage)++s->stage_samples;
    }
    return count;
}
const char *x2_session_stage_name(x2_session_stage_t s)
{
    static const char *names[]={"INFO0","TONE_A","PROBE","MARKER_WAIT","UPSTREAM_WAIT","ZERO","PATTERN_A","TRAIN_B","J","J_ACK","TRAIN_C","TRAIN_D","TRAIN_E","RECORD_WAIT","RECORD_ALIGN","RECORD_TX","FINAL_TRAINING","DATA_STARTUP","PAYLOAD","SYMMETRIC","CLIENT_PROBE","CLIENT_MARKER","CLIENT","FAILED"};
    return (unsigned)s<sizeof(names)/sizeof(names[0])?names[s]:"INVALID";
}
const char *x2_session_failure_name(x2_session_failure_t f)
{
    static const char *names[]={"unspecified","stage timeout","peer retrain (Tone A or B)","rate change timeout (no E)","client startup"};
    return (unsigned)f<sizeof(names)/sizeof(names[0])?names[f]:"INVALID";
}
