/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Joystick configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *          Marcos Alves
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2026 Marcos Alves
 */
#include "qt_machinestatus.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/cartridge.h>
#include <86box/cassette.h>
#include <86box/cdrom.h>
#include <86box/cdrom_interface.h>
#include <86box/cdrom_mke.h>
#include <86box/fdd.h>
#include <86box/lpt.h>
#include <86box/hdc.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/plat.h>
#include <86box/machine.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/pcmcia.h>
#include <86box/ui.h>
#include <86box/indicator.h>
#include <86box/config.h>
#include <86box/board_led.h>
#include <86box/char_courier.h>
#include <86box/runctl.h>

extern volatile int fdcinited;
extern int          is_dynarec_active(void);
};

#include <QIcon>
#include <QPicture>
#include <QLabel>
#include <QTimer>
#include <QStatusBar>
#include <QMenu>
#include <QPainter>
#include <QScreen>

#include "qt_mediamenu.hpp"
#include "qt_mainwindow.hpp"
#include "qt_soundgain.hpp"
#include "qt_preferences.hpp"
#include "qt_iconindicators.hpp"
#include "qt_pccard_menu.hpp"

#include <array>
#include <vector>

extern MainWindow *main_window;

static bool sbar_initialized = false;

namespace {
struct PixmapSetActive {
    QPixmap normal;
    QPixmap active;
    QPixmap write_active;
    QPixmap read_write_active;
    void    load(const QIcon &icon);
};
struct PixmapSetDisabled {
    QPixmap normal;
    QPixmap disabled;
    void    load(const QIcon &icon);
};
struct PixmapSetEmpty {
    QPixmap normal;
    QPixmap empty;
    void    load(const QIcon &icon);
};
struct PixmapSetEmptyActive {
    QPixmap normal;
    QPixmap active;
    QPixmap record;
    QPixmap play;
    QPixmap pause;
    QPixmap play_active;
    QPixmap pause_active;
    QPixmap empty;
    QPixmap empty_active;
    QPixmap write_active;
    QPixmap record_write_active;
    QPixmap read_write_active;
    QPixmap empty_write_active;
    QPixmap empty_read_write_active;
    QPixmap wp;
    QPixmap wp_active;
    void    load(const QIcon &icon);
};
struct Pixmaps {
    PixmapSetEmpty       cartridge;
    PixmapSetEmptyActive cassette;
    PixmapSetEmptyActive floppy_disabled;
    PixmapSetEmptyActive floppy_525;
    PixmapSetEmptyActive floppy_35;
    PixmapSetEmptyActive cdrom;
    PixmapSetEmptyActive cdr;
    PixmapSetEmptyActive cdrw;
    PixmapSetEmptyActive dvdrom;
    PixmapSetEmptyActive dvdram;
    PixmapSetEmptyActive pd;
    PixmapSetEmptyActive hd_dvdrom;
    PixmapSetEmptyActive bdrom;
    PixmapSetEmptyActive rdisk_disabled;
    PixmapSetEmptyActive rdisk;
    PixmapSetEmptyActive zip;
    PixmapSetEmptyActive jaz;
    PixmapSetEmptyActive syquest;
    PixmapSetEmptyActive mo;
    PixmapSetEmptyActive tape;
    PixmapSetEmptyActive md;
    PixmapSetActive      hd;
    PixmapSetEmptyActive net;
    PixmapSetEmpty       usb[USB_SLOTS];
    PixmapSetEmpty       usb_flash;
    PixmapSetEmpty       usb_port;
    PixmapSetActive      usb_active;
    PixmapSetDisabled    sound;
    PixmapSetDisabled    dynarec;
    PixmapSetDisabled    pccard;
};

struct StateActive {
    std::unique_ptr<QLabel> label;
    PixmapSetActive        *pixmaps      = nullptr;
    bool                    active       = false;
    bool                    write_active = false;

    void setActive(bool b)
    {
        if (!label || b == active)
            return;
        active = b;

        refresh();
    }

    void setWriteActive(bool b)
    {
        if (!label || b == write_active)
            return;

        write_active = b;
        refresh();
    }

    void refresh()
    {
        if (!label)
            return;
        if (active && write_active)
            label->setPixmap(pixmaps->read_write_active);
        else
            label->setPixmap(write_active ? pixmaps->write_active : (active ? pixmaps->active : pixmaps->normal));
    }
};
struct StateEmpty {
    std::unique_ptr<QLabel> label;
    PixmapSetEmpty         *pixmaps = nullptr;
    bool                    empty   = false;

    void setEmpty(bool e)
    {
        if (!label || e == empty)
            return;
        empty = e;

        refresh();
    }

    void refresh()
    {
        if (!label)
            return;
        label->setPixmap(empty ? pixmaps->empty : pixmaps->normal);
    }
};
struct StateEmptyActive {
    std::unique_ptr<QLabel> label;
    PixmapSetEmptyActive   *pixmaps      = nullptr;
    bool                    empty        = false;
    bool                    active       = false;
    bool                    write_active = false;
    bool                    wp           = false;
    bool                    play         = false;
    bool                    pause        = false;
    bool                    record       = false;

    void setRecord(bool b)
    {
        if (!label || b == record)
            return;

        record = b;
        refresh();
    }

    void setPlay(bool b)
    {
        if (!label || b == play)
            return;

        play = b;
        refresh();
    }

    void setPause(bool b)
    {
        if (!label || b == pause)
            return;

        pause = b;
        refresh();
    }

    void setActive(bool b)
    {
        if (!label || b == active)
            return;

        active = b;
        refresh();
    }
    void setWriteActive(bool b)
    {
        if (!label || b == write_active)
            return;

        write_active = b;
        refresh();
    }
    void setEmpty(bool b)
    {
        if (!label || b == empty)
            return;

        empty = b;
        refresh();
    }
    void setWriteProtected(bool b)
    {
        if (!label || b == wp)
            return;

        wp = b;
        refresh();
    }
    void refresh()
    {
        if (!label)
            return;
        if (empty) {
            if (active && write_active)
                label->setPixmap(pixmaps->empty_read_write_active);
            else
                label->setPixmap(write_active ? pixmaps->empty_write_active : (active ? pixmaps->empty_active : pixmaps->empty));
        } else {
            if (wp && !(play || pause))
                label->setPixmap(active ? pixmaps->wp_active : pixmaps->wp);
            else if (active && write_active && !wp)
                label->setPixmap(pixmaps->read_write_active);
            else if (record && !active && !wp)
                label->setPixmap(write_active ? pixmaps->record_write_active : pixmaps->record);
            else if ((play || pause) && !write_active)
                label->setPixmap(play ? (active ? pixmaps->play_active : pixmaps->play) : (active ? pixmaps->pause_active : pixmaps->pause));
            else
                label->setPixmap(write_active ? pixmaps->write_active : (active ? pixmaps->active : pixmaps->normal));
        }
    }
};

static QSize pixmap_size(16, 16);

void
PixmapSetEmpty::load(const QIcon &icon)
{
    normal = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, None);
    empty  = getIconWithIndicator(icon, pixmap_size, QIcon::Disabled, None);
}

void
PixmapSetActive::load(const QIcon &icon)
{
    normal = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, None);
    active = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, Active);

    write_active      = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, WriteActive);
    read_write_active = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, ReadWriteActive);
}

void
PixmapSetDisabled::load(const QIcon &icon)
{
    normal   = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, None);
    disabled = getIconWithIndicator(icon, pixmap_size, QIcon::Disabled, Disabled);
}

void
PixmapSetEmptyActive::load(const QIcon &icon)
{
    normal                  = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, None);
    play                    = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, Play);
    pause                   = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, Pause);
    record                  = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, Record);
    play_active             = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, PlayActive);
    pause_active            = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, PauseActive);
    wp                      = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, WriteProtected);
    wp_active               = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, WriteProtectedActive);
    active                  = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, Active);
    write_active            = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, WriteActive);
    record_write_active     = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, RecordWriteActive);
    read_write_active       = getIconWithIndicator(icon, pixmap_size, QIcon::Normal, ReadWriteActive);
    empty                   = getIconWithIndicator(icon, pixmap_size, QIcon::Disabled, None);
    empty_active            = getIconWithIndicator(icon, pixmap_size, QIcon::Disabled, Active);
    empty_write_active      = getIconWithIndicator(icon, pixmap_size, QIcon::Disabled, WriteActive);
    empty_read_write_active = getIconWithIndicator(icon, pixmap_size, QIcon::Disabled, ReadWriteActive);
}
}

/* A board LED: a lit or dark lamp in the machine's colour. */
static QPixmap
boardLedPixmap(bool on, uint32_t color)
{
    QPixmap      pixmap(pixmap_size);
    QPainter     painter;
    const QColor lit(static_cast<int>((color >> 16) & 0xff),
                     static_cast<int>((color >> 8) & 0xff),
                     static_cast<int>(color & 0xff));
    const QColor dark = lit.darker(300);

    pixmap.fill(Qt::transparent);
    painter.begin(&pixmap);
    painter.setBrush(on ? lit : dark);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(0x20, 0x20, 0x20), 1));
    painter.drawEllipse(QRectF(3.5, 3.5, pixmap_size.width() - 7, pixmap_size.height() - 7));
    painter.end();

    return pixmap;
}

