/* media.c: dispatch to the driver entrypoints and the follow-up of a change,
   with the drivers, indicators, configuration and frontend stubbed out. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/config.h>
#include <86box/machine.h>
#include <86box/cassette.h>
#include <86box/cartridge.h>
#include <86box/fdd.h>
#include <86box/fdd_86f.h>
#include <86box/fat_image.h>
#include <86box/cdrom.h>
#include <86box/scsi_device.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/runctl.h>
#include <86box/ui.h>
#include <86box/indicator.h>
#include <86box/media.h>

/* The drive state media.c reads. */
fdd_drive_t    drives[FDD_NUM];
cdrom_t        cdrom[CDROM_NUM];
rdisk_drive_t  rdisk_drives[RDISK_NUM];
mo_drive_t     mo_drives[MO_NUM];
tape_drive_t   tape_drives[TAPE_NUM];
md_drive_t     md_drives[MD_NUM];
char           cart_fns[CART_NUM][MAX_IMAGE_PATH_LEN];
pc_cassette_t *cassette;
char           cassette_fname[MAX_IMAGE_PATH_LEN];
int            cassette_ui_writeprot;
int            machine;

static int dummy_file;
#define OPEN_FILE ((FILE *) &dummy_file)

/* What the stubs saw. */
static int      mounts, ejects, reloads, saves, notifies, sync_depth, exported;
static char     last_path[MAX_IMAGE_PATH_LEN];
static int      last_wp;
static uint32_t ind[IND_KIND_MAX][32];

/* How the rdisk mount stub behaves. */
static int stub_result;    /* returned FAT_IMAGE_* */
static int stub_left_out;  /* reported left-out flags */
static int stub_opens;     /* the image opens */
static int stub_rejects;   /* the driver rejects the image and reports it itself */

static int failed;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            failed = 1;                                                   \
        }                                                                 \
    } while (0)

int machine_has_cartridge(int m) { (void) m; return 1; }
void config_save(void) { saves++; }
void ui_notify(int what) { if (what == UI_NOTIFY_MEDIA) notifies++; }
void runctl_sync_pause(void) { sync_depth++; }
void runctl_sync_resume(void) { sync_depth--; }

void
indicator_set(indicator_kind_t kind, int index, uint32_t flags, int on)
{
    if (on)
        ind[kind][index] |= flags;
    else
        ind[kind][index] &= ~flags;
}

int
rdisk_drive_mount(int id, const char *path, int wp, int *left_out)
{
    mounts++;
    snprintf(last_path, sizeof(last_path), "%s", path);
    last_wp = wp;
    if (left_out)
        *left_out = stub_left_out;
    if (stub_result != FAT_IMAGE_OK)
        return stub_result;
    snprintf(rdisk_drives[id].image_path, sizeof(rdisk_drives[id].image_path), "%s", path);
    rdisk_drives[id].read_only = !!wp;
    rdisk_drives[id].fp        = stub_opens ? OPEN_FILE : NULL;
    if (stub_rejects) {
        /* Like rdisk_load_abort(): the driver ejects and reports by itself. */
        rdisk_drives[id].image_path[0] = 0;
        media_changed(MEDIA_RDISK, id);
    }
    return FAT_IMAGE_OK;
}

void
rdisk_drive_eject(int id)
{
    ejects++;
    rdisk_drives[id].fp            = NULL;
    rdisk_drives[id].image_path[0] = 0;
}

void
rdisk_drive_reload(int id)
{
    reloads++;
    rdisk_drives[id].fp = OPEN_FILE;
}

int
fdd_drive_mount(int id, const char *path, int wp, int *left_out)
{
    mounts++;
    (void) wp;
    if (left_out)
        *left_out = 0;
    snprintf(drives[id].image_path, sizeof(drives[id].image_path), "%s", path);
    return FAT_IMAGE_OK;
}

void fdd_drive_eject(int id) { ejects++; drives[id].image_path[0] = 0; }

int
cdrom_drive_mount(int id, const char *path, int wp, int *left_out)
{
    mounts++;
    (void) wp;
    (void) left_out;
    snprintf(cdrom[id].image_path, sizeof(cdrom[id].image_path), "%s", path);
    return 0;
}

void cdrom_drive_eject(int id) { ejects++; cdrom[id].image_path[0] = 0; }
void cdrom_drive_reload(int id) { reloads++; (void) id; }

int
cdrom_insert_blank(cdrom_t *dev, const char *fn, const int type)
{
    (void) type;
    mounts++;
    snprintf(dev->image_path, sizeof(dev->image_path), "%s", fn);
    return 0;
}

int
d86f_export(void *priv, char *fn)
{
    (void) priv;
    (void) fn;
    exported = (sync_depth == 1);
    return 1;
}

