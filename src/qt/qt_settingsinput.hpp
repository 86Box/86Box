#ifndef QT_SETTINGSINPUT_HPP
#define QT_SETTINGSINPUT_HPP

#include <QWidget>
#include <QtGui/QStandardItemModel>
#include <QtGui/QStandardItem>
#include <QItemDelegate>
#include <QPainter>
#include <QVariant>
#include <QTableWidget>

namespace Ui {
class SettingsInput;
}

class SettingsCompleter;
struct joystick_state_t;

/* The state whose axis mapping a slot has for joystick type `type` on host
   pad `plat_nr`: the current one, or the one the Settings dialog opened
   with; nullptr when neither was made for that type and pad. */
const joystick_state_t *settings_input_axis_mapping(int type, int gameport_nr, int joystick_nr, int plat_nr);

class SettingsInput : public QWidget {
    Q_OBJECT

public:
    explicit SettingsInput(QWidget *parent = nullptr);
    ~SettingsInput();

    int  changed();

    void restore();
    void save(int soft);

    int currentMouseType() const;
    int currentTabletType() const;

public slots:
    void onCurrentMachineChanged(int machineId);

private slots:
    void on_comboBoxKeyboard_currentIndexChanged(int index);
    void on_pushButtonConfigureKeyboard_clicked();

    void on_comboBoxMouse_currentIndexChanged(int index);
    void on_pushButtonConfigureMouse_clicked();

    void on_comboBoxTablet_currentIndexChanged(int index);
    void on_pushButtonConfigureTablet_clicked();

    void on_comboBoxJoystick0_currentIndexChanged(int index);
    void on_pushButtonJoystick01_clicked();
    void on_pushButtonJoystick02_clicked();
    void on_pushButtonJoystick03_clicked();
    void on_pushButtonJoystick04_clicked();

private:
    Ui::SettingsInput *ui;

    int                kbd_config_changed    = 0;
    int                mouse_config_changed  = 0;
    int                tablet_config_changed = 0;

    int                keyboardType = 0;
    int                mouseType = 0;
    int                tabletType = 0;
    int                joystickType = 0;
    bool               joystickSaved = false;

    int                machineId = 0;

    SettingsCompleter   *scKeyboard;
    SettingsCompleter   *scMouse;
    SettingsCompleter   *scTablet;

    SettingsCompleter   *scJoystick0;
};

#endif // QT_SETTINGSINPUT_HPP
