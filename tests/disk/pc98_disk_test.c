/* Exercise the production container/import paths with synthetic DOS media.
 * Optional SOURCE OUTPUT arguments import a real local image for inspection;
 * neither the original nor an existing output is ever modified. */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#    include <io.h>
#    include <fcntl.h>
#    include <sys/stat.h>
#endif
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/path.h>
#include <86box/pc98_sasi.h>
#include <86box/plat.h>

hard_disk_t hdd[HDD_SLOTS];

FILE *
plat_fopen(const char *path, const char *mode)
{
#ifdef _WIN32
    if (!strcmp(mode, "w+bx")) {
        const int fd = _open(path, _O_RDWR | _O_BINARY | _O_CREAT | _O_EXCL, _S_IREAD | _S_IWRITE);
        if (fd < 0)
            return NULL;
        FILE *stream = _fdopen(fd, "w+b");
        if (!stream)
            _close(fd);
        return stream;
    }
#endif
    return fopen(path, mode);
}
void
plat_remove(char *path)
{
    remove(path);
}
char *
path_get_extension(char *path)
{
    char *dot = strrchr(path, '.');
    return dot ? dot + 1 : path + strlen(path);
}
void path_normalize(char *p) { (void) p; }
int plat_is_block_device(const char *p)
{
    (void) p;
    return 0;
}
int64_t plat_get_block_device_size(const char *p)
{
    (void) p;
    return -1;
}
plat_device_vol_locked_t *plat_lock_volumes(FILE *f)
{
    (void) f;
    return NULL;
}
void plat_unlock_volumes(plat_device_vol_locked_t *l) { (void) l; }
void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_toggle_suppr(void) {}
void
fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

