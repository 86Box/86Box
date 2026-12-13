/*
 * 86Box    Socket 8, component side, cam shelf above pin A1.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainter>
#include <QLinearGradient>
#include <QVector>
#include <QJsonObject>
#include <QJsonArray>

namespace ProcessorArt::Socket8 {
// Intel 242769-003, figures 42–44 and 46, tables 27–28.
// Rotate the top view 180 degrees to put A1 at the upper left.
inline constexpr double halfPitch = 1.27;
inline constexpr double packageLength = 2.66*25.4;
inline constexpr QPointF center(32.5,45.6);

constexpr bool contact(int x,int y)
{
    if (x<0 || x>46 || y<0 || y>50)
        return false;
    if (y%2==0)
        return x%2==0 && (y<=2 || y>=48 || x<=8 || x>=38);
    // B2..B8, B12..B36 in steps of four, B40..B46.
    if (y==1)
        return x%2==1 && (x<=7 || x>=39 || x%4==3);
    // Half rows F, K, P, T, X, AB and AF stop at the socket window.
    return y<=29 && y%4==1 && x%2==1 && (x<=7 || x>=39);
}

constexpr int contactCount()
{
    int count=0;
    for (int y=0;y<=50;++y)
        for (int x=0;x<=46;++x)
            count+=contact(x,y);
    return count;
}
static_assert(contactCount()==387);

inline QVector<QPointF> contacts()
{
    QVector<QPointF> points;
    points.reserve(387);
    for (int y=0;y<=50;++y)
        for (int x=0;x<=46;++x)
            if (contact(x,y))
                points.append({(x-23)*halfPitch,(y-25)*halfPitch});
    return points;
}

// The moulded cover, six clip lugs and folded lever are nominal outlines.
// Keep the package and the sliding contact plate on the same centre.
inline QRectF rect(const QJsonValue &value)
{
    const auto a=value.toArray();
    if (a.size()!=4) return {};
    return {a[0].toDouble(),a[1].toDouble(),a[2].toDouble(),a[3].toDouble()};
}

inline void housing(QPainter &p,const QJsonObject &art)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor edge("#908777"), shadow("#625c50"), cream("#e8e4d7"), light("#fffdf3");
    auto box=[&](QRectF r,QBrush fill,QColor line,double radius=.3) {
        p.setPen(QPen(line,.21));
        p.setBrush(fill);
        p.drawRoundedRect(r,radius,radius);
    };
    for (auto tab : art.value("lugs").toArray()) {
        for (double offset : {.13,79.05}) {
            const QRectF lug=rect(tab).translated(0,offset);
            box(lug,cream,edge,.15);
            p.fillRect(lug.adjusted(.42,.28,-.42,-1.55),light);
        }
    }
    box(rect(art.value("shell")),cream,edge,.7);
    box(rect(art.value("cover")),QColor("#f2eee3"),edge,.42);
    QLinearGradient cam(0,2,0,12);
    cam.setColorAt(0,light);
    cam.setColorAt(.28,QColor("#f4f1e8"));
    cam.setColorAt(.88,cream);
    cam.setColorAt(1,QColor("#b7ad9c"));
    box(rect(art.value("shelf")),cam,edge,.44);
    for (double x : {5.7,29.3,52.9}) {
        box({x,3.55,6.4,1.58},shadow,light,.12);
        p.fillRect(QRectF(x+.15,3.64,6.1,.42),QColor("#383630"));
    }
    for (double y : {20.5,42.6,65.1})
        p.fillRect(QRectF(63.15,y,.65,6.35),shadow);
    QLinearGradient lever(65,0,68.4,0);
    lever.setColorAt(0,QColor("#555550"));
    lever.setColorAt(.28,QColor("#bebdb4"));
    lever.setColorAt(.48,QColor("#f2efe4"));
    lever.setColorAt(.78,QColor("#aaa99e"));
    lever.setColorAt(1,QColor("#66635d"));
    box(rect(art.value("lever")),lever,shadow,.65);
    box({64.55,7.2,3.75,3.25},cream,edge);
    box({64.55,48.1,2.1,4.25},cream,edge);
    p.restore();
}

inline void empty(QPainter &p,QColor board,const QJsonObject &art)
{
    housing(p,art);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(center);
    const QRectF window=rect(art.value("window"));
    p.setPen(QPen(QColor("#c1b6a4"),.3));
    p.setBrush(QColor("#9a907f"));
    p.drawRoundedRect(window.adjusted(-.65,-.65,.65,.65),.9,.9);
    p.setPen(QPen(QColor("#695f50"),.26));
    p.setBrush(board);
    p.drawRoundedRect(window,.48,.48);
    p.setPen(Qt::NoPen);
    const auto points=contacts();
    p.setBrush(QColor("#fffdf8"));
    for (const auto &pt : points)
        p.drawEllipse(pt+QPointF(.09,.15),.62,.62);
    p.setBrush(QColor("#957f63"));
    for (const auto &pt : points)
        p.drawEllipse(pt,.49,.49);
    p.setBrush(QColor("#352f29"));
    for (const auto &pt : points)
        p.drawEllipse(pt,.34,.34);
    p.restore();
}
}
