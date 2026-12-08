/* SPDX-License-Identifier: GPL-2.0-or-later
 * FM radio station list editor (Sound settings).
 *
 * Edits a copy of the VM's FM radio stations; the Sound settings page puts
 * them in place when the settings are saved.
 */
#include "qt_fmradiodialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStringBuilder>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "qt_util.hpp"

enum {
    COL_FREQUENCY,
    COL_NAME,
    COL_SOURCE,
    COL_PROGRAMME,
    COL_STEREO,
    COL_COUNT
};

FMRadioDialog::FMRadioDialog(const std::vector<fm_radio_station_t> &stations, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("FM Radio Stations"));
    resize(820, 380);

    auto *layout = new QVBoxLayout(this);

    auto *intro = new QLabel(tr("Stations broadcast to the emulated FM tuners of this machine. "
                                "Audio files and network streams are decoded with FFmpeg "
                                "(set in the video input settings)."),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    table = new QTableWidget(0, COL_COUNT, this);
    table->setHorizontalHeaderLabels({ tr("Frequency (MHz)"), tr("Name"), tr("Type"), tr("Program"),
                                       tr("Stereo") });
    table->horizontalHeader()->setSectionResizeMode(COL_PROGRAMME, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(COL_FREQUENCY, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(COL_STEREO, QHeaderView::ResizeToContents);
    table->setColumnWidth(COL_NAME, 140);
    table->setColumnWidth(COL_SOURCE, 150);
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(table);

    auto *rowButtons = new QHBoxLayout();
    addButton        = new QPushButton(tr("&Add"), this);
    removeButton     = new QPushButton(tr("&Remove"), this);
    rowButtons->addWidget(addButton);
    rowButtons->addWidget(removeButton);
    rowButtons->addStretch();
    layout->addLayout(rowButtons);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &FMRadioDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &FMRadioDialog::reject);

    connect(addButton, &QPushButton::clicked, this, [this] {
        fm_radio_station_t station = {};
        /* The first free channel from 88.1 MHz, 200 kHz apart. */
        uint32_t khz = 88100;
        const auto current = this->stations();
        while (khz <= FM_RADIO_MAX_KHZ &&
               std::any_of(current.begin(), current.end(), [khz](const fm_radio_station_t &s) {
                   return s.freq_khz + 100 > khz && s.freq_khz < khz + 100;
               }))
            khz += 200;
        station.freq_khz = std::min<uint32_t>(khz, FM_RADIO_MAX_KHZ);
        station.source   = FM_RADIO_SOURCE_FILE;
        station.stereo   = true;
        addRow(station);
        table->selectRow(table->rowCount() - 1);
        updateButtons();
    });
    connect(removeButton, &QPushButton::clicked, this, [this] {
        const int row = table->currentRow();
        if (row >= 0)
            table->removeRow(row);
        updateButtons();
    });
    connect(table, &QTableWidget::itemSelectionChanged, this, &FMRadioDialog::updateButtons);

    for (const auto &station : stations)
        addRow(station);
    updateButtons();
}

int
FMRadioDialog::rowOf(QWidget *widget) const
{
    for (int row = 0; row < table->rowCount(); ++row) {
        for (int col = 0; col < COL_COUNT; ++col) {
            QWidget *cell = table->cellWidget(row, col);
            if (cell && (cell == widget || cell->isAncestorOf(widget)))
                return row;
        }
    }
    return -1;
}

void
FMRadioDialog::addRow(const fm_radio_station_t &station)
{
    const int row = table->rowCount();
    table->insertRow(row);

    auto *freq = new QDoubleSpinBox(table);
    freq->setDecimals(2);
    freq->setRange(FM_RADIO_MIN_KHZ / 1000.0, FM_RADIO_MAX_KHZ / 1000.0);
    freq->setSingleStep(0.1);
    freq->setValue(station.freq_khz / 1000.0);
    freq->setFrame(false);
    table->setCellWidget(row, COL_FREQUENCY, freq);

    auto *name = new QLineEdit(QString::fromUtf8(station.name), table);
    name->setMaxLength(sizeof(station.name) - 1);
    name->setFrame(false);
    name->setPlaceholderText(tr("(none)"));
    table->setCellWidget(row, COL_NAME, name);

    auto *source = new QComboBox(table);
    source->addItem(tr("Audio file"), FM_RADIO_SOURCE_FILE);
    source->addItem(tr("Network stream"), FM_RADIO_SOURCE_STREAM);
    source->addItem(tr("Video input audio"), FM_RADIO_SOURCE_VIDEO_INPUT);
    source->addItem(tr("Test tone"), FM_RADIO_SOURCE_TONE);
    source->setCurrentIndex(std::max(0, source->findData(station.source)));
    table->setCellWidget(row, COL_SOURCE, source);

    auto *programmeCell   = new QWidget(table);
    auto *programmeLayout = new QHBoxLayout(programmeCell);
    programmeLayout->setContentsMargins(0, 0, 0, 0);
    programmeLayout->setSpacing(2);
    auto *path = new QLineEdit(QString::fromUtf8(station.path), programmeCell);
    path->setObjectName(QStringLiteral("path"));
    path->setFrame(false);
    auto *browseButton = new QToolButton(programmeCell);
    browseButton->setObjectName(QStringLiteral("browse"));
    browseButton->setText(QStringLiteral("..."));
    browseButton->setToolTip(tr("Browse…"));
    programmeLayout->addWidget(path);
    programmeLayout->addWidget(browseButton);
    table->setCellWidget(row, COL_PROGRAMME, programmeCell);

    auto *stereoCell   = new QWidget(table);
    auto *stereoLayout = new QHBoxLayout(stereoCell);
    stereoLayout->setContentsMargins(0, 0, 0, 0);
    stereoLayout->setAlignment(Qt::AlignCenter);
    auto *stereo = new QCheckBox(stereoCell);
    stereo->setObjectName(QStringLiteral("stereo"));
    stereo->setChecked(station.stereo);
    stereoLayout->addWidget(stereo);
    table->setCellWidget(row, COL_STEREO, stereoCell);

    connect(source, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, source](int) {
        const int r = rowOf(source);
        if (r >= 0) {
            auto *edit = table->cellWidget(r, COL_PROGRAMME)->findChild<QLineEdit *>(QStringLiteral("path"));
            edit->clear();
            updateRow(r);
        }
    });
    connect(browseButton, &QToolButton::clicked, this, [this, browseButton] {
        const int r = rowOf(browseButton);
        if (r >= 0)
            browse(r);
    });

    updateRow(row);
}

