/* 86Box VM Manager machine views and virtual folders. */
#include "qt_vmmanager_main.hpp"
#include "qt_defs.hpp"
#include "ui_qt_vmmanager_main.h"

#include <QActionGroup>
#include <QDragEnterEvent>
#include <QHeaderView>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QToolButton>
#include <QTreeWidget>
#include <functional>

namespace {
using Filter = StringListProxyModel;
using Model = VMManagerModel;

void savePreference(const QString &key, const QVariant &value)
{
    VMManagerConfig config(VMManagerConfig::ConfigType::General);
    config.settings->setValue(key, value);
}

class MachineNameDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (index.data(Model::Favourite).toBool())
            option->text.prepend(QStringLiteral("★ "));
    }
};

class GroupTree final : public QTreeWidget {
public:
    std::function<void(const QString &, QTreeWidgetItem *)> assign;

private:
    QPersistentModelIndex target;

    static bool accepts(QTreeWidgetItem *item)
    {
        if (!item)
            return false;
        const int scope = item->data(0, Qt::UserRole).toInt();
        return scope == Filter::Starred || scope == Filter::InGroup || scope == Filter::Ungrouped;
    }

    void drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        auto style = option;
        if (index == target)
            style.state |= QStyle::State_Selected;
        QTreeWidget::drawRow(painter, style, index);
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        target = QModelIndex();
        viewport()->update();
        QTreeWidget::dragLeaveEvent(event);
    }

    static QPoint position(QDropEvent *event)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        return event->position().toPoint();
#else
        return event->pos();
#endif
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (event->source() && event->mimeData()->hasFormat("application/x-86box-machine"))
            event->acceptProposedAction();
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        auto *item = itemAt(position(event));
        const QModelIndex next = accepts(item) ? indexAt(position(event)) : QModelIndex();
        if (target != next) {
            target = next;
            viewport()->update();
        }
        if (next.isValid()) {
            event->acceptProposedAction();
            if (item->childCount())
                item->setExpanded(true);
        } else
            event->ignore();
    }

    void dropEvent(QDropEvent *event) override
    {
        auto *item = itemAt(position(event));
        const auto id = event->mimeData()->data("application/x-86box-machine");
        target = QModelIndex();
        viewport()->update();
        if (accepts(item) && !id.isEmpty() && event->source()) {
            assign(QString::fromUtf8(id), item);
            event->acceptProposedAction();
        }
    }
};
}

QAbstractItemView *
VMManagerMain::machineView() const
{
    return detailsMode ? static_cast<QAbstractItemView *>(table) : ui->listView;
}

void
VMManagerMain::bindTable()
{
    if (!table)
        return;
    if (table->model() != proxy_model) {
        table->setModel(proxy_model);
        auto *old = table->selectionModel();
        table->setSelectionModel(ui->listView->selectionModel());
        if (old && old != table->selectionModel())
            old->deleteLater();
    }
    connect(vm_model, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex &, int first, int last) {
        bool changed = false;
        for (int i = first; i <= last; ++i) {
            const QString path = vm_model->index(i).data(Model::Group).toString();
            if (!path.isEmpty() && !groupNames.contains(path)) {
                groupNames.append(path);
                changed = true;
            }
        }
        if (changed)
            rebuildGroups();
    });
}

