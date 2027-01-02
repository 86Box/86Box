/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Machine selection and configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */
#include "qt_machine_selector.hpp"

#include "qt_settingsmachine.hpp"
#include "ui_qt_settingsmachine.h"

#include <QDate>
#include <QSignalBlocker>

#include <cstring>

extern "C" {
#include "cpu_table.h"

#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/nvr.h>
#include <86box/weitek.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_pentium_stepping.hpp"

#include "qt_defs.hpp"

SettingsMachine::SettingsMachine(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsMachine)
{
    ui->setupUi(this);

    selector = new MachineSelector(this, ui->comboBoxMachineType, ui->comboBoxMachine,
                                   ui->comboBoxCPU, ui->comboBoxSpeed, ui->comboBoxFPU, ui->spinBoxRAM);
    connect(selector, &MachineSelector::processorChanged, this, &SettingsMachine::updateProcessorOptions);
    connect(selector, &MachineSelector::fpuChanged, this, &SettingsMachine::updateFpuOptions);
    connect(selector, &MachineSelector::machineChanged, this, [this](int id) {
        const auto *device = machine_get_device(id);
        ui->pushButtonConfigure->setEnabled(device && device->config);
        updateEccControls(id);
        emit currentMachineChanged(id);
    });

    auto warning_icon = QIcon(":/misc/qt/icons/warning.ico");
    ui->accuracyWarningIcon->setPixmap(warning_icon.pixmap(warning_icon.actualSize(QSize(16, 16))));

    auto *waitStatesModel = ui->comboBoxWaitStates->model();
    waitStatesModel->insertRows(0, 9);
    auto idx = waitStatesModel->index(0, 0);
    waitStatesModel->setData(idx, tr("Default"), Qt::DisplayRole);
    waitStatesModel->setData(idx, 0, Qt::UserRole);
    for (int i = 0; i < 8; ++i) {
        idx = waitStatesModel->index(i + 1, 0);
        waitStatesModel->setData(idx, tr("%n wait state(s)", "", i), Qt::DisplayRole);
        waitStatesModel->setData(idx, i + 1, Qt::UserRole);
    }

    if (pit_mode == 0)
        ui->radioButtonPitModeAccurate->setChecked(true);
    else if (pit_mode == 1)
        ui->radioButtonPitModeFast->setChecked(true);
    else
        ui->radioButtonPitModeAuto->setChecked(true);

    ui->groupBoxTimeSync->setChecked(time_sync & TIME_SYNC_ENABLED);
    if (time_sync & TIME_SYNC_UTC)
        ui->radioButtonUTC->setChecked(true);
    else
        ui->radioButtonLocalTime->setChecked(true);

    /* Clamp so the resulting year stays in 1980..2099. Config may hold
       a wider range; the spinner shows the clamped value, but the
       original is preserved on save unless the user changes the control. */
    original_years_offset = time_offset_years;
    original_fixed_year   = time_fixed_year;
    years_offset_manipulated = false;
    fixed_year_manipulated   = false;

    const int host_year  = QDate::currentDate().year();
    ui->spinBoxYearsOffset->setMinimum(1980 - host_year);
    ui->spinBoxYearsOffset->setMaximum(2099 - host_year);
    ui->spinBoxFixedYear->setMinimum(1980);
    ui->spinBoxFixedYear->setMaximum(2099);

    /* Pre-fill both spinners so the inactive mode already matches the
       guest year. Switching modes then needs no manual entry. */
    int offset_value = time_offset_years;
    int fixed_value  = (time_fixed_year != 0) ? time_fixed_year
                                              : qBound(1980, host_year, 2099);
    if (time_fixed_year != 0 && time_offset_years == 0) {
        offset_value = time_fixed_year - host_year;
        original_years_offset = offset_value;
    } else if (time_offset_years != 0 && time_fixed_year == 0) {
        fixed_value = host_year + time_offset_years;
        original_fixed_year = fixed_value;
    }
    {
        const QSignalBlocker b1(ui->spinBoxYearsOffset);
        const QSignalBlocker b2(ui->spinBoxFixedYear);
        ui->spinBoxYearsOffset->setValue(offset_value);
        ui->spinBoxFixedYear->setValue(fixed_value);
    }

    if (time_keep_date)
        ui->radioButtonKeepDate->setChecked(true);
    else if (time_fixed_year != 0)
        ui->radioButtonFixedYear->setChecked(true);
    else if (time_offset_years != 0)
        ui->radioButtonOffsetYears->setChecked(true);
    else
        ui->radioButtonHostDate->setChecked(true);

    updateTimeControlsEnabled();
    updateGuestYearLabel();

    preferredWaitStates = cpu_waitstates;
    preferSoftFloat = fpu_softfloat != 0;
    connect(ui->comboBoxWaitStates, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) { preferredWaitStates = index; });
    connect(ui->checkBoxFPUSoftfloat, &QCheckBox::clicked, this,
            [this](bool checked) { preferSoftFloat = checked; });
    connect(ui->checkBoxOverrideInterpreter, &QCheckBox::toggled, this,
            &SettingsMachine::updateDebugRegisterControl);

    preferEcc = mem_ecc != 0;
    ui->spinBoxECCRate->setSuffix(tr(" per hour"));
    ui->spinBoxECCRate->setValue(mem_ecc_rate);
    connect(ui->checkBoxECC, &QCheckBox::clicked, this, [this](bool checked) {
        preferEcc = checked;
        updateEccControls(currentMachineId());
    });
#ifdef USE_DYNAREC
    preferDynarec = cpu_use_dynarec != 0;
    connect(ui->checkBoxDynamicRecompiler, &QCheckBox::clicked, this,
            [this](bool checked) { preferDynarec = checked; });
#endif
    ui->checkBoxAccurateFPUEnvironment->setChecked(cpu_dyn_accurate_fpu_env);

    const int family = cpu_f ? int(cpu_f - cpu_families) : -1;
    selector->initialize({machine, family, cpu, fpu_type, int(mem_size)}, machine_get_type(machine));
    const auto stepRow = ui->comboBoxStepping->findData(cpu_stepping);
    if (stepRow >= 0)
        ui->comboBoxStepping->setCurrentIndex(stepRow);

    ui->checkBoxOverrideInterpreter->setChecked(cpu_override_interpreter ? true : false);
    ui->checkBoxLegacy808x->setChecked(cpu_legacy_808x ? true : false);
    ui->checkBoxDebugRegs486->setChecked(cpu_debug_regs_486 ? true : false);
    ui->checkBoxWeitek->setChecked(weitek_fpu != 0);

#ifndef USE_DYNAREC
    ui->checkBoxDynamicRecompiler->setEnabled(false);
    ui->checkBoxDynamicRecompiler->setVisible(false);
    ui->checkBoxAccurateFPUEnvironment->setEnabled(false);
    ui->checkBoxAccurateFPUEnvironment->setVisible(false);
#endif
}

