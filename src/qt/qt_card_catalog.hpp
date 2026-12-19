/*
 * 86Box    External expansion card metadata catalog (manufacturer, year, chipset).
 *          Keeps device_t unchanged by reading optional metadata from assets/cards.json.
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QString>

extern "C" {
#include <86box/rom.h>
}

namespace CardCatalog {

struct Entry {
    QString manufacturer;
    int     year = 0;
    QString chipset;
};

inline const QHash<QString, Entry> &entries()
{
    static const QHash<QString, Entry> table = [] {
        QHash<QString, Entry> result;
        QString path;
        char assetPath[1024] = {};
        if (asset_getfile("assets/cards.json", assetPath, sizeof(assetPath))) {
            path = QString::fromUtf8(assetPath);
        } else {
            const QStringList candidates = {
                QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/assets/cards.json",
                QCoreApplication::applicationDirPath() + "/assets/cards.json",
                QCoreApplication::applicationDirPath() + "/cards.json"
            };
            for (const auto &candidate : candidates) {
                if (QFileInfo::exists(candidate)) {
                    path = candidate;
                    break;
                }
            }
        }
        if (path.isEmpty())
            return result;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return result;
        const auto doc = QJsonDocument::fromJson(file.readAll());
        const auto cards = doc.object().value("cards").toObject();
        result.reserve(cards.size());
        for (auto it = cards.constBegin(); it != cards.constEnd(); ++it) {
            const auto obj = it.value().toObject();
            Entry entry;
            entry.manufacturer = obj.value("manufacturer").toString();
            entry.year         = obj.value("year").toInt(0);
            entry.chipset      = obj.value("chipset").toString();
            result.insert(it.key(), entry);
        }
        return result;
    }();
    return table;
}

inline Entry lookup(const QString &id, const QString &title)
{
    Entry meta = entries().value(id);
    if (meta.year == 0) {
        static const QRegularExpression yearRe(QStringLiteral("\\b(19[789]\\d|200\\d)\\b"));
        const auto match = yearRe.match(title);
        if (match.hasMatch())
            meta.year = match.captured(1).toInt();
    }
    return meta;
}

} // namespace CardCatalog
