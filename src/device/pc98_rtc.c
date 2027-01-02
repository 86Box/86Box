/* NEC PC-98 uPD4990A serial RTC and calendar interrupts. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/m_pc98.h>
#include <86box/nvr.h>
#include <86box/pic.h>
#include <86box/video.h>

/* NEC uPD4990A-compatible serial RTC as wired in PC-9801VM/VX-class
 * systems.  Port 20h supplies C0/C1/C2, STB, CLK and DATA IN; DATA OUT
 * appears on system PPI port B bit 0.  CS and OE are tied active. */
typedef struct pc98_rtc_chip_t {
    uint8_t  c_unlatched;
    uint8_t  command;
    uint8_t  stb;
    uint8_t  clk;
    uint8_t  data_in;
    uint8_t  data_out;
    uint8_t  shift[7];
    uint64_t tp_period_ns; /* timing pulse period, 0 = none */
} pc98_rtc_chip_t;

struct pc98_rtc_t {
    pc98_rtc_chip_t chip;
    nvr_t           nvr;
    pc_timer_t      tp_timer;
    uint64_t        tp_cur_ns;
    uint8_t         ext_mode;     /* 0022h: uPD4993 extended-mode switch (bit 4) */
    uint8_t         cal_irq_ctrl; /* 0128h: calendar timer interrupt control */
    uint8_t         cal_phase;    /* Free-running TP divider */
    uint8_t         cal_enabled;  /* 0128h answers, see pc98_rtc_set_cal_enabled() */
};

#define CAL_IRQ_ENABLE 0x80
#define CAL_TICK       0x10
#define CAL_RATE_MASK  0x03

/* Battery-backed clock in the machine's NVR file: the chip's six time bytes,
 * then a signature. The running time lives in the core's internal clock
 * (nvr_time_get()/nvr_time_set()), which follows the time sync setting. */
#define PC98_RTC_NVR_SIZE  16u
#define PC98_RTC_NVR_MAGIC 8u /* offset of the "4990" signature */

enum {
    PC98_RTC_HOLD      = 0,
    PC98_RTC_SHIFT     = 1,
    PC98_RTC_TIME_SET  = 2,
    PC98_RTC_TIME_READ = 3
};

/* The uPD4990A counts the day of the week on its own; derive it from the
 * date, as the guest would have set it. */
static int
pc98_rtc_weekday(int year, int mon, int mday)
{
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };

    if (mon < 3)
        year--;
    return (year + year / 4 - year / 100 + year / 400 + t[mon - 1] + mday) % 7;
}

/* uPD4990A time bytes: seconds, minutes, hours, day (BCD), month in the high
 * nibble with the day of the week (0-6) in the low one, two-digit year. */
static void
pc98_rtc_encode(uint8_t *bytes, const struct tm *tm)
{
    const int year = tm->tm_year + 1900;

    bytes[0] = RTC_BCD(tm->tm_sec);
    bytes[1] = RTC_BCD(tm->tm_min);
    bytes[2] = RTC_BCD(tm->tm_hour);
    bytes[3] = RTC_BCD(tm->tm_mday);
    bytes[4] = (uint8_t) (((tm->tm_mon + 1) << 4) | pc98_rtc_weekday(year, tm->tm_mon + 1, tm->tm_mday));
    bytes[5] = RTC_BCD(year % 100);
}

static int
pc98_rtc_decode(const uint8_t *bytes, struct tm *tm)
{
    const int yy   = RTC_DCB(bytes[5]);
    const int mon  = (bytes[4] >> 4) & 0x0f;
    const int mday = RTC_DCB(bytes[3]);
    const int hour = RTC_DCB(bytes[2]);
    const int min  = RTC_DCB(bytes[1]);
    const int sec  = RTC_DCB(bytes[0]);

    if ((mon < 1) || (mon > 12) || (mday < 1) || (mday > 31) || (hour > 23) || (min > 59) || (sec > 59))
        return 0;

    memset(tm, 0, sizeof(*tm));
    tm->tm_year = ((yy < 70) ? 2000 : 1900) + yy - 1900;
    tm->tm_mon  = mon - 1;
    tm->tm_mday = mday;
    tm->tm_hour = hour;
    tm->tm_min  = min;
    tm->tm_sec  = sec;
    tm->tm_wday = pc98_rtc_weekday(tm->tm_year + 1900, mon, mday);
    return 1;
}

static int
pc98_rtc_nvr_valid(const nvr_t *nvr)
{
    return !memcmp(&nvr->regs[PC98_RTC_NVR_MAGIC], "4990", 4);
}

/* Keep the saved copy current, so the file holds the time at exit. */
static void
pc98_rtc_nvr_store(nvr_t *nvr)
{
    struct tm tm;

    nvr_time_get(&tm);
    pc98_rtc_encode(nvr->regs, &tm);
    memcpy(&nvr->regs[PC98_RTC_NVR_MAGIC], "4990", 4);
}

static void
pc98_rtc_nvr_reset(nvr_t *nvr)
{
    memset(nvr->regs, 0x00, nvr->size);
}

