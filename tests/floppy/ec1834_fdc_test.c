/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the EC 1834 floppy disk adapter: the port sequences of
 *          the BIOS of 9 December 1988, with the 765 core, the drives and
 *          raw images behind the adapter and a small model of 8257 channel 2.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/thread.h>
double fdd_audio_get_seek_time(void *priv, int tracks, int direction);
#include "../../src/floppy/fdd.c"
#include "../../src/floppy/fdc_common_upd765.c"
#include "../../src/floppy/fdc_common_ctrl.c"
#include "../../src/floppy/fdc_ec1834.c"

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* One timer tick is a microsecond. */
uint64_t        TIMER_USEC = 1ULL << 32, tsc, timer_target;
int             machine;
const machine_t machines[1] = { { .bus_flags = 0 } };

typedef struct io_t {
    uint8_t (*rd)(uint16_t, void *);
    void (*wr)(uint16_t, uint8_t, void *);
    void *priv;
} io_t;
static io_t     io[0x400];
static int      irq_line, irq_edges;
static int      fdc_type;
static fdc_t   *core;

/* 8257 channel 2. */
#define DMA_VERIFY_CYCLES 0x0000
#define DMA_TO_MEMORY     0x4000
#define DMA_FROM_MEMORY   0x8000
static uint8_t  ram[65536];
static uint16_t dma_addr, dma_tc;
static int      dma_on, dma_drq, dma_bytes;

/* Host services. */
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
void (pclog)(const char *fmt, ...) { (void) fmt; }
void (pclog_ex)(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); abort(); }
char *nvr_path(char *p) { return p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *), void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p) { (void) b; (void) s; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) p; }
void timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start) { memset(t, 0, sizeof(*t)); t->callback = cb; t->priv = p; (void) start; }
void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }

/* Other floppy formats and cards that the tables refer to. */
void d88_load(void *p, char *f) { (void) p; (void) f; }
void d88_close(void *p) { (void) p; }
void fdi_load(void *p, char *f) { (void) p; (void) f; }
void fdi_close(void *p) { (void) p; }
void imd_load(void *p, char *f) { (void) p; (void) f; }
void imd_close(void *p) { (void) p; }
void nfd_load(void *p, char *f) { (void) p; (void) f; }
void nfd_close(void *p) { (void) p; }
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
const device_t fdc_compaticard_iv_device = { .name = "CCIV" };
const device_t fdc_monster_device = { .name = "Monster" };
const device_t fdc_qd6500_device = { .name = "QD6500" };
cpu_state_t cpu_state;
int is486 = 0;
int isa_cycles = 1;
int floppy_ioctl_read_sector(void *p, int t, int h, int s, uint8_t *b) { (void) p; (void) t; (void) h; (void) s; (void) b; return -1; }
int floppy_ioctl_write_sector(void *p, int t, int h, int s, const uint8_t *b) { (void) p; (void) t; (void) h; (void) s; (void) b; return -1; }

void pfi_load(void *p, char *f) { (void) p; (void) f; }
void pfi_close(void *p) { (void) p; }
void pri_load(void *p, char *f) { (void) p; (void) f; }
void pri_close(void *p) { (void) p; }
void psi_load(void *p, char *f) { (void) p; (void) f; }
void psi_close(void *p) { (void) p; }
void kryoflux_load(void *p, char *f) { (void) p; (void) f; }
void kryoflux_close(void *p) { (void) p; }
void scp_load(void *p, char *f) { (void) p; (void) f; }
void scp_close(void *p) { (void) p; }
uint8_t random_generate(void) { return 0x5a; }

/* The device interface of the adapter. */
void *
device_add(const device_t *d)
{
    void *priv = d->init(d);

    if (d == &fdc_hosted_nec_device)
        core = (fdc_t *) priv;
    return priv;
}

void
io_sethandler(uint16_t b, uint16_t s, uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *),
              uint32_t (*rl)(uint16_t, void *), void (*wb)(uint16_t, uint8_t, void *),
              void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p)
{
    (void) rw; (void) rl; (void) ww; (void) wl;
    for (unsigned i = b; i < (unsigned) b + s; i++)
        io[i] = (io_t) { rb, wb, p };
}

void
picint_common(uint16_t mask, int level, int set, uint8_t *state)
{
    (void) level; (void) state;
    CHECK(mask == (1 << 6));
    if (set && !irq_line)
        irq_edges++;
    irq_line = set;
}

