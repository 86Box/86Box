/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          86Box VM manager model module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include <QDebug>
#include "qt_vmmanager_model.hpp"
#include "qt_models_common.hpp"
#include <QMimeData>
#include <QLocale>
#include <86box/86box.h>
#include <QDir>
#include <QFileInfo>
#include <QDirIterator>
#include <QApplication>
#include <QThread>
#include <QTimer>
#include <QSet>
#include <memory>

VMManagerModel::VMManagerModel()
{
    // Start empty; cache load and discovery happen after the window is shown
}

VMManagerModel::~VMManagerModel()
{
    for (auto machine : machines) {
        delete machine;
    }
}

int
VMManagerModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : machines.size();
}

QVariant
VMManagerModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};

    if (index.row() >= machines.size())
        return {};

    auto *vm = machines.at(index.row());
    using Field = VMManager::Display::Name;
    switch (role) {
        case Qt::DisplayRole:
            switch (index.column()) {
                case Name: return vm->displayName;
                case State: return vm->getProcessStatusString();
                case Board: return vm->getDisplayValue(Field::Machine);
                case Processor: return vm->getDisplayValue(Field::CPU);
                case RAM: return vm->getDisplayValue(Field::Memory);
                case Used: return vm->timestamp().isValid()
                    ? QLocale().toString(vm->timestamp().toLocalTime(), QLocale::ShortFormat) : tr("Never");
                case Folder: return vm->group;
            }
            return {};
        case Group: return vm->group;
        case Favourite: return vm->favourite;
        case Pinned: return vm->pinned;
        case MemoryKiB: return vm->config_hash.value("Machine").value("mem_size").toInt();
        case DisplayName: return vm->displayName;
        case Qt::FontRole:
            if (index.column() == Name && vm->pinned) {
                QFont font = QApplication::font();
                font.setBold(true);
                return font;
            }
            return {};
        case ConfigName:
            return machines.at(index.row())->config_name;
        case ConfigDir:
            return machines.at(index.row())->config_dir;
        case ConfigFile:
            return machines.at(index.row())->config_file.canonicalFilePath();
        case UUID:
            return machines.at(index.row())->uuid;
        case Notes:
            return machines.at(index.row())->notes;
        case SearchList:
            return machines.at(index.row())->searchTerms;
        case LastUsed:
            return machines.at(index.row())->timestamp();
        case Icon:
            return machines.at(index.row())->icon;
        case Qt::ToolTipRole:
            return machines.at(index.row())->shortened_dir;
        case Qt::UserRole:
            return machines.at(index.row())->getAll("General");
        case ProcessStatusString:
            return machines.at(index.row())->getProcessStatusString();
        case ProcessStatus:
            return QVariant::fromValue(machines.at(index.row())->getProcessStatus());
        default:
            return {};
    }
}

QVariant
VMManagerModel::headerData(int section, Qt::Orientation orientation, int role) const
{

    if (role != Qt::DisplayRole)
        return {};

    if (orientation == Qt::Horizontal) {
        switch (section) {
            case Name: return tr("Name");
            case State: return tr("Status");
            case Board: return tr("Motherboard");
            case Processor: return tr("CPU");
            case RAM: return tr("Memory");
            case Used: return tr("Last used");
            case Folder: return tr("Group");
        }
        return {};
    }
    else
        return QStringLiteral("Row %1").arg(section);
}

VMManagerSystem *
VMManagerModel::getConfigObjectForIndex(const QModelIndex &index) const
{
    return machines.at(index.row());
}
void
VMManagerModel::reload(QWidget *parent)
{
    // Prefer the non-blocking background discovery path
    Q_UNUSED(parent);
    startBackgroundDiscovery();
}

void
VMManagerModel::refreshConfigs()
{
    for (const auto &each_config : machines)
        each_config->reloadConfig();
}

QModelIndex
VMManagerModel::getIndexForConfigFile(const QFileInfo &config_file)
{
    int object_index = 0;
    for (const auto &config_object : machines) {
        if (config_object->config_file == config_file) {
            return this->index(object_index, 0);
        }
        object_index++;
    }
    return {};
}

void
VMManagerModel::addConfigToModel(VMManagerSystem *system_config)
{
    beginInsertRows(QModelIndex(), this->rowCount(QModelIndex()), this->rowCount(QModelIndex()));
    machines.append(system_config);
    connect(system_config, &VMManagerSystem::itemDataChanged, this, &VMManagerModel::modelDataChanged);
    connect(system_config, &VMManagerSystem::globalConfigurationChanged, this,
            [this, system_config] { emit globalConfigurationChanged(system_config); });
    endInsertRows();
    emit systemDataChanged();
}

