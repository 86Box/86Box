/* SPDX-License-Identifier: GPL-2.0-or-later
 * Qt host video input backends: FFmpeg (local video / network stream) and QImageReader (still / animated images).
 */
#include "qt_video_input.hpp"

#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMutex>
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>
#include <QUrl>
#include <QWaitCondition>
#ifdef Q_OS_WIN
#    include <QUuid>
#    include <qt_windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <deque>
#include <cstring>
#include <memory>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;

#ifdef Q_OS_WIN
using PipeHandle = std::unique_ptr<void, decltype(&CloseHandle)>;
#endif

struct SharedFrame {
    QByteArray             uyvy;
    uint32_t               width    = 0;
    uint32_t               height   = 0;
    uint32_t               stride   = 0;
    video_input_standard_t standard = VIDEO_INPUT_NTSC;
    uint64_t               sequence = 0;
};

struct FrameRef {
    std::shared_ptr<SharedFrame> frame;
};

struct HostSource {
    virtual ~HostSource() = default;
    virtual void setPaused(bool paused) = 0;
    virtual bool hasSignal() = 0;
    virtual bool acquireFrame(uint64_t emuTimeUs, video_input_frame_t *out, void **refOut) = 0;
    virtual size_t readAudio(int16_t * /*buf*/, size_t /*frames*/)
    {
        return 0;
    }
};

uint8_t
clampU8(int v, int lo, int hi)
{
    return static_cast<uint8_t>(std::max(lo, std::min(hi, v)));
}

void
writeErr(char *errBuf, size_t errSize, const QString &msg)
{
    if (!errBuf || errSize == 0)
        return;
    const QByteArray utf8 = msg.toUtf8();
    const size_t     n    = std::min(static_cast<size_t>(utf8.size()), errSize - 1);
    if (n > 0)
        std::memcpy(errBuf, utf8.constData(), n);
    errBuf[n] = '\0';
}

QString
resolveFfmpegExecutable(const char *ffmpegPath)
{
    if (ffmpegPath && *ffmpegPath) {
        const QFileInfo file(QString::fromUtf8(ffmpegPath));
        return file.isFile() ? file.absoluteFilePath() : QString();
    }
    return QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
}

bool
fillFrameOut(const std::shared_ptr<SharedFrame> &frame, video_input_frame_t *out, void **refOut)
{
    if (!frame || frame->uyvy.isEmpty())
        return false;
    auto *ref = new FrameRef{ frame };
    out->data       = reinterpret_cast<const uint8_t *>(frame->uyvy.constData());
    out->width      = frame->width;
    out->height     = frame->height;
    out->stride     = frame->stride;
    out->standard   = frame->standard;
    out->has_signal = true;
    out->sequence   = frame->sequence;
    *refOut         = ref;
    return true;
}

/* Still images are decoded once. Animated images are decoded one frame ahead
 * on a worker thread, so the emulation thread only swaps pointers. */
class ImageSource final : public QThread, public HostSource {
public:
    ImageSource(QString path, video_input_standard_t standard)
        : path(std::move(path)), standard(standard), is50Hz(video_input_standard_is_50hz(standard))
    {
    }

    ~ImageSource() override
    {
        requestInterruption();
        {
            QMutexLocker lock(&mutex);
            wake.wakeAll();
        }
        wait();
    }

    bool open(char *errBuf, size_t errSize)
    {
        reader = std::make_unique<QImageReader>(path);
        reader->setAutoTransform(true);
        if (!reader->canRead()) {
            writeErr(errBuf, errSize,
                     QStringLiteral("Unsupported or unreadable image: %1").arg(reader->errorString()));
            reader.reset();
            return false;
        }
        const QImage first = reader->read();
        if (first.isNull()) {
            writeErr(errBuf, errSize,
                     QStringLiteral("Failed to decode image: %1").arg(reader->errorString()));
            reader.reset();
            return false;
        }

        current  = makeFrame(first, ++sequence);
        animated = reader->supportsAnimation() && reader->imageCount() != 1;
        if (!animated) {
            reader.reset();
            return true;
        }

        currentDelayUs = delayUsFromReader(*reader);
        const int lc   = reader->loopCount();
        if (lc < 0) {
            infiniteLoop   = true;
            loopsRemaining = 0;
        } else {
            infiniteLoop   = false;
            loopsRemaining = lc;
        }
        /* The worker owns the reader from here on. */
        start(QThread::LowPriority);
        return true;
    }

    void setPaused(bool /*paused*/) override
    {
        /* Animation advances on emulated time, which freezes automatically while paused. */
    }

