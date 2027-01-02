/* Exercise the production board ports, 765, drive timers and IMG/86F decoder.
 * Only host services (clock, IRQs, DMA memory and UI) are adapted. */
#ifndef PC98_FDC_SOURCE
#    define PC98_FDC_SOURCE "../../src/floppy/fdc_common_upd765.c"
#endif
#ifndef PC98_FDD_SOURCE
#    define PC98_FDD_SOURCE "../../src/floppy/fdd.c"
#endif
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#ifndef O_BINARY
#    define O_BINARY 0
#endif
double fdd_audio_get_seek_time(void *priv, int tracks, int direction);
#include PC98_FDD_SOURCE
#include PC98_FDC_SOURCE
#include "../../src/floppy/fdc_common_ctrl.c"
#include "../../src/device/pc98_board.h"
#include "../../src/floppy/fdc_pc98.c"
#include "../../src/device/pc98_sdip.c"
#include "../../src/device/pc98_rtc.c"
#include <86box/hdd.h>
#include <86box/lpt.h>
#include <86box/hdc.h>
#include <86box/cdrom.h>
#include <86box/mouse.h>
#include <86box/pit.h>
#include <86box/pit_fast.h>
#include "../../src/device/keyboard_pc98x1.c"
#ifdef PC98_REAL_DMA
#    include "../../src/dma.c"
#endif

#include "../pc98_io.h"
#include "../pc98_pit_stubs.h"

uint64_t    TIMER_USEC = 1ULL << 32, tsc, timer_target;
cpu_state_t cpu_state;
CPU          *cpu_s;
int         isa_cycles = 1, is486, machine;
int         mem_a20_key, mem_a20_alt, mem_a20_chipset;
uint32_t    mem_size;
uint8_t    *ram;
uint32_t    rammask;
mem_mapping_t ram_remapped_mapping, ram_high_mapping;
int           sound_card_current[SOUND_CARD_MAX];
static int    last_bus_stall;

int mouse_type = MOUSE_TYPE_NONE, mouse_input_mode, mouse_capture;
int video_fullscreen, fullscreen_ui_visible, mouse_automation;

int
mouse_get_buttons_ex(void)
{
    return 0;
}

void
mouse_set_buttons(UNUSED(int buttons))
{
}

void
mouse_set_poll(UNUSED(int (*poll)(void *)), UNUSED(void *priv))
{
}

void
mouse_subtract_coords(int *x, int *y, UNUSED(int *ox), UNUSED(int *oy),
                      UNUSED(int min), UNUSED(int max), UNUSED(int invert), UNUSED(int abs))
{
    *x = *y = 0;
}

void
postcard_pc98_diag_write(UNUSED(uint8_t value))
{
}

void
pc9801_video_vrtc_reset(UNUSED(void *priv))
{
}

#ifndef PC98_REAL_DMA
void
cpu_bus_stall(int clocks)
{
    last_bus_stall = clocks;
}
#endif
void
mem_mapping_enable(mem_mapping_t *map)
{
    map->enable = 1;
}
void
mem_mapping_disable(mem_mapping_t *map)
{
    map->enable = 0;
}
void
mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec)
{
    map->exec = exec;
}
void
mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    map->enable = 1;
    map->base   = base;
    map->size   = size;
}
double      cpuclock = 19660800.0; /* 64 CPU clocks per ARTIC tick. */
#ifndef PC98_REAL_DMA
dma_t dma[8];
#endif
const machine_t machines[1] = { { .bus_flags = MACHINE_PC98 } };
static uint16_t asserted_irqs;
static int      drq[8], ibm_decodes;
static uint8_t  dma_bytes[2048];
static unsigned dma_count, dma_length;
static int      dma_target;
static unsigned cpu_resets;
static unsigned a20_recalculations;
static uint32_t board_dma_mask;
static uint8_t  board_dma_autoinc[4];

/* The standalone harness has no concurrent media operations. */
int
thread_wait_mutex(mutex_t *mutex)
{
    (void) mutex;
    return 0;
}

int
thread_release_mutex(mutex_t *mutex)
{
    (void) mutex;
    return 0;
}

void
softresetx86(void)
{
    cpu_resets++;
}

void (*hlt_hook)(void *priv) = NULL;
void  *hlt_hook_priv         = NULL;

ser_port_t com_ports[SERIAL_MAX];

void
serial_setup(UNUSED(serial_t *dev), UNUSED(uint16_t addr), UNUSED(uint8_t irq))
{
}

void
serial_set_next_inst(UNUSED(int ni))
{
}

/* The board's keyboard repeat: emulated repeat, host clock never consulted. */
int keyboard_repeat_mode = 0;

void
keyboard_update_states(uint8_t cl, uint8_t nl, uint8_t sl, uint8_t kl)
{
    (void) cl;
    (void) nl;
    (void) sl;
    (void) kl;
}

void
pc98_ide_restart(void)
{
}

void
keyboard_repeat_host_start(uint32_t *last_ms)
{
    *last_ms = 0;
}

int
keyboard_repeat_host_due(uint32_t *last_ms, uint32_t interval_us)
{
    (void) last_ms;
    (void) interval_us;
    return 1;
}
void
mem_a20_recalc(void)
{
    a20_recalculations++;
}
void
mem_a20_reset_vector_bypass_once(void)
{
}
void
flushmmucache(void)
{
}

const char *
machine_getname(int m)
{
    (void) m;
    return "NEC PC-9801VX";
}
int
machine_is_pcjx(int m)
{
    (void) m;
    return 0;
}
int
machine_at_if386sx_init(const machine_t *m)
{
    (void) m;
    return 0;
}
void
speaker_set_pc98_state(int enabled, int output)
{
    (void) enabled;
    (void) output;
}
void
lpt_write(uint16_t port, uint8_t value, void *priv)
{
    (void) port;
    (void) value;
    (void) priv;
}
uint8_t
lpt_read(uint16_t port, void *priv)
{
    (void) port;
    (void) priv;
    return 0xff;
}
uint8_t
lpt_read_status(lpt_t *dev)
{
    (void) dev;
    return 0xd8;
}
void
timer_enable(pc_timer_t *t)
{
    t->flags |= TIMER_ENABLED;
}
void
timer_disable(pc_timer_t *t)
{
    t->flags &= ~TIMER_ENABLED;
}
void
timer_on_auto(pc_timer_t *t, double period)
{
    if (period > 0.0)
        timer_set_delay_u64(t, (uint64_t) (period * TIMER_USEC));
    else
        timer_disable(t);
}
void
timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start)
{
    t->callback = cb;
    t->priv     = p;
    t->flags    = start ? TIMER_ENABLED : 0;
}
void
picint_common(uint16_t mask, int level, int set, uint8_t *p)
{
    (void) level;
    (void) p;
    if (set)
        asserted_irqs |= mask;
    else
        asserted_irqs &= ~mask;
}
#ifndef PC98_REAL_DMA
void
dma_set_drq(int ch, int set)
{
    drq[ch] = set;
}
int
dma_get_drq(int ch)
{
    return drq[ch];
}
int
dma_mode(int ch)
{
    (void) ch;
    return 0;
}
int
dma_channel_read(int ch)
{
    if (ch != dma_target || !drq[ch] || dma_count >= dma_length)
        return DMA_NODATA;
    int data = dma_bytes[dma_count++];
    return data | (dma_count == dma_length ? DMA_OVER : 0);
}
int
dma_channel_write(int ch, uint16_t val)
{
    if (ch != dma_target || !drq[ch] || dma_count >= dma_length)
        return DMA_NODATA;
    dma_bytes[dma_count++] = (uint8_t) val;
    return dma_count == dma_length ? DMA_OVER : 0;
}
int
dma_channel_writable(int ch)
{
    return ch == dma_target;
}
void
dma_set_mask(uint32_t mask)
{
    board_dma_mask = mask;
    for (unsigned ch = 0; ch < 8; ch++) {
        dma[ch].ab &= mask;
        dma[ch].ac &= mask;
    }
}
void
dma_set_pc98_autoinc(uint8_t ch, uint8_t mode)
{
    board_dma_autoinc[ch] = mode;
}
void
dma_set_pc98_ext_ctrl(uint8_t ch, uint8_t enable)
{
    (void) ch;
    (void) enable;
}
void
dma_set_page_address(int ch, uint32_t page_addr)
{
    dma[ch].ab = (dma[ch].ab & 0x0000ffffu) | page_addr;
    dma[ch].ac = (dma[ch].ac & 0x0000ffffu) | page_addr;
}
#endif
void
mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access)
{
    (void) bitmap;
    (void) mode;
    (void) base;
    (void) size;
    (void) access;
}
void
pc98_26k_set_internal_bios(int enable)
{
    (void) enable;
}
int
pc9801_video_memsw_commit(void *priv)
{
    (void) priv;
    return 0;
}
void
nec_pc98_update_sound_switch(nec_pc98_t *d)
{
    (void) d;
}
void
nec_pc98_reset_board(nec_pc98_t *d)
{
    (void) d;
}
void
nec_pc98_set_da_ram_hole(nec_pc98_t *d, int open)
{
    (void) d;
    (void) open;
}
void
pc9801_video_set_display_freq(void *priv, uint8_t freq)
{
    (void) priv;
    (void) freq;
}
hard_disk_t          hdd[HDD_SLOTS];   /* no disks or drives configured */
cdrom_t              cdrom[CDROM_NUM];
static int cg_backup_line = -1;
int
pc9801_video_set_cg_backup(void *priv, int select)
{
    (void) priv;
    cg_backup_line = select;
    return 0;
}
void
ui_sb_update_icon(int a, int b)
{
    (void) a;
    (void) b;
}
void
ui_sb_update_icon_write(int a, int b)
{
    (void) a;
    (void) b;
}
void
ui_sb_update_icon_state(int a, int b)
{
    (void) a;
    (void) b;
}
void
ui_sb_update_icon_wp(int a, int b)
{
    (void) a;
    (void) b;
}
int
fdd_tape_present(void *p)
{
    (void) p;
    return 0;
}
int
fdd_tape_track0(void *p)
{
    (void) p;
    return 0;
}
int
fdd_tape_get_flags(void *p)
{
    (void) p;
    return 0;
}
int
fdd_tape_step(void *p, int n)
{
    (void) p;
    (void) n;
    return 0;
}
void
fdd_tape_init(void)
{
}
void
fdd_audio_set_motor_enable(void *p, int n)
{
    (void) p;
    (void) n;
}
void
fdd_audio_play_multi_track_seek(void *p, int a, int b)
{
    (void) p;
    (void) a;
    (void) b;
}
void
fdd_audio_play_single_track_step(void *p, int a, int b)
{
    (void) p;
    (void) a;
    (void) b;
}
double
fdd_audio_get_seek_time(void *p, int n, int dir)
{
    (void) p;
    (void) n;
    (void) dir;
    return 10000;
}
int
floppy_ioctl_read_sector(void *p, int t, int h, int s, uint8_t *b)
{
    (void) p;
    (void) t;
    (void) h;
    (void) s;
    (void) b;
    return 0;
}
int
floppy_ioctl_write_sector(void *p, int t, int h, int s, const uint8_t *b)
{
    (void) p;
    (void) t;
    (void) h;
    (void) s;
    (void) b;
    return 0;
}
void
floppy_ioctl_close(void *p)
{
    (void) p;
}
FILE *
plat_fopen(const char *p, const char *mode)
{
    return fopen(p, mode);
}
char *
path_get_extension(char *p)
{
    char *dot = strrchr(p, '.');
    return dot ? dot + 1 : p + strlen(p);
}
void(pclog)(const char *fmt, ...) { (void) fmt; }
void(pclog_ex)(const char *fmt, va_list ap)
{
    (void) fmt;
    (void) ap;
}
void
fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}
uint8_t
random_generate(void)
{
    return 0;
}
char *
nvr_path(char *p)
{
    return p;
}

/* The BX4 calendar ports share the motherboard's NVR clock. */
int              nvr_dosave;

void
serial_endpoint_init(UNUSED(serial_endpoint_t *ep), UNUSED(void *chip), UNUSED(const serial_port_ops_t *ops))
{
}

/* No 8251 behind the RS-232C ports, which are off. */
void *
device_add_params(UNUSED(const device_t *device), UNUSED(void *params))
{
    return NULL;
}

static int startup_density_config;
static int initialize_memory_switch_config;

int
machine_get_config_int(char *name)
{
    if (!strcmp(name, "initialize_memory_switch"))
        return initialize_memory_switch_config;
    return startup_density_config;
}

/* The PIT, and the 765 behind the floppy interface. */
void *
device_add(const device_t *device)
{
    if (device == &fdc_pc98_device)
        return device->init(device);
    return test_pit_add(device);
}

/* Nor a 2nd CCU: COM4 is off. */
const device_t ns16550_device = { 0 };

/* No host printer. */
const device_t lpt_port_native_device = { 0 };
void *
device_add_inst(UNUSED(const device_t *device), UNUSED(int inst))
{
    return NULL;
}

void
lpt_set_next_inst(UNUSED(int inst))
{
}

int time_sync;
int time_keep_date;
void
nvr_time_set_date(UNUSED(void *priv))
{
}

/* No saved time: the RTC takes the clock above. */
void
nvr_init(nvr_t *nvr)
{
    nvr->reset(nvr);
    nvr->start(nvr);
}

void
nvr_close(void)
{
}

static struct tm rtc_time = { .tm_year = 100, .tm_mday = 1, .tm_wday = 6 };

void
nvr_time_get(void *priv)
{
    *(struct tm *) priv = rtc_time;
}

void
nvr_time_set(void *priv)
{
    rtc_time = *(const struct tm *) priv;
}

static char rtc_nvr_request[64];
static char sdip_test_file[64];
FILE *
nvr_fopen(char *p, char *mode)
{
    const size_t len = strlen(p);
    /* Every model's software-DIP image (pc9801.sdip, pc9801bx4.sdip, ...). */
    if ((len >= 5) && !strcmp(p + len - 5, ".sdip") && sdip_test_file[0])
        return fopen(sdip_test_file, mode);
    snprintf(rtc_nvr_request, sizeof(rtc_nvr_request), "%s", p);
    return NULL;
}
void
fdd_set_host_device(void *p, const char *path)
{
    (void) p;
    (void) path;
}
int
floppy_ioctl_open(void *p, int *t, int *h, int *s, int *rate)
{
    (void) p;
    (void) t;
    (void) h;
    (void) s;
    (void) rate;
    return 0;
}
void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *),
              uint32_t (*rl)(uint16_t, void *), void (*wb)(uint16_t, uint8_t, void *),
              void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p)
{
    (void) rl, (void) wl;
    record_io(base, size, rb, rw, wb, ww, p);
    if (base >= 0x3f0 && base <= 0x3f7)
        ibm_decodes++;
}