int  dma_mode(int ch) { (void) ch; return 0; }
void dma_set_drq(int ch, int set) { CHECK(ch == 2); dma_drq = set; }
int  dma_get_drq(int ch) { (void) ch; return dma_drq; }

/* The channel stays enabled after terminal count, the BIOS leaves TCS off. */
static int
dma_advance(void)
{
    const int over = !(dma_tc & 0x3fff);

    dma_addr++;
    dma_bytes++;
    dma_tc = (dma_tc & 0xc000) | ((dma_tc - 1) & 0x3fff);
    return over ? DMA_OVER : 0;
}

int
dma_channel_read(int ch)
{
    int ret;

    CHECK((ch == 2) && dma_drq);
    if (!dma_on || ((dma_tc & 0xc000) != DMA_FROM_MEMORY))
        return DMA_NODATA;
    ret = ram[dma_addr];
    return ret | dma_advance();
}

int
dma_channel_write(int ch, uint16_t val)
{
    CHECK((ch == 2) && dma_drq);
    if (!dma_on || ((dma_tc & 0xc000) == DMA_FROM_MEMORY))
        return DMA_NODATA;
    if ((dma_tc & 0xc000) == DMA_TO_MEMORY)
        ram[dma_addr] = (uint8_t) val;
    return dma_advance();
}

/* ---- Time and ports ---- */

static uint8_t
in(uint16_t port)
{
    return io[port].rd ? io[port].rd(port, io[port].priv) : 0xff;
}

static void
out(uint16_t port, uint8_t val)
{
    if (io[port].wr)
        io[port].wr(port, val, io[port].priv);
}

/* Runs the timers for a time, or up to the interrupt if stop_on_irq is set. */
static int
run(uint64_t us, int stop_on_irq)
{
    const uint64_t end = tsc + us;

    while (!(stop_on_irq && irq_line)) {
        pc_timer_t *next = timer_is_enabled(&core->timer) ? &core->timer : NULL;

        for (int i = 0; i < 4; i++) {
            /* An unselected drive counts STEP pulses on the controller timer. */
            pc_timer_t *t[] = { &drives[i].poll_time, &drives[i].seek_timer,
                                &drives[i].ready_timer, &core->seek_slot[i].timer };
            for (size_t j = 0; j < sizeof(t) / sizeof(t[0]); j++) {
                if (timer_is_enabled(t[j]) && ((next == NULL) || (t[j]->ts_integer < next->ts_integer)))
                    next = t[j];
            }
        }
        if ((next == NULL) || (next->ts_integer > end)) {
            tsc = end;
            return 0;
        }
        tsc = next->ts_integer;
        timer_disable(next);
        next->callback(next->priv);
    }
    return 1;
}

/* ---- BIOS routines ---- */

#define WAIT_UNIT 170000 /* one pass of the loop at F000:CA95 */

/* F000:C91F: one byte to the FDC. */
static int
bios_out(uint8_t val)
{
    if ((in(0x3f0) & 0xc0) != 0x80)
        return 0;
    out(0x3f1, val);
    return 1;
}

/* F000:CAA6: result bytes until CB drops. */
static int
bios_result(uint8_t *res)
{
    for (int n = 0; n < 7; n++) {
        if ((in(0x3f0) & 0xc0) != 0xc0)
            return -1;
        res[n] = in(0x3f1);
        if (!(in(0x3f0) & 0x10))
            return n + 1;
    }
    return 99;
}

/* F000:CA3F: with the index masked the first wait is short. */
static int
bios_wait(uint8_t ctrl, int count)
{
    if (!(ctrl & 0x20))
        return run((uint64_t) (2 + count) * WAIT_UNIT, 1);
    if (run(2 * WAIT_UNIT, 1))
        return 1;
    out(0x3f4, ctrl & ~0x20);
    return run((uint64_t) (count + 1) * WAIT_UNIT, 1);
}

