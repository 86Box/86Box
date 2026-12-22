/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86H v1. A fixed directory of immutable, independent track frames,
 * followed by native append-only transactions in this same file.
 * The runtime indexes records directly and shares the legacy wire codec. */
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif
#include "ps_native.h"
#include "physical_media.h"
#include "ps_hcodec.h"
#include "ps_tile.h"
#include <math.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <zstd.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <share.h>
#define fseeko _fseeki64
#define ftello _ftelli64
#elif defined(__unix__) || defined(__APPLE__)
#include <sys/mman.h>
#include <sys/file.h>
#include <unistd.h>
#endif
typedef unsigned char byte;
typedef struct {byte *data;unsigned n,cap;} Buffer;
enum { HEADER=128, ENTRY=24, TRACK=288, IMAGE=1, COMPLETE=2, MEDIA=4, META_MAX=128*1024*1024 };
#define TILE (PS_TURN/64)
/* Only the most recent row for each key is indexed. Disk-backed entries
 * retain offsets. A volatile platter owns just the current row bytes. */
typedef struct {
    uint64_t key;
    union { uint64_t offset; byte *memory; };
    uint32_t size,digest;
} entry;
enum { RECENT_BYTES=512*1024, PREFETCH=64*1024 };
struct ps_h {
    FILE *f;
    const byte *map;
    byte *dir, identity[16];
    unsigned bands,spt,flags,cylinders,heads;
    h_params params;
    ps_domain *cache;
    unsigned current;
    h_track track;
    Buffer pending,read;
    byte *recent;
    uint64_t read_start,journal_start;
    uint64_t end;
    char *path;
    int writable,torn,failed,attached,blank,tiles;
    unsigned dirty;
    int standalone;
    entry *index;
    size_t capacity,count;
    unsigned scars;
};
#include "ps_86h_format.h"
static int sync_file(FILE *fp){
    if(fflush(fp))return 0;
#ifdef _WIN32
    return !_commit(_fileno(fp));
#else
    return !fsync(fileno(fp));
#endif
}
static int trim_tail(ps_h *h){
    if(fseeko(h->f,h->end,SEEK_SET))return 0;
#ifdef _WIN32
    return !_chsize_s(_fileno(h->f),h->end);
#else
    return !ftruncate(fileno(h->f),h->end);
#endif
}
/* Sidecars follow the host image's buffered write policy. A complete
 * frame must reach the OS before the mirror advances. Keep the stronger
 * per-frame disk barrier for standalone 86H images. */
static int flush_frame(ps_h *h)
{
    if(h->standalone)return sync_file(h->f);
    if(fflush(h->f))return 0;
    h->dirty+=h->pending.n+JHEAD+JTAIL;
    if(h->dirty<4*1024*1024)return 1;
    if(!sync_file(h->f))return 0;
    h->dirty=0;
    return 1;
}
/* Append a complete transaction before publishing it in the index. */
static int commit_tx(ps_h *h){
    unsigned n=h->pending.n;
    if(!n)return 0;
    if(h->failed||n>JMAX)return 1;
    byte header[JHEAD],footer[JTAIL];
    memcpy(header,"86HJ",4);memcpy(header+4,h->identity,16);wide(header+20,h->end);
    wr(header+28,n);wr(header+32,ps_tile_digest(header,32));
    memcpy(footer,"86HC",4);wr(footer+4,n);wr(footer+8,ps_tile_digest(h->pending.data,n));
    if((h->torn&&!trim_tail(h))||fseeko(h->f,h->end,SEEK_SET)||
       fwrite(header,1,JHEAD,h->f)!=JHEAD||fwrite(h->pending.data,1,n,h->f)!=n||
       fwrite(footer,1,JTAIL,h->f)!=JTAIL||!flush_frame(h)){
        h->failed=1;
        clearerr(h->f);
        if(trim_tail(h))sync_file(h->f);
        return 1;
    }
    h->torn=0;h->end+=JHEAD+n+JTAIL;h->pending.n=0;
    return 0;
}
/* Use compact gap codes for sidecar updates. Standalone images also
 * try the physical predictor and Zstandard on dense tiles. */
