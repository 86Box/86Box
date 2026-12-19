/* SPDX-License-Identifier: GPL-2.0-or-later
 * Lazy magnetic working set. Readback follows the transition list alone.
 * The backing image supplies cold sectors and detects external changes.
 * Its bytes never repair a failed CRC or a weak recording in the cache.
 */
#include "physical_media.h"
#include "ps_codec.h"
#include "ps_flux.h"
#include "ps_store.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ps_media_internal.h"

unsigned ps_media_encoding(const ps_config *c)
{
    if(!c || (c->kind!=PS_HDD && c->kind!=PS_ST506))return 0;
    return c->profile ? ps_codec_profile(ps_profile_name(c->profile)) :
           c->kind==PS_ST506 ? PS_MFM : PS_AUTO_FORMAT;
}

ps_medium *ps_media_create(const ps_config *c,unsigned encoding,unsigned heads,unsigned spt,unsigned capacity)
{
    if(!c || (c->kind!=PS_HDD && c->kind!=PS_ST506) || !capacity || capacity>1024 ||
       heads>256 || spt>255 || !(c->inner_mm>=1 && c->outer_mm>c->inner_mm &&
       c->outer_mm<=200 && c->track_pitch_mm>0 && c->nominal_rpm>=60 && c->nominal_rpm<=18000))return NULL;
    if(!encoding)encoding=ps_media_encoding(c);
    unsigned size=ps_codec_cells(encoding);
    if(!size || size>PS_CODEC_MAX_CELLS)return NULL;
    const char *name=c->profile ? ps_profile_name(c->profile) : NULL;
    ps_medium *m=calloc(1,sizeof(*m)+capacity*sizeof(sector_record));
    if(!m)return NULL;
    m->drive=*c;m->format=encoding;m->size=size;m->capacity=capacity;
    m->zones=name && !strcmp(name,"seagate-st3120a") && encoding==PS_RLL27;
    m->precomp=name && !strcmp(name,"seagate-st225") && encoding==PS_MFM;
    m->heads=heads?heads:(name && !strcmp(name,"seagate-st251")?6:m->zones?3:4);
    m->spt=spt?spt:(encoding==PS_MFM?17:26);
    return m;
}

void ps_media_destroy(ps_medium *m)
{
    if(m)ps_store_close(m->store);
    if(m)for(unsigned i=0;i<m->capacity;i++)free(m->entries[i].flux);
    free(m);
}

int ps_media_attach(ps_medium *m,const char *path,unsigned tracks,unsigned flags)
{
    if(!m||m->clock||m->store)return 0;
    const char *name=m->drive.profile?ps_profile_name(m->drive.profile):"generic";
    m->store=ps_store_open(path,flags,name,m->format,m->heads,m->spt,tracks,
                           &m->drive.seed,&m->drive.wear);
    return !!m->store;
}

int ps_media_age(ps_medium *m,double years)
{
    return m&&ps_store_age(m->store,years);
}

double ps_media_elapsed(const ps_medium *m)
{
    return m&&m->store?ps_store_time(m->store):-1;
}

int ps_media_damage(ps_medium *m,uint32_t lba,double cell,double width,double depth)
{
    ps_defect d={cell,width,depth};
    if(!m||!ps_store_damage(m->store,lba,d))return 0;
    for(unsigned i=0;i<m->capacity;i++){
        sector_record *r=m->entries+i;
        if(r->stamp&&r->lba==lba){
            if(m->latest==r)m->latest=NULL;
            r->stamp=0;
        }
    }
    return 1;
}

static double retention_age(const ps_medium *m,const sector_record *r)
{
    return m->store ? fmin(10000,r->written.age_years+fmax(0,ps_store_time(m->store)-r->born)) : 0;
}

int ps_media_retention(const ps_medium *m,ps_retention *out)
{
    if(!m||!m->latest||!out)return 0;
    const sector_record *r=m->latest;
    *out=(ps_retention){retention_age(m,r),r->defect.cell,r->defect.width,r->defect.depth,
                        r->restored,ps_store_readonly(m->store)};
    return 1;
}

