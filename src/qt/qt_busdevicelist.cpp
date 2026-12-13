#include "ui_qt_busdevicelist.h"
#include "qt_busdevicelist.hpp"
#include "qt_util.hpp"

#include <QFrame>

extern "C" {
#include <86box/86box.h>
#include <86box/video.h>
#include <86box/machine.h>
#include <86box/pci.h>
#include <86box/mca.h>
#include <86box/eisa.h>
#include <86box/plat.h>
}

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
        case PCI_CARD_BRIDGE:
            return QObject::tr("PCI bridge");
        default:
            return QObject::tr("Unknown");
    }
}

/* A horizontal rule that cannot be selected, between PCI cards. */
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

static int
add_pci_devices(QListWidget *list)
{
    int shown = 0;

    for (int i = 0; i < pci_get_nr_slots(); i++) {
        uint8_t  bus;
        uint8_t  dev;
        uint8_t  type;
        uint8_t  irq_routing[PCI_INT_PINS_NUM];
        uint16_t vendor;
        uint16_t device;

        if (!pci_get_slot_info(i, &bus, &dev, &type, irq_routing, &vendor, &device))
            continue;

        /* The device number is what the guest sees at 0xCF8; bus + dev identify
           the card unambiguously even when two slots share a device number. */
        /* The device may know its own name; fall back to the slot type. */
        const char *device_name = pci_get_slot_device_name(i);
        QString     kind        = device_name ? QString::fromUtf8(device_name) : pci_type_name(type);
        uint8_t     slot_number = pci_get_slot_number(i);

        /* Add-in slots are numbered in the order the machine registers them,
           which is the order they are printed on the board; on-board devices
           carry no number and are marked as such. */
        QString card = slot_number ?
                           QString::asprintf("PCI Slot %u: Bus %u, device %u, %04X:%04X  (%s)",
                                             slot_number, bus, dev, vendor, device,
                                             kind.toUtf8().constData()) :
                           QString::asprintf("Onboard: Bus %u, device %u, %04X:%04X  (%s)",
                                             bus, dev, vendor, device,
                                             kind.toUtf8().constData());

        /* One line per wired interrupt pin, each repeating the card it belongs
           to; a pin the slot does not wire up is left out entirely. A card with
           no wired pin at all keeps a single line of its own. Cards are
           separated by a horizontal rule so the groups stay readable. */
        QStringList lines;

        for (int pin = 0; pin < PCI_INT_PINS_NUM; pin++) {
            uint8_t routing = irq_routing[pin];
            QString target;

            if (routing == 0x00)
                continue;

            if (routing >= PCI_DIRQ_BASE) {
                target = QString::asprintf("IRQ %u (direct)", routing & 0x0f);
            } else if (routing >= PCI_IIRQ_BASE) {
                target = QStringLiteral("chipset internal PIRQ");
            } else if (routing <= PCI_IRQS_NUM) {
                QChar   pirq('A' + (routing - 1));
                uint8_t irq = pci_get_irq_line(i, PCI_INTA + pin);
                if (irq == 0xff)
                    target = QStringLiteral("PIRQ %1 (not routed)").arg(pirq);
                else
                    target = QStringLiteral("PIRQ %1 → IRQ %2").arg(pirq).arg(irq);
            } else {
                continue;
            }

            lines.append(
                QStringLiteral("%1    INT%2 → %3").arg(card).arg(QChar('A' + pin)).arg(target));
        }

        if (lines.isEmpty())
            lines.append(card);

        if (shown > 0)
            add_separator(list);

        for (const QString &line : lines)
            list->addItem(line);

        shown++;
    }

    return shown;
}

static int
add_mca_devices(QListWidget *list)
{
    int shown = 0;

    for (int i = 0; i < mca_get_nr_cards(); i++) {
        uint32_t deviceId = (mca_read_index(0x00, i) | (mca_read_index(0x01, i) << 8));
        if (deviceId != 0xFFFF) {
            QString hexRepresentation = QString::asprintf("%04X", deviceId);
            list->addItem(QString("Slot %1: 0x%2 (@%3.ADF)").arg(i + 1).arg(hexRepresentation, hexRepresentation));
            shown++;
        }
    }

    return shown;
}

static int
add_eisa_devices(QListWidget *list)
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
                                     : QStringLiteral("EISA Slot %1").arg(slot);
        QString cfg    = QStringLiteral("!%1.CFG").arg(id_str);

        list->addItem(QString("%1: %2 (%3)")
                          .arg(name)
                          .arg(id_str)
                          .arg(cfg));
        shown++;
    }

    return shown;
}

BusDeviceList::BusDeviceList(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::BusDeviceList)
{
    ui->setupUi(this);

    /* One section per expansion bus the machine has, in the order of this
       table; a machine can have more than one (PCI + EISA, PCI + MCA). */
    struct {
        uintptr_t bus_flags;
        QString   title;
        QString   none;
        int       (*add)(QListWidget *list);
    } buses[] = {
        { MACHINE_BUS_PCI,  tr("PCI devices"),  tr("No PCI devices."),  add_pci_devices  },
        { MACHINE_BUS_MCA,  tr("MCA devices"),  tr("No MCA devices."),  add_mca_devices  },
        { MACHINE_BUS_EISA, tr("EISA devices"), tr("No EISA devices."), add_eisa_devices },
    };
    QListWidget *list     = ui->listWidget;
    int          sections = 0;

    startblit();

    for (const auto &bus : buses) {
        if (!machine_has_bus(machine, bus.bus_flags))
            continue;

        /* A blank row between sections, then the bus name in bold. The name
           takes no focus, but keeps the colour of an enabled row. */
        if (sections > 0) {
            auto *spacer = new QListWidgetItem;
            spacer->setFlags(Qt::NoItemFlags);
            list->addItem(spacer);
        }

        auto *header = new QListWidgetItem(bus.title);
        QFont font   = header->font();
        font.setBold(true);
        header->setFont(font);
        header->setForeground(list->palette().text());
        header->setFlags(Qt::NoItemFlags);
        list->addItem(header);

        if (bus.add(list) == 0) {
            auto *none = new QListWidgetItem(bus.none);
            none->setFlags(Qt::NoItemFlags);
            list->addItem(none);
        }

        sections++;
    }

    util::resizeDialogToList(this, list);

    endblit();
}

BusDeviceList::~BusDeviceList()
{
    delete ui;
}
