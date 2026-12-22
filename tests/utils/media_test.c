/* media.c: checks, dispatch through the ops tables, result mapping and the follow-up of a change,
   and the series of images of a drive, with fake drivers and a fake directory, and the indicators,
   configuration and frontend stubbed out. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/fat_image.h>
#include <86box/ui.h>
#include <86box/indicator.h>
#include <86box/media.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/plat_dir.h>
#include <86box/thread.h>

#define FAKE_NUM 4

/* A fake drive. */
typedef struct {
    int  present;
    int  open; /* has a medium */
    int  wp;
    char path[MAX_IMAGE_PATH_LEN];
    char prev[MAX_IMAGE_PATH_LEN];
} fake_t;

static fake_t fake[MEDIA_KIND_MAX][MEDIA_MAX_DRIVES];

/* What the stubs saw. */
static int      mounts, ejects, reloads, saves, notifies;
static char     last_path[MAX_IMAGE_PATH_LEN];
static int      last_wp;
static uint32_t ind[IND_KIND_MAX][MEDIA_MAX_DRIVES];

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

/* The series lock: never held while anything outside media.c runs. */
static int locked;
static int mutexes;

mutex_t *thread_create_mutex(void) { mutexes++; return &locked; }
void     thread_close_mutex(mutex_t *mutex) { (void) mutex; mutexes--; }
int      thread_wait_mutex(mutex_t *mutex) { CHECK((mutex == &locked) && !locked); locked = 1; return 1; }
int      thread_release_mutex(mutex_t *mutex) { CHECK((mutex == &locked) && locked); locked = 0; return 1; }

/* The directory every image is in, "dir/"; NULL if it can't be read. */
static const char *const *dir_files;
static int                scans;
static void (*during_scan)(void); /* something another thread does meanwhile, once */

int
plat_dir_list_files(const char *path, char ***names)
{
    int count = 0;

    CHECK(!locked);
    scans++;
    if ((dir_files == NULL) || strcmp(path, "dir/"))
        return -1;
    while (dir_files[count] != NULL)
        count++;
    *names = (char **) calloc((size_t) count + 1, sizeof(char *));
    for (int i = 0; i < count; i++)
        (*names)[i] = strdup(dir_files[i]);

    if (during_scan != NULL) {
        void (*what)(void) = during_scan;
        during_scan        = NULL;
        what();
    }
    return count;
}

void
plat_dir_free_list(char **names, int count)
{
    for (int i = 0; i < count; i++)
        free(names[i]);
    free(names);
}

int
path_abs(char *path)
{
#ifdef _WIN32
    return (path[0] != '\0') && ((path[1] == ':') || (path[0] == '\\') || (path[0] == '/'));
#else
    return path[0] == '/';
#endif
}

/* The only playlist there is. */
static const char *m3u_path;
static const char *m3u_text;
static int         m3u_reads;

FILE *
plat_fopen(const char *path, const char *mode)
{
    CHECK(!locked);
    m3u_reads++;
    if ((m3u_path == NULL) || strcmp(path, m3u_path) || strcmp(mode, "rb"))
        return NULL;

    FILE *fp = tmpfile();
    CHECK(fp != NULL);
    fwrite(m3u_text, 1, strlen(m3u_text), fp);
    rewind(fp);
    return fp;
}

/* What the configuration would have for floppy drive 0, as of the last save. */
static char saved_playlist[MAX_IMAGE_PATH_LEN];
static int  saved_index;

/* What the next and previous entries of the menu show for floppy drive 0, as of the last notification. */
static char menu_next[MAX_IMAGE_PATH_LEN];
static char menu_previous[MAX_IMAGE_PATH_LEN];
static char menu_source[MAX_IMAGE_PATH_LEN]; /* and the image history */

void
config_save(void)
{
    const int reads = m3u_reads;

    CHECK(!locked);
    saves++;
    saved_index = -1;
    (void) media_get_playlist(MEDIA_FLOPPY, 0, saved_playlist, sizeof(saved_playlist), &saved_index);
    CHECK(m3u_reads == reads);
}

void
ui_notify(int what)
{
    CHECK(!locked);
    if (what != UI_NOTIFY_MEDIA)
        return;
    notifies++;
    (void) media_get_adjacent(MEDIA_FLOPPY, 0, 1, menu_next, sizeof(menu_next));
    (void) media_get_adjacent(MEDIA_FLOPPY, 0, -1, menu_previous, sizeof(menu_previous));
    (void) media_get_source(MEDIA_FLOPPY, 0, menu_source, sizeof(menu_source));
}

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

    CHECK(!locked);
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

    CHECK(!locked);
    mounts++;
    snprintf(last_path, sizeof(last_path), "%s", path);
    last_wp = wp;
    if (left_out)
        *left_out = stub_left_out;
    if (stub_result == FAT_IMAGE_OK) {
        /* Like the real ones. */
        if (wp && (kind != MEDIA_CDROM) && (kind != MEDIA_CARTRIDGE) && strncmp(path, "wp://", 5))
            snprintf(f->path, sizeof(f->path), "wp://%s", path);
        else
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
FAKE_DRIVER(cdrom, MEDIA_CDROM, MEDIA_MAX_DRIVES)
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
    dir_files     = NULL;
    scans         = 0;
    during_scan   = NULL;
    m3u_path      = NULL;
    m3u_reads     = 0;
    memset(ind, 0, sizeof(ind));
    memset(fake, 0, sizeof(fake));
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        for (int i = 0; i < media_drive_count((media_kind_t) k); i++) {
            fake[k][i].present = 1;
            media_reset_series((media_kind_t) k, i);
        }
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
    CHECK(media_reload(MEDIA_CDROM, MEDIA_MAX_DRIVES) == MEDIA_ERR_INVALID);
    media_changed(MEDIA_FLOPPY, FAKE_NUM);
    CHECK((mounts | ejects | reloads | saves | notifies) == 0);
    CHECK(media_take_changed(MEDIA_FLOPPY).bits[0] == 0);
    CHECK(media_take_changed(MEDIA_KIND_MAX).bits[0] == 0);
    CHECK(media_is_empty(MEDIA_KIND_MAX, 0) && !media_is_present(MEDIA_RDISK, FAKE_NUM));
}

