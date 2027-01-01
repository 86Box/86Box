/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Automation control socket.
 *
 *          A listener thread accepts one client at a time on a UNIX domain
 *          socket. Each request is one line of space-separated words; each
 *          response is one line of JSON. Requests are handed to the CPU
 *          thread, which executes them between pc_run() calls, so every
 *          command observes the machine at a quantum boundary. Commands
 *          that consume emulated time (step, wait) complete on a later
 *          quantum. See doc/specifications/automation.md for the protocol.
 *
 * Authors: Justin Akers, <5621217+dafugg@users.noreply.github.com>
 *
 *          Copyright 2026 Justin Akers.
 */
#ifdef _WIN32
#    define _CRT_RAND_S /* rand_s(): the OS cryptographic RNG */
#endif
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <png.h>
#include <errno.h>
#ifdef _WIN32
#    include <winsock2.h>
#    include <ws2tcpip.h>
typedef SOCKET sock_t;
#    define SOCK_INVALID INVALID_SOCKET
#    define sock_close   closesocket
#    define SOCK_SHUT_RW SD_BOTH
#    define SOCK_SHUT_RD SD_RECEIVE
#else
#    include <fcntl.h>
#    include <netdb.h>
#    include <netinet/in.h>
#    include <sys/socket.h>
#    include <sys/stat.h>
#    include <sys/un.h>
#    include <unistd.h>
typedef int sock_t;
#    define SOCK_INVALID (-1)
#    define sock_close   close
#    define SOCK_SHUT_RW SHUT_RDWR
#    define SOCK_SHUT_RD SHUT_RD
#endif
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include "x86.h"
#include "x87_sf.h"
#include "x87.h"
#include "x87_ops_conv.h"
#include <86box/config.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/fdd.h>
#include <86box/fat_image.h>
#include <86box/cdrom.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/hdd.h>
#include <86box/machine.h>
#include <86box/sound.h>
#include <86box/keyboard.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/mouse.h>
#include <86box/network.h>
#include <86box/gameport.h>
#include <86box/path.h>
#include <86box/pci.h>
#include <86box/plat.h>
#include <86box/rom.h>
#include <86box/thread.h>
#include <86box/ui.h>
#include <86box/video.h>
#include <86box/vid_8514a.h>
#include <86box/vid_xga.h>
#include <86box/vid_svga.h>
#include <86box/vid_pc98.h>
#include <86box/version.h>
#include <86box/nvr.h>
#include <86box/char.h>
#include <86box/serial.h>
#include <86box/automation.h>
#include <86box/runctl.h>
#include <86box/media.h>
#include <86box/pcmcia.h>
#include <cJSON.h>
#include <zstd.h>
#ifdef USE_GDBSTUB
#    include <86box/gdbstub.h>
#endif

#define AUTOMATION_PROTOCOL 1
#define REQ_MAX             4096
#define MEM_MAX             65536
#define KEY_QUEUE_MAX       64
#define LOG_RING            65536              /* the log's last bytes, for log */
#define MEDIA_DIR           "automation-media" /* in the VM directory, for media put */
#define MEDIA_NAME_MAX      (REQ_MAX - 1) /* any name the request line can hold */
/* Emulated ms between injected key events. One event can be up to six bytes
   in scan code set 2 (fake shifts around extended keys); delivering many at
   the same instant overflows the keyboard's 16-byte FIFO and loses keys. */
#define KEY_GAP_MS 2

#ifdef ENABLE_AUTOMATION_LOG
int automation_do_log = ENABLE_AUTOMATION_LOG;

static void
automation_log(const char *fmt, ...)
{
    va_list ap;

    if (automation_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define automation_log(fmt, ...)
#endif

enum {
    CMD_NONE = 0,
    CMD_STEP,
    CMD_WAIT_TEXT,
    CMD_WAIT_MEM,
    CMD_WAIT_SERIAL,
    CMD_KEYS,
    CMD_WAIT_SOUND,
    CMD_WAIT_SILENCE
};

typedef struct {
    char  *buf;
    size_t len;
    size_t size;
} strbuf_t;

char automation_path[1024]       = "";
char automation_token_file[1024] = "";
int  automation_start_held       = 0;
int  automation_seed_set         = 0;
uint32_t automation_seed         = 0;
int  automation_allow_remote     = 0;
int  automation_insecure         = 0;

static int       enabled;
static thread_t *listen_thread;
static sock_t    listen_fd = SOCK_INVALID;
static sock_t    client_fd = SOCK_INVALID;
static event_t  *req_done;
static char      fatal_msg[1024]; /* for the client, on a fatal error */

/* Transport: a UNIX domain socket (owner-only file permissions) or TCP,
   which any local process can reach, so TCP clients must present a token. */
static int  use_tcp;
static char unix_path[1024];
static char tcp_host[256];
static char tcp_port[16];
static char token[65]; /* 32 random bytes, hex */

/* Mailbox between the listener thread and the CPU thread. */
static char       req_line[REQ_MAX];
static atomic_int req_pending;
static strbuf_t   resp;

static int is_held(void);

/* CPU thread state. */
static int      cmd;          /* long-running command in progress */
static int      cmd_was_held; /* hold again once the command finishes */
static int      cmd_paced;    /* a step from held follows the shared mode instead of running fast */
static uint32_t reasons_back; /* pause reasons that took effect again when the claim last ended */
static atomic_int disconnect_pending; /* a disconnect's cleanup hasn't run on the CPU thread yet */
static uint64_t cmd_deadline; /* emulated ms at which step/wait ends */
static char     wait_text[REQ_MAX];
static uint32_t wait_addr;
static uint8_t  wait_bytes[256];
static int      wait_len;
static uint64_t emu_ms; /* emulated ms executed since startup */
static char     timed_extra[256]; /* more fields for the reply that ends a timed command */

static struct {
    uint16_t scan;
    uint8_t  down;
} key_queue[KEY_QUEUE_MAX];
static int      key_head;
static int      key_count;
static uint64_t key_next_ms; /* emulated ms at which the next key event is due */

/* Virtual joystick on gameport 0, slot 0, driven by the joystick command. */
static int      automation_joy_active;
static int      automation_joy_x;
static int      automation_joy_y;
static uint32_t automation_joy_buttons;

/* Virtual paddles on gameport 0, driven by the paddle command. Knob index
   0..3 is the user-facing paddle order; generic_paddle's axis and button
   callbacks use slots 0, 2, 1, 3 for those four knobs. */
static const uint8_t paddle_slot_map[4] = { 0, 2, 1, 3 };
static uint8_t automation_paddle_owns[4];
static int     automation_paddle_x[4];
static uint8_t automation_paddle_btn[4];

static void automation_joy_release(void);
static void automation_paddle_release_all(void);

/* Resets seen by the CPU, including ones the guest triggers itself. */
static uint32_t hard_resets;
static uint32_t soft_resets;
static uint64_t last_reset_ms;

/* Emulation speed, sampled over each second of emulated time. */

/* Most recent frame handed to the renderer for monitor 0. */
static mutex_t  *frame_mutex;
static uint32_t *frame_buf;
static int       frame_w;
static int       frame_h;
static int       frame_alloc;
static uint64_t  frame_count;

/* Recording: the displayed frame every rec_interval ms of emulated time. */
static char     rec_dir[1024];
static uint32_t rec_interval;
static uint64_t rec_next_ms;
static FILE    *rec_log;  /* <dir>/frames.jsonl: one line per frame saved */
static uint64_t rec_tsc0; /* the CPU cycle count when recording started */

/* Recording without a directory: frames wait here with their stamps, for a
   client to fetch with record pull (over TCP, from another machine). Each is
   the frame as RGB24, XORed with the frame queued before it unless it is a
   key frame (the first, after a size change, after a gap), compressed with
   zstd: an unchanged screen costs almost nothing, and zstd encodes several
   times faster than PNG. Past REC_QUEUE_MAX bytes new frames are skipped and
   counted as lost (queued ones are kept: the next frame is XORed with them),
   and the next one queued is a key frame. */
#define REC_QUEUE_MAX (256u << 20)
typedef struct {
    char    *stamp; /* the frame's frames.jsonl fields, without the braces */
    uint8_t *data;  /* zstd */
    size_t   len;
    int      w;
    int      h;
    int      key;
} rec_item_t;
static rec_item_t *rec_q;
static size_t      rec_q_head;
static size_t      rec_q_len;
static size_t      rec_q_cap;
static size_t      rec_q_bytes;
static uint64_t    rec_lost;
static uint8_t    *rec_prev; /* RGB24 of the last frame queued */
static int         rec_prev_w;
static int         rec_prev_h;
static int         rec_need_key;
static uint32_t rec_frames;

/* COM ports with the "automation" backend. Positions count every byte since
   startup, so a client can read on from where it left off; the oldest bytes
   are dropped once more than SERIAL_OUT_MAX are waiting. */
#define SERIAL_OUT_MAX 65536 /* a power of two */
#define SERIAL_IN_MAX  65536

typedef struct {
    int      attached;
    uint8_t  out[SERIAL_OUT_MAX]; /* guest to client */
    uint64_t out_pos;             /* bytes the guest has sent */
    uint64_t out_last_ms;         /* emulated ms of the last one */
    uint8_t  in[SERIAL_IN_MAX];   /* client to guest */
    int      in_head;
    int      in_count;
    uint64_t in_pos;  /* bytes the guest has taken */
    uint64_t in_tsc;  /* CPU timestamp when it took the last one */
    uint32_t lines;  /* CTS, DSR, DCD and RI, as the guest sees them */
    uint32_t control; /* DTR, RTS and break, as the guest sets them */
} serial_port_state_t;

static serial_port_state_t *serial_ports[SERIAL_MAX];
static int                  wait_port;
static uint64_t             wait_scan;  /* where the next search starts */
static uint64_t             wait_found; /* where the text was found */

static void
sb_printf(strbuf_t *sb, const char *fmt, ...)
{
    va_list ap;
    int     n;

    for (;;) {
        va_start(ap, fmt);
        n = vsnprintf(sb->buf + sb->len, sb->size - sb->len, fmt, ap);
        va_end(ap);
        if ((n >= 0) && ((size_t) n < (sb->size - sb->len))) {
            sb->len += n;
            return;
        }
        sb->size = (sb->size + n + 1) * 2;
        sb->buf  = realloc(sb->buf, sb->size);
    }
}

static void
sb_hex(strbuf_t *sb, const uint8_t *data, int len)
{
    static const char digits[] = "0123456789abcdef";

    if ((sb->len + (len * 2) + 1) > sb->size) {
        sb->size = (sb->len + (len * 2) + 1) * 2;
        sb->buf  = realloc(sb->buf, sb->size);
    }
    for (int i = 0; i < len; i++) {
        sb->buf[sb->len++] = digits[data[i] >> 4];
        sb->buf[sb->len++] = digits[data[i] & 0x0f];
    }
    sb->buf[sb->len] = '\0';
}

static void
sb_json_string(strbuf_t *sb, const char *s)
{
    sb_printf(sb, "\"");
    for (; *s; s++) {
        if ((*s == '"') || (*s == '\\'))
            sb_printf(sb, "\\%c", *s);
        else if ((uint8_t) *s < 0x20)
            sb_printf(sb, "\\u%04x", (uint8_t) *s);
        else
            sb_printf(sb, "%c", *s);
    }
    sb_printf(sb, "\"");
}

static void
respond_error(const char *msg)
{
    resp.len = 0;
    sb_printf(&resp, "{\"ok\":false,\"error\":");
    sb_json_string(&resp, msg);
    sb_printf(&resp, "}");
}

/* Finish the request in the mailbox and wake the listener thread. */
static void
complete(void)
{
    atomic_store(&req_pending, 0);
    thread_set_event(req_done);
}

static int
parse_hex_bytes(const char *s, uint8_t *out, int max)
{
    int n = 0;

    while (s[0] && s[1] && (n < max)) {
        unsigned int v;
        if (sscanf(s, "%2x", &v) != 1)
            return -1;
        out[n++] = v;
        s += 2;
    }
    return s[0] ? -1 : n;
}

/* ---- Text screen, via the BIOS data area ---- */

typedef struct {
    int      mode;
    int      cols;
    int      rows;
    int      cur_row;
    int      cur_col;
    uint32_t base;
} text_info_t;

/* Read guest memory for a client without charging the emulated CPU for it.
   Device handlers bill the CPU for each access: VGA charges its wait states
   (svga_read_common subtracts the card's read_b timing from cycles). wait text
   reads the whole text screen after every quantum, 2000 reads per emulated
   millisecond, which on a 33 MHz 386 used up the cycles of the next quantum,
   so the guest never ran while the wait went on. */
static uint8_t
peek_phys(uint32_t addr)
{
    int     saved = cycles;
    uint8_t val   = mem_readb_phys(addr);

    cycles = saved;
    return val;
}

/* memr and memw's views: the mem_view_*() ones, and linear, the processor's
   view through its page tables. */
#define VIEW_LINEAR -1

/* The words after memr's or memw's first two: a view and an access width
   (1, 2 or 4), in either order. Returns 0 on a word that is neither. */
static int
mem_options(int argc, char **argv, int *view, int *width)
{
    static const struct {
        const char *name;
        int         view;
    } views[] = {
        { "bus", MEM_VIEW_BUS },
        { "cpu", MEM_VIEW_CPU },
        { "normal", MEM_VIEW_CPU_NORMAL },
        { "smm", MEM_VIEW_CPU_SMM },
        { "linear", VIEW_LINEAR },
    };

    *view  = MEM_VIEW_BUS;
    *width = 1;
    for (int i = 3; i < argc; i++) {
        int known = 0;

        if (!strcmp(argv[i], "1") || !strcmp(argv[i], "2") || !strcmp(argv[i], "4")) {
            *width = atoi(argv[i]);
            known  = 1;
        }
        for (size_t j = 0; !known && (j < (sizeof(views) / sizeof(views[0]))); j++) {
            if (!strcmp(argv[i], views[j].name)) {
                *view = views[j].view;
                known = 1;
            }
        }
        if (!known)
            return 0;
    }
    return 1;
}

/* One access of width bytes for a client, not charged to the emulated CPU
   (see peek_phys). A linear address is translated as the processor would,
   but with supervisor rights, so a debugger reaches user and read-only pages
   alike. Returns 0 if a linear address has no page. */
static int
mem_access(int view, uint32_t addr, int width, int write, uint32_t *val)
{
    int saved = cycles;

    if (view == VIEW_LINEAR) {
        if (((addr & 0xfff) + width) > 0x1000) {
            /* Across a page boundary: byte by byte, each through its page. */
            uint32_t v = 0;

            for (int i = 0; i < width; i++) {
                uint32_t b = (*val >> (i << 3)) & 0xff;

                if (!mem_access(view, addr + i, 1, write, &b))
                    return 0;
                v |= b << (i << 3);
            }
            if (!write)
                *val = v;
            return 1;
        }
        if (cr0 >> 31) {
            int      saved_override = cpl_override;
            uint64_t pa;

            cpl_override = 1;
            pa           = mmutranslate_noabrt(addr, write);
            cpl_override = saved_override;
            if (pa > 0xffffffffULL)
                return 0;
            addr = (uint32_t) pa;
        }
        addr &= rammask;
        view = MEM_VIEW_CPU;
    }

    if (write)
        mem_view_write(view, addr, *val, width);
    else
        *val = mem_view_read(view, addr, width);
    cycles = saved;
    return 1;
}

#define SCREEN_COLS 132
#define SCREEN_ROWS 60

/* The text screen, read by text_screen(). On PC-98 machines mode is -1, and
   the characters are Shift JIS (see pc98_video_text_screen()). */
static uint8_t screen_chars[SCREEN_ROWS][SCREEN_COLS];
static uint8_t screen_attrs[SCREEN_ROWS][SCREEN_COLS];

static int
is_pc98(void)
{
    return IS_ARCH(machine, MACHINE_PC98);
}

/* Read the text screen into screen_chars and screen_attrs. Returns 0 if
   the display is not in a text mode. */
static int
text_screen(text_info_t *ti)
{
    uint32_t base;
    int      page;
    int      svga_base = 0;

    if (is_pc98()) {
        ti->mode = -1;
        ti->base = 0xa0000;
        return pc98_video_text_screen(&screen_chars[0][0], &screen_attrs[0][0], SCREEN_COLS, SCREEN_ROWS,
                                      &ti->cols, &ti->rows, &ti->cur_row, &ti->cur_col);
    }

    /* The BIOS's mode number says text only for modes 0-3 and 7: a VESA
       text mode (132x25, 80x60, ...) has a number of the video BIOS's own.
       An SVGA tells from its registers instead. Mode 7 stays at B0000h,
       as it may be an MDA next to the SVGA. */
    ti->mode = peek_phys(0x449) & 0x7f;
    if (ti->mode == 7)
        base = 0xb0000;
    else {
        switch (svga_text_mode(&base)) {
            case 0:
                return 0;
            case 1:
                svga_base = 1;
                break;
            default:
                if (ti->mode > 3)
                    return 0;
                base = 0xb8000;
                break;
        }
    }
    ti->cols = peek_phys(0x44a) | (peek_phys(0x44b) << 8);
    ti->rows = peek_phys(0x484) + 1;
    if ((ti->cols < 40) || (ti->cols > SCREEN_COLS))
        ti->cols = 80;
    if ((ti->rows < 25) || (ti->rows > SCREEN_ROWS))
        ti->rows = 25;
    page        = peek_phys(0x462) & 7;
    ti->cur_col = peek_phys(0x450 + (page * 2));
    ti->cur_row = peek_phys(0x451 + (page * 2));
    /* An SVGA's base already holds its start address (svga_text_mode()); for
       the others, the BIOS's page offset. */
    if (!svga_base)
        base += peek_phys(0x44e) | (peek_phys(0x44f) << 8);
    ti->base    = base;
    for (int r = 0; r < ti->rows; r++) {
        for (int c = 0; c < ti->cols; c++) {
            screen_chars[r][c] = peek_phys(ti->base + (((r * ti->cols) + c) * 2));
            screen_attrs[r][c] = peek_phys(ti->base + (((r * ti->cols) + c) * 2) + 1);
        }
    }
    return 1;
}

static int
text_contains(const char *needle)
{
    text_info_t ti;
    size_t      nlen = strlen(needle);

    if (!text_screen(&ti))
        return 0;
    /* Matches within a single row only. */
    for (int r = 0; r < ti.rows; r++) {
        for (size_t c = 0; (c + nlen) <= (size_t) ti.cols; c++) {
            if (!memcmp(&screen_chars[r][c], needle, nlen))
                return 1;
        }
    }
    return 0;
}

static void
cmd_text(void)
{
    text_info_t ti;

    if (!text_screen(&ti)) {
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":false,\"error\":\"not a text mode\",\"mode\":%d}", ti.mode);
        return;
    }
    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"mode\":%d,\"cols\":%d,\"rows\":%d,\"cursor\":[%d,%d],",
              ti.mode, ti.cols, ti.rows, ti.cur_row, ti.cur_col);
    if (is_pc98())
        sb_printf(&resp, "\"charset\":\"shift_jis\",");
    sb_printf(&resp, "\"chars\":[");
    for (int r = 0; r < ti.rows; r++) {
        sb_printf(&resp, r ? ",\"" : "\"");
        sb_hex(&resp, screen_chars[r], ti.cols);
        sb_printf(&resp, "\"");
    }
    sb_printf(&resp, "],\"attrs\":[");
    for (int r = 0; r < ti.rows; r++) {
        sb_printf(&resp, r ? ",\"" : "\"");
        sb_hex(&resp, screen_attrs[r], ti.cols);
        sb_printf(&resp, "\"");
    }
    sb_printf(&resp, "]}");
}

/* timing: the primary SVGA card's effective dot clock, horizontal and
   vertical totals, and resulting line and frame rates, all from the model's
   svga_t state. A raw selected DCLK is not generic: each card family selects
   and divides its clock differently in recalctimings_ex. */
static void
cmd_timing(void)
{
    svga_t    *svga = svga_get_pri();
    ibm8514_t *dev;
    xga_t     *xga;
    double     dot_clock, line_ticks, line_khz, frame_hz;

    if (svga == NULL) {
        respond_error("no SVGA card on the primary monitor");
        return;
    }

    dev = (ibm8514_t *) svga->dev8514;
    xga = (xga_t *) svga->xga;
    /* Match the display poll selection: an explicit VGA override wins, then a
       passthrough 8514/A, then XGA. An 8514/A with its own output leaves the
       primary VGA display, and therefore this readout, alone. */
    if (!svga->override && ibm8514_active && (dev != NULL) && dev->on && (dev->output == NULL)) {
        respond_error("VGA timing is unavailable while the 8514/A display is active");
        return;
    }
    if (!svga->override && xga_active && (xga != NULL) && xga->on) {
        respond_error("VGA timing is unavailable while the XGA display is active");
        return;
    }

    /* svga->clock is cpuclock * 2^32 / effective dot clock, so the dot clock
       in Hz is the reverse. The display and blanking intervals are in the same
       32.32 TSC units and are the line period the emulator actually uses. */
    dot_clock  = (svga->clock > 0.0) ? (cpuclock * (double) (1ULL << 32)) / svga->clock : 0.0;
    line_ticks = (double) svga->dispontime + (double) svga->dispofftime;
    line_khz   = (line_ticks > 0.0) ? (cpuclock * (double) (1ULL << 32)) / line_ticks / 1000.0 : 0.0;
    frame_hz   = ((svga->vtotal > 0) && (line_khz > 0.0)) ? line_khz * 1000.0 / svga->vtotal : 0.0;

    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"clock_hz\":%.3f,\"line_khz\":%.3f,\"frame_hz\":%.3f,"
                     "\"bpp\":%u,\"lowres\":%u,\"interlace\":%u,\"rowcount\":%u,\"char_width\":%d,\"dots_per_clock\":%d,"
                     "\"htotal\":%d,\"hdisp\":%d,\"hblankstart\":%d,\"hblankend\":%d,"
                     "\"vtotal\":%d,\"dispend\":%d,\"vdisp\":%d,\"vsyncstart\":%d,\"vblankstart\":%d,\"vblankend\":%d,\"split\":%d,"
                     "\"rowoffset\":%d}",
              dot_clock, line_khz, frame_hz,
              svga->bpp, svga->lowres, svga->interlace, svga->rowcount, svga->char_width, svga->dots_per_clock,
              svga->htotal, svga->hdisp, svga->hblankstart, svga->hblankend,
              svga->vtotal, svga->dispend, svga->vdisp, svga->vsyncstart, svga->vblankstart, svga->vblankend,
              svga->split, svga->rowoffset);
}

/* ---- Serial ports (CPU thread) ---- */

static serial_port_state_t *
serial_state(int port)
{
    return ((port >= 1) && (port <= SERIAL_MAX)) ? serial_ports[port - 1] : NULL;
}

