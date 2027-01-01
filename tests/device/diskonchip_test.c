/* Tests for the DiskOnChip's controller. The drivers and the timers are
 * included directly. The accesses are those of M-Systems' and Linux's drivers. */
#include <ctype.h>
#include "../../src/device/flash_nand.c"
#include "../../src/disk/hdd_file_io.c"
#include "../../src/device/diskonchip.c"
#include "../../src/timer.c"

#define IMAGE "diskonchip_test.img"
#define ROM   "diskonchip_test.rom" /* in place of DOC_BOOT_ROM_FILE */
#define MHZ   25

/* Registers, as offsets in the window. */
#define ID      0x1000
#define NOP     0x1020
#define STATUS  0x1001
#define CONTROL 0x1002
#define FLOOR   0x1003
#define FLASH   0x1004
#define SELECT  0x1005
#define ECCCONF 0x1006
#define ECCSTAT 0x1007
#define ECCCODE 0x1010
#define ALIAS   0x101b
#define LAST    0x101f
#define LOAD    0x103f

CPU_DEFINE_TEST_STUB();
uint64_t    tsc;
int         cpu_use_dynarec;
vga_window_t vga_window;

static int        failures;
static pc_timer_t idle; /* The emulator always has a timer running. */
static doc_t     *doc;
static uint32_t   io; /* The window to the flash. */

#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                  \
        }                                                                \
    } while (0)

/* clang-format off */
void video_record_tsc_changed(UNUSED(uint64_t new_tsc)) { }
void fatal(const char *fmt, ...) { puts(fmt); abort(); }
void pclog(UNUSED(const char *fmt), ...) { }
void rivatimer_init(void) { }
void update_tsc(void) { }
void update_tsc_write(UNUSED(uint64_t new_tsc)) { }
FILE *rom_fopen(const char *path, char *mode) { return fopen(!strcmp(path, DOC_BOOT_ROM_FILE) ? ROM : path, mode); }
int plat_file_check(const char *path) { FILE *fp = fopen(path, "rb"); if (fp != NULL) fclose(fp); return fp != NULL; }
FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
void plat_remove(char *path) { remove(path); }
/* clang-format on */

static void
idle_poll(UNUSED(void *priv))
{
    timer_set_delay_u64(&idle, 1000000 * TIMER_USEC);
}

static void
wait_ready(void)
{
    int polls = 0;

    while (!(doc_read(doc, FLASH) & 0x80) && (polls++ < 10000)) {
        tsc += MHZ;
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
            timer_process();
    }
    CHECK(polls < 10000);
}

static void
set_mode(uint8_t val)
{
    doc_write(doc, CONTROL, val);
    doc_write(doc, CONTROL, val);
}

/* Stands for the contents of the ROM: the signature, and any other values. */
static uint8_t
boot_rom_byte(int num)
{
    return (num == 0) ? 0x55 : ((num == 1) ? 0xaa : ((num == 2) ? 0x10 : (0x40 + num)));
}

static void
make_boot_rom(int size)
{
    uint8_t data[BOOT_ROM_SIZE + 1];
    FILE   *fp = fopen(ROM, "wb");

    for (int i = 0; i <= BOOT_ROM_SIZE; i++)
        data[i] = boot_rom_byte(i);
    CHECK((fp != NULL) && (fwrite(data, 1, size, fp) == (size_t) size));
    if (fp != NULL)
        fclose(fp);
}

static void
start(int id)
{
    const doc_model_t *model = doc_get_model(id);

    remove(IMAGE);
    CHECK(model != NULL);
    CHECK(nand_make(model->part, model->chips, IMAGE, NULL, NULL));
    doc = doc_open(model, IMAGE);
    CHECK(doc != NULL);
    io = (model->asic == DOC_ASIC_2000) ? 0x1800 : 0x0800;
}

static void
finish(void)
{
    doc_close(doc);
    doc = NULL;
    remove(IMAGE);
}

