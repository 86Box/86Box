/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_EXPANSION_LAYOUT_HPP
#define QT_EXPANSION_LAYOUT_HPP

#include <QHash>
#include <QJsonObject>
#include <QPolygonF>
#include <QStringList>
#include <QVector>

namespace Expansion {
enum class Bus { Unknown, Isa, Eisa, Vlb, Mca, Pci, Agp, Pcie, Amr, Cnr, Acr };
enum Signal { V15 = 1, V33 = 2, V50 = 4 };

struct Physical {
    Bus bus = Bus::Unknown;
    int width = 0;
    int voltages = 0;
    bool pro = false;
    bool narrower = false;
};

struct Slot {
    QString id;
    QString kind;
    QString bay;
    QPolygonF footprint;
    Physical physical;
    qreal transverse = 0;
};

enum class Part { Cpu, Memory, Chip, Header, Port, Battery, Hole };
struct Component {
    Part type;
    QString kind;
    QString label;
    QPolygonF footprint;
    QString model;
    QJsonObject package;
    int rotation = -1;
    QPolygonF retentionPoints;
};

struct Layout {
    QVector<Slot> connectors;
    QVector<Component> components;
    QPolygonF outline;
    QHash<QString, QJsonObject> cardProfiles;
    QString rear;
    QString pcbColour;
    bool metric = false;
    double pixelsPerMm = 0;
    double modelScale() const {
        if (metric) return 1.;
        const auto bounds=outline.boundingRect();
        const double extent=std::max(bounds.width(),bounds.height());
        if (pixelsPerMm>0 && extent/pixelsPerMm>=75 && extent/pixelsPerMm<=520)
            return 1./pixelsPerMm;
        return extent>0 ? 305./extent : 1.;
    }
};

bool readLayout(const QString &path, const QString &machine, Layout &result, QString &error);
Physical cardPhysical(const QString &id, unsigned int flags, const QJsonObject &profile = {});
bool fits(const Physical &card, const Physical &slot);
QString slotName(const Slot &slot);
}

#endif
