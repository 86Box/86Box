/* Comprehensive tests for PSI, PRI, PFI, and internal PFI->86F conversion. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include <86box/thread.h>
double fdd_audio_get_seek_time(void *priv, int tracks, int direction);
#include "../../../src/floppy/fdd.c"
#include "../../../src/floppy/fdc_common_upd765.c"
#include "../../../src/floppy/fdc_common_ctrl.c"

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

uint64_t    TIMER_USEC = 1ULL << 32, tsc, timer_target;
int         machine;
const machine_t machines[1] = { { .bus_flags = 0 } };
static uint16_t asserted_irqs;
static int      drq[8];
static uint8_t  dma_bytes[16384];
static unsigned dma_count, dma_length;
static int      dma_target;
static uint8_t  dma_tx_bytes[16384];
static unsigned dma_tx_pos, dma_tx_len;
static uint32_t pce_prng_state = 0x12345678u;

/* Host & stub implementations */
int thread_wait_mutex(mutex_t *m) { (void) m; return 0; }
int thread_release_mutex(mutex_t *m) { (void) m; return 0; }
const char *machine_getname(int m) { (void) m; return "AT"; }
int machine_is_pcjx(int m) { (void) m; return 0; }
int machine_ps2_8086_init(const machine_t *m) { (void) m; return 0; }
int machine_ps1_m2121_init(const machine_t *m) { (void) m; return 0; }
int machine_at_if386sx_init(const machine_t *m) { (void) m; return 0; }
double fdd_audio_get_seek_time(void *p, int t, int d) { (void) p; (void) t; (void) d; return 1000.0; }
void fdd_audio_play_multi_track_seek(void *p, int f, int t) { (void) p; (void) f; (void) t; }
void fdd_audio_set_motor_enable(void *p, int e) { (void) p; (void) e; }
void fdd_audio_init(void) {}
int fdd_sounds_enabled = 0;
void ui_sb_update_icon(int a, int b) { (void) a; (void) b; }
void ui_sb_update_icon_write(int a, int b) { (void) a; (void) b; }
void ui_sb_update_icon_state(int a, int b) { (void) a; (void) b; }
void ui_sb_update_icon_wp(int a, int b) { (void) a; (void) b; }
int fdd_tape_present(void *p) { (void) p; return 0; }
int fdd_tape_track0(void *p) { (void) p; return 0; }
int fdd_tape_get_flags(void *p) { (void) p; return 0; }
int fdd_tape_step(void *p, int c) { (void) p; (void) c; return 0; }
void fdd_tape_eject(void) {}
void fdd_tape_init(void) {}
void floppy_ioctl_close(void *p) { (void) p; }
void fdd_set_host_device(void *p, const char *path) { (void) p; (void) path; }
int floppy_ioctl_open(void *p, int *t, int *h, int *s, int *r) { (void) p; (void) t; (void) h; (void) s; (void) r; return 0; }
FILE *plat_fopen(const char *p, const char *m) { return fopen(p, m); }
char *path_get_extension(char *p) { char *d = strrchr(p, '.'); return d ? d + 1 : p + strlen(p); }
void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); abort(); }
char *nvr_path(char *p) { return p; }
uint8_t random_generate(void) { pce_prng_state = pce_prng_state * 1664525u + 1013904223u; return (uint8_t) (pce_prng_state >> 24); }
void picint_common(uint16_t mask, int level, int set, uint8_t *p) { (void) level; (void) p; if (set) asserted_irqs |= mask; else asserted_irqs &= ~mask; }
void dma_set_drq(int ch, int set) { drq[ch] = set; }
int dma_get_drq(int ch) { return drq[ch]; }
int dma_channel_write(int ch, uint16_t val) { if (ch != dma_target || !drq[ch] || dma_count >= dma_length) return DMA_NODATA; dma_bytes[dma_count++] = (uint8_t) val; return dma_count == dma_length ? DMA_OVER : 0; }
int dma_channel_read(int ch) { if (ch != dma_target || !drq[ch] || dma_tx_pos >= dma_tx_len) return DMA_NODATA; const uint8_t v = dma_tx_bytes[dma_tx_pos++]; return (dma_tx_pos == dma_tx_len) ? (DMA_OVER | v) : v; }
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *), void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p) { (void) b; (void) s; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *), void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p) { (void) b; (void) s; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) p; }
void timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start) { memset(t, 0, sizeof(*t)); t->callback = cb; t->priv = p; (void) start; }
void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }

/* Stubs for other floppy formats & host services referenced by fdd.c's tables */
void d88_load(void *p, char *f) { (void) p; (void) f; }
void d88_close(void *p) { (void) p; }
void fdi_load(void *p, char *f) { (void) p; (void) f; }
void fdi_close(void *p) { (void) p; }
void imd_load(void *p, char *f) { (void) p; (void) f; }
void imd_close(void *p) { (void) p; }
void pcjs_load(void *p, char *f) { (void) p; (void) f; }
void pcjs_close(void *p) { (void) p; }
void mfm_load(void *p, char *f) { (void) p; (void) f; }
void mfm_close(void *p) { (void) p; }
void td0_load(void *p, char *f) { (void) p; (void) f; }
void td0_close(void *p) { (void) p; }
int fat_image_is_source(const char *p) { (void) p; return 0; }
fat_image_result_t fat_image_create_mem(const char *p, const fat_image_params_t *params, uint8_t **out, int *left_out) { (void) p; (void) params; (void) out; (void) left_out; return FAT_IMAGE_UNSUPPORTED; }
void runctl_sync_pause(void) {}
void runctl_sync_resume(void) {}
void media_changed(media_kind_t kind, int id) { (void) kind; (void) id; }
int device_available(const device_t *d) { (void) d; return 0; }
int device_has_config(const device_t *d) { (void) d; return 0; }
const char *device_get_internal_name(const device_t *d) { (void) d; return ""; }
void *device_add_inst(const device_t *d, int inst) { (void) d; (void) inst; return NULL; }
const device_t device_none = { .name = "None" };
const device_t device_internal = { .name = "Internal" };
const device_t fdc_b215_device = { .name = "B215" };
const device_t fdc_pii151b_device = { .name = "PII151B" };
const device_t fdc_pii158b_device = { .name = "PII158B" };
const device_t fdc_compaticard_i_device = { .name = "CCI" };
const device_t fdc_compaticard_ii_device = { .name = "CCII" };
const device_t fdc_monster_device = { .name = "Monster" };
const device_t fdc_qd6500_device = { .name = "QD6500" };
cpu_state_t cpu_state;
int is486 = 0;
int isa_cycles = 1;
int dma_mode(int ch) { (void) ch; return 0; }
int floppy_ioctl_read_sector(void *p, int t, int h, int s, uint8_t *b) { (void) p; (void) t; (void) h; (void) s; (void) b; return -1; }
int floppy_ioctl_write_sector(void *p, int t, int h, int s, const uint8_t *b) { (void) p; (void) t; (void) h; (void) s; (void) b; return -1; }

#include <86box/fdd_pce_common.h>
#include <86box/fdd_psi.h>
#include <86box/fdd_pri.h>
#include <86box/fdd_pfi.h>
#include <86box/fdd_scp.h>
#include <86box/fdd_kryoflux.h>
#include <86box/fdd_img.h>

typedef struct test_hw_t {
    fdc_t *fdc;
} test_hw_t;

static void
fire(pc_timer_t *t)
{
    if (!timer_is_enabled(t))
        return;
    tsc = t->ts_integer;
    timer_disable(t);
    t->callback(t->priv);
}

static int
tick(test_hw_t *hw)
{
    pc_timer_t *best = NULL;
    pc_timer_t *cand[4] = { &hw->fdc->timer, &drives[0].poll_time, &drives[0].seek_timer, &drives[0].ready_timer };
    for (int i = 0; i < 4; i++) {
        if (timer_is_enabled(cand[i]) && (best == NULL || cand[i]->ts_integer < best->ts_integer))
            best = cand[i];
    }
    if (best == NULL)
        return 0;
    fire(best);
    return 1;
}

static void
setup(test_hw_t *hw, fdc_t *fdc)
{
    memset(hw, 0, sizeof(*hw));
    memset(fdc, 0, sizeof(*fdc));
    memset(drives, 0, sizeof(drives));
    memset(drq, 0, sizeof(drq));
    asserted_irqs = 0;
    for (int i = 0; i < 4; i++) {
        fdc->fdd[i]         = &drives[i];
        drives[i].ctrl      = &fdc_ctrl;
        drives[i].ctrl_priv = fdc;
        drives[i].empty     = 1;
    }
    fdc->flags  = FDC_FLAG_AT | FDC_FLAG_PS2;
    fdc->irq    = 6;
    fdc->dma_ch = 2;
    fdc->fifo_p = fifo16_init();
    timer_add(&fdc->timer, fdc_callback, fdc, 0);
    hw->fdc = fdc;
    fdd_set_type(&drives[0], fdd_get_from_internal_name("525_2dd"));
    fdc_reset(fdc);
    fdd_reset();
    fdc_write(0x3f2, 0x0c, fdc); /* Enable FDC, DMA */
    fire(&fdc->timer);
}

static void
command(test_hw_t *hw, const uint8_t *bytes, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        fdc_write(0x3f5, bytes[i], hw->fdc);
}

static unsigned
result(test_hw_t *hw, uint8_t *bytes)
{
    unsigned n = 0;
    while (n < 7 && (fdc_read(0x3f4, hw->fdc) & 0xf0) == 0xd0)
        bytes[n++] = fdc_read(0x3f5, hw->fdc);
    return n;
}

/* ---- Shared CIFF / Test Fixture Helpers ---- */

static int
write_ciff_chunk(FILE *fp, uint32_t ckid, const uint8_t *data, uint32_t size)
{
    pce_ciff_t c;
    pce_ciff_init(&c, fp);
    return pce_ciff_write_chunk(&c, ckid, data, size);
}

static uint32_t
encode_mfm_byte_helper(uint8_t val, uint8_t *last_bit)
{
    uint32_t word = 0;
    for (int i = 7; i >= 0; i--) {
        const uint8_t d = (uint8_t) ((val >> i) & 1u);
        const uint8_t c = (!d && !*last_bit) ? 1u : 0u;
        word            = (word << 2) | ((uint32_t) c << 1) | d;
        *last_bit       = d;
    }
    return word;
}

static uint32_t
encode_fm_byte_helper(uint8_t val)
{
    uint32_t word = 0;
    for (int i = 7; i >= 0; i--) {
        const uint8_t d = (uint8_t) ((val >> i) & 1u);
        word            = (word << 2) | 2u | d;
    }
    return word;
}

/* Build a complete MFM track bitstream (100000 bits for 250k/300rpm, 200000 for 500k/300rpm) */
static uint32_t
build_mfm_track(uint8_t *buf, uint32_t max_bits, uint32_t track_bits,
                int c, int h, int spt, int n_code, uint8_t fill_base,
                int crc_err_sector)
{
    const uint16_t ssize = (uint16_t) (128u << n_code);
    uint32_t       pos   = 0;
    uint8_t        last  = 0;

    for (uint32_t w = 0; w < (track_bits + 15u) / 16u; w++) {
        buf[w * 2u]     = 0x92;
        buf[w * 2u + 1] = 0x54;
    }

    for (int k = 0; k < 80; k++)
        pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(0x4e, &last), 16);

    for (int s = 1; s <= spt; s++) {
        for (int k = 0; k < 12; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(0x00, &last), 16);
        for (int k = 0; k < 3; k++) {
            pos  = pce_bits_write(buf, max_bits, pos, 0x4489u, 16);
            last = 1;
        }
        pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(0xfe, &last), 16);

        uint8_t  id[4] = { (uint8_t) c, (uint8_t) h, (uint8_t) s, (uint8_t) n_code };
        uint16_t crc   = pce_crc16_ccitt(0xffffu, "\xa1\xa1\xa1\xfe", 4);
        crc            = pce_crc16_ccitt(crc, id, 4);
        for (int k = 0; k < 4; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(id[k], &last), 16);
        pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper((uint8_t) (crc >> 8), &last), 16);
        pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper((uint8_t) crc, &last), 16);

        for (int k = 0; k < 22; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(0x4e, &last), 16);
        for (int k = 0; k < 12; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(0x00, &last), 16);
        for (int k = 0; k < 3; k++) {
            pos  = pce_bits_write(buf, max_bits, pos, 0x4489u, 16);
            last = 1;
        }
        pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(0xfb, &last), 16);
        crc = pce_crc16_ccitt(0xffffu, "\xa1\xa1\xa1\xfb", 4);
        for (uint16_t i = 0; i < ssize; i++) {
            const uint8_t b = (uint8_t) (fill_base + s + i);
            pos             = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(b, &last), 16);
            crc             = pce_crc16_ccitt(crc, &b, 1);
        }
        if (s == crc_err_sector)
            crc ^= 0xffffu;
        pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper((uint8_t) (crc >> 8), &last), 16);
        pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper((uint8_t) crc, &last), 16);
        for (int k = 0; k < 24; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_mfm_byte_helper(0x4e, &last), 16);
    }

    return track_bits;
}

