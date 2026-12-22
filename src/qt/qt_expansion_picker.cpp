/*
 * 86Box    Expansion card selection and preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_picker.hpp"
#include "qt_expansion_controls.hpp"
#include "qt_card_preview.hpp"
#include "qt_settingsdisplay.hpp"

#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <algorithm>

extern "C" {
#include <86box/device.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/postcard.h>
#include <86box/timer.h>
#include <86box/video.h>
}

namespace Expansion {
QIcon
settingsIcon(const QString &name)
{
    if (name.startsWith(":/"))
        return QIcon(name);
    return QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(name));
}

static QString
cardModelId(const QString &id)
{
    if (id != voodoo_device.internal_name)
        return id;
    const auto *type = config_get_string(voodoo_device.name, "type", nullptr);
    return type && *type ? QString::fromUtf8(type) : id;
}

// Match the instance numbers used by the Display and Sound pages.
// Browsing cards must not create or migrate configuration sections.
CardArt::Model
configuredCard(const Expansion::CardArt::Library &library,
               const QString &id, const QByteArray &binding,
               const device_t *device, const SettingsDisplay *display)
{
    auto model = library.resolve(cardModelId(id));
    if (model.diagnostic)
        model.postCode = postcard_display_code();
    const auto keys = model.keys();
    if (keys.isEmpty() || !device || !device->config)
        return model;
    int instance = 0;
    if (const auto *control = cardBinding(binding)) {
        if (control->kind == CardKind::Sound)
            instance = control->instance;
        else if (control->kind == CardKind::Video)
            instance = display ? display->configInstance(device, control->instance) : control->instance;
    }
    QByteArray section(device->name);
    if (instance)
        section += " #" + QByteArray::number(instance);
    for (auto *option = device->config; option->type != CONFIG_END; ++option) {
        const auto key = QString::fromUtf8(option->name);
        if (!keys.contains(key))
            continue;
        int       value = option->default_int;
        const int type  = option->type & CONFIG_TYPE_MASK;
        if (type == CONFIG_HEX16)
            value = config_get_hex16(section.data(), const_cast<char *>(option->name), value);
        else if (type == CONFIG_HEX20)
            value = config_get_hex20(section.data(), const_cast<char *>(option->name), value);
        else if (type == CONFIG_BIOS) {
            const auto *name = config_get_string(section.constData(), option->name, const_cast<char *>(option->default_string));
            value            = Expansion::CardArt::biosMemory(QString::fromUtf8(name));
        } else
            value = config_get_int(section.constData(), option->name, value);
        model.setOption(key, value);
    }
    return model;
}

class CardRowItem final : public QTreeWidgetItem {
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const auto *tw   = treeWidget();
        const int   col  = tw ? tw->sortColumn() : 0;
        const bool  desc = tw && tw->header()->sortIndicatorOrder() == Qt::DescendingOrder;
        if (col == 2) {
            const int a = data(2, Qt::UserRole).toInt();
            const int b = other.data(2, Qt::UserRole).toInt();
            if ((a == 0) != (b == 0))
                return desc ? (a == 0) : (b == 0);
            if (a != b)
                return a < b;
        } else if (col == 1) {
            const QString a = text(1);
            const QString b = other.text(1);
            if (a.isEmpty() != b.isEmpty())
                return desc ? a.isEmpty() : b.isEmpty();
            const int cmp = a.localeAwareCompare(b);
            if (cmp != 0)
                return cmp < 0;
        } else {
            const int cmp = text(col).localeAwareCompare(other.text(col));
            if (cmp != 0)
                return cmp < 0;
        }
        return text(0).localeAwareCompare(other.text(0)) < 0;
    }
};

CardPicker::CardPicker(QWidget *parent, const QVector<CardChoice> &cards, const QString &slot,
                       const QString &current, const SettingsDisplay *display)
    : QDialog(parent)
    , choices(cards)
    , display(display)
    , replacing(!current.isEmpty())
{
    setWindowTitle(replacing ? tr("Change card") : tr("Add card"));
    setWindowIcon(settingsIcon("isa_memory"));
    setObjectName("expansionPicker");
    resize(840, 510);
    auto *page = new QVBoxLayout(this);
    auto *top  = new QLabel(slot);
    QFont bold = top->font();
    bold.setBold(true);
    top->setFont(bold);
    page->addWidget(top);
    if (replacing)
        page->addWidget(new QLabel(tr("Installed: %1").arg(current)));
    auto *line = new QHBoxLayout;
    categories = new QListWidget;
    categories->setObjectName("expansionCategories");
    categories->setMinimumWidth(170);
    categories->setMaximumWidth(195);
    categories->setIconSize(QSize(20, 20));
    categories->setSpacing(1);
    auto *sidebar = new QVBoxLayout;
    sidebar->addWidget(categories, 1);
    thumbnail = new Expansion::CardArt::Preview;
    sidebar->addWidget(thumbnail);
    placeholder = new QLabel(tr("Preview unavailable"));
    placeholder->setFixedHeight(thumbnail->height());
    placeholder->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    placeholder->setAlignment(Qt::AlignCenter);
    placeholder->setWordWrap(true);
    placeholder->setEnabled(false);
    sidebar->addWidget(placeholder);
    line->addLayout(sidebar);
    auto *items = new QVBoxLayout;
    role        = new QComboBox;
    role->setObjectName("expansionVideoRole");
    role->hide();
    items->addWidget(role);
    auto *filterBar = new QHBoxLayout;
    search          = new QLineEdit;
    search->setObjectName("expansionSearch");
    search->setPlaceholderText(tr("Search cards, manufacturer, year…"));
    search->setClearButtonEnabled(true);
    vendorFilter = new QComboBox;
    vendorFilter->setObjectName("expansionVendorFilter");
    vendorFilter->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    vendorFilter->setMinimumContentsLength(14);
    auto *sortMode = new QComboBox;
    sortMode->setObjectName("expansionSortMode");
    sortMode->addItem(tr("Sort: Card (A–Z)"), 0);
    sortMode->addItem(tr("Sort: Card (Z–A)"), 1);
    sortMode->addItem(tr("Sort: Manufacturer"), 2);
    sortMode->addItem(tr("Sort: Year (oldest)"), 3);
    sortMode->addItem(tr("Sort: Year (newest)"), 4);
    sortMode->addItem(tr("Sort: Interface"), 5);
    filterBar->addWidget(search, 1);
    filterBar->addWidget(vendorFilter);
    filterBar->addWidget(sortMode);
    items->addLayout(filterBar);
    list = new QTreeWidget;
    list->setObjectName("expansionCompatibleCards");
    list->setRootIsDecorated(false);
    list->setAlternatingRowColors(true);
    list->setUniformRowHeights(true);
    list->setHeaderLabels({ tr("Card"), tr("Manufacturer"), tr("Year"), tr("Interface") });
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    list->setSortingEnabled(true);
    list->sortItems(0, Qt::AscendingOrder);
    items->addWidget(list, 1);
    empty = new QLabel(choices.isEmpty() ? tr("No cards available for this slot.") : tr("No matching cards."));
    empty->setWordWrap(true);
    items->addWidget(empty);
    line->addLayout(items, 1);
    page->addLayout(line, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    apply         = buttons->addButton(replacing ? tr("Change card") : tr("Add card"), QDialogButtonBox::AcceptRole);
    apply->setObjectName("expansionApply");
    if (replacing) {
        auto *remove = buttons->addButton(tr("Remove card"), QDialogButtonBox::DestructiveRole);
        remove->setObjectName("expansionRemove");
        connect(remove, &QPushButton::clicked, this, [this] {
            choice = RemoveCard;
            accept();
        });
    }
    page->addWidget(buttons);
    QStringList groups;
    int         initial = 0;
    if (!choices.isEmpty()) {
        auto *allItem = new QListWidgetItem(settingsIcon("isa_memory"), tr("All categories"), categories);
        allItem->setSizeHint(QSize(0, fontMetrics().height() + 15));
    }
    for (const auto &c : choices) {
        if (!c.replacesPrimary.isEmpty() && graphics.isEmpty()) {
            graphics = c.category.id;
            role->addItem(tr("Additional graphics adapter"), false);
            role->addItem(tr("Replace primary · %1").arg(c.replacesPrimary), true);
        }
        if (!groups.contains(c.category.id)) {
            groups.append(c.category.id);
            auto *item = new QListWidgetItem(settingsIcon(c.category.icon), c.category.title, categories);
            item->setData(Qt::UserRole, c.category.id);
            item->setSizeHint(QSize(0, fontMetrics().height() + 15));
        }
        if (c.installed && replacing)
            initial = groups.indexOf(c.category.id) + 1;
    }
    if (!graphics.isEmpty() && std::none_of(choices.cbegin(), choices.cend(), [&](const CardChoice &c) {
            return c.category.id == graphics && c.replacesPrimary.isEmpty();
        })) {
        role->removeItem(0);
        role->setEnabled(false);
    }
    connect(sortMode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        static const struct {
            int           col;
            Qt::SortOrder order;
        } modes[] = {
            { 0, Qt::AscendingOrder  },
            { 0, Qt::DescendingOrder },
            { 1, Qt::AscendingOrder  },
            { 2, Qt::AscendingOrder  },
            { 2, Qt::DescendingOrder },
            { 3, Qt::AscendingOrder  }
        };
        if (idx >= 0 && idx < int(std::size(modes)))
            list->sortItems(modes[idx].col, modes[idx].order);
    });
    connect(list->header(), &QHeaderView::sortIndicatorChanged, this, [sortMode](int col, Qt::SortOrder order) {
        QSignalBlocker block(sortMode);
        int            idx = 0;
        if (col == 0)
            idx = order == Qt::DescendingOrder ? 1 : 0;
        else if (col == 1)
            idx = 2;
        else if (col == 2)
            idx = order == Qt::DescendingOrder ? 4 : 3;
        else if (col == 3)
            idx = 5;
        sortMode->setCurrentIndex(idx);
    });
    connect(list, &QTreeWidget::currentItemChanged, this, &CardPicker::updatePreview);
    connect(list, &QTreeWidget::itemActivated, this, [this] { if (apply->isEnabled()) apply->click(); });
    connect(search, &QLineEdit::textChanged, this, &CardPicker::refill);
    connect(vendorFilter, qOverload<int>(&QComboBox::currentIndexChanged), this, &CardPicker::refill);
    connect(role, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
        populateVendors();
        refill();
    });
    connect(categories, &QListWidget::currentRowChanged, this, [this] {
        QSignalBlocker block(role);
        role->setCurrentIndex(0);
        populateVendors();
        refill();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    if (choices.isEmpty()) {
        populateVendors();
        refill();
    } else {
        // The category view may have narrowed the picker to graphics with
        // only primary replacements. All categories omits those by design.
        categories->setCurrentRow(groups.size() == 1 ? 1 : initial);
    }
    search->setFocus();
}

bool
CardPicker::matchesCategory(const CardChoice &card) const
{
    const auto *selected = categories->currentItem();
    if (!selected)
        return false;
    const auto category = selected->data(Qt::UserRole).toString();
    if (category.isEmpty())
        return card.replacesPrimary.isEmpty();
    const bool primary = category == graphics && role->currentData().toBool();
    return category == card.category.id && primary == !card.replacesPrimary.isEmpty();
}

void
CardPicker::populateVendors()
{
    const QString previous = vendorFilter->currentData().toString();
    QSet<QString> vendors;
    for (const auto &c : choices) {
        if (!matchesCategory(c))
            continue;
        if (!c.manufacturer.isEmpty())
            vendors.insert(c.manufacturer);
    }
    QStringList sorted = vendors.values();
    std::sort(sorted.begin(), sorted.end(), [](const QString &a, const QString &b) {
        return a.localeAwareCompare(b) < 0;
    });
    QSignalBlocker block(vendorFilter);
    vendorFilter->clear();
    vendorFilter->addItem(tr("All manufacturers"), QString());
    for (const auto &v : sorted)
        vendorFilter->addItem(v, v);
    const int idx = vendorFilter->findData(previous);
    vendorFilter->setCurrentIndex(idx >= 0 ? idx : 0);
    vendorFilter->setEnabled(sorted.size() > 1);
}

void
CardPicker::updatePreview()
{
    auto *item = list->currentItem();
    choice     = item ? item->data(0, Qt::UserRole).toInt() : NoCard;
    if (choice >= 0) {
        const auto &card = choices[choice];
        thumbnail->showModel(configuredCard(thumbnail->catalogue(), card.id, card.binding, card.device, display), card.title);
    } else
        thumbnail->showModel({}, {});
    placeholder->setVisible(thumbnail->isHidden());
    apply->setEnabled(choice >= 0 && !(replacing && choices[choice].installed));
    apply->setDefault(true);
    const bool replacePrimary = choice >= 0 && !choices[choice].replacesPrimary.isEmpty();
    if (replacePrimary)
        apply->setText(tr("Replace primary"));
    else if (choice >= 0 && choices[choice].replacesInternal)
        apply->setText(tr("Replace internal FDC"));
    else
        apply->setText(replacing ? tr("Change card") : tr("Add card"));
    apply->setMinimumWidth(apply->sizeHint().width());
}

void
CardPicker::refill()
{
    QSignalBlocker block(list);
    list->clear();
    const auto *catItem  = categories->currentItem();
    const auto  category = catItem ? catItem->data(Qt::UserRole).toString() : QString();
    role->setVisible(!graphics.isEmpty() && category == graphics);
    const QString     vendor   = vendorFilter->currentData().toString();
    const QStringList tokens   = search->text().trimmed().split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
    QTreeWidgetItem  *selected = nullptr;
    list->setSortingEnabled(false);
    for (int i = 0; i < choices.size(); ++i) {
        const auto &c = choices[i];
        if (!matchesCategory(c))
            continue;
        if (!vendor.isEmpty() && c.manufacturer != vendor)
            continue;
        if (!tokens.isEmpty()) {
            const QString hay = c.title + " " + c.id + " " + c.manufacturer + " " + c.chipset + " " + (c.year ? QString::number(c.year) : QString()) + " " + c.bus + " " + c.category.title;
            if (std::any_of(tokens.cbegin(), tokens.cend(), [&](const QString &token) {
                    return !hay.contains(token, Qt::CaseInsensitive);
                }))
                continue;
        }
        const QString yearText = c.year ? QString::number(c.year) : QStringLiteral("—");
        auto         *row      = new CardRowItem(list, { c.title, c.manufacturer, yearText, c.bus });
        row->setData(0, Qt::UserRole, i);
        row->setData(2, Qt::UserRole, c.year);
        row->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        row->setSizeHint(0, QSize(0, fontMetrics().height() + 9));
        QStringList tip = { c.title };
        if (!c.manufacturer.isEmpty())
            tip.append(tr("Manufacturer: %1").arg(c.manufacturer));
        if (c.year)
            tip.append(tr("Year: %1").arg(c.year));
        if (!c.chipset.isEmpty())
            tip.append(tr("Chipset: %1").arg(c.chipset));
        if (category.isEmpty())
            tip.append(tr("Category: %1").arg(c.category.title));
        row->setToolTip(0, tip.join('\n'));
        if (c.installed) {
            row->setIcon(0, style()->standardIcon(QStyle::SP_DialogApplyButton));
            selected = row;
        }
    }
    list->setSortingEnabled(true);
    list->setCurrentItem(selected ? selected : list->topLevelItem(0));
    empty->setVisible(list->topLevelItemCount() == 0);
    updatePreview();
}

} // namespace Expansion
