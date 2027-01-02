/* Tests for the NAND flash emulation. The driver, the timers and the file access
 * are included directly, and the file is a real one in the current directory. */
#ifdef _WIN32
#    include <fcntl.h>
#    include <io.h>
#    include <sys/stat.h>
#else
#    include <signal.h>
#    include <sys/resource.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif
#include <errno.h>
#include <stdio.h>

static int close_error;

/* A network drive can fail only when a file is closed. */
static int
test_fclose(FILE *fp)
{
    int result = fclose(fp);

    if (close_error == 0)
        return result;
    errno = close_error;
    return EOF;
}

#define fclose test_fclose
#include "../../src/device/flash_nand.c"
#undef fclose
#include "../../src/disk/hdd_file_io.c"
#include "../../src/timer.c"

#define IMAGE     "nand_test.img"
#define MHZ       25
#define DATA      512 /* Of the usual parts. */
#define OOB       16
#define FULL_PAGE (DATA + OOB)

cpu_state_t cpu_state;
uint64_t    tsc;
int         cpu_use_dynarec;
vga_window_t vga_window;

static int        failures;
static int        logged;
static pc_timer_t idle; /* The emulator always has a timer running. */
static nand_t    *nand;

#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                  \
        }                                                                \
    } while (0)

static int
exists(const char *path)
{
    FILE *fp = fopen(path, "rb");

    if (fp != NULL)
        fclose(fp);

    return fp != NULL;
}

/* clang-format off */
void video_record_tsc_changed(UNUSED(uint64_t new_tsc)) { }
void fatal(const char *fmt, ...) { puts(fmt); abort(); }
void pclog(UNUSED(const char *fmt), ...) { logged++; }
void rivatimer_init(void) { }
void update_tsc(void) { }
void update_tsc_write(UNUSED(uint64_t new_tsc)) { }
void plat_remove(char *path) { remove(path); }
/* clang-format on */

FILE *
plat_fopen(const char *path, const char *mode)
{
#ifdef _WIN32
    /* As in qt_platform.cpp: not all C libraries there have the x. */
    if (strchr(mode, 'x') != NULL) {
        int fd = _open(path, _O_CREAT | _O_EXCL | _O_BINARY | _O_RDWR, _S_IREAD | _S_IWRITE);

        return (fd < 0) ? NULL : _fdopen(fd, "w+b");
    }
#endif
    return fopen(path, mode);
}

static void
idle_poll(UNUSED(void *priv))
{
    timer_set_delay_u64(&idle, 1000000 * TIMER_USEC);
}

static void
wait_us(int usec)
{
    tsc += (uint64_t) usec * MHZ;
    if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
        timer_process();
}

static void
start(const nand_part_t *part, int chips)
{
    remove(IMAGE);
    CHECK(nand_make(part, chips, IMAGE, NULL, NULL));
    nand = nand_open(part, chips, IMAGE);
    CHECK(nand != NULL);
    nand_set_wp(nand, 0);
}

static void
finish(void)
{
    nand_close(nand);
    nand = NULL;
    remove(IMAGE);
}

static void
address(int chip, int column, uint32_t page, int num)
{
    if (column >= 0)
        nand_address(nand, chip, column);
    for (int i = 0; i < num; i++)
        nand_address(nand, chip, page >> (8 * i));
    nand_address_end(nand, chip);
}

static uint8_t
status(int chip)
{
    nand_command(nand, chip, NAND_CMD_STATUS);
    return nand_read(nand, chip);
}

static void
erase(int chip, uint32_t page)
{
    nand_command(nand, chip, NAND_CMD_ERASE);
    address(chip, -1, page, 2);
    nand_command(nand, chip, NAND_CMD_ERASE_GO);
}

/* Programs bytes that count up from val. */
static void
program(int chip, uint8_t area, int column, uint32_t page, uint8_t val, int len)
{
    nand_command(nand, chip, area);
    nand_command(nand, chip, NAND_CMD_SEQIN);
    address(chip, column, page, 2);
    for (int i = 0; i < len; i++)
        nand_write(nand, chip, val + i);
    nand_command(nand, chip, NAND_CMD_PROGRAM);
}

static void
read_from(int chip, uint8_t area, int column, uint32_t page, int num)
{
    nand_command(nand, chip, area);
    address(chip, column, page, num);
    wait_us(TIME_READ);
}