static uint32_t
build_fm_track(uint8_t *buf, uint32_t max_bits, uint32_t track_bits,
               int c, int h, int spt, int n_code, uint8_t fill_base)
{
    const uint16_t ssize = (uint16_t) (128u << n_code);
    uint32_t       pos   = 0;

    memset(buf, 0xff, (track_bits + 7u) / 8u);
    for (int k = 0; k < 40; k++)
        pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper(0xff), 16);

    for (int s = 1; s <= spt; s++) {
        for (int k = 0; k < 6; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper(0x00), 16);
        pos = pce_bits_write(buf, max_bits, pos, 0xf57eu, 16);

        uint8_t  id[4] = { (uint8_t) c, (uint8_t) h, (uint8_t) s, (uint8_t) n_code };
        uint16_t crc   = pce_crc16_ccitt(0xffffu, "\xfe", 1);
        crc            = pce_crc16_ccitt(crc, id, 4);
        for (int k = 0; k < 4; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper(id[k]), 16);
        pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper((uint8_t) (crc >> 8)), 16);
        pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper((uint8_t) crc), 16);

        for (int k = 0; k < 11; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper(0xff), 16);
        for (int k = 0; k < 6; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper(0x00), 16);
        pos = pce_bits_write(buf, max_bits, pos, 0xf56fu, 16);

        crc = pce_crc16_ccitt(0xffffu, "\xfb", 1);
        for (uint16_t i = 0; i < ssize; i++) {
            const uint8_t b = (uint8_t) (fill_base + s + i);
            pos             = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper(b), 16);
            crc             = pce_crc16_ccitt(crc, &b, 1);
        }
        pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper((uint8_t) (crc >> 8)), 16);
        pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper((uint8_t) crc), 16);
        for (int k = 0; k < 16; k++)
            pos = pce_bits_write(buf, max_bits, pos, encode_fm_byte_helper(0xff), 16);
    }

    return track_bits;
}

/* ---- FDC Command Helpers ---- */

static void
fdc_prep_drive(test_hw_t *b, fdc_t *f, int is_hd, const char *drive_type, int ro, int turbo)
{
    drives[0].read_only = ro;
    fdd_set_type(&drives[0], fdd_get_from_internal_name((char *) drive_type));
    fdd_set_turbo(&drives[0], turbo);
    drives[0].empty = 0;
    fdc_write(0x3f2, 0x1c, f); /* Motor A on, DMA/IRQ enable, drive 0 */
    fdc_write(0x3f7, is_hd ? 0x00 : 0x02, f);
    for (unsigned i = 0; i < 1000000 && !fdd_is_ready(&drives[0]); i++)
        if (!tick(b))
            break;
    CHECK(fdd_is_ready(&drives[0]));
    const uint8_t specify[] = { 0x03, 0xef, 0x02 };
    command(b, specify, sizeof(specify));
}

static void
fdc_seek_cyl(test_hw_t *b, int is_hd, unsigned c)
{
    (void) is_hd;
    const uint8_t seek[] = { 0x0f, 0, (uint8_t) c };
    const uint8_t sis[]  = { 0x08 };
    uint8_t       res[7] = { 0 };
    asserted_irqs = 0;
    command(b, seek, sizeof(seek));
    for (unsigned i = 0; i < 1000000 && !asserted_irqs; i++)
        if (!tick(b))
            break;
    command(b, sis, sizeof(sis));
    CHECK(result(b, res) == 2);
}

static int
fdc_read_id(test_hw_t *b, int is_hd, unsigned h, int mfm, uint8_t out_id[4], uint8_t out_st[3])
{
    (void) is_hd;
    const uint8_t cmd[]  = { (uint8_t) (mfm ? 0x4a : 0x0a), (uint8_t) (h << 2) };
    uint8_t       res[7] = { 0 };
    command(b, cmd, sizeof(cmd));
    for (unsigned i = 0; i < 2000000 && (fdc_read(0x3f4, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    if (result(b, res) != 7)
        return 0;
    memcpy(out_st, res, 3);
    memcpy(out_id, res + 3, 4);
    return 1;
}

static int
fdc_read_sector(test_hw_t *b, int is_hd, int mfm, int deleted,
                uint8_t c, uint8_t h, uint8_t r, uint8_t n,
                uint8_t out_st[3], uint8_t *out_buf, unsigned buf_len)
{
    (void) is_hd;
    const uint8_t cmd_op = (uint8_t) ((mfm ? 0x40 : 0x00) | (deleted ? 0x0c : 0x06));
    const uint8_t cmd[]  = { cmd_op, (uint8_t) (h << 2), c, h, r, n, r, 0x1b, 0xff };
    uint8_t       res[7] = { 0 };
    dma_target           = 2;
    dma_length           = buf_len;
    dma_count            = 0;
    command(b, cmd, sizeof(cmd));
    for (unsigned i = 0; i < 2000000 && (fdc_read(0x3f4, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    if (result(b, res) != 7)
        return 0;
    memcpy(out_st, res, 3);
    if (out_buf && dma_count > 0)
        memcpy(out_buf, dma_bytes, dma_count <= buf_len ? dma_count : buf_len);
    return 1;
}

static int
fdc_read_track(test_hw_t *b, int mfm, uint8_t c, uint8_t h, uint8_t r, uint8_t n, uint8_t eot,
               uint8_t out_st[3], uint8_t *out_buf, unsigned buf_len)
{
    const uint8_t cmd[]  = { (uint8_t) (mfm ? 0x62 : 0x22), (uint8_t) (h << 2), c, h, r, n, eot, 0x1b, 0xff };
    uint8_t       res[7] = { 0 };
    dma_target           = 2;
    dma_length           = buf_len;
    dma_count            = 0;
    command(b, cmd, sizeof(cmd));
    for (unsigned i = 0; i < 4000000 && (fdc_read(0x3f4, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    if (result(b, res) != 7)
        return 0;
    memcpy(out_st, res, 3);
    if (out_buf && dma_count > 0)
        memcpy(out_buf, dma_bytes, dma_count <= buf_len ? dma_count : buf_len);
    return 1;
}

static int
fdc_write_sector(test_hw_t *b, int is_hd, int mfm,
                 uint8_t c, uint8_t h, uint8_t r, uint8_t n,
                 uint8_t out_st[3], const uint8_t *in_buf, unsigned buf_len)
{
    (void) is_hd;
    const uint8_t cmd[]  = { (uint8_t) (mfm ? 0x45 : 0x05), (uint8_t) (h << 2), c, h, r, n, r, 0x1b, 0xff };
    uint8_t       res[7] = { 0 };
    dma_target           = 2;
    dma_tx_len           = buf_len;
    dma_tx_pos           = 0;
    memcpy(dma_tx_bytes, in_buf, buf_len);
    command(b, cmd, sizeof(cmd));
    for (unsigned i = 0; i < 2000000 && (fdc_read(0x3f4, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    if (result(b, res) != 7)
        return 0;
    memcpy(out_st, res, 3);
    return 1;
}

static int
fdc_format_track(test_hw_t *b, int is_hd, int mfm, uint8_t c, uint8_t h,
                 uint8_t n, uint8_t spt, uint8_t fill, uint8_t out_st[3])
{
    (void) is_hd;
    const uint8_t cmd[]  = { (uint8_t) (mfm ? 0x4d : 0x0d), (uint8_t) (h << 2), n, spt, 0x1b, fill };
    uint8_t       res[7] = { 0 };
    dma_target           = 2;
    dma_tx_len           = (unsigned) spt * 4u;
    dma_tx_pos           = 0;
    for (uint8_t s = 0; s < spt; s++) {
        dma_tx_bytes[s * 4 + 0] = c;
        dma_tx_bytes[s * 4 + 1] = h;
        dma_tx_bytes[s * 4 + 2] = (uint8_t) (s + 1);
        dma_tx_bytes[s * 4 + 3] = n;
    }
    command(b, cmd, sizeof(cmd));
    for (unsigned i = 0; i < 4000000 && (fdc_read(0x3f4, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    if (result(b, res) != 7)
        return 0;
    memcpy(out_st, res, 3);
    return 1;
}

/* ---- 1. Error Handling & CIFF Validation ---- */

static void
test_malformed_inputs(void)
{
    const char *bad_psi = "pce-test-bad.psi";
    const char *bad_pri = "pce-test-bad.pri";
    const char *bad_pfi = "pce-test-bad.pfi";

    /* Bad magic */
    FILE *fp = fopen(bad_psi, "wb");
    fwrite("NOPE\x00\x00\x00\x00\x00\x00\x00\x00", 1, 12, fp);
    fclose(fp);

    test_hw_t b;
    fdc_t     f;
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, bad_psi);
    psi_load(&drives[0], (char *) bad_psi);
    CHECK(drives[0].local == NULL && drives[0].empty == 1 && drives[0].image_path[0] == 0);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(bad_psi);

    /* Bad CRC in PRI */
    fp = fopen(bad_pri, "wb");
    uint8_t hdr[4] = { 0 };
    write_ciff_chunk(fp, 0x50524920u, hdr, 4);
    /* Corrupt END chunk CRC */
    fwrite("END \x00\x00\x00\x00\x00\x00\x00\x00", 1, 12, fp);
    fclose(fp);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, bad_pri);
    pri_load(&drives[0], (char *) bad_pri);
    CHECK(drives[0].local == NULL && drives[0].empty == 1);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(bad_pri);

    /* Missing END in PFI */
    fp = fopen(bad_pfi, "wb");
    write_ciff_chunk(fp, 0x50464920u, hdr, 4);
    fclose(fp);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, bad_pfi);
    pfi_load(&drives[0], (char *) bad_pfi);
    CHECK(drives[0].local == NULL && drives[0].empty == 1);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(bad_pfi);

    /* PFI pulse code cut off at the end of its DATA chunk */
    uint8_t trk[16];
    fp = fopen(bad_pfi, "wb");
    write_ciff_chunk(fp, 0x50464920u, hdr, 4);
    pce_set_u32_be(trk, 0, 0);
    pce_set_u32_be(trk, 4, 0);
    pce_set_u32_be(trk, 8, 24000000u);
    write_ciff_chunk(fp, PCE_CHUNK_TRAK, trk, 12);
    const uint8_t cut[] = { 0x60, 0x60, 0x02, 0x01 };
    write_ciff_chunk(fp, PCE_CHUNK_DATA, cut, sizeof(cut));
    write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0);
    fclose(fp);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, bad_pfi);
    pfi_load(&drives[0], (char *) bad_pfi);
    CHECK(drives[0].local == NULL && drives[0].empty == 1);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(bad_pfi);

    /* A TEXT chunk over the size limit is skipped, CRC checked, and the
       image still loads */
    const uint32_t big_len = PCE_MAX_TEXT_SIZE + 1u;
    uint8_t       *big     = (uint8_t *) malloc(big_len);
    uint8_t       *data    = (uint8_t *) calloc(1, 12500);
    CHECK(big != NULL && data != NULL);
    memset(big, 'A', big_len);
    fp = fopen(bad_pri, "wb");
    write_ciff_chunk(fp, 0x50524920u, hdr, 4);
    write_ciff_chunk(fp, PCE_CHUNK_TEXT, big, big_len);
    pce_set_u32_be(trk, 0, 0);
    pce_set_u32_be(trk, 4, 0);
    pce_set_u32_be(trk, 8, 100000u);
    pce_set_u32_be(trk, 12, 500000u);
    write_ciff_chunk(fp, PCE_CHUNK_TRAK, trk, 16);
    write_ciff_chunk(fp, PCE_CHUNK_DATA, data, 12500);
    write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0);
    fclose(fp);
    free(big);
    free(data);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, bad_pri);
    drives[0].read_only = 1;
    pri_load(&drives[0], (char *) bad_pri);
    CHECK(drives[0].local != NULL);
    pri_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(bad_pri);
}

/* ---- 2. Synthetic PSI Tests (MFM DD/HD, FM, Weak, Alt, OFFS, TIME, Write, Format, 86F Export) ---- */

static void
make_synthetic_psi(const char *path)
{
    FILE *fp = fopen(path, "wb");
    CHECK(fp != NULL);
    uint8_t hdr[16] = { 0, 0, 0x02, 0x00 }; /* v0, IBM MFM DD */
    CHECK(write_ciff_chunk(fp, 0x50534920u, hdr, 4) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_TEXT, (const uint8_t *) "\nTest PSI\n", 10) == 0);

    /* Track 0 Head 0: 9 sectors MFM DD:
     * S1 normal, S2 compressed(0x5a), S3 CRC_DATA, S4 DEL_DAM, S5 NO_DAM,
     * S6 WEAK, S7 ALT (2 alternates), S8 TIME (slow), S9 CRC_ID */
    uint8_t sdata[512];
    for (int s = 1; s <= 9; s++) {
        uint8_t sh[8] = { 0, 0, 0, (uint8_t) s, 0x02, 0x00, 0x00, 0x00 };
        if (s == 2) {
            sh[6] = 0x01;
            sh[7] = 0x5a;
        }
        if (s == 3)
            sh[6] = 0x04;
        CHECK(write_ciff_chunk(fp, 0x53454354u, sh, 8) == 0);

        if (s == 4 || s == 5 || s == 9) {
            uint8_t ibmm[6] = { 0, 0, (uint8_t) s, 2, 0, 0 };
            if (s == 4)
                ibmm[4] = 0x04; /* DEL_DAM */
            else if (s == 5)
                ibmm[4] = 0x08; /* NO_DAM */
            else if (s == 9)
                ibmm[4] = 0x01; /* CRC_ID */
            CHECK(write_ciff_chunk(fp, 0x49424d4du, ibmm, 6) == 0);
        }

        if (s == 8) {
            uint8_t tm[4];
            pce_set_u32_be(tm, 0, 8192); /* 2x read time */
            CHECK(write_ciff_chunk(fp, 0x54494d45u, tm, 4) == 0);
        }

        if (s != 2) {
            for (int i = 0; i < 512; i++)
                sdata[i] = (uint8_t) (0x20 + s + i);
            CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, sdata, 512) == 0);
        }

        if (s == 6) {
            uint8_t wmask[512] = { 0 };
            wmask[10]          = 0xff;
            wmask[11]          = 0xff;
            CHECK(write_ciff_chunk(fp, PCE_CHUNK_WEAK, wmask, 512) == 0);
        }

        if (s == 7) {
            /* Alternate sector for S7 with different payload */
            sh[6] = 0x02; /* ALT */
            sh[7] = 0x00;
            CHECK(write_ciff_chunk(fp, 0x53454354u, sh, 8) == 0);
            for (int i = 0; i < 512; i++)
                sdata[i] = (uint8_t) (0xa0 + i);
            CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, sdata, 512) == 0);
        }
    }

    /* Track 0 Head 1: FM SD (2 sectors, 128 bytes) */
    for (int s = 1; s <= 2; s++) {
        uint8_t sh[8]   = { 0, 0, 1, (uint8_t) s, 0x00, 0x80, 0x00, 0x00 };
        uint8_t ibmf[6] = { 0, 1, (uint8_t) s, 0, 0, 0 }; /* FM DD */
        CHECK(write_ciff_chunk(fp, 0x53454354u, sh, 8) == 0);
        CHECK(write_ciff_chunk(fp, 0x49424d46u, ibmf, 6) == 0);
        memset(sdata, (uint8_t) (0x70 + s), 128);
        CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, sdata, 128) == 0);
    }

    CHECK(write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0) == 0);
    fclose(fp);
}

