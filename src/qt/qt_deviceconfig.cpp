/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Device configuration UI code.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2022 Cacodemon345
 */
#include "qt_settings_completer.hpp"

#include "qt_deviceconfig.hpp"
#include "qt_deviceconfig_depends.hpp"
#include "ui_qt_deviceconfig.h"
#include "qt_settings.hpp"

#include <QDebug>
#include <QCoreApplication>
#include <QComboBox>
#include <QPushButton>
#include <QFormLayout>
#include <QGroupBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QFrame>
#include <QIcon>
#include <QLineEdit>
#include <QLabel>
#include <QMessageBox>
#include <QDir>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSet>
#include <QStandardItemModel>
#include <QStyle>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QCollator>

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/vid_pc98_wab.h>
#include <86box/machine.h>
#include <86box/mouse.h>
#include <86box/midi_rtmidi.h>
#include <86box/mem.h>
#include <86box/random.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/scsi.h>
#include <86box/sound.h>
#include <86box/serial.h>
#include <86box/char_courier.h>
#include <86box/char.h>
#include <86box/vid_philips_tuner.h>
}

#include "qt_filefield.hpp"
#include "qt_elidingcombobox.hpp"
#include "qt_couriersettings.hpp"
#include "qt_deviceconfig_pc98_118.hpp"
#include "qt_models_common.hpp"
#include "qt_util.hpp"
#include "qt_preferences.hpp"
#include "qt_settingsnetwork.hpp"
#include "qt_settingsstoragecontrollers.hpp"
#ifdef Q_OS_WINDOWS
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#    include <setupapi.h>
#    include <devguid.h>
#endif

device_t *cfg_dev = NULL;

DeviceConfig::DeviceConfig(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::DeviceConfig)
    , depends(new DeviceConfigDepends(this))
{
    ui->setupUi(this);
}

DeviceConfig::~DeviceConfig()
{
    delete ui;
}

