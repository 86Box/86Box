#ifndef QT_EISADEVICELIST_HPP
#define QT_EISADEVICELIST_HPP

#include <QDialog>

namespace Ui {
class EISADeviceList;
}

class EISADeviceList : public QDialog {
    Q_OBJECT

public:
    explicit EISADeviceList(QWidget *parent = nullptr);
    ~EISADeviceList();

private:
    Ui::EISADeviceList *ui;
};

#endif // QT_EISADEVICELIST_HPP
