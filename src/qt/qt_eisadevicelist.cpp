#include "ui_qt_eisadevicelist.h"
#include "qt_eisadevicelist.hpp"
#include "qt_util.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/video.h>
#include <86box/eisa.h>
#include <86box/plat.h>
}

EISADeviceList::EISADeviceList(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::EISADeviceList)
{
    ui->setupUi(this);

    startblit();

    const uint8_t nr = eisa_slots_present();

    if (nr == 0) {
        ui->listWidget->addItem(QObject::tr("No EISA devices."));
        ui->listWidget->setDisabled(true);
    } else {
        int shown = 0;

        for (int slot = 0; slot <= nr; slot++) {
            if (!eisa_slot_occupied((uint8_t) slot))
                continue;

            uint8_t id[4];
            for (int i = 0; i < 4; i++)
                id[i] = eisa_slot_id((uint8_t) slot, (uint8_t) i);

            char id_text[8];
            eisa_id_string(id, id_text);

            const QString id_str = QString::fromLatin1(id_text);
            const QString name   = (slot == 0) ? QStringLiteral("System board")
                                               : QStringLiteral("EISA Slot %1").arg(slot);
            const QString cfg    = QStringLiteral("!%1.CFG").arg(id_str);

            ui->listWidget->addItem(QString("%1: %2 (%3)")
                                    .arg(name)
                                    .arg(id_str)
                                    .arg(cfg));
            shown++;
        }

        if (shown == 0) {
            ui->listWidget->addItem(QObject::tr("No EISA devices."));
            ui->listWidget->setDisabled(true);
        }
    }

    util::resizeDialogToList(this, ui->listWidget);

    endblit();
}

EISADeviceList::~EISADeviceList()
{
    delete ui;
}