SettingsMachine::~SettingsMachine()
{
    delete ui;
}

int
SettingsMachine::changed()
{
    int has_changed = 0;
    int temp;

    if (!selector->isComplete())
        return 0;
    const auto selected = selector->selection();
    has_changed |= (machine                    != selected.board);
    has_changed |= !originalMachineConfig.isEmpty();
    has_changed |= (cpu_f                      != &cpu_families[selected.family]);
    has_changed |= (cpu                        != selected.speed);
    has_changed |= (cpu_stepping               != ui->comboBoxStepping->currentData().toInt());
    has_changed |= (fpu_type                   != selected.fpu);
    has_changed |= (cpu_override_interpreter   != (ui->checkBoxOverrideInterpreter->isChecked() ? 1 : 0));
    has_changed |= (cpu_legacy_808x            != (ui->checkBoxLegacy808x->isChecked() ? 1 : 0));
    has_changed |= (cpu_debug_regs_486         != (ui->checkBoxDebugRegs486->isChecked() ? 1 : 0));
    has_changed |= (weitek_fpu                 != ui->checkBoxWeitek->isChecked());
#ifdef USE_DYNAREC
    has_changed |= (cpu_use_dynarec            != (ui->checkBoxDynamicRecompiler->isChecked() ? 1 : 0));
    has_changed |= (cpu_dyn_accurate_fpu_env   != (ui->checkBoxAccurateFPUEnvironment->isChecked() ? 1 : 0));
#endif
    has_changed |= (fpu_softfloat              != (ui->checkBoxFPUSoftfloat->isChecked() ? 1 : 0));

    has_changed |= (mem_size                   != uint32_t(selected.ramKiB));
    has_changed |= (mem_ecc                    != (ui->checkBoxECC->isChecked() ? 1 : 0));
    has_changed |= (mem_ecc_rate               != static_cast<uint32_t>(ui->spinBoxECCRate->value()));

    if (ui->comboBoxWaitStates->isEnabled())
        temp = ui->comboBoxWaitStates->currentData().toInt();
    else
        temp = 0;
    has_changed |= (cpu_waitstates             != temp);

    has_changed |= (pit_mode                   != pitMode());

    int sync;
    int offset_years;
    int fixed_year;
    int keep_date;
    timeSyncSettings(sync, offset_years, fixed_year, keep_date);
    has_changed |= (time_sync         != sync);
    has_changed |= (time_offset_years != offset_years);
    has_changed |= (time_fixed_year   != fixed_year);
    has_changed |= (time_keep_date    != keep_date);

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) : 0;
}

