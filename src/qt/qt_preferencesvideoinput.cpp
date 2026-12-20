/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_preferencesvideoinput.hpp"
#include "qt_filefield.hpp"
#include "qt_util.hpp"
#include "qt_video_input.hpp"

#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QSettings>
#include <QLineEdit>
#include <QStringBuilder>
#include <QVBoxLayout>

#include <cstdio>

PreferencesVideoInput::PreferencesVideoInput(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *form = new QFormLayout;
    layout->addLayout(form);

    ffmpegOverride = new FileField(this);
#ifdef Q_OS_WIN
    ffmpegOverride->setFilter(tr("Executables") % util::DlgFilter({ QStringLiteral("exe") }) %
                              tr("All files") % util::DlgFilter({ QStringLiteral("*") }, true));
#else
    ffmpegOverride->setFilter(tr("All files") % util::DlgFilter({ QStringLiteral("*") }, true));
#endif
    form->addRow(tr("FFmpeg override"), ffmpegOverride);

    resolvedExecutable = new QLineEdit(this);
    resolvedExecutable->setReadOnly(true);
    resolvedExecutable->setPlaceholderText(tr("FFmpeg not found"));
    form->addRow(tr("Executable to use"), resolvedExecutable);

    auto *hint = new QLabel(tr("Leave the override blank to look beside the 86Box executable first, then on PATH."), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    layout->addStretch();

    const auto refresh = [this](const QString &path) {
        resolvedExecutable->setText(QDir::toNativeSeparators(qt_video_input_ffmpeg_executable(path)));
    };
    connect(ffmpegOverride, &FileField::fileTextEntered, this, refresh);
    ffmpegOverride->setFileName(QString::fromUtf8(video_input_ffmpeg));
    refresh(ffmpegOverride->fileName());
}

void
PreferencesVideoInput::save()
{
    const QString path = ffmpegOverride->fileName();
    const QByteArray ffmpeg = path.isEmpty() ? QByteArray() : QFileInfo(path).absoluteFilePath().toUtf8();
    if (ffmpeg != QByteArray(video_input_ffmpeg))
        QSettings().setValue("Recording/FFmpeg", QString::fromUtf8(ffmpeg));
    std::snprintf(video_input_ffmpeg, sizeof(video_input_ffmpeg), "%s", ffmpeg.constData());
}
