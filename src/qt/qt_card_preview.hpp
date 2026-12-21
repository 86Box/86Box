/*
 * 86Box    Expansion card preview in the picker and device properties.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "qt_card_art.hpp"
#include <QAbstractButton>
#include <QComboBox>
#include <QCheckBox>
#include <QGridLayout>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMouseEvent>
#include <QPointer>
#include <QResource>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <QVBoxLayout>

namespace Expansion {
namespace CardArt {

inline bool mountArtwork(QObject *owner)
{
    if (QFile::exists(":/expansion/card_models.json")) return true;
    // Only the installed pack, never a resource supplied by a VM.
    QString path=QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
    if (path.endsWith("/Contents/MacOS")) path+="/../Resources";
#endif
    path+="/86Box-expansion.rcc";
    if (!QResource::registerResource(path)) return false;
    QObject::connect(owner,&QObject::destroyed,[path] { QResource::unregisterResource(path); });
    return true;
}

class Face final : public QWidget {
    const Model &model;
    const BoardArt art;
    QComboBox *parts;
public:
    QHash<QString,QComboBox *> controls;
    Face(const Model &m,QComboBox *box) : model(m),parts(box)
    {
        setMouseTracking(true);
        setObjectName("expansionCardFace");
        setMinimumSize(270,140);
        connect(parts,qOverload<int>(&QComboBox::currentIndexChanged),this,[this] { update(); });
    }

    int hit(QPoint point) const
    {
        const auto body=placement(model,rect());
        const auto pos=(QPointF(point)-body.topLeft())*(model.body().width()/body.width());
        // The near SIMM can obscure the one behind it.
        for (int i=int(model.board.components.size())-1;i>=0;--i)
            if (model.visiblePart(i).contains(pos)) return i;
        return -1;
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int i=hit(e->pos());
        setCursor(i>=0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        setToolTip(i>=0 ? parts->itemText(i+1) : QString());
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button()!=Qt::LeftButton) return QWidget::mousePressEvent(e);
        const int index=hit(e->pos());
        parts->setCurrentIndex(index+1);
        if (index<0) return;
        const auto &part=model.board.components.at(index);
        const auto key=part.package.contains("populated") || model.memory.value("chips").toArray().contains(part.model)
                     ? model.memoryKey() : settingKey(part);
        if (auto *control=controls.value(key)) {
            control->setFocus();
            control->showPopup();
        }
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        drawFace(p,art,model,rect(),parts->currentIndex()-1);
    }
};

// One face for both the paused Settings preview and the modeless
// running-machine view. The appearance selector never changes guest I/O.
class PostViewer final : public QDialog {
    Model model;
    Face *face;
public:
    PostViewer(QWidget *parent,Model probe,Model compact) : QDialog(parent),model(probe)
    {
        setWindowTitle(QCoreApplication::translate("SettingsExpansion","POST Card"));
        auto *page=new QVBoxLayout(this);
        auto *style=new QComboBox;
        style->addItem(QStringLiteral("Micro 2000 POST Probe (1993)"));
        if (compact.valid()) style->addItem(QStringLiteral("ASUS PORT_80H Rev. 1.0"));
        page->addWidget(style);
        auto *parts=new QComboBox;
        face=new Face(model,parts);
        page->addWidget(face,1);
        auto *footer=new QHBoxLayout;
        footer->addWidget(parts,1);
        auto *close=new QDialogButtonBox(QDialogButtonBox::Close);
        connect(close,&QDialogButtonBox::rejected,this,&QDialog::reject);
        footer->addWidget(close);
        page->addLayout(footer);
        auto change=[this,parts,probe,compact](int index) {
            const int code=model.postCode;
            model=index ? compact : probe;
            model.postCode=code;
            parts->clear();
            parts->addItem(QCoreApplication::translate("SettingsExpansion","All components"));
            for (const auto &part : model.board.components)
                parts->addItem(part.model.isEmpty() ? part.label : part.model+"  ·  "+part.label);
            face->update();
        };
        connect(style,qOverload<int>(&QComboBox::currentIndexChanged),this,change);
        change(0);
        resize(620,625);
    }

    void setCode(int code)
    {
        if (model.postCode==code) return;
        model.postCode=code;
        face->update();
    }
};

inline int optionValue(const QComboBox *box)
{
    const auto bios=box->currentData(BiosNameRole);
    return bios.isValid() ? biosMemory(bios.toString()) : box->currentData().toInt();
}

inline void populateInspector(QDialog &dialog,Model &model,const QString &title,QWidget *form)
{
    dialog.setObjectName("expansionCardInspector");
    dialog.setWindowTitle(title);
    auto *page=new QVBoxLayout(&dialog);
    auto *heading=new QLabel(title);
    heading->setTextFormat(Qt::PlainText);
    auto bold=heading->font();
    bold.setBold(true);
    heading->setFont(bold);
    auto *line=new QHBoxLayout;
    line->addWidget(heading,1);
    line->addWidget(new QLabel(model.edge.value("label").toString()));
    page->addLayout(line);
    auto *parts=new QComboBox;
    parts->setObjectName("expansionCardPart");
    parts->addItem(QCoreApplication::translate("SettingsExpansion","All components"));
    auto *face=new Face(model,parts);
    page->addWidget(face,1);

    // Share the device's filtered choice models, but stage selection locally.
    auto *grid=new QGridLayout;
    page->addLayout(grid);
    if (form) for (const auto &key : model.keys()) {
        auto *source=form->findChild<QComboBox *>(key);
        auto *check=form->findChild<QCheckBox *>(key);
        auto *widget=source ? static_cast<QWidget *>(source) : static_cast<QWidget *>(check);
        if (!widget || !widget->isEnabled() || (source && source->count()<2)) continue;
        auto *box=new QComboBox;
        const bool memory=key==model.memoryKey();
        box->setObjectName(memory ? QStringLiteral("expansionCardMemory") : "expansionCard_"+key);
        if (source) {
            box->setModel(source->model());
            box->setCurrentIndex(source->currentIndex());
            QObject::connect(&dialog,&QDialog::accepted,source,[source,box] {
                if (box->currentIndex()>=0) source->setCurrentIndex(box->currentIndex());
            });
        } else {
            box->addItem(QCoreApplication::translate("SettingsExpansion","Off"),0);
            box->addItem(QCoreApplication::translate("SettingsExpansion","On"),1);
            box->setCurrentIndex(check->isChecked());
            QObject::connect(&dialog,&QDialog::accepted,check,[check,box] {
                check->setChecked(box->currentIndex()==1);
            });
        }
        QString labelText=QCoreApplication::translate("DeviceConfig","Memory size");
        if (!memory) {
            for (const auto &part : model.board.components) {
                if (settingKey(part)!=key) continue;
                labelText=part.type==Part::Chip ? QCoreApplication::translate("DeviceConfig","SID chip") : part.label;
                break;
            }
        }
        auto *label=new QLabel(labelText);
        label->setBuddy(box);
        const int n=face->controls.size();
        grid->addWidget(label,n/3,2*(n%3));
        grid->addWidget(box,n/3,2*(n%3)+1);
        face->controls.insert(key,box);
    }
    const auto refresh=[face,parts,&model] {
        for (auto it=face->controls.constBegin();it!=face->controls.constEnd();++it)
            if (it.value()->currentIndex()>=0) model.setOption(it.key(),optionValue(it.value()));
        for (int i=0;i<model.board.components.size();++i) {
            const auto &part=model.board.components.at(i);
            const auto pins=part.package.value("pins").toInt();
            const auto form=part.package.value("form").toString().toUpper();
            auto label=part.label;
            if (!part.model.isEmpty()) label=part.model+"  ·  "+label;
            if (part.type==Part::Chip && pins) label+="  ·  "+form+"-"+QString::number(pins);
            else if (pins && !Switches::mapped(part)) label+=QCoreApplication::translate("SettingsExpansion","  ·  %1 pins").arg(pins);
            const auto occupied=part.package.value("populated");
            if (occupied.isBool()) {
                const auto state=occupied.toBool() ? QCoreApplication::translate("SettingsExpansion","Installed")
                                                   : QCoreApplication::translate("SettingsExpansion","Empty");
                label+="  ·  "+state;
            }
            if (i+1==parts->count()) parts->addItem(label);
            else parts->setItemText(i+1,label);
        }
        face->update();
    };
    refresh();
    for (auto *box : face->controls)
        QObject::connect(box,qOverload<int>(&QComboBox::currentIndexChanged),face,refresh);
    const bool editable=!face->controls.isEmpty();
    auto *footer=new QHBoxLayout;
    footer->addWidget(parts,1);
    auto *buttons=new QDialogButtonBox(editable ? QDialogButtonBox::Ok|QDialogButtonBox::Cancel
                                              : QDialogButtonBox::StandardButtons(QDialogButtonBox::Close));
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    footer->addWidget(buttons);
    page->addLayout(footer);
    const auto bounds=model.bounds();
    dialog.resize(780,qRound(750*bounds.height()/bounds.width())+100+(editable ? grid->sizeHint().height()+10 : 0));
}

inline void inspect(QWidget *parent,Model model,const QString &title,QWidget *form=nullptr)
{
    if (!model.valid()) return;
    if (model.diagnostic) {
        PostViewer dialog(parent,model,Library().resolve("postcard_asus"));
        dialog.exec();
        return;
    }
    QDialog dialog(parent);
    populateInspector(dialog,model,title,form);
    dialog.exec();
}

// One lightweight thumbnail per dialog. Replacing the selection also
// clears obsolete artwork when filtering the card list down to zero.
class Preview final : public QAbstractButton {
    const Library library;
    const BoardArt art;
    Model model;
    QPointer<QWidget> settingsForm;
    QVector<QMetaObject::Connection> bindings;
    QString title;
public:
    explicit Preview(QWidget *parent=nullptr) : QAbstractButton(parent)
    {
        setObjectName("expansionCardPreview");
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setToolTip(QCoreApplication::translate("SettingsExpansion","View card…"));
        setFixedHeight(116);
        hide();
        connect(this,&QAbstractButton::clicked,this,[this] { inspect(this,model,title,settingsForm); });
    }

    const Library &catalogue() const { return library; }
    QSize sizeHint() const override { return {180,height()}; }

    void showModel(Model next,const QString &name)
    {
        for (const auto &binding : bindings) disconnect(binding);
        bindings.clear();
        settingsForm=nullptr;
        title=name;
        setAccessibleName(toolTip()+" "+name);
        model=std::move(next);
        setVisible(model.valid());
        update();
    }

    void showCard(const QString &id,const QString &name,QWidget *form=nullptr)
    {
        showModel(library.resolve(id),name);
        if (!form) return;
        settingsForm=form;
        for (const auto &key : model.keys()) {
            if (auto *box=form->findChild<QComboBox *>(key)) {
                auto sync=[this,key,box] {
                    if (box->currentIndex()<0) return;
                    model.setOption(key,optionValue(box));
                    update();
                };
                bindings.append(connect(box,qOverload<int>(&QComboBox::currentIndexChanged),this,sync));
                sync();
            } else if (auto *check=form->findChild<QCheckBox *>(key)) {
                auto sync=[this,key](bool on) { model.setOption(key,on); update(); };
                bindings.append(connect(check,&QCheckBox::toggled,this,sync));
                sync(check->isChecked());
            }
        }
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        drawFace(p,art,model,rect().adjusted(3,3,-3,-3));
        if (hasFocus() || underMouse()) {
            QStyleOptionFocusRect option;
            option.initFrom(this);
            option.rect=rect().adjusted(1,1,-1,-1);
            style()->drawPrimitive(QStyle::PE_FrameFocusRect,&option,&p,this);
        }
    }
};

} // namespace CardArt
} // namespace Expansion
