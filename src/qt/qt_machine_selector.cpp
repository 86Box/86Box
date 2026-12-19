/*
 * 86Box machine and device selection shared by Settings and VM Manager.
 * Based on the Settings pages by Joakim L. Gilje and the 86Box team.
 * Copyright 2021 Joakim L. Gilje
 */
#include "qt_machine_selector.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"
#include "qt_settings_completer.hpp"

#include <QCoreApplication>
#include <QSignalBlocker>
#include <QSpinBox>
#include <algorithm>
#include <cstring>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/mouse.h>
#include <86box/video.h>
#include <86box/hdc.h>
#include <86box/scsi.h>
#include <cpu_table.h>
}

namespace {
void
selectRow(QComboBox *box, int preferred, int fallback = -1)
{
    int index = box->findData(preferred);
    if (index < 0 && fallback >= 0)
        index = box->findData(fallback);
    box->setCurrentIndex(index < 0 && box->count() ? 0 : index);
    box->setEnabled(box->count() > 1);
}

int
selectedId(QComboBox *box, int fallback = -1)
{
    return box->currentIndex() < 0 ? fallback : box->currentData().toInt();
}
}

MachineSelector::MachineSelector(QObject *parent, QComboBox *type, QComboBox *board, QComboBox *family,
                                 QComboBox *speed, QComboBox *fpu, QSpinBox *ram)
    : QObject(parent), type(type), board(board), family(family), speed(speed), fpu(fpu), ram(ram)
{
    board->setInsertPolicy(QComboBox::NoInsert);
    const auto changed = QOverload<int>::of(&QComboBox::currentIndexChanged);
    connect(type, changed, this, &MachineSelector::updateBoards);
    connect(board, changed, this, &MachineSelector::updateMachine);
    connect(family, changed, this, [this] {
        updateSpeeds(selectedId(this->family) == initial.family ? initial.speed : 0);
    });
    connect(speed, changed, this, &MachineSelector::updateFpu);
    connect(fpu, changed, this, &MachineSelector::fpuChanged);
}

void
MachineSelector::initialize(Selection defaults, int preferredType)
{
    if (search)
        return;
    initial = defaults;
    search = new SettingsCompleter(board, type);
    const QSignalBlocker block(type);
    Models::Batch rows(type->model());
    for (int id = 0; id < machine_count(); ++id) {
        if (!machine_available(id))
            continue;
        const int group = machine_get_type(id);
        if (!boards.contains(group))
            rows.add(QCoreApplication::translate("SettingsMachine", machine_types[group].name), group);
        boards[group].append(id);
        search->addMachine(group, id);
    }
    rows.commit();
    if (type->count()) {
        type->setCurrentIndex(qMax(0, type->findData(preferredType)));
        updateBoards();
    }
}

void
MachineSelector::updateBoards()
{
    if (type->currentIndex() < 0)
        return;

    // Other pages must only see the final machine during a type change.
    const QSignalBlocker block(board);
    board->clear();
    auto &ids = boards[type->currentData().toInt()];
    std::stable_sort(ids.begin(), ids.end(), [](int a, int b) {
        return Models::NameLess(machines[a].name, machines[b].name);
    });
    Models::Batch rows(board->model());
    for (int id : ids)
        rows.add(machines[id].name, id);
    rows.commit();
    board->setCurrentIndex(qMax(0, board->findData(initial.board)));
    // Keep search available even in a group with just one machine.
    updateMachine();
}

void
MachineSelector::updateMachine()
{
    if (board->currentIndex() < 0)
        return;
    const int id = selectedId(board);
    const int minimum = machine_get_min_ram(id);
    const int maximum = machine_get_max_ram(id);
    const int step = qMax(1, int(machine_get_ram_granularity(id)));
    const int pending = unitKiB ? ram->value() * unitKiB : initial.ramKiB;
    const int steps = (maximum - minimum) / step;
    unitKiB = minimum % 1024 || step % 1024 ? 1 : 1024;
    {
        const QSignalBlocker block(ram);
        ram->setSuffix(" " + QCoreApplication::translate("", unitKiB == 1 ? "KB" : "MB"));
        ram->setRange(minimum / unitKiB, (minimum + steps * step) / unitKiB);
        ram->setSingleStep(step / unitKiB);
        const int index = (qBound(minimum, pending, maximum) - minimum) / step;
        ram->setValue((minimum + index * step) / unitKiB);
        ram->setEnabled(steps > 0);
    }
    refreshProcessors();
    emit machineChanged(id);
}