int ps_media_pass(const ps_medium *m,ps_pass *p,const ps_state *motion,double position)
{
    if(!m || !p || !(position>=0 && position<=1))return 0;
    memset(p,0,sizeof *p);
    p->write_ma=35;
    p->rpm=m->drive.nominal_rpm;
    p->radius_mm=m->drive.outer_mm-position*(m->drive.outer_mm-m->drive.inner_mm);
    if(motion){
        p->radius_mm=motion->radius;p->rpm=motion->rpm;
        p->offtrack=motion->radial_error/m->drive.track_pitch_mm;
        /* Current regulated until the rail no longer has headroom. */
        p->write_ma*=fmax(0,fmin(1,motion->bus_voltage/(.85*m->drive.voltage)));
    }
    return 1;
}

static uint64_t key(const uint8_t *sector)
{
    uint64_t v=UINT64_C(14695981039346656037);
    for(unsigned i=0;i<512;i++)v=(v^sector[i])*UINT64_C(1099511628211);
    return v;
}

static sector_record *find_record(ps_medium *m,uint32_t lba)
{
    sector_record *oldest=m->entries;
    for(unsigned i=0;i<m->capacity;i++){
        sector_record *r=m->entries+i;
        if(r->stamp && r->lba==lba)return r;
        if(r->stamp<oldest->stamp)oldest=r;
    }
    return oldest;
}

ps_flux_config ps_channel_config(const ps_medium *m,uint32_t lba,const ps_pass *p)
{
    const ps_config *d=&m->drive;
    ps_flux_config c;ps_flux_defaults(&c);
    c.fidelity=d->fidelity;c.seed=d->seed^(lba*UINT32_C(0x9e3779b9));c.pass=p->pass;
    c.nominal_rpm=d->nominal_rpm;c.rpm=p->rpm;c.radius_mm=p->radius_mm;
    c.write_ma=p->write_ma;c.spacing_um=p->spacing_um;c.offtrack=p->offtrack;
    c.age_years=p->age_years;c.wear=d->wear;
    c.defect_center=p->dropout_cell;c.defect_width=p->dropout_width;c.defect_depth=p->dropout_depth;
    if(m->format==PS_RLL27){c.minimum_gap=3;c.clock_hz=15e6;}
    if(d->inner_mm<30)c.pw50_um=1.35;
    if(m->precomp && (d->outer_mm-p->radius_mm)/d->track_pitch_mm>=299.5)c.precomp_ns=12;
    if(m->zones){
        /* The maximum data rate is known. The zone map and head width
         * are estimates, not recovered factory format parameters. */
        double travel=(d->outer_mm-p->radius_mm)/(d->outer_mm-d->inner_mm);
        c.clock_hz=travel<1./3?30e6:travel<2./3?26e6:22e6;
        c.rise_ns=6;c.pw50_um=.53;
    }
    return c;
}

static void report(ps_medium *m,sector_record *r)
{
    m->latest=r;
    ps_recording *a=&m->report;
    memset(a,0,sizeof *a);
    a->lba=r->lba;a->encoding=m->format;a->cells=m->size;
    a->payload_cell=ps_codec_data_offset(m->format);
    a->clock_hz=r->written.clock_hz;a->precomp_ns=r->written.precomp_ns;
    a->radius_mm=r->written.radius_mm;a->transitions=r->stats.transitions;
    a->lost=r->stats.lost;a->rms_ma=r->stats.rms_ma;
    a->status=PS_SECTOR_OK;
}

static uint64_t flux_key(const ps_flux_transition *f,unsigned count)
{
    /* Field order is explicit so padding and endianness are irrelevant. */
    uint64_t v=UINT64_C(14695981039346656037)^count;
    for(unsigned i=0;i<count;i++){
        uint64_t x=f[i].position_q16|((uint64_t)(uint16_t)f[i].magnetization_q15<<32)|
                   ((uint64_t)f[i].width_q12<<48);
        v=(v^x)*UINT64_C(1099511628211);
        v^=v>>29;
    }
    return v;
}

