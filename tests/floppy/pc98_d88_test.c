/* Production D88 loader, motherboard ports, 765 and media decoder. */
#define main pc98_floppy_base_main
#include "pc98_floppy_test.c"
#undef main
#include <86box/fdd_d88.h>

static void
put16(uint8_t *p, unsigned v)
{
    p[0] = v;
    p[1] = v >> 8;
}
static void
put32(uint8_t *p, unsigned v)
{
    for (unsigned i = 0; i < 4; i++)
        p[i] = v >> (8 * i);
}

static void
make_fixture(const char *name)
{
    enum { TRACK_BYTES = 8 * (16 + 1024),
           SIZE        = 0x2b0 + 154 * TRACK_BYTES };
    uint8_t *image = calloc(1, SIZE);
    if (!image)
        fatal("Cannot allocate D88 fixture\n");
    memcpy(image, "READ ID fixture", 15);
    image[0x1b] = 0x20;
    put32(image + 0x1c, SIZE);
    for (unsigned track = 0; track < 154; track++) {
        unsigned pos = 0x2b0 + track * TRACK_BYTES;
        put32(image + 0x20 + track * 4, pos);
        for (unsigned r = 1; r <= 8; r++, pos += 1040) {
            image[pos]     = track / 2;
            image[pos + 1] = track % 2;
            image[pos + 2] = r;
            image[pos + 3] = 3;
            put16(image + pos + 4, 8);
            if (track == 0 || (track == 2 && r == 1))
                image[pos + 8] = 0xa0;
            else if (track == 1 && r == 1)
                image[pos + 8] = 0xb0;
            put16(image + pos + 14, 1024);
            memset(image + pos + 16, r, 1024);
        }
    }
    int   fd   = open(name, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0600);
    FILE *file = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!file)
        fatal("Cannot create D88 fixture\n");
    CHECK(fwrite(image, 1, SIZE, file) == SIZE);
    CHECK(fclose(file) == 0);
    free(image);
}