    bool hasSignal() override
    {
        QMutexLocker lock(&mutex);
        return current != nullptr;
    }

    bool acquireFrame(uint64_t emuTimeUs, video_input_frame_t *out, void **refOut) override
    {
        QMutexLocker lock(&mutex);
        if (!current)
            return false;

        if (animated && !finished) {
            if (!hasTimeBase || emuTimeUs < lastEmuTimeUs) {
                /* First call, or the guest rewrote the TSC: restart the clock. */
                hasTimeBase   = true;
                lastEmuTimeUs = emuTimeUs;
            } else {
                accumulatedUs += emuTimeUs - lastEmuTimeUs;
                lastEmuTimeUs  = emuTimeUs;
            }

            /* At most one frame per call: the worker decodes one frame ahead. If it
             * has not caught up, keep the elapsed time and show the frame later. */
            if (accumulatedUs >= currentDelayUs) {
                if (next) {
                    accumulatedUs -= currentDelayUs;
                    current        = std::move(next);
                    currentDelayUs = nextDelayUs;
                    wake.wakeOne();
                    /* Drop backlog after a long stall instead of fast-forwarding. */
                    if (accumulatedUs > currentDelayUs)
                        accumulatedUs = currentDelayUs;
                } else if (workerDone) {
                    finished = true;
                }
            }
        }

        return fillFrameOut(current, out, refOut);
    }

protected:
    void run() override
    {
        while (!isInterruptionRequested()) {
            {
                QMutexLocker lock(&mutex);
                while (next && !isInterruptionRequested())
                    wake.wait(&mutex);
            }
            if (isInterruptionRequested())
                break;

            uint64_t delayUs = 0;
            QImage   image   = readNext(delayUs);
            if (image.isNull()) {
                QMutexLocker lock(&mutex);
                workerDone = true;
                break;
            }
            /* Scale and convert outside the lock; this is the expensive part. */
            std::shared_ptr<SharedFrame> frame = makeFrame(image, 0);

            QMutexLocker lock(&mutex);
            frame->sequence = ++sequence;
            next            = std::move(frame);
            nextDelayUs     = delayUs;
        }
    }

private:
    static uint64_t delayUsFromReader(const QImageReader &r)
    {
        const int ms = r.nextImageDelay();
        return static_cast<uint64_t>(ms > 0 ? ms : 100) * 1000ULL;
    }

    std::shared_ptr<SharedFrame> makeFrame(const QImage &img, uint64_t seq) const
    {
        auto f      = std::make_shared<SharedFrame>();
        f->width    = VIDEO_INPUT_WIDTH;
        f->height   = is50Hz ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;
        f->stride   = VIDEO_INPUT_WIDTH * 2u;
        f->standard = standard;
        f->sequence = seq;
        f->uyvy     = qt_video_input_image_to_uyvy(img, is50Hz);
        return f;
    }

    /* Worker thread only. Returns a null image at the end of the animation. */
    QImage readNext(uint64_t &delayUs)
    {
        if (!reader)
            return {};
        QImage next = reader->read();
        if (next.isNull()) {
            if (!infiniteLoop) {
                if (loopsRemaining <= 0) {
                    reader.reset();
                    return {};
                }
                --loopsRemaining;
            }
            reader = std::make_unique<QImageReader>(path);
            reader->setAutoTransform(true);
            next = reader->read();
            if (next.isNull()) {
                reader.reset();
                return {};
            }
        }
        delayUs = delayUsFromReader(*reader);
        return next;
    }

    const QString                path;
    const video_input_standard_t standard;
    const bool                   is50Hz;
    bool                         animated = false;

    /* Worker-owned after open(). */
    std::unique_ptr<QImageReader> reader;
    bool                          infiniteLoop   = false;
    int                           loopsRemaining = 0;

    /* Guarded by mutex. */
    QMutex                       mutex;
    QWaitCondition               wake;
    std::shared_ptr<SharedFrame> current, next;
    uint64_t                     currentDelayUs = 100000ULL;
    uint64_t                     nextDelayUs    = 100000ULL;
    uint64_t                     sequence       = 0;
    bool                         workerDone     = false;
    bool                         finished       = false;
    bool                         hasTimeBase    = false;
    uint64_t                     lastEmuTimeUs  = 0;
    uint64_t                     accumulatedUs  = 0;
};

