/* Mounts images on the production removable disk and M.O. drives and checks
 * the path that each drive keeps for the configuration. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/fat_image.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/log.h>
#include <86box/lpt.h>
#include <86box/media.h>
#include <86box/mo.h>
#include <86box/nvr.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/rdisk.h>
#include <86box/runctl.h>
#include <86box/ui.h>

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* Host services. */
hard_disk_t    hdd[HDD_SLOTS];
ide_t         *ide_drives[IDE_NUM];
scsi_device_t  scsi_devices[SCSI_BUS_MAX][SCSI_ID_MAX];
const device_t lpt_epat_device;
const device_t lpt_zip_device;
const device_t lpt_zip250_device;

FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
char *path_get_extension(char *s) { char *dot = strrchr(s, '.'); return dot ? dot + 1 : s + strlen(s); }
char *nvr_path(char *s) { return s; }
void *log_open(const char *name) { (void) name; return NULL; }
void log_close(void *priv) { (void) priv; }
void log_fatal(void *priv, const char *fmt, ...) { va_list ap; (void) priv; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); abort(); }
void media_changed(media_kind_t kind, int id) { (void) kind; (void) id; }
void runctl_sync_pause(void) { }
void runctl_sync_resume(void) { }
void ui_sb_update_icon(int tag, int active) { (void) tag; (void) active; }
void ui_sb_update_icon_write(int tag, int write) { (void) tag; (void) write; }
void ui_sb_update_icon_wp(int tag, int state) { (void) tag; (void) state; }
void *device_add_inst(const device_t *dev, int inst) { (void) dev; (void) inst; return NULL; }
const device_t *hdd_lpt_bridge_device(int bridge) { (void) bridge; return NULL; }
ide_t *ide_get_drive(int ch) { (void) ch; return NULL; }
void ide_atapi_attach(ide_t *dev) { (void) dev; }
int ide_ata_removable_attach(int ch, int hdd_num) { (void) ch; (void) hdd_num; return 0; }
int ide_lpt_channel(int port) { (void) port; return -1; }
double ide_atapi_get_period(uint8_t channel) { (void) channel; return 0.0; }
void ide_set_callback(ide_t *ide, double callback) { (void) ide; (void) callback; }
void ide_padstr(char *str, const char *src, int len) { (void) str; (void) src; (void) len; }
void ide_padstr8(uint8_t *buf, int buf_size, const char *src) { (void) buf; (void) buf_size; (void) src; }
int fat_image_is_source(const char *path) { (void) path; return 0; }
fat_image_result_t fat_image_scan(const char *path, fat_image_t **image) { (void) path; (void) image; return FAT_IMAGE_READ_ERROR; }
void fat_image_free(fat_image_t *image) { (void) image; }
int fat_image_left_out(const fat_image_t *image) { (void) image; return 0; }
int
fat_image_pick(fat_image_t *image, int count, int def, fat_image_medium_t medium, void *opaque,
               fat_image_params_t *params, fat_image_result_t *result)
{
    (void) image; (void) count; (void) def; (void) medium; (void) opaque; (void) params; (void) result;
    return -1;
}
fat_image_result_t
fat_image_write_temp(fat_image_t *image, const fat_image_params_t *params, const char *prefix, FILE **fp)
{
    (void) image; (void) params; (void) prefix; (void) fp;
    return FAT_IMAGE_READ_ERROR;
}

static void
make_image(const char *name, uint64_t size)
{
    FILE *fp = fopen(name, "wb");

    CHECK((fp != NULL) && (fseek(fp, (long) size - 1, SEEK_SET) == 0) && (fputc(0, fp) == 0) && (fclose(fp) == 0));
}

/* The image of the last session is gone, so the drive starts empty. Another one is mounted then. */
#define MISSING "removable-disk-test-missing-image.img"

static void
test_rdisk(const char *name)
{
    char wp_name[64];

    snprintf(wp_name, sizeof(wp_name), "wp://%s", name);
    for (int wp = 0; wp < 2; wp++) {
        rdisk_drives[0].bus_type       = RDISK_BUS_SCSI;
        rdisk_drives[0].scsi_device_id = 1;
        rdisk_drives[0].type           = RDISK_TYPE_ZIP_100;
        strcpy(rdisk_drives[0].image_path, MISSING);
        rdisk_hard_reset();
        CHECK(rdisk_drives[0].fp == NULL);
        CHECK(!strcmp(rdisk_drives[0].image_path, ""));

        rdisk_mount(0, name, wp, NULL);
        CHECK(rdisk_drives[0].fp != NULL);
        printf("removable disk: %s\n", rdisk_drives[0].image_path);
        CHECK(!strcmp(rdisk_drives[0].image_path, wp ? wp_name : name));
        rdisk_close();
        rdisk_drives[0].read_only = 0;
    }
}

static void
test_mo(const char *name)
{
    char wp_name[64];

    snprintf(wp_name, sizeof(wp_name), "wp://%s", name);
    for (int wp = 0; wp < 2; wp++) {
        mo_drives[0].bus_type       = MO_BUS_SCSI;
        mo_drives[0].scsi_device_id = 2;
        strcpy(mo_drives[0].image_path, MISSING);
        mo_hard_reset();
        CHECK(mo_drives[0].fp == NULL);
        CHECK(!strcmp(mo_drives[0].image_path, ""));

        mo_mount(0, name, wp, NULL);
        CHECK(mo_drives[0].fp != NULL);
        printf("M.O.: %s\n", mo_drives[0].image_path);
        CHECK(!strcmp(mo_drives[0].image_path, wp ? wp_name : name));
        mo_close();
        mo_drives[0].read_only = 0;
    }
}

int
main(void)
{
    make_image("rdisk.img", 196608ULL * 512);
    test_rdisk("rdisk.img");
    remove("rdisk.img");

    make_image("mo.img", (uint64_t) mo_types[0].sectors * mo_types[0].bytes_per_sector);
    test_mo("mo.img");
    remove("mo.img");

    printf("Removable disks: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
