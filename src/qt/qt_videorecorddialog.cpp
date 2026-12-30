/* SPDX-License-Identifier: GPL-2.0-or-later
 * Video recording dialog (Tools menu).
 *
 * Collects the settings for the recorder in src/video/record, keeps them in
 * the machine's configuration and shows how a recording is getting on.
 */
#include "qt_videorecorddialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringBuilder>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdio>
#include <vector>

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/video.h>
}

#include "qt_rendererstack.hpp"
#include "qt_util.hpp"
#include "qt_video_input.hpp"

#define SECTION "Video recording"

/* Data of the entries of the size box; other entries hold their QSize. */
enum {
    SIZE_CUSTOM = 0,
    SIZE_GUEST  = 1 /* Up to 4: times the guest's size. */
};

struct FfmpegPreset {
    const char *name;
    const char *suffix;
    const char *args;
    const char *args444;
};

static const FfmpegPreset ffmpegPresets[] = {
    { QT_TRANSLATE_NOOP("VideoRecordDialog", "H.264 / AAC (MP4)"),           "mp4", "-c:v libx264 -preset veryfast -crf 18 -pix_fmt yuv420p -c:a aac -b:a 192k -movflags +faststart",
      "-c:v libx264 -preset veryfast -crf 18 -pix_fmt yuv444p -c:a aac -b:a 192k -movflags +faststart" },
    { QT_TRANSLATE_NOOP("VideoRecordDialog", "H.265 / AAC (MP4)"),           "mp4", "-c:v libx265 -preset veryfast -crf 20 -pix_fmt yuv420p -tag:v hvc1 -c:a aac -b:a 192k -movflags +faststart",
      "-c:v libx265 -preset veryfast -crf 20 -pix_fmt yuv444p -tag:v hvc1 -c:a aac -b:a 192k -movflags +faststart" },
    { QT_TRANSLATE_NOOP("VideoRecordDialog", "AV1 / Opus (MKV)"),            "mkv", "-c:v libsvtav1 -preset 9 -crf 25 -pix_fmt yuv420p -c:a libopus -b:a 160k", nullptr },
    { QT_TRANSLATE_NOOP("VideoRecordDialog", "H.264 NVENC / AAC (MP4)"),     "mp4", "-c:v h264_nvenc -preset p5 -rc vbr -cq 19 -b:v 0 -pix_fmt yuv420p -c:a aac -b:a 192k -movflags +faststart",
      "-c:v h264_nvenc -preset p5 -rc vbr -cq 19 -b:v 0 -pix_fmt yuv444p -c:a aac -b:a 192k -movflags +faststart" },
    { QT_TRANSLATE_NOOP("VideoRecordDialog", "FFV1 / FLAC (MKV, lossless)"), "mkv", "-c:v ffv1 -level 3 -g 1 -slices 16 -c:a flac", nullptr }
};

static const char *
presetArgs(const int index, const bool fullChroma)
{
    return (fullChroma && ffmpegPresets[index].args444) ? ffmpegPresets[index].args444 : ffmpegPresets[index].args;
}

static int
matchPreset(const QString &text)
{
    const QString simplified = text.simplified();

    for (int i = 0; i < static_cast<int>(std::size(ffmpegPresets)); i++) {
        if ((simplified == QLatin1String(ffmpegPresets[i].args)) ||
            (ffmpegPresets[i].args444 && (simplified == QLatin1String(ffmpegPresets[i].args444))))
            return i;
    }
    return -1;
}

static const QSize fixedSizes[] = {
    { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 960 }, { 1440, 1080 }, { 1600, 1200 },
    { 1920, 1080 }, { 1920, 1440 }, { 2560, 1440 }, { 2880, 2160 }, { 3840, 2160 }
};

static const QPoint fixedAspects[] = {
    { 4, 3 }, { 5, 4 }, { 8, 5 }, { 16, 9 }
};

static void
selectData(QComboBox *box, const QVariant &data)
{
    box->setCurrentIndex(std::max(0, box->findData(data)));
}

static QSpinBox *
createSpinBox(QWidget *parent, const int from, const int to, const QString &suffix = QString())
{
    auto *box = new QSpinBox(parent);

    box->setRange(from, to);
    box->setSuffix(suffix);
    return box;
}

