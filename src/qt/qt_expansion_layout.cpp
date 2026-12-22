/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_layout.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointF>

extern "C" {
#include <86box/device.h>
}

namespace Expansion {
static QString translate(const char *text)
{
    return QCoreApplication::translate("SettingsExpansion", text);
}

QString schematicCpuKind(const QString &machine, const QString &cpuId)
{
    // These OPTi 499 boards pair a 132-lead Blue Lightning with a separate
    // 486 upgrade position. Keep the PGA adapter on 386DX boards.
    // https://www.os2museum.com/wp/ibm-blue-lightning-worlds-fastest-386/
    if (machine=="cougar" || machine=="cobalt") {
        if (cpuId=="ibm486bl2" || cpuId=="ibm486bl3")
            return "cpu_qfp132";
        // The Cougar is a Socket 2 board even though the emulator shares
        // its upgrade CPU list with Socket 3. Cobalt uses the normal list.
        if (machine=="cougar")
            return "cpu_socket2";
    }
    // The SLC3 uses a 132-lead package in 16-bit mode, unlike SLC/SLC2.
    // https://www.ardent-tool.com/9556/
    if (machine=="rycleopardlx" && cpuId=="ibm486slc3")
        return "cpu_qfp132";
    return "cpu_socket";
}

static int signalMask(const QJsonArray &values)
{
    int mask = 0;
    for (const auto &value : values) {
        const double voltage = value.toDouble();
        if (voltage == 1.5)
            mask |= V15;
        if (voltage == 3.3)
            mask |= V33;
        if (voltage == 5.0)
            mask |= V50;
    }
    return mask;
}

static Physical slotPhysical(const QString &kind)
{
    if (kind == "isa_8")
        return {Bus::Isa, 8};
    if (kind == "isa_16")
        return {Bus::Isa, 16};
    if (kind == "isa")
        return {Bus::Isa, 8}; // The first section is all an unresolved ISA housing guarantees.
    if (kind == "isa_vlb" || kind == "eisa_vlb")
        return {Bus::Vlb, 32};
    if (kind == "eisa")
        return {Bus::Eisa, 32};
    if (kind == "mca" || kind.startsWith("mca_"))
        return {Bus::Mca, kind.startsWith("mca_32") ? 32 : 16};
    if (kind == "pci" || kind.startsWith("pci_")) {
        const bool wide = kind.startsWith("pci_64") || kind == "pci_x";
        const int voltage = kind.endsWith("_universal") ? V33 | V50 :
                            kind.endsWith("_5v") ? V50 : kind.endsWith("_3_3v") ? V33 : 0;
        return {Bus::Pci, wide ? 64 : 32, voltage};
    }
    if (kind == "agp" || kind.startsWith("agp_")) {
        const bool pro = kind.startsWith("agp_pro");
        const int voltage = kind.endsWith("_universal") ? V15 | V33 :
                            kind.endsWith("_3_3v") ? V33 : kind.endsWith("_1_5v") ? V15 : 0;
        return {Bus::Agp, 32, voltage, pro};
    }
    if (kind.startsWith("pcie_x"))
        return {Bus::Pcie, kind.mid(6).toInt()};
    if (kind == "amr")
        return {Bus::Amr};
    if (kind == "cnr")
        return {Bus::Cnr};
    if (kind == "acr")
        return {Bus::Acr};
    return {};
}

static QPolygonF polygon(const QJsonValue &value)
{
    QPolygonF result;
    for (const auto &entry : value.toArray()) {
        const auto point = entry.toArray();
        if (point.size() < 2 || !point.at(0).isDouble() || !point.at(1).isDouble())
            return {};
        const QPointF xy(point.at(0).toDouble(), point.at(1).toDouble());
        if (!std::isfinite(xy.x()) || !std::isfinite(xy.y()))
            return {};
        result.append(xy);
    }
    return result;
}

// Fit adjacent rows once, in board coordinates. Both painting and hit testing
// then use the same sockets, even while the preview moves or changes scale.
static void alignMemory(Layout &layout)
{
    struct Row { Component *part; QRectF rect; };
    const auto bounds = layout.outline.boundingRect();
    for (bool vertical : {false, true}) {
        QVector<Row> rows;
        for (auto &part : layout.components) {
            if (part.type != Part::Memory || part.kind == "ram_dip_socket" ||
                part.package.value("fixed_size").toBool())
                continue;
            auto r = part.footprint.boundingRect().intersected(bounds);
            if (r.isEmpty() || (r.height() > r.width()) != vertical)
                continue;
            if (vertical)
                r = QRectF(r.y(), r.x(), r.height(), r.width());
            rows.append({&part, r});
        }
        std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
            return a.rect.top() < b.rect.top();
        });
        for (int i = 0; i < rows.size(); ++i) {
            if (!rows[i].part)
                continue;
            const auto first = rows[i].rect;
            auto envelope = first;
            auto longest = first;
            QVector<Row> bank;
            for (int j = i; j < rows.size(); ++j) {
                auto &row = rows[j];
                const auto r = row.rect;
                // Keep separate columns and intentionally staggered banks independent.
                if (!row.part || std::abs(r.left()-first.left()) > .08*std::min(first.width(), r.width()))
                    continue;
                if (r.top()-envelope.bottom() > 1.25*std::max(first.height(), r.height()))
                    break;
                bank.append(row);
                row.part = nullptr;
                envelope |= r;
                if (r.width() > longest.width())
                    longest = r;
            }
            if (bank.size() < 2)
                continue;

            // Retain distinct SIMM/DIMM lengths and reserve a wider break at
            // each transition. Never grow the bank toward the CPU or PCI slots.
            QHash<QString, qreal> lengths;
            qreal units = bank.size();
            for (int k = 0; k < bank.size(); ++k) {
                const auto &kind = bank[k].part->kind;
                lengths[kind] = std::max(lengths.value(kind), bank[k].rect.width());
                if (k && kind != bank[k-1].part->kind)
                    units += .25;
            }
            const qreal pitch = envelope.height()/units;
            qreal y = envelope.top()+.11*pitch;
            for (int k = 0; k < bank.size(); ++k) {
                auto &part = *bank[k].part;
                if (k && part.kind != bank[k-1].part->kind)
                    y += .25*pitch;
                const qreal x = longest.left(), length = lengths.value(part.kind);
                part.footprint = QPolygonF(vertical ? QRectF(y,x,.78*pitch,length)
                                                    : QRectF(x,y,length,.78*pitch));
                y += pitch;
            }
        }
    }
}