static void
flash_command(uint8_t val)
{
    doc_write(doc, FLASH, 0x1b);
    doc_write(doc, io, val);
    doc_write(doc, FLASH, 0x19);
}

static void
flash_address(int column, uint32_t page)
{
    doc_write(doc, FLASH, 0x1d);
    if (column >= 0)
        doc_write(doc, io, column);
    doc_write(doc, io, page);
    doc_write(doc, io, page >> 8);
    doc_write(doc, FLASH, 0x19);
}

/* The bits that a driver sets for the data of a page: FLASH_IO and FLASH_ECC. */
static uint8_t data_bits = 0x30;

/* Writes a page with its code, as the drivers do. */
static void
write_page(uint32_t page, const uint8_t *data, uint8_t *code)
{
    doc_write(doc, FLASH, 0x11); /* not protected */
    doc_write(doc, FLASH, 0x13);
    doc_write(doc, io, NAND_CMD_READ0);
    doc_write(doc, io, NAND_CMD_SEQIN);
    doc_write(doc, FLASH, 0x15);
    doc_write(doc, io, 0);
    doc_write(doc, io, page);
    doc_write(doc, io, page >> 8);
    doc_write(doc, FLASH, 0x11);

    doc_write(doc, ECCCONF, 0x00);
    doc_write(doc, ECCCONF, 0x2a);
    doc_write(doc, FLASH, 0x01 | data_bits);
    for (int i = 0; i < 512; i++)
        doc_write(doc, io + (i & 0x1ff), data[i]);
    doc_write(doc, FLASH, 0x21); /* the flash does not get these */
    for (int i = 0; i < 3; i++)
        doc_write(doc, (io == 0x1800) ? io : NOP, 0);
    doc_write(doc, FLASH, 0x11);
    for (int i = 0; i < 6; i++)
        code[i] = doc_read(doc, ECCCODE + i);
    doc_write(doc, ECCCONF, 0x02);
    for (int i = 0; i < 6; i++)
        doc_write(doc, io, code[i]);
    doc_write(doc, io, 0x55);
    doc_write(doc, io, 0x55);

    doc_write(doc, FLASH, 0x13);
    doc_write(doc, io, NAND_CMD_PROGRAM);
    doc_write(doc, FLASH, 0x11);
    wait_ready();
}

/* Reads a page and returns the status of the code, as the drivers take it. */
static uint8_t
read_page(uint32_t page, uint8_t *data, uint8_t *code)
{
    uint8_t ret = 0;

    flash_command(NAND_CMD_READ0);
    flash_address(0, page);
    wait_ready();
    doc_write(doc, ECCCONF, 0x00);
    doc_write(doc, ECCCONF, 0x0a);
    doc_write(doc, FLASH, 0x09 | data_bits);
    for (int i = 0; i < 512; i++)
        data[i] = doc_read(doc, io);
    for (int i = 0; i < 6; i++)
        code[i] = doc_read(doc, io);
    for (int i = 0; i < 3; i++)
        ret = doc_read(doc, (io == 0x1800) ? ECCSTAT : ECCCONF);
    doc_write(doc, FLASH, 0x19);
    doc_write(doc, ECCCONF, 0x02);

    return ret;
}

