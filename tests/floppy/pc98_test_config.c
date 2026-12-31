/* The standalone floppy tests have no machine configuration. */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>

ini_t
config_get_ini(void)
{
    return NULL;
}

ini_section_t
ini_find_section(ini_t ini, const char *name)
{
    (void) ini;
    (void) name;
    return NULL;
}

int
ini_section_get_int(ini_section_t section, const char *name, int def)
{
    (void) section;
    (void) name;
    return def;
}
