/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          86Box VM manager system module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include <QString>
#include <QDirIterator>
#include <QDebug>
#include <QMetaEnum>
#include <QTimer>
#include <QSettings>
#include <QApplication>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QtNetwork>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QWindow>
#include "qt_util.hpp"
#include "qt_vmmanager_system.hpp"
#include "qt_vmmanager_storage.hpp"
// #include "qt_vmmanager_details_section.hpp"
#include "qt_vmmanager_detailsection.hpp"

#ifdef Q_OS_WINDOWS
#    include <windows.h>
#endif

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/video.h>
#include <86box/vid_pc98_wab.h>
#include <86box/vid_capture.h>
// #include <86box/vid_xga_device.h>
#include <86box/machine.h>
#include <86box/plat.h>
#include <86box/sound.h>
#include <cpu_table.h>
#include <86box/thread.h> // required for network.h
#include <86box/timer.h>  // required for network.h and fdd.h
#include <86box/cdrom.h>
#include <86box/cdrom_interface.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h> // required for rdisk.h and mo.h
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/fdd.h>
#include <86box/fdc_ext.h>
#include <86box/hdc.h>
#include <86box/hdd.h>
#include <86box/gameport.h>
#include <86box/isartc.h>
#include <86box/isamem.h>
#include <86box/isarom.h>
#include <86box/pcmcia.h>
#include <86box/lpt.h>
#include <86box/midi.h>
#include <86box/network.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/char.h>
}

using namespace VMManager;

VMManagerSystem::VMManagerSystem(const QString &sysconfig_file)
{

    // The 86Box configuration file
    config_file = QFileInfo(sysconfig_file);
    // The default name of the system. This is the name of the directory
    // that contains the 86box configuration file
    config_name = config_file.dir().dirName();
    // The full path of the directory that contains the 86box configuration file
    config_dir = shortened_dir = config_file.dir().absolutePath();
    process_status             = ProcessStatus::Stopped;
    // In the configuration file the UUID is used as a unique value
    uuid = util::generateUuid(sysconfig_file);
    // That unique value is used to map the information to each individual system.
    config_settings = new VMManagerConfig(VMManagerConfig::ConfigType::System, uuid);

    // On non-windows platforms, shortened_dir will replace the home directory path with ~
    // and be used as the tool tip in the list view
#if not defined(Q_OS_WINDOWS)
    if (config_dir.startsWith(QDir::homePath())) {
        shortened_dir.replace(QDir::homePath(), "~");
    }
#endif
    loadSettings();
    setupPaths();
    // Paths must be setup before vars!
    setupVars();

    serverIsRunning = false;
    settingsOnly    = false;
    window_obscured = false;

    find86BoxBinary();
    platform = QApplication::platformName();
    process  = new QProcess(this);
    process->setInputChannelMode(QProcess::ForwardedInputChannel);
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    connect(process, &QProcess::stateChanged, this, &VMManagerSystem::processStatusChanged);

    // Server type for this instance (Standard should always be used instead of Legacy)
    socket_server_type = VMManagerServerSocket::ServerType::Standard;
    socket_server      = new VMManagerServerSocket(config_file, socket_server_type);

    // NOTE: When unique names or UUIDs are written to the individual VM config file, use that
    // here instead of the auto-generated unique_name
    // Save settings once everything is initialized
    saveSettings();
}

VMManagerSystem::~VMManagerSystem()
{
    // A guest may outlive the manager. Destroying a live QProcess kills it.
    if (process->state() != QProcess::NotRunning) {
        process->setParent(nullptr);
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), process, &QObject::deleteLater);
    }
    delete config_settings;
    delete socket_server;
}

QVector<VMManagerSystem *>
VMManagerSystem::scanForConfigs(QWidget *parent, const QString &searchPath)
{
    Q_UNUSED(parent);
    QElapsedTimer scanTimer;
    scanTimer.start();
    QVector<VMManagerSystem *> system_configs;

    const auto        config_file_name = QString(CONFIG_FILE);
    const QStringList filters          = { config_file_name };
    QStringList       matches;
    QString           search_directory;

    search_directory = searchPath.isEmpty() ? vmm_path : searchPath;

    if (!QDir(search_directory).exists()) {
        // qWarning() << "Path" << search_directory << "does not exist. Cannot continue";
        QDir(search_directory).mkpath(".");
        // return {};
    }

    QDirIterator dir_iterator(search_directory, filters, QDir::Files, QDirIterator::Subdirectories);

    qInfo("Searching %s for %s", qPrintable(search_directory), qPrintable(config_file_name));

    QElapsedTimer timer;
    timer.start();
    while (dir_iterator.hasNext()) {
        QString filename = dir_iterator.next();
        QString root_cfg;
        if ((search_directory[search_directory.size() - 1] == '/') || (search_directory[search_directory.size() - 1] == '\\'))
            root_cfg = QString("%1%2").arg(search_directory, config_file_name);
        else
            root_cfg = QString("%1/%2").arg(search_directory, config_file_name);
        if (filename.compare(root_cfg, Qt::CaseInsensitive) != 0)
            matches.append(filename);
    }

    const auto scanElapsed = timer.elapsed();
    qDebug().noquote().nospace() << "Found " << matches.size() << " configs in " << search_directory << ". Scan took " << scanElapsed << " ms";

    timer.restart();
    // foreach (QFileInfo hit, matches) {
    //     system_configs.append(new VMManagerSystem(hit));
    // }

    for (const auto &filename : matches)
        system_configs.append(new VMManagerSystem(filename));

    if (matches.size()) {
        auto elapsed = timer.elapsed();
        qDebug() << "Load loop took" << elapsed << "ms for" << matches.size() << "loads";
        qDebug() << "Overall scan time was" << scanTimer.elapsed() << "ms, average" << elapsed / matches.size() << "ms / load";
    }
    return system_configs;
}


// Case-folded canonical path for deduplication (Windows paths are case-insensitive)
static QString normalizedConfigKey(const QString &path)
{
    const QFileInfo fi(path);
    QString key = fi.canonicalFilePath();
    if (key.isEmpty())
        key = fi.absoluteFilePath();
#ifdef Q_OS_WIN
    key = key.toLower();
#endif
    return key;
}