VideoRecordDialog::VideoRecordDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Record Video"));
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

    auto *layout = new QVBoxLayout(this);
    auto *form   = new QFormLayout();
    util::setupFormLayout(form);
    layout->addLayout(form);

    formatBox = new QComboBox(this);
    if (video_record_has_webm())
        formatBox->addItem(tr("WebM (built-in)"), VIDEO_RECORD_WEBM);
    formatBox->addItem(tr("FFmpeg"), VIDEO_RECORD_FFMPEG);
    form->addRow(tr("Encoder:"), formatBox);

    auto *fileRow = new QHBoxLayout();
    fileEdit      = new QLineEdit(this);
    browseButton  = new QPushButton(tr("Browse…"), this);
    fileRow->addWidget(fileEdit, 1);
    fileRow->addWidget(browseButton);
    form->addRow(tr("File:"), fileRow);

    monitorBox = new QComboBox(this);
    form->addRow(tr("Monitor:"), monitorBox);

    sourceBox = new QComboBox(this);
    sourceBox->addItem(tr("Raw display"), VIDEO_RECORD_SOURCE_GUEST);
    sourceBox->addItem(tr("Renderer output (with shaders)"), VIDEO_RECORD_SOURCE_RENDERER);
    sourceBox->setToolTip(tr("Renderer output includes window scaling, aspect ratio, filter, and shaders (excluding OSD). "
                             "Vulkan pauses capture while minimized."));
    form->addRow(tr("Source:"), sourceBox);

    tabs = new QTabWidget(this);
    tabs->addTab(createPictureTab(), tr("Display"));
    tabs->addTab(createVideoTab(), tr("Video"));
    tabs->addTab(createSoundTab(), tr("Sound"));
    layout->addWidget(tabs, 1);

    statusLabel = new QLabel(this);
    statusLabel->setWordWrap(true);
    statusLabel->setVisible(false);
    layout->addWidget(statusLabel);

    auto *buttons     = new QHBoxLayout();
    auto *closeButton = new QPushButton(tr("Close"), this);
    startButton       = new QPushButton(tr("Start"), this);
    stopButton        = new QPushButton(tr("Stop"), this);
    buttons->addStretch();
    buttons->addWidget(startButton);
    buttons->addWidget(stopButton);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);
    startButton->setDefault(true);

    timer = new QTimer(this);
    timer->setInterval(250);
    connect(timer, &QTimer::timeout, this, &VideoRecordDialog::poll);

    updateMonitors();
    load();
    newFileName();

    connect(formatBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        setSuffix(useFfmpeg() ? ffmpegSuffix : QStringLiteral("webm"));
        updateWidgets();
    });
    connect(sourceBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        updateSource();
        updateWidgets();
    });
    for (auto *box : { monitorBox, sizeBox, aspectBox, fitBox, rateBox, controlBox, codecBox })
        connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &VideoRecordDialog::updateWidgets);
    for (auto *box : { widthBox, heightBox, aspectXBox, aspectYBox })
        connect(box, QOverload<int>::of(&QSpinBox::valueChanged), this, &VideoRecordDialog::updatePreview);
    connect(shrinkBox, &QCheckBox::toggled, this, &VideoRecordDialog::updateWidgets);
    connect(soundBox, &QCheckBox::toggled, this, &VideoRecordDialog::updateWidgets);
    connect(chromaBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        const int i = presetBox->currentData().toInt();

        if (useFfmpeg() && (i >= 0))
            argsEdit->setPlainText(QString::fromLatin1(presetArgs(i, chromaBox->currentData().toInt() != 0)));
        updateWidgets();
    });
    connect(presetBox, QOverload<int>::of(&QComboBox::activated), this, [this] {
        const int i = presetBox->currentData().toInt();

        if (i < 0)
            return;
        argsEdit->setPlainText(QString::fromLatin1(presetArgs(i, chromaBox->currentData().toInt() != 0)));
        setSuffix(QString::fromLatin1(ffmpegPresets[i].suffix));
    });
    connect(argsEdit, &QPlainTextEdit::textChanged, this, [this] {
        selectData(presetBox, matchPreset(argsEdit->toPlainText()));
        updatePreview();
    });
    connect(fileEdit, &QLineEdit::textEdited, this, [this] {
        customPath = true;
    });
    connect(fileEdit, &QLineEdit::textChanged, this, [this] {
        const QString suffix = QFileInfo(fileEdit->text().trimmed()).suffix();

        if (useFfmpeg() && !suffix.isEmpty())
            ffmpegSuffix = suffix;
        updatePreview();
    });
    connect(browseButton, &QPushButton::clicked, this, &VideoRecordDialog::browse);
    connect(startButton, &QPushButton::clicked, this, &VideoRecordDialog::start);
    connect(stopButton, &QPushButton::clicked, this, &VideoRecordDialog::stop);
    connect(closeButton, &QPushButton::clicked, this, &VideoRecordDialog::close);

    updateSource();
    updateWidgets();
}