void
automation_serial_attach(int port, int attached)
{
    serial_port_state_t *s;

    if ((port < 1) || (port > SERIAL_MAX))
        return;
    s = serial_ports[port - 1];
    if (!s) {
        if (!attached)
            return;
        s        = (serial_port_state_t *) calloc(1, sizeof(serial_port_state_t));
        s->lines = CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_DCD;
        serial_ports[port - 1] = s;
    }
    s->attached = attached;
}

void
automation_serial_out(int port, uint8_t val)
{
    serial_port_state_t *s = serial_state(port);

    if (!s)
        return;
    s->out[s->out_pos & (SERIAL_OUT_MAX - 1)] = val;
    s->out_pos++;
    s->out_last_ms = emu_ms;
}

int
automation_serial_in(int port, uint8_t *val, double byte_us)
{
    serial_port_state_t *s = serial_state(port);

    if (!s || !s->in_count)
        return 0;
    if (byte_us > 0.0) {
        /* TIMER_USEC is CPU cycles per microsecond, in 32.32 fixed point. A
           timestamp that went backwards (the guest wrote the TSC) restarts. */
        uint64_t gap = (uint64_t) (byte_us * ((double) TIMER_USEC / 4294967296.0));
        if ((tsc >= s->in_tsc) && ((tsc - s->in_tsc) < gap))
            return 0;
        s->in_tsc = tsc;
    }
    *val       = s->in[s->in_head];
    s->in_head = (s->in_head + 1) % SERIAL_IN_MAX;
    s->in_count--;
    s->in_pos++;
    return 1;
}

uint32_t
automation_serial_lines(int port)
{
    serial_port_state_t *s = serial_state(port);

    return s ? s->lines : 0;
}

void
automation_serial_control(int port, uint32_t control)
{
    serial_port_state_t *s = serial_state(port);

    if (s)
        s->control = control;
}

static uint64_t
serial_oldest(const serial_port_state_t *s)
{
    return (s->out_pos > SERIAL_OUT_MAX) ? (s->out_pos - SERIAL_OUT_MAX) : 0;
}

/* The port named in a request, or NULL after replying with an error. */
static serial_port_state_t *
serial_arg(const char *arg, int *port)
{
    serial_port_state_t *s;
    char                 msg[64];

    *port = atoi(arg);
    s     = serial_state(*port);
    if (!s) {
        snprintf(msg, sizeof(msg), "COM%d has no automation backend", *port);
        respond_error(msg);
    }
    return s;
}

/* Search what the guest sent, from wait_scan on, for wait_text. */
static int
serial_contains(void)
{
    serial_port_state_t *s    = serial_state(wait_port);
    size_t               nlen = strlen(wait_text);
    uint64_t             p;

    if (!s)
        return 0;
    if (wait_scan < serial_oldest(s))
        wait_scan = serial_oldest(s);
    for (p = wait_scan; (p + nlen) <= s->out_pos; p++) {
        size_t i;
        for (i = 0; i < nlen; i++) {
            if (s->out[(p + i) & (SERIAL_OUT_MAX - 1)] != (uint8_t) wait_text[i])
                break;
        }
        if (i == nlen) {
            wait_found = p;
            return 1;
        }
    }
    /* A match could still start in the last nlen - 1 bytes. */
    wait_scan = p;
    return 0;
}

static void
sb_serial_lines(strbuf_t *sb, const serial_port_state_t *s)
{
    sb_printf(sb, ",\"dtr\":%d,\"rts\":%d,\"break\":%d,\"cts\":%d,\"dsr\":%d,\"dcd\":%d,\"ri\":%d",
              !!(s->control & CHAR_COM_DTR), !!(s->control & CHAR_COM_RTS), !!(s->control & CHAR_COM_BREAK),
              !!(s->lines & CHAR_COM_CTS), !!(s->lines & CHAR_COM_DSR), !!(s->lines & CHAR_COM_DCD),
              !!(s->lines & CHAR_COM_RI));
}

/* serial read <port> [<from> [<max>]]: what the guest sent from position
   <from> on (default: the oldest byte still kept). */
static void
cmd_serial_read(int argc, char **argv)
{
    serial_port_state_t *s;
    int                  port;
    uint64_t             from, lost = 0, oldest;
    uint64_t             max = SERIAL_OUT_MAX;
    uint8_t             *buf;
    int                  n;

    if (!(s = serial_arg(argv[2], &port)))
        return;
    from = (argc >= 4) ? strtoull(argv[3], NULL, 0) : 0;
    if (argc >= 5) {
        max = strtoull(argv[4], NULL, 0);
        if (!max || (max > SERIAL_OUT_MAX)) {
            respond_error("max out of range");
            return;
        }
    }
    oldest = serial_oldest(s);
    if (from < oldest) {
        lost = oldest - from;
        from = oldest;
    }
    if (from > s->out_pos)
        from = s->out_pos;
    n   = (int) (((s->out_pos - from) < max) ? (s->out_pos - from) : max);
    buf = malloc(n ? n : 1);
    for (int i = 0; i < n; i++)
        buf[i] = s->out[(from + i) & (SERIAL_OUT_MAX - 1)];
    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"port\":%d,\"attached\":%s,\"from\":%llu,\"next\":%llu,\"pos\":%llu,\"lost\":%llu,"
                     "\"last_ms\":%llu,\"pending\":%d,\"taken\":%llu,\"ms\":%llu",
              port, s->attached ? "true" : "false", (unsigned long long) from, (unsigned long long) (from + n),
              (unsigned long long) s->out_pos, (unsigned long long) lost, (unsigned long long) s->out_last_ms,
              s->in_count, (unsigned long long) s->in_pos, (unsigned long long) emu_ms);
    sb_serial_lines(&resp, s);
    sb_printf(&resp, ",\"data\":\"");
    sb_hex(&resp, buf, n);
    sb_printf(&resp, "\"}");
    free(buf);
}

/* serial write <port> <hex>: bytes for the guest, delivered at the rate
   the guest's UART is set to as emulated time passes. */
static void
cmd_serial_write(char **argv)
{
    serial_port_state_t *s;
    int                  port, len;
    uint8_t             *buf;

    if (!(s = serial_arg(argv[2], &port)))
        return;
    buf = malloc(strlen(argv[3]) / 2 + 1);
    len = parse_hex_bytes(argv[3], buf, strlen(argv[3]) / 2 + 1);
    if (len <= 0)
        respond_error("bad hex bytes");
    else if ((s->in_count + len) > SERIAL_IN_MAX)
        respond_error("input queue full");
    else {
        for (int i = 0; i < len; i++)
            s->in[(s->in_head + s->in_count + i) % SERIAL_IN_MAX] = buf[i];
        s->in_count += len;
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"port\":%d,\"queued\":%d,\"pending\":%d,\"ms\":%llu}",
                  port, len, s->in_count, (unsigned long long) emu_ms);
    }
    free(buf);
}

/* serial lines <port> <cts> <dsr> <dcd> <ri>: the modem status lines the
   guest sees, each 0 or 1. */
static void
cmd_serial_lines(char **argv)
{
    serial_port_state_t *s;
    int                  port;

    if (!(s = serial_arg(argv[2], &port)))
        return;
    s->lines = (atoi(argv[3]) ? CHAR_COM_CTS : 0) | (atoi(argv[4]) ? CHAR_COM_DSR : 0) |
               (atoi(argv[5]) ? CHAR_COM_DCD : 0) | (atoi(argv[6]) ? CHAR_COM_RI : 0);
    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"port\":%d,\"ms\":%llu", port, (unsigned long long) emu_ms);
    sb_serial_lines(&resp, s);
    sb_printf(&resp, "}");
}

/* ---- Machine information ---- */

/* One value of `info`, or one item of a list in it. */
static void
info_version(strbuf_t *sb)
{
    sb_json_string(sb, EMU_VERSION_FULL);
}

static void
info_machine(strbuf_t *sb)
{
    sb_json_string(sb, machine_get_internal_name());
}

static void
info_machine_name(strbuf_t *sb)
{
    sb_json_string(sb, machine_getname(machine));
}

static void
info_cpu_family(strbuf_t *sb)
{
    sb_json_string(sb, cpu_f->name);
}

static void
info_cpu(strbuf_t *sb)
{
    sb_json_string(sb, cpu_s->name);
}

static void
info_video(strbuf_t *sb)
{
    sb_json_string(sb, video_get_internal_name(gfxcard[0]));
}

static void
info_sound(strbuf_t *sb)
{
    sb_json_string(sb, sound_card_get_internal_name(sound_card_current[0]));
}

static void
info_power_button(strbuf_t *sb)
{
    static const char *buttons[] = {
        [POWER_BUTTON_ACPI]                = "\"acpi\"",
        [POWER_BUTTON_CONVERTIBLE_SUSPEND] = "\"suspend\"",
    };
    const int button = machine_power_button_type();
    sb_printf(sb, "%s", (button >= 0) ? buttons[button] : "null");
}

#define INFO_NUMBER(name, value)                                    \
    static void info_##name(strbuf_t *sb)                           \
    {                                                               \
        sb_printf(sb, "%lld", (long long) (value));                 \
    }
#define INFO_BOOL(name, value)                                      \
    static void info_##name(strbuf_t *sb)                           \
    {                                                               \
        sb_printf(sb, "%s", (value) ? "true" : "false");            \
    }

INFO_NUMBER(protocol, AUTOMATION_PROTOCOL)
INFO_NUMBER(cpu_hz, cpu_s->rspeed)
INFO_NUMBER(mem_kb, mem_size)
#ifdef USE_GDBSTUB
INFO_NUMBER(gdbstub_port, gdbstub_port)
#endif
INFO_NUMBER(hard_resets, hard_resets)
INFO_NUMBER(soft_resets, soft_resets)
INFO_NUMBER(last_reset_ms, last_reset_ms)
INFO_NUMBER(speed_percent, runctl_speed())
INFO_NUMBER(ms, emu_ms)
INFO_NUMBER(frames, frame_count)
INFO_BOOL(held, is_held())
INFO_BOOL(paused, dopause)
INFO_NUMBER(w, frame_w)
INFO_NUMBER(h, frame_h)

static int
info_has_hdd(int i)
{
    return hdd[i].bus_type != HDD_BUS_DISABLED;
}

static void
info_hdd(strbuf_t *sb, int i)
{
    sb_printf(sb, "{\"index\":%d,\"file\":", i);
    sb_json_string(sb, hdd[i].fn);
    sb_printf(sb, ",\"cylinders\":%u,\"heads\":%u,\"sectors\":%u}", hdd[i].tracks, hdd[i].hpc, hdd[i].spt);
}

static void
info_drive(strbuf_t *sb, int i, const char *image_path)
{
    sb_printf(sb, "{\"drive\":%d,\"file\":", i);
    sb_json_string(sb, image_path);
    sb_printf(sb, "}");
}

static int
info_has_floppy(int i)
{
    return drives[i].image_path[0] != '\0';
}

static void
info_floppy(strbuf_t *sb, int i)
{
    info_drive(sb, i, drives[i].image_path);
}

static int
info_has_cdrom(int i)
{
    return (cdrom[i].bus_type != CDROM_BUS_DISABLED) && cdrom[i].image_path[0];
}

static void
info_cdrom(strbuf_t *sb, int i)
{
    info_drive(sb, i, cdrom[i].image_path);
}

static int
info_has_rdisk(int i)
{
    return (rdisk_drives[i].bus_type != RDISK_BUS_DISABLED) && rdisk_drives[i].image_path[0];
}

static void
info_rdisk(strbuf_t *sb, int i)
{
    info_drive(sb, i, rdisk_drives[i].image_path);
}

static int
info_has_mo(int i)
{
    return (mo_drives[i].bus_type != MO_BUS_DISABLED) && mo_drives[i].image_path[0];
}

static void
info_mo(strbuf_t *sb, int i)
{
    info_drive(sb, i, mo_drives[i].image_path);
}

static int
info_has_tape(int i)
{
    return (tape_drives[i].bus_type != TAPE_BUS_DISABLED) && tape_drives[i].image_path[0];
}

static void
info_tape(strbuf_t *sb, int i)
{
    info_drive(sb, i, tape_drives[i].image_path);
}

static void
info_removable_kind(strbuf_t *sb, const char *kind)
{
    /* sb always has the { of the object, or a kind before this one. */
    sb_printf(sb, "%s\"%s\":{", (sb->buf[sb->len - 1] == '{') ? "" : ",", kind);
}

static void
info_removable_type(strbuf_t *sb, int i, const char *vendor, const char *type)
{
    char name[64];

    snprintf(name, sizeof(name), "%s%s%s", vendor, vendor[0] ? " " : "", type);
    sb_printf(sb, "%s\"%d\":", (sb->buf[sb->len - 1] == '{') ? "" : ",", i);
    sb_json_string(sb, name);
}

/* The type of each drive that `fdd`, `cd`, `rdisk`, `mo` and `tape` can use,
   with a disk or tape in it or not. Removable disk, M.O. and tape drives have
   no internal names. */
static void
info_removable_drives(strbuf_t *sb)
{
    sb_printf(sb, "{");
    info_removable_kind(sb, "floppy");
    for (int i = 0; i < FDD_NUM; i++) {
        if (fdd_get_type(&drives[i]) != 0)
            info_removable_type(sb, i, "", fdd_get_internal_name(fdd_get_type(&drives[i])));
    }
    sb_printf(sb, "}");
    info_removable_kind(sb, "cdrom");
    for (int i = 0; i < CDROM_NUM; i++) {
        if (cdrom[i].bus_type != CDROM_BUS_DISABLED)
            info_removable_type(sb, i, "", cdrom_get_internal_name(cdrom[i].type));
    }
    sb_printf(sb, "}");
    info_removable_kind(sb, "rdisk");
    for (int i = 0; i < RDISK_NUM; i++) {
        if (rdisk_drives[i].bus_type != RDISK_BUS_DISABLED)
            info_removable_type(sb, i, rdisk_drive_types[rdisk_drives[i].type].vendor, rdisk_drive_types[rdisk_drives[i].type].model);
    }
    sb_printf(sb, "}");
    info_removable_kind(sb, "mo");
    for (int i = 0; i < MO_NUM; i++) {
        if (mo_drives[i].bus_type != MO_BUS_DISABLED)
            info_removable_type(sb, i, mo_drive_types[mo_drives[i].type].vendor, mo_drive_types[mo_drives[i].type].model);
    }
    sb_printf(sb, "}");
    info_removable_kind(sb, "tape");
    for (int i = 0; i < TAPE_NUM; i++) {
        if (tape_drives[i].bus_type != TAPE_BUS_DISABLED)
            info_removable_type(sb, i, tape_drive_types[tape_drives[i].type].vendor, tape_drive_types[tape_drives[i].type].model);
    }
    sb_printf(sb, "}}");
}

static int
info_has_pccard(int i)
{
    return pcmcia_slots_active() && (i < pcmcia_socket_count());
}

static void
info_pccard(strbuf_t *sb, int i)
{
    const int type = pcmcia_card_type[i];

    sb_printf(sb, "{\"socket\":\"%c\",\"card\":", 'a' + i);
    sb_json_string(sb, (type > 0) ? pcmcia_card_get_internal_name(type) : "none");
    /* While one card is changed for another, the socket is empty for a time. */
    sb_printf(sb, ",\"inserted\":%s", pcmcia_socket_card_name(i) ? "true" : "false");
    if (pcmcia_card_is_cf(type)) {
        char image[MAX_IMAGE_PATH_LEN];
        pcmcia_cf_get_image(i, image, sizeof(image), NULL);
        sb_printf(sb, ",\"file\":");
        sb_json_string(sb, image);
    }
    sb_printf(sb, "}");
}

static int
info_has_net(int i)
{
    return network_dev_available(i);
}

static void
info_net(strbuf_t *sb, int i)
{
    const uint8_t *mac = network_get_mac(i);

    sb_printf(sb, "{\"card\":%d,\"model\":", i);
    sb_json_string(sb, network_card_get_internal_name(net_cards_conf[i].device_num));
    if (mac != NULL)
        sb_printf(sb, ",\"mac\":\"%02x:%02x:%02x:%02x:%02x:%02x\"", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    else
        sb_printf(sb, ",\"mac\":null");
    sb_printf(sb, ",\"type\":\"%s\"", network_type_get_internal_name(net_cards_conf[i].net_type));
    sb_printf(sb, ",\"connected\":%s}", network_is_connected(i) ? "true" : "false");
}

static int
info_has_serial(int i)
{
    return com_ports[i].enabled;
}

static void
info_serial(strbuf_t *sb, int i)
{
    const serial_port_state_t *s = serial_ports[i];

    sb_printf(sb, "{\"port\":%d,\"device\":", i + 1);
    sb_json_string(sb, com_ports[i].device ? char_get_device(com_ports[i].device)->internal_name : "none");
    if (com_ports[i].char_port.attached)
        sb_printf(sb, ",\"baud\":%u,\"data_bits\":%u,\"parity\":%u,\"stop_bits\":%u",
                  com_ports[i].char_port.com.baud, com_ports[i].char_port.com.data_bits,
                  com_ports[i].char_port.com.parity, com_ports[i].char_port.com.stop_bits);
    if (s) {
        sb_printf(sb, ",\"pos\":%llu,\"oldest\":%llu,\"last_ms\":%llu,\"pending\":%d",
                  (unsigned long long) s->out_pos, (unsigned long long) serial_oldest(s),
                  (unsigned long long) s->out_last_ms, s->in_count);
        sb_serial_lines(sb, s);
    }
    sb_printf(sb, "}");
}

/* What `info` tells, in the order of its reply. A part is a single value, or
   a list with an item for each i below max that has() finds. */
typedef struct info_part_t {
    const char *name;
    void      (*value)(strbuf_t *sb);
    int         max;
    int       (*has)(int i);
    void      (*item)(strbuf_t *sb, int i);
} info_part_t;

#define INFO_VALUE(name)     { #name, info_##name, 0, NULL, NULL }
#define INFO_LIST(name, max) { #name, NULL, max, info_has_##name, info_##name }

static const info_part_t info_parts[] = {
    INFO_VALUE(protocol),
    INFO_VALUE(version),
    INFO_VALUE(machine),
    INFO_VALUE(machine_name),
    INFO_VALUE(cpu_family),
    INFO_VALUE(cpu),
    INFO_VALUE(cpu_hz),
    INFO_VALUE(mem_kb),
    INFO_VALUE(video),
    INFO_VALUE(sound),
    INFO_VALUE(power_button),
    INFO_LIST(hdd, HDD_NUM),
    INFO_VALUE(removable_drives),
    INFO_LIST(floppy, FDD_NUM),
    INFO_LIST(cdrom, CDROM_NUM),
    INFO_LIST(rdisk, RDISK_NUM),
    INFO_LIST(mo, MO_NUM),
    INFO_LIST(tape, TAPE_NUM),
    INFO_LIST(pccard, PCMCIA_SOCKETS),
    INFO_LIST(net, NET_CARD_MAX),
    INFO_LIST(serial, SERIAL_MAX),
#ifdef USE_GDBSTUB
    INFO_VALUE(gdbstub_port),
#endif
    INFO_VALUE(hard_resets),
    INFO_VALUE(soft_resets),
    INFO_VALUE(last_reset_ms),
    INFO_VALUE(speed_percent),
    INFO_VALUE(ms),
    INFO_VALUE(frames),
    INFO_VALUE(held),
    INFO_VALUE(paused),
    INFO_VALUE(w),
    INFO_VALUE(h),
};

#define INFO_PARTS (sizeof(info_parts) / sizeof(info_parts[0]))

static void
info_part(strbuf_t *sb, const info_part_t *part)
{
    int first = 1;

    if (part->value) {
        part->value(sb);
        return;
    }

    sb_printf(sb, "[");
    for (int i = 0; i < part->max; i++) {
        if (!part->has(i))
            continue;
        if (!first)
            sb_printf(sb, ",");
        part->item(sb, i);
        first = 0;
    }
    sb_printf(sb, "]");
}

/* One field of an item of a list, or of a single value (i is not used then);
   0 if it has no such field. */
static int
info_field(strbuf_t *sb, const info_part_t *part, int i, const char *field)
{
    strbuf_t     item  = { 0 };
    cJSON       *json;
    const cJSON *value;
    char        *text  = NULL;

    if (part->value)
        part->value(&item);
    else
        part->item(&item, i);
    json  = cJSON_ParseWithLength(item.buf, item.len);
    value = cJSON_GetObjectItemCaseSensitive(json, field);
    if (value)
        text = cJSON_PrintUnformatted(value);
    if (text)
        sb_printf(sb, "%s", text);

    const int found = (text != NULL);
    cJSON_free(text);
    cJSON_Delete(json);
    free(item.buf);
    return found;
}

static void
cmd_info(void)
{
    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true");
    for (size_t i = 0; i < INFO_PARTS; i++) {
        sb_printf(&resp, ",\"%s\":", info_parts[i].name);
        info_part(&resp, &info_parts[i]);
    }
    sb_printf(&resp, "}");
}

/* info <part>, info <part>.<field>, info <list>[<n>] or
   info <list>[<n>].<field>: only collects what was asked for. */
static void
cmd_info_part(const char *path)
{
    const info_part_t *part = NULL;
    const size_t       len  = strcspn(path, "[.");
    const char        *p    = path + len;
    char               msg[512];
    char              *end;
    long               n;
    int                count = 0;
    int                i;

    for (size_t k = 0; k < INFO_PARTS; k++) {
        if ((strlen(info_parts[k].name) == len) && !strncmp(info_parts[k].name, path, len))
            part = &info_parts[k];
    }
    if (part == NULL) {
        size_t used = snprintf(msg, sizeof(msg), "unknown part, use one of:");
        for (size_t k = 0; (k < INFO_PARTS) && (used < sizeof(msg)); k++)
            used += snprintf(msg + used, sizeof(msg) - used, "%s %s", k ? "," : "", info_parts[k].name);
        respond_error(msg);
        return;
    }

    if (*p == '\0') {
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"value\":");
        info_part(&resp, part);
        sb_printf(&resp, "}");
        return;
    }

    if (part->value && (p[0] == '.') && (p[1] != '\0')) {
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"value\":");
        if (info_field(&resp, part, 0, p + 1))
            sb_printf(&resp, "}");
        else {
            snprintf(msg, sizeof(msg), "no such field in %s", part->name);
            respond_error(msg);
        }
        return;
    }

    /* [<n>], then the end or .<field> */
    n = strtol(p + 1, &end, 10);
    if (part->value || (p[0] != '[') || (p[1] < '0') || (p[1] > '9') || (end[0] != ']') ||
        ((end[1] != '\0') && ((end[1] != '.') || (end[2] == '\0')))) {
        respond_error("usage: info [<part> | <part>.<field> | <list>[<n>] | <list>[<n>].<field>]");
        return;
    }

    for (i = 0; i < part->max; i++) {
        if (part->has(i) && (count++ == n))
            break;
    }
    if (i == part->max) {
        snprintf(msg, sizeof(msg), "%s has %d item%s", part->name, count, (count == 1) ? "" : "s");
        respond_error(msg);
        return;
    }

    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"value\":");
    if (end[1] == '\0')
        part->item(&resp, i);
    else if (!info_field(&resp, part, i, end + 2)) {
        snprintf(msg, sizeof(msg), "no such field in %s[%ld]", part->name, n);
        respond_error(msg);
        return;
    }
    sb_printf(&resp, "}");
}