static QMap<QString, QString>
enumerateSerialDevices()
{
    QMap<QString, QString> serialDevices;
#ifdef Q_OS_WINDOWS
    auto classDevs = SetupDiGetClassDevsA(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (classDevs) {
        SP_DEVINFO_DATA devInfo = { .cbSize = sizeof(SP_DEVINFO_DATA) };
        char            buf[1024];
        DWORD           bufSize;
        for (int i = 0; SetupDiEnumDeviceInfo(classDevs, i, &devInfo); i++) {
            bufSize   = sizeof(buf);
            auto hKey = SetupDiOpenDevRegKey(classDevs, &devInfo, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
            if (!hKey || (RegQueryValueExA(hKey, "PortName", NULL, NULL, (unsigned char *) buf, &bufSize) != ERROR_SUCCESS))
                continue;
            QString path(buf);
            buf[0] = '\0';
            SetupDiGetDeviceRegistryPropertyA(classDevs, &devInfo, SPDRP_FRIENDLYNAME, &bufSize, (unsigned char *) buf, sizeof(buf), nullptr);
            QString name(buf);
            if (name.isEmpty())
                serialDevices[path] = path;
            else if (name.contains(path, Qt::CaseInsensitive))
                serialDevices[path] = name;
            else
                serialDevices[path] = QStringLiteral("%1 (%2)").arg(name, path);
        }
    }
#elif defined(Q_OS_LINUX)
    QDir class_dir("/sys/class/tty/");
    QDir dev_dir("/dev/");
    QRegularExpression regex(QStringLiteral("[^/]*/"));
    for (const auto &device : class_dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        auto driver = QFile::symLinkTarget(class_dir.absoluteFilePath(device) + "/device/driver");
        if (!driver.isEmpty() && dev_dir.exists(device)) {
            QFileInfo fi(dev_dir.canonicalPath() + '/' + device);
            if (fi.isReadable() && fi.isWritable())
                serialDevices[fi.canonicalFilePath()] = QStringLiteral("%1 (%2)").arg(device, driver.replace(regex, QStringLiteral("")));
        }
    }
#else
    QDir dev_dir("/dev/");
#    ifdef Q_OS_DARWIN
    dev_dir.setNameFilters({ "tty.*", "cu.*" });
#    else
    dev_dir.setNameFilters({ "tty[a-z]", "tty[0-9a-zA-Z][0-9]*", "cua[0-9a-zA-Z][0-9]*", "dty[0-9a-zA-Z][0-9]*" });
#    endif
    QDir::Filters serial_dev_flags = QDir::Files | QDir::NoSymLinks | QDir::Readable | QDir::Writable | QDir::NoDotAndDotDot | QDir::System;
    for (const auto &device : dev_dir.entryInfoList(serial_dev_flags))
        serialDevices[device.canonicalFilePath()] = device.fileName();
#endif
    return serialDevices;
}

QComboBox *cbox_memory         = nullptr;
QComboBox *cbox_memory_2       = nullptr;

QComboBox *cbox_bios           = nullptr;
QComboBox *cbox_in530_bootlogo = nullptr;

const _device_config_ *cfg_memory         = nullptr;
const _device_config_ *cfg_memory_2       = nullptr;

const _device_config_ *cfg_bios           = nullptr;
const _device_config_ *cfg_in530_bootlogo = nullptr;

int bios_rows = 0;

static QString
selectionText(const char *description)
{
    /* PC-98 interrupt labels already contain both hardware numbers. */
    if (!strncmp(description, "INT", 3) && strstr(description, " (IRQ "))
        return QString::fromLatin1(description);

    return DeviceConfig::tr(description);
}

/* The slot another EISA card is set to, read the way that card's init
   will read it: from its own section of the configuration, or from its
   default when it has never been configured. */
static int
EisaSlotOf(const _device_ *dev, int instance)
{
    device_context_t ctx;
    int              def = 1;

    for (const _device_config_ *c = dev->config; (c != nullptr) && (c->type != CONFIG_END); ++c) {
        if (!strcmp(c->name, "slot")) {
            def = c->default_int;
            break;
        }
    }
    device_set_context(&ctx, dev, instance);
    return config_get_int(ctx.name, const_cast<char *>("slot"), def);
}

/* One card to a slot. The other EISA cards the settings currently hold,
   SCSI and network, each have a slot; those choices are greyed out here,
   the way a SCSI ID already taken is greyed out for a disk. The card being
   configured keeps whatever it has, so a clash left over from an older
   configuration shows as the selected, disabled entry and must be moved. */
void
DeviceConfig::GreyOutTakenEisaSlots(QComboBox *cbox, int instance)
{
    auto     *settings = qobject_cast<Settings *>(parentWidget());
    auto     *model    = qobject_cast<QStandardItemModel *>(cbox->model());
    QSet<int> taken;

    if ((settings == nullptr) || (model == nullptr))
        return;

    /* A Settings page not built yet has the saved configuration's cards. */
    for (int i = 0; i < SCSI_CARD_MAX; ++i) {
        const int       card = (settings->storageControllers != nullptr) ? settings->storageControllers->scsiCard(i)
                                                                         : scsi_card_current[i];
        const _device_ *dev  = scsi_card_getdevice(card);

        if ((dev == nullptr) || !(dev->flags & DEVICE_EISA))
            continue;
        if ((dev == cfg_dev) && ((i + 1) == instance))
            continue;
        taken.insert(EisaSlotOf(dev, i + 1));
    }
    for (int i = 0; i < NET_CARD_MAX; ++i) {
        const int       card = (settings->network != nullptr) ? settings->network->netCard(i)
                                                              : net_cards_conf[i].device_num;
        const _device_ *dev  = network_card_getdevice(card);

        if ((dev == nullptr) || !(dev->flags & DEVICE_EISA))
            continue;
        if ((dev == cfg_dev) && ((i + 1) == instance))
            continue;
        taken.insert(EisaSlotOf(dev, i + 1));
    }

    for (int row = 0; row < model->rowCount(); ++row) {
        auto *item = model->item(row);

        if ((item != nullptr) && taken.contains(item->data(Qt::UserRole).toInt()))
            item->setEnabled(false);
    }
}

bool
DeviceConfig::ProcessConfig(void *dc, const void *c, const bool is_dep)
{
    auto         *device_context = static_cast<device_context_t *>(dc);
    const auto   *config         = static_cast<const _device_config_ *>(c);
    const QString blank          = "";
    const QString colon          = Preferences::labelColon();
    int           bios           = -1;
    int           p;
    int           q;
    auto         *formLayout     = ui->formLayout;
    auto         *pageForm       = formLayout;

    if (config == NULL)
        return false;

    for (; config->type != CONFIG_END; ++config) {
        const int config_type = config->type & CONFIG_TYPE_MASK;

        /* Ignore options of the wrong class. */
        if (!!(config->type & CONFIG_DEP) != is_dep)
            continue;

        /* If this is a BIOS-dependent option and it's BIOS, ignore it. */
        if (!!(config->type & CONFIG_DEP) && (config_type == CONFIG_BIOS))
            continue;

        if (!is_dep && (config_type == CONFIG_ADVANCED || config_type == CONFIG_DRIVER_COMPAT)) {
            if (!configTabs) {
                configTabs = new QTabWidget(this);
                ui->verticalLayout->removeWidget(ui->generalPage);
                configTabs->addTab(ui->generalPage, tr("General"));
                ui->verticalLayout->insertWidget(0, configTabs);
            }

            auto *page = new QWidget(configTabs);
            if (config_type == CONFIG_DRIVER_COMPAT) {
                advancedPage = page;
                auto *pageLayout = new QVBoxLayout(page);
                auto *caution = new QLabel(tr("Do not touch unless you know what you're doing."));
                auto font = caution->font();
                font.setBold(true);
                caution->setFont(font);
                caution->setWordWrap(true);
                pageLayout->addWidget(caution);
                auto *hint = new QLabel(tr("Clear a switch to use the corresponding datasheet behavior."));
                hint->setWordWrap(true);
                pageLayout->addWidget(hint);
                auto *unlock = new QCheckBox(tr("I know what I'm doing"));
                unlock->setObjectName(QStringLiteral("unlockAdvancedSettings"));
                pageLayout->addWidget(unlock);

                auto *overrides = new QGroupBox(tr("Driver compatibility"));
                overrides->setEnabled(false);
                connect(unlock, &QCheckBox::toggled, overrides, &QGroupBox::setEnabled);
                pageLayout->addWidget(overrides);
                pageLayout->addStretch();
                formLayout = new QFormLayout(overrides);
            } else {
                formLayout = new QFormLayout(page);
            }
            formLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            pageForm = formLayout;
            /* A marker can name a separate page using its description. */
            configTabs->addTab(page, config->description && config->description[0] ? tr(config->description) : tr("Advanced"));
            continue;
        }

        if (config_type == CONFIG_GROUP) {
            auto *group = new QGroupBox(tr(config->description));
            formLayout = new QFormLayout(group);
            formLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            pageForm->addRow(group);
            depends->add(config, pageForm);
            continue;
        }

        const int config_major_type = (config_type >> CONFIG_SHIFT) << CONFIG_SHIFT;

        int  value    = 0;
        auto selected = blank;

        const int firstRow = formLayout->rowCount();

        switch (config_major_type) {
            default:
                break;
            case CONFIG_TYPE_INT:
                value = config_get_int(device_context->name, config->name, config->default_int);
                break;
            case CONFIG_TYPE_HEX16:
                value = config_get_hex16(device_context->name, const_cast<char *>(config->name),
                                         config->default_int);
                break;
            case CONFIG_TYPE_HEX20:
                value = config_get_hex20(device_context->name, const_cast<char *>(config->name),
                                         config->default_int);
                break;
            case CONFIG_TYPE_STRING:
                selected = QString::fromUtf8(config_get_string(device_context->name, config->name,
                                                                 const_cast<char *>(config->default_string)));
                break;
        }

        switch (config->type & ~CONFIG_WARN_PERFORMANCE) {
            default:
                break;
            case CONFIG_BINARY:
                {
                    auto *cbox = new QCheckBox();
                    cbox->setObjectName(config->name);
                    cbox->setChecked(value > 0);
                    if (config->type & CONFIG_WARN_PERFORMANCE) {
                        const QIcon icon(QStringLiteral(":/misc/qt/icons/warning.ico"));
                        const QString warning = QCoreApplication::translate(
                            "SettingsMachine", "These settings are only needed by software that depends on "
                                               "very specific hardware behavior. They can greatly reduce performance.");
                        const auto updateWarning = [cbox, icon, warning](bool enabled) {
                            cbox->setIcon(enabled ? icon : QIcon());
                            cbox->setToolTip(enabled ? warning : QString());
                        };
                        connect(cbox, &QCheckBox::toggled, cbox, updateWarning);
                        updateWarning(cbox->isChecked());
                    }
                    if (formLayout == pageForm &&
                        !(advancedPage && advancedPage->isAncestorOf(formLayout->parentWidget()))) {
                        formLayout->addRow(tr(config->description).append(colon), cbox);
                    } else {
                        cbox->setText(tr(config->description));
                        formLayout->addRow(cbox);
                    }
                    if (advancedPage && advancedPage->isAncestorOf(cbox))
                        advancedDefaults.append({cbox, config->default_int > 0});
                    break;
                }
#ifdef USE_RTMIDI
            case CONFIG_MIDI_OUT:
                {
                    auto *cbox   = new QComboBox();
                    cbox->setObjectName(config->name);
                    cbox->setMaxVisibleItems(30);
                    auto *model        = cbox->model();
                    int   currentIndex = -1;
                    for (int i = 0; i < rtmidi_out_get_num_devs(); i++) {
                        char midiName[512] = { 0 };
                        rtmidi_out_get_dev_name(i, midiName);

                        Models::AddEntry(model, midiName, i);
                        if (i == value)
                            currentIndex = i;
                    }
                    formLayout->addRow(tr(config->description).append(colon), cbox);
                    cbox->setCurrentIndex(currentIndex);
                    break;
                }
            case CONFIG_MIDI_IN:
                {
                    auto *cbox   = new QComboBox();
                    cbox->setObjectName(config->name);
                    cbox->setMaxVisibleItems(30);
                    auto *model        = cbox->model();
                    int   currentIndex = -1;
                    for (int i = 0; i < rtmidi_in_get_num_devs(); i++) {
                        char midiName[512] = { 0 };
                        rtmidi_in_get_dev_name(i, midiName);

                        Models::AddEntry(model, midiName, i);
                        if (i == value)
                            currentIndex = i;
                    }
                    formLayout->addRow(tr(config->description).append(colon), cbox);
                    cbox->setCurrentIndex(currentIndex);
                    break;
                }
#endif
            case CONFIG_INT:
            case CONFIG_SELECTION:
            case CONFIG_HEX16:
            case CONFIG_HEX20:
                {
                    auto *cbox = new QComboBox();
                    cbox->setObjectName(config->name);
                    cbox->setMaxVisibleItems(30);
                    auto *model        = cbox->model();
                    int   currentIndex = -1;
                    int   rows         = 0;

                    for (auto *sel = config->selection; (sel != nullptr) && (sel->description != nullptr) &&
                                                        (strlen(sel->description) > 0); ++sel) {
                        int row = Models::AddEntry(model, selectionText(sel->description), sel->value);

                        if (sel->value == value)
                            currentIndex = row;

                        rows++;
                    }
                    formLayout->addRow(tr(config->description).append(colon), cbox);
                    cbox->setCurrentIndex(currentIndex);
                    if (rows < 2)
                        cbox->setEnabled(false);
                    if (!strcmp(config->name, "slot") && (cfg_dev != nullptr) && (cfg_dev->flags & DEVICE_EISA))
                        GreyOutTakenEisaSlots(cbox, device_context->instance);
                    if (!strcmp(config->name, "memory") || !strcmp(config->name, "framebuffer_memory")) {
                        cbox_memory   = cbox;
                        cfg_memory    = config;
                    }    
                    if (!strcmp(config->name, "texture_memory")) {
                        cbox_memory_2 = cbox;
                        cfg_memory_2  = config;
                    }
                    if (!strcmp(config->name, "boot_logo") &&
                        (cfg_dev != nullptr) && !strcmp(cfg_dev->internal_name, "in530")) {
                        cbox_in530_bootlogo = cbox;
                        cfg_in530_bootlogo  = config;
                    }
                    break;
                }
            case CONFIG_BIOS:
                {
                    auto *cbox   = new QComboBox();
                    cbox->setObjectName(config->name);
                    cbox->setMaxVisibleItems(30);
                    auto *model        = cbox->model();
                    int   currentIndex = -1;
                    int   rows         = 0;

                    if ((selected != nullptr) && (selected.length() == 1)) {
                        device_migrate_config_bios((const void *) config, device_context->name);
                        selected = config_get_string(device_context->name, const_cast<char *>(config->name),
                                                     const_cast<char *>(config->default_string));
                    }

                    q = 0;
                    for (auto *bios = config->bios; (bios != nullptr) &&
                                                    (bios->name != nullptr) &&
                                                    (bios->internal_name != nullptr) &&
                                                    (strlen(bios->name) > 0) &&
                                                    (strlen(bios->internal_name) > 0) &&
                                                    (bios->files_no != 0); ++bios) {
                        p = 0;
                        if (bios->files_no > 0) {
                            for (int d = 0; d < bios->files_no; d++)
                                p += !!rom_present(const_cast<char *>(bios->files[d]));
                        }
                        if ((bios->files_no == -1) || (p == bios->files_no)) {
                            const int row = Models::AddEntry(model, tr(bios->name), q);
                            if (!strcmp(selected.toUtf8().constData(), bios->internal_name))
                                currentIndex = row;
                            else if (currentIndex == -1)
                                currentIndex = row;

                            rows++;
                        }
                        q++;
                    }

                    bios_rows = rows;
                    bios = currentIndex;
                    cbox->setCurrentIndex(currentIndex);
                    if (rows > 0) {
                        formLayout->addRow(tr(config->description).append(colon), cbox);
                        cbox->setEnabled(rows > 1);
                    } else {
                        delete cbox;
                        cbox = nullptr;
                    }

                    cbox_bios = cbox;
                    cfg_bios  = config;
                    break;
                }
            case CONFIG_SPINNER:
                {
                    auto *spinBox = new QSpinBox();
                    spinBox->setObjectName(config->name);
                    spinBox->setMaximum(config->spinner.max);
                    spinBox->setMinimum(config->spinner.min);
                    if (config->spinner.step > 0)
                        spinBox->setSingleStep(config->spinner.step);
                    spinBox->setValue(value);
                    formLayout->addRow(tr(config->description).append(colon), spinBox);
                    break;
                }
            case CONFIG_FNAME:
                {
                    auto *fileField = new FileField(this);
                    fileField->setObjectName(config->name);
                    fileField->setFileName(selected);
                    fileField->setCreateFile(!!config->default_int);
                    const QString filter = QString::fromUtf8(config->file_filter).section('|', 0, 0);
                    static const QRegularExpression extensionFilter(
                        QStringLiteral(R"(^(.+) \((\*\.[^\s()]+(?:\s+\*\.[^\s()]+)*)\)$)"));
                    const auto match = extensionFilter.match(filter);
                    QString nameFilters = tr("All files") + QStringLiteral(" (*)");
                    if (match.hasMatch()) {
                        QStringList extensions = match.captured(2).simplified().split(' ');
                        for (auto &extension : extensions)
                            extension.remove(0, 2); // Strip "*." for DlgFilter.
                        nameFilters.prepend(tr(match.captured(1).toUtf8().constData()) + util::DlgFilter(extensions));
                    }
                    fileField->setFilter(nameFilters);
                    if (formLayout != ui->formLayout) {
                        fileField->setMinimumWidth(fileField->minimumSizeHint().width());
                        fileField->setMaximumWidth(QWIDGETSIZE_MAX);
                    }
                    formLayout->addRow(tr(config->description).append(colon), fileField);
                    break;
                }
            case CONFIG_DIRNAME:
                {
                    auto *fileField = new FileField(this);
                    fileField->setObjectName(config->name);
                    fileField->setFileName(selected);
                    fileField->setDirectory(true);
                    if (formLayout != ui->formLayout) {
                        fileField->setMinimumWidth(fileField->minimumSizeHint().width());
                        fileField->setMaximumWidth(QWIDGETSIZE_MAX);
                    }
                    formLayout->addRow(tr(config->description).append(colon), fileField);
                    break;
                }
            case CONFIG_STRING:
                {
                    if (device_context->dev == &pc98_wab_device && !strcmp(config->name, "model")) {
                        auto *cbox = new ElidingComboBox();
                        cbox->setObjectName(config->name);
                        cbox->setMaxVisibleItems(30);
                        cbox->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
                        cbox->setMinimumContentsLength(20);
                        cbox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
                        for (const auto *model = pc98_wab_models; model->device; ++model)
                            cbox->addItem(tr(model->description), QString::fromUtf8(model->device->internal_name));
                        const auto *current = pc98_wab_get_model(selected.toUtf8().constData());
                        cbox->setCurrentIndex(cbox->findData(QString::fromUtf8(current->device->internal_name)));
                        formLayout->addRow(tr(config->description).append(colon), cbox);
                        break;
                    }
                    const auto lineEdit = new QLineEdit;
                    lineEdit->setObjectName(config->name);
                    lineEdit->setCursor(Qt::IBeamCursor);
                    lineEdit->setText(selected);
                    lineEdit->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);
                    lineEdit->setMinimumWidth(150);
                    formLayout->addRow(tr(config->description).append(colon), lineEdit);
                    break;
                }
            case CONFIG_STRHEX:
                {
                    const auto lineEdit = new QLineEdit;
                    lineEdit->setObjectName(config->name);
                    // The mask fixes both the character set and the width: four hex digits,
                    // which is exactly the 16-bit range this type is meant to hold.
                    lineEdit->setInputMask("HHHH;0");
                    lineEdit->setText(selected.toUpper());
                    lineEdit->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);
                    formLayout->addRow(tr(config->description).append(colon), lineEdit);
                    break;
                }
            case CONFIG_SERPORT:
                {
                    auto *cbox = new QComboBox();
                    cbox->setObjectName(config->name);
                    cbox->setMaxVisibleItems(30);
                    auto *model         = cbox->model();
                    int   currentIndex  = 0;
                    auto  serialDevices = enumerateSerialDevices();
                    auto  serialPaths   = serialDevices.keys();
                    QCollator collator(QLocale::English); /* https://github.com/keepassxreboot/keepassxc/issues/11813 - also happens on Windows */
                    collator.setNumericMode(true);
                    std::sort(serialPaths.begin(), serialPaths.end(), collator);
#ifdef Q_OS_WINDOWS
                    if (selected.startsWith("\\\\.\\"))
                        selected.remove(0, 4);
#endif
                    Models::AddEntry(model, tr("None"), "");
                    for (const auto &path : serialPaths) {
                        const int row = Models::AddEntry(model, serialDevices[path], path);
                        if (selected == path)
                            currentIndex = row;
                    }

                    formLayout->addRow(tr(config->description).append(colon), cbox);
                    cbox->setCurrentIndex(currentIndex);
                    break;
                }
            case CONFIG_KEYCARD:
                {
                    const auto lineEdit = new QLineEdit;
                    lineEdit->setObjectName(config->name);
                    // The mask fixes both the character set and the width: eight BCD digits
                    // of the serial number, then the four hexadecimal digits of the
                    // application number.
                    lineEdit->setText(selected.toUpper());
                    lineEdit->setInputMask("99999999HHHH;0");
                    lineEdit->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);
                    formLayout->addRow(tr(config->description).append(colon), lineEdit);
                    break;
                }
            case CONFIG_MAC:
                {
                    // A widget for the line edit and the generate button, to hide them as one
                    const auto macField       = new QWidget;
                    const auto hboxLayout     = new QHBoxLayout(macField);
                    const auto generateButton = new QPushButton(tr("Generate"));
                    const auto lineEdit       = new QLineEdit;
                    // Allow the line edit to expand and fill available space
                    lineEdit->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);
                    lineEdit->setInputMask("HH:HH:HH;0");
                    lineEdit->setObjectName(config->name);
                    // An OUI is the first half of the station address, so a generated one
                    // must leave the individual/group bit clear (a set bit makes the card's
                    // own address a multicast one) and sets the locally administered bit.
                    bool is_oui       = !strcmp(config->name, "mac_oui");
                    auto generate_mac = [is_oui] {
                        uint8_t first = random_generate();
                        if (is_oui)
                            first = (first & 0xfc) | 0x02;
                        return QString::asprintf("%02X:%02X:%02X", first, random_generate(), random_generate());
                    };
                    // Display the current, default or generated MAC in uppercase
                    // When stored it will be converted to lowercase
                    if (config_get_mac(device_context->name, config->name,
                                       config->default_int)
                        & 0xFF000000) {
                        if (config->default_string != nullptr)
                            lineEdit->setText(QString(config->default_string).toUpper());
                        else
                            lineEdit->setText(generate_mac());
                    } else {
                        auto current_mac = QString(config_get_string(device_context->name, config->name,
                                                                     const_cast<char *>(config->default_string)));
                        lineEdit->setText(current_mac.toUpper());
                    }
                    // Action for the generate button
                    connect(generateButton, &QPushButton::clicked, [lineEdit, generate_mac] {
                        lineEdit->setText(generate_mac());
                    });
                    hboxLayout->addWidget(lineEdit);
                    hboxLayout->addWidget(generateButton);
                    hboxLayout->setContentsMargins(0, 0, 0, 0);
                    macField->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);
                    formLayout->addRow(tr(config->description).append(colon), macField);
                    break;
                }
        }

        if (formLayout->rowCount() > firstRow)
            depends->add(config, formLayout, selected);
        else
            depends->addMissing(config);
    }

    depends->start();
    if ((cbox_bios != nullptr) && (cfg_bios != nullptr) && ((bios != -1) || (cfg_bios->depends_on != nullptr)) &&
        (((cfg_memory != nullptr) && (cbox_memory != nullptr)) ||
         ((cfg_in530_bootlogo != nullptr) && (cbox_in530_bootlogo != nullptr))))
        connect(cbox_bios, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &DeviceConfig::on_comboIndexChanged);

    on_comboIndexChanged(bios);
    return formLayout != ui->formLayout;
}