/* The onboard devices pc98_mb_init() adds, in the same order. */
static const device_t *const onboard_devices[] = {
    &pc98_rtc_device, &lpt_pc98_device, &serial_pc98_device, &pc98_dma_device,
    &pc98_artic_device, &pc98_pit_device, &pc98_fdc_interface_device, &mouse_pc98_device
};
#define ONBOARD_DEVICES (sizeof(onboard_devices) / sizeof(onboard_devices[0]))
static void *onboard[ONBOARD_DEVICES];

/* Only on models that have it, and after the devices it switches. */
static pc98_mbcfg_t *onboard_mbcfg;

/* setup() builds the floppy interface around its own 765, so it is the board's
 * and not in onboard[].  test_floppy_interface() adds the device itself. */
static pc98_fdc_t floppy_interface;

static void *
onboard_device(const pc98_mb_t *board, unsigned i)
{
    return (onboard_devices[i] == &pc98_fdc_interface_device) ? board->fdc : onboard[i];
}

static void
remove_onboard(void)
{
    if (onboard_mbcfg)
        pc98_mbcfg_device.close(onboard_mbcfg);
    onboard_mbcfg = NULL;
    for (unsigned i = ONBOARD_DEVICES; i-- > 0;) {
        if (onboard[i])
            onboard_devices[i]->close(onboard[i]);
        onboard[i] = NULL;
    }
}

static void
install_board_io(pc98_mb_t *board)
{
    remove_onboard();
    io_bus_reset();
    hlt_hook      = NULL;
    hlt_hook_priv = NULL;
    pc98_install_io(board);
    for (unsigned i = 0; i < ONBOARD_DEVICES; i++) {
        if (onboard_devices[i] == &pc98_fdc_interface_device) {
            if (board->fdc) {
                board->fdc->model = board->model;
                pc98_fdc_install_io(board->fdc);
            }
            continue;
        }
        device_t dev = *onboard_devices[i];
        dev.local    = board->model;
        onboard[i]   = dev.init(&dev);
    }
    board->rtc    = onboard[0];
    board->lpt    = onboard[1];
    board->serial = onboard[2];
    board->mouse  = onboard[7];
    if (pc98_has(board->model, PC98_FEAT_MBCFG)) {
        device_t dev  = pc98_mbcfg_device;
        dev.local     = board->model;
        onboard_mbcfg = dev.init(&dev);
        pc98_mbcfg_attach(onboard_mbcfg, board->fdc, board->serial, board->rtc);
    }
    pc98_switches_changed(board);
}

/* device_reset_all() resets the board, then the devices it added. */
static void
board_reset(pc98_mb_t *board)
{
    pc98_mb_reset(board);
    for (unsigned i = 0; i < ONBOARD_DEVICES; i++) {
        if (onboard_device(board, i))
            onboard_devices[i]->reset(onboard_device(board, i));
    }
    if (onboard_mbcfg)
        pc98_mbcfg_device.reset(onboard_mbcfg);
}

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
pc98_floppy_type(void)
{
    const int type = fdd_get_from_internal_name("35_2hd_3mode");
    if (!type)
        fatal("PC-98 three-mode floppy drive type not found\n");
    return type;
}

static void
setup(pc98_mb_t *board, fdc_t *fdc)
{
    remove_onboard();
    memset(board, 0, sizeof(*board));
    memset(fdc, 0, sizeof(*fdc));
    memset(drives, 0, sizeof(drives));
    memset(drq, 0, sizeof(drq));
    asserted_irqs = 0;
    for (int i = 0; i < 4; i++) {
        fdc->fdd[i]         = &drives[i];
        drives[i].ctrl     = &fdc_ctrl;
        drives[i].ctrl_priv = fdc;
        drives[i].empty    = 1;
    }
    fdc->flags  = FDC_FLAG_PC98 | FDC_FLAG_NEC | FDC_FLAG_NO_TDR;
    fdc->irq    = 11;
    fdc->dma_ch = 2;
    fdc->fifo_p = fifo16_init();
    timer_add(&fdc->timer, fdc_callback, fdc, 0);
    memset(&floppy_interface, 0, sizeof(floppy_interface));
    floppy_interface.fdc = fdc;
    timer_add(&floppy_interface.seek_irq_timer[0], pc98_seek_irq_640_tick, &floppy_interface, 0);
    timer_add(&floppy_interface.seek_irq_timer[1], pc98_seek_irq_1mb_tick, &floppy_interface, 0);
    fdd_set_type(&drives[0], pc98_floppy_type());
    board->fdc  = &floppy_interface;
    board->dsw3 = PC98_VX_DSW3_DEFAULT;
    pc98_switches_changed(board);
    fdc_reset(fdc);
    board_reset(board);
    fdd_reset(); /* Actual startup ordering: media timers come after the board. */
    fire(&fdc->timer);
}

static void
select_bank(pc98_mb_t *b, unsigned bank)
{
    fdc_out(0xbe, bank ? 3 : 2, b->fdc); /* Switch ports while keeping the 1MB drive mode. */
}

static void
command(pc98_mb_t *b, unsigned bank, const uint8_t *bytes, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        fdc_out(bank ? 0x92 : 0xca, bytes[i], b->fdc);
}

/* The controller loads the head first, and only then starts the transfer. */
static int
head_loading(fdc_t *f)
{
    return (f->interrupt == -7) && timer_is_enabled(&f->timer);
}

static unsigned
result(pc98_mb_t *b, unsigned bank, uint8_t *bytes)
{
    unsigned n = 0;
    while (n < 7 && (fdc_in(bank ? 0x90 : 0xc8, b->fdc) & 0xf0) == 0xd0)
        bytes[n++] = fdc_in(bank ? 0x92 : 0xca, b->fdc);
    return n;
}

static void
test_drive_presence(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    select_bank(&b, 1);
    fdc_out(0x4be, 0x30, b.fdc); /* Select B and request its 3-mode ID. */
    CHECK(fdc_in(0x4be, b.fdc) == 0);
    fdc_out(0x4be, 0x31, b.fdc);
    CHECK(b.fdc->fdc_3mode_144[1] == 0);
    CHECK(!drives[1].motoron);
    uint8_t sense[] = { 0x04, 1 }, res[7];
    command(&b, 1, sense, sizeof(sense));
    fire(&f.timer);
    CHECK(result(&b, 1, res) == 1);
    CHECK((res[0] & 0x38) == 0); /* No READY, TRACK0 or two-sided input. */
    CHECK(!drives[1].motoron);
    fdd_set_type(&drives[1], pc98_floppy_type());
    fdc_out(0x4be, 0x30, b.fdc);
    CHECK(fdc_in(0x4be, b.fdc) == 0xfe); /* An installed empty drive still identifies. */
    CHECK(!fdd_is_ready(&drives[1]));
    command(&b, 1, sense, sizeof(sense));
    fire(&f.timer);
    CHECK(result(&b, 1, res) == 1);
    CHECK(!(res[0] & 0x20)); /* Empty media keeps the READY pin low. */
    fdd_set_type(&drives[1], fdd_get_from_internal_name("525_2hd"));
    CHECK(fdc_in(0x4be, b.fdc) == 0);
    fifo_close(f.fifo_p);
}

/* The VX firmware records equipment from RECALIBRATE completions, not the
 * 3-mode ID at 04BEh. Its loops at physical ROM offsets 17592h/1765Dh test
 * SIS ST0 & C0h before OR-ing unit bits into BIOS work word 0000:055Ch.
 * FreeDOS's BIOS_nfdrives_nec98 then enumerates those 2HD/2DD identities.
 * Reproduce the actual public command path, including all four completion
 * notifications, so an absent unit cannot become an installed mechanism. */
static void
test_bios_floppy_equipment(void)
{
    for (unsigned installed = 0; installed <= 2; installed++) {
        pc98_mb_t b;
        fdc_t     f;
        uint16_t  equipment = 0;
        setup(&b, &f);
        fdd_set_type(&drives[0], installed ? pc98_floppy_type() : 0);
        fdd_set_type(&drives[1], installed == 2 ? pc98_floppy_type() : 0);
        for (unsigned bank = 0; bank < 2; bank++) {
            select_bank(&b, bank);
            uint8_t res[7];
            for (unsigned unit = 0; unit < 4; unit++) {
                const uint8_t recal[] = { 0x07, (uint8_t) unit };
                command(&b, bank, recal, sizeof(recal));
            }
            CHECK(b.fdc->sis_q_n[bank] == 4);
            fire(&b.fdc->seek_irq_timer[bank]);
            for (unsigned unit = 0; unit < 4; unit++) {
                const uint8_t sis[] = { 0x08 };
                command(&b, bank, sis, sizeof(sis));
                CHECK(result(&b, bank, res) == 2);
                CHECK((res[0] & 3) == unit);
                CHECK(res[1] == 0);
                if (unit < installed) {
                    CHECK(res[0] == (0x20 | unit)); /* empty mechanism steps */
                } else {
                    CHECK(res[0] == (0x70 | unit)); /* abnormal + equipment check */
                    CHECK(!drives[unit].motoron);
                }
                if (!(res[0] & 0xc0))
                    equipment |= (uint16_t) (1u << (unit + (bank ? 0 : 12)));
            }
        }
        CHECK(equipment == (installed == 2 ? 0x3003 : installed == 1 ? 0x1001
                                                                     : 0));
        CHECK(!(equipment & 0xc00c)); /* nonexistent external units 2/3 */
        fifo_close(f.fifo_p);
    }
}

static void
test_port_exchange(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    CHECK((fdc_in(0xbe, b.fdc) & 0x0f) == 0x08);
    CHECK(fdc_in(0x90, b.fdc) == 0xff);
    CHECK((fdc_in(0xc8, b.fdc) & 0xf0) == 0x80);

    for (unsigned mode = 0; mode < 4; mode++) {
        const unsigned bank = mode & 1;
        const uint16_t inactive[] = { bank ? 0xc8 : 0x90, bank ? 0xca : 0x92, bank ? 0xcc : 0x94 };

        fdc_out(0xbe, mode, b.fdc);
        CHECK((fdc_in(0xbe, b.fdc) & 3) == mode);
        CHECK((fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) == 0x80);
        CHECK(fdc_in(bank ? 0x94 : 0xcc, b.fdc) != 0xff);
        for (unsigned i = 0; i < sizeof(inactive) / sizeof(inactive[0]); i++)
            CHECK(fdc_in(inactive[i], b.fdc) == 0xff);

        fdc_out(inactive[1], 0x0a, b.fdc); /* READ ID must not start. */
        fdc_out(inactive[2], 0x88, b.fdc); /* Neither reset nor change motor/DMAE. */
        CHECK(!b.fdc->fdc_in_params);
        CHECK((f.dor & 4) && !b.fdc->motor_on && b.fdc->dmae_640);
        CHECK(f.dma_ch == (bank ? 2 : 3) && f.irq == (bank ? 11 : 10));
    }

    select_bank(&b, 0);
    fdc_out(0xcc, 0, b.fdc);
    CHECK(!f.dma);
    select_bank(&b, 1);
    CHECK(f.dma);
    select_bank(&b, 0);
    CHECK(!f.dma);

    fdd_set_type(&drives[0], fdd_get_from_internal_name("35_2dd"));
    board_reset(&b);
    CHECK((fdc_in(0xbe, b.fdc) & 0x0f) == 0);
    fdd_set_type(&drives[1], pc98_floppy_type());
    board_reset(&b);
    CHECK((fdc_in(0xbe, b.fdc) & 0x0f) == 0x08);
    fifo_close(f.fifo_p);
}

static void
test_fixed_port_selection(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        pc98_mb_t b;
        fdc_t     f;
        setup(&b, &f);
        b.fdc->startup_density = bank ? PC98_FLOPPY_DENSITY_HD : PC98_FLOPPY_DENSITY_DD;
        b.dsw3 |= 1u;
        pc98_switches_changed(&b);
        board_reset(&b);
        fdc_reset(&f);
        fire(&f.timer);

        const unsigned dip = 4u | (bank << 3);
        CHECK((fdc_in(0xbe, b.fdc) & 0x0f) == dip);
        CHECK(f.dma_ch == (bank ? 2 : 3) && f.irq == (bank ? 11 : 10));
        /* The switches the board passes on must not undo the startup density. */
        pc98_switches_changed(&b);
        CHECK((fdc_in(0xbe, b.fdc) & 0x0f) == dip);
        CHECK(f.dma_ch == (bank ? 2 : 3) && f.irq == (bank ? 11 : 10));
        if (!bank)
            fdc_out(0xcc, 0, b.fdc); /* Clear DMAE on the fixed 640KB interface. */
        for (unsigned mode = 0; mode < 4; mode++) {
            fdc_out(0xbe, mode, b.fdc);
            CHECK((fdc_in(0xbe, b.fdc) & 0x0f) == (dip | mode));
            CHECK((fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) == 0x80);
            CHECK(fdc_in(bank ? 0x94 : 0xcc, b.fdc) != 0xff);
            CHECK(fdc_in(bank ? 0xc8 : 0x90, b.fdc) == 0xff);
            CHECK(fdc_in(bank ? 0xca : 0x92, b.fdc) == 0xff);
            CHECK(fdc_in(bank ? 0xcc : 0x94, b.fdc) == 0xff);
            fdc_out(bank ? 0xca : 0x92, 0x0a, b.fdc);
            fdc_out(bank ? 0xcc : 0x94, 0x80, b.fdc);
            CHECK(!b.fdc->fdc_in_params && (f.dor & 4));
            CHECK(f.dma_ch == (bank ? 2 : 3) && f.irq == (bank ? 11 : 10));
            CHECK(f.dma == bank);
        }
        fifo_close(f.fifo_p);
    }
}

static int tick(pc98_mb_t *b);

static void
test_empty_drive_read_id(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        pc98_mb_t b;
        fdc_t     f;
        setup(&b, &f);
        select_bank(&b, bank);
        const uint8_t id[] = { 0x4a, 0 };
        uint8_t       res[7] = { 0 };
        command(&b, bank, id, sizeof(id));
        for (unsigned i = 0; i < 200000 && (fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) != 0xd0; i++)
            if (!tick(&b))
                break;
        CHECK(result(&b, bank, res) == 7);
        CHECK(res[0] == 0x48 && res[1] == 0 && res[2] == 0 && res[5] == 0);
        CHECK(f.irq == (bank ? 11 : 10));
        fifo_close(f.fifo_p);
    }
}