static void
test_high_drives(void)
{
    const int ids[] = { 15, 16, 31, 32, 63, 64, MEDIA_MAX_DRIVES - 1 };
    int       expected[MEDIA_MAX_DRIVES] = { 0 };
    char      path[32], buf[32];

    reset();
    CHECK(media_drive_count(MEDIA_CDROM) == MEDIA_MAX_DRIVES);
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        const int id = ids[i];
        snprintf(path, sizeof(path), "disc%d.iso", id);
        CHECK(media_mount(MEDIA_CDROM, id, path, 0, NULL) == MEDIA_OK);
        expected[id] = 1;
    }

    media_changes_t changes = media_take_changed(MEDIA_CDROM);
    for (int id = 0; id < MEDIA_MAX_DRIVES; id++) {
        CHECK(media_was_changed(&changes, id) == expected[id]);
        CHECK(((SB_CDROM | id) & ~SB_INDEX_MASK) == SB_CDROM);
        CHECK(((SB_CDROM | id) & SB_INDEX_MASK) == id);
        if (expected[id]) {
            snprintf(path, sizeof(path), "disc%d.iso", id);
            CHECK(!strcmp(media_get_source(MEDIA_CDROM, id, buf, sizeof(buf)), path));
        }
    }
    changes = media_take_changed(MEDIA_CDROM);
    for (int id = 0; id < MEDIA_MAX_DRIVES; id++)
        CHECK(!media_was_changed(&changes, id));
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
    CHECK(media_take_changed(MEDIA_RDISK).bits[0] == (1u << 1));
    CHECK(media_take_changed(MEDIA_RDISK).bits[0] == 0);
    CHECK(!strcmp(media_get_path(MEDIA_RDISK, 1, buf, sizeof(buf)), "wp://a.img"));
    CHECK(!media_is_empty(MEDIA_RDISK, 1) && media_is_write_protected(MEDIA_RDISK, 1));

    /* Ejecting clears the drive, and write protection no longer shows. */
    CHECK(media_eject(MEDIA_RDISK, 1) == MEDIA_OK);
    CHECK(ejects == 1);
    CHECK(ind[IND_RDISK][1] & IND_EMPTY);
    CHECK(!(ind[IND_RDISK][1] & IND_WRITE_PROTECT));
    CHECK(media_take_changed(MEDIA_RDISK).bits[0] == (1u << 1));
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
    CHECK(media_take_changed(MEDIA_RDISK).bits[0] == (1u << 3));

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
    CHECK(media_take_changed(MEDIA_RDISK).bits[0] == (1u << 3));
    CHECK(media_take_changed(MEDIA_CDROM).bits[0] == ((1u << 1) | (1u << 3)));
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

static const char *const three_disks[] = { "d1.img", "d2.img", "d3.img", "other.img", NULL };
static const char *const five_disks[]  = { "d1.img", "d2.img", "d3.img", "d4.img", "d5.img", NULL };

static media_result_t
mount(const char *path)
{
    return media_mount(MEDIA_FLOPPY, 0, path, 0, NULL);
}

static media_result_t
step(int dir)
{
    return media_step(MEDIA_FLOPPY, 0, dir, NULL);
}

/* Checks the neighbours in floppy drive 0, "" for none. */
static int
adjacent(const char *previous, const char *next)
{
    char      buf[MAX_IMAGE_PATH_LEN];
    const int has_previous = media_get_adjacent(MEDIA_FLOPPY, 0, -1, buf, sizeof(buf));
    const int ok           = !strcmp(buf, previous) && (has_previous == (previous[0] != 0));
    const int has_next     = media_get_adjacent(MEDIA_FLOPPY, 0, 1, buf, sizeof(buf));

    return ok && !strcmp(buf, next) && (has_next == (next[0] != 0));
}

static int
menu_shows(const char *previous, const char *next)
{
    return !strcmp(menu_previous, previous) && !strcmp(menu_next, next);
}