static void
test_models(void)
{
    int num = 0;

    for (int i = 0; doc_models[i].name != NULL; i++) {
        const doc_model_t *model = &doc_models[i];
        char               text[64];

        /* The name, the numbers, the capacity and the flash chips agree. */
        snprintf(text, sizeof(text), "DiskOnChip %s, %i MB (%s)", (model->asic == DOC_ASIC_MILLENNIUM) ? "Millennium" : "2000",
                 model->size, model->part_number);
        CHECK(!strcmp(model->name, text));
        snprintf(text, sizeof(text), "%.6s_%s", model->part_number, &model->part_number[7]);
        for (char *c = text; *c != '\0'; c++)
            *c = (char) tolower(*c);
        CHECK(!strcmp(model->internal_name, text));
        CHECK((model->part_number[6] == '-') && (model->part_number[7] == 'D') && (atoi(&model->part_number[8]) == model->size));
        CHECK(((model->id >> 12) == model->asic) && ((model->id & 0x7ff) == model->size));
        CHECK(((uint32_t) model->chips * model->part->pages) == ((uint32_t) model->size * 2048));
        CHECK((model->part->page_data == DOC_PAGE_DATA) && (model->part->page_oob == DOC_PAGE_OOB));
        CHECK(doc_get_model(model->id) == model);
        /* MD2200 to MD2203 and MD2800 are DIPs. */
        CHECK((model->package == DOC_PACKAGE_DIP) == (!strncmp(model->part_number, "MD220", 5) || !strncmp(model->part_number, "MD280", 5)));
        CHECK((model->chips >= 1) && (model->chips <= (FLOORS * doc_floor_chips(model))));
        for (int j = 0; j < i; j++) {
            CHECK(model->id != doc_models[j].id);
            CHECK(strcmp(model->part_number, doc_models[j].part_number));
            CHECK((model->size >= doc_models[j].size) || (model->asic == DOC_ASIC_MILLENNIUM));
        }
        num++;
    }
    CHECK(num == 25);
    CHECK((doc_get_model(0) == NULL) && (doc_get_model(DOC_2000(1024)) == NULL) && (doc_get_model(DOC_2000_LATE(8)) == NULL));
    /* The two of 256 MB. */
    CHECK(!strcmp(doc_get_model(DOC_2000_LATE(256))->part_number, "MD2202-D256") && (doc_get_model(DOC_2000_LATE(256))->chips == 2));
    CHECK(!strcmp(doc_get_model(DOC_2000(256))->part_number, "MD2203-D256") && (doc_get_model(DOC_2000(256))->chips == 8));
}

/* Which models have the later controller: M-Systems' list of those with INFTL. */
static void
test_boot_rom(void)
{
    uint8_t rom[BOOT_ROM_SIZE];
    int     num[3] = { 0, 0, 0 };

    for (const doc_model_t *model = doc_models; model->name != NULL; model++) {
        int low  = !strncmp(model->part_number, "MD2202", 6);
        int high = !strncmp(model->part_number, "MD2203", 6);
        int late = (low && (model->size >= 192)) || (high && (model->size >= 384));

        num[model->asic]++;
        CHECK((model->asic == DOC_ASIC_2000_LATE) == late);
        CHECK((model->boot == DOC_BOOT_MASK_ROM) == (model->asic == DOC_ASIC_2000));
        CHECK(doc_has_boot_code(model));
    }
    CHECK((num[DOC_ASIC_2000] == 19) && (num[DOC_ASIC_MILLENNIUM] == 1) && (num[DOC_ASIC_2000_LATE] == 5));

    CHECK(doc_get_boot_rom(doc_get_model(DOC_2000(288)), rom) && (rom[62] == boot_rom_byte(62)));

    /* Without the file, or with something else in its place, there is no chip. The
       image does not matter for that, and stays. */
    start(DOC_2000(4));
    doc_close(doc);
    for (int i = 0; i < 3; i++) {
        FILE *fp;

        remove(ROM);
        if (i == 1)
            make_boot_rom(BOOT_ROM_SIZE - 1);
        else if (i == 2) {
            make_boot_rom(BOOT_ROM_SIZE);
            fp = fopen(ROM, "r+b");
            CHECK((fp != NULL) && (fputc(0x00, fp) == 0));
            if (fp != NULL)
                fclose(fp);
        }
        CHECK(!doc_has_boot_code(doc_get_model(DOC_2000(4))));
        CHECK(doc_open(doc_get_model(DOC_2000(4)), IMAGE) == NULL);
        CHECK(doc_has_boot_code(doc_get_model(DOC_2000_LATE(576))) && doc_has_boot_code(doc_get_model(DOC_MILLENNIUM(8))));
    }
    make_boot_rom(BOOT_ROM_SIZE);
    doc = doc_open(doc_get_model(DOC_2000(4)), IMAGE);
    CHECK(doc != NULL);
    finish();
}

