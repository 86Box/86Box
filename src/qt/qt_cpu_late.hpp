/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainterPath>
#include "qt_cpu_socket8.hpp"

// Included after qt_expansion_cpu.hpp's model definitions. All lengths in mm.
namespace ProcessorArt {
namespace K5 {
inline bool matches(const QString &id)
{
    return id=="k5_ssa5" || id=="k5_5k86";
}

inline bool defaultGold(const QString &id)
{
    return id=="k5_5k86";
}

inline void paint(QPainter &p, const QRectF &body, bool capped)
{
    // AMD 18522F, Fig. 43. The index corner is clipped on both 296-pin packages.
    constexpr double cut=1.905; // 0.075 inch at 45 degrees
    const auto index=body.bottomLeft();
    QPainterPath outline;
    outline.moveTo(index+QPointF(0,-cut));
    outline.lineTo(body.topLeft());
    outline.lineTo(body.topRight());
    outline.lineTo(body.bottomRight());
    outline.lineTo(index+QPointF(cut,0));
    outline.closeSubpath();
    p.fillPath(outline.translated(.32,.54),QColor(25,18,26,155));
    QRadialGradient clay(body.topLeft()+QPointF(9,3),body.width()*1.25);
    clay.setColorAt(0,QColor("#80798b"));
    clay.setColorAt(.64,QColor("#665f74"));
    clay.setColorAt(1,QColor("#50495f"));
    p.fillPath(outline,clay);
    p.strokePath(outline,QPen(QColor("#302c39"),.24));
    p.setPen(QPen(QColor(246,236,255,90),.17));
    p.drawPolyline(QPolygonF{index+QPointF(.24,-cut),body.topLeft()+QPointF(.24,.24),
                             body.topRight()+QPointF(-.24,.24)});
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#423c50"));
    p.drawEllipse(index+QPointF(1.8,-2.6),.42,.42);
    if (!capped) return;

    constexpr double slug=31.75; // nominal 1.250 inch square
    const QRectF face(-slug/2,-slug/2,slug,slug);
    const auto rim=face.adjusted(-1,-1,1,1);
    p.fillRect(rim.translated(.32,.54),QColor(36,21,17,135));
    QLinearGradient bevel(rim.topLeft(),rim.bottomLeft());
    bevel.setColorAt(0,QColor("#fff9d8"));
    bevel.setColorAt(.21,QColor("#e4a344"));
    bevel.setColorAt(.62,QColor("#fff2ac"));
    bevel.setColorAt(1,QColor("#bd7525"));
    p.fillRect(rim,bevel);
    p.setBrush(QColor("#fff0b0"));
    p.drawPolygon(QPolygonF{rim.topLeft(),rim.topRight(),face.topRight(),face.topLeft()});
    p.setBrush(QColor("#895321"));
    p.drawPolygon(QPolygonF{rim.bottomLeft(),rim.bottomRight(),face.bottomRight(),face.bottomLeft()});
    QLinearGradient satin(face.topLeft(),face.bottomRight());
    satin.setColorAt(0,QColor("#e2af49"));
    satin.setColorAt(.29,QColor("#ffeb9c"));
    satin.setColorAt(.57,QColor("#f4d276"));
    satin.setColorAt(.88,QColor("#dfad4b"));
    satin.setColorAt(1,QColor("#f4d27c"));
    p.setPen(QPen(QColor("#fff0aa"),.19));
    p.setBrush(satin);
    p.drawRoundedRect(face,.74,.74);
    // Fine brushing is only visible in the enlarged package preview.
    if (p.deviceTransform().mapRect(face).width()>100) {
        for (int i=1;i<100;++i)
            p.fillRect(QRectF(face.left()+.42,face.top()+i*slug/100,slug-.84,.08),
                       QColor(255,255,231,(i*17)%43));
    }
}
} // namespace K5

inline void paintLate(QPainter &p, const Model &m, const QString &id,
                      const QString &vendor, const QString &speed = {}, const QString &variant = {},
                      PackageRotor *rotor = nullptr)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor black("#131519"), ink("#27242b"), light("#f4f2e7"),
        silver("#c9d0d5"), gold("#e3bb63"), ivory("#e6decb"), seam("#8a806e");
    auto box = [&](QRectF r, QBrush b, QColor edge, double rad = .4) {
        p.setPen(QPen(edge,.24));
        p.setBrush(b);
        p.drawRoundedRect(r,rad,rad);
    };
    auto dot = [&](double x,double y,double rad,QColor c) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(QPointF(x,y),rad,rad);
    };
    auto finish = [](QRectF r, QColor c, int gloss) {
        QLinearGradient g(r.topLeft(),r.bottomRight());
        g.setColorAt(0,c.lighter(108));
        g.setColorAt(.19,c.darker(110));
        g.setColorAt(.44,c.lighter(gloss));
        g.setColorAt(.79,c.darker(112));
        g.setColorAt(1,c);
        return QBrush(g);
    };
    const QString raw=speed.simplified();
    QString clockText=raw.section(' ',0,0).section('/',0,0);
    if (clockText.endsWith('A')) clockText.chop(1);
    if (clockText.toDouble()<=0) clockText.clear();
    const double w=m.w, h=m.h;
    const QRectF ext(.2,.2,w-.4,h-.4);
    if (m.style==Cartridge) {
        // View down onto the exposed edge of the card or cartridge.
        const bool bare=id=="celeron_covington";
        box(ext,QColor("#302c29"),black,.9);
        p.translate(0,h);
        p.rotate(-90);
        const QRectF shell(3,1,h-6,w-2);
        box(shell,finish(shell,QColor("#393b41"),135),black,.8);
        p.fillRect(QRectF(5,1.3,h-10,.32),QColor("#888a8d"));
        p.fillRect(QRectF(5,7.3,h-10,1.1),bare ? QColor("#468166") : QColor("#287356"));
        if (variant.startsWith("secc2")) {
            p.fillRect(QRectF(11,6.65,h-22,1.9),QColor("#278263"));
            for (double x:{18.,h/2-9.,h-34.})
                box(QRectF(x,7.15,16,1.6),QColor("#25232b"),black,.18);
            for (int i=0;i<6;++i) {
                box(QRectF(37+i*1.6,7.15,1,1.1),gold,ink,.12);
                box(QRectF(h-47+i*1.6,7.15,1,1.1),gold,ink,.12);
            }
        }
        if (bare) {
            for (int i=0;i<28;++i)
                p.fillRect(QRectF(8+i*4.25,7.45,.58,.48),gold);
            box(QRectF(35,1.6,h-70,5.25),QColor("#264c3b"),black);
        }
        for (double x : {1.,h-10.}) {
            box(QRectF(x,.45,9,w-.9),QColor("#252629"),black);
            box(QRectF(x+1.5,1.75,6,w-3.5),QColor("#48494c"),black);
            for (int i=0;i<3;++i) p.fillRect(QRectF(x+2.25+i*1.8,2.4,.62,5.2),black);
        }
        p.restore();
        return;
    }

    const bool pro=m.pins==387, p5=m.pins==273, k6=id.startsWith("k6"),
        cyrix=vendor=="Cyrix" || id.startsWith("cx6") || id=="mii" || id=="mediagxm",
        mmx=id=="pentium_p55c" || id=="pentium_tillamook",
        via=id=="c3_samuel", celeron=id=="celeron_mendocino";
    const double s=m.body,t=pro?Socket8::packageLength:s, margin=(w-s)*.5, top=h-t-margin;
    if (pro) {
        Socket8::housing(p,m.artwork);
    } else {
        box(ext,finish(ext,ivory,109),seam,1);
        const QRectF hinge(1,.85,w-2,top-1.6);
        box(hinge,finish(hinge,ivory,113),seam,.85);
        for (double x : {2.3,w-10.3}) {
            box(QRectF(x,1.2,8,top-2.4),ivory,seam);
            p.fillRect(QRectF(x+1.3,2.18,5.4,.75),seam);
            p.fillRect(QRectF(x+1.3,2.93,5.4,.4),light);
        }
        const QRectF lever(.18,top-2,1.32,t-1.3);
        box(lever,finish(lever,silver,130),seam,.55);
        box(QRectF(.15,h-9,2,4.25),ivory,seam);
    }
    p.translate(packageCenter(m));
    const QRectF body(-s/2,-t/2,s,t);
    if (K5::matches(id)) {
        K5::paint(p,body,variant.isEmpty() ? K5::defaultGold(id) : variant=="gold");
        p.restore();
        return;
    }
    const auto surface=m.surface(id,variant);
    const bool plastic=(id=="pentium_p54c" && clockText=="200" && variant!="ceramic") || (mmx && variant!="ceramic") || celeron || variant=="ppga";
    const QColor ceramic = surface.contains("body") ? QColor(surface.value("body").toString()) :
        variant=="black"?QColor("#2e292e"):plastic ? QColor("#262427") :
        (variant=="ceramic" && p5) ? QColor("#594e61") :
        p5 ? QColor("#928785") : QColor("#514758");
    box(body.translated(.38,.47),QColor(31,20,15,160),black,.9);
    box(body,finish(body,ceramic,108),black,.75);
    p.fillRect(QRectF(-s/2+.65,-t/2+.24,s-1.3,.28),ceramic.lighter(160));
    if (pro) {
        p.setPen(Qt::NoPen);
        p.setBrush(light);
        p.drawPolygon(QPolygonF{{-s/2+.6,-t/2+.6},{-s/2+2.9,-t/2+.6},{-s/2+.6,-t/2+2.9}});
    } else if (cyrix) {
        p.setPen(Qt::NoPen);
        p.setBrush(gold);
        p.drawPolygon(QPolygonF{{-s/2+.92,t/2-.92},{-s/2+3.1,t/2-.92},{-s/2+.92,t/2-3.1}});
    } else
        dot(-s/2+1.65,t/2-1.65,.72,light);

    auto lid = [&](double width,double height,QColor c,double radius=.65) {
        const QRectF face(-width/2,-height/2,width,height);
        box(face.adjusted(-.65,-.65,.85,1.05),c.darker(175),black,radius+.6);
        box(face.adjusted(-.46,-.46,.46,.46),c.darker(112),c.lighter(138),radius+.3);
        box(face,finish(face,c,123),c.darker(120),radius);
        p.save();
        QPainterPath brushArea;
        brushArea.addRoundedRect(face,radius,radius);
        p.setClipPath(brushArea,Qt::IntersectClip);
        for (int i=1;i<height*2-1;++i) {
            const double y=-height/2+i*.5;
            p.fillRect(QRectF(-width/2+.5,y,width-1,.085),QColor(255,255,255,(i*17)%40));
        }
        p.restore();
    };
    if (id.contains("_od")) {
        // Factory-fitted fan and extruded heat sink on OverDrive modules.
        const double a=s/2-2;
        box(QRectF(-a,-a,a*2,a*2),ink,black);
        for (double x=-a+.7;x<a-.7;x+=2.05)
            p.fillRect(QRectF(x,-a,.85,2*a),QColor("#767a81"));
        dot(0,0,a-.5,QColor("#4b4d50"));
        dot(0,0,a-1.6,black);
        p.save();
        if (rotor) rotor->rotate(p,a-1.6);
        p.scale((a-2)/20,(a-2)/20);
        QPainterPath blade;
        blade.moveTo(6,0);
        blade.cubicTo(10,-6,16,-7,19,-4);
        blade.quadTo(20,0,19,4);
        blade.quadTo(13,1,6,5);
        blade.closeSubpath();
        for (int i=0;i<7;++i) {
            p.setPen(QPen(QColor("#737579"),.24));
            p.setBrush(finish(blade.boundingRect(),QColor("#414348"),126));
            p.drawPath(blade);
            p.rotate(360./7);
        }
        p.restore();
        p.save();
        p.rotate(pro?135:-45);
        for (int i=0;i<3;++i) {
            box(QRectF(-1.6,-a+1,3.2,a-8),QColor("#343339"),ink);
            p.rotate(120);
        }
        p.restore();
        const double hub=a*.52;
        dot(0,0,hub+.5,silver);
        dot(0,0,hub,ink);
    } else if ((p5 && variant!="ceramic") || pro || (variant=="gold" && !cyrix)) {
        if (pro && variant=="black") {
            p.rotate(-90);
            const QRectF face(-31.8,-28.8,63.6,57.6);
            box(face,finish(face,QColor("#29262a"),123),black,1.8);
            for (double x:{-29.8,29.8}) for (double y:{-26.8,26.8}) {
                dot(x,y,.76,black);
                dot(x,y,.41,silver);
            }
        } else if (pro) {
            p.rotate(90);
            for (double y : {-21.,-19.2,19.2,21.})
                for (int i=0;i<5;++i)
                    box(QRectF(-26.45+i*5.15,y-.54,3.55,1.08),gold,ink,.075);
            lid(2.225*25.4,1.30*25.4,QColor("#cba665"));
        } else {
            // A80501 and A80502 have different ceramic margins.
            const double side=p5?38.4:36.4;
            lid(side,side,QColor("#f0cd76"));
        }
    } else if (plastic) {
        // Black PPGA, with a centrally embedded nickel slug.
        // Staggered plated vias around the perimeter and side capacitors.
        for (int i=-18;i<=18;++i)
            for (int j=-18;j<=18;++j)
                if ((i+j)%2==0 && (i*i>196 || j*j>196) && i*i+j*j<600)
                    dot(i*1.27,j*1.27,.39,QColor("#bbb9a1"));
        if (!celeron) for (int side : {-1,1})
            for (double y : {-9.,-4.,4.,9.}) {
                const double x=side*15.25;
                box(QRectF(x-1.05,y-2.15,2.1,4.3),silver,black,.21);
                p.fillRect(QRectF(x-.91,y-1.27,1.82,2.54),QColor("#927e56"));
            }
        lid(celeron?25.9:23.6,celeron?25.9:23.6,celeron?QColor("#b7b3a9"):QColor("#878577"));
    } else if (k6) {
        lid(44,44,QColor("#b3b0a7"),3.65);
        lid(35.3,35.3,QColor("#c1bdb1"),1.75);
    } else if (via) {
        lid(26.65,26.65,gold,1.55);
    } else if (cyrix) {
        const bool original=id=="cx6x86" || id=="cx6x86l";
        const double side=surface.value("capWidth").toDouble(original ? 31.6 : 34.6);
        const QColor cap(surface.value("cap").toString("#dcb261"));
        if (original && variant!="ibm_6x86") {
            for (double x : {-20.2,20.2}) for (double y : {-6.1,6.1}) {
                const QRectF pad(x-1.82,y-1.1,3.64,2.2);
                box(pad,silver,black,.18);
                p.fillRect(pad.adjusted(.62,.07,-.62,-.07),QColor("#665346"));
            }
        }
        // Exposed square flange beneath the rounded stamped top.
        box({-side/2-.58,-side/2-.58,side+1.16,side+1.16},cap.darker(110),black,.16);
        lid(side-.44,side-.44,cap,original?2.45:1.75);
    }
    p.restore();
}
} // namespace ProcessorArt