static bool readBoard(const QJsonObject &json, Layout &result, QString &error);

bool readLayout(const QString &path, const QString &machine, Layout &result, QString &error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = translate("Could not open the expansion layout.");
        return false;
    }
    if (file.size() > 2 * 1024 * 1024) {
        error = translate("The expansion layout is too large.");
        return false;
    }
    const auto document = QJsonDocument::fromJson(file.readAll());
    const auto json = document.object();
    if (!document.isObject() || json.value("schema_version").toInt() != 3 ||
        !json.value("components").isArray()) {
        error = translate("This file is not an 86Box expansion layout.");
        return false;
    }
    if (json.value("machine_id").toString() != machine) {
        error = translate("This layout is for a different machine.");
        return false;
    }

    Layout parsed;
    if (!readBoard(json, parsed, error))
        return false;
    if (json.contains("riser")) {
        auto riser = std::make_shared<Layout>();
        if (!parsed.connectors.isEmpty() || !readBoard(json.value("riser").toObject(), *riser, error) ||
            riser->outline.size() < 3 || riser->connectors.isEmpty() ||
            std::none_of(parsed.components.cbegin(), parsed.components.cend(),
                         [](const Component &part) { return part.kind == "riser_socket"; })) {
            error = translate("Invalid expansion riser layout.");
            return false;
        }
        parsed.riser = riser;
    }
    result = parsed;
    return true;
}

