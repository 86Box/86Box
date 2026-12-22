/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_settingsexpansion.hpp"
#include "qt_expansion_treebinding.hpp"
#include "qt_defs.hpp"
#include "qt_settings.hpp"
#include "qt_settingsmachine.hpp"
#include "qt_settingsdisplay.hpp"
#ifdef PHYSICAL_STORAGE
#    include "qt_casecooling.hpp"
#    include "qt_settings_completer.hpp"
#    include "qt_settingssound.hpp"
#endif
#include "qt_machine_selector.hpp"
#include "qt_preferences.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>

#include <QApplication>
#include <QTimer>
#include <QElapsedTimer>
#include <QPaintEvent>
#include "qt_mainwindow.hpp"
#include <QTabWidget>
#include <86box/runctl.h>
#ifdef PHYSICAL_STORAGE
#    include "../storage/physical/physical_storage.h"
extern "C" {
#    include <86box/storage_physics.h>
}
#endif
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGroupBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSet>
#include <QStandardPaths>
#include <QStyle>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QMenu>
#include <QScrollArea>
#include <QKeyEvent>
#include <QTabBar>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/cdrom_interface.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/fdc_ext.h>
#include <86box/hdd.h>
#include <86box/fdd.h>
#include <86box/cdrom.h>
#include <86box/hdc.h>
#include <86box/isamem.h>
#include <86box/isarom.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/nvr.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/scsi.h>
#include <86box/sound.h>
#include <86box/usb.h>
#include <86box/video.h>
#include <86box/vid_capture.h>
#include <86box/vid_8514a_device.h>
#include <86box/vid_xga_device.h>
#include <86box/vid_ps55da2.h>
#include <86box/isartc.h>
#include <86box/mcamem.h>
#include <86box/midi.h>
#include <86box/snd_mpu401.h>
#include <86box/novell_cardkey.h>
#include <86box/postcard.h>
#include "cpu_table.h"
#include <86box/weitek.h>
const char *machine_chipset_description(int m);
}

#include "qt_cpu_appearance.hpp"
#include "qt_pentium_stepping.hpp"
#include "qt_fpu_art.hpp"
#include "qt_slot_art.hpp"
#include "qt_board_art.hpp"
#include "qt_board_storage.hpp"
#include "qt_battery_art.hpp"
#include "qt_memory_editor.hpp"
#include "qt_card_catalog.hpp"
#include "qt_card_preview.hpp"
#include <QResource>
#include <QJsonDocument>
#include <QJsonArray>
namespace {
using Expansion::BatteryStyle;
using Expansion::Bus;
using Expansion::Physical;
using Expansion::Slot;
using DeviceLookup = const device_t *(*)(int);


constexpr int CpuRow = 0;
constexpr int MemoryRow = 1;
constexpr int FirstSlot = 2;
constexpr char voodooControl[] = "checkBoxVoodoo";
constexpr char capturePrefix[] = "captureCard";

static bool isCaptureControl(const QByteArray &control)
{
    return control.startsWith(capturePrefix);
}

static int captureControlSlot(const QByteArray &control)
{
    if (!isCaptureControl(control))
        return -1;
    bool ok = false;
    const int slot = control.mid(int(sizeof(capturePrefix) - 1)).toInt(&ok);
    return (ok && slot >= 0 && slot < CAPTURE_CARD_MAX) ? slot : -1;
}

static QString cardModelId(const QString &id)
{
    if (id!=voodoo_device.internal_name) return id;
    const auto *type=config_get_string(voodoo_device.name,"type",nullptr);
    return type && *type ? QString::fromUtf8(type) : id;
}

// Match the instance numbers used by the Display and Sound pages.
// Browsing cards must not create or migrate configuration sections.
static Expansion::CardArt::Model configuredCard(const Expansion::CardArt::Library &library,
                                              const QString &id,const QByteArray &binding,
                                              const device_t *device, const SettingsDisplay *display = nullptr)
{
    auto model=library.resolve(cardModelId(id));
    if (model.diagnostic) model.postCode=postcard_display_code();
    const auto keys=model.keys();
    if (keys.isEmpty() || !device || !device->config) return model;
    int instance=0;
    if (binding.startsWith("comboBoxSoundCard")) instance=binding.right(1).toInt();
    else if (binding=="comboBoxVideo") instance=1;
    else if (binding=="comboBoxVideoSecondary") instance=2;
    else if (binding=="comboBoxVideoThird") instance=3;
    else if (binding=="comboBoxVideoFourth") instance=4;
    if (display && binding.startsWith("comboBoxVideo"))
        instance=display->configInstance(device,instance);
    QByteArray section(device->name);
    if (instance) section+=" #"+QByteArray::number(instance);
    for (auto *option=device->config;option->type!=CONFIG_END;++option) {
        const auto key=QString::fromUtf8(option->name);
        if (!keys.contains(key)) continue;
        int value=option->default_int;
        const int type=option->type & CONFIG_TYPE_MASK;
        if (type==CONFIG_HEX16)
            value=config_get_hex16(section.data(),const_cast<char *>(option->name),value);
        else if (type==CONFIG_HEX20)
            value=config_get_hex20(section.data(),const_cast<char *>(option->name),value);
        else if (type==CONFIG_BIOS) {
            const auto *name=config_get_string(section.constData(),option->name,const_cast<char *>(option->default_string));
            value=Expansion::CardArt::biosMemory(QString::fromUtf8(name));
        } else
            value=config_get_int(section.constData(),option->name,value);
        model.setOption(key,value);
    }
    return model;
}

static bool savedVoodooSli()
{
    return config_get_int(voodoo_device.name,"sli",0)!=0;
}

static QString tr(const char *text)
{
    return QCoreApplication::translate("SettingsExpansion", text);
}

static QIcon settingsIcon(const QString &name)
{
    if (name.startsWith(":/"))
        return QIcon(name);
    return QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(name));
}

// The regular pages remain the source of device availability, instances
// and pending settings. A checkbox represents a single optional adapter.
enum class Editor { DISPLAY, PORTS, STORAGE, OTHER, SOUND, NETWORK };
struct Control {
    QByteArray name;
    QString category;
    QString icon;
    DeviceLookup lookup = nullptr;
    const device_t *single = nullptr;
    int configured = 0; // Initial value until the corresponding page is constructed.
    Editor editor;
};

static QVector<Control> cardControls(int machine)
{
    const bool mca = machine_has_bus(machine, MACHINE_BUS_MCA);
    QVector<Control> result = {
        {"comboBoxVideo", tr("Graphics"), "display", video_card_getdevice, nullptr, gfxcard[0], Editor::DISPLAY},
        {"comboBoxVideoSecondary", tr("Graphics"), "display", video_card_getdevice, nullptr, gfxcard[1], Editor::DISPLAY},
        {"comboBoxVideoThird", tr("Graphics"), "display", video_card_getdevice, nullptr, gfxcard[2], Editor::DISPLAY},
        {"comboBoxVideoFourth", tr("Graphics"), "display", video_card_getdevice, nullptr, gfxcard[3], Editor::DISPLAY},
        {voodooControl, tr("Graphics"), "display", nullptr, &voodoo_device, voodoo_enabled, Editor::DISPLAY},
        {"checkBoxPowerVR", tr("Graphics"), "display", nullptr, &powervr_pcx_device, powervr_enabled, Editor::DISPLAY},
        {"checkBox8514", tr("Graphics"), "display", nullptr, mca ? &ibm8514_mca_device : &gen8514_isa_device, ibm8514_standalone_enabled, Editor::DISPLAY},
        {"checkBoxXga", tr("Graphics"), "display", nullptr, &xga_device, xga_standalone_enabled, Editor::DISPLAY},
        {"checkBoxDa2", tr("Graphics"), "display", nullptr, &ps55da2_device, da2_standalone_enabled, Editor::DISPLAY},
        {"comboBoxUsbCard", tr("USB"), "usb_port", usb_card_get_device, nullptr, usb_card_type, Editor::PORTS},
        {"comboBoxCDInterface", tr("CD-ROM interfaces"), "cdrom", cdrom_interface_get_device, nullptr, cdrom_interface_current, Editor::STORAGE},
        {"comboBoxRTC", tr("Clock cards"), "clock_card", isartc_get_device, nullptr, isartc_type, Editor::OTHER},
        {"checkBoxPOSTCard", tr("Diagnostics"), "diagnostics", nullptr, &postcard_device, postcard_enabled, Editor::OTHER},
        {"checkBoxKeyCard", tr("Other peripherals"), "other_peripherals", nullptr, &novell_keycard_device, novell_keycard_enabled, Editor::OTHER},
        {"checkBoxMPU401", tr("MIDI"), "midi", nullptr, mca ? &mpu401_mca_device : &mpu401_device, mpu401_standalone_enable, Editor::SOUND},
    };
    // PC-98 always uses its native FDC, even with a stale PC card selection.
    if (!IS_ARCH(machine, MACHINE_PC98))
        result.append({"comboBoxFD", tr("Floppy controllers"), "floppy_35", fdc_card_getdevice, nullptr, fdc_current[0], Editor::STORAGE});
    for (int i = 1; i <= 4; ++i) {
        const auto digit = QByteArray::number(i);
        result.append({"comboBoxSoundCard" + digit, tr("Sound"), "sound", sound_card_getdevice, nullptr, sound_card_current[i-1], Editor::SOUND});
        result.append({"comboBoxNIC" + digit, tr("Network"), "network", network_card_getdevice, nullptr, net_cards_conf[i-1].device_num, Editor::NETWORK});
        result.append({"comboBoxHD" + digit, tr("Disk controllers"), "storage_controllers", hdc_get_device, nullptr, hdc_current[i-1], Editor::STORAGE});
        result.append({"comboBoxSCSI" + digit, tr("SCSI controllers"), "scsi_controllers", scsi_card_getdevice, nullptr, scsi_card_current[i-1], Editor::STORAGE});
        result.append({"comboBoxMemExpCard" + digit, tr("Memory"), "memory_module", mca ? mcamem_get_device : isamem_get_device, nullptr, mca ? mcamem_type[i-1] : isamem_type[i-1], Editor::OTHER});
        result.append({"comboBoxIsaRomCard" + digit, tr("ROM cards"), "isa_rom", isarom_get_device, nullptr, isarom_type[i-1], Editor::OTHER});
    }
    return result;
}

static const device_t *cardAt(QComboBox *combo, const Control &control, int index)
{
    if (!control.lookup || (combo && (index < 0 || !combo->itemData(index).isValid())))
        return nullptr;
    const int value = combo ? combo->itemData(index).toInt() : control.configured;
    const device_t *device = value > 0 ? control.lookup(value) : nullptr;
    if (!device || !device->internal_name || !*device->internal_name || (device->flags & DEVICE_ONBOARD))
        return nullptr;
    const QByteArray id(device->internal_name);
    return id == "internal" || id == "none" || id.contains("_onboard") ? nullptr : device;
}

static QPushButton *configButton(Settings *settings, const QByteArray &binding)
{
    QString suffix = QString::fromLatin1(binding).mid(8); // comboBox or checkBox
    if (suffix.startsWith("NIC"))
        return settings->findChild<QPushButton *>("pushButtonConf" + suffix.mid(3));
    if (suffix.startsWith("HD") || suffix.startsWith("SCSI") || suffix=="FD" || suffix=="CDInterface")
        return settings->findChild<QPushButton *>("pushButton" + suffix);
    return settings->findChild<QPushButton *>("pushButtonConfigure" + suffix);
}

static QByteArray allocationKey(const QString &id)
{
    return "slot_" + QCryptographicHash::hash(id.toUtf8(), QCryptographicHash::Sha256).toHex().left(20);
}

static QColor assignmentColor(const QByteArray &control)
{
    if (control.startsWith("comboBoxNIC"))
        return QColor(27, 128, 104);
    if (control.startsWith("comboBoxVideo") || control.contains("Voodoo") || control.contains("PowerVR") ||
        control.contains("Capture") || isCaptureControl(control) || control.contains("8514") ||
        control.contains("Xga") || control.contains("Da2"))
        return QColor(50, 106, 182);
    if (control.startsWith("comboBoxSound") || control.contains("MPU"))
        return QColor(127, 76, 182);
    if (control.startsWith("comboBoxUsb"))
        return QColor(174, 64, 112);
    if (control.startsWith("comboBoxMemExp") || control.startsWith("comboBoxIsaRom"))
        return QColor(124, 98, 56);
    return QColor(182, 91, 29);
}

#ifndef EXPANSION_BLOCK_DIAGRAM
static QPointF moveInside(const QRectF &shape, const QRectF &bounds)
{
    return {
        std::clamp(shape.left(), bounds.left(), std::max(bounds.left(), bounds.right()-shape.width()))-shape.left(),
        std::clamp(shape.top(), bounds.top(), std::max(bounds.top(), bounds.bottom()-shape.height()))-shape.top()
    };
}

static QRectF containedSlot(const QRectF &shape, const QPainterPath &board, const QRectF &bounds)
{
    const auto contains = [&board](const QRectF &area) {
        return board.contains(area.adjusted(-2, -2, 2, 2));
    };
    if (contains(shape))
        return shape;

    // Board cutouts can bisect a housing's optical projection. Keep the whole
    // connector glyph and choose the closest interior position to its center.
    for (qreal scale : {1., .80, .60, .40}) {
        QRectF candidate(QPointF(), shape.size()*scale);
        candidate.moveCenter(shape.center());
        candidate.translate(moveInside(candidate, bounds));
        if (contains(candidate))
            return candidate;
        QRectF best;
        qreal bestDistance = std::numeric_limits<qreal>::max();
        auto consider = [&](qreal x, qreal y) {
            candidate.moveTo(x, y);
            const QPointF delta = candidate.center()-shape.center();
            const qreal distance = QPointF::dotProduct(delta, delta);
            if (distance < bestDistance && contains(candidate)) {
                best = candidate;
                bestDistance = distance;
            }
        };
        const qreal right = std::max(bounds.left(), bounds.right()-candidate.width());
        const qreal bottom = std::max(bounds.top(), bounds.bottom()-candidate.height());
        for (qreal y = bounds.top(); ; y = std::min(y+5, bottom)) {
            for (qreal x = bounds.left(); ; x = std::min(x+5, right)) {
                consider(x, y);
                if (x == right)
                    break;
            }
            if (y == bottom)
                break;
        }
        if (!best.isEmpty())
            return best;
    }
    return {};
}

static void drawMemory(QPainter &p, const Expansion::Component &part, const QRectF &box, bool populated)
{
    const bool simm = part.kind.startsWith("ram_simm");
    QColor plastic(part.package.value("colour").toString());
    if (!plastic.isValid())
        plastic = simm ? QColor("#e4d9bf") : QColor("#37383f");
    p.translate(box.center());
    if (box.height() > box.width())
        p.rotate(90);
    const qreal w = std::max(box.width(),box.height());
    const qreal h = std::min(box.width(),box.height());
    p.translate(-w/2,-h/2);
    const qreal end = std::min(w*.055,h*(simm ? .52 : .89));
    const qreal span = w-2*end;
    const auto dark = plastic.darker(175);
    QLinearGradient rail(0,0,0,h);
    rail.setColorAt(0,plastic.lighter(145));
    rail.setColorAt(.18,plastic);
    rail.setColorAt(.84,plastic);
    rail.setColorAt(1,dark);
    p.fillRect(QRectF(0,0,w,h),rail);
    if (populated) {
        // Seated memory module: dark green PCB edge, DRAM packages, and closed latches.
        p.fillRect(QRectF(end, .14*h, span, .72*h), QColor("#184532"));
        p.fillRect(QRectF(end, .24*h, span, .16*h), QColor("#438d68"));
        const int chips = simm ? 8 : 9;
        for (int i = 0; i < chips; ++i)
            p.fillRect(QRectF(end + span*(i + .12)/chips, .42*h, span*.72/chips, .40*h), QColor("#1f232b"));
        for (qreal x : {0., w - end}) {
            p.fillRect(QRectF(x, 0, end, h), dark);
            p.fillRect(QRectF(x + .12*end, .12*h, .76*end, .76*h),
                       simm ? QColor("#c8c2b2") : QColor("#f2ecda"));
        }
        return;
    }
    const int count = simm ? (part.kind.contains("30") ? 30 : 72) : 84;
    Expansion::drawContactBank(p,QRectF(end,0,span,h),count,plastic,.18);
    auto key = [&](qreal pos) {
        p.fillRect(QRectF(end+pos*span-h*.085,h*.14,h*.17,h*.72),plastic);
    };
    if (!simm && (part.kind.contains("168") || part.kind=="ram_dimm"))
        key(.18);
    if (part.kind!="ram_simm30")
        key(.5);
    for (qreal x : {0.,w-end}) {
        p.fillRect(QRectF(x,0,end,h),dark);
        p.fillRect(QRectF(x+.07*end,.08*h,.86*end,.84*h),
                   simm ? QColor("#aaa492") : QColor("#eee7d4"));
        p.fillRect(QRectF(x+.14*end,.12*h,.72*end,.12*h),QColor("#fffdf2"));
        p.fillRect(QRectF(x+.21*end,.69*h,.58*end,.09*h),QColor("#938b7c"));
    }
}

static void drawBoardConnector(QPainter &p, const QJsonObject &package, const QRectF &box)
{
    const int count = package.value("contacts").toInt();
    if (count < 1 || count > 256)
        return;
    const auto style = package.value("style").toString();
    const bool power = style == "power";
    const auto w = std::max(box.width(),box.height()), h = std::min(box.width(),box.height());
    p.translate(box.center());
    if (box.height() > box.width())
        p.rotate(90);
    p.translate(-w/2,-h/2);
    if (style == "edge") {
        const QColor shell("#7c4937");
        p.fillRect(QRectF(0,0,w,h),shell.darker(175));
        p.fillRect(QRectF(.08*h,.08*h,w-.16*h,h*.84),shell);
        Expansion::drawContactBank(p,QRectF(.38*h,.1*h,w-.76*h,.8*h),count,shell,.24);
        return;
    }
    const qreal pitch = w/count;
    p.fillRect(QRectF(0,0,w,h),power ? QColor("#dfdac6") : QColor("#292729"));
    for (int i = 0; i < count; ++i) {
        const auto x = (i+.5)*pitch;
        if (power) {
            p.fillRect(QRectF(x-.4*pitch,.12*h,.8*pitch,.68*h),QColor("#857b69"));
            p.fillRect(QRectF(x-.19*pitch,.35*h,.38*pitch,.46*h),QColor("#e6cca2"));
        } else {
            for (auto y : {.25*h,.75*h}) {
                p.fillRect(QRectF(x-.3*pitch,y-.3*pitch,.6*pitch,.6*pitch),QColor("#131419"));
                p.fillRect(QRectF(x-.15*pitch,y-.15*pitch,.3*pitch,.3*pitch),QColor("#dcbd74"));
            }
        }
    }
}
#endif

static BatteryStyle defaultBatteryStyleForMachine(int machineId)
{
    if (machineId < 0)
        return BatteryStyle::CoinCell;
    if (machine_has_bus(machineId, MACHINE_BUS_MCA))
        return BatteryStyle::LithiumCylinder;
    const int t = machines[machineId].type;
    const QString nm = QString::fromUtf8(machines[machineId].internal_name ? machines[machineId].internal_name : "");
    if (t == MACHINE_TYPE_286 && (nm.startsWith("ibmat") || nm == "ibmxt286"))
        return BatteryStyle::ExternalPack;
    if (t >= MACHINE_TYPE_286 && t <= MACHINE_TYPE_386DX)
        return BatteryStyle::VartaGreen;
    if (t >= MACHINE_TYPE_386DX_486 && t <= MACHINE_TYPE_SOCKET3)
        return BatteryStyle::VartaBlue;
    if (t == MACHINE_TYPE_SOCKET3_PCI || t == MACHINE_TYPE_SOCKET4 || t == MACHINE_TYPE_SOCKET4_5)
        return BatteryStyle::DallasRtc;
    return BatteryStyle::CoinCell;
}

static bool isBatteryRtcComponent(const Expansion::Component &part)
{
    if (part.type == Expansion::Part::Battery)
        return true;
    if (part.kind == "rtc_cmos") {
        const QString s = (part.label + ' ' + part.model).toLower();
        return s.contains("dallas") || s.contains("ds128") || s.contains("odin") ||
               s.contains("benchmarq") || s.contains("bq328");
    }
    return false;
}

static BatteryStyle batteryStyleFor(const Expansion::Component &part, int machineId, const QString &overrideKey = {})
{
    if (overrideKey == "coin")        return BatteryStyle::CoinCell;
    if (overrideKey == "varta_blue" || overrideKey == "varta") return BatteryStyle::VartaBlue;
    if (overrideKey == "varta_green") return BatteryStyle::VartaGreen;
    if (overrideKey == "varta_mempac") return BatteryStyle::VartaMempac;
    if (overrideKey == "dallas")      return BatteryStyle::DallasRtc;
    if (overrideKey == "lithium")     return BatteryStyle::LithiumCylinder;
    if (overrideKey == "external")    return BatteryStyle::ExternalPack;

    const QString s = (part.kind + ' ' + part.label + ' ' + part.model).toLower();
    if (part.kind == "battery_varta_mempac" || s.contains("mempac"))
        return BatteryStyle::VartaMempac;
    if (part.kind == "battery_varta_green" || s.contains("v80h") || s.contains("nimh"))
        return BatteryStyle::VartaGreen;
    if (part.kind == "battery_varta" || part.kind == "battery_varta_blue" ||
        s.contains("varta") || s.contains("barrel") || s.contains("nicd") || s.contains("60dk") || s.contains("v60r"))
        return BatteryStyle::VartaBlue;
    if (part.kind == "battery_dallas" || s.contains("dallas") || s.contains("ds128") ||
        s.contains("odin") || s.contains("benchmarq") || s.contains("bq328"))
        return BatteryStyle::DallasRtc;
    if (part.kind == "battery_lithium" || part.kind == "battery_cylinder" ||
        s.contains("tadiran") || s.contains("saft") || s.contains("axial") || s.contains("cylinder") || s.contains("1/2aa"))
        return BatteryStyle::LithiumCylinder;
    if (part.kind == "battery_external" || s.contains("external") || s.contains("pack") ||
        s.contains("4.5v") || s.contains("6v"))
        return BatteryStyle::ExternalPack;
    if (part.kind == "coin_cell_holder" || s.contains("cr2032") || s.contains("coin"))
        return BatteryStyle::CoinCell;
    return defaultBatteryStyleForMachine(machineId);
}

static QString batteryStyleName(BatteryStyle style)
{
    switch (style) {
        case BatteryStyle::CoinCell:        return QCoreApplication::translate("SettingsExpansion", "CR2032 coin cell");
        case BatteryStyle::VartaBlue:       return QCoreApplication::translate("SettingsExpansion", "Varta 3/60DK (Blue NiCd)");
        case BatteryStyle::VartaGreen:      return QCoreApplication::translate("SettingsExpansion", "Varta 3/V80H (Green NiMH)");
        case BatteryStyle::VartaMempac:     return QCoreApplication::translate("SettingsExpansion", "Varta Mempac 3.6V");
        case BatteryStyle::DallasRtc:       return QCoreApplication::translate("SettingsExpansion", "Dallas DS12887 RTC");
        case BatteryStyle::LithiumCylinder: return QCoreApplication::translate("SettingsExpansion", "3.6V Lithium cylinder");
        case BatteryStyle::ExternalPack:    return QCoreApplication::translate("SettingsExpansion", "External 6V battery pack");
    }
    return QCoreApplication::translate("SettingsExpansion", "CR2032 coin cell");
}

#ifndef EXPANSION_BLOCK_DIAGRAM
static void drawComponent(QPainter &ink, const Expansion::Component &part, const QPolygonF &polygon,
                          const QPalette &palette, const Expansion::BoardArt &art, bool populated = false,
                          BatteryStyle batteryStyle = BatteryStyle::CoinCell)
{
    using Expansion::Part;
    const auto box = polygon.boundingRect();
    if (!std::isfinite(box.width()) || !std::isfinite(box.height()) ||
        box.width()>ink.viewport().width()*2 || box.height()>ink.viewport().height()*2)
        return;
    if (part.package.value("template").toBool()) {
        auto body=box;
        const bool rotate=part.type==Part::Port && part.rotation>0;
        if (rotate) {
            ink.save();
            ink.translate(box.center());
            ink.rotate(part.rotation);
            if (part.rotation%180) body.setSize(box.size().transposed());
            body.moveCenter({0,0});
        }
        const bool drawn=Expansion::Templates::drawConnector(ink,body,part.kind);
        if (rotate) ink.restore();
        if (drawn) return;
    }
    const bool dark = palette.color(QPalette::Base).lightness() < 128;
    QColor edge = dark ? QColor(165,186,192) : QColor(89,107,114);
    QColor fill = dark ? QColor(75,90,98) : QColor(182,197,201);
    if (part.type == Part::Memory) {
        edge = QColor("#121518");
        fill = part.package.value("colour").toString("#36383a");
        if (!fill.isValid()) fill=QColor("#36383a");
    }
    ink.save();
    ink.setPen(QPen(edge,.8));
    ink.setBrush(fill);
    if (part.kind=="board_connector") {
        drawBoardConnector(ink,part.package,box);
    } else if (isBatteryRtcComponent(part)) {
        Expansion::drawBattery(ink, box, batteryStyle, populated);
    } else if (part.type==Part::Chip && (part.label.contains("heatsink", Qt::CaseInsensitive) ||
                                       part.model.contains("heatsink", Qt::CaseInsensitive))) {
        ink.translate(box.topLeft());
        ink.scale(box.width()/38.,box.height()/38.);
        ink.fillRect(QRectF(0,0,38,38),QColor("#24272b"));
        ink.translate(1,1);
        ProcessorArt::Cooling::fins(ink,36,36,false);
    } else if (part.type==Part::Chip) {
        art.drawLogic(ink,part,box);
    } else if (part.type==Part::Memory && part.kind=="ram_dip_socket" && populated) {
        Expansion::drawPackage(ink,box,"dip",16,part.rotation,0);
    } else if (part.type==Part::Memory && part.kind!="ram_dip_socket") {
        drawMemory(ink,part,box,populated);
    } else {
        ink.drawPolygon(polygon);
        QPainterPath clip;
        clip.addPolygon(polygon);
        ink.setClipPath(clip,Qt::IntersectClip);
        if (part.type==Part::Memory && part.kind=="ram_dip_socket") {
            ink.translate(box.center());
            if (box.width()>box.height()) ink.rotate(90);
            double w=std::min(box.width(),box.height()),h=std::max(box.width(),box.height());
            ink.fillRect(QRectF(-w*.26,-h*.4,w*.52,h*.80),QColor("#181d21"));
            for (int j=0;j<8;++j)
                for (auto x:{-w*.42,w*.30})
                    ink.fillRect(QRectF(x,h*((j+.5)/8.-.5)-.55,w*.12,1.1),QColor("#b7aea0"));
        }
    }
    ink.restore();
}


#endif

struct Block {
    QString label, detail, icon;
    int page=-1;
    int driveChannel=-1;
};
}

struct ChipsetIcs {
    QString northbridge;
    QString southbridge;
    QString family;
};

static ChipsetIcs chipsetParts(int machineId)
{
    ChipsetIcs ics;
    if (const char *cs = machine_chipset_description(machineId); cs && *cs) {
        ics.family = QString::fromUtf8(cs);
        const QString fl = ics.family.toLower();
        if (fl == "none" || fl == "discrete" || fl == "proprietary")
            ics.family.clear();
    }
    switch (machine_get_chipset(machineId)) {
        case MACHINE_CHIPSET_ALI_ALADDIN_IV_PLUS:  ics.northbridge = "ALi M1531";     ics.southbridge = "ALi M1543";      break;
        case MACHINE_CHIPSET_ALI_ALADDIN_V:        ics.northbridge = "ALi M1541";     ics.southbridge = "ALi M1543C";     break;
        case MACHINE_CHIPSET_ALI_ALADDIN_PRO_II:   ics.northbridge = "ALi M1621";     ics.southbridge = "ALi M1543C";     break;
        case MACHINE_CHIPSET_ALI_M1489:            ics.northbridge = "ALi M1489";     ics.southbridge = "ALi M1487";      break;
        case MACHINE_CHIPSET_CYRIX_CX5530:         ics.northbridge = "Cyrix MediaGX"; ics.southbridge = "Cyrix CS5530";   break;
        case MACHINE_CHIPSET_INTEL_420TX:          ics.northbridge = "Intel 82424TX"; ics.southbridge = "Intel 82378IB";  break;
        case MACHINE_CHIPSET_INTEL_420ZX:          ics.northbridge = "Intel 82424ZX"; ics.southbridge = "Intel 82378ZB";  break;
        case MACHINE_CHIPSET_INTEL_420EX:          ics.northbridge = "Intel 82425EX"; ics.southbridge = "Intel 82426EX";  break;
        case MACHINE_CHIPSET_INTEL_430LX:          ics.northbridge = "Intel 82434LX"; ics.southbridge = "Intel 82378ZB";  break;
        case MACHINE_CHIPSET_INTEL_430NX:          ics.northbridge = "Intel 82434NX"; ics.southbridge = "Intel 82378ZB";  break;
        case MACHINE_CHIPSET_INTEL_430FX:          ics.northbridge = "Intel 82437FX"; ics.southbridge = "Intel 82371FB";  break;
        case MACHINE_CHIPSET_INTEL_430HX:          ics.northbridge = "Intel 82439HX"; ics.southbridge = "Intel 82371SB";  break;
        case MACHINE_CHIPSET_INTEL_430VX:          ics.northbridge = "Intel 82437VX"; ics.southbridge = "Intel 82371SB";  break;
        case MACHINE_CHIPSET_INTEL_430TX:          ics.northbridge = "Intel 82439TX"; ics.southbridge = "Intel 82371AB";  break;
        case MACHINE_CHIPSET_INTEL_450KX:          ics.northbridge = "Intel 82454KX"; ics.southbridge = "Intel 82378ZB";  break;
        case MACHINE_CHIPSET_INTEL_450GX:          ics.northbridge = "Intel 82454GX"; ics.southbridge = "Intel 82378ZB";  break;
        case MACHINE_CHIPSET_INTEL_440FX:          ics.northbridge = "Intel 82441FX"; ics.southbridge = "Intel 82371SB";  break;
        case MACHINE_CHIPSET_INTEL_440EX:          ics.northbridge = "Intel 82443EX"; ics.southbridge = "Intel 82371EB";  break;
        case MACHINE_CHIPSET_INTEL_440LX:          ics.northbridge = "Intel 82443LX"; ics.southbridge = "Intel 82371AB";  break;
        case MACHINE_CHIPSET_INTEL_440BX:          ics.northbridge = "Intel 82443BX"; ics.southbridge = "Intel 82371EB";  break;
        case MACHINE_CHIPSET_INTEL_440ZX:          ics.northbridge = "Intel 82443ZX"; ics.southbridge = "Intel 82371EB";  break;
        case MACHINE_CHIPSET_INTEL_440GX:          ics.northbridge = "Intel 82443GX"; ics.southbridge = "Intel 82371EB";  break;
        case MACHINE_CHIPSET_OPTI_547:             ics.northbridge = "OPTi 82C547";   ics.southbridge = "OPTi 82C822";    break;
        case MACHINE_CHIPSET_OPTI_571:             ics.northbridge = "OPTi 82C571";   ics.southbridge = "OPTi 82C572";    break;
        case MACHINE_CHIPSET_OPTI_597:             ics.northbridge = "OPTi 82C597";   ics.southbridge = "OPTi 82C596";    break;
        case MACHINE_CHIPSET_OPTI_VIPER:           ics.northbridge = "OPTi 82C557";   ics.southbridge = "OPTi 82C558";    break;
        case MACHINE_CHIPSET_SIS_496:              ics.northbridge = "SiS 85C496";    ics.southbridge = "SiS 85C497";     break;
        case MACHINE_CHIPSET_SIS_501:              ics.northbridge = "SiS 85C501";    ics.southbridge = "SiS 85C503";     break;
        case MACHINE_CHIPSET_SIS_5501:             ics.northbridge = "SiS 5501";      ics.southbridge = "SiS 85C503";     break;
        case MACHINE_CHIPSET_SIS_5511:             ics.northbridge = "SiS 5511";      ics.southbridge = "SiS 5513";       break;
        case MACHINE_CHIPSET_SIS_5571:             ics.northbridge = "SiS 5571";      ics.southbridge = "SiS 5513";       break;
        case MACHINE_CHIPSET_SIS_5581:             ics.northbridge = "SiS 5581";      ics.southbridge = "SiS 5582";       break;
        case MACHINE_CHIPSET_SIS_5591:             ics.northbridge = "SiS 5591";      ics.southbridge = "SiS 5595";       break;
        case MACHINE_CHIPSET_SIS_5600:             ics.northbridge = "SiS 5600";      ics.southbridge = "SiS 5595";       break;
        case MACHINE_CHIPSET_SIS_530:              ics.northbridge = "SiS 530";       ics.southbridge = "SiS 5595";       break;
        case MACHINE_CHIPSET_SIS_620:              ics.northbridge = "SiS 620";       ics.southbridge = "SiS 5595";       break;
        case MACHINE_CHIPSET_SMSC_VICTORYBX_66:    ics.northbridge = "Intel 82443BX"; ics.southbridge = "SMSC SLC90E66";  break;
        case MACHINE_CHIPSET_UMC_UM8881:           ics.northbridge = "UMC UM8881F";   ics.southbridge = "UMC UM8886BF";   break;
        case MACHINE_CHIPSET_UMC_UM8890BF:         ics.northbridge = "UMC UM8890BF";  ics.southbridge = "UMC UM8886AF";   break;
        case MACHINE_CHIPSET_VIA_VT82C496G:        ics.northbridge = "VIA VT82C496G"; ics.southbridge = "VIA VT82C505";   break;
        case MACHINE_CHIPSET_VIA_APOLLO_VPX:       ics.northbridge = "VIA VT82C585";  ics.southbridge = "VIA VT82C586B";  break;
        case MACHINE_CHIPSET_VIA_APOLLO_VP3:       ics.northbridge = "VIA VT82C597";  ics.southbridge = "VIA VT82C586B";  break;
        case MACHINE_CHIPSET_VIA_APOLLO_MVP3:      ics.northbridge = "VIA VT82C598";  ics.southbridge = "VIA VT82C586B";  break;
        case MACHINE_CHIPSET_VIA_APOLLO_PRO:       ics.northbridge = "VIA VT82C691";  ics.southbridge = "VIA VT82C596A";  break;
        case MACHINE_CHIPSET_VIA_APOLLO_PRO_133:   ics.northbridge = "VIA VT82C693A"; ics.southbridge = "VIA VT82C596B";  break;
        case MACHINE_CHIPSET_VIA_APOLLO_PRO_133A:  ics.northbridge = "VIA VT82C694X"; ics.southbridge = "VIA VT82C686B";  break;
        case MACHINE_CHIPSET_VLSI_SUPERCORE:       ics.northbridge = "VLSI VL82C594"; ics.southbridge = "VLSI VL82C595";  break;
        case MACHINE_CHIPSET_VLSI_WILDCAT:         ics.northbridge = "VLSI VL82C591"; ics.southbridge = "VLSI VL82C593";  break;
        default: break;
    }
    if (ics.northbridge.isEmpty() && !ics.family.isEmpty())
        ics.northbridge = ics.family;
    return ics;
}