static void apply_patch_loss(ps_flux_transition *f,unsigned count,ps_defect d)
{
    if(!(d.width>0&&d.width<=131072&&d.depth>0&&d.depth<=1&&isfinite(d.cell)))return;
    for(unsigned i=0;i<count;i++){
        double u=2*(f[i].position_q16/65536.-d.cell)/d.width;
        if(fabs(u)<1)
            f[i].magnetization_q15=(int16_t)lround(f[i].magnetization_q15*(1-d.depth*(1-u*u)*(1-u*u)));
    }
}

enum { IMPORT, RECORD, RESTORE };
static int materialize(ps_medium *m,uint32_t lba,const uint8_t *sector,ps_saved *s,unsigned mode)
{
    ps_flux_config c=s->c;
    ps_flux_stats stats;
    if(ps_codec_encode_chs(m->format,lba,sector,m->cells,PS_CODEC_MAX_CELLS,m->heads,m->spt)!=m->size ||
       !ps_flux_write(&c,m->cells,m->size,m->scratch,PS_CODEC_MAX_CELLS,&stats))return PS_SECTOR_INVALID;
    uint64_t fingerprint=key(sector);
    if(m->store){
        uint64_t checksum=flux_key(m->scratch,stats.transitions);
        if(mode==RESTORE&&(s->checksum!=checksum||s->fingerprint!=fingerprint))return PS_SECTOR_UNREADABLE;
        if(mode==RECORD){
            s->fingerprint=fingerprint;s->checksum=checksum;s->born=ps_store_time(m->store);
            if(!ps_store_save(m->store,lba,s,sector))return PS_SECTOR_INVALID;
        }
        apply_patch_loss(m->scratch,stats.transitions,s->defect);
        apply_patch_loss(m->scratch,stats.transitions,(ps_defect){c.defect_center,c.defect_width,c.defect_depth});
    }
    sector_record *r=find_record(m,lba);
    size_t bytes=stats.transitions*sizeof(*m->scratch);
    ps_flux_transition *data=realloc(r->flux,bytes?bytes:sizeof(*data));
    if(!data)return PS_SECTOR_INVALID;
    memcpy(data,m->scratch,bytes);r->flux=data;
    /* Both codecs produce whole bytes of binary cells. Pack the scope
     * stimulus once, avoiding a read/modify/write for every bit. */
    for(unsigned i=0;i<m->size;i+=8){
        const uint8_t *v=m->cells+i;
        r->stimulus[i/8]=(uint8_t)(v[0]|(v[1]<<1)|(v[2]<<2)|(v[3]<<3)|
                                   (v[4]<<4)|(v[5]<<5)|(v[6]<<6)|(v[7]<<7));
    }
    r->fingerprint=fingerprint;r->written=c;r->stats=stats;r->lba=lba;r->stamp=++m->clock;
    r->defect=s->defect;r->born=s->born;r->restored=mode==RESTORE;
    m->reader=c;
    if(m->store)m->reader.defect_width=0; /* already applied to the domains */
    report(m,r);
    return PS_SECTOR_OK;
}

int ps_media_write(ps_medium *m,uint32_t lba,const uint8_t *sector,const ps_pass *p)
{
    if(!m||!sector||!p||!(p->rpm>0)||ps_store_readonly(m->store))return PS_SECTOR_INVALID;
    ps_saved s={0};
    if(!ps_store_load(m->store,lba,&s))return PS_SECTOR_INVALID;
    s.c=ps_channel_config(m,lba,p);
    return materialize(m,lba,sector,&s,RECORD);
}