// Earlier v3 layouts sometimes use a connector or package ID for the kind.
// Only machine-readable IDs take part in the conversion. A label is free text.
static QString componentKind(const QString &kind, const QString &model, QJsonObject &package)
{
    if (kind == "ide_40")
        return "header_ide";
    if (kind == "floppy_34")
        return "header_fdc";
    if (kind == "atx_20")
        return "power_atx";

    if ((kind == "chipset_heatsink" || model == "heatsink") && !package.contains("heatsink"))
        package.insert("heatsink", true);
    if (kind == "chipset_heatsink")
        return "chipset_northbridge";

    if (model.isEmpty() || (kind != "battery" && kind != "rtc_cmos" && kind != "ic_chip"))
        return kind;

    const QString id = model.toUpper();
    if (kind == "battery") {
        if (id == "CR2032")
            return "coin_cell_holder";
        if (id == "V80H")
            return "battery_varta_green";
        if (id == "60DK" || id == "V60R")
            return "battery_varta_blue";
    }
    if (id.startsWith("DS128") || id.startsWith("BQ328") || id.startsWith("ODIN")) {
        if (kind == "battery")
            return "battery_dallas";
        if (!package.contains("integrated_battery"))
            package.insert("integrated_battery", true);
        return "rtc_cmos";
    }
    if (kind == "ic_chip") {
        if (id == "MC146818")
            return "rtc_cmos";
        if (id == "M1541")
            return "chipset_northbridge";
        if (id == "M1543" || id == "M1543C")
            return "chipset_southbridge";
    }
    return kind;
}

static std::optional<Part> componentType(const QString &kind)
{
    if (kind.startsWith("port_"))
        return Part::Port;
    if (kind == "socket_pga" || kind == "fpu_pga68" || kind == "fpu_dip40" ||
        kind == "fpu_plcc44" || kind == "fpu_plcc68" || kind == "fpu_pga169" ||
        kind == "fpu_pga121" || kind == "fpu_pga142" || kind == "riser_socket" ||
        kind == "board_connector" || kind.startsWith("header_") ||
        kind == "power_at" || kind == "power_atx" || kind == "power_connector" || kind == "vrm")
        return Part::Header;
    if (kind == "ic_chip" || kind == "pci_bridge" || kind == "onboard_scsi" ||
        kind == "chipset_northbridge" || kind == "chipset_southbridge" ||
        kind == "chipset_generic" || kind == "rtc_cmos")
        return Part::Chip;
    if (kind.startsWith("cpu_") && kind != "cpu_fan" && kind != "cpu_cooler" && !kind.contains("heatsink"))
        return Part::Cpu;
    if (kind.startsWith("ram_"))
        return Part::Memory;
    if (kind == "coin_cell_holder" || kind == "battery" || kind.startsWith("battery_"))
        return Part::Battery;
    return std::nullopt;
}

static QPolygonF footprint(const QJsonObject &item, bool metric)
{
    if (!metric)
        return polygon(item.value("polygon_px"));

    auto shape = polygon(item.value("footprint_xyz_mm"));
    if (shape.size() < 3)
        shape = polygon(item.value("housing_projection_mm"));
    if (shape.size() < 3)
        shape = polygon(item.value("projection_xy_mm"));
    return shape;
}

// Preserve rotated rectangles. Irregular photo masks supply only the bounds.
static QPolygonF rectangularFootprint(QPolygonF shape)
{
    if (shape.size() == 5 && shape.first() == shape.last())
        shape.removeLast();
    bool rectangular = shape.size() == 4;
    for (int j = 0; rectangular && j < 4; ++j) {
        const auto a = shape[(j + 1) % 4] - shape[j];
        const auto b = shape[(j + 3) % 4] - shape[j];
        const double norm = std::hypot(a.x(), a.y()) * std::hypot(b.x(), b.y());
        rectangular = norm > 0 && std::abs(QPointF::dotProduct(a, b)) < .002 * norm;
    }
    if (rectangular)
        return shape;

    QPolygonF rectangle(shape.boundingRect());
    rectangle.removeLast();
    return rectangle;
}

