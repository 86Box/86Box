/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mouse/Joystick configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */
#include <QDebug>
#include <QKeySequence>
#include <QMessageBox>
#include <string>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/gameport.h>
#include <86box/ui.h>
}

#include "qt_settings_completer.hpp"
#include "qt_settingsinput.hpp"
#include "ui_qt_settingsinput.h"
#include "qt_mainwindow.hpp"
#include "qt_preferences.hpp"

#include "qt_models_common.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_joystickconfiguration.hpp"
#include "qt_defs.hpp"

#include "qt_settingsdisplay.hpp"

extern MainWindow *main_window;

joystick_state_t      org_joystick_state[GAMEPORT_MAX][MAX_JOYSTICKS];

const joystick_state_t *
settings_input_axis_mapping(int type, int gameport_nr, int joystick_nr, int plat_nr)
{
    const joystick_state_t *cur = &joystick_state[gameport_nr][joystick_nr];
    const joystick_state_t *org = &org_joystick_state[gameport_nr][joystick_nr];

    /* Switching the joystick type away and back, with a pad dialog accepted
       for the other type in between, still finds the mapping the
       configuration had for this type. */
    if ((cur->plat_joystick_nr == plat_nr) && (cur->axis_mapping_type == type))
        return cur;
    if ((org->plat_joystick_nr == plat_nr) && (org->axis_mapping_type == type))
        return org;
    return nullptr;
}

SettingsInput::SettingsInput(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsInput)
    , machineId(machine)
{
    ui->setupUi(this);

    ui->comboBoxKeyRepeat->addItem(tr("Emulated keyboard"), KEYBOARD_REPEAT_EMULATED);
    ui->comboBoxKeyRepeat->addItem(tr("Host"), KEYBOARD_REPEAT_HOST);
    ui->comboBoxKeyRepeat->setCurrentIndex(ui->comboBoxKeyRepeat->findData(keyboard_repeat_mode));

    scKeyboard                      = new SettingsCompleter(ui->comboBoxKeyboard, nullptr);
    scMouse                         = new SettingsCompleter(ui->comboBoxMouse, nullptr);
    scTablet                        = new SettingsCompleter(ui->comboBoxTablet, nullptr);

    scJoystick0                     = new SettingsCompleter(ui->comboBoxJoystick0, nullptr);

    kbd_config_changed    = 0;
    mouse_config_changed  = 0;
    tablet_config_changed = 0;

    for (int i = 0; i < GAMEPORT_MAX; i++) {
        for (int j = 0; j < MAX_JOYSTICKS; j++)
             memcpy(&(org_joystick_state[i][j]), &(joystick_state[i][j]), sizeof(joystick_state_t));
    }

    keyboardType = keyboard_type;
    mouseType    = mouse_type;
    tabletType   = tablet_type;
    joystickType = joystick_type[0];

    onCurrentMachineChanged(machine);
}

SettingsInput::~SettingsInput()
{
    /* A pad dialog accepted in a Settings dialog that was then not saved
       must not leave its joystick type behind: the pad dialog would take
       the slot's mapping for one of another type and show defaults. */
    if (!joystickSaved) {
        for (int i = 0; i < GAMEPORT_MAX; i++) {
            for (int j = 0; j < MAX_JOYSTICKS; j++)
                joystick_state[i][j].axis_mapping_type = org_joystick_state[i][j].axis_mapping_type;
        }
    }

    delete scJoystick0;
    delete scTablet;

    delete scMouse;
    delete scKeyboard;

    delete ui;
}

