/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unit tests for Qt QImageReader video input backend:
 * PNG/JPEG stills, looping GIF with unequal delays, alpha compositing,
 * letterboxing, corrupt/missing input, live replacement, and BT.601 UYVY bytes.
 */
#undef NDEBUG
#include <assert.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QThread>
#include <QTemporaryDir>
#include <QtPlugin>

#ifdef QT_STATIC
#    ifdef HAVE_QT_GIF_PLUGIN
Q_IMPORT_PLUGIN(QGifPlugin)
#    endif
#    ifdef HAVE_QT_JPEG_PLUGIN
Q_IMPORT_PLUGIN(QJpegPlugin)
#    endif
#endif

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/video.h>
#include <86box/thread.h>
#include <86box/vid_video_input.h>

uint64_t tsc            = 0;
uint64_t TIMER_USEC     = 1000;
int      machines_count = 0;
int64_t sound_in_line_lead_us(void) { return 0; }

extern "C" {
FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }

void pclog(const char *fmt, ...) { (void) fmt; }
static int stub_mutex;
mutex_t *thread_create_mutex(void) { return &stub_mutex; }
int thread_wait_mutex(mutex_t *) { return 1; }
int thread_release_mutex(mutex_t *) { return 1; }
ini_t config_get_ini(void) { return nullptr; }
ini_section_t ini_find_section(ini_t, const char *) { return nullptr; }
ini_section_t ini_find_or_create_section(ini_t, const char *) { return nullptr; }
char *ini_section_get_string(ini_section_t, const char *, char *def) { return def; }
int ini_section_get_int(ini_section_t, const char *, int def) { return def; }
void ini_section_set_string(ini_section_t, const char *, const char *) {}
void ini_section_set_int(ini_section_t, const char *, int) {}
void ini_section_delete_var(ini_section_t, const char *) {}
void ini_delete_section_if_empty(ini_t, ini_section_t) {}
void device_set_context(device_context_t *ctx, const device_t *, int) { memset(ctx, 0, sizeof(*ctx)); }
int device_available(const device_t *) { return 0; }
const device_t *machine_get_vid_device(int) { return nullptr; }
const device_t *video_card_getdevice(int) { return nullptr; }
}
const device_t voodoo_3_3500_agp_device          = { .name = "V3 3500", .internal_name = "v3_3500" };
const device_t s3_trio64vplus_pci_device       = { .name = "Trio64V+ PCI", .internal_name = "trio64vp_pci" };
const device_t s3_trio64vplus_vlb_device       = { .name = "Trio64V+ VLB", .internal_name = "trio64vp_vlb" };
const device_t gd5446_pci_device                 = { .name = "GD5446", .internal_name = "gd5446" };
const device_t gd5480_pci_device                 = { .name = "GD5480", .internal_name = "gd5480" };
}

#include "../../src/qt/qt_video_input.hpp"

/* Minimal valid looping 2x2 GIF89a with 2 frames:
 * Frame 0: red, delay = 40ms (4 centiseconds)
 * Frame 1: blue, delay = 160ms (16 centiseconds)
 * Netscape 2.0 loop extension = infinite (0). */
static const uint8_t kTestLoopGif[] = {
    'G','I','F','8','9','a',
    0x02,0x00, 0x02,0x00, 0x80, 0x00, 0x00,
    0xff,0x00,0x00, 0x00,0x00,0xff, /* GCT: idx0=red, idx1=blue */
    /* Netscape 2.0 Application Extension (loop=0 infinite) */
    0x21,0xff,0x0b, 'N','E','T','S','C','A','P','E','2','.','0', 0x03, 0x01, 0x00,0x00, 0x00,
    /* Frame 0: GCE delay = 4 (40ms) */
    0x21,0xf9,0x04, 0x00, 0x04,0x00, 0x00, 0x00,
    0x2c, 0x00,0x00, 0x00,0x00, 0x02,0x00, 0x02,0x00, 0x00,
    0x02, 0x03, 0x04, 0x8c, 0x02, 0x00, /* LZW min=2, 4 pixels of idx 0 */
    /* Frame 1: GCE delay = 16 (160ms) */
    0x21,0xf9,0x04, 0x00, 0x10,0x00, 0x00, 0x00,
    0x2c, 0x00,0x00, 0x00,0x00, 0x02,0x00, 0x02,0x00, 0x00,
    0x02, 0x03, 0x4c, 0x9c, 0x02, 0x00, /* LZW min=2, 4 pixels of idx 1 */
    0x3b
};

