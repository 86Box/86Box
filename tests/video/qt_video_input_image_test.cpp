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
#include <QProcess>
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
#include "../../src/qt/qt_inputgraph.hpp"
#include "../../src/qt/qt_video_input_graph.hpp"

extern "C" {
#include <86box/input_routing.h>
void test_input_route_device(const device_t *, int);
}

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
    /* Ensure FFmpeg is absent/unset â€” image backend must work without FFmpeg. */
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

static void
test_video_routes()
{
    using namespace InputGraph;
    Node pattern;
    pattern.id = 1;
    pattern.kind = Pattern;
    Node split;
    split.id = 2;
    split.kind = Split;
    split.inputs[0] = 1;
    Node stretch;
    stretch.id = 3;
    stretch.kind = Stretch;
    stretch.inputs[0] = 2;
    stretch.width = 120;
    stretch.height = 140;

    Node first;
    first.id = 4;
    first.kind = Output;
    first.value = QStringLiteral("v3_3500@1");
    first.label = QStringLiteral("Studio monitor");
    first.inputs[0] = 2;
    Node second = first;
    second.id = 5;
    second.value = QStringLiteral("gd5446@2");
    second.inputs[0] = 3;
    Node hidden = first;
    hidden.id = 6;
    hidden.value = QStringLiteral("gd5480@1");
    hidden.hidden = true;
    const Nodes nodes{ pattern, split, stretch, first, second, hidden };
    assert(!canConnect(nodes, 3, 2, 0));
    assert(!canConnect(nodes, 4, 2, 0));
    assert(encode(decode(encode(nodes), INPUT_ROUTE_VIDEO)) == encode(nodes));

    RoutingVideoPreview preview;
    assert(preview.blockFrame(stretch, nodes, VIDEO_INPUT_NTSC).size() == QSize(120, 140));
    Node draft = stretch;
    draft.width = 224;
    draft.height = 96;
    assert(preview.blockFrame(draft, nodes, VIDEO_INPUT_NTSC).size() == QSize(224, 96));
    draft.kind = Resize;
    assert(decode(encode({ draft }), INPUT_ROUTE_VIDEO).front().resizePercent == 0);
    assert(preview.blockFrame(draft, nodes, VIDEO_INPUT_NTSC).size() == QSize(144, 96));
    draft.resizePercent = 50;
    assert(decode(encode({ draft }), INPUT_ROUTE_VIDEO).front().resizePercent == 50);
    assert(preview.blockFrame(draft, nodes, VIDEO_INPUT_NTSC).size() == QSize(360, 240));
    draft.keepCanvas = true;
    const auto letterboxed = preview.blockFrame(draft, nodes, VIDEO_INPUT_NTSC);
    assert(letterboxed.size() == QSize(VIDEO_INPUT_RAW_WIDTH, VIDEO_INPUT_NTSC_HEIGHT));
    assert(letterboxed.pixel(0, 0) == qRgb(0, 0, 0));
    draft.keepCanvas = false;
    draft.resizePercent = 1000;
    assert(preview.blockFrame(draft, nodes, VIDEO_INPUT_NTSC).size() == QSize(2048, 1365));
    draft.inputs[0] = 0;
    assert(preview.blockFrame(draft, nodes, VIDEO_INPUT_NTSC).isNull());
    assert(preview.blockFrame(second, nodes, VIDEO_INPUT_NTSC).size() == QSize(VIDEO_INPUT_WIDTH, VIDEO_INPUT_NTSC_HEIGHT));

    qt_video_input_init();
    const QByteArray encoded = encode(nodes);
    const auto saved = decode(encoded, INPUT_ROUTE_VIDEO);
    assert(find(saved, first.id)->label == first.label);
    assert(find(saved, hidden.id)->hidden);
    input_route_set_graph(INPUT_ROUTE_VIDEO, encoded.constData());
    video_input_standard = VIDEO_INPUT_NTSC;
    test_input_route_device(&voodoo_3_3500_agp_device, 1);
    auto *direct = video_input_consumer_attach(nullptr, nullptr);
    test_input_route_device(&gd5446_pci_device, 2);
    auto *processed = video_input_consumer_attach(nullptr, nullptr);
    test_input_route_device(&gd5480_pci_device, 1);
    auto *unwired = video_input_consumer_attach(nullptr, nullptr);

    video_input_apply();
    bool applied = false;
    const QSize thumbnailSize(120, 76);
    const auto still = qtVideoInputStillThumbnail(pattern, VIDEO_INPUT_NTSC, thumbnailSize);
    assert(!still.isNull());
    assert(qtVideoInputThumbnail(pattern, thumbnailSize, &applied) == still && applied);
    Node edited = pattern;
    edited.kind = Camera;
    assert(qtVideoInputThumbnail(edited, thumbnailSize, &applied).isNull() && !applied);
    video_input_set_emu_time_override(true, 0);
    video_input_frame_t a{}, b{}, c{};
    assert(video_input_consumer_has_signal(direct));
    assert(video_input_consumer_has_signal(processed));
    assert(!video_input_consumer_has_signal(unwired));
    assert(video_input_consumer_acquire_frame(direct, false, &a));
    assert(video_input_consumer_acquire_frame(processed, false, &b));
    assert(!video_input_consumer_acquire_frame(unwired, false, &c));
    assert(a.width == VIDEO_INPUT_RAW_WIDTH);
    assert(b.width == VIDEO_INPUT_WIDTH && b.height == VIDEO_INPUT_NTSC_HEIGHT);
    assert(b.data[1] == 16); /* Portrait frame is pillarboxed. */
    const QByteArray firstField(reinterpret_cast<const char *>(a.data), int(a.stride * a.height));

    video_input_set_emu_time_override(true, 50000);
    /* Peeking at the source doesn't move the pattern's clock or change the next field. */
    assert(qtVideoInputThumbnail(pattern, thumbnailSize, &applied) == still && applied);
    assert(video_input_consumer_acquire_frame(processed, false, &b));
    assert(std::memcmp(a.data, firstField.constData(), size_t(firstField.size())) == 0);
    assert(video_input_consumer_acquire_frame(direct, true, &c));
    assert(a.data == c.data && a.sequence == c.sequence);
    assert(video_input_consumer_acquire_frame(direct, false, &c));
    assert(qtVideoInputThumbnail(pattern, thumbnailSize, &applied) != still && applied);
    video_input_consumer_detach(direct);
    video_input_consumer_detach(processed);
    video_input_consumer_detach(unwired);
    video_input_set_emu_time_override(false, 0);
    input_route_set_graph(INPUT_ROUTE_VIDEO, "");
    qt_video_input_shutdown();
}

