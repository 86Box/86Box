/* SPDX-License-Identifier: GPL-2.0-or-later
 * Front views drawn in frame coordinates. Sources and estimates in FANS.md.
 */
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QSpinBox>
#include <QVBoxLayout>
#include <cmath>

#include "qt_settings_completer.hpp"
#include "qt_casecooling.hpp"
#include "qt_settingssound.hpp"
#include "ui_qt_settingssound.h"
#include "../storage/physical/physical_storage.h"
extern "C" {
#include <86box/storage_physics.h>
}

namespace {
enum Mount { Square, Open, Clip, Tape, Slot, Twin, Dual, Sprite, Copper, Sink };

struct Shape {
    Mount mount;
    int blades;
    double hub, pitch;
    QColor badge;
};

Shape fanShape(const QByteArray &id, int mm)
{
    if (id.startsWith("sunon-"))
        return {Square, mm <= 30 ? 5 : 7, mm < 40 ? 25. : 21., mm < 40 ? .80 : .82, 0x44484a};
    if (id == "486-clip-1992") return {Clip, 7, 22, .80, 0x56595c};
    if (id == "386-486-tape-1992") return {Tape, 5, 23, .81, 0x35373a};
    if (id == "fanp1003ld") return {Open, 7, 20, .80, 0xdedfdc};
    if (id == "fan370") return {Sink, 11, 19, .83, 0xf0f0ec};
    if (id == "fanp2secc") return {Slot, 7, 23, .80, 0xeeeef1};
    if (id == "p-22a") return {Twin, 7, 21, .80, 0x373c40};
    if (id == "molex-371660003") return {Open, 7, 22, .80, 0xcacbc9};
    if (id == "vantec-gsn-7015") return {Copper, 11, 20, .86, 0x90979b};
    if (id == "delta-afb0612eh") return {Square, 7, 26, 50./60, 0x2e3337};
    if (id == "rotron-su2c1") return {Sprite, 5, 27, .89, 0x363739};
    if (id == "adda-ad0812mx-a70gl") return {Square, 7, 21, 71.5/80, 0x373839};
    if (id == "nmb-3110gl-b4w-b30") return {Square, 7, 24, 71.5/80, 0x191d21};
    if (id.startsWith("eg365p-ve-")) return {Dual, 7, 21, .894, 0x343b3c};
    if (id.startsWith("panaflo-")) return {Square, 7, mm == 120 ? 19. : 22.5, mm == 80 ? 71.5/80 : mm == 92 ? 82.5/92 : .875, 0x242727};
    return {Square, 7, 18, .875, 0x232528};
}

QLinearGradient finish(qreal x, qreal y, qreal w, qreal h, QColor light, QColor dark)
{
    QLinearGradient g(x,y,x+w,y+h);
    g.setColorAt(0,light);
    g.setColorAt(1,dark);
    return g;
}

void rotor(QPainter &p, const Shape &s, QPointF center, double width, bool mounted, double angle=0)
{
    p.save();
    p.translate(center);
    p.scale(width/100, width/100);
    const QColor edge(17,19,21);
    p.setPen(QPen(edge,1));
    p.setBrush(finish(-40,-50,60,100,0x535659,0x171a1d));
    const double pitch = 50*s.pitch;
    if (s.mount == Open) {
        for (int i=0;i<4;i++) {
            p.drawRoundedRect(QRectF(pitch-13,pitch-13,22,22),8,8);
            p.rotate(90);
        }
        p.drawEllipse(QPointF(),50,50);
    } else {
        p.drawRoundedRect(QRectF(-50,-50,100,100),4,4);
    }
    p.setPen(QPen(QColor(102,106,108),1.1));
    p.setBrush(QColor(12,14,16));
    p.drawEllipse(QPointF(),47,47);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(47,51,54));
    for (int i=0;i<4;i++) {
        p.drawRect(QRectF(-3,-46,6,36));
        p.rotate(90);
    }
    // Intake view. The hub badge turns with the blades, the struts stay fixed.
    p.save();
    p.rotate(-angle);
    const double h = s.hub;
    const double bladeWidth = s.blades == 11 ? .69 : s.blades == 5 ? 1.15 : 1.;
    QPainterPath blade;
    blade.moveTo(-5,-h+3);
    blade.cubicTo(-10,-h-2,-12,-35,-16,-41);
    blade.quadTo(-5,-47,13,-43);
    blade.cubicTo(16,-40,14,-h-6,5,-h+2);
    blade.closeSubpath();
    p.setPen(QPen(edge,.8));
    auto g=finish(-14,-38,26,13,0x707479,0x222629);
    g.setColorAt(.42,QColor(70,74,78));
    p.setBrush(g);
    const auto hubTransform = p.worldTransform();
    for (int i=0;i<s.blades;i++) {
        auto transform = hubTransform;
        transform.rotate(360.*i/s.blades+12);
        transform.scale(bladeWidth,1.);
        p.setWorldTransform(transform);
        p.drawPath(blade);
    }
    p.setWorldTransform(hubTransform);
    p.setPen(Qt::NoPen);
    p.setBrush(finish(-h,-h,h,h*2,0x55595b,0x171a1d));
    p.drawEllipse(QPointF(),h,h);
    p.setBrush(s.badge);
    p.drawEllipse(QPointF(),h*.82,h*.82);
    if (s.mount==Slot || s.mount==Sink) {
        p.setPen(QPen(QColor(68,173,196),h*.2));
        p.drawArc(QRectF(-h*.70,-h*.70,h*1.4,h*1.4),30*16,108*16);
        p.drawArc(QRectF(-h*.70,-h*.70,h*1.4,h*1.4),210*16,108*16);
    }
    p.restore();
    const QPen rim(QColor(100,103,103),.9);
    const QPen screw(QColor(131,135,136),1.3);
    p.setBrush(edge);
    for (int i=0;i<4;i++) {
        p.setPen(rim);
        p.drawEllipse(QPointF(pitch,pitch),4.6,4.6);
        if (mounted) {
            p.setPen(screw);
            p.drawLine(QPointF(pitch-2.6,pitch),QPointF(pitch+2.6,pitch));
            p.drawLine(QPointF(pitch,pitch-2.6),QPointF(pitch,pitch+2.6));
        }
        p.rotate(90);
    }
    p.restore();
}

