#ifndef QT_DEVICECONFIG_HPP
#define QT_DEVICECONFIG_HPP

#include <QDialog>
#include <QList>
#include <QPair>
#include <QVariant>

#include "qt_settings.hpp"
#include "qt_settings_completer.hpp"

extern "C" {
struct _device_;
}

namespace Ui {
class DeviceConfig;
}

class QTabWidget;
class Settings;
class QCheckBox;

class DeviceConfig : public QDialog {
    Q_OBJECT

public:
    explicit DeviceConfig(QWidget *parent = nullptr);
    ~DeviceConfig() override;

    static int     ConfigureDevice(const _device_ *device, int instance = 0,
                                   Settings *settings = qobject_cast<Settings *>(Settings::settings));
    static QString DeviceName(const _device_ *device, const char *internalName = nullptr, int bus = 0);
    /* The port of its kind a device is set to be on, or -1. */
    static int     ConfiguredPort(const _device_ *device, int instance = 0);
    static QString MouseName(int mouseId, int machineId);

private:
    Ui::DeviceConfig * ui;
    int                machine_cfg_changed;
    QTabWidget        *configTabs = nullptr;
    QWidget           *advancedPage = nullptr;
    QList<QPair<QCheckBox *, bool>> advancedDefaults;

    bool               ProcessConfig(void *dc, const void *c, bool is_dep);
    void               GreyOutTakenEisaSlots(class QComboBox *cbox, int instance);

private slots:
    void on_comboIndexChanged(int index);
};

#endif // QT_DEVICECONFIG_HPP