static void
test_duplicate_capture_models()
{
    using namespace InputGraph;
    const device_t capture{ .internal_name = "bt848a" };
    Node source;
    source.id = 1;
    source.kind = Pattern;
    Node first;
    first.id = 2;
    first.kind = Output;
    first.value = QStringLiteral("bt848a@0");
    first.inputs[0] = source.id;
    Node second = first;
    second.id = 3;
    second.value = QStringLiteral("bt848a@2");
    second.inputs[0] = 0;

    input_route_set_graph(INPUT_ROUTE_VIDEO, encode({ source, first, second }).constData());
    qt_video_input_init();
    test_input_route_device(&capture, 0);
    auto *wired = video_input_consumer_attach(nullptr, nullptr);
    test_input_route_device(&capture, 2);
    auto *unwired = video_input_consumer_attach(nullptr, nullptr);
    video_input_apply();
    video_input_frame_t frame{};
    assert(video_input_consumer_acquire_frame(wired, false, &frame));
    assert(!video_input_consumer_acquire_frame(unwired, false, &frame));

    /* Removing the lower-numbered board does not change the remaining key. */
    video_input_consumer_detach(wired);
    second.inputs[0] = source.id;
    input_route_set_graph(INPUT_ROUTE_VIDEO, encode({ source, second }).constData());
    video_input_apply();
    assert(video_input_consumer_acquire_frame(unwired, false, &frame));
    video_input_consumer_detach(unwired);
    input_route_set_graph(INPUT_ROUTE_VIDEO, "");
    qt_video_input_shutdown();
}