void drawFan(QPainter &p, const QByteArray &id, int mm, double angle=0)
{
    const Shape s=fanShape(id,mm);
    if (s.mount==Dual) {
        rotor(p,s,{-47,0},80,false,angle);
        rotor(p,s,{41,0},92,false,angle);
        return;
    }
    if (s.mount==Square || s.mount==Sprite) {
        rotor(p,s,{},98,false,angle);
        return;
    }
    const bool wide=s.mount==Twin || s.mount==Slot;
    const bool copper=s.mount==Copper;
    double w=wide ? 174 : 96, h=wide ? 84 : 100;
    p.setPen(QPen(QColor(32,34,35),1));
    p.setBrush(s.mount==Slot ? finish(-87,-42,130,100,0xf2f2eb,0x999fa2)
                              : finish(-48,-50,68,85,0x484745,0x1d1d1d));
    p.drawRoundedRect(QRectF(-w/2,-h/2,w,h),2,2);
    if (s.mount!=Slot) {
        for (int i=2;i<w-1;i+=4)
            p.fillRect(QRectF(i-w/2,-h/2+1,2,h-2),copper ? QColor(205,128,75) :
                       s.mount==Sink || s.mount==Open ? QColor(85,89,93) : QColor(177,181,182));
    }
    if (s.mount==Twin) {
        rotor(p,s,{-42,0},78,true,angle);
        rotor(p,s,{42,0},78,true,angle);
    } else if (s.mount==Slot) {
        p.fillRect(QRectF(17,-22,4,44),QColor(106,110,113));
        rotor(p,s,{-26,0},76,true,angle);
    } else {
        if (s.mount!=Tape) {
            p.fillRect(QRectF(-58,-7,116,14),finish(0,-7,0,14,0xd7d8d6,0x737779));
            for (int x : {-56,49}) p.fillRect(QRectF(x,-4,7,8),QColor(41,42,44));
        }
        rotor(p,s,{},s.mount==Clip ? 78 : 88,true,angle);
    }
}

