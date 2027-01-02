#include "ui_qt_busdevicelist.h"
#include "qt_busdevicelist.hpp"
#include "qt_util.hpp"

#include <QApplication>
#include <QDesktopServices>
#include <QFrame>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QUrl>

extern "C" {
#include <86box/86box.h>
#include <86box/video.h>
#include <86box/machine.h>
#include <86box/pci.h>
#include <86box/mca.h>
#include <86box/eisa.h>
#include <86box/plat.h>
}

#ifdef Q_OS_WINDOWS
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#    include <shellapi.h>
#else
#    include <QProcess>
#endif

/* The number of characters of the bus name a line starts with. */
static constexpr int PrefixRole = Qt::UserRole;

/* The address of the page a line's configuration file can be downloaded
   from, on MCA and EISA lines only. */
static constexpr int FileUrlRole = Qt::UserRole + 1;

/* Draws the bus name a line starts with in bold and the rest of the line in
   the normal font; the item text itself stays plain. Right-to-left layouts
   are drawn plain. */
class BusPrefixDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        int prefix_len = index.data(PrefixRole).toInt();

        if ((prefix_len <= 0) || (option.direction == Qt::RightToLeft)) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);

        const QWidget *widget = opt.widget;
        QStyle        *style  = widget ? widget->style() : QApplication::style();
        QString        text   = opt.text;
        QRect          rect   = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget);

        /* The background, selection and focus frame, without the text. */
        opt.text.clear();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);

        /* The same margins and colours the style draws item text with. */
        int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, widget) + 1;
        rect.adjust(margin, 0, -margin, 0);

        QPalette::ColorGroup group = (opt.state & QStyle::State_Enabled) ? QPalette::Normal : QPalette::Disabled;
        if ((group == QPalette::Normal) && !(opt.state & QStyle::State_Active))
            group = QPalette::Inactive;

        QFont bold = opt.font;
        bold.setBold(true);

        QString prefix = text.left(prefix_len);
        int     flags  = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine;

        painter->save();
        painter->setPen(opt.palette.color(group, (opt.state & QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text));
        painter->setFont(bold);
        painter->drawText(rect, flags, prefix);
        rect.setLeft(rect.left() + QFontMetrics(bold).horizontalAdvance(prefix));
        painter->setFont(opt.font);
        painter->drawText(rect, flags, opt.fontMetrics.elidedText(text.mid(prefix_len), opt.textElideMode, rect.width()));
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize size       = QStyledItemDelegate::sizeHint(option, index);
        int   prefix_len = index.data(PrefixRole).toInt();

        /* Make room for the bold bus name being wider. */
        if (prefix_len > 0) {
            QFont bold = option.font;
            bold.setBold(true);

            QString prefix = index.data(Qt::DisplayRole).toString().left(prefix_len);
            size.rwidth() += QFontMetrics(bold).horizontalAdvance(prefix) - QFontMetrics(option.font).horizontalAdvance(prefix);
        }

        return size;
    }
};

static QString
pci_type_name(uint8_t type)
{
    switch (type) {
        case PCI_CARD_NORTHBRIDGE:
            return QObject::tr("Host bridge");
        case PCI_CARD_NORTHBRIDGE_SEC:
            return QObject::tr("Second host bridge");
        case PCI_CARD_AGPBRIDGE:
            return QObject::tr("AGP bridge");
        case PCI_CARD_SOUTHBRIDGE:
            return QObject::tr("ISA/LPC bridge");
        case PCI_CARD_SOUTHBRIDGE_IDE:
            return QObject::tr("IDE controller");
        case PCI_CARD_SOUTHBRIDGE_PMU:
            return QObject::tr("Power management");
        case PCI_CARD_SOUTHBRIDGE_USB:
            return QObject::tr("USB controller");
        case PCI_CARD_AGP:
            return QObject::tr("AGP card");
        case PCI_CARD_NORMAL:
            return QObject::tr("Add-in card");
        case PCI_CARD_VIDEO:
            return QObject::tr("Video card");
        case PCI_CARD_HANGUL:
            return QObject::tr("Hangul card");
        case PCI_CARD_IDE:
            return QObject::tr("IDE card");
        case PCI_CARD_SCSI:
            return QObject::tr("SCSI card");
        case PCI_CARD_SOUND:
            return QObject::tr("Sound card");
        case PCI_CARD_MODEM:
            return QObject::tr("Modem");
        case PCI_CARD_NETWORK:
            return QObject::tr("Network card");
        case PCI_CARD_UART:
            return QObject::tr("Serial card");
        case PCI_CARD_USB:
            return QObject::tr("USB card");
        case PCI_CARD_FIREWIRE:
            return QObject::tr("FireWire card");
        case PCI_CARD_BRIDGE:
            return QObject::tr("PCI bridge");
        case PCI_CARD_CARDBUS:
            return QObject::tr("CardBus card");
        default:
            return QObject::tr("Unknown");
    }
}

