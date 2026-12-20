/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Locating PC-98 C-BUS board firmware across the layouts these
 *          ROM sets actually ship in.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/mem.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/machine.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/rom.h>
#include <86box/vid_pc98.h>

int
pc98_rom_find_quiet(const char *const *candidates, char *out, size_t out_len)
{
    if (!candidates || !out || !out_len)
        return 0;

    for (const char *const *p = candidates; *p; p++) {
        /*
         * rom_present() goes through rom_fopen(), which tries the path
         * under every configured ROM root - so this covers both "a
         * different directory" and "a different layout inside it".
         */
        if (rom_present(*p)) {
            snprintf(out, out_len, "%s", *p);
            return 1;
        }
    }

    out[0] = '\0';
    return 0;
}

int
pc98_rom_find(const char *const *candidates, char *out, size_t out_len,
              const char *what)
{
    if (pc98_rom_find_quiet(candidates, out, out_len))
        return 1;

    /* Say what was looked for and where, rather than just failing. */
    pclog("[PC98] %s not found.  Tried, under every configured ROM "
          "directory:\n",
          what ? what : "ROM");
    if (candidates) {
        for (const char *const *p = candidates; *p; p++)
            pclog("[PC98]     %s\n", *p);
    }

    return 0;
}

#define PC98_IPL_PATH      "roms/machines/pc9801vx/ipl.rom"
#define PC98_ITF_PATH      "roms/machines/pc9801vx/itf.rom"
#define PC98_BIOS_PATH     "roms/machines/pc9801vx/bios.rom"
#define PC98_DA_HRC01_PATH "roms/machines/pc9801da/hrc01.bin"
#define PC98_DA_HRC02_PATH "roms/machines/pc9801da/hrc02.bin"

#define PC9821AP2_FLASH_PATH "roms/machines/pc9821ap2/phd0104.rom"
#define PC9821AP2_FLASH_SIZE 0x80000u
#define PC9821AP2_ITF_PATH   "roms/machines/pc9821ap2/itf.rom"
#define PC9821AP2_BIOS_PATH  "roms/machines/pc9821ap2/bios.rom"
/* PC-9821An: a getitf98 set, as for the BX4 (PC98BANK0.BIN..PC98BANK7.BIN). */
#define PC9821AN_ROM_DIR     "roms/machines/pc9821an"
/* PC-9801DA: 256 KiB firmware in two 27C010 EPROMs.  HRC02 carries the
 * even byte lane and HRC01 the odd one.  A ready-made 0x30000 IPL, a
 * merged 0x40000 image and split ITF/BIOS files are accepted as well. */
static const char *const pc98_da_ipl_paths[] = {
    "roms/machines/pc9801da/ipl.rom",
    "roms/machines/pc9801da/da_ipl.rom",
    "roms/machines/pc9801da/pc9801da.rom",
    "roms/pc9801da/ipl.rom",
    NULL
};
static const char *const pc98_da_itf_paths[] = {
    "roms/machines/pc9801da/itf.rom",
    "roms/pc9801da/itf.rom",
    NULL
};
static const char *const pc98_da_bios_paths[] = {
    "roms/machines/pc9801da/bios.rom",
    "roms/pc9801da/bios.rom",
    NULL
};

#define PC98_DA_IPL_SIZE    0x30000u
#define PC98_DA_MERGED_SIZE 0x40000u
#define PC98_DA_CHIP_SIZE   0x20000u

int
pc98_rom_read_exact(const char *path, uint8_t *dst, size_t bytes)
{
    FILE *fp = rom_fopen(path, "rb");
    if (!fp)
        return 0;
    if (fseek(fp, 0, SEEK_END) != 0 || ftell(fp) != (long) bytes || fseek(fp, 0, SEEK_SET) != 0 || fread(dst, 1, bytes, fp) != bytes) {
        fclose(fp);
        return 0;
    }
    fclose(fp);
    return 1;
}

int
pc98_rom_has_size(const char *path, size_t bytes)
{
    FILE *fp = rom_fopen(path, "rb");
    long  size;
    if (!fp)
        return 0;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    size = ftell(fp);
    fclose(fp);
    return size == (long) bytes;
}