/* svgaregs: the primary SVGA card's own registers, read straight from its
   svga_t state. Unlike ior, this runs no port handler, so it has no side
   effects (for example, 3DAh does not reset the attribute flip-flop and 3C9h
   does not advance the DAC index). Works for every VGA-compatible card. */
static void
cmd_svgaregs(void)
{
    svga_t *svga = svga_get_pri();

    if (svga == NULL) {
        respond_error("no SVGA card on the primary monitor");
        return;
    }

    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"card\":");
    sb_json_string(&resp, device_get_internal_name(svga->info));
    sb_printf(&resp, ",\"sr\":\"");
    sb_hex(&resp, svga->seqregs, 0x100);
    sb_printf(&resp, "\",\"cr\":\"");
    sb_hex(&resp, svga->crtc, 0x100);
    sb_printf(&resp, "\",\"gr\":\"");
    sb_hex(&resp, svga->gdcreg, 0x100);
    sb_printf(&resp, "\",\"ar\":\"");
    sb_hex(&resp, svga->attrregs, 0x15);
    sb_printf(&resp, "\",\"misc\":{\"miscout\":%u,\"seqaddr\":%u,\"crtcreg\":%u,\"gdcaddr\":%u,"
                     "\"attraddr\":%u,\"attrff\":%u,\"chain4\":%u,\"readmode\":%u,\"writemode\":%u,"
                     "\"writemask\":%u,\"plane_mask\":%u,\"dac_mask\":%u,\"dac_status\":%u,"
                     "\"dac_addr\":%d,\"dac_pos\":%d,\"dac_r\":%d,\"dac_g\":%d,\"dac_b\":%d},"
                     "\"egapal\":\"",
              svga->miscout, svga->seqaddr, svga->crtcreg, svga->gdcaddr,
              svga->attraddr, svga->attrff, svga->chain4, svga->readmode, svga->writemode,
              svga->writemask, svga->plane_mask, svga->dac_mask, svga->dac_status,
              svga->dac_addr, svga->dac_pos, svga->dac_r, svga->dac_g, svga->dac_b);
    sb_hex(&resp, svga->egapal, 0x10);
    sb_printf(&resp, "\",\"pal\":\"");
    for (int i = 0; i < 256; i++) /* the DAC palette as RRGGBB hex */
        sb_printf(&resp, "%02x%02x%02x", svga->vgapal[i].r, svga->vgapal[i].g, svga->vgapal[i].b);
    sb_printf(&resp, "\"}");
}

/* ---- Interrupt trace ---- */

/* Every INT n instruction the guest runs for the vectors asked for (inttrace
   on): its registers in, optionally some bytes behind a pointer, and, once the
   processor is back at the caller's return address with the caller's stack,
   the registers out. Calls a handler passes on with PUSHF, CALL FAR instead of
   an INT instruction are not seen, nor hardware interrupts, INT3 or INTO. */
#define ITR_RING        32768 /* records kept; a power of two */
#define ITR_PENDING     16    /* calls waiting for their return */
#define ITR_READ_MAX    1024  /* records an inttrace read returns by default */
#define ITR_CAPTURE_MAX 128   /* bytes captured behind a pointer */
#define ITR_CAPTURES    4     /* pointers captured */
#define ITR_HEAD        124   /* bytes of a record before what was captured */

#define ITR_WAITING  0
#define ITR_RETURNED 1
#define ITR_GAVE_UP  2 /* not back within the timeout, or crowded out */

typedef struct {
    uint32_t seq;        /* call number, from 0 at inttrace on or clear */
    uint8_t  vector;
    uint8_t  mode;       /* 0 real, 1 V86, 2 protected */
    uint8_t  depth;      /* calls already waiting for their return */
    uint8_t  state;      /* ITR_* */
    uint64_t call_tsc;   /* CPU cycles since inttrace on or clear, at the call */
    uint64_t ret_tsc;    /* and at the return */
    uint32_t ms;         /* emulated ms at the call (low 32 bits) */
    uint32_t ret_ms;
    uint32_t eflags;
    uint32_t ret_eflags;
    uint32_t in[8];      /* EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP */
    uint16_t sin[6];     /* CS, DS, ES, FS, GS, SS */
    uint32_t ret_eip;    /* the caller's return address */
    uint32_t out[7];     /* EAX, EBX, ECX, EDX, ESI, EDI, EBP returned */
    uint16_t sout[2];    /* DS, ES returned */
    uint8_t  captured[ITR_CAPTURES]; /* bytes captured behind each pointer */
} itr_rec_t;

typedef struct {
    uint32_t seq;
    uint32_t ms;
    uint16_t ret_cs;
    uint32_t ret_ip;
    uint32_t int_ip; /* the INT instruction, where a fault in it resumes */
    uint16_t ret_ss;
    uint32_t ret_sp;
    int      ret_sp32;
    int      faulted; /* the INT faulted before its handler was reached */
} itr_wait_t;

extern void cpu_386_flags_rebuild(void);

/* cpu_state.regs index of EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP. */
static const int itr_regs[8] = { 0, 3, 1, 2, 6, 7, 5, 4 };

int                 automation_int_on;
int                 automation_int_pending;
uint8_t             automation_int_traced[32]; /* bitmap of the vectors traced */
static itr_rec_t   *itr_ring;
static uint8_t     *itr_cap;          /* ITR_RING x itr_cap_total bytes captured */
static uint32_t     itr_next;         /* seq of the next call */
static uint32_t     itr_gave_up;      /* calls given up since on or clear */
static uint32_t    *itr_count[256];   /* per traced vector: calls per AH */
static itr_wait_t   itr_wait[ITR_PENDING];
static uint64_t     itr_tsc0;
static uint64_t     itr_tsc_off;        /* elapsed time before the current tsc epoch */
static uint64_t     itr_tsc_last;       /* newest record's time */
static uint32_t     itr_timeout = 1000; /* emulated ms a call may take; 0: no limit */
static int          itr_ncap;         /* pointers captured: segment, register, length */
static x86seg      *itr_cap_seg[ITR_CAPTURES];
static int          itr_cap_reg[ITR_CAPTURES]; /* 0 DX, 1 SI, 2 DI, 3 BP, 4 BX */
static int          itr_cap_len[ITR_CAPTURES];
static int          itr_cap_total;
static char         itr_cap_name[ITR_CAPTURES][8]; /* "ds:dx" */

/* Continue the recorded times from the newest record when the timestamp
   counter may have jumped backwards (a hard reset zeroes it in
   timer_init(); the guest can write it via WRMSR). Same rebase the iolog
   does, for the inttrace's call/return times. */
static void
itr_rebase(void)
{
    itr_tsc_off = itr_tsc_last;
    itr_tsc0    = (uint64_t) tsc;
}

static void
itr_clear(void)
{
    itr_next               = 0;
    itr_gave_up            = 0;
    automation_int_pending = 0;
    itr_tsc_off            = 0;
    itr_tsc_last           = 0;
    itr_tsc0               = (uint64_t) tsc;
    for (int v = 0; v < 256; v++) {
        if (itr_count[v])
            memset(itr_count[v], 0, 256 * sizeof(uint32_t));
    }
}

static itr_rec_t *
itr_rec(uint32_t seq)
{
    return ((itr_next - seq) <= ITR_RING) ? &itr_ring[seq & (ITR_RING - 1)] : NULL;
}

/* Waiting call i (and those above it) won't be followed any further. */
static void
itr_give_up(int i)
{
    for (int k = i; k < automation_int_pending; k++) {
        itr_rec_t *r = itr_rec(itr_wait[k].seq);

        if (r && (r->state == ITR_WAITING)) {
            r->state = ITR_GAVE_UP;
            itr_gave_up++;
        }
    }
    automation_int_pending = i;
}

static uint32_t
itr_reg(int reg, int full)
{
    static const int regs[] = { 2, 6, 7, 5, 3 }; /* EDX, ESI, EDI, EBP, EBX */
    uint32_t         v      = cpu_state.regs[regs[reg]].l;

    return full ? v : (v & 0xffff);
}

void
automation_int_enter(uint8_t vector)
{
    itr_rec_t *r;
    uint32_t   sp;
    int        sp32;
    int        mode = !(msw & 1) ? 0 : ((cpu_state.eflags & VM_FLAG) ? 1 : 2);

    if (!itr_ring)
        return;

    sp32 = (mode == 2) && stack32;
    sp   = sp32 ? ESP : SP;

    /* The same INT again, from the same stack, as a call still waiting. After
       a fault in it whose handler resumed it (a gate not present, a stack page
       not present), it is the same call. Otherwise the caller has left that
       call (a longjmp) and makes a new one. */
    for (int i = automation_int_pending - 1; i >= 0; i--) {
        itr_wait_t *w = &itr_wait[i];

        if ((w->int_ip != cpu_state.oldpc) || (w->ret_cs != CS) || (w->ret_ss != SS) || (w->ret_sp != sp))
            continue;
        if (w->faulted) {
            /* Those above it never came back. */
            itr_give_up(i + 1);
            w->faulted = 0;
            return;
        }
        itr_give_up(i);
        break;
    }

    r = &itr_ring[itr_next & (ITR_RING - 1)];
    memset(r, 0, sizeof(*r));
    cpu_386_flags_rebuild();
    if ((uint64_t) tsc < itr_tsc0)
        itr_rebase();
    r->seq     = itr_next;
    r->vector  = vector;
    r->mode    = mode;
    r->depth   = automation_int_pending;
    r->call_tsc  = itr_tsc_off + ((uint64_t) tsc - itr_tsc0);
    itr_tsc_last = r->call_tsc;
    r->ms      = (uint32_t) emu_ms;
    r->eflags  = (cpu_state.eflags << 16) | cpu_state.flags;
    for (int k = 0; k < 8; k++)
        r->in[k] = cpu_state.regs[itr_regs[k]].l;
    r->sin[0]  = CS;
    r->sin[1]  = DS;
    r->sin[2]  = ES;
    r->sin[3]  = FS;
    r->sin[4]  = GS;
    r->sin[5]  = SS;
    r->ret_eip = cpu_state.pc;
    if (itr_count[vector])
        itr_count[vector][(cpu_state.regs[0].l >> 8) & 0xff]++;

    if (itr_cap_total) {
        uint8_t *cap = &itr_cap[(itr_next & (ITR_RING - 1)) * itr_cap_total];

        for (int c = 0; c < itr_ncap; c++) {
            uint32_t addr = itr_cap_seg[c]->base + itr_reg(itr_cap_reg[c], mode == 2);

            for (r->captured[c] = 0; r->captured[c] < itr_cap_len[c]; r->captured[c]++) {
                uint32_t b;

                if (!mem_access(VIEW_LINEAR, addr + r->captured[c], 1, 0, &b))
                    break;
                cap[r->captured[c]] = b;
            }
            cap += itr_cap_len[c];
        }
    }

    if (automation_int_pending == ITR_PENDING) {
        /* The oldest never came back (the program left by another way). */
        itr_rec_t *old = itr_rec(itr_wait[0].seq);

        if (old && (old->state == ITR_WAITING)) {
            old->state = ITR_GAVE_UP;
            itr_gave_up++;
        }
        memmove(&itr_wait[0], &itr_wait[1], (ITR_PENDING - 1) * sizeof(itr_wait[0]));
        automation_int_pending--;
    }
    itr_wait[automation_int_pending] = (itr_wait_t) { itr_next, (uint32_t) emu_ms, CS, cpu_state.pc, cpu_state.oldpc, SS, sp, sp32, 0 };
    automation_int_pending++;
    itr_next++;
}

/* The INT just entered faulted before its handler was reached. The fault's
   handler may do the call itself and return past the INT (V86 mode with IOPL
   below 3, a gate's DPL below CPL), or resume the INT, which then runs
   again. */
void
automation_int_fault(void)
{
    if (automation_int_pending)
        itr_wait[automation_int_pending - 1].faulted = 1;
}

void
automation_int_check(void)
{
    for (int i = automation_int_pending - 1; i >= 0; i--) {
        itr_wait_t *w = &itr_wait[i];
        itr_rec_t  *r;

        if ((cpu_state.pc != w->ret_ip) || (CS != w->ret_cs) || (SS != w->ret_ss) || ((w->ret_sp32 ? ESP : SP) != w->ret_sp))
            continue;
        if ((r = itr_rec(w->seq))) {
            cpu_386_flags_rebuild();
            if ((uint64_t) tsc < itr_tsc0)
                itr_rebase();
            r->state      = ITR_RETURNED;
            r->ret_tsc    = itr_tsc_off + ((uint64_t) tsc - itr_tsc0);
            itr_tsc_last  = r->ret_tsc;
            r->ret_ms     = (uint32_t) emu_ms;
            r->ret_eflags = (cpu_state.eflags << 16) | cpu_state.flags;
            for (int k = 0; k < 7; k++)
                r->out[k] = cpu_state.regs[itr_regs[k]].l;
            r->sout[0] = DS;
            r->sout[1] = ES;
        }
        /* Those above it never came back. */
        itr_give_up(i + 1);
        automation_int_pending = i;
        return;
    }

    /* Calls that have taken too long: the recompiler stays off while any is
       waiting, so they are not followed for ever. */
    if (itr_timeout && ((uint32_t) emu_ms - itr_wait[0].ms) > itr_timeout) {
        int keep = 0;

        while ((keep < automation_int_pending) && (((uint32_t) emu_ms - itr_wait[keep].ms) > itr_timeout))
            keep++;
        /* Waits are oldest first: give up the old ones, keep the rest. */
        for (int k = 0; k < keep; k++) {
            itr_rec_t *r = itr_rec(itr_wait[k].seq);

            if (r && (r->state == ITR_WAITING)) {
                r->state = ITR_GAVE_UP;
                itr_gave_up++;
            }
        }
        memmove(&itr_wait[0], &itr_wait[keep], (automation_int_pending - keep) * sizeof(itr_wait[0]));
        automation_int_pending -= keep;
    }
}

/* I/O log time base (the log itself lives below, with the iolog command).
   A record's time is iolog_off + (tsc - iolog_tsc0), so the times can
   continue across a discontinuity of the CPU's timestamp counter;
   automation_reset() rebases them on a hard reset. */
static uint64_t iolog_tsc0; /* tsc the current epoch's times are relative to */
static uint64_t iolog_off;  /* elapsed time before the current epoch */
static uint64_t iolog_last; /* elapsed time of the newest record */

/* Continue the recorded times from the newest record when the timestamp
   counter may have jumped backwards: a hard reset zeroes it in timer_init()
   (pc_reset_hard_init() runs that before resetx86() reaches
   automation_reset()), and the guest can write it via WRMSR
   (timer_set_new_tsc()). */
static void
iolog_rebase(void)
{
    iolog_off  = iolog_last;
    iolog_tsc0 = (uint64_t) tsc;
}

void
automation_reset(int hard)
{
    itr_give_up(0);
    if (hard) {
        hard_resets++;
        /* Keep the iolog's and the inttrace's recorded times monotonic
           across the reset: rebase them if the timestamp counter went back
           past their base (timer_init() zeroed it earlier in this reset). A
           chipset reset line leaves tsc running, and then there is nothing
           to rebase. */
        if ((uint64_t) tsc < iolog_tsc0)
            iolog_rebase();
        if ((uint64_t) tsc < itr_tsc0)
            itr_rebase();
    } else
        soft_resets++;
    last_reset_ms = emu_ms;
}

/* ---- Audio ---- */

/* Every block each sound stream hands to the host backend comes here first,
   on whichever thread made it. The streams the sound core polls on emulated
   timers (main, music, wavetable, ym2151) are sample-exact: frame n of a
   recording is at start_ms + n / rate. The CD, floppy, hard disk and MIDI
   synth streams are rendered on their own threads, so their timing is only
   as good as the moment each block arrives. */

static void sb_base64(strbuf_t *sb, const uint8_t *data, size_t len);

#define AUD_RING_SECONDS 30
#define AUD_MAX_SEGS     16

static const char *aud_names[I_MAX] = { "main", "music", "wavetable", "cd", "fdd", "hdd", "ym2151", "midi" };

typedef struct {
    int16_t *ring; /* stereo frames, the last AUD_RING_SECONDS */
    uint32_t ring_frames;
    uint32_t ring_pos;
    uint64_t total;     /* frames received */
    uint64_t ring_base; /* total when the ring was (re)made: nothing older is in it */
    int      rate;
    uint64_t last_ms; /* emu_ms when the last block arrived */

    int      rec;  /* recording this stream */
    int      open; /* a segment is being recorded (to a file, or in memory) */
    FILE    *wav;
    uint32_t skip; /* frames of the next blocks that precede the start */
    uint64_t frames;
    double   first_ms; /* emulated time of the first frame written */
    int      exact;    /* first_ms is sample-exact */
    char     file[32];
    /* A rate change (another MIDI synth, a new sample rate setting) closes
       the file and starts another: each segment has one rate and start. */
    struct {
        char     file[32];
        int      rate;
        uint64_t frames;
        double   start_ms;
        int      exact;
    } segs[AUD_MAX_SEGS];
    int nsegs;
    /* The current (or last) segment in received frames (total), for audio
       pull: position 0 is seg_origin; it ends at seg_end once closed. */
    uint64_t seg_origin;
    uint64_t seg_end;
    int      seg_no;

    uint64_t loud_ms; /* wait silence: time of the last frame above the level */
} aud_t;

static aud_t    aud[I_MAX];
static mutex_t *aud_mutex;
static int16_t *aud_scratch;
static int      aud_scratch_len;
static int      aud_recording;
static uint64_t aud_start_ms;
static char     aud_dir[1024]; /* empty: record in memory only (audio pull) */

static int      aud_wait;       /* CMD_WAIT_SOUND or CMD_WAIT_SILENCE while one runs */
static int      aud_wait_level; /* threshold, in 16-bit sample units */
static uint64_t aud_wait_for;   /* wait silence: ms that must stay below it */
static int      aud_hit = -1;   /* wait sound: the stream that crossed it */
static double   aud_onset_ms;

static int
aud_exact(int src)
{
    return (src == I_NORMAL) || (src == I_MUSIC) || (src == I_WT) || (src == I_YM2151);
}