/* Opens an address in the system browser exactly as written. QUrl, and so
   QDesktopServices, decodes every percent-encoded unreserved character, which
   turns the "%2D" of a text fragment into a "-" browsers reject there. */
static void
open_url_verbatim(const QString &url)
{
#ifdef Q_OS_WINDOWS
    if ((INT_PTR) ShellExecuteW(nullptr, L"open", (LPCWSTR) url.utf16(), nullptr, nullptr, SW_SHOWNORMAL) > 32)
        return;
#elif defined(Q_OS_MACOS)
    if (QProcess::startDetached(QStringLiteral("open"), { url }))
        return;
#else
    if (QProcess::startDetached(QStringLiteral("xdg-open"), { url }))
        return;
#endif

    QDesktopServices::openUrl(QUrl(url));
}

/* A horizontal rule that cannot be selected, between buses. */
static void
add_separator(QListWidget *list)
{
    auto *line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);

    auto *separator = new QListWidgetItem;
    separator->setSizeHint(QSize(0, line->sizeHint().height()));
    separator->setFlags(Qt::NoItemFlags);
    list->addItem(separator);
    list->setItemWidget(separator, line);
}

/* Where an interrupt pin of the card in a slot goes, or an empty string when
   the slot does not say: a pin the slot does not wire up, or an on-board
   function the chipset routes internally. */
static QString
pci_pin_target(int slot, uint8_t pin, uint8_t routing)
{
    if (routing == 0x00)
        return QString();

    if (routing >= PCI_DIRQ_BASE)
        return QString::asprintf("IRQ %u (direct)", routing & 0x0f);

    if (routing >= PCI_IIRQ_BASE)
        return QStringLiteral("chipset internal PIRQ");

    if (routing <= PCI_IRQS_NUM) {
        QChar   pirq('A' + (routing - 1));
        uint8_t irq = pci_get_irq_line(slot, PCI_INTA + pin);

        if (irq == 0xff)
            return QStringLiteral("PIRQ %1 (not routed)").arg(pirq);

        return QStringLiteral("PIRQ %1 → IRQ %2").arg(pirq).arg(irq);
    }

    return QString();
}

static int
add_pci_devices(QListWidget *list, const QString &prefix)
{
    int shown = 0;

    for (int i = 0; i < pci_get_nr_slots(); i++) {
        uint8_t bus;
        uint8_t dev;
        uint8_t type;
        uint8_t irq_routing[PCI_INT_PINS_NUM];

        if (!pci_get_slot_info(i, &bus, &dev, &type, irq_routing, nullptr, nullptr))
            continue;

        /* The device may know its own name; fall back to the slot type. */
        const char *device_name = pci_get_slot_device_name(i);
        QString     kind        = device_name ? QString::fromUtf8(device_name) : pci_type_name(type);
        uint8_t     slot_number = pci_get_slot_number(i);

        /* Add-in slots are numbered in the order the machine registers them,
           which is the order they are printed on the board; on-board devices
           carry no number and are marked as such. */
        QString location = slot_number ? QString::asprintf("Slot %u", slot_number) : QStringLiteral("Onboard");

        /* One line per function the card implements, the way the guest finds
           them: function 0 always, functions 1 to 7 only on a multi-function
           card, and only those that answer with a vendor ID. */
        int nr_funcs = (pci_get_slot_config(i, 0, 0x0e) & 0x80) ? 8 : 1;

        for (int func = 0; func < nr_funcs; func++) {
            uint16_t vendor = pci_get_slot_config(i, func, 0x00) | (pci_get_slot_config(i, func, 0x01) << 8);
            uint16_t device = pci_get_slot_config(i, func, 0x02) | (pci_get_slot_config(i, func, 0x03) << 8);

            /* A CardBus bridge's empty socket answers with no vendor at all. */
            if (((func > 0) || (type == PCI_CARD_CARDBUS)) && (vendor == 0xffff))
                continue;

            QString line = prefix
                           + QString::asprintf("%s (%02X:%02X.%d): %04X:%04X (%s)",
                                               location.toUtf8().constData(), bus, dev, func,
                                               vendor, device, kind.toUtf8().constData());

            /* The interrupt pin is the one the function reports in its
               Interrupt Pin register; a function that uses none reports 0. */
            uint8_t pin = pci_get_slot_config(i, func, 0x3d);

            if ((pin >= 1) && (pin <= PCI_INT_PINS_NUM)) {
                QString target = pci_pin_target(i, pin - 1, irq_routing[pin - 1]);

                line += QStringLiteral("    INT%1").arg(QChar('A' + pin - 1));
                if (!target.isEmpty())
                    line += QStringLiteral(" → %1").arg(target);
            }

            list->addItem(line);
            shown++;
        }
    }

    return shown;
}