static const char *const courierLampNames[COURIER_LAMP_MAX] = { "AA", "CD", "OH", "RD", "SD", "TR", "MR", "RS", "CS", "SYN", "ARQ", "NS", "B1", "B2", "HS" };

/* What is on each panel, left to right. The I-modem has a SYN too, but which of
   its outputs that is, is not known. */
static const std::vector<int> courierPanel     = { COURIER_LAMP_HS, COURIER_LAMP_AA, COURIER_LAMP_CD, COURIER_LAMP_OH, COURIER_LAMP_RD, COURIER_LAMP_SD,
                                                   COURIER_LAMP_TR, COURIER_LAMP_MR, COURIER_LAMP_RS, COURIER_LAMP_CS, COURIER_LAMP_SYN, COURIER_LAMP_ARQ };
static const std::vector<int> courierIsdnPanel = { COURIER_LAMP_B1, COURIER_LAMP_B2, COURIER_LAMP_AA, COURIER_LAMP_CD, COURIER_LAMP_NS, COURIER_LAMP_RD,
                                                   COURIER_LAMP_SD, COURIER_LAMP_TR, COURIER_LAMP_MR, COURIER_LAMP_RS, COURIER_LAMP_CS, COURIER_LAMP_ARQ };

/* The front panel of a Courier modem: a row of red lamps over their names.
   They are drawn at the screen's own resolution, or the names would be too
   small to read. */
static QPixmap
courierLampsPixmap(int lamps, qreal scale, const QColor &text)
{
    constexpr int narrow = 14;
    constexpr int wide   = 21; /* three letters */
    const auto    width  = [](int i) { return (strlen(courierLampNames[i]) > 2) ? wide : narrow; };
    const auto   &panel  = (lamps & COURIER_LAMPS_ISDN) ? courierIsdnPanel : courierPanel;
    int           total  = 0;

    for (int i : panel)
        total += width(i);

    QPixmap pixmap(QSize(total, pixmap_size.height()) * scale);
    pixmap.setDevicePixelRatio(scale);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    QFont    font = painter.font();
    font.setPixelSize(8);
    painter.setFont(font);

    int x = 0;
    for (int i : panel) {
        const int  w  = width(i);
        const bool on = lamps & (1 << i);

        painter.fillRect(QRect(x + (w - 8) / 2, 1, 8, 4), on ? QColor(0xff, 0x30, 0x20) : QColor(0x50, 0x18, 0x14));
        painter.setPen(text);
        painter.drawText(QRect(x, 6, w, 10), Qt::AlignCenter, courierLampNames[i]);
        x += w;
    }

    return pixmap;
}

struct MachineStatus::States {
    Pixmaps                            pixmaps;
    std::array<QPixmap, BOARD_LED_MAX> board_led_on;
    std::array<QPixmap, BOARD_LED_MAX> board_led_off;

    States(QObject *parent)
    {
        pixmaps.cartridge.load(QIcon(":/settings/qt/icons/cartridge.ico"));
        pixmaps.cassette.load(QIcon(":/settings/qt/icons/cassette.ico"));
        pixmaps.floppy_disabled.normal                  = QIcon(":/settings/qt/icons/floppy_disabled.ico").pixmap(pixmap_size);
        pixmaps.floppy_disabled.active                  = pixmaps.floppy_disabled.normal;
        pixmaps.floppy_disabled.read_write_active       = pixmaps.floppy_disabled.normal;
        pixmaps.floppy_disabled.empty                   = pixmaps.floppy_disabled.normal;
        pixmaps.floppy_disabled.empty_active            = pixmaps.floppy_disabled.normal;
        pixmaps.floppy_disabled.empty_write_active      = pixmaps.floppy_disabled.normal;
        pixmaps.floppy_disabled.empty_read_write_active = pixmaps.floppy_disabled.normal;
        pixmaps.floppy_525.load(QIcon(":/settings/qt/icons/floppy_525.ico"));
        pixmaps.floppy_35.load(QIcon(":/settings/qt/icons/floppy_35.ico"));
        pixmaps.cdrom.load(QIcon(":/settings/qt/icons/cdrom.ico"));
        pixmaps.cdr.load(QIcon(":/settings/qt/icons/cdr.ico"));
        pixmaps.cdrw.load(QIcon(":/settings/qt/icons/cdrw.ico"));
        pixmaps.dvdrom.load(QIcon(":/settings/qt/icons/dvdrom.ico"));
        pixmaps.dvdram.load(QIcon(":/settings/qt/icons/dvdram.ico"));
        pixmaps.pd.load(QIcon(":/settings/qt/icons/pd.ico"));
        pixmaps.hd_dvdrom.load(QIcon(":/settings/qt/icons/hd_dvdrom.ico"));
        pixmaps.bdrom.load(QIcon(":/settings/qt/icons/bdrom.ico"));
        pixmaps.rdisk_disabled.normal                  = QIcon(":/settings/qt/icons/rdisk_disabled.ico").pixmap(pixmap_size);
        pixmaps.rdisk_disabled.active                  = pixmaps.rdisk_disabled.normal;
        pixmaps.rdisk_disabled.read_write_active       = pixmaps.rdisk_disabled.normal;
        pixmaps.rdisk_disabled.empty                   = pixmaps.rdisk_disabled.normal;
        pixmaps.rdisk_disabled.empty_active            = pixmaps.rdisk_disabled.normal;
        pixmaps.rdisk_disabled.empty_write_active      = pixmaps.rdisk_disabled.normal;
        pixmaps.rdisk_disabled.empty_read_write_active = pixmaps.rdisk_disabled.normal;
        pixmaps.rdisk.load(QIcon(":/settings/qt/icons/rdisk.ico"));
        pixmaps.zip.load(QIcon(":/settings/qt/icons/zip.ico"));
        pixmaps.jaz.load(QIcon(":/settings/qt/icons/jaz.ico"));
        pixmaps.syquest.load(QIcon(":/settings/qt/icons/syquest.ico"));
        pixmaps.mo.load(QIcon(":/settings/qt/icons/mo.ico"));
        pixmaps.tape.load(QIcon(":/settings/qt/icons/tape.ico"));
        pixmaps.md.load(QIcon(":/settings/qt/icons/md.ico"));
        pixmaps.hd.load(QIcon(":/settings/qt/icons/hard_disk.ico"));
        pixmaps.net.load(QIcon(":/settings/qt/icons/network.ico"));
        /* One icon per USB device kind, named after the device; a flash
           drive shows a stick (the mass storage adapter has its own disk
           icon), an empty USB port a socket. */
        for (int i = 0; i < USB_SLOTS; i++)
            pixmaps.usb[i].load(QIcon(QString(":/settings/qt/icons/%1.ico").arg(usb_slot_is_hub(i) ? "usb_hub_4port" : usb_slot_internal_name(i))));
        pixmaps.usb_flash.load(QIcon(":/settings/qt/icons/usb_flash.ico"));
        pixmaps.usb_port.load(QIcon(":/settings/qt/icons/usb_port.ico"));
        pixmaps.usb_active.load(QIcon(":/settings/qt/icons/usb_port.ico"));
        pixmaps.sound.load(QIcon(":/settings/qt/icons/sound.ico"));
        pixmaps.dynarec.normal                          = QIcon(":/menuicons/qt/icons/recompiler.ico").pixmap(pixmap_size);
        pixmaps.dynarec.disabled                        = QIcon(":/menuicons/qt/icons/interpreter.ico").pixmap(pixmap_size);
        pixmaps.pccard.load(QIcon(":/settings/qt/icons/pcmcia.ico"));

        cartridge[0].pixmaps = &pixmaps.cartridge;
        cartridge[1].pixmaps = &pixmaps.cartridge;
        cassette.pixmaps     = &pixmaps.cassette;
        for (auto &f : fdd) {
            f.pixmaps = &pixmaps.floppy_disabled;
        }
        for (auto &c : cdrom) {
            c.pixmaps = &pixmaps.cdrom;
        }
        for (auto &z : rdisk) {
            z.pixmaps = &pixmaps.rdisk;
        }
        for (auto &m : mo) {
            m.pixmaps = &pixmaps.mo;
        }
        for (auto &t : tape) {
            t.pixmaps = &pixmaps.tape;
        }
        for (auto &m : md) {
            m.pixmaps = &pixmaps.md;
        }
        for (auto &h : hdds) {
            h.pixmaps = &pixmaps.hd;
        }
        for (auto &n : net) {
            n.pixmaps = &pixmaps.net;
        }
    }

    /* What is in a USB port: an empty port is a socket; otherwise the
       device's own icon (a stick for a flash drive, and for a device with
       no hot-plug slot), grayed when it cannot reach the host. */
    const QPixmap &usbPortPixmap(const usb_port_info_t &p) const
    {
        const PixmapSetEmpty *set   = &pixmaps.usb_port;
        bool                  empty = false;

        if (p.state == USB_PORT_FLASH) {
            set   = &pixmaps.usb_flash;
            empty = !p.online;
        } else if (p.state == USB_PORT_DEVICE) {
            set = &pixmaps.usb_flash;
            if (p.slot >= 0)
                set = &pixmaps.usb[p.slot];
            empty = (p.slot >= 0) && !usb_slot_online(p.slot);
        }
        return empty ? set->empty : set->normal;
    }

