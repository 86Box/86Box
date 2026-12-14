/* PC-98 firmware compatibility patches.
 * These change loaded buffers only. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <86box/pc98_bios_patch.h>

#define VX_ITF_SIZE   0x8000u
#define DA_ITF_SIZE   0x8000u
#define SASI_ROM_SIZE 0x1000u

pc98_bios_patch_result_t
pc98_bios_patch_vx_timer(uint8_t *itf, size_t size)
{
    static const size_t  branches[]          = { 0x0900, 0x096c, 0x0980, 0x09ac };
    static const uint8_t original_branches[] = { 0x75, 0x74, 0x74, 0x74 };
    static const uint8_t yll_timeout[]       = {
        0xbe, 0xcc, 0x17, 0xbc, 0xdd, 0x09, 0xe9, 0x86, 0x0e, 0xf4
    };
    static const uint8_t apc_timeout[] = {
        0xbe, 0x4d, 0x18, 0xbc, 0xf3, 0x09, 0xe9, 0xf1, 0x0e, 0xf4
    };
    static const uint8_t timeout_replacement[] = {
        /* MOV AL,FF; OUT 02,AL; JMP +4; four NOPs.
         * A successful IRQ0 handler masks the master PIC before returning.
         * Do the same when its bounded 32-iteration wait times out, then
         * retain the firmware's final channel-zero reload at 09DE (YLL) or 09F4 (G8APC). */
        0xb0, 0xff, 0xe6, 0x02, 0xeb, 0x04, 0x90, 0x90, 0x90, 0x90
    };

    if (!itf || size != VX_ITF_SIZE)
        return PC98_BIOS_PATCH_UNSUPPORTED;

    /* Both G8APC sets share the same ITF. Its timer checks moved by
     * 16h bytes and the timeout diagnostic uses different addresses. */
    const int apc = !memcmp(itf + 0x09ea, apc_timeout, sizeof(apc_timeout)) ||
                    !memcmp(itf + 0x09ea, timeout_replacement, sizeof(timeout_replacement));
    uint8_t       *code             = itf + (apc ? 0x16 : 0);
    const uint8_t *timeout_original = apc ? apc_timeout : yll_timeout;
    int            patched          = !memcmp(code + 0x09d4, timeout_replacement, sizeof(timeout_replacement));
    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++)
        patched &= code[branches[i]] == 0xeb && code[branches[i] + 1] == 0x0a;
    if (patched)
        return PC98_BIOS_PATCH_ALREADY_APPLIED;

    /* Check every patch site before the first mutation. */
    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
        if (code[branches[i]] != original_branches[i] || code[branches[i] + 1] != 0x0a)
            return PC98_BIOS_PATCH_UNSUPPORTED;
    }
    if (memcmp(code + 0x09d4, timeout_original, sizeof(timeout_replacement)) || itf[0x7fec] || itf[0x7fed])
        return PC98_BIOS_PATCH_UNSUPPORTED;

    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++)
        code[branches[i]] = 0xeb;
    memcpy(code + 0x09d4, timeout_replacement, sizeof(timeout_replacement));

    /* The ITF self-test checks the even and odd ROM lanes independently. */
    uint8_t lane_sum[2] = { 0, 0 };
    for (size_t i = 0; i < VX_ITF_SIZE; i++)
        lane_sum[i & 1u] += itf[i];
    itf[0x7fec] = (uint8_t) -lane_sum[0];
    itf[0x7fed] = (uint8_t) -lane_sum[1];

    return PC98_BIOS_PATCH_APPLIED;
}

pc98_bios_patch_result_t
pc98_bios_patch_da_timer(uint8_t *itf, size_t size)
{
    static const size_t  branches[]          = { 0x0d4b, 0x0dbd, 0x0dd1, 0x0dfd };
    static const uint8_t original_branches[] = { 0x75, 0x74, 0x74, 0x74 };
    static const uint8_t timeout_original[]  = {
        0xbe, 0x68, 0x1d, 0xbc, 0x2e, 0x0e, 0xe9, 0x8f, 0x10, 0xf4
    };
    static const uint8_t timeout_replacement[] = {
        /* MOV AL,FF; OUT 02,AL; JMP 0E2F; four NOPs. */
        0xb0, 0xff, 0xe6, 0x02, 0xeb, 0x04, 0x90, 0x90, 0x90, 0x90
    };

    if (!itf || size != DA_ITF_SIZE)
        return PC98_BIOS_PATCH_UNSUPPORTED;

    int patched = !memcmp(itf + 0x0e25, timeout_replacement, sizeof(timeout_replacement));
    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++)
        patched &= itf[branches[i]] == 0xeb && itf[branches[i] + 1] == 0x0a;
    if (patched)
        return PC98_BIOS_PATCH_ALREADY_APPLIED;

    /* Check every patch site before the first mutation. */
    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
        if (itf[branches[i]] != original_branches[i] || itf[branches[i] + 1] != 0x0a)
            return PC98_BIOS_PATCH_UNSUPPORTED;
    }
    if (memcmp(itf + 0x0e25, timeout_original, sizeof(timeout_original)) || itf[0x7fec] || itf[0x7fed])
        return PC98_BIOS_PATCH_UNSUPPORTED;

    for (size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++)
        itf[branches[i]] = 0xeb;
    memcpy(itf + 0x0e25, timeout_replacement, sizeof(timeout_replacement));

    /* ITF 05B5 sums even and odd ROM lanes independently into DL and DH.
     * Both must remain zero or its checksum self-test hangs at 05CB. */
    uint8_t lane_sum[2] = { 0, 0 };
    for (size_t i = 0; i < DA_ITF_SIZE; i++)
        lane_sum[i & 1u] += itf[i];
    itf[0x7fec] = (uint8_t) -lane_sum[0];
    itf[0x7fed] = (uint8_t) -lane_sum[1];

    return PC98_BIOS_PATCH_APPLIED;
}