QStringList
ffmpegInputArgs(const QString &input, bool network)
{
    const QString protocols = network ? QStringLiteral("http,https,tcp,tls,udp,rtp,rtmp,rtmps,srt,crypto")
                                      : QStringLiteral("file,crypto,data");
    QStringList   args{ QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"),
                      QStringLiteral("-loglevel"), QStringLiteral("error"),
                      QStringLiteral("-protocol_whitelist"), protocols };
    if (network)
        args << QStringLiteral("-rw_timeout") << QStringLiteral("3000000");
    else
        args << QStringLiteral("-stream_loop") << QStringLiteral("-1");
    args << QStringLiteral("-i") << input;
    return args;
}

/* One FFmpeg process writing raw data to its stdout, read on demand by the
 * thread that owns it. */
class FfmpegPipe {
public:
    ~FfmpegPipe()
    {
        stop();
    }

    bool start(const QString &executable, const QStringList &args, const QThread *owner)
    {
        thread = owner;
#ifdef Q_OS_WIN
        // Qt's Windows pipe reader buffers stdout even while the guest is paused.
        // Read only on demand from a bounded pipe to apply backpressure to FFmpeg.
        const QString name      = QStringLiteral("\\\\.\\pipe\\86Box-video-") + QUuid::createUuid().toString();
        const auto   *path      = reinterpret_cast<LPCWSTR>(name.utf16());
        HANDLE        readHandle = CreateNamedPipeW(path, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED |
                                                          FILE_FLAG_FIRST_PIPE_INSTANCE,
                                                    PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 64 * 1024, 0, nullptr);
        if (readHandle == INVALID_HANDLE_VALUE) {
            qWarning("Video input: could not create the FFmpeg output pipe");
            return false;
        }
        pipeRead.reset(readHandle);
        SECURITY_ATTRIBUTES attributes{ sizeof(attributes), nullptr, TRUE };
        HANDLE              writeHandle = CreateFileW(path, GENERIC_WRITE, 0, &attributes, OPEN_EXISTING, 0, nullptr);
        if (writeHandle == INVALID_HANDLE_VALUE) {
            qWarning("Video input: could not open the FFmpeg output pipe");
            return false;
        }
        PipeHandle pipeWrite(writeHandle, CloseHandle);
        readEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!readEvent) {
            qWarning("Video input: could not create the FFmpeg pipe event");
            return false;
        }
#endif
        process = std::make_unique<QProcess>();
        process->setStandardInputFile(QProcess::nullDevice());
        process->setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
        process->setStandardOutputFile(QProcess::nullDevice());
        process->setCreateProcessArgumentsModifier([writeHandle](QProcess::CreateProcessArguments *a) {
            a->flags |= CREATE_NO_WINDOW;
            a->startupInfo->hStdOutput = writeHandle;
        });
#endif
        process->start(executable, args, QIODevice::ReadOnly);
        while (process->state() == QProcess::Starting && !thread->isInterruptionRequested())
            process->waitForStarted(50);
        if (process->error() == QProcess::FailedToStart) {
            qWarning("Video input: could not start FFmpeg");
            return false;
        }
        return true;
    }

    /* Returns the number of bytes read; 0 once FFmpeg has finished or the
     * owning thread is asked to stop. */
    qint64 read(char *buffer, qint64 length)
    {
        if (!process)
            return 0;
#ifdef Q_OS_WIN
        const DWORD count = readPipe(buffer, static_cast<DWORD>(length));
        if (!count)
            process->waitForFinished(0);
        return count;
#else
        while (!thread->isInterruptionRequested()) {
            const qint64 count = process->read(buffer, length);
            if (count > 0)
                return count;
            if (count < 0 || process->state() == QProcess::NotRunning)
                return 0;
            process->waitForReadyRead(50);
        }
        return 0;
#endif
    }

    void stop()
    {
        if (process && process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished();
        }
        process.reset();
#ifdef Q_OS_WIN
        pipeRead.reset();
        readEvent.reset();
#endif
    }

private:
#ifdef Q_OS_WIN
    DWORD readPipe(char *buffer, DWORD length)
    {
        OVERLAPPED operation{};
        operation.hEvent = readEvent.get();
        DWORD count      = 0;
        if (!ReadFile(pipeRead.get(), buffer, length, nullptr, &operation)) {
            if (GetLastError() != ERROR_IO_PENDING)
                return 0;
            DWORD result;
            do {
                result = WaitForSingleObject(readEvent.get(), 50);
            } while (result == WAIT_TIMEOUT && !thread->isInterruptionRequested());
            if (result != WAIT_OBJECT_0) {
                // Keep the request and its buffer alive until cancellation completes.
                CancelIoEx(pipeRead.get(), &operation);
                GetOverlappedResult(pipeRead.get(), &operation, &count, TRUE);
                return 0;
            }
        }
        return GetOverlappedResult(pipeRead.get(), &operation, &count, FALSE) ? count : 0;
    }

    PipeHandle pipeRead{ nullptr, CloseHandle };
    PipeHandle readEvent{ nullptr, CloseHandle };
