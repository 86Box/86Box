/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests NEC SCSI hard disks for the PC-98: 256-byte sectors,
 *          and the geometry at the offsets where the BIOSes read it.
 */
#include "../../src/scsi/scsi_disk.c"

static unsigned checks, failures;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

#define DISK_BLOCKS 40

static uint32_t sector_size;
static uint32_t last_sector;
static uint8_t  media[DISK_BLOCKS * 512];

const char *
scsi_bus_get_controller_internal_name(UNUSED(uint8_t bus))
{
    return NULL;
}

#define NEC_DRIVE 1

int
hdd_preset_is_nec_scsi1(int preset)
{
    return preset == NEC_DRIVE;
}

/* Stand-ins for the parts of 86Box around the disk. */
enum {
    TEST_MACHINE_PC98,
    TEST_MACHINE_AT
};

const machine_t machines[] = {
    [TEST_MACHINE_PC98] = { .bus_flags = MACHINE_PC98 },
    [TEST_MACHINE_AT]   = { .bus_flags = 0 }
};
int           machine;
hard_disk_t   hdd[HDD_SLOTS];
scsi_device_t scsi_devices[SCSI_BUS_MAX][SCSI_ID_MAX];
ide_t        *ide_drives[IDE_NUM];

void   ide_set_callback(UNUSED(ide_t *ide), UNUSED(double callback)) { }
double ide_atapi_get_period(UNUSED(uint8_t channel)) { return 0.0; }
void   ide_padstr8(UNUSED(uint8_t *buf), UNUSED(int buf_size), UNUSED(const char *src)) { }
double scsi_bus_get_speed(UNUSED(uint8_t bus)) { return 1.0; }
double hdd_timing_read(UNUSED(hard_disk_t *hd), UNUSED(uint32_t addr), UNUSED(uint32_t len)) { return 0.0; }
double hdd_timing_write(UNUSED(hard_disk_t *hd), UNUSED(uint32_t addr), UNUSED(uint32_t len)) { return 0.0; }
int    hdd_image_seek(UNUSED(int id), UNUSED(uint32_t sector)) { return 0; }
int    hdd_image_flush(UNUSED(int id)) { return 0; }
void   ide_padstr(UNUSED(char *str), UNUSED(const char *src), UNUSED(int len)) { }
ide_t *ide_get_drive(UNUSED(int ch)) { return NULL; }
void   ide_atapi_attach(UNUSED(ide_t *dev)) { }
void   hdd_preset_apply(UNUSED(int hdd_id)) { }
void   hdd_preset_apply_for_scsi_controller(UNUSED(int hdd_id), UNUSED(const char *name)) { }
int    hdd_image_load(UNUSED(int id)) { return 1; }
void   hdd_image_close(UNUSED(int id)) { }
void  *log_open(UNUSED(const char *dev_name)) { return NULL; }
void   log_close(UNUSED(void *priv)) { }
char  *nvr_path(char *str) { return str; }
FILE  *plat_fopen(UNUSED(const char *path), UNUSED(const char *mode)) { return NULL; }
void   ui_sb_update_icon(UNUSED(int tag), UNUSED(int active)) { }
void   ui_sb_update_icon_write(UNUSED(int tag), UNUSED(int write)) { }

double
hdd_seek_get_time(UNUSED(hard_disk_t *hd), UNUSED(uint32_t dst_addr), UNUSED(uint8_t operation),
                  UNUSED(uint8_t continuous), UNUSED(double max_seek_time))
{
    return 0.0;
}

void
log_fatal(UNUSED(void *priv), const char *fmt, ...)
{
    fprintf(stderr, "log_fatal: %s", fmt);
    exit(1);
}

/* The image of the disk. */
uint32_t
hdd_image_get_sector_size(int id)
{
    (void) id;

    return sector_size;
}

uint32_t
hdd_image_get_last_sector(int id)
{
    (void) id;

    return last_sector;
}

int
hdd_image_read(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    (void) id;
    if ((sector + count) > DISK_BLOCKS)
        return -1;
    memcpy(buffer, media + (sector * sector_size), count * sector_size);
    return 0;
}

int
hdd_image_write(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    (void) id;
    if ((sector + count) > DISK_BLOCKS)
        return -1;
    memcpy(media + (sector * sector_size), buffer, count * sector_size);
    return 0;
}

static scsi_disk_t *disk;

static void
attach_disk(int drive, uint32_t size, uint32_t cylinders, uint8_t heads, uint8_t sectors)
{
    scsi_disk_close();
    memset(hdd, 0, sizeof(hdd));

    machine             = (drive == NEC_DRIVE) ? TEST_MACHINE_PC98 : TEST_MACHINE_AT;
    sector_size         = size;
    last_sector         = (cylinders * heads * sectors) - 1;
    hdd[0].bus_type     = HDD_BUS_SCSI;
    hdd[0].speed_preset = drive;
    hdd[0].tracks       = cylinders;
    hdd[0].hpc          = heads;
    hdd[0].spt          = sectors;
    strcpy(hdd[0].fn, "disk.hdi");

    scsi_disk_hard_reset();
    disk = (scsi_disk_t *) hdd[0].priv;
}

