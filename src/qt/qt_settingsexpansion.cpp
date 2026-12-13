/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_settingsexpansion.hpp"
#include "qt_settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>

#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGroupBox>
#include <QHelpEvent>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSet>
#include <QStandardPaths>
#include <QStyle>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QApplication>
#include <QMenu>
#include <QTimer>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QKeyEvent>
#include <QTabBar>
#include <QVariantAnimation>
#include <QGraphicsOpacityEffect>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/cdrom_interface.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/fdc_ext.h>
#include <86box/hdc.h>
#include <86box/isamem.h>
#include <86box/isarom.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/scsi.h>
#include <86box/sound.h>
#include <86box/usb.h>
#include <86box/video.h>
#include <86box/vid_capture.h>
#include <86box/vid_8514a_device.h>
#include <86box/vid_xga_device.h>
#include <86box/vid_ps55da2.h>
#include <86box/isartc.h>
#include <86box/mcamem.h>
#include <86box/midi.h>
#include <86box/snd_mpu401.h>
#include <86box/novell_cardkey.h>
#include <86box/postcard.h>
#include "cpu_table.h"
const char *machine_chipset_description(int m);
}

#include "qt_cpu_appearance.hpp"
namespace {
using Expansion::Bus;
using Expansion::Physical;
using Expansion::Slot;
using DeviceLookup = const device_t *(*)(int);


constexpr int CpuRow = 0;
constexpr int MemoryRow = 1;
constexpr int FirstSlot = 2;

static QString tr(const char *text)
{
    return QCoreApplication::translate("SettingsExpansion", text);
}

static QIcon settingsIcon(const QString &name)
{
    return QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(name));
}

// The regular pages remain the source of device availability, instances
// and pending settings. A checkbox represents a single optional adapter.
enum class Editor { DISPLAY, PORTS, STORAGE, OTHER, SOUND, NETWORK };
struct Control {
    QByteArray name;
    QString category;
    QString icon;
    DeviceLookup lookup = nullptr;
    const device_t *single = nullptr;
    int configured = 0; // Initial value until the corresponding page is constructed.
    Editor editor;
};

static QVector<Control> cardControls(int machine)
{
    const bool mca = machine_has_bus(machine, MACHINE_BUS_MCA);
    QVector<Control> result = {
        {"comboBoxVideo", tr("Graphics"), "display", video_card_getdevice, nullptr, gfxcard[0], Editor::DISPLAY},
        {"comboBoxVideoSecondary", tr("Graphics"), "display", video_card_getdevice, nullptr, gfxcard[1], Editor::DISPLAY},
        {"checkBoxVoodoo", tr("Graphics"), "display", nullptr, &voodoo_device, voodoo_enabled, Editor::DISPLAY},
        {"checkBoxPowerVR", tr("Graphics"), "display", nullptr, &powervr_pcx_device, powervr_enabled, Editor::DISPLAY},
        {"checkBox8514", tr("Graphics"), "display", nullptr, mca ? &ibm8514_mca_device : &gen8514_isa_device, ibm8514_standalone_enabled, Editor::DISPLAY},
        {"checkBoxXga", tr("Graphics"), "display", nullptr, &xga_device, xga_standalone_enabled, Editor::DISPLAY},
        {"checkBoxDa2", tr("Graphics"), "display", nullptr, &ps55da2_device, da2_standalone_enabled, Editor::DISPLAY},
        {"comboBoxCaptureCard", tr("Video capture"), "display", capture_card_get_device, nullptr, capture_card_type, Editor::DISPLAY},
        {"comboBoxUsbCard", tr("USB"), "usb_port", usb_card_get_device, nullptr, usb_card_type, Editor::PORTS},
        {"comboBoxFD", tr("Floppy controllers"), "floppy_and_cdrom_drives", fdc_card_getdevice, nullptr, fdc_current[0], Editor::STORAGE},
        {"comboBoxCDInterface", tr("CD-ROM interfaces"), "floppy_and_cdrom_drives", cdrom_interface_get_device, nullptr, cdrom_interface_current, Editor::STORAGE},
        {"comboBoxRTC", tr("Clock cards"), "other_peripherals", isartc_get_device, nullptr, isartc_type, Editor::OTHER},
        {"checkBoxPOSTCard", tr("Diagnostics"), "other_peripherals", nullptr, &postcard_device, postcard_enabled, Editor::OTHER},
        {"checkBoxKeyCard", tr("Other peripherals"), "other_peripherals", nullptr, &novell_keycard_device, novell_keycard_enabled, Editor::OTHER},
        {"checkBoxMPU401", tr("MIDI"), "midi", nullptr, mca ? &mpu401_mca_device : &mpu401_device, mpu401_standalone_enable, Editor::SOUND},
    };
    for (int i = 1; i <= 4; ++i) {
        const auto digit = QByteArray::number(i);
        result.append({"comboBoxSoundCard" + digit, tr("Sound"), "sound", sound_card_getdevice, nullptr, sound_card_current[i-1], Editor::SOUND});
        result.append({"comboBoxNIC" + digit, tr("Network"), "network", network_card_getdevice, nullptr, net_cards_conf[i-1].device_num, Editor::NETWORK});
        result.append({"comboBoxHD" + digit, tr("Disk controllers"), "storage_controllers", hdc_get_device, nullptr, hdc_current[i-1], Editor::STORAGE});
        result.append({"comboBoxSCSI" + digit, tr("SCSI controllers"), "scsi_controllers", scsi_card_getdevice, nullptr, scsi_card_current[i-1], Editor::STORAGE});
        result.append({"comboBoxMemExpCard" + digit, tr("Memory"), "isa_memory", mca ? mcamem_get_device : isamem_get_device, nullptr, mca ? mcamem_type[i-1] : isamem_type[i-1], Editor::OTHER});
        result.append({"comboBoxIsaRomCard" + digit, tr("ROM cards"), "isa_memory", isarom_get_device, nullptr, isarom_type[i-1], Editor::OTHER});
    }
    return result;
}

static const device_t *cardAt(QComboBox *combo, const Control &control, int index)
{
    if (!control.lookup || (combo && (index < 0 || !combo->itemData(index).isValid())))
        return nullptr;
    const int value = combo ? combo->itemData(index).toInt() : control.configured;
    const device_t *device = value > 0 ? control.lookup(value) : nullptr;
    if (!device || !device->internal_name || !*device->internal_name || (device->flags & DEVICE_ONBOARD))
        return nullptr;
    const QByteArray id(device->internal_name);
    return id == "internal" || id == "none" || id.contains("_onboard") ? nullptr : device;
}

static QPushButton *configButton(Settings *settings, const QByteArray &binding)
{
    QString suffix = QString::fromLatin1(binding).mid(8); // comboBox or checkBox
    if (suffix.startsWith("NIC"))
        return settings->findChild<QPushButton *>("pushButtonConf" + suffix.mid(3));
    if (suffix.startsWith("HD") || suffix.startsWith("SCSI") || suffix=="FD" || suffix=="CDInterface")
        return settings->findChild<QPushButton *>("pushButton" + suffix);
    return settings->findChild<QPushButton *>("pushButtonConfigure" + suffix);
}

static QByteArray allocationKey(const QString &id)
{
    return "slot_" + QCryptographicHash::hash(id.toUtf8(), QCryptographicHash::Sha256).toHex().left(20);
}

static QVector<qreal> separators(const Physical &type)
{
    switch (type.bus) {
        case Bus::Isa: return type.width == 16 ? QVector<qreal>{.63} : QVector<qreal>{};
        case Bus::Eisa: return {.62};
        case Bus::Pci: {
            const qreal fraction = type.width == 64 ? .665 : 1.;
            QVector<qreal> keys;
            if (type.voltages == Expansion::V33)
                keys.append(.213*fraction);
            if (type.voltages == Expansion::V50)
                keys.append(.787*fraction);
            if (type.width == 64)
                keys.append(.685);
            return keys;
        }
        case Bus::Agp: {
            QVector<qreal> keys;
            const qreal start = type.pro ? .14 : 0.;
            const qreal scale = type.pro ? .67 : 1.;
            if (type.pro)
                keys.append(start);
            if (type.voltages == Expansion::V33)
                keys.append(type.pro ? .385 : .36);
            if (type.voltages == Expansion::V15)
                keys.append(type.pro ? .571 : .64);
            if (type.pro)
                keys.append(start+scale);
            return keys;
        }
        case Bus::Pcie: return {type.width == 1 ? .55 : .13};
        case Bus::Amr: return {.483}; // 11 and 12 positions per side at 1.27 mm pitch.
        case Bus::Mca:
        case Bus::Cnr:
        case Bus::Acr: return {.60};
        default: return {};
    }
}

static QColor assignmentColor(const QByteArray &control)
{
    if (control.startsWith("comboBoxNIC"))
        return QColor(27, 128, 104);
    if (control.startsWith("comboBoxVideo") || control.contains("Voodoo") || control.contains("PowerVR") || control.contains("Capture") || control.contains("8514") || control.contains("Xga") || control.contains("Da2"))
        return QColor(50, 106, 182);
    if (control.startsWith("comboBoxSound") || control.contains("MPU"))
        return QColor(127, 76, 182);
    if (control.startsWith("comboBoxUsb"))
        return QColor(174, 64, 112);
    if (control.startsWith("comboBoxMemExp") || control.startsWith("comboBoxIsaRom"))
        return QColor(124, 98, 56);
    return QColor(182, 91, 29);
}
static void drawSlot(QPainter &ink, QRectF shape, const Physical &type, const QPalette &palette,
                     const QColor &assigned)
{
    if (shape.height() > shape.width()) {
        ink.save();
        ink.translate(shape.center());
        ink.rotate(90);
        drawSlot(ink, {-shape.height()/2, -shape.width()/2, shape.height(), shape.width()},
                 type, palette, assigned);
        ink.restore();
        return;
    }
    if (type.bus == Bus::Vlb && shape.width() >= 26) {
        QRectF primary = shape;
        QRectF extension = shape;
        primary.setRight(shape.left()+shape.width()*.615);
        extension.setLeft(shape.left()+shape.width()*.655);
        drawSlot(ink, primary, {Bus::Isa, 16}, palette, assigned);
        drawSlot(ink, extension, {Bus::Mca, 16}, palette, assigned);
        return;
    }
    const QColor edge = assigned.isValid() ? assigned.darker(155) : QColor(29,48,44);
    const QColor body = assigned.isValid() ? assigned :
        type.bus==Bus::Isa || type.bus==Bus::Mca ? QColor(55,61,65) :
        type.bus==Bus::Agp ? QColor(178,102,47) : QColor(238,232,206);
    ink.setPen(QPen(edge, 1));
    ink.setBrush(body);
    ink.drawRoundedRect(shape, 2, 2);
    QRectF cavity = shape.adjusted(2, 2, -2, -2);
    if (cavity.width() < 8 || cavity.height() < 3)
        return;
    ink.setPen(Qt::NoPen);
    ink.setBrush(assigned.isValid() ? assigned.darker(155) : body.darker(165));
    ink.drawRoundedRect(cavity, 1, 1);
    const auto keys = separators(type);
    const int dots = std::clamp(int(cavity.width()/3), 5, 65);
    QColor pins(244,204,120);
    ink.setBrush(pins);
    for (int i = 0; i < dots; ++i) {
        const qreal fraction = (i+.5)/dots;
        if (std::any_of(keys.cbegin(), keys.cend(), [fraction](qreal key) {
            return std::abs(key-fraction) < .024;
        }))
            continue;
        const auto x = cavity.left()+cavity.width()*fraction;
        ink.drawRect(QRectF(x, cavity.top()+.5, 1, cavity.height()*.24));
        ink.drawRect(QRectF(x, cavity.bottom()-cavity.height()*.24-.5, 1, cavity.height()*.24));
    }
    ink.setBrush(body);
    for (const qreal key : keys)
        ink.drawRect(QRectF(cavity.left()+cavity.width()*key-1.6, cavity.top(), 3.2, cavity.height()));
}


#ifndef EXPANSION_BLOCK_DIAGRAM
static QPointF moveInside(const QRectF &shape, const QRectF &bounds)
{
    return {
        std::clamp(shape.left(), bounds.left(), std::max(bounds.left(), bounds.right()-shape.width()))-shape.left(),
        std::clamp(shape.top(), bounds.top(), std::max(bounds.top(), bounds.bottom()-shape.height()))-shape.top()
    };
}

static QRectF containedSlot(const QRectF &shape, const QPainterPath &board, const QRectF &bounds)
{
    const auto contains = [&board](const QRectF &area) {
        return board.contains(area.adjusted(-2, -2, 2, 2));
    };
    if (contains(shape))
        return shape;

    // Board cutouts can bisect a housing's optical projection. Keep the whole
    // connector glyph and choose the closest interior position to its center.
    for (qreal scale : {1., .80, .60, .40}) {
        QRectF candidate(QPointF(), shape.size()*scale);
        candidate.moveCenter(shape.center());
        candidate.translate(moveInside(candidate, bounds));
        if (contains(candidate))
            return candidate;
        QRectF best;
        qreal bestDistance = std::numeric_limits<qreal>::max();
        auto consider = [&](qreal x, qreal y) {
            candidate.moveTo(x, y);
            const QPointF delta = candidate.center()-shape.center();
            const qreal distance = QPointF::dotProduct(delta, delta);
            if (distance < bestDistance && contains(candidate)) {
                best = candidate;
                bestDistance = distance;
            }
        };
        const qreal right = std::max(bounds.left(), bounds.right()-candidate.width());
        const qreal bottom = std::max(bounds.top(), bounds.bottom()-candidate.height());
        for (qreal y = bounds.top(); ; y = std::min(y+5, bottom)) {
            for (qreal x = bounds.left(); ; x = std::min(x+5, right)) {
                consider(x, y);
                if (x == right)
                    break;
            }
            if (y == bottom)
                break;
        }
        if (!best.isEmpty())
            return best;
    }
    return {};
}