unsigned h_tile_pack(ps_h *h,unsigned band,const ps_domain *v,unsigned n,byte *out){
    unsigned standard=ps_tile_encode(h->standalone?PS_TILE_VERSION:PS_TILE_NATIVE,v,n,out);
    if(!h->standalone||n<256||n>4096||standard<64)return standard;
    size_t bound=8192+36*n;
    byte *raw=malloc(bound),*compressed=malloc(standard);
    if(raw&&compressed){
        h_params p=h->params;p.band=band;
        unsigned size=h_encode(p,v,n,raw);
        if(size&&size<=bound&&raw[0]==1){
            size_t len=ZSTD_compress(compressed+13,standard-13,raw,size,1);
            if(!ZSTD_isError(len)&&len+13<standard){
                compressed[0]=2;wr(compressed+1,n);wr(compressed+5,size);
                ps_tile_encode(2,v,n,raw);
                wr(compressed+9,ps_tile_digest(raw,n*14));
                standard=(unsigned)len+13;memcpy(out,compressed,standard);
            }
        }
    }
    free(raw);free(compressed);return standard;
}


static const char *const types[]={
    "iiii","ii","iiiiiid","iib","isiiiiiiddd",
    "iiiddddddddddddddddp","iddd","ibi","iiiib","i","i"
};

static uint64_t row_key(unsigned kind,uint32_t id)
{
    return ((uint64_t)(kind+1)<<32)|id;
}

static entry *lookup(ps_h *h,uint64_t key)
{
    uint64_t hash=(key^(key>>32))*UINT64_C(0x9e3779b97f4a7c15);
    size_t i=(hash^(hash>>32))&(h->capacity-1);
    while(h->index[i].key&&h->index[i].key!=key)
        i=(i+1)&(h->capacity-1);
    return h->index+i;
}

static int reserve_index(ps_h *h,size_t total)
{
    size_t old=h->capacity,cap=old?old:64;
    while(total>cap-cap/4){
        if(cap>SIZE_MAX/2/sizeof(entry))return 0;
        cap*=2;
    }
    if(cap==old)return 1;
    entry *index=calloc(cap,sizeof *index);
    if(!index)return 0;
    entry *prior=h->index;
    h->index=index;h->capacity=cap;
    for(size_t i=0;i<old;i++)
        if(prior[i].key)*lookup(h,prior[i].key)=prior[i];
    free(prior);
    return 1;
}

/* The on-disk tags are part of the original 86H format. Older tools can
 * serialize an integral floating-point field as an integer. */
static const byte *decode(const byte *p,const byte *end,n_value *v)
{
    if(p>=end||*p>N_CLEAR)return NULL;
    const char *fmt=types[*p++];
    for(;*fmt;fmt++,v++){
        if(p==end)return NULL;
        v->type=*p++;
        if(*fmt=='i'||*fmt=='d'){
            if(end-p<8)return NULL;
            uint64_t raw=u64(p);p+=8;
            if(*fmt=='i'){
                if(v->type!=N_INT)return NULL;
                v->u=raw;
            }else if(v->type==N_INT)v->d=(double)(int64_t)raw;
            else if(v->type==N_REAL)memcpy(&v->d,&raw,8);
            else return NULL;
            if(*fmt=='d'){
                if(!isfinite(v->d))return NULL;
                v->type=N_REAL;
            }
        }else if(*fmt=='p'&&v->type==N_NULL){
            v->data=NULL;v->len=0;
        }else{
            if(v->type!=(*fmt=='s'?N_TEXT:N_BYTES)||end-p<4)return NULL;
            v->len=u32(p);p+=4;
            if(v->len>(size_t)(end-p))return NULL;
            v->data=p;p+=v->len;
        }
    }
    return p;
}

static int encode(Buffer *b,unsigned kind,const n_value *v)
{
    byte id=(byte)kind,tmp[8];
    if(kind>N_CLEAR||!add(b,&id,1))return 0;
    for(const char *fmt=types[kind];*fmt;fmt++,v++){
        byte type=(byte)v->type;
        if(!add(b,&type,1))return 0;
        if(type==N_INT||type==N_REAL){
            uint64_t raw;
            if(type==N_REAL)memcpy(&raw,&v->d,8);
            else raw=v->u;
            wide(tmp,raw);
            if(!add(b,tmp,8))return 0;
        }else if(type!=N_NULL){
            wr(tmp,v->len);
            if((v->len&&!v->data)||!add(b,tmp,4)||!add(b,v->data,v->len))return 0;
        }
    }
    return 1;
}