static void
test_psi_synthetic(void)
{
    const char *psi_path = "pce-synth.psi";
    const char *exp_path = "pce-synth-psi.86f";
    make_synthetic_psi(psi_path);

    test_hw_t b;
    fdc_t     f;
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, psi_path);
    psi_load(&drives[0], (char *) psi_path);
    CHECK(drives[0].local != NULL && !drives[0].writeprot);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);

    uint8_t st[3], buf1[512], buf2[512], id[4];
    fdc_seek_cyl(&b, 0, 0);

    /* Normal sector S1 */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0) && !st[1] && !st[2]);
    CHECK(buf1[0] == 0x21 && buf1[100] == (uint8_t) (0x21 + 100));

    /* Compressed sector S2 */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 2, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0) && buf1[0] == 0x5a && buf1[511] == 0x5a);

    /* Data CRC error S3 */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 3, 2, st, buf1, 512));
    CHECK((st[0] & 0xc0) == 0x40 && (st[1] & 0x20) && (st[2] & 0x20));

    /* Deleted DAM S4 */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 4, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0) && (st[2] & 0x40));
    CHECK(fdc_read_sector(&b, 0, 1, 1, 0, 0, 4, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0) && !(st[2] & 0x40));

    /* Missing DAM S5 */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 5, 2, st, buf1, 512));
    CHECK((st[0] & 0xc0) == 0x40 && (st[1] & 0x01) && (st[2] & 0x01));

    /* Weak bits S6: two reads differ at bytes 10..11 */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 6, 2, st, buf1, 512));
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 6, 2, st, buf2, 512));
    CHECK(buf1[10] != buf2[10] || buf1[11] != buf2[11]);

    /* Alternate sector S7: cycles between 0x27.. and 0xa0.. across revolutions */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 7, 2, st, buf1, 512));
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 7, 2, st, buf2, 512));
    CHECK((buf1[0] == 0x27 && buf2[0] == 0xa0) || (buf1[0] == 0xa0 && buf2[0] == 0x27));

    /* TIME S8: byteperiod doubles over S8 */
    const uint64_t bp_nom = drives[0].fmt.byteperiod(&drives[0]);
    /* Read S8, check normal read */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 8, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0));
    (void) bp_nom;

    /* CRC_ID S9: sector not found / ID CRC */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 9, 2, st, buf1, 512));
    CHECK((st[0] & 0xc0) == 0x40);

    /* FM track on Head 1 */
    CHECK(fdc_read_id(&b, 0, 1, 0, id, st));
    CHECK(!(st[0] & 0xc0) && id[0] == 0 && id[1] == 1 && id[3] == 0);
    CHECK(fdc_read_sector(&b, 0, 0, 0, 0, 1, 1, 0, st, buf1, 128));
    CHECK(!(st[0] & 0xc0) && buf1[0] == 0x71 && buf1[127] == 0x71);

    /* Write sector S1 + writeback + reload */
    memset(buf2, 0x3c, 512);
    CHECK(fdc_write_sector(&b, 0, 1, 0, 0, 1, 2, st, buf2, 512));
    CHECK(!(st[0] & 0xc0));

    /* Export to 86F */
    CHECK(d86f_export(&drives[0], (char *) exp_path) == 1);

    fdd_set_motor_enable(&drives[0], 0);
    psi_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    /* Reload modified PSI and verify S1 persisted */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, psi_path);
    psi_load(&drives[0], (char *) psi_path);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0) && buf1[0] == 0x3c && buf1[511] == 0x3c);

    /* Format track 1 and verify */
    drives[0].writeprot = 0; /* test writable format on reloaded */
    fdd_set_motor_enable(&drives[0], 0);
    psi_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, psi_path);
    psi_load(&drives[0], (char *) psi_path);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);
    fdc_seek_cyl(&b, 0, 1);
    CHECK(fdc_format_track(&b, 0, 1, 1, 0, 2, 9, 0xe5, st));
    CHECK(!(st[0] & 0xc0));
    CHECK(fdc_read_sector(&b, 0, 1, 0, 1, 0, 5, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0) && buf1[0] == 0xe5 && buf1[511] == 0xe5);
    fdd_set_motor_enable(&drives[0], 0);
    psi_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    /* Verify exported 86F loads and reads S1 */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, exp_path);
    d86f_load(&drives[0], (char *) exp_path);
    CHECK(drives[0].d86f_priv != NULL);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdd_do_seek(&drives[0], 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf1, 512));
    CHECK(!(st[0] & 0xc0) && buf1[0] == 0x3c);
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    remove(psi_path);
    remove(exp_path);
}

/* ---- 3. Synthetic PRI Tests (MFM, FM, WEAK, FUZZ, BCLK, Write, Format, 86F Export) ---- */

static void
make_synthetic_pri(const char *path)
{
    FILE *fp = fopen(path, "wb");
    CHECK(fp != NULL);
    uint8_t hdr[16] = { 0 };
    CHECK(write_ciff_chunk(fp, 0x50524920u, hdr, 4) == 0);

    uint8_t *tbuf = (uint8_t *) calloc(1, 25000);
    CHECK(tbuf != NULL);

    /* Track 0 Head 0: MFM DD, 9 sectors, weak bits at sector 2, BCLK at sector 3 */
    const uint32_t bits0 = build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x10, 0);
    pce_set_u32_be(hdr, 0, 0);
    pce_set_u32_be(hdr, 4, 0);
    pce_set_u32_be(hdr, 8, bits0);
    pce_set_u32_be(hdr, 12, 500000u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_TRAK, hdr, 16) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, tbuf, (bits0 + 7u) / 8u) == 0);

    /* Add WEAK chunk in sector 2 data area (around bit 15000) */
    uint8_t wk[8];
    pce_set_u32_be(wk, 0, 15000u);
    pce_set_u32_be(wk, 4, 0x55555555u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_WEAK, wk, 8) == 0);

    /* Add BCLK chunk (half speed 0x8000 at bit 30000, restore 0 at bit 35000) */
    uint8_t bc[16];
    pce_set_u32_be(bc, 0, 30000u);
    pce_set_u32_be(bc, 4, 0x8000u);
    pce_set_u32_be(bc, 8, 35000u);
    pce_set_u32_be(bc, 12, 0u);
    CHECK(write_ciff_chunk(fp, 0x42434c4bu, bc, 16) == 0);

    /* Track 0 Head 1: FM SD, 2 sectors, legacy FUZZ chunk */
    const uint32_t bits1 = build_fm_track(tbuf, 50000u, 50000u, 0, 1, 2, 0, 0x50);
    pce_set_u32_be(hdr, 0, 0);
    pce_set_u32_be(hdr, 4, 1);
    pce_set_u32_be(hdr, 8, bits1);
    pce_set_u32_be(hdr, 12, 250000u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_TRAK, hdr, 16) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, tbuf, (bits1 + 7u) / 8u) == 0);
    pce_set_u32_be(wk, 0, 5000u);
    pce_set_u32_be(wk, 4, 0x00ff0000u);
    CHECK(write_ciff_chunk(fp, 0x46555a5au, wk, 8) == 0);

    CHECK(write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0) == 0);
    free(tbuf);
    fclose(fp);
}

static void
test_pri_synthetic(void)
{
    const char *pri_path = "pce-synth.pri";
    const char *exp_path = "pce-synth-pri.86f";
    make_synthetic_pri(pri_path);

    test_hw_t b;
    fdc_t     f;
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, pri_path);
    pri_load(&drives[0], (char *) pri_path);
    CHECK(drives[0].local != NULL && !drives[0].writeprot);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);

    uint8_t st[3], buf[512], id[4];
    fdc_seek_cyl(&b, 0, 0);

    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x11 && buf[10] == 0x1b);

    /* Weak bits at bit 21000 cause CRC error on sector 2 */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 2, 2, st, buf, 512));
    CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));

    /* BCLK check at bit 31000 */
    d86f_set_track_pos(&drives[0], 1000u);
    const uint64_t bp1 = drives[0].fmt.byteperiod(&drives[0]);
    d86f_set_track_pos(&drives[0], 31000u);
    const uint64_t bp2 = drives[0].fmt.byteperiod(&drives[0]);
    CHECK(bp2 > bp1);

    /* FM on Head 1 */
    CHECK(fdc_read_id(&b, 0, 1, 0, id, st));
    CHECK(!(st[0] & 0xc0) && id[0] == 0 && id[1] == 1 && id[3] == 0);
    CHECK(fdc_read_sector(&b, 0, 0, 0, 0, 1, 1, 0, st, buf, 128));
    CHECK(!(st[0] & 0xc0));

    /* Write sector 1 + writeback + reload */
    memset(buf, 0x6b, 512);
    CHECK(fdc_write_sector(&b, 0, 1, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0));

    CHECK(d86f_export(&drives[0], (char *) exp_path) == 1);

    fdd_set_motor_enable(&drives[0], 0);
    pri_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, pri_path);
    pri_load(&drives[0], (char *) pri_path);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x6b && buf[511] == 0x6b);
    fdd_set_motor_enable(&drives[0], 0);
    pri_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    /* Verify exported 86F loads and reads S1 */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, exp_path);
    d86f_load(&drives[0], (char *) exp_path);
    CHECK(drives[0].d86f_priv != NULL);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);
    fdd_do_seek(&drives[0], 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x6b);

    /* The BCLK events became a variable bit rate track (bits 2-0 = 111b) that
       resolves to 250 kbps MFM, and native 86F plays its clock changes. */
    fdd_set_head(&drives[0], 0);
    CHECK((drives[0].d86f_handler.side_flags(&drives[0]) & 7) == D86F_RATE_VARIABLE);
    CHECK((d86f_track_flags(&drives[0]) & 0x0f) == 0x0a);
    d86f_set_track_pos(&drives[0], 1000u);
    const uint64_t vbr_bp1 = drives[0].fmt.byteperiod(&drives[0]);
    d86f_set_track_pos(&drives[0], 31000u);
    const uint64_t vbr_bp2 = drives[0].fmt.byteperiod(&drives[0]);
    d86f_set_track_pos(&drives[0], 36000u);
    const uint64_t vbr_bp3 = drives[0].fmt.byteperiod(&drives[0]);
    CHECK(vbr_bp1 == bp1 && vbr_bp2 == bp2 && vbr_bp3 == bp1);

    /* A sector write rewrites the track in place and keeps its table. */
    memset(buf, 0x5c, 512);
    CHECK(fdc_write_sector(&b, 0, 1, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0));
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, exp_path);
    d86f_load(&drives[0], (char *) exp_path);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);
    fdd_do_seek(&drives[0], 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x5c);
    fdd_set_head(&drives[0], 0);
    CHECK((drives[0].d86f_handler.side_flags(&drives[0]) & 7) == D86F_RATE_VARIABLE);
    d86f_set_track_pos(&drives[0], 31000u);
    CHECK(drives[0].fmt.byteperiod(&drives[0]) == bp2);

    /* Formatting turns it back into a normal track at the controller's rate. */
    CHECK(fdc_format_track(&b, 0, 1, 0, 0, 2, 9, 0xe5, st));
    CHECK(!(st[0] & 0xc0));
    fdd_set_head(&drives[0], 0);
    CHECK((drives[0].d86f_handler.side_flags(&drives[0]) & 7) == 2);
    d86f_set_track_pos(&drives[0], 31000u);
    CHECK(drives[0].fmt.byteperiod(&drives[0]) == bp1);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 5, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0xe5);
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    remove(pri_path);
    remove(exp_path);
}

