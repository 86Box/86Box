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
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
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
    qint64 time = 0, manual = -1, bytes = 0;
    QVector<AudioBlock> audio;
    QVector<Byte> midi;
    std::array<QImage, 2> images;
};

constexpr qint64 MaxQueued = 64 * 1024 * 1024;
enum Tap { Sound = 1, Events = 2, FirstScreen = 4, SecondScreen = 8, Clock = 16 };
struct Pipeline {
    std::mutex lock;
    std::condition_variable changed;
    std::deque<Batch> queue;
    Batch pending;
    qint64 time = 0, manual = -1, queued = 0;
    std::atomic_bool closing{false};
    bool paused = false;
    unsigned mask = 0, manualMask = 0;
    QVector<QPair<qint64, unsigned>> delayed;
    std::atomic<qint64> elapsed{0};
    std::atomic_uint active{0};
    std::atomic_bool done{false};
    std::thread worker;
    QStringList errors;
    int reported = 0;

    void submit()
    {
        pending.time = time;
        pending.manual = manual;
        queued += pending.bytes;
        queue.emplace_back(std::move(pending));
        pending = {};
        changed.notify_one();
    }
};
Pipeline pipeState;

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
    QSize size;

    bool push(const Batch &batch)
    {
        if (file.policy == Manual && start < 0)
            start = batch.manual;
        if (start < 0 || batch.time <= start)
            return true;
        if (media == Video) {
            const auto &image = batch.images[file.sources.first() == "1" ? 1 : 0];
            if (!image.isNull())
                frame = image;
            if (frame.isNull() && batch.time - start < 500)
                return true;
            if (!opened) {
                size = frame.isNull() ? QSize(640, 480) : frame.size();
                if (file.height)
                    size.scale(file.height * 2, file.height, Qt::KeepAspectRatio);
                size = QSize((size.width()+1) & ~1, (size.height()+1) & ~1);
                QStringList args{ "-f", "rawvideo", "-pixel_format", "bgr0", "-video_size",
                                  QString("%1x%2").arg(size.width()).arg(size.height()),
                                  "-framerate", QString::number(file.fps), "-i", "pipe:0" };
                opened = encoder.start(program, args + options(file) + QStringList{ path });
                if (!opened)
                    return false;
            }
            if (count * 1000 >= (batch.time - start) * file.fps)
                return true;
            QImage converted = frame;
            if (frame.size() != size) {
                converted = QImage(size, QImage::Format_RGB32);
                if (converted.isNull())
                    return false;
                converted.fill(Qt::black);
                if (!frame.isNull()) {
                    QRect box(QPoint(), frame.size().scaled(size, Qt::KeepAspectRatio));
                    box.moveCenter(converted.rect().center());
                    QPainter(&converted).drawImage(box, frame);
                }
            }
            while (count * 1000 < (batch.time - start) * file.fps) {
                if (!encoder.send(converted.constBits(), converted.sizeInBytes()))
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
        const auto suffix = linkedExtension(file, audio->file);
        QStringList args{ "-i", path, "-i", audio->path, "-map", "0:v:0", "-map", "1:a:0", "-c", "copy", stem + "." + suffix };
        if (audio->failed || !encoder.start(program, args) || !encoder.finish())
            return false;
        QFile::remove(path);
        return true;
    }
};

using Outputs = std::vector<std::unique_ptr<Output>>;

void run(Outputs outputs)
{
    auto &p = pipeState;
    auto fail = [&](Output &out) {
        out.failed = true;
        QString message = out.encoder.error;
        if (message.isEmpty())
            message = QCoreApplication::translate("MainWindow", "Recording failed.");
        std::lock_guard<std::mutex> guard(p.lock);
        p.errors << out.file.name + ": " + message;
    };
    qint64 time = 0;
    for (;;) {
        Batch batch;
        {
            std::unique_lock<std::mutex> guard(p.lock);
            p.changed.wait(guard, [&] { return p.closing || !p.queue.empty(); });
            if (p.queue.empty())
                break;
            batch = std::move(p.queue.front());
            p.queue.pop_front();
            p.queued -= batch.bytes;
            p.changed.notify_all();
        }
        time = batch.time;
        bool viable = false;
        for (auto &out : outputs) {
            if (!out->failed && !out->push(batch))
                fail(*out);
            viable |= !out->failed;
        }
        if (!viable) {
            std::lock_guard<std::mutex> guard(p.lock);
            p.active = 0;
            p.closing = true;
            p.queue.clear();
            p.changed.notify_all();
            break;
        }
    }
    for (auto &out : outputs)
        if (!out->failed && !out->finish(time))
            fail(*out);
    for (auto &out : outputs)
        if (!out->failed && out->opened && out->audio && !out->mux())
            fail(*out);
    if (p.errors.isEmpty())
        for (auto &out : outputs)
            if (out->temporary && out->opened)
                QFile::remove(out->path);
    p.done = true;
}

QString folder()
{
    return QDir(QString::fromUtf8(usr_path)).absoluteFilePath("recordings");
}

bool begin(bool manual, QString &error)
{
    auto &p = pipeState;
    const auto audio = load(Audio);
    const auto video = load(Video);
    const auto midi = load(Midi);
    const auto armed = [manual](const Target &t) {
        return !t.sources.isEmpty() && (t.policy == Automatic || t.policy == Delayed || (manual && t.policy == Manual));
    };
    if (!std::any_of(audio.cbegin(), audio.cend(), armed) &&
        !std::any_of(video.cbegin(), video.cend(), armed) &&
        !std::any_of(midi.cbegin(), midi.cend(), armed)) {
        if (manual)
            error = QCoreApplication::translate("MainWindow", "No file outputs are enabled.");
        return false;
    }

    QDir root(folder());
    const QString stamp = QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss-zzz");
    if (!root.mkpath(".") || !root.mkdir(stamp) || !root.cd(stamp)) {
        error = QCoreApplication::translate("MainWindow", "Cannot create recording folder.") + "\n" + folder();
        return false;
    }
    // Older VM files can supply a legacy FFmpeg override. Only run a custom
    // path unattended once the user has selected it in host preferences.
    const auto configured = QString::fromUtf8(video_input_ffmpeg);
    const auto approved = configured.isEmpty() ? QString() : QSettings().value("Recording/FFmpeg").toString();
    const auto program = qt_video_input_ffmpeg_executable(configured == approved ? configured : QString());
    Outputs outputs;
    p.mask = Clock;
    p.manualMask = 0;
    p.delayed.clear();
    p.elapsed = 0;
    auto add = [&](int media, const Target &t, bool temporary = false) -> Output * {
        if (t.policy == Off || t.sources.isEmpty())
            return nullptr;
        if (media != Midi && program.isEmpty()) {
            if (armed(t))
                error = QCoreApplication::translate("MainWindow", "FFmpeg was not found.");
            return nullptr;
        }
        auto out = std::make_unique<Output>();
        out->file = t;
        out->media = media;
        out->program = program;
        out->temporary = temporary;
        out->start = t.policy == Manual ? -1 : t.policy == Delayed ? 1000LL * t.seconds : 0;
        QString safe = t.name;
        safe.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N} _-]")), "_");
        out->stem = root.absoluteFilePath(QString::number(outputs.size() + 1) + "-" + safe);
        out->path = out->stem + (temporary ? ".track." : ".") + extension(t);
        const unsigned tap = media == Audio ? Sound : media == Midi ? Events :
                             t.sources.first() == "1" ? SecondScreen : FirstScreen;
        if (t.policy == Manual)
            p.manualMask |= tap;
        else if (t.policy == Delayed)
            p.delayed.append(qMakePair(out->start, tap));
        else
            p.mask |= tap;
        outputs.push_back(std::move(out));
        return outputs.back().get();
    };
    for (const auto &t : audio)
        add(Audio, t);
    for (const auto &t : midi)
        add(Midi, t);
    for (const auto &t : video) {
        auto *out = add(Video, t);
        if (!out || t.audio.isEmpty())
            continue;
        for (auto a : audio) {
            if (a.id != t.audio || a.sources.isEmpty())
                continue;
            // Share the encoded stream only when the two timelines agree.
            for (const auto &other : outputs)
                if (other->media == Audio && other->file.id == a.id && other->start == out->start)
                    out->audio = other.get();
            if (!out->audio) {
                a.policy = t.policy;
                a.seconds = t.seconds;
                out->audio = add(Audio, a, true);
            }
            out->path = out->stem + ".video." + extension(t);
            break;
        }
    }
    if (manual)
        p.mask |= p.manualMask;
    if (outputs.empty() || (p.mask == Clock && p.delayed.isEmpty()))
        return false;
    std::sort(p.delayed.begin(), p.delayed.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    std::lock_guard<std::mutex> guard(p.lock);
    p.closing = p.paused = p.done = false;
    p.time = p.queued = 0;
    p.manual = manual ? 0 : -1;
    p.pending = {};
    p.errors.clear();
    p.reported = 0;
    p.worker = std::thread(run, std::move(outputs));
    p.active = p.mask;
    return true;
}