#endif
    std::unique_ptr<QProcess> process;
    const QThread            *thread = nullptr;
};

/* The source's first audio track as 48 kHz stereo 16-bit PCM, from a second
 * FFmpeg process. Started on the first read, so sources nobody listens to
 * cost nothing. A local file is held back by the buffer (it is consumed in
 * emulated time); a network stream drops its oldest audio instead. */
class FfmpegAudio final : public QThread {
public:
    FfmpegAudio(QString executable, QString input, bool network)
        : executable(std::move(executable)), input(std::move(input)), network(network)
    {
    }

    ~FfmpegAudio() override
    {
        requestInterruption();
        {
            QMutexLocker lock(&mutex);
            space.wakeAll();
        }
        wait();
    }

    size_t read(int16_t *out, size_t frames)
    {
        if (!isRunning() && !isFinished())
            start(QThread::LowPriority);
        QMutexLocker lock(&mutex);
        const size_t got = std::min(frames, ring.size() / 2u);
        for (size_t i = 0; i < got * 2u; ++i) {
            out[i] = ring.front();
            ring.pop_front();
        }
        if (got)
            space.wakeAll();
        return got;
    }

    /* Frames decoded and not yet read. */
    size_t buffered()
    {
        QMutexLocker lock(&mutex);
        return ring.size() / 2u;
    }

    /* Drops up to `frames` buffered frames (to catch up with the video). */
    size_t skip(size_t frames)
    {
        QMutexLocker lock(&mutex);
        const size_t n = std::min(frames, ring.size() / 2u);
        ring.erase(ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(n * 2u));
        if (n)
            space.wakeAll();
        return n;
    }

protected:
    void run() override
    {
        QStringList args = ffmpegInputArgs(input, network);
        args << QStringLiteral("-map") << QStringLiteral("0:a:0") << QStringLiteral("-vn") << QStringLiteral("-sn")
             << QStringLiteral("-dn") << QStringLiteral("-ac") << QStringLiteral("2") << QStringLiteral("-ar")
             << QString::number(VIDEO_INPUT_AUDIO_RATE) << QStringLiteral("-f") << QStringLiteral("s16le")
             << QStringLiteral("pipe:1");

        do {
            FfmpegPipe pipe;
            if (!pipe.start(executable, args, this))
                return;
            char   chunk[4096];
            qint64 held     = 0; /* bytes of a split sample kept from the last read */
            bool   received = false;
            while (!isInterruptionRequested()) {
                const qint64 count = pipe.read(chunk + held, static_cast<qint64>(sizeof(chunk)) - held);
                if (!count)
                    break;
                received          = true;
                const qint64 have = held + count;
                const qint64 used = have & ~qint64(3);
                QMutexLocker lock(&mutex);
                for (qint64 i = 0; i < used; i += 2) {
                    if (ring.size() >= kCapacity) {
                        if (network) {
                            ring.pop_front();
                        } else {
                            while (ring.size() >= kCapacity && !isInterruptionRequested())
                                space.wait(&mutex, 50);
                            if (isInterruptionRequested())
                                break;
                        }
                    }
                    int16_t sample;
                    memcpy(&sample, chunk + i, sizeof(sample));
                    ring.push_back(sample);
                }
                held = have - used;
                memmove(chunk, chunk + used, static_cast<size_t>(held));
            }
            pipe.stop();
            if (!received)
                return; /* no audio track (or FFmpeg failed): stay silent */
            if (network) {
                QMutexLocker lock(&mutex);
                if (!isInterruptionRequested())
                    space.wait(&mutex, 1000);
            }
        } while (network && !isInterruptionRequested());
    }

private:
    /* One second of stereo samples. */
    static constexpr size_t kCapacity = VIDEO_INPUT_AUDIO_RATE * 2u;

    QString             executable, input;
    bool                network;
    QMutex              mutex;
    QWaitCondition      space;
    std::deque<int16_t> ring;
};

class FfmpegSource final : public QThread, public HostSource {
public:
    FfmpegSource(QString executable, QString input, bool network, video_input_standard_t standard)
        : executable(executable), input(input), network(network), standard(standard),
          is50Hz(video_input_standard_is_50hz(standard)), audio(executable, input, network)
    {
    }

    ~FfmpegSource() override
    {
        stop();
    }