static void
check_bt601_uyvy_color(const QImage &img, uint8_t expU, uint8_t expY, uint8_t expV)
{
    const QByteArray uyvy = qt_video_input_image_to_uyvy(img, false);
    assert(uyvy.size() == static_cast<int>(VIDEO_INPUT_WIDTH * VIDEO_INPUT_NTSC_HEIGHT * 2u));
    const auto *p = reinterpret_cast<const uint8_t *>(uyvy.constData());
    /* Center pixel pair */
    const size_t off = (240u * VIDEO_INPUT_WIDTH + 320u) * 2u;
    assert(abs(static_cast<int>(p[off + 0]) - static_cast<int>(expU)) <= 1);
    assert(abs(static_cast<int>(p[off + 1]) - static_cast<int>(expY)) <= 1);
    assert(abs(static_cast<int>(p[off + 2]) - static_cast<int>(expV)) <= 1);
    assert(abs(static_cast<int>(p[off + 3]) - static_cast<int>(expY)) <= 1);
}

static void
test_bt601_and_compositing(void)
{
    QImage red(640, 480, QImage::Format_RGB888);
    red.fill(QColor(255, 0, 0));
    check_bt601_uyvy_color(red, 90, 82, 240);

    QImage green(640, 480, QImage::Format_RGB888);
    green.fill(QColor(0, 255, 0));
    check_bt601_uyvy_color(green, 54, 145, 34);

    QImage blue(640, 480, QImage::Format_RGB888);
    blue.fill(QColor(0, 0, 255));
    check_bt601_uyvy_color(blue, 240, 41, 110);

    /* Alpha transparency composited onto black: 128/255 white -> ~128 gray (Y ~ 126) */
    QImage alphaImg(640, 480, QImage::Format_ARGB32);
    alphaImg.fill(QColor(255, 255, 255, 128));
    const QByteArray alphaUyvy = qt_video_input_image_to_uyvy(alphaImg, false);
    const auto      *ap        = reinterpret_cast<const uint8_t *>(alphaUyvy.constData());
    assert(ap[1] >= 115 && ap[1] <= 135);
    assert(abs(static_cast<int>(ap[0]) - 128) <= 1);
    assert(abs(static_cast<int>(ap[2]) - 128) <= 1);

    /* Letterboxing: 640x120 white bar -> top rows must be limited-range black (Y=16, U=128, V=128) */
    QImage wide(640, 120, QImage::Format_RGB888);
    wide.fill(Qt::white);
    const QByteArray lb = qt_video_input_image_to_uyvy(wide, false);
    const auto      *lp = reinterpret_cast<const uint8_t *>(lb.constData());
    assert(lp[0] == 128 && lp[1] == 16 && lp[2] == 128 && lp[3] == 16);
    const size_t midOff = (240u * VIDEO_INPUT_WIDTH + 320u) * 2u;
    assert(lp[midOff + 0] == 128 && lp[midOff + 1] == 235 && lp[midOff + 2] == 128 && lp[midOff + 3] == 235);

    /* Stretch to 4:3: the same bar fills the whole frame. */
    const QByteArray st = qt_video_input_image_to_uyvy(wide, false, VIDEO_INPUT_ASPECT_STRETCH_43);
    const auto      *sp = reinterpret_cast<const uint8_t *>(st.constData());
    assert(sp[1] == 235 && sp[3] == 235);
    const size_t lastOff = ((VIDEO_INPUT_NTSC_HEIGHT - 1u) * VIDEO_INPUT_WIDTH + VIDEO_INPUT_WIDTH - 2u) * 2u;
    assert(sp[lastOff + 1] == 235 && sp[lastOff + 3] == 235);

    /* Stretch to 16:9: a 4:3 picture fills a 640x360 band, rows 60-419 (PAL: 432 rows, 72-503). */
    QImage square(640, 480, QImage::Format_RGB888);
    square.fill(Qt::white);
    const struct { bool pal; unsigned h, top; } bands[] = { { false, 480u, 60u }, { true, 576u, 72u } };
    for (const auto &band : bands) {
        const QByteArray wb = qt_video_input_image_to_uyvy(square, band.pal, VIDEO_INPUT_ASPECT_STRETCH_169);
        const auto      *wp = reinterpret_cast<const uint8_t *>(wb.constData());
        auto             y  = [&](unsigned row) { return wp[(row * VIDEO_INPUT_WIDTH + 320u) * 2u + 1u]; };
        assert(y(band.top - 1u) == 16 && y(band.top) == 235);
        assert(y(band.h - band.top - 1u) == 235 && y(band.h - band.top) == 16);
        assert(wp[(band.h / 2u * VIDEO_INPUT_WIDTH) * 2u + 1u] == 235); /* full width */
    }
}

