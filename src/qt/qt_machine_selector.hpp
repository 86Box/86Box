#pragma once

#include <QHash>
#include <QObject>
#include <QVector>

class QComboBox;
class QSpinBox;
class SettingsCompleter;
namespace Models { struct Device; }

// The Settings form and the manager own different layouts. This binds their
// existing controls to the same selection logic, without editing a running VM.
class MachineSelector final : public QObject {
    Q_OBJECT

public:
    struct Selection {
        int board;
        int family;
        int speed;
        int fpu;
        int ramKiB;
    };

    MachineSelector(QObject *parent, QComboBox *type, QComboBox *board, QComboBox *family,
                    QComboBox *speed, QComboBox *fpu, QSpinBox *ram);
    void initialize(Selection initial, int preferredType);
    void refreshProcessors();
    bool isComplete() const;
    Selection selection() const;

signals:
    void machineChanged(int id);
    void processorChanged();
    void fpuChanged();

private:
    void updateBoards();
    void updateMachine();
    void updateSpeeds(int preferred);
    void updateFpu();

    QComboBox *type, *board, *family, *speed, *fpu;
    QSpinBox *ram;
    SettingsCompleter *search = nullptr;
    Selection initial{};
    QHash<int, QVector<int>> boards;
    int unitKiB = 0;
};

namespace HardwareChoices {
void populateFpu(QComboBox *fpu, int machineId, int familyId, int model, int preferred);
QVector<Models::Device> diskControllers(int machineId);
QVector<Models::Device> scsiControllers(int machineId);
void populateVideo(QComboBox *combo, SettingsCompleter *search, int machineId, const int *cards, int slot);
void populateMouse(QComboBox *combo, SettingsCompleter *search, int machineId, int preferred, int fallback = -1);
}
