/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests writing to a SCSI tape whose image is a file, and one
 *          that is a block device. A file stands in for the block device,
 *          with an fstat() and an ftruncate() that answer like one.
 *
 * Authors: lotar
 *
 *          Copyright 2026 lotar.
 */
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

static int is_block_device;

static int
test_fstat(int fd, struct stat *st)
{
    const int ret = fstat(fd, st);

    if (is_block_device)
        st->st_mode = (st->st_mode & ~S_IFMT) | S_IFBLK;
    return ret;
}

static int
test_ftruncate(int fd, off_t length)
{
    if (is_block_device) {
        errno = EINVAL;
        return -1;
    }
    return ftruncate(fd, length);
}

#define fstat     test_fstat
#define ftruncate test_ftruncate
#include "../../src/scsi/scsi_tape.c"
#undef fstat
#undef ftruncate

#define IMAGE_SIZE 65536

static unsigned checks, failures;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

static long
image_size(FILE *fp)
{
    fseek(fp, 0, SEEK_END);
    return ftell(fp);
}

/* Two blocks, the second one of an odd length, and a filemark, over a tape
   that is full of old data. Then all of it is read back. */
static void
write_and_read(int block_device)
{
    static uint8_t old[IMAGE_SIZE];
    uint8_t        out[512];
    uint8_t        in[512];
    tape_drive_t   drv  = { 0 };
    tape_t         tape = { 0 };

    is_block_device = block_device;
    memset(old, 0x55, sizeof(old));
    for (size_t i = 0; i < sizeof(out); i++)
        out[i] = (uint8_t) (i * 7);

    drv.fp = tmpfile();
    CHECK(drv.fp != NULL);
    if (drv.fp == NULL)
        return;
    CHECK(fwrite(old, 1, sizeof(old), drv.fp) == sizeof(old));
    rewind(drv.fp);
    tape.drv = &drv;

    CHECK(tape_simh_write_record(&tape, out, 512) == 0);
    CHECK(tape_simh_write_record(&tape, out, 511) == 0);
    CHECK(tape_simh_write_filemark(&tape) == 0);

    /* Only a file ends after the data. */
    const long end = (4 + 512 + 4) + (4 + 512 + 4) + 4 + 4;
    CHECK(image_size(drv.fp) == (block_device ? IMAGE_SIZE : end));

    rewind(drv.fp);
    tape.tape_pos = 0;
    tape.data_pos = 0;
    CHECK(tape_simh_read_record(&tape, in, sizeof(in)) == 512);
    CHECK(memcmp(in, out, 512) == 0);
    CHECK(tape_simh_read_record(&tape, in, sizeof(in)) == 511);
    CHECK(memcmp(in, out, 511) == 0);
    CHECK(tape_simh_read_record(&tape, in, sizeof(in)) == 0);  /* the filemark */
    CHECK(tape_simh_read_record(&tape, in, sizeof(in)) == -1); /* the end of data */

    fclose(drv.fp);
}

int
main(void)
{
    write_and_read(0);
    write_and_read(1);

    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
