/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_recording_encoder.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>
#include <QtEndian>
#include <algorithm>
#include <cmath>

namespace Recording {
// One track, 500 ticks per quarter at the SMF default tempo (1 ms per tick).
class MidiTrack {
    QFile                           file;
    QHash<const void *, QByteArray> messages;
    qint64                          last = 0;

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
    bool    fail()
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
        process->start(program, QStringList { "-nostdin", "-loglevel", "error", "-n" } + args);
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
        return (process->waitForFinished(15000) && process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0) || fail();
    }
};

// Device callbacks deliver whole buffers at different rates. Keep a short mixing
// window, align each stream once and accumulate fractional samples across blocks.
class Mixer {
    QHash<const void *, double> cursors;
    std::vector<float>          mix;
    qint64                      written = 0;

public:
    void append(const AudioBlock &b, qint64 start)
    {
        const int    frames   = b.data.size() / (b.wide ? 8 : 4);
        const double duration = double(frames) * 48000 / b.rate;
        const double estimate = (b.time - start) * 48 - duration;
        double      &cursor   = cursors[b.stream];
        if (std::abs(cursor - estimate) > 48 * 25)
            cursor = estimate;
        const qint64 first = qRound64(cursor);
        cursor += duration;
        const qint64 end = qRound64(cursor);
        if (end <= written || end > written + 96000)
            return;
        const auto *small = reinterpret_cast<const qint16 *>(b.data.constData());
        const auto *wide  = reinterpret_cast<const qint32 *>(b.data.constData());
        const float gain  = std::pow(10., qBound(-100, b.gain, 60) / 20.);
        mix.resize(qMax(mix.size(), size_t(end - written) * 2));
        for (qint64 i = qMax(written, first); i < end; ++i) {
            const double src = (i - first) * double(frames) / (end - first);
            const int    a = int(src), z = qMin(a + 1, frames - 1);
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
        size_t              used = qMin(samples.size(), mix.size());
        for (size_t i = 0; i < used; ++i)
            samples[i] = qint16(qBound(-32768.f, mix[i], 32767.f));
        mix.erase(mix.begin(), mix.begin() + used);
        written += length;
        return encoder.send(samples.data(), samples.size() * sizeof(qint16));
    }
};

// CGA supplies single scanlines in 640x200 mode (656x208 with overscan).
// Apply the same geometry to the initial canvas and to subsequent mode changes.
static QSize
canvas(const Target &file, QSize size)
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
static QString
videoFilter(const Target &file, const QSize &size)
{
    QString filter = "bilinear";
    switch (file.scaling) {
        case ScaleInteger:
        case ScaleNearest:
            filter = "neighbor";
            break;
        case ScaleBicubic:
            filter = "bicubic";
            break;
        case ScaleLanczos:
            filter = "lanczos";
            break;
        case ScaleArea:
            filter = "area";
            break;
        case ScaleBilinear:
            break;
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
        .arg(factor, height, filter)
        .arg(size.width())
        .arg(size.height());
}

// A top-down, uncompressed BMP header lets image2pipe read each frame's
// dimensions without re-encoding or copying the RGB32 pixel buffer.
static std::array<uchar, 54>
bitmapHeader(const QImage &frame)
{
    std::array<uchar, 54> header {};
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
    int       media;
    Target    file;
    QString   program, path, stem;
    Output   *audio     = nullptr;
    bool      temporary = false, failed = false, opened = false;
    qint64    start = -1, count = 0;
    Encoder   encoder;
    MidiTrack midi;
    Mixer     mixer;
    QImage    frame;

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
                const auto  size = canvas(file, frame.size());
                QStringList args { "-filter_threads", "2", "-f", "image2pipe", "-c:v", "bmp",
                                   "-threads", "1", "-probesize", "32", "-framerate", QString::number(file.fps),
                                   "-i", "pipe:0", "-vf", videoFilter(file, size) };
                opened = encoder.start(program, args + options(file) + QStringList { path });
                if (!opened)
                    return false;
            }
            if (count * 1000 >= (batch.time - start) * file.fps)
                return true;
            const auto header = bitmapHeader(frame);
            while (count * 1000 < (batch.time - start) * file.fps) {
                if (!encoder.send(header.data(), header.size()) || !encoder.send(frame.constBits(), frame.sizeInBytes()))
                    return false;
                ++count;
            }
        } else if (media == Audio) {
            if (!opened) {
                QStringList args { "-f", "s16le", "-ar", "48000", "-ac", "2", "-i", "pipe:0" };
                opened = encoder.start(program, args + options(file) + QStringList { path });
                if (!opened)
                    return false;
            }
            for (const auto &block : batch.audio)
                if (block.time >= start)
                    mixer.append(block, start);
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
        const auto  suffix = extension(file);
        QStringList args { "-i", path, "-i", audio->path, "-map", "0:v:0", "-map", "1:a:0", "-c", "copy", stem + "." + suffix };
        if (audio->failed || !encoder.start(program, args) || !encoder.finish())
            return false;
        QFile::remove(path);
        return true;
    }
};

EncoderSet::EncoderSet(const Group &g, const QString &program, const QDir &root, int &number, qint64 delay)
{
    auto add = [&](int media, const Target &t, bool temporary = false) {
        auto out       = std::make_unique<Output>();
        out->file      = t;
        out->media     = media;
        out->program   = program;
        out->temporary = temporary;
        out->start     = delay;
        QString safe   = t.name;
        safe.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N} _-]")), "_");
        out->stem = root.absoluteFilePath(QString::number(++number) + "-" + safe);
        out->path = out->stem + (temporary ? ".track." : ".") + extension(t);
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
            auto mix  = g.track;
            mix.codec = embeddedCodec(t, mix);
            if (!tracks.contains(mix.codec))
                tracks.insert(mix.codec, add(Audio, mix, true));
            out->audio = tracks.value(mix.codec);
            out->path  = out->stem + ".video." + extension(t);
        }
    }
}

EncoderSet::~EncoderSet() = default;

void
EncoderSet::fail(Output &out)
{
    out.failed      = true;
    QString message = out.encoder.error;
    if (message.isEmpty())
        message = QCoreApplication::translate("MainWindow", "Recording failed.");
    errors << out.file.name + ": " + message;
}

bool
EncoderSet::push(const Batch &batch)
{
    bool viable = false;
    for (auto &out : outputs) {
        if (!out->failed && !out->push(batch))
            fail(*out);
        viable |= !out->failed && !out->temporary;
    }
    return viable;
}

void
EncoderSet::finish(qint64 time)
{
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
}
}