static bool isEstimatedChipLabel(const QString &label)
{
    const QString l = label.trimmed().toLower();
    if (l.isEmpty() || l.contains("estimated"))
        return true;
    if (l == "ic chip" || l == "chipset" || l == "northbridge" || l == "southbridge" ||
        l == "system logic" || l == "integrated circuit")
        return true;
    if (l.endsWith(" northbridge") || l.endsWith(" southbridge")) {
        const QString prefix = l.section(' ', 0, -2).trimmed();
        bool hasDigit = false;
        for (const QChar &ch : prefix)
            if (ch.isDigit()) { hasDigit = true; break; }
        if (!hasDigit)
            return true;
    }
    return false;
}

static QString resolvedChipLabel(const Expansion::Component &part, const ChipsetIcs &ics)
{
    if (!isEstimatedChipLabel(part.label))
        return part.label;
    if (part.kind == "chipset_northbridge")
        return !ics.northbridge.isEmpty() ? ics.northbridge : (!ics.family.isEmpty() ? ics.family : part.label);
    if (part.kind == "chipset_southbridge")
        return !ics.southbridge.isEmpty() ? ics.southbridge : (!ics.family.isEmpty() ? ics.family : part.label);
    if (part.kind == "chipset_generic")
        return !ics.family.isEmpty() ? ics.family : part.label;
    return part.label;
}

class ExpansionPreview : public QFrame {
public:
    explicit ExpansionPreview(QWidget *parent) : QFrame(parent)
    {
        setMinimumSize(226,320);
        setObjectName("expansionBoardPreview");
        setAccessibleName(tr("Motherboard diagram"));
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }

    Expansion::Layout ownedLayout;
    QByteArray fanId;
#ifdef PHYSICAL_STORAGE
    QRectF fanBox;
    QRect rotorArea;
    QRegion rotorClip;
    int fanWidth=0;
    bool showCooler=true;
    double fanAngle=0;
#endif
    const Expansion::Layout *layout=nullptr;
    QVector<Block> blocks;
    QStringList tips;
    QVector<QColor> occupied;
    QVector<Physical> cardEdges;
    const Expansion::CardArt::Library cardLibrary;
    QVector<Expansion::CardArt::Model> cardModels;
    int selected=-1, hovered=-1, memoryCount=0;
    Expansion::Memory::Population memoryBanks;
    QByteArray memoryConfig, savedMemoryConfig;
    Expansion::Memory::Profiles profiles, savedProfiles;
    QJsonObject memoryHints;
    bool mainBoard=true;
    unsigned cpuPackage=0;
    QString cpuId,cpuVendor,cpuSpeed,chipsetHint,boardStamp;
    ChipsetIcs chipsetIcs;
    int machineId=-1;
    bool batteryRemoved=false;
    const pentium_step_t *stepping=nullptr;

    QString processorFinish() const
    {
        if (stepping) return QString::fromLatin1(stepping->finish);
        return appearances.value(ProcessorArt::finishKey(cpuId,cpuSpeed));
    }
    QHash<QString,QString> appearances,savedAppearances;
    QPushButton *toggleSocket=nullptr;
    int primary=-1;
    bool socketOnly=false;
    int dragSource=-1, dragTarget=-1;
    QPoint dragStart;
    bool dragging=false;
    std::function<void(int, const QPoint &)> contextMenu;
    std::function<bool(int)> canDragSlot;
    std::function<bool(int, int)> canDropSlot;
    std::function<void(int, int)> dropSlot;
#ifndef EXPANSION_BLOCK_DIAGRAM
    const Expansion::BoardArt boardArt;
    QHash<int,QRectF> chipAreas;
    QHash<int,QRectF> bracketAreas;
    QLabel *connectionText=nullptr;
    QVector<int> peers;

    QString endpoint(int row) const
    {
        if (row<blockStart()) {
            const int i=row-FirstSlot;
            return tr("Slot %1").arg(layout->slotNumber(i));
        }
        const auto &part=layout->components[row-blockStart()];
        if (part.kind=="chipset_northbridge") return !chipsetIcs.northbridge.isEmpty() ? chipsetIcs.northbridge : tr("Northbridge");
        if (part.kind=="chipset_southbridge") return !chipsetIcs.southbridge.isEmpty() ? chipsetIcs.southbridge : tr("Southbridge");
        if (part.type==Expansion::Part::Cpu) return tr("Processor");
        return part.label;
    }

    void clearConnection()
    {
        peers.clear();
        connectionText->clear();
    }
#endif
    const ProcessorArt::Catalog catalog;
    const ProcessorArt::Fpu::Library coprocessors;
    ProcessorArt::Fpu::Package x87,weitek;
    QString machineName;

    ProcessorArt::Fpu::Package companion(const QString &kind) const
    {
        if (kind=="fpu_"+x87.kind) return x87;
        if (kind=="fpu_"+weitek.kind) return weitek;
        return {};
    }
    const ProcessorArt::Model &modelFor(const Expansion::Component &part) const
    {
        const auto kind=part.kind=="cpu_socket" ? Expansion::schematicCpuKind(machineName,cpuId) : part.kind;
        // During machine changes the CPU chooser can still be empty or
        // refer to the previous board. Size the bare socket from this board.
        const auto supported=unsigned(part.package.value("cpu_packages").toInt());
        const auto package=supported && !(supported & cpuPackage) ? supported : cpuPackage;
        return catalog.resolve(kind,package,cpuId,processorFinish());
    }
    std::function<void(int)> activate;

    QStringList captions;
    std::function<void(int)> navigate;

    int blockStart() const { return FirstSlot+layout->connectors.size(); }

protected:
#ifndef EXPANSION_BLOCK_DIAGRAM
    static int paintLayer(const Expansion::Component &part) {
        switch (part.type) {
            case Expansion::Part::Hole: case Expansion::Part::Chip: return 0;
            case Expansion::Part::Memory: return 2;
            case Expansion::Part::Cpu: return 3;
            default: return 1;
        }
    }