static int
has_joystick_state_changed(int gameport_nr, int joystick_nr)
{
    int has_changed = 0;

    has_changed |= (joystick_state[gameport_nr][joystick_nr].plat_joystick_nr !=
                    org_joystick_state[gameport_nr][joystick_nr].plat_joystick_nr);
    has_changed |= (joystick_state[gameport_nr][joystick_nr].creative_pad_model !=
                    org_joystick_state[gameport_nr][joystick_nr].creative_pad_model);

    for (int axis_nr = 0; axis_nr < MAX_JOY_AXES; axis_nr++) {
        has_changed |= (joystick_state[gameport_nr][joystick_nr].axis_mapping[axis_nr] !=
                        org_joystick_state[gameport_nr][joystick_nr].axis_mapping[axis_nr]);
    }

    for (int button_nr = 0; button_nr < MAX_JOY_BUTTONS; button_nr++) {
        has_changed |= (joystick_state[gameport_nr][joystick_nr].button_mapping[button_nr] !=
                        org_joystick_state[gameport_nr][joystick_nr].button_mapping[button_nr]);
    }

    for (int pov_nr = 0; pov_nr < MAX_JOY_POVS; pov_nr++) {
        has_changed |= (joystick_state[gameport_nr][joystick_nr].pov_mapping[pov_nr][0] !=
                        org_joystick_state[gameport_nr][joystick_nr].pov_mapping[pov_nr][0]);
        has_changed |= (joystick_state[gameport_nr][joystick_nr].pov_mapping[pov_nr][1] !=
                        org_joystick_state[gameport_nr][joystick_nr].pov_mapping[pov_nr][1]);
    }

    return has_changed;
}

int
SettingsInput::changed()
{
    int has_changed = 0;

    has_changed |= (keyboard_type != ui->comboBoxKeyboard->currentData().toInt());
    has_changed |= kbd_config_changed;
    has_changed |= (mouse_type    != ui->comboBoxMouse->currentData().toInt());
    has_changed |= mouse_config_changed;
    has_changed |= (tablet_type   != ui->comboBoxTablet->currentData().toInt());
    has_changed |= tablet_config_changed;

    has_changed |= (joystick_type[0] != ui->comboBoxJoystick0->currentData().toInt());

    for (int i = 0; i < 4; i++)
        has_changed |= has_joystick_state_changed(0, i);

    if (has_changed)
        return SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET;

    /* The key repeat applies at once, without a reset. */
    return (keyboard_repeat_mode != ui->comboBoxKeyRepeat->currentData().toInt()) ? SETTINGS_CHANGED : 0;
}

void
SettingsInput::restore()
{
}

void
SettingsInput::save(int soft)
{
    keyboard_repeat_mode = ui->comboBoxKeyRepeat->currentData().toInt();

    if (soft)
        return;

    keyboard_type = ui->comboBoxKeyboard->currentData().toInt();
    mouse_type    = ui->comboBoxMouse->currentData().toInt();
    tablet_type   = ui->comboBoxTablet->currentData().toInt();

    joystick_type[0] = ui->comboBoxJoystick0->currentData().toInt();
    joystickSaved    = true;

    /* Each slot keeps the mapping it has for the saved type: the one
       accepted in its pad dialog, or else the one it had when the Settings
       dialog opened. A slot with neither (its mapping was made for another
       type or host pad) takes the new type's defaults, as a configuration
       without axis mappings does at startup. */
    const uint32_t all_axes = (1u << joystick_get_axis_count(joystick_type[0])) - 1;
    for (int js = 0; js < MAX_JOYSTICKS; js++) {
        joystick_state_t       *state = &joystick_state[0][js];
        const joystick_state_t *kept  = settings_input_axis_mapping(joystick_type[0], 0, js, state->plat_joystick_nr);

        if (!state->plat_joystick_nr || (kept == state)) {
            /* Nothing to do. */
        } else if (kept) {
            memcpy(state->axis_mapping, kept->axis_mapping, sizeof(state->axis_mapping));
            state->axis_mapping_unset = kept->axis_mapping_unset;
        } else
            state->axis_mapping_unset = all_axes;
        state->axis_mapping_type = joystick_type[0];
    }
    joystick_apply_default_axis_mapping();
}