void
VMManagerMain::setupLibrary(QMenu *view)
{
    VMManagerConfig config(VMManagerConfig::ConfigType::General);
    auto *prefs = config.settings;
    groupNames = prefs->value("machine_groups").toStringList();
    auto *tree = new GroupTree;
    folders = tree;
    folders->setObjectName("machineGroups");
    folders->setHeaderHidden(true);
    folders->setIndentation(14);
    folders->setAcceptDrops(true);
    folders->setDragDropMode(QAbstractItemView::DropOnly);
    folders->setContextMenuPolicy(Qt::CustomContextMenu);
    folders->setUniformRowHeights(true);
    folders->setAccessibleName(tr("Machine groups"));
    const QIcon newGroupIcon(":/menuicons/qt/icons/new_group.ico");
    tree->assign = [this](const QString &uuid, QTreeWidgetItem *item) {
        for (int i = 0; i < vm_model->rowCount({}); ++i) {
            auto *vm = vm_model->getConfigObjectForIndex(vm_model->index(i));
            if (vm->uuid != uuid)
                continue;
            if (item->data(0, Qt::UserRole).toInt() == Filter::Starred)
                vm->setOrganisation(vm->group, true, vm->pinned);
            else
                vm->setOrganisation(item->data(0, Qt::UserRole + 1).toString(), vm->favourite, vm->pinned);
            break;
        }
    };
    rebuildGroups();
    connect(folders, &QTreeWidget::currentItemChanged, this, &VMManagerMain::filterGroup);
    connect(folders, &QWidget::customContextMenuRequested, this, [this, newGroupIcon](const QPoint &pos) {
        const auto *item = folders->itemAt(pos);
        const auto path = item ? item->data(0, Qt::UserRole + 1).toString() : QString();
        QMenu menu(this);
        menu.addAction(newGroupIcon, path.isEmpty() ? tr("New group…") : tr("New subgroup…"), this, [this, path] { editGroup(path, false); });
        if (!path.isEmpty()) {
            menu.addAction(tr("Rename group…"), this, [this, path] { editGroup(path, true); });
            menu.addAction(tr("Remove group…"), this, [this, path] {
                if (QMessageBox::question(this, tr("Remove group"),
                    tr("Remove “%1” and its subgroups? Machines will become ungrouped. All files will be kept.").arg(path)) == QMessageBox::Yes)
                    replaceGroup(path, {});
            });
        }
        menu.exec(folders->viewport()->mapToGlobal(pos));
    });

    auto *bar = new QHBoxLayout;
    bar->setSpacing(2);
    ui->verticalLayout->removeWidget(ui->searchBar);
    ui->verticalLayout->removeWidget(ui->listView);
    auto *toggle = new QToolButton;
    toggle->setObjectName("groupToggle");
    toggle->setIcon(QIcon(":/menuicons/qt/icons/vm_groups.ico"));
    toggle->setCheckable(true);
    toggle->setToolTip(tr("Show machine groups"));
    toggle->setAccessibleName(toggle->toolTip());
    auto *add = new QToolButton;
    add->setIcon(newGroupIcon);
    add->setToolTip(tr("New group"));
    add->setAccessibleName(add->toolTip());
    connect(add, &QToolButton::clicked, this, [this] { editGroup({}, false); });
    bar->addWidget(toggle);
    bar->addWidget(ui->searchBar, 1);
    bar->addWidget(add);
    ui->verticalLayout->addLayout(bar);
    browser = new QBoxLayout(QBoxLayout::TopToBottom);
    ui->verticalLayout->addLayout(browser, 1);
    browser->setSpacing(2);
    browser->addWidget(folders);
    browser->addWidget(ui->listView, 1);

    table = new QTableView;
    table->setObjectName("machineTable");
    table->setItemDelegateForColumn(Model::Name, new MachineNameDelegate(table));
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setShowGrid(false);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(qMax(23, fontMetrics().height() + 7));
    table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) { showMachineMenu(table, pos); });
    connect(table, &QTableView::doubleClicked, this, &VMManagerMain::startButtonPressed);
    connect(table, &QTableView::clicked, this, &VMManagerMain::machineChosen);
    auto *enter = new QShortcut(QKeySequence(Qt::Key_Return), table);
    enter->setContext(Qt::WidgetShortcut);
    connect(enter, &QShortcut::activated, this, &VMManagerMain::startButtonPressed);
    table->setDragEnabled(true);
    ui->listView->setDragEnabled(true);
    browser->addWidget(table, 1);

    // Keep the disclosure control on the table side of the splitter so it
    // remains reachable when the entire lower pane is hidden.
    detailsToggle = new QToolButton;
    detailsToggle->setObjectName("machineDetailsToggle");
    detailsToggle->setAutoRaise(true);
    detailsToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    detailsToggle->setText(tr("Machine details"));
    detailsToggle->setFocusPolicy(Qt::StrongFocus);
    ui->verticalLayout->addWidget(detailsToggle, 0, Qt::AlignLeft);

    auto *header = table->horizontalHeader();
    header->setSectionsMovable(true);
    header->setFirstSectionMovable(false);
    header->setSortIndicator(Model::Name, Qt::AscendingOrder);
    bindTable();
    const int widths[] = {155, 88, 193, 166, 70, 117, 86};
    for (int i = 0; i < Model::ColumnCount; ++i)
        table->setColumnWidth(i, widths[i]);
    header->restoreState(prefs->value("machine_columns").toByteArray());
    table->setSortingEnabled(true);
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    auto *columns = new QMenu(tr("Columns"), view);
    connect(columns, &QMenu::aboutToShow, this, [this, columns] {
        columns->clear();
        for (int i = 0; i < Model::ColumnCount; ++i) {
            auto *action = columns->addAction(vm_model->headerData(i, Qt::Horizontal, Qt::DisplayRole).toString());
            action->setCheckable(true);
            action->setChecked(!table->isColumnHidden(i));
            action->setEnabled(i != Model::Name);
            connect(action, &QAction::toggled, this, [this, i](bool visible) {
                table->setColumnHidden(i, !visible);
                if (detailsMode)
                    vm_details->setTableView(table);
                savePreference("machine_columns", table->horizontalHeader()->saveState());
            });
        }
    });
    connect(header, &QWidget::customContextMenuRequested, this, [header, columns](const QPoint &pos) {
        columns->exec(header->mapToGlobal(pos));
    });
    auto remember = [header] { savePreference("machine_columns", header->saveState()); };
    connect(header, &QHeaderView::sectionMoved, this, remember);
    connect(header, &QHeaderView::sectionResized, this, [this, remember] { if (detailsMode) remember(); });
    connect(header, &QHeaderView::sortIndicatorChanged, this, remember);

    auto *modes = new QActionGroup(this);
    int mode = qBound(0, prefs->value("machine_view", 0).toInt(), 2);
    for (const auto &name : {tr("Classic"), tr("Compact"), tr("Details")}) {
        const int i = modes->actions().size();
        auto *action = view->addAction(name);
        action->setObjectName(QString("machineView%1").arg(i));
        action->setCheckable(true);
        modes->addAction(action);
        action->setChecked(i == mode);
        connect(action, &QAction::triggered, this, [this, i, columns] {
            setViewMode(i);
            columns->setEnabled(i == 2);
            savePreference("machine_view", i);
        });
    }
    view->addSeparator();
    view->addMenu(columns);
    columns->setEnabled(mode == 2);
    showDetails = view->addAction(tr("Show machine details"));
    showDetails->setObjectName("showMachineDetails");
    showDetails->setCheckable(true);
    showDetails->setChecked(prefs->value("machine_details_visible", true).toBool());
    connect(detailsToggle, &QToolButton::clicked, showDetails, &QAction::trigger);
    connect(ui->splitter, &QSplitter::splitterMoved, this, [this] {
        if (detailsMode && !ui->pages->isHidden() && ui->pages->currentIndex() == 0)
            tableSizes = ui->splitter->sizes();
    });
    connect(showDetails, &QAction::toggled, this, [this](bool visible) {
        savePreference("machine_details_visible", visible);
        updateDetailsPane();
    });
    auto *sort = view->addMenu(tr("Sort by"));
    connect(sort, &QMenu::aboutToShow, this, [this, sort, header] {
        sort->clear();
        for (int i = 0; i < Model::ColumnCount; ++i) {
            auto *a = sort->addAction(vm_model->headerData(i, Qt::Horizontal, Qt::DisplayRole).toString());
            a->setCheckable(true);
            a->setChecked(header->sortIndicatorSection() == i);
            connect(a, &QAction::triggered, this, [this, i] {
                table->sortByColumn(i, i == Model::Used ? Qt::DescendingOrder : Qt::AscendingOrder);
            });
        }
        sort->addSeparator();
        auto *desc = sort->addAction(tr("Descending"));
        desc->setCheckable(true);
        desc->setChecked(header->sortIndicatorOrder() == Qt::DescendingOrder);
        connect(desc, &QAction::triggered, this, [this, header](bool checked) {
            table->sortByColumn(header->sortIndicatorSection(), checked ? Qt::DescendingOrder : Qt::AscendingOrder);
        });
    });

    auto *groups = view->addAction(tr("Show groups"));
    groups->setCheckable(true);
    connect(toggle, &QToolButton::toggled, groups, &QAction::setChecked);
    connect(groups, &QAction::toggled, toggle, &QToolButton::setChecked);
    connect(groups, &QAction::toggled, this, [this, add](bool show) {
        if (!show)
            folders->setCurrentItem(folders->topLevelItem(0));
        folders->setVisible(show);
        add->setVisible(show);
        savePreference("show_groups", show);
    });
    folders->hide();
    add->hide();
    groups->setChecked(prefs->value("show_groups", !groupNames.isEmpty()).toBool());
    view->addAction(tr("New group…"), this, [this, groups] {
        groups->setChecked(true);
        editGroup({}, false);
    });
    auto *preview = view->addMenu(tr("Live preview"));
    auto *rates = new QActionGroup(preview);
    for (const int ms : {0, 2000, 1000, 500, 250}) {
        auto *a = preview->addAction(ms == 0 ? tr("Off") : ms == 2000 ? tr("Every 2 seconds") : tr("%1 fps").arg(1000 / ms));
        a->setCheckable(true);
        rates->addAction(a);
        a->setChecked(ms == prefs->value("preview_ms", 1000).toInt());
        connect(a, &QAction::triggered, this, [this, ms] {
            savePreference("preview_ms", ms);
            vm_details->setPreviewInterval(ms);
        });
    }
    setViewMode(mode);
}

