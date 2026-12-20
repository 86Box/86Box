/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_recording.hpp"
#include "qt_video_input.hpp"

#include <QAction>
#include <QApplication>
#include <QDebug>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QMessageBox>
#include <QMainWindow>
#include <QStatusBar>
#include <QToolButton>
#include <QSettings>
#include <QImage>
#include <QtEndian>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QPointer>
#include <QUuid>
#include <algorithm>
#include <functional>
#include <QUrl>

#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

extern "C" {
#include <86box/86box.h>
#include <86box/video.h>
#include <86box/recording.h>
}

namespace Recording {
namespace {
struct AudioBlock {
    const void *stream;
    QString slot, key;
    QByteArray data;
    int rate, gain;
    bool wide, audible;
    qint64 time;
};
struct Byte {
    const void *port;
    unsigned char value;
    qint64 time;
};
struct Batch {
    qint64 time = 0, bytes = 0;
    QVector<AudioBlock> audio;
    QVector<Byte> midi;
    std::array<QImage, 2> images;
};

// An embedded track always belongs to its video. A standalone audio file
// can share that encoder when it has the same recording schedule.
struct Group {
    int media;
    Targets files;
    Target track;
    bool keepTrack = false;

    const Target &first() const { return files.first(); }
    QString key() const { return QString::number(media) + "/" + first().id; }

    QString title() const
    {
        QStringList names;
        for (const auto &file : files)
            names << file.name;
        if (keepTrack)
            names << track.name;
        return names.join(QStringLiteral(" + "));
    }
};

bool sameSchedule(const Target &a, const Target &b)
{
    return a.policy == b.policy && (a.policy != Delayed || a.seconds == b.seconds);
}

QVector<Group> configuredGroups()
{
    QVector<Group> groups;
    const auto audio = load(Audio);
    for (const auto &video : load(Video)) {
        if (video.policy == Off || video.sources.isEmpty())
            continue;
        Group g{ Video, { video }, {} };
        for (const auto &a : audio) {
            if (a.id == video.audio && !a.sources.isEmpty()) {
                g.track = a;
                g.keepTrack = sameSchedule(video, a);
                break;
            }
        }
        auto linked = std::find_if(groups.begin(), groups.end(), [&](const Group &other) {
            return !g.track.id.isEmpty() && other.track.id == g.track.id && sameSchedule(other.first(), video);
        });
        if (linked != groups.end())
            linked->files.append(video);
        else
            groups.append(g);
    }
    for (const auto &a : audio) {
        if (a.policy == Off || a.sources.isEmpty())
            continue;
        if (std::none_of(groups.cbegin(), groups.cend(), [&](const Group &g) { return g.keepTrack && g.track.id == a.id; }))
            groups.append(Group{ Audio, { a }, {} });
    }
    for (const auto &m : load(Midi))
        if (m.policy != Off && !m.sources.isEmpty())
            groups.append(Group{ Midi, { m }, {} });
    return groups;
}

constexpr qint64 MaxQueued = 64 * 1024 * 1024;
enum Tap { Sound = 1, Events = 2, FirstScreen = 4, SecondScreen = 8, Clock = 16 };

struct Pipeline {
    Group group;
    std::condition_variable ready;
    std::deque<Batch> queue;
    Batch pending;
    qint64 time = 0, delay = 0;
    bool closing = false, paused = false, done = false;
    unsigned mask = 0;
    std::thread worker;

    unsigned taps() const
    {
        if (closing || paused)
            return 0;
        return time < delay ? unsigned(Clock) : mask;
    }
};

// Only the UI creates and retires pipelines. Capture callbacks share the
// sample buffers and images across queues, each with its own local clock.
struct Capture {
    std::mutex lock;
    std::condition_variable space;
    std::vector<std::unique_ptr<Pipeline>> sessions;
    qint64 queued = 0;
    std::atomic_uint active{0};
    QStringList errors;

    void updateTaps()
    {
        unsigned mask = 0;
        for (const auto &p : sessions)
            mask |= p->taps();
        active = mask;
        space.notify_all();
    }