QWidget *
VideoRecordDialog::createPictureTab()
{
    auto *page = new QWidget(this);
    auto *form = new QFormLayout(page);
    util::setupFormLayout(form);

    sizeBox = new QComboBox(page);
    for (int i = SIZE_GUEST; i <= 4; i++)
        sizeBox->addItem(QString(), i); /* Named by updateSource(). */
    for (const auto &size : fixedSizes)
        sizeBox->addItem(QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()), size);
    sizeBox->addItem(tr("Custom"), SIZE_CUSTOM);
    form->addRow(tr("Resolution:"), sizeBox);

    auto *customRow = new QHBoxLayout();
    widthBox        = createSpinBox(page, 16, 8192);
    heightBox       = createSpinBox(page, 16, 8192);
    widthBox->setAccessibleName(tr("Width"));
    heightBox->setAccessibleName(tr("Height"));
    customRow->addWidget(widthBox);
    customRow->addWidget(new QLabel(QStringLiteral("×"), page));
    customRow->addWidget(heightBox);
    customRow->addStretch();
    form->addRow(tr("Custom size:"), customRow);

    shrinkBox = new QCheckBox(tr("Fit resolution to aspect ratio"), page);
    shrinkBox->setToolTip(tr("Shrinks output resolution to match aspect ratio, avoiding black bars."));
    form->addRow(QString(), shrinkBox);

    aspectBox = new QComboBox(page);
    aspectBox->addItem(tr("Auto"), QPoint(VIDEO_RECORD_ASPECT_AUTO, 0));
    aspectBox->addItem(tr("Match window"), QPoint(VIDEO_RECORD_ASPECT_WINDOW, 0));
    aspectBox->addItem(tr("Square pixels"), QPoint(VIDEO_RECORD_ASPECT_SQUARE, 0));
    for (const auto &aspect : fixedAspects)
        aspectBox->addItem((aspect.x() == 8) ? QStringLiteral("16:10") : QStringLiteral("%1:%2").arg(aspect.x()).arg(aspect.y()),
                           QPoint(VIDEO_RECORD_ASPECT_FIXED, (aspect.x() << 8) | aspect.y()));
    aspectBox->addItem(tr("Custom"), QPoint(VIDEO_RECORD_ASPECT_FIXED, 0));
    aspectBox->setToolTip(tr("Auto uses 4:3 (or the machine's display ratio) for modes below 640 × 480 and 720-pixel VGA modes, and square pixels otherwise."));
    form->addRow(tr("Aspect ratio:"), aspectBox);

    auto *aspectRow = new QHBoxLayout();
    aspectXBox      = createSpinBox(page, 1, 9999);
    aspectYBox      = createSpinBox(page, 1, 9999);
    aspectXBox->setAccessibleName(tr("Horizontal aspect ratio"));
    aspectYBox->setAccessibleName(tr("Vertical aspect ratio"));
    aspectRow->addWidget(aspectXBox);
    aspectRow->addWidget(new QLabel(QStringLiteral(":"), page));
    aspectRow->addWidget(aspectYBox);
    aspectRow->addStretch();
    form->addRow(tr("Custom ratio:"), aspectRow);

    fitBox = new QComboBox(page);
    fitBox->addItem(tr("Keep aspect ratio"), VIDEO_RECORD_FIT_BARS);
    fitBox->addItem(tr("Integer scale"), VIDEO_RECORD_FIT_INTEGER);
    fitBox->addItem(tr("Stretch to fill"), VIDEO_RECORD_FIT_STRETCH);
    form->addRow(tr("Stretch mode:"), fitBox);

    filterBox = new QComboBox(page);
    filterBox->addItem(tr("Sharp"), VIDEO_RECORD_FILTER_SHARP);
    filterBox->addItem(tr("Linear"), VIDEO_RECORD_FILTER_SMOOTH);
    filterBox->addItem(tr("Nearest"), VIDEO_RECORD_FILTER_NEAREST);
    form->addRow(tr("Filter method:"), filterBox);

    inputLabel = new QLabel(page);
    inputLabel->setWordWrap(true);
    form->addRow(tr("Input:"), inputLabel);

    previewLabel = new QLabel(page);
    previewLabel->setWordWrap(true);
    previewLabel->setToolTip(tr("Output resolution is fixed when recording starts."));
    form->addRow(tr("Output:"), previewLabel);

    return page;
}

QWidget *
VideoRecordDialog::createVideoTab()
{
    auto *page   = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    auto *form   = new QFormLayout();
    util::setupFormLayout(form);
    layout->addLayout(form);

    auto *rateRow = new QHBoxLayout();
    rateBox       = new QComboBox(page);
    rateBox->addItem(tr("Variable (all frames)"), 0);
    rateBox->addItem(tr("Variable (max)"), 1);
    rateBox->addItem(tr("Constant"), 2);
    fpsBox = new QDoubleSpinBox(page);
    fpsBox->setRange(1.0, 240.0);
    fpsBox->setDecimals(3);
    fpsBox->setSuffix(tr(" fps"));
    rateRow->addWidget(rateBox, 1);
    rateRow->addWidget(fpsBox);
    form->addRow(tr("Frame rate:"), rateRow);

    chromaBox = new QComboBox(page);
    chromaBox->addItem(tr("4:2:0 (compatible)"), 0);
    chromaBox->addItem(tr("4:4:4 (full color)"), 1);
    form->addRow(tr("Color format:"), chromaBox);

    behindBox = new QComboBox(page);
    behindBox->addItem(tr("Drop frames"), 0);
    behindBox->addItem(tr("Slow down machine"), 1);
    form->addRow(tr("When behind:"), behindBox);

    webmGroup      = new QGroupBox(tr("WebM"), page);
    auto *webmForm = new QFormLayout(webmGroup);
    util::setupFormLayout(webmForm);

    codecBox = new QComboBox(webmGroup);
    codecBox->addItem(tr("VP9"), VIDEO_RECORD_VP9);
    codecBox->addItem(tr("VP8"), VIDEO_RECORD_VP8);
    webmForm->addRow(tr("Codec:"), codecBox);

    controlBox = new QComboBox(webmGroup);
    controlBox->addItem(tr("Constant quality"), 0);
    controlBox->addItem(tr("Bitrate"), 1);
    webmForm->addRow(tr("Rate control:"), controlBox);

    quantizerBox = createSpinBox(webmGroup, 0, 63);
    quantizerBox->setToolTip(tr("0 = best quality, 63 = smallest file."));
    webmForm->addRow(tr("Quantizer:"), quantizerBox);
    bitrateBox = createSpinBox(webmGroup, 100, 500000, tr(" kbps"));
    bitrateBox->setSingleStep(500);
    webmForm->addRow(tr("Bitrate:"), bitrateBox);
    speedBox = createSpinBox(webmGroup, 0, 9);
    speedBox->setToolTip(tr("0 = slowest, 9 = fastest. Values below 4 may not keep up."));
    webmForm->addRow(tr("Encoder speed:"), speedBox);
    threadsBox = createSpinBox(webmGroup, 0, 64);
    threadsBox->setSpecialValueText(tr("Auto"));
    webmForm->addRow(tr("Threads:"), threadsBox);
    keyframeBox = createSpinBox(webmGroup, 1, 60, tr(" s"));
    webmForm->addRow(tr("Keyframe interval:"), keyframeBox);
    layout->addWidget(webmGroup);

    ffmpegGroup      = new QGroupBox(tr("FFmpeg"), page);
    auto *ffmpegForm = new QFormLayout(ffmpegGroup);
    util::setupFormLayout(ffmpegForm);

    presetBox = new QComboBox(ffmpegGroup);
    for (int i = 0; i < static_cast<int>(std::size(ffmpegPresets)); i++)
        presetBox->addItem(tr(ffmpegPresets[i].name), i);
    presetBox->addItem(tr("Custom"), -1);
    ffmpegForm->addRow(tr("Preset:"), presetBox);

    argsEdit = new QPlainTextEdit(ffmpegGroup);
    argsEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    argsEdit->setTabChangesFocus(true);
    argsEdit->setFixedHeight(argsEdit->fontMetrics().lineSpacing() * 5);
    argsEdit->setAccessibleName(tr("FFmpeg options"));
    ffmpegForm->addRow(tr("Options:"), argsEdit);

    commandLabel = new QLabel(ffmpegGroup);
    commandLabel->setWordWrap(true);
    commandLabel->setStyleSheet(QStringLiteral("color: #c62828;"));
    commandLabel->setVisible(false);
    ffmpegForm->addRow(commandLabel);
    layout->addWidget(ffmpegGroup);

    layout->addStretch();
    return page;
}