/* ---- 4. Synthetic PFI Tests & Internal PFI->86F Converter ---- */

static void
pfi_encode_pulse_stream(uint8_t *dst, size_t *dst_len, uint32_t *idx_buf, uint32_t *idx_cnt,
                        const uint8_t *bits, uint32_t size_bits, uint32_t bit_clock,
                        uint32_t pfi_clock, unsigned revs, int weak_bit_pos, uint32_t slow_start, uint32_t slow_end)
{
    uint32_t sval  = 0;
    uint32_t dval  = 0;
    uint32_t total = 0;
    size_t   out   = 0;

    *idx_cnt = 0;
    const uint32_t slack = bit_clock / 20u;
    uint32_t       j            = (size_bits - (slack % size_bits)) % size_bits;
    const uint32_t n            = revs * size_bits + 2u * slack;
    int            prev_dropped = 0;

    for (uint32_t i = 0; i < n; i++) {
        uint32_t cur_dclk = pfi_clock;
        if (slow_end > slow_start && j >= slow_start && j < slow_end)
            cur_dclk = (pfi_clock * 104u) / 100u; /* 4% slower bitcell */

        sval += cur_dclk;
        dval += sval / bit_clock;
        sval %= bit_clock;

        int bit_on = pce_bit_get(bits, j);
        /* Suppress non-consecutive pulses on rev 1 in [weak_bit_pos..+128) to create reliable multi-rev weak bits */
        if (weak_bit_pos >= 0 && (*idx_cnt == 2u) &&
            j >= (uint32_t) weak_bit_pos && j < (uint32_t) weak_bit_pos + 128u && bit_on) {
            if (!prev_dropped) {
                bit_on       = 0;
                prev_dropped = 1;
            } else {
                prev_dropped = 0;
            }
        } else if (bit_on) {
            prev_dropped = 0;
        }

        if (bit_on) {
            uint32_t v = dval;
            if (v >= 8u && v <= 0xffu) {
                dst[out++] = (uint8_t) v;
            } else if (v <= 0x03ffu) {
                dst[out++] = (uint8_t) (0x04u | (v >> 8));
                dst[out++] = (uint8_t) (v & 0xffu);
            } else if (v <= 0xffffu) {
                dst[out++] = 0x01u;
                dst[out++] = (uint8_t) (v >> 8);
                dst[out++] = (uint8_t) (v & 0xffu);
            } else {
                dst[out++] = 0x03u;
                dst[out++] = (uint8_t) (v >> 24);
                dst[out++] = (uint8_t) (v >> 16);
                dst[out++] = (uint8_t) (v >> 8);
                dst[out++] = (uint8_t) (v & 0xffu);
            }
            total += dval;
            dval = 0;
        }

        j++;
        if (j >= size_bits) {
            if (*idx_cnt < 16u)
                idx_buf[(*idx_cnt)++] = total + dval;
            j = 0;
        }
    }

    *dst_len = out;
}

static void
make_synthetic_pfi(const char *path)
{
    FILE *fp = fopen(path, "wb");
    CHECK(fp != NULL);
    uint8_t hdr[12] = { 0 };
    CHECK(write_ciff_chunk(fp, 0x50464920u, hdr, 4) == 0);

    uint8_t *tbuf = (uint8_t *) calloc(1, 25000);
    uint8_t *pbuf = (uint8_t *) malloc(500000);
    CHECK(tbuf != NULL && pbuf != NULL);

    /* Track 0 Head 0: MFM DD (500kHz bitclock @ 24MHz PFI clock), 3 revs,
     * with a multi-rev weak bit at bit 21000 and slow clock region [30000..36000) */
    const uint32_t bits0 = build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0);
    size_t         plen  = 0;
    uint32_t       idx[16];
    uint32_t       icnt = 0;
    pfi_encode_pulse_stream(pbuf, &plen, idx, &icnt, tbuf, bits0, 500000u, 24000000u, 3u, 15000, 30000u, 36000u);

    pce_set_u32_be(hdr, 0, 0);
    pce_set_u32_be(hdr, 4, 0);
    pce_set_u32_be(hdr, 8, 24000000u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_TRAK, hdr, 12) == 0);

    uint8_t ibuf[64];
    for (uint32_t i = 0; i < icnt; i++)
        pce_set_u32_be(ibuf, i * 4u, idx[i]);
    CHECK(write_ciff_chunk(fp, 0x494e4458u, ibuf, icnt * 4u) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, pbuf, (uint32_t) plen) == 0);

    /* Track 0 Head 1: FM SD (250kHz bitclock @ 24MHz PFI clock), 2 revs */
    const uint32_t bits1 = build_fm_track(tbuf, 50000u, 50000u, 0, 1, 2, 0, 0x50);
    pfi_encode_pulse_stream(pbuf, &plen, idx, &icnt, tbuf, bits1, 250000u, 24000000u, 2u, -1, 0, 0);

    pce_set_u32_be(hdr, 0, 0);
    pce_set_u32_be(hdr, 4, 1);
    pce_set_u32_be(hdr, 8, 24000000u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_TRAK, hdr, 12) == 0);
    for (uint32_t i = 0; i < icnt; i++)
        pce_set_u32_be(ibuf, i * 4u, idx[i]);
    CHECK(write_ciff_chunk(fp, 0x494e4458u, ibuf, icnt * 4u) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, pbuf, (uint32_t) plen) == 0);

    CHECK(write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0) == 0);
    free(pbuf);
    free(tbuf);
    fclose(fp);
}

static void
test_pfi_and_converter(void)
{
    const char *pfi_path  = "pce-synth.pfi";
    const char *conv_path = "pce-conv-pfi.86f";
    const char *exp_path  = "pce-exp-pfi.86f";
    make_synthetic_pfi(pfi_path);

    /* 1. Direct internal converter pfi_convert_to_86f() */
    CHECK(pfi_convert_to_86f(pfi_path, conv_path) == 1);

    /* Load converted .86f on thick-track 5.25" 360K drive */
    test_hw_t b;
    fdc_t     f;
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, conv_path);
    d86f_load(&drives[0], (char *) conv_path);
    CHECK(drives[0].d86f_priv != NULL);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdd_do_seek(&drives[0], 0);
    fdc_seek_cyl(&b, 0, 0);

    uint8_t st[3], buf[512], id[4];
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x31 && buf[100] == (uint8_t) (0x31 + 100));
    /* Weak bit from multi-rev PFI should trigger CRC error on sector 2 in converted 86F */
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 2, 2, st, buf, 512));
    CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));
    /* FM Head 1 */
    CHECK(fdc_read_id(&b, 0, 1, 0, id, st));
    CHECK(!(st[0] & 0xc0) && id[0] == 0 && id[1] == 1 && id[3] == 0);
    CHECK(fdc_read_sector(&b, 0, 0, 0, 0, 1, 1, 0, st, buf, 128));
    CHECK(!(st[0] & 0xc0));

    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    /* Load converted .86f on double-step 1.44M drive as well */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, conv_path);
    d86f_load(&drives[0], (char *) conv_path);
    fdc_prep_drive(&b, &f, 0, "35_2hd", 1, 0);
    fdd_do_seek(&drives[0], 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x31);
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    /* 2. Live PFI mount + d86f_export() hook */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, pfi_path);
    pfi_load(&drives[0], (char *) pfi_path);
    CHECK(drives[0].local != NULL && drives[0].writeprot);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdc_seek_cyl(&b, 0, 0);

    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x31);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 4, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x34);

    /* BCLK check in slow region */
    d86f_set_track_pos(&drives[0], 1000u);
    const uint64_t bp1 = drives[0].fmt.byteperiod(&drives[0]);
    d86f_set_track_pos(&drives[0], 33000u);
    const uint64_t bp2 = drives[0].fmt.byteperiod(&drives[0]);
    CHECK(bp2 > bp1);

    CHECK(d86f_export(&drives[0], (char *) exp_path) == 1);

    fdd_set_motor_enable(&drives[0], 0);
    pfi_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    /* Verify d86f_export output loads cleanly */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, exp_path);
    d86f_load(&drives[0], (char *) exp_path);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdd_do_seek(&drives[0], 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x31);

    /* The decoded clock changes survive the export as a 111b track. */
    fdd_set_head(&drives[0], 0);
    CHECK((drives[0].d86f_handler.side_flags(&drives[0]) & 7) == D86F_RATE_VARIABLE);
    CHECK((d86f_track_flags(&drives[0]) & 0x0f) == 0x0a);
    d86f_set_track_pos(&drives[0], 1000u);
    const uint64_t exp_bp1 = drives[0].fmt.byteperiod(&drives[0]);
    d86f_set_track_pos(&drives[0], 33000u);
    const uint64_t exp_bp2 = drives[0].fmt.byteperiod(&drives[0]);
    /* The live drive plays whichever revolution it is on; the export keeps
       revolution 0, whose slow region decodes within a fraction of a percent. */
    CHECK(exp_bp1 == bp1 && exp_bp2 > exp_bp1);
    CHECK((exp_bp2 > bp2 ? exp_bp2 - bp2 : bp2 - exp_bp2) < bp2 / 1000u);
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    remove(pfi_path);
    remove(conv_path);
    remove(exp_path);
}

/* ---- 86F variable bit rate helpers ---- */

static void
test_vbr_helpers(void)
{
    /* Standard rate codes, MFM and FM. */
    CHECK(d86f_rate_code_hz(0x08) == 1000000u && d86f_rate_code_hz(0x0a) == 500000u);
    CHECK(d86f_rate_code_hz(0x09) == 600000u && d86f_rate_code_hz(0x0b) == 2000000u);
    CHECK(d86f_rate_code_hz(0x0d) == 4000000u && d86f_rate_code_hz(0x02) == 250000u);

    /* Nearest standard rate for the controller checks. */
    CHECK(d86f_nearest_rate_code(500000u, 1) == 2);
    CHECK(d86f_nearest_rate_code(520000u, 1) == 2);
    CHECK(d86f_nearest_rate_code(580000u, 1) == 1);
    CHECK(d86f_nearest_rate_code(950000u, 1) == 0);
    CHECK(d86f_nearest_rate_code(250000u, 0) == 2);
    CHECK(d86f_nearest_rate_code(500000u, 0) == 0);
    CHECK(d86f_nearest_rate_code(0u, 1) == 2);

    /* Events: half speed doubles the period, 0 restores the base, the clock
       at the end of the track carries over the index, and the scale clamps. */
    const d86f_clock_evt_t evts[] = { { 100u, 0x8000u }, { 200u, 0u }, { 300u, 0x20000u } };
    CHECK(d86f_clock_scale_period(1000u, evts, 3, 150u) == 2000u);
    CHECK(d86f_clock_scale_period(1000u, evts, 3, 250u) == 1000u);
    CHECK(d86f_clock_scale_period(1000u, evts, 3, 350u) == 500u);
    CHECK(d86f_clock_scale_period(1000u, evts, 3, 50u) == 500u);
    const d86f_clock_evt_t slow[] = { { 0u, 0x1000u } };
    CHECK(d86f_clock_scale_period(1000u, slow, 1, 10u) == 4000u);
    CHECK(d86f_clock_scale_period(1000u, NULL, 0, 10u) == 1000u);
}

/* ---- 5. Review Regression Tests (#3, #8, #9, #10, #12) ---- */

