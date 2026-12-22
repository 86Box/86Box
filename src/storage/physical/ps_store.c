/* SPDX-License-Identifier: GPL-2.0-or-later
 * Sparse on-disk representation of magnetic recordings. A frozen write
 * stimulus and its original driver parameters are a compact deterministic
 * encoding of the quantized domains. The decoder checks every reconstructed
 * reversal against the saved digest before letting the read head see it.
 * Version 1 binds the write algorithm, units and sector codec together.
 */
#include "ps_store.h"
#include "ps_86h.h"
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

struct ps_store {
    sqlite3 *db;
    ps_h *base;
    sqlite3_stmt *get,*put;
    unsigned flags;
    double epoch,extra;
};

#define APP_ID 1347634737 /* 'PSF1' */
#define YEAR 31557600.
static double seconds(void)
{
    time_t t=time(NULL);
    return t==(time_t)-1 ? 0 : (double)t;
}

static int exec_sql(ps_store *s,const char *sql)
{
    return sqlite3_exec(s->db,sql,NULL,NULL,NULL)==SQLITE_OK;
}
static int prepare(ps_store *s,sqlite3_stmt **q,const char *sql)
{
    return sqlite3_prepare_v2(s->db,sql,-1,q,NULL)==SQLITE_OK;
}
static int scalar(ps_store *s,const char *sql)
{
    sqlite3_stmt *q=NULL;
    int x=-1;
    if(prepare(s,&q,sql)&&sqlite3_step(q)==SQLITE_ROW)x=sqlite3_column_int(q,0);
    sqlite3_finalize(q);
    return x;
}

ps_h *ps_store_base(ps_store *s){return s?s->base:NULL;}
void ps_store_close(ps_store *s)
{
    if(!s)return;
    sqlite3_finalize(s->get);sqlite3_finalize(s->put);
    sqlite3_close(s->db);h_close(s->base);free(s);
}

#include "ps_schema.h"

