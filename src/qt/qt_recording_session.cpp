/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_recording_encoder.hpp"
#include "qt_video_input.hpp"

#include <QDebug>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QSettings>
#include <QUuid>
#include <algorithm>
#include <functional>

#include <atomic>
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
    bool sameSchedule(const Target &a, const Target &b)
    {
        return a.policy == b.policy && (a.policy != Delayed || a.seconds == b.seconds);
    }

    QVector<Group> configuredGroups()
    {
        QVector<Group> groups;
        const auto     audio = load(Audio);
        for (const auto &video : load(Video)) {
            if (video.policy == Off || video.sources.isEmpty())
                continue;
            Group g { Video, { video }, {} };
            for (const auto &a : audio) {
                if (a.id == video.audio && !a.sources.isEmpty()) {
                    g.track     = a;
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
                groups.append(Group { Audio, { a }, {} });
        }
        for (const auto &m : load(Midi))
            if (m.policy != Off && !m.sources.isEmpty())
                groups.append(Group { Midi, { m }, {} });
        return groups;
    }

    constexpr qint64 MaxQueued   = 64 * 1024 * 1024;
    constexpr qint64 VideoBudget = MaxQueued - 8 * 1024 * 1024; // Reserve space for linked audio.
    enum Tap { Sound        = 1,
               Events       = 2,
               FirstScreen  = 4,
               SecondScreen = 8,
               Clock        = 16,
               Disc         = 32 };

    struct Pipeline {
        Group                   group;
        std::condition_variable ready;
        std::deque<Batch>       queue;
        Batch                   pending;
        QStringList             sources;
        qint64                  queued        = 0;
        bool                    skippedFrames = false;
        qint64                  time = 0, delay = 0;
        bool                    closing = false, paused = false, done = false;
        unsigned                mask = 0;
        std::thread             worker;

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
        std::mutex                             lock;
        std::vector<std::unique_ptr<Pipeline>> sessions;
        std::atomic_uint                       active { 0 };
        QStringList                            errors;

        void updateTaps()
        {
            unsigned mask = 0;
            for (const auto &p : sessions)
                mask |= p->taps();
            active = mask;
        }

        // A stalled encoder must never hold up emulation or another recording.
        // Finish this group at the last complete batch if audio falls behind.
        void overflow(Pipeline &p)
        {
            p.closing = true;
            p.pending = {};
            errors << p.group.title() + ": " + QCoreApplication::translate("MainWindow", "Recording stopped because the encoder could not keep up.");
            updateTaps();
            p.ready.notify_one();
        }

        void submit(Pipeline &p)
        {
            if (p.queue.size() >= 500) {
                overflow(p);
                return;
            }
            p.pending.time = p.time;
            p.queued += p.pending.bytes;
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

    void run(Pipeline &p, std::unique_ptr<EncoderSet> encoders)
    {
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
                p.queued -= batch.bytes;
            }
            time              = batch.time;
            const bool viable = encoders->push(batch);
            if (!encoders->errors.isEmpty()) {
                std::lock_guard<std::mutex> guard(hub.lock);
                hub.errors.append(encoders->errors);
                encoders->errors.clear();
            }
            if (!viable) {
                std::lock_guard<std::mutex> guard(hub.lock);
                p.closing = true;
                p.queued  = 0;
                p.queue.clear();
                hub.updateTaps();
                break;
            }
        }
        encoders->finish(time);
        std::lock_guard<std::mutex> guard(hub.lock);
        hub.errors.append(encoders->errors);
        if (p.skippedFrames)
            hub.errors << p.group.title() + ": " + QCoreApplication::translate("MainWindow", "Frames were skipped because the encoder could not keep up.");
        p.done = true;
    }

} // namespace

QString
Session::folder()
{
    return QDir(QString::fromUtf8(usr_path)).absoluteFilePath("recordings");
}

// A stop only detaches its own taps. Finalization, including the last mux,
// happens on that recording's worker while other captures keep running.
QStringList
Session::reap(bool shutdown)
{
    std::vector<std::unique_ptr<Pipeline>> finished;
    {
        std::lock_guard<std::mutex> guard(hub.lock);
        auto                       &sessions = hub.sessions;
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
    QStringList                 errors;
    errors.swap(hub.errors);
    return errors;
}

namespace {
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
        QDir    root(Session::folder());
        QString stamp = QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss-zzz");
        if (root.exists(stamp))
            stamp += "-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!root.mkpath(".") || !root.mkdir(stamp) || !root.cd(stamp))
            return QCoreApplication::translate("MainWindow", "Cannot create recording folder.") + "\n" + Session::folder();

        // Older VM files can supply a legacy FFmpeg override. Only run a custom
        // path unattended once the user has selected it in host preferences.
        const auto                  configured = QString::fromUtf8(video_input_ffmpeg);
        const auto                  approved   = configured.isEmpty() ? QString() : QSettings().value("Recording/FFmpeg").toString();
        const auto                  program    = qt_video_input_ffmpeg_executable(configured == approved ? configured : QString());
        QString                     error;
        int                         number = 0;
        std::lock_guard<std::mutex> guard(hub.lock);
        for (const auto &g : groups) {
            if (!available(g.key()))
                continue;
            if (g.media != Midi && program.isEmpty()) {
                error = QCoreApplication::translate("MainWindow", "FFmpeg was not found.");
                continue;
            }
            auto p   = std::make_unique<Pipeline>();
            p->group = g;
            if (startup && g.first().policy == Delayed)
                p->delay = 1000LL * g.first().seconds;
            if (g.media == Video) {
                for (const auto &file : g.files)
                    p->mask |= file.sources.first() == "1" ? SecondScreen : FirstScreen;
                if (!g.track.id.isEmpty())
                    p->mask |= Sound;
            } else {
                p->mask = g.media == Audio ? Sound : Events;
            }
            if (p->mask & Sound) {
                p->sources = g.media == Audio ? g.first().sources : g.track.sources;
                for (const auto &source : p->sources)
                    if (source.startsWith("cd:"))
                        p->mask |= Disc;
            }
            auto encoders = std::make_unique<EncoderSet>(g, program, root, number, p->delay);
            p->worker     = std::thread(run, std::ref(*p), std::move(encoders));
            hub.sessions.push_back(std::move(p));
        }
        hub.updateTaps();
        return error;
    }

    // The top-level actions and their keyboard shortcuts only address manual
    // outputs. A named submenu always addresses exactly one linked group.
    static bool matches(const Group &g, const QString &key)
    {
        return key.isEmpty() ? g.first().policy == Manual : g.key() == key;
    }

}

QVector<Group>
Session::groups()
{
    auto groups = configuredGroups();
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
    return groups;
}

void
Session::change(const QString &key, bool stop, bool paused)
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

QString
Session::start(const QVector<Group> &groups, const QString &key, bool startup)
{
    QVector<Group> selected;
    {
        std::lock_guard<std::mutex> guard(hub.lock);
        for (const auto &g : groups)
            if ((startup ? g.first().policy != Manual : matches(g, key)) && available(g.key()))
                selected.append(g);
    }
    return begin(selected, startup);
}

Session::Snapshot
Session::snapshot(const QVector<Group> &groups)
{
    Snapshot result;
    result.states.reserve(groups.size());
    {
        std::lock_guard<std::mutex> guard(hub.lock);
        result.pending = !hub.sessions.empty();
        for (const auto &g : groups) {
            const auto  key = g.key();
            const auto *p   = running(key);
            result.states.append(State { !p && available(key), p != nullptr, p && p->paused });
            if (p)
                result.elapsed = qMax(result.elapsed, p->time - p->delay);
        }
    }
    return result;
}

void
shutdown()
{
    for (const auto &message : Session::reap(true))
        qWarning().noquote() << message;
}

void
capture(int monitor, const QRect &rect, const bitmap_t *picture)
{
    if (monitor < 0 || monitor > 1 || !(hub.active.load() & (FirstScreen << monitor)) || !picture || rect.isEmpty() || !QRect(0, 0, qMin(picture->w, 2048), qMin(picture->h, 2048)).contains(rect))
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
        // Preserve the clock and audio. The encoder repeats the last frame.
        const auto delta = frame.sizeInBytes() - last.sizeInBytes();
        if (p->queued + p->pending.bytes + delta > VideoBudget) {
            p->skippedFrames = true;
            continue;
        }
        p->pending.bytes += delta;
        last = frame;
    }
}
}