static void
test_image_backend_files(void)
{
    QTemporaryDir dir;
    assert(dir.isValid());

    const QString pngPath     = dir.filePath("red.png");
    const QString jpgPath     = dir.filePath("blue.jpg");
    const QString gifPath     = dir.filePath("loop.gif");
    const QString corruptPath = dir.filePath("corrupt.png");
    const QString missingPath = dir.filePath("missing.png");

    QImage red(640, 480, QImage::Format_RGB888);
    red.fill(QColor(255, 0, 0));
    assert(red.save(pngPath, "PNG"));

    QImage blue(640, 480, QImage::Format_RGB888);
    blue.fill(QColor(0, 0, 255));
    assert(blue.save(jpgPath, "JPEG", 95));

    {
        QFile f(gifPath);
        assert(f.open(QIODevice::WriteOnly));
        f.write(reinterpret_cast<const char *>(kTestLoopGif), sizeof(kTestLoopGif));
    }
    {
        QFile f(corruptPath);
        assert(f.open(QIODevice::WriteOnly));
        f.write("NOT_A_PNG_FILE");
    }

    qt_video_input_init();
    /* Ensure FFmpeg is absent/unset — image backend must work without FFmpeg. */
    video_input_ffmpeg[0] = '\0';

    /* Validation checks */
    const QByteArray missingUtf8 = missingPath.toUtf8();
    const QByteArray corruptUtf8 = corruptPath.toUtf8();
    const QByteArray pngUtf8     = pngPath.toUtf8();

    char err[256] = {};
    video_input_config_t badMissing = { VIDEO_INPUT_IMAGE, VIDEO_INPUT_NTSC, missingUtf8.constData(), "", "", "" };
    assert(!video_input_validate_config(&badMissing, err, sizeof(err)));
    assert(err[0] != '\0');

    video_input_config_t badCorrupt = { VIDEO_INPUT_IMAGE, VIDEO_INPUT_NTSC, corruptUtf8.constData(), "", "", "" };
    assert(!video_input_validate_config(&badCorrupt, err, sizeof(err)));
    assert(err[0] != '\0');

    video_input_config_t okPng = { VIDEO_INPUT_IMAGE, VIDEO_INPUT_NTSC, pngUtf8.constData(), "", "", "" };
    assert(video_input_validate_config(&okPng, err, sizeof(err)));

    /* Open PNG still */
    video_input_consumer_t *consumer = video_input_consumer_attach(nullptr, nullptr);
    assert(consumer != nullptr);

    video_input_mode     = VIDEO_INPUT_IMAGE;
    video_input_standard = VIDEO_INPUT_PAL_60;
    snprintf(video_input_image, sizeof(video_input_image), "%s", pngPath.toUtf8().constData());
    video_input_apply();

    video_input_frame_t frame = {};
    assert(video_input_consumer_acquire_frame(consumer, false, &frame));
    assert(frame.data != nullptr && frame.width == 640 && frame.height == 480);
    assert(frame.standard == VIDEO_INPUT_PAL_60);
    assert(abs(static_cast<int>(frame.data[1]) - 82) <= 1); /* Red Y */

    /* Live source replacement to JPEG */
    video_input_standard = VIDEO_INPUT_SECAM_LC;
    snprintf(video_input_image, sizeof(video_input_image), "%s", jpgPath.toUtf8().constData());
    video_input_apply();
    assert(video_input_consumer_acquire_frame(consumer, false, &frame));
    assert(frame.data != nullptr && frame.height == 576);
    assert(frame.standard == VIDEO_INPUT_SECAM_LC);
    const size_t blueCenter = (frame.height / 2u) * frame.stride + frame.width + 1u;
    assert(abs(static_cast<int>(frame.data[blueCenter]) - 41) <= 2); /* Blue Y */

    /* Looping GIF with unequal frame delays (40ms, 160ms) if GIF plugin is loaded */
    if (QImageReader::supportedImageFormats().contains("gif")) {
        video_input_standard = VIDEO_INPUT_NTSC_M;
        snprintf(video_input_image, sizeof(video_input_image), "%s", gifPath.toUtf8().constData());
        video_input_set_emu_time_override(true, 0);
        video_input_apply();

        const size_t midOff = (240u * VIDEO_INPUT_WIDTH + 320u) * 2u;
        assert(video_input_consumer_acquire_frame(consumer, false, &frame));
        assert(frame.sequence == 1); /* Frame 0: red (pillarboxed 2x2 -> black edge, red center) */
        assert(frame.data[1] == 16);
        assert(abs(static_cast<int>(frame.data[midOff + 1]) - 82) <= 2);

        video_input_set_emu_time_override(true, 30000); /* 30ms < 40ms -> still frame 0 */
        assert(video_input_consumer_acquire_frame(consumer, false, &frame));
        assert(frame.sequence == 1);

        /* Frames after the first are decoded on a worker thread. A due frame that
         * is not decoded yet is shown on a later acquire at the same emulated time. */
        auto acquireUntil = [&](uint64_t seq) {
            for (int i = 0; i < 2000; ++i) {
                assert(video_input_consumer_acquire_frame(consumer, false, &frame));
                if (frame.sequence >= seq)
                    return;
                QThread::msleep(1);
            }
        };

        video_input_set_emu_time_override(true, 50000); /* 50ms >= 40ms -> advances to frame 1 (blue) */
        acquireUntil(2);
        assert(frame.sequence == 2);
        assert(abs(static_cast<int>(frame.data[midOff + 1]) - 41) <= 2);

        video_input_set_emu_time_override(true, 190000); /* +140ms < 160ms -> still frame 1 */
        assert(video_input_consumer_acquire_frame(consumer, false, &frame));
        assert(frame.sequence == 2);

        video_input_set_emu_time_override(true, 210000); /* +160ms >= 160ms -> loops back to frame 0 */
        acquireUntil(3);
        assert(frame.sequence == 3);
        assert(abs(static_cast<int>(frame.data[midOff + 1]) - 82) <= 2);

        /* Time going backwards (guest rewrote the TSC) restarts the clock
         * instead of stalling the animation until it catches up. */
        video_input_set_emu_time_override(true, 1000); /* rebase; 10ms already banked */
        assert(video_input_consumer_acquire_frame(consumer, false, &frame));
        assert(frame.sequence == 3);
        video_input_set_emu_time_override(true, 31000); /* 10 + 30 >= 40ms -> frame 1 */
        acquireUntil(4);
        assert(frame.sequence == 4);

        video_input_set_emu_time_override(false, 0);
    }

    video_input_consumer_detach(consumer);
    qt_video_input_shutdown();
}

int
main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    QCoreApplication app(argc, argv);
    test_bt601_and_compositing();
    test_image_backend_files();
    printf("qt_video_input_image_test: ALL PASSED\n");
    return 0;
}