    // All screen geometry and pointer targets use the same transform.
    void paintEvent(QPaintEvent *event) override
    {
#ifdef PHYSICAL_STORAGE
        // Normal repaints (including hover, resize and selection) rebuild
        // geometry. A rotor-only tick leaves every hit area intact.
        if (!rotorClip.isEmpty() && event->region()==rotorClip) {
            QPainter ink(this);
            ink.setClipRegion(rotorClip);
            CoolingArt::paintRotor(ink,fanBox,fanId,fanWidth,fanAngle);
            return;
        }
        fanBox={};
        rotorArea={};
        rotorClip={};
#else
        Q_UNUSED(event)
#endif
        hitAreas.clear();
        chipAreas.clear();
        bracketAreas.clear();
        labels.clear();
        if (!layout || layout->outline.size()<3) return;
        hitAreas.resize(tips.size());
        const QRectF bounds=layout->outline.boundingRect();
        int margin=9;
#ifdef EXPANSION_CALLOUTS
        if (expansion_labels)
            margin=std::clamp(width()/6,92,128);
#endif
        const QRectF area=QRectF(rect()).adjusted(margin,9,-margin,-9);
        if (bounds.isEmpty() || area.isEmpty()) return;
        QTransform placement;
        placement.translate(area.center().x(),area.center().y());
        auto scale=std::min(area.width()/bounds.width(),area.height()/bounds.height());
        if (!mainBoard)
            scale=std::min(scale,2.35);
        placement.scale(scale,scale);
        placement.translate(-bounds.center().x(),-bounds.center().y());
        QPainterPath edge;
        edge.addPolygon(placement.map(layout->outline));
        edge.closeSubpath();
        QPainter ink(this);
        ink.setRenderHint(QPainter::Antialiasing);
        const bool dark=palette().color(QPalette::Base).lightness()<128;
        // Subtle drop shadow for physical board depth.
        ink.save();
        ink.setPen(Qt::NoPen);
        ink.setBrush(QColor(0, 0, 0, dark ? 95 : 45));
        ink.drawPath(edge.translated(3, 4));
        ink.restore();
        ink.setPen(QPen(dark ? QColor("#829896") : QColor("#7b8b89"),1.2));
        const QColor pcbColor(layout->pcbColour);
        ink.setBrush(pcbColor.isValid()?pcbColor:QColor("#476b5d"));
        ink.drawPath(edge);
        ink.setClipPath(edge);

        // Preserve the model's indices. Paint low packages first, then
        // connectors, populated memory and CPU coolers, then plug-in cards.
        QRectF cooler;
        QVector<int> order;
        order.reserve(layout->components.size());
        for (int pass=0;pass<4;++pass)
            for (int i=0;i<layout->components.size();++i)
                if (paintLayer(layout->components[i])==pass) order.append(i);
        for (int i : order) {
            const auto &part=layout->components[i];
            auto poly=placement.map(part.footprint);
            if (poly.isEmpty()) continue;
            const int row=blockStart()+i;
            QRectF body=poly.boundingRect().intersected(edge.boundingRect());
            if (body.isEmpty()) continue;
            if (part.type==Expansion::Part::Memory && part.kind!="ram_dip_socket" &&
                !part.package.value("fixed_size").toBool()) {
                const double pad=std::min(3.,.02*std::max(body.width(),body.height()));
                if (body.width()>body.height()) body.adjust(pad,0,-pad,0);
                else body.adjust(0,pad,0,-pad);
                poly=QPolygonF(body);
            }
            if (part.type==Expansion::Part::Cpu) {
                const auto &model=modelFor(part);
                if (part.kind=="cpu_socket" && layout->metric) {
                    const auto center=body.center();
                    const auto factor=std::min({scale,body.width()/model.w,body.height()/model.h});
                    body.setSize({factor*model.w,factor*model.h});
                    body.moveCenter(center);
                }
                const bool sideways=(model.pins==237 || model.pins==238) && part.rotation>=0 && part.rotation%90==0
                    ? part.rotation%180!=0 : body.width()>body.height()*1.08 && model.h>model.w;
                QSizeF package(sideways ? model.h : model.w,sideways ? model.w : model.h);
                package.scale(body.size(),Qt::KeepAspectRatio);
                const auto center=body.center();
                body.setSize(package);
                body.moveCenter(center);
                const bool empty=socketOnly || cpuId.isEmpty() || i!=primary;
                const auto finish=processorFinish();
                [[maybe_unused]] const auto packageCenter=ProcessorArt::draw(ink,body,model,cpuId,cpuVendor,empty,pcbColor,cpuSpeed,finish,part.rotation);
#ifdef PHYSICAL_STORAGE
                if (fanWidth && showCooler && !empty && model.style!=ProcessorArt::Cartridge) {
                    fanBox=ProcessorArt::Cooling::socketSink(ink,body,packageCenter,model,fanId,fanWidth);
                    rotorArea=CoolingArt::paintRotor(ink,fanBox,fanId,fanWidth,fanAngle);
                    if (!edge.contains(QRectF(rotorArea))) rotorArea={};
                    rotorClip=QRegion(rotorArea);
                }
#endif
                if (model.style==ProcessorArt::Cartridge && !empty) {
                    // A tall retention assembly can overhang the low ICs.
                    const bool vertical=body.height()>body.width();
                    const auto axis=[vertical](QPointF p) { return vertical ? p.x() : p.y(); };
                    QRectF memory;
                    for (const auto &other : layout->components)
                        if (other.type==Expansion::Part::Memory)
                            memory=memory.united(placement.map(other.footprint).boundingRect());
                    const bool towardRam=!memory.isEmpty() && axis(memory.center())>axis(body.center());
                    for (bool reverse : {towardRam,!towardRam}) {
                        auto sink=ProcessorArt::Cooling::footprint(body,model,finish,reverse);
                        const auto depth=vertical ? sink.width() : sink.height();
                        auto limit=[&](QRectF obstacle) {
                            obstacle.adjust(-2,-2,2,2);
                            if (sink.isEmpty() || !sink.intersects(obstacle)) return;
                            if (vertical) {
                                if (reverse) sink.setRight(obstacle.left());
                                else sink.setLeft(obstacle.right());
                            } else {
                                if (reverse) sink.setBottom(obstacle.top());
                                else sink.setTop(obstacle.bottom());
                            }
                        };
                        for (const auto &other : layout->connectors)
                            limit(placement.map(other.footprint).boundingRect());
                        for (const auto &other : layout->components)
                            if (&other!=&part && other.type!=Expansion::Part::Chip && other.type!=Expansion::Part::Hole)
                                limit(placement.map(other.footprint).boundingRect());
                        if ((vertical ? sink.width() : sink.height())<depth*.30 ||
                            !edge.contains(sink.adjusted(-1,-1,1,1))) continue;
                        ProcessorArt::Cooling::top(ink,sink,model,finish,reverse,fanId);
                        cooler=sink;
                        break;
                    }
                }
                if (model.style==ProcessorArt::Cartridge)
                    ProcessorArt::Cooling::retention(ink,body,model,empty);
            } else if (part.kind.startsWith("fpu_")) {
                const auto chip=companion(part.kind);
                const auto key=part.kind.mid(4);
                if (!chip.id.isEmpty())
                    ProcessorArt::Fpu::draw(ink,body,chip,catalog,part.rotation);
                else if (key=="pga121" || key=="pga142" || key=="pga169")
                    ProcessorArt::Fpu::emptyPga(ink,body,key,part.rotation);
                else
                    ProcessorArt::draw(ink,body,catalog.resolve(key,0,{}),{},{},true,pcbColor,{},{},part.rotation);
            } else if (part.kind=="socket_pga") {
                if (!ProcessorArt::Early::measuredPga(ink,body,part.package.value("pga").toObject()))
                    continue;
            } else if (part.kind=="riser_socket") {
                slotArt.draw(ink,body,{},QColor(),part.model);
            } else {
                const bool isBatt = isBatteryRtcComponent(part);
                const bool isPopulated = isBatt ? !batteryRemoved : memoryBanks.capacityKiB.value(i) > 0;
                const BatteryStyle bStyle = isBatt ? batteryStyleFor(part, machineId, appearances.value(QStringLiteral("battery_style")))
                                                   : BatteryStyle::CoinCell;
                drawComponent(ink,part,poly,palette(),boardArt,isPopulated,bStyle);
                if (part.type==Expansion::Part::Chip && !isBatt &&
                    part.package.value("finish").toString()!="round_slug" &&
                    !part.label.contains("heatsink",Qt::CaseInsensitive) &&
                    !part.model.contains("heatsink",Qt::CaseInsensitive) &&
                    body.width()>=24 && body.height()>=16) {
                    QString silk = resolvedChipLabel(part, chipsetIcs);
                    if (isEstimatedChipLabel(silk)) {
                        const QString mLower = part.model.trimmed().toLower();
                        if (!mLower.isEmpty() && !mLower.startsWith("qfp") && !mLower.startsWith("pqfp") &&
                            !mLower.startsWith("tqfp") && !mLower.startsWith("bga") && !mLower.startsWith("dip") &&
                            !mLower.startsWith("plcc") && !mLower.startsWith("soic") && mLower!="unknown" && mLower!="ic")
                            silk = part.model.section('_',0,0);
                        else
                            silk.clear();
                    }
                    silk = silk.section(" (", 0, 0).trimmed();
                    if (!silk.isEmpty()) {
                        const QRectF inset = body.adjusted(std::max(3.0, body.width()*0.13),
                                                           std::max(3.0, body.height()*0.13),
                                                           -std::max(3.0, body.width()*0.13),
                                                           -std::max(3.0, body.height()*0.13));
                        QStringList candidates;
                        if (silk.contains(' ')) {
                            const QString first = silk.section(' ', 0, 0);
                            const QString rest  = silk.section(' ', 1).trimmed();
                            candidates << (first + '\n' + rest);
                            if (!rest.isEmpty())
                                candidates << rest;
                        }
                        candidates << silk;

                        ink.save();
                        ink.setClipRect(inset);
                        QFont sf = font();
                        sf.setBold(true);
                        const int maxPx = std::clamp(int(std::min(body.width(), body.height()) * 0.22), 6, 9);
                        QString chosen;
                        int chosenPx = 0;
                        for (const QString &cand : candidates) {
                            const QStringList lines = cand.split('\n');
                            for (int px = maxPx; px >= 6; --px) {
                                sf.setPixelSize(px);
                                const QFontMetricsF fm(sf);
                                qreal maxW = 0;
                                for (const QString &ln : lines)
                                    maxW = std::max(maxW, fm.horizontalAdvance(ln));
                                const qreal totalH = fm.lineSpacing() * lines.size();
                                if (maxW <= inset.width() + 0.5 && totalH <= inset.height() + 1.0) {
                                    chosen = cand;
                                    chosenPx = px;
                                    break;
                                }
                            }
                            if (!chosen.isEmpty())
                                break;
                        }
                        if (!chosen.isEmpty()) {
                            sf.setPixelSize(chosenPx);
                            ink.setFont(sf);
                            ink.setPen(QColor(225, 230, 234, 185));
                            ink.drawText(inset, Qt::AlignCenter, chosen);
                        }
                        ink.restore();
                    }
                }
            }
            if (part.kind=="chipset_northbridge" || part.kind=="chipset_southbridge")
                chipAreas.insert(row,body);
            else hitAreas[row]=body;
        }
        const auto interior=edge.boundingRect().adjusted(3,3,-3,-3);
        for (int i=0;i<layout->connectors.size();++i) {
            auto body=placement.map(layout->connectors[i].footprint).boundingRect();
            const auto center=body.center();
            if (body.width()>body.height()) body.setHeight(std::max(7.,body.height()));
            else body.setWidth(std::max(7.,body.width()));
            body.moveCenter(center);
            if (!edge.contains(body.adjusted(-2,-2,2,2)))
                body=containedSlot(body,edge,interior);
            if (body.isEmpty()) continue;
            const int row=FirstSlot+i;
            hitAreas[row]=body;
        }
        const bool reverse=layout->rear=="right" || layout->rear=="bottom";
        const bool vertical=layout->rear=="top" || layout->rear=="bottom";
        const auto mm=scale/layout->modelScale();
        QVector<double> railWidths(layout->connectors.size(),0.);
        QVector<Expansion::SlotArt::Mount> bays;
        // Work in a rear-left frame for horizontal, mirrored and upright boards.
        QTransform frame;
        frame.translate(interior.center().x(),interior.center().y());
        if (vertical) frame.rotate(90);
        if (reverse) frame.rotate(180);
        const auto local=frame.inverted();
        const auto panel=local.mapRect(interior);
        bool hasBracket=false;
        QHash<QString,int> sharedMounts;
        int validSlots=0;
        for (int i=0;i<layout->connectors.size();++i) {
            const auto &slot=layout->connectors.at(i);
            const auto r=local.mapRect(hitAreas.at(FirstSlot+i));
            if (r.isEmpty() || r.width()<r.height() || r.left()-panel.left()<12*mm)
                continue;
            const bool mounted=occupied.value(i).isValid() && cardModels.at(i).bracket;
            hasBracket|=mounted;
            ++validSlots;
            if (!slot.bay.isEmpty()) {
                const auto existing=sharedMounts.constFind(slot.bay);
                if (existing!=sharedMounts.cend()) {
                    auto &mount=bays[existing.value()];
                    mount.centre=(mount.centre+r.center().y())*.5;
                    if (mounted) {
                        mount.fitted=true;
                        mount.row=i;
                    }
                    continue;
                }
                sharedMounts.insert(slot.bay,bays.size());
            }
            bays.append({i,r.center().y(),mounted});
        }
        if (hasBracket && mainBoard && validSlots==layout->connectors.size()) {
            // PCI and ISA component sides face opposite ends of the same
            // opening. Project their board planes to the steel centreline.
            double legacy=0, pci=0;
            for (int i=0;i<validSlots;++i) {
                const auto bus=layout->connectors.at(i).physical.bus;
                const auto y=local.mapRect(hitAreas.at(FirstSlot+i)).center().y()-panel.top();
                if (bus==Bus::Pci) pci=y;
                if (bus==Bus::Isa || bus==Bus::Vlb || bus==Bus::Eisa) legacy=y;
            }
            if (legacy && pci) {
                const double direction=legacy>pci ? 1 : -1;
                for (auto &mount : bays) {
                    const auto &s=layout->connectors.at(mount.row);
                    if (s.bay.isEmpty())
                        mount.centre+=direction*mm*(s.physical.bus==Bus::Pci ? 7. :
                                                  s.physical.bus==Bus::Agp ? 4.18 : -7.);
                }
            }
            ink.save();
            ink.setWorldTransform(frame,true);
            Expansion::SlotArt::drawRail(ink,bays,mm,panel,railWidths);
            for (const auto &mount : bays)
                if (mount.fitted && !mount.flange.isEmpty())
                    bracketAreas.insert(FirstSlot+mount.row,frame.mapRect(mount.flange));
            ink.restore();
        }
        for (int i=0;i<layout->connectors.size();++i) {
            const auto &slot=layout->connectors.at(i);
            const int row=FirstSlot+i;
            const auto body=hitAreas.at(row);
            if (body.isEmpty()) continue;
            const auto color=occupied.value(i);
            ink.save();
            ink.translate(body.center());
            if (body.height()>body.width()) ink.rotate(90);
            qreal w=std::max(body.width(),body.height()),h=std::min(body.width(),body.height());
            const QRectF socket(-w/2,-h/2,w,h);
            const auto transform=ink.worldTransform();
            // The edge-on PCB is above the planar components. Only the
            // case edges bound the overhang, even when a header lies below.
            const auto lane=local.mapRect(body);
            const double rear=std::max(0.,lane.left()-panel.left());
            const double front=std::max(0.,panel.right()-lane.right());
            const double rail=railWidths.at(i);
            const auto fitted=slotArt.drawCard(ink,socket,slot.physical,cardEdges.value(i),color,
                                              reverse,&cardModels.at(i),rear,front,rail,mm);
            if (!fitted.isEmpty()) {
                const auto projected=transform.mapRect(fitted);
                hitAreas[row]|=projected;
#ifdef PHYSICAL_STORAGE
                if (projected.intersects(QRectF(rotorArea)))
                    rotorClip-=QRegion(projected.toAlignedRect());
#endif
            }
            ink.restore();
        }
        // Subtle corner mounting holes & faint silkscreen board model in unobstructed areas.
        {
            const QRectF pcbRect = edge.boundingRect();
            const qreal inset = 9.0;
            const auto clearOfParts = [&](const QRectF &r) {
                if (!edge.contains(r))
                    return false;
                for (int n = FirstSlot; n < hitAreas.size(); ++n)
                    if (!hitAreas[n].isEmpty() && hitAreas[n].adjusted(-2,-2,2,2).intersects(r))
                        return false;
                for (const auto &c : chipAreas)
                    if (c.adjusted(-2,-2,2,2).intersects(r))
                        return false;
                return true;
            };
            const QPointF corners[] = {
                pcbRect.topLeft() + QPointF(inset, inset),
                pcbRect.topRight() + QPointF(-inset, inset),
                pcbRect.bottomLeft() + QPointF(inset, -inset),
                pcbRect.bottomRight() + QPointF(-inset, -inset)
            };
            for (const auto &pt : corners) {
                if (!layout->estimatedForm.isEmpty()) break;
                const QRectF hole(pt.x() - 4, pt.y() - 4, 8, 8);
                if (!clearOfParts(hole))
                    continue;
                ink.setPen(QPen(QColor(214, 192, 134, 200), 1.6));
                ink.setBrush(palette().color(QPalette::Window));
                ink.drawEllipse(pt, 3.1, 3.1);
            }
            if (mainBoard && !boardStamp.isEmpty()) {
                QFont bf = font();
                bf.setBold(true);
                bf.setPixelSize(9);
                ink.setFont(bf);
                const QSizeF sz(ink.fontMetrics().horizontalAdvance(boardStamp) + 6, ink.fontMetrics().height() + 2);
                const QRectF spots[] = {
                    QRectF(pcbRect.right() - sz.width() - 16, pcbRect.bottom() - sz.height() - 6, sz.width(), sz.height()),
                    QRectF(pcbRect.left() + 16, pcbRect.top() + 5, sz.width(), sz.height()),
                    QRectF(pcbRect.right() - sz.width() - 16, pcbRect.top() + 5, sz.width(), sz.height())
                };
                for (const auto &spot : spots) {
                    if (!clearOfParts(spot))
                        continue;
                    ink.setPen(pcbColor.lightness() > 145 ? QColor(50, 44, 34, 100) : QColor(248, 244, 232, 95));
                    ink.drawText(spot, Qt::AlignCenter, boardStamp);
                    break;
                }
            }
        }
        ink.setClipping(false);
#ifdef EXPANSION_CALLOUTS
        if (expansion_labels)
            drawLabels(ink,edge,dark,pcbColor,cooler);
#endif
        if (!peers.isEmpty() && hovered>=0) {
            const auto from=chipAreas.value(hovered,hitAreas.value(hovered));
            ink.save();
            ink.setClipPath(edge);
            const QColor copper("#ffe08c"), border("#26332d");
            ink.setBrush(Qt::NoBrush);
            ink.setPen(QPen(copper,1.4));
            ink.drawRect(from.adjusted(-1,-1,1,1));
            QPainterPath routes;
            QVector<QPointF> pads;
            for (int peer : peers) {
                const auto to=chipAreas.value(peer,hitAreas.value(peer));
                if (to.isEmpty()) continue;
                ink.drawRect(to.adjusted(-1,-1,1,1));
                const auto path=Expansion::trace(from,to);
                if (path.isEmpty()) continue;
                routes.addPolygon(path);
                pads << path.first() << path.last();
            }
            // Stroke all taps together so coincident DIMM runs share one trace.
            for (int width : {4,2}) {
                ink.setPen(QPen(width==4 ? border : copper,width,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
                ink.drawPath(routes);
            }
            ink.setPen(QPen(border,1));
            ink.setBrush(copper);
            for (auto pt : pads) ink.drawEllipse(pt,2.4,2.4);
            ink.restore();
        }
        // Anchor the callout on the connector, then include the installed
        // cooler for selection, independent of which side faces memory.
        if (!cooler.isEmpty()) {
            auto &cpu=hitAreas[blockStart()+primary];
            cpu=cpu.united(cooler);
        }
        if (dragging && dragSource >= FirstSlot) {
            for (int i = 0; i < layout->connectors.size(); ++i) {
                const int r = FirstSlot + i;
                if (r == dragSource || r >= hitAreas.size() || hitAreas[r].isEmpty())
                    continue;
                if (canDropSlot && canDropSlot(dragSource, r)) {
                    const bool isTarget = (r == dragTarget);
                    ink.setBrush(isTarget ? QColor(42, 180, 118, 48) : Qt::NoBrush);
                    ink.setPen(QPen(isTarget ? QColor("#28c77f") : QColor("#38b87c"),
                                    isTarget ? 2.4 : 1.4, isTarget ? Qt::SolidLine : Qt::DashLine));
                    ink.drawRoundedRect(hitAreas[r].adjusted(-2, -2, 2, 2), 3, 3);
                }
            }
        }
        for (int row : {peers.isEmpty() ? hovered : -1,selected}) {
            if (row<0 || row>=hitAreas.size() || hitAreas[row].isEmpty()) continue;
            QRectF body=hitAreas[row].adjusted(-1.7,-1.7,1.7,1.7);
            QColor accent=dark ? QColor("#ffcf6a") : QColor("#146cc7");
            ink.setBrush(Qt::NoBrush);
            ink.setPen(QPen(accent,row==selected ? 2 : 1,row==selected ? Qt::SolidLine : Qt::DashLine));
            ink.drawRoundedRect(body,2,2);
        }
    }

#ifdef EXPANSION_CALLOUTS
    void drawLabels(QPainter &ink,const QPainterPath &edge,bool dark,const QColor &pcbColor,
                    const QRectF &cooler)
    {
        struct Leader { int row; QString text; qreal y; bool slot; };
        QVector<Leader> sides[2];
        labels.fill({},hitAreas.size());
        const QRectF pcb=edge.boundingRect();
        auto mark=[&](int row,int side,QString name,bool connector=false) {
            if (hitAreas[row].isEmpty()) return;
            sides[side].append({row,name,hitAreas[row].center().y(),connector});
        };
        bool memory=false;
        for (int i=0;i<layout->components.size();++i) {
            const auto &part=layout->components[i];
            const int row=blockStart()+i;
            const auto &k=part.kind;
            const auto &name=part.label;
            const int side=hitAreas[row].center().x()>pcb.center().x();
            if (part.type==Expansion::Part::Cpu) {
                QString caption=name.section(" (",0,0);
                const auto &m=modelFor(part);
                if (m.style==ProcessorArt::Dip || m.style==ProcessorArt::Plcc || m.style==ProcessorArt::Clcc ||
                    (m.style==ProcessorArt::Pga && !part.kind.startsWith("cpu_pga")))
                    caption=m.key.toUpper();
                else if (caption.isEmpty() || caption=="CPU" || caption==tr("Processor"))
                    caption=tr("Processor");
                if (caption.startsWith("Socket 370 ")) caption=tr("Socket 370 #%1").arg(caption.section(' ',-1));
                mark(row,side,caption);
            } else if (part.type==Expansion::Part::Memory && !memory) {
                memory=true;
                int outer=row;
                for (int j=i+1;j<layout->components.size();++j) {
                    if (layout->components[j].type!=Expansion::Part::Memory) continue;
                    const int other=blockStart()+j;
                    if (side ? hitAreas[other].right()>hitAreas[outer].right() :
                               hitAreas[other].left()<hitAreas[outer].left()) outer=other;
                }
                mark(outer,side,tr("Memory"));
            } else if (part.type==Expansion::Part::Battery) mark(row,side,tr("CMOS battery"));
            else if (k=="rtc_cmos") mark(row,side,tr("RTC / CMOS"));
            else if (k=="chipset_generic") mark(row,side,tr("Chipset"));
            else if (k.startsWith("fpu_")) mark(row,side,k=="fpu_pga121" || k=="fpu_pga142" ? tr("Weitek") : tr("FPU"));
            else if (k=="socket_pga") mark(row,side,name.section(" (",0,0));
            else if (k=="riser_socket") mark(row,side,tr("PCI / ISA riser"));
            else if (k=="pci_bridge" && mainBoard) mark(row,1,name);
            else if (k=="onboard_scsi" || (!mainBoard && part.type==Expansion::Part::Chip))
                mark(row,side,name);
        }
        for (int i=0;i<layout->connectors.size();++i) {
            const auto &slot=layout->connectors[i];
            QString type=Expansion::slotName(slot);
            if (slot.physical.bus==Bus::Pci && slot.physical.width==32) type="PCI";
            if (slot.physical.bus==Bus::Isa) type=slot.physical.width==16 ? tr("ISA 16-bit") : tr("ISA 8-bit");
            if (slot.physical.bus==Bus::Vlb) type="ISA + VLB";
            int side=hitAreas[i+FirstSlot].center().x()>pcb.center().x();
            if (hitAreas[i+FirstSlot].width()>hitAreas[i+FirstSlot].height())
                side=layout->rear=="right" ? 1 : 0;
            // A coin cell can sit directly at the end of the AGP socket.
            const auto body=hitAreas[i+FirstSlot];
            auto blocked=[&](int direction) {
                for (int n=blockStart();n<hitAreas.size();++n) {
                    const auto &b=hitAreas[n];
                    if (b.isEmpty() || b.top()>body.center().y() || b.bottom()<body.center().y()) continue;
                    if (direction ? b.left()>=body.right() : b.right()<=body.left()) return true;
                }
                return false;
            };
            if (blocked(side) && !blocked(1-side)) side=1-side;
            mark(i+FirstSlot,side,QString("%1   %2").arg(layout->slotNumber(i),2,10,QChar('0')).arg(type),true);
        }
        for (int side : {0,1}) {
            auto &rows=sides[side];
            if (rows.isEmpty()) continue;
            std::stable_sort(rows.begin(),rows.end(),[](const auto &a,const auto &b) {return a.y<b.y;});
            auto labelFont=font();
            labelFont.setPointSizeF(std::max(10.,labelFont.pointSizeF()));
            const int textHeight=QFontMetrics(labelFont).height();
            const int spacing=textHeight+7;
            // Keep the educational legend sparse. Small parts remain
            // interactive even when a crowded edge has no free label lane.
            while (rows.size()*spacing>height()-4) {
                auto i=std::find_if(rows.rbegin(),rows.rend(),[](const auto &r) {return !r.slot;});
                if (i==rows.rend()) break;
                rows.erase(std::prev(i.base()));
            }
            qreal previous=0;
            for (auto &row : rows) {
                row.y=std::max(row.y,previous+spacing);
                previous=row.y;
            }
            previous=height()+spacing*.5-2;
            for (int i=rows.size()-1;i>=0;--i) {
                auto &row=rows[i];
                row.y=std::min(row.y,previous-spacing);
                previous=row.y;
                QRectF body=hitAreas[row.row];
                qreal dir=side?1:-1;
                qreal edgeX=side ? pcb.right():pcb.left();
                qreal anchor=side ? body.right():body.left();
                auto y=body.center().y();
                // Always terminate on the actual component. Draw intervening
                // segments underneath the other components where possible.
                bool focus=row.row==selected || row.row==hovered;
                auto color=focus ? (dark ? QColor("#80caff") : QColor("#095ca3")) :
                    (dark ? QColor("#99b0ae") : QColor("#768983"));
                qreal turn=edgeX+dir*7;
                ink.setBrush(Qt::NoBrush);
                ink.setPen(QPen(color,focus?1.7:1.));
                QPainterPath line;
                line.moveTo(anchor,y);
                line.lineTo(turn,y);
                line.lineTo(turn+dir*12,row.y);
                line.lineTo(turn+dir*21,row.y);
                ink.save();
                auto boardSpace=edge;
                for (const auto &flange : bracketAreas) {
                    if (y<flange.top() || y>flange.bottom()) continue;
                    QPainterPath exclude;
                    exclude.addRect(flange);
                    boardSpace=boardSpace.subtracted(exclude);
                }
                for (const auto &other : hitAreas) {
                    if (other.isEmpty() || other==body || y<other.top()-1 || y>other.bottom()+1) continue;
                    QPainterPath exclude;
                    exclude.addRect(other.adjusted(-1,-1,1,1));
                    boardSpace=boardSpace.subtracted(exclude);
                }
                for (const auto &chip : chipAreas) {
                    if (y<chip.top()-1 || y>chip.bottom()+1) continue;
                    QPainterPath exclude;
                    exclude.addRect(chip.adjusted(-1,-1,1,1));
                    boardSpace=boardSpace.subtracted(exclude);
                }
                if (!cooler.isEmpty() && y>=cooler.top() && y<=cooler.bottom()) {
                    QPainterPath exclude;
                    exclude.addRect(cooler);
                    boardSpace=boardSpace.subtracted(exclude);
                }
                ink.setClipPath(boardSpace);
                ink.setPen(QPen(pcbColor.lightness()>140?QColor("#493f31"):QColor("#f3ebd8"),focus?1.8:1.));
                ink.drawPath(line);
                ink.restore();
                ink.save();
                QPainterPath outside;
                outside.addRect(rect());
                ink.setClipPath(outside.subtracted(edge));
                ink.drawPath(line);
                ink.restore();
                ink.setBrush(color);
                ink.drawEllipse(QPointF(anchor,y),1.7,1.7);
                QRectF label(side?edgeX+33:3,row.y-textHeight*.5,
                             side?width()-edgeX-36:edgeX-36,textHeight);
                labels[row.row]=label;
                auto f=labelFont;
                f.setBold(focus || !row.slot);
                ink.setFont(f);
                ink.setPen(focus ? color : palette().color(QPalette::WindowText));
                ink.drawText(label,Qt::AlignVCenter|(side ? Qt::AlignLeft : Qt::AlignRight),
                    ink.fontMetrics().elidedText(row.text,Qt::ElideRight,label.width()));
            }
        }
    }
#endif

    int hit(const QPoint &pos) const
    {
        for (int i=0;i<labels.size();++i)
            if (labels[i].contains(pos)) return i;
        for (auto it=bracketAreas.cbegin();it!=bracketAreas.cend();++it)
            if (it.value().contains(pos)) return it.key();
        if (!layout) return -1;
        int closest=-1, top=-1;
        double size=std::numeric_limits<double>::max();
        for (int i=FirstSlot;i<hitAreas.size();++i) {
            const auto &body=hitAreas[i];
            if (body.isEmpty() || !body.adjusted(-1,-1,1,1).contains(pos)) continue;
            if (i<blockStart()) return i;
            if (i-blockStart()>=layout->components.size()) continue;
            const auto layer=paintLayer(layout->components.at(i-blockStart()));
            if (layer>top || (layer==top && body.width()*body.height()<size)) {
                top=layer;
                size=body.width()*body.height();
                closest=i;
            }
        }
        return closest;
    }

#else
    void paintEvent(QPaintEvent *) override
    {
        hitAreas.clear();
        if (!layout) return;
        hitAreas.resize(tips.size());
        QPainter ink(this);
        ink.setRenderHint(QPainter::Antialiasing);
        const QRectF pcb=QRectF(rect()).adjusted(2,2,-2,-2);
        const bool dark=palette().color(QPalette::Base).lightness()<128;
        ink.setBrush(dark ? QColor("#143e38") : QColor("#205e50"));
        ink.setPen(QPen(QColor("#163d37"),1.4));
        ink.drawRoundedRect(pcb,8,8);
        ink.setBrush(Qt::NoBrush);
        ink.setPen(QColor(192,225,199,90));
        ink.drawRoundedRect(pcb.adjusted(6,6,-6,-6),5,5);
        for (auto v : {pcb.topLeft(),pcb.topRight(),pcb.bottomLeft(),pcb.bottomRight()}) {
            auto pos=v+QPointF(v.x()<width()/2 ? 9 : -9,v.y()<height()/2 ? 9 : -9);
            ink.setBrush(palette().color(QPalette::Window));
            ink.setPen(QPen(QColor(213,190,126),2));
            ink.drawEllipse(pos,3.3,3.3);
        }
        auto label=[&](QRectF r,QString text,int size,bool bold,QColor color=Qt::white, int align=Qt::AlignCenter) {
            auto f=font();
            f.setPixelSize(size);
            f.setBold(bold);
            ink.setFont(f);
            ink.setPen(color);
            ink.drawText(r,align,ink.fontMetrics().elidedText(text,Qt::ElideRight,int(r.width())));
        };
        auto zone=[&](int row,QRectF r,QColor bg) {
            if (row<0 || row>=hitAreas.size()) return;
            hitAreas[row]=r;
            bool chosen=row==selected, hot=row==hovered;
            ink.setPen(QPen(chosen ? QColor("#ffda77") : hot ? QColor("#ecfff6") : QColor(196,226,207,110),chosen ? 2.4 : hot ? 1.6 : 1));
            ink.setBrush(chosen ? bg.lighter(124) : hot ? bg.lighter(114) : bg);
            ink.drawRoundedRect(r,4,4);
        };
        const QRectF plane=pcb.adjusted(19,19,-19,-19);
        const qreal left=plane.left(), top=plane.top(), span=plane.width();
        const qreal rail=left+span*.663;
        const qreal head=mainBoard ? std::min(165.,plane.height()*.348) : 0.;
        const qreal start=top+head+(mainBoard ? 15 : 0);
        const qreal pitch=(plane.bottom()-start)/std::max(1,int(layout->connectors.size()));
        const int small=std::clamp(int(width()/42),10,13);
        const QColor white("#e3f3e5"), muted("#bcdecb"), panel("#17493e");
        // Orthogonal bus lines connect functional groups, not PCB traces.
        ink.setBrush(Qt::NoBrush);
        ink.setPen(QPen(QColor("#9ac5a5"),1.2));
        if (mainBoard) {
            ink.drawLine(QPointF(left+12,top+head*.5),QPointF(rail+19,top+head*.5));
            ink.drawLine(QPointF(left+12,top+head),QPointF(left+12,start+pitch*.5));
        }
        ink.drawLine(QPointF(rail,top+12),QPointF(rail,plane.bottom()-10));
        if (mainBoard) {
            const QRectF cpu(left,top,span*.315,head);
            zone(CpuRow,cpu,panel);
            label(cpu.adjusted(0,5,0,0).intersected(QRectF(left,top,span,23)),tr("CPU"),small,true,white);
            qreal size=std::min(cpu.width()-21,head-35);
            QRectF socket(0,0,size,size);
            socket.moveCenter(cpu.center()+QPointF(0,8));
            ink.setPen(QPen(QColor("#ccb787"),1));
            ink.setBrush(QColor("#f5e9c7"));
            ink.drawRoundedRect(socket,2,2);
            ink.setPen(Qt::NoPen);
            ink.setBrush(QColor("#81693d"));
            for (int x=0;x<17;++x) for (int y=0;y<17;++y) {
                if (x==0 && y==0) continue;
                ink.drawEllipse(socket.topLeft()+QPointF((x+1)*size/18,(y+1)*size/18),.85,.85);
            }
            const auto inner=socket.adjusted(size*.19,size*.19,-size*.19,-size*.19);
            ink.setBrush(QColor("#4b5a5b"));
            ink.drawRect(inner);
            ink.setBrush(QColor("#d4c397"));
            ink.drawRect(inner.adjusted(4,4,-4,-4));
            ink.setPen(QPen(QColor("#dae1d7"),2.8));
            ink.drawLine(socket.topRight()+QPointF(4,1),socket.bottomRight()+QPointF(4,-3));
            const QRectF ram(left+span*.315+10,top,span*.348-20,head);
            zone(MemoryRow,ram,panel);
            label({ram.left(),ram.top()+4,ram.width(),20},tr("RAM"),small,true,white);
            const int count=std::clamp(memoryCount,1,12);
            const qreal step=std::min(21.,(ram.width()-14)/count);
            for (int i=0;i<count;++i) {
                const qreal x=ram.center().x()+(i-(count-1)*.5)*step;
                const qreal thick=std::min(12.,step*.73);
                QRectF body(x-thick/2,ram.top()+30,thick,head-43);
                ink.setPen(QPen(QColor("#112e2c"),1));
                const bool occupied=memoryBanks.physicalOrder.isEmpty() ? i < memoryBanks.fitted :
                    memoryBanks.capacityKiB.value(memoryBanks.physicalOrder.value(i,-1))>0;
                ink.setBrush(QColor(occupied ? "#438d68" : "#94c4c6"));
                ink.drawRect(body);
                ink.setPen(QPen(QColor("#243f49"),std::max(1.,thick*.38)));
                ink.drawLine(QPointF(x,body.top()),QPointF(x,body.bottom()));
                ink.setPen(Qt::NoPen);
                ink.setBrush(QColor("#e7e5cd"));
                for (auto y : {body.top(),body.bottom()}) ink.drawRect(QRectF(x-thick/2-1,y-2,thick+2,5));
                ink.drawRect(QRectF(x-2,body.center().y()+7,4,2));
            }
        }
        for (int i=0;i<layout->connectors.size();++i) {
            const auto &slot=layout->connectors.at(i);
            qreal cy=start+(i+.5)*pitch;
            QRectF strip(left,cy-pitch*.44,rail-left-10,pitch*.88);
            ink.setPen(QPen(QColor("#91bd99"),1));
            ink.drawLine(QPointF(strip.right(),cy),QPointF(rail,cy));
            zone(i+FirstSlot,strip,panel);
            const auto color=occupied.value(i);
            const auto &type=slot.physical;
            qreal maxWidth=strip.width()-80;
            qreal k=type.bus==Bus::Agp ? .58 : type.bus==Bus::Pci && type.width!=64 ? .72 :
                    type.bus==Bus::Isa && type.width==8 ? .6 : 1.;
            qreal h=std::clamp(pitch*.45,6.,19.);
            QRectF socket(strip.left()+26,cy-h/2,maxWidth*k,h);
            slotArt.drawCard(ink,socket,type,cardEdges.value(i),color,false,&cardModels.at(i));
            label({left+3,strip.top(),21,strip.height()},QString::number(layout->slotNumber(i)),small,true,white);
            auto text=Expansion::slotName(slot).section(" (",0,0);
            if (type.bus==Bus::Isa) text=type.width==16 ? "ISA16" : "ISA8";
            if (type.bus==Bus::Pci) text=type.width==64 ? "PCI64" : "PCI";
            if (type.bus==Bus::Vlb) text="VLB";
            label({strip.right()-53,strip.top(),49,strip.height()},text,small,true,muted);
            if (color.isValid() && strip.height()>=h+24)
                label({socket.left(),socket.bottom(),socket.width(),(strip.height()-h)/2},
                      captions.value(i+FirstSlot),small,true,Qt::white);
        }
        const int n=blocks.size();
        const qreal step=std::min(plane.height()/std::max(1,n),mainBoard ? 72. : 105.);
        for (int i=0;i<n;++i) {
            const auto &block=blocks[i];
            QRectF area(rail+10,top+i*step,plane.right()-rail-10,step-6);
            ink.setPen(QPen(QColor("#91bd99"),1));
            ink.drawLine(QPointF(rail,area.center().y()),QPointF(area.left(),area.center().y()));
            zone(blockStart()+i,area,i==0 ? QColor("#243e42") : panel);
            if (i==0 && area.height()>34) {
                ink.setPen(QPen(QColor("#c1cbc4"),1.5));
                for (qreal x=area.left()+8;x<area.right()-5;x+=5)
                    for (auto y : {area.top()+4,area.bottom()-4})
                        ink.drawLine(QPointF(x,y-1),QPointF(x,y+1));
                label(area.adjusted(4,4,-4,-area.height()*.42),block.icon,small,true,muted);
                label(area.adjusted(5,area.height()*.4,-5,-4),block.label,small,true,white);
            } else {
                int side=std::min(18,int(area.height()-6));
                if (side>8) settingsIcon(block.icon).paint(&ink,QRect(int(area.left()+7),int(area.center().y()-side*.5),side,side));
                label(area.adjusted(13+side,0,-3,0),block.label,small,true,white,Qt::AlignLeft|Qt::AlignVCenter);
            }
        }
    }

    int hit(const QPoint &pos) const
    {
        for (int i=0;i<hitAreas.size();++i)
            if (hitAreas[i].contains(pos)) return i;
        return -1;
    }

#endif
    void keyPressEvent(QKeyEvent *e) override
    {
#ifdef EXPANSION_BLOCK_DIAGRAM
        const int first=mainBoard ? 0 : FirstSlot;
#else
        const int first=FirstSlot;
#endif
        const bool backwards=e->key()==Qt::Key_Up || e->key()==Qt::Key_Left;
        if (backwards || e->key()==Qt::Key_Down || e->key()==Qt::Key_Right) {
            int row=selected;
            for (int n=first;n<tips.size();++n) {
                if (backwards) row=row<=first ? tips.size()-1 : row-1;
                else row=row<first || row+1>=tips.size() ? first : row+1;
                if (!hitAreas.value(row).isEmpty()) {
                    navigate(row);
                    break;
                }
            }
        } else if (e->key()==Qt::Key_Escape)
            navigate(-1);
        else if (e->key()==Qt::Key_Space || e->key()==Qt::Key_Return || e->key()==Qt::Key_Enter)
            activate(selected);
        else QFrame::keyPressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (dragSource >= FirstSlot && (e->buttons() & Qt::LeftButton)) {
            if (!dragging && (e->pos() - dragStart).manhattanLength() >= QApplication::startDragDistance()) {
                if (canDragSlot && canDragSlot(dragSource)) {
                    dragging = true;
                    setCursor(Qt::ClosedHandCursor);
                } else {
                    dragSource = -1;
                }
            }
            if (dragging) {
                const int over = hit(e->pos());
                const int validTarget = (over >= FirstSlot && over != dragSource && canDropSlot && canDropSlot(dragSource, over)) ? over : -1;
                if (validTarget != dragTarget) {
                    dragTarget = validTarget;
                    update();
                }
                return;
            }
        }
        const int target=hit(e->pos());
        int row=target;
#ifndef EXPANSION_BLOCK_DIAGRAM
        if (!layout) return;
        // Fixed chips are hover targets only. They never enter click or Tab order.
        if (row<0)
            for (auto it=chipAreas.cbegin();it!=chipAreas.cend();++it)
                if (it.value().contains(e->pos())) { row=it.key(); break; }
#endif
        if (hovered==row) return;
        hovered=row;
        QString hint=tips.value(row);
#ifndef EXPANSION_BLOCK_DIAGRAM
        peers=Expansion::connections(*layout,row-FirstSlot);
        if (!peers.isEmpty()) {
            QStringList names;
            for (int &peer : peers) {
                peer+=FirstSlot;
                const auto &part=layout->components[peer-blockStart()];
                const auto name=part.type==Expansion::Part::Memory ? tr("Memory") : endpoint(peer);
                if (!names.contains(name)) names.append(name);
            }
            hint=tr("%1 ↔ %2").arg(endpoint(row),names.join(tr(" and ")));
            connectionText->setText(hint);
        } else clearConnection();
#endif
        setAccessibleDescription(hint);
        setCursor(target>=0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }

    void leaveEvent(QEvent *) override
    {
        hovered=-1;
#ifndef EXPANSION_BLOCK_DIAGRAM
        clearConnection();
#endif
        setAccessibleDescription({});
        if (!dragging)
            unsetCursor();
        update();
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        const int row=hit(e->pos());
        if (e->button()==Qt::LeftButton) {
            dragSource = (row >= FirstSlot && row < blockStart()) ? row : -1;
            dragStart = e->pos();
            dragging = false;
            dragTarget = -1;
            if (navigate) navigate(row);
        } else QFrame::mousePressEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && dragging) {
            const int src = dragSource;
            const int dst = dragTarget;
            dragging = false;
            dragSource = -1;
            dragTarget = -1;
            unsetCursor();
            update();
            if (src >= FirstSlot && dst >= FirstSlot && dropSlot)
                dropSlot(src, dst);
            return;
        }
        dragSource = -1;
        dragTarget = -1;
        dragging = false;
        QFrame::mouseReleaseEvent(e);
    }

    void contextMenuEvent(QContextMenuEvent *e) override
    {
        const int row = hit(e->pos());
        const bool isSlot = row >= FirstSlot && row < blockStart();
        const bool isBattery = layout && row >= blockStart() && (row - blockStart()) < layout->components.size() &&
                               isBatteryRtcComponent(layout->components[row - blockStart()]);
        if ((isSlot || isBattery) && contextMenu) {
            if (navigate) navigate(row);
            contextMenu(row, e->globalPos());
            e->accept();
            return;
        }
        QFrame::contextMenuEvent(e);
    }

    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        const int row=hit(e->pos());
        if (e->button()==Qt::LeftButton && row>=0 && activate) activate(row);
        else QFrame::mouseDoubleClickEvent(e);
    }

private:
    const Expansion::SlotArt slotArt;
    QVector<QRectF> hitAreas;
    QVector<QRectF> labels;

};


namespace {
const QByteArray pciBridge = "dec21150";
const QByteArray isaRiser = "isa_riser";
const QByteArray ibm5161 = "ibm_5161";
static bool extender(const QByteArray &id) { return id==pciBridge || id==isaRiser || id==ibm5161; }

static QString adapterName(const QByteArray &id)
{
    if (id==ibm5161) return tr("IBM 5161 Expansion Unit");
    return id==pciBridge ? tr("DEC 21150 PCI bridge") : tr("ISA expansion riser");
}

static Expansion::Component component(Expansion::Part type, QString kind, QString label, QRectF rect)
{
    return {type,kind,label,QPolygonF(rect)};
}

// Secondary boards use their own coordinate plane. Stored IDs cannot
// collide with another secondary board when its tab index changes.
static Expansion::Layout backplane(const QByteArray &adapter, const Physical &host)
{
    Expansion::Layout result;
    result.metric=true;
    const bool pci=adapter==pciBridge;
    int count=pci ? 9 : 8;
    const bool wide=adapter!=ibm5161 && host.width>=16;
    const qreal height=count*20.32+12;
    const qreal length=pci ? 86. : wide ? 132. : 84.;
    qreal width=length+16;
    if (pci) {
        constexpr qreal chipSize=34.;
        auto bridge=component(Expansion::Part::Chip,"ic_chip","DEC 21150",
                              {width,(height-chipSize)/2,chipSize,chipSize});
        bridge.package={{"form","pqfp"},{"pins",208}};
        result.components.append(bridge);
        width+=chipSize+8;
    }
    result.outline=QPolygonF(QRectF(0,0,width,height));
    for (int i=0;i<count;i++) {
        const double y=11+20.32*i;
        const QString id=(pci ? "secondary.pci." : adapter==ibm5161 ? "secondary.5161." : "secondary.isa.")+QString::number(i+1);
        result.connectors.append({id,pci ? "pci" : wide ? "isa_16" : "isa_8",{},
            QPolygonF(QRectF(8,y,length,9)),
            pci ? Physical{Bus::Pci,32,host.voltages} : Physical{Bus::Isa,wide ? 16 : 8},y});
    }
    if (adapter==ibm5161)
        result.connectors.last().fixedCard=tr("IBM 5161 receiver card");
    return result;
}

static int onboardPciDevice(int id, bool secondary, int type)
{
    const auto *layout=machines[id].pci_layout;
    if (!layout) return -1;
    const auto &bus=secondary ? layout->secondary : layout->primary;
    for (unsigned i=0;i<bus.count;++i)
        if (bus.entries[i].type==type) return bus.entries[i].device;
    return -1;
}

static Expansion::Component scsiController(const device_t *device, QRectF footprint)
{
    auto chip=component(Expansion::Part::Chip,"onboard_scsi",
                        QString::fromUtf8(device->short_name ? device->short_name : device->name),footprint);
    chip.model=QString::fromUtf8(device->internal_name);
    return chip;
}

// A 21152 is wired to its own PCI_CARD_BRIDGE position. Its downstream
// connectors are normal machine slots, independent of any added 21150.
static Expansion::Layout fixedPciBoard(int machine, const Expansion::Layout &base)
{
    if (base.riser) return *base.riser;
    // Some machines (M21A) have both PCI buses on the same PCB.
    for (const auto &slot : base.connectors)
        if (slot.id=="fixed.pci.1") return {};
    Expansion::Layout result;
    const int count=machine_get_pci_slot_count(machine,1);
    if (count<=0) return result;
    result.metric=true;
    const int primary=machine_get_pci_slot_count(machine,0);
    const qreal height=count*20.32+12;
    result.outline=QPolygonF(QRectF(0,0,136,height));
    const auto *scsi=onboardPciDevice(machine,true,PCI_CARD_SCSI)>=0 ? machine_get_scsi_device(machine) : nullptr;
    auto bridge=component(Expansion::Part::Chip,"pci_bridge",scsi ? "Intel 21152" : "DEC 21152",
                          {102,scsi ? 7. : (height-26)/2,26,26});
    bridge.package={{"form","pqfp"}};
    result.components.append(bridge);
    if (scsi)
        result.components.append(scsiController(scsi,{102,height-33,26,26}));
    for (int i=0;i<count;++i) {
        const qreal y=11+20.32*i;
        result.connectors.append({"fixed.pci."+QString::number(i+1),"pci",{},
            QPolygonF(QRectF(8,y,86,9)),{Bus::Pci,32,Expansion::V50},y,{},primary+i+1});
    }
    return result;
}

static QJsonObject boardHints(int id)
{
    QFile file(":/expansion/board_hints.json");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object().value(QString::fromUtf8(machines[id].internal_name)).toObject();
}

static bool onboardFloppy(int machine,const QJsonObject &hints)
{
    return machine_has_flags(machine,MACHINE_FDC) || machine_get_fdc_device(machine) ||
           hints.value("super_io").toBool();
}

// The rear edge is the local y axis. Keep the port face on the perimeter,
// even when the asset is rotated or uses the original photo's pixel scale.
static QVector<Expansion::Component> rearPorts(Expansion::Layout &layout,Expansion::Templates::Placement &plan,
                                              int id,bool at,bool mirrored,const QJsonObject &hints)
{
    using namespace Expansion::Templates;
    using Expansion::Part;
    const auto &m=machines[id];
    const auto flags=m.flags | (hints.value("super_io").toBool() ? MACHINE_SUPER_IO : 0);
    const auto has=[&](uint64_t flag) { return (flags & flag)!=0; };
    const bool usb=has(MACHINE_USB) || machine_has_bus(id,MACHINE_BUS_USB);
    const bool ps2=machine_has_bus(id,MACHINE_BUS_PS2);
    const bool rear=!at || machine_has_bus(id,MACHINE_BUS_MCA);
    const auto box=layout.outline.boundingRect();
    const double unit=1./layout.modelScale();
    const bool vertical=layout.rear=="top" || layout.rear=="bottom";
    const bool reverse=layout.rear=="right" || layout.rear=="bottom";
    const double length=(vertical ? box.width() : box.height())/unit;
    QVector<Expansion::Component> headers;
    QSet<QString> existing;
    for (const auto &c : layout.components) {
        if (c.type==Part::Port || c.type==Part::Header) existing.insert(c.kind);
    }
    auto header=[&](QString kind,QString label) {
        if (!existing.contains(kind)) headers.append(component(Part::Header,kind,label,{}));
    };
    auto port=[&](QString kind,QString label,double preferred) {
        if (existing.contains(kind)) return true;
        const auto size=connectorSize(kind);
        if (size.isEmpty()) return false;
        const auto extent=std::min(length-1.,rear ? 165. : 74.);
        // Prefer the usual position, then search the aperture on both sides.
        // Survey outlines sometimes have a shallow step at the I/O edge.
        for (int step=0;step<330;++step) {
            double along=preferred+(step%2 ? -1 : 1)*((step+1)/2);
            if (along<size.height()/2+1 || along+size.height()/2>extent) continue;
            if (mirrored!=reverse) along=length-along;
            const auto across=reverse ? (vertical ? box.bottom() : box.right())-size.width()*unit
                                      : (vertical ? box.top() : box.left());
            const double start=along-size.height()/2;
            QRectF r=vertical ? QRectF(box.left()+start*unit,across,size.height()*unit,size.width()*unit)
                              : QRectF(across,box.top()+start*unit,size.width()*unit,size.height()*unit);
            const auto inset=(vertical ? QPointF(0,1) : QPointF(1,0))*(reverse ? -unit : unit);
            int depth=0;
            while (depth<4 && !plan.clear(r)) {
                r.translate(inset);
                ++depth;
            }
            if (depth==4) continue;
            plan.reserve(r,1.3*unit);
            auto part=component(Part::Port,kind,label,r);
            part.package.insert("template",true);
            part.rotation=vertical ? (reverse ? 270 : 90) : (reverse ? 180 : 0);
            layout.components.append(part);
            return true;
        }
        return false;
    };

    if (!existing.contains("port_din") && !existing.contains("port_ps2_pair") && !existing.contains("port_ps2")) {
        if (ps2 && rear)
            port("port_ps2_pair",tr("PS/2 keyboard and mouse"),20);
        else if (rear && has(MACHINE_PS2_KBC))
            port("port_ps2",tr("PS/2 keyboard"),20);
        else
            port("port_din",tr("Keyboard"),at ? 27 : 20);
    }
    if (ps2 && !rear) header("header_ps2",tr("PS/2 mouse"));
    if (rear && usb) port("port_usb","USB",37);
    if (rear && has(MACHINE_VIDEO)) port("port_vga","VGA",101);
    if (rear && has(MACHINE_NIC_PRI)) port("port_lan",tr("Network"),135);
    if (rear && has(MACHINE_SOUND)) port("port_audio",tr("Audio"),153);
    const bool parallel=rear && has(MACHINE_LPT_PRI) && port("port_lpt","LPT1",74);
    const bool serial=rear && has(MACHINE_UART_PRI) && port("port_com","COM1",119);
    for (int i=parallel ? 1 : 0;i<3;++i)
        if (has(MACHINE_LPT_PRI<<i)) header("header_lpt","LPT"+QString::number(i+1));
    for (int i=serial ? 1 : 0;i<4;++i)
        if (has(MACHINE_UART_PRI<<i)) header("header_com","COM"+QString::number(i+1));
    if (usb) header("header_usb","USB");
    header("header_front_panel",tr("Front panel"));
    return headers;
}

static void lowerHeaders(Expansion::Layout &layout,Expansion::Templates::Placement &plan,
                         QVector<Expansion::Component> headers,bool mirrored)
{
    using namespace Expansion::Templates;
    const auto bounds=layout.outline.boundingRect();
    const double unit=1./layout.modelScale();
    const bool reverse=layout.rear=="right" || layout.rear=="bottom";
    const bool vertical=layout.rear=="top" || layout.rear=="bottom";
    const bool far=reverse==mirrored;
    const auto edge=vertical ? (far ? bounds.right() : bounds.left()) : (far ? bounds.bottom() : bounds.top());
    const auto end=vertical ? (reverse ? bounds.top() : bounds.bottom()) : (reverse ? bounds.left() : bounds.right());
    // Keep the front-panel pins together at the front corner. Split into
    // adjacent banks when expansion slots or a cut-out interrupt the strip.
    double offset=12;
    while (!headers.isEmpty()) {
        int count=headers.size();
        double width=0;
        QRectF bank;
        for (;count>0;--count) {
            width=-3;
            for (int i=headers.size()-count;i<headers.size();++i)
                width+=connectorSize(headers[i].kind).width()+3;
            const auto along=end+(reverse ? 1 : -1)*(offset+width/2)*unit;
            const auto across=edge+(far ? -1 : 1)*6*unit;
            const auto target=vertical ? QPointF(across,along) : QPointF(along,across);
            auto size=QSizeF(width,5.08)*unit;
            if (vertical) size.transpose();
            auto candidate=plan;
            bank=candidate.take(size,target,false,unit);
            if (bank.isEmpty()) continue;
            const double distance=qAbs((vertical ? bank.center().x() : bank.center().y())-edge);
            if (count>1 && distance>20*unit) continue;
            plan=std::move(candidate);
            break;
        }
        if (!count) {
            headers.removeLast();
            continue;
        }
        double x=reverse ? 0 : width;
        for (int i=0;i<count;++i) {
            auto c=headers.takeLast();
            const auto size=connectorSize(c.kind);
            const double at=x+(reverse ? 1 : -1)*size.width()/2;
            auto r=QRectF(QPointF(),(vertical ? size.transposed() : size)*unit);
            r.moveCenter(vertical ? QPointF(bank.center().x(),bank.top()+at*unit)
                                  : QPointF(bank.left()+at*unit,bank.center().y()));
            c.footprint=QPolygonF(r);
            c.package.insert("template",true);
            layout.components.append(c);
            x+=(reverse ? 1 : -1)*(size.width()+3);
        }
        offset+=width+3;
    }
}

static void boardHardware(Expansion::Layout &layout,Expansion::Templates::Placement &plan,
                          int id,bool at,bool mirrored,const QJsonObject &hints,
                          const QVector<Expansion::Component> &lower,
                          const QVector<Expansion::Component> &observed={})
{
    using namespace Expansion::Templates;
    using Expansion::Part;
    const auto &m=machines[id];
    const auto bounds=layout.outline.boundingRect();
    const double unit=1./layout.modelScale();
    const bool sideways=layout.rear=="top" || layout.rear=="bottom";
    const bool reverse=layout.rear=="right" || layout.rear=="bottom";
    const double depth=(sideways ? bounds.height() : bounds.width())/unit;
    auto point=[&](double x,double y) {
        QPointF p=sideways ? QPointF(y,x) : QPointF(x,y);
        if (mirrored) {
            if (sideways) p.setX(bounds.width()/unit-p.x());
            else p.setY(bounds.height()/unit-p.y());
        }
        return reverse ? bounds.bottomRight()-p*unit : bounds.topLeft()+p*unit;
    };
    QVector<QRectF> cpus;
    QSet<QString> existing;
    for (const auto &part : layout.components) {
        if (part.type==Part::Cpu) cpus.append(part.footprint.boundingRect());
        existing.insert(part.kind);
    }
    auto put=[&](QString kind,QString label,QRectF rect) {
        if (rect.isEmpty()) return;
        auto c=component(Part::Header,kind,label,rect);
        c.package.insert("template",true);
        layout.components.append(c);
    };
    auto pin=[&](QString kind,QString label,QPointF target,bool vertical,double maxDistance) {
        auto size=connectorSize(kind)*unit;
        if (size.isEmpty() || existing.contains(kind)) return false;
        if (vertical) size.transpose();
        auto trial=plan;
        const auto rect=trial.take(size,target,true,unit);
        if (rect.isEmpty() || QLineF(target,rect.center()).length()>maxDistance*unit) return false;
        plan=std::move(trial);
        put(kind,label,rect);
        return true;
    };
    const bool slot=m.cpu.package & (CPU_PKG_SLOT1 | CPU_PKG_SLOT2);
    const auto family=slot ? Supply::Cartridge :
        m.cpu.package & CPU_PKG_SOCKET370 ? Supply::Socket370 :
        m.cpu.package & CPU_PKG_SOCKET8 ? Supply::Pro :
        m.cpu.package & CPU_PKG_SOCKET5_7 ? Supply::Socket7 :
        m.cpu.package & (CPU_PKG_SOCKET3 | CPU_PKG_SOCKET3_PC330) ? Supply::Legacy : Supply::Direct;
    const bool fans=slot || (m.cpu.package & (CPU_PKG_SOCKET5_7 | CPU_PKG_SOCKET8 | CPU_PKG_SOCKET370));
    const auto vrm=regulatorFor(family,m.cpu.min_voltage,m.cpu.max_voltage,at,QString::fromUtf8(m.internal_name));
    const bool hasRegulator=std::any_of(existing.cbegin(),existing.cend(),[](const auto &kind) {
        return kind.startsWith("vrm");
    });
    for (const auto &cpu : cpus) {
        if (!vrm.isEmpty() && !hasRegulator) {
            auto place=[&](const QString &kind) {
                const auto size=connectorSize(kind);
                const double distance=(6+size.height()/2)*unit;
                const double offset=slot ? std::max(0.,(std::max(cpu.width(),cpu.height())-size.width()*unit)*.32) : 0.;
                const auto centre=cpu.center();
                const auto top=QPointF(centre.x()-offset,cpu.top()-distance);
                const auto left=QPointF(cpu.left()-distance,centre.y()-offset);
                const auto bottom=QPointF(centre.x()-offset,cpu.bottom()+distance);
                const auto right=QPointF(cpu.right()+distance,centre.y()-offset);
                const auto label=tr("Voltage regulator");
                const bool vertical=slot ? cpu.height()>cpu.width() : sideways;
                const double reach=slot ? 39. : 30.;
                auto side=[&] { return pin(kind,label,left,true,reach) || pin(kind,label,right,true,reach); };
                auto end=[&] { return pin(kind,label,top,false,reach) || pin(kind,label,bottom,false,reach); };
                return vertical ? side() || end() : end() || side();
            };
            if (!place(vrm) && vrm!="vrm_linear" &&
                !(vrm=="vrm_slot_long" && place("vrm_slot")) &&
                !(vrm!="vrm_single" && place("vrm_single")))
                place("vrm");
        }
        if (fans) {
            for (auto corner : {cpu.topRight(),cpu.topLeft(),cpu.bottomRight(),cpu.bottomLeft()})
                if (pin("header_cpu_fan",tr("CPU fan"),corner,false,30)) break;
        }
    }

    QVector<Expansion::Component> storage;
    auto drive=[&](QString kind,QString label) {
        auto c=component(Part::Header,kind,label,{});
        c.package.insert("template",true);
        storage.append(c);
    };
    for (int i=0;i<4;++i) {
        if (!machine_has_flags(id,MACHINE_IDE_PRI<<i)) continue;
        drive("header_ide",tr("IDE channel %1").arg(i));
        storage.last().package.insert("channel",i);
    }
    if (onboardFloppy(id,hints)) drive("header_fdc",tr("Floppy disk controller"));
    if (onboardPciDevice(id,true,PCI_CARD_SCSI)<0 && (machine_get_scsi_device(id) || machine_has_flags(id,MACHINE_SCSI))) {
        const auto *scsi=machine_get_scsi_device(id);
        const QString model=scsi ? QString::fromUtf8(scsi->internal_name) : QString();
        const bool wide=model.contains("875") || model.contains("895") || model.contains("7880");
        drive(wide ? "header_scsi68" : "header_scsi50","SCSI");
    }
    if (!existing.contains("power_at") && !existing.contains("power_atx")) {
        bool legacy=at,vertical=!at;
        auto target=at ? point(58,6.6) : point(depth-16,46);
        for (const auto &part : observed) {
            if (part.kind!="power_atx" && part.kind!="power_connector") continue;
            const auto r=part.footprint.boundingRect();
            target=r.center();
            vertical=r.height()>r.width();
            if (part.kind=="power_atx") legacy=false;
            break;
        }
        pin(legacy ? "power_at" : "power_atx",legacy ? tr("AT power") : tr("ATX power"),
            target,vertical!=sideways,80);
    }
    QVector<Expansion::Component> panel;
    for (const auto &c : lower)
        if (c.kind=="header_front_panel") panel.append(c);
    lowerHeaders(layout,plan,panel,mirrored);
    placeStorage(layout,plan,storage,observed,mirrored,at);
    // Ribbon-cable breakouts belong by the rear DIN on AT boards. On
    // integrated ATX I/O, put auxiliary headers along the lower edge.
    const double height=(sideways ? bounds.width() : bounds.height())/unit;
    double offset=0;
    for (const auto &c : lower) {
        if (c.kind=="header_front_panel") continue;
        const double length=connectorSize(c.kind).width();
        const auto target=at ? point(7+offset,44) : point(depth-56-offset-length*.5,height-9);
        pin(c.kind,c.label,target,at!=sideways,depth+height);
        offset+=at ? 7.62 : length+3;
    }
    if (fans && !at) pin("header_case_fan",tr("Case fan"),point(32,10),false,25);
}

static double chipsetSide(const QString &label,double estimate)
{
    // Intel 82443BX datasheet, 492-ball BGA mechanical drawing.
    if (label.contains("82443BX",Qt::CaseInsensitive) || label.contains("440BX",Qt::CaseInsensitive))
        return 35.;
    return estimate;
}

static void fitBoardLayout(Expansion::Layout &layout,int machine)
{
    using namespace Expansion::Templates;
    using Expansion::Part;
    const auto hints=boardHints(machine);
    const auto id=QString::fromUtf8(machines[machine].internal_name);
    const double pitch=(id=="ibmpc" || id=="ibmpc82") ? 25.4 : 20.32;
    QVector<Expansion::Component> anchors;
    auto &parts=layout.components;
    parts.erase(std::remove_if(parts.begin(),parts.end(),[&](const auto &c) {
        if (c.kind!="header_ide" && c.kind!="header_fdc" && c.kind!="power_connector" &&
            c.kind!="power_atx" && c.kind!="header_scsi50" && c.kind!="header_scsi68") return false;
        anchors.append(c);
        return true;
    }),parts.end());
    const auto ics=chipsetParts(machine);
    const auto mm=layout.modelScale();
    for (int i=0;i<parts.size();++i) {
        auto &part=parts[i];
        if (part.type!=Part::Chip || part.package.contains("span_mm")) continue;
        const auto form=part.package.value("form").toString().toLower();
        if (!part.kind.startsWith("chipset_") && part.kind!="onboard_scsi" &&
            !(part.kind=="ic_chip" && (form.contains("qfp") || form=="bga" || form=="plcc") &&
              !part.package.contains("long_side") && !part.package.contains("leads_per_side"))) continue;
        const auto box=part.footprint.boundingRect();
        const auto side=chipsetSide(resolvedChipLabel(part,ics),std::min(box.width(),box.height())*mm)/mm;
        if (side<=0) continue;
        QRectF body(0,0,side,side);
        body.moveCenter(box.center());
        if (!box.contains(body)) {
            auto other=layout;
            other.components.removeAt(i);
            Placement free(other);
            body=free.take(body.size(),body.center(),false,.4/mm);
            if (body.isEmpty()) continue;
        }
        part.footprint=QPolygonF(body);
        part.footprint.removeLast();
    }
    if (layout.riser) {
        auto card=std::make_shared<Expansion::Layout>(*layout.riser);
        alignRails(*card,pitch);
        layout.riser=card;
    } else {
        alignRails(layout,pitch);
    }

    // Give the physical socket precedence over a rough photo estimate.
    // Move only overlapping parts, retaining each package's dimensions.
    for (int i=0;i<parts.size();++i) {
        if (parts[i].type!=Part::Battery && parts[i].kind!="ic_chip") continue;
        const auto box=parts[i].footprint.boundingRect();
        if (std::none_of(layout.connectors.begin(),layout.connectors.end(),[&](const Slot &slot) {
                return box.intersects(slot.footprint.boundingRect());
            })) continue;
        auto others=layout;
        others.components.removeAt(i);
        Placement free(others);
        const auto fixed=free.take(box.size(),box.center(),false,.25/mm);
        if (!fixed.isEmpty()) parts[i].footprint.translate(fixed.center()-box.center());
    }
    // Round-off at a cropped edge can leave a partial DRAM socket just
    // outside the outline. Keep its measured size and bank order.
    const auto bounds=layout.outline.boundingRect();
    for (auto &part : parts) {
        if (part.kind!="ram_dip_socket") continue;
        const auto box=part.footprint.boundingRect();
        if (bounds.contains(box) || !bounds.adjusted(-.25,-.25,.25,.25).contains(box)) continue;
        const QPointF delta(qMax(0.,bounds.left()-box.left())-qMax(0.,box.right()-bounds.right()),
                            qMax(0.,bounds.top()-box.top())-qMax(0.,box.bottom()-bounds.bottom()));
        const auto moved=box.translated(delta);
        if (std::none_of(parts.cbegin(),parts.cend(),[&](const auto &other) {
                return &part!=&other && other.footprint.boundingRect().intersects(moved);
            }) && std::none_of(layout.connectors.cbegin(),layout.connectors.cend(),[&](const Slot &slot) {
                return slot.footprint.boundingRect().intersects(moved);
            }))
            part.footprint.translate(delta);
    }
    Placement plan(layout);
    const auto &m=machines[machine];
    const auto bus=[&](int flag) { return machine_has_bus(machine,flag)!=0; };
    const auto p=selectProfile(id,QString::fromUtf8(m.name),m.type,
                               int(std::count_if(layout.host().connectors.cbegin(),layout.host().connectors.cend(),
                                   [](const Slot &s){ return s.physical.bus==Bus::Pci; })),
                               bus(MACHINE_BUS_AGP),bus(MACHINE_BUS_PS2),bus(MACHINE_BUS_VLB),
                               bus(MACHINE_BUS_MCA),bus(MACHINE_BUS_EISA),bus(MACHINE_BUS_ISA16));
    const bool at=p.form==Form::XT || p.form==Form::AT || p.form==Form::BabyAT;
    plan.reserveBrackets(layout);
    const auto lower=rearPorts(layout,plan,machine,at,p.mirrored,hints);
    boardHardware(layout,plan,machine,at,p.mirrored,hints,lower,anchors);
}

static Expansion::Layout schematicLayout(int machine)
{
    using namespace Expansion::Templates;
    using Expansion::Part;
    const auto &m=machines[machine];
    const int type=m.type;
    const auto hints=boardHints(machine);
    const auto flags=m.flags | (hints.value("super_io").toBool() ? MACHINE_SUPER_IO : 0);
    const auto has=[&](uint64_t flag) { return (flags & flag)!=0; };
    const auto bus=[&](int flag) { return machine_has_bus(machine,flag)!=0; };
    const int pci=machine_get_pci_slot_count(machine,0);
    const int inferred=bus(MACHINE_BUS_PCI) ? std::max(1,int(hints.value("pci").toArray().size())) : 0;
    const Buses buses{pci<0 ? inferred : pci,
        bus(MACHINE_BUS_AGP) && !has(MACHINE_AGP_INTERNAL),bus(MACHINE_BUS_ISA),
        bus(MACHINE_BUS_ISA16),bus(MACHINE_BUS_VLB),bus(MACHINE_BUS_EISA),
        bus(MACHINE_BUS_MCA),bus(MACHINE_BUS_MCA32)};
    const bool ps2=bus(MACHINE_BUS_PS2);
    auto p=selectProfile(QString::fromUtf8(m.internal_name),QString::fromUtf8(m.name),
                         type,buses.pci,buses.agp,ps2,buses.vlb,buses.mca,buses.eisa,buses.isa16);
    // A fixed secondary bus has its own topology and renderer.
    if (machine_get_pci_slot_count(machine,1)>0) p.riser=false;
    const bool at=p.form==Form::XT || p.form==Form::AT || p.form==Form::BabyAT;
    const bool compact=p.depth<=190 || p.width<=205;
    const double d=p.depth, w=p.width;
    const auto point=[&](double x,double y) { return QPointF(x,p.mirrored ? w-y : y); };
    Expansion::Layout result;
    result.metric=true;
    result.rear="left";
    result.estimatedForm=p.name;
    result.outline=QPolygonF(QRectF(0,0,d,w));
    expansionRows(result,p,buses);
    Placement plan(result);
    auto put=[&](Part category,QString kind,QString name,QRectF rect) {
        if (rect.isEmpty()) return;
        auto c=component(category,kind,name,rect);
        c.package.insert("template",true);
        result.components.append(c);
    };
    for (const auto &pt : p.holes) {
        QRectF hole(QPointF(),connectorSize("mounting_hole"));
        hole.moveCenter(pt);
        if (plan.clear(hole)) {
            plan.reserve(hole);
            put(Part::Hole,"mounting_hole",tr("Mounting hole"),hole);
        }
    }
    if (result.riser) {
        const auto rect=plan.take({145,10},point(108,p.form==Form::NLX ? 6 : w*.5));
        put(Part::Header,"riser_socket",tr("PCI / ISA riser"),rect);
    }

    plan.reserveBrackets(result);
    const auto lower=rearPorts(result,plan,machine,at,p.mirrored,hints);

    const bool cartridge=type>=MACHINE_TYPE_SLOT1 && type<=MACHINE_TYPE_SLOT2;
    const bool dip=type<=MACHINE_TYPE_186;
    const double side=type==MACHINE_TYPE_SOCKET8 ? 82 : type<=MACHINE_TYPE_386DX ? 42 : 65;
    const auto cpuSize=cartridge ? QSizeF(type==MACHINE_TYPE_SLOT1_370 ? 65 : 46,
                                           type==MACHINE_TYPE_SLOT1 ? 133 : 153)
                      : dip ? QSizeF(20,54) : QSizeF(side,side);
    const auto cpuTarget=point(p.mirrored ? 69 : at ? d*.65 : d*.37,cartridge ? 82 : at ? w*.29 : 68);
    auto keepout=plan.take(cpuSize,cpuTarget,false,5);
    if (keepout.isEmpty()) keepout=plan.take(cpuSize,cpuTarget,false,1);
    auto cpu=keepout;
    if (cartridge && type!=MACHINE_TYPE_SLOT1_370) {
        cpu.setWidth(10);
        cpu.translate(4,0);
    }
    if (!cpu.isEmpty()) {
        put(Part::Cpu,"cpu_socket",tr("Processor"),cpu);
        result.components.last().package.insert("cpu_packages",int(m.cpu.package));
    }

    const bool narrow=type<=MACHINE_TYPE_386DX;
    const bool simm=!hints.contains("spd_mask") &&
                    (type<=MACHINE_TYPE_SOCKET7_3V || type==MACHINE_TYPE_SOCKET8);
    const QString memory=dip ? "ram_dip_socket" : narrow ? "ram_simm30" : simm ? "ram_simm72" : "ram_dimm168";
    const double pitch=dip ? 9.5 : 8.5;
    const double length=dip ? 20 : narrow ? 92 : simm ? 108 : 137;
    const int count=simm ? 4 : hints.value("sdram").toInt(hints.value("edo").toInt(compact ? 2 : 4));
    const auto ramTarget=point(d-(at ? 32 : 52),w*.36);
    int stacks=dip ? 9 : narrow ? 2 : 1;
    auto bank=plan.take({pitch*count,(length+2)*stacks},ramTarget,true);
    if (bank.isEmpty() && narrow && !dip) {
        stacks=1;
        bank=plan.take({pitch*count,length+2},ramTarget,true);
    }
    if (!bank.isEmpty()) {
        const bool horizontal=bank.width()>bank.height();
        for (int i=0;i<stacks*count;++i) {
            QRectF r(i%count*pitch+.6,i/count*(length+2)+1,pitch-1.2,length);
            if (horizontal) r={r.y(),r.x(),r.height(),r.width()};
            result.components.append(component(Part::Memory,memory,dip ? tr("DRAM") : tr("System memory"),
                                               r.translated(bank.topLeft())));
        }
    }

    const auto ics=chipsetParts(machine);
    auto chip=[&](QString kind,QString name,QPointF target,QString form) {
        const double side=chipsetSide(name,28);
        const auto rect=plan.take({side,side},target);
        if (rect.isEmpty()) return;
        auto c=component(Part::Chip,kind,name,rect);
        c.package={{"form",form}};
        result.components.append(c);
    };
    if (!ics.northbridge.isEmpty() && !ics.southbridge.isEmpty()) {
        chip("chipset_northbridge",ics.northbridge,point(d*.58,117),"bga");
        chip("chipset_southbridge",ics.southbridge,point(d*.72,w*.69),"bga");
    } else if (!ics.family.isEmpty())
        chip("chipset_generic",ics.family,point(d*.53,w*.38),"pqfp");

    if (onboardPciDevice(machine,true,PCI_CARD_SCSI)<0) {
        const auto *scsi=machine_get_scsi_device(machine);
        if (scsi) {
            const auto rect=plan.take({28,28},point(d-58,w-59));
            if (!rect.isEmpty()) result.components.append(scsiController(scsi,rect));
        }
    }
    boardHardware(result,plan,machine,at,p.mirrored,hints,lower);

    auto battery=[&](QString kind,QString label,QSizeF size) {
        put(Part::Battery,kind,label,plan.take(size,point(d*.72,w*.82)));
    };
    if (machines[machine].type >= MACHINE_TYPE_286) {
        switch (defaultBatteryStyleForMachine(machine)) {
            case BatteryStyle::VartaBlue:
                battery("battery_varta_blue", tr("Varta 3/60DK battery"), {36, 17});
                break;
            case BatteryStyle::VartaGreen:
                battery("battery_varta_green", tr("Varta 3/V80H battery"), {36, 17});
                break;
            case BatteryStyle::VartaMempac:
                battery("battery_varta_mempac", tr("Varta Mempac battery"), {34, 17});
                break;
            case BatteryStyle::DallasRtc:
                battery("battery_dallas", tr("Dallas DS12887 RTC"), {40, 20});
                break;
            case BatteryStyle::LithiumCylinder:
                battery("battery_lithium", tr("3.6V Lithium battery"), {36, 17});
                break;
            case BatteryStyle::ExternalPack:
                battery("battery_external", tr("External 6V battery pack"), {34, 24});
                break;
            case BatteryStyle::CoinCell:
            default:
                battery("coin_cell_holder", tr("CMOS battery"), {22, 22});
                break;
        }
    }
    return result;
}

static bool readBoardLayout(const QString &path, int id, Expansion::Layout &parsed, QString &error)
{
    if (!Expansion::readLayout(path,QString::fromUtf8(machine_get_internal_name_ex(id)),parsed,error))
        return false;
    fitBoardLayout(parsed,id);
    const int primary=machine_get_pci_slot_count(id,0);
    if (primary<0 && !parsed.riser) return true;
    if (parsed.riser && (primary<0 || parsed.riser->components.isEmpty() ||
                         parsed.riser->components.first().kind!="pci_bridge")) {
        error=tr("This riser does not match the machine's PCI bridge.");
        return false;
    }
    const int secondary=machine_get_pci_slot_count(id,1);
    int count=0;
    for (const auto &slot : parsed.host().connectors) {
        const bool pci=slot.physical.bus==Bus::Pci;
        if (pci) ++count;
        // A complete riser or a board with both buses must preserve the
        // machine's physical PCI order. Keep primary-only layouts valid.
        const bool fixed=pci && count>primary;
        if ((fixed && slot.id!="fixed.pci."+QString::number(count-primary)) ||
            (!fixed && slot.id.startsWith("fixed.pci."))) {
            error=tr("Invalid secondary PCI slot identifier.");
            return false;
        }
        if (slot.physical.bus==Bus::Agp && machine_has_flags(id,MACHINE_AGP_INTERNAL)) {
            error=tr("This machine uses AGP for onboard graphics and has no AGP slot.");
            return false;
        }
    }
    if (primary<0 || (count!=primary+secondary && (parsed.riser || count!=primary))) {
        error=tr("This machine has %1 primary and %2 secondary PCI slots.").arg(primary).arg(secondary);
        return false;
    }
    return true;
}

// Keep hard contradictions out, including profile-specific width, Pro
// and voltage restrictions. Prefer verified matches during slot assignment.
enum class Match { No, BusOnly, Verified };
static Match compatible(const Physical &card, const Physical &socket)
{
    if (Expansion::fits(card,socket)) return Match::Verified;
    if (card.bus!=socket.bus || (card.bus!=Bus::Pci && card.bus!=Bus::Agp)) return Match::No;
    if (card.pro && !socket.pro) return Match::No;
    if (card.width>socket.width && !card.narrower) return Match::No;
    if (card.voltages && socket.voltages && !(card.voltages & socket.voltages)) return Match::No;
    return Match::BusOnly;
}

static QString physicalName(Physical card)
{
    if (card.bus==Bus::Pci && !card.width) return QStringLiteral("PCI");
    Slot s;
    s.physical=card;
    return Expansion::slotName(s);
}

static QString cleanName(QString name)
{
    if (name.startsWith('[') && name.contains("] ")) name=name.mid(name.indexOf("] ")+2);
    return name.simplified();
}
}

SettingsExpansion::SettingsExpansion(Settings *parent) : QWidget(parent), settings(parent), sli(savedVoodooSli())
{
    connect(settings->machine,&SettingsMachine::expansionUnitChanged,this,[this] { rebuildBoards(); });
    setObjectName("settingsExpansion");
    if (!Expansion::CardArt::mountArtwork(this))
        qWarning("Expansion artwork unavailable. Using generic board components.");
    auto *page=new QVBoxLayout(this);
    page->setContentsMargins(0,0,0,0);
    auto *bar=new QHBoxLayout;
    summary=new QLabel(this);
    summary->setTextFormat(Qt::PlainText);
    summary->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    QFont bold=summary->font();
    bold.setBold(true);
    summary->setFont(bold);
    bar->addWidget(summary,1);
#ifdef PHYSICAL_STORAGE
    auto *cooling = new QPushButton(CoolingArt::icon(),tr("Case && cooling"),this);
    cooling->setObjectName("expansionCoolingButton");
    bar->addWidget(cooling);
    connect(cooling,&QPushButton::clicked,this,[this] {
        settings->ensurePage(Settings::PAGE_SOUND);
        if (!settings->sound->editCooling(this)) return;
        preview->showCooler=true;
        preview->socketOnly=false;
        refresh();
    });
#endif
    auto *routingBar=new QPushButton(settingsIcon("routing"),tr("Routing"),this);
    routingBar->setObjectName("expansionRouting");
    bar->addWidget(routingBar);
    connect(routingBar,&QPushButton::clicked,this,[this] { settings->openRouting(); });

    auto *options=new QPushButton(settingsIcon("settings"),tr("System"),this);
    auto *menu=new QMenu(options);
    auto link=[&](QString text,QString icon,int target) {
        menu->addAction(settingsIcon(icon),text,this,[this,target] { settings->openPageDialog(target); });
    };
    link(tr("Machine"),"machine",Settings::PAGE_MACHINE);
    link(tr("Input devices"),"input_devices",Settings::PAGE_INPUT);
    menu->addAction(settingsIcon("ports"),tr("Ports (COM && LPT)…"),this,[this] { settings->openPorts(); });
    menu->addSeparator();
    link(tr("Hard disks"),"hard_disk",Settings::PAGE_HARDDISKS);
    link(tr("Floppy && CD-ROM drives"),"floppy_and_cdrom_drives",Settings::PAGE_FLOPPYCDROM);
    link(tr("Other removable devices"),"other_removable_devices",Settings::PAGE_REMOVABLE);
    menu->addSeparator();
    auto *loadAction = menu->addAction(settingsIcon("isa_memory"), tr("Load layout…"), this, &SettingsExpansion::loadLayout);
    loadAction->setObjectName("expansionLoadLayout");
    options->setMenu(menu);
    bar->addWidget(options);
    page->addLayout(bar);
    tabs=new QTabBar(this);
    tabs->setObjectName("expansionBoards");
    tabs->setExpanding(false);
    tabs->setDrawBase(true);
    connect(tabs,&QTabBar::currentChanged,this,&SettingsExpansion::showBoard);
    auto *panels=new QHBoxLayout;
    page->addLayout(panels,1);
    boardGroup=new QGroupBox(tr("Motherboard"));
    auto *boardLayout=new QVBoxLayout(boardGroup);
    boardLayout->addWidget(tabs);
    auto *canvas=new QScrollArea;
    canvas->setObjectName("expansionCanvas");
    canvas->setWidgetResizable(true);
    canvas->setFrameShape(QFrame::NoFrame);
    preview=new ExpansionPreview(canvas);
#ifdef EXPANSION_BLOCK_DIAGRAM
    preview->setMinimumSize(444,410);
#elif defined(EXPANSION_CALLOUTS)
    if (expansion_labels)
        preview->setMinimumWidth(490);
#endif
    canvas->setWidget(preview);
    boardLayout->addWidget(canvas,1);
    panels->addWidget(boardGroup,1);
    preview->navigate=[this](int row) { selectRow(row); };
    preview->activate=[this](int row) { editRow(row); };
    preview->contextMenu=[this](int row, const QPoint &pos) { showSlotContextMenu(row, pos); };
    preview->canDragSlot=[this](int row) {
        const int i = row - FirstSlot;
        return i >= 0 && i < board().connectors.size() && board().connectors[i].fixedCard.isEmpty() &&
               !assignments.value(board().connectors[i].id).control.isEmpty();
    };
    preview->canDropSlot=[this](int fromRow, int toRow) { return canMoveSlot(fromRow, toRow); };
    preview->dropSlot=[this](int fromRow, int toRow) { moveSlotCard(fromRow, toRow); };

    auto *info=new QGroupBox(tr("Information"));
    info->setObjectName("expansionNote");
    info->setFixedWidth(std::clamp(fontMetrics().horizontalAdvance('M')*25,230,320));
    panels->addWidget(info);
    auto *side=new QVBoxLayout(info);
    auto *heading=new QHBoxLayout;
    noteIcon=new QLabel;
    heading->addWidget(noteIcon);
    noteTitle=new QLabel;
    noteTitle->setTextFormat(Qt::PlainText);
    noteTitle->setFont(bold);
    noteTitle->setWordWrap(true);
    heading->addWidget(noteTitle,1);
    side->addLayout(heading);
    noteValue=new QLabel;
    noteValue->setTextFormat(Qt::PlainText);
    noteValue->setWordWrap(true);
    side->addWidget(noteValue);
    description=new QLabel;
    description->setObjectName("expansionDescription");
    description->setTextFormat(Qt::PlainText);
    description->setWordWrap(true);
    side->addWidget(description);
    auto *actions=new QVBoxLayout;
    openBoard=new QPushButton(tr("View board"));
    openBoard->setObjectName("expansionOpenBoard");
    configure=new QPushButton(tr("Configure…"));
    configure->setObjectName("expansionConfigure");
    routing=new QPushButton(settingsIcon("routing"),tr("Routing…"));
    routing->setObjectName("expansionSlotRouting");
    removeCard=new QPushButton(tr("Remove"));
    removeCard->setObjectName("expansionRemove");
    assign=new QPushButton(tr("Add card…"));
    assign->setObjectName("expansionAssign");
    actions->addWidget(assign);
    actions->addWidget(openBoard);
    actions->addWidget(configure);
    actions->addWidget(routing);
    actions->addWidget(removeCard);
#ifndef EXPANSION_BLOCK_DIAGRAM
    preview->toggleSocket=new QPushButton;
    preview->toggleSocket->setObjectName("expansionSocketView");
    actions->addWidget(preview->toggleSocket);
    connect(preview->toggleSocket,&QPushButton::clicked,this,[this] {
#ifdef PHYSICAL_STORAGE
        if (preview->fanWidth && preview->primary>=0 &&
            preview->modelFor(preview->layout->components.at(preview->primary)).style!=ProcessorArt::Cartridge) {
            const bool cooler=preview->showCooler;
            preview->showCooler=preview->socketOnly;
            preview->socketOnly=!cooler && !preview->showCooler;
        } else
#endif
            preview->socketOnly=!preview->socketOnly;
        selectRow(currentRow());
    });
#endif
    side->addSpacing(6);
    side->addLayout(actions);

    installedHeading = new QLabel(tr("Installed cards"));
    installedHeading->setFont(bold);
    side->addSpacing(6);
    side->addWidget(installedHeading);
    installedList = new QListWidget;
    installedList->setObjectName("expansionInstalledList");
    installedList->setIconSize(QSize(16, 16));
    installedList->setFrameShape(QFrame::StyledPanel);
    installedList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    installedList->setMaximumHeight(210);
    side->addWidget(installedList);
    connect(installedList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (item) selectRow(item->data(Qt::UserRole).toInt());
    });
    connect(installedList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (item) {
            const int r = item->data(Qt::UserRole).toInt();
            selectRow(r);
            editRow(r);
        }
    });

    systemActions = new QWidget;
    auto *sysLayout = new QVBoxLayout(systemActions);
    sysLayout->setContentsMargins(0, 4, 0, 0);
    auto *sysMachine = new QPushButton(settingsIcon("machine"), tr("Machine…"));
    sysMachine->setObjectName("expansionMachine");
    connect(sysMachine, &QPushButton::clicked, this, [this] { settings->openPageDialog(Settings::PAGE_MACHINE); });
    auto *sysDrives = new QPushButton(settingsIcon("hard_disk"), tr("Drives"));
    auto *drivesMenu = new QMenu(sysDrives);
    drivesMenu->addAction(settingsIcon("hard_disk"), tr("Hard disks"), this, [this] { settings->openPageDialog(Settings::PAGE_HARDDISKS); });
    drivesMenu->addAction(settingsIcon("floppy_and_cdrom_drives"), tr("Floppy && CD-ROM drives"), this, [this] { settings->openPageDialog(Settings::PAGE_FLOPPYCDROM); });
    drivesMenu->addAction(settingsIcon("other_removable_devices"), tr("Other removable devices"), this, [this] { settings->openPageDialog(Settings::PAGE_REMOVABLE); });
    sysDrives->setMenu(drivesMenu);
    auto *sysPorts = new QPushButton(settingsIcon("ports"), tr("Ports (COM && LPT)…"));
    connect(sysPorts, &QPushButton::clicked, this, [this] { settings->openPorts(); });
    sysLayout->addWidget(sysMachine);
    sysLayout->addWidget(sysDrives);
    sysLayout->addWidget(sysPorts);
    side->addWidget(systemActions);