static void
wav_header(FILE *f, int rate, uint64_t frames)
{
    uint32_t data = (uint32_t) (frames * 4);
    uint8_t  h[44];

    memcpy(h, "RIFF", 4);
    h[4]  = (36 + data) & 0xff;
    h[5]  = ((36 + data) >> 8) & 0xff;
    h[6]  = ((36 + data) >> 16) & 0xff;
    h[7]  = ((36 + data) >> 24) & 0xff;
    memcpy(h + 8, "WAVEfmt ", 8);
    h[16] = 16, h[17] = h[18] = h[19] = 0;
    h[20] = 1, h[21] = 0; /* PCM */
    h[22] = 2, h[23] = 0; /* stereo */
    for (int i = 0; i < 4; i++) {
        h[24 + i] = (rate >> (8 * i)) & 0xff;
        h[28 + i] = ((rate * 4) >> (8 * i)) & 0xff;
        h[40 + i] = (data >> (8 * i)) & 0xff;
    }
    h[32] = 4, h[33] = 0;  /* block align */
    h[34] = 16, h[35] = 0; /* bits */
    memcpy(h + 36, "data", 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
}

/* Close the stream's current file and remember it as a segment. */
static void
aud_close_seg(aud_t *a)
{
    if (!a->open)
        return;
    if (a->wav) {
        wav_header(a->wav, a->rate, a->frames);
        fclose(a->wav);
        a->wav = NULL;
    }
    a->open    = 0;
    a->seg_end = a->seg_origin + a->frames;
    if (a->nsegs < AUD_MAX_SEGS) {
        memcpy(a->segs[a->nsegs].file, a->file, sizeof(a->file));
        a->segs[a->nsegs].rate     = a->rate;
        a->segs[a->nsegs].frames   = a->frames;
        a->segs[a->nsegs].start_ms = a->first_ms;
        a->segs[a->nsegs].exact    = a->exact;
        a->nsegs++;
    }
    a->frames = 0;
}

void
automation_audio(int src, const void *buf, int size)
{
    aud_t *a;
    int    n = size / 2;
    int    rate;
    int    first = -1;
    int    last  = -1;

    if (!enabled || (src < 0) || (src >= I_MAX) || (n <= 0) || !aud_mutex)
        return;
    rate = sound_stream_rate(src);
    if (rate <= 0)
        return;

    thread_wait_mutex(aud_mutex);
    a = &aud[src];
    if (aud_scratch_len < size) {
        aud_scratch     = realloc(aud_scratch, size * sizeof(int16_t));
        aud_scratch_len = size;
    }
    memcpy(aud_scratch, buf, size * sizeof(int16_t));

    if (!a->ring || (a->rate != rate)) {
        if (a->open) {
            aud_close_seg(a);
            a->skip = 0;
        }
        free(a->ring);
        a->rate        = rate;
        a->ring_frames = (uint32_t) rate * AUD_RING_SECONDS;
        a->ring        = calloc(a->ring_frames, 2 * sizeof(int16_t));
        a->ring_pos    = 0;
        a->ring_base   = a->total;
    }
    for (int i = 0; i < n; i++) {
        a->ring[a->ring_pos * 2]     = aud_scratch[i * 2];
        a->ring[a->ring_pos * 2 + 1] = aud_scratch[i * 2 + 1];
        if (++a->ring_pos == a->ring_frames)
            a->ring_pos = 0;
    }
    a->total += n;
    a->last_ms = emu_ms;

    if (a->rec && aud_recording) {
        int from = (a->skip >= (uint32_t) n) ? n : (int) a->skip;

        a->skip -= from;
        if (!a->open && (from < n) && (a->nsegs < AUD_MAX_SEGS)) {
            a->open       = 1;
            a->seg_no     = a->nsegs;
            a->seg_origin = a->total - n + from;
            a->file[0]    = '\0';
            if (aud_dir[0]) {
                char fn[1100];

                if (a->nsegs)
                    snprintf(a->file, sizeof(a->file), "%s-%d.wav", aud_names[src], a->nsegs + 1);
                else
                    snprintf(a->file, sizeof(a->file), "%s.wav", aud_names[src]);
                snprintf(fn, sizeof(fn), "%s/%s", aud_dir, a->file);
                a->wav = plat_fopen(fn, "wb");
                if (a->wav)
                    wav_header(a->wav, rate, 0);
            }
            /* The polled streams' first segment starts exactly at the start;
               otherwise a block covers the time just before it arrived. */
            a->exact    = aud_exact(src) && !a->nsegs;
            a->first_ms = a->exact ? (double) aud_start_ms : (double) emu_ms - (n * 1000.0 / rate);
        }
        if (a->open && (from < n)) {
            if (a->wav)
                fwrite(aud_scratch + from * 2, 2 * sizeof(int16_t), n - from, a->wav);
            a->frames += n - from;
        }
    }

    if (aud_wait) {
        for (int i = 0; i < size; i++) {
            if (abs(aud_scratch[i]) >= aud_wait_level) {
                if (first < 0)
                    first = i / 2;
                last = i / 2;
            }
        }
        /* The block ends at about emu_ms: date frames back from there. */
        if ((aud_wait == CMD_WAIT_SOUND) && (first >= 0) && (aud_hit < 0)) {
            aud_hit      = src;
            aud_onset_ms = (double) emu_ms - ((n - first) * 1000.0 / rate);
        }
        if ((aud_wait == CMD_WAIT_SILENCE) && (last >= 0))
            a->loud_ms = emu_ms - (uint64_t) (((n - 1 - last) * 1000LL) / rate);
    }
    thread_release_mutex(aud_mutex);
}

static double
aud_db(double v)
{
    return (v > 0.0) ? 20.0 * log10(v / 32768.0) : -120.0;
}

static int
aud_level_from_db(double db)
{
    double v = 32768.0 * pow(10.0, db / 20.0);

    return (v < 1.0) ? 1 : ((v > 32767.0) ? 32767 : (int) v);
}

/* Stop recording: finish the WAV headers and describe the segments. */
static void
aud_stop(strbuf_t *sb)
{
    int first = 1;

    thread_wait_mutex(aud_mutex);
    if (sb)
        sb_printf(sb, "{\"ok\":true,\"start_ms\":%llu,\"ms\":%llu,\"streams\":[",
                  (unsigned long long) aud_start_ms, (unsigned long long) emu_ms);
    for (int i = 0; i < I_MAX; i++) {
        aud_t *a = &aud[i];

        aud_close_seg(a);
        for (int k = 0; sb && (k < a->nsegs); k++) {
            sb_printf(sb, "%s{\"name\":\"%s\",\"segment\":%d,\"rate\":%d,\"frames\":%llu,\"start_ms\":%.3f,\"exact\":%s",
                      first ? "" : ",", aud_names[i], k, a->segs[k].rate,
                      (unsigned long long) a->segs[k].frames, a->segs[k].start_ms, a->segs[k].exact ? "true" : "false");
            if (a->segs[k].file[0])
                sb_printf(sb, ",\"file\":\"%s\"", a->segs[k].file);
            if (a->segs[k].exact && (a->nsegs == 1)) {
                /* Frames written plus frames ticked but not yet handed over,
                   against the emulated time elapsed: 0 means no gap. */
                double want = (double) (emu_ms - aud_start_ms) * a->segs[k].rate / 1000.0;
                sb_printf(sb, ",\"drift_frames\":%.1f",
                          (double) (a->segs[k].frames + sound_pending_frames(i)) - want);
            }
            sb_printf(sb, "}");
            first = 0;
        }
        a->nsegs = 0;
        a->rec   = 0;
    }
    aud_recording = 0;
    thread_release_mutex(aud_mutex);
    if (sb)
        sb_printf(sb, "]}");
}

/* audio start <dir> | audio stop | audio level <ms> | audio read <stream> <ms> | audio tone <hz> [<dBFS>] */
static void
handle_audio(int argc, char **argv, char **rest)
{
    if ((argc >= 2) && !strcmp(argv[1], "start")) {
        if (aud_recording) {
            respond_error("already recording audio");
            return;
        }
        /* With a directory, each stream is also written there as WAV files;
           without one, it is kept for audio pull only (a client elsewhere). */
        snprintf(aud_dir, sizeof(aud_dir), "%s", (argc >= 3) ? rest[2] : "");
        thread_wait_mutex(aud_mutex);
        for (int i = 0; i < I_MAX; i++) {
            aud[i].rec    = 1;
            aud[i].frames = 0;
            aud[i].nsegs  = 0;
            aud[i].skip   = (uint32_t) sound_pending_frames(i);
        }
        aud_start_ms  = emu_ms;
        aud_recording = 1;
        thread_release_mutex(aud_mutex);
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"start_ms\":%llu}", (unsigned long long) emu_ms);
    } else if ((argc == 2) && !strcmp(argv[1], "stop")) {
        if (!aud_recording) {
            respond_error("not recording audio");
            return;
        }
        resp.len = 0;
        aud_stop(&resp);
    } else if ((argc == 3) && !strcmp(argv[1], "level")) {
        uint64_t ms    = strtoull(argv[2], NULL, 0);
        int      first = 1;

        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"ms\":%llu,\"streams\":{", (unsigned long long) emu_ms);
        thread_wait_mutex(aud_mutex);
        for (int i = 0; i < I_MAX; i++) {
            aud_t   *a = &aud[i];
            uint64_t n;
            double   peak = 0.0;
            double   sum  = 0.0;

            if (!a->ring || !a->total)
                continue;
            n = (ms * a->rate) / 1000;
            if (n > a->total)
                n = a->total;
            if (n > a->ring_frames)
                n = a->ring_frames;
            for (uint64_t k = 0; k < n; k++) {
                uint32_t f = (a->ring_pos + a->ring_frames - 1 - (uint32_t) k) % a->ring_frames;
                for (int c = 0; c < 2; c++) {
                    double v = abs(a->ring[f * 2 + c]);
                    if (v > peak)
                        peak = v;
                    sum += v * v;
                }
            }
            sb_printf(&resp, "%s\"%s\":{\"peak_db\":%.1f,\"rms_db\":%.1f,\"frames\":%llu,\"rate\":%d,\"last_ms\":%llu}",
                      first ? "" : ",", aud_names[i], aud_db(peak), aud_db(n ? sqrt(sum / (2.0 * n)) : 0.0),
                      (unsigned long long) n, a->rate, (unsigned long long) a->last_ms);
            first = 0;
        }
        thread_release_mutex(aud_mutex);
        sb_printf(&resp, "}}");
    } else if ((argc == 4) && !strcmp(argv[1], "read")) {
        int      src = -1;
        uint64_t ms  = strtoull(argv[3], NULL, 0);

        for (int i = 0; i < I_MAX; i++) {
            if (!strcmp(argv[2], aud_names[i]))
                src = i;
        }
        if (src < 0) {
            respond_error("unknown stream");
            return;
        }
        thread_wait_mutex(aud_mutex);
        aud_t *a = &aud[src];
        if (!a->ring || !a->total) {
            thread_release_mutex(aud_mutex);
            respond_error("no audio from that stream yet");
            return;
        }
        uint64_t n = (ms * a->rate) / 1000;
        if (n > a->total)
            n = a->total;
        if (n > a->ring_frames)
            n = a->ring_frames;
        int16_t *out = malloc(n * 2 * sizeof(int16_t) + 4);
        for (uint64_t k = 0; k < n; k++) {
            uint32_t f = (a->ring_pos + a->ring_frames - (uint32_t) n + (uint32_t) k) % a->ring_frames;
            out[k * 2]     = a->ring[f * 2];
            out[k * 2 + 1] = a->ring[f * 2 + 1];
        }
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"ms\":%llu,\"stream\":\"%s\",\"rate\":%d,\"frames\":%llu,\"end_ms\":%llu,\"data\":\"",
                  (unsigned long long) emu_ms, aud_names[src], a->rate, (unsigned long long) n,
                  (unsigned long long) a->last_ms);
        thread_release_mutex(aud_mutex);
        sb_base64(&resp, (const uint8_t *) out, n * 2 * sizeof(int16_t));
        sb_printf(&resp, "\"}");
        free(out);
    } else if (((argc == 4) || (argc == 5)) && !strcmp(argv[1], "pull")) {
        /* audio pull <stream> <from> [max_frames]: the recording's samples from
           position <from> (frames since its start), up to now or to where it
           stopped. Successive pulls from each reply's next join exactly; lost
           counts frames that left the ring before they were pulled. */
        int      src  = -1;
        uint64_t from = strtoull(argv[3], NULL, 0);
        uint64_t max  = (argc == 5) ? strtoull(argv[4], NULL, 0) : (uint64_t) 1 << 20;

        for (int i = 0; i < I_MAX; i++) {
            if (!strcmp(argv[2], aud_names[i]))
                src = i;
        }
        if (src < 0) {
            respond_error("unknown stream");
            return;
        }
        thread_wait_mutex(aud_mutex);
        aud_t *a = &aud[src];
        if (!a->ring || (!a->open && (a->seg_end == a->seg_origin))) {
            thread_release_mutex(aud_mutex);
            respond_error("nothing recorded from that stream");
            return;
        }
        uint64_t hi     = a->open ? a->total : a->seg_end;
        uint64_t oldest = (a->total > a->ring_frames) ? (a->total - a->ring_frames) : 0;
        uint64_t lo     = a->seg_origin;
        uint64_t at     = a->seg_origin + from;
        uint64_t lost   = 0;

        if (oldest > lo)
            lo = oldest;
        if (a->ring_base > lo)
            lo = a->ring_base;
        if (at < lo) {
            lost = lo - at;
            at   = lo;
        }
        if (at > hi)
            at = hi;
        uint64_t n = hi - at;
        if (n > max)
            n = max;
        int16_t *out = malloc(n * 2 * sizeof(int16_t) + 4);
        for (uint64_t k = 0; k < n; k++) {
            uint32_t f     = (uint32_t) ((a->ring_pos + a->ring_frames - ((a->total - (at + k)) % a->ring_frames)) % a->ring_frames);
            out[k * 2]     = a->ring[f * 2];
            out[k * 2 + 1] = a->ring[f * 2 + 1];
        }
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"ms\":%llu,\"stream\":\"%s\",\"segment\":%d,\"rate\":%d,\"from\":%llu,"
                  "\"frames\":%llu,\"next\":%llu,\"lost\":%llu,\"recording\":%s,\"data\":\"",
                  (unsigned long long) emu_ms, aud_names[src], a->seg_no, a->rate,
                  (unsigned long long) (at - a->seg_origin), (unsigned long long) n,
                  (unsigned long long) (at - a->seg_origin + n), (unsigned long long) lost, a->open ? "true" : "false");
        thread_release_mutex(aud_mutex);
        sb_base64(&resp, (const uint8_t *) out, n * 2 * sizeof(int16_t));
        sb_printf(&resp, "\"}");
        free(out);
    } else if (((argc == 3) || (argc == 4)) && !strcmp(argv[1], "tone")) {
        /* audio tone <hz> [<dBFS>]: a sine (default -6 dBFS) replaces the
           host's input (what cards record); audio tone 0 gives it back. */
        sound_in_set_test_tone(strtod(argv[2], NULL), (argc == 4) ? strtod(argv[3], NULL) : -6.0);
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"ms\":%llu}", (unsigned long long) emu_ms);
    } else
        respond_error("usage: audio start [<dir>] | audio stop | audio level <ms> | audio read <stream> <ms> | "
                      "audio pull <stream> <from> [max_frames] | audio tone <hz> [<dBFS>]");
}

/* wait sound / wait silence: arm the tap, or check it each quantum. */
static void
aud_wait_begin(int which, double db, uint64_t for_ms, uint64_t since_ms)
{
    thread_wait_mutex(aud_mutex);
    aud_wait       = which;
    aud_wait_level = aud_level_from_db(db);
    aud_wait_for   = for_ms;
    aud_hit        = -1;
    for (int i = 0; i < I_MAX; i++)
        aud[i].loud_ms = since_ms;
    thread_release_mutex(aud_mutex);
}

static int
aud_wait_done(void)
{
    int done = 0;

    thread_wait_mutex(aud_mutex);
    if (aud_wait == CMD_WAIT_SOUND) {
        done = (aud_hit >= 0);
        if (done)
            snprintf(timed_extra, sizeof(timed_extra), ",\"stream\":\"%s\",\"onset_ms\":%.1f",
                     aud_names[aud_hit], aud_onset_ms);
    } else {
        uint64_t loud = 0;
        for (int i = 0; i < I_MAX; i++) {
            if (aud[i].loud_ms > loud)
                loud = aud[i].loud_ms;
        }
        done = (emu_ms >= loud + aud_wait_for);
        /* Reported on a timeout too, so a client can go on waiting from there. */
        snprintf(timed_extra, sizeof(timed_extra), ",\"quiet_since_ms\":%llu", (unsigned long long) loud);
    }
    thread_release_mutex(aud_mutex);
    return done;
}

static void
aud_wait_end(void)
{
    thread_wait_mutex(aud_mutex);
    aud_wait = 0;
    thread_release_mutex(aud_mutex);
}

/* ---- Screenshots ---- */

static int write_png(const char *fn);

static int encode_png(strbuf_t *out);
static strbuf_t png_out;

/* A frame's stamp: when it was captured, in the CPU's own cycles (the time
   base every timer runs on), and where each recorded sound stream was then,
   in samples since the recording started. The fields, without braces. */
static void
rec_stamp(strbuf_t *sb)
{
    uint64_t ran   = (uint64_t) tsc - rec_tsc0;
    int      first = 1;

    sb_printf(sb, "\"ms\":%llu,\"cycles\":%llu,\"us\":%.3f,\"frame\":%llu,\"audio\":{",
              (unsigned long long) emu_ms, (unsigned long long) ran,
              cpuclock ? (double) ran * 1000000.0 / cpuclock : 0.0, (unsigned long long) frame_count);
    thread_wait_mutex(aud_mutex);
    for (int i = 0; aud_recording && (i < I_MAX); i++) {
        const aud_t *a = &aud[i];

        if (!a->rec || !aud_exact(i) || a->nsegs)
            continue;
        sb_printf(sb, "%s\"%s\":%lld", first ? "" : ",", aud_names[i],
                  (long long) a->frames + sound_pending_frames(i) - (long long) a->skip);
        first = 0;
    }
    thread_release_mutex(aud_mutex);
    sb_printf(sb, "}");
}

static void
rec_q_drop_oldest(void)
{
    rec_item_t *it = &rec_q[rec_q_head];

    rec_q_bytes -= it->len;
    free(it->stamp);
    free(it->data);
    rec_q_head = (rec_q_head + 1) % rec_q_cap;
    rec_q_len--;
}

static void
rec_q_clear(void)
{
    while (rec_q_len)
        rec_q_drop_oldest();
    rec_q_head   = 0;
    rec_lost     = 0;
    rec_need_key = 1;
}

static void
rec_q_push(rec_item_t item)
{
    if (rec_q_len == rec_q_cap) {
        size_t      cap = rec_q_cap ? rec_q_cap * 2 : 256;
        rec_item_t *q   = calloc(cap, sizeof(rec_item_t));

        for (size_t i = 0; i < rec_q_len; i++)
            q[i] = rec_q[(rec_q_head + i) % rec_q_cap];
        free(rec_q);
        rec_q      = q;
        rec_q_cap  = cap;
        rec_q_head = 0;
    }
    rec_q[(rec_q_head + rec_q_len) % rec_q_cap] = item;
    rec_q_len++;
    rec_q_bytes += item.len;
}

/* Queue the current frame (frame_mutex held). */
static void
rec_q_frame(void)
{
    const size_t n     = (size_t) frame_w * frame_h * 3;
    uint8_t     *rgb   = malloc(n);
    uint8_t     *x     = malloc(n);
    size_t       bound = ZSTD_compressBound(n);
    rec_item_t   item  = { 0 };
    strbuf_t     stamp = { 0 };

    if (rec_q_bytes > REC_QUEUE_MAX) {
        /* The client is behind: skip this frame, start again with a key frame. */
        rec_lost++;
        rec_need_key = 1;
        free(rgb);
        free(x);
        return;
    }
    for (int y = 0; y < frame_h; y++) {
        const uint32_t *src = &frame_buf[y * frame_w];
        uint8_t        *row = &rgb[(size_t) y * frame_w * 3];

        for (int i = 0; i < frame_w; i++) {
            row[i * 3]     = (src[i] >> 16) & 0xff;
            row[i * 3 + 1] = (src[i] >> 8) & 0xff;
            row[i * 3 + 2] = src[i] & 0xff;
        }
    }
    item.key = rec_need_key || !rec_prev || (rec_prev_w != frame_w) || (rec_prev_h != frame_h);
    for (size_t i = 0; i < n; i++)
        x[i] = item.key ? rgb[i] : (rgb[i] ^ rec_prev[i]);
    item.data = malloc(bound);
    item.len  = ZSTD_compress(item.data, bound, x, n, 1);
    free(x);
    if (ZSTD_isError(item.len)) {
        free(item.data);
        free(rgb);
        rec_lost++;
        rec_need_key = 1;
        return;
    }
    item.w = frame_w;
    item.h = frame_h;
    rec_stamp(&stamp);
    item.stamp = stamp.buf;
    rec_q_push(item);
    free(rec_prev);
    rec_prev     = rgb;
    rec_prev_w   = frame_w;
    rec_prev_h   = frame_h;
    rec_need_key = 0;
    rec_frames++;
}

/* Called with frame_mutex held, right after a new frame was captured. */
static void
record_frame(void)
{
    strbuf_t stamp = { 0 };

    if (!rec_interval || (emu_ms < rec_next_ms))
        return;
    rec_next_ms = emu_ms + rec_interval;
    if (!rec_dir[0]) {
        /* In memory, for record pull. */
        if (frame_buf && frame_w && frame_h)
            rec_q_frame();
        return;
    }
    {
        char fn[1100];

        snprintf(fn, sizeof(fn), "%s/%010llu.png", rec_dir, (unsigned long long) emu_ms);
        if (!write_png(fn))
            return;
    }
    rec_frames++;
    if (rec_log) {
        rec_stamp(&stamp);
        fprintf(rec_log, "{%.*s}\n", (int) stamp.len, stamp.buf);
        free(stamp.buf);
    }
}

static void
png_mem_write(png_structp png, png_bytep data, png_size_t len)
{
    strbuf_t *sb = png_get_io_ptr(png);

    if ((sb->len + len) > sb->size) {
        sb->size = (sb->len + len) * 2;
        sb->buf  = realloc(sb->buf, sb->size);
    }
    memcpy(sb->buf + sb->len, data, len);
    sb->len += len;
}

static void
png_mem_flush(UNUSED(png_structp png))
{
}

/* Encode the last captured frame as PNG into out. Caller holds frame_mutex. */
static int
encode_png(strbuf_t *out)
{
    png_structp png;
    png_infop   info;
    png_bytep   row;

    if (!frame_buf || !frame_w || !frame_h)
        return 0;

    png  = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    info = png ? png_create_info_struct(png) : NULL;
    if (!info || setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, info ? &info : NULL);
        return 0;
    }

    out->len = 0;
    png_set_write_fn(png, out, png_mem_write, png_mem_flush);
    /* Speed matters more than size for a socket consumer. */
    png_set_compression_level(png, 1);
    png_set_IHDR(png, info, frame_w, frame_h, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png, info);

    row = malloc(frame_w * 3);
    for (int y = 0; y < frame_h; y++) {
        const uint32_t *src = &frame_buf[y * frame_w];
        for (int x = 0; x < frame_w; x++) {
            row[(x * 3)]     = (src[x] >> 16) & 0xff;
            row[(x * 3) + 1] = (src[x] >> 8) & 0xff;
            row[(x * 3) + 2] = src[x] & 0xff;
        }
        png_write_row(png, row);
    }
    free(row);

    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    return 1;
}

static int
write_png(const char *fn)
{
    FILE *fp;
    int   ok;

    if (!encode_png(&png_out))
        return 0;
    fp = plat_fopen(fn, "wb");
    if (!fp)
        return 0;
    ok = fwrite(png_out.buf, 1, png_out.len, fp) == png_out.len;
    fclose(fp);
    return ok;
}

static void
sb_base64(strbuf_t *sb, const uint8_t *data, size_t len)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t            need  = sb->len + ((len + 2) / 3) * 4 + 1;

    if (need > sb->size) {
        sb->size = need * 2;
        sb->buf  = realloc(sb->buf, sb->size);
    }
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = data[i] << 16;
        if ((i + 1) < len)
            v |= data[i + 1] << 8;
        if ((i + 2) < len)
            v |= data[i + 2];
        sb->buf[sb->len++] = tbl[(v >> 18) & 63];
        sb->buf[sb->len++] = tbl[(v >> 12) & 63];
        sb->buf[sb->len++] = ((i + 1) < len) ? tbl[(v >> 6) & 63] : '=';
        sb->buf[sb->len++] = ((i + 2) < len) ? tbl[v & 63] : '=';
    }
    sb->buf[sb->len] = '\0';
}

void
automation_frame(int x, int y, int w, int h, monitor_t *monitor)
{
    bitmap_t *target;

    if (!enabled || (monitor != video_primary_monitor) || (w <= 0) || (h <= 0))
        return;

    target = monitor->target_buffer;
    if (!target)
        return;

    /* A half programmed CRTC can describe a frame that runs off the bitmap. */
    if ((x < 0) || (y < 0) || (x >= target->w) || (y >= target->h))
        return;
    if ((x + w) > target->w)
        w = target->w - x;
    if ((y + h) > target->h)
        h = target->h - y;

    thread_wait_mutex(frame_mutex);
    if ((w * h) > frame_alloc) {
        frame_alloc = w * h;
        frame_buf   = realloc(frame_buf, frame_alloc * sizeof(uint32_t));
    }
    for (int row = 0; row < h; row++)
        memcpy(&frame_buf[row * w], &target->line[y + row][x], w * sizeof(uint32_t));
    frame_w = w;
    frame_h = h;
    frame_count++;
    record_frame();
    thread_release_mutex(frame_mutex);
}

/* ---- Request handling (CPU thread) ---- */

/* The hold is RUN_PAUSE_HOLD, which runctl allows only under our claim. */
static int
is_held(void)
{
    return !!(runctl_pause_reasons() & RUN_PAUSE_HOLD);
}

static void
sb_pause_reasons(strbuf_t *sb, uint32_t mask)
{
    static const struct {
        uint32_t    flag;
        const char *name;
    } names[] = {
        { RUN_PAUSE_USER,    "user"    },
        { RUN_PAUSE_DIALOG,  "dialog"  },
        { RUN_PAUSE_FOCUS,   "focus"   },
        { RUN_PAUSE_REMOTE,  "remote"  },
        { RUN_PAUSE_MESSAGE, "message" },
        { RUN_PAUSE_FATAL,   "fatal"   },
        { RUN_PAUSE_SYNC,    "sync"    },
        { RUN_PAUSE_HOLD,    "hold"    },
        { RUN_PAUSE_DEBUG,   "debug"   },
        { RUN_PAUSE_SLEEP,   "sleep"   }
    };
    const char *sep = "";

    sb_printf(sb, "[");
    for (size_t i = 0; i < (sizeof(names) / sizeof(names[0])); i++) {
        if (mask & names[i].flag) {
            sb_printf(sb, "%s\"%s\"", sep, names[i].name);
            sep = ",";
        }
    }
    sb_printf(sb, "]");
}

static void
hold(void)
{
    runctl_claim(RUN_CLAIM_AUTOMATION);
    runctl_set_hold(1, 0);
}