static int
file_byte(long offset)
{
    FILE *fp = fopen(IMAGE, "rb");
    int   ret;

    fseek(fp, offset, SEEK_SET);
    ret = fgetc(fp);
    fclose(fp);

    return ret;
}

static void
test_open(void)
{
    uint8_t page[FULL_PAGE];
    nand_t *other;
    FILE   *fp;

    /* A new file is made with all pages erased, spare areas included. */
    start(&nand_part_4mb, 2);
    CHECK(nand_pages(nand) == 16384);
    CHECK(nand_get_part(nand) == &nand_part_4mb);
    CHECK(file_byte(0) == 0xff);
    CHECK(file_byte((16384 * 528) - 1) == 0xff);
    CHECK(file_byte(16384 * 528) == EOF);

    /* The same file is not opened twice. */
    logged = 0;
    CHECK((nand_open(&nand_part_4mb, 2, IMAGE) == NULL) && (errno == EBUSY));
    CHECK(logged == 1);

    /* An existing one is kept, but only with the right size. */
    program(1, NAND_CMD_READ0, 3, 8191, 0x42, 1);

    /* It can be looked at while it is open. */
    CHECK((nand_peek(IMAGE, FULL_PAGE, 16383, page) == (16384 * 528)) && (page[3] == 0x42) && (page[4] == 0xff));
    CHECK((nand_peek(IMAGE, FULL_PAGE, 0, page) == (16384 * 528)) && (page[3] == 0xff));
    CHECK(nand_peek(IMAGE, FULL_PAGE, 16384, page) == -1);
    CHECK((nand_peek(IMAGE "2", FULL_PAGE, 0, page) == -1) && (nand_peek(".", FULL_PAGE, 0, page) == -1));
    CHECK(nand_open(&nand_part_4mb, 2, IMAGE) == NULL);
    nand_close(nand);
    CHECK(file_byte((16383L * 528) + 3) == 0x42);
    logged = 0;
    CHECK((nand_open(&nand_part_8mb, 2, IMAGE) == NULL) && (errno == EINVAL));
    CHECK(logged == 1);
    nand = nand_open(&nand_part_4mb, 2, IMAGE);
    CHECK(nand != NULL);
    CHECK(file_byte((16383L * 528) + 3) == 0x42);

    /* Others can come and go. */
    CHECK(nand_open(&nand_part_4mb, 1, IMAGE "2") == NULL);
    CHECK(nand_make(&nand_part_4mb, 1, IMAGE "2", NULL, NULL));
    other = nand_open(&nand_part_4mb, 1, IMAGE "2");
    CHECK(other != NULL);
    CHECK(nand_open(&nand_part_4mb, 2, IMAGE) == NULL);
    CHECK(nand_open(&nand_part_4mb, 1, IMAGE "2") == NULL);
    finish();
    CHECK(nand_open(&nand_part_4mb, 1, IMAGE "2") == NULL);
    nand_close(other);
    CHECK(nand_arrays == NULL);
    remove(IMAGE "2");

    /* What cannot be. */
    CHECK(nand_open(&nand_part_4mb, 0, IMAGE) == NULL);
    CHECK(nand_open(&nand_part_4mb, NAND_MAX_CHIPS + 1, IMAGE) == NULL);
    CHECK((nand_open(&nand_part_4mb, 1, "") == NULL) && (errno == EINVAL));
    CHECK((nand_open(&nand_part_4mb, 1, "no/such/directory.img") == NULL) && (errno == ENOENT));
    fp = fopen(IMAGE, "rb");
    CHECK(fp == NULL);
    nand_close(NULL);
}

static int
fill_page(nand_t *new_nand, void *priv)
{
    uint8_t page[FULL_PAGE];

    CHECK(exists(IMAGE) && (nand_pages(new_nand) == 8192));
    memset(page, 0x42, sizeof(page));
    CHECK(nand_store_page(new_nand, 3, page));

    return *(const int *) priv;
}

