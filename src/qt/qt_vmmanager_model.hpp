/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Header for 86Box VM manager model module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#ifndef QT_VMMANAGER_MODEL_H
#define QT_VMMANAGER_MODEL_H

#include "qt_vmmanager_system.hpp"

#include <QSortFilterProxyModel>

class VMManagerModel final : public QAbstractTableModel {

    Q_OBJECT

public:
    //    VMManagerModel(const QStringList &strings, QObject *parent = nullptr)
    //            : QAbstractListModel(parent), machines(strings) {}
    VMManagerModel();
    ~VMManagerModel() override;
    enum Roles {
        ProcessStatusString = Qt::UserRole + 1,
        ProcessStatus,
        DisplayName,
        ConfigName,
        ConfigDir,
        ConfigFile,
        LastUsed,
        UUID,
        Notes,
        SearchList,
        Icon,
        Group,
        Favourite,
        Pinned,
        MemoryKiB
    };

    QModelIndex index(int row, int column = 0, const QModelIndex &parent = {}) const override { return QAbstractTableModel::index(row, column, parent); }
    enum Column { Name, State, Board, Processor, RAM, Used, Folder, ColumnCount };
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : ColumnCount; }
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    QStringList mimeTypes() const override;
    [[nodiscard]] int      rowCount(const QModelIndex &parent) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role) const override;
    void                   addConfigToModel(VMManagerSystem *system_config);
    void                   removeConfigFromModel(VMManagerSystem *system_config);

    [[nodiscard]] VMManagerSystem            *getConfigObjectForIndex(const QModelIndex &index) const;
    QModelIndex                               getIndexForConfigFile(const QFileInfo &config_file);
    void                                      reload(QWidget *parent = nullptr);
    void                                      updateDisplayName(const QModelIndex &index, const QString &newDisplayName);
    QMap<VMManagerSystem::ProcessStatus, int> getProcessStats();
    int                                       getActiveMachineCount();
    void                                      refreshConfigs();
    void                                      sendGlobalConfigurationChanged(const VMManagerSystem *except = nullptr);
    void                                      loadFromCache(const QString &selectName = {});
    void                                      startBackgroundDiscovery();

signals:
    void systemDataChanged();
    void selectionRestored(const QModelIndex &index);
    /* A running machine changed the global configuration */
    void globalConfigurationChanged(VMManagerSystem *sender);

private:
    QVector<VMManagerSystem *> machines;
    void                       modelDataChanged();
};

// Note: Custom QSortFilterProxyModel is included here instead of its own file as
// its only use is in this model

class StringListProxyModel final : public QSortFilterProxyModel {
public:
    explicit StringListProxyModel(QObject *parent = nullptr)
        : QSortFilterProxyModel(parent)
    {
    }

    enum Scope { All, Starred, Recent, Ungrouped, InGroup };
    void setScope(Scope scope, const QString &path = {});
    Scope scope() const { return currentScope; }
    QString folder() const { return currentPath; }

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override;
    bool lessThan(const QModelIndex &a, const QModelIndex &b) const override;

private:
    Scope currentScope = All;
    QString currentPath;
};

#endif // QT_VMMANAGER_MODEL_H
