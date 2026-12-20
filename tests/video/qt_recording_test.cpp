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
    CHECK(linkedExtension(v, a) == "mkv");
    Target copy = v;
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            qFatal("Missing properties dialog");
        for (auto *combo : dialog->findChildren<QComboBox *>()) {
            if (combo->findText("Always on") >= 0)
                combo->setCurrentIndex(Delayed);
            if (combo->findText("Minutes") >= 0)
                combo->setCurrentIndex(1);
            if (combo->findData("ffv1") >= 0)
                combo->setCurrentIndex(combo->findData("ffv1"));
        }
        dialog->accept();
    });
    CHECK(edit(nullptr, Video, copy, { a }));
    CHECK(copy.policy == Delayed && copy.seconds == 600 && copy.audio == a.id && copy.codec == "ffv1");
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
    auto second = v;
    second.id = "copy";
    second.name = "Second";
    second.codec = "ffv1";
    second.fps = 30;
    second.audio = extra.id;
    second.policy = Manual;
    const bool av = !qt_video_input_ffmpeg_executable({}).isEmpty();
    save(Audio, av ? Targets{ a, extra, disabled } : Targets{ disabled });
    save(Video, av ? Targets{ v, second } : Targets{});
    save(Midi, { m });
    CHECK(load(Video).size() == (av ? 2 : 0));
    CHECK(load(Audio).last().policy == Off);
    QMenu menu;
    const auto actions = install(&menu, &menu);
    CHECK(actions.size() >= 3);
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
        if (ms == 500)
            recording_midi(nullptr, 0xff);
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
    shutdown();
    QDirIterator it(root.path(), QDir::Files, QDirIterator::Subdirectories);
    int files = 0;
    bool midi = false;
    while (it.hasNext()) {
        QFile f(it.next());
        qInfo().noquote() << f.fileName() << f.size();
        CHECK(f.open(QIODevice::ReadOnly));
        CHECK(!f.fileName().contains("Do not create"));
        CHECK(!f.fileName().contains(".track.") && !f.fileName().contains(".video."));
        if (f.fileName().endsWith(".mid")) {
            midi = true;
            const auto body = f.readAll();
            CHECK(body.mid(22).toHex() == "00903c7f00903d6e822c803c0000803d0000f0030102f78b5cff2f00");
        } else if (f.fileName().endsWith(".wav")) {
            CHECK(f.size() >= 192000 && f.size() < 193000);
            CHECK(f.seek(f.size() - 4));
            CHECK(f.readAll().toHex() == "e110e110");
        }
        ++files;
    }
    CHECK(midi && files == (av ? 5 : 1));
    return 0;
}
