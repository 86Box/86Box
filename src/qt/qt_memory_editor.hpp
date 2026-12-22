/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "qt_memory_banks.hpp"
#include "qt_spd_editor.hpp"
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace Expansion::Memory {

inline QString capacity(int kib)
{
    return kib % 1024 ? QCoreApplication::translate("SettingsExpansion", "%1 KB").arg(kib)
                      : QCoreApplication::translate("SettingsExpansion", "%1 MB").arg(kib/1024);
}

inline QString rankDescription(int kib)
{
    const int mb = kib / 1024;
    int first = spd_floor_power(mb);
    if (first == mb) first /= 2;
    return QCoreApplication::translate("SettingsExpansion", "%1 + %2 MB").arg(first).arg(mb-first);
}

inline QString spdAddress(int mask, int index)
{
    const int slot = spdSlot(mask, index);
    return slot < 0 ? QString() : "SPD 0x" + QString::number(SPD_BASE_ADDR + slot, 16);
}

// Stage both the total and the module map. Neither the machine selector
// nor the persisted VM configuration changes when this dialog is cancelled.
inline bool editModules(QDialog &dialog, QSpinBox *source, int unitKiB,
                        const QVector<Group> &groups, int selected, QByteArray &custom,
                        Profiles &profiles, int board, bool ecc, int type)
{
    Profiles staged = profiles;
    QObject scope;
    auto tr = [](const char *s) { return QCoreApplication::translate("SettingsExpansion", s); };
    auto *outer = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    outer->addLayout(form);
    auto *mode = new QComboBox(&dialog);
    mode->setObjectName("memoryPopulation");
    mode->addItem(tr("Automatic"));
    auto *amount = new QSpinBox;
    amount->setObjectName("expansionRAM");
    amount->setRange(source->minimum(),source->maximum());
    amount->setSingleStep(source->singleStep());
    amount->setSuffix(source->suffix());
    amount->setValue(source->value());
    amount->setEnabled(source->isEnabled());
    auto *total = new QLabel;
    auto *range = new QLabel(tr("Range: %1 to %2%3").arg(source->minimum()).arg(source->maximum()).arg(source->suffix()));
    int initial = 0;
    QVector<QVector<QComboBox *>> editors;
    QVector<QWidget *> pages;
    if (!groups.isEmpty())
        form->addRow(tr("Modules:"), mode);
    else
        mode->hide();
    auto *amountLabel = new QLabel(tr("Memory size:"));
    form->addRow(amountLabel, amount);
    form->addRow(total);
    const int original = source->value() * unitKiB;
    for (const auto &g : groups) {
        const auto name = g.width == 64 ? tr("168-pin DIMM") : g.width == 32 ? tr("72-pin SIMM") : tr("30-pin SIMM");
        mode->addItem(name);
        auto *page = new QWidget;
        auto *bankForm = new QFormLayout(page);
        bankForm->setContentsMargins(0,0,0,0);
        form->addRow(page);
        pages.append(page);
        auto sizes = g.decode(custom, original);
        if (!sizes.isEmpty()) initial = mode->count()-1;
        else sizes = g.automatic(original);
        QVector<QComboBox *> entries;
        for (int i = 0; i < g.count(); ++i) {
            auto *box = new QComboBox;
            box->setObjectName("memoryBank" + QString::number(i+1));
            box->addItem(tr("Empty"), 0);
            for (int size : g.choices()) {
                auto text = capacity(size);
                if (g.perBank > 1)
                    text = tr("%1 × %2").arg(g.perBank).arg(text);
                if (g.mask && (size & (size-1)))
                    text += " (" + rankDescription(size) + ")";
                box->addItem(text, size);
            }
            box->setCurrentIndex(qMax(0, box->findData(sizes.value(i))));
            QString title = g.width == 64 ? tr("DIMM %1").arg(i+1) : tr("Bank %1").arg(i+1);
            const int slot = spdSlot(g.mask, i);
            if (slot < 0) {
                bankForm->addRow(title, box);
            } else {
                title += " · " + spdAddress(g.mask, i);
                auto *row = new QHBoxLayout;
                auto *button = new QPushButton(tr("Custom SPD…"));
                button->setMinimumWidth(button->sizeHint().width() + 8);
                button->setObjectName("spdEdit" + QString::number(i+1));
                button->setAutoDefault(false);
                row->addWidget(box, 1);
                row->addWidget(button);
                bankForm->addRow(title, row);
                auto updateButton = [&, slot, box, button] {
                    button->setEnabled(box->currentData().toInt() > 0);
                    button->setText(staged.contains(slot) ? tr("Custom SPD…") : tr("SPD…"));
                };
                QObject::connect(box, qOverload<int>(&QComboBox::currentIndexChanged), &scope,
                                 [&, slot, updateButton] {
                    staged.remove(slot);
                    updateButton();
                });
                QObject::connect(button, &QPushButton::clicked, &scope, [&, title, slot, box, updateButton] {
                    spd_t module{};
                    spd_build_module(&module, board, ecc, type, box->currentData().toInt()/1024);
                    SpdEditor editor(&dialog, title, module, staged.value(slot));
                    if (editor.exec() != QDialog::Accepted) return;
                    if (editor.resultImage.isEmpty()) staged.remove(slot);
                    else staged[slot] = editor.resultImage;
                    updateButton();
                    dialog.adjustSize();
                });
                updateButton();
            }
            entries.append(box);
        }
        editors.append(entries);
    }
    form->addRow(range);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    outer->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);

    int value = 0;
    QByteArray key;
    auto update = [&]() {
        const int index = mode->currentIndex()-1;
        key.clear();
        if (index < 0) {
            value = amount->minimum() + ((amount->value()-amount->minimum())/amount->singleStep())*amount->singleStep();
            buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
            return;
        }
        const auto &g = groups[index];
        key = g.prefix;
        int sum = 0;
        for (int i = 0; i < g.count(); ++i) {
            int bank = editors[index][i]->currentData().toInt() * g.perBank;
            if (i) key += ',';
            key += QByteArray::number(bank);
            sum += bank;
        }
        total->setText(tr("%1 total").arg(capacity(sum)));
        value = sum / unitKiB;
        bool valid = sum > 0 && sum % unitKiB == 0 && value >= source->minimum() &&
                     value <= source->maximum() && (value-source->minimum()) % source->singleStep() == 0;
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
    };
    auto change = [&]() {
        const int index = mode->currentIndex()-1;
        amountLabel->setVisible(index < 0);
        amount->setVisible(index < 0);
        total->setVisible(index >= 0);
        for (int i = 0; i < pages.size(); ++i)
            pages[i]->setVisible(i == index);
        if (index >= 0) {
            const auto &g = groups[index];
            const int pos = int(g.indices.indexOf(selected));
            if (pos >= 0 && pos/g.perBank < g.count())
                editors[index][pos/g.perBank]->setFocus();
        }
        update();
        dialog.adjustSize();
    };
    mode->setCurrentIndex(initial);
    QObject::connect(mode,qOverload<int>(&QComboBox::currentIndexChanged),&scope,change);
    QObject::connect(amount,qOverload<int>(&QSpinBox::valueChanged),&scope,update);
    for (const auto &page : editors)
        for (auto *box : page)
            QObject::connect(box,qOverload<int>(&QComboBox::currentIndexChanged),&scope,update);
    change();
    if (dialog.exec() != QDialog::Accepted) return false;
    if (!groups.isEmpty()) {
        const int index = mode->currentIndex() - 1;
        profiles = index >= 0 && groups[index].mask ? staged : Profiles{};
    }
    custom = key;
    source->setValue(value);
    return true;
}
} // namespace Expansion::Memory
