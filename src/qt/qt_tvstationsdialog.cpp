/* SPDX-License-Identifier: GPL-2.0-or-later
 * TV station list editor (Display settings).
 *
 * Edits a copy of the VM's TV stations; the Display settings page puts
 * them in place when the settings are saved. Channels are named as in the
 * channel plan of the selected video standard (E2, R1, J1, 3, S21, C13...).
 */
#include "qt_tvstationsdialog.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStringBuilder>
#include <QRegularExpression>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdio>

#include "qt_video_input.hpp"
#include "qt_util.hpp"

extern "C" {
#include <86box/vid_video_input.h>
}

enum {
    COL_CHANNEL,
    COL_NAME,
    COL_SOURCE,
    COL_PROGRAMME,
    COL_COUNT
};

TVStationsDialog::TVStationsDialog(const std::vector<tv_station_t> &stations, int standard, QWidget *parent)
    : QDialog(parent)
    , standard(standard)
{
    setWindowTitle(tr("TV Stations"));
    resize(820, 380);

    auto *layout = new QVBoxLayout(this);

    auto *intro = new QLabel(tr("Stations broadcast to the emulated TV tuners of this machine, on the channels "
                                "of the video standard set in the video input settings. Video files and "
                                "network streams are decoded with FFmpeg. With no stations, the video input "
                                "is broadcast on its RF channel."),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    table = new QTableWidget(0, COL_COUNT, this);
    table->setHorizontalHeaderLabels({ tr("Channel"), tr("Name"), tr("Type"), tr("Program") });
    table->horizontalHeader()->setSectionResizeMode(COL_PROGRAMME, QHeaderView::Stretch);
    table->setColumnWidth(COL_CHANNEL, 170);
    table->setColumnWidth(COL_NAME, 140);
    table->setColumnWidth(COL_SOURCE, 140);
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

    connect(buttons, &QDialogButtonBox::accepted, this, &TVStationsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &TVStationsDialog::reject);

    connect(addButton, &QPushButton::clicked, this, [this] {
        tv_station_t station = {};
        const auto   current = this->stations();
        const int    count   = video_input_rf_channel_count(this->standard);
        /* The first free channel of the plan (the last one if all are taken). */
        int channel = video_input_rf_default_channel(this->standard);
        for (int i = 0; i < count; i++) {
            channel = video_input_rf_channel_at(this->standard, i);
            const uint32_t hz = video_input_rf_channel_hz(this->standard, channel);
            if (std::none_of(current.begin(), current.end(), [this, hz](const tv_station_t &s) {
                    return video_input_rf_channel_hz(this->standard, s.channel) == hz;
                }))
                break;
        }
        station.channel = channel;
        station.source  = TV_STATION_SOURCE_FILE;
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
    connect(table, &QTableWidget::itemSelectionChanged, this, &TVStationsDialog::updateButtons);

    for (const auto &station : stations)
        addRow(station);
    updateButtons();
}

QString
TVStationsDialog::channelName(int channel) const
{
    char buf[16];

    switch (video_input_rf_channel_name(standard, channel, buf, sizeof(buf))) {
        case VIDEO_INPUT_RF_NAME_PLAIN:
            return tr("Channel %1").arg(QString::fromLatin1(buf));
        case VIDEO_INPUT_RF_NAME_CABLE:
            return tr("Cable %1").arg(QString::fromLatin1(buf));
        default:
            return QString::fromLatin1(buf);
    }
}

/* The plan's channels, with the station's own kept when it is not in the
   plan (another standard's channel), so it is not lost unseen. */
void
TVStationsDialog::fillChannels(QComboBox *box, int channel) const
{
    const int count = video_input_rf_channel_count(standard);

    for (int i = 0; i < count; i++) {
        const int    ch  = video_input_rf_channel_at(standard, i);
        const double mhz = video_input_rf_channel_hz(standard, ch) / 1000000.0;
        box->addItem(tr("%1 (%L2 MHz)").arg(channelName(ch)).arg(mhz, 0, 'f', 2), ch);
    }
    if (box->findData(channel) < 0)
        box->addItem(tr("%1 (not in this standard)").arg(channelName(channel)), channel);
    box->setCurrentIndex(box->findData(channel));
}

int
TVStationsDialog::rowOf(QWidget *widget) const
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
TVStationsDialog::addRow(const tv_station_t &station)
{
    const int row = table->rowCount();
    table->insertRow(row);

    auto *channel = new QComboBox(table);
    fillChannels(channel, station.channel);
    table->setCellWidget(row, COL_CHANNEL, channel);

    auto *name = new QLineEdit(QString::fromUtf8(station.name), table);
    name->setMaxLength(sizeof(station.name) - 1);
    name->setFrame(false);
    name->setPlaceholderText(tr("(none)"));
    table->setCellWidget(row, COL_NAME, name);

    auto *source = new QComboBox(table);
    source->addItem(tr("Video file"), TV_STATION_SOURCE_FILE);
    source->addItem(tr("Network stream"), TV_STATION_SOURCE_STREAM);
    source->addItem(tr("Image"), TV_STATION_SOURCE_IMAGE);
    source->addItem(tr("Test pattern"), TV_STATION_SOURCE_PATTERN);
    source->addItem(tr("Video input"), TV_STATION_SOURCE_VIDEO_INPUT);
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
TVStationsDialog::updateRow(int row)
{
    const auto *source = qobject_cast<QComboBox *>(table->cellWidget(row, COL_SOURCE));
    QWidget    *cell   = table->cellWidget(row, COL_PROGRAMME);
    auto       *path   = cell->findChild<QLineEdit *>(QStringLiteral("path"));
    auto       *browse = cell->findChild<QToolButton *>(QStringLiteral("browse"));

    switch (source->currentData().toInt()) {
        case TV_STATION_SOURCE_FILE:
            path->setEnabled(true);
            path->setPlaceholderText(tr("Video file"));
            browse->setEnabled(true);
            break;
        case TV_STATION_SOURCE_STREAM:
            path->setEnabled(true);
            path->setPlaceholderText(tr("Stream URL (http://, https://, rtp://…)"));
            browse->setEnabled(false);
            break;
        case TV_STATION_SOURCE_IMAGE:
            path->setEnabled(true);
            path->setPlaceholderText(tr("Image file"));
            browse->setEnabled(true);
            break;
        case TV_STATION_SOURCE_PATTERN:
            path->setEnabled(true);
            path->setPlaceholderText(tr("Color bars, or #RRGGBB for a plain color"));
            browse->setEnabled(false);
            break;
        case TV_STATION_SOURCE_VIDEO_INPUT:
            path->setEnabled(false);
            path->setPlaceholderText(tr("The video input set in the display settings"));
            browse->setEnabled(false);
            break;
        default:
            break;
    }
}

void
TVStationsDialog::browse(int row)
{
    const auto *source = qobject_cast<QComboBox *>(table->cellWidget(row, COL_SOURCE));
    auto       *path   = table->cellWidget(row, COL_PROGRAMME)->findChild<QLineEdit *>(QStringLiteral("path"));
    QString     file;

    if (source->currentData().toInt() == TV_STATION_SOURCE_IMAGE) {
        QStringList patterns;
        for (const auto &ext : qt_video_input_supported_image_extensions())
            patterns << QStringLiteral("*.") + ext;
        file = QFileDialog::getOpenFileName(this, tr("Select image"), path->text(),
                                            tr("Images") % util::DlgFilter(patterns) % tr("All files") % util::DlgFilter({"*"}, true));
    } else
        file = QFileDialog::getOpenFileName(this, tr("Select video file"), path->text(),
                                            tr("Video files") % util::DlgFilter({"mp4", "mkv", "avi", "mov", "webm", "mpg", "mpeg", "m4v",
                                               "wmv", "ts", "gif"}) % tr("All files") % util::DlgFilter({"*"}, true));
    if (!file.isEmpty())
        path->setText(QDir::toNativeSeparators(file));
}

void
TVStationsDialog::updateButtons()
{
    addButton->setEnabled(table->rowCount() < TV_STATION_MAX);
    removeButton->setEnabled(table->currentRow() >= 0);
}

std::vector<tv_station_t>
TVStationsDialog::stations() const
{
    std::vector<tv_station_t> list;

    for (int row = 0; row < table->rowCount(); ++row) {
        tv_station_t station = {};

        const auto *channel = qobject_cast<QComboBox *>(table->cellWidget(row, COL_CHANNEL));
        const auto *name    = qobject_cast<QLineEdit *>(table->cellWidget(row, COL_NAME));
        const auto *source  = qobject_cast<QComboBox *>(table->cellWidget(row, COL_SOURCE));
        const auto *path    = table->cellWidget(row, COL_PROGRAMME)->findChild<QLineEdit *>(QStringLiteral("path"));

        station.channel = channel->currentData().toInt();
        station.source  = source->currentData().toInt();
        snprintf(station.name, sizeof(station.name), "%s", name->text().trimmed().toUtf8().constData());
        if (station.source != TV_STATION_SOURCE_VIDEO_INPUT)
            snprintf(station.path, sizeof(station.path), "%s", path->text().trimmed().toUtf8().constData());
        list.push_back(station);
    }

    std::stable_sort(list.begin(), list.end(),
                     [](const tv_station_t &a, const tv_station_t &b) { return a.channel < b.channel; });
    return list;
}

void
TVStationsDialog::accept()
{
    const auto list = stations();

    for (size_t i = 0; i < list.size(); ++i) {
        const QString channel = channelName(list[i].channel);
        if (i + 1 < list.size() && list[i + 1].channel == list[i].channel) {
            QMessageBox::warning(this, tr("TV Stations"),
                                 tr("Two stations are on %1. Give each station its own channel.").arg(channel));
            return;
        }
        /* Cable channels can share a broadcast channel's frequency (US 2-13). */
        const uint32_t hz = video_input_rf_channel_hz(standard, list[i].channel);
        for (size_t j = i + 1; hz && j < list.size(); ++j) {
            if (video_input_rf_channel_hz(standard, list[j].channel) == hz) {
                QMessageBox::warning(this, tr("TV Stations"),
                                     tr("%1 and %2 are on the same frequency. Give each station its own frequency.")
                                         .arg(channel, channelName(list[j].channel)));
                return;
            }
        }
        if ((list[i].source == TV_STATION_SOURCE_FILE || list[i].source == TV_STATION_SOURCE_STREAM ||
             list[i].source == TV_STATION_SOURCE_IMAGE) &&
            !list[i].path[0]) {
            QMessageBox::warning(this, tr("TV Stations"),
                                 tr("The station on %1 has nothing to broadcast. Choose its file, stream or "
                                    "image.")
                                     .arg(channel));
            return;
        }
        if (list[i].source == TV_STATION_SOURCE_PATTERN && list[i].path[0] &&
            !QRegularExpression(QStringLiteral("^#[0-9A-Fa-f]{6}$")).match(QString::fromUtf8(list[i].path)).hasMatch()) {
            QMessageBox::warning(this, tr("TV Stations"),
                                 tr("The test pattern on %1 takes a color as #RRGGBB, or nothing for color "
                                    "bars.")
                                     .arg(channel));
            return;
        }
        if (list[i].source == TV_STATION_SOURCE_IMAGE || list[i].source == TV_STATION_SOURCE_FILE) {
            const QByteArray     path = QByteArray(list[i].path);
            video_input_config_t cfg{};
            cfg.mode        = tv_station_source_mode(list[i].source);
            cfg.standard    = standard;
            cfg.image_path  = path.constData();
            cfg.file_path   = path.constData();
            cfg.stream_url  = path.constData();
            cfg.ffmpeg_path = video_input_ffmpeg;
            char err[256]   = {};
            if (!video_input_validate_config(&cfg, err, sizeof(err))) {
                QMessageBox::warning(this, tr("TV Stations"),
                                     tr("The station on %1: %2").arg(channel, QString::fromUtf8(err)));
                return;
            }
        }
    }
    QDialog::accept();
}