MachineSelector::Selection
MachineSelector::selection() const
{
    const int step = ram->singleStep();
    const int snapped = ram->minimum() + (ram->value() - ram->minimum()) / step * step;
    return {selectedId(board), selectedId(family), selectedId(speed), selectedId(fpu), snapped * unitKiB};
}

bool
MachineSelector::isComplete() const
{
    return board->currentIndex() >= 0 && family->currentIndex() >= 0
        && speed->currentIndex() >= 0 && fpu->currentIndex() >= 0;
}

void
MachineSelector::refreshProcessors()
{
    const int id = selectedId(board);
    const int preferred = selectedId(family, initial.family);
    const int previousSpeed = selectedId(speed, initial.speed);
    const QSignalBlocker block(family);
    family->clear();
    Models::Batch rows(family->model());
    for (int i = 0; cpu_families[i].package; ++i) {
        const auto &entry = cpu_families[i];
        if (cpu_family_is_eligible(&entry, id))
            rows.add(QString("%1 %2").arg(entry.manufacturer, entry.name), i);
    }
    rows.commit();
    selectRow(family, preferred);
    updateSpeeds(selectedId(family) == preferred ? previousSpeed : 0);
}

void
MachineSelector::updateSpeeds(int preferred)
{
    const QSignalBlocker block(speed);
    speed->clear();
    if (family->currentIndex() >= 0) {
        const auto *selected = &cpu_families[selectedId(family)];
        const int id = selectedId(board);
        Models::Batch rows(speed->model());
        for (int i = 0; selected->cpus[i].cpu_type; ++i) {
            if (cpu_is_eligible(selected, i, id)) {
                auto    cpuName  = QString::fromUtf8(selected->cpus[i].name);
                uint8_t cpuFlags = selected->cpus[i].cpu_flags;

                if (cpuFlags & CPU_UNDERCLOCK)
                    cpuName = cpuName.append(" (%1)").arg(QCoreApplication::translate("SettingsMachine", "Underclocked"));
                else if (cpuFlags & CPU_OVERCLOCK)
                    cpuName = cpuName.append(" (%1)").arg(QCoreApplication::translate("SettingsMachine", "Overclocked"));

                if (cpuFlags & CPU_SAMPLE)
                    cpuName = cpuName.append(" (%1)").arg(QCoreApplication::translate("SettingsMachine", "Engineering Sample"));

                rows.add(cpuName, i);
            }
        }
    }
    selectRow(speed, preferred);
    updateFpu();
}

void
MachineSelector::updateFpu()
{
    const int preferred = selectedId(fpu, initial.fpu);
    HardwareChoices::populateFpu(fpu, selectedId(board), selectedId(family), selectedId(speed), preferred);
    emit processorChanged();
    emit fpuChanged();
}

void
HardwareChoices::populateFpu(QComboBox *fpu, int machineId, int familyId, int model, int preferred)
{
    const QSignalBlocker block(fpu);
    fpu->clear();
    if (familyId >= 0 && model >= 0) {
        const auto *selected = &cpu_families[familyId];
        const bool noSocket = machine_has_flags(machineId, MACHINE_NO_FPU_SOCKET);
        Models::Batch rows(fpu->model());
        for (int i = 0; const char *name = fpu_get_name_from_index(selected, model, i); ++i) {
            const int id = fpu_get_type_from_index(selected, model, i);
            if (!noSocket || id == FPU_NONE || id == FPU_INTERNAL)
                rows.add(QCoreApplication::translate("SettingsMachine", name), id);
        }
    }
    selectRow(fpu, preferred);
}

