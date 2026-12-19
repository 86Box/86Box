/* SPDX-License-Identifier: GPL-2.0-or-later
 * Observe the main database separately from its WAL. The test writer
 * stays open throughout, so close-time SQLite checkpoints cannot mask
 * a discarded notification or a missing background thread.
 */
#include "ps_checkpoint.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"%s line %d: %s\n",__func__,__LINE__,#x);exit(1);} }while(0)
static void sql(sqlite3 *db,const char *q)
{
    CHECK(sqlite3_exec(db,q,NULL,NULL,NULL)==SQLITE_OK);
}
static int scalar(sqlite3 *db,const char *s)
{
    sqlite3_stmt *q=NULL;
    int v=-1;
    if(sqlite3_prepare_v2(db,s,-1,&q,NULL)==SQLITE_OK&&sqlite3_step(q)==SQLITE_ROW)
        v=sqlite3_column_int(q,0);
    sqlite3_finalize(q);
    return v;
}
static int main_value(const char *file)
{
    /* Work on a private page copy. No query against the live WAL may
     * trigger implicit checkpointing from this verification. */
    FILE *f=fopen(file,"rb");
    CHECK(f);
    char name[176],uri[224];
    snprintf(name,sizeof name,"%s.copy",file);
    snprintf(uri,sizeof uri,"file:%s?immutable=1",name);
    FILE *snapshot=fopen(name,"wbx");
    CHECK(snapshot);
    unsigned char buf[4096];
    size_t n;
    while((n=fread(buf,1,sizeof buf,f))>0)CHECK(fwrite(buf,1,n,snapshot)==n);
    CHECK(!ferror(f)&&fclose(snapshot)==0);
    fclose(f);
    sqlite3 *copy=NULL;
    CHECK(sqlite3_open_v2(uri,&copy,SQLITE_OPEN_READONLY|SQLITE_OPEN_URI,NULL)==SQLITE_OK);
    int v=scalar(copy,"SELECT value FROM sample");
    CHECK(sqlite3_close(copy)==SQLITE_OK);
    CHECK(remove(name)==0);
    return v;
}

int main(void)
{
    char path[128];
    snprintf(path,sizeof path,"checkpoint-%llu-%lu.psflux",(unsigned long long)time(NULL),(unsigned long)clock());
    ps_checkpoint_notify(NULL);
    ps_checkpoint_stop(NULL);
    CHECK(!ps_checkpoint_start(NULL)&&!ps_checkpoint_start(""));
    CHECK(!ps_checkpoint_start(path));
    FILE *f=fopen(path,"wbx");CHECK(f);fclose(f);
    sqlite3 *db=NULL,*reader=NULL;
    CHECK(sqlite3_open(path,&db)==SQLITE_OK);
    sql(db,"PRAGMA journal_mode=DELETE;CREATE TABLE sample(value);INSERT INTO sample VALUES(0)");
    CHECK(!ps_checkpoint_start(path));
    /* Explicitly isolate the worker in this test. Production leaves
     * a finite automatic checkpoint threshold as a fallback. */
    sql(db,"PRAGMA journal_mode=WAL;PRAGMA synchronous=FULL;PRAGMA wal_autocheckpoint=0;");
    int synchronous=scalar(db,"PRAGMA synchronous");
    CHECK(sqlite3_open_v2(path,&reader,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    ps_checkpoint *w=ps_checkpoint_start(path);
    CHECK(w);
    sql(db,"UPDATE sample SET value=1");
    CHECK(main_value(path)==0);
    ps_checkpoint_notify(w);
    for(int i=0;i<200 && main_value(path)!=1;i++)sqlite3_sleep(10);
    CHECK(main_value(path)==1);
    /* A reader with an older snapshot must continue without blocking
     * writeback shutdown or changing its own read result. */
    sql(reader,"BEGIN");CHECK(scalar(reader,"SELECT value FROM sample")==1);
    for(int i=0;i<64;i++){
        sql(db,"UPDATE sample SET value=value+1");ps_checkpoint_notify(w);
    }
    ps_checkpoint_stop(w);
    CHECK(scalar(reader,"SELECT value FROM sample")==1);
    CHECK(scalar(db,"SELECT value FROM sample")==65);
    CHECK(main_value(path)==1);
    sql(reader,"COMMIT");
    CHECK(sqlite3_close(reader)==SQLITE_OK);
    w=ps_checkpoint_start(path);CHECK(w);
    sql(db,"UPDATE sample SET value=66");
    ps_checkpoint_notify(w);
    ps_checkpoint_stop(w); /* flush the last notification without delay */
    CHECK(main_value(path)==66);
    CHECK(scalar(db,"PRAGMA synchronous")==synchronous);
    CHECK(scalar(db,"PRAGMA wal_autocheckpoint")==0);
    w=ps_checkpoint_start(path);CHECK(w);
    ps_checkpoint_stop(w);
    CHECK(sqlite3_close(db)==SQLITE_OK);
    CHECK(remove(path)==0);
    puts("PASS background WAL progress, reader isolation, coalescing, pending and idle shutdown");
    return 0;
}
