/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          86Box VM manager system details section module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include "qt_vmmanager_detailsection.hpp"
#include <QClipboard>
#include <QMenu>
#include <QVBoxLayout>
#include "ui_qt_vmmanager_detailsection.h"

#include <QPushButton>
#include "qt_util.hpp"

#define HEADER_STYLESHEET "background-color: palette(midlight);"

const QString VMManagerDetailSection::sectionSeparator = ";";
using namespace VMManager;

VMManagerDetailSection::
    VMManagerDetailSection(const QString &sectionName)
    : ui(new Ui::DetailSection)
{
    ui->setupUi(this);
    ui->collapseButtonHolder->setStyleSheet(HEADER_STYLESHEET);
    ui->collapseButtonHolder->setContentsMargins(3, 2, 0, 2);
    auto *header = new QLabel(sectionName, ui->collapseButtonHolder);
    header->setStyleSheet("font-weight: bold;");
    ui->collapseButtonHolder->layout()->addWidget(header);
    ui->horizontalLayout->addStretch();
    frameGridLayout = new QGridLayout(ui->detailFrame);
#if defined(Q_OS_WINDOWS) || defined(Q_OS_LINUX)
    frameGridLayout->setContentsMargins(10, 0, 0, 10);
#else
    frameGridLayout->setContentsMargins(0, 0, 0, 10);
#endif
    ui->detailFrame->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
    setVisible(false);
}

VMManagerDetailSection::~VMManagerDetailSection()
{
    delete ui;
}

void
VMManagerDetailSection::addSection(const QString &name, const QString &value, VMManager::Display::Name displayField)
{
    const auto new_section = DetailSection { name, value, displayField };
    sections.push_back(new_section);
}

void
VMManagerDetailSection::setSections()
{
    constexpr int visibleLimit = 4;
    int row = 0;
    frameGridLayout->setColumnStretch(1, 1);
    for (const auto &section : sections) {
        const auto lines = section.value.split(sectionSeparator, Qt::SkipEmptyParts);
        if (lines.isEmpty())
            continue;

        auto *key = new QLabel;
        key->setTextFormat(Qt::PlainText);
        key->setText(QCoreApplication::translate("", (section.name + ":").toUtf8().constData()));
        frameGridLayout->addWidget(key, row, 0, Qt::AlignLeft | Qt::AlignTop);

        auto *values = new QWidget;
        auto *list = new QVBoxLayout(values);
        list->setContentsMargins(0, 0, 0, 0);
        list->setSpacing(frameGridLayout->verticalSpacing());
        frameGridLayout->addWidget(values, row++, 1);

        auto addDevice = [this, field = section.field, list](const QString &line, int index) {
            auto *label = new QLabel;
            label->setTextFormat(Qt::RichText);
            label->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
            label->setFocusPolicy(Qt::StrongFocus);
            label->setText(QStringLiteral("<a href=\"settings\" style=\"text-decoration:none\">%1</a>").arg(line.toHtmlEscaped()));
            label->setToolTip(tr("Open Settings"));
            connect(label, &QLabel::linkActivated, this, [this, field, index] {
                emit propertyActivated(field, index);
            });
            label->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(label, &QLabel::customContextMenuRequested, this, [label, line](const QPoint &pos) {
                QMenu menu;
                auto *copy = menu.addAction(tr("Copy value"));
                if (menu.exec(label->mapToGlobal(pos)) == copy)
                    QApplication::clipboard()->setText(line);
            });
            list->insertWidget(index, label, 0, Qt::AlignLeft);
        };
        const int count = lines.size();
        for (int i = 0; i < qMin(count, visibleLimit); ++i)
            addDevice(lines.at(i), i);

        if (count > visibleLimit) {
            auto *toggle = new QLabel;
            toggle->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
            toggle->setFocusPolicy(Qt::StrongFocus);
            list->addWidget(toggle, 0, Qt::AlignLeft);
            const auto update = [toggle, count](bool expanded) {
                const auto text = expanded ? tr("Show fewer") : tr("Show %1 more").arg(count - visibleLimit);
                toggle->setText(QStringLiteral("<a href=\"toggle\">%1</a>").arg(text.toHtmlEscaped()));
            };
            update(false);
            connect(toggle, &QLabel::linkActivated, toggle, [list, count, lines, addDevice, update, expanded = false]() mutable {
                expanded = !expanded;
                for (int i = visibleLimit; i < count; ++i) {
                    if (i == list->count() - 1)
                        addDevice(lines.at(i), i);
                    else
                        list->itemAt(i)->widget()->setVisible(expanded);
                }
                update(expanded);
            });
        }
    }
    setVisible(row != 0);
}
void
VMManagerDetailSection::clear()
{
    sections.clear();
    setVisible(false);

    while (frameGridLayout->count()) {
        auto *item = frameGridLayout->takeAt(0);
        delete item->widget();
        delete item;
    }
}

#ifdef Q_OS_WINDOWS
void
VMManagerDetailSection::updateStyle()
{
    /* Reapply the stylesheet so that it picks up the new palette */
    ui->collapseButtonHolder->setStyleSheet("");
    ui->collapseButtonHolder->setStyleSheet(HEADER_STYLESHEET);
}
#endif