static void
test_review_regressions(void)
{
    test_hw_t b;
    fdc_t     f;
    uint8_t   st[3], buf[512];

    /* Issue #3: PSI short sector (SECT.size=256, IBMM N=2) writes 256 bytes + CRC, causing CRC error when read as 512B */
    const char *short_psi = "pce-short.psi";
    FILE       *fp        = fopen(short_psi, "wb");
    CHECK(fp != NULL);
    uint8_t hdr[8] = { 0, 0, 0x02, 0x00 };
    CHECK(write_ciff_chunk(fp, 0x50534920u, hdr, 4) == 0);
    uint8_t sh[8]   = { 0, 0, 0, 1, 0x01, 0x00, 0x00, 0x00 }; /* size=256 */
    uint8_t ibmm[6] = { 0, 0, 1, 2, 0, 0 };                   /* N=2 (512B) */
    uint8_t s256[256];
    memset(s256, 0x33, sizeof(s256));
    CHECK(write_ciff_chunk(fp, 0x53454354u, sh, 8) == 0);
    CHECK(write_ciff_chunk(fp, 0x49424d4du, ibmm, 6) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, s256, 256) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0) == 0);
    fclose(fp);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, short_psi);
    psi_load(&drives[0], (char *) short_psi);
    CHECK(drives[0].local != NULL);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20)); /* Data CRC error from short-encoded sector */
    CHECK(buf[0] == 0x33 && buf[255] == 0x33);
    fdd_set_motor_enable(&drives[0], 0);
    psi_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(short_psi);

    /* Issue #10 (PSI): formatting side 1 of a single-sided PSI promotes to 2 sides */
    const char *ss_psi = "pce-ss.psi";
    fp                 = fopen(ss_psi, "wb");
    CHECK(fp != NULL);
    CHECK(write_ciff_chunk(fp, 0x50534920u, hdr, 4) == 0);
    uint8_t sh_ss[8] = { 0, 0, 0, 1, 0x02, 0x00, 0x01, 0xaa };
    CHECK(write_ciff_chunk(fp, 0x53454354u, sh_ss, 8) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0) == 0);
    fclose(fp);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, ss_psi);
    psi_load(&drives[0], (char *) ss_psi);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_format_track(&b, 0, 1, 0, 1, 2, 9, 0x55, st));
    CHECK(!(st[0] & 0xc0));
    fdd_set_motor_enable(&drives[0], 0);
    psi_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, ss_psi);
    psi_load(&drives[0], (char *) ss_psi);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 1, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x55 && buf[511] == 0x55);
    fdd_set_motor_enable(&drives[0], 0);
    psi_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(ss_psi);

    /* Issue #8, #9, #10 (PRI): weak-bit DATA preservation, clean writeback skip, and side-1 format promotion */
    const char *ss_pri = "pce-ss.pri";
    uint8_t    *tbuf   = (uint8_t *) calloc(1, 25000);
    CHECK(tbuf != NULL);
    const uint32_t bits0 = build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x20, 0);
    fp                   = fopen(ss_pri, "wb");
    CHECK(fp != NULL);
    uint8_t phdr[16] = { 0 };
    CHECK(write_ciff_chunk(fp, 0x50524920u, phdr, 4) == 0);
    pce_set_u32_be(phdr, 0, 0);
    pce_set_u32_be(phdr, 4, 0);
    pce_set_u32_be(phdr, 8, bits0);
    pce_set_u32_be(phdr, 12, 500000u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_TRAK, phdr, 16) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, tbuf, (bits0 + 7u) / 8u) == 0);
    /* Weak mask in sector 2 data (bit 15000) where original DATA bits are mostly 0 */
    uint8_t wk[8];
    pce_set_u32_be(wk, 0, 15000u);
    pce_set_u32_be(wk, 4, 0x55555555u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_WEAK, wk, 8) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0) == 0);
    fclose(fp);
    free(tbuf);

    uint8_t orig_weak_bytes[4];
    memcpy(orig_weak_bytes, ((uint8_t *) (void *) &bits0), 0); /* silence unused */
    fp = fopen(ss_pri, "rb");
    CHECK(fp != NULL);
    pce_ciff_t rc;
    pce_ciff_init(&rc, fp);
    while (pce_ciff_read_id(&rc) == 0) {
        if (rc.ckid == PCE_CHUNK_DATA) {
            uint8_t *tmp = (uint8_t *) malloc(rc.cksize);
            CHECK(pce_ciff_read(&rc, tmp, rc.cksize) == 0);
            memcpy(orig_weak_bytes, tmp + (15000u / 8u), 4);
            free(tmp);
        }
        pce_ciff_read_crc(&rc);
        if (rc.ckid == PCE_CHUNK_END)
            break;
    }
    fclose(fp);

    /* Write sector 1 (not sector 2) and format side 1 */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, ss_pri);
    pri_load(&drives[0], (char *) ss_pri);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);
    fdc_seek_cyl(&b, 0, 0);
    memset(buf, 0x77, 512);
    CHECK(fdc_write_sector(&b, 0, 1, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0));
    CHECK(fdc_format_track(&b, 0, 1, 0, 1, 2, 9, 0x88, st));
    CHECK(!(st[0] & 0xc0));
    fdd_set_motor_enable(&drives[0], 0);
    pri_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    /* Verify original DATA bytes under weak mask on track 0/0 were NOT overwritten with 1s */
    fp = fopen(ss_pri, "rb");
    CHECK(fp != NULL);
    pce_ciff_init(&rc, fp);
    int checked_orig = 0;
    while (pce_ciff_read_id(&rc) == 0) {
        if (rc.ckid == PCE_CHUNK_DATA && !checked_orig) {
            uint8_t *tmp = (uint8_t *) malloc(rc.cksize);
            CHECK(pce_ciff_read(&rc, tmp, rc.cksize) == 0);
            CHECK(memcmp(orig_weak_bytes, tmp + (15000u / 8u), 4) == 0);
            free(tmp);
            checked_orig = 1;
        }
        pce_ciff_read_crc(&rc);
        if (rc.ckid == PCE_CHUNK_END)
            break;
    }
    fclose(fp);
    CHECK(checked_orig == 1);

    /* Reload and verify side 1 is readable and clean close skips writeback */
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, ss_pri);
    pri_load(&drives[0], (char *) ss_pri);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 1, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x88 && buf[511] == 0x88);
    fdd_set_motor_enable(&drives[0], 0);
    pri_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(ss_pri);

    /* Issue #12 (PFI): 3-rev weak bit injected ONLY on rev 2 (*idx_cnt == 3u) is detected in converted 86F */
    const char *pfi3_path = "pce-rev2.pfi";
    const char *conv3_path = "pce-rev2.86f";
    tbuf                  = (uint8_t *) calloc(1, 25000);
    uint8_t *pbuf         = (uint8_t *) malloc(500000);
    CHECK(tbuf != NULL && pbuf != NULL);
    const uint32_t mbits = build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0);
    /* Inject weak pulses ONLY on rev 2 (*idx_cnt == 3u) by calling pfi_encode_pulse_stream?
     * Easier: build 4 revs and patch rev 2 directly via helper? We can reuse pfi_encode_pulse_stream with revs=3 and check rev 1;
     * Wait: let's test idx_cnt == 3u explicitly by encoding 3 revs with -1 and re-encoding? Even simpler: check rev 2 by flipping
     * a copy of pfi_encode_pulse_stream logic inline on rev 2. */
    uint32_t idx[16];
    uint32_t icnt = 0, sval = 0, dval = 0, total = 0;
    size_t   out = 0;
    const uint32_t slack = 500000u / 20u;
    uint32_t       j     = (mbits - (slack % mbits)) % mbits;
    const uint32_t n     = 4u * mbits + 2u * slack;
    int            prev_dropped = 0;
    for (uint32_t i = 0; i < n; i++) {
        sval += 24000000u;
        dval += sval / 500000u;
        sval %= 500000u;
        int bit_on = pce_bit_get(tbuf, j);
        if (icnt == 3u && j >= 15000u && j < 15128u && bit_on) {
            if (!prev_dropped) {
                bit_on       = 0;
                prev_dropped = 1;
            } else {
                prev_dropped = 0;
            }
        } else if (bit_on) {
            prev_dropped = 0;
        }
        if (bit_on) {
            uint32_t v = dval;
            if (v >= 8u && v <= 0xffu)
                pbuf[out++] = (uint8_t) v;
            else if (v <= 0x03ffu) {
                pbuf[out++] = (uint8_t) (0x04u | (v >> 8));
                pbuf[out++] = (uint8_t) (v & 0xffu);
            } else {
                pbuf[out++] = 0x01u;
                pbuf[out++] = (uint8_t) (v >> 8);
                pbuf[out++] = (uint8_t) (v & 0xffu);
            }
            total += dval;
            dval = 0;
        }
        j++;
        if (j >= mbits) {
            if (icnt < 16u)
                idx[icnt++] = total + dval;
            j = 0;
        }
    }
    fp = fopen(pfi3_path, "wb");
    CHECK(fp != NULL);
    uint8_t pfi_hdr[12] = { 0 };
    CHECK(write_ciff_chunk(fp, 0x50464920u, pfi_hdr, 4) == 0);
    pce_set_u32_be(pfi_hdr, 0, 0);
    pce_set_u32_be(pfi_hdr, 4, 0);
    pce_set_u32_be(pfi_hdr, 8, 24000000u);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_TRAK, pfi_hdr, 12) == 0);
    uint8_t ibuf[64];
    for (uint32_t i = 0; i < icnt; i++)
        pce_set_u32_be(ibuf, i * 4u, idx[i]);
    CHECK(write_ciff_chunk(fp, 0x494e4458u, ibuf, icnt * 4u) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_DATA, pbuf, (uint32_t) out) == 0);
    CHECK(write_ciff_chunk(fp, PCE_CHUNK_END, NULL, 0) == 0);
    fclose(fp);
    free(pbuf);
    free(tbuf);

    CHECK(pfi_convert_to_86f(pfi3_path, conv3_path) == 1);
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, conv3_path);
    d86f_load(&drives[0], (char *) conv3_path);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdd_do_seek(&drives[0], 0);
    fdc_seek_cyl(&b, 0, 0);
    CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 2, 2, st, buf, 512));
    CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20)); /* Weak bit from rev 2 merged into 86F */
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    remove(pfi3_path);
    remove(conv3_path);
}

/* ---- 6. Real Uploaded Image Tests ---- */

static int
read_psi_sector_data(const char *psi_path, uint16_t phys_c, uint8_t phys_h, uint8_t s, uint8_t *out, uint16_t max_len)
{
    FILE *fp = fopen(psi_path, "rb");
    if (fp == NULL)
        return -1;
    pce_ciff_t c;
    pce_ciff_init(&c, fp);
    int      match = 0;
    int      found = -1;
    uint16_t cur_sz = 0;
    uint8_t  buf[8];
    while (pce_ciff_read_id(&c) == 0) {
        if (c.ckid == 0x53454354u && c.cksize >= 8u) {
            if (pce_ciff_read(&c, buf, 8) == 0) {
                const uint16_t sc = pce_get_u16_be(buf, 0);
                const uint8_t  sh = buf[2];
                const uint8_t  sec_s = buf[3];
                cur_sz               = pce_get_u16_be(buf, 4);
                const uint8_t  fl    = buf[6];
                match                = (sc == phys_c && sh == phys_h && sec_s == s && !(fl & 0x02u));
                if (match && (fl & 0x01u)) {
                    const uint16_t n = (cur_sz < max_len) ? cur_sz : max_len;
                    memset(out, buf[7], n);
                    found = (int) n;
                }
            }
        } else if (c.ckid == PCE_CHUNK_DATA && match) {
            const uint32_t n = (c.cksize < max_len) ? c.cksize : max_len;
            if (n > 0 && pce_ciff_read(&c, out, n) == 0)
                found = (int) n;
        }
        pce_ciff_read_crc(&c);
        if (c.ckid == PCE_CHUNK_END || found >= 0)
            break;
    }
    fclose(fp);
    return found;
}