/* The programme field of a row follows its type. */
void
FMRadioDialog::updateRow(int row)
{
    const auto *source = qobject_cast<QComboBox *>(table->cellWidget(row, COL_SOURCE));
    QWidget    *cell   = table->cellWidget(row, COL_PROGRAMME);
    auto       *path   = cell->findChild<QLineEdit *>(QStringLiteral("path"));
    auto       *browse = cell->findChild<QToolButton *>(QStringLiteral("browse"));

    switch (source->currentData().toInt()) {
        case FM_RADIO_SOURCE_FILE:
            path->setEnabled(true);
            path->setPlaceholderText(tr("Audio or video file"));
            browse->setEnabled(true);
            break;
        case FM_RADIO_SOURCE_STREAM:
            path->setEnabled(true);
            path->setPlaceholderText(tr("Stream URL (http://, https://, rtp://…)"));
            browse->setEnabled(false);
            break;
        case FM_RADIO_SOURCE_VIDEO_INPUT:
            path->setEnabled(false);
            path->setPlaceholderText(tr("Audio of the video input set in the display settings"));
            browse->setEnabled(false);
            break;
        case FM_RADIO_SOURCE_TONE:
            path->setEnabled(true);
            path->setPlaceholderText(tr("Tone frequency in Hz (1000 if empty)"));
            browse->setEnabled(false);
            break;
        default:
            break;
    }
}

void
FMRadioDialog::browse(int row)
{
    auto         *path = table->cellWidget(row, COL_PROGRAMME)->findChild<QLineEdit *>(QStringLiteral("path"));
    const QString file = QFileDialog::getOpenFileName(this, tr("Select audio file"), path->text(),
                                                      tr("Audio and video files") % util::DlgFilter({"mp3", "ogg", "opus", "flac", "wav",
                                                         "m4a", "aac", "wma", "mp4", "mkv", "avi", "webm"}) %
                                                         tr("All files") % util::DlgFilter({"*"}, true));
    if (!file.isEmpty())
        path->setText(QDir::toNativeSeparators(file));
}

void
FMRadioDialog::updateButtons()
{
    addButton->setEnabled(table->rowCount() < FM_RADIO_MAX_STATIONS);
    removeButton->setEnabled(table->currentRow() >= 0);
}

std::vector<fm_radio_station_t>
FMRadioDialog::stations() const
{
    std::vector<fm_radio_station_t> list;

    for (int row = 0; row < table->rowCount(); ++row) {
        fm_radio_station_t station = {};

        const auto *freq   = qobject_cast<QDoubleSpinBox *>(table->cellWidget(row, COL_FREQUENCY));
        const auto *name   = qobject_cast<QLineEdit *>(table->cellWidget(row, COL_NAME));
        const auto *source = qobject_cast<QComboBox *>(table->cellWidget(row, COL_SOURCE));
        const auto *path   = table->cellWidget(row, COL_PROGRAMME)->findChild<QLineEdit *>(QStringLiteral("path"));
        const auto *stereo = table->cellWidget(row, COL_STEREO)->findChild<QCheckBox *>(QStringLiteral("stereo"));

        station.freq_khz = static_cast<uint32_t>(std::lround(freq->value() * 1000.0));
        station.source   = source->currentData().toInt();
        station.stereo   = stereo->isChecked();
        snprintf(station.name, sizeof(station.name), "%s", name->text().trimmed().toUtf8().constData());
        if (station.source != FM_RADIO_SOURCE_VIDEO_INPUT)
            snprintf(station.path, sizeof(station.path), "%s", path->text().trimmed().toUtf8().constData());
        list.push_back(station);
    }

    std::stable_sort(list.begin(), list.end(), [](const fm_radio_station_t &a, const fm_radio_station_t &b) {
        return a.freq_khz < b.freq_khz;
    });
    return list;
}

void
FMRadioDialog::accept()
{
    const auto list = stations();

    for (size_t i = 0; i < list.size(); ++i) {
        const QString freq = QString::number(list[i].freq_khz / 1000.0, 'f', 2);
        if (i + 1 < list.size() && list[i + 1].freq_khz == list[i].freq_khz) {
            QMessageBox::warning(this, tr("FM Radio Stations"),
                                 tr("Two stations are on %1 MHz. Give each station its own frequency.").arg(freq));
            return;
        }
        if ((list[i].source == FM_RADIO_SOURCE_FILE || list[i].source == FM_RADIO_SOURCE_STREAM) &&
            !list[i].path[0]) {
            QMessageBox::warning(this, tr("FM Radio Stations"),
                                 tr("The station on %1 MHz has no file or stream to play.").arg(freq));
            return;
        }
    }
    QDialog::accept();
}