/* INT 13h, AH=0 (F000:C110). Returns the BIOS status. */
static int
bios_reset(uint8_t motors)
{
    uint8_t res[7];

    out(0x3f6, motors);
    out(0x3f4, 0x10);
    CHECK((in(0x3f0) & 0x80) == 0);
    out(0x3f4, 0x50);
    if (!run(5 * WAIT_UNIT, 1))
        return 0x80;
    for (uint8_t st0 = 0xc0; st0 <= 0xc3; st0++) {
        if (!bios_out(0x08) || (bios_result(res) != 2) || (res[0] != st0))
            return 0x20;
    }
    CHECK(!irq_line);
    CHECK(bios_out(0x03) && bios_out(0xef) && bios_out(0x02));
    return 0;
}

/* F000:CA18: wait for the end of a seek, returns ST0. */
static int
bios_sense(uint8_t *pcn)
{
    uint8_t res[7] = { 0 };

    if (!run(13 * WAIT_UNIT, 1))
        return -1;
    CHECK(bios_out(0x08));
    CHECK(bios_result(res) == 2);
    CHECK(!irq_line);
    if (pcn != NULL)
        *pcn = res[1];
    return res[0];
}

static int
bios_recalibrate(int drive)
{
    uint8_t pcn = 0xff;
    int     st0;

    CHECK(bios_out(0x07) && bios_out(drive));
    st0 = bios_sense(&pcn);
    CHECK(pcn == 0);
    return st0;
}

static void
bios_seek(int drive, int head, uint8_t track)
{
    uint8_t pcn = 0xff;

    CHECK(bios_out(0x0f) && bios_out((head << 2) | drive) && bios_out(track));
    CHECK((bios_sense(&pcn) & 0xfb) == (0x20 | drive));
    CHECK(pcn == track);
    run(18000, 0); /* head settling */
}

/* F000:C3D2 */
static void
bios_dma(uint16_t mode, uint16_t addr, uint16_t count)
{
    dma_addr  = addr;
    dma_tc    = mode | (uint16_t) (count - 1);
    dma_bytes = 0;
    dma_on    = 1;
}

/* F000:C454-C4B9: a read, write or verify. Returns -1 for the timeout. */
static int
bios_transfer(uint8_t cmd, int drive, int step, uint8_t c, uint8_t h, uint8_t r, int count, uint8_t res[7])
{
    /* F000:C87B: precompensation from track 40, index masked for sector 1. */
    const uint8_t ctrl = 0x50 | ((c * step >= 40) ? 0x08 : 0) | ((r == 1) ? 0x20 : 0);

    out(0x3f6, 1 << drive);
    out(0x3f4, ctrl);
    run(875000, 0);
    bios_seek(drive, h, c * step);
    memset(res, 0, 7);
    CHECK(bios_out(cmd) && bios_out((h << 2) | drive) && bios_out(c) && bios_out(h) && bios_out(r) &&
          bios_out(2) && bios_out(9) && bios_out(0x2a) && bios_out(0xff));
    if (!bios_wait(ctrl, count)) {
        out(0x3f4, 0xc0);
        return -1;
    }
    CHECK(bios_result(res) == 7);
    out(0x3f4, 0xc0);
    CHECK(!irq_line && !dma_drq);
    return res[0] & 0xc0;
}

static int
bios_format(int drive, uint8_t track, uint8_t c, uint8_t h, uint8_t res[7])
{
    for (int i = 0; i < 9; i++) {
        ram[0x200 + i * 4]     = c;
        ram[0x200 + i * 4 + 1] = h;
        ram[0x200 + i * 4 + 2] = i + 1;
        ram[0x200 + i * 4 + 3] = 2;
    }
    out(0x3f6, 1 << drive);
    out(0x3f4, (track >= 40) ? 0x58 : 0x50);
    run(875000, 0);
    bios_seek(drive, h, track);
    bios_dma(DMA_FROM_MEMORY, 0x200, 36);
    CHECK(bios_out(0x4d) && bios_out((h << 2) | drive) && bios_out(2) && bios_out(9) && bios_out(0x50) &&
          bios_out(0xf6));
    if (!bios_wait(0x50, 9))
        return -1;
    CHECK(bios_result(res) == 7);
    out(0x3f4, 0xc0);
    return res[0] & 0xc0;
}

/* ---- Fixture ---- */

static const char    image[] = "ec1834_fdc_test.img";
static fdc_ec1834_t *dev;

/* Every byte pair of a sector is its number on the disk plus 100h. */
static uint16_t
stamp(int c, int h, int r)
{
    return 0x100 + (c * 2 + h) * 9 + r - 1;
}

