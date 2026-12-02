/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-088: candidate V2200 EPROM view derived from the supplied option ROM.
 * Word-lane reversal and 32 KiB mirroring are an E1 software inference, not a
 * verified electrical capture. Call only for the explicit V2200 EPROM profile.
 */
#ifndef RDV2X_BOOT_ROM_H
#define RDV2X_BOOT_ROM_H
#include "types.h"

/* Expand a power-of-two ROM image into the 128 KiB RISC EPROM aperture.
 * Each 32-bit word is lane-reversed for the RISC's canonical big-endian fetch,
 * then the source image is mirrored throughout the aperture. */
rdv_result rdv_boot_rom_expand_v2200(const uint8_t *source, size_t source_bytes, uint8_t *view,
                                     size_t view_bytes);

#endif