QWidget *
VideoRecordDialog::createSoundTab()
{
    auto *page = new QWidget(this);
    auto *form = new QFormLayout(page);
    util::setupFormLayout(form);

    soundBox = new QCheckBox(tr("Record sound"), page);
    soundBox->setToolTip(tr("Records emulated audio. Host MIDI output devices are not included."));
    form->addRow(soundBox);
    volumeBox = new QCheckBox(tr("Apply sound gain and mute"), page);
    form->addRow(volumeBox);

    soundBitrateBox   = createSpinBox(page, 16, 510, tr(" kbps"));
    soundBitrateLabel = new QLabel(tr("Opus bitrate:"), page);
    form->addRow(soundBitrateLabel, soundBitrateBox);

    return page;
}

bool
VideoRecordDialog::useFfmpeg() const
{
    return formatBox->currentData().toInt() == VIDEO_RECORD_FFMPEG;
}

bool
VideoRecordDialog::useRenderer() const
{
    return sourceBox->currentData().toInt() == VIDEO_RECORD_SOURCE_RENDERER;
}

bool
VideoRecordDialog::allMonitors() const
{
    return monitorBox->currentData().toInt() == VIDEO_RECORD_MONITOR_ALL;
}

QString
VideoRecordDialog::defaultFolder()
{
    return QDir(QString::fromUtf8(usr_path)).absoluteFilePath(QStringLiteral("recordings"));
}

QString
VideoRecordDialog::folder()
{
    const QString saved = QString::fromUtf8(config_get_string(SECTION, "folder", const_cast<char *>("")));

    return saved.isEmpty() ? defaultFolder() : saved;
}

void
VideoRecordDialog::load()
{
    selectData(formatBox, config_get_int(SECTION, "backend", VIDEO_RECORD_WEBM));
    selectData(sourceBox, config_get_int(SECTION, "source", VIDEO_RECORD_SOURCE_GUEST));
    if (config_get_int(SECTION, "all_monitors", 0))
        selectData(monitorBox, VIDEO_RECORD_MONITOR_ALL);

    const int   scale = config_get_int(SECTION, "scale", 1);
    const QSize size(config_get_int(SECTION, "width", 1440), config_get_int(SECTION, "height", 1080));
    if (config_get_int(SECTION, "canvas", VIDEO_RECORD_CANVAS_GUEST) == VIDEO_RECORD_CANVAS_GUEST)
        selectData(sizeBox, scale);
    else if (!config_get_int(SECTION, "custom_size", 0) && (sizeBox->findData(size) >= 0))
        selectData(sizeBox, size);
    else
        selectData(sizeBox, SIZE_CUSTOM);
    widthBox->setValue(size.width());
    heightBox->setValue(size.height());
    shrinkBox->setChecked(config_get_int(SECTION, "shrink_to_aspect", 0));

    const int aspect = config_get_int(SECTION, "aspect", VIDEO_RECORD_ASPECT_AUTO);
    const int ax     = config_get_int(SECTION, "aspect_x", 4);
    const int ay     = config_get_int(SECTION, "aspect_y", 3);
    aspectXBox->setValue(ax);
    aspectYBox->setValue(ay);
    if (aspect == VIDEO_RECORD_ASPECT_FIXED) {
        const int known = ((ax > 0) && (ax <= 255) && (ay > 0) && (ay <= 255))
            ? aspectBox->findData(QPoint(aspect, (ax << 8) | ay))
            : -1;

        aspectBox->setCurrentIndex((known >= 0) ? known : aspectBox->findData(QPoint(aspect, 0)));
    } else
        selectData(aspectBox, QPoint(aspect, 0));
    selectData(fitBox, config_get_int(SECTION, "fit", VIDEO_RECORD_FIT_BARS));
    selectData(filterBox, config_get_int(SECTION, "filter", VIDEO_RECORD_FILTER_SHARP));

    selectData(rateBox, config_get_int(SECTION, "rate_mode", 0));
    fpsBox->setValue(config_get_double(SECTION, "fps", 60.0));
    selectData(chromaBox, config_get_int(SECTION, "full_chroma", 0));
    selectData(behindBox, config_get_int(SECTION, "wait", 0));

    selectData(codecBox, config_get_int(SECTION, "codec", VIDEO_RECORD_VP9));
    selectData(controlBox, config_get_int(SECTION, "use_bitrate", 0));
    quantizerBox->setValue(config_get_int(SECTION, "quantizer", 20));
    bitrateBox->setValue(config_get_int(SECTION, "bitrate", 8000));
    speedBox->setValue(config_get_int(SECTION, "speed", 7));
    threadsBox->setValue(config_get_int(SECTION, "threads", 0));
    keyframeBox->setValue(config_get_int(SECTION, "keyframe_seconds", 5));

    argsEdit->setPlainText(QString::fromUtf8(config_get_string(SECTION, "ffmpeg_args", const_cast<char *>(ffmpegPresets[0].args))));
    ffmpegSuffix = QString::fromUtf8(config_get_string(SECTION, "ffmpeg_suffix", const_cast<char *>(ffmpegPresets[0].suffix))).trimmed();
    if (ffmpegSuffix.isEmpty())
        ffmpegSuffix = QString::fromLatin1(ffmpegPresets[0].suffix);
    selectData(presetBox, matchPreset(argsEdit->toPlainText()));

    soundBox->setChecked(config_get_int(SECTION, "sound", 1));
    volumeBox->setChecked(config_get_int(SECTION, "apply_volume", 0));
    soundBitrateBox->setValue(config_get_int(SECTION, "sound_bitrate", 160));
}