void stop()
{
    auto &p = pipeState;
    std::lock_guard<std::mutex> guard(p.lock);
    p.active = 0;
    if (p.worker.joinable() && !p.closing) {
        p.closing = true;
        p.submit();
    }
}

struct Controls : QObject {
    QWidget *owner;
    QAction *record, *pause, *finish;
    QTimer timer;
    QToolButton *indicator = nullptr;

    explicit Controls(QWidget *window, QMenu *tools) : QObject(window), owner(window)
    {
        auto *menu = tools->addMenu(QCoreApplication::translate("MainWindow", "Recording"));
        record = menu->addAction(QIcon(":/settings/qt/icons/record.ico"), QCoreApplication::translate("MainWindow", "&Record"));
        pause = menu->addAction(QIcon(":/menuicons/qt/icons/pause.ico"), QCoreApplication::translate("MainWindow", "&Pause"));
        finish = menu->addAction(QIcon(":/menuicons/qt/icons/stop.ico"), QCoreApplication::translate("MainWindow", "Stop"));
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
        record->setObjectName("record_start");
        pause->setObjectName("record_pause");
        finish->setObjectName("record_stop");
        for (auto *action : { record, pause, finish })
            action->setAutoRepeat(false);
        pause->setCheckable(true);
        menu->addSeparator();
        auto *open = menu->addAction(QCoreApplication::translate("MainWindow", "Open recordings folder"));
        connect(open, &QAction::triggered, this, [] {
            if (QDir().mkpath(folder()))
                QDesktopServices::openUrl(QUrl::fromLocalFile(folder()));
        });
        connect(record, &QAction::triggered, this, [this] { start(true); });
        connect(pause, &QAction::triggered, this, [this](bool checked) {
            auto &p = pipeState;
            std::lock_guard<std::mutex> guard(p.lock);
            p.paused = checked;
            if (!p.closing)
                p.active = checked ? 0 : p.mask;
            update();
        });
        connect(finish, &QAction::triggered, this, [this] { stop(); update(); });
        connect(&timer, &QTimer::timeout, this, [this] {
            auto &p = pipeState;
            if (indicator && p.worker.joinable() && !p.closing) {
                const auto seconds = p.elapsed.load() / 1000;
                indicator->setText(QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0'))
                                   .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0')));
            }
            if (!p.worker.joinable() || p.done) {
                timer.stop();
                if (p.worker.joinable())
                    p.worker.join();
                update();
            }
            QStringList messages;
            {
                std::lock_guard<std::mutex> guard(p.lock);
                messages = p.errors.mid(p.reported);
                p.reported = p.errors.size();
            }
            if (!messages.isEmpty())
                warning(messages.join('\n'));
        });
        start(false);
    }

    void warning(const QString &message)
    {
        auto *box = new QMessageBox(QMessageBox::Warning, QCoreApplication::translate("MainWindow", "Recording"), message, QMessageBox::Ok, owner);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setTextFormat(Qt::PlainText);
        box->open();
    }

    void start(bool manual)
    {
        auto &p = pipeState;
        if (p.worker.joinable()) {
            std::lock_guard<std::mutex> guard(p.lock);
            p.manual = p.time;
            p.mask |= p.manualMask;
            if (!p.closing && !p.paused)
                p.active = p.mask;
        } else {
            QString error;
            if (begin(manual, error))
                timer.start(200);
            if (!error.isEmpty())
                warning(error);
        }
        update();
    }

    void update()
    {
        const auto &p = pipeState;
        const bool running = p.worker.joinable() && !p.closing;
        record->setEnabled(!p.worker.joinable() || (running && p.manualMask && p.manual == -1 && !p.paused));
        pause->setEnabled(running);
        pause->setChecked(running && p.paused);
        finish->setEnabled(running);
        if (indicator) {
            indicator->setIcon(p.paused ? pause->icon() : record->icon());
            indicator->setVisible(p.worker.joinable());
            if (!running)
                indicator->setText(QStringLiteral("…"));
            else if (!p.elapsed)
                indicator->setText(QStringLiteral("00:00:00"));
        }
    }
};
}