void
SettingsMachine::restore()
{
    auto ini = config_get_ini();
    for (auto device = originalMachineConfig.cbegin(); device != originalMachineConfig.cend(); ++device) {
        const char *section = device.key()->name;
        for (auto value = device.value().cbegin(); value != device.value().cend(); ++value) {
            if (value.value().isNull())
                ini_delete_var(ini, section, value.key().constData());
            else
                ini_set_string(ini, section, value.key().constData(), value.value().constData());
        }
        ini_delete_section_if_empty(ini, ini_find_section(ini, section));
    }
    originalMachineConfig.clear();
}

int
SettingsMachine::currentMachineId() const
{
    return ui->comboBoxMachine->currentData().toInt();
}

int
SettingsMachine::currentRamKiB() const
{
    return selector->selection().ramKiB;
}

/* ECC modules only for machines whose chipset emulates ECC; the error rate
   only with them. */
void
SettingsMachine::updateEccControls(int machineId)
{
    const bool hasEcc = machine_has_flags_64(machineId, MACHINE_ECC);

    ui->checkBoxECC->setEnabled(hasEcc);
    ui->checkBoxECC->setChecked(hasEcc && preferEcc);
    ui->labelECCRate->setEnabled(ui->checkBoxECC->isChecked());
    ui->spinBoxECCRate->setEnabled(ui->checkBoxECC->isChecked());
}
void
SettingsMachine::save(int soft)
{
    if (soft || !selector->isComplete())
        return;

    originalMachineConfig.clear();
    const auto selected = selector->selection();
    machine                  = selected.board;
    cpu_f                    = const_cast<cpu_family_t *>(&cpu_families[selected.family]);
    cpu                      = selected.speed;
    cpu_stepping             = ui->comboBoxStepping->currentData().toInt();
    fpu_type                 = selected.fpu;
    cpu_override_interpreter = ui->checkBoxOverrideInterpreter->isChecked() ? 1 : 0;
    cpu_legacy_808x          = ui->checkBoxLegacy808x->isChecked() ? 1 : 0;
    cpu_debug_regs_486       = ui->checkBoxDebugRegs486->isChecked() ? 1 : 0;
    weitek_fpu               = ui->checkBoxWeitek->isChecked();
#ifdef USE_DYNAREC
    cpu_use_dynarec          = ui->checkBoxDynamicRecompiler->isChecked() ? 1 : 0;
    cpu_dyn_accurate_fpu_env = ui->checkBoxAccurateFPUEnvironment->isChecked() ? 1 : 0;
#endif
    fpu_softfloat            = ui->checkBoxFPUSoftfloat->isChecked() ? 1 : 0;

    mem_size     = selected.ramKiB;
    mem_ecc      = ui->checkBoxECC->isChecked() ? 1 : 0;
    mem_ecc_rate = ui->spinBoxECCRate->value();

    if (ui->comboBoxWaitStates->isEnabled())
        cpu_waitstates = ui->comboBoxWaitStates->currentData().toInt();
    else
        cpu_waitstates = 0;

    pit_mode = pitMode();

    timeSyncSettings(time_sync, time_offset_years, time_fixed_year, time_keep_date);
}

