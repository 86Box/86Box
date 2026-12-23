/*
 * 86Box    Shared Classic and Expansion Pentium revision picker.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QComboBox>
#include <QCoreApplication>
#include <QSignalBlocker>
extern "C" {
#include "pentium_stepping.h"
}

namespace ProcessorRevision {
inline QString title(const pentium_step_t &step)
{
    const auto signature=QString::number(step.signature,16).rightJustified(4,'0').toUpper();
    return QStringLiteral("%1 · %2h · %3").arg(QString::fromLatin1(step.revision),signature,
                                              QString::fromLatin1(step.spec));
}

inline void populate(QComboBox *box,QWidget *label,const cpu_family_t &family,int model,int preferred)
{
    const QSignalBlocker block(box);
    box->clear();
    auto tr=[](const char *s){return QCoreApplication::translate("SettingsMachine",s);};
    box->addItem(tr("Default"),0);
    for (int i=1;i<PENTIUM_STEP_COUNT;++i) {
        const auto *step=pentium_step_for(&family,&family.cpus[model],i);
        if (!step) continue;
        QString name=title(*step);
        if (step->fdiv) name+=tr(" · FDIV bug");
        box->addItem(name,i);
        box->setItemData(box->count()-1,step->fdiv ? tr("FDIV and F00F errata") : tr("F00F erratum"),Qt::ToolTipRole);
    }
    const auto row=box->findData(preferred);
    box->setCurrentIndex(row<0 ? 0 : row);
    if (box->count()>1)
        box->setItemData(0,tr("F00F erratum"),Qt::ToolTipRole);
    box->setVisible(box->count()>1);
    label->setVisible(box->count()>1);
}

inline const pentium_step_t *selected(const QComboBox *box)
{
    const auto index=box->currentData().toInt();
    return index>0 && index<PENTIUM_STEP_COUNT ? &pentium_steps[index] : nullptr;
}
}
