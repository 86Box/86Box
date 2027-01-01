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
#include "qt_filefield.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFormLayout>
#include <QLabel>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
}

static int
typeOf(const _device_config_ *config)
{
    return config->type & CONFIG_TYPE_MASK;
}

void
DeviceConfigDepends::add(const _device_config_ *config, QFormLayout *layout, const QString &setting)
{
    const int row  = layout->rowCount() - 1;
    auto     *item = layout->itemAt(row, QFormLayout::FieldRole);

    if (item == nullptr)
        item = layout->itemAt(row, QFormLayout::SpanningRole);
    if ((item != nullptr) && (item->widget() != nullptr))
        options.append(Option { config, layout, item->widget(), setting, -1, true, {} });
}

void
DeviceConfigDepends::addMissing(const _device_config_ *config)
{
    options.append(Option { config, nullptr, nullptr, QString(), -1, false, {} });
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
    return (typeOf(config) == CONFIG_BIOS) ? QByteArray(config->bios[data.toInt()].internal_name) : data.toString().toUtf8();
}

/* Without a choice, nothing applies. */
bool
DeviceConfigDepends::applies(const Option &option, int row) const
{
    return (row >= 0) && ((option.config->applies == nullptr) || option.config->applies(valueOf(option, row).constData()));
}

bool
DeviceConfigDepends::fits(const Option &option, int row, const char *choice) const
{
    return applies(option, row) && ((option.config->fits == nullptr) || option.config->fits(valueOf(option, row).constData(), choice));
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
    if (typeOf(option.config) == CONFIG_BIOS)
        listRoms(option);
}

/* If the wanted ROM does not fit, or its files are missing, the default is shown, or else
   the first that has files. Another choice can bring the wanted one back.
   What depends on this list comes after it, and the dialog looks at it when all is done. */
void
DeviceConfigDepends::listRoms(const Option &option)
{
    auto     *list      = static_cast<QComboBox *>(option.field);
    const int row       = choiceFor(option);
    int       wanted    = -1;
    int       byDefault = -1;
    int       first     = -1;

    list->blockSignals(true);
    list->clear();
    for (const auto &rom : option.roms) {
        const auto &bios = option.config->bios[rom.second];

        if (option.used && !fits(option, row, bios.internal_name))
            continue;
        if (option.setting == bios.internal_name)
            wanted = list->count();
        if (!qstrcmp(option.config->default_string, bios.internal_name))
            byDefault = list->count();
        if ((first < 0) && (bios.files_no > 0))
            first = list->count();
        list->addItem(rom.first, rom.second);
    }
    list->setCurrentIndex((wanted >= 0) ? wanted : ((byDefault >= 0) ? byDefault : first));
    list->blockSignals(false);
    list->setEnabled((list->count() > 1) || (list->currentIndex() < 0));
    list->setMinimumWidth(list->sizeHint().width()); /* Its own does not follow the names. */
}

void
DeviceConfigDepends::checkFile(const Option &option)
{
    auto      *field = static_cast<FileField *>(option.field);
    const auto name  = field->fileName().toUtf8();
    const bool bad   = option.used && !name.isEmpty() && !fits(option, choiceFor(option), name.constData());

    field->setWarning(bad ? QCoreApplication::translate("DeviceConfig", "This file cannot be used here.") : QString());
}

/* Selects the choice that a new file fits, if there is only one. */
void
DeviceConfigDepends::selectFor(const Option &option)
{
    auto      *box   = qobject_cast<QCheckBox *>(options[option.selector].field);
    auto      *list  = qobject_cast<QComboBox *>(options[option.selector].field);
    const auto name  = option.setting.toUtf8();
    const int  rows  = (list != nullptr) ? list->count() : ((box != nullptr) ? 2 : 0);
    int        found = -1;

    if (name.isEmpty())
        return;
    for (int row = 0; row < rows; row++) {
        if (!fits(option, row, name.constData()))
            continue;
        if (found >= 0)
            return;
        found = row;
    }
    if ((found >= 0) && (list != nullptr))
        list->setCurrentIndex(found);
    else if (found >= 0)
        box->setChecked(found == 1);
}

/* Goes through the options after the one that has changed. As each comes after the one
   that it depends on, this is right for those that depend on others of them too. */
void
DeviceConfigDepends::update(int selector)
{
    updating = true;
    for (int i = selector + 1; i < options.size(); i++) {
        if ((options[i].selector < 0) || (options[i].field == nullptr))
            continue;
        show(options[i]);
        if (typeOf(options[i].config) == CONFIG_FNAME) {
            if (options[i].selector == selector) /* A choice counts more than a name from before it. */
                options[i].setting = static_cast<FileField *>(options[i].field)->fileName();
            checkFile(options[i]);
        }
    }
    updating = false;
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
        if ((option.selector < 0) || (option.field == nullptr))
            continue;

        if (typeOf(option.config) == CONFIG_BIOS) {
            auto *list = static_cast<QComboBox *>(option.field);

            list->setSizeAdjustPolicy(QComboBox::AdjustToContents);
            for (int row = 0; row < list->count(); row++)
                option.roms.append({ list->itemText(row), list->itemData(row).toInt() });
            connect(list, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, i, list](int row) {
                if (row >= 0)
                    options[i].setting = options[i].config->bios[list->itemData(row).toInt()].internal_name;
            });
        } else if (typeOf(option.config) == CONFIG_FNAME) {
            auto *field = static_cast<FileField *>(option.field);

            connect(field, &FileField::fileSelected, this, [this, i](const QString &name, bool typed) {
                /* This also comes when the focus leaves the field. */
                if (!typed || (name != options[i].setting)) {
                    options[i].setting = name;
                    if (!updating) /* A field that gets hidden loses the focus too. */
                        selectFor(options[i]);
                }
                checkFile(options[i]);
            });
            connect(field, &FileField::fileTextEntered, this, [field] { field->setWarning(QString()); }); /* Not before the name is complete. */
        }
    }

    for (const int selector : selectors) {
        if (auto *list = qobject_cast<QComboBox *>(options[selector].field))
            connect(list, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, selector] { update(selector); });
        else if (auto *box = qobject_cast<QCheckBox *>(options[selector].field))
            connect(box, &QCheckBox::toggled, this, [this, selector] { update(selector); });
    }
    update(-1);
}

void
DeviceConfigDepends::finish()
{
    for (auto &option : options) {
        if ((option.selector < 0) || (option.field == nullptr) || (typeOf(option.config) != CONFIG_FNAME) || isLeftOut(option))
            continue;

        const auto name = static_cast<FileField *>(option.field)->fileName();
        if (name != option.setting) {
            option.setting = name;
            selectFor(option);
        }
    }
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