static void
read_id(pc98_mb_t *b, unsigned c, unsigned h, int first_valid_sector)
{
    const uint8_t seek[] = { 0x0f, 0, (uint8_t) c };
    const uint8_t sis[]  = { 0x08 };
    uint8_t       res[7] = { 0 };
    command(b, 1, seek, sizeof(seek));
    command(b, 1, sis, sizeof(sis));
    CHECK(result(b, 1, res) == 2);
    const uint8_t id[] = { 0x4a, (uint8_t) (h << 2) };
    command(b, 1, id, sizeof(id));
    for (unsigned i = 0; i < 2000000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    CHECK(result(b, 1, res) == 7);
    if (first_valid_sector > 0) {
        CHECK(!(res[0] & 0xc0) && !res[1] && !res[2]);
        CHECK(res[3] == c && res[4] == h);
        CHECK(res[5] >= first_valid_sector && res[5] <= 8 && res[6] == 3);
    } else if (first_valid_sector < 0) {
        CHECK((res[0] & 0xc0) == 0x40 && res[1] == 0x24 && res[2] == 0);
    } else {
        CHECK((res[0] & 0xc0) == 0x40 && (res[1] & 1));
    }
    printf("turbo%d READ ID C%u H%u: %02x %02x %02x %u/%u/%u/%u\n",
           fdd_get_turbo(&drives[0]), c, h, res[0], res[1], res[2],
           res[3], res[4], res[5], res[6]);
}

static void
read_crc_sector(pc98_mb_t *board, unsigned head, uint8_t expected_st2, unsigned expected_bytes)
{
    const uint8_t read[] = { 0x46, (uint8_t) (head << 2), 0, (uint8_t) head, 1, 3, 1, 0x1b, 0xff };
    uint8_t       res[7] = { 0 };
    dma_target          = 2;
    dma_length          = 1024;
    dma_count           = 0;
    command(board, 1, read, sizeof(read));
    for (unsigned i = 0; i < 200000 && (fdc_in(0x90, board->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(board))
            break;
    CHECK(result(board, 1, res) == 7);
    CHECK((res[0] & 0xc0) == 0x40 && res[1] == 0x20 && res[2] == expected_st2);
    CHECK(dma_count == expected_bytes);
    printf("turbo%d READ DATA C0 H%u R1: %02x %02x %02x, %u bytes\n",
           fdd_get_turbo(&drives[0]), head, res[0], res[1], res[2], (unsigned) dma_count);
}

static void
exercise(const char *filename, int turbo, unsigned last, int generated)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    drives[0].read_only = 1; /* Never modify the supplied image. */
    fdd_set_turbo(&drives[0], turbo);
    d86f_setup(&drives[0]);
    d88_load(&drives[0], (char *) filename);
    CHECK(drives[0].local != NULL && drives[0].writeprot);
    drives[0].empty = 0;
    select_bank(&b, 1);
    fdc_out(0x94, 0, b.fdc);
    for (unsigned i = 0; i < 1000000 && !fdd_is_ready(&drives[0]); i++)
        if (!tick(&b))
            break;
    CHECK(fdd_is_ready(&drives[0]));
    const uint8_t specify[] = { 0x03, 0xef, 0x02 };
    command(&b, 1, specify, sizeof(specify));
    read_id(&b, 0, 1, 1); /* No sector read has initialized the saved ID. */
    read_id(&b, 0, 0, generated ? -1 : 1);
    if (generated) {
        read_crc_sector(&b, 0, 0x00, 0);
        read_crc_sector(&b, 1, 0x20, 1024);
        read_id(&b, 1, 0, 2);
    }
    read_id(&b, last, 0, 1);
    /* Read R5 on side1, then READ ID on the other side. */
    const uint8_t read[] = { 0x46, 4, (uint8_t) last, 1, 5, 3, 5, 0x1b, 0xff };
    dma_target           = 2;
    dma_length           = 1024;
    dma_count            = 0;
    command(&b, 1, read, sizeof(read));
    for (unsigned i = 0; i < 200000 && (fdc_in(0x90, b.fdc) & 0xf0) != 0xd0; i++)
        if (!tick(&b))
            break;
    uint8_t res[7];
    CHECK(result(&b, 1, res) == 7 && !res[1] && !res[2]);
    CHECK(dma_count == 1024);
    read_id(&b, last, 0, 1);
    read_id(&b, 0, 1, 1);
    if (generated)
        read_id(&b, last + 1, 0, 0);
    fdd_set_motor_enable(&drives[0], 0);
    d88_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
}

/* An unflagged 2HD image (media 20h, rpm byte 0) of the given geometry, as
   written by tools without NP2's 1.44 MB extension. */
static void
make_unflagged_2hd(const char *name, unsigned spt, unsigned n)
{
    const unsigned bytes       = 128u << n;
    const unsigned track_bytes = spt * (16 + bytes);
    const unsigned size        = 0x2b0 + 160 * track_bytes;
    uint8_t       *image       = calloc(1, size);
    if (!image)
        fatal("Cannot allocate D88 fixture\n");
    memcpy(image, "unflagged 2HD", 13);
    image[0x1b] = 0x20;
    put32(image + 0x1c, size);
    for (unsigned track = 0; track < 160; track++) {
        unsigned pos = 0x2b0 + track * track_bytes;
        put32(image + 0x20 + track * 4, pos);
        for (unsigned r = 1; r <= spt; r++, pos += 16 + bytes) {
            image[pos]     = track / 2;
            image[pos + 1] = track % 2;
            image[pos + 2] = r;
            image[pos + 3] = n;
            put16(image + pos + 4, spt);
            put16(image + pos + 14, bytes);
        }
    }
    int   fd   = open(name, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0600);
    FILE *file = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!file)
        fatal("Cannot create D88 fixture\n");
    CHECK(fwrite(image, 1, size, file) == size);
    CHECK(fclose(file) == 0);
    free(image);
}

/* Track 0's speed as the loader reports it: side flag 20h set means 360 rpm. */
static void
check_unflagged_rpm(unsigned spt, unsigned n, int expect_rpm)
{
    const char name[] = "pc98-d88-unflagged.d88";
    pc98_mb_t  b;
    fdc_t      f;
    make_unflagged_2hd(name, spt, n);
    setup(&b, &f);
    drives[0].read_only = 1;
    d86f_setup(&drives[0]);
    d88_load(&drives[0], (char *) name);
    CHECK(drives[0].local != NULL);
    const int rpm = (drives[0].d86f_handler.side_flags(&drives[0]) & 0x20) ? 360 : 300;
    CHECK(rpm == expect_rpm);
    printf("unflagged 2HD %ux%u: %d rpm (expected %d)\n", spt, 128u << n, rpm, expect_rpm);
    d88_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    CHECK(remove(name) == 0);
}

enum {
    FORMAT_SPT = 8,
    FORMAT_SIZE = 1024,
    FORMAT_TRACK_BYTES = FORMAT_SPT * (16 + FORMAT_SIZE),
    FORMAT_IMAGE_BYTES = 0x2b0 + 160 * FORMAT_TRACK_BYTES
};

enum format_case {
    FORMAT_SAME,
    FORMAT_BAD_LAST_ID,
    FORMAT_REORDERED,
    FORMAT_BAD_N,
    FORMAT_BAD_COUNT,
    FORMAT_SHORT_DATA,
    FORMAT_MIXED_DENSITY,
    FORMAT_ABSENT,
    FORMAT_HEADER_WP,
    FORMAT_HOST_WP,
    FORMAT_SOFTWARE_WP,
    FORMAT_DISABLE_WRITE,
    FORMAT_INTERLEAVED,
    FORMAT_ZERO_FILL
};

static int
format_succeeds(enum format_case which)
{
    return (which == FORMAT_SAME) || (which == FORMAT_INTERLEAVED) || (which == FORMAT_ZERO_FILL);
}

static uint8_t *
snapshot(const char *name)
{
    uint8_t *bytes = malloc(FORMAT_IMAGE_BYTES);
    FILE    *file = fopen(name, "rb");
    if (!bytes || !file)
        fatal("Cannot read D88 format fixture\n");
    CHECK(fread(bytes, 1, FORMAT_IMAGE_BYTES, file) == FORMAT_IMAGE_BYTES);
    CHECK(fgetc(file) == EOF); /* The container must never grow. */
    CHECK(fclose(file) == 0);
    return bytes;
}

static uint8_t *
make_format_fixture(const char *name, unsigned logical, enum format_case which)
{
    make_unflagged_2hd(name, FORMAT_SPT, 3);
    uint8_t *bytes = snapshot(name);
    for (unsigned track = 0; track < 160; track++) {
        for (unsigned sector = 0; sector < FORMAT_SPT; sector++) {
            unsigned pos = 0x2b0 + track * FORMAT_TRACK_BYTES + sector * (16 + FORMAT_SIZE);
            memset(bytes + pos + 16, (uint8_t) (track ^ (sector + 1)), FORMAT_SIZE);
            /* Reserved bytes are sentinels, not part of a normal format. */
            bytes[pos + 9] = 0x91;
            bytes[pos + 12] = 0xc7;
        }
    }
    unsigned start = 0x2b0 + logical * FORMAT_TRACK_BYTES;
    bytes[start + 7] = 0x10; /* Deleted DAM and bad CRCs must be repaired. */
    bytes[start + 8] = 0xb0;
    bytes[start + 16 + FORMAT_SIZE + 8] = 0xa0;
    if (which == FORMAT_SHORT_DATA)
        put16(bytes + start + 7 * (16 + FORMAT_SIZE) + 14, FORMAT_SIZE / 2);
    if (which == FORMAT_MIXED_DENSITY)
        bytes[start + 7 * (16 + FORMAT_SIZE) + 6] = 0x40;
    if (which == FORMAT_ABSENT)
        put32(bytes + 0x20 + logical * 4, 0);
    if (which == FORMAT_HEADER_WP)
        bytes[0x1a] = 0x10;
    if (which == FORMAT_INTERLEAVED) {
        bytes[start + 2] = 2;
        bytes[start + 16 + FORMAT_SIZE + 2] = 1;
    }
    FILE *file = fopen(name, "rb+");
    if (!file)
        fatal("Cannot initialize D88 format fixture\n");
    CHECK(fwrite(bytes, 1, FORMAT_IMAGE_BYTES, file) == FORMAT_IMAGE_BYTES);
    CHECK(fclose(file) == 0);
    return bytes;
}

static void
mount_format_fixture(pc98_mb_t *b, fdc_t *f, const char *name, int turbo, int read_only)
{
    setup(b, f);
    drives[0].read_only = read_only;
    fdd_set_turbo(&drives[0], turbo);
    d86f_setup(&drives[0]);
    d88_load(&drives[0], (char *) name);
    CHECK(drives[0].local != NULL);
    drives[0].empty = 0;
    select_bank(b, 1);
    fdc_out(0x94, 0, b->fdc);
    for (unsigned i = 0; i < 1000000 && !fdd_is_ready(&drives[0]); i++)
        if (!tick(b))
            break;
    CHECK(fdd_is_ready(&drives[0]));
    const uint8_t seek[] = { 0x0f, 0, 3 };
    const uint8_t sis[] = { 0x08 };
    uint8_t res[7];
    command(b, 1, seek, sizeof(seek));
    for (unsigned i = 0; i < 100000 && b->fdc->sis_q_n[1] == 0; i++)
        if (!tick(b))
            break;
    command(b, 1, sis, sizeof(sis));
    CHECK(result(b, 1, res) == 2 && res[1] == 3);
}

static void
unmount_format_fixture(fdc_t *f)
{
    fdd_set_motor_enable(&drives[0], 0);
    d88_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f->fifo_p);
}

