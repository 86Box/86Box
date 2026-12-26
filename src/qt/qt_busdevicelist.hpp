#ifndef QT_BUSDEVICELIST_HPP
#define QT_BUSDEVICELIST_HPP

#include <QDialog>

namespace Ui {
class BusDeviceList;
}

class BusDeviceList : public QDialog {
    Q_OBJECT

public:
    explicit BusDeviceList(QWidget *parent = nullptr);
    ~BusDeviceList();

private:
    Ui::BusDeviceList *ui;
};

#endif // QT_BUSDEVICELIST_HPP