static void
test_make(void)
{
    static const int good = 1;
    static const int bad  = 0;
    FILE            *fp;

    /* A failure leaves nothing. */
    remove(IMAGE);
    CHECK(!nand_make(&nand_part_4mb, 1, IMAGE, fill_page, (void *) &bad));
    CHECK(!exists(IMAGE) && (nand_arrays == NULL));
    close_error = ENOSPC;
    CHECK(!nand_make(&nand_part_4mb, 1, IMAGE, fill_page, (void *) &good) && (errno == ENOSPC));
    close_error = 0;
    CHECK(!exists(IMAGE));
    CHECK(!nand_make(&nand_part_4mb, 1, "no/such/directory.img", NULL, NULL) && (errno == ENOENT));
    CHECK(!nand_make(&nand_part_4mb, 0, IMAGE, NULL, NULL));
    CHECK(!nand_make(&nand_part_4mb, 1, "", NULL, NULL));

    CHECK(nand_make(&nand_part_4mb, 1, IMAGE, fill_page, (void *) &good));
    CHECK((file_byte(2 * 528) == 0xff) && (file_byte(3 * 528) == 0x42) && (file_byte(4 * 528) == 0xff));
    CHECK((file_byte((8192 * 528) - 1) == 0xff) && (file_byte(8192 * 528) == EOF));
    CHECK(nand_arrays == NULL);

    /* What exists is not touched, whatever it is. */
    CHECK(!nand_make(&nand_part_4mb, 1, IMAGE, NULL, NULL) && (errno == EEXIST));
    CHECK(file_byte(3 * 528) == 0x42);
    fp = fopen(IMAGE, "wb");
    fputs("x", fp);
    fclose(fp);
    CHECK(!nand_make(&nand_part_4mb, 1, IMAGE, NULL, NULL));
    CHECK((file_byte(0) == 'x') && (file_byte(1) == EOF));

#ifndef _WIN32
    /* Also if it cannot be read, by users to whom that applies. */
    chmod(IMAGE, 0200);
    CHECK(!nand_make(&nand_part_4mb, 1, IMAGE, NULL, NULL));
    CHECK(nand_open(&nand_part_4mb, 1, IMAGE) == NULL);
    chmod(IMAGE, 0600);
    CHECK((file_byte(0) == 'x') && (file_byte(1) == EOF));
#endif
    remove(IMAGE);
}

#ifndef _WIN32
/* A disk that is full, by way of a limit for the size of files. */
static void
test_full(void)
{
    struct rlimit old;
    struct rlimit limit;

    signal(SIGXFSZ, SIG_IGN);
    getrlimit(RLIMIT_FSIZE, &old);
    limit          = old;
    limit.rlim_cur = 1000000;
    setrlimit(RLIMIT_FSIZE, &limit);
    CHECK(!nand_make(&nand_part_4mb, 1, IMAGE, NULL, NULL) && (errno == EFBIG));
    setrlimit(RLIMIT_FSIZE, &old);
    CHECK(!exists(IMAGE));
}
#endif

/* As in Linux's table of these chips (drivers/mtd/nand/nand_ids.c, 2.6.12):
   number, size in MB, and size of a block in KB. */
static void
test_parts(void)
{
    static const struct {
        const nand_part_t *part;
        uint8_t            maker;
        uint8_t            id;
        int                mb;
        int                block;
    } parts[] = {
        { &nand_part_4mb,         0xec, 0xe5, 4,   8  },
        { &nand_part_8mb,         0xec, 0xe6, 8,   8  },
        { &nand_part_8mb_toshiba, 0x98, 0xe6, 8,   8  },
        { &nand_part_16mb,        0xec, 0x73, 16,  16 },
        { &nand_part_32mb,        0xec, 0x75, 32,  16 },
        { &nand_part_64mb,        0xec, 0x76, 64,  16 },
        { &nand_part_128mb,       0xec, 0x79, 128, 16 }
    };

    for (size_t i = 0; i < (sizeof(parts) / sizeof(parts[0])); i++) {
        CHECK((parts[i].part->id_bytes == 2) && (parts[i].part->id[0] == parts[i].maker) && (parts[i].part->id[1] == parts[i].id));
        CHECK((parts[i].part->page_data == DATA) && (parts[i].part->page_oob == OOB) && (nand_page_size(parts[i].part) == FULL_PAGE));
        CHECK(nand_file_size(parts[i].part, 3) == (3LL * parts[i].mb * 2048 * FULL_PAGE));
        CHECK(parts[i].part->pages == (uint32_t) (parts[i].mb * 2048));
        CHECK(parts[i].part->block_pages == (parts[i].block * 2));
    }
}