    void stop()
    {
        requestInterruption();
        {
            QMutexLocker lock(&mutex);
            paused = false;
            wake.wakeAll();
        }
        wait();
    }

    void setPaused(bool p) override
    {
        QMutexLocker lock(&mutex);
        paused = p;
        if (!paused)
            wake.wakeAll();
    }

    bool hasSignal() override
    {
        QMutexLocker lock(&mutex);
        const auto   now = Clock::now();
        return (pending && (!network || fresh(pendingAt, now))) ||
               (current && (!network || fresh(currentAt, now)));
    }

    bool acquireFrame(uint64_t emuTimeUs, video_input_frame_t *out, void **refOut) override
    {
        QMutexLocker lock(&mutex);
        if (network) {
            /* A live stream shows what has arrived last. */
            if (pending) {
                current   = std::move(pending);
                currentAt = pendingAt;
                wake.wakeOne();
            }
            if (current && !fresh(currentAt, Clock::now()))
                current.reset();
        } else {
            /* A file plays on the emulated clock: show the newest decoded
             * frame that is due. One that is not due yet waits. */
            tick(emuTimeUs);
            if (pending && (pending->sequence <= dueSequence)) {
                current   = std::move(pending);
                currentAt = pendingAt;
                wake.wakeOne();
            }
        }
        return fillFrameOut(current, out, refOut);
    }

    size_t readAudio(int16_t *buf, size_t frames) override
    {
        if (network) {
            /* A live stream's audio comes in real time. Keep a little of it
             * against network jitter, not the whole second the buffer holds. */
            const size_t have = audio.buffered();
            if (have > kStreamAudioMax)
                audio.skip(have - kStreamAudioTarget);
            return audio.read(buf, frames);
        }

        /* A file's audio plays on the same emulated clock as its pictures,
         * whoever reads it and however much at a time: drop what is late, and
         * hold back (the readers get silence) what would run ahead. */
        uint64_t due;
        {
            QMutexLocker lock(&mutex);
            tick(video_input_get_emu_time_us());
            due = mediaUs * VIDEO_INPUT_AUDIO_RATE / 1000000u;
        }
        if ((audioFrames + kAudioSlack) < due)
            audioFrames += audio.skip(static_cast<size_t>(due - audioFrames));
        const uint64_t limit = due + frames + kAudioSlack;
        if (audioFrames >= limit)
            return 0;
        const size_t got = audio.read(buf, std::min<size_t>(frames, static_cast<size_t>(limit - audioFrames)));
        audioFrames += got;
        return got;
    }

protected:
    void run() override
    {
        const uint32_t height    = is50Hz ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;
        const int      frameSize = static_cast<int>(VIDEO_INPUT_WIDTH * height * 2u);
        const QString  filter    = QStringLiteral(
            "fps=%1,scale=%2:%3:force_original_aspect_ratio=decrease:force_divisible_by=2"
            ":out_color_matrix=bt601:out_range=tv,pad=%2:%3:(ow-iw)/2:(oh-ih)/2,setsar=1")
                                      .arg(is50Hz ? QStringLiteral("25") : QStringLiteral("30000/1001"))
                                      .arg(VIDEO_INPUT_WIDTH)
                                      .arg(height);
        QStringList args = ffmpegInputArgs(input, network);
        args << QStringLiteral("-map") << QStringLiteral("0:v:0")
             << QStringLiteral("-an") << QStringLiteral("-sn") << QStringLiteral("-dn")
             << QStringLiteral("-vf") << filter << QStringLiteral("-pix_fmt") << QStringLiteral("uyvy422")
             << QStringLiteral("-threads:v") << QStringLiteral("1")
             << QStringLiteral("-f") << QStringLiteral("rawvideo") << QStringLiteral("pipe:1");

        do {
            FfmpegPipe pipe;
            if (!pipe.start(executable, args, this))
                return;

            QByteArray buffer(frameSize, Qt::Uninitialized);
            int        filled   = 0;
            bool       received = false;
            while (!isInterruptionRequested()) {
                if (!network) {
                    QMutexLocker lock(&mutex);
                    while (paused && !isInterruptionRequested())
                        wake.wait(&mutex, 50);
                    if (isInterruptionRequested())
                        break;
                }
                const qint64 count = pipe.read(buffer.data() + filled, frameSize - filled);
                if (!count)
                    break;
                filled += static_cast<int>(count);
                if (filled != frameSize)
                    continue;

                auto decoded      = std::make_shared<SharedFrame>();
                decoded->uyvy     = std::move(buffer);
                decoded->width    = VIDEO_INPUT_WIDTH;
                decoded->height   = height;
                decoded->stride   = VIDEO_INPUT_WIDTH * 2u;
                decoded->standard = standard;
                decoded->sequence = ++sequence;

                {
                    QMutexLocker lock(&mutex);
                    /* A pending frame that is already overdue is replaced at
                     * once, so the decoder catches up with the clock. */
                    while (!network && ((pending && (pending->sequence >= dueSequence)) || paused) &&
                           !isInterruptionRequested())
                        wake.wait(&mutex, 50);
                    if (isInterruptionRequested())
                        break;
                    pending   = std::move(decoded);
                    pendingAt = Clock::now();
                }
                received = true;
                buffer   = QByteArray(frameSize, Qt::Uninitialized);
                filled   = 0;
            }
            pipe.stop();
            if (!received && !isInterruptionRequested())
                qWarning("Video input: FFmpeg returned no usable video frames");
            if (network) {
                QMutexLocker lock(&mutex);
                if (!isInterruptionRequested())
                    wake.wait(&mutex, 1000);
            }
        } while (network && !isInterruptionRequested());
    }

private:
    static bool fresh(Clock::time_point frameAt, Clock::time_point now)
    {
        return now - frameAt <= std::chrono::milliseconds(1500);
    }