/* Sends a command and returns the length of its data. */
static int
command(const uint8_t *cdb)
{
    scsi_devices[0][0].buffer_length = -1;
    scsi_disk_command((scsi_common_t *) disk, cdb);
    return scsi_devices[0][0].buffer_length;
}

/* The request with which the NEC BIOSes get the geometry, and the offsets
   at which they read it. */
static void
test_nec_geometry(uint32_t size, uint32_t cylinders, uint8_t heads, uint8_t sectors, uint32_t reported)
{
    static const uint8_t cdb[12] = { GPCMD_MODE_SENSE_6, 0, GPMODE_ALL_PAGES, 0, 0x40 };

    attach_disk(NEC_DRIVE, size, cylinders, heads, sectors);
    CHECK(command(cdb) == 0x40);

    const uint8_t *buf = disk->temp_buffer;
    CHECK(buf != NULL);
    if (buf == NULL)
        return;
    CHECK(buf[0x03] == 8);
    CHECK(((buf[0x09] << 16) | (buf[0x0a] << 8) | buf[0x0b]) == (int) size);
    /* The PC-9801-92 BIOS checks for these three pages. */
    CHECK((buf[0x0c] & 0x3f) == 1);
    CHECK((buf[0x14] & 0x3f) == 3);
    CHECK((buf[0x2c] & 0x3f) == 4);
    CHECK(buf[0x17] == heads);
    CHECK(buf[0x1f] == sectors);
    CHECK(((buf[0x20] << 8) | buf[0x21]) == (int) size);
    CHECK((buf[0x28] & 0x40) == 0);
    CHECK(((buf[0x2f] << 8) | buf[0x30]) == (int) reported);
}

/* The PC-9801-92 BIOS uses 8 heads and 32 sectors if page 3 is not at 14h. */
static void
test_ordinary_drive(void)
{
    static const uint8_t all[12]   = { GPCMD_MODE_SENSE_6, 0, GPMODE_ALL_PAGES, 0, 0x40 };
    static const uint8_t page1[12] = { GPCMD_MODE_SENSE_6, 0, GPMODE_R_W_ERROR_PAGE, 0, 0x40 };

    attach_disk(0, 512, 5000, 4, 17);
    command(all);
    const uint8_t *buf = disk->temp_buffer;
    CHECK(buf != NULL);
    if (buf == NULL)
        return;
    CHECK((buf[0x0a] == 2) && (buf[0x0b] == 0));
    CHECK((buf[0x0c] & 0x3f) == 3);
    CHECK(buf[0x0f] == 1); /* tracks per zone */
    CHECK((buf[0x24] & 0x3f) == 4);
    CHECK(((buf[0x27] << 8) | buf[0x28]) == 5000);

    attach_disk(0, 512, 320, 4, 17);
    command(page1);
    CHECK((disk->sense[2] & 0xf) == SENSE_ILLEGAL_REQUEST);
}

static void
test_blocks(uint32_t size)
{
    static const uint8_t capacity[12] = { GPCMD_READ_CDROM_CAPACITY };
    static const uint8_t read[12]     = { GPCMD_READ_10, 0, 0, 0, 0, 5, 0, 0, 3 };
    static const uint8_t write[12]    = { GPCMD_WRITE_10, 0, 0, 0, 0, 30, 0, 0, 2 };
    uint8_t              before[sizeof(media)];

    for (size_t i = 0; i < sizeof(media); i++)
        media[i] = (uint8_t) ((i * 7) + (i >> 8));

    attach_disk(NEC_DRIVE, size, 5, 2, 4);
    CHECK(command(capacity) == 8);
    CHECK((disk->temp_buffer != NULL) && (disk->temp_buffer[3] == (DISK_BLOCKS - 1)) &&
          (((disk->temp_buffer[6] << 8) | disk->temp_buffer[7]) == (int) size));

    attach_disk(NEC_DRIVE, size, 5, 2, 4);
    CHECK(command(read) == (int) (3 * size));
    CHECK((disk->temp_buffer != NULL) && !memcmp(disk->temp_buffer, media + (5 * size), 3 * size));

    attach_disk(NEC_DRIVE, size, 5, 2, 4);
    CHECK(command(write) == (int) (2 * size));
    CHECK(disk->temp_buffer != NULL);
    if (disk->temp_buffer == NULL)
        return;
    memcpy(before, media, sizeof(media));
    memset(disk->temp_buffer, 0xa5, 2 * size);
    scsi_disk_phase_data_out((scsi_common_t *) disk);
    memset(before + (30 * size), 0xa5, 2 * size);
    CHECK(!memcmp(before, media, sizeof(media)));
}

int
main(void)
{
    test_nec_geometry(256, 310, 4, 33, 310);
    test_nec_geometry(512, 320, 4, 17, 320);
    test_nec_geometry(512, 5000, 8, 32, 4096);
    test_nec_geometry(512, 203, 16, 63, 203);
    test_ordinary_drive();
    test_blocks(256);
    test_blocks(512);
    scsi_disk_close();

    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