static void
pc98_rtc_nvr_start(nvr_t *nvr)
{
    struct tm tm;
    const int valid = pc98_rtc_nvr_valid(nvr) && pc98_rtc_decode(nvr->regs, &tm);

    if (time_sync & TIME_SYNC_ENABLED) {
        /* The core has already set its clock from the host. */
        if (time_keep_date && valid)
            nvr_time_set_date(&tm);
    } else if (valid)
        nvr_time_set(&tm);
    pc98_rtc_nvr_store(nvr);
}

static void
pc98_rtc_capture_time(pc98_rtc_chip_t *r)
{
    struct tm tm;

    nvr_time_get(&tm);
    pc98_rtc_encode(r->shift, &tm);
}

static void
pc98_rtc_commit_time(pc98_rtc_chip_t *r, nvr_t *nvr)
{
    struct tm tm;

    if (!pc98_rtc_decode(r->shift, &tm))
        return;

    nvr_time_set(&tm);
    pc98_rtc_nvr_store(nvr);
    nvr_dosave = 1;
}

static void
pc98_rtc_chip_reset(pc98_rtc_chip_t *r)
{
    /* Reset the serial interface, not the battery-backed clock. */
    memset(r, 0, sizeof(*r));
}

static int
pc98_rtc_serial_mode(const pc98_rtc_chip_t *r)
{
    /* On the uPD4990A, C2:C0 == 111 selects serial-command mode. */
    return r->c_unlatched == 7;
}

static void
pc98_rtc_strobe(pc98_rtc_chip_t *r, nvr_t *nvr)
{
    r->command = pc98_rtc_serial_mode(r) ? (r->shift[6] & 0x0f) : r->c_unlatched;

    switch (r->command) {
        case PC98_RTC_SHIFT:
            r->data_out = r->shift[0] & 1;
            break;
        case PC98_RTC_TIME_SET:
            pc98_rtc_commit_time(r, nvr);
            r->data_out = r->shift[0] & 1;
            break;
        case PC98_RTC_TIME_READ:
            pc98_rtc_capture_time(r);
            break;
        case 4: /* TP = 64 Hz */
            r->tp_period_ns = 15625000u;
            break;
        case 5: /* 256 Hz */
            r->tp_period_ns = 3906250u;
            break;
        case 6: /* 2048 Hz */
            r->tp_period_ns = 488281u;
            break;
        case 7: /* 4096 Hz */
            r->tp_period_ns = 244141u;
            break;
        case 8: /* 1 s */
            r->tp_period_ns = 1000000000u;
            break;
        case 9: /* 10 s */
            r->tp_period_ns = 10000000000ULL;
            break;
        case 10: /* 30 s */
            r->tp_period_ns = 30000000000ULL;
            break;
        case 11: /* 60 s */
            r->tp_period_ns = 60000000000ULL;
            break;
        default:
            break;
    }
}

static void
pc98_rtc_clock(pc98_rtc_chip_t *r)
{
    int in = r->data_in;

    /* The 4990A has a 4-bit serial command register when C2:C0 == 111. */
    if (pc98_rtc_serial_mode(r)) {
        in = r->shift[6] & 1;
        r->shift[6] >>= 1;
        r->shift[6] |= (uint8_t) ((r->data_in & 1) << 3);
    }

    if (r->command == PC98_RTC_SHIFT) {
        for (unsigned i = 0; i < 6; i++) {
            r->shift[i] >>= 1;
            if (i == 5)
                r->shift[i] |= (uint8_t) ((in & 1) << 7);
            else
                r->shift[i] |= (uint8_t) ((r->shift[i + 1] & 1) << 7);
        }
        r->data_out = r->shift[0] & 1;
    }
}

static void
pc98_rtc_write(pc98_rtc_chip_t *r, nvr_t *nvr, uint8_t v)
{
    uint8_t new_stb = (v >> 3) & 1;
    uint8_t new_clk = (v >> 4) & 1;

    r->c_unlatched = v & 7;

    /* Match the PC-98 wiring order used by the real board/MAME: command lines,
     * STB, CLK, then DATA IN.  Software normally establishes DATA IN before
     * raising CLK, so this preserves the hardware edge semantics. */
    if (!r->stb && new_stb)
        pc98_rtc_strobe(r, nvr);
    r->stb = new_stb;

    if (!r->clk && new_clk)
        pc98_rtc_clock(r);
    r->clk     = new_clk;
    r->data_in = (v >> 5) & 1;
}

uint8_t
pc98_rtc_data_out(const pc98_rtc_t *d)
{
    const pc98_rtc_chip_t *r = &d->chip;

    /* HOLD and TIME READ expose the 1 Hz data pulse on uPD4990A.  Model the
     * square wave in emulated CPU time so turbo speed does not affect POST. */
    if ((r->command == PC98_RTC_HOLD || r->command == PC98_RTC_TIME_READ) && cpuclock > 0.0) {
        uint64_t half_seconds = (uint64_t) ((double) tsc * 2.0 / cpuclock);
        return (uint8_t) (half_seconds & 1u);
    }
    return r->data_out & 1u;
}