#ifndef EXPANSION_BLOCK_DIAGRAM
    preview->connectionText=new QLabel;
    preview->connectionText->setObjectName("expansionConnection");
    preview->connectionText->setTextFormat(Qt::PlainText);
    preview->connectionText->setWordWrap(true);
    preview->connectionText->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    side->addWidget(preview->connectionText);
#endif
    side->addStretch();
    status=new QLabel;
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    side->addWidget(status);
    for (auto *label : {noteTitle,noteValue,description,status}) {
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    }
    for (auto *b : findChildren<QPushButton *>()) b->setAutoDefault(false);
    connect(assign,&QPushButton::clicked,this,[this] { editRow(currentRow()); });
    connect(openBoard,&QPushButton::clicked,this,[this] {
        int i=currentRow()-FirstSlot;
        if (i>=0 && i<board().connectors.size())
            tabs->setCurrentIndex(1+hosts.indexOf(board().connectors[i].id));
    });
    connect(configure,&QPushButton::clicked,this,[this] {
        if (auto *button=configuration(currentRow())) button->click();
        refresh();
    });
    connect(routing,&QPushButton::clicked,this,[this] {
        settings->openRouting(routing->property("routingTab").toInt());
    });
    connect(removeCard,&QPushButton::clicked,this,[this] {
        removeSlot(currentRow());
    });
    if (settings->treeMode) treeBinding=new ExpansionTreeBinding(this);
}