static int identify(ps_h *h,unsigned kind,n_value *v,unsigned *scars,uint64_t *key)
{
    if(v[0].u>UINT32_MAX)return 0;
    uint32_t id=(uint32_t)v[0].u;
    if((kind==N_MEDIUM||kind==N_RECORD||kind==N_DAMAGE||kind==N_CLEAR)&&!(h->flags&MEDIA))return 0;
    switch(kind){
        case N_GEOMETRY:
            if(id!=1||v[1].u!=3||v[2].u!=h->cylinders||v[3].u!=h->heads)return 0;
            break;
        case N_ORIGIN:
            if(id!=1||v[1].u>1)return 0;
            break;
        case N_SCAR:
            if(v[0].u>v[1].u||v[1].u>=h->cylinders||v[2].u>v[3].u||v[3].u>=h->heads||
               v[4].u>=PS_TURN||!v[5].u||v[5].u>PS_TURN||v[6].d<0||v[6].d>1||
               *scars==UINT32_MAX)return 0;
            id=(*scars)++;
            break;
        case N_REDO:
            if(id!=1||!v[2].len||ps_tile_digest(v[2].data,v[2].len)!=v[1].u)return 0;
            break;
        case N_MEDIUM:
            if(id!=1||!v[1].len||v[1].len>=256||memchr(v[1].data,0,v[1].len)||
               v[2].u!=h->params.code||v[3].u!=h->heads||v[4].u!=h->spt||v[5].u!=h->cylinders||
               (v[6].u&~(uint64_t)(PS_STORE_BACKED|PS_STORE_MANUAL))||v[7].u>UINT32_MAX||v[8].d<0||v[8].d>1||
               v[9].d<0||v[10].d<0||v[10].d>10000)return 0;
            break;
        case N_RECORD:
            if(v[3].d<0||(v[19].type!=N_NULL&&v[19].len!=512))return 0;
            break;
        case N_DAMAGE:
            if(v[1].d<0||v[1].d>65536||v[2].d<0||v[2].d>131072||v[3].d<0||v[3].d>1)return 0;
            break;
        case N_SECTOR:
            if(!(h->flags&IMAGE)||id>=(uint64_t)h->spt*h->bands||v[1].len!=512||
               ps_tile_digest(v[1].data,512)!=v[2].u)return 0;
            break;
        case N_TILE:
            if(id>=h->bands||v[1].u>=64||v[2].u>UINT32_MAX||v[4].len>PS_TILE_CAPACITY||
               ps_tile_digest(v[4].data,v[4].len)!=v[3].u)return 0;
            id=id*64+(unsigned)v[1].u;
            break;
        case N_ACK: if(id!=1)return 0;kind=N_REDO;break;
        case N_CLEAR: kind=N_DAMAGE;break;
    }
    *key=row_key(kind,id);
    return 1;
}

/* Publish only after every allocation, validation and file write succeeds.
 * A failed write leaves the old index visible to the drive. */
static int index_rows(ps_h *h,const byte *data,unsigned len,uint64_t offset,int base,int write)
{
    const byte *p=data,*end=data+len;
    entry local[16],*rows=local;
    size_t count=0,cap=16;
    unsigned scars=h->scars;
    int ok=0;
    while(p<end){
        const byte *start=p;
        unsigned kind=*p;
        if(base?kind>N_DAMAGE:kind<N_SCAR)goto done;
        n_value v[20];
        uint64_t key;
        p=decode(p,end,v);
        if(!p||!identify(h,kind,v,&scars,&key))goto done;
        if(count==cap){
            if(cap>SIZE_MAX/2/sizeof(entry))goto done;
            entry *more=malloc(2*cap*sizeof(entry));
            if(!more)goto done;
            memcpy(more,rows,count*sizeof(entry));
            if(rows!=local)free(rows);
            rows=more;cap*=2;
        }
        entry *e=&rows[count++];
        *e=(entry){.key=key};
        if(kind==N_CLEAR||kind==N_ACK)continue;
        e->size=(uint32_t)(p-start);
        if(h->f){
            e->offset=offset+(start-data);
            e->digest=ps_tile_digest(start,e->size);
        }else{
            e->memory=malloc(e->size);
            if(!e->memory)goto done;
            memcpy(e->memory,start,e->size);
        }
    }
    if(!reserve_index(h,h->count+count))goto done;
    if(write&&h->f&&commit_tx(h))goto done;
    /* Journal offsets never move. Retain the most recent committed bytes
     * so immediate redo, readback and replay need no extra file seeks. */
    if(h->f&&!base){
        if(!h->recent){
            h->journal_start=offset;
            h->recent=malloc(RECENT_BYTES);
        }
        if(h->recent){
            unsigned skip=len>RECENT_BYTES?len-RECENT_BYTES:0;
            unsigned pos=(unsigned)((offset+skip)%RECENT_BYTES);
            unsigned n=len-skip;
            unsigned first=n<RECENT_BYTES-pos?n:RECENT_BYTES-pos;
            memcpy(h->recent+pos,data+skip,first);
            memcpy(h->recent,data+skip+first,n-first);
        }
    }
    for(size_t i=0;i<count;i++){
        entry *slot=lookup(h,rows[i].key);
        if((rows[i].key>>32)==N_TILE+1)h->tiles=1;
        if(!slot->key)h->count++;
        if(!h->f)free(slot->memory);
        *slot=rows[i];
    }
    h->scars=scars;
    ok=1;
done:
    if(!ok&&!h->f)for(size_t i=0;i<count;i++)free(rows[i].memory);
    if(rows!=local)free(rows);
    return ok;
}