static void
test_step(void)
{
    media_status_t st = { -1, -1 };
    char           buf[MAX_IMAGE_PATH_LEN] = "junk";

    reset();
    dir_files = three_disks;
    CHECK(media_step(MEDIA_KIND_MAX, 0, 1, &st) == MEDIA_ERR_INVALID);
    CHECK((st.fat_result == FAT_IMAGE_OK) && (st.left_out == 0));
    CHECK(media_step(MEDIA_FLOPPY, FAKE_NUM, 1, NULL) == MEDIA_ERR_INVALID);
    CHECK(!media_get_adjacent(MEDIA_KIND_MAX, 0, 1, buf, sizeof(buf)) && !buf[0]);
    media_refresh_series(MEDIA_KIND_MAX, 0);
    media_reset_series(MEDIA_FLOPPY, -1);
    fake[MEDIA_FLOPPY][1].present = 0;
    CHECK(media_step(MEDIA_FLOPPY, 1, 1, NULL) == MEDIA_ERR_NO_DEVICE);

    /* An empty drive has no series. */
    CHECK(step(1) == MEDIA_ERR_NO_ADJACENT);
    CHECK((mounts == 0) && (notifies == 0) && (scans == 0));

    CHECK(mount("dir/d1.img") == MEDIA_OK);
    CHECK(adjacent("", "dir/d2.img") && menu_shows("", "dir/d2.img"));
    /* At the end nothing happens. */
    mounts = notifies = 0;
    CHECK(step(-1) == MEDIA_ERR_NO_ADJACENT);
    CHECK((mounts == 0) && (notifies == 0) && adjacent("", "dir/d2.img"));

    stub_left_out = FAT_IMAGE_LEFT_OUT_SPACE;
    CHECK(media_step(MEDIA_FLOPPY, 0, 1, &st) == MEDIA_OK);
    CHECK(st.left_out == FAT_IMAGE_LEFT_OUT_SPACE);
    CHECK((mounts == 1) && (notifies == 1) && !strcmp(last_path, "dir/d2.img"));
    /* The menu looked while the driver was mounting, and the position was there already. */
    CHECK(menu_shows("dir/d1.img", "dir/d3.img"));
    CHECK(step(1) == MEDIA_OK);
    CHECK(menu_shows("dir/d2.img", ""));
    CHECK(step(1) == MEDIA_ERR_NO_ADJACENT);
    CHECK(step(-1) == MEDIA_OK);
    CHECK(!strcmp(last_path, "dir/d2.img"));

    /* One series per drive. */
    CHECK(media_mount(MEDIA_FLOPPY, 2, "dir/d3.img", 0, NULL) == MEDIA_OK);
    CHECK(media_mount(MEDIA_CDROM, 0, "dir/other.img", 0, NULL) == MEDIA_OK);
    CHECK(media_step(MEDIA_CDROM, 0, 1, NULL) == MEDIA_ERR_NO_ADJACENT);
    CHECK(media_step(MEDIA_FLOPPY, 2, 1, NULL) == MEDIA_ERR_NO_ADJACENT);
    CHECK(adjacent("dir/d1.img", "dir/d3.img"));
    CHECK(mutexes == 1);
}

static void
test_series_refresh(void)
{
    reset();
    dir_files = three_disks;
    CHECK(mount("dir/d3.img") == MEDIA_OK);
    CHECK(adjacent("dir/d2.img", ""));

    /* Finds new files, and tells nobody. */
    mounts = notifies = saves = 0;
    dir_files = five_disks;
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK(adjacent("dir/d2.img", "dir/d4.img"));
    CHECK((mounts == 0) && (notifies == 0) && (saves == 0) && !media_take_changed(MEDIA_CDROM).bits[0]);
    /* So does a step on its own. */
    dir_files = three_disks;
    media_refresh_series(MEDIA_FLOPPY, 0);
    dir_files = five_disks;
    CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "dir/d4.img"));

    /* The current file is gone, or the directory: the series stays. */
    dir_files = three_disks;
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK(adjacent("dir/d3.img", "dir/d5.img"));
    dir_files = NULL;
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK(adjacent("dir/d3.img", "dir/d5.img"));
    CHECK((step(-1) == MEDIA_OK) && !strcmp(last_path, "dir/d3.img"));
}

static void
mount_other(void)
{
    static const char *const others[] = { "x1.img", "x2.img", NULL };

    dir_files = others;
    (void) mount("dir/x1.img");
}

static void
test_series_race(void)
{
    /* Another image is mounted while the directory is read: what was read is dropped. */
    reset();
    dir_files = three_disks;
    CHECK(mount("dir/d1.img") == MEDIA_OK);
    during_scan = mount_other;
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK(adjacent("", "dir/x2.img"));

    /* The same for the first use of an image from the configuration. */
    reset();
    dir_files = three_disks;
    snprintf(fake[MEDIA_FLOPPY][0].path, MAX_IMAGE_PATH_LEN, "dir/d1.img");
    during_scan = mount_other;
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK(adjacent("", "dir/x2.img"));
}

static void
test_series_config(void)
{
    /* An image that was never mounted through media.c. */
    reset();
    dir_files = three_disks;
    snprintf(fake[MEDIA_FLOPPY][0].path, MAX_IMAGE_PATH_LEN, "wp://dir/d2.img");
    fake[MEDIA_FLOPPY][0].open = 1;
    CHECK(adjacent("dir/d1.img", "dir/d3.img"));
    CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "wp://dir/d3.img"));

    /* Ejected before anyone asked. */
    for (int empty_path = 0; empty_path < 2; empty_path++) {
        reset();
        dir_files = three_disks;
        snprintf(fake[MEDIA_FLOPPY][0].path, MAX_IMAGE_PATH_LEN, "dir/d2.img");
        CHECK((empty_path ? mount("") : media_eject(MEDIA_FLOPPY, 0)) == MEDIA_OK);
        CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "dir/d3.img"));
    }

    /* Replaced by a settings change: the new image counts after a reset, with its own prefix. */
    reset();
    dir_files = three_disks;
    CHECK(media_mount(MEDIA_FLOPPY, 0, "wp://dir/d1.img", 1, NULL) == MEDIA_OK);
    snprintf(fake[MEDIA_FLOPPY][0].path, MAX_IMAGE_PATH_LEN, "dir/d3.img");
    media_reset_series(MEDIA_FLOPPY, 0);
    CHECK(adjacent("dir/d2.img", ""));
    CHECK((step(-1) == MEDIA_OK) && !strcmp(last_path, "dir/d2.img") && !last_wp);
}

