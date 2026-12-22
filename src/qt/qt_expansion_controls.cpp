/*
 * 86Box    Expansion card bindings shared by Settings and the VM Manager.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_controls.hpp"

#include <86box/vid_capture.h>
#include <QCoreApplication>

namespace Expansion {

const QVector<CardBinding> &
cardBindings()
{
    // Keep the allocation order stable for machines without saved assignments.
    static const QVector<CardBinding> bindings = [] {
        QVector<CardBinding> result = {
            { CardKind::Video,       primaryVideoControl,      "pushButtonConfigureVideo",          1, "Video",             0 },
            { CardKind::Video,       "comboBoxVideoSecondary", "pushButtonConfigureVideoSecondary", 2, "Video",             1 },
            { CardKind::Video,       "comboBoxVideoThird",     "pushButtonConfigureVideoThird",     3, "Video",             2 },
            { CardKind::Video,       "comboBoxVideoFourth",    "pushButtonConfigureVideoFourth",    4, "Video",             3 },
            { CardKind::Voodoo,      voodooControl,            "pushButtonConfigureVoodoo",         0, "Voodoo",            0 },
            { CardKind::PowerVR,     "checkBoxPowerVR",        "pushButtonConfigurePowerVR",        0, "Video",             7 },
            { CardKind::IBM8514,     "checkBox8514",           "pushButtonConfigure8514",           0, "Video",             4 },
            { CardKind::Xga,         "checkBoxXga",            "pushButtonConfigureXga",            0, "Video",             5 },
            { CardKind::Da2,         "checkBoxDa2",            "pushButtonConfigureDa2",            0, "Video",             6 },
            { CardKind::Usb,         "comboBoxUsbCard",        {},                                  0, nullptr,             0 },
            { CardKind::CdInterface, "comboBoxCDInterface",    "pushButtonCDInterface",             0, "StorageController", 5 },
            { CardKind::Clock,       "comboBoxRTC",            "pushButtonConfigureRTC",            0, "IsaRtc",            0 },
            { CardKind::Post,        "checkBoxPOSTCard",       {},                                  0, nullptr,             0 },
            { CardKind::Key,         "checkBoxKeyCard",        "pushButtonConfigureKeyCard",        0, nullptr,             0 },
            { CardKind::Midi,        "checkBoxMPU401",         "pushButtonConfigureMPU401",         0, "Audio",             4 },
            { CardKind::Floppy,      "comboBoxFD",             "pushButtonFD",                      0, "StorageController", 0 }
        };
        for (int i = 1; i <= 4; ++i) {
            const auto n = QByteArray::number(i);
            result.append({ CardKind::Sound, "comboBoxSoundCard" + n, "pushButtonConfigureSoundCard" + n, i, "Audio", i - 1 });
            result.append({ CardKind::Network, "comboBoxNIC" + n, "pushButtonConf" + n, i, "NIC", i - 1 });
            result.append({ CardKind::HardDisk, "comboBoxHD" + n, "pushButtonHD" + n, i, "StorageController", i });
            result.append({ CardKind::Scsi, "comboBoxSCSI" + n, "pushButtonSCSI" + n, i, "SCSIController", i - 1 });
            result.append({ CardKind::Memory, "comboBoxMemExpCard" + n, "pushButtonConfigureMemExpCard" + n, i, "IsaMem", i - 1 });
            result.append({ CardKind::Rom, "comboBoxIsaRomCard" + n, "pushButtonConfigureIsaRomCard" + n, i, "IsaRom", i - 1 });
        }
        // Capture devices live on the Routing page and use zero-based saved IDs.
        for (int i = 0; i < CAPTURE_CARD_MAX; ++i)
            result.append({ CardKind::Capture, "captureCard" + QByteArray::number(i), {}, i + 1, nullptr, 0 });
        return result;
    }();
    return bindings;
}

const CardBinding *
cardBinding(const QByteArray &name)
{
    if (!name.isEmpty())
        for (const auto &binding : cardBindings())
            if (binding.name == name)
                return &binding;
    return nullptr;
}

const CardBinding *
managerBinding(const QString &target, int row)
{
    for (const auto &binding : cardBindings())
        if (binding.target && binding.row == row && target == QLatin1String(binding.target))
            return &binding;
    return nullptr;
}

CardStyle
cardStyle(CardKind kind)
{
    const QColor video(50, 106, 182);
    const QColor sound(127, 76, 182);
    const QColor memory(124, 98, 56);
    const QColor other(182, 91, 29);

    switch (kind) {
        case CardKind::Video:
        case CardKind::Voodoo:
        case CardKind::PowerVR:
        case CardKind::IBM8514:
        case CardKind::Xga:
        case CardKind::Da2:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Graphics"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display"), "display", video, 0 };
        case CardKind::Capture:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Video capture"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Video capture"), "record", video, 0 };
        case CardKind::Sound:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Sound"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Sound"), "sound", sound, 1 };
        case CardKind::Midi:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "MIDI"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Sound"), "midi", sound, 2 };
        case CardKind::Network:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Network"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Network"), "network", QColor(27, 128, 104) };
        case CardKind::HardDisk:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Disk controllers"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "storage_controllers", other };
        case CardKind::Scsi:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "SCSI controllers"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "scsi_controllers", other };
        case CardKind::Floppy:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Floppy controllers"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "floppy_35", other };
        case CardKind::CdInterface:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "CD-ROM interfaces"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "cdrom", other };
        case CardKind::Usb:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "USB"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "USB"), "usb_port", QColor(174, 64, 112) };
        case CardKind::Memory:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Memory"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Memory"), "memory_module", memory };
        case CardKind::Rom:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "ROM cards"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Buses and bridges"), "isa_rom", memory };
        case CardKind::Clock:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Clock cards"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Buses and bridges"), "clock_card", other };
        case CardKind::Post:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Diagnostics"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Other peripherals"), "diagnostics", other };
        case CardKind::Key:
            return { QT_TRANSLATE_NOOP("SettingsExpansion", "Other peripherals"), QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Other peripherals"), "other_peripherals", other };
    }
    Q_UNREACHABLE();
}

} // namespace Expansion
