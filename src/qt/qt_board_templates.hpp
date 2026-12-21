// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "qt_board_connectors.hpp"
#include "qt_board_profiles.hpp"
#include "qt_expansion_layout.hpp"

namespace Expansion::Templates {

// Millimetres from the rear edge. Keep housings rigid, including all members
// of a memory bank. Only placement preferences may yield to another part.
class Placement {
    QRectF board;
    QPolygonF outline;
    bool rectangular;
    QVector<QRectF> occupied;

public:
    explicit Placement(const Layout &layout) : board(layout.outline.boundingRect()), outline(layout.outline),
        rectangular(outline==QPolygonF(board) || (outline.size()==4 && outline==QPolygonF(board).mid(0,4))) {
        const double unit=1./layout.modelScale();
        for (const auto &s : layout.connectors)
            reserve(s.footprint.boundingRect(),unit);
        for (const auto &c : layout.components)
            reserve(c.footprint.boundingRect(), (c.type==Part::Cpu ? 5 : 1)*unit);
    }

    void reserve(const QRectF &r, double gap=1) {
        occupied.append(r.adjusted(-gap,-gap,gap,gap));
    }

    void reserveBrackets(const Layout &layout) {
        const double unit=1./layout.modelScale();
        const bool reverse=layout.rear=="right" || layout.rear=="bottom";
        const bool vertical=layout.rear=="top" || layout.rear=="bottom";
        QRectF rail;
        for (const auto &s : layout.connectors) {
            auto lane=s.footprint.boundingRect();
            if (vertical) {
                if (reverse) lane.setBottom(board.bottom());
                else lane.setTop(board.top());
            } else {
                if (reverse) lane.setRight(board.right());
                else lane.setLeft(board.left());
            }
            rail|=lane;
        }
        if (rail.isEmpty()) return;
        const double depth=13*unit;
        if (vertical) {
            if (reverse) rail.setTop(board.bottom()-depth);
            else rail.setBottom(board.top()+depth);
        } else {
            if (reverse) rail.setLeft(board.right()-depth);
            else rail.setRight(board.left()+depth);
        }
        if (vertical) reserve(rail.adjusted(-6*unit,0,6*unit,0),unit);
        else reserve(rail.adjusted(0,-6*unit,0,6*unit),unit);
    }

    bool clear(const QRectF &r) const {
        if (!board.contains(r)) return false;
        for (const auto &other : occupied)
            if (other.intersects(r)) return false;
        return rectangular || QPolygonF(r).subtracted(outline).isEmpty();
    }

