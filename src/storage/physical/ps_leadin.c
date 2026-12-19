/* SPDX-License-Identifier: GPL-2.0-or-later
 * CD lead-in, IEC 60908:1999 17.5.1. The synthesized Q channel and its
 * decoder intentionally share only the CRC and MSF representation.
 * A nominal reader can examine subcode without encoding dummy audio.
 */
#include "ps_leadin.h"
#include "ps_optical_channel.h"
#include <string.h>

enum { MSF_LIMIT=100*60*75, OFFSET=150, MAX_BLOCKS=3*(PS_86O_MAX_TRACKS+3) };

static unsigned crc16(const uint8_t *q)
{
    unsigned v=0;
    for(unsigned i=0;i<10;i++) {
        v^=(unsigned)q[i]<<8;
        for(unsigned j=0;j<8;j++) v=((v<<1)^((v&0x8000)?0x1021:0))&65535;
    }
    return v^65535;
}

static uint8_t bcd(unsigned n)
{
    return (uint8_t)((n/10)*16+n%10);
}

static void msf(uint8_t *p,uint32_t frames)
{
    p[0]=bcd(frames/4500);
    p[1]=bcd(frames/75%60);
    p[2]=bcd(frames%75);
}

int ps_86o_leadin_q(ps_86o *im,uint32_t block,uint8_t q[12])
{
    const unsigned count=ps_86o_tracks(im);
    const uint32_t end=ps_86o_sectors(im);
    ps_86o_track last,track;
    if(!q || ps_86o_kind(im)!=PS_CD || !count || count>PS_86O_MAX_TRACKS ||
       block>=MSF_LIMIT || end>=MSF_LIMIT-OFFSET ||
       !ps_86o_track_get(im,count-1,&last) || last.session!=1) return 0;
    const unsigned item=block/3%(count+3);
    const unsigned index=item==0 ? 0 : item<3 ? count-1 : item-3;
    if(!ps_86o_track_get(im,index,&track)) return 0;
    memset(q,0,12);
    q[0]=(uint8_t)((track.control<<4)|1);
    q[2]=item<3 ? (uint8_t)(0xa0+item) : bcd(track.number);
    msf(q+3,block);
    if(item<2) q[7]=bcd(track.number);
    else msf(q+7,OFFSET+(item==2 ? end : track.first_lba));
    const unsigned crc=crc16(q);
    q[10]=(uint8_t)(crc>>8);
    q[11]=(uint8_t)crc;
    return 1;
}

int ps_86o_leadin_channel(ps_86o *im,uint32_t block,uint8_t *packed,unsigned capacity)
{
    uint8_t q[12],raw[2448]={0};
    if(!packed || capacity<PS_CD_CHANNEL_BYTES || !ps_86o_leadin_q(im,block,q)) return 0;
    /* The 98 EFM frames carry S0, S1 and 96 interleaved P-W symbols.
     * S0/S1 are inserted by the channel encoder. Q is bit 6. */
    for(unsigned i=0;i<96;i++)
        raw[2352+i]=(q[i>>3]&(128u>>(i&7))) ? 0x40 : 0;
    return ps_channel_encode(PS_CD,raw,sizeof raw,packed,capacity);
}

static int unbcd(uint8_t v)
{
    return (v&15)>9 || v>0x99 ? -1 : (v>>4)*10+(v&15);
}

static int frames(const uint8_t *p)
{
    int m=unbcd(p[0]),s=unbcd(p[1]),f=unbcd(p[2]);
    return m<0 || s<0 || s>=60 || f<0 || f>=75 ? -1 : (m*60+s)*75+f;
}

static const uint8_t *vote(const uint8_t *q,unsigned first)
{
    /* The three repetitions have different running times and CRCs.
     * Vote only on the point, its control nibble and its payload. */
    const uint8_t *good[3];
    unsigned n=0;
    for(unsigned i=0;i<3;i++,q+=12) {
        if((q[0]&15)!=1 || q[1] || q[6] || frames(q+3)!=(int)(first+i) ||
           crc16(q)!=((unsigned)q[10]<<8|q[11])) continue;
        for(unsigned j=0;j<n;j++)
            if(q[0]==good[j][0] && q[2]==good[j][2] && !memcmp(q+7,good[j]+7,3))
                return q;
        good[n++]=q;
    }
    return NULL;
}