// A shallow three-quarter view separates the vented side from the front panel.
void chassis(QPainter &p, const QByteArray &id)
{
    const bool tower=id=="tower" || id=="damped", dark=id=="damped";
    const double w=tower ? 48 : 110, h=tower ? 83 : 38, d=tower ? 43 : 36;
    const QColor face=dark ? QColor(72,77,82) : QColor(222,218,202);
    p.translate(-(w+d)/2,(h+17)/2);
    p.setPen(QPen(QColor(48,50,53),1));
    if (id=="bench") {
        p.shear(-1,0);
        p.setBrush(QColor(48,102,79));
        p.drawRect(QRectF(0,-38,102,38));
        p.fillRect(QRectF(62,-34,24,24),QColor(225,213,181));
        for (int i=0;i<5;i++) p.fillRect(QRectF(5,-34+6*i,48,3),i<3?Qt::black:Qt::lightGray);
        return;
    }
    p.setBrush(face.lighter(118));
    p.drawPolygon(QPolygonF({{0,-h},{d,-h-17},{w+d,-h-17},{w,-h}}));
    p.setBrush(face.darker(138));
    p.drawPolygon(QPolygonF({{w,0},{w+d,-17},{w+d,-17-h},{w,-h}}));
    for (int i=0;i<9;i++)
        p.drawLine(QPointF(w+6+i*2,-10-i),QPointF(w+6+i*2,-22-i));
    p.setBrush(finish(0,-h,0,h,face.lighter(110),face.darker(108)));
    p.drawRoundedRect(QRectF(0,-h,w,h),2,2);
    const double x=tower ? 4 : w-46;
    for (int i=0;i<(tower?4:2);i++) {
        p.setBrush(face.darker(108));
        p.drawRect(QRectF(x,5-h+9*i,40,8));
        if (i==1) p.fillRect(QRectF(x+5,17-h,26,2),QColor(30,33,34));
    }
    for (int i=0;i<5;i++)
        p.fillRect(QRectF(5,-6-i*2.7,tower ? 36 : 42,1.3),face.darker(210));
    p.setBrush(id=="pb300sx"?QColor(82,120,125):face.darker(128));
    p.drawRoundedRect(QRectF(tower?6:9,tower?-33:-30,10,7),2,2);
    p.fillRect(QRectF(22,-28,4,2),QColor(83,165,83));
}

class Illustration : public QWidget {
public:
    QByteArray id;
    int widthMM=0;
    bool enclosure=false;
    explicit Illustration(QWidget *parent) : QWidget(parent)
    {
        setFixedSize(fontMetrics().height()*7,fontMetrics().height()*5);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(rect().center());
        const double scale=qMin(width()/180.,height()/110.);
        p.scale(scale,scale);
        if (enclosure) chassis(p,id);
        else if (widthMM) drawFan(p,id,widthMM);
        else {
            p.setOpacity(.26);
            rotor(p,fanShape({},80),{},92,false);
        }
    }
};
}

// Socket heatsinks have their own stationary geometry. Only invalidate
// the opaque portion of the fan when its angular position changes.
QRect CoolingArt::paintRotor(QPainter &p, const QRectF &box, const QByteArray &id, int mm, double angle)
{
    if (box.isEmpty() || mm<=0) return {};
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(box.center());
    const double scale=qMin(box.width(),box.height())*.01;
    p.scale(scale,scale);
    const auto shape=fanShape(id,mm);
    rotor(p,shape,{},98,true,angle);
    const QRect moving=scale>=.6 && shape.mount!=Open && shape.mount!=Sprite
                     ? p.worldTransform().mapRect(QRectF(-46,-46,92,92)).toRect() : QRect();
    p.restore();
    return moving;
}

QRect CoolingArt::paint(QPainter &p, const QRectF &box, const QByteArray &id, int mm, double angle)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(box.center());
    const bool wide=id=="p-22a" || id=="fanp2secc" || id.startsWith("eg365p-ve-");
    const double scale=qMin(box.width()/(wide?180.:116.),box.height()/104.);
    p.scale(scale,scale);
    drawFan(p,id,mm,angle);
    // Only the interior of a fully opaque housing may be painted in
    // isolation. A small or open frame needs its backing drawn as well.
    const auto mount=fanShape(id,mm).mount;
    const QRectF interior=wide ? QRectF(-84,-40,168,80) : QRectF(-46,-46,92,92);
    const QRect moving=scale>=.6 && mount!=Sprite && mount!=Dual
                     ? p.worldTransform().mapRect(interior).toRect() : QRect();
    p.restore();
    return moving;
}