void
VideoRecordDialog::save() const
{
    const auto p = params();

    config_set_int(SECTION, "backend", p.backend);
    config_set_int(SECTION, "source", p.source);
    config_set_int(SECTION, "all_monitors", p.monitor_id == VIDEO_RECORD_MONITOR_ALL);
    config_set_int(SECTION, "canvas", p.canvas);
    config_set_int(SECTION, "custom_size", (sizeBox->currentData().userType() == QMetaType::Int) && (sizeBox->currentData().toInt() == SIZE_CUSTOM));
    config_set_int(SECTION, "width", p.width);
    config_set_int(SECTION, "height", p.height);
    config_set_int(SECTION, "shrink_to_aspect", shrinkBox->isChecked());
    config_set_int(SECTION, "scale", p.scale);
    config_set_int(SECTION, "aspect", p.aspect);
    config_set_int(SECTION, "aspect_x", p.aspect_x);
    config_set_int(SECTION, "aspect_y", p.aspect_y);
    config_set_int(SECTION, "fit", p.fit);
    config_set_int(SECTION, "filter", p.filter);
    config_set_int(SECTION, "rate_mode", rateBox->currentData().toInt());
    config_set_double(SECTION, "fps", fpsBox->value());
    config_set_int(SECTION, "full_chroma", chromaBox->currentData().toInt());
    config_set_int(SECTION, "wait", p.wait);
    config_set_int(SECTION, "codec", p.codec);
    config_set_int(SECTION, "use_bitrate", controlBox->currentData().toInt());
    config_set_int(SECTION, "quantizer", p.quantizer);
    config_set_int(SECTION, "bitrate", bitrateBox->value());
    config_set_int(SECTION, "speed", p.speed);
    config_set_int(SECTION, "threads", p.threads);
    config_set_int(SECTION, "keyframe_seconds", p.keyframe_seconds);
    config_set_string(SECTION, "ffmpeg_args", p.ffmpeg_args);
    config_set_string(SECTION, "ffmpeg_suffix", ffmpegSuffix.toUtf8().constData());
    config_set_int(SECTION, "sound", p.audio);
    config_set_int(SECTION, "apply_volume", p.apply_volume);
    config_set_int(SECTION, "sound_bitrate", p.audio_bitrate);
    const QString dir = QFileInfo(fileEdit->text().trimmed()).absolutePath();
    if (QDir::cleanPath(dir) == QDir::cleanPath(defaultFolder()))
        config_set_string(SECTION, "folder", "");
    else
        config_set_string(SECTION, "folder", dir.toUtf8().constData());
    config_save();
}

