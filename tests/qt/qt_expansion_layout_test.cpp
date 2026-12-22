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
#include "qt_fpu_art.hpp"
#include "qt_slot_art.hpp"
#include "qt_board_art.hpp"
#include "qt_board_storage.hpp"
#include "qt_battery_art.hpp"
#include "qt_memory_banks.hpp"
#include <QDebug>
#include <algorithm>

using namespace Expansion;

static bool
checkTemplates()
{
    using namespace Templates;
    if (!regulatorFor(Supply::Legacy,5000,5000,true,{}).isEmpty() ||
        !regulatorFor(Supply::Socket7,3300,3300,false,{}).isEmpty() ||
        regulatorFor(Supply::Socket7,3300,3300,true,{})!="vrm_linear" ||
        regulatorFor(Supply::Socket7,2100,3500,true,"m5ata")!="vrm_split" ||
        regulatorFor(Supply::Cartridge,1800,3500,false,"se440bx2")!="vrm_slot" ||
        regulatorFor(Supply::Cartridge,1800,3500,false,"ax6bc")!="vrm_slot_long" ||
        regulatorFor(Supply::Socket370,1300,3500,false,"ms6318")!="vrm_socket") return false;
    for (QString kind : {"vrm","vrm_linear","vrm_single","vrm_split","vrm_socket","vrm_slot",
                         "vrm_slot_long","vrm_dual","vrm_triple"}) {
        const auto size=connectorSize(kind);
        if (size.isEmpty()) return false;
        for (auto axes : {size,size.transposed()}) {
            QImage image((axes*3).toSize()+QSize(8,8),QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter p(&image);
            if (!drawConnector(p,QRectF(QPointF(4,4),axes*3),kind)) return false;
            p.end();
            for (int x=0;x<image.width();++x)
                if (image.pixel(x,2) || image.pixel(x,image.height()-3)) return false;
            for (int y=0;y<image.height();++y)
                if (image.pixel(2,y) || image.pixel(image.width()-3,y)) return false;
        }
    }
    for (auto form : {Form::XT, Form::AT, Form::BabyAT, Form::ATX, Form::MicroATX,
                      Form::MiniITX, Form::FlexATX, Form::LPX, Form::NLX, Form::BTX,
                      Form::MicroBTX, Form::NanoBTX, Form::PicoBTX}) {
        const auto p=profile(form);
        Layout board;
        board.metric=true;
        board.outline=QPolygonF(QRectF(0,0,p.depth,p.width));
        const bool legacy=form==Form::XT || form==Form::AT || form==Form::BabyAT;
        const int pci=legacy ? 0 : std::min(p.bays,4);
        expansionRows(board,p,{pci,false,legacy,legacy && form!=Form::XT,form==Form::BabyAT,false,false,false});
        const auto &host=board.host();
        if (host.connectors.size()!=(legacy ? p.bays : pci) || bool(board.riser)!=p.riser) return false;
        for (int i=0;i<host.connectors.size();++i) {
            const auto &slot=host.connectors[i];
            const auto r=slot.footprint.boundingRect();
            if (!host.outline.boundingRect().contains(r)) return false;
            if (i && qAbs(qAbs(slot.transverse-host.connectors[i-1].transverse)-20.32)>.001) return false;
            if (i<pci && slot.id!=(i ? QString("bus.pci.%1").arg(i+1) : QString("bus.pci"))) return false;
            if (form==Form::BabyAT && i<3 && (slot.physical.bus!=Bus::Vlb || r.width()<210)) return false;
        }
    }
    Layout measured;
    measured.metric=true;
    measured.outline=QPolygonF(QRectF(0,0,222,180));
    measured.connectors={{"first","pci","",QPolygonF(QRectF(34,90,90,11)),{Bus::Pci,32,V50}},
                         {"second","pci","shared",QPolygonF(QRectF(35,111,85,11)),{Bus::Pci,32,V50}},
                         {"third","isa_16","shared",QPolygonF(QRectF(20,126,150,10)),{Bus::Isa,16}}};
    alignRails(measured,20.32);
    const auto &a=measured.connectors[0], &b=measured.connectors[1];
    if (b.id!="second" || b.bay!="shared" || qAbs(b.transverse-a.transverse-20.32)>.001 ||
        a.footprint.boundingRect().left()!=b.footprint.boundingRect().left()) return false;
    for (auto bus : {Bus::Isa,Bus::Vlb,Bus::Eisa}) {
        for (bool upright : {false,true}) {
            auto test=measured;
            test.connectors[1].bay.clear();
            test.connectors[2].bay.clear();
            test.connectors[2].physical.bus=bus;
            if (upright) {
                test.rear="bottom";
                for (auto &slot : test.connectors)
                    slot.footprint=QTransform().rotate(-90).map(slot.footprint);
            }
            auto separate=test;
            separate.connectors[2].footprint.translate(upright ? 20.32 : 0,upright ? 0 : 20.32);
            inferSharedBracket(separate);
            if (!separate.connectors[2].bay.isEmpty()) return false;
            inferSharedBracket(test);
            if (test.connectors[1].bay.isEmpty() || test.connectors[1].bay!=test.connectors[2].bay ||
                !test.connectors[0].bay.isEmpty()) return false;
        }
    }
    Layout mixed;
    mixed.metric=true;
    mixed.rear="left";
    mixed.outline=QPolygonF(QRectF(0,0,244,244));
    expansionRows(mixed,profile(Form::MicroATX),{4,false,true,true,false,false,false,false});
    if (mixed.connectors.size()!=5 || mixed.connectors[3].bay.isEmpty() ||
        mixed.connectors[3].bay!=mixed.connectors[4].bay) return false;
    Placement free(mixed);
    free.reserveBrackets(mixed);
    placeStorage(mixed,free,{{Part::Header,"header_fdc"},{Part::Header,"header_ide"},
                              {Part::Header,"header_ide"}},{},false);
    if (mixed.components.size()!=3 || mixed.components.back().kind!="header_fdc") return false;
    const auto edge=mixed.components.first().footprint.boundingRect().top();
    for (const auto &c : mixed.components) {
        const auto box=c.footprint.boundingRect();
        if (box.height()<=box.width() || qAbs(box.top()-edge)>.001) return false;
    }
    Layout inset;
    inset.metric=true;
    inset.outline=QPolygonF(QRectF(0,0,220,180));
    inset.connectors={{"pci","pci","",QPolygonF(QRectF(54,85,87,9)),{Bus::Pci,32,V50}},
                      {"legacy","isa_16","",QPolygonF(QRectF(38,99,124,9)),{Bus::Isa,16}}};
    alignRails(inset,20.32);
    if (inset.connectors[0].footprint.boundingRect()!=QRectF(36,85,86,9) ||
        inset.connectors[1].footprint.boundingRect()!=QRectF(20,99,138,9) ||
        inset.connectors[0].bay.isEmpty()) return false;
    QVector<SlotArt::Mount> openings={{0,30,true},{1,50.32,false}};
    QVector<double> widths(2);
    QImage rail(100,100,QImage::Format_ARGB32_Premultiplied);
    rail.fill(Qt::transparent);
    QPainter painter(&rail);
    SlotArt::drawRail(painter,openings,1.,QRectF(0,0,100,100),widths);
    if (openings[0].flange.isEmpty() || !openings[1].flange.isEmpty() || widths[0]<=0) return false;
    Placement plan(measured);
    const auto socket=plan.take({65,65},{84,45},false,5);
    const auto ide=plan.take(connectorSize("header_ide"),socket.center(),true);
    const auto fdc=plan.take(connectorSize("header_fdc"),ide.center(),true);
    return !socket.isEmpty() && !ide.isEmpty() && !fdc.isEmpty() &&
           !socket.intersects(ide) && !ide.intersects(fdc) &&
           plan.take({230,80},{0,0},true).isEmpty();
}

static bool
checkArt()
{
    using namespace ProcessorArt;
    Catalog catalog;
    // The active package changes when the original processor is disabled.
    // Neither the upgrade nor a 386DX adapter should become a soldered part.
    auto schematic=[&](QString machine, unsigned pkg, QString cpu) -> const Model & {
        return catalog.resolve(schematicCpuKind(machine,cpu),pkg,cpu);
    };
    for (QString board : {"cougar","cobalt"}) {
        for (QString cpu : {"ibm486bl2","ibm486bl3"}) {
            const auto &bl=schematic(board,CPU_PKG_486BL,cpu);
            if (bl.style!=Flat || bl.pins!=132) return false;
        }
    }
    if (schematic("cougar",CPU_PKG_SOCKET3,"i486dx").key!="socket2" ||
        schematic("cobalt",CPU_PKG_SOCKET3,"i486dx").key!="socket3" ||
        schematic("rycleopardlx",CPU_PKG_486SLC_IBM,"ibm486slc3").pins!=132 ||
        schematic("rycleopardlx",CPU_PKG_486SLC_IBM,"ibm486slc2").pins!=100 ||
        schematic("ibmxt_inboard386",CPU_PKG_486BL,"ibm486bl3").style!=Pga ||
        schematic("asus386",CPU_PKG_386DX,"am386dx").style!=Pga ||
        schematic("megapc",CPU_PKG_386SX,"i386sx").style!=Flat)
        return false;
    const auto &sx=schematic("megapc",CPU_PKG_386SX,"i386sx");
    if (sx.pins!=100 || qAbs(sx.w-22.86)>.001 || qAbs(sx.body-19.05)>.001) return false;
    QImage package(458,458,QImage::Format_ARGB32_Premultiplied);
    package.fill(Qt::transparent);
    QPainter view(&package);
    ProcessorArt::draw(view,package.rect(),sx,"i386sx","Intel",false,Qt::green);
    view.end();
    // Four projecting guards and 25 individually visible feet between them.
    for (int j=0;j<4;++j) {
        if (!qAlpha(package.pixel(22,2)) || qAlpha(package.pixel(229,2))) return false;
        int feet=0;
        bool last=false;
        for (int x=60;x<398;++x) {
            const bool pin=qAlpha(package.pixel(x,11))>127;
            feet+=pin && !last;
            last=pin;
        }
        if (feet!=25) return false;
        package=package.transformed(QTransform().rotate(90));
    }
    if (catalog.resolve("cpu_pga68", CPU_PKG_286, "286", "clcc68_lid").style != Clcc ||
        Early::pgaContacts(68).size() != 68 || Early::pgaContacts(132).size() != 132)
        return false;

    for (int pins : {68,132,168,169,237,238}) {
        const auto points=Early::pgaContacts(pins);
        const int n=pins==68 ? 11 : pins==132 ? 14 : pins>=237 ? 19 : 17;
        QSet<int> occupied;
        for (auto pt : points) {
            const int x=qRound(pt.x()/2.54+(n-1)*.5), y=qRound(pt.y()/2.54+(n-1)*.5);
            if (x<0 || x>=n || y<0 || y>=n) return false;
            occupied.insert(y*n+x);
        }
        if (occupied.size()!=pins || points.size()!=pins || occupied.contains((n/2)*n+n/2))
            return false;
        if (pins==68 && (occupied.contains(0) || occupied.contains(10) ||
                         occupied.contains(110) || occupied.contains(120))) return false;
        if (pins==238 && (occupied.contains(18*19) || occupied.contains(18*19+1) ||
                          occupied.contains(17*19) || !occupied.contains(14*19+4))) return false;
        if (pins==237 && (!occupied.contains(14*19+4) || occupied.contains(17*19) ||
                          occupied.contains(16*19) || occupied.contains(18*19+1) ||
                          occupied.contains(18*19+2))) return false;
    }
    if (catalog.resolve("cpu_socket",0,"80186","clcc68_amd").style!=Clcc ||
        catalog.resolve("cpu_socket",0,"80186","plcc68_siemens").style!=Plcc ||
        catalog.resolve("cpu_socket",0,"286","pga68_harris").style!=Pga)
        return false;
    for (QString kind : {"pga68","pga132","socket2","socket3"}) {
        const auto &m=catalog.resolve(kind,0,{});
        QImage image(480,480,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        draw(p,image.rect(),m,{},{},true,Qt::darkGreen,{},{},270);
        p.end();
        if (qAlpha(image.pixel(240,240)) || !qAlpha(image.pixel(40,240))) return false;
    }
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
checkFpuArt()
{
    using namespace ProcessorArt;
    const Fpu::Library library;
    const Catalog catalog;
    if (!Fpu::family(FPU_NONE,CPU_PKG_386DX).isEmpty() ||
        Fpu::family(FPU_387,CPU_PKG_386DX)!="387dx" ||
        Fpu::family(FPU_387,CPU_PKG_386SX)!="387sx" ||
        Fpu::family(FPU_387,CPU_PKG_486DLC)!="387dlc" ||
        Fpu::family(FPU_387,CPU_PKG_486SLC)!="387slc" ||
        library.lookup("387sx","cyrix_sx").kind!="plcc68" ||
        library.lookup("387dx","cyrix_dx").kind!="pga68" ||
        library.lookup("387dx","cyrix_sx").id!="intel_dx" ||
        !library.lookup("unknown").id.isEmpty())
        return false;
    for (QString key : {"8087","187","287","287xl","387sx","387dx","387dlc","387slc","487","3167","4167"}) {
        const auto parts=library.types.value(key);
        if (parts.isEmpty()) return false;
        QSet<QString> ids;
        for (const auto &part : parts) {
            if (ids.contains(part.id) || library.lookup(key,part.id).id!=part.id) return false;
            ids.insert(part.id);
            QImage image(180,180,QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.translate(5,5);
            const auto before=p.transform();
            Fpu::draw(p,{5,5,160,160},part,catalog,90);
            if (p.transform()!=before || p.hasClipping()) return false;
            p.end();
            if (!qAlpha(image.pixel(90,90)) || qAlpha(image.pixel(9,90))) return false;
        }
    }
    for (int pins : {121,142,169}) {
        const auto points=Fpu::companionContacts("pga"+QString::number(pins));
        QSet<QPair<int,int>> occupied;
        for (const auto &pt : points)
            occupied.insert({qRound(pt.x()/2.54),qRound(pt.y()/2.54)});
        if (occupied.size()!=pins || points.size()!=pins || occupied.contains({0,0})) return false;
    }
    return true;
}

static bool
checkCardEdges()
{
    SlotArt art;
    const QRectF socket(8, 4, 400, 24);
    const struct {
        Physical slot, card;
        double start, end;
    } cases[] = {
        {{Bus::Isa,16},      {Bus::Isa,8},    0,    .62},
        {{Bus::Eisa,32},     {Bus::Isa,8},    0,    .62},
        {{Bus::Vlb,32},      {Bus::Isa,8},    0,    .38},
        {{Bus::Vlb,32},      {Bus::Isa,16},   0,    .615},
        {{Bus::Vlb,32},      {Bus::Vlb,32},   0,    1},
        {{Bus::Pci,64,V50},  {Bus::Pci,32},   0,    .65},
        {{Bus::Agp,32,V15,true}, {Bus::Agp,32,V15}, .14, .825},
        {{Bus::Mca,32},      {Bus::Mca,16},   0,    .645},
        {{Bus::Pcie,16},     {Bus::Pcie,1},   0,    .25}
    };
    for (const auto &c : cases) {
        const auto span = art.cardSpan(socket, c.slot, c.card);
        if (qAbs((span.left()-socket.left())/socket.width()-c.start) > .015 ||
            qAbs((span.right()-socket.left())/socket.width()-c.end) > .015)
            return false;
        for (bool reverse : {false,true}) {
            auto occupied = span;
            if (reverse) occupied.moveLeft(2*socket.center().x()-span.right());
            QImage empty(416,32,QImage::Format_ARGB32_Premultiplied);
            empty.fill(Qt::transparent);
            QImage fitted = empty;
            QPainter a(&empty), b(&fitted);
            art.drawCard(a,socket,c.slot,{},QColor(),reverse);
            const auto projection = art.drawCard(b,socket,c.slot,c.card,QColor("#326294"),reverse);
            a.end();
            b.end();
            if (projection.isEmpty() || !occupied.contains(projection) || fitted == empty)
                return false;
            for (int y=0; y<empty.height(); ++y)
                for (int x=0; x<empty.width(); ++x)
                    if (!occupied.contains(x+.5,y+.5) && empty.pixel(x,y) != fitted.pixel(x,y))
                        return false;
        }
    }
    return true;
}

static bool
checkCardModels()
{
    CardArt::Library library;
    SlotArt art;
    if (library.resolve("missing").valid()) return false;
    const auto verite=library.resolve("creative_ct6240");
    bool foundSlug=false;
    for (const auto &part : verite.board.components) {
        if (part.package.value("finish").toString()!="round_slug") continue;
        if (part.model!="U4") return false;
        foundSlug=true;
        QImage image(360,360,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        BoardArt().drawLogic(p,part,image.rect());
        p.end();
        // 78% of the 32 mm moulding is just under 25 mm across.
        if (qGray(image.pixel(68,180))<150 || qGray(image.pixel(43,180))>120) return false;
    }
    if (!foundSlug) return false;
    for (const auto &id : library.ids()) {
        auto m=library.resolve(id);
        if (!m.valid() || !QColor(m.board.pcbColour).isValid()) {
            qWarning() << "Invalid expansion card" << id;
            return false;
        }
        QSet<QString> refs;
        QVector<QRectF> occupied;
        int contacts=0;
        for (const auto &part : m.board.components) {
            const auto r=part.footprint.boundingRect();
            if (part.kind=="edge") {
                int count=0;
                for (const auto &finger : m.fingers)
                    if (r.adjusted(-.001,-.001,.001,.001).contains(finger)) ++count;
                if (count*2!=part.package.value("pins").toInt()) {
                    qWarning() << "Card edge outside tongue" << id;
                    return false;
                }
                contacts+=count;
                continue;
            }
            const int pins=part.package.value("pins").toInt();
            const auto grid=CardArt::Header::profile(part.kind,pins);
            if (grid.rows) {
                const double length=std::max(r.width(),r.height());
                const double width=std::min(r.width(),r.height());
                const double pitch=part.kind=="header2" ? 2. : part.kind=="mezzanine" || part.kind=="hd68" ? 1.27 : 2.54;
                if (pins!=grid.rows*grid.columns || qAbs(grid.pitch-pitch)>.001 ||
                    (grid.columns-1)*pitch+grid.post+2*grid.wall>length+.001 ||
                    (grid.rows-1)*pitch+grid.post+2*grid.wall>width+.001 ||
                    (!grid.wall && (qAbs(length-grid.columns*pitch)>.001 || qAbs(width-grid.rows*pitch)>.001))) {
                    qWarning() << "Header pitch or housing" << id << part.model;
                    return false;
                }
            }
            if ((part.kind=="power" || part.kind=="d2pak") && !(pins==3 || pins==5)) return false;
            if (part.model.isEmpty() || refs.contains(part.model)) {
                qWarning() << "Duplicate or missing card reference" << id << part.model;
                return false;
            }
            for (const auto &other : occupied) {
                const auto overlap=r.intersected(other);
                if (overlap.width()>.01 && overlap.height()>.01) {
                    qWarning() << "Overlapping card parts" << id << part.model;
                    return false;
                }
            }
            occupied.append(r);
            refs.insert(part.model);
        }
        if (contacts!=m.fingers.size()) return false;
        for (const auto &entry : m.memory.value("banks").toArray()) {
            const auto bank=entry.toArray();
            if (bank.size()<2 || m.memoryKey().isEmpty()) return false;
            for (int i=1;i<bank.size();++i)
                if (!refs.contains(bank.at(i).toString())) return false;
        }
    }
    const auto probe=library.resolve("postcard");
    if (!probe.diagnostic || probe.bracket || probe.postCode!=-1 ||
        !library.resolve("postcard_asus").diagnostic || CardArt::segments(-1)) return false;
    QSet<int> digits;
    for (int i=0;i<16;++i) digits.insert(CardArt::segments(i));
    if (digits.size()!=16 || digits.contains(0) || CardArt::segments(0)!=0x3f || CardArt::segments(8)!=0x7f)
        return false;
    auto component=[](const CardArt::Model &m,const QString &ref) -> Component {
        for (const auto &part : m.board.components)
            if (part.model==ref) return part;
        return {};
    };
    auto ssi=library.resolve("ssi2001");
    ssi.setOption("base",0x2e0);
    ssi.setOption("gameport",1);
    ssi.setOption("sid_config",1);
    if (!component(ssi,"U10").label.contains("8580R5") ||
        CardArt::Switches::mask(component(ssi,"JP2"))!=1 ||
        CardArt::Switches::mask(component(ssi,"JP3"))!=8) return false;
    ssi.setOption("sid_config",0);
    if (!component(ssi,"U10").label.contains("6581R4")) return false;
    auto v1000=library.resolve("verite_v1000");
    for (int size : {2,4,2}) {
        v1000.setMemory(size);
        if (component(v1000,"U13").package.value("populated")!=QJsonValue(size==4)) return false;
    }
    auto thriller=library.resolve("rdv2x_thriller3d");
    for (const auto &name : {"4mb","8mb","4mb"}) {
        const auto size=CardArt::biosMemory(name);
        thriller.setOption("bios",size);
        if (!component(thriller,"U2").label.startsWith(QString::number(size/4)+" MiB")) return false;
    }
    // The covered socket retains its moulded walls. Only the edge of
    // the PCB occupies the channel. The bracket extends to the rear stop.
    const auto ether=library.resolve("3c509b");
    const auto adlib=library.resolve("adlib");
    const QRectF socket(80,4,320,24);
    for (bool reverse : {false,true}) {
        auto paint=[&](const CardArt::Model &card,QImage &image) {
            image.fill(Qt::transparent);
            QPainter p(&image);
            return art.drawCard(p,socket,{Bus::Isa,16},{Bus::Isa,8},
                                card.valid() ? QColor("#123456") : QColor(),reverse,&card,72,5);
        };
        QImage empty(480,32,QImage::Format_ARGB32_Premultiplied);
        QImage full=empty,shortCard=empty;
        paint({},empty);
        const auto covered=paint(ether,full);
        const auto partial=paint(adlib,shortCard);
        const int tip=reverse ? 464 : 15;
        const int end=reverse ? 115 : 365;
        if (!covered.contains(socket) || !partial.contains(tip,16) || partial.contains(end,16) ||
            !full.pixelColor(tip,16).alpha() || full.pixel(end,16)==empty.pixel(end,16) ||
            shortCard.pixel(end,16)!=empty.pixel(end,16) ||
            full.pixel(end,reverse ? 5 : 26)!=empty.pixel(end,reverse ? 5 : 26))
            return false;
    }
    // A full-length 8-bit board uses the same bracket and length on an
    // XT, AT, EISA or VLB connector. A narrow case clips only the overhang.
    const auto cga=library.resolve("cga");
    if (!cga.valid() || cga.body().width()!=336) return false;
    for (Physical slot : {Physical{Bus::Isa,8}, {Bus::Isa,16}, {Bus::Eisa,32}, {Bus::Vlb,32}}) {
        const double w=slot.bus==Bus::Vlb ? 440 : slot.width==8 ? 170 : 280;
        for (bool reverse : {false,true}) {
            for (double available : {520.,740.}) {
                QImage image(840,48,QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                const double x=reverse ? 800-w : 40;
                const auto bounds=art.drawCard(painter,{x,10,w,24},slot,{Bus::Isa,8},
                                               Qt::green,reverse,&cga,34,available-w,6,2);
                if (qAbs(bounds.width()-std::min(678.,available+34))>.001 ||
                    qAbs((reverse ? 840-bounds.right() : bounds.left())-6)>.001)
                    return false;
            }
        }
    }
    const auto agp=library.resolve("voodoo3_2k_agp");
    if (agp.fingers.size()!=62 || agp.necks.size()!=62) return false;
    for (int i=0;i<62;++i) {
        const auto pad=agp.fingers.at(i);
        const auto neck=agp.necks.at(i);
        if (qAbs(pad.center().x()-neck.center().x())>.001 ||
            qAbs(pad.width()-1.09)>.001 || qAbs(neck.width()-.60)>.001 ||
            qAbs(i%2 ? pad.top()-neck.bottom() : pad.bottom()-neck.top())>.001 ||
            (i && qAbs(pad.center().x()-agp.fingers.at(i-1).center().x()-(i==21 ? 5. : 1.))>.001))
            return false;
    }
    for (const char *id : {"sbawe32","sbawe32_pnp","sbawe64","guspnp"}) {
        auto m=library.resolve(id);
        const auto before=m.bounds();
        m.setMemory(QString::fromLatin1(id)=="guspnp" ? 3 : 8192);
        if (before!=m.bounds()) return false;
        int modules=0;
        for (int i=0;i<m.board.components.size();++i) {
            const auto &part=m.board.components.at(i);
            if (part.kind!="simm") continue;
            const auto box=m.visiblePart(i);
            if (!before.contains(box) || !part.package.value("populated").toBool()) return false;
            if (part.package.value("pins").toInt()!=26 && box==part.footprint.boundingRect()) return false;
            ++modules;
        }
        if (modules!=2) return false;
    }
    const auto populated=[&](const char *id,int value) {
        auto model=library.resolve(id);
        model.setMemory(value);
        int count=0;
        for (const auto &part : model.board.components)
            if (part.package.value("populated").toBool()) ++count;
        return count;
    };
    if (populated("sbawe32",512)!=0 || populated("sbawe32",8192)!=2 ||
        populated("s3_vision864_vlb",1)!=0 || populated("s3_vision864_vlb",2)!=2 ||
        populated("guspnp",8)!=1 || populated("guspnp",3)!=2 ||
        !library.resolve("aha2940u").valid() || library.resolve("pcnetfastplus").fingers.size()!=58)
        return false;

    const struct {
        const char *id;
        Physical type;
        int contacts;
    } cards[] = {
        {"voodoo", {Bus::Pci,32,V50}, 60},
        {"diamond_monster_3d", {Bus::Pci,32,V50}, 60},
        {"voodoo_2", {Bus::Pci,32,V50}, 60},
        {"diamond_monster_3d_2", {Bus::Pci,32,V50}, 60},
        {"voodoo3_2k_agp", {Bus::Agp,32,V33}, 62},
        {"voodoo3_3k_agp", {Bus::Agp,32,V33}, 62},
        {"adlib", {Bus::Isa,8}, 31},
        {"sb16", {Bus::Isa,16}, 49},
        {"cl_gd5428_migrated_vlb", {Bus::Vlb,32}, 31+45+11}
    };
    for (const auto &card : cards) {
        const auto m=library.resolve(card.id);
        if (!m.valid() || m.fingers.size()!=card.contacts) return false;
        int contacts=0, memory=0;
        for (const auto &part : m.board.components) {
            const auto r=part.footprint.boundingRect();
            if (part.kind!="edge") {
                if (!m.body().contains(r)) return false;
                if (part.package.value("form").toString()=="soj") ++memory;
                continue;
            }
            int pads=0;
            for (const auto &finger : m.fingers) {
                if (!r.adjusted(-.001,-.001,.001,.001).contains(finger)) continue;
                ++pads;
            }
            if (pads*2!=part.package.value("pins").toInt()) return false;
            contacts+=pads;
        }
        if (contacts!=card.contacts) return false;
        if (QString::fromLatin1(card.id)=="voodoo") {
            if (memory!=8 || qAbs(m.fingers[49].center().x()-m.fingers[48].center().x()-3.81)>.001)
                return false;
        }
        const QRectF slot(5,4,300,18);
        for (bool reverse : {false,true}) {
            QImage standard(310,26,QImage::Format_ARGB32_Premultiplied);
            standard.fill(Qt::transparent);
            auto fitted=standard;
            QPainter a(&standard), b(&fitted);
            const QColor colour("#325892");
            art.drawCard(a,slot,card.type,card.type,colour,reverse);
            const auto projection=art.drawCard(b,slot,card.type,card.type,colour,reverse,&m);
            a.end();
            b.end();
            if (!slot.contains(projection) || fitted==standard) return false;
            if (card.type.bus==Bus::Vlb) {
                QImage empty(standard.size(),standard.format());
                empty.fill(Qt::transparent);
                QPainter p(&empty);
                art.drawCard(p,slot,card.type,{},QColor(),reverse);
                p.end();
                for (int y=4;y<22;++y)
                    if (fitted.pixel(155,y)!=empty.pixel(155,y)) return false;
            }
        }
    }
    return true;
}

static bool
checkPopulation()
{
    auto sockets = [](const QString &kind, int count) {
        Layout board;
        for (int i = 0; i < count; ++i)
            board.components.append(Component{Part::Memory, kind, {}, QPolygonF(QRectF(0, i*10, 90, 8))});
        return board;
    };
    auto narrow = sockets("ram_simm30", 8);
    narrow.components.swapItemsAt(0, 7);
    auto sx = Memory::populate(narrow, {}, CPU_PKG_386SX, 512, 8192);
    if (sx.fitted != 2 || sx.capacityKiB[7] != 256 || sx.capacityKiB[1] != 256 || sx.capacityKiB[0])
        return false;
    auto dx = Memory::populate(narrow, {}, CPU_PKG_386DX, 4096, 65536);
    if (dx.fitted != 4 || dx.capacityKiB.count(1024) != 4) return false;
    const auto wide = sockets("ram_simm72", 4);
    if (Memory::populate(wide, {}, CPU_PKG_SOCKET3, 8192, 65536).fitted != 1) return false;
    auto p5 = Memory::populate(wide, {}, CPU_PKG_SOCKET4, 24576, 65536);
    if (p5.capacityKiB != QVector<int>({8192,8192,4096,4096})) return false;
    if (Memory::populate(sockets("ram_simm72", 1), {}, CPU_PKG_SOCKET5_7, 8192, 65536).fitted)
        return false;
    const auto dimms = sockets("ram_dimm168", 4);
    if (Memory::populate(dimms, {}, CPU_PKG_SLOT1, 8192, 524288).fitted != 1) return false;
    if (Memory::populate(dimms, {}, CPU_PKG_SLOT1, 0, 524288).fitted) return false;
    if (Memory::populate(dimms, {}, CPU_PKG_SLOT1, 65536, 524288).capacityKiB.count(16384) != 4)
        return false;
    const QJsonObject limits{{"spd_mask",7},{"sdram",3},{"spd_max_mb",128}};
    const auto custom = Memory::populate(dimms, {}, CPU_PKG_SLOT1, 90112, 524288, limits,
                                         "dimm:65536,0,24576");
    if (!custom.custom || custom.fitted != 2 || custom.capacityKiB != QVector<int>({65536,0,24576,0}))
        return false;
    // 120 MiB in three sockets needs at least one asymmetric DIMM.
    const auto asym = Memory::populate(dimms, {}, CPU_PKG_SLOT1, 122880, 524288, limits);
    if (asym.capacityKiB != QVector<int>({65536,32768,24576,0})) return false;
    for (const char *bad : {"dimm:0,0,0,65536", "dimm:65536,", "dimm:8192,-1",
                            "dimm:1024,64512", "dimm:57344,8192", "dimm:32768",
                            "dimm:65536,0,0,0,0,0,0,0,0", "dimm:4294967296000"}) {
        const auto fallback = Memory::populate(dimms, {}, CPU_PKG_SLOT1, 65536, 524288, limits, bad);
        if (fallback.custom || fallback.totalKiB != 65536) return false;
    }
    const auto pair = Memory::populate(wide, {}, CPU_PKG_SOCKET5_7, 24576, 65536, {}, "simm72:8192,16384");
    if (!pair.custom || pair.capacityKiB != QVector<int>({4096,4096,8192,8192})) return false;
    const auto quad = Memory::populate(narrow, {}, CPU_PKG_386DX, 20480, 65536, {}, "simm30:4096,16384");
    if (!quad.custom || quad.capacityKiB.count(1024) != 4 || quad.capacityKiB.count(4096) != 4 ||
        quad.capacityKiB[7] != 1024 || quad.bank[7] != 1 || quad.bank[0] != 2) return false;
    return true;
}

static bool
checkBatteryArt()
{
    for (auto style : {BatteryStyle::CoinCell, BatteryStyle::VartaBlue, BatteryStyle::VartaGreen,
                       BatteryStyle::VartaMempac, BatteryStyle::DallasRtc,
                       BatteryStyle::LithiumCylinder, BatteryStyle::ExternalPack}) {
        for (auto size : {QSize(22,22), QSize(36,17), QSize(17,36), QSize(12,8)}) {
            const QRect box(QPoint(4,4), size);
            QImage previous;
            for (bool installed : {false,true}) {
                QImage image(size+QSize(8,8), QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                const auto pen = painter.pen();
                drawBattery(painter, box, style, installed);
                if (painter.pen()!=pen || !painter.transform().isIdentity() || painter.hasClipping())
                    return false;
                painter.end();
                bool painted = false;
                for (int y=0; y<image.height(); ++y)
                    for (int x=0; x<image.width(); ++x) {
                        if (!qAlpha(image.pixel(x,y))) continue;
                        if (!box.contains(x,y)) return false;
                        painted = true;
                    }
                if (!painted || image==previous) return false;
                previous = image;
            }
        }
    }
    return true;
}

static bool
checkBoardArt()
{
    BoardArt art;
    const struct { const char *model, *form; int pins; } cases[] = {
        { "AIC-6360L", "plcc", 68 }, { "AIC-6360Q", "qfp", 80 },
        { "AIC-6360F", "tqfp", 100 }, { "ncr53c810_onboard", "pqfp", 100 },
        { "53C875", "pqfp", 160 }, { "53C875N", "pqfp", 208 },
        { "53C875JB", "bga", 169 }, { "AIC-7880", "pqfp", 160 },
        { "AIC-7890", "bga", 272 }, { "AIC-7896", "bga", 352 }
    };
    for (const auto &expected : cases) {
        Component part{Part::Chip, "onboard_scsi", "AIC-7896", {}, expected.model};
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
    const Component unmodelled{Part::Chip, "onboard_scsi", "AIC-7896"};
    if (art.package(unmodelled).pins != 0)
        return false;
    Component overridePart{Part::Chip, "onboard_scsi", "Controller", {}, "53C875"};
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
checkChipLayout()
{
    QTemporaryFile file;
    if (!file.open()) return false;
    const QByteArray json=R"({"schema_version":3,"machine_id":"test","board":{"outline_px":[[0,0],[100,0],[100,100],[0,100]]},"components":[
        {"kind":"cpu_socket3","polygon_px":[[0,0],[62,0],[62,52],[0,52]]}
    ],"onboard_features":[
        {"kind":"ic_chip","polygon_px":[[5,5],[42,5],[42,10],[5,10]]},
        {"kind":"ic_chip","model":"DIP-28_W15.24mm","polygon_px":[[5,60],[45,60],[45,75],[5,75]]},
        {"kind":"ic_chip","package":{"form":"soic","pins":16},"polygon_px":[[55,60],[65,60],[65,80],[55,80]]},
        {"kind":"ic_chip","package":{"form":"qfp","detected_form":"unknown"},"polygon_px":[[75,60],[95,60],[95,80],[75,80]]}
    ]})";
    if (file.write(json)!=json.size()) return false;
    file.close();
    Layout board;
    QString error;
    if (!readLayout(file.fileName(),"test",board,error) || board.components.size()!=4) return false;
    BoardArt art;
    const auto dip=art.package(board.components[1]),soic=art.package(board.components[2]);
    return board.components[1].type==Part::Chip && dip.form=="dip" && dip.pins==28 &&
           soic.form=="soic" && soic.pins==16 && art.package(board.components[3]).form=="unknown";
}

static bool
checkComponentMetadata()
{
    // Renaming parts must not change their role, cooling, or battery capability.
    const QByteArray json = R"({"schema_version":3,"machine_id":"test","components":[
        {"kind":"ic_chip","label":"M1541 M1543 RTC heatsink","polygon_px":[[0,0],[10,0],[10,10],[0,10]]},
        {"kind":"chipset_southbridge","label":"Northbridge","package":{"heatsink":true},
         "polygon_px":[[12,0],[22,0],[22,10],[12,10]]},
        {"kind":"rtc_cmos","model":"DS12887","package":{"integrated_battery":false},
         "polygon_px":[[24,0],[34,0],[34,10],[24,10]]}
    ],"onboard_features":[
        {"kind":"ic_chip","model":"DS12887","polygon_px":[[36,0],[46,0],[46,10],[36,10]]},
        {"kind":"chipset_heatsink","polygon_px":[[48,0],[58,0],[58,10],[48,10]]},
        {"kind":"chipset_northbridge","model":"heatsink","polygon_px":[[60,0],[70,0],[70,10],[60,10]]},
        {"kind":"battery","model":"V80H","polygon_px":[[72,0],[82,0],[82,10],[72,10]]}
    ]})";
    QTemporaryFile file;
    if (!file.open() || file.write(json) != json.size())
        return false;
    file.close();

    Layout board;
    QString error;
    if (!readLayout(file.fileName(), "test", board, error) || board.components.size() != 7)
        return false;
    const auto &parts = board.components;
    return parts[0].kind == "ic_chip" && !parts[0].hasHeatsink() &&
           parts[1].kind == "chipset_southbridge" && parts[1].hasHeatsink() &&
           !parts[2].package.value("integrated_battery").toBool() &&
           parts[3].kind == "rtc_cmos" && parts[3].package.value("integrated_battery").toBool() &&
           parts[4].kind == "chipset_northbridge" && parts[4].hasHeatsink() &&
           parts[5].hasHeatsink() && parts[6].kind == "battery_varta_green";
}

static bool
checkPackageScale()
{
    QTemporaryFile file;
    if (!file.open()) return false;
    const QByteArray json=R"({"schema_version":3,"machine_id":"test",
        "board":{"pixels_per_mm":4,"outline_px":[[0,0],[800,0],[800,600],[0,600]]},
        "components":[], "onboard_features":[
        {"kind":"ic_chip","package":{"form":"qfp","pins":208,"body_mm":[28,28],"span_mm":[30.6,30.6],"pitch_mm":0.5},
         "polygon_px":[[40,195],[360,195],[360,205],[40,205]]},
        {"kind":"ic_chip","rotation":90,"package":{"form":"dip","pins":40,"body_mm":[52,13.8],"span_mm":[52,15.24],"pitch_mm":2.54},
         "polygon_px":[[350,100],[650,100],[650,300],[350,300]]}
    ]})";
    if (file.write(json)!=json.size()) return false;
    file.close();
    Layout board;
    QString error;
    if (!readLayout(file.fileName(),"test",board,error) || board.components.size()!=2) return false;
    const auto qfp=board.components[0].footprint.boundingRect();
    const auto dip=board.components[1].footprint.boundingRect();
    return qfp.center()==QPointF(200,200) && dip.center()==QPointF(500,200) &&
           qFuzzyCompare(qfp.width(),122.4) && qFuzzyCompare(qfp.height(),122.4) &&
           qFuzzyCompare(dip.width(),60.96) && qFuzzyCompare(dip.height(),208.);
}

static bool
checkPgaLayout()
{
    QTemporaryFile file;
    if (!file.open()) return false;
    const QByteArray json=R"({"schema_version":3,"machine_id":"test","components":[
        {"kind":"cpu_socket3","rotation":270,"polygon_px":[[0,0],[62,0],[62,52],[0,52]]},
        {"kind":"cpu_pga132","polygon_px":[[70,0],[109,0],[109,39],[70,39]]},
        {"kind":"fpu_pga68","polygon_px":[[0,60],[30,60],[30,90],[0,90]]},
        {"kind":"socket_pga","polygon_px":[[40,60],[65,60],[65,85],[40,85]],
         "pga":{"grid":9,"depth":2,"contacts":55,"missing":[[0,0]]}}
    ]})";
    if (file.write(json)!=json.size()) return false;
    file.close();
    Layout board;
    QString error;
    if (!readLayout(file.fileName(),"test",board,error) || board.components.size()!=4 ||
        board.components[0].rotation!=270 || board.components[1].type!=Part::Cpu ||
        board.components[2].type!=Part::Header || board.components[3].type!=Part::Header)
        return false;
    auto grid=board.components[3].package.value("pga").toObject();
    QImage image(250,250,QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    if (!ProcessorArt::Early::measuredPga(p,image.rect(),grid)) return false;
    grid.insert("grid",100000);
    return !ProcessorArt::Early::measuredPga(p,image.rect(),grid);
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
checkExpansionBoards(const QDir &directory)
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
        if (!readLayout(directory.filePath(name + ".json"), name, board, error)) {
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
    const auto findPart = [&](const QString &kind) -> const Component * {
        for (const auto &part : board.components) {
            if (part.kind == kind)
                return &part;
        }
        return nullptr;
    };
    if (name == "5ax" && (!findPart("chipset_northbridge") || !findPart("chipset_southbridge")))
        return false;
    if (name == "bp6" || name == "p2bls" || name == "cuv4xls" || name == "p3bf" || name == "optiplexgx1") {
        const auto *north = findPart("chipset_northbridge");
        if (!north || !north->hasHeatsink())
            return false;
    }
    if (name == "ibmat" || name == "hot433a") {
        const auto *rtc = findPart("rtc_cmos");
        if (!rtc || rtc->package.value("integrated_battery").toBool() != (name == "hot433a"))
            return false;
    }
    if (name == "m5ata") {
        for (int mb : {8, 24, 32, 96, 128, 192, 256}) {
            const auto plan = Memory::populate(board, name, CPU_PKG_SOCKET5_7, mb*1024, 262144);
            if (plan.totalKiB != mb*1024 || !plan.fitted) return false;
            for (int i = 0; i < plan.capacityKiB.size(); ++i) {
                if (!plan.capacityKiB[i]) continue;
                if (board.components[i].kind.startsWith("ram_dimm") != (mb <= 128)) return false;
            }
        }
    }
    if (name == "ibmpc" && Memory::populate(board, name, CPU_PKG_8088, 48, 64).fitted != 18)
        return false;
    if (name == "ibmat" && Memory::populate(board, name, CPU_PKG_286, 256, 512).fitted != 18)
        return false;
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
    if (!checkChipLayout()) {
        qWarning() << "Invalid IC package import";
        return 1;
    }
    if (!checkComponentMetadata()) {
        qWarning() << "Invalid component metadata or legacy layout conversion";
        return 1;
    }
    if (!checkPackageScale()) {
        qWarning() << "Physical IC dimensions changed";
        return 1;
    }
    if (!checkPgaLayout()) {
        qWarning() << "Invalid PGA socket import";
        return 1;
    }
    if (!checkPciDefaults()) {
        qWarning() << "Incorrect PCI voltage default or override";
        return 1;
    }
    const QDir directory(QString::fromLocal8Bit(argv[1]));
    const auto pack = QString::fromLocal8Bit(argv[2]);
    if (!QResource::registerResource(pack) || !checkCardEdges()) {
        qCritical() << "Expansion card footprint or exposed contacts";
        return 1;
    }
    if (!checkCardModels()) {
        qCritical() << "Expansion card model or edge geometry";
        return 1;
    }
    if (!checkTemplates()) { qWarning() << "Invalid board template"; return 1; }
    if (!checkArt() || !checkFpuArt() || !checkPopulation() || !checkBatteryArt() || !checkBoardArt() || !checkTraces() || !checkExpansionBoards(directory)) {
        qWarning() << "Invalid expansion artwork or resource lifetime" << pack;
        return 1;
    }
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
