/* Portable configuration for vendored SpanDSP inside 86Box. */
#ifndef V90MODEM_SPANDSP_CONFIG_H
#define V90MODEM_SPANDSP_CONFIG_H

#define HAVE_MATH_H 1
#define HAVE_STDBOOL_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_STRING_H 1
#define HAVE_MEMMOVE 1
#define HAVE_MEMSET 1
#define HAVE_LRINT 1
#define HAVE_LRINTF 1
#define HAVE_LLRINT 1
#define HAVE_LLRINTF 1
#define HAVE_SINF 1
#define HAVE_COSF 1
#define HAVE_TANF 1
#define HAVE_ASINF 1
#define HAVE_ACOSF 1
#define HAVE_ATANF 1
#define HAVE_ATAN2F 1
#define HAVE_SQRTF 1
#define HAVE_EXPF 1
#define HAVE_LOGF 1
#define HAVE_LOG10F 1
#define HAVE_POWF 1
#define HAVE_CEILF 1
#define HAVE_FLOORF 1
#define HAVE_LONG_LONG 1

#ifndef _WIN32
#    define HAVE_STRINGS_H 1
#    define HAVE_UNISTD_H 1
#    define HAVE_SYS_TIME_H 1
#    define HAVE_GETTIMEOFDAY 1
#    define HAVE_POSIX_MEMALIGN 1
#endif

#define SPANDSP_STATIC 1
#define SPANDSP_SUPPORT_V32BIS 1
#define SPANDSP_SUPPORT_V34 1
#ifndef _WIN32
#    define SPANDSP_USE_EXPORT_CAPABILITY 1
#endif

#endif /* V90MODEM_SPANDSP_CONFIG_H */