int ps_import_window(ps_medium *m,uint32_t lba,const uint8_t *backing,const ps_pass *p,int *cached)
{
    sector_record *r=find_record(m,lba);
    int hit=r->stamp && r->lba==lba && (!backing || key(backing)==r->fingerprint);
    if(!hit){
        ps_pass initial={0};
        initial.radius_mm=p->radius_mm;initial.rpm=m->drive.nominal_rpm;initial.write_ma=35;
        ps_flux_config rated=ps_channel_config(m,lba,&initial);
        ps_saved s={.c=rated};
        if(!ps_store_load(m->store,lba,&s))return PS_SECTOR_INVALID;
        unsigned mode=IMPORT;
        if(!backing&&s.present==2)backing=s.input;
        if(!backing)return PS_SECTOR_ABSENT;
        if(s.present){
            if(backing==s.input||key(backing)==s.fingerprint)mode=RESTORE;
            else{
                /* External replacement is a new rated write. Never resurrect
                 * a stale weak write if external bytes later change back. */
                s.c=rated;s.born=ps_store_time(m->store);
                if(!ps_store_readonly(m->store))mode=RECORD;
            }
        }
        int rc=materialize(m,lba,backing,&s,mode);
        if(rc!=PS_SECTOR_OK)return rc;
        r=m->latest;
    }
    m->latest=r;
    *cached=hit;
    return PS_SECTOR_OK;
}

int ps_media_read(ps_medium *m,uint32_t lba,const uint8_t *backing,uint8_t *sector,const ps_pass *p)
{
    if(!m||!sector||!p)return PS_SECTOR_INVALID;
    int hit;
    int rc=ps_import_window(m,lba,backing,p,&hit);
    if(rc!=PS_SECTOR_OK)return rc;
    sector_record *r=m->latest;
    ps_flux_config c=ps_channel_config(m,lba,p);
    if(m->store){
        /* A pass may preview an older recording. Reusing the write pass
         * must not count its initial age or dropout twice. */
        if(c.age_years>=0)c.age_years=fmax(c.age_years,retention_age(m,r));
        if(c.defect_center==r->written.defect_center&&c.defect_width==r->written.defect_width&&
           c.defect_depth==r->written.defect_depth)c.defect_width=0;
    }
    c.radius_mm=r->written.radius_mm;c.clock_hz=r->written.clock_hz;c.precomp_ns=r->written.precomp_ns;
    c.offtrack-=r->written.offtrack;
    ps_flux_stats stats;
    if(!ps_flux_read(&c,r->flux,r->stats.transitions,m->cells,m->size,&stats))return PS_SECTOR_INVALID;
    m->reader=c;r->stamp=++m->clock;report(m,r);
    ps_recording *a=&m->report;
    a->cached=hit;a->detected=stats.detected;a->rejected=stats.rejected;
    a->peak_mv=stats.peak_mv;a->margin_mv=stats.margin_mv;a->shift_ns=stats.max_shift_ns;a->clock_ppm=stats.clock_ppm;
    uint8_t decoded[512];
    if(!ps_codec_decode_chs(m->format,lba,m->cells,m->size,decoded,m->heads,m->spt))
        a->status=PS_SECTOR_UNREADABLE;
    else memcpy(sector,decoded,sizeof decoded);
    return a->status;
}

int ps_media_report(const ps_medium *m,ps_recording *r)
{
    if(!m||!m->latest||!r)return 0;
    *r=m->report;return 1;
}

int ps_media_scope(const ps_medium *m,double first,double step,unsigned samples,float *ma,float *mv)
{
    if(!m || !m->latest || (!ma&&!mv) || !samples || !(first>=0 && step>0 &&
       first+step*(samples-1)<m->size))return 0;
    const sector_record *r=m->latest;
    if(ma){
        uint8_t cells[PS_CODEC_MAX_CELLS];
        for(unsigned i=0;i<m->size;i++)cells[i]=(r->stimulus[i/8]>>(i%8))&1;
        if(!ps_flux_current(&r->written,cells,m->size,first,step,ma,samples))return 0;
    }
    return !mv || ps_flux_wave(&m->reader,r->flux,r->stats.transitions,first,step,mv,samples);
}
