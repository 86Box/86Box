/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_recording.hpp"
#include <QCoreApplication>

extern "C" {
#include <86box/input_routing.h>
}

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QLabel>

namespace Recording {
namespace {
enum Setting { Fixed, Rate, Crf, Quantizer };
struct Format {
    int media;
    const char *label, *encoder, *suffix;
    Setting setting;
};
const Format formats[] = {
    { Video, "H.264",       "libx264",    "mp4", Crf },
    { Video, "HEVC",        "libx265",    "mp4", Crf },
    { Video, "VP9",         "libvpx-vp9", "webm", Crf },
    { Video, "AV1",         "libsvtav1",  "mkv", Crf },
    { Video, "MPEG-4",      "mpeg4",      "avi", Quantizer },
    { Video, "Motion JPEG", "mjpeg",      "avi", Quantizer },
    { Video, "FFV1",        "ffv1",       "mkv", Fixed },
    { Video, "HuffYUV",     "huffyuv",    "avi", Fixed },
    { Video, "H.264 NVENC", "h264_nvenc", "mp4", Rate },
    { Video, "HEVC NVENC",  "hevc_nvenc", "mp4", Rate },
    { Video, "H.264 QSV",   "h264_qsv",   "mp4", Rate },
    { Video, "H.264 AMF",   "h264_amf",   "mp4", Rate },
    { Audio, "FLAC",        "flac",       "flac", Fixed },
    { Audio, "PCM 16-bit",  "pcm_s16le",  "wav", Fixed },
    { Audio, "ALAC",        "alac",       "m4a", Fixed },
    { Audio, "AAC",         "aac",        "m4a", Rate },
    { Audio, "MP3",         "libmp3lame", "mp3", Rate },
    { Audio, "Opus",        "libopus",    "opus", Rate },
    { Audio, "Vorbis",      "libvorbis",  "ogg", Rate },
    { Audio, "AC-3",        "ac3",        "ac3", Rate },
    { Audio, "WavPack",     "wavpack",    "wv", Fixed },
    { Midi,  "MIDI",        "smf",        "mid", Fixed }
};
const Format &format(const Target &file)
{
    for (const auto &f : formats)
        if (file.codec == f.encoder)
            return f;
    return formats[0];
}

// The first entry is the default for new recordings and older VM files.
// Only these known suffixes may reach a recording path.
QStringList containers(const Target &video)
{
    const QString native = format(video).suffix;
    QStringList result{ native };
    if (native != "mkv")
        result << "mkv";
    if (video.codec == "libsvtav1")
        result << "mp4" << "webm";
    if (video.codec == "mpeg4")
        result << "mp4";
    if (video.codec == "ffv1")
        result << "avi";
    return result;
}

QStringList trackCodecs(const QString &container)
{
    if (container == "mp4")
        return { "aac", "alac", "libmp3lame" };
    if (container == "webm")
        return { "libopus", "libvorbis" };
    if (container == "avi")
        return { "pcm_s16le", "libmp3lame" };
    QStringList result;
    for (const auto &f : formats)
        if (f.media == Audio)
            result << f.encoder;
    return result;
}

QString policyName(int policy)
{
    switch (policy) {
        case Automatic: return QCoreApplication::translate("SettingsInputRouting", "Always on");
        case Off:       return QCoreApplication::translate("SettingsInputRouting", "Always off");
        case Delayed:   return QCoreApplication::translate("SettingsInputRouting", "After");
        default:        return QCoreApplication::translate("SettingsInputRouting", "User controlled");
    }
}
}

Target defaults(int media)
{
    Target t;
    t.id = QString::number(media);
    t.name = media == Video ? QCoreApplication::translate("SettingsInputRouting", "Video file") : media == Audio ? QCoreApplication::translate("SettingsInputRouting", "Audio file") : QCoreApplication::translate("SettingsInputRouting", "MIDI file");
    t.codec = media == Video ? "libx264" : media == Audio ? "flac" : "smf";
    t.sources << (media == Video ? "0" : media == Audio ? "mix" : "midi");
    if (media == Video) {
        t.audio = QString::number(Audio);
        t.bitrate = 8000;
    }
    return t;
}

Targets load(int media)
{
    QByteArray data(input_route_graph(ROUTE_FILE_VIDEO + media));
    if (data.isEmpty())
        return { defaults(media) };
    Targets result;
    const auto list = QJsonDocument::fromJson(QByteArray::fromBase64(data)).array();
    for (const auto &entry : list) {
        const auto o = entry.toObject();
        auto t = defaults(media);
        t.id = o["id"].toString();
        t.name = o["name"].toString().left(64);
        t.codec = o["codec"].toString();
        if (t.id.isEmpty() || t.codec != format(t).encoder || format(t).media != media)
            continue;
        t.audio = o["audio"].toString();
        if (media == Video) {
            const QString container = o["container"].toString();
            if (containers(t).contains(container))
                t.container = container;
            const QString codec = o["trackCodec"].toString();
            if (trackCodecs(extension(t)).contains(codec))
                t.trackCodec = codec;
        }
        t.sources = o["sources"].toVariant().toStringList();
        t.position = QPointF(o["x"].toInt(), o["y"].toInt());
        t.policy = qBound(0, o["policy"].toInt(), int(Automatic));
        t.seconds = qBound(1, o["seconds"].toInt(), 86400);
        t.fps = qBound(1, o["fps"].toInt(), 120);
        t.height = qBound(0, o["height"].toInt(), 2160);
        const int scaling = o["scaling"].toInt();
        if (scaling >= ScaleBilinear && scaling <= ScaleArea)
            t.scaling = static_cast<Scaling>(scaling);
        const int aspect = o["aspect"].toInt();
        if (aspect >= AspectAuto && aspect <= AspectWide)
            t.aspect = static_cast<Aspect>(aspect);
        t.quality = qBound(1, o["quality"].toInt(), 51);
        t.bitrate = qBound(32, o["bitrate"].toInt(), media == Video ? 100000 : 320);
        t.speed = qBound(0, o["speed"].toInt(), 3);
        result.append(t);
        if (result.size() == MaxFiles)
            break;
    }
    return result;
}

void save(int media, const Targets &files)
{
    QJsonArray list;
    for (const auto &t : files) {
        QJsonObject entry{
            { "id", t.id }, { "name", t.name }, { "codec", t.codec }, { "audio", t.audio },
            { "sources", QJsonArray::fromStringList(t.sources) }, { "policy", t.policy },
            { "x", int(t.position.x()) }, { "y", int(t.position.y()) }, { "seconds", t.seconds },
            { "fps", t.fps }, { "height", t.height }, { "quality", t.quality },
            { "scaling", int(t.scaling) }, { "aspect", int(t.aspect) },
            { "bitrate", t.bitrate }, { "speed", t.speed }
        };
        if (media == Video) {
            entry["container"] = extension(t);
            if (!t.trackCodec.isEmpty())
                entry["trackCodec"] = t.trackCodec;
        }
        list.append(entry);
    }
    input_route_set_graph(ROUTE_FILE_VIDEO + media, QJsonDocument(list).toJson(QJsonDocument::Compact).toBase64().constData());
    refresh();
}

QString summary(const Target &t)
{
    QString state = policyName(t.policy);
    if (t.policy == Delayed)
        state += QString(" %1 s").arg(t.seconds);
    return QStringLiteral("%1 · %2").arg(format(t).label, state);
}

QString extension(const Target &file)
{
    if (!file.container.isEmpty() && format(file).media == Video && containers(file).contains(file.container))
        return file.container;
    return format(file).suffix;
}

QString embeddedCodec(const Target &video, const Target &audio)
{
    const auto suffix = extension(video);
    const auto permitted = trackCodecs(suffix);
    if (permitted.contains(video.trackCodec))
        return video.trackCodec;
    if (suffix != "mp4" && permitted.contains(audio.codec))
        return audio.codec;
    return permitted.first();
}

QStringList options(const Target &t)
{
    const auto &f = format(t);
    QStringList args{ f.media == Video ? "-c:v" : "-c:a", f.encoder, "-threads", "2" };
    if (f.setting == Rate)
        args << (f.media == Video ? "-b:v" : "-b:a") << QString::number(t.bitrate) + "k";
    if (f.setting == Quantizer)
        args << "-q:v" << QString::number(qBound(2, t.quality, 31));
    if (f.setting == Crf) {
        args << "-crf" << QString::number(t.quality);
        if (t.codec == "libvpx-vp9")
            args << "-b:v" << "0" << "-cpu-used" << QString::number(6 - 2 * t.speed);
        else if (t.codec == "libsvtav1")
            args << "-preset" << QString::number(12 - 2 * t.speed);
        else
            args << "-preset" << QStringList{ "ultrafast", "veryfast", "fast", "medium" }.at(t.speed);
    }
    if (f.media == Video && f.setting != Fixed && t.codec != "mjpeg")
        args << "-pix_fmt" << "yuv420p";
    return args;
}

bool edit(QWidget *parent, int media, Target &t, const Targets &audio)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(defaults(media).name);
    auto *form = new QFormLayout(&dialog);
    auto *name = new QLineEdit(t.name);
    name->setMaxLength(64);
    form->addRow(QCoreApplication::translate("SettingsInputRouting", "Name:"), name);
    auto *policy = new QComboBox;
    for (int i = Manual; i <= Automatic; ++i)
        policy->addItem(policyName(i));
    policy->setCurrentIndex(t.policy);
    auto *time = new QSpinBox;
    auto *unit = new QComboBox;
    unit->addItems({ QCoreApplication::translate("SettingsInputRouting", "Seconds"), QCoreApplication::translate("SettingsInputRouting", "Minutes") });
    unit->setCurrentIndex(t.seconds % 60 == 0);
    time->setRange(1, 86400);
    time->setValue(t.seconds / (unit->currentIndex() ? 60 : 1));
    auto *row = new QHBoxLayout;
    row->addWidget(policy);
    row->addWidget(time);
    row->addWidget(unit);
    form->addRow(QCoreApplication::translate("SettingsInputRouting", "Recording:"), row);
    auto *codec = new QComboBox(&dialog);
    for (const auto &f : formats)
        if (f.media == media)
            codec->addItem(media == Video ? QString::fromLatin1(f.label) :
                           QStringLiteral("%1 (.%2)").arg(f.label, f.suffix), f.encoder);
    codec->setCurrentIndex(codec->findData(t.codec));
    codec->setVisible(media != Midi);
    if (media != Midi)
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "Codec:"), codec);
    auto *rate = new QSpinBox(&dialog);
    rate->setRange(32, media == Video ? 100000 : 320);
    rate->setValue(t.bitrate);
    rate->setSuffix(" kb/s");
    auto *quality = new QSpinBox(&dialog);
    auto *qualityLabel = new QLabel(&dialog);
    quality->setRange(1, 51);
    quality->setValue(t.quality);
    auto *speed = new QComboBox(&dialog);
    speed->addItems({ QCoreApplication::translate("SettingsInputRouting", "Fastest"), QCoreApplication::translate("SettingsInputRouting", "Fast"), QCoreApplication::translate("SettingsInputRouting", "Normal"), QCoreApplication::translate("SettingsInputRouting", "Best quality") });
    speed->setCurrentIndex(t.speed);
    auto *fps = new QSpinBox(&dialog);
    auto *size = new QComboBox(&dialog);
    auto *scaling = new QComboBox(&dialog);
    auto *aspect = new QComboBox(&dialog);
    auto *track = new QComboBox(&dialog);
    auto *container = new QComboBox(&dialog);
    auto *trackCodec = new QComboBox(&dialog);
    if (media == Video) {
        container->setObjectName("recordingContainer");
        trackCodec->setObjectName("recordingTrackCodec");
        auto updateContainers = [=] {
            QSignalBlocker blocker(container);
            Target draft;
            draft.codec = codec->currentData().toString();
            const auto previous = container->count() ? container->currentData().toString() : extension(t);
            container->clear();
            for (const auto &suffix : containers(draft))
                container->addItem(suffix.toUpper(), suffix);
            container->setCurrentIndex(qMax(0, container->findData(previous)));
        };
        updateContainers();
        QObject::connect(codec, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, updateContainers);
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "File type:"), container);
        fps->setRange(1, 120);
        fps->setValue(t.fps);
        fps->setSuffix(" fps");
        size->addItem(QCoreApplication::translate("SettingsInputRouting", "Original"), 0);
        for (int h : { 480, 720, 1080, 1440, 2160 })
            size->addItem(QString::number(h) + "p", h);
        size->setCurrentIndex(qMax(0, size->findData(t.height)));
        scaling->addItem(QCoreApplication::translate("SettingsInputRouting", "Bilinear"), ScaleBilinear);
        scaling->addItem(QCoreApplication::translate("SettingsInputRouting", "Nearest neighbor (fast)"), ScaleNearest);
        scaling->addItem(QCoreApplication::translate("SettingsInputRouting", "Integer (nearest neighbor)"), ScaleInteger);
        scaling->addItem(QCoreApplication::translate("SettingsInputRouting", "Bicubic"), ScaleBicubic);
        scaling->addItem(QCoreApplication::translate("SettingsInputRouting", "Lanczos"), ScaleLanczos);
        scaling->addItem(QCoreApplication::translate("SettingsInputRouting", "Area averaging"), ScaleArea);
        scaling->setCurrentIndex(scaling->findData(t.scaling));
        aspect->addItem(QCoreApplication::translate("SettingsInputRouting", "Automatic"), AspectAuto);
        aspect->addItem(QCoreApplication::translate("SettingsInputRouting", "Square pixels"), AspectSquare);
        aspect->addItem("4:3", AspectFourThree);
        aspect->addItem("16:9", AspectWide);
        aspect->setCurrentIndex(aspect->findData(t.aspect));
        track->addItem(QCoreApplication::translate("SettingsInputRouting", "None"), QString());
        for (const auto &a : audio)
            track->addItem(a.name, a.id);
        track->setCurrentIndex(qMax(0, track->findData(t.audio)));
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "Resolution:"), size);
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "Aspect ratio:"), aspect);
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "Scaling:"), scaling);
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "Frame rate:"), fps);
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "Audio track:"), track);
        form->addRow(QCoreApplication::translate("SettingsInputRouting", "Audio codec:"), trackCodec);
        auto updateTrack = [=] {
            const int index = track->currentIndex() - 1;
            trackCodec->setEnabled(index >= 0);
            if (index < 0)
                return;
            Target draft;
            draft.codec = codec->currentData().toString();
            draft.container = container->currentData().toString();
            const auto previous = trackCodec->count() ? trackCodec->currentData().toString() : t.trackCodec;
            Target mix = audio.at(index);
            mix.codec = embeddedCodec(draft, mix);
            trackCodec->clear();
            trackCodec->addItem(QCoreApplication::translate("SettingsInputRouting", "Automatic") +
                                QStringLiteral(" (%1)").arg(format(mix).label), QString());
            const auto permitted = trackCodecs(draft.container);
            for (const auto &f : formats)
                if (f.media == Audio && permitted.contains(f.encoder))
                    trackCodec->addItem(f.label, f.encoder);
            trackCodec->setCurrentIndex(qMax(0, trackCodec->findData(previous)));
        };
        for (auto *combo : { codec, container, track })
            QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, updateTrack);
        updateTrack();
    } else {
        fps->hide();
        size->hide();
        scaling->hide();
        aspect->hide();
        track->hide();
        container->hide();
        trackCodec->hide();
    }
    form->addRow(QCoreApplication::translate("SettingsInputRouting", "Bit rate:"), rate);
    form->addRow(qualityLabel, quality);
    form->addRow(QCoreApplication::translate("SettingsInputRouting", "Speed:"), speed);
    auto update = [=] {
        time->setVisible(policy->currentIndex() == Delayed);
        unit->setVisible(policy->currentIndex() == Delayed);
        time->setMaximum(unit->currentIndex() ? 1440 : 86400);
        Target draft;
        draft.codec = codec->currentData().toString();
        const auto mode = format(draft).setting;
        for (QWidget *w : QList<QWidget *>{ rate, quality, speed }) {
            bool visible = w == rate ? mode == Rate : mode == Crf || (w == quality && mode == Quantizer);
            form->labelForField(w)->setVisible(visible);
            w->setVisible(visible);
        }
        qualityLabel->setText(mode == Quantizer ? QCoreApplication::translate("SettingsInputRouting", "Quantizer:") :
                              QCoreApplication::translate("SettingsInputRouting", "Quality (CRF):"));
        quality->setToolTip(QCoreApplication::translate("SettingsInputRouting", "Lower values give higher quality."));
        quality->setRange(mode == Quantizer ? 2 : 1, mode == Quantizer ? 31 : 51);
    };
    for (auto *combo : { policy, unit, codec })
        QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, update);
    update();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (!dialog.exec())
        return false;
    t.name = name->text().trimmed();
    if (t.name.isEmpty())
        t.name = defaults(media).name;
    t.policy = policy->currentIndex();
    t.seconds = time->value() * (unit->currentIndex() ? 60 : 1);
    t.codec = codec->currentData().toString();
    t.bitrate = rate->value();
    t.quality = quality->value();
    t.speed = speed->currentIndex();
    if (media == Video) {
        t.fps = fps->value();
        t.height = size->currentData().toInt();
        t.scaling = static_cast<Scaling>(scaling->currentData().toInt());
        t.aspect = static_cast<Aspect>(aspect->currentData().toInt());
        t.audio = track->currentData().toString();
        t.container = container->currentData().toString();
        t.trackCodec = t.audio.isEmpty() ? QString() : trackCodec->currentData().toString();
    }
    return true;
}
}