/* Stop holding and hand the controls back. On the CPU thread. */
static void
release(void)
{
    reasons_back = runctl_unclaim(RUN_CLAIM_AUTOMATION);
    if (reasons_back) {
        strbuf_t sb = { 0 };
        sb_pause_reasons(&sb, reasons_back);
        pclog("Automation: released; paused again by %s\n", sb.buf);
        free(sb.buf);
    }
}

/* The client went away: abort what it left running. A held machine stays held
   for the next client; the virtual joystick and paddles are released so a
   departed client cannot keep inputs held against the host devices. */
static void
disconnected(UNUSED(void *priv))
{
    if (cmd != CMD_NONE) {
        cmd = CMD_NONE;
        if (cmd_was_held)
            runctl_set_hold(1, 0);
        cmd_was_held = 0;
        if (aud_wait)
            aud_wait_end();
    }
    automation_joy_release();
    automation_paddle_release_all();
    atomic_store(&disconnect_pending, 0);
}

static void
respond_ok_time(void)
{
    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"ms\":%llu,\"frames\":%llu,\"held\":%s}",
              (unsigned long long) emu_ms, (unsigned long long) frame_count, is_held() ? "true" : "false");
}

/* As respond_ok_time(), listing why files were left out of a folder or an archive that was mounted anyway. */
static void
respond_ok_left_out(int left_out)
{
    respond_ok_time();
    if (left_out) {
        static const struct {
            int         flag;
            const char *name;
        } reasons[] = {
            { FAT_IMAGE_LEFT_OUT_SPACE, "space" },
            { FAT_IMAGE_LEFT_OUT_ROOT,  "root"  },
            { FAT_IMAGE_LEFT_OUT_READ,  "read"  }
        };
        const char *sep = "";
        resp.len--; /* reopen the object */
        sb_printf(&resp, ",\"left_out\":[");
        for (size_t i = 0; i < (sizeof(reasons) / sizeof(reasons[0])); i++) {
            if (left_out & reasons[i].flag) {
                sb_printf(&resp, "%s\"%s\"", sep, reasons[i].name);
                sep = ",";
            }
        }
        sb_printf(&resp, "]}");
    }
}

/* Start a command that consumes emulated time. */
static void
begin_timed(int which, uint64_t ms)
{
    cmd          = which;
    cmd_was_held = is_held();
    cmd_deadline = emu_ms + ms;
    /* A command started from held runs as fast as the host allows, unless
       it is a paced step. */
    if (cmd_was_held)
        runctl_set_hold(0, !cmd_paced);
    cmd_paced = 0;
}

static void
end_timed_stopped(int matched, const char *stopped)
{
    int which = cmd;

    cmd = CMD_NONE;
    if (cmd_was_held)
        runctl_set_hold(1, 0);
    cmd_was_held = 0;
    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"ms\":%llu,\"frames\":%llu,\"held\":%s",
              (unsigned long long) emu_ms, (unsigned long long) frame_count, is_held() ? "true" : "false");
    if (matched >= 0)
        sb_printf(&resp, ",\"matched\":%s", matched ? "true" : "false");
    if (stopped)
        sb_printf(&resp, ",\"stopped\":\"%s\"", stopped);
    if ((which == CMD_WAIT_SERIAL) && serial_state(wait_port)) {
        if (matched > 0)
            sb_printf(&resp, ",\"at\":%llu", (unsigned long long) wait_found);
        sb_printf(&resp, ",\"next\":%llu", (unsigned long long) serial_state(wait_port)->out_pos);
    }
    sb_printf(&resp, "%s}", timed_extra);
    timed_extra[0] = '\0';
    if (aud_wait)
        aud_wait_end();
    complete();
}

static void
end_timed(int matched)
{
    end_timed_stopped(matched, NULL);
}

/* Returns 1 when the condition of a wait command is satisfied. */
static int
wait_satisfied(void)
{
    if (cmd == CMD_WAIT_TEXT)
        return text_contains(wait_text);

    if (cmd == CMD_WAIT_SERIAL)
        return serial_contains();

    if (cmd == CMD_WAIT_MEM) {
        for (int i = 0; i < wait_len; i++) {
            if (peek_phys(wait_addr + i) != wait_bytes[i])
                return 0;
        }
        return 1;
    }

    return 0;
}

/* A segment register or descriptor table register: the selector (when it
   has one) and what the CPU holds of its descriptor. "ar" is the access
   byte and, above it, the flags byte (G, D/B, AVL and limit 19:16), as
   bytes 5 and 6 of the descriptor. */
static void
sb_seg(strbuf_t *sb, const char *name, const x86seg *s, int sel, int ar)
{
    if (sel)
        sb_printf(sb, ",\"%s\":%u", name, s->seg);
    sb_printf(sb, ",\"%s_base\":%u,\"%s_limit\":%u", name, s->base, name, s->limit);
    if (ar)
        sb_printf(sb, ",\"%s_ar\":%u", name, s->access | (s->ar_high << 8));
}

/* Physical x87 register r as the 80-bit value FSAVE would store: sign and
   exponent, then the 64-bit significand. */
static void
fpu_reg80(int r, uint16_t *se, uint64_t *signif)
{
    if (fpu_softfloat) {
        *se     = fpu_state.st_space[r].signExp;
        *signif = fpu_state.st_space[r].signif;
    } else if (cpu_state.ismmx) {
        *se     = *MMEP[r];
        *signif = MMP[r]->q;
    } else if (cpu_state.tag[r] & TAG_UINT64) {
        /* An integer FILD loaded, kept exactly beside its double. */
        int64_t  i = (int64_t) cpu_state.MM[r].q;
        uint64_t m = (i < 0) ? (0 - (uint64_t) i) : (uint64_t) i;
        int      e = 16383 + 63;

        if (m == 0)
            e = 0;
        while (m && !(m & 0x8000000000000000ULL)) {
            m <<= 1;
            e--;
        }
        *se     = ((i < 0) ? 0x8000 : 0) | e;
        *signif = m;
    } else {
        x87_conv_t c;

        x87_to80(cpu_state.ST[r], &c);
        *se     = (uint16_t) c.begin;
        *signif = c.eind.ll;
    }
}

/* The log's last LOG_RING bytes, for a client that can't read the log file
   (log). 86Box logs from any thread, and before automation_init(). */
static char        log_ring[LOG_RING];
static uint64_t    log_pos; /* bytes logged since startup */
static atomic_flag log_lock = ATOMIC_FLAG_INIT;

static void
log_ring_add(const char *text, size_t len)
{
    for (size_t i = 0; i < len; i++)
        log_ring[(log_pos + i) % LOG_RING] = text[i];
    log_pos += len;
}

void
automation_log_text(const char *text, int newline)
{
    while (atomic_flag_test_and_set_explicit(&log_lock, memory_order_acquire))
        ;
    log_ring_add(text, strlen(text));
    if (newline)
        log_ring_add("\n", 1);
    atomic_flag_clear_explicit(&log_lock, memory_order_release);
}

/* log [<from> [<max>]]: what 86Box has logged from position `from` on. */
static void
cmd_log(int argc, char **argv)
{
    static char text[LOG_RING + 1];
    uint64_t    from = (argc >= 2) ? strtoull(argv[1], NULL, 0) : 0;
    uint64_t    max  = (argc >= 3) ? strtoull(argv[2], NULL, 0) : LOG_RING;
    uint64_t    end;
    uint64_t    lost = 0;
    size_t      n;

    while (atomic_flag_test_and_set_explicit(&log_lock, memory_order_acquire))
        ;
    end = log_pos;
    if ((end > LOG_RING) && (from < (end - LOG_RING))) {
        lost = end - LOG_RING - from;
        from = end - LOG_RING;
    }
    if (from > end)
        from = end;
    n = (size_t) (((end - from) < max) ? (end - from) : max);
    if (n > LOG_RING)
        n = LOG_RING;
    for (size_t i = 0; i < n; i++)
        text[i] = log_ring[(from + i) % LOG_RING];
    atomic_flag_clear_explicit(&log_lock, memory_order_release);
    text[n] = '\0';

    resp.len = 0;
    sb_printf(&resp, "{\"ok\":true,\"from\":%llu,\"next\":%llu,\"pos\":%llu,\"lost\":%llu,\"text\":",
              (unsigned long long) from, (unsigned long long) (from + n), (unsigned long long) end,
              (unsigned long long) lost);
    sb_json_string(&resp, text);
    sb_printf(&resp, "}");
}

/* Files a client sends (media put) go in MEDIA_DIR. The name only has to
   stay in it, which the OS doesn't see to; anything else it refuses (too
   long, characters it doesn't allow) comes back as its error. */
static int
media_name_ok(const char *name)
{
    return name[0] && strcmp(name, ".") && strcmp(name, "..") && !strpbrk(name, "/\\:");
}

static void
media_path(char *out, const char *name)
{
    path_append_filename(out, usr_path, MEDIA_DIR);
    if (name) {
        path_slash(out);
        strcat(out, name);
    }
}

/* media remove <name> */
static void
cmd_media_remove(const char *name)
{
    char path[1024 + MEDIA_NAME_MAX + 2];

    if (!media_name_ok(name)) {
        respond_error("bad name");
        return;
    }
    media_path(path, name);
    if (remove(path))
        respond_error(strerror(errno));
    else
        respond_ok_time();
}

static int write_all(sock_t fd, const char *buf, size_t len);

static const char *
media_why(char *why, const char *what)
{
    snprintf(why, 256, "%s: %s", what, strerror(errno));
    return why;
}

/* The client's next bytes, or <= 0 once it's gone or we're closing. A shutdown() from another
   thread doesn't wake a blocking recv() on Winsock, so automation_close() would wait for as long
   as the client stays connected: there, wait in short steps and look at the flag. */
static int
client_recv(char *buf, int len)
{
#ifdef _WIN32
    for (;;) {
        fd_set         rd;
        struct timeval tv = { 0, 100000 };
        int            r;

        if (!enabled)
            return 0;
        FD_ZERO(&rd);
        FD_SET(client_fd, &rd);
        r = select(0, &rd, NULL, NULL, &tv);
        if (r < 0)
            return r;
        if (r > 0)
            break;
    }
#endif
    return recv(client_fd, buf, len, 0);
}

/* media put <name> <bytes>, then the bytes: runs on the listener thread,
   which takes them off the connection itself, while the machine runs on.
   `buf` holds the `have` bytes that arrived with the request line; *used
   is set to how many of them were the file's. Returns 0 if the connection
   must close: it ended early, or the size was unreadable, so the bytes
   that follow can't be told apart from the next request. */
static int
media_put(const char *args, const char *buf, size_t have, size_t *used)
{
    static char        chunk[65536];
    char               name[MEDIA_NAME_MAX + 1];
    char               path[1024 + MEDIA_NAME_MAX + 2];
    char               part[sizeof(path) + 5];
    const char        *sp = strchr(args, ' ');
    const char        *err = NULL;
    char              *end;
    unsigned long long size;
    unsigned long long left;
    size_t             n;
    FILE              *fp = NULL;
    strbuf_t           sb  = { 0 };
    int                ret = 1;
    char               why[256]; /* err, with the system's reason */

    *used = 0;
    if (!sp || ((size_t) (sp - args) > MEDIA_NAME_MAX) || (sp[1] < '0') || (sp[1] > '9')) {
        static const char usage[] = "{\"ok\":false,\"error\":\"usage: media put <name> <bytes>, then the bytes\"}\n";
        write_all(client_fd, usage, strlen(usage));
        return 0;
    }
    size = strtoull(sp + 1, &end, 0);
    if (*end) {
        static const char usage[] = "{\"ok\":false,\"error\":\"usage: media put <name> <bytes>, then the bytes\"}\n";
        write_all(client_fd, usage, strlen(usage));
        return 0;
    }
    memcpy(name, args, sp - args);
    name[sp - args] = '\0';

    if (!media_name_ok(name))
        err = "bad name: it must not hold '/', '\\' or ':', nor be '.' or '..'";
    else {
        media_path(path, NULL);
        if (!plat_dir_check(path) && plat_dir_create(path))
            err = "cannot create the " MEDIA_DIR " directory";
        else {
            media_path(path, name);
            snprintf(part, sizeof(part), "%s.part", path);
            if (!(fp = plat_fopen(part, "wb")))
                err = media_why(why, "cannot create the file");
        }
    }

    /* Take all the bytes, even when they can't be kept, so the next request
       is read from the right place. */
    left = size;
    n    = (have < left) ? have : (size_t) left;
    if (fp && n && (fwrite(buf, 1, n, fp) != n))
        err = media_why(why, "cannot write the file");
    *used = n;
    left -= n;
    while (left) {
        int r = client_recv(chunk, (int) ((left < sizeof(chunk)) ? left : sizeof(chunk)));
        if (r <= 0) {
#ifndef _WIN32
            if ((r < 0) && (errno == EINTR))
                continue;
#endif
            ret = 0;
            err = "the connection closed";
            break;
        }
        if (fp && !err && (fwrite(chunk, 1, r, fp) != (size_t) r))
            err = media_why(why, "cannot write the file");
        left -= r;
    }

    if (fp) {
        if (fclose(fp) && !err)
            err = media_why(why, "cannot write the file");
        if (err)
            remove(part);
        else {
            /* Replace the old file only when the new one is complete. POSIX
               rename() replaces it in one step; Windows' won't replace. */
#ifdef _WIN32
            remove(path);
#endif
            if (rename(part, path)) {
                err = media_why(why, "cannot replace the file");
                remove(part);
            }
        }
    }
    if (!ret)
        return 0;

    if (err) {
        sb_printf(&sb, "{\"ok\":false,\"error\":");
        sb_json_string(&sb, err);
    } else {
        automation_log("Automation: received %llu bytes as %s\n", size, path);
        sb_printf(&sb, "{\"ok\":true,\"bytes\":%llu,\"path\":", size);
        sb_json_string(&sb, path);
    }
    sb_printf(&sb, "}\n");
    ret = write_all(client_fd, sb.buf, sb.len);
    free(sb.buf);
    return ret;
}

/* ---- Key injection ---- */

/* Start delivering key_queue[0 .. key_count - 1], KEY_GAP_MS apart; the
   reply comes from automation_quantum() once the last one has had its gap. */
static void
keys_begin(void)
{
    begin_timed(CMD_KEYS, UINT64_MAX - emu_ms);
    keyboard_input_automation(key_queue[0].down, key_queue[0].scan);
    key_head    = 1;
    key_next_ms = emu_ms + KEY_GAP_MS;
}

static void
sb_le(strbuf_t *sb, uint64_t v, int bytes)
{
    uint8_t b[8];

    for (int i = 0; i < bytes; i++)
        b[i] = (uint8_t) (v >> (i * 8));
    sb_hex(sb, b, bytes);
}

/* One record, little-endian, as the doc lays it out. */
static void
sb_itr_rec(strbuf_t *sb, const itr_rec_t *r)
{
    sb_le(sb, r->seq, 4);
    sb_le(sb, r->vector, 1);
    sb_le(sb, r->mode, 1);
    sb_le(sb, r->depth, 1);
    sb_le(sb, r->state, 1);
    sb_le(sb, r->call_tsc, 8);
    sb_le(sb, r->ret_tsc, 8);
    sb_le(sb, r->ms, 4);
    sb_le(sb, r->ret_ms, 4);
    sb_le(sb, r->eflags, 4);
    sb_le(sb, r->ret_eflags, 4);
    for (int k = 0; k < 8; k++)
        sb_le(sb, r->in[k], 4);
    for (int k = 0; k < 6; k++)
        sb_le(sb, r->sin[k], 2);
    sb_le(sb, r->ret_eip, 4);
    for (int k = 0; k < 7; k++)
        sb_le(sb, r->out[k], 4);
    for (int k = 0; k < 2; k++)
        sb_le(sb, r->sout[k], 2);
    for (int c = 0; c < ITR_CAPTURES; c++)
        sb_le(sb, r->captured[c], 1);
    if (itr_cap_total) {
        const uint8_t *cap = &itr_cap[(r->seq & (ITR_RING - 1)) * itr_cap_total];

        for (int c = 0; c < itr_ncap; c++) {
            sb_hex(sb, cap, r->captured[c]);
            for (int k = r->captured[c]; k < itr_cap_len[c]; k++)
                sb_le(sb, 0, 1);
            cap += itr_cap_len[c];
        }
    }
}

static void
sb_itr_vectors(strbuf_t *sb)
{
    int first = 1;

    sb_printf(sb, "[");
    for (int v = 0; v < 256; v++) {
        if (automation_int_traced[v >> 3] & (1 << (v & 7))) {
            sb_printf(sb, "%s%d", first ? "" : ",", v);
            first = 0;
        }
    }
    sb_printf(sb, "]");
}

static void
sb_itr_captures(strbuf_t *sb)
{
    sb_printf(sb, ",\"captures\":[");
    for (int c = 0; c < itr_ncap; c++)
        sb_printf(sb, "%s{\"ptr\":\"%s\",\"len\":%d}", c ? "," : "", itr_cap_name[c], itr_cap_len[c]);
    sb_printf(sb, "]");
}

/* inttrace on <vector>... [capture <seg>:<reg> <len>] [timeout <ms>]
   | off | clear | read [<from> [<max>]] | counts */
static void
cmd_inttrace(int argc, char **argv)
{
    if (!strcmp(argv[1], "on")) {
        static const char *segs[] = { "cs", "ds", "es", "fs", "gs", "ss" };
        static const char *regs[] = { "dx", "si", "di", "bp", "bx" };
        x86seg            *seg_ptr[] = { &cpu_state.seg_cs, &cpu_state.seg_ds, &cpu_state.seg_es,
                                         &cpu_state.seg_fs, &cpu_state.seg_gs, &cpu_state.seg_ss };
        uint8_t            traced[32] = { 0 };
        x86seg            *cap_seg[ITR_CAPTURES] = { 0 };
        int                cap_reg[ITR_CAPTURES] = { 0 };
        int                cap_len[ITR_CAPTURES] = { 0 };
        char               cap_name[ITR_CAPTURES][8] = { { 0 } };
        int                ncap       = 0;
        int                total      = 0;
        uint32_t           timeout    = 1000;
        int                any        = 0;

        /* Only the 286 and later cores (exec386*) are hooked. */
        if (cpu_s->cpu_type < CPU_286) {
            respond_error("inttrace needs a 286 or later CPU");
            return;
        }
        for (int a = 2; a < argc; a++) {
            char *end;

            if (!strcmp(argv[a], "capture") && ((a + 2) < argc) && (ncap < ITR_CAPTURES)) {
                char  spec[8];
                char *colon;

                snprintf(spec, sizeof(spec), "%s", argv[a + 1]);
                colon         = strchr(spec, ':');
                cap_len[ncap] = atoi(argv[a + 2]);
                cap_seg[ncap] = NULL;
                cap_reg[ncap] = -1;
                if (colon) {
                    *colon = '\0';
                    for (int k = 0; k < 6; k++)
                        cap_seg[ncap] = !strcasecmp(spec, segs[k]) ? seg_ptr[k] : cap_seg[ncap];
                    for (int k = 0; k < 5; k++)
                        cap_reg[ncap] = !strcasecmp(colon + 1, regs[k]) ? k : cap_reg[ncap];
                }
                if (!cap_seg[ncap] || (cap_reg[ncap] < 0) || (cap_len[ncap] < 1) || (cap_len[ncap] > ITR_CAPTURE_MAX)) {
                    respond_error("capture <seg>:<reg> <len>: seg cs, ds, es, fs, gs or ss; reg dx, si, di, bp or bx; "
                                  "len 1 to 128; up to 4 of them");
                    return;
                }
                for (int k = 0; k < 6; k++) {
                    if (cap_seg[ncap] == seg_ptr[k])
                        snprintf(cap_name[ncap], sizeof(cap_name[0]), "%s:%s", segs[k], regs[cap_reg[ncap]]);
                }
                total += cap_len[ncap++];
                a += 2;
            } else if (!strcmp(argv[a], "timeout") && ((a + 1) < argc)) {
                timeout = strtoul(argv[++a], NULL, 0);
            } else {
                unsigned long v = strtoul(argv[a], &end, 16);

                if (*end || (end == argv[a]) || (v > 0xff)) {
                    respond_error("usage: inttrace on <vector>... [capture <seg>:<reg> <len>] [timeout <ms>]; "
                                  "vectors in hex (10 21)");
                    return;
                }
                traced[v >> 3] |= 1 << (v & 7);
                any = 1;
            }
        }
        if (!any) {
            respond_error("inttrace on: which vectors? (in hex, e.g. inttrace on 10 21)");
            return;
        }
        if (!itr_ring)
            itr_ring = calloc(ITR_RING, sizeof(itr_rec_t));
        free(itr_cap);
        itr_cap = total ? calloc(ITR_RING, total) : NULL;
        for (int v = 0; v < 256; v++) {
            if ((traced[v >> 3] & (1 << (v & 7))) && !itr_count[v])
                itr_count[v] = calloc(256, sizeof(uint32_t));
        }
        if (!itr_ring || (total && !itr_cap)) {
            respond_error("out of memory");
            return;
        }
        memcpy(automation_int_traced, traced, sizeof(traced));
        itr_ncap          = ncap;
        itr_cap_total     = total;
        memcpy(itr_cap_seg, cap_seg, sizeof(cap_seg));
        memcpy(itr_cap_reg, cap_reg, sizeof(cap_reg));
        memcpy(itr_cap_len, cap_len, sizeof(cap_len));
        memcpy(itr_cap_name, cap_name, sizeof(cap_name));
        itr_timeout       = timeout;
        itr_clear();
        automation_int_on = 1;
        resp.len          = 0;
        sb_printf(&resp, "{\"ok\":true,\"vectors\":");
        sb_itr_vectors(&resp);
        sb_itr_captures(&resp);
        sb_printf(&resp, ",\"recsize\":%d,\"timeout_ms\":%u,\"ms\":%llu,\"held\":%s}", ITR_HEAD + itr_cap_total,
                  itr_timeout, (unsigned long long) emu_ms, is_held() ? "true" : "false");
    } else if (!strcmp(argv[1], "off")) {
        automation_int_on = 0;
        itr_give_up(0);
        respond_ok_time();
    } else if (!strcmp(argv[1], "clear")) {
        itr_clear();
        respond_ok_time();
    } else if (!itr_ring) {
        respond_error("inttrace: the trace was never turned on");
    } else if (!strcmp(argv[1], "read")) {
        /* Records from call number from (or the oldest still kept) on, at most
           max, oldest first. */
        uint32_t from  = (argc >= 3) ? strtoul(argv[2], NULL, 0) : 0;
        uint32_t max   = (argc >= 4) ? strtoul(argv[3], NULL, 0) : ITR_READ_MAX;
        uint32_t first = (itr_next > ITR_RING) ? (itr_next - ITR_RING) : 0;
        uint32_t start = (from < first) ? first : from;
        uint32_t n     = (start < itr_next) ? (itr_next - start) : 0;

        if (n > max)
            n = max;
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"on\":%s,\"vectors\":", automation_int_on ? "true" : "false");
        sb_itr_vectors(&resp);
        sb_itr_captures(&resp);
        sb_printf(&resp, ",\"next\":%u,\"first\":%u,\"start\":%u,\"count\":%u,\"lost\":%u,\"pending\":%d,"
                         "\"interpreting\":%s,\"gave_up\":%u,\"recsize\":%d,\"data\":\"",
                  itr_next, first, start, n, (start > from) ? (start - from) : 0, automation_int_pending,
                  automation_int_pending ? "true" : "false", itr_gave_up, ITR_HEAD + itr_cap_total);
        for (uint32_t k = 0; k < n; k++)
            sb_itr_rec(&resp, &itr_ring[(start + k) & (ITR_RING - 1)]);
        sb_printf(&resp, "\"}");
    } else if (!strcmp(argv[1], "counts")) {
        int first = 1;

        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"next\":%u,\"counts\":{", itr_next);
        for (int v = 0; v < 256; v++) {
            if (!itr_count[v] || !(automation_int_traced[v >> 3] & (1 << (v & 7))))
                continue;
            sb_printf(&resp, "%s\"%02x\":[", first ? "" : ",", v);
            for (int k = 0; k < 256; k++)
                sb_printf(&resp, "%s%u", k ? "," : "", itr_count[v][k]);
            sb_printf(&resp, "]");
            first = 0;
        }
        sb_printf(&resp, "}}");
    } else
        respond_error("usage: inttrace on <vector>... [capture <seg>:<reg> <len>] [timeout <ms>] | off | clear | "
                      "read [<from> [<max>]] | counts");
}