/* The PIT mode the page selects: -1 auto, 0 accurate, 1 fast. */
int
SettingsMachine::pitMode() const
{
    if (ui->radioButtonPitModeAccurate->isChecked())
        return 0;
    if (ui->radioButtonPitModeFast->isChecked())
        return 1;
    return -1;
}

/* The time sync settings the page currently describes. At most one date mode
   applies; the others are cleared. */
void
SettingsMachine::timeSyncSettings(int &sync, int &offset_years, int &fixed_year, int &keep_date) const
{
    sync = TIME_SYNC_DISABLED;
    if (ui->groupBoxTimeSync->isChecked())
        sync = TIME_SYNC_ENABLED | (ui->radioButtonUTC->isChecked() ? TIME_SYNC_UTC : 0);

    offset_years = 0;
    fixed_year   = 0;
    keep_date    = ui->radioButtonKeepDate->isChecked() ? 1 : 0;
    if (ui->radioButtonFixedYear->isChecked())
        fixed_year = fixed_year_manipulated
                         ? ui->spinBoxFixedYear->value()
                         : (original_fixed_year != 0 ? original_fixed_year
                                                    : ui->spinBoxFixedYear->value());
    else if (ui->radioButtonOffsetYears->isChecked())
        offset_years = years_offset_manipulated
                           ? ui->spinBoxYearsOffset->value()
                           : original_years_offset;
}

