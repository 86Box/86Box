/*
 * 86Box    Memory population for the Expansion preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "qt_expansion_layout.hpp"
#include <algorithm>
#include <functional>
extern "C" {
#include "cpu_table.h"
}

namespace Expansion {
namespace Memory {
struct Population {
    QVector<int> capacityKiB; // Indexed by component. For DIP arrays this is the bank capacity.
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

// Whole banks only. Use the same descending power-of-two allocation as
// spd_populate, splitting large SDRAM modules into vacant sockets.
inline QVector<int> banks(int total, int count, int minimum, int maximum, bool split)
{
    QVector<int> sizes;
    if (total <= 0 || count <= 0 || total % minimum) return sizes;
    for (int size = maximum; size >= minimum; size /= 2) {
        while (total >= size && sizes.size() < count) {
            sizes.append(size);
            total -= size;
        }
    }
    if (total) return {};
    while (split && sizes.size() < count && sizes.first() > minimum * 2) {
        const int half = sizes.first()/2;
        sizes.first() = half;
        sizes.append(half);
        std::sort(sizes.begin(), sizes.end(), std::greater<int>());
    }
    return sizes;
}

inline Population populate(const Layout &layout, const QString &machine, unsigned package,
                           int ramKiB, int maxKiB)
{
    Population result;
    result.capacityKiB.fill(0, layout.components.size());
    QVector<int> dimm, simm72, simm30, dip;
    for (int i = 0; i < layout.components.size(); ++i) {
        const auto &part = layout.components[i];
        if (part.type != Part::Memory) continue;
        if (part.kind.startsWith("ram_dimm")) dimm.append(i);
        else if (part.kind == "ram_simm72") simm72.append(i);
        else if (part.kind == "ram_simm30") simm30.append(i);
        else if (part.kind == "ram_dip_socket") dip.append(i);
    }

    // Detector output order need not match physical order. Keep a pair
    // together even when the JSON lists the sockets in random order.
    auto fit = [&](QVector<int> &rows, int width, int minimum, int maximum, int count) {
        const int group = std::max(1, busWidth(package) / width);
        const auto sizes = banks(ramKiB, std::min(int(rows.size()), count) / group,
                                 minimum * group, maximum * group, width == 64);
        if (sizes.isEmpty()) return false;
        const auto first = layout.components[rows.first()].footprint.boundingRect();
        const bool vertical = first.height() > first.width();
        std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) {
            const auto x = layout.components[a].footprint.boundingRect().center();
            const auto y = layout.components[b].footprint.boundingRect().center();
            return vertical ? x.x() < y.x() : x.y() < y.y();
        });
        for (int size : sizes) {
            for (int i = 0; i < group; ++i)
                result.capacityKiB[rows[result.fitted++]] = size / group;
            result.totalKiB += size;
        }
        return true;
    };

    // Alternative SIMM and DIMM banks may be electrically shared. Never
    // combine them solely to make a requested size fit.
    const auto limits = dimmLimits(machine, dimm.size(), maxKiB);
    int maxDimm = 8192;
    while (maxDimm <= limits.maxMiB * 512) maxDimm *= 2;
    if (fit(dimm, 64, 8192, maxDimm, limits.count) ||
        fit(simm72, 32, 1024, 128*1024, simm72.size()) ||
        fit(simm30, 8, 256, 16*1024, simm30.size()))
        return result;

    // IBM layouts list parity chips in bank order. The original PC's
    // first 16 KiB are soldered, outside the three socketed rows.
    if (!dip.isEmpty()) {
        const int chips = machine == "ibmat" || busWidth(package) == 16 ? 18 : 9;
        if (machine == "ibmpc") result.totalKiB = std::min(16, ramKiB);
        for (int i = 0; i+chips <= dip.size(); i += chips) {
            const int size = machine == "ibmpc" ? 16 :
                             machine == "ibmat" || (machine == "ibmxt86" && i < 18) ? 256 : 64;
            if (result.totalKiB + size > ramKiB) break;
            for (int j = 0; j < chips; ++j)
                result.capacityKiB[dip[result.fitted++]] = size;
            result.totalKiB += size;
        }
    }
    return result;
}
} // namespace Memory
} // namespace Expansion