int n_get(ps_h *h,unsigned kind,uint32_t id,n_value *v)
{
    entry *e=lookup(h,row_key(kind,id));
    if(!e->size)return 0;
    const byte *p;
    if(!h->f)p=e->memory;
    else if(h->recent&&e->offset>=h->journal_start&&h->end-e->offset<=RECENT_BYTES&&
            e->offset%RECENT_BYTES+e->size<=RECENT_BYTES){
        p=h->recent+e->offset%RECENT_BYTES;
    }else{
        /* Neighboring tiles usually share one transaction. */
        if(e->offset<h->read_start||e->offset+e->size>h->read_start+h->read.n){
            unsigned size=e->size>PREFETCH?e->size:PREFETCH;
            if(size>h->end-e->offset)size=(unsigned)(h->end-e->offset);
            if(size<e->size)return -1;
            if(h->read.cap<size){
                byte *buf=realloc(h->read.data,size);
                if(!buf)return -1;
                h->read.data=buf;h->read.cap=size;
            }
            h->read.n=0;
            if(fseeko(h->f,e->offset,SEEK_SET)||fread(h->read.data,1,size,h->f)!=size)return -1;
            h->read_start=e->offset;h->read.n=size;
        }
        p=h->read.data+(size_t)(e->offset-h->read_start);
        if(ps_tile_digest(p,e->size)!=e->digest)return -1;
    }
    return *p==kind&&decode(p,p+e->size,v)==p+e->size?1:-1;
}

unsigned n_scars(ps_h *h){return h->scars;}

int n_stage(ps_h *h,unsigned kind,const n_value *v)
{
    if(kind==N_REDO&&lookup(h,row_key(N_REDO,1))->size)return 0;
    return h->writable&&!h->failed&&kind>=N_SCAR&&encode(&h->pending,kind,v)&&h->pending.n<=JMAX;
}
void n_cancel(ps_h *h){h->pending.n=0;}
int n_commit(ps_h *h)
{
    int ok=!h->pending.n||index_rows(h,h->pending.data,h->pending.n,h->end+JHEAD,0,1);
    n_cancel(h);
    return ok;
}
int n_put(ps_h *h,unsigned kind,const n_value *v)
{
    if(h->pending.n)return 0;
    if(n_stage(h,kind,v))return n_commit(h);
    n_cancel(h);
    return 0;
}
static int replay_rows(ps_h *h,const byte *payload,unsigned len,uint64_t offset)
{
    return index_rows(h,payload,len,offset,0,0);
}

