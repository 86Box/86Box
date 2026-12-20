/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_recording.hpp"
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QTimer>
#include <QAction>
#include <QMenu>
#include <QDirIterator>
#include <QTemporaryDir>
#include <QThread>
#include <QDebug>
#include <QStandardPaths>
#include <QProcess>
#include <array>
#include <cstring>

extern "C" {
#include <86box/86box.h>
#include <86box/input_routing.h>
#include <86box/video.h>
#include <86box/recording.h>

char usr_path[1024];
char video_input_ffmpeg[1024];
decltype(video_copy) video_copy = std::memcpy;
static QByteArray config[ROUTE_GRAPH_COUNT];
const char *input_route_graph(int n) { return config[n].constData(); }
void input_route_set_graph(int n, const char *s) { config[n] = s; }
}
QString qt_video_input_ffmpeg_executable(const QString &) { return QStandardPaths::findExecutable("ffmpeg"); }

#define CHECK(x) do { if (!(x)) { qCritical() << #x << __LINE__; return 1; } } while (0)
int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir root;
    CHECK(root.isValid());
    if (app.arguments().contains("retain"))
        root.setAutoRemove(false);
    qInfo().noquote() << root.path();
    qstrncpy(usr_path, root.path().toUtf8().constData(), sizeof(usr_path));
    using namespace Recording;
    auto v = load(Video).first(), a = load(Audio).first(), m = load(Midi).first();
    CHECK(v.audio == a.id && v.sources.contains("0") && a.sources.contains("mix"));
    CHECK(v.policy == Manual && a.policy == Manual && m.policy == Manual);
    CHECK(extension(v) == "mp4" && embeddedCodec(v, a) == "aac" && a.codec == "flac");
    auto archive = v;
    archive.container = "mkv";
    CHECK(extension(archive) == "mkv" && embeddedCodec(archive, a) == "flac");
    archive.codec = "libvpx-vp9";
    archive.container = "webm";
    CHECK(embeddedCodec(archive, a) == "libopus");
    archive.container = "mp4";
    archive.trackCodec = "aac";
    CHECK(extension(archive) == "webm" && embeddedCodec(archive, a) == "libopus");
    CHECK(v.scaling == ScaleBilinear && v.aspect == AspectAuto);
    Target copy = v;
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            qFatal("Missing properties dialog");
        auto *container = dialog->findChild<QComboBox *>("recordingContainer");
        auto *encoder = dialog->findChild<QComboBox *>("recordingTrackCodec");
        if (!container || !encoder || container->currentData() != "mp4" || !encoder->currentText().contains("AAC"))
            qFatal("Expected MP4 and automatic AAC");
        container->setCurrentIndex(container->findData("mkv"));
        if (!encoder->currentText().contains("FLAC"))
            qFatal("Expected original FLAC in MKV");
        encoder->setCurrentIndex(encoder->findData("pcm_s16le"));
        for (auto *combo : dialog->findChildren<QComboBox *>()) {
            if (combo->findText("Always on") >= 0)
                combo->setCurrentIndex(Delayed);
            if (combo->findText("Lanczos") >= 0)
                combo->setCurrentIndex(combo->findData(ScaleLanczos));
            if (combo->findText("4:3") >= 0)
                combo->setCurrentIndex(combo->findData(AspectFourThree));
            if (combo->findText("Minutes") >= 0)
                combo->setCurrentIndex(1);
            if (combo->findData("ffv1") >= 0)
                combo->setCurrentIndex(combo->findData("ffv1"));
        }
        dialog->accept();
    });
    CHECK(edit(nullptr, Video, copy, { a }));
    CHECK(copy.policy == Delayed && copy.seconds == 600 && copy.audio == a.id && copy.codec == "ffv1");
    CHECK(copy.scaling == ScaleLanczos);
    save(Video, { copy });
    CHECK(load(Video).first().scaling == ScaleLanczos);
    CHECK(load(Video).first().aspect == AspectFourThree);
    CHECK(load(Video).first().container == "mkv" && load(Video).first().trackCodec == "pcm_s16le");
    auto extra = a;
    extra.id = "wav";
    extra.codec = "pcm_s16le";
    extra.name = "Card 1";
    extra.sources = QStringList{ "slot:0" };
    extra.policy = Delayed;
    extra.seconds = 1;
    auto disabled = a;
    disabled.id = "disabled";
    disabled.policy = Off;
    disabled.name = "Do not create";
    a.policy = Automatic;
    v.policy = Automatic;
    v.codec = "mpeg4";
    v.container = "mp4";
    archive = v;
    archive.container = "mkv";
    archive.name = archive.id = "Archive";
    auto second = v;
    second.container = "mkv";
    second.id = "copy";
    second.name = "Second";
    second.codec = "ffv1";
    second.fps = 30;
    second.scaling = ScaleInteger;
    second.height = 480;
    second.audio = extra.id;
    second.policy = Manual;
    const bool av = !qt_video_input_ffmpeg_executable({}).isEmpty();
    save(Audio, av ? Targets{ a, extra, disabled } : Targets{ disabled });
    save(Video, av ? Targets{ v, archive, second } : Targets{});
    Target background = m;
    background.id = "background";
    background.name = "Continuous";
    background.policy = Automatic;
    save(Midi, { m, background });
    CHECK(load(Video).size() == (av ? 3 : 0));
    CHECK(load(Audio).last().policy == Off);
    QMenu menu;
    const auto actions = install(&menu, &menu);
    CHECK(actions.size() >= 3);
    CHECK(actions[0]->isEnabled() && !actions[1]->isEnabled() && !actions[2]->isEnabled());
    auto midiMenu = [&] { return menu.findChild<QMenu *>("2/" + m.id); };
    auto autoMenu = [&] { return menu.findChild<QMenu *>("2/" + background.id); };
    CHECK(midiMenu() && autoMenu());
    CHECK(midiMenu()->actions()[0]->isEnabled() && autoMenu()->actions()[2]->isEnabled());
    if (av) {
        auto *pair = menu.findChild<QMenu *>("0/" + v.id);
        CHECK(pair && pair->title().contains(a.name));
        CHECK(!menu.findChild<QMenu *>("1/" + a.id));
    }
    std::array<quint32, 320 * 240> pixels{};
    bitmap_t screen{};
    screen.w = 320;
    screen.h = 240;
    for (int i = 0; i < 240; ++i)
        screen.line[i] = &pixels[i * 320];
    std::array<int, 960> tone;
    tone.fill(4321);
    std::array<short, 882> muted;
    muted.fill(1234);
    for (int ms = 0; ms < 2200; ms += 10) {
        if (ms == 200) {
            actions[0]->trigger();
            for (auto c : { 0x90, 60, 127, 0xf8, 61, 110 })
                recording_midi(nullptr, c);
        }
        if (ms == 400 || ms == 600)
            actions[1]->trigger();
        if (ms == 500) {
            CHECK(!autoMenu()->actions()[1]->isChecked());
            recording_midi(nullptr, 0xc0);
            recording_midi(nullptr, 7);
        }
        if (ms == 1200) {
            midiMenu()->actions()[2]->trigger();
            CHECK(actions[0]->isEnabled());
            CHECK(autoMenu()->actions()[2]->isEnabled());
        }
        if (ms == 1300)
            midiMenu()->actions()[0]->trigger();
        if (ms == 1400 || ms == 1600)
            midiMenu()->actions()[1]->trigger();
        if (ms == 1500 || ms == 1700) {
            recording_midi(nullptr, 0xc0);
            recording_midi(nullptr, ms == 1500 ? 8 : 9);
        }
        if (ms == 700) {
            for (auto c : { 0x80, 60, 0, 61, 0, 0xf0, 1, 2, 0xf7 })
                recording_midi(nullptr, c);
            QThread::msleep(100);
        }
        pixels.fill(ms < 1100 ? 0x00ff0000 : 0x0000ff00);
        capture(0, QRect(0, 0, ms < 1100 ? 320 : 161, 240), &screen);
        recording_audio(&tone, 0, "source", tone.data(), 480, 48000, 0, 1, 1);
        recording_audio(&muted, 1, "other", muted.data(), 441, 44100, 0, 0, 0);
        recording_tick(10);
    }
    actions[2]->trigger();
    CHECK(autoMenu()->actions()[2]->isEnabled());
    CHECK(!actions[2]->isEnabled());
    for (int i = 0; i < 10; ++i) {
        recording_audio(&tone, 0, "source", tone.data(), 480, 48000, 0, 1, 1);
        recording_tick(10);
    }
    shutdown();
    QDirIterator it(root.path(), QDir::Files, QDirIterator::Subdirectories);
    int files = 0;
    bool continuous = false, first = false, secondTake = false;
    bool mp4 = false, mkv = false, flac = false;
    while (it.hasNext()) {
        QFile f(it.next());
        qInfo().noquote() << f.fileName() << f.size();
        CHECK(f.open(QIODevice::ReadOnly));
        CHECK(!f.fileName().contains("Do not create"));
        CHECK(!f.fileName().contains(".track.") && !f.fileName().contains(".video."));
        if (f.fileName().endsWith(".mid")) {
            const auto events = f.readAll().mid(22).toHex();
            if (f.fileName().contains("Continuous")) {
                CHECK(events == "8148903c7f00903d6e822cc0078148803c0000803d0000f0030102f78620c0088148c0098458ff2f00");
                continuous = true;
            } else if (events.startsWith("0090")) {
                CHECK(events == "00903c7f00903d6e822c803c0000803d0000f0030102f78374ff2f00");
                first = true;
            } else {
                CHECK(events == "8148c0098374ff2f00");
                secondTake = true;
            }
        } else if (f.fileName().endsWith(".mp4") || f.fileName().endsWith("-Archive.mkv")) {
            const bool isMp4 = f.fileName().endsWith(".mp4");
            QProcess probe;
            probe.start(qt_video_input_ffmpeg_executable({}),
                        QStringList{ "-hide_banner", "-i", f.fileName(), "-map", "0:a:0", "-c", "copy", "-f", "null", "-" });
            CHECK(probe.waitForFinished() && probe.exitCode() == 0);
            CHECK(probe.readAllStandardError().contains(isMp4 ? "Audio: aac" : "Audio: flac"));
            mp4 |= isMp4;
            mkv |= !isMp4;
        } else if (f.fileName().endsWith(".flac")) {
            CHECK(f.read(4) == "fLaC");
            flac = true;
        } else if (f.fileName().endsWith("-Second.mkv")) {
            // The lossless integer-scaled take switches from 320 to 161
            // pixels wide. Check the last frame for exact 2x centered edges.
            QProcess decoder;
            decoder.start(qt_video_input_ffmpeg_executable({}),
                          QStringList{ "-v", "error", "-i", f.fileName(), "-an", "-pix_fmt", "gray", "-f", "rawvideo", "-" });
            CHECK(decoder.waitForFinished() && decoder.exitCode() == 0);
            const auto data = decoder.readAllStandardOutput();
            CHECK(data.size() == 54 * 640 * 480);
            const auto row = data.right(640 * 480).mid(240 * 640, 640);
            CHECK(row[158] == 0 && row[159] != 0 && row[480] != 0 && row[481] == 0);
        } else if (f.fileName().endsWith(".wav")) {
            CHECK(f.size() >= 249600 && f.size() < 250600);
            CHECK(f.seek(f.size() - 4));
            CHECK(f.readAll().toHex() == "e110e110");
        }
        ++files;
    }
    CHECK(!av || (mp4 && mkv && flac));
    CHECK(continuous && first && secondTake && files == (av ? 8 : 3));
    return 0;
}