static void
test_series_eject(void)
{
    reset();
    dir_files = three_disks;
    CHECK(mount("dir/d1.img") == MEDIA_OK);
    CHECK(media_eject(MEDIA_FLOPPY, 0) == MEDIA_OK);
    CHECK(menu_shows("", "dir/d2.img"));
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "dir/d2.img"));

    /* An eject by the guest is the same. */
    fake_eject(MEDIA_FLOPPY, 0);
    CHECK(adjacent("dir/d1.img", "dir/d3.img"));
}

static void
test_series_failed_step(void)
{
    media_status_t st;

    /* An image that doesn't open leaves the drive empty, and can be stepped past. */
    reset();
    dir_files = three_disks;
    CHECK(mount("dir/d1.img") == MEDIA_OK);
    stub_rejects = 1;
    CHECK(step(1) == MEDIA_ERR_LOAD);
    CHECK(media_is_empty(MEDIA_FLOPPY, 0) && menu_shows("dir/d1.img", "dir/d3.img"));
    stub_rejects = 0;
    CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "dir/d3.img"));

    /* A folder or archive that can't be built leaves the old disk in. The position is on the one that failed
       all the same, so the previous one is the disk that is still in the drive. */
    reset();
    dir_files = three_disks;
    CHECK(mount("dir/d1.img") == MEDIA_OK);
    stub_result = FAT_IMAGE_FULL;
    notifies    = 0;
    CHECK(media_step(MEDIA_FLOPPY, 0, 1, &st) == MEDIA_ERR_FOLDER);
    CHECK(st.fat_result == FAT_IMAGE_FULL);
    CHECK(!strcmp(fake[MEDIA_FLOPPY][0].path, "dir/d1.img"));
    CHECK((notifies == 1) && menu_shows("dir/d1.img", "dir/d3.img"));
    stub_result = FAT_IMAGE_OK;
    CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "dir/d3.img"));

    /* A manual mount that fails with the drive empty: its set counts, as after a failed step. */
    stub_rejects = 1;
    dir_files    = five_disks;
    CHECK(mount("dir/d4.img") == MEDIA_ERR_LOAD);
    CHECK(adjacent("dir/d3.img", "dir/d5.img"));
}

static void
test_series_restore(void)
{
    static const char *const both[] = { "d1.img", "d2.img", "d3.img", "a1.zip", "a2.zip", NULL };

    reset();
    dir_files = both;
    CHECK(media_mount(MEDIA_FLOPPY, 0, "wp://dir/d2.img", 0, NULL) == MEDIA_OK);
    stub_result = FAT_IMAGE_FULL;
    CHECK(mount("dir/a1.zip") == MEDIA_ERR_FOLDER);
    /* The old disk is still in, with its series, prefix included, and the menu knows. */
    CHECK(adjacent("dir/d1.img", "dir/d3.img") && menu_shows("dir/d1.img", "dir/d3.img"));
    stub_result = FAT_IMAGE_OK;
    CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "wp://dir/d3.img"));

    /* With nothing in the drive there is nothing to go back to. */
    CHECK(media_eject(MEDIA_FLOPPY, 0) == MEDIA_OK);
    stub_result = FAT_IMAGE_FULL;
    CHECK(mount("dir/a1.zip") == MEDIA_ERR_FOLDER);
    CHECK(adjacent("", "dir/a2.zip"));
}

static void
test_series_prefix(void)
{
    static const char *const prefixes[] = { "wp://", "hsf://", "udf://" };
    char                     path[MAX_IMAGE_PATH_LEN];

    for (int i = 0; i < 3; i++) {
        reset();
        dir_files = three_disks;
        snprintf(path, sizeof(path), "%sdir/d1.img", prefixes[i]);
        CHECK(media_mount(MEDIA_CDROM, 0, path, 0, NULL) == MEDIA_OK);
        for (int disc = 2; disc <= 3; disc++) {
            CHECK(media_step(MEDIA_CDROM, 0, 1, NULL) == MEDIA_OK);
            snprintf(path, sizeof(path), "%sdir/d%d.img", prefixes[i], disc);
            CHECK(!strcmp(last_path, path));
        }
        /* Without the prefix, for the menu. */
        CHECK(media_get_adjacent(MEDIA_CDROM, 0, -1, path, sizeof(path)) && !strcmp(path, "dir/d2.img"));
    }

    /* The wp argument goes with every image as well. */
    reset();
    dir_files = three_disks;
    CHECK(media_mount(MEDIA_FLOPPY, 0, "dir/d1.img", 1, NULL) == MEDIA_OK);
    CHECK((step(1) == MEDIA_OK) && (last_wp == 1));
    CHECK((step(1) == MEDIA_OK) && (last_wp == 1));

    /* An image that turned out to be read-only doesn't make the others write-protected. */
    CHECK(mount("dir/d1.img") == MEDIA_OK);
    fake[MEDIA_FLOPPY][0].wp = 1;
    CHECK(media_is_write_protected(MEDIA_FLOPPY, 0));
    CHECK((step(1) == MEDIA_OK) && (last_wp == 0) && !strcmp(last_path, "dir/d2.img"));

    /* A host drive has no series, and takes the place of the one before. */
    scans = 0;
    CHECK(mount("ioctl://dir/d1.img") == MEDIA_OK);
    CHECK(adjacent("", "") && (step(1) == MEDIA_ERR_NO_ADJACENT) && (scans == 0));
}