/* Kinds the tests don't drive. */
int cassette_drive_mount(int id, const char *path, int wp, int *left_out) { (void) id; (void) path; (void) wp; (void) left_out; mounts++; return 0; }
void cassette_drive_eject(int id) { (void) id; ejects++; }
int cartridge_drive_mount(int id, const char *path, int wp, int *left_out) { (void) id; (void) path; (void) wp; (void) left_out; mounts++; return 0; }
void cartridge_drive_eject(int id) { (void) id; ejects++; }
int mo_drive_mount(int id, const char *path, int wp, int *left_out) { (void) id; (void) path; (void) wp; (void) left_out; mounts++; return 0; }
void mo_drive_eject(int id) { (void) id; ejects++; }
void mo_drive_reload(int id) { (void) id; reloads++; }
int tape_drive_mount(int id, const char *path, int wp, int *left_out) { (void) id; (void) path; (void) wp; (void) left_out; mounts++; return 0; }
void tape_drive_eject(int id) { (void) id; ejects++; }
void tape_drive_reload(int id) { (void) id; reloads++; }
int md_drive_mount(int id, const char *path, int wp, int *left_out) { (void) id; (void) path; (void) wp; (void) left_out; mounts++; return 0; }
void md_drive_eject(int id) { (void) id; ejects++; }
void md_drive_reload(int id) { (void) id; reloads++; }

static void
reset(void)
{
    mounts = ejects = reloads = saves = notifies = sync_depth = exported = 0;
    last_path[0] = 0;
    last_wp      = 0;
    stub_result   = FAT_IMAGE_OK;
    stub_left_out = 0;
    stub_opens    = 1;
    stub_rejects  = 0;
    memset(ind, 0, sizeof(ind));
    for (int k = 0; k < MEDIA_KIND_MAX; k++)
        (void) media_take_changed((media_kind_t) k);
}

static void
test_invalid(void)
{
    reset();
    CHECK(media_mount(MEDIA_KIND_MAX, 0, "x.img", 0, NULL) == MEDIA_ERR_INVALID);
    CHECK(media_mount(MEDIA_RDISK, -1, "x.img", 0, NULL) == MEDIA_ERR_INVALID);
    CHECK(media_mount(MEDIA_RDISK, RDISK_NUM, "x.img", 0, NULL) == MEDIA_ERR_INVALID);
    CHECK(media_eject(MEDIA_CASSETTE, 1) == MEDIA_ERR_INVALID);
    media_changed(MEDIA_FLOPPY, FDD_NUM);
    CHECK((mounts | ejects | saves | notifies) == 0);
    CHECK(media_take_changed(MEDIA_FLOPPY) == 0);
    CHECK(media_take_changed(MEDIA_KIND_MAX) == 0);
}

static void
test_no_device(void)
{
    reset();
    rdisk_drives[2].priv = NULL;
    CHECK(media_mount(MEDIA_RDISK, 2, "x.img", 0, NULL) == MEDIA_ERR_NO_DEVICE);
    CHECK(media_eject(MEDIA_RDISK, 2) == MEDIA_ERR_NO_DEVICE);
    CHECK(media_reload(MEDIA_RDISK, 2) == MEDIA_ERR_NO_DEVICE);
    CHECK(media_eject(MEDIA_CASSETTE, 0) == MEDIA_ERR_NO_DEVICE); /* no cassette device */
    CHECK((mounts | ejects | reloads | saves | notifies) == 0);
}

static void
test_mount(void)
{
    media_status_t st = { -1, -1 };
    char           buf[MAX_IMAGE_PATH_LEN];

    reset();
    stub_left_out = FAT_IMAGE_LEFT_OUT_SPACE;
    CHECK(media_mount(MEDIA_RDISK, 1, "wp://a.img", 1, &st) == MEDIA_OK);
    CHECK(mounts == 1);
    CHECK(!strcmp(last_path, "wp://a.img") && (last_wp == 1));
    CHECK((st.fat_result == FAT_IMAGE_OK) && (st.left_out == FAT_IMAGE_LEFT_OUT_SPACE));
    CHECK(!(ind[IND_RDISK][1] & IND_EMPTY));
    CHECK(ind[IND_RDISK][1] & IND_WRITE_PROTECT);
    CHECK((saves == 1) && (notifies == 1));
    CHECK(media_take_changed(MEDIA_RDISK) == (1u << 1));
    CHECK(media_take_changed(MEDIA_RDISK) == 0);
    CHECK(!strcmp(media_get_path(MEDIA_RDISK, 1, buf, sizeof(buf)), "wp://a.img"));
    CHECK(!media_is_empty(MEDIA_RDISK, 1) && media_is_write_protected(MEDIA_RDISK, 1));

    /* Ejecting clears the drive, and write protection no longer shows. */
    CHECK(media_eject(MEDIA_RDISK, 1) == MEDIA_OK);
    CHECK(ejects == 1);
    CHECK(ind[IND_RDISK][1] & IND_EMPTY);
    CHECK(!(ind[IND_RDISK][1] & IND_WRITE_PROTECT));
    CHECK(media_take_changed(MEDIA_RDISK) == (1u << 1));
    CHECK(media_is_empty(MEDIA_RDISK, 1) && !media_is_write_protected(MEDIA_RDISK, 1));
    rdisk_drives[1].read_only = 0;
}

