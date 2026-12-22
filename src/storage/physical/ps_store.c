/* SPDX-License-Identifier: GPL-2.0-or-later
 * Sparse on-disk representation of magnetic recordings. A frozen write
 * stimulus and its original driver parameters are a compact deterministic
 * encoding of the quantized domains. The decoder checks every reconstructed
 * reversal against the saved digest before letting the read head see it.
 * Version 1 binds the write algorithm, units and sector codec together.
 */
#include "ps_store.h"
#include "ps_native.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

struct ps_store {
    ps_h *base;
    unsigned flags;
    double epoch,extra;
};

#define YEAR 31557600.
static double seconds(void)
{
    time_t t=time(NULL);
    return t==(time_t)-1 ? 0 : (double)t;
}

ps_h *ps_store_base(ps_store *s){return s?s->base:NULL;}
void ps_store_close(ps_store *s)
{
    if(s){n_close(s->base);free(s);}
}

ps_store *ps_store_open(const char *path,unsigned flags,const char *profile,
                         unsigned encoding,unsigned heads,unsigned spt,unsigned tracks,
                         uint32_t *seed,double *wear)
{
    if(!path||!*path||!profile||!tracks||
       flags&~(PS_STORE_BACKED|PS_STORE_READONLY|PS_STORE_MANUAL|PS_STORE_EXISTING|PS_STORE_BLANK))return NULL;
    ps_store *s=calloc(1,sizeof *s);
    if(!s)return NULL;
    s->flags=flags;
    int ro=flags&PS_STORE_READONLY;
    unsigned saved=flags&(PS_STORE_BACKED|PS_STORE_MANUAL);
    n_value medium[]={N_U(1),N_S(profile),N_U(encoding),N_U(heads),N_U(spt),N_U(tracks),
                      N_U(saved),N_U(*seed),N_D(*wear),N_D(seconds()),N_D(0)};
    s->base=n_open(path,ro,flags&PS_STORE_EXISTING,tracks,heads,
                   !!(flags&PS_STORE_BLANK)||!(flags&PS_STORE_BACKED),medium);
    if(!s->base||n_get(s->base,N_MEDIUM,1,medium)!=1||
       medium[1].len!=strlen(profile)||memcmp(medium[1].data,profile,medium[1].len)||
       medium[2].u!=encoding||medium[3].u!=heads||medium[4].u!=spt||
       medium[5].u!=tracks||medium[6].u!=saved){
        ps_store_close(s);
        return NULL;
    }
    *seed=(uint32_t)medium[7].u;*wear=medium[8].d;
    s->epoch=medium[9].d;s->extra=medium[10].d;
    return s;
}

ps_medium *ps_media_reopen(const char *path,int read_only)
{
    if(!path||!*path)return NULL;
    ps_h *probe=n_open(path,1,1,0,0,0,NULL);
    if(!probe)return NULL;
    n_value row[11];
    int ok=n_get(probe,N_MEDIUM,1,row)==1;
    char name[256];
    if(ok){
        memcpy(name,row[1].data,row[1].len);
        name[row[1].len]=0;
    }
    n_close(probe);
    ps_config c;
    if(!ok||(!strcmp(name,"generic")?!ps_defaults(&c,PS_ST506,48000):!ps_profile_config(&c,name,48000)))return NULL;
    ps_medium *m=ps_media_create(&c,(unsigned)row[2].u,(unsigned)row[3].u,(unsigned)row[4].u,2);
    unsigned flags=(unsigned)row[6].u|PS_STORE_EXISTING|(read_only?PS_STORE_READONLY:0);
    if(m&&!ps_media_attach(m,path,(unsigned)row[5].u,flags)){ps_media_destroy(m);return NULL;}
    return m;
}

int ps_store_readonly(const ps_store *s)
{
    return s&&!!(s->flags&PS_STORE_READONLY);
}
double ps_store_time(const ps_store *s)
{
    if(!s)return 0;
    return s->extra+((s->flags&PS_STORE_MANUAL)?0:fmax(0,seconds()-s->epoch)/YEAR);
}

int ps_store_age(ps_store *s,double years)
{
    n_value row[11];
    if(!s||ps_store_readonly(s)||!(years>=0&&years<=10000-s->extra)||
       n_get(s->base,N_MEDIUM,1,row)!=1)return 0;
    row[10]=N_D(s->extra+years);
    if(!n_put(s->base,N_MEDIUM,row))return 0;
    s->extra+=years;
    return 1;
}

int ps_store_damage(ps_store *s,uint32_t lba,ps_defect d)
{
    if(!s||ps_store_readonly(s)||!(d.cell>=0&&d.cell<=65536&&d.width>=0&&d.width<=131072&&
       d.depth>=0&&d.depth<=1))return 0;
    n_value row[]={N_U(lba),N_D(d.cell),N_D(d.width),N_D(d.depth)};
    return n_put(s->base,d.width?N_DAMAGE:N_CLEAR,row);
}

int ps_store_load(ps_store *s,uint32_t lba,ps_saved *r)
{
    if(!s)return 1;
    n_value row[20];
    int rc=n_get(s->base,N_DAMAGE,lba,row);
    if(rc<0)return 0;
    r->defect=rc?(ps_defect){row[1].d,row[2].d,row[3].d}:(ps_defect){0};
    rc=n_get(s->base,N_RECORD,lba,row);
    if(rc<=0)return rc==0;
    r->fingerprint=row[1].u;r->checksum=row[2].u;r->born=row[3].d;
    ps_flux_config *c=&r->c;
    double *v[]={&c->rpm,&c->radius_mm,&c->write_ma,&c->spacing_um,&c->offtrack,
                 &c->clock_hz,&c->nominal_rpm,&c->rise_ns,&c->coercive_ma,&c->precomp_ns,
                 &c->pw50_um,&c->age_years,&c->defect_center,&c->defect_width,&c->defect_depth};
    for(unsigned i=0;i<sizeof v/sizeof v[0];i++)*v[i]=row[4+i].d;
    if(!(s->flags&PS_STORE_BACKED)){
        if(row[19].len!=512)return 0;
        memcpy(r->input,row[19].data,512);r->present=2;
    }else r->present=1;
    return 1;
}

int ps_store_save(ps_store *s,uint32_t lba,const ps_saved *r,const uint8_t *input)
{
    if(!s||ps_store_readonly(s))return 0;
    n_value row[20]={N_U(lba),N_U(r->fingerprint),N_U(r->checksum)};
    const ps_flux_config *c=&r->c;
    double v[]={r->born,c->rpm,c->radius_mm,c->write_ma,c->spacing_um,c->offtrack,
                c->clock_hz,c->nominal_rpm,c->rise_ns,c->coercive_ma,c->precomp_ns,
                c->pw50_um,c->age_years,c->defect_center,c->defect_width,c->defect_depth};
    for(unsigned i=0;i<sizeof v/sizeof v[0];i++)row[3+i]=N_D(v[i]);
    row[19]=(s->flags&PS_STORE_BACKED)?(n_value){.type=N_NULL}:N_B(input,512);
    return n_put(s->base,N_RECORD,row);
}