#ifndef _WIN32
/* A write that fails on a full disk leaves the rest as it was, and is not done later. */
static void
test_full_later(void)
{
    struct rlimit old;
    struct rlimit limit;

    start(&nand_part_4mb, 1);
    program(0, NAND_CMD_READ0, 0, 5, 0x11, 1);
    wait_us(TIME_PROGRAM);

    signal(SIGXFSZ, SIG_IGN);
    getrlimit(RLIMIT_FSIZE, &old);
    limit          = old;
    limit.rlim_cur = 1000000;
    setrlimit(RLIMIT_FSIZE, &limit);
    program(0, NAND_CMD_READ0, 0, 8000, 0x22, 1);
    wait_us(TIME_PROGRAM);
    CHECK(status(0) == (NAND_STATUS_WRITABLE | NAND_STATUS_READY | NAND_STATUS_FAIL));
    erase(0, 8000);
    wait_us(TIME_ERASE);
    CHECK(status(0) == (NAND_STATUS_WRITABLE | NAND_STATUS_READY | NAND_STATUS_FAIL));
    read_from(0, NAND_CMD_READ0, 0, 5, 2);
    CHECK(nand_read(nand, 0) == 0x11);
    setrlimit(RLIMIT_FSIZE, &old);

    read_from(0, NAND_CMD_READ0, 0, 8000, 2);
    CHECK(nand_read(nand, 0) == 0xff);
    CHECK(file_byte(8000 * 528) == 0xff);
    finish();
}
#endif

/* A host that cannot write is a chip that cannot either. */
static void
test_failure(void)
{
    FILE *fp;

    start(&nand_part_4mb, 1);
    fp       = nand->fp;
    nand->fp = fopen(IMAGE, "rb");
    program(0, NAND_CMD_READ0, 0, 5, 0x00, 1);
    wait_us(TIME_PROGRAM);
    CHECK(status(0) == (NAND_STATUS_WRITABLE | NAND_STATUS_READY | NAND_STATUS_FAIL));
    erase(0, 32);
    wait_us(TIME_ERASE);
    CHECK(status(0) == (NAND_STATUS_WRITABLE | NAND_STATUS_READY | NAND_STATUS_FAIL));
    fclose(nand->fp);
    nand->fp = fp;
    erase(0, 32);
    wait_us(TIME_ERASE);
    CHECK(status(0) == (NAND_STATUS_WRITABLE | NAND_STATUS_READY));
    finish();
}

static void
test_id(void)
{
    start(&nand_part_16mb, 1);
    nand_command(nand, 0, NAND_CMD_READID);
    address(0, 0, 0, 0);
    CHECK(nand_read(nand, 0) == 0xec);
    CHECK(nand_read(nand, 0) == 0x73);
    CHECK(nand_ready(nand, 0));

    /* A chip that is not there. */
    nand_command(nand, 1, NAND_CMD_READID);
    address(1, 0, 0, 0);
    CHECK(nand_read(nand, 1) == 0xff);
    CHECK(nand_ready(nand, 1));
    CHECK(nand_read(nand, -1) == 0xff);
    nand_write(nand, -1, 0);
    finish();
}

