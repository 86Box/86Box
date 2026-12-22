/* Disk geometry and media paths used by the VM Manager. */
#pragma once

#include <cstdint>
#include <QDir>
#include <QHash>
#include <QRegularExpression>
#include <QVector>

namespace VMManager::Storage {

// The VHD algorithm switches to 16 heads and 31 sectors at some exact
// cylinder boundaries. Keep 17-sector tracks throughout the 1–127 MiB range.
inline void
mfmGeometry(uint32_t sizeMiB, uint32_t &cylinders, uint32_t &heads, uint32_t &sectors)
{
    sectors               = 17;
    const uint32_t tracks = sizeMiB * 2048 / sectors;
    heads                 = qMax(4u, (tracks + 1023) / 1024);
    cylinders             = tracks / heads;
}

struct Disk {
    int     slot;
    QString bus;
    QString path;
    quint64 blocks;

    quint64 sizeMiB(unsigned sectorSize) const
    {
        // Match the nominal capacity displayed in Hard Disk Settings for SASI.
        return (blocks * sectorSize + (sectorSize == 256 ? 0xfffffu : 0)) >> 20;
    }
};

inline QVector<Disk>
diskRows(const QHash<QString, QString> &config, int count)
{
    QVector<Disk> disks;
    for (int slot = 0; slot < count; ++slot) {
        const auto key    = QStringLiteral("hdd_%1_").arg(slot + 1, 2, 10, QLatin1Char('0'));
        const auto params = config.value(key + "parameters").split(',');
        if (params.size() != 5)
            continue;
        const auto sectors   = params.at(0).toUInt();
        const auto heads     = params.at(1).toUInt();
        const auto cylinders = params.at(2).toUInt();
        const auto bus       = params.at(4).trimmed().toUpper();
        if (!sectors || !heads || !cylinders || bus.isEmpty() || bus == "NONE")
            continue;
        disks.append({ slot, bus, config.value(key + "fn"), quint64(cylinders) * heads * sectors });
    }
    return disks;
}

inline bool
outsideFolder(const QString &relative)
{
    return QDir::isAbsolutePath(relative) || relative == ".." || relative.startsWith("../");
}

// Rewrite only media settings. QSettings would change escaping, comments
// and comma-separated lists in the rest of the imported configuration.
inline QByteArray
rebaseMedia(const QByteArray &config, const QDir &source, const QDir &target, QStringList &external)
{
    static const QRegularExpression mediaKey(
        R"(^(?:hdd_\d+_(?:fn|vhd_parent|qcow2_data_file)|(?:usb_flash|cartridge|fdd)_\d+_fn|)"
        R"((?:cdrom|zip|rdisk|mo|tape|md)_\d+_image_path|(?:fdd|cdrom)_\d+_playlist|cassette_file|)"
        R"((?:usb_flash|cassette|(?:cartridge|fdd|cdrom|zip|rdisk|mo|tape|md)_\d+)_image_history_\d+)$)");
    QByteArray result;
    result.reserve(config.size());
    external.clear();
    bool mediaSection = false;
    for (int start = 0; start < config.size();) {
        const auto end  = config.indexOf('\n', start);
        auto       line = config.mid(start, end < 0 ? -1 : end - start + 1);
        start += line.size();
        const auto equals = line.indexOf('=');
        auto       key    = (equals < 0 ? line : line.left(equals)).trimmed().toLower();
        if (key.startsWith("\xef\xbb\xbf"))
            key.remove(0, 3);
        if (key.startsWith('[')) {
            mediaSection = key == "[hard disks]" || key == "[floppy and cd-rom drives]"
                || key == "[other removable devices]" || key == "[storage controllers]"
                || key == "[usb flash drives]";
        } else if (mediaSection && equals > 0 && mediaKey.match(QString::fromLatin1(key)).hasMatch()) {
            auto value = line.mid(equals + 1).trimmed();
            if (value.startsWith("wp://"))
                value.remove(0, 5);
            else if (value.startsWith("hsf://") || value.startsWith("udf://"))
                value.remove(0, 6);
            const auto path = QDir::fromNativeSeparators(QString::fromUtf8(value));
            if (!path.isEmpty() && !path.startsWith("ioctl://")) {
                const auto relative = source.relativeFilePath(source.absoluteFilePath(path));
                if (outsideFolder(relative) || path.startsWith("<exe_path>/")) {
                    external.append(path);
                } else if (QDir::isAbsolutePath(path)) {
                    // These two fields bypass load_image_file() in config.c.
                    const bool absolute = key.endsWith("_vhd_parent") || key.endsWith("_qcow2_data_file");
                    const auto rebased  = absolute ? target.absoluteFilePath(relative) : relative;
                    line.replace(line.indexOf(value, equals + 1), value.size(), rebased.toUtf8());
                }
            }
        }
        result += line;
    }
    external.removeDuplicates();
    return result;
}

} // namespace VMManager::Storage