/* Read without seeking: this also checks the cached bitstream/sector list. */
static void
check_format_sector(pc98_mb_t *b, unsigned head, unsigned r, uint8_t value)
{
    const uint8_t specify[] = { 0x03, 0xef, 0x02 };
    const uint8_t read[] = { 0x46, (uint8_t) (head << 2), 3, (uint8_t) head,
                            (uint8_t) r, 3, (uint8_t) r, 0x1b, 0xff };
    uint8_t res[7] = { 0 };
    command(b, 1, specify, sizeof(specify));
    dma_target = 2;
    dma_length = FORMAT_SIZE;
    dma_count = 0;
    memset(dma_bytes, value ^ 0xff, FORMAT_SIZE);
    command(b, 1, read, sizeof(read));
    for (unsigned i = 0; i < 400000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    CHECK(result(b, 1, res) == 7);
    CHECK(!(res[0] & 0xc0) && !res[1] && !res[2]);
    CHECK(dma_count == FORMAT_SIZE);
    int matches = 1;
    for (unsigned i = 0; i < FORMAT_SIZE; i++)
        if (dma_bytes[i] != value)
            matches = 0;
    CHECK(matches);
}

static void
format_existing_track(pc98_mb_t *b, unsigned head, enum format_case which)
{
    uint8_t ids[FORMAT_SPT * 4];
    for (unsigned i = 0; i < FORMAT_SPT; i++) {
        ids[i * 4] = 3;
        ids[i * 4 + 1] = head;
        ids[i * 4 + 2] = i + 1;
        ids[i * 4 + 3] = 3;
    }
    if (which == FORMAT_BAD_LAST_ID)
        ids[7 * 4 + 2] = 9; /* First seven IDs match: no partial commit. */
    if (which == FORMAT_REORDERED) {
        ids[2] = 2;
        ids[6] = 1;
    }
    if (which == FORMAT_INTERLEAVED) {
        ids[2] = 2;
        ids[6] = 1;
    }
    const uint8_t specify[] = { 0x03, 0xef, 0x03 }; /* PIO: feed actual ID requests. */
    const uint8_t format[] = { 0x4d, (uint8_t) (head << 2),
                              which == FORMAT_BAD_N ? 2 : 3,
                              which == FORMAT_BAD_COUNT ? 7 : FORMAT_SPT, 0x54,
                              which == FORMAT_ZERO_FILL ? 0 : 0xe5 };
    uint8_t res[7] = { 0 };
    unsigned sent = 0;
    command(b, 1, specify, sizeof(specify));
    command(b, 1, format, sizeof(format));
    for (unsigned i = 0; i < 1000000; i++) {
        uint8_t msr = fdc_in(0x90, b->fdc) & 0xf0;
        if (msr == 0xd0)
            break;
        if (msr == 0xb0 && sent < sizeof(ids))
            fdc_out(0x92, ids[sent++], b->fdc);
        if (!tick(b))
            break;
    }
    CHECK(result(b, 1, res) == 7);
    if (format_succeeds(which)) {
        CHECK(sent == sizeof(ids));
        CHECK(!(res[0] & 0xc0) && !res[1] && !res[2]);
    } else {
        CHECK((res[0] & 0xc0) == 0x40);
    }
}

static void
write_after_format(pc98_mb_t *b, unsigned head)
{
    const uint8_t specify[] = { 0x03, 0xef, 0x03 };
    const uint8_t write[] = { 0x45, (uint8_t) (head << 2), 3, (uint8_t) head,
                             4, 3, 4, 0x1b, 0xff };
    uint8_t res[7] = { 0 };
    unsigned sent = 0;
    command(b, 1, specify, sizeof(specify));
    command(b, 1, write, sizeof(write));
    for (unsigned i = 0; i < 400000; i++) {
        uint8_t msr = fdc_in(0x90, b->fdc) & 0xf0;
        if (msr == 0xd0)
            break;
        if (msr == 0xb0 && sent < FORMAT_SIZE) {
            fdc_out(0x92, 0x5a, b->fdc);
            sent++;
        }
        if (!tick(b))
            break;
    }
    CHECK(sent == FORMAT_SIZE);
    CHECK(result(b, 1, res) == 7);
    /* PIO reaches EOT without a DMA terminal count, as in the IMG tests. */
    CHECK((res[0] & 0xc0) == 0x40 && res[1] == 0x80 && !res[2]);
    check_format_sector(b, head, 4, 0x5a);
}

static void
test_existing_track_format(int turbo, unsigned head, enum format_case which)
{
    const char name[] = "pc98-d88-format-generated.d88";
    const unsigned logical = 6 + head;
    const unsigned start = 0x2b0 + logical * FORMAT_TRACK_BYTES;
    const uint8_t fill = which == FORMAT_ZERO_FILL ? 0 : 0xe5;
    uint8_t *before = make_format_fixture(name, logical, which);
    uint8_t *expected = malloc(FORMAT_IMAGE_BYTES);
    if (!expected)
        fatal("Cannot allocate D88 expected image\n");
    memcpy(expected, before, FORMAT_IMAGE_BYTES);
    if (format_succeeds(which)) {
        for (unsigned i = 0; i < FORMAT_SPT; i++) {
            unsigned pos = start + i * (16 + FORMAT_SIZE);
            expected[pos + 7] = expected[pos + 8] = 0;
            memset(expected + pos + 16, fill, FORMAT_SIZE);
        }
    }
    pc98_mb_t b;
    fdc_t f;
    mount_format_fixture(&b, &f, name, turbo, which == FORMAT_HOST_WP);
    f.swwp = which == FORMAT_SOFTWARE_WP;
    f.disable_write = which == FORMAT_DISABLE_WRITE;
    if (which != FORMAT_ABSENT && which != FORMAT_SHORT_DATA)
        check_format_sector(&b, head, 8, (uint8_t) (logical ^ 8)); /* Prime write_data's pointer. */
    format_existing_track(&b, head, which);
    if (format_succeeds(which)) {
        for (unsigned r = 1; r <= FORMAT_SPT; r++)
            check_format_sector(&b, head, r, fill);
        read_id(&b, 3, head, 1); /* Former ID CRC flag is gone. */
    } else if (which != FORMAT_ABSENT && which != FORMAT_SHORT_DATA) {
        check_format_sector(&b, head, 8, (uint8_t) (logical ^ 8));
    }
    check_format_sector(&b, head ^ 1, 8, (uint8_t) ((logical ^ 1) ^ 8));
    unmount_format_fixture(&f);
    uint8_t *after = snapshot(name);
    CHECK(!memcmp(before, after, start));
    CHECK(!memcmp(before + start + FORMAT_TRACK_BYTES, after + start + FORMAT_TRACK_BYTES,
                  FORMAT_IMAGE_BYTES - start - FORMAT_TRACK_BYTES));
    CHECK(!memcmp(expected, after, FORMAT_IMAGE_BYTES));
    free(after);
    if (format_succeeds(which)) {
        mount_format_fixture(&b, &f, name, turbo ^ 1, 0);
        for (unsigned r = 1; r <= FORMAT_SPT; r++)
            check_format_sector(&b, head, r, fill);
        check_format_sector(&b, head ^ 1, 8, (uint8_t) ((logical ^ 1) ^ 8));
        if (which == FORMAT_SAME) {
            write_after_format(&b, head);
            memset(expected + start + 3 * (16 + FORMAT_SIZE) + 16, 0x5a, FORMAT_SIZE);
        }
        unmount_format_fixture(&f);
        after = snapshot(name);
        CHECK(!memcmp(expected, after, FORMAT_IMAGE_BYTES));
        free(after);
    }
    free(expected);
    free(before);
    CHECK(remove(name) == 0);
    printf("D88 FORMAT turbo%d head%u case%u: full-container comparison\n", turbo, head, which);
}

int
main(int argc, char **argv)
{
    const char fixture[] = "pc98-d88-readid-generated.d88";
    make_fixture(fixture);
    for (unsigned turbo = 0; turbo < 2; turbo++)
        exercise(fixture, turbo, 76, 1);
    CHECK(remove(fixture) == 0);
    check_unflagged_rpm(8, 3, 360);  /* PC-98 1.23 MB */
    check_unflagged_rpm(15, 2, 360); /* PC/AT 1.2 MB */
    check_unflagged_rpm(18, 2, 300); /* 1.44 MB */
    check_unflagged_rpm(21, 2, 300); /* DMF */
    for (int turbo = 0; turbo < 2; turbo++)
        for (unsigned head = 0; head < 2; head++)
            for (enum format_case which = FORMAT_SAME; which <= FORMAT_ZERO_FILL; which++)
                test_existing_track_format(turbo, head, which);
    if (argc > 1)
        for (unsigned turbo = 0; turbo < 2; turbo++)
            exercise(argv[1], turbo, 76, 0);
    printf("PC-98 D88: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
