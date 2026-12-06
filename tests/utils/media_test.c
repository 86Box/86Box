/* media.c: checks, dispatch through the ops tables, result mapping and the follow-up of a change,
   with fake drivers and the indicators, configuration and frontend stubbed out. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/fat_image.h>
#include <86box/ui.h>
#include <86box/indicator.h>
#include <86box/media.h>

#define FAKE_NUM 4

/* A fake drive. */
typedef struct {
    int  present;
    int  open; /* has a medium */
    int  wp;
    char path[MAX_IMAGE_PATH_LEN];
    char prev[MAX_IMAGE_PATH_LEN];
} fake_t;

static fake_t fake[MEDIA_KIND_MAX][FAKE_NUM];

/* What the stubs saw. */
static int      mounts, ejects, reloads, saves, notifies;
static char     last_path[MAX_IMAGE_PATH_LEN];
static int      last_wp;
static uint32_t ind[IND_KIND_MAX][32];

/* How a fake mount behaves. */
static int stub_result;   /* returned FAT_IMAGE_* */
static int stub_left_out; /* reported left-out flags */
static int stub_opens;    /* the image opens */
static int stub_rejects;  /* the driver rejects the image and ejects it, like *_load_abort() */

static int failed;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond);  \
            failed = 1;                                                                \
        }                                                                              \
    } while (0)

void config_save(void) { saves++; }
void ui_notify(int what) { if (what == UI_NOTIFY_MEDIA) notifies++; }

void
indicator_set(indicator_kind_t kind, int index, uint32_t flags, int on)
{
    if (on)
        ind[kind][index] |= flags;
    else
        ind[kind][index] &= ~flags;
}

static void
fake_eject(media_kind_t kind, int id)
{
    fake_t *f = &fake[kind][id];

    ejects++;
    if (f->path[0])
        memcpy(f->prev, f->path, sizeof(f->prev));
    f->open    = 0;
    f->path[0] = 0;
    media_changed(kind, id);
}

static int
fake_mount(media_kind_t kind, int id, const char *path, int wp, int *left_out)
{
    fake_t *f = &fake[kind][id];

    mounts++;
    snprintf(last_path, sizeof(last_path), "%s", path);
    last_wp = wp;
    if (left_out)
        *left_out = stub_left_out;
    if (stub_result == FAT_IMAGE_OK) {
        snprintf(f->path, sizeof(f->path), "%s", path);
        f->wp   = !!wp;
        f->open = stub_opens;
        if (stub_rejects)
            fake_eject(kind, id);
    }
    media_changed(kind, id);
    return stub_result;
}

static void
fake_reload(media_kind_t kind, int id)
{
    fake_t *f = &fake[kind][id];

    reloads++;
    memcpy(f->path, f->prev, sizeof(f->path));
    f->open = (f->prev[0] != 0) && stub_opens;
    media_changed(kind, id);
}

/* One fake driver per kind; cartridge and CD-ROM never write-protect, only CD-ROM and removable disk reload. */
#define FAKE_DRIVER(name, kind, num)                                                                           \
    static int  name##_present(uint8_t id) { return fake[kind][id].present; }                                     \
    static int  name##_empty(uint8_t id) { return !fake[kind][id].open; }                                         \
    static int  name##_wp(uint8_t id) { return fake[kind][id].wp; }                                               \
    static const char *name##_path(uint8_t id) { return fake[kind][id].path; }                                    \
    static int  name##_mount(uint8_t id, const char *p, int wp, int *lo) { return fake_mount(kind, id, p, wp, lo); } \
    static void name##_eject(uint8_t id) { fake_eject(kind, id); }                                                \
    static void name##_reload(uint8_t id) { fake_reload(kind, id); }                                              \
    const media_ops_t name##_media_ops = {                                                                     \
        .count              = num,                                                                             \
        .is_present         = name##_present,                                                                  \
        .is_empty           = name##_empty,                                                                    \
        .is_write_protected = ((kind) == MEDIA_CARTRIDGE || (kind) == MEDIA_CDROM) ? NULL : name##_wp,         \
        .get_path           = name##_path,                                                                     \
        .mount              = name##_mount,                                                                    \
        .eject              = name##_eject,                                                                    \
        .reload             = ((kind) == MEDIA_CDROM || (kind) == MEDIA_RDISK) ? name##_reload : NULL,         \
    };

FAKE_DRIVER(cassette, MEDIA_CASSETTE, 1)
FAKE_DRIVER(cartridge, MEDIA_CARTRIDGE, 2)
FAKE_DRIVER(fdd, MEDIA_FLOPPY, FAKE_NUM)
FAKE_DRIVER(cdrom, MEDIA_CDROM, FAKE_NUM)
FAKE_DRIVER(rdisk, MEDIA_RDISK, FAKE_NUM)
FAKE_DRIVER(mo, MEDIA_MO, FAKE_NUM)
FAKE_DRIVER(tape, MEDIA_TAPE, FAKE_NUM)
FAKE_DRIVER(md, MEDIA_MD, FAKE_NUM)

static void
reset(void)
{
    mounts = ejects = reloads = saves = notifies = 0;
    last_path[0]  = 0;
    last_wp       = 0;
    stub_result   = FAT_IMAGE_OK;
    stub_left_out = 0;
    stub_opens    = 1;
    stub_rejects  = 0;
    memset(ind, 0, sizeof(ind));
    memset(fake, 0, sizeof(fake));
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        for (int i = 0; i < FAKE_NUM; i++)
            fake[k][i].present = 1;
        (void) media_take_changed((media_kind_t) k);
    }
}