// A measured package fixes the size of both the drawing and its hit rectangle.
// Keep the detected centre and use the same calibration as the rest of the board.
static QPolygonF packageFootprint(const QJsonObject &package, const QRectF &bounds, int rotation, double scale)
{
    const auto span = package.value("span_mm").toArray();
    const auto body = package.value("body_mm").toArray();
    if (span.size() != 2 || body.size() != 2 || scale <= 0)
        return {};

    for (int axis = 0; axis < 2; ++axis) {
        const double size = span.at(axis).toDouble();
        const double mould = body.at(axis).toDouble();
        if (size <= 0 || size > 100 || mould <= 0 || mould > size)
            return {};
    }
    QSizeF size(span.at(0).toDouble(), span.at(1).toDouble());
    const bool vertical = rotation < 0 ? bounds.height() > bounds.width() : rotation % 180 == 90;
    if (vertical)
        size.transpose();
    QRectF outline(QPointF(), size * scale);
    outline.moveCenter(bounds.center());
    return QPolygonF(outline);
}

static void addComponent(Layout &layout, const QJsonObject &item, const QString &kind, Part type,
                         QJsonObject package, QPolygonF shape)
{
    const int rotation = item.value("rotation").toInt(-1);
    if (type == Part::Chip && !package.value("span_mm").toArray().isEmpty()) {
        shape = packageFootprint(package, shape.boundingRect(), rotation, layout.metric ? 1.0 : layout.pixelsPerMm);
        if (shape.isEmpty())
            return;
    } else if (!layout.metric || kind == "ic_chip" || kind == "chipset_generic" ||
               kind == "chipset_northbridge" || kind == "chipset_southbridge") {
        shape = rectangularFootprint(shape);
    }

    if (type == Part::Port || kind.startsWith("header_") || kind.startsWith("power_") || kind == "vrm")
        package.insert("template", true);
    if (type == Part::Header && item.value("pga").isObject())
        package.insert("pga", item.value("pga"));
    if (type == Part::Cpu && item.contains("occupancy"))
        package.insert("occupancy", item.value("occupancy"));

    const QString label = item.value("label").toString(kind).replace('_', ' ');
    layout.components.append({type, kind, label, shape, item.value("model").toString(kind), package, rotation});
}

static Physical slotWithEvidence(const QJsonObject &item, const QString &kind)
{
    auto physical = slotPhysical(kind);
    const auto keys = item.value("slot_key_evidence").toObject().value("compatible_voltage_keys").toArray();
    if (!physical.voltages && keys.size() == 1) {
        const auto observed = slotPhysical(keys.first().toString());
        if (observed.bus == physical.bus && observed.width == physical.width && observed.pro == physical.pro)
            physical.voltages = observed.voltages;
    }
    const auto voltages = item.value("confirmed_signal_voltages");
    if (voltages.isArray() && (physical.bus == Bus::Pci || physical.bus == Bus::Agp)) {
        const int confirmed = signalMask(voltages.toArray());
        if (confirmed || physical.bus == Bus::Agp)
            physical.voltages = confirmed;
    }
    // Apply the conventional PCI default only after reading any key evidence.
    if (physical.bus == Bus::Pci && !physical.voltages && kind != "pci_x")
        physical.voltages = V50;
    return physical;
}

static bool addSlot(Layout &layout, const QJsonObject &item, const QString &kind,
                    QPolygonF shape, bool horizontal, QString &error)
{
    const auto physical = slotWithEvidence(item, kind);
    if (physical.bus == Bus::Unknown &&
        kind != "unknown_slot" && kind != "proprietary_riser" && kind != "asusconnect_ls99")
        return true;

    const auto grid = item.value("slot_grid").toObject();
    if (layout.metric) {
        const auto normalized = polygon(grid.value("normalized_polygon_mm"));
        if (normalized.size() == 4 && !normalized.boundingRect().isEmpty())
            shape = normalized;
    }
    if (shape.size() != 4)
        return true;
    const auto center = shape.boundingRect().center();
    QString id = item.value("id").toString();
    if (id.isEmpty())
        id = QString("%1-%2-%3").arg(kind).arg(center.x(), 0, 'f', 1).arg(center.y(), 0, 'f', 1);
    for (const auto &slot : std::as_const(layout.connectors)) {
        if (slot.id == id) {
            error = translate("This expansion layout contains duplicate slot identifiers.");
            return false;
        }
    }

    const QString bay = item.value("shared_bay").toVariant().toString();
    const double transverse = grid.value("center_mm").toDouble(horizontal ? center.y() : center.x());
    layout.connectors.append({id, kind, bay, shape, physical, transverse});
    return true;
}