const Expansion::Layout &SettingsExpansion::board() const
{
    return active ? children.at(active-1) : layout;
}

int SettingsExpansion::currentRow() const
{
    return preview->selected;
}
QVector<int> SettingsExpansion::memoryCapacities() const
{
    return Expansion::Memory::populate(layout, machine, preview->cpuPackage,
                                       settings->machine->currentRamKiB(),
                                       machine_get_max_ram(settings->currentMachine()),
                                       preview->memoryHints, preview->memoryConfig).capacityKiB;
}
QByteArray SettingsExpansion::section() const
{
    return ("Expansion " + machine).toUtf8();
}

void SettingsExpansion::onCurrentMachineChanged(int id)
{
    // Machine changes need the regular pages' compatibility checks.
    if (id!=::machine) ensureCardPages();
    machine = QString::fromUtf8(machine_get_internal_name_ex(id));
    preview->memoryHints=boardHints(id);
    preview->memoryConfig=config_get_string(section().constData(),"memory_banks",nullptr);
    preview->savedMemoryConfig=preview->memoryConfig;
    preview->profiles.clear();
    const auto target = section();
    for (int slot = 0; slot < SPD_MAX_SLOTS; ++slot) {
        uint8_t bytes[SPD_DATA_SIZE];
        if (spd_read_dump(target.constData(), slot, bytes))
            preview->profiles.insert(slot, QByteArray(reinterpret_cast<const char *>(bytes), SPD_DATA_SIZE));
    }
    preview->savedProfiles = preview->profiles;
    preview->appearances.clear();
    for (const auto *f=cpu_families; f->package; ++f) {
        const auto family=QString::fromUtf8(f->internal_name);
        for (auto *c=f->cpus; c->cpu_type; ++c) {
            const QString speed=QString::fromUtf8(c->name);
            const auto options=ProcessorArt::finishes(family,speed);
            if (options.size()<2) continue;
            const auto key=ProcessorArt::finishKey(family,speed);
            const QString value=QString::fromUtf8(config_get_string(section().constData(),key.toUtf8().constData(),nullptr));
            for (const auto &option:options)
                if (option.key==value && option.key!=options.first().key) preview->appearances.insert(key,value);
        }
    }
    if (const QString bs = QString::fromUtf8(config_get_string(section().constData(), "battery_style", nullptr));
        !bs.isEmpty())
        preview->appearances.insert(QStringLiteral("battery_style"), bs);
    for (auto it=preview->coprocessors.types.cbegin();it!=preview->coprocessors.types.cend();++it) {
        if (it->size()<2) continue;
        const auto key="fpu_package_"+it.key();
        const auto value=QString::fromUtf8(config_get_string(section().constData(),key.toUtf8().constData(),nullptr));
        if (!value.isEmpty() && preview->coprocessors.lookup(it.key(),value).id==value)
            preview->appearances.insert(key,value);
    }
    preview->savedAppearances=preview->appearances;
    layoutPath.clear();
    preview->socketOnly=false;
    preview->batteryRemoved=false;
    nvrResetPending=false;
    layoutError.clear();
    schematic=false;
    active=0;
    preview->layout=nullptr;
    children.clear();
    hosts.clear();
    savedPath = QString::fromUtf8(config_get_string(section().constData(), "layout", nullptr));
    layout = {};
    assignments.clear();
    savedAssignments.clear();
    // Older builds stored the absolute path of the shipped layout. Resolve
    // it again after an upgrade to a pack-only installation.
    const auto bundled = QStringLiteral(":/assets/expansion/") + machine + ".json";
    const bool missingDefault = !savedPath.isEmpty() && !QFileInfo::exists(savedPath) &&
        QDir::fromNativeSeparators(savedPath).endsWith(bundled.mid(1)) && QFile::exists(bundled);
    if (!savedPath.isEmpty() && savedPath != bundled && !missingDefault) {
        QString error;
        Expansion::Layout parsed;
        if (readBoardLayout(savedPath,id,parsed,error)) {
            applyLayout(savedPath, parsed, true);
            return;
        }
        layoutPath = savedPath;
        layoutError=error;
        schematic=true;
        layout=schematicLayout(id);
        rebuildBoards();
        return;
    }

    char assetPath[1024] = {};
    const QByteArray assetRel = "assets/expansion/" + machine.toUtf8() + ".json";
    if (asset_getfile(assetRel.constData(), assetPath, sizeof(assetPath))) {
        const QString path = QString::fromUtf8(assetPath);
        QString error;
        Expansion::Layout parsed;
        if (readBoardLayout(path, id, parsed, error)) {
            applyLayout(path, parsed, true);
            return;
        }
    }

    const QStringList candidates = {
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/assets/expansion/" + machine + ".json",
        QCoreApplication::applicationDirPath() + "/assets/expansion/" + machine + ".json",
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/expansion/" + machine + ".json",
        QCoreApplication::applicationDirPath() + "/expansion/" + machine + ".json",
        bundled
    };
    for (const auto &path : candidates) {
        QString error;
        Expansion::Layout parsed;
        if (QFileInfo::exists(path) && readBoardLayout(path, id, parsed, error)) {
            applyLayout(path, parsed, true);
            return;
        }
    }
    schematic=true;
    layout=schematicLayout(id);
    applyLayout({},layout,true);
}

void SettingsExpansion::loadLayout()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("Load expansion layout"), layoutPath, tr("Board layouts (*.json)"));
    if (path.isEmpty())
        return;
    Expansion::Layout parsed;
    QString error;
    if (!readBoardLayout(path,settings->currentMachine(),parsed,error)) {
        QMessageBox::warning(this, tr("Expansion layout"), error);
        return;
    }
    applyLayout(path, parsed, path == savedPath);
}

void SettingsExpansion::applyLayout(const QString &path, const Expansion::Layout &parsed, bool fromConfig)
{
    schematic=path.isEmpty();
    layoutError.clear();
    layoutPath = path;
    layout = parsed;
    preview->socketOnly=false;
    if (layout.outline.boundingRect().isEmpty()) {
        QRectF extent;
        for (const auto &s : layout.connectors) extent=extent.united(s.footprint.boundingRect());
        for (const auto &p : layout.components) extent=extent.united(p.footprint.boundingRect());
        layout.outline=QPolygonF(extent.adjusted(-5,-5,5,5));
    }
    assignments.clear();
    if (fromConfig) {
        savedPath = path;
        auto load=[&](const QString &id) {
            const QByteArray value(config_get_string(section().constData(), allocationKey(id).constData(), nullptr));
            const auto chunks = value.split('|');
            const bool partner=chunks.size()==3 && chunks.first()==voodooControl && chunks.last()=="2";
            if ((chunks.size()==2 || partner) && !chunks.first().isEmpty() && !chunks[1].isEmpty())
                assignments.insert(id, {chunks.first(), QString::fromUtf8(chunks[1]), partner});
        };
        for (const auto &slot : layout.connectors) load(slot.id);
        const auto fixed=fixedPciBoard(settings->currentMachine(),layout);
        for (const auto &slot : fixed.connectors) load(slot.id);
        for (const auto &slot : layout.host().connectors) {
            const auto code=assignments.value(slot.id).control;
            if (!extender(code)) continue;
            const auto downstream=backplane(code,slot.physical);
            for (const auto &child : downstream.connectors)
                if (child.fixedCard.isEmpty()) load(child.id);
        }
        savedAssignments = assignments;
    }
    // Intel's XT installation instructions allow slots 5 and 6. Preserve
    // a saved card in slot 5 by using 6 when it is free.
    if (machine=="ibmxt_inboard386" && layout.connectors.size()>=6) {
        const int index=assignments.contains(layout.connectors[4].id) &&
                        !assignments.contains(layout.connectors[5].id) ? 5 : 4;
        auto &slot=layout.connectors[index];
        slot.fixedCard=tr("Intel Inboard 386/PC");
        assignments.remove(slot.id);
    }
    rebuildBoards();
}


QString SettingsExpansion::assignedName(const QString &slot, Physical *physical, const device_t **device) const
{
    const auto a=assignments.value(slot);
    if (a.control.isEmpty()) return {};
    if (extender(a.control)) {
        if (physical) *physical = a.control==pciBridge ? Physical{Bus::Pci,32} : Physical{Bus::Isa,8};
        return adapterName(a.control);
    }
    auto remember = [&](const device_t *dev) {
        if (device) *device=dev;
        if (physical) *physical=Expansion::cardPhysical(a.card,dev->flags,layout.cardProfiles.value(a.card));
    };
    if (const int capSlot = captureControlSlot(a.control); capSlot >= 0) {
        const int type = settings->currentCaptureCard(capSlot);
        const device_t *dev = type > CAPTURE_CARD_NONE ? capture_card_get_device(type) : nullptr;
        if (dev && dev->internal_name && a.card == QString::fromUtf8(dev->internal_name)) {
            remember(dev);
            return cleanName(QString::fromUtf8(dev->name));
        }
        return {};
    }
    for (const auto &control : cardControls(settings->currentMachine())) {
        if (control.name!=a.control) continue;
        const auto key=QString::fromLatin1(a.control);
        if (control.single) {
            auto *check=settings->findChild<QCheckBox *>(key);
            if ((check ? check->isChecked() : control.configured!=0) && a.card==QString::fromUtf8(control.single->internal_name)) {
                remember(control.single);
                const auto name=check ? check->text().remove('&') : cleanName(QString::fromUtf8(control.single->name));
                if (control.single==&voodoo_device && sli) return tr("%1 (SLI)").arg(name);
                return a.sliPartner ? QString() : name;
            }
            return {};
        }
        auto *combo=settings->findChild<QComboBox *>(key);
        auto *dev=cardAt(combo,control,combo ? combo->currentIndex() : -1);
        if (dev && a.card==QString::fromUtf8(dev->internal_name)) {
            remember(dev);
            return cleanName(combo ? combo->currentText() : QString::fromUtf8(dev->name));
        }
    }
    return {};
}

bool SettingsExpansion::accepts5161(int row) const
{
    const auto &slot=layout.connectors[row];
    // The 5160's eighth slot requires a card-select response. The
    // extender does not supply it. The XT Model 286 is a 5162.
    const bool xt=machine=="ibmxt" || machine=="ibmxt86" || machine=="ibmxt_inboard386";
    return !(xt && row==7) && slot.fixedCard.isEmpty() &&
           Expansion::fits({Bus::Isa,8},slot.physical);
}

void SettingsExpansion::sync5161()
{
    // The machine option controls presence. The layout only stores where
    // the extender and its downstream cards were last installed.
    const auto unit=settings->machine->expansionUnit();
    const bool enabled=unit==SettingsMachine::ExpansionUnit::Enabled;
    bool installed=false;
    QString host;
    int best=0;
    for (int i=0;i<layout.connectors.size();++i) {
        const auto &slot=layout.connectors[i];
        const auto code=assignments.value(slot.id).control;
        if (code==ibm5161) {
            assignments.remove(slot.id);
            installed=true;
        }
        if (!enabled || !accepts5161(i) || (extender(code) && code!=ibm5161)) continue;
        // Prefer a saved location, then a free 8-bit slot. If full, the
        // displaced card stays configured and syncDevices rehomes it.
        const int rank=code==ibm5161 ? 5 : (code.isEmpty() ? 3 : 1)+(slot.physical.width==8);
        if (rank>best) {
            host=slot.id;
            best=rank;
        }
    }
    if (!host.isEmpty()) {
        assignments.insert(host,{ibm5161,QString::fromLatin1(ibm5161)});
    } else if (installed || unit!=SettingsMachine::ExpansionUnit::Unsupported) {
        for (int i=1;i<=7;++i) assignments.remove("secondary.5161."+QString::number(i));
    }
}

void SettingsExpansion::rebuildBoards(int preferred)
{
    sync5161();
    QSignalBlocker block(tabs);
    preview->layout=nullptr;
    while (tabs->count()) tabs->removeTab(0);
    children.clear();
    hosts.clear();
    const int machineId=settings->currentMachine();
    auto fixed=fixedPciBoard(machineId,layout);
    tabs->addTab(settingsIcon("machine"),tr("Motherboard"));
    const int primary=machine_get_pci_slot_count(machineId,0);
    const int secondary=machine_get_pci_slot_count(machineId,1);
    auto &host=layout.riser ? fixed : layout;
    if (secondary>0) {
        int pci=0, other=primary+secondary;
        for (auto &slot : host.connectors)
            slot.number=slot.physical.bus==Bus::Pci ? ++pci : ++other;
    }
    if (!fixed.connectors.isEmpty()) {
        children.append(fixed);
        hosts.append(QString());
        tabs->addTab(settingsIcon("isa_memory"),layout.riser ? tr("PCI / ISA riser") : tr("Secondary PCI"));
    }
    for (int i=0;i<host.connectors.size();++i) {
        const auto &slot=host.connectors[i];
        auto code=assignments.value(slot.id).control;
        if (!extender(code)) continue;
        children.append(backplane(code,slot.physical));
        hosts.append(slot.id);
        const auto label=code==pciBridge ? tr("PCI bridge · Slot %1") :
                         code==ibm5161 ? tr("IBM 5161 · Slot %1") : tr("ISA riser · Slot %1");
        tabs->addTab(settingsIcon("isa_memory"),label.arg(host.slotNumber(i)));
    }
    preferred=std::clamp(preferred,0,int(children.size()));
    tabs->setCurrentIndex(preferred);
    showBoard(preferred);
}

void SettingsExpansion::showBoard(int index)
{
    if (index<0 || index>children.size()) return;
    active=index;
    preview->layout=nullptr;
    preview->hovered=-1;
#ifndef EXPANSION_BLOCK_DIAGRAM
    preview->clearConnection();
    preview->chipAreas.clear();
#endif
    preview->selected=-1;
    tabs->setVisible(tabs->count()>1);
    boardGroup->setTitle(tabs->count()>1 ? tr("Boards") : tr("Motherboard"));
    refresh();
}

// Reconcile cards already configured in classic settings without altering
// their device controls. Explicit allocations always precede automatic ones.
void SettingsExpansion::syncDevices()
{
    QVector<Slot> all;
    for (const auto &slot : layout.connectors)
        if (slot.fixedCard.isEmpty()) all.append(slot);
    for (const auto &child : children)
        for (const auto &slot : child.connectors)
            if (slot.fixedCard.isEmpty()) all.append(slot);
    // Both PCI cards belong to one device and share a single Display control.
    // Keep the partner distinct even if it precedes the original slot.
    QSet<QPair<QByteArray,bool>> used;
    QSet<QString> shared;
    const auto voodoo=QString::fromUtf8(voodoo_device.internal_name);
    const auto voodooCard=Expansion::cardPhysical(voodoo,voodoo_device.flags,layout.cardProfiles.value(voodoo));
    for (const auto &slot : all) {
        auto a=assignments.value(slot.id);
        if (a.control.isEmpty()) continue;
        if (used.contains({a.control,a.sliPartner}) || assignedName(slot.id).isEmpty() ||
            (a.control==voodooControl && compatible(voodooCard,slot.physical)==Match::No) ||
            (!slot.bay.isEmpty() && shared.contains(slot.bay))) {
            assignments.remove(slot.id);
            continue;
        }
        used.insert({a.control,a.sliPartner});
        if (!slot.bay.isEmpty()) shared.insert(slot.bay);
    }
    auto place=[&](const Physical &card,const Assignment &a) {
        if (used.contains({a.control,a.sliPartner})) return true;
        const Slot *best=nullptr;
        int rank=0;
        for (const auto &slot : all) {
            if (assignments.contains(slot.id) || shared.contains(slot.bay)) continue;
            auto match=compatible(card,slot.physical);
            if (match==Match::No) continue;
            int value=(match==Match::Verified ? 4 : 1)+(card.bus==slot.physical.bus ? 2 : 0)+(card.width==slot.physical.width ? 1 : 0);
            if (value>rank) { rank=value; best=&slot; }
        }
        if (!best) return false;
        assignments.insert(best->id,a);
        if (!best->bay.isEmpty()) shared.insert(best->bay);
        return true;
    };
    unplaced.clear();
    missingSliSlot=false;
    for (const auto &control : cardControls(settings->currentMachine())) {
        if (sli && control.single==&voodoo_device) {
            auto *check=settings->findChild<QCheckBox *>(voodooControl);
            if (check ? check->isChecked() : control.configured!=0)
                missingSliSlot=!place(voodooCard,{control.name,voodoo}) || !place(voodooCard,{control.name,voodoo,true});
            continue;
        }
        if (used.contains({control.name,false})) continue;
        auto name=QString::fromLatin1(control.name);
        auto *combo=settings->findChild<QComboBox *>(name);
        auto *check=settings->findChild<QCheckBox *>(name);
        const device_t *dev=control.single ? ((check ? check->isChecked() : control.configured!=0) ? control.single : nullptr) :
            cardAt(combo,control,combo ? combo->currentIndex() : -1);
        if (!dev || !dev->internal_name || (dev->flags & DEVICE_ONBOARD)) continue;
        QString id=QString::fromUtf8(dev->internal_name);
        const auto card=Expansion::cardPhysical(id,dev->flags,layout.cardProfiles.value(id));
        if (card.bus!=Bus::Unknown && !place(card,{control.name,id}))
            unplaced.append(combo ? cleanName(combo->currentText()) : check ? check->text() : cleanName(QString::fromUtf8(dev->name)));
    }
    for (int s = 0; s < CAPTURE_CARD_MAX; ++s) {
        const QByteArray ctrl = QByteArray(capturePrefix) + QByteArray::number(s);
        if (used.contains({ctrl, false}))
            continue;
        const int type = settings->currentCaptureCard(s);
        const device_t *dev = type > CAPTURE_CARD_NONE ? capture_card_get_device(type) : nullptr;
        if (!dev || !dev->internal_name)
            continue;
        const QString id = QString::fromUtf8(dev->internal_name);
        const auto card = Expansion::cardPhysical(id, dev->flags, layout.cardProfiles.value(id));
        if (card.bus != Bus::Unknown && !place(card, {ctrl, id}))
            unplaced.append(cleanName(QString::fromUtf8(dev->name)));
    }
}

QString SettingsExpansion::sliLink(const QString &slot) const
{
    for (int i=0;i<=children.size();++i) {
        const auto &other=i ? children.at(i-1) : layout;
        for (int j=0;j<other.connectors.size();++j) {
            const auto &id=other.connectors.at(j).id;
            if (id!=slot && assignments.value(id).control==voodooControl)
                return tr("SLI partner on %1, slot %2. Both cards share the same settings.").arg(tabs->tabText(i)).arg(other.slotNumber(j));
        }
    }
    return tr("SLI partner missing");
}

bool SettingsExpansion::validateSlots()
{
    if (!sli) return true;
    syncDevices();
    if (!missingSliSlot || (!layoutError.isEmpty() && sli==savedVoodooSli())) return true;
    QMessageBox warning(QMessageBox::Warning,tr("Voodoo SLI"),
        tr("Voodoo SLI requires two compatible PCI slots. Free a slot or turn off SLI in the Voodoo settings."),
        QMessageBox::Cancel,settings);
    auto *display=warning.addButton(tr("Display settings…"),QMessageBox::ActionRole);
    warning.exec();
    if (warning.clickedButton()==display) settings->openPageDialog(Settings::PAGE_DISPLAY);
    return false;
}

QPushButton *SettingsExpansion::configuration(int row) const
{
    int i=row-FirstSlot;
    if (i<0 || i>=board().connectors.size()) return nullptr;
    auto a=assignments.value(board().connectors[i].id);
    if (a.control.isEmpty() || extender(a.control)) return nullptr;
    for (const auto &c:cardControls(settings->currentMachine())) {
        if (c.name!=a.control) continue;
        switch (c.editor) {
            case Editor::DISPLAY: settings->ensurePage(Settings::PAGE_DISPLAY); break;
            case Editor::SOUND: settings->ensurePage(Settings::PAGE_SOUND); break;
            case Editor::NETWORK: settings->ensurePage(Settings::PAGE_NETWORK); break;
            case Editor::PORTS: settings->ensurePage(Settings::PAGE_PORTS); break;
            case Editor::STORAGE: settings->ensurePage(Settings::PAGE_STORAGE); break;
            case Editor::OTHER: settings->ensurePage(Settings::PAGE_OTHER); break;
        }
        return configButton(settings,a.control);
    }
    return nullptr;
}
bool SettingsExpansion::selectManagerDevice(const QString &target, const QByteArray &control)
{
    auto select = [this](int boardIndex, int row) {
        tabs->setCurrentIndex(boardIndex);
        selectRow(row);
        preview->setFocus(Qt::OtherFocusReason);
        return true;
    };
    if (target == "Machine")
        return select(0, -1);

    if (target == "CPU" || target == "Memory") {
        const bool memory = target == "Memory";
#ifdef EXPANSION_BLOCK_DIAGRAM
        return select(0, memory ? MemoryRow : CpuRow);
#else
        for (int i = 0; i < layout.components.size(); ++i) {
            if (memory ? layout.components[i].type == Expansion::Part::Memory : i == preview->primary)
                return select(0, FirstSlot + layout.connectors.size() + i);
        }
        return false;
#endif
    }

    if (control.isEmpty())
        return false;
    // The configuration control identifies the instance even for two identical cards.
    for (int b = 0; b <= children.size(); ++b) {
        const auto &board = b ? children.at(b - 1) : layout;
        for (int i = 0; i < board.connectors.size(); ++i) {
            const auto card = assignments.value(board.connectors[i].id);
            if (card.control == control && !card.sliPartner)
                return select(b, FirstSlot + i);
        }
#ifndef EXPANSION_BLOCK_DIAGRAM
        if (control.startsWith("comboBoxSCSI")) {
            const int index = control.mid(sizeof("comboBoxSCSI") - 1).toInt() - 1;
            if (index >= 0 && index < 4 && settings->currentScsiCard(index) == SCSI_CARD_INTERNAL)
                for (int i = 0; i < board.components.size(); ++i)
                    if (board.components[i].kind == "onboard_scsi")
                        return select(b, FirstSlot + board.connectors.size() + i);
        }
#endif
    }
    return false;
}

