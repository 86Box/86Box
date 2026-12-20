/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SND_OUTPUTS_H
#define SND_OUTPUTS_H

#include <stdio.h>
#include <string.h>

/* Keep the original key for the primary device. Numbered keys avoid
   splitting device names on punctuation. Preferences, if selected, comes
   first so only the primary name can be empty. */
static inline void
sound_outputs_load(ini_section_t section, const char *key, sound_output_list_t *list, int inherit)
{
    char suffix[96];
    const char *first = ini_section_get_string(section, key, "");

    memset(list, 0, sizeof(*list));
    snprintf(suffix, sizeof(suffix), "%s_default", key);
    if (!inherit || *first || ini_section_get_int(section, suffix, 0))
        snprintf(list->names[list->count++], sizeof(list->names[0]), "%s", first);

    for (int i = 1; i < SOUND_ROUTE_OUTPUTS; ++i) {
        snprintf(suffix, sizeof(suffix), "%s_output%d", key, i + 1);
        const char *name = ini_section_get_string(section, suffix, "");
        if (!*name)
            break;
        snprintf(list->names[list->count++], sizeof(list->names[0]), "%s", name);
    }
}

static inline void
sound_outputs_save(ini_section_t section, const char *key, const sound_output_list_t *list, int inherit)
{
    char suffix[96];
    if (inherit) {
        snprintf(suffix, sizeof(suffix), "%s_default", key);
        if (list->count && !list->names[0][0])
            ini_section_set_int(section, suffix, 1);
        else
            ini_section_delete_var(section, suffix);
    }
    for (int i = 0; i < SOUND_ROUTE_OUTPUTS; ++i) {
        const char *field = key;
        if (i) {
            snprintf(suffix, sizeof(suffix), "%s_output%d", key, i + 1);
            field = suffix;
        }
        if (i < list->count && list->names[i][0])
            ini_section_set_string(section, field, list->names[i]);
        else
            ini_section_delete_var(section, field);
    }
}
#endif
