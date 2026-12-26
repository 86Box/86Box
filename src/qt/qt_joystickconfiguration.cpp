/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Joystick configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */
#include "qt_joystickconfiguration.hpp"
#include "qt_settingsinput.hpp"
#include "ui_qt_joystickconfiguration.h"

extern "C" {
#include <86box/device.h>
#include <86box/gameport.h>
}

#include <QLabel>
#include <QComboBox>
#include <QDialogButtonBox>
#include "qt_models_common.hpp"

JoystickConfiguration::JoystickConfiguration(int type, uint8_t gameport_nr, int joystick_nr, QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::JoystickConfiguration)
    , type(type)
    , gameport_nr(gameport_nr)
    , joystick_nr(joystick_nr)
{
    ui->setupUi(this);

    const bool creativeCobra = QString::fromLatin1(joystick_get_internal_name(type)) == QLatin1String("creative_cobra");
    ui->labelCreativeModel->setVisible(creativeCobra);
    ui->comboBoxCreativeModel->setVisible(creativeCobra);
    ui->comboBoxCreativeModel->addItem(tr("Blaster GamePad Cobra"), CREATIVE_PAD_COBRA);
    ui->comboBoxCreativeModel->addItem(tr("GamePad-I"), CREATIVE_PAD_GAMEPAD_I);
    ui->comboBoxCreativeModel->setCurrentIndex(
        ui->comboBoxCreativeModel->findData(joystick_state[gameport_nr][joystick_nr].creative_pad_model));

    auto model = ui->comboBoxDevice->model();
    Models::AddEntry(model, tr("None"), 0);
    for (int c = 0; c < joysticks_present; c++) {
        Models::AddEntry(model, plat_joystick_state[c].name, c + 1);
    }

    ui->comboBoxDevice->setCurrentIndex(joystick_state[gameport_nr][joystick_nr].plat_joystick_nr);
    layout()->setSizeConstraint(QLayout::SetFixedSize);
}

JoystickConfiguration::~JoystickConfiguration()
{
    delete ui;
}

int
JoystickConfiguration::selectedDevice()
{
    return ui->comboBoxDevice->currentIndex();
}

int
JoystickConfiguration::selectedCreativeModel()
{
    return ui->comboBoxCreativeModel->currentData().toInt();
}

void
JoystickConfiguration::on_comboBoxCreativeModel_currentIndexChanged(int)
{
    const bool enabled = selectedCreativeModel() != CREATIVE_PAD_GAMEPAD_I;
    for (int button = 10; button < 12; button++) {
        auto *cbox = findChild<QComboBox *>(QString("cboxButton%1").arg(button));
        auto *label = findChild<QLabel *>(QString("labelButton%1").arg(button));
        if (cbox)
            cbox->setEnabled(enabled);
        if (label)
            label->setEnabled(enabled);
    }
}

int
JoystickConfiguration::selectedAxis(int axis)
{
    auto *cbox = findChild<QComboBox *>(QString("cboxAxis%1").arg(QString::number(axis)));
    if (cbox == nullptr) {
        return 0;
    }
    return cbox->currentData().toInt();
}

int
JoystickConfiguration::selectedButton(int button)
{
    auto *cbox = findChild<QComboBox *>(QString("cboxButton%1").arg(QString::number(button)));
    if (cbox == nullptr) {
        return 0;
    }
    return cbox->currentData().toInt();
}

int
JoystickConfiguration::selectedPov(int pov)
{
    auto *cbox = findChild<QComboBox *>(QString("cboxPov%1").arg(QString::number(pov)));
    if (cbox == nullptr) {
        return 0;
    }
    return cbox->currentData().toInt();
}

/* Every row of a mapping list carries, as its item data, the mapping value it
   stands for. A mapping with no row, for an input this host pad does not have
   or this list does not offer, shows as None. */
static void
selectMapping(QComboBox *cbox, int mapping)
{
    const int row = cbox->findData(mapping);

    cbox->setCurrentIndex((row != -1) ? row : cbox->findData(JOY_MAP_NONE));
}

/* Both triggers as one axis, offered where the backend knows which host axes
   they are. */
static void
addTriggersEntry(QAbstractItemModel *model, const plat_joystick_state_t *host)
{
    int value;

    if (joystick_get_host_triggers(host, &value))
        Models::AddEntry(model, JoystickConfiguration::tr("Triggers (combined)"), JOY_MAP_TRIGGERS);
}

