/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Device options that depend on the choice in another one.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis
 */
#include "qt_deviceconfig_depends.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
}

void
DeviceConfigDepends::add(const _device_config_ *config, QFormLayout *layout)
{
    const int row  = layout->rowCount() - 1;
    auto     *item = layout->itemAt(row, QFormLayout::FieldRole);

    if (item == nullptr)
        item = layout->itemAt(row, QFormLayout::SpanningRole);
    if ((item != nullptr) && (item->widget() != nullptr))
        options.append(Option { config, layout, item->widget(), -1, true });
}

void
DeviceConfigDepends::addMissing(const _device_config_ *config)
{
    options.append(Option { config, nullptr, nullptr, -1, false });
}

/* The choice in what an option depends on: the row of a list, or if a box is checked. */
int
DeviceConfigDepends::choiceFor(const Option &option) const
{
    const auto *field = options[option.selector].field;

    if (const auto *box = qobject_cast<const QCheckBox *>(field))
        return box->isChecked() ? 1 : 0;

    const auto *list = qobject_cast<const QComboBox *>(field);
    return (list != nullptr) ? list->currentIndex() : -1;
}

/* What such a choice stands for, as the device gets it. */
QByteArray
DeviceConfigDepends::valueOf(const Option &option, int row) const
{
    const auto *config = options[option.selector].config;
    const auto *list   = qobject_cast<const QComboBox *>(options[option.selector].field);

    if (list == nullptr)
        return QByteArray::number(row);

    const auto data = list->itemData(row);
    return ((config->type & CONFIG_TYPE_MASK) == CONFIG_BIOS) ? QByteArray(config->bios[data.toInt()].internal_name) : data.toString().toUtf8();
}

/* Without a choice, nothing applies. */
bool
DeviceConfigDepends::applies(const Option &option, int row) const
{
    return (row >= 0) && ((option.config->applies == nullptr) || option.config->applies(valueOf(option, row).constData()));
}

void
DeviceConfigDepends::show(Option &option)
{
    option.used = !isLeftOut(options[option.selector]) && applies(option, choiceFor(option));
    option.field->setVisible(option.used);
    if (auto *label = option.layout->labelForField(option.field))
        label->setVisible(option.used);
    for (auto *page = option.layout->parentWidget(); page != nullptr; page = page->parentWidget()) {
        if (page->layout() != nullptr)
            page->layout()->invalidate();
        page->updateGeometry(); /* The layout around it has its size too. */
    }
}

/* Goes through the options after the one that has changed. As each comes after the one
   that it depends on, this is right for those that depend on others of them too. */
void
DeviceConfigDepends::update(int selector)
{
    for (int i = selector + 1; i < options.size(); i++) {
        if ((options[i].selector >= 0) && (options[i].field != nullptr))
            show(options[i]);
    }
    if (changed)
        changed();
}

void
DeviceConfigDepends::start()
{
    QList<int> selectors;

    for (int i = 0; i < options.size(); i++) {
        auto &option = options[i];

        for (int j = 0; (option.config->depends_on != nullptr) && (j < i); j++) {
            const auto *field = options[j].field;

            if (!qstrcmp(options[j].config->name, option.config->depends_on)
                && ((field == nullptr) || (qobject_cast<const QComboBox *>(field) != nullptr) || (qobject_cast<const QCheckBox *>(field) != nullptr)))
                option.selector = j;
        }
        if ((option.config->depends_on != nullptr) && (option.selector < 0))
            pclog("Device settings: \"%s\" depends on \"%s\", which is no list or box before it\n", option.config->name, option.config->depends_on);
        if ((option.selector >= 0) && !selectors.contains(option.selector))
            selectors.append(option.selector);
    }

    for (const int selector : selectors) {
        if (auto *list = qobject_cast<QComboBox *>(options[selector].field))
            connect(list, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, selector] { update(selector); });
        else if (auto *box = qobject_cast<QCheckBox *>(options[selector].field))
            connect(box, &QCheckBox::toggled, this, [this, selector] { update(selector); });
    }
    update(-1);
}

bool
DeviceConfigDepends::isLeftOut(const Option &option) const
{
    if (!option.used)
        return true;
    for (const auto &group : options) {
        if ((group.field == option.layout->parentWidget()) && !group.used)
            return true;
    }

    return false;
}

bool
DeviceConfigDepends::isLeftOut(const _device_config_ *config) const
{
    for (const auto &option : options) {
        if (option.config == config)
            return isLeftOut(option);
    }

    return false;
}