/* ---- I/O log ---- */

/* Every port access the guest makes to the ports asked for (iolog on), with
   its emulated time: the order POST and a mode set program the chip in.
   io.c's outb()/outw()/outl() and inb()/inw()/inl() record the access once
   dispatch is done, so the value read and whether any handler took it are
   known; outw()/outl() log once with the access's real size, not once per
   byte of their fallback, and a word or doubleword access is logged when any
   byte port it covers is in the filter. Only accesses made on the CPU thread
   are logged: the Qt memory viewer's debugger peek/poke calls outb()/inb()
   from the UI thread while automation_poll() runs on the CPU thread outside
   the blit lock, and dropping those keeps the ring single-writer, so it needs
   no lock. Memory-mapped registers (MMIO windows, PCI BARs) don't go through
   io.c and aren't logged. Logging charges no cycles and touches no device
   state, so a run with the log on behaves the same as one with it off. */
#define IOLOG_RING        65536 /* records kept; a power of two */
#define IOLOG_READ_MAX    1024  /* records an iolog read returns by default */
#define IOLOG_RECSIZE     24    /* bytes of a record on the wire */

#define IOLOG_F_READ      0x01
#define IOLOG_F_UNCLAIMED 0x02 /* no handler took the access */
#define IOLOG_F_SMM       0x04

typedef struct {
    uint32_t seq; /* record number, from 0 at iolog on or clear */
    uint64_t tsc; /* CPU cycles since iolog on or clear */
    uint16_t port;
    uint8_t  size;  /* 1, 2, 4 */
    uint8_t  flags; /* IOLOG_F_* */
    uint32_t val;
    uint16_t seg_cs;
    uint16_t eip; /* low 16 bits of EIP */
} iolog_rec_t;

int                 automation_io_on;
int                 automation_io_reads;
uint8_t             automation_io_ports[8192]; /* bitmap of the ports logged */
static iolog_rec_t *iolog_ring;
static uint32_t     iolog_next;

static void
iolog_clear(void)
{
    iolog_next = 0;
    iolog_off  = 0;
    iolog_last = 0;
    iolog_tsc0 = (uint64_t) tsc;
}

/* Any byte port of a port..port+size-1 access in the filter? Called only
   when the log is on (the macros in automation.h check automation_io_on
   first). */
int
automation_io_range_logged(uint16_t port, int size)
{
    for (int i = 0; i < size; i++) {
        const uint16_t p = (uint16_t) (port + i);

        if (automation_io_ports[p >> 3] & (1 << (p & 7)))
            return 1;
    }
    return 0;
}

void
automation_io_log(uint16_t port, int size, uint32_t val, int write, int found)
{
    iolog_rec_t *r;
    uint64_t     now = (uint64_t) tsc;

    /* Only the CPU thread logs: other threads' port accesses (the debugger's
       peek/poke) would race automation_poll()'s reads of the ring. */
    if (!is_cpu_thread)
        return;
    /* The counter went back past the log's base (a hard reset zeroed it
       between timer_init() and this record, or the guest wrote it via
       WRMSR): rebase so the times stay monotonic. A WRMSR that lands above
       the base but below the newest record can still move a time back. */
    if (now < iolog_tsc0)
        iolog_rebase();

    r = &iolog_ring[iolog_next & (IOLOG_RING - 1)];

    r->seq    = iolog_next;
    r->tsc    = iolog_off + (now - iolog_tsc0);
    r->port   = port;
    r->size   = size;
    r->flags  = (write ? 0 : IOLOG_F_READ) | (found ? 0 : IOLOG_F_UNCLAIMED) | (in_smm ? IOLOG_F_SMM : 0);
    r->val    = val;
    r->seg_cs = CS;
    /* The start of the instruction that made the access, not the next one.
       Under the dynarec this is the start of the translated block, so every
       write in one block shares it, like the timestamp. */
    r->eip     = cpu_state.oldpc & 0xffff;
    iolog_last = r->tsc;
    iolog_next++;
}

/* One record, little-endian, as the doc lays it out. */
static void
sb_iolog_rec(strbuf_t *sb, const iolog_rec_t *r)
{
    sb_le(sb, r->seq, 4);
    sb_le(sb, r->tsc, 8);
    sb_le(sb, r->port, 2);
    sb_le(sb, r->size, 1);
    sb_le(sb, r->flags, 1);
    sb_le(sb, r->val, 4);
    sb_le(sb, r->seg_cs, 2);
    sb_le(sb, r->eip, 2);
}

/* One port or port range argument ("3c4", "3c4-3c5"), in hex. */
static int
iolog_parse_port(const char *arg, uint32_t *from, uint32_t *to)
{
    char         *end;
    unsigned long f = strtoul(arg, &end, 16);
    unsigned long t = f;

    if (end == arg)
        return 0;
    if (*end == '-') {
        char *end2;

        t = strtoul(end + 1, &end2, 16);
        if ((end2 == end + 1) || *end2)
            return 0;
    } else if (*end)
        return 0;
    if ((f > 0xffff) || (t > 0xffff) || (f > t))
        return 0;
    *from = f;
    *to   = t;
    return 1;
}

/* iolog on [<port>|<from>-<to>]... [reads] | off | clear | read [<from> [<max>]] */
static void
cmd_iolog(int argc, char **argv)
{
    if (!strcmp(argv[1], "on")) {
        uint8_t ports[8192] = { 0 };
        int     reads       = 0;
        int     any         = 0;

        for (int a = 2; a < argc; a++) {
            uint32_t from, to;

            if (!strcasecmp(argv[a], "reads")) {
                reads = 1;
                continue;
            }
            if (!iolog_parse_port(argv[a], &from, &to)) {
                respond_error("usage: iolog on [<port>|<from>-<to>]... [reads]; ports in hex (3c4 3c4-3c5)");
                return;
            }
            for (uint32_t p = from; p <= to; p++)
                ports[p >> 3] |= 1 << (p & 7);
            any = 1;
        }
        if (!any)
            memset(ports, 0xff, sizeof(ports)); /* no ports: all of them */
        if (!iolog_ring)
            iolog_ring = calloc(IOLOG_RING, sizeof(iolog_rec_t));
        if (!iolog_ring) {
            respond_error("out of memory");
            return;
        }
        memcpy(automation_io_ports, ports, sizeof(ports));
        automation_io_reads = reads;
        iolog_clear();
        automation_io_on = 1;
        resp.len         = 0;
        sb_printf(&resp, "{\"ok\":true,\"reads\":%s,\"recsize\":%d,\"ms\":%llu,\"held\":%s}",
                  reads ? "true" : "false", IOLOG_RECSIZE, (unsigned long long) emu_ms, is_held() ? "true" : "false");
    } else if (!strcmp(argv[1], "off")) {
        automation_io_on    = 0;
        automation_io_reads = 0;
        respond_ok_time();
    } else if (!strcmp(argv[1], "clear")) {
        iolog_clear();
        respond_ok_time();
    } else if (!iolog_ring) {
        respond_error("iolog: the log was never turned on");
    } else if (!strcmp(argv[1], "read")) {
        /* Records from number from (or the oldest still kept) on, at most
           max, oldest first. */
        uint32_t from  = (argc >= 3) ? strtoul(argv[2], NULL, 0) : 0;
        uint32_t max   = (argc >= 4) ? strtoul(argv[3], NULL, 0) : IOLOG_READ_MAX;
        uint32_t first = (iolog_next > IOLOG_RING) ? (iolog_next - IOLOG_RING) : 0;
        uint32_t start = (from < first) ? first : from;
        uint32_t n     = (start < iolog_next) ? (iolog_next - start) : 0;

        if (n > max)
            n = max;
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"on\":%s,\"reads\":%s,\"next\":%u,\"first\":%u,\"start\":%u,\"count\":%u,"
                         "\"lost\":%u,\"recsize\":%d,\"data\":\"",
                  automation_io_on ? "true" : "false", automation_io_reads ? "true" : "false", iolog_next, first,
                  start, n, (start > from) ? (start - from) : 0, IOLOG_RECSIZE);
        for (uint32_t k = 0; k < n; k++)
            sb_iolog_rec(&resp, &iolog_ring[(start + k) & (IOLOG_RING - 1)]);
        sb_printf(&resp, "\"}");
    } else
        respond_error("usage: iolog on [<port>|<from>-<to>]... [reads] | off | clear | read [<from> [<max>]]");
}

/* Reapply the automation joystick after each quantum. joystick_process()
   skips slots with automation_present set, so this is a safety net against
   anything else touching slot state, never a fight over every frame. */
static void
automation_joy_apply(void)
{
    joystick_state_t *state;
    int               type = joystick_type[0];

    if (!automation_joy_active || (type == JS_TYPE_NONE) || (joystick_get_axis_count(type) < 2))
        return;

    state                     = &joystick_state[0][0];
    state->automation_present = 1;

    for (int i = 0; i < joystick_get_axis_count(type); i++)
        state->axis[i] = joystick_get_axis_rest(type, i);
    state->axis[0] = automation_joy_x;
    state->axis[1] = automation_joy_y;

    for (int i = 0; i < joystick_get_button_count(type); i++)
        state->button[i] = (int) ((automation_joy_buttons >> i) & 1u);

    for (int i = 0; i < joystick_get_pov_count(type); i++)
        state->pov[i] = -1;
}

static void
automation_joy_release(void)
{
    if (!automation_joy_active && !joystick_state[0][0].automation_present)
        return;

    int type = joystick_type[0];

    automation_joy_active                   = 0;
    joystick_state[0][0].automation_present = 0;

    if (type != JS_TYPE_NONE) {
        for (int i = 0; i < joystick_get_axis_count(type); i++)
            joystick_state[0][0].axis[i] = joystick_get_axis_rest(type, i);
        for (int i = 0; i < joystick_get_button_count(type); i++)
            joystick_state[0][0].button[i] = 0;
        for (int i = 0; i < joystick_get_pov_count(type); i++)
            joystick_state[0][0].pov[i] = -1;
    }
}

static void
automation_paddle_apply_knob(int n)
{
    const int         s    = paddle_slot_map[n];
    const int         type = joystick_type[0];
    joystick_state_t *state;

    if (!automation_paddle_owns[n] || (type == JS_TYPE_NONE))
        return;

    state                     = &joystick_state[0][s];
    state->automation_present = 1;

    for (int i = 0; i < joystick_get_axis_count(type); i++)
        state->axis[i] = joystick_get_axis_rest(type, i);
    state->axis[0] = automation_paddle_x[n];

    for (int i = 0; i < joystick_get_button_count(type); i++)
        state->button[i] = 0;
    state->button[0] = (int) automation_paddle_btn[n];

    for (int i = 0; i < joystick_get_pov_count(type); i++)
        state->pov[i] = -1;
}

static void
automation_paddle_apply(void)
{
    for (int n = 0; n < 4; n++)
        automation_paddle_apply_knob(n);
}

static void
automation_paddle_clear(int n)
{
    const int s    = paddle_slot_map[n];
    const int type = joystick_type[0];

    if (!automation_paddle_owns[n])
        return;

    automation_paddle_owns[n] = 0;
    if ((s != 0) || !automation_joy_active)
        joystick_state[0][s].automation_present = 0;

    if (type != JS_TYPE_NONE) {
        for (int i = 0; i < joystick_get_axis_count(type); i++)
            joystick_state[0][s].axis[i] = joystick_get_axis_rest(type, i);
        for (int i = 0; i < joystick_get_button_count(type); i++)
            joystick_state[0][s].button[i] = 0;
        for (int i = 0; i < joystick_get_pov_count(type); i++)
            joystick_state[0][s].pov[i] = -1;
    }
}

static void
automation_paddle_release_all(void)
{
    for (int n = 0; n < 4; n++)
        automation_paddle_clear(n);
}

static int
joy_parse_range(const char *s, long lo, long hi, long *out)
{
    char *end;
    long  v;

    errno = 0;
    v     = strtol(s, &end, 0);
    if ((end == s) || *end || (errno != 0) || (v < lo) || (v > hi))
        return 0;
    *out = v;
    return 1;
}