QList<QAction *> install(QWidget *owner, QMenu *tools)
{
    auto *controls = new Controls(owner, tools);
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, owner, &shutdown);
    return { controls->record, controls->pause, controls->finish };
}

void shutdown()
{
    auto &p = pipeState;
    stop();
    if (p.worker.joinable())
        p.worker.join();
    for (const auto &message : p.errors)
        qWarning().noquote() << message;
}

void capture(int monitor, const QRect &rect, const bitmap_t *picture)
{
    auto &p = pipeState;
    if (monitor < 0 || monitor > 1 || !(p.active.load() & (FirstScreen << monitor)) ||
        !picture || rect.isEmpty() || !QRect(0, 0, qMin(picture->w, 2048), qMin(picture->h, 2048)).contains(rect))
        return;
    QImage frame(rect.size(), QImage::Format_RGB32);
    if (frame.isNull())
        return;
    for (int y = 0; y < rect.height(); ++y)
        video_copy(frame.scanLine(y), picture->line[rect.y() + y] + rect.x(), rect.width() * 4);
    std::lock_guard<std::mutex> guard(p.lock);
    if (p.active & (FirstScreen << monitor)) {
        auto &last = p.pending.images[monitor];
        p.pending.bytes += frame.sizeInBytes() - last.sizeInBytes();
        last = std::move(frame);
    }
}
}

