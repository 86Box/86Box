/* SPDX-License-Identifier: GPL-2.0-or-later
 * Host controller for ST-412-style pulse tracks. CHS addressing, ID search,
 * interleave, sector framing and precompensation belong above the medium.
 */
#include "physical_st412.h"
#include "ps_86h.h"
#include "ps_media_internal.h"
#include "ps_separator.h"
#include "ps_footprint.h"
#include "ps_ecc.h"
#include "ps_pickup.h"
#include "ps_arc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { TRACK_CACHE=4 };
struct ps_port {
    ps_platter *disk;
    ps_medium *source;
    ps_import_fn importer;
    ps_mirror_fn writer;
    void *mirror_user;
    uint8_t token[4+64*512];
    void *user;
    unsigned cylinders,separator;
    int precomp;
    uint8_t *long_check;
    int long_write;
    double unit;
    uint32_t cached_track;
    uint8_t slot[64];
    /* Physical slot -> decoded CHS, independent of the legacy logical hint.
     * 0 means unprobed, 1 unreadable, 2 good, 3 marked bad. */
    uint8_t status[64];
    uint32_t address[64],map_track,scheduled_lba;
    uint64_t revision;
    unsigned map_pass,map_separator,scheduled_slot,attempt;
    double map_age;
    int scheduled,single,bad_id;
    /* A cold adjacent band can import into source->scratch mid-capture. */
    ps_flux_transition capture[PS_CODEC_MAX_CELLS];
    uint8_t image[TRACK_CACHE+1][64*512];
    ps_domain *buf;
};
static uint64_t slot_start(const ps_port *b,unsigned i){
    return PS_TURN*i/b->source->spt;
}
static uint32_t ticks(double years){
    return years>0?(uint32_t)fmin(UINT32_MAX,years*65536.):0;
}
void ps_ring_stage(ps_platter *p,const void *token,unsigned n);
void ps_ring_internal(ps_platter *p,const void *token,unsigned n);
int ps_ring_embedded(ps_platter *p);
int ps_ring_replay(ps_platter *p,int (*apply)(void *,const uint8_t *,unsigned),void *user);
static int mirror(void *user,const uint8_t *token,unsigned len){
    ps_port *b=user;
    if(len<516||len>sizeof b->token||(len-4)%512)return 0;
    unsigned count=(len-4)/512;
    uint32_t first=token[0]|(token[1]<<8)|(token[2]<<16)|((uint32_t)token[3]<<24);
    if((uint64_t)first+count>(uint64_t)b->cylinders*b->source->heads*b->source->spt)return 0;
    return b->writer(b->mirror_user,first,count,token+4);
}
int ps_port_mirror(ps_port *b,ps_mirror_fn writer,void *user){
    if(!b||!writer)return 0;
    b->writer=writer;b->mirror_user=user;
    return ps_ring_replay(b->disk,mirror,b);
}
static int commit(ps_port *b,unsigned track,ps_gate *g,unsigned n,uint32_t first,
                  unsigned count,const uint8_t *bytes){
    if(b->writer||ps_ring_embedded(b->disk)){
        for(unsigned i=0;i<4;i++)b->token[i]=(uint8_t)(first>>(8*i));
        if(bytes)memcpy(b->token+4,bytes,512*count);
        else memset(b->token+4,0x6c,512*count);
        if(b->writer)ps_ring_stage(b->disk,b->token,4+count*512);
        else ps_ring_internal(b->disk,b->token,4+count*512);
    }
    unsigned heads=b->source->heads;
    int ok=ps_platter_write(b->disk,track/heads,track%heads,g,b->buf,n);
    ps_ring_stage(b->disk,NULL,0);
    return ok&&(!b->writer||ps_ring_replay(b->disk,mirror,b));
}
static unsigned convert(ps_port *b,const ps_flux_transition *f,unsigned n,
        ps_domain *d,unsigned room,uint64_t start,unsigned skip,unsigned end,uint32_t born){
    if(n+1>room)return 0;
    int rem=-32767;
    unsigned j=0;
    d[j++]=(ps_domain){start,-32767,1,born};
    for(unsigned k=0;k<n;k++){
        if(f[k].position_q16>=end*65536u)break;
        rem+=2*f[k].magnetization_q15;
        if(rem>32767)rem=32767;
        if(rem< -32767)rem=-32767;
        if(f[k].position_q16<skip*65536u){d[0].level=(int16_t)rem;continue;}
        uint64_t angle=start+(uint64_t)((f[k].position_q16/65536.-skip)*b->unit+.5);
        double width=f[k].width_q12*b->unit/(4096.*65536.)+.5;
        unsigned w=width<65535?(unsigned)width:65535;
        if(angle==d[j-1].at)j--;
        d[j++]=(ps_domain){angle,(int16_t)rem,w?w:1,born};
    }
    return j;
}
int ps_ring_import(ps_platter *p,unsigned band,unsigned spt,uint8_t *dst);
static int seed_arc(void *user,unsigned cyl,unsigned head,unsigned index,int fresh,
                    unsigned j,ps_domain *out,unsigned capacity){
    ps_port *b=user;
    ps_medium *m=b->source;
    uint32_t base=(cyl*m->heads+head)*m->spt;
    if(index>TRACK_CACHE)return -1;
    uint8_t *image=b->image[index];
    if(fresh&&!(b->importer?b->importer(b->user,base,m->spt,image):
              ps_ring_import(b->disk,base/m->spt,m->spt,image)))return -1;
    ps_pass pass;
    ps_media_pass(m,&pass,NULL,(double)cyl/(b->cylinders>1?b->cylinders-1:1));
    int hit;
    if(ps_import_window(m,base+j,image+512*j,&pass,&hit)!=PS_SECTOR_OK)return -1;
    const sector_record *r=m->latest;
    return (int)convert(b,r->flux,r->stats.transitions,out,capacity,
                        slot_start(b,j),0,m->size,ticks(r->born));
}
static int seed_track(void *user,unsigned cyl,unsigned head,ps_domain *out,unsigned capacity){
    ps_port *b=user;
    ps_medium *m=b->source;
    /* A partial overlay needs a temporary image while other slots
     * retain their own cold imports. The last buffer is reserved for it. */
    unsigned used=0;
    for(unsigned j=0;j<m->spt;j++){
        int n=seed_arc(user,cyl,head,TRACK_CACHE,j==0,j,out+used,capacity-used);
        if(n<=0)return -1;
        used+=n;
    }
    return (int)used;
}
ps_port *ps_port_open(ps_medium *source,const char *path,unsigned cylinders,int ro,
                      ps_import_fn importer,void *user){
    if(!source||source->drive.kind!=PS_ST506||source->spt>64)return NULL;
    ps_port *b=calloc(1,sizeof *b);
    if(!b)return NULL;
    b->source=source;b->cylinders=cylinders;b->importer=importer;b->user=user;
    b->cached_track=UINT32_MAX;
    b->separator=PS_SEPARATOR_WD1003;b->precomp=source->precomp?300:-1;
    b->unit=PS_TURN*source->drive.nominal_rpm/(60.*(source->format==PS_MFM?10e6:15e6));
    if(b->unit*source->size>slot_start(b,1)){free(b);return NULL;}
    b->buf=malloc(PS_DOMAIN_LIMIT*sizeof(ps_domain));
    int seed=importer||h_path(path);
    /* A mounted store already opened the recording. Never recreate it if
     * it disappeared before the platter's second connection. */
    b->disk=ps_platter_open_shared(path,cylinders,source->heads,TRACK_CACHE,ro,seed?seed_track:NULL,b,
                                  h_path(path)?ps_store_base(source->store):NULL,path&&source->store);
    if(seed)ps_platter_lazy(b->disk,source->spt,seed_arc);
    if(!b->disk||!b->buf){ps_port_close(b);return NULL;}
    return b;
}
ps_platter *ps_port_platter(ps_port *b){return b?b->disk:NULL;}
void ps_port_head(ps_port *b,const ps_state *s,ps_pass *p){
    if(b&&s&&p)ps_footprint_apply(&b->source->drive,s,s->phase,p);
}
void ps_port_close(ps_port *b){
    if(b){ps_platter_close(b->disk);free(b->buf);free(b);}
}
void ps_port_long(ps_port *b,uint8_t *check,int write){
    if(b){b->long_check=check;b->long_write=write;}
}
void ps_port_controller(ps_port *b,int cyl,int xt){
    if(b){b->precomp=cyl;b->separator=xt?PS_SEPARATOR_XT:PS_SEPARATOR_WD1003;}
}
void ps_port_attempt(ps_port *b,unsigned attempt){
    if(!b)return;
    b->attempt=attempt>2?2:attempt;
    b->single=1;
    b->scheduled=b->bad_id=0;
}
int ps_port_bad_id(const ps_port *b){
    return b&&b->scheduled&&b->bad_id;
}
static ps_gate gate(ps_port *b,const ps_pass *p,uint64_t start,uint64_t length){
    return (ps_gate){start,length,length,p->offtrack,0,0,p->write_ma,11,14,p->rpm,
                     ticks(ps_media_elapsed(b->source))};
}
static unsigned encode(ps_port *b,uint32_t lba,const uint8_t *input,int bad,const uint8_t *long_bytes,
       const ps_pass *p,unsigned skip,unsigned end,uint64_t start,ps_domain *out,unsigned capacity){
    ps_medium *m=b->source;
    ps_flux_config c=ps_channel_config(m,lba,p);
    c.precomp_ns=b->precomp>=0&&lba/m->spt/m->heads>=(unsigned)b->precomp?12:0;
    if(!ps_codec_encode_chs(m->format,lba,input,m->cells,m->size,m->heads,m->spt))return 0;
    if(bad&&!ps_codec_flag(m->format,lba,m->cells,m->heads,m->spt))return 0;
    if(m->format==PS_MFM){
        uint8_t generated[4];
        if(!long_bytes&&!ps_ecc_generate(input,512,generated))return 0;
        ps_codec_long_encode(m->cells,input,long_bytes?long_bytes:generated);
    }
    ps_flux_stats stats;
    if(!ps_flux_write(&c,m->cells,m->size,m->scratch,PS_CODEC_MAX_CELLS,&stats))return 0;
    return convert(b,m->scratch,stats.transitions,out,capacity,start,skip,end,ticks(ps_media_elapsed(m)));
}
int ps_port_format(ps_port *b,uint32_t base,unsigned count,const uint8_t *pairs,const ps_pass *p){
    if(!b||!pairs||!p||count!=b->source->spt||base%count)return 0;
    b->single=b->scheduled=b->attempt=0;
    ps_medium *m=b->source;
    unsigned used=0,track=base/count;
    if(track/m->heads>=b->cylinders)return 0;
    uint8_t fill[512];memset(fill,0x6c,512);
    uint8_t map[64];
    for(unsigned j=0;j<count;j++)map[j]=j;
    for(unsigned j=0;j<count;j++){
        unsigned number=pairs[2*j+1];
        if(!number||number>count)return 0;
        map[number-1]=j;
        unsigned n=encode(b,base+number-1,fill,pairs[2*j]&128,NULL,p,0,m->size,
                        slot_start(b,j),b->buf+used,PS_DOMAIN_LIMIT-used);
        if(!n)return 0;
        used+=n;
    }
    ps_gate g=gate(b,p,0,PS_TURN);
    if(!commit(b,track,&g,used,base,count,NULL))return 0;
    memcpy(b->slot,map,count);b->cached_track=track;
    return 1;
}