    /* A port's submenu carries that icon, in the USB icon's menu and in the
       Media menu alike. Setting an icon makes every menu holding the
       submenu update its entry, so it is set only when it changes. The key
       of the pixmap last set is kept on the submenu itself, so a submenu
       the Media menu has made again starts without one. */
    void setUsbPortIcon(QMenu *menu, const usb_port_info_t &p)
    {
        const QPixmap &pixmap = usbPortPixmap(p);

        if (menu->property("usbIconKey").toLongLong() == pixmap.cacheKey())
            return;
        menu->setProperty("usbIconKey", pixmap.cacheKey());
        menu->setIcon(QIcon(pixmap));
    }

    /* The USB icon's menu lists every working port by its own submenu from
       the Media menu, in port order, with a separator where the ports go
       from the board to a PCI card. It is made each time it opens,
       as ports switch on and off and devices come and go. */
    void popupUsbMenu(QPoint pos)
    {
        static usb_port_info_t ports[USB_PORTS_MAX];
        const int              n     = usb_ports_get(ports, USB_PORTS_MAX);
        int                    where = -1;

        usbMenu->clear();
        MediaMenu::ptr->usbPortMenusFollow(n);
        for (int k = 0; (k < n) && (k < USB_PORTS_MAX); k++) {
            if ((ports[k].state == USB_PORT_OFF) || !MediaMenu::ptr->usbPortMenus.contains(k))
                continue;
            QMenu *menu = MediaMenu::ptr->usbPortMenus[k];
            MediaMenu::ptr->usbPortUpdateMenu(k);
            setUsbPortIcon(menu, ports[k]);
            /* A hub's ports stay with the port it is in. */
            if (ports[k].where != USB_PORT_ON_HUB) {
                if ((where >= 0) && (ports[k].where != where))
                    usbMenu->addSeparator();
                where = ports[k].where;
            }
            usbMenu->addMenu(menu);
        }
        if (!usbMenu->isEmpty())
            usbMenu->popup(pos - QPoint(0, usbMenu->sizeHint().height()));
    }

    /* Qt on macOS hangs a submenu's native menu under one menu entry at a
       time, so putting a port's submenu in the USB icon's menu takes it
       away from its entry in the Media menu. Once the USB icon's menu has
       closed, the submenus come out of it and their icons are set again on
       the next tick, which makes the Media menu update its entries and
       take them back. */
    void releaseUsbMenu()
    {
        usbMenu->clear();
        if (MediaMenu::ptr) {
            for (auto *menu : MediaMenu::ptr->usbPortMenus)
                menu->setProperty("usbIconKey", QVariant());
        }
    }

    /* The USB icon lights like a disk icon: green for data from a device,
       red for data to one, both when both happened since the last tick. */
    void setUsbActivity(int bits)
    {
        const PixmapSetActive &set = pixmaps.usb_active;

        if (!usb)
            return;
        if ((bits & USB_ACTIVITY_IN) && (bits & USB_ACTIVITY_OUT))
            usb->setPixmapIfChanged(set.read_write_active);
        else if (bits & USB_ACTIVITY_OUT)
            usb->setPixmapIfChanged(set.write_active);
        else if (bits & USB_ACTIVITY_IN)
            usb->setPixmapIfChanged(set.active);
        else
            usb->setPixmapIfChanged(set.normal);
    }

    std::array<StateEmpty, CART_NUM>           cartridge;
    StateEmptyActive                           cassette;
    std::array<StateEmptyActive, FDD_NUM>      fdd;
    std::array<StateEmptyActive, CDROM_NUM>    cdrom;
    std::array<StateEmptyActive, RDISK_NUM>    rdisk;
    std::array<StateEmptyActive, MO_NUM>       mo;
    std::array<StateEmptyActive, TAPE_NUM>     tape;
    std::array<StateEmptyActive, MD_NUM>       md;
    std::array<StateActive, HDD_BUS_MAX>       hdds;
    std::array<StateEmptyActive, NET_CONF_MAX> net; /* then a PC Card NIC per socket */
    std::unique_ptr<ClickableLabel>            usb;
    std::unique_ptr<QMenu>                     usbMenu;
    std::unique_ptr<ClickableLabel>            sound;
    std::unique_ptr<ClickableLabel>            dynarec;
    std::unique_ptr<ClickableLabel>            pccard;
    std::unique_ptr<QLabel>                    text;

    std::array<std::unique_ptr<QLabel>, BOARD_LED_MAX> board_leds;
    std::array<int, BOARD_LED_MAX>                     board_led_shown;
    std::array<std::unique_ptr<QLabel>, SERIAL_MAX>    courier_lamps;
    std::array<int, SERIAL_MAX>                        courier_lamps_shown;

    void showCourierLamps(int port, int lamps)
    {
        auto &label = courier_lamps[port];

        courier_lamps_shown[port] = lamps;
        label->setPixmap(courierLampsPixmap(lamps, label->devicePixelRatioF(), label->palette().color(QPalette::WindowText)));

        QString tip = (port == (SERIAL_MAX - 1)) ? tr("Courier modem (ISA)") : tr("Courier modem (COM%1)").arg(port + 1);
        if (!(lamps & COURIER_LAMPS_ONLINE))
            tip += QStringLiteral("\n") + tr("The modem's ROM files are missing");
        else
            switch ((lamps >> COURIER_LAMPS_ACCOUNT) & 7) {
                case COURIER_ACCOUNT_TRYING:
                    tip += QStringLiteral("\n") + tr("SIP: registering");
                    break;
                case COURIER_ACCOUNT_REGISTERED:
                    tip += QStringLiteral("\n") + tr("SIP: registered");
                    break;
                case COURIER_ACCOUNT_REFUSED:
                    tip += QStringLiteral("\n") + tr("SIP: the server refused the user name or password");
                    break;
                case COURIER_ACCOUNT_NO_ANSWER:
                    tip += QStringLiteral("\n") + tr("SIP: the server does not answer");
                    break;
                case COURIER_ACCOUNT_NO_ADDRESS:
                    tip += QStringLiteral("\n") + tr("SIP: there is no server of that name");
                    break;
                default:
                    break;
            }
        label->setToolTip(tip);
    }
};

MachineStatus::MachineStatus(QObject *parent)
    : QObject(parent)
    , refreshTimer(new QTimer(this))
{
    d         = std::make_unique<MachineStatus::States>(this);
    soundMenu = nullptr;
    dynarecMenu = nullptr;
    connect(refreshTimer, &QTimer::timeout, this, &MachineStatus::refreshIcons);
    refreshTimer->start(75);
}

MachineStatus::~MachineStatus() = default;

void
MachineStatus::setSoundMenu(QMenu *menu)
{
    soundMenu = menu;
}

void
MachineStatus::setDynarecMenu(QMenu *menu)
{
    dynarecMenu = menu;
}

/* The PC Card icon, with the sockets' menu behind it. */
void
MachineStatus::setPcCardMenu(PcCardMenu *menu)
{
    if (pcCardMenu == menu)
        return;
    pcCardMenu = menu;
    connect(menu, &PcCardMenu::changed, this, [this]() {
        updatePcCardIcon();
        /* A card went in or came out: a network card's icon, or a SCSI card's
           drives, come or go with it. */
        ui_sb_update_panes();
    });
}

void
MachineStatus::updatePcCardIcon()
{
    if (!d->pccard || !pcCardMenu)
        return;
    bool any = false;
    for (int s = 0; s < pcmcia_socket_count(); s++)
        any |= (pcmcia_card_type[s] > 0);
    d->pccard->setPixmap(any ? d->pixmaps.pccard.normal : d->pixmaps.pccard.disabled);
    d->pccard->setToolTip(pcCardMenu->toolTip());
}

bool
MachineStatus::hasCassette()
{
    return cassette_enable > 0 ? true : false;
}

bool
MachineStatus::hasIDE()
{
    return (machine_has_flags(machine, MACHINE_IDE_QUAD) > 0) || other_ide_present;
}

bool
MachineStatus::hasSCSI()
{
    return (machine_has_flags(machine, MACHINE_SCSI) > 0) || other_scsi_present;
}

/* Any SCSI bus at all -- the machine's, a SCSI card's, or that of a SCSI PC
   Card in a socket (the APA-1460), whose drives belong in the status bar and
   the Media menu too. */
bool
MachineStatus::hasAnySCSI()
{
    if (hasSCSI())
        return true;
    for (int i = 0; i < SCSI_CARD_MAX; i++) {
        if (scsi_card_current[i] != 0)
            return true;
    }
    return pcmciaHasSCSI();
}

bool
MachineStatus::pcmciaHasSCSI()
{
    if (pcmcia_controller_type == PCMCIA_CONTROLLER_NONE)
        return false;
    for (int s = 0; s < pcmcia_socket_count(); s++) {
        if (pcmcia_card_is_scsi(pcmcia_card_type[s]))
            return true;
    }
    return false;
}