static unsigned checks;
#define CHECK(c)                                                   \
    do {                                                           \
        checks++;                                                  \
        if (!(c)) {                                                \
            fprintf(stderr, "Failed line %d: %s\n", __LINE__, #c); \
            exit(1);                                               \
        }                                                          \
    } while (0)
static void
wr16(uint8_t *p, uint16_t n)
{
    p[0] = n;
    p[1] = n >> 8;
}
static void
wr32(uint8_t *p, uint32_t n)
{
    wr16(p, n);
    wr16(p + 2, n >> 16);
}

static void
fixture(const char *path, unsigned physical, unsigned sectors, unsigned heads,
        int modern, unsigned partitions)
{
    const unsigned cylinders = partitions > 1 ? 1024 : 512;
    const uint32_t bytes     = cylinders * heads * sectors * physical;
    uint8_t       *disk      = calloc(1, (size_t) 4096 + bytes);
    CHECK(disk != NULL);
    wr32(disk + 8, 4096);
    wr32(disk + 12, bytes);
    wr32(disk + 16, physical);
    wr32(disk + 20, sectors);
    wr32(disk + 24, heads);
    wr32(disk + 28, cylinders);
    uint8_t *payload = disk + 4096;
    memcpy(payload + 4, "IPL1", 4);
    /* Marker in the reserved IPL program area must survive relocation. */
    memset(payload + 1024, 0xa5, 7168);
    memset(payload + physical, 0, physical);
    const uint32_t stride  = heads * sectors * physical;
    const uint32_t spacing = ((1048576u + stride - 1u) / stride) * stride;
    for (unsigned p = 0; p < partitions; p++) {
        const uint32_t start = stride + p * spacing;
        uint8_t       *entry = payload + physical + p * 32u;
        entry[0]             = 0x21;
        entry[1]             = 1;
        if (p == partitions - 1) {
            entry[0] |= 0x80;
            entry[1] |= 0x80;
        }
        wr16(entry + 6, start / stride);
        wr16(entry + 10, start / stride);
        wr16(entry + 14, (start + 1048575u) / stride);
        memcpy(entry + 16, "SYNTHETIC DOS   ", 16);
        uint8_t *boot = payload + start;
        boot[0]       = 0xeb;
        boot[1]       = 0x3e;
        wr16(boot + 11, 4096);
        boot[13] = 1;
        wr16(boot + 14, 1);
        boot[16] = 2;
        wr16(boot + 17, 128);
        wr16(boot + 19, 256);
        boot[21] = 0xf8;
        wr16(boot + 22, 1);
        if (modern) {
            wr16(boot + 24, sectors);
            wr16(boot + 26, heads);
            wr32(boot + 28, start / physical);
        }
        const unsigned metadata = modern ? 64 : 24;
        wr32(boot + metadata, start / physical);
        wr16(boot + metadata + 4, 16384u / physical);
        wr16(boot + metadata + 6, physical);
        uint8_t *fat = boot + 4096;
        memset(fat, 0xff, 8);
        memcpy(fat + 4096, fat, 4096);
        uint8_t    *root    = boot + 12288;
        const char *names[] = { "IO      SYS", "MSDOS   SYS", "COMMAND COM" };
        for (unsigned i = 0; i < 3; i++) {
            memcpy(root + i * 32, names[i], 11);
            root[i * 32 + 11] = 0x20;
            wr16(root + i * 32 + 26, i + 2);
            wr32(root + i * 32 + 28, 4096);
            memset(boot + 16384 + i * 4096, 0x31 + p + i, 4096);
        }
    }
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    CHECK(fwrite(disk, 1, (size_t) 4096 + bytes, f) == (size_t) 4096 + bytes);
    CHECK(fclose(f) == 0);
    free(disk);
}

static void
compare_volume(const char *src_path, const hdd_image_info_t *src,
               const char *dst_path, const hdd_image_info_t *dst,
               unsigned index, int modern)
{
    uint8_t source_entry[32], target_entry[32];
    FILE   *sf = fopen(src_path, "rb");
    FILE   *df = fopen(dst_path, "rb");
    CHECK(sf != NULL && df != NULL);
    CHECK(fseeko64(sf, src->base + src->sector_size + index * 32, SEEK_SET) == 0);
    CHECK(fread(source_entry, 1, 32, sf) == 32);
    CHECK(fseeko64(df, dst->base + 256 + index * 32, SEEK_SET) == 0);
    CHECK(fread(target_entry, 1, 32, df) == 32);
    const uint64_t source_at = (uint64_t) (source_entry[10] | (source_entry[11] << 8)) * src->heads * src->spt * src->sector_size;
    const uint64_t target_at = (uint64_t) (target_entry[10] | (target_entry[11] << 8)) * dst->heads * dst->spt * dst->sector_size;
    uint8_t        a[4096], b[4096];
    for (unsigned block = 0; block < 256; block++) {
        CHECK(fseeko64(sf, src->base + source_at + block * 4096u, SEEK_SET) == 0);
        CHECK(fseeko64(df, dst->base + target_at + block * 4096u, SEEK_SET) == 0);
        CHECK(fread(a, 1, sizeof(a), sf) == sizeof(a));
        CHECK(fread(b, 1, sizeof(b), df) == sizeof(b));
        if (!block) {
            const unsigned metadata = modern ? 64 : 24;
            memcpy(a + metadata, b + metadata, 8);
            if (modern)
                memcpy(a + 24, b + 24, 8);
        }
        CHECK(!memcmp(a, b, sizeof(a)));
    }
    CHECK(!memcmp(source_entry, target_entry, 4));
    CHECK(!memcmp(source_entry + 16, target_entry + 16, 16));
    fclose(sf);
    fclose(df);
}

static void
load_sasi_slot(const char *path)
{
    memset(hdd, 0, sizeof(hdd));
    hdd_image_init();
    hdd[0].bus_type     = HDD_BUS_SASI;
    hdd[0].sasi_channel = 0;
    snprintf(hdd[0].fn, sizeof(hdd[0].fn), "%s", path);
    CHECK(hdd_image_load(0) == 1);
}

static int      allow_import = 1;
static unsigned import_prompts;

static int
confirm_import(const char *source, const char *output, unsigned dip, int reuse)
{
    import_prompts++;
    CHECK(!strncmp(output, source, strlen(source)));
    CHECK(!strcmp(output + strlen(source), ".sasi.hdi"));
    FILE *f = fopen(output, "rb");
    CHECK((f != NULL) == reuse);
    if (f)
        fclose(f);
    CHECK(pc98_sasi_dip_capacity(dip) != 0);
    return allow_import;
}

static void
regressions(void)
{
    const char      *source = "pc98-source.hdi", *output = "pc98-import.hdi";
    char             error[256];
    char             prepared[512];
    hdd_image_info_t src, dst;

    /* Test old and extended NEC BPBs, 256..4096 physical sectors, unusual
     * track/head counts, and multiple partitions without rebuilding FATs. */
    for (unsigned physical = 256; physical <= 4096; physical *= 2) {
        for (int modern = 0; modern < 2; modern++) {
            const unsigned parts = modern ? 2 : 1;
            fixture(source, physical, 17, 4, modern, parts);
            CHECK(hdd_image_probe(source, &src) == HDD_IMAGE_OK);
            CHECK(pc98_sasi_import_image(source, output, error, sizeof(error)) == 1);
            CHECK(hdd_image_probe(output, &dst) == HDD_IMAGE_OK);
            CHECK(dst.sector_size == 256 && dst.spt == 33 && dst.heads == 4 && dst.cylinders == 153);
            for (unsigned p = 0; p < parts; p++)
                compare_volume(source, &src, output, &dst, p, modern);

            uint8_t code[256], original_code[256];
            load_sasi_slot(output);
            CHECK(hdd_image_sasi_read(0, 4, 1, 33, code));
            CHECK(!hdd_image_sasi_read(0, hdd_image_sasi_blocks(0, 33), 1, 33, code));
            CHECK(!hdd_image_sasi_write(0, 0, 0, 33, code));
            hdd_image_close(0);

            FILE *sf = fopen(source, "rb");
            CHECK(sf != NULL);
            CHECK(fseeko64(sf, src.base + 4 * 256, SEEK_SET) == 0);
            CHECK(fread(original_code, 1, sizeof(original_code), sf) == sizeof(original_code));
            fclose(sf);
            CHECK(!memcmp(code, original_code, sizeof(code)));

            CHECK(pc98_sasi_import_image(source, output, error, sizeof(error)) < 0);
            remove(source);
            remove(output);
        }
    }

    fixture(source, 512, 17, 4, 0, 1);
    /* Refusing must leave both the filesystem and the attachment untouched. */
    allow_import = 0;
    CHECK(pc98_sasi_prepare_image(source, prepared, sizeof(prepared), error, sizeof(error), confirm_import) == PC98_SASI_IMPORT_CANCELLED);
    CHECK(import_prompts == 1 && !prepared[0] && !error[0]);
    CHECK(fopen("pc98-source.hdi.sasi.hdi", "rb") == NULL);
    CHECK(pc98_sasi_prepare_image(source, prepared, 4, error, sizeof(error), confirm_import) < 0);
    CHECK(import_prompts == 1 && !prepared[0]);

    allow_import = 1;
    CHECK(pc98_sasi_prepare_image(source, prepared, sizeof(prepared), error, sizeof(error), confirm_import) == 1);
    CHECK(import_prompts == 2);
    CHECK(hdd_image_probe(prepared, &dst) == HDD_IMAGE_OK);
    CHECK(dst.sector_size == 256);
    uint8_t data[256], back[256];
    memset(data, 0x7c, sizeof(data));
    load_sasi_slot(prepared);
    CHECK(hdd_image_sasi_write(0, 5000, 1, 33, data));
    hdd_image_close(0);

    /* Booting the saved path is native. Selecting the original again must
     * ask before switching to the previously modified copy. */
    char next_path[sizeof(prepared)];
    CHECK(pc98_sasi_prepare_image(prepared, next_path, sizeof(next_path), error, sizeof(error), confirm_import) == 0);
    CHECK(import_prompts == 2 && !next_path[0]);
    allow_import = 0;
    CHECK(pc98_sasi_prepare_image(source, prepared, sizeof(prepared), error, sizeof(error), confirm_import) == PC98_SASI_IMPORT_CANCELLED);
    CHECK(import_prompts == 3 && !prepared[0]);
    allow_import = 1;
    CHECK(pc98_sasi_prepare_image(source, prepared, sizeof(prepared), error, sizeof(error), confirm_import) == 1);
    CHECK(import_prompts == 4);
    load_sasi_slot(prepared);
    CHECK(hdd_image_sasi_read(0, 5000, 1, 33, back) && !memcmp(data, back, sizeof(data)));
    hdd_image_close(0);

    FILE *f = fopen(source, "r+b");
    CHECK(f != NULL);
    CHECK(fseek(f, 4096 + 9000, SEEK_SET) == 0 && fputc(0x42, f) != EOF);
    CHECK(fclose(f) == 0);
    CHECK(pc98_sasi_prepare_image(source, prepared, sizeof(prepared), error, sizeof(error), confirm_import) < 0);
    CHECK(import_prompts == 4);
    CHECK(strstr(error, "different source") != NULL);
    load_sasi_slot("pc98-source.hdi.sasi.hdi");
    CHECK(hdd_image_sasi_read(0, 5000, 1, 33, back) && !memcmp(data, back, sizeof(data)));
    hdd_image_close(0);
    remove(source);
    remove("pc98-source.hdi.sasi.hdi");

    /* The importer validates the partition and preserves an alternate IPL. */
    fixture(source, 512, 17, 4, 0, 1);
    f = fopen(source, "r+b");
    CHECK(f != NULL);
    CHECK(fseek(f, 4096 + 4, SEEK_SET) == 0 && fwrite("BOOT", 1, 4, f) == 4);
    CHECK(fclose(f) == 0);
    CHECK(hdd_image_probe(source, &src) == HDD_IMAGE_OK);
    CHECK(pc98_sasi_prepare_image(source, prepared, sizeof(prepared), error, sizeof(error), confirm_import) == 1);
    CHECK(hdd_image_probe(prepared, &dst) == HDD_IMAGE_OK);
    compare_volume(source, &src, prepared, &dst, 0, 0);
    f = fopen(prepared, "rb");
    CHECK(f != NULL);
    CHECK(fseeko64(f, dst.base + 4, SEEK_SET) == 0 && fread(back, 1, 4, f) == 4);
    CHECK(!memcmp(back, "BOOT", 4));
    CHECK(fclose(f) == 0);
    remove(prepared);

    f = fopen(source, "r+b");
    CHECK(f != NULL);
    CHECK(fseeko64(f, src.base + src.sector_size, SEEK_SET) == 0 && fputc(0xe1, f) != EOF);
    CHECK(fclose(f) == 0);
    CHECK(pc98_sasi_import_image(source, output, error, sizeof(error)) < 0);
    CHECK(strstr(error, "supports MS-DOS FAT12/16 partitions only") != NULL);
    CHECK(fopen(output, "rb") == NULL);
    remove(source);

    /* Invalid FAT layout must be rejected before creating an output. */
    fixture(source, 512, 17, 4, 0, 1);
    f = fopen(source, "r+b");
    CHECK(f != NULL);
    CHECK(fseek(f, 4096 + 17 * 4 * 512 + 13, SEEK_SET) == 0 && fputc(3, f) != EOF);
    CHECK(fclose(f) == 0);
    CHECK(hdd_image_probe(source, &src) == HDD_IMAGE_OK);
    CHECK(pc98_sasi_import_image(source, output, error, sizeof(error)) < 0);
    CHECK((f = fopen(output, "rb")) == NULL);
    remove(source);

    /* Unusual CHS and an NHD signature under an .hdi filename. */
    fixture(source, 512, 18, 2, 1, 1);
    f = fopen(source, "r+b");
    CHECK(f != NULL);
    uint8_t nhd[0x120] = { 0 };
    memcpy(nhd, "T98HDDIMAGE.R0", sizeof("T98HDDIMAGE.R0") - 1);
    wr32(nhd + 0x110, 4096);
    wr32(nhd + 0x114, 512);
    wr16(nhd + 0x118, 2);
    wr16(nhd + 0x11a, 18);
    wr16(nhd + 0x11c, 512);
    CHECK(fwrite(nhd, 1, sizeof(nhd), f) == sizeof(nhd));
    CHECK(fclose(f) == 0);
    CHECK(hdd_image_probe(source, &src) == HDD_IMAGE_OK && src.type == HDD_IMAGE_NHD);
    CHECK(pc98_sasi_import_image(source, output, error, sizeof(error)) == 1);
    CHECK(hdd_image_probe(output, &dst) == HDD_IMAGE_OK);
    compare_volume(source, &src, output, &dst, 0, 1);
    remove(source);
    remove(output);

    fixture(source, 512, 17, 4, 0, 1);
    f = fopen(source, "r+b");
    CHECK(f != NULL);
    CHECK(fseek(f, 4096 + 17 * 4 * 512 + 24, SEEK_SET) == 0 && fputc(69, f) != EOF);
    CHECK(fclose(f) == 0);
    CHECK(hdd_image_probe(source, &src) == HDD_IMAGE_OK);
    CHECK(pc98_sasi_import_image(source, output, error, sizeof(error)) < 0);
    CHECK(strstr(error, "Unrecognized DOS boot") != NULL);
    remove(source);
    CHECK((f = fopen(output, "rb")) == NULL);

    CHECK(!hdd_image_header_is_sane(HDD_IMAGE_HDI, 4096, 384, 153, 4, 17, 4096 + 153 * 4 * 17 * 512));
    CHECK(!hdd_image_header_is_sane(HDD_IMAGE_HDI, 4096, 512, 153, 4, 17, 4096 + 153 * 4 * 17 * 512 - 1));

    /* Missing .hdi on SASI passes through prepare_image so hdd_image_load()
     * auto-creates a 256-byte HDI, while explicit import_image still fails. */
    const char *autocreate = "pc98-autocreate.hdi";
    remove(autocreate);
    CHECK(pc98_sasi_import_image(autocreate, output, error, sizeof(error)) < 0);
    CHECK(pc98_sasi_prepare_image(autocreate, prepared, sizeof(prepared), error, sizeof(error), NULL) == 0);
    memset(hdd, 0, sizeof(hdd));
    hdd_image_init();
    hdd[0].bus_type     = HDD_BUS_SASI;
    hdd[0].sasi_channel = 0;
    hdd[0].tracks       = 153;
    hdd[0].hpc          = 4;
    hdd[0].spt          = 33;
    hdd[0].wp           = 0;
    snprintf(hdd[0].fn, sizeof(hdd[0].fn), "%s", autocreate);
    CHECK(hdd_image_load(0) == 1);
    hdd_image_close(0);
    CHECK(hdd_image_probe(autocreate, &dst) == HDD_IMAGE_OK);
    CHECK(dst.type == HDD_IMAGE_HDI && dst.sector_size == 256 && dst.cylinders == 153 && dst.heads == 4 && dst.spt == 33);
    remove(autocreate);
}

typedef struct sasi_test_ctx_t {
    uint8_t *disk;
    uint32_t blocks;
    int      read_only;
    int      irq;
    uint32_t dma_limit;
    uint8_t *dma_buf;
    uint32_t dma_len;
} sasi_test_ctx_t;

static int
test_sasi_read(void *priv, unsigned unit, uint32_t lba, uint32_t count, uint8_t *buf)
{
    sasi_test_ctx_t *ctx = (sasi_test_ctx_t *) priv;
    if (unit != 0u || lba >= ctx->blocks || count > ctx->blocks - lba)
        return 0;
    memcpy(buf, ctx->disk + (size_t) lba * 256u, (size_t) count * 256u);
    return 1;
}

static int
test_sasi_write(void *priv, unsigned unit, uint32_t lba, uint32_t count, const uint8_t *buf)
{
    sasi_test_ctx_t *ctx = (sasi_test_ctx_t *) priv;
    if (unit != 0u || ctx->read_only || lba >= ctx->blocks || count > ctx->blocks - lba)
        return 0;
    memcpy(ctx->disk + (size_t) lba * 256u, buf, (size_t) count * 256u);
    return 1;
}

/* The same disk in 512-byte blocks, for a controller jumpered that way. */
static int
test_sasi_read_512(void *priv, unsigned unit, uint32_t lba, uint32_t count, uint8_t *buf)
{
    return test_sasi_read(priv, unit, lba * 2u, count * 2u, buf);
}

static int
test_sasi_write_512(void *priv, unsigned unit, uint32_t lba, uint32_t count, const uint8_t *buf)
{
    return test_sasi_write(priv, unit, lba * 2u, count * 2u, buf);
}

static uint32_t
test_sasi_capacity(void *priv, unsigned unit)
{
    const sasi_test_ctx_t *ctx = (const sasi_test_ctx_t *) priv;
    return unit == 0u ? ctx->blocks : 0u;
}

static uint32_t
test_sasi_capacity_512(void *priv, unsigned unit)
{
    return test_sasi_capacity(priv, unit) / 2u;
}

static int
test_sasi_is_ro(void *priv, unsigned unit)
{
    const sasi_test_ctx_t *ctx = (const sasi_test_ctx_t *) priv;
    return unit == 0u ? ctx->read_only : 0;
}

static void
test_sasi_set_irq(void *priv, int level)
{
    ((sasi_test_ctx_t *) priv)->irq = level;
}

static uint32_t
test_sasi_dma_write(void *priv, const uint8_t *buf, uint32_t len)
{
    sasi_test_ctx_t *ctx = (sasi_test_ctx_t *) priv;
    uint32_t         n   = ctx->dma_limit < len ? ctx->dma_limit : len;
    if (n && ctx->dma_buf && n <= ctx->dma_len)
        memcpy(ctx->dma_buf, buf, n);
    return n;
}

static uint32_t
test_sasi_dma_read(void *priv, uint8_t *buf, uint32_t len)
{
    sasi_test_ctx_t *ctx = (sasi_test_ctx_t *) priv;
    uint32_t         n   = ctx->dma_limit < len ? ctx->dma_limit : len;
    if (n && ctx->dma_buf && n <= ctx->dma_len)
        memcpy(buf, ctx->dma_buf, n);
    return n;
}

static void
test_sasi_select_and_cdb(pc98_sasi_t *s, const uint8_t cdb[6], uint8_t post_sel_ctrl)
{
    pc98_sasi_ctrl_out(s, PC98_SASI_CTL_STS);
    pc98_sasi_data_out(s, 0x01u);
    pc98_sasi_ctrl_out(s, PC98_SASI_CTL_STS | PC98_SASI_CTL_SEL);
    CHECK((pc98_sasi_status_in(s) & PC98_SASI_ST_BSY) != 0u);
    pc98_sasi_ctrl_out(s, post_sel_ctrl);
    for (unsigned i = 0; i < 6u; i++) {
        CHECK((pc98_sasi_status_in(s) & 0xfcu) == 0xa8u);
        pc98_sasi_data_out(s, cdb[i]);
    }
}

static uint8_t
test_sasi_finish_status(pc98_sasi_t *s, uint8_t *msg_out)
{
    CHECK((pc98_sasi_status_in(s) & 0xfcu) == 0xacu);
    const uint8_t st = pc98_sasi_data_in(s);
    CHECK((pc98_sasi_status_in(s) & 0xfcu) == 0xbcu);
    const uint8_t msg = pc98_sasi_data_in(s);
    if (msg_out)
        *msg_out = msg;
    CHECK(s->phase == PC98_SASI_BUSFREE);
    return st;
}

static void
test_sasi_read_sense(pc98_sasi_t *s, uint8_t sense[4])
{
    const uint8_t cdb[6] = { 0x03u, 0u, 0u, 0u, 0u, 0u };
    test_sasi_select_and_cdb(s, cdb, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
    for (unsigned i = 0; i < 4u; i++) {
        CHECK((pc98_sasi_status_in(s) & 0xfcu) == 0xa4u);
        sense[i] = pc98_sasi_data_in(s);
    }
    CHECK(test_sasi_finish_status(s, NULL) == PC98_SASI_GOOD);
}

static uint8_t
test_sasi_request_sense(pc98_sasi_t *s)
{
    uint8_t sense[4];
    test_sasi_read_sense(s, sense);
    return sense[0] & 0x7fu;
}

static void
sasi_protocol_regressions(void)
{
    /* 1. All 7 connected DIP geometries (0..6), DT=7 disconnected, DT=3/4 bios_heads=4. */
    for (unsigned dip = 0; dip < 7u; dip++)
        CHECK(pc98_sasi_dip_capacity(dip) > 0u);
    CHECK(pc98_sasi_dip_capacity(7u) == 0u);
    CHECK(pc98_sasi_geometry[3].heads == 8u && pc98_sasi_geometry[3].bios_heads == 4u);
    CHECK(pc98_sasi_geometry[4].heads == 4u && pc98_sasi_geometry[4].bios_heads == 4u);
    CHECK(pc98_sasi_dip_for_geometry(664u, 4u, 33u, 87648u) == 4);
    CHECK(pc98_sasi_dip_for_geometry(340u, 8u, 33u, 89760u) == 6);
    CHECK(pc98_sasi_dip_for_geometry(310u, 8u, 33u, 81840u) == 6);
    CHECK(pc98_sasi_dip_for_geometry(310u, 6u, 33u, 61380u) == 2);
    CHECK(pc98_sasi_dip_for_geometry(615u, 6u, 33u, 121770u) == 5);

    /* 2. Native 15/20(8h)/20(4h)/30/40 MB 256-byte HDIs pass prepare_image untouched. */
    const struct {
        unsigned cyl;
        unsigned heads;
    } native_cases[] = {
        { 310u, 6u },
        { 310u, 8u },
        { 615u, 4u },
        { 615u, 6u },
        { 615u, 8u }
    };
    for (unsigned i = 0; i < sizeof(native_cases) / sizeof(native_cases[0]); i++) {
        const char               *p      = "pc98-native-sasi.hdi";
        hdd_image_create_params_t params = { 0 };
        char                      err[256], prep[512];
        params.path        = p;
        params.format      = IMG_FMT_HDI;
        params.cylinders   = native_cases[i].cyl;
        params.heads       = native_cases[i].heads;
        params.spt         = 33u;
        params.sector_size = 256u;
        CHECK(hdd_image_create(&params) == HDD_IMAGE_OK);
        CHECK(pc98_sasi_prepare_image(p, prep, sizeof(prep), err, sizeof(err), NULL) == 0);
        remove(p);
    }

    /* 3. 20 MB MS-DOS import produces a 310/8/33 image (attached as DT=6). */
    {
        const char *src20 = "pc98-20m-src.hdi", *dst20 = "pc98-20m-dst.hdi";
        char        err[256];
        /* Build a ~16 MB FAT16 HDI (larger than 15 MB = 61380*256 = 15,713,280 bytes). */
        const unsigned cyl = 500u, hpc = 4u, spt = 17u, phys = 512u;
        const uint32_t bytes = cyl * hpc * spt * phys;
        uint8_t       *disk  = calloc(1, (size_t) 4096 + bytes);
        CHECK(disk != NULL);
        wr32(disk + 8, 4096u);
        wr32(disk + 12, bytes);
        wr32(disk + 16, phys);
        wr32(disk + 20, spt);
        wr32(disk + 24, hpc);
        wr32(disk + 28, cyl);
        uint8_t *pl = disk + 4096;
        memcpy(pl + 4, "IPL1", 4);
        const uint32_t stride = hpc * spt * phys;
        uint8_t       *ent    = pl + phys;
        ent[0] = 0xa1u;
        ent[1] = 0x81u;
        wr16(ent + 6, 1u);
        wr16(ent + 10, 1u);
        wr16(ent + 14, 499u);
        uint8_t *boot = pl + stride;
        boot[0] = 0xeb;
        boot[1] = 0x3e;
        wr16(boot + 11, 512u);
        boot[13] = 8u; /* 4 KiB clusters */
        wr16(boot + 14, 1u);
        boot[16] = 2u;
        wr16(boot + 17, 512u);
        wr16(boot + 19, 32000u); /* 16,384,000 bytes > 15 MB */
        boot[21] = 0xf8u;
        wr16(boot + 22, 16u);
        wr32(boot + 24, stride / phys);
        wr16(boot + 28, (1u + 2u * 16u + 32u));
        wr16(boot + 30, phys);
        uint8_t *root = boot + (1u + 2u * 16u) * 512u;
        memcpy(root + 0, "IO      SYS", 11);
        root[11] = 0x20;
        memcpy(root + 32, "MSDOS   SYS", 11);
        root[43] = 0x20;
        memcpy(root + 64, "COMMAND COM", 11);
        root[75] = 0x20;
        FILE *f = fopen(src20, "wb");
        CHECK(f != NULL);
        CHECK(fwrite(disk, 1, (size_t) 4096 + bytes, f) == (size_t) 4096 + bytes);
        CHECK(fclose(f) == 0);
        free(disk);
        CHECK(pc98_sasi_import_image(src20, dst20, err, sizeof(err)) == 1);
        hdd_image_info_t dinfo = { 0 };
        CHECK(hdd_image_probe(dst20, &dinfo) == HDD_IMAGE_OK);
        CHECK(dinfo.cylinders == 310u && dinfo.heads == 8u && dinfo.spt == 33u && dinfo.sector_size == 256u);
        remove(src20);
        remove(dst20);
    }

    /* 4..8. Core protocol: C2h/SEEK retract, deferred DMA, early DMA TC IRQ, write-protect, selection. */
    uint8_t        *ram_disk = calloc(20196u, 256u);
    uint8_t         dma_mem[512];
    sasi_test_ctx_t ctx = {
        .disk      = ram_disk,
        .blocks    = 20196u,
        .read_only = 0,
        .irq       = 0,
        .dma_limit = 256u,
        .dma_buf   = dma_mem,
        .dma_len   = sizeof(dma_mem)
    };
    const pc98_sasi_ops_t ops = {
        .read_blocks  = test_sasi_read,
        .write_blocks = test_sasi_write,
        .capacity     = test_sasi_capacity,
        .is_read_only = test_sasi_is_ro,
        .set_irq      = test_sasi_set_irq,
        .dma_write    = test_sasi_dma_write,
        .dma_read     = test_sasi_dma_read,
        .priv         = &ctx
    };
    pc98_sasi_t s;
    pc98_sasi_init(&s, &ops);

    /* A multi-sector request crossing the end reports the first failing
     * sector in the four-byte Xebec REQUEST SENSE response. */
    const uint8_t transfer_ops[] = { 0x08, 0x09, 0x0a, 0xe5, 0xe6 };
    for (unsigned n = 0; n < sizeof(transfer_ops); n++) {
        for (unsigned delta = 0; delta < 3; delta += 2) {
            const uint32_t first = ctx.blocks - 1 + delta;
            const uint32_t failing = delta ? first : ctx.blocks;
            const uint8_t cdb[6] = { transfer_ops[n], first >> 16, first >> 8, first, 2, 0 };
            uint8_t sense[4];

            test_sasi_select_and_cdb(&s, cdb, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
            CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_CHECK);
            test_sasi_read_sense(&s, sense);
            CHECK(sense[0] == (0x80 | PC98_SASI_SENSE_BAD_LBA));
            CHECK((((uint32_t) (sense[1] & 0x1f) << 16) | ((uint32_t) sense[2] << 8) | sense[3]) == failing);
        }
    }

    /* Selection checks: reject 0x02/0x03, accept 0x81. */
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_STS);
    pc98_sasi_data_out(&s, 0x02u);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_STS | PC98_SASI_CTL_SEL);
    CHECK(s.phase == PC98_SASI_BUSFREE);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_STS);
    pc98_sasi_data_out(&s, 0x81u);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_STS | PC98_SASI_CTL_SEL);
    CHECK(s.phase == PC98_SASI_SELECT);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_STS);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_RST);
    pc98_sasi_ctrl_out(&s, 0u);

    /* C2_total for DT=0 (4 heads, 341 cyls) -> SEEK to retract_lba=44880 succeeds. */
    const uint8_t c2_cmd[6]   = { 0xc2u, 0u, 0u, 0u, 0u, 0u };
    const uint8_t c2_total[10] = { 0x01, 0x01, 0x00, 0x03, 0x01, 0x54, 0x40, 0x00, 0x00, 0x00 };
    const uint8_t c2_user[10]  = { 0x01, 0x01, 0x00, 0x03, 0x00, 0x98, 0x40, 0x00, 0x00, 0x00 };
    test_sasi_select_and_cdb(&s, c2_cmd, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
    for (unsigned i = 0; i < 10u; i++) {
        CHECK((pc98_sasi_status_in(&s) & 0xfcu) == 0xa0u);
        pc98_sasi_data_out(&s, c2_total[i]);
    }
    CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);

    const uint8_t seek_retract[6] = { 0x0bu, 0x00u, 0xaf, 0x50, 0u, 0u }; /* LBA 44880 */
    test_sasi_select_and_cdb(&s, seek_retract, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
    CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);

    /* Now program C2_user (153 cyls = 20196 blocks): same SEEK must fail with BAD_LBA. */
    test_sasi_select_and_cdb(&s, c2_cmd, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
    for (unsigned i = 0; i < 10u; i++)
        pc98_sasi_data_out(&s, c2_user[i]);
    CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);

    test_sasi_select_and_cdb(&s, seek_retract, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
    CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_CHECK);
    CHECK(test_sasi_request_sense(&s) == PC98_SASI_SENSE_BAD_LBA);

    /* Deferred CTL_DMA activation for DATAOUT (WRITE) and DATAIN (READ). */
    for (unsigned i = 0; i < 256u; i++)
        dma_mem[i] = (uint8_t) (i ^ 0xa5u);
    const uint8_t wr1[6] = { 0x0au, 0u, 0u, 1u, 1u, 0u };
    test_sasi_select_and_cdb(&s, wr1, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
    CHECK((pc98_sasi_status_in(&s) & 0xfcu) == 0xa0u);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS | PC98_SASI_CTL_DMA | PC98_SASI_CTL_IEN);
    CHECK(ctx.irq == 1);
    CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);
    CHECK(ctx.irq == 0);

    memset(dma_mem, 0, sizeof(dma_mem));
    const uint8_t rd1[6] = { 0x08u, 0u, 0u, 1u, 1u, 0u };
    test_sasi_select_and_cdb(&s, rd1, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
    CHECK((pc98_sasi_status_in(&s) & 0xfcu) == 0xa4u);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS | PC98_SASI_CTL_DMA | PC98_SASI_CTL_IEN);
    CHECK(ctx.irq == 1);
    CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);
    for (unsigned i = 0; i < 256u; i++)
        CHECK(dma_mem[i] == (uint8_t) (i ^ 0xa5u));

    /* Early DMA TC (moved 256 of 512 bytes) raises INT3 in DATAIN/DATAOUT. */
    const uint8_t rd2[6] = { 0x08u, 0u, 0u, 1u, 2u, 0u };
    test_sasi_select_and_cdb(&s, rd2, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS | PC98_SASI_CTL_DMA | PC98_SASI_CTL_IEN);
    CHECK(s.phase == PC98_SASI_DATAIN);
    CHECK(ctx.irq == 1);
    CHECK((pc98_sasi_status_in(&s) & 0xf9u) == 0xa1u);
    pc98_sasi_ctrl_out(&s, PC98_SASI_CTL_RST);
    pc98_sasi_ctrl_out(&s, 0u);

    /* Write-protected target reports PC98_SASI_SENSE_WRITE_PROTECT (0x17). */
    ctx.read_only = 1;
    const uint8_t wp_cmds[4][6] = {
        { 0x0au, 0u, 0u, 0u, 1u, 0u },
        { 0xe6u, 0u, 0u, 0u, 1u, 0u },
        { 0x06u, 0u, 0u, 0u, 1u, 0u },
        { 0x04u, 0u, 0u, 0u, 1u, 0u }
    };
    for (unsigned i = 0; i < 4u; i++) {
        test_sasi_select_and_cdb(&s, wp_cmds[i], PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
        CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_CHECK);
        CHECK(test_sasi_request_sense(&s) == PC98_SASI_SENSE_WRITE_PROTECT);
    }

    /* A controller jumpered for 17 x 512, with a fixed-geometry PROM (Mindset). */
    {
        pc98_sasi_ops_t ops512 = ops;
        uint8_t         data[2][512];
        const uint8_t   write_cdb[6]  = { 0x0au, 0u, 0u, 40u, 2u, 0u };
        const uint8_t   read_cdb[6]   = { 0x08u, 0u, 0u, 41u, 1u, 0u };
        const uint8_t   format_cdb[6] = { 0x06u, 0u, 0u, 40u, 4u, 0u };
        const uint8_t   init_cdb[6]   = { 0x0cu, 0u, 0u, 0u, 0u, 0u };

        ctx.read_only       = 0;
        ops512.read_blocks  = test_sasi_read_512;
        ops512.write_blocks = test_sasi_write_512;
        ops512.capacity     = test_sasi_capacity_512;
        pc98_sasi_init(&s, &ops512);
        pc98_sasi_set_format(&s, 512u, 17u);
        s.fixed_geometry = 1u;

        memset(ram_disk, 0x11, (size_t) ctx.blocks * 256u);
        for (unsigned i = 0; i < sizeof(data); i++)
            data[i / 512u][i % 512u] = (uint8_t) (i * 7u + (i >> 8));

        test_sasi_select_and_cdb(&s, write_cdb, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
        for (unsigned i = 0; i < sizeof(data); i++)
            pc98_sasi_data_out(&s, data[i / 512u][i % 512u]);
        CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);
        CHECK(!memcmp(ram_disk + 40u * 512u, data, sizeof(data)));
        CHECK(ram_disk[40u * 512u - 1u] == 0x11u && ram_disk[42u * 512u] == 0x11u);

        test_sasi_select_and_cdb(&s, read_cdb, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
        int same = 1;
        for (unsigned i = 0; i < 512u; i++)
            same &= pc98_sasi_data_in(&s) == data[1][i];
        CHECK(same);
        CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);

        /* Block 40 is on the third track, blocks 34 to 50. */
        test_sasi_select_and_cdb(&s, format_cdb, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
        CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);
        CHECK(ram_disk[34u * 512u - 1u] == 0x11u && ram_disk[34u * 512u] == 0xe5u);
        CHECK(ram_disk[51u * 512u - 1u] == 0xe5u && ram_disk[51u * 512u] == 0x11u);

        /* Parameters no drive could have. */
        test_sasi_select_and_cdb(&s, init_cdb, PC98_SASI_CTL_B7 | PC98_SASI_CTL_STS);
        for (unsigned i = 0; i < 8u; i++)
            pc98_sasi_data_out(&s, 0x3fu);
        CHECK(test_sasi_finish_status(&s, NULL) == PC98_SASI_GOOD);

        pc98_sasi_reset(&s);
        CHECK(s.block_size == 512u && s.track_blocks == 17u);
    }
    free(ram_disk);

    /* 9. 17x512 padded SASI image with inactive DOS partition at offset 256 stays padded. */
    {
        const char               *pad_path = "pc98-padded-inactive.hdi";
        hdd_image_create_params_t params   = { 0 };
        char                      err[256], prep[512];
        params.path        = pad_path;
        params.format      = IMG_FMT_HDI;
        params.cylinders   = 153u;
        params.heads       = 4u;
        params.spt         = 17u;
        params.sector_size = 512u;
        CHECK(hdd_image_create(&params) == HDD_IMAGE_OK);
        FILE *pf = fopen(pad_path, "r+b");
        CHECK(pf != NULL);
        uint8_t ptab[32] = { 0 };
        ptab[0] = 0x21u; /* inactive MS-DOS FAT partition */
        ptab[1] = 0x01u;
        CHECK(fseek(pf, 4096 + 256, SEEK_SET) == 0);
        CHECK(fwrite(ptab, 1, sizeof(ptab), pf) == sizeof(ptab));
        uint8_t phys_nz[32] = { 0x99u };
        CHECK(fseek(pf, 4096 + 512, SEEK_SET) == 0);
        CHECK(fwrite(phys_nz, 1, sizeof(phys_nz), pf) == sizeof(phys_nz));
        CHECK(fclose(pf) == 0);

        CHECK(pc98_sasi_prepare_image(pad_path, prep, sizeof(prep), err, sizeof(err), NULL) == 0);
        load_sasi_slot(pad_path);
        CHECK(hdd_image_sasi_blocks(0, 33u) == 153u * 4u * 33u);
        hdd_image_close(0);
        remove(pad_path);
    }
}

int
main(int argc, char **argv)
{
    if (argc == 2) {
        char             error[256];
        char             prepared[4096];
        hdd_image_info_t info;
        const int        res = pc98_sasi_prepare_image(argv[1], prepared, sizeof(prepared), error, sizeof(error), confirm_import);
        if (res < 0) {
            fprintf(stderr, "%s\n", error);
            return 1;
        }
        const char *target = res > 0 ? prepared : argv[1];
        if (hdd_image_probe(target, &info) != HDD_IMAGE_OK) {
            fprintf(stderr, "Invalid disk image\n");
            return 1;
        }
        printf("SASI attach: imported=%d, %u/%u/%u, %u-byte sectors\n",
               res > 0 ? 1 : 0, info.cylinders, info.heads, info.spt, info.sector_size);
        return 0;
    }
    if (argc == 3) {
        char error[256];
        if (pc98_sasi_import_image(argv[1], argv[2], error, sizeof(error)) < 0) {
            fprintf(stderr, "%s\n", error);
            return 1;
        }
        printf("Created %s; original unchanged.\n", argv[2]);
        return 0;
    }
    regressions();
    sasi_protocol_regressions();
    printf("%u PC-98 disk/import/SASI checks passed.\n", checks);
    return 0;
}