/* Translate a physical arc to a moving gate-local time origin. A local
 * window has <10240 cells. Angular storage and index wraps never use this
 * reduced precision. The separator receives detected pulses only. */
static int sense(ps_port *b,unsigned track,unsigned slot,ps_flux_config *c,
                 unsigned cells,ps_transfer *out,unsigned attempt){
    ps_medium *m=b->source;
    uint64_t start=slot_start(b,slot);
    ps_flux_stats stats;
    ps_flux_config r=*c;
    r.age_years=fmax(r.age_years,ps_media_elapsed(m));
    unsigned n;
    if(!ps_capture(b->disk,track/m->heads,track%m->heads,start,cells,b->unit,&r,
                   b->buf,b->capture,PS_CODEC_MAX_CELLS,&n))return 0;
    r.pass+=attempt;
    if(!ps_flux_read_retry(&r,b->capture,n,m->cells,cells,&stats,attempt))return 0;
    out->slot=slot;out->attempt=attempt;out->transitions=n;
    out->pulses=stats.detected;out->peak_mv=stats.peak_mv;out->shift_ns=stats.max_shift_ns;
    return 1;
}

/* Predict the first reachable ID from the recorded header fields. Cached
 * observations describe a centered head at nominal speed. The transfer
 * still has to lock to the same header under the live pass conditions. */