static void
handle_request(char *line)
{
    static char copy[REQ_MAX];
    char       *argv[16];
    char       *rest[16]; /* rest[i] = unsplit text from argv[i] onwards */
    int         argc = 0;
    char       *p    = line;

    strcpy(copy, line);
    while (*p && (argc < 16)) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        argv[argc] = p;
        rest[argc] = copy + (p - line);
        argc++;
        while (*p && (*p != ' '))
            p++;
        if (*p)
            *p++ = '\0';
    }

    automation_log("Automation: %s\n", copy);

    if (argc == 0) {
        respond_error("empty request");
        complete();
        return;
    }

    /* Commands that consume emulated time can't run while the guest sleeps. */
    if ((!strcmp(argv[0], "step") || !strcmp(argv[0], "wait") || !strcmp(argv[0], "key")) &&
        (runctl_pause_reasons() & RUN_PAUSE_SLEEP)) {
        respond_error("the guest is asleep; send wake first");
        complete();
        return;
    }

    if (!strcmp(argv[0], "status")) {
        int mode = is_pc98() ? -1 : peek_phys(0x449);
        resp.len = 0;
        sb_printf(&resp, "{\"ok\":true,\"protocol\":%d,\"version\":", AUTOMATION_PROTOCOL);
        sb_json_string(&resp, EMU_VERSION_FULL);
        sb_printf(&resp, ",\"ms\":%llu,\"frames\":%llu,\"held\":%s,\"paused\":%s,\"ff\":%s,\"w\":%d,\"h\":%d,\"bios_mode\":%d,\"quantum_ms\":%d,\"reasons_back\":",
                  (unsigned long long) emu_ms, (unsigned long long) frame_count, is_held() ? "true" : "false",
                  dopause ? "true" : "false", (runctl_mode() == RUN_MODE_FAST) ? "true" : "false", frame_w, frame_h, mode, force_10ms ? 10 : 1);
        sb_pause_reasons(&resp, reasons_back);
        sb_printf(&resp, "}");
    } else if (!strcmp(argv[0], "hold")) {
        hold();
        respond_ok_time();
    } else if (!strcmp(argv[0], "release")) {
        release();
        respond_ok_time();
        resp.len--; /* reopen the object */
        sb_printf(&resp, ",\"reasons_back\":");
        sb_pause_reasons(&resp, reasons_back);
        sb_printf(&resp, "}");
    } else if (!strcmp(argv[0], "wake") && (argc == 1)) {
        /* Wake a guest from an ACPI sleeping state, as the user's Resume does. */
        runctl_resume(RUN_PAUSE_SLEEP);
        respond_ok_time();
    } else if (!strcmp(argv[0], "ff") && (argc <= 2)) {
        /* ff [on|off]: fast forward, as the menu's; with no argument, what
           it is. */
        if ((argc == 2) && strcmp(argv[1], "on") && strcmp(argv[1], "off")) {
            respond_error("ff takes on or off");
        } else {
            if (argc == 2)
                runctl_set_mode(!strcmp(argv[1], "on") ? RUN_MODE_FAST : RUN_MODE_REALTIME);
            resp.len = 0;
            sb_printf(&resp, "{\"ok\":true,\"ff\":%s,\"ms\":%llu,\"frames\":%llu,\"held\":%s}",
                      (runctl_mode() == RUN_MODE_FAST) ? "true" : "false", (unsigned long long) emu_ms,
                      (unsigned long long) frame_count, is_held() ? "true" : "false");
        }
    } else if (!strcmp(argv[0], "step") && ((argc == 2) || ((argc == 3) && !strcmp(argv[2], "paced")))) {
        /* step <ms> [paced]: from held, unpaced unless paced, when it follows ff. */
        uint64_t ms = strtoull(argv[1], NULL, 0);
        if (!ms) {
            respond_ok_time();
        } else {
            cmd_paced = (argc == 3);
            begin_timed(CMD_STEP, ms);
            return; /* completed by automation_quantum() */
        }
    } else if (!strcmp(argv[0], "wait") && (argc >= 4) && !strcmp(argv[1], "text")) {
        /* wait text <timeout_ms> <text...> */
        strncpy(wait_text, rest[3], sizeof(wait_text) - 1);
        begin_timed(CMD_WAIT_TEXT, strtoull(argv[2], NULL, 0));
        if (wait_satisfied())
            end_timed(1);
        return;
    } else if (!strcmp(argv[0], "wait") && (argc == 5) && !strcmp(argv[1], "mem")) {
        /* wait mem <timeout_ms> <addr> <hexbytes> */
        wait_addr = strtoul(argv[3], NULL, 0);
        wait_len  = parse_hex_bytes(argv[4], wait_bytes, sizeof(wait_bytes));
        if (wait_len <= 0) {
            respond_error("bad hex bytes");
        } else {
            begin_timed(CMD_WAIT_MEM, strtoull(argv[2], NULL, 0));
            if (wait_satisfied())
                end_timed(1);
            return;
        }
    } else if (!strcmp(argv[0], "wait") && (argc == 4) && !strcmp(argv[1], "sound")) {
        /* wait sound <timeout_ms> <dBFS> */
        aud_wait_begin(CMD_WAIT_SOUND, strtod(argv[3], NULL), 0, emu_ms);
        begin_timed(CMD_WAIT_SOUND, strtoull(argv[2], NULL, 0));
        return;
    } else if (!strcmp(argv[0], "wait") && ((argc == 5) || (argc == 6)) && !strcmp(argv[1], "silence")) {
        /* wait silence <timeout_ms> <dBFS> <for_ms> [quiet_since_ms] */
        aud_wait_begin(CMD_WAIT_SILENCE, strtod(argv[3], NULL), strtoull(argv[4], NULL, 0),
                       (argc == 6) ? strtoull(argv[5], NULL, 0) : emu_ms);
        begin_timed(CMD_WAIT_SILENCE, strtoull(argv[2], NULL, 0));
        return;
    } else if (!strcmp(argv[0], "audio") && (argc >= 2)) {
        handle_audio(argc, argv, rest);
    } else if (!strcmp(argv[0], "wait") && (argc >= 6) && !strcmp(argv[1], "serial")) {
        /* wait serial <timeout_ms> <port> <from> <text...>: run until <text>
           is in what the guest sent on the port, from position <from> on. */
        serial_port_state_t *s = serial_arg(argv[3], &wait_port);
        if (s) {
            strncpy(wait_text, rest[5], sizeof(wait_text) - 1);
            wait_scan = strtoull(argv[4], NULL, 0);
            begin_timed(CMD_WAIT_SERIAL, strtoull(argv[2], NULL, 0));
            if (wait_satisfied())
                end_timed(1);
            return;
        }
    } else if (!strcmp(argv[0], "serial") && (argc >= 3) && (argc <= 5) && !strcmp(argv[1], "read")) {
        cmd_serial_read(argc, argv);
    } else if (!strcmp(argv[0], "serial") && (argc == 4) && !strcmp(argv[1], "write")) {
        cmd_serial_write(argv);
    } else if (!strcmp(argv[0], "serial") && (argc == 7) && !strcmp(argv[1], "lines")) {
        cmd_serial_lines(argv);
    } else if (!strcmp(argv[0], "key") && (argc >= 3)) {
        /* key down|up <scancode>... ; scancodes in 86Box form, 0x1xx = E0 prefix.
           Events are delivered KEY_GAP_MS apart; the reply comes once the last
           one has had its gap, so back-to-back requests cannot flood the FIFO. */
        int down = !strcmp(argv[1], "down");
        if (!down && strcmp(argv[1], "up")) {
            respond_error("expected down or up");
        } else if ((argc - 2) > KEY_QUEUE_MAX) {
            respond_error("too many keys in one request");
        } else {
            key_head  = 0;
            key_count = 0;
            for (int i = 2; i < argc; i++) {
                key_queue[key_count].scan   = (uint16_t) strtoul(argv[i], NULL, 0);
                key_queue[key_count++].down = down;
            }
            keys_begin();
            return; /* completed by automation_quantum() */
        }
    } else if (!strcmp(argv[0], "mouse") && (argc == 4)) {
        /* mouse <dx> <dy> <buttons> */
        /* Mouse devices discard input unless the host UI has captured the
           pointer; mouse_automation lets ours through without touching the
           UI's capture state, so a visible window keeps working normally. */
        mouse_automation = 1;
        /* With a tablet configured as well, input goes to one device at a
           time: this one is for the mouse. */
        if (mouse_both_enabled())
            mouse_input_mode = 0;
        mouse_scale(atoi(argv[1]), atoi(argv[2]));
        mouse_set_buttons_ex(atoi(argv[3]));
        respond_ok_time();
    } else if (!strcmp(argv[0], "joystick") && (argc == 2) && !strcmp(argv[1], "release")) {
        automation_joy_release();
        respond_ok_time();
    } else if (!strcmp(argv[0], "joystick") && (argc == 4)) {
        /* joystick <x> <y> <buttons>: gameport 0, slot 0. Axes are
           signed 16-bit values (0 centred); buttons is a bitmask starting
           at button 1. Like tablet, requires a joystick already configured
           in the configuration file and never changes joystick_type.
           While active, joystick_process() leaves slot 0 alone. */
        char         *end;
        long          x;
        long          y;
        int           ok      = 1;
        unsigned long buttons = 0;

        errno = 0;
        x     = strtol(argv[1], &end, 0);
        if ((end == argv[1]) || *end || (errno != 0) || (x < -32768) || (x > 32767))
            ok = 0;
        errno = 0;
        y     = strtol(argv[2], &end, 0);
        if ((end == argv[2]) || *end || (errno != 0) || (y < -32768) || (y > 32767))
            ok = 0;
        if (argv[3][0] == '-')
            ok = 0;
        else {
            errno   = 0;
            buttons = strtoul(argv[3], &end, 0);
            if ((end == argv[3]) || *end || (errno != 0) || (buttons > 0xffffffffUL))
                ok = 0;
        }
        if (!ok)
            respond_error("joystick takes x, y in -32768..32767 and a button bitmask");
        else if (joystick_type[0] == JS_TYPE_NONE)
            respond_error("no joystick configured");
        else if (joystick_get_axis_count(joystick_type[0]) < 2)
            respond_error("no two-axis joystick configured");
        else if (automation_paddle_owns[0])
            respond_error("virtual paddle 0 is driving gameport 0 slot 0");
        else {
            automation_joy_x       = (int) x;
            automation_joy_y       = (int) y;
            automation_joy_buttons = (uint32_t) buttons;
            automation_joy_active  = 1;
            automation_joy_apply();
            respond_ok_time();
        }
    } else if (!strcmp(argv[0], "paddle") && (argc == 2) && !strcmp(argv[1], "release")) {
        automation_paddle_release_all();
        respond_ok_time();
    } else if (!strcmp(argv[0], "paddle") && (argc == 3) && !strcmp(argv[1], "release")) {
        long n;
        if (!joy_parse_range(argv[2], 0, 3, &n))
            respond_error("paddle release takes an index in 0..3");
        else {
            automation_paddle_clear((int) n);
            respond_ok_time();
        }
    } else if (!strcmp(argv[0], "paddle") && (argc == 4)) {
        /* paddle <n> <axis> <button>: gameport 0, virtual paddle n (0..3 in
           knob order, mapped to slots 0, 2, 1, 3). Requires generic_paddle
           configured in config; never changes joystick_type. */
        long n, x, b;

        if (!joy_parse_range(argv[1], 0, 3, &n) || !joy_parse_range(argv[2], -32768, 32767, &x) ||
            !joy_parse_range(argv[3], 0, 1, &b))
            respond_error("paddle takes index 0..3, axis -32768..32767 and button 0 or 1");
        else if (joystick_type[0] == JS_TYPE_NONE || strcmp(joystick_get_internal_name(joystick_type[0]), "generic_paddle") != 0)
            respond_error("no paddle configured");
        else if ((paddle_slot_map[n] == 0) && automation_joy_active)
            respond_error("virtual joystick is driving gameport 0 slot 0");
        else if (paddle_slot_map[n] >= joystick_get_max_joysticks(joystick_type[0]))
            respond_error("paddle slot is outside the configured joystick count");
        else {
            automation_paddle_x[n]    = (int) x;
            automation_paddle_btn[n]  = (uint8_t) b;
            automation_paddle_owns[n] = 1;
            automation_paddle_apply_knob((int) n);
            respond_ok_time();
        }
    } else if (!strcmp(argv[0], "tablet") && ((argc == 4) || ((argc == 2) && !strcmp(argv[1], "out")))) {
        /* tablet <x> <y> <buttons>: the pen (or finger) at pixel x,y of the
           last frame, as screenshots have it; tablet out: lifted away. For
           the configured tablet, touch screen or light pen; a mouse, if one
           is configured too, keeps getting the mouse command. */
        if (!tablet_type)
            respond_error("no tablet configured");
        else if (argc == 2) {
            mouse_set_buttons_ex(0);
            mouse_set_input_monitor(NULL);
            respond_ok_time();
        } else if (!frame_w || !frame_h)
            respond_error("no frame rendered yet");
        else {
            double x = (atof(argv[1]) + 0.5) / frame_w;
            double y = (atof(argv[2]) + 0.5) / frame_h;

            mouse_automation = 1;
            if (mouse_input_mode == 0)
                mouse_input_mode = 1;
            mouse_x_abs               = (x < 0.0) ? 0.0 : ((x > 1.0) ? 1.0 : x);
            mouse_y_abs               = (y < 0.0) ? 0.0 : ((y > 1.0) ? 1.0 : y);
            mouse_set_input_monitor(video_primary_monitor);
            mouse_set_buttons_ex(atoi(argv[3]));
            respond_ok_time();
        }
    } else if (!strcmp(argv[0], "screenshot")) {
        /* screenshot <path>: write a PNG file on this machine.
           screenshot: return the PNG base64-encoded in the reply (works over TCP). */
        int ok;
        thread_wait_mutex(frame_mutex);
        ok       = (argc >= 2) ? write_png(rest[1]) : encode_png(&png_out);
        resp.len = 0;
        if (ok) {
            sb_printf(&resp, "{\"ok\":true,\"w\":%d,\"h\":%d,\"ms\":%llu,\"frames\":%llu",
                      frame_w, frame_h, (unsigned long long) emu_ms, (unsigned long long) frame_count);
            if (argc < 2) {
                sb_printf(&resp, ",\"png\":\"");
                sb_base64(&resp, (const uint8_t *) png_out.buf, png_out.len);
                sb_printf(&resp, "\"");
            }
            sb_printf(&resp, "}");
        }
        thread_release_mutex(frame_mutex);
        if (!ok)
            respond_error(frame_buf ? "could not write file" : "no frame rendered yet");
    } else if (!strcmp(argv[0], "record") && (argc >= 2)) {
        /* record start <interval_ms> [<dir>] | record stop | record pull [<max_frames>] */
        if (!strcmp(argv[1], "stop")) {
            thread_wait_mutex(frame_mutex);
            rec_interval = 0;
            if (rec_log) {
                fclose(rec_log);
                rec_log = NULL;
            }
            resp.len     = 0;
            sb_printf(&resp, "{\"ok\":true,\"frames\":%u}", rec_frames);
            thread_release_mutex(frame_mutex);
        } else if (!strcmp(argv[1], "start") && (argc >= 3) && (atoi(argv[2]) > 0)) {
            /* With a directory, frames are written there; without one, they
               wait in memory for record pull. */
            thread_wait_mutex(frame_mutex);
            snprintf(rec_dir, sizeof(rec_dir), "%s", (argc >= 4) ? rest[3] : "");
            rec_interval = atoi(argv[2]);
            rec_next_ms  = emu_ms;
            rec_frames   = 0;
            rec_tsc0     = (uint64_t) tsc;
            rec_q_clear();
            if (rec_log) {
                fclose(rec_log);
                rec_log = NULL;
            }
            if (rec_dir[0]) {
                char fn[1100];

                snprintf(fn, sizeof(fn), "%s/frames.jsonl", rec_dir);
                rec_log = plat_fopen(fn, "w");
            }
            thread_release_mutex(frame_mutex);
            respond_ok_time();
        } else if (!strcmp(argv[1], "pull") && (argc <= 3)) {
            /* The frames recorded in memory since the last pull, oldest first,
               each with its stamps, size, key flag and zstd data (RGB24, XORed
               with the frame before unless key); lost counts frames skipped
               because the queue was full. Works after record stop. */
            size_t n = (argc == 3) ? strtoul(argv[2], NULL, 0) : 32;

            thread_wait_mutex(frame_mutex);
            if (n > rec_q_len)
                n = rec_q_len;
            resp.len = 0;
            sb_printf(&resp, "{\"ok\":true,\"ms\":%llu,\"recording\":%s,\"lost\":%llu,\"pending\":%llu,\"frames\":[",
                      (unsigned long long) emu_ms, rec_interval ? "true" : "false", (unsigned long long) rec_lost,
                      (unsigned long long) (rec_q_len - n));
            for (size_t i = 0; i < n; i++) {
                rec_item_t *it = &rec_q[rec_q_head];

                sb_printf(&resp, "%s{%s,\"w\":%d,\"h\":%d,\"key\":%s,\"zstd\":\"", i ? "," : "", it->stamp, it->w,
                          it->h, it->key ? "true" : "false");
                sb_base64(&resp, it->data, it->len);
                sb_printf(&resp, "\"}");
                rec_q_drop_oldest();
            }
            sb_printf(&resp, "]}");
            thread_release_mutex(frame_mutex);
        } else
            respond_error("usage: record start <interval_ms> [<dir>] | record stop | record pull [<max_frames>]");
    } else if (!strcmp(argv[0], "info") && (argc == 1)) {
        cmd_info();
    } else if (!strcmp(argv[0], "info") && (argc == 2)) {
        cmd_info_part(argv[1]);
    } else if (!strcmp(argv[0], "svgaregs") && (argc == 1)) {
        cmd_svgaregs();
    } else if (!strcmp(argv[0], "text")) {
        cmd_text();
    } else if (!strcmp(argv[0], "timing") && (argc == 1)) {
        cmd_timing();
    } else if (!strcmp(argv[0], "memr") && (argc >= 3) && (argc <= 5)) {
        uint32_t addr = strtoul(argv[1], NULL, 0);
        int      len  = atoi(argv[2]);
        int      view;
        int      width;
        int      i;
        uint8_t *buf;
        if (!mem_options(argc, argv, &view, &width)) {
            respond_error("options are a view (bus, cpu, normal, smm, linear) and a width (1, 2, 4)");
        } else if ((len <= 0) || (len > MEM_MAX) || (len % width)) {
            respond_error("length out of range, or not a multiple of the width");
        } else {
            buf = malloc(len);
            for (i = 0; i < len; i += width) {
                uint32_t val;
                if (!mem_access(view, addr + i, width, 0, &val))
                    break;
                for (int j = 0; j < width; j++)
                    buf[i + j] = val >> (j << 3);
            }
            if (i < len) {
                char msg[64];
                snprintf(msg, sizeof(msg), "no page at linear 0x%08X", addr + i);
                respond_error(msg);
            } else {
                resp.len = 0;
                sb_printf(&resp, "{\"ok\":true,\"addr\":%u,\"data\":\"", addr);
                sb_hex(&resp, buf, len);
                sb_printf(&resp, "\"}");
            }
            free(buf);
        }
    } else if (!strcmp(argv[0], "memw") && (argc >= 3) && (argc <= 5)) {
        uint32_t addr = strtoul(argv[1], NULL, 0);
        uint8_t *buf  = malloc(strlen(argv[2]) / 2 + 1);
        int      len  = parse_hex_bytes(argv[2], buf, strlen(argv[2]) / 2 + 1);
        int      view;
        int      width;
        int      i;
        if (!mem_options(argc, argv, &view, &width)) {
            respond_error("options are a view (bus, cpu, normal, smm, linear) and a width (1, 2, 4)");
        } else if ((len <= 0) || (len % width)) {
            respond_error("bad hex bytes, or not a multiple of the width");
        } else {
            for (i = 0; i < len; i += width) {
                uint32_t val = 0;
                for (int j = 0; j < width; j++)
                    val |= (uint32_t) buf[i + j] << (j << 3);
                if (!mem_access(view, addr + i, width, 1, &val))
                    break;
            }
            if (i < len) {
                char msg[80];
                snprintf(msg, sizeof(msg), "no page at linear 0x%08X; %d bytes written", addr + i, i);
                respond_error(msg);
            } else
                respond_ok_time();
        }
        free(buf);
    } else if (!strcmp(argv[0], "inttrace") && (argc >= 2)) {
        cmd_inttrace(argc, argv);
    } else if (!strcmp(argv[0], "iolog") && (argc >= 2)) {
        cmd_iolog(argc, argv);
    } else if (!strcmp(argv[0], "ior") && ((argc == 3) || (argc == 4))) {
        uint32_t port  = strtoul(argv[1], NULL, 0);
        int      width = atoi(argv[2]);
        int      count = (argc == 4) ? atoi(argv[3]) : 1;
        if ((port > 0xffff) || ((width != 1) && (width != 2) && (width != 4)) || (count <= 0) || ((count * width) > MEM_MAX)) {
            respond_error("port, width (1, 2, 4) or count out of range");
        } else {
            int saved = cycles;
            resp.len  = 0;
            sb_printf(&resp, "{\"ok\":true,\"port\":%u,\"values\":[", port);
            /* Successive ports, as INS with the direction flag clear. */
            for (int i = 0; i < count; i++) {
                uint16_t p = port + (i * width);
                uint32_t v = (width == 4) ? inl(p) : ((width == 2) ? inw(p) : inb(p));
                sb_printf(&resp, "%s%u", i ? "," : "", v);
            }
            sb_printf(&resp, "]}");
            cycles = saved;
        }
    } else if (!strcmp(argv[0], "iow") && (argc >= 4)) {
        uint32_t port  = strtoul(argv[1], NULL, 0);
        int      width = atoi(argv[2]);
        if ((port > 0xffff) || ((width != 1) && (width != 2) && (width != 4))) {
            respond_error("port or width (1, 2, 4) out of range");
        } else {
            int saved = cycles;
            /* Each value to the next port up, as OUTS would. A request
               holds at most 13 values; send more requests for more. */
            for (int i = 3; i < argc; i++) {
                uint16_t p = port + ((i - 3) * width);
                uint32_t v = strtoul(argv[i], NULL, 0);
                if (width == 4)
                    outl(p, v);
                else if (width == 2)
                    outw(p, v);
                else
                    outb(p, v);
            }
            cycles = saved;
            respond_ok_time();
        }
    } else if ((!strcmp(argv[0], "pcir") && (argc >= 5) && (argc <= 7)) || (!strcmp(argv[0], "pciw") && ((argc == 6) || (argc == 7)))) {
        int      write = !strcmp(argv[0], "pciw");
        uint32_t bus   = strtoul(argv[1], NULL, 0);
        uint32_t dev   = strtoul(argv[2], NULL, 0);
        uint32_t func  = strtoul(argv[3], NULL, 0);
        uint32_t reg   = strtoul(argv[4], NULL, 0);
        uint8_t  buf[256];
        int      len   = write ? parse_hex_bytes(argv[5], buf, sizeof(buf)) : ((argc >= 6) ? atoi(argv[5]) : 4);
        int      width = (argc == 7) ? atoi(argv[6]) : 1;
        int      present = 0;
        if ((bus > 255) || (dev > 31) || (func > 7) || (reg > 255) || ((width != 1) && (width != 2) && (width != 4))) {
            respond_error("bus, device, function, register or width (1, 2, 4) out of range");
        } else if ((len <= 0) || ((reg + len) > 256) || (len % width)) {
            respond_error("length past the 256-byte configuration space, or not a multiple of the width");
        } else {
            int saved = cycles;
            for (int i = 0; i < len; i += width) {
                if (write)
                    present = pci_config_write(bus, dev, func, reg + i, width, buf + i);
                else
                    present = pci_config_read(bus, dev, func, reg + i, width, buf + i);
            }
            cycles = saved;
            resp.len = 0;
            sb_printf(&resp, "{\"ok\":true,\"present\":%s", present ? "true" : "false");
            if (!write) {
                sb_printf(&resp, ",\"data\":\"");
                sb_hex(&resp, buf, len);
                sb_printf(&resp, "\"");
            }
            sb_printf(&resp, "}");
        }
    } else if (!strcmp(argv[0], "regs")) {
        static const char *names[8] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
        resp.len                    = 0;
        sb_printf(&resp, "{\"ok\":true");
        for (int i = 0; i < 8; i++)
            sb_printf(&resp, ",\"%s\":%u", names[i], cpu_state.regs[i].l);
        sb_printf(&resp, ",\"eip\":%u,\"eflags\":%u,\"cs\":%u,\"ds\":%u,\"es\":%u,\"ss\":%u,\"fs\":%u,\"gs\":%u,\"cs_base\":%u,\"cr0\":%u",
                  cpu_state.pc, ((uint32_t) cpu_state.eflags << 16) | cpu_state.flags,
                  cpu_state.seg_cs.seg, cpu_state.seg_ds.seg, cpu_state.seg_es.seg,
                  cpu_state.seg_ss.seg, cpu_state.seg_fs.seg, cpu_state.seg_gs.seg,
                  cpu_state.seg_cs.base, cr0);
        if (is286) {
            /* The descriptor caches: what the CPU uses, which may no longer
               match the descriptor tables (unreal mode, say). */
            sb_printf(&resp, ",\"cs_limit\":%u,\"cs_ar\":%u", cpu_state.seg_cs.limit,
                      cpu_state.seg_cs.access | (cpu_state.seg_cs.ar_high << 8));
            sb_seg(&resp, "ds", &cpu_state.seg_ds, 0, 1);
            sb_seg(&resp, "es", &cpu_state.seg_es, 0, 1);
            sb_seg(&resp, "ss", &cpu_state.seg_ss, 0, 1);
            if (is386) {
                sb_seg(&resp, "fs", &cpu_state.seg_fs, 0, 1);
                sb_seg(&resp, "gs", &cpu_state.seg_gs, 0, 1);
            }
            sb_seg(&resp, "gdtr", &gdt, 0, 0);
            sb_seg(&resp, "idtr", &idt, 0, 0);
            sb_seg(&resp, "ldtr", &ldt, 1, 1);
            sb_seg(&resp, "tr", &tr, 1, 1);
            sb_printf(&resp, ",\"cpl\":%u", (cr0 & 1) ? ((cpu_state.eflags & VM_FLAG) ? 3 : CPL) : 0);
        }
        if (is386) {
            sb_printf(&resp, ",\"cr2\":%u,\"cr3\":%u", cr2, cr3);
            for (int i = 0; i < 8; i++) {
                if ((i != 4) && (i != 5))
                    sb_printf(&resp, ",\"dr%d\":%u", i, dr[i]);
            }
            sb_printf(&resp, ",\"smm\":%d", !!in_smm);
        }
        if (cpu_has_feature(CPU_FEATURE_CR4))
            sb_printf(&resp, ",\"cr4\":%u", cr4);
        if (cpu_has_feature(CPU_FEATURE_RDTSC))
            sb_printf(&resp, ",\"tsc\":%llu", (unsigned long long) tsc);
        sb_printf(&resp, "}");
    } else if (!strcmp(argv[0], "fpu")) {
        if (!hasfpu) {
            respond_error("no FPU");
        } else {
            uint16_t cw, sw, tw;
            int      top;

            if (fpu_softfloat) {
                cw  = i387_get_control_word();
                sw  = i387_get_status_word();
                tw  = fpu_state.tag;
                top = fpu_state.tos & 7;
            } else {
                cw  = cpu_state.npxc;
                sw  = (cpu_state.npxs & 0xc7ff) | ((cpu_state.TOP & 7) << 11);
                tw  = x87_gettag();
                top = cpu_state.TOP & 7;
            }
            resp.len = 0;
            sb_printf(&resp, "{\"ok\":true,\"fcw\":%u,\"fsw\":%u,\"ftw\":%u,\"top\":%d", cw, sw, tw, top);
            for (int i = 0; i < 8; i++) {
                uint16_t se;
                uint64_t signif;

                fpu_reg80((top + i) & 7, &se, &signif);
                sb_printf(&resp, ",\"st%d\":\"%04x%016llx\"", i, se, (unsigned long long) signif);
            }
            if (cpu_has_feature(CPU_FEATURE_MMX)) {
                for (int i = 0; i < 8; i++) {
                    uint16_t se;
                    uint64_t signif;

                    fpu_reg80(i, &se, &signif);
                    sb_printf(&resp, ",\"mm%d\":\"%016llx\"", i, (unsigned long long) signif);
                }
            }
            sb_printf(&resp, "}");
        }
    } else if (!strcmp(argv[0], "log") && (argc <= 3)) {
        cmd_log(argc, argv);
    } else if (!strcmp(argv[0], "media") && (argc == 3) && !strcmp(argv[1], "remove")) {
        cmd_media_remove(argv[2]);
    } else if (!strcmp(argv[0], "fdd") && (argc >= 3)) {
        /* fdd load <drive> <path> | fdd eject <drive> */
        int id = atoi(argv[2]);
        if ((id < 0) || (id >= FDD_NUM)) {
            respond_error("bad drive");
        } else if (!strcmp(argv[1], "eject")) {
            if (media_eject(MEDIA_FLOPPY, id) != MEDIA_OK)
                respond_error("no drive");
            else
                respond_ok_time();
        } else if (!strcmp(argv[1], "load") && (argc >= 4)) {
            media_status_t       st;
            const media_result_t ret = media_mount(MEDIA_FLOPPY, id, rest[3], 0, &st);
            if (ret == MEDIA_ERR_FOLDER)
                respond_error("could not build a floppy from the folder or archive");
            else if (ret == MEDIA_ERR_PLAYLIST)
                respond_error("cannot read the playlist, or it lists no images");
            else if (ret == MEDIA_ERR_LOAD)
                respond_error("cannot load the image; the log says why");
            else if (ret != MEDIA_OK)
                respond_error("no drive");
            else
                respond_ok_left_out(st.left_out);
        } else
            respond_error("usage: fdd load <drive> <path> | fdd eject <drive>");
    } else if (!strcmp(argv[0], "cd") && (argc >= 3)) {
        /* cd load <drive> <path> | cd eject <drive> */
        int id = atoi(argv[2]);
        if ((id < 0) || (id >= CDROM_NUM)) {
            respond_error("bad drive");
        } else if (!strcmp(argv[1], "eject")) {
            if (media_eject(MEDIA_CDROM, id) != MEDIA_OK)
                respond_error("no drive");
            else
                respond_ok_time();
        } else if (!strcmp(argv[1], "load") && (argc >= 4)) {
            const media_result_t ret = media_mount(MEDIA_CDROM, id, rest[3], 0, NULL);
            if (ret == MEDIA_OK)
                respond_ok_time();
            else if (ret == MEDIA_ERR_PLAYLIST)
                respond_error("cannot read the playlist, or it lists no images");
            else if (ret == MEDIA_ERR_LOAD)
                respond_error("cannot load the image; the log says why");
            else
                respond_error("no drive");
        } else
            respond_error("usage: cd load <drive> <path> | cd eject <drive>");
    } else if (!strcmp(argv[0], "rdisk") && (argc >= 3)) {
        /* rdisk load <drive> <path> | rdisk eject <drive> */
        int      id  = atoi(argv[2]);
        rdisk_t *dev = ((id >= 0) && (id < RDISK_NUM)) ? (rdisk_t *) rdisk_drives[id].priv : NULL;
        if (!dev) {
            respond_error("bad drive");
        } else if (!strcmp(argv[1], "eject")) {
            media_eject(MEDIA_RDISK, id);
            respond_ok_time();
        } else if (!strcmp(argv[1], "load") && (argc >= 4)) {
            media_status_t       st;
            const media_result_t ret = media_mount(MEDIA_RDISK, id, rest[3], 0, &st);
            if (ret == MEDIA_ERR_FOLDER)
                respond_error("could not build a removable disk from the folder or archive");
            else if (ret == MEDIA_ERR_PLAYLIST)
                respond_error("cannot read the playlist, or it lists no images");
            else if (ret == MEDIA_OK)
                respond_ok_left_out(st.left_out);
            else
                respond_error("cannot load the image; the log says why");
        } else
            respond_error("usage: rdisk load <drive> <path> | rdisk eject <drive>");
    } else if (!strcmp(argv[0], "mo") && (argc >= 3)) {
        /* mo load <drive> <path> | mo eject <drive> */
        int   id  = atoi(argv[2]);
        mo_t *dev = ((id >= 0) && (id < MO_NUM)) ? (mo_t *) mo_drives[id].priv : NULL;
        if (!dev) {
            respond_error("bad drive");
        } else if (!strcmp(argv[1], "eject")) {
            media_eject(MEDIA_MO, id);
            respond_ok_time();
        } else if (!strcmp(argv[1], "load") && (argc >= 4)) {
            media_status_t       st;
            const media_result_t ret = media_mount(MEDIA_MO, id, rest[3], 0, &st);
            if (ret == MEDIA_ERR_FOLDER)
                respond_error("could not build an M.O. disk from the folder or archive");
            else if (ret == MEDIA_ERR_PLAYLIST)
                respond_error("cannot read the playlist, or it lists no images");
            else if (ret == MEDIA_OK)
                respond_ok_left_out(st.left_out);
            else
                respond_error("cannot load the image; the log says why");
        } else
            respond_error("usage: mo load <drive> <path> | mo eject <drive>");
    } else if (!strcmp(argv[0], "tape") && (argc >= 3)) {
        /* tape load <drive> <path> | tape eject <drive> */
        char      *end;
        const long id = strtol(argv[2], &end, 0);
        if ((end == argv[2]) || *end || (id < 0) || (id >= TAPE_NUM)) {
            respond_error("bad drive");
        } else if (!strcmp(argv[1], "eject")) {
            if (media_eject(MEDIA_TAPE, (int) id) != MEDIA_OK)
                respond_error("no drive");
            else
                respond_ok_time();
        } else if (!strcmp(argv[1], "load") && (argc >= 4)) {
            const media_result_t ret = media_mount(MEDIA_TAPE, (int) id, rest[3], 0, NULL);
            if (ret == MEDIA_OK)
                respond_ok_time();
            else if (ret == MEDIA_ERR_PLAYLIST)
                respond_error("cannot read the playlist, or it lists no images");
            else if (ret == MEDIA_ERR_NO_DEVICE)
                respond_error("no drive");
            else
                respond_error("cannot load the image; the log says why");
        } else
            respond_error("usage: tape load <drive> <path> | tape eject <drive>");
    } else if (!strcmp(argv[0], "usb") && (argc >= 2)) {
        /* usb ports | usb plug <port> <path> | usb unplug <port> */
        if (!strcmp(argv[1], "ports")) {
            usb_port_info_t ports[USB_PORTS_MAX];
            int             n = usb_ports_get(ports, USB_PORTS_MAX);
            static const char *states[] = { "empty", "flash", "device", "off" };
            respond_ok_time();
            resp.len--; /* reopen the object */
            sb_printf(&resp, ",\"ports\":[");
            for (int k = 0; k < n; k++) {
                sb_printf(&resp, "%s{\"port\":", k ? "," : "");
                sb_json_string(&resp, ports[k].label);
                sb_printf(&resp, ",\"state\":\"%s\"", ((ports[k].state >= 0) && (ports[k].state < 4)) ? states[ports[k].state] : "?");
                if (ports[k].state == USB_PORT_FLASH) {
                    sb_printf(&resp, ",\"image\":");
                    sb_json_string(&resp, ports[k].image);
                    sb_printf(&resp, ",\"wp\":%s,\"online\":%s", ports[k].wp ? "true" : "false", ports[k].online ? "true" : "false");
                } else if (ports[k].state == USB_PORT_DEVICE) {
                    sb_printf(&resp, ",\"device\":");
                    sb_json_string(&resp, ports[k].name);
                }
                sb_printf(&resp, "}");
            }
            sb_printf(&resp, "]}");
        } else if (!strcmp(argv[1], "unplug") && (argc >= 3)) {
            usb_port_flash_want(argv[2], NULL, 0);
            respond_ok_time();
        } else if (!strcmp(argv[1], "plug") && (argc >= 4)) {
            char *path     = rest[3];
            int   wp       = !strncmp(path, "wp://", 5);
            int   left_out = 0;
            int   result   = FAT_IMAGE_OK;
            if (fat_image_is_source(path + wp * 5))
                result = usb_flash_prepare_folder(path + wp * 5, &left_out);
            if (result != FAT_IMAGE_OK) {
                respond_error("could not build a flash drive from the folder or archive");
            } else {
                usb_port_flash_want(argv[2], path + wp * 5, wp);
                respond_ok_left_out(left_out);
            }
        } else
            respond_error("usage: usb ports | usb plug <port> <path> | usb unplug <port>");
    } else if (!strcmp(argv[0], "pccard") && (argc >= 3)) {
        /* pccard <a-d> eject | card <internal name> | cf <image path>: the PC Card status bar menu.
           C and D exist only when a second controller (a docked 380D's PCI1131) owns them. */
        const int s = (strlen(argv[1]) == 1) ? ((argv[1][0] | 0x20) - 'a') : -1;
        if ((s < 0) || (s >= pcmcia_socket_count()) || !pcmcia_slots_active())
            respond_error("no PC Card slots, or no such socket (a and b; c and d only when docked)");
        else if (!strcmp(argv[2], "eject") && (argc == 3)) {
            pcmcia_request_card(s, 0);
            respond_ok_time();
        } else if (!strcmp(argv[2], "card") && (argc == 4)) {
            const int type = pcmcia_card_get_from_internal_name(argv[3]);
            if (type <= 0)
                respond_error("unknown card");
            else if (!pcmcia_card_fits_socket(type, s))
                respond_error("a CardBus card needs a CardBus socket (c or d, docked)");
            else {
                pcmcia_request_card(s, type);
                respond_ok_time();
            }
        } else if (!strcmp(argv[2], "cf") && (argc >= 4)) {
            if (pcmcia_cf_insert_image(s, rest[3], 0))
                respond_ok_time();
            else
                respond_error("cannot use the image");
        } else
            respond_error("usage: pccard <a-d> eject | card <internal name> | cf <image path>");
    } else if (!strcmp(argv[0], "net") && (argc == 4) && !strcmp(argv[1], "link") &&
               (!strcmp(argv[3], "on") || !strcmp(argv[3], "off"))) {
        /* net link <card> on|off: "Connected" in the network card's status bar menu */
        char     *end;
        const long id = strtol(argv[2], &end, 0);
        const int on = !strcmp(argv[3], "on");
        if ((end == argv[2]) || *end || (id < 0) || (id >= NET_CARD_MAX) || !network_dev_available((int) id))
            respond_error("no such network card");
        else {
            network_connect((int) id, on);
            ui_sb_update_icon_state(SB_NETWORK | (int) id, !on);
            config_save();
            respond_ok_time();
        }
    } else if (!strcmp(argv[0], "reset") && (argc == 2) && !strcmp(argv[1], "hard")) {
        pc_reset_hard();
        respond_ok_time();
    } else if (!strcmp(argv[0], "reset") && (argc == 2) && !strcmp(argv[1], "cad")) {
        pc_send_cad();
        respond_ok_time();
    } else if (!strcmp(argv[0], "quit") && (argc == 1)) {
        respond_ok_time();
        complete();
        plat_power_off();
        return;
    } else if (!strcmp(argv[0], "quit") && (argc == 3) && !strcmp(argv[1], "soft")
               && !strcmp(argv[2], "strict") && (machine_power_button_type() < 0)) {
        respond_error("this machine has no power button");
    } else if (!strcmp(argv[0], "quit") && ((argc == 2) || ((argc == 3) && !strcmp(argv[2], "strict")))
               && !strcmp(argv[1], "soft")) {
        respond_ok_time();
        complete();
        /* Commands run on the CPU thread, at a safe point (automation_poll()). */
        if (machine_power_button_type() >= 0)
            machine_power_button_press();
        else
            plat_power_off();
        return;
    } else {
        respond_error("unknown command or wrong arguments");
    }

    complete();
}