video_record_params_t
VideoRecordDialog::params() const
{
    video_record_params_t p      = {};
    const QVariant        size   = sizeBox->currentData();
    const QPoint          aspect = aspectBox->currentData().toPoint();

    p.backend    = formatBox->currentData().toInt();
    p.monitor_id = monitorBox->currentData().toInt();
    p.source     = sourceBox->currentData().toInt();
    snprintf(p.path, sizeof(p.path), "%s", QFileInfo(fileEdit->text().trimmed()).absoluteFilePath().toUtf8().constData());

    p.scale  = 1;
    p.width  = widthBox->value();
    p.height = heightBox->value();
    if (size.userType() == QMetaType::QSize) {
        p.canvas = VIDEO_RECORD_CANVAS_FIXED;
        p.width  = size.toSize().width();
        p.height = size.toSize().height();
    } else if (size.toInt() == SIZE_CUSTOM)
        p.canvas = VIDEO_RECORD_CANVAS_FIXED;
    else {
        p.canvas = VIDEO_RECORD_CANVAS_GUEST;
        p.scale  = size.toInt();
    }
    p.shrink_to_aspect = shrinkBox->isChecked();

    p.aspect   = aspect.x();
    p.aspect_x = aspectXBox->value();
    p.aspect_y = aspectYBox->value();
    if ((p.aspect == VIDEO_RECORD_ASPECT_FIXED) && aspect.y()) {
        p.aspect_x = aspect.y() >> 8;
        p.aspect_y = aspect.y() & 0xff;
    }
    p.fit    = fitBox->currentData().toInt();
    p.filter = filterBox->currentData().toInt();

    p.max_fps      = (rateBox->currentData().toInt() == 1) ? fpsBox->value() : 0.0;
    p.constant_fps = (rateBox->currentData().toInt() == 2) ? fpsBox->value() : 0.0;
    p.codec        = codecBox->currentData().toInt();
    p.full_chroma  = chromaBox->currentData().toInt() && (useFfmpeg() || (p.codec == VIDEO_RECORD_VP9));
    p.wait         = behindBox->currentData().toInt();

    p.bitrate          = controlBox->currentData().toInt() ? bitrateBox->value() : 0;
    p.quantizer        = quantizerBox->value();
    p.speed            = speedBox->value();
    p.threads          = threadsBox->value();
    p.keyframe_seconds = keyframeBox->value();

    p.audio         = soundBox->isChecked();
    p.apply_volume  = volumeBox->isChecked();
    p.audio_bitrate = soundBitrateBox->value();

    snprintf(p.ffmpeg, sizeof(p.ffmpeg), "%s", qt_video_input_ffmpeg_executable().toUtf8().constData());
    /* Line breaks are only there for reading. */
    QString args = argsEdit->toPlainText();
    args.replace(QLatin1Char('\n'), QLatin1Char(' '));
    snprintf(p.ffmpeg_args, sizeof(p.ffmpeg_args), "%s", args.trimmed().toUtf8().constData());

    return p;
}

void
VideoRecordDialog::updateMonitors()
{
    const QSignalBlocker blocker(monitorBox);
    const QVariant       current = monitorBox->currentData();

    monitorBox->clear();
    video_monitor_for_each([](monitor_t *monitor, void *priv) {
        auto *box = static_cast<QComboBox *>(priv);

        box->addItem(RendererStack::monitorName(monitor), video_monitor_id(monitor));
    }, monitorBox);
    monitorBox->addItem(tr("All monitors"), VIDEO_RECORD_MONITOR_ALL);
    if (current.isValid())
        selectData(monitorBox, current);
}

/* The sizes are told after the picture they are made from. */
void
VideoRecordDialog::updateSource()
{
    const bool renderer = useRenderer();

    for (int i = SIZE_GUEST; i <= 4; i++) {
        const QString text = renderer ? tr("Window size (%1x)").arg(i) : tr("Native (%1x)").arg(i);

        sizeBox->setItemText(sizeBox->findData(i), text);
    }
}

void
VideoRecordDialog::updateWidgets()
{
    const bool     ffmpeg = useFfmpeg();
    const QVariant size   = sizeBox->currentData();
    const bool     fixed  = size.userType() == QMetaType::QSize;
    const bool     custom = !fixed && (size.toInt() == SIZE_CUSTOM);

    widthBox->setEnabled(custom);
    heightBox->setEnabled(custom);
    shrinkBox->setEnabled(fixed || custom);

    const bool customAspect = (aspectBox->currentData().toPoint() == QPoint(VIDEO_RECORD_ASPECT_FIXED, 0));
    aspectBox->setEnabled(!useRenderer());
    aspectXBox->setEnabled(customAspect && !useRenderer());
    aspectYBox->setEnabled(customAspect && !useRenderer());

    fpsBox->setEnabled(rateBox->currentData().toInt() != 0);
    chromaBox->setEnabled(ffmpeg || (codecBox->currentData().toInt() == VIDEO_RECORD_VP9));
    quantizerBox->setEnabled(controlBox->currentData().toInt() == 0);
    bitrateBox->setEnabled(controlBox->currentData().toInt() == 1);
    webmGroup->setVisible(!ffmpeg);
    ffmpegGroup->setVisible(ffmpeg);

    volumeBox->setEnabled(soundBox->isChecked());
    soundBitrateBox->setEnabled(soundBox->isChecked());
    soundBitrateBox->setVisible(!ffmpeg);
    soundBitrateLabel->setVisible(!ffmpeg);
    fileEdit->setToolTip(allMonitors() ? tr("Each monitor is saved to a separate file (_monitor1, _monitor2, etc.).") : QString());

    updatePreview();
}