static void
test_invalid(void)
{
    reset();
    CHECK(media_drive_count(MEDIA_CASSETTE) == 1);
    CHECK(media_drive_count(MEDIA_RDISK) == FAKE_NUM);
    CHECK(media_drive_count(MEDIA_KIND_MAX) == 0);
    CHECK(media_mount(MEDIA_KIND_MAX, 0, "x.img", 0, NULL) == MEDIA_ERR_INVALID);
    CHECK(media_mount(MEDIA_RDISK, -1, "x.img", 0, NULL) == MEDIA_ERR_INVALID);
    CHECK(media_mount(MEDIA_RDISK, FAKE_NUM, "x.img", 0, NULL) == MEDIA_ERR_INVALID);
    CHECK(media_eject(MEDIA_CASSETTE, 1) == MEDIA_ERR_INVALID);
    CHECK(media_reload(MEDIA_CDROM, FAKE_NUM) == MEDIA_ERR_INVALID);
    media_changed(MEDIA_FLOPPY, FAKE_NUM);
    CHECK((mounts | ejects | reloads | saves | notifies) == 0);
    CHECK(media_take_changed(MEDIA_FLOPPY) == 0);
    CHECK(media_take_changed(MEDIA_KIND_MAX) == 0);
    CHECK(media_is_empty(MEDIA_KIND_MAX, 0) && !media_is_present(MEDIA_RDISK, FAKE_NUM));
}

static void
test_no_device(void)
{
    char buf[8] = "junk";

    reset();
    fake[MEDIA_RDISK][2].present = 0;
    CHECK(media_mount(MEDIA_RDISK, 2, "x.img", 0, NULL) == MEDIA_ERR_NO_DEVICE);
    CHECK(media_eject(MEDIA_RDISK, 2) == MEDIA_ERR_NO_DEVICE);
    CHECK(media_reload(MEDIA_RDISK, 2) == MEDIA_ERR_NO_DEVICE);
    CHECK((mounts | ejects | reloads | saves | notifies) == 0);
    CHECK(!strcmp(media_get_path(MEDIA_KIND_MAX, 0, buf, sizeof(buf)), ""));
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

    /* A kind without write protection never shows it. */
    reset();
    CHECK(media_mount(MEDIA_CDROM, 0, "disc.iso", 1, NULL) == MEDIA_OK);
    CHECK(!media_is_write_protected(MEDIA_CDROM, 0) && !(ind[IND_CDROM][0] & IND_WRITE_PROTECT));
}

static void
test_mount_failures(void)
{
    media_status_t st;

    reset();
    stub_result = FAT_IMAGE_FULL;
    CHECK(media_mount(MEDIA_RDISK, 0, "folder", 0, &st) == MEDIA_ERR_FOLDER);
    CHECK(st.fat_result == FAT_IMAGE_FULL);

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
    /* A driver that rejects an image ejects it on its own: reported, and media.c calls nothing more. */
    reset();
    stub_rejects = 1;
    CHECK(media_mount(MEDIA_RDISK, 3, "bad.img", 0, NULL) == MEDIA_ERR_LOAD);
    CHECK((mounts == 1) && (ejects == 1));
    CHECK(ind[IND_RDISK][3] & IND_EMPTY);
    CHECK(media_take_changed(MEDIA_RDISK) == (1u << 3));

    /* A guest eject: the driver changes its state, then reports it. */
    reset();
    fake[MEDIA_RDISK][3].open = 1;
    indicator_set(IND_RDISK, 3, IND_EMPTY, 0);
    fake[MEDIA_RDISK][3].open = 0;
    media_changed(MEDIA_RDISK, 3);
    CHECK((saves == 1) && (notifies == 1));
    CHECK(ind[IND_RDISK][3] & IND_EMPTY);

    /* Changes pile up until the frontend takes them. */
    media_changed(MEDIA_CDROM, 1);
    media_changed(MEDIA_CDROM, 3);
    CHECK(media_take_changed(MEDIA_RDISK) == (1u << 3));
    CHECK(media_take_changed(MEDIA_CDROM) == ((1u << 1) | (1u << 3)));
}

static void
test_reload(void)
{
    reset();
    CHECK(media_reload(MEDIA_FLOPPY, 0) == MEDIA_ERR_UNSUPPORTED);
    fake[MEDIA_CASSETTE][0].present = 0;
    CHECK(media_reload(MEDIA_CASSETTE, 0) == MEDIA_ERR_NO_DEVICE); /* checked before the kind */
    CHECK((reloads == 0) && (notifies == 0));

    /* Nothing to reload. */
    CHECK(media_reload(MEDIA_CDROM, 0) == MEDIA_ERR_LOAD);

    CHECK(media_mount(MEDIA_CDROM, 0, "disc.iso", 0, NULL) == MEDIA_OK);
    CHECK(media_eject(MEDIA_CDROM, 0) == MEDIA_OK);
    reloads = notifies = 0;
    CHECK(media_reload(MEDIA_CDROM, 0) == MEDIA_OK);
    CHECK((reloads == 1) && (notifies == 1));
    CHECK(!media_is_empty(MEDIA_CDROM, 0) && !(ind[IND_CDROM][0] & IND_EMPTY));
}

int
main(void)
{
    test_invalid();
    test_no_device();
    test_mount();
    test_mount_failures();
    test_driver_reports();
    test_reload();

    if (!failed)
        printf("media tests passed\n");
    return failed;
}