extern "C" void
recording_audio(const void *stream, int slot, const char *key, const void *samples, int frames, int rate,
                int gain, int wide, int audible)
{
    using namespace Recording;
    auto &p = pipeState;
    if (!(p.active & Sound) || !samples || frames <= 0 || frames > 262144 || rate < 1000)
        return;
    const int bytes = frames * (wide ? 8 : 4);
    std::lock_guard<std::mutex> guard(p.lock);
    if ((p.active & Sound) && p.pending.bytes < MaxQueued) {
        p.pending.audio.append({ stream, QStringLiteral("slot:%1").arg(slot),
                                 key && *key ? "key:" + QString::fromUtf8(key) : QString(),
                                 QByteArray(static_cast<const char *>(samples), bytes),
                                 rate, gain, bool(wide), bool(audible), p.time });
        p.pending.bytes += bytes;
    }
}

extern "C" void
recording_midi(const void *port, unsigned char byte)
{
    using namespace Recording;
    auto &p = pipeState;
    if (!(p.active & Events))
        return;
    std::lock_guard<std::mutex> guard(p.lock);
    if ((p.active & Events) && p.pending.midi.size() < 65536) {
        p.pending.midi.append({ port, byte, p.time });
        p.pending.bytes += sizeof(Byte);
    }
}

extern "C" void
recording_tick(int milliseconds)
{
    using namespace Recording;
    auto &p = pipeState;
    if (!p.active)
        return;
    std::unique_lock<std::mutex> guard(p.lock);
    if (!p.active)
        return;
    auto before = p.time;
    p.time += milliseconds;
    p.elapsed = p.time;
    while (!p.delayed.isEmpty() && p.time >= p.delayed.last().first) {
        p.mask |= p.delayed.takeLast().second;
        p.active = p.mask;
    }
    if (p.mask == Clock || before / 10 == p.time / 10)
        return;
    // Backpressure only between CPU quanta, never inside a sound or video callback.
    p.changed.wait(guard, [&] { return p.closing || (p.queued < MaxQueued && p.queue.size() < 100); });
    if (!p.closing)
        p.submit();
}