ps_store *ps_store_open(const char *path,unsigned flags,const char *profile,
                         unsigned encoding,unsigned heads,unsigned spt,unsigned tracks,
                         uint32_t *seed,double *wear)
{
    if(!path||!*path||!profile||!tracks||
       flags&~(PS_STORE_BACKED|PS_STORE_READONLY|PS_STORE_MANUAL|PS_STORE_EXISTING))return NULL;
    ps_store *s=calloc(1,sizeof *s);
    if(!s)return NULL;
    s->flags=flags;
    int ro=flags&PS_STORE_READONLY;
    int mode=ro?SQLITE_OPEN_READONLY:SQLITE_OPEN_READWRITE;
    if(!ro&&!(flags&PS_STORE_EXISTING))mode|=SQLITE_OPEN_CREATE;
    sqlite3_stmt *q=NULL;
    if(!h_open(path,mode|SQLITE_OPEN_NOMUTEX,&s->db,&s->base))goto fail;
    sqlite3_busy_timeout(s->db,250);
    sqlite3_limit(s->db,SQLITE_LIMIT_LENGTH,1024*1024);
    if(!exec_sql(s,"PRAGMA trusted_schema=OFF;PRAGMA cache_size=-512;"))goto fail;
    int tag=scalar(s,"PRAGMA application_id");
    unsigned persistent_flags=flags&(PS_STORE_BACKED|PS_STORE_MANUAL);
    if(tag==0&&(mode&SQLITE_OPEN_CREATE)&&scalar(s,"PRAGMA page_count")==0){
        if(!exec_sql(s,"BEGIN IMMEDIATE")||!exec_sql(s,PS_MEDIA_SCHEMA)||
           !prepare(s,&q,"INSERT INTO medium VALUES(1,?,?,?,?,?,?,?,?,?,0)"))goto fail;
        sqlite3_bind_text(q,1,profile,-1,SQLITE_STATIC);
        sqlite3_bind_int(q,2,encoding);sqlite3_bind_int(q,3,heads);
        sqlite3_bind_int(q,4,spt);sqlite3_bind_int64(q,5,tracks);
        sqlite3_bind_int(q,6,persistent_flags);sqlite3_bind_int64(q,7,*seed);
        sqlite3_bind_double(q,8,*wear);sqlite3_bind_double(q,9,seconds());
        if(sqlite3_step(q)!=SQLITE_DONE)goto fail;
        sqlite3_finalize(q);q=NULL;
        if(!exec_sql(s,"COMMIT"))goto fail;
    }else if(tag!=APP_ID)goto fail;
    if(scalar(s,"PRAGMA user_version")!=1||
       !prepare(s,&q,"SELECT profile,code,heads,spt,tracks,flags,seed,wear,epoch,extra FROM medium WHERE id=1")||
       sqlite3_step(q)!=SQLITE_ROW)goto fail;
    const unsigned char *name=sqlite3_column_text(q,0);
    if(!name||strcmp((const char *)name,profile)||sqlite3_column_int64(q,1)!=encoding||
       sqlite3_column_int64(q,2)!=heads||sqlite3_column_int64(q,3)!=spt||
       sqlite3_column_int64(q,4)!=tracks||sqlite3_column_int64(q,5)!=persistent_flags)goto fail;
    uint32_t saved_seed=(uint32_t)sqlite3_column_int64(q,6);
    double saved_wear=sqlite3_column_double(q,7);
    s->epoch=sqlite3_column_double(q,8);s->extra=sqlite3_column_double(q,9);
    if(!(saved_wear>=0&&saved_wear<=1&&s->epoch>=0&&s->extra>=0&&s->extra<=10000))goto fail;
    sqlite3_finalize(q);q=NULL;
    if(!ro){
        if(sqlite3_db_readonly(s->db,"main")!=0 ||
           (!s->base&&!exec_sql(s,"PRAGMA journal_mode=WAL;PRAGMA synchronous=NORMAL;PRAGMA wal_autocheckpoint=256;"))||
           !prepare(s,&s->put,"INSERT OR REPLACE INTO recording VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"))goto fail;
    }
    if(!prepare(s,&s->get,
        "SELECT r.fingerprint,r.digest,r.born,r.rpm,r.radius,r.current,r.spacing,r.offset,"
        "r.clock,r.nominal,r.rise,r.hc,r.precomp,r.pw50,r.age,r.center,r.width,r.depth,"
        "r.stimulus,d.center,d.width,d.depth FROM (SELECT ? AS k) "
        "LEFT JOIN recording r ON r.lba=k LEFT JOIN coating d ON d.lba=k"))goto fail;
    *seed=saved_seed;*wear=saved_wear;
    return s;
fail:
    sqlite3_finalize(q);ps_store_close(s);return NULL;
}

ps_medium *ps_media_reopen(const char *path,int read_only)
{
    ps_store probe={0};
    sqlite3_stmt *q=NULL;
    ps_medium *m=NULL;
    unsigned tracks=0,flags=0;
    if(!path||!*path||!h_open(path,SQLITE_OPEN_READONLY,&probe.db,NULL))goto done;
    if(!exec_sql(&probe,"PRAGMA trusted_schema=OFF")||scalar(&probe,"PRAGMA application_id")!=APP_ID||
       !prepare(&probe,&q,"SELECT profile,code,heads,spt,tracks,flags FROM medium WHERE id=1")||
       sqlite3_step(q)!=SQLITE_ROW)goto done;
    const char *name=(const char *)sqlite3_column_text(q,0);
    ps_config c;
    if(!name||(!strcmp(name,"generic")?!ps_defaults(&c,PS_ST506,48000):!ps_profile_config(&c,name,48000)))goto done;
    m=ps_media_create(&c,sqlite3_column_int(q,1),sqlite3_column_int(q,2),sqlite3_column_int(q,3),2);
    tracks=(unsigned)sqlite3_column_int64(q,4);
    flags=sqlite3_column_int(q,5)|PS_STORE_EXISTING|(read_only?PS_STORE_READONLY:0);
done:
    sqlite3_finalize(q);sqlite3_close(probe.db);
    if(m&&!ps_media_attach(m,path,tracks,flags)){ps_media_destroy(m);return NULL;}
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
    if(!s||!s->put||!(years>=0&&years<=10000-s->extra))return 0;
    sqlite3_stmt *q=NULL;
    if(!prepare(s,&q,"UPDATE medium SET extra=? WHERE id=1"))return 0;
    sqlite3_bind_double(q,1,s->extra+years);
    int ok=sqlite3_step(q)==SQLITE_DONE&&sqlite3_changes(s->db)==1;
    if(ok)s->extra+=years;
    sqlite3_finalize(q);return ok;
}

