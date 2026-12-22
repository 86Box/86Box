/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainterPath>

namespace ProcessorArt {
inline void paintEarly(QPainter &p, const Model &m, const QString &id,
                       const QString &vendor, const QString &variant = {}, PackageRotor *rotor = nullptr)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const double w=m.w, h=m.h, b=m.body;
    const bool plcc=m.style==Plcc, zif=m.style==Zif, flat=m.style==Flat;
    const bool amd=vendor=="AMD", cyrix=vendor=="Cyrix", intel=vendor=="Intel";
    const QColor black("#111216"), graphite("#343436"), silver("#b2b5b4"),
        white("#f4f0db"), cream("#dfd5ba"), bronze("#897859"), gold("#dea951");
    auto sheen=[](QRectF r, QColor c, bool vertical=false) {
        QLinearGradient g(r.topLeft(),vertical?r.bottomLeft():r.bottomRight());
        g.setColorAt(0,c.lighter(138));g.setColorAt(.16,c.lighter(111));
        g.setColorAt(.58,c);g.setColorAt(1,c.darker(129));
        return QBrush(g);
    };
    auto panel=[&](QRectF r,QColor c,QColor rim,double radius=.32) {
        p.setBrush(sheen(r,c));p.setPen(QPen(rim,.15));
        p.drawRoundedRect(r,radius,radius);
    };
    auto dot=[&](double x,double y,double radius,QColor c,QColor rim) {
        p.setPen(QPen(rim,.13));p.setBrush(c);p.drawEllipse(QPointF(x,y),radius,radius);
    };
    auto lead=[&](QRectF r,QColor c) {
        QLinearGradient g(r.topLeft(),r.bottomLeft());
        g.setColorAt(0,c.darker(137));g.setColorAt(.19,c.lighter(140));
        g.setColorAt(.46,c.darker(115));g.setColorAt(.74,c.lighter(130));
        g.setColorAt(1,c.darker(180));p.fillRect(r,g);
    };
    const bool lightning=flat && (id=="ibm486bl2" || id=="ibm486bl3");
    const auto surface=lightning ? m.surface("bl_qfp",variant)
                                : m.surface(id.startsWith("am486") ? QStringLiteral("am486") : id,variant);
    const auto mark=surface.value("mark").toString();
    if (m.style==Dip) {
        const bool krim=id=="8086_mazovia", ceramic=intel && (variant=="ceramic" || (variant.isEmpty() && id.startsWith("8086")));
        const bool gilded=surface.value("goldLeads").toBool();
        const QColor plating=gilded?gold:silver;
        panel({.13,.14,w-.26,h-.28},graphite,black);
        p.save();p.translate(w/2,h/2);p.rotate(90);
        for (int j=0;j<2;++j) {
            for (int i=0;i<20;++i) {
                const double x=2.54*(i-9.5);
                p.fillRect(QRectF(x-.91,-w/2+.24,1.82,1.9),black);
                lead({x-.35,-w/2+.63,.7,1.4},plating);
                lead({x-.72,-w/2+1.02,1.44,1.36},plating);
            }
            p.rotate(180);
        }
        const QColor face(surface.value("body").toString(ceramic?"#514060":"#29292b"));
        panel({-25,-7,50,14},surface.value("seam").toBool()?silver:face.darker(121),black);
        panel({-24.65,-6.62,49.3,13.24},face,face.darker(132));
        p.setClipRect(QRectF(-25,-7,50,14),Qt::IntersectClip);
        dot(-25,0,surface.contains("cap")?.93:1.55,black,silver.darker(172));
        if (surface.isEmpty() || gilded)
            dot(-22.8,4.7,.63,gilded||ceramic?gold:black,face.darker(138));
        if (krim) {
            for (double s:{-1.,1.}) {
                dot(s*15.3,0,3.8,graphite.darker(126),graphite.lighter(145));
                p.fillRect(QRectF(s*7.7-.64,-7,1.28,14),black);
            }
            panel({-7.15,-6.8,14.3,13.6},graphite,black,.55);
        } else if (surface.contains("cap")) {
            // Centre seal and its narrow connection to the pin-one end.
            const double a=surface.value("capWidth").toDouble()/2;
            const QColor cap(surface.value("cap").toString());
            p.fillRect(QRectF(-23.6,-.18,23.6-a,.36),cap.darker(117));
            if (gilded) dot(-20.3,0,.78,gold,bronze);
            panel({-a-.16,-6.16,2*a+.42,12.58},cap.darker(141),black,.36);
            panel({-a,-6.18,2*a,12.36},cap,cap.lighter(130),.18);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(cap.darker(130),.13));
            p.drawRoundedRect(QRectF(-a+.43,-5.75,2*a-.86,11.50),.39,.39);
        } else if (surface.contains("marks")) {
            for (auto x:surface.value("marks").toArray())
                dot(x.toDouble(),0,1.42,face.darker(143),face.lighter(152));
        } else if (ceramic) {
            panel({-8.1,-6.32,16.3,12.9},black,black,.88);
            panel({-8.1,-6.41,16.1,12.41},QColor("#474241"),black,.8);
        } else {
            dot(21.3,0,1.72,graphite.darker(135),graphite.lighter(132));
        }
        p.restore();p.restore();return;
    }

    const double centerY=packageCenter(m).y();
    if (zif) {
        const bool wide=m.wide486();
        panel({.22,.22,w-.44,h-.44},cream,bronze,1.1);
        panel({1.9,h-w+.17,w-2.7,w-.52},white,bronze,.78);
        panel({1,.94,w-2,7.44},white,bronze,.64);
        for (double x:{3.3,w-9.5}) {
            panel({x,2.26,6.2,3.9},cream.darker(120),bronze);
            lead({x+.2,3.22,5.8,2},silver);
        }
        if (wide && id!="pentium_p24t") {
            p.save();p.translate(w/2,centerY);
            for (const auto &point:Early::pgaContacts(m.pins))
                if (std::max(std::abs(point.x()),std::abs(point.y()))>b/2)
                    dot(-point.x(),-point.y(),.52,bronze.darker(137),cream.darker(121));
            p.restore();
        }
    } else if (plcc) {
        p.save();
        Early::plcc(p,m);
        p.restore();
    } else if (!flat) {
        panel({.18,.18,w-.36,h-.36},QColor("#403f43"),black,.82);
        panel({.7,.7,w-1.4,h-1.4},graphite,black,.66);
    }
    p.save();p.translate(w/2,centerY);
    if (m.style==Pga && m.pins==132 && surface.contains("trace")) {
        // Am386DX on an interposer. Each of the four banks fans out to
        // the carrier vias, leaving the pin-one corner clear.
        const QColor mask(surface.value("body").toString());
        const QColor trace(surface.value("trace").toString());
        panel({-b/2,-b/2,b,b},mask,black,.28);
        for (int side=0;side<4;++side) {
            for (int i=-16;i<=16;++i) {
                const double x=i*.635;
                const double viaX=i*.82, viaY=-17.53;
                const double turn=viaY+std::abs(viaX-x);
                p.setPen(QPen(trace,.14));
                p.drawPolyline(QPolygonF{{x,-14.12},{x,turn},{viaX,viaY}});
                dot(viaX,viaY,.32,mask.darker(223),trace);
                lead({x-.19,-14.3,.38,2.52},silver);
            }
            p.rotate(90);
        }
        panel({-12,-12,24,24},QColor("#242632"),black,.46);
        for (double x:{-9.85,9.85}) for (double y:{-9.85,9.85}) {
            panel({x*1.21-.75,y*1.21-.75,1.5,1.5},black,graphite,.27);
            dot(x,y,.76,black,graphite.lighter(159));
        }
        dot(-9.85,-8.1,.4,silver,graphite);
        p.setPen(Qt::NoPen);
        p.setBrush(cream);
        p.drawPolygon(QPolygonF{{-18,-18},{-16.35,-18},{-18,-16.35}});
        p.restore();p.restore();return;
    }
    // Intel 100-lead bumper PQFP, 0.025" pitch. The guards are moulded
    // into the body and stand 0.010" beyond the ends of the gull wings.
    const bool guarded=flat && m.pins==100;
    if (plcc || flat) {
        const double pitch=plcc ? 1.27 : m.pins==144 ? .65 : .635;
        for (int j=0;j<4;++j) {
            for (int i=0;i<m.pins/4;++i) {
                double x=(i+.5-m.pins/8.)*pitch;
                const double outer=plcc ? b/2+.92 : w/2-(guarded ? .254 : .2);
                const QRectF pad(x-.27*pitch,-outer,.54*pitch,outer-b/2+.35);
                if (guarded) {
                    const QRectF foot(x-.135,-outer,.27,.68);
                    lead(foot,silver);
                    lead(QRectF(x-.155,foot.bottom()-.08,.31,outer-b/2-.3),silver.darker(118));
                } else {
                    if (flat) p.fillRect(pad.adjusted(-.035,-.08,.035,0),graphite);
                    lead(pad,flat ? silver.darker(125) : silver);
                }
            }
            p.rotate(90);
        }
    }
    const bool plastic=flat || plcc;
    const QColor ceramic=amd?QColor("#57495d"):cyrix?QColor("#69516b"):
                         id.startsWith("i386dx")?QColor("#3c4561"):QColor("#75647c");
    const QColor face=surface.contains("body") && !surface.contains("trace")?QColor(surface.value("body").toString()):
                      plastic?QColor("#2b2c2e"):ceramic;
    if (guarded) {
        auto outline=[&](double bevel) {
            const double a=b/2-bevel, t=w/2-bevel;
            QPolygonF ring;
            QTransform turn;
            for (int j=0;j<4;++j) {
                ring+=turn.map(QPolygonF{{a-1.35+bevel,-a},{t-1.54,-t},{t-.82,-t},
                                         {t,-t+.82},{t,-t+1.54},{a,-a+1.35-bevel}});
                turn.rotate(90);
            }
            return ring;
        };
        p.setPen(Qt::NoPen);
        p.setBrush(face.darker(180));
        p.drawPolygon(outline(0));
        p.setBrush(sheen({-w/2,-h/2,w,h},face.lighter(155)));
        p.drawPolygon(outline(.08));
        p.setBrush(sheen({-w/2,-h/2,w,h},face));
        p.drawPolygon(outline(.31));
        for (int j=0;j<4;++j) {
            p.setPen(QPen(face.lighter(188),.08));
            p.drawLine(QPointF(b/2-1.35,-b/2+.27),QPointF(w/2-1.58,-w/2+.27));
            p.rotate(90);
        }
    } else if (!plastic && b>30) {
        // A small bevel identifies the index corner even without printing.
        const double a=b/2,cut=m.pins==132?1.02:1.55;
        QPainterPath outline;
        outline.moveTo(-a,a-cut);
        outline.lineTo(-a,-a);outline.lineTo(a,-a);outline.lineTo(a,a);
        outline.lineTo(-a+cut,a);outline.closeSubpath();
        if (m.pins==132) outline=QTransform().rotate(180).map(outline);
        p.fillPath(outline.translated(.15,.26),QColor(21,17,26,135));
        p.fillPath(outline,sheen(outline.boundingRect(),face));
        p.strokePath(outline,QPen(face.darker(193),.17));
        p.setPen(QPen(face.lighter(148),.15));
        p.drawLine(QPointF(-a+.23,-a+.25),QPointF(a-cut-.19,-a+.25));
    } else {
        panel({-b/2+.1,-b/2+.3,b,b},black,black,.6);
        panel({-b/2,-b/2,b,b},face.lighter(143),black,.55);
        panel({-b/2+.32,-b/2+.32,b-.64,b-.64},face,face.darker(124),.38);
    }
    p.scale(b/100,b/100);
    if (guarded) {
        for (double x : {-35.,35.}) for (double y : {-35.,35.}) {
            const double r=x<0 && y<0 ? 4.1 : 6.1;
            dot(x,y+.32,r,face.lighter(155),face.lighter(150));
            dot(x,y,r,face.darker(132),face.darker(204));
        }
    } else if (plastic) {
        if (mark=="centre") {
            dot(0,-45,1.3,silver,graphite);
            dot(0,-36,1.25,black,graphite.lighter(151));
        } else if (mark=="pair") {
            dot(-40,-39,2.4,silver,black);
            for (double x:{-40.,40.}) dot(x,-22,4.8,black,graphite.lighter(135));
        } else if (mark=="single") {
            dot(0,-44,1.65,black,graphite.lighter(169));
        } else {
            dot(plcc?0:-41,-41,3.7,black,QColor("#747375"));
            if (mark=="corners") dot(41,-41,3.1,black,graphite.lighter(147));
            for (double x:{-41.,41.}) dot(x,41,3.1,graphite.darker(118),graphite.lighter(147));
        }
    } else if (mark=="diamond") {
        p.setPen(Qt::NoPen);
        p.setBrush(cream.darker(140));
        p.drawPolygon(QPolygonF{{-46,43},{-43,40},{-40,43},{-43,46}});
    } else if (mark=="ring") {
        dot(-44,44,2.3,face,cream.darker(140));
        dot(-32,27,2.45,silver,graphite);
    } else if (mark!="bare") {
        dot(m.pins==132?46.1:-46.1,m.pins==132?-46.1:46.1,1.35,
            (intel || mark=="circle")?cream:face.darker(135),face.darker(121));
    }
    if (id!="pentium_p24t" && (variant=="fins" || variant=="pins" || surface.contains("sink"))) {
        const bool surround=surface.contains("sink");
        const QColor base(surface.value("sink").toString("#134777"));
        const QColor high(surface.value("highlight").toString("#87bade"));
        const QColor shadow=base.darker(233);
        panel({-47,-47,94,94},base,shadow,1.5);
        auto rib=[&](QRectF r) {
            p.fillRect(r.translated(1.05,1.1),shadow);
            QLinearGradient g(r.topLeft(),r.topRight());
            g.setColorAt(0,high);g.setColorAt(.21,base.lighter(176));
            g.setColorAt(.77,base.lighter(124));g.setColorAt(1,base);
            p.fillRect(r,g);
            p.fillRect(QRectF(r.x(),r.y(),r.width(),.52),high);
        };
        if (variant=="fins" || lightning) {
            for (int i=0;i<16;++i)
                rib({-45.5+i*5.82,-45.5,3.1,89.8});
        } else if (surround) {
            for (int i=-7;i<=7;++i) for (int j=-7;j<=7;++j)
                if (std::max(std::abs(i),std::abs(j))>4)
                    rib({i*6.2-1.6,j*6.2-1.6,3.2,3.2});
            panel({-26.9,-26.9,53.8,53.8},base.lighter(118),shadow,.65);
            dot(-23,23,1.52,cream,shadow);
        } else {
            for (int i=0;i<16;++i)
                for (int j=0;j<16;++j) {
                    if (i>=3 && i<=12 && j>=4 && j<=11) continue;
                    rib({-45.7+i*5.8,-45.7+j*5.8,3.45,3.45});
                }
            panel({-28.7,-23.1,56.5,45.1},QColor("#154e86"),shadow,.8);
        }
    } else if (id=="pentium_p24t") {
        panel({-48,-48,96,96},black,graphite,2);
        for (int i=-10;i<=10;++i)
            p.fillRect(QRectF(i*4.45-1.0,-47,2,94),QColor("#535359"));
        panel({-42,-42,84,84},graphite,black,4);
        for (double x:{-37.,37.}) for (double y:{-37.,37.})
            dot(x,y,2.85,black,silver);
        dot(0,0,39.8,black,silver.darker(145));
        p.save();
        if (rotor) rotor->rotate(p,39.8);
        QPainterPath blade;
        blade.moveTo(-6,-15);
        blade.cubicTo(-16,-20,-16,-28,-14,-35);
        blade.quadTo(-1,-41,13,-35);
        blade.quadTo(4,-27,8,-14);
        blade.closeSubpath();
        const auto finish=CoolingArt::bladeFinish(39.8);
        for (int i=0;i<7;++i) {
            p.fillPath(blade,finish);
            p.rotate(360./7);
        }
        p.restore();
        dot(0,0,17.8,graphite,black);
        dot(0,0,15.3,QColor("#294f85"),silver);
    } else if (m.pins==68 && !plcc && variant=="pga68") {
        panel({-29,-30,58,60},bronze,gold,4);
        panel({-27,-28,54,56},gold,gold.lighter(128),3);
    }
    p.restore();
    if (zif) {
        const double x=m.pins==169?.17:.6;
        panel({x,4,1.37,h-8},silver,bronze,.64);
        p.fillRect(QRectF(x+.32,5,.31,h-11),white);
        panel({x,h-10,1.95,4.3},cream,bronze);
        panel({x,h-5.7,1.69,3.4},silver,bronze,.78);
    }
    p.restore();
}
}