static void
test_route_activity()
{
    assert(!input_route_monitor_midi_message(0x90));
    input_route_monitor_midi_enable(true);
    assert(input_route_monitor_midi_message(0x90));
    assert(input_route_monitor_midi_message(0x80));
    assert(input_route_monitor_midi_message(0x97));
    assert(input_route_monitor_midi_message(0xf0));
    assert(input_route_monitor_midi_read() == 0x10081);
    assert(input_route_monitor_midi_read() == 0);
    assert(input_route_monitor_midi_message(0x96));
    input_route_monitor_midi_enable(false);
    assert(input_route_monitor_midi_read() == 0);
    assert(!input_route_monitor_midi_message(0x97));
}

static void
test_audio_midi_routes()
{
    using namespace InputGraph;
    Node host;
    host.id = 1;
    host.kind = HostAudio;
    Node video;
    video.id = 2;
    video.kind = VideoAudio;
    Node gain;
    gain.id = 3;
    gain.kind = Gain;
    gain.inputs[0] = host.id;
    gain.amount = 75;
    Node mix;
    mix.id = 4;
    mix.kind = Mix;
    mix.inputs[0] = gain.id;
    mix.inputs[1] = video.id;
    Node output;
    output.id = 5;
    output.kind = Output;
    output.inputs[0] = mix.id;
    output.value = QStringLiteral("sound@1");
    input_route_set_graph(INPUT_ROUTE_AUDIO, encode({ host, video, gain, mix, output }).constData());
    applyAudioMidi(INPUT_ROUTE_AUDIO);
    const auto selected = input_route_audio("sound@1");
    assert(selected.host[0] == 0.75f && selected.video == 1.0f);
    Node hidden = output;
    hidden.id = 6;
    hidden.value = QStringLiteral("sound@2");
    hidden.hidden = true;
    input_route_set_graph(INPUT_ROUTE_AUDIO, encode({ host, video, gain, mix, output, hidden }).constData());
    applyAudioMidi(INPUT_ROUTE_AUDIO);
    const auto unwired = input_route_audio("sound@2");
    assert(unwired.host[0] == 0.0f && unwired.video == 0.0f);

    Node mic = host;
    mic.id = 7;
    mic.value = QStringLiteral("USB microphone");
    Node line = host;
    line.id = 8;
    line.value = QStringLiteral("Line in");
    Node alias = mic;
    alias.id = 9;
    Node second = hidden;
    second.hidden = false;
    second.inputs[0] = alias.id;
    Node micGain = gain;
    micGain.inputs[0] = mic.id;
    Node stereoMix = mix;
    stereoMix.inputs[1] = line.id;
    input_route_set_graph(INPUT_ROUTE_AUDIO,
        encode({ host, mic, line, alias, micGain, stereoMix, output, second }).constData());
    applyAudioMidi(INPUT_ROUTE_AUDIO);
    const auto mixed = input_route_audio("sound@1");
    const auto direct = input_route_audio("sound@2");
    assert(!strcmp(input_route_host(1), "USB microphone"));
    assert(!strcmp(input_route_host(2), "Line in"));
    assert(!input_route_host(3));
    assert(mixed.video == 0.0f && mixed.host[0] == 0.0f && mixed.host[1] == 0.75f && mixed.host[2] == 1.0f);
    assert(direct.host[0] == 0.0f && direct.host[1] == 1.0f && direct.host[2] == 0.0f);

    host.kind = HostMidi;
    Node channel = gain;
    channel.kind = MidiChannel;
    channel.amount = 10;
    output.inputs[0] = channel.id;
    output.value = QStringLiteral("sound@1/mpu");
    hidden.value = QStringLiteral("sound@1/midi");
    hidden.inputs[0] = channel.id;
    input_route_set_graph(INPUT_ROUTE_MIDI, encode({ host, channel, output, hidden }).constData());
    applyAudioMidi(INPUT_ROUTE_MIDI);
    assert(input_route_midi("sound@1/mpu") == (0x10000 | (1 << 9)));
    assert(input_route_midi("sound@1/midi") == 0);

    input_route_set_graph(INPUT_ROUTE_AUDIO, "");
    applyAudioMidi(INPUT_ROUTE_AUDIO);
    assert(!input_route_host(1) && !input_route_host(2));
    assert(input_route_audio("sound@1").host[0] == 1.0f);
    input_route_set_graph(INPUT_ROUTE_MIDI, "");
    applyAudioMidi(INPUT_ROUTE_MIDI);
}

