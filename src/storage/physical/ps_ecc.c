/* SPDX-License-Identifier: GPL-2.0-or-later
 * Western Digital WD42C22C databook, sections 2.6/2.7. The 32-bit
 * polynomial is shared with WD1002, WD1003 and WD1006. All ones preset,
 * effectively includes A1, F8 and payload. The missing A1 clock bit does
 * not participate. No gaps, header bytes or postamble are included.
 * https://www.bitsavers.org/components/westernDigital/_dataBooks/1992_SystemLogic_Imaging_Storage/26_WD42C22C.pdf#page=24
 * MSB-first bytes and zero final residue follow the WD_1006 MFM decoder:
 * https://github.com/dgesswein/mfm/blob/master/mfm/wd_mfm_decoder.c#L201
 * https://github.com/dgesswein/mfm/blob/master/mfm/crc_ecc.c#L84
 * A specific WD1003 BIOS or host LONG byte-transfer order has not been
 * independently verified. These functions operate in recording order.
 *
 * The 11-bit maximum is from WD42C22C. WD1002-SHD uses a 5-bit policy
 * after two successive matching syndromes (OEM manual section 6.6.2):
 * https://bitsavers.trailing-edge.com/pdf/westernDigital/WD100x/79-000004_WD1002-SHD_OEM_Manual_Aug1984.pdf#page=41
 */
#include "ps_ecc.h"
#include <stddef.h>

/* x^32 + x^28 + x^26 + x^19 + x^17 + x^10 + x^6 + x^2 + 1 */
#define POLY UINT32_C(0x140a0445)

/* Linear byte transforms over GF(2). Expand the eight basis images into
 * immutable tables. Column i is the residue after shifting bit 24+i left
 * eight times modulo POLY, or shifting bit i right eight times modulo POLY.
 * The reverse transform uses x^-1 = (POLY >> 1) | 0x80000000. */
#define X2(x,a,b) x, x^a, x^b, x^a^b
#define X4(x,a,b,c,d) X2(x,a,b), X2(x^c,a,b), X2(x^d,a,b), X2(x^c^d,a,b)
#define X6(x,a,b,c,d,e,f) X4(x,a,b,c,d), X4(x^e,a,b,c,d), X4(x^f,a,b,c,d), X4(x^e^f,a,b,c,d)
#define X8(a,b,c,d,e,f,g,h) X6(0,a,b,c,d,e,f), X6(g,a,b,c,d,e,f), \
                            X6(h,a,b,c,d,e,f), X6(g^h,a,b,c,d,e,f)
static const uint32_t forward[256]={
    X8(POLY,0x2814088au,0x50281114u,0xa0502228u,0x54aa4015u,0xa954802au,0x46a30411u,0x8d460822u)
};
static const uint32_t reverse[256]={
    X8(0x14048251u,0x280904a2u,0x50120944u,0xa0241288u,0x54422155u,0xa88442aau,0x45028111u,0x8a050222u)
};
#undef X8
#undef X6
#undef X4
#undef X2

static int valid(unsigned bytes)
{
    return bytes==128||bytes==256||bytes==512||bytes==1024;
}

static uint32_t append(uint32_t r,uint8_t b)
{
    return (r<<8)^forward[(r>>24)^b];
}

static uint32_t remainder32(const uint8_t *data,unsigned bytes)
{
    uint32_t r=append(append(UINT32_MAX,0xa1),0xf8);
    for(unsigned i=0;i<bytes;i++)r=append(r,data[i]);
    return r;
}

int ps_ecc_generate(const uint8_t *data,unsigned bytes,uint8_t check[4])
{
    if(!data||!check||!valid(bytes))return 0;
    uint32_t r=remainder32(data,bytes);
    for(unsigned i=0;i<4;i++)check[i]=(uint8_t)(r>>(24-8*i));
    return 1;
}

int ps_ecc_syndrome(const uint8_t *data,unsigned bytes,const uint8_t check[4],
                    uint32_t *syndrome)
{
    if(!data||!check||!syndrome||!valid(bytes))return 0;
    uint32_t r=remainder32(data,bytes);
    for(unsigned i=0;i<4;i++)r^=(uint32_t)check[i]<<(24-8*i);
    *syndrome=r;
    return 1;
}

int ps_ecc_correct(uint8_t *data,unsigned bytes,uint8_t check[4],unsigned span)
{
    uint32_t s;
    if(span>PS_ECC_MAX_BITS||!ps_ecc_syndrome(data,bytes,check,&s))return -1;
    if(!s)return 0;
    if(!span)return -1;

    /* S = E(x) mod P. Position zero is the LSB of the last check byte.
     * Strip eight powers of x per step. A burst starting k bits into the
     * current byte has residue vector << k. Its degree is at most 17, so
     * no polynomial reduction occurs. Its first set bit determines k.
     * Search the entire word to reject ambiguous candidates before edits. */
    const unsigned bits=8*(bytes+4);
    uint32_t vector=0;
    unsigned right=0,length=0;
    for(unsigned pos=0;pos<bits;pos+=8){
        if((s&255u)&&s<(1u<<(span+7))){
            uint32_t candidate=s;
            unsigned start=pos;
            while(!(candidate&1)){candidate>>=1;start++;}
            unsigned width=1;
            for(uint32_t x=candidate>>1;x;x>>=1)++width;
            if(width<=span&&width<=bits-start){
                if(vector)return -1;
                vector=candidate;right=start;length=width;
            }
        }
        s=(s>>8)^reverse[s&255u];
    }
    if(!vector)return -1;
    for(unsigned bit=right;vector;bit++,vector>>=1){
        unsigned index=bytes+3-bit/8;
        uint8_t *p=index<bytes?data+index:check+(index-bytes);
        *p^=(uint8_t)((vector&1)<<(bit%8));
    }
    return (int)length;
}
