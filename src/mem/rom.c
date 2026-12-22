/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Handling of ROM image files.
 *
 * NOTES:   - pc2386 BIOS is corrupt (JMP at F000:FFF0 points to RAM)
 *          - pc2386 video BIOS is underdumped (16k instead of 24k)
 *          - c386sx16 BIOS fails checksum
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2018-2019 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/flash.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/machine.h>
#include <86box/m_xt_xi8088.h>

#ifdef ENABLE_ROM_LOG
int rom_do_log = ENABLE_ROM_LOG;

static void
rom_log(const char *fmt, ...)
{
    va_list ap;

    if (rom_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define rom_log(fmt, ...)
#endif

static void
add_path(rom_path_t *list, const char *path)
{
    rom_path_t *rom_path = calloc(1, sizeof(rom_path_t));

    /* Save the path, turning it into absolute if needed. */
    if (!path_abs((char *) path)) {
        plat_getcwd(rom_path->path, sizeof(rom_path->path));
        path_append_filename(rom_path->path, rom_path->path, path);
    } else {
        strncpy(rom_path->path, path, sizeof(rom_path->path) - 1);
    }

    /* Ensure the path ends with a separator. */
    path_slash(rom_path->path);

    /* Iterate to the end of the list. */
    if (list->path[0] != '\0') {
        while (1) {
            /* Check for duplicates. */
            if (!strcmp(list->path, rom_path->path)) {
                free(rom_path);
                return;
            }
            if (list->next == NULL)
                break;
            list = list->next;
        }

        /* Add the new entry. */
        list->next = rom_path;
    } else {
        /* Set path on the first entry. */
        memcpy(list, rom_path, sizeof(rom_path_t));
        free(rom_path);
    }
}

void
rom_add_path(const char *path)
{
    add_path(&rom_paths, path);
}

void
asset_add_path(const char *path)
{
    add_path(&asset_paths, path);
}

static int
rom_check(const char *fn)
{
    FILE *fp = NULL;
    int ret = 0;
    char last = fn[strlen(fn) - 1];

    if ((last == '/') || (last == '\\'))
        ret = plat_dir_check((char *) fn);
    else {
        fp = fopen(fn, "rb");
        ret = (fp != NULL);
        if (fp != NULL)
            fclose(fp);
    }

    return ret;
}

void
rom_get_full_path(char *dest, const char *fn)
{
    char temp[1024] = { 0 };

    dest[0] = 0x00;

    if (!strncmp(fn, "roms/", 5)) {
        /* Relative path */
        for (rom_path_t *rom_path = &rom_paths; rom_path != NULL; rom_path = rom_path->next) {
            path_append_filename(temp, rom_path->path, fn + 5);

            if (rom_check(temp)) {
                strcpy(dest, temp);
                return;
            }
        }

        return;
    } else {
        /* Absolute path */
        strcpy(dest, fn);
    }
}

void
asset_get_full_path(char *dest, const char *fn)
{
    char temp[1024] = { 0 };

    dest[0] = 0x00;

    if (!strncmp(fn, "assets/", 7)) {
        /* Relative path */
        for (rom_path_t *asset_path = &asset_paths; asset_path != NULL; asset_path = asset_path->next) {
            path_append_filename(temp, asset_path->path, fn + 7);

            if (rom_check(temp)) {
                strcpy(dest, temp);
                return;
            }
        }

        return;
    } else {
        /* Absolute path */
        strcpy(dest, fn);
    }
}

FILE *
rom_fopen(const char *fn, char *mode)
{
    char        temp[1024];
    FILE       *fp = NULL;

    if ((fn == NULL) || (mode == NULL))
        return NULL;

    if (!strncmp(fn, "roms/", 5)) {
        /* Relative path */
        for (rom_path_t *rom_path = &rom_paths; rom_path != NULL; rom_path = rom_path->next) {
            path_append_filename(temp, rom_path->path, fn + 5);

            if ((fp = plat_fopen(temp, mode)) != NULL)
                return fp;
        }

        return fp;
    } else {
        /* Absolute path */
        return plat_fopen(fn, mode);
    }
}

/* Optional native-file fallback for the installed Qt asset pack. */
int (*asset_pack_path)(const char *, char *, int) = NULL;

FILE *
asset_fopen(const char *fn, char *mode)
{
    char        temp[1024];
    FILE       *fp = NULL;

    if ((fn == NULL) || (mode == NULL))
        return NULL;

    if (!strncmp(fn, "assets/", 7)) {
        /* Relative path */
        for (rom_path_t *asset_path = &asset_paths; asset_path != NULL; asset_path = asset_path->next) {
            path_append_filename(temp, asset_path->path, fn + 7);

            if ((fp = plat_fopen(temp, mode)) != NULL)
                return fp;
        }

        if (asset_pack_path && !strcmp(mode, "rb") && asset_pack_path(fn, temp, sizeof(temp)))
            return plat_fopen(temp, mode);
        return fp;
    } else {
        /* Absolute path */
        return plat_fopen(fn, mode);
    }
}

int
rom_getfile(const char *fn, char *s, int size)
{
    char        temp[1024];

    if (!strncmp(fn, "roms/", 5)) {
        /* Relative path */
        for (rom_path_t *rom_path = &rom_paths; rom_path != NULL; rom_path = rom_path->next) {
            path_append_filename(temp, rom_path->path, fn + 5);

            if (plat_file_check(temp)) {
                strncpy(s, temp, size);
                return 1;
            }
        }

        return 0;
    } else {
        /* Absolute path */
        if (plat_file_check(fn)) {
            strncpy(s, fn, size);
            return 1;
        }

        return 0;
    }
}

int
asset_getfile(const char *fn, char *s, int size)
{
    char        temp[1024];

    if (!strncmp(fn, "assets/", 7)) {
        /* Relative path */
        for (rom_path_t *asset_path = &asset_paths; asset_path != NULL; asset_path = asset_path->next) {
            path_append_filename(temp, asset_path->path, fn + 7);

            if (plat_file_check(temp)) {
                strncpy(s, temp, size);
                return 1;
            }
        }

        return asset_pack_path && asset_pack_path(fn, s, size);
    } else {
        /* Absolute path */
        if (plat_file_check(fn)) {
            strncpy(s, fn, size);
            return 1;
        }

        return 0;
    }
}

int
rom_present(const char *fn)
{
    char temp[1024];

    if (fn == NULL)
        return 0;

    if (!strncmp(fn, "roms/", 5)) {
        /* Relative path */
        for (rom_path_t *rom_path = &rom_paths; rom_path != NULL; rom_path = rom_path->next) {
            path_append_filename(temp, rom_path->path, fn + 5);

            if (plat_file_check(temp))
                return 1;
        }

        return 0;
    } else {
        /* Absolute path */
        return plat_file_check(fn);
    }
}

int
asset_present(const char *fn)
{
    char temp[1024];

    if (fn == NULL)
        return 0;

    if (!strncmp(fn, "assets/", 7)) {
        /* Relative path */
        for (rom_path_t *asset_path = &asset_paths; asset_path != NULL; asset_path = asset_path->next) {
            path_append_filename(temp, asset_path->path, fn + 7);

            if (plat_file_check(temp))
                return 1;
        }

        return 0;
    } else {
        /* Absolute path */
        return plat_file_check(fn);
    }
}

uint8_t
rom_read(uint32_t addr, void *priv)
{
    const rom_t *rom = (rom_t *) priv;

#ifdef ROM_TRACE
    if (rom->mapping.base == ROM_TRACE)
        rom_log("ROM: read byte from BIOS at %06lX\n", addr);
#endif

    if (addr < rom->mapping.base)
        return 0xff;
    if (addr >= (rom->mapping.base + rom->sz))
        return 0xff;
    return (rom->rom[(addr - rom->mapping.base) & rom->mask]);
}

uint16_t
rom_readw(uint32_t addr, void *priv)
{
    rom_t *rom = (rom_t *) priv;

#ifdef ROM_TRACE
    if (rom->mapping.base == ROM_TRACE)
        rom_log("ROM: read word from BIOS at %06lX\n", addr);
#endif

    if (addr < (rom->mapping.base - 1))
        return 0xffff;
    if (addr >= (rom->mapping.base + rom->sz))
        return 0xffff;
    return (*(uint16_t *) &rom->rom[(addr - rom->mapping.base) & rom->mask]);
}

uint32_t
rom_readl(uint32_t addr, void *priv)
{
    rom_t *rom = (rom_t *) priv;

#ifdef ROM_TRACE
    if (rom->mapping.base == ROM_TRACE)
        rom_log("ROM: read long from BIOS at %06lX\n", addr);
#endif

    if (addr < (rom->mapping.base - 3))
        return 0xffffffff;
    if (addr >= (rom->mapping.base + rom->sz))
        return 0xffffffff;
    return (*(uint32_t *) &rom->rom[(addr - rom->mapping.base) & rom->mask]);
}

void
rom_write(uint32_t addr, uint8_t val, void *priv)
{
    const rom_t *rom = (rom_t *) priv;

#ifdef ROM_TRACE
    if (rom->mapping.base == ROM_TRACE)
        rom_log("ROM: write byte from BIOS at %06lX\n", addr);
#endif

    if (addr < rom->mapping.base)
        return;
    if (addr >= (rom->mapping.base + rom->sz))
        return;
    rom->rom[(addr - rom->mapping.base) & rom->mask] = val;
}

void
rom_writew(uint32_t addr, uint16_t val, void *priv)
{
    rom_t *rom = (rom_t *) priv;

#ifdef ROM_TRACE
    if (rom->mapping.base == ROM_TRACE)
        rom_log("ROM: write word from BIOS at %06lX\n", addr);
#endif

    if (addr < (rom->mapping.base - 1))
        return;
    if (addr >= (rom->mapping.base + rom->sz))
        return;
    *(uint16_t *) &rom->rom[(addr - rom->mapping.base) & rom->mask] = val;
}

void
rom_writel(uint32_t addr, uint32_t val, void *priv)
{
    rom_t *rom = (rom_t *) priv;

#ifdef ROM_TRACE
    if (rom->mapping.base == ROM_TRACE)
        rom_log("ROM: write long from BIOS at %06lX\n", addr);
#endif

    if (addr < (rom->mapping.base - 3))
        return;
    if (addr >= (rom->mapping.base + rom->sz))
        return;
    *(uint32_t *) &rom->rom[(addr - rom->mapping.base) & rom->mask] = val;
}

int
rom_load_linear_oddeven(const char *fn, uint32_t addr, int sz, int off, uint8_t *ptr)
{
    FILE *fp = rom_fopen(fn, "rb");

    if (fp == NULL) {
        rom_log("ROM: image '%s' not found\n", fn);
        return 0;
    }

    /* Make sure we only look at the base-256K offset. */
    if (addr >= 0x80000)
        addr = 0;
    else
        addr &= 0x07ffff;

    if (ptr != NULL) {
        if (fseek(fp, off, SEEK_SET) == -1)
            fatal("rom_load_linear(): Error seeking to the beginning of the file\n");
        for (int i = 0; i < (sz >> 1); i++) {
            if (fread(ptr + (addr + (i << 1)), 1, 1, fp) != 1)
                fatal("rom_load_linear(): Error reading even data\n");
        }
        for (int i = 0; i < (sz >> 1); i++) {
            if (fread(ptr + (addr + (i << 1) + 1), 1, 1, fp) != 1)
                fatal("rom_load_linear(): Error reading odd data\n");
        }
    }

    if (fp != NULL)
        (void) fclose(fp);

    return 1;
}

/* Load a ROM BIOS from its chips, linear mode. */
int
rom_load_linear(const char *fn, uint32_t addr, int sz, int off, uint8_t *ptr)
{
    FILE *fp = rom_fopen(fn, "rb");

    if (fp == NULL) {
        rom_log("ROM: image '%s' not found\n", fn);
        return 0;
    }

    /* Make sure we only look at the base-256K offset. */
    if (addr >= 0x80000)
        addr = 0;
    else
        addr &= 0x07ffff;

    if (ptr != NULL) {
        if (fseek(fp, off, SEEK_SET) == -1)
            fatal("rom_load_linear(): Error seeking to the beginning of the file\n");
        if (fread(ptr + addr, 1, sz, fp) > sz)
            fatal("rom_load_linear(): Error reading data\n");
    }

    if (fp != NULL)
        (void) fclose(fp);

    return 1;
}

/* Load a ROM BIOS from its chips, linear mode with high bit flipped. */
int
rom_load_linear_inverted(const char *fn, uint32_t addr, int sz, int off, uint8_t *ptr)
{
    FILE *fp = rom_fopen(fn, "rb");

    if (fp == NULL) {
        rom_log("ROM: image '%s' not found\n", fn);
        return 0;
    }

    /* Make sure we only look at the base-256K offset. */
    if (addr >= 0x80000) {
        addr = 0;
    } else {
        addr &= 0x07ffff;
    }

    (void) fseek(fp, 0, SEEK_END);
    if (ftell(fp) < sz) {
        (void) fclose(fp);
        return 0;
    }

    if (ptr != NULL) {
        if (fseek(fp, off, SEEK_SET) == -1)
            fatal("rom_load_linear_inverted(): Error seeking to the beginning of the file\n");
        if (fread(ptr + addr + 0x10000, 1, 0x10000, fp) > 0x10000)
            fatal("rom_load_linear_inverted(): Error reading the upper half of the data\n");
        if (fread(ptr + addr, 1, 0x10000, fp) > 0x10000)
            fatal("rom_load_linear_inverted(): Error reading the lower half of the data\n");
        if (sz == 0x40000) {
            if (fread(ptr + addr + 0x30000, 1, 0x10000, fp) > 0x10000)
                fatal("rom_load_linear_inverted(): Error reading the upper half of the data\n");
            if (fread(ptr + addr + 0x20000, 1, 0x10000, fp) > 0x10000)
                fatal("rom_load_linear_inverted(): Error reading the lower half of the data\n");
        }
    }

    if (fp != NULL)
        (void) fclose(fp);

    return 1;
}

/* Load a ROM BIOS from its chips, interleaved mode. */
int
rom_load_interleaved(const char *fnl, const char *fnh, uint32_t addr, int sz, int off, uint8_t *ptr)
{
    FILE *fpl = rom_fopen(fnl, "rb");
    FILE *fph = rom_fopen(fnh, "rb");

    if (fpl == NULL || fph == NULL) {
        if (fpl == NULL)
            rom_log("ROM: image '%s' not found\n", fnl);
        else
            (void) fclose(fpl);
        if (fph == NULL)
            rom_log("ROM: image '%s' not found\n", fnh);
        else
            (void) fclose(fph);

        return 0;
    }

    /* Make sure we only look at the base-256K offset. */
    if (addr >= 0x80000) {
        addr = 0;
    } else {
        addr &= 0x07ffff;
    }

    if (ptr != NULL) {
        (void) fseek(fpl, off, SEEK_SET);
        (void) fseek(fph, off, SEEK_SET);
        for (int c = 0; c < sz; c += 2) {
            ptr[addr + c]     = fgetc(fpl) & 0xff;
            ptr[addr + c + 1] = fgetc(fph) & 0xff;
        }
    }

    if (fph != NULL)
        (void) fclose(fph);
    if (fpl != NULL)
        (void) fclose(fpl);

    return 1;
}

static int
rom_load_interleaved_quad(const char *fn1, const char *fn2, const char *fn3,
                          const char *fn4, uint32_t addr, int sz, int off, uint8_t *ptr)
{
    const char *fn[4] = { fn1, fn2, fn3, fn4 };
    FILE       *fp[4] = { NULL, NULL, NULL, NULL };
    int         ok    = 1;

    for (int i = 0; i < 4; i++) {
        if ((fp[i] = rom_fopen(fn[i], "rb")) == NULL) {
            rom_log("ROM: image '%s' not found\n", fn[i]);
            ok = 0;
        }
    }

    if (!ok) {
        for (int i = 0; i < 4; i++) {
            if (fp[i] != NULL)
                (void) fclose(fp[i]);
        }

        return 0;
    }

    /* Make sure we only look at the base-256K offset. */
    if (addr >= 0x80000) {
        addr = 0;
    } else {
        addr &= 0x07ffff;
    }

    if (ptr != NULL) {
        for (int i = 0; i < 4; i++)
            (void) fseek(fp[i], off, SEEK_SET);

        for (int c = 0; c < sz; c += 4) {
            ptr[addr + c]     = fgetc(fp[0]) & 0xff;
            ptr[addr + c + 1] = fgetc(fp[1]) & 0xff;
            ptr[addr + c + 2] = fgetc(fp[2]) & 0xff;
            ptr[addr + c + 3] = fgetc(fp[3]) & 0xff;
        }
    }

    for (int i = 0; i < 4; i++)
        (void) fclose(fp[i]);

    return 1;
}

static int
bios_normalize(int n, int up)
{
    /* 0x2000 -> 0x0000; 0x4000 -> 0x4000; 0x6000 -> 0x4000 */
    int temp_n = n & ~MEM_GRANULARITY_MASK;

    /* 0x2000 -> 0x4000; 0x4000 -> 0x4000; 0x6000 -> 0x8000 */
    if (up && (n % MEM_GRANULARITY_SIZE))
        temp_n += MEM_GRANULARITY_SIZE;

    return temp_n;
}

static uint8_t *
rom_reset(uint32_t addr, int sz)
{
    biosaddr = bios_normalize(addr, 0);
    biosmask = bios_normalize(sz, 1) - 1;
    if ((biosaddr + biosmask) > 0x000fffff)
        biosaddr = 0x000fffff - biosmask;

    rom_log("Load BIOS: %i bytes at %08X-%08X\n", biosmask + 1, biosaddr, biosaddr + biosmask);

    /* If not done yet, allocate a 128KB buffer for the BIOS ROM. */
    if (rom != NULL) {
        rom_log("ROM allocated, freeing...\n");
        free(rom);
        rom = NULL;
    }
    rom_log("Allocating ROM...\n");
    rom = (uint8_t *) calloc(1, biosmask + 1);
    rom_log("Filling ROM with FF's...\n");
    memset(rom, 0xff, biosmask + 1);

    return rom;
}

uint8_t
bios_read(uint32_t addr, UNUSED(void *priv))
{
    uint8_t ret = 0xff;

    addr &= 0x000fffff;

    if ((addr >= biosaddr) && (addr <= (biosaddr + biosmask)))
        ret = rom[addr - biosaddr];

    return ret;
}

uint16_t
bios_readw(uint32_t addr, UNUSED(void *priv))
{
    uint16_t ret = 0xffff;

    addr &= 0x000fffff;

    if ((addr >= biosaddr) && (addr <= (biosaddr + biosmask)))
        ret = *(uint16_t *) &rom[addr - biosaddr];

    return ret;
}

uint32_t
bios_readl(uint32_t addr, UNUSED(void *priv))
{
    uint32_t ret = 0xffffffff;

    addr &= 0x000fffff;

    if ((addr >= biosaddr) && (addr <= (biosaddr + biosmask)))
        ret = *(uint32_t *) &rom[addr - biosaddr];

    return ret;
}

static void
bios_add(void)
{
    int temp_cpu_type;
    int temp_cpu_16bitbus = 1;
    int temp_is286 = 0;

    if (/*AT && */ cpu_s) {
        temp_cpu_type     = cpu_s->cpu_type;
        temp_cpu_16bitbus = (temp_cpu_type == CPU_286 || temp_cpu_type == CPU_386SX || temp_cpu_type == CPU_486SLC || temp_cpu_type == CPU_IBM386SLC || temp_cpu_type == CPU_IBM486SLC);
        temp_is286        = (temp_cpu_type >= CPU_286);
    }

    if (biosmask > 0x1ffff) {
        /* 256k+ BIOS'es only have low mappings at E0000-FFFFF. */
        mem_mapping_add(&bios_mapping, 0xe0000, 0x20000,
                        bios_read, bios_readw, bios_readl,
                        NULL, NULL, NULL,
                        &rom[biosmask + 1 - 0x20000], MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM | MEM_MAPPING_ROMCS, 0);

        mem_set_mem_state_both(0x0e0000, 0x20000,
                               MEM_READ_ROMCS | MEM_WRITE_ROMCS);
    } else {
        mem_mapping_add(&bios_mapping, biosaddr, biosmask + 1,
                        bios_read, bios_readw, bios_readl,
                        NULL, NULL, NULL,
                        rom, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM | MEM_MAPPING_ROMCS, 0);

        mem_set_mem_state_both(biosaddr, biosmask + 1,
                               MEM_READ_ROMCS | MEM_WRITE_ROMCS);
    }

    if (temp_is286) {
        mem_mapping_add(&bios_high_mapping, biosaddr | (temp_cpu_16bitbus ? 0x00f00000 : 0xfff00000), biosmask + 1,
                        bios_read, bios_readw, bios_readl,
                        NULL, NULL, NULL,
                        rom, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM | MEM_MAPPING_ROMCS, 0);

        mem_set_mem_state_both(biosaddr | (temp_cpu_16bitbus ? 0x00f00000 : 0xfff00000), biosmask + 1,
                               MEM_READ_ROMCS | MEM_WRITE_ROMCS);
    }
}

/* These four are for loading the BIOS. */
int
bios_load(const char *fn1, const char *fn2, uint32_t addr, int sz, int off, int flags)
{
    uint8_t  ret = 0;
    uint8_t *ptr = NULL;
    int      old_sz = sz;

    /*
        f0000, 65536 = prepare 64k rom starting at f0000, load 64k bios at 0000
        fe000, 65536 = prepare 64k rom starting at f0000, load 8k bios at e000
        fe000, 49152 = prepare 48k rom starting at f4000, load 8k bios at a000
        fe000, 8192 = prepare 16k rom starting at fc000, load 8k bios at 2000
     */
    if (!bios_only)
        ptr = (flags & FLAG_AUX) ? rom : rom_reset(addr, sz);
    else
        return (!fn1 || rom_present(fn1)) && (!fn2 || rom_present(fn2));

    if (!(flags & FLAG_AUX) && ((addr + sz) > 0x00100000))
        sz = 0x00100000 - addr;

#ifdef ENABLE_ROM_LOG
    rom_log("biosaddr = %08X\n", biosaddr);
    rom_log("%sing %i bytes of %sBIOS starting with ptr[%08X] (ptr = %08X)\n", (bios_only) ? "Check" : "Load", sz, (flags & FLAG_AUX) ? "auxiliary " : "", addr - biosaddr, ptr);
#endif

    if (flags & FLAG_INT)
        ret = rom_load_interleaved(fn1, fn2, addr - biosaddr, sz, off, ptr);
    else {
        if (flags & FLAG_INV)
            ret = rom_load_linear_inverted(fn1, addr - biosaddr, sz, off, ptr);
        else
            ret = rom_load_linear(fn1, addr - biosaddr, sz, off, ptr);
    }

    if ((flags & FLAG_REP) && (old_sz >= 65536) && (sz < old_sz)) {
        old_sz /= sz;
        for (int i = 0; i < (old_sz - 1); i++) {
            rom_log("Copying ptr[%08X] to ptr[%08X]\n", addr - biosaddr, i * sz);
            memcpy(&(ptr[i * sz]), &(ptr[addr - biosaddr]), sz);
        }
    }

    if (ret && !(flags & FLAG_AUX))
        bios_add();

    return ret;
}

int
bios_load_quad(const char *fn1, const char *fn2, const char *fn3, const char *fn4,
               uint32_t addr, int sz, int off)
{
    uint8_t  ret = 0;
    uint8_t *ptr = NULL;

    if (!bios_only)
        ptr = rom_reset(addr, sz);
    else
        return (!fn1 || rom_present(fn1)) && (!fn2 || rom_present(fn2)) &&
               (!fn3 || rom_present(fn3)) && (!fn4 || rom_present(fn4));

    if ((addr + sz) > 0x00100000)
        sz = 0x00100000 - addr;

#ifdef ENABLE_ROM_LOG
    rom_log("biosaddr = %08X\n", biosaddr);
    rom_log("%sing %i bytes of quad BIOS starting with ptr[%08X] (ptr = %08X)\n", (bios_only) ? "Check" : "Load", sz, addr - biosaddr, ptr);
#endif

    ret = rom_load_interleaved_quad(fn1, fn2, fn3, fn4, addr - biosaddr, sz, off, ptr);

    if (ret)
        bios_add();

    return ret;
}

static void
rom_fscanf(FILE *stream, char *dest)
{
    int i = 0;

    while (1) {
        const int  temp  = fgetc(stream);
        if (temp == EOF)
            break;

        const char tempb = (char) temp;
        if (tempb == 0x00)
            break;
        else
            dest[i++] = tempb;
    }
}

static int
bios_load_intel_file(const char *fn1, char *next_fn,
                     char **nfn,
                     uint32_t *total_size, uint32_t *total_size2,
                     int *offs, int *next,
                     const int first, const int sz,
                     const int invert)
{
    uint8_t     desc[256]    = { 0 };
    uint8_t     type[256]    = { 0 };
    uint8_t     date[256]    = { 0 };
    uint8_t     ver[256]     = { 0 };
    uint8_t     fn[256]      = { 0 };
    uint32_t    next_offs    = 0x00000000;
    uint32_t    temp         = 0x00000000;
    uint32_t    pos          = 0x00000000;
    uint32_t    size         = 0x00000000;
    uint16_t    word         = 0x0000;
    const char *fn_ex        = first ? fn1 : (const char *) next_fn;
    int         ret          = 1;

    memcpy(fn, fn_ex, MIN(strlen(fn_ex), 255));

    if (first) {
        uint32_t    fn_offs      = 0x00000000;

        for (int i = ((int) strlen(fn1) - 1); i >= 0; i--) {
            if ((fn1[i] == '/') || (fn1[i] == '\\')) {
                fn_offs = i + 1;
                break;
            }
        }
        strncpy((char *) next_fn, fn1, 255);
        *nfn = (char *) &(next_fn[fn_offs]);
    }

    /* Open the file. */
    FILE *f = rom_fopen((char *) fn, "rb");
    if (f == NULL) {
         rom_log("BIOS: File \"%s\" not found\n", (char *) fn);
         return 0;
    }
    rom_log("BIOS: File \"%s\" found\n", (char *) fn);

    /* Seek to the beginning of the file. */
    fseek(f, 0x00000000, SEEK_SET);
    /* Read the description string. */
    rom_fscanf(f, (char *) desc);
    rom_log("BIOS: Description: \"%s\"\n", (const char *) desc);
    /* The next offset appears to always be 0x00000020. */
    next_offs = 0x00000020;
    rom_log("BIOS: Next offset: %08X (description length: %08X)\n", next_offs, (int) strlen((const char *) desc));

    /* Seek to where the total length is. */
    fseek(f, (long) next_offs + 0x00000001, SEEK_SET);

    /* Read it into the temp variable. */
    (void) !fread(&temp, 4, 1, f);

    if (first) {
        /* Set total_size to it. */
        if (temp > sz) {
        /* Size bigger than the expected total. */
            rom_log("BIOS: File \"%s\" is for a ROM bigger than the expected total size of %08X bytes\n",
                    (char *) fn, sz);
            fclose(f);
            return 0;
        } else
            *total_size = temp;
    } else if (temp != *total_size) {
        /* Mismatching file. */
        rom_log("BIOS: File \"%s\" has a mismatching total size of %08X bytes\n",
                (char *) fn, temp);
        fclose(f);
        return 0;
    }

    /* Set total_size to it. */
    if (first) {
        *total_size = temp;
        if ((*total_size & 0x0000ffff) == 0x00000000)
            *total_size2 = *total_size;
        else
            /* Round upwards. */
            *total_size2 = (*total_size & 0xffff0000) + 0x00010000;
    }
    rom_log("BIOS: Total size: %08X bytes (adjusted: %08X bytes)\n",
            *total_size, *total_size2);

    /* Seek to where the type string is. */
    fseek(f, (long) next_offs + 0x00000008, SEEK_SET);
    /* Read the type string. */
    rom_fscanf(f, (char *) type);
    rom_log("BIOS: Type: \"%s\"\n", (const char *) type);
    /* Calculate the next offset. */
    next_offs += ((strlen((const char *) type) + 0x00000009) & ~0x0000000f) + 0x00000010;
    rom_log("BIOS: Next offset: %08X\n", next_offs);

    /* Seek to the next offset. */
    fseek(f, (long) next_offs, SEEK_SET);
    /* Read the date string. */
    rom_fscanf(f, (char *) date);
    rom_log("BIOS: Date: \"%s\"\n", (const char *) date);
    /* Calculate the next offset. */
    next_offs += ((strlen((const char *) date) + 0x00000001) & ~0x0000000f) + 0x00000010;
    rom_log("BIOS: Next offset: %08X\n", next_offs);

    /* Seek to the next offset. */
    fseek(f, (long) next_offs, SEEK_SET);
    /* Read the position. */
    (void) !fread(&pos, 4, 1, f);

    /* Seek to the next offset. */
    fseek(f, (long) next_offs + 0x00000004, SEEK_SET);
    /* Read the size. */
    (void) !fread(&size, 4, 1, f);

    /* Seek to the next offset. */
    fseek(f, (long) next_offs + 0x00000008, SEEK_SET);
    /* Read the word. */
    (void) !fread(&word, 2, 1, f);
    /* Mark if there is a next file on the list. */
    *next = ((word & 0xff00) == 0x0000);
    /* Calculate the next offset. */
    next_offs += 0x00000010;

    /* Seek to the next offset. */
    fseek(f, (long) next_offs, SEEK_SET);
    /* Read the next file name string. */
    rom_fscanf(f, *nfn);
    if (*next) {
        if (strncasecmp(next_fn, (char *) fn, strlen((char *) fn) - 1) != 0) {
            rom_log("BIOS: File \"%s\" is followed by the mismatchingly named file \"%s\"\n",
                    (char *) fn, (char *) next_fn);
            fclose(f);
            return 0;
        }
        memcpy(next_fn, fn, strlen((char *) fn) - 1);
        char *ch = &(next_fn[strlen((char *) fn) - 1]);
        if (((*ch & ~0xdf) >= 0x40) && ((*ch & ~0xdf) >= 0x5a)) {
            const char ch2 = (char) (*(ch - 1) & ((char) 0x20));
            *ch &= (char) 0xdf;
            *ch = (char) (*ch | ch2);
        }
        rom_log("BIOS: %08X bytes at position %08X, followed by file \"%s\"\n",
               size, pos, (const char *) next_fn);
    } else {
        rom_log("BIOS: %08X bytes at position %08X, finishing the ROM\n",
                size, pos);
    }
    /* Calculate the next offset. */
    next_offs += ((strlen(*nfn) + 0x00000001) & ~0x0000000f) + 0x00000010;
    rom_log("BIOS: Next offset: %08X\n", next_offs);

    /* Seek to the next offset. */
    fseek(f, (long) next_offs, SEEK_SET);
    /* Read the version string. */
    rom_fscanf(f, (char *) ver);
    rom_log("BIOS: Version: \"%s\"\n", (const char *) ver);
    /* Calculate the next offset. */
    next_offs += ((strlen((const char *) ver) + 0x00000001) & ~0x0000000f) + 0x00000010;
    rom_log("BIOS: Next offset: %08X\n", next_offs);
    fclose(f);

    if (first)
        /* Remember the offset at which the actual data starts. */
        *offs = (int) next_offs;
    else if (*offs != next_offs) {
        /* Mismatching file. */
        rom_log("BIOS: File \"%s\" has a mismatching header size of %08X bytes\n",
                (char *) fn, *offs);
        return 0;
    }
    rom_log("BIOS: Header size: %08X bytes\n", *offs);

    if (!bios_only) {
        const uint32_t xor = invert ? 0x00010000 : 0x00000000;
        if (first) {
            rom_log("bios_load_linear(fn, 0x%08x, %i, off);\n", ((0x00100000 - *total_size2) + pos) ^ xor, sz);
            ret = bios_load_linear((char *) fn, ((0x00100000 - *total_size2) + pos) ^ xor, sz, *offs);
            rom_log("BIOS: Loaded %08X bytes at offset %08X, for a total size of %08X bytes\n",
                  size, ((0x00100000 - *total_size2) + pos) ^ xor, sz);
        } else {
            rom_log("bios_load_aux_linear(fn, 0x%08x, %i, off);\n", ((0x00100000 - *total_size2) + pos) ^ xor, size);
            ret = bios_load_aux_linear((char *) fn, ((0x00100000 - *total_size2) + pos) ^ xor, size, *offs);
            rom_log("BIOS: Loaded %08X bytes as auxiliary at offset %08X\n",
                  size, ((0x00100000 - *total_size2) + pos) ^ xor);
        }
        if (ret == 0) {
            rom_log("BIOS: Failed to load file \"%s\"\n", (char *) fn);
            return 0;
        }
    }
    rom_log("=================================\n");

    return ret;
}

int
bios_load_intel(const char *fn1, const char *fn2, const int sz, const int invert)
{
    int      next         = 1;
    int      offs         = 0x00000000;
    int      ret          = 1;
    int      first        = 1;
    uint32_t total_size   = 0x00000000;
    uint32_t total_size2  = 0x00000000;
    uint8_t  next_fn[256] = { 0 };
    char *   nfn          = NULL;

    while (next) {
        ret = ret && bios_load_intel_file(fn1, (char *) next_fn, &nfn, &total_size,
                                          &total_size2, &offs, &next, first, sz, invert);

        first = 0;

        if (ret == 0)
            return ret;
    }

    if ((fn2 != NULL) && (strlen(fn2) > 0)) {
        FILE *f = rom_fopen(fn2, "rb");
        if (f == NULL) {
            rom_log("BIOS: File \"%s\" not found\n", fn2);
            return 0;
        }
        rom_log("BIOS: File \"%s\" found\n", fn2);

        fseek(f, 0, SEEK_END);
        uint32_t bb_size = ftell(f);

        fclose(f);

        /* Some boot block files (.BBO) carry the same header as the rest of the
           split image, while the data itself is always a multiple of 4 KB. */
        const uint32_t bb_offs = bb_size & 0x00000fff;
        bb_size -= bb_offs;

        if (!bios_only && (bb_size > 0)) {
            /* Move all the other blocks to make space for the boot block if needed. */
            if (bb_size >= 0x00010000)  for (int i = (int) (bb_size >> 16); i < (sz >> 16); i++)
                memmove(&(rom[(i << 16) - bb_size]), &(rom[i << 16]), 0x00010000);

            const uint32_t xor = invert ? 0x00010000 : 0x00000000;
            ret = ret && bios_load_aux_linear(fn2, (0x00100000 - bb_size) ^ xor, bb_size, bb_offs);
            if (ret == 0) {
                rom_log("BIOS: Failed to load boot block file \"%s\"\n", fn2);
                return 0;
            }
            rom_log("BIOS: Loaded %08X bytes of boot block as auxiliary at offset %08X\n",
                    bb_size, (0x00100000 - bb_size) ^ xor);
        }
    } else {
        rom_log("BIOS: No boot block file to load\n");
    }

    ret = 1;

    return ret;
}

int
rom_init(rom_t *rom, const char *fn, uint32_t addr, int sz, int mask, int off, uint32_t flags)
{
    rom_log("rom_init(%08X, %s, %08X, %08X, %08X, %08X, %08X)\n", rom, fn, addr, sz, mask, off, flags);

    /* Allocate a buffer for the image. */
    rom->rom = calloc(1, sz);
    memset(rom->rom, 0xff, sz);

    /* Load the image file into the buffer. */
    if (!rom_load_linear(fn, addr, sz, off, rom->rom)) {
        /* Nope.. clean up. */
        free(rom->rom);
        rom->rom = NULL;
        return (-1);
    }

    rom->sz   = sz;
    rom->mask = mask;

    mem_mapping_add(&rom->mapping,
                    addr, sz,
                    rom_read, rom_readw, rom_readl,
                    NULL, NULL, NULL,
                    rom->rom, flags | MEM_MAPPING_ROM_WS, rom);

    return 0;
}

int
rom_init_data(rom_t *rom, const uint8_t *data, uint32_t addr, int sz, int mask, uint32_t flags)
{
	if (data == NULL)
		return (-1);

	/* Copy the caller's image instead of loading a file. */
	rom->rom = calloc(1, sz);
	if (rom->rom == NULL)
		return (-1);
	memcpy(rom->rom, data, sz);

	rom->sz   = sz;
	rom->mask = mask;

	mem_mapping_add(&rom->mapping,
	                addr, sz,
	                rom_read, rom_readw, rom_readl,
	                NULL, NULL, NULL,
	                rom->rom, flags | MEM_MAPPING_ROM_WS, rom);

	return 0;
}

int
rom_init_oddeven(rom_t *rom, const char *fn, uint32_t addr, int sz, int mask, int off, uint32_t flags)
{
    rom_log("rom_init(%08X, %08X, %08X, %08X, %08X, %08X, %08X)\n", rom, fn, addr, sz, mask, off, flags);

    /* Allocate a buffer for the image. */
    rom->rom = calloc(1, sz);
    memset(rom->rom, 0xff, sz);

    /* Load the image file into the buffer. */
    if (!rom_load_linear_oddeven(fn, addr, sz, off, rom->rom)) {
        /* Nope.. clean up. */
        free(rom->rom);
        rom->rom = NULL;
        return (-1);
    }

    rom->sz   = sz;
    rom->mask = mask;

    mem_mapping_add(&rom->mapping,
                    addr, sz,
                    rom_read, rom_readw, rom_readl,
                    NULL, NULL, NULL,
                    rom->rom, flags | MEM_MAPPING_ROM_WS, rom);

    return 0;
}

int
rom_init_interleaved(rom_t *rom, const char *fnl, const char *fnh, uint32_t addr, int sz, int mask, int off, uint32_t flags)
{
    /* Allocate a buffer for the image. */
    rom->rom = calloc(1, sz);
    memset(rom->rom, 0xff, sz);

    /* Load the image file into the buffer. */
    if (!rom_load_interleaved(fnl, fnh, addr, sz, off, rom->rom)) {
        /* Nope.. clean up. */
        free(rom->rom);
        rom->rom = NULL;
        return (-1);
    }

    rom->sz   = sz;
    rom->mask = mask;

    mem_mapping_add(&rom->mapping,
                    addr, sz,
                    rom_read, rom_readw, rom_readl,
                    NULL, NULL, NULL,
                    rom->rom, flags | MEM_MAPPING_ROM_WS, rom);

    return 0;
}

int  (*flash_bios_write_gate)(uint32_t addr, void *priv) = NULL;
void  *flash_bios_write_gate_priv                        = NULL;

/* Whether a write at addr reaches the BIOS flash. */
int
flash_bios_write_selected(uint32_t addr)
{
    if ((flash_bios_write_gate == NULL) || flash_bios_write_gate(addr, flash_bios_write_gate_priv))
        return 1;

    return 0;
}

int  (*flash_bios_read_gate)(uint32_t addr, void *priv) = NULL;
void  *flash_bios_read_gate_priv                        = NULL;

static void (*flash_bios_decode_hook)(void *priv) = NULL;
static void  *flash_bios_decode_hook_priv         = NULL;

/* Whether a read at addr reaches the BIOS flash. */
int
flash_bios_read_selected(uint32_t addr)
{
    if ((flash_bios_read_gate == NULL) || flash_bios_read_gate(addr, flash_bios_read_gate_priv))
        return 1;

    return 0;
}

void
flash_bios_set_decode_hook(void (*hook)(void *priv), void *priv)
{
    flash_bios_decode_hook      = hook;
    flash_bios_decode_hook_priv = priv;
}

void
flash_bios_decode_changed(void)
{
    if (flash_bios_decode_hook != NULL)
        flash_bios_decode_hook(flash_bios_decode_hook_priv);
}

/* The chip select decides in 16 KB pieces; a mapping any piece of which is
   not selected loses its exec pointer, so that code fetched from it goes
   through the read handlers, which answer FFh for the part not selected. */
void
flash_bios_mapping_update(mem_mapping_t *map, uint8_t *exec)
{
    for (uint32_t addr = map->base; (addr - map->base) < map->size; addr += 0x4000) {
        if (!flash_bios_read_selected(addr)) {
            exec = NULL;
            break;
        }
    }

    if (map->exec != exec)
        mem_mapping_set_exec(map, exec);
}