    void submit(Pipeline &p)
    {
        p.pending.time = p.time;
        queued += p.pending.bytes;
        p.queue.emplace_back(std::move(p.pending));
        p.pending = {};
        p.ready.notify_one();
    }

    void close(Pipeline &p)
    {
        if (!p.closing) {
            p.closing = true;
            submit(p);
        }
    }
};
Capture hub;

// One track, 500 ticks per quarter at the SMF default tempo (1 ms per tick).
class MidiTrack {
    QFile file;
    QHash<const void *, QByteArray> messages;
    qint64 last = 0;

    void number(quint32 value)
    {
        int shift = 0;
        while (shift < 21 && value >> (shift + 7))
            shift += 7;
        for (; shift >= 0; shift -= 7)
            file.putChar(char(((value >> shift) & 127) | (shift ? 128 : 0)));
    }

    void delta(qint64 now)
    {
        number(quint32(qBound(qint64(0), now - last, qint64(0x0fffffff))));
        last = now;
    }

public:
    bool open(const QString &path)
    {
        file.setFileName(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return false;
        return file.write(QByteArray::fromHex("4d546864000000060000000101f44d54726b00000000")) == 22;
    }

    bool write(const Byte &event, qint64 start)
    {
        const auto b = event.value;
        if (b >= 0xf8)
            return true;
        auto &msg = messages[event.port];
        if (b == 0xf7 && msg.startsWith(char(0xf0))) {
            delta(event.time - start);
            file.putChar(char(0xf0));
            number(msg.size());
            file.write(msg.constData() + 1, msg.size() - 1);
            file.putChar(char(b));
            msg.clear();
        } else if (b & 0x80) {
            msg.clear();
            if (b <= 0xf0)
                msg.append(char(b));
        } else if (!msg.isEmpty()) {
            msg.append(char(b));
            const int type = quint8(msg[0]) >> 4;
            if (type == 15) {
                if (msg.size() > 1024 * 1024)
                    msg.clear();
            } else if (msg.size() == ((type == 12 || type == 13) ? 2 : 3)) {
                delta(event.time - start);
                file.write(msg);
                msg.truncate(1);
            }
        }
        return file.error() == QFile::NoError;
    }

    bool finish(qint64 duration)
    {
        delta(duration);
        file.write("\xff\x2f\x00", 3);
        const qint64 size = file.pos() - 22;
        if (size > 0xffffffff || !file.seek(18))
            return false;
        for (int shift = 24; shift >= 0; shift -= 8)
            file.putChar(char(size >> shift));
        file.close();
        return file.error() == QFile::NoError;
    }
};

// QProcess owns an asynchronous write buffer. Bound it even when the child stalls.
class Encoder {
    std::unique_ptr<QProcess> process;
public:
    QString error;
    bool fail()
    {
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(3000);
        }
        error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed().right(1024);
        if (error.isEmpty())
            error = process->errorString();
        return false;
    }

    bool start(const QString &program, QStringList args)
    {
        process = std::make_unique<QProcess>();
        process->setStandardOutputFile(QProcess::nullDevice());
        process->start(program, QStringList{ "-nostdin", "-loglevel", "error", "-n" } + args);
        return process->waitForStarted(5000) || fail();
    }

    bool send(const void *data, qint64 size)
    {
        while (process->bytesToWrite() > 512 * 1024)
            if (!process->waitForBytesWritten(10000))
                return fail();
        return process->write(static_cast<const char *>(data), size) == size || fail();
    }