void
SettingsMachine::updateProcessorOptions()
{
    if (ui->comboBoxSpeed->currentIndex() < 0)
        return;

    const auto selected = selector->selection();
    const auto *cpuFamily = &cpu_families[selected.family];
    const int cpuId = selected.speed;
    const int preferred = ui->comboBoxStepping->count() ? ui->comboBoxStepping->currentData().toInt() : cpu_stepping;
    ProcessorRevision::populate(ui->comboBoxStepping, ui->labelStepping, *cpuFamily, cpuId, preferred);
    const uint cpuType = cpuFamily->cpus[cpuId].cpu_type;
    const int machineId = selected.board;
    /* The Tandy VIS has no wait states. */
    if ((cpuType >= CPU_286) && (cpuType < CPU_386DX) && machines[machineId].init != machine_at_tandy_vis_init) {
        ui->comboBoxWaitStates->setEnabled(true);
        ui->comboBoxWaitStates->setCurrentIndex(preferredWaitStates);
    } else {
        ui->comboBoxWaitStates->setCurrentIndex(0);
        ui->comboBoxWaitStates->setEnabled(false);
    }

#ifdef USE_DYNAREC
    uint8_t flags = cpuFamily->cpus[cpuId].cpu_flags;
    if (!(flags & CPU_SUPPORTS_DYNAREC)) {
        ui->checkBoxDynamicRecompiler->setChecked(false);
        ui->checkBoxDynamicRecompiler->setEnabled(false);
        ui->checkBoxAccurateFPUEnvironment->setEnabled(false);
    } else if ((flags & CPU_REQUIRES_DYNAREC) && !cpu_override) {
        ui->checkBoxDynamicRecompiler->setChecked(true);
        ui->checkBoxDynamicRecompiler->setEnabled(false);
        ui->checkBoxAccurateFPUEnvironment->setEnabled(true);
    } else {
        ui->checkBoxDynamicRecompiler->setChecked(preferDynarec);
        ui->checkBoxDynamicRecompiler->setEnabled(true);
        ui->checkBoxAccurateFPUEnvironment->setEnabled(cpu_use_dynarec);
    }
#endif

    ui->checkBoxAccurateFPUEnvironment->setChecked(cpu_dyn_accurate_fpu_env);

    if ((cpuType < CPU_286) || (cpuType == CPU_IBM486SLC) || (cpuType == CPU_IBM486BL) ||
        !strcmp(cpuFamily->manufacturer, "Cyrix") || !strcmp(cpuFamily->manufacturer, "ST") ||
        (cpuType > CPU_486DLC))
        ui->checkBoxOverrideInterpreter->setEnabled(false);
    else
        ui->checkBoxOverrideInterpreter->setEnabled(true);

    updateDebugRegisterControl();
    bool noFpuSocket = machine_has_flags(machineId, MACHINE_NO_FPU_SOCKET);
    ui->checkBoxWeitek->setEnabled((!noFpuSocket && weitek_cpu_family_ok(cpuFamily)) || weitek_4167_supported(cpuFamily, machineId));
}

void
SettingsMachine::updateFpuOptions()
{
    const bool present = ui->comboBoxFPU->currentIndex() >= 0 && ui->comboBoxFPU->currentData().toInt() != FPU_NONE;
    const bool required = machine_has_flags(currentMachineId(), MACHINE_SOFTFLOAT_ONLY);
    ui->checkBoxFPUSoftfloat->setChecked(present && (required || preferSoftFloat));
    ui->checkBoxFPUSoftfloat->setEnabled(present && !required);
}

// Both DeviceConfig and the board preview edit the live machine section.
// Keep the first snapshot until Settings is saved or cancelled.
static QHash<QByteArray, QByteArray>
machineOptions(const device_t *device)
{
    QHash<QByteArray, QByteArray> options;
    for (auto *option = device->config; option->type != CONFIG_END; ++option) {
        if (option->name && option->name[0])
            options.insert(option->name, config_get_string(device->name, option->name, nullptr));
    }
    return options;
}

SettingsMachine::ExpansionUnit
SettingsMachine::expansionUnit() const
{
    // machine_get_config_int() reads the running machine, which may differ
    // from the pending selection. Use the selected device and its default.
    const auto *device = machine_get_device(currentMachineId());
    if (device && device->config) {
        for (auto *option = device->config; option->type != CONFIG_END; ++option) {
            if (option->type == CONFIG_BINARY && option->name && !std::strcmp(option->name, "enable_5161"))
                return config_get_int(device->name, option->name, option->default_int) ?
                       ExpansionUnit::Enabled : ExpansionUnit::Disabled;
        }
    }
    return ExpansionUnit::Unsupported;
}

void
SettingsMachine::setExpansionUnitEnabled(bool enabled)
{
    const auto unit = expansionUnit();
    if (unit == ExpansionUnit::Unsupported || enabled == (unit == ExpansionUnit::Enabled))
        return;
    const auto *device = machine_get_device(currentMachineId());
    if (!originalMachineConfig.contains(device))
        originalMachineConfig.insert(device, machineOptions(device));
    config_set_int(device->name, "enable_5161", enabled);
}