static void
test_selected_drive_ready(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    fdd_set_type(&drives[1], pc98_floppy_type());
    fdc_out(0xbe, 0, b.fdc);
    fdc_out(0xcc, 0x18, b.fdc);
    drives[0].empty        = 0;
    drives[0].ready_spinup = 0;
    CHECK(fdc_in(0xcc, b.fdc) & 0x10);

    for (unsigned unit = 0; unit < 2; unit++) {
        const uint8_t sense[] = { 0x04, unit };
        uint8_t       res[7]  = { 0 };
        command(&b, 0, sense, sizeof(sense));
        CHECK(!!(fdc_in(0xcc, b.fdc) & 0x10) == (unit == 0));
        fire(&f.timer);
        CHECK(result(&b, 0, res) == 1);
        CHECK(!!(res[0] & 0x20) == (unit == 0));
    }

    fdc_out(0x4be, 0x10, b.fdc); /* Unit A on the 3-mode register is a separate selection. */
    CHECK(!(fdc_in(0xcc, b.fdc) & 0x10));
    const uint8_t seek[] = { 0x0f, 0 };
    command(&b, 0, seek, sizeof(seek));
    CHECK(fdc_in(0xcc, b.fdc) & 0x10);
    fdc_out(0xca, 1, b.fdc); /* Finish sending the seek cylinder. */
    const uint8_t read_id[] = { 0x4a, 1 };
    command(&b, 0, read_id, sizeof(read_id));
    CHECK(!(fdc_in(0xcc, b.fdc) & 0x10));
    fifo_close(f.fifo_p);
}

static void
test_specify_dma_mode(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        pc98_mb_t b;
        fdc_t     f;
        setup(&b, &f);
        select_bank(&b, bank);
        const uint8_t specify[] = { 0x03, 0xef, 0x03 }; /* ND=1: programmed I/O. */
        command(&b, bank, specify, sizeof(specify));
        CHECK(f.specify[1] == 0x03 && !f.dma);
        fdc_out(bank ? 0x94 : 0xcc, bank ? 0 : 0x18, b.fdc);
        CHECK(!f.dma); /* A board gate cannot override the 765's ND bit. */
        const uint8_t read[] = { 0x46, 0, 0, 0, 1, 3, 1, 0x1b, 0xff };
        command(&b, bank, read, sizeof(read));
        CHECK(b.fdc->fdc_route_lock && b.fdc->fdc_route_lock_bank == bank);
        CHECK(!f.dma && (f.specify[1] & 1));
        fdc_out(bank ? 0x94 : 0xcc, 0x80, b.fdc);
        fdc_out(bank ? 0x94 : 0xcc, 0, b.fdc);
        fire(&f.timer);
        const uint8_t dma_specify[] = { 0x03, 0xef, 0x02 };
        command(&b, bank, dma_specify, sizeof(dma_specify));
        CHECK(f.dma == bank); /* 640KB gate is off; 1MB gate is connected. */
        fifo_close(f.fifo_p);
    }
}

static void
test_live_route_access(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        pc98_mb_t b;
        fdc_t     f;
        setup(&b, &f);
        select_bank(&b, bank);
        const uint8_t specify[] = { 0x03, 0xef, 0x03 };
        command(&b, bank, specify, sizeof(specify));
        fdc_out(bank ? 0x94 : 0xcc, bank ? 0 : 0x18, b.fdc);
        const uint8_t read[] = { 0x46, 0, 0, 0, 1, 3, 1, 0x1b, 0xff };
        command(&b, bank, read, sizeof(read));
        CHECK(b.fdc->fdc_route_lock && b.fdc->fdc_route_lock_bank == bank);
        select_bank(&b, !bank);
        CHECK(f.dma_ch == (bank ? 2 : 3) && f.irq == (bank ? 11 : 10));
        /* The shared FIFO moves to the selected port while the transfer route
         * stays pinned. An access to the inactive port must not consume data. */
        CHECK(fdc_data(&f, 0xa5, 0) == 0);
        CHECK(fdc_in(bank ? 0x90 : 0xc8, b.fdc) == 0xff);
        CHECK(fdc_in(bank ? 0x92 : 0xca, b.fdc) == 0xff);
        CHECK(fdc_in(bank ? 0xca : 0x92, b.fdc) == 0xa5);
        CHECK(b.fdc->fdc_route_lock);
        CHECK(f.dma_ch == (bank ? 2 : 3) && f.irq == (bank ? 11 : 10));
        /* A FIFO probe without a pending result likewise cannot finish it. */
        (void) fdc_in(bank ? 0xca : 0x92, b.fdc);
        CHECK(b.fdc->fdc_route_lock);
        fdc_error(&f, 0x04, 0); /* Complete through the production result path. */
        uint8_t res[7];
        CHECK(result(&b, !bank, res) == 7);
        CHECK(!b.fdc->fdc_route_lock);
        CHECK(f.dma_ch == (bank ? 3 : 2) && f.irq == (bank ? 10 : 11));
        fdc_out(bank ? 0xcc : 0x94, 0x80, b.fdc);
        fifo_close(f.fifo_p);
    }
}

static void
test_pio_write_payload(void)
{
    const uint8_t payload[] = { 0x07, 0x0a, 0x08, 0x46, 0x03, 0x80, 0xff };
    for (unsigned bank = 0; bank < 2; bank++) {
        for (unsigned byte = 0; byte < sizeof(payload); byte++) {
            pc98_mb_t b;
            fdc_t     f;
            setup(&b, &f);
            select_bank(&b, bank);
            const uint8_t specify[] = { 0x03, 0xef, 0x03 };
            command(&b, bank, specify, sizeof(specify));
            fdc_out(bank ? 0x94 : 0xcc, bank ? 0 : 0x18, b.fdc);
            /* Exercise an execution phase, not an empty-drive error result. */
            drives[0].empty        = 0;
            drives[0].motoron      = 1;
            drives[0].ready_spinup = 0;
            const uint8_t write[]  = { 0x45, 0, 0, 0, 1, 3, 1, 0x1b, 0xff };
            command(&b, bank, write, sizeof(write));
            CHECK(b.fdc->fdc_route_lock && !f.dma);
            CHECK(head_loading(&f) && (fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) == 0x10);
            fire(&f.timer);
            CHECK((fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) == 0x30);
            fdc_ctrl.write_sector_ready(&f); /* The decoder found a matching ID. */
            CHECK((fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) == 0xb0);
            fdc_out(bank ? 0x92 : 0xca, 0xa5, b.fdc); /* First payload byte. */
            CHECK(fdc_getdata(&f, 0) == 0xa5);
            CHECK((fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) == 0xb0);
            fdc_out(bank ? 0x92 : 0xca, payload[byte], b.fdc);
            CHECK(f.dat == payload[byte]);
            CHECK(!(fdc_read(4, &f) & 0x80));
            CHECK(!b.fdc->wrapper_seek_need);
            CHECK(b.fdc->fdc_cmd == 0x05 && b.fdc->fdc_route_lock_bank == bank);
            fdc_out(bank ? 0x94 : 0xcc, 0x80, b.fdc);
            fifo_close(f.fifo_p);
        }
    }
}

static void
test_sector_results(uint32_t flags)
{
    /* Replay the V200 sector boundaries directly on the shared 765. */
    static const struct {
        uint8_t cmd, head, r, eot, tc, wrong_am;
        uint8_t result[7];
    } cases[] = {
        { 0x46, 0, 18, 18, 0, 0, { 0x40, 0x80, 0, 79, 0, 18, 2 } },
        { 0x45, 1, 18, 18, 0, 0, { 0x44, 0x80, 0, 79, 1, 18, 2 } },
        { 0x49, 0, 18, 18, 0, 0, { 0x40, 0x80, 0, 79, 0, 18, 2 } },
        { 0xc9, 1, 18, 18, 1, 0, { 0x04, 0, 0, 80, 0, 1, 2 } },
        { 0x09, 0, 18, 18, 0, 0, { 0x40, 0x80, 0, 79, 0, 18, 2 } },
        { 0x46, 0, 18, 18, 1, 0, { 0x00, 0, 0, 80, 0, 1, 2 } },
        { 0xc6, 1, 18, 18, 0, 0, { 0x44, 0x80, 0, 79, 1, 18, 2 } },
        { 0xc6, 0, 18, 18, 1, 0, { 0x00, 0, 0, 79, 1, 1, 2 } },
        { 0xc6, 1, 18, 18, 1, 0, { 0x04, 0, 0, 80, 0, 1, 2 } },
        { 0x46, 0, 2, 2, 0, 1, { 0x00, 0, 0x40, 79, 0, 2, 2 } },
        { 0x66, 0, 2, 2, 0, 1, { 0x40, 0x80, 0x40, 79, 0, 2, 2 } },
        { 0x4c, 0, 1, 2, 0, 1, { 0x00, 0, 0x40, 79, 0, 1, 2 } },
    };
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    f.flags = flags;
    f.dor   = 0x1c;
    f.stat  = 0x80;
    drives[0].empty        = 0;
    drives[0].motoron      = 1;
    drives[0].ready_spinup = 0;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const uint8_t cmd[] = { cases[i].cmd, cases[i].head << 2, 79, cases[i].head,
                                cases[i].r, 2, cases[i].eot, 0x1b, 0xff };
        uint8_t res[7] = { 0 };
        for (unsigned j = 0; j < sizeof(cmd); j++)
            fdc_write(0x3f5, cmd[j], &f);
        CHECK(f.interrupt == (cases[i].cmd & 0x1f));
        f.tc = cases[i].tc;
        if (cases[i].wrong_am)
            fdc_set_wrong_am(&f);
        fdc_sector_finishread(&f);
        CHECK(f.paramstogo == 7);
        for (unsigned j = 0; j < sizeof(res); j++)
            res[j] = fdc_read(0x3f5, &f);
        CHECK(!memcmp(res, cases[i].result, sizeof(res)));
    }
    /* The H byte is a sector ID. HD is the physical head in byte 1. */
    const uint8_t mt[] = { 0xc6, 4, 79, 2, 18, 2, 18, 0x1b, 0xff };
    for (unsigned i = 0; i < sizeof(mt); i++)
        fdc_write(0x3f5, mt[i], &f);
    f.tc = 1;
    fdc_sector_finishread(&f);
    const uint8_t next[] = { 4, 0, 0, 79, 3, 1, 2 };
    for (unsigned i = 0; i < sizeof(next); i++)
        CHECK(fdc_read(0x3f5, &f) == next[i]);

    fdc_cylinder_error(&f, 1, 0);
    CHECK(f.res[5] == 4 && f.res[6] == ((flags & FDC_FLAG_NEC) ? 2 : 0x12));
    for (unsigned i = 0; i < 7; i++)
        fdc_read(0x3f5, &f);
    fdc_write(0x3f5, 0x56, &f);
    if (flags & FDC_FLAG_NEC) {
        fire(&f.timer);
        CHECK(f.paramstogo == 1 && fdc_read(0x3f5, &f) == 0x80);
        const uint8_t format[] = { 0x4d, 0, 2, 18, 0x54, 0xf6 };
        f.dma = 0;
        for (unsigned i = 0; i < sizeof(format); i++)
            fdc_write(0x3f5, format[i], &f);
        CHECK((fdc_read(0x3f4, &f) & 0xf0) == 0x30);
        timer_disable(&f.timer);
    } else
        CHECK(f.ptot == 8 && (fdc_read(0x3f4, &f) & 0xf0) == 0x90);
    fifo_close(f.fifo_p);
}

static void
test_write_underrun(uint32_t flags, int fifo)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    f.flags = flags;
    f.dor   = 0x1c;
    f.stat  = 0x80;
    drives[0].empty        = 0;
    drives[0].motoron      = 1;
    drives[0].ready_spinup = 0;
    if (fifo) {
        const uint8_t configure[] = { 0x13, 0, 0, 0 }; /* One-byte threshold. */
        for (unsigned i = 0; i < sizeof(configure); i++)
            fdc_write(0x3f5, configure[i], &f);
        CHECK(f.fifo);
    }
    const uint8_t pio_write[] = { 0x03, 0xef, 0x03, 0x45, 0, 0, 0, 1, 2, 1, 0x1b, 0xff };
    for (unsigned i = 0; i < sizeof(pio_write); i++)
        fdc_write(0x3f5, pio_write[i], &f);
    CHECK(head_loading(&f) == fdc_is_nec765(&f));
    if (head_loading(&f))
        fire(&f.timer);
    CHECK(f.stat == 0x30);
    fdc_ctrl.write_sector_ready(&f);
    CHECK(f.stat == 0xb0);
    fdc_write(0x3f5, 0x5a, &f);
    CHECK(fdc_getdata(&f, 0) == 0x5a);
    CHECK(fdc_getdata(&f, 0) == ((flags & FDC_FLAG_NSC) ? 0x5a : 0));
    CHECK(f.stat == ((flags & FDC_FLAG_PC98) ? 0xb0 : 0x30));
    fdc_write(0x3f5, 0xa5, &f);
    CHECK(fdc_getdata(&f, 1) == ((flags & FDC_FLAG_PC98) ? 0xa5 : (flags & FDC_FLAG_NSC) ? 0x5a : 0));
    fdc_sector_finishread(&f);
    const uint8_t expected[] = { 0x40, 0x10, 0, 0, 0, 1, 2 };
    CHECK(f.paramstogo == 7);
    for (unsigned i = 0; i < sizeof(expected); i++)
        CHECK(fdc_read(0x3f5, &f) == expected[i]);
    CHECK(f.stat == 0x80);
    fifo_close(f.fifo_p);
}

static void
test_busy_fifo_writes(void)
{
    const uint8_t commands[] = { 0x07, 0x0a, 0x46, 0x08 };
    for (unsigned bank = 0; bank < 2; bank++) {
        for (unsigned byte = 0; byte < sizeof(commands); byte++) {
            pc98_mb_t b;
            fdc_t     f;
            setup(&b, &f);
            select_bank(&b, bank);
            fdc_out(bank ? 0x94 : 0xcc, bank ? 0 : 0x18, b.fdc);
            const uint8_t read[] = { 0x46, 0, 0, 0, 1, 3, 1, 0x1b, 0xff };
            command(&b, bank, read, sizeof(read));
            CHECK((fdc_in(bank ? 0x90 : 0xc8, b.fdc) & 0xf0) != 0x80);
            fdc_out(bank ? 0x92 : 0xca, commands[byte], b.fdc);
            CHECK(b.fdc->fdc_cmd == 0x06 && !b.fdc->fdc_in_params);
            CHECK(!b.fdc->wrapper_seek_need);
            CHECK(b.fdc->fdc_route_lock && b.fdc->fdc_route_lock_bank == bank);
            CHECK(f.dma_ch == (bank ? 2 : 3) && f.irq == (bank ? 11 : 10));
            fdc_out(bank ? 0x94 : 0xcc, 0x80, b.fdc);
            fifo_close(f.fifo_p);
        }
    }
}

