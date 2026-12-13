/*
 * 86Box    Physical expansion layout checks.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_layout.hpp"

#include <QDir>
#include <QResource>
#include <QSet>
#include <QTemporaryFile>
extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include "../../src/cpu/cpu_table.h"
}
#include "qt_cpu_art.hpp"
#include "qt_slot_art.hpp"
#include <QDebug>
#include <algorithm>

using namespace Expansion;

static bool
checkArt()
{
    using namespace ProcessorArt;
    Catalog catalog;
    if (catalog.resolve("cpu_pga68", CPU_PKG_286, "286", "clcc68_lid").style != Clcc ||
        Early::pgaContacts(68).size() != 68 || Early::pgaContacts(132).size() != 132)
        return false;

    const auto &pro = catalog.resolve("socket8", CPU_PKG_SOCKET8, "pentiumpro");
    const auto pins = contactField(pro);
    QSet<int> occupied;
    QHash<int,int> rows;
    for (auto pt : pins) {
        const int row = qRound(pt.y() / 1.27) + 25;
        const int col = qRound(pt.x() / 1.27) + 24;
        if (row < 0 || row > 50 || col < 1 || col > 47 || (row + col) % 2 != 1)
            return false;
        occupied.insert(row * 48 + col);
        ++rows[row];
    }
    if (occupied.size() != 387 || pins.size() != 387 || rows.size() != 34 || rows.value(1) != 15)
        return false;
    for (int row = 0; row <= 50; row += 2)
        if (rows.value(row) != ((row <= 2 || row >= 48) ? 24 : 10))
            return false;
    for (int row : {5, 9, 13, 17, 21, 25, 29})
        if (rows.value(row) != 8)
            return false;

    for (int count : {242, 330}) {
        const auto &m = catalog.resolve(count == 242 ? "slot1" : "slot2", 0, {});
        int contacts = 0;
        QVector<double> keys;
        m.edge.visit(m.h, [&](double, int n) { contacts += n; }, [&](double x) { keys.append(x); });
        if (contacts * 2 != count || keys.size() != (count == 242 ? 1 : 2))
            return false;
        if (count == 242 && (m.edge.banks.first() != 73 || qAbs(keys.first() - m.h / 2 - 12.5) > .01))
            return false;
    }
    // A missing profile would paint both key positions identically.
    SlotArt art;
    auto render = [&](int voltage) {
        QImage image(400, 32, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        art.draw(p, image.rect(), {Bus::Pci, 32, voltage}, {});
        p.end();
        return image;
    };
    return render(V33) != render(V50);
}

static bool
checkPciDefaults()
{
    QTemporaryFile file;
    if (!file.open())
        return false;
    const QByteArray json = R"({"schema_version":3,"machine_id":"test","components":[
        {"kind":"pci","polygon_px":[[0,0],[86,0],[86,9],[0,9]]},
        {"kind":"pci","polygon_px":[[0,20],[86,20],[86,29],[0,29]],
         "slot_key_evidence":{"compatible_voltage_keys":["pci_3_3v"]}},
        {"kind":"pci","polygon_px":[[0,40],[86,40],[86,49],[0,49]],
         "confirmed_signal_voltages":[3.3,5]},
        {"kind":"pci_3_3v","polygon_px":[[0,60],[86,60],[86,69],[0,69]]},
        {"kind":"pci_x","polygon_px":[[0,80],[130,80],[130,89],[0,89]]}
    ]})";
    if (file.write(json) != json.size())
        return false;
    file.close();
    Layout board;
    QString error;
    if (!readLayout(file.fileName(), "test", board, error) || board.connectors.size() != 5)
        return false;
    const auto &pci = board.connectors.first().physical;
    return pci.voltages == V50 && fits({Bus::Pci,32,V50}, pci) &&
           fits({Bus::Pci,32,V33 | V50}, pci) && !fits({Bus::Pci,32,V33}, pci) &&
           board.connectors[1].physical.voltages == V33 &&
           board.connectors[2].physical.voltages == (V33 | V50) &&
           board.connectors[3].physical.voltages == V33 &&
           board.connectors[4].physical.voltages == 0;
}

static bool
checkBoard(const QDir &directory, const QString &name)
{
    Layout board;
    QString error;
    if (!readLayout(directory.filePath(name + ".json"), name, board, error)) {
        qWarning() << error;
        return false;
    }
    if (board.connectors.isEmpty() || board.outline.isEmpty())
        return false;

    QVector<QRectF> bank;
    for (const auto &part : board.components) {
        if (part.type != Part::Memory || part.kind == "ram_dip_socket")
            continue;
        const auto rect = part.footprint.boundingRect();
        for (const auto &other : bank)
            if (rect.intersects(other))
                return false;
        bank.append(rect);
    }
    if (name == "m5ata") {
        if (bank.size() != 6 || board.connectors.size() != 7)
            return false;
        std::sort(bank.begin(), bank.end(), [](const auto &a, const auto &b) { return a.top() < b.top(); });
        for (int j = 0; j < bank.size(); ++j) {
            if (bank[j].left() != bank[0].left() || bank[j].width() != bank[j < 4 ? 0 : 4].width())
                return false;
            if (j > 0) {
                const qreal gap = bank[j].top() - bank[j - 1].bottom();
                if (gap < bank[j].height() * (j == 4 ? .55 : .25))
                    return false;
            }
        }
        return bank[4].width() > bank[0].width();
    }
    if (name == "5ax") {
        for (const auto &r : bank)
            if (r.top() != bank.first().top() || r.height() != bank.first().height())
                return false;
        return bank.size() == 3;
    }
    if (name == "asus386") {
        const auto split = board.outline.boundingRect().center().x();
        const auto left = std::count_if(bank.begin(), bank.end(), [split](const QRectF &r) {
            return r.left() < split;
        });
        return bank.size() == 8 && left == 4;
    }
    return true;
}

int
main(int argc, char **argv)
{
    if (argc != 3)
        return 1;
    if (!checkPciDefaults()) {
        qWarning() << "Incorrect PCI voltage default or override";
        return 1;
    }
    const auto pack = QString::fromLocal8Bit(argv[2]);
    if (!QResource::registerResource(pack) || !checkArt() ||
        !QResource::unregisterResource(pack) || QFile::exists(":/expansion/cpu.json")) {
        qWarning() << "Invalid expansion artwork or resource lifetime" << pack;
        return 1;
    }
    const QDir directory(QString::fromLocal8Bit(argv[1]));
    const auto files = directory.entryList({"*.json"}, QDir::Files);
    for (const auto &file : files) {
        if (!checkBoard(directory, QFileInfo(file).baseName())) {
            qWarning() << "Invalid board layout or memory bank" << file;
            return 1;
        }
    }
    return files.contains("5ax.json") && files.contains("m5ata.json") && files.contains("asus386.json") ? 0 : 1;
}
