/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-056: V2200 specification §§5.12, 11 (mode and VGA decode).
 * RDV-EVID-057, RDV-EVID-063: V2200 specification table 5.2 (BankSelect, extended ports).
 * No custom VGA register file or rendering is implemented in this module.
 */
#include "rdv2x/vga_compat.h"

rdv_vga_decode rdv_vga_decode_mode(uint8_t mode, uint8_t pci_cmd) {
    rdv_vga_decode out = {RDV_LEGACY_DISABLED, false, false};
    const bool vga = (mode & RDV_VGA_MODE_VGA) != 0u;
    const bool vesa = (mode & RDV_VGA_MODE_VESA) != 0u;

    out.port_decode = (pci_cmd & 1u) != 0u && (vga || vesa);
    if (pci_cmd & 2u) {
        if (vga)
            out.window = RDV_LEGACY_PLANAR_VGA;
        else if (vesa)
            out.window = RDV_LEGACY_LINEAR_VESA;
    }
    out.drive_legacy_display = vga;
    return out;
}

bool rdv_vga_legacy_scanout(uint8_t mode, uint32_t crtc_ctl) {
    /* V2200 spec table 5.14a: CRTCCtl bit12 selects native video. */
    return (mode & RDV_VGA_MODE_VGA) != 0u && (crtc_ctl & 0x1000u) == 0u;
}

/* RDV-EVID-064: retain VGA presentation as a clearly labeled compromise.
 * Until a native renderer exists, strict hardware routing would transition
 * from a working VGA BIOS screen straight into a permanently blank display.
 */
bool rdv_vga_compat_scanout(uint8_t mode, uint32_t crtc_ctl, bool fallback_enabled) {
    return rdv_vga_legacy_scanout(mode, crtc_ctl) ||
           (fallback_enabled && (mode & RDV_VGA_MODE_VGA) != 0u);
}

bool rdv_vga_vesa_address(uint32_t bank_select, uint32_t guest_address, size_t local_bytes,
                          size_t option_rom_bytes, uint32_t *offset, bool *rom_selected) {
    uint32_t mapped;
    bool use_rom;
    if (!offset || !rom_selected || guest_address < 0x000a0000u || guest_address >= 0x000b0000u)
        return false;

    mapped = (bank_select & RDV_VGA_BANK_MASK) + (guest_address - 0x000a0000u);
    use_rom = (bank_select & RDV_VGA_BANK_ROM) != 0u;
    if ((uint64_t)mapped >= (use_rom ? option_rom_bytes : local_bytes))
        return false;
    *offset = mapped;
    *rom_selected = use_rom;
    return true;
}

bool rdv_vga_extended_read(uint16_t port, uint32_t local_bar, uint32_t io_bar, uint8_t *value) {
    if (!value)
        return false;
    if (port == 0x03deu)
        *value = (uint8_t)(local_bar >> 24);
    else if (port == 0x03dfu)
        *value = (uint8_t)(io_bar >> 8);
    else
        return false;
    return true;
}

/* RDV-EVID-063: the conventional PC x86 option-ROM image header is
 * distinct from the V2200 RISC's external EPROM address space.
 * Retain the original maximum for nonstandard/malformed images.
 */
size_t rdv_vga_x86_rom_length(const uint8_t *rom, size_t buffer_bytes) {
    size_t bytes;
    if (!rom || buffer_bytes < 512u || rom[0] != 0x55u || rom[1] != 0xaau || rom[2] == 0u)
        return buffer_bytes;
    bytes = (size_t)rom[2] * 512u;
    if (bytes > buffer_bytes || (bytes & (bytes - 1u)) != 0u)
        return buffer_bytes;
    return bytes;
}