void
pc98_rtc_set_cal_enabled(pc98_rtc_t *d, int enabled)
{
    d->cal_enabled = !!enabled;
}

static void
pc98_rtc_tp_tick(void *priv)
{
    pc98_rtc_t *d = (pc98_rtc_t *) priv;

    if (d->tp_cur_ns == 0)
        return;
    timer_advance_u64(&d->tp_timer, (uint64_t) ((double) d->tp_cur_ns * (double) TIMER_USEC / 1000.0));

    /* On the Xe10, 0128h bits 1:0 select TP, TP/2, off or TP/4.
       The divider keeps running across rate and IRQ enable changes. */
    const uint8_t rate = d->cal_irq_ctrl & CAL_RATE_MASK;
    d->cal_phase++;
    if ((rate == 2) || (d->cal_phase & rate))
        return;

    d->cal_irq_ctrl |= CAL_TICK;
    if (d->cal_irq_ctrl & CAL_IRQ_ENABLE)
        picint(1u << 15);
}

/* Reprogram the timing pulse generator after a command strobe. */
static void
pc98_rtc_tp_update(pc98_rtc_t *d)
{
    if (d->chip.tp_period_ns == d->tp_cur_ns)
        return;
    d->tp_cur_ns = d->chip.tp_period_ns;
    if (d->tp_cur_ns == 0)
        timer_disable(&d->tp_timer);
    else
        timer_on_auto(&d->tp_timer, (double) d->tp_cur_ns / 1000.0);
}

static void
rtc_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_rtc_t *d = (pc98_rtc_t *) priv;
    (void) port;
    pc98_rtc_write(&d->chip, &d->nvr, val);
    pc98_rtc_tp_update(d);
}

static uint8_t
rtc_ext_mode_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_rtc_t *) priv)->ext_mode;
}

static void
rtc_ext_mode_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_rtc_t *) priv)->ext_mode = val & 0x10u;
}

static uint8_t
cal_irq_in(uint16_t port, void *priv)
{
    pc98_rtc_t *d = (pc98_rtc_t *) priv;
    (void) port;
    if (!d->cal_enabled)
        return 0xff;

    /* Reading clears the tick flag independently of the PIC's IRQ15 request. */
    const uint8_t val = d->cal_irq_ctrl;
    d->cal_irq_ctrl &= ~CAL_TICK;
    return val;
}

static void
cal_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_rtc_t *d = (pc98_rtc_t *) priv;
    (void) port;
    if (!d->cal_enabled)
        return;
    d->cal_irq_ctrl = val & (CAL_IRQ_ENABLE | CAL_RATE_MASK);
}

static void
pc98_rtc_reset(void *priv)
{
    pc98_rtc_t *d = (pc98_rtc_t *) priv;

    d->cal_enabled  = 1;
    d->ext_mode     = 0;
    d->cal_irq_ctrl = 0;
    d->cal_phase    = 0;
    picintc(1u << 15);
    pc98_rtc_chip_reset(&d->chip);
    d->tp_cur_ns = 0;
    timer_disable(&d->tp_timer);
}

static void
pc98_rtc_close(void *priv)
{
    pc98_rtc_t *d = (pc98_rtc_t *) priv;

    nvr_close();
    timer_disable(&d->tp_timer);
    timer_disable(&d->nvr.onesec_time);
    free(d->nvr.fn);
    free(d);
}

static void *
pc98_rtc_init(const device_t *info)
{
    const pc98_model_t model = (pc98_model_t) info->local;
    pc98_rtc_t        *d     = (pc98_rtc_t *) calloc(1, sizeof(pc98_rtc_t));

    if (!d)
        return NULL;

    /* The clock's battery-backed time goes in the machine's NVR file; the
     * core's one-second timer runs the internal clock it reads. */
    d->nvr.size  = PC98_RTC_NVR_SIZE;
    d->nvr.irq   = -1;
    d->nvr.data  = d;
    d->nvr.reset = pc98_rtc_nvr_reset;
    d->nvr.start = pc98_rtc_nvr_start;
    d->nvr.tick  = pc98_rtc_nvr_store;
    nvr_init(&d->nvr);

    timer_add(&d->tp_timer, pc98_rtc_tp_tick, d, 0);

    io_sethandler(0x20, 1, NULL, NULL, NULL, rtc_out, NULL, NULL, d);
    if (pc98_has(model, PC98_FEAT_EXT_IO)) {
        io_sethandler(0x22, 1, rtc_ext_mode_in, NULL, NULL, rtc_ext_mode_out, NULL, NULL, d);
        io_sethandler(0x0128, 1, cal_irq_in, NULL, NULL, cal_irq_out, NULL, NULL, d);
    }

    pc98_rtc_reset(d);
    return d;
}

const device_t pc98_rtc_device = {
    .name          = "NEC uPD4990A RTC",
    .internal_name = "pc98_rtc",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_rtc_init,
    .close         = pc98_rtc_close,
    .reset         = pc98_rtc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