static void
test_reset_routes(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        pc98_mb_t b;
        fdc_t     f;
        setup(&b, &f);
        pc98_fdc_lock_route(b.fdc, bank);
        f.drive     = 1; /* Command unit and the internal DOR's unit 0 differ. */
        f.interrupt = f.processed_cmd = 0x06;
        f.stat                        = 0x50;
        f.paramstogo                  = 7;
        f.data_ready = f.fintr = f.tc = 1;
        drives[1].pending.pending = drives[1].seek_in_progress = 1;
        timer_set_delay_u64(&drives[1].seek_timer, 100 * TIMER_USEC);
        timer_set_delay_u64(&f.timer, 100 * TIMER_USEC);
        dma_set_drq(bank ? 2 : 3, 1);
        uint16_t ctrl = bank ? 0xcc : 0x94; /* Reset through the opposite identity. */
        select_bank(&b, !bank);
        fdc_out(ctrl, 0x80, b.fdc);
        CHECK(!drq[2] && !drq[3]);
        CHECK(!timer_is_enabled(&f.timer));
        CHECK(!timer_is_enabled(&drives[1].seek_timer));
        CHECK(!drives[1].pending.pending && !drives[1].seek_in_progress);
        CHECK(!f.paramstogo && !f.data_ready && !f.fintr && !f.tc);
        CHECK(!b.fdc->fdc_route_lock);
        CHECK(f.stat == 0);
        fdc_out(ctrl, 0, b.fdc);
        CHECK(!timer_is_enabled(&f.timer));
        CHECK(f.stat == 0x80);
        /* The ready changes are pending as the reset ends, and only when a
         * drive is READY (HSFLOP.PDR expects no interrupt otherwise). */
        CHECK(f.reset_sis_mask == pc98_fdc_ready_lines(b.fdc));
        if (f.reset_sis_mask)
            CHECK(asserted_irqs & (1u << (bank ? 10 : 11)));
        fifo_close(f.fifo_p);
    }
}

static void
test_reset_ready_units(void)
{
    for (unsigned mask = 0; mask < 4; mask++) {
        pc98_mb_t b;
        fdc_t f;
        setup(&b, &f);
        select_bank(&b, 1);
        fdd_set_type(&drives[1], pc98_floppy_type());
        fdc_out(0x94, 0x80, b.fdc);
        for (unsigned unit = 0; unit < 2; unit++) {
            drives[unit].empty = !(mask & (1u << unit));
            drives[unit].motoron = 1;
            drives[unit].ready_spinup = 0;
        }
        fdc_out(0x94, 0, b.fdc);
        const uint8_t sis[] = { 0x08 };
        uint8_t res[7];
        for (unsigned unit = 0; unit < 2; unit++) {
            if (!(mask & (1u << unit)))
                continue;
            command(&b, 1, sis, sizeof(sis));
            CHECK(result(&b, 1, res) == 2 && res[0] == (0xc0 | unit) && !res[1]);
        }
        command(&b, 1, sis, sizeof(sis));
        CHECK(result(&b, 1, res) == 1 && res[0] == 0x80);
        fifo_close(f.fifo_p);
    }
    /* PC adapters tie all READY inputs high. */
    pc98_mb_t b;
    fdc_t f;
    setup(&b, &f);
    f.flags = FDC_FLAG_AT;
    fdc_soft_reset(&f);
    fire(&f.timer);
    for (unsigned unit = 0; unit < 4; unit++) {
        fdc_write(0x3f5, 8, &f);
        CHECK(fdc_read(0x3f5, &f) == (0xc0 | unit));
        CHECK(fdc_read(0x3f5, &f) == 0);
    }
    fdc_write(0x3f5, 8, &f);
    CHECK(fdc_read(0x3f5, &f) == 0x80);
    fifo_close(f.fifo_p);
}

static void
test_reset_across_identities(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        pc98_mb_t b;
        fdc_t     f;
        setup(&b, &f);
        const uint16_t assert_port  = bank ? 0x94 : 0xcc;
        const uint16_t release_port = bank ? 0xcc : 0x94;
        for (unsigned repetition = 0; repetition < 2; repetition++) {
            select_bank(&b, bank);
            pc98_fdc_lock_route(b.fdc, bank);
            dma_set_drq(bank ? 2 : 3, 1);
            fdc_out(assert_port, 0x80, b.fdc);
            CHECK(!(f.dor & 4) && f.stat == 0);
            CHECK(!drq[2] && !drq[3] && !b.fdc->fdc_route_lock);
            /* Address exchange does not create a second reset pin/latch. */
            select_bank(&b, !bank);
            fdc_out(release_port, 0, b.fdc);
            CHECK(f.dor & 4);
            CHECK(!timer_is_enabled(&f.timer));
            CHECK(f.dma_ch == (bank ? 3 : 2) && f.irq == (bank ? 10 : 11));
            CHECK(f.stat == 0x80 && f.reset_sis_mask == pc98_fdc_ready_lines(b.fdc));
            if (f.reset_sis_mask)
                CHECK(asserted_irqs & (1u << (bank ? 10 : 11)));
            CHECK(!drq[2] && !drq[3]);
            /* Repeat the exact per-port bytes: the physical level, rather
             * than either identity's stale previous value, determines edges. */
        }
        fifo_close(f.fifo_p);
    }
}

static void
test_machine_reset_order(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    CHECK(f.rate == 2 && f.bit_rate == 250 && f.densel_polarity == 0);
    for (int i = 0; i < 3; i++) {
        select_bank(&b, 1);
        pc98_fdc_lock_route(b.fdc, 1);
        dma_set_drq(2, 1);
        f.stat       = 0x50;
        f.paramstogo = 7;
        f.tc         = 1;
        board_reset(&b); /* device_reset_all visits the interface before its FDC. */
        fdc_reset(&f);
        fire(&f.timer);
        CHECK((fdc_in(0xbe, b.fdc) & 3) == 0);
        CHECK(f.rate == 2 && f.bit_rate == 250);
        CHECK(f.densel_polarity == 0);
        CHECK(f.irq == 10 && f.dma_ch == 3 && f.dma);
        CHECK(!drq[2] && !drq[3]);
        CHECK(!f.paramstogo && !f.tc);
        CHECK(ibm_decodes == 0);
    }
    /* A controller reset also preserves a board-selected 640KB/1.44MB mode. */
    fdc_out(0xbe, 0, b.fdc);
    fdc_out(0x4be, 0x11, b.fdc);
    fdc_reset(&f);
    CHECK(f.rate == 2 && f.densel_polarity == 1);
    fifo_close(f.fifo_p);
}

static void
test_motor_resync(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    select_bank(&b, 1);
    fdc_out(0x94, 0, b.fdc);
    CHECK(timer_is_enabled(&drives[0].poll_time));
    fdd_reset(); /* Rebuilds media timers while the board latch still says on. */
    fdc_out(0x94, 0, b.fdc);
    CHECK(drives[0].motoron && timer_is_enabled(&drives[0].poll_time));
    CHECK(!drives[1].motoron && !timer_is_enabled(&drives[1].poll_time));
    fifo_close(f.fifo_p);
}

static void
test_cpu_only_reset(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    install_board_io(&b);
    pc98_fdc_lock_route(b.fdc, 0);
    select_bank(&b, 1); /* The selected idle identity differs from the active one. */
    b.sys_port_c = PC98_SYS_C_MCKE;
    b.fdc->sis_q_n[0] = 1;
    f.interrupt = f.processed_cmd = 0x06;
    f.stat                        = 0x50;
    dma_set_drq(3, 1);
    io_out(0xf0, 0);
    CHECK(cpu_resets == 1);
    CHECK(b.sys_port_c == PC98_SYS_C_MCKE);
    CHECK(b.fdc->fdc_route_lock && f.dma_ch == 3 && f.irq == 10);
    CHECK(drq[3] && f.stat == 0x50 && f.interrupt == 0x06);
    CHECK(b.fdc->sis_q_n[0] == 1);
    fdc_out(0x94, 0x80, b.fdc); /* BIOS can then reset the controller explicitly. */
    CHECK(!drq[3] && !b.fdc->sis_q_n[0] && !b.fdc->fdc_route_lock);
    fifo_close(f.fifo_p);
}

static void
test_recalibrate_after_reset(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        for (unsigned unit = 0; unit < 2; unit++) {
            pc98_mb_t b;
            fdc_t     f;
            setup(&b, &f);
            select_bank(&b, bank);
            fdd_set_type(&drives[unit], pc98_floppy_type());
            /* RESET clears the controller's position counters, while a real
             * mechanism stays where its head last stepped. RECALIBRATE must
             * therefore find TRACK0 without using the now-zero PCN. */
            fdd_forced_seek(&drives[unit], 16);
            f.pcn[unit] = 16;
            fdc_out(bank ? 0x94 : 0xcc, 0x80, b.fdc);
            fdc_out(bank ? 0x94 : 0xcc, 0, b.fdc);
            fire(&f.timer);
            CHECK(fdd_current_track(&drives[unit]) == 16);
            CHECK(f.pcn[unit] == 0);
            const uint8_t recal[] = { 0x07, (uint8_t) unit };
            command(&b, bank, recal, sizeof(recal));
            CHECK(fdd_track0(&drives[unit]));
            CHECK(fdd_current_track(&drives[unit]) == 0);
            CHECK(f.pcn[unit] == 0);
            const uint8_t sis[] = { 0x08 };
            uint8_t       res[7];
            command(&b, bank, sis, sizeof(sis));
            CHECK(result(&b, bank, res) == 2);
            CHECK(res[0] == (0x20 | unit) && res[1] == 0);
            fifo_close(f.fifo_p);
        }
    }
}

static int
tick(pc98_mb_t *b)
{
    pc_timer_t *next     = NULL;
    pc_timer_t *timers[] = { &b->fdc->fdc->timer, &b->fdc->seek_irq_timer[0], &b->fdc->seek_irq_timer[1],
                             &drives[0].poll_time, &drives[0].seek_timer, &drives[0].ready_timer };
    for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++)
        if (timer_is_enabled(timers[i]) && (!next || TIMER_LESS_THAN(timers[i], next)))
            next = timers[i];
    if (!next)
        return 0;
    fire(next);
    return 1;
}