// Normalized top views. Keep leads, substrate and moulding inside the measured
// footprint so changing the package never changes the selection rectangle.
static void drawLogic(QPainter &p, const Expansion::Component &part, const QRectF &box)
{
    const auto form = part.package.value("form").toString(part.model);
    const bool quad = form.contains("qfp", Qt::CaseInsensitive);
    p.translate(box.topLeft());
    p.scale(box.width()/100., box.height()/100.);
    p.setPen(Qt::NoPen);
    const QColor shadow("#11151a");
    if (quad) {
        // The DEC 21150 uses a 208-lead PQFP. Keep the four combs as
        // batched primitives, with a bright toe and a shaded gull-wing bend.
        const int count = std::clamp(part.package.value("pins").toInt(128)/4, 4, 80);
        const qreal pitch = 78./count;
        QRectF leads[80];
        for (int i = 0; i < count; ++i)
            leads[i] = {11+(i+.19)*pitch, .4, .62*pitch, 7.7};
        QLinearGradient tin(0,0,0,8);
        tin.setColorAt(0, QColor("#9da3a0"));
        tin.setColorAt(.19, QColor("#faf7e9"));
        tin.setColorAt(.44, QColor("#757b80"));
        tin.setColorAt(.72, QColor("#e3e5e3"));
        tin.setColorAt(1, QColor("#62666d"));
        p.setBrush(tin);
        for (int side = 0; side < 4; ++side) {
            p.fillRect(QRectF(11,2,78,6), QColor("#1a2024"));
            p.drawRects(leads, count);
            p.translate(100,0);
            p.rotate(90);
        }
    } else {
        // Ball-grid interconnects sit under the substrate, with no side pins.
        p.fillRect(QRectF(0,0,100,100), shadow);
        QLinearGradient laminate(0,0,100,100);
        laminate.setColorAt(0, QColor("#426358"));
        laminate.setColorAt(.45, QColor("#182e29"));
        laminate.setColorAt(1, QColor("#304941"));
        p.fillRect(QRectF(1.3,1.3,97.4,97.4), laminate);
        p.setBrush(QColor("#e7bd60"));
        p.drawPolygon(QPolygonF{{2,2},{16,2},{2,16}});
    }

    auto mould = [&](qreal inset, const QBrush &brush) {
        const qreal a = inset, b = 100-inset, cut = quad ? 2. : 10.;
        p.setBrush(brush);
        p.drawPolygon(QPolygonF{{a+cut,a},{b-cut,a},{b,a+cut},{b,b-cut},
                                {b-cut,b},{a+cut,b},{a,b-cut},{a,a+cut}});
    };
    mould(6.7,shadow);
    QLinearGradient rim(12,10,87,90);
    rim.setColorAt(0,QColor("#848589"));
    rim.setColorAt(.48,QColor("#54565b"));
    rim.setColorAt(.52,QColor("#17191c"));
    rim.setColorAt(1,QColor("#0c0d10"));
    mould(7.7,rim);
    QLinearGradient resin(20,8,66,92);
    resin.setColorAt(0,QColor("#424347"));
    resin.setColorAt(.55,QColor("#303136"));
    resin.setColorAt(1,QColor("#222328"));
    mould(10,resin);
    auto recess = [&](qreal x, qreal y, qreal r) {
        p.setBrush(QColor("#606166"));
        p.drawEllipse(QPointF(x,y+.65),r,r);
        p.setBrush(shadow);
        p.drawEllipse(QPointF(x,y),r,r);
        p.setBrush(QColor("#292a2e"));
        p.drawEllipse(QPointF(x,y+.45),r*.79,r*.78);
    };
    recess(19,19,3.8);
    if (quad) {
        for (auto point : {QPointF(82,18), QPointF(82,82), QPointF(18,82)})
            recess(point.x(),point.y(),2.3);
    }
}

static void drawMemory(QPainter &p, const Expansion::Component &part, const QRectF &box)
{
    const bool simm = part.kind.startsWith("ram_simm");
    QColor plastic(part.package.value("colour").toString());
    if (!plastic.isValid())
        plastic = simm ? QColor("#e4d9bf") : QColor("#37383f");
    p.translate(box.center());
    if (box.height() > box.width())
        p.rotate(90);
    const qreal w = std::max(box.width(),box.height());
    const qreal h = std::min(box.width(),box.height());
    p.translate(-w/2,-h/2);
    const qreal end = std::min(w*.055,h*(simm ? .52 : .89));
    const qreal span = w-2*end;
    const auto dark = plastic.darker(175);
    QLinearGradient rail(0,0,0,h);
    rail.setColorAt(0,plastic.lighter(145));
    rail.setColorAt(.18,plastic);
    rail.setColorAt(.84,plastic);
    rail.setColorAt(1,dark);
    p.fillRect(QRectF(0,0,w,h),rail);
    p.fillRect(QRectF(end,h*.3,span,h*.4),dark);
    p.fillRect(QRectF(end,h*.42,span,h*.16),QColor("#141519"));
    const int count = simm ? (part.kind.contains("30") ? 30 : 72) : 84;
    const qreal pitch = span/count;
    QRectF contacts[168];
    for (int i = 0; i < count; ++i) {
        const qreal x = end+(i+.3)*pitch;
        contacts[2*i] = {x,h*.26,.4*pitch,h*.13};
        contacts[2*i+1] = {x,h*.61,.4*pitch,h*.13};
    }
    p.setPen(Qt::NoPen);
    p.setBrush(simm ? QColor("#ede8d7") : QColor("#d8ba81"));
    p.drawRects(contacts,2*count);
    auto key = [&](qreal pos) {
        p.fillRect(QRectF(end+pos*span-h*.085,h*.23,h*.17,h*.54),plastic);
    };
    if (!simm && (part.kind.contains("168") || part.kind=="ram_dimm"))
        key(.18);
    if (part.kind!="ram_simm30")
        key(.5);
    for (qreal x : {0.,w-end}) {
        p.fillRect(QRectF(x,0,end,h),dark);
        p.fillRect(QRectF(x+.07*end,.08*h,.86*end,.84*h),
                   simm ? QColor("#aaa492") : QColor("#eee7d4"));
        p.fillRect(QRectF(x+.14*end,.12*h,.72*end,.12*h),QColor("#fffdf2"));
        p.fillRect(QRectF(x+.21*end,.69*h,.58*end,.09*h),QColor("#938b7c"));
    }
}

static void drawComponent(QPainter &ink, const Expansion::Component &part, const QPolygonF &polygon,
                          const QPalette &palette)
{
    using Expansion::Part;
    const auto box = polygon.boundingRect();
    if (!std::isfinite(box.width()) || !std::isfinite(box.height()) ||
        box.width()>ink.viewport().width()*2 || box.height()>ink.viewport().height()*2)
        return;
    const bool dark = palette.color(QPalette::Base).lightness() < 128;
    QColor edge = dark ? QColor(165,186,192) : QColor(89,107,114);
    QColor fill = dark ? QColor(75,90,98) : QColor(182,197,201);
    if (part.type == Part::Memory) {
        edge = QColor("#121518");
        fill = part.package.value("colour").toString("#36383a");
        if (!fill.isValid()) fill=QColor("#36383a");
    }
    ink.save();
    ink.setPen(QPen(edge,.8));
    ink.setBrush(fill);
    if (part.type==Part::Battery) {
        const double radius=.49*std::min(box.width(),box.height());
        auto center=box.center();
        ink.setPen(QPen(QColor("#272a30"),1));
        ink.setBrush(QColor("#373534"));
        ink.drawEllipse(center,radius,radius);
        QLinearGradient g(box.topLeft(),box.bottomRight());
        g.setColorAt(0,QColor("#90979b"));g.setColorAt(.5,QColor("#f3f4ea"));g.setColorAt(1,QColor("#919496"));
        ink.setBrush(g);ink.drawEllipse(center,radius*.86,radius*.86);
        ink.setPen(QPen(QColor("#656762"),1.1));
        ink.drawLine(center-QPointF(radius*.24,0),center+QPointF(radius*.24,0));
        ink.drawLine(center-QPointF(0,radius*.24),center+QPointF(0,radius*.24));
    } else if (part.type==Part::Chip) {
        drawLogic(ink,part,box);
    } else if (part.type==Part::Memory && part.kind!="ram_dip_socket") {
        drawMemory(ink,part,box);
    } else {
        ink.drawPolygon(polygon);
        QPainterPath clip;
        clip.addPolygon(polygon);
        ink.setClipPath(clip,Qt::IntersectClip);
        if (part.type==Part::Memory && part.kind=="ram_dip_socket") {
            ink.translate(box.center());
            if (box.width()>box.height()) ink.rotate(90);
            double w=std::min(box.width(),box.height()),h=std::max(box.width(),box.height());
            ink.fillRect(QRectF(-w*.26,-h*.4,w*.52,h*.80),QColor("#181d21"));
            for (int j=0;j<8;++j)
                for (auto x:{-w*.42,w*.30})
                    ink.fillRect(QRectF(x,h*((j+.5)/8.-.5)-.55,w*.12,1.1),QColor("#b7aea0"));
        }
    }
    ink.restore();
}


#endif

struct Block {
    QString label, detail, icon;
    int page=-1;
};
}

class ExpansionPreview : public QFrame {
public:
    explicit ExpansionPreview(QWidget *parent) : QFrame(parent)
    {
        setMinimumSize(226,320);
        setObjectName("expansionBoardPreview");
        setAccessibleName(tr("Motherboard diagram"));
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }

    const Expansion::Layout *layout=nullptr;
    QVector<Block> blocks;
    QStringList tips;
    QVector<QColor> occupied;
    int selected=-1, hovered=-1, memoryCount=0;
    bool mainBoard=true;
    unsigned cpuPackage=0;
    QString cpuId,cpuVendor,cpuSpeed;
    QHash<QString,QString> appearances,savedAppearances;
    QPushButton *toggleSocket=nullptr;
    int primary=-1;
    bool socketOnly=false;
    const ProcessorArt::Model &modelFor(const Expansion::Component &part) const
    {
        return ProcessorArt::resolve(part.kind,cpuPackage,cpuId);
    }
    std::function<void(int)> select,activate;

    QStringList captions;
    std::function<void(int)> navigate;