/* The DA's 256 KiB dump is a DA-specific banked image:
 *
 *   merged 00000-0FFFF  C-Bus view (sound/SASI/card ROMs)
 *   merged 10000-27FFF  bank 0, window E8000-FFFFF
 *   merged 28000-3FFFF  bank 1, window E8000-FFFFF
 *
 * 86Box keeps the VX 0x30000 IPL layout, so copy both 96 KiB banks:
 *
 *   merged 10000-27FFF -> ipl 00000-17FFF
 *   merged 28000-3FFFF -> ipl 18000-2FFFF
 *
 * The C-Bus window is not part of the IPL mapping, but the DA's onboard
 * sound BIOS lives in it, so keep a copy for devices that map it. */
#define PC98_DA_CBUS_SIZE 0x10000u

static uint8_t pc98_da_cbus[PC98_DA_CBUS_SIZE];
static int     pc98_da_cbus_valid;

const uint8_t *
pc98_da_cbus_rom(void)
{
    return pc98_da_cbus_valid ? pc98_da_cbus : NULL;
}

static uint8_t *
pc98_da_ipl_from_merged(const uint8_t *merged)
{
    uint8_t *ipl = (uint8_t *) malloc(PC98_IPL_REGION_SIZE);

    if (!ipl)
        return NULL;
    memset(ipl, 0xff, PC98_IPL_REGION_SIZE);
    memcpy(pc98_da_cbus, merged, PC98_DA_CBUS_SIZE);
    pc98_da_cbus_valid = 1;
    memcpy(ipl + 0x00000u, merged + 0x10000u, 0x18000u);
    memcpy(ipl + 0x18000u, merged + 0x28000u, 0x18000u);
    return ipl;
}

static int
pc98_da_ipl_available(void)
{
    char path[PC98_ROM_PATH_MAX];

    for (const char *const *p = pc98_da_ipl_paths; *p; p++) {
        if (pc98_rom_has_size(*p, PC98_DA_IPL_SIZE) || pc98_rom_has_size(*p, PC98_DA_MERGED_SIZE))
            return 1;
    }
    if (pc98_rom_find_quiet(pc98_da_itf_paths, path, sizeof(path)) && pc98_rom_has_size(path, 0x8000u)) {
        if (pc98_rom_find_quiet(pc98_da_bios_paths, path, sizeof(path)) && pc98_rom_has_size(path, 0x18000u))
            return 1;
    }
    return pc98_rom_has_size(PC98_DA_HRC02_PATH, PC98_DA_CHIP_SIZE) &&
           pc98_rom_has_size(PC98_DA_HRC01_PATH, PC98_DA_CHIP_SIZE);
}

static uint8_t *
pc98_da_ipl_load(void)
{
    char     path[PC98_ROM_PATH_MAX];
    uint8_t *merged;
    uint8_t *even;
    uint8_t *odd;
    uint8_t *ipl = NULL;

    pc98_da_cbus_valid = 0;

    for (const char *const *p = pc98_da_ipl_paths; *p; p++) {
        if (pc98_rom_has_size(*p, PC98_DA_IPL_SIZE)) {
            ipl = (uint8_t *) malloc(PC98_DA_IPL_SIZE);
            if (ipl && pc98_rom_read_exact(*p, ipl, PC98_DA_IPL_SIZE)) {
                pc98_log("[PC98] DA IPL loaded from %s (ready 0x30000 image)\n", *p);
                return ipl;
            }
            free(ipl);
            ipl = NULL;
        }
        if (pc98_rom_has_size(*p, PC98_DA_MERGED_SIZE)) {
            merged = (uint8_t *) malloc(PC98_DA_MERGED_SIZE);
            if (merged && pc98_rom_read_exact(*p, merged, PC98_DA_MERGED_SIZE)) {
                ipl = pc98_da_ipl_from_merged(merged);
                free(merged);
                if (ipl) {
                    pc98_log("[PC98] DA IPL loaded from %s (merged 0x40000 image)\n", *p);
                    return ipl;
                }
            } else {
                free(merged);
            }
        }
    }

    if (pc98_rom_find_quiet(pc98_da_itf_paths, path, sizeof(path)) && pc98_rom_has_size(path, 0x8000u)) {
        char bios_path[PC98_ROM_PATH_MAX];
        if (pc98_rom_find_quiet(pc98_da_bios_paths, bios_path, sizeof(bios_path)) && pc98_rom_has_size(bios_path, 0x18000u)) {
            ipl = (uint8_t *) malloc(PC98_DA_IPL_SIZE);
            if (ipl) {
                memset(ipl, 0xff, PC98_DA_IPL_SIZE);
                if (pc98_rom_read_exact(path, ipl + 0x10000u, 0x8000u) && pc98_rom_read_exact(bios_path, ipl + 0x18000u, 0x18000u)) {
                    pc98_log("[PC98] DA IPL loaded from %s + %s\n", path, bios_path);
                    return ipl;
                }
                free(ipl);
            }
        }
    }

    if (pc98_rom_has_size(PC98_DA_HRC02_PATH, PC98_DA_CHIP_SIZE) && pc98_rom_has_size(PC98_DA_HRC01_PATH, PC98_DA_CHIP_SIZE)) {
        merged = (uint8_t *) malloc(PC98_DA_MERGED_SIZE);
        even   = (uint8_t *) malloc(PC98_DA_CHIP_SIZE);
        odd    = (uint8_t *) malloc(PC98_DA_CHIP_SIZE);
        if (merged && even && odd && pc98_rom_read_exact(PC98_DA_HRC02_PATH, even, PC98_DA_CHIP_SIZE) && pc98_rom_read_exact(PC98_DA_HRC01_PATH, odd, PC98_DA_CHIP_SIZE)) {
            for (unsigned i = 0; i < PC98_DA_CHIP_SIZE; i++) {
                merged[2u * i]      = even[i];
                merged[2u * i + 1u] = odd[i];
            }
            ipl = pc98_da_ipl_from_merged(merged);
            if (ipl)
                pc98_log("[PC98] DA IPL merged from %s + %s\n", PC98_DA_HRC02_PATH, PC98_DA_HRC01_PATH);
        }
        free(merged);
        free(even);
        free(odd);
    }
    return ipl;
}