int
DeviceConfig::ConfigureDevice(const _device_ *device, int instance, Settings *settings)
{
    const QString blank          = "";

    int has_changed = 0;

    cfg_dev = (device_t *) device;

    cbox_memory         = nullptr;
    cbox_memory_2       = nullptr;

    cbox_bios           = nullptr;
    cbox_in530_bootlogo = nullptr;

    cfg_memory          = nullptr;
    cfg_memory_2        = nullptr;

    cfg_bios            = nullptr;
    cfg_in530_bootlogo  = nullptr;

    bios_rows     = 0;

    DeviceConfig dc(settings);
    dc.setWindowTitle(tr("%1 Device Configuration").arg(DeviceName(device, device->internal_name, -1)));

    device_context_t device_context;
    device_set_context(&device_context, device, instance);

    const _device_config_ *config = device->config;

    const bool has_pages = dc.ProcessConfig(&device_context, config, false);

    /* An explicit tuner model owns its FM-radio capability; the board option
       only applies while the generic automatic tuner is selected. */
    auto *tuner_combo = dc.findChild<QComboBox *>("tuner");
    auto *fm_check    = dc.findChild<QCheckBox *>("fm_radio");
    if ((tuner_combo != nullptr) && (fm_check != nullptr)) {
        const auto update_fm = [tuner_combo, fm_check] {
            const auto model = static_cast<philips_tuner_model_t>(tuner_combo->currentData().toInt());
            if (model == PHILIPS_TUNER_AUTO) {
                fm_check->setEnabled(true);
                return;
            }
            fm_check->setChecked(philips_tuner_model_has_fm(model));
            fm_check->setEnabled(false);
        };
        QObject::connect(tuner_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dc,
                         [update_fm](int) { update_fm(); });
        update_fm();
    }

    if (device == &pc98_118_device)
        pc98_118_ui::configure(&dc, tr("PnP assigned"), tr("Not applicable (PnP off)"), tr("Not applicable (machine group)"));

    /* The modem's own settings are not in the configuration but in its
       EEPROM, which is only written if this dialog is accepted. */
    const bool is_courier = (device == &courier_isa_device) || (device == &char_courier_com_device);
    QByteArray courier_images[2]; /* the second is the I-modem's */
    if (is_courier) {
        auto *button = new QPushButton(tr("Modem settings…"));
        button->setObjectName(QStringLiteral("courier_settings"));
        connect(button, &QPushButton::clicked, &dc, [&dc, &courier_images, config, instance] {
            const auto &version = config->bios[dc.findChild<QComboBox *>("firmware")->currentData().toInt()];
            const bool  imodem  = !strncmp(version.internal_name, COURIER_IMODEM, strlen(COURIER_IMODEM));
            auto       &image   = courier_images[imodem];

            CourierSettings editor(image.isEmpty() ? CourierSettings::load(instance, imodem) : image,
                                   CourierSettings::loadFirmware(instance, version.files[0], imodem), &dc);
            if (editor.exec() == QDialog::Accepted)
                image = editor.image();
        });
        int                   row = -1;
        QFormLayout::ItemRole role;
        dc.ui->formLayout->getWidgetPosition(dc.findChild<QLineEdit *>("number"), &row, &role);
        dc.ui->formLayout->insertRow(row + 1, tr("Stored settings").append(Preferences::labelColon()), button);

        /* The model is not a setting of its own: it goes with the firmware. This
           box chooses which versions the other lists. */
        struct Version {
            QString  name;
            QVariant data;
            int      model;
        };
        static constexpr struct {
            const char *prefix;
            const char *name;
        } models[]         = COURIER_MODELS;
        auto          *firmware = dc.findChild<QComboBox *>("firmware");
        auto          *model    = new QComboBox;
        QList<Version> versions;
        const auto     model_of = [](const char *id) {
            for (int i = static_cast<int>(std::size(models)) - 1; i > 0; i--)
                if (!strncmp(id, models[i].prefix, strlen(models[i].prefix)))
                    return i;
            return 0;
        };
        for (int i = 0; firmware && (i < firmware->count()); i++) {
            const auto data = firmware->itemData(i);
            versions.append({ firmware->itemText(i), data, model_of(config->bios[data.toInt()].internal_name) });
        }
        for (int i = 0; i < static_cast<int>(std::size(models)); i++)
            if (std::any_of(versions.cbegin(), versions.cend(), [i](const Version &version) { return version.model == i; }))
                model->addItem(tr(models[i].name), i);
        model->setObjectName(QStringLiteral("courier_model"));
        model->setEnabled(model->count() > 1);
        const auto list_versions = [firmware, model, versions](const QVariant &chosen) {
            firmware->clear();
            for (const auto &version : versions)
                if (version.model == model->currentData().toInt())
                    firmware->addItem(version.name, version.data);
            firmware->setCurrentIndex(std::max(0, firmware->findData(chosen)));
            firmware->setEnabled(firmware->count() > 1);
        };
        if (firmware) {
            const auto chosen = firmware->currentData();
            model->setCurrentIndex(model->findData(model_of(config->bios[chosen.toInt()].internal_name)));
            list_versions(chosen);
            connect(model, QOverload<int>::of(&QComboBox::currentIndexChanged), &dc, [list_versions] { list_versions({}); });
            /* These options mean nothing to the I-modem. */
            const auto enable_options = [&dc, model] {
                const bool analog = strcmp(models[model->currentData().toInt()].prefix, COURIER_IMODEM) != 0;

                for (const char *name : { "direct", "caller_id", "sw_dtr", "sw_noanswer", "sw_noecho", "sw_numeric",
                                          "sw_quiet", "sw_quietanswer", "sw_escape", "sw_carrier" })
                    if (auto *widget = dc.findChild<QWidget *>(name))
                        widget->setEnabled(analog);
            };
            connect(model, QOverload<int>::of(&QComboBox::currentIndexChanged), &dc, enable_options);
            enable_options();
        }
        dc.ui->formLayout->insertRow(0, tr("Model").append(Preferences::labelColon()), model);
    }

    /* After a choice has made the dialog larger, its buttons are not to be below the screen. */
    const auto keepOnScreen = [&dc] {
        const QRect screen = util::screenOfWidget(&dc)->availableGeometry();
        const QRect frame  = dc.frameGeometry();
        const int   x      = qMax(screen.left(), qMin(frame.left(), screen.right() + 1 - frame.width()));
        const int   y      = qMax(screen.top(), qMin(frame.top(), screen.bottom() + 1 - frame.height()));
        if (frame.topLeft() != QPoint(x, y))
            dc.move(x, y);
    };

    if (has_pages) {
        const QSize preferredSize = dc.sizeHint();
        auto *scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        auto *tabs = dc.configTabs;
        if (tabs)
            tabs->removeTab(tabs->indexOf(dc.ui->generalPage));
        else
            dc.ui->verticalLayout->removeWidget(dc.ui->generalPage);
        scroll->setWidget(dc.ui->generalPage);
        if (tabs) {
            /* There is no General page if the first option already starts another. */
            if (dc.ui->formLayout->rowCount() > 0) {
                tabs->insertTab(0, scroll, tr("General"));
            } else {
                scroll->setParent(&dc);
                scroll->hide();
            }
            tabs->setCurrentIndex(0);
        } else {
            dc.ui->verticalLayout->insertWidget(0, scroll);
        }
        if (dc.advancedPage) {
            const int advanced = tabs->indexOf(dc.advancedPage);
            const QIcon warningIcon(QStringLiteral(":/misc/qt/icons/warning.ico"));
            const auto updateWarning = [tabs, advanced, checks = dc.advancedDefaults, warningIcon] {
                bool changed = false;
                for (const auto &option : checks) {
                    const bool differs = option.first->isChecked() != option.second;
                    option.first->setIcon(differs ? warningIcon : QIcon());
                    changed |= differs;
                }
                tabs->setTabIcon(advanced, changed ? warningIcon : QIcon());
                tabs->setTabToolTip(advanced, changed ? tr("Advanced settings differ from their defaults.") : QString());
            };
            for (const auto &option : dc.advancedDefaults)
                connect(option.first, &QCheckBox::toggled, tabs, updateWarning);
            updateWarning();
        }

        const int border = 2 * dc.style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, &dc);
        const int caption = dc.style()->pixelMetric(QStyle::PM_TitleBarHeight, nullptr, &dc);
        const auto limit = [&dc, scroll, border, caption](QSize size) {
            const QSize workArea = util::screenOfWidget(&dc)->availableGeometry().size();
            const QSize available = workArea - QSize(border, border + caption);
            if (size.height() > available.height()) /* room for the scroll bar beside the page */
                size.rwidth() += scroll->verticalScrollBar()->sizeHint().width();
            return size.boundedTo(available);
        };
        dc.resize(limit(tabs ? preferredSize.expandedTo(dc.sizeHint()) : preferredSize));
        /* It only grows, as the user can change the size too. */
        dc.depends->changed = [&dc, scroll, tabs, limit, keepOnScreen] {
            dc.on_comboIndexChanged(0); /* Another ROM has other limits for the memory, and none if it is left out. */
            /* Only the page that is shown has its right size. */
            const QSize page  = tabs ? tabs->currentWidget()->size() : scroll->size();
            const QSize whole = scroll->widget()->sizeHint() + dc.size() - page;
            const QSize size  = limit(whole.expandedTo(dc.sizeHint())).expandedTo(dc.size());
            if (size != dc.size()) {
                dc.resize(size);
                keepOnScreen();
            }
        };
    } else {
        const auto device_label = new QLabel(DeviceName(device, device->internal_name, -1));
        device_label->setAlignment(Qt::AlignCenter);
        dc.ui->formLayout->insertRow(0, device_label);
        const auto line = new QFrame;
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Sunken);
        dc.ui->formLayout->insertRow(1, line);
        if (device == &pc98_wab_device) {
            dc.setFixedWidth(qMin(640, util::screenOfWidget(&dc)->availableGeometry().width()));
            auto *model = dc.findChild<QComboBox *>("model");
            if (!pc98_wab_supports_a2(settings ? settings->currentMachine() : machine)) {
                const int a2 = model->findData(QString::fromUtf8(pc9821a_e11_device.internal_name));
                if (model->currentIndex() == a2)
                    model->setCurrentIndex(model->findData(QString::fromUtf8(pc98_wab_b3_device.internal_name)));
                model->removeItem(a2);
            }
            auto *window = dc.findChild<QComboBox *>("vram_addr");
            auto *label = dc.ui->formLayout->labelForField(window);
            auto *mbo_d = dc.findChild<QCheckBox *>("wsn_v_mbo_d");
            auto *mbo_d_label = dc.ui->formLayout->labelForField(mbo_d);
            auto *sro_f = dc.findChild<QCheckBox *>("wsn_v_sro_f");
            auto *sro_f_label = dc.ui->formLayout->labelForField(sro_f);
            const auto setRowVisible = [&dc](QWidget *field, QWidget *field_label, bool visible) {
                if (!field)
                    return;
                if (visible && dc.ui->formLayout->indexOf(field) < 0)
                    dc.ui->formLayout->addRow(field_label, field);
                else if (!visible && dc.ui->formLayout->indexOf(field) >= 0) {
                    const auto row = dc.ui->formLayout->takeRow(field);
                    delete row.labelItem;
                    delete row.fieldItem;
                }
                field->setVisible(visible);
                if (field_label)
                    field_label->setVisible(visible);
            };
            const auto updateWindow = [&dc, model, window, label, mbo_d, mbo_d_label, sro_f, sro_f_label, setRowVisible] {
                const auto cur = model->currentData().toString();
                const bool is_b3 = cur == pc98_wab_b3_device.internal_name;
                const bool is_wsn_v = (cur == pc98_melco_wsn_v2_device.internal_name) || (cur == pc98_melco_wsn_v4_device.internal_name);
                setRowVisible(window, label, is_b3);
                setRowVisible(mbo_d, mbo_d_label, is_wsn_v);
                setRowVisible(sro_f, sro_f_label, is_wsn_v);
                dc.ui->formLayout->activate();
                dc.ui->verticalLayout->activate();
                dc.setFixedSize(dc.width(), dc.minimumSizeHint().height());
            };
            connect(model, QOverload<int>::of(&QComboBox::currentIndexChanged), &dc, updateWindow);
            updateWindow();
        } else {
            dc.depends->changed = [&dc, keepOnScreen] {
                dc.on_comboIndexChanged(0);
                dc.setFixedSize(dc.minimumSizeHint().expandedTo(QSize(dc.width(), 0)));
                keepOnScreen();
            };
            dc.setFixedSize(dc.minimumSizeHint());
        }
    }

    if (dc.exec() == QDialog::Accepted) {
        dc.depends->finish();
        if (config == NULL)
            return 0;

        for (const bool imodem : { false, true }) {
            const auto &image = courier_images[imodem];
            if (image.isEmpty() || (image == CourierSettings::load(instance, imodem)))
                continue;
            if (!CourierSettings::save(instance, image))
                QMessageBox::critical(settings, tr("Modem settings"), tr("The file could not be written."));
            has_changed |= 1;
        }

        for (config = device->config; config->type != CONFIG_END; ++config) {
            const int config_type = config->type & CONFIG_TYPE_MASK;
            if (config_type == CONFIG_GROUP || config_type == CONFIG_ADVANCED || config_type == CONFIG_DRIVER_COMPAT)
                continue;
            /* A value that is not in its list stays, and does not turn into 0. */
            const auto *list = dc.findChild<QComboBox *>(config->name);
            if ((list != nullptr) && (list->currentIndex() < 0))
                continue;
            if (dc.depends->isLeftOut(config))
                continue;

            const int config_major_type = (config_type >> CONFIG_SHIFT) << CONFIG_SHIFT;

            int  value    = 0;
            auto selected = blank;

            switch (config_major_type) {
                default:
                    break;
                case CONFIG_TYPE_INT:
                    value = config_get_int(device_context.name, const_cast<char *>(config->name),
                                           config->default_int);
                    break;
                case CONFIG_TYPE_HEX16:
                    value = config_get_hex16(device_context.name, const_cast<char *>(config->name),
                                             config->default_int);
                    break;
                case CONFIG_TYPE_HEX20:
                    value = config_get_hex20(device_context.name, const_cast<char *>(config->name),
                                             config->default_int);
                    break;
                case CONFIG_TYPE_STRING:
                    selected = config_get_string(device_context.name, const_cast<char *>(config->name),
                                                 const_cast<char *>(config->default_string));
                    break;
            }

            switch (config->type & ~CONFIG_WARN_PERFORMANCE) {
                default:
                    break;
                case CONFIG_BINARY:
                    {
                        const auto *cbox = dc.findChild<QCheckBox *>(config->name);
                        if (value != (cbox->isChecked() ? 1 : 0)) {
                            config_set_int(device_context.name, const_cast<char *>(config->name), cbox->isChecked() ? 1 : 0);
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_MIDI_OUT:
                case CONFIG_MIDI_IN:
                case CONFIG_INT:
                case CONFIG_SELECTION:
                    {
                        auto *cbox = dc.findChild<QComboBox *>(config->name);
                        value = config_get_int(device_context.name, const_cast<char *>(config->name),
                                               config->default_int);
                        if (value != cbox->currentData().toInt()) {
                            config_set_int(device_context.name, const_cast<char *>(config->name), cbox->currentData().toInt());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_BIOS:
                    {
                        if (bios_rows > 0) {
                            auto *cbox = dc.findChild<QComboBox *>(config->name);
                            if (cbox->currentIndex() >= 0) {
                                int idx = cbox->currentData().toInt();
                                if (strcmp(selected.toUtf8(), const_cast<char *>(config->bios[idx].internal_name))) {
                                    config_set_string(device_context.name, const_cast<char *>(config->name), const_cast<char *>(config->bios[idx].internal_name));
                                    has_changed |= 1;
                                }
                            }
                        }
                        break;
                    }
                case CONFIG_SERPORT:
                    {
                        auto *cbox = dc.findChild<QComboBox *>(config->name);
                        auto  path = cbox->currentData().toString().toUtf8();
                        if (strcmp(selected.toUtf8(), path)) {
                            config_set_string(device_context.name, const_cast<char *>(config->name), path);
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_STRING:
                    {
                        const auto *cbox = dc.findChild<QComboBox *>(config->name);
                        const auto text = cbox ? cbox->currentData().toString() : dc.findChild<QLineEdit *>(config->name)->text();
                        if (selected != text) {
                            config_set_string(device_context.name, config->name, text.toUtf8().constData());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_STRHEX:
                    {
                        const auto *lineEdit = dc.findChild<QLineEdit *>(config->name);
                        // Store the hex value in uppercase; displayText() skips the mask's
                        // unfilled placeholders, so a partly typed value is not padded out.
                        auto hexText     = lineEdit->displayText().toUpper();
                        int  hex_changed = 0;
                        hex_changed |= strcasecmp(config_get_string(device_context.name, config->name,
                                                                    const_cast<char *>(config->default_string)),
                                                  hexText.toUtf8().constData());
                        if (hex_changed) {
                            config_set_string(device_context.name, config->name, hexText.toUtf8().constData());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_HEX16:
                    {
                        auto *cbox = dc.findChild<QComboBox *>(config->name);
                        if (value != cbox->currentData().toInt()) {
                            config_set_hex16(device_context.name, const_cast<char *>(config->name), cbox->currentData().toInt());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_HEX20:
                    {
                        auto *cbox = dc.findChild<QComboBox *>(config->name);
                        if (value != cbox->currentData().toInt()) {
                            config_set_hex20(device_context.name, const_cast<char *>(config->name), cbox->currentData().toInt());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_FNAME:
                case CONFIG_DIRNAME:
                    {
                        auto *fbox     = dc.findChild<FileField *>(config->name);
                        auto  fileName = fbox->fileName().toUtf8();
                        if (strcmp(selected.toUtf8().data(), fileName.data())) {
                            config_set_string(device_context.name, const_cast<char *>(config->name), fileName.data());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_SPINNER:
                    {
                        auto *spinBox = dc.findChild<QSpinBox *>(config->name);
                        if (value != spinBox->value()) {
                            config_set_int(device_context.name, const_cast<char *>(config->name), spinBox->value());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_KEYCARD:
                    {
                        const auto *lineEdit = dc.findChild<QLineEdit *>(config->name);
                        // Store in uppercase: the card rejects lowercase hex when it validates
                        // its serial number. displayText() drops the mask's unfilled positions,
                        // so a partly typed value is not padded out.
                        auto keyText     = lineEdit->displayText().toUpper();
                        int  key_changed = 0;
                        key_changed |= strcasecmp(config_get_string(device_context.name, config->name,
                                                                    const_cast<char *>(config->default_string)),
                                                  keyText.toUtf8().constData());
                        if (key_changed) {
                            config_set_string(device_context.name, config->name, keyText.toUtf8().constData());
                            has_changed |= 1;
                        }
                        break;
                    }
                case CONFIG_MAC:
                    {
                        const auto *lineEdit = dc.findChild<QLineEdit *>(config->name);
                        // Store the mac address as lowercase
                        auto macText     = lineEdit->displayText().toLower();
                        int  mac_changed = 0;
                        if (config_get_mac(device_context.name, config->name,
                                           config->default_int) & 0xFF000000)
                            mac_changed |= 1;
                        else
                            mac_changed |= strcasecmp(config_get_string(device_context.name, config->name,
                                                                        const_cast<char *>(config->default_string)),
                                                                        macText.toUtf8().constData());
                        if (mac_changed) {
                            config_set_string(device_context.name, config->name, macText.toUtf8().constData());
                            has_changed |= 1;
                        }
                        break;
                    }
            }
        }
    }

    return has_changed;
}

QString
DeviceConfig::MouseName(int mouseId, int machineId)
{
    if (mouseId == MOUSE_TYPE_INTERNAL && machineId >= 0 && machine_has_bus(machineId, MACHINE_PC98))
        return tr("NEC PC-9872 mouse");
    return DeviceName(mouse_get_device(mouseId), mouse_get_internal_name(mouseId), 0);
}

QString
DeviceConfig::DeviceName(const _device_ *device, const char *internalName, const int bus)
{
    if (QStringLiteral("none") == internalName)
        return tr("None");
    else if (QStringLiteral("internal") == internalName)
        return tr("Internal device");
    else if (device == nullptr)
        return "";
    else {
        if (internalName == nullptr)
            internalName = device->internal_name;

        char        temp[512];
        const char *tempbus;
        if (bus == 1) {
            device_get_name(device, -1, temp);
            tempbus = device_get_bus_name(device);
            if (tempbus != nullptr)
                return QString("[%1] %2").arg(tr(tempbus), tr((const char *) temp));
            else
                return tr((const char *) temp);
        } else {
            device_get_name(device, bus, temp);
            const char *m = device_get_machine(device);
            if (m == NULL)
                return tr((const char *) temp).remove(" (On-Board)", Qt::CaseInsensitive).remove(" On-Board", Qt::CaseInsensitive);
            else
                return tr((const char *) temp).remove(" (On-Board)", Qt::CaseInsensitive).remove(" On-Board", Qt::CaseInsensitive).remove(QString(" (%1)").arg(m), Qt::CaseInsensitive);
        }
    }
}

void
DeviceConfig::on_comboIndexChanged(int)
{
    if ((cbox_bios == nullptr) || (cfg_bios == nullptr) || ((cbox_bios->currentIndex() < 0) && (cfg_bios->depends_on == nullptr)))
        return;

    const bool has_bios = (cbox_bios->currentIndex() >= 0) && !depends->isLeftOut(cfg_bios);
    const int  bios_idx = cbox_bios->currentData().toInt();

    /* Others only hear of the lists when they are complete. */
    QComboBox *const lists[] = { cbox_memory, cbox_memory_2, cbox_in530_bootlogo };
    QVariant         before[3];
    for (int i = 0; i < 3; i++) {
        if (lists[i] != nullptr) {
            before[i] = lists[i]->currentData();
            lists[i]->blockSignals(true);
        }
    }

    if ((cbox_memory != nullptr) && (cbox_bios != nullptr) &&
        (cfg_memory != nullptr)  && (cfg_bios != nullptr)) {
        int      mem        = cbox_memory->currentData().toInt();
        char *   bios_name  = const_cast<char *>(cfg_bios->bios[bios_idx].internal_name);
        uint64_t bios_flags = has_bios ? device_get_bios_flags(cfg_dev, bios_name) : 0;
        uint16_t min_mem    = 0;
        uint16_t max_mem    = 65535;
        int      rows       = 0;

        if (bios_flags & BIOS_LIMIT_MIN_MEMORY)
            min_mem = (bios_flags & 0xff);

        if (bios_flags & BIOS_LIMIT_MAX_MEMORY)
            max_mem = ((bios_flags >> 8) & 0xff);

        if (bios_flags & BIOS_FIXED_MEMORY)
            min_mem = max_mem = cfg_memory->default_int;

        mem = MAX(mem, min_mem);    /* No less than minimum memory. */
        mem = MIN(mem, max_mem);    /* No more than maximum memory. */

        auto *model        = cbox_memory->model();
        int   removeRows   = model->rowCount();
        int   currentIndex = -1;

        cbox_memory->setCurrentIndex(-1);

        for (auto *sel = cfg_memory->selection; (sel != nullptr) && (sel->description != nullptr) &&
                                                (strlen(sel->description) > 0); ++sel) {
            if ((sel->value >= min_mem) && (sel->value <= max_mem)) {
                int row = Models::AddEntry(model, tr(sel->description), sel->value);

                if (sel->value == mem)
                    currentIndex = row - removeRows;

                rows++;
            }
        }

        model->removeRows(0, removeRows);

        cbox_memory->setCurrentIndex(currentIndex);

        if (rows >= 2)
            cbox_memory->setEnabled(true);
        else
            cbox_memory->setEnabled(false);
    }

    if ((cbox_memory_2 != nullptr) && (cbox_bios != nullptr) &&
        (cfg_memory_2 != nullptr)  && (cfg_bios != nullptr)) {
        int      mem        = cbox_memory_2->currentData().toInt();
        char *   bios_name  = const_cast<char *>(cfg_bios->bios[bios_idx].internal_name);
        uint64_t bios_flags = has_bios ? device_get_bios_flags(cfg_dev, bios_name) : 0;
        uint16_t min_mem    = 0;
        uint16_t max_mem    = 65535;
        int      rows       = 0;

        if (bios_flags & BIOS_LIMIT_MIN_MEMORY_2)
            min_mem = ((bios_flags >> 16) & 0xff);

        if (bios_flags & BIOS_LIMIT_MAX_MEMORY_2)
            max_mem = ((bios_flags >> 24) & 0xff);

        mem = MAX(mem, min_mem);    /* No less than minimum memory. */
        mem = MIN(mem, max_mem);    /* No more than maximum memory. */

        auto *model        = cbox_memory_2->model();
        int   removeRows   = model->rowCount();
        int   currentIndex = -1;

        cbox_memory_2->setCurrentIndex(-1);

        for (auto *sel = cfg_memory_2->selection; (sel != nullptr) && (sel->description != nullptr) &&
                                                (strlen(sel->description) > 0); ++sel) {
            if ((sel->value >= min_mem) && (sel->value <= max_mem)) {
                int row = Models::AddEntry(model, tr(sel->description), sel->value);

                if (sel->value == mem)
                    currentIndex = row - removeRows;

                rows++;
            }
        }

        model->removeRows(0, removeRows);

        cbox_memory_2->setCurrentIndex(currentIndex);

        if (rows >= 2)
            cbox_memory_2->setEnabled(true);
        else
            cbox_memory_2->setEnabled(false);
    }

    if ((cbox_in530_bootlogo != nullptr) && (cbox_bios != nullptr) &&
        (cfg_in530_bootlogo != nullptr) && (cfg_bios != nullptr) &&
        (cfg_dev != nullptr) && !strcmp(cfg_dev->internal_name, "in530") &&
        (cbox_bios->currentIndex() >= 0)) {
        const int   bios_idx  = cbox_bios->currentData().toInt();
        const char *bios_name = cfg_bios->bios[bios_idx].internal_name;
        const int   selector  = (cbox_in530_bootlogo->currentIndex() >= 0)
                                   ? cbox_in530_bootlogo->currentData().toInt()
                                   : cfg_in530_bootlogo->default_int;

        cbox_in530_bootlogo->clear();

        auto add_logo = [](const char *description, int value) {
            Models::AddEntry(cbox_in530_bootlogo->model(), tr(description), value);
        };

        add_logo("Disabled", 4);

        if (!strcmp(bios_name, "in530_pb_111j")) {
            add_logo("Packard Bell", 1);
            add_logo("NEC",          2);
            add_logo("PowerMate",    3);
        } else if (!strcmp(bios_name, "in530_pb_129")) {
            add_logo("Packard Bell", 1);
            add_logo("Japaq",        2);
            add_logo("PowerMate",    3);
        } else  {
			/* Only one logo */
            add_logo("Enabled", 1);
        }

        int current_index = cbox_in530_bootlogo->findData(selector);
        if (current_index < 0)
            current_index = cbox_in530_bootlogo->findData(cfg_in530_bootlogo->default_int);
        cbox_in530_bootlogo->setCurrentIndex(current_index);
    }

    for (auto *list : lists) {
        if (list != nullptr)
            list->blockSignals(false);
    }
    for (int i = 0; i < 3; i++) {
        if ((lists[i] != nullptr) && (lists[i]->currentData() != before[i]))
            emit lists[i]->currentIndexChanged(lists[i]->currentIndex());
    }
}
