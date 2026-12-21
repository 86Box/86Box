/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_asset_pack.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QResource>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstring>

extern "C" {
#include <86box/ide_power.h>
extern int asset_getfile(const char *, char *, int);
extern int (*asset_pack_path)(const char *, char *, int);
}

namespace {
// Existing INI, font and legacy sample loaders require native paths. Extract
// only requested files into a private directory, removed at process exit.
int nativePath(const char *name, char *out, int size)
{
    const QString key = QString::fromUtf8(name);
    if ((!key.startsWith("assets/sounds/") && !key.startsWith("assets/fonts/")) ||
        key.contains("..") || key.contains('\\') || key.contains(':'))
        return 0;
    QFile source(QStringLiteral(":/") + key);
    if (!source.exists())
        return 0;
    static QMutex lock;
    QMutexLocker locker(&lock);
    static QTemporaryDir cache;
    if (!cache.isValid())
        return 0;
    const auto path = cache.filePath(key);
    const auto bytes = path.toUtf8();
    if (size <= bytes.size())
        return 0;
    if (!QFile::exists(path)) {
        QSaveFile target(path);
        if (!QDir().mkpath(QFileInfo(path).path()) || !source.open(QIODevice::ReadOnly) ||
            !target.open(QIODevice::WriteOnly) || target.write(source.readAll()) != source.size() ||
            !target.commit())
            return 0;
    }
    std::memcpy(out, bytes.constData(), bytes.size() + 1);
    return 1;
}

QJsonObject readObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 8 * 1024 * 1024)
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Overlay maps down to individual fields. Arrays replace whole ranges.
QJsonObject overlay(QJsonObject base, const QJsonObject &patch, int depth = 0)
{
    for (auto it = patch.begin(); it != patch.end(); ++it) {
        const auto old = base.value(it.key());
        if (depth < 3 && old.isObject() && it.value().isObject())
            base.insert(it.key(), overlay(old.toObject(), it.value().toObject(), depth + 1));
        else
            base.insert(it.key(), it.value());
    }
    return base;
}

// [first code, last code, first delay in seconds, optional increment]
template<size_t N>
bool expand(const QJsonValue &value, uint32_t (&table)[N])
{
    if (value.isUndefined())
        return true;
    if (!value.isArray())
        return false;
    int previous = 0;
    for (const auto &item : value.toArray()) {
        const auto row = item.toArray();
        if (row.size() < 3 || row.size() > 4)
            return false;
        const int first = row.at(0).toInt(-1);
        const int last = row.at(1).toInt(-1);
        const int seconds = row.at(2).toInt(-2);
        const int step = row.size() == 4 ? row.at(3).toInt(-1) : 0;
        if (first <= previous || last < first || last >= int(N) || seconds < -1 ||
            (seconds == -1 && (N != 256 || step)) || step < 0 ||
            seconds + qint64(last - first) * step > 86400)
            return false;
        for (int i = first; i <= last; ++i)
            table[i] = seconds == -1 ? UINT32_MAX : seconds + (i - first) * step;
        previous = last;
    }
    return true;
}

bool applyPolicy(const QJsonObject &obj, ide_power_profile_t &p)
{
    const int initial = obj.value("initial_timer").toInt(p.initial_timer);
    const int level = obj.value("initial_apm").toInt(p.initial_apm);
    const int idle = obj.value("idle_report").toInt(p.idle_report);
    if (initial < 0 || initial > 255 || level < 0 || level > 254 ||
        (idle != 128 && idle != 255) || !expand(obj.value("standby"), p.standby) ||
        !expand(obj.value("apm"), p.apm) || p.standby[initial] == UINT32_MAX)
        return false;
    p.initial_timer = initial;
    p.initial_apm = level;
    p.idle_report = idle;
    p.sleep_to_standby = obj.value("sleep_to_standby").toBool(p.sleep_to_standby);
    return true;
}

void powerProfile(const char *id, ide_power_profile_t *out)
{
    const auto catalog = assetCatalog(QStringLiteral("ide_power.json"));
    const auto profiles = catalog.value("profiles").toObject();
    const auto key = catalog.value("drives").toObject().value(QString::fromUtf8(id)).toString("ata");
    auto candidate = *out;
    if (catalog.value("version").toInt() != 1 || !profiles.value(key).isObject() ||
        !applyPolicy(profiles.value("ata").toObject(), candidate) ||
        (key != "ata" && !applyPolicy(profiles.value(key).toObject(), candidate)))
        return;
    *out = candidate;
}
} // namespace

QJsonObject assetCatalog(const QString &name)
{
    const auto relative = QStringLiteral("assets/") + name;
    const auto base = readObject(QStringLiteral(":/") + relative);
    char path[1024] = {};
    QStringList candidates;
    if (asset_getfile(relative.toUtf8().constData(), path, sizeof(path)))
        candidates << QString::fromUtf8(path);
    candidates << QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(relative)
               << QDir(QCoreApplication::applicationDirPath()).filePath(relative)
               << QDir(QCoreApplication::applicationDirPath()).filePath(name);
    for (const auto &candidate : candidates) {
        if (QFile::exists(candidate))
            return overlay(base, readObject(candidate));
    }
    return base;
}

void initializeAssetPack()
{
    QString path = QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
    if (path.endsWith("/Contents/MacOS"))
        path += "/../Resources";
#endif
    // Register the installed pack only. Qt maps it and reads entries on demand.
    if (QResource::registerResource(path + "/86Box-expansion.rcc"))
        asset_pack_path = nativePath;
    ide_power_load_profile = powerProfile;
}