    /* Audio may be this far off the clock before it is corrected. */
    static constexpr uint64_t kAudioSlack = VIDEO_INPUT_AUDIO_RATE / 25u; /* 40 ms */
    /* A stream's audio buffer is cut back to the target past the maximum. */
    static constexpr size_t kStreamAudioMax    = VIDEO_INPUT_AUDIO_RATE * 3u / 10u; /* 300 ms */
    static constexpr size_t kStreamAudioTarget = VIDEO_INPUT_AUDIO_RATE / 10u;      /* 100 ms */
    /* The most emulated time one step adds to the clock, so a rewritten TSC
     * cannot send the file hours ahead. */
    static constexpr uint64_t kMaxStepUs = 1000000u;

    /* Advances the file's clock (mediaUs) to emuTimeUs and wakes the decoder
     * when a later frame falls due. Called with the mutex held. */
    void tick(uint64_t emuTimeUs)
    {
        if (!hasTimeBase || (emuTimeUs < lastEmuTimeUs)) {
            /* First call, or the guest rewrote the TSC: keep the clock where it is. */
            hasTimeBase   = true;
            lastEmuTimeUs = emuTimeUs;
            return;
        }
        mediaUs += std::min(emuTimeUs - lastEmuTimeUs, kMaxStepUs);
        lastEmuTimeUs = emuTimeUs;

        /* Frame n (from 1) is shown from (n - 1) frame periods on. */
        const uint64_t due = (is50Hz ? (mediaUs * 25u / 1000000u) : (mediaUs * 30000u / 1001000000u)) + 1u;
        if (due != dueSequence) {
            dueSequence = due;
            wake.wakeOne();
        }
    }

    QString                      executable, input;
    bool                         network;
    const video_input_standard_t standard;
    const bool                   is50Hz;
    bool                         paused = false;
    uint64_t                     sequence = 0;
    bool                         hasTimeBase   = false;
    uint64_t                     lastEmuTimeUs = 0;
    uint64_t                     mediaUs       = 0; /* the file's clock: emulated time it has played */
    uint64_t                     dueSequence   = 1; /* the frame due on that clock */
    uint64_t                     audioFrames   = 0; /* audio frames handed out or skipped */
    QMutex                       mutex;
    QWaitCondition               wake;
    std::shared_ptr<SharedFrame> pending, current;
    Clock::time_point            pendingAt{}, currentAt{};
    FfmpegAudio                  audio;
};

