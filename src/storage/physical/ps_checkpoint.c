/* SPDX-License-Identifier: GPL-2.0-or-later
 * One background WAL checkpointer per writable track file. No drive,
 * audio or guest time is observed here. Only committed pages are copied.
 * SQLite PASSIVE leaves frames blocked by a reader for a later checkpoint.
 * https://sqlite.org/c3ref/wal_checkpoint_v2.html
 */
#include "ps_checkpoint.h"
#include <sqlite3.h>
#include <stdlib.h>
#ifdef _WIN32
# define WIN32_LEAN_AND_MEAN
# include <windows.h>
# include <process.h>
#else
# include <pthread.h>
# include <time.h>
#endif

enum { COALESCE_MS=25 };
struct ps_checkpoint {
    sqlite3 *db;
    int pending,stopping;
#ifdef _WIN32
    HANDLE thread;
    SRWLOCK lock;
    CONDITION_VARIABLE wake;
#else
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
#endif
};

#ifdef _WIN32
static void lock_worker(ps_checkpoint *w){ AcquireSRWLockExclusive(&w->lock); }
static void unlock_worker(ps_checkpoint *w){ ReleaseSRWLockExclusive(&w->lock); }
static void signal_worker(ps_checkpoint *w){ WakeConditionVariable(&w->wake); }
static void wait_worker(ps_checkpoint *w,int batch)
{
    SleepConditionVariableSRW(&w->wake,&w->lock,batch?COALESCE_MS:INFINITE,0);
}
static unsigned __stdcall worker_main(void *arg)
#else
static void lock_worker(ps_checkpoint *w){ pthread_mutex_lock(&w->lock); }
static void unlock_worker(ps_checkpoint *w){ pthread_mutex_unlock(&w->lock); }
static void signal_worker(ps_checkpoint *w){ pthread_cond_signal(&w->wake); }
static void wait_worker(ps_checkpoint *w,int batch)
{
    if(!batch){ pthread_cond_wait(&w->wake,&w->lock);return; }
    struct timespec deadline;
    if(!timespec_get(&deadline,TIME_UTC))return;
    deadline.tv_nsec+=COALESCE_MS*1000000L;
    if(deadline.tv_nsec>=1000000000L){ deadline.tv_nsec-=1000000000L;deadline.tv_sec++; }
    pthread_cond_timedwait(&w->wake,&w->lock,&deadline);
}
static void *worker_main(void *arg)
#endif
{
    ps_checkpoint *w=arg;
    for(;;){
        lock_worker(w);
        while(!w->pending&&!w->stopping)wait_worker(w,0);
        /* Keep pending set during the short batching window. Repeated
         * notifications then carry no extra wakeups or queue entries.
         * Stop always signals, so an unmount need not wait for the timer. */
        if(!w->stopping)wait_worker(w,1);
        int requested=w->pending,done=w->stopping;
        w->pending=0;
        unlock_worker(w);
        if(requested)
            sqlite3_wal_checkpoint_v2(w->db,"main",SQLITE_CHECKPOINT_PASSIVE,NULL,NULL);
        if(done)return 0;
    }
}

ps_checkpoint *ps_checkpoint_start(const char *path)
{
    if(!path||!*path||!sqlite3_threadsafe())return NULL;
    ps_checkpoint *w=calloc(1,sizeof *w);
    if(!w)return NULL;
    if(sqlite3_open_v2(path,&w->db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOMUTEX,NULL)!=SQLITE_OK)
        goto fail;
    /* Force schema initialization before the first passive checkpoint.
     * Reading journal_mode without an argument never changes the writer. */
    sqlite3_stmt *q=NULL;
    int wal=sqlite3_prepare_v2(w->db,"PRAGMA journal_mode",-1,&q,NULL)==SQLITE_OK&&
            sqlite3_step(q)==SQLITE_ROW&&
            sqlite3_stricmp((const char *)sqlite3_column_text(q,0),"wal")==0;
    sqlite3_finalize(q);
    if(!wal||sqlite3_db_readonly(w->db,"main")!=0)goto fail;
#ifdef _WIN32
    InitializeSRWLock(&w->lock);
    InitializeConditionVariable(&w->wake);
    w->thread=(HANDLE)_beginthreadex(NULL,0,worker_main,w,0,NULL);
    if(!w->thread)goto fail;
#else
    if(pthread_mutex_init(&w->lock,NULL))goto fail;
    if(pthread_cond_init(&w->wake,NULL)){
        pthread_mutex_destroy(&w->lock);
        goto fail;
    }
    if(pthread_create(&w->thread,NULL,worker_main,w)){
        pthread_cond_destroy(&w->wake);pthread_mutex_destroy(&w->lock);
        goto fail;
    }
#endif
    return w;
fail:
    sqlite3_close(w->db);free(w);return NULL;
}

void ps_checkpoint_notify(ps_checkpoint *w)
{
    if(!w)return;
    lock_worker(w);
    if(!w->pending){ w->pending=1;signal_worker(w); }
    unlock_worker(w);
}

void ps_checkpoint_stop(ps_checkpoint *w)
{
    if(!w)return;
    lock_worker(w);
    w->stopping=1;
    signal_worker(w);
    unlock_worker(w);
#ifdef _WIN32
    WaitForSingleObject(w->thread,INFINITE);
    CloseHandle(w->thread);
#else
    pthread_join(w->thread,NULL);
    pthread_cond_destroy(&w->wake);
    pthread_mutex_destroy(&w->lock);
#endif
    sqlite3_close(w->db);
    free(w);
}
