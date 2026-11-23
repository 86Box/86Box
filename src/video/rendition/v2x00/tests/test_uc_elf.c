/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-081: strict ELF loader checks with an isolated synthetic fixture.
 */
#include "../tools/rdv2x_uc_elf.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void put16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)(value >> 8u);
    p[1] = (uint8_t)value;
}

static void put32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24u);
    p[1] = (uint8_t)(value >> 16u);
    p[2] = (uint8_t)(value >> 8u);
    p[3] = (uint8_t)value;
}

static void make_fixture(uint8_t image[88]) {
    uint8_t *ph;
    memset(image, 0, 88u);
    image[0] = 0x7fu;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 1u;
    image[5] = 2u;
    image[6] = 1u;
    put16(image + 16u, 2u);
    put16(image + 18u, RDV_UC_ELF_MACHINE);
    put32(image + 20u, 1u);
    put32(image + 24u, 0x10u);
    put32(image + 28u, 52u);
    put16(image + 40u, 52u);
    put16(image + 42u, 32u);
    put16(image + 44u, 1u);
    ph = image + 52u;
    put32(ph, 1u);
    put32(ph + 4u, 84u);
    put32(ph + 8u, 0x10u);
    put32(ph + 12u, 0x10u);
    put32(ph + 16u, 4u);
    put32(ph + 20u, 8u);
    put32(ph + 24u, 5u);
    put32(ph + 28u, 4u);
    image[84] = 0x76u;
    image[85] = 0x00u;
    image[86] = 0x00u;
    image[87] = 0x00u;
}

static void test_sha256(void) {
    static const uint8_t abc[] = {'a', 'b', 'c'};
    char digest[65];
    assert(rdv_uc_sha256_hex(abc, sizeof(abc), digest) == RDV_OK);
    assert(strcmp(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
}

static void test_load_segments_and_bss(void) {
    uint8_t image[88];
    uint8_t local[64];
    rdv_uc_image_info info;
    memset(local, 0xa5, sizeof(local));
    make_fixture(image);
    assert(rdv_uc_elf32_be_load(image, sizeof(image), local, sizeof(local), &info) == RDV_OK);
    assert(info.entry == 0x10u && info.machine == RDV_UC_ELF_MACHINE);
    assert(info.program_header_count == 1u && info.load_segment_count == 1u);
    assert(info.file_bytes_loaded == 4u && info.bss_bytes_zeroed == 4u);
    assert(info.segments[0].address == 0x10u);
    assert(local[0x10] == 0x76u && local[0x11] == 0x00u && local[0x12] == 0x00u &&
           local[0x13] == 0x00u);
    assert(local[0x14] == 0u && local[0x15] == 0u && local[0x16] == 0u && local[0x17] == 0u);
    assert(local[0x0f] == 0xa5u && local[0x18] == 0xa5u);
    assert(strlen(info.sha256) == 64u);
}

static void test_rejects_bad_identity_and_ranges(void) {
    uint8_t image[88];
    uint8_t local[64];
    uint8_t before[64];
    rdv_uc_image_info info;
    make_fixture(image);
    memset(local, 0x5a, sizeof(local));
    memcpy(before, local, sizeof(local));

    image[5] = 1u;
    assert(rdv_uc_elf32_be_load(image, sizeof(image), local, sizeof(local), &info) ==
           RDV_ERR_CONFIG);
    assert(memcmp(local, before, sizeof(local)) == 0);

    make_fixture(image);
    put16(image + 18u, 0x1234u);
    assert(rdv_uc_elf32_be_load(image, sizeof(image), local, sizeof(local), &info) ==
           RDV_ERR_CONFIG);
    assert(memcmp(local, before, sizeof(local)) == 0);

    make_fixture(image);
    put32(image + 52u + 16u, 9u); /* p_filesz > p_memsz */
    assert(rdv_uc_elf32_be_load(image, sizeof(image), local, sizeof(local), &info) ==
           RDV_ERR_CONFIG);
    assert(memcmp(local, before, sizeof(local)) == 0);

    make_fixture(image);
    put32(image + 52u + 8u, 0x40u); /* outside local memory */
    put32(image + 52u + 12u, 0x40u);
    put32(image + 24u, 0x40u);
    assert(rdv_uc_elf32_be_load(image, sizeof(image), local, sizeof(local), &info) ==
           RDV_ERR_MEMORY);
    assert(memcmp(local, before, sizeof(local)) == 0);

    make_fixture(image);
    put32(image + 52u + 12u, 0x11u); /* unsupported no-MMU mapping */
    assert(rdv_uc_elf32_be_load(image, sizeof(image), local, sizeof(local), &info) ==
           RDV_ERR_CONFIG);
    assert(memcmp(local, before, sizeof(local)) == 0);

    make_fixture(image);
    assert(rdv_uc_elf32_be_load(image, sizeof(image) - 1u, local, sizeof(local), &info) ==
           RDV_ERR_CONFIG);
    assert(memcmp(local, before, sizeof(local)) == 0);
}

int main(void) {
    test_sha256();
    test_load_segments_and_bss();
    test_rejects_bad_identity_and_ranges();
    puts("V2200 ELF loader tests passed");
    return 0;
}