bool
validateHostConfig(const video_input_config_t *cfg, char *errBuf, size_t errSize)
{
    if (!cfg || cfg->mode == VIDEO_INPUT_OFF)
        return true;

    if (cfg->mode == VIDEO_INPUT_IMAGE) {
        const QString path = QString::fromUtf8(cfg->image_path ? cfg->image_path : "");
        if (path.isEmpty()) {
            writeErr(errBuf, errSize, QObject::tr("Select an image file."));
            return false;
        }
        const QFileInfo fi(path);
        if (!fi.isFile()) {
            writeErr(errBuf, errSize, QObject::tr("Image file was not found."));
            return false;
        }
        QImageReader reader(fi.absoluteFilePath());
        reader.setAutoTransform(true);
        if (!reader.canRead() || reader.read().isNull()) {
            writeErr(errBuf, errSize,
                     QObject::tr("Cannot decode image: %1").arg(reader.errorString()));
            return false;
        }
        return true;
    }

    if (cfg->mode == VIDEO_INPUT_FILE || cfg->mode == VIDEO_INPUT_STREAM) {
        if (resolveFfmpegExecutable(cfg->ffmpeg_path).isEmpty()) {
            writeErr(errBuf, errSize, QObject::tr("FFmpeg executable was not found. Set its path in Preferences under Emulator."));
            return false;
        }
        if (cfg->mode == VIDEO_INPUT_STREAM) {
            const QString raw = QString::fromUtf8(cfg->stream_url ? cfg->stream_url : "").trimmed();
            const QUrl    url(raw, QUrl::StrictMode);
            const QStringList schemes{ QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("tcp"),
                                       QStringLiteral("udp"), QStringLiteral("rtsp"), QStringLiteral("rtmp"),
                                       QStringLiteral("rtmps"), QStringLiteral("srt") };
            if (raw.isEmpty() || !url.isValid() || url.host().isEmpty() || !schemes.contains(url.scheme())) {
                writeErr(errBuf, errSize, QObject::tr("Enter a valid stream URL."));
                return false;
            }
            return true;
        }
        const QString path = QString::fromUtf8(cfg->file_path ? cfg->file_path : "");
        if (path.isEmpty() || !QFileInfo(path).isFile()) {
            writeErr(errBuf, errSize, QObject::tr("Video file was not found."));
            return false;
        }
        return true;
    }

    writeErr(errBuf, errSize, QObject::tr("Unsupported video input mode."));
    return false;
}

void *
openHostSource(const video_input_config_t *cfg, char *errBuf, size_t errSize)
{
    if (!cfg || cfg->mode == VIDEO_INPUT_OFF)
        return nullptr;

    const auto standard = static_cast<video_input_standard_t>(cfg->standard);

    if (cfg->mode == VIDEO_INPUT_IMAGE) {
        const QString path = QString::fromUtf8(cfg->image_path ? cfg->image_path : "");
        const QFileInfo fi(path);
        if (path.isEmpty() || !fi.isFile()) {
            writeErr(errBuf, errSize, QObject::tr("Image file was not found."));
            return nullptr;
        }
        auto src = std::make_unique<ImageSource>(fi.absoluteFilePath(), standard);
        if (!src->open(errBuf, errSize))
            return nullptr;
        return static_cast<HostSource *>(src.release());
    }

    if (cfg->mode == VIDEO_INPUT_FILE || cfg->mode == VIDEO_INPUT_STREAM) {
        const QString exe = resolveFfmpegExecutable(cfg->ffmpeg_path);
        if (exe.isEmpty()) {
            writeErr(errBuf, errSize, QObject::tr("FFmpeg executable was not found. Set its path in Preferences under Emulator."));
            return nullptr;
        }
        const bool network = (cfg->mode == VIDEO_INPUT_STREAM);
        QString    input;
        if (network) {
            input = QString::fromUtf8(cfg->stream_url ? cfg->stream_url : "").trimmed();
            const QUrl        url(input, QUrl::StrictMode);
            const QStringList schemes{ QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("tcp"),
                                       QStringLiteral("udp"), QStringLiteral("rtsp"), QStringLiteral("rtmp"),
                                       QStringLiteral("rtmps"), QStringLiteral("srt") };
            if (!url.isValid() || url.host().isEmpty() || !schemes.contains(url.scheme())) {
                writeErr(errBuf, errSize, QStringLiteral("Invalid network stream URL."));
                return nullptr;
            }
        } else {
            const QFileInfo fi(QString::fromUtf8(cfg->file_path ? cfg->file_path : ""));
            if (!fi.isFile()) {
                writeErr(errBuf, errSize, QStringLiteral("Local video file was not found."));
                return nullptr;
            }
            input = fi.absoluteFilePath();
        }
        auto *src = new FfmpegSource(exe, input, network, standard);
        src->start();
        return static_cast<HostSource *>(src);
    }

    return nullptr;
}

void
closeHostSource(void *ctx)
{
    delete static_cast<HostSource *>(ctx);
}

void
setHostSourcePaused(void *ctx, bool paused)
{
    if (ctx)
        static_cast<HostSource *>(ctx)->setPaused(paused);
}

bool
hostSourceHasSignal(void *ctx)
{
    return ctx ? static_cast<HostSource *>(ctx)->hasSignal() : false;
}

bool
hostSourceAcquireFrame(void *ctx, uint64_t emuTimeUs,
                       video_input_frame_t *frameOut, void **refOut)
{
    if (!ctx || !frameOut || !refOut)
        return false;
    return static_cast<HostSource *>(ctx)->acquireFrame(emuTimeUs, frameOut, refOut);
}