QVector<VMManagerSystem *>
VMManagerSystem::loadFromCache()
{
    QVector<VMManagerSystem *> cached;
    char buf[1024] = {};
    plat_get_global_config_dir(buf, sizeof(buf));
    const auto vmmIni = QDir(QString::fromUtf8(buf)).filePath("vmm.ini");
    if (!QFile::exists(vmmIni))
        return cached;

    QSettings settings(vmmIni, QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    settings.setIniCodec("UTF-8");
#endif
    const auto groups = settings.childGroups();
    for (const auto &uuid : groups) {
        if (uuid.isEmpty() || uuid == "General")
            continue;
        settings.beginGroup(uuid);
        const auto cfgPath = settings.value("config_file").toString();
        settings.endGroup();
        if (cfgPath.isEmpty())
            continue;
        const QFileInfo fi(cfgPath);
        if (!fi.exists() || !fi.isFile())
            continue;
        // Skip the root config if it somehow got stored
        if (fi.fileName().compare(QString(CONFIG_FILE), Qt::CaseInsensitive) != 0)
            continue;
        auto *sys = new VMManagerSystem(cfgPath);
        if (sys->isValid())
            cached.append(sys);
        else
            delete sys;
    }
    qDebug() << "Loaded" << cached.size() << "VMs from vmm.ini cache";
    return cached;
}

QStringList
VMManagerSystem::cachedConfigPaths()
{
    QStringList paths;
    char buf[1024] = {};
    plat_get_global_config_dir(buf, sizeof(buf));
    const auto vmmIni = QDir(QString::fromUtf8(buf)).filePath("vmm.ini");
    if (!QFile::exists(vmmIni))
        return paths;

    QSettings settings(vmmIni, QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    settings.setIniCodec("UTF-8");
#endif
    const auto groups = settings.childGroups();
    for (const auto &uuid : groups) {
        if (uuid.isEmpty() || uuid == "General")
            continue;
        settings.beginGroup(uuid);
        const auto cfgPath = settings.value("config_file").toString();
        settings.endGroup();
        if (cfgPath.isEmpty())
            continue;
        const QFileInfo fi(cfgPath);
        if (!fi.exists() || !fi.isFile())
            continue;
        if (fi.fileName().compare(QString(CONFIG_FILE), Qt::CaseInsensitive) != 0)
            continue;
        // The section key must be the UUID derived from the config path
        // (the same value stored in 86box.cfg). Anything else is a stale duplicate.
        const QString expected = util::generateUuid(cfgPath);
        if (uuid.compare(expected, Qt::CaseInsensitive) != 0)
            continue;
        const QString key = normalizedConfigKey(cfgPath);
        if (key.isEmpty())
            continue;
        bool already = false;
        for (const auto &existing : paths) {
            if (normalizedConfigKey(existing) == key) {
                already = true;
                break;
            }
        }
        if (!already)
            paths.append(cfgPath);
    }
    return paths;
}

QString
VMManagerSystem::generateTemporaryFilename()
{
    QTemporaryFile tempFile;
    // File will be closed once the QTemporaryFile object goes out of scope
    tempFile.setAutoRemove(true);
    if (tempFile.open() == false)
        qDebug() << "Error opening temporary file";
    return tempFile.fileName();
}

QFileInfoList
VMManagerSystem::getScreenshots()
{

    // Don't bother unless the directory exists
    if (!screenshot_directory.exists()) {
        return {};
    }

    auto screen_scan_dir  = QDir(screenshot_directory.path(), "Monitor_1*", QDir::SortFlag::LocaleAware | QDir::SortFlag::IgnoreCase, QDir::Files);
    auto screenshot_files = screen_scan_dir.entryInfoList();
    return screenshot_files;
}

void
VMManagerSystem::loadSettings()
{
    // First, load the information from the 86box.cfg
    QSettings settings(config_file.filePath(), QSettings::IniFormat);
    if (settings.status() != QSettings::NoError)
        qWarning() << "Error loading" << config_file.path() << " status:" << settings.status();

    // qInfo() << "Loaded "<< config_file.filePath() << "status:" << settings.status();

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    settings.setIniCodec("UTF-8");
#endif
    // Clear out the config hash in case the config is reloaded
    for (const auto &outer_key : config_hash.keys()) {
        config_hash[outer_key].clear();
    }

    // General
    for (const auto &key_name : settings.childKeys()) {
        config_hash["General"][key_name] = settings.value(key_name).toString();
    }

    for (auto &group_name : settings.childGroups()) {
        settings.beginGroup(group_name);
        for (const auto &key_name : settings.allKeys()) {
            QString setting_value;
            // QSettings will interpret lines with commas as QStringList.
            // Check for it and join them back to a string.
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            if (settings.value(key_name).typeId() == QMetaType::QStringList)
#else
            if (settings.value(key_name).type() == QVariant::StringList)
#endif
                setting_value = settings.value(key_name).toStringList().join(", ");
            else
                setting_value = settings.value(key_name).toString();

            config_hash[group_name][key_name] = setting_value;
        }
        settings.endGroup();
    }

    // Next, load the information from the vmm config for this system
    // Display name
    auto loadedDisplayName = config_settings->getStringValue("display_name");
    if (!loadedDisplayName.isEmpty())
        displayName = loadedDisplayName;
    else
        displayName = config_name;

    group = config_settings->getStringValue("group");
    pinned = config_settings->getStringValue("pinned") == "1";
    favourite = config_settings->getStringValue("favourite") == "1";

    // Notes
    auto loadedNotes = config_settings->getStringValue("notes");
    if (!loadedNotes.isEmpty())
        notes = loadedNotes;

    // Timestamp
    auto loadedTimestamp = config_settings->getStringValue("timestamp");
    if (!loadedTimestamp.isEmpty()) {
        // Make sure it is valid
        if (auto newTimestamp = QDateTime::fromString(loadedTimestamp, Qt::ISODate); newTimestamp.isValid())
            lastUsedTimestamp = newTimestamp;
    }
    // Icon
    auto loadedIcon = config_settings->getStringValue("icon");
    if (!loadedIcon.isEmpty())
        icon = loadedIcon;
}
void
VMManagerSystem::saveSettings()
{
    if (!isValid())
        return;

    config_settings->setStringValue("system_name", config_name);
    config_settings->setStringValue("config_file", config_file.canonicalFilePath());
    config_settings->setStringValue("config_dir", config_file.canonicalPath());
    if (displayName != config_name)
        config_settings->setStringValue("display_name", displayName);
    else
        config_settings->remove("display_name");

    config_settings->setStringValue("notes", notes);
    if (lastUsedTimestamp.isValid())
        config_settings->setStringValue("timestamp", lastUsedTimestamp.toString(Qt::ISODate));

    config_settings->setStringValue("icon", icon);

    // Drop any other vmm.ini section that points at this config under a
    // different UUID (stale duplicates from older path casings).
    // Operate on a separate QSettings so we do not disturb the current group.
    const QString mine = normalizedConfigKey(config_file.absoluteFilePath());
    if (!mine.isEmpty()) {
        QSettings cleanup(config_settings->settings->fileName(), QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        cleanup.setIniCodec("UTF-8");
#endif
        const auto groups = cleanup.childGroups();
        for (const auto &other : groups) {
            if (other.isEmpty() || other == "General" || other.compare(uuid, Qt::CaseInsensitive) == 0)
                continue;
            cleanup.beginGroup(other);
            const QString otherPath = cleanup.value("config_file").toString();
            cleanup.endGroup();
            if (otherPath.isEmpty())
                continue;
            if (normalizedConfigKey(otherPath) == mine)
                cleanup.remove(other);
        }
        cleanup.sync();
    }

    generateSearchTerms();
}
void
VMManagerSystem::generateSearchTerms()
{
    searchTerms.clear();
    for (const auto &value : display_table.values())
        if (value.contains(";"))
            searchTerms.append(value.split(';'));
        else
            searchTerms.append(value);
    searchTerms.append(displayName);
    searchTerms.append(config_name);
    QRegularExpression whitespaceRegex("\\s+");
    searchTerms.append(notes.split(whitespaceRegex));
}
void
VMManagerSystem::updateTimestamp()
{
    lastUsedTimestamp = QDateTime::currentDateTimeUtc();
    saveSettings();
    emit itemDataChanged();
}

QString
VMManagerSystem::getAll(const QString &category) const
{
    auto value = config_hash[category].keys().join(", ");
    return value;
}

QHash<QString, QHash<QString, QString>>
VMManagerSystem::getConfigHash() const
{
    return config_hash;
}

void
VMManagerSystem::setDisplayName(const QString &newDisplayName)
{
    // If blank, reset to the default
    if (newDisplayName.isEmpty())
        displayName = config_name;
    else
        displayName = newDisplayName;

    saveSettings();
}
void
VMManagerSystem::setNotes(const QString &newNotes)
{
    notes = newNotes;
    saveSettings();
}
bool
VMManagerSystem::isValid() const
{
    return config_file.exists() && config_file.isFile() && config_file.size() != 0;
}

bool
VMManagerSystem::isProcessRunning() const
{
    return process->processId() != 0;
}

qint64
VMManagerSystem::processId() const
{
    return process->processId();
}

bool
VMManagerSystem::isSettingsOnly() const
{
    return settingsOnly;
}

QHash<QString, QString>
VMManagerSystem::getCategory(const QString &category) const
{
    return config_hash[category];
}

void
VMManagerSystem::find86BoxBinary()
{
    // We'll use our own self to launch the VMs
    main_binary = QFileInfo(QCoreApplication::applicationFilePath());
}

bool
VMManagerSystem::has86BoxBinary()
{
    return main_binary.exists();
}

void
VMManagerSystem::setOrganisation(const QString &folder, bool star, bool pin)
{
    group = folder;
    favourite = star;
    pinned = pin;
    config_settings->setStringValue("group", group);
    config_settings->setStringValue("pinned", pinned ? "1" : "");
    config_settings->setStringValue("favourite", favourite ? "1" : "");
    config_settings->sync();
    emit itemDataChanged();
}

void
VMManagerSystem::requestPreview()
{
    if (isProcessRunning() && !settingsOnly && socket_server->socket &&
        socket_server->socket->state() == QLocalSocket::ConnectedState &&
        !socket_server->socket->bytesToWrite())
        socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::RequestPreview);
}

void
VMManagerSystem::activateMachine()
{
    if (isProcessRunning() && !settingsOnly) {
        launch86Box(false);
        socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ActivateWindow);
    }
}

void
VMManagerSystem::openProperty(VMManager::Display::Name field, int row)
{
    if (!isValid() || (isProcessRunning() && (settingsOnly || window_obscured)))
        return;
    const auto names = QMetaEnum::fromType<VMManager::Display::Name>();
    const auto rows = propertyRows.constFind(field);
    if (rows != propertyRows.cend())
        row = rows->value(row, row);
    launch(true, QString::fromLatin1(names.valueToKey(int(field))), row);
}

void
VMManagerSystem::launch86Box(bool settings)
{
    launch(settings, {}, 0);
}

void
VMManagerSystem::launch(bool settings, const QString &target, int row)
{
    if (!has86BoxBinary()) {
        qWarning("No binary found! returning");
        return;
    }

    // start the server first to get the socket name
    if (!serverIsRunning) {
        if (!startServer()) {
            // FIXME: Better error handling
            qInfo("Failed to start VM Manager server");
            return;
        }
    }
    // If the system is already running, bring it to front or instruct it to show settings
    if (process->processId() != 0) {
#ifdef Q_OS_WINDOWS
        if (this->id) {
            SetForegroundWindow((HWND) this->id);
        }
#endif
        if (settings)
            socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ShowSettings,
                                             {{"target", target}, {"row", row}});
        return;
    }

    // Otherwise, launch the system
    setProcessEnvVars();
    if (settings && !target.isEmpty()) {
        auto env = process->processEnvironment();
        env.insert("VMM_86BOX_PROPERTY", target);
        env.insert("VMM_86BOX_ROW", QString::number(row));
        process->setProcessEnvironment(env);
    }
    window_obscured     = settings;
    settingsOnly        = settings;
    QString     program = main_binary.filePath();
    QStringList args;
    args << "--vmpath" << config_dir;
    args << "--vmname" << displayName;
    if (settings)
        args << "--settings";
    if (rom_path[0] != '\0')
        args << "--rompath" << QString(rom_path);
    if (asset_path[0] != '\0')
        args << "--assetpath" << QString(asset_path);
    if (global_cfg_overridden)
        args << "--global" << QString(global_cfg_path);
    if (!hook_enabled)
        args << "--nohook";
    if (start_in_fullscreen)
        args << "--fullscreen";
    if (start_fast_forward)
        args << "--fast-forward";
    if (start_paused)
        args << "--paused";
    if (!confirm_exit_cmdl)
        args << "--noconfirm";
#ifdef Q_OS_WINDOWS
    if (force_debug)
        args << "--debug";
#endif
    process->setProgram(program);
    process->setArguments(args);
    qDebug() << Q_FUNC_INFO << " Full Command:" << process->program() << " " << process->arguments();
    process->start();
    if (!settings)
        updateTimestamp();

    disconnect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), nullptr, nullptr);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [=](const int exitCode, const QProcess::ExitStatus exitStatus) {
                if (exitCode != 0 || exitStatus != QProcess::NormalExit) {
                    qInfo().nospace().noquote() << "Abnormal program termination while launching system: exit code " << exitCode << ", exit status " << exitStatus;
                    QMessageBox::critical(this, tr("Virtual machine crash"),
                                          tr("The virtual machine \"%1\"'s process has unexpectedly terminated with exit code %2.").arg(displayName, QString("%1 (0x%2)").arg(QString::number(exitCode), QString::number(static_cast<uint>(exitCode), 16))));
                    return;
                }

                configurationChangeReceived();
            });
}

