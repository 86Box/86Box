/* SPDX-License-Identifier: GPL-2.0-or-later
 * Host FFmpeg decoder for the V2200 digital video input.
 */
#include "../video/rendition/v2x00/src/video_input/host_video.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>
#include <QUrl>
#include <QWaitCondition>
#ifdef Q_OS_WIN
#    include <QUuid>
#    include <qt_windows.h>
#    include <memory>
#endif

#include <chrono>
#include <utility>

using Clock = std::chrono::steady_clock;

#ifdef Q_OS_WIN
using PipeHandle = std::unique_ptr<void, decltype(&CloseHandle)>;
#endif

struct rdv_host_video : QThread {
    rdv_host_video(QString executable, QString input, bool network, bool pal)
        : executable(std::move(executable)), input(std::move(input)), network(network), pal(pal)
    {
    }

    void stop()
    {
        requestInterruption();
        {
            QMutexLocker lock(&mutex);
            wake.wakeAll();
        }
        wait();
    }

    const uint8_t *frameForField(bool odd)
    {
        if (!odd) {
            QMutexLocker lock(&mutex);
            if (!pending.isEmpty()) {
                current.swap(pending);
                pending.clear();
                currentAt = pendingAt;
                wake.wakeOne();
            }
        }
        if (network && !current.isEmpty() && !fresh(currentAt, Clock::now()))
            current.clear();
        return current.isEmpty() ? nullptr : reinterpret_cast<const uint8_t *>(current.constData());
    }

    bool hasSignal()
    {
        QMutexLocker lock(&mutex);
        const auto now = Clock::now();
        return (!pending.isEmpty() && (!network || fresh(pendingAt, now))) ||
               (!current.isEmpty() && (!network || fresh(currentAt, now)));
    }

protected:
    void run() override
    {
        const unsigned height = pal ? RDV_VIDEO_INPUT_PAL_HEIGHT : RDV_VIDEO_INPUT_NTSC_HEIGHT;
        const int frameSize = static_cast<int>(RDV_VIDEO_INPUT_WIDTH * height * 2u);
        const QString filter = QStringLiteral(
            "fps=%1,scale=%2:%3:force_original_aspect_ratio=decrease:force_divisible_by=2"
            ":out_color_matrix=bt601:out_range=tv,pad=%2:%3:(ow-iw)/2:(oh-ih)/2,setsar=1")
                                   .arg(pal ? QStringLiteral("25") : QStringLiteral("30000/1001"))
                                   .arg(RDV_VIDEO_INPUT_WIDTH).arg(height);
        const QString protocols = network ? QStringLiteral("http,https,tcp,tls,udp,rtp,rtmp,rtmps,srt,crypto")
                                          : QStringLiteral("file,crypto,data");
        QStringList args{QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"),
                         QStringLiteral("-loglevel"), QStringLiteral("error"),
                         QStringLiteral("-protocol_whitelist"), protocols};
        if (network)
            args << QStringLiteral("-rw_timeout") << QStringLiteral("3000000");
        else
            args << QStringLiteral("-stream_loop") << QStringLiteral("-1");
        args << QStringLiteral("-i") << input << QStringLiteral("-map") << QStringLiteral("0:v:0")
             << QStringLiteral("-an") << QStringLiteral("-sn") << QStringLiteral("-dn")
             << QStringLiteral("-vf") << filter << QStringLiteral("-pix_fmt") << QStringLiteral("uyvy422")
             << QStringLiteral("-threads:v") << QStringLiteral("1")
             << QStringLiteral("-f") << QStringLiteral("rawvideo") << QStringLiteral("pipe:1");

        do {
#ifdef Q_OS_WIN
            // Qt's Windows pipe reader buffers stdout even while the guest is paused.
            // Read only on demand from a bounded pipe to apply backpressure to FFmpeg.
            const QString name = QStringLiteral("\\\\.\\pipe\\86Box-video-") + QUuid::createUuid().toString();
            const auto *path = reinterpret_cast<LPCWSTR>(name.utf16());
            HANDLE readHandle = CreateNamedPipeW(path, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED |
                                                          FILE_FLAG_FIRST_PIPE_INSTANCE,
                                                 PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 64 * 1024, 0, nullptr);
            if (readHandle == INVALID_HANDLE_VALUE) {
                qWarning("V2200 video input: could not create the FFmpeg output pipe");
                return;
            }
            const PipeHandle pipeRead(readHandle, CloseHandle);
            SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
            HANDLE writeHandle = CreateFileW(path, GENERIC_WRITE, 0, &attributes, OPEN_EXISTING, 0, nullptr);
            if (writeHandle == INVALID_HANDLE_VALUE) {
                qWarning("V2200 video input: could not open the FFmpeg output pipe");
                return;
            }
            PipeHandle pipeWrite(writeHandle, CloseHandle);
            const PipeHandle readEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle);
            if (!readEvent) {
                qWarning("V2200 video input: could not create the FFmpeg pipe event");
                return;
            }
#endif
            QProcess process;
            process.setStandardInputFile(QProcess::nullDevice());
            process.setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
            process.setStandardOutputFile(QProcess::nullDevice());
            process.setCreateProcessArgumentsModifier([writeHandle](QProcess::CreateProcessArguments *a) {
                a->flags |= CREATE_NO_WINDOW;
                a->startupInfo->hStdOutput = writeHandle;
            });
#endif
            process.start(executable, args, QIODevice::ReadOnly);
            while (process.state() == QProcess::Starting && !isInterruptionRequested())
                process.waitForStarted(50);
#ifdef Q_OS_WIN
            pipeWrite.reset();
#endif
            if (process.error() == QProcess::FailedToStart) {
                qWarning("V2200 video input: could not start FFmpeg");
                return;
            }
            QByteArray frame(frameSize, Qt::Uninitialized);
            int filled = 0;
            bool received = false;
            while (!isInterruptionRequested()) {
#ifdef Q_OS_WIN
                const DWORD count = readPipe(pipeRead.get(), readEvent.get(),
                                             frame.data() + filled, frameSize - filled);
                if (!count) {
                    process.waitForFinished(0);
                    break;
                }
#else
                const qint64 count = process.read(frame.data() + filled, frameSize - filled);
                if (count <= 0) {
                    if (process.state() == QProcess::NotRunning)
                        break;
                    process.waitForReadyRead(50);
                    continue;
                }
#endif
                filled += static_cast<int>(count);
                if (filled != frameSize)
                    continue;
                {
                    QMutexLocker lock(&mutex);
                    while (!network && !pending.isEmpty() && !isInterruptionRequested())
                        wake.wait(&mutex);
                    if (isInterruptionRequested())
                        break;
                    frame.swap(pending);
                    pendingAt = Clock::now();
                }
                received = true;
                frame.resize(frameSize);
                filled = 0;
            }
            if (process.state() != QProcess::NotRunning) {
                process.kill();
                process.waitForFinished();
            }
            if (!received && !isInterruptionRequested()) {
                qWarning("V2200 video input: FFmpeg returned no usable video frames");
            }
            if (network) {
                QMutexLocker lock(&mutex);
                if (!isInterruptionRequested())
                    wake.wait(&mutex, 1000);
            }
        } while (network && !isInterruptionRequested());
    }