    bool finish()
    {
        while (process->bytesToWrite() > 0)
            if (!process->waitForBytesWritten(10000))
                return fail();
        process->closeWriteChannel();
        return (process->waitForFinished(15000) && process->exitStatus() == QProcess::NormalExit &&
                process->exitCode() == 0) || fail();
    }
};

// Device callbacks deliver whole buffers at different rates. Keep a short mixing
// window, align each stream once and accumulate fractional samples across blocks.
class Mixer {
    QHash<const void *, double> cursors;
    std::vector<float> mix;
    qint64 written = 0;
public:
    void append(const AudioBlock &b, const Target &t, qint64 start)
    {
        if (!(b.audible && t.sources.contains("mix")) && !t.sources.contains(b.slot) &&
            (b.key.isEmpty() || !t.sources.contains(b.key)))
            return;
        const int frames = b.data.size() / (b.wide ? 8 : 4);
        const double duration = double(frames) * 48000 / b.rate;
        const double estimate = (b.time - start) * 48 - duration;
        double &cursor = cursors[b.stream];
        if (std::abs(cursor - estimate) > 48 * 25)
            cursor = estimate;
        const qint64 first = qRound64(cursor);
        cursor += duration;
        const qint64 end = qRound64(cursor);
        if (end <= written || end > written + 96000)
            return;
        const auto *small = reinterpret_cast<const qint16 *>(b.data.constData());
        const auto *wide = reinterpret_cast<const qint32 *>(b.data.constData());
        const float gain = std::pow(10., qBound(-100, b.gain, 60) / 20.);
        mix.resize(qMax(mix.size(), size_t(end - written) * 2));
        for (qint64 i = qMax(written, first); i < end; ++i) {
            const double src = (i - first) * double(frames) / (end - first);
            const int a = int(src), z = qMin(a + 1, frames - 1);
            for (int c = 0; c < 2; ++c) {
                float v = b.wide ? wide[2 * a + c] : small[2 * a + c];
                float w = b.wide ? wide[2 * z + c] : small[2 * z + c];
                mix[2 * (i - written) + c] += (v + (w - v) * (src - a)) * gain;
            }
        }
    }

    bool flush(Encoder &encoder, qint64 ms, bool final)
    {
        const auto length = (final ? ms : ms - 200) * 48 - written;
        if (length <= 0 || (!final && length < 960))
            return true;
        std::vector<qint16> samples(length * 2);
        size_t used = qMin(samples.size(), mix.size());
        for (size_t i = 0; i < used; ++i)
            samples[i] = qint16(qBound(-32768.f, mix[i], 32767.f));
        mix.erase(mix.begin(), mix.begin() + used);
        written += length;
        return encoder.send(samples.data(), samples.size() * sizeof(qint16));
    }
};

// CGA supplies single scanlines in 640x200 mode (656x208 with overscan).
// Apply the same geometry to the initial canvas and to subsequent mode changes.
static QSize canvas(const Target &file, QSize size)
{
    if (file.aspect == AspectFourThree)
        size.setHeight(qRound(size.width() * 3.0 / 4));
    else if (file.aspect == AspectWide)
        size.setHeight(qRound(size.width() * 9.0 / 16));
    else if (file.aspect == AspectAuto && (size == QSize(640, 200) || size == QSize(656, 208)))
        size.rheight() *= 2;
    if (file.height)
        size.scale(file.height * 2, file.height, Qt::KeepAspectRatio);
    return QSize(qMax(2, (size.width() + 1) & ~1), qMax(2, (size.height() + 1) & ~1));
}

// The filter is re-evaluated at each mode change. Fit the corrected picture
// directly into the fixed canvas in one resampling step.
static QString videoFilter(const Target &file, const QSize &size)
{
    QString filter = "bilinear";
    switch (file.scaling) {
        case ScaleInteger:
        case ScaleNearest: filter = "neighbor"; break;
        case ScaleBicubic: filter = "bicubic"; break;
        case ScaleLanczos: filter = "lanczos"; break;
        case ScaleArea: filter = "area"; break;
        case ScaleBilinear: break;
    }
    QString height = "ih";
    if (file.aspect == AspectAuto)
        height = "(ih*(1+eq(iw,640)*eq(ih,200)+eq(iw,656)*eq(ih,208)))";
    else if (file.aspect == AspectFourThree)
        height = "(iw*3/4)";
    else if (file.aspect == AspectWide)
        height = "(iw*9/16)";

    QString factor = QStringLiteral("min(%1/iw,%2/%3)").arg(size.width()).arg(size.height()).arg(height);
    // Keep fractional reductions when even 1x would crop the picture.
    if (file.scaling == ScaleInteger)
        factor = QStringLiteral("if(lt(%1,1),%1,floor(%1))").arg(factor);
    return QStringLiteral("scale='max(1,round(iw*%1))':'max(1,round(%2*%1))':flags=%3,"
                          "pad=%4:%5:(ow-iw)/2:(oh-ih)/2,setsar=1")
        .arg(factor, height, filter).arg(size.width()).arg(size.height());
}

// A top-down, uncompressed BMP header lets image2pipe read each frame's
// dimensions without re-encoding or copying the RGB32 pixel buffer.
static std::array<uchar, 54> bitmapHeader(const QImage &frame)
{
    std::array<uchar, 54> header{};
    header[0] = 'B';
    header[1] = 'M';
    qToLittleEndian<quint32>(header.size() + frame.sizeInBytes(), header.data() + 2);
    qToLittleEndian<quint32>(header.size(), header.data() + 10);
    qToLittleEndian<quint32>(40, header.data() + 14);
    qToLittleEndian<qint32>(frame.width(), header.data() + 18);
    qToLittleEndian<qint32>(-frame.height(), header.data() + 22);
    header[26] = 1;
    header[28] = 32;
    qToLittleEndian<quint32>(frame.sizeInBytes(), header.data() + 34);
    return header;
}

struct Output {
    int media;
    Target file;
    QString program, path, stem;
    Output *audio = nullptr;
    bool temporary = false, failed = false, opened = false;
    qint64 start = -1, count = 0;
    Encoder encoder;
    MidiTrack midi;
    Mixer mixer;
    QImage frame;

