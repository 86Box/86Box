/* The internal clock's weekday: set from the host or the guest, and one more
   at every midnight, as the counter of the MC146818 is. */
#define _GNU_SOURCE
#include "../../src/nvr.c"

int  time_sync = TIME_SYNC_ENABLED;
int  time_offset_years;
int  time_fixed_year;
int  time_keep_date;
int  machine;
char usr_path[1024];

uint64_t        TIMER_USEC;
const machine_t machines[1];

const char *machine_get_nvr_name(void) { return ""; }
int   plat_dir_check(char *path) { (void) path; return 1; }
int   plat_dir_create(char *path) { (void) path; return 0; }
FILE *plat_fopen(const char *path, const char *mode) { (void) path; (void) mode; return NULL; }
FILE *rom_fopen(const char *fn, char *mode) { (void) fn; (void) mode; return NULL; }
void  timer_enable(pc_timer_t *t) { (void) t; }
void  timer_add(pc_timer_t *t, void (*cb)(void *), void *priv, int start) { (void) t; (void) cb; (void) priv; (void) start; }

static int failed;

static void
check(const char *what, int expected)
{
    struct tm tm;

    nvr_time_get(&tm);
    if ((tm.tm_wday != expected) && (failed++ < 5))
        printf("%s, %04d-%02d-%02d: weekday %d, expected %d\n", what,
               tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_wday, expected);
}

static void
set(int year, int mon, int day, int wday)
{
    struct tm tm = { .tm_year = year - 1900, .tm_mon = mon - 1, .tm_mday = day,
                     .tm_hour = 23, .tm_min = 59, .tm_sec = 59, .tm_wday = wday };

    nvr_time_set(&tm);
}

int
main(void)
{
    static const int offset[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    struct tm        tm;
    int              year;

    /* Every midnight from 1980 on; 1 January 1980 was a Tuesday. */
    set(1980, 1, 1, 2);
    for (int day = 1; day <= 20000; day++) {
        rtc_tick();
        check("midnight", (day + 2) % 7);
        nvr_time_get(&tm);
        tm.tm_hour = 23;
        tm.tm_min  = 59;
        tm.tm_sec  = 59;
        nvr_time_set(&tm);
    }

    /* The counter knows nothing of the date: what the guest wrote counts on. */
    set(1999, 12, 31, 6);
    check("written", 6);
    rtc_tick();
    check("after 7 comes 1", 0);

    /* From the host, also with another year. */
    for (int i = 0; i < 3; i++) {
        time_fixed_year   = (i == 1) ? 1987 : 0;
        time_offset_years = (i == 2) ? -13 : 0;
        nvr_time_sync();
        nvr_time_get(&tm);
        year = tm.tm_year + 1900 - (tm.tm_mon < 2);
        check("host", (year + year / 4 - year / 100 + year / 400 + offset[tm.tm_mon] + tm.tm_mday) % 7);
    }

    return failed != 0;
}