static void
test_modes(void)
{
    start(DOC_2000(4));

    /* After power on, the ROM, and nothing else.
       Its two parts of 64 bytes are repeated in their sections. */
    for (int i = 0; i < 0x2000; i++) {
        uint8_t val = doc_read(doc, i);

        if (i < 0x1000)
            CHECK(val == boot_rom_byte(((i >> 11) * 64) + (i & 63)));
        else
            CHECK(val == 0x00);
    }
    CHECK((doc_read(doc, 0) == 0x55) && (doc_read(doc, 1) == 0xaa) && (doc_read(doc, 2) == 0x10));

    /* Writes do nothing, but for one value twice to the control register. */
    doc_write(doc, 0x0000, 0x85);
    doc_write(doc, FLOOR, 2);
    doc_write(doc, CONTROL, 0x85);
    CHECK(doc_read(doc, ID) == 0x00);
    doc_write(doc, CONTROL, 0x84);
    CHECK(doc_read(doc, ID) == 0x00);
    doc_write(doc, CONTROL, 0x84);
    doc_write(doc, CONTROL, 0x85);
    CHECK(doc_read(doc, ID) == 0x00);
    doc_write(doc, FLOOR, 2);
    doc_write(doc, CONTROL, 0x85);
    CHECK(doc_read(doc, ID) == 0x00);
    set_mode(0x81); /* not enabled */
    CHECK(doc_read(doc, ID) == 0x00);
    set_mode(0x85);
    CHECK(doc_read(doc, ID) == 0x20);
    CHECK(doc_read(doc, STATUS) != 0);
    CHECK(doc_read(doc, FLOOR) == 0);

    /* The code stays readable, in case it is what is running. */
    CHECK(doc_read(doc, 0x0002) == 0x10);
    CHECK(doc_read(doc, 0x0840) == boot_rom_byte(64));

    /* Back, which clears the registers. */
    doc_write(doc, FLOOR, 1);
    doc_write(doc, SELECT, 3);
    doc_write(doc, ALIAS, 0x5a);
    doc_write(doc, ECCCONF, 0x0a);
    CHECK(doc_read(doc, FLOOR) == 1);
    CHECK(doc_read(doc, SELECT) == 3);
    CHECK(doc_read(doc, ALIAS) == 0x5a);
    CHECK(doc_read(doc, ECCCONF) == 0x0a);
    set_mode(0x84);
    CHECK(doc_read(doc, ID) == 0x00);
    set_mode(0x85);
    CHECK(doc_read(doc, FLOOR) == 0);
    CHECK(doc_read(doc, SELECT) == 0);
    CHECK(doc_read(doc, ALIAS) == 0);
    CHECK(doc_read(doc, ECCCONF) == 0);

    /* The windows of 16 KB and more that a board can give it repeat. */
    CHECK(doc_read(doc, 0x2000 + ID) == 0x20);
    CHECK(doc_read(doc, 0xd6000 + ID) == 0x20);
    CHECK(doc_read(doc, 0xd6002) == 0x10);

    /* A mode that there is not. */
    set_mode(0x87);
    CHECK(doc_read(doc, ID) == 0x20);

    /* A BIOS that looks for the signature finds the ROM. */
    CHECK(doc_read(doc, 1) == 0xaa);
    CHECK(doc_read(doc, ID) == 0x20);
    CHECK(doc_read(doc, 0) == 0x55);
    CHECK(doc_read(doc, 2) == 0x10);
    CHECK(doc_read(doc, 1) == 0xaa);
    CHECK(doc_read(doc, ID) == 0x20);
    CHECK(doc_read(doc, 0) == 0x55);
    CHECK(doc_read(doc, 1) == 0xaa);
    CHECK(doc_read(doc, ID) == 0x00);

    /* And so does one after a reset. */
    set_mode(0x85);
    doc_reset(doc);
    CHECK(doc_read(doc, ID) == 0x00);
    finish();
}