    int blockStart() const { return FirstSlot+layout->connectors.size(); }

protected:
#ifndef EXPANSION_BLOCK_DIAGRAM
    // All screen geometry and pointer targets use the same transform.
    void paintEvent(QPaintEvent *) override
    {
        hitAreas.clear();
        if (!layout || layout->outline.size()<3) return;
        hitAreas.resize(tips.size());
        const QRectF bounds=layout->outline.boundingRect();
#ifdef EXPANSION_CALLOUTS
        const QRectF area=QRectF(rect()).adjusted(149,9,-149,-9);
#else
        const QRectF area=QRectF(rect()).adjusted(9,9,-9,-9);
#endif
        if (bounds.isEmpty() || area.isEmpty()) return;
        QTransform placement;
        placement.translate(area.center().x(),area.center().y());
        auto scale=std::min(area.width()/bounds.width(),area.height()/bounds.height());
        placement.scale(scale,scale);
        placement.translate(-bounds.center().x(),-bounds.center().y());
        QPainterPath edge;
        edge.addPolygon(placement.map(layout->outline));
        edge.closeSubpath();
        QPainter ink(this);
        ink.setRenderHint(QPainter::Antialiasing);
        const bool dark=palette().color(QPalette::Base).lightness()<128;
        ink.setPen(QPen(dark ? QColor("#829896") : QColor("#8b9b99"),1.1));
        const QColor pcbColor(layout->pcbColour);
        ink.setBrush(pcbColor.isValid()?pcbColor:QColor("#476b5d"));
        ink.drawPath(edge);
        ink.setClipPath(edge);
        for (int i=0;i<layout->components.size();++i) {
            const auto &part=layout->components[i];
            auto poly=placement.map(part.footprint);
            if (poly.isEmpty()) continue;
            const int row=blockStart()+i;
            QRectF body=poly.boundingRect().intersected(edge.boundingRect());
            if (body.isEmpty()) continue;
            if (part.type==Expansion::Part::Cpu) {
                const auto &model=modelFor(part);
                if (part.kind=="cpu_socket" && layout->metric) {
                    const auto center=body.center();
                    const auto factor=std::min({scale,body.width()/model.w,body.height()/model.h});
                    body.setSize({factor*model.w,factor*model.h});
                    body.moveCenter(center);
                }
                const bool sideways=body.width()>body.height()*1.08 && model.h>model.w;
                QSizeF package(sideways ? model.h : model.w,sideways ? model.w : model.h);
                package.scale(body.size(),Qt::KeepAspectRatio);
                const auto center=body.center();
                body.setSize(package);
                body.moveCenter(center);
                ProcessorArt::draw(ink,body,model,cpuId,cpuVendor,
                                   socketOnly || cpuId.isEmpty() || i!=primary,pcbColor,cpuSpeed,
                                   appearances.value(ProcessorArt::finishKey(cpuId,cpuSpeed)));
            } else drawComponent(ink,part,poly,palette());
            hitAreas[row]=body;
        }
        const auto interior=edge.boundingRect().adjusted(3,3,-3,-3);
        for (int i=0;i<layout->connectors.size();++i) {
            const auto &slot=layout->connectors[i];
            auto body=placement.map(slot.footprint).boundingRect();
            const auto center=body.center();
            if (body.width()>body.height()) body.setHeight(std::max(7.,body.height()));
            else body.setWidth(std::max(7.,body.width()));
            body.moveCenter(center);
            if (!edge.contains(body.adjusted(-2,-2,2,2)))
                body=containedSlot(body,edge,interior);
            if (body.isEmpty()) continue;
            const int row=FirstSlot+i;
            hitAreas[row]=body;
            auto color=occupied.value(i);
            ink.save();
            ink.translate(body.center());
            if (body.height()>body.width()) ink.rotate(90);
            qreal w=std::max(body.width(),body.height()),h=std::min(body.width(),body.height());
            const QRectF socket(-w/2,-h/2,w,h);
            const bool reverse=layout->rear=="right" || layout->rear=="bottom";
            ink.save();
            if (reverse) ink.scale(-1,1);
            drawSlot(ink,socket,slot.physical,palette(),color);
            ink.restore();
            if (color.isValid() && h>=11 && w>60) {
                QFont f=font();
                f.setBold(true);
                f.setPixelSize(std::clamp(int(h)-3,9,13));
                ink.setFont(f);
                const auto badge=socket.adjusted(6,1,-6,-1);
                while (f.pixelSize()>10 && ink.fontMetrics().horizontalAdvance(captions.value(row))>badge.width()-4) {
                    f.setPixelSize(f.pixelSize()-1);
                    ink.setFont(f);
                }
                ink.fillRect(badge,color.darker(110));
                ink.setPen(Qt::white);
                ink.drawText(badge,Qt::AlignCenter,ink.fontMetrics().elidedText(captions.value(row),Qt::ElideRight,int(badge.width())-4));
            }
            ink.restore();
        }
#ifdef EXPANSION_CALLOUTS
        ink.setClipping(false);
        struct Leader { int row; QString text; qreal y; bool slot; };
        QVector<Leader> sides[2];
        labels.fill({},hitAreas.size());
        const QRectF pcb=edge.boundingRect();
        auto mark=[&](int row,int side,QString name,bool connector=false) {
            if (hitAreas[row].isEmpty()) return;
            sides[side].append({row,name,hitAreas[row].center().y(),connector});
        };
        bool memory=false;
        for (int i=0;i<layout->components.size();++i) {
            const auto &part=layout->components[i];
            const int row=blockStart()+i;
            const auto &k=part.kind;
            const auto &name=part.label;
            const int side=hitAreas[row].center().x()>pcb.center().x();
            if (part.type==Expansion::Part::Cpu) {
                QString caption=name.section(" (",0,0);
                const auto &m=modelFor(part);
                if (m.style==ProcessorArt::Dip || m.style==ProcessorArt::Plcc || m.style==ProcessorArt::Pga)
                    caption=QString::fromLatin1(m.key).toUpper();
                else if (caption.isEmpty() || caption=="CPU" || caption==tr("Processor"))
                    caption=tr("Processor");
                if (caption.startsWith("Socket 370 ")) caption=tr("Socket 370 #%1").arg(caption.section(' ',-1));
                mark(row,side,caption);
            } else if (part.type==Expansion::Part::Memory && !memory) {
                memory=true;
                int outer=row;
                for (int j=i+1;j<layout->components.size();++j) {
                    if (layout->components[j].type!=Expansion::Part::Memory) continue;
                    const int other=blockStart()+j;
                    if (side ? hitAreas[other].right()>hitAreas[outer].right() :
                               hitAreas[other].left()<hitAreas[outer].left()) outer=other;
                }
                mark(outer,side,tr("Memory"));
            } else if (part.type==Expansion::Part::Battery) mark(row,side,tr("CMOS battery"));
            else if (k=="rtc_cmos") mark(row,side,tr("RTC / CMOS"));
            else if (k=="chipset_northbridge") mark(row,side,tr("Northbridge"));
            else if (k=="chipset_southbridge") mark(row,side,tr("Southbridge"));
            else if (k=="chipset_generic") mark(row,side,tr("Chipset"));
            else if (!mainBoard && part.type==Expansion::Part::Chip) mark(row,side,name);
        }
        for (int i=0;i<layout->connectors.size();++i) {
            const auto &slot=layout->connectors[i];
            QString type=Expansion::slotName(slot);
            if (slot.physical.bus==Bus::Pci && slot.physical.width==32) type="PCI";
            if (slot.physical.bus==Bus::Isa) type=slot.physical.width==16 ? tr("ISA 16-bit") : tr("ISA 8-bit");
            if (slot.physical.bus==Bus::Vlb) type="ISA + VLB";
            int side=hitAreas[i+FirstSlot].center().x()>pcb.center().x();
            if (hitAreas[i+FirstSlot].width()>hitAreas[i+FirstSlot].height())
                side=layout->rear=="right" ? 1 : 0;
            // A coin cell can sit directly at the end of the AGP socket.
            const auto body=hitAreas[i+FirstSlot];
            auto blocked=[&](int direction) {
                for (int n=blockStart();n<hitAreas.size();++n) {
                    const auto &b=hitAreas[n];
                    if (b.isEmpty() || b.top()>body.center().y() || b.bottom()<body.center().y()) continue;
                    if (direction ? b.left()>=body.right() : b.right()<=body.left()) return true;
                }
                return false;
            };
            if (blocked(side) && !blocked(1-side)) side=1-side;
            mark(i+FirstSlot,side,QString("%1   %2").arg(i+1,2,10,QChar('0')).arg(type),true);
        }
        for (int side : {0,1}) {
            auto &rows=sides[side];
            if (rows.isEmpty()) continue;
            std::stable_sort(rows.begin(),rows.end(),[](const auto &a,const auto &b) {return a.y<b.y;});
            auto labelFont=font();
            labelFont.setPointSizeF(std::max(10.,labelFont.pointSizeF()));
            const int textHeight=QFontMetrics(labelFont).height();
            const int spacing=textHeight+7;
            // Keep the educational legend sparse. Small parts remain
            // interactive even when a crowded edge has no free label lane.
            while (rows.size()*spacing>height()-4) {
                auto i=std::find_if(rows.rbegin(),rows.rend(),[](const auto &r) {return !r.slot;});
                if (i==rows.rend()) break;
                rows.erase(std::prev(i.base()));
            }
            qreal previous=0;
            for (auto &row : rows) {
                row.y=std::max(row.y,previous+spacing);
                previous=row.y;
            }
            previous=height()+spacing*.5-2;
            for (int i=rows.size()-1;i>=0;--i) {
                auto &row=rows[i];
                row.y=std::min(row.y,previous-spacing);
                previous=row.y;
                QRectF body=hitAreas[row.row];
                qreal dir=side?1:-1;
                qreal edgeX=side ? pcb.right():pcb.left();
                qreal anchor=side ? body.right():body.left();
                auto y=body.center().y();
                // Always terminate on the actual component. Draw intervening
                // segments underneath the other components where possible.
                bool focus=row.row==selected || row.row==hovered;
                auto color=focus ? (dark ? QColor("#80caff") : QColor("#095ca3")) :
                    (dark ? QColor("#99b0ae") : QColor("#768983"));
                qreal turn=edgeX+dir*7;
                ink.setBrush(Qt::NoBrush);
                ink.setPen(QPen(color,focus?1.7:1.));
                QPainterPath line;
                line.moveTo(anchor,y);
                line.lineTo(turn,y);
                line.lineTo(turn+dir*12,row.y);
                line.lineTo(turn+dir*21,row.y);
                ink.save();
                auto boardSpace=edge;
                for (const auto &other : hitAreas) {
                    if (other.isEmpty() || other==body || y<other.top()-1 || y>other.bottom()+1) continue;
                    QPainterPath exclude;
                    exclude.addRect(other.adjusted(-1,-1,1,1));
                    boardSpace=boardSpace.subtracted(exclude);
                }
                ink.setClipPath(boardSpace);
                ink.setPen(QPen(pcbColor.lightness()>140?QColor("#493f31"):QColor("#f3ebd8"),focus?1.8:1.));
                ink.drawPath(line);
                ink.restore();
                ink.save();
                QPainterPath outside;
                outside.addRect(rect());
                ink.setClipPath(outside.subtracted(edge));
                ink.drawPath(line);
                ink.restore();
                ink.setBrush(color);
                ink.drawEllipse(QPointF(anchor,y),1.7,1.7);
                QRectF label(side?edgeX+33:3,row.y-textHeight*.5,
                             side?width()-edgeX-36:edgeX-36,textHeight);
                labels[row.row]=label;
                auto f=labelFont;
                f.setBold(focus || !row.slot);
                ink.setFont(f);
                ink.setPen(focus ? color : palette().color(QPalette::WindowText));
                ink.drawText(label,Qt::AlignVCenter|(side ? Qt::AlignLeft : Qt::AlignRight),
                    ink.fontMetrics().elidedText(row.text,Qt::ElideRight,label.width()));
            }
        }
#endif
        for (int row : {hovered,selected}) {
            if (row<0 || row>=hitAreas.size() || hitAreas[row].isEmpty()) continue;
            QRectF body=hitAreas[row].adjusted(-1.7,-1.7,1.7,1.7);
            QColor accent=dark ? QColor("#ffcf6a") : QColor("#146cc7");
            ink.setBrush(Qt::NoBrush);
            ink.setPen(QPen(accent,row==selected ? 2 : 1,row==selected ? Qt::SolidLine : Qt::DashLine));
            ink.drawRoundedRect(body,2,2);
        }
    }