static void
make_image(int cylinders)
{
    FILE *fp = fopen(image, "wb");

    for (int c = 0; c < cylinders; c++) {
        for (int h = 0; h < 2; h++) {
            for (int r = 1; r <= 9; r++) {
                for (int i = 0; i < 256; i++) {
                    fputc(stamp(c, h, r) & 0xff, fp);
                    fputc(stamp(c, h, r) >> 8, fp);
                }
            }
        }
    }
    fclose(fp);
}

static int
image_word(int c, int h, int r)
{
    FILE *fp = fopen(image, "rb");
    int   ret;

    fseek(fp, ((c * 2 + h) * 9 + r - 1) * 512L, SEEK_SET);
    ret = fgetc(fp);
    ret |= fgetc(fp) << 8;
    fclose(fp);
    return ret;
}

static void
setup(int types, int cylinders, int drive, int write_protected)
{
    memset(drives, 0, sizeof(drives));
    memset(io, 0, sizeof(io));
    irq_line = irq_edges = dma_on = dma_drq = 0;
    for (int i = 0; i < 4; i++) {
        drives[i].id    = i;
        drives[i].empty = 1;
        if (i < types)
            fdd_set_type(&drives[i], fdd_get_from_internal_name("525_2qd"));
    }

    device_t info = fdc_ec1834_device;
    info.local    = fdc_type;
    dev           = (fdc_ec1834_t *) info.init(&info);
    fdd_reset();
    for (int i = 0; i < 4; i++)
        timer_add(&drives[i].poll_time, fdd_poll, &drives[i], 0);
    if (cylinders) {
        make_image(cylinders);
        drives[drive].read_only = write_protected;
        d86f_setup(&drives[drive]);
        fdd_load(&drives[drive], (char *) image);
        CHECK(!drives[drive].empty);
    }
}

static void
teardown(void)
{
    for (int i = 0; i < 4; i++) {
        if (!drives[i].empty)
            fdd_close(&drives[i]);
    }
    fdc_hosted_nec_device.close(core);
    fdc_ec1834_device.close(dev);
    remove(image);
}

/* ---- Tests ---- */

static void
test_registers(void)
{
    fdc_type = 0;
    setup(1, 0, 0, 0);
    CHECK((io[0x3f2].rd == NULL) && (io[0x3f2].wr == NULL));
    CHECK((io[0x3f5].rd == NULL) && (io[0x3f7].rd == NULL) && (io[0x3f6].rd == NULL));
    CHECK(in(0x3f0) == 0x00); /* in reset until the program releases it */
    CHECK(in(0x3f4) == 0xfe); /* 4 MHz FDC, drive not ready */
    out(0x3f4, 0xc0);
    CHECK(in(0x3f0) == 0x80);
    CHECK(core->rate == 2);

    /* The reset interrupt waits behind the closed gate. */
    run(1000, 0);
    CHECK(!irq_line);
    out(0x3f4, 0x50);
    CHECK(irq_line);
    out(0x3f4, 0xd0);
    CHECK(!irq_line);
    out(0x3f4, 0x51);
    CHECK(irq_line && (core->rate == 0));
    out(0x3f4, 0x10);
    CHECK(!irq_line);
    CHECK(in(0x3f0) == 0x00);

    /* System reset in the order of the device list. */
    out(0x3f6, 0x01);
    CHECK(drives[0].motoron);
    fdc_ec1834_device.reset(dev);
    fdc_hosted_nec_device.reset(core);
    CHECK(!drives[0].motoron && (in(0x3f0) == 0x00));
    CHECK(bios_reset(0) == 0);
    teardown();

    fdc_type = 1;
    setup(1, 80, 0, 0);
    CHECK(in(0x3f4) == 0xff);
    out(0x3f4, 0x50);
    out(0x3f6, 0x01);
    CHECK(in(0x3f4) == 0xff);
    run(1000000, 0);
    CHECK(in(0x3f4) == 0x7f); /* disk in and up to speed */
    out(0x3f4, 0xc0);
    CHECK(in(0x3f4) == 0xff); /* no drive selected */
    teardown();
    fdc_type = 0;
}