static void
test_program(void)
{
    uint8_t page[FULL_PAGE];

    start(&nand_part_4mb, 2);

    /* All three areas, and the status while busy and after. */
    program(1, NAND_CMD_READ0, 0x10, 0x123, 0x80, 4);
    CHECK(status(1) == NAND_STATUS_WRITABLE);
    CHECK(!nand_ready(nand, 1));
    CHECK(nand_ready(nand, 0));
    wait_us(TIME_PROGRAM);
    CHECK(status(1) == (NAND_STATUS_WRITABLE | NAND_STATUS_READY));
    program(1, NAND_CMD_READ1, 0x10, 0x123, 0x90, 4);
    wait_us(TIME_PROGRAM);
    program(1, NAND_CMD_READOOB, 0x05, 0x123, 0xa0, 4);
    wait_us(TIME_PROGRAM);
    CHECK(nand_load_page(nand, 8192 + 0x123, page));
    for (int i = 0; i < FULL_PAGE; i++) {
        uint8_t want = 0xff;

        if ((i >= 0x010) && (i < 0x014))
            want = 0x80 + i - 0x010;
        else if ((i >= 0x110) && (i < 0x114))
            want = 0x90 + i - 0x110;
        else if ((i >= 0x205) && (i < 0x209))
            want = 0xa0 + i - 0x205;
        CHECK(page[i] == want);
    }

    /* Programming again only clears bits. */
    program(1, NAND_CMD_READ0, 0x10, 0x123, 0x0f, 1);
    wait_us(TIME_PROGRAM);
    read_from(1, NAND_CMD_READ0, 0x10, 0x123, 2);
    CHECK(nand_read(nand, 1) == 0x00);
    CHECK(nand_read(nand, 1) == 0x81);

    /* More data than the page has room for is dropped. */
    program(0, NAND_CMD_READOOB, 0x0e, 0, 0x11, 5);
    wait_us(TIME_PROGRAM);
    CHECK(nand_load_page(nand, 0, page));
    CHECK((page[526] == 0x11) && (page[527] == 0x12) && (page[0] == 0xff));
    CHECK(nand_load_page(nand, 1, page));
    CHECK(page[0] == 0xff);

    /* Without an address, or a load before it, nothing is programmed. */
    nand_command(nand, 0, NAND_CMD_SEQIN);
    nand_write(nand, 0, 0x00);
    nand_command(nand, 0, NAND_CMD_PROGRAM);
    CHECK(nand_ready(nand, 0));
    nand_command(nand, 0, NAND_CMD_READ0);
    address(0, 0, 0, 2);
    wait_us(TIME_READ);
    nand_command(nand, 0, NAND_CMD_PROGRAM);
    CHECK(nand_ready(nand, 0));
    CHECK(nand_load_page(nand, 0, page));
    CHECK(page[0] == 0xff);

    /* Write protection. */
    nand_set_wp(nand, 1);
    program(0, NAND_CMD_READ0, 0, 5, 0x00, 1);
    CHECK(status(0) == NAND_STATUS_READY);
    erase(1, 0x123);
    CHECK(status(1) == NAND_STATUS_READY);
    CHECK(nand_load_page(nand, 5, page));
    CHECK(page[0] == 0xff);
    CHECK(nand_load_page(nand, 8192 + 0x123, page));
    CHECK(page[0x11] == 0x81);
    finish();
}

static void
test_erase(void)
{
    uint8_t page[FULL_PAGE];

    start(&nand_part_4mb, 2);
    memset(page, 0x00, sizeof(page));
    for (uint32_t i = 8192 + 31; i <= (8192 + 48); i++)
        CHECK(nand_store_page(nand, i, page));

    /* The whole block that the page is in, and no more. */
    erase(1, 37);
    CHECK(status(1) == NAND_STATUS_WRITABLE);
    CHECK(file_byte(((8192L + 48) * 528) - 1) == 0xff); /* already in the file */
    wait_us(1990); /* typically 2 ms */
    CHECK(!nand_ready(nand, 1));
    wait_us(10);
    CHECK(status(1) == (NAND_STATUS_WRITABLE | NAND_STATUS_READY));
    for (uint32_t i = 31; i <= 48; i++) {
        CHECK(nand_load_page(nand, 8192 + i, page));
        for (int j = 0; j < FULL_PAGE; j++)
            CHECK(page[j] == (((i >= 32) && (i < 48)) ? 0xff : 0x00));
    }

    /* Not without an address, or the first command. */
    nand_command(nand, 1, NAND_CMD_ERASE);
    nand_command(nand, 1, NAND_CMD_ERASE_GO);
    CHECK(nand_ready(nand, 1));
    nand_command(nand, 1, NAND_CMD_ERASE_GO);
    CHECK(nand_ready(nand, 1));

    /* Outside the array. */
    CHECK(!nand_load_page(nand, 16384, page));
    CHECK(page[0] == 0xff);
    CHECK(!nand_store_page(nand, 16384, page));
    finish();
}

