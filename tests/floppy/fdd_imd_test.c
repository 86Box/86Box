/* Write to IMD images through the production 765, media decoder and IMD
 * loader, and compare the whole file with what it should hold. */
#define main pc98_floppy_base_main
#include "pc98_floppy_test.c"
#undef main
#include <86box/fdd_imd.h>

#define IMAGE_NAME "fdd-imd-generated.imd"
#define TRACKS     80

/* The first tracks differ in their maps, sizes and data types, all others are
 * plain 1.44 MB ones. Normal data has type 1 and deleted data type 3, a CRC
 * error adds 4. */
static const struct {
    uint8_t head; /* with the flags for the cylinder and head maps */
    uint8_t c, h; /* what the sector IDs hold */
    uint8_t spt, n;
    uint8_t r3_type, last_type;
} layouts[] = {
    { 0x00, 0, 0, 18, 2,    3, 5 },
    { 0xc1, 9, 6, 18, 2,    1, 7 },
    { 0x00, 1, 0, 4,  0xff, 3, 1 },
    { 0x01, 1, 1, 18, 2,    3, 5 }
};
static const uint8_t mixed_n[] = { 3, 0, 2, 1 };

static uint8_t  image[2 * TRACKS * (5 + 3 * 18 + 18 * 513) + 64];
static uint32_t image_size;
static uint32_t records[2][2][19]; /* offsets of the type bytes, by sector ID */

static void
make_image(int compressed)
{
    uint8_t *p = image + sprintf((char *) image, "IMD 1.18: 01/01/2026 00:00:00\r\ntest\x1a");

    for (unsigned track = 0; track < 2 * TRACKS; track++) {
        const unsigned special = track < 4;
        const unsigned spt     = special ? layouts[track].spt : 18;
        const unsigned head    = special ? layouts[track].head : (track & 1);
        const unsigned n       = special ? layouts[track].n : 2;

        *p++ = 3; /* 500 kbps MFM */
        *p++ = track / 2;
        *p++ = head;
        *p++ = spt;
        *p++ = n;
        for (unsigned i = 0; i < spt; i++)
            *p++ = i + 1;
        for (unsigned i = 0; (head & 0x80) && (i < spt); i++)
            *p++ = layouts[track].c;
        for (unsigned i = 0; (head & 0x40) && (i < spt); i++)
            *p++ = layouts[track].h;
        for (unsigned i = 0; (n == 0xff) && (i < spt); i++)
            *p++ = mixed_n[i];
        for (unsigned i = 0; i < spt; i++) {
            const unsigned size = 128u << ((n == 0xff) ? mixed_n[i] : n);

            if (special)
                records[track / 2][track & 1][i + 1] = p - image;
            if (compressed && (track == 0) && (i == 3)) {
                *p++ = 2;
                *p++ = 0xe5;
                continue;
            }
            *p = 1;
            if (special && (i == 2))
                *p = layouts[track].r3_type;
            if (special && (i == spt - 1))
                *p = layouts[track].last_type;
            p++;
            for (unsigned j = 0; j < size; j++)
                *p++ = track * 16 + i + j;
        }
    }
    image_size = p - image;
}

static void
save_image(void)
{
    FILE *file = fopen(IMAGE_NAME, "wb");
    if (!file)
        fatal("Cannot create IMD fixture\n");
    CHECK(fwrite(image, 1, image_size, file) == image_size);
    CHECK(fclose(file) == 0);
}

static int
file_matches(void)
{
    static uint8_t data[sizeof(image) + 1];
    FILE          *file = fopen(IMAGE_NAME, "rb");
    const size_t   size = file ? fread(data, 1, sizeof(data), file) : 0;
    if (file)
        fclose(file);
    return (size == image_size) && !memcmp(data, image, size);
}

static void
mount(pc98_mb_t *b, fdc_t *f, int turbo, int read_only)
{
    setup(b, f);
    drives[0].read_only = read_only;
    fdd_set_turbo(&drives[0], turbo);
    d86f_setup(&drives[0]);
    imd_load(&drives[0], (char *) IMAGE_NAME);
    CHECK(drives[0].local != NULL);
    drives[0].empty = 0;
    select_bank(b, 1);
    fdc_out(0x04be, 0x11, b->fdc); /* 1.44 MB mode */
    fdc_out(0x94, 0, b->fdc);
    for (unsigned i = 0; i < 1000000 && !fdd_is_ready(&drives[0]); i++)
        if (!tick(b))
            break;
    const uint8_t specify[] = { 0x03, 0xef, 0x02 };
    command(b, 1, specify, sizeof(specify));
}