/* What the settings come to for the current mode, and for FFmpeg. */
void
VideoRecordDialog::updatePreview()
{
    struct MonitorPreview {
        int id;
        int w;
        int h;
        int cw;
        int ch;
    };
    struct PreviewInfo {
        video_record_params_t       p;
        std::vector<MonitorPreview> items;
    } info { params(), {} };

    video_monitor_for_each([](monitor_t *monitor, void *priv) {
        auto     *d  = static_cast<PreviewInfo *>(priv);
        const int id = video_monitor_id(monitor);
        int       x, y, w = 0, h = 0;
        bool      found = false;

        if ((d->p.monitor_id != VIDEO_RECORD_MONITOR_ALL) && (id != d->p.monitor_id))
            return;
        if (d->p.source == VIDEO_RECORD_SOURCE_RENDERER) {
            const auto *stack = static_cast<const RendererStack *>(monitor->ui_data);
            const QSize size  = stack ? stack->pictureSize() : QSize();

            if (!size.isEmpty()) {
                w     = size.width();
                h     = size.height();
                found = true;
            }
        } else if (video_get_last_blit_monitor(monitor, &x, &y, &w, &h)) {
            found = true;
        }
        if (found) {
            int cw = 0, ch = 0;
            video_record_canvas_size(&d->p, monitor, w, h, &cw, &ch);
            d->items.push_back({ id, w, h, cw, ch });
        }
    }, &info);

    if (info.items.empty()) {
        inputLabel->setText(QStringLiteral("—"));
        previewLabel->setText(QStringLiteral("—"));
    } else if ((info.p.monitor_id != VIDEO_RECORD_MONITOR_ALL) || (info.items.size() == 1)) {
        const auto &m = info.items[0];
        inputLabel->setText(QStringLiteral("%1 × %2").arg(m.w).arg(m.h));
        previewLabel->setText(QStringLiteral("%1 × %2").arg(m.cw).arg(m.ch));
    } else {
        QStringList inList;
        QStringList outList;
        for (const auto &m : info.items) {
            inList << tr("#%1: %2 × %3").arg(m.id + 1).arg(m.w).arg(m.h);
            outList << tr("#%1: %2 × %3").arg(m.id + 1).arg(m.cw).arg(m.ch);
        }
        inputLabel->setText(inList.join(QStringLiteral(", ")));
        previewLabel->setText(outList.join(QStringLiteral(", ")));
    }

    const bool missingFfmpeg = !info.p.ffmpeg[0];
    commandLabel->setVisible(missingFfmpeg);
    if (missingFfmpeg)
        commandLabel->setText(tr("FFmpeg executable was not found. Set its path in Preferences under Emulator."));
    else
        commandLabel->clear();
}

void
VideoRecordDialog::setSuffix(const QString &suffix)
{
    const QFileInfo file(fileEdit->text().trimmed());

    if (file.completeBaseName().isEmpty() || suffix.isEmpty())
        return;
    fileEdit->setText(QDir::toNativeSeparators(file.absolutePath() % QLatin1Char('/') % file.completeBaseName() % QLatin1Char('.') % suffix));
}

void
VideoRecordDialog::newFileName()
{
    const QString name   = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString suffix = useFfmpeg()
        ? (ffmpegSuffix.isEmpty() ? QString::fromLatin1(ffmpegPresets[0].suffix) : ffmpegSuffix)
        : QStringLiteral("webm");

    customPath = false;
    fileEdit->setText(QDir::toNativeSeparators(QDir(folder()).absoluteFilePath(name % QLatin1Char('.') % suffix)));
}

void
VideoRecordDialog::browse()
{
    QString filter;

    if (useFfmpeg())
        filter = tr("Video files") % util::DlgFilter({ "mp4", "mkv", "mov", "avi", "webm" }) % tr("All files") % util::DlgFilter({ "*" }, true);
    else
        filter = tr("WebM files") % util::DlgFilter({ "webm" }, true);

    /* Asked when the recording starts. */
    QString file = QFileDialog::getSaveFileName(this, tr("Record Video"), fileEdit->text().trimmed(), filter, nullptr,
                                                QFileDialog::DontConfirmOverwrite);

    if (file.isEmpty())
        return;
    if (QFileInfo(file).suffix().isEmpty()) {
        const QString suffix = useFfmpeg()
            ? (ffmpegSuffix.isEmpty() ? QString::fromLatin1(ffmpegPresets[0].suffix) : ffmpegSuffix)
            : QStringLiteral("webm");
        file += QLatin1Char('.') % suffix;
    }
    customPath = true;
    fileEdit->setText(QDir::toNativeSeparators(file));
}

void
VideoRecordDialog::start()
{
    const QString   path = fileEdit->text().trimmed();
    const QFileInfo file(path);

    if (recording)
        return;
    if (path.isEmpty() || file.isDir()) {
        QMessageBox::warning(this, windowTitle(), tr("Please specify an output file."));
        return;
    }
    if (useFfmpeg() && qt_video_input_ffmpeg_executable().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("FFmpeg executable was not found. Set its path in Preferences under Emulator."));
        return;
    }
    QStringList targets;
    if (!allMonitors()) {
        targets << file.absoluteFilePath();
    } else {
        struct TargetCollect {
            QByteArray  baseUtf8;
            QStringList list;
        } collect { file.absoluteFilePath().toUtf8(), {} };

        video_monitor_for_each([](monitor_t *monitor, void *priv) {
            auto *c = static_cast<TargetCollect *>(priv);
            char  buf[2048];

            video_record_monitor_path(c->baseUtf8.constData(), video_monitor_id(monitor), buf, sizeof(buf));
            if (buf[0])
                c->list << QString::fromUtf8(buf);
        }, &collect);
        targets = collect.list;
        if (targets.isEmpty())
            targets << file.absoluteFilePath();
    }

    QStringList existing;
    for (const QString &t : targets) {
        if (QFileInfo::exists(t))
            existing << t;
    }
    if (!existing.isEmpty()) {
        const QString prompt = (existing.size() == 1)
            ? tr("%1 already exists. Overwrite it?").arg(QFileInfo(existing[0]).fileName())
            : tr("%1 output files already exist. Overwrite them?").arg(existing.size());
        if (QMessageBox::question(this, windowTitle(), prompt) != QMessageBox::Yes)
            return;
    }
    if (!QDir().mkpath(file.absolutePath())) {
        QMessageBox::warning(this, windowTitle(), tr("Could not create directory %1.").arg(QDir::toNativeSeparators(file.absolutePath())));
        return;
    }

    const auto p = params();
    save();
    if (!video_record_start(&p))
        return;

    activeFiles       = targets;
    activeAllMonitors = allMonitors();
    recording         = true;
    emit recordingChanged(true);
    timer->start();
    poll();
}