QIcon CoolingArt::icon()
{
    QIcon result;
    for (int size : {16,32,48}) {
        QPixmap pix(size,size);
        pix.fill(Qt::transparent);
        QPainter p(&pix);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(size*.5,size*.5);
        p.scale(size/102.,size/102.);
        rotor(p,{Square,5,21,.82,0xb7bdbe},{},98,false);
        result.addPixmap(pix);
    }
    return result;
}

QPair<QByteArray, int> SettingsSound::cpuCooling() const
{
    return {ui->comboFanCpu->currentData().toByteArray(), ui->spinFanCpu->value()};
}

bool SettingsSound::editCooling(QWidget *parent)
{
    QDialog dlg(parent);
    dlg.setObjectName("expansionCooling");
    dlg.setWindowTitle(tr("Case & cooling"));
    dlg.setWindowIcon(CoolingArt::icon());
    auto *page=new QVBoxLayout(&dlg);
    auto *box=new QGroupBox(tr("Case acoustics"),&dlg);
    auto *layout=new QGridLayout(box);
    page->addWidget(box);
    auto *caseView=new Illustration(box);
    caseView->enclosure=true;
    layout->addWidget(caseView,0,0,3,1);
    auto *cases=new QComboBox(box);
    auto *acoustics=new QComboBox(box);
    cases->setObjectName("coolingCase");
    acoustics->setObjectName("coolingAcoustics");
    const QByteArray current=storage_case_name(ui->comboBoxStorageCase->currentData().toUInt());
    for (int i=0;i<ui->comboBoxStorageCase->count();++i) {
        const QByteArray name=storage_case_name(ui->comboBoxStorageCase->itemData(i).toUInt());
        if (!name.contains('-'))
            cases->addItem(ui->comboBoxStorageCase->itemText(i),name);
    }
    cases->setCurrentIndex(cases->findData(current.split('-').first()));
    acoustics->addItem(tr("Direct"),QByteArray());
    acoustics->addItem(tr("Room reflections"),QByteArray("-room"));
    acoustics->addItem(tr("Desk coupling and room reflections"),QByteArray("-coupled"));
    int room=current.endsWith("-coupled") ? 2 : current.endsWith("-room") ? 1 : 0;
    auto updateCase=[&] {
        caseView->id=cases->currentData().toByteArray();
        caseView->update();
        const bool closed=caseView->id!="bench";
        acoustics->setEnabled(closed);
        acoustics->setCurrentIndex(closed ? room : 0);
    };
    connect(cases,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,updateCase);
    connect(acoustics,QOverload<int>::of(&QComboBox::activated),&dlg,[&](int i){room=i;});
    updateCase();
    auto label=[](const QString &text,QWidget *buddy) {
        auto *l=new QLabel(text,buddy->parentWidget());
        l->setBuddy(buddy);
        return l;
    };
    layout->addWidget(label(tr("Enclosure"),cases),0,1);
    layout->addWidget(cases,0,2);
    layout->addWidget(label(tr("Environment"),acoustics),1,1);
    layout->addWidget(acoustics,1,2);
    auto *speaker=new QComboBox(box);
    speaker->setObjectName("coolingSpeaker");
    speaker->setModel(ui->comboBoxSpeakerProfile->model());
    speaker->setCurrentIndex(ui->comboBoxSpeakerProfile->currentIndex());
    speaker->setEnabled(ui->comboBoxSpeakerProfile->isEnabled());
    auto *speakerLabel=label(tr("PC speaker"),speaker);
    speakerLabel->setEnabled(speaker->isEnabled());
    layout->addWidget(speakerLabel,2,1);
    layout->addWidget(speaker,2,2);
    layout->setColumnStretch(2,1);

    auto *fans=new QGroupBox(tr("Cooling fans"),&dlg);
    auto *rows=new QGridLayout(fans);
    rows->setColumnStretch(1,1);
    page->addWidget(fans);
    QComboBox *source[]={ui->comboFanCpu,ui->comboFanPsu,ui->comboFanCase};
    QSpinBox *speed[]={ui->spinFanCpu,ui->spinFanPsu,ui->spinFanCase};
    QLabel *titles[]={ui->labelFanCpu,ui->labelFanPsu,ui->labelFanCase};
    QComboBox *model[PS_FAN_COUNT];
    QSpinBox *rpm[PS_FAN_COUNT];
    const int first=ui->comboFanCpu->isHidden() ? PS_FAN_PSU : PS_FAN_CPU;
    auto *control=new QComboBox(fans);
    if (first!=PS_FAN_CPU) control->hide();
    control->setObjectName("coolingControl");
    control->setModel(ui->comboFanControl->model());
    control->setCurrentIndex(ui->comboFanControl->currentIndex());
    control->setToolTip(ui->comboFanControl->toolTip());
    for (int i=first;i<PS_FAN_COUNT;i++) {
        int row=(i-first)*3;
        auto *view=new Illustration(fans);
        auto *picker=model[i]=new QComboBox(fans);
        auto *spin=rpm[i]=new QSpinBox(fans);
        picker->setObjectName(QStringLiteral("coolingFan%1").arg(i));
        spin->setObjectName(QStringLiteral("coolingRpm%1").arg(i));
        spin->setAccessibleName(titles[i]->text()+tr(" RPM"));
        spin->setRange(1,speed[i]->maximum());
        spin->setSingleStep(speed[i]->singleStep());
        spin->setSuffix(speed[i]->suffix());
        spin->setValue(speed[i]->value());
        picker->addItem(tr("Off"));
        for (int j=0;j<source[i]->count();++j)
            picker->addItem(source[i]->itemText(j),source[i]->itemData(j));
        picker->setCurrentIndex(speed[i]->value() ? 1+source[i]->currentIndex() : 0);
        auto update=[=](bool changed) {
            const bool enabled=picker->currentIndex()>0;
            view->id=picker->currentData().toByteArray();
            const auto *profile=ps_fan_profile_find(i,view->id.constData());
            view->widthMM=enabled ? (profile ? profile->width_mm : i==0 ? 50 : i==1 ? 80 : 92) : 0;
            view->update();
            spin->setEnabled(enabled);
            spin->setSpecialValueText(enabled ? QString() : tr("Off"));
            if (!enabled) spin->setValue(1);
            else if (changed && profile) spin->setValue(profile->rpm);
            else if (changed && spin->value()==1) spin->setValue(i==0 ? 4500 : 2400);
            if (i==PS_FAN_CPU) control->setEnabled(enabled);
        };
        connect(picker,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,[update]{update(true);});
        update(false);
        auto *name=label(titles[i]->text(),picker);
        auto font=name->font();
        font.setBold(true);
        name->setFont(font);
        rows->addWidget(view,row,0,3,1);
        rows->addWidget(name,row,1);
        rows->addWidget(picker,row+1,1);
        rows->addWidget(spin,row+1,2);
        if (i==PS_FAN_CPU) {
            auto *line=new QHBoxLayout;
            line->addWidget(label(ui->labelFanControl->text(),control));
            line->addWidget(control,1);
            rows->addLayout(line,row+2,1,1,2);
        }
    }
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dlg);
    page->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    if (dlg.exec()!=QDialog::Accepted) return false;
    const auto selected=cases->currentData().toByteArray()+acoustics->currentData().toByteArray();
    for (int j=0;j<ui->comboBoxStorageCase->count();++j)
        if (selected==storage_case_name(ui->comboBoxStorageCase->itemData(j).toUInt()))
            ui->comboBoxStorageCase->setCurrentIndex(j);
    for (int i=first;i<PS_FAN_COUNT;i++) {
        source[i]->setCurrentIndex(qMax(0,model[i]->currentIndex()-1));
        speed[i]->setValue(model[i]->currentIndex() ? rpm[i]->value() : 0);
    }
    ui->comboBoxSpeakerProfile->setCurrentIndex(speaker->currentIndex());
    ui->comboFanControl->setCurrentIndex(control->currentIndex());
    return true;
}