static void
unmount(fdc_t *f)
{
    fdd_set_motor_enable(&drives[0], 0);
    imd_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f->fifo_p);
}

static void
seek(pc98_mb_t *b, unsigned track)
{
    const uint8_t cmd[]  = { 0x0f, 0, (uint8_t) track };
    const uint8_t sis[]  = { 0x08 };
    uint8_t       res[7] = { 0 };
    command(b, 1, cmd, sizeof(cmd));
    command(b, 1, sis, sizeof(sis));
    CHECK(result(b, 1, res) == 2);
}

/* Transfer a sector of one of the first tracks, return ST0 (high bits), ST1 and ST2. */
static unsigned
transfer(pc98_mb_t *b, uint8_t cmd, unsigned track, unsigned head, unsigned r)
{
    const unsigned kind   = track * 2 + head;
    const uint8_t  n      = (layouts[kind].n == 0xff) ? mixed_n[r - 1] : layouts[kind].n;
    const uint8_t  arg[]  = { cmd, (uint8_t) (head << 2), layouts[kind].c, layouts[kind].h,
                              (uint8_t) r, n, (uint8_t) r, 0x1b, 0xff };
    uint8_t        res[7] = { 0 };
    run_media_command(b, arg, 128u << n, res);
    return ((res[0] & 0xc0) << 16) | (res[1] << 8) | res[2];
}

static void
write_sector(pc98_mb_t *b, unsigned track, unsigned head, unsigned r, int deleted)
{
    const unsigned kind   = track * 2 + head;
    const unsigned size   = 128u << ((layouts[kind].n == 0xff) ? mixed_n[r - 1] : layouts[kind].n);
    uint8_t       *record = image + records[track][head][r];

    for (unsigned i = 0; i < size; i++)
        dma_bytes[i] = (i * 7) ^ (r * 31) ^ (kind + 0x80);
    record[0] = deleted ? 3 : 1;
    memcpy(record + 1, dma_bytes, size);
    CHECK(transfer(b, deleted ? 0x49 : 0x45, track, head, r) == 0);
    CHECK(file_matches());
}

static void
check_sectors(pc98_mb_t *b)
{
    for (unsigned track = 0; track < 2; track++) {
        seek(b, track);
        for (unsigned head = 0; head < 2; head++) {
            const unsigned kind = track * 2 + head;
            for (unsigned r = 1; r <= layouts[kind].spt; r++) {
                const uint8_t *record = image + records[track][head][r];
                const unsigned size   = 128u << ((layouts[kind].n == 0xff) ? mixed_n[r - 1] : layouts[kind].n);
                const unsigned status = transfer(b, ((record[0] == 3) || (record[0] == 7)) ? 0x4c : 0x46,
                                                 track, head, r);
                CHECK(status == ((record[0] >= 5) ? 0x402020u : 0u));
                /* Turbo mode reports a bad sector without its data. */
                if (record[0] < 5)
                    CHECK((dma_count == size) && !memcmp(dma_bytes, record + 1, size));
            }
        }
    }
}