void
SettingsInput::onCurrentMachineChanged(int machineId)
{
    const bool selectTrackPoint = this->machineId != machineId && machines[machineId].init == machine_at_tp380d_init;
    this->machineId = machineId;
    auto curKeyboardType = keyboardType;
    auto curMouseType = mouseType;
    auto curTabletType = tabletType;
    auto curJoystickType = joystickType;

    scKeyboard->removeRows();
    scMouse->removeRows();
    scTablet->removeRows();

    scJoystick0->removeRows();

    auto *keyboardModel = ui->comboBoxKeyboard->model();
    auto  removeRows    = keyboardModel->rowCount();

    int selectedRow = 0;

    int c           = 0;
    int has_int_kbd = !!machine_has_flags(machineId, MACHINE_KEYBOARD);
    int has_cga_pen = Settings::settings && Settings::settings->display && !!Settings::settings->display->isLightPenUsable();
    int has_ega_pen = Settings::settings && Settings::settings->display && !!Settings::settings->display->isEgaLightPenUsable();

    Models::Batch keyboardRows(keyboardModel);
    for (const auto &keyboard : Models::Devices(keyboard_get_device, keyboard_get_internal_name, nullptr, 0)) {
        const int   i    = keyboard.id;
        const auto *dev  = keyboard.dev;
        int         ikbd = (i == KEYBOARD_TYPE_INTERNAL);

        bool pc5086_filter = (strstr(keyboard_get_internal_name(i), "ps") && machines[machineId].init == machine_xt_pc5086_init);

        if ((ikbd != has_int_kbd) || !device_is_valid(dev, machineId) || pc5086_filter)
            continue;

        const QString &name = keyboard.name;
        int            row  = keyboardRows.add(name, i);

        scKeyboard->addDevice(nullptr, name);

        if (i == curKeyboardType)
            selectedRow = row - removeRows;

        c++;
    }
    keyboardRows.commit();
    keyboardModel->removeRows(0, removeRows);
    ui->comboBoxKeyboard->setCurrentIndex(-1);
    ui->comboBoxKeyboard->setCurrentIndex(selectedRow);

    if ((c == 1) || has_int_kbd)
        ui->comboBoxKeyboard->setEnabled(false);
    else
        ui->comboBoxKeyboard->setEnabled(true);

    // Mouse.
    auto *mouseModel = ui->comboBoxMouse->model();
    removeRows       = mouseModel->rowCount();

    selectedRow = 0;
    Models::Batch mouseRows(mouseModel);
    for (const auto &mouse : Models::Devices(mouse_get_device, mouse_get_internal_name, nullptr, 0)) {
        const int   i   = mouse.id;
        const auto *dev = mouse.dev;
        if ((i == MOUSE_TYPE_INTERNAL) && (machine_has_flags(machineId, MACHINE_MOUSE) == 0))
            continue;

        if (device_is_valid(dev, machineId) == 0)
            continue;

        QString name = DeviceConfig::MouseName(i, machineId);
        int     row  = mouseRows.add(name, i);

        scMouse->addDevice(nullptr, name);

        if (selectTrackPoint ? dev == &mouse_trackpoint_device : i == curMouseType)
            selectedRow = row - removeRows;
    }
    mouseRows.commit();
    mouseModel->removeRows(0, removeRows);
    ui->comboBoxMouse->setCurrentIndex(-1);
    ui->comboBoxMouse->setCurrentIndex(selectedRow);

    // Tablet.
    auto *tabletModel = ui->comboBoxTablet->model();
    removeRows        = tabletModel->rowCount();

    selectedRow = 0;
    Models::Batch tabletRows(tabletModel);
    for (const auto &tablet : Models::Devices(tablet_get_device, tablet_get_internal_name, nullptr, 0)) {
        const int   i   = tablet.id;
        const auto *dev = tablet.dev;
        if ((i == TABLET_TYPE_INTERNAL) && (machine_get_tablet_device(machineId) == nullptr))
            continue;

        if (device_is_valid(dev, machineId) == 0)
            continue;

        if (!has_cga_pen && !strcmp(tablet_get_internal_name(i), "cga_lightpen"))
            continue;

        if (!has_ega_pen && !strcmp(tablet_get_internal_name(i), "ega_lightpen"))
            continue;

        const QString &name = tablet.name;
        int            row  = tabletRows.add(name, i);

        scTablet->addDevice(nullptr, name);

        if (i == curTabletType)
            selectedRow = row - removeRows;
    }
    tabletRows.commit();
    tabletModel->removeRows(0, removeRows);
    ui->comboBoxTablet->setCurrentIndex(-1);
    ui->comboBoxTablet->setCurrentIndex(selectedRow);

    // Joysticks
    int         i             = 0;
    const char *joyName       = joystick_get_name(i);
    auto       *joystickModel = ui->comboBoxJoystick0->model();
    removeRows                = joystickModel->rowCount();
    selectedRow               = 0;
    Models::Batch joystickRows(joystickModel);
    while (joyName) {
        const device_t *usbDevice = joystick_get_usb_device(i);

        if ((usbDevice == nullptr) || device_is_valid(usbDevice, machineId)) {
            int row = joystickRows.add(tr(joyName).toUtf8().data(), i);
            scJoystick0->addDevice(nullptr, tr(joyName));
            if (i == curJoystickType)
                selectedRow = row - removeRows;
        }

        ++i;
        joyName = joystick_get_name(i);
    }
    joystickRows.commit();
    joystickModel->removeRows(0, removeRows);
    ui->comboBoxJoystick0->setCurrentIndex(selectedRow);
}