void
VideoRecordDialog::stop()
{
    video_record_stop(0);
    poll();
}

void
VideoRecordDialog::poll()
{
    video_record_status_t status;

    video_record_get_status(&status);

    const bool idle = !recording || (status.state == VIDEO_RECORD_IDLE);
    formatBox->setEnabled(idle);
    fileEdit->setEnabled(idle);
    browseButton->setEnabled(idle);
    monitorBox->setEnabled(idle);
    sourceBox->setEnabled(idle);
    for (int i = 0; i < tabs->count(); i++)
        tabs->widget(i)->setEnabled(idle);
    startButton->setEnabled(idle);
    stopButton->setEnabled(recording && (status.state == VIDEO_RECORD_RUNNING));

    if (!recording)
        return;

    const qint64  seconds = static_cast<qint64>(status.time_us / 1000000);
    const QString length  = QStringLiteral("%1:%2:%3").arg(seconds / 3600).arg((seconds / 60) % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
    qint64        bytes   = 0;
    for (const QString &f : activeFiles) {
        const QFileInfo fi(f);
        if (fi.exists())
            bytes += fi.size();
    }
    const QString size = QLocale().formattedDataSize(bytes);

    if (!idle) {
        QString text = (status.state == VIDEO_RECORD_RUNNING) ? tr("Recording: %1, %2").arg(length, size) : tr("Finalizing…");

        if (status.monitors > 1)
            text += QLatin1Char(' ') % tr("(%1 monitors, %2 frames)").arg(status.monitors).arg(status.frames);
        else if (status.width)
            text += QLatin1Char(' ') % tr("(%1 × %2, %3 frames)").arg(status.width).arg(status.height).arg(status.frames);
        if (status.dropped)
            text += QLatin1Char(' ') % tr("%1 frames dropped.").arg(status.dropped);
        statusLabel->setVisible(true);
        statusLabel->setText(text);
        return;
    }

    recording = false;
    timer->stop();
    emit recordingChanged(false);

    if (status.error == VIDEO_RECORD_OK) {
        QString text;
        if (activeAllMonitors && (status.monitors > 1)) {
            text = tr("Recorded %1 (%2 monitors, %3) to %4.")
                       .arg(length)
                       .arg(status.monitors)
                       .arg(size, QDir::toNativeSeparators(QFileInfo(activeFiles.value(0)).absolutePath()));
        } else {
            QString singleFile = activeFiles.value(0);
            if (activeAllMonitors) {
                for (const QString &f : activeFiles) {
                    if (QFileInfo::exists(f)) {
                        singleFile = f;
                        break;
                    }
                }
            }
            text = tr("Recorded %1 to %2 (%3).").arg(length, QDir::toNativeSeparators(singleFile), size);
        }

        if (status.dropped)
            text += QLatin1Char(' ') % tr("%1 frames dropped.").arg(status.dropped);
        statusLabel->setVisible(true);
        statusLabel->setText(text);
        newFileName();
    } else {
        statusLabel->setVisible(true);
        statusLabel->setText(tr("Recording failed."));
        QMessageBox box(QMessageBox::Warning, windowTitle(), errorText(status), QMessageBox::Ok, isVisible() ? this : parentWidget());
        if (status.detail[0])
            box.setInformativeText(QString::fromUtf8(status.detail).trimmed());
        box.exec();
    }
}

QString
VideoRecordDialog::errorText(const video_record_status_t &status)
{
    switch (status.error) {
        case VIDEO_RECORD_ERROR_UNSUPPORTED:
            return tr("This recording format is not supported in this build.");
        case VIDEO_RECORD_ERROR_FILE:
            return tr("Could not write to output file.");
        case VIDEO_RECORD_ERROR_VIDEO_ENCODER:
            return tr("Video encoder error.");
        case VIDEO_RECORD_ERROR_AUDIO_ENCODER:
            return tr("Audio encoder error.");
        case VIDEO_RECORD_ERROR_LOOPBACK:
            return tr("Audio loopback is not supported by this OpenAL library. Disable sound recording or use OpenAL Soft.");
        case VIDEO_RECORD_ERROR_FFMPEG_START:
            return tr("Could not start FFmpeg.");
        case VIDEO_RECORD_ERROR_FFMPEG_EXIT:
            return tr("FFmpeg exited with an error.");
        case VIDEO_RECORD_ERROR_NO_PICTURE:
            return tr("No video frames were captured from the monitor.");
        default:
            return tr("Recording failed.");
    }
}

void
VideoRecordDialog::showEvent(QShowEvent *event)
{
    if (!recording) {
        updateMonitors();
        if (!event->spontaneous() && !customPath)
            newFileName();
        updateWidgets();
    }
    poll();
    QDialog::showEvent(event);
}
