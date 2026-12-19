/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86H v1. A fixed directory of immutable, independent track frames,
 * followed by native append-only transactions in this same file.
 * No SQL text, schemas or native structs are deserialized from the image. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif
#include "ps_86h.h"
#include "ps_hcodec.h"
#include "ps_tile.h"
#include "ps_schema.h"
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
struct ps_h {
    FILE *f;
    const byte *map;
    size_t mapped;
    sqlite3 *db;
    byte *dir;
    unsigned bands,spt,flags;
    h_params params;
    ps_domain *cache;
    unsigned current;
    h_track track;
    Buffer pending;
    uint64_t end;
    byte identity[16];
    char *path;
    int native,writable,torn,failed,attached;
};
int h_path(const char *s){
    size_t n=s?strlen(s):0;
    return n>=4&&s[n-4]=='.'&&s[n-3]=='8'&&s[n-2]=='6'&&tolower((unsigned char)s[n-1])=='h';
}
FILE *h_file(const char *path,const char *mode){
#ifdef _WIN32
    int len=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,NULL,0);
    wchar_t *w=len?malloc(sizeof *w*len):NULL;
    FILE *f=NULL;
    if(w&&MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,w,len))
        f=!strcmp(mode,"r+b")?_wfsopen(w,L"r+b",_SH_DENYWR):
            _wfopen(w,!strcmp(mode,"rb")?L"rb":L"wbx");
    int err=errno;free(w);errno=err;return f;
#else
    FILE *f=fopen(path,mode);
    if(f&&!strcmp(mode,"r+b")&&flock(fileno(f),LOCK_EX|LOCK_NB)){fclose(f);return NULL;}
    return f;