void
SettingsInput::on_comboBoxKeyboard_currentIndexChanged(int index)
{
    if (index < 0)
        return;
    int keyboardId = ui->comboBoxKeyboard->currentData().toInt();
    ui->pushButtonConfigureKeyboard->setEnabled(keyboard_has_config(keyboardId) > 0);
    keyboardType = keyboardId;
}

void
SettingsInput::on_comboBoxMouse_currentIndexChanged(int index)
{
    if (index < 0)
        return;
    int mouseId = ui->comboBoxMouse->currentData().toInt();
    ui->pushButtonConfigureMouse->setEnabled(mouse_has_config(mouseId) > 0);
    mouseType = mouseId;
}

void
SettingsInput::on_comboBoxTablet_currentIndexChanged(int index)
{
    if (index < 0)
        return;
    int tabletId = ui->comboBoxTablet->currentData().toInt();
    ui->pushButtonConfigureTablet->setEnabled(tablet_has_config(tabletId) > 0);
    tabletType = tabletId;
}

void
SettingsInput::on_comboBoxJoystick0_currentIndexChanged(int index)
{
    int joystickId = ui->comboBoxJoystick0->currentData().toInt();
    for (int i = 0; i < MAX_JOYSTICKS; ++i) {
        auto *btn = findChild<QPushButton *>(QString("pushButtonJoystick0%1").arg(i + 1));
        if (btn == nullptr)
            continue;

        btn->setEnabled(joystick_get_max_joysticks(joystickId) > i);
    }
    joystickType = joystickId;
}

void
SettingsInput::on_pushButtonConfigureKeyboard_clicked()
{
    int keyboardId = ui->comboBoxKeyboard->currentData().toInt();
    kbd_config_changed |= DeviceConfig::ConfigureDevice(keyboard_get_device(keyboardId));
}

void
SettingsInput::on_pushButtonConfigureMouse_clicked()
{
    int mouseId = ui->comboBoxMouse->currentData().toInt();
    mouse_config_changed |= DeviceConfig::ConfigureDevice(mouse_get_device(mouseId));
}

void
SettingsInput::on_pushButtonConfigureTablet_clicked()
{
    int tabletId = ui->comboBoxTablet->currentData().toInt();
    tablet_config_changed |= DeviceConfig::ConfigureDevice(tablet_get_device(tabletId));
}

static int
get_axis(JoystickConfiguration &jc, uint8_t gameport_nr, int joystick_nr, int axis)
{
    int axis_sel = jc.selectedAxis(axis);
    int nr_axes  = plat_joystick_state[joystick_state[gameport_nr][joystick_nr].plat_joystick_nr - 1].nr_axes;

    if (axis_sel < nr_axes)
        return axis_sel;

    axis_sel -= nr_axes;
    if (axis_sel & 1)
        return POV_Y | (axis_sel >> 1);
    else
        return POV_X | (axis_sel >> 1);
}

