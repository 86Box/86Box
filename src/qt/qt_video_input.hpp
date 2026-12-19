/* SPDX-License-Identifier: GPL-2.0-or-later
 * Qt host video input backends (FFmpeg and QImageReader).
 */
#ifndef QT_VIDEO_INPUT_HPP
#define QT_VIDEO_INPUT_HPP

#include <QByteArray>
#include <QImage>
#include <QStringList>

extern "C" {
#include <86box/vid_video_input.h>
#include <86box/fm_radio.h>
}

void qt_video_input_init();
void qt_video_input_shutdown();

const video_input_host_ops_t *qt_video_input_host_ops();

QString qt_video_input_ffmpeg_executable(const QString &overridePath);

QStringList qt_video_input_supported_image_extensions();
QByteArray  qt_video_input_image_to_uyvy(const QImage &image, bool pal, int aspect = VIDEO_INPUT_ASPECT_LETTERBOX);

#endif /* QT_VIDEO_INPUT_HPP */