    int hit(const QPoint &pos) const
    {
        for (int i=0;i<labels.size();++i)
            if (labels[i].contains(pos)) return i;
        int closest=-1;
        double size=std::numeric_limits<double>::max();
        for (int i=FirstSlot;i<hitAreas.size();++i) {
            const auto &body=hitAreas[i];
            if (body.isEmpty() || !body.adjusted(-1,-1,1,1).contains(pos)) continue;
            if (i<blockStart()) return i;
            if (body.width()*body.height()<size) {
                size=body.width()*body.height();
                closest=i;
            }
        }
        return closest;
    }

#else
    void paintEvent(QPaintEvent *) override
    {
        hitAreas.clear();
        if (!layout) return;
        hitAreas.resize(tips.size());
        QPainter ink(this);
        ink.setRenderHint(QPainter::Antialiasing);
        const QRectF pcb=QRectF(rect()).adjusted(2,2,-2,-2);
        const bool dark=palette().color(QPalette::Base).lightness()<128;
        ink.setBrush(dark ? QColor("#143e38") : QColor("#205e50"));
        ink.setPen(QPen(QColor("#163d37"),1.4));
        ink.drawRoundedRect(pcb,8,8);
        ink.setBrush(Qt::NoBrush);
        ink.setPen(QColor(192,225,199,90));
        ink.drawRoundedRect(pcb.adjusted(6,6,-6,-6),5,5);
        for (auto v : {pcb.topLeft(),pcb.topRight(),pcb.bottomLeft(),pcb.bottomRight()}) {
            auto pos=v+QPointF(v.x()<width()/2 ? 9 : -9,v.y()<height()/2 ? 9 : -9);
            ink.setBrush(palette().color(QPalette::Window));
            ink.setPen(QPen(QColor(213,190,126),2));
            ink.drawEllipse(pos,3.3,3.3);
        }
        auto label=[&](QRectF r,QString text,int size,bool bold,QColor color=Qt::white, int align=Qt::AlignCenter) {
            auto f=font();
            f.setPixelSize(size);
            f.setBold(bold);
            ink.setFont(f);
            ink.setPen(color);
            ink.drawText(r,align,ink.fontMetrics().elidedText(text,Qt::ElideRight,int(r.width())));
        };
        auto zone=[&](int row,QRectF r,QColor bg) {
            if (row<0 || row>=hitAreas.size()) return;
            hitAreas[row]=r;
            bool chosen=row==selected, hot=row==hovered;
            ink.setPen(QPen(chosen ? QColor("#ffda77") : hot ? QColor("#ecfff6") : QColor(196,226,207,110),chosen ? 2.4 : hot ? 1.6 : 1));
            ink.setBrush(chosen ? bg.lighter(124) : hot ? bg.lighter(114) : bg);
            ink.drawRoundedRect(r,4,4);
        };
        const QRectF plane=pcb.adjusted(19,19,-19,-19);
        const qreal left=plane.left(), top=plane.top(), span=plane.width();
        const qreal rail=left+span*.663;
        const qreal head=mainBoard ? std::min(165.,plane.height()*.348) : 0.;
        const qreal start=top+head+(mainBoard ? 15 : 0);
        const qreal pitch=(plane.bottom()-start)/std::max(1,int(layout->connectors.size()));
        const int small=std::clamp(int(width()/42),10,13);
        const QColor white("#e3f3e5"), muted("#bcdecb"), panel("#17493e");
        // Orthogonal bus lines connect functional groups, not PCB traces.
        ink.setBrush(Qt::NoBrush);
        ink.setPen(QPen(QColor("#9ac5a5"),1.2));
        if (mainBoard) {
            ink.drawLine(QPointF(left+12,top+head*.5),QPointF(rail+19,top+head*.5));
            ink.drawLine(QPointF(left+12,top+head),QPointF(left+12,start+pitch*.5));
        }
        ink.drawLine(QPointF(rail,top+12),QPointF(rail,plane.bottom()-10));
        if (mainBoard) {
            const QRectF cpu(left,top,span*.315,head);
            zone(CpuRow,cpu,panel);
            label(cpu.adjusted(0,5,0,0).intersected(QRectF(left,top,span,23)),tr("CPU"),small,true,white);
            qreal size=std::min(cpu.width()-21,head-35);
            QRectF socket(0,0,size,size);
            socket.moveCenter(cpu.center()+QPointF(0,8));
            ink.setPen(QPen(QColor("#ccb787"),1));
            ink.setBrush(QColor("#f5e9c7"));
            ink.drawRoundedRect(socket,2,2);
            ink.setPen(Qt::NoPen);
            ink.setBrush(QColor("#81693d"));
            for (int x=0;x<17;++x) for (int y=0;y<17;++y) {
                if (x==0 && y==0) continue;
                ink.drawEllipse(socket.topLeft()+QPointF((x+1)*size/18,(y+1)*size/18),.85,.85);
            }
            const auto inner=socket.adjusted(size*.19,size*.19,-size*.19,-size*.19);
            ink.setBrush(QColor("#4b5a5b"));
            ink.drawRect(inner);
            ink.setBrush(QColor("#d4c397"));
            ink.drawRect(inner.adjusted(4,4,-4,-4));
            ink.setPen(QPen(QColor("#dae1d7"),2.8));
            ink.drawLine(socket.topRight()+QPointF(4,1),socket.bottomRight()+QPointF(4,-3));
            const QRectF ram(left+span*.315+10,top,span*.348-20,head);
            zone(MemoryRow,ram,panel);
            label({ram.left(),ram.top()+4,ram.width(),20},tr("RAM"),small,true,white);
            const int count=std::clamp(memoryCount,1,12);
            const qreal step=std::min(21.,(ram.width()-14)/count);
            for (int i=0;i<count;++i) {
                const qreal x=ram.center().x()+(i-(count-1)*.5)*step;
                const qreal thick=std::min(12.,step*.73);
                QRectF body(x-thick/2,ram.top()+30,thick,head-43);
                ink.setPen(QPen(QColor("#112e2c"),1));
                ink.setBrush(QColor("#94c4c6"));
                ink.drawRect(body);
                ink.setPen(QPen(QColor("#243f49"),std::max(1.,thick*.38)));
                ink.drawLine(QPointF(x,body.top()),QPointF(x,body.bottom()));
                ink.setPen(Qt::NoPen);
                ink.setBrush(QColor("#e7e5cd"));
                for (auto y : {body.top(),body.bottom()}) ink.drawRect(QRectF(x-thick/2-1,y-2,thick+2,5));
                ink.drawRect(QRectF(x-2,body.center().y()+7,4,2));
            }
        }
        for (int i=0;i<layout->connectors.size();++i) {
            const auto &slot=layout->connectors.at(i);
            qreal cy=start+(i+.5)*pitch;
            QRectF strip(left,cy-pitch*.44,rail-left-10,pitch*.88);
            ink.setPen(QPen(QColor("#91bd99"),1));
            ink.drawLine(QPointF(strip.right(),cy),QPointF(rail,cy));
            zone(i+FirstSlot,strip,panel);
            const auto color=occupied.value(i);
            const auto &type=slot.physical;
            qreal maxWidth=strip.width()-80;
            qreal k=type.bus==Bus::Agp ? .58 : type.bus==Bus::Pci && type.width!=64 ? .72 :
                    type.bus==Bus::Isa && type.width==8 ? .6 : 1.;
            qreal h=std::clamp(pitch*.45,6.,19.);
            QRectF socket(strip.left()+26,cy-h/2,maxWidth*k,h);
            drawSlot(ink,socket,type,palette(),color);
            label({left+3,strip.top(),21,strip.height()},QString::number(i+1),small,true,white);
            auto text=Expansion::slotName(slot).section(" (",0,0);
            if (type.bus==Bus::Isa) text=type.width==16 ? "ISA16" : "ISA8";
            if (type.bus==Bus::Pci) text=type.width==64 ? "PCI64" : "PCI";
            if (type.bus==Bus::Vlb) text="VLB";
            label({strip.right()-53,strip.top(),49,strip.height()},text,small,true,muted);
            if (color.isValid()) {
                auto overlay=socket.adjusted(6,0,-8,0);
                if (overlay.height()>=12) {
                    ink.fillRect(overlay,color.darker(120));
                    label(overlay,captions.value(i+FirstSlot),small,true,Qt::white);
                }
                ink.setBrush(color); ink.setPen(QPen(Qt::white,1));
                ink.drawEllipse(QPointF(socket.right()-4,cy),4.3,4.3);
            }
        }
        const int n=blocks.size();
        const qreal step=std::min(plane.height()/std::max(1,n),mainBoard ? 72. : 105.);
        for (int i=0;i<n;++i) {
            const auto &block=blocks[i];
            QRectF area(rail+10,top+i*step,plane.right()-rail-10,step-6);
            ink.setPen(QPen(QColor("#91bd99"),1));
            ink.drawLine(QPointF(rail,area.center().y()),QPointF(area.left(),area.center().y()));
            zone(blockStart()+i,area,i==0 ? QColor("#243e42") : panel);
            if (i==0 && area.height()>34) {
                ink.setPen(QPen(QColor("#c1cbc4"),1.5));
                for (qreal x=area.left()+8;x<area.right()-5;x+=5)
                    for (auto y : {area.top()+4,area.bottom()-4})
                        ink.drawLine(QPointF(x,y-1),QPointF(x,y+1));
                label(area.adjusted(4,4,-4,-area.height()*.42),block.icon,small,true,muted);
                label(area.adjusted(5,area.height()*.4,-5,-4),block.label,small,true,white);
            } else {
                int side=std::min(18,int(area.height()-6));
                if (side>8) settingsIcon(block.icon).paint(&ink,QRect(int(area.left()+7),int(area.center().y()-side*.5),side,side));
                label(area.adjusted(13+side,0,-3,0),block.label,small,true,white,Qt::AlignLeft|Qt::AlignVCenter);
            }
        }
    }

    int hit(const QPoint &pos) const
    {
        for (int i=0;i<hitAreas.size();++i)
            if (hitAreas[i].contains(pos)) return i;
        return -1;
    }

#endif
    void keyPressEvent(QKeyEvent *e) override
    {
#ifdef EXPANSION_BLOCK_DIAGRAM
        const int first=mainBoard ? 0 : FirstSlot;
#else
        const int first=FirstSlot;
#endif
        if (e->key()==Qt::Key_Up || e->key()==Qt::Key_Left)
            navigate(selected<=first ? tips.size()-1 : selected-1);
        else if (e->key()==Qt::Key_Down || e->key()==Qt::Key_Right)
            navigate(selected<first || selected+1>=tips.size() ? first : selected+1);
        else if (e->key()==Qt::Key_Space || e->key()==Qt::Key_Return || e->key()==Qt::Key_Enter)
            activate(selected);
        else QFrame::keyPressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int row=hit(e->pos());
        if (hovered!=row) {
            hovered=row;
            if (row>=0) setAccessibleDescription(tips.value(row));
            setCursor(row>=0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }

    void leaveEvent(QEvent *) override { hovered=-1; unsetCursor(); update(); }

    void mousePressEvent(QMouseEvent *e) override
    {
        const int row=hit(e->pos());
        if (e->button()==Qt::LeftButton && row>=0 && select) select(row);
        else QFrame::mousePressEvent(e);
    }

    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        const int row=hit(e->pos());
        if (e->button()==Qt::LeftButton && row>=0 && activate) activate(row);
        else QFrame::mouseDoubleClickEvent(e);
    }

private:
    QVector<QRectF> hitAreas;
    QVector<QRectF> labels;

};


class BoardStage : public QFrame {
public:
    ExpansionPreview *diagram=new ExpansionPreview(this);
    QWidget *note=new QWidget(this);
    QVariantAnimation slide;
    QTimer delay;
    QGraphicsOpacityEffect *fade=new QGraphicsOpacityEffect(note);
    QScrollArea *scroll;
    qreal amount=0;
    bool opened=false;
    bool positioning=false;

    explicit BoardStage(QScrollArea *parent) : QFrame(parent),scroll(parent)
    {
        note->setObjectName("expansionNote");
        note->installEventFilter(this);
        note->setGraphicsEffect(fade);
        note->hide();
        delay.setSingleShot(true);
        slide.setDuration(240);
        slide.setEasingCurve(QEasingCurve::InOutCubic);
        connect(&delay,&QTimer::timeout,this,[this]{ reveal(true); });
        connect(&slide,&QVariantAnimation::valueChanged,this,[this](const QVariant &v) {
            amount=v.toReal();
            position();
        });

    }

    bool eventFilter(QObject *obj,QEvent *event) override
    {
        if (obj==note && event->type()==QEvent::MouseButtonRelease &&
            static_cast<QMouseEvent *>(event)->button()==Qt::LeftButton) {
            diagram->navigate(-1);
            diagram->setFocus();
            return true;
        }
        return QFrame::eventFilter(obj,event);
    }

    void reveal(bool visible)
    {
        delay.stop();
        opened=visible;
        if (amount==(visible ? 1. : 0.) && !slide.state()) { position(); return; }
        slide.stop();
        slide.setStartValue(amount);
        slide.setEndValue(visible ? 1. : 0.);
        slide.start();
    }

    void position()
    {
        if (positioning) return;
        positioning=true;
        const auto viewport=scroll->maximumViewportSize();
        const int gutter=scroll->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
        // Reserve scrollbar space in compact windows even when the note
        // is closed. Showing a scrollbar must not resize or shift the PCB.
        const int vw=viewport.width()-(viewport.height()<426 ? gutter : 0);
        const int pad=std::max(285,note->minimumSizeHint().width()+26);
        auto widthForHeight=[this](int h) {
#ifdef EXPANSION_BLOCK_DIAGRAM
            return std::max(444,int(h*1.14));
#else
            auto r=diagram->layout ? diagram->layout->outline.boundingRect() : QRectF();
            // Secondary boards should not expand to fill a motherboard-sized
            // viewport. Cap their scale at about 21 px per 9 mm connector.
            if (!diagram->mainBoard)
                h=std::min(h,18+qRound(r.height()*2.35));
            auto aspect=r.isEmpty()?1.:std::clamp(r.width()/r.height(),.35,2.2);
#ifdef EXPANSION_CALLOUTS
            return std::max(490,int((h-18)*aspect)+298);
#else
            return std::max(226,int((h-18)*aspect)+18);
#endif
#endif
        };
        const bool compact=vw<widthForHeight(viewport.height())+pad;
        const int height=std::max(viewport.height()-(compact ? gutter : 0),410);
        // Fit a landscape motherboard and both text margins before
        // allocating horizontal scroll space for its description.
        const int w=std::min(widthForHeight(height),std::max(540,vw));
        const int origin=std::max(0,(vw-w)/2);
        // Only the diagram and its note live in this canvas. The available
        // blank gutter must fit the whole displacement. Never shrink to fit.
        const bool room=!compact && vw>=w+pad && origin>=pad/2;
        const int left=room ? origin-qRound(amount*pad*.5) : origin;
        const bool show=opened || amount>0;
        const int noteHeight=show ? std::max(height,note->layout()->totalHeightForWidth(pad-18)) : height;
        setMinimumSize(show && !room ? origin+w+pad : w,noteHeight);
        diagram->setGeometry(left,0,w,height);
        note->setGeometry(left+w+12,0,pad-18,noteHeight);
        fade->setOpacity(amount);
        note->setVisible(amount>.001);
        positioning=false;
    }

    void hideEvent(QHideEvent *event) override
    {
        delay.stop();
        slide.stop();
        amount=opened ? 1. : 0.;
        QFrame::hideEvent(event);
    }

    void showEvent(QShowEvent *event) override
    {
        QFrame::showEvent(event);
        position();
    }