/* Use the same sets and byte-lane order as the BIOS selector. Only a
 * complete set of four 27C256s can supply both the ITF and the main ROM. */
static const device_config_bios_t *
pc98_vx_rom_set(const char *name)
{
    for (const device_config_t *cfg = pc9801vx_device.config; cfg->type != CONFIG_END; cfg++) {
        if (cfg->type != CONFIG_BIOS)
            continue;
        for (const device_config_bios_t *set = cfg->bios; set->files_no; set++) {
            if (set->files_no != 4 || (name && strcmp(name, set->internal_name)))
                continue;
            if (pc98_rom_has_size(set->files[0], 0x8000u) && pc98_rom_has_size(set->files[1], 0x8000u) &&
                pc98_rom_has_size(set->files[2], 0x8000u) && pc98_rom_has_size(set->files[3], 0x8000u))
                return set;
        }
    }
    return NULL;
}

/* The high ROM pair contains F8000h and the ITF. The low pair contains
 * F0000h followed by E8000h. Copy each half directly to its IPL bank. */
static int
pc98_vx_load_chips(uint8_t *ipl, const device_config_bios_t *set)
{
    static const unsigned offsets[2][2] = { { 0x20000, 0x18000 }, { 0x28000, 0x10000 } };
    uint8_t *chip = malloc(0x8000u);
    if (!chip)
        return 0;

    for (unsigned i = 0; i < 4; i++) {
        if (!pc98_rom_read_exact(set->files[i], chip, 0x8000u)) {
            free(chip);
            return 0;
        }
        const unsigned *pair = offsets[i / 2];
        for (unsigned j = 0; j < 0x4000u; j++) {
            ipl[pair[0] + 2 * j + (i & 1)] = chip[j];
            ipl[pair[1] + 2 * j + (i & 1)] = chip[j + 0x4000u];
        }
    }
    free(chip);
    return 1;
}

uint8_t *
pc98_ipl_load(void)
{
    const char *name = config_get_string(pc9801vx_device.name, "bios", NULL);
    uint8_t    *ipl  = malloc(PC98_IPL_REGION_SIZE);
    if (!ipl)
        return NULL;
    memset(ipl, 0xff, PC98_IPL_REGION_SIZE);

    /* Preserve the original IPL and split-file priority for configurations
     * without a BIOS selection. An explicit chip set takes precedence. */
    const device_config_bios_t *set = name ? pc98_vx_rom_set(name) : NULL;
    if (!set) {
        if (pc98_rom_read_exact(PC98_IPL_PATH, ipl, PC98_IPL_REGION_SIZE))
            return ipl;
        if (pc98_rom_has_size(PC98_ITF_PATH, 0x8000u) && pc98_rom_has_size(PC98_BIOS_PATH, PC98_IPL_WINDOW_SIZE)) {
            if (pc98_rom_read_exact(PC98_ITF_PATH, ipl + 0x10000u, 0x8000u) &&
                pc98_rom_read_exact(PC98_BIOS_PATH, ipl + 0x18000u, PC98_IPL_WINDOW_SIZE))
                return ipl;
            free(ipl);
            return NULL;
        }
        /* As in the BIOS menu, use the first complete set if the saved
         * selection is missing. YLL comes first in the stock ROM set. */
        set = pc98_vx_rom_set(NULL);
    }
    if (set && pc98_vx_load_chips(ipl, set))
        return ipl;

    free(ipl);
    return NULL;
}