static void
test_fixed_routing_slots()
{
    using namespace InputGraph;
    const auto midiEndpoint = [](const char *key, int slot) {
        return Endpoint{ QString::fromLatin1(key), QString(), 0, -1, slot };
    };
    const Endpoints cards{ midiEndpoint("sb16@1/midi", 0), midiEndpoint("sb16@1/mpu", 0),
                           midiEndpoint("sb16@2/mpu", 1) };
    Node host, channelOne, channelTen, firstMidi, firstMpu, second;
    host.kind = HostMidi;
    host.id = 1;
    channelOne.id = 2;
    channelOne.kind = MidiChannel;
    channelOne.inputs[0] = host.id;
    channelOne.amount = 1;
    channelTen = channelOne;
    channelTen.id = 3;
    channelTen.amount = 10;

    firstMidi.id = 4;
    firstMidi.kind = Output;
    firstMidi.value = cards[0].key;
    firstMidi.inputs[0] = channelOne.id;
    firstMidi.position = QPointF(400, 180);
    firstMpu = firstMidi;
    firstMpu.id = 5;
    firstMpu.value = cards[1].key;
    firstMpu.inputs[0] = channelTen.id;
    second = firstMpu;
    second.id = 6;
    second.value = cards[2].key;

    Nodes graph{ host, channelOne, channelTen, firstMidi, firstMpu, second };
    const QVector<int> slotsToBind{ 0, 1, 2, 3 };
    assert(bindHardwareSlots(graph, INPUT_ROUTE_MIDI, cards, slotsToBind, 0));
    assert(graph.size() == 7 && !find(graph, firstMpu.id));
    assert(find(graph, firstMidi.id)->kind == MidiSlot);
    assert(find(graph, firstMidi.id)->position == firstMidi.position);
    assert(find(graph, firstMidi.id)->inputs[1] == channelTen.id);
    assert(find(graph, second.id)->value.isEmpty() && find(graph, second.id)->inputs[1] == channelTen.id);
    assert(!bindHardwareSlots(graph, INPUT_ROUTE_MIDI, cards, slotsToBind, 0));

    const auto compile = [](const Nodes &nodes) {
        const auto encoded = encode(nodes);
        input_route_set_graph(INPUT_ROUTE_MIDI, encoded.constData());
        applyAudioMidi(INPUT_ROUTE_MIDI);
        return decode(encoded, INPUT_ROUTE_MIDI);
    };
    graph = compile(graph);
    assert(input_route_midi("sb16@1/midi") == (0x10000 | 1));
    assert(input_route_midi("sb16@1/mpu") == (0x10000 | (1 << 9)));
    assert(input_route_midi("sb16@2/mpu") == (0x10000 | (1 << 9)));

    assert(bindHardwareSlots(graph, INPUT_ROUTE_MIDI, { cards[0], cards[1] }, slotsToBind, 0));
    graph = compile(graph);
    assert(input_route_midi("sb16@2/mpu") == 0);
    assert(find(graph, second.id)->inputs[1] == channelTen.id);
    assert(bindHardwareSlots(graph, INPUT_ROUTE_MIDI, { cards[0], cards[1], midiEndpoint("es1371@2/mpu", 1) },
                             slotsToBind, 0));
    graph = compile(graph);
    assert(input_route_midi("es1371@2/mpu") == (0x10000 | (1 << 9)));
    assert(input_route_midi("sb16@1/midi") == (0x10000 | 1));
    assert(input_route_midi("sb16@2/mpu") == 0);
    input_route_set_graph(INPUT_ROUTE_MIDI, "");
    applyAudioMidi(INPUT_ROUTE_MIDI);

    Node pattern;
    pattern.id = 1;
    pattern.kind = Pattern;
    Node capture;
    capture.id = 2;
    capture.kind = Output;
    capture.inputs[0] = pattern.id;
    capture.value = QStringLiteral("bt848@2");
    graph = { pattern, capture };
    const QVector<int> videoSlots{ 0, 1, CaptureSlotBase, CaptureSlotBase + 1 };
    const Endpoints videoCards{ { capture.value, QString(), 0, 1 }, // Capture slot 2
                                { QStringLiteral("voodoo3@1"), QString(), 0, -1, -1, 0 } };
    assert(bindHardwareSlots(graph, INPUT_ROUTE_VIDEO, videoCards, videoSlots, 0));
    assert(graph.size() == 5 && find(graph, capture.id)->hardwareSlot == CaptureSlotBase + 1);
    assert(bindHardwareSlots(graph, INPUT_ROUTE_VIDEO, { videoCards[1] }, videoSlots, 0));
    graph = decode(encode(graph), INPUT_ROUTE_VIDEO);
    assert(find(graph, capture.id)->inputs[0] == pattern.id && find(graph, capture.id)->value.isEmpty());

    const Nodes monitors = displayOutputNodes(QStringLiteral("Voodoo3"), {});
    assert(monitors.size() == 4);
    for (int i = 0; i < 2; ++i) {
        const auto &card = monitors.at(i * 2);
        const auto &monitor = monitors.at(i * 2 + 1);
        assert(card.kind == DisplayCard && card.hardwareSlot == i && isFixed(card.kind));
        assert(monitor.kind == Monitor && monitor.hardwareSlot == i && isFixed(monitor.kind));
        assert(monitor.inputs[0] == card.id && !canConnect(monitors, 0, monitor.id, 0));
        assert(card.value.isEmpty() == (i == 1));
    }
}