/* F000:E580-E5CC: reset, motor of drive 0, recalibrate, seek to track 34. */
static void
test_post(void)
{
    /* Without a drive the recalibration fails twice: "601". */
    setup(0, 0, 0, 0);
    CHECK(bios_reset(0) == 0);
    out(0x3f6, 0x01);
    out(0x3f4, 0x50);
    CHECK(bios_recalibrate(0) == 0x70);
    CHECK(bios_recalibrate(0) == 0x70);
    teardown();

    /* An empty drive passes. */
    setup(1, 0, 0, 0);
    CHECK(bios_reset(0) == 0);
    out(0x3f6, 0x01);
    out(0x3f4, 0x50);
    CHECK(bios_recalibrate(0) == 0x20);
    bios_seek(0, 0, 0x22);
    CHECK(drives[0].track == 0x22);
    irq_edges = 0;
    bios_seek(0, 0, 0x22); /* no step, but an interrupt */
    CHECK(irq_edges == 1);
    CHECK(bios_recalibrate(0) == 0x20);
    CHECK(drives[0].track == 0);
    teardown();
}

/* No index and no sectors: the command never ends, INT 13h returns 80h after
   its timeout and resets the FDC. INT 19h tries this four times: "603". */
static void
test_empty_drive(void)
{
    uint8_t res[7];

    setup(1, 0, 0, 0);
    for (int i = 0; i < 4; i++) {
        CHECK(bios_reset(1) == 0);
        CHECK(bios_recalibrate(0) == 0x20);
        bios_dma(DMA_TO_MEMORY, 0x7c00, 512);
        CHECK(bios_transfer(0x46, 0, 1, 0, 0, 1, 1, res) == -1);
        CHECK(!irq_line && (dma_bytes == 0));
    }
    CHECK(bios_reset(1) == 0);
    teardown();
}

static void
check_read(int drive, int step, int c, int h, int r, int count)
{
    uint8_t res[7];

    memset(ram, 0, sizeof(ram));
    bios_dma(DMA_TO_MEMORY, 0x1000, count * 512);
    CHECK(bios_transfer(0x46, drive, step, c, h, r, count, res) == 0);
    CHECK((res[0] == ((h << 2) | drive)) && !res[1] && !res[2]);
    CHECK(dma_bytes == count * 512);
    for (int i = 0; i < count; i++) {
        CHECK((ram[0x1000 + i * 512] | (ram[0x1001 + i * 512] << 8)) == stamp(c, h, r + i));
        CHECK((ram[0x11fe + i * 512] | (ram[0x11ff + i * 512] << 8)) == stamp(c, h, r + i));
    }
    CHECK(ram[0x1000 + count * 512] == 0);
}

static void
test_720k(void)
{
    uint8_t res[7];

    setup(1, 80, 0, 0);
    CHECK(bios_reset(1) == 0);
    CHECK(bios_recalibrate(0) == 0x20);
    check_read(0, 1, 0, 0, 1, 1);
    check_read(0, 1, 0, 1, 1, 9);
    check_read(0, 1, 39, 0, 4, 3);
    check_read(0, 1, 79, 1, 1, 9);

    /* READ ID (F000:C623) */
    out(0x3f4, 0x50);
    bios_seek(0, 1, 40);
    CHECK(bios_out(0x4a) && bios_out(0x04));
    CHECK(bios_wait(0x50, 1));
    CHECK(bios_result(res) == 7);
    CHECK((res[0] == 0x04) && (res[3] == 40) && (res[4] == 1) && (res[5] >= 1) && (res[5] <= 9) && (res[6] == 2));

    /* A disk with 80 tracks read with double steps: wrong cylinder. */
    bios_dma(DMA_TO_MEMORY, 0x1000, 512);
    CHECK(bios_transfer(0x46, 0, 2, 1, 0, 2, 1, res) == 0x40);
    CHECK((res[1] & 0x04) && (res[2] & 0x10));

    /* Sector 11 does not exist: ST1 no data, INT 13h status 04h. */
    bios_dma(DMA_TO_MEMORY, 0x1000, 512);
    CHECK(bios_transfer(0x46, 0, 1, 5, 0, 11, 1, res) == 0x40);
    CHECK(res[1] == 0x04);

    /* Verify: the DMA controller only counts. */
    memset(ram, 0x77, sizeof(ram));
    bios_dma(DMA_VERIFY_CYCLES, 0, 9 * 512);
    CHECK(bios_transfer(0x46, 0, 1, 39, 1, 1, 9, res) == 0);
    CHECK((dma_bytes == 9 * 512) && (ram[0] == 0x77));

    /* Write two sectors. */
    bios_dma(DMA_FROM_MEMORY, 0x3000, 1024);
    CHECK(bios_transfer(0x45, 0, 1, 20, 1, 4, 2, res) == 0);
    CHECK(dma_bytes == 1024);
    memset(ram, 0, sizeof(ram));
    bios_dma(DMA_TO_MEMORY, 0x1000, 1024);
    CHECK(bios_transfer(0x46, 0, 1, 20, 1, 4, 2, res) == 0);
    CHECK((ram[0x1000] == 0x77) && (ram[0x13ff] == 0x77));

    /* Format a track, then read the fill byte. */
    CHECK(bios_format(0, 78, 78, 0, res) == 0);
    CHECK(dma_bytes == 36);
    bios_dma(DMA_TO_MEMORY, 0x1000, 9 * 512);
    CHECK(bios_transfer(0x46, 0, 1, 78, 0, 1, 9, res) == 0);
    CHECK((ram[0x1000] == 0xf6) && (ram[0x1000 + 9 * 512 - 1] == 0xf6));

    fdd_close(&drives[0]);
    CHECK(image_word(20, 1, 3) == stamp(20, 1, 3));
    CHECK(image_word(20, 1, 4) == 0x7777);
    CHECK(image_word(20, 1, 5) == 0x7777);
    CHECK(image_word(20, 1, 6) == stamp(20, 1, 6));
    CHECK(image_word(78, 0, 9) == 0xf6f6);
    CHECK(image_word(78, 1, 1) == stamp(78, 1, 1));
    teardown();
}