void
VMManagerMain::setViewMode(int mode)
{
    const bool wasDetails = detailsMode;
    if (!wasDetails)
        listSizes = ui->splitter->sizes();
    detailsMode = mode == 2;
    delegate->compact = mode == 1;
    ui->listView->setVisible(!detailsMode);
    table->setVisible(detailsMode);
    browser->setDirection(detailsMode ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    folders->setMaximumSize(detailsMode ? 185 : QWIDGETSIZE_MAX, detailsMode ? QWIDGETSIZE_MAX : 180);
    ui->splitter->setOrientation(detailsMode ? Qt::Vertical : Qt::Horizontal);
    vm_details->setTableView(detailsMode ? table : nullptr);
    updateDetailsPane();
    if (detailsMode)
        ui->splitter->setSizes(tableSizes);
    else if (wasDetails)
        ui->splitter->setSizes(listSizes);
    ui->listView->doItemsLayout();
    if (table->currentIndex().isValid()) {
        const auto current = table->currentIndex().sibling(table->currentIndex().row(), 0);
        machineView()->setCurrentIndex(current);
        machineView()->scrollTo(current);
    }
}

void
VMManagerMain::updateDetailsPane()
{
    const bool inTable = detailsMode && ui->pages->currentIndex() == 0;
    const bool expanded = showDetails->isChecked();
    showDetails->setEnabled(inTable);
    detailsToggle->setVisible(inTable);
    detailsToggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
    detailsToggle->setToolTip(expanded ? tr("Hide machine details") : tr("Show machine details"));

    if (inTable && !expanded) {
        if (!ui->pages->isHidden()) {
            ui->pages->hide();
            vm_details->reset();
        }
    } else if (ui->pages->isHidden()) {
        if (currentSelectionIsValid())
            vm_details->updateData(selected_sysconfig);
        ui->pages->show();
        if (detailsMode)
            ui->splitter->setSizes(tableSizes);
    }
}

void
VMManagerMain::rebuildGroups()
{
    const QSignalBlocker block(folders);
    QStringList collapsed;
    for (QTreeWidgetItemIterator it(folders); *it; ++it) {
        if (!(*it)->isExpanded() && (*it)->childCount())
            collapsed.append((*it)->data(0, Qt::UserRole + 1).toString());
    }
    folders->clear();
    QTreeWidgetItem *selected = nullptr;
    auto add = [&](QTreeWidgetItem *parent, const QString &name, Filter::Scope scope, const QString &path, const QIcon &icon) {
        auto *item = new QTreeWidgetItem(parent, {name});
        item->setIcon(0, icon);
        item->setData(0, Qt::UserRole, int(scope));
        item->setData(0, Qt::UserRole + 1, path);
        if (scope == proxy_model->scope() && path == proxy_model->folder())
            selected = item;
        item->setExpanded(!collapsed.contains(path));
        return item;
    };
    auto *root = folders->invisibleRootItem();
    auto *all = add(root, tr("All machines"), Filter::All, {}, QIcon(EMU_ICON_PATH));
    add(root, tr("Favourites"), Filter::Starred, {}, QIcon(":/menuicons/qt/icons/vm_favourite.ico"));
    auto *recent = add(root, tr("Recently used"), Filter::Recent, {}, QIcon(":/menuicons/qt/icons/vm_recent.ico"));
    recent->setToolTip(0, tr("Machines started in the last 30 days"));
    add(root, tr("Ungrouped"), Filter::Ungrouped, {}, QIcon(":/menuicons/qt/icons/vm_ungrouped.ico"));
    const QIcon groupIcon(":/menuicons/qt/icons/vm_group.ico");
    QHash<QString, QTreeWidgetItem *> groups;
    groupNames.sort(Qt::CaseInsensitive);
    for (const auto &name : groupNames) {
        QString path;
        auto *parent = root;
        for (const auto &part : name.split('/')) {
            if (part.isEmpty())
                continue;
            path = path.isEmpty() ? part : path + '/' + part;
            if (!groups.contains(path))
                groups[path] = add(parent, part, Filter::InGroup, path, groupIcon);
            parent = groups.value(path);
        }
    }
    folders->setCurrentItem(selected ? selected : all);
}

void
VMManagerMain::filterGroup(QTreeWidgetItem *item)
{
    if (!item)
        return;
    const auto scope = Filter::Scope(item->data(0, Qt::UserRole).toInt());
    proxy_model->setScope(scope, item->data(0, Qt::UserRole + 1).toString());
    if (scope == Filter::Recent)
        table->sortByColumn(Model::Used, Qt::DescendingOrder);
    if (!machineView()->currentIndex().isValid() && proxy_model->rowCount())
        machineView()->setCurrentIndex(proxy_model->index(0, 0));
}

void
VMManagerMain::editGroup(const QString &path, bool rename)
{
    const auto parent = rename ? path.left(qMax(0, int(path.lastIndexOf('/')))) : path;
    const auto text = QInputDialog::getText(this, rename ? tr("Rename group") : tr("New group"),
        tr("Group name:"), QLineEdit::Normal, rename ? path.section('/', -1) : QString()).trimmed();
    if (text.isEmpty() || (rename && text == path.section('/', -1)))
        return;
    const QString name = parent.isEmpty() ? text : parent + '/' + text;
    if (text.contains('/') || groupNames.contains(name, Qt::CaseInsensitive)) {
        QMessageBox::information(this, tr("Group name"), tr("Choose a unique name without a slash."));
        return;
    }
    if (!rename)
        findChild<QToolButton *>("groupToggle")->setChecked(true);
    replaceGroup(rename ? path : QString(), name);
}

void
VMManagerMain::replaceGroup(const QString &oldName, const QString &newName)
{
    if (oldName.isEmpty()) {
        groupNames.append(newName);
    } else {
        const auto belongs = [&oldName](const QString &g) { return g == oldName || g.startsWith(oldName + '/'); };
        const auto replacement = [&](const QString &g) { return newName.isEmpty() ? QString() : newName + g.mid(oldName.size()); };
        if (belongs(proxy_model->folder()))
            folders->setCurrentItem(folders->topLevelItem(0));
        for (auto &g : groupNames)
            if (belongs(g))
                g = replacement(g);
        groupNames.removeAll(QString());
        for (int i = 0; i < vm_model->rowCount({}); ++i) {
            auto *vm = vm_model->getConfigObjectForIndex(vm_model->index(i));
            if (belongs(vm->group))
                vm->setOrganisation(replacement(vm->group), vm->favourite, vm->pinned);
        }
    }
    savePreference("machine_groups", groupNames);
    rebuildGroups();
}

void
VMManagerMain::addOrganisationActions(QMenu &menu, VMManagerSystem *vm)
{
    auto *favourite = menu.addAction(tr("Favourite"));
    favourite->setCheckable(true);
    favourite->setChecked(vm->favourite);
    connect(favourite, &QAction::triggered, vm, [vm](bool checked) {
        vm->setOrganisation(vm->group, checked, vm->pinned);
    });
    auto *pin = menu.addAction(tr("Pin to top"));
    pin->setCheckable(true);
    pin->setChecked(vm->pinned);
    connect(pin, &QAction::triggered, vm, [vm](bool checked) {
        vm->setOrganisation(vm->group, vm->favourite, checked);
    });
    auto *move = menu.addMenu(QIcon(":/menuicons/qt/icons/vm_groups.ico"), tr("Move to group"));
    auto targets = groupNames;
    targets.prepend(QString());
    for (const auto &path : targets) {
        auto *action = move->addAction(path.isEmpty() ? tr("Ungrouped") : QString(path).replace("&", "&&"));
        action->setCheckable(true);
        action->setChecked(path == vm->group);
        connect(action, &QAction::triggered, vm, [vm, path] {
            vm->setOrganisation(path, vm->favourite, vm->pinned);
        });
    }
    move->addSeparator();
    move->addAction(QIcon(":/menuicons/qt/icons/new_group.ico"), tr("New group…"), vm, [this, vm] {
        const auto before = groupNames;
        editGroup({}, false);
        for (const auto &path : groupNames) {
            if (!before.contains(path))
                vm->setOrganisation(path, vm->favourite, vm->pinned);
        }
    });
    menu.addSeparator();
}

void
VMManagerMain::revealMachine(const QModelIndex &source)
{
    if (!proxy_model->mapFromSource(source).isValid() && folders)
        folders->setCurrentItem(folders->topLevelItem(0));
    if (!proxy_model->mapFromSource(source).isValid())
        ui->searchBar->clear();
}