/* The path of what is in floppy drive 0, and what it was mounted as. */
static int
drive_has(const char *path, const char *source)
{
    char buf[MAX_IMAGE_PATH_LEN];
    int  ok = !strcmp(fake[MEDIA_FLOPPY][0].path, path) &&
        !strcmp(media_get_source(MEDIA_FLOPPY, 0, buf, sizeof(buf)), source);

    if (!ok)
        fprintf(stderr, "has %s from %s\n", fake[MEDIA_FLOPPY][0].path, buf);
    return ok;
}

static void
playlist(const char *text)
{
    reset();
    dir_files = three_disks;
    m3u_path  = "dir/set.m3u";
    m3u_text  = text;
}

static void
test_playlist(void)
{
    /* d1.img and d2.img are also a numbered set, which must not matter. */
    playlist("d2.img\nx.img\n/abs/d1.img\n");
    CHECK(mount("dir/set.m3u") == MEDIA_OK);
    CHECK((mounts == 1) && !strcmp(last_path, "dir/d2.img"));
    CHECK(menu_shows("", "dir/x.img") && !strcmp(menu_source, "dir/set.m3u"));
    CHECK(!strcmp(saved_playlist, "dir/set.m3u") && (saved_index == 0));

    CHECK(step(1) == MEDIA_OK);
    CHECK(drive_has("dir/x.img", "dir/set.m3u") && menu_shows("dir/d2.img", "/abs/d1.img"));
    /* Saved by the driver's report, so with the new position. */
    CHECK((saves == 2) && !strcmp(saved_playlist, "dir/set.m3u") && (saved_index == 1));
    CHECK(step(1) == MEDIA_OK);
    CHECK(drive_has("/abs/d1.img", "dir/set.m3u") && menu_shows("dir/x.img", ""));
    CHECK(step(1) == MEDIA_ERR_NO_ADJACENT);

    /* Read once, and the directory never. */
    m3u_text = "other.img\n";
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK(adjacent("dir/x.img", "") && (m3u_reads == 1) && (scans == 0));
    m3u_path = NULL;
    CHECK((step(-1) == MEDIA_OK) && drive_has("dir/x.img", "dir/set.m3u"));

    /* Ejected: nothing in the drive, but the playlist is still there. */
    CHECK(media_eject(MEDIA_FLOPPY, 0) == MEDIA_OK);
    CHECK(drive_has("", "") && !strcmp(saved_playlist, "dir/set.m3u") && (saved_index == 1));
    CHECK((step(-1) == MEDIA_OK) && drive_has("dir/d2.img", "dir/set.m3u"));

    /* Another image takes its place. */
    CHECK(mount("dir/other.img") == MEDIA_OK);
    CHECK(drive_has("dir/other.img", "dir/other.img") && adjacent("", "") && !saved_playlist[0] && (saved_index == -1));
}

static void
test_playlist_prefix(void)
{
    playlist("a.img\nb.img\n");
    CHECK(mount("wp://dir/set.m3u") == MEDIA_OK);
    CHECK(drive_has("wp://dir/a.img", "wp://dir/set.m3u") && !strcmp(saved_playlist, "wp://dir/set.m3u"));
    CHECK((step(1) == MEDIA_OK) && drive_has("wp://dir/b.img", "wp://dir/set.m3u"));

    /* The wp argument ends up in the paths as the drivers do it, so that the history can do without it. */
    CHECK(media_mount(MEDIA_FLOPPY, 0, "dir/set.m3u", 1, NULL) == MEDIA_OK);
    CHECK(!strcmp(last_path, "dir/a.img") && last_wp);
    CHECK(drive_has("wp://dir/a.img", "wp://dir/set.m3u") && !strcmp(saved_playlist, "wp://dir/set.m3u"));
    CHECK((step(1) == MEDIA_OK) && last_wp && drive_has("wp://dir/b.img", "wp://dir/set.m3u"));

    m3u_path = "dir/SET.M3U";
    CHECK(media_mount(MEDIA_CDROM, 0, "udf://dir/SET.M3U", 1, NULL) == MEDIA_OK);
    CHECK(!strcmp(last_path, "udf://dir/a.img"));
    CHECK((media_step(MEDIA_CDROM, 0, 1, NULL) == MEDIA_OK) && !strcmp(last_path, "udf://dir/b.img"));
    CHECK(!strcmp(media_get_source(MEDIA_CDROM, 0, last_path, sizeof(last_path)), "udf://dir/SET.M3U"));
}

