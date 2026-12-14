/* SPDX-License-Identifier: GPL-2.0-or-later
 * TV station list editor (Display settings).
 */
#ifndef QT_TVSTATIONSDIALOG_HPP
#define QT_TVSTATIONSDIALOG_HPP

#include <QDialog>

#include <vector>

extern "C" {
#include <86box/tv_station.h>
}

class QComboBox;
class QTableWidget;
class QPushButton;

class TVStationsDialog : public QDialog {
    Q_OBJECT

public:
    /* standard: the video standard whose channel plan the stations use. */
    explicit TVStationsDialog(const std::vector<tv_station_t> &stations, int standard, QWidget *parent = nullptr);

    std::vector<tv_station_t> stations() const;

public slots:
    void accept() override;

private:
    void    addRow(const tv_station_t &station);
    void    updateRow(int row);
    void    updateButtons();
    void    browse(int row);
    int     rowOf(QWidget *widget) const;
    QString channelName(int channel) const;
    void    fillChannels(QComboBox *box, int channel) const;

    int           standard;
    QTableWidget *table;
    QPushButton  *addButton;
    QPushButton  *removeButton;
};

#endif /* QT_TVSTATIONSDIALOG_HPP */
