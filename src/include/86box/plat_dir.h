/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the platform OpenDir module.
 *
 * Authors: Fred N. van Kempen, <decwiz@yahoo.com>
 *          RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2017 Fred N. van Kempen.
 *          Copyright 2026 RichardG.
 */
#ifndef PLAT_DIR_H
#define PLAT_DIR_H

/* Windows (non-MinGW) needs the POSIX re-implementations */
#if defined(_WIN32) && !defined(__MINGW32__)
#    ifdef _MAX_FNAME
#        define MAXNAMLEN _MAX_FNAME
#    else
#        define MAXNAMLEN 15
#    endif
#    define MAXDIRLEN 127

struct dirent {
    long           d_ino;
    unsigned short d_reclen;
    unsigned short d_off;
    char           d_name[MAXNAMLEN + 1];
};
#    define d_namlen d_reclen

typedef struct DIR_t {
    short flags;  /* internal flags */
    short offset; /* offset of entry into dir */
    long  handle; /* open handle to Win32 system */
    short sts;    /* last known status code */
    char *dta;    /* internal work data */
    char  dir[MAXDIRLEN + 1]; /* open dir */
    struct dirent dent; /* actual directory entry */
} DIR;

/* Directory routine flags. */
#    define DIR_F_LOWER  0x0001 /* force to lowercase */
#    define DIR_F_SANE   0x0002 /* force this to sane path */
#    define DIR_F_ISROOT 0x0010 /* this is the root directory */

/* Function prototypes. */
extern DIR           *opendir(const char *);
extern struct dirent *readdir(DIR *);
extern long           telldir(DIR *);
extern void           seekdir(DIR *, long);
extern int            closedir(DIR *);

#    define rewinddir(dirp) seekdir(dirp, 0L)
#else
/* On MinGW, Linux and macOS, use the standard functions and types */
#    include <dirent.h>
#endif

#define plat_dir_is_special_entry(fn) (((fn)[0] == '.') && (!(fn)[1] || (((fn)[1] == '.') && !(fn)[2])))

#ifdef _WIN32
#    ifndef FILE_ATTRIBUTE_DIRECTORY
#        define WIN32_LEAN_AND_MEAN
#        include <windows.h>
#    endif

typedef struct {
    char            *path;
    size_t           path_dir_len;
    size_t           path_len;
    HANDLE           find;
    WIN32_FIND_DATAA data;
    int              first_entry;
    char            *temp;
} plat_dir_t;

/* Static initializer that puts a plat_dir_t in the "no directory open" state.
   plat_dir_open() and plat_dir_close() test the handle against this value to
   decide whether a previous handle needs to be closed, so a plain { 0 } is not
   enough on platforms where the closed sentinel isn't zero (see macOS below). */
#    define PLAT_DIR_INIT { .find = INVALID_HANDLE_VALUE }