    // At the nearest legal position each axis is either at its target,
    // a board limit or the face of a keep-out. No pixel-grid search.
    QRectF take(QSizeF size, QPointF target, bool rotate=false, double gap=1) {
        QRectF best;
        double score=1e12;
        for (int turn=0;turn<=(rotate ? 1 : 0);++turn) {
            if (turn) size.transpose();
            const auto half=QPointF(size.width()/2+gap,size.height()/2+gap);
            const auto limits=board.adjusted(half.x(),half.y(),-half.x(),-half.y());
            if (limits.width()<0 || limits.height()<0) continue;
            const auto x0=qBound(limits.left(),target.x(),limits.right());
            const auto y0=qBound(limits.top(),target.y(),limits.bottom());
            QVector<double> ys={y0};
            for (const auto &r : occupied)
                ys << r.top()-half.y() << r.bottom()+half.y();
            for (double y : ys) {
                const double base=(y-target.y())*(y-target.y())+turn*225.;
                if (y<limits.top() || y>limits.bottom() || base>=score) continue;
                auto test=[&](double x) {
                    const double cost=base+(x-target.x())*(x-target.x());
                    if (cost>=score || x<limits.left() || x>limits.right()) return;
                    // Ignore roundoff where two inflated edges just touch.
                    QRectF box(x-half.x(),y-half.y(),2*half.x(),2*half.y());
                    if (!clear(box.adjusted(.001,.001,-.001,-.001))) return;
                    score=cost;
                    best=QRectF(QPointF(),size);
                    best.moveCenter({x,y});
                };
                test(x0);
                if (base>=score) continue;
                for (const auto &r : occupied) {
                    if (r.bottom()<=y-half.y() || r.top()>=y+half.y()) continue;
                    test(r.left()-half.x());
                    test(r.right()+half.x());
                }
            }
        }
        if (!best.isEmpty()) reserve(best,gap);
        return best;
    }
};

// Voltage planes and switching phases are different properties. Select a
// representative circuit for the whole board, independent of CPU choice.
enum class Supply { Direct, Legacy, Socket7, Pro, Cartridge, Socket370 };
inline QString regulatorFor(Supply family, int low, int high, bool at, const QString &id)
{
    if (family==Supply::Direct || low>=5000) return {};
    if (low==high && low==3300 && !at) return {};
    if (family==Supply::Legacy) return low ? "vrm_linear" : QString();
    if (family==Supply::Cartridge)
        return id=="ax6bc" ? "vrm_slot_long" : "vrm_slot";
    if (family==Supply::Socket370) {
        if (id=="ms6318" || low>=1800) return "vrm_socket";
        return "vrm_dual";
    }
    if (family==Supply::Pro) return "vrm_socket";
    if (low>=3200) return "vrm_linear";
    return low && low<=2200 ? "vrm_split" : "vrm_single";
}

struct Buses {
    int pci;
    bool agp, isa, isa16, vlb, eisa, mca, mca32;
};

// Mirrored PCI and legacy cards can use the same rear opening. Project
// connector centres to the bracket, independently of board rotation. The
// measured shared pairs are 11–16 mm apart, distinct rows add 20.32 mm.
// Preserve surveyed bay IDs and reject ambiguous full-pitch neighbours.
inline void inferSharedBracket(Layout &board)
{
    if (!board.metric && board.pixelsPerMm<=0) return;
    for (const auto &s : board.connectors)
        if (!s.bay.isEmpty()) return;
    const bool reverse=board.rear=="right" || board.rear=="bottom";
    const auto mm=board.modelScale();
    for (auto &pci : board.connectors) {
        if (pci.physical.bus!=Bus::Pci) continue;
        const auto a=pci.footprint.boundingRect();
        const bool upright=a.height()>a.width();
        for (auto &isa : board.connectors) {
            const auto bus=isa.physical.bus;
            if (bus!=Bus::Isa && bus!=Bus::Vlb && bus!=Bus::Eisa) continue;
            const auto b=isa.footprint.boundingRect();
            if (upright!=(b.height()>b.width())) continue;
            const auto delta=a.center()-b.center();
            const auto edge=reverse ? b.bottomRight()-a.bottomRight() : a.topLeft()-b.topLeft();
            const double spacing=qAbs(upright ? delta.x() : delta.y())*mm;
            const double inset=(upright ? edge.y() : edge.x())*mm;
            if (spacing<9 || spacing>17.5 || inset<3 || inset>36) continue;
            pci.bay=isa.bay="bracket."+pci.id;
            return;
        }
    }
}

// Rear board edge to the outside of each moulding (not pin 1).
// The setback is independent of the width of the photographed I/O strip.
inline double rearSetback(Bus bus)
{
    switch (bus) {
        case Bus::Agp: return 62.;
        case Bus::Pci: return 36.;
        case Bus::Isa: case Bus::Vlb: case Bus::Eisa: return 20.;
        default: return 0.;
    }
}

// PCI IDs are persisted by the settings dialog. PCI order is the order of
// PCI_CARD_NORMAL entries, independent of the displayed row or bus address.
inline void expansionRows(Layout &out, const Profile &p, const Buses &b)
{
    const double pitch=b.mca ? 21.59 : p.form==Form::XT && p.bays==5 ? 25.4 : 20.32;
    const int legacy=b.isa || b.isa16 || b.eisa || b.vlb || b.mca;
    const int used=b.pci+int(b.agp);
    const int available=legacy ? std::max(1,(p.riser ? 5 : p.bays)-used) : 0;
    // A full backplane can still have a legacy connector opposite the
    // last PCI connector. Do not invent extra devices to fill a shared bay.
    const bool mixed=b.pci && available && !b.mca;
    const bool shared=mixed && used>=(p.riser ? 5 : p.bays);
    const int rows=used+available-int(shared);
    const double width=p.riser ? rows*pitch+14 : p.width;
    const double bottom=p.riser ? 16. : p.mirrored ? width-196.85-(p.bays-1)*pitch : 13.97;
    const double first=width-bottom-(rows-1)*pitch-(mixed ? 7.62 : 0);
    auto add=[&](const QString &kind, Physical bus, double length,
                 int index=0, double offset=0.) {
        const auto id="bus."+kind+(index ? "."+QString::number(index+1) : QString());
        const double legacyOffset=mixed && out.connectors.size()>=used ? 14.-int(shared)*pitch : 0.;
        const double axis=first+pitch*out.connectors.size()+offset+legacyOffset;
        const double y=p.mirrored ? width-axis : axis;
        const auto rear=rearSetback(bus.bus);
        const QRectF box(rear>0 ? rear : 20.,y-4.5,length,9);
        out.connectors.append({id,kind,{},QPolygonF(box),bus,box.top()});
    };
    if (b.agp) add("agp",{Bus::Agp,32},72,0,2.82);
    for (int i=0;i<b.pci;++i) add("pci",{Bus::Pci,32,V50},86,i);
    // Remaining legacy positions are estimates. A VL extension and its
    // ISA base are one connector, never two independently usable slots.
    const int vl=b.vlb ? std::min(3,std::max(1,available-1)) : 0;
    int isa8=0, isa16=0;
    for (int i=0;i<available;++i) {
        if (b.mca) add("mca",{Bus::Mca,b.mca32 ? 32 : 16},b.mca32 ? 117 : 78,i);
        else if (i<vl) add("isa_vlb",{Bus::Vlb,32},224,i);
        else if (b.eisa) add("eisa",{Bus::Eisa,32},138,i);
        else if (b.isa16 && !(p.form==Form::AT && !used && i>=6))
            add("isa_16",{Bus::Isa,16},138,isa16++);
        else add("isa_8",{Bus::Isa,8},86,isa8++);
    }
    if (shared) inferSharedBracket(out);
    if (p.riser && rows) {
        auto card=std::make_shared<Layout>();
        card->metric=true;
        card->rear="left";
        card->outline=QPolygonF(QRectF(0,0,b.vlb ? 250 : 174,width));
        card->connectors.swap(out.connectors);
        card->components.append({Part::Header,"riser_link",p.name,
                                 QPolygonF(QRectF(18,width-6,132,5))});
        out.riser=card;
    }
}


// Preserve board orientation, bus order and shared-bay IDs. Determine a rail
// from the median observation, retaining missing positions between sockets.
inline void alignRails(Layout &layout, double isaPitch)
{
    const double unit=1./layout.modelScale();
    const auto bounds=layout.outline.boundingRect();
    if (bounds.isEmpty() || (!layout.metric && layout.pixelsPerMm<=0)) return;
    inferSharedBracket(layout);
    auto family=[](Bus bus) {
        return bus==Bus::Eisa || bus==Bus::Vlb ? Bus::Isa : bus;
    };
    for (auto bus : {Bus::Pci,Bus::Isa,Bus::Mca,Bus::Agp,Bus::Amr,Bus::Cnr,Bus::Acr}) {
        QVector<int> group;
        for (int i=0;i<layout.connectors.size();++i)
            if (family(layout.connectors[i].physical.bus)==bus) group.append(i);
        if (group.isEmpty()) continue;
        const auto first=layout.connectors[group.first()].footprint.boundingRect();
        const bool upright=first.height()>first.width();
        const bool reverse=layout.rear=="right" || layout.rear=="bottom";
        const auto local=[&](QRectF r) { return upright ? QRectF(r.y(),r.x(),r.height(),r.width()) : r; };
        const double pitch=(bus==Bus::Mca ? 21.59 : bus==Bus::Isa ? isaPitch : 20.32)*unit;
        QVector<double> edges, origins, lengths;
        QVector<int> rows;
        double previous=0;
        for (int i : group) {
            const auto &s=layout.connectors[i];
            const auto r=local(s.footprint.boundingRect());
            if (r.width()<=r.height()) break;
            const double center=r.center().y();
            const int row=rows.isEmpty() ? 0 : rows.last()+std::max(1,qRound((center-previous)/pitch));
            rows.append(row);
            previous=center;
            origins.append(center-row*pitch);
            edges.append(reverse ? r.right() : r.left());
            double length=r.width()/unit;
            if (bus==Bus::Isa) length=s.physical.bus==Bus::Vlb ? 224 : s.physical.width==8 ? 86 : 138;
            if (bus==Bus::Mca) length=s.physical.width==32 ? 117 : 78;
            if (bus==Bus::Pci && s.physical.width<=32 && s.kind!="pci_x") length=86;
            if (bus==Bus::Agp && !s.physical.pro) length=72;
            lengths.append(length*unit);
        }
        if (rows.size()!=group.size()) continue;
        auto median=[](QVector<double> &values) {
            std::sort(values.begin(),values.end());
            return (values[values.size()/2]+values[(values.size()-1)/2])/2.;
        };
        const double origin=median(origins);
        const auto area=local(bounds);
        const auto setback=rearSetback(bus);
        const auto edge=setback ? (reverse ? area.right()-setback*unit : area.left()+setback*unit)
                                : median(edges);
        const double longest=*std::max_element(lengths.begin(),lengths.end());
        const double span=rows.last()*pitch;
        if (longest+unit>area.width() || span+10*unit>area.height()) continue;
        const double x=qBound(area.left()+.5*unit,edge-(reverse ? longest : 0),area.right()-longest-.5*unit);
        const double y=qBound(area.top()+5*unit,origin,area.bottom()-span-5*unit);
        Layout obstacles;
        obstacles.outline=layout.outline;
        Placement plan(obstacles);
        for (int i=0;i<layout.connectors.size();++i)
            if (!group.contains(i)) plan.reserve(layout.connectors[i].footprint.boundingRect(),.25*unit);
        for (const auto &part : layout.components)
            if (part.type!=Part::Battery && part.kind!="ic_chip") plan.reserve(part.footprint.boundingRect(),.4*unit);
        // Prefer a small transverse correction over moving the card edge away
        // from the rear bracket. If no complete rail fits, keep the survey.
        bool placed=false;
        for (int step=0;step<=24 && !placed;++step) {
            const double shift=(step%2 ? -1 : 1)*((step+1)/2)*.5*unit;
            for (double dx : {0.,-1.,1.,-2.,2.,-3.,3.}) {
                QVector<QRectF> boxes;
                for (int j=0;j<rows.size();++j) {
                    const double left=x+dx*unit+(reverse ? longest-lengths[j] : 0);
                    const auto box=local({left,y+shift+pitch*rows[j]-4.5*unit,lengths[j],9*unit});
                    if (!plan.clear(box)) break;
                    boxes.append(box);
                }
                if (boxes.size()!=group.size()) continue;
                for (int j=0;j<group.size();++j) {
                    auto &s=layout.connectors[group[j]];
                    s.footprint=QPolygonF(boxes[j]);
                    s.footprint.removeLast();
                    s.transverse=local(boxes[j]).center().y();
                }
                placed=true;
                break;
            }
        }
    }
}

} // namespace Expansion::Templates
