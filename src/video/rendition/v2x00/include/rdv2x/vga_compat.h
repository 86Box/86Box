/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-056: V2200 specification section 11 (VGA/VESA decode).
 * RDV-EVID-057, RDV-EVID-063: BankSelect mapping (section 5.2, table 5.2).
 * This pure interface specifies bus decode only. VGA registers, planar
 * writes and rasterization belong to 86Box's existing svga_t core.
 */
#ifndef RDV2X_VGA_COMPAT_H
#define RDV2X_VGA_COMPAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RDV_VGA_MODE_VESA = 0x01u,
    RDV_VGA_MODE_VGA = 0x02u,
    RDV_VGA_MODE_VGA32 = 0x04u,
    RDV_VGA_MODE_DMA = 0x08u,
    RDV_VGA_BANK_MASK = 0x00ffe000u,
    RDV_VGA_APERTURE = 0x10000u
};

#define RDV_VGA_BANK_ROM UINT32_C(0x80000000)

typedef enum rdv_legacy_window {
    RDV_LEGACY_DISABLED = 0,
    RDV_LEGACY_PLANAR_VGA,
    RDV_LEGACY_LINEAR_VESA
} rdv_legacy_window;

typedef struct rdv_vga_decode {
    rdv_legacy_window window;
    bool port_decode;
    bool drive_legacy_display;
} rdv_vga_decode;

/* pci_cmd: bit0 IO, bit1 memory. VGA mode always takes priority over VESA.
 * The PCI display strap is selected by the board at initialization; callers
 * must not use this policy to infer that a non-VGA-strap board is VGA. */
rdv_vga_decode rdv_vga_decode_mode(uint8_t mode, uint8_t pci_cmd);

/* Hardware selection per V2200 spec Table 5.14a: CRTCCtl.VideoEnable
 * selects NATIVE output even while Mode.VGA_Mode remains set. */
bool rdv_vga_legacy_scanout(uint8_t mode, uint32_t crtc_ctl);

/* RDV-EVID-064: A software compatibility fallback for an emulator without
 * native scanout. This is intentionally NOT the V2200's physical display
 * mux: when VGA_Mode remains set and the native renderer is unavailable,
 * retain a visible legacy VGA screen instead of suppressing all output.
 * Set fallback_enabled=false to return to strict documented routing.
 */
bool rdv_vga_compat_scanout(uint8_t mode, uint32_t crtc_ctl, bool fallback_enabled);

/* Translate an absolute 0xA0000..0xAFFFF guest address to a local offset.
 * The physical memory region is not wrapped on a shorter VRAM size: an
 * out-of-bounds access fails. ROM-selected banks are reported explicitly.
 */
bool rdv_vga_vesa_address(uint32_t bank_select, uint32_t guest_address, size_t local_bytes,
                          size_t option_rom_bytes, uint32_t *offset, bool *rom_selected);

/* Standard x86 option-ROM byte 2 reports image length in 512-byte units.
 * Only accept naturally aligned power-of-two lengths that fit the read
 * buffer. Invalid/unknown layouts retain the given maximum length.
 * This is a software mapping rule, not a V2100 ROM-size assumption. */
size_t rdv_vga_x86_rom_length(const uint8_t *rom, size_t buffer_bytes);

/* The documented V2200 extended VGA ports are read-only PCI BAR fields. */
bool rdv_vga_extended_read(uint16_t port, uint32_t local_bar, uint32_t io_bar, uint8_t *value);

#endif