static void
test_read(void)
{
    uint8_t page[FULL_PAGE];

    start(&nand_part_4mb, 1);
    for (int i = 0; i < FULL_PAGE; i++)
        page[i] = i ^ (i >> 8);
    CHECK(nand_store_page(nand, 7, page));
    memset(page, 0x55, sizeof(page));
    memset(&page[DATA], 0x66, OOB);
    CHECK(nand_store_page(nand, 8, page));

    /* A read command without an address, after a page was filled for programming. */
    nand_command(nand, 0, NAND_CMD_SEQIN);
    address(0, 0, 0, 2);
    for (int i = 0; i < (FULL_PAGE + 2); i++)
        nand_write(nand, 0, 0x00);
    nand_command(nand, 0, NAND_CMD_READ0);
    CHECK(nand_read(nand, 0) == 0xff);
    wait_us(TIME_READ);

    /* Busy while the page is loaded; the data is not there before. */
    nand_command(nand, 0, NAND_CMD_READ0);
    address(0, 0xfe, 7, 2);
    CHECK(!nand_ready(nand, 0));
    CHECK(nand_read(nand, 0) == 0xff);
    wait_us(TIME_READ);
    CHECK(nand_ready(nand, 0));
    CHECK(nand_read(nand, 0) == 0xfe);
    CHECK(nand_read(nand, 0) == 0xff);
    CHECK(nand_read(nand, 0) == 0x01);

    /* On to the spare area, and from its end to the next page. */
    read_from(0, NAND_CMD_READ1, 0xff, 7, 2);
    CHECK(nand_read(nand, 0) == (0xff ^ 1));
    for (int i = 0; i < 16; i++)
        CHECK(nand_read(nand, 0) == (i ^ 2));
    CHECK(!nand_ready(nand, 0));
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 0) == 0x55);

    /* The second half is selected once only. */
    nand_command(nand, 0, NAND_CMD_READ1);
    address(0, 0, 7, 2);
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 0) == 0x01);
    address(0, 1, 7, 2);
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 0) == 0x01);
    CHECK(nand_read(nand, 0) == 0x02);

    /* The spare area stays selected. Only the low four bits count. */
    read_from(0, NAND_CMD_READOOB, 0xf3, 7, 2);
    CHECK(nand_read(nand, 0) == (3 ^ 2));
    address(0, 15, 7, 2);
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 0) == (15 ^ 2));
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 0) == 0x66);

    /* Without the chip enable the next page does not come, and the chip is
       ready for a command. */
    nand_deselect(nand, -1);
    read_from(0, NAND_CMD_READOOB, 15, 7, 2);
    CHECK(nand_read(nand, 0) == (15 ^ 2));
    CHECK(!nand_ready(nand, 0));
    nand_deselect(nand, 0);
    CHECK(nand_ready(nand, 0));
    CHECK(nand_read(nand, 0) == 0xff);
    read_from(0, NAND_CMD_READOOB, 15, 7, 2);
    nand_read(nand, 0);
    wait_us(TIME_READ);
    nand_deselect(nand, 0);
    CHECK(nand_read(nand, 0) == 0xff);

    /* Also if the status was read in between, which stays selected. */
    read_from(0, NAND_CMD_READOOB, 15, 7, 2);
    nand_read(nand, 0);
    CHECK(!(status(0) & NAND_STATUS_READY));
    nand_deselect(nand, 0);
    CHECK(nand_ready(nand, 0) && (nand_read(nand, 0) & NAND_STATUS_READY));
    read_from(0, NAND_CMD_READOOB, 3, 7, 2);
    CHECK(nand_read(nand, 0) == (3 ^ 2));

    /* A reset is not such a load, and ends one. */
    read_from(0, NAND_CMD_READOOB, 15, 7, 2);
    nand_read(nand, 0);
    nand_command(nand, 0, NAND_CMD_RESET);
    nand_deselect(nand, 0);
    CHECK(!nand_ready(nand, 0));
    wait_us(TIME_RESET);

    /* In a page it may go away, also in one that came after another. */
    read_from(0, NAND_CMD_READOOB, 15, 7, 2);
    nand_read(nand, 0);
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 0) == 0x66);
    nand_deselect(nand, 0);
    CHECK(nand_read(nand, 0) == 0x66);

    /* A page that was asked for comes anyway, and a program goes on. */
    nand_command(nand, 0, NAND_CMD_READ0);
    address(0, 5, 7, 2);
    nand_deselect(nand, 0);
    CHECK(!nand_ready(nand, 0));
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 0) == 5);
    read_from(0, NAND_CMD_READOOB, 15, 7, 2);
    nand_read(nand, 0);
    wait_us(TIME_READ);
    program(0, NAND_CMD_READ0, 0, 10, 0x00, 1);
    nand_deselect(nand, 0);
    CHECK(!nand_ready(nand, 0));
    wait_us(TIME_PROGRAM);

    /* Reading the status does not lose the data. */
    read_from(0, NAND_CMD_READ0, 5, 7, 2);
    CHECK(status(0) & NAND_STATUS_READY);
    nand_command(nand, 0, NAND_CMD_READ0);
    CHECK(nand_read(nand, 0) == 5);

    /* A command is ignored while busy, but for a reset. */
    program(0, NAND_CMD_READ0, 0, 9, 0x00, 1);
    nand_command(nand, 0, NAND_CMD_READID);
    CHECK(nand_read(nand, 0) == 0xff);
    nand_command(nand, 0, NAND_CMD_RESET);
    wait_us(TIME_RESET);
    CHECK(nand_ready(nand, 0));
    nand_command(nand, 0, 0x33);
    CHECK(nand_read(nand, 0) == 0xff);
    finish();
}