// Keep only fully visible ICs. Fitting a chip by clipping or shifting
// its body changes the package and can obscure an interactive connector.
static void removeObscuredChips(Layout &layout)
{
    const auto bounds = layout.outline.boundingRect();
    QVector<QRectF> occupied;
    for (const auto &slot : std::as_const(layout.connectors))
        occupied.append(slot.footprint.boundingRect());
    for (const auto &part : std::as_const(layout.components)) {
        if (part.kind != "ic_chip")
            occupied.append(part.footprint.boundingRect());
    }
    auto &parts = layout.components;
    parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const Component &part) {
        if (part.kind != "ic_chip")
            return false;
        const QRectF box = part.footprint.boundingRect();
        if (!bounds.isEmpty() && (!bounds.contains(box) || !layout.outline.containsPoint(box.center(), Qt::OddEvenFill)))
            return true;
        for (const auto &other : std::as_const(occupied)) {
            if (other.intersects(box))
                return true;
        }
        occupied.append(box);
        return false;
    }), parts.end());
}

static bool readBoard(const QJsonObject &json, Layout &result, QString &error)
{
    Layout parsed;
    const auto board = json.value("board").toObject();
    parsed.outline = polygon(board.value("outline_xyz_mm"));
    if (parsed.outline.size() < 3)
        parsed.outline = polygon(board.value("outline_xy_mm"));
    // When metric board data is absent, keep both the board and footprints in
    // the photo's coordinate system. Never mix the metric and pixel planes.
    const bool metric = parsed.outline.size() >= 3;
    parsed.metric = metric;
    parsed.pixelsPerMm = board.value("pixels_per_mm").toDouble();
    parsed.pcbColour = board.value("pcb_colour").toString();
    parsed.rear = json.value("rear").toString();
    if (!metric)
        parsed.outline = polygon(board.value("outline_px"));
    const bool horizontal = json.value("expansion_grid").toObject().value("axis").toString() != "x" &&
        json.value("rectification").toObject().value("expansion_axis_preference").toString() != "vertical";
    for (bool onboard : {false, true}) {
        const auto entries = json.value(onboard ? "onboard_features" : "components").toArray();
        for (const auto &entry : entries) {
            const auto item = entry.toObject();
            const auto shape = footprint(item, metric);
            if (shape.size() < 3 || shape.boundingRect().isEmpty())
                continue;
            auto package = item.value("package").toObject();
            const auto kind = componentKind(item.value("kind").toString(), item.value("model").toString(), package);
            if (const auto type = componentType(kind))
                addComponent(parsed, item, kind, *type, package, shape);
            else if (!onboard && !addSlot(parsed, item, kind, shape, horizontal, error))
                return false;
        }
    }
    const auto profiles = json.value("expansion_cards").toObject();
    for (auto it = profiles.constBegin(); it != profiles.constEnd(); ++it)
        parsed.cardProfiles.insert(it.key(), it.value().toObject());
    std::stable_sort(parsed.connectors.begin(), parsed.connectors.end(), [](const Slot &a, const Slot &b) {
        return a.transverse < b.transverse;
    });
    alignMemory(parsed);
    removeObscuredChips(parsed);
    result = parsed;
    return true;
}