void
VMManagerSystem::startButtonPressed()
{
    launch86Box(false);
}

void
VMManagerSystem::launchSettings()
{
    launch86Box(true);
}

void
VMManagerSystem::setupPaths()
{
    // application_temp_directory.setPath(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
    // standard_temp_directory.setPath(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
    // QString temp_subdir = QApplication::applicationName();
    // if (!application_temp_directory.exists(temp_subdir)) {
    //     // FIXME: error checking
    //     application_temp_directory.mkdir(temp_subdir);
    // }
    // // QT always replaces `/` with native separators, so it is safe to use here for all platforms
    // application_temp_directory.setPath(application_temp_directory.path() + "/" + temp_subdir);
    // app_data_directory.setPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    // // TODO: come back here and update with the new plat_get_global_*
    // if (!app_data_directory.exists()) {
    //     // FIXME: Error checking
    //     app_data_directory.mkpath(app_data_directory.path());
    // }
    screenshot_directory.setPath(config_dir + "/" + "screenshots");
}

void
VMManagerSystem::setupVars()
{
    unique_name = QCryptographicHash::hash(config_file.path().toUtf8().constData(), QCryptographicHash::Algorithm::Sha256).toHex().right(9);
    // Display rows can skip empty devices and configuration keys are unordered.
    // Record the actual instance alongside each displayed line.
    using Field = VMManager::Display::Name;
    propertyRows.clear();
    // Set up the display vars
    // This will likely get moved out to its own class
    // This will likely get moved out to its own class
    auto machine_config      = getCategory("Machine");
    auto video_config        = getCategory("Video");
    auto disk_config         = getCategory("Hard disks");
    auto audio_config        = getCategory("Sound");
    auto network_config      = getCategory("Network");
    auto input_config        = getCategory("Input devices");
    auto floppy_cdrom_config = getCategory("Floppy and CD-ROM drives");
    auto removable_config    = getCategory("Other removable devices");
    auto storage_config      = getCategory("Storage controllers");
    auto ports_config        = getCategory("Ports (COM & LPT)");
    auto other_config        = getCategory("Other peripherals");
    auto pcmcia_config       = getCategory("PCMCIA");
    // auto general_config = getCategory("General");
    // auto config_uuid = QString("Not set");
    // if(!general_config["uuid"].isEmpty()) {
    //     config_uuid = general_config["uuid"];
    //     qDebug() << "btw config dir:" << config_dir;
    // }
    // qDebug() << "Generated UUID:" << uuid;
    // qDebug() << "Config file UUID:" << config_uuid;
    auto machine_name    = QString();
    int  i               = 0;
    int  ram_granularity = 0;
    int  ci              = machine_get_machine_from_internal_name(machine_config["machine"].toUtf8());
    // Machine
    if (ci != -1 && machine_available(ci)) {
        machine_name    = machines[ci].name;
        ram_granularity = machines[ci].ram.step;
    }
    display_table[VMManager::Display::Name::Machine] = machine_name;

    // CPU: Combine name with speed and FPU
    QString cpu_name = "Unknown";
    while (cpu_families[i].package != 0) {
        if (cpu_families[i].internal_name == machine_config["cpu_family"]) {
            int j    = 0;
            cpu_name = QString("%1 %2").arg(cpu_families[i].manufacturer, cpu_families[i].name);
            while (cpu_families[i].cpus[j].cpu_type != 0) {
                if (cpu_families[i].cpus[j].rspeed == machine_config["cpu_speed"].toUInt()) {
                    auto cpu_speed = QString(cpu_families[i].cpus[j].name).split("/").at(0).split(" (").at(0);
                    cpu_name.append(QCoreApplication::translate("", "%1 MHz").arg(cpu_speed).prepend(" / "));
                    if (machine_config.contains("fpu_type") && (machine_config["fpu_type"] != QString("none")) && (machine_config["fpu_type"] != QString("internal"))) {
                        int k = 0;
                        while (cpu_families[i].cpus[j].fpus[k].internal_name != nullptr) {
                            if (QString(cpu_families[i].cpus[j].fpus[k].internal_name) == machine_config["fpu_type"]) {
                                cpu_name.append(QCoreApplication::translate("", "%1 FPU").arg(cpu_families[i].cpus[j].fpus[k].name).prepend(", "));
                                break;
                            }
                            k++;
                        }
                    }
                    break;
                }
                j++;
            }
            break;
        }
        i++;
    }
    //    int speed_display = machine_config["cpu_speed"].toInt() / 1000000;
    //    cpu_name.append(QString::number(speed_display).prepend(" / "));
    //    cpu_name.append(QCoreApplication::translate("", "MHz").prepend(' '));
    display_table[VMManager::Display::Name::CPU] = cpu_name;

    // Memory
    int     divisor      = (ram_granularity < 1024) ? 1 : 1024;
    QString display_unit = (divisor == 1) ? "KB" : "MB";
    auto    mem_display  = QString::number(machine_config["mem_size"].toInt() / divisor);
    mem_display.append(QCoreApplication::translate("", display_unit.toUtf8().constData()).prepend(' '));
    display_table[VMManager::Display::Name::Memory] = mem_display;

    // Video card
    const device_t *video_dev = video_get_video_from_old_internal_name(video_config["gfxcard"].toUtf8().data()); // Check for migrations first
    const char *video_internal_name;
    int         video_int;
    if (video_dev == nullptr) {
        video_int           = video_get_video_from_internal_name(video_config["gfxcard"].toUtf8().data()); 
        video_dev           = video_card_getdevice(video_int);
        video_internal_name = video_get_internal_name(video_int);
    } else {
        video_internal_name = video_dev->internal_name;
        video_int           = video_get_video_from_internal_name((char *) video_internal_name);
    }

    display_table[VMManager::Display::Name::Video] = DeviceConfig::DeviceName(video_dev, video_internal_name, 1);
    propertyRows[Field::Video].append(0);

    if ((ci != -1) && (video_int == VID_INTERNAL)) {
        auto internal_device = machine_get_vid_device(ci);
        if (internal_device && device_available(internal_device))
            display_table[VMManager::Display::Name::Video].append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
    }

    for (int slot = 1; slot < GFXCARD_MAX; slot++) {
        QByteArray name = video_config.value(QStringLiteral("gfxcard_%1").arg(slot + 1)).toUtf8();
        if (name.isEmpty() || name == "none")
            continue;

        const device_t *device = video_get_video_from_old_internal_name(name.data());
        if (!device)
            device = video_card_getdevice(video_get_video_from_internal_name(name.data()));
        display_table[VMManager::Display::Name::Video].append(
            DeviceConfig::DeviceName(device, device->internal_name, 1).prepend(VMManagerDetailSection::sectionSeparator));
        propertyRows[Field::Video].append(slot);
    }

    // Add-on video that's not Voodoo
    if (video_config.contains("8514a") && (video_config["8514a"].toInt() != 0)) {
        display_table[VMManager::Display::Name::Video].append(tr("IBM 8514/A Graphics").prepend(VMManagerDetailSection::sectionSeparator));
        propertyRows[Field::Video].append(4);
    }
    if (video_config.contains("xga") && (video_config["xga"].toInt() != 0)) {
        display_table[VMManager::Display::Name::Video].append(tr("XGA Graphics").prepend(VMManagerDetailSection::sectionSeparator));
        propertyRows[Field::Video].append(5);
    }
    if (video_config.contains("da2") && (video_config["da2"].toInt() != 0)) {
        display_table[VMManager::Display::Name::Video].append(tr("IBM PS/55 Display Adapter Graphics").prepend(VMManagerDetailSection::sectionSeparator));
        propertyRows[Field::Video].append(6);
    }
    if (video_config.contains("powervr") && (video_config["powervr"].toInt() != 0)) {
        display_table[VMManager::Display::Name::Video].append(tr("PowerVR PCX1/PCX2 Graphics").prepend(VMManagerDetailSection::sectionSeparator));
        propertyRows[Field::Video].append(7);
    }

    // PC-98 WAB
    if (video_config.contains("pc98_wab") && (video_config["pc98_wab"].toInt() != 0)) {
        char temp[512];
        device_get_name(&pc98_wab_device, 0, temp);
        const auto wab_config = getCategory(QString(temp));
        const auto *model = pc98_wab_get_model(wab_config["model"].toUtf8().constData());
        display_table[VMManager::Display::Name::Video].append(tr(model->description).prepend(VMManagerDetailSection::sectionSeparator));
        propertyRows[Field::Video].append(-1);
    }

    // Video capture
    if (other_config.contains("capture_card") && (!other_config["capture_card"].isEmpty())) {
        int             capture_card_int           = capture_card_get_from_internal_name(other_config["capture_card"].toUtf8().data());
        const device_t *capture_card_dev           = capture_card_get_device(capture_card_int);
        const char     *capture_card_internal_name = capture_card_get_internal_name(capture_card_int);

        display_table[VMManager::Display::Name::VideoCapture] = DeviceConfig::DeviceName(capture_card_dev, capture_card_internal_name, 1);
    }

    // Voodoo
    QString voodoo_name = "";
    if (video_config.contains("voodoo") && (video_config["voodoo"].toInt() != 0)) {
        char temp[512];
        device_get_name(&voodoo_device, 0, temp);
        auto    voodoo_config = getCategory(QString(temp));
        QString voodoo_type   = voodoo_config["type"];
        if ((voodoo_type.isEmpty()) || (voodoo_type == "0"))
            voodoo_type = "voodoo";
        else if (voodoo_type == "1")
            voodoo_type = "obsidian_sb50";
        else if (voodoo_type == "2")
            voodoo_type = "voodoo_2";

        voodoo_name = tr(device_get_bios_name(&voodoo_device, voodoo_type.toUtf8().constData()));

        if (voodoo_config["sli"].toInt() == 1)
            voodoo_name.append(" (SLI)");
    }
    display_table[VMManager::Display::Name::Voodoo] = voodoo_name;

    // Disk slots in a saved configuration need not be consecutive.
    const auto disks = Storage::diskRows(disk_config, HDD_NUM);
    QStringList diskDevices;
    for (const auto &disk : disks) {
        unsigned sectorSize = 512;
        if (disk.bus == "SASI") {
            // The sector size is stored in the image, not in hdd_NN_parameters.
            const auto path = config_file.absoluteDir().absoluteFilePath(disk.path).toUtf8();
            if (disk.path.isEmpty() || image_is_pc98_native(path.constData())) {
                hdd_image_info_t info{};
                if (!disk.path.isEmpty() && hdd_image_probe(path.constData(), &info) == HDD_IMAGE_OK)
                    sectorSize = info.sector_size;
                else if (ci >= 0 && IS_ARCH(ci, MACHINE_PC98))
                    sectorSize = 256;
            }
        }
        const auto mib = disk.sizeMiB(sectorSize);
        const auto capacity = mib > 1000 ? QString::number(mib / 1024.0, 'f', 1) + " " + tr("GiB")
                                         : QString::number(mib) + " " + tr("MiB");
        const auto prefix = disks.size() > 1 ? tr("Disk %1:").arg(disk.slot + 1) + " " : QString();
        diskDevices.append(QString("%1%2 (%3)").arg(prefix, capacity, disk.bus));
        propertyRows[Field::Disks].append(disk.slot);
    }
    display_table[Field::Disks] = diskDevices.isEmpty() ? tr("No disks") : diskDevices.join(VMManagerDetailSection::sectionSeparator);

    // Floppy & CD-ROM
    QStringList floppyDevices;
    QStringList cdromDevices;
    // Special case: first two 5.25" 360k FDDs which don't get saved to the .cfg
    for (int i = 0; i < 2; i++) {
        if (!floppy_cdrom_config.contains(QString("fdd_0%1_type").arg(i + 1))) {
            floppyDevices.append(QString(fdd_getname(fdd_get_from_internal_name((char *) "525_2dd"))));
            propertyRows[Field::Floppy].append(i);
        }
    }

    static auto floppy_match = QRegularExpression("fdd_\\d\\d_type", QRegularExpression::CaseInsensitiveOption);
    static auto cdrom_match  = QRegularExpression("cdrom_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : floppy_cdrom_config.keys()) {
        if (key.contains(floppy_match)) {
            // auto device_number = key.split("_").at(1);
            auto floppy_internal_name = QString(floppy_cdrom_config[key]);
            // Not interested in the nones
            if (floppy_internal_name == "none")
                continue;

            auto floppy_type = fdd_get_from_internal_name(floppy_internal_name.toUtf8().data());
            if (auto fddName = QString(fdd_getname(floppy_type)); !fddName.isEmpty()) {
                floppyDevices.append(fddName);
                propertyRows[Field::Floppy].append(key.split("_").at(1).toInt() - 1);
            }
        }
        if (key.contains(cdrom_match)) {
            auto device_number    = key.split("_").at(1);
            auto cdrom_parameters = QString(floppy_cdrom_config[key]);
            auto cdrom_bus        = cdrom_parameters.split(",").at(1).trimmed().toUpper();

            auto cdrom_type_key      = QString("cdrom_%1_type").arg(device_number);
            auto cdrom_internal_name = QString(floppy_cdrom_config[cdrom_type_key]);
            if (cdrom_internal_name.isEmpty())
                cdrom_internal_name = "86cd";

            auto cdrom_speed_key = QString("cdrom_%1_speed").arg(device_number);
            auto saved_speed     = QString(floppy_cdrom_config[cdrom_speed_key]);
            int  speed           = saved_speed.isEmpty() ? 8 : saved_speed.toInt();
            int  cdrom_type      = cdrom_get_from_config(cdrom_internal_name.toUtf8().constData(), &speed);
            if (cdrom_bus == "MITSUMI") {
                if (cdrom_type < 0 || cdrom_drive_types[cdrom_type].bus_type != BUS_TYPE_MITSUMI)
                    cdrom_type = cdrom_get_from_internal_name(CDROM_MITSUMI_DEFAULT);
                speed = cdrom_get_speed(cdrom_type);
            }

            if ((cdrom_bus != "NONE") && (cdrom_type != -1)) {
                const auto cdrom_speed = speed > 72 ? QString("%1 ").arg(tr("Turbo")) : QString("%1x ").arg(speed);
                cdrom_bus              = QString(" (%1)").arg(cdrom_bus);
                cdromDevices.append(QString("%1%2 %3 %4%5").arg(cdrom_speed, cdrom_drive_types[cdrom_type].vendor, cdrom_drive_types[cdrom_type].model, cdrom_drive_types[cdrom_type].revision, cdrom_bus));
                propertyRows[Field::CD].append(device_number.toInt() - 1);
            }
        }
    }

    display_table[VMManager::Display::Name::Floppy] = floppyDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::CD]     = cdromDevices.join(VMManagerDetailSection::sectionSeparator);

    // Other removable devices
    QStringList rdiskDevices;
    QStringList moDevices;
    QStringList tapeDevices;
    QStringList mdDevices;
    static auto rdisk_match = QRegularExpression("rdisk_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    static auto zip_match   = QRegularExpression("zip_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption); // Legacy ZIP drive entries
    static auto mo_match    = QRegularExpression("mo_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    static auto tape_match  = QRegularExpression("tape_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    static auto md_match    = QRegularExpression("md_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : removable_config.keys()) {
        if (key.contains(rdisk_match) || key.contains(zip_match)) {
            auto device_number    = key.split("_").at(1);
            auto rdisk_parameters = QString(removable_config[key]);
            auto rdisk_config_id  = rdisk_parameters.split(",").at(0).toInt();
            if (key.contains(zip_match))
                rdisk_config_id++;
            auto rdisk_bus = rdisk_parameters.split(",").at(1).trimmed().toUpper();

            /* The file has the number of rdisk_type_config_ids[], not an index of rdisk_drive_types[]. */
            const uint32_t rdisk_type = rdisk_type_from_config(rdisk_config_id);
            if ((rdisk_type != RDISK_TYPE_GENERIC) || (rdisk_config_id == 0)) {
                if (!rdisk_bus.isEmpty())
                    rdisk_bus = QString(" (%1)").arg(rdisk_bus);
                rdiskDevices.append(QString("%1 %2%3").arg(rdisk_drive_types[rdisk_type].vendor, rdisk_drive_types[rdisk_type].model, rdisk_bus));
                propertyRows[Field::RDisk].append(device_number.toInt() - 1);
            }
        }
        if (key.contains(mo_match)) {
            auto device_number = key.split("_").at(1);
            auto mo_parameters = QString(removable_config[key]);
            auto mo_type       = mo_parameters.split(",").at(0).toInt();
            auto mo_bus        = mo_parameters.split(",").at(1).trimmed().toUpper();

            if ((mo_type >= 0) && (mo_type < KNOWN_MO_DRIVE_TYPES)) {
                if (!mo_bus.isEmpty())
                    mo_bus = QString(" (%1)").arg(mo_bus);
                moDevices.append(QString("%1 %2%3").arg(mo_drive_types[mo_type].vendor, mo_drive_types[mo_type].model, mo_bus));
                propertyRows[Field::MO].append(device_number.toInt() - 1);
            }
        }
        if (key.contains(tape_match)) {
            auto device_number = key.split("_").at(1);
            auto tape_parameters = QString(removable_config[key]);
            auto tape_type       = tape_parameters.split(",").at(0).toInt();
            auto tape_bus        = tape_parameters.split(",").at(1).trimmed().toUpper();

            if ((tape_type >= 0) && (tape_type < KNOWN_TAPE_DRIVE_TYPES)) {
                if (!tape_bus.isEmpty())
                    tape_bus = QString(" (%1)").arg(tape_bus);
                tapeDevices.append(QString("%1 %2%3").arg(tape_drive_types[tape_type].vendor, tape_drive_types[tape_type].model, tape_bus));
                propertyRows[Field::Tape].append(device_number.toInt() - 1);
            }
        }
        if (key.contains(md_match)) {
            auto device_number = key.split("_").at(1);
            auto md_parameters = QString(removable_config[key]);
            auto md_type       = md_parameters.split(",").at(0).toInt();
            auto md_bus        = md_parameters.split(",").at(1).trimmed().toUpper();

            if ((md_type >= 0) && (md_type < KNOWN_MD_DRIVE_TYPES)) {
                if (!md_bus.isEmpty())
                    md_bus = QString(" (%1)").arg(md_bus);
                mdDevices.append(QString("%1 %2%3").arg(md_drive_types[md_type].vendor, md_drive_types[md_type].model, md_bus));
            }
        }
    }

    display_table[VMManager::Display::Name::RDisk] = rdiskDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::MO]    = moDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::Tape]  = tapeDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::MD]    = mdDevices.join(VMManagerDetailSection::sectionSeparator);

    // SCSI controllers
    QStringList scsiControllers;
    static auto scsi_match = QRegularExpression("scsicard_\\d", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : storage_config.keys()) {
        if (key.contains(scsi_match)) {
            auto device_number      = key.split("_").at(1);
            auto scsi_internal_name = QString(storage_config[key]);
            auto scsi_id            = scsi_card_get_from_internal_name(scsi_internal_name.toUtf8().data());
            auto scsi_device        = scsi_card_getdevice(scsi_id);
            auto scsi_name          = DeviceConfig::DeviceName(scsi_device, scsi_card_get_internal_name(scsi_id), 1);
            if ((ci != -1) && (scsi_id == SCSI_CARD_INTERNAL)) {
                auto internal_device = machine_get_scsi_device(ci);
                if (internal_device)
                    scsi_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
            }
            if (!scsi_name.isEmpty()) {
                scsiControllers.append(scsi_name);
                propertyRows[Field::SCSIController].append(device_number.toInt() - 1);
            }
        }
    }
    display_table[VMManager::Display::Name::SCSIController] = scsiControllers.join(VMManagerDetailSection::sectionSeparator);

    // Hard and floppy disk controllers
    QStringList storageControllers;
    static auto fdc_match = QRegularExpression("fdc(_\\d)?", QRegularExpression::CaseInsensitiveOption); // futureproofing
    static auto hdc_match = QRegularExpression("hdc(_\\d)?", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : storage_config.keys()) {
        if (key.contains(fdc_match)) {
            QString device_number;
            if (!key.contains('_'))
                device_number = "1";
            else // futureproofing
                device_number = key.split("_").at(1);
            auto fdc_internal_name = QString(storage_config[key]);
            if (!fdc_internal_name.isEmpty()) {
                auto fdc_id = fdc_card_get_from_internal_name(fdc_internal_name.toUtf8().data());
                if ((fdc_id != FDC_NONE) && (fdc_id != FDC_INTERNAL)) {
                    auto fdc_device = fdc_card_getdevice(fdc_id);
                    auto fdc_name   = DeviceConfig::DeviceName(fdc_device, fdc_card_get_internal_name(fdc_id), 1);
                    if (!fdc_name.isEmpty()) {
                        storageControllers.append(fdc_name);
                        propertyRows[Field::StorageController].append(0);
                    }
                }
            }
        }
        if (key.contains(hdc_match)) {
            QString device_number;
            if (!key.contains('_')) // legacy hdc entry
                device_number = "1";
            else
                device_number = key.split("_").at(1);
            auto hdc_internal_name = QString(storage_config[key]);
            if (!hdc_internal_name.isEmpty()) {
                auto hdc_id     = hdc_get_from_internal_name(hdc_internal_name.toUtf8().data());
                if ((hdc_id != HDC_NONE) && (hdc_id != HDC_INTERNAL)) {
                    auto hdc_device = hdc_get_device(hdc_id);
                    auto hdc_name   = DeviceConfig::DeviceName(hdc_device, hdc_get_internal_name(hdc_id), 1);
                    if (!hdc_name.isEmpty()) {
                        storageControllers.append(hdc_name);
                        propertyRows[Field::StorageController].append(device_number.toInt());
                    }
                }
            }
        }
    }

    // CD-ROM controller
    if (storage_config.contains("cdrom_interface")) {
        auto cdrom_intf_internal_name = storage_config["cdrom_interface"];
        if (!cdrom_intf_internal_name.isEmpty()) {
            auto cdrom_intf_dev = cdrom_interface_get_from_internal_name(cdrom_intf_internal_name.toUtf8().data());
            if (cdrom_intf_dev != CDROM_INTERFACE_NONE) {
                auto cdrom_intf_dev_name = DeviceConfig::DeviceName(cdrom_interface_get_device(cdrom_intf_dev), cdrom_interface_get_internal_name(cdrom_intf_dev), 1);
                storageControllers.append(cdrom_intf_dev_name);
                propertyRows[Field::StorageController].append(5);
            }
        }
    }

    // Legacy tertiary/quaternary IDE
    QString ide_ter_internal_name = "ide_ter";
    QString ide_qua_internal_name = "ide_qua";
    if (storage_config.contains(ide_ter_internal_name) && (storage_config[ide_ter_internal_name].toInt() != 0)) {
        storageControllers.append(DeviceConfig::DeviceName(hdc_get_device(hdc_get_from_internal_name(ide_ter_internal_name.toUtf8().data())), ide_ter_internal_name.toUtf8().constData(), 1));
        propertyRows[Field::StorageController].append(-1);
    }
    if (storage_config.contains(ide_qua_internal_name) && (storage_config[ide_qua_internal_name].toInt() != 0)) {
        storageControllers.append(DeviceConfig::DeviceName(hdc_get_device(hdc_get_from_internal_name(ide_qua_internal_name.toUtf8().data())), ide_qua_internal_name.toUtf8().constData(), 1));
        propertyRows[Field::StorageController].append(-1);
    }

    display_table[VMManager::Display::Name::StorageController] = storageControllers.join(VMManagerDetailSection::sectionSeparator);

    // Audio
    QStringList sndCards;
    static auto sndcard_match = QRegularExpression("sndcard\\d?", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : audio_config.keys()) {
        if (key.contains(sndcard_match)) {
            auto device_number = key.right(1);
            if (device_number == "d") // card #1 has no number
                device_number = "1";
            auto audio_internal_name = QString(audio_config[key]);
            auto audio_id            = sound_card_get_from_internal_name(audio_internal_name.toUtf8().data());
            auto audio_device        = sound_card_getdevice(audio_id);
            auto audio_name          = DeviceConfig::DeviceName(audio_device, sound_card_get_internal_name(audio_id), 1);
            if ((ci != -1) && (audio_id == SOUND_INTERNAL)) {
                auto internal_device = machine_get_snd_device(ci);
                if (internal_device)
                    audio_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
            }
            if (!audio_name.isEmpty()) {
                sndCards.append(audio_name);
                propertyRows[Field::Audio].append(device_number.toInt() - 1);
            }
        }
    }
    if (audio_config.contains("mpu401_standalone")) {
        sndCards.append(tr("Standalone MPU-401"));
        propertyRows[Field::Audio].append(4);
    }
    if (sndCards.isEmpty())
        sndCards.append(tr("None"));

    display_table[VMManager::Display::Name::Audio] = sndCards.join(VMManagerDetailSection::sectionSeparator);

    // MIDI
    QString midiOutDev;
    if (audio_config.contains("midi_device")) {
        auto midi_out_device = QString(audio_config["midi_device"]);
        auto midi_device_int = midi_out_device_get_from_internal_name(midi_out_device.toUtf8().data());
        auto midi_out        = midi_out_device_getdevice(midi_device_int);
        if (auto midiDevName = QString(midi_out->name); !midiDevName.isEmpty())
            midiOutDev = midiDevName;
    }
    display_table[VMManager::Display::Name::MidiOut] = midiOutDev;

    // midi_device = mt32 (output)
    // mpu401_standalone = 1
    // midi_in_device (input)

    // Network
    QStringList nicList;
    static auto nic_match = QRegularExpression("net_\\d\\d_card", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : network_config.keys()) {
        if (key.contains(nic_match)) {
            auto device_number     = key.split("_").at(1);
            auto nic_internal_name = QString(network_config[key]);
            auto nic_id            = network_card_get_from_internal_name(nic_internal_name.toUtf8().data());
            auto nic               = network_card_getdevice(nic_id);
            auto nic_name          = DeviceConfig::DeviceName(nic, network_card_get_internal_name(nic_id), 1);
            if ((ci != -1) && (nic_id == NET_INTERNAL)) {
                auto internal_device = machine_get_net_device(ci);
                if (internal_device)
                    nic_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
            }
            propertyRows[Field::NIC].append(device_number.toInt() - 1);
            auto net_type_key      = QString("net_%1_net_type").arg(device_number);
            auto net_type          = network_config[net_type_key];
            if (!net_type.isEmpty()) {
                if (net_type == "slirp")
                    net_type = "SLiRP";
                else if (net_type == "pcap")
                    net_type = "PCap";
                else if ((net_type == "nlswitch") || (net_type == "nmswitch"))
                    net_type = tr("Local Switch");
                else if (net_type == "nrswitch")
                    net_type = tr("Remote Switch");
                else
                    net_type = net_type.toUpper();
                nicList.append(nic_name + " (" + net_type + ")");
            } else
                nicList.append(nic_name);
        }
    }
    if (nicList.isEmpty())
        nicList.append(tr("None"));

    display_table[VMManager::Display::Name::NIC] = nicList.join(VMManagerDetailSection::sectionSeparator);

    // Input (Keyboard)
    if (input_config.contains("keyboard_type")) {
        auto keyboard_internal_name                       = input_config["keyboard_type"];
        auto keyboard_dev                                 = keyboard_get_from_internal_name(keyboard_internal_name.toUtf8().data());
        auto keyboard_dev_name                            = DeviceConfig::DeviceName(keyboard_get_device(keyboard_dev), keyboard_get_internal_name(keyboard_dev), 0);
        display_table[VMManager::Display::Name::Keyboard] = keyboard_dev_name;
    }

    // Input (Mouse)
    auto mouse_internal_name                       = input_config["mouse_type"];
    auto mouse_dev                                 = mouse_get_from_internal_name(mouse_internal_name.toUtf8().data());
    auto mouse_dev_name                            = DeviceConfig::MouseName(mouse_dev, ci);
    display_table[VMManager::Display::Name::Mouse] = mouse_dev_name;

    // Input (Tablet)
    if (input_config.contains("tablet_type")) {
        auto tablet_internal_name = input_config["tablet_type"];
        auto tablet_dev           = tablet_get_from_internal_name(tablet_internal_name.toUtf8().data());
        auto tablet_dev_name      = DeviceConfig::DeviceName(tablet_get_device(tablet_dev), tablet_get_internal_name(tablet_dev), 0);

        if ((ci != -1) && (tablet_dev == TABLET_TYPE_INTERNAL)) {
            auto internal_device = machine_get_tablet_device(ci);
            if (internal_device)
                tablet_dev_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
        }
        if (tablet_dev != MOUSE_TYPE_NONE)
            display_table[VMManager::Display::Name::Tablet] = tablet_dev_name;
    }

    // Input (joystick)
    QString joystickDevice;
    if (input_config.contains("joystick_type")) {
        auto joystick_internal = QString(input_config["joystick_type"]);
        auto joystick_dev      = joystick_get_from_internal_name(joystick_internal.toUtf8().data());
        if (auto joystickName = tr(joystick_get_name(joystick_dev)); !joystickName.isEmpty())
            joystickDevice = joystickName;
    }
    display_table[VMManager::Display::Name::Joystick] = joystickDevice;

    // # Ports
    // Serial
    // By default serial 1 and 2 are enabled unless otherwise specified
    static auto serial_match   = QRegularExpression("serial\\d_enabled", QRegularExpression::CaseInsensitiveOption);
    QList<bool> serial_enabled = { true, true, false, false, false, false, false, false };
    // Parallel
    // By default lpt 1 is enabled unless otherwise specified
    static auto lpt_match   = QRegularExpression("lpt\\d_enabled", QRegularExpression::CaseInsensitiveOption);
    QList<bool> lpt_enabled = { true, false, false, false };
    for (const auto &key : ports_config.keys()) {
        if (key.contains(serial_match)) {
            if (auto serial_dev = key.split("_").at(0); !serial_dev.isEmpty()) {
                auto serial_num = serial_dev.at(serial_dev.size() - 1);
                // qDebug() << "serial is set" << key << ":" << ports_config[key];
                if (serial_num.isDigit() && serial_num.digitValue() >= 1 && serial_num.digitValue() <= SERIAL_MAX) {
                    // Already verified that it is a digit with isDigit()
                    serial_enabled[serial_num.digitValue() - 1] = ports_config[key].toInt() == 1;
                }
            }
        }
        if (key.contains(lpt_match)) {
            if (auto lpt_dev = key.split("_").at(0); !lpt_dev.isEmpty()) {
                auto lpt_num = lpt_dev.at(lpt_dev.size() - 1);
                // qDebug() << "lpt is set" << key << ":" << ports_config[key];
                if (lpt_num.isDigit() && lpt_num.digitValue() >= 1 && lpt_num.digitValue() <= PARALLEL_MAX)
                    lpt_enabled[lpt_num.digitValue() - 1] = ports_config[key].toInt() == 1;
            }
        }
    }
    // qDebug() << "ports final" << serial_enabled << lpt_enabled;
    QStringList serialFinal;
    QStringList lptFinal;
    int         portIndex = 0;
    bool        hasSerialDevices = false;
    while (true) {
        if (serial_enabled[portIndex]) {
            auto    serial_device_key  = QString("serial%1_device").arg(portIndex + 1);
            QString serial_device_name = "";
            if (ports_config.contains(serial_device_key)) {
                auto serial_internal_name = QString(ports_config[serial_device_key]);
                auto serial_id            = char_get_from_internal_name(serial_internal_name.toUtf8().data(), DEVICE_COM);
                if (serial_id) {
                    auto serial_device = char_get_device(serial_id);
                    serial_device_name = " (" + DeviceConfig::DeviceName(serial_device, serial_device ? serial_device->internal_name : nullptr, -1) + ")";
                    hasSerialDevices   = true;
                }
            }
            serialFinal.append(QString("COM%1%2").arg(portIndex + 1).arg(serial_device_name));
            propertyRows[Field::Serial].append(portIndex);
        }
        ++portIndex;
        if (portIndex == SERIAL_MAX)
            break;
    }
    portIndex          = 0;
    bool hasLptDevices = false;
    while (true) {
        if (lpt_enabled[portIndex]) {
            auto    lpt_device_key  = QString("lpt%1_device").arg(portIndex + 1);
            QString lpt_device_name = "";
            if (ports_config.contains(lpt_device_key)) {
                auto lpt_internal_name = QString(ports_config[lpt_device_key]);
                auto lpt_id            = char_get_from_internal_name(lpt_internal_name.toUtf8().data(), DEVICE_LPT);
                if (lpt_id) {
                    auto lpt_device = char_get_device(lpt_id);
                    lpt_device_name = " (" + DeviceConfig::DeviceName(lpt_device, lpt_device ? lpt_device->internal_name : nullptr, -1) + ")";
                    hasLptDevices   = true;
                }
            }
            lptFinal.append(QString("LPT%1%2").arg(portIndex + 1).arg(lpt_device_name));
            propertyRows[Field::Parallel].append(portIndex);
        }
        ++portIndex;
        if (portIndex == PARALLEL_MAX)
            break;
    }
    display_table[VMManager::Display::Name::Serial]   = (serialFinal.empty() ? tr("None") : serialFinal.join((hasSerialDevices ? VMManagerDetailSection::sectionSeparator : ", ")));
    display_table[VMManager::Display::Name::Parallel] = (lptFinal.empty() ? tr("None") : lptFinal.join((hasLptDevices ? VMManagerDetailSection::sectionSeparator : ", ")));

    // ISA RTC
    QString isartc_dev_name = "";
    if (other_config.contains("isartc_type")) {
        auto isartc_internal_name = other_config["isartc_type"];
        auto isartc_dev           = isartc_get_from_internal_name(isartc_internal_name.toUtf8().data());
        isartc_dev_name           = DeviceConfig::DeviceName(isartc_get_device(isartc_dev), isartc_get_internal_name(isartc_dev), 0);
    }
    display_table[VMManager::Display::Name::IsaRtc] = isartc_dev_name;

    // ISA RAM
    QStringList IsaMemCards;
    static auto isamem_match = QRegularExpression("isamem\\d_type", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : other_config.keys()) {
        if (key.contains(isamem_match)) {
            auto device_number        = QString("%1").arg(key.split("_").at(0).right(1).toInt() + 1);
            auto isamem_internal_name = QString(other_config[key]);
            auto isamem_id            = isamem_get_from_internal_name(isamem_internal_name.toUtf8().data());
            auto isamem_device        = isamem_get_device(isamem_id);
            auto isamem_name          = DeviceConfig::DeviceName(isamem_device, isamem_get_internal_name(isamem_id), 0);
            if (!isamem_name.isEmpty()) {
                IsaMemCards.append(isamem_name);
                propertyRows[Field::IsaMem].append(device_number.toInt() - 1);
            }
        }
    }
    display_table[VMManager::Display::Name::IsaMem] = IsaMemCards.join(VMManagerDetailSection::sectionSeparator);

    // ISA ROM
    QStringList IsaRomCards;
    static auto isarom_match = QRegularExpression("isarom\\d_type", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : other_config.keys()) {
        if (key.contains(isarom_match)) {
            auto device_number        = QString("%1").arg(key.split("_").at(0).right(1).toInt() + 1);
            auto isarom_internal_name = QString(other_config[key]);
            auto isarom_id            = isarom_get_from_internal_name(isarom_internal_name.toUtf8().data());
            auto isarom_device        = isarom_get_device(isarom_id);
            auto isarom_name          = DeviceConfig::DeviceName(isarom_device, isarom_get_internal_name(isarom_id), 0);
            if (!isarom_name.isEmpty()) {
                IsaRomCards.append(isarom_name);
                propertyRows[Field::IsaRom].append(device_number.toInt() - 1);
            }
        }
    }
    display_table[VMManager::Display::Name::IsaRom] = IsaRomCards.join(VMManagerDetailSection::sectionSeparator);

    // PCMCIA
    if (pcmcia_config.contains("controller") && (!pcmcia_config["controller"].isEmpty())) {
        int             pcmcia_int           = pcmcia_controller_get_from_internal_name(pcmcia_config["controller"].toUtf8().data());
        const device_t *pcmcia_dev           = pcmcia_controller_get_device(pcmcia_int);
        const char     *pcmcia_internal_name = pcmcia_controller_get_internal_name(pcmcia_int);
        auto            pcmcia_name          = DeviceConfig::DeviceName(pcmcia_dev, pcmcia_internal_name, 1);

        if ((ci != -1) && (pcmcia_int == PCMCIA_CONTROLLER_INTERNAL)) {
            auto internal_device = machine_get_pcmcia_device(ci);
            if (internal_device)
                pcmcia_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
        }

        QStringList PCMCIACards;
        static auto pcmcia_card_match = QRegularExpression("socket_[a-z]$", QRegularExpression::CaseInsensitiveOption);
        for (const auto &key : pcmcia_config.keys()) {
            if (key.contains(pcmcia_card_match)) {
                auto device_number             = key.split("_").at(1);
                auto pcmcia_card_internal_name = QString(pcmcia_config[key]);
                auto pcmcia_card_id            = pcmcia_card_get_from_internal_name(pcmcia_card_internal_name.toUtf8().data());
                auto pcmcia_card_device        = pcmcia_card_get_device(pcmcia_card_id);
                auto pcmcia_card_name          = DeviceConfig::DeviceName(pcmcia_card_device, pcmcia_card_get_internal_name(pcmcia_card_id), 0);

                if (pcmcia_card_is_network(pcmcia_card_id)) {
                    auto pcmcia_net_type_key = QString("socket_%1_net_type").arg(device_number);
                    auto pcmcia_net_type     = pcmcia_config[pcmcia_net_type_key];
                    if (!pcmcia_net_type.isEmpty()) {
                        if (pcmcia_net_type == "slirp")
                            pcmcia_net_type = "SLiRP";
                        else if (pcmcia_net_type == "pcap")
                            pcmcia_net_type = "PCap";
                        else if ((pcmcia_net_type == "nlswitch") || (pcmcia_net_type == "nmswitch"))
                            pcmcia_net_type = tr("Local Switch");
                        else if (pcmcia_net_type == "nrswitch")
                            pcmcia_net_type = tr("Remote Switch");
                        else
                            pcmcia_net_type = pcmcia_net_type.toUpper();
                        pcmcia_card_name.append(" (" + pcmcia_net_type + ")");
                    }
                }

                if (!pcmcia_card_name.isEmpty()) {
                    if (PCMCIACards.isEmpty())
                        PCMCIACards.append(VMManagerDetailSection::sectionSeparator);
                    PCMCIACards.append(pcmcia_card_name);
                }
            }
        }
        pcmcia_name.append(PCMCIACards.join(VMManagerDetailSection::sectionSeparator));

        display_table[VMManager::Display::Name::PCMCIA] = pcmcia_name;
    }
}

