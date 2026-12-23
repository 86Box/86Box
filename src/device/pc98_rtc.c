/* NEC PC-98 uPD4990A serial RTC and calendar interrupts. */

#include <string.h>

#include "pc98_board.h"
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/video.h>
#include <86box/plat_unused.h>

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
pc98_rtc_capture_time(pc98_rtc_t *r)
{
    struct tm tm;

    nvr_time_get(&tm);
    pc98_rtc_encode(r->shift, &tm);
}

static void
pc98_rtc_commit_time(pc98_rtc_t *r, nvr_t *nvr)
{
    struct tm tm;

    if (!pc98_rtc_decode(r->shift, &tm))
        return;

    nvr_time_set(&tm);
    pc98_rtc_nvr_store(nvr);
    nvr_dosave = 1;
}

static void
pc98_rtc_reset(pc98_rtc_t *r)
{
    /* Reset the serial interface, not the battery-backed clock. */
    memset(r, 0, sizeof(*r));
}

static int
pc98_rtc_serial_mode(const pc98_rtc_t *r)
{
    /* On the uPD4990A, C2:C0 == 111 selects serial-command mode. */
    return r->c_unlatched == 7;
}

static void
pc98_rtc_strobe(pc98_rtc_t *r, nvr_t *nvr)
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
pc98_rtc_clock(pc98_rtc_t *r)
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
pc98_rtc_write(pc98_rtc_t *r, nvr_t *nvr, uint8_t v)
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
pc98_rtc_data_out(const pc98_rtc_t *r)
{
    /* HOLD and TIME READ expose the 1 Hz data pulse on uPD4990A.  Model the
     * square wave in emulated CPU time so turbo speed does not affect POST. */
    if ((r->command == PC98_RTC_HOLD || r->command == PC98_RTC_TIME_READ) && cpuclock > 0.0) {
        uint64_t half_seconds = (uint64_t) ((double) tsc * 2.0 / cpuclock);
        return (uint8_t) (half_seconds & 1u);
    }
    return r->data_out & 1u;
}

void
pc98_rtc_tp_tick(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (d->rtc_tp_cur_ns == 0)
        return;
    timer_advance_u64(&d->rtc_tp_timer, (uint64_t) ((double) d->rtc_tp_cur_ns * (double) TIMER_USEC / 1000.0));
    if (d->cal_irq_ctrl & 1u)
        picint(1u << 15);
}

/* Reprogram the timing pulse generator after a command strobe. */
static void
pc98_rtc_tp_update(pc98_mb_t *d)
{
    if (d->rtc.tp_period_ns == d->rtc_tp_cur_ns)
        return;
    d->rtc_tp_cur_ns = d->rtc.tp_period_ns;
    if (d->rtc_tp_cur_ns == 0)
        timer_disable(&d->rtc_tp_timer);
    else
        timer_on_auto(&d->rtc_tp_timer, (double) d->rtc_tp_cur_ns / 1000.0);
}

static void
rtc_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->rtc_ctrl = val;
    pc98_rtc_write(&d->rtc, &d->nvr, val);
    pc98_rtc_tp_update(d);
}

static uint8_t
rtc_ext_mode_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->rtc_ext_mode;
}

static void
rtc_ext_mode_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_mb_t *) priv)->rtc_ext_mode = val & 0x10u;
}

static uint8_t
cal_irq_in(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;
    (void) port;
    if (pc98_has(d->model, PC98_FEAT_MBCFG) && !(d->mbcfg_regs[0xb1] & 1u))
        return 0xff;
    picintc(1u << 15);
    return d->cal_irq_ctrl;
}

static void
cal_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    if (pc98_has(d->model, PC98_FEAT_MBCFG) && !(d->mbcfg_regs[0xb1] & 1u))
        return;
    d->cal_irq_ctrl = val;
    if (!(val & 1u))
        picintc(1u << 15);
}

void
pc98_rtc_install_io(pc98_mb_t *d)
{
    io_sethandler(0x20, 1, NULL, NULL, NULL, rtc_out, NULL, NULL, d);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO)) {
        io_sethandler(0x22, 1, rtc_ext_mode_in, NULL, NULL, rtc_ext_mode_out, NULL, NULL, d);
        io_sethandler(0x0128, 1, cal_irq_in, NULL, NULL, cal_irq_out, NULL, NULL, d);
    }
}

void
pc98_rtc_reset_board(pc98_mb_t *d)
{
    d->rtc_ctrl     = 0;
    d->rtc_ext_mode = 0;
    d->cal_irq_ctrl = 0;
    picintc(1u << 15);
    pc98_rtc_reset(&d->rtc);
    d->rtc_tp_cur_ns = 0;
    timer_disable(&d->rtc_tp_timer);
}

void
pc98_rtc_init(pc98_mb_t *d)
{
    /* The clock's battery-backed time goes in the machine's NVR file; the
     * core's one-second timer runs the internal clock it reads. */
    d->nvr.size  = PC98_RTC_NVR_SIZE;
    d->nvr.irq   = -1;
    d->nvr.data  = d;
    d->nvr.reset = pc98_rtc_nvr_reset;
    d->nvr.start = pc98_rtc_nvr_start;
    d->nvr.tick  = pc98_rtc_nvr_store;
    nvr_init(&d->nvr);
}
