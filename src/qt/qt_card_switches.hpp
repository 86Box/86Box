/*
 * 86Box    Configuration straps and switches for expansion cards.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_CARD_SWITCHES_HPP
#define QT_CARD_SWITCHES_HPP

#include "qt_expansion_layout.hpp"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>

namespace Expansion {
namespace CardArt {
namespace Switches {

inline QJsonObject catalogue()
{
    QFile file(QStringLiteral(":/expansion/card_switches.json"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

inline bool mapped(const Component &part)
{
    return part.kind == "shunt" || part.kind == "dip_switch";
}

inline QString key(const Component &part)
{
    return mapped(part) ? part.package.value("key").toString() : QString();
}

inline bool accepts(const Component &part, int value)
{
    return mapped(part) && part.package.value("masks").toObject().contains(QString::number(value));
}

inline bool setValue(Component &part, int value)
{
    if (!accepts(part, value)) return false;
    part.package.insert("value", value);
    return true;
}

inline int mask(const Component &part)
{
    const auto value = QString::number(part.package.value("value").toInt(-1));
    return part.package.value("masks").toObject().value(value).toInt(-1);
}

// Component records are in millimetres. Replace generic catalogue headers
// in place so the card's original component order remains stable.
inline void attach(Layout &board, const QString &id, const QJsonObject &db = catalogue())
{
    auto records = db.value(id);
    if (records.isString()) records = db.value(records.toString());
    const auto bounds = board.outline.boundingRect();
    for (const auto &entry : records.toArray()) {
        auto props = entry.toObject();
        const auto ref = props.value("ref").toString();
        const auto replace = props.value("replace").toString();
        const int count = props.value("count").toInt();
        const int first = props.value("switch").toInt();
        const int angle = props.value("rotate").toInt();
        if (ref.isEmpty() || count < 1 || count > 16 || angle % 90) continue;

        QJsonObject masks;
        const auto table = props.value("masks").toObject();
        for (auto it = table.constBegin(); it != table.constEnd(); ++it) {
            bool valid;
            const int value = it.key().toInt(&valid, 0);
            const int bits = it.value().toInt(-1);
            if (valid && bits >= 0 && bits < (1 << count))
                masks.insert(QString::number(value), bits);
        }
        props.insert("masks", masks);
        const bool adjacent = props.value("adjacent").toBool();
        props.insert("pins", adjacent ? count + 1 : count * 2);
        const auto form = first ? QStringLiteral("dip_switch") : QStringLiteral("shunt");
        props.insert("form", form);
        QSizeF size = adjacent ? QSizeF((count + 1) * 2.54, 2.54)
                               : QSizeF(count * 2.54, first ? 9.4 : 5.08);
        if (angle % 180) size.transpose();
        const QRectF box(QPointF(props.value("x").toDouble(), props.value("y").toDouble()), size);
        if (!bounds.contains(box)) continue;
        Component part{Part::Header, form, props.value("label").toString(), QPolygonF(box), ref, props};
        if (!accepts(part, props.value("value").toInt(-1))) continue;

        int index = -1;
        bool clear = true;
        for (int i = 0; i < board.components.size(); ++i) {
            const auto &other = board.components.at(i);
            if ((other.model == ref && mapped(other)) || (other.model == replace && other.kind == "jumper"))
                index = i;
            else if (other.model == ref || box.adjusted(.001,.001,-.001,-.001).intersects(other.footprint.boundingRect()))
                clear = false;
        }
        if (!clear) continue;
        if (index >= 0) board.components[index] = part;
        else board.components.append(part);
    }
}

inline void draw(QPainter &p, const Component &part, const QRectF &r)
{
    const int count = part.package.value("count").toInt();
    const int first = part.package.value("switch").toInt();
    const int angle = part.package.value("rotate").toInt();
    const int bits = mask(part);
    if (r.isEmpty() || count < 1 || count > 16) return;
    const bool adjacent = part.package.value("adjacent").toBool();
    const qreal w = (count + int(adjacent)) * 2.54;
    const qreal h = first ? 9.4 : adjacent ? 2.54 : 5.08;
    const qreal scale = (angle % 180 ? r.height() : r.width()) / w;
    p.save();
    p.translate(r.center());
    p.rotate(angle);
    p.scale(scale, scale);
    p.translate(-w/2, -h/2);
    p.setPen(Qt::NoPen);
    p.setRenderHint(QPainter::Antialiasing);
    if (first) {
        p.fillRect(QRectF(0,0,w,h), QColor("#6c1a17"));
        p.fillRect(QRectF(0,.35,w,h-.82), QColor("#b83024"));
        p.fillRect(QRectF(0,.3,w,.22), QColor("#e76a54"));
    }
    for (int i = 0; !first && i < count + int(adjacent); ++i) {
        const qreal x = (i + .5) * 2.54;
        for (const qreal y : {1.27, 3.81}) {
            if (adjacent && y > 2.54) break;
            p.setBrush(QColor("#181b1a"));
            p.drawRoundedRect(QRectF(x-1.25,y-1.25,2.5,2.5),.38,.38);
            p.fillRect(QRectF(x-.55,y-.56,1.10,1.12), QColor("#936c32"));
            p.fillRect(QRectF(x-.34,y-.4,.68,.72), QColor("#ffe5a0"));
        }
    }
    for (int i = 0; i < count; ++i) {
        const bool closed = bits >= 0 && (bits & (1 << i)) != 0;
        const qreal x = (i + .5) * 2.54;
        if (first) {
            p.fillRect(QRectF(x-.91,1.77,1.82,5), QColor("#731f1d"));
            p.fillRect(QRectF(x-.7,2.1,1.4,4.35), QColor("#37201d"));
            if (bits < 0) continue;
            const qreal y = closed ? 1.94 : 4.45;
            p.fillRect(QRectF(x-.77,y,1.54,2.04), QColor("#b8af97"));
            p.fillRect(QRectF(x-.77,y,1.54,1.64), QColor("#fffae7"));
            p.fillRect(QRectF(x-.69,y+.53,1.38,.22), QColor("#d8d1bd"));
            if (scale >= 4) {
                QFont font = p.font();
                font.setPixelSize(16);
                p.save();
                p.scale(.1,.1);
                p.setPen(QColor("#fff6e2"));
                p.setFont(font);
                p.drawText(QRectF(10*x-12,68,24,21), Qt::AlignCenter, QString::number(first+i));
                p.restore();
            }
            continue;
        }
        if (!closed) continue;
        p.save();
        if (adjacent) {
            p.translate(x + 1.27, 1.27);
            p.rotate(-90);
            p.translate(-x, -2.54);
        }
        p.setBrush(QColor("#101415"));
        p.drawRoundedRect(QRectF(x-1.24,.04,2.48,5),.2,.2);
        p.fillRect(QRectF(x-1.08,.18,2.16,4.43), QColor("#354046"));
        p.fillRect(QRectF(x-1.08,.18,.23,4.43), QColor("#708086"));
        p.fillRect(QRectF(x-.66,.67,1.32,3.54), QColor("#151b1e"));
        p.fillRect(QRectF(x-.43,1.25,.86,2.58), QColor("#a99361"));
        p.fillRect(QRectF(x-.42,1.25,.84,.35), QColor("#ead7ae"));
        p.restore();
    }
    p.restore();
}

} // namespace Switches
} // namespace CardArt
} // namespace Expansion

#endif
