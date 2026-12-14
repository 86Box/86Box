#ifndef EMU_PC98_BIOS_PATCH_H
#define EMU_PC98_BIOS_PATCH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum pc98_bios_patch_result_t {
    PC98_BIOS_PATCH_UNSUPPORTED = 0,
    PC98_BIOS_PATCH_APPLIED,
    PC98_BIOS_PATCH_ALREADY_APPLIED
} pc98_bios_patch_result_t;

/* Bypass the fatal exits of the DA's timer checks in the loaded 32 KiB
 * ITF buffer. The PIT tests still run. */
pc98_bios_patch_result_t pc98_bios_patch_da_timer(uint8_t *itf, size_t size);

/* Adapt the supported PC-9801-27 ROM to the dual-mode floppy interface.
 * Optionally extend successful AH=84h SENSE calls with disk geometry. */
pc98_bios_patch_result_t pc98_bios_patch_sasi(uint8_t *rom, size_t size, int extended_sense);

#ifdef __cplusplus
}
#endif

#endif
