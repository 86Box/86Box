/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copy a committed snapshot into an exclusively created database.
 * No writable handle to the source, no replay of image mirror tokens. */
#include "ps_tile.h"
#include "ps_schema.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
/* Keep the exclusive create, SQLite open and error cleanup on the
 * exact same path, including names outside the system code page. */
static const wchar_t *destination;
#endif

static int sql(sqlite3 *d,const char *s){
    return sqlite3_exec(d,s,NULL,NULL,NULL)==SQLITE_OK;
}
static int prep(sqlite3 *d,sqlite3_stmt **q,const char *s){
    return sqlite3_prepare_v2(d,s,-1,q,NULL)==SQLITE_OK;
}
static int scalar(sqlite3 *d,const char *s){
    int v=-1;
    sqlite3_stmt *q=NULL;
    if(prep(d,&q,s)&&sqlite3_step(q)==SQLITE_ROW)v=sqlite3_column_int(q,0);
    sqlite3_finalize(q);return v;
}
static int copy(sqlite3 *a,sqlite3 *b,const char *name){
    char query[240];
    sqlite3_stmt *in=NULL,*out=NULL;
    int ok=0,rc;
    snprintf(query,sizeof query,"SELECT * FROM %s",name);
    if(!prep(a,&in,query))goto end;
    int n=sqlite3_column_count(in);
    if(n<1||n>32)goto end;
    int pos=snprintf(query,sizeof query,"INSERT INTO %s VALUES(",name);
    for(int i=0;i<n;i++){query[pos++]='?';query[pos++]=i+1==n?')':',';}
    query[pos]=0;
    if(!prep(b,&out,query))goto end;
    while((rc=sqlite3_step(in))==SQLITE_ROW){
        for(int i=0;i<n;i++)
            if(sqlite3_bind_value(out,i+1,sqlite3_column_value(in,i))!=SQLITE_OK)goto end;
        if(sqlite3_step(out)!=SQLITE_DONE)goto end;
        sqlite3_reset(out);
    }
    ok=rc==SQLITE_DONE;
end:
    sqlite3_finalize(in);sqlite3_finalize(out);return ok;
}
static int tiles(sqlite3 *a,sqlite3 *b,unsigned src,unsigned dst,int bands){
    sqlite3_stmt *in=NULL,*out=NULL;
    ps_domain *data=malloc(PS_DOMAIN_LIMIT*sizeof(*data));
    ps_domain *check=malloc(PS_DOMAIN_LIMIT*sizeof(*check));
    unsigned char *buf=malloc(PS_TILE_CAPACITY);
    unsigned long long bytes=0,packed=0,domains=0;
    int rc,ok=0,prev=-1;
    unsigned count=0,total=0;
    if(!data||!check||!buf||
       !prep(a,&in,"SELECT band,tile,passes,crc,data FROM ring_tiles ORDER BY band,tile")||
       !prep(b,&out,"INSERT INTO ring_tiles VALUES(?,?,?,?,?)"))goto end;
    while((rc=sqlite3_step(in))==SQLITE_ROW){
        sqlite3_int64 band=sqlite3_column_int64(in,0),t=sqlite3_column_int64(in,1);
        sqlite3_int64 passes=sqlite3_column_int64(in,2);
        if(band<0||band>=bands||t<0||t>=64||passes<0||passes>UINT32_MAX||
           sqlite3_column_type(in,4)!=SQLITE_BLOB)goto end;
        const unsigned char *blob=sqlite3_column_blob(in,4);
        unsigned len=sqlite3_column_bytes(in,4);
        if((!blob&&len)||ps_tile_digest(blob,len)!=sqlite3_column_int64(in,3))goto end;
        int n=ps_tile_decode(src,(unsigned)t,blob,len,data);
        if(prev!=band){prev=(int)band;total=0;}
        if(n<0||(total+=(unsigned)n)>PS_DOMAIN_LIMIT)goto end;
        unsigned written=ps_tile_encode(dst,data,n,buf);
        /* Check all fields before committing even one lossy conversion. */
        if(ps_tile_decode(dst,(unsigned)t,buf,written,check)!=n)goto end;
        for(int i=0;i<n;i++)
            if(data[i].at!=check[i].at||data[i].level!=check[i].level||
               data[i].width!=check[i].width||data[i].born!=check[i].born)goto end;
        if(sqlite3_bind_int64(out,1,band)!=SQLITE_OK||sqlite3_bind_int64(out,2,t)!=SQLITE_OK||
           sqlite3_bind_int64(out,3,passes)!=SQLITE_OK||
           sqlite3_bind_int64(out,4,ps_tile_digest(buf,written))!=SQLITE_OK||
           sqlite3_bind_blob(out,5,buf,written,SQLITE_STATIC)!=SQLITE_OK||
           sqlite3_step(out)!=SQLITE_DONE)goto end;
        sqlite3_reset(out);sqlite3_clear_bindings(out);
        domains+=n;bytes+=len;packed+=written;
        if((++count&16383)==0){printf("%u tiles checked\n",count);fflush(stdout);}
    }
    ok=rc==SQLITE_DONE;
    if(ok)printf("v%u -> v%u, %u tiles, %llu domains, payload %llu -> %llu bytes\n",
                 src,dst,count,domains,bytes,packed);
end:
    if(!ok)fprintf(stderr,"Invalid or unwritable tile after %u successful tiles\n",count);
    sqlite3_finalize(in);sqlite3_finalize(out);
    free(buf);free(data);free(check);
    return ok;
}
#define CHECK(x) do{if(!(x)){fprintf(stderr,"Failed: %s\n",#x);goto done;}}while(0)
static int convert(int argc,char **argv){
    unsigned target=3;
    if(argc==4&&!strcmp(argv[1],"--v2")){target=2;argv++;argc--;}
    if(argc!=3){
        fprintf(stderr,"usage: ps_compact [--v2] source.psflux NEW.psflux\n"
                "Stop the VM before replacing a sidecar. Keep the original with its disk image.\n");
        return 2;
    }
    sqlite3 *a=NULL,*b=NULL;
    int ok=0,created=0;
    CHECK(sqlite3_open_v2(argv[1],&a,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    sqlite3_busy_timeout(a,1000);
    sqlite3_limit(a,SQLITE_LIMIT_LENGTH,4*1024*1024);
    CHECK(sql(a,"PRAGMA trusted_schema=OFF;PRAGMA query_only=ON;BEGIN"));
    int tag=scalar(a,"PRAGMA application_id"),version=scalar(a,"SELECT version FROM ring_meta WHERE id=1");
    int cyl=scalar(a,"SELECT cylinders FROM ring_meta WHERE id=1"),heads=scalar(a,"SELECT heads FROM ring_meta WHERE id=1");
    CHECK((tag==1347634737||tag==1347634738)&&(version==2||version==3));
    CHECK(cyl>0&&cyl<=65536&&heads>0&&heads<=256);
    /* Refuse unknown extensions instead of discarding their state. */
    CHECK(scalar(a,"SELECT count(*) FROM sqlite_master WHERE type!='index' AND "
          "(type!='table' OR name NOT IN ('ring_tiles','ring_meta','ring_scars','ring_redo','ring_origin',"
          "'medium','recording','coating'))")==0);
    if(tag==1347634737)CHECK(scalar(a,"PRAGMA user_version")==1);
#ifdef _WIN32
    FILE *f=_wfopen(destination,L"wbx");
#else
    FILE *f=fopen(argv[2],"wbx");
#endif
    CHECK(f);created=1;CHECK(!fclose(f));
    CHECK(sqlite3_open_v2(argv[2],&b,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK);
    CHECK(sql(b,"PRAGMA trusted_schema=OFF;PRAGMA page_size=4096;BEGIN IMMEDIATE"));
    if(tag==1347634737){
        CHECK(sql(b,PS_MEDIA_SCHEMA));
        CHECK(copy(a,b,"medium")&&copy(a,b,"recording")&&copy(a,b,"coating"));
    }else CHECK(sql(b,"PRAGMA application_id=1347634738"));
    CHECK(sql(b,PS_RING_SCHEMA));
    CHECK(copy(a,b,"ring_meta")&&copy(a,b,"ring_origin")&&copy(a,b,"ring_redo")&&copy(a,b,"ring_scars"));
    CHECK(sql(b,target==3?"UPDATE ring_meta SET version=3":"UPDATE ring_meta SET version=2"));
    CHECK(tiles(a,b,version,target,cyl*heads));
    CHECK(sql(a,"COMMIT")&&sql(b,"COMMIT"));
    CHECK(scalar(b,"SELECT count(*) FROM pragma_quick_check WHERE quick_check!='ok'")==0);
    ok=1;
done:
    if(!ok)fprintf(stderr,"Source: %s. Destination: %s.\n",a?sqlite3_errmsg(a):"-",b?sqlite3_errmsg(b):"-");
    sqlite3_close(a);sqlite3_close(b);
    if(!ok&&created){
#ifdef _WIN32
        _wremove(destination);
#else
        remove(argv[2]);
#endif
    }
    return ok?0:1;
}
#ifdef _WIN32
int wmain(int argc,wchar_t **args){
    if(argc!=3&&argc!=4)return convert(0,NULL);
    char *utf8[4]={0};
    int rc=2;
    destination=args[argc-1];
    for(int i=1;i<argc;i++){
        int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,args[i],-1,NULL,0,NULL,NULL);
        if(!n||!(utf8[i]=malloc(n))||
           !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,args[i],-1,utf8[i],n,NULL,NULL))goto end;
    }
    rc=convert(argc,utf8);
end:
    for(int i=1;i<argc;i++)free(utf8[i]);
    return rc;
}
#else
int main(int argc,char **argv){return convert(argc,argv);}
#endif
