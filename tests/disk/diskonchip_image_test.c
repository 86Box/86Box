/* Tests for the image files of DiskOnChips. The drivers are included
 * directly. */
#include <sys/stat.h>
#ifdef _WIN32
#    include <direct.h>
#    include <fcntl.h>
#    include <io.h>
#    define path_mkdir(path) _mkdir(path)
#else
#    include <unistd.h>
#    define path_mkdir(path) mkdir(path, 0700)
#endif
#include "../../src/device/flash_nand.c"
#include "../../src/disk/hdd_file_io.c"
#include "../../src/device/diskonchip.c"
#undef SECTOR
static int   no_memory;
void video_record_tsc_changed(UNUSED(uint64_t new_tsc)) { }
static void *test_malloc(size_t size) { return no_memory ? NULL : malloc(size); }
#define malloc test_malloc
#include "../../src/disk/diskonchip_image.c"
#undef malloc
#include "../../src/timer.c"

#define IMAGE    "diskonchip_image_test.img"
#define FIRMWARE "diskonchip_image_test.bin"
#define FOLDER   "diskonchip_image_test.dir"

CPU_DEFINE_TEST_STUB();
uint64_t    tsc;
int         cpu_use_dynarec;
vga_window_t vga_window;

static int     failures;
static nand_t *nand;

#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                  \
        }                                                                \
    } while (0)

/* clang-format off */
void fatal(const char *fmt, ...) { puts(fmt); abort(); }
void pclog(UNUSED(const char *fmt), ...) { }
void rivatimer_init(void) { }
void update_tsc(void) { }
void update_tsc_write(UNUSED(uint64_t new_tsc)) { }
FILE *rom_fopen(const char *path, char *mode)
{
    FILE *fp;

    if (strcmp(path, DOC_BOOT_ROM_FILE))
        return fopen(path, mode);
    /* The boot ROM does not matter here. */
    fp = tmpfile();
    if (fp != NULL) {
        fwrite("\x55\xaa\x10", 1, 3, fp);
        for (int i = 3; i < 128; i++)
            fputc(0, fp);
        rewind(fp);
    }
    return fp;
}
int plat_file_check(const char *path) { FILE *fp = fopen(path, "rb"); if (fp != NULL) fclose(fp); return fp != NULL; }
int plat_dir_check(char *path) { struct stat st; return (stat(path, &st) == 0) && S_ISDIR(st.st_mode); }
void plat_remove(char *path) { remove(path); }
/* clang-format on */

FILE *
plat_fopen(const char *path, const char *mode)
{
    /* Windows has this error for a directory, where the others have EEXIST. */
    if ((strchr(mode, 'x') != NULL) && plat_dir_check((char *) path)) {
        errno = EACCES;
        return NULL;
    }
#ifdef _WIN32
    /* As in qt_platform.cpp: not all C libraries there have the x. */
    if (strchr(mode, 'x') != NULL) {
        int fd = _open(path, _O_CREAT | _O_EXCL | _O_BINARY | _O_RDWR, _S_IREAD | _S_IWRITE);

        return (fd < 0) ? NULL : _fdopen(fd, "w+b");
    }
#endif
    return fopen(path, mode);
}

/* Begins with two zeros. */
uint8_t
random_generate(void)
{
    static int calls = 0;

    return (uint8_t) (calls++ / 2);
}

/* The one in the test for the controller has shown the code to be right. */
static int
is_good(const uint8_t *page)
{
    uint8_t code[6];

    doc_calc_ecc(page, code);

    return !memcmp(code, &page[512], sizeof(code));
}

static int
is_erased(const uint8_t *buf, int len)
{
    for (int i = 0; i < len; i++) {
        if (buf[i] != 0xff)
            return 0;
    }

    return 1;
}

/* A sector that was written, with zeros. */
static int
is_blank(const uint8_t *page)
{
    for (int i = 0; i < 512; i++) {
        if (page[i] != 0)
            return 0;
    }

    return is_good(page) && (page[518] == 0x55) && (page[519] == 0x55);
}

static int
create(int id, const char *path, const char *file)
{
    doc_image_create_params_t params = { .path = path, .model = doc_get_model(id), .firmware = file };

    return doc_image_create(&params);
}

/* The model that an image is of, or NULL if that does not show. */
static const doc_model_t *
identify(const char *path)
{
    doc_image_info_t info;

    return ((doc_image_probe(path, &info) == DOC_IMAGE_OK) && (info.num_models == 1)) ? info.models[0] : NULL;
}

static int
open_image(int id)
{
    nand = nand_open(doc_get_model(id)->part, doc_get_model(id)->chips, IMAGE);

    return nand != NULL;
}

static void
finish(void)
{
    nand_close(nand);
    nand = NULL;
    remove(IMAGE);
}

static void
check_erased(void)
{
    uint8_t page[DOC_PAGE_SIZE];

    CHECK(open_image(DOC_2000(4)));
    for (uint32_t i = 0; i < nand_pages(nand); i++) {
        nand_load_page(nand, i, page);
        for (int j = 0; j < DOC_PAGE_SIZE; j++) {
            if (page[j] != 0xff) {
                CHECK(page[j] == 0xff);
                finish();
                return;
            }
        }
    }
    finish();
}

static uint32_t
get16(const uint8_t *buf)
{
    return buf[0] | (buf[1] << 8);
}

/* Something with the structure of the firmware: 1 KB of boot code, 7 KB of
   loader, a module of 2 KB, one of 24 KB, and one to fill the file. */
static uint8_t firmware[43008];

static void
make_file(size_t size)
{
    FILE *fp = fopen(FIRMWARE, "wb");

    fwrite(firmware, size, 1, fp);
    fclose(fp);
}

