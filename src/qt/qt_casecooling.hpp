/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <QIcon>
#include <QPainter>

namespace CoolingArt {
QIcon icon();
QRect paint(QPainter &p, const QRectF &box, const QByteArray &id, int mm, double angle=0);
}