    bool push(const Batch &batch)
    {
        if (start < 0 || batch.time <= start)
            return true;
        if (media == Video) {
            const auto &image = batch.images[file.sources.first() == "1" ? 1 : 0];
            if (!image.isNull())
                frame = image;
            if (frame.isNull() && batch.time - start < 500)
                return true;
            if (!opened) {
                if (frame.isNull()) {
                    frame = QImage(640, 480, QImage::Format_RGB32);
                    if (frame.isNull())
                        return false;
                    frame.fill(Qt::black);
                }
                const auto size = canvas(file, frame.size());
                QStringList args{ "-filter_threads", "2", "-f", "image2pipe", "-c:v", "bmp",
                                  "-threads", "1", "-probesize", "32", "-framerate", QString::number(file.fps),
                                  "-i", "pipe:0", "-vf", videoFilter(file, size) };
                opened = encoder.start(program, args + options(file) + QStringList{ path });
                if (!opened)
                    return false;
            }
            if (count * 1000 >= (batch.time - start) * file.fps)
                return true;
            const auto header = bitmapHeader(frame);
            while (count * 1000 < (batch.time - start) * file.fps) {
                if (!encoder.send(header.data(), header.size()) ||
                    !encoder.send(frame.constBits(), frame.sizeInBytes()))
                    return false;
                ++count;
            }
        } else if (media == Audio) {
            if (!opened) {
                QStringList args{ "-f", "s16le", "-ar", "48000", "-ac", "2", "-i", "pipe:0" };
                opened = encoder.start(program, args + options(file) + QStringList{ path });
                if (!opened)
                    return false;
            }
            for (const auto &block : batch.audio)
                if (block.time >= start)
                    mixer.append(block, file, start);
            return mixer.flush(encoder, batch.time - start, false);
        } else {
            if (!opened && !(opened = midi.open(path)))
                return false;
            for (const auto &event : batch.midi)
                if (event.time >= start && !midi.write(event, start))
                    return false;
        }
        return true;
    }

    bool finish(qint64 time)
    {
        if (!opened)
            return media != Video || start < 0 || time <= start;
        if (media == Midi)
            return midi.finish(time - start);
        if (media == Audio && !mixer.flush(encoder, time - start, true))
            return false;
        return encoder.finish();
    }

