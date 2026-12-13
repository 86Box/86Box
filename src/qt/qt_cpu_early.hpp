/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainterPath>

namespace ProcessorArt {
inline void paintEarly(QPainter &p, const Model &m, const QString &id,
                       const QString &vendor, const QString &variant = {})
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
    if (m.style==Dip) {
        const bool krim=id=="8086_mazovia", ceramic=intel && (variant=="ceramic" || (variant.isEmpty() && id.startsWith("8086")));
        panel({.13,.14,w-.26,h-.28},graphite,black);
        p.save();p.translate(w/2,h/2);p.rotate(-90);
        for (int j=0;j<2;++j) {
            for (int i=0;i<20;++i) {
                const double x=2.54*(i-9.5);
                p.fillRect(QRectF(x-.91,-w/2+.24,1.82,1.9),black);
                lead({x-.35,-w/2+.63,.7,1.4},silver);
                lead({x-.72,-w/2+1.02,1.44,1.36},silver);
            }
            p.rotate(180);
        }
        panel({-25,-7,50,14},ceramic?QColor("#473858"):graphite,black);
        panel({-24.65,-6.62,49.3,13.24},ceramic?QColor("#514060"):QColor("#29292b"),graphite);
        p.setClipRect(QRectF(-25,-7,50,14),Qt::IntersectClip);
        dot(-25,0,1.55,black,silver.darker(172));
        dot(-22.8,4.7,.76,ceramic?gold:black,graphite.lighter(151));
        if (krim) {
            for (double s:{-1.,1.}) {
                dot(s*15.3,0,3.8,graphite.darker(126),graphite.lighter(145));
                p.fillRect(QRectF(s*7.7-.64,-7,1.28,14),black);
            }
            panel({-7.15,-6.8,14.3,13.6},graphite,black,.55);
        } else if (ceramic) {
            panel({-8.1,-6.32,16.3,12.9},black,black,.88);
            panel({-8.1,-6.41,16.1,12.41},QColor("#474241"),black,.8);
        } else {
            dot(21.3,0,1.72,graphite.darker(135),graphite.lighter(132));
        }
        p.restore();p.restore();return;
    }

    const double centerY=zif?h-(w-b)/2-b/2:h/2;
    if (zif) {
        const bool three=m.pins==237;
        panel({.22,.22,w-.44,h-.44},cream,bronze,1.1);
        panel({1.9,8.75,w-2.7,w-.25},white,bronze,.78);
        panel({1,.94,w-2,7.44},white,bronze,.64);
        for (double x:{3.3,w-9.5}) {
            panel({x,2.26,6.2,3.9},cream.darker(120),bronze);
            lead({x+.2,3.22,5.8,2},silver);
        }
        if (three && id!="pentium_p24t") {
            p.save();p.translate(w/2,centerY);
            for (int j=0;j<4;++j) {
                for (int i=-9;i<9;++i) dot(i*2.54,-22.86,.52,bronze.darker(137),cream.darker(121));
                p.rotate(90);
            }
            p.restore();
        }
    } else if (!flat) {
        panel({.18,.18,w-.36,h-.36},QColor("#403f43"),black,.82);
        panel({.7,.7,w-1.4,h-1.4},graphite,black,.66);
    }
    p.save();p.translate(w/2,centerY);
    if (plcc || flat) {
        const double pitch=plcc?1.27:m.pins==132?.635:m.pins==144?.65:.8;
        for (int j=0;j<4;++j) {
            for (int i=0;i<m.pins/4;++i) {
                double x=(i+.5-m.pins/8.)*pitch;
                if (plcc) p.fillRect(QRectF(x-.46,-w/2+1.15,.92,1.48),black);
                const double outer=w/2-(plcc?1.28:.2);
                lead({x-.27*pitch,-outer,.54*pitch,outer-b/2+.35},silver);
            }
            if (plcc) panel({-w/2+.65,-w/2+.65,2.65,2.65},black,graphite,.78);
            p.rotate(90);
        }
    }
    const bool plastic=flat || plcc;
    const QColor ceramic=amd?QColor("#57495d"):cyrix?QColor("#69516b"):
                         id.startsWith("i386dx")?QColor("#3c4561"):QColor("#75647c");
    const QColor face=plastic?QColor("#2b2c2e"):ceramic;
    panel({-b/2+.1,-b/2+.3,b,b},black,black,.6);
    panel({-b/2,-b/2,b,b},face.lighter(143),black,.55);
    panel({-b/2+.32,-b/2+.32,b-.64,b-.64},face,face.darker(124),.38);
    p.scale(b/100,b/100);
    if (plastic) {
        dot(plcc?0:-41,-41,3.7,black,QColor("#747375"));
        for (double x:{-41.,41.}) dot(x,41,3.1,graphite.darker(118),graphite.lighter(147));
    } else {
        dot(-46.1,46.1,1.35,intel?cream:face.darker(135),face.darker(121));
    }
    if (variant=="fins" || variant=="pins") {
        const QColor base("#134777"),shadow("#071d37"),high("#87bade");
        panel({-47,-47,94,94},base,shadow,1.5);
        auto rib=[&](QRectF r) {
            p.fillRect(r.translated(1.05,1.1),shadow);
            QLinearGradient g(r.topLeft(),r.topRight());
            g.setColorAt(0,high);g.setColorAt(.21,QColor("#4b95cd"));
            g.setColorAt(.77,QColor("#2468a1"));g.setColorAt(1,base);
            p.fillRect(r,g);
            p.fillRect(QRectF(r.x(),r.y(),r.width(),.52),high);
        };
        if (variant=="fins") {
            for (int i=0;i<16;++i)
                rib({-45.5+i*5.82,-45.5,3.1,89.8});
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
        for (int i=0;i<7;++i) {
            QPainterPath blade;blade.moveTo(-6,-15);
            blade.cubicTo(-16,-20,-16,-28,-14,-35);
            blade.quadTo(-1,-41,13,-35);
            blade.quadTo(4,-27,8,-14);blade.closeSubpath();
            p.fillPath(blade,sheen(blade.boundingRect(),QColor("#48494d")));
            p.rotate(360./7);
        }
        dot(0,0,17.8,graphite,black);
        dot(0,0,15.3,QColor("#294f85"),silver);
    } else if (m.pins==68 && !plcc) {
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
