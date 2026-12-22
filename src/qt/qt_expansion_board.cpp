/*
 * 86Box    Motherboard and expansion board construction.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_board.hpp"
#include "qt_battery_art.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/pci.h>
#include "cpu_table.h"
const char *machine_chipset_description(int m);
}

#include "qt_board_storage.hpp"

namespace Expansion {
static QString
tr(const char *text)
{
    return QCoreApplication::translate("SettingsExpansion", text);
}

ChipsetIcs
chipsetParts(int machineId)
{
    ChipsetIcs ics;
    if (const char *cs = machine_chipset_description(machineId); cs && *cs) {
        ics.family       = QString::fromUtf8(cs);
        const QString fl = ics.family.toLower();
        if (fl == "none" || fl == "discrete" || fl == "proprietary")
            ics.family.clear();
    }
    // Width in mm where known (Intel 82443BX, 492-ball BGA mechanical drawing).
    static const struct {
        int         chipset;
        const char *northbridge;
        const char *southbridge;
        double      northbridgeWidth = 0;
    } parts[] = {
        { MACHINE_CHIPSET_ALI_ALADDIN_IV_PLUS, "ALi M1531", "ALi M1543" },
        { MACHINE_CHIPSET_ALI_ALADDIN_V, "ALi M1541", "ALi M1543C" },
        { MACHINE_CHIPSET_ALI_ALADDIN_PRO_II, "ALi M1621", "ALi M1543C" },
        { MACHINE_CHIPSET_ALI_M1489, "ALi M1489", "ALi M1487" },
        { MACHINE_CHIPSET_CYRIX_CX5530, "Cyrix MediaGX", "Cyrix CS5530" },
        { MACHINE_CHIPSET_INTEL_420TX, "Intel 82424TX", "Intel 82378IB" },
        { MACHINE_CHIPSET_INTEL_420ZX, "Intel 82424ZX", "Intel 82378ZB" },
        { MACHINE_CHIPSET_INTEL_420EX, "Intel 82425EX", "Intel 82426EX" },
        { MACHINE_CHIPSET_INTEL_430LX, "Intel 82434LX", "Intel 82378ZB" },
        { MACHINE_CHIPSET_INTEL_430NX, "Intel 82434NX", "Intel 82378ZB" },
        { MACHINE_CHIPSET_INTEL_430FX, "Intel 82437FX", "Intel 82371FB" },
        { MACHINE_CHIPSET_INTEL_430HX, "Intel 82439HX", "Intel 82371SB" },
        { MACHINE_CHIPSET_INTEL_430VX, "Intel 82437VX", "Intel 82371SB" },
        { MACHINE_CHIPSET_INTEL_430TX, "Intel 82439TX", "Intel 82371AB" },
        { MACHINE_CHIPSET_INTEL_450KX, "Intel 82454KX", "Intel 82378ZB" },
        { MACHINE_CHIPSET_INTEL_450GX, "Intel 82454GX", "Intel 82378ZB" },
        { MACHINE_CHIPSET_INTEL_440FX, "Intel 82441FX", "Intel 82371SB" },
        { MACHINE_CHIPSET_INTEL_440EX, "Intel 82443EX", "Intel 82371EB" },
        { MACHINE_CHIPSET_INTEL_440LX, "Intel 82443LX", "Intel 82371AB" },
        { MACHINE_CHIPSET_INTEL_440BX, "Intel 82443BX", "Intel 82371EB", 35. },
        { MACHINE_CHIPSET_INTEL_440ZX, "Intel 82443ZX", "Intel 82371EB" },
        { MACHINE_CHIPSET_INTEL_440GX, "Intel 82443GX", "Intel 82371EB" },
        { MACHINE_CHIPSET_OPTI_547, "OPTi 82C547", "OPTi 82C822" },
        { MACHINE_CHIPSET_OPTI_571, "OPTi 82C571", "OPTi 82C572" },
        { MACHINE_CHIPSET_OPTI_597, "OPTi 82C597", "OPTi 82C596" },
        { MACHINE_CHIPSET_OPTI_VIPER, "OPTi 82C557", "OPTi 82C558" },
        { MACHINE_CHIPSET_SIS_496, "SiS 85C496", "SiS 85C497" },
        { MACHINE_CHIPSET_SIS_501, "SiS 85C501", "SiS 85C503" },
        { MACHINE_CHIPSET_SIS_5501, "SiS 5501", "SiS 85C503" },
        { MACHINE_CHIPSET_SIS_5511, "SiS 5511", "SiS 5513" },
        { MACHINE_CHIPSET_SIS_5571, "SiS 5571", "SiS 5513" },
        { MACHINE_CHIPSET_SIS_5581, "SiS 5581", "SiS 5582" },
        { MACHINE_CHIPSET_SIS_5591, "SiS 5591", "SiS 5595" },
        { MACHINE_CHIPSET_SIS_5600, "SiS 5600", "SiS 5595" },
        { MACHINE_CHIPSET_SIS_530, "SiS 530", "SiS 5595" },
        { MACHINE_CHIPSET_SIS_620, "SiS 620", "SiS 5595" },
        { MACHINE_CHIPSET_SMSC_VICTORYBX_66, "Intel 82443BX", "SMSC SLC90E66", 35. },
        { MACHINE_CHIPSET_UMC_UM8881, "UMC UM8881F", "UMC UM8886BF" },
        { MACHINE_CHIPSET_UMC_UM8890BF, "UMC UM8890BF", "UMC UM8886AF" },
        { MACHINE_CHIPSET_VIA_VT82C496G, "VIA VT82C496G", "VIA VT82C505" },
        { MACHINE_CHIPSET_VIA_APOLLO_VPX, "VIA VT82C585", "VIA VT82C586B" },
        { MACHINE_CHIPSET_VIA_APOLLO_VP3, "VIA VT82C597", "VIA VT82C586B" },
        { MACHINE_CHIPSET_VIA_APOLLO_MVP3, "VIA VT82C598", "VIA VT82C586B" },
        { MACHINE_CHIPSET_VIA_APOLLO_PRO, "VIA VT82C691", "VIA VT82C596A" },
        { MACHINE_CHIPSET_VIA_APOLLO_PRO_133, "VIA VT82C693A", "VIA VT82C596B" },
        { MACHINE_CHIPSET_VIA_APOLLO_PRO_133A, "VIA VT82C694X", "VIA VT82C686B" },
        { MACHINE_CHIPSET_VLSI_SUPERCORE, "VLSI VL82C594", "VLSI VL82C595" },
        { MACHINE_CHIPSET_VLSI_WILDCAT, "VLSI VL82C591", "VLSI VL82C593" },
    };
    const auto chipset = machine_get_chipset(machineId);
    for (const auto &part : parts) {
        if (part.chipset != chipset)
            continue;
        ics.northbridge      = part.northbridge;
        ics.southbridge      = part.southbridge;
        ics.northbridgeWidth = part.northbridgeWidth;
        break;
    }
    if (ics.northbridge.isEmpty() && !ics.family.isEmpty())
        ics.northbridge = ics.family;
    return ics;
}

BatteryStyle
defaultBatteryStyleForMachine(int machineId)
{
    if (machineId < 0)
        return BatteryStyle::CoinCell;
    if (machine_has_bus(machineId, MACHINE_BUS_MCA))
        return BatteryStyle::LithiumCylinder;
    const int     t  = machines[machineId].type;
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

Component
component(Part type, QString kind, QString label, QRectF rect)
{
    return { type, kind, label, QPolygonF(rect) };
}

// Secondary boards use their own coordinate plane. Stored IDs cannot
// collide with another secondary board when its tab index changes.
Layout
backplane(const QByteArray &adapter, const Physical &host)
{
    Layout result;
    result.metric      = true;
    const bool  pci    = adapter == pciBridge;
    int         count  = pci ? 9 : 8;
    const bool  wide   = adapter != ibm5161 && host.width >= 16;
    const qreal height = count * 20.32 + 12;
    const qreal length = pci ? 86. : wide ? 132.
                                          : 84.;
    qreal       width  = length + 16;
    if (pci) {
        constexpr qreal chipSize = 34.;
        auto            bridge   = component(Part::Chip, "ic_chip", "DEC 21150",
                                             { width, (height - chipSize) / 2, chipSize, chipSize });
        bridge.package           = {
            { "form", "pqfp" },
            { "pins", 208    }
        };
        result.components.append(bridge);
        width += chipSize + 8;
    }
    result.outline = QPolygonF(QRectF(0, 0, width, height));
    for (int i = 0; i < count; i++) {
        const double  y  = 11 + 20.32 * i;
        const QString id = (pci ? "secondary.pci." : adapter == ibm5161 ? "secondary.5161."
                                                                        : "secondary.isa.")
            + QString::number(i + 1);
        result.connectors.append({
            id, pci ? "pci" : wide ? "isa_16"
                                   : "isa_8",
            {},
            QPolygonF(QRectF(8, y, length, 9)),
            pci ? Physical { Bus::Pci, 32, host.voltages }
             : Physical { Bus::Isa, wide ? 16 : 8 },
            y
        });
    }
    if (adapter == ibm5161)
        result.connectors.last().fixedCard = tr("IBM 5161 receiver card");
    return result;
}

int
onboardPciDevice(int id, bool secondary, int type)
{
    const auto *layout = machines[id].pci_layout;
    if (!layout)
        return -1;
    const auto &bus = secondary ? layout->secondary : layout->primary;
    for (unsigned i = 0; i < bus.count; ++i)
        if (bus.entries[i].type == type)
            return bus.entries[i].device;
    return -1;
}

static Component
scsiController(const device_t *device, QRectF footprint)
{
    auto chip  = component(Part::Chip, "onboard_scsi",
                           QString::fromUtf8(device->short_name ? device->short_name : device->name), footprint);
    chip.model = QString::fromUtf8(device->internal_name);
    return chip;
}

// A 21152 is wired to its own PCI_CARD_BRIDGE position. Its downstream
// connectors are normal machine slots, independent of any added 21150.
Layout
fixedPciBoard(int machine, const Layout &base)
{
    if (base.riser)
        return *base.riser;
    // Some machines (M21A) have both PCI buses on the same PCB.
    for (const auto &slot : base.connectors)
        if (slot.id == "fixed.pci.1")
            return {};
    Layout    result;
    const int count = machine_get_pci_slot_count(machine, 1);
    if (count <= 0)
        return result;
    result.metric       = true;
    const int   primary = machine_get_pci_slot_count(machine, 0);
    const qreal height  = count * 20.32 + 12;
    result.outline      = QPolygonF(QRectF(0, 0, 136, height));
    const auto *scsi    = onboardPciDevice(machine, true, PCI_CARD_SCSI) >= 0 ? machine_get_scsi_device(machine) : nullptr;
    auto        bridge  = component(Part::Chip, "pci_bridge", scsi ? "Intel 21152" : "DEC 21152",
                                    { 102, scsi ? 7. : (height - 26) / 2, 26, 26 });
    bridge.package      = {
        { "form", "pqfp" }
    };
    result.components.append(bridge);
    if (scsi)
        result.components.append(scsiController(scsi, { 102, height - 33, 26, 26 }));
    for (int i = 0; i < count; ++i) {
        const qreal y = 11 + 20.32 * i;
        result.connectors.append({
            "fixed.pci." + QString::number(i + 1), "pci", {},
                  QPolygonF(QRectF(8, y, 86, 9)), { Bus::Pci, 32, V50 },
                  y, {},
                  primary + i + 1
        });
    }
    return result;
}

QJsonObject
boardHints(int id)
{
    QFile file(":/expansion/board_hints.json");
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value(QString::fromUtf8(machines[id].internal_name)).toObject();
}

static bool
onboardFloppy(int machine, const QJsonObject &hints)
{
    return machine_has_flags(machine, MACHINE_FDC) || machine_get_fdc_device(machine) || hints.value("super_io").toBool();
}

// The rear edge is the local y axis. Keep the port face on the perimeter,
// even when the asset is rotated or uses the original photo's pixel scale.
static QVector<Component>
rearPorts(Layout &layout, Templates::Placement &plan,
          int id, bool at, bool mirrored, const QJsonObject &hints)
{
    using namespace Expansion::Templates;

    const auto        &m        = machines[id];
    const auto         flags    = m.flags | (hints.value("super_io").toBool() ? MACHINE_SUPER_IO : 0);
    const auto         has      = [&](uint64_t flag) { return (flags & flag) != 0; };
    const bool         usb      = has(MACHINE_USB) || machine_has_bus(id, MACHINE_BUS_USB);
    const bool         ps2      = machine_has_bus(id, MACHINE_BUS_PS2);
    const bool         rear     = !at || machine_has_bus(id, MACHINE_BUS_MCA);
    const auto         box      = layout.outline.boundingRect();
    const double       unit     = 1. / layout.modelScale();
    const bool         vertical = layout.rear == "top" || layout.rear == "bottom";
    const bool         reverse  = layout.rear == "right" || layout.rear == "bottom";
    const double       length   = (vertical ? box.width() : box.height()) / unit;
    QVector<Component> headers;
    QSet<QString>      existing;
    for (const auto &c : layout.components) {
        if (c.type == Part::Port || c.type == Part::Header)
            existing.insert(c.kind);
    }
    auto header = [&](QString kind, QString label) {
        if (!existing.contains(kind))
            headers.append(component(Part::Header, kind, label, {}));
    };
    auto port = [&](QString kind, QString label, double preferred) {
        if (existing.contains(kind))
            return true;
        const auto size = connectorSize(kind);
        if (size.isEmpty())
            return false;
        const auto extent = std::min(length - 1., rear ? 165. : 74.);
        // Prefer the usual position, then search the aperture on both sides.
        // Survey outlines sometimes have a shallow step at the I/O edge.
        for (int step = 0; step < 330; ++step) {
            double along = preferred + (step % 2 ? -1 : 1) * ((step + 1) / 2);
            if (along < size.height() / 2 + 1 || along + size.height() / 2 > extent)
                continue;
            if (mirrored != reverse)
                along = length - along;
            const auto   across = reverse ? (vertical ? box.bottom() : box.right()) - size.width() * unit
                                          : (vertical ? box.top() : box.left());
            const double start  = along - size.height() / 2;
            QRectF       r      = vertical ? QRectF(box.left() + start * unit, across, size.height() * unit, size.width() * unit)
                                           : QRectF(across, box.top() + start * unit, size.width() * unit, size.height() * unit);
            const auto   inset  = (vertical ? QPointF(0, 1) : QPointF(1, 0)) * (reverse ? -unit : unit);
            int          depth  = 0;
            while (depth < 4 && !plan.clear(r)) {
                r.translate(inset);
                ++depth;
            }
            if (depth == 4)
                continue;
            plan.reserve(r, 1.3 * unit);
            auto part = component(Part::Port, kind, label, r);
            part.package.insert("template", true);
            part.rotation = vertical ? (reverse ? 270 : 90) : (reverse ? 180 : 0);
            layout.components.append(part);
            return true;
        }
        return false;
    };

    if (!existing.contains("port_din") && !existing.contains("port_ps2_pair") && !existing.contains("port_ps2")) {
        if (ps2 && rear)
            port("port_ps2_pair", tr("PS/2 keyboard and mouse"), 20);
        else if (rear && has(MACHINE_PS2_KBC))
            port("port_ps2", tr("PS/2 keyboard"), 20);
        else
            port("port_din", tr("Keyboard"), at ? 27 : 20);
    }
    if (ps2 && !rear)
        header("header_ps2", tr("PS/2 mouse"));
    if (rear && usb)
        port("port_usb", "USB", 37);
    if (rear && has(MACHINE_VIDEO))
        port("port_vga", "VGA", 101);
    if (rear && has(MACHINE_NIC_PRI))
        port("port_lan", tr("Network"), 135);
    if (rear && has(MACHINE_SOUND))
        port("port_audio", tr("Audio"), 153);
    const bool parallel = rear && has(MACHINE_LPT_PRI) && port("port_lpt", "LPT1", 74);
    const bool serial   = rear && has(MACHINE_UART_PRI) && port("port_com", "COM1", 119);
    for (int i = parallel ? 1 : 0; i < 3; ++i)
        if (has(MACHINE_LPT_PRI << i))
            header("header_lpt", "LPT" + QString::number(i + 1));
    for (int i = serial ? 1 : 0; i < 4; ++i)
        if (has(MACHINE_UART_PRI << i))
            header("header_com", "COM" + QString::number(i + 1));
    if (usb)
        header("header_usb", "USB");
    header("header_front_panel", tr("Front panel"));
    return headers;
}

static void
lowerHeaders(Layout &layout, Templates::Placement &plan,
             QVector<Component> headers, bool mirrored)
{
    using namespace Expansion::Templates;
    const auto   bounds   = layout.outline.boundingRect();
    const double unit     = 1. / layout.modelScale();
    const bool   reverse  = layout.rear == "right" || layout.rear == "bottom";
    const bool   vertical = layout.rear == "top" || layout.rear == "bottom";
    const bool   far      = reverse == mirrored;
    const auto   edge     = vertical ? (far ? bounds.right() : bounds.left()) : (far ? bounds.bottom() : bounds.top());
    const auto   end      = vertical ? (reverse ? bounds.top() : bounds.bottom()) : (reverse ? bounds.left() : bounds.right());
    // Keep the front-panel pins together at the front corner. Split into
    // adjacent banks when expansion slots or a cut-out interrupt the strip.
    double offset = 12;
    while (!headers.isEmpty()) {
        int    count = headers.size();
        double width = 0;
        QRectF bank;
        for (; count > 0; --count) {
            width = -3;
            for (int i = headers.size() - count; i < headers.size(); ++i)
                width += connectorSize(headers[i].kind).width() + 3;
            const auto along  = end + (reverse ? 1 : -1) * (offset + width / 2) * unit;
            const auto across = edge + (far ? -1 : 1) * 6 * unit;
            const auto target = vertical ? QPointF(across, along) : QPointF(along, across);
            auto       size   = QSizeF(width, 5.08) * unit;
            if (vertical)
                size.transpose();
            auto candidate = plan;
            bank           = candidate.take(size, target, false, unit);
            if (bank.isEmpty())
                continue;
            const double distance = qAbs((vertical ? bank.center().x() : bank.center().y()) - edge);
            if (count > 1 && distance > 20 * unit)
                continue;
            plan = std::move(candidate);
            break;
        }
        if (!count) {
            headers.removeLast();
            continue;
        }
        double x = reverse ? 0 : width;
        for (int i = 0; i < count; ++i) {
            auto         c    = headers.takeLast();
            const auto   size = connectorSize(c.kind);
            const double at   = x + (reverse ? 1 : -1) * size.width() / 2;
            auto         r    = QRectF(QPointF(), (vertical ? size.transposed() : size) * unit);
            r.moveCenter(vertical ? QPointF(bank.center().x(), bank.top() + at * unit)
                                  : QPointF(bank.left() + at * unit, bank.center().y()));
            c.footprint = QPolygonF(r);
            c.package.insert("template", true);
            layout.components.append(c);
            x += (reverse ? 1 : -1) * (size.width() + 3);
        }
        offset += width + 3;
    }
}

static void
boardHardware(Layout &layout, Templates::Placement &plan,
              int id, bool at, bool mirrored, const QJsonObject &hints,
              const QVector<Component> &lower,
              const QVector<Component> &observed = {})
{
    using namespace Expansion::Templates;

    const auto  &m        = machines[id];
    const auto   bounds   = layout.outline.boundingRect();
    const double unit     = 1. / layout.modelScale();
    const bool   sideways = layout.rear == "top" || layout.rear == "bottom";
    const bool   reverse  = layout.rear == "right" || layout.rear == "bottom";
    const double depth    = (sideways ? bounds.height() : bounds.width()) / unit;
    auto         point    = [&](double x, double y) {
        QPointF p = sideways ? QPointF(y, x) : QPointF(x, y);
        if (mirrored) {
            if (sideways)
                p.setX(bounds.width() / unit - p.x());
            else
                p.setY(bounds.height() / unit - p.y());
        }
        return reverse ? bounds.bottomRight() - p * unit : bounds.topLeft() + p * unit;
    };
    QVector<QRectF> cpus;
    QSet<QString>   existing;
    for (const auto &part : layout.components) {
        if (part.type == Part::Cpu)
            cpus.append(part.footprint.boundingRect());
        existing.insert(part.kind);
    }
    auto put = [&](QString kind, QString label, QRectF rect) {
        if (rect.isEmpty())
            return;
        auto c = component(Part::Header, kind, label, rect);
        c.package.insert("template", true);
        layout.components.append(c);
    };
    auto pin = [&](QString kind, QString label, QPointF target, bool vertical, double maxDistance) {
        auto size = connectorSize(kind) * unit;
        if (size.isEmpty() || existing.contains(kind))
            return false;
        if (vertical)
            size.transpose();
        auto       trial = plan;
        const auto rect  = trial.take(size, target, true, unit);
        if (rect.isEmpty() || QLineF(target, rect.center()).length() > maxDistance * unit)
            return false;
        plan = std::move(trial);
        put(kind, label, rect);
        return true;
    };
    const bool slot         = m.cpu.package & (CPU_PKG_SLOT1 | CPU_PKG_SLOT2);
    const auto family       = slot ? Supply::Cartridge : m.cpu.package & CPU_PKG_SOCKET370 ? Supply::Socket370
              : m.cpu.package & CPU_PKG_SOCKET8                                            ? Supply::Pro
              : m.cpu.package & CPU_PKG_SOCKET5_7                                          ? Supply::Socket7
              : m.cpu.package & (CPU_PKG_SOCKET3 | CPU_PKG_SOCKET3_PC330)                  ? Supply::Legacy
                                                                                           : Supply::Direct;
    const bool fans         = slot || (m.cpu.package & (CPU_PKG_SOCKET5_7 | CPU_PKG_SOCKET8 | CPU_PKG_SOCKET370));
    const auto vrm          = regulatorFor(family, m.cpu.min_voltage, m.cpu.max_voltage, at, QString::fromUtf8(m.internal_name));
    const bool hasRegulator = std::any_of(existing.cbegin(), existing.cend(), [](const auto &kind) {
        return kind.startsWith("vrm");
    });
    for (const auto &cpu : cpus) {
        if (!vrm.isEmpty() && !hasRegulator) {
            auto place = [&](const QString &kind) {
                const auto   size     = connectorSize(kind);
                const double distance = (6 + size.height() / 2) * unit;
                const double offset   = slot ? std::max(0., (std::max(cpu.width(), cpu.height()) - size.width() * unit) * .32) : 0.;
                const auto   centre   = cpu.center();
                const auto   top      = QPointF(centre.x() - offset, cpu.top() - distance);
                const auto   left     = QPointF(cpu.left() - distance, centre.y() - offset);
                const auto   bottom   = QPointF(centre.x() - offset, cpu.bottom() + distance);
                const auto   right    = QPointF(cpu.right() + distance, centre.y() - offset);
                const auto   label    = tr("Voltage regulator");
                const bool   vertical = slot ? cpu.height() > cpu.width() : sideways;
                const double reach    = slot ? 39. : 30.;
                auto         side     = [&] { return pin(kind, label, left, true, reach) || pin(kind, label, right, true, reach); };
                auto         end      = [&] { return pin(kind, label, top, false, reach) || pin(kind, label, bottom, false, reach); };
                return vertical ? side() || end() : end() || side();
            };
            if (!place(vrm) && vrm != "vrm_linear" && !(vrm == "vrm_slot_long" && place("vrm_slot")) && !(vrm != "vrm_single" && place("vrm_single")))
                place("vrm");
        }
        if (fans) {
            for (auto corner : { cpu.topRight(), cpu.topLeft(), cpu.bottomRight(), cpu.bottomLeft() })
                if (pin("header_cpu_fan", tr("CPU fan"), corner, false, 30))
                    break;
        }
    }

    QVector<Component> storage;
    auto               drive = [&](QString kind, QString label) {
        auto c = component(Part::Header, kind, label, {});
        c.package.insert("template", true);
        storage.append(c);
    };
    for (int i = 0; i < 4; ++i) {
        if (!machine_has_flags(id, MACHINE_IDE_PRI << i))
            continue;
        drive("header_ide", tr("IDE channel %1").arg(i));
        storage.last().package.insert("channel", i);
    }
    if (onboardFloppy(id, hints))
        drive("header_fdc", tr("Floppy disk controller"));
    if (onboardPciDevice(id, true, PCI_CARD_SCSI) < 0 && (machine_get_scsi_device(id) || machine_has_flags(id, MACHINE_SCSI))) {
        const auto   *scsi  = machine_get_scsi_device(id);
        const QString model = scsi ? QString::fromUtf8(scsi->internal_name) : QString();
        const bool    wide  = model.contains("875") || model.contains("895") || model.contains("7880");
        drive(wide ? "header_scsi68" : "header_scsi50", "SCSI");
    }
    if (!existing.contains("power_at") && !existing.contains("power_atx")) {
        bool legacy = at, vertical = !at;
        auto target = at ? point(58, 6.6) : point(depth - 16, 46);
        for (const auto &part : observed) {
            if (part.kind != "power_atx" && part.kind != "power_connector")
                continue;
            const auto r = part.footprint.boundingRect();
            target       = r.center();
            vertical     = r.height() > r.width();
            if (part.kind == "power_atx")
                legacy = false;
            break;
        }
        pin(legacy ? "power_at" : "power_atx", legacy ? tr("AT power") : tr("ATX power"),
            target, vertical != sideways, 80);
    }
    QVector<Component> panel;
    for (const auto &c : lower)
        if (c.kind == "header_front_panel")
            panel.append(c);
    lowerHeaders(layout, plan, panel, mirrored);
    placeStorage(layout, plan, storage, observed, mirrored, at);
    // Ribbon-cable breakouts belong by the rear DIN on AT boards. On
    // integrated ATX I/O, put auxiliary headers along the lower edge.
    const double height = (sideways ? bounds.width() : bounds.height()) / unit;
    double       offset = 0;
    for (const auto &c : lower) {
        if (c.kind == "header_front_panel")
            continue;
        const double length = connectorSize(c.kind).width();
        const auto   target = at ? point(7 + offset, 44) : point(depth - 56 - offset - length * .5, height - 9);
        pin(c.kind, c.label, target, at != sideways, depth + height);
        offset += at ? 7.62 : length + 3;
    }
    if (fans && !at)
        pin("header_case_fan", tr("Case fan"), point(32, 10), false, 25);
}

static double
chipsetSide(const ChipsetIcs &ics, const QString &kind, double estimate)
{
    return kind == "chipset_northbridge" && ics.northbridgeWidth > 0 ? ics.northbridgeWidth : estimate;
}

static void
fitBoardLayout(Layout &layout, int machine)
{
    using namespace Expansion::Templates;

    const auto         hints = boardHints(machine);
    const auto         id    = QString::fromUtf8(machines[machine].internal_name);
    const double       pitch = (id == "ibmpc" || id == "ibmpc82") ? 25.4 : 20.32;
    QVector<Component> anchors;
    auto              &parts = layout.components;
    parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const auto &c) {
                    if (c.kind != "header_ide" && c.kind != "header_fdc" && c.kind != "power_connector" && c.kind != "power_atx" && c.kind != "header_scsi50" && c.kind != "header_scsi68")
                        return false;
                    anchors.append(c);
                    return true;
                }),
                parts.end());

    const auto mm  = layout.modelScale();
    const auto ics = chipsetParts(machine);
    for (int i = 0; i < parts.size(); ++i) {
        auto &part = parts[i];
        if (part.type != Part::Chip || part.package.contains("span_mm"))
            continue;
        const auto form = part.package.value("form").toString().toLower();
        if (!part.kind.startsWith("chipset_") && part.kind != "onboard_scsi" && !(part.kind == "ic_chip" && (form.contains("qfp") || form == "bga" || form == "plcc") && !part.package.contains("long_side") && !part.package.contains("leads_per_side")))
            continue;
        const auto box  = part.footprint.boundingRect();
        const auto side = chipsetSide(ics, part.kind, std::min(box.width(), box.height()) * mm) / mm;
        if (side <= 0)
            continue;
        QRectF body(0, 0, side, side);
        body.moveCenter(box.center());
        if (!box.contains(body)) {
            auto other = layout;
            other.components.removeAt(i);
            Placement free(other);
            body = free.take(body.size(), body.center(), false, .4 / mm);
            if (body.isEmpty())
                continue;
        }
        part.footprint = QPolygonF(body);
        part.footprint.removeLast();
    }
    if (layout.riser) {
        auto card = std::make_shared<Layout>(*layout.riser);
        alignRails(*card, pitch);
        layout.riser = card;
    } else {
        alignRails(layout, pitch);
    }

    // Give the physical socket precedence over a rough photo estimate.
    // Move only overlapping parts, retaining each package's dimensions.
    for (int i = 0; i < parts.size(); ++i) {
        if (parts[i].type != Part::Battery && parts[i].kind != "ic_chip")
            continue;
        const auto box = parts[i].footprint.boundingRect();
        if (std::none_of(layout.connectors.begin(), layout.connectors.end(), [&](const Slot &slot) {
                return box.intersects(slot.footprint.boundingRect());
            }))
            continue;
        auto others = layout;
        others.components.removeAt(i);
        Placement  free(others);
        const auto fixed = free.take(box.size(), box.center(), false, .25 / mm);
        if (!fixed.isEmpty())
            parts[i].footprint.translate(fixed.center() - box.center());
    }
    // Round-off at a cropped edge can leave a partial DRAM socket just
    // outside the outline. Keep its measured size and bank order.
    const auto bounds = layout.outline.boundingRect();
    for (auto &part : parts) {
        if (part.kind != "ram_dip_socket")
            continue;
        const auto box = part.footprint.boundingRect();
        if (bounds.contains(box) || !bounds.adjusted(-.25, -.25, .25, .25).contains(box))
            continue;
        const QPointF delta(qMax(0., bounds.left() - box.left()) - qMax(0., box.right() - bounds.right()),
                            qMax(0., bounds.top() - box.top()) - qMax(0., box.bottom() - bounds.bottom()));
        const auto    moved = box.translated(delta);
        if (std::none_of(parts.cbegin(), parts.cend(), [&](const auto &other) {
                return &part != &other && other.footprint.boundingRect().intersects(moved);
            })
            && std::none_of(layout.connectors.cbegin(), layout.connectors.cend(), [&](const Slot &slot) {
                   return slot.footprint.boundingRect().intersects(moved);
               }))
            part.footprint.translate(delta);
    }
    Placement   plan(layout);
    const auto &m   = machines[machine];
    const auto  bus = [&](int flag) { return machine_has_bus(machine, flag) != 0; };
    const auto  p   = selectProfile(id, QString::fromUtf8(m.name), m.type,
                                    int(std::count_if(layout.host().connectors.cbegin(), layout.host().connectors.cend(),
                                                      [](const Slot &s) { return s.physical.bus == Bus::Pci; })),
                                    bus(MACHINE_BUS_AGP), bus(MACHINE_BUS_PS2), bus(MACHINE_BUS_VLB),
                                    bus(MACHINE_BUS_MCA), bus(MACHINE_BUS_EISA), bus(MACHINE_BUS_ISA16));
    const bool  at  = p.form == Form::XT || p.form == Form::AT || p.form == Form::BabyAT;
    plan.reserveBrackets(layout);
    const auto lower = rearPorts(layout, plan, machine, at, p.mirrored, hints);
    boardHardware(layout, plan, machine, at, p.mirrored, hints, lower, anchors);
}

Layout
schematicLayout(int machine)
{
    using namespace Expansion::Templates;

    const auto &m        = machines[machine];
    const int   type     = m.type;
    const auto  hints    = boardHints(machine);
    const auto  flags    = m.flags | (hints.value("super_io").toBool() ? MACHINE_SUPER_IO : 0);
    const auto  has      = [&](uint64_t flag) { return (flags & flag) != 0; };
    const auto  bus      = [&](int flag) { return machine_has_bus(machine, flag) != 0; };
    const int   pci      = machine_get_pci_slot_count(machine, 0);
    const int   inferred = bus(MACHINE_BUS_PCI) ? std::max(1, int(hints.value("pci").toArray().size())) : 0;
    const Buses buses { pci < 0 ? inferred : pci,
                        bus(MACHINE_BUS_AGP) && !has(MACHINE_AGP_INTERNAL), bus(MACHINE_BUS_ISA),
                        bus(MACHINE_BUS_ISA16), bus(MACHINE_BUS_VLB), bus(MACHINE_BUS_EISA),
                        bus(MACHINE_BUS_MCA), bus(MACHINE_BUS_MCA32) };
    const bool ps2 = bus(MACHINE_BUS_PS2);
    auto       p   = selectProfile(QString::fromUtf8(m.internal_name), QString::fromUtf8(m.name),
                                   type, buses.pci, buses.agp, ps2, buses.vlb, buses.mca, buses.eisa, buses.isa16);
    // A fixed secondary bus has its own topology and renderer.
    if (machine_get_pci_slot_count(machine, 1) > 0)
        p.riser = false;
    const bool   at      = p.form == Form::XT || p.form == Form::AT || p.form == Form::BabyAT;
    const bool   compact = p.depth <= 190 || p.width <= 205;
    const double d = p.depth, w = p.width;
    const auto   point = [&](double x, double y) { return QPointF(x, p.mirrored ? w - y : y); };
    Layout       result;
    result.metric        = true;
    result.rear          = "left";
    result.estimatedForm = p.name;
    result.outline       = QPolygonF(QRectF(0, 0, d, w));
    expansionRows(result, p, buses);
    Placement plan(result);
    auto      put = [&](Part category, QString kind, QString name, QRectF rect) {
        if (rect.isEmpty())
            return;
        auto c = component(category, kind, name, rect);
        c.package.insert("template", true);
        result.components.append(c);
    };
    for (const auto &pt : p.holes) {
        QRectF hole(QPointF(), connectorSize("mounting_hole"));
        hole.moveCenter(pt);
        if (plan.clear(hole)) {
            plan.reserve(hole);
            put(Part::Hole, "mounting_hole", tr("Mounting hole"), hole);
        }
    }
    if (result.riser) {
        const auto rect = plan.take({ 145, 10 }, point(108, p.form == Form::NLX ? 6 : w * .5));
        put(Part::Header, "riser_socket", tr("PCI / ISA riser"), rect);
    }

    plan.reserveBrackets(result);
    const auto lower = rearPorts(result, plan, machine, at, p.mirrored, hints);

    const bool   cartridge = type >= MACHINE_TYPE_SLOT1 && type <= MACHINE_TYPE_SLOT2;
    const bool   dip       = type <= MACHINE_TYPE_186;
    const double side      = type == MACHINE_TYPE_SOCKET8 ? 82 : type <= MACHINE_TYPE_386DX ? 42
                                                                                            : 65;
    const auto   cpuSize   = cartridge ? QSizeF(type == MACHINE_TYPE_SLOT1_370 ? 65 : 46,
                                            type == MACHINE_TYPE_SLOT1 ? 133 : 153)
            : dip ? QSizeF(20, 54)
                  : QSizeF(side, side);
    const auto   cpuTarget = point(p.mirrored ? 69 : at ? d * .65
                                                        : d * .37,
                                 cartridge ? 82 : at ? w * .29
                                                       : 68);
    auto keepout = plan.take(cpuSize, cpuTarget, false, 5);
    if (keepout.isEmpty())
        keepout = plan.take(cpuSize, cpuTarget, false, 1);
    auto cpu = keepout;
    if (cartridge && type != MACHINE_TYPE_SLOT1_370) {
        cpu.setWidth(10);
        cpu.translate(4, 0);
    }
    if (!cpu.isEmpty()) {
        put(Part::Cpu, "cpu_socket", tr("Processor"), cpu);
        result.components.last().package.insert("cpu_packages", int(m.cpu.package));
    }

    const bool    narrow    = type <= MACHINE_TYPE_386DX;
    const bool    simm      = !hints.contains("spd_mask") && (type <= MACHINE_TYPE_SOCKET7_3V || type == MACHINE_TYPE_SOCKET8);
    const QString memory    = dip ? "ram_dip_socket" : narrow ? "ram_simm30"
           : simm                                             ? "ram_simm72"
                                                              : "ram_dimm168";
    const double  pitch     = dip ? 9.5 : 8.5;
    const double  length    = dip ? 20 : narrow ? 92
            : simm                              ? 108
                                                : 137;
    const int     count     = simm ? 4 : hints.value("sdram").toInt(hints.value("edo").toInt(compact ? 2 : 4));
    const auto    ramTarget = point(d - (at ? 32 : 52), w * .36);
    int           stacks    = dip ? 9 : narrow ? 2
                                               : 1;
    auto          bank      = plan.take({ pitch * count, (length + 2) * stacks }, ramTarget, true);
    if (bank.isEmpty() && narrow && !dip) {
        stacks = 1;
        bank   = plan.take({ pitch * count, length + 2 }, ramTarget, true);
    }
    if (!bank.isEmpty()) {
        const bool horizontal = bank.width() > bank.height();
        for (int i = 0; i < stacks * count; ++i) {
            // Keep each column of nine DRAM chips together in bank order.
            const int column = dip ? i / stacks : i % count;
            const int row = dip ? i % stacks : i / count;
            QRectF r(column * pitch + .6, row * (length + 2) + 1, pitch - 1.2, length);
            if (horizontal)
                r = { r.y(), r.x(), r.height(), r.width() };
            result.components.append(component(Part::Memory, memory, dip ? tr("DRAM") : tr("System memory"),
                                               r.translated(bank.topLeft())));
        }
    }

    const auto ics  = chipsetParts(machine);
    auto       chip = [&](QString kind, QString name, QPointF target, QString form) {
        const double side = chipsetSide(ics, kind, 28);
        const auto   rect = plan.take({ side, side }, target);
        if (rect.isEmpty())
            return;
        auto c    = component(Part::Chip, kind, name, rect);
        c.package = {
            { "form", form }
        };
        result.components.append(c);
    };
    if (!ics.northbridge.isEmpty() && !ics.southbridge.isEmpty()) {
        chip("chipset_northbridge", ics.northbridge, point(d * .58, 117), "bga");
        chip("chipset_southbridge", ics.southbridge, point(d * .72, w * .69), "bga");
    } else if (!ics.family.isEmpty())
        chip("chipset_generic", ics.family, point(d * .53, w * .38), "pqfp");

    if (onboardPciDevice(machine, true, PCI_CARD_SCSI) < 0) {
        const auto *scsi = machine_get_scsi_device(machine);
        if (scsi) {
            const auto rect = plan.take({ 28, 28 }, point(d - 58, w - 59));
            if (!rect.isEmpty())
                result.components.append(scsiController(scsi, rect));
        }
    }
    boardHardware(result, plan, machine, at, p.mirrored, hints, lower);

    auto battery = [&](QString kind, QString label, QSizeF size) {
        put(Part::Battery, kind, label, plan.take(size, point(d * .72, w * .82)));
    };
    if (machines[machine].type >= MACHINE_TYPE_286) {
        switch (defaultBatteryStyleForMachine(machine)) {
            case BatteryStyle::VartaBlue:
                battery("battery_varta_blue", tr("Varta 3/60DK battery"), { 36, 17 });
                break;
            case BatteryStyle::VartaGreen:
                battery("battery_varta_green", tr("Varta 3/V80H battery"), { 36, 17 });
                break;
            case BatteryStyle::VartaMempac:
                battery("battery_varta_mempac", tr("Varta Mempac battery"), { 34, 17 });
                break;
            case BatteryStyle::DallasRtc:
                battery("battery_dallas", tr("Dallas DS12887 RTC"), { 40, 20 });
                break;
            case BatteryStyle::LithiumCylinder:
                battery("battery_lithium", tr("3.6V Lithium battery"), { 36, 17 });
                break;
            case BatteryStyle::ExternalPack:
                battery("battery_external", tr("External 6V battery pack"), { 34, 24 });
                break;
            case BatteryStyle::CoinCell:
            default:
                battery("coin_cell_holder", tr("CMOS battery"), { 22, 22 });
                break;
        }
    }
    return result;
}

bool
readBoardLayout(const QString &path, int id, Layout &parsed, QString &error)
{
    if (!readLayout(path, QString::fromUtf8(machine_get_internal_name_ex(id)), parsed, error))
        return false;
    fitBoardLayout(parsed, id);
    const int primary = machine_get_pci_slot_count(id, 0);
    if (primary < 0 && !parsed.riser)
        return true;
    if (parsed.riser && (primary < 0 || parsed.riser->components.isEmpty() || parsed.riser->components.first().kind != "pci_bridge")) {
        error = tr("This riser does not match the machine's PCI bridge.");
        return false;
    }
    const int secondary = machine_get_pci_slot_count(id, 1);
    int       count     = 0;
    for (const auto &slot : parsed.host().connectors) {
        const bool pci = slot.physical.bus == Bus::Pci;
        if (pci)
            ++count;
        // A complete riser or a board with both buses must preserve the
        // machine's physical PCI order. Keep primary-only layouts valid.
        const bool fixed = pci && count > primary;
        if ((fixed && slot.id != "fixed.pci." + QString::number(count - primary)) || (!fixed && slot.id.startsWith("fixed.pci."))) {
            error = tr("Invalid secondary PCI slot identifier.");
            return false;
        }
        if (slot.physical.bus == Bus::Agp && machine_has_flags(id, MACHINE_AGP_INTERNAL)) {
            error = tr("This machine uses AGP for onboard graphics and has no AGP slot.");
            return false;
        }
    }
    if (primary < 0 || (count != primary + secondary && (parsed.riser || count != primary))) {
        error = tr("This machine has %1 primary and %2 secondary PCI slots.").arg(primary).arg(secondary);
        return false;
    }
    return true;
}

} // namespace Expansion