bool
VMManagerSystem::startServer()
{
    if (socket_server->startServer()) {
        serverIsRunning = true;
        connect(socket_server, &VMManagerServerSocket::dataReceived, this, &VMManagerSystem::dataReceived);
        connect(socket_server, &VMManagerServerSocket::windowStatusChanged, this, &VMManagerSystem::windowStatusChangeReceived);
        connect(socket_server, &VMManagerServerSocket::runningStatusChanged, this, &VMManagerSystem::runningStatusChangeReceived);
        connect(socket_server, &VMManagerServerSocket::configurationChanged, this, &VMManagerSystem::configurationChangeReceived);
        connect(socket_server, &VMManagerServerSocket::globalConfigurationChanged, this, &VMManagerSystem::globalConfigurationChanged);
        connect(socket_server, &VMManagerServerSocket::winIdReceived, this, [this](WId id) { this->id = id; });
        connect(socket_server, &VMManagerServerSocket::previewReceived, this, [this](const QByteArray &frame) {
            if (frame != lastPreview) {
                lastPreview = frame;
                emit previewChanged();
            }
        });
        connect(socket_server, &VMManagerServerSocket::windowActivated, this, &VMManagerSystem::windowActivated);
        return true;
    } else
        return false;
}

void
VMManagerSystem::setProcessEnvVars()
{
    QProcessEnvironment env          = QProcessEnvironment::systemEnvironment();
    QString             env_var_name = (socket_server_type == VMManagerServerSocket::ServerType::Standard) ? "VMM_86BOX_SOCKET" : "86BOX_MANAGER_SOCKET";
    env.insert(env_var_name, socket_server->getSocketPath());
    process->setProcessEnvironment(env);
}