Physical cardPhysical(const QString &id, unsigned int flags, const QJsonObject &profile)
{
    if (flags & DEVICE_ONBOARD)
        return {};
    Physical card;
    if (flags & DEVICE_AGP)
        card = {Bus::Agp, 32};
    else if (flags & DEVICE_PCI)
        card = {Bus::Pci};
    else if (flags & DEVICE_VLB)
        card = {Bus::Vlb, 32};
    else if (flags & DEVICE_EISA)
        card = {Bus::Eisa, 32};
    else if (flags & (DEVICE_MCA | DEVICE_MCA32))
        card = {Bus::Mca, (flags & DEVICE_MCA32) ? 32 : 16};
    else if (flags & (DEVICE_ISA | DEVICE_ISA16))
        card = {Bus::Isa, (flags & DEVICE_ISA16) ? 16 : 8};

    if (id == "ne2kpnp" && card.bus == Bus::Isa) // RTL8019AS detects 8-bit ISA.
        card.narrower = true;
    if (id == "pcnetpci" && card.bus == Bus::Pci) // Am79C970A, ISA-independent PCI32.
        card = {Bus::Pci, 32, V33 | V50};
    if (card.bus == Bus::Agp && (id == "voodoo3_1k_agp" || id == "voodoo3_2k_agp" ||
                                id == "voodoo3_3k_agp" || id == "voodoo3_3500_agp"))
        card.voltages = V33;

    if (card.bus == Bus::Isa)
        card.narrower = card.narrower || profile.value("isa_8bit_mode").toBool();
    if (card.bus == Bus::Pci && profile.contains("width")) {
        const int width = profile.value("width").toInt();
        card.width = width == 32 || width == 64 ? width : 0;
        card.narrower = profile.value("fits_32bit").toBool();
    }
    if (card.bus == Bus::Pci || card.bus == Bus::Agp) {
        if (profile.contains("signal_voltages"))
            card.voltages = signalMask(profile.value("signal_voltages").toArray());
        card.pro = card.bus == Bus::Agp && profile.value("requires_pro").toBool();
    }
    return card;
}

bool fits(const Physical &card, const Physical &slot)
{
    if (card.bus == Bus::Unknown || slot.bus == Bus::Unknown)
        return false;
    if (card.bus == Bus::Isa)
        return (slot.bus == Bus::Isa || slot.bus == Bus::Vlb || slot.bus == Bus::Eisa) &&
            (card.width <= slot.width || (slot.width == 8 && card.narrower));
    if (card.bus != slot.bus)
        return false;
    if (card.bus == Bus::Pci || card.bus == Bus::Agp) {
        const int valid = card.bus == Bus::Pci ? (V33 | V50) : (V15 | V33);
        const int socketKeys = slot.voltages & valid;
        const int cardKeys = card.voltages & valid;
        const bool keyed = socketKeys ? (socketKeys & cardKeys) != 0 : cardKeys == valid;
        return keyed && (!card.pro || slot.pro) && card.width > 0 &&
            (card.width <= slot.width || (card.bus == Bus::Pci && slot.width == 32 && card.narrower));
    }
    if (card.bus == Bus::Mca)
        return card.width <= slot.width;
    return card.bus == Bus::Vlb || card.bus == Bus::Eisa;
}

QString slotName(const Slot &slot)
{
    const auto &type = slot.physical;
    switch (type.bus) {
        case Bus::Isa:
            if (slot.kind == "isa")
                return translate("ISA");
            return type.width == 8 ? translate("8-bit ISA") : translate("16-bit ISA");
        case Bus::Eisa:
            return translate("EISA");
        case Bus::Vlb:
            return slot.kind == "eisa_vlb" ? translate("EISA + VLB") : translate("ISA + VLB");
        case Bus::Mca:
            return type.width == 32 ? translate("32-bit MCA") : translate("16-bit MCA");
        case Bus::Pci: {
            const QString name = slot.kind == "pci_x" ? translate("PCI-X") :
                (type.width == 64 ? translate("64-bit PCI") : translate("32-bit PCI"));
            if (type.voltages == V33 || type.voltages == V50)
                return translate("%1 (%2 V)").arg(name, type.voltages == V33 ? "3.3" : "5");
            return name;
        }
        case Bus::Agp: {
            const QString name = type.pro ? translate("AGP Pro") : translate("AGP");
            if (type.voltages == (V15 | V33))
                return translate("Universal %1").arg(name);
            if (type.voltages == V15 || type.voltages == V33)
                return translate("%1 (%2 V)").arg(name, type.voltages == V15 ? "1.5" : "3.3");
            return name;
        }
        case Bus::Pcie:
            return translate("PCI Express ×%1").arg(type.width);
        case Bus::Amr:
            return translate("AMR");
        case Bus::Cnr:
            return translate("CNR");
        case Bus::Acr:
            return translate("ACR");
        case Bus::Unknown:
            return slot.kind == "asusconnect_ls99" ? translate("ASUSCONNECT") : translate("Unknown slot");
    }
    return {};
}
}