#endif
}
static uint32_t u32(const byte *p){
    return p[0]|(p[1]<<8)|(p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint64_t u64(const byte *p){return u32(p)|((uint64_t)u32(p+4)<<32);}
static void wr(byte *p,uint32_t x){for(int i=0;i<4;i++)p[i]=(byte)(x>>(8*i));}
static void wide(byte *p,uint64_t x){wr(p,(uint32_t)x);wr(p+4,(uint32_t)(x>>32));}
static int sql(sqlite3 *d,const char *s){return sqlite3_exec(d,s,NULL,NULL,NULL)==SQLITE_OK;}
static int prep(sqlite3 *d,sqlite3_stmt **q,const char *s){
    return sqlite3_prepare_v2(d,s,-1,q,NULL)==SQLITE_OK;
}
static int val(sqlite3 *d,const char *s){
    sqlite3_stmt *q=NULL;int v=-1;
    if(prep(d,&q,s)&&sqlite3_step(q)==SQLITE_ROW)v=sqlite3_column_int(q,0);
    sqlite3_finalize(q);return v;
}
static int add(Buffer *b,const void *p,unsigned n){
    if(n>META_MAX-b->n)return 0;
    if(b->n+n>b->cap){
        b->cap=(b->n+n)*2;
        byte *tmp=realloc(b->data,b->cap);
        if(!tmp)return 0;
        b->data=tmp;
    }
    if(n)memcpy(b->data+b->n,p,n);
    b->n+=n;return 1;
}
static const char *names[]={"ring_meta","ring_origin","ring_scars","ring_redo","medium","recording","coating","h_sectors","ring_tiles"};
static const int fields[]={4,2,7,3,11,20,4,3,5,1,1};
static int metadata(sqlite3 *db,Buffer *b,int media){
    for(int k=0;k<(media?7:4);k++){
        char text[100];sqlite3_stmt *q=NULL;
        snprintf(text,sizeof text,"SELECT * FROM %s",names[k]);
        if(!prep(db,&q,text))return 0;
        int ok=sqlite3_column_count(q)==fields[k],rc=0;
        while(ok&&(rc=sqlite3_step(q))==SQLITE_ROW){
            byte id=(byte)k;ok=add(b,&id,1);
            for(int j=0;ok&&j<fields[k];j++){
                byte type=sqlite3_column_type(q,j),tmp[8];
                if(!add(b,&type,1)){ok=0;break;}
                if(type==SQLITE_INTEGER||type==SQLITE_FLOAT){
                    uint64_t x;
                    if(type==SQLITE_FLOAT){double d=sqlite3_column_double(q,j);memcpy(&x,&d,8);}
                    else x=(k==0&&j==1)?3:(uint64_t)sqlite3_column_int64(q,j);
                    wide(tmp,x);ok=add(b,tmp,8);
                }else if(type!=SQLITE_NULL){
                    const void *p=sqlite3_column_blob(q,j);
                    unsigned n=sqlite3_column_bytes(q,j);
                    wr(tmp,n);ok=(p||!n)&&add(b,tmp,4)&&add(b,p,n);
                }
            }
        }
        sqlite3_finalize(q);if(!ok||rc!=SQLITE_DONE)return 0;
    }
    return b->n!=0;
}
static int rows(sqlite3 *db,const byte *p,unsigned n,unsigned flags,ps_h *journal,uint64_t offset){
    const byte *start=p;
    const byte *end=p+n;
    sqlite3_stmt *stmts[11]={0};int ok=0;
    while(p<end){
        unsigned k=*p++;
        if(journal){
            if(k<2||k>10||(!(flags&MEDIA)&&((k>=4&&k<=6)||k==10))||
               (k==7&&!(flags&IMAGE)))goto done;
        }else if(k>=((flags&MEDIA)?7u:4u))goto done;
        if(!stmts[k]){
            char text[120];
            if(k>=9)snprintf(text,sizeof text,"DELETE FROM %s WHERE %s=?",k==9?"ring_redo":"coating",k==9?"id":"lba");
            else{
                int i=snprintf(text,sizeof text,"INSERT %sINTO %s VALUES(",journal?"OR REPLACE ":"",names[k]);
                for(int j=0;j<fields[k];j++){text[i++]='?';text[i++]=j+1==fields[k]?')':',';}
                text[i]=0;
            }
            if(!prep(db,&stmts[k],text))goto done;
        }
        sqlite3_stmt *q=stmts[k];
        for(int j=1;j<=fields[k];j++){
            if(p==end)goto done;
            int type=*p++,rc;
            if(k==8&&type!=(j==5?SQLITE_BLOB:SQLITE_INTEGER))goto done;
            if(type==SQLITE_NULL)rc=sqlite3_bind_null(q,j);
            else if(type==SQLITE_INTEGER||type==SQLITE_FLOAT){
                if(end-p<8)goto done;
                uint64_t x=u64(p);p+=8;
                if(k==8&&((j==1&&x>=journal->bands)||(j==2&&x>=64)||x>UINT32_MAX))goto done;
                if(type==SQLITE_INTEGER)rc=sqlite3_bind_int64(q,j,(sqlite3_int64)x);
                else{double d;memcpy(&d,&x,8);rc=sqlite3_bind_double(q,j,d);}
            }else if(type==SQLITE_TEXT||type==SQLITE_BLOB){
                if(end-p<4)goto done;
                unsigned len=u32(p);p+=4;
                if(len>end-p)goto done;
                if(k==8){
                    if(!len||len>PS_TILE_CAPACITY)goto done;
                    rc=sqlite3_bind_int64(q,j,(sqlite3_int64)(offset+(p-start)));
                }else rc=type==SQLITE_TEXT?sqlite3_bind_text(q,j,(const char*)p,len,SQLITE_STATIC):
                                      sqlite3_bind_blob(q,j,p,len,SQLITE_STATIC);
                p+=len;
            }else goto done;
            if(rc!=SQLITE_OK)goto done;
        }
        if(sqlite3_step(q)!=SQLITE_DONE)goto done;
        sqlite3_reset(q);
    }
    ok=1;
done:
    for(int i=0;i<11;i++)sqlite3_finalize(stmts[i]);
    return ok;
}
static int install(sqlite3 *db,const byte *p,unsigned n,unsigned flags){
    return sql(db,(flags&MEDIA)?PS_MEDIA_SCHEMA:"PRAGMA application_id=1347634738;")&&
           sql(db,PS_RING_SCHEMA)&&rows(db,p,n,flags,NULL,0);
}
void h_close(ps_h *h){
    if(h&&h->map){
#ifdef _WIN32
        UnmapViewOfFile(h->map);
#elif defined(MAP_PRIVATE)
        munmap((void *)h->map,h->mapped);
#endif
    }
    if(h){if(h->f)fclose(h->f);sqlite3_free(h->path);free(h->pending.data);free(h->cache);free(h->dir);free(h);}
}
static void map_base(ps_h *h,uint64_t len){
    if(len>SIZE_MAX)return;
    h->mapped=(size_t)len;
#ifdef _WIN32
    HANDLE m=CreateFileMappingW((HANDLE)_get_osfhandle(_fileno(h->f)),NULL,PAGE_READONLY,0,0,NULL);
    if(m){h->map=MapViewOfFile(m,FILE_MAP_READ,0,0,0);CloseHandle(m);}
#elif defined(MAP_PRIVATE)
    void *p=mmap(NULL,h->mapped,PROT_READ,MAP_PRIVATE,fileno(h->f),0);
    if(p!=MAP_FAILED)h->map=p;
#endif
}
int h_standalone(ps_h *h){return h&&(h->flags&(COMPLETE|IMAGE));}
int h_legacy(ps_h *h){return h&&!h->native;}
int h_incomplete(ps_h *h){return h&&h->torn;}
unsigned h_length(ps_h *h,unsigned band){return h&&band<h->bands?u32(h->dir+band*ENTRY+8):0;}
static int check_meta(sqlite3 *d,const byte *head){
    return val(d,"SELECT version FROM ring_meta WHERE id=1")==3&&
        val(d,"SELECT cylinders FROM ring_meta WHERE id=1")== (int)u32(head+12)&&
        val(d,"SELECT heads FROM ring_meta WHERE id=1")== (int)u32(head+16)&&
        (!(u32(head+8)&MEDIA)||(val(d,"SELECT spt FROM medium WHERE id=1")== (int)u32(head+20)&&
          val(d,"SELECT code FROM medium WHERE id=1")== (int)u32(head+24)));
}
/* Native journal. The memory database is a disposable index. No SQL,
 * pager frames, host structs or absolute paths are written to the file.
 * Tile data stays on disk. A live index entry is its payload offset. */
enum { JHEAD=36, JTAIL=12, JMAX=16*1024*1024 };
static int unpack_journal(ps_h *h,sqlite3 *db,uint64_t length){
    while(h->end<length){
        byte header[JHEAD],footer[JTAIL];
        uint64_t room=length-h->end;
        if(fseeko(h->f,h->end,SEEK_SET))return 0;
        size_t want=room<JHEAD?(size_t)room:JHEAD;
        if(fread(header,1,want,h->f)!=want||memcmp(header,"86HJ",want<4?want:4))return 0;
        if(want<JHEAD){h->torn=1;break;}
        unsigned len=u32(header+28);
        if(memcmp(header+4,h->identity,16)||u64(header+20)!=h->end||
            !len||len>JMAX||u32(header+32)!=ps_tile_digest(header,32))return 0;
        if(room<JHEAD+len+JTAIL){h->torn=1;break;}
        byte *payload=malloc(len);
        if(!payload)return 0;
        int ok=fread(payload,1,len,h->f)==len&&fread(footer,1,JTAIL,h->f)==JTAIL&&
            !memcmp(footer,"86HC",4)&&u32(footer+4)==len&&
            u32(footer+8)==ps_tile_digest(payload,len)&&
            rows(db,payload,len,h->flags,h,h->end+JHEAD);
        free(payload);
        if(!ok)return 0;
        h->end+=JHEAD+len+JTAIL;
    }
    return 1;
}
static void discard_tx(void *user){
    ps_h *h=user;h->pending.n=0;
}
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
/* The commit hook performs only file I/O. A failed append vetoes the
 * memory transaction, including write counts, controller redo and LBAs. */
static int commit_tx(void *user){
    ps_h *h=user;
    unsigned n=h->pending.n;
    if(!n)return 0;
    if(h->failed||n>JMAX)return 1;
    byte header[JHEAD],footer[JTAIL];
    memcpy(header,"86HJ",4);memcpy(header+4,h->identity,16);wide(header+20,h->end);
    wr(header+28,n);wr(header+32,ps_tile_digest(header,32));
    memcpy(footer,"86HC",4);wr(footer+4,n);wr(footer+8,ps_tile_digest(h->pending.data,n));
    if((h->torn&&!trim_tail(h))||fseeko(h->f,h->end,SEEK_SET)||
       fwrite(header,1,JHEAD,h->f)!=JHEAD||fwrite(h->pending.data,1,n,h->f)!=n||
       fwrite(footer,1,JTAIL,h->f)!=JTAIL||!sync_file(h->f)){
        h->failed=1;
        clearerr(h->f);
        if(trim_tail(h))sync_file(h->f);
        return 1;
    }
    h->torn=0;h->end+=JHEAD+n+JTAIL;h->pending.n=0;
    return 0;
}
/* Same type tags as base metadata. IDs 7/8 are compatibility sectors
 * and angular tiles, 9/10 remove redo and coating rows respectively. */
static void stage_row(sqlite3_context *ctx,int argc,sqlite3_value **argv){
    ps_h *h=sqlite3_user_data(ctx);
    Buffer *b=&h->pending;
    int k=argc?sqlite3_value_int(argv[0]):-1;
    unsigned before=b->n;
    byte id=(byte)k;
    if(h->failed||k<2||k>10||argc!=fields[k]+1||!add(b,&id,1))goto fail;
    for(int j=1;j<argc;j++){
        byte type=(byte)sqlite3_value_type(argv[j]),tmp[8];
        if(!add(b,&type,1))goto fail;
        if(type==SQLITE_INTEGER||type==SQLITE_FLOAT){
            uint64_t x;
            if(type==SQLITE_FLOAT){double d=sqlite3_value_double(argv[j]);memcpy(&x,&d,8);}
            else x=(uint64_t)sqlite3_value_int64(argv[j]);
            wide(tmp,x);if(!add(b,tmp,8))goto fail;
        }else if(type!=SQLITE_NULL){
            const void *p=sqlite3_value_blob(argv[j]);
            unsigned n=sqlite3_value_bytes(argv[j]);wr(tmp,n);
            if((!p&&n)||!add(b,tmp,4))goto fail;
            if(k==8)sqlite3_result_int64(ctx,(sqlite3_int64)(h->end+JHEAD+b->n));
            if(!add(b,p,n))goto fail;
        }
    }
    if(b->n<=JMAX)return;
fail:
    b->n=before;
    sqlite3_result_error(ctx,"Cannot stage 86H changes",-1);
}
static int watch(ps_h *h,sqlite3 *db){
    if(sqlite3_create_function(db,"ps86h_row",-1,SQLITE_UTF8|SQLITE_INNOCUOUS,h,stage_row,NULL,NULL)!=SQLITE_OK)return 0;
    if(!sql(db,
        "CREATE TEMP TRIGGER jscar AFTER INSERT ON ring_scars BEGIN SELECT ps86h_row(2,new.c0,new.c1,new.h0,new.h1,new.at,new.span,new.depth);END;"
        "CREATE TEMP TRIGGER jredo AFTER INSERT ON ring_redo BEGIN SELECT ps86h_row(3,new.id,new.hash,new.token);END;"
        "CREATE TEMP TRIGGER jack AFTER DELETE ON ring_redo BEGIN SELECT ps86h_row(9,old.id);END;"
        "CREATE TEMP TRIGGER jsector AFTER INSERT ON h_sectors BEGIN SELECT ps86h_row(7,new.lba,new.data,new.hash);END;"))return 0;
    if((h->flags&MEDIA)&&!sql(db,
        "CREATE TEMP TRIGGER jage AFTER UPDATE ON medium BEGIN SELECT ps86h_row(4,new.id,new.profile,new.code,new.heads,new.spt,new.tracks,new.flags,new.seed,new.wear,new.epoch,new.extra);END;"
        "CREATE TEMP TRIGGER jrecord AFTER INSERT ON recording BEGIN SELECT ps86h_row(5,new.lba,new.fingerprint,new.digest,new.born,new.rpm,new.radius,new.current,new.spacing,new.offset,new.clock,new.nominal,new.rise,new.hc,new.precomp,new.pw50,new.age,new.center,new.width,new.depth,new.stimulus);END;"
        "CREATE TEMP TRIGGER jcoat AFTER INSERT ON coating BEGIN SELECT ps86h_row(6,new.lba,new.center,new.width,new.depth);END;"
        "CREATE TEMP TRIGGER jclear AFTER DELETE ON coating BEGIN SELECT ps86h_row(10,old.lba);END;"))return 0;
    sqlite3_rollback_hook(db,discard_tx,h);
    sqlite3_commit_hook(db,commit_tx,h);
    return 1;
}
int h_borrow(ps_h *h,const char *path,int ro,sqlite3 **db){
    if(!h||!path||!h->path||strcmp(h->path,path)||h->attached||(!ro&&!h->writable))return 0;
    h->attached=1;*db=h->db;return 1;
}
void h_release(ps_h *h){if(h)h->attached=0;}
static const byte *journal_tile(ps_h *h,sqlite3_int64 position,unsigned *len,byte **allocated){
    byte size[4];
    if(position<4||(uint64_t)position>=h->end)return NULL;
    if(h->map){
        *len=u32(h->map+position-4);
        if(!*len||*len>PS_TILE_CAPACITY||*len>h->mapped-(uint64_t)position)return NULL;
        return h->map+position;
    }
    if(fseeko(h->f,position-4,SEEK_SET)||fread(size,1,4,h->f)!=4)return NULL;
    *len=u32(size);
    if(!*len||*len>PS_TILE_CAPACITY||*len>h->end-(uint64_t)position)return NULL;
    *allocated=malloc(*len);
    return *allocated&&fread(*allocated,1,*len,h->f)==*len?*allocated:NULL;
}
int h_open(const char *path,int flags,sqlite3 **db,ps_h **base){
    if(base)*base=NULL;
    if(!h_path(path))return sqlite3_open_v2(path,db,flags,NULL)==SQLITE_OK;
    ps_h *h=calloc(1,sizeof *h);
    byte head[HEADER],*meta=NULL;
    int ro=flags&SQLITE_OPEN_READONLY,ok=0;
    char *delta=sqlite3_mprintf("%s.delta",path);
    sqlite3_stmt *q=NULL;
    *db=NULL;
    if(!delta||!h||(!ro&&!base)||!(h->f=h_file(path,ro?"rb":"r+b"))||fread(head,1,HEADER,h->f)!=HEADER||
       memcmp(head,"86BH\1\0\200\0",8)||u32(head+124)!=ps_tile_digest(head,124))goto done;
    unsigned cyl=u32(head+12),heads=u32(head+16),size=u32(head+28);
    h->spt=u32(head+20);h->flags=u32(head+8);h->current=UINT32_MAX;
    h->params=(h_params){u32(head+24),h->spt,u32(head+56),0};
    if(!cyl||cyl>65536||!heads||heads>256||size>META_MAX||!size||h->flags>7||
       h->spt>64||((h->flags&IMAGE)&&!h->spt))goto done;
    h->bands=cyl*heads;
    uint64_t off=HEADER+size+ENTRY*h->bands;
    if(fseeko(h->f,0,SEEK_END)||ftello(h->f)<0)goto done;
    uint64_t length=ftello(h->f);
    h->end=u64(head+40);
    memcpy(h->identity,head+64,16);h->path=sqlite3_mprintf("%s",path);
    if(!h->path||h->end<off||length<h->end||fseeko(h->f,HEADER,SEEK_SET))goto done;
    meta=malloc(size);h->dir=malloc(ENTRY*h->bands);
    if(!meta||!h->dir||fread(meta,1,size,h->f)!=size||fread(h->dir,ENTRY,h->bands,h->f)!=h->bands||
        ps_tile_digest(meta,size)!=u32(head+32)||ps_tile_digest(h->dir,ENTRY*h->bands)!=u32(head+36))goto done;
    for(unsigned b=0;b<h->bands;b++){
        const byte *d=h->dir+ENTRY*b;
        unsigned len=u32(d+8),img=u32(d+16);
        if(!!img!=!!(h->flags&IMAGE)||img>65536||len>TRACK+ZSTD_compressBound(H_RAW_MAX)||
           (len&&len<=TRACK)||(!len&&(h->flags&COMPLETE))||u64(d)!=off)goto done;
        off+=len+img;
    }
    if(off!=h->end)goto done;
    errno=0;
    FILE *probe=h_file(delta,"rb");
    if(!probe&&errno!=ENOENT)goto done;
    h->native=!probe;
    if(probe){
        fclose(probe);
        /* Never create two competing histories. A legacy pair can
         * be read or repacked to a different file, never modified. */
        if(!ro||length!=h->end)goto done;
    }
    if(sqlite3_open_v2(h->native?":memory:":delta,db,h->native?SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE:SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK)goto done;
    sqlite3 *d=*db;sqlite3_busy_timeout(d,500);
    if(!sql(d,"PRAGMA trusted_schema=OFF;"))goto done;
    if(h->native){
        if(!sql(d,"PRAGMA temp_store=MEMORY;BEGIN")||!install(d,meta,size,h->flags)||
           !sql(d,"CREATE TABLE h_sectors(lba INTEGER PRIMARY KEY,data BLOB,hash INTEGER)")||
           !unpack_journal(h,d,length)||!sql(d,"COMMIT")||!check_meta(d,head))goto done;
        if(!ro){
            if(!watch(h,d))goto done;
            h->writable=1;
        }
    }else{
        if(!prep(d,&q,"SELECT id FROM h_base")||sqlite3_step(q)!=SQLITE_ROW||sqlite3_column_bytes(q,0)!=HEADER||
           !sqlite3_column_blob(q,0)||memcmp(sqlite3_column_blob(q,0),head,HEADER)||!check_meta(d,head))goto done;
    }
    if(ro&&!sql(d,"PRAGMA query_only=ON"))goto done;
    if(base){if(ro&&!h->torn)map_base(h,length);h->db=d;*base=h;h=NULL;}
    ok=1;
done:
    sqlite3_finalize(q);sqlite3_free(delta);free(meta);h_close(h);
    if(!ok){sqlite3_close(*db);*db=NULL;}
    return ok;
}
static int frame(FILE *f,uint64_t offset,unsigned len,unsigned digest,byte *dst,unsigned bytes){
    byte *src=malloc(len);
    int ok=src&&!fseeko(f,offset,SEEK_SET)&&fread(src,1,len,f)==len&&
        ps_tile_digest(src,len)==digest&&ZSTD_decompress(dst,bytes,src,len)==bytes;
    free(src);return ok;
}
int h_embedded(ps_h *h){return h&&!!(h->flags&IMAGE);}
/* Part of the same transaction as the changed flux tiles and redo token. */
int h_mirror(ps_h *h,const uint8_t *token,unsigned n){
    if(!h_embedded(h))return 1;
    if(n<516||(n-4)%512)return 0;
    unsigned first=u32(token),count=(n-4)/512;
    if((uint64_t)first+count>(uint64_t)h->spt*h->bands)return 0;
    sqlite3_stmt *q=NULL;
    if(!prep(h->db,&q,"INSERT OR REPLACE INTO h_sectors VALUES(?,?,?)"))return 0;
    int ok=1;
    for(unsigned i=0;i<count&&ok;i++){
        const byte *p=token+4+512*i;
        ok=sqlite3_bind_int64(q,1,first+i)==SQLITE_OK&&
           sqlite3_bind_blob(q,2,p,512,SQLITE_STATIC)==SQLITE_OK&&
           sqlite3_bind_int64(q,3,ps_tile_digest(p,512))==SQLITE_OK&&sqlite3_step(q)==SQLITE_DONE;
        sqlite3_reset(q);
    }
    sqlite3_finalize(q);return ok;
}
int h_import(ps_h *h,unsigned band,unsigned spt,uint8_t *dst){
    if(!h||!(h->flags&IMAGE)||band>=h->bands||spt!=h->spt)return 0;
    byte *d=h->dir+band*ENTRY;
    if(!frame(h->f,u64(d)+u32(d+8),u32(d+16),u32(d+20),dst,512*spt))return 0;
    sqlite3_stmt *q=NULL;
    if(!prep(h->db,&q,"SELECT lba,data,hash FROM h_sectors WHERE lba>=? AND lba<?"))return 0;
    sqlite3_bind_int64(q,1,band*spt);sqlite3_bind_int64(q,2,(band+1)*spt);
    int rc;
    while((rc=sqlite3_step(q))==SQLITE_ROW){
        unsigned slot=(unsigned)sqlite3_column_int64(q,0)-band*spt;
        const byte *p=sqlite3_column_blob(q,1);
        if(slot>=spt||sqlite3_column_bytes(q,1)!=512||!p||
           ps_tile_digest(p,512)!=sqlite3_column_int64(q,2))break;
        memcpy(dst+slot*512,p,512);
    }
    sqlite3_finalize(q);return rc==SQLITE_DONE;
}
static int read_base(ps_h *h,unsigned band){
    if(band>=h->bands)return 0;
    if(h->current==band)return 1;
    h->current=UINT32_MAX;
    byte *d=h->dir+band*ENTRY;
    unsigned len=u32(d+8);
    h_track *t=&h->track;memset(t,0,sizeof *t);
    if(!len){h->current=band;return 1;}
    byte *tmp=NULL,*raw=NULL;
    const byte *buf;
    int ok=0;
    if(h->map)buf=h->map+u64(d);
    else{
        tmp=malloc(len);
        if(!tmp||fseeko(h->f,u64(d),SEEK_SET)||fread(tmp,1,len,h->f)!=len)goto done;
        buf=tmp;
    }
    if(ps_tile_digest(buf,len)!=u32(d+12)||memcmp(buf,"TRK1",4)||u32(buf+4)!=band)goto done;
    unsigned n=u32(buf+16),size=u32(buf+20);
    t->mask=u64(buf+8);t->n=n;
    if(!t->mask||((h->flags&COMPLETE)&&t->mask!=UINT64_MAX)||n>PS_DOMAIN_LIMIT||!size||size>H_RAW_MAX)goto done;
    for(unsigned i=0;i<64;i++)t->passes[i]=u32(buf+32+i*4);
    if(!h->cache)h->cache=malloc(sizeof(ps_domain)*PS_DOMAIN_LIMIT);
    raw=malloc(size>14*n?size:14*n);
    if(!h->cache||!raw||ZSTD_decompress(raw,size,buf+TRACK,len-TRACK)!=size||
       !h_decode(raw,size,h->cache,n))goto done;
    for(unsigned i=0;i<n;i++)if(!(t->mask&(UINT64_C(1)<<(h->cache[i].at/TILE))))goto done;
    ps_tile_encode(2,h->cache,n,raw);
    if(ps_tile_digest(raw,n*14)!=u32(buf+24))goto done;
    h->current=band;ok=1;
done:
    free(raw);free(tmp);return ok;
}
/* Use the physical predictor for dense tiles. The original packed v3
 * stream wins for short, noisy or unsupported regions. Tag 2 is private
 * to the 86H journal, never emitted to a PSFlux sidecar. */
unsigned h_tile_pack(ps_h *h,unsigned band,const ps_domain *v,unsigned n,byte *out,unsigned standard){
    if(n<256||n>4096||standard<64)return standard;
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
static int decode_journal_tile(unsigned tile,const byte *b,unsigned len,ps_domain *v){
    if(len<14||b[0]!=2)return ps_tile_decode(3,tile,b,len,v);
    unsigned n=u32(b+1),size=u32(b+5);
    if(n<256||n>4096||!size||size>8192+36*n)return -1;
    byte *buf=malloc(8192+36*n);
    int ok=buf&&ZSTD_decompress(buf,size,b+13,len-13)==size&&h_decode(buf,size,v,n)&&
           v[0].at/TILE==tile&&v[n-1].at/TILE==tile;
    if(ok){
        ps_tile_encode(2,v,n,buf);
        ok=ps_tile_digest(buf,14*n)==u32(b+9);
    }
    free(buf);return ok?(int)n:-1;
}
/* Merge complete replacement tiles, including explicit erasures. */
int h_read(ps_h *h,sqlite3 *db,unsigned version,unsigned band,h_track *t,ps_domain *v){
    sqlite3_stmt *q=NULL;
    if(h&&!read_base(h,band))return 0;
    *t=h?h->track:(h_track){0};t->n=0;
    if(!prep(db,&q,"SELECT tile,passes,crc,data FROM ring_tiles WHERE band=? ORDER BY tile"))return 0;
    sqlite3_bind_int(q,1,band);
    int rc=sqlite3_step(q),ok=0;
    ps_domain *tmp=NULL;
    if(rc==SQLITE_DONE&&h){*t=h->track;if(t->n)memcpy(v,h->cache,t->n*sizeof *v);ok=1;goto done;}
    unsigned i=0;
    for(unsigned j=0;j<64;j++){
        unsigned start=i;
        if(h)while(i<h->track.n&&h->cache[i].at<(j+1)*TILE)i++;
        if(rc==SQLITE_ROW&&sqlite3_column_int64(q,0)==j){
            sqlite3_int64 passes=sqlite3_column_int64(q,1);
            if(passes<0||passes>UINT32_MAX)goto done;
            /* Decode to independent scratch to bound malformed counts. */
            if(!tmp)tmp=malloc(PS_DOMAIN_LIMIT*sizeof *tmp);
            if(!tmp)goto done;
            byte *allocated=NULL;unsigned len=0;const byte *b=NULL;
            if(h&&h->native){
                if(sqlite3_column_type(q,3)!=SQLITE_INTEGER)goto done;
                b=journal_tile(h,sqlite3_column_int64(q,3),&len,&allocated);
                if(!b){free(allocated);goto done;}
            }else{
                if(sqlite3_column_type(q,3)!=SQLITE_BLOB)goto done;
                b=sqlite3_column_blob(q,3);len=sqlite3_column_bytes(q,3);
            }
            int n=-1;
            if((b||!len)&&ps_tile_digest(b,len)==sqlite3_column_int64(q,2))
                n=h&&h->native?decode_journal_tile(j,b,len,tmp):ps_tile_decode(version,j,b,len,tmp);
            free(allocated);
            if(n<0||t->n+(unsigned)n>PS_DOMAIN_LIMIT)goto done;
            memcpy(v+t->n,tmp,n*sizeof *v);t->n+=n;
            t->passes[j]=(uint32_t)passes;t->mask|=UINT64_C(1)<<j;
            rc=sqlite3_step(q);
        }else if(i>start){
            if(t->n+i-start>PS_DOMAIN_LIMIT)goto done;
            memcpy(v+t->n,h->cache+start,(i-start)*sizeof *v);t->n+=i-start;
        }
    }
    ok=rc==SQLITE_DONE;
done:
    sqlite3_finalize(q);free(tmp);return ok;
}
static int record(FILE *fp,byte *dir,h_params p,h_track *t,ps_domain *v,ps_domain *check,byte *buf,byte *raw){
    unsigned size=h_encode(p,v,t->n,raw);
    if(!size||!h_decode(raw,size,check,t->n))return 0;
    for(unsigned i=0;i<t->n;i++)if(check[i].at!=v[i].at||check[i].level!=v[i].level||
        check[i].width!=v[i].width||check[i].born!=v[i].born)return 0;
    size_t len=ZSTD_compress(buf+TRACK,ZSTD_compressBound(H_RAW_MAX),raw,size,3);
    if(ZSTD_isError(len))return 0;
    len+=TRACK;
    memset(buf,0,TRACK);memcpy(buf,"TRK1",4);
    wr(buf+4,p.band);wide(buf+8,t->mask);wr(buf+16,t->n);wr(buf+20,size);
    ps_tile_encode(2,v,t->n,raw);wr(buf+24,ps_tile_digest(raw,t->n*14));
    for(unsigned i=0;i<64;i++)wr(buf+32+i*4,t->passes[i]);
    wr(dir+8,(unsigned)len);wr(dir+12,ps_tile_digest(buf,(unsigned)len));
    return fwrite(buf,1,len,fp)==len;
}
static int valid_rows(sqlite3 *d,unsigned bands,int overlay){
    if(val(d,overlay?
       "SELECT count(*) FROM sqlite_master WHERE type!='index' AND (type!='table' OR name NOT IN "
       "('h_base','h_sectors','ring_meta','ring_tiles','ring_scars','ring_redo','ring_origin','medium','recording','coating'))":
       "SELECT count(*) FROM sqlite_master WHERE type!='index' AND (type!='table' OR name NOT IN "
       "('ring_meta','ring_tiles','ring_scars','ring_redo','ring_origin','medium','recording','coating'))")!=0)return 0;
    char s[256];snprintf(s,sizeof s,"SELECT count(*) FROM ring_tiles WHERE typeof(band)!='integer' OR "
        "band<0 OR band>=%u OR typeof(tile)!='integer' OR tile NOT BETWEEN 0 AND 63 OR "
        "typeof(passes)!='integer' OR typeof(crc)!='integer'",bands);
    return val(d,s)==0;
}
int h_export(FILE *fp,sqlite3 *db,ps_h *base,FILE *image){
    unsigned version=val(db,"SELECT version FROM ring_meta WHERE id=1"),
        c=val(db,"SELECT cylinders FROM ring_meta WHERE id=1"),
        h=val(db,"SELECT heads FROM ring_meta WHERE id=1"),bands=c*h;
    int app=val(db,"PRAGMA application_id");
    unsigned flags=(app==1347634737?MEDIA:0)|COMPLETE;
    h_params p={0};
    if((version!=2&&version!=3)||!c||c>65536||!h||h>256||
       (app!=1347634737&&app!=1347634738)||!valid_rows(db,bands,base!=NULL))return 0;
    if(flags&MEDIA){
        if(val(db,"PRAGMA user_version")!=1)return 0;
        p.code=val(db,"SELECT code FROM medium WHERE id=1");
        p.seed=val(db,"SELECT seed FROM medium WHERE id=1");
        p.spt=val(db,"SELECT spt FROM medium WHERE id=1");
        if(!p.spt||p.spt>64||val(db,"SELECT heads FROM medium WHERE id=1")!=(int)h||
           val(db,"SELECT tracks FROM medium WHERE id=1")!=(int)c)return 0;
    }
    if(image){
        if(!p.spt||fseeko(image,0,SEEK_END)||ftello(image)!=(int64_t)bands*p.spt*512||fseeko(image,0,SEEK_SET))return 0;
        flags|=IMAGE;
    }else if(base&&(base->flags&IMAGE))flags|=IMAGE;
    byte head[HEADER]={0},*dir=calloc(bands,ENTRY),*buf=malloc(TRACK+ZSTD_compressBound(H_RAW_MAX)),*raw=malloc(H_RAW_MAX);
    ps_domain *v=malloc(PS_DOMAIN_LIMIT*sizeof *v),*check=malloc(PS_DOMAIN_LIMIT*sizeof *check);
    Buffer m={0};int ok=0;
    uint64_t edges=0;
    if(!dir||!buf||!raw||!v||!check||!metadata(db,&m,flags&MEDIA)||
       fwrite(head,1,HEADER,fp)!=HEADER||fwrite(m.data,1,m.n,fp)!=m.n||fwrite(dir,ENTRY,bands,fp)!=bands)goto done;
    for(unsigned b=0;b<bands;b++){
        h_track t;p.band=b;
        byte *d=dir+b*ENTRY;
        if(!h_read(base,db,version,b,&t,v))goto done;
        wide(d,ftello(fp));
        if(t.mask!=UINT64_MAX)flags&=~COMPLETE;
        if(t.mask&&!record(fp,d,p,&t,v,check,buf,raw))goto done;
        edges+=t.n;
        if(flags&IMAGE){
            unsigned len=p.spt*512;
            if(image?fread(raw,1,len,image)!=len:!h_import(base,b,p.spt,raw))goto done;
            size_t bytes=ZSTD_compress(buf,65536,raw,len,3);
            if(ZSTD_isError(bytes)||fwrite(buf,1,bytes,fp)!=bytes)goto done;
            wr(d+16,(unsigned)bytes);wr(d+20,ps_tile_digest(buf,bytes));
        }
        if(!(b%256)){printf("Packed %u / %u tracks\n",b,bands);fflush(stdout);}
    }
    memcpy(head,"86BH\1\0\200\0",8);
    wr(head+8,flags);wr(head+12,c);wr(head+16,h);wr(head+20,p.spt);wr(head+24,p.code);
    wr(head+28,m.n);wr(head+32,ps_tile_digest(m.data,m.n));wr(head+36,ps_tile_digest(dir,bands*ENTRY));
    wide(head+40,ftello(fp));wide(head+48,edges);wr(head+56,p.seed);
    sqlite3_randomness(16,head+64);
    wr(head+124,ps_tile_digest(head,124));
    if(fseeko(fp,HEADER+m.n,SEEK_SET)||fwrite(dir,ENTRY,bands,fp)!=bands||fseeko(fp,0,SEEK_SET)||
        fwrite(head,1,HEADER,fp)!=HEADER||fflush(fp))goto done;
    printf("%llu domains, %llu bytes, %s\n",(unsigned long long)edges,(unsigned long long)u64(head+40),
        flags&IMAGE?"embedded image":flags&COMPLETE?"fully recorded":"sparse");
    ok=1;
done:
    free(m.data);free(dir);free(buf);free(raw);free(v);free(check);return ok;
}
int h_restore(ps_h *h,sqlite3 *db,sqlite3 *dest,FILE *image){
    if(!h||!valid_rows(db,h->bands,1)||(image&&!(h->flags&IMAGE)))return 0;
    ps_domain *v=malloc(PS_DOMAIN_LIMIT*sizeof *v);
    byte *tmp=malloc(PS_TILE_CAPACITY);sqlite3_stmt *q=NULL;
    Buffer m={0};int ok=0;
    if(!v||!tmp)goto done;
    if(dest&&(!metadata(db,&m,h->flags&MEDIA)||!sql(dest,"BEGIN")||!install(dest,m.data,m.n,h->flags)||
        !prep(dest,&q,"INSERT INTO ring_tiles VALUES(?,?,?,?,?)")))goto done;
    uint64_t edges=0;
    for(unsigned b=0;b<h->bands;b++){
        h_track t;
        if(!h_read(h,db,3,b,&t,v))goto done;
        edges+=t.n;
        if(h->flags&IMAGE){
            if(!h_import(h,b,h->spt,tmp)||(image&&fwrite(tmp,512,h->spt,image)!=h->spt))goto done;
        }
        if(!dest)continue;
        unsigned i=0;
        for(unsigned j=0;j<64;j++)if(t.mask&(UINT64_C(1)<<j)){
            unsigned start=i;
            while(i<t.n&&v[i].at<(j+1)*TILE)i++;
            unsigned len=ps_tile_encode(3,v+start,i-start,tmp);
            sqlite3_bind_int(q,1,b);sqlite3_bind_int(q,2,j);
            sqlite3_bind_int64(q,3,t.passes[j]);sqlite3_bind_int64(q,4,ps_tile_digest(tmp,len));
            if(sqlite3_bind_blob(q,5,tmp,len,SQLITE_STATIC)!=SQLITE_OK||sqlite3_step(q)!=SQLITE_DONE)goto done;
            sqlite3_reset(q);sqlite3_clear_bindings(q);
        }
    }
    ok=!dest||sql(dest,"COMMIT");
    if(ok)printf("Checked %u tracks, %llu domains\n",h->bands,(unsigned long long)edges);
done:
    sqlite3_finalize(q);free(v);free(tmp);free(m.data);return ok;
}
int h_verify(ps_h *h,sqlite3 *db){return h_restore(h,db,NULL,NULL);}