void
VMManagerSystem::restartButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ResetVM);
}

void
VMManagerSystem::pauseButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::Pause);
}
void
VMManagerSystem::dataReceived()
{
    qInfo() << Q_FUNC_INFO << "Note: Respond to data received events here.";
}
void
VMManagerSystem::windowStatusChangeReceived(int status)
{
    window_obscured = status;
    emit windowStatusChanged();
    processStatusChanged();
}
QString
VMManagerSystem::getDisplayValue(VMManager::Display::Name key)
{
    return (display_table.contains(key)) ? display_table[key] : "";
}

void
VMManagerSystem::sendGlobalConfigurationChanged()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::GlobalConfigurationChanged);
}

void
VMManagerSystem::shutdownRequestButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::RequestShutdown);
}

void
VMManagerSystem::shutdownForceButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ForceShutdown);
}

void
VMManagerSystem::cadButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::CtrlAltDel);
}

void
VMManagerSystem::processStatusChanged()
{
    // set to running if the process is running and the state is stopped
    if (process->state() == QProcess::ProcessState::Running) {
        if (process_status == VMManagerSystem::ProcessStatus::Stopped)
            process_status = VMManagerSystem::ProcessStatus::Running;
    } else if (process->state() == QProcess::ProcessState::NotRunning) {
        process_status  = VMManagerSystem::ProcessStatus::Stopped;
        window_obscured = false;
        settingsOnly    = false;
        // Clean up the manager socket after the VM process exits
        if (socket_server && serverIsRunning) {
            socket_server->stopServer();
            serverIsRunning = false;
        }
    }
    emit itemDataChanged();
    emit clientProcessStatusChanged();
}
void
VMManagerSystem::statusRefresh()
{
    processStatusChanged();
}
QString
VMManagerSystem::processStatusToString(VMManagerSystem::ProcessStatus status)
{
    // QMetaEnum qme = QMetaEnum::fromType<VMManagerSystem::ProcessStatus>();
    // return qme.valueToKey(static_cast<int>(status));
    switch (status) {
        case VMManagerSystem::ProcessStatus::Stopped:
            return tr("Powered Off");
        case VMManagerSystem::ProcessStatus::Running:
            return tr("Running");
        case VMManagerSystem::ProcessStatus::Paused:
            return tr("Paused");
        case VMManagerSystem::ProcessStatus::PausedWaiting:
            return QString("%1 (%2)").arg(tr("Paused"), tr("Waiting"));
        case VMManagerSystem::ProcessStatus::RunningWaiting:
            return QString("%1 (%2)").arg(tr("Running"), tr("Waiting"));
        default:
            return tr("Unknown Status");
    }
}