    void resizeEvent(QResizeEvent *) override { position(); }
};
namespace {
const QByteArray pciBridge = "dec21150";
const QByteArray isaRiser = "isa_riser";
static bool extender(const QByteArray &id) { return id==pciBridge || id==isaRiser; }

static QString adapterName(const QByteArray &id)
{
    return id==pciBridge ? tr("DEC 21150 PCI bridge") : tr("ISA expansion riser");
}

static Expansion::Component component(Expansion::Part type, QString kind, QString label, QRectF rect)
{
    return {type,kind,label,QPolygonF(rect)};
}

// Secondary boards use their own coordinate plane. Stored IDs cannot
// collide with another secondary board when its tab index changes.
static Expansion::Layout backplane(bool pci, const Physical &host)
{
    Expansion::Layout result;
    result.metric=true;
    int count=pci ? 9 : 8;
    const bool wide=host.width>=16;
    const qreal height=count*20.32+12;
    const qreal length=pci ? 86. : wide ? 132. : 84.;
    const qreal chipX=length+16;
    const qreal chipSize=pci ? 34. : 30.;
    result.outline=QPolygonF(QRectF(0,0,chipX+chipSize+8,height));
    result.components.append(component(Expansion::Part::Chip,"ic_chip",pci ? "DEC 21150" : tr("ISA"),
                                       {chipX,(height-chipSize)/2,chipSize,chipSize}));
    if (pci)
        result.components.last().package = {{"form","pqfp"},{"pins",208}};
    for (int i=0;i<count;i++) {
        const double y=11+20.32*i;
        const QString id=(pci ? "secondary.pci." : "secondary.isa.")+QString::number(i+1);
        result.connectors.append({id,pci ? "pci" : wide ? "isa_16" : "isa_8",{},
            QPolygonF(QRectF(8,y,length,9)),
            pci ? Physical{Bus::Pci,32,host.voltages} : Physical{Bus::Isa,wide ? 16 : 8},y});
    }
    return result;
}

static Expansion::Layout schematicLayout(int machine)
{
    Expansion::Layout result;
    result.metric=true;
    result.outline=QPolygonF(QRectF(0,0,256,216));
    result.components.append(component(Expansion::Part::Cpu,"cpu_socket",tr("Processor"),{31,21,65,65}));
    result.components.append(component(Expansion::Part::Memory,"ram_dimm",tr("System memory"),{164,19,9,142}));
    auto add=[&](QString kind, Physical bus, int length) {
        const auto y=105+20.32*result.connectors.size();
        result.connectors.append({"bus."+kind,kind,{},QPolygonF(QRectF(18,y,length,10)),bus,y});
    };
    if (machine_has_bus(machine,MACHINE_BUS_AGP)) add("agp",{Bus::Agp,32},72);
    if (machine_has_bus(machine,MACHINE_BUS_PCI)) add("pci",{Bus::Pci,32},86);
    if (machine_has_bus(machine,MACHINE_BUS_MCA)) add("mca",{Bus::Mca,machine_has_bus(machine,MACHINE_BUS_MCA32)?32:16},110);
    if (machine_has_bus(machine,MACHINE_BUS_EISA)) add("eisa",{Bus::Eisa,32},132);
    if (machine_has_bus(machine,MACHINE_BUS_VLB)) add("isa_vlb",{Bus::Vlb,32},141);
    if (machine_has_bus(machine,MACHINE_BUS_ISA16)) add("isa_16",{Bus::Isa,16},132);
    else if (machine_has_bus(machine,MACHINE_BUS_ISA)) add("isa_8",{Bus::Isa,8},84);
    return result;
}

// Keep hard contradictions out, including profile-specific width, Pro
// and voltage restrictions. Missing PCI data is clearly flagged separately.
enum class Match { No, BusOnly, Verified };
static Match compatible(const Physical &card, const Physical &socket)
{
    if (Expansion::fits(card,socket)) return Match::Verified;
    if (card.bus!=socket.bus || (card.bus!=Bus::Pci && card.bus!=Bus::Agp)) return Match::No;
    if (card.pro && !socket.pro) return Match::No;
    if (card.width>socket.width && !card.narrower) return Match::No;
    if (card.voltages && socket.voltages && !(card.voltages & socket.voltages)) return Match::No;
    return Match::BusOnly;
}

static QString physicalName(Physical card)
{
    if (card.bus==Bus::Pci && !card.width) return QStringLiteral("PCI");
    Slot s;
    s.physical=card;
    return Expansion::slotName(s);
}

static QString cleanName(QString name)
{
    if (name.startsWith('[') && name.contains("] ")) name=name.mid(name.indexOf("] ")+2);
    return name.simplified();
}
}

SettingsExpansion::SettingsExpansion(Settings *parent) : QWidget(parent), settings(parent)
{
    setObjectName("settingsExpansion");
    auto *page=new QVBoxLayout(this);
    page->setContentsMargins(0,0,0,0);
    auto *bar=new QHBoxLayout;
    summary=new QLabel(this);
    summary->setTextFormat(Qt::PlainText);
    summary->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    QFont bold=summary->font();
    bold.setBold(true);
    summary->setFont(bold);
    bar->addWidget(summary,1);
    auto *load=new QPushButton(tr("Load layout…"),this);
    load->setObjectName("expansionLoadLayout");
    bar->addWidget(load);
    connect(load,&QPushButton::clicked,this,&SettingsExpansion::loadLayout);

    auto *options=new QPushButton(settingsIcon("settings"),tr("System"),this);
    auto *menu=new QMenu(options);
    auto link=[&](QString text,QString icon,int target) {
        menu->addAction(settingsIcon(icon),text,this,[this,target] { settings->showPage(target); });
    };
    link(tr("Machine"),"machine",Settings::PAGE_MACHINE);
    link(tr("Input devices"),"input_devices",Settings::PAGE_INPUT);
    link(tr("Ports (COM && LPT)"),"ports",Settings::PAGE_PORTS);
    menu->addSeparator();
    link(tr("Hard disks"),"hard_disk",Settings::PAGE_HARDDISKS);
    link(tr("Floppy && CD-ROM drives"),"floppy_and_cdrom_drives",Settings::PAGE_FLOPPYCDROM);
    link(tr("Other removable devices"),"other_removable_devices",Settings::PAGE_REMOVABLE);
    options->setMenu(menu);
    bar->addWidget(options);
    page->addLayout(bar);
    tabs=new QTabBar(this);
    tabs->setObjectName("expansionBoards");
    tabs->setExpanding(false);
    tabs->setDrawBase(true);
    connect(tabs,&QTabBar::currentChanged,this,&SettingsExpansion::showBoard);
    page->addWidget(tabs);

    auto *canvas=new QScrollArea(this);
    canvas->setObjectName("expansionCanvas");
    canvas->setWidgetResizable(true);
    canvas->setFrameShape(QFrame::NoFrame);
    stage=new BoardStage(canvas);
    canvas->setWidget(stage);
    preview=stage->diagram;
    preview->navigate=[this](int row) { selectRow(row); stage->reveal(row>=0); };
    preview->select=[this](int row) {
        selectRow(row);
        if (stage->amount<1) stage->delay.start(QApplication::doubleClickInterval());
    };
    preview->activate=[this](int row) { editRow(row); };
    auto *side=new QVBoxLayout(stage->note);
    side->setContentsMargins(8,5,6,5);
    side->setSpacing(10);
    side->addStretch();
    auto *heading=new QHBoxLayout;
    noteIcon=new QLabel;
    heading->addWidget(noteIcon);
    noteTitle=new QLabel;
    noteTitle->setTextFormat(Qt::PlainText);
    noteTitle->setFont(bold);
    noteTitle->setWordWrap(true);
    heading->addWidget(noteTitle,1);
    auto *dismiss=new QToolButton;
    dismiss->setIcon(style()->standardIcon(QStyle::SP_TitleBarCloseButton));
    dismiss->setAutoRaise(true);
    dismiss->setToolTip(tr("Close description"));
    connect(dismiss,&QToolButton::clicked,this,[this]{ preview->navigate(-1); preview->setFocus(); });
    heading->addWidget(dismiss);
    side->addLayout(heading);
    noteValue=new QLabel;
    QFont titleFont=bold;
    titleFont.setPointSizeF(std::max(11.,font().pointSizeF()*1.25));
    noteValue->setFont(titleFont);
    noteValue->setTextFormat(Qt::PlainText);
    noteValue->setWordWrap(true);
    side->addWidget(noteValue);
    description=new QLabel;
    description->setObjectName("expansionDescription");
    description->setTextFormat(Qt::PlainText);
    description->setWordWrap(true);
    side->addWidget(description);
    auto *actions=new QHBoxLayout;
    openBoard=new QPushButton(tr("View board"));
    openBoard->setObjectName("expansionOpenBoard");
    configure=new QPushButton(tr("Configure…"));
    configure->setObjectName("expansionConfigure");
    assign=new QPushButton(tr("Add card…"));
    assign->setObjectName("expansionAssign");
    actions->addWidget(assign);
    actions->addWidget(openBoard);
    actions->addWidget(configure);
#ifndef EXPANSION_BLOCK_DIAGRAM
    preview->toggleSocket=new QPushButton;
    preview->toggleSocket->setObjectName("expansionSocketView");
    actions->addWidget(preview->toggleSocket);
    connect(preview->toggleSocket,&QPushButton::clicked,this,[this] {
        preview->socketOnly=!preview->socketOnly;
        selectRow(currentRow());
    });
#endif
    actions->addStretch();
    side->addLayout(actions);
    side->addStretch();
    for (auto *label : {noteTitle,noteValue,noteIcon,description})
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
    page->addWidget(canvas,1);
    status=new QLabel(this);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    page->addWidget(status);
    for (auto *b : findChildren<QPushButton *>()) b->setAutoDefault(false);
    connect(assign,&QPushButton::clicked,this,[this] { editRow(currentRow()); });
    connect(openBoard,&QPushButton::clicked,this,[this] {
        int i=currentRow()-FirstSlot;
        if (!active && i>=0 && i<layout.connectors.size())
            tabs->setCurrentIndex(1+hosts.indexOf(layout.connectors[i].id));
    });
    connect(configure,&QPushButton::clicked,this,[this] {
        if (auto *button=configuration(currentRow())) button->click();
        refresh();
    });
}

const Expansion::Layout &SettingsExpansion::board() const
{
    return active ? children.at(active-1) : layout;
}

int SettingsExpansion::currentRow() const
{
    return preview->selected;
}
QByteArray SettingsExpansion::section() const
{
    return ("Expansion " + machine).toUtf8();
}

void SettingsExpansion::onCurrentMachineChanged(int id)
{
    // Machine changes need the regular pages' compatibility checks.
    if (id!=::machine) ensureCardPages();
    machine = QString::fromUtf8(machine_get_internal_name_ex(id));
    preview->appearances.clear();
    for (const auto *f=cpu_families; f->package; ++f) {
        const auto family=QString::fromUtf8(f->internal_name);
        for (auto *c=f->cpus; c->cpu_type; ++c) {
            const QString speed=QString::fromUtf8(c->name);
            const auto options=ProcessorArt::finishes(family,speed);
            if (options.size()<2) continue;
            const auto key=ProcessorArt::finishKey(family,speed);
            const QString value=QString::fromUtf8(config_get_string(section().constData(),key.toUtf8().constData(),nullptr));
            for (const auto &option:options)
                if (option.key==value && option.key!=options.first().key) preview->appearances.insert(key,value);
        }
    }
    preview->savedAppearances=preview->appearances;
    layoutPath.clear();
    preview->socketOnly=false;
    layoutError.clear();
    schematic=false;
    active=0;
    preview->layout=nullptr;
    children.clear();
    hosts.clear();
    savedPath = QString::fromUtf8(config_get_string(section().constData(), "layout", nullptr));
    layout = {};
    assignments.clear();
    savedAssignments.clear();
    if (!savedPath.isEmpty()) {
        QString error;
        Expansion::Layout parsed;
        if (Expansion::readLayout(savedPath, machine, parsed, error)) {
            applyLayout(savedPath, parsed, true);
            return;
        }
        layoutPath = savedPath;
        layoutError=error;
        schematic=true;
        layout=schematicLayout(id);
        rebuildBoards();
        return;
    }

    const QString relative = "/expansion/" + machine + ".json";
    const QStringList roots = {QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation),
                               QCoreApplication::applicationDirPath(), QStringLiteral(":")};
    for (const auto &root : roots) {
        const auto path = root + relative;
        QString error;
        Expansion::Layout parsed;
        if (!root.isEmpty() && QFileInfo::exists(path) && Expansion::readLayout(path, machine, parsed, error)) {
            applyLayout(path, parsed, true);
            return;
        }
    }
    schematic=true;
    layout=schematicLayout(id);
    applyLayout({},layout,true);
}

void SettingsExpansion::loadLayout()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("Load expansion layout"), layoutPath, tr("Board layouts (*.json)"));
    if (path.isEmpty())
        return;
    Expansion::Layout parsed;
    QString error;
    if (!Expansion::readLayout(path, machine, parsed, error)) {
        QMessageBox::warning(this, tr("Expansion layout"), error);
        return;
    }
    applyLayout(path, parsed, path == savedPath);
}

void SettingsExpansion::applyLayout(const QString &path, const Expansion::Layout &parsed, bool fromConfig)
{
    schematic=path.isEmpty();
    layoutError.clear();
    layoutPath = path;
    layout = parsed;
    preview->socketOnly=false;
    for (const auto &part:layout.components) {
        if (part.type!=Expansion::Part::Cpu) continue;
        const auto state=part.package.value("occupancy").toString();
        if (state=="installed") { preview->socketOnly=false;break; }
        if (state=="empty" || state=="unpopulated") preview->socketOnly=true;
    }
    if (layout.outline.boundingRect().isEmpty()) {
        QRectF extent;
        for (const auto &s : layout.connectors) extent=extent.united(s.footprint.boundingRect());
        for (const auto &p : layout.components) extent=extent.united(p.footprint.boundingRect());
        layout.outline=QPolygonF(extent.adjusted(-5,-5,5,5));
    }
    assignments.clear();
    if (fromConfig) {
        savedPath = path;
        auto load=[&](const QString &id) {
            const QByteArray value(config_get_string(section().constData(), allocationKey(id).constData(), nullptr));
            const auto chunks = value.split('|');
            if (chunks.size() == 2 && !chunks.first().isEmpty() && !chunks.last().isEmpty())
                assignments.insert(id, {chunks.first(), QString::fromUtf8(chunks.last())});
        };
        for (const auto &slot : layout.connectors) load(slot.id);
        for (const auto &slot : layout.connectors) {
            const auto code=assignments.value(slot.id).control;
            if (extender(code))
                {
                    const auto downstream=backplane(code==pciBridge,slot.physical);
                    for (const auto &child : downstream.connectors) load(child.id);
                }
        }
        savedAssignments = assignments;
    }
    rebuildBoards();
}


QString SettingsExpansion::assignedName(const QString &slot) const
{
    const auto a=assignments.value(slot);
    if (a.control.isEmpty()) return {};
    if (extender(a.control)) return adapterName(a.control);
    for (const auto &control : cardControls(settings->currentMachine())) {
        if (control.name!=a.control) continue;
        const auto key=QString::fromLatin1(a.control);
        if (control.single) {
            auto *check=settings->findChild<QCheckBox *>(key);
            if ((check ? check->isChecked() : control.configured!=0) && a.card==QString::fromUtf8(control.single->internal_name))
                return check ? check->text().remove('&') : cleanName(QString::fromUtf8(control.single->name));
            return {};
        }
        auto *combo=settings->findChild<QComboBox *>(key);
        auto *dev=cardAt(combo,control,combo ? combo->currentIndex() : -1);
        if (dev && a.card==QString::fromUtf8(dev->internal_name))
            return cleanName(combo ? combo->currentText() : QString::fromUtf8(dev->name));
    }
    return {};
}