static void
read_sector(pc98_mb_t *b)
{
    select_bank(b, 1);
    fdc_out(0x94, 0, b->fdc);
    for (unsigned i = 0; i < 1000000 && !fdd_is_ready(&drives[0]); i++)
        if (!tick(b))
            break;
    CHECK(fdd_is_ready(&drives[0]));
    CHECK(fdd_getrpm(&drives[0]) == 360);
    const uint8_t specify[] = { 0x03, 0xef, 0x02 };
    command(b, 1, specify, sizeof(specify));
    const uint8_t read[] = { 0x46, 0, 0, 0, 1, 3, 1, 0x1b, 0xff };
    dma_target           = 2;
    dma_length           = 1024;
    dma_count            = 0;
    memset(dma_bytes, 0, sizeof(dma_bytes));
    command(b, 1, read, sizeof(read));
    for (unsigned i = 0; i < 200000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    uint8_t res[7] = { 0xff };
    CHECK(result(b, 1, res) == 7);
    CHECK((res[0] & 0xc0) == 0 && res[1] == 0 && res[2] == 0);
    CHECK(dma_count == 1024);
    int matches = 1;
    for (unsigned i = 0; i < 1024; i++)
        if (dma_bytes[i] != (uint8_t) (i ^ 0xa5))
            matches = 0;
    CHECK(matches);
    CHECK(!drq[2] && !drq[3]);
}

static void
test_pio_write_sector(pc98_mb_t *b, int turbo, int stall)
{
    const uint8_t pio[]   = { 0x03, 0xef, 0x03 };
    const uint8_t dma[]   = { 0x03, 0xef, 0x02 };
    const uint8_t write[] = { 0x45, 4, 0, 1, 2, 3, 2, 0x1b, 0xff };
    const uint8_t read[]  = { 0x46, 4, 0, 1, 2, 3, 2, 0x1b, 0xff };
    uint8_t       res[7]  = { 0 };
    unsigned      sent    = 0;

    fdd_set_turbo(&drives[0], turbo);
    fdd_do_seek(&drives[0], 0); /* Build the sector list for the selected mode. */
    command(b, 1, pio, sizeof(pio));
    command(b, 1, write, sizeof(write));
    CHECK((fdc_in(0x90, b->fdc) & 0xf0) == 0x30);
    for (unsigned i = 0; i < 400000; i++) {
        const uint8_t msr = fdc_in(0x90, b->fdc) & 0xf0;
        if (msr == 0xd0)
            break;
        if (msr == 0xb0 && !stall)
            fdc_out(0x92, (uint8_t) (sent++ ^ 0x5a), b->fdc);
        if (!tick(b))
            break;
    }
    CHECK(sent == (stall ? 0 : 1024));
    CHECK(result(b, 1, res) == 7);
    CHECK(res[0] == 0x44 && res[1] == (stall ? 0x10 : 0x80) && !res[2]);
    CHECK(res[3] == 0 && res[4] == 1 && res[5] == 2 && res[6] == 3);

    /* Reload the backing image so the decoder cannot return cached data. */
    fdd_do_seek(&drives[0], 0);
    command(b, 1, dma, sizeof(dma));
    dma_count  = 0;
    dma_length = 1024;
    command(b, 1, read, sizeof(read));
    for (unsigned i = 0; i < 400000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    CHECK(result(b, 1, res) == 7 && res[0] == 4 && !res[1] && !res[2]);
    CHECK(dma_count == 1024);
    uint8_t expected[1024];
    for (unsigned i = 0; i < sizeof(expected); i++)
        expected[i] = stall ? 0 : (uint8_t) (i ^ 0x5a);
    CHECK(!memcmp(dma_bytes, expected, sizeof(expected)));
    fdd_set_turbo(&drives[0], 0);
}

static void
run_media_command(pc98_mb_t *b, const uint8_t cmd[9], unsigned limit, uint8_t res[7])
{
    dma_target = 2;
    dma_count  = 0;
    dma_length = limit;
    command(b, 1, cmd, 9);
    for (unsigned i = 0; i < 1000000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    CHECK(result(b, 1, res) == 7);
}

static unsigned formatted_count;

static int
capture_format(UNUSED(void *priv), int side, const d86f_format_id_t *ids, uint16_t count, uint8_t fill)
{
    formatted_count = count;
    CHECK(side == 0 && fill == 0xf6);
    for (unsigned i = 0; i < count; i++)
        CHECK(ids[i][0] == 0 && ids[i][1] == 0 && ids[i][2] == i + 1 && ids[i][3] == 3);
    return 1;
}

static void
test_format_tc(pc98_mb_t *b, int turbo)
{
    fdd_drive_t   *drv = &drives[0];
    d86f_handler_t saved = drv->d86f_handler;
    const uint8_t format[] = { 0x4d, 0, 3, 3, 0x74, 0xf6 };

    /* Capture IDs independently of what a fixed-geometry IMG can persist. */
    fdd_set_turbo(drv, turbo);
    drv->d86f_handler.format_track = capture_format;
    drv->d86f_handler.write_data   = null_write_data;
    drv->d86f_handler.writeback    = null_writeback;
    for (unsigned count = 1; count <= 3; count++) {
        uint8_t res[7];
        const uint8_t ids[] = { 0, 0, 1, 3, 0, 0, 2, 3, 0, 0, 3, 3 };
        memcpy(dma_bytes, ids, sizeof(ids));
        dma_count = formatted_count = 0;
        dma_length = 4 * count;
        dma_target = 2;
        command(b, 1, format, sizeof(format));
        for (unsigned i = 0; i < 1000000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
            if (!tick(b))
                break;
        CHECK(result(b, 1, res) == 7 && !res[0] && !res[1] && !res[2]);
        CHECK(dma_count == 4 * count && formatted_count == count);
    }
    drv->d86f_handler = saved;
    fdd_set_turbo(drv, 0);
    fdd_do_seek(drv, 0);
}

static uint16_t
fm_500(UNUSED(void *priv))
{
    return 0x20; /* FM, 500 kbps clock, 360 rpm. */
}

static void
test_write_mark(pc98_mb_t *b, int mfm)
{
    fdd_drive_t  *drv = &drives[0];
    d86f_handler_t saved = drv->d86f_handler;
    uint8_t       id[] = { 0, 0, 4, 0 };
    uint8_t       res[7];
    uint8_t       data[128] = { 0 };
    const uint8_t write[] = { mfm ? 0x49 : 0x09, 0, 0, 0, 4, 0, 4, 0x1b, 0xff };
    const uint8_t read[]  = { mfm ? 0x4c : 0x0c, 0, 0, 0, 4, 0, 4, 0x1b, 0xff };

    if (!mfm)
        drv->d86f_handler.side_flags = fm_500;
    uint16_t pos = d86f_prepare_pretrack(drv, 0, 0);
    d86f_prepare_sector(drv, 0, pos, id, data, 128, mfm ? 22 : 11, 54, mfm ? SECTOR_NO_DATA : 0);
    /* Bypass the sector cache to verify the encoded field and its CRC. */
    drv->d86f_handler.read_data = NULL;
    const unsigned count = mfm ? 17 : 128;
    for (unsigned i = 0; i < count; i++)
        dma_bytes[i] = data[i] = i ^ 0x5c;
    run_media_command(b, write, count, res);
    /* The writer emits just one splice byte, even for a long GPL. */
    const uint32_t end_crc = (pos + (mfm ? 62 : 33) + 128) * 16;
    CHECK(d86f_get_track_pos(drv) == end_crc + 16);
    CHECK(dma_count == count && !res[0] && !res[1] && !res[2]);
    memset(dma_bytes, 0, 128);
    run_media_command(b, read, 128, res);
    CHECK(dma_count == 128 && !res[0] && !res[1] && !res[2]);
    CHECK(!memcmp(dma_bytes, data, 128));
    CHECK(d86f_get_track_pos(drv) == end_crc + 1);
    drv->d86f_handler = saved;
    fdd_do_seek(drv, 0);
}

static void
test_scan(pc98_mb_t *b, uint8_t *sector, int turbo)
{
    static const struct {
        uint8_t cmd, step, first, second, r, st2;
        unsigned bytes;
    } cases[] = {
        /* Each sector begins with A5h. All other host bytes are masked. */
        { 0x51, 1, 0xa5, 0,    1, 8, 128 },
        { 0x59, 1, 0xa6, 0,    1, 0, 128 },
        { 0x5d, 1, 0xa4, 0,    1, 0, 128 },
        { 0x59, 2, 0xa4, 0xa5, 3, 8, 256 },
        { 0x5d, 2, 0xa6, 0xa6, 3, 4, 256 },
        { 0x51, 1, 0,    0,    3, 4, 384 }
    };
    fdd_drive_t *drv  = &drives[0];
    uint8_t      id[] = { 0, 0, 1, 0 };
    uint8_t      res[7];

    fdd_set_turbo(drv, turbo);
    uint16_t pos = d86f_prepare_pretrack(drv, 0, 0);
    for (id[2] = 1; id[2] <= 3; id[2]++)
        pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const uint8_t cmd[] = { cases[i].cmd, 0, 0, 0, 1, 0, 3, 0x1b, cases[i].step };
        memset(dma_bytes, 0xff, sizeof(dma_bytes));
        dma_bytes[0] = cases[i].first;
        dma_bytes[128] = dma_bytes[256] = cases[i].second;
        run_media_command(b, cmd, sizeof(dma_bytes), res);
        CHECK(dma_count == cases[i].bytes);
        CHECK(res[0] == 0 && res[1] == 0 && res[2] == cases[i].st2);
        CHECK(res[5] == cases[i].r && res[6] == 0);
    }
    const uint8_t equal[] = { 0x51, 0, 0, 0, 1, 0, 3, 0x1b, 1 };
    memcpy(dma_bytes, sector, 128);
    dma_bytes[0x5a] = 0; /* The disk supplies FFh at this offset. */
    run_media_command(b, equal, 128, res);
    CHECK(dma_count == 128 && !res[0] && !res[1] && res[2] == 8 && res[5] == 1);
    run_media_command(b, equal, 17, res);
    CHECK(dma_count == 17 && !res[0] && !res[1] && res[2] == 8 && res[5] == 1);

    const uint8_t pio[] = { 0x03, 0xef, 3 };
    const uint8_t dma[] = { 0x03, 0xef, 2 };
    command(b, 1, pio, sizeof(pio));
    command(b, 1, equal, sizeof(equal));
    unsigned sent = 0;
    for (unsigned i = 0; i < 400000; i++) {
        const uint8_t msr = fdc_in(0x90, b->fdc) & 0xf0;
        if (msr == 0xd0)
            break;
        if (msr == 0xb0)
            fdc_out(0x92, (sent++ < 128) ? 0 : 0xff, b->fdc);
        if (!tick(b))
            break;
    }
    CHECK(result(b, 1, res) == 7);
    CHECK(sent == 256 && !res[0] && !res[1] && res[2] == 8 && res[5] == 2);
    command(b, 1, dma, sizeof(dma));
    pos = d86f_prepare_pretrack(drv, 0, 0);
    id[2] = 1;
    pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, SECTOR_DELETED_DATA);
    id[2] = 2;
    d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    run_media_command(b, equal, 256, res);
    CHECK(dma_count == 128 && !res[0] && !res[1] && res[2] == 0x44 && res[5] == 1);
    /* A skipped data field must not feed its CRC error to SCAN. */
    pos = d86f_prepare_pretrack(drv, 0, 0);
    id[2] = 1;
    pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, SECTOR_DELETED_DATA | SECTOR_CRC_ERROR);
    id[2] = 2;
    d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    const uint8_t skip[] = { 0x71, 0, 0, 0, 1, 0, 2, 0x1b, 1 };
    run_media_command(b, skip, 256, res);
    CHECK(dma_count == 128 && !res[0] && !res[1] && res[2] == 0x48 && res[5] == 2);
    fdd_set_turbo(drv, 0);
    fdd_do_seek(drv, 0);
}

static void
test_track_ids(pc98_mb_t *b, uint8_t *sector, int turbo)
{
    fdd_drive_t  *drv = &drives[0];
    uint8_t       id[] = { 0xff, 0, 1, 0 };
    uint8_t       res[7];
    const uint8_t read[]  = { 0x46, 0, 0, 0, 1, 0, 1, 0x1b, 0xff };
    const uint8_t track[] = { 0x42, 0, 0, 0, 1, 0, 2, 0x1b, 0xff };

    fdd_set_turbo(drv, turbo);
    uint16_t pos = d86f_prepare_pretrack(drv, 0, 0);
    pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    run_media_command(b, read, 128, res);
    CHECK(!dma_count && res[0] == 0x40 && res[1] == 4 && res[2] == 2);
    id[0] = 9;
    pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    run_media_command(b, read, 128, res);
    CHECK(!dma_count && res[0] == 0x40 && res[1] == 4 && res[2] == 0x12);
    id[0] = 0;
    d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    run_media_command(b, read, 128, res);
    CHECK(dma_count == 128 && !res[0] && !res[1] && !res[2]);

    /* READ ID must ignore a damaged header when a valid one follows. */
    pos = d86f_prepare_pretrack(drv, 0, 0);
    pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, SECTOR_ID_CRC_ERROR);
    id[2] = 2;
    d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    const uint8_t read_id[] = { 0x4a, 0 };
    command(b, 1, read_id, sizeof(read_id));
    for (unsigned i = 0; i < 400000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    CHECK(result(b, 1, res) == 7 && !res[0] && !res[1] && !res[2] && res[5] == 2);

    /* R3 followed by R2: READ TRACK must keep the first ID mismatch. */
    pos = d86f_prepare_pretrack(drv, 0, 0);
    id[2] = 3;
    pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    id[2] = 2;
    d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    run_media_command(b, track, 256, res);
    CHECK(dma_count == 256 && res[1] == 4 && res[2] == 0 && res[5] == 3);
    fdd_set_turbo(drv, 0);
    fdd_do_seek(drv, 0);
}

static void
test_short_read(pc98_mb_t *b, uint8_t *sector, int turbo)
{
    /* Replace the in-memory track with two 128-byte sectors. Both use
     * the first 128 bytes of the fixture's pattern. */
    fdd_drive_t *drv  = &drives[0];
    uint8_t      id[] = { 0, 0, 1, 0 };

    fdd_set_turbo(drv, turbo);
    uint16_t pos = d86f_prepare_pretrack(drv, 0, 0);
    pos = d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, 0);
    id[2] = 2;
    d86f_prepare_sector(drv, 0, pos, id, sector, 128, 22, 54, SECTOR_CRC_ERROR);

    for (uint8_t r = 1; r <= 2; r++) {
        const uint8_t read[] = { 0x46, 0, 0, 0, r, 0, r, 0x1b, 17 };
        uint8_t       res[7] = { 0 };

        dma_count  = 0;
        dma_length = 256; /* Leave TC inactive so it cannot mask an overlong read. */
        memset(dma_bytes, 0, sizeof(dma_bytes));
        command(b, 1, read, sizeof(read));
        for (unsigned i = 0; i < 200000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
            if (!tick(b))
                break;
        CHECK(result(b, 1, res) == 7);
        CHECK(dma_count == 17);
        CHECK(!memcmp(dma_bytes, sector, 17));
        CHECK(res[0] == 0x40);
        CHECK(res[1] == (r == 1 ? 0x80 : 0x20));
        CHECK(res[2] == (r == 1 ? 0 : 0x20));
    }
    fdd_set_turbo(drv, 0);
    fdd_do_seek(drv, 0);
}

static void
test_turbo_read_id(pc98_mb_t *b)
{
    const uint8_t id[] = { 0x4a, 0 };
    uint8_t       first_sector = 0;

    fdd_set_turbo(&drives[0], 1);
    for (unsigned attempt = 0; attempt < 2; attempt++) {
        uint8_t res[7] = { 0 };
        command(b, 1, id, sizeof(id));
        for (unsigned i = 0; i < 200000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
            if (!tick(b))
                break;
        CHECK(result(b, 1, res) == 7);
        CHECK(!(res[0] & 0xc0) && !res[1] && !res[2]);
        CHECK(res[3] == 0 && res[4] == 0 && res[5] >= 1 && res[5] <= 8 && res[6] == 3);
        if (attempt)
            CHECK(res[5] != first_sector);
        first_sector = res[5];
    }
    fdd_set_turbo(&drives[0], 0);
}

/* READ ID leaves no interrupt status behind. Windows 98's PC-98 floppy
 * driver probes 1.25 MB media with READ ID, seeks to cylinder 40, then drains
 * SENSE INTERRUPT until 80h; a stale core fintr from the READ ID answered a
 * second, ST0=00 status there and the driver rejected the disk. */
static void
test_read_id_then_seek_sense(pc98_mb_t *b)
{
    const uint8_t id[]   = { 0x4a, 0 };
    const uint8_t seek[] = { 0x0f, 0x04, 40 }; /* head 1, as HSFLOP.PDR does */
    const uint8_t sis[]  = { 0x08 };
    uint8_t       res[7] = { 0 };

    command(b, 1, id, sizeof(id));
    for (unsigned i = 0; i < 200000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick(b))
            break;
    CHECK(result(b, 1, res) == 7);
    CHECK(!(res[0] & 0xc0));

    command(b, 1, seek, sizeof(seek));
    for (unsigned i = 0; i < 200000 && b->fdc->sis_q_n[1] == 0; i++)
        if (!tick(b))
            break;
    if (timer_is_enabled(&b->fdc->seek_irq_timer[1]))
        fire(&b->fdc->seek_irq_timer[1]);
    command(b, 1, sis, sizeof(sis));
    CHECK(result(b, 1, res) == 2);
    CHECK((res[0] & 0x3c) == 0x20 && res[1] == 40); /* seek end, no head bit */
    command(b, 1, sis, sizeof(sis));
    CHECK(result(b, 1, res) == 1);
    CHECK(res[0] == 0x80); /* nothing else pending */

    const uint8_t home[] = { 0x07, 0 };
    command(b, 1, home, sizeof(home));
    if (timer_is_enabled(&b->fdc->seek_irq_timer[1]))
        fire(&b->fdc->seek_irq_timer[1]);
    command(b, 1, sis, sizeof(sis));
    CHECK(result(b, 1, res) == 2 && res[1] == 0);
}

/* The interface as pc98_mb_init() adds it: it resets with SW3 still unknown, and
 * the board passes the switches on afterwards. */
static void
test_floppy_interface(void)
{
    static const struct {
        pc98_model_t model;
        int          density;
        uint8_t      dsw3;
        unsigned     bank;
        uint32_t     ready_delay_us;
    } boards[] = {
        { PC98_MODEL_VX, PC98_FLOPPY_DENSITY_DD, 0x03, 0, 0 },
        { PC98_MODEL_VX, PC98_FLOPPY_DENSITY_HD, 0x01, 1, 0 },
        { PC98_MODEL_DA, PC98_FLOPPY_DENSITY_AUTO, 0x03, 1, 500 },
        { PC98_MODEL_AP2, PC98_FLOPPY_DENSITY_AUTO, 0x01, 0, 0 },
        { PC98_MODEL_AN, PC98_FLOPPY_DENSITY_AUTO, 0x03, 1, 0 },
        { PC98_MODEL_BX4, PC98_FLOPPY_DENSITY_AUTO, 0x03, 1, 0 },
        { PC98_MODEL_XE10, PC98_FLOPPY_DENSITY_AUTO, 0x03, 1, 0 }
    };

    for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        device_t dev = pc98_fdc_interface_device;

        remove_onboard();
        io_bus_reset();
        memset(drives, 0, sizeof(drives));
        dev.local              = boards[i].model;
        startup_density_config = boards[i].density;
        asserted_irqs          = (1u << 10) | (1u << 11);
        pc98_fdc_t *d          = dev.init(&dev);
        fdc_t      *f          = d->fdc;

        CHECK(d->model == boards[i].model && d->connected && !asserted_irqs);
        CHECK(!d->motor_on && d->fry_640 && timer_is_enabled(&d->ready_poll_timer));
        for (unsigned n = 0; n < 4; n++)
            CHECK(((fdd_drive_t *) f->fdd[n])->ready_delay_us == boards[i].ready_delay_us);
        static const uint16_t ports[] = { 0x90, 0x92, 0x94, 0xbe, 0xc8, 0xca, 0xcc, 0x4be };
        for (unsigned n = 0; n < sizeof(ports) / sizeof(ports[0]); n++)
            CHECK(io_slots[ports[n]].in != NULL && io_slots[ports[n]].priv == d);

        pc98_fdc_set_switches(d, boards[i].dsw3);
        CHECK(pc98_fdc_selected_bank(d) == boards[i].bank);
        CHECK(f->irq == (boards[i].bank ? 11 : 10) && f->dma_ch == (boards[i].bank ? 2 : 3));
        /* The switches outlast a machine reset. */
        dev.reset(d);
        CHECK(pc98_fdc_selected_bank(d) == boards[i].bank);
        CHECK(f->irq == (boards[i].bank ? 11 : 10) && f->dma_ch == (boards[i].bank ? 2 : 3));

        fdc_pc98_device.close(f);
        dev.close(d);
    }
}

static void
test_real_media_resets(void)
{
    char  filename[] = "pc98-floppy-test-generated.img";
    int   fd         = open(filename, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0600);
    FILE *file       = fd < 0 ? NULL : fdopen(fd, "wb"); /* Never overwrite an existing file. */
    if (!file)
        fatal("Cannot create test image %s\n", filename);
    uint8_t sector[1024];
    for (unsigned i = 0; i < sizeof(sector); i++)
        sector[i] = (uint8_t) (i ^ 0xa5);
    for (unsigned i = 0; i < 77 * 2 * 8; i++)
        if (fwrite(sector, 1, sizeof(sector), file) != sizeof(sector))
            fatal("Image write failed\n");
    CHECK(fclose(file) == 0);
    pc98_mb_t b;
    fdc_t    *f = calloc(1, sizeof(*f));
    if (!f)
        fatal("Cannot allocate test FDC\n");
    setup(&b, f);
    fdd_set_check_bpb(&drives[0], 0);
    d86f_setup(&drives[0]);
    img_load(&drives[0], filename);
    CHECK(drives[0].fmt.readsector != NULL);
    drives[0].empty = 0;
    fdd_do_seek(&drives[0], 0);
    read_sector(&b); /* Fresh emulator startup. */
    for (int turbo = 0; turbo < 2; turbo++) {
        test_short_read(&b, sector, turbo);
        test_scan(&b, sector, turbo);
        test_track_ids(&b, sector, turbo);
        test_pio_write_sector(&b, turbo, 0);
        test_pio_write_sector(&b, turbo, 1);
        test_format_tc(&b, turbo);
    }
    test_write_mark(&b, 0);
    test_write_mark(&b, 1);
    test_turbo_read_id(&b);
    test_read_id_then_seek_sense(&b);
    /* Retaining a mounted IMG across a motherboard/core reset must not
     * leave its decoder on the cylinder reached before the reset. */
    fdd_forced_seek(&drives[0], 16);
    f->pcn[0] = 16;
    board_reset(&b);
    fdc_reset(f);
    fire(&f->timer);
    CHECK(fdd_current_track(&drives[0]) == 16 && f->pcn[0] == 0);
    select_bank(&b, 1);
    const uint8_t recal[] = { 0x07, 0 };
    command(&b, 1, recal, sizeof(recal));
    CHECK(fdd_current_track(&drives[0]) == 0);
    read_sector(&b);
    for (unsigned i = 0; i < 3; i++) {
        fdc_out(0x94, 0x80, b.fdc);
        fdc_out(0x94, 0, b.fdc);
        fire(&f->timer);
        read_sector(&b); /* Firmware's controller-reset pulse. */
        board_reset(&b);
        fdc_reset(f);
        fire(&f->timer);
        read_sector(&b); /* In-place machine reset, board then core. */
        board_reset(&b);
        fdd_reset();
        fire(&f->timer);
        read_sector(&b); /* Media-timer rebuild used by machine recreation. */
    }
    /* The UI hard reset closes and recreates devices while retaining media. */
    for (unsigned i = 0; i < 3; i++) {
        fdc_close(f);
        CHECK(drives[0].local != NULL && drives[0].ctrl_priv == NULL);
        f     = fdc_init(&fdc_pc98_device);
        b.fdc->fdc = f;
        board_reset(&b);
        fdd_reset();
        fire(&f->timer);
        read_sector(&b);
    }
    fdd_set_motor_enable(&drives[0], 0);
    img_close(&drives[0]);
    d86f_destroy(&drives[0]);
    fdc_close(f);
    CHECK(remove(filename) == 0);
}

static void
test_rtc_reset(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    b.model = PC98_MODEL_BX4;
    pc98_ppi_init(&b);
    install_board_io(&b);
    const uint64_t saved_tsc = tsc;
    tsc = (uint64_t) (cpuclock * 0.75); /* second half of the 1 Hz pulse */
    CHECK(io_in(0x33) & 1); /* HOLD: DATA OUT is the pulse. */
    io_out(0x20, 0x01); /* SHIFT: DATA OUT is the shift register, all zero. */
    io_out(0x20, 0x19);
    CHECK(!(io_in(0x33) & 1));
    io_out(0x22, 0x10);
    io_out(0x128, 0x81);
    io_out(0x20, 0x04); /* 64 Hz timing pulse */
    io_out(0x20, 0x0c);
    pc_timer_t *tp = &b.rtc->tp_timer;
    CHECK(timer_is_enabled(tp));
    fire(tp);
    fire(tp);
    CHECK(asserted_irqs & (1u << 15));
    /* The configurator's B1h turns 0128h off; a reset turns it back on. */
    io_out(0x411, 0xb1);
    io_out(0x413, 0x00);
    CHECK(io_in(0x128) == 0xff);
    board_reset(&b);
    CHECK(io_in(0x33) & 1); /* back to HOLD */
    CHECK(io_in(0x22) == 0 && io_in(0x128) == 0);
    CHECK(!timer_is_enabled(tp) && !(asserted_irqs & (1u << 15)));
    tsc = saved_tsc;
    fifo_close(f.fifo_p);
}

static void
test_rtc_divider(pc98_model_t model)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    b.model = model;
    install_board_io(&b);
    pc_timer_t *tp = &b.rtc->tp_timer;

    /* The BIOS programs a 64 Hz TP source and selects 32 Hz at 0128h. */
    io_out(0x20, 0x04);
    io_out(0x20, 0x0c);
    io_out(0x128, 0x81);
    fire(tp);
    CHECK(io_in(0x128) == 0x81 && !(asserted_irqs & (1u << 15)));
    io_out(0x128, 0x81); /* Rewriting the selector must preserve the phase. */
    fire(tp);
    CHECK(io_in(0x128) == 0x91);
    CHECK(io_in(0x128) == 0x81 && (asserted_irqs & (1u << 15)));
    picintc(1u << 15);

    /* The third pulse still advances the divider while ticks are off. */
    io_out(0x128, 0x82);
    fire(tp);
    io_out(0x128, 0x83);
    fire(tp);
    CHECK(io_in(0x128) == 0x93 && (asserted_irqs & (1u << 15)));
    picintc(1u << 15);

    /* Count a second of pulses without polling the tick flag. */
    static const unsigned ticks[] = { 64, 32, 0, 16 };
    for (unsigned rate = 0; rate < 4; rate++) {
        unsigned count = 0;

        io_out(0x128, 0x80 | rate);
        for (unsigned i = 0; i < 64; i++) {
            fire(tp);
            if (asserted_irqs & (1u << 15)) {
                count++;
                picintc(1u << 15);
            }
        }
        CHECK(count == ticks[rate]);
        CHECK(io_in(0x128) == ((ticks[rate] ? 0x90 : 0x80) | rate));

        /* Bit 7 gates IRQ15 only. Bits 6..2 cannot be written. */
        io_out(0x128, 0x7c | rate);
        CHECK(io_in(0x128) == rate);
        for (unsigned i = 0; i < 4; i++)
            fire(tp);
        CHECK(!(asserted_irqs & (1u << 15)));
        CHECK(io_in(0x128) == ((ticks[rate] ? 0x10 : 0) | rate));
        CHECK(io_in(0x128) == rate);
    }
    fifo_close(f.fifo_p);
}