static inline int
plat_dir_open(plat_dir_t *context, const char *path)
{
    if (LIKELY(context->find && (context->find != INVALID_HANDLE_VALUE)))
        FindClose(context->find);
    context->first_entry = 1;

    context->path_dir_len = strlen(path);
    size_t len            = context->path_dir_len + 3;
    if (len > context->path_len) {
        if (context->path)
            free(context->path);
        else if (len <= MAX_PATH)
            len = MAX_PATH + 1;
        context->path     = (char *) malloc(len);
        context->path_len = len;
    }
    snprintf(context->path, context->path_len, "%s\\*", path);

    /* Preload the base entry for callers that inspect it before reading. */
    context->first_entry = 1;
    context->find = FindFirstFileExA(context->path, FindExInfoBasic, &context->data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    return LIKELY(context->find != INVALID_HANDLE_VALUE);
}

static inline void
plat_dir_close(plat_dir_t *context)
{
    if (context->find && (context->find != INVALID_HANDLE_VALUE))
        FindClose(context->find);
    if (context->path)
        free(context->path);
    if (context->temp)
        free(context->temp);
}

static inline int
plat_dir_rewind(plat_dir_t *context)
{
    FindClose(context->find);

    context->path[context->path_dir_len]     = '\\';
    context->path[context->path_dir_len + 1] = '*';
    context->path[context->path_dir_len + 2] = '\0';

    context->find = FindFirstFileExA(context->path, FindExInfoBasic, &context->data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    return LIKELY(context->find != INVALID_HANDLE_VALUE);
}

static inline size_t
plat_dir_count_children(plat_dir_t *context)
{
    context->path[context->path_dir_len]     = '\\';
    context->path[context->path_dir_len + 1] = '*';
    context->path[context->path_dir_len + 2] = '\0';

    WIN32_FIND_DATAA data;
    size_t ret = 0;
    HANDLE find = FindFirstFileExA(context->path, FindExInfoBasic, &data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (plat_dir_is_special_entry(data.cFileName))
                continue;
            ret++;
        } while (FindNextFileA(find, &data));
        FindClose(find);
    }
    context->path[context->path_dir_len] = '\0';
    return ret;
}

#ifdef __cplusplus
extern "C" {
#endif

extern const char *plat_dir_get_path(plat_dir_t *context);

#ifdef __cplusplus
}
#endif

static inline int
plat_dir_read_entry(plat_dir_t *context, int follow_links)
{
    int first = context->first_entry && !follow_links;
    context->first_entry = 0;
    while (first || FindNextFileA(context->find, &context->data)) {
        first = 0;
        context->path[context->path_dir_len] = '\0';
        if (!plat_dir_is_special_entry(context->data.cFileName)) {
            if (!follow_links && (context->data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                continue;
            /* If this entry is a symlink, follow it and fill the target's attributes instead. */
            if ((context->data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (context->data.dwReserved0 == IO_REPARSE_TAG_SYMLINK)) {
                HANDLE file = CreateFileA(plat_dir_get_path(context), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
                if (file != INVALID_HANDLE_VALUE) {
                    if (UNLIKELY(!context->temp))
                        context->temp = (char *) malloc(4096);
                    if (UNLIKELY(GetFinalPathNameByHandleA(file, context->temp, 4095, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS) <= 0))
                        context->temp[0] = '\0';
                    CloseHandle(file);
                    if (LIKELY(context->temp[0])) {
                        HANDLE find = FindFirstFileExA(context->temp, FindExInfoBasic, &context->data, FindExSearchNameMatch, NULL, 0);
                        if (LIKELY(find != INVALID_HANDLE_VALUE)) {
                            FindClose(find);
                            return 1;
                        }
                    }

                }
            } else {
                return 1;
            }
        }
    }
    return 0;
}

/* Seconds since 1970 from a FILETIME, negative for times before 1970. */
static inline int64_t
plat_dir_convert_time(FILETIME ft)
{
    int64_t ticks = (int64_t) (((uint64_t) ft.dwHighDateTime << 32) | ft.dwLowDateTime) - 116444736000000000LL;
    return (ticks >= 0) ? (ticks / 10000000LL) : -((-ticks + 9999999LL) / 10000000LL);
}

#    define plat_dir_get_name(context)      ((context)->data.cFileName)
#    define plat_dir_get_size(context)      (((uint64_t) (context)->data.nFileSizeHigh << 32) | (context)->data.nFileSizeLow)
#    define PLAT_DIR_HAS_BIRTHTIME          1
#    define plat_dir_get_birthtime(context) (plat_dir_convert_time((context)->data.ftCreationTime))
#    define plat_dir_get_mtime(context)     (plat_dir_convert_time((context)->data.ftLastWriteTime))
#    define plat_dir_get_atime(context)     (plat_dir_convert_time((context)->data.ftLastAccessTime))
#    define plat_dir_get_ctime(context)     (0)
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
#        define plat_dir_get_mode(context)  (0)
#        define plat_dir_get_nlink(context) (0)
#        define plat_dir_get_uid(context)   (0)
#        define plat_dir_get_gid(context)   (0)
#        define plat_dir_get_dev(context)   (0)
#    endif
#    define plat_dir_is_file(context)       (!((context)->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
#    define plat_dir_is_dir(context)        (!plat_dir_is_file((context)))
#    define plat_dir_is_char(context)       (0)
#    define plat_dir_is_block(context)      (0)
#    define plat_dir_is_pipe(context)       (0)
#    define plat_dir_is_socket(context)     (0)
#    define plat_dir_is_hidden(context)     (!!((context)->data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
#    define plat_dir_is_system(context)     (!!((context)->data.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM))
#elif defined(__APPLE__) && defined(__MAC_OS_X_VERSION_MIN_REQUIRED) && (__MAC_OS_X_VERSION_MIN_REQUIRED >= 101000)
#    include <sys/attr.h>
#    include <sys/vnode.h>
#    include <unistd.h>
#    include <fcntl.h>
#    include <limits.h>

typedef struct {
    char           *path;
    size_t          path_dir_len;
    size_t          path_len;
    int             find;
    struct attrlist attr_list;
    uint8_t        *attr_buf;
    uint8_t        *attr_ptr;
    size_t          attr_len;
    int             attr_remain;
    uint8_t        *temp;

    struct {
        attribute_set_t *returned;
        fsobj_type_t    *objtype;
        const char      *name;
        struct timespec *crtime;
        struct timespec *mtime;
        struct timespec *ctime;
        struct timespec *atime;
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
        uid_t           *uid;
        gid_t           *gid;
        uint32_t        *mode;
#    endif
        uint32_t        *entrycount;
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
        uint32_t        *linkcount;
        uint32_t        *devtype;
#    endif
        off_t           *datalength;
    } data;
    uint32_t dir_entrycount;
} plat_dir_t;

/* Static initializer that puts a plat_dir_t in the "no directory open" state.
   Here the directory is held in a file descriptor whose unopened sentinel is -1,
   so { 0 } would make plat_dir_open()/plat_dir_close() treat fd 0 (stdin, or
   whatever has since been opened at that number) as a live handle and close it. */
#    define PLAT_DIR_INIT { .find = -1 }

static uint32_t
plat_dir_fill_attributes(plat_dir_t *context, uint8_t *buf)
{
    /* Return size for this attribute buffer. */
    uint32_t ret = AS_U32(buf[0]);
    buf += sizeof(uint32_t);

    /* Set mandatory attributes. */
    context->data.returned = (attribute_set_t *) buf;
    buf += sizeof(attribute_set_t);
    attrgroup_t attrs = context->data.returned->commonattr;
    if (UNLIKELY(attrs & ATTR_CMN_ERROR)) {
        memset(&context->data, 0, sizeof(context->data)); /* for fail-fast case below */
        buf += sizeof(uint32_t);
    }
    if (LIKELY(attrs & ATTR_CMN_NAME)) {
        context->data.name = (const char *) &buf[((attrreference_t *) buf)->attr_dataoffset];
        buf += sizeof(attrreference_t);
    } else {
        context->data.name = "";
    }

    /* Stop if an error was returned. */
    if (UNLIKELY(attrs & ATTR_CMN_ERROR))
        return ret;

    /* Set common attributes. */
    if (LIKELY(attrs & ATTR_CMN_OBJTYPE)) {
        context->data.objtype = (fsobj_type_t *) buf;
        buf += sizeof(fsobj_type_t);
    } else {
        context->data.objtype = NULL;
    }
    if (LIKELY(attrs & ATTR_CMN_CRTIME)) {
        context->data.crtime = (struct timespec *) buf;
        buf += sizeof(struct timespec);
    } else {
        context->data.crtime = NULL;
    }
    if (LIKELY(attrs & ATTR_CMN_MODTIME)) {
        context->data.mtime = (struct timespec *) buf;
        buf += sizeof(struct timespec);
    } else {
        context->data.mtime = NULL;
    }
    if (LIKELY(attrs & ATTR_CMN_CHGTIME)) {
        context->data.ctime = (struct timespec *) buf;
        buf += sizeof(struct timespec);
    } else {
        context->data.ctime = NULL;
    }
    if (LIKELY(attrs & ATTR_CMN_ACCTIME)) {
        context->data.atime = (struct timespec *) buf;
        buf += sizeof(struct timespec);
    } else {
        context->data.atime = NULL;
    }
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
    if (LIKELY(attrs & ATTR_CMN_OWNERID)) {
        context->data.uid = (uid_t *) buf;
        buf += sizeof(uid_t);
    } else {
        context->data.uid = NULL;
    }
    if (LIKELY(attrs & ATTR_CMN_GRPID)) {
        context->data.gid = (gid_t *) buf;
        buf += sizeof(gid_t);
    } else {
        context->data.gid = NULL;
    }
    if (LIKELY(attrs & ATTR_CMN_ACCESSMASK)) {
        context->data.mode = (uint32_t *) buf;
        buf += sizeof(uint32_t);
    } else {
        context->data.mode = NULL;
    }
#    endif

    /* Set directory attributes. */
    attrs = context->data.returned->dirattr;
    if (attrs & ATTR_DIR_ENTRYCOUNT) {
        context->data.entrycount = (uint32_t *) buf;
        buf += sizeof(uint32_t);
    } else {
        context->data.entrycount = NULL;
    }

    /* Set file attributes. */
    attrs = context->data.returned->fileattr;
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
    if (attrs & ATTR_FILE_LINKCOUNT) {
        context->data.linkcount = (uint32_t *) buf;
        buf += sizeof(uint32_t);
    } else {
        context->data.linkcount = NULL;
    }
    if (attrs & ATTR_FILE_DEVTYPE) {
        context->data.devtype = (uint32_t *) buf;
        buf += sizeof(uint32_t);
    } else {
        context->data.devtype = NULL;
    }
#    endif
    if (attrs & ATTR_FILE_DATALENGTH) {
        context->data.datalength = (off_t *) buf;
        buf += sizeof(off_t);
    } else {
        context->data.datalength = NULL;
    }

    return ret;
}

static void
plat_dir_read_base(plat_dir_t *context)
{
    /* Get base directory attributes, including the child count. */
    context->attr_list.dirattr |= ATTR_DIR_ENTRYCOUNT;
    if (LIKELY(!fgetattrlist(context->find, &context->attr_list, context->attr_buf, context->attr_len, 0)))
        plat_dir_fill_attributes(context, context->attr_buf);
    else
        memset(&context->data, 0, sizeof(context->data));
    context->data.name = ".";

    /* Save the base directory's child count, or a sentinel value if it was not reported. */
    context->dir_entrycount = context->data.entrycount ? *context->data.entrycount : (uint32_t) -1;

    /* Don't get child count for child directories. */
    context->attr_list.dirattr &= ~ATTR_DIR_ENTRYCOUNT;
}

static inline int
plat_dir_open(plat_dir_t *context, const char *path)
{
    if (LIKELY(context->find != -1))
        close(context->find);

    /* Open directory for reading. */
    context->find = open(path, O_RDONLY, 0);
    if (UNLIKELY(context->find == -1))
        return 0;

    /* Initialize path buffer. */
    context->path_dir_len = strlen(path);
    size_t len            = context->path_dir_len + 1;
    if (len > context->path_len) {
        if (context->path)
            free(context->path);
        else if (len <= PATH_MAX)
            len = PATH_MAX + 1;
        context->path     = (char *) malloc(len);
        context->path_len = len;
    }
    memcpy(context->path, path, context->path_dir_len + 1);

    /* Initialize attribute buffer. */
    if (UNLIKELY(!context->attr_buf)) {
        context->attr_len = 131072;
        context->attr_buf = (uint8_t *) malloc(context->attr_len);
    }
    context->attr_ptr    = NULL;
    context->attr_remain = 0;

    /* Initialize attribute list with everything we should know about. */
    memset(&context->attr_list, 0, sizeof(context->attr_list));
    context->attr_list.bitmapcount = ATTR_BIT_MAP_COUNT;
    context->attr_list.commonattr  = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME | ATTR_CMN_ERROR |
                                     ATTR_CMN_OBJTYPE |
                                     ATTR_CMN_CRTIME | ATTR_CMN_MODTIME | ATTR_CMN_CHGTIME | ATTR_CMN_ACCTIME
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
                                     | ATTR_CMN_OWNERID | ATTR_CMN_GRPID | ATTR_CMN_ACCESSMASK
#    endif
                                     ;
    context->attr_list.fileattr    = 
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
                                     ATTR_FILE_LINKCOUNT | ATTR_FILE_DEVTYPE |
#    endif
                                     ATTR_FILE_DATALENGTH;

    /* Get attributes for the base directory separately, as . and .. are not included in getattrlistbulk. */
    plat_dir_read_base(context);

    return 1;
}

static inline void
plat_dir_close(plat_dir_t *context)
{
    if (context->find != -1)
        close(context->find);
    if (context->path)
        free(context->path);
    if (context->attr_buf)
        free(context->attr_buf);
    if (context->temp)
        free(context->temp);
}

static inline int
plat_dir_rewind(plat_dir_t *context)
{
    if (UNLIKELY(lseek(context->find, 0, SEEK_SET)))
        return 0;
    context->attr_remain = 0;
    plat_dir_read_base(context);
    return 1;
}

static inline size_t
plat_dir_count_children(plat_dir_t *context)
{
    if (context->dir_entrycount == (uint32_t) -1) {
        /* Undocumented behavior: ATTR_DIR_ENTRYCOUNT is not reported by some
           filesystems, such as SMB shares. Count children manually if so. */
        context->dir_entrycount = 0;
        lseek(context->find, 0, SEEK_SET);
        struct attrlist attr_list = { .commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME };
        if (UNLIKELY(!context->temp))
            context->temp = (uint8_t *) malloc(4096);
        int entries;
        while ((entries = getattrlistbulk(context->find, &attr_list, context->temp, 4096, 0)) > 0)
            context->dir_entrycount += entries;
        lseek(context->find, 0, SEEK_SET);
    }
    return context->dir_entrycount;
}

static inline int
plat_dir_read_entry(plat_dir_t *context, int follow_links)
{
    for (;;) {
        /* Fetch next attribute batch if required. */
        if (context->attr_remain <= 0) {
            context->attr_remain = getattrlistbulk(context->find, &context->attr_list, context->attr_buf, context->attr_len, 0);
            if (UNLIKELY(context->attr_remain <= 0))
                return 0;
            context->attr_ptr = context->attr_buf;
        }

        context->path[context->path_dir_len] = '\0';

        /* Fill attributes for this entry and move on to the next one. */
        context->attr_ptr += plat_dir_fill_attributes(context, context->attr_ptr);
        context->attr_remain--;

        /* If this entry is a symlink, follow it and fill the target's attributes instead. */
        if (LIKELY(context->data.objtype) && (*context->data.objtype == VLNK)) {
            if (!follow_links)
                continue;
            if (UNLIKELY(!context->temp))
                context->temp = (uint8_t *) malloc(4096);
            if (!getattrlistat(context->find, context->data.name, &context->attr_list, context->temp, 4096, 0))
                plat_dir_fill_attributes(context, context->temp);
        }

        return 1;
    }
}

#    define plat_dir_get_name(context)      ((context)->data.name)
#    define plat_dir_get_size(context)      (LIKELY((context)->data.datalength) ? *(context)->data.datalength : 0)
#    define PLAT_DIR_HAS_BIRTHTIME          1
#    define plat_dir_get_birthtime(context) (LIKELY((context)->data.crtime) ? (context)->data.crtime->tv_sec : 0)
#    define plat_dir_get_mtime(context)     (LIKELY((context)->data.mtime) ? (context)->data.mtime->tv_sec : 0)
#    define plat_dir_get_atime(context)     (LIKELY((context)->data.atime) ? (context)->data.atime->tv_sec : 0)
#    define plat_dir_get_ctime(context)     (LIKELY((context)->data.ctime) ? (context)->data.ctime->tv_sec : 0)
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
#        define plat_dir_get_mode(context)  (LIKELY((context)->data.mode) ? *(context)->data.mode : 0)
#        define plat_dir_get_nlink(context) (LIKELY((context)->data.linkcount) ? *(context)->data.linkcount : 0)
#        define plat_dir_get_uid(context)   (LIKELY((context)->data.uid) ? *(context)->data.uid : 0)
#        define plat_dir_get_gid(context)   (LIKELY((context)->data.gid) ? *(context)->data.gid : 0)
#        define plat_dir_get_dev(context)   (LIKELY((context)->data.devtype) ? *(context)->data.devtype : 0)
#    endif
#    define plat_dir_is_file(context)       (LIKELY((context)->data.objtype) && (*(context)->data.objtype == VREG))
#    define plat_dir_is_dir(context)        (LIKELY((context)->data.objtype) && (*(context)->data.objtype == VDIR))
#    define plat_dir_is_char(context)       (LIKELY((context)->data.objtype) && (*(context)->data.objtype == VCHR))
#    define plat_dir_is_block(context)      (LIKELY((context)->data.objtype) && (*(context)->data.objtype == VBLK))
#    define plat_dir_is_pipe(context)       (LIKELY((context)->data.objtype) && (*(context)->data.objtype == VFIFO))
#    define plat_dir_is_socket(context)     (LIKELY((context)->data.objtype) && (*(context)->data.objtype == VSOCK))
#    define plat_dir_is_hidden(context)     (plat_dir_get_name((context))[0] == '.')

static inline int
plat_dir_is_system(plat_dir_t *context)
{
    if (UNLIKELY(!context->data.objtype))
        return 0;
    fsobj_type_t objtype = *context->data.objtype;
    return (objtype == VCHR) || (objtype == VBLK) || (objtype == VFIFO) || (objtype == VSOCK);
}
#else
#    ifndef _LARGEFILE_SOURCE
#        define _LARGEFILE_SOURCE
#    endif
#    ifndef _LARGEFILE64_SOURCE
#        define _LARGEFILE64_SOURCE
#    endif
#    include <sys/stat.h>
#    include <limits.h>

typedef struct {
    char          *path;
    size_t         path_dir_len;
    size_t         path_len;
    DIR           *find;
    struct dirent *data;
    struct dirent  base_data;
    struct stat    stats;
    uint8_t        stats_valid;
} plat_dir_t;

/* Static initializer that puts a plat_dir_t in the "no directory open" state.
   Here the directory is held in a DIR * whose unopened sentinel is NULL, so a
   plain { 0 } is already correct; the macro exists for parity with the other
   platforms. */
#    define PLAT_DIR_INIT { 0 }

static inline int
plat_dir_open(plat_dir_t *context, const char *path)
{
    if (LIKELY(context->find))
        closedir(context->find);

    context->path_dir_len = strlen(path);
    size_t len            = context->path_dir_len + 1;
    if (len > context->path_len) {
        if (context->path)
            free(context->path);
        else if (len <= PATH_MAX)
            len = PATH_MAX + 1;
        context->path     = (char *) malloc(len);
        context->path_len = len;
    }
    memcpy(context->path, path, context->path_dir_len + 1);

    context->find = opendir(path);
    if (UNLIKELY(!context->find))
        return 0;

    context->stats_valid = !stat(path, &context->stats);
    if (UNLIKELY(!context->stats_valid || !S_ISDIR(context->stats.st_mode))) {
        closedir(context->find);
        context->find = NULL;
        return 0;
    }

    /* Represent the base directory as a synthetic '.' entry. d_type is left
       DT_UNKNOWN (zeroed by memset) since stats is already valid and all
       plat_dir_is_* macros fall through to the stat path when d_type is unknown. */
    memset(&context->base_data, 0, sizeof(context->base_data));
    strcpy(context->base_data.d_name, ".");
    context->data = &context->base_data;

    return 1;
}

static inline void
plat_dir_close(plat_dir_t *context)
{
    if (context->find)
        closedir(context->find);
    if (context->path)
        free(context->path);
}

static inline int
plat_dir_rewind(plat_dir_t *context)
{
    rewinddir(context->find);
    context->path[context->path_dir_len] = '\0';
    if (LIKELY(context->data != &context->base_data)) {
        context->data        = &context->base_data;
        context->stats_valid = !stat(context->path, &context->stats);
    }
    return 1;
}

static inline size_t
plat_dir_count_children(plat_dir_t *context)
{
    rewinddir(context->find);
    size_t ret = 0;
    struct dirent *data;
    while ((data = readdir(context->find))) {
        if (plat_dir_is_special_entry(data->d_name))
            continue;
        ret++;
    }
    plat_dir_rewind(context);
    return ret;
}

#ifdef __cplusplus
extern "C" {
#endif
extern const char *plat_dir_get_path(plat_dir_t *context);
#ifdef __cplusplus
}
#endif

static inline int
plat_dir_read_entry(plat_dir_t *context, int follow_links)
{
    context->path[context->path_dir_len] = '\0';
    context->stats_valid                 = (uint8_t) -1;
    struct dirent *data;
    while ((data = readdir(context->find))) {
        if (plat_dir_is_special_entry(data->d_name))
            continue;
        if (!follow_links) {
            context->data = data;
            /* Use lstat even if d_type is unavailable. */
            const int valid = !lstat(plat_dir_get_path(context), &context->stats);
            context->path[context->path_dir_len] = '\0';
            if (!valid || S_ISLNK(context->stats.st_mode))
                continue;
            context->stats_valid = 1;
        }
        break;
    }
    context->data = data;
    return !!data;
}

#    define plat_dir_get_name(context) ((context)->data->d_name)
#    define plat_dir_get_size(context) (plat_dir_stat((context))->st_size)
#    ifdef st_birthtime /* hack: assume the platform remaps st_birthtime at header level */
#        define PLAT_DIR_HAS_BIRTHTIME          1
#        define plat_dir_get_birthtime(context) (plat_dir_stat((context))->st_birthtime)
#    else
#        define plat_dir_get_birthtime(context) (0)
#    endif
#    define plat_dir_get_mtime(context) (plat_dir_stat((context))->st_mtime)
#    define plat_dir_get_atime(context) (plat_dir_stat((context))->st_atime)
#    define plat_dir_get_ctime(context) (plat_dir_stat((context))->st_ctime)
#    ifdef PLAT_DIR_EXTRA_ATTRIBUTES
#        define plat_dir_get_mode(context)  (plat_dir_stat((context))->st_mode)
#        define plat_dir_get_nlink(context) (plat_dir_stat((context))->st_nlink)
#        define plat_dir_get_uid(context)   (plat_dir_stat((context))->st_uid)
#        define plat_dir_get_gid(context)   (plat_dir_stat((context))->st_gid)
#        define plat_dir_get_dev(context)   (plat_dir_stat((context))->st_rdev)
#    endif

#    define plat_dir_is_file_stat(context)   (S_ISREG(plat_dir_stat((context))->st_mode))
#    define plat_dir_is_dir_stat(context)    (S_ISDIR(plat_dir_stat((context))->st_mode))
#    define plat_dir_is_char_stat(context)   (S_ISCHR(plat_dir_stat((context))->st_mode))
#    define plat_dir_is_block_stat(context)  (S_ISBLK(plat_dir_stat((context))->st_mode))
#    define plat_dir_is_pipe_stat(context)   (S_ISFIFO(plat_dir_stat((context))->st_mode))
#    define plat_dir_is_socket_stat(context) (S_ISSOCK(plat_dir_stat((context))->st_mode))

#    if defined(DT_UNKNOWN) && defined(DT_REG) && defined(DT_DIR)
#        define plat_dir_is_file(context)   (((context)->data->d_type == DT_REG) || (((context)->data->d_type == DT_UNKNOWN) && plat_dir_is_file_stat((context))))
#        define plat_dir_is_dir(context)    (((context)->data->d_type == DT_DIR) || (((context)->data->d_type == DT_UNKNOWN) && plat_dir_is_dir_stat((context))))
#        define plat_dir_is_char(context)   (((context)->data->d_type == DT_CHR) || (((context)->data->d_type == DT_UNKNOWN) && plat_dir_is_char_stat((context))))
#        define plat_dir_is_block(context)  (((context)->data->d_type == DT_BLK) || (((context)->data->d_type == DT_UNKNOWN) && plat_dir_is_block_stat((context))))
#        define plat_dir_is_pipe(context)   (((context)->data->d_type == DT_FIFO) || (((context)->data->d_type == DT_UNKNOWN) && plat_dir_is_pipe_stat((context))))
#        define plat_dir_is_socket(context) (((context)->data->d_type == DT_SOCK) || (((context)->data->d_type == DT_UNKNOWN) && plat_dir_is_socket_stat((context))))
#    else
#        define plat_dir_is_file   plat_dir_is_file_stat
#        define plat_dir_is_dir    plat_dir_is_dir_stat
#        define plat_dir_is_char   plat_dir_is_char_stat
#        define plat_dir_is_block  plat_dir_is_block_stat
#        define plat_dir_is_pipe   plat_dir_is_pipe_stat
#        define plat_dir_is_socket plat_dir_is_socket_stat
#    endif

#    define plat_dir_is_hidden(context) (plat_dir_get_name((context))[0] == '.')
#endif

static inline int
plat_dir_read(plat_dir_t *context)
{
    return plat_dir_read_entry(context, 1);
}

static inline int
plat_dir_read_no_links(plat_dir_t *context)
{
    return plat_dir_read_entry(context, 0);
}

#ifdef __cplusplus
extern "C" {
#endif

extern const char *plat_dir_get_path(plat_dir_t *context);

/* Lists the names of the regular files in a directory, links to them included, in no particular order.
   Returns how many there are, or -1 if the directory can't be read. plat_dir_free_list() frees the list. */
extern int  plat_dir_list_files(const char *path, char ***names);
extern void plat_dir_free_list(char **names, int count);

#ifdef __cplusplus
}
#endif

#ifdef plat_dir_is_file_stat
static inline struct stat *
plat_dir_stat(plat_dir_t *context)
{
    if (context->stats_valid > 1) {
        context->stats_valid = !stat(plat_dir_get_path(context), &context->stats);
        if (!context->stats_valid)
            memset(&context->stats, 0, sizeof(context->stats));
    }
    return &context->stats;
}

static inline int
plat_dir_is_system(plat_dir_t *context)
{
    mode_t mode = plat_dir_stat(context)->st_mode;
    return S_ISCHR(mode) || S_ISBLK(mode) || S_ISFIFO(mode) || S_ISSOCK(mode);
}
#endif

#endif /*PLAT_DIR_H*/