int
pc98_ipl_available(void)
{
    return pc98_rom_has_size(PC98_IPL_PATH, PC98_IPL_REGION_SIZE) ||
           (pc98_rom_has_size(PC98_ITF_PATH, 0x8000u) && pc98_rom_has_size(PC98_BIOS_PATH, PC98_IPL_WINDOW_SIZE)) ||
           pc98_vx_rom_set(NULL) != NULL;
}

static int      pc98_getitf98_banks_available(const char *dir);
static uint8_t *pc98_getitf98_banks_load(const char *dir);

/* The Ap2's whole 512 KiB flash image. Its first eight 32 KiB banks follow the
 * same logical getitf98 layout as the BX4's: bank 3 the IDE BIOS (an
 * expansion-ROM header at offset 0), bank 4 the ITF (reset vector JMP
 * F800:0000), banks 5-7 BASIC and the system BIOS (reset vector JMP FD80:0000).
 * Banks 8-15 are outside the E0h..EEh selection decoded at 043Fh; banks 10
 * and 15 also end in ITF-style reset vectors, and what selects them is not
 * known. Like the BX4's, an image of any other size is rejected.  The An's
 * firmware comes instead as a getitf98 set of logical banks 0-7, laid out as
 * the Ap2's banks 0-7. */
uint8_t *
pc9821ap2_banks_load(void)
{
    if (pc98_board_variant == PC98_VARIANT_AN)
        return pc98_getitf98_banks_load(PC9821AN_ROM_DIR);

    uint8_t *flash = malloc(PC9821AP2_FLASH_SIZE);
    uint8_t *banks;

    if (!flash)
        return NULL;
    if (!pc98_rom_read_exact(PC9821AP2_FLASH_PATH, flash, PC9821AP2_FLASH_SIZE)) {
        free(flash);
        return NULL;
    }
    banks = realloc(flash, PC98_BX4_BANKS_SIZE);
    return banks ? banks : flash;
}

/* Build the banked IPL layout from the flash image as the BX4 does, or else
 * from a separate ITF and BIOS (which leaves the other banks unreachable). */
uint8_t *
pc9821ap2_ipl_load(void)
{
    uint8_t *ipl = (uint8_t *) malloc(PC98_IPL_REGION_SIZE);
    uint8_t *banks;
    if (!ipl)
        return NULL;
    memset(ipl, 0xff, PC98_IPL_REGION_SIZE);

    banks = pc9821ap2_banks_load();
    if (banks) {
        memcpy(ipl + 0x10000u, banks + 4u * PC98_BX4_BANK_SIZE, PC98_BX4_BANK_SIZE);
        memcpy(ipl + 0x18000u, banks + 5u * PC98_BX4_BANK_SIZE, 3u * PC98_BX4_BANK_SIZE);
        free(banks);
        return ipl;
    }

    if ((pc98_board_variant != PC98_VARIANT_AN) && pc98_rom_has_size(PC9821AP2_ITF_PATH, 0x8000u) && pc98_rom_has_size(PC9821AP2_BIOS_PATH, PC98_IPL_WINDOW_SIZE)) {
        if (!pc98_rom_read_exact(PC9821AP2_ITF_PATH, ipl + 0x10000u, 0x8000u) || !pc98_rom_read_exact(PC9821AP2_BIOS_PATH, ipl + 0x18000u, PC98_IPL_WINDOW_SIZE)) {
            free(ipl);
            return NULL;
        }
        return ipl;
    }

    free(ipl);
    return NULL;
}

int
pc9821an_ipl_available(void)
{
    return pc98_getitf98_banks_available(PC9821AN_ROM_DIR);
}

