/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <QIcon>
#include <QPainter>

namespace CoolingArt {
// Shade the sweep concentrically so highlights stay at the same radius
// as each blade passes the stationary hub and frame.
inline QBrush bladeFinish(qreal radius)
{
    QRadialGradient g(QPointF(),radius);
    g.setColorAt(.32,QColor(35,38,41));
    g.setColorAt(.55,QColor(63,67,71));
    g.setColorAt(.84,QColor(82,86,90));
    g.setColorAt(1,QColor(47,50,53));
    return QBrush(g);
}

QIcon icon();
QRect paintRotor(QPainter &p, const QRectF &box, const QByteArray &id, int mm, double angle);
QRect paint(QPainter &p, const QRectF &box, const QByteArray &id, int mm, double angle=0);
}