static int create_image(ps_h *h,int blank,const n_value *medium)
{
    n_value geometry[]={N_U(1),N_U(3),N_U(h->cylinders),N_U(h->heads)};
    n_value origin[]={N_U(1),N_U(blank)};
    Buffer *m=&h->pending;
    if(!encode(m,N_GEOMETRY,geometry)||!encode(m,N_ORIGIN,origin)||
       (medium&&!encode(m,N_MEDIUM,medium)))return 0;
    h->flags=medium?MEDIA:0;
    if(medium){
        h->spt=(unsigned)medium[4].u;
        h->params=(h_params){(unsigned)medium[2].u,h->spt,(unsigned)medium[7].u,0};
    }
    if(!index_rows(h,m->data,m->n,HEADER,1,0))return 0;
    h->blank=blank;
    if(!h->f){n_cancel(h);return 1;}
    h->dir=calloc(h->bands,ENTRY);
    if(!h->dir)return 0;
    h->end=HEADER+m->n+(uint64_t)h->bands*ENTRY;
    for(unsigned b=0;b<h->bands;b++)wide(h->dir+ENTRY*b,h->end);
    byte head[HEADER]={0};
    memcpy(head,"86BH\1\0\200\0",8);
    wr(head+8,h->flags);wr(head+12,h->cylinders);wr(head+16,h->heads);
    wr(head+20,h->spt);wr(head+24,h->params.code);wr(head+28,m->n);
    wr(head+32,ps_tile_digest(m->data,m->n));wr(head+36,ps_tile_digest(h->dir,h->bands*ENTRY));
    wide(head+40,h->end);wr(head+56,h->params.seed);
    /* Bind every journal frame to this creation, including blank platters. */
    struct timespec now={0};
    timespec_get(&now,TIME_UTC);
    wide(head+64,(uint64_t)now.tv_sec);wr(head+72,(uint32_t)now.tv_nsec);
    wr(head+76,ps_tile_digest((const byte *)h->path,(unsigned)strlen(h->path)));
    memcpy(h->identity,head+64,16);
    wr(head+124,ps_tile_digest(head,124));
    if(fseeko(h->f,0,SEEK_SET)||fwrite(head,1,HEADER,h->f)!=HEADER||
       fwrite(m->data,1,m->n,h->f)!=m->n||fwrite(h->dir,ENTRY,h->bands,h->f)!=h->bands||
       !sync_file(h->f))return 0;
    n_cancel(h);
    return 1;
}

void n_close(ps_h *h)
{
    if(!h)return;
    if(h->f){
        if(h->dirty)sync_file(h->f);
        fclose(h->f);
    }
    else for(size_t i=0;i<h->capacity;i++)free(h->index[i].memory);
    free(h->recent);free(h->index);free(h->pending.data);free(h->read.data);free(h->cache);
    free(h->dir);free(h->path);free(h);
}

int h_path(const char *s)
{
    size_t n=s?strlen(s):0;
    return n>=4&&s[n-4]=='.'&&s[n-3]=='8'&&s[n-2]=='6'&&tolower((unsigned char)s[n-1])=='h';
}

ps_h *n_open(const char *path,int ro,int existing,unsigned cylinders,unsigned heads,
             int blank,const n_value *medium)
{
    ps_h *h=calloc(1,sizeof *h);
    byte head[HEADER],*meta=NULL;
    if(!h)return NULL;
    h->standalone=h_path(path);
    h->writable=!ro;h->current=UINT32_MAX;
    if(path){
        size_t len=strlen(path);
        h->path=malloc(len+1);
        char *delta=malloc(len+7);
        if(!h->path||!delta){free(delta);goto fail;}
        memcpy(h->path,path,len+1);
        memcpy(delta,path,len);memcpy(delta+len,".delta",7);
        /* A legacy SQLite overlay may contain newer data than the base. */
        errno=0;
        FILE *probe=h_file(delta,"rb");
        int error=errno;
        free(delta);
        if(probe){fclose(probe);goto fail;}
        if(error!=ENOENT)goto fail;
        h->f=h_file(path,ro?"rb":"r+b");
        if(!h->f&&!ro&&!existing&&errno==ENOENT&&!h_path(path)){
            FILE *newfile=h_file(path,"wbx");
            if(!newfile)goto fail;
            fclose(newfile);
            h->f=h_file(path,"r+b");
        }
        if(!h->f||fseeko(h->f,0,SEEK_END)||ftello(h->f)<0)goto fail;
    }
    uint64_t length=h->f?(uint64_t)ftello(h->f):0;
    if(!length){
        if(existing||ro||h_path(path)||!cylinders||cylinders>65536||!heads||heads>256)goto fail;
        h->cylinders=cylinders;h->heads=heads;h->bands=cylinders*heads;
        if(!create_image(h,blank,medium))goto fail;
        return h;
    }
    meta=read_directory(h,head,length);
    if(!meta)goto fail;
    h->cylinders=u32(head+12);h->heads=u32(head+16);
    if((cylinders&&cylinders!=h->cylinders)||(heads&&heads!=h->heads)||
       !index_rows(h,meta,u32(head+28),HEADER,1,0))goto fail;
    free(meta);meta=NULL;
    n_value v[11];
    if(n_get(h,N_GEOMETRY,1,v)!=1||((h->flags&MEDIA)&&n_get(h,N_MEDIUM,1,v)!=1))goto fail;
    int origin=n_get(h,N_ORIGIN,1,v);
    if(origin<0)goto fail;
    h->blank=origin?(int)v[1].u:0;
    if(!unpack_journal(h,length,replay_rows))goto fail;
    return h;
fail:
    free(meta);n_close(h);return NULL;
}

