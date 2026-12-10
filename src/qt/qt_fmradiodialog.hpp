/* SPDX-License-Identifier: GPL-2.0-or-later
 * FM radio station list editor (Sound settings).
 */
#ifndef QT_FMRADIODIALOG_HPP
#define QT_FMRADIODIALOG_HPP

#include <QDialog>

#include <vector>

extern "C" {
#include <86box/fm_radio.h>
}

class QTableWidget;
class QPushButton;

class FMRadioDialog : public QDialog {
    Q_OBJECT

public:
    explicit FMRadioDialog(const std::vector<fm_radio_station_t> &stations, QWidget *parent = nullptr);

    std::vector<fm_radio_station_t> stations() const;

public slots:
    void accept() override;

private:
    void addRow(const fm_radio_station_t &station);
    void updateRow(int row);
    void updateButtons();
    void browse(int row);
    int  rowOf(QWidget *widget) const;

    QTableWidget *table;
    QPushButton  *addButton;
    QPushButton  *removeButton;
};

#endif /* QT_FMRADIODIALOG_HPP */