void SettingsExpansion::selectRow(int row)
{
    if (row<0 || row>=preview->tips.size())
        row=-1;
    preview->selected=row;
    preview->update();
    const int block = row < 0 ? -1 : row - preview->blockStart();
    noteValue->setVisible(block < 0 || preview->blocks.at(block).driveChannel < 0);
    if (treeBinding) treeBinding->selected(row);
    if (row<0) {
        noteIcon->setPixmap(settingsIcon(active ? "isa_memory" : "machine").pixmap(24,24));
        noteTitle->setText(active ? tabs->tabText(active) : tr("System"));
        noteValue->setText(active ? boardName() : preview->captions.value(CpuRow));
        if (active) {
            description->setText(upstreamDescription());
        } else {
            QStringList lines;
            const int mid = settings->currentMachine();
            if (const char *cs = machine_chipset_description(mid); cs && *cs)
                lines << tr("Chipset: %1").arg(QString::fromUtf8(cs));
            lines << tr("Memory: %1").arg(preview->captions.value(MemoryRow));
            int hdds = 0, fdds = 0, cds = 0;
            for (int k = 0; k < HDD_NUM; ++k) if (hdd[k].bus_type != HDD_BUS_DISABLED) ++hdds;
            for (int k = 0; k < FDD_NUM; ++k) if (fdd_get_type(&drives[k]) != 0) ++fdds;
            cds = settings->configuredCdroms().size();
            QStringList storage;
            if (hdds) storage << tr("%1 HDD").arg(hdds);
            if (fdds) storage << tr("%1 Floppy").arg(fdds);
            if (cds)  storage << tr("%1 CD-ROM").arg(cds);
            if (!storage.isEmpty())
                lines << tr("Storage: %1").arg(storage.join(QStringLiteral(" · ")));
            description->setText(lines.join(QLatin1Char('\n')));
        }
        installedList->clear();
        for (int i = 0; i < board().connectors.size(); ++i) {
            const auto &s = board().connectors[i];
            const QString nm = s.fixedCard.isEmpty() ? assignedName(s.id) : s.fixedCard;
            if (nm.isEmpty())
                continue;
            const auto a = assignments.value(s.id);
            QString ic = QStringLiteral("isa_memory");
            if (isCaptureControl(a.control))
                ic = QStringLiteral(":/menuicons/qt/icons/take_screenshot.ico");
            else if (!a.control.isEmpty() && !extender(a.control)) {
                for (const auto &c : cardControls(settings->currentMachine()))
                    if (c.name == a.control) { ic = c.icon; break; }
            }
            auto *item = new QListWidgetItem(settingsIcon(ic),
                tr("%1 · %2").arg(board().slotNumber(i), 2, 10, QChar('0')).arg(nm), installedList);
            item->setData(Qt::UserRole, FirstSlot + i);
        }
        const bool hasCards = installedList->count() > 0;
        installedHeading->setVisible(hasCards);
        installedList->setVisible(hasCards);
        systemActions->setVisible(!active);
        for (auto *button : {assign,configure,routing,removeCard,openBoard,preview->toggleSocket})
            if (button) button->hide();
        return;
    }
    installedHeading->hide();
    installedList->hide();
    systemActions->hide();
    const int i=row-FirstSlot;
    bool slot=i>=0 && i<board().connectors.size();
    auto a=slot ? assignments.value(board().connectors[i].id) : Assignment{};
    if (preview->toggleSocket) preview->toggleSocket->hide();
    configure->setVisible(slot && !a.control.isEmpty() && !extender(a.control) && !isCaptureControl(a.control));
    configure->setEnabled(false);
    removeCard->setVisible(slot && !a.control.isEmpty() && board().connectors[i].fixedCard.isEmpty());
    int routingTab=-1;
    if (slot && !a.control.isEmpty() && !extender(a.control)) {
        if (a.control.startsWith("comboBoxVideo") || a.control.contains("Voodoo") || a.control.contains("PowerVR") ||
            a.control.contains("8514") || a.control.contains("Xga") || a.control.contains("Da2") || isCaptureControl(a.control))
            routingTab=0;
        else if (a.control.startsWith("comboBoxSound"))
            routingTab=1;
        else if (a.control.contains("MPU401"))
            routingTab=2;
    } else if (!slot && row>=preview->blockStart()) {
        const int targetPage=preview->blocks[row-preview->blockStart()].page;
        if (targetPage==Settings::PAGE_DISPLAY) routingTab=0;
        else if (targetPage==Settings::PAGE_SOUND) routingTab=1;
    }
    routing->setVisible(routingTab>=0);
    routing->setProperty("routingTab",routingTab);
    openBoard->setVisible(extender(a.control));
    assign->setVisible(!slot || board().connectors[i].fixedCard.isEmpty());
    assign->setEnabled(!slot || (layoutError.isEmpty() && !occupiedBay(board().connectors[i])));
    assign->setText(!slot ? tr("Change…") : a.control.isEmpty() ? tr("Add card…") : tr("Change card…"));
    QString icon="machine";
    if (row<FirstSlot) {
        noteTitle->setText(row==CpuRow ? tr("Processor") : tr("System memory"));
        if (row==MemoryRow) icon="memory_module";
    } else if (slot) {
        noteTitle->setText(tr("Slot %1 · %2").arg(board().slotNumber(i)).arg(Expansion::slotName(board().connectors[i])));
        icon="isa_memory";
        if (isCaptureControl(a.control)) {
            icon=QStringLiteral(":/menuicons/qt/icons/take_screenshot.ico");
        } else if (!a.control.isEmpty() && !extender(a.control)) {
            for (const auto &c : cardControls(settings->currentMachine())) {
                if (c.name!=a.control) continue;
                icon=c.icon;
                if (auto *button=configButton(settings,a.control))
                    configure->setEnabled(button->isEnabled());
                else {
                    const auto *dev=c.single ? c.single : cardAt(nullptr,c,-1);
                    configure->setEnabled(dev && device_has_config(dev));
                }
                break;
            }
        }
    } else {
        const auto &b=preview->blocks[row-preview->blockStart()];
#ifdef EXPANSION_BLOCK_DIAGRAM
        noteTitle->setText(row==preview->blockStart() ? b.icon : tr("Onboard device"));
        if (row!=preview->blockStart()) icon=b.icon;
        assign->setVisible(b.page>=0);
        assign->setText(tr("Settings…"));
#else
        const auto &part=board().components.at(row-preview->blockStart());
        if (b.driveChannel>=0) {
            noteIcon->setPixmap(settingsIcon(b.icon).pixmap(24,24));
            noteTitle->setText(b.label);
            const auto drives = settings->headerDrives(b.page, b.driveChannel);
            description->setText(drives.text);
            assign->setText(tr("Drives…"));
            assign->setEnabled(!drives.units.isEmpty());
            return;
        }
        bool cpu=part.type==Expansion::Part::Cpu;
        bool ram=part.type==Expansion::Part::Memory;
        const bool battery = isBatteryRtcComponent(part);
        const BatteryStyle bStyle = battery ? batteryStyleFor(part, settings->currentMachine(),
                                                              preview->appearances.value(QStringLiteral("battery_style")))
                                            : BatteryStyle::CoinCell;
        noteTitle->setText(cpu ? tr("Processor") : ram ? tr("System memory") :
            battery ? (bStyle == BatteryStyle::DallasRtc ? tr("RTC / CMOS module") : tr("CMOS battery")) :
            part.kind=="pci_bridge" ? tr("PCI bridge") : part.kind=="onboard_scsi" ? tr("SCSI controller") :
            part.kind=="riser_socket" ? tr("Riser connector") :
            part.kind.startsWith("fpu_") ? tr("Math coprocessor") :
            part.kind=="socket_pga" ? tr("PGA socket") :
            part.type==Expansion::Part::Chip ? tr("Integrated circuit") :
            part.type==Expansion::Part::Port ? tr("Rear I/O") : tr("Board component"));
        icon=b.icon;
        const bool primary=cpu && row-preview->blockStart()==preview->primary;
        if (primary && preview->modelFor(part).style!=ProcessorArt::Flat && !preview->cpuId.isEmpty()) {
            const bool cartridge=preview->modelFor(part).style==ProcessorArt::Cartridge;
            QString action=preview->socketOnly ? tr("Show processor") : cartridge ? tr("Show slot") : tr("Show socket");
#ifdef PHYSICAL_STORAGE
            if (preview->fanWidth && !cartridge) {
                if (preview->socketOnly) action=tr("Show cooler");
                else if (preview->showCooler) action=tr("Show processor");
            }
#endif
            preview->toggleSocket->setText(action);
            preview->toggleSocket->show();
        }
        const bool fpu=part.kind.startsWith("fpu_");
        assign->setVisible(primary || ram || fpu || battery || b.page>=0);
        assign->setText(battery ? (bStyle == BatteryStyle::DallasRtc
                                       ? (preview->batteryRemoved ? tr("Reinstall RTC module") : tr("Remove RTC module"))
                                       : (preview->batteryRemoved ? tr("Reinstall battery") : tr("Remove battery")))
                                : (cpu || ram || fpu ? tr("Change…") : tr("Settings…")));
#endif
    }
    if (row>=preview->blockStart() && preview->blocks[row-preview->blockStart()].page==Settings::PAGE_EXPANSION)
        assign->setText(!active || (layout.riser && !fixedBridgeActive()) ? tr("View riser") : tr("View motherboard"));
    noteIcon->setPixmap(settingsIcon(icon).pixmap(24,24));
    noteValue->setText(preview->captions.value(row));
    description->setText(preview->tips.value(row));
}

void SettingsExpansion::refresh()
{
    syncDevices();
    preview->layout=&board();
    preview->mainBoard=!active;
    preview->occupied.clear();
    preview->cardEdges.clear();
    preview->cardModels.clear();
    preview->tips.clear();
    preview->captions.clear();
    auto &blocks=preview->blocks;
    blocks.clear();
    // Other pages also have a comboBoxSpeed (e.g. the hard disk preset).
    auto text=[&](const char *name) {return settings->machine->findChild<QComboBox *>(name)->currentText();};
    const int id=settings->currentMachine();
    auto cpu=text("comboBoxCPU");
    const auto *family=settings->machine->findChild<QComboBox *>("comboBoxCPU");
    preview->stepping=ProcessorRevision::selected(settings->machine->findChild<QComboBox *>("comboBoxStepping"));
    preview->cpuSpeed=text("comboBoxSpeed");
    if (!preview->cpuSpeed.isEmpty()) cpu+=tr(" · %1 MHz").arg(preview->cpuSpeed);
    preview->machineName=machine;
    preview->x87={};
    preview->weitek={};
    preview->cpuId.clear();
    preview->cpuVendor.clear();
    preview->cpuPackage=0;
    if (family->currentIndex()>=0 && family->currentData().isValid()) {
        const auto &selected=cpu_families[family->currentData().toInt()];
        preview->cpuPackage=selected.package;
        preview->cpuId=QString::fromUtf8(selected.internal_name);
        preview->cpuVendor=QString::fromUtf8(selected.manufacturer);
        const auto fpu=settings->machine->findChild<QComboBox *>("comboBoxFPU");
        const auto key=ProcessorArt::Fpu::family(fpu->currentData().toInt(),selected.package);
        preview->x87=preview->coprocessors.lookup(key,preview->appearances.value("fpu_package_"+key));
        const auto w=settings->machine->findChild<QCheckBox *>("checkBoxWeitek");
        if (w->isEnabled() && w->isChecked())
            preview->weitek=preview->coprocessors.lookup(weitek_4167_supported(&selected,id)?"4167":"3167");
    }
#ifdef PHYSICAL_STORAGE
    const auto cooling=settings->sound ? settings->sound->cpuCooling()
                                       : qMakePair(QByteArray(fan_models[PS_FAN_CPU]),fan_cpu_rpm);
    preview->fanId=cooling.first;
    const auto *fan=ps_fan_profile_find(PS_FAN_CPU,preview->fanId.constData());
    preview->fanWidth=!active && cooling.second && storage_cpu_fan_supported(preview->cpuPackage)
                      ? (fan ? fan->width_mm : 50) : 0;
#endif
    // Reserve separate bays on the estimated layout. A measured board only
    // receives a companion at a matching, explicitly identified footprint.
    if (schematic && !active) {
        auto &parts=layout.components;
        while (!parts.isEmpty() && parts.last().kind.startsWith("fpu_")) parts.removeLast();
        Expansion::Templates::Placement plan(layout);
        const auto bounds=layout.outline.boundingRect();
        for (const auto &chip : {preview->x87,preview->weitek}) {
            if (chip.id.isEmpty()) continue;
            const auto rect=plan.take(chip.size(),{bounds.width()*.6,bounds.height()*.28});
            if (!rect.isEmpty())
                parts.append(component(Expansion::Part::Header,"fpu_"+chip.kind,chip.name,rect));
        }
    }
    auto *ramSpin=settings->machine->findChild<QSpinBox *>("spinBoxRAM");
    auto ram=ramSpin->text();
    const int ramKiB = settings->machine->currentRamKiB();
    preview->memoryBanks = Expansion::Memory::populate(board(), machine, preview->cpuPackage,
                                                        ramKiB, machine_get_max_ram(id),
                                                        preview->memoryHints, preview->memoryConfig);
    preview->machineId = id;
    preview->chipsetIcs = chipsetParts(id);
    if (!preview->chipsetIcs.family.isEmpty()) {
        QString hint = preview->chipsetIcs.family;
        hint.remove(QStringLiteral("Intel ")).remove(QStringLiteral("VIA ")).remove(QStringLiteral("SiS "));
        preview->chipsetHint = hint.section(',', 0, 0).section('/', 0, 0).trimmed();
        if (preview->chipsetHint.size() > 14)
            preview->chipsetHint = preview->chipsetHint.section(' ', 0, 1);
    } else {
        preview->chipsetHint.clear();
    }
    preview->boardStamp = cleanName(QString::fromUtf8(machines[id].name));
    if (preview->boardStamp.size() > 24)
        preview->boardStamp = preview->boardStamp.section(' ', -2);
    preview->memoryCount=0;
    preview->primary=-1;
    for (int i=0;i<layout.components.size();++i) {
        const auto &part=layout.components.at(i);
        if (part.type!=Expansion::Part::Cpu) continue;
        if (preview->primary<0) preview->primary=i;
        if (part.package.value("occupancy").toString()=="installed") {
            preview->primary=i;
            break;
        }
    }
    auto memoryType = [](const QString &kind) {
        if (kind == "ram_dimm" || kind == "ram_dimm168") return tr("168-pin DIMM");
        if (kind == "ram_simm72") return tr("72-pin SIMM");
        if (kind == "ram_simm30") return tr("30-pin SIMM");
        if (kind == "ram_dip_socket") return tr("DIP");
        return kind.mid(4).toUpper().replace('_', ' ');
    };
    QStringList memoryTypes;
    QString socket;
    for (const auto &part : layout.components) {
        if (part.type==Expansion::Part::Memory) {
            ++preview->memoryCount;
            const auto name = memoryType(part.kind);
            if (!memoryTypes.contains(name)) memoryTypes.append(name);
        }
        if (part.type==Expansion::Part::Cpu && socket.isEmpty()) socket=part.label;
    }
    if (preview->primary>=0) {
        const auto &part=layout.components.at(preview->primary);
        const auto &model=preview->modelFor(part);
        if (model.style==ProcessorArt::Flat)
            socket=tr("Soldered processor");
        else if (part.kind=="cpu_socket" || preview->cpuId=="286")
            socket=model.key.startsWith("socket") ? tr("Socket %1").arg(model.key.mid(6)) : model.key.toUpper();
        if (preview->stepping) socket+="\n"+ProcessorRevision::title(*preview->stepping);
        const auto choice=preview->processorFinish();
        if (!choice.isEmpty()) {
            for (const auto &option:ProcessorArt::finishes(preview->cpuId,preview->cpuSpeed))
                if (option.key==choice) socket+="\n"+option.caption;
        }
        for (const auto &chip:{preview->x87,preview->weitek})
            if (!chip.id.isEmpty()) socket+="\n"+chip.caption();
    }
    preview->captions << cpu << ram;
    preview->tips << socket
                  << (preview->memoryCount ? tr("%1 sockets · %2").arg(preview->memoryCount).arg(memoryTypes.join(" / ")) : QString());
    const auto registration=machine_get_pci_slot_count(id,0)<0 && machine_has_bus(id,MACHINE_BUS_PCI)
                          ? boardHints(id).value("pci").toArray() : QJsonArray();
    int filled=0, positions=0, pciIndex=0;
    QSet<QString> sharedBays;
    for (const auto &slot : board().connectors) {
        auto a=assignments.value(slot.id);
        Physical edge;
        const device_t *device=nullptr;
        auto name=slot.fixedCard.isEmpty() ? assignedName(slot.id, &edge, &device) : slot.fixedCard;
        if (a.control==isaRiser) edge={Bus::Isa,slot.physical.width>=16 ? 16 : 8};
        preview->cardEdges.append(edge);
        preview->cardModels.append(configuredCard(preview->cardLibrary,a.card,a.control,device,settings->display));
        if (!name.isEmpty()) ++filled;
        if (slot.bay.isEmpty() || !sharedBays.contains(slot.bay)) ++positions;
        if (!slot.bay.isEmpty()) sharedBays.insert(slot.bay);
        const bool adapter=extender(a.control) || !slot.fixedCard.isEmpty();
        auto color=name.isEmpty() ? QColor() : adapter ? QColor(20,128,134) : assignmentColor(a.control);
        preview->occupied.append(color);
        const int blocked=occupiedBay(slot);
        preview->captions.append(blocked ? tr("I/O bracket in use by slot %1").arg(blocked)
                                       : name.isEmpty() ? tr("Empty slot") : name);
        QStringList details;
        if (sli && a.control==voodooControl) details << sliLink(slot.id);
        if (a.control==isaRiser) details << tr("8 ISA slots");
        if (a.control==ibm5161) details << tr("Extender card · 7 usable 8-bit ISA slots on the expansion unit");
        if (!slot.fixedCard.isEmpty())
            details << (active ? tr("Slot 8 is reserved for the receiver card.") : tr("This processor board is part of the selected machine."));
        if (a.control==pciBridge) details << tr("9 PCI slots");
        if (active && !fixedBridgeActive()) details << upstreamDescription();
        if (slot.physical.bus==Bus::Pci && (!active || fixedBridgeActive())) {
            const int primary=machine_get_pci_slot_count(id,0);
            const bool secondary=slot.number>primary && primary>=0;
            const int index=slot.number ? slot.number-1-(secondary ? primary : 0) : pciIndex++;
            const int device=index>=0 && index<registration.size() ? registration.at(index).toInt(-1)
                                                                       : machine_get_pci_slot_device(id,secondary,index);
            if (device>=0) {
                details << (secondary ? tr("Secondary PCI · 21152 bridge") : tr("Primary PCI"));
                details << tr("PCI device 0x%1").arg(device,2,16,QChar('0'));
            }
        }
        if (!slot.bay.isEmpty() && !blocked) {
            for (int j=0;j<board().connectors.size();++j) {
                const auto &other=board().connectors[j];
                if (other.bay==slot.bay && other.id!=slot.id)
                    details << tr("Shares the I/O bracket with slot %1.").arg(board().slotNumber(j));
            }
        }
        const auto tip=details.join('\n');
        preview->tips.append(tip);
    }
    auto scsiDescription=[&] {
        const auto state=settings->currentScsiCard(0)==SCSI_CARD_INTERNAL ? tr("Enabled") : tr("Disabled");
        const int address=onboardPciDevice(id,true,PCI_CARD_SCSI);
        if (address>=0)
            return tr("Onboard SCSI · Secondary PCI device 0x%1 · %2").arg(address,2,16,QChar('0')).arg(state);
        return tr("Onboard SCSI · %1").arg(state);
    };
#ifndef EXPANSION_BLOCK_DIAGRAM
    QString chipset=tr("System logic");
    if (const char *name=machine_chipset_description(id))
        chipset=QString::fromUtf8(name);
    // Keep unidentified packages generic. Never label every square IC
    // with the machine's chipset just because the chipset is known.
    for (const auto &part : board().components) {
        using Expansion::Part;
        auto k=part.kind;
        QString label=part.label;
        QString help,icon="machine";
        int page=-1,driveChannel=-1;
        if (part.type==Part::Cpu) {
            if (blocks.size()==preview->primary) {
                label=cpu;
                help=preview->tips[CpuRow];
            } else {
                label=part.label;
                help=tr("Empty socket");
            }
        } else if (part.type==Part::Memory) {
            icon="memory_module";
            const int size = preview->memoryBanks.capacityKiB.value(blocks.size());
            const bool dip = k == "ram_dip_socket";
            const QString capacity = size % 1024 ? tr("%1 KB").arg(size) : tr("%1 MB").arg(size / 1024);
            QString state = size ? (dip ? tr("%1 bank").arg(capacity) : capacity) : tr("Empty");
            if (!size && !preview->memoryBanks.fitted && ramKiB > preview->memoryBanks.totalKiB)
                state = tr("Unknown");
            label = tr("%1 · %2").arg(memoryType(k), state);
            help = tr("%1 total").arg(ram);
            const int socket=preview->memoryBanks.socket.value(blocks.size());
            if (socket && k.startsWith("ram_dimm")) {
                const int mask=preview->memoryHints.value("spd_mask").toInt();
                help += "\n" + tr("DIMM %1").arg(socket);
                if (mask && size) {
                    help += " · " + Expansion::Memory::spdAddress(mask,socket-1);
                    auto ranks = Expansion::Memory::rankDescription(size);
                    const int slot = Expansion::Memory::spdSlot(mask,socket-1);
                    if (preview->memoryBanks.custom && preview->profiles.contains(slot)) {
                        const auto data = preview->profiles.value(slot);
                        spd_t module{};
                        auto *ecc = settings->machine->findChild<QCheckBox *>("checkBoxECC");
                        const int type = preview->memoryHints.contains("edo") ? SPD_TYPE_EDO : SPD_TYPE_SDRAM;
                        spd_build_module(&module,id,ecc && ecc->isChecked(),type,size/1024);
                        if (Expansion::Memory::applyProfile(module,data) == SPD_OK) {
                            ranks = module.row2 ? tr("%1 + %2 MB").arg(module.row1).arg(module.row2)
                                                : tr("%1 MB").arg(module.row1);
                            const auto part = QString::fromLatin1(data.mid(73,18).split('\0').first()).trimmed();
                            if (!part.isEmpty()) help += "\n" + part;
                        }
                    }
                    help += "\n" + tr("Ranks: %1").arg(ranks);
                }
            } else if (socket) {
                help += "\n" + tr("Bank %1 · SIMM %2").arg(preview->memoryBanks.bank.value(blocks.size())).arg(socket);
            }
            if (!preview->memoryBanks.fitted && ramKiB > preview->memoryBanks.totalKiB)
                help += "\n" + tr("No matching bank configuration.");
        } else if (k.startsWith("fpu_")) {
            const auto chip=preview->companion(k);
            label=chip.id.isEmpty() ? tr("Empty socket") : chip.name;
            help=k.mid(4).toUpper();
        } else if (k=="socket_pga") {
            help=tr("Empty socket");
        } else if (k=="riser_socket" && layout.riser) {
            label=tr("PCI / ISA riser");
            help=schematic ? layout.estimatedForm : tr("DEC 21152 PCI bridge");
            icon="isa_memory";
            page=Settings::PAGE_EXPANSION;
        } else if (k=="pci_bridge") {
            help=tr("Primary PCI device 0x%1").arg(onboardPciDevice(id,false,PCI_CARD_BRIDGE),2,16,QChar('0'));
            if (active) page=Settings::PAGE_EXPANSION;
        } else if (k=="onboard_scsi") {
            icon="scsi_controllers";
            help=scsiDescription();
            const auto package=preview->boardArt.package(part);
            if (package.pins>0)
                help+=QStringLiteral("\n%1-%2").arg(package.form.toUpper()).arg(package.pins);
            page=Settings::PAGE_STORAGE;
        } else if (active && part.type==Part::Chip) {
            help=upstreamDescription();
            page=Settings::PAGE_EXPANSION;
        } else if (isBatteryRtcComponent(part)) {
            const BatteryStyle bStyle = batteryStyleFor(part, id, preview->appearances.value(QStringLiteral("battery_style")));
            const QString styleLabel = batteryStyleName(bStyle);
            if (preview->batteryRemoved) {
                label = tr("%1 · Removed").arg(styleLabel);
                help  = tr("Removed. Reinstall it to clear CMOS / NVR on save.");
            } else if (nvrResetPending) {
                label = tr("%1 · Reinstalled").arg(styleLabel);
                help  = tr("CMOS / NVR will be cleared on save.");
            } else {
                label = styleLabel;
                help  = tr("Clock and CMOS backup. Remove and reinstall to clear NVR.");
            }
        } else if (k=="rtc_cmos") {
            help=tr("Real-time clock");
        } else if (k=="ic_chip") {
            if (label=="ic chip" || label.isEmpty()) label=tr("Integrated circuit");
            const auto package=preview->boardArt.package(part);
            if (package.form!="unknown" && package.form!="ic" && package.form!="flat") {
                help=package.form.toUpper();
                if (package.pins) help+=QStringLiteral("-%1").arg(package.pins);
            }
        } else if (k=="chipset_northbridge" || k=="chipset_southbridge") {
            label = resolvedChipLabel(part, preview->chipsetIcs);
            const QString role = k=="chipset_northbridge" ? tr("Northbridge") : tr("Southbridge");
            help = !preview->chipsetIcs.family.isEmpty()
                       ? tr("%1 · %2").arg(preview->chipsetIcs.family, role)
                       : role;
        } else if (k=="chipset_generic") {
            label = resolvedChipLabel(part, preview->chipsetIcs);
            help=chipset;
        } else if (k=="header_ide" || k=="header_fdc") {
            const bool floppy=k=="header_fdc";
            page=floppy ? Settings::PAGE_FLOPPYCDROM : Settings::PAGE_HARDDISKS;
            icon=floppy ? "floppy_35" : "hard_disk";
            driveChannel=part.package.value("channel").toInt();
        } else if (k.startsWith("header_scsi")) {
            page=Settings::PAGE_STORAGE;
            icon="hard_disk";
        } else if (k=="port_din" || k.startsWith("port_ps2") || k=="header_ps2") {
            page=Settings::PAGE_INPUT;
        } else if (k=="port_vga") {
            page=Settings::PAGE_DISPLAY;
        } else if (k=="port_audio") {
            page=Settings::PAGE_SOUND;
        } else if (k=="port_lan") {
            page=Settings::PAGE_NETWORK;
        } else if (k.endsWith("_usb") || k.endsWith("_com") || k.endsWith("_lpt")) {
            page=Settings::PAGE_PORTS;
        } else if (k=="riser_link") {
            page=Settings::PAGE_EXPANSION;
        }
        blocks.append({label,help,icon,page,driveChannel});
    }
#else
    if (fixedBridgeActive()) {
        blocks.append({board().components.first().label,upstreamDescription(),tr("Upstream"),Settings::PAGE_EXPANSION});
        if (!layout.riser && board().components.size()>1)
            blocks.append({board().components.last().label,scsiDescription(),"scsi_controllers",Settings::PAGE_STORAGE});
    } else if (active) {
        if (assignments.value(hosts[active-1]).control==pciBridge)
            blocks.append({"DEC 21150",tr("The bridge links this secondary PCI bus to the motherboard. Interrupts rotate across the downstream slots."),tr("Upstream")});
        blocks.append({tr("Host slot %1").arg(hostSlot()),tr("Return to the motherboard to inspect the upstream connector and its other devices."),"machine",Settings::PAGE_EXPANSION});
    } else {
        auto dev=[](const device_t *d,QString alt) { return d && d->name ? QString::fromUtf8(d->name) : alt; };
        QString chipset=tr("System logic");
        if (const char *name=machine_chipset_description(id))
            chipset=QString::fromUtf8(name);
        QString logic=tr("The chipset links the processor, memory and expansion buses. It coordinates memory access and routes transfers to peripheral controllers.");
        if (machine_get_chipset(id)==MACHINE_CHIPSET_ALI_ALADDIN_V)
            logic+=tr("\n\nThe M1541 handles memory and the graphics bus. The M1543C provides the PCI-to-ISA connection and peripheral functions.");
        blocks.append({chipset,logic,tr("Chipset")});
        blocks.append({tr("System BIOS"),tr("Firmware performs the power-on self-test, initializes hardware and starts the boot loader. Machine options control available firmware revisions."),"machine",Settings::PAGE_MACHINE});
        if (machine_has_flags(id,MACHINE_IDE_PRI))
            blocks.append({tr("IDE / ATAPI"),tr("The IDE controller connects drives and ATAPI devices. Each channel accepts a master and a slave.")+"\n\n"+tr("Channels: %1").arg(machine_has_flags(id,MACHINE_IDE_SEC)?2:1),"hard_disk",Settings::PAGE_HARDDISKS});
        if (layout.riser)
            blocks.append({tr("PCI / ISA riser"),schematic ? layout.estimatedForm : tr("DEC 21152 PCI bridge"),"isa_memory",Settings::PAGE_EXPANSION});
        if (machine_has_flags(id,MACHINE_SCSI) && children.isEmpty() && machine_get_pci_slot_count(id,1)>0)
            blocks.append({tr("SCSI"),scsiDescription(),"scsi_controllers",Settings::PAGE_STORAGE});
        else if (machine_has_flags(id,MACHINE_SCSI) && machine_get_pci_slot_count(id,1)<=0)
            blocks.append({tr("SCSI"),dev(machine_get_scsi_device(id),tr("Onboard SCSI"))+"\n\n"+tr("SCSI attaches multiple drives using distinct target IDs."),"scsi_controllers",Settings::PAGE_HARDDISKS});
        if (machine_has_flags(id,MACHINE_FDC))
            blocks.append({tr("Floppy"),tr("The floppy controller handles drive selection, head positioning and sector transfers."),"floppy_and_cdrom_drives",Settings::PAGE_FLOPPYCDROM});
        if (machine_has_bus(id,MACHINE_BUS_USB) || machine_has_flags(id,MACHINE_USB))
            blocks.append({tr("USB"),tr("The host controller enumerates attached USB devices and schedules their transfers."),"usb_port",Settings::PAGE_PORTS});
        if (machine_get_sio_device(id) || machine_has_flags(id,MACHINE_UART_PRI) || machine_has_flags(id,MACHINE_LPT_PRI))
            blocks.append({tr("Legacy I/O"),dev(machine_get_sio_device(id),tr("Peripheral controller"))+"\n\n"+tr("Serial and parallel ports connect peripherals such as modems, mice and printers."),"ports",Settings::PAGE_PORTS});
        if (machine_has_bus(id,MACHINE_BUS_PS2) || machine_get_kbc_device(id))
            blocks.append({machine_has_bus(id,MACHINE_BUS_PS2)?tr("PS/2"):tr("Keyboard"),dev(machine_get_kbc_device(id),tr("Keyboard controller"))+"\n\n"+tr("The controller delivers keyboard scan codes and handles commands from the guest."),"input_devices",Settings::PAGE_INPUT});
        if (machine_has_flags(id,MACHINE_VIDEO))
            blocks.append({tr("Video"),dev(machine_get_vid_device(id),tr("Integrated graphics"))+"\n\n"+tr("The built-in display controller generates the monitor signal."),"display",Settings::PAGE_DISPLAY});
        if (machine_has_flags(id,MACHINE_SOUND))
            blocks.append({tr("Audio"),dev(machine_get_snd_device(id),tr("Integrated sound"))+"\n\n"+tr("The audio device generates and mixes sound for playback."),"sound",Settings::PAGE_SOUND});
        if (machine_has_flags(id,MACHINE_NIC_PRI))
            blocks.append({tr("Network"),dev(machine_get_net_device(id),tr("Integrated network"))+"\n\n"+tr("The onboard network interface sends and receives packets."),"network",Settings::PAGE_NETWORK});
    }
#endif
    for (const auto &b : blocks) {
        preview->captions.append(b.label);
        preview->tips.append(b.detail);
    }
    auto title=active ? boardName() : text("comboBoxMachine");
    const auto count=positions==board().connectors.size() ? tr("%1   ·   %2 of %3 slots occupied")
                                                         : tr("%1   ·   %2 of %3 positions occupied");
    summary->setText(positions ? count.arg(title).arg(filled).arg(positions) : title);
    QStringList warnings;
    if (!active && schematic) warnings << tr("Estimated layout")+" · "+layout.estimatedForm;
    if (!layoutError.isEmpty()) warnings << layoutError;
    if (settings->machine->expansionUnit()==SettingsMachine::ExpansionUnit::Enabled) {
        if (std::none_of(hosts.cbegin(),hosts.cend(),[this](const QString &id) { return assignments.value(id).control==ibm5161; }))
            warnings << tr("No compatible slot for the IBM 5161 extender.");
        if (machine=="ibmxt_inboard386")
            warnings << tr("With the Inboard 386/PC installed, the XT BIOS may report error 1801. Press F1 to continue.");
        if (machine=="ibmpc" || machine=="ibmpc82") {
            const auto *dev=machine_get_device(id);
            const QByteArray bios=config_get_string(dev->name,"bios",nullptr);
            if ((bios.isEmpty() && machine=="ibmpc") || (bios.startsWith("ibm5150_") && bios!="ibm5150_1501476"))
                warnings << tr("The IBM 5161 requires the 27 October 1982 IBM 5150 BIOS. Select the 1982 IBM PC and BIOS revision 1501476.");
        }
    }
    if (missingSliSlot) warnings << tr("Voodoo SLI requires two compatible PCI slots.");
    if (!unplaced.isEmpty()) warnings << tr("No compatible slot: %1").arg(unplaced.join(", "));
    status->setText(warnings.join("\n"));
    status->setVisible(!warnings.isEmpty());
    if (treeBinding) treeBinding->refresh();
    selectRow(currentRow());
}

bool SettingsExpansion::fixedBridgeActive() const
{
    return active && hosts[active-1].isEmpty();
}

QString SettingsExpansion::boardName() const
{
    if (fixedBridgeActive() && layout.riser) return schematic ? tr("PCI / ISA riser") : tr("PCI / ISA riser · DEC 21152");
    return fixedBridgeActive() ? tr("%1 PCI bridge").arg(board().components.first().label)
                               : adapterName(assignments.value(hosts[active-1]).control);
}

QString SettingsExpansion::upstreamDescription() const
{
    if (fixedBridgeActive() && layout.riser && schematic) return layout.estimatedForm;
    return fixedBridgeActive() ? tr("Built-in bridge · Primary PCI device 0x%1")
                                    .arg(onboardPciDevice(settings->currentMachine(),false,PCI_CARD_BRIDGE),2,16,QChar('0'))
                               : tr("Motherboard slot %1").arg(hostSlot());
}