static void
make_firmware(void)
{
    for (size_t i = 0; i < sizeof(firmware); i++)
        firmware[i] = (i * 13) ^ (i >> 7);
    memcpy(&firmware[0x0000], "\x55\xaa\x10\xeb", 4);
    memcpy(&firmware[0x0400], "\xeb\x2d\x55\xaa\x10\x00\x00\x00\x00\x00\x01\x17", 12); /* 1.23 */
    memcpy(&firmware[0x2000], "\x55\xaa\x04\xeb", 4);
    memcpy(&firmware[0x2800], "\x55\xaa\x30\xe9", 4);
    memcpy(&firmware[0x8800], "\x55\xaa\x10\xcb", 4);
    make_file(sizeof(firmware));
}

static void
test_new(void)
{
    /* What the chips have according to the data sheet of 1998
       (91-SR-002-00-8L rev. 2.1, section 5): bytes and sectors after the
       formatting by M-Systems. */
    static const struct {
        int      model;
        uint32_t bytes;
        uint32_t sectors;
        uint8_t  field; /* in the loader, as by DFORMAT 1.23 */
    } sizes[] = {
        { DOC_2000(4),  4038656,  7888,   0x0e },
        { DOC_2000(8),  8151040,  15920,  0x14 },
        { DOC_2000(12), 12263424, 23952,  0x1a },
        { DOC_2000(24), 24592384, 48032,  0x2c },
        { DOC_2000(40), 41033728, 80144,  0x44 },
        { DOC_2000(72), 73891840, 144320, 0x3e }
    };
    uint8_t page[DOC_PAGE_SIZE];
    uint8_t copy[DOC_PAGE_SIZE];
    uint16_t id;
    uint16_t last_id = 0;

    make_firmware();
    for (size_t i = 0; i < (sizeof(sizes) / sizeof(sizes[0])); i++) {
        const doc_model_t *model = doc_get_model(sizes[i].model);
        uint32_t           block = model->part->block_pages;
        uint32_t           unit;
        uint32_t           units;
        uint8_t            sum = 0;

        CHECK(create(model->id, IMAGE, FIRMWARE) == DOC_IMAGE_OK);
        CHECK(open_image(sizes[i].model));

        /* The loader is in the first halves of 28 pages, the driver in whole
           ones from the 32nd on, without the module that fills the file. */
        for (int j = 0; j < 96; j++) {
            nand_load_page(nand, j, page);
            if ((j < 28) || ((j >= 32) && (j < 84))) {
                int skip = j ? 0 : 10;

                CHECK(!memcmp(&page[skip], ((j < 28) ? &firmware[0x400 + (j * 256)] : &firmware[0x2000 + ((j - 32) * 512)]) + skip,
                              ((j < 28) ? 256 : 512) - skip));
                CHECK((j >= 28) || (page[256] == 0xff));
                CHECK(is_good(page));
                CHECK((page[518] == 0x55) && (page[519] == 0x55));
                CHECK((page[520] == 0x84) == ((j % 16) == 0));
                CHECK((j % 16) || !memcmp(&page[520], "\x84\xa8\xac\xa0\xff\xff\xff\xff", 8));
            } else
                CHECK((page[0] == 0xff) && (page[512] == 0xff));
        }

        /* The start of the loader has the size of the boot image, and a sum
           over the first 256 bytes of 32 pages for the boot ROM. */
        for (int j = 0; j < 32; j++) {
            nand_load_page(nand, j, page);
            for (int k = 0; k < 256; k++)
                sum += page[k];
        }
        CHECK(sum == 0x55);
        nand_load_page(nand, 0, page);
        CHECK(!memcmp(page, &firmware[0x400], 4));
        CHECK((page[4] * 512) == 49152);
        /* The number is never 0, and another one for each chip. */
        id = get16(&page[5]);
        CHECK((id != 0) && (id != last_id));
        CHECK(page[7] == firmware[0x407]);
        last_id = id;
        CHECK(page[8] == sizes[i].field);

        /* The header, twice, with a table in which all units are good. */
        unit = block;
        nand_load_page(nand, 96, page);
        CHECK(!memcmp(page, "ANAND", 6));
        CHECK(is_good(page));
        CHECK(page[14] == 0xff);
        if (((nand_pages(nand) / unit) + 512) > (unit * 512))
            unit *= 2;
        units = nand_pages(nand) / unit;
        CHECK((units + 512) <= (unit * 512));
        CHECK(get16(&page[8]) == (96 / unit));
        CHECK(get16(&page[6]) == (units - (96 / unit)));
        CHECK(get32(&page[10]) == sizes[i].bytes);
        CHECK((sizes[i].sectors * 512) == sizes[i].bytes);
        nand_load_page(nand, 96 + unit, copy);
        CHECK(!memcmp(page, copy, sizeof(page)));
        nand_load_page(nand, 96 + 1 + ((units - 1) / 512), page);
        CHECK((page[511] == 0xff) && (page[518] == 0x55) && is_good(page));

        /* All units but those of the firmware have been erased once. */
        for (uint32_t j = 0; j < units; j++) {
            nand_load_page(nand, (j * unit) + 1, page);
            CHECK((get16(&page[524]) == 0x3c69) == (j >= (96 / unit)));
            CHECK((get32(&page[520]) == 1) == (j >= (96 / unit)));
        }

        /* The disk after the headers has a first unit, with a blank sector. */
        for (uint32_t j = 96 + (2 * unit); j < nand_pages(nand); j++) {
            nand_load_page(nand, j, page);
            if (j == (96 + (2 * unit)))
                CHECK(is_blank(page) && !memcmp(&page[520], "\0\0\xff\xff\0\0\xff\xff", 8));
            else if ((j % unit) == 1)
                CHECK(is_erased(page, 520) && !memcmp(&page[520], erase_mark, 8));
            else
                CHECK(is_erased(page, DOC_PAGE_SIZE));
        }
        finish();
    }

    /* The Millennium has all of the file, its boot code first. */
    CHECK(create(DOC_MILLENNIUM(8), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    CHECK(open_image(DOC_MILLENNIUM(8)));
    for (int j = 0; j < 96; j++) {
        nand_load_page(nand, j, page);
        CHECK(is_good(page) == (j < 68));
        if (j == 2) {
            CHECK(!memcmp(page, &firmware[0x400], 4));
            CHECK(((page[4] * 512) == 49152) && (page[8] == 0x14));
            CHECK(!memcmp(&page[10], &firmware[0x40a], 502));
        } else if (j < 68)
            CHECK(!memcmp(page, &firmware[j * 512], 512));
        else
            CHECK((page[0] == 0xff) && (page[518] == 0xff));
        CHECK((page[520] == 0x84) == ((j % 16) == 0));
    }
    nand_load_page(nand, 96, page);
    CHECK(!memcmp(page, "ANAND", 6));
    finish();

    /* Without a firmware it is erased. A chip that exists keeps what it has. */
    CHECK(create(DOC_2000(4), IMAGE, NULL) == DOC_IMAGE_OK);
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_EXISTS);
    check_erased();
    CHECK(path_mkdir(FOLDER) == 0);
    CHECK(create(DOC_2000(4), FOLDER, FIRMWARE) == DOC_IMAGE_ERR_EXISTS);
    CHECK(plat_dir_check(FOLDER));
    rmdir(FOLDER);

    /* Something is missing, or there is no such model. */
    CHECK((create(DOC_2000(4), "", NULL) == DOC_IMAGE_ERR_INVALID_PARAM) && (create(DOC_2000(4), NULL, NULL) == DOC_IMAGE_ERR_INVALID_PARAM));
    CHECK((create(1, IMAGE, NULL) == DOC_IMAGE_ERR_INVALID_PARAM) && (doc_image_create(NULL) == DOC_IMAGE_ERR_INVALID_PARAM));

    /* It is not the firmware's fault if there is no place for the file. */
    CHECK((create(DOC_2000(4), "no/such/directory.img", FIRMWARE) == DOC_IMAGE_ERR_IO) && (errno == ENOENT));

    /* Nor if there is no memory for it. */
    no_memory = 1;
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_IO);
    CHECK(!open_image(DOC_2000(4)));
    no_memory = 0;

    /* With one that is missing or something else, there is no chip. */
    CHECK(create(DOC_2000(4), IMAGE, "none.bin") == DOC_IMAGE_ERR_NO_FIRMWARE);
    CHECK(!open_image(DOC_2000(4)));
    firmware[0x2002] = 0x80; /* larger than the file */
    make_file(sizeof(firmware));
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
    firmware[0x2002] = 0;
    make_file(sizeof(firmware));
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
    firmware[0x2002] = 4;
    firmware[0x0402] = 0; /* no loader */
    make_file(sizeof(firmware));
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
    firmware[0x0402] = 0x55;
    make_file(sizeof(firmware));
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    remove(IMAGE);
    make_file(0x1fff);
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
    CHECK(!open_image(DOC_2000(4)));
    remove(FIRMWARE);
}

