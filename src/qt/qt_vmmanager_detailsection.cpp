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
    int  row   = 0;
    bool empty = true;

    for (const auto &section : sections) {
        QStringList sectionsToAdd = section.value.split(sectionSeparator);
        QLabel     *labelKey      = nullptr;

        int item = 0;
        for (const auto &line : sectionsToAdd) {
            if (line.isEmpty()) {
                // Don't bother adding entries if the values are blank
                continue;
            }

            const auto labelValue = new QLabel();
            labelValue->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
            const auto field = section.field;
            const int index = item++;
            labelValue->setTextFormat(Qt::RichText);
            labelValue->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
            labelValue->setFocusPolicy(Qt::StrongFocus);
            labelValue->setText(QStringLiteral("<a href=\"settings\" style=\"text-decoration:none\">%1</a>").arg(line.toHtmlEscaped()));
            labelValue->setToolTip(tr("Open Settings"));
            connect(labelValue, &QLabel::linkActivated, this, [this, field, index] {
                emit propertyActivated(field, index);
            });
            labelValue->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(labelValue, &QLabel::customContextMenuRequested, this, [labelValue, line](const QPoint &pos) {
                QMenu menu;
                auto *copy = menu.addAction(tr("Copy value"));
                if (menu.exec(labelValue->mapToGlobal(pos)) == copy)
                    QApplication::clipboard()->setText(line);
            });
            frameGridLayout->addWidget(labelValue, row, 1, Qt::AlignLeft);

            if (!labelKey) {
                labelKey = new QLabel();
                labelKey->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
                labelKey->setTextFormat(Qt::PlainText);
                labelKey->setText(QCoreApplication::translate("", QString(section.name + ":").toUtf8().data()));
                frameGridLayout->addWidget(labelKey, row, 0, Qt::AlignLeft);
            }

            const auto hSpacer = new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
            frameGridLayout->addItem(hSpacer, row, 2);
            empty = false;
            row++;
        }
    }

    if (!empty)
        setVisible(true);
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
