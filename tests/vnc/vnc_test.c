/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the VNC renderer with a client on a real socket.
 *
 * Authors: lotarkiss
 *
 *          Copyright 2026 lotarkiss.
 */
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <rfb/rfb.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/video.h>
#include <86box/mouse.h>
#include <86box/runctl.h>
#include <86box/vnc.h>

#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            exit(1);                                                \
        }                                                           \
    } while (0)

/* What vnc.c needs from the rest of 86Box. */
char       vm_name[1024] = "test";
double     mouse_x_abs;
double     mouse_y_abs;
monitor_t *video_primary_monitor;
void *(*video_copy)(void *__restrict, const void *__restrict, size_t) = memcpy;

static int paused;
static void (*blit)(int, int, int, int, monitor_t *);

void vnc_kbinput(int down, int k) { (void) down; (void) k; }
void mouse_set_buttons_ex(int b) { (void) b; }
void mouse_scale(int x, int y) { (void) x; (void) y; }
void mouse_clear_coords(void) { }
void mouse_clear_buttons(void) { }
void runctl_pause(run_pause_t reason) { paused |= reason; }
void runctl_resume(run_pause_t reason) { paused &= ~reason; }
void cgapal_rebuild_monitor(monitor_t *monitor) { (void) monitor; }
void video_setblit(void (*to)(int, int, int, int, monitor_t *)) { blit = to; }
void video_blit_complete_monitor(monitor_t *monitor) { (void) monitor; }
void video_screenshot_monitor(uint32_t *buf, int x, int y, int len, monitor_t *monitor)
{ (void) buf; (void) x; (void) y; (void) len; (void) monitor; }

static void
get(int s, void *to, size_t len)
{
    CHECK(recv(s, to, len, MSG_WAITALL) == (ssize_t) len);
}

static void
put(int s, const void *from, size_t len)
{
    CHECK(send(s, from, len, 0) == (ssize_t) len);
}

static int
get16(int s)
{
    uint8_t b[2];
    get(s, b, 2);
    return b[0] << 8 | b[1];
}

static int
dial(void)
{
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(5900) };
    struct timeval     limit = { .tv_sec = 10 };
    int                s     = socket(AF_INET, SOCK_STREAM, 0);

    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    CHECK(connect(s, (struct sockaddr *) &to, sizeof(to)) == 0);
    return s;
}

/* Returns the only security type that the server offers: 1 is none. */
static int
greet(int s)
{
    char    version[12];
    uint8_t security[2];

    get(s, version, 12);
    put(s, "RFB 003.008\n", 12);
    get(s, security, 2);
    CHECK(security[0] == 1);
    return security[1];
}

static uint32_t
expected(int x, int y)
{
    return (uint32_t) (x << 12 ^ y) & 0xffffff;
}

/* Ask for everything until the picture arrives, and check its size and its
   last pixel. Returns how often the size changed. */
static int
check_picture(int s, int *w, int *h)
{
    int changes = 0;

    for (;;) {
        uint8_t request[10] = { 3, 0, 0, 0, 0, 0, *w >> 8, *w, *h >> 8, *h };
        uint8_t head[2];
        int     sized = 0;
        int     area  = 0;

        put(s, request, sizeof(request));
        get(s, head, 2);
        CHECK(head[0] == 0);
        for (int rects = get16(s); rects > 0; rects--) {
            int     x  = get16(s);
            int     y  = get16(s);
            int     rw = get16(s);
            int     rh = get16(s);
            uint8_t encoding[4];

            get(s, encoding, 4);
            if (encoding[0] == 0xff) { /* DesktopSize */
                *w    = rw;
                *h    = rh;
                sized = 1;
                changes++;
                continue;
            }
            CHECK(x + rw <= *w && y + rh <= *h);
            uint32_t *pixels = malloc(rw * rh * 4);
            get(s, pixels, rw * rh * 4);
            CHECK((pixels[rw * rh - 1] & 0xffffff) == expected(x + rw - 1, y + rh - 1));
            free(pixels);
            area += rw * rh;
        }
        if (!sized && area == *w * *h)
            return changes;
    }
}

static void
test_resize(void)
{
    static const int sizes[][2] = { { 720, 400 }, { 1024, 768 }, { 320, 200 }, { 2048, 2048 }, { 640, 480 } };
    static const uint8_t encodings[] = { 2, 0, 0, 2, 0, 0, 0, 0, 0xff, 0xff, 0xff, 0x21 };
    uint8_t  init[24];
    char     name[256];
    int      w;
    int      h;
    int      s;

    CHECK(vnc_init(NULL));
    CHECK(paused);
    s = dial();
    CHECK(greet(s) == 1);
    put(s, "\1", 1);
    get(s, init, 4);
    put(s, "\1", 1);
    get(s, init, 24);
    CHECK(!paused);
    get(s, name, init[23]);
    w = init[0] << 8 | init[1];
    h = init[2] << 8 | init[3];
    put(s, encodings, sizeof(encodings));

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        /* The border of the screen is not part of the picture. */
        const int x = sizes[i][0] < 2048 ? 8 : 0;

        for (int row = 0; row < sizes[i][1]; row++)
            for (int col = 0; col < sizes[i][0]; col++)
                video_primary_monitor->target_buffer->line[row][x + col] = expected(col, row);
        blit(x, 0, sizes[i][0], sizes[i][1], video_primary_monitor);
        CHECK(check_picture(s, &w, &h) == 1);
        CHECK(w == sizes[i][0] && h == sizes[i][1]);
        blit(x, 0, sizes[i][0], sizes[i][1], video_primary_monitor);
        CHECK(check_picture(s, &w, &h) == 0);
    }
    close(s);
}

int
main(int argc, char **argv)
{
    static monitor_t monitor;
    static bitmap_t  bitmap;

    (void) argc;
    (void) argv;
    video_primary_monitor = &monitor;
    monitor.target_buffer = &bitmap;
    bitmap.dat            = calloc(2112 * 2112, sizeof(uint32_t));
    for (int row = 0; row < 2112; row++)
        bitmap.line[row] = &bitmap.dat[row * 2112];

    alarm(60);
    test_resize();
    return 0;
}