/* A file of TrueFFS 5 with two firmwares, the second for another kind. That has
   1 KB of boot code too, but 12 KB of loader, and a driver of 40 KB. */
#define LATE_SIZE 0xd400

static uint8_t late[LATE_SIZE];

static void
make_file_v5(uint32_t kind)
{
    static uint8_t file[0x18000];
    FILE          *fp = fopen(FIRMWARE, "wb");

    for (uint32_t i = 0; i < LATE_SIZE; i++)
        late[i] = (i * 11) ^ (i >> 8);
    memcpy(&late[0x0000], "\x55\xaa\x10\xeb", 4);
    memcpy(&late[0x0400], "\xeb\x34\x55\xaa\x18\x00\x00\x00\x00\x00\x05\x01", 12);
    memcpy(&late[0x3400], "\x55\xaa\x50\xe9", 4);
    memset(&late[0x3404], 0, 12);

    memset(file, 0xee, sizeof(file));
    memcpy(file, "OSAK5140\x00\x80\x01\x00\x02\x00\x00\x00", 16);
    memcpy(&file[16], "\x01\x00\x00\x00\x60\x00\x00\x00\x60\xa8\x00\x00\x60\x04\x00\x00\x60\x20\x00\x00", 20);
    memcpy(&file[36], "\x03\x00\x00\x00\x60\xa8\x00\x00\x60\x7c\x01\x00\x60\xac\x00\x00\x60\xdc\x00\x00", 20);
    file[36] = kind;
    memcpy(&file[0xa860], late, LATE_SIZE);
    fwrite(file, sizeof(file), 1, fp);
    fclose(fp);
}

/* The loader of version 4.2 has the address of the driver. On the DiskOnChip
   2000 it is another one, as the loader takes twice its size there. */
static void
test_driver_address(void)
{
    static const int models[2] = { DOC_2000(8), DOC_MILLENNIUM(8) };

    make_firmware();
    memcpy(&firmware[0x42b], "\x00\x20\x00\x00", 4);
    make_file(sizeof(firmware));
    for (int i = 0; i < 2; i++) {
        uint8_t page[DOC_PAGE_SIZE];
        uint8_t sum = 0;

        CHECK(create(models[i], IMAGE, FIRMWARE) == DOC_IMAGE_OK);
        CHECK(open_image(models[i]));
        nand_load_page(nand, i ? 2 : 0, page);
        CHECK(get32(&page[43]) == (i ? 0x2000 : 0x4000));
        for (int j = 0; j < 32; j++) {
            nand_load_page(nand, j, page);
            for (int k = 0; k < 256; k++)
                sum += page[k];
        }
        CHECK(i || (sum == 0x55));
        finish();
    }
}

/* What kind of chip an image is for, which has the same size for two of them. */
static int
get_asic(int id)
{
    doc_t           *doc = doc_open(doc_get_model(id), IMAGE);
    doc_image_info_t open;
    doc_image_info_t closed;

    CHECK(doc_image_probe(IMAGE, &open) == DOC_IMAGE_OK);
    CHECK(doc != NULL);
    doc_close(doc);
    CHECK((doc_image_probe(IMAGE, &closed) == DOC_IMAGE_OK) && (closed.asic == open.asic));

    return open.asic;
}