void
JoystickConfiguration::on_comboBoxDevice_currentIndexChanged(int index)
{
    for (auto w : widgets) {
        ui->ct->removeWidget(w);
        delete w;
    }
    widgets.clear();

    if (index < 1) {
        return;
    }

    int joystick = index - 1;
    int row      = 0;
    for (int c = 0; c < joystick_get_axis_count(type); c++) {
        /*Combo box*/
        auto label = new QLabel(joystick_get_axis_name(type, c), this);
        auto cbox  = new QComboBox(this);
        cbox->setObjectName(QString("cboxAxis%1").arg(QString::number(c)));
        cbox->setMaxVisibleItems(30);
        auto model = cbox->model();

        Models::AddEntry(model, tr("None"), JOY_MAP_NONE);
        for (int d = 0; d < plat_joystick_state[joystick].nr_axes; d++) {
            Models::AddEntry(model, plat_joystick_state[joystick].axis[d].name, d);
        }
        addTriggersEntry(model, &plat_joystick_state[joystick]);

        for (int d = 0; d < plat_joystick_state[joystick].nr_povs; d++) {
            Models::AddEntry(model, tr("%1 (X axis)").arg(plat_joystick_state[joystick].pov[d].name), (int) (POV_X | d));
            Models::AddEntry(model, tr("%1 (Y axis)").arg(plat_joystick_state[joystick].pov[d].name), (int) (POV_Y | d));
        }

        /* The slot's mapping for this pad and type, the one already chosen
           or the one the configuration had; with none (a different host pad
           or joystick type), or for an axis never set, the default for that
           pad. (Loading reads the mappings only for the axes of the
           configured type; keys left in the file for higher axes are not
           read, so a type with more axes starts from the defaults.) */
        const joystick_state_t *kept = settings_input_axis_mapping(type, gameport_nr, joystick_nr, index);
        int                     mapping;
        if (kept && !(kept->axis_mapping_unset & (1u << c)))
            mapping = kept->axis_mapping[c];
        else
            mapping = joystick_default_axis(type, index, c);
        selectMapping(cbox, mapping);

        ui->ct->addWidget(label, row, 0);
        ui->ct->addWidget(cbox, row, 1);

        widgets.append(label);
        widgets.append(cbox);

        ++row;
    }

    for (int c = 0; c < joystick_get_button_count(type); c++) {
        auto label = new QLabel(joystick_get_button_name(type, c), this);
        label->setObjectName(QString("labelButton%1").arg(c));
        auto cbox  = new QComboBox(this);
        cbox->setObjectName(QString("cboxButton%1").arg(QString::number(c)));
        cbox->setMaxVisibleItems(30);
        auto model = cbox->model();

        Models::AddEntry(model, tr("None"), JOY_MAP_NONE);
        for (int d = 0; d < plat_joystick_state[joystick].nr_buttons; d++) {
            Models::AddEntry(model, plat_joystick_state[joystick].button[d].name, d);
        }

        /* The triggers, which are axes on the host pad. An axis with no role
           may be one (Raw Input gives no axis a role), so only the sticks are
           left out. */
        for (int d = 0; d < plat_joystick_state[joystick].nr_axes; d++) {
            const int role = plat_joystick_state[joystick].axis[d].role;

            if ((role < JOY_AXIS_ROLE_LEFT_X) || (role > JOY_AXIS_ROLE_RIGHT_Y))
                Models::AddEntry(model, plat_joystick_state[joystick].axis[d].name, JOY_MAP_BUTTON_AXIS + d);
        }

        selectMapping(cbox, joystick_state[gameport_nr][joystick_nr].button_mapping[c]);

        ui->ct->addWidget(label, row, 0);
        ui->ct->addWidget(cbox, row, 1);

        widgets.append(label);
        widgets.append(cbox);

        ++row;
    }

    if (ui->comboBoxCreativeModel->isHidden() == false)
        on_comboBoxCreativeModel_currentIndexChanged(ui->comboBoxCreativeModel->currentIndex());

    for (int c = 0; c < joystick_get_pov_count(type) * 2; c++) {
        QLabel *label;
        if (c & 1) {
            label = new QLabel(tr("%1 (Y axis)").arg(joystick_get_pov_name(type, c / 2)), this);
        } else {
            label = new QLabel(tr("%1 (X axis)").arg(joystick_get_pov_name(type, c / 2)), this);
        }
        auto cbox = new QComboBox(this);
        cbox->setObjectName(QString("cboxPov%1").arg(QString::number(c)));
        cbox->setMaxVisibleItems(30);
        auto model = cbox->model();

        Models::AddEntry(model, tr("None"), JOY_MAP_NONE);
        for (int d = 0; d < plat_joystick_state[joystick].nr_povs; d++) {
            Models::AddEntry(model, tr("%1 (X axis)").arg(plat_joystick_state[joystick].pov[d].name), (int) (POV_X | d));
            Models::AddEntry(model, tr("%1 (Y axis)").arg(plat_joystick_state[joystick].pov[d].name), (int) (POV_Y | d));
        }

        for (int d = 0; d < plat_joystick_state[joystick].nr_axes; d++) {
            Models::AddEntry(model, plat_joystick_state[joystick].axis[d].name, d);
        }
        addTriggersEntry(model, &plat_joystick_state[joystick]);

        selectMapping(cbox, joystick_state[gameport_nr][joystick_nr].pov_mapping[c / 2][c & 1]);

        ui->ct->addWidget(label, row, 0);
        ui->ct->addWidget(cbox, row, 1);

        widgets.append(label);
        widgets.append(cbox);

        ++row;
    }
}