void
hostSourceReleaseFrame(void * /*ctx*/, void *ref)
{
    delete static_cast<FrameRef *>(ref);
}

size_t
hostSourceReadAudio(void *ctx, int16_t *buf, size_t frames)
{
    return ctx ? static_cast<HostSource *>(ctx)->readAudio(buf, frames) : 0;
}

const video_input_host_ops_t kQtVideoInputOps = {
    openHostSource,
    closeHostSource,
    setHostSourcePaused,
    hostSourceHasSignal,
    hostSourceAcquireFrame,
    hostSourceReleaseFrame,
    validateHostConfig,
    hostSourceReadAudio,
};

} // namespace

QStringList
qt_video_input_supported_image_extensions()
{
    QStringList       exts;
    const QList<QByteArray> formats = QImageReader::supportedImageFormats();
    for (const QByteArray &fmt : formats)
        exts.append(QString::fromLatin1(fmt).toLower());
    exts.removeDuplicates();
    return exts;
}

QByteArray
qt_video_input_image_to_uyvy(const QImage &image, bool pal)
{
    const int dstW = static_cast<int>(VIDEO_INPUT_WIDTH);
    const int dstH = static_cast<int>(pal ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT);

    QImage canvas(dstW, dstH, QImage::Format_RGB888);
    canvas.fill(Qt::black);

    if (!image.isNull()) {
        QImage scaled = (image.width() == dstW && image.height() == dstH)
                            ? image
                            : image.scaled(dstW, dstH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        const int ox = (dstW - scaled.width()) / 2;
        const int oy = (dstH - scaled.height()) / 2;
        QPainter  painter(&canvas);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.drawImage(ox, oy, scaled);
    }

    QByteArray uyvy(dstW * dstH * 2, Qt::Uninitialized);
    auto      *out = reinterpret_cast<uint8_t *>(uyvy.data());

    for (int y = 0; y < dstH; ++y) {
        const uint8_t *rgb = canvas.constScanLine(y);
        uint8_t       *dst = out + y * dstW * 2;
        for (int x = 0; x < dstW; x += 2) {
            const int r0 = rgb[0], g0 = rgb[1], b0 = rgb[2];
            const int r1 = rgb[3], g1 = rgb[4], b1 = rgb[5];
            rgb += 6;

            const int rm = (r0 + r1 + 1) >> 1;
            const int gm = (g0 + g1 + 1) >> 1;
            const int bm = (b0 + b1 + 1) >> 1;

            const int y0 = ((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8) + 16;
            const int y1 = ((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8) + 16;
            const int cb = ((-38 * rm - 74 * gm + 112 * bm + 128) >> 8) + 128;
            const int cr = ((112 * rm - 94 * gm - 18 * bm + 128) >> 8) + 128;

            dst[0] = clampU8(cb, 16, 240);
            dst[1] = clampU8(y0, 16, 235);
            dst[2] = clampU8(cr, 16, 240);
            dst[3] = clampU8(y1, 16, 235);
            dst += 4;
        }
    }

    return uyvy;
}

const video_input_host_ops_t *
qt_video_input_host_ops()
{
    return &kQtVideoInputOps;
}

/* FM radio programmes from files and network streams: the audio half of the
 * FFmpeg backend. Decoding starts on the first read. */
static void *
qtFmRadioOpen(int source, const char *path)
{
    if (!path || !*path)
        return nullptr;
    const QString executable = resolveFfmpegExecutable(video_input_ffmpeg);
    if (executable.isEmpty())
        return nullptr;
    return new FfmpegAudio(executable, QString::fromUtf8(path), source == FM_RADIO_SOURCE_STREAM);
}

static void
qtFmRadioClose(void *ctx)
{
    delete static_cast<FfmpegAudio *>(ctx);
}

static size_t
qtFmRadioRead(void *ctx, int16_t *buf, size_t frames)
{
    return static_cast<FfmpegAudio *>(ctx)->read(buf, frames);
}

static const fm_radio_host_ops_t kQtFmRadioOps = {
    qtFmRadioOpen,
    qtFmRadioClose,
    qtFmRadioRead
};

void
qt_video_input_init()
{
    video_input_set_host_ops(&kQtVideoInputOps);
    fm_radio_set_host_ops(&kQtFmRadioOps);
}

void
qt_video_input_shutdown()
{
    video_input_shutdown();
    video_input_set_host_ops(nullptr);
    fm_radio_close();
    fm_radio_set_host_ops(nullptr);
}
