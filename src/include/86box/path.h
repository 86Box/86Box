#ifndef EMU_PATH_H
#define EMU_PATH_H

#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

extern char *path_get_basename(const char *path);
extern void  path_get_dirname(char *dest, const char *path);
extern char *path_get_filename(char *s);
extern char *path_get_extension(char *s);
extern void  path_append_filename(char *dest, const char *s1, const char *s2);
extern void  path_slash(char *path);
extern const char *path_get_slash(char *path);
extern void  path_normalize(char *path);
extern int   path_abs(char *path);

#ifdef __cplusplus
}
#endif

/* Leave the destination unchanged if the complete path will not fit. */
static inline int
path_copy(char *dest, size_t size, const char *src)
{
    const size_t len = strlen(src);

    if (len >= size)
        return 0;

    memmove(dest, src, len + 1);
    return 1;
}

/* The directory may be dest itself. An empty name adds a trailing slash. */
static inline int
path_join(char *dest, size_t size, const char *dir, const char *name)
{
    const size_t len  = strlen(dir);
    const size_t sep  = len && (dir[len - 1] != '/') && (dir[len - 1] != '\\');
    const size_t tail = strlen(name);

    if ((len >= size) || (sep >= size - len) || (tail >= size - len - sep))
        return 0;

    if (dest != dir)
        memcpy(dest, dir, len);
    if (sep)
        dest[len] = '/';
    memcpy(dest + len + sep, name, tail + 1);
    return 1;
}

#endif /* EMU_PATH_H */
