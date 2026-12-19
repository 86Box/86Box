/* SPDX-License-Identifier: GPL-2.0-or-later
 * Qt host video input backends: FFmpeg (local video / network stream) and QImageReader (still / animated images).
 */
#include "qt_video_input.hpp"
#include "qt_video_input_graph.hpp"

#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QRegularExpression>
#include <QFile>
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
#include <QUuid>
#include <QWaitCondition>
#ifdef Q_OS_WIN
#    include <qt_windows.h>
#else
#    include <cerrno>
#    include <fcntl.h>
#    include <poll.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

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
    virtual bool peekFrame(video_input_frame_t *out, void **refOut) = 0;
    virtual bool acquireFrame(uint64_t emuTimeUs, video_input_frame_t *out, void **refOut) = 0;
    virtual size_t readAudio(int16_t * /*buf*/, size_t /*frames*/, uint64_t /*first*/)
    {
        return 0;
    }
    virtual uint64_t audioClock(uint64_t /*emuTimeUs*/)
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
    return qt_video_input_ffmpeg_executable(QString::fromUtf8(ffmpegPath));
}

QStringList
captureInputArgs(int mode, QString input, QString *error)
{
    QString format;
    if (mode == VIDEO_INPUT_SCREEN) {
#ifdef Q_OS_WIN
        format = QStringLiteral("gdigrab");
        if (input.isEmpty())
            input = QStringLiteral("desktop");
#elif defined(Q_OS_MACOS)
        format = QStringLiteral("avfoundation");
        if (!input.isEmpty())
            input += QStringLiteral(":none");
#else
        format = QStringLiteral("x11grab");
        if (input.isEmpty())
            input = qEnvironmentVariable("DISPLAY");
#endif
    } else {
#ifdef Q_OS_WIN
        format = QStringLiteral("dshow");
        if (!input.isEmpty())
            input.prepend(QStringLiteral("video="));
#elif defined(Q_OS_MACOS)
        format = QStringLiteral("avfoundation");
        if (!input.isEmpty())
            input += QStringLiteral(":none");
#else
        format = QStringLiteral("video4linux2");
        if (input.isEmpty())
            input = QStringLiteral("/dev/video0");
        if (!input.startsWith(QStringLiteral("/dev/video")))
            input.clear();
#endif
    }
    if (input.isEmpty()) {
        *error = QObject::tr("Enter the capture device or display name.");
        return {};
    }
    return { QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"),
             QStringLiteral("-loglevel"), QStringLiteral("error"), QStringLiteral("-f"), format,
             QStringLiteral("-framerate"), QStringLiteral("30"), QStringLiteral("-i"), input };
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
    ImageSource(QString path, video_input_standard_t standard, int aspect)
        : path(std::move(path)), standard(standard), is50Hz(video_input_standard_is_50hz(standard)), aspect(aspect)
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

    bool peekFrame(video_input_frame_t *out, void **refOut) override
    {
        QMutexLocker lock(&mutex);
        return fillFrameOut(current, out, refOut);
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
        f->uyvy     = qt_video_input_image_to_uyvy(img, is50Hz, aspect);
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
    const int                    aspect;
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

/* seekSeconds > 0 starts a local file there, without looping: FFmpeg would
 * decode its way to that place again on every loop. inputOptions go before
 * -i. */
QStringList
ffmpegInputArgs(const QString &input, bool network, double seekSeconds = 0.0, const QStringList &inputOptions = {})
{
    const QString protocols = network ? QStringLiteral("http,https,tcp,tls,udp,rtp,rtmp,rtmps,srt,crypto")
                                      : QStringLiteral("file,crypto,data");
    QStringList   args{ QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"),
                      QStringLiteral("-loglevel"), QStringLiteral("error"),
                      QStringLiteral("-protocol_whitelist"), protocols };
    if (network) {
        // Buffered network sources can deliver media faster than its playback rate.
        args << QStringLiteral("-re") << QStringLiteral("-rw_timeout") << QStringLiteral("3000000");
    } else if (seekSeconds > 0.0)
        args << QStringLiteral("-ss") << QString::number(seekSeconds, 'f', 6);
    else
        args << QStringLiteral("-stream_loop") << QStringLiteral("-1");
    args << inputOptions << QStringLiteral("-i") << input;
    return args;
}

#ifdef Q_OS_WIN
/* One overlapped read from a pipe, given up when `thread` is asked to stop.
 * Returns the number of bytes read, 0 at the end of the data or on a stop. */
DWORD
readOverlapped(HANDLE pipe, HANDLE event, const QThread *thread, char *buffer, DWORD length)
{
    OVERLAPPED operation{};
    operation.hEvent = event;
    DWORD count      = 0;
    if (!ReadFile(pipe, buffer, length, nullptr, &operation)) {
        if (GetLastError() != ERROR_IO_PENDING)
            return 0;
        DWORD result;
        do {
            result = WaitForSingleObject(event, 50);
        } while (result == WAIT_TIMEOUT && !thread->isInterruptionRequested());
        if (result != WAIT_OBJECT_0) {
            // Keep the request and its buffer alive until cancellation completes.
            CancelIoEx(pipe, &operation);
            GetOverlappedResult(pipe, &operation, &count, TRUE);
            return 0;
        }
    }
    return GetOverlappedResult(pipe, &operation, &count, FALSE) ? count : 0;
}
#endif

/* One FFmpeg process writing raw data to its stdout and, optionally, to a
 * second output (a named pipe on Windows, a FIFO elsewhere). Each output is
 * read on demand: stdout by the thread that starts the process, the second
 * output by one other thread. */
class FfmpegPipe {
public:
    ~FfmpegPipe()
    {
        stop();
    }

    /* Creates the second output and returns the path to give FFmpeg as an
     * output file, or an empty string. Call before start(). */
    QString addOutput()
    {
#ifdef Q_OS_WIN
        const QString name = QStringLiteral("\\\\.\\pipe\\86Box-audio-") + QUuid::createUuid().toString();
        HANDLE        pipe = CreateNamedPipeW(reinterpret_cast<LPCWSTR>(name.utf16()),
                                              PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                              PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 64 * 1024, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE)
            return {};
        secondRead.reset(pipe);
        secondEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!secondEvent) {
            secondRead.reset();
            return {};
        }
        secondPath = name;
#else
        const QString name = QDir(QDir::tempPath()).filePath(QStringLiteral("86Box-audio-") +
                                                              QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QByteArray native = QFile::encodeName(name);
        if (mkfifo(native.constData(), 0600) != 0)
            return {};
        /* A reader that is already there lets FFmpeg open the FIFO at once. */
        secondFd = ::open(native.constData(), O_RDONLY | O_NONBLOCK);
        if (secondFd < 0) {
            ::unlink(native.constData());
            return {};
        }
        secondPath = name;
#endif
        return secondPath;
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

    /* Reads stdout. Returns the number of bytes read; 0 once FFmpeg has
     * finished or the owning thread is asked to stop. */
    qint64 read(char *buffer, qint64 length)
    {
        if (!process)
            return 0;
#ifdef Q_OS_WIN
        const DWORD count = readOverlapped(pipeRead.get(), readEvent.get(), thread, buffer, static_cast<DWORD>(length));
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

    /* Reads the second output, from the one thread `reader` that drains it.
     * Returns 0 at its end or once `reader` is asked to stop. If FFmpeg never
     * writes it, this waits for the stop. */
    qint64 readSecond(char *buffer, qint64 length, const QThread *reader)
    {
#ifdef Q_OS_WIN
        if (!secondRead)
            return 0;
        if (!secondConnected) {
            OVERLAPPED operation{};
            operation.hEvent = secondEvent.get();
            if (!ConnectNamedPipe(secondRead.get(), &operation)) {
                const DWORD error = GetLastError();
                if (error == ERROR_IO_PENDING) {
                    DWORD result;
                    do {
                        result = WaitForSingleObject(secondEvent.get(), 50);
                    } while (result == WAIT_TIMEOUT && !reader->isInterruptionRequested());
                    DWORD unused = 0;
                    if (result != WAIT_OBJECT_0) {
                        CancelIoEx(secondRead.get(), &operation);
                        GetOverlappedResult(secondRead.get(), &operation, &unused, TRUE);
                        return 0;
                    }
                    if (!GetOverlappedResult(secondRead.get(), &operation, &unused, FALSE))
                        return 0;
                } else if (error != ERROR_PIPE_CONNECTED) {
                    return 0;
                }
            }
            secondConnected = true;
        }
        return readOverlapped(secondRead.get(), secondEvent.get(), reader, buffer, static_cast<DWORD>(length));
#else
        if (secondFd < 0)
            return 0;
        while (!reader->isInterruptionRequested()) {
            const ssize_t count = ::read(secondFd, buffer, static_cast<size_t>(length));
            if (count > 0) {
                secondConnected = true;
                return count;
            }
            if (count < 0 && errno != EAGAIN && errno != EINTR)
                return 0;
            /* End of data, once a writer has been there; before that, an
             * empty FIFO with no writer yet. */
            if (count == 0 && secondConnected)
                return 0;
            pollfd fd{ secondFd, POLLIN, 0 };
            if ((::poll(&fd, 1, 50) > 0) && !(fd.revents & POLLIN))
                QThread::msleep(20); /* hung up with nothing to read */
        }
        return 0;
#endif
    }

    /* Stops FFmpeg; the outputs stay open until stop(), so a thread still
     * reading the second output sees its end instead of a closed handle. */
    void kill()
    {
        if (process && process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished();
        }
    }

    void stop()
    {
        kill();
        process.reset();
#ifdef Q_OS_WIN
        pipeRead.reset();
        readEvent.reset();
        secondRead.reset();
        secondEvent.reset();
#else
        if (secondFd >= 0) {
            ::close(secondFd);
            secondFd = -1;
        }
        if (!secondPath.isEmpty())
            ::unlink(QFile::encodeName(secondPath).constData());
#endif
        secondPath.clear();
        secondConnected = false;
    }

private:
#ifdef Q_OS_WIN
    PipeHandle pipeRead{ nullptr, CloseHandle };
    PipeHandle readEvent{ nullptr, CloseHandle };
    PipeHandle secondRead{ nullptr, CloseHandle };
    PipeHandle secondEvent{ nullptr, CloseHandle };
#else
    int secondFd = -1;
#endif
    QString                   secondPath;
    bool                      secondConnected = false;
    std::unique_ptr<QProcess> process;
    const QThread            *thread = nullptr;
};

/* Up to `seconds` of 48 kHz stereo 16-bit PCM. `position` counts the frames
 * that have left the front (read, skipped or dropped), so the front frame's
 * place in the programme is known even after drops. */
class AudioRing {
public:
    explicit AudioRing(size_t seconds)
        : capacity(VIDEO_INPUT_AUDIO_RATE * 2u * seconds)
    {
    }

    /* Appends whole frames. When full, either drops the oldest frames or
     * waits for room until `writer` is asked to stop. */
    void push(const int16_t *samples, size_t count, bool dropOldest, const QThread *writer)
    {
        QMutexLocker lock(&mutex);
        for (size_t i = 0; i < count; i += 2) {
            if (ring.size() >= capacity) {
                if (dropOldest) {
                    ring.erase(ring.begin(), ring.begin() + 2);
                    ++front;
                } else {
                    while (ring.size() >= capacity && !writer->isInterruptionRequested())
                        space.wait(&mutex, 50);
                    if (writer->isInterruptionRequested())
                        return;
                }
            }
            ring.push_back(samples[i]);
            ring.push_back(samples[i + 1]);
        }
    }

    size_t read(int16_t *out, size_t frames)
    {
        QMutexLocker lock(&mutex);
        const size_t got = std::min(frames, ring.size() / 2u);
        std::copy_n(ring.begin(), got * 2u, out);
        ring.erase(ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(got * 2u));
        front += got;
        if (got)
            space.wakeAll();
        return got;
    }

    /* Drops up to `frames` buffered frames; returns how many. */
    size_t skip(size_t frames)
    {
        QMutexLocker lock(&mutex);
        const size_t n = std::min(frames, ring.size() / 2u);
        ring.erase(ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(n * 2u));
        front += n;
        if (n)
            space.wakeAll();
        return n;
    }

    /* Frames decoded and not yet read. */
    size_t buffered()
    {
        QMutexLocker lock(&mutex);
        return ring.size() / 2u;
    }

    /* The programme frame at the front of the buffer. */
    uint64_t position()
    {
        QMutexLocker lock(&mutex);
        return front;
    }

    /* Empties the buffer; the next frame to come is programme frame `base`. */
    void clear(uint64_t base = 0)
    {
        QMutexLocker lock(&mutex);
        ring.clear();
        front = base;
        ++runs;
        space.wakeAll();
    }

    /* Makes the next frame to come programme frame `base`, keeping what is
     * buffered before it: pads with silence up to it, or drops the frames
     * past it. */
    void alignEnd(uint64_t base)
    {
        QMutexLocker   lock(&mutex);
        const uint64_t tail = front + ring.size() / 2u;
        if (base < front) {
            ring.clear();
            front = base;
            ++runs;
        } else if (base < tail)
            ring.erase(ring.end() - static_cast<std::ptrdiff_t>((tail - base) * 2u), ring.end());
        else
            ring.insert(ring.end(), static_cast<size_t>((base - tail) * 2u), int16_t(0));
        space.wakeAll();
    }

    /* Changes with every clear(). */
    uint64_t run()
    {
        QMutexLocker lock(&mutex);
        return runs;
    }

    void wakeAll()
    {
        QMutexLocker lock(&mutex);
        space.wakeAll();
    }

private:
    const size_t capacity; /* samples */

    QMutex              mutex;
    QWaitCondition      space;
    std::deque<int16_t> ring;
    uint64_t            front = 0;
    uint64_t            runs  = 0;
};

/* Reads an AudioRing at its rate give or take a nudge of at most 0.5 %, by
 * linear interpolation. The next frame it gives is programme frame
 * ring.position() - 1 + frac / 65536 (prev is the frame before the front). */
class NudgedReader {
public:
    /* Where the next frame comes from, in 16.16 programme frames. */
    int64_t place(AudioRing &ring)
    {
        sync(ring);
        return ((static_cast<int64_t>(ring.position()) - 1) << 16) + frac;
    }

    /* Starts again from the ring's front (prev is silence). */
    void restart(AudioRing &ring)
    {
        run     = ring.run();
        frac    = 0;
        prev[0] = prev[1] = 0;
    }

    /* Drops frames until programme frame `first` is the next one given.
     * Returns whether the ring had it. */
    bool seek(AudioRing &ring, uint64_t first)
    {
        sync(ring);
        const uint64_t front = ring.position();
        if (first > front)
            ring.skip(static_cast<size_t>(first - front));
        frac = 0;
        int16_t frame[2];
        if ((ring.position() != first) || (ring.read(frame, 1) != 1))
            return false;
        prev[0] = frame[0];
        prev[1] = frame[1];
        return true;
    }

    /* Fills `frames` frames, taking `fix` (16.16) source frames more than
     * that (fewer when negative; at most 0.5 %). Returns frames, or 0 if the
     * ring had none of the audio. */
    size_t read(AudioRing &ring, int16_t *out, size_t frames, int64_t fix)
    {
        sync(ring);
        const int64_t limit = (static_cast<int64_t>(frames) << 16) / 200;
        fix                 = std::clamp(fix, -limit, limit);
        const uint32_t step = static_cast<uint32_t>(65536 + fix / static_cast<int64_t>(frames));
        const size_t   need = static_cast<size_t>((static_cast<uint64_t>(frac) + static_cast<uint64_t>(step) * frames) >> 16);

        in.resize((need + 1) * 2);
        in[0]            = prev[0];
        in[1]            = prev[1];
        const size_t got = need ? ring.read(&in[2], need) : 0;
        std::fill(in.begin() + static_cast<std::ptrdiff_t>((got + 1) * 2), in.end(), int16_t(0));

        uint32_t pos = frac;
        for (size_t f = 0; f < frames; ++f) {
            pos += step;
            const size_t   idx = std::min<size_t>(pos >> 16, need);
            const uint32_t fr  = idx ? (pos & 0xffffu) : 0u;
            const int16_t *a   = &in[(idx ? idx - 1 : 0) * 2];
            const int16_t *b   = &in[idx * 2];
            for (int c = 0; c < 2; ++c)
                out[f * 2 + c] = static_cast<int16_t>(a[c] + ((static_cast<int64_t>(b[c] - a[c]) * fr) >> 16));
        }
        if (got < need) {
            /* ran dry: what is missing stays owed (the place falls behind) */
            frac    = 0;
            prev[0] = got ? in[got * 2] : 0;
            prev[1] = got ? in[got * 2 + 1] : 0;
        } else {
            frac    = pos - static_cast<uint32_t>(need << 16);
            prev[0] = in[need * 2];
            prev[1] = in[need * 2 + 1];
        }
        return got ? frames : 0;
    }

private:
    void sync(AudioRing &ring)
    {
        if (ring.run() != run)
            restart(ring);
    }

    uint64_t             run  = ~uint64_t(0);
    uint32_t             frac = 0;
    int16_t              prev[2]{};
    std::vector<int16_t> in;
};

/* Reads s16le stereo PCM from `readChunk` into `ring` until it returns 0.
 * Returns whether any audio arrived. */
template <typename ReadChunk>
bool
pumpAudio(AudioRing &ring, bool dropOldest, const QThread *thread, ReadChunk readChunk)
{
    char   chunk[4096];
    qint64 held     = 0; /* bytes of a split frame kept from the last read */
    bool   received = false;
    while (!thread->isInterruptionRequested()) {
        const qint64 count = readChunk(chunk + held, static_cast<qint64>(sizeof(chunk)) - held);
        if (!count)
            break;
        received          = true;
        const qint64 have = held + count;
        const qint64 used = have & ~qint64(3);
        int16_t      samples[sizeof(chunk) / 2];
        memcpy(samples, chunk, static_cast<size_t>(used));
        ring.push(samples, static_cast<size_t>(used / 2), dropOldest, thread);
        held = have - used;
        memmove(chunk, chunk + used, static_cast<size_t>(held));
    }
    return received;
}

QStringList
ffmpegAudioOutputArgs(const QString &output)
{
    return { QStringLiteral("-ac"), QStringLiteral("2"), QStringLiteral("-ar"), QString::number(VIDEO_INPUT_AUDIO_RATE),
             QStringLiteral("-f"), QStringLiteral("s16le"), output };
}

/* Puts the audio on its timestamps at 48 kHz from time 0: a hole is filled
 * with silence and an overlap is dropped once it passes 0.1 s. A local file
 * also stretches or squeezes its audio by at most 0.5 %, whatever its sample
 * rate, to close a smaller hole. A looping file needs that: FFmpeg moves each
 * loop on by the audio's end minus its earliest demuxed packet time, and in a
 * file whose first audio packet is encoder priming that an edit list drops
 * (AAC in MP4 starts 1024 samples before 0), every loop wrap leaves a hole
 * that long. Left to the 0.1 s rule, the holes add up over the wraps and come
 * out as one long silence (FFmpeg fftools/ffmpeg_demux.c seek_to_start;
 * libswresample swresample.c swr_next_pts). */
QString
ffmpegAudioFilter(bool network)
{
    return QStringLiteral("aresample=%1:async=1:first_pts=0%2")
        .arg(VIDEO_INPUT_AUDIO_RATE)
        .arg(network ? QString() : QStringLiteral(":max_soft_comp=0.005"));
}

/* An audio-only programme (the FM radio): the source's first audio track as
 * 48 kHz stereo 16-bit PCM. Started on the first read, so programmes nobody
 * listens to cost nothing. A local file is held back by the buffer (it is
 * consumed in emulated time); a network stream drops its oldest audio
 * instead. */
class FfmpegAudio final : public QThread {
public:
    FfmpegAudio(QString executable, QString input, bool network)
        : executable(std::move(executable)), input(std::move(input)), network(network)
    {
    }

    ~FfmpegAudio() override
    {
        requestInterruption();
        ring.wakeAll();
        wait();
    }

    size_t read(int16_t *out, size_t frames)
    {
        if (!isRunning() && !isFinished())
            start(QThread::LowPriority);
        return ring.read(out, frames);
    }

protected:
    void run() override
    {
        QStringList args = ffmpegInputArgs(input, network);
        args << QStringLiteral("-map") << QStringLiteral("0:a:0") << QStringLiteral("-vn") << QStringLiteral("-sn")
             << QStringLiteral("-dn") << ffmpegAudioOutputArgs(QStringLiteral("pipe:1"));

        do {
            FfmpegPipe pipe;
            if (!pipe.start(executable, args, this))
                return;
            const bool received = pumpAudio(ring, network, this,
                                            [&pipe](char *buf, qint64 len) { return pipe.read(buf, len); });
            pipe.stop();
            if (!received)
                return; /* no audio track (or FFmpeg failed): stay silent */
            for (int i = 0; network && (i < 20) && !isInterruptionRequested(); ++i)
                QThread::msleep(50);
        } while (network && !isInterruptionRequested());
    }

private:
    QString   executable, input;
    bool      network;
    AudioRing ring{ 1 };
};

/* A video file or stream. One FFmpeg process decodes both the first video
 * and the first audio track, so they share one timeline: raw video on
 * stdout, paced by the emulated clock, and 48 kHz audio on a second output
 * that is drained all the time (FFmpeg would stall the video if it filled).
 * Both outputs start at the programme's time 0, so frame n and audio frame s
 * are (n - 1) frame periods and s / 48000 s into it, on every loop. */
class FfmpegSource final : public QThread, public HostSource {
public:
    FfmpegSource(QString executable, QString input, bool network, video_input_standard_t standard, int aspect, QStringList captureArgs = {})
        : captureArgs(std::move(captureArgs)), executable(executable), input(input), network(network), standard(standard),
          is50Hz(video_input_standard_is_50hz(standard)), aspect(aspect)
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
        audio.wakeAll();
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
        /* A local file is on the air from the start, while FFmpeg is still
         * getting to its first frame (a tuner checks for a station right
         * after tuning to it); it is off only if FFmpeg gave up on it. */
        if (!network && !decoderDone)
            return true;
        const auto   now = Clock::now();
        return (pending && (!network || fresh(pendingAt, now))) ||
               (!queue.empty() && fresh(queue.back().second, now)) ||
               (current && (!network || fresh(currentAt, now)));
    }

    bool peekFrame(video_input_frame_t *out, void **refOut) override
    {
        QMutexLocker lock(&mutex);
        return fillFrameOut(current, out, refOut);
    }

    bool acquireFrame(uint64_t emuTimeUs, video_input_frame_t *out, void **refOut) override
    {
        QMutexLocker lock(&mutex);
        if (network) {
            /* A live stream's pictures follow its sound: the frames due at
             * the place the audio is being played from (one FFmpeg process
             * gives both from the stream's time 0). Without audio coming in,
             * what has arrived last. */
            const auto now = Clock::now();
            if ((now - Clock::time_point(Clock::duration(streamAudioAt.load()))) < std::chrono::milliseconds(1500)) {
                const uint64_t playUs = static_cast<uint64_t>(std::max<int64_t>(0, streamPlayFrame.load())) * 1000000u / VIDEO_INPUT_AUDIO_RATE;
                const uint64_t due    = sequenceAt(playUs + framePeriodUs() / 2u);
                while (!queue.empty() && (queue.front().first->sequence <= due)) {
                    current   = std::move(queue.front().first);
                    currentAt = queue.front().second;
                    queue.pop_front();
                }
            } else if (!queue.empty()) {
                current   = std::move(queue.back().first);
                currentAt = queue.back().second;
                queue.clear();
            }
            if (current && !fresh(currentAt, now))
                current.reset();
        } else {
            /* A file plays on the emulated clock: show the newest decoded
             * frame that is due by the middle of the frame period starting
             * now (a card fetches a new frame once a frame period, so this
             * is the fetch nearest the frame's time). Later ones wait. */
            tick(emuTimeUs);
            if (pending && (pending->sequence <= sequenceAt(mediaUs + framePeriodUs() / 2u))) {
                current   = std::move(pending);
                currentAt = pendingAt;
                wake.wakeOne();
            }
        }
        return fillFrameOut(current, out, refOut);
    }

    uint64_t audioClock(uint64_t emuTimeUs) override
    {
        QMutexLocker lock(&mutex);
        tick(emuTimeUs);
        return mediaUs * VIDEO_INPUT_AUDIO_RATE / 1000000u;
    }

    size_t readAudio(int16_t *buf, size_t frames, uint64_t first) override
    {
        if (!frames)
            return 0;
        if (network) {
            /* A live stream's audio comes in real time, in bursts (a stream
             * muxer groups its audio). Keep the lowest the buffer gets
             * between bursts near the target: nudge the rate, a little
             * slower when it ran dry, a little faster when it never got
             * near; cut back only when it held over a second throughout. */
            const size_t have = audio.buffered();
            if (have)
                streamAudioAt = Clock::now().time_since_epoch().count();
            streamLowest = std::min(streamLowest, have);
            streamWindow += frames;
            if (streamWindow >= kStreamWindow) {
                streamLow    = streamLowest;
                streamLowest = SIZE_MAX;
                streamWindow = 0;
                if (streamLow > kStreamAudioMax) {
                    audio.skip(streamLow - kStreamAudioTarget);
                    reader.restart(audio);
                    streamLow = kStreamAudioTarget;
                }
            }
            int64_t fix = 0;
            if (streamLow != SIZE_MAX) {
                if (streamLow > kStreamAudioTarget + kStreamAudioBand)
                    fix = static_cast<int64_t>(frames) << 16;
                else if (!streamLow)
                    fix = -(static_cast<int64_t>(frames) << 16);
            }
            streamPlayFrame = reader.place(audio) >> 16; /* heard from now on */
            return reader.read(audio, buf, frames, fix);
        }

        /* A file's audio plays on the same clock as its pictures: programme
         * frame `first` is what is asked for. Small errors are nudged out;
         * audio that is late is dropped, audio that is early waits behind
         * silence. */
        int64_t err = reader.place(audio) - (static_cast<int64_t>(first) << 16); /* > 0: early */
        if (err < -(static_cast<int64_t>(kAudioSlack) << 16)) {
            if (!reader.seek(audio, first)) {
                std::fill_n(buf, frames * 2, int16_t(0));
                return 0;
            }
            err = 0;
        }
        size_t silent = 0;
        if (err > (static_cast<int64_t>(kAudioSlack) << 16)) {
            silent = std::min<size_t>(frames, static_cast<size_t>(err >> 16));
            std::fill_n(buf, silent * 2, int16_t(0));
            if (silent == frames)
                return 0;
            err = 0;
        }
        return reader.read(audio, buf + silent * 2, frames - silent, -err) ? frames : 0;
    }

protected:
    void run() override
    {
        decode();
        QMutexLocker lock(&mutex);
        decoderDone = true;
    }

private:
    void decode()
    {
        const uint32_t height    = is50Hz ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;
        const int      frameSize = static_cast<int>(VIDEO_INPUT_WIDTH * height * 2u);
        /* The picture's area in the frame: all of it, or a 16:9 band
         * (3/4 of the 4:3 frame's height). Letterbox fits the source into
         * it keeping its aspect ratio; the stretch modes fill it. */
        const uint32_t picHeight = (aspect == VIDEO_INPUT_ASPECT_STRETCH_169) ? (height * 3u / 4u) & ~1u : height;
        const QString  fit       = (aspect == VIDEO_INPUT_ASPECT_LETTERBOX)
                                       ? QStringLiteral(":force_original_aspect_ratio=decrease:force_divisible_by=2")
                                       : QString();
        const QString  filter    = QStringLiteral(
            "fps=%1:start_time=0,scale=%2:%4%5"
            ":out_color_matrix=bt601:out_range=tv,pad=%2:%3:(ow-iw)/2:(oh-ih)/2,setsar=1")
                                      .arg(is50Hz ? QStringLiteral("25") : QStringLiteral("30000/1001"))
                                      .arg(VIDEO_INPUT_WIDTH)
                                      .arg(height)
                                      .arg(picHeight)
                                      .arg(fit);
        /* FFmpeg refuses an output with no streams, so a source without
         * audio is retried without the audio output. */
        bool withAudio = captureArgs.isEmpty();
        bool retry     = false;
        /* A file whose picture falls behind the clock (the decoder is slower
         * than emulation) starts again further on: from frame seekFrame,
         * headroomUs past the frame due, so it is ready when that is due. */
        bool     seekRestart = false;
        uint64_t seekFrame   = 0;
        int64_t  durationUs  = -1; /* -1: not looked up yet, 0: unknown */
        uint64_t headroomUs  = kHeadroomUs;
        const uint64_t lagFrames = is50Hz ? 25u : 30u; /* kLagUs */
        /* Split: while the decoder cannot keep up, the audio comes from a
         * process of its own (one process would hold it back with the
         * video), started at the same place; the video skips the frames
         * nothing refers to. Back to one process once the video has kept
         * up for kRejoinUs. */
        bool                     split = false, leaveSplit = false, fromStart = false;
        uint64_t                 keptUpFromUs = 0;
        std::unique_ptr<QThread> splitAudio;
        auto                     stopSplitAudio = [this, &splitAudio] {
            if (splitAudio) {
                splitAudio->requestInterruption();
                audio.wakeAll();
                splitAudio->wait();
                splitAudio.reset();
            }
        };

        do {
            FfmpegPipe     pipe;
            const uint64_t base    = seekFrame ? (seekFrame - 1) : 0; /* the frame before the first */
            const uint64_t startUs = frameStartUs(base + 1);
            /* After a seeked run reached the end of the file, the next starts
             * at the file's start, looping again. */
            const double seekSeconds = (seekFrame && !fromStart) ? static_cast<double>(startUs % static_cast<uint64_t>(durationUs)) / 1e6
                                                                 : 0.0;
            const bool   loops       = !(seekSeconds > 0.0);
            const bool leaving = leaveSplit;
            if (leaving) {
                stopSplitAudio();
                split      = false;
                leaveSplit = false;
            }
            const bool wasFromStart = fromStart;
            const bool enterSplit   = seekFrame && !split && !network && !leaving && !fromStart;
            fromStart               = false;
            QStringList args = !captureArgs.isEmpty() ? captureArgs : ffmpegInputArgs(input, network, seekSeconds,
                                               (split || enterSplit) ? QStringList{ QStringLiteral("-skip_frame:v"), QStringLiteral("noref") }
                                               : network ? QStringList{ QStringLiteral("-thread_type:v"), QStringLiteral("slice") }
                                                         : QStringList{});
            args << QStringLiteral("-map") << QStringLiteral("0:v:0")
                 << QStringLiteral("-vf") << filter << QStringLiteral("-pix_fmt") << QStringLiteral("uyvy422")
                 << QStringLiteral("-threads:v") << QStringLiteral("1")
                 << QStringLiteral("-f") << QStringLiteral("rawvideo") << QStringLiteral("pipe:1");
            const QString audioPath = (withAudio && !split && !enterSplit) ? pipe.addOutput() : QString();
            if (!audioPath.isEmpty()) {
                args << QStringLiteral("-y") << QStringLiteral("-map") << QStringLiteral("0:a:0?")
                     << QStringLiteral("-af") << ffmpegAudioFilter(network)
                     << ffmpegAudioOutputArgs(audioPath);
            }

            /* Each run starts both outputs at the programme's time 0, or, after
             * a seek, at the start of frame seekFrame (the clock runs on). */
            if (!split && (wasFromStart || leaving))
                audio.alignEnd(startUs * VIDEO_INPUT_AUDIO_RATE / 1000000u); /* keep the audio already ahead */
            else if (!split)
                audio.clear(startUs * VIDEO_INPUT_AUDIO_RATE / 1000000u);
            if (enterSplit) {
                split = true;
                QStringList audioArgs = ffmpegInputArgs(input, false, seekSeconds);
                audioArgs << QStringLiteral("-map") << QStringLiteral("0:a:0") << QStringLiteral("-vn") << QStringLiteral("-sn")
                          << QStringLiteral("-dn") << QStringLiteral("-af")
                          << ffmpegAudioFilter(false)
                          << ffmpegAudioOutputArgs(QStringLiteral("pipe:1"));
                QStringList loopArgs = ffmpegInputArgs(input, false);
                loopArgs << audioArgs.mid(ffmpegInputArgs(input, false, seekSeconds).size());
                splitAudio.reset(QThread::create([this, audioArgs, loopArgs, loops] {
                    /* from the seek to the end of the file, then looping from its start */
                    const QThread *self = QThread::currentThread();
                    for (bool first = true; !self->isInterruptionRequested(); first = false) {
                        FfmpegPipe audioPipe;
                        if (!audioPipe.start(executable, first ? audioArgs : loopArgs, self) ||
                            !pumpAudio(audio, false, self, [&audioPipe](char *buf, qint64 len) { return audioPipe.read(buf, len); }) ||
                            (first && loops) || !first)
                            break;
                    }
                }));
                splitAudio->start(QThread::LowPriority);
            }
            {
                QMutexLocker lock(&mutex);
                pending.reset();
                queue.clear();
                sequence = base;
                if (!seekFrame) {
                    mediaUs     = 0;
                    dueSequence = 1;
                    hasTimeBase = false;
                }
            }
            seekRestart     = false;
            bool firstFrame = true;
            if (!pipe.start(executable, args, this))
                return;

            bool                     audioReceived = false;
            std::unique_ptr<QThread> drain;
            if (!audioPath.isEmpty()) {
                drain.reset(QThread::create([this, &pipe, &audioReceived] {
                    const QThread *self = QThread::currentThread();
                    audioReceived       = pumpAudio(audio, true, self, [&pipe, self](char *buf, qint64 len) {
                        return pipe.readSecond(buf, len, self);
                    });
                }));
                drain->start(QThread::LowPriority);
            }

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
                    if (network) {
                        queue.emplace_back(std::move(decoded), Clock::now());
                        if (queue.size() > kStreamQueue)
                            queue.pop_front();
                    } else {
                        pending   = std::move(decoded);
                        pendingAt = Clock::now();
                    }

                    if (!network) {
                        const uint64_t lag = (dueSequence > sequence) ? (dueSequence - sequence) : 0;
                        if (firstFrame && seekFrame && lag)
                            headroomUs = std::min<uint64_t>(headroomUs * 2u, kMaxHeadroomUs); /* not ready in time */
                        if (lag > lagFrames)
                            seekFrame = dueSequence + (headroomUs * lagFrames / kLagUs);
                        seekRestart = lag > lagFrames;
                        if (lag > 1)
                            keptUpFromUs = mediaUs;
                        else {
                            const uint64_t keptUpUs = mediaUs - keptUpFromUs;
                            if (keptUpUs > kKeptUpUs)
                                headroomUs = kHeadroomUs; /* the decoder keeps up again */
                            if (split && (keptUpUs > kRejoinUs)) {
                                /* kept up long enough: one process again, a little
                                 * ahead (the audio already buffered covers the start) */
                                seekFrame   = dueSequence + (headroomUs * lagFrames / kLagUs);
                                seekRestart = true;
                                leaveSplit  = true;
                            }
                        }
                    }
                    firstFrame = false;
                }
                if (seekRestart) {
                    probeDuration(durationUs);
                    if (durationUs > 0) {
                        received = true;
                        break;
                    }
                    seekRestart = false;
                    seekFrame   = 0; /* cannot seek: keep up as well as it can */
                }
                received = true;
                buffer   = QByteArray(frameSize, Qt::Uninitialized);
                filled   = 0;
            }
            if (!network && !loops && received && !seekRestart && !isInterruptionRequested()) {
                /* a seeked run reached the end of the file: carry on from its start */
                seekFrame   = sequence + 1;
                fromStart   = true;
                seekRestart = true;
            }
            pipe.kill();
            if (drain) {
                drain->requestInterruption();
                audio.wakeAll();
                drain->wait();
            }
            pipe.stop();

            retry = false;
            if (!received && !isInterruptionRequested()) {
                if (withAudio && !audioReceived) {
                    withAudio = false;
                    retry     = true;
                    continue;
                }
                qWarning("Video input: FFmpeg returned no usable video frames");
                withAudio = true;
            }
            if (network) {
                QMutexLocker lock(&mutex);
                if (!isInterruptionRequested())
                    wake.wait(&mutex, 1000);
            }
        } while ((retry || network || seekRestart) && !isInterruptionRequested());
        stopSplitAudio();
    }

    /* Looks up the file's length once (FFmpeg prints it for an input with
     * no output); 0 if it cannot be found. */
    void probeDuration(int64_t &durationUs)
    {
        if (durationUs >= 0)
            return;
        durationUs = 0;
        QProcess probe;
        probe.setStandardInputFile(QProcess::nullDevice());
        probe.setStandardOutputFile(QProcess::nullDevice());
        probe.start(executable, { QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"), QStringLiteral("-i"), input });
        if (!probe.waitForFinished(10000)) {
            probe.kill();
            probe.waitForFinished();
            return;
        }
        static const QRegularExpression re(QStringLiteral("Duration: (\\d+):(\\d+):(\\d+(?:\\.\\d+)?)"));
        const QRegularExpressionMatch m = re.match(QString::fromLocal8Bit(probe.readAllStandardError()));
        if (m.hasMatch())
            durationUs = static_cast<int64_t>((m.captured(1).toDouble() * 3600.0 + m.captured(2).toDouble() * 60.0 +
                                               m.captured(3).toDouble()) * 1e6);
    }

    /* Frame n (from 1) is due from (n - 1) frame periods on. */
    uint64_t sequenceAt(uint64_t us) const
    {
        return (is50Hz ? (us * 25u / 1000000u) : (us * 30000u / 1001000000u)) + 1u;
    }

    uint64_t framePeriodUs() const
    {
        return is50Hz ? 40000u : 33367u;
    }

    /* When frame n (from 1) is first shown on the file's clock. */
    uint64_t frameStartUs(uint64_t n) const
    {
        return is50Hz ? ((n - 1) * 40000u) : ((n - 1) * 1001000000u / 30000u);
    }

private:
    static bool fresh(Clock::time_point frameAt, Clock::time_point now)
    {
        return now - frameAt <= std::chrono::milliseconds(1500);
    }

    /* Audio this far off the clock is put right at once; closer, it is
     * nudged (0.5 % of the rate). */
    static constexpr uint64_t kAudioSlack = VIDEO_INPUT_AUDIO_RATE / 50u; /* 20 ms */
    /* The lowest a stream's audio buffer gets in each window is kept
     * between dry and the target plus the band, and cut back to the target
     * past the maximum. */
    static constexpr size_t kStreamAudioMax    = VIDEO_INPUT_AUDIO_RATE;            /* 1 s */
    static constexpr size_t kStreamAudioTarget = VIDEO_INPUT_AUDIO_RATE * 6u / 100u; /* 60 ms */
    static constexpr size_t kStreamAudioBand   = VIDEO_INPUT_AUDIO_RATE / 25u;       /* 40 ms */
    static constexpr size_t kStreamWindow      = VIDEO_INPUT_AUDIO_RATE * 2u;        /* 2 s */
    /* A stream's frames waiting for their sound. */
    static constexpr size_t kStreamQueue = 60;
    /* The picture this far behind the clock is restarted further on, this
     * far ahead at first (twice that each time it is not ready in time). */
    static constexpr uint64_t kLagUs         = 1000000u;
    static constexpr uint64_t kHeadroomUs    = 500000u;
    static constexpr uint64_t kMaxHeadroomUs = 8000000u;
    static constexpr uint64_t kKeptUpUs      = 5000000u;
    static constexpr uint64_t kRejoinUs      = 30000000u;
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

        const uint64_t due = sequenceAt(mediaUs);
        if (due != dueSequence) {
            dueSequence = due;
            wake.wakeOne();
        }
    }

    QStringList                  captureArgs;
    QString                      executable, input;
    bool                         network;
    const video_input_standard_t standard;
    const bool                   is50Hz;
    const int                    aspect;
    bool                         paused = false;
    bool                         decoderDone = false; /* run() has returned */
    uint64_t                     sequence = 0;
    bool                         hasTimeBase   = false;
    uint64_t                     lastEmuTimeUs = 0;
    uint64_t                     mediaUs       = 0; /* the file's clock: emulated time it has played */
    uint64_t                     dueSequence   = 1; /* the frame due on that clock */
    QMutex                       mutex;
    QWaitCondition               wake;
    std::shared_ptr<SharedFrame> pending, current;
    Clock::time_point            pendingAt{}, currentAt{};
    /* FFmpeg's queues hold the video about 1.5 s behind the audio it has
     * already written, so the buffer keeps more than that. */
    AudioRing                    audio{ 4 };
    NudgedReader                 reader; /* readAudio's only */
    /* A stream: readAudio's buffer watch, and the place it plays from and
     * when audio last came in, for the pictures. */
    size_t                       streamLowest = SIZE_MAX, streamLow = SIZE_MAX, streamWindow = 0;
    std::atomic<int64_t>         streamPlayFrame{ 0 };
    std::atomic<Clock::rep>      streamAudioAt{ 0 };
    std::deque<std::pair<std::shared_ptr<SharedFrame>, Clock::time_point>> queue; /* guarded by mutex */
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

    if (cfg->mode == VIDEO_INPUT_SCREEN || cfg->mode == VIDEO_INPUT_CAMERA) {
        if (qt_video_input_ffmpeg_executable(QString::fromUtf8(cfg->ffmpeg_path)).isEmpty()) {
            writeErr(errBuf, errSize, QObject::tr("FFmpeg was not found. Place it beside 86Box or select it in Preferences > Video input."));
            return false;
        }
        QString error;
        const auto args = captureInputArgs(cfg->mode, QString::fromUtf8(cfg->stream_url).trimmed(), &error);
        if (args.isEmpty())
            writeErr(errBuf, errSize, error);
        return !args.isEmpty();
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
        auto src = std::make_unique<ImageSource>(fi.absoluteFilePath(), standard, cfg->aspect);
        if (!src->open(errBuf, errSize))
            return nullptr;
        return static_cast<HostSource *>(src.release());
    }

    if (cfg->mode == VIDEO_INPUT_SCREEN || cfg->mode == VIDEO_INPUT_CAMERA) {
        if (!validateHostConfig(cfg, errBuf, errSize))
            return nullptr;
        QString error;
        const auto args = captureInputArgs(cfg->mode, QString::fromUtf8(cfg->stream_url).trimmed(), &error);
        auto *source = new FfmpegSource(qt_video_input_ffmpeg_executable(QString::fromUtf8(cfg->ffmpeg_path)), {}, true, standard, cfg->aspect, args);
        source->start();
        return static_cast<HostSource *>(source);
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
        auto *src = new FfmpegSource(exe, input, network, standard, cfg->aspect);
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
hostSourceReadAudio(void *ctx, int16_t *buf, size_t frames, uint64_t first)
{
    return ctx ? static_cast<HostSource *>(ctx)->readAudio(buf, frames, first) : 0;
}

uint64_t
hostSourceAudioClock(void *ctx, uint64_t emuTimeUs)
{
    return ctx ? static_cast<HostSource *>(ctx)->audioClock(emuTimeUs) : 0;
}

} // namespace

QString
qt_video_input_ffmpeg_executable(const QString &overridePath)
{
    if (!overridePath.isEmpty()) {
        const QFileInfo candidate(overridePath);
        if (candidate.isFile() && candidate.isExecutable())
            return candidate.absoluteFilePath();
    }

#ifdef Q_OS_WIN
    const auto name = QStringLiteral("ffmpeg.exe");
#else
    const auto name = QStringLiteral("ffmpeg");
#endif
    const auto directory = QCoreApplication::applicationDirPath();
    if (!directory.isEmpty()) {
        const auto adjacent = QStandardPaths::findExecutable(name, { directory });
        if (!adjacent.isEmpty())
            return adjacent;
    }
    return QStandardPaths::findExecutable(name);
}

const video_input_host_ops_t qtVideoInputSourceOps = {

    openHostSource,
    closeHostSource,
    setHostSourcePaused,
    hostSourceHasSignal,
    hostSourceAcquireFrame,
    hostSourceReleaseFrame,
    validateHostConfig,
    hostSourceReadAudio,
    hostSourceAudioClock,
    [](void *ctx, video_input_frame_t *frame, void **ref) {
        return static_cast<HostSource *>(ctx)->peekFrame(frame, ref);
    },
};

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
qt_video_input_image_to_uyvy(const QImage &image, bool pal, int aspect)
{
    const int dstW = static_cast<int>(VIDEO_INPUT_WIDTH);
    const int dstH = static_cast<int>(pal ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT);
    /* The picture's area: the whole frame, or a 16:9 band of it. */
    const int picH = (aspect == VIDEO_INPUT_ASPECT_STRETCH_169) ? ((dstH * 3 / 4) & ~1) : dstH;

    QImage canvas(dstW, dstH, QImage::Format_RGB888);
    canvas.fill(Qt::black);

    if (!image.isNull()) {
        const Qt::AspectRatioMode mode = (aspect == VIDEO_INPUT_ASPECT_LETTERBOX) ? Qt::KeepAspectRatio
                                                                                  : Qt::IgnoreAspectRatio;
        QImage scaled = (image.width() == dstW && image.height() == picH)
                            ? image
                            : image.scaled(dstW, picH, mode, Qt::SmoothTransformation);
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
    return &qtVideoInputSourceOps;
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
    video_input_set_host_ops(&qtVideoInputSourceOps);
    video_input_set_route_ops(&qtVideoInputRouteOps);
    fm_radio_set_host_ops(&kQtFmRadioOps);
}

void
qt_video_input_shutdown()
{
    video_input_shutdown();
    video_input_set_route_ops(nullptr);
    video_input_set_host_ops(nullptr);
    fm_radio_close();
    fm_radio_set_host_ops(nullptr);
}