private:
#ifdef Q_OS_WIN
    DWORD readPipe(HANDLE pipe, HANDLE event, char *buffer, DWORD length)
    {
        OVERLAPPED operation{};
        operation.hEvent = event;
        DWORD count = 0;
        if (!ReadFile(pipe, buffer, length, nullptr, &operation)) {
            if (GetLastError() != ERROR_IO_PENDING)
                return 0;
            DWORD result;
            do {
                result = WaitForSingleObject(event, 50);
            } while (result == WAIT_TIMEOUT && !isInterruptionRequested());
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

    static bool fresh(Clock::time_point frameAt, Clock::time_point now)
    {
        return now - frameAt <= std::chrono::milliseconds(1500);
    }

    QString executable, input;
    bool network, pal;
    QMutex mutex;
    QWaitCondition wake;
    QByteArray pending, current;
    Clock::time_point pendingAt{}, currentAt{};
};

rdv_host_video *
rdv_host_video_open(const char *ffmpeg, const char *source, bool network, bool pal)
{
    if (!source || !*source)
        return nullptr;
    QString executable;
    if (ffmpeg && *ffmpeg) {
        const QFileInfo file(QString::fromUtf8(ffmpeg));
        if (file.isFile())
            executable = file.absoluteFilePath();
    } else {
        executable = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    }
    if (executable.isEmpty()) {
        qWarning("V2200 video input: FFmpeg executable was not found");
        return nullptr;
    }

    QString input = QString::fromUtf8(source);
    if (network) {
        const QUrl url(input, QUrl::StrictMode);
        const QStringList schemes{QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("tcp"),
                                  QStringLiteral("udp"), QStringLiteral("rtsp"), QStringLiteral("rtmp"),
                                  QStringLiteral("rtmps"), QStringLiteral("srt")};
        if (!url.isValid() || url.host().isEmpty() || !schemes.contains(url.scheme())) {
            qWarning("V2200 video input: invalid network stream URL");
            return nullptr;
        }
    } else {
        const QFileInfo file(input);
        if (!file.isFile()) {
            qWarning("V2200 video input: local video or image was not found");
            return nullptr;
        }
        input = file.absoluteFilePath();
    }
    auto *video = new rdv_host_video(std::move(executable), std::move(input), network, pal);
    video->start();
    return video;
}

void
rdv_host_video_close(rdv_host_video *video)
{
    if (video) {
        video->stop();
        delete video;
    }
}

const uint8_t *
rdv_host_video_frame(rdv_host_video *video, bool odd)
{
    return video->frameForField(odd);
}

bool
rdv_host_video_has_signal(rdv_host_video *video)
{
    return video->hasSignal();
}