int ps_store_damage(ps_store *s,uint32_t lba,ps_defect d)
{
    if(!s||!s->put||!(d.cell>=0&&d.cell<=65536&&d.width>=0&&d.width<=131072&&
       d.depth>=0&&d.depth<=1))return 0;
    sqlite3_stmt *q=NULL;
    if(!prepare(s,&q,d.width?"INSERT OR REPLACE INTO coating VALUES(?,?,?,?)":
                              "DELETE FROM coating WHERE lba=?"))return 0;
    sqlite3_bind_int64(q,1,lba);
    if(d.width){
        sqlite3_bind_double(q,2,d.cell);sqlite3_bind_double(q,3,d.width);sqlite3_bind_double(q,4,d.depth);
    }
    int ok=sqlite3_step(q)==SQLITE_DONE;
    sqlite3_finalize(q);return ok;
}

int ps_store_load(ps_store *s,uint32_t lba,ps_saved *r)
{
    if(!s)return 1;
    sqlite3_stmt *q=s->get;
    sqlite3_bind_int64(q,1,lba);
    int ok=sqlite3_step(q)==SQLITE_ROW;
    if(ok){
        r->defect=(ps_defect){sqlite3_column_double(q,19),sqlite3_column_double(q,20),sqlite3_column_double(q,21)};
        if(sqlite3_column_type(q,0)!=SQLITE_NULL){
            r->fingerprint=(uint64_t)sqlite3_column_int64(q,0);
            r->checksum=(uint64_t)sqlite3_column_int64(q,1);
            r->born=sqlite3_column_double(q,2);
            ps_flux_config *c=&r->c;
            double *v[]={&c->rpm,&c->radius_mm,&c->write_ma,&c->spacing_um,&c->offtrack,
                         &c->clock_hz,&c->nominal_rpm,&c->rise_ns,&c->coercive_ma,&c->precomp_ns,
                         &c->pw50_um,&c->age_years,&c->defect_center,&c->defect_width,&c->defect_depth};
            for(unsigned i=0;i<sizeof v/sizeof v[0];i++)*v[i]=sqlite3_column_double(q,3+i);
            ok=r->born>=0&&isfinite(r->born);
            if(!(s->flags&PS_STORE_BACKED)){
                const void *input=sqlite3_column_blob(q,18);
                if(input&&sqlite3_column_bytes(q,18)==512)memcpy(r->input,input,512);
                else ok=0;
                r->present=2;
            }else r->present=1;
        }
    }
    sqlite3_reset(q);return ok;
}

int ps_store_save(ps_store *s,uint32_t lba,const ps_saved *r,const uint8_t *input)
{
    if(!s||!s->put)return 0;
    sqlite3_stmt *q=s->put;
    sqlite3_bind_int64(q,1,lba);
    sqlite3_bind_int64(q,2,(sqlite3_int64)r->fingerprint);
    sqlite3_bind_int64(q,3,(sqlite3_int64)r->checksum);
    const ps_flux_config *c=&r->c;
    double v[]={r->born,c->rpm,c->radius_mm,c->write_ma,c->spacing_um,c->offtrack,
                c->clock_hz,c->nominal_rpm,c->rise_ns,c->coercive_ma,c->precomp_ns,
                c->pw50_um,c->age_years,c->defect_center,c->defect_width,c->defect_depth};
    for(unsigned i=0;i<sizeof v/sizeof v[0];i++)sqlite3_bind_double(q,4+i,v[i]);
    int ok=1;
    if(!(s->flags&PS_STORE_BACKED))ok=sqlite3_bind_blob(q,20,input,512,SQLITE_STATIC)==SQLITE_OK;
    ok=ok&&sqlite3_step(q)==SQLITE_DONE;
    sqlite3_reset(q);sqlite3_clear_bindings(q);return ok;
}