int n_attach(ps_h *h,const char *path,int ro,unsigned cylinders,unsigned heads,int *blank)
{
    if(!h||h->attached||(!ro&&!h->writable)||h->cylinders!=cylinders||h->heads!=heads||
       (path?(!h->path||strcmp(path,h->path)):h->path!=NULL))return 0;
    if(!h->blank&&*blank&&!(h->flags&(COMPLETE|IMAGE))&&h->tiles)return 0;
    *blank=h->blank;
    h->attached=1;
    return 1;
}
void n_detach(ps_h *h){h->attached=0;}

int h_mirror(ps_h *h,const uint8_t *token,unsigned n)
{
    if(!h_embedded(h))return 1;
    if(n<516||(n-4)%512)return 0;
    unsigned first=u32(token),count=(n-4)/512;
    if((uint64_t)first+count>(uint64_t)h->spt*h->bands)return 0;
    for(unsigned i=0;i<count;i++){
        const byte *p=token+4+512*i;
        n_value row[]={N_U(first+i),N_B(p,512),N_U(ps_tile_digest(p,512))};
        if(!n_stage(h,N_SECTOR,row))return 0;
    }
    return 1;
}
int h_import(ps_h *h,unsigned band,unsigned spt,uint8_t *dst)
{
    if(!h_embedded(h)||band>=h->bands||spt!=h->spt)return 0;
    byte *d=h->dir+band*ENTRY;
    if(!frame(h->f,u64(d)+u32(d+8),u32(d+16),u32(d+20),dst,512*spt))return 0;
    for(unsigned j=0;j<spt;j++){
        n_value row[3];
        int rc=n_get(h,N_SECTOR,band*spt+j,row);
        if(rc<0)return 0;
        if(rc)memcpy(dst+j*512,row[1].data,512);
    }
    return 1;
}

int n_tile(ps_h *h,unsigned band,unsigned tile,uint32_t *passes,ps_domain *v)
{
    n_value row[5];
    if(n_get(h,N_TILE,band*64+tile,row)!=1)return -1;
    *passes=(uint32_t)row[2].u;
    return decode_journal_tile(tile,row[4].data,row[4].len,v);
}

/* A journal-only track can be read one tile at a time. Packed base
 * frames must be decoded as a unit before the overlay can be applied. */
int n_lazy_mask(ps_h *h,unsigned band,uint64_t *mask)
{
    if(h->dir&&u32(h->dir+ENTRY*band+8))return 0;
    *mask=0;
    if(h->tiles)for(unsigned j=0;j<64;j++)
        if(lookup(h,row_key(N_TILE,band*64+j))->size)*mask|=UINT64_C(1)<<j;
    return 1;
}

int n_read(ps_h *h,unsigned band,h_track *t,ps_domain *v,ps_domain *scratch)
{
    if(band>=h->bands||(h->dir&&!read_base(h,band)))return 0;
    *t=h->track;t->n=0;
    unsigned i=0;
    for(unsigned j=0;j<64;j++){
        unsigned start=i;
        while(i<h->track.n&&h->cache[i].at<(j+1)*TILE)i++;
        n_value row[5];
        int rc=n_get(h,N_TILE,band*64+j,row);
        if(rc<0)return 0;
        if(rc){
            int n=decode_journal_tile(j,row[4].data,row[4].len,scratch);
            if(n<0||t->n+(unsigned)n>PS_DOMAIN_LIMIT)return 0;
            memcpy(v+t->n,scratch,n*sizeof *v);t->n+=n;
            t->passes[j]=(uint32_t)row[2].u;t->mask|=UINT64_C(1)<<j;
        }else if(i>start){
            if(t->n+i-start>PS_DOMAIN_LIMIT)return 0;
            memcpy(v+t->n,h->cache+start,(i-start)*sizeof *v);t->n+=i-start;
        }
    }
    return 1;
}