void
MachineStatus::iterateFDD(const std::function<void(int)> &cb)
{
    if (!fdcinited)
        return;

    for (int i = 0; i < FDD_NUM; ++i) {
        if (fdd_get_type(&drives[i]) != 0) {
            cb(i);
        }
    }
}

void
MachineStatus::iterateCDROM(const std::function<void(int)> &cb)
{
    auto hdc_name = QString(hdc_get_internal_name(hdc_current[0]));
    for (size_t i = 0; i < CDROM_NUM; i++) {
        /* Could be Internal or External IDE.. */
        if ((cdrom[i].bus_type == CDROM_BUS_ATAPI) && !hasIDE() &&
            !hdc_name.startsWith(QStringLiteral("ide")) &&
            !hdc_name.startsWith(QStringLiteral("xtide")) &&
//            !hdc_name.startsWith(QStringLiteral("jride")) &&
            !hdc_name.startsWith(QStringLiteral("mcide")))
            continue;
        if ((cdrom[i].bus_type == CDROM_BUS_SCSI) && !hasAnySCSI())
            continue;
        if ((cdrom[i].bus_type == CDROM_BUS_SONY || cdrom[i].bus_type == CDROM_BUS_CM100 || cdrom[i].bus_type == CDROM_BUS_PHILIPS || cdrom[i].bus_type == CDROM_BUS_HITACHI || cdrom[i].bus_type == CDROM_BUS_MITSUMI || cdrom[i].bus_type == CDROM_BUS_MKE) && (cdrom_interface_current == 0) &&
            !cdrom_interface_has_owner(i) &&
            !((cdrom[i].bus_type == CDROM_BUS_MITSUMI) && (machines[machine].init == machine_at_tandy_vis_init)) &&
            /* A Mitsumi drive behind a parallel port pod has no card either. */
            !((cdrom[i].bus_type == CDROM_BUS_MITSUMI) && (cdrom[i].priv != NULL)))
            continue;
        if (cdrom[i].bus_type != 0) {
            cb(i);
        }
    }
}

void
MachineStatus::iterateRDisk(const std::function<void(int)> &cb)
{
    auto hdc_name = QString(hdc_get_internal_name(hdc_current[0]));
    for (size_t i = 0; i < RDISK_NUM; i++) {
        /* Could be Internal or External IDE.. */
        if (((rdisk_drives[i].bus_type == RDISK_BUS_ATAPI) || (rdisk_drives[i].bus_type == RDISK_BUS_IDE)) && !hasIDE() &&
            !hdc_name.startsWith(QStringLiteral("ide")) &&
            !hdc_name.startsWith(QStringLiteral("xtide")) &&
//            !hdc_name.startsWith(QStringLiteral("jride")) &&
            !hdc_name.startsWith(QStringLiteral("mcide")))
            continue;
        if ((rdisk_drives[i].bus_type == RDISK_BUS_SCSI) && !hasAnySCSI())
            continue;
        if (rdisk_drives[i].bus_type != 0) {
            cb(i);
        }
    }
}

void
MachineStatus::iterateMO(const std::function<void(int)> &cb)
{
    auto hdc_name = QString(hdc_get_internal_name(hdc_current[0]));
    for (size_t i = 0; i < MO_NUM; i++) {
        /* Could be Internal or External IDE.. */
        if ((mo_drives[i].bus_type == MO_BUS_ATAPI) && !hasIDE() &&
            !hdc_name.startsWith(QStringLiteral("ide")) &&
            !hdc_name.startsWith(QStringLiteral("xtide")) &&
//            !hdc_name.startsWith(QStringLiteral("jride")) &&
            !hdc_name.startsWith(QStringLiteral("mcide")))
            continue;
        if ((mo_drives[i].bus_type == MO_BUS_SCSI) && !hasAnySCSI())
            continue;
        if (mo_drives[i].bus_type != 0) {
            cb(i);
        }
    }
}

void
MachineStatus::iterateTape(const std::function<void(int)> &cb)
{
    auto hdc_name = QString(hdc_get_internal_name(hdc_current[0]));
    for (size_t i = 0; i < TAPE_NUM; i++) {
        /* Could be Internal or External IDE.. */
        if ((tape_drives[i].bus_type == TAPE_BUS_ATAPI) && !hasIDE() &&
            !hdc_name.startsWith(QStringLiteral("ide")) &&
            !hdc_name.startsWith(QStringLiteral("xtide")) &&
//            !hdc_name.startsWith(QStringLiteral("jride")) &&
            !hdc_name.startsWith(QStringLiteral("mcide")))
            continue;
        if ((tape_drives[i].bus_type == TAPE_BUS_SCSI) && !hasAnySCSI())
            continue;
        /* A parallel-port tape needs the port it sits on to exist. */
        if ((tape_drives[i].bus_type == TAPE_BUS_LPT) &&
            !lpt_ports[tape_drives[i].lpt_port].enabled)
            continue;
        if (tape_drives[i].bus_type != 0) {
            cb(i);
        }
    }
}

void
MachineStatus::iterateMD(const std::function<void(int)> &cb)
{
    for (size_t i = 0; i < MD_NUM; i++) {
        if ((md_drives[i].bus_type == MD_BUS_SCSI) && hasAnySCSI())
            cb(i);
    }
}

void
MachineStatus::iterateNIC(const std::function<void(int)> &cb)
{
    for (int i = 0; i < NET_CARD_MAX; i++) {
        if (network_dev_available(i)) {
            cb(i);
        }
    }
    /* A PC network card: its socket's link, after the Network settings' four. */
    for (int s = 0; s < pcmcia_socket_count(); s++) {
        if ((pcmcia_controller_type != PCMCIA_CONTROLLER_NONE) && pcmcia_card_is_network(pcmcia_card_type[s]))
            cb(NET_CARD_MAX + s);
    }
}

static int
hdd_count(const int bus_type)
{
    int c = 0;

    for (uint8_t i = 0; i < HDD_NUM; i++) {
        if (hdd[i].bus_type == bus_type) {
            c++;
        }
    }

    return c;
}

void
MachineStatus::refreshEmptyIcons()
{
    /* Check if icons are initialized. */
    if (!sbar_initialized)
        return;

    const auto showEmpty = [](auto &icon, indicator_kind_t kind, int i) {
        icon.setEmpty(indicator_get(kind, i) & IND_EMPTY);
    };
    const auto showEmptyWp = [](auto &icon, indicator_kind_t kind, int i) {
        const uint32_t f = indicator_get(kind, i);
        icon.setEmpty(f & IND_EMPTY);
        icon.setWriteProtected(f & IND_WRITE_PROTECT);
    };

    for (size_t i = 0; i < FDD_NUM; ++i)
        showEmptyWp(d->fdd[i], IND_FLOPPY, i);
    for (size_t i = 0; i < CDROM_NUM; ++i)
        showEmpty(d->cdrom[i], IND_CDROM, i);
    for (size_t i = 0; i < RDISK_NUM; i++)
        showEmptyWp(d->rdisk[i], IND_RDISK, i);
    for (size_t i = 0; i < MO_NUM; i++)
        showEmptyWp(d->mo[i], IND_MO, i);
    for (size_t i = 0; i < TAPE_NUM; i++)
        showEmptyWp(d->tape[i], IND_TAPE, i);
    for (size_t i = 0; i < MD_NUM; i++)
        showEmptyWp(d->md[i], IND_MD, i);

    showEmptyWp(d->cassette, IND_CASSETTE, 0);

    for (size_t i = 0; i < NET_CONF_MAX; i++)
        showEmpty(d->net[i], IND_NETWORK, i);

    for (int i = 0; i < CART_NUM; ++i)
        showEmpty(d->cartridge[i], IND_CARTRIDGE, i);
}