static void
test_mount_failures(void)
{
    media_status_t st;

    reset();
    stub_result = FAT_IMAGE_FULL;
    CHECK(media_mount(MEDIA_RDISK, 0, "folder", 0, &st) == MEDIA_ERR_FOLDER);
    CHECK(st.fat_result == FAT_IMAGE_FULL);
    CHECK((saves == 1) && (notifies == 1)); /* the drive may have changed (rdisk is left empty) */

    reset();
    stub_opens = 0;
    CHECK(media_mount(MEDIA_RDISK, 0, "missing.img", 0, &st) == MEDIA_ERR_LOAD);
    CHECK(st.fat_result == FAT_IMAGE_OK);
    CHECK(ind[IND_RDISK][0] & IND_EMPTY);

    /* An empty path ejects. */
    reset();
    CHECK(media_mount(MEDIA_RDISK, 0, "", 0, &st) == MEDIA_OK);
    CHECK((mounts == 0) && (ejects == 1) && (notifies == 1));
    CHECK(media_mount(MEDIA_RDISK, 0, NULL, 0, NULL) == MEDIA_OK);
    CHECK(ejects == 2);
}

static void
test_driver_reports(void)
{
    /* A driver that rejects an image during a mount reports it with media_changed(); that must not call
       back into the driver. */
    reset();
    stub_opens   = 0;
    stub_rejects = 1;
    CHECK(media_mount(MEDIA_RDISK, 3, "bad.img", 0, NULL) == MEDIA_ERR_LOAD);
    CHECK((mounts == 1) && (ejects == 0));
    CHECK(media_take_changed(MEDIA_RDISK) == (1u << 3));

    /* A guest eject: the driver changes its state, then reports it. */
    reset();
    rdisk_drives[3].fp = OPEN_FILE;
    indicator_set(IND_RDISK, 3, IND_EMPTY, 0);
    rdisk_drives[3].fp = NULL;
    media_changed(MEDIA_RDISK, 3);
    CHECK((ejects == 0) && (saves == 1) && (notifies == 1));
    CHECK(ind[IND_RDISK][3] & IND_EMPTY);
    media_changed(MEDIA_CDROM, 5);
    media_changed(MEDIA_CDROM, 7);
    CHECK(media_take_changed(MEDIA_RDISK) == (1u << 3));
    CHECK(media_take_changed(MEDIA_CDROM) == ((1u << 5) | (1u << 7)));
}

static void
test_reload_and_extras(void)
{
    reset();
    CHECK(media_reload(MEDIA_FLOPPY, 0) == MEDIA_ERR_UNSUPPORTED);
    CHECK(media_reload(MEDIA_CASSETTE, 0) == MEDIA_ERR_NO_DEVICE); /* checked before the kind */
    CHECK((reloads == 0) && (notifies == 0));

    CHECK(media_reload(MEDIA_RDISK, 0) == MEDIA_OK);
    CHECK((reloads == 1) && (notifies == 1));
    rdisk_drives[0].fp = NULL;

    /* CD-ROM: disabled drive, blank disc into a full drive, then into an empty one. */
    reset();
    cdrom[0].bus_type = CDROM_BUS_DISABLED;
    CHECK(media_cdrom_insert_blank(0, "burn.aaruf", CD_BLANK_CDR) == MEDIA_ERR_NO_DEVICE);
    cdrom[0].bus_type = CDROM_BUS_ATAPI;
    snprintf(cdrom[0].image_path, sizeof(cdrom[0].image_path), "disc.iso");
    CHECK(media_cdrom_insert_blank(0, "burn.aaruf", CD_BLANK_CDR) == MEDIA_ERR_NOT_EMPTY);
    CHECK(mounts == 0);
    CHECK(media_eject(MEDIA_CDROM, 0) == MEDIA_OK);
    CHECK(media_cdrom_insert_blank(0, "burn.aaruf", CD_BLANK_CDR) == MEDIA_OK);
    CHECK((mounts == 1) && !strcmp(cdrom[0].image_path, "burn.aaruf"));
    CHECK(!(ind[IND_CDROM][0] & IND_EMPTY));

    /* Floppy: no drive type means no drive; the export pauses the CPU. */
    reset();
    drives[1].type = 0;
    CHECK(media_mount(MEDIA_FLOPPY, 1, "a.img", 0, NULL) == MEDIA_ERR_NO_DEVICE);
    drives[1].type = 1;
    CHECK(media_floppy_export_86f(1, "out.86f") == MEDIA_ERR_LOAD);
    CHECK(media_mount(MEDIA_FLOPPY, 1, "a.img", 0, NULL) == MEDIA_OK);
    CHECK(media_floppy_export_86f(1, "out.86f") == MEDIA_OK);
    CHECK(exported && (sync_depth == 0));
}

int
main(void)
{
    for (int i = 0; i < RDISK_NUM; i++)
        rdisk_drives[i].priv = &dummy_file;
    for (int i = 0; i < FDD_NUM; i++)
        drives[i].type = 1;
    for (int i = 0; i < CDROM_NUM; i++)
        cdrom[i].bus_type = CDROM_BUS_ATAPI;

    test_invalid();
    test_no_device();
    test_mount();
    test_mount_failures();
    test_driver_reports();
    test_reload_and_extras();

    if (!failed)
        printf("media tests passed\n");
    return failed;
}