static void
test_dma_address_gate(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    install_board_io(&b);
    for (unsigned iteration = 0; iteration < 3; iteration++) {
        CHECK(io_in(0x439) == 0x04);
        CHECK(board_dma_mask == 0x000fffff);
        for (unsigned ch = 0; ch < 4; ch++) {
            /* PC-98 page ports order is channels 1,2,3,0. The high
             * nibble is retained in the latch even while MSK masks it. */
            const uint16_t port = 0x21 + 2 * ((ch + 3) & 3);
            const uint8_t  page = 0x70 + ch;
            dma[ch].ab          = 0x1234;
            dma[ch].ac          = 0x5678;
            io_out(port, page);
            CHECK(dma[ch].page == page && dma[ch].page_l == page);
            CHECK(dma[ch].ab == (ch << 16 | 0x1234));
            CHECK(dma[ch].ac == (ch << 16 | 0x5678));
            io_out(0x29, 0x0c | ch);
            CHECK(board_dma_autoinc[ch] == 3);
        }
        io_out(0x439, 0);
        CHECK(board_dma_mask == 0x00ffffff);
        for (unsigned ch = 0; ch < 4; ch++) {
            CHECK(dma[ch].ab == ((0x70 + ch) << 16 | 0x1234));
            CHECK(dma[ch].ac == ((0x70 + ch) << 16 | 0x5678));
        }
        io_out(0x439, 4);
        for (unsigned ch = 0; ch < 4; ch++) {
            CHECK(dma[ch].ab == (ch << 16 | 0x1234));
            CHECK(dma[ch].ac == (ch << 16 | 0x5678));
            CHECK(dma[ch].page_l == 0x70 + ch);
        }
        /* CPU-only return from protected mode preserves DMA programming. */
        io_out(0x439, 0);
        io_out(0xf0, 0);
        CHECK(io_in(0x439) == 0 && board_dma_mask == 0x00ffffff);
        CHECK(board_dma_autoinc[2] == 3);
        board_reset(&b);
        for (unsigned ch = 0; ch < 4; ch++)
            CHECK(!board_dma_autoinc[ch]);
    }
    fifo_close(f.fifo_p);
}

/* Bytes the keyboard has queued for the 8251, oldest first. */
static size_t
kbd_drain(pc98_kbd_t *b, uint8_t *out, size_t max)
{
    size_t n = 0;
    while (b->kbd_count && n < max) {
        out[n++] = b->kbd_fifo[b->kbd_rp];
        b->kbd_rp = (b->kbd_rp + 1) % b->kbd_capacity;
        b->kbd_count--;
    }
    b->kbd_rp = b->kbd_count ? b->kbd_rp : 0;
    return n;
}

/* 486 keyboards answer host commands; the older ones only reset. */
static void
test_kbd_commands(void)
{
    pc98_kbd_t b = { .is_486 = 1, .is_119 = 1 };
    uint8_t    r[8];

    pc98_kbd_dev_write(NULL, &b, 0x9d); /* ITF F800:4F06: LEDs */
    CHECK(kbd_drain(&b, r, sizeof(r)) == 1 && r[0] == 0xfa);
    pc98_kbd_dev_write(NULL, &b, 0x7c);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 1 && r[0] == 0xfa);
    pc98_kbd_dev_write(NULL, &b, 0x9d);
    pc98_kbd_dev_write(NULL, &b, 0x60);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 3 && r[0] == 0xfa && r[1] == 0xfa && r[2] == 0x7c);
    pc98_kbd_dev_write(NULL, &b, 0x9c);
    pc98_kbd_dev_write(NULL, &b, 0x6f);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 2 && r[0] == 0xfa && r[1] == 0xfa);
    CHECK(b.kbd_repeat_delay_ms == 1000 && b.kbd_repeat_rate_ms == 300);
    pc98_kbd_dev_write(NULL, &b, 0x9f);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 3 && r[0] == 0xfa && r[1] == 0xa0 && r[2] == 0x80);
    pc98_kbd_dev_write(NULL, &b, 0x96);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 3 && r[0] == 0xfa && r[1] == 0xa0 && r[2] == 0x85);
    pc98_kbd_dev_write(NULL, &b, 0x95);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 1 && r[0] == 0xfa);
    pc98_kbd_dev_write(NULL, &b, 0x05);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 1 && r[0] == 0xfa && b.kbd_ext_mode == 0x05);
    pc98_kbd_dev_write(NULL, &b, 0x90);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 1 && r[0] == 0xfc);
    /* A reset drops a command that still waits for its parameter. */
    pc98_kbd_dev_write(NULL, &b, 0x9d);
    pc98_kbd_dev_write(NULL, &b, 0xff);
    kbd_drain(&b, r, sizeof(r));
    pc98_kbd_dev_write(NULL, &b, 0x9f);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 3 && r[1] == 0xa0);

    b.is_486 = b.is_119 = 0;
    pc98_kbd_dev_write(NULL, &b, 0x9d);
    CHECK(kbd_drain(&b, r, sizeof(r)) == 0);
    free(b.kbd_fifo);
}

/* BX4: 0439h powers up at 00h (the ITF's cold-start test) and keeps what
 * the firmware writes across CPU resets; 0534h is a latch whose bit 0 change
 * arms a CPU reset that the next HLT with interrupts off takes. */