static void
test_ecc(void)
{
    /* The first is in Linux's driver. The others come from a long division
       of the polynomials that shares nothing with the emulation. */
    static const uint8_t erased[6]  = { 0x4b, 0x00, 0xe2, 0x0e, 0x93, 0xf7 };
    static const uint8_t one_bit[6] = { 0x37, 0x01, 0x7c, 0x1e, 0xb3, 0x9e };
    static const uint8_t ramp[6]    = { 0x44, 0x00, 0x7e, 0xe5, 0x70, 0x66 };
    uint8_t              data[512];
    uint8_t              back[512];
    uint8_t              code[6];
    uint8_t              calc[6];
    uint8_t              page[DOC_PAGE_SIZE];

    memset(data, 0xff, sizeof(data));
    doc_calc_ecc(data, code);
    CHECK(!memcmp(code, erased, 6));
    data[0] = 0xfe;
    doc_calc_ecc(data, code);
    CHECK(!memcmp(code, one_bit, 6));

    /* Each part of the remainder counts. */
    for (int i = 0; i < 5; i++) {
        doc_ecc_t ecc = { 0 };

        CHECK(!ecc_error(&ecc));
        if (i < 4)
            ecc.reg[i] = 0x200;
        else
            ecc.parity = 0x01;
        CHECK(ecc_error(&ecc));
    }

    for (int asic = 0; asic < 2; asic++) {
        start(asic ? DOC_MILLENNIUM(8) : DOC_2000(4));
        set_mode(0x85);

        /* An erased page has no code, which is an error. */
        CHECK((read_page(3, back, code) & 0x80) == 0x80);

        for (int i = 0; i < 512; i++)
            data[i] = (i * 7) ^ (i >> 3);
        data[0] ^= asic; /* once with an odd number of bits */
        write_page(3, data, code);
        CHECK(!memcmp(code, ramp, 6) == !asic);
        CHECK(code[1] == asic);
        doc_calc_ecc(data, calc);
        CHECK(!memcmp(code, calc, 6));
        CHECK(nand_load_page(doc->nand, 3, page));
        CHECK(!memcmp(page, data, 512));
        CHECK(!memcmp(&page[512], code, 6));
        CHECK((page[518] == 0x55) && (page[519] == 0x55) && (page[520] == 0xff));

        memset(calc, 0, sizeof(calc));
        CHECK((read_page(3, back, calc) & 0x80) == 0x00);
        CHECK(!memcmp(back, data, 512));
        CHECK(!memcmp(calc, code, 6));
        CHECK(doc_page_is_good(page));

        /* Any wrong bit shows, in the data and in the code. */
        for (int i = 0; i < (518 * 8); i += 5) {
            page[i / 8] ^= 1 << (i % 8);
            CHECK(!doc_page_is_good(page));
            page[i / 8] ^= 1 << (i % 8);
        }
        page[100] ^= 0x10;
        CHECK(nand_store_page(doc->nand, 3, page));
        CHECK((read_page(3, back, calc) & 0x80) == 0x80);

        /* While the logic is off, there is no error, and the bit changes. */
        CHECK((doc_read(doc, asic ? ECCCONF : ECCSTAT) & 0x80) == 0x00);
        CHECK(((doc_read(doc, asic ? ECCCONF : ECCSTAT) ^ doc_read(doc, asic ? ECCCONF : ECCSTAT)) & 0x04) == 0x04);
        CHECK((doc_read(doc, asic ? ECCSTAT : ECCCONF) & 0x84) == 0x00);
        finish();
    }
}