void
VMManagerModel::removeConfigFromModel(VMManagerSystem *system_config)
{
    // Remove every entry that refers to the same config (case-insensitive on Windows)
    QString target = system_config->config_file.canonicalFilePath();
    if (target.isEmpty())
        target = system_config->config_file.absoluteFilePath();
#ifdef Q_OS_WIN
    target = target.toLower();
#endif

    for (int i = machines.size() - 1; i >= 0; --i) {
        QString key = machines.at(i)->config_file.canonicalFilePath();
        if (key.isEmpty())
            key = machines.at(i)->config_file.absoluteFilePath();
#ifdef Q_OS_WIN
        key = key.toLower();
#endif
        if (key != target && machines.at(i) != system_config)
            continue;
        auto *sys = machines.at(i);
        disconnect(sys, &VMManagerSystem::itemDataChanged, this, &VMManagerModel::modelDataChanged);
        beginRemoveRows(QModelIndex(), i, i);
        machines.remove(i);
        endRemoveRows();
        sys->deleteLater();
    }
    emit systemDataChanged();
}

void
VMManagerModel::modelDataChanged()
{
    // Inform the model
    if (auto *vm = qobject_cast<VMManagerSystem *>(sender())) {
        const int row = machines.indexOf(vm);
        if (row >= 0)
            emit dataChanged(index(row, 0), index(row, ColumnCount - 1));
    } else if (!machines.isEmpty())
        emit dataChanged(index(0, 0), index(machines.size() - 1, ColumnCount - 1));
    // Inform any interested observers
    emit systemDataChanged();
}

void
VMManagerModel::updateDisplayName(const QModelIndex &index, const QString &newDisplayName)
{
    machines.at(index.row())->setDisplayName(newDisplayName);
    modelDataChanged();
}
QMap<VMManagerSystem::ProcessStatus, int>
VMManagerModel::getProcessStats()
{
    QMap<VMManagerSystem::ProcessStatus, int> stats;
    for (const auto &system : machines) {
        stats[system->getProcessStatus()] += 1;
    }
    return stats;
}

void
VMManagerModel::sendGlobalConfigurationChanged(const VMManagerSystem *except)
{
    for (auto &system : machines) {
        /* The machine that changed the configuration already applied it */
        if ((system != except) && (system->getProcessStatus() != VMManagerSystem::ProcessStatus::Stopped)) {
            system->sendGlobalConfigurationChanged();
        }
    }
}

int
VMManagerModel::getActiveMachineCount()
{
    int running = 0;
    for (const auto &system : machines) {
        if (system->getProcessStatus() != VMManagerSystem::ProcessStatus::Stopped)
            running++;
    }
    return running;
}


/* Do not process events while adding machines: this runs while the application is
   still starting, and doing so then can leave it not responding on macOS. */
void
VMManagerModel::loadFromCache(const QString &selectName)
{
    const auto paths = VMManagerSystem::cachedConfigPaths();
    QSet<QString> seen;
    for (const auto &path : paths) {
        QString key = QFileInfo(path).canonicalFilePath();
        if (key.isEmpty())
            key = QFileInfo(path).absoluteFilePath();
#ifdef Q_OS_WIN
        key = key.toLower();
#endif
        if (seen.contains(key))
            continue;
        auto *sys = new VMManagerSystem(path);
        if (sys->isValid()) {
            seen.insert(key);
            addConfigToModel(sys);
            // If this is the previously selected VM, select it immediately
            if (!selectName.isEmpty() && sys->config_name == selectName) {
                const QModelIndex idx = index(machines.size() - 1, 0);
                emit selectionRestored(idx);
            }
        } else {
            delete sys;
        }
    }
    qDebug() << "Populated" << machines.size() << "VMs from cache";
}