static void
test_monitor_windows()
{
    using namespace InputGraph;
    const auto defaults = decode({}, VideoPlayback);
    assert(defaults.size() == 4);
    assert(find(defaults, 2)->inputs[0] == 1 && find(defaults, 4)->inputs[0] == 3);

    Node left;
    left.id = 5;
    left.kind = MonitorWindow;
    left.inputs[0] = 2;
    left.width = 50;
    left.height = 100;
    Node right = left;
    right.id++;
    right.x = 50;
    right.label = QStringLiteral("Right half");
    const QSize size(641, 481);
    const auto a = monitorCrop(left, size);
    const auto b = monitorCrop(right, size);
    assert(a == QRect(0, 0, 320, 481) && b == QRect(320, 0, 321, 481));
    assert(!a.intersects(b) && a.united(b) == QRect(QPoint(), size));

    Node top = left;
    top.id = 7;
    top.width = 100;
    top.height = 50;
    Node bottom = top;
    bottom.id++;
    bottom.y = 50;
    assert(monitorCrop(top, size) == QRect(0, 0, 641, 240));
    assert(monitorCrop(bottom, size) == QRect(0, 240, 641, 241));
    assert(monitorCrop(right, QSize(1, 1)) == QRect(0, 0, 1, 1));
    assert(monitorCrop(right, {}).isEmpty());

    Node overflow = left;
    overflow.id = 9;
    bottom.inputs[0] = right.id; // An extra window cannot be another window's source.
    right.inputs[0] = 4;
    const auto encoded = encode({ left, right, top, bottom, overflow });
    const auto decoded = decode(encoded, VideoPlayback);
    assert(decoded.size() == 8 && !find(decoded, overflow.id));
    assert(find(decoded, right.id)->label == right.label && find(decoded, right.id)->inputs[0] == 4);
    assert(find(decoded, bottom.id)->inputs[0] == 0);
    assert(!canConnect(decoded, 3, 2, 0) && !canConnect(decoded, 0, 4, 0));
    assert(canConnect(decoded, 2, right.id, 0) && canConnect(decoded, 0, right.id, 0));
    assert(!canConnect(decoded, 1, right.id, 0));
    assert(!canConnect(decoded, left.id, right.id, 0));

    const auto raw = encode({ right });
    input_route_set_graph(ROUTE_VIDEO_OUTPUT, raw.constData());
    assert(QByteArray(input_route_graph(ROUTE_VIDEO_OUTPUT)) == raw);
    assert(*input_route_graph(INPUT_ROUTE_VIDEO) == 0);
    input_route_set_graph(ROUTE_VIDEO_OUTPUT, "");
}