void
SettingsMachine::on_pushButtonConfigure_clicked()
{
    const int   machineId = currentMachineId();
    const auto *device    = machine_get_device(machineId);
    if (!device || !device->config)
        return;

    const bool remember = !originalMachineConfig.contains(device);
    QHash<QByteArray, QByteArray> original;
    if (remember)
        original = machineOptions(device);
    const auto unit = expansionUnit();
    const bool skipTimerChecks = config_get_int(device->name, "skip_timer_checks", 0) != 0;
    if (!DeviceConfig::ConfigureDevice(device))
        return;

    if (remember)
        originalMachineConfig.insert(device, original);
    if (unit != expansionUnit())
        emit expansionUnitChanged();
    if (cpu_follows_board(machineId) || skipTimerChecks != (config_get_int(device->name, "skip_timer_checks", 0) != 0))
        selector->refreshProcessors();

    /* The PB810 BIOS choice affects video and the IBM 5140's optional
       serial/parallel adapter determines whether COM1 is present. */
    if (!std::strcmp(machine_get_internal_name_ex(machineId), "pb810") || (machines[machineId].init == machine_ibm5140_init))
        emit currentMachineChanged(machineId);
}

void
SettingsMachine::updateDebugRegisterControl()
{
    const auto &family = cpu_families[ui->comboBoxCPU->currentData().toInt()];
    const auto  type   = family.cpus[ui->comboBoxSpeed->currentData().toInt()].cpu_type;

    /* The 386 interpreter always checks debug registers. Only the 486
       interpreter and the recompiler make these checks optional. */
    bool use486 = !ui->checkBoxOverrideInterpreter->isEnabledTo(this) || ui->checkBoxOverrideInterpreter->isChecked();
#if defined(USE_DYNAREC) && !defined(USE_GDBSTUB)
    use486 = use486 || ui->checkBoxDynamicRecompiler->isChecked();
#endif
    ui->checkBoxDebugRegs486->setEnabled(type >= CPU_386SX && use486);
}

void
SettingsMachine::on_checkBoxDynamicRecompiler_stateChanged(int state)
{
#ifdef USE_DYNAREC
    ui->checkBoxAccurateFPUEnvironment->setEnabled(state);
    updateDebugRegisterControl();
#endif
}

void
SettingsMachine::updateGuestYearLabel()
{
    const int host_year = QDate::currentDate().year();
    const int guest_year = host_year + ui->spinBoxYearsOffset->value();
    //: Same-line preview after the offset spinner. %1 is the guest year the offset gives this year.
    ui->labelGuestYear->setText(tr("(currently %1)").arg(guest_year));
}

void
SettingsMachine::updateTimeControlsEnabled()
{
    /* The group box enables and disables its children as it is checked;
       this only narrows that down to the selected date mode. */
    const bool sync = ui->groupBoxTimeSync->isChecked();

    const bool offset_mode = sync && ui->radioButtonOffsetYears->isChecked();
    const bool fixed_mode  = sync && ui->radioButtonFixedYear->isChecked();
    ui->spinBoxYearsOffset->setEnabled(offset_mode);
    ui->labelGuestYear->setEnabled(offset_mode);
    ui->spinBoxFixedYear->setEnabled(fixed_mode);
}

void
SettingsMachine::on_spinBoxYearsOffset_valueChanged(int value)
{
    Q_UNUSED(value);
    years_offset_manipulated = true;
    updateGuestYearLabel();
}

void
SettingsMachine::on_spinBoxFixedYear_valueChanged(int value)
{
    Q_UNUSED(value);
    fixed_year_manipulated = true;
}

void
SettingsMachine::on_groupBoxTimeSync_toggled(bool checked)
{
    Q_UNUSED(checked);
    updateTimeControlsEnabled();
}

void
SettingsMachine::on_radioButtonOffsetYears_toggled(bool checked)
{
    Q_UNUSED(checked);
    updateTimeControlsEnabled();
}

void
SettingsMachine::on_radioButtonFixedYear_toggled(bool checked)
{
    Q_UNUSED(checked);
    updateTimeControlsEnabled();
}