static void
exercise_real_image(const char *path, int kind, const char *ref_psi_path)
{
    /* kind: 0=word100.psi, 1=word115.psi, 2=music_printer.psi, 3=music_printer.pri */
    test_hw_t b;
    fdc_t     f;
    uint8_t   st[3], buf[1024], ref[1024];
    const char *psi_ref = (kind == 3) ? ref_psi_path : path;

    for (int turbo = 0; turbo < 2; turbo++) {
        setup(&b, &f);
        d86f_setup(&drives[0]);
        drives[0].read_only = 1;
        strcpy(drives[0].image_path, path);
        if (kind == 3)
            pri_load(&drives[0], (char *) path);
        else
            psi_load(&drives[0], (char *) path);
        CHECK(drives[0].local != NULL && drives[0].writeprot);
        fdc_prep_drive(&b, &f, 0, "525_2dd", 1, turbo);

        /* Track 0 Head 0 Sector 1 (boot sector) must read cleanly and match PSI DATA */
        fdc_seek_cyl(&b, 0, 0);
        CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
        CHECK(!(st[0] & 0xc0) && !st[1] && !st[2]);
        if (psi_ref != NULL && read_psi_sector_data(psi_ref, 0, 0, 1, ref, 512) == 512)
            CHECK(memcmp(buf, ref, 512) == 0);

        if (kind == 0) {
            /* word100_Program.psi: single-sided 40-track, 8 spt */
            fdc_seek_cyl(&b, 0, 39);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 39, 0, 8, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 39, 0, 8, ref, 512) == 512)
                CHECK(memcmp(buf, ref, 512) == 0);
        } else if (kind == 1) {
            /* word115_program_fix.psi: Track 39 H1 S1, S6 + overlapping S5 (N=3, 1024B) byte-for-byte */
            fdc_seek_cyl(&b, 0, 39);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 39, 1, 1, 1, st, buf, 256));
            CHECK(!(st[0] & 0xc0));
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 39, 1, 1, ref, 256) == 256)
                CHECK(memcmp(buf, ref, 256) == 0);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 39, 1, 6, 1, st, buf, 256));
            CHECK(!(st[0] & 0xc0));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 39, 1, 5, 3, st, buf, 1024));
            CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 39, 1, 5, ref, 1024) == 1024)
                CHECK(memcmp(buf, ref, 1024) == 0);
        } else if (kind == 2 || kind == 3) {
            /* music_printer_plus.1.1.{psi,pri}: Track 5 H0 S1..S9 valid + overlapping S182/S101 (N=3) */
            fdc_seek_cyl(&b, 0, 5);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 1, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 2, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 182, 3, st, buf, 1024));
            CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 5, 0, 182, ref, 1024) == 1024)
                CHECK(memcmp(buf, ref, 1024) == 0);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 101, 3, st, buf, 1024));
            CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 5, 0, 101, ref, 1024) == 1024)
                CHECK(memcmp(buf, ref, 1024) == 0);

            /* Track 16 H0: READ TRACK (0x62, EOT=9, N=2) with damaged Sector 2 ID (170,53,3,0) */
            uint8_t tbuf_rt[4608];
            fdc_seek_cyl(&b, 0, 16);
            CHECK(fdc_read_track(&b, 1, 16, 0, 1, 2, 9, st, tbuf_rt, sizeof(tbuf_rt)));
            CHECK(dma_count == sizeof(tbuf_rt));
            CHECK((st[0] & 0xc0) == 0 && st[1] == 0x24 && st[2] == 0x00);
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 16, 0, 1, ref, 512) == 512)
                CHECK(memcmp(tbuf_rt, ref, 512) == 0);
            /* Sector 2 on Track 16 H0 has PSI s=3 with IBMM=(170,53,3,0) and starts with 00 71 00 b1 19 01 */
            CHECK(tbuf_rt[512] == 0x00 && tbuf_rt[513] == 0x71 && tbuf_rt[514] == 0x00 &&
                  tbuf_rt[515] == 0xb1 && tbuf_rt[516] == 0x19 && tbuf_rt[517] == 0x01);
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 16, 0, 3, ref, 512) == 512)
                CHECK(memcmp(tbuf_rt + 512, ref, 512) == 0);
            /* Sector 3 on Track 16 H0 starts with 2e 00 31 00 35 00 */
            CHECK(tbuf_rt[1024] == 0x2e && tbuf_rt[1025] == 0x00 && tbuf_rt[1026] == 0x31 &&
                  tbuf_rt[1027] == 0x00 && tbuf_rt[1028] == 0x35 && tbuf_rt[1029] == 0x00);

            /* Track 17 H0: S1..S9 (N=2, 512B) valid and match PSI */
            fdc_seek_cyl(&b, 0, 17);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 17, 0, 1, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
            if (psi_ref != NULL && read_psi_sector_data(psi_ref, 17, 0, 1, ref, 512) == 512)
                CHECK(memcmp(buf, ref, 512) == 0);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 17, 0, 9, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
        }

        fdd_set_motor_enable(&drives[0], 0);
        if (kind == 3)
            pri_close(&drives[0]);
        else
            psi_close(&drives[0]);
        d86f_destroy(&drives[0]);
        fifo_close(f.fifo_p);

        if (kind == 3 && turbo == 0) {
            const char *exp_path = "pce-real-mpp.86f";
            setup(&b, &f);
            d86f_setup(&drives[0]);
            drives[0].read_only = 1;
            strcpy(drives[0].image_path, path);
            pri_load(&drives[0], (char *) path);
            CHECK(d86f_export(&drives[0], (char *) exp_path) == 1);
            fdd_set_motor_enable(&drives[0], 0);
            pri_close(&drives[0]);
            d86f_destroy(&drives[0]);
            fifo_close(f.fifo_p);

            setup(&b, &f);
            d86f_setup(&drives[0]);
            strcpy(drives[0].image_path, exp_path);
            d86f_load(&drives[0], (char *) exp_path);
            CHECK(drives[0].d86f_priv != NULL);
            fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
            fdd_do_seek(&drives[0], 0);

            fdc_seek_cyl(&b, 0, 0);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0) && !st[1] && !st[2]);

            fdc_seek_cyl(&b, 0, 5);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 1, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 2, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 182, 3, st, buf, 1024));
            CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));

            fdc_seek_cyl(&b, 0, 17);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 17, 0, 1, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 17, 0, 9, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0));

            fdd_set_motor_enable(&drives[0], 0);
            d86f_close(&drives[0]);
            d86f_destroy(&drives[0]);
            fifo_close(f.fifo_p);
            remove(exp_path);
        }
    }

    printf("Real image OK: %s\n", path);
}

/* ---- KryoFlux stream and SuperCard Pro images ---- */

typedef struct flux_trk_t {
    uint32_t *pulse;
    uint32_t  pulse_cnt;
    uint32_t  index[16];
    uint32_t  index_cnt;
    uint32_t  rev_end[16]; /* Pulse count at the end of each revolution */
} flux_trk_t;

/* Flux for revs revolutions of a bitstream, starting slack cells before
   the index. index[] has the index times, the first one included. */
static void
flux_make_track(flux_trk_t *t, const uint8_t *bits, uint32_t size_bits, uint32_t bit_clock,
                uint32_t clock, unsigned revs, uint32_t slack)
{
    uint32_t sval  = 0;
    uint32_t dval  = 0;
    uint32_t total = 0;
    uint32_t j     = (size_bits - (slack % size_bits)) % size_bits;

    memset(t, 0, sizeof(*t));
    t->pulse = (uint32_t *) malloc(sizeof(uint32_t) * (revs + 1u) * size_bits);
    CHECK(t->pulse != NULL);

    if (slack == 0)
        t->index[t->index_cnt++] = 0;

    for (uint32_t i = 0; i < (revs * size_bits + slack); i++) {
        sval += clock;
        dval += sval / bit_clock;
        sval %= bit_clock;

        if (pce_bit_get(bits, j)) {
            t->pulse[t->pulse_cnt++] = dval;
            total += dval;
            dval = 0;
        }

        if (++j >= size_bits) {
            j = 0;
            if (t->index_cnt < 16u) {
                t->rev_end[t->index_cnt]   = t->pulse_cnt;
                t->index[t->index_cnt++] = total + dval;
            }
        }
    }
}

static void
put_u32_le(uint8_t *buf, uint32_t val)
{
    buf[0] = (uint8_t) val;
    buf[1] = (uint8_t) (val >> 8);
    buf[2] = (uint8_t) (val >> 16);
    buf[3] = (uint8_t) (val >> 24);
}

/* SCP image from index-cued tracks; trk[c * 2 + h], NULL = absent. */
static void
make_scp(const char *path, flux_trk_t **trk, unsigned tracks, unsigned revs, uint8_t heads)
{
    uint8_t hdr[0x2b0] = { 0 };
    FILE   *fp         = fopen(path, "wb");
    CHECK(fp != NULL);

    memcpy(hdr, "SCP", 3);
    hdr[3]  = 0x19;
    hdr[4]  = 0x80;
    hdr[5]  = (uint8_t) revs;
    hdr[7]  = (uint8_t) (tracks - 1u);
    hdr[8]  = 0x01; /* Index cued */
    hdr[10] = heads;
    fwrite(hdr, 1, sizeof(hdr), fp);

    for (unsigned n = 0; n < tracks; n++) {
        const flux_trk_t *t = trk[n];
        if (t == NULL)
            continue;
        const uint32_t tdh = (uint32_t) ftell(fp);
        put_u32_le(hdr + 0x10 + n * 4u, tdh);

        uint8_t th[4 + 12 * 16] = { 'T', 'R', 'K', (uint8_t) n };
        uint32_t ofs            = 4u + 12u * revs;
        for (unsigned r = 0; r < revs; r++) {
            const uint32_t first = r ? t->rev_end[r] : 0;
            uint32_t       words = 0;
            for (uint32_t p = first; p < t->rev_end[r + 1]; p++)
                words += 1u + (t->pulse[p] >> 16);
            put_u32_le(th + 4 + r * 12, t->index[r + 1] - t->index[r]);
            put_u32_le(th + 8 + r * 12, words);
            put_u32_le(th + 12 + r * 12, ofs);
            ofs += words * 2u;
        }
        fwrite(th, 1, 4u + 12u * revs, fp);

        for (uint32_t p = 0; p < t->rev_end[revs]; p++) {
            uint32_t v = t->pulse[p];
            while (v > 0xffffu) {
                fputc(0, fp);
                fputc(0, fp);
                v -= 0x10000u;
            }
            fputc((int) (v >> 8), fp);
            fputc((int) (v & 0xffu), fp);
        }
    }

    fseek(fp, 0, SEEK_SET);
    fwrite(hdr, 1, sizeof(hdr), fp);
    fclose(fp);
}

static void
kf_put_oob(FILE *fp, uint8_t type, const uint8_t *data, uint16_t size)
{
    fputc(0x0d, fp);
    fputc(type, fp);
    fputc(size & 0xff, fp);
    fputc(size >> 8, fp);
    if (size > 0)
        fwrite(data, 1, size, fp);
}

/* KryoFlux stream. dtc != 0 places indexes as DTC and PCE do (at the
   flux that holds them, plus the sample counter), otherwise as
   Greaseweazle does (after that flux, no counter). mix != 0 uses every
   flux and filler code. */
static void
make_kf_stream(const char *path, const flux_trk_t *t, const char *info, int mix, int dtc)
{
    FILE    *fp     = fopen(path, "wb");
    uint32_t stream = 0;
    uint64_t total  = 0;
    uint32_t next   = 0;
    uint8_t  b[12];

    CHECK(fp != NULL);
    kf_put_oob(fp, 0x04, (const uint8_t *) info, (uint16_t) (strlen(info) + 1));

    for (uint32_t p = 0; p <= t->pulse_cnt; p++) {
        const uint64_t end = total + ((p < t->pulse_cnt) ? t->pulse[p] : 0u);
        while ((next < t->index_cnt) && (dtc ? ((end > t->index[next]) || (p == t->pulse_cnt))
                                              : (total >= t->index[next]))) {
            put_u32_le(b, stream);
            put_u32_le(b + 4, dtc ? (uint32_t) (t->index[next] - total) : 0u);
            put_u32_le(b + 8, 0);
            kf_put_oob(fp, 0x02, b, 12);
            next++;
        }
        if (p == t->pulse_cnt)
            break;

        uint32_t v = t->pulse[p];
        if (mix && ((p % 97u) == 5u)) {
            fputc(0x08, fp); /* Nop1 */
            stream += 1;
        } else if (mix && ((p % 97u) == 6u)) {
            fputc(0x09, fp); /* Nop2 */
            fputc(0x00, fp);
            stream += 2;
        } else if (mix && ((p % 97u) == 7u)) {
            fputc(0x0a, fp); /* Nop3 */
            fputc(0x00, fp);
            fputc(0x00, fp);
            stream += 3;
        } else if (mix && ((p % 101u) == 3u)) {
            put_u32_le(b, stream);
            put_u32_le(b + 4, 0);
            kf_put_oob(fp, 0x01, b, 8); /* StreamInfo */
        }
        while (v > 0xffffu) {
            fputc(0x0b, fp); /* Ovl16 */
            stream++;
            v -= 0x10000u;
        }
        if ((v >= 0x800u) || (mix && ((p % 89u) == 11u))) {
            fputc(0x0c, fp); /* Flux3 */
            fputc((int) (v >> 8), fp);
            fputc((int) (v & 0xffu), fp);
            stream += 3;
        } else if ((v > 0x0du) && (v < 0x100u)) {
            fputc((int) v, fp); /* Flux1 */
            stream += 1;
        } else {
            fputc((int) (v >> 8), fp); /* Flux2 */
            fputc((int) (v & 0xffu), fp);
            stream += 2;
        }
        total += t->pulse[p];
    }

    put_u32_le(b, stream);
    put_u32_le(b + 4, 0);
    kf_put_oob(fp, 0x03, b, 8);
    fputc(0x0d, fp);
    fputc(0x0d, fp);
    fputc(0x0d, fp);
    fputc(0x0d, fp);
    fclose(fp);
}

