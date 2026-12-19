/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_optical_media.h"
#include "ps_optical_channel.h"
#include "ps_master.h"
#include <string.h>

/* A v1 explicit map and its defects describe an isolated sector. Keep
 * that interpretation for affected windows, even on a detailed read. */
static int changed(ps_86o *im,uint32_t lba)
{
    return ps_86o_kind(im)==PS_CD ? ps_master_changed(im,lba,3) :
                                   /* Last EFMPlus word uses the next SY0. */
                                   ps_master_changed(im,lba&~15u,17);
}

unsigned
ps_86o_transitions(ps_86o *im,uint32_t lba,int sensed,uint8_t *packed,unsigned capacity)
{
    const int cd=ps_86o_kind(im)==PS_CD;
    const unsigned cells=cd ? PS_86O_CD_BITS : PS_86O_DVD_BITS;
    if(!packed || capacity<cells/8 || lba>=ps_86o_sectors(im)) return 0;
    int n=ps_86o_override(im,lba,packed,capacity);
    if(!n) {
        const int isolated=ps_master_legacy(im) && ps_master_changed(im,lba,1);
        if(isolated) {
            uint8_t sector[PS_86O_MAX_BYTES];
            int bytes=ps_86o_read(im,lba,sector,sizeof sector);
            if(!bytes) return 0;
            n=ps_86o_nominal(im,lba,sector,(unsigned)bytes,packed,capacity);
        } else n=cd ? ps_cd_master(im,lba,packed) : ps_dvd_master(im,lba,packed);
    }
    if(n!=(int)cells) return 0;
    if(sensed) {
        ps_86o_defect defects[PS_86O_MAX_DEFECTS];
        const int count=ps_86o_defects(im,lba,defects,PS_86O_MAX_DEFECTS);
        if(count<0 || (unsigned)count>PS_86O_MAX_DEFECTS) return 0;
        for(int i=0;i<count;i++) {
            const ps_86o_defect *p=&defects[i];
            if(!ps_channel_alter(packed,cells,p->first_cell,p->cell_count,
                                 p->edge_shift_q8,p->reflectivity_q15)) return 0;
        }
    }
    return cells;
}

int ps_master_sensed(ps_86o *im,uint32_t lba,uint8_t *packed)
{
    return (int)ps_86o_transitions(im,lba,1,packed,
        ps_86o_kind(im)==PS_CD ? PS_CD_CHANNEL_BYTES : PS_DVD_CHANNEL_BYTES);
}

unsigned
ps_86o_readback(ps_86o *im,uint32_t lba,int full,void *out,unsigned capacity)
{
    uint8_t nominal[PS_86O_MAX_BYTES],decoded[PS_86O_MAX_BYTES];
    if(!im || !out) return 0;
    const int bytes=ps_86o_read(im,lba,nominal,sizeof nominal);
    if(bytes<=0 || (unsigned)bytes>capacity) return 0;
    const int touched=changed(im,lba);
    if(touched<0) return 0;
    if(!full && !touched) {
        memcpy(out,nominal,bytes);
    } else if(touched && ps_master_legacy(im)) {
        uint8_t bits[PS_CD_CHANNEL_BYTES];
        int n=ps_master_changed(im,lba,1)==0 ?
            ps_86o_nominal(im,lba,nominal,bytes,bits,sizeof bits) : ps_master_sensed(im,lba,bits);
        if(n<=0 || !ps_channel_decode(ps_86o_kind(im),bits,n,decoded,bytes)) return 0;
        memcpy(out,decoded,bytes);
    } else {
        unsigned got=ps_86o_kind(im)==PS_CD ? ps_cd_recover(im,lba,decoded,bytes) :
                                              ps_dvd_recover(im,lba,decoded,bytes);
        if(got!=(unsigned)bytes) return 0;
        memcpy(out,decoded,bytes);
    }
    return (unsigned)bytes;
}