static void
test_asic(void)
{
    static const int models[2] = { DOC_2000(8), DOC_MILLENNIUM(8) };

    make_firmware();
    make_file(sizeof(firmware));
    for (int i = 0; i < 2; i++) {
        doc_image_info_t info;
        uint8_t          page[DOC_PAGE_SIZE];

        /* It is the same in either kind. */
        remove(IMAGE);
        CHECK(create(models[i], IMAGE, FIRMWARE) == DOC_IMAGE_OK);
        CHECK((get_asic(models[0]) == i) && (get_asic(models[1]) == i));
        CHECK(identify(IMAGE) == doc_get_model(models[i]));

        /* Without a firmware there is no telling, nor with some other one. */
        CHECK(open_image(models[i]));
        nand_load_page(nand, 0, page);
        page[i ? 300 : 3] ^= 0x01;
        CHECK(nand_store_page(nand, 0, page));
        nand_close(nand);
        CHECK(get_asic(models[i]) == -1);
        CHECK(open_image(models[i]));
        page[i ? 300 : 3] ^= 0x01;
        page[i ? 0 : 400] ^= 0x01;
        doc_calc_ecc(page, &page[512]);
        CHECK(nand_store_page(nand, 0, page));
        nand_close(nand);
        CHECK(get_asic(models[i]) == -1);
        CHECK((doc_image_probe(IMAGE, &info) == DOC_IMAGE_OK) && (info.num_models == 2));
    }
    remove(IMAGE);
    CHECK(create(DOC_2000(8), IMAGE, NULL) == DOC_IMAGE_OK);
    CHECK((get_asic(models[0]) == -1) && (get_asic(models[1]) == -1));
    CHECK(identify(IMAGE) == NULL);
    remove(IMAGE);

    /* The two kinds of 256 MB. */
    CHECK(create(DOC_2000(256), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    CHECK((get_asic(DOC_2000(256)) == DOC_ASIC_2000) && (get_asic(DOC_2000_LATE(256)) == DOC_ASIC_2000));
    CHECK(identify(IMAGE) == doc_get_model(DOC_2000(256)));
    remove(IMAGE);
    make_file_v5(3);
    CHECK(create(DOC_2000_LATE(256), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    CHECK((get_asic(DOC_2000(256)) == DOC_ASIC_2000_LATE) && (get_asic(DOC_2000_LATE(256)) == DOC_ASIC_2000_LATE));
    CHECK(identify(IMAGE) == doc_get_model(DOC_2000_LATE(256)));
    nand = NULL;
    remove(IMAGE);
    remove(FIRMWARE);
}

/* What model an image is of: its size is enough for all but two pairs. */
static void
test_identify(void)
{
    doc_image_info_t info;
    int              num = 0;
    int              one = 0;

    for (const doc_model_t *model = doc_models; model->name != NULL; model++) {
        int64_t            size      = (int64_t) model->size * 2048 * DOC_PAGE_SIZE;
        const doc_model_t *models[2] = { NULL, NULL };
        const doc_model_t *none[2];
        int                found = models_of_size(size, models);
        int                same  = 0;

        for (const doc_model_t *other = doc_models; other->name != NULL; other++)
            same += (other->size == model->size);
        CHECK((found == same) && (same <= 2));
        CHECK((models[0] == model) || (models[1] == model));
        CHECK((found == 1) || (models[0]->asic != models[1]->asic));
        CHECK((models_of_size(size - 1, none) == 0) && (models_of_size(size + DOC_PAGE_SIZE, none) == 0));
        num++;
        one += (found == 1);
    }
    CHECK((num == 25) && (one == 21));

    /* An erased one of a size of its own, also while it is in use. */
    make_firmware();
    make_file(sizeof(firmware));
    CHECK(create(DOC_2000(4), IMAGE, NULL) == DOC_IMAGE_OK);
    CHECK(identify(IMAGE) == doc_get_model(DOC_2000(4)));
    CHECK(open_image(DOC_2000(4)));
    CHECK(identify(IMAGE) == doc_get_model(DOC_2000(4)));
    CHECK(nand_open(&nand_part_4mb, 1, IMAGE) == NULL);
    nand_close(nand);
    remove(IMAGE);

    /* A firmware for another kind means that it is some model that is not in the list. */
    make_file_v5(3);
    CHECK(create(DOC_2000_LATE(192), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    CHECK(identify(IMAGE) == doc_get_model(DOC_2000_LATE(192)));
    CHECK(open_image(DOC_2000_LATE(192)));
    {
        uint8_t page[DOC_PAGE_SIZE];

        memset(page, 0xff, sizeof(page));
        memcpy(page, "\xeb\x2d\x55\xaa", 4);
        CHECK(nand_store_page(nand, 0, page));
    }
    nand_close(nand);
    nand = NULL;
    CHECK((doc_image_probe(IMAGE, &info) == DOC_IMAGE_OK) && (info.num_models == 0) && (info.asic == DOC_ASIC_2000));
    CHECK(info.size_bytes == ((int64_t) 192 * 2048 * DOC_PAGE_SIZE));
    remove(IMAGE);

    /* Another file, one with less than a page, none, and a folder. */
    CHECK((doc_image_probe(FIRMWARE, &info) == DOC_IMAGE_ERR_UNSUPPORTED) && (info.num_models == 0) && (info.asic == -1));
    make_firmware();
    make_file(DOC_PAGE_SIZE - 1);
    CHECK((doc_image_probe(FIRMWARE, &info) == DOC_IMAGE_ERR_IO) && (info.num_models == 0) && (info.asic == -1));
    CHECK((doc_image_probe(IMAGE, &info) == DOC_IMAGE_ERR_OPEN) && (info.num_models == 0) && (info.asic == -1));
    CHECK(path_mkdir(FOLDER) == 0);
    CHECK(doc_image_probe(FOLDER, &info) != DOC_IMAGE_OK);
    CHECK(doc_image_probe(FOLDER, &info) != DOC_IMAGE_ERR_OPEN);
    rmdir(FOLDER);
    CHECK((doc_image_probe("", &info) == DOC_IMAGE_ERR_INVALID_PARAM) && (doc_image_probe(NULL, &info) == DOC_IMAGE_ERR_INVALID_PARAM));
    CHECK(doc_image_probe(IMAGE, NULL) == DOC_IMAGE_ERR_INVALID_PARAM);
    remove(FIRMWARE);
}

/* A new chip does not get a firmware from before 1.23, and no file is made. */
static void
test_old_versions(void)
{
    static const int models[4] = { DOC_2000(4), DOC_2000(8), DOC_2000(288), DOC_MILLENNIUM(8) };

    for (int i = 0; i < 4; i++) {
        const doc_model_t *model = doc_get_model(models[i]);

        for (uint8_t minor = 21; minor <= 23; minor++) {
            make_firmware();
            firmware[0x40b] = minor;
            make_file(sizeof(firmware));
            CHECK(create(model->id, IMAGE, FIRMWARE) == ((minor < 23) ? DOC_IMAGE_ERR_OLD_FIRMWARE : DOC_IMAGE_OK));
            CHECK(plat_file_check(IMAGE) == (minor == 23));
            remove(IMAGE);
        }

        /* 1.05 and 1.10 have the loader at the start of the file. */
        make_firmware();
        memcpy(&firmware[0], "\xeb\x2d\x55\xaa\x10\x00\x00\x00\x00\x00\x01\x0a", 12);
        make_file(sizeof(firmware));
        CHECK(create(model->id, IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
        CHECK(!plat_file_check(IMAGE));
    }
    remove(FIRMWARE);
}

/* It is one mark for each block of the flash, here of 32 pages. */
static void
test_marks(void)
{
    make_firmware();
    CHECK(create(DOC_2000(16), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    CHECK(open_image(DOC_2000(16)));
    for (uint32_t i = 0; i < 96; i++) {
        uint8_t page[DOC_PAGE_SIZE];

        nand_load_page(nand, i, page);
        CHECK(is_erased(&page[520], 8) == ((i % 32) != 0));
    }
    finish();
    remove(FIRMWARE);
}

/* A file with more than one firmware, of which the first is for these models:
   as DFORMAT 5.1.4 leaves a chip. */
static void
test_version_5(void)
{
    static const struct {
        int      model;
        uint32_t area;
        uint32_t sectors; /* according to its header */
        uint8_t  memory;
        int      marks[10]; /* the numbers in the blocks of the area */
    } chips[] = {
        { DOC_2000(4),       128, 7840,   0x04, { 0, 1, 2, 3, 4, 5, 6, 0xffff, -1 } },
        { DOC_2000(8),       128, 15872,  0x07, { 0, 1, 2, 3, 4, 5, 6, 0xffff, -1 } },
        { DOC_2000(72),      128, 144256, 0x1c, { 0, 1, 2, 3, 4, 5, 6, 0xffff, -1 } },
        { DOC_2000(144),     128, 288768, 0x37, { 0, 1, 2, 0xffff, -1 }             },
        { DOC_MILLENNIUM(8), 96,  15904,  0x07, { 0, 1, 2, 3, 4, 0xffff, -1 }       }
    };
    static uint8_t file[60000];

    make_firmware();
    memcpy(&firmware[0x0400], "\xeb\x34\x55\xaa\x10\x00\x00\x00\x00\x00\x05\x01", 12);
    memcpy(&firmware[0x042b], "\x00\x20\x00\x00", 4);
    memcpy(&firmware[0x2000], "\x55\xaa\x44\xe9", 4); /* one module up to the end */
    memset(&firmware[0x2004], 0, 12);
    memset(file, 0xee, sizeof(file));
    memcpy(file, "OSAK5140\x60\xea\x00\x00\x02\x00\x00\x00", 16);
    memcpy(&file[16], "\x01\x00\x00\x00\x60\x00\x00\x00\x60\xa8\x00\x00\x60\x04\x00\x00\x60\x20\x00\x00", 20);
    memcpy(&file[96], firmware, sizeof(firmware));

    for (size_t i = 0; i < (sizeof(chips) / sizeof(chips[0])); i++) {
        const doc_model_t *model      = doc_get_model(chips[i].model);
        int                millennium = (model->asic == DOC_ASIC_MILLENNIUM);
        int                block      = model->part->block_pages;
        uint32_t           driver     = millennium ? 16 : 32;
        uint32_t           unit;
        uint8_t            page[DOC_PAGE_SIZE];
        uint8_t            sum = 0;
        FILE              *fp  = fopen(FIRMWARE, "wb");

        fwrite(file, sizeof(file), 1, fp);
        fclose(fp);
        CHECK(create(model->id, IMAGE, FIRMWARE) == DOC_IMAGE_OK);
        CHECK(open_image(chips[i].model));

        nand_load_page(nand, millennium ? 2 : 0, page);
        CHECK(!memcmp(page, &firmware[0x400], 5));
        CHECK((page[5] & 1) && (page[6] == 0));
        CHECK((page[7] == 0x0c) && (page[8] == 0x06));
        CHECK(!memcmp(&page[10], &firmware[0x40a], 246));
        for (int j = 0; j < 28; j++) {
            nand_load_page(nand, millennium ? (2 + (j / 2)) : j, page);
            for (int k = 0; k < 256; k++)
                sum += page[k + ((millennium && (j & 1)) ? 256 : 0)];
        }
        CHECK(sum == 0x55);

        /* The driver has a size too, and its sum stays the same. */
        nand_load_page(nand, driver, page);
        CHECK((page[0x0b] == chips[i].memory) && (page[0x0f] == (uint8_t) -chips[i].memory));
        CHECK(!memcmp(&page[0x10], &firmware[0x2010], 496));
        nand_load_page(nand, driver + 67, page);
        CHECK(!memcmp(page, &firmware[0xa600], 512) && is_good(page));
        nand_load_page(nand, driver + 68, page);
        CHECK(is_erased(page, 520));

        for (uint32_t j = 0; j < chips[i].area; j++) {
            char mark[13] = "\xff\xff\xff\xff\xff\xff\xff\xff";

            if ((j % block) == 0)
                snprintf(mark, sizeof(mark), "\x84\xa8\xac\xa0%04X", (unsigned int) chips[i].marks[j / block] & 0xffff);
            nand_load_page(nand, j, page);
            CHECK(!memcmp(&page[520], mark, 8));
        }
        CHECK(chips[i].marks[chips[i].area / block] == -1);

        nand_load_page(nand, chips[i].area, page);
        CHECK(!memcmp(page, "ANAND", 6));
        CHECK((get32(&page[10]) / 512) == chips[i].sectors);
        CHECK((page[14] == 0) && (page[15] == 0) && (page[511] == 0));
        unit = chips[i].area / get16(&page[8]);
        CHECK(get16(&page[6]) == ((nand_pages(nand) - chips[i].area) / unit));
        nand_load_page(nand, chips[i].area + (2 * unit), page);
        CHECK(is_blank(page) && !memcmp(&page[520], "\0\0\xff\xff\0\0\xff\xff", 8));
        finish();
    }

    /* The firmware for another kind, and places that are not in the file. */
    for (int i = 0; i < 3; i++) {
        static const uint8_t bytes[3][3] = {
            { 16, 0x02, 0x01 }, { 26, 0x01, 0x00 }, { 21, 0xa9, 0x00 }
        };
        FILE *fp = fopen(FIRMWARE, "wb");

        file[bytes[i][0]] = bytes[i][1];
        fwrite(file, sizeof(file), 1, fp);
        fclose(fp);
        CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
        file[bytes[i][0]] = bytes[i][2];
    }
    remove(FIRMWARE);
}

/* The larger models have other units. The numbers are from the headers that
   DFORMAT 4.2 and 5.1.4 write, and for 160 to 288 MB from the table in the data
   sheet. */
static void
test_large(void)
{
    static const struct {
        int      model;
        uint16_t version;
        uint32_t unit; /* in sectors */
        uint32_t units; /* without those of the firmware */
        uint32_t first;
        uint32_t size;
    } chips[] = {
        { DOC_2000(144), 0x0402, 32, 9213,  3, 288832 },
        { DOC_2000(160), 0x0402, 32, 10237, 3, 320960 },
        { DOC_2000(224), 0x0402, 64, 7166,  2, 449280 },
        { DOC_2000(256), 0x0402, 64, 8190,  2, 513536 },
        { DOC_2000(256), 0x0501, 64, 8190,  2, 513472 },
        { DOC_2000(288), 0x0402, 64, 9214,  2, 577728 }
    };
    uint8_t          page[DOC_PAGE_SIZE];

    for (size_t i = 0; i < (sizeof(chips) / sizeof(chips[0])); i++) {
        const doc_model_t *model = doc_get_model(chips[i].model);
        doc_firmware_t     fw    = { .version = chips[i].version };
        nand_t             array = { .part = model->part, .chips = model->chips };
        doc_layout_t       layout;

        get_layout(&array, &fw, get_area(&fw, model->asic), &layout);
        CHECK(layout.unit_pages == chips[i].unit);
        CHECK((layout.units - layout.first) == chips[i].units);
        CHECK(layout.first == chips[i].first);
        CHECK((layout.data_units * layout.unit_pages) == chips[i].size);
    }

    make_firmware();
    CHECK(create(DOC_2000_LATE(256), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_OLD_FIRMWARE);

    CHECK(create(DOC_2000(224), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    CHECK(open_image(DOC_2000(224)));
    /* The firmware has two units, so 64 KB and four blocks. */
    nand_load_page(nand, 0, page);
    CHECK((page[4] == 128) && (page[8] == 0x5c));
    for (int i = 0; i < 128; i++) {
        nand_load_page(nand, i, page);
        CHECK((page[520] == 0x84) == ((i % 32) == 0));
    }
    nand_load_page(nand, 128, page);
    CHECK(!memcmp(page, "ANAND", 6) && (page[14] == 0xff));
    nand_load_page(nand, 128 + 64, page);
    CHECK(!memcmp(page, "ANAND", 6));
    finish();
    remove(FIRMWARE);
}

static uint8_t
parity(uint32_t val)
{
    uint8_t ret = 0;

    for (; val != 0; val >>= 1)
        ret ^= val & 1;

    return ret;
}

/* The later DiskOnChip 2000. The numbers are those that DFORMAT 5.1.4 writes. */
static void
test_inftl(void)
{
    static const struct {
        int      model;
        uint32_t floors;
        uint32_t shift; /* blocks in a unit */
        uint32_t data_units;
        uint32_t quick;
        uint32_t first;
        uint32_t last;
        uint32_t table;  /* the block with that of the first floor */
        uint32_t blocks; /* on a floor */
        uint8_t  memory;
    } chips[] = {
        { DOC_2000_LATE(192), 1, 0, 12032, 6, 9,  12287, 12287, 12288, 0x49 },
        { DOC_2000_LATE(256), 1, 0, 16045, 6, 10, 16383, 16383, 16384, 0x61 },
        { DOC_2000_LATE(384), 1, 0, 24072, 6, 11, 24575, 24574, 24576, 0x91 },
        { DOC_2000_LATE(576), 3, 1, 18054, 4, 6,  18431, 12287, 12288, 0x6d },
        { DOC_2000_LATE(768), 2, 1, 24075, 4, 7,  24575, 24574, 24576, 0x91 }
    };

    make_firmware();
    for (size_t i = 0; i < (sizeof(chips) / sizeof(chips[0])); i++) {
        const doc_model_t *model = doc_get_model(chips[i].model);
        uint32_t           unit  = 32 << chips[i].shift;
        uint32_t           floor = chips[i].blocks * 32;
        uint8_t            page[DOC_PAGE_SIZE];
        uint8_t            sum = 0;
        uint32_t           start;
        uint32_t           used = 0;

        make_file_v5(3);
        CHECK((uint32_t) (model->chips / doc_floor_chips(model)) == chips[i].floors);
        CHECK(create(model->id, IMAGE, FIRMWARE) == DOC_IMAGE_OK);
        CHECK(open_image(chips[i].model));
        CHECK(nand_pages(nand) == (floor * chips[i].floors));

        /* Two copies of each half of the boot code, and nothing else in there. */
        for (uint32_t j = 0; j < unit; j++) {
            nand_load_page(nand, j, page);
            if (j < 4)
                CHECK(!memcmp(page, &late[(j / 2) * 512], 512) && is_good(page) && (page[518] == 0x55) && is_erased(&page[520], 8));
            else
                CHECK(is_erased(page, DOC_PAGE_SIZE));
        }

        /* The loader and the driver, one after the other in four blocks. */
        start = 2 * unit;
        for (uint32_t j = 0; j < 128; j++) {
            const uint8_t *data     = &late[(j < 104) ? (0x400 + (j * 512)) : 0];
            char           mark[13] = "\xff\xff\xff\xff\xff\xff\xff\xff";

            nand_load_page(nand, start + j, page);
            for (int k = 0; (j < 24) && (k < 512); k++)
                sum += page[k];
            if (j == 0) {
                CHECK(!memcmp(page, data, 5) && !memcmp(&page[10], &data[10], 502));
                CHECK((page[5] & 1) && (page[6] == 0) && (page[7] == 0x0c) && (page[8] == 0x06));
            } else if (j == 24) {
                CHECK(!memcmp(page, data, 11) && !memcmp(&page[16], &data[16], 496));
                CHECK((page[0x0b] == chips[i].memory) && (page[0x0f] == (uint8_t) -chips[i].memory));
            } else if (j < 104)
                CHECK(!memcmp(page, data, 512));
            else
                CHECK(is_erased(page, 520));
            CHECK((j >= 104) || (is_good(page) && (page[518] == 0x55) && (page[519] == 0x55)));
            if ((j % 32) == 0)
                snprintf(mark, sizeof(mark), "\x84\xa8\xac\xa0%04X", (j == 96) ? 0xffff : (unsigned int) (j / 32));
            CHECK(!memcmp(&page[520], mark, 8));
        }
        CHECK(sum == 0x55);

        /* What is for a quick mount stays free. */
        for (uint32_t j = chips[i].quick * unit; j < (chips[i].first * unit); j++) {
            nand_load_page(nand, j, page);
            CHECK(is_erased(page, DOC_PAGE_SIZE));
        }

        for (uint32_t j = 0; j < chips[i].floors; j++) {
            uint32_t header[2 * 7];
            uint32_t expect[2 * 7] = { chips[i].quick - 2, 2, chips[i].quick - 1, 0x20000000, 0, 2, 0,
                                       chips[i].data_units, chips[i].first, chips[i].last, 0xc0000000, 2, chips[i].quick, 0 };

            /* The header, twice. Those of the other floors have less in them. */
            if (j > 0)
                expect[1] = expect[2] = expect[5] = expect[8] = expect[12] = 0;
            if ((j > 0) && (j < (chips[i].floors - 1)))
                expect[9] = 0;
            for (uint32_t k = 0; k < 16; k += 8) {
                nand_load_page(nand, (j ? (j * floor) : unit) + k, page);
                CHECK(!memcmp(page, "BNAND\0\xff\xff\xff\xff\xff\xff\x01\0\0\0\x01\0\0", 20));
                CHECK((get32(&page[20]) == chips[i].shift) && !memcmp(&page[24], "\x01\0\0\0" "5140" "\x62\0\0", 12));
                for (int m = 0; m < 14; m++)
                    header[m] = get32(&page[36 + (m * 4)]);
                CHECK(!memcmp(header, expect, sizeof(header)));
                for (int m = 92; m < 512; m++)
                    CHECK(page[m] == 0);
                CHECK(is_good(page) && (page[518] == 0x55) && is_erased(&page[520], 8));
            }
            nand_load_page(nand, (j ? (j * floor) : unit) + 2, page);
            CHECK(is_erased(page, 520) && !memcmp(&page[520], erase_mark, 8));

            /* The table of blocks. */
            for (uint32_t k = 0; k < chips[i].blocks; k++) {
                if ((k % 512) == 0) {
                    nand_load_page(nand, (((j * chips[i].blocks) + chips[i].table) * 32) + (k / 512), page);
                    CHECK(is_good(page) && (page[518] == 0x55));
                    CHECK(k ? is_erased(&page[520], 8) : !memcmp(&page[520], "MSYS_BBT", 8));
                }
                CHECK(page[k % 512] == (((k >= chips[i].table) || ((j == 0) && (k == 0))) ? 0x01 : 0xff));
            }
            nand_load_page(nand, (((j * chips[i].blocks) + chips[i].table) * 32) + (chips[i].blocks / 512), page);
            CHECK(((chips[i].blocks / 512) == 32) || is_erased(page, DOC_PAGE_SIZE));
        }

        /* All other units have been erased once. Only the first is one of the disk,
           with its number twice and a blank sector. */
        for (uint32_t j = chips[i].first; j <= chips[i].last; j++) {
            uint32_t num = j - chips[i].first;
            uint8_t  head[DOC_PAGE_SIZE];
            uint8_t  copy[DOC_PAGE_SIZE];

            nand_load_page(nand, (j * unit) + 2, page);
            CHECK(!memcmp(&page[520], erase_mark, 8) == ((((j * unit) % floor) / 32) < (chips[i].table & ~(uint32_t) ((1 << chips[i].shift) - 1))));
            nand_load_page(nand, j * unit, head);
            nand_load_page(nand, (j * unit) + 4, copy);
            if (is_erased(&head[520], 8) || !memcmp(&head[520], "MSYS_BBT", 8))
                continue;
            CHECK(num == used++);
            CHECK((get16(&head[520]) == num) && (get16(&head[522]) == 0xffff));
            CHECK((head[524] == 1) && (head[525] == 1) && (head[527] == 0xaa));
            CHECK(head[526] == (0x03 | (parity(num) << 3)));
            CHECK((copy[520] == head[526]) && (copy[521] == 1) && (copy[526] == 1) && (copy[527] == 0));
            CHECK((get16(&copy[522]) == 0xffff) && (get16(&copy[524]) == num));
        }

        CHECK(used == 1);
        nand_load_page(nand, chips[i].first * unit, page);
        CHECK(is_blank(page));
        for (uint32_t j = 1; j < unit; j++) {
            nand_load_page(nand, (chips[i].first * unit) + j, page);
            CHECK(is_erased(page, 520) && (is_erased(&page[520], 8) == ((j != 2) && (j != 4))));
        }
        finish();
    }

    /* The file must have the firmware for this kind, and one of its own. */
    make_file_v5(2);
    CHECK(create(DOC_2000_LATE(192), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
    make_firmware();
    firmware[0x40a] = 5;
    make_file(sizeof(firmware));
    CHECK(create(DOC_2000_LATE(192), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
    CHECK(create(DOC_2000(4), IMAGE, FIRMWARE) == DOC_IMAGE_OK);
    remove(IMAGE);
    remove(FIRMWARE);
}

/* A firmware file that says its driver is where it cannot be: all of it is at the
   end of the file, so that copying more than there is would go past it. */
static void
test_driver_place(void)
{
    static const struct {
        uint32_t kind;
        uint32_t driver; /* from the start of the part */
    } files[] = {
        { 1, 0x400 }, { 1, 0x600 }, { 1, 0x2200 }, { 3, 0x400 }, { 3, 0x401 }, { 3, 0x5ff }
    };

    for (size_t i = 0; i < (sizeof(files) / sizeof(files[0])); i++) {
        static uint8_t file[0x4000];
        uint32_t       start = sizeof(file) - files[i].driver - 512;
        FILE          *fp    = fopen(FIRMWARE, "wb");

        memset(file, 0, sizeof(file));
        memcpy(file, "OSAK5140\x00\x40\x00\x00\x01\x00\x00\x00", 16);
        put32(&file[16], files[i].kind);
        put32(&file[20], start);
        put32(&file[24], sizeof(file));
        put32(&file[28], start + 0x400);
        put32(&file[32], start + files[i].driver);
        memcpy(&file[start], "\x55\xaa\x10\xeb", 4);
        memcpy(&file[start + 0x400], "\xeb\x34\x55\xaa\x18\x00\x00\x00\x00\x00\x05\x01", 12);
        memcpy(&file[start + files[i].driver], "\x55\xaa\x01\xe9", 4);
        fwrite(file, sizeof(file), 1, fp);
        fclose(fp);

        CHECK(create((files[i].kind == 1) ? DOC_2000(4) : DOC_2000_LATE(192), IMAGE, FIRMWARE) == DOC_IMAGE_ERR_BAD_FIRMWARE);
        CHECK(fopen(IMAGE, "rb") == NULL);
        remove(IMAGE);
    }
    remove(FIRMWARE);
}

/* The list of firmware: short names to be saved in settings, files that
   doc_image_create() can read whole, and what a choice can be made by. */
static void
test_list(void)
{
    const doc_firmware_info_t *list = doc_firmwares;
    int                        num;

    for (num = 0; list[num].name != NULL; num++) {
        const doc_firmware_info_t *fw = &list[num];
        char                       text[80];
        const char                *patch = (fw->version == DOC_VERSION(5, 1)) ? ".4" : "";
        const char                *cpu   = (fw->cpu == DOC_CPU_386) ? "386" : "8086";

        CHECK((fw->size > 0) && (fw->size <= FW_MAX_SIZE));
        CHECK(doc_get_firmware(fw->internal_name) == fw);
        snprintf(text, sizeof(text), "[%s] M-Systems %i.%i%s%s", (fw->cpu == DOC_CPU_386) ? "i386" : "8086", fw->version >> 8,
                 fw->version & 0xff, patch, fw->phoenix ? " (Phoenix)" : "");
        CHECK(!strcmp(fw->name, text));
        snprintf(text, sizeof(text), "doc2000_v%i.%i%s_%s%s.bin", fw->version >> 8, fw->version & 0xff, patch, cpu, fw->phoenix ? "p" : "");
        CHECK(!strcmp(fw->file, text));
        /* The ones for any processor are first, then the others that are not for Phoenix, then the oldest. */
        if (num > 0) {
            const doc_firmware_info_t *prev = &list[num - 1];

            if (fw->cpu != prev->cpu)
                CHECK((prev->cpu == DOC_CPU_8086) && (fw->cpu == DOC_CPU_386));
            else
                CHECK((fw->phoenix > prev->phoenix) || ((fw->phoenix == prev->phoenix) && (fw->version > prev->version)));
        }
        for (int j = 0; j < num; j++)
            CHECK(strcmp(fw->internal_name, list[j].internal_name) && strcmp(fw->file, list[j].file));
    }
    CHECK(num == 10);
    CHECK(!strcmp(list[0].internal_name, "v123_8086") && !strcmp(list[4].internal_name, "v123_386"));
    CHECK(doc_get_firmware("none") == NULL);
}

/* The first version for each model follows from its controller. */
static void
test_oldest(void)
{
    static const int large[5] = { DOC_2000_LATE(192), DOC_2000_LATE(256), DOC_2000_LATE(384), DOC_2000_LATE(576), DOC_2000_LATE(768) };
    int              num      = 0;

    for (const doc_model_t *model = doc_models; model->name != NULL; model++) {
        uint16_t oldest = (model->asic == DOC_ASIC_2000_LATE) ? DOC_VERSION(5, 1) : DOC_VERSION(1, 23);

        CHECK(doc_takes_version(model, oldest) && !doc_takes_version(model, oldest - 1));
        CHECK(doc_takes_version(model, DOC_VERSION(5, 1)));
        if (!doc_takes_version(model, DOC_VERSION(4, 2)))
            CHECK((num < 5) && (model->id == large[num++]));
    }
    CHECK(num == 5);
}

int
main(void)
{
    remove(IMAGE);
    test_driver_place();
    test_list();
    test_oldest();
    test_new();
    test_driver_address();
    test_asic();
    test_identify();
    test_old_versions();
    test_marks();
    test_version_5();
    test_large();
    test_inftl();

    printf("%d failures\n", failures);
    return failures != 0;
}