static void
test_bx4_reset_latches(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    b.model = PC98_MODEL_BX4;
    install_board_io(&b);
    board_reset(&b);
    CHECK(io_in(0x439) == 0x00);
    CHECK(board_dma_mask == 0xffffffff);
    io_out(0x439, 0xb4);
    CHECK(board_dma_mask == 0x000fffff);
    io_out(0xf0, 0);
    CHECK(io_in(0x439) == 0xb4);

    CHECK(hlt_hook && hlt_hook_priv == &b);
    if (!hlt_hook || hlt_hook_priv != &b) {
        fifo_close(f.fifo_p);
        return;
    }
    const unsigned resets = cpu_resets;
    CHECK(io_in(0x534) == 0x00);
    io_out(0x534, 0x00);
    io_out(0x534, 0x02);
    CHECK(cpu_resets == resets);
    CHECK(io_in(0x534) == 0x02);
    hlt_hook(hlt_hook_priv);
    CHECK(cpu_resets == resets);
    /* Setup exit (F800:2574): flip bit 0, CLI/HLT, reset. */
    cpu_state.flags &= ~I_FLAG;
    io_out(0x534, 0x01);
    CHECK(cpu_resets == resets);
    CHECK(io_in(0x534) == 0x01);
    hlt_hook(hlt_hook_priv);
    CHECK(cpu_resets == resets + 1);
    hlt_hook(hlt_hook_priv);
    CHECK(cpu_resets == resets + 1);
    /* Reset entry (FD80:001F) flips it back, then the ITF rewrites it from
     * the setting: neither resets, nor does a later HLT. */
    io_out(0x534, 0x00);
    io_out(0x534, 0x00);
    hlt_hook(hlt_hook_priv);
    CHECK(cpu_resets == resets + 1);
    /* A HLT with interrupts on (the DOS idle loop) never resets. */
    io_out(0x534, 0x01);
    cpu_state.flags |= I_FLAG;
    hlt_hook(hlt_hook_priv);
    CHECK(cpu_resets == resets + 1);
    cpu_state.flags &= ~I_FLAG;
    io_out(0xf0, 0);
    CHECK(cpu_resets == resets + 2);
    hlt_hook(hlt_hook_priv);
    CHECK(cpu_resets == resets + 2);
    io_out(0x534, 0x01);
    board_reset(&b);
    CHECK(io_in(0x534) == 0x00);

    /* 18F0h/18F2h: index 17h bit 0 drives the CG backup RAM select; index
     * 15h is not modelled and reads FFFFh; the rest is storage. */
    board_reset(&b);
    CHECK(cg_backup_line == 0);
    io_outw(0x18f0, 0x17);
    CHECK(io_inw(0x18f0) == 0x17);
    io_outw(0x18f2, 0x0001);
    CHECK(cg_backup_line == 1 && io_inw(0x18f2) == 0x0001);
    io_out(0x18f2, 0x00);
    CHECK(cg_backup_line == 0);
    io_outw(0x18f0, 0x16);
    io_outw(0x18f2, 0x1234);
    CHECK(io_in(0x18f2) == 0x34 && io_in(0x18f3) == 0x12);
    CHECK(cg_backup_line == 0);
    io_outw(0x18f0, 0x15);
    io_outw(0x18f2, 0x02a8);
    CHECK(io_inw(0x18f2) == 0xffff);
    io_outw(0x18f0, 0x17);
    io_outw(0x18f2, 0x0001);
    board_reset(&b);
    CHECK(cg_backup_line == 0 && io_inw(0x18f0) == 0);

    /* F0h and the 063Dh strap per board, with no IDE device configured:
     * the Xe10 values are the MiSTer core's measurements. */
    CHECK(io_in(0xf0) == 0x60);
    CHECK(io_in(0x63d) == 0xbd);
    b.model = PC98_MODEL_XE10;
    CHECK(io_in(0xf0) == 0xe9);
    com_ports[3].enabled = 1;
    CHECK(io_in(0x63d) == 0xec);
    com_ports[3].enabled = 0;
    CHECK(io_in(0x63d) == 0xac); /* CCU2 absent: bit 6 clear. */
    b.model = PC98_MODEL_BX4;

    /* 063Fh latches from the measured 6Ch; 063Eh reads FEh. */
    CHECK(io_in(0x63f) == 0x6c && io_in(0x63e) == 0xfe);
    io_out(0x63f, 0x2c);
    io_out(0x63e, 0x02);
    CHECK(io_in(0x63f) == 0x2c && io_in(0x63e) == 0xfe);
    board_reset(&b);
    CHECK(io_in(0x63f) == 0x6c);

    /* Extended printer interface: only 149h answers until bit 4 is set
     * (as measured on the Xe10); then the ECP registers are kept and 14Eh
     * reports an empty FIFO. */
    CHECK(io_in(0x149) == 0x00 && io_in(0x141) == 0xff);
    io_out(0x14d, 0x5a);
    CHECK(io_in(0x14d) == 0xff);
    io_out(0x149, 0x10);
    io_out(0x14d, 0x5a);
    io_out(0x14e, 0x20);
    CHECK(io_in(0x14d) == 0x5a && io_in(0x14e) == 0x21);
    board_reset(&b);
    CHECK(io_in(0x149) == 0x00 && io_in(0x14e) == 0xff);

    /* Other models keep NEC's normal-mode MSK at power-on. */
    b.model = PC98_MODEL_VX;
    install_board_io(&b);
    board_reset(&b);
    CHECK(io_in(0x439) == 0x04);
    CHECK(board_dma_mask == 0x000fffff);
    fifo_close(f.fifo_p);
}

static void
test_bx4_sdip(void)
{
    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    b.model = PC98_MODEL_BX4;
    pc98_ppi_init(&b);
    install_board_io(&b);
    /* BX4 SDIP's conventional-RAM setting must reach the legacy input pin.
     * Keep the high-speed clock pin low and the CPU mode on port C intact. */
    b.sdip[0] = 0xff;
    b.sdip[2] = 0xdf; /* SW3-6 off. */
    pc98_sdip_translate(&b);
    CHECK(io_in(0x7fdb) == 0x00);
    CHECK(io_in(0x7fdd) == 0x0b);
    b.sdip[2] = 0xff; /* SW3-6 on. */
    pc98_sdip_translate(&b);
    CHECK(io_in(0x7fdb) == 0x40);
    CHECK(io_in(0x7fdd) == 0x0b);

    snprintf(sdip_test_file, sizeof(sdip_test_file), "pc98_sdip_test_%u.nvr", (unsigned) getpid());
    pc98_sdip_load(&b);
    for (unsigned n = 0; n < sizeof(b.sdip); n++)
        CHECK(b.sdip[n] == 0xff);
    CHECK(f.dma_ch == 3 && f.irq == 10); /* Default NVR selects fixed 640KB. */
    io_out(0x861e, 0xfe); /* Switch SW3-2 to fixed 1MB. */
    CHECK(fdc_in(0xc8, b.fdc) == 0xff && fdc_in(0x90, b.fdc) != 0xff);
    CHECK(f.dma_ch == 2 && f.irq == 11);
    for (unsigned bank = 0; bank < 2; bank++) {
        io_out(0x8f1f, 0x80u | (bank << 6));
        for (unsigned offset = 0; offset < 12; offset++) {
            const uint16_t port    = 0x841e + (offset << 8);
            const uint8_t  pattern = (bank * 12 + offset) ^ 0x55;
            io_out(port, pattern);
            CHECK(io_in(port) == pattern);
        }
    }
    for (unsigned value = 0; value < 256; value++) {
        b.sdip_bank = 1;
        io_out(0x8f1f, value);
        CHECK(b.sdip_bank == (value == 0x80 ? 0 : 1));
        io_out(0x9a8, value);
        CHECK(io_in(0x9a8) == (value & 3));
    }
    uint8_t saved[sizeof(b.sdip)];
    memcpy(saved, b.sdip, sizeof(saved));
    board_reset(&b);
    CHECK(!b.sdip_bank && !b.display_frequency);
    CHECK(!memcmp(saved, b.sdip, sizeof(saved)));
    memset(b.sdip, 0, sizeof(b.sdip));
    pc98_sdip_load(&b);
    CHECK(!memcmp(saved, b.sdip, sizeof(saved)));
    CHECK(b.dsw1 == (saved[0] | 1));
    CHECK(b.dsw2 == ((saved[1] & 0xef) | ((saved[3] & 0x20) >> 1)));
    CHECK(b.dsw3 == (((saved[2] & 3) ^ 1) | (saved[2] & 0x7c)));
    /* Partial and oversized NVR data cannot become valid configuration. */
    for (unsigned length = 23; length <= 25; length += 2) {
        FILE *file = fopen(sdip_test_file, "wb");
        CHECK(file != NULL);
        for (unsigned n = 0; n < length; n++)
            fputc(0, file);
        fclose(file);
        pc98_sdip_load(&b);
        for (unsigned n = 0; n < sizeof(b.sdip); n++)
            CHECK(b.sdip[n] == 0xff);
    }
    CHECK(remove(sdip_test_file) == 0);
    sdip_test_file[0] = 0;

    /* DA 861Eh bits 1:0 match Setup: 0=640K fixed, 1=auto(640K), 2=1M fixed,
     * 3=auto(1M). BEh reports D3=SW3-2 (1=1M) and D2=SW3-1 (1=fixed). */
    b.model = PC98_MODEL_DA;
    static const uint8_t da_beh_sw3[4] = { 0x04, 0x00, 0x0c, 0x08 };
    for (unsigned mode = 0; mode < 4; mode++) {
        b.sdip[2] = (uint8_t) (0x7cu | mode);
        pc98_sdip_translate(&b);
        CHECK((io_in(0xbe) & 0x0c) == da_beh_sw3[mode]);
    }
    b.sdip[2] = 0x7f; /* auto (1M): fixed mode disabled, SW3-2=1 */
    pc98_sdip_translate(&b);
    io_out(0xbe, 0x03);
    CHECK(fdc_in(0x90, b.fdc) != 0xff && fdc_in(0xc8, b.fdc) == 0xff);
    CHECK(f.dma_ch == 2 && f.irq == 11);
    b.sdip[2] = 0x7e; /* 1M fixed: PE ignored, stays on 90h */
    pc98_sdip_translate(&b);
    io_out(0xbe, 0x00);
    CHECK(fdc_in(0x90, b.fdc) != 0xff && fdc_in(0xc8, b.fdc) == 0xff);
    CHECK(f.dma_ch == 2 && f.irq == 11);
    b.sdip[2] = 0x7c; /* 640K fixed: PE ignored, stays on C8h */
    pc98_sdip_translate(&b);
    io_out(0xbe, 0x03);
    CHECK(fdc_in(0x90, b.fdc) == 0xff && fdc_in(0xc8, b.fdc) != 0xff);
    CHECK(f.dma_ch == 3 && f.irq == 10);
    fifo_close(f.fifo_p);
}

/* Read one queued READY change through SENSE INTERRUPT STATUS. */
static uint8_t
read_ready_attention(pc98_mb_t *b, unsigned bank)
{
    if (!b->fdc->sis_q_n[bank])
        return 0;
    asserted_irqs = 0;
    fire(&b->fdc->seek_irq_timer[bank]);
    CHECK(asserted_irqs & (1u << (bank ? 11 : 10)));
    /* A READY change is no seek: DnB stays clear, or HSFLOP.PDR drops it. */
    CHECK((fdc_in(bank ? 0x90 : 0xc8, b->fdc) & 0x0f) == 0);
    const uint8_t sis[]  = { 0x08 };
    uint8_t       res[7] = { 0 };
    command(b, bank, sis, sizeof(sis));
    CHECK(result(b, bank, res) == 2);
    return res[0];
}

/* READY was sampled while idle, but the delayed IRQ can fall inside a
 * subsequent SENSE DRIVE STATUS. The BIOS must be able to read ST3 first. */
static void
test_ready_irq_during_sense(void)
{
    for (unsigned bank = 0; bank < 2; bank++) {
        pc98_mb_t     b;
        fdc_t         f;
        const uint8_t sense[] = { 0x04, 0 };
        uint8_t       res[7];

        setup(&b, &f);
        select_bank(&b, bank);
        pc98_fdc_queue_sis(b.fdc, bank, 0xc8, 0);
        /* Start polling just before the READY interrupt is due. */
        tsc = b.fdc->seek_irq_timer[bank].ts_integer - 1;
        command(&b, bank, sense, sizeof(sense));
        asserted_irqs = 0;
        fire(&b.fdc->seek_irq_timer[bank]);
        CHECK(!(asserted_irqs & (1u << (bank ? 11 : 10))));
        fire(&f.timer);
        fire(&b.fdc->seek_irq_timer[bank]);
        CHECK(!(asserted_irqs & (1u << (bank ? 11 : 10))));
        CHECK(result(&b, bank, res) == 1);
        CHECK(!(res[0] & 0x20)); /* No floppy inserted. */
        CHECK(read_ready_attention(&b, bank) == 0xc8);
        CHECK(!b.fdc->sis_q_n[bank]);
        fifo_close(f.fifo_p);
    }
}

/* An ordinary insertion or removal queues at most one attention. */
static uint8_t
ready_attention(pc98_mb_t *b)
{
    const unsigned bank = pc98_fdc_selected_bank(b->fdc);
    pc98_fdc_ready_poll(b->fdc);
    CHECK(!b->fdc->sis_q_n[!bank]);
    CHECK(b->fdc->sis_q_n[bank] <= 1);
    return read_ready_attention(b, bank);
}

/* fdd_load() without its loader table. */
static void
insert_image(char *filename)
{
    d86f_setup(&drives[0]);
    drives[0].image_close = img_close;
    img_load(&drives[0], filename);
    CHECK(drives[0].fmt.readsector != NULL);
    fdd_media_inserted(&drives[0]);
}

/* READY changes interrupt with ST0 IC=11 unless FRY forces READY. */
static void
test_ready_change_attention(void)
{
    char  filename[] = "pc98-floppy-test-ready.img";
    int   fd         = open(filename, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0600);
    FILE *file       = fd < 0 ? NULL : fdopen(fd, "wb"); /* Never overwrite an existing file. */
    if (!file)
        fatal("Cannot create test image %s\n", filename);
    uint8_t sector[1024] = { 0 };
    for (unsigned i = 0; i < 77 * 2 * 8; i++)
        if (fwrite(sector, 1, sizeof(sector), file) != sizeof(sector))
            fatal("Image write failed\n");
    CHECK(fclose(file) == 0);

    pc98_mb_t b;
    fdc_t     f;
    setup(&b, &f);
    timer_add(&b.fdc->ready_poll_timer, pc98_fdc_ready_poll, b.fdc, 0);
    fdd_set_check_bpb(&drives[0], 0);
    select_bank(&b, 1);

    /* FRY set, as during firmware initialisation. */
    fdc_out(0x94, 0x50, b.fdc);
    insert_image(filename);
    fire(&drives[0].ready_timer);
    CHECK(fdd_is_ready(&drives[0]));
    CHECK(ready_attention(&b) == 0);
    fdd_close(&drives[0]);
    CHECK(ready_attention(&b) == 0);

    /* Releasing FRY is not itself a change. */
    fdc_out(0x94, 0x10, b.fdc);
    CHECK(ready_attention(&b) == 0);
    insert_image(filename);
    CHECK(ready_attention(&b) == 0); /* Still spinning up: READY low. */
    fire(&drives[0].ready_timer);
    CHECK(ready_attention(&b) == 0xc0); /* Insertion: READY rises. */
    CHECK(ready_attention(&b) == 0);
    fdd_close(&drives[0]);
    CHECK(ready_attention(&b) == 0xc8); /* Removal: READY falls, NR set. */

    /* A swap between polls reports removal followed by insertion. */
    insert_image(filename);
    fire(&drives[0].ready_timer);
    CHECK(ready_attention(&b) == 0xc0);
    fdd_close(&drives[0]);
    insert_image(filename);
    fire(&drives[0].ready_timer);
    CHECK(fdd_is_ready(&drives[0]));
    pc98_fdc_ready_poll(b.fdc);
    CHECK(!b.fdc->sis_q_n[0] && b.fdc->sis_q_n[1] == 2);
    CHECK(read_ready_attention(&b, 1) == 0xc8);
    CHECK(read_ready_attention(&b, 1) == 0xc0);
    CHECK(ready_attention(&b) == 0);

    /* Deferred while a command owns the controller. */
    b.fdc->fdc_route_lock = 1;
    fdd_close(&drives[0]);
    CHECK(ready_attention(&b) == 0);
    b.fdc->fdc_route_lock = 0;
    CHECK(ready_attention(&b) == 0xc8);

    /* On the 640KB identity FRY is latched and starts set. */
    select_bank(&b, 0);
    fdc_out(0xcc, 0x08, b.fdc);
    insert_image(filename);
    fire(&drives[0].ready_timer);
    CHECK(ready_attention(&b) == 0);
    fdd_close(&drives[0]);
    CHECK(ready_attention(&b) == 0);

    /* AIE with FRY clear resets the latch. */
    fdc_out(0xcc, 0x28, b.fdc);
    fdc_out(0xcc, 0x08, b.fdc);
    CHECK(ready_attention(&b) == 0);
    insert_image(filename);
    fire(&drives[0].ready_timer);
    CHECK(ready_attention(&b) == 0xc0);

    /* Without AIE, FRY and RST writes leave the latch alone. */
    fdc_out(0xcc, 0xc8, b.fdc);
    fdc_out(0xcc, 0x48, b.fdc);
    fdc_out(0xcc, 0x18, b.fdc);
    fdd_close(&drives[0]);
    CHECK(ready_attention(&b) == 0xc8);

    /* AIE with FRY set forces READY again. */
    fdc_out(0xcc, 0x68, b.fdc);
    insert_image(filename);
    fire(&drives[0].ready_timer);
    CHECK(ready_attention(&b) == 0);
    fdc_out(0xcc, 0x28, b.fdc);
    CHECK(ready_attention(&b) == 0);

    /* The 640KB latch does not gate the 1MB identity. */
    select_bank(&b, 1);
    fdc_out(0x94, 0x50, b.fdc);
    fdd_close(&drives[0]);
    CHECK(ready_attention(&b) == 0);
    fdc_out(0x94, 0x10, b.fdc);

    /* Reset sets the latch again. */
    board_reset(&b);
    select_bank(&b, 0);
    fdc_out(0xcc, 0x08, b.fdc);
    insert_image(filename);
    fire(&drives[0].ready_timer);
    CHECK(ready_attention(&b) == 0);

    fdd_close(&drives[0]);
    CHECK(remove(filename) == 0);
    fifo_close(f.fifo_p);
}