QString
VMManagerSystem::getProcessStatusString() const
{
    return processStatusToString(process_status);
}

VMManagerSystem::ProcessStatus
VMManagerSystem::getProcessStatus() const
{
    return process_status;
}
// Maps VMManagerProtocol::RunningState to VMManagerSystem::ProcessStatus
void
VMManagerSystem::runningStatusChangeReceived(VMManagerProtocol::RunningState state)
{
    if (state == VMManagerProtocol::RunningState::Running) {
        process_status  = VMManagerSystem::ProcessStatus::Running;
        window_obscured = false;
        windowStatusChanged();
    } else if (state == VMManagerProtocol::RunningState::Paused) {
        process_status  = VMManagerSystem::ProcessStatus::Paused;
        window_obscured = false;
        windowStatusChanged();
    } else if (state == VMManagerProtocol::RunningState::RunningWaiting) {
        process_status  = VMManagerSystem::ProcessStatus::RunningWaiting;
        window_obscured = true;
        windowStatusChanged();
    } else if (state == VMManagerProtocol::RunningState::PausedWaiting) {
        process_status  = VMManagerSystem::ProcessStatus::PausedWaiting;
        window_obscured = true;
        windowStatusChanged();
    } else {
        process_status = VMManagerSystem::ProcessStatus::Unknown;
    }
    processStatusChanged();
}
void
VMManagerSystem::configurationChangeReceived()
{
    reloadConfig();
    emit configurationChanged(this);
}

void
VMManagerSystem::reloadConfig()
{
    loadSettings();
    setupVars();
}

QDateTime
VMManagerSystem::timestamp()
{
    return lastUsedTimestamp;
}
void
VMManagerSystem::setIcon(const QString &newIcon)
{
    icon = newIcon;
    saveSettings();
    emit itemDataChanged();
}