    bool mux()
    {
        const auto suffix = extension(file);
        QStringList args{ "-i", path, "-i", audio->path, "-map", "0:v:0", "-map", "1:a:0", "-c", "copy", stem + "." + suffix };
        if (audio->failed || !encoder.start(program, args) || !encoder.finish())
            return false;
        QFile::remove(path);
        return true;
    }
};

using Outputs = std::vector<std::unique_ptr<Output>>;

void run(Pipeline &p, Outputs outputs)
{
    auto fail = [&](Output &out) {
        out.failed = true;
        QString message = out.encoder.error;
        if (message.isEmpty())
            message = QCoreApplication::translate("MainWindow", "Recording failed.");
        std::lock_guard<std::mutex> guard(hub.lock);
        hub.errors << out.file.name + ": " + message;
    };
    qint64 time = 0;
    for (;;) {
        Batch batch;
        {
            std::unique_lock<std::mutex> guard(hub.lock);
            p.ready.wait(guard, [&] { return p.closing || !p.queue.empty(); });
            if (p.queue.empty())
                break;
            batch = std::move(p.queue.front());
            p.queue.pop_front();
            hub.queued -= batch.bytes;
            hub.space.notify_all();
        }
        time = batch.time;
        bool viable = false;
        for (auto &out : outputs) {
            if (!out->failed && !out->push(batch))
                fail(*out);
            viable |= !out->failed && !out->temporary;
        }
        if (!viable) {
            std::lock_guard<std::mutex> guard(hub.lock);
            p.closing = true;
            for (const auto &queued : p.queue)
                hub.queued -= queued.bytes;
            p.queue.clear();
            hub.updateTaps();
            break;
        }
    }
    for (auto &out : outputs)
        if (!out->failed && !out->finish(time))
            fail(*out);
    for (auto &out : outputs)
        if (!out->failed && out->opened && out->audio && !out->mux())
            fail(*out);
    if (std::none_of(outputs.begin(), outputs.end(), [](const auto &out) { return out->failed; }))
        for (auto &out : outputs)
            if (out->temporary && out->opened)
                QFile::remove(out->path);
    std::lock_guard<std::mutex> guard(hub.lock);
    p.done = true;
}

QString folder()
{
    return QDir(QString::fromUtf8(usr_path)).absoluteFilePath("recordings");
}

// A stop only detaches its own taps. Finalization, including the last mux,
// happens on that recording's worker while other captures keep running.
QStringList reap(bool shutdown = false)
{
    std::vector<std::unique_ptr<Pipeline>> finished;
    {
        std::lock_guard<std::mutex> guard(hub.lock);
        auto &sessions = hub.sessions;
        for (auto it = sessions.begin(); it != sessions.end();) {
            if (!shutdown && !(*it)->done) {
                ++it;
                continue;
            }
            hub.close(**it);
            finished.push_back(std::move(*it));
            it = sessions.erase(it);
        }
        if (!finished.empty())
            hub.updateTaps();
    }
    for (auto &p : finished)
        p->worker.join();
    std::lock_guard<std::mutex> guard(hub.lock);
    QStringList errors;
    errors.swap(hub.errors);
    return errors;
}

Pipeline *running(const QString &key)
{
    for (const auto &p : hub.sessions)
        if (!p->closing && p->group.key() == key)
            return p.get();
    return nullptr;
}

// Allow an immediate second take while the first file is being muxed,
// but bound the number of finalizing encoders on rapid stop/start.
bool available(const QString &key)
{
    int finishing = 0;
    for (const auto &p : hub.sessions) {
        if (p->group.key() == key && (!p->closing || ++finishing >= 2))
            return false;
    }
    return true;
}

QString begin(const QVector<Group> &groups, bool startup)
{
    if (groups.isEmpty())
        return {};
    QDir root(folder());
    QString stamp = QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss-zzz");
    if (root.exists(stamp))
        stamp += "-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!root.mkpath(".") || !root.mkdir(stamp) || !root.cd(stamp))
        return QCoreApplication::translate("MainWindow", "Cannot create recording folder.") + "\n" + folder();

    // Older VM files can supply a legacy FFmpeg override. Only run a custom
    // path unattended once the user has selected it in host preferences.
    const auto configured = QString::fromUtf8(video_input_ffmpeg);
    const auto approved = configured.isEmpty() ? QString() : QSettings().value("Recording/FFmpeg").toString();
    const auto program = qt_video_input_ffmpeg_executable(configured == approved ? configured : QString());
    QString error;
    int number = 0;
    std::lock_guard<std::mutex> guard(hub.lock);
    for (const auto &g : groups) {
        if (!available(g.key()))
            continue;
        if (g.media != Midi && program.isEmpty()) {
            error = QCoreApplication::translate("MainWindow", "FFmpeg was not found.");
            continue;
        }
        auto p = std::make_unique<Pipeline>();
        p->group = g;
        if (startup && g.first().policy == Delayed)
            p->delay = 1000LL * g.first().seconds;
        Outputs outputs;
        auto add = [&](int media, const Target &t, bool temporary = false) {
            auto out = std::make_unique<Output>();
            out->file = t;
            out->media = media;
            out->program = program;
            out->temporary = temporary;
            out->start = p->delay;
            QString safe = t.name;
            safe.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N} _-]")), "_");
            out->stem = root.absoluteFilePath(QString::number(++number) + "-" + safe);
            out->path = out->stem + (temporary ? ".track." : ".") + extension(t);
            p->mask |= media == Audio ? Sound : media == Midi ? Events :
                       t.sources.first() == "1" ? SecondScreen : FirstScreen;
            outputs.push_back(std::move(out));
            return outputs.back().get();
        };
        // Encode each requested codec once from the original mix. The
        // standalone audio file keeps its own format, even for MP4 + AAC.
        QHash<QString, Output *> tracks;
        if (g.keepTrack)
            tracks.insert(g.track.codec, add(Audio, g.track));
        for (const auto &t : g.files) {
            auto *out = add(g.media, t);
            if (!g.track.id.isEmpty()) {
                auto mix = g.track;
                mix.codec = embeddedCodec(t, mix);
                if (!tracks.contains(mix.codec))
                    tracks.insert(mix.codec, add(Audio, mix, true));
                out->audio = tracks.value(mix.codec);
                out->path = out->stem + ".video." + extension(t);
            }
        }
        p->worker = std::thread(run, std::ref(*p), std::move(outputs));
        hub.sessions.push_back(std::move(p));
    }
    hub.updateTaps();
    return error;
}