static void
test_flash(void)
{
    uint8_t data[512];
    uint8_t code[6];

    /* Two floors: chips 0 to 3 and 4. */
    start(DOC_2000(40));
    set_mode(0x85);
    for (int floor = 0; floor < 5; floor++) {
        for (int chip = 0; chip < 5; chip++) {
            int there = (floor * 4) + chip;

            doc_write(doc, FLOOR, floor);
            doc_write(doc, SELECT, chip);
            flash_command(NAND_CMD_RESET);
            wait_ready();
            flash_command(NAND_CMD_READID);
            flash_address(0, 0);
            there = (chip < 4) && (there < 5);
            CHECK(doc_read(doc, io) == (there ? 0xec : 0xff));
            CHECK(doc_read(doc, io + 0x7ff) == (there ? 0xe6 : 0xff));
        }
    }

    /* A write ends up in the chip selected. */
    doc_write(doc, FLOOR, 1);
    doc_write(doc, SELECT, 0);
    memset(data, 0x3c, sizeof(data));
    write_page(0x2345, data, code);
    CHECK(nand_load_page(doc->nand, (4 * 16384) + 0x2345, (uint8_t[DOC_PAGE_SIZE]) { 0 }));
    CHECK(read_page(0x2345, data, code) < 0x80);
    CHECK(data[511] == 0x3c);
    doc_write(doc, FLOOR, 0);
    read_page(0x2345, data, code);
    CHECK(data[511] == 0xff);

    /* No access without the chip enable. */
    flash_command(NAND_CMD_READID);
    flash_address(0, 0);
    doc_write(doc, FLASH, 0x18);
    CHECK(doc_read(doc, io) == 0xff);
    doc_write(doc, FLASH, 0x09); /* as the Millennium's boot code does */
    CHECK(doc_read(doc, io) == 0xec);

    /* After the last byte of a page the flash is busy with the next, until it
       loses the chip enable. */
    for (int i = 0; i < 4; i++) {
        flash_command(NAND_CMD_READOOB);
        flash_address(15, 0x2345);
        wait_ready();
        doc_read(doc, io);
        CHECK(!(doc_read(doc, FLASH) & 0x80));
        doc_write(doc, FLASH, 0x11); /* another bit */
        CHECK(!(doc_read(doc, FLASH) & 0x80));
        if (i == 0)
            doc_write(doc, FLASH, 0x18);
        else if (i == 1)
            doc_write(doc, SELECT, 1);
        else if (i == 2)
            doc_write(doc, FLOOR, 1);
        else {
            set_mode(0x84);
            set_mode(0x85);
        }
        doc_write(doc, FLASH, 0x19);
        doc_write(doc, SELECT, 0);
        doc_write(doc, FLOOR, 0);
        CHECK(doc_read(doc, FLASH) & 0x80);
    }
    flash_command(NAND_CMD_READID);
    flash_address(0, 0);
    CHECK(doc_read(doc, io) == 0xec);

    /* Registers read to pass the time leave the flash alone. */
    doc_read(doc, 0x100d);
    doc_read(doc, 0x101d);
    doc_read(doc, 0x1020);
    doc_write(doc, 0x101e, 0);
    CHECK(doc_read(doc, io) == 0xe6);

    /* Write protection. */
    doc_write(doc, FLASH, 0x1b);
    doc_write(doc, io, NAND_CMD_STATUS);
    doc_write(doc, FLASH, 0x19);
    CHECK(doc_read(doc, io) == 0x40);
    doc_write(doc, FLASH, 0x11);
    CHECK(doc_read(doc, io) == 0xc0);
    set_mode(0x84);
    set_mode(0x85);
    doc_write(doc, FLASH, 0x01);
    CHECK(doc_read(doc, io) == 0xc0);
    finish();
}

/* M-Systems' drivers set both bits for the data. On the controllers that are
   not a DiskOnChip 2000, Linux's doc2000.c sets only the one for the error
   correction, and its doc2001.c and current driver none. */
