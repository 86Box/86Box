/*
 * 86Box    Card-edge connectors in the expansion preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_SLOT_ART_HPP
#define QT_SLOT_ART_HPP

#include "qt_expansion_layout.hpp"
#include "qt_cardedge.hpp"

#include <algorithm>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>

namespace Expansion {
class SlotArt {
    QJsonObject profiles;

    static QString profileName(const Physical &type)
    {
        switch (type.bus) {
            case Bus::Isa:  return type.width == 16 ? "isa_16" : "isa_8";
            case Bus::Eisa: return "eisa";
            case Bus::Vlb:  return "vlb";
            case Bus::Mca:  return type.width == 32 ? "mca_32" : "mca_16";
            case Bus::Pci:  return "pci";
            case Bus::Agp:  return "agp";
            case Bus::Pcie: return "pcie";
            case Bus::Amr:  return "amr";
            case Bus::Cnr:  return "cnr";
            case Bus::Acr:  return "acr";
            default:        return {};
        }
    }

    // Banks are contact counts on ONE side, ordered from the chassis bracket.
    // Gaps occupy pitch units. See EDAC 745 (98-pin AT), PCI 2.1 figs. 5-24
    // through 5-27, and IBM Micro Channel Connector Definition, fig. 86.
    static QJsonArray banksFor(const QJsonObject &profile, const Physical &type)
    {
        auto banks = profile.value("banks").toArray();
        if (type.bus == Bus::Pci || type.bus == Bus::Agp) {
            // Only single-voltage slots have a polarizer.
            if (type.voltages == V33)
                banks = profile.value("3.3V").toArray();
            else if (type.bus == Bus::Pci && type.voltages == V50)
                banks = profile.value("5V").toArray();
            else if (type.bus == Bus::Agp && type.voltages == V15)
                banks = profile.value("1.5V").toArray();

            if (type.bus == Bus::Pci && type.width == 64)
                banks.append(profile.value("extension64"));
            if (type.bus == Bus::Agp && type.pro) {
                const auto extra = profile.value("pro").toArray();
                if (extra.size() == 2) {
                    banks.prepend(extra.at(0));
                    banks.append(extra.at(1));
                }
            }
        } else if (type.bus == Bus::Pcie) {
            banks = profile.value("x" + QString::number(type.width)).toArray();
        }
        return banks;
    }

    static void drawLowerTier(QPainter &ink, const QRectF &bank, int count, const QJsonObject &lower)
    {
        if (lower.isEmpty() || count<=0 || count>256)
            return;
        // EISA's second tier is staggered, with gaps for the ISA stops.
        const auto keys=lower.value("keys").toArray();
        const int n=std::min(count+1, lower.value("positions").toInt());
        const qreal pitch=bank.width()/count, h=bank.height();
        for (int i=1;i<=n;++i) {
            if (keys.contains(i))
                continue;
            const auto x=bank.left()+std::clamp(i-1.,.18,count-.18)*pitch;
            for (auto y : {bank.top()+h*.31,bank.bottom()-h*.37})
                ink.fillRect(QRectF(x-pitch*.13,y,pitch*.26,h*.06),QColor("#958464"));
        }
    }

public:
    SlotArt()
    {
        QFile file(QStringLiteral(":/expansion/slots.json"));
        if (file.open(QIODevice::ReadOnly))
            profiles = QJsonDocument::fromJson(file.readAll()).object();
    }

    // The preview has already oriented the connector with its rear at left.
    void draw(QPainter &ink, QRectF shape, const Physical &type, const QColor &assigned,
              const QString &profileId = {}) const
    {
        if (shape.isEmpty())
            return;
        const auto profile = profiles.value(profileId.isEmpty() ? profileName(type) : profileId).toObject();
        if (type.bus == Bus::Vlb && !profile.isEmpty()) {
            auto isa = shape;
            isa.setWidth(shape.width()*profile.value("isaFraction").toDouble());
            draw(ink, isa, {Bus::Isa, 16}, assigned);
            shape.setLeft(shape.left()+shape.width()*profile.value("extensionStart").toDouble());
        }
        const QColor shell = assigned.isValid() ? assigned : QColor(profile.value("colour").toString("#716e63"));
        const qreal h = shape.height();
        const qreal rim = std::min(h*.08, shape.width()*.05);
        // End walls consume real space even when a short slot is scaled.
        const qreal end = std::min(h*profile.value("endWall").toDouble(.30), shape.width()*.105);
        ink.save();
        ink.setPen(Qt::NoPen);
        ink.setBrush(shell.darker(215));
        ink.drawRoundedRect(shape, rim*1.4, rim*1.4);
        QLinearGradient mould(shape.topLeft(), shape.bottomLeft());
        mould.setColorAt(.08, shell.lighter(125));
        mould.setColorAt(.15, shell.lighter(104));
        mould.setColorAt(.42, shell);
        mould.setColorAt(.72, shell);
        mould.setColorAt(.89, shell.darker(108));
        mould.setColorAt(.94, shell.darker(145));
        ink.fillRect(shape.adjusted(rim, rim, -rim, -rim), mould);

        const auto banks = banksFor(profile, type);
        const auto lower = profile.value("lowerTier").toArray();
        const qreal gap = profile.value("gap").toDouble();
        qreal span = gap*(banks.size()-1);
        for (const auto &bank : banks)
            span += bank.toInt();
        const qreal channel=profile.value("channel").toDouble(.20);
        const auto opening = shape.adjusted(end, 0, -end, 0);
        if (span > 0) {
            const qreal pitch = opening.width()/span;
            qreal left = opening.left();
            for (int i = 0; i < banks.size(); ++i) {
                const int count = banks.at(i).toInt();
                const QRectF well(left, opening.top(), pitch*count, opening.height());
                drawContactBank(ink,well,count,shell,channel,profile.value("staggered").toBool());
                drawLowerTier(ink,well,count,lower.at(i).toObject());
                left = well.right()+pitch*gap;
            }
        } else {
            ink.fillRect(opening.adjusted(0,h*.4,0,-h*.4), shell.darker(200));
        }
        ink.restore();
    }
};
}

#endif
