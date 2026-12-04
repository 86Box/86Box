/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mouse/Joystick configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */
#include "qt_preferencesemulator.hpp"
#include "ui_qt_preferencesemulator.h"
#include "qt_util.hpp"

#include <QFileInfo>
#include <QStringBuilder>

#include <cstdio>

extern "C" {
#include <86box/86box.h>
#include <86box/vid_video_input.h>
}

PreferencesEmulator::PreferencesEmulator(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::PreferencesEmulator)
{
    ui->setupUi(this);

    ui->openDirUsrPath->setChecked(open_dir_usr_path > 0);
    ui->checkBoxAutoPause->setChecked(do_auto_pause);
    ui->checkBoxAutoDialogPause->setChecked(do_auto_dialog_pause);
    ui->checkBoxConfirmExit->setChecked(confirm_exit);
    ui->checkBoxConfirmSave->setChecked(confirm_save);
    ui->checkBoxConfirmHardReset->setChecked(confirm_reset);
    ui->checkBoxCHDPrecache->setChecked(chd_precache_level > 0);
#ifdef _WIN32
    ui->fileFieldFfmpegExecutable->setFilter(tr("Executables") % util::DlgFilter({ QStringLiteral("exe") }) %
                                             tr("All files") % util::DlgFilter({ QStringLiteral("*") }, true));
#else
    ui->fileFieldFfmpegExecutable->setFilter(tr("All files") % util::DlgFilter({ QStringLiteral("*") }, true));
#endif
    ui->fileFieldFfmpegExecutable->setFileName(QString::fromUtf8(video_input_ffmpeg));
}

PreferencesEmulator::~PreferencesEmulator()
{
    delete ui;
}

void
PreferencesEmulator::save()
{
    open_dir_usr_path       = ui->openDirUsrPath->isChecked() ? 1 : 0;
    do_auto_pause           = ui->checkBoxAutoPause->isChecked() ? 1 : 0;
    do_auto_dialog_pause    = ui->checkBoxAutoDialogPause->isChecked() ? 1 : 0;
    confirm_exit            = ui->checkBoxConfirmExit->isChecked() ? 1 : 0;
    confirm_save            = ui->checkBoxConfirmSave->isChecked() ? 1 : 0;
    confirm_reset           = ui->checkBoxConfirmHardReset->isChecked() ? 1 : 0;
    chd_precache_level      = ui->checkBoxCHDPrecache->isChecked() ? 1 : 0;
    const QString path = ui->fileFieldFfmpegExecutable->fileName();
    const QByteArray ffmpeg = path.isEmpty() ? QByteArray() : QFileInfo(path).absoluteFilePath().toUtf8();
    std::snprintf(video_input_ffmpeg, sizeof(video_input_ffmpeg), "%s", ffmpeg.constData());
}