int SettingsExpansion::hostSlot() const
{
    const auto &host=layout.riser ? children.first() : layout;
    for (int i=0;i<host.connectors.size();++i)
        if (host.connectors[i].id==hosts.value(active-1)) return host.slotNumber(i);
    return 0;
}

void SettingsExpansion::editRow(int row)
{
    if (row<0 || row>=preview->tips.size()) return;
    preview->navigate(row);
    if (row<FirstSlot && !active) editSystem(row==MemoryRow);
    else if (row>=preview->blockStart()) {
#ifndef EXPANSION_BLOCK_DIAGRAM
        const int index=row-preview->blockStart();
        const auto &block=preview->blocks[index];
        if (block.driveChannel>=0) {
            settings->openDriveHeader(block.page,block.driveChannel);
            return;
        }
        const auto &part=board().components[index];
        const auto type=part.type;
        if (type==Expansion::Part::Cpu && index!=preview->primary) return;
        if (type==Expansion::Part::Cpu || type==Expansion::Part::Memory || part.kind.startsWith("fpu_")) {
            editSystem(type==Expansion::Part::Memory);
            return;
        }
        if (isBatteryRtcComponent(part)) {
            toggleBattery();
            return;
        }
#endif
        auto page=preview->blocks[row-preview->blockStart()].page;
        if (page==Settings::PAGE_EXPANSION) tabs->setCurrentIndex(layout.riser && !fixedBridgeActive() ? 1 : 0);
        else if (page==Settings::PAGE_PORTS)
            settings->openPorts(preview->blocks[row-preview->blockStart()].icon=="usb_port" ? "tabUsb" : "tabParallel");
        else if (page>=0) settings->openPageDialog(page);
    } else if (row>=FirstSlot && layoutError.isEmpty()) chooseCard(row-FirstSlot);
}
namespace {
class CompanionPreview final : public QWidget {
public:
    explicit CompanionPreview(const ProcessorArt::Catalog &art,QWidget *parent) : QWidget(parent),catalog(art)
    {
        setFixedWidth(120);
        hide();
    }
    void showChips(ProcessorArt::Fpu::Package a,ProcessorArt::Fpu::Package b)
    {
        first=a;
        second=b;
        setVisible(!a.id.isEmpty() || !b.id.isEmpty());
        QStringList names;
        if (!a.id.isEmpty()) names.append(a.caption());
        if (!b.id.isEmpty()) names.append(b.caption());
        setToolTip(names.join("\n"));
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        auto box=QRectF(rect()).adjusted(4,4,-4,-4);
        const bool both=!first.id.isEmpty() && !second.id.isEmpty();
        if (both) box.setHeight(box.height()/2-3);
        ProcessorArt::Fpu::draw(p,box,first,catalog);
        if (both) box.translate(0,box.height()+6);
        ProcessorArt::Fpu::draw(p,box,second,catalog);
    }
private:
    const ProcessorArt::Catalog &catalog;
    ProcessorArt::Fpu::Package first,second;
};
}

void SettingsExpansion::editSystem(bool memory)
{
    QDialog dialog(this);
    dialog.setWindowTitle(memory?tr("System memory"):tr("Processor"));
    dialog.setWindowIcon(settingsIcon(memory?"memory_module":"machine"));
    if (memory) {
        auto *source=settings->machine->findChild<QSpinBox *>("spinBoxRAM");
        const int id=settings->currentMachine();
        const int unit=machine_get_min_ram(id)%1024 || machine_get_ram_granularity(id)%1024 ? 1 : 1024;
        const auto groups=Expansion::Memory::groups(board(),machine,preview->cpuPackage,
                                                   machine_get_max_ram(id),preview->memoryHints);
        auto *ecc = settings->machine->findChild<QCheckBox *>("checkBoxECC");
        const int type = preview->memoryHints.contains("edo") ? SPD_TYPE_EDO : SPD_TYPE_SDRAM;
        if (Expansion::Memory::editModules(dialog,source,unit,groups,currentRow()-preview->blockStart(),
                                           preview->memoryConfig,preview->profiles,id,ecc && ecc->isChecked(),type))
            refresh();
        return;
    }
    auto *form=new QFormLayout(&dialog);
    auto *family=settings->machine->findChild<QComboBox *>("comboBoxCPU");
    auto *speed=settings->machine->findChild<QComboBox *>("comboBoxSpeed");
    auto *families=new QComboBox(&dialog);
    auto *speeds=new QComboBox(&dialog);
    auto *sourceStep=settings->machine->findChild<QComboBox *>("comboBoxStepping");
    auto *stepping=new QComboBox(&dialog);
    stepping->setObjectName("expansionStepping");
    stepping->hide();
    auto *appearance=new QComboBox(&dialog);
    auto *sourceFpu=settings->machine->findChild<QComboBox *>("comboBoxFPU");
    auto *sourceWeitek=settings->machine->findChild<QCheckBox *>("checkBoxWeitek");
    auto *fpu=new QComboBox(&dialog);
    auto *fpuFinish=new QComboBox(&dialog);
    auto *weitek=new QCheckBox(&dialog);
    fpu->hide();
    fpuFinish->hide();
    weitek->hide();
    appearance->setObjectName("expansionAppearance");
    appearance->hide();
    families->setVisible(false);
    speeds->setVisible(false);
    {
        families->setObjectName("expansionFamily");
        speeds->setObjectName("expansionSpeed");
        families->setMinimumWidth(255);
        for (int i=0;i<family->count();++i)
            families->addItem(family->itemText(i),family->itemData(i));
        families->setCurrentIndex(family->currentIndex());
        form->addRow(tr("CPU family:"),families);
        form->addRow(tr("Speed:"),speeds);
        families->show();
        speeds->show();
        auto populate=[=] {
            speeds->clear();
            if (families->currentIndex()<0) return;
            const auto *selected=&cpu_families[families->currentData().toInt()];
            for (int i=0;selected->cpus[i].cpu_type;++i)
                if (cpu_is_eligible(selected,i,settings->currentMachine()))
                    speeds->addItem(QString::fromUtf8(selected->cpus[i].name),i);
            if (families->currentIndex()==family->currentIndex())
                speeds->setCurrentIndex(speeds->findData(speed->currentData()));
        };
        connect(families,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,populate);
        populate();
        auto *sample=new ProcessorArt::PackagePreview(preview->catalog,&dialog);
        if (preview->primary>=0 && preview->primary<layout.components.size())
            sample->kind=layout.components.at(preview->primary).kind;
        form->addRow(tr("Stepping:"),stepping);
        form->addRow(tr("Package appearance:"),appearance);
        appearance->show();
        fpu->setObjectName("expansionFpu");
        fpuFinish->setObjectName("expansionFpuAppearance");
        weitek->setObjectName("expansionWeitek");
        weitek->setChecked(sourceWeitek->isChecked());
        form->addRow(tr("Coprocessor:"),fpu);
        form->addRow(tr("FPU appearance:"),fpuFinish);
        form->addRow(weitek);
        auto *companions=new CompanionPreview(preview->catalog,&dialog);
        auto *samples=new QHBoxLayout;
        samples->addWidget(sample,1);
        samples->addWidget(companions);
        form->addRow(samples);
        const auto refreshChips=[=] {
            const auto group=ProcessorArt::Fpu::family(fpu->currentData().toInt(),sample->package);
            const auto chip=preview->coprocessors.lookup(group,fpuFinish->currentData().toString());
            const auto aux=weitek->isChecked() ? weitek->property("model").toString() : QString();
            companions->showChips(chip,preview->coprocessors.lookup(aux));
        };
        const auto refreshFpu=[=] {
            const QSignalBlocker block(fpuFinish);
            const auto group=ProcessorArt::Fpu::family(fpu->currentData().toInt(),sample->package);
            const auto key="fpu_package_"+group;
            const auto preferred=fpuFinish->property("key").toString()==key
                ? fpuFinish->currentData().toString() : preview->appearances.value(key);
            fpuFinish->setProperty("key",key);
            fpuFinish->clear();
            for (const auto &part:preview->coprocessors.types.value(group))
                fpuFinish->addItem(part.caption(),part.id);
            fpuFinish->setCurrentIndex(std::max(0,fpuFinish->findData(preferred)));
            form->labelForField(fpuFinish)->setVisible(fpuFinish->count()>0);
            fpuFinish->setVisible(fpuFinish->count()>0);
            fpuFinish->setEnabled(fpuFinish->count()>1);
            refreshChips();
        };
        connect(fpu,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,refreshFpu);
        connect(fpuFinish,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,refreshChips);
        connect(weitek,&QCheckBox::toggled,&dialog,refreshChips);
        auto repaintSample=[=] {
            sample->finish=appearance->currentData().toString();
            sample->setToolTip(families->currentText()+"\n"+appearance->currentText());
            sample->update();
        };
        const auto defaultKind=sample->kind;
        auto refreshOptions=[=] {
            QSignalBlocker block(appearance);
            appearance->clear();
            sample->id.clear();
            if (families->currentIndex()>=0 && speeds->currentIndex()>=0) {
                const auto &c=cpu_families[families->currentData().toInt()];
                sample->id=QString::fromUtf8(c.internal_name);
                sample->vendor=QString::fromUtf8(c.manufacturer);
                sample->package=c.package;
                sample->kind=defaultKind=="cpu_socket" ? Expansion::schematicCpuKind(machine,sample->id) : defaultKind;
                const int boardId=settings->currentMachine();
                const int current=fpu->currentIndex()<0 ? sourceFpu->currentData().toInt() : fpu->currentData().toInt();
                HardwareChoices::populateFpu(fpu,boardId,families->currentData().toInt(),speeds->currentData().toInt(),current);
                form->labelForField(fpu)->setVisible(fpu->count()>1);
                fpu->setVisible(fpu->count()>1);
                QString aux;
                if (weitek_4167_supported(&c,boardId)) aux="4167";
                else if (weitek_cpu_family_ok(&c) && !machine_has_flags(boardId,MACHINE_NO_FPU_SOCKET)) aux="3167";
                weitek->setProperty("model",aux);
                weitek->setText(tr("Weitek WTL %1").arg(aux));
                weitek->setVisible(!aux.isEmpty());
                refreshFpu();
                sample->speed=speeds->currentText();
                const int preferred=stepping->count() ? stepping->currentData().toInt() : sourceStep->currentData().toInt();
                ProcessorRevision::populate(stepping,form->labelForField(stepping),c,speeds->currentData().toInt(),preferred);
                auto options=ProcessorArt::finishes(sample->id,sample->speed);
                const auto style=preview->catalog.resolve(sample->kind,sample->package,sample->id).style;
                const bool lightning=sample->id=="ibm486bl2" || sample->id=="ibm486bl3";
                if ((sample->id=="am386dx" && style!=ProcessorArt::Pga) ||
                    (lightning && style!=ProcessorArt::Flat))
                    options.clear();
                const auto key=ProcessorArt::finishKey(sample->id,sample->speed);
                if (const auto *step=ProcessorRevision::selected(stepping)) {
                    const QString finish=QString::fromLatin1(step->finish);
                    const QString caption=finish=="gold" ? tr("Ceramic with gold cap") :
                        finish=="ppga" ? tr("Black plastic with metal slug") : tr("Plain ceramic");
                    options={{finish,caption}};
                }
                for (const auto &o:options) appearance->addItem(o.caption,o.key);
                appearance->setCurrentIndex(std::max(0,appearance->findData(preview->appearances.value(key))));
                sample->setFixedHeight(style==ProcessorArt::Dip ? 145 : 208);
            }
            if (!appearance->count()) appearance->addItem(tr("Standard package"));
            appearance->setEnabled(appearance->count()>1);
            repaintSample();
        };
        connect(speeds,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,refreshOptions);
        connect(stepping,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,refreshOptions);
        connect(appearance,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,repaintSample);
        refreshOptions();
    }
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted) return;
    if (speeds->currentIndex()>=0) {
        preview->socketOnly=false;
        const auto &selected=cpu_families[families->currentData().toInt()];
        const auto key=ProcessorArt::finishKey(QString::fromUtf8(selected.internal_name),speeds->currentText());
        if (!ProcessorRevision::selected(stepping)) {
            if (appearance->currentIndex()>0) preview->appearances.insert(key,appearance->currentData().toString());
            else preview->appearances.remove(key);
        }
        family->setCurrentIndex(families->currentIndex());
        int index=speed->findData(speeds->currentData());
        if (index>=0) speed->setCurrentIndex(index);
        const int stepRow=sourceStep->findData(stepping->currentData());
        if (stepRow>=0) sourceStep->setCurrentIndex(stepRow);
        const int chosen=sourceFpu->findData(fpu->currentData());
        if (chosen>=0) sourceFpu->setCurrentIndex(chosen);
        if (!weitek->property("model").toString().isEmpty())
            sourceWeitek->setChecked(weitek->isChecked());
        if (fpuFinish->count()>1) {
            const auto fpuKey=fpuFinish->property("key").toString();
            if (fpuFinish->currentIndex()>0) preview->appearances.insert(fpuKey,fpuFinish->currentData().toString());
            else preview->appearances.remove(fpuKey);
        }
    }
    refresh();
}
namespace {
struct Choice {
    QByteArray binding;
    QString category,icon,id,title,bus;
    QString manufacturer,chipset;
    int year=0;
    QVariant value;
    bool installed=false;
    QString replacesPrimary;
    const device_t *device=nullptr;
    bool replacesInternal=false;
};

class CardRowItem final : public QTreeWidgetItem {
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const auto *tw = treeWidget();
        const int col = tw ? tw->sortColumn() : 0;
        const bool desc = tw && tw->header()->sortIndicatorOrder() == Qt::DescendingOrder;
        if (col == 2) {
            const int a = data(2, Qt::UserRole).toInt();
            const int b = other.data(2, Qt::UserRole).toInt();
            if ((a == 0) != (b == 0))
                return desc ? (a == 0) : (b == 0);
            if (a != b)
                return a < b;
        } else if (col == 1) {
            const QString a = text(1);
            const QString b = other.text(1);
            if (a.isEmpty() != b.isEmpty())
                return desc ? a.isEmpty() : b.isEmpty();
            const int cmp = a.localeAwareCompare(b);
            if (cmp != 0)
                return cmp < 0;
        } else {
            const int cmp = text(col).localeAwareCompare(other.text(col));
            if (cmp != 0)
                return cmp < 0;
        }
        return text(0).localeAwareCompare(other.text(0)) < 0;
    }
};

class CardPicker : public QDialog {
public:
    int choice=-1;
    CardPicker(QWidget *parent, const QVector<Choice> &choices, const QString &slot, const QString &current)
        : QDialog(parent)
    {
        bool replacing=!current.isEmpty();
        setWindowTitle(replacing ? tr("Change card") : tr("Add card"));
        setWindowIcon(settingsIcon("isa_memory"));
        setObjectName("expansionPicker");
        resize(840,510);
        auto *page=new QVBoxLayout(this);
        auto *top=new QLabel(slot);
        QFont bold=top->font();
        bold.setBold(true);
        top->setFont(bold);
        page->addWidget(top);
        if (replacing) page->addWidget(new QLabel(tr("Installed: %1").arg(current)));
        auto *line=new QHBoxLayout;
        auto *categories=new QListWidget;
        categories->setObjectName("expansionCategories");
        categories->setMinimumWidth(170);
        categories->setMaximumWidth(195);
        categories->setIconSize(QSize(20,20));
        categories->setSpacing(1);
        auto *sidebar=new QVBoxLayout;
        sidebar->addWidget(categories,1);
        auto *thumbnail=new Expansion::CardArt::Preview;
        sidebar->addWidget(thumbnail);
        auto *placeholder=new QLabel(tr("Preview unavailable"));
        placeholder->setFixedHeight(thumbnail->height());
        placeholder->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        placeholder->setAlignment(Qt::AlignCenter);
        placeholder->setWordWrap(true);
        placeholder->setEnabled(false);
        sidebar->addWidget(placeholder);
        line->addLayout(sidebar);
        auto *items=new QVBoxLayout;
        auto *role=new QComboBox;
        role->setObjectName("expansionVideoRole");
        role->hide();
        items->addWidget(role);
        auto *filterBar=new QHBoxLayout;
        auto *search=new QLineEdit;
        search->setObjectName("expansionSearch");
        search->setPlaceholderText(tr("Search cards, manufacturer, year…"));
        search->setClearButtonEnabled(true);
        auto *vendorFilter=new QComboBox;
        vendorFilter->setObjectName("expansionVendorFilter");
        vendorFilter->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        vendorFilter->setMinimumContentsLength(14);
        auto *sortMode=new QComboBox;
        sortMode->setObjectName("expansionSortMode");
        sortMode->addItem(tr("Sort: Card (A–Z)"), 0);
        sortMode->addItem(tr("Sort: Card (Z–A)"), 1);
        sortMode->addItem(tr("Sort: Manufacturer"), 2);
        sortMode->addItem(tr("Sort: Year (oldest)"), 3);
        sortMode->addItem(tr("Sort: Year (newest)"), 4);
        sortMode->addItem(tr("Sort: Interface"), 5);
        filterBar->addWidget(search,1);
        filterBar->addWidget(vendorFilter);
        filterBar->addWidget(sortMode);
        items->addLayout(filterBar);
        auto *list=new QTreeWidget;
        list->setObjectName("expansionCompatibleCards");
        list->setRootIsDecorated(false);
        list->setAlternatingRowColors(true);
        list->setUniformRowHeights(true);
        list->setHeaderLabels({tr("Card"),tr("Manufacturer"),tr("Year"),tr("Interface")});
        list->header()->setStretchLastSection(false);
        list->header()->setSectionResizeMode(0,QHeaderView::Stretch);
        list->header()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
        list->header()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
        list->header()->setSectionResizeMode(3,QHeaderView::ResizeToContents);
        list->setSortingEnabled(true);
        list->sortItems(0,Qt::AscendingOrder);
        items->addWidget(list,1);
        auto *empty=new QLabel(choices.isEmpty() ? tr("No cards available for this slot.") : tr("No matching cards."));
        empty->setWordWrap(true);
        items->addWidget(empty);
        line->addLayout(items,1);
        page->addLayout(line,1);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto *apply=buttons->addButton(replacing?tr("Change card"):tr("Add card"),QDialogButtonBox::AcceptRole);
        apply->setObjectName("expansionApply");
        if (replacing) {
            auto *remove=buttons->addButton(tr("Remove card"),QDialogButtonBox::DestructiveRole);
            remove->setObjectName("expansionRemove");
            connect(remove,&QPushButton::clicked,this,[this]{ choice=-2; accept(); });
        }
        page->addWidget(buttons);
        QStringList groups;
        int initial=0;
        QString graphics;
        if (!choices.isEmpty()) {
            auto *allItem=new QListWidgetItem(settingsIcon("isa_memory"),tr("All categories"),categories);
            allItem->setData(Qt::UserRole, true);
            allItem->setSizeHint(QSize(0,fontMetrics().height()+15));
        }
        for (const auto &c : choices) {
            if (!c.replacesPrimary.isEmpty() && graphics.isEmpty()) {
                graphics=c.category;
                role->addItem(tr("Additional graphics adapter"),false);
                role->addItem(tr("Replace primary · %1").arg(c.replacesPrimary),true);
            }
            if (!groups.contains(c.category)) {
                groups.append(c.category);
                auto *item=new QListWidgetItem(settingsIcon(c.icon),c.category,categories);
                item->setData(Qt::UserRole, false);
                item->setSizeHint(QSize(0,fontMetrics().height()+15));
            }
            if (c.installed && replacing) initial=groups.indexOf(c.category)+1;
        }
        if (!graphics.isEmpty() && std::none_of(choices.cbegin(),choices.cend(),[&](const Choice &c) {
            return c.category==graphics && c.replacesPrimary.isEmpty();
        })) {
            role->removeItem(0);
            role->setEnabled(false);
        }
        auto populateVendors=[=,&choices] {
            const QString previous = vendorFilter->currentData().toString();
            const auto *catItem = categories->currentItem();
            const bool allCats = catItem && catItem->data(Qt::UserRole).toBool();
            const bool showRole = !graphics.isEmpty() && catItem && !allCats && catItem->text()==graphics;
            const bool primary = showRole && role->currentData().toBool();
            QSet<QString> vendors;
            for (const auto &c : choices) {
                if (!catItem || (!allCats && c.category!=catItem->text())) continue;
                if (allCats && !c.replacesPrimary.isEmpty()) continue;
                if (!allCats && primary != !c.replacesPrimary.isEmpty()) continue;
                if (!c.manufacturer.isEmpty()) vendors.insert(c.manufacturer);
            }
            QStringList sorted = vendors.values();
            std::sort(sorted.begin(), sorted.end(), [](const QString &a, const QString &b) {
                return a.localeAwareCompare(b) < 0;
            });
            QSignalBlocker block(vendorFilter);
            vendorFilter->clear();
            vendorFilter->addItem(tr("All manufacturers"), QString());
            for (const auto &v : sorted)
                vendorFilter->addItem(v, v);
            const int idx = vendorFilter->findData(previous);
            vendorFilter->setCurrentIndex(idx >= 0 ? idx : 0);
            vendorFilter->setEnabled(sorted.size() > 1);
        };
        auto update=[=,&choices] {
            auto *item=list->currentItem();
            choice=item ? item->data(0,Qt::UserRole).toInt() : -1;
            if (choice>=0) {
                const auto &card=choices[choice];
                thumbnail->showModel(configuredCard(thumbnail->catalogue(),card.id,card.binding,card.device),card.title);
            } else thumbnail->showModel({},{});
            placeholder->setVisible(thumbnail->isHidden());
            apply->setEnabled(choice>=0 && !(replacing && choices[choice].installed));
            apply->setDefault(true);
            const bool replacePrimary=choice>=0 && !choices[choice].replacesPrimary.isEmpty();
            apply->setText(replacePrimary ? tr("Replace primary") :
                           choice>=0 && choices[choice].replacesInternal ? tr("Replace internal FDC") :
                           replacing ? tr("Change card") : tr("Add card"));
            apply->setMinimumWidth(apply->sizeHint().width());
        };
        auto refill=[=,&choices] {
            QSignalBlocker block(list);
            list->clear();
            const auto *catItem = categories->currentItem();
            const bool allCats = catItem && catItem->data(Qt::UserRole).toBool();
            const bool showRole=!graphics.isEmpty() && catItem && !allCats && catItem->text()==graphics;
            role->setVisible(showRole);
            const bool primary=showRole && role->currentData().toBool();
            const QString vendor = vendorFilter->currentData().toString();
            const QStringList tokens = search->text().trimmed().split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            QTreeWidgetItem *selected=nullptr;
            list->setSortingEnabled(false);
            for (int i=0;i<choices.size();++i) {
                const auto &c=choices[i];
                if (!catItem || (!allCats && c.category!=catItem->text())) continue;
                if (allCats && !c.replacesPrimary.isEmpty()) continue;
                if (!allCats && primary != !c.replacesPrimary.isEmpty()) continue;
                if (!vendor.isEmpty() && c.manufacturer != vendor) continue;
                if (!tokens.isEmpty()) {
                    const QString hay = c.title+" "+c.id+" "+c.manufacturer+" "+c.chipset+" "+
                        (c.year ? QString::number(c.year) : QString())+" "+c.bus+" "+c.category;
                    bool matched = true;
                    for (const auto &tok : tokens) {
                        if (!hay.contains(tok, Qt::CaseInsensitive)) {
                            matched = false;
                            break;
                        }
                    }
                    if (!matched) continue;
                }
                const QString yearText = c.year ? QString::number(c.year) : QStringLiteral("—");
                auto *row=new CardRowItem(list,{c.title,c.manufacturer,yearText,c.bus});
                row->setData(0,Qt::UserRole,i);
                row->setData(2,Qt::UserRole,c.year);
                row->setTextAlignment(2,Qt::AlignRight | Qt::AlignVCenter);
                row->setSizeHint(0,QSize(0,fontMetrics().height()+9));
                QStringList tip = {c.title};
                if (!c.manufacturer.isEmpty()) tip.append(tr("Manufacturer: %1").arg(c.manufacturer));
                if (c.year) tip.append(tr("Year: %1").arg(c.year));
                if (!c.chipset.isEmpty()) tip.append(tr("Chipset: %1").arg(c.chipset));
                if (allCats) tip.append(tr("Category: %1").arg(c.category));
                row->setToolTip(0,tip.join('\n'));
                if (c.installed) {
                    row->setIcon(0,style()->standardIcon(QStyle::SP_DialogApplyButton));
                    selected=row;
                }
            }
            list->setSortingEnabled(true);
            list->setCurrentItem(selected?selected:list->topLevelItem(0));
            empty->setVisible(list->topLevelItemCount()==0);
            update();
        };
        connect(sortMode,qOverload<int>(&QComboBox::currentIndexChanged),this,[=](int idx) {
            static const struct { int col; Qt::SortOrder order; } modes[] = {
                {0, Qt::AscendingOrder}, {0, Qt::DescendingOrder},
                {1, Qt::AscendingOrder}, {2, Qt::AscendingOrder},
                {2, Qt::DescendingOrder}, {3, Qt::AscendingOrder}
            };
            if (idx >= 0 && idx < 6)
                list->sortItems(modes[idx].col, modes[idx].order);
        });
        connect(list->header(),&QHeaderView::sortIndicatorChanged,this,[=](int col, Qt::SortOrder order) {
            QSignalBlocker block(sortMode);
            int idx = 0;
            if (col == 0) idx = order == Qt::DescendingOrder ? 1 : 0;
            else if (col == 1) idx = 2;
            else if (col == 2) idx = order == Qt::DescendingOrder ? 4 : 3;
            else if (col == 3) idx = 5;
            sortMode->setCurrentIndex(idx);
        });
        connect(list,&QTreeWidget::currentItemChanged,this,update);
        connect(list,&QTreeWidget::itemActivated,this,[=]{ if (apply->isEnabled()) apply->click(); });
        connect(search,&QLineEdit::textChanged,this,refill);
        connect(vendorFilter,qOverload<int>(&QComboBox::currentIndexChanged),this,refill);
        connect(role,qOverload<int>(&QComboBox::currentIndexChanged),this,[=] {
            populateVendors();
            refill();
        });
        connect(categories,&QListWidget::currentRowChanged,this,[=] {
            QSignalBlocker block(role);
            role->setCurrentIndex(0);
            populateVendors();
            refill();
        });
        connect(buttons,&QDialogButtonBox::accepted,this,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
        categories->setCurrentRow(initial);
        populateVendors();
        refill();
        search->setFocus();
    }
};
}
void SettingsExpansion::ensureCardPages()
{
    for (int page:{Settings::PAGE_DISPLAY,Settings::PAGE_SOUND,Settings::PAGE_NETWORK,
                   Settings::PAGE_PORTS,Settings::PAGE_STORAGE,Settings::PAGE_OTHER})
        settings->ensurePage(page);
}

int SettingsExpansion::occupiedBay(const Expansion::Slot &slot) const
{
    if (slot.bay.isEmpty()) return 0;
    auto find=[&](const Expansion::Layout &candidate) {
        for (int i=0;i<candidate.connectors.size();++i) {
            const auto &other=candidate.connectors[i];
            if (other.bay==slot.bay && slot.id!=other.id && assignments.contains(other.id))
                return candidate.slotNumber(i);
        }
        return 0;
    };
    if (int number=find(layout)) return number;
    for (const auto &child : children)
        if (int number=find(child)) return number;
    return 0;
}

static int emptyCardSelection(const QByteArray &binding)
{
    // Removing the add-in card restores the machine default. Respect an
    // explicitly disabled controller when undoing an addition in Settings.
    if (binding=="comboBoxFD" && fdc_current[0]!=FDC_NONE) return FDC_INTERNAL;
    return 0;
}