unsigned ps_86o_toc_decode(const uint8_t *q,unsigned blocks,ps_86o_track *out,unsigned capacity)
{
    if(!q || !out || blocks<12 || blocks>MAX_BLOCKS || blocks%3) return 0;
    const unsigned count=blocks/3-3;
    if(count>capacity) return 0;
    /* A damaged timestamp on the first repetition must not veto an
     * otherwise valid cycle. Confirm the inferred origin by majority. */
    const int a=frames(q+3), b=frames(q+15)-1, c=frames(q+27)-2;
    const int base=a==b || a==c ? a : b==c ? b : -1;
    if(base<0 || base>MSF_LIMIT-(int)blocks) return 0;
    ps_86o_track tmp[PS_86O_MAX_TRACKS];
    uint32_t end=0;
    for(unsigned item=0;item<count+3;item++) {
        const uint8_t *p=vote(q+36*item,(unsigned)base+3*item);
        if(!p) return 0;
        if(item<3) {
            if(p[2]!=0xa0+item) return 0;
            if(item<2) {
                if(unbcd(p[7])!=(item ? (int)count : 1) || p[8] || p[9]) return 0;
                continue;
            }
        }
        const int address=frames(p+7)-OFFSET;
        if(address<0) return 0;
        if(item==2) {
            end=(uint32_t)address;
            continue;
        }
        const unsigned i=item-3;
        if(unbcd(p[2])!=(int)i+1 || (uint32_t)address>=end ||
           (!i && address) || (i && (uint32_t)address<=tmp[i-1].first_lba)) return 0;
        tmp[i]=(ps_86o_track){i+1,1,p[0]>>4,(uint32_t)address,end-(uint32_t)address,2352,0};
        if(i) tmp[i-1].sectors=tmp[i].first_lba-tmp[i-1].first_lba;
    }
    memcpy(out,tmp,count*sizeof *tmp);
    return count;
}

unsigned ps_86o_toc_read(ps_86o *im,ps_86o_track *out,unsigned capacity)
{
    const unsigned count=ps_86o_tracks(im);
    if(!out || !count || count>PS_86O_MAX_TRACKS || count>capacity || ps_86o_kind(im)!=PS_CD)
        return 0;
    const unsigned blocks=3*(count+3);
    uint8_t q[12*MAX_BLOCKS];
    ps_86o_track tmp[PS_86O_MAX_TRACKS];
    for(unsigned i=0;i<blocks;i++)
        if(!ps_86o_leadin_q(im,i,q+12*i)) return 0;
    if(ps_86o_toc_decode(q,blocks,tmp,count)!=count) return 0;
    for(unsigned i=0;i<count;i++) {
        ps_86o_track t;
        if(!ps_86o_track_get(im,i,&t) || tmp[i].first_lba!=t.first_lba ||
           tmp[i].sectors!=t.sectors || tmp[i].number!=t.number || tmp[i].control!=t.control)
            return 0;
        tmp[i].sector_size=t.sector_size;
        tmp[i].pregap=t.pregap;
    }
    memcpy(out,tmp,count*sizeof *tmp);
    return count;
}

int ps_86o_dvd_pfi(ps_86o *im,uint8_t pfi[2048])
{
    /* ECMA-267 26.5.1. The first 2048-byte control sector is repeated
     * in each of 192 ECC blocks. No layer break is recorded in 86O v1. */
    const uint32_t sectors=ps_86o_sectors(im);
    if(!pfi || ps_86o_kind(im)!=PS_DVD || !sectors || sectors>2295104) return 0;
    const uint32_t last=0x030000+sectors-1;
    memset(pfi,0,2048);
    pfi[0]=1; /* DVD-ROM version 1 */
    pfi[1]=2; /* 120 mm, 10.08 Mbit/s */
    pfi[2]=1; /* Single read-only layer */
    pfi[5]=3;
    pfi[9]=(uint8_t)(last>>16);
    pfi[10]=(uint8_t)(last>>8);
    pfi[11]=(uint8_t)last;
    return 1;
}