/* Read the synthetic disk's sectors through the FDC. */
static void
flux_check_disk(test_hw_t *b, int fm_side)
{
    uint8_t st[3], buf[512], id[4];

    fdc_seek_cyl(b, 0, 0);
    CHECK(fdc_read_sector(b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x31 && buf[100] == (uint8_t) (0x31 + 100));
    CHECK(fdc_read_sector(b, 0, 1, 0, 0, 0, 9, 2, st, buf, 512));
    CHECK(!(st[0] & 0xc0) && buf[0] == 0x39);
    if (fm_side) {
        CHECK(fdc_read_id(b, 0, 1, 0, id, st));
        CHECK(!(st[0] & 0xc0) && id[0] == 0 && id[1] == 1 && id[3] == 0);
        CHECK(fdc_read_sector(b, 0, 0, 0, 0, 1, 1, 0, st, buf, 128));
        CHECK(!(st[0] & 0xc0) && buf[0] == 0x51);
    }
}

static void
test_flux_formats(void)
{
    const char *scp_path  = "pce-synth.scp";
    const char *kf0_path  = "pce-synth-kf00.0.raw";
    const char *kf1_path  = "pce-synth-kf00.1.raw";
    const char *conv_path = "pce-conv-flux.86f";
    uint8_t    *tbuf      = (uint8_t *) calloc(1, 25000);
    flux_trk_t  mfm, fm;
    test_hw_t   b;
    fdc_t       f;

    CHECK(tbuf != NULL);

    /* 1. SCP: MFM side 0 and FM side 1, 3 revolutions at 40 MHz. */
    const uint32_t bits0 = build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0);
    flux_make_track(&mfm, tbuf, bits0, 500000u, 40000000u, 3u, 0);
    const uint32_t bits1 = build_fm_track(tbuf, 50000u, 50000u, 0, 1, 2, 0, 0x50);
    flux_make_track(&fm, tbuf, bits1, 250000u, 40000000u, 3u, 0);

    flux_trk_t *scp_trk[2] = { &mfm, &fm };
    make_scp(scp_path, scp_trk, 2, 3, 0);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, scp_path);
    scp_load(&drives[0], (char *) scp_path);
    CHECK(drives[0].local != NULL && drives[0].writeprot);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    flux_check_disk(&b, 1);
    fdd_set_motor_enable(&drives[0], 0);
    scp_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    CHECK(scp_convert_to_86f(scp_path, conv_path) == 1);
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, conv_path);
    d86f_load(&drives[0], (char *) conv_path);
    CHECK(drives[0].d86f_priv != NULL);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdd_do_seek(&drives[0], 0);
    flux_check_disk(&b, 1);
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    free(mfm.pulse);
    free(fm.pulse);

    /* Legacy single-sided SCP (consecutive table entries for side 0). */
    flux_make_track(&mfm, tbuf, build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0),
                    500000u, 40000000u, 1u, 0);
    flux_trk_t mfm1;
    flux_make_track(&mfm1, tbuf, build_mfm_track(tbuf, 100000u, 100000u, 1, 0, 9, 2, 0x40, 0),
                    500000u, 40000000u, 1u, 0);
    flux_trk_t *ss_trk[2] = { &mfm, &mfm1 };
    make_scp(scp_path, ss_trk, 2, 1, 1);
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, scp_path);
    scp_load(&drives[0], (char *) scp_path);
    CHECK(drives[0].local != NULL);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    {
        uint8_t st[3], buf[512];
        fdc_seek_cyl(&b, 0, 1);
        CHECK(fdc_read_sector(&b, 0, 1, 0, 1, 0, 1, 2, st, buf, 512));
        CHECK(!(st[0] & 0xc0) && buf[0] == 0x41);
    }
    fdd_set_motor_enable(&drives[0], 0);
    scp_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    free(mfm.pulse);
    free(mfm1.pulse);

    /* 2. KryoFlux: side 0 at the stock 24 MHz clock, lead-in before the
       first index and every stream code; side 1 at 72 MHz (Flux2). */
    flux_make_track(&mfm, tbuf, build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0),
                    500000u, 24027428u, 3u, 3000u);
    /* An overflowed pulse in the lead-in. */
    mfm.pulse[0] += 0x20000u;
    for (unsigned i = 0; i < mfm.index_cnt; i++)
        mfm.index[i] += 0x20000u;
    make_kf_stream(kf0_path, &mfm, "name=test, sck=24027428.5714285, ick=3003428.5714285625", 1, 1);
    flux_make_track(&fm, tbuf, build_fm_track(tbuf, 50000u, 50000u, 0, 1, 2, 0, 0x50),
                    250000u, 72000000u, 2u, 0);
    make_kf_stream(kf1_path, &fm, "host_date=2026.12.07, sck=72000000.0000000, ick=9000000.0", 0, 0);

    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, kf1_path);
    drives[0].image_close = NULL;
    kryoflux_load(&drives[0], (char *) kf1_path); /* Any file of the set */
    CHECK(drives[0].local != NULL && drives[0].writeprot && (drives[0].image_close == NULL));
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    flux_check_disk(&b, 1);
    fdd_set_motor_enable(&drives[0], 0);
    kryoflux_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);

    CHECK(kryoflux_convert_to_86f(kf0_path, conv_path) == 1);
    setup(&b, &f);
    d86f_setup(&drives[0]);
    strcpy(drives[0].image_path, conv_path);
    d86f_load(&drives[0], (char *) conv_path);
    CHECK(drives[0].d86f_priv != NULL);
    fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
    fdd_do_seek(&drives[0], 0);
    flux_check_disk(&b, 1);
    fdd_set_motor_enable(&drives[0], 0);
    d86f_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fifo_close(f.fifo_p);
    free(mfm.pulse);
    free(fm.pulse);
    remove(kf0_path);
    remove(kf1_path);

    /* A .raw that isn't a stream is a plain sector image. */
    {
        const char *raw_path = "pce-sector.raw";
        FILE       *fp       = fopen(raw_path, "wb");
        uint8_t     sec[512] = { 0xeb, 0x3c, 0x90 };
        CHECK(fp != NULL);
        for (int i = 0; i < 720; i++)
            fwrite(sec, 1, sizeof(sec), fp);
        fclose(fp);
        CHECK(kryoflux_convert_to_86f(raw_path, conv_path) == 0);
        setup(&b, &f);
        d86f_setup(&drives[0]);
        strcpy(drives[0].image_path, raw_path);
        drives[0].image_close = kryoflux_close;
        kryoflux_load(&drives[0], (char *) raw_path);
        CHECK(drives[0].image_close == img_close && drives[0].image_path[0] != '\0');
        img_close(&drives[0]);
        d86f_destroy(&drives[0]);
        fifo_close(f.fifo_p);
        remove(raw_path);
    }

    /* 3. A 40-track disk captured in an 80-track drive: cylinder c at head
       position 2c, the odd positions read the neighbouring track. */
    {
        flux_trk_t *dtrk[96] = { NULL };
        for (unsigned pc = 0; pc < 48; pc++) {
            const unsigned c = pc / 2;
            dtrk[pc * 2]     = (flux_trk_t *) calloc(1, sizeof(flux_trk_t));
            CHECK(dtrk[pc * 2] != NULL);
            flux_make_track(dtrk[pc * 2], tbuf,
                            build_mfm_track(tbuf, 100000u, 100000u, (int) c, 0, 9, 2, (uint8_t) (0x10 + c), 0),
                            500000u, 40000000u, 1u, 0);
        }
        make_scp(scp_path, dtrk, 96, 1, 1);
        for (unsigned n = 0; n < 96; n++) {
            if (dtrk[n] != NULL) {
                free(dtrk[n]->pulse);
                free(dtrk[n]);
            }
        }

        setup(&b, &f);
        d86f_setup(&drives[0]);
        strcpy(drives[0].image_path, scp_path);
        scp_load(&drives[0], (char *) scp_path);
        CHECK(drives[0].local != NULL);
        fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
        uint8_t st[3], buf[512];
        fdc_seek_cyl(&b, 0, 5);
        CHECK(fdc_read_sector(&b, 0, 1, 0, 5, 0, 1, 2, st, buf, 512));
        CHECK(!(st[0] & 0xc0) && buf[0] == 0x16);
        fdc_seek_cyl(&b, 0, 23);
        CHECK(fdc_read_sector(&b, 0, 1, 0, 23, 0, 3, 2, st, buf, 512));
        CHECK(!(st[0] & 0xc0) && buf[0] == (uint8_t) (0x10 + 23 + 3));
        fdd_set_motor_enable(&drives[0], 0);
        scp_close(&drives[0]);
        d86f_destroy(&drives[0]);
        fifo_close(f.fifo_p);
    }

    /* Noise past the last track (no ID fields, decodes best at another
       rate) must not make a DD disk HD, and is read at the disk's rate. */
    {
        flux_trk_t noise;
        uint32_t   seed = 12345u;

        flux_make_track(&mfm, tbuf, build_mfm_track(tbuf, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0),
                        500000u, 40000000u, 1u, 0);
        memset(&noise, 0, sizeof(noise));
        noise.pulse = (uint32_t *) malloc(sizeof(uint32_t) * 200000u);
        CHECK(noise.pulse != NULL);
        noise.index[noise.index_cnt++] = 0;
        uint32_t total = 0;
        while (total < 8000000u) {
            seed = seed * 1103515245u + 12345u;
            const uint32_t v = 40u + ((seed >> 16) % 50u); /* 1.0-2.25 us */
            noise.pulse[noise.pulse_cnt++] = v;
            total += v;
        }
        noise.rev_end[1]               = noise.pulse_cnt;
        noise.index[noise.index_cnt++] = total;

        flux_trk_t *n_trk[4] = { &mfm, NULL, &noise, NULL };
        make_scp(scp_path, n_trk, 4, 1, 1);
        CHECK(scp_convert_to_86f(scp_path, conv_path) == 1);
        FILE   *fp = fopen(conv_path, "rb");
        uint8_t hdr[8];
        CHECK((fp != NULL) && (fread(hdr, 1, 8, fp) == 8));
        if (fp != NULL)
            fclose(fp);
        CHECK(((hdr[6] >> 1) & 3) == 0); /* Hole: DD */

        setup(&b, &f);
        d86f_setup(&drives[0]);
        strcpy(drives[0].image_path, conv_path);
        d86f_load(&drives[0], (char *) conv_path);
        CHECK(drives[0].d86f_priv != NULL);
        fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
        fdd_do_seek(&drives[0], 0);
        {
            uint8_t st[3], buf[512];
            fdc_seek_cyl(&b, 0, 0);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0) && buf[0] == 0x31);
        }
        fdd_set_motor_enable(&drives[0], 0);
        d86f_close(&drives[0]);
        d86f_destroy(&drives[0]);
        fifo_close(f.fifo_p);
        free(mfm.pulse);
        free(noise.pulse);
    }

    /* A one-cell slip between revolutions (as at a write splice) is not a
       weak area: the second revolution decodes an extra cell just before
       sector 1's data mark and drops one again inside the data field, as
       seen on a real KryoFlux capture. Only the first revolution's data is
       kept, but the bits in between must not be marked weak. */
    {
        static uint8_t rev1[25000], rev2[25000];
        const uint32_t n = build_mfm_track(rev1, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0);
        uint32_t       dam = 0;
        uint64_t       sh  = 0;

        for (uint32_t i = 0; i < n; i++) {
            sh = (sh << 1) | (uint64_t) pce_bit_get(rev1, i);
            if (sh == 0x4489448944895545ULL) { /* A1 A1 A1 FB */
                dam = i - 63u;
                break;
            }
        }
        CHECK(dam > 200u);

        const uint32_t ins = dam - 40u;  /* In the 00 gap */
        uint32_t       del = ins + 200u; /* In sector 1's data */
        while (pce_bit_get(rev1, del) || pce_bit_get(rev1, del - 1u))
            del++;

        uint32_t o = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (i == ins)
                pce_bit_set(rev2, o++, 0);
            if (i != del)
                pce_bit_set(rev2, o++, pce_bit_get(rev1, i));
        }
        CHECK(o == n);

        flux_trk_t r1, r2, both;
        flux_make_track(&r1, rev1, n, 500000u, 40000000u, 1u, 0);
        flux_make_track(&r2, rev2, n, 500000u, 40000000u, 1u, 0);
        memset(&both, 0, sizeof(both));
        both.pulse = (uint32_t *) malloc(sizeof(uint32_t) * (r1.pulse_cnt + r2.pulse_cnt));
        CHECK(both.pulse != NULL);
        memcpy(both.pulse, r1.pulse, r1.pulse_cnt * sizeof(uint32_t));
        memcpy(both.pulse + r1.pulse_cnt, r2.pulse, r2.pulse_cnt * sizeof(uint32_t));
        both.pulse_cnt  = r1.pulse_cnt + r2.pulse_cnt;
        both.index[0]   = 0;
        both.index[1]   = r1.index[1];
        both.index[2]   = r1.index[1] + r2.index[1];
        both.index_cnt  = 3;
        both.rev_end[1] = r1.pulse_cnt;
        both.rev_end[2] = both.pulse_cnt;

        flux_trk_t *s_trk[1] = { &both };
        make_scp(scp_path, s_trk, 1, 2, 1);

        /* The 86F keeps the first revolution and the merged weak bits; the
           second revolution's own data is deliberately bad, so it isn't
           mounted live. */
        CHECK(scp_convert_to_86f(scp_path, conv_path) == 1);
        {
            /* No weak bits at all (86F disk flags bit 0). */
            FILE   *fp = fopen(conv_path, "rb");
            uint8_t hdr[8] = { 0 };
            CHECK((fp != NULL) && (fread(hdr, 1, 8, fp) == 8));
            if (fp != NULL)
                fclose(fp);
            CHECK(!(hdr[6] & 1));
        }
        setup(&b, &f);
        d86f_setup(&drives[0]);
        strcpy(drives[0].image_path, conv_path);
        d86f_load(&drives[0], (char *) conv_path);
        CHECK(drives[0].d86f_priv != NULL);
        fdc_prep_drive(&b, &f, 0, "525_2dd", 1, 0);
        fdd_do_seek(&drives[0], 0);
        {
            uint8_t st[3], buf[512];
            fdc_seek_cyl(&b, 0, 0);
            for (int pass = 0; pass < 4; pass++) {
                CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
                CHECK(!(st[0] & 0xc0) && buf[0] == 0x31 && buf[511] == (uint8_t) (0x31 + 511));
            }
        }
        fdd_set_motor_enable(&drives[0], 0);
        d86f_close(&drives[0]);
        d86f_destroy(&drives[0]);
        fifo_close(f.fifo_p);
        free(r1.pulse);
        free(r2.pulse);
        free(both.pulse);
    }

    /* A spot with no magnetic surface (laser hole) inside sector 2's data:
       no flux there, stray pulses that differ between revolutions. It must
       become an 86F hole, so the sector still has a CRC error after the
       controller writes it, as on the real disk (Framework 1.0's check). */
    {
        static uint8_t hr1[25000], hr2[25000];
        const uint32_t n   = build_mfm_track(hr1, 100000u, 100000u, 0, 0, 9, 2, 0x30, 0);
        uint32_t       dam = 0;
        uint64_t       sh  = 0;
        int            nth = 0;

        for (uint32_t i = 0; i < n; i++) {
            sh = (sh << 1) | (uint64_t) pce_bit_get(hr1, i);
            if ((sh == 0x4489448944895545ULL) && (++nth == 2)) {
                dam = i;
                break;
            }
        }
        CHECK(dam != 0);
        memcpy(hr2, hr1, sizeof(hr2));

        const uint32_t from = dam + 16u * 100u, to = from + 300u;
        for (uint32_t i = from; i < to; i++) {
            pce_bit_set(hr1, i, ((i - from) % 23u) == 11u);
            pce_bit_set(hr2, i, ((i - from) % 19u) == 5u);
        }

        flux_trk_t r1, r2, both;
        flux_make_track(&r1, hr1, n, 500000u, 40000000u, 1u, 0);
        flux_make_track(&r2, hr2, n, 500000u, 40000000u, 1u, 0);
        memset(&both, 0, sizeof(both));
        both.pulse = (uint32_t *) malloc(sizeof(uint32_t) * (r1.pulse_cnt + r2.pulse_cnt));
        CHECK(both.pulse != NULL);
        memcpy(both.pulse, r1.pulse, r1.pulse_cnt * sizeof(uint32_t));
        memcpy(both.pulse + r1.pulse_cnt, r2.pulse, r2.pulse_cnt * sizeof(uint32_t));
        both.pulse_cnt  = r1.pulse_cnt + r2.pulse_cnt;
        both.index[0]   = 0;
        both.index[1]   = r1.index[1];
        both.index[2]   = r1.index[1] + r2.index[1];
        both.index_cnt  = 3;
        both.rev_end[1] = r1.pulse_cnt;
        both.rev_end[2] = both.pulse_cnt;

        flux_trk_t *h_trk[1] = { &both };
        make_scp(scp_path, h_trk, 1, 2, 1);
        CHECK(scp_convert_to_86f(scp_path, conv_path) == 1);

        setup(&b, &f);
        d86f_setup(&drives[0]);
        strcpy(drives[0].image_path, conv_path);
        d86f_load(&drives[0], (char *) conv_path);
        CHECK(drives[0].d86f_priv != NULL);
        fdc_prep_drive(&b, &f, 0, "525_2dd", 0, 0);
        fdd_do_seek(&drives[0], 0);
        {
            uint8_t st[3], buf[512], wr[512];
            memset(wr, 0xaa, sizeof(wr));
            fdc_seek_cyl(&b, 0, 0);
            CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 2, 2, st, buf, 512));
            CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));
            /* Writing sector 2 doesn't fix it ... */
            CHECK(fdc_write_sector(&b, 0, 1, 0, 0, 2, 2, st, wr, 512));
            CHECK(!(st[0] & 0xc0));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 2, 2, st, buf, 512));
            CHECK((st[0] & 0xc0) == 0x40 && (st[2] & 0x20));
            /* ... while a good sector takes a write as usual. */
            CHECK(fdc_write_sector(&b, 0, 1, 0, 0, 1, 2, st, wr, 512));
            CHECK(fdc_read_sector(&b, 0, 1, 0, 0, 0, 1, 2, st, buf, 512));
            CHECK(!(st[0] & 0xc0) && buf[0] == 0xaa && buf[511] == 0xaa);
        }
        fdd_set_motor_enable(&drives[0], 0);
        d86f_close(&drives[0]);
        d86f_destroy(&drives[0]);
        fifo_close(f.fifo_p);
        free(r1.pulse);
        free(r2.pulse);
        free(both.pulse);
    }

    /* Bad SCP headers are refused. */
    {
        FILE   *fp      = fopen(scp_path, "wb");
        uint8_t hdr[16] = { 'S', 'C', 'P', 0x19, 0x80, 0 /* no revs */ };
        CHECK(fp != NULL);
        fwrite(hdr, 1, sizeof(hdr), fp);
        fclose(fp);
        CHECK(scp_convert_to_86f(scp_path, conv_path) == 0);
        setup(&b, &f);
        d86f_setup(&drives[0]);
        strcpy(drives[0].image_path, scp_path);
        scp_load(&drives[0], (char *) scp_path);
        CHECK(drives[0].local == NULL && drives[0].image_path[0] == '\0');
        d86f_destroy(&drives[0]);
        fifo_close(f.fifo_p);
    }

    remove(scp_path);
    remove(conv_path);
    free(tbuf);
}