void SettingsExpansion::chooseCard(int row)
{
    if (row<0 || row>=board().connectors.size()) return;
    if (!board().connectors[row].fixedCard.isEmpty()) return;
    ensureCardPages();
    syncDevices();
    Slot slot=board().connectors[row];
    auto old=assignments.value(slot.id);

    if (occupiedBay(slot)) return;
    if (extender(old.control)) {
        const auto &child=children.at(hosts.indexOf(slot.id));
        for (const auto &s : child.connectors)
            if (assignments.contains(s.id)) {
                QMessageBox::information(this,tr("Expansion board"),tr("Remove all cards from the expansion board before replacing or removing it."));
                return;
            }
    }
    const auto machineId=settings->currentMachine();
    QVector<Choice> choices;
    QSet<QString> seen;
    auto controls=cardControls(machineId);
    // For replacement, prefer the existing instance over any free instance.
    std::stable_partition(controls.begin(),controls.end(),[&](const Control &c){return c.name==old.control;});
    for (const auto &control : controls) {
        auto key=QString::fromLatin1(control.name);
        auto *combo=settings->findChild<QComboBox *>(key);
        auto *check=settings->findChild<QCheckBox *>(key);
        bool current=control.name==old.control;
        // The Display page has already applied the core's multi-adapter rules.
        // Offer its primary choices separately, never as additional adapters.
        const bool replacePrimary=control.name=="comboBoxVideo" && !current && combo && combo->currentData().toInt()!=VID_NONE;
        if (control.single) {
            if (!check || !check->isEnabled() || (!current && check->isChecked())) continue;
        } else if (!combo || !combo->isEnabled()) continue;
        // Internal is the default even on an XT. It occupies no slot, but
        // selecting an external FDC must replace it, never add a second one.
        const bool replaceFdc=control.name=="comboBoxFD" && combo->currentData().toInt()==FDC_INTERNAL;
        if (!control.single && !current && !replacePrimary && !replaceFdc && combo->currentData().toInt()!=0) continue;
        for (int i=0;i<(control.single ? 1 : combo->count());++i) {
            const device_t *dev=control.single ? control.single : cardAt(combo,control,i);
            if (!dev || !dev->internal_name) continue;
            const QString id=QString::fromUtf8(dev->internal_name);
            auto physical=Expansion::cardPhysical(id,dev->flags,layout.cardProfiles.value(id));
            if (compatible(physical,slot.physical)==Match::No) continue;
            if (replacePrimary && i==combo->currentIndex()) continue;
            const auto signature=(replacePrimary ? QStringLiteral("primary/") : control.category+"/")+id;
            if (seen.contains(signature)) continue;
            seen.insert(signature);
            auto title=control.single ? check->text().remove('&') : cleanName(combo->itemText(i));
            if (sli && control.single==&voodoo_device) title=tr("%1 (SLI, two PCI slots)").arg(title);
            const auto meta=CardCatalog::lookup(id,title);
            choices.append({control.name,control.category,control.icon,id,
                title,
                physicalName(physical),meta.manufacturer,meta.chipset,meta.year,
                control.single ? QVariant(true) : combo->itemData(i),
                current && old.card==id,
                replacePrimary ? cleanName(combo->currentText()) : QString(),dev,replaceFdc});
        }
    }
    if (!active || (fixedBridgeActive() && layout.riser)) {
        const auto unit=settings->machine->expansionUnit();
        if (!active && accepts5161(row) && (unit==SettingsMachine::ExpansionUnit::Disabled || old.control==ibm5161)) {
            const auto id=QString::fromLatin1(ibm5161);
            const auto title=adapterName(ibm5161);
            const auto meta=CardCatalog::lookup(id,title);
            choices.append({ibm5161,tr("Expansion boards"),"isa_memory",id,
                            title,tr("8-bit ISA"),meta.manufacturer,meta.chipset,meta.year,{},old.control==ibm5161});
        }
        const bool pci=slot.physical.bus==Bus::Pci;
        const bool isa=slot.physical.bus==Bus::Isa || slot.physical.bus==Bus::Eisa || slot.physical.bus==Bus::Vlb;
        if (pci && machine_has_bus(machineId, MACHINE_BUS_PCI)) {
            int freeCap = captureControlSlot(old.control);
            if (freeCap < 0) {
                for (int s = 0; s < CAPTURE_CARD_MAX; ++s)
                    if (settings->currentCaptureCard(s) == CAPTURE_CARD_NONE) { freeCap = s; break; }
            }
            if (freeCap >= 0) {
                const QByteArray capBinding = QByteArray(capturePrefix) + QByteArray::number(freeCap);
                for (int type = CAPTURE_CARD_BT848; type < CAPTURE_CARD_COUNT; ++type) {
                    const device_t *dev = capture_card_get_device(type);
                    if (!dev || !dev->internal_name)
                        continue;
                    const QString cid = QString::fromUtf8(dev->internal_name);
                    const QString title = cleanName(QString::fromUtf8(dev->name));
                    const auto meta = CardCatalog::lookup(cid, title);
                    choices.append({ capBinding, tr("Video capture"), QStringLiteral(":/menuicons/qt/icons/take_screenshot.ico"),
                                     cid, title, QStringLiteral("PCI"), meta.manufacturer, meta.chipset, meta.year,
                                     type, capBinding == old.control && old.card == cid });
                }
            }
        }
        const auto key=pci?pciBridge:isaRiser;
        bool exists=false;
        for (auto it=assignments.cbegin();it!=assignments.cend();++it)
            if (it.key()!=slot.id && it->control==key) exists=true;
        if (!exists && ((pci && machine_has_bus(machineId,MACHINE_BUS_PCI) && machine!="presario2240" && machine!="presario4500") ||
                        (isa && machine_has_bus(machineId,MACHINE_BUS_ISA)))) {
            const auto id=QString::fromLatin1(key);
            const auto title=adapterName(key);
            const auto meta=CardCatalog::lookup(id,title);
            choices.append({key,tr("Expansion boards"),"isa_memory",id,title,
                pci ? "PCI" : "ISA",meta.manufacturer,meta.chipset,meta.year,{},old.control==key});
        }
    }
    std::stable_sort(choices.begin(),choices.end(),[](const Choice &a,const Choice &b) {
        return a.category.localeAwareCompare(b.category)<0;
    });
    CardPicker dialog(this,choices,tr("Slot %1 · %2").arg(board().slotNumber(row)).arg(Expansion::slotName(slot)),assignedName(slot.id));
    if (dialog.exec()!=QDialog::Accepted || dialog.choice==-1) return;
    if (dialog.choice==-2) {
        removeSlot(row+FirstSlot);
        return;
    }
    const auto chosen=choices.at(dialog.choice);
    auto setDevice=[&](const QByteArray &binding,const QVariant &value) {
        if (binding.isEmpty() || extender(binding)) return true;
        if (const int capSlot = captureControlSlot(binding); capSlot >= 0) {
            settings->setCaptureCard(capSlot, value.toInt());
            return true;
        }
        const auto name=QString::fromLatin1(binding);
        if (auto *check=settings->findChild<QCheckBox *>(name)) {
            if (!check->isEnabled()) return false;
            check->setChecked(value.toBool());
            return check->isChecked()==value.toBool();
        }
        auto *combo=settings->findChild<QComboBox *>(name);
        if (!combo || !combo->isEnabled()) return false;
        int idx=combo->findData(value);
        if (idx<0) return false;
        combo->setCurrentIndex(idx);
        return combo->currentData()==value;
    };
    auto *prior=settings->findChild<QComboBox *>(QString::fromLatin1(old.control));
    QVariant restore=prior ? prior->currentData() : QVariant(true);
    bool different=chosen.binding!=old.control;
    if (different && old.control==voodooControl && sli && !missingSliSlot &&
        QMessageBox::question(this,tr("Voodoo SLI"),tr("Remove both Voodoo cards? To keep one, turn off SLI in the Voodoo settings."),
                              QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)
        return;
    if (different && old.control=="comboBoxVideo") {
        if (!setDevice(chosen.binding,chosen.value)) return;
        if (!removePrimaryVideo()) {
            setDevice(chosen.binding,emptyCardSelection(chosen.binding));
            return;
        }
    } else if ((different && !setDevice(old.control,emptyCardSelection(old.control))) || !setDevice(chosen.binding,chosen.value)) {
        setDevice(old.control,restore);
        QMessageBox::information(this,tr("Expansion card"),tr("This device is required or its configuration changed. The previous selection was kept."));
        refresh();
        return;
    }
    if (!chosen.replacesPrimary.isEmpty()) {
        for (auto it=assignments.begin();it!=assignments.end();) {
            if (it->control==chosen.binding) it=assignments.erase(it);
            else ++it;
        }
    }
    assignments.remove(slot.id);
    if (!chosen.binding.isEmpty()) assignments.insert(slot.id,{chosen.binding,chosen.id});
    if (old.control==ibm5161 || chosen.binding==ibm5161)
        settings->machine->setExpansionUnitEnabled(chosen.binding==ibm5161);
    if (extender(chosen.binding) || extender(old.control)) {
        rebuildBoards(active);
        if (extender(chosen.binding)) tabs->setCurrentIndex(hosts.indexOf(slot.id)+1);
        else preview->navigate(row+FirstSlot);
    } else refresh();
}

bool SettingsExpansion::removePrimaryVideo()
{
    QByteArray promoted;
    if (!settings->display->removePrimaryCard(promoted)) {
        QMessageBox::information(this, tr("Graphics"), tr("None of the remaining cards can be the primary display."));
        return false;
    }
    if (!promoted.isEmpty())
        for (auto &a : assignments)
            if (a.control == promoted) a.control = "comboBoxVideo";
    return true;
}

void SettingsExpansion::removeSlot(int row)
{
    const int i = row - FirstSlot;
    if (i < 0 || i >= board().connectors.size())
        return;
    const auto &slot = board().connectors[i];
    if (!slot.fixedCard.isEmpty())
        return;
    const auto old = assignments.value(slot.id);
    if (old.control.isEmpty())
        return;
    if (extender(old.control)) {
        const auto &child = children.at(hosts.indexOf(slot.id));
        for (const auto &s : child.connectors)
            if (assignments.contains(s.id)) {
                QMessageBox::information(this, tr("Expansion board"), tr("Remove all cards from the expansion board before replacing or removing it."));
                return;
            }
    }
    if (old.control == voodooControl && sli && !missingSliSlot &&
        QMessageBox::question(this, tr("Voodoo SLI"), tr("Remove both Voodoo cards? To keep one, turn off SLI in the Voodoo settings."),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    ensureCardPages();
    if (const int capSlot = captureControlSlot(old.control); capSlot >= 0) {
        settings->setCaptureCard(capSlot, CAPTURE_CARD_NONE);
    } else if (old.control == "comboBoxVideo") {
        if (!removePrimaryVideo()) return;
    } else if (!extender(old.control)) {
        const auto name = QString::fromLatin1(old.control);
        if (auto *check = settings->findChild<QCheckBox *>(name)) {
            if (!check->isEnabled())
                return;
            check->setChecked(false);
        } else if (auto *combo = settings->findChild<QComboBox *>(name)) {
            if (!combo->isEnabled())
                return;
            const int idx = combo->findData(emptyCardSelection(old.control));
            if (idx < 0) {
                QMessageBox::information(this, tr("Expansion card"), tr("This device is required and cannot be removed."));
                return;
            }
            combo->setCurrentIndex(idx);
        }
    }
    assignments.remove(slot.id);
    if (old.control == ibm5161)
        settings->machine->setExpansionUnitEnabled(false);
    if (extender(old.control)) {
        rebuildBoards(active);
        preview->navigate(row);
    } else {
        refresh();
    }
}

void SettingsExpansion::toggleBattery()
{
    preview->batteryRemoved = !preview->batteryRemoved;
    // Removing it again cancels a pending clear. Only a complete cycle counts.
    nvrResetPending = !preview->batteryRemoved;
    refresh();
}

void SettingsExpansion::showSlotContextMenu(int row, const QPoint &globalPos)
{
    if (row >= preview->blockStart()) {
        const int idx = row - preview->blockStart();
        if (idx >= 0 && idx < board().components.size() &&
            isBatteryRtcComponent(board().components[idx])) {
            const auto &part = board().components[idx];
            const QString curKey = preview->appearances.value(QStringLiteral("battery_style"));
            const BatteryStyle bStyle = batteryStyleFor(part, settings->currentMachine(), curKey);
            QMenu menu(this);
            const QString toggleLabel = bStyle == BatteryStyle::DallasRtc
                                            ? (preview->batteryRemoved ? tr("Reinstall RTC module") : tr("Remove RTC module"))
                                            : (preview->batteryRemoved ? tr("Reinstall CMOS battery") : tr("Remove CMOS battery"));
            menu.addAction(toggleLabel, this, [this] { toggleBattery(); });
            menu.addSeparator();
            QMenu *styleMenu = menu.addMenu(tr("Battery type"));
            const QList<QPair<QString, QString>> styles = {
                { {},                              tr("Automatic") },
                { QStringLiteral("coin"),          tr("CR2032 coin cell") },
                { QStringLiteral("varta_blue"),    tr("Varta 3/60DK (Blue NiCd)") },
                { QStringLiteral("varta_green"),   tr("Varta 3/V80H (Green NiMH)") },
                { QStringLiteral("varta_mempac"),  tr("Varta Mempac 3.6V") },
                { QStringLiteral("dallas"),        tr("Dallas DS12887 RTC") },
                { QStringLiteral("lithium"),       tr("3.6V Lithium cylinder") },
                { QStringLiteral("external"),      tr("External 6V battery pack") },
            };
            for (const auto &entry : styles) {
                QAction *act = styleMenu->addAction(entry.second, this, [this, key = entry.first] {
                    if (key.isEmpty())
                        preview->appearances.remove(QStringLiteral("battery_style"));
                    else
                        preview->appearances.insert(QStringLiteral("battery_style"), key);
                    refresh();
                });
                act->setCheckable(true);
                act->setChecked(curKey == entry.first);
            }
            menu.exec(globalPos);
        }
        return;
    }
    const int i = row - FirstSlot;
    if (i < 0 || i >= board().connectors.size())
        return;
    const auto &slot = board().connectors[i];
    const auto a = assignments.value(slot.id);
    QMenu menu(this);
    if (slot.fixedCard.isEmpty()) {
        auto *pick = menu.addAction(a.control.isEmpty() ? tr("Add card…") : tr("Change card…"), this, [this, i] { chooseCard(i); });
        pick->setEnabled(layoutError.isEmpty() && !occupiedBay(slot));
    }
    if (extender(a.control)) {
        menu.addAction(tr("View board"), this, [this, slot] {
            tabs->setCurrentIndex(1 + hosts.indexOf(slot.id));
        });
    }
    if (!a.control.isEmpty() && !extender(a.control) && !isCaptureControl(a.control)) {
        auto *btn = configuration(row);
        if (btn && btn->isEnabled())
            menu.addAction(tr("Configure…"), this, [this, btn] { btn->click(); refresh(); });
    }
    if (routing->isVisible()) {
        const int tab = routing->property("routingTab").toInt();
        menu.addAction(settingsIcon("routing"), tr("Routing…"), this, [this, tab] { settings->openRouting(tab); });
    }
    if (!a.control.isEmpty() && slot.fixedCard.isEmpty()) {
        menu.addSeparator();
        menu.addAction(tr("Remove"), this, [this, row] { removeSlot(row); });
    }
    if (!menu.isEmpty())
        menu.exec(globalPos);
}

bool SettingsExpansion::canMoveSlot(int fromRow, int toRow) const
{
    const int fi = fromRow - FirstSlot, ti = toRow - FirstSlot;
    if (fi == ti || fi < 0 || ti < 0 || fi >= board().connectors.size() || ti >= board().connectors.size())
        return false;
    const auto &src = board().connectors[fi];
    const auto &dst = board().connectors[ti];
    if (!src.fixedCard.isEmpty() || !dst.fixedCard.isEmpty())
        return false;
    const auto a = assignments.value(src.id);
    const auto b = assignments.value(dst.id);
    if (a.control.isEmpty())
        return false;
    // Don't move into a bay blocked by a third slot.
    if (!dst.bay.isEmpty() && dst.bay != src.bay && occupiedBay(dst))
        return false;
    auto fitsSlot = [&](const Assignment &card, const Expansion::Slot &target) -> bool {
        if (card.control.isEmpty())
            return true;
        if (extender(card.control)) {
            if (card.control == ibm5161)
                return !active && accepts5161(ti);
            return card.control == pciBridge ? target.physical.bus == Bus::Pci
                                             : (target.physical.bus == Bus::Isa || target.physical.bus == Bus::Eisa || target.physical.bus == Bus::Vlb);
        }
        if (const int capSlot = captureControlSlot(card.control); capSlot >= 0)
            return target.physical.bus == Bus::Pci;
        for (const auto &c : cardControls(settings->currentMachine())) {
            if (c.name != card.control)
                continue;
            const auto *dev = c.single ? c.single : cardAt(settings->findChild<QComboBox *>(QString::fromLatin1(c.name)), c,
                                                           settings->findChild<QComboBox *>(QString::fromLatin1(c.name))
                                                               ? settings->findChild<QComboBox *>(QString::fromLatin1(c.name))->currentIndex() : -1);
            if (!dev)
                return false;
            const auto phys = Expansion::cardPhysical(card.card, dev->flags, layout.cardProfiles.value(card.card));
            return compatible(phys, target.physical) != Match::No;
        }
        return false;
    };
    return fitsSlot(a, dst) && fitsSlot(b, src);
}

void SettingsExpansion::moveSlotCard(int fromRow, int toRow)
{
    if (!canMoveSlot(fromRow, toRow))
        return;
    const auto &src = board().connectors[fromRow - FirstSlot];
    const auto &dst = board().connectors[toRow - FirstSlot];
    const auto a = assignments.take(src.id);
    const auto b = assignments.take(dst.id);
    if (!a.control.isEmpty())
        assignments.insert(dst.id, a);
    if (!b.control.isEmpty())
        assignments.insert(src.id, b);
    if (extender(a.control) || extender(b.control)) {
        rebuildBoards(active);
        selectRow(toRow);
    } else {
        refresh();
        selectRow(toRow);
    }
}
int SettingsExpansion::changed() const
{
    if (nvrResetPending || preview->memoryConfig!=preview->savedMemoryConfig ||
        preview->profiles != preview->savedProfiles) return SETTINGS_REQUIRE_HARD_RESET;
    if (sli!=savedVoodooSli()) return 1;
    if (preview->appearances != preview->savedAppearances || layoutPath != savedPath || assignments.size() != savedAssignments.size())
        return 1;
    for (auto it = assignments.cbegin(); it != assignments.cend(); ++it) {
        const auto saved = savedAssignments.value(it.key());
        if (saved.control != it->control || saved.card != it->card || saved.sliPartner != it->sliPartner || assignedName(it.key()).isEmpty())
            return 1;
    }
    return 0;
}

bool SettingsExpansion::commitBatteryReset()
{
    if (!nvrResetPending)
        return true;

    const int mid = settings->currentMachine();
    const QString name = QString::fromUtf8(machine_get_nvr_name_ex(mid));
    const QDir folder(QDir(QString::fromUtf8(usr_path)).filePath(QStringLiteral(NVR_PATH)));
    auto fail = [this](const QString &reason) {
        QMessageBox::warning(this, tr("CMOS battery"), tr("Could not clear CMOS / NVR.\n%1").arg(reason));
        return false;
    };
    if (name.isEmpty() || QFileInfo(name).fileName() != name)
        return fail(tr("Invalid NVR file name."));

    const QFileInfo dirInfo(folder.absolutePath());
    if (dirInfo.exists() && (!dirInfo.isDir() || !dirInfo.isReadable()))
        return fail(QDir::toNativeSeparators(folder.absolutePath()));

    // An absent file already gives us factory defaults. Keep the running
    // RTC attached until the on-disk clear succeeds, so a failed save can retry.
    QFile file(folder.filePath(name + QStringLiteral(".nvr")));
    const QFileInfo info(file);
    if ((info.exists() || info.isSymLink()) && !file.remove())
        return fail(QDir::toNativeSeparators(file.fileName()) + QLatin1Char('\n') + file.errorString());

    if (mid == ::machine) {
        nvr_close();
        nvr_dosave = 0;
    }
    nvrResetPending = false;
    return true;
}

void SettingsExpansion::save()
{
    syncDevices();
    if (sli!=savedVoodooSli()) config_set_int(voodoo_device.name,"sli",sli);
    const auto target = section();
    if (preview->memoryConfig != preview->savedMemoryConfig) {
        if (preview->memoryConfig.isEmpty()) config_delete_var(target.constData(),"memory_banks");
        else config_set_string(target.constData(),"memory_banks",preview->memoryConfig.constData());
    }
    for (int slot = 0; slot < SPD_MAX_SLOTS; ++slot) {
        const auto data = preview->profiles.value(slot);
        if (data == preview->savedProfiles.value(slot)) continue;
        for (int half = 0; half < 2; ++half) {
            const auto key = "spd_" + QByteArray::number(SPD_BASE_ADDR + slot, 16) + "_" + QByteArray::number(half);
            if (data.isEmpty()) config_delete_var(target.constData(), key.constData());
            else config_set_string(target.constData(), key.constData(), data.mid(half*128,128).toHex().constData());
        }
    }
    for (const auto &key:preview->savedAppearances.keys())
        if (!preview->appearances.contains(key)) config_delete_var(target.constData(),key.toUtf8().constData());
    for (auto it=preview->appearances.cbegin();it!=preview->appearances.cend();++it)
        config_set_string(target.constData(),it.key().toUtf8().constData(),it.value().toUtf8().constData());
    // A missing installation pack or custom layout must not erase the
    // saved machine's card routing when an unrelated setting is saved.
    if (!layoutError.isEmpty())
        return;
    // Refresh all keys so moving or removing a bridge cannot leave orphan routes.
    config_delete_var(target.constData(),"pci_bridge");
    auto route=[&](const char *prefix,int n,QString id={}) {
        auto key=QByteArray(prefix)+QByteArray::number(n);
        if (id.isEmpty()) config_delete_var(target.constData(),key.constData());
        else config_set_string(target.constData(),key.constData(),id.toUtf8().constData());
    };
    int number=0;
    int downstream=0;
    for (const auto &slot : layout.host().connectors) {
        if (slot.physical.bus!=Bus::Pci) continue;
        ++number;
        auto a=assignments.value(slot.id);
        if (a.control==pciBridge) {
            config_set_int(target.constData(),"pci_bridge",number);
            route("pci_slot_",number);
            for (const auto &s : children.at(hosts.indexOf(slot.id)).connectors)
                route("pci_child_",++downstream,assignments.value(s.id).card);
        } else route("pci_slot_",number,a.card);
    }
    // pci_register_bus_slot numbers all machine-provided normal slots
    // consecutively. Only the optional DEC 21150 uses pci_child_*.
    const int fixed=hosts.indexOf(QString());
    if (fixed>=0 && !layout.riser)
        for (const auto &slot : children.at(fixed).connectors)
            route("pci_slot_",++number,assignments.value(slot.id).card);
    while (number<32) route("pci_slot_",++number);
    while (downstream<9) route("pci_child_",++downstream);
    config_set_string(target.constData(), "layout", layoutPath.toUtf8().constData());
    for (auto it = savedAssignments.cbegin(); it != savedAssignments.cend(); ++it) {
        if (!assignments.contains(it.key()) || assignedName(it.key()).isEmpty())
            config_delete_var(target.constData(), allocationKey(it.key()).constData());
    }
    for (auto it = assignments.cbegin(); it != assignments.cend(); ++it) {
        if (!assignedName(it.key()).isEmpty()) {
            const auto value = it->control + "|" + it->card.toUtf8() + (it->sliPartner ? "|2" : "");
            config_set_string(target.constData(), allocationKey(it.key()).constData(), value.constData());
        }
    }
}


// The live window owns copies of board geometry and card artwork. No settings
// widgets, device pointers, or editor callbacks survive the snapshot.
namespace {
class LiveCard final : public QDialog {
    Expansion::CardArt::Model card;
public:
    LiveCard(QWidget *parent, const Expansion::CardArt::Model &model, const QString &title)
        : QDialog(parent), card(model)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        Expansion::CardArt::populateInspector(*this,card,title,nullptr);
        if (card.diagnostic) {
            auto *timer=new QTimer(this);
            connect(timer,&QTimer::timeout,this,[this] {
                const int code=postcard_display_code();
                if (card.postCode==code) return;
                card.postCode=code;
                update();
            });
            timer->start(100);
        }
    }
};

#ifdef PHYSICAL_STORAGE
class LiveWindow final : public QDialog {
public:
    using QDialog::QDialog;
    QTimer clock;

    void wake()
    {
        if (isVisible() && !isMinimized() && !clock.isActive() && clock.interval())
            clock.start();
    }

protected:
    void showEvent(QShowEvent *e) override
    {
        QDialog::showEvent(e);
        wake();
    }
    void changeEvent(QEvent *e) override
    {
        QDialog::changeEvent(e);
        if (e->type()==QEvent::WindowStateChange) {
            if (isMinimized()) clock.stop();
            else QTimer::singleShot(0,this,[this] { wake(); });
        }
    }
    void hideEvent(QHideEvent *e) override
    {
        clock.stop();
        QDialog::hideEvent(e);
    }
};

class LiveFan : public QWidget {
public:
    int role=0, mm=0, rpm=0;
    double phase=0;
    QByteArray id;
    QLabel *readout=nullptr;
    using QWidget::QWidget;
    void refresh(int ms)
    {
        const int next=storage_fan_rpm(role);
        if (next!=rpm) {
            rpm=next;
            readout->setText(tr("%1 RPM").arg(rpm));
        }
        if (!rpm) return;
        // Display at 1/100 speed. Stay below half a blade pitch even on
        // the eleven-blade rotor if a frame arrives late.
        phase=std::fmod(phase+std::min(12.,rpm*ms*.00006),360.);
        update();
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        CoolingArt::paint(p,rect(),id,mm,phase);
    }
};
#endif
}

void SettingsExpansion::openLive(QWidget *parent)
{
    if (Settings::settings) return;
#ifdef PHYSICAL_STORAGE
    auto *dialog=new LiveWindow(parent);
#else
    auto *dialog=new QDialog(parent);
#endif
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("expansionLive");
    dialog->setWindowTitle(tr("Live view"));
    dialog->setWindowIcon(settingsIcon("machine"));
    Expansion::CardArt::mountArtwork(dialog);
    auto *row=new QHBoxLayout(dialog);
    auto *boards=new QTabWidget(dialog);
    row->addWidget(boards,1);
    auto *side=new QVBoxLayout;
    row->addLayout(side);
    auto *cards=new QListWidget(dialog);
    cards->setObjectName("liveCards");
    const int sidebarWidth=std::max(246,dialog->fontMetrics().horizontalAdvance(QLatin1Char('M'))*22);
    cards->setFixedWidth(sidebarWidth);
    auto *previewButton=new QPushButton(tr("View card…"),dialog);
    previewButton->setObjectName("liveCardPreview");
    previewButton->setAutoDefault(false);
    previewButton->setEnabled(false);
    auto *caption=new QLabel(dialog);
    auto *connection=new QLabel(dialog);
    for (auto *label : {caption,connection}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignTop|Qt::AlignLeft);
        label->setFixedSize(sidebarWidth,2*label->fontMetrics().lineSpacing()+4);
    }
    side->addWidget(new QLabel(tr("Installed cards"),dialog));
    side->addWidget(cards,1);
    side->addWidget(previewButton,0,Qt::AlignRight);
    side->addWidget(caption);
    side->addWidget(connection);

    // Reuse the same resolution of layouts, CPU finishes, bridges and slot
    // assignments as Settings, then release the editor before running again.
    runctl_sync_pause();
    {
        Settings snapshot(parent,true);
        auto *source=snapshot.expansion;
        for (int i=0;i<source->tabs->count();++i) {
            source->showBoard(i);
            auto *src=source->preview;
            auto *view=new ExpansionPreview(boards);
            view->ownedLayout=*src->layout;
            view->layout=&view->ownedLayout;
            view->blocks=src->blocks;
            view->tips=src->tips;
            view->occupied=src->occupied;
            view->cardEdges=src->cardEdges;
            view->cardModels=src->cardModels;
            view->memoryCount=src->memoryCount;
            view->memoryBanks=src->memoryBanks;
            view->memoryHints=src->memoryHints;
            view->mainBoard=src->mainBoard;
            view->cpuPackage=src->cpuPackage;
            view->cpuId=src->cpuId;
            view->cpuVendor=src->cpuVendor;
            view->cpuSpeed=src->cpuSpeed;
            view->chipsetHint=src->chipsetHint;
            view->boardStamp=src->boardStamp;
            view->chipsetIcs=src->chipsetIcs;
            view->machineId=src->machineId;
            view->stepping=src->stepping;
            view->appearances=src->appearances;
            view->primary=src->primary;
            view->x87=src->x87;
            view->weitek=src->weitek;
            view->machineName=src->machineName;
            view->captions=src->captions;
            for (int j=0;j<view->blocks.size();++j) {
                const auto &block=view->blocks[j];
                if (block.driveChannel<0) continue;
                auto &text=view->captions[view->blockStart()+j];
                text+="\n"+snapshot.headerDrives(block.page,block.driveChannel).text;
                // Reserve the largest drive list once so selecting a header
                // neither clips a device nor moves the fan readouts.
                const auto bounds=caption->fontMetrics().boundingRect(0,0,sidebarWidth,0,Qt::TextWordWrap,text);
                caption->setFixedHeight(std::max(caption->height(),bounds.height()+4));
            }
#ifndef EXPANSION_BLOCK_DIAGRAM
            view->connectionText=connection;
#endif
            boards->addTab(view,source->tabs->tabIcon(i),source->tabs->tabText(i));
            view->navigate=[view,previewButton,caption,cards](int index) {
                if (index<0 || index>=view->tips.size()) return;
                view->selected=index;
                view->update();
                caption->setText(view->captions.value(index));
                const int slot=index-FirstSlot;
                previewButton->setEnabled(view->occupied.value(slot).isValid() && view->cardModels.value(slot).valid());
                QSignalBlocker guard(cards);
                cards->setCurrentRow(-1);
                for (int j=0;j<cards->count();++j)
                    if (cards->item(j)->data(Qt::UserRole).toInt()==index)
                        cards->setCurrentRow(j);
            };
            view->activate=[dialog,view,i](int index) {
                const int slot=index-FirstSlot;
                if (!view->occupied.value(slot).isValid() || !view->cardModels.value(slot).valid()) return;
                const QString key=QStringLiteral("liveCard_%1_%2").arg(i).arg(slot);
                auto *child=dialog->findChild<QDialog *>(key);
                if (!child) {
                    child=new LiveCard(dialog,view->cardModels.at(slot),view->captions.value(index));
                    child->setObjectName(key);
                }
                child->showNormal();
                child->raise();
                child->activateWindow();
            };
        }
    }
#ifdef PHYSICAL_STORAGE
    const int speeds[]={cpu_f && storage_cpu_fan_supported(cpu_f->package) ? fan_cpu_rpm : 0,
                        fan_psu_rpm,fan_case_rpm};
    const QString roles[]={tr("CPU fan"),tr("Power supply fan"),tr("Case fan")};
    QList<LiveFan *> running;
    for (int i=0;i<PS_FAN_COUNT;i++) {
        if (!speeds[i]) continue;
        auto *graphic=new LiveFan(dialog);
        graphic->role=i;
        graphic->id=fan_models[i] ? fan_models[i] : "";
        const auto *model=ps_fan_profile_find(i,fan_models[i]);
        graphic->mm=model ? model->width_mm : i==0 ? 50 : i==1 ? 80 : 92;
        graphic->setFixedSize(106,74);
        graphic->setObjectName(QStringLiteral("liveFan%1").arg(i));
        if (model) graphic->setToolTip(QString::fromLatin1(model->name));
        auto *fanRow=new QHBoxLayout;
        fanRow->addWidget(graphic);
        auto *text=new QVBoxLayout;
        text->addStretch();
        text->addWidget(new QLabel(roles[i],dialog));
        graphic->readout=new QLabel(tr("0 RPM"),dialog);
        text->addWidget(graphic->readout);
        text->addStretch();
        fanRow->addLayout(text,1);
        side->addLayout(fanRow);
        running.append(graphic);
        if (i==PS_FAN_CPU) {
            auto *view=static_cast<ExpansionPreview *>(boards->widget(0));
            view->fanId=graphic->id;
            view->fanWidth=graphic->mm;
        }
    }
    if (!running.isEmpty()) {
        auto *clock=&dialog->clock;
        clock->setInterval(40);
        clock->setTimerType(Qt::PreciseTimer);
        if (auto *window=qobject_cast<MainWindow *>(parent))
            connect(window,&MainWindow::vmmRunningStateChanged,dialog,[dialog] { dialog->wake(); });
        QElapsedTimer elapsed;
        elapsed.start();
        connect(clock,&QTimer::timeout,dialog,[dialog,running,boards,elapsed]() mutable {
            const int ms=int(elapsed.restart());
            const bool off=runctl_pause_reasons() & RUN_PAUSE_POWER;
            if (dialog->isMinimized() || (runctl_paused() && !off)) {
                dialog->clock.stop();
                return;
            }
            bool moving=false;
            for (auto *fan:running) {
                fan->refresh(std::min(ms,100));
                moving |= fan->rpm>0;
            }
            if (off && !moving) dialog->clock.stop();
            auto *cpu=running.first();
            if (cpu->role==PS_FAN_CPU && cpu->rpm && boards->currentIndex()==0) {
                auto *view=static_cast<ExpansionPreview *>(boards->widget(0));
                view->fanAngle=cpu->phase;
                if (!view->rotorClip.isEmpty()) view->update(view->rotorClip);
                else if (!view->fanBox.isEmpty()) view->update(view->fanBox.toAlignedRect().adjusted(-2,-2,2,2));
            }
        });
    }
#endif
    runctl_sync_resume();
    connect(cards,&QListWidget::currentRowChanged,dialog,[boards,cards](int j) {
        if (auto *item=cards->item(j))
            static_cast<ExpansionPreview *>(boards->currentWidget())->navigate(item->data(Qt::UserRole).toInt());
    });
    auto openCard=[boards,cards] {
        if (const auto *item=cards->currentItem())
            static_cast<ExpansionPreview *>(boards->currentWidget())->activate(item->data(Qt::UserRole).toInt());
    };
    connect(previewButton,&QPushButton::clicked,dialog,openCard);
    connect(cards,&QListWidget::itemActivated,dialog,openCard);
    auto switchBoard=[boards,cards,caption,previewButton,connection](int i) {
        if (i<0) return;
        auto *view=static_cast<ExpansionPreview *>(boards->widget(i));
        cards->clear();
        caption->clear();
        connection->clear();
        previewButton->setEnabled(false);
        for (int j=0;j<view->occupied.size();++j) {
            if (!view->occupied[j].isValid()) continue;
            auto *item=new QListWidgetItem(view->captions.value(j+FirstSlot),cards);
            item->setData(Qt::UserRole,j+FirstSlot);
        }
        if (cards->count()) cards->setCurrentRow(0);
        else caption->setText(tr("No cards installed"));
    };
    connect(boards,&QTabWidget::currentChanged,dialog,switchBoard);
    switchBoard(0);
    dialog->resize(960,680);
    dialog->show();
}