static void
test_ffmpeg_discovery()
{
    QTemporaryDir temporary;
    assert(temporary.isValid());
    QDir root(temporary.path());
    assert(root.mkdir(QStringLiteral("bin")));
    assert(root.mkdir(QStringLiteral("path")));
    assert(root.mkdir(QStringLiteral("cwd")));

#ifdef Q_OS_WIN
    const auto name = QStringLiteral("ffmpeg.exe");
#else
    const auto name = QStringLiteral("ffmpeg");
#endif
    const auto makeCandidate = [](const QString &path) {
        QFile file(path);
        assert(file.open(QIODevice::WriteOnly));
        assert(file.write("FFmpeg path fixture") == 19);
        file.close();
        assert(file.setPermissions(file.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser));
    };

    const auto beside = root.filePath(QStringLiteral("bin/") + name);
    const auto fromPath = root.filePath(QStringLiteral("path/") + name);
    const auto custom = root.filePath(name);
    makeCandidate(beside);
    makeCandidate(fromPath);
    makeCandidate(custom);
    makeCandidate(root.filePath(QStringLiteral("cwd/") + name));

    const auto runningExecutable = QCoreApplication::applicationFilePath();
    const auto probe = root.filePath(QStringLiteral("bin/") + QFileInfo(runningExecutable).fileName());
    assert(QFile::copy(runningExecutable, probe));

    const auto check = [&](const QString &overridePath, const QString &expected) {
        QProcess child;
        child.setWorkingDirectory(root.filePath(QStringLiteral("cwd")));
        child.start(probe, { QStringLiteral("--ffmpeg-probe"), root.filePath(QStringLiteral("path")), overridePath });
        assert(child.waitForStarted());
        assert(child.waitForFinished() && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0);
        const auto actual = QString::fromUtf8(child.readAllStandardOutput());
        if (!expected.isEmpty())
            assert(QFileInfo(actual).canonicalFilePath() == QFileInfo(expected).canonicalFilePath());
        else
            assert(actual.isEmpty());
    };

    check(custom, custom);
    check({}, beside);
    check(root.filePath(QStringLiteral("missing/") + name), beside);
    assert(QFile::remove(beside));
    check({}, fromPath);
    assert(QFile::remove(fromPath));
    check({}, {});
}

int
main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 4 && args[1] == QStringLiteral("--ffmpeg-probe")) {
        qputenv("PATH", QFile::encodeName(QDir::toNativeSeparators(args[2])));
        const auto found = qt_video_input_ffmpeg_executable(args[3]).toUtf8();
        return std::fwrite(found.constData(), 1, found.size(), stdout) == size_t(found.size()) ? 0 : 1;
    }
    test_ffmpeg_discovery();
    test_bt601_and_compositing();
    test_image_backend_files();
    test_video_routes();
    test_duplicate_capture_models();
    test_route_activity();
    test_audio_midi_routes();
    test_fixed_routing_slots();
    test_monitor_windows();
    printf("qt_video_input_image_test: ALL PASSED\n");
    return 0;
}