namespace Recording {
static void
queueAudio(AudioBlock block, const void *samples, int bytes)
{
    std::lock_guard<std::mutex> guard(hub.lock);
    for (const auto &p : hub.sessions) {
        if (!(p->taps() & Sound))
            continue;
        if (!(block.audible && p->sources.contains("mix")) && !p->sources.contains(block.slot) && (block.key.isEmpty() || !p->sources.contains(block.key)))
            continue;
        if (p->queued + p->pending.bytes + bytes > MaxQueued) {
            hub.overflow(*p);
            continue;
        }
        if (block.data.isEmpty())
            block.data = QByteArray(static_cast<const char *>(samples), bytes);
        block.time = p->time;
        p->pending.audio.append(block);
        p->pending.bytes += bytes;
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
    queueAudio({ stream, QStringLiteral("slot:%1").arg(slot), key && *key ? "key:" + QString::fromUtf8(key) : QString(), {}, rate, gain, bool(wide), bool(audible), 0 }, samples, frames * (wide ? 8 : 4));
}

extern "C" int
recording_cd_active()
{
    return !!(Recording::hub.active & Recording::Disc);
}

extern "C" void
recording_cd_audio(int drive, const void *samples, int frames, int rate, int gain)
{
    if (!recording_cd_active() || !samples || frames <= 0 || frames > 262144 || rate < 1000)
        return;
    Recording::queueAudio({ samples, Recording::cdSource(drive), {}, {}, rate, gain, false, false, 0 }, samples, frames * 4);
}

extern "C" void
recording_midi(const void *port, unsigned char byte)
{
    using namespace Recording;
    if (!(hub.active & Events))
        return;
    std::lock_guard<std::mutex> guard(hub.lock);
    for (const auto &p : hub.sessions) {
        if (p->taps() & Events) {
            if (p->pending.midi.size() >= 65536 || p->queued + p->pending.bytes + qint64(sizeof(Byte)) > MaxQueued) {
                hub.overflow(*p);
                continue;
            }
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
    std::lock_guard<std::mutex> guard(hub.lock);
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
