/*
 * 86Box    External storage drive metadata catalog (manufacturer, year, RPM, capacity)
 *          and searchable/sortable picker dialogs.
 *          Keeps core drive structs unchanged by reading optional metadata from assets/drives.json.
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <algorithm>
#include <cstdint>

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPair>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVector>

#include "qt_settings_bus_tracking.hpp"

extern "C" {
#include <86box/hdd.h>
extern int   asset_getfile(const char *fn, char *s, int size);
extern char *cdrom_get_vendor(const int type);
extern char *cdrom_get_internal_name(const int type);
}

namespace DriveCatalog {

struct Entry {
    QString manufacturer;
    int     year = 0;
};

struct Tables {
    QHash<QString, Entry>          hdd;
    QHash<QString, Entry>          cdrom;
    QVector<QPair<QString, Entry>> other;
};

inline QIcon
deviceIcon(int device)
{
    switch (device) {
        case DEV_HDD:   return QIcon(QStringLiteral(":/settings/qt/icons/hard_disk.ico"));
        case DEV_FDD:   return QIcon(QStringLiteral(":/settings/qt/icons/floppy_35.ico"));
        case DEV_CDROM: return QIcon(QStringLiteral(":/settings/qt/icons/cdrom.ico"));
        case DEV_RDISK: return QIcon(QStringLiteral(":/settings/qt/icons/rdisk.ico"));
        case DEV_TAPE:  return QIcon(QStringLiteral(":/settings/qt/icons/tape.ico"));
        case DEV_MD:
        case DEV_MO:    return QIcon(QStringLiteral(":/settings/qt/icons/mo.ico"));
        default:        return {};
    }
}

inline QString
normalizeVendor(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
        return {};
    static const QHash<QString, QString> aliases = {
        { QStringLiteral("86BOX"), QStringLiteral("86Box") },
        { QStringLiteral("ATAPI"), QStringLiteral("Generic") },
        { QStringLiteral("GENERIC"), QStringLiteral("Generic") },
        { QStringLiteral("WD"), QStringLiteral("Western Digital") },
        { QStringLiteral("WDC"), QStringLiteral("Western Digital") },
        { QStringLiteral("WESTERN DIGITAL"), QStringLiteral("Western Digital") },
        { QStringLiteral("SEAGATE"), QStringLiteral("Seagate") },
        { QStringLiteral("QUANTUM"), QStringLiteral("Quantum") },
        { QStringLiteral("MAXTOR"), QStringLiteral("Maxtor") },
        { QStringLiteral("CONNER"), QStringLiteral("Conner") },
        { QStringLiteral("IBM"), QStringLiteral("IBM") },
        { QStringLiteral("HITACHI"), QStringLiteral("Hitachi") },
        { QStringLiteral("FUJITSU"), QStringLiteral("Fujitsu") },
        { QStringLiteral("TOSHIBA"), QStringLiteral("Toshiba") },
        { QStringLiteral("SAMSUNG"), QStringLiteral("Samsung") },
        { QStringLiteral("NEC"), QStringLiteral("NEC") },
        { QStringLiteral("SONY"), QStringLiteral("Sony") },
        { QStringLiteral("PLEXTOR"), QStringLiteral("Plextor") },
        { QStringLiteral("TEAC"), QStringLiteral("TEAC") },
        { QStringLiteral("MATSHITA"), QStringLiteral("Panasonic") },
        { QStringLiteral("PANASONIC"), QStringLiteral("Panasonic") },
        { QStringLiteral("MITSUMI"), QStringLiteral("Mitsumi") },
        { QStringLiteral("PHILIPS"), QStringLiteral("Philips") },
        { QStringLiteral("PIONEER"), QStringLiteral("Pioneer") },
        { QStringLiteral("ACER"), QStringLiteral("Acer") },
        { QStringLiteral("AOPEN"), QStringLiteral("AOpen") },
        { QStringLiteral("ASUS"), QStringLiteral("ASUS") },
        { QStringLiteral("AZTECH"), QStringLiteral("Aztech") },
        { QStringLiteral("BENQ"), QStringLiteral("BenQ") },
        { QStringLiteral("BTC"), QStringLiteral("BTC") },
        { QStringLiteral("CHINON"), QStringLiteral("Chinon") },
        { QStringLiteral("COMPAQ"), QStringLiteral("Compaq") },
        { QStringLiteral("CREATIVE"), QStringLiteral("Creative") },
        { QStringLiteral("CYBERDRV"), QStringLiteral("CyberDrive") },
        { QStringLiteral("DEC"), QStringLiteral("DEC") },
        { QStringLiteral("DIGITAL"), QStringLiteral("DEC") },
        { QStringLiteral("DELL"), QStringLiteral("Dell") },
        { QStringLiteral("GOLDSTAR"), QStringLiteral("LG / GoldStar") },
        { QStringLiteral("HL-DT-ST"), QStringLiteral("LG") },
        { QStringLiteral("LG"), QStringLiteral("LG") },
        { QStringLiteral("HP"), QStringLiteral("HP") },
        { QStringLiteral("HEWLETT-PACKARD"), QStringLiteral("HP") },
        { QStringLiteral("IOMEGA"), QStringLiteral("Iomega") },
        { QStringLiteral("KENWOOD"), QStringLiteral("Kenwood") },
        { QStringLiteral("LITE-ON"), QStringLiteral("Lite-On") },
        { QStringLiteral("LITEON"), QStringLiteral("Lite-On") },
        { QStringLiteral("MEMOREX"), QStringLiteral("Memorex") },
        { QStringLiteral("MITSUBISHI"), QStringLiteral("Mitsubishi") },
        { QStringLiteral("OLYMPUS"), QStringLiteral("Olympus") },
        { QStringLiteral("OPTORITE"), QStringLiteral("Optorite") },
        { QStringLiteral("RICOH"), QStringLiteral("Ricoh") },
        { QStringLiteral("SANYO"), QStringLiteral("Sanyo") },
        { QStringLiteral("SHARP"), QStringLiteral("Sharp") },
        { QStringLiteral("SYQUEST"), QStringLiteral("SyQuest") },
        { QStringLiteral("WEARNES"), QStringLiteral("Wearnes") },
        { QStringLiteral("YAMAHA"), QStringLiteral("Yamaha") },
        { QStringLiteral("ARCHIVE"), QStringLiteral("Archive") },
        { QStringLiteral("EXABYTE"), QStringLiteral("Exabyte") },
        { QStringLiteral("TANDBERG"), QStringLiteral("Tandberg") },
        { QStringLiteral("WANGTEK"), QStringLiteral("Wangtek") },
        { QStringLiteral("COLORADO"), QStringLiteral("Colorado") },
        { QStringLiteral("INSITE"), QStringLiteral("Insite") },
        { QStringLiteral("IMATION"), QStringLiteral("Imation") },
        { QStringLiteral("PINNACLE"), QStringLiteral("Pinnacle Micro") },
        { QStringLiteral("MAXOPTIX"), QStringLiteral("Maxoptix") },
        { QStringLiteral("MOST"), QStringLiteral("MOST") },
        { QStringLiteral("KONICA"), QStringLiteral("Konica") },
    };
    const QString upper = trimmed.toUpper();
    if (aliases.contains(upper))
        return aliases.value(upper);
    // Title-case purely uppercase strings longer than 3 letters (e.g. "CASTLEWOOD" -> "Castlewood")
    if (trimmed.size() > 3 && trimmed == upper && trimmed.at(0).isLetter())
        return trimmed.left(1) + trimmed.mid(1).toLower();
    return trimmed;
}

inline const Tables &
tables()
{
    static const Tables loaded = [] {
        Tables  result;
        QString path;
        char    assetPath[1024] = {};
        if (asset_getfile("assets/drives.json", assetPath, sizeof(assetPath))) {
            path = QString::fromUtf8(assetPath);
        } else {
            const QStringList candidates = {
                QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/assets/drives.json"),
                QCoreApplication::applicationDirPath() + QStringLiteral("/assets/drives.json"),
                QCoreApplication::applicationDirPath() + QStringLiteral("/drives.json")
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
        const auto root = QJsonDocument::fromJson(file.readAll()).object();
        auto loadMap = [](const QJsonObject &obj, QHash<QString, Entry> &dst) {
            dst.reserve(obj.size());
            for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
                const auto e = it.value().toObject();
                dst.insert(it.key(), { e.value(QStringLiteral("manufacturer")).toString(),
                                       e.value(QStringLiteral("year")).toInt(0) });
            }
        };
        loadMap(root.value(QStringLiteral("hdd")).toObject(), result.hdd);
        loadMap(root.value(QStringLiteral("cdrom")).toObject(), result.cdrom);

        const auto otherObj = root.value(QStringLiteral("other")).toObject();
        result.other.reserve(otherObj.size());
        for (auto it = otherObj.constBegin(); it != otherObj.constEnd(); ++it) {
            const auto e = it.value().toObject();
            result.other.append({ it.key(), { e.value(QStringLiteral("manufacturer")).toString(),
                                              e.value(QStringLiteral("year")).toInt(0) } });
        }
        std::sort(result.other.begin(), result.other.end(), [](const auto &a, const auto &b) {
            return a.first.size() > b.first.size();
        });
        return result;
    }();
    return loaded;
}

inline int
extractYearFromLabel(const QString &label)
{
    static const QRegularExpression yearRe(QStringLiteral("\\b(19[789]\\d|200\\d)\\b"));
    const auto                      match = yearRe.match(label);
    return match.hasMatch() ? match.captured(1).toInt() : 0;
}

inline Entry
lookupHdd(int preset, const QString &label)
{
    Entry meta;
    if (preset >= 0 && preset < hdd_preset_get_num()) {
        if (const char *internal = hdd_preset_get_internal_name(preset))
            meta = tables().hdd.value(QString::fromUtf8(internal));
    }
    if (meta.manufacturer.isEmpty() && label.startsWith(QStringLiteral("[Generic]")))
        meta.manufacturer = QStringLiteral("Generic");
    if (meta.year == 0)
        meta.year = extractYearFromLabel(label);
    return meta;
}

inline Entry
lookupDrive(int device, int typeId, const QString &label)
{
    Entry meta;
    if (device == DEV_CDROM) {
        if (label.compare(QStringLiteral("Mitsumi"), Qt::CaseInsensitive) == 0)
            return { QStringLiteral("Mitsumi"), 1992 };
        if (typeId >= 0) {
            if (const char *internal = cdrom_get_internal_name(typeId))
                meta = tables().cdrom.value(QString::fromUtf8(internal));
            if (meta.manufacturer.isEmpty()) {
                if (const char *vendor = cdrom_get_vendor(typeId))
                    meta.manufacturer = normalizeVendor(QString::fromUtf8(vendor));
            }
        }
    } else {
        for (const auto &kv : tables().other) {
            if (label.contains(kv.first, Qt::CaseInsensitive)) {
                meta = kv.second;
                break;
            }
        }
        if (meta.manufacturer.isEmpty()) {
            if (device == DEV_FDD) {
                if (label.startsWith(QStringLiteral("5.25\"")))
                    meta.manufacturer = QStringLiteral("5.25\" Floppy");
                else if (label.startsWith(QStringLiteral("3.5\"")))
                    meta.manufacturer = QStringLiteral("3.5\" Floppy");
                else if (label.startsWith(QStringLiteral("8\"")))
                    meta.manufacturer = QStringLiteral("8\" Floppy");
            } else {
                const QString first = label.section(QLatin1Char(' '), 0, 0).trimmed();
                if (!first.isEmpty() && first.at(0).isLetterOrNumber())
                    meta.manufacturer = normalizeVendor(first);
            }
        }
    }
    if (meta.year == 0)
        meta.year = extractYearFromLabel(label);
    return meta;
}

inline QString
formatCapacity(uint64_t bytes)
{
    if (bytes == 0)
        return QStringLiteral("—");
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    if (mb >= 1024.0)
        return QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 1);
    if (mb >= 10.0)
        return QStringLiteral("%1 MB").arg(qRound64(mb));
    return QStringLiteral("%1 MB").arg(mb, 0, 'f', 1);
}

class DriveRowItem final : public QTreeWidgetItem {
public:
    using QTreeWidgetItem::QTreeWidgetItem;

    bool operator<(const QTreeWidgetItem &other) const override
    {
        const auto *tree = treeWidget();
        const int   col  = tree ? tree->sortColumn() : 0;
        const bool  desc = tree && tree->header()->sortIndicatorOrder() == Qt::DescendingOrder;
        if (data(col, Qt::UserRole + 1).toBool()) {
            const qulonglong a = data(col, Qt::UserRole).toULongLong();
            const qulonglong b = other.data(col, Qt::UserRole).toULongLong();
            if ((a == 0) != (b == 0))
                return desc ? (b == 0) : (a != 0);
            if (a != b)
                return a < b;
            return text(0).localeAwareCompare(other.text(0)) < 0;
        }
        const int cmp = text(col).localeAwareCompare(other.text(col));
        return cmp != 0 ? (cmp < 0) : (text(0).localeAwareCompare(other.text(0)) < 0);
    }
};

inline bool
pickHddPreset(QWidget *parent, QComboBox *combo)
{
    if (!combo || combo->count() == 0)
        return false;

    struct Row {
        int      comboIndex;
        int      preset;
        QString  label;
        QString  internalName;
        QString  manufacturer;
        int      year;
        uint32_t rpm;
        uint64_t bytes;
        QString  capacityText;
    };

    QVector<Row> rows;
    rows.reserve(combo->count());
    QSet<QString> vendors;
    for (int i = 0; i < combo->count(); ++i) {
        const int     preset   = combo->itemData(i).toInt();
        const QString label    = combo->itemText(i);
        const auto    meta     = lookupHdd(preset, label);
        const char   *internal = (preset >= 0 && preset < hdd_preset_get_num()) ? hdd_preset_get_internal_name(preset) : nullptr;
        const uint32_t rpm     = (preset >= 0 && preset < hdd_preset_get_num()) ? hdd_preset_get_rpm(preset) : 0;
        const uint64_t trk     = (preset >= 0 && preset < hdd_preset_get_num()) ? hdd_preset_get_tracks(preset) : 0;
        const uint64_t hpc     = (preset >= 0 && preset < hdd_preset_get_num()) ? hdd_preset_get_hpc(preset) : 0;
        const uint64_t spt     = (preset >= 0 && preset < hdd_preset_get_num()) ? hdd_preset_get_spt(preset) : 0;
        const uint64_t bytes   = trk * hpc * spt * 512ULL;
        if (!meta.manufacturer.isEmpty())
            vendors.insert(meta.manufacturer);
        rows.append({ i, preset, label, internal ? QString::fromUtf8(internal) : QString(),
                      meta.manufacturer, meta.year, rpm, bytes, formatCapacity(bytes) });
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(QCoreApplication::translate("DriveCatalog", "Select hard disk model"));
    dialog.setWindowIcon(deviceIcon(DEV_HDD));
    dialog.resize(780, 480);

    auto *root = new QVBoxLayout(&dialog);
    auto *bar  = new QHBoxLayout;
    auto *search = new QLineEdit(&dialog);
    search->setPlaceholderText(QCoreApplication::translate("DriveCatalog", "Search models, manufacturer, year, RPM…"));
    search->setClearButtonEnabled(true);
    auto *vendorFilter = new QComboBox(&dialog);
    vendorFilter->addItem(QCoreApplication::translate("DriveCatalog", "All manufacturers"), QString());
    QStringList sortedVendors(vendors.begin(), vendors.end());
    std::sort(sortedVendors.begin(), sortedVendors.end(), [](const QString &a, const QString &b) {
        return a.localeAwareCompare(b) < 0;
    });
    for (const auto &v : sortedVendors)
        vendorFilter->addItem(v, v);
    vendorFilter->setVisible(sortedVendors.size() > 1);

    auto *sortMode = new QComboBox(&dialog);
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Model (A–Z)"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Model (Z–A)"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Manufacturer"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Year (oldest)"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Year (newest)"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: RPM"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Capacity"));
    bar->addWidget(search, 1);
    bar->addWidget(vendorFilter);
    bar->addWidget(sortMode);
    root->addLayout(bar);

    auto *list = new QTreeWidget(&dialog);
    list->setColumnCount(5);
    list->setHeaderLabels({
        QCoreApplication::translate("DriveCatalog", "Model"),
        QCoreApplication::translate("DriveCatalog", "Manufacturer"),
        QCoreApplication::translate("DriveCatalog", "Year"),
        QCoreApplication::translate("DriveCatalog", "RPM"),
        QCoreApplication::translate("DriveCatalog", "Capacity")
    });
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAllColumnsShowFocus(true);
    list->setSortingEnabled(true);
    list->sortByColumn(0, Qt::AscendingOrder);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    root->addWidget(list, 1);

    auto *empty = new QLabel(QCoreApplication::translate("DriveCatalog", "No matching hard disk models."), &dialog);
    empty->setAlignment(Qt::AlignCenter);
    empty->hide();
    root->addWidget(empty);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto *okBtn   = buttons->button(QDialogButtonBox::Ok);
    root->addWidget(buttons);

    const int currentIdx = combo->currentIndex();
    int       chosenIdx  = currentIdx;

    auto updateOk = [&] {
        auto *item = list->currentItem();
        chosenIdx  = item ? item->data(0, Qt::UserRole).toInt() : -1;
        okBtn->setEnabled(chosenIdx >= 0);
    };

    auto refill = [&] {
        const QSignalBlocker block(list);
        list->clear();
        const QString     vendor = vendorFilter->currentData().toString();
        const QStringList tokens = search->text().trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        QTreeWidgetItem  *selected = nullptr;
        list->setSortingEnabled(false);
        for (const auto &r : rows) {
            if (!vendor.isEmpty() && r.manufacturer != vendor)
                continue;
            if (!tokens.isEmpty()) {
                const QString hay = r.label + QLatin1Char(' ') + r.internalName + QLatin1Char(' ') +
                                    r.manufacturer + QLatin1Char(' ') +
                                    (r.year ? QString::number(r.year) : QString()) + QLatin1Char(' ') +
                                    (r.rpm ? QString::number(r.rpm) + QStringLiteral(" rpm") : QString()) + QLatin1Char(' ') +
                                    r.capacityText;
                bool matched = true;
                for (const auto &tok : tokens) {
                    if (!hay.contains(tok, Qt::CaseInsensitive)) {
                        matched = false;
                        break;
                    }
                }
                if (!matched)
                    continue;
            }
            const QString yearText = r.year ? QString::number(r.year) : QStringLiteral("—");
            const QString rpmText  = r.rpm ? QString::number(r.rpm) : QStringLiteral("—");
            auto         *item     = new DriveRowItem(list, { r.label, r.manufacturer, yearText, rpmText, r.capacityText });
            item->setData(0, Qt::UserRole, r.comboIndex);
            item->setData(2, Qt::UserRole, static_cast<qulonglong>(r.year));
            item->setData(2, Qt::UserRole + 1, true);
            item->setData(3, Qt::UserRole, static_cast<qulonglong>(r.rpm));
            item->setData(3, Qt::UserRole + 1, true);
            item->setData(4, Qt::UserRole, static_cast<qulonglong>(r.bytes));
            item->setData(4, Qt::UserRole + 1, true);
            item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
            item->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
            item->setTextAlignment(4, Qt::AlignRight | Qt::AlignVCenter);
            item->setSizeHint(0, QSize(0, dialog.fontMetrics().height() + 7));
            if (r.comboIndex == currentIdx)
                selected = item;
        }
        list->setSortingEnabled(true);
        list->setCurrentItem(selected ? selected : list->topLevelItem(0));
        if (list->currentItem())
            list->scrollToItem(list->currentItem());
        empty->setVisible(list->topLevelItemCount() == 0);
        updateOk();
    };

    QObject::connect(sortMode, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [list](int idx) {
        static const struct { int col; Qt::SortOrder order; } modes[] = {
            { 0, Qt::AscendingOrder }, { 0, Qt::DescendingOrder },
            { 1, Qt::AscendingOrder }, { 2, Qt::AscendingOrder },
            { 2, Qt::DescendingOrder }, { 3, Qt::DescendingOrder },
            { 4, Qt::DescendingOrder }
        };
        if (idx >= 0 && idx < 7)
            list->sortItems(modes[idx].col, modes[idx].order);
    });
    QObject::connect(list->header(), &QHeaderView::sortIndicatorChanged, &dialog, [sortMode](int col, Qt::SortOrder order) {
        const QSignalBlocker block(sortMode);
        int                  idx = 0;
        if (col == 0)
            idx = (order == Qt::DescendingOrder) ? 1 : 0;
        else if (col == 1)
            idx = 2;
        else if (col == 2)
            idx = (order == Qt::DescendingOrder) ? 4 : 3;
        else if (col == 3)
            idx = 5;
        else if (col == 4)
            idx = 6;
        sortMode->setCurrentIndex(idx);
    });
    QObject::connect(list, &QTreeWidget::currentItemChanged, &dialog, updateOk);
    QObject::connect(list, &QTreeWidget::itemActivated, &dialog, [&] {
        if (okBtn->isEnabled())
            dialog.accept();
    });
    QObject::connect(search, &QLineEdit::textChanged, &dialog, refill);
    QObject::connect(vendorFilter, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refill);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    refill();
    search->setFocus();
    if (dialog.exec() != QDialog::Accepted || chosenIdx < 0)
        return false;

    combo->setCurrentIndex(chosenIdx);
    return true;
}

inline bool
pickDriveType(QWidget *parent, QComboBox *combo, int device, const QString &title)
{
    if (!combo || combo->count() == 0)
        return false;

    struct Row {
        int     comboIndex;
        int     typeId;
        QString label;
        QString manufacturer;
        int     year;
    };

    QVector<Row>  rows;
    QSet<QString> vendors;
    bool          anyYear = false;
    rows.reserve(combo->count());
    for (int i = 0; i < combo->count(); ++i) {
        const int     typeId = combo->itemData(i).toInt();
        const QString label  = combo->itemText(i);
        const auto    meta   = lookupDrive(device, typeId, label);
        if (!meta.manufacturer.isEmpty())
            vendors.insert(meta.manufacturer);
        if (meta.year > 0)
            anyYear = true;
        rows.append({ i, typeId, label, meta.manufacturer, meta.year });
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(title.isEmpty() ? QCoreApplication::translate("DriveCatalog", "Select drive") : title);
    dialog.setWindowIcon(deviceIcon(device));
    dialog.resize(660, 440);

    auto *root   = new QVBoxLayout(&dialog);
    auto *bar    = new QHBoxLayout;
    auto *search = new QLineEdit(&dialog);
    search->setPlaceholderText(QCoreApplication::translate("DriveCatalog", "Search drives, manufacturer, year…"));
    search->setClearButtonEnabled(true);
    auto *vendorFilter = new QComboBox(&dialog);
    vendorFilter->addItem(QCoreApplication::translate("DriveCatalog", "All manufacturers"), QString());
    QStringList sortedVendors(vendors.begin(), vendors.end());
    std::sort(sortedVendors.begin(), sortedVendors.end(), [](const QString &a, const QString &b) {
        return a.localeAwareCompare(b) < 0;
    });
    for (const auto &v : sortedVendors)
        vendorFilter->addItem(v, v);
    vendorFilter->setVisible(sortedVendors.size() > 1);

    auto *sortMode = new QComboBox(&dialog);
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Drive (A–Z)"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Drive (Z–A)"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Manufacturer"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Year (oldest)"));
    sortMode->addItem(QCoreApplication::translate("DriveCatalog", "Sort: Year (newest)"));
    bar->addWidget(search, 1);
    bar->addWidget(vendorFilter);
    bar->addWidget(sortMode);
    root->addLayout(bar);

    auto *list = new QTreeWidget(&dialog);
    list->setColumnCount(3);
    list->setHeaderLabels({
        QCoreApplication::translate("DriveCatalog", "Drive"),
        QCoreApplication::translate("DriveCatalog", "Manufacturer"),
        QCoreApplication::translate("DriveCatalog", "Year")
    });
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAllColumnsShowFocus(true);
    list->setSortingEnabled(true);
    list->sortByColumn(0, Qt::AscendingOrder);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    list->setColumnHidden(1, vendors.isEmpty());
    list->setColumnHidden(2, !anyYear);
    root->addWidget(list, 1);

    auto *empty = new QLabel(QCoreApplication::translate("DriveCatalog", "No matching drives."), &dialog);
    empty->setAlignment(Qt::AlignCenter);
    empty->hide();
    root->addWidget(empty);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto *okBtn   = buttons->button(QDialogButtonBox::Ok);
    root->addWidget(buttons);

    const int currentIdx = combo->currentIndex();
    int       chosenIdx  = currentIdx;

    auto updateOk = [&] {
        auto *item = list->currentItem();
        chosenIdx  = item ? item->data(0, Qt::UserRole).toInt() : -1;
        okBtn->setEnabled(chosenIdx >= 0);
    };

    auto refill = [&] {
        const QSignalBlocker block(list);
        list->clear();
        const QString     vendor = vendorFilter->currentData().toString();
        const QStringList tokens = search->text().trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        QTreeWidgetItem  *selected = nullptr;
        list->setSortingEnabled(false);
        for (const auto &r : rows) {
            if (!vendor.isEmpty() && r.manufacturer != vendor)
                continue;
            if (!tokens.isEmpty()) {
                const QString hay = r.label + QLatin1Char(' ') + r.manufacturer + QLatin1Char(' ') +
                                    (r.year ? QString::number(r.year) : QString());
                bool matched = true;
                for (const auto &tok : tokens) {
                    if (!hay.contains(tok, Qt::CaseInsensitive)) {
                        matched = false;
                        break;
                    }
                }
                if (!matched)
                    continue;
            }
            const QString yearText = r.year ? QString::number(r.year) : QStringLiteral("—");
            auto         *item     = new DriveRowItem(list, { r.label, r.manufacturer, yearText });
            item->setData(0, Qt::UserRole, r.comboIndex);
            item->setData(2, Qt::UserRole, static_cast<qulonglong>(r.year));
            item->setData(2, Qt::UserRole + 1, true);
            item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
            item->setSizeHint(0, QSize(0, dialog.fontMetrics().height() + 7));
            if (r.comboIndex == currentIdx)
                selected = item;
        }
        list->setSortingEnabled(true);
        list->setCurrentItem(selected ? selected : list->topLevelItem(0));
        if (list->currentItem())
            list->scrollToItem(list->currentItem());
        empty->setVisible(list->topLevelItemCount() == 0);
        updateOk();
    };

    QObject::connect(sortMode, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [list](int idx) {
        static const struct { int col; Qt::SortOrder order; } modes[] = {
            { 0, Qt::AscendingOrder }, { 0, Qt::DescendingOrder },
            { 1, Qt::AscendingOrder }, { 2, Qt::AscendingOrder },
            { 2, Qt::DescendingOrder }
        };
        if (idx >= 0 && idx < 5)
            list->sortItems(modes[idx].col, modes[idx].order);
    });
    QObject::connect(list->header(), &QHeaderView::sortIndicatorChanged, &dialog, [sortMode](int col, Qt::SortOrder order) {
        const QSignalBlocker block(sortMode);
        int                  idx = 0;
        if (col == 0)
            idx = (order == Qt::DescendingOrder) ? 1 : 0;
        else if (col == 1)
            idx = 2;
        else if (col == 2)
            idx = (order == Qt::DescendingOrder) ? 4 : 3;
        sortMode->setCurrentIndex(idx);
    });
    QObject::connect(list, &QTreeWidget::currentItemChanged, &dialog, updateOk);
    QObject::connect(list, &QTreeWidget::itemActivated, &dialog, [&] {
        if (okBtn->isEnabled())
            dialog.accept();
    });
    QObject::connect(search, &QLineEdit::textChanged, &dialog, refill);
    QObject::connect(vendorFilter, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refill);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    refill();
    search->setFocus();
    if (dialog.exec() != QDialog::Accepted || chosenIdx < 0)
        return false;

    combo->setCurrentIndex(chosenIdx);
    return true;
}

class ComboMirrorFilter final : public QObject {
public:
    ComboMirrorFilter(QComboBox *combo, QPushButton *button)
        : QObject(button), combo_(combo), button_(button)
    {
        combo_->installEventFilter(this);
        sync();
    }

    void sync()
    {
        button_->setEnabled(combo_->isEnabled() && combo_->count() > 1);
        button_->setHidden(combo_->isHidden());
    }

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override
    {
        if (obj == combo_) {
            switch (ev->type()) {
                case QEvent::EnabledChange:
                case QEvent::Show:
                case QEvent::Hide:
                case QEvent::ShowToParent:
                case QEvent::HideToParent:
                    sync();
                    break;
                default:
                    break;
            }
        }
        return QObject::eventFilter(obj, ev);
    }

private:
    QComboBox   *combo_;
    QPushButton *button_;
};

inline QPushButton *
makeBrowseButton(QWidget *parent, QComboBox *combo, int device, const QString &title = QString())
{
    auto *btn = new QPushButton(QCoreApplication::translate("DriveCatalog", "Browse…"), parent);
    btn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto *mirror = new ComboMirrorFilter(combo, btn);
    QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), btn, [mirror] { mirror->sync(); });
    QObject::connect(btn, &QPushButton::clicked, btn, [combo, device, title] {
        QWidget *dlgParent = combo->window();
        if (device == DEV_HDD)
            pickHddPreset(dlgParent, combo);
        else
            pickDriveType(dlgParent, combo, device, title);
    });
    return btn;
}

inline QPushButton *
wrapGridComboWithBrowse(QWidget *container, QComboBox *combo, int device, const QString &title = QString())
{
    auto *grid = container ? qobject_cast<QGridLayout *>(container->layout()) : nullptr;
    if (!grid || !combo)
        return nullptr;
    const int idx = grid->indexOf(combo);
    if (idx < 0)
        return nullptr;
    int row = 0, col = 0, rowSpan = 1, colSpan = 1;
    grid->getItemPosition(idx, &row, &col, &rowSpan, &colSpan);
    grid->removeWidget(combo);
    auto *holder = new QWidget(container);
    auto *layout = new QHBoxLayout(holder);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *btn = makeBrowseButton(holder, combo, device, title);
    layout->addWidget(combo, 1);
    layout->addWidget(btn);
    grid->addWidget(holder, row, col, rowSpan, colSpan);
    return btn;
}

} // namespace DriveCatalog