pc98_bios_patch_result_t
pc98_bios_patch_sasi(uint8_t *rom, size_t size, int extended_sense)
{
    enum { sense_shim_offset = 0x500, checksum_offset = 0x5fe, sense_entry = 0x75f };
    static const uint8_t sense_shim[] = {
        /* Call the original SENSE. Keep AH, errors, and non-extended calls.
         * For extended SENSE, BP points to the original register frame.
         * DX is an output; callers need not initialize it to zero. */
        0xe8, 0xd3, 0x03, 0x80, 0xfc, 0x20, 0x73, 0x55, 0x80, 0x7e,
        0x01, 0x84, 0x75, 0x4f,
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
    /* The ROM's 1 MB BIOS uses ports 90h/92h directly. Select 1 MB drive
     * mode at BEh, reproduce the idle poll and rejoin its command routine.
     * 580h: IN AL,BEh; OR AL,2; OUT BEh,AL; IN AL,90h; TEST AL,10h;
     *       JNZ 586h; JMP 2DFh. */
    static const uint8_t fdc_command[] = {
        0xe4, 0xbe, 0x0c, 0x02, 0xe6, 0xbe, 0xe4, 0x90,
        0xa8, 0x10, 0x75, 0xfa, 0xe9, 0x50, 0xfd
    };
    /* In fixed 640 KB mode, the 1 MB bank reads as an open bus. Leave the
     * motherboard's floppy BIOS in place instead of polling that bank.
     * Both entry points preserve AX across the probe. */
    static const uint8_t fdc_init[] = {
        /* Preserve the original option registration in both modes.
         * 590h: MOV BYTE [BX],C9h; PUSH AX; IN AL,90h; CMP AL,FFh;
         *       POP AX; JE 59Eh; JMP 33h; RET. */
        0xc6, 0x07, 0xc9, 0x50, 0xe4, 0x90, 0x3c, 0xff,
        0x58, 0x74, 0x03, 0xe9, 0x95, 0xfa, 0xc3
    };
    static const uint8_t fdc_finish_init[] = {
        /* 5A0h: PUSH AX; IN AL,90h; CMP AL,FFh; POP AX; JE 5ABh;
         *       JMP 109h; RET. */
        0x50, 0xe4, 0x90, 0x3c, 0xff, 0x58, 0x74, 0x03,
        0xe9, 0x5e, 0xfb, 0xc3
    };

    if (!rom || size != SASI_ROM_SIZE)
        return PC98_BIOS_PATCH_UNSUPPORTED;

    const int floppy_patched = !memcmp(rom + 0x580, fdc_command, sizeof(fdc_command))
                               && !memcmp(rom + 0x590, fdc_init, sizeof(fdc_init))
                               && !memcmp(rom + 0x5a0, fdc_finish_init, sizeof(fdc_finish_init))
                               && !memcmp(rom + 0x2d9, (const uint8_t[]) { 0xe9, 0xa4, 0x02 }, 3)
                               && !memcmp(rom + 0x030, (const uint8_t[]) { 0xe9, 0x5d, 0x05 }, 3)
                               && !memcmp(rom + 0x03d, (const uint8_t[]) { 0xe9, 0x60, 0x05 }, 3);
    const int sense_patched = rom[sense_entry] == (sense_shim_offset & 0xff)
                              && rom[sense_entry + 1] == (sense_shim_offset >> 8)
                              && !memcmp(rom + sense_shim_offset, sense_shim, sizeof(sense_shim));
    if (floppy_patched && (!extended_sense || sense_patched))
        return PC98_BIOS_PATCH_ALREADY_APPLIED;

    memcpy(rom + 0x580, fdc_command, sizeof(fdc_command));
    memcpy(rom + 0x590, fdc_init, sizeof(fdc_init));
    memcpy(rom + 0x5a0, fdc_finish_init, sizeof(fdc_finish_init));
    memcpy(rom + 0x2d9, (const uint8_t[]) { 0xe9, 0xa4, 0x02 }, 3); /* JMP 580h */
    memcpy(rom + 0x030, (const uint8_t[]) { 0xe9, 0x5d, 0x05 }, 3); /* JMP 590h */
    memcpy(rom + 0x03d, (const uint8_t[]) { 0xe9, 0x60, 0x05 }, 3); /* JMP 5A0h */
    if (extended_sense) {
        memcpy(rom + sense_shim_offset, sense_shim, sizeof(sense_shim));
        rom[sense_entry]     = sense_shim_offset & 0xff;
        rom[sense_entry + 1] = sense_shim_offset >> 8;
    }

    rom[checksum_offset] = rom[checksum_offset + 1] = 0;
    uint8_t lane_sum[2] = { 0, 0 };
    for (size_t i = 0; i < size; i++)
        lane_sum[i & 1u] += rom[i];
    rom[checksum_offset]     = (uint8_t) -lane_sum[0];
    rom[checksum_offset + 1] = (uint8_t) -lane_sum[1];
    return PC98_BIOS_PATCH_APPLIED;
}