static void
check_bits(void)
{
    static const uint8_t bits[] = { 0x30, 0x20, 0x00 };
    uint8_t              data[512];
    uint8_t              back[512];
    uint8_t              page[DOC_PAGE_SIZE];
    uint8_t              code[6];
    uint8_t              right[6];

    for (uint32_t i = 0; i < sizeof(bits); i++) {
        for (int j = 0; j < 512; j++)
            data[j] = (j * 7) ^ (i + (j >> 8));
        doc_calc_ecc(data, right);
        data_bits = bits[i];
        write_page(0x200 + i, data, code);
        CHECK(!memcmp(code, right, sizeof(right)));
        CHECK(nand_load_page(doc->nand, 0x200 + i, page));
        CHECK(!memcmp(page, data, sizeof(data)) && !memcmp(&page[512], right, sizeof(right)));
        CHECK((read_page(0x200 + i, back, code) & 0x80) == 0x00);
        CHECK(!memcmp(back, data, sizeof(data)));
        page[100] ^= 0x10;
        CHECK(nand_store_page(doc->nand, 0x200 + i, page));
        CHECK((read_page(0x200 + i, back, code) & 0x80) == 0x80);
    }
    data_bits = 0x30;
}

static void
test_millennium(void)
{
    uint8_t page[DOC_PAGE_SIZE];

    start(DOC_MILLENNIUM(8));
    CHECK(doc_read(doc, 0) == 0xff);

    /* The boot code comes from the first page, twice in both sections. */
    for (int i = 0; i < 512; i++)
        page[i] = i ^ (i >> 8);
    doc_calc_ecc(page, &page[512]);
    CHECK(nand_store_page(doc->nand, 0, page));
    page[5] = 0x99;
    doc_calc_ecc(page, &page[512]);
    CHECK(nand_store_page(doc->nand, 1, page));
    CHECK(doc_read(doc, 5) == 0xff);
    doc_reset(doc);
    CHECK(doc_read(doc, 0x0005) == 0x05);
    CHECK(doc_read(doc, 0x0605) == 0x05);
    CHECK(doc_read(doc, 0x0705) == 0x04);
    CHECK(doc_read(doc, 0x1805) == 0x05);
    CHECK(doc_read(doc, 0x1f05) == 0x04);
    CHECK(doc_read(doc, 0x0805) == 0x00);
    CHECK(doc_read(doc, 0x1a05) == 0x05);

    /* An error in it brings in the second. */
    CHECK(nand_load_page(doc->nand, 0, page));
    page[0] ^= 1;
    CHECK(nand_store_page(doc->nand, 0, page));
    doc_reset(doc);
    CHECK(doc_read(doc, 5) == 0x99);

    set_mode(0x85);
    CHECK(doc_read(doc, ID) == 0x30);
    CHECK(doc_read(doc, 0x1805) == 0x99);
    flash_command(NAND_CMD_READID);
    flash_address(0, 0);
    CHECK(doc_read(doc, 0x101d) == 0x00);
    CHECK(doc_read(doc, 0x0800) == 0x98);
    CHECK(doc_read(doc, LAST) == 0xe6);
    check_bits();
    finish();
}

