/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of SPD (Serial Presence Detect) devices.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/i2c.h>
#include <86box/spd_profile.h>
#include <86box/version.h>
#include <86box/machine.h>
#include <86box/plat_unused.h>

#define SPD_ROLLUP(x) ((x) >= 16 ? ((x) -15) : (x))

uint8_t spd_present = 0;
spd_t  *spd_modules[SPD_MAX_SLOTS];

static const device_t spd_device;

#ifdef ENABLE_SPD_LOG
int spd_do_log = ENABLE_SPD_LOG;

static void
spd_log(const char *fmt, ...)
{
    va_list ap;

    if (spd_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define spd_log(fmt, ...)
#endif

static void
spd_close(UNUSED(void *priv))
{
    spd_log("SPD: close()\n");

    for (uint8_t i = 0; i < SPD_MAX_SLOTS; i++) {
        if (spd_modules[i]) {
            if (spd_modules[i]->eeprom)
                i2c_eeprom_close(spd_modules[i]->eeprom);
            free(spd_modules[i]);
            spd_modules[i] = NULL;
        }
    }

    spd_present = 0;
}

static void *
spd_init(UNUSED(const device_t *info))
{
    spd_log("SPD: init()\n");

    for (uint8_t i = 0; i < SPD_MAX_SLOTS; i++) {
        if (spd_modules[i])
            spd_modules[i]->eeprom = i2c_eeprom_init(i2c_smbus, SPD_BASE_ADDR + i, spd_modules[i]->data, sizeof(spd_modules[i]->data), 0);
    }

    spd_present = 1;

    return &spd_modules;
}

#define SPD_POPULATE_LOG spd_log
#include <86box/spd_population.h>

static spd_banks_t configured;

void
spd_load_banks(void)
{
    char section[256];
    snprintf(section, sizeof(section), "Expansion %s", machine_get_internal_name_ex(machine));
    memset(&configured, 0, sizeof(configured));
    spd_parse_banks(&configured, config_get_string(section, "memory_banks", NULL), mem_size);
}

/* No SPD EEPROM on SIMMs. Only override chipset row boundaries when
   the bank map is exactly representable by the controller. */
static void
spd_legacy_rows(uint16_t *rows, uint8_t count, uint16_t unit)
{
    memset(rows, 0, SPD_MAX_SLOTS * sizeof(*rows));
    if (!count || count > SPD_MAX_SLOTS || !unit)
        return;
    if (configured.count && configured.count <= count) {
        uint8_t i;
        for (i = 0; i < configured.count; ++i) {
            uint32_t kib = configured.kib[i];
            if (kib % (2048U * unit) || (kib && (kib & (kib - 1))))
                break;
            rows[i] = kib >> 10;
        }
        if (i == configured.count)
            return;
    }
    spd_populate(rows, count, mem_size >> 10, unit, 1 << log2i((machines[machine].ram.max >> 10) / count), 0);
}

static int
spd_write_part_no(char *part_no, char *type, uint16_t size)
{
    char size_unit;

    if (size >= 1024) {
        size_unit = 'G';
        size >>= 10;
    } else {
        size_unit = 'M';
    }

    return sprintf(part_no, EMU_NAME "-%s-%03d%c", type, size, size_unit);
}

/* Build the same image for the editor and the guest without touching the bus. */
void
spd_build_module(spd_t *module, int board, int ecc, uint8_t ram_type, uint16_t mb)
{
    uint16_t     asym;
    spd_edo_t   *edo_data;
    spd_sdram_t *sdram_data;

    memset(module->data, 0, sizeof(module->data));
    module->size = mb;

    /* Determine the second row size, from which the first row size can be obtained. */
    asym = mb - (1 << log2i(mb)); /* separate the powers of 2 */
    if (!asym)                                  /* is the module asymmetric? */
        asym = mb >> 1;                  /* symmetric, therefore divide by 2 */

    module->row1 = mb - asym;
    module->row2 = asym;

    switch (ram_type) {
        case SPD_TYPE_FPM:
        case SPD_TYPE_EDO:
            edo_data = &module->edo_data;

            /* EDO SPD is specified by JEDEC and present in some modules, but
               most utilities cannot interpret it correctly. SIV32 at least gets
               the module capacities right, so it was used as a reference here. */
            edo_data->bytes_used = 0x80;
            edo_data->spd_size   = 0x08;
            edo_data->mem_type   = ram_type;
            edo_data->row_bits   = SPD_ROLLUP(7 + log2i(module->row1)); /* first row */
            edo_data->col_bits   = 9;
            if (module->row1 != module->row2) {                      /* the upper 4 bits of row_bits/col_bits should be 0 on a symmetric module */
                edo_data->row_bits |= SPD_ROLLUP(7 + log2i(module->row2)) << 4; /* second row, if different from first */
                edo_data->col_bits |= 9 << 4;                                              /* same as first row, but just in case */
            }
            edo_data->banks          = 2;
            edo_data->data_width_lsb = ecc ? 72 : 64;
            edo_data->signal_level   = SPD_SIGNAL_LVTTL;
            edo_data->trac           = 50;
            edo_data->tcac           = 13;
            edo_data->config         = ecc ? SPD_CONFIG_ECC : SPD_CONFIG_NONE;
            edo_data->refresh_rate   = SPD_REFRESH_NORMAL;
            edo_data->dram_width     = 8;
            edo_data->ecc_width      = ecc ? 8 : 0;

            edo_data->spd_rev = 0x12;
            for (int i = spd_write_part_no(edo_data->part_no, (ram_type == SPD_TYPE_FPM) ? "FPM" : "EDO", mb);
                 i < sizeof(edo_data->part_no); i++)
                edo_data->part_no[i] = ' '; /* part number should be space-padded */
            edo_data->rev_code[0] = BCD8(EMU_VERSION_MAJ);
            edo_data->rev_code[1] = BCD8(EMU_VERSION_MIN);
            edo_data->mfg_year    = 20;
            edo_data->mfg_week    = 17;

            for (uint8_t i = 0; i < 63; i++)
                edo_data->checksum += module->data[i];
            for (uint8_t i = 0; i < 129; i++)
                edo_data->checksum2 += module->data[i];
            break;

        case SPD_TYPE_SDRAM:
            sdram_data = &module->sdram_data;

            sdram_data->bytes_used = 0x80;
            sdram_data->spd_size   = 0x08;
            sdram_data->mem_type   = ram_type;
            sdram_data->row_bits   = SPD_ROLLUP(6 + log2i(module->row1)); /* first row */
            sdram_data->col_bits   = 9;
            if (module->row1 != module->row2) {                        /* the upper 4 bits of row_bits/col_bits should be 0 on a symmetric module */
                sdram_data->row_bits |= SPD_ROLLUP(6 + log2i(module->row2)) << 4; /* second row, if different from first */
                sdram_data->col_bits |= 9 << 4;                                              /* same as first row, but just in case */
            }
            sdram_data->rows           = 2;
            sdram_data->data_width_lsb = ecc ? 72 : 64;
            sdram_data->signal_level   = SPD_SIGNAL_LVTTL;
            sdram_data->tclk           = 0x75; /* 7.5 ns = 133.3 MHz */
            sdram_data->tac            = 0x10;
            sdram_data->config         = ecc ? SPD_CONFIG_ECC : SPD_CONFIG_NONE;
            sdram_data->refresh_rate   = SPD_SDR_REFRESH_SELF | SPD_REFRESH_NORMAL;
            sdram_data->sdram_width    = 8;
            sdram_data->ecc_width      = ecc ? 8 : 0;
            sdram_data->tccd           = 1;
            sdram_data->burst          = SPD_SDR_BURST_PAGE | 1 | 2 | 4 | 8;
            sdram_data->banks          = 4;
            sdram_data->cas            = 0x1c; /* CAS 5/4/3 supported */
            sdram_data->cslat = sdram_data->we = 0x7f;
            sdram_data->dev_attr               = SPD_SDR_ATTR_EARLY_RAS | SPD_SDR_ATTR_AUTO_PC | SPD_SDR_ATTR_PC_ALL | SPD_SDR_ATTR_W1R_BURST;
            sdram_data->tclk2                  = 0xA0; /* 10 ns = 100 MHz */
            sdram_data->tclk3                  = 0xF0; /* 15 ns = 66.7 MHz */
            sdram_data->tac2 = sdram_data->tac3 = 0x10;
            sdram_data->trp = sdram_data->trrd = sdram_data->trcd = sdram_data->tras = 1;
            if (module->row1 != module->row2) {
                /* Utilities interpret bank_density a bit differently on asymmetric modules. */
                sdram_data->bank_density = 1 << (log2i(module->row1 >> 1) - 2);  /* first row */
                sdram_data->bank_density |= 1 << (log2i(module->row2 >> 1) - 2); /* second row */
            } else {
                sdram_data->bank_density = 1 << (log2i(module->row1 >> 1) - 1); /* symmetric module = only one bit is set */
            }
            sdram_data->ca_setup = sdram_data->data_setup = 0x15;
            sdram_data->ca_hold = sdram_data->data_hold = 0x08;

            if ((machines[board].init == machine_at_rc440bx_init) ||
                (machines[board].init == machine_at_borapro_init)) {
                /* The P08 (Gateway) BIOS only accepts modules whose highest
                   CAS latency is 3, as on real PC100/PC133 modules. */
                sdram_data->cas   = 0x06; /* CAS 3/2 supported */
                sdram_data->tclk3 = sdram_data->tac3 = 0x00;
            } else if (machines[board].init == machine_at_acerm21a_init) {
                /* The Acer M21A / AOpen DX2G+ defaults to ECC memory mode in
                   BIOS Setup and expects 72-bit ECC SDRAM DIMMs (SPD byte 0x0B
                   >= 0x02), otherwise POST A2 halts with "RAM Parity Error". */
                sdram_data->data_width_lsb = 72;
                sdram_data->config         = 0x02; /* ECC */
                sdram_data->ecc_width      = 8;
            }

            sdram_data->spd_rev = 0x12;
            for (int i = spd_write_part_no(sdram_data->part_no, "SDR", mb);
                 i < sizeof(sdram_data->part_no); i++)
                sdram_data->part_no[i] = ' '; /* part number should be space-padded */
            sdram_data->rev_code[0] = BCD8(EMU_VERSION_MAJ);
            sdram_data->rev_code[1] = BCD8(EMU_VERSION_MIN);
            sdram_data->mfg_year    = 20;
            sdram_data->mfg_week    = 13;

            sdram_data->freq     = 100;
            sdram_data->features = 0xFF;

            for (uint8_t i = 0; i < 63; i++)
                sdram_data->checksum += module->data[i];
            for (uint8_t i = 0; i < 129; i++)
                sdram_data->checksum2 += module->data[i];
            break;

        default:
            break;
    }
}

/* Two hex strings keep each value within the INI reader's 512-byte limit. */
int
spd_read_dump(const char *section, uint8_t slot, uint8_t *data)
{
    static const char digits[] = "0123456789abcdef";
    char key[24];
    for (int half = 0; half < 2; ++half) {
        snprintf(key, sizeof(key), "spd_%02x_%d", SPD_BASE_ADDR + slot, half);
        const char *text = config_get_string(section, key, NULL);
        if (!text || strlen(text) != SPD_DATA_SIZE)
            return 0;
        for (int i = 0; i < SPD_DATA_SIZE; ++i) {
            const char *digit = strchr(digits, text[i]);
            if (!digit)
                return 0;
            uint8_t value = digit - digits;
            if (!(i & 1))
                *data = value << 4;
            else
                *data++ |= value;
        }
    }
    return 1;
}

/* A dump may describe different ranks, but never a different amount of
   addressable memory. Reject an incompatible dump before changing the module. */
int
spd_apply_dump(spd_t *module, const uint8_t *data)
{
    uint8_t sum = 0;
    for (int i = 0; i < 63; ++i)
        sum += data[i];
    if (sum != data[63])
        return SPD_BAD_CHECKSUM;
    if (data[0] < 64 || (data[1] != 7 && data[1] != 8) || data[2] != module->data[2])
        return SPD_BAD_TYPE;
    if (data[6] != module->data[6] || data[7] || data[11] != module->data[11] || data[14] != module->data[14])
        return SPD_BAD_WIDTH;

    const int sdr = data[2] == SPD_TYPE_SDRAM;
    const int banks = sdr ? data[17] : 1;
    if ((banks != 1 && banks != 2 && banks != 4 && banks != 8) || data[5] < 1 || data[5] > 2)
        return SPD_BAD_SIZE;
    uint32_t ranks[2] = { 0, 0 };
    for (int i = 0; i < data[5]; ++i) {
        int rows = data[3] & 15, cols = data[4] & 15;
        if (i && (data[3] >> 4)) rows = data[3] >> 4;
        if (i && (data[4] >> 4)) cols = data[4] >> 4;
        if (rows < 8 || cols < 7 || rows + cols < 17 || rows + cols > 28)
            return SPD_BAD_SIZE;
        ranks[i] = (1u << (rows + cols - 17)) * banks;
    }
    /* The existing EDO generator expresses each bank as two halves. */
    if (!sdr && (ranks[0] + ranks[1]) * 2 == module->size &&
        !memcmp(data + 3, module->data + 3, 3)) {
        ranks[0] *= 2;
        ranks[1] *= 2;
    }
    if (ranks[0] + ranks[1] != module->size)
        return SPD_BAD_SIZE;
    module->row1 = ranks[0];
    module->row2 = ranks[1];
    memcpy(module->data, data, SPD_DATA_SIZE);
    return SPD_OK;
}

void
spd_register(uint8_t ram_type, uint8_t slot_mask, uint16_t max_module_size)
{
    uint8_t      slot;
    uint8_t      slot_count;
    uint8_t      row;
    uint16_t     min_module_size;
    uint16_t     rows[SPD_MAX_SLOTS];

    /* Determine the minimum module size for this RAM type. */
    switch (ram_type) {
        case SPD_TYPE_FPM:
        case SPD_TYPE_EDO:
            min_module_size = SPD_MIN_SIZE_EDO;
            break;

        case SPD_TYPE_SDRAM:
            min_module_size = SPD_MIN_SIZE_SDRAM;
            break;

        default:
            spd_log("SPD: unknown RAM type %02X\n", ram_type);
            return;
    }

    /* Count how many slots are enabled. */
    slot_count = 0;
    for (slot = 0; slot < SPD_MAX_SLOTS; slot++) {
        rows[slot] = 0;
        if (slot_mask & (1 << slot))
            slot_count++;
    }

    /* SIMMs on combination boards have no DIMM EEPROMs. */
    if (configured.count && configured.width != 64) {
        const char *id = machine_get_internal_name_ex(machine);
        if (configured.width == 32 && configured.count <= 2 &&
            spd_combo_simm(id, configured.kib[0]) && spd_combo_simm(id, configured.kib[1]))
            return;
        memset(&configured, 0, sizeof(configured));
    }

    int custom = configured.count && configured.count <= slot_count;
    for (slot = 0; custom && slot < configured.count; ++slot) {
        uint32_t kib = configured.kib[slot];
        if (kib && !spd_valid_dimm(kib, max_module_size, 1))
            custom = 0;
        rows[slot] = kib >> 10;
    }
    if (!custom) {
        memset(&configured, 0, sizeof(configured));
        spd_populate(rows, slot_count, (mem_size >> 10), min_module_size, max_module_size, 1);
    }

    /* Register SPD devices and populate their data according to the rows. */
    row = 0;
    for (slot = 0; slot < SPD_MAX_SLOTS; slot++) {
        if (!(slot_mask & (1 << slot)))
            continue; /* slot disabled */
        if (!rows[row]) {
            ++row;
            continue;
        }

        spd_modules[slot] = (spd_t *) calloc(1, sizeof(spd_t));
        spd_modules[slot]->slot = slot;
        spd_build_module(spd_modules[slot], machine, mem_ecc, ram_type, rows[row]);
        if (custom) {
            uint8_t dump[SPD_DATA_SIZE];
            char    section[256];
            snprintf(section, sizeof(section), "Expansion %s", machine_get_internal_name_ex(machine));
            if (spd_read_dump(section, slot, dump) && spd_apply_dump(spd_modules[slot], dump) != SPD_OK)
                spd_log("SPD: Ignoring incompatible EEPROM for slot %u\n", slot);
        }
        spd_log("SPD: Registering slot %d = row %d = %d MB (%d/%d)\n", slot, row, rows[row], spd_modules[slot]->row1, spd_modules[slot]->row2);
        row++;
    }

    device_add(&spd_device);
}

void
spd_write_drbs(uint8_t *regs, uint8_t reg_min, uint8_t reg_max, uint8_t drb_unit)
{
    uint8_t  dimm;
    uint8_t  drb;
    uint8_t  apollo = 0;
    uint8_t  two_step = !!(drb_unit & 0x80);
    uint16_t size;
    uint16_t rows[SPD_MAX_SLOTS];

    drb_unit &= 0x7f;

    /* Special case for VIA Apollo Pro family, which jumps from 5F to 56. */
    if (reg_max < reg_min) {
        apollo  = reg_max;
        reg_max = reg_min + 7;
    }

    /* No SPD: split SIMMs into pairs as if they were "DIMM"s. */
    if (!spd_present) {
        dimm = ((reg_max - reg_min) + 1) >> 1; /* amount of "DIMM"s, also used to determine the maximum "DIMM" size */
        spd_legacy_rows(rows, dimm, drb_unit);
    }

    /* Write DRBs for each row. */
    spd_log("SPD: Writing DRBs... regs=[%02X:%02X] unit=%d\n", reg_min, reg_max, drb_unit);
    for (uint8_t row = 0; row <= (reg_max - reg_min); row++) {
        dimm = (row >> 1);
        size = 0;

        if (spd_present) {
            /* SPD enabled: use SPD info for this slot, if present. */
            if (spd_modules[dimm]) {
                if (spd_modules[dimm]->row1 < drb_unit) /* hack within a hack: turn a double-sided DIMM that is too small into a single-sided one */
                    size = (row & 1) ? 0 : drb_unit;
                else
                    size = (row & 1) ? spd_modules[dimm]->row2 : spd_modules[dimm]->row1;
            }
        } else {
            /* No SPD: use the values calculated above. */
            size = (rows[dimm] >> 1);
        }

        /* Determine the DRB register to write. */
        if (two_step)
            drb = reg_min + (row << 1);
        else
            drb = reg_min + row;
        if (apollo && ((drb & 0xf) < 0xa))
            drb = apollo + (drb & 0xf);

        /* Write DRB register, adding the previous DRB's value. */
        if (row == 0)
            regs[drb] = 0;
        else if (apollo && (drb == apollo))
            regs[drb] = regs[drb | 0xf]; /* 5F comes before 56 */
        else
            regs[drb] = regs[drb - 1];
        if (size) {
            /* The Apollo Pro row ending registers only hold address bits 31-24. When the
               rows add up to 4 GB, the BIOS writes FFh to the last one instead of letting
               it wrap around to zero, so do the same. */
            if (apollo && ((regs[drb] + (size / drb_unit)) > 0xff))
                regs[drb] = 0xff;
            else
                regs[drb] += size / drb_unit; /* this will intentionally overflow on 440GX with 2 GB */
        }
        spd_log("SPD: DRB[%d] = %d MB (%02Xh raw)\n", row, size, regs[drb]);
    }
}

/* Needed for 430NX. */
void
spd_write_drbs_with_ext(uint8_t *regs, uint8_t reg_min, uint8_t reg_max, uint8_t drb_unit)
{
    uint8_t  dimm;
    uint8_t  drb;
    uint16_t size;
    uint16_t row_val = 0;
    uint16_t rows[SPD_MAX_SLOTS];
    int      shift;

    /* No SPD: split SIMMs into pairs as if they were "DIMM"s. */
    if (!spd_present) {
        dimm = ((reg_max - reg_min) + 1) >> 1; /* amount of "DIMM"s, also used to determine the maximum "DIMM" size */
        spd_legacy_rows(rows, dimm, drb_unit);
    }

    /* Write DRBs for each row. */
    spd_log("SPD: Writing DRBs... regs=[%02X:%02X] unit=%d\n", reg_min, reg_max, drb_unit);
    for (uint8_t row = 0; row <= (reg_max - reg_min); row++) {
        dimm = (row >> 1);
        size = 0;

        if (spd_present) {
            /* SPD enabled: use SPD info for this slot, if present. */
            if (spd_modules[dimm]) {
                if (spd_modules[dimm]->row1 < drb_unit) /* hack within a hack: turn a double-sided DIMM that is too small into a single-sided one */
                    size = (row & 1) ? 0 : drb_unit;
                else
                    size = (row & 1) ? spd_modules[dimm]->row2 : spd_modules[dimm]->row1;
            }
        } else {
            /* No SPD: use the values calculated above. */
            size = (rows[dimm] >> 1);
        }

        /* Determine the DRB register to write. */
        drb = reg_min + row;

        /* Write DRB register, adding the previous DRB's value. */
        if (size)
            row_val += size / drb_unit; /* this will intentionally overflow on 440GX with 2 GB */
        regs[drb] = row_val & 0xff;
        drb       = reg_min + 8 + (row >> 1);
        shift = (row & 0x01) << 2;
        /* Limit to 1 GB space, per the 430NX datasheet. */
        regs[drb] = (regs[drb] & ~(0xf << shift)) | (((row_val >> 8) & 3) << shift);
        spd_log("SPD: DRB[%d] = %d MB (%02Xh raw)\n", row, size, regs[drb]);
    }
}

/* Used by ALi M1531 and M1541/2. */
void
spd_write_drbs_interleaved(uint8_t *regs, uint8_t reg_min, uint8_t reg_max, uint8_t drb_unit)
{
    uint8_t  dimm;
    uint8_t  drb;
    uint16_t size;
    uint16_t size_acc = (drb_unit == 1) ? -1 : 0; /* M1531/M1541 = boundary - 1 */
    uint16_t rows[SPD_MAX_SLOTS];

    /* No SPD: split SIMMs into pairs as if they were "DIMM"s. */
    if (!spd_present) {
        dimm = ((reg_max - reg_min) + 1) >> 2; /* amount of "DIMM"s, also used to determine the maximum "DIMM" size */
        spd_legacy_rows(rows, dimm, drb_unit);
    }

    /* Write DRBs for each row. */
    spd_log("SPD: Writing DRBs... regs=[%02X:%02X] unit=%d\n", reg_min, reg_max, drb_unit);
    for (uint8_t row = 0; row <= (reg_max - reg_min); row += 2) {
        dimm = (row >> 2);
        size = 0;

        if (spd_present) {
            /* SPD enabled: use SPD info for this slot, if present. */
            if (spd_modules[dimm]) {
                if (spd_modules[dimm]->row1 < drb_unit) /* hack within a hack: turn a double-sided DIMM that is too small into a single-sided one */
                    size = ((row >> 1) & 1) ? 0 : drb_unit;
                else
                    size = ((row >> 1) & 1) ? spd_modules[dimm]->row2 : spd_modules[dimm]->row1;
            }
        } else {
            /* No SPD: use the values calculated above. */
            size = (rows[dimm] >> 1);
        }

        /* Determine the DRB register to write. */
        drb = reg_min + row;

        /* Calculate previous and new size. */
        size_acc += (size / drb_unit);

        /* Write DRB register, adding the previous DRB's value. */
        regs[drb]     = size_acc & 0xff;
        regs[drb + 1] = (regs[drb + 1] & 0xf0) | ((size_acc >> 8) & 0x0f);

        spd_log("SPD: DRB[%d] = %d MB (%02Xh raw)\n", row >> 1, size, regs[drb]);
    }
}

/* This is needed because the ALi M1621 does this stuff completely differently,
   as it has DRAM bank registers instead of DRAM row boundary registers. */
void
spd_write_drbs_ali1621(uint8_t *regs, uint8_t reg_min, uint8_t reg_max)
{
    uint8_t  dimm;
    uint8_t  drb;
    uint16_t size;
    uint16_t rows[SPD_MAX_SLOTS];

    /* No SPD: split SIMMs into pairs as if they were "DIMM"s. */
    if (!spd_present) {
        dimm = ((reg_max - reg_min) + 1) >> 2; /* amount of "DIMM"s, also used to determine the maximum "DIMM" size */
        spd_legacy_rows(rows, dimm, 4);
    }

    /* Write DRBs for each row. */
    spd_log("SPD: Writing DRBs... regs=[%02X:%02X] unit=%d\n", reg_min, reg_max, drb_unit);
    for (dimm = 0; dimm <= ((reg_max - reg_min) >> 2); dimm++) {
        size = 0;
        drb  = reg_min + (dimm << 2);

        regs[drb]     = 0xff;
        regs[drb + 1] = 0xff;
        regs[drb + 2] = 0x00;
        regs[drb + 3] = 0xf0;

        if (spd_modules[dimm] == NULL)
            continue;

        if (spd_present) {
            /* SPD enabled: use SPD info for this slot, if present. */
            size = (spd_modules[dimm]->row1 + spd_modules[dimm]->row2) >> 1;
        } else {
            /* No SPD: use the values calculated above. */
            size = (rows[dimm] >> 1);
        }

        if (spd_modules[dimm]->row1)
            regs[drb + 3] |= 0x06;

        switch (size) {
            default:
            case 4:
                regs[drb + 2] = 0x00;
                break;
            case 8:
                regs[drb + 2] = 0x10;
                break;
            case 16:
                regs[drb + 2] = 0x20;
                break;
            case 32:
                regs[drb + 2] = 0x30;
                break;
            case 64:
                regs[drb + 2] = 0x40;
                break;
            case 128:
                regs[drb + 2] = 0x50;
                break;
            case 256:
                regs[drb + 2] = 0x60;
                break;
        }

        if (spd_modules[dimm]->row2) {
            regs[drb + 3] |= 0x01;
            regs[drb + 2] |= 0x80;
        }

        spd_log("SPD: DIMM %i: %02X %02X %02X %02X\n", regs[drb], regs[drb + 1], regs[drb + 2], regs[drb + 3]);
    }
}

static const device_t spd_device = {
    .name          = "Serial Presence Detect ROMs",
    .internal_name = "spd",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = spd_init,
    .close         = spd_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