static void
test_playlist_failures(void)
{
    media_status_t st = { -1, -1 };

    playlist("a.img\nb.img\n");
    CHECK(media_mount(MEDIA_FLOPPY, FAKE_NUM, "dir/set.m3u", 0, NULL) == MEDIA_ERR_INVALID);
    fake[MEDIA_FLOPPY][1].present = 0;
    CHECK(media_mount(MEDIA_FLOPPY, 1, "dir/set.m3u", 0, NULL) == MEDIA_ERR_NO_DEVICE);

    /* Can't be read, or has nothing in it: nothing happens, to a numbered set and to a playlist. */
    for (int from_playlist = 0; from_playlist < 2; from_playlist++) {
        const char *const first  = from_playlist ? "dir/set.m3u" : "dir/d1.img";
        const char *const second = from_playlist ? "dir/b.img" : "dir/d2.img";

        playlist("a.img\nb.img\nc.img\n");
        CHECK((mount(first) == MEDIA_OK) && (step(1) == MEDIA_OK) && drive_has(second, first));
        mounts = ejects = saves = notifies = 0;
        CHECK(media_mount(MEDIA_FLOPPY, 0, "dir/missing.m3u", 0, &st) == MEDIA_ERR_PLAYLIST);
        CHECK((st.fat_result == FAT_IMAGE_OK) && (st.left_out == 0));
        m3u_text = "#EXTM3U\n";
        CHECK(mount("wp://dir/set.m3u") == MEDIA_ERR_PLAYLIST);
        CHECK((mounts | ejects | saves | notifies) == 0);
        CHECK(drive_has(second, first));
        CHECK(from_playlist ? adjacent("dir/a.img", "dir/c.img") : adjacent("dir/d1.img", "dir/d3.img"));
        CHECK((step(1) == MEDIA_OK) && drive_has(from_playlist ? "dir/c.img" : "dir/d3.img", first));
    }

    /* An image of it that doesn't open can be stepped past, the first one too. */
    playlist("a.img\nb.img\nc.img\n");
    stub_rejects = 1;
    CHECK((mount("dir/set.m3u") == MEDIA_ERR_LOAD) && drive_has("", "") && menu_shows("", "dir/b.img"));
    CHECK((step(1) == MEDIA_ERR_LOAD) && menu_shows("dir/a.img", "dir/c.img") && (saved_index == 1));
    stub_rejects = 0;
    CHECK((step(1) == MEDIA_OK) && drive_has("dir/c.img", "dir/set.m3u"));

    /* A folder that can't be built leaves the old disk in, and with it the playlist and the source. */
    playlist("a.img\nb.img\n");
    CHECK((mount("wp://dir/set.m3u") == MEDIA_OK) && (step(1) == MEDIA_OK));
    stub_result = FAT_IMAGE_FULL;
    CHECK(mount("dir/other.img") == MEDIA_ERR_FOLDER);
    CHECK(drive_has("wp://dir/b.img", "wp://dir/set.m3u") && adjacent("dir/a.img", ""));
    CHECK(!strcmp(menu_source, "wp://dir/set.m3u"));
    stub_result = FAT_IMAGE_OK;
    CHECK((step(-1) == MEDIA_OK) && drive_has("wp://dir/a.img", "wp://dir/set.m3u"));

    /* The same for the source of a numbered set, with a playlist that fails. */
    playlist("folder1\nfolder2\n");
    CHECK((mount("dir/d1.img") == MEDIA_OK) && (step(1) == MEDIA_OK));
    stub_result = FAT_IMAGE_FULL;
    CHECK(mount("dir/set.m3u") == MEDIA_ERR_FOLDER);
    CHECK(drive_has("dir/d2.img", "dir/d1.img") && adjacent("dir/d1.img", "dir/d3.img"));
    media_changed(MEDIA_FLOPPY, 0);
    CHECK(!saved_playlist[0]);
}

/* Restores the playlist as when the configuration is loaded, with the image already there. */
static void
restore(const char *image, const char *path, int index)
{
    playlist("a.img\nb.img\na.img\nc.img\n");
    snprintf(fake[MEDIA_FLOPPY][0].path, MAX_IMAGE_PATH_LEN, "%s", image);
    fake[MEDIA_FLOPPY][0].open = (image[0] != 0);
    media_set_playlist(MEDIA_FLOPPY, 0, path, index);
    CHECK((mounts == 0) && (saves == 0) && (notifies == 0));
}

