#pragma once

#include <memory>
#include <QObject>
#include <QMap>
#include "qt_mediahistorymanager.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/media.h>
#include <86box/cartridge.h>
}
class QAction;
class QIcon;
class QMenu;

class MediaMenu : public QObject {
    Q_OBJECT
public:
    MediaMenu(QWidget *parent);

    void refresh(QMenu *parentMenu);

    /* Refreshes the menus, tooltips and image history of the drives that changed (media.h); on
       UI_NOTIFY_MEDIA, on the UI thread. */
    void mediaChanged();

    static std::shared_ptr<MediaMenu> ptr;

    void cassetteNewImage();
    void cassetteSelectImage(bool wp);
    void cassetteMount(const QString &filename, bool wp);
    void cassetteMenuSelect(int slot);
    void cassetteEject();
    void cassetteUpdateMenu();

    void cartridgeSelectImage(int i);
    void cartridgeMount(int i, const QString &filename);
    void cartridgeEject(int i);
    void cartridgeMenuSelect(int index, int slot);
    void cartridgeUpdateMenu(int i);

    void floppyNewImage(int i);
    void floppySelectImage(int i, bool wp);
    void floppyMount(int i, const QString &filename, bool wp);
    void floppyEject(int i);
    void floppyMenuSelect(int index, int slot);
    void floppyExportTo86f(int i);
    void floppyUpdateMenu(int i);

    void cdromMute(int i);
    void cdromChangerMount(int i, int slot, int dir, const QString &arg);
    void cdromChangerEject(int i, int slot);
    void cdromMount(int i, int dir, const QString &arg);
    void cdromMount(int i, const QString &filename);
    void cdromInsertBlank(int i, int type);
    void cdromNewDvdRam(int i);
    void cdromNewPd(int i);
    void cdromEject(int i);
    void cdromReload(int index, int slot);
    void updateImageHistory(int index, int slot, ui::MediaType type);
    void clearImageHistory();
    void cdromUpdateMenu(int i);

    void rdiskNewImage(int i);
    void rdiskSelectImage(int i, bool wp);
    void rdiskMount(int i, const QString &filename, bool wp);
    void rdiskEject(int i);
    void rdiskReload(int index, int slot);
    void rdiskUpdateMenu(int i);

    void moNewImage(int i);
    void moSelectImage(int i, bool wp);
    void moMount(int i, const QString &filename, bool wp);
    void moEject(int i);
    void moReload(int index, int slot);
    void moUpdateMenu(int i);

    void tapeNewImage(int i);
    void tapeSelectImage(int i, bool wp);
    void tapeMount(int i, const QString &filename, bool wp);
    void tapeEject(int i);
    void tapeReload(int index, int slot);
    void tapeUpdateMenu(int i);

    void mdNewImage(int i);
    void mdSelectImage(int i, bool wp);
    void mdMount(int i, const QString &filename, bool wp);
    void mdEject(int i);
    void mdReload(int index, int slot);
    void mdUpdateMenu(int i);

    void nicConnect(int i);
    void nicDisconnect(int i);
    void nicUpdateMenu(int i);

    void usbToggle(int slot);
    void usbUpdateMenu(int slot);

    /* Shows the separators between the groups that have entries. */
    void updateSeparators();

    /* USB ports: plug a flash drive into port, or swap or unplug it. */
    void    usbPortMenusFollow(int n);
    void    usbPortUpdateMenu(int port);
    void    usbPortPlug(const QString &label, const QString &fn, bool wp);
    void    usbPortNewImage(const QString &label);
    void    usbPortSelectImage(const QString &label, bool wp);
    static QString usbPortTitle(const struct usb_port_info_t &p);
    static QString usbPortName(const struct usb_port_info_t &p);

private:
    QWidget *parentWidget = nullptr;

    void reportMount(media_result_t result, const media_status_t &status, const QString &capacity);
    void snapshotPaths();
    void recordHistory(media_kind_t kind, int id);
    void updateMenu(media_kind_t kind, int id);
    void addStepActions(QMenu *menu, media_kind_t kind, int id, const QIcon &icon);
    void updateStepActions(media_kind_t kind, int id);
    void stepImage(media_kind_t kind, int id, int dir);

    /* What each drive had when the history last looked: the image, and what was mounted to get it, which is the
       previous entry of the next change. */
    QString lastPaths[MEDIA_KIND_MAX][MEDIA_MAX_DRIVES];
    QString lastSources[MEDIA_KIND_MAX][MEDIA_MAX_DRIVES];

    /* The entries for the next and previous image of a set, for the drives that have them. */
    QMap<int, QAction *> nextActions[MEDIA_KIND_MAX];
    QMap<int, QAction *> previousActions[MEDIA_KIND_MAX];

    QMenu             *cassetteMenu = nullptr;
    QMap<int, QMenu *> cartridgeMenus;
    QMap<int, QMenu *> floppyMenus;
    QMap<int, QMenu *> cdromMenus;
    /* One status-bar icon per changer, with four direct slot menu entries. */
    QMap<int, QMenu *> cdromChangerSlotMenus[4];
    QMap<int, QAction *> cdromChangerEjectActions[4];
    QMap<int, QMenu *> rdiskMenus;
    QMap<int, QMenu *> moMenus;
    QMap<int, QMenu *> tapeMenus;
    QMap<int, QMenu *> mdMenus;
    QMap<int, QMenu *> netMenus;
    QMap<int, QMenu *> usbMenus;
    QMap<int, QMenu *> usbPortMenus;
    QMenu             *usbPortParent  = nullptr;
    QAction           *usbPortsBefore = nullptr; /* the port submenus go before it */

    QString                 getMediaOpenDirectory();
    ui::MediaHistoryManager mhm;

    const QByteArray driveLetters = QByteArrayLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ      ");

    int cassetteRecordPos;
    int cassettePlayPos;
    int cassetteRewindPos;
    int cassetteFastFwdPos;
    int cassetteEjectPos;
    int cassetteImageHistoryPos[MAX_PREV_IMAGES];

    int cartridgeEjectPos[CART_NUM];
    int cartridgeImageHistoryPos[CART_NUM][MAX_PREV_IMAGES];

    int floppyExportPos;
    int floppyEjectPos;
    int floppyImageHistoryPos[MAX_PREV_IMAGES];

    int cdromMutePos[MEDIA_MAX_DRIVES];
    int cdromEjectPos[MEDIA_MAX_DRIVES];
    int cdromImageHistoryPos[MEDIA_MAX_DRIVES][MAX_PREV_IMAGES];

    int rdiskEjectPos;
    int rdiskImageHistoryPos[MAX_PREV_IMAGES];

    int moEjectPos;
    int moImageHistoryPos[MAX_PREV_IMAGES];

    int tapeEjectPos;
    int tapeImageHistoryPos[MAX_PREV_IMAGES];
    int mdEjectPos;
    int mdImageHistoryPos[MAX_PREV_IMAGES];

    int netDisconnPos;

    friend class MachineStatus;
};
