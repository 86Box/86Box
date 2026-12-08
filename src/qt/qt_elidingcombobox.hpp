#ifndef QT_ELIDINGCOMBOBOX_HPP
#define QT_ELIDINGCOMBOBOX_HPP

#include <QComboBox>

class ElidingComboBox : public QComboBox {
public:
    using QComboBox::QComboBox;
    void showPopup() override;

protected:
    void paintEvent(QPaintEvent *event) override;
};

class EditableElidingComboBox : public ElidingComboBox {
public:
    explicit EditableElidingComboBox(QWidget *parent = nullptr);
};

#endif // QT_ELIDINGCOMBOBOX_HPP