/* ---- New-image creation (psi_create / pri_create) ---- */

static uint8_t
create_test_byte(int c, int h, int s, uint32_t i)
{
    /* Every third sector is uniform, so PSI sector compression gets used. */
    if (((c + h + s) % 3) == 0)
        return (uint8_t) (0xe5 ^ c ^ (h << 4));
    return (uint8_t) ((c * 7) + (h * 59) + (s * 13) + (i * 3) + (i >> 8));
}

static void
test_create_images(void)
{
    static const struct {
        const char *drive;
        uint8_t     ccr;
    } setups[KNOWN_DISK_SIZES - 2] = {
        { "525_2dd", 0x02 }, { "525_2dd", 0x02 }, { "525_2dd", 0x02 }, { "525_2dd", 0x02 },
        { "35_2dd", 0x02 },  { "35_2dd", 0x02 },  { "525_2hd", 0x00 }, { "525_2hd", 0x00 },
        { "35_2hd", 0x00 },  { "35_2hd", 0x00 },  { "35_2hd", 0x00 },  { "35_2ed", 0x03 },
    };
    static uint8_t buf[1024];

    for (int fmt = 0; fmt < 2; fmt++) {
        for (int i = 0; i < KNOWN_DISK_SIZES - 2; i++) {
            const disk_size_t *dsz    = &disk_sizes[i];
            const char        *path   = fmt ? "pce-create.pri" : "pce-create.psi";
            const uint32_t     ssize  = 128u << dsz->sector_len;
            const size_t       total  = (size_t) dsz->tracks * dsz->sides * dsz->sectors * ssize;
            uint8_t           *data   = (uint8_t *) malloc(total);
            unsigned           bad    = 0;
            uint8_t           *p      = data;

            for (int c = 0; c < dsz->tracks; c++)
                for (int h = 0; h < dsz->sides; h++)
                    for (int s = 1; s <= dsz->sectors; s++)
                        for (uint32_t k = 0; k < ssize; k++)
                            *(p++) = create_test_byte(c, h, s, k);

            CHECK(fmt ? pri_create(path, data, dsz) : psi_create(path, data, dsz));
            free(data);

            test_hw_t b;
            fdc_t     f;
            setup(&b, &f);
            d86f_setup(&drives[0]);
            strcpy(drives[0].image_path, path);
            if (fmt)
                pri_load(&drives[0], (char *) path);
            else
                psi_load(&drives[0], (char *) path);
            CHECK(drives[0].local != NULL);
            if (drives[0].local == NULL)
                continue;
            fdc_prep_drive(&b, &f, dsz->data_rate != 2, setups[i].drive, 0, 0);
            if (setups[i].ccr == 0x03)
                f.flags &= ~FDC_FLAG_PS2; /* The PS/2 CCR has no 1 Mbps rate. */
            fdc_write(0x3f7, setups[i].ccr, &f);

            const int cyls[4] = { 0, 1, dsz->tracks / 2, dsz->tracks - 1 };
            for (int ci = 0; ci < 4; ci++) {
                const int c = cyls[ci];
                fdc_seek_cyl(&b, 0, (unsigned) c);
                for (int h = 0; h < dsz->sides; h++) {
                    for (int s = 1; s <= dsz->sectors; s++) {
                        uint8_t st[3] = { 0xff, 0xff, 0xff };
                        memset(buf, 0, sizeof(buf));
                        if (!fdc_read_sector(&b, 0, 1, 0, (uint8_t) c, (uint8_t) h, (uint8_t) s,
                                             (uint8_t) dsz->sector_len, st, buf, ssize) ||
                            (st[0] & 0xc0) || st[1] || st[2]) {
                            if (!bad)
                                printf("  c%d h%d s%d st %02x %02x %02x\n", c, h, s, st[0], st[1], st[2]);
                            bad++;
                            continue;
                        }
                        for (uint32_t k = 0; k < ssize; k++) {
                            if (buf[k] != create_test_byte(c, h, s, k)) {
                                bad++;
                                break;
                            }
                        }
                    }
                }
            }
            if (bad)
                printf("create %s size %d: %u bad sectors\n", fmt ? "PRI" : "PSI", i, bad);
            CHECK(bad == 0);

            if (fmt)
                pri_close(&drives[0]);
            else
                psi_close(&drives[0]);
            remove(path);
        }
    }
}

int
main(int argc, char **argv)
{
    test_malformed_inputs();
    test_psi_synthetic();
    test_pri_synthetic();
    test_pfi_and_converter();
    test_flux_formats();
    test_review_regressions();
    test_vbr_helpers();
    test_create_images();

    const char *mpp_psi_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--mpp-psi") == 0 && i + 1 < argc)
            mpp_psi_path = argv[i + 1];
    }

    for (int i = 1; i < argc; i++) {
        const char *p = argv[i];
        if (strcmp(p, "--word100") == 0 && i + 1 < argc)
            exercise_real_image(argv[++i], 0, NULL);
        else if (strcmp(p, "--word115") == 0 && i + 1 < argc)
            exercise_real_image(argv[++i], 1, NULL);
        else if (strcmp(p, "--mpp-psi") == 0 && i + 1 < argc)
            exercise_real_image(argv[++i], 2, NULL);
        else if (strcmp(p, "--mpp-pri") == 0 && i + 1 < argc)
            exercise_real_image(argv[++i], 3, mpp_psi_path);
        else if (strstr(p, "word100") != NULL)
            exercise_real_image(p, 0, NULL);
        else if (strstr(p, "word115") != NULL)
            exercise_real_image(p, 1, NULL);
        else if (strstr(p, ".pri") != NULL)
            exercise_real_image(p, 3, mpp_psi_path);
        else
            exercise_real_image(p, 2, NULL);
    }

    printf("PCE Floppy (PSI/PRI/PFI/SCP/KryoFlux): %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