static int
get_pov(JoystickConfiguration &jc, uint8_t gameport_nr, int joystick_nr, int pov)
{
    int pov_sel = jc.selectedPov(pov);
    int nr_povs = plat_joystick_state[joystick_state[gameport_nr][joystick_nr].plat_joystick_nr - 1].nr_povs * 2;

    if (pov_sel < nr_povs) {
        if (pov_sel & 1)
            return POV_Y | (pov_sel >> 1);
        else
            return POV_X | (pov_sel >> 1);
    }

    return pov_sel - nr_povs;
}

static void
updateJoystickConfig(int type, uint8_t gameport_nr, int joystick_nr, QWidget *parent)
{
    JoystickConfiguration jc(type, gameport_nr, joystick_nr, parent);
    switch (jc.exec()) {
        case QDialog::Rejected:
            return;
        case QDialog::Accepted:
            break;
    }

    joystick_state[gameport_nr][joystick_nr].plat_joystick_nr = jc.selectedDevice();
    if (!strcmp(joystick_get_internal_name(type), "creative_cobra")) {
        joystick_state[gameport_nr][joystick_nr].creative_pad_model = jc.selectedCreativeModel();
        int parent_nr = joystick_nr % 2;
        const joystick_state_t &host = joystick_state[gameport_nr][parent_nr];
        const joystick_state_t &chained = joystick_state[gameport_nr][parent_nr + 2];
        if (host.plat_joystick_nr && chained.plat_joystick_nr &&
            host.creative_pad_model == CREATIVE_PAD_GAMEPAD_I)
            QMessageBox::warning(parent, QObject::tr("GamePad configuration"),
                                 QObject::tr("GamePad-I in slot %1 cannot host a chained controller. "
                                             "The controller in slot %2 will not be available.")
                                     .arg(parent_nr + 1).arg(parent_nr + 3));
    }
    if (joystick_state[gameport_nr][joystick_nr].plat_joystick_nr) {
        for (int axis_nr = 0; axis_nr < joystick_get_axis_count(type); axis_nr++)
            joystick_state[gameport_nr][joystick_nr].axis_mapping[axis_nr] = get_axis(jc, gameport_nr, joystick_nr, axis_nr);
        /* The mapping is now the one shown and accepted in the dialog. */
        joystick_state[gameport_nr][joystick_nr].axis_mapping_unset = 0;
        joystick_state[gameport_nr][joystick_nr].axis_mapping_type  = type;

        for (int button_nr = 0; button_nr < joystick_get_button_count(type); button_nr++)
            joystick_state[gameport_nr][joystick_nr].button_mapping[button_nr] = jc.selectedButton(button_nr);

        for (int pov_nr = 0; pov_nr < joystick_get_pov_count(type); pov_nr++) {
            joystick_state[gameport_nr][joystick_nr].pov_mapping[pov_nr][0] = get_pov(jc, gameport_nr, joystick_nr, pov_nr * 2); // X Axis
            joystick_state[gameport_nr][joystick_nr].pov_mapping[pov_nr][1] = get_pov(jc, gameport_nr, joystick_nr, pov_nr * 2 + 1); // Y Axis
        }
    }
}

void
SettingsInput::on_pushButtonJoystick01_clicked()
{
    updateJoystickConfig(ui->comboBoxJoystick0->currentData().toInt(), 0, 0, this);
}

void
SettingsInput::on_pushButtonJoystick02_clicked()
{
    updateJoystickConfig(ui->comboBoxJoystick0->currentData().toInt(), 0, 1, this);
}

void
SettingsInput::on_pushButtonJoystick03_clicked()
{
    updateJoystickConfig(ui->comboBoxJoystick0->currentData().toInt(), 0, 2, this);
}

void
SettingsInput::on_pushButtonJoystick04_clicked()
{
    updateJoystickConfig(ui->comboBoxJoystick0->currentData().toInt(), 0, 3, this);
}
