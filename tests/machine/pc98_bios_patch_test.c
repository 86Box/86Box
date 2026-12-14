#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/pc98_bios_patch.h>

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            failures++;                                                \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        }                                                              \
    } while (0)

static void
check_lanes(const uint8_t *rom, size_t size)
{
    unsigned even = 0, odd = 0;
    for (size_t i = 0; i < size; i += 2) {
        even += rom[i];
        odd += rom[i + 1];
    }
    CHECK((even & 255u) == 0);
    CHECK((odd & 255u) == 0);
}

static int
read_rom(const char *directory, const char *name, uint8_t *bytes, size_t size)
{
    char path[2048];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return 0;
    const int valid = fread(bytes, 1, size, fp) == size && fgetc(fp) == EOF;
    fclose(fp);
    return valid;
}

static int
test_sasi_rom(const char *directory)
{
    uint8_t original[0x1000], image[0x1000], snapshot[0x1000];
    if (!read_rom(directory, "sasi.rom", original, sizeof(original)))
        return 77;

    memcpy(image, original, sizeof(image));
    const pc98_bios_patch_result_t result = pc98_bios_patch_sasi(image, sizeof(image), 1);
    if (result == PC98_BIOS_PATCH_UNSUPPORTED) {
        CHECK(!memcmp(image, original, sizeof(image)));
        printf("Supplied PC-9801-27 ROM revision is unsupported\n");
        return failures ? 1 : 77;
    }
    CHECK(result == PC98_BIOS_PATCH_APPLIED);
    CHECK(image[0x75f] == 0x00 && image[0x760] == 0x05);
    CHECK(image[0x500] == 0xe8 && image[0x55d] == 0xc3);
    CHECK(!memcmp(image + 0x2d9, (const uint8_t[]) { 0xe9, 0xa4, 0x02 }, 3));
    CHECK(!memcmp(image + 0x030, (const uint8_t[]) { 0xe9, 0x5d, 0x05 }, 3));
    CHECK(!memcmp(image + 0x03d, (const uint8_t[]) { 0xe9, 0x60, 0x05 }, 3));
    CHECK(image[0x580] == 0xe4 && image[0x58e] == 0xfd);
    CHECK(image[0x590] == 0xc6 && image[0x59e] == 0xc3);
    CHECK(image[0x5a0] == 0x50 && image[0x5ab] == 0xc3);
    check_lanes(image, sizeof(image));
    for (size_t i = 0; i < sizeof(image); i++) {
        if ((i >= 0x500 && i <= 0x55d) || (i >= 0x580 && i <= 0x5ab) ||
            (i >= 0x2d9 && i <= 0x2db) || (i >= 0x30 && i <= 0x32) ||
            (i >= 0x3d && i <= 0x3f) || i == 0x5fe || i == 0x5ff || i == 0x75f || i == 0x760)
            continue;
        CHECK(image[i] == original[i]);
    }
    memcpy(snapshot, image, sizeof(image));
    CHECK(pc98_bios_patch_sasi(image, sizeof(image), 1) == PC98_BIOS_PATCH_ALREADY_APPLIED);
    CHECK(!memcmp(image, snapshot, sizeof(image)));

    memcpy(image, original, sizeof(image));
    CHECK(pc98_bios_patch_sasi(image, sizeof(image), 0) == PC98_BIOS_PATCH_APPLIED);
    CHECK(!memcmp(image + 0x75f, original + 0x75f, 2));
    CHECK(!memcmp(image + 0x500, original + 0x500, 0x64));
    CHECK(!memcmp(image + 0x580, snapshot + 0x580, 0x2c));
    check_lanes(image, sizeof(image));
    CHECK(pc98_bios_patch_sasi(image, sizeof(image), 0) == PC98_BIOS_PATCH_ALREADY_APPLIED);
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}

int
main(int argc, char **argv)
{
    uint8_t image[0x8000], snapshot[0x8000];
    memset(image, 0xa5, sizeof(image));
    memcpy(snapshot, image, sizeof(image));
    CHECK(pc98_bios_patch_da_timer(NULL, 0x8000) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(pc98_bios_patch_da_timer(image, 0x7fff) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(pc98_bios_patch_da_timer(image, 0x8001) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(pc98_bios_patch_da_timer(image, sizeof(image)) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(!memcmp(image, snapshot, sizeof(image)));
    CHECK(pc98_bios_patch_sasi(NULL, 0x1000, 1) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(pc98_bios_patch_sasi(image, 0x0fff, 1) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(pc98_bios_patch_sasi(image, 0x1001, 1) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(!memcmp(image, snapshot, sizeof(image)));

    if (argc == 3 && !strcmp(argv[1], "--sasi"))
        return test_sasi_rom(argv[2]);

    /* Synthetic DA ITF. Reject a mismatched patch site without changing any bytes. */
    image[0xd4b] = 0x75;
    image[0xdbd] = image[0xdd1] = image[0xdfd] = 0x74;
    image[0xd4c] = image[0xdbe] = image[0xdd2] = image[0xdfe] = 0x0a;
    image[0x7fec] = image[0x7fed] = 0;
    static const uint8_t original_timeout[] = {
        0xbe, 0x68, 0x1d, 0xbc, 0x2e, 0x0e, 0xe9, 0x8f, 0x10, 0xf4
    };
    memcpy(image + 0xe25, original_timeout, sizeof(original_timeout));
    image[0xdfe] ^= 1;
    memcpy(snapshot, image, sizeof(image));
    CHECK(pc98_bios_patch_da_timer(image, sizeof(image)) == PC98_BIOS_PATCH_UNSUPPORTED);
    CHECK(!memcmp(image, snapshot, sizeof(image)));
    image[0xdfe] ^= 1;
    CHECK(pc98_bios_patch_da_timer(image, sizeof(image)) == PC98_BIOS_PATCH_APPLIED);
    CHECK(image[0xd4b] == 0xeb && image[0xdbd] == 0xeb && image[0xdd1] == 0xeb && image[0xdfd] == 0xeb);
    CHECK(image[0xe25] == 0xb0 && image[0xe29] == 0xeb && image[0xe2f] == 0xa5);
    check_lanes(image, sizeof(image));
    memcpy(snapshot, image, sizeof(image));
    CHECK(pc98_bios_patch_da_timer(image, sizeof(image)) == PC98_BIOS_PATCH_ALREADY_APPLIED);
    CHECK(!memcmp(image, snapshot, sizeof(image)));
    printf("%u synthetic checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