static void
test_playlist_config(void)
{
    char buf[MAX_IMAGE_PATH_LEN] = "junk";
    int  index                   = 7;

    CHECK(!media_get_playlist(MEDIA_KIND_MAX, 0, buf, sizeof(buf), &index) && !buf[0] && (index == 7));
    media_set_playlist(MEDIA_FLOPPY, FAKE_NUM, "dir/set.m3u", 0);

    restore("dir/b.img", "dir/set.m3u", 1);
    CHECK(drive_has("dir/b.img", "dir/set.m3u") && adjacent("dir/a.img", "dir/a.img"));
    CHECK(media_get_playlist(MEDIA_FLOPPY, 0, buf, sizeof(buf), &index) && !strcmp(buf, "dir/set.m3u") && (index == 1));
    CHECK((step(1) == MEDIA_OK) && drive_has("dir/a.img", "dir/set.m3u") && (saved_index == 2));

    /* The prefix. */
    restore("wp://dir/b.img", "wp://dir/set.m3u", 1);
    CHECK(drive_has("wp://dir/b.img", "wp://dir/set.m3u"));
    CHECK((step(1) == MEDIA_OK) && !strcmp(last_path, "wp://dir/a.img"));

    /* An image that is in it twice: where the index says. */
    restore("dir/a.img", "dir/set.m3u", 2);
    CHECK(adjacent("dir/b.img", "dir/c.img"));
    /* The image wins over the index, also one that is out of range. */
    restore("dir/a.img", "dir/set.m3u", 1);
    CHECK(adjacent("", "dir/b.img"));
    restore("dir/c.img", "dir/set.m3u", -5);
    CHECK(adjacent("dir/a.img", ""));
    /* As the configuration writes it. */
    restore("dir/sub/../b.img", "dir/set.m3u", 0);
    CHECK(adjacent("dir/a.img", "dir/a.img"));

    /* Not in it: only the image counts. */
    restore("dir/d2.img", "dir/set.m3u", 1);
    CHECK(drive_has("dir/d2.img", "dir/d2.img") && adjacent("dir/d1.img", "dir/d3.img"));
    CHECK(!media_get_playlist(MEDIA_FLOPPY, 0, buf, sizeof(buf), &index));

    /* Ejected. */
    restore("", "dir/set.m3u", 1);
    CHECK(drive_has("", "") && adjacent("dir/a.img", "dir/a.img"));
    CHECK((step(1) == MEDIA_OK) && drive_has("dir/a.img", "dir/set.m3u"));
    restore("", "dir/set.m3u", 4);
    CHECK(adjacent("", "") && !media_get_playlist(MEDIA_FLOPPY, 0, buf, sizeof(buf), &index));
    restore("", "dir/set.m3u", -1);
    CHECK(adjacent("", ""));

    /* Can't be read, or isn't one. */
    restore("dir/d2.img", "dir/missing.m3u", 1);
    CHECK(drive_has("dir/d2.img", "dir/d2.img") && adjacent("dir/d1.img", "dir/d3.img"));
    restore("dir/d2.img", "dir/d1.img", 0);
    CHECK(drive_has("dir/d2.img", "dir/d2.img") && adjacent("dir/d1.img", "dir/d3.img"));

    /* None: forgets the series. */
    restore("dir/b.img", "dir/set.m3u", 1);
    media_set_playlist(MEDIA_FLOPPY, 0, NULL, 0);
    CHECK(adjacent("", "") && drive_has("dir/b.img", "dir/b.img"));
    restore("dir/b.img", "", 1);
    CHECK(adjacent("", ""));

    /* The image was replaced by a settings change. */
    restore("dir/b.img", "dir/set.m3u", 1);
    snprintf(fake[MEDIA_FLOPPY][0].path, MAX_IMAGE_PATH_LEN, "dir/d1.img");
    media_reset_series(MEDIA_FLOPPY, 0);
    CHECK(!media_get_playlist(MEDIA_FLOPPY, 0, buf, sizeof(buf), &index));
    CHECK(drive_has("dir/d1.img", "dir/d1.img") && adjacent("", "dir/d2.img"));
}

/* An image from the command line, over one from the configuration that is from another playlist. */
static void
test_prepare(void)
{
    char *const path = fake[MEDIA_FLOPPY][0].path;

    CHECK(!media_prepare(MEDIA_FLOPPY, FAKE_NUM, "dir/d1.img", path, MAX_IMAGE_PATH_LEN));

    restore("dir/b.img", "dir/set.m3u", 1);
    m3u_path = "dir/new.m3u";
    m3u_text = "x.img\ny.img\n";
    CHECK(media_prepare(MEDIA_FLOPPY, 0, "wp://dir/new.m3u", path, MAX_IMAGE_PATH_LEN));
    CHECK((mounts == 0) && (saves == 0) && (notifies == 0));
    CHECK(drive_has("wp://dir/x.img", "wp://dir/new.m3u") && adjacent("", "dir/y.img"));
    CHECK((step(1) == MEDIA_OK) && drive_has("wp://dir/y.img", "wp://dir/new.m3u") && (saved_index == 1));

    /* Can't be read: everything stays. */
    restore("dir/b.img", "dir/set.m3u", 1);
    CHECK(!media_prepare(MEDIA_FLOPPY, 0, "dir/missing.m3u", path, MAX_IMAGE_PATH_LEN));
    CHECK(drive_has("dir/b.img", "dir/set.m3u") && adjacent("dir/a.img", "dir/a.img"));

    /* A plain image: the playlist is gone. */
    CHECK(media_prepare(MEDIA_FLOPPY, 0, "dir/d2.img", path, MAX_IMAGE_PATH_LEN));
    CHECK(drive_has("dir/d2.img", "dir/d2.img") && adjacent("dir/d1.img", "dir/d3.img"));
}