void
MachineStatus::refreshIcons()
{
    /* Always show record/play statuses of cassette even if icon updates are disabled, since it's important to indicate play/record modes. */
    if (cassette_enable && cassette) {
        d->cassette.setRecord(!!cassette->save);
        d->cassette.setPlay(!cassette->save);
    }

    /* Same for sound mute status. */
    if (d->sound)
        d->sound->setPixmapIfChanged((sound_muted || (runctl_mode() == RUN_MODE_FAST)) ? d->pixmaps.sound.disabled : d->pixmaps.sound.normal);

    /* USB devices are plugged and unplugged on the emulation thread, so
       each port's Media menu title and icon follow what is in the port
       now. A port the chipset has switched off is hidden, and shows again
       if it is turned on; the USB icon shows while any port works. */
    if (d->usb && MediaMenu::ptr) {
        static usb_port_info_t ports[USB_PORTS_MAX];
        const int              n  = usb_ports_get(ports, USB_PORTS_MAX);
        bool                   on = false;

        MediaMenu::ptr->usbPortMenusFollow(n);
        for (int k = 0; (k < n) && (k < USB_PORTS_MAX); k++) {
            if (!MediaMenu::ptr->usbPortMenus.contains(k))
                continue;
            QMenu        *menu  = MediaMenu::ptr->usbPortMenus[k];
            const QString title = MediaMenu::usbPortTitle(ports[k]);
            const bool    shown = (ports[k].state != USB_PORT_OFF);
            if (menu->title() != title) {
                menu->setTitle(title);
                menu->setToolTip(title);
            }
            if (menu->menuAction()->isVisible() != shown)
                menu->menuAction()->setVisible(shown);
            d->setUsbPortIcon(menu, ports[k]);
            on = on || shown;
        }
        MediaMenu::ptr->updateSeparators();
        if (d->usb->isHidden() == on)
            d->usb->setHidden(!on);
    }

    /* Board LEDs are part of the machine, so they always show its state. */
    for (size_t i = 0; i < BOARD_LED_MAX; i++) {
        if (d->board_leds[i] && (d->board_led_shown[i] != board_led_get(i))) {
            d->board_led_shown[i] = board_led_get(i);
            d->board_leds[i]->setPixmap(d->board_led_shown[i] ? d->board_led_on[i] : d->board_led_off[i]);
        }
    }

    /* RD and SD are taken on every tick, so that a byte shows for one. */
    for (int i = 0; i < SERIAL_MAX; i++) {
        const int lamps = courier_lamps_take(i);
        if (sbar_initialized && ((lamps >= 0) != !!d->courier_lamps[i])) {
            /* A modem was plugged in or unplugged without a hard reset. */
            ui_sb_update_panes();
            break;
        }
        if ((lamps >= 0) && d->courier_lamps[i] && (lamps != d->courier_lamps_shown[i]))
            d->showCourierLamps(i, lamps);
    }

    if (d->dynarec) {
        d->dynarec->setVisible(cpu_use_dynarec);
        d->dynarec->setPixmapIfChanged(!is_dynarec_active() ? d->pixmaps.dynarec.disabled : d->pixmaps.dynarec.normal);
        d->dynarec->setToolTip(is_dynarec_active() ? tr("Dynamic recompiler is active") :
                                                     tr("Dynamic recompiler is inactive"));
    }

    /* The USB activity bits are taken on every tick, also while the light is
       off, so switching it back on does not show stale activity. */
    if (d->usb) {
        const int bits = usb_activity_take();
        d->setUsbActivity((update_icons && usb_activity) ? bits : 0);
    }

    /* Check if icons should show activity. */
    if (!update_icons)
        return;

    /* Shows an icon's read and write access. Latched kinds are cleared once
       shown, so a short burst stays visible for a whole tick. */
    const auto showActivity = [](auto &icon, indicator_kind_t kind, int i, bool latched) {
        const uint32_t f = latched ? indicator_take(kind, i, IND_ACCESS) : indicator_get(kind, i);
        icon.setActive(f & IND_READ);
        icon.setWriteActive(f & IND_WRITE);
    };

    if (cassette_enable)
        showActivity(d->cassette, IND_CASSETTE, 0, false);

    for (size_t i = 0; i < FDD_NUM; ++i)
        showActivity(d->fdd[i], IND_FLOPPY, i, false);
    for (size_t i = 0; i < CDROM_NUM; ++i) {
        showActivity(d->cdrom[i], IND_CDROM, i, true);
        d->cdrom[i].setPlay(cdrom_is_playing(i));
        d->cdrom[i].setPause(cdrom_is_paused(i));
    }
    for (size_t i = 0; i < RDISK_NUM; i++)
        showActivity(d->rdisk[i], IND_RDISK, i, true);
    for (size_t i = 0; i < MO_NUM; i++)
        showActivity(d->mo[i], IND_MO, i, true);
    for (size_t i = 0; i < TAPE_NUM; i++)
        showActivity(d->tape[i], IND_TAPE, i, true);
    for (size_t i = 0; i < MD_NUM; i++)
        showActivity(d->md[i], IND_MD, i, true);
    for (size_t i = 0; i < HDD_BUS_MAX; i++)
        showActivity(d->hdds[i], IND_HDD, i, true);
    for (size_t i = 0; i < NET_CONF_MAX; i++)
        showActivity(d->net[i], IND_NETWORK, i, false);
}

void
MachineStatus::clearActivity()
{
    for (auto &fdd : d->fdd) {
        fdd.setActive(false);
        fdd.setWriteActive(false);
    }
    for (auto &cdrom : d->cdrom) {
        cdrom.setActive(false);
        cdrom.setWriteActive(false);
    }
    for (auto &rdisk : d->rdisk) {
        rdisk.setActive(false);
        rdisk.setWriteActive(false);
    }
    for (auto &mo : d->mo) {
        mo.setActive(false);
        mo.setWriteActive(false);
    }
    for (auto &tape : d->tape) {
        tape.setActive(false);
        tape.setWriteActive(false);
    }
    for (auto &md : d->md) {
        md.setActive(false);
        md.setWriteActive(false);
    }
    for (auto &hdd : d->hdds) {
        hdd.setActive(false);
        hdd.setWriteActive(false);
    }
    for (auto &net : d->net) {
        net.setActive(false);
        net.setWriteActive(false);
    }
    d->setUsbActivity(0);
}