QVector<Models::Device>
HardwareChoices::diskControllers(int machineId)
{
    QVector<Models::Device> choices;
    for (const auto &entry : Models::Devices(hdc_get_device, hdc_get_internal_name, hdc_available, 1)) {
        if (entry.id == 1 && !machine_has_flags_64(machineId, MACHINE_HDC))
            continue;
        if (entry.available && device_is_valid(entry.dev, machineId))
            choices.append(entry);
    }
    return choices;
}

QVector<Models::Device>
HardwareChoices::scsiControllers(int machineId)
{
    QVector<Models::Device> choices;
    const auto *onboard = machine_get_scsi_device(machineId);
    const bool hasInternal = machine_has_flags(machineId, MACHINE_SCSI) && onboard && device_available(onboard);
    for (auto entry : Models::Devices(scsi_card_getdevice, scsi_card_get_internal_name, scsi_card_available, 1)) {
        if (!entry.available || !device_is_valid(entry.dev, machineId))
            continue;
        if (entry.id == SCSI_CARD_INTERNAL) {
            if (!hasInternal)
                continue;
            entry.name += QStringLiteral(" (%1)").arg(DeviceConfig::DeviceName(onboard, onboard->internal_name, 0));
        }
        choices.append(entry);
    }
    return choices;
}

void
HardwareChoices::populateVideo(QComboBox *combo, SettingsCompleter *search, int machineId, const int *cards, int slot)
{
    const QSignalBlocker block(combo);
    combo->setInsertPolicy(QComboBox::NoInsert);
    search->removeRows();
    combo->clear();
    Models::Batch rows(combo->model());
    for (const auto &entry : Models::Devices(video_card_getdevice, video_get_internal_name, video_card_available, 1)) {
        if (!entry.available || !video_card_can_select(machineId, cards, slot, entry.id))
            continue;
        QString name = entry.name;
        if (entry.id == VID_INTERNAL) {
            const auto *device = machine_get_vid_device(machineId);
            if (device && device_available(device))
                name += QStringLiteral(" (%1)").arg(DeviceConfig::DeviceName(device, device->internal_name, 0));
        }
        rows.add(name, entry.id);
        search->addDevice(entry.dev, name);
    }
    rows.commit();
    selectRow(combo, cards[slot]);
    if (slot == 0)
        combo->setEnabled(!machine_has_flags(machineId, MACHINE_VIDEO_ONLY));
    combo->setToolTip(combo->currentText());
}

void
HardwareChoices::populateMouse(QComboBox *combo, SettingsCompleter *search, int machineId, int preferred, int fallback)
{
    const QSignalBlocker block(combo);
    combo->setInsertPolicy(QComboBox::NoInsert);
    search->removeRows();
    combo->clear();
    Models::Batch rows(combo->model());
    for (const auto &entry : Models::Devices(mouse_get_device, mouse_get_internal_name, nullptr, 0)) {
        if (entry.id == MOUSE_TYPE_INTERNAL && !machine_has_flags(machineId, MACHINE_MOUSE))
            continue;
        if (!device_is_valid(entry.dev, machineId))
            continue;
        /* Sony P2B-AE: PS/2, USB and optional serial mice are possible.
           ISA bus mice and QuickPort adapters are not on this motherboard. */
        if (machines[machineId].init == machine_at_p2bae_init) {
            const char *mouse_name = mouse_get_internal_name(entry.id);
            if (std::strcmp(mouse_name, "none") && std::strcmp(mouse_name, "ps2") &&
                std::strcmp(mouse_name, "usb_mouse") && !(entry.dev->flags & DEVICE_COM))
                continue;
        }
        const QString name = DeviceConfig::MouseName(entry.id, machineId);
        rows.add(name, entry.id);
        search->addDevice(nullptr, name);
    }
    rows.commit();
    selectRow(combo, preferred, fallback);
}