/* The end of a sequential read is not that of a read after it. */
static void
test_read_again(void)
{
    static const uint8_t between[] = { 0, NAND_CMD_STATUS, NAND_CMD_READID, NAND_CMD_RESET };
    uint8_t              page[FULL_PAGE];

    start(&nand_part_4mb, 1);
    memset(page, 0x5a, sizeof(page));
    CHECK(nand_store_page(nand, 9, page));

    for (size_t i = 0; i < sizeof(between); i++) {
        read_from(0, NAND_CMD_READOOB, 15, 3, 2);
        CHECK(nand_read(nand, 0) == 0xff); /* The last byte, and page 4 is being loaded. */
        wait_us(TIME_READ);
        if (between[i]) {
            nand_command(nand, 0, between[i]);
            wait_us(TIME_RESET);
        }

        /* The chip enable may go up between the command and the address. */
        nand_command(nand, 0, NAND_CMD_READ0);
        nand_deselect(nand, 0);
        address(0, 0, 9, 2);
        CHECK(!nand_ready(nand, 0));
        wait_us(TIME_READ);
        CHECK(nand_read(nand, 0) == 0x5a);
    }
    finish();
}

static void
test_big(void)
{
    /* 64 MB and up have a fourth address cycle. */
    start(&nand_part_64mb, 1);
    nand_command(nand, 0, NAND_CMD_SEQIN);
    address(0, 0, 0x1abcd, 3);
    nand_write(nand, 0, 0x77);
    nand_command(nand, 0, NAND_CMD_PROGRAM);
    CHECK(file_byte(0x1abcdL * 528) == 0x77);
    CHECK(file_byte(0x0abcdL * 528) == 0xff);
    wait_us(TIME_PROGRAM);
    read_from(0, NAND_CMD_READ0, 0, 0x1abcd, 3);
    CHECK(nand_read(nand, 0) == 0x77);

    /* Bits above the size are not decoded, and extra cycles do no harm. */
    read_from(0, NAND_CMD_READ0, 0, 0x3abcd, 3);
    CHECK(nand_read(nand, 0) == 0x77);
    read_from(0, NAND_CMD_READ0, 0, 0x1abcd, 4);
    CHECK(nand_read(nand, 0) == 0x77);

    nand_reset(nand);
    CHECK(nand_ready(nand, 0));
    finish();
}

/* Another geometry: 2 MB with pages of 256 bytes, 8 spare ones, and 16 of them
   in a block, as in the Samsung KM29N16000. The ID is made up. */