struct Buttons {
    QAction *record, *pause, *finish;
    QMenu *menu;
    explicit Buttons(QMenu *menu) : menu(menu)
    {
        record = menu->addAction(QIcon(":/settings/qt/icons/record.ico"), QCoreApplication::translate("MainWindow", "&Record"));
        pause = menu->addAction(QIcon(":/menuicons/qt/icons/pause.ico"), QCoreApplication::translate("MainWindow", "&Pause"));
        finish = menu->addAction(QIcon(":/menuicons/qt/icons/stop.ico"), QCoreApplication::translate("MainWindow", "Stop"));
        for (auto *action : { record, pause, finish })
            action->setAutoRepeat(false);
        pause->setCheckable(true);
    }

    void state(bool canStart, bool busy, bool paused)
    {
        record->setEnabled(canStart);
        pause->setEnabled(busy);
        pause->setChecked(busy && paused);
        finish->setEnabled(busy);
    }
};

struct Controls : QObject {
    QWidget *owner;
    Buttons all;
    QTimer timer;
    QToolButton *indicator = nullptr;
    QAction *divider;
    QVector<Group> groups;
    QVector<Buttons> individual;

    explicit Controls(QWidget *window, QMenu *tools)
        : QObject(window), owner(window), all(tools->addMenu(QCoreApplication::translate("MainWindow", "Recording")))
    {
        auto *menu = all.menu;
        if (auto *main = qobject_cast<QMainWindow *>(owner)) {
            indicator = new QToolButton(main);
            indicator->setAutoRaise(true);
            indicator->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            indicator->setPopupMode(QToolButton::InstantPopup);
            indicator->setMenu(menu);
            indicator->setToolTip(menu->title());
            main->statusBar()->addPermanentWidget(indicator);
            indicator->hide();
        }
        all.record->setObjectName("record_start");
        all.pause->setObjectName("record_pause");
        all.finish->setObjectName("record_stop");
        menu->insertSection(all.record, QCoreApplication::translate("SettingsInputRouting", "User controlled"));
        connectButtons(all, {});
        menu->addSeparator();
        divider = menu->addSeparator();
        auto *open = menu->addAction(QCoreApplication::translate("MainWindow", "Open recordings folder"));
        connect(open, &QAction::triggered, this, [] {
            if (QDir().mkpath(folder()))
                QDesktopServices::openUrl(QUrl::fromLocalFile(folder()));
        });
        connect(&timer, &QTimer::timeout, this, [this] {
            const auto errors = reap();
            update();
            if (!errors.isEmpty())
                warning(errors.join('\n'));
        });
        refresh();
        start({}, true);
    }

