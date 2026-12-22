/*
 * 86Box    Memory population for the Expansion preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "qt_expansion_layout.hpp"
#include <algorithm>
#include <functional>
#include <86box/spd_population.h>
extern "C" {
#include "cpu_table.h"
}

namespace Expansion {
namespace Memory {
struct Population {
    QVector<int> capacityKiB; // Indexed by component. For DIP arrays this is the bank capacity.
    QVector<int> physicalOrder;
    QVector<int> socket;
    QVector<int> bank;
    bool custom = false;
    int fitted = 0;
    int totalKiB = 0;
};

// Use the selected CPU's external interface. A Pentium OverDrive in a
// 486 socket still has a 32-bit board bus. Parity bits carry no data.
inline int busWidth(unsigned package)
{
    if (package & (CPU_PKG_8088 | CPU_PKG_8088_EUROPC | CPU_PKG_8088_VTECH | CPU_PKG_80C88 | CPU_PKG_188))
        return 8;
    if (package & (CPU_PKG_8086 | CPU_PKG_8086_MAZOVIA | CPU_PKG_8086_VTECH | CPU_PKG_186 |
                   CPU_PKG_286 | CPU_PKG_386SX | CPU_PKG_386EX | CPU_PKG_386SLC_IBM |
                   CPU_PKG_486SLC | CPU_PKG_486SLC_IBM | CPU_PKG_M6117))
        return 16;
    if (package & (CPU_PKG_SOCKET4 | CPU_PKG_SOCKET5_7 | CPU_PKG_SOCKET8 |
                   CPU_PKG_SLOT1 | CPU_PKG_SLOT2 | CPU_PKG_SOCKET370 | CPU_PKG_GXM))
        return 64;
    return 32;
}

// DIMM limits from the boards' spd_register calls. A photograph may
// contain more candidate rows than the controller can actually address.
struct DimmLimits {
    int count, maxMiB;
};

inline DimmLimits dimmLimits(const QString &machine, int count, int maxKiB)
{
    if (machine == "m5ata") return {2, 64};
    if (machine == "ficva503p") return {2, 256};
    if (machine == "tx97" || machine == "optiplexgn") return {2, 128};
    if (machine == "ax6bc" || machine == "se440bx2") return {3, 256};
    if (machine == "ms5169") return {3, 512};
    if (machine == "686bx" || machine == "cubx") return {4, 256};
    if (machine == "p3v4x" || machine == "cuv4xls") return {4, 1024};
    return {count, std::clamp(maxKiB / 1024, 8, 1024)};
}

struct Group {
    QVector<int> indices;
    int width;
    int perBank;
    int maximum;
    int mask;
    QByteArray prefix;
    int minimum;
    QByteArray combo;

    int count() const { return std::min(int(indices.size()) / perBank, SPD_MAX_SLOTS); }

    bool valid(int kib) const {
        if (!kib) return true;
        if (kib < 0 || kib > maximum) return false;
        if (width == 64) return spd_valid_dimm(kib, maximum / 1024, mask != 0);
        if (!combo.isEmpty() && !spd_combo_simm(combo.constData(), kib*perBank)) return false;
        if (width == 8) return kib == 256 || kib == 1024 || kib == 4096 || kib == 16384;
        return kib >= 1024 && !(kib & (kib-1));
    }

    QVector<int> choices() const {
        QVector<int> result;
        for (int kib = 256; kib <= maximum; kib *= 2) {
            if (valid(kib)) result.append(kib);
            if (mask)
                for (int rank = 8192; rank < kib; rank *= 2)
                    if (valid(kib + rank)) result.append(kib + rank);
        }
        return result;
    }

    // Module capacity in KiB per bank. A 72-pin pair on a Pentium
    // shares one bank, so this value is half that bank's capacity.
    QVector<int> automatic(int total) const {
        QVector<int> result(count(), 0);
        if (!count() || total <= 0) return {};
        if (width == 64) {
            if (total % 1024 || total < 8192) return {};
            uint16_t rows[SPD_MAX_SLOTS];
            spd_populate(rows, count(), total / 1024, minimum, maximum / 1024, 1);
            for (int i = 0; i < count(); ++i) {
                result[i] = rows[i] * 1024;
                total -= result[i];
            }
        } else {
            auto sizes = choices();
            int filled = 0;
            while (!sizes.isEmpty() && total > 0) {
                const int size = sizes.takeLast();
                while (total >= size * perBank && filled < count()) {
                    result[filled++] = size;
                    total -= size * perBank;
                }
            }
        }
        if (total) return {};
        return result;
    }

    QVector<int> decode(const QByteArray &key, int total) const {
        spd_banks_t saved;
        if (!spd_parse_banks(&saved, key.constData(), total) || saved.width != width ||
            saved.count > count()) return {};
        QVector<int> result(count(), 0);
        for (int i = 0; i < saved.count; ++i) {
            if (saved.kib[i] % perBank) return {};
            result[i] = saved.kib[i] / perBank;
            if (!valid(result[i])) return {};
        }
        return result;
    }
};

inline QVector<Group> groups(const Layout &layout, const QString &machine, unsigned package,
                             int maxKiB, const QJsonObject &hints)
{
    QVector<int> dimm, simm72, simm30;
    for (int i = 0; i < layout.components.size(); ++i) {
        const auto &part = layout.components[i];
        if (part.type != Part::Memory) continue;
        if (part.kind.startsWith("ram_dimm")) dimm.append(i);
        else if (part.kind == "ram_simm72") simm72.append(i);
        else if (part.kind == "ram_simm30") simm30.append(i);
    }

    const auto limits = dimmLimits(machine, dimm.size(), maxKiB);
    const int mask = hints.value("spd_mask").toInt();
    const int maxDimm = hints.value("spd_max_mb").toInt(limits.maxMiB);
    const int count = hints.value("sdram").toInt(hints.value("edo").toInt(limits.count));
    QVector<Group> result;
    auto add = [&](QVector<int> &rows, int width, int maxSize, int n, const QByteArray &prefix) {
        const int group = std::max(1, busWidth(package) / width);
        if (rows.size() < group || n < group) return;
        // A detector may enumerate sockets in arbitrary order. Group by
        // physical position, keeping adjacent SIMMs in the same bank.
        const auto first = layout.components[rows.first()].footprint.boundingRect();
        const bool vertical = first.height() > first.width();
        std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) {
            const auto x = layout.components[a].footprint.boundingRect().center();
            const auto y = layout.components[b].footprint.boundingRect().center();
            return vertical ? x.x() < y.x() : x.y() < y.y();
        });
        QByteArray combo;
        if (mask && width != 64) {
            combo = machine.toUtf8();
            if (width != 32 || group != 2 || !spd_combo_simm(combo.constData(),0)) return;
            n = std::min(n,4);
        }
        result.append(Group{rows.mid(0,n), width, group, std::min(maxSize, maxKiB/group),
                            width == 64 ? mask : 0, prefix,
                            hints.contains("edo") ? SPD_MIN_SIZE_EDO : SPD_MIN_SIZE_SDRAM, combo});
    };
    add(dimm, 64, maxDimm * 1024, count, "dimm:");
    add(simm72, 32, 128*1024, simm72.size(), "simm72:");
    add(simm30, 8, 16*1024, simm30.size(), "simm30:");
    return result;
}

inline Population populate(const Layout &layout, const QString &machine, unsigned package,
                           int ramKiB, int maxKiB, const QJsonObject &hints = {},
                           const QByteArray &custom = {})
{
    Population result;
    result.capacityKiB.fill(0, layout.components.size());
    result.bank.fill(0, layout.components.size());
    result.socket.fill(0, layout.components.size());
    // The original PC also has 16 KiB soldered outside its three socketed banks.
    // DIP layouts enumerate chips in bank order, including parity. Number even
    // unpopulated banks so the tree and board view use the same grouping.
    const int chips = machine == "ibmat" || busWidth(package) == 16 ? 18 : 9;
    QVector<int> dip;
    for (int i = 0; i < layout.components.size(); ++i) {
        if (layout.components[i].kind == "ram_dip_socket") {
            result.bank[i] = dip.size() / chips + 1;
            dip.append(i);
        }
    }
    const auto families = groups(layout, machine, package, maxKiB, hints);
    // SIMM and DIMM banks on a combination board can be electrically
    // shared. Only populate one family at a time.
    for (const auto &g : families)
        for (int i = 0; i < g.count() * g.perBank; ++i) {
            result.physicalOrder.append(g.indices[i]);
            result.bank[g.indices[i]] = i / g.perBank + 1;
            result.socket[g.indices[i]] = i + 1;
        }
    for (int pass = custom.isEmpty() ? 1 : 0; pass <= 1; ++pass) {
        for (const auto &g : families) {
            const auto sizes = pass ? g.automatic(ramKiB) : g.decode(custom, ramKiB);
            if (sizes.isEmpty()) continue;
            for (int i = 0; i < sizes.size(); ++i) {
                if (!sizes[i]) continue;
                for (int j = 0; j < g.perBank; ++j)
                    result.capacityKiB[g.indices[i*g.perBank+j]] = sizes[i];
                result.fitted += g.perBank;
                result.totalKiB += sizes[i] * g.perBank;
            }
            result.custom = !pass;
            return result;
        }
    }
    if (!dip.isEmpty() && machine == "ibmpc")
        result.totalKiB = std::min(16, ramKiB);
    for (int i = 0; i + chips <= dip.size(); i += chips) {
        const int size = machine == "ibmpc" ? 16 :
                         machine == "ibmat" || (machine == "ibmxt86" && i < 18) ? 256 : 64;
        if (result.totalKiB + size > ramKiB)
            break;
        for (int j = 0; j < chips; ++j)
            result.capacityKiB[dip[i + j]] = size;
        result.fitted += chips;
        result.totalKiB += size;
    }
    return result;
}
} // namespace Memory
} // namespace Expansion