static unsigned
format(pc98_mb_t *b, unsigned track, unsigned head, unsigned first_r)
{
    const unsigned kind   = track * 2 + head;
    const unsigned spt    = layouts[kind].spt;
    const uint8_t  n      = layouts[kind].n;
    const uint8_t  cmd[]  = { 0x4d, (uint8_t) (head << 2), n, (uint8_t) spt, 0x6c, 0xf6 };
    uint8_t        res[7] = { 0 };

    seek(b, track);
    for (unsigned i = 0; i < spt; i++) {
        dma_bytes[i * 4]     = track;
        dma_bytes[i * 4 + 1] = head;
        dma_bytes[i * 4 + 2] = first_r + i;
        dma_bytes[i * 4 + 3] = (n == 0xff) ? mixed_n[i] : n;
    }
    dma_target = 2;
    dma_length = spt * 4;
    dma_count  = 0;
    command(b, 1, cmd, sizeof(cmd));
    for (unsigned i = 0; i < 1000000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    CHECK(result(b, 1, res) == 7);
    return res[0] & 0xc0;
}

static void
test_write(int turbo)
{
    pc98_mb_t b;
    fdc_t     f;

    make_image(0);
    save_image();
    mount(&b, &f, turbo, 0);
    CHECK(!drives[0].writeprot);
    check_sectors(&b);
    CHECK(file_matches()); /* Reading changes nothing. */

    seek(&b, 0);
    write_sector(&b, 0, 0, 2, 0);
    write_sector(&b, 0, 0, 2, 0);
    write_sector(&b, 0, 0, 3, 0); /* a deleted sector becomes a normal one */
    write_sector(&b, 0, 0, 4, 1); /* and the other way around */
    write_sector(&b, 0, 1, 1, 0);
    write_sector(&b, 0, 0, 18, 0); /* the CRC is good now */
    write_sector(&b, 0, 1, 18, 1);
    seek(&b, 1);
    for (unsigned r = 1; r <= 4; r++)
        write_sector(&b, 1, 0, r, r == 2);
    write_sector(&b, 1, 1, 3, 0);
    seek(&b, 2);
    check_sectors(&b);
    unmount(&f);
    CHECK(file_matches());

    mount(&b, &f, turbo, 0);
    CHECK(!drives[0].writeprot);
    check_sectors(&b);
    unmount(&f);
}

static void
test_format(int turbo)
{
    pc98_mb_t b;
    fdc_t     f;

    make_image(0);
    save_image();
    mount(&b, &f, turbo, 0);

    /* Sector IDs that the track does not have can not be stored. */
    CHECK(format(&b, 1, 1, 0x41) == 0x40);
    CHECK(file_matches());

    /* Neither can a track with mixed sector sizes be formatted. */
    CHECK(format(&b, 1, 0, 1) == 0x40);
    CHECK(file_matches());

    /* No sector of this track has been accessed yet. */
    CHECK(format(&b, 1, 1, 1) == 0);
    for (unsigned r = 1; r <= 18; r++) {
        uint8_t *record = image + records[1][1][r];
        record[0]       = 1;
        memset(record + 1, 0xf6, 512);
    }
    CHECK(file_matches());
    /* These held deleted data and a CRC error, and there was no seek since. */
    CHECK(transfer(&b, 0x46, 1, 1, 3) == 0);
    CHECK(transfer(&b, 0x46, 1, 1, 18) == 0);
    check_sectors(&b);
    unmount(&f);
}

static void
test_write_protect(int turbo, int compressed)
{
    pc98_mb_t b;
    fdc_t     f;

    make_image(compressed);
    save_image();
    mount(&b, &f, turbo, !compressed);
    CHECK(drives[0].writeprot);
    seek(&b, 0);
    CHECK(transfer(&b, 0x45, 0, 0, 2) == 0x400200);
    CHECK(transfer(&b, 0x45, 0, 0, 4) == 0x400200);
    CHECK(format(&b, 1, 1, 1) == 0x40);
    unmount(&f);
    CHECK(file_matches());
}

/* A 40-track disk imaged in an 80-track drive has every other track empty. */
static void
test_empty_tracks(int turbo)
{
    pc98_mb_t b;
    fdc_t     f;
    uint8_t  *p = image + sprintf((char *) image, "IMD 1.18: 01/01/2026 00:00:00\r\ntest\x1a");

    for (unsigned track = 0; track < 2 * TRACKS; track++) {
        const unsigned spt = (track & 2) ? 0 : 18;

        *p++ = 3; /* 500 kbps MFM */
        *p++ = track / 2;
        *p++ = track & 1;
        *p++ = spt;
        *p++ = 2;
        for (unsigned i = 0; i < spt; i++)
            *p++ = i + 1;
        for (unsigned i = 0; i < spt; i++) {
            *p++ = 1;
            memset(p, track + i, 512);
            p += 512;
        }
    }
    image_size = p - image;
    save_image();
    mount(&b, &f, turbo, 0);
    CHECK(!drives[0].writeprot);

    /* The drive steps twice per track. Nothing is there past the last one. */
    for (unsigned track = TRACKS; track < TRACKS + 8; track++) {
        const uint8_t arg[]  = { 0x45, 0, (uint8_t) track, 0, 1, 2, 1, 0x1b, 0xff };
        uint8_t       res[7] = { 0 };

        drives[0].fmt.seek(&drives[0], track);
        run_media_command(&b, arg, 512, res);
        CHECK((res[0] & 0xc0) == 0x40);
    }
    unmount(&f);
    CHECK(file_matches());
}

int
main(void)
{
    for (int turbo = 0; turbo < 2; turbo++) {
        test_write(turbo);
        test_format(turbo);
        test_empty_tracks(turbo);
        test_write_protect(turbo, 0);
        test_write_protect(turbo, 1);
    }
    CHECK(remove(IMAGE_NAME) == 0);
    printf("IMD: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