void SettingsExpansion::rebuildBoards(int preferred)
{
    QSignalBlocker block(tabs);
    preview->layout=nullptr;
    while (tabs->count()) tabs->removeTab(0);
    tabs->addTab(settingsIcon("machine"),tr("Motherboard"));
    children.clear();
    hosts.clear();
    int n=0;
    for (const auto &slot : layout.connectors) {
        ++n;
        auto code=assignments.value(slot.id).control;
        if (!extender(code)) continue;
        bool pci=code==pciBridge;
        children.append(backplane(pci,slot.physical));
        hosts.append(slot.id);
        tabs->addTab(settingsIcon("isa_memory"),pci ? tr("PCI bridge · Slot %1").arg(n) : tr("ISA riser · Slot %1").arg(n));
    }
    preferred=std::clamp(preferred,0,int(children.size()));
    tabs->setCurrentIndex(preferred);
    showBoard(preferred);
}

void SettingsExpansion::showBoard(int index)
{
    if (index<0 || index>children.size()) return;
    active=index;
    preview->layout=nullptr;
    preview->hovered=-1;
    preview->selected=-1;
    stage->reveal(false);
    refresh();
}

// Reconcile cards already configured in classic settings without altering
// their device controls. Explicit allocations always precede automatic ones.
void SettingsExpansion::syncDevices()
{
    QVector<Slot> all=layout.connectors;
    for (const auto &child : children) all+=child.connectors;
    QSet<QByteArray> used;
    QSet<QString> shared;
    for (const auto &slot : all) {
        auto a=assignments.value(slot.id);
        if (a.control.isEmpty()) continue;
        if (used.contains(a.control) || assignedName(slot.id).isEmpty() ||
            (!slot.bay.isEmpty() && shared.contains(slot.bay))) {
            assignments.remove(slot.id);
            continue;
        }
        used.insert(a.control);
        if (!slot.bay.isEmpty()) shared.insert(slot.bay);
    }
    int machineId=settings->currentMachine();
    unplaced.clear();
    for (const auto &control : cardControls(machineId)) {
        if (used.contains(control.name)) continue;
        auto name=QString::fromLatin1(control.name);
        auto *combo=settings->findChild<QComboBox *>(name);
        auto *check=settings->findChild<QCheckBox *>(name);
        const device_t *dev=control.single ? ((check ? check->isChecked() : control.configured!=0) ? control.single : nullptr) :
            cardAt(combo,control,combo ? combo->currentIndex() : -1);
        if (!dev || !dev->internal_name || (dev->flags & DEVICE_ONBOARD)) continue;
        QString id=QString::fromUtf8(dev->internal_name);
        const auto card=Expansion::cardPhysical(id,dev->flags,layout.cardProfiles.value(id));
        if (card.bus==Bus::Unknown) continue;
        QString best;
        int rank=0;
        for (const auto &slot : all) {
            if (assignments.contains(slot.id) || shared.contains(slot.bay)) continue;
            auto match=compatible(card,slot.physical);
            if (match==Match::No) continue;
            int value=(match==Match::Verified ? 4 : 1)+(card.bus==slot.physical.bus ? 2 : 0)+(card.width==slot.physical.width ? 1 : 0);
            if (value>rank) { rank=value; best=slot.id; }
        }
        if (best.isEmpty()) {
            unplaced.append(combo ? cleanName(combo->currentText()) : check ? check->text() : cleanName(QString::fromUtf8(dev->name)));
            continue;
        }
        assignments.insert(best,{control.name,id});
        for (const auto &slot : all)
            if (slot.id==best && !slot.bay.isEmpty()) shared.insert(slot.bay);
    }
}

QPushButton *SettingsExpansion::configuration(int row) const
{
    int i=row-FirstSlot;
    if (i<0 || i>=board().connectors.size()) return nullptr;
    auto a=assignments.value(board().connectors[i].id);
    if (a.control.isEmpty() || extender(a.control)) return nullptr;
    for (const auto &c:cardControls(settings->currentMachine())) {
        if (c.name!=a.control) continue;
        switch (c.editor) {
            case Editor::DISPLAY: settings->ensurePage(Settings::PAGE_DISPLAY); break;
            case Editor::SOUND: settings->ensurePage(Settings::PAGE_SOUND); break;
            case Editor::NETWORK: settings->ensurePage(Settings::PAGE_NETWORK); break;
            case Editor::PORTS: settings->ensurePage(Settings::PAGE_PORTS); break;
            case Editor::STORAGE: settings->ensurePage(Settings::PAGE_STORAGE); break;
            case Editor::OTHER: settings->ensurePage(Settings::PAGE_OTHER); break;
        }
        return configButton(settings,a.control);
    }
    return nullptr;
}
static QString busHelp(Bus bus)
{
    switch (bus) {
        case Bus::Isa: return tr("ISA carries the address, data and control signals for older cards. A 16-bit slot also accepts 8-bit cards. Check jumper settings for I/O, IRQ and DMA conflicts.");
        case Bus::Vlb: return tr("VESA Local Bus extends an ISA connector with a fast local bus for graphics and storage cards. The shorter ISA portion can also be used on its own.");
        case Bus::Pci: return tr("PCI connects bus-mastering cards to the system. The BIOS assigns resources at startup. A DEC 21150 uses one slot and provides nine positions on its secondary bus.");
        case Bus::Agp: return tr("This dedicated graphics port connects an accelerator to the chipset. Its voltage key and any AGP Pro extension determine which cards can be used.");
        case Bus::Eisa: return tr("EISA adds a second level of contacts for 32-bit adapters while retaining ISA compatibility.");
        case Bus::Mca: return tr("Micro Channel uses electronically configured adapters. Its connectors are different from ISA and PCI.");
        case Bus::Pcie: return tr("PCI Express uses dedicated serial lanes. The number after × indicates the connector width.");
        default: return tr("A detected connector. Only adapters supported by the selected machine and connector can be fitted here.");
    }
}

void SettingsExpansion::selectRow(int row)
{
    preview->selected=row;
    preview->update();
    if (row<0 || row>=preview->tips.size()) return;
    const int i=row-FirstSlot;
    bool slot=i>=0 && i<board().connectors.size();
    auto a=slot ? assignments.value(board().connectors[i].id) : Assignment{};
    if (preview->toggleSocket) preview->toggleSocket->hide();
    configure->setVisible(slot && !a.control.isEmpty() && !extender(a.control));
    configure->setEnabled(false);
    openBoard->setVisible(extender(a.control));
    assign->setVisible(true);
    assign->setText(!slot ? tr("Change…") : a.control.isEmpty() ? tr("Add card…") : tr("Change card…"));
    QString icon="machine";
    if (row<FirstSlot) {
        noteTitle->setText(row==CpuRow ? tr("Processor") : tr("System memory"));
        if (row==MemoryRow) icon="isa_memory";
    } else if (slot) {
        noteTitle->setText(tr("Slot %1 · %2").arg(i+1).arg(Expansion::slotName(board().connectors[i])));
        icon="isa_memory";
        // A selection only needs the device metadata. Build its editor
        // on Configure, never in the first frame of the animation.
        if (!a.control.isEmpty() && !extender(a.control)) {
            for (const auto &c : cardControls(settings->currentMachine())) {
                if (c.name!=a.control) continue;
                icon=c.icon;
                if (auto *button=configButton(settings,a.control))
                    configure->setEnabled(button->isEnabled());
                else {
                    const auto *dev=c.single ? c.single : cardAt(nullptr,c,-1);
                    configure->setEnabled(dev && device_has_config(dev));
                }
                break;
            }
        }
    } else {
        const auto &b=preview->blocks[row-preview->blockStart()];
#ifdef EXPANSION_BLOCK_DIAGRAM
        noteTitle->setText(row==preview->blockStart() ? b.icon : tr("Onboard device"));
        if (row!=preview->blockStart()) icon=b.icon;
        assign->setVisible(b.page>=0);
        assign->setText(tr("Settings…"));
#else
        const auto &part=board().components.at(row-preview->blockStart());
        bool cpu=part.type==Expansion::Part::Cpu;
        bool ram=part.type==Expansion::Part::Memory;
        noteTitle->setText(cpu ? tr("Processor") : ram ? tr("System memory") :
            part.type==Expansion::Part::Chip ? tr("Integrated circuit") :
            part.type==Expansion::Part::Port ? tr("Rear I/O") : tr("Board component"));
        icon=b.icon;
        const bool primary=cpu && row-preview->blockStart()==preview->primary;
        if (primary && preview->modelFor(part).style!=ProcessorArt::Flat && !preview->cpuId.isEmpty()) {
            preview->toggleSocket->setText(preview->socketOnly ? tr("Show processor") : tr("Show socket"));
            preview->toggleSocket->setToolTip(tr("Changes the drawing only. The configured processor stays installed."));
            preview->toggleSocket->show();
        }
        assign->setVisible(primary || ram || b.page>=0);
        assign->setText(cpu || ram ? tr("Change…") : tr("Settings…"));
#endif
    }
    noteIcon->setPixmap(settingsIcon(icon).pixmap(24,24));
    noteValue->setText(preview->captions.value(row));
    description->setText(preview->tips.value(row));
    stage->position();
}