double ps_port_wait(ps_port *b,uint32_t lba,double phase,double rpm,double after){
    if(!b)return 0;
    b->scheduled=b->bad_id=0;
    if(!(rpm>=60&&rpm<=20000)||!isfinite(phase)||!(after>=0)||!isfinite(after))return 0;
    const double turn=60e6/rpm;
    double arrival=phase+after/turn;
    arrival-=floor(arrival);
    if(lba==UINT32_MAX)return arrival==0?0:(1-arrival)*turn;
    ps_medium *m=b->source;
    unsigned spt=m->spt,track=lba/spt,cyl=track/m->heads;
    if(cyl>=b->cylinders)return -turn;
    uint64_t revision=ps_platter_revision(b->disk);
    double age=ps_media_elapsed(m);
    if(b->map_track!=track||b->revision!=revision||b->map_age!=age||
       b->map_pass!=b->attempt||b->map_separator!=b->separator){
        memset(b->status,0,sizeof b->status);
        b->map_track=track;b->revision=revision;b->map_age=age;
        b->map_pass=b->attempt;b->map_separator=b->separator;
    }
    ps_pass p;
    ps_media_pass(m,&p,NULL,(double)cyl/(b->cylinders>1?b->cylinders-1:1));
    const unsigned limit=ps_codec_data_offset(m->format)-96;
    const unsigned first=(unsigned)ceil(arrival*spt-1e-12);
    for(unsigned i=0;i<spt;i++){
        unsigned slot=(first+i)%spt;
        if(!b->status[slot]){
            ps_flux_config c=ps_channel_config(m,track*spt+slot,&p);
            c.separator=b->separator;
            ps_transfer tr={0};
            if(!sense(b,track,slot,&c,limit,&tr,b->attempt))return -turn;
            uint32_t found=0;
            int id=ps_codec_header(m->format,m->cells,limit,m->heads,spt,&found);
            /* Legacy translated MFM IDs carry a checksum of high CH bits.
             * Their address must be tested against the physical track. */
            if(m->format==PS_MFM&&(cyl>=1024||track%m->heads>=8)){
                id=0;
                for(unsigned j=0;j<spt&&!id;j++){
                    found=track*spt+j;
                    id=ps_codec_id(m->format,found,m->cells,limit,m->heads,spt);
                }
            }
            b->status[slot]=id<0?3:id?2:1;
            b->address[slot]=found;
        }
        if(b->status[slot]<2||b->address[slot]!=lba)continue;
        b->scheduled_slot=slot;b->scheduled_lba=lba;b->scheduled=1;
        b->bad_id=b->status[slot]==3;
        return fmax(0,(first+i)/(double)spt-arrival)*turn;
    }
    b->scheduled=1;b->scheduled_slot=spt;b->scheduled_lba=lba;
    return -turn;
}