void
MachineStatus::refresh(QStatusBar *sbar)
{
    bool has_mfm  = machine_has_flags(machine, MACHINE_MFM) > 0;
    bool has_xta  = machine_has_flags(machine, MACHINE_XTA) > 0;
    bool has_esdi = machine_has_flags(machine, MACHINE_ESDI) > 0;

    int c_mfm   = hdd_count(HDD_BUS_MFM);
    int c_sasi  = hdd_count(HDD_BUS_SASI);
    int c_esdi  = hdd_count(HDD_BUS_ESDI);
    int c_xta   = hdd_count(HDD_BUS_XTA);
    int c_ide   = hdd_count(HDD_BUS_IDE);
    int c_atapi = hdd_count(HDD_BUS_ATAPI);
    int c_scsi  = hdd_count(HDD_BUS_SCSI);

    sbar->removeWidget(d->cassette.label.get());
    for (int i = 0; i < CART_NUM; ++i) {
        sbar->removeWidget(d->cartridge[i].label.get());
    }
    for (size_t i = 0; i < FDD_NUM; ++i) {
        sbar->removeWidget(d->fdd[i].label.get());
    }
    for (size_t i = 0; i < CDROM_NUM; i++) {
        sbar->removeWidget(d->cdrom[i].label.get());
    }
    for (size_t i = 0; i < RDISK_NUM; i++) {
        sbar->removeWidget(d->rdisk[i].label.get());
    }
    for (size_t i = 0; i < MO_NUM; i++) {
        sbar->removeWidget(d->mo[i].label.get());
    }
    for (size_t i = 0; i < TAPE_NUM; i++) {
        sbar->removeWidget(d->tape[i].label.get());
    }
    for (size_t i = 0; i < MD_NUM; i++) {
        sbar->removeWidget(d->md[i].label.get());
    }
    for (const auto &hdd : d->hdds) {
        sbar->removeWidget(hdd.label.get());
    }
    for (size_t i = 0; i < NET_CONF_MAX; i++) {
        sbar->removeWidget(d->net[i].label.get());
    }
    sbar->removeWidget(d->usb.get());
    d->usb.reset();
    d->usbMenu.reset();
    sbar->removeWidget(d->dynarec.get());
    sbar->removeWidget(d->sound.get());
    for (size_t i = 0; i < BOARD_LED_MAX; i++) {
        sbar->removeWidget(d->board_leds[i].get());
        d->board_leds[i].reset();
    }
    for (auto &lamps : d->courier_lamps) {
        sbar->removeWidget(lamps.get());
        lamps.reset();
    }
    sbar->removeWidget(d->pccard.get());

    if (cassette_enable) {
        d->cassette.label = std::make_unique<ClickableLabel>();
        d->cassette.setEmpty(QString(cassette_fname).isEmpty());
        if (QString(cassette_fname).isEmpty())
            d->cassette.setWriteProtected(false);
        else if (QString(cassette_fname).left(5) == "wp://")
            d->cassette.setWriteProtected(true);
        else
            d->cassette.setWriteProtected(cassette_ui_writeprot);
        d->cassette.refresh();
        connect((ClickableLabel *) d->cassette.label.get(), &ClickableLabel::clicked, [](QPoint pos) {
            MediaMenu::ptr->cassetteMenu->popup(pos - QPoint(0, MediaMenu::ptr->cassetteMenu->sizeHint().height()));
        });
        connect((ClickableLabel *) d->cassette.label.get(), &ClickableLabel::dropped, [](QString str) {
            MediaMenu::ptr->cassetteMount(str, false);
        });
        d->cassette.label->setToolTip(MediaMenu::ptr->cassetteMenu->toolTip());
        d->cassette.label->setAcceptDrops(true);
        sbar->addWidget(d->cassette.label.get());
    }

    if (machine_has_cartridge(machine)) {
        for (int i = 0; i < CART_NUM; ++i) {
            d->cartridge[i].label = std::make_unique<ClickableLabel>();
            d->cartridge[i].setEmpty(QString(cart_fns[i]).isEmpty());
            d->cartridge[i].refresh();
            connect((ClickableLabel *) d->cartridge[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
                MediaMenu::ptr->cartridgeMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->cartridgeMenus[i]->sizeHint().height()));
            });
            connect((ClickableLabel *) d->cartridge[i].label.get(), &ClickableLabel::dropped, [i](QString str) {
                MediaMenu::ptr->cartridgeMount(i, str);
            });
            d->cartridge[i].label->setToolTip(MediaMenu::ptr->cartridgeMenus[i]->toolTip());
            d->cartridge[i].label->setAcceptDrops(true);
            sbar->addWidget(d->cartridge[i].label.get());
        }
    }

    iterateFDD([this, sbar](int i) {
        fdd_drive_t *drv = &drives[i];
        int t = fdd_get_type(drv);
        if (t == 0)
            d->fdd[i].pixmaps = &d->pixmaps.floppy_disabled;
        else if (fdd_is_525(drv))
            d->fdd[i].pixmaps = &d->pixmaps.floppy_525;
        else
            d->fdd[i].pixmaps = &d->pixmaps.floppy_35;
        d->fdd[i].label = std::make_unique<ClickableLabel>();
        d->fdd[i].setEmpty(QString(drv->image_path).isEmpty());
        if (QString(drv->image_path).isEmpty())
            d->fdd[i].setWriteProtected(false);
        else if (QString(drv->image_path).left(5) == "wp://")
            d->fdd[i].setWriteProtected(true);
        else
            d->fdd[i].setWriteProtected(drv->writeprot);
        d->fdd[i].setActive(false);
        d->fdd[i].setWriteActive(false);
        d->fdd[i].refresh();
        connect((ClickableLabel *) d->fdd[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
            MediaMenu::ptr->floppyMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->floppyMenus[i]->sizeHint().height()));
        });
        connect((ClickableLabel *) d->fdd[i].label.get(), &ClickableLabel::dropped, [i](QString str) {
            MediaMenu::ptr->floppyMount(i, str, false);
        });
        d->fdd[i].label->setToolTip(MediaMenu::ptr->floppyMenus[i]->toolTip());
        d->fdd[i].label->setAcceptDrops(true);
        sbar->addWidget(d->fdd[i].label.get());
    });

    iterateCDROM([this, sbar](int i) {
        int t = cdrom[i].type;
        if (cdrom_is_bd(t))
            d->cdrom[i].pixmaps = &d->pixmaps.bdrom;
        else if (cdrom_is_hd_dvd(t))
            d->cdrom[i].pixmaps = &d->pixmaps.hd_dvdrom;
        else if (cdrom_is_dvdram(t))
            d->cdrom[i].pixmaps = &d->pixmaps.dvdram;
        else if (cdrom_is_dvd(t))
            d->cdrom[i].pixmaps = &d->pixmaps.dvdrom;
        else if (cdrom_is_pd(t))
            d->cdrom[i].pixmaps = &d->pixmaps.pd;
        else if (cdrom_is_cdrw(t))
            d->cdrom[i].pixmaps = &d->pixmaps.cdrw;
        else if (cdrom_is_cdr(t))
            d->cdrom[i].pixmaps = &d->pixmaps.cdr;
        else
            d->cdrom[i].pixmaps = &d->pixmaps.cdrom;
        d->cdrom[i].label = std::make_unique<ClickableLabel>();
        d->cdrom[i].setEmpty(QString(cdrom[i].image_path).isEmpty());
        d->cdrom[i].setActive(false);
        d->cdrom[i].setWriteActive(false);
        d->cdrom[i].refresh();
        connect((ClickableLabel *) d->cdrom[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
            MediaMenu::ptr->cdromMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->cdromMenus[i]->sizeHint().height()));
        });
        connect((ClickableLabel *) d->cdrom[i].label.get(), &ClickableLabel::dropped, [i](QString str) {
            MediaMenu::ptr->cdromMount(i, str);
        });
        d->cdrom[i].label->setToolTip(MediaMenu::ptr->cdromMenus[i]->toolTip());
        d->cdrom[i].label->setAcceptDrops(true);
        sbar->addWidget(d->cdrom[i].label.get());
    });

    iterateRDisk([this, sbar](int i) {
        int t = rdisk_drives[i].type;
        if (rdisk_drives[i].bus_type == RDISK_BUS_DISABLED)
            d->rdisk[i].pixmaps = &d->pixmaps.rdisk_disabled;
        else if ((t == RDISK_TYPE_ZIP_100) || (t == RDISK_TYPE_ZIP_250))
            d->rdisk[i].pixmaps = &d->pixmaps.zip;
        else if ((t == RDISK_TYPE_JAZ_1GB) || (t == RDISK_TYPE_JAZ_2GB))
            d->rdisk[i].pixmaps = &d->pixmaps.jaz;
		else if ((t == RDISK_TYPE_SYJET_1_5GB) || (t == RDISK_TYPE_SPARQ_1GB))
            d->rdisk[i].pixmaps = &d->pixmaps.syquest;
        else
            d->rdisk[i].pixmaps = &d->pixmaps.rdisk;
        d->rdisk[i].label = std::make_unique<ClickableLabel>();
        d->rdisk[i].setEmpty(QString(rdisk_drives[i].image_path).isEmpty());
        if (QString(rdisk_drives[i].image_path).isEmpty())
            d->rdisk[i].setWriteProtected(false);
        else if (QString(rdisk_drives[i].image_path).left(5) == "wp://")
            d->rdisk[i].setWriteProtected(true);
        else
            d->rdisk[i].setWriteProtected(rdisk_drives[i].read_only);
        d->rdisk[i].setActive(false);
        d->rdisk[i].setWriteActive(false);
        d->rdisk[i].refresh();
        connect((ClickableLabel *) d->rdisk[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
            MediaMenu::ptr->rdiskMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->rdiskMenus[i]->sizeHint().height()));
        });
        connect((ClickableLabel *) d->rdisk[i].label.get(), &ClickableLabel::dropped, [i](QString str) {
            MediaMenu::ptr->rdiskMount(i, str, false);
        });
        d->rdisk[i].label->setToolTip(MediaMenu::ptr->rdiskMenus[i]->toolTip());
        d->rdisk[i].label->setAcceptDrops(true);
        sbar->addWidget(d->rdisk[i].label.get());
    });

    iterateMO([this, sbar](int i) {
        d->mo[i].label = std::make_unique<ClickableLabel>();
        d->mo[i].setEmpty(QString(mo_drives[i].image_path).isEmpty());
        if (QString(mo_drives[i].image_path).isEmpty())
            d->mo[i].setWriteProtected(false);
        else if (QString(mo_drives[i].image_path).left(5) == "wp://")
            d->mo[i].setWriteProtected(true);
        else
            d->mo[i].setWriteProtected(mo_drives[i].read_only);
        d->mo[i].setActive(false);
        d->mo[i].setWriteActive(false);
        d->mo[i].refresh();
        connect((ClickableLabel *) d->mo[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
            MediaMenu::ptr->moMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->moMenus[i]->sizeHint().height()));
        });
        connect((ClickableLabel *) d->mo[i].label.get(), &ClickableLabel::dropped, [i](QString str) {
            MediaMenu::ptr->moMount(i, str, false);
        });
        d->mo[i].label->setToolTip(MediaMenu::ptr->moMenus[i]->toolTip());
        d->mo[i].label->setAcceptDrops(true);
        sbar->addWidget(d->mo[i].label.get());
    });

    iterateTape([this, sbar](int i) {
        d->tape[i].label = std::make_unique<ClickableLabel>();
        d->tape[i].setEmpty(QString(tape_drives[i].image_path).isEmpty());
        if (QString(tape_drives[i].image_path).isEmpty())
            d->tape[i].setWriteProtected(false);
        else if (QString(tape_drives[i].image_path).left(5) == "wp://")
            d->tape[i].setWriteProtected(true);
        else
            d->tape[i].setWriteProtected(tape_drives[i].read_only);
        d->tape[i].setActive(false);
        d->tape[i].setWriteActive(false);
        d->tape[i].refresh();
        connect((ClickableLabel *) d->tape[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
            MediaMenu::ptr->tapeMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->tapeMenus[i]->sizeHint().height()));
        });
        connect((ClickableLabel *) d->tape[i].label.get(), &ClickableLabel::dropped, [i](QString str) {
            MediaMenu::ptr->tapeMount(i, str, false);
        });
        d->tape[i].label->setToolTip(MediaMenu::ptr->tapeMenus[i]->toolTip());
        d->tape[i].label->setAcceptDrops(true);
        sbar->addWidget(d->tape[i].label.get());
    });

    iterateMD([this, sbar](int i) {
        d->md[i].label = std::make_unique<ClickableLabel>();
        d->md[i].setEmpty(QString(md_drives[i].image_path).isEmpty());
        if (QString(md_drives[i].image_path).isEmpty())
            d->md[i].setWriteProtected(false);
        else if (QString(md_drives[i].image_path).left(5) == "wp://")
            d->md[i].setWriteProtected(true);
        else
            d->md[i].setWriteProtected(md_drives[i].read_only);
        d->md[i].setActive(false);
        d->md[i].setWriteActive(false);
        d->md[i].refresh();
        connect((ClickableLabel *) d->md[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
            MediaMenu::ptr->mdMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->mdMenus[i]->sizeHint().height()));
        });
        connect((ClickableLabel *) d->md[i].label.get(), &ClickableLabel::dropped, [i](QString str) {
            MediaMenu::ptr->mdMount(i, str, false);
        });
        d->md[i].label->setToolTip(MediaMenu::ptr->mdMenus[i]->toolTip());
        d->md[i].label->setAcceptDrops(true);
        sbar->addWidget(d->md[i].label.get());
    });

    iterateNIC([this, sbar](int i) {
        d->net[i].label = std::make_unique<ClickableLabel>();
        d->net[i].setEmpty(!network_is_connected(i));
        d->net[i].setActive(false);
        d->net[i].setWriteActive(false);
        d->net[i].refresh();
        d->net[i].label->setToolTip(MediaMenu::ptr->netMenus[i]->toolTip());
        connect((ClickableLabel *) d->net[i].label.get(), &ClickableLabel::clicked, [i](QPoint pos) {
            MediaMenu::ptr->netMenus[i]->popup(pos - QPoint(0, MediaMenu::ptr->netMenus[i]->sizeHint().height()));
        });
        sbar->addWidget(d->net[i].label.get());
    });

    /* One USB icon for all the ports, which opens a menu of the working
       ones. */
    if (!MediaMenu::ptr->usbPortMenus.isEmpty()) {
        static usb_port_info_t ports[USB_PORTS_MAX];
        const int              n  = usb_ports_get(ports, USB_PORTS_MAX);
        bool                   on = false;

        for (int k = 0; (k < n) && (k < USB_PORTS_MAX); k++)
            on = on || (ports[k].state != USB_PORT_OFF);

        d->usbMenu = std::make_unique<QMenu>();
        connect(d->usbMenu.get(), &QMenu::aboutToHide, this, [this] {
            QTimer::singleShot(0, d->usbMenu.get(), [this] { d->releaseUsbMenu(); });
        });
        d->usb = std::make_unique<ClickableLabel>();
        d->usb->setPixmapIfChanged(d->pixmaps.usb_active.normal);
        d->usb->setToolTip(tr("USB"));
        connect(d->usb.get(), &ClickableLabel::clicked, this, [this](QPoint pos) {
            d->popupUsbMenu(pos);
        });
        sbar->addWidget(d->usb.get());
        d->usb->setHidden(!on);
    }

    auto hdc_name = QString(hdc_get_internal_name(hdc_current[0]));
    if ((has_mfm || (hdc_name.left(5) == QStringLiteral("st506"))) && (c_mfm > 0)) {
        d->hdds[HDD_BUS_MFM].label = std::make_unique<QLabel>();
        d->hdds[HDD_BUS_MFM].setActive(false);
        d->hdds[HDD_BUS_MFM].setWriteActive(false);
        d->hdds[HDD_BUS_MFM].refresh();
        d->hdds[HDD_BUS_MFM].label->setToolTip(tr("Hard disk (%1)").arg("MFM/RLL"));
        auto tooltip = d->hdds[HDD_BUS_MFM].label->toolTip();
        tooltip.append("\n");
        for (int i = 0; i < HDD_NUM; i++) {
            if (hdd[i].bus_type == HDD_BUS_MFM && hdd[i].fn[0] != 0) {
                tooltip.append(QString("\n%5:%6: %1 (C:H:S = %2:%3:%4, %7 %8)").arg(QString::fromUtf8(hdd[i].fn), QString::number(hdd[i].tracks), QString::number(hdd[i].hpc), QString::number(hdd[i].spt), QString::number(hdd[i].channel >> 1), QString::number(hdd[i].channel & 1), QString::number((((qulonglong) hdd[i].hpc * (qulonglong) hdd[i].spt * (qulonglong) hdd[i].tracks) * 512ull) / 1048576ull), tr("MB")));
            }
        }
        d->hdds[HDD_BUS_MFM].label->setToolTip(tooltip);
        sbar->addWidget(d->hdds[HDD_BUS_MFM].label.get());
    }
    bus_owner_t sasi_owner;
    if (c_sasi > 0 && hdc_plan(&sasi_owner, HDD_BUS_SASI, machine, hdc_current)) {
        auto &sasi = d->hdds[HDD_BUS_SASI];
        sasi.label = std::make_unique<QLabel>();
        sasi.setActive(false);
        sasi.setWriteActive(false);
        sasi.refresh();
        QString tooltip = tr("Hard disk (%1)").arg("SASI");
        for (int i = 0; i < HDD_NUM; i++) {
            if (hdd[i].bus_type == HDD_BUS_SASI && hdd[i].fn[0] != 0) {
                tooltip.append(QString("\n\nUnit %1: %2")
                                   .arg(QString::number(hdd[i].sasi_channel), QString::fromUtf8(hdd[i].fn)));
            }
        }
        sasi.label->setToolTip(tooltip);
        sbar->addWidget(sasi.label.get());
    }
    if ((has_esdi || (hdc_name.left(4) == QStringLiteral("esdi"))) && (c_esdi > 0)) {
        d->hdds[HDD_BUS_ESDI].label = std::make_unique<QLabel>();
        d->hdds[HDD_BUS_ESDI].setActive(false);
        d->hdds[HDD_BUS_ESDI].setWriteActive(false);
        d->hdds[HDD_BUS_ESDI].refresh();
        d->hdds[HDD_BUS_ESDI].label->setToolTip(tr("Hard disk (%1)").arg("ESDI"));
        auto tooltip = d->hdds[HDD_BUS_ESDI].label->toolTip();
        tooltip.append("\n");
        for (int i = 0; i < HDD_NUM; i++) {
            if (hdd[i].bus_type == HDD_BUS_ESDI && hdd[i].fn[0] != 0) {
                tooltip.append(QString("\n%5:%6: %1 (C:H:S = %2:%3:%4, %7 %8)").arg(QString::fromUtf8(hdd[i].fn), QString::number(hdd[i].tracks), QString::number(hdd[i].hpc), QString::number(hdd[i].spt), QString::number(hdd[i].channel >> 1), QString::number(hdd[i].channel & 1), QString::number((((qulonglong) hdd[i].hpc * (qulonglong) hdd[i].spt * (qulonglong) hdd[i].tracks) * 512ull) / 1048576ull), tr("MB")));
            }
        }
        d->hdds[HDD_BUS_ESDI].label->setToolTip(tooltip);
        sbar->addWidget(d->hdds[HDD_BUS_ESDI].label.get());
    }
    if ((has_xta || (hdc_name.left(3) == QStringLiteral("xta"))) && (c_xta > 0)) {
        d->hdds[HDD_BUS_XTA].label = std::make_unique<QLabel>();
        d->hdds[HDD_BUS_XTA].setActive(false);
        d->hdds[HDD_BUS_XTA].setWriteActive(false);
        d->hdds[HDD_BUS_XTA].refresh();
        d->hdds[HDD_BUS_XTA].label->setToolTip(tr("Hard disk (%1)").arg("XTA"));
        auto tooltip = d->hdds[HDD_BUS_XTA].label->toolTip();
        tooltip.append("\n");
        for (int i = 0; i < HDD_NUM; i++) {
            if (hdd[i].bus_type == HDD_BUS_XTA && hdd[i].fn[0] != 0) {
                tooltip.append(QString("\n%5:%6: %1 (C:H:S = %2:%3:%4, %7 %8)").arg(QString::fromUtf8(hdd[i].fn), QString::number(hdd[i].tracks), QString::number(hdd[i].hpc), QString::number(hdd[i].spt), QString::number(hdd[i].channel >> 1), QString::number(hdd[i].channel & 1), QString::number((((qulonglong) hdd[i].hpc * (qulonglong) hdd[i].spt * (qulonglong) hdd[i].tracks) * 512ull) / 1048576ull), tr("MB")));
            }
        }
        d->hdds[HDD_BUS_XTA].label->setToolTip(tooltip);
        sbar->addWidget(d->hdds[HDD_BUS_XTA].label.get());
    }
    if (hasIDE() || hdc_name.startsWith(QStringLiteral("xtide")) ||
        hdc_name.startsWith(QStringLiteral("jride")) ||
        hdc_name.startsWith(QStringLiteral("mcide")) ||
        hdc_name.startsWith(QStringLiteral("ide"))) {
        if (c_ide > 0) {
            d->hdds[HDD_BUS_IDE].label = std::make_unique<QLabel>();
            d->hdds[HDD_BUS_IDE].setActive(false);
            d->hdds[HDD_BUS_IDE].setWriteActive(false);
            d->hdds[HDD_BUS_IDE].refresh();
            d->hdds[HDD_BUS_IDE].label->setToolTip(tr("Hard disk (%1)").arg("IDE"));
            auto tooltip = d->hdds[HDD_BUS_IDE].label->toolTip();
            tooltip.append("\n");
            for (int i = 0; i < HDD_NUM; i++) {
                if (hdd[i].bus_type == HDD_BUS_IDE && hdd[i].fn[0] != 0) {
                    tooltip.append(QString("\n%5:%6: %1 (C:H:S = %2:%3:%4, %7 %8)").arg(QString::fromUtf8(hdd[i].fn), QString::number(hdd[i].tracks), QString::number(hdd[i].hpc), QString::number(hdd[i].spt), QString::number(hdd[i].channel >> 1), QString::number(hdd[i].channel & 1), QString::number((((qulonglong) hdd[i].hpc * (qulonglong) hdd[i].spt * (qulonglong) hdd[i].tracks) * 512ull) / 1048576ull), tr("MB")));
                }
            }
            d->hdds[HDD_BUS_IDE].label->setToolTip(tooltip);
            sbar->addWidget(d->hdds[HDD_BUS_IDE].label.get());
        }
        if (c_atapi > 0) {
            d->hdds[HDD_BUS_ATAPI].label = std::make_unique<QLabel>();
            d->hdds[HDD_BUS_ATAPI].setActive(false);
            d->hdds[HDD_BUS_ATAPI].setWriteActive(false);
            d->hdds[HDD_BUS_ATAPI].refresh();
            d->hdds[HDD_BUS_ATAPI].label->setToolTip(tr("Hard disk (%1)").arg("ATAPI"));
            auto tooltip = d->hdds[HDD_BUS_ATAPI].label->toolTip();
            tooltip.append("\n");
            for (int i = 0; i < HDD_NUM; i++) {
                if (hdd[i].bus_type == HDD_BUS_ATAPI && hdd[i].fn[0] != 0) {
                    tooltip.append(QString("\n%5:%6: %1 (C:H:S = %2:%3:%4, %7 %8)").arg(QString::fromUtf8(hdd[i].fn), QString::number(hdd[i].tracks), QString::number(hdd[i].hpc), QString::number(hdd[i].spt), QString::number(hdd[i].channel >> 1), QString::number(hdd[i].channel & 1), QString::number((((qulonglong) hdd[i].hpc * (qulonglong) hdd[i].spt * (qulonglong) hdd[i].tracks) * 512ull) / 1048576ull), tr("MB")));
                }
            }
            d->hdds[HDD_BUS_ATAPI].label->setToolTip(tooltip);
            sbar->addWidget(d->hdds[HDD_BUS_ATAPI].label.get());
        }
    }
    if (hasAnySCSI() && (c_scsi > 0)) {
        d->hdds[HDD_BUS_SCSI].label = std::make_unique<QLabel>();
        d->hdds[HDD_BUS_SCSI].setActive(false);
        d->hdds[HDD_BUS_SCSI].setWriteActive(false);
        d->hdds[HDD_BUS_SCSI].refresh();
        d->hdds[HDD_BUS_SCSI].label->setToolTip(tr("Hard disk (%1)").arg("SCSI"));
        auto tooltip = d->hdds[HDD_BUS_SCSI].label->toolTip();
        tooltip.append("\n");
        for (int i = 0; i < HDD_NUM; i++) {
            if (hdd[i].bus_type == HDD_BUS_SCSI && hdd[i].fn[0] != 0) {
                tooltip.append(QString("\n%5:%6: %1 (C:H:S = %2:%3:%4, %7 %8)").arg(QString::fromUtf8(hdd[i].fn), QString::number(hdd[i].tracks), QString::number(hdd[i].hpc), QString::number(hdd[i].spt), QString::number(hdd[i].channel >> 4), QString::asprintf("%02d", hdd[i].channel & 15), QString::number((((qulonglong) hdd[i].hpc * (qulonglong) hdd[i].spt * (qulonglong) hdd[i].tracks) * 512ull) / 1048576ull), tr("MB")));
            }
        }
        d->hdds[HDD_BUS_SCSI].label->setToolTip(tooltip);
        sbar->addWidget(d->hdds[HDD_BUS_SCSI].label.get());
    }

    for (int i = 0; i < board_led_count(); i++) {
        const uint32_t color  = board_led_get_color(i);
        d->board_led_on[i]    = boardLedPixmap(true, color);
        d->board_led_off[i]   = boardLedPixmap(false, color);
        d->board_leds[i]      = std::make_unique<QLabel>();
        d->board_led_shown[i] = board_led_get(i);
        d->board_leds[i]->setPixmap(d->board_led_shown[i] ? d->board_led_on[i] : d->board_led_off[i]);
        d->board_leds[i]->setToolTip((board_led_count() > 1) ? tr("Board LED %1").arg(i + 1) : tr("Board LED"));
        sbar->addWidget(d->board_leds[i].get());
    }

    for (int i = 0; i < SERIAL_MAX; i++) {
        const int lamps = courier_lamps_take(i);
        if (lamps < 0)
            continue;
        d->courier_lamps[i] = std::make_unique<QLabel>();
        sbar->addWidget(d->courier_lamps[i].get());
        d->showCourierLamps(i, lamps);
    }

    /* The PC Card icon, while a PC Card controller is fitted: a click opens
       the sockets' menu. */
    d->pccard.reset();
    if ((pcmcia_controller_type != PCMCIA_CONTROLLER_NONE) && pcCardMenu) {
        d->pccard = std::make_unique<ClickableLabel>();
        connect(d->pccard.get(), &ClickableLabel::clicked, this, [this](QPoint pos) {
            QMenu *m = this->pcCardMenu->menu();
            m->popup(pos - QPoint(0, m->sizeHint().height()));
        });
        sbar->addWidget(d->pccard.get());
        updatePcCardIcon();
    }

    d->sound = std::make_unique<ClickableLabel>();
    d->sound->setPixmapIfChanged((sound_muted || (runctl_mode() == RUN_MODE_FAST)) ? d->pixmaps.sound.disabled : d->pixmaps.sound.normal);

    connect(d->sound.get(), &ClickableLabel::clicked, this, [this](QPoint pos) {
        this->soundMenu->popup(pos - QPoint(0, this->soundMenu->sizeHint().height()));
    });

    d->sound->setToolTip(tr("Sound"));
    sbar->addWidget(d->sound.get());

    d->dynarec = std::make_unique<ClickableLabel>();
    d->dynarec->setPixmapIfChanged(!is_dynarec_active() ? d->pixmaps.dynarec.disabled : d->pixmaps.dynarec.normal);
    d->dynarec->setToolTip(is_dynarec_active() ? tr("Dynamic recompiler is active") :
                                                 tr("Dynamic recompiler is inactive"));

    connect(d->dynarec.get(), &ClickableLabel::clicked, this, [this](QPoint pos) {
        if (this->dynarecMenu)
            this->dynarecMenu->popup(pos - QPoint(0, this->dynarecMenu->sizeHint().height()));
    });

    sbar->addWidget(d->dynarec.get());
    /* Only after addWidget(): showing a widget that has no parent yet makes
       it a top-level window, which flashes on screen until it is reparented. */
    d->dynarec->setVisible(cpu_use_dynarec);

    d->text = std::make_unique<QLabel>();
    sbar->addWidget(d->text.get());

    sbar_initialized = true;

    refreshEmptyIcons();
}