static int
add_mca_devices(QListWidget *list, const QString &prefix)
{
    int shown = 0;

    for (int i = 0; i < mca_get_nr_cards(); i++) {
        uint32_t deviceId = (mca_read_index(0x00, i) | (mca_read_index(0x01, i) << 8));
        if (deviceId != 0xFFFF) {
            QString hexRepresentation = QString::asprintf("%04X", deviceId);
            auto   *item              = new QListWidgetItem(prefix + QString("Slot %1: 0x%2 (@%3.ADF)").arg(i + 1).arg(hexRepresentation, hexRepresentation));

            /* The ADF collection lists the file as "@XXXX.ADF - <name>"; the
               text fragment jumps to that entry. Not built with arg(), which
               would take the escaped dash for a placeholder. */
            item->setData(FileUrlRole, QStringLiteral("https://www.ardent-tool.com/adapters/ADF.html#:~:text=@")
                                           + hexRepresentation + QStringLiteral(".ADF,-%2D"));
            list->addItem(item);
            shown++;
        }
    }

    return shown;
}

static int
add_eisa_devices(QListWidget *list, const QString &prefix)
{
    uint8_t nr    = eisa_slots_present();
    int     shown = 0;

    if (nr == 0)
        return 0;

    for (int slot = 0; slot <= nr; slot++) {
        if (!eisa_slot_occupied((uint8_t) slot))
            continue;

        uint8_t id[4];
        for (int i = 0; i < 4; i++)
            id[i] = eisa_slot_id((uint8_t) slot, (uint8_t) i);

        char id_text[8];
        eisa_id_string(id, id_text);

        QString id_str = QString::fromLatin1(id_text);
        QString name   = (slot == 0) ? QStringLiteral("System board")
                                     : QStringLiteral("Slot %1").arg(slot);
        QString cfg    = QStringLiteral("!%1.CFG").arg(id_str);

        auto *item = new QListWidgetItem(prefix
                                         + QString("%1: %2 (%3)")
                                               .arg(name)
                                               .arg(id_str)
                                               .arg(cfg));

        /* The text fragment jumps to the entry of the CFG collection where
           the ID follows "EISA:". */
        item->setData(FileUrlRole, QStringLiteral("http://web.archive.org/web/20250402190137/http://66.113.161.23/~mR_Slug/EISA/#:~:text=EISA%3A-,")
                                       + id_str);
        list->addItem(item);
        shown++;
    }

    return shown;
}

BusDeviceList::BusDeviceList(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::BusDeviceList)
{
    ui->setupUi(this);

    /* One group of lines per expansion bus the machine has, in the order of
       this table; a machine can have more than one (PCI + EISA, PCI + MCA).
       Every line starts with the bus name, drawn in bold, so the groups need
       no headings; a horizontal rule separates them. */
    struct {
        uintptr_t   bus_flags;
        const char *name;
        int         (*add)(QListWidget *list, const QString &prefix);
    } buses[] = {
        { MACHINE_BUS_PCI,  "PCI",  add_pci_devices  },
        { MACHINE_BUS_MCA,  "MCA",  add_mca_devices  },
        { MACHINE_BUS_EISA, "EISA", add_eisa_devices },
    };
    QListWidget *list   = ui->listWidget;
    int          groups = 0;

    list->setItemDelegate(new BusPrefixDelegate(list));

    startblit();

    for (const auto &bus : buses) {
        if (!machine_has_bus(machine, bus.bus_flags))
            continue;

        if (groups > 0)
            add_separator(list);

        QString prefix = QStringLiteral("%1: ").arg(QLatin1String(bus.name));
        int     first  = list->count();

        if (bus.add(list, prefix) == 0) {
            auto *none = new QListWidgetItem(prefix + tr("No devices."));
            none->setFlags(Qt::NoItemFlags);
            list->addItem(none);
        }

        /* The bus name and its colon are bold. */
        for (int i = first; i < list->count(); i++)
            list->item(i)->setData(PrefixRole, prefix.length() - 1);

        groups++;
    }

    /* The download button is there only while an MCA or EISA line is
       selected. */
    QPushButton *download = ui->downloadButton;

    download->setVisible(false);
    connect(list, &QListWidget::itemSelectionChanged, this, [list, download] {
        QList<QListWidgetItem *> selected = list->selectedItems();

        download->setVisible(!selected.isEmpty() && !selected.first()->data(FileUrlRole).toString().isEmpty());
    });
    connect(download, &QPushButton::clicked, this, [list] {
        QList<QListWidgetItem *> selected = list->selectedItems();

        if (!selected.isEmpty()) {
            QString url = selected.first()->data(FileUrlRole).toString();
            if (!url.isEmpty())
                open_url_verbatim(url);
        }
    });

    util::resizeDialogToList(this, list);

    endblit();
}

BusDeviceList::~BusDeviceList()
{
    delete ui;
}
