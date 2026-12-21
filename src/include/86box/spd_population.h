/* SPDX-License-Identifier: GPL-2.0-or-later
 * Shared module sizing and optional physical bank layout.
 * Autofill algorithm copyright 2020 RichardG.
 */
#ifndef EMU_SPD_POPULATION_H
#define EMU_SPD_POPULATION_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <86box/spd.h>

#ifndef SPD_POPULATE_LOG
#    define SPD_POPULATE_LOG(...) ((void) 0)
#endif

static inline uint16_t
spd_floor_power(uint16_t size)
{
    uint16_t power = 1;
    while ((size >>= 1))
        power <<= 1;
    return power;
}

static inline int
spd_compare_sizes(const void *elem1, const void *elem2)
{
    const uint16_t a = *((const uint16_t *) elem1);
    const uint16_t b = *((const uint16_t *) elem2);
    return ((a > b) ? -1 : ((a < b) ? 1 : 0));
}

static inline void
spd_populate(uint16_t *rows, uint8_t slot_count, uint16_t total_size, uint16_t min_module_size, uint16_t max_module_size, uint8_t enable_asym)
{
    uint8_t  row;
    uint8_t  next_empty_row;
    uint8_t  split;
    uint16_t asym;

    /* Populate rows with modules in power-of-2 capacities. */
    memset(rows, 0, SPD_MAX_SLOTS * sizeof(*rows));
    if (!slot_count || slot_count > SPD_MAX_SLOTS || !max_module_size)
        return;
    for (row = 0; row < slot_count && total_size; row++) {
        /* populate slot */
        rows[row] = spd_floor_power(total_size < max_module_size ? total_size : max_module_size);
        if (total_size >= rows[row]) {
            SPD_POPULATE_LOG("SPD: Initial row %d = %d MB\n", row, rows[row]);
            total_size -= rows[row];
        } else {
            rows[row] = 0;
            break;
        }
    }

    /* Did we populate all the RAM? */
    if (total_size) {
        /* Work backwards to add the missing RAM as asymmetric modules if possible. */
        if (enable_asym) {
            row = slot_count - 1;
            do {
                asym = (spd_floor_power(total_size < rows[row] ? total_size : rows[row]));
                if (rows[row] + asym <= max_module_size) {
                    rows[row] += asym;
                    total_size -= asym;
                }
            } while ((row-- > 0) && total_size);
        }

        if (total_size) /* still not enough */
            SPD_POPULATE_LOG("SPD: Not enough RAM slots (%d) to cover memory (%d MB short)\n", slot_count, total_size);
    }

    /* Populate empty rows by splitting modules... */
    split = (total_size == 0); /* ...if possible. */
    while (split) {
        /* Look for a module to split. */
        split = 0;
        for (row = 0; row < slot_count; row++) {
            if ((rows[row] <= (min_module_size << 1)) || (rows[row] != spd_floor_power(rows[row])))
                continue; /* no module here, module is too small to be split, or asymmetric module */

            /* Find next empty row. */
            next_empty_row = 0;
            for (uint8_t i = row + 1; i < slot_count && !next_empty_row; i++) {
                if (!rows[i])
                    next_empty_row = i;
            }
            if (!next_empty_row)
                break; /* no empty rows left */

            /* Split the module into its own row and the next empty row. */
            SPD_POPULATE_LOG("SPD: splitting row %d (%d MB) into %d and %d (%d MB each)\n", row, rows[row], row, next_empty_row, rows[row] >> 1);
            rows[row] = rows[next_empty_row] = rows[row] >> 1;
            split                            = 1;
            break;
        }

        /* Sort rows by descending capacity if any were split. */
        if (split)
            qsort(rows, slot_count, sizeof(uint16_t), spd_compare_sizes);
    }
}

#undef SPD_POPULATE_LOG

/* A capacity is either a symmetric DIMM or two different power-of-two
   ranks. Never round a custom size or invent a third rank. */
static inline int
spd_valid_dimm(uint32_t kib, uint16_t max_mb, int asymmetric)
{
    if (kib < 8192 || kib > max_mb * 1024U || kib % 1024)
        return 0;
    uint16_t mb   = kib / 1024;
    uint16_t rest = mb - spd_floor_power(mb);
    return !rest || (asymmetric && rest >= 8 && rest == spd_floor_power(rest));
}

/* Verified combination boards only. Two matched 72-pin SIMMs per
   64-bit bank. A SIMM map must never disable SPD on a DIMM-only board. */
static inline int
spd_combo_simm(const char *id, uint32_t bank_kib)
{
    if (!strcmp(id, "m5ata"))
        return !bank_kib || (bank_kib >= 8192 && bank_kib <= 131072);
    if (!strcmp(id, "ficva503p"))
        return !bank_kib || (bank_kib >= 16384 && bank_kib <= 262144);
    return 0;
}

/* One value in KiB per *bank*, including explicit holes. A SIMM bank
   consists of matched modules, a DIMM bank contains one DIMM. */
typedef struct spd_banks_t {
    uint32_t kib[SPD_MAX_SLOTS];
    uint8_t  count;
    uint8_t  width;
} spd_banks_t;

static inline int
spd_parse_banks(spd_banks_t *out, const char *text, uint32_t total_kib)
{
    spd_banks_t result = { { 0 }, 0, 0 };
    if (!text || !total_kib)
        return 0;
    if (!strncmp(text, "dimm:", 5)) {
        result.width = 64;
        text += 5;
    } else if (!strncmp(text, "simm72:", 7) || !strncmp(text, "simm30:", 7)) {
        result.width = text[4] == '7' ? 32 : 8;
        text += 7;
    } else
        return 0;
    for (;;) {
        uint32_t size = 0;
        if (result.count == SPD_MAX_SLOTS || *text < '0' || *text > '9')
            return 0;
        while (*text >= '0' && *text <= '9') {
            size = size * 10 + (*text++ - '0');
            if (size > 1024 * 1024 || size > total_kib)
                return 0;
        }
        if (size && (size % 256 || (result.width != 64 && (size & (size - 1)))))
            return 0;
        result.kib[result.count++] = size;
        total_kib -= size;
        if (!*text) break;
        if (*text++ != ',') return 0;
    }
    if (total_kib)
        return 0;
    *out = result;
    return 1;
}

#endif