void
MachineStatus::updateSoundIcon()
{
    if (d->sound)
        d->sound->setPixmapIfChanged((sound_muted || (runctl_mode() == RUN_MODE_FAST)) ? d->pixmaps.sound.disabled : d->pixmaps.sound.normal);
}

void
MachineStatus::message(const QString &msg)
{
    d->text->setText(msg);
}

QString
MachineStatus::getMessage()
{
    return d->text->text();
}

void
MachineStatus::updateTip(int tag)
{
    int category = tag & ~SB_INDEX_MASK;
    int item     = tag & SB_INDEX_MASK;
    if (!MediaMenu::ptr)
        return;
    switch (category) {
        case SB_CASSETTE:
            if (d->cassette.label && MediaMenu::ptr->cassetteMenu)
                d->cassette.label->setToolTip(MediaMenu::ptr->cassetteMenu->toolTip());
            break;
        case SB_CARTRIDGE:
            if (d->cartridge[item].label && MediaMenu::ptr->cartridgeMenus[item])
                d->cartridge[item].label->setToolTip(MediaMenu::ptr->cartridgeMenus[item]->toolTip());
            break;
        case SB_FLOPPY:
            if (d->fdd[item].label && MediaMenu::ptr->floppyMenus[item])
                d->fdd[item].label->setToolTip(MediaMenu::ptr->floppyMenus[item]->toolTip());
            break;
        case SB_CDROM:
            if (d->cdrom[item].label && MediaMenu::ptr->cdromMenus[item])
                d->cdrom[item].label->setToolTip(MediaMenu::ptr->cdromMenus[item]->toolTip());
            break;
        case SB_RDISK:
            if (d->rdisk[item].label && MediaMenu::ptr->rdiskMenus[item])
                d->rdisk[item].label->setToolTip(MediaMenu::ptr->rdiskMenus[item]->toolTip());
            break;
        case SB_MO:
            if (d->mo[item].label && MediaMenu::ptr->moMenus[item])
                d->mo[item].label->setToolTip(MediaMenu::ptr->moMenus[item]->toolTip());
            break;
        case SB_TAPE:
            if (d->tape[item].label && MediaMenu::ptr->tapeMenus[item])
                d->tape[item].label->setToolTip(MediaMenu::ptr->tapeMenus[item]->toolTip());
            break;
        case SB_MD:
            if (d->md[item].label && MediaMenu::ptr->mdMenus[item])
                d->md[item].label->setToolTip(MediaMenu::ptr->mdMenus[item]->toolTip());
            break;
        case SB_HDD:
            break;
        case SB_NETWORK:
            break;
        case SB_SOUND:
            break;
        case SB_TEXT:
            break;
    }

    refreshEmptyIcons();
}