    void warning(const QString &message)
    {
        auto *box = new QMessageBox(QMessageBox::Warning, QCoreApplication::translate("MainWindow", "Recording"), message, QMessageBox::Ok, owner);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setTextFormat(Qt::PlainText);
        box->open();
    }

    void refresh()
    {
        groups = configuredGroups();
        // Keep a running take reachable even if its route was removed.
        {
            std::lock_guard<std::mutex> guard(hub.lock);
            for (const auto &p : hub.sessions) {
                if (p->closing)
                    continue;
                auto it = std::find_if(groups.begin(), groups.end(), [&](const Group &g) { return g.key() == p->group.key(); });
                if (it == groups.end())
                    groups.append(p->group);
                else
                    *it = p->group;
            }
        }
        for (const auto &buttons : individual) {
            all.menu->removeAction(buttons.menu->menuAction());
            buttons.menu->setObjectName({});
            buttons.menu->deleteLater();
        }
        individual.clear();
        for (const auto &g : groups) {
            auto *menu = new QMenu(g.title().replace("&", "&&"), all.menu);
            menu->setObjectName(g.key());
            all.menu->insertMenu(divider, menu);
            individual.append(Buttons(menu));
            connectButtons(individual.last(), g.key());
        }
        update();
    }

    // The top-level actions and their keyboard shortcuts only address manual
    // outputs. A named submenu always addresses exactly one linked group.
    static bool matches(const Group &g, const QString &key)
    {
        return key.isEmpty() ? g.first().policy == Manual : g.key() == key;
    }

    void connectButtons(const Buttons &buttons, const QString &key)
    {
        connect(buttons.record, &QAction::triggered, this, [this, key] { start(key); });
        connect(buttons.pause, &QAction::triggered, this, [this, key](bool paused) { change(key, false, paused); });
        connect(buttons.finish, &QAction::triggered, this, [this, key] { change(key, true, false); });
    }

    void change(const QString &key, bool stop, bool paused)
    {
        {
            std::lock_guard<std::mutex> guard(hub.lock);
            for (auto &p : hub.sessions) {
                if (p->closing || !matches(p->group, key))
                    continue;
                if (stop)
                    hub.close(*p);
                else
                    p->paused = paused;
            }
            hub.updateTaps();
        }
        if (stop)
            refresh();
        else
            update();
    }

    void start(const QString &key, bool startup = false)
    {
        QVector<Group> selected;
        {
            std::lock_guard<std::mutex> guard(hub.lock);
            for (const auto &g : groups)
                if ((startup ? g.first().policy != Manual : matches(g, key)) && available(g.key()))
                    selected.append(g);
        }
        const auto error = begin(selected, startup);
        if (!error.isEmpty())
            warning(error);
        update();
    }

    void update()
    {
        bool canStart = false, busy = false, paused = true;
        bool any = false, allPaused = true;
        qint64 elapsed = 0;
        struct State { bool available, running, paused; };
        QVector<State> states;
        states.reserve(groups.size());
        bool pending;
        {
            std::lock_guard<std::mutex> guard(hub.lock);
            pending = !hub.sessions.empty();
            for (const auto &g : groups) {
                const auto key = g.key();
                const auto *p = running(key);
                states.append(State{ !p && available(key), p != nullptr, p && p->paused });
                if (p)
                    elapsed = qMax(elapsed, p->time - p->delay);
            }
        }
        // QAction changes can invoke slots synchronously. Keep the capture
        // callbacks free to enqueue samples during UI updates.
        for (int i = 0; i < states.size(); ++i) {
            const auto &s = states.at(i);
            auto &buttons = individual[i];
            buttons.state(s.available, s.running, s.paused);
            buttons.menu->setIcon(!s.running ? QIcon() : s.paused ? all.pause->icon() : all.record->icon());
            if (groups.at(i).first().policy == Manual) {
                canStart |= s.available;
                busy |= s.running;
                paused &= !s.running || s.paused;
            }
            any |= s.running;
            allPaused &= !s.running || s.paused;
        }
        all.state(canStart, busy, paused);
        if (indicator) {
            indicator->setIcon(allPaused && any ? all.pause->icon() : all.record->icon());
            indicator->setVisible(pending);
            const auto seconds = elapsed / 1000;
            indicator->setText(!any ? QStringLiteral("…") :
                QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0'))
                    .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0')));
        }
        if (!pending)
            timer.stop();
        else if (!timer.isActive())
            timer.start(200);
    }
};
QPointer<Controls> controls;
}