int
pc9821ap2_ipl_available(void)
{
    if (pc98_board_variant == PC98_VARIANT_AN)
        return pc9821an_ipl_available();
    return pc98_rom_has_size(PC9821AP2_FLASH_PATH, PC9821AP2_FLASH_SIZE) || (pc98_rom_has_size(PC9821AP2_ITF_PATH, 0x8000u) && pc98_rom_has_size(PC9821AP2_BIOS_PATH, PC98_IPL_WINDOW_SIZE));
}

uint32_t
pc98_ipl_window_offset(uint32_t addr)
{
    if (addr >= 0xfffe8000u)
        return addr - 0xfffe8000u;
    if (addr >= 0x00fe8000u && addr <= 0x00ffffffu)
        return addr - 0x00fe8000u;
    if (addr >= 0x000e8000u && addr <= 0x000fffffu)
        return addr - 0x000e8000u;
    return UINT32_MAX;
}

pc98_board_variant_t pc98_board_variant = PC98_VARIANT_BX4;

/* getitf98 writes logical banks 0-7 as PC98BANK0.BIN..PC98BANK7.BIN.  The BX4 and the Xe10 run the same firmware, so both
 * machines load the one set. */
#define PC98_BX4_ROM_DIR "roms/machines/pc9801bx4"

static void
pc98_getitf98_bank_path(const char *dir, unsigned bank, char *path, size_t len)
{
    snprintf(path, len, "%s/PC98BANK%u.BIN", dir, bank);
}

static int
pc98_getitf98_banks_available(const char *dir)
{
    char path[PC98_ROM_PATH_MAX];
    for (unsigned bank = 0; bank < 8; bank++) {
        pc98_getitf98_bank_path(dir, bank, path, sizeof(path));
        if (!pc98_rom_has_size(path, PC98_BX4_BANK_SIZE))
            return 0;
    }
    return 1;
}

int
pc98_bx4_banks_available(void)
{
    return pc98_getitf98_banks_available(PC98_BX4_ROM_DIR);
}

int
pc98_ipl_available_for_model(pc98_model_t model)
{
    if (model == PC98_MODEL_VX)
        return pc98_ipl_available();
    if (model == PC98_MODEL_AP2)
        return pc9821ap2_ipl_available();
    if (model == PC98_MODEL_DA)
        return pc98_da_ipl_available();
    if (model != PC98_MODEL_BX4)
        return 0;
    return pc98_bx4_banks_available();
}

static uint8_t *
pc98_getitf98_banks_load(const char *dir)
{
    uint8_t *banks = malloc(PC98_BX4_BANKS_SIZE);
    if (!banks)
        return NULL;
    char path[PC98_ROM_PATH_MAX];
    for (unsigned bank = 0; bank < 8; bank++) {
        pc98_getitf98_bank_path(dir, bank, path, sizeof(path));
        if (!pc98_rom_read_exact(path, banks + bank * PC98_BX4_BANK_SIZE,
                                 PC98_BX4_BANK_SIZE)) {
            free(banks);
            return NULL;
        }
    }
    return banks;
}

uint8_t *
pc98_bx4_banks_load(void)
{
    return pc98_getitf98_banks_load(PC98_BX4_ROM_DIR);
}

uint8_t *
pc98_ipl_load_for_model(pc98_model_t model)
{
    if (model == PC98_MODEL_VX)
        return pc98_ipl_load();
    if (model == PC98_MODEL_AP2)
        return pc9821ap2_ipl_load();
    if (model == PC98_MODEL_DA)
        return pc98_da_ipl_load();
    if (model != PC98_MODEL_BX4)
        return NULL;
    uint8_t *banks = pc98_bx4_banks_load();
    if (!banks)
        return NULL;
    uint8_t *ipl = malloc(PC98_IPL_REGION_SIZE);
    if (ipl) {
        memset(ipl, 0xff, PC98_IPL_REGION_SIZE);
        /* getitf98 uses logical bank numbering, including on flash boards:
         * bank 4 = ITF, 5 = BASIC at E8000h, 6/7 = BIOS at F0000h/F8000h.
         * Do not interpret these files as physical flash-chip ordering. */
        memcpy(ipl + 0x10000u, banks + 4u * PC98_BX4_BANK_SIZE, PC98_BX4_BANK_SIZE);
        memcpy(ipl + 0x18000u, banks + 5u * PC98_BX4_BANK_SIZE, 3u * PC98_BX4_BANK_SIZE);
    }
    free(banks);
    return ipl;
}