void SettingsExpansion::refresh()
{
    syncDevices();
    preview->layout=&board();
    preview->mainBoard=!active;
    preview->occupied.clear();
    preview->tips.clear();
    preview->captions.clear();
    auto &blocks=preview->blocks;
    blocks.clear();
    auto text=[&](const char *name) {return settings->findChild<QComboBox *>(name)->currentText();};
    const int id=settings->currentMachine();
    auto cpu=text("comboBoxCPU");
    const auto *family=settings->findChild<QComboBox *>("comboBoxCPU");
    preview->cpuSpeed=text("comboBoxSpeed");
    if (!preview->cpuSpeed.isEmpty()) cpu+=tr(" · %1 MHz").arg(preview->cpuSpeed);
    preview->cpuId.clear();
    preview->cpuVendor.clear();
    preview->cpuPackage=0;
    if (family->currentIndex()>=0 && family->currentData().isValid()) {
        const auto &selected=cpu_families[family->currentData().toInt()];
        preview->cpuPackage=selected.package;
        preview->cpuId=QString::fromUtf8(selected.internal_name);
        preview->cpuVendor=QString::fromUtf8(selected.manufacturer);
    }
    auto ram=settings->findChild<QSpinBox *>("spinBoxRAM")->text();
    preview->memoryCount=0;
    preview->primary=-1;
    for (int i=0;i<layout.components.size();++i) {
        const auto &part=layout.components.at(i);
        if (part.type!=Expansion::Part::Cpu) continue;
        if (preview->primary<0) preview->primary=i;
        if (part.package.value("occupancy").toString()=="installed") {
            preview->primary=i;
            break;
        }
    }
    QStringList memoryTypes;
    QString socket;
    for (const auto &part : layout.components) {
        if (part.type==Expansion::Part::Memory) {
            ++preview->memoryCount;
            QString name=part.kind.mid(4).toUpper();
            if (!memoryTypes.contains(name)) memoryTypes.append(name);
        }
        if (part.type==Expansion::Part::Cpu && socket.isEmpty()) socket=part.label;
    }
    preview->captions << cpu << ram;
    preview->tips << (socket.isEmpty()?QString():socket+"\n\n")+tr("The processor runs the guest's instructions. The motherboard limits the available CPU families, bus speeds and multipliers.")
                  << (preview->memoryCount ? tr("%1 memory sockets · %2\n\n").arg(preview->memoryCount).arg(memoryTypes.join(" / ")) : QString())+
                     tr("RAM holds the guest's working data. 86Box configures total system memory. The sockets shown belong to that single memory pool.");
    int filled=0;
    for (const auto &slot : board().connectors) {
        auto a=assignments.value(slot.id);
        auto name=assignedName(slot.id);
        if (!name.isEmpty()) ++filled;
        auto color=name.isEmpty()?QColor():extender(a.control)?QColor(20,128,134):assignmentColor(a.control);
        preview->occupied.append(color);
        preview->captions.append(name.isEmpty() ? tr("Empty slot") : name);
        QString tip=busHelp(slot.physical.bus);
        if (a.control==isaRiser) tip=tr("This passive riser provides eight connectors on the same ISA bus. It shares the host's data width, IRQs and DMA channels.");
        if (a.control==pciBridge) tip=tr("The DEC 21150 forwards PCI transactions onto a secondary bus with nine slots. Remove its downstream cards before unplugging this bridge.");
        if (active) tip+=tr("\n\nConnected through motherboard slot %1.").arg(hostSlot());
        if (!slot.bay.isEmpty()) tip+=tr("\n\nThis connector shares a chassis position with another slot.");
        if (!a.control.isEmpty() && !extender(a.control)) {
            QString function;
            if (a.control.contains("NIC")) function=tr("This network adapter exchanges Ethernet frames between the guest and its configured network.");
            if (a.control.contains("SoundCard")) function=tr("This sound card supplies audio playback to the guest. Configure the card to check its available resources and synthesis options.");
            if (a.control.contains("Video")) function=tr("This graphics adapter provides video memory and renders the guest display.");
            if (!function.isEmpty()) tip=function+"\n\n"+tip;
        }
        preview->tips.append(tip);
    }
#ifndef EXPANSION_BLOCK_DIAGRAM
    QString chipset=tr("System logic");
    if (const char *name=machine_chipset_description(id))
        chipset=QString::fromUtf8(name);
    // Keep unidentified packages generic. Never label every square IC
    // with the machine's chipset just because the chipset is known.
    for (const auto &part : board().components) {
        using Expansion::Part;
        auto k=part.kind;
        QString label=part.label;
        QString help,icon="machine";
        int page=-1;
        if (part.type==Part::Cpu) {
            if (blocks.size()==preview->primary) {
                label=cpu;
                help=preview->tips[CpuRow];
            } else {
                label=part.label;
                help=tr("Unpopulated socket. This machine uses one emulated processor.");
            }
        } else if (part.type==Part::Memory) {
            icon="isa_memory";
            help=preview->tips[MemoryRow];
            label=part.label+" · "+ram+" "+tr("total");
        } else if (active && part.type==Part::Chip) {
            help=assignments.value(hosts[active-1]).control==pciBridge ?
                tr("The DEC 21150 connects this secondary bus to the host PCI bus. It forwards transactions to nine downstream positions. Its 208-pin PQFP has 52 leads on each side.") :
                tr("This passive riser distributes ISA signals to eight positions. It shares the host's interrupts and DMA channels.");
            help+="\n\n"+tr("Connected to motherboard slot %1.").arg(hostSlot());
            page=Settings::PAGE_EXPANSION;
        } else if (part.type==Part::Battery) {
            label=tr("CMOS battery");
            help=tr("Maintains the real-time clock and battery-backed configuration when the machine is off.");
        } else if (k=="rtc_cmos") {
            help=tr("The real-time clock keeps time and stores battery-backed setup data.");
        } else if (k=="chipset_generic") {
            help=chipset+"\n\n"+tr("The chipset coordinates access to memory and peripheral buses.");
        } else if (label.contains("M1541",Qt::CaseInsensitive) || k=="chipset_northbridge") {
            help=chipset+"\n\n"+tr("This northbridge connects the processor to main memory and the high-speed expansion bus. It arbitrates memory transfers between the CPU and bus masters.");
        } else if (label.contains("M1543",Qt::CaseInsensitive) || k=="chipset_southbridge") {
            help=chipset+"\n\n"+tr("This southbridge connects the PCI bus to slower peripheral functions, including ISA, disk controllers and legacy I/O.");
        }
        blocks.append({label,help,icon,page});
    }
#else
    if (active) {
        bool pci=assignments.value(hosts[active-1]).control==pciBridge;
        blocks.append({pci ? "DEC 21150" : tr("ISA riser"),pci ?
            tr("The bridge links this secondary PCI bus to the motherboard. Interrupts rotate across the downstream slots.") :
            tr("The riser distributes ISA signals across eight connectors. It adds no new IRQ or DMA channels."),tr("Upstream")});
        blocks.append({tr("Host slot %1").arg(hostSlot()),tr("Return to the motherboard to inspect the upstream connector and its other devices."),"machine",Settings::PAGE_EXPANSION});
    } else {
        auto dev=[](const device_t *d,QString alt) { return d && d->name ? QString::fromUtf8(d->name) : alt; };
        QString chipset=tr("System logic");
        if (const char *name=machine_chipset_description(id))
            chipset=QString::fromUtf8(name);
        QString logic=tr("The chipset links the processor, memory and expansion buses. It coordinates memory access and routes transfers to peripheral controllers.");
        if (machine_get_chipset(id)==MACHINE_CHIPSET_ALI_ALADDIN_V)
            logic+=tr("\n\nThe M1541 handles memory and the graphics bus. The M1543C provides the PCI-to-ISA connection and peripheral functions.");
        blocks.append({chipset,logic,tr("Chipset")});
        blocks.append({tr("System BIOS"),tr("Firmware performs the power-on self-test, initializes hardware and starts the boot loader. Machine options control available firmware revisions."),"machine",Settings::PAGE_MACHINE});
        if (machine_has_flags(id,MACHINE_IDE_PRI))
            blocks.append({tr("IDE / ATAPI"),tr("The IDE controller connects drives and ATAPI devices. Each channel accepts a master and a slave.")+"\n\n"+tr("Channels: %1").arg(machine_has_flags(id,MACHINE_IDE_SEC)?2:1),"hard_disk",Settings::PAGE_HARDDISKS});
        if (machine_has_flags(id,MACHINE_SCSI))
            blocks.append({tr("SCSI"),dev(machine_get_scsi_device(id),tr("Onboard SCSI"))+"\n\n"+tr("SCSI attaches multiple drives using distinct target IDs."),"scsi_controllers",Settings::PAGE_HARDDISKS});
        if (machine_has_flags(id,MACHINE_FDC))
            blocks.append({tr("Floppy"),tr("The floppy controller handles drive selection, head positioning and sector transfers."),"floppy_and_cdrom_drives",Settings::PAGE_FLOPPYCDROM});
        if (machine_has_bus(id,MACHINE_BUS_USB) || machine_has_flags(id,MACHINE_USB))
            blocks.append({tr("USB"),tr("The host controller enumerates attached USB devices and schedules their transfers."),"usb_port",Settings::PAGE_PORTS});
        if (machine_get_sio_device(id) || machine_has_flags(id,MACHINE_UART_PRI) || machine_has_flags(id,MACHINE_LPT_PRI))
            blocks.append({tr("Legacy I/O"),dev(machine_get_sio_device(id),tr("Peripheral controller"))+"\n\n"+tr("Serial and parallel ports connect peripherals such as modems, mice and printers."),"ports",Settings::PAGE_PORTS});
        if (machine_has_bus(id,MACHINE_BUS_PS2) || machine_get_kbc_device(id))
            blocks.append({machine_has_bus(id,MACHINE_BUS_PS2)?tr("PS/2"):tr("Keyboard"),dev(machine_get_kbc_device(id),tr("Keyboard controller"))+"\n\n"+tr("The controller delivers keyboard scan codes and handles commands from the guest."),"input_devices",Settings::PAGE_INPUT});
        if (machine_has_flags(id,MACHINE_VIDEO))
            blocks.append({tr("Video"),dev(machine_get_vid_device(id),tr("Integrated graphics"))+"\n\n"+tr("The built-in display controller generates the monitor signal."),"display",Settings::PAGE_DISPLAY});
        if (machine_has_flags(id,MACHINE_SOUND))
            blocks.append({tr("Audio"),dev(machine_get_snd_device(id),tr("Integrated sound"))+"\n\n"+tr("The audio device generates and mixes sound for playback."),"sound",Settings::PAGE_SOUND});
        if (machine_has_flags(id,MACHINE_NIC_PRI))
            blocks.append({tr("Network"),dev(machine_get_net_device(id),tr("Integrated network"))+"\n\n"+tr("The onboard network interface sends and receives packets."),"network",Settings::PAGE_NETWORK});
    }
#endif
    for (const auto &b : blocks) {
        preview->captions.append(b.label);
        preview->tips.append(b.detail);
    }
    auto title=active ? adapterName(assignments.value(hosts[active-1]).control) : text("comboBoxMachine");
    summary->setText(tr("%1   ·   %2 of %3 slots occupied").arg(title).arg(filled).arg(board().connectors.size()));
    QString hint=tr("Select a component to learn about it. Double-click to change it.");
    if (!active && schematic) hint=tr("Bus schematic only. Load a matching layout for physical slot counts.");
    if (!layoutError.isEmpty()) hint=layoutError+" "+hint;
    if (!unplaced.isEmpty()) hint=tr("No free compatible slot for %1. Add an expansion board or free a slot.").arg(unplaced.join(", "));
    status->setText(hint);
    stage->position();
    selectRow(currentRow());
}

int SettingsExpansion::hostSlot() const
{
    for (int i=0;i<layout.connectors.size();++i)
        if (layout.connectors[i].id==hosts.value(active-1)) return i+1;
    return 0;
}