void
VMManagerModel::startBackgroundDiscovery()
{
    // Run only the filesystem scan on a background thread.
    // Creating VMManagerSystem (QWidget) objects must stay on the main thread.
    const auto paths = std::make_shared<QStringList>();
    const QString search_directory = QString::fromUtf8(vmm_path);
    auto *thread = QThread::create([search_directory, paths] {
        if (QDir(search_directory).exists()) {
            const QStringList filters = { QString(CONFIG_FILE) };
            QDirIterator it(search_directory, filters, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString filename = it.next();
                // Skip the root config in the search directory itself
                QString root_cfg;
                if (search_directory.endsWith('/') || search_directory.endsWith('\\'))
                    root_cfg = search_directory + QString(CONFIG_FILE);
                else
                    root_cfg = search_directory + "/" + QString(CONFIG_FILE);
                if (filename.compare(root_cfg, Qt::CaseInsensitive) != 0)
                    paths->append(filename);
            }
        }

    });
    // The model can be replaced while scanning. Qt drops the queued callback
    // when its receiver is gone, and the worker only holds its own data.
    connect(thread, &QThread::finished, this, [this, paths] {
        QSet<QString> existingPaths;
        for (const auto *sys : machines) {
            QString key = sys->config_file.canonicalFilePath();
            if (key.isEmpty())
                key = sys->config_file.absoluteFilePath();
#ifdef Q_OS_WIN
            key = key.toLower();
#endif
            existingPaths.insert(key);
        }

        for (const auto &path : *paths) {
            const QFileInfo fi(path);
            QString canonical = fi.canonicalFilePath();
            if (canonical.isEmpty())
                canonical = fi.absoluteFilePath();
#ifdef Q_OS_WIN
            canonical = canonical.toLower();
#endif
            if (canonical.isEmpty() || existingPaths.contains(canonical))
                continue;
            auto *sys = new VMManagerSystem(path);
            if (sys->isValid()) {
                addConfigToModel(sys);
                existingPaths.insert(canonical);
            } else {
                delete sys;
            }
        }

        // Remove cached entries whose config files no longer exist
        QVector<VMManagerSystem *> toRemove;
        for (auto *sys : machines) {
            if (!sys->config_file.exists())
                toRemove.append(sys);
        }
        for (auto *sys : toRemove)
            removeConfigFromModel(sys);

        qDebug() << "Background discovery complete. Total VMs:" << machines.size();
    }, Qt::QueuedConnection);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

Qt::ItemFlags
VMManagerModel::flags(const QModelIndex &index) const
{
    return index.isValid() ? QAbstractTableModel::flags(index) | Qt::ItemIsDragEnabled : Qt::NoItemFlags;
}

QStringList
VMManagerModel::mimeTypes() const
{
    return {QStringLiteral("application/x-86box-machine")};
}

QMimeData *
VMManagerModel::mimeData(const QModelIndexList &indexes) const
{
    auto *data = new QMimeData;
    if (!indexes.isEmpty())
        data->setData(mimeTypes().first(), indexes.first().data(UUID).toString().toUtf8());
    return data;
}

void
StringListProxyModel::setScope(Scope scope, const QString &path)
{
    currentScope = scope;
    currentPath = path;
    invalidate();
}

bool
StringListProxyModel::filterAcceptsRow(int row, const QModelIndex &parent) const
{
    const auto index = sourceModel()->index(row, 0, parent);
    const auto path = index.data(VMManagerModel::Group).toString();
    if (currentScope == Starred && !index.data(VMManagerModel::Favourite).toBool())
        return false;
    if (currentScope == Recent) {
        const auto used = index.data(VMManagerModel::LastUsed).toDateTime();
        if (!used.isValid() || used < QDateTime::currentDateTimeUtc().addDays(-30))
            return false;
    }
    if (currentScope == Ungrouped && !path.isEmpty())
        return false;
    if (currentScope == InGroup && path != currentPath && !path.startsWith(currentPath + '/'))
        return false;
    const auto regex = filterRegularExpression();
    if (regex.pattern().isEmpty() || regex.match(path).hasMatch())
        return true;
    const auto terms = index.data(VMManagerModel::SearchList).toStringList();
    return std::any_of(terms.cbegin(), terms.cend(), [&regex](const QString &term) { return regex.match(term).hasMatch(); });
}

bool
StringListProxyModel::lessThan(const QModelIndex &a, const QModelIndex &b) const
{
    const bool pinned = a.data(VMManagerModel::Pinned).toBool();
    if (pinned != b.data(VMManagerModel::Pinned).toBool())
        return pinned == (sortOrder() == Qt::AscendingOrder);
    if (a.column() == VMManagerModel::Used)
        return a.data(VMManagerModel::LastUsed).toDateTime() < b.data(VMManagerModel::LastUsed).toDateTime();
    if (a.column() == VMManagerModel::RAM)
        return a.data(VMManagerModel::MemoryKiB).toInt() < b.data(VMManagerModel::MemoryKiB).toInt();
    return Models::NameLess(a.data().toString(), b.data().toString());
}