void
automation_poll(void)
{
    if (!enabled || (cmd != CMD_NONE) || !atomic_load(&req_pending))
        return;

    handle_request(req_line);
}

static int
cmd_is_wait(void)
{
    return (cmd == CMD_WAIT_TEXT) || (cmd == CMD_WAIT_MEM) || (cmd == CMD_WAIT_SOUND) || (cmd == CMD_WAIT_SILENCE) ||
           (cmd == CMD_WAIT_SERIAL);
}

void
automation_quantum(void)
{
    if (!enabled)
        return;

    automation_joy_apply();
    automation_paddle_apply();

#ifdef USE_GDBSTUB
    /* While the GDB stub has the CPU stopped, no emulated time passes. A timed
       command would never finish, so it ends here. */
    static uint64_t last_tsc;
    if ((gdbstub_step != GDBSTUB_EXEC) && (tsc == last_tsc)) {
        if (cmd != CMD_NONE)
            end_timed_stopped(cmd_is_wait() ? 0 : -1, "debugger");
        return;
    }
    last_tsc = tsc;
#endif

    emu_ms += force_10ms ? 10 : 1;

    if (cmd == CMD_NONE)
        return;

    /* The guest went to sleep: no emulated time passes until something
       wakes it, so the command could never end. */
    if (runctl_pause_reasons() & RUN_PAUSE_SLEEP) {
        end_timed_stopped(cmd_is_wait() ? 0 : -1, "sleep");
        return;
    }

    if (cmd == CMD_KEYS) {
        if (emu_ms < key_next_ms)
            return;
        if (key_head == key_count) {
            end_timed(-1);
            return;
        }
        keyboard_input_automation(key_queue[key_head].down, key_queue[key_head].scan);
        key_head++;
        key_next_ms = emu_ms + KEY_GAP_MS;
    } else if ((cmd == CMD_WAIT_TEXT) || (cmd == CMD_WAIT_MEM) || (cmd == CMD_WAIT_SERIAL)) {
        if (wait_satisfied())
            end_timed(1);
        else if (emu_ms >= cmd_deadline)
            end_timed(0);
    } else if ((cmd == CMD_WAIT_SOUND) || (cmd == CMD_WAIT_SILENCE)) {
        if (aud_wait_done())
            end_timed(1);
        else if (emu_ms >= cmd_deadline)
            end_timed(0);
        else
            timed_extra[0] = '\0';
    } else if (emu_ms >= cmd_deadline)
        end_timed(-1);
}

/* ---- Listener thread ---- */

static int
write_all(sock_t fd, const char *buf, size_t len)
{
    while (len) {
        int n = send(fd, buf, (int) len, 0);
        if (n < 0) {
#ifndef _WIN32
            if (errno == EINTR)
                continue;
#endif
            return 0;
        }
        buf += n;
        len -= n;
    }
    return 1;
}

/* Compare without an early exit, so timing reveals nothing about the token. */
static int
token_matches(const char *given)
{
    size_t        len  = strlen(token);
    unsigned char diff = (strlen(given) != len);

    for (size_t i = 0; i < len; i++)
        diff |= (unsigned char) (given[i] ^ token[i]) | (unsigned char) !given[i];
    return !diff;
}

static void
automation_thread(UNUSED(void *priv))
{
    static char inbuf[REQ_MAX];
    size_t      inlen;
    int         authed;

    while (enabled) {
        client_fd = accept(listen_fd, NULL, NULL);
        if (client_fd == SOCK_INVALID) {
#ifndef _WIN32
            if (errno == EINTR)
                continue;
#endif
            break;
        }
        automation_log("Automation: client connected\n");
        inlen  = 0;
        authed = !use_tcp || automation_insecure;

        while (enabled) {
            char *nl;
            int   n = client_recv(inbuf + inlen, (int) (sizeof(inbuf) - 1 - inlen));
            if (n <= 0) {
#ifndef _WIN32
                if ((n < 0) && (errno == EINTR))
                    continue;
#endif
                break;
            }
            inlen += n;
            inbuf[inlen] = '\0';

            while ((nl = memchr(inbuf, '\n', inlen))) {
                size_t linelen = nl - inbuf;
                *nl            = '\0';
                if (linelen && (inbuf[linelen - 1] == '\r'))
                    inbuf[linelen - 1] = '\0';

                if (!authed) {
                    /* TCP: the first line must be "auth <token>"; anything else ends the connection. */
                    if (!strncmp(inbuf, "auth ", 5) && token_matches(inbuf + 5)) {
                        authed                 = 1;
                        static const char ok[] = "{\"ok\":true,\"auth\":true}\n";
                        if (!write_all(client_fd, ok, strlen(ok)))
                            goto disconnect;
                    } else {
                        pclog("Automation: rejected a TCP client without a valid token\n");
                        static const char no[] = "{\"ok\":false,\"error\":\"authentication required\"}\n";
                        write_all(client_fd, no, strlen(no));
                        goto disconnect;
                    }
                } else if (automation_insecure && !strncmp(inbuf, "auth ", 5)) {
                    /* No token to check: accept the clients that send one anyway. */
                    static const char ok[] = "{\"ok\":true,\"auth\":true}\n";
                    if (!write_all(client_fd, ok, strlen(ok)))
                        goto disconnect;
                } else if (!strncmp(inbuf, "media put ", 10)) {
                    /* The file's bytes follow the line. */
                    size_t used;
                    if (!media_put(inbuf + 10, nl + 1, inlen - linelen - 1, &used))
                        goto disconnect;
                    linelen += used;
                } else {
                    if (!enabled)
                        goto disconnect;
                    strncpy(req_line, inbuf, sizeof(req_line) - 1);
                    req_line[sizeof(req_line) - 1] = '\0';
                    thread_reset_event(req_done);
                    atomic_store(&req_pending, 1);
                    /* Closing (on a fatal error, say) wakes us without a reply; if its wake-up came
                       just before the reset above, the flag still says so. */
                    while (enabled && thread_wait_event(req_done, 100))
                        ;

                    if (!enabled || !write_all(client_fd, resp.buf, resp.len) || !write_all(client_fd, "\n", 1))
                        goto disconnect;
                }

                inlen -= linelen + 1;
                memmove(inbuf, inbuf + linelen + 1, inlen);
            }

            if (inlen >= (sizeof(inbuf) - 1)) {
                /* Overlong request: drop it. */
                inlen = 0;
            }
        }
disconnect:
        if (fatal_msg[0]) {
            /* The reply to a request still waiting, or news for an idle client. */
            strbuf_t sb = { 0 };
            sb_printf(&sb, "{\"ok\":false,\"fatal\":true,\"error\":");
            sb_json_string(&sb, fatal_msg);
            sb_printf(&sb, "}\n");
            write_all(client_fd, sb.buf, sb.len);
            free(sb.buf);
        }
        automation_log("Automation: client disconnected\n");
        /* Abort a command left running on the CPU thread, between quanta,
           and wait for it before taking the next client, whose requests the
           CPU thread could otherwise handle first. */
        if (enabled) {
            atomic_store(&disconnect_pending, 1);
            runctl_call(disconnected, NULL);
            while (enabled && atomic_load(&disconnect_pending))
                plat_delay_ms(1);
        }
        sock_close(client_fd);
        client_fd = SOCK_INVALID;
    }
}

/* "unix:<path>", "tcp:[host:]port", or a bare value: a UNIX socket path, or
   a TCP port on Windows, which has no UNIX sockets here. */
static int
parse_endpoint(const char *spec)
{
    const char *rest = spec;
    const char *colon;

#ifdef _WIN32
    use_tcp = 1;
#else
    use_tcp = 0;
#endif
    if (!strncmp(spec, "unix:", 5)) {
        use_tcp = 0;
        rest    = spec + 5;
    } else if (!strncmp(spec, "tcp:", 4)) {
        use_tcp = 1;
        rest    = spec + 4;
    }

    if (!use_tcp) {
#ifdef _WIN32
        pclog("Automation: UNIX sockets are not supported on Windows; use tcp:[host:]port\n");
        return 0;
#else
        snprintf(unix_path, sizeof(unix_path), "%s", rest);
        return unix_path[0] != '\0';
#endif
    }

    colon                = strrchr(rest, ':');
    const char *port     = colon ? colon + 1 : rest;
    size_t      host_len = colon ? (size_t) (colon - rest) : 0;

    if ((strlen(port) >= sizeof(tcp_port)) || (host_len >= sizeof(tcp_host)))
        return 0;
    strcpy(tcp_port, port);
    if (colon) {
        memcpy(tcp_host, rest, host_len);
        tcp_host[host_len] = '\0';
    } else
        strcpy(tcp_host, "127.0.0.1");
    return tcp_host[0] && atoi(tcp_port) > 0;
}

static int
is_loopback(const struct sockaddr *sa)
{
    if (sa->sa_family == AF_INET)
        return (ntohl(((const struct sockaddr_in *) sa)->sin_addr.s_addr) >> 24) == 127;
    if (sa->sa_family == AF_INET6) {
        static const unsigned char lo[16] = { [15] = 1 };
        return !memcmp(&((const struct sockaddr_in6 *) sa)->sin6_addr, lo, 16);
    }
    return 0;
}

static int
make_token(void)
{
    unsigned char bytes[32];

#ifdef _WIN32
    for (int i = 0; i < 32; i += 4) {
        unsigned int v;
        if (rand_s(&v))
            return 0;
        memcpy(bytes + i, &v, 4);
    }
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f)
        return 0;
    size_t got = fread(bytes, 1, sizeof(bytes), f);
    fclose(f);
    if (got != sizeof(bytes))
        return 0;
#endif
    for (int i = 0; i < 32; i++)
        sprintf(token + (i * 2), "%02x", bytes[i]);
    return 1;
}

/* Owner-only on POSIX; on Windows the file inherits the folder's permissions. */
static int
write_token_file(void)
{
    FILE *f;

    if (!automation_token_file[0]) {
        static const char name[] = "automation.token";
        if ((strlen(usr_path) + sizeof(name)) > sizeof(automation_token_file))
            return 0;
        strcpy(automation_token_file, usr_path);
        strcat(automation_token_file, name);
    }
#ifdef _WIN32
    f = plat_fopen(automation_token_file, "wb");
#else
    int fd = open(automation_token_file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return 0;
    fchmod(fd, 0600);
    f = fdopen(fd, "wb");
#endif
    if (!f)
        return 0;
    fprintf(f, "%s\n", token);
    fclose(f);
    return 1;
}

static int
listen_tcp(void)
{
    struct addrinfo  hints;
    struct addrinfo *res = NULL;
    int              one = 1;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags    = AI_PASSIVE;
    if (getaddrinfo(tcp_host, tcp_port, &hints, &res) || !res) {
        pclog("Automation: cannot resolve %s\n", tcp_host);
        return 0;
    }
    if (!is_loopback(res->ai_addr) && !automation_allow_remote) {
        pclog("Automation: refusing to listen on non-loopback address %s; "
              "pass --automation-allow-remote if you really want that\n",
              tcp_host);
        freeaddrinfo(res);
        return 0;
    }
    if (!is_loopback(res->ai_addr))
        pclog("Automation: WARNING: listening on %s; anyone who can reach it%s "
              "fully controls this machine, including its memory\n",
              tcp_host, automation_insecure ? "" : " and has the token");

    listen_fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (listen_fd == SOCK_INVALID) {
        freeaddrinfo(res);
        return 0;
    }
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, (const char *) &one, sizeof(one));
    if (bind(listen_fd, res->ai_addr, (int) res->ai_addrlen) || listen(listen_fd, 1)) {
        pclog("Automation: cannot listen on %s:%s\n", tcp_host, tcp_port);
        sock_close(listen_fd);
        listen_fd = SOCK_INVALID;
        freeaddrinfo(res);
        return 0;
    }
    freeaddrinfo(res);

    if (automation_insecure) {
        pclog("Automation: WARNING: insecure mode: TCP clients need no token\n");
        return 1;
    }
    if (!make_token() || !write_token_file()) {
        pclog("Automation: cannot create the token file %s\n", automation_token_file);
        sock_close(listen_fd);
        listen_fd = SOCK_INVALID;
        return 0;
    }
    return 1;
}

#ifndef _WIN32
static int
listen_unix(void)
{
    struct sockaddr_un addr;

    if (strlen(unix_path) >= sizeof(addr.sun_path)) {
        pclog("Automation: socket path too long: %s\n", unix_path);
        return 0;
    }
    listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd < 0)
        return 0;

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, unix_path);
    unlink(unix_path);

    /* Only this user may connect: create the socket owner-only, so there is
       no moment when it has the default permissions. */
    mode_t old_umask = umask(077);
    int    bound     = bind(listen_fd, (struct sockaddr *) &addr, sizeof(addr));
    umask(old_umask);
    if ((bound < 0) || (listen(listen_fd, 1) < 0)) {
        pclog("Automation: cannot listen on %s: %s\n", unix_path, strerror(errno));
        close(listen_fd);
        listen_fd = -1;
        return 0;
    }
    chmod(unix_path, 0600);
    return 1;
}
#endif

void
automation_init(void)
{
    if (!automation_path[0] || enabled)
        return;

    if (!parse_endpoint(automation_path)) {
        pclog("Automation: bad endpoint \"%s\"; use unix:<path> or tcp:[host:]port\n", automation_path);
        return;
    }

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) {
        pclog("Automation: WSAStartup failed\n");
        return;
    }
    if (!listen_tcp())
        return;
#else
    if (use_tcp ? !listen_tcp() : !listen_unix())
        return;
#endif

    resp.size   = 4096;
    resp.buf    = malloc(resp.size);
    resp.len    = 0;
    req_done    = thread_create_event();
    frame_mutex = thread_create_mutex();
    aud_mutex   = thread_create_mutex();
    enabled     = 1;
    if (automation_start_held)
        hold();

    listen_thread = thread_create_named(automation_thread, NULL, "automation");
    if (use_tcp && automation_insecure)
        pclog("Automation: listening on tcp:%s:%s (insecure: no token)%s\n", tcp_host, tcp_port,
              automation_start_held ? " (held)" : "");
    else if (use_tcp)
        pclog("Automation: listening on tcp:%s:%s (token %.8s..., in %s)%s\n", tcp_host, tcp_port, token,
              automation_token_file, automation_start_held ? " (held)" : "");
    else
        pclog("Automation: listening on unix:%s%s\n", unix_path, automation_start_held ? " (held)" : "");
}

void
automation_close(void)
{
    if (!enabled)
        return;

    if (aud_recording)
        aud_stop(NULL);
    enabled = 0;
    shutdown(listen_fd, SOCK_SHUT_RW);
    sock_close(listen_fd);
    listen_fd = SOCK_INVALID;
    if (client_fd != SOCK_INVALID)
        /* After a fatal error, leave the listener the way out, to send it. */
        shutdown(client_fd, fatal_msg[0] ? SOCK_SHUT_RD : SOCK_SHUT_RW);
    /* Release a listener that is waiting on the CPU thread, then let it finish. */
    thread_set_event(req_done);
    thread_wait(listen_thread);
    listen_thread = NULL;
#ifndef _WIN32
    if (!use_tcp)
        unlink(unix_path);
#endif
    if (use_tcp)
        remove(automation_token_file);
    automation_joy_release();
    automation_paddle_release_all();

    free(iolog_ring);
    iolog_ring          = NULL;
    automation_io_on    = 0;
    automation_io_reads = 0;
}

void
automation_fatal(const char *msg)
{
    if (!enabled)
        return;

    snprintf(fatal_msg, sizeof(fatal_msg), "%s", msg);
    automation_close();
}