void SettingsExpansion::editRow(int row)
{
    if (row<0 || row>=preview->tips.size()) return;
    preview->navigate(row);
    if (row<FirstSlot && !active) editSystem(row==MemoryRow);
    else if (row>=preview->blockStart()) {
#ifndef EXPANSION_BLOCK_DIAGRAM
        auto type=board().components[row-preview->blockStart()].type;
        if (type==Expansion::Part::Cpu && row-preview->blockStart()!=preview->primary) return;
        if (type==Expansion::Part::Cpu || type==Expansion::Part::Memory) {
            editSystem(type==Expansion::Part::Memory);
            return;
        }
#endif
        auto page=preview->blocks[row-preview->blockStart()].page;
        if (page==Settings::PAGE_EXPANSION) tabs->setCurrentIndex(0);
        else if (page>=0) settings->showPage(page);
    } else if (row>=FirstSlot) chooseCard(row-FirstSlot);
}
void SettingsExpansion::editSystem(bool memory)
{
    QDialog dialog(this);
    dialog.setWindowTitle(memory?tr("System memory"):tr("Processor"));
    dialog.setWindowIcon(settingsIcon(memory?"isa_memory":"machine"));
    auto *form=new QFormLayout(&dialog);
    auto *source=settings->findChild<QSpinBox *>("spinBoxRAM");
    auto *family=settings->findChild<QComboBox *>("comboBoxCPU");
    auto *speed=settings->findChild<QComboBox *>("comboBoxSpeed");
    auto *amount=new QSpinBox(&dialog);
    auto *families=new QComboBox(&dialog);
    auto *speeds=new QComboBox(&dialog);
    auto *appearance=new QComboBox(&dialog);
    appearance->setObjectName("expansionAppearance");
    appearance->hide();
    amount->setVisible(false);
    families->setVisible(false);
    speeds->setVisible(false);
    if (memory) {
        amount->setObjectName("expansionRAM");
        amount->setRange(source->minimum(),source->maximum());
        amount->setSingleStep(source->singleStep());
        amount->setSuffix(source->suffix());
        amount->setValue(source->value());
        amount->setEnabled(source->isEnabled());
        form->addRow(tr("Memory size:"),amount);
        amount->show();
        form->addRow(new QLabel(tr("Range: %1 to %2%3").arg(source->minimum()).arg(source->maximum()).arg(source->suffix())));
    } else {
        families->setObjectName("expansionFamily");
        speeds->setObjectName("expansionSpeed");
        families->setMinimumWidth(255);
        for (int i=0;i<family->count();++i)
            families->addItem(family->itemText(i),family->itemData(i));
        families->setCurrentIndex(family->currentIndex());
        form->addRow(tr("CPU family:"),families);
        form->addRow(tr("Speed:"),speeds);
        families->show();
        speeds->show();
        auto populate=[=] {
            speeds->clear();
            if (families->currentIndex()<0) return;
            const auto *selected=&cpu_families[families->currentData().toInt()];
            for (int i=0;selected->cpus[i].cpu_type;++i)
                if (cpu_is_eligible(selected,i,settings->currentMachine()))
                    speeds->addItem(QString::fromUtf8(selected->cpus[i].name),i);
            if (families->currentIndex()==family->currentIndex())
                speeds->setCurrentIndex(speeds->findData(speed->currentData()));
        };
        connect(families,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,populate);
        populate();
        auto *sample=new ProcessorArt::PackagePreview(&dialog);
        if (preview->primary>=0 && preview->primary<layout.components.size())
            sample->kind=layout.components.at(preview->primary).kind;
        form->addRow(tr("Package appearance:"),appearance);
        appearance->show();
        form->addRow(sample);
        auto repaintSample=[=] {
            sample->finish=appearance->currentData().toString();
            sample->update();
        };
        auto refreshOptions=[this,appearance,sample,families,speeds,repaintSample] {
            QSignalBlocker block(appearance);
            appearance->clear();
            sample->id.clear();
            if (families->currentIndex()>=0 && speeds->currentIndex()>=0) {
                const auto &c=cpu_families[families->currentData().toInt()];
                sample->id=QString::fromUtf8(c.internal_name);
                sample->vendor=QString::fromUtf8(c.manufacturer);
                sample->package=c.package;
                sample->speed=speeds->currentText();
                const auto options=ProcessorArt::finishes(sample->id,sample->speed);
                const auto key=ProcessorArt::finishKey(sample->id,sample->speed);
                for (const auto &o:options) appearance->addItem(o.caption,o.key);
                appearance->setCurrentIndex(std::max(0,appearance->findData(preview->appearances.value(key))));
                const auto style=ProcessorArt::resolve(sample->kind,sample->package,sample->id).style;
                sample->setFixedHeight(style==ProcessorArt::Cartridge?64:style==ProcessorArt::Dip?145:208);
            }
            if (!appearance->count()) appearance->addItem(tr("Standard package"));
            appearance->setEnabled(appearance->count()>1);
            repaintSample();
        };
        connect(speeds,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,refreshOptions);
        connect(appearance,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,repaintSample);
        refreshOptions();
    }
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted) return;
    if (memory) {
        int step=source->singleStep();
        int base=source->minimum();
        source->setValue(base+((amount->value()-base)/step)*step);
    } else if (speeds->currentIndex()>=0) {
        preview->socketOnly=false;
        const auto &selected=cpu_families[families->currentData().toInt()];
        const auto key=ProcessorArt::finishKey(QString::fromUtf8(selected.internal_name),speeds->currentText());
        if (appearance->currentIndex()>0) preview->appearances.insert(key,appearance->currentData().toString());
        else preview->appearances.remove(key);
        family->setCurrentIndex(families->currentIndex());
        int index=speed->findData(speeds->currentData());
        if (index>=0) speed->setCurrentIndex(index);
    }
    refresh();
}
namespace {
struct Choice {
    QByteArray binding;
    QString category,icon,id,title,bus;
    QVariant value;
    bool installed=false;
    bool partial=false;
};

class CardPicker : public QDialog {
public:
    int choice=-1;
    CardPicker(QWidget *parent, const QVector<Choice> &choices, const QString &slot, const QString &current)
        : QDialog(parent)
    {
        bool replacing=!current.isEmpty();
        setWindowTitle(replacing ? tr("Change card") : tr("Add card"));
        setWindowIcon(settingsIcon("isa_memory"));
        setObjectName("expansionPicker");
        resize(722,474);
        auto *page=new QVBoxLayout(this);
        auto *top=new QLabel(slot);
        QFont bold=top->font();
        bold.setBold(true);
        top->setFont(bold);
        page->addWidget(top);
        if (replacing) page->addWidget(new QLabel(tr("Installed: %1").arg(current)));
        auto *line=new QHBoxLayout;
        auto *categories=new QListWidget;
        categories->setObjectName("expansionCategories");
        categories->setMinimumWidth(170);
        categories->setMaximumWidth(195);
        categories->setIconSize(QSize(20,20));
        categories->setSpacing(1);
        line->addWidget(categories);
        auto *items=new QVBoxLayout;
        auto *search=new QLineEdit;
        search->setObjectName("expansionSearch");
        search->setPlaceholderText(tr("Search compatible cards…"));
        search->setClearButtonEnabled(true);
        items->addWidget(search);
        auto *list=new QTreeWidget;
        list->setObjectName("expansionCompatibleCards");
        list->setRootIsDecorated(false);
        list->setAlternatingRowColors(true);
        list->setUniformRowHeights(true);
        list->setHeaderLabels({tr("Card"),tr("Interface")});
        list->header()->setStretchLastSection(false);
        list->header()->setSectionResizeMode(0,QHeaderView::Stretch);
        list->header()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
        list->setSortingEnabled(true);
        list->sortItems(0,Qt::AscendingOrder);
        items->addWidget(list,1);
        auto *help=new QLabel;
        help->setMinimumHeight(fontMetrics().height()*3);
        help->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        help->setWordWrap(true);
        items->addWidget(help);
        line->addLayout(items,1);
        page->addLayout(line,1);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto *apply=buttons->addButton(replacing?tr("Change card"):tr("Add card"),QDialogButtonBox::AcceptRole);
        apply->setObjectName("expansionApply");
        apply->setDefault(true);
        if (replacing) {
            auto *remove=buttons->addButton(tr("Remove card"),QDialogButtonBox::DestructiveRole);
            remove->setObjectName("expansionRemove");
            connect(remove,&QPushButton::clicked,this,[this]{ choice=-2; accept(); });
        }
        page->addWidget(buttons);
        QStringList groups;
        int initial=0;
        for (const auto &c : choices) {
            if (!groups.contains(c.category)) {
                groups.append(c.category);
                auto *item=new QListWidgetItem(settingsIcon(c.icon),c.category,categories);
                item->setSizeHint(QSize(0,fontMetrics().height()+15));
            }
            if (c.installed && replacing) initial=groups.indexOf(c.category);
        }
        // Search in the selected family. No flat cross-category list.
        auto update=[=,&choices] {
            auto *item=list->currentItem();
            choice=item ? item->data(0,Qt::UserRole).toInt() : -1;
            apply->setEnabled(choice>=0 && !(replacing && choices[choice].installed));
            if (choice<0) {
                help->setText(choices.isEmpty()?tr("No available device fits this slot on the selected machine."):tr("No matching cards in this category."));
                return;
            }
            const auto &c=choices[choice];
            QString info=c.installed?tr("Currently installed."):tr("Compatible with this slot.");
            if (c.partial) info=tr("86Box supports this bus. The physical width or voltage key is unverified.");
            if (c.binding==pciBridge) info=tr("Uses this PCI slot and adds a separate board with nine PCI slots.");
            if (c.binding==isaRiser) info=tr("Uses this ISA slot and adds a passive eight-slot riser sharing the host bus.");
            help->setText(c.title+"\n"+info);
        };
        auto refill=[=,&choices] {
            QSignalBlocker block(list);
            list->clear();
            QTreeWidgetItem *selected=nullptr;
            list->setSortingEnabled(false);
            for (int i=0;i<choices.size();++i) {
                const auto &c=choices[i];
                if (!categories->currentItem() || c.category!=categories->currentItem()->text()) continue;
                if (!(c.title+" "+c.id+" "+c.bus).contains(search->text().trimmed(),Qt::CaseInsensitive)) continue;
                auto *row=new QTreeWidgetItem(list,{c.title,c.bus});
                row->setData(0,Qt::UserRole,i);
                row->setSizeHint(0,QSize(0,fontMetrics().height()+9));
                row->setToolTip(0,c.title);
                if (c.installed) {
                    row->setIcon(0,style()->standardIcon(QStyle::SP_DialogApplyButton));
                    selected=row;
                }
            }
            list->setSortingEnabled(true);
            list->setCurrentItem(selected?selected:list->topLevelItem(0));
            update();
        };
        connect(list,&QTreeWidget::currentItemChanged,this,update);
        connect(list,&QTreeWidget::itemActivated,this,[=]{ if (apply->isEnabled()) apply->click(); });
        connect(search,&QLineEdit::textChanged,this,refill);
        connect(categories,&QListWidget::currentRowChanged,this,refill);
        connect(buttons,&QDialogButtonBox::accepted,this,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
        categories->setCurrentRow(initial);
        refill();
        search->setFocus();
    }
};
}
void SettingsExpansion::ensureCardPages()
{
    for (int page:{Settings::PAGE_DISPLAY,Settings::PAGE_SOUND,Settings::PAGE_NETWORK,
                   Settings::PAGE_PORTS,Settings::PAGE_STORAGE,Settings::PAGE_OTHER})
        settings->ensurePage(page);
}

void SettingsExpansion::chooseCard(int row)
{
    if (row<0 || row>=board().connectors.size()) return;
    ensureCardPages();
    syncDevices();
    Slot slot=board().connectors[row];
    auto old=assignments.value(slot.id);

    if (!slot.bay.isEmpty())
        for (const auto &other : board().connectors)
            if (other.bay==slot.bay && slot.id!=other.id && assignments.contains(other.id)) {
                QMessageBox::information(this,tr("Shared position"),tr("Remove the card from the other connector in this position first."));
                return;
            }
    if (extender(old.control)) {
        const auto &child=children.at(hosts.indexOf(slot.id));
        for (const auto &s : child.connectors)
            if (assignments.contains(s.id)) {
                QMessageBox::information(this,tr("Expansion board"),tr("Remove all cards from the expansion board before replacing or removing it."));
                return;
            }
    }
    const auto machineId=settings->currentMachine();
    QVector<Choice> choices;
    QSet<QString> seen;
    auto controls=cardControls(machineId);
    // For replacement, prefer the existing instance over any free instance.
    std::stable_partition(controls.begin(),controls.end(),[&](const Control &c){return c.name==old.control;});
    for (const auto &control : controls) {
        auto key=QString::fromLatin1(control.name);
        auto *combo=settings->findChild<QComboBox *>(key);
        auto *check=settings->findChild<QCheckBox *>(key);
        bool current=control.name==old.control;
        if (control.single) {
            if (!check || !check->isEnabled() || (!current && check->isChecked())) continue;
        } else if (!combo || !combo->isEnabled() || (!current && combo->currentData().toInt()!=0)) continue;
        for (int i=0;i<(control.single ? 1 : combo->count());++i) {
            const device_t *dev=control.single ? control.single : cardAt(combo,control,i);
            if (!dev || !dev->internal_name) continue;
            const QString id=QString::fromUtf8(dev->internal_name);
            auto physical=Expansion::cardPhysical(id,dev->flags,layout.cardProfiles.value(id));
            auto match=compatible(physical,slot.physical);
            if (match==Match::No) continue;
            const auto signature=control.category+"/"+id;
            if (seen.contains(signature)) continue;
            seen.insert(signature);
            choices.append({control.name,control.category,control.icon,id,
                control.single ? check->text().remove('&') : cleanName(combo->itemText(i)),
                physicalName(physical),control.single ? QVariant(true) : combo->itemData(i),
                current && old.card==id,match==Match::BusOnly});
        }
    }
    if (!active) {
        const bool pci=slot.physical.bus==Bus::Pci;
        const bool isa=slot.physical.bus==Bus::Isa || slot.physical.bus==Bus::Eisa || slot.physical.bus==Bus::Vlb;
        const auto key=pci?pciBridge:isaRiser;
        bool exists=false;
        for (auto it=assignments.cbegin();it!=assignments.cend();++it)
            if (it.key()!=slot.id && it->control==key) exists=true;
        if (!exists && ((pci && machine_has_bus(machineId,MACHINE_BUS_PCI) && machine!="presario2240" && machine!="presario4500") ||
                        (isa && machine_has_bus(machineId,MACHINE_BUS_ISA)))) {
            choices.append({key,tr("Expansion boards"),"isa_memory",QString::fromLatin1(key),adapterName(key),
                pci ? "PCI" : "ISA",{},old.control==key});
        }
    }
    std::stable_sort(choices.begin(),choices.end(),[](const Choice &a,const Choice &b) {
        return a.category.localeAwareCompare(b.category)<0;
    });
    CardPicker dialog(this,choices,tr("Slot %1 · %2").arg(row+1).arg(Expansion::slotName(slot)),assignedName(slot.id));
    if (dialog.exec()!=QDialog::Accepted || dialog.choice==-1) return;
    const auto chosen=dialog.choice>=0 ? choices.at(dialog.choice) : Choice{};
    auto setDevice=[&](const QByteArray &binding,const QVariant &value) {
        if (binding.isEmpty() || extender(binding)) return true;
        const auto name=QString::fromLatin1(binding);
        if (auto *check=settings->findChild<QCheckBox *>(name)) {
            if (!check->isEnabled()) return false;
            check->setChecked(value.toBool());
            return check->isChecked()==value.toBool();
        }
        auto *combo=settings->findChild<QComboBox *>(name);
        if (!combo || !combo->isEnabled()) return false;
        int idx=combo->findData(value);
        if (idx<0) return false;
        combo->setCurrentIndex(idx);
        return combo->currentData()==value;
    };
    auto *prior=settings->findChild<QComboBox *>(QString::fromLatin1(old.control));
    QVariant restore=prior ? prior->currentData() : QVariant(true);
    bool different=chosen.binding!=old.control;
    if ((different && !setDevice(old.control,0)) || !setDevice(chosen.binding,chosen.value)) {
        setDevice(old.control,restore);
        QMessageBox::information(this,tr("Expansion card"),tr("This device is required or its configuration changed. The previous selection was kept."));
        refresh();
        return;
    }
    assignments.remove(slot.id);
    if (!chosen.binding.isEmpty()) assignments.insert(slot.id,{chosen.binding,chosen.id});
    if (extender(chosen.binding) || extender(old.control)) {
        rebuildBoards();
        if (extender(chosen.binding)) tabs->setCurrentIndex(hosts.indexOf(slot.id)+1);
        else preview->navigate(row+FirstSlot);
    } else refresh();
}
int SettingsExpansion::changed() const
{
    if (preview->appearances != preview->savedAppearances || layoutPath != savedPath || assignments.size() != savedAssignments.size())
        return 1;
    for (auto it = assignments.cbegin(); it != assignments.cend(); ++it) {
        const auto saved = savedAssignments.value(it.key());
        if (saved.control != it->control || saved.card != it->card || assignedName(it.key()).isEmpty())
            return 1;
    }
    return 0;
}

void SettingsExpansion::save()
{
    syncDevices();
    const auto target = section();
    for (const auto &key:preview->savedAppearances.keys())
        if (!preview->appearances.contains(key)) config_delete_var(target.constData(),key.toUtf8().constData());
    for (auto it=preview->appearances.cbegin();it!=preview->appearances.cend();++it)
        config_set_string(target.constData(),it.key().toUtf8().constData(),it.value().toUtf8().constData());
    // Refresh all keys so moving or removing a bridge cannot leave orphan routes.
    config_delete_var(target.constData(),"pci_bridge");
    auto route=[&](const char *prefix,int n,QString id={}) {
        auto key=QByteArray(prefix)+QByteArray::number(n);
        if (id.isEmpty()) config_delete_var(target.constData(),key.constData());
        else config_set_string(target.constData(),key.constData(),id.toUtf8().constData());
    };
    int number=0;
    int downstream=0;
    for (const auto &slot : layout.connectors) {
        if (slot.physical.bus!=Bus::Pci) continue;
        ++number;
        auto a=assignments.value(slot.id);
        if (a.control==pciBridge) {
            config_set_int(target.constData(),"pci_bridge",number);
            route("pci_slot_",number);
            for (const auto &s : children.at(hosts.indexOf(slot.id)).connectors)
                route("pci_child_",++downstream,assignments.value(s.id).card);
        } else route("pci_slot_",number,a.card);
    }
    while (number<32) route("pci_slot_",++number);
    while (downstream<9) route("pci_child_",++downstream);
    config_set_string(target.constData(), "layout", layoutPath.toUtf8().constData());
    for (auto it = savedAssignments.cbegin(); it != savedAssignments.cend(); ++it) {
        if (!assignments.contains(it.key()) || assignedName(it.key()).isEmpty())
            config_delete_var(target.constData(), allocationKey(it.key()).constData());
    }
    for (auto it = assignments.cbegin(); it != assignments.cend(); ++it) {
        if (!assignedName(it.key()).isEmpty()) {
            const auto value = it->control + "|" + it->card.toUtf8();
            config_set_string(target.constData(), allocationKey(it.key()).constData(), value.constData());
        }
    }
}