int ps_port_sector(ps_port *b,uint32_t lba,uint8_t *data,int write,
                   const ps_pass *p,ps_transfer *out){
    if(!b||!p||!data||!out)return 0;
    *out=(ps_transfer){.code=0x10};
    uint8_t *long_bytes=b->long_write==write?b->long_check:NULL;
    b->long_check=NULL;
    unsigned pass=b->attempt;
    int single=b->single,scheduled=b->scheduled&&b->scheduled_lba==lba;
    b->single=b->scheduled=b->attempt=0;
    out->attempt=pass;
    ps_medium *m=b->source;
    unsigned track=lba/m->spt,logical=lba%m->spt;
    if(track/m->heads>=b->cylinders)return 0;
    if(track!=b->cached_track){
        b->cached_track=track;
        for(unsigned i=0;i<m->spt;i++)b->slot[i]=i;
    }
    unsigned first=scheduled?b->scheduled_slot:b->slot[logical];
    if(first==m->spt)return 0;
    const unsigned payload=ps_codec_data_offset(m->format);
    for(unsigned i=0;i<(scheduled?1u:m->spt);i++){
        unsigned slot=(first+i)%m->spt;
        ps_flux_config c=ps_channel_config(m,track*m->spt+slot,p);
        c.separator=b->separator;
        unsigned limit=i||write||(scheduled&&b->bad_id)?payload-96:m->size;
        if(!sense(b,track,slot,&c,limit,out,pass))return 0;
        int id=ps_codec_id(m->format,lba,m->cells,limit,m->heads,m->spt);
        if(!id)continue;
        if(id<0){out->code=0x80;return 0;}
        b->slot[logical]=slot;
        out->code=0x40;
        if(write){
            /* Leave the header, ID CRC and tail gap in place. */
            unsigned skip=payload-176,end=m->size-208;
            unsigned n=encode(b,lba,data,0,long_bytes,p,skip,end,0,b->buf,PS_DOMAIN_LIMIT);
            if(!n)return 0;
            ps_gate g=gate(b,p,slot_start(b,slot)+(uint64_t)(b->unit*skip),
                           (uint64_t)(b->unit*(end-skip)));
            if(!commit(b,track,&g,n,lba,1,data))return 0;
            out->code=0;return 1;
        }
        for(unsigned attempt=pass;attempt<=(single?pass:2u);attempt++){
            if((limit<m->size||attempt!=pass)&&!sense(b,track,slot,&c,m->size,out,attempt))return 0;
            if(m->format==PS_MFM){
                uint8_t payload[512],check[4];
                if(ps_codec_long_decode(m->cells,payload,check)!=1)continue;
                if(long_bytes){
                    memcpy(data,payload,512);memcpy(long_bytes,check,4);
                    out->code=0;return 1;
                }
                /* The v1 interchange codec uses two check bytes and two
                 * zero postamble bytes. Accept it only with a valid CRC. */
                if(!check[2]&&!check[3]&&ps_codec_decode_chs(m->format,lba,m->cells,m->size,data,m->heads,m->spt)){
                    out->code=0;return 1;
                }
                int corrected=ps_ecc_correct(payload,512,check,PS_ECC_SHD_BITS);
                if(corrected<0)continue;
                out->corrected=corrected;memcpy(data,payload,512);out->code=0;return 1;
            }else if(ps_codec_decode_chs(m->format,lba,m->cells,m->size,data,m->heads,m->spt)){
                out->code=0;return 1;
            }
        }
        return 0;
    }
    return 0;
}