static void
test_geometry(void)
{
    static const nand_part_t small = { "small", 256, 8, 16, 8192, 3, { 0xec, 0x64, 0x5a } };
    static const nand_part_t large = { "large", 2048, 64, 64, 65536, 4, { 0xec, 0xf1, 0x80, 0x15 } };

    CHECK((nand_page_size(&small) == 264) && (nand_file_size(&small, 2) == (16384 * 264)));
    CHECK(!nand_make(&large, 1, IMAGE, NULL, NULL) && !exists(IMAGE)); /* It has other commands. */
    CHECK(nand_open(&large, 1, IMAGE) == NULL);

    start(&small, 2);
    CHECK(file_byte((16384 * 264) - 1) == 0xff);
    CHECK(file_byte(16384 * 264) == EOF);

    nand_command(nand, 1, NAND_CMD_READID);
    address(1, 0, 0, 0);
    CHECK((nand_read(nand, 1) == 0xec) && (nand_read(nand, 1) == 0x64) && (nand_read(nand, 1) == 0x5a) && (nand_read(nand, 1) == 0xec));

    /* The page and its spare area, and no more than that. */
    program(1, NAND_CMD_READ0, 0, 17, 0x00, 300);
    wait_us(TIME_PROGRAM);
    CHECK((file_byte((8192 + 17) * 264) == 0x00) && (file_byte(((8192 + 17) * 264) + 263) == 0x07));
    CHECK(file_byte((8192 + 18) * 264) == 0xff);
    program(1, NAND_CMD_READOOB, 5, 18, 0x40, 1);
    wait_us(TIME_PROGRAM);
    CHECK((file_byte(((8192 + 18) * 264) + 261) == 0x40) && (file_byte(((8192 + 18) * 264) + 260) == 0xff));

    /* Reading goes on in the next page after 264 bytes, or 8 of the spare area. */
    read_from(1, NAND_CMD_READ0, 255, 17, 2);
    CHECK((nand_read(nand, 1) == 0xff) && (nand_read(nand, 1) == 0x00));
    for (int i = 1; i < 8; i++)
        CHECK(nand_read(nand, 1) == i);
    CHECK(!nand_ready(nand, 1));
    wait_us(TIME_READ);
    CHECK(nand_read(nand, 1) == 0xff);
    read_from(1, NAND_CMD_READOOB, 7, 17, 2);
    CHECK(nand_read(nand, 1) == 0x07);
    wait_us(TIME_READ);
    for (int i = 0; i < 8; i++)
        CHECK(nand_read(nand, 1) == ((i == 5) ? 0x40 : 0xff));

    /* There is no second half to select. */
    nand_reset(nand);
    nand_command(nand, 1, NAND_CMD_READ1);
    address(1, 0, 17, 2);
    CHECK(nand_ready(nand, 1) && (nand_read(nand, 1) == 0xff));

    /* A block is 16 pages. */
    program(1, NAND_CMD_READ0, 0, 15, 0x11, 1);
    wait_us(TIME_PROGRAM);
    program(1, NAND_CMD_READ0, 0, 32, 0x22, 1);
    wait_us(TIME_PROGRAM);
    erase(1, 20);
    wait_us(TIME_ERASE);
    CHECK((file_byte((8192 + 17) * 264) == 0xff) && (file_byte(((8192 + 18) * 264) + 261) == 0xff));
    CHECK((file_byte((8192 + 15) * 264) == 0x11) && (file_byte((8192 + 32) * 264) == 0x22));
    finish();
}

#ifndef _WIN32
/* The largest array has more than 2 GB. */
static void
test_huge(void)
{
    const int64_t size = nand_file_size(&nand_part_128mb, NAND_MAX_CHIPS);
    FILE         *fp   = fopen(IMAGE, "wb");
    uint8_t       page[FULL_PAGE];

    CHECK(size == (16LL * 262144 * 528));
    CHECK((fp != NULL) && (ftruncate(fileno(fp), size) == 0)); /* All zeros, and takes no room. */
    fclose(fp);
    nand = nand_open(&nand_part_128mb, NAND_MAX_CHIPS, IMAGE);
    CHECK(nand != NULL);
    nand_set_wp(nand, 0);

    nand_command(nand, 15, NAND_CMD_ERASE);
    address(15, -1, 262143, 3);
    nand_command(nand, 15, NAND_CMD_ERASE_GO);
    wait_us(TIME_ERASE);
    nand_command(nand, 15, NAND_CMD_SEQIN);
    address(15, 3, 262143, 3);
    nand_write(nand, 15, 0x42);
    nand_command(nand, 15, NAND_CMD_PROGRAM);
    wait_us(TIME_PROGRAM);
    CHECK((nand_peek(IMAGE, FULL_PAGE, (size / FULL_PAGE) - 1, page) == size) && (page[2] == 0xff) && (page[3] == 0x42));
    CHECK((nand_peek(IMAGE, FULL_PAGE, (size / FULL_PAGE) - 33, page) == size) && (page[3] == 0x00));
    CHECK(nand_peek(IMAGE, FULL_PAGE, size / FULL_PAGE, page) == -1);
    CHECK(nand_peek(IMAGE, FULL_PAGE, UINT32_MAX, page) == -1);
    finish();
}
#endif

int
main(void)
{
    timer_init();
    TIMER_USEC = (uint64_t) MHZ << 32;
    timer_add(&idle, idle_poll, NULL, 0);
    idle_poll(NULL);

    test_open();
    test_make();
#ifndef _WIN32
    test_full();
    test_full_later();
#endif
    test_parts();
    test_failure();
    test_id();
    test_program();
    test_erase();
    test_read();
    test_read_again();
    test_big();
    test_geometry();
#ifndef _WIN32
    test_huge();
#endif

    printf("%d failures\n", failures);
    return failures != 0;
}
