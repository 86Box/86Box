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
    if (argc > 1)
        for (unsigned turbo = 0; turbo < 2; turbo++)
            exercise(argv[1], turbo, 76, 0);
    printf("PC-98 D88: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