static void
test_source(void)
{
    char buf[MAX_IMAGE_PATH_LEN] = "junk";

    CHECK(!media_get_source(MEDIA_KIND_MAX, 0, buf, sizeof(buf))[0]);

    /* The image first mounted, all the way. */
    reset();
    dir_files = three_disks;
    CHECK(drive_has("", ""));
    CHECK((mount("dir/d2.img") == MEDIA_OK) && !strcmp(menu_source, "dir/d2.img"));
    CHECK((step(1) == MEDIA_OK) && !strcmp(menu_source, "dir/d2.img") && drive_has("dir/d3.img", "dir/d2.img"));
    CHECK((step(-1) == MEDIA_OK) && (step(-1) == MEDIA_OK) && drive_has("dir/d1.img", "dir/d2.img"));
    media_refresh_series(MEDIA_FLOPPY, 0);
    dir_files = five_disks;
    media_refresh_series(MEDIA_FLOPPY, 0);
    CHECK(drive_has("dir/d1.img", "dir/d2.img"));
    CHECK((media_eject(MEDIA_FLOPPY, 0) == MEDIA_OK) && !menu_source[0] && drive_has("", ""));
    CHECK((step(1) == MEDIA_OK) && drive_has("dir/d2.img", "dir/d2.img"));
    CHECK((step(1) == MEDIA_OK) && drive_has("dir/d3.img", "dir/d2.img"));
    stub_rejects = 1;
    CHECK((step(1) == MEDIA_ERR_LOAD) && drive_has("", ""));
    stub_rejects = 0;
    CHECK((step(1) == MEDIA_OK) && drive_has("dir/d5.img", "dir/d2.img"));
    /* Another disk of the set by hand starts over. */
    CHECK((mount("dir/d4.img") == MEDIA_OK) && drive_has("dir/d4.img", "dir/d4.img"));
    CHECK((step(1) == MEDIA_OK) && drive_has("dir/d5.img", "dir/d4.img"));

    /* Ejected before the first step: still what was mounted, with the write protection. */
    CHECK(media_mount(MEDIA_FLOPPY, 0, "dir/d1.img", 1, NULL) == MEDIA_OK);
    CHECK(drive_has("wp://dir/d1.img", "wp://dir/d1.img"));
    CHECK((media_eject(MEDIA_FLOPPY, 0) == MEDIA_OK) && (step(1) == MEDIA_OK));
    CHECK(drive_has("wp://dir/d2.img", "wp://dir/d1.img"));

    /* A failed folder step leaves the old disk in. */
    stub_result = FAT_IMAGE_FULL;
    CHECK((step(1) == MEDIA_ERR_FOLDER) && drive_has("wp://dir/d2.img", "wp://dir/d1.img"));

    /* From the configuration: the image, also after the first step. */
    reset();
    dir_files = three_disks;
    snprintf(fake[MEDIA_FLOPPY][0].path, MAX_IMAGE_PATH_LEN, "wp://dir/d2.img");
    fake[MEDIA_FLOPPY][0].open = 1;
    CHECK(drive_has("wp://dir/d2.img", "wp://dir/d2.img"));
    CHECK((step(1) == MEDIA_OK) && !strcmp(menu_source, "wp://dir/d2.img"));
    CHECK(drive_has("wp://dir/d3.img", "wp://dir/d2.img"));
    /* No such step, no source. */
    reset();
    dir_files = three_disks;
    CHECK((mount("dir/d3.img") == MEDIA_OK) && (step(1) == MEDIA_ERR_NO_ADJACENT));
    CHECK(drive_has("dir/d3.img", "dir/d3.img"));

    /* A host drive. */
    CHECK((mount("ioctl://dir/d1.img") == MEDIA_OK) && drive_has("ioctl://dir/d1.img", "ioctl://dir/d1.img"));
}

static void
test_source_reload(void)
{
    char buf[MAX_IMAGE_PATH_LEN];

    reset();
    dir_files = three_disks;
#define SOURCE() media_get_source(MEDIA_CDROM, 0, buf, sizeof(buf))
    /* The disc goes back in: still from where it was. */
    CHECK(media_mount(MEDIA_CDROM, 0, "dir/d1.img", 0, NULL) == MEDIA_OK);
    CHECK(media_step(MEDIA_CDROM, 0, 1, NULL) == MEDIA_OK);
    CHECK(media_eject(MEDIA_CDROM, 0) == MEDIA_OK);
    CHECK(!SOURCE()[0]);
    CHECK((media_reload(MEDIA_CDROM, 0) == MEDIA_OK) && !strcmp(SOURCE(), "dir/d1.img"));

    /* A mount of something else fails, and the older disc goes back in: it isn't from there. */
    m3u_path     = "dir/set.m3u";
    m3u_text     = "x.img\ny.img\n";
    stub_rejects = 1;
    snprintf(fake[MEDIA_CDROM][0].prev, MAX_IMAGE_PATH_LEN, "dir/d2.img");
    CHECK(media_mount(MEDIA_CDROM, 0, "dir/set.m3u", 0, NULL) == MEDIA_ERR_LOAD);
    stub_rejects = 0;
    snprintf(fake[MEDIA_CDROM][0].prev, MAX_IMAGE_PATH_LEN, "dir/d2.img");
    CHECK((media_reload(MEDIA_CDROM, 0) == MEDIA_OK) && !strcmp(SOURCE(), "dir/d2.img"));

    /* A blank disc: the driver puts it in and resets the series. */
    CHECK(media_mount(MEDIA_CDROM, 0, "dir/set.m3u", 0, NULL) == MEDIA_OK);
    CHECK(!strcmp(SOURCE(), "dir/set.m3u"));
    snprintf(fake[MEDIA_CDROM][0].path, MAX_IMAGE_PATH_LEN, "dir/blank.aaruf");
    media_reset_series(MEDIA_CDROM, 0);
    CHECK(!strcmp(SOURCE(), "dir/blank.aaruf"));
#undef SOURCE
}

int
main(void)
{
    test_invalid();
    test_high_drives();
    test_no_device();
    test_mount();
    test_mount_failures();
    test_driver_reports();
    test_reload();
    test_step();
    test_series_refresh();
    test_series_race();
    test_series_config();
    test_series_eject();
    test_series_failed_step();
    test_series_restore();
    test_series_prefix();
    test_playlist();
    test_playlist_prefix();
    test_playlist_failures();
    test_playlist_config();
    test_prepare();
    test_source();
    test_source_reload();

    if (!failed)
        printf("media tests passed\n");
    return failed;
}
