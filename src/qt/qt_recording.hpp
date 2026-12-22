/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <QPointF>
#include <QStringList>
#include <QVector>

class QAction;
class QMenu;
class QWidget;
class QRect;
struct bitmap_t;

namespace Recording {
enum Media { Video, Audio, Midi };
enum Policy { Manual, Delayed, Off, Automatic };
enum Scaling { ScaleBilinear, ScaleNearest, ScaleInteger, ScaleBicubic, ScaleLanczos, ScaleArea };
enum Aspect { AspectAuto, AspectSquare, AspectFourThree, AspectWide };
constexpr int MaxFiles = 8;

struct Target {
    QString id, name, codec, audio;
    QString container, trackCodec;
    QStringList sources;
    QPointF position;
    int policy = Manual;
    int seconds = 10;
    int fps = 60;
    int height = 0;
    Scaling scaling = ScaleBilinear;
    Aspect aspect = AspectAuto;
    int quality = 20;
    int bitrate = 192;
    int speed = 1;
};
using Targets = QVector<Target>;

inline QString cdSource(int drive) { return QStringLiteral("cd:%1").arg(drive); }

Target defaults(int media);
Targets load(int media);
void save(int media, const Targets &files);
QString summary(const Target &file);
bool edit(QWidget *parent, int media, Target &file, const Targets &audio);
QString extension(const Target &file);
QString embeddedCodec(const Target &video, const Target &audio);
QStringList options(const Target &file);

QList<QAction *> install(QWidget *owner, QMenu *tools);
void refresh();
void shutdown();
void capture(int monitor, const QRect &rect, const bitmap_t *picture);
}
