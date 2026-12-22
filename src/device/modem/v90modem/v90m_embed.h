/*
 * Embedded stdio filter for vendored v90modem and SpanDSP inside 86Box.
 * Force-included on vendored sources so unconditional stderr/stdout debug
 * logging becomes a zero-overhead no-op unless verbose DSP logging is enabled.
 * Also replaces the library calls which are unsafe to use as is.
 */
#ifndef V90M_EMBED_H
#define V90M_EMBED_H

#ifndef V90M_BRIDGE_IMPL

#    ifndef _WIN32
#        ifndef _POSIX_C_SOURCE
#            define _POSIX_C_SOURCE 200809L
#        endif
#        ifndef _DEFAULT_SOURCE
#            define _DEFAULT_SOURCE 1
#        endif
#    endif

#    include <stdio.h>
#    include <stdarg.h>
#    include <time.h>

extern int g_v90m_verbose;

/* The diagnostic dumps the environment variables ask for hold call data, so
   create them readable and writable by the user alone. */
FILE *v90m_fopen(const char *path, const char *mode);
#    define fopen(path, mode) v90m_fopen((path), (mode))

/* gmtime() without the buffer shared between threads. */
struct tm *v90m_gmtime(const time_t *t, struct tm *out);

int v90m_stderr_fprintf(FILE *fp, const char *fmt, ...);
int v90m_stderr_vfprintf(FILE *fp, const char *fmt, va_list ap);
int v90m_stderr_fputc(int c, FILE *fp);
int v90m_stderr_fputs(const char *s, FILE *fp);
int v90m_stdout_printf(const char *fmt, ...);

#    define fprintf(fp, ...)      (((fp) == stderr && !g_v90m_verbose) ? 0 : v90m_stderr_fprintf((fp), __VA_ARGS__))
#    define vfprintf(fp, fmt, ap) (((fp) == stderr && !g_v90m_verbose) ? 0 : v90m_stderr_vfprintf((fp), (fmt), (ap)))
#    define fputc(c, fp)          (((fp) == stderr && !g_v90m_verbose) ? (c) : v90m_stderr_fputc((c), (fp)))
#    define fputs(s, fp)          (((fp) == stderr && !g_v90m_verbose) ? 0 : v90m_stderr_fputs((s), (fp)))
#    define printf(...)           ((!g_v90m_verbose) ? 0 : v90m_stdout_printf(__VA_ARGS__))

#endif /* V90M_BRIDGE_IMPL */

#endif /* V90M_EMBED_H */