static void
test_model_cpu_ports(void)
{
    pc98_mb_t b = { 0 };

    /* Write bit 0 selects the CPU, bit 2 selects refresh. Bit 1 is ignored. */
    static const uint8_t vx_status[] = { 0x09, 0x0b, 0x09, 0x0b, 0x0d, 0x0f, 0x0d, 0x0f };

    b.model = PC98_MODEL_VX;
    install_board_io(&b);
    CHECK(io_in(0xf0) == 0x09);
    for (unsigned value = 0; value < 256; value++) {
        const unsigned before = cpu_resets;

        rammask = 0xffffffffu;
        io_out(0xf0, value);
        CHECK(cpu_resets == before + 1);
        CHECK(io_in(0xf2) == 0xff);
        CHECK(io_in(0xf0) == vx_status[value & 7]);
    }

    b.model = PC98_MODEL_DA;
    install_board_io(&b);
    pc98_mb_reset(&b);
    pc98_ppi_init(&b);
    /* MEM SW is a physical input, independent of all software-DIP bits. */
    for (unsigned value = 0; value < 256; value++) {
        b.sdip[1] = (uint8_t) value;
        for (int initialize = 0; initialize < 2; initialize++) {
            initialize_memory_switch_config = initialize;
            pc98_sdip_translate(&b);
            CHECK(io_in(0x31) == ((value & 0xefu) | (initialize ? 0x10u : 0)));
            CHECK(pc98_sdip_in(0x851e, &b) == value);
        }
    }
    initialize_memory_switch_config = 0;
    b.sdip[1] = 0xef;
    pc98_sdip_translate(&b);
    CHECK(io_in(0x31) == 0xef);
    /* Old five-byte images may contain the former F2h strap assumption. */
    b.sdip[4] = 0xf2;
    CHECK(pc98_sdip_in(0x8b1e, &b) == 0xff);
    pc98_sdip_out(0x8b1e, 0, &b);
    CHECK(b.sdip[4] == 0xf2);
    CHECK(pc98_sdip_in(0x8b1e, &b) == 0xff);
    b.sdip[2] = 0x7f; /* 640 KB */
    for (unsigned rs = 0; rs < 4; rs++) {
        b.sdip[0] = (uint8_t) (rs << 4);
        pc98_sdip_translate(&b);
        CHECK(io_in(0x7fdd) == (rs ^ 3u));
        CHECK(io_in(0x7fdb) == 0xff);
    }
    b.sdip[2] = 0xdf; /* 512 KB */
    pc98_sdip_translate(&b);
    CHECK(io_in(0x7fdb) == 0xbf);
    CHECK(io_in(0xf0) == 0xe9); /* No internal SASI or SCSI. */
    CHECK(!(io_in(0x42) & 2));
    io_out(0xf0, 0x07); /* DA ITF enters V after checking 7FDDh. */
    CHECK(io_in(0xf0) == 0xef);
    CHECK(io_in(0x42) & 2);
    io_out(0xf0, 0);
    CHECK(io_in(0xf0) == 0xe9);
    CHECK(!(io_in(0x42) & 2));
    io_out(0xf0, 0x07);
    pc98_mb_reset(&b);
    lpt_pc98_device.reset(b.lpt);
    CHECK(io_in(0xf0) == 0xe9);
    CHECK(!(io_in(0x42) & 2));

    b.model = PC98_MODEL_AP2;
    install_board_io(&b);
    CHECK(io_in(0xf0) == 0x40);
    b.model = PC98_MODEL_AN;
    install_board_io(&b);
    CHECK(io_in(0xf0) == 0x60); /* No drive on the primary IDE bank. */

    for (unsigned model = PC98_MODEL_VX; model <= PC98_MODEL_XE10; model++) {
        b.model = model;
        install_board_io(&b);
        CHECK((io_slots[0xf6].in != NULL) == (model != PC98_MODEL_VX));
        CHECK((io_slots[0xf6].out != NULL) == (model != PC98_MODEL_VX));
        for (unsigned enabled = 0; enabled < 2; enabled++) {
            rammask = enabled ? 0xffffffffu : 0x000fffffu;
            CHECK(io_in(0xf2) == (enabled ? 0xfe : 0xff));
            if (model == PC98_MODEL_VX)
                continue;
            for (unsigned nmi_enabled = 0; nmi_enabled < 2; nmi_enabled++) {
                b.nmi_ff = nmi_enabled;
                CHECK(io_in(0xf6) == ((enabled ? 0u : 1u) | (nmi_enabled << 1)));
            }
        }
        const unsigned before = a20_recalculations;
        io_out(0xf2, 0);
        CHECK(mem_a20_alt == 2 && a20_recalculations == before + 1);

        if (model == PC98_MODEL_VX)
            continue;
        for (unsigned value = 0; value < 256; value++) {
            const unsigned old_count = a20_recalculations;
            mem_a20_key = mem_a20_chipset = 1;
            mem_a20_alt                   = 7;
            io_out(0xf6, value);
            if (value == 2 || value == 3) {
                CHECK(a20_recalculations == old_count + 1);
                CHECK(mem_a20_key == 0 && mem_a20_chipset == 0);
                CHECK(mem_a20_alt == (value == 2 ? 2 : 0));
            } else {
                CHECK(a20_recalculations == old_count);
                CHECK(mem_a20_key == 1 && mem_a20_chipset == 1 && mem_a20_alt == 7);
            }
        }
    }
}

static void
test_bx4_ports(void)
{
    pc98_mb_t b;
    fdc_t     f;

    setup(&b, &f);
    b.model = PC98_MODEL_BX4;
    install_board_io(&b);

    /* 0B00h/0B02h: built-in sound presence bit 3 is active-low in reg 69h. */
    sound_card_current[0] = SOUND_INTERNAL;
    board_reset(&b);
    io_outw(0x0b00, 0x0069u);
    CHECK(io_inw(0x0b00) == 0x0069u);
    CHECK(io_in(0x0b02) == 0x30u);
    sound_card_current[0] = 0;
    board_reset(&b);
    io_outw(0x0b00, 0x0069u);
    CHECK(io_in(0x0b02) == 0x38u);
    io_out(0x0b00, 0x12u);
    io_out(0x0b02, 0xa5u);
    CHECK(io_in(0x0b00) == 0x12u && io_in(0x0b02) == 0xa5u);

    /* 00F1h/00F0h two-read IDE presence F/F and direct 00F0h reads. */
    board_reset(&b);
    CHECK(io_in(0x00f0) == 0x60u);
    hdd[0].bus_type    = HDD_BUS_IDE;
    hdd[0].ide_channel = 0;
    CHECK(io_in(0x00f0) == 0x40u);
    io_out(0x00f1, 0x00);
    CHECK(io_in(0x00f0) == 0x40u); /* Primary present: bit 5 = 0 */
    CHECK(io_in(0x00f0) == 0x60u); /* Secondary absent: bit 5 = 1 */
    CHECK(io_in(0x00f0) == 0x40u); /* Normal direct 00F0h resumes */
    memset(hdd, 0, sizeof(hdd));

    /* 00F4h DMA speed, 045Fh wait length. */
    CHECK(io_in(0x00f4) == 0x04u);
    io_out(0x00f4, 0x06u);
    CHECK(io_in(0x00f4) == 0x06u);

    /* 5Ch and 5Eh read overlapping words of the 24-bit ARTIC counter.
     * 5Fh reads the high byte and accepts wait requests on writes. */
    const uint64_t saved_tsc = tsc;
    tsc = 0x123456u * 64u;
    CHECK(io_inw(0x5c) == 0x3456);
    CHECK(io_inw(0x5e) == 0x1234);
    CHECK(io_in(0x5c) == 0x56 && io_in(0x5d) == 0x34);
    CHECK(io_in(0x5e) == 0x34 && io_in(0x5f) == 0x12);
    tsc = saved_tsc;

    last_bus_stall = 0;
    CHECK(io_in(0x045f) == 0x29u);
    io_out(0x005f, 0x00); /* clocks = 20 -> no extra stall */
    CHECK(last_bus_stall == 0);
    io_out(0x045f, 0x41u); /* clocks = 32 -> 12 extra clocks */
    io_out(0x005f, 0x00);
    CHECK(last_bus_stall == 12);
    board_reset(&b);
    CHECK(io_in(0x045f) == 0x29u);

    /* 0411h/0413h motherboard configurator: 4-read ID sequence + FDD/calendar gating. */
    io_out(0x0411, 0x00u);
    CHECK(io_in(0x0413) == 0x10u);
    CHECK(io_in(0x0413) == 0x50u);
    CHECK(io_in(0x0413) == 0x90u);
    CHECK(io_in(0x0413) == 0xd0u);
    select_bank(&b, 1);
    io_out(0x0411, 0x21u);
    CHECK(io_in(0x0413) == 0x01u);
    io_out(0x0413, 0x00u);
    CHECK(fdc_in(0x0090, b.fdc) == 0xffu);
    io_out(0x0413, 0x01u);
    CHECK(fdc_in(0x0090, b.fdc) != 0xffu);
    /* A reset turns the interface back on and takes back both its IRQs. */
    io_out(0x0413, 0x00u);
    CHECK(io_in(0x00be) == 0xffu);
    picint((1u << 10) | (1u << 11));
    board_reset(&b);
    CHECK(io_in(0x00be) != 0xffu && !(asserted_irqs & ((1u << 10) | (1u << 11))));
    select_bank(&b, 1);
    io_out(0x0411, 0xb1u);
    io_out(0x0413, 0x00u);
    CHECK(io_in(0x0128) == 0xffu);
    io_out(0x0413, 0x01u);

    /* Port 0020h still accepts RTC commands in extended mode. */
    io_out(0x0020, 0x23u);
    io_out(0x0022, 0x10u);
    CHECK(io_in(0x0022) == 0x10u);

    /* Strobe command 4 (64 Hz) and pass each pulse through. */
    io_out(0x0128, 0x80u);
    io_out(0x0020, 0x04u);
    io_out(0x0020, 0x0cu);
    io_out(0x0020, 0x04u);
    CHECK(!(asserted_irqs & (1u << 15)));
    const uint64_t start = tsc;
    fire(&b.rtc->tp_timer);
    CHECK(tsc - start == 15625);
    CHECK(asserted_irqs & (1u << 15));
    CHECK(io_in(0x0128) == 0x90u);
    picintc(1u << 15);
    io_out(0x0022, 0x00u);

    /* 98D7h mouse IRQ select & mask. */
    io_out(0x98d7, 0x09u); /* vec 4 -> IRQ 10, enabled */
    CHECK(io_in(0x98d7) == 0x09u);
    picint(1u << 10);
    CHECK(asserted_irqs & (1u << 10));
    io_out(0x98d7, 0x08u); /* disabling clears the old IRQ */
    CHECK(!(asserted_irqs & (1u << 10)));
    CHECK(io_in(0x98d7) == 0x08u);

    /* 0434h RS-232C extended control latch (clock x4 & port detach). */
    io_out(0x0434, 0xffu);
    CHECK(io_in(0x0434) == 0xffu);
    io_out(0x0434, 0x00u);
    CHECK(io_in(0x0434) == 0xbeu);

    fifo_close(f.fifo_p);
}

int
main(void)
{
    test_drive_presence();
    test_bios_floppy_equipment();
    test_port_exchange();
    test_fixed_port_selection();
    test_selected_drive_ready();
    test_empty_drive_read_id();
    test_specify_dma_mode();
    test_live_route_access();
    test_pio_write_payload();
    test_sector_results(FDC_FLAG_PC98 | FDC_FLAG_NEC);
    test_sector_results(FDC_FLAG_AT);
    test_sector_results(FDC_FLAG_AT | FDC_FLAG_NSC);
    test_write_underrun(FDC_FLAG_PC98 | FDC_FLAG_NEC, 0);
    test_write_underrun(FDC_FLAG_AT, 0);
    test_write_underrun(FDC_FLAG_AT, 1);
    test_write_underrun(FDC_FLAG_AT | FDC_FLAG_NSC, 1);
    test_busy_fifo_writes();
    test_reset_routes();
    test_reset_ready_units();
    test_reset_across_identities();
    test_machine_reset_order();
    test_motor_resync();
    test_cpu_only_reset();
    test_recalibrate_after_reset();
    test_floppy_interface();
    test_real_media_resets();
    test_ready_change_attention();
    test_ready_irq_during_sense();
    test_rtc_reset();
    test_rtc_divider(PC98_MODEL_BX4);
    test_rtc_divider(PC98_MODEL_XE10);
    test_dma_address_gate();
    test_model_cpu_ports();
    test_kbd_commands();
    test_bx4_reset_latches();
    test_bx4_sdip();
    test_bx4_ports();
    remove_onboard();
    printf("PC-98 floppy: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