/* Like the Millennium, but for the ID and 1 KB of boot code. */
static void
test_late(void)
{
    uint8_t data[512];
    uint8_t back[512];
    uint8_t page[DOC_PAGE_SIZE];
    uint8_t code[6];

    start(DOC_2000_LATE(256));
    CHECK(doc_read(doc, 0) == 0xff);

    /* Two copies of the first half, and two of the second. */
    for (uint32_t i = 0; i < 4; i++) {
        for (int j = 0; j < 512; j++)
            page[j] = (i * 0x10) + (j >> 8);
        doc_calc_ecc(page, &page[512]);
        CHECK(nand_store_page(doc->nand, i, page));
    }
    doc_reset(doc);
    for (int i = 0; i < 0x800; i += 0x100) {
        int half = (i >> 8) & 1;

        CHECK(doc_read(doc, i + 7) == half);
        CHECK(doc_read(doc, 0x0800 + i) == 0x00);
        CHECK(doc_read(doc, 0x1000 + i) == 0x00);
        CHECK(doc_read(doc, 0x1800 + i + 7) == (0x20 + half));
    }

    /* The reads of the ID from the fourth on tell it from the Millennium, after
       each reset. Linux's current driver looks at the fifth. */
    for (int i = 0; i < 2; i++) {
        set_mode(0x85);
        for (int j = 0; j < 3; j++)
            CHECK(doc_read(doc, ID) == 0x30);
        for (int j = 0; j < 300; j++)
            CHECK((doc_read(doc, ID) != 0x30) && (doc->mode == MODE_NORMAL));
        set_mode(0x84);
    }

    /* The toggle bit is in the same register, and so are the data. */
    set_mode(0x85);
    CHECK(((doc_read(doc, ECCCONF) ^ doc_read(doc, ECCCONF)) & 0x04) == 0x04);
    CHECK(((doc_read(doc, ECCSTAT) ^ doc_read(doc, ECCSTAT)) & 0x04) == 0x00);
    for (int i = 0; i < 512; i++)
        data[i] = i * 3;
    write_page(0x1234, data, code);
    CHECK((read_page(0x1234, back, code) & 0x80) == 0x00);
    CHECK(!memcmp(data, back, sizeof(data)));
    flash_command(NAND_CMD_READID);
    flash_address(0, 0);
    CHECK(doc_read(doc, 0x0800) == 0xec);
    CHECK(doc_read(doc, LAST) == 0x79);
    check_bits();

    /* New boot code, the second copy where the first has an error. It comes with
       the two values, one right after the other, and not in reset mode. */
    for (uint32_t i = 0; i < 4; i++) {
        memset(page, 0x90 + i, sizeof(page));
        doc_calc_ecc(page, &page[512]);
        page[0] ^= ((i == 0) || (i == 2));
        CHECK(nand_store_page(doc->nand, i, page));
    }
    doc_write(doc, LOAD, 0x63);
    doc_write(doc, LOAD, 0x36);
    doc_write(doc, ALIAS, 0x00);
    doc_write(doc, LOAD, 0x63);
    CHECK((doc_read(doc, 7) == 0x00) && (doc_read(doc, 0x1a07) == 0x20));
    set_mode(0x84);
    doc_write(doc, LOAD, 0x36);
    doc_write(doc, LOAD, 0x63);
    set_mode(0x85);
    CHECK((doc_read(doc, 7) == 0x00) && (doc_read(doc, 0x1a07) == 0x20));
    doc_write(doc, LOAD, 0x36);
    doc_write(doc, LOAD, 0x63);
    CHECK((doc_read(doc, 7) == 0x91) && (doc_read(doc, 0x1a07) == 0x93));
    CHECK(doc->mode == MODE_NORMAL);
    finish();

    /* A Millennium does not know that. */
    start(DOC_MILLENNIUM(8));
    set_mode(0x85);
    for (int i = 0; i < 8; i++)
        CHECK(doc_read(doc, ID) == 0x30);
    memset(page, 0x42, sizeof(page));
    doc_calc_ecc(page, &page[512]);
    CHECK(nand_store_page(doc->nand, 0, page));
    doc_write(doc, LOAD, 0x36);
    doc_write(doc, LOAD, 0x63);
    CHECK(doc_read(doc, 7) == 0xff);
    finish();
}

static void
test_open(void)
{
    doc_t *other;

    start(DOC_2000(4));
    CHECK(doc_open(doc_get_model(DOC_2000(4)), IMAGE) == NULL);
    other = doc;
    doc   = NULL;
    doc_close(NULL);
    doc_close(other);
    CHECK(doc_open(doc_get_model(DOC_2000(8)), IMAGE) == NULL);
    remove(IMAGE);
}

int
main(void)
{
    timer_init();
    TIMER_USEC = (uint64_t) MHZ << 32;
    timer_add(&idle, idle_poll, NULL, 0);
    idle_poll(NULL);

    make_boot_rom(BOOT_ROM_SIZE);
    test_models();
    test_boot_rom();
    test_modes();
    test_ecc();
    test_flash();
    test_millennium();
    test_late();
    test_open();
    remove(ROM);

    printf("%d failures\n", failures);
    return failures != 0;
}
