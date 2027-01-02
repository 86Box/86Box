#ifndef QT_SETTINGSMACHINE_HPP
#define QT_SETTINGSMACHINE_HPP

#include <cstdint>

#include <QByteArray>
#include <QHash>
#include <QWidget>

namespace Ui {
class SettingsMachine;
}

class MachineSelector;
struct _device_;

class SettingsMachine : public QWidget {
    Q_OBJECT

public:
    explicit SettingsMachine(QWidget *parent = nullptr);
    ~SettingsMachine();

    int  changed();

    void restore();
    void save(int soft);
    /* The machine selected on the page, saved or not. */
    int  currentMachineId() const;
    int  currentRamKiB() const;
    enum class ExpansionUnit { Unsupported, Disabled, Enabled };
    ExpansionUnit expansionUnit() const;
    void setExpansionUnitEnabled(bool enabled);

signals:
    void currentMachineChanged(int machineId);
    void expansionUnitChanged();

private slots:
    void on_pushButtonConfigure_clicked();
    void on_checkBoxDynamicRecompiler_stateChanged(int state);

    void on_groupBoxTimeSync_toggled(bool checked);
    void on_spinBoxYearsOffset_valueChanged(int value);
    void on_spinBoxFixedYear_valueChanged(int value);
    void on_radioButtonOffsetYears_toggled(bool checked);
    void on_radioButtonFixedYear_toggled(bool checked);

private:
    void updateProcessorOptions();
    void updateDebugRegisterControl();
    void updateFpuOptions();
    void updateGuestYearLabel();
    void updateTimeControlsEnabled();
    void updateEccControls(int machineId);
    int  pitMode() const;
    void timeSyncSettings(int &sync, int &offset_years, int &fixed_year, int &keep_date) const;
    Ui::SettingsMachine *ui;

    QHash<const _device_ *, QHash<QByteArray, QByteArray>> originalMachineConfig;
    MachineSelector     *selector;
    int                  preferredWaitStates = 0;
    bool                 preferSoftFloat = false;
    bool                 preferEcc = false;
#ifdef USE_DYNAREC
    bool                 preferDynarec = false;
#endif
    int                  original_years_offset = 0;
    int                  original_fixed_year = 0;
    bool                 years_offset_manipulated = false;
    bool                 fixed_year_manipulated = false;
};

#endif // QT_SETTINGSMACHINE_HPP