static void
test_360k(void)
{
    uint8_t res[7];

    setup(1, 40, 0, 0);
    CHECK(bios_reset(1) == 0);
    CHECK(bios_recalibrate(0) == 0x20);
    check_read(0, 2, 0, 0, 1, 9);
    check_read(0, 2, 1, 1, 1, 9);
    check_read(0, 2, 39, 1, 1, 9);
    CHECK(drives[0].track == 78);

    /* The BIOS formats the track between two tracks too. */
    CHECK(bios_format(0, 6, 3, 1, res) == 0);
    CHECK(bios_format(0, 7, 0xff, 1, res) == 0);
    check_read(0, 2, 3, 0, 1, 9);
    fdd_close(&drives[0]);
    CHECK(image_word(3, 0, 9) == stamp(3, 0, 9));
    CHECK((image_word(3, 1, 1) == 0xf6f6) && (image_word(3, 1, 9) == 0xf6f6));
    CHECK(image_word(4, 1, 1) == stamp(4, 1, 1));
    teardown();
}

static void
test_write_protected(void)
{
    uint8_t res[7];

    setup(1, 80, 0, 1);
    CHECK(bios_reset(1) == 0);
    CHECK(bios_recalibrate(0) == 0x20);
    check_read(0, 1, 2, 0, 1, 1);
    out(0x3f4, 0x50);
    CHECK(bios_out(0x04) && bios_out(0x00));
    run(1000, 0);
    CHECK(bios_result(res) == 1);
    CHECK((res[0] & 0x40) && !(res[0] & 0x10));
    bios_dma(DMA_FROM_MEMORY, 0x3000, 512);
    CHECK(bios_transfer(0x45, 0, 1, 2, 0, 1, 1, res) == 0x40);
    CHECK(res[1] == 0x02);
    CHECK(bios_format(0, 2, 2, 0, res) == 0x40);
    CHECK(res[1] == 0x02);
    fdd_close(&drives[0]);
    CHECK(image_word(2, 0, 1) == stamp(2, 0, 1));
    teardown();
}

/* The unit number in the command selects the drive. */
static void
test_fourth_drive(void)
{
    setup(4, 80, 3, 0);
    CHECK(bios_reset(8) == 0);
    CHECK(drives[3].motoron && !drives[0].motoron);
    CHECK(bios_recalibrate(3) == 0x23);
    check_read(3, 1, 7, 1, 1, 9);
    CHECK((drives[3].track == 7) && (drives[0].track == 0));
    teardown();
}

int
main(void)
{
    test_registers();
    test_post();
    test_empty_drive();
    test_720k();
    test_360k();
    test_write_protected();
    test_fourth_drive();
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
