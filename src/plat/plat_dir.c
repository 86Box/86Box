/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Directory listing on top of the plat_dir.h iterator.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/plat_dir.h>

int
plat_dir_list_files(const char *path, char ***names)
{
    plat_dir_t context  = PLAT_DIR_INIT;
    char     **list     = NULL;
    int        count    = 0;
    int        capacity = 0;
    int        more;

    *names = NULL;
    if (!plat_dir_open(&context, path)) {
        plat_dir_close(&context);
        return -1;
    }

#ifdef _WIN32
    /* Opening reads the first entry already and plat_dir_read() goes on after it. It is ".", except in the
       root directory of a drive, which has none. */
    context.path[context.path_dir_len] = '\0';
    more = !plat_dir_is_special_entry(plat_dir_get_name(&context)) || plat_dir_read(&context);
#else
    more = plat_dir_read(&context);
#endif
    for (; more; more = plat_dir_read(&context)) {
#ifdef plat_dir_is_file_stat
        /* The directory entry of a link says nothing about what it leads to. */
        if (!plat_dir_is_file(&context) && (plat_dir_is_dir(&context) || !plat_dir_is_file_stat(&context)))
            continue;
#else
        if (!plat_dir_is_file(&context))
            continue;
#endif

        if (count == capacity) {
            char **grown = (char **) realloc(list, (size_t) (capacity + 64) * sizeof(char *));
            if (grown == NULL)
                break;
            list = grown;
            capacity += 64;
        }
        /* From the path, as plat_dir_get_name() gives the name of a link's target on Windows. */
        list[count] = strdup(&plat_dir_get_path(&context)[context.path_dir_len + 1]);
        if (list[count] == NULL)
            break;
        count++;
    }
    plat_dir_close(&context);

    if (more) {
        /* Out of memory. */
        plat_dir_free_list(list, count);
        return -1;
    }
    *names = list;
    return count;
}

void
plat_dir_free_list(char **names, int count)
{
    for (int i = 0; i < count; i++)
        free(names[i]);
    free(names);
}
