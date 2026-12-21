/* Minimal Win32 compatibility layer for vendored v90modem inside 86Box. */
#ifndef V90M_COMPAT_H
#define V90M_COMPAT_H

#ifdef _WIN32

#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#    include <process.h>
#    include <direct.h>
#    include <io.h>
#    include <stdlib.h>
#    include <stdint.h>
#    include <stddef.h>
#    include <string.h>

#    ifndef PATH_MAX
#        define PATH_MAX MAX_PATH
#    endif

#    ifdef _MSC_VER
#        ifndef strcasecmp
#            define strcasecmp _stricmp
#        endif
#        ifndef strncasecmp
#            define strncasecmp _strnicmp
#        endif
#        ifndef ssize_t
typedef ptrdiff_t ssize_t;
#        endif
#    endif

#    define mkdir(path, mode) _mkdir(path)
#    define unlink(path)      _unlink(path)
#    define getpid()          _getpid()

static inline void
v90m_usleep(unsigned int usec)
{
    Sleep((usec + 999U) / 1000U);
}
#    define usleep(u) v90m_usleep((unsigned int) (u))

/* Thin pthread mutex/cond/thread shims backed by Win32 SRWLOCK/CONDITION_VARIABLE. */
typedef SRWLOCK            pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef HANDLE             pthread_t;

#    define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#    define PTHREAD_COND_INITIALIZER  CONDITION_VARIABLE_INIT

static inline int
pthread_mutex_init(pthread_mutex_t *m, const void *attr)
{
    (void) attr;
    InitializeSRWLock(m);
    return 0;
}

static inline int
pthread_mutex_destroy(pthread_mutex_t *m)
{
    (void) m;
    return 0;
}

static inline int
pthread_mutex_lock(pthread_mutex_t *m)
{
    AcquireSRWLockExclusive(m);
    return 0;
}

static inline int
pthread_mutex_unlock(pthread_mutex_t *m)
{
    ReleaseSRWLockExclusive(m);
    return 0;
}

static inline int
pthread_cond_init(pthread_cond_t *c, const void *attr)
{
    (void) attr;
    InitializeConditionVariable(c);
    return 0;
}

static inline int
pthread_cond_destroy(pthread_cond_t *c)
{
    (void) c;
    return 0;
}

static inline int
pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
    SleepConditionVariableSRW(c, m, INFINITE, 0);
    return 0;
}

static inline int
pthread_cond_signal(pthread_cond_t *c)
{
    WakeConditionVariable(c);
    return 0;
}

static inline int
pthread_cond_broadcast(pthread_cond_t *c)
{
    WakeAllConditionVariable(c);
    return 0;
}

typedef struct {
    void *(*fn)(void *);
    void *arg;
} v90m_thread_start_t;

static unsigned __stdcall
v90m_thread_trampoline(void *p)
{
    v90m_thread_start_t *s = (v90m_thread_start_t *) p;
    void *(*fn)(void *)    = s->fn;
    void *arg              = s->arg;
    free(s);
    fn(arg);
    return 0;
}

static inline int
pthread_create(pthread_t *t, const void *attr, void *(*fn)(void *), void *arg)
{
    v90m_thread_start_t *s;
    uintptr_t            h;

    (void) attr;
    s = (v90m_thread_start_t *) malloc(sizeof(*s));
    if (!s)
        return -1;
    s->fn  = fn;
    s->arg = arg;
    h      = _beginthreadex(NULL, 0, v90m_thread_trampoline, s, 0, NULL);
    if (!h) {
        free(s);
        return -1;
    }
    *t = (HANDLE) h;
    return 0;
}

static inline int
pthread_join(pthread_t t, void **retval)
{
    (void) retval;
    if (t) {
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    return 0;
}

#endif /* _WIN32 */

#endif /* V90M_COMPAT_H */
