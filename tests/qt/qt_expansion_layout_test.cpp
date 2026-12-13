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
#include "qt_board_art.hpp"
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

    // The board uses an empty finish key for the picker's first option.
    for (QString id : {"k5_ssa5", "k5_5k86"}) {
        const auto &model = catalog.resolve("socket7", CPU_PKG_SOCKET5_7, id);
        auto render = [&](const QString &finish) {
            QImage image(212, 239, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter p(&image);
            draw(p, image.rect(), model, id, "AMD", false, Qt::darkGreen, {}, finish);
            p.end();
            return image;
        };
        const auto ceramic = render("ceramic");
        const auto gold = render("gold");
        if (render({}) != (id == "k5_ssa5" ? ceramic : gold))
            return false;
        // At 4 px/mm the gold face reaches 15 mm from centre but not 18 mm.
        if (gold.pixel(166, 133) == ceramic.pixel(166, 133) ||
            gold.pixel(178, 133) != ceramic.pixel(178, 133))
            return false;
    }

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
checkBoardArt()
{
    BoardArt art;
    const struct { const char *label, *form; int pins; } cases[] = {
        { "AIC-6360L", "plcc", 68 }, { "AIC-6360Q", "qfp", 80 },
        { "AIC-6360F", "tqfp", 100 }, { "NCR 53c810 On-Board", "pqfp", 100 },
        { "53C875", "pqfp", 160 }, { "53C875N", "pqfp", 208 },
        { "53C875JB", "bga", 169 }, { "AIC-7880", "pqfp", 160 },
        { "AIC-7890", "bga", 272 }, { "AIC-7896", "bga", 352 }
    };
    for (const auto &expected : cases) {
        Component part{Part::Chip, "onboard_scsi", expected.label};
        const auto package = art.package(part);
        if (package.form != expected.form || package.pins != expected.pins) return false;
        QImage chip(144,144,QImage::Format_ARGB32_Premultiplied);
        chip.fill(Qt::transparent);
        QPainter p(&chip);
        p.setRenderHint(QPainter::Antialiasing);
        art.drawLogic(p, part, {8,8,128,128});
        p.end();
        if (!qAlpha(chip.pixel(72,72))) return false;
        for (int y=0;y<144;++y)
            for (int x=0;x<144;++x)
                if ((x<8 || x>=136 || y<8 || y>=136) && qAlpha(chip.pixel(x,y))) return false;
    }
    Component overridePart{Part::Chip, "onboard_scsi", "53C875"};
    overridePart.package = {{"form","bga"},{"pins",169}};
    if (art.package(overridePart).pins != 169 || art.package(overridePart).form != "bga") return false;

    return true;
}

static bool
checkTraces()
{
    const QRectF origin(0,0,35,25);
    for (int dx=-130;dx<=130;dx+=7) {
        for (int dy=-130;dy<=130;dy+=9) {
            const QRectF other(dx+.25,dy+.75,40,9);
            const auto path=trace(origin,other);
            if (path.isEmpty()!=origin.intersects(other)) return false;
            for (int i=1;i<path.size();++i) {
                const auto d=path[i]-path[i-1];
                if (qAbs(d.x())>1e-6 && qAbs(d.y())>1e-6 &&
                    qAbs(qAbs(d.x())-qAbs(d.y()))>1e-6) return false;
            }
        }
    }
    return true;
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
checkExpansionBoards()
{
    // Test the packaged physical layout, including both sides of shared bays.
    const struct {
        const char *name;
        int pci, agp, isa8, isa16, processors, memory;
        QSet<QString> shared;
    } cases[] = {
        { "optiplexgn",  5, 0, 0, 4, 1, 2, { "bay-4", "bay-5" } },
        { "optiplexgxa", 5, 0, 0, 4, 1, 3, { "bay-4", "bay-5" } },
        { "optiplexe1",  5, 0, 0, 4, 1, 2, { "bay-4", "bay-5" } },
        { "optiplexgx1", 5, 0, 0, 4, 1, 3, { "bay-4", "bay-5" } },
        { "acerm21a",    6, 1, 0, 1, 2, 4, { "last-pci" } },
        { "ibmpc82",     0, 0, 5, 0, 1, 36, {} },
        { "ibmxt",       0, 0, 8, 0, 1, 36, {} },
        { "ibmxt86",     0, 0, 8, 0, 1, 36, {} },
        { "ibmxt_inboard386", 0, 0, 8, 0, 1, 36, {} },
        { "ibmxt286",    0, 0, 3, 5, 1, 2, {} }
    };
    for (const auto &expected : cases) {
        const QString name = QString::fromLatin1(expected.name);
        Layout board;
        QString error;
        if (!readLayout(":/expansion/" + name + ".json", name, board, error)) {
            qWarning() << name << error;
            return false;
        }
        int pci = 0, agp = 0, isa8 = 0, isa16 = 0, processors = 0, memory = 0;
        QSet<QString> shared;
        QVector<QRectF> boxes;
        if (bool(board.riser) != name.startsWith("optiplex")) return false;
        int routes = 0;
        for (const auto &slot : board.host().connectors) {
            if (slot.id.startsWith("fixed.pci.") && slot.id != "fixed.pci." + QString::number(++routes))
                return false;
            boxes.append(slot.footprint.boundingRect());
            if (!slot.bay.isEmpty()) shared.insert(slot.bay);
            if (slot.physical.bus == Bus::Pci) ++pci;
            else if (slot.physical.bus == Bus::Agp) ++agp;
            else if (slot.physical.bus == Bus::Isa && slot.physical.width == 8) ++isa8;
            else if (slot.physical.bus == Bus::Isa && slot.physical.width == 16) ++isa16;
            else return false;
        }
        if (routes != (pci ? 3 : 0)) return false;
        if (board.riser) {
            if (!board.connectors.isEmpty() || board.riser->components.size() != 1) return false;
            boxes.append(board.riser->components.first().footprint.boundingRect());
            for (int i = 0; i < boxes.size(); ++i) {
                if (!board.riser->outline.boundingRect().contains(boxes[i])) return false;
                for (int j = 0; j < i; ++j)
                    if (boxes[i].intersects(boxes[j])) return false;
            }
            boxes.clear();
        }
        for (const auto &part : board.components) {
            boxes.append(part.footprint.boundingRect());
            if (part.type == Part::Cpu) ++processors;
            if (part.type == Part::Memory) ++memory;
        }
        if (pci != expected.pci || agp != expected.agp || isa8 != expected.isa8 ||
            isa16 != expected.isa16 || processors != expected.processors ||
            memory != expected.memory || shared != expected.shared) {
            qWarning() << "Unexpected expansion layout" << name;
            return false;
        }
        for (int i = 0; i < boxes.size(); ++i) {
            if (!board.outline.boundingRect().contains(boxes[i])) return false;
            for (int j = 0; j < i; ++j)
                if (boxes[i].intersects(boxes[j])) {
                    qWarning() << "Overlapping components" << name << i << j;
                    return false;
                }
        }
    }
    return true;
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
    if (board.host().connectors.isEmpty() || board.outline.isEmpty())
        return false;

    if (name == "p2bls" || name == "acerm21a") {
        BoardArt art;
        int controllers=0;
        for (const auto &part : board.components) {
            if (part.kind!="onboard_scsi") continue;
            const auto profile=art.package(part);
            if (profile.form!="bga" || profile.pins!=(name=="p2bls" ? 272 : 352)) return false;
            ++controllers;
        }
        if (controllers!=1) return false;
        const int first=board.connectors.size();
        for (int i=0;i<board.components.size();++i) {
            const auto &part=board.components[i];
            const auto peers=connections(board,first+i);
            if (part.type==Part::Battery && !peers.isEmpty()) return false;
            if (part.kind=="chipset_northbridge") {
                for (int k=0;k<board.components.size();++k) {
                    const auto type=board.components[k].type;
                    if (peers.contains(first+k)!=(type==Part::Memory || type==Part::Cpu)) return false;
                }
            }
            if (part.type!=Part::Memory && part.kind!="onboard_scsi" &&
                part.kind!="chipset_southbridge" && part.type!=Part::Cpu) continue;
            if (peers.size()!=1) return false;
            const auto peer=peers.first();
            const auto target=part.kind=="onboard_scsi" && name=="acerm21a" ?
                "pci_bridge" : "chipset_northbridge";
            if (peer<first || board.components.value(peer-first).kind!=target) return false;
        }
    }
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
    if (!QResource::registerResource(pack) || !checkArt() || !checkBoardArt() || !checkTraces() || !checkExpansionBoards()) {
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
    if (!QResource::unregisterResource(pack) || QFile::exists(":/expansion/cpu.json")) return 1;
    return files.contains("5ax.json") && files.contains("m5ata.json") && files.contains("asus386.json") ? 0 : 1;
}
