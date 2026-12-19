/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_ecc.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do{if(!(expr)){fprintf(stderr,"%d: %s\n",__LINE__,#expr);return 1;}}while(0)

/* Independent polynomial long division on a literal bit string, without
 * the generator's shift register, bit masks or reciprocal search. */
static int residue(const uint8_t *word,unsigned n)
{
    static const unsigned exponents[]={32,28,26,19,17,10,6,2,0};
    uint8_t bits[(1024+6)*8];
    const unsigned count=(2+n+4)*8;
    for(unsigned i=0;i<count;i++){
        uint8_t b=i<8?0xa1:i<16?0xf8:word[i/8-2];
        bits[i]=((b>>(7-i%8))&1)^(i<32);
    }
    for(unsigned i=0;i<count-32;i++){
        if(!bits[i])continue;
        for(unsigned j=0;j<sizeof exponents/sizeof *exponents;j++)
            bits[i+32-exponents[j]]^=1;
    }
    for(unsigned i=count-32;i<count;i++)if(bits[i])return 1;
    return 0;
}

/* Insert a contiguous burst envelope from the MSB side of the word. */
static void damage(uint8_t *word,unsigned first,unsigned mask)
{
    while(mask){
        word[first/8]^=(uint8_t)((mask&1)<<(7-first%8));
        mask>>=1;first++;
    }
}

static int test(unsigned n)
{
    uint8_t word[1028],clean[1028],raw[1028];
    uint8_t *check=word+n;
    uint32_t syndrome;
    for(unsigned i=0;i<n;i++)word[i]=(uint8_t)i;
    CHECK(ps_ecc_generate(word,n,check));
    CHECK(!residue(word,n));
    CHECK(ps_ecc_syndrome(word,n,check,&syndrome)&&!syndrome);
    CHECK(ps_ecc_correct(word,n,check,0)==0);
    CHECK(ps_ecc_correct(word,n,check,11)==0);
    if(n==512){
        /* Computed vectors, not hardware captures. */
        const uint8_t ramp[4]={0x2a,0x1b,0xb0,0xe5};
        CHECK(!memcmp(check,ramp,4));
        memset(word,0,n);
        CHECK(ps_ecc_generate(word,n,check));
        const uint8_t zero[4]={0x15,0xcf,0xe3,0xa9};
        CHECK(!memcmp(check,zero,4));
        memset(word,0xff,n);
        CHECK(ps_ecc_generate(word,n,check));
        const uint8_t ones[4]={0x1d,0xff,0x3a,0x34};
        CHECK(!memcmp(check,ones,4));
    }
    memcpy(clean,word,n+4);
    for(unsigned width=1;width<=11;width++){
        unsigned last=(n+4)*8-width;
        unsigned positions[]={0,7,23,n*8-width,n*8-1,n*8,n*8+7,last};
        for(unsigned j=0;j<sizeof positions/sizeof *positions;j++){
            damage(word,positions[j],1u|(1u<<(width-1)));
            memcpy(raw,word,n+4);
            CHECK(ps_ecc_syndrome(word,n,check,&syndrome)&&syndrome);
            CHECK(ps_ecc_correct(word,n,check,width-1)==-1);
            CHECK(!memcmp(raw,word,n+4));
            CHECK(ps_ecc_correct(word,n,check,width)==(int)width);
            CHECK(!memcmp(clean,word,n+4));
        }
    }

    /* A WRITE LONG-style mismatched check field remains intact through
     * a verify-only operation. Correct only the caller's working copy. */
    check[0]^=0x98;
    CHECK(ps_ecc_syndrome(word,n,check,&syndrome)&&syndrome==UINT32_C(0x98000000));
    memcpy(raw,word,n+4);
    CHECK(ps_ecc_correct(word,n,check,0)==-1&&!memcmp(word,raw,n+4));
    CHECK(ps_ecc_correct(word,n,check,PS_ECC_SHD_BITS)==5&&!memcmp(word,clean,n+4));
    damage(word,1,1);damage(word,n*8-3,1);
    memcpy(raw,word,n+4);
    CHECK(ps_ecc_correct(word,n,check,11)==-1&&!memcmp(raw,word,n+4));
    CHECK(!ps_ecc_generate(NULL,n,check)&&!ps_ecc_generate(word,n,NULL));
    CHECK(!ps_ecc_syndrome(word,n,check,NULL));
    CHECK(ps_ecc_correct(word,n-1,check,5)==-1&&ps_ecc_correct(word,n,check,12)==-1);
    CHECK(!memcmp(raw,word,n+4));
    if(n==512){
        /* Every burst pattern through 11 bits, then every possible
         * bit position including the payload/check boundary. */
        memcpy(word,clean,n+4);
        for(unsigned mask=1;mask<2048;mask+=2)
            for(unsigned offset=0;offset<8;offset++){
                damage(word,2039+offset,mask);
                CHECK(ps_ecc_correct(word,n,check,11)>0&&!memcmp(clean,word,n+4));
            }
        for(unsigned bit=0;bit<(n+4)*8;bit++){
            damage(word,bit,1);
            CHECK(ps_ecc_correct(word,n,check,5)==1&&!memcmp(clean,word,n+4));
        }
    }
    return 0;
}

int main(void)
{
    for(unsigned n=128;n<=1024;n*=2)CHECK(!test(n));
    puts("WD MFM ECC generation, raw LONG checks and single-burst correction passed.");
    return 0;
}
