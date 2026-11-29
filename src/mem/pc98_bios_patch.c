/* Optional, version-checked PC-98 firmware compatibility patches.
 * These change loaded buffers only. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <86box/pc98_bios_patch.h>

#define VX_ITF_SIZE          0x8000u
#define VX_ITF_ORIGINAL_HASH UINT64_C(0x40ec270e008f53e9)
#define VX_ITF_PATCHED_HASH  UINT64_C(0xc9958255f5a6e707)

#define SASI_ROM_SIZE        0x1000u
#define SASI_ORIGINAL_HASH   UINT64_C(0xaf9e953913ce1c55)
#define SASI_PATCHED_HASH    UINT64_C(0x109d0ec0adac62e9)

static uint64_t
rom_fingerprint(const uint8_t *rom, size_t size)
{
    /* FNV-1a identifies the supported complete firmware revision. It is a
     * version check, not an authentication or security mechanism. */
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < size; i++)
        hash = (hash ^ rom[i]) * UINT64_C(0x100000001b3);
    return hash;
}

pc98_bios_patch_result_t
pc98_bios_patch_vx_timer(uint8_t *itf, size_t size)
{
    static const size_t  branches[]          = { 0x0900, 0x096c, 0x0980, 0x09ac };
    static const uint8_t original_branches[] = { 0x75, 0x74, 0x74, 0x74 };
    static const uint8_t timeout_original[]  = {
        0xbe, 0xcc, 0x17, 0xbc, 0xdd, 0x09, 0xe9, 0x86, 0x0e, 0xf4
    };
    static const uint8_t timeout_replacement[] = {
        /* MOV AL,FF; OUT 02,AL; JMP 09DE; four NOPs.
         * A successful IRQ0 handler masks the master PIC before returning.
         * Do the same when its bounded 32-iteration wait times out, then
         * retain the firmware's final channel-zero reload at 09DE. */
        0xb0, 0xff, 0xe6, 0x02, 0xeb, 0x04, 0x90, 0x90, 0x90, 0x90
    };

    if (!itf || size != VX_ITF_SIZE)
        return PC98_BIOS_PATCH_UNSUPPORTED;

    const uint64_t hash = rom_fingerprint(itf, size);
    if (hash == VX_ITF_PATCHED_HASH)
        return PC98_BIOS_PATCH_ALREADY_APPLIED;
    if (hash != VX_ITF_ORIGINAL_HASH)
        return PC98_BIOS_PATCH_UNSUPPORTED;

    /* Check every patch site before the first mutation. The full fingerprint
     * also validates the zero-filled padding used for checksum compensation. */
    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
        if (itf[branches[i]] != original_branches[i] || itf[branches[i] + 1] != 0x0a)
            return PC98_BIOS_PATCH_UNSUPPORTED;
    }
    if (memcmp(itf + 0x09d4, timeout_original, sizeof(timeout_original)) || itf[0x7fec] || itf[0x7fed])
        return PC98_BIOS_PATCH_UNSUPPORTED;

    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++)
        itf[branches[i]] = 0xeb;
    memcpy(itf + 0x09d4, timeout_replacement, sizeof(timeout_replacement));

    /* ITF 04BC sums even and odd ROM lanes independently into DL and DH.
     * Both must remain zero or its checksum self-test hangs at 04D2. */
    uint8_t lane_sum[2] = { 0, 0 };
    for (size_t i = 0; i < VX_ITF_SIZE; i++)
        lane_sum[i & 1u] += itf[i];
    itf[0x7fec] = (uint8_t) -lane_sum[0];
    itf[0x7fed] = (uint8_t) -lane_sum[1];

    return PC98_BIOS_PATCH_APPLIED;
}

pc98_bios_patch_result_t
pc98_bios_patch_sasi_geometry(uint8_t *rom, size_t size)
{
    enum { shim_offset = 0x500, checksum_offset = 0x5fe, sense_entry = 0x75f };
    static const uint8_t shim[] = {
        /* Call the original SENSE. Keep AH, errors, and non-extended calls.
         * For extended SENSE, BP points to the original register frame. */
        0xe8, 0xd3, 0x03, 0x80, 0xfc, 0x20, 0x73, 0x5b, 0x80, 0x7e,
        0x01, 0x84, 0x75, 0x55, 0x83, 0x7e, 0x06, 0x00, 0x75, 0x4f,
        /* Check the requested unit against the firmware's attached-drive bitmap. */
        0x8a, 0x4e, 0x00, 0x80, 0xe1, 0x7f, 0x80, 0xf9, 0x01, 0x77,
        0x44, 0xb0, 0x01, 0xd2, 0xe0, 0x84, 0x06, 0x5d, 0x05, 0x74,
        0x3a,
        /* Check the segment and search the seven connected profile pointers. */
        0x8c, 0xc2, 0x8c, 0xc9, 0x39, 0xca, 0x75, 0x32, 0xbe, 0x7c,
        0x0c, 0xb9, 0x07, 0x00, 0x2e, 0x3b, 0x1c, 0x74, 0x07, 0x83,
        0xc6, 0x02, 0xe2, 0xf6, 0xeb, 0x20,
        /* Use BIOS-visible heads. The 4-head 20 MB profile exposes eight
         * heads to BIOS callers, so it has half as many full cylinders. */
        0x26, 0x8b, 0x4f, 0x04, 0x86, 0xcd, 0x41, 0x81, 0xfb, 0xfc,
        0x0c, 0x75, 0x02, 0xd1, 0xe9, 0x89, 0x4e, 0x04, 0x26, 0x8a,
        0x77, 0x18, 0xb2, 0x21, 0x89, 0x56, 0x06, 0xc7, 0x46, 0x02,
        0x00, 0x01, 0xc3
    };

    if (!rom || size != SASI_ROM_SIZE)
        return PC98_BIOS_PATCH_UNSUPPORTED;

    const uint64_t hash = rom_fingerprint(rom, size);
    if (hash == SASI_PATCHED_HASH)
        return PC98_BIOS_PATCH_ALREADY_APPLIED;
    if (hash != SASI_ORIGINAL_HASH)
        return PC98_BIOS_PATCH_UNSUPPORTED;

    /* The fingerprint verifies the dispatch table and zero-filled padding. */
    memcpy(rom + shim_offset, shim, sizeof(shim));
    rom[sense_entry]     = shim_offset & 0xff;
    rom[sense_entry + 1] = shim_offset >> 8;

    uint8_t lane_sum[2] = { 0, 0 };
    for (size_t i = 0; i < size; i++)
        lane_sum[i & 1u] += rom[i];
    rom[checksum_offset]     = (uint8_t) -lane_sum[0];
    rom[checksum_offset + 1] = (uint8_t) -lane_sum[1];
    return PC98_BIOS_PATCH_APPLIED;
}