QList<QAction *> install(QWidget *owner, QMenu *tools)
{
    controls = new Controls(owner, tools);
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, owner, &shutdown);
    return { controls->all.record, controls->all.pause, controls->all.finish };
}

void refresh()
{
    if (controls)
        controls->refresh();
}

void shutdown()
{
    for (const auto &message : reap(true))
        qWarning().noquote() << message;
}

void capture(int monitor, const QRect &rect, const bitmap_t *picture)
{
    if (monitor < 0 || monitor > 1 || !(hub.active.load() & (FirstScreen << monitor)) ||
        !picture || rect.isEmpty() || !QRect(0, 0, qMin(picture->w, 2048), qMin(picture->h, 2048)).contains(rect))
        return;
    QImage frame(rect.size(), QImage::Format_RGB32);
    if (frame.isNull())
        return;
    for (int y = 0; y < rect.height(); ++y)
        video_copy(frame.scanLine(y), picture->line[rect.y() + y] + rect.x(), rect.width() * 4);
    std::lock_guard<std::mutex> guard(hub.lock);
    for (const auto &p : hub.sessions) {
        if (!(p->taps() & (FirstScreen << monitor)))
            continue;
        auto &last = p->pending.images[monitor];
        p->pending.bytes += frame.sizeInBytes() - last.sizeInBytes();
        last = frame;
    }
}
}

extern "C" void
recording_audio(const void *stream, int slot, const char *key, const void *samples, int frames, int rate,
                int gain, int wide, int audible)
{
    using namespace Recording;
    if (!(hub.active & Sound) || !samples || frames <= 0 || frames > 262144 || rate < 1000)
        return;
    const int bytes = frames * (wide ? 8 : 4);
    AudioBlock block{ stream, QStringLiteral("slot:%1").arg(slot),
                      key && *key ? "key:" + QString::fromUtf8(key) : QString(),
                      QByteArray(static_cast<const char *>(samples), bytes),
                      rate, gain, bool(wide), bool(audible), 0 };
    std::lock_guard<std::mutex> guard(hub.lock);
    for (const auto &p : hub.sessions) {
        if ((p->taps() & Sound) && p->pending.bytes < MaxQueued) {
            block.time = p->time;
            p->pending.audio.append(block);
            p->pending.bytes += bytes;
        }
    }
}

extern "C" void
recording_midi(const void *port, unsigned char byte)
{
    using namespace Recording;
    if (!(hub.active & Events))
        return;
    std::lock_guard<std::mutex> guard(hub.lock);
    for (const auto &p : hub.sessions) {
        if ((p->taps() & Events) && p->pending.midi.size() < 65536) {
            p->pending.midi.append({ port, byte, p->time });
            p->pending.bytes += sizeof(Byte);
        }
    }
}

extern "C" void
recording_tick(int milliseconds)
{
    using namespace Recording;
    if (!hub.active)
        return;
    std::unique_lock<std::mutex> guard(hub.lock);
    // Backpressure only between CPU quanta, never inside a sound or video callback.
    hub.space.wait(guard, [] {
        return !hub.active || (hub.queued < MaxQueued &&
            std::none_of(hub.sessions.begin(), hub.sessions.end(), [](const auto &p) { return p->queue.size() >= 100; }));
    });
    for (auto &p : hub.sessions) {
        if (!p->taps())
            continue;
        const auto before = p->time;
        p->time += milliseconds;
        if (before < p->delay && p->time >= p->delay)
            hub.updateTaps();
        if (p->time > p->delay && before / 10 != p->time / 10)
            hub.submit(*p);
    }
}
